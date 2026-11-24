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
    # The init array: ALBW's start-up code (0x100924) walks a table of self-relative offsets
    # (entry = word + its own address) and calls each one. No absolute pointer names those
    # constructors, so they are found here: every run of 16+ words in rodata/data whose
    # self-relative value lands on decodable code in text.
    ro_hi = data_hi
    addr = ro_lo
    rel_found = 0
    while addr < ro_hi - 3:
        run = []
        a = addr
        while a < ro_hi - 3:
            v = (struct.unpack_from('<I', code, a - entry)[0] + a) & 0xFFFFFFFF
            if not (entry <= v < text_end) or v & 3 or prog.decode_one(v, False) is None:
                break
            run.append(v)
            a += 4
        if len(run) >= 16:
            for v in run:
                if add(v, False, 'init array'):
                    rel_found += 1
            addr = a
        else:
            addr += 4
    print('init array (self-relative) entries: %d' % rel_found)
    rejected = {}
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
        # rodata/data words; those in a run of 2+ consecutive ARM code addresses are vtable or
        # callback table entries, trusted like code literals (ALBW's vtable at 0x6F6780 names
        # 0x48CF50, a `mov r0, r0` start inside code another walk already covered)
        words = [(a, struct.unpack_from('<I', code, a - entry)[0])
                 for a in range(ro_lo, min(data_hi, entry + len(code)) - 3, 4)]
        is_code = [entry <= v < text_end and not v & 3 for _, v in words]
        for k, (a, v) in enumerate(words):
            run = is_code[k] and ((k > 0 and is_code[k - 1]) or (k + 1 < len(words) and is_code[k + 1]))
            cands.setdefault(v, 'vtable' if run else 'data pointer')
        new = 0
        for v, why in cands.items():
            t, thumb = v & ~1, bool(v & 1)
            # Every pointer from code literals, vtables and lone rodata/data words is trusted now
            # (ALBW's destructor 0x297A7C sits alone in rodata, right after a literal pool, and
            # tail-branches into another destructor's body). A stray constant that walks as code
            # only adds an unused or duplicate function, while a missed real one stops the game.
            trusted = True
            if not (entry <= t < text_end) or t in prog.entries or (t in cov and not trusted):
                continue
            if not thumb and v & 3:
                continue
            # A Thumb pointer (bit 0 set) in code's own literal pool is strong evidence on its
            # own (ALBW passes a lone `bx lr` at 0x100AB8 that way). From rodata/data, where any
            # odd word can look like one, a frame-saving start is required as well.
            if thumb and why != 'literal':
                ins = prog.decode_one(t, True)
                if not (ins and ins.id == A.ARM_INS_PUSH and 'lr' in ins.op_str):
                    continue
            # A frame-saving start (push {..., lr}) is strong evidence too: such a target may
            # use svc (ALBW's vtable method 0x3C9250 closes a handle with svc 0x23).
            first = prog.decode_one(t, thumb)
            framed = bool(first and first.id in (A.ARM_INS_PUSH, A.ARM_INS_STMDB) and 'lr' in first.op_str)
            if prog.clean_function(t, thumb, cov, allow_svc=(trusted or framed), allow_shared=trusted):
                add(t, thumb, why)
                new += 1
            elif trusted:
                rejected[t | (1 if thumb else 0)] = why
        print('round %d: %d functions, %d new from pointers' % (rounds, len(prog.entries), new))
        if not new:
            break

    rej = sorted(t for t in rejected if (t & ~1) not in prog.entries)
    out_path.with_name('rejected_literals.txt').write_text(''.join('%08X\n' % t for t in rej))
    print('code literals pointing into text that did not walk as a function: %d (rejected_literals.txt)' % len(rej))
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
