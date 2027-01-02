/* hyb_main.c: the hybrid build's entry on the PSP (stands in for retail crt0, p3fes-decomp src/crt0.c).
   Loads the rebased data image (build/hybdata.bin, made by tools/make_data.py from the player's own executable) to
   HYB_IMAGE, clears bss and the game heap behind it, points $gp at the image's gp like retail, then calls the game's
   main (decomp src/Main/main.c -> kwlnMain). Pattern after persona4-psp port/main.c (MIT). */
#include "hyb_names.h"
#include <psppower.h>
#include <pspkernel.h>
#include <pspge.h>
#include <pspdebug.h>
#include <stdio.h>
#include <string.h>
#include <stdarg.h>
#include <pspctrl.h>
#include <stdlib.h>
#include "hyb_layout.h"
#include "hyb_dataver.h"

PSP_MODULE_INFO("P3FES hybrid", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
/* the heap takes the user memory but 4 MB: the game's EE threads (hyb_kernel.c, the async loader asks 128 KB) and the
   driver's get their stacks from what is left; with -1 the loader's stack did not fit (PPSSPP put it in kernel RAM) */
PSP_HEAP_SIZE_KB(-4096);

/* The image region is a NOLOAD section at HYB_IMAGE (link script image.ld): the loader reserves it with the program. */
/* @nobits: a C array with a section attribute would be emitted as 26 MB of zeros (progbits) in the object and EBOOT */
#define HYB_STR2(x) #x
#define HYB_STR(x) HYB_STR2(x)
__asm__(".section .hybimage,\"aw\",@nobits\n.balign 16\n.globl hyb_image\nhyb_image:\n.space " HYB_STR(HYB_IMAGE_SIZE_NUM) "\n.previous\n");
extern unsigned char hyb_image[];

#define GP_RETAIL 0x007D2CF0u        /* retail $gp (decomp name_sources: gCampItemBannerScrollX = _gp - 0x4d60) */
#define BSS_RETAIL 0x007CDE80u       /* retail crt0 clears from here to HYB_END_DATA */

static char base_dir[256];
const char *hyb_base_dir(void) { return base_dir; }

/* The session log, after persona4-psp main.c (MIT, third_party/persona4-psp/LICENSE): a sceIoWrite per line costs
   milliseconds on the memory stick, so threads only copy lines into a ring and a writer thread appends it every 100 ms
   (open, append, close: the file survives a crash, losing at most the last 100 ms). Before the writer runs, or with
   <game dir>/hyblogsync present (crash hunts in PPSSPP), each line is committed at once. */
#define LOG_RING (64 * 1024)
static char log_ring[LOG_RING];
static volatile unsigned log_head, log_tail, log_dropped;
static int log_thread_running, log_sync;
static char log_path[320];

static void log_commit(const char *a, int n, const char *b, int m)
{
    if (!log_path[0])
        return;
    SceUID fd = sceIoOpen(log_path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_APPEND, 0777);
    if (fd >= 0) {
        if (n) sceIoWrite(fd, a, n);
        if (m) sceIoWrite(fd, b, m);
        sceIoClose(fd);
    }
}

static void log_drain(void)
{
    static int busy;
    int intr = sceKernelCpuSuspendIntr();
    int mine = !busy;
    busy = 1;
    sceKernelCpuResumeIntr(intr);
    if (!mine)
        return;
    unsigned head = log_head, tail = log_tail;
    if (head != tail) {
        unsigned from = tail % LOG_RING, n = head - tail;
        unsigned first = n < LOG_RING - from ? n : LOG_RING - from;
        log_commit(log_ring + from, first, log_ring, n - first);
        log_tail = head;
    }
    if (log_dropped) {
        char line[64];
        int k = snprintf(line, sizeof line, "log ring full, dropped %u lines\n", log_dropped);
        log_dropped = 0;
        log_commit(line, k, 0, 0);
    }
    busy = 0;
}
/* at the exit the writer may be in the middle of its own write (a test session lost its "HOME: exit" line): up to 1 s */
void hyb_log_flush(void)
{
    log_drain();
    for (int i = 0; log_tail != log_head && i < 100; i++) {
        sceKernelDelayThread(10 * 1000);
        log_drain();
    }
}

int p4_log_lazy = 1; /* 0: every 100 ms; 2: also in PPSSPP (test) */
volatile unsigned hyb_idle_us;   /* rwsky.c slow_frame: how long the game waited in the last frame */
volatile int hyb_log_urgent;     /* hyb_freeze.c: write now */
static unsigned log_commits;
unsigned hyb_log_commits(void) { return log_commits; }
/* The renderer's long report (~180 lines, 12-20 ms of printing in one frame) comes every 256 frames; players' builds print every 8th.
   Only the thread that asked is muted, and the few lines that are read after every test stay. */
static volatile int mute_thread;
void hyb_log_mute(int on)
{
#if !defined HYB_PCS && !defined HYB_BTLTEST
    mute_thread = on ? sceKernelGetThreadId() : 0;
#endif
}
int hyb_log_muted(const char *fmt)
{
    return mute_thread && mute_thread == sceKernelGetThreadId() && strncmp(fmt, "skin pack", 9) && strncmp(fmt, "interp calls", 12);
}
static int log_writer(SceSize args, void *argp)
{
    /* A commit (open, append, close) takes 16-31 ms of the CPU from the game: samples of PSP test 55, a frame of 35 ms became one of 60.
       So on the console it waits for a frame with time to spare, for much text, or for 20 s; a crash, HOME and FREEZE write at once. */
    extern int hyb_real_kernel; /* hyb_crash.c; 0 in PPSSPP: every 100 ms as before, a killed run keeps its last lines */
    unsigned waited = 0;
    for (;;) {
        sceKernelDelayThread(100 * 1000);
        unsigned n = log_head - log_tail;
        waited = n ? waited + 1 : 0;
        if (!n || (p4_log_lazy && (hyb_real_kernel || p4_log_lazy == 2) && !hyb_log_urgent && n < LOG_RING / 2 && waited < 200 && (waited < 20 || hyb_idle_us < 18000)))
            continue;
        waited = hyb_log_urgent = 0;
        log_drain();
        log_commits++;
    }
    return 0;
}

/* one formatted line into the ring; n as vsnprintf gave it, line holds 512 */
void hyb_log_put(char *line, int n)
{
    if (n < 0) return;
    if (n > (int)512 - 1) {
        n = 512 - 1;
        line[n - 1] = '\n'; /* a cut line still ends its line */
    }
    if (!log_thread_running || log_sync) {
        log_commit(line, n, 0, 0);
        return;
    }
    int intr = sceKernelCpuSuspendIntr();
    unsigned head = log_head;
    if (head + n - log_tail > LOG_RING) {
        log_dropped++;
    } else {
        for (int i = 0; i < n; i++)
            log_ring[(head + i) % LOG_RING] = line[i];
        log_head = head + n;
    }
    sceKernelCpuResumeIntr(intr);
}
void hyb_log(const char *fmt, ...)
{
    int hyb_log_muted(const char *fmt);
    if (hyb_log_muted(fmt))
        return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    hyb_log_put(line, n);
}

/* for the crash report (port/hyb_crash.c): the ring, its size and the write position */
unsigned hyb_log_ring_state(const char **ring, unsigned *size)
{
    *ring = log_ring, *size = LOG_RING;
    return log_head;
}

int hyb_missing(const char *name)
{
    /* each missing function is logged once per name pointer */
    static const char *seen[512];
    static int count;
    for (int i = 0; i < count; i++)
        if (seen[i] == name) return 0;
    if (count < 512) seen[count++] = name;
    hyb_log("missing: %s\n", name);
    return 0;
}

static int load_file(const char *name, void *to, unsigned max)
{
    char path[320];
    snprintf(path, sizeof path, "%s%s", base_dir, name);
    SceUID fd = sceIoOpen(path, PSP_O_RDONLY, 0);
    if (fd < 0) return fd;
    int got = 0, n;
    while ((unsigned)got < max && (n = sceIoRead(fd, (char *)to + got, max - got > 1048576 ? 1048576 : max - got)) > 0)
        got += n;
    sceIoClose(fd);
    return got;
}

/* Before the game runs: a wrong or missing file is said on the screen; until 2026-12-25 the program just went back to the XMB. */
static void stop_with(const char *title, const char *text)
{
    hyb_log("FATAL %s: %s\n", title, text);
    hyb_log_flush();
    pspDebugScreenInit();
    pspDebugScreenPrintf("\n  Persona 3 FES\n\n  %s\n\n%s\n\n  Press any button to leave.\n", title, text);
    SceCtrlData pad;
    int free_first = 0;
    for (int i = 0; i < 60 * 60; i++) { /* a minute at most */
        sceCtrlReadBufferPositive(&pad, 1); /* waits for the next vblank */
        unsigned held = pad.Buttons & 0xffff;
        if (!held)
            free_first = 1;
        else if (free_first)
            break;
    }
    sceKernelExitGame();
    sceKernelSleepThread();
}
/* the function addresses of this build (link.py): (offset in the image, address) */
extern const unsigned hyb_fixups[];
static void apply_fixups(void)
{
    for (unsigned i = 0; i < hyb_fixups[0]; i++)
        *(unsigned *)(hyb_image + hyb_fixups[1 + 2 * i]) = hyb_fixups[2 + 2 * i];
    hyb_log("image: %u addresses of this build put in\n", hyb_fixups[0]);
}
/* p3data.ver (tools/convert.py): a line "step version" for each converted part. No such file: files made before it existed, all version 1. */
static void check_versions(void)
{
    static char file[1024], text[1024];
    int n = load_file("p3data.ver", file, sizeof file - 1), at = 0;
    file[n > 0 ? n : 0] = 0;
    for (unsigned i = 0; i < sizeof data_versions / sizeof *data_versions; i++) {
        const char *name = data_versions[i].step;
        int have = n > 0 ? 0 : 1, l = strlen(name);
        for (char *p = file; *p; p = strchr(p, '\n') ? strchr(p, '\n') + 1 : p + strlen(p))
            if (!strncmp(p, name, l) && p[l] == ' ')
                have = atoi(p + l + 1);
        if (have != data_versions[i].version)
            hyb_log("data: %s is version %d, this program wants %d\n", name, have, data_versions[i].version);
        if (have && have != data_versions[i].version && !data_versions[i].own_check && at < (int)sizeof text - 96) /* 0: not made; the game does without or says so below */
            at += snprintf(text + at, sizeof text - at, "  %s (%s): %d, needed %d\n", data_versions[i].what, name, have, data_versions[i].version);
    }
    if (at) {
        snprintf(text + at, sizeof text - at, "\n  Run the converter again: it makes only these parts.\n  (the program itself: use the newest EBOOT.PBP)");
        stop_with("These files do not fit this version of the game:", text);
    }
}

/* Boot check (persona4-psp p4str.bin idea): a few string pointers of the image must point at text after rebasing. */
static int check_strings(void)
{
    static unsigned list[8192];
    int count = load_file("hybstr.bin", list, sizeof list) / 4, bad = 0;
    for (int i = 0; i < count; i += count / 64 + 1) {
        unsigned p = *(unsigned *)(hyb_image + list[i]);
        if (p < HYB_IMAGE || p >= HYB_IMAGE + HYB_IMAGE_FILE_SIZE) bad++;
    }
    hyb_log("boot check: %d string pointers, %d sampled outside the image\n", count, bad);
    return bad == 0;
}

/* HOME -> exit to the XMB (after persona4-psp port/main.c exit_callback, MIT): a frame stopped at its GE stall address
   is broken off first, then the log ring is written out. */
static int exit_callback(int a, int b, void *c)
{
    (void)a; (void)b; (void)c;
    { void hyb_mc_close(void); hyb_mc_close(); }
    { void hyb_movie_abort(void); hyb_movie_abort(); }
    { void hyb_save_abort(void); hyb_save_abort(); }
    int ge = sceGeDrawSync(1), broke = ge > PSP_GE_LIST_DONE ? sceGeBreak(1, 0) : 0;
#ifdef HYB_PCS
    { void hyb_pcs_stop(void); hyb_pcs_stop(); }
#endif
    hyb_log("HOME: exit to XMB (GE state %d, break %d)\n", ge, broke);
    hyb_log_flush();
    sceKernelExitGame();
    return 0;
}
/* Sleep and wake: file handles do not survive it (hyb_files.c opens again when hyb_wakes changes). */
static int power_callback(int count, int info, void *c)
{
    (void)count; (void)c;
    extern volatile unsigned hyb_wakes, hyb_sleeps, p4_io_epoch; /* p4_io_epoch: audio.c and static_pack_runtime.h open their files again */
    if (info & PSP_POWER_CB_RESUME_COMPLETE) {
        p4_io_epoch++;
        hyb_wakes++;
        hyb_log("power: awake again (%u)\n", hyb_wakes);
    } else if (info & PSP_POWER_CB_SUSPENDING) {
        p4_io_epoch++; /* now too: a read that fails on the way back is a known case, not the end of the music */
        hyb_sleeps++;
        hyb_log("power: going to sleep\n");
    }
    return 0;
}
static int callback_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    sceKernelRegisterExitCallback(sceKernelCreateCallback("hyb_exit", exit_callback, NULL));
    int rc = scePowerRegisterCallback(0, sceKernelCreateCallback("hyb_power", power_callback, NULL));
    if (rc < 0)
        hyb_log("power callback %08x\n", rc);
    sceKernelSleepThreadCB();
    return 0;
}

