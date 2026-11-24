#!/usr/bin/env python3
"""albw-nx: the game's shader configurations, read ahead of time from the GPU command lists stored
in its own files.

ALBW keeps its shaders mostly as prebuilt PICA200 command lists (the SPBD3 packages in
RegionBoot.szs and the Demo.szs files, the BCH models' material and shader commands), plus a few
DVLB binaries. This tool finds every command list in romfs.bin (and every Yaz0/SARC container in
it), replays each one on a register file the way the GPU would, and records:
  - a vertex shader configuration (PVS1 record) each time a list sets the shader entry point,
    with the program and swizzle memory as the lists before it in the same file left them;
  - a fragment configuration (PFS1 record) for each list that sets up the texture combiners,
    with the state the lists before it in the same file left (the GPU keeps registers), once per
    texture-unit setting the game's code may choose (1, 2 or 3 textures, procedural).
DVLB binaries are added too (extract_vs.py). Keys are the runtime's (pica_keys.py), so the
translated shaders are found by the Switch build at run time.

Usage: python3 extract_cmdlists.py <romfs.bin> <out vs.bin> <out fs.bin>
Everything written is game data and stays out of the repository.
"""
import collections
import struct
import sys
import pathlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import romfs  # noqa: E402
import pica_keys  # noqa: E402
import extract_vs  # noqa: E402

VS_REGS = {0x2BA, 0x2BD, 0x4F} | set(range(0x50, 0x57))
TEV_REGS = set(range(0xC0, 0x100))
# the fragment key registers and masks (runtime/gpu/pica_cmd.c k_fs_regs; must stay in step)
FS_REGS = [(0x80, 0x2007), (0x83, 0x70000000), (0x8F, 1), (0xE0, 0xFF00), (0x104, 0x71), (0x1C6, 1),
           (0xC0, 0x0FFF0FFF), (0xC1, 0x00FFFFFF), (0xC2, 0x000F000F), (0xC4, 0x00030003),
           (0xC8, 0x0FFF0FFF), (0xC9, 0x00FFFFFF), (0xCA, 0x000F000F), (0xCC, 0x00030003),
           (0xD0, 0x0FFF0FFF), (0xD1, 0x00FFFFFF), (0xD2, 0x000F000F), (0xD4, 0x00030003),
           (0xD8, 0x0FFF0FFF), (0xD9, 0x00FFFFFF), (0xDA, 0x000F000F), (0xDC, 0x00030003),
           (0xF0, 0x0FFF0FFF), (0xF1, 0x00FFFFFF), (0xF2, 0x000F000F), (0xF4, 0x00030003),
           (0xF8, 0x0FFF0FFF), (0xF9, 0x00FFFFFF), (0xFA, 0x000F000F), (0xFC, 0x00030003),
           (0x1C2, 7), (0x1C3, 0xFFFFFFFF), (0x1C4, 0xFFFFFFFF), (0x1D0, 0xFFFFFFFF), (0x1D1, 0xFFFFFFFF),
           (0x1D2, 0xFFFFFFFF), (0x1D9, 0xFFFFFFFF),
           (0x149, 0xF), (0x159, 0xF), (0x169, 0xF), (0x179, 0xF), (0x189, 0xF), (0x199, 0xF), (0x1A9, 0xF), (0x1B9, 0xF)]
FS_LIGHT_FIRST = 30


def fs_values(r):
    lit = (r[0x8F] & 1) and not (r[0x1C6] & 1)
    v = [0 if (k >= FS_LIGHT_FIRST and not lit) else r[a] & m for k, (a, m) in enumerate(FS_REGS)]
    v.append(0 if (r[0x6D] & 1) else 1)
    return v


def fs_key(v):
    h = 0x84222325CBF29CE4
    for x in v:
        h = pica_keys.fnv(h, x)
    return h & ~(1 << 63)


def valid_header(h):
    reg, mask, extra, top = h & 0xFFFF, (h >> 16) & 0xF, (h >> 20) & 0xFF, h >> 28
    return reg < 0x300 and mask != 0 and top in (0, 8) and not (h >> 28 & 7) and extra < 0x80


def parse_lists(w, n):
    """Yields command lists: [(reg, mask, value), ...] found in the word array w."""
    i = 0
    while i + 1 < n:
        cmds = []
        j = i
        while j + 1 < n and valid_header(w[j + 1]):
            h = w[j + 1]
            reg, mask, extra, seq = h & 0xFFFF, (h >> 16) & 0xF, (h >> 20) & 0xFF, h >> 31
            if j + 2 + extra > n:
                break
            vals = [w[j]] + list(w[j + 2:j + 2 + extra])
            for k, v in enumerate(vals):
                cmds.append((reg + k if seq else reg, mask, v))
            j += 2 + extra
            if j & 1:
                j += 1   # each command is padded to 8 bytes
        if len(cmds) >= 4:
            yield cmds
            i = j
        else:
            i += 2


