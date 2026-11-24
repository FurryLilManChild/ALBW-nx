#!/usr/bin/env python3
"""albw-nx: every vertex shader configuration of the game, read from its own files ahead of time.

Scans romfs.bin (and every Yaz0/SARC container in it) for DVLB shader binaries: the PICA200
programs, their operand descriptors and, per DVLE, the entry point and output table. Each DVLE
becomes one PVS1 record, the same format the runtime writes to vs_new.bin and pica2glsl.py reads,
with the output map built the way libctru's DVLE_GenerateOutmap does (registers 0x2BD mask,
0x4F total, 0x50..0x56 semantics).

Usage: python3 extract_vs.py <romfs.bin> <out vs.bin>
The output is game data: it stays out of the repository.
"""
import struct
import sys
import pathlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import romfs  # noqa: E402

# output type -> component semantics (3dbrew "GPU/Shader Outputs", libctru shbin.c)
SEMANTICS = {0: [0x00, 0x01, 0x02, 0x03], 1: [0x04, 0x05, 0x06, 0x07], 2: [0x08, 0x09, 0x0A, 0x0B],
             3: [0x0C, 0x0D, 0x1F, 0x1F], 4: [0x10, 0x1F, 0x1F, 0x1F], 5: [0x0E, 0x0F, 0x1F, 0x1F],
             6: [0x16, 0x17, 0x1F, 0x1F], 8: [0x12, 0x13, 0x14, 0x1F]}


def records_from_dvlb(b, i):
    n = struct.unpack_from('<I', b, i + 4)[0]
    dvle_offs = struct.unpack_from('<%dI' % n, b, i + 8)
    p = i + 8 + 4 * n
    if b[p:p + 4] != b'DVLP':
        return []
    w = struct.unpack_from('<6I', b, p)
    code_off, code_n, op_off, op_n = w[2], w[3], w[4], w[5]
    program = list(struct.unpack_from('<%dI' % code_n, b, p + code_off))
    ops = [struct.unpack_from('<I', b, p + op_off + 8 * k)[0] for k in range(op_n)]
    program += [0] * (4096 - len(program))
    swz = (ops + [0] * 128)[:128]
    out = []
    for o in dvle_offs:
        e = i + o
        if b[e:e + 4] != b'DVLE':
            continue
        d = struct.unpack_from('<14I', b, e)
        if (d[1] >> 16) & 0xFF:   # geometry shader: none expected in this game
            continue
        entry = d[2]
        out_tab, out_n = d[10], d[11]
        mask = 0
        maps = [0x1F1F1F1F] * 7
        for k in range(out_n):
            typ, reg, cmask = struct.unpack_from('<HHB', b, e + out_tab + 8 * k)
            if reg >= 7 or typ not in SEMANTICS:
                continue
            mask |= 1 << reg
            sem = SEMANTICS[typ]
            cur = list(struct.pack('<I', maps[reg]))
            j = 0
            for c in range(4):
                if cmask & (1 << c):
                    cur[c] = sem[j] if j < 4 else 0x1F
                    j += 1
            maps[reg] = struct.unpack('<I', bytes(cur))[0]
        total = bin(mask).count('1')
        out.append((entry, mask, total, maps, program, swz))
    return out


def main():
    r = romfs.RomFS(sys.argv[1])
    recs = {}
    for ent in r.files:
        if ent[0].endswith('.bcstm'):   # streamed music: no shaders
            continue
        for path, b in romfs.walk(r.read(ent), ent[0]):
            i = 0
            while True:
                i = b.find(b'DVLB', i)
                if i < 0:
                    break
                for rec in records_from_dvlb(b, i):
                    key = (rec[0], rec[1], tuple(rec[3]), tuple(rec[4][:4096]))
                    recs.setdefault(key, (rec, path))
                i += 4
    with open(sys.argv[2], 'wb') as f:
        for (rec, path) in recs.values():
            entry, mask, total, maps, program, swz = rec
            hdr = [0x31535650, 0, 0, entry, mask, total] + maps   # key filled by the runtime's hash
            f.write(struct.pack('<13I', *hdr))
            f.write(struct.pack('<4096I', *program))
            f.write(struct.pack('<128I', *swz))
    print('vertex shader configurations: %d' % len(recs))


if __name__ == '__main__':
    main()
