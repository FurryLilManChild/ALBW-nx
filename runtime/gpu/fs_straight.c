// albw-nx: straight-line fragment shaders for one PICA200 fragment configuration (switch-test11).
//
// Until test10 a "specialized" shader was the whole general shader (pica_fsh.glsl) with the key
// registers' values filled in, about 140 branches and loops left for the compiler to remove; the
// compiled shaders came out around 500 GPU instructions, and the GPU test switch showed that pixel
// work was about three quarters of each draw's GPU time. This writes only what one configuration
// does: the texture units it reads, the combiner stages with their sources, operands and modes fixed,
// the lights it uses with their lookup tables, the alpha test it does. Values that are not part of
// the key (constant colors, light colors and positions, the alpha reference, the depth scale) are
// still read from the uniform block, so one shader serves every draw with this configuration.
//
// The rules are pica_fsh.glsl's, step for step (that file stays the general shader, and the
// reference for this one). Used by the Switch renderer for shaders compiled on the console
// (dk_pica.c) and by tools/shaders/fsgen_straight (the pack), so both make the same text.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fs_straight.h"

typedef struct {
    char* p;
    size_t n, cap;
} Buf;

static void put(Buf* b, const char* fmt, ...) {
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int need = vsnprintf(b->p + b->n, b->cap - b->n, fmt, ap);
        va_end(ap);
        if (need < 0) return;
        if (b->n + (size_t)need < b->cap) { b->n += (size_t)need; return; }
        size_t nc = b->cap * 2 + (size_t)need + 256;
        char* np = (char*)realloc(b->p, nc);
        if (!np) return;
        b->p = np;
        b->cap = nc;
    }
}

typedef struct {
    const uint32_t* regs;
    const uint32_t* vals;
    unsigned n;
} Cfg;

// A key register's value (already masked as the key masks it); 0 when the register is not in the key.
static uint32_t R(const Cfg* c, uint32_t id) {
    for (unsigned k = 0; k < c->n; k++) if (c->regs[k] == id) return c->vals[k];
    return 0;
}

static const char* k_head =
    "#version 460\n"
    "layout (location = 0) in vec4 v_color;\n"
    "layout (location = 1) in vec4 v_uv01;\n"
    "layout (location = 2) in vec4 v_uv2w;\n"
    "layout (location = 3) in vec4 v_quat;\n"
    "layout (location = 4) in vec4 v_view;\n"
    "layout (location = 0) out vec4 out_color;\n"
    "layout (binding = 0) uniform sampler2D tex0;\n"
    "layout (binding = 1) uniform sampler2D tex1;\n"
    "layout (binding = 2) uniform sampler2D tex2;\n"
    "layout (binding = 3) uniform sampler2D luts;\n"
    "layout (std140, binding = 1) uniform FragmentState {\n"
    "    uvec4 regs[88];\n"
    "    vec4 depth;\n"
    "};\n"
    "layout (std140, binding = 2) uniform FragmentConsts {\n"
    "    vec4 lt[80];\n"
    "};\n"
    "uint dreg(uint id) {\n"
    "    uint i = id - 0x80u;\n"
    "    uvec4 v = regs[i >> 2];\n"
    "    uint c = i & 3u;\n"
    "    return c == 0u ? v.x : c == 1u ? v.y : c == 2u ? v.z : v.w;\n"
    "}\n"
    "vec4 rgba8(uint v) { return vec4(float(v & 0xFFu), float((v >> 8) & 0xFFu), float((v >> 16) & 0xFFu), float(v >> 24)) / 255.0; }\n";

static const char* k_light_helpers =
    "float lut(uint table, float x) {\n"
    "    float e = clamp(floor(x), 0.0, 255.0);\n"
    "    vec2 t = texelFetch(luts, ivec2(int(e), int(table)), 0).rg;\n"
    "    return t.r + t.g * (x - e);\n"
    "}\n"
    "vec3 qrot(vec4 q, vec3 v) { vec3 t = cross(q.xyz, v); return v + 2.0 * cross(q.xyz, t + v * q.w); }\n";