extern int main_game(int argc, char **argv) __asm__("main__game");

/* 333 MHz: homebrew starts at 222 / 111 and nothing set it before build "clock" (PSP test 9 ran at the default). Called at
   the start and from the census: a wake from sleep or the CFW's menu may set another speed. */
void hyb_clock(void)
{
    static int logged;
    int cpu = scePowerGetCpuClockFrequencyInt(), bus = scePowerGetBusClockFrequencyInt();
    if (cpu >= 332 && logged)
        return;
    int rc = scePowerSetClockFrequency(333, 333, 166);
    if (logged++ < 8)
        hyb_log("clock: cpu %d bus %d MHz -> %d / %d (%08x)\n", cpu, bus, scePowerGetCpuClockFrequencyInt(),
                scePowerGetBusClockFrequencyInt(), rc);
}

/* Choices of the player: empty or not, a file of that name in the game folder switches it on (convert.py writes them).
   screen_4x3.txt: everything in the PS2's 4:3 with bars at the sides. screen_stretch.txt: the 4:3 picture drawn over the whole
   screen. Without them the 3D view is wider and the 2D keeps its shape (im2d.h hud_place). */
int hyb_screen; /* 0 fixed widescreen, 1 4:3, 2 stretched */
float hyb_view_wide = 1; /* the main camera's view in 4:3 widths (k_lbox.c, br_root.c) */
static int option(const char *name)
{
    char path[320];
    SceIoStat st;
    snprintf(path, sizeof path, "%s%s", base_dir, name);
    return sceIoGetstat(path, &st) >= 0;
}

