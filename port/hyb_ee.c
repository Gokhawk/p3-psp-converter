/* hyb_ee.c: the EE kernel / Sony library calls the game C makes, answered on the PSP (M3).
   SIF/IOP/CD boot calls report success (no IOP on the PSP: the IOP services get native replacements one by one),
   EE timers count PSP time, INTC handlers are recorded, libpad reads sceCtrl.
   Pad mapping and return values after persona4-psp port/pad.c (MIT, third_party/persona4-psp/LICENSE). */
#include <pspkernel.h>
#include <pspctrl.h>
#include <string.h>
#include <stdio.h>
#include "hyb_layout.h"

void hyb_log(const char *fmt, ...);
const char *hyb_base_dir(void);

/* ---- EE timers: 16-bit COUNT like the hardware (eeregs.h patches); the rate follows MODE.CLKS:
   0 BUSCLK 147.456 MHz, 1 BUSCLK/16, 2 BUSCLK/256, 3 H-blank (NTSC 15734.264 Hz; kwlnUpdate sets T0_MODE 0x83) ---- */
volatile unsigned int hyb_ee_timer_reg[8];  /* T0 COUNT MODE COMP HOLD, T1 COUNT MODE COMP HOLD */
static unsigned long long timer_base_us[2];
static unsigned int timer_base_value[2];

static unsigned long long ticks_since(int t)
{
    static const unsigned long long milli_hz[4] = { 147456000000ull, 9216000000ull, 576000000ull, 15734264ull };
    unsigned long long us = sceKernelGetSystemTimeWide() - timer_base_us[t];
    return us * milli_hz[hyb_ee_timer_reg[t * 4 + 1] & 3] / 1000000000ull;
}

unsigned int hyb_ee_timer_count(int t)
{
    t &= 1;
    return (unsigned int)(timer_base_value[t] + ticks_since(t)) & 0xFFFFu;
}

void hyb_ee_timer_set(int t, unsigned int value)
{
    t &= 1;
    timer_base_us[t] = sceKernelGetSystemTimeWide();
    timer_base_value[t] = value & 0xFFFFu;
}

/* ---- INTC: handlers are kept; the vsync/timer causes are raised by the port's frame loop when it needs them ---- */
typedef int (*IntcHandler)(int cause);
static struct { IntcHandler fn; void *arg; int cause; } intc[16];
static unsigned intc_enabled;

int AddIntcHandler(int cause, IntcHandler fn, int next)
{
    for (int i = 0; i < 16; i++)
        if (!intc[i].fn) {
            intc[i].fn = fn, intc[i].cause = cause;
            hyb_log("AddIntcHandler cause %d -> %p (id %d)\n", cause, fn, i + 1);
            return i + 1;
        }
    return -1;
}

int RemoveIntcHandler(int cause, int id)
{
    if (id >= 1 && id <= 16)
        intc[id - 1].fn = 0;
    return 0;
}

int EnableIntc(int cause) { intc_enabled |= 1u << (cause & 31); return 1; }
int DisableIntc(int cause) { intc_enabled &= ~(1u << (cause & 31)); return 1; }

void hyb_raise_intc(int cause)
{
    if (!(intc_enabled & (1u << cause)))
        return;
    for (int i = 0; i < 16; i++)
        if (intc[i].fn && intc[i].cause == cause)
            intc[i].fn(cause);
}

void ExitHandler(void) {}

/* ---- SIF / IOP: no IOP; boot calls succeed ---- */
void sceSifInitRpc(unsigned int mode) {}
int sceSifInitIopHeap(void) { return 0; }
int sceSifRebootIop(const char *img) { hyb_log("sceSifRebootIop %s\n", img ? img : "-"); return 1; }
int sceSifSyncIop(void) { return 1; }
int sceSifLoadModule(const char *path, int argc, const char *argv)
{
    static int id = 0x100;
    hyb_log("sceSifLoadModule %s\n", path ? path : "-");
    return id++;
}
unsigned int sceSifSetDma(void *dma, int count) { return 1; }
int sceSifDmaStat(unsigned int id) { return -1; /* finished */ }

/* SIF RPC (P3 libkernl 0x507050 sceSifBindRpc, 0x507230 sceSifCallRpc, 0x507430 sceSifCheckStatRpc; the decomp's
   family names are guesses). No IOP: a bind succeeds at once by giving the client a nonzero server (client+0x24,
   which the binders poll), a call does nothing and never stays busy. Callers that need answers get native code. */