static const char* texvar(uint32_t i) {
    static const char* t[4] = {"texc0", "texc1", "texc2", "texc3"};
    return t[i & 3];
}

// A combiner source (pica_fsh.glsl tev_src).
static const char* src_name(uint32_t s, int stage) {
    static char cst[16];
    switch (s) {
    case 0: return "prim";
    case 1: return "fprim";
    case 2: return "fsec";
    case 3: return "texc0";
    case 4: return "texc1";
    case 5: return "texc2";
    case 6: return "texc3";
    case 13: return "bufc";
    case 14: snprintf(cst, sizeof cst, "cst%d", stage); return cst;
    default: return "prevc";
    }
}

static void rgb_op(Buf* b, uint32_t op, const char* x) {
    switch (op) {
    case 0: put(b, "%s.rgb", x); break;
    case 1: put(b, "(1.0 - %s.rgb)", x); break;
    case 2: put(b, "vec3(%s.a)", x); break;
    case 3: put(b, "vec3(1.0 - %s.a)", x); break;
    case 4: put(b, "vec3(%s.r)", x); break;
    case 5: put(b, "vec3(1.0 - %s.r)", x); break;
    case 8: put(b, "vec3(%s.g)", x); break;
    case 9: put(b, "vec3(1.0 - %s.g)", x); break;
    case 12: put(b, "vec3(%s.b)", x); break;
    case 13: put(b, "vec3(1.0 - %s.b)", x); break;
    default: put(b, "%s.rgb", x); break;
    }
}

static void a_op(Buf* b, uint32_t op, const char* x) {
    static const char* f[8] = {"%s.a", "(1.0 - %s.a)", "%s.r", "(1.0 - %s.r)", "%s.g", "(1.0 - %s.g)", "%s.b", "(1.0 - %s.b)"};
    put(b, f[op & 7], x);
}

// How many of the three inputs a combine mode reads (pica_fsh.glsl comb3 / comb1).
static int inputs_used(uint32_t m, int rgb) {
    if (m == 0) return 1;
    if (m == 1 || m == 2 || m == 3 || m == 5) return 2;
    if (m == 6 || m == 7) return rgb ? 2 : 1;   // comb1 has no dot product: input a
    if (m == 4 || m == 8 || m == 9) return 3;
    return 1;
}

static void comb(Buf* b, uint32_t m, const char* a, const char* x, const char* c, int rgb) {
    switch (m) {
    case 0: put(b, "%s", a); break;
    case 1: put(b, "%s * %s", a, x); break;
    case 2: put(b, "%s + %s", a, x); break;
    case 3: put(b, "%s + %s - 0.5", a, x); break;
    case 4: put(b, "%s * %s + %s * (1.0 - %s)", a, c, x, c); break;
    case 5: put(b, "%s - %s", a, x); break;
    case 6:
    case 7:
        if (rgb) put(b, "vec3(4.0 * dot(%s - 0.5, %s - 0.5))", a, x);
        else put(b, "%s", a);
        break;
    case 8: put(b, "%s * %s + %s", a, x, c); break;
    case 9: put(b, "(%s + %s) * %s", a, x, c); break;
    default: put(b, "%s", a); break;
    }
}

static int supported(uint32_t config, uint32_t table) {
    if (table == 0) return config != 1;
    if (table == 1) return !(config == 0 || config == 1 || config == 5);
    if (table == 8) return !(config == 2 || config == 3);
    if (table == 3) return !(config == 0 || config == 2 || config == 4);
    if (table == 6) return config != 3;
    return config == 4 || config == 5 || config == 8;
}

