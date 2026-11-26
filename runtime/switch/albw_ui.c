// albw-nx: the game's screens and tasks as the game's code names them (see albw_ui.h).
//
// Layouts: the game's layout setup (001673D0) gets the layout holder in r0 and its name (a
// SafeString, the text pointer at +4) in r1; when it returns the holder's first word is the
// nw::lyt layout. A layout's root pane is at layout+0x10. Panes (nw::lyt for this game, worked out
// from cloud run memory, 2026-11-25): +0x10 child count, +0x14 first child link (link = pane+4,
// next link at link+0), +0x3C size w h, +0x44 flags (bit 0 visible), +0x48 global matrix (3x4,
// translation at +0x54 and +0x64, y up, origin at the screen centre), +0x80 name. Bounding panes
// (the touch areas of buttons) have vtable 006F01C0.
//
// Tasks: the game's task setup (0048D088) gets the task in r0. A task's name pointer is at +0x28;
// its update node is at +0x6C (tag: vtable 006F5930, delegate vtable 006F7800 at +0x2C) and the
// node's pause flags at +0x44: bit 0 skips the task's own update, bit 1 everything under it. When
// the game opens its Items or Gear screen it sets TaskMainGame's flags to 3 and back to 0 on close
// (cloud runs 5 and 15). The port does the same while its bottom screen page is up.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <switch.h>
#include "albw_ui.h"
#include "msr_log.h"

typedef struct { u32 holder, layout; char name[40]; } Lay;
static Lay g_lay[256];
static int g_nlay;
static struct { u32 holder, sp; char name[40]; } g_lay_pend[8];
static int g_nlay_pend;
static u32 g_task[512];
static int g_ntask, g_task_next;
static struct { u32 task, sp; } g_task_pend[8];
static int g_ntask_pend;

static Mutex g_lock;
static UiTarget g_tgt[64];
static int g_ntgt;
static volatile int g_page, g_pause_mode = 2, g_gameplay;
static int g_paused_by_us;
static u32 g_last_set;
static u32 g_main_task;
static unsigned g_title_gen, g_task_gen[512];   // the title count when each task was set up
static u8 g_task_named[512];   // test16: its name went to the receipt

int msr_mem_page_ok(u32 addr);   // os/mem.c: the page is mapped (game pointers are checked before every read)
static int ok(u32 a, u32 n) {
    if (a < 0x00100000u || a >= 0x20000000u || n > 0x1000 || a + n < a || a + n > 0x20000000u) return 0;
    return msr_mem_page_ok(a) && msr_mem_page_ok(a + n - 1);
}
static u32 rd(u32 a) { return ok(a, 4) ? rd32(a) : 0; }
static int is_code(u32 v) { return v >= 0x00100000u && v < 0x00800000u; }   // a vtable (game code and data)
static int str_at(u32 p, char* out, int cap) {
    int k = 0;
    if (!ok(p, (u32)cap)) { out[0] = 0; return 0; }
    for (; k < cap - 1; k++) { u8 ch = rd8(p + k); if (!ch) break; if (ch < 32 || ch >= 127) { k = 0; break; } out[k] = (char)ch; }
    out[k] = 0;
    return k;
}

void msr_fn_hook(Cpu* c, u32 addr, int after) {
    if (addr == 0x001673D0u) {
        if (!after) {   // the name: the SafeString in r1 (its text pointer at +4)
            if (g_nlay_pend >= 8) return;
            g_lay_pend[g_nlay_pend].holder = c->r[0];
            g_lay_pend[g_nlay_pend].sp = c->r[13];
            str_at(rd(c->r[1] + 4), g_lay_pend[g_nlay_pend].name, 40);
            g_nlay_pend++;
            return;
        }
        // this call's entry (its stack pointer: another game thread may have entered meanwhile)
        int e = -1;
        for (int k = g_nlay_pend - 1; k >= 0; k--) if (g_lay_pend[k].sp == c->r[13]) { e = k; break; }
        if (e < 0) return;
        u32 holder = g_lay_pend[e].holder;
        char name[40];
        memcpy(name, g_lay_pend[e].name, sizeof name);
        g_lay_pend[e] = g_lay_pend[--g_nlay_pend];
        if (!strncmp(name, "Mn_Title", 8)) { g_main_task = 0; g_title_gen++; }   // back at the title: the old play's tasks are gone
        int slot = -1;
        for (int k = 0; k < g_nlay; k++) if (g_lay[k].holder == holder) slot = k;
        if (slot < 0 && g_nlay < 256) slot = g_nlay++;
        for (int k = 0; slot < 0 && k < g_nlay; k++) if (rd(g_lay[k].holder) != g_lay[k].layout) slot = k;   // full: a layout that is gone
        if (slot < 0) return;
        led_add(LED_LAYOUTS, 1);
        g_lay[slot].holder = holder;
        g_lay[slot].layout = rd(holder);
        snprintf(g_lay[slot].name, sizeof g_lay[slot].name, "%s", name);
        static int logged;
        if (logged < 200) { logged++; msr_receipt("ui: the game set up layout %s", name[0] ? name : "(no name)"); }
        return;
    }
    if (addr == 0x0048D088u) {
        if (!after) { if (g_ntask_pend < 8) { g_task_pend[g_ntask_pend].task = c->r[0]; g_task_pend[g_ntask_pend].sp = c->r[13]; g_ntask_pend++; } return; }
        int e = -1;
        for (int k = g_ntask_pend - 1; k >= 0; k--) if (g_task_pend[k].sp == c->r[13]) { e = k; break; }
        if (e < 0) return;
        u32 t = g_task_pend[e].task;
        led_add(LED_TASKS, 1);
        g_task_pend[e] = g_task_pend[--g_ntask_pend];
        for (int k = 0; k < g_ntask; k++) if (g_task[k] == t) { g_task_gen[k] = g_title_gen; g_task_named[k] = 0; return; }
        if (g_ntask < 512) { g_task_gen[g_ntask] = g_title_gen; g_task_named[g_ntask] = 0; g_task[g_ntask++] = t; }
        else { g_task_gen[g_task_next] = g_title_gen; g_task_named[g_task_next] = 0; g_task[g_task_next] = t; g_task_next = (g_task_next + 1) % 512; }
    }
}

