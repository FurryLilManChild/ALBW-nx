"""albw-nx: rewrites fragment configuration records (PFS1) with switch-test6's key: the settings of
unused lights left out (pica_keys.fs_norm), keys recomputed, duplicates dropped. Checks first that
the old key of every record is reproduced, so the Python key matches the runtime's.
Usage: rekey_fs.py out.bin in1.bin [in2.bin ...]. Game-derived output: not committed."""
import struct
import sys
import os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pica_keys import fs_norm, fs_key, FS_LIGHT_FIRST


def lit_of(vals):
    return any(vals[FS_LIGHT_FIRST:])


out, seen, n_in, bad = bytearray(), set(), 0, 0
for path in sys.argv[2:]:
    d = open(path, 'rb').read()
    pos = 0
    while pos < len(d):
        m, lo, hi, n = struct.unpack_from('<4I', d, pos)
        pairs = [struct.unpack_from('<2I', d, pos + 16 + 8 * k) for k in range(n)]
        wbuf = struct.unpack_from('<I', d, pos + 16 + 8 * n)[0]
        pos += 16 + 8 * n + 4
        if m != 0x31534650 or n != 45:
            continue
        n_in += 1
        regs = [p[0] for p in pairs]
        vals = [p[1] for p in pairs]
        old = (hi << 32) | lo
        # records written by switch-test6 are already normalized; older ones must hash to their key
        if fs_key(vals, wbuf) != old and fs_key(fs_norm(vals), wbuf) != old:
            bad += 1
            continue
        nv = fs_norm(vals)
        key = fs_key(nv, wbuf)
        if key in seen:
            continue
        seen.add(key)
        out += struct.pack('<4I', 0x31534650, key & 0xFFFFFFFF, key >> 32, n)
        for r, v in zip(regs, nv):
            out += struct.pack('<2I', r, v)
        out += struct.pack('<I', wbuf)
open(sys.argv[1], 'wb').write(out)
print('%d records in, %d keys out, %d whose old key did not match (dropped)' % (n_in, len(seen), bad))
