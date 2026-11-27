#!/usr/bin/env python3
"""albw-nx replay files (runtime/switch/main_nx.c, test18): replay_NNN.bin -> one PNG per frame
plus frames.txt (time, game top and bottom screen picture counts, CPU clock for each frame).

usage: albw_replay.py replay_001.bin out_dir
"""
import os
import struct
import sys

from PIL import Image


def main():
    src, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    with open(src, 'rb') as f:
        magic, ver, w, h, n, _ = struct.unpack('<6I', f.read(24))
        if magic != 0x4C504552 or ver != 1:
            raise SystemExit('not an albw-nx replay')
        lines, t0, prev = [], None, None
        for k in range(n):
            t, top, bot, pres, mhz = struct.unpack('<QIIII', f.read(24))
            px = f.read(w * h * 4)
            im = Image.frombytes('RGBA', (w, h), px).transpose(Image.FLIP_TOP_BOTTOM).convert('RGB')
            im.save(os.path.join(out, 'f%03d.png' % k))
            t0 = t if t0 is None else t0
            gap = '' if prev is None else ' (+%.1f ms)' % ((t - prev) / 1e6)
            new = '' if k == 0 else (' new game picture' if top != last_top else ' same game picture')
            lines.append('f%03d  %8.1f ms%s  game top %u bottom %u  present %u  cpu %u MHz%s' %
                         (k, (t - t0) / 1e6, gap, top, bot, pres, mhz, new))
            prev, last_top = t, top
    with open(os.path.join(out, 'frames.txt'), 'w') as f:
        f.write('\n'.join(lines) + '\n')
    print('%d frames -> %s' % (n, out))


if __name__ == '__main__':
    main()