static void lighting(Buf* b, const Cfg* c) {
    uint32_t c0 = R(c, 0x1C3), c1 = R(c, 0x1C4), config = (c0 >> 4) & 15;
    uint32_t absn = R(c, 0x1D0), inputs = R(c, 0x1D1), scales = R(c, 0x1D2);
    int sh_on = (c0 & 1) != 0;
    put(b, "    {\n");
    put(b, "    vec4 q = length(v_quat) > 0.0 ? normalize(v_quat) : vec4(0.0, 0.0, 0.0, 1.0);\n");
    put(b, "    vec4 shadow = vec4(1.0);\n");
    if (sh_on) put(b, "    shadow = %s%s;\n", ((c0 >> 18) & 1) ? "1.0 - " : "", texvar((c0 >> 24) & 3));
    put(b, "    vec3 sn = vec3(0.0, 0.0, 1.0), st = vec3(1.0, 0.0, 0.0);\n");
    uint32_t bump = (c0 >> 28) & 3;
    if (bump == 1) {
        put(b, "    sn = %s.rgb * 2.0 - 1.0;\n", texvar((c0 >> 22) & 3));
        if (((c0 >> 30) & 1) == 0) put(b, "    sn.z = sqrt(max(1.0 - dot(sn.xy, sn.xy), 0.0));\n");
    } else if (bump == 2) put(b, "    st = %s.rgb * 2.0 - 1.0;\n", texvar((c0 >> 22) & 3));
    put(b, "    vec3 n = qrot(q, sn);\n");
    put(b, "    vec3 tg = %s;\n", config == 8 ? "qrot(q, st)" : "st");
    put(b, "    vec3 view = v_view.xyz, nv = length(view) > 0.0 ? normalize(view) : vec3(0.0);\n");
    put(b, "    vec4 diff = vec4(0.0, 0.0, 0.0, 1.0), spec = vec4(0.0, 0.0, 0.0, 1.0);\n");
    uint32_t count = (R(c, 0x1C2) & 7) + 1, perm = R(c, 0x1D9);
    for (uint32_t slot = 0; slot < count; slot++) {
        uint32_t num = (perm >> (4 * slot)) & 7, base = 0x140 + 0x10 * num;
        uint32_t lf = R(c, base + 9);
        int two = (lf >> 1) & 1;
        int used[7];
        used[0] = ((c1 >> 16) & 1) == 0 && supported(config, 0);
        used[1] = ((c1 >> 17) & 1) == 0 && supported(config, 1);
        used[2] = ((c1 >> (8 + num)) & 1) == 0 && supported(config, 8);
        used[3] = slot == count - 1 && ((c1 >> 19) & 1) == 0 && supported(config, 3) && (c0 & 12);
        used[4] = ((c1 >> 22) & 1) == 0 && supported(config, 4);
        used[5] = ((c1 >> 21) & 1) == 0 && supported(config, 5);
        used[6] = ((c1 >> 20) & 1) == 0 && supported(config, 6);
        int need_spot = 0;
        for (int f = 0; f < 7; f++) if (used[f] && ((inputs >> (f * 4)) & 7) == 4) need_spot = 1;
        put(b, "    {   // light %u\n", num);
        uint32_t L = FSC_LIGHT + 8 * num;   // this light's values, unpacked on the CPU (pica_fs_consts)
        put(b, "    vec3 s0 = lt[%u].rgb, s1 = lt[%u].rgb, dcol = lt[%u].rgb, acol = lt[%u].rgb;\n", L, L + 1, L + 2, L + 3);
        put(b, "    vec3 pos = lt[%u].xyz;\n", L + 4);
        if (need_spot) put(b, "    vec3 spot = lt[%u].xyz;\n", L + 5);
        put(b, "    vec3 lv = normalize(%s);\n", (lf & 1) ? "pos" : "pos + view");
        put(b, "    vec3 half_v = nv + lv, hu = length(half_v) > 0.0 ? normalize(half_v) : vec3(0.0);\n");
        if (((c1 >> (24 + num)) & 1) == 0) {
            put(b, "    float dist = lut(%uu, clamp(lt[%u].y * length(-view - pos) + lt[%u].x, 0.0, 1.0) * 256.0);\n", 16 + num, L + 6, L + 6);
        } else put(b, "    float dist = 1.0;\n");
        for (int f = 0; f < 7; f++) {
            if (!used[f]) continue;
            uint32_t in = (inputs >> (f * 4)) & 7, sc = (scales >> (f * 4)) & 7;
            int absmode = ((absn >> (f * 4 + 1)) & 1) == 0;
            static const char* scl[8] = {"1.0", "2.0", "4.0", "8.0", "0.0", "0.0", "0.25", "0.5"};
            const char* res;
            switch (in) {
            case 0: res = "dot(n, hu)"; break;
            case 1: res = "dot(nv, hu)"; break;
            case 2: res = "dot(n, nv)"; break;
            case 3: res = "dot(lv, n)"; break;
            case 4: res = "dot(lv, spot)"; break;
            case 5: res = config == 8 ? "dot(hu - n * dot(n, hu), tg)" : "0.0"; break;
            default: res = "0.0"; break;
            }
            uint32_t table = f == 2 ? 8 + num : (uint32_t)f;
            put(b, "    float val%d;\n    {\n        float r = %s;\n", f, res);
            if (absmode) put(b, "        r = %s;\n        float x = r * 256.0;\n", two ? "abs(r)" : "max(r, 0.0)");
            else put(b, "        float e = clamp(floor(r * 128.0), -128.0, 127.0);\n        float x = (e < 0.0 ? e + 256.0 : e) + (r * 128.0 - e);\n");
            put(b, "        val%d = %s * lut(%uu, x);\n    }\n", f, scl[sc], table);
        }
        put(b, "    float spotv = %s, d0 = %s, d1 = %s;\n", used[2] ? "val2" : "1.0", used[0] ? "val0" : "1.0", used[1] ? "val1" : "1.0");
        put(b, "    float rr = %s;\n", used[6] ? "val6" : "1.0");
        put(b, "    float rg = %s, rb = %s;\n", used[5] ? "val5" : "rr", used[4] ? "val4" : "rr");
        put(b, "    vec3 sp0 = s0 * d0, sp1 = d1 * vec3(rr, rg, rb) * s1;\n");
        if (used[3]) {
            if (c0 & 4) put(b, "    diff.a = val3;\n");
            if (c0 & 8) put(b, "    spec.a = val3;\n");
        }
        put(b, "    float facing = dot(lv, n);\n    facing = %s;\n", two ? "abs(facing)" : "max(facing, 0.0)");
        put(b, "    float hl = %s;\n", ((c0 >> 27) & 1) ? "facing == 0.0 ? 0.0 : 1.0" : "1.0");
        if (lf & 12) {
            put(b, "    {\n        float len2 = dot(half_v, half_v);\n        float fct = len2 == 0.0 ? 0.0 : min(facing / len2, 1.0);\n");
            if (lf & 4) put(b, "        sp0 *= fct;\n");
            if (lf & 8) put(b, "        sp1 *= fct;\n");
            put(b, "    }\n");
        }
        int shadowed = ((c1 >> num) & 1) == 0;
        int dsh = sh_on && ((c0 >> 16) & 1) && shadowed, ssh = sh_on && ((c0 >> 17) & 1) && shadowed;
        put(b, "    diff.rgb += (dcol * facing + acol) * dist * spotv%s;\n", dsh ? " * shadow.rgb" : "");
        put(b, "    spec.rgb += (sp0 + sp1) * hl * dist * spotv%s;\n", ssh ? " * shadow.rgb" : "");
        put(b, "    }\n");
    }
    if (sh_on && ((c0 >> 19) & 1)) {
        if (c0 & 4) put(b, "    diff.a *= shadow.a;\n");
        if (c0 & 8) put(b, "    spec.a *= shadow.a;\n");
    }
    put(b, "    diff.rgb += lt[%d].rgb;\n", FSC_AMBIENT);
    put(b, "    fprim = clamp(diff, 0.0, 1.0);\n    fsec = clamp(spec, 0.0, 1.0);\n");
    put(b, "    }\n");
}

