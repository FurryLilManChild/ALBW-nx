// MSR-nx: srv: and APT services.
//
// APT command numbers and replies follow fearkov/zakuro (MIT) apt.rs and 3dbrew "NS and APT
// Services". The game is the only application: no applets, no sleep, no home menu.
#include <string.h>
#include "hle.h"
#include "msr_log.h"

#define APT_SIGNAL_WAKEUP 1u
#define ERR_NO_PARAMETER  0xC8A0CFFCu

static u32 g_lock, g_notify_event, g_param_event;
static int g_param_pending;
static u32 g_param_dest;
// A parameter for the game from a library applet (test15: the software keyboard). The Wakeup
// parameter at start has sender 0 and no buffer.
static u32 g_param_sender, g_param_cmd = APT_SIGNAL_WAKEUP, g_param_size, g_param_handle;
static u8 g_param_buf[0x400];

static void queue_param(u32 sender, u32 cmd, const u8* buf, u32 size) {
    g_param_handle = 0;
    g_param_sender = sender;
    g_param_cmd = cmd;
    g_param_size = size > sizeof g_param_buf ? sizeof g_param_buf : size;
    if (g_param_size) memcpy(g_param_buf, buf, g_param_size);
    g_param_pending = 1;
    k_signal(g_param_event);
}

// The 3DS software keyboard (library applet 0x401), shown as the Switch's own keyboard
// (switch/main_nx.c msr_keyboard). Its parameter block is libctru's SwkbdState (0x400 bytes, the
// field offsets from libctru swkbd.h): num_buttons_m1 +0x04, max_text_len +0x20, hint_text +0x90,
// initial_text_offset +0x120, result +0x138, text_offset +0x144, text_length +0x148. The text
// goes into the shared memory block the game passes (UTF-16), at text_offset.
int msr_keyboard(const u16* hint, const u16* initial, int max_len, u16* out, int cap) __attribute__((weak));
static void run_keyboard(u8* st, u32 shared) {
    u32 nb = 0, max_len = 0, ioff = 0;
    memcpy(&nb, st + 0x04, 4);
    u16 ml = 0; memcpy(&ml, st + 0x20, 2); max_len = ml ? ml : 16;
    memcpy(&ioff, st + 0x120, 4);
    u16 hint[66] = {0}, init[256] = {0}, out[256] = {0};
    memcpy(hint, st + 0x90, 130);
    if (shared && (int)ioff >= 0) for (u32 k = 0; k < 255 && k < max_len; k++) { init[k] = (u16)rd16(shared + ioff + 2 * k); if (!init[k]) break; }
    int n = msr_keyboard ? msr_keyboard(hint, init, (int)max_len, out, 255) : -1;
    int ok = n >= 0;
    if (!ok) { n = 0; while (n < 255 && init[n]) { out[n] = init[n]; n++; } }   // cancelled: the name stays as it was
    if ((u32)n > max_len) n = (int)max_len;
    if (shared) { for (int k = 0; k < n; k++) wr16(shared + 2 * k, out[k]); wr16(shared + 2 * n, 0); }
    s32 result = nb == 0 ? 0 : nb == 1 ? (ok ? 2 : 1) : (ok ? 5 : 3);   // SWKBD_D0_CLICK; D1 right/left; D2 right/left
    s32 toff = 0; u16 tlen = (u16)n;
    memcpy(st + 0x138, &result, 4);
    memcpy(st + 0x144, &toff, 4);
    memcpy(st + 0x148, &tlen, 2);
    msr_receipt("apt: software keyboard %s (%d characters)", ok ? "confirmed" : msr_keyboard ? "cancelled" : "not available", n);
}
static u32 g_cpu_limit;

void ipc_reply(Ipc* q, const u32* words, int n) {
    ipc_set(q, 0, IPC_HDR(q->cmd, n + 1, 0));
    ipc_set(q, 1, 0);
    for (int k = 0; k < n; k++) ipc_set(q, 2 + k, words[k]);
}

void ipc_error(Ipc* q, u32 result) {
    ipc_set(q, 0, IPC_HDR(q->cmd, 1, 0));
    ipc_set(q, 1, result);
}