class Gpu:
    def __init__(self):
        self.r = [0] * 0x300
        self.r[0x80] = 0
        self.program = [0] * 4096
        self.swizzle = [0] * 128
        self.pc = 0
        self.opi = 0

    def write(self, reg, mask, v):
        if reg >= 0x300:
            return
        bm = sum(0xFF << (8 * b) for b in range(4) if mask & (1 << b))
        if reg == 0x2CB:
            self.pc = v & 0xFFF
        elif 0x2CC <= reg <= 0x2D3:
            if self.pc < 4096:
                self.program[self.pc] = v
            self.pc += 1
        elif reg == 0x2D5:
            self.opi = v & 0x7F
        elif 0x2D6 <= reg <= 0x2DD:
            if self.opi < 128:
                self.swizzle[self.opi] = v
            self.opi += 1
        self.r[reg] = (self.r[reg] & ~bm) | (v & bm)


def main():
    rf = romfs.RomFS(sys.argv[1])
    vs, fs = {}, {}
    stats = collections.Counter()
    for ent in rf.files:
        if ent[0].endswith('.bcstm'):
            continue
        for path, b in romfs.walk(rf.read(ent), ent[0]):
            # DVLB binaries
            i = 0
            while True:
                i = b.find(b'DVLB', i)
                if i < 0:
                    break
                for (entry, mask, total, maps, program, swz) in extract_vs.records_from_dvlb(b, i):
                    k = pica_keys.vs_key(program, swz, entry, mask, total, maps)
                    vs.setdefault(k, (entry, mask, total, maps, program, swz))
                    stats['vs from DVLB'] += 1
                i += 4
            # command lists live in the BCH models and the SPBD shader packages
            if len(b) < 16 or b[:4] not in (b'BCH\0', b'SPBD'):
                continue
            n = len(b) // 4
            w = struct.unpack_from('<%dI' % n, b)
            gpu = Gpu()
            gpu.r[0x6D] = 1          # depth as the game sets it (w-buffer off in every draw seen)
            fsr = Gpu()              # fragment state: carried from list to list within a file,
            fsr.r[0x6D] = 1          # as the GPU keeps registers the next material does not set
            for cmds in parse_lists(w, n):
                regs = {c[0] for c in cmds}
                stats['command lists'] += 1
                for c in cmds:
                    fsr.write(*c)
                if regs & TEV_REGS:
                    # texture units: set by the game's code per material (1, 2 or 3 textures, or
                    # the procedural unit), so each setup is taken with each of them
                    units = [fsr.r[0x80]] if 0x80 in regs else [0x1, 0x3, 0x7, 0x2000]
                    for u in units:
                        saved = fsr.r[0x80]
                        fsr.r[0x80] = u
                        v = fs_values(fsr.r)
                        fsr.r[0x80] = saved
                        fs.setdefault(fs_key(v), v)
                    stats['fragment setups'] += 1
                for c in cmds:
                    gpu.write(*c)
                    if c[0] == 0x2BA:
                        r = gpu.r
                        entry = r[0x2BA] & 0xFFFF
                        maps = [r[0x50 + k] for k in range(7)]
                        k = pica_keys.vs_key(gpu.program, gpu.swizzle, entry, r[0x2BD], r[0x4F] & 7, maps)
                        vs.setdefault(k, (entry, r[0x2BD], r[0x4F] & 7, maps, list(gpu.program), list(gpu.swizzle)))
                        stats['vs entry writes'] += 1
    with open(sys.argv[2], 'wb') as f:
        for k, (entry, mask, total, maps, program, swz) in vs.items():
            f.write(struct.pack('<13I', 0x31535650, k & 0xFFFFFFFF, k >> 32, entry, mask, total, *maps))
            f.write(struct.pack('<4096I', *program))
            f.write(struct.pack('<128I', *swz))
    with open(sys.argv[3], 'wb') as f:
        for k, v in fs.items():
            f.write(struct.pack('<4I', 0x31534650, k & 0xFFFFFFFF, k >> 32, len(FS_REGS)))
            for (a, _), x in zip(FS_REGS, v):
                f.write(struct.pack('<2I', a, x))
            f.write(struct.pack('<I', v[-1]))
    print(dict(stats))
    print('vertex configurations %d, fragment configurations %d' % (len(vs), len(fs)))


if __name__ == '__main__':
    main()