char* pica_fs_straight(const uint32_t* regs, const uint32_t* vals, unsigned n, uint32_t wbuf, int ez) {
    Cfg c = {regs, vals, n};
    Buf b = {(char*)malloc(16384), 0, 16384};
    if (!b.p) return 0;
    b.p[0] = 0;
    put(&b, "%s", k_head);
    uint32_t tc = R(&c, 0x80);
    int lit = (R(&c, 0x8F) & 1) && !(R(&c, 0x1C6) & 1);
    if (lit) put(&b, "%s", k_light_helpers);
    put(&b, "void main() {\n");
    put(&b, "    vec4 prim = clamp(v_color, 0.0, 1.0);\n");
    put(&b, "    vec4 texc0 = vec4(0.0, 0.0, 0.0, 1.0), texc1 = texc0, texc2 = texc0, texc3 = texc0;\n");
    if (tc & 1) {
        put(&b, "    {\n        vec2 uv = v_uv01.xy;\n");
        if (((R(&c, 0x83) >> 28) & 7) == 3) put(&b, "        if (v_uv2w.z != 0.0) uv /= v_uv2w.z;\n");
        put(&b, "        texc0 = texture(tex0, uv);\n    }\n");
    }
    if (tc & 2) put(&b, "    texc1 = texture(tex1, v_uv01.zw);\n");
    if (tc & 4) put(&b, "    texc2 = texture(tex2, %s);\n", ((tc >> 13) & 1) ? "v_uv01.zw" : "v_uv2w.xy");
    put(&b, "    vec4 fprim = vec4(0.0), fsec = vec4(0.0);\n");
    if (lit) lighting(&b, &c);

    // the six combiner stages
    put(&b, "    vec4 prevc = prim;\n");
    put(&b, "    vec4 bufc = lt[%d];\n", FSC_BUF);
    put(&b, "    vec4 next_buf = bufc;\n");
    uint32_t e0 = R(&c, 0xE0);
    for (int s = 0; s < 6; s++) {
        uint32_t base = s < 4 ? 0xC0 + 8 * (uint32_t)s : 0xF0 + 8 * (uint32_t)(s - 4);
        uint32_t srcw = R(&c, base), opw = R(&c, base + 1), cmb = R(&c, base + 2), sc = R(&c, base + 4);
        uint32_t mr = cmb & 15, ma = (cmb >> 16) & 15;
        int nr = inputs_used(mr, 1), na = mr == 7 ? 0 : inputs_used(ma, 0);
        int uses_cst = 0;
        for (int k = 0; k < nr; k++) if (((srcw >> (4 * k)) & 15) == 14) uses_cst = 1;
        for (int k = 0; k < na; k++) if (((srcw >> (16 + 4 * k)) & 15) == 14) uses_cst = 1;
        put(&b, "    {   // stage %d\n", s);
        if (uses_cst) put(&b, "    vec4 cst%d = lt[%d];\n", s, FSC_STAGE + s);
        const char* an[3] = {"ic0", "ic1", "ic2"};
        for (int k = 0; k < nr; k++) {
            put(&b, "    vec3 %s = ", an[k]);
            rgb_op(&b, (opw >> (4 * k)) & 15, src_name((srcw >> (4 * k)) & 15, s));
            put(&b, ";\n");
        }
        const char* aa[3] = {"ia0", "ia1", "ia2"};
        for (int k = 0; k < na; k++) {
            put(&b, "    float %s = ", aa[k]);
            a_op(&b, (opw >> (12 + 4 * k)) & 7, src_name((srcw >> (16 + 4 * k)) & 15, s));
            put(&b, ";\n");
        }
        put(&b, "    vec3 outc = ");
        comb(&b, mr, "ic0", "ic1", "ic2", 1);
        put(&b, ";\n");
        if (mr == 7) put(&b, "    float outa = outc.r;\n");
        else {
            put(&b, "    float outa = ");
            comb(&b, ma, "ia0", "ia1", "ia2", 0);
            put(&b, ";\n");
        }
        uint32_t sr = 1u << (sc & 3), sa = 1u << ((sc >> 16) & 3);
        put(&b, "    vec4 res = vec4(clamp(outc%s, 0.0, 1.0), clamp(outa%s, 0.0, 1.0));\n",
            sr == 1 ? "" : sr == 2 ? " * 2.0" : sr == 4 ? " * 4.0" : " * 8.0", sa == 1 ? "" : sa == 2 ? " * 2.0" : sa == 4 ? " * 4.0" : " * 8.0");
        put(&b, "    bufc = next_buf;\n");
        if (s < 4) {
            if ((e0 >> (8 + s)) & 1) put(&b, "    next_buf.rgb = res.rgb;\n");
            if ((e0 >> (12 + s)) & 1) put(&b, "    next_buf.a = res.a;\n");
        }
        put(&b, "    prevc = res;\n    }\n");
    }
    uint32_t at = R(&c, 0x104);
    if (at & 1) {
        uint32_t f = (at >> 4) & 7;
        static const char* cmp[8] = {0, 0, "==", "!=", "<", "<=", ">", ">="};
        if (f == 0) put(&b, "    discard;\n");
        else if (f >= 2)
            put(&b, "    if (!(floor(prevc.a * 255.0 + 0.5) %s lt[%d].x)) discard;\n", cmp[f], FSC_MISC);
    }
    put(&b, "    out_color = prevc;\n");
    if (!ez) {
        put(&b, "    float d = -gl_FragCoord.z * depth.x + depth.y;\n");
        if (wbuf) put(&b, "    d *= 1.0 / gl_FragCoord.w;\n");
        put(&b, "    gl_FragDepth = clamp(d, 0.0, 1.0);\n");
    }
    put(&b, "}\n");
    return b.p;
}

