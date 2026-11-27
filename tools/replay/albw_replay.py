#!/usr/bin/env python3
"""albw-nx replay files (runtime/switch/main_nx.c): replay_NNN.bin -> one PNG per frame plus
frames.txt. For each frame: its time, the game's top and bottom screen picture counts, the CPU
clock, and (version 2, test19) the graphics thread's record of that game picture: the draws the
game sent, the ones the renderer left out and why, and the order of command lists (L), display
transfers (T, * when the frame plan skipped it), fills (F) and DMAs (D), each with the number of
draws before it. Frames that differ from both neighbours much more than the neighbours differ from
each other (one odd frame) are marked ODD.

usage: albw_replay.py replay_001.bin out_dir
"""
import os
import struct
import sys

from PIL import Image

SKIP = ['geometry shader', 'no vertices', 'no render target address', 'no colour surface', 'no index data',
        'too many vertices', 'shader compiling', 'drawn on the CPU', 'skipped by the frame plan', '?']


def load(src):
    with open(src, 'rb') as f:
        magic, ver, w, h, n, _ = struct.unpack('<6I', f.read(24))
        if magic != 0x4C504552 or ver not in (1, 2):
            raise SystemExit('not an albw-nx replay')
        frames = []
        for _ in range(n):
            meta = struct.unpack('<QIIII', f.read(24))
            px = f.read(w * h * 4)
            frames.append((meta, px))
        recs = {}
        if ver >= 2:
            fh = f.read(12)
            if len(fh) == 12:
                m, cnt, size = struct.unpack('<3I', fh)
                for _ in range(cnt):
                    raw = f.read(size)
                    pic, shown, draws = struct.unpack_from('<3I', raw, 0)
                    skip = struct.unpack_from('<10I', raw, 12)
                    lists, tr, fills, dmas, nev = struct.unpack_from('<5I', raw, 52)
                    ev = []
                    for k in range(min(nev, 24)):
                        kind, run, dr, a, b = struct.unpack_from('<BBHII', raw, 72 + 12 * k)
                        ev.append((chr(kind), run, dr, a, b))
                    recs[pic] = (shown, draws, skip, lists, tr, fills, dmas, nev, ev)
        fnew = {}
        fh = f.read(12)   # test20: first calls after the area change, by the game's picture count
        if len(fh) == 12:
            m, cnt, size = struct.unpack('<3I', fh)
            if m == 0x57454E46:
                for _ in range(cnt):
                    pic, addr = struct.unpack('<2I', f.read(8))
                    fnew.setdefault(pic, []).append(addr)
    return w, h, frames, recs, fnew


def main():
    src, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    w, h, frames, recs, fnew = load(src)
    small = []
    for k, (meta, px) in enumerate(frames):
        im = Image.frombytes('RGBA', (w, h), px).transpose(Image.FLIP_TOP_BOTTOM).convert('RGB')
        im.save(os.path.join(out, 'f%03d.png' % k))
        small.append(list(im.convert('L').resize((160, 90)).get_flattened_data()))

    def diff(a, b):
        return sum(abs(x - y) for x, y in zip(small[a], small[b])) / len(small[a])
    odd = set()
    for k in range(1, len(frames) - 1):
        a, b, c = diff(k - 1, k), diff(k, k + 1), diff(k - 1, k + 1)
        if min(a, b) > 12 and min(a, b) > 1.25 * c:
            odd.add(k)
    lines, t0, prev, last_top = [], None, None, None
    for k, (meta, _) in enumerate(frames):
        t, top, bot, pres, mhz = meta
        t0 = t if t0 is None else t0
        gap = '' if prev is None else ' (+%.1f ms)' % ((t - prev) / 1e6)
        new = '' if k == 0 else (' new game picture' if top != last_top else ' same game picture')
        lines.append('f%03d%s  %8.1f ms%s  game top %u bottom %u  present %u  cpu %u MHz%s' %
                     (k, ' ODD' if k in odd else '', (t - t0) / 1e6, gap, top, bot, pres, mhz, new))
        r = recs.get(top)
        if r:
            shown, draws, skip, lists, tr, fills, dmas, nev, ev = r
            left = ', '.join('%s %d' % (SKIP[i], v) for i, v in enumerate(skip) if v)
            lines.append('      picture %u (shows %08X): %u draws sent%s; %u lists, %u transfers, %u fills, %u DMAs' %
                         (top, shown, draws, (', left out: ' + left) if left else '', lists, tr, fills, dmas))
            lines.append('      order: ' + ' '.join('%s%s@%d(%08X>%08X)' % (e[0], '' if e[1] else '*', e[2], e[3], e[4]) for e in ev) +
                         (' ...' if nev > 24 else ''))
        fn = fnew.get(top - 1)   # called while the game built the picture after picture top-1
        if fn:
            lines.append('      first calls since the area change (%d): %s%s' % (len(fn), ' '.join('%08X' % x for x in fn[:40]), ' ...' if len(fn) > 40 else ''))
        prev, last_top = t, top
    with open(os.path.join(out, 'frames.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    print('%d frames, %d picture records, first calls in %d pictures -> %s; odd frames: %s' % (len(frames), len(recs), len(fnew), out, sorted(odd)))


if __name__ == '__main__':
    main()