int svc_srv(Ipc* q) {
    switch (q->cmd) {
    case 0x0001:  // RegisterClient
        ipc_reply(q, 0, 0);
        return 1;
    case 0x0002: {  // EnableNotification -> semaphore handle
        u32 h = k_new(OBJ_SEMAPHORE, "srv:notify");
        ipc_set(q, 0, IPC_HDR(0x0002, 1, 2));
        ipc_set(q, 1, 0);
        ipc_set(q, 2, 0x0);   // copy-handle descriptor, one handle
        ipc_set(q, 3, h);
        return 1;
    }
    case 0x0005: {  // GetServiceHandle(name[8], length, flags)
        char name[9] = {0};
        for (int k = 0; k < 8; k++) name[k] = (char)rd8(q->buf + 4 + k);
        u32 h = k_new(OBJ_SESSION, name);
        {   // each service once: the game opens some every frame (APT:A, 100 lines a second)
            static char seen[32][9];
            static int nseen;
            int known = 0;
            for (int k = 0; k < nseen; k++) if (!strcmp(seen[k], name)) known = 1;
            if (!known) {
                if (nseen < 32) strcpy(seen[nseen++], name);
                msr_receipt("service: %s -> handle %X (opened again later without a line)", name, h);
            }
        }
        ipc_set(q, 0, IPC_HDR(0x0005, 1, 2));
        ipc_set(q, 1, 0);
        ipc_set(q, 2, 0x10);  // move-handle descriptor, one handle
        ipc_set(q, 3, h);
        return 1;
    }
    }
    return 0;
}