// ---- the values the straight-line shaders read from FragmentConsts (binding 2) -------------------
// The same decoding pica_fsh.glsl does per pixel (col10, pfloat, fix13, rgba8), done once per draw.
static float f_col(uint32_t v, int sh) { return (float)((v >> sh) & 0x3FF) / 255.0f; }
static float f_pfloat(uint32_t bits, uint32_t man, uint32_t ex) {
    uint32_t width = man + ex + 1;
    uint32_t sgn = (bits >> (man + ex)) & 1;
    union { uint32_t u; float f; } r;
    if ((bits & ((1u << (width - 1)) - 1)) == 0) { r.u = sgn << 31; return r.f; }
    uint32_t biased = (bits >> man) & ((1u << ex) - 1);
    biased = biased == (1u << ex) - 1 ? 255 : biased + 128 - (1u << (ex - 1));
    r.u = (sgn << 31) | ((bits & ((1u << man) - 1)) << (23 - man)) | (biased << 23);
    return r.f;
}
static float f_fix13(uint32_t v) { return (float)((int32_t)((v & 0x1FFF) << 19) >> 19) / 2047.0f; }
static void f_rgba8(uint32_t v, float* o) { for (int k = 0; k < 4; k++) o[k] = (float)((v >> (8 * k)) & 0xFF) / 255.0f; }

