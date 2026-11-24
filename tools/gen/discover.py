"""Finds the functions of code.bin by recursive descent, for games that have no function list.

Starts at the entry point (the start of text) and walks each function with decode.Program.walk.
Every direct call (bl/blx) and tail-call target becomes a new function. Code pointers are then
collected from the literal pools of the functions found so far and from rodata and data
(vtables, callback tables, the init array): a word that points into text is taken as a
function when the code there walks cleanly (decode.Program.clean_function). Repeats until
nothing new turns up. generate.py runs its own sweeps on top of this list (pc-relative Thumb
pointers, pointers to uncovered code, code right after a function).

This is our own code; it reads no upstream analysis.

Usage: python3 discover.py <extract dir with code.bin and layout.json> <functions.csv out> [seeds.txt]

seeds.txt: more entry points, one per line (address, then arm or thumb), such as
generate.py's found_functions.txt; their calls are followed like the rest.
"""
import collections
import csv
import json
import pathlib
import struct
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import decode  # noqa: E402
from capstone import arm as A  # noqa: E402


def main():
    d = pathlib.Path(sys.argv[1])
    out_path = pathlib.Path(sys.argv[2])
    code = (d / 'code.bin').read_bytes()
    layout = json.loads((d / 'layout.json').read_text())
    entry = layout['text']['address']
    prog = decode.Program(code, layout, {entry: False})
    found_by = {entry: 'entry'}
    walked = {}
    ro_lo = layout['rodata']['address']
    data_hi = layout['data']['address'] + layout['data']['size']
    text_end = entry + layout['text']['size']

    def add(t, thumb, why):
        if not (entry <= t < text_end) or t in prog.entries:
            return False
        if not thumb and t & 3:
            return False
        if thumb and t & 1:
            return False
        prog.entries[t] = thumb
        found_by[t] = why
        return True

    if len(sys.argv) > 3:
        for line in pathlib.Path(sys.argv[3]).read_text().splitlines():
            parts = line.split()
            if parts:
                add(int(parts[0], 16), len(parts) > 1 and parts[1] == 'thumb', 'seed')
    rounds = 0
    while True:
        rounds += 1
        # 1. walk every entry not walked yet; follow calls and tail calls
        pending = [a for a in prog.entries if a not in walked]
        while pending:
            a = pending.pop()
            fn = decode.Function(a, prog.entries[a])
            prog.walk(fn)
            walked[a] = fn
            for t, thumb in fn.calls | fn.tailcalls:
                if add(t & ~1, thumb, 'call'):
                    pending.append(t & ~1)
        prog.functions = walked
        # 2. code pointers: literal pools of known code, then rodata and data
        cov, data = prog.coverage()
        cands = collections.OrderedDict()
        for fn in walked.values():
            for a, ins in fn.insns.items():
                for o in ins.operands:
                    if o.type == A.ARM_OP_MEM and o.mem.base == A.ARM_REG_PC and o.mem.index == 0:
                        la = ((a + 4) & ~3 if ins.thumb else a + 8) + o.mem.disp
                        if entry <= la <= entry + len(code) - 4:
                            cands.setdefault(prog.word(la), 'literal')
        for addr in range(ro_lo, min(data_hi, entry + len(code)) - 3, 4):
            cands.setdefault(struct.unpack_from('<I', code, addr - entry)[0], 'data pointer')
        new = 0
        for v, why in cands.items():
            t, thumb = v & ~1, bool(v & 1)
            if not (entry <= t < text_end) or t in prog.entries or t in cov:
                continue
            if not thumb and v & 3:
                continue
            if thumb:
                ins = prog.decode_one(t, True)
                if not (ins and ins.id == A.ARM_INS_PUSH and 'lr' in ins.op_str):
                    continue
            if prog.clean_function(t, thumb, cov):
                add(t, thumb, why)
                new += 1
        print('round %d: %d functions, %d new from pointers' % (rounds, len(prog.entries), new))
        if not new:
            break

    with open(out_path, 'w', newline='') as f:
        w = csv.writer(f)
        w.writerow(['address', 'mode', 'found_by'])
        for a in sorted(prog.entries):
            w.writerow(['0x%08X' % a, 'thumb' if prog.entries[a] else 'arm', found_by.get(a, '')])
    insns = sum(len(fn.insns) for fn in walked.values())
    thumb = sum(1 for t in prog.entries.values() if t)
    ij = sum(len(fn.ijumps) for fn in walked.values())
    tables = sum(len(fn.tables) for fn in walked.values())
    svc = sum(1 for fn in walked.values() for i in fn.insns.values() if i.id == A.ARM_INS_SVC)
    print('functions %d (%d Thumb), instructions %d, tables %d, unresolved indirect jumps %d, svc sites %d'
          % (len(prog.entries), thumb, insns, tables, ij, svc))
    print('text covered: %.1f%% of %d bytes' % (100.0 * len(cov) / layout['text']['size'], layout['text']['size']))


if __name__ == '__main__':
    main()
