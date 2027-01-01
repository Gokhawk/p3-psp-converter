/* hyb_gcov.c (HYB_PROFGEN=1 builds only, PC training runs): writes the branch counts of the profiled units to
   <game dir>/hybprof0.bin / hybprof1.bin in turn (the counts add up from the start), for psp-gcov-tool merge-stream.
   Called on the game thread from scePadRead. */
#include <pspkernel.h>
#include <gcov.h>
#include <stdio.h>
#include <string.h>
void hyb_log(const char *fmt, ...);
const char *hyb_base_dir(void);
extern const struct gcov_info *const __start_gcov_info[], *const __stop_gcov_info[];
static char buf[8192] __attribute__((aligned(64)));
static unsigned used, total;
static SceUID fd;
static void flush(void) { if (used) sceIoWrite(fd, buf, used); used = 0; }
static void dump(const void *d, unsigned n, void *arg)
{
    const char *p = d;
    total += n;
    while (n) {
        unsigned k = sizeof buf - used < n ? sizeof buf - used : n;
        memcpy(buf + used, p, k), used += k, p += k, n -= k;
        if (used == sizeof buf)
            flush();
    }
}
static void name(const char *f, void *arg) { __gcov_filename_to_gcfn(f, dump, arg); }
static void *room(unsigned n, void *arg) { static char pool[16384]; static unsigned at; n = (n + 7) & ~7; return at + n > sizeof pool ? 0 : (at += n, pool + at - n); }
void hyb_gcov_tick(void)
{
    static unsigned next = 40000000, turn;
    unsigned now = sceKernelGetSystemTimeLow();
    if (now < next)
        return;
    next = now + 12000000;
    char path[256];
    snprintf(path, sizeof path, "%s/hybprof%u.bin", hyb_base_dir(), turn++ & 1);
    fd = sceIoOpen(path, PSP_O_WRONLY | PSP_O_CREAT | PSP_O_TRUNC, 0777);
    total = 0;
    for (const struct gcov_info *const *i = __start_gcov_info; i < __stop_gcov_info; i++) {
        const struct gcov_info *info = *i;
        __asm__("" : "+r"(info));
        __gcov_info_to_gcda(info, name, dump, room, 0);
    }
    flush();
    sceIoClose(fd);
    hyb_log("gcov: %u bytes in %s\n", total, path);
}