void pica_fs_consts(const uint32_t* r, float out[FSC_N][4]) {
    memset(out, 0, sizeof(float) * FSC_N * 4);
    for (uint32_t num = 0; num < 8; num++) {
        const uint32_t* L = r + 0x140 + 0x10 * num;
        float (*o)[4] = out + FSC_LIGHT + 8 * num;
        for (int k = 0; k < 4; k++) { o[k][0] = f_col(L[k], 20); o[k][1] = f_col(L[k], 10); o[k][2] = f_col(L[k], 0); }
        o[4][0] = f_pfloat(L[4] & 0xFFFF, 10, 5); o[4][1] = f_pfloat(L[4] >> 16, 10, 5); o[4][2] = f_pfloat(L[5] & 0xFFFF, 10, 5);
        o[5][0] = f_fix13(L[6]); o[5][1] = f_fix13(L[6] >> 16); o[5][2] = f_fix13(L[7]);
        o[6][0] = f_pfloat(L[10] & 0xFFFFF, 12, 7); o[6][1] = f_pfloat(L[11] & 0xFFFFF, 12, 7);
    }
    out[FSC_AMBIENT][0] = f_col(r[0x1C0], 20); out[FSC_AMBIENT][1] = f_col(r[0x1C0], 10); out[FSC_AMBIENT][2] = f_col(r[0x1C0], 0);
    static const uint32_t cst[6] = {0xC3, 0xCB, 0xD3, 0xDB, 0xF3, 0xFB};
    for (int s = 0; s < 6; s++) f_rgba8(r[cst[s]], out[FSC_STAGE + s]);
    f_rgba8(r[0xFD], out[FSC_BUF]);
    out[FSC_MISC][0] = (float)((r[0x104] >> 8) & 0xFF);
}
