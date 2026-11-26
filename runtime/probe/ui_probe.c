// Probe: the game's layouts (2D screens). Records each layout the game sets up (its name and
// objects, from the hook on the game's layout setup at 001673D0), and at the times in
// MSR_UI_SNAP ("12.5,20,27.5") writes the list and a copy of all game memory to
// <MSR_UI_OUT>/snapN.bin, for working out the layout objects and what the game changes when a
// menu opens. Probe only.
#include "msr_cpu.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <execinfo.h>

void msr_log(const char* fmt, ...);
int msr_mem_regions(u32* base, u32* size, int max);

typedef struct { u32 holder, layout; char name[48]; double t; } Lay;
static Lay g_lay[512];
static int g_nlay;
static u32 g_pending[8], g_npending;
static double g_now;

static void copy_name(char* out, u32 safestring) {
    u32 p = rd32(safestring + 4);
    int k = 0;
    if (p >= 0x00100000 && p < 0x40000000)
        for (; k < 47; k++) { u8 ch = rd8(p + k); if (!ch) break; out[k] = (ch >= 32 && ch < 127) ? (char)ch : '?'; }
    out[k] = 0;
}

void F_0044B400(Cpu* __restrict c);
void F_00446304(Cpu* __restrict c);
static int g_want_pause, g_paused;
static u32 g_scene;
// Calls a game function with r0 = arg, keeping the caller's registers (a call from inside a hook).
static void call_game(Cpu* c, void (*fn)(Cpu* __restrict), u32 arg) {
    Cpu saved = *c;
    c->r[0] = arg;
    fn(c);
    *c = saved;
}
void msr_fn_hook(Cpu* c, u32 addr, int after) {
    if (addr == 0x0044B0E0u) {
        if (after) return;
        g_scene = c->r[0];
        if (g_want_pause && !g_paused) {
            if (rd32(g_scene + 0x18) & 4) return;   // the game has paused it itself: leave it alone
            call_game(c, F_0044B400, g_scene);
            g_paused = 1;
            msr_log("ui: port paused the scene %08X (flags now %08X) at %.2f s", g_scene, rd32(g_scene + 0x18), g_now);
        } else if (!g_want_pause && g_paused) {
            call_game(c, F_00446304, g_scene);
            g_paused = 0;
            msr_log("ui: port resumed the scene %08X (flags now %08X) at %.2f s", g_scene, rd32(g_scene + 0x18), g_now);
        }
        return;
    }
    if (addr != 0x001673D0u) {   // extra watched functions (probe runs): r0 and the call stack
        static u32 seen_a[64]; static int seen_n[64], nseen;
        if (after || g_now < 100) return;
        int k0 = 0;
        while (k0 < nseen && seen_a[k0] != addr) k0++;
        if (k0 == nseen) { if (nseen >= 64) return; seen_a[nseen++] = addr; }
        if (seen_n[k0]++ >= 12) return;
        void* pc[24];
        int k = backtrace(pc, 24);
        char** sym = backtrace_symbols(pc, k);
        char line[900]; int o = 0;
        for (int i = 2; i < k && o < 860; i++) { const char* f = sym ? strstr(sym[i], "(F_") : 0; if (f) o += snprintf(line + o, sizeof line - o, " %.10s", f + 1); }
        free(sym);
        msr_log("ui: call %08X r0 %08X (vt %08X, state %02X %02X) r1 %08X at %.2f s from%s", addr, c->r[0], rd32(c->r[0]), rd8(c->r[0] + 0xd), rd8(c->r[0] + 0xe), c->r[1], g_now, line);
        return;
    }
    if (!after) {
        if (g_nlay >= 512) return;
        Lay* l = &g_lay[g_nlay];
        l->holder = c->r[0];
        copy_name(l->name, c->r[1]);
        l->t = g_now;
        if (g_npending < 8) g_pending[g_npending++] = (u32)g_nlay;
        g_nlay++;
    } else if (g_npending) {
        Lay* l = &g_lay[g_pending[--g_npending]];
        l->layout = rd32(l->holder);
        msr_log("ui: layout %s holder %08X layout %08X at %.2f s", l->name, l->holder, l->layout, g_now);
    }
}

// MSR_UI_PLAY=1: once the play screen's base layout (Gm_MainSystemBaseB) is set up, wait for it
// and then: snapshot, tap Items, snapshot, B, snapshot, tap Gear, snapshot, B, snapshot.
extern int msr_touch_down;
extern u16 msr_touch_x, msr_touch_y;
extern u32 msr_buttons;
static void snapshot(int k, double now);
#ifdef MSR_FN_COUNT
u32 msr_fn_counts[0x200000];
#endif
// Calls of each game function since the last window, to <MSR_UI_OUT>/calls<k>.txt (then reset).
static void count_window(int k, double now) {
#ifdef MSR_FN_COUNT
    const char* dir = getenv("MSR_UI_OUT") ? getenv("MSR_UI_OUT") : ".";
    char path[512];
    snprintf(path, sizeof path, "%s/calls%d.txt", dir, k);
    FILE* f = fopen(path, "w");
    if (f) {
        for (u32 i = 0; i < 0x200000; i++) if (msr_fn_counts[i]) fprintf(f, "%08X %u\n", 0x00100000u + i * 4, msr_fn_counts[i]);
        fclose(f);
    }
    memset(msr_fn_counts, 0, sizeof msr_fn_counts);
    msr_log("ui: call counts %d at %.2f s", k, now);
#else
    (void)k; (void)now;
#endif
}

