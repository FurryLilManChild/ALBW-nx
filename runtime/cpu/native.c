// albw-nx: game library functions that run as the Switch's own code (tools/gen/generate.py
// FN_NATIVE). Each takes its arguments from the game's registers and returns to the game's lr,
// as the game's own function would; the registers the ARM calling rules let a callee change
// (r0 to r3, r12, the flags) are the only ones touched.
#include "msr_cpu.h"

// 0010FBAC strcmp(r0, r1): unsigned bytes up to the first difference or the end of the first
// string. The game's version returns the difference of the first differing bytes (byte path) or a
// value of the same sign (word path); callers only test the sign or zero.
void msr_native_strcmp(Cpu* __restrict c) {
    const u8* a = g_mem + c->r[0];
    const u8* b = g_mem + c->r[1];
    int d;
    for (;;) {
        u8 x = *a++, y = *b++;
        d = (int)x - (int)y;
        if (d || !x) break;
    }
    c->r[0] = (u32)d;
    c->pc = c->r[14];
}
