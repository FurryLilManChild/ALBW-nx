// albw-nx probe: which game functions write PICA draw commands (MSR_WATCH builds only).
// msr_watch_store runs on every guest store of a draw command header (register 0x22E or 0x22F);
// it counts the C call stack (the recompiled functions F_xxxxxxxx are real C functions, so the C
// stack is the guest call stack) and msr_watch_report writes the most common stacks.
#ifdef MSR_WATCH
#include <execinfo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef uint32_t u32;
#define DEPTH 14
#define SLOTS 4096
typedef struct { void* pc[DEPTH]; int n; unsigned count; u32 value, addr; } Stack;
static Stack g_st[SLOTS];
static unsigned g_hits;
void msr_watch_store(u32 a, u32 v) {
    void* pc[DEPTH + 1];
    int n = backtrace(pc, DEPTH + 1) - 1;   // skip ourselves
    if (n <= 0) return;
    g_hits++;
    u32 h = 2166136261u;
    for (int k = 0; k < n; k++) h = (h ^ (u32)(uintptr_t)pc[k + 1]) * 16777619u;
    for (u32 i = 0; i < SLOTS; i++) {
        Stack* s = &g_st[(h + i) % SLOTS];
        if (!s->count) { memcpy(s->pc, pc + 1, sizeof(void*) * n); s->n = n; s->count = 1; s->value = v; s->addr = a; return; }
        if (s->n == n && !memcmp(s->pc, pc + 1, sizeof(void*) * n)) { s->count++; return; }
    }
}
static int by_count(const void* a, const void* b) { return (int)((const Stack*)b)->count - (int)((const Stack*)a)->count; }
void msr_watch_report(const char* path) {
    FILE* f = fopen(path, "w");
    if (!f) return;
    qsort(g_st, SLOTS, sizeof(Stack), by_count);
    fprintf(f, "draw header stores: %u\n", g_hits);
    for (int i = 0; i < 40 && g_st[i].count; i++) {
        fprintf(f, "== %u stores (value %08X at %08X)\n", g_st[i].count, g_st[i].value, g_st[i].addr);
        char** sym = backtrace_symbols(g_st[i].pc, g_st[i].n);
        for (int k = 0; k < g_st[i].n; k++) fprintf(f, "  %s\n", sym ? sym[k] : "?");
        free(sym);
    }
    fclose(f);
}
#endif

#ifdef MSR_WATCHA
// One watched word (MSR_WATCH_ADDR, hex): each store that changes it is logged with its stack.
#include <execinfo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
typedef uint32_t u32w;
u32w msr_watch_addr = 1;   // never a real (aligned) address until set
extern unsigned char* g_mem;
void msr_log(const char* fmt, ...);
__attribute__((constructor)) static void watch_init(void) {
    const char* e = getenv("MSR_WATCH_ADDR");
    if (e) msr_watch_addr = (u32w)strtoul(e, 0, 16) & ~3u;
}
void msr_watch_hit(u32w a, u32w v, int size) {
    static int logged;
    u32w old = 0;
    memcpy(&old, g_mem + (a & ~3u), 4);
    u32w nw = old;
    memcpy((unsigned char*)&nw + (a & 3), &v, size);
    if (nw == old || logged >= 60) return;
    logged++;
    void* pc[16];
    int n = backtrace(pc, 16);
    char** sym = backtrace_symbols(pc, n);
    char line[1200]; int o = 0;
    for (int k = 1; k < n && o < 1100; k++) {
        const char* s = sym ? sym[k] : "?";
        const char* f = strstr(s, "(F_");
        o += snprintf(line + o, sizeof line - o, " %.*s", f ? 10 : 12, f ? f + 1 : s);
    }
    free(sym);
    msr_log("watch: %08X %08X -> %08X by%s", a & ~3u, old, nw, line);
}
#endif