static unsigned int hyb_rpc_server[16];
int func_00507050(void *client, unsigned int rpc, int mode)
{
    static int logged;
    if (logged++ < 16)
        hyb_log("sceSifBindRpc %x\n", rpc);
    ((void **)client)[9] = hyb_rpc_server;
    return 0;
}
int func_00507230(void *client, int fno, int mode, void *send, int ssize, void *recv, int rsize, void *end, void *param)
{
    static int logged;
    if (logged++ < 32)
        hyb_log("sceSifCallRpc fno %d send %d recv %d\n", fno, ssize, rsize);
    if (end)
        ((void (*)(void *))end)(param);
    return 0;
}
int func_00507430(void *client) { return 0; }

/* ---- libcdvd boot calls (file reads go to the port's file layer) ---- */
int sceCdInit(int mode) { return 1; }
int sceCdMmode(int media) { return 1; }
int sceCdDiskReady(int mode) { return 2; /* SCECdComplete */ }

/* ---- DBC / memory card 2 boot calls ---- */
int sceDbcInit(void) { return 1; }
int sceMc2Init(int mode) { return 0; }
int sceMc2CreateSocket(int a, int b) { return 0; }

/* ---- EE kernel ---- */
void FlushCache(int mode) { sceKernelDcacheWritebackInvalidateAll(); }

/* ---- libpad on sceCtrl: port 0 a DualShock 2 in analog mode, port 1 empty ---- */
enum { PAD_STABLE = 6, PAD_DISCONNECTED = 0, MODE_ANALOG = 0x73 };
static const struct { unsigned psp; unsigned char bit; } byte2[] = {
    { PSP_CTRL_SELECT, 0x01 }, { PSP_CTRL_START, 0x08 }, { PSP_CTRL_UP, 0x10 }, { PSP_CTRL_RIGHT, 0x20 },
    { PSP_CTRL_DOWN, 0x40 }, { PSP_CTRL_LEFT, 0x80 },
};
static const struct { unsigned psp; unsigned char bit; } byte3[] = {
    { PSP_CTRL_LTRIGGER, 0x04 }, { PSP_CTRL_RTRIGGER, 0x08 }, { PSP_CTRL_TRIANGLE, 0x10 }, { PSP_CTRL_CIRCLE, 0x20 },
    { PSP_CTRL_CROSS, 0x40 }, { PSP_CTRL_SQUARE, 0x80 },
};

int scePadInit(int mode) { return 1; }
int scePadPortOpen(int port, int slot, void *addr) { return 1; }
int scePadGetState(int port, int slot) { return port == 0 ? PAD_STABLE : PAD_DISCONNECTED; }
int scePadSetMainMode(int port, int slot, int mode, int lock) { return 1; }
int scePadInfoAct(int port, int slot, int actuator, int term) { return 0; }
int scePadSetActAlign(int port, int slot, const unsigned char *data) { return 1; }
int scePadSetActDirect(int port, int slot, const unsigned char *data) { return 1; }
int scePadGetReqState(int port, int slot) { return 0; }

/* Test input for PPSSPP's headless runs: <game dir>/hybpress.txt, lines "start_ms length_ms psp_buttons_hex" (time since
   the first pad read). No file, no effect: the PSP build reads only the real buttons. */