int svc_apt(Ipc* q) {
    switch (q->cmd) {
    case 0x0001: {  // GetLockHandle(flags) -> attributes, power state, lock mutex
        if (!g_lock) g_lock = k_new(OBJ_MUTEX, "APT:lock");
        ipc_set(q, 0, IPC_HDR(0x0001, 3, 2));
        ipc_set(q, 1, 0);
        ipc_set(q, 2, ipc_get(q, 1));
        ipc_set(q, 3, 0);
        ipc_set(q, 4, 0);       // copy handles, one
        ipc_set(q, 5, g_lock);
        return 1;
    }
    case 0x0002: {  // Initialize(app id, attributes) -> notification and parameter events
        g_notify_event = k_new(OBJ_EVENT, "APT:notify");
        g_param_event = k_new(OBJ_EVENT, "APT:param");
        // The application starts by receiving a Wakeup parameter.
        g_param_sender = 0; g_param_cmd = APT_SIGNAL_WAKEUP; g_param_size = 0; g_param_handle = 0;
        g_param_pending = 1;
        g_param_dest = ipc_get(q, 1);
        k_signal(g_param_event);
        ipc_set(q, 0, IPC_HDR(0x0002, 1, 3));
        ipc_set(q, 1, 0);
        ipc_set(q, 2, 0x04000000);  // copy handles, two
        ipc_set(q, 3, g_notify_event);
        ipc_set(q, 4, g_param_event);
        return 1;
    }
    case 0x0003: case 0x0004: case 0x0015: case 0x0017: case 0x0019: case 0x001B: case 0x001F:
    case 0x003E: case 0x003F: case 0x0043: case 0x0055:
        ipc_reply(q, 0, 0);
        return 1;
    case 0x0005: {  // GetAppletManInfo
        u32 w[4] = {0, 0, 0x101, 0x300};
        ipc_reply(q, w, 4);
        return 1;
    }
    case 0x0006: {  // GetAppletInfo -> title id, media, registered, loaded, attributes
        u32 w[6] = {0x000EC300u, 0x00040000u, 0, 1, 1, 0};
        ipc_reply(q, w, 6);
        return 1;
    }
    case 0x0009: {  // IsRegistered(app id)
        u32 app = ipc_get(q, 1);
        u32 w[1] = {app != 0x200};  // no library applet is ever loaded
        ipc_reply(q, w, 1);
        return 1;
    }
    case 0x000B: {  // InquireNotification -> none
        u32 w[1] = {0};
        ipc_reply(q, w, 1);
        return 1;
    }
    case 0x000D: case 0x000E: {  // ReceiveParameter / GlanceParameter
        if (!g_param_pending) {
            ipc_error(q, ERR_NO_PARAMETER);
            return 1;
        }
        if (q->cmd == 0x000D) g_param_pending = 0;
        // The static buffer descriptor the caller set up is in its TLS at 0x180.
        u32 ptr = rd32(q->c->tls + 0x184), room = rd32(q->c->tls + 0x180) >> 14;
        u32 size = g_param_size < room ? g_param_size : room;
        for (u32 k = 0; k < size; k++) wr8(ptr + k, g_param_buf[k]);
        ipc_set(q, 0, IPC_HDR(q->cmd, 4, 4));
        ipc_set(q, 1, 0);
        ipc_set(q, 2, g_param_sender);     // sender
        ipc_set(q, 3, g_param_cmd);        // signal
        ipc_set(q, 4, size);               // size
        ipc_set(q, 5, 0x10);               // move handle
        ipc_set(q, 6, g_param_handle);     // the Response's screen capture block (keyboard), else none
        ipc_set(q, 7, (size << 14) | 0x2); // static buffer descriptor, id 0
        ipc_set(q, 8, ptr);
        if (g_param_sender) msr_receipt("apt: parameter %u from applet %X (%u bytes)", g_param_cmd, g_param_sender, size);
        else msr_receipt("apt: delivered the Wakeup parameter (to %X)", g_param_dest);
        return 1;
    }
    case 0x000C: {  // SendParameter(src, dst, signal, size, handle, buffer): the keyboard's screen hand-over
        u32 dst = ipc_get(q, 2), sig = ipc_get(q, 3), size = ipc_get(q, 4), buf = ipc_get(q, 8);
        if (dst == 0x401 && sig == 2) {   // Request: the applet answers with Response and a memory block for
            // the game's screen capture, sized by the capture info's first word (Citra's applets do this)
            u32 cap = size >= 4 && buf ? rd32(buf) : 0;
            if (cap == 0 || cap > 0x400000) cap = 0x80000;
            queue_param(0x401, 3, 0, 0);
            u32 h = k_new(OBJ_MEMBLOCK, "apt:capture");
            KObject* o = k_get(h);
            if (o) o->size = (cap + 0xFFF) & ~0xFFFu;
            g_param_handle = h;
        }
        ipc_reply(q, 0, 0);
        return 1;
    }
    case 0x0018:  // PrepareToStartLibraryApplet
        ipc_reply(q, 0, 0);
        return 1;
    case 0x001E: {  // StartLibraryApplet(app id, size, handle, buffer)
        u32 app = ipc_get(q, 1), size = ipc_get(q, 2), h = ipc_get(q, 4), buf = ipc_get(q, 6);
        u8 st[0x400] = {0};
        u32 n = size < sizeof st ? size : sizeof st;
        for (u32 k = 0; k < n; k++) st[k] = (u8)rd8(buf + k);
        if (app == 0x401 && n == 0x400) {
            KObject* o = k_get(h);
            run_keyboard(st, o ? o->addr : 0);
        } else msr_receipt("apt: library applet %X asked for (%u bytes): returned at once", app, size);
        ipc_reply(q, 0, 0);
        queue_param(app, 10, st, n);   // WakeupByExit with the applet's block
        return 1;
    }
    case 0x000F: {  // CancelParameter
        g_param_pending = 0;
        u32 w[1] = {1};
        ipc_reply(q, w, 1);
        return 1;
    }
    case 0x0035: case 0x0046: case 0x0047: {
        u32 w[2] = {0, 0};
        ipc_reply(q, w, 2);
        return 1;
    }
    case 0x004B: {  // AppletUtility
        u32 w[1] = {0};
        ipc_reply(q, w, 1);
        return 1;
    }
    case 0x004F:  // SetAppCpuTimeLimit
        g_cpu_limit = ipc_get(q, 2);
        ipc_reply(q, 0, 0);
        return 1;
    case 0x0050: {
        u32 w[1] = {g_cpu_limit};
        ipc_reply(q, w, 1);
        return 1;
    }
    case 0x0056: {
        u32 w[1] = {1};
        ipc_reply(q, w, 1);
        return 1;
    }
    case 0x0058: {  // GetProgramId
        u32 w[2] = {0x000EC300u, 0x00040000u};
        ipc_reply(q, w, 2);
        return 1;
    }
    case 0x0101: case 0x0102: {  // CheckNew3DSApp / CheckNew3DS: an original 3DS
        u32 w[1] = {0};
        ipc_reply(q, w, 1);
        return 1;
    }
    case 0x0103: {  // GetTargetPlatform
        u32 w[1] = {1};
        ipc_reply(q, w, 1);
        return 1;
    }
    }
    return 0;
}
