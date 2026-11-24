"""albw-nx: reads files out of romfs.bin (the game's RomFS, IVFC level 3 at 0x1000) and the
containers inside it: Yaz0-compressed files (.szs) and SARC archives. Shared by the shader
extraction tools. Everything read here is game data and stays out of the repository."""
import struct


class RomFS:
    def __init__(self, path):
        self.f = open(path, 'rb')
        h = self.f.read(0x60)
        if h[:4] != b'IVFC':
            raise ValueError('not a RomFS (no IVFC header)')
        mh = struct.unpack_from('<I', h, 8)[0]
        bs = 1 << struct.unpack_from('<I', h, 0x4C)[0]
        self.off = (0x60 + mh + bs - 1) // bs * bs
        self.f.seek(self.off)
        l3 = self.f.read(0x28)
        _, dho, dhs, dmo, dms, fho, fhs, fmo, fms, self.fdo = struct.unpack_from('<10I', l3)
        self.f.seek(self.off + dmo)
        self.dm = self.f.read(dms)
        self.f.seek(self.off + fmo)
        self.fm = self.f.read(fms)
        self.files = []
        self._walk(0, '')

    def _dir(self, o):
        _, sib, child, fi, _, nl = struct.unpack_from('<6I', self.dm, o)
        return sib, child, fi, self.dm[o + 0x18:o + 0x18 + nl].decode('utf-16le')

    def _walk(self, o, path):
        sib, child, fi, name = self._dir(o)
        path = path + '/' + name if o else ''
        while fi != 0xFFFFFFFF:
            _, ns, do, ds, _, nl = struct.unpack_from('<IIQQII', self.fm, fi)
            self.files.append((path + '/' + self.fm[fi + 0x20:fi + 0x20 + nl].decode('utf-16le'), do, ds))
            fi = ns
        while child != 0xFFFFFFFF:
            self._walk(child, path)
            child = self._dir(child)[0]

    def read(self, entry):
        _, do, ds = entry
        self.f.seek(self.off + self.fdo + do)
        return self.f.read(ds)


def yaz0(data):
    """Yaz0 decompression (Nintendo's LZ format used by .szs)."""
    size = struct.unpack_from('>I', data, 4)[0]
    out = bytearray(size)
    s, d = 16, 0
    n = len(data)
    while d < size and s < n:
        code = data[s]
        s += 1
        for bit in range(8):
            if d >= size or s >= n:
                break
            if code & (0x80 >> bit):
                out[d] = data[s]
                d += 1
                s += 1
            else:
                b1, b2 = data[s], data[s + 1]
                s += 2
                dist = ((b1 & 0x0F) << 8 | b2) + 1
                ln = b1 >> 4
                if ln == 0:
                    ln = data[s] + 0x12
                    s += 1
                else:
                    ln += 2
                src = d - dist
                for k in range(ln):
                    out[d] = out[src + k]
                    d += 1
    return bytes(out)


def sarc(data):
    """Files of a SARC archive: (name or hash, bytes)."""
    bom = data[6:8]
    e = '<' if bom == b'\xff\xfe' else '>'
    hdr_len = struct.unpack_from(e + 'H', data, 4)[0]
    data_off = struct.unpack_from(e + 'I', data, 0x0C)[0]
    sfat = hdr_len
    count = struct.unpack_from(e + 'H', data, sfat + 6)[0]
    nodes = sfat + 0x0C
    sfnt = nodes + count * 0x10
    names = sfnt + 8
    out = []
    for k in range(count):
        h, attr, a, b = struct.unpack_from(e + 'IIII', data, nodes + k * 0x10)
        name = '%08X' % h
        if attr & 0x01000000:
            p = names + (attr & 0xFFFF) * 4
            name = data[p:data.index(b'\0', p)].decode('utf-8', 'replace')
        out.append((name, data[data_off + a:data_off + b]))
    return out


def walk(blob, name, depth=0):
    """Yields (path, bytes) for a file and everything nested in it."""
    if blob[:4] == b'Yaz0':
        blob = yaz0(blob)
    yield name, blob
    if blob[:4] == b'SARC' and depth < 4:
        for n, b in sarc(blob):
            yield from walk(b, name + '/' + n, depth + 1)
