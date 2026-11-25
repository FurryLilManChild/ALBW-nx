// albw-nx: straight-line fragment shaders for one PICA200 fragment configuration (fs_straight.c).
#pragma once
#include <stdint.h>

// GLSL for the configuration given as key register / value pairs (pica_fs_pairs), malloc'd; the
// caller frees it. ez: the early-depth variant (no gl_FragDepth). 0 when out of memory.
char* pica_fs_straight(const uint32_t* regs, const uint32_t* vals, unsigned n, uint32_t wbuf, int ez);

// FragmentConsts (binding 2): what the straight-line shaders read instead of unpacking registers per
// pixel. vec4 slots: lights 8 x 8 from FSC_LIGHT (s0, s1, diffuse, ambient, position, spot direction,
// distance bias and scale), the global ambient, the six combiner constants, the combiner buffer's
// first color, and the alpha reference.
#define FSC_LIGHT 0
#define FSC_AMBIENT 64
#define FSC_STAGE 65
#define FSC_BUF 71
#define FSC_MISC 72
#define FSC_N 80
// Fills it from the PICA register file (all 0x300 registers, g_pica.reg).
void pica_fs_consts(const uint32_t* r, float out[FSC_N][4]);
