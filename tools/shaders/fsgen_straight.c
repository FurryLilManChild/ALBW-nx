// albw-nx: writes the straight-line fragment shader (runtime/gpu/fs_straight.c) for each record of a
// fragment configuration dump (PFS1 records, pica_cmd.c pica_fs_dump), the same way the Switch does,
// for the shader pack. Usage: fsgen_straight <fs.bin> <out dir>   (writes fs_<key>.glsl and the
// early-depth variant fs_<key ^ bit 63>.glsl when the configuration allows it, as fsgen.py did).
// Game-derived output: never committed.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../runtime/gpu/fs_straight.h"

int main(int argc, char** argv) {
    if (argc != 3) { fprintf(stderr, "usage: fsgen_straight <fs.bin> <out dir>\n"); return 2; }
    FILE* f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char* d = (unsigned char*)malloc((size_t)size);
    if (!d || fread(d, 1, (size_t)size, f) != (size_t)size) return 1;
    fclose(f);
    unsigned written = 0;
    for (long pos = 0; pos + 16 <= size;) {
        uint32_t h[4];
        memcpy(h, d + pos, 16);
        uint32_t n = h[3];
        uint32_t regs[64], vals[64], wbuf;
        if (n > 64 || pos + 16 + 8 * (long)n + 4 > size) break;
        for (uint32_t k = 0; k < n; k++) { memcpy(&regs[k], d + pos + 16 + 8 * k, 4); memcpy(&vals[k], d + pos + 20 + 8 * k, 4); }
        memcpy(&wbuf, d + pos + 16 + 8 * n, 4);
        pos += 16 + 8 * (long)n + 4;
        if (h[0] != 0x31534650u) continue;
        unsigned long long key = (unsigned long long)h[1] | ((unsigned long long)h[2] << 32);
        for (int ez = 0; ez < 2; ez++) {
            // the early-depth variant: for a z-buffer (fsgen.py's rule; the renderer decides when to use it)
            if (ez && wbuf) continue;
            char* src = pica_fs_straight(regs, vals, n, wbuf, ez);
            if (!src) return 1;
            char path[1024];
            snprintf(path, sizeof path, "%s/fs_%016llx.glsl", argv[2], ez ? key ^ (1ull << 63) : key);
            FILE* o = fopen(path, "w");
            if (!o) { perror(path); return 1; }
            fputs(src, o);
            fclose(o);
            free(src);
            written++;
        }
    }
    printf("%u fragment shaders written\n", written);
    return 0;
}
