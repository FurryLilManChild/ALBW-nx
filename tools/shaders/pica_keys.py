"""albw-nx: the runtime's shader keys, computed in Python (must match runtime/gpu/pica_cmd.c:
fnv, program_hash, pica_vs_key, fs_values and pica_fs_key). Used to name configurations read from
the game's files so the pack entries are found at run time."""

M = (1 << 64) - 1


def fnv(h, v):
    for i in range(4):
        h ^= (v >> (8 * i)) & 0xFF
        h = (h * 0x100000001B3) & M
    return h


def program_hash(program, swizzle, entry):
    seen = bytearray(4096)
    work = [entry]
    h = 0xCBF29CE484222325
    while work:
        pc = work.pop()
        while pc < 4096 and not seen[pc]:
            seen[pc] = 1
            w = program[pc]
            op = w >> 26
            D, N = (w >> 10) & 0xFFF, w & 0xFF
            if op == 0x22:
                break
            if 0x24 <= op <= 0x29 or op in (0x2C, 0x2D):
                if len(work) < 4090:
                    work.append(D)
                if 0x24 <= op <= 0x28 and len(work) < 4090 and D + N < 4096:
                    work.append(D + N)
                if op == 0x29 and len(work) < 4090 and D + 1 < 4096:
                    work.append(D + 1)
            pc += 1
    for pc in range(4096):
        if not seen[pc]:
            continue
        w = program[pc]
        op = w >> 26
        h = fnv(h, pc)
        h = fnv(h, w)
        if op >= 0x30:
            h = fnv(h, swizzle[w & 0x1F])
        elif op < 0x20 or op in (0x2E, 0x2F):
            h = fnv(h, swizzle[w & 0x7F])
    return h


def vs_key(program, swizzle, entry, mask, total, maps):
    h = fnv(program_hash(program, swizzle, entry), entry)
    h = fnv(h, mask)
    h = fnv(h, total & 7)
    for m in maps:
        h = fnv(h, m)
    return h


FS_LIGHT_FIRST = 30


def fs_norm(vals):
    """vals: the 45 key register values in k_fs_regs order (already masked, lighting zeroed when
    unlit). Leaves out the settings of lights the shader never reads, as fs_values does (switch-test6)."""
    v = list(vals)
    if any(v[FS_LIGHT_FIRST:]):
        count = (v[FS_LIGHT_FIRST] & 7) + 1
        perm = v[FS_LIGHT_FIRST + 6]
        used = 0
        for slot in range(count):
            used |= 1 << ((perm >> (4 * slot)) & 7)
        v[FS_LIGHT_FIRST + 6] = perm if count >= 8 else perm & ((1 << (4 * count)) - 1)
        for i in range(8):
            if not (used >> i) & 1:
                v[FS_LIGHT_FIRST + 7 + i] = 0
    return v


def fs_key(vals, wbuf):
    h = 0x84222325CBF29CE4
    for x in list(vals) + [wbuf]:
        h = fnv(h, x)
    return h & ~(1 << 63)