#ifdef HYB_BTLTEST
enum { PRESS_MOST = 4096, PRESS_TEXT = 80 * 1024 }; /* 512 ended a 15 minute run of The Answer in the middle of a battle */
#else
enum { PRESS_MOST = 512, PRESS_TEXT = 16384 };
#endif
static struct { unsigned start, length, buttons; } press[PRESS_MOST];
static int presses;
static unsigned long long press_t0;
/* <game dir>/hyblight.txt: the picture setting of the driver (skin.h p4_light), 0 to 3. No file: 0. */
static void light_load(void)
{
    extern int p4_light;
    char path[320], text[16] = {0};
    snprintf(path, sizeof path, "%shyblight.txt", hyb_base_dir());
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0)
        return;
    sceIoRead(fd, text, sizeof text - 1);
    sceIoClose(fd);
    if (text[0] >= '0' && text[0] <= '3')
        p4_light = text[0] - '0';
    hyb_log("hyblight.txt: %d\n", p4_light);
}
static void press_load(void)
{
    char path[320]; static char text[PRESS_TEXT];
    light_load();
    snprintf(path, sizeof path, "%shybpress.txt", hyb_base_dir());
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    press_t0 = sceKernelGetSystemTimeWide();
    if (fd < 0)
        return;
    int n = sceIoRead(fd, text, sizeof text - 1);
    sceIoClose(fd);
    text[n > 0 ? n : 0] = 0;
    for (char *l = text; *l && presses < (int)(sizeof press / sizeof press[0]);) {
        if (sscanf(l, "%u %u %x", &press[presses].start, &press[presses].length, &press[presses].buttons) == 3)
            presses++;
        else { /* "probe MODE MIN_AREA": the driver's 2D draw census (im2d.h p4_probe_2d; 4 = textured draws, each logged) */
            extern int p4_probe_2d, p4_probe_keep_every;
            if (sscanf(l, "probe %d %d", &p4_probe_2d, &p4_probe_keep_every) >= 1)
                hyb_log("hybpress.txt: 2D probe %d, area >= %d\n", p4_probe_2d, p4_probe_keep_every);
        }
        while (*l && *l != '\n')
            l++;
        while (*l == '\n' || *l == '\r')
            l++;
    }
    hyb_log("hybpress.txt: %d presses\n", presses);
#ifdef HYB_BTLTEST
    if (presses == PRESS_MOST) hyb_log("hybpress.txt: the rest is CUT OFF\n");
#endif
}
/* Recording (debug): with a file <game dir>/hybrec present, every button change goes to <game dir>/hybrec.txt in the
   hybpress.txt format (start_ms length_ms buttons_hex, one line per held combination), written when it ends. */
static int rec_on = -1;
static unsigned rec_buttons, rec_start;
static void rec_step(unsigned buttons)
{
    if (rec_on < 0) {
        char path[320]; SceIoStat st;
        snprintf(path, sizeof path, "%shybrec", hyb_base_dir());
        rec_on = sceIoGetstat(path, &st) >= 0;
        if (rec_on)
            hyb_log("hybrec: recording buttons to hybrec.txt\n");
    }
    if (!rec_on || buttons == rec_buttons)
        return;
    unsigned ms = (unsigned)((sceKernelGetSystemTimeWide() - press_t0) / 1000);
    if (rec_buttons) {
        char path[320], line[48];
        snprintf(path, sizeof path, "%shybrec.txt", hyb_base_dir());
        SceUID fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
        if (fd >= 0) {
            int n = snprintf(line, sizeof line, "%u %u %x\n", rec_start, ms - rec_start, rec_buttons);
            sceIoWrite(fd, line, n);
            sceIoClose(fd);
        }
    }
    rec_buttons = buttons, rec_start = ms;
}
static unsigned press_now(void)
{
#ifdef HYB_BTLTEST
    { extern int hyb_press_mute; if (hyb_press_mute) return 0; } /* the day walk (hyb_btltest.c) talks to nobody */
#endif
    unsigned ms = (unsigned)((sceKernelGetSystemTimeWide() - press_t0) / 1000), b = 0;
    for (int i = 0; i < presses; i++)
        if (ms >= press[i].start && ms < press[i].start + press[i].length)
            b |= press[i].buttons;
    return b;
}

unsigned hyb_press_buttons(void) { return press_now(); } /* the movie player reads the pad itself */

