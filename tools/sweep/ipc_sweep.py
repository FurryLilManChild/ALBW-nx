"""albw-nx first-boot sweep, part 1: every IPC command the game can send, by service.

Finds every function that builds an IPC request (reads the thread-local area with
`mrc p15, #0, rX, c13, c0, #3` and calls svc 0x32 SendSyncRequest), collects the command
headers it writes (literal loads and immediates shaped like headers), and assigns each such
function to the service whose name string is referenced nearest to it (the game's service
wrappers sit together, one module per service). Proximity is a heuristic: the report says
which function each command came from so a doubtful one can be checked by hand.

Usage: python3 ipc_sweep.py <extract dir> <functions.csv> > report.txt
"""
import collections
import re
import struct
import sys
import pathlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / 'gen'))
import decode  # noqa: E402
from capstone import arm as A  # noqa: E402


def main():
    d = sys.argv[1]
    prog = decode.load(d, sys.argv[2])
    code = prog.code
    base = 0x100000
    # service name strings in the image
    names = {}
    for m in re.finditer(rb'(?<![\x21-\x7e])([a-zA-Z$]{2,8}:{1,2}[a-zA-Z]{0,8})\x00', code):
        names[base + m.start(1)] = m.group(1).decode()
    fns = {}
    for a, t in prog.entries.items():
        f = decode.Function(a, t)
        prog.walk(f)
        fns[a] = f
    # functions that reference each name (literal holding the string's address, or pc-relative)
    ref = collections.defaultdict(list)
    ipc_fns = {}
    for a, f in fns.items():
        has_tls = has_svc = False
        hdrs = set()
        for p, i in f.insns.items():
            if i.mnem == 'mrc' and 'c13, c0, #3' in i.op_str:
                has_tls = True
            if i.id == A.ARM_INS_SVC and i.operands[0].imm == 0x32:
                has_svc = True
            vals = []
            if i.id == A.ARM_INS_LDR and len(i.operands) == 2 and i.operands[1].type == A.ARM_OP_MEM \
                    and i.operands[1].mem.base == A.ARM_REG_PC:
                la = ((p + 4) & ~3 if i.thumb else p + 8) + i.operands[1].mem.disp
                if base <= la < base + len(code) - 3:
                    vals.append(prog.word(la))
            if i.id in (A.ARM_INS_MOV, A.ARM_INS_MOVW) and len(i.operands) == 2 and i.operands[1].type == A.ARM_OP_IMM:
                vals.append(i.operands[1].imm & 0xFFFFFFFF)
            for v in vals:
                if v in names:
                    ref[names[v]].append(a)
                cmd, nrm, tr = v >> 16, (v >> 6) & 0x3F, v & 0x3F
                if 0 < cmd < 0x1000 and not (v & 0xF000) and nrm <= 20 and tr <= 20 and (v & 0xFFF):
                    hdrs.add(v)
        if has_tls and has_svc and hdrs:
            ipc_fns[a] = hdrs
    anchors = sorted((a, n) for n, lst in ref.items() for a in lst)
    by_svc = collections.defaultdict(lambda: collections.defaultdict(list))
    for a, hdrs in ipc_fns.items():
        best = min(anchors, key=lambda x: abs(x[0] - a)) if anchors else (0, '?')
        svc = best[1] if abs(best[0] - a) < 0x4000 else '?'
        for h in hdrs:
            by_svc[svc]['%04X' % (h >> 16)].append('F_%08X (hdr %08X)' % (a, h))
    print('service name strings referenced by code:', ', '.join(sorted(ref)))
    print('functions that send IPC requests:', len(ipc_fns))
    for svc in sorted(by_svc):
        print('\n%s' % svc)
        for cmd in sorted(by_svc[svc]):
            print('  cmd %s  %s' % (cmd, '; '.join(sorted(set(by_svc[svc][cmd]))[:3])))


if __name__ == '__main__':
    main()