int main(int argc, char **argv)
{
    if (argc > 0 && argv[0]) {
        strncpy(base_dir, argv[0], sizeof base_dir - 1);
        char *slash = strrchr(base_dir, '/');
        if (slash) slash[1] = 0;
    }
    char path[320];
    snprintf(path, sizeof path, "%s" LOG_NAME, base_dir);
    { /* keep the previous session's log (a device test is often two launches) */
        char prev[320];
        snprintf(prev, sizeof prev, "%s" LOG_PREV_NAME, base_dir);
        sceIoRemove(prev);
        sceIoRename(path, prev);
    }
    SceUID lf = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    if (lf >= 0)
        sceIoClose(lf);
    strcpy(log_path, path);
    snprintf(path, sizeof path, "%shyblogsync", base_dir);
    SceIoStat st;
    log_sync = sceIoGetstat(path, &st) >= 0;
    {   /* above the game's threads so a busy frame cannot starve it; it sleeps or waits on the stick otherwise */
        SceUID id = sceKernelCreateThread("hyblog", log_writer, 0x18, 16 * 1024, PSP_THREAD_ATTR_USER, 0);
        if (id >= 0 && sceKernelStartThread(id, 0, 0) >= 0)
            log_thread_running = 1;
    }
    {
        SceUID id = sceKernelCreateThread("hyb_exit", callback_thread, 0x11, 4 * 1024, PSP_THREAD_ATTR_USER, 0);
        if (id < 0 || sceKernelStartThread(id, 0, 0) < 0)
            hyb_log("HOME callback thread %08x: HOME will not exit\n", id);
    }
    { void hyb_crash_init(void); hyb_crash_init(); }
    hyb_clock();
    hyb_screen = option("screen_4x3.txt") ? 1 : option("screen_stretch.txt") ? 2 : 0;
    /* 1.70, not the whole 480:272 = 1.76: in the scene after the 7 July bosses people walk out of the picture to a point that a
       full 16:9 view still shows, and stay there (seen in the PC port); the 4% of stretch left over cannot be seen */
    if (!hyb_screen)
        hyb_view_wide = 1.70f * 3 / 4;
    hyb_log("options: screen %s\n", hyb_screen == 1 ? "4:3" : hyb_screen == 2 ? "stretched" : "wide");
    hyb_log("P3FES hybrid: image %08x..%08x (K %08x), free %d KB\n", HYB_IMAGE, HYB_IMAGE + HYB_IMAGE_SIZE, HYB_K,
            (int)sceKernelTotalFreeMemSize() / 1024);
    if ((unsigned)hyb_image != HYB_IMAGE) {
        hyb_log("FATAL image at %08x, not %08x\n", (unsigned)hyb_image, HYB_IMAGE);
        hyb_log_flush();
        sceKernelExitGame();
    }
    int got = load_file("hybdata.bin", hyb_image, HYB_IMAGE_FILE_SIZE);
    if (got != (int)HYB_IMAGE_FILE_SIZE) {
        hyb_log("FATAL hybdata.bin: %d of %u bytes\n", got, HYB_IMAGE_FILE_SIZE);
        stop_with("hybdata.bin is missing or cut off.", "  Copy the whole folder again, or run the converter.");
    }
    unsigned sum = 0x811C9DC5;
    for (unsigned i = 0; i < HYB_IMAGE_FILE_SIZE / 4; i++)
        sum = (sum ^ ((unsigned *)hyb_image)[i]) * 0x01000193;
    if (sum != HYB_DATA_SUM) { /* its pointers would lead anywhere */
        hyb_log("FATAL hybdata.bin: sum %08x, not %08x\n", sum, HYB_DATA_SUM);
        stop_with("hybdata.bin does not belong to this EBOOT.PBP.", "  Copy both files of the same version, or run the converter:\n  convert.py --only data");
    }
    apply_fixups();
    check_versions();
    { int hyb_files_ready(void);
      if (!hyb_files_ready())
          stop_with("The game's own data was not found.", "  Needed next to EBOOT.PBP: p3files.idx, and either\n  the folder disc with DATA.CVM, BTL.CVM and BGM.CVM\n  or (PPSSPP only) your .iso file."); }
    /* retail crt0: bss from 0x7CDE80 to the end of the file image is cleared; the heap behind it starts clean too */
    memset(hyb_image + (BSS_RETAIL - HYB_START), 0, HYB_END_DATA - BSS_RETAIL);
    memset(hyb_image + (HYB_END_DATA - HYB_START), 0, HYB_END - HYB_END_DATA);
    if (!check_strings()) {
        stop_with("hybdata.bin or hybstr.bin is damaged.", "  Copy the whole folder again, or run the converter.");
    }
    sceKernelDcacheWritebackInvalidateAll();
    { void hyb_freeze_init(void); hyb_freeze_init(); }
    hyb_log("entering the game main\n");
    /* reassembled retail code addresses small data through $gp, as on the PS2 */
    __asm__ volatile("move $gp, %0" : : "r"(GP_RETAIL + HYB_K));
    int r = main_game(0, 0);
    hyb_log("game main returned %d\n", r);
    hyb_log_flush();
    sceKernelExitGame();
    return 0;
}