/* read by the census thread (port/hyb_game.c): calls and buttons seen since its last line */
volatile unsigned hyb_pad_reads, hyb_pad_seen;
volatile unsigned hyb_alive; /* never reset: hyb_freeze.c */
int scePadRead(int port, int slot, unsigned char *out)
{
    static int started;
    SceCtrlData pad;
    memset(out, 0, 32);
    if (port != 0)
        return 0;
    if (!started) {
        started = 1;
        sceCtrlSetSamplingCycle(0);
        sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
        press_load();
    }
    sceCtrlPeekBufferPositive(&pad, 1);
    pad.Buttons |= press_now();
    rec_step(pad.Buttons & 0xffff);
    { extern volatile unsigned hyb_pad_reads, hyb_pad_seen; hyb_pad_reads++; hyb_alive++; hyb_pad_seen |= pad.Buttons; }
#ifdef HYB_HEAPGUARD
    { extern void hyb_heapguard_check(const char *where); hyb_heapguard_check("pad read"); }
#endif
#ifdef HYB_PROFGEN
    { extern void hyb_gcov_tick(void); hyb_gcov_tick(); }
#endif
#ifdef HYB_BTLTEST
    { extern void hyb_btltest_tick(void); hyb_btltest_tick(); }
#endif
    unsigned char b2 = 0xFF, b3 = 0xFF;
    for (unsigned i = 0; i < sizeof byte2 / sizeof byte2[0]; i++)
        if (pad.Buttons & byte2[i].psp)
            b2 &= ~byte2[i].bit;
    for (unsigned i = 0; i < sizeof byte3 / sizeof byte3[0]; i++)
        if (pad.Buttons & byte3[i].psp)
            b3 &= ~byte3[i].bit;
    out[0] = 0;
    out[1] = MODE_ANALOG;
    out[2] = b2;
    out[3] = b3;
    out[4] = 0x80, out[5] = 0x80;     /* right stick centred: the PSP has none */
    out[6] = pad.Lx, out[7] = pad.Ly;
    return 32;
}

/* ---- heap: retail crt0 calls SetupHeap(0x9ACC80, -1) with a 0xA0000 stack at the top of the 32 MB: the game heap
   is 0x9ACC80..0x1F60000, inside the image region (+K). The retail C runtime (reassembled) grows its arena here. ---- */
void *func_00503860(int increment)        /* sbrk */
{
    static unsigned brk = HYB_END_DATA + HYB_K;
    unsigned old = brk;
    if (increment < 0 ? old + increment < HYB_END_DATA + HYB_K : old + increment > HYB_END + HYB_K) {
        hyb_log("sbrk %d refused at %08x\n", increment, old);
        return (void *)-1;
    }
    brk += increment;
    hyb_log("sbrk %d -> top %08x (%u KB used)\n", increment, brk, (brk - HYB_END_DATA - HYB_K) >> 10);
    return (void *)old;
}

/* DI / EI (0050d3a0 / 0050d3f0): persona4-psp rwsky.c defines them (return 0), same as needed here */

/* persona4-psp driver words with no P3 address yet (third_party/persona4-psp/port_p3/p3_unmapped.h) */
volatile unsigned *hyb_p4_unmapped_word(unsigned p4_address)
{
    static volatile unsigned zero[64];
    static unsigned seen[64];
    for (int i = 0; i < 64; i++) {
        if (seen[i] == p4_address)
            return &zero[i];
        if (!seen[i]) {
            seen[i] = p4_address;
            hyb_log("p4 unmapped word %08x\n", p4_address);
            return &zero[i];
        }
    }
    return &zero[63];
}

/* libkernl cache and context helpers (retail bodies use COP0 / cache ops): 0x503a58 SyncDCache(start, end) with DI/EI,
   0x503ad8 its interrupt form, 0x5039b0 the line loop both call; 0x503c30 QueryIntrContext (mfc0 Status): the game
   never runs in an interrupt context here (INTC handlers are called from threads). */
static void dcache_range(unsigned start, unsigned end)
{
    start &= ~63u;
    end = (end + 63) & ~63u;
    if (end > start)
        sceKernelDcacheWritebackInvalidateRange((void *)start, end - start);
}
void func_00503a58(unsigned start, unsigned end) { dcache_range(start, end); }
void func_00503ad8(unsigned start, unsigned end) { dcache_range(start, end); }
void func_005039b0(unsigned start, unsigned end) { dcache_range(start, end); }
int func_00503c30(void) { return 0; }

/* fmGslContDecodeRun decodes the bits first..end of one glyph into a 0x200 byte buffer and loops until its count is 0 again,
   so an empty or broken run would write to the end of memory: such a glyph is drawn empty. */
int hyb_glyph_run_bad(void *out, int glyph, unsigned first, unsigned end)
{
    static int logged;
    if (end > first && end - first <= 0x4000)
        return 0;
    if (logged++ < 8)
        hyb_log("glyph %d: bad run, bits %u..%u\n", glyph, first, end);
    __builtin_memset(out, 0, 0x200);
    return 1;
}