static int task_ok(u32 t, const char* want) {
    u32 node = t + 0x6C;
    if (rd(node) != 0x006F5930u || rd(node + 0x2C) != 0x006F7800u) return 0;
    char name[32];
    str_at(rd(t + 0x28), name, sizeof name);
    return !strcmp(name, want);
}

static u32 find_main_task(void) {
    if (g_main_task && task_ok(g_main_task, "TaskMainGame")) return g_main_task;
    g_main_task = 0;
    for (int k = 0; k < g_ntask; k++)   // only tasks set up since the title was last shown (older ones are freed)
        if (g_task_gen[k] == g_title_gen && task_ok(g_task[k], "TaskMainGame")) { g_main_task = g_task[k]; break; }
    return g_main_task;
}

// ---- the bottom screen's buttons --------------------------------------------------------------
static UiTarget g_work[64];
static int g_nwork, g_budget;
static void walk(const char* lay, u32 pane, int depth) {
    if (depth > 14 || g_nwork >= 64 || --g_budget < 0 || !ok(pane, 0x98) || !is_code(rd32(pane))) return;
    if (!(rd8(pane + 0x44) & 1)) return;   // hidden: and everything under it
    // test16: see-through (its alpha or the alpha it gets from above is 0): the game keeps the Items
    // screen's panel visible but fully transparent while it is closed (cloud run 5 memory: bytes
    // +0x45 and +0x46 are 00 closed, FF open), and run027's highlight landed on those slots
    if (!rd8(pane + 0x45) || !rd8(pane + 0x46)) return;
    if (rd32(pane) == 0x006F01C0u) {   // a bounding pane: a touch area
        float m00, m11, tx, ty, w, h;
        u32 v;
        v = rd32(pane + 0x48); memcpy(&m00, &v, 4);
        v = rd32(pane + 0x5C); memcpy(&m11, &v, 4);
        v = rd32(pane + 0x54); memcpy(&tx, &v, 4);
        v = rd32(pane + 0x64); memcpy(&ty, &v, 4);
        v = rd32(pane + 0x3C); memcpy(&w, &v, 4);
        v = rd32(pane + 0x40); memcpy(&h, &v, 4);
        if (m00 < 0) m00 = -m00;
        if (m11 < 0) m11 = -m11;
        w *= m00; h *= m11;
        float cx = 160 + tx, cy = 120 - ty;
        // test16: big touch surfaces (the whole map, the pin area) are not buttons: touch only
        if (w >= 6 && h >= 6 && w <= 200 && h <= 150 && cx >= 0 && cx < 320 && cy >= 0 && cy < 240) {
            UiTarget* t = &g_work[g_nwork];
            t->x = (short)(cx - w / 2); t->y = (short)(cy - h / 2); t->w = (short)w; t->h = (short)h;
            int dup = 0;
            for (int k = 0; k < g_nwork; k++) {
                UiTarget* o = &g_work[k];
                int dx = (o->x + o->w / 2) - (t->x + t->w / 2), dy = (o->y + o->h / 2) - (t->y + t->h / 2);
                if (dx < 9 && dx > -9 && dy < 9 && dy > -9) dup = 1;   // the same button twice (a part and its frame)
            }
            if (!dup) {
                snprintf(t->layout, sizeof t->layout, "%s", lay);
                char pn[24];
                str_at(pane + 0x80, pn, sizeof pn);
                memcpy(t->pane, pn, sizeof t->pane);
                g_nwork++;
            }
        }
    }
    u32 n = rd32(pane + 0x10), link = rd32(pane + 0x14), head = pane + 0x14;
    for (u32 i = 0; i < n && i < 128 && link && link != head && g_budget > 0; i++) {
        walk(lay, link - 4, depth + 1);
        link = rd(link);
    }
}