static void play_script(double now) {
    static double base = -1;
    static int done;
    if (!getenv("MSR_UI_PLAY") || done) return;
    if (base < 0) {   // the field's map screen is set up: play has started
        for (int k = 0; k < g_nlay; k++)
            if (!strcmp(g_lay[k].name, "Gm_PinMenuWindow")) { base = now; msr_log("ui: field map set up at %.2f s", now); }
        return;
    }
    double t = now - base;
#ifdef MSR_WATCHA
    {   // just before the menu opens: watch the flags of the process-tree node that pauses (vtable
        // 006F5930, its update delegate 006F7800), found by scanning game memory
        extern u32 msr_watch_addr;
        static int armed;
        if (!armed && t >= 63) {
            armed = 1;
            u32 base_[64], size_[64];
            int r = msr_mem_regions(base_, size_, 64);
            for (int k = 0; k < r; k++) {
                if (base_[k] < 0x14000000u || base_[k] >= 0x1F000000u) continue;
                for (u32 a = base_[k]; a + 0x48 <= base_[k] + size_[k]; a += 4)
                    if (rd32(a) == 0x006F5930u && rd32(a + 0x2C) == 0x006F7800u) {
                        msr_log("ui: node %08X flags %08X", a, rd32(a + 0x44));
                        if (rd32(a + 0x44) == 0) msr_watch_addr = a + 0x44;
                    }
            }
            msr_log("ui: watching %08X", msr_watch_addr);
        }
    }
#endif
    if (t < 60 && fmod(t, 1.5) < 0.15) msr_buttons |= 1;   // A: through the opening talk
    // windows: 66-72 Items open, 76-82 closed, 86-92 Gear open, 96-102 closed
    static const double wins[] = {62, 66, 72, 76, 82, 86, 92, 96, 102};
    static int nw;
    if (nw < 9 && t >= wins[nw]) { count_window(nw, now); if (nw == 2 || nw == 4) snapshot(10 + nw, now); nw++; }
    if (getenv("MSR_UI_PAUSETEST")) {   // the port's pause instead of the Items tap, and a map tap while paused
        g_want_pause = t >= 64 && t < 80;
        if (t >= 70 && t < 70.2) { msr_touch_down = 1; msr_touch_x = 14; msr_touch_y = 14; }
        else if (t >= 60) msr_touch_down = 0;
        if (nw > 4 && t > 90) done = 1;
        return;
    }
    if (t >= 64 && t < 64.2) { msr_touch_down = 1; msr_touch_x = 254; msr_touch_y = 228; }   // Items
    else if (t >= 84 && t < 84.2) { msr_touch_down = 1; msr_touch_x = 124; msr_touch_y = 228; }   // Gear
    else if (t >= 60) msr_touch_down = 0;
    if ((t >= 74 && t < 74.2) || (t >= 94 && t < 94.2)) msr_buttons |= 2;   // B
    if (t > 103) done = 1;
}

void msr_probe_tick(double now) {
    g_now = now;
    play_script(now);
    static double at[16];
    static int n = -1, next;
    if (n < 0) {
        n = 0;
        const char* e = getenv("MSR_UI_SNAP");
        char buf[256];
        snprintf(buf, sizeof buf, "%s", e ? e : "");
        for (char* t = strtok(buf, ","); t && n < 16; t = strtok(0, ",")) at[n++] = atof(t);
    }
    if (next >= n || now < at[next]) return;
    snapshot(next, now);
    next++;
}

static void snapshot(int next, double now) {
    const char* dir = getenv("MSR_UI_OUT") ? getenv("MSR_UI_OUT") : ".";
    char path[512];
    snprintf(path, sizeof path, "%s/snap%d.bin", dir, next);
    FILE* f = fopen(path, "wb");
    if (f) {
        u32 base[64], size[64];
        int r = msr_mem_regions(base, size, 64);
        u32 hdr[2] = {0x50414E53u, (u32)r};
        fwrite(hdr, 4, 2, f);
        for (int k = 0; k < r; k++) { fwrite(&base[k], 4, 1, f); fwrite(&size[k], 4, 1, f); fwrite(g_mem + base[k], 1, size[k], f); }
        fclose(f);
    }
    snprintf(path, sizeof path, "%s/layouts%d.txt", dir, next);
    f = fopen(path, "w");
    if (f) {
        for (int k = 0; k < g_nlay; k++) fprintf(f, "%s %08X %08X %.2f\n", g_lay[k].name, g_lay[k].holder, g_lay[k].layout, g_lay[k].t);
        fclose(f);
    }
    msr_log("ui: snapshot %d at %.2f s (%d layouts)", next, now, g_nlay);
}
