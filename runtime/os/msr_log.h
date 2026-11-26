// MSR-nx: logging and fatal errors.
#pragma once
#include "msr_cpu.h"

void msr_log_open(const char* dir);
void msr_log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void msr_receipt(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
__attribute__((noreturn)) void msr_fatal(Cpu* c, const char* why);
void msr_log_close(void);
extern int msr_log_buffered;   // lines kept in memory until msr_log_pump (the Switch build)
void msr_log_pump(void);

// Speed meter: time spent in the parts of the platform layer that might slow the game down. The
// Switch build writes a line to the receipt every few seconds; the probe prints totals at the end.
#include <time.h>
enum { PERF_TRANSFER, PERF_TEXCOPY, PERF_READBACK, PERF_SURF_UPLOAD, PERF_TEX_UPLOAD, PERF_VERTEX, PERF_GPU_WAIT,
       PERF_PRESENT, PERF_COUNT };
extern unsigned long long msr_perf_ns[PERF_COUNT];
extern unsigned msr_perf_n[PERF_COUNT];
static inline unsigned long long msr_now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (unsigned long long)t.tv_sec * 1000000000ull + (unsigned long long)t.tv_nsec;
}
#define MSR_PERF_BEGIN(id) unsigned long long msr_perf_t0_##id = msr_now_ns()
#define MSR_PERF_END(id) (msr_perf_ns[id] += msr_now_ns() - msr_perf_t0_##id, msr_perf_n[id]++)
void msr_perf_report(double seconds);

// test16 frame ledger: running totals that never reset, read at each of the game's top-screen
// pictures; a slow frame gets a receipt line with what each grew by in it (os/hle_hid_gsp.c).
enum {
    LED_IPC_N, LED_IPC_NS, LED_FS_NS, LED_FS_READS, LED_FS_BYTES, LED_FS_OPENS, LED_DSP_NS, LED_GSP_NS, LED_OTHER_NS,
    LED_IDLE_NS, LED_IDLE_GX_NS, LED_SWITCHES, LED_ALLOCS, LED_THREADS, LED_SLEEPS,
    LED_LAYOUTS, LED_TASKS, LED_LISTS, LED_DRAWS, LED_GX_CMDS, LED_GX_BUSY_NS,
    LED_REC_NS, LED_FLUSHES, LED_SURF_NEW, LED_SURF_RESET, LED_TEX_NEW, LED_TEX_LOADS, LED_TEX_LOAD_NS, LED_TEX_BYTES,
    LED_IMG_INIT, LED_IDESC, LED_XC_BUILD, LED_FS_MISS, LED_FS_NEAR, LED_VS_NEW, LED_POOL_WAIT_NS,
    LED_PRESENT_NS, LED_PRESENT_WAIT_NS, LED_AUDIO_LATE,
    LED_COUNT
};
extern volatile unsigned long long msr_led[LED_COUNT];
static inline void led_add(int i, unsigned long long v) { __atomic_add_fetch(&msr_led[i], v, __ATOMIC_RELAXED); }   // one receipt line for the interval, then resets the meters