static void build_targets(void) {
    g_nwork = 0;
    g_budget = 3000;   // panes looked at per build, whatever the trees hold
    for (int k = 0; k < g_nlay; k++) {
        const char* nm = g_lay[k].name;
        size_t L = strlen(nm);
        // the bottom screen's own layouts (names end in B; Cm_ ones are system bits: HOME, skip),
        // and the field map's, which the game names without the B (run027: the map's zoom, Maiamai
        // and world switch never got a highlight)
        static const char* k_map[] = {"Gm_FieldMap", "Gm_PinMenuWindow", "Gm_WarpChoices", "Gm_AreaMapArrow", "Gm_Pin", "Gm_PinSticked", "Gm_KMapLight", "Gm_KMapDark"};
        int map = 0;
        for (unsigned j = 0; j < sizeof k_map / sizeof k_map[0]; j++) if (!strcmp(nm, k_map[j])) map = 1;
        if (!map && (L < 2 || nm[L - 1] != 'B' || !strncmp(nm, "Cm_", 3))) continue;
        u32 lay = rd(g_lay[k].holder);
        if (lay != g_lay[k].layout || !ok(lay, 0x20) || !is_code(rd32(lay))) continue;   // gone
        walk(nm, rd(lay + 0x10), 0);
    }
    mutexLock(&g_lock);
    memcpy(g_tgt, g_work, sizeof g_work);
    g_ntgt = g_nwork;
    mutexUnlock(&g_lock);
    // the receipt: each new set of buttons once (what the highlight offers)
    static u32 last;
    u32 h = 2166136261u;
    for (int k = 0; k < g_nwork; k++) h = (h ^ (u32)(g_work[k].x * 7919 + g_work[k].y * 31 + g_work[k].w)) * 16777619u;
    static int logged;
    if (h != last && logged < 40) {
        last = h;
        logged++;
        msr_receipt("ui: bottom screen buttons (%d):", g_nwork);
        for (int k = 0; k < g_nwork; k++)
            msr_receipt("  %s %s at %d,%d size %dx%d", g_work[k].layout, g_work[k].pane, g_work[k].x, g_work[k].y, g_work[k].w, g_work[k].h);
    }
}

// Once per 3DS frame, on the game's side (between its threads).
void albw_ui_tick(void) {
    {   // test16: each task's name once it has one (what the game sets up when you enter an area)
        static int logged;
        for (int k = 0; k < g_ntask && logged < 400; k++) {
            if (g_task_named[k] || g_task_gen[k] != g_title_gen) continue;   // set up before the last title screen: may be gone
            char nm[32];
            str_at(rd(g_task[k] + 0x28), nm, sizeof nm);
            if (!nm[0]) continue;
            g_task_named[k] = 1;
            logged++;
            msr_receipt("ui: the game set up task %s", nm);
        }
    }
    u32 t = find_main_task();
    int was = g_gameplay;
    g_gameplay = t != 0;
    if (g_gameplay != was) msr_receipt("ui: play %s (TaskMainGame %s)", g_gameplay ? "started" : "ended", g_gameplay ? "found" : "gone");
    u32 node = t + 0x6C;
    if (t && !ok(node + 0x44, 4)) t = 0;
    int want = t && g_page && g_pause_mode;
    if (want) {
        u32 f = rd32(node + 0x44);
        u32 set = g_pause_mode == 2 ? 3 : 1;
        if (f == 0 || (g_paused_by_us && (f == 1 || f == 3) && f != set && f == g_last_set)) {   // never over the game's own flags; again after the game cleared them (its menu closed); a new pause mode at once
            wr32(node + 0x44, set);
            g_last_set = set;
            if (!g_paused_by_us) msr_receipt("ui: paused the game's TaskMainGame (flags %u)", set);
            g_paused_by_us = 1;
        }
    } else if (g_paused_by_us) {
        if (t && (rd32(node + 0x44) == 1 || rd32(node + 0x44) == 3)) wr32(node + 0x44, 0);
        g_paused_by_us = 0;
        msr_receipt("ui: resumed the game's TaskMainGame");
    }
    if (g_page) build_targets();
}

int albw_ui_gameplay(void) { return g_gameplay; }
void albw_ui_set_page(int open) { g_page = open; }
void albw_ui_set_pause_mode(int mode) { g_pause_mode = mode; }
int albw_ui_targets(UiTarget* out, int max) {
    mutexLock(&g_lock);
    int n = g_ntgt < max ? g_ntgt : max;
    memcpy(out, g_tgt, n * sizeof *out);
    mutexUnlock(&g_lock);
    return n;
}
