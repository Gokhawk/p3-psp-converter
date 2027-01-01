/* hyb_p4rt.c: the runtime pieces persona4-psp's driver (third_party/persona4-psp/port_p3, MIT) expects from P4's
   main.c / files.c / paths.c / memcard.c / video.c, answered by the hybrid's own runtime. */
#include <pspkernel.h>
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

void hyb_log(const char *fmt, ...);
const char *hyb_base_dir(void);

#if defined HYB_PCS || defined HYB_BTLTEST
int p4_swz_log = 1; /* clut32.h: a line for every new 2D texture */
#else
int p4_swz_log = 0;
#endif
int hyb_log_muted(const char *fmt);
void p4_log(const char *fmt, ...)
{
    if (hyb_log_muted(fmt))
        return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    void hyb_log_put(char *line, int n);
    hyb_log_put(line, n);
}
void p4_log_flush(void) {}
void p4_backtrace(void) {}
const int p4_build_number = 0;
char p4_game_dir[160];
const char *p4_path(const char *name)
{
    static char path[2][320];
    static int which;
    which ^= 1;
    snprintf(path[which], sizeof path[which], "%s%s", hyb_base_dir(), name);
    return path[which];
}
int p4_quiet, p4_heapmap, p4_memstat;
unsigned p4_heap_unclaimed(void);
unsigned hyb_heap_untaken(void);
unsigned p4_heap_largest(void) { return hyb_heap_untaken(); }
void p4_heap_map(const char *why) {}
void p4_heap_reserve_tick(void) {}
/* What malloc has not taken from the heap yet. The heap is one kernel block taken at the first malloc (PSP_HEAP_SIZE_KB), so
   the kernel's free memory (~512 KB, answered here up to build 29) says nothing about it: caches were refused for memory
   with some 12 MB left (PSP tests 51-61: the heap had grown to 29-35 MB of ~41.7). Its end is found once, by asking. */
#include <reent.h>
#include <unistd.h>
void __malloc_lock(struct _reent *);
void __malloc_unlock(struct _reent *);
int p4_heap_real = 1; /* 0: the kernel's free memory, as before */
unsigned hyb_heap_untaken(void)
{
    static char *end;
    if (!p4_heap_real)
        return sceKernelMaxFreeMemSize();
    if (!end) {
        __malloc_lock(_REENT);
        unsigned n = 0;
        for (unsigned step = 32u << 20; step >= 4096; step /= 2)
            if (sbrk(n + step) != (void *)-1)
                sbrk(-(int)(n + step)), n += step;
        end = (char *)sbrk(0) + n;
        __malloc_unlock(_REENT);
        hyb_log("heap: ends at %p, %u KB not taken yet\n", end, n >> 10);
    }
    unsigned p4_heap_floor(void), floor = p4_heap_floor(); /* hyb_heap.c: the large blocks grow down from the end */
    int left = (floor ? (char *)floor : end) - (char *)sbrk(0);
    return left > 0 ? left : 0;
}
unsigned p4_heap_unclaimed(void) { unsigned hyb_pool_room(void); return hyb_heap_untaken() + hyb_pool_room(); } /* the renderer asks what its caches may still get */
unsigned p4_heap_usable(const void *mem) { return mem ? malloc_usable_size((void *)mem) : 0; }
unsigned p4_io_us, p4_io_bytes;
volatile unsigned p4_io_epoch;
unsigned p4_mc_calls[6], p4_mc_bytes;
void p4_memstat_report(void) {}
void p4_scene_where(int *sequence, int *field, int *room, int *encounter)
{
    if (sequence) *sequence = -1;
    if (field) *field = -1;
    if (room) *room = -1;
    if (encounter) *encounter = -1;
}
void *p4_video_low_scratch(unsigned bytes) { return 0; }

/* P4 game model code (hanim.h) calls these; P3 has no such functions yet: logged once, nothing done */
unsigned p4_mdlBlendAnimInterpolators(void *destination, void *first, void *second, float blend)
{
    static int once;
    if (!once++) hyb_log("p4_mdlBlendAnimInterpolators: not on P3\n");
    return 0;
}
void p4_mdlRebaseLayerPose(void *layer)
{
    static int once;
    if (!once++) hyb_log("p4_mdlRebaseLayerPose: not on P3\n");
}

/* P3 0x4e3630 returns the Sky display raster (lw gp-0x4280; the name source note on mdlEffectCaptureCrossfadeDisplay).
   Its P4 twin is a one-word gp getter the twin map cannot tell apart, so it is named here: rwsky.c owns the raster. */
void *RpSkyGetDisplayBufferRaster(void);
void *func_004e3630(void) { return RpSkyGetDisplayBufferRaster(); }

/* persona4-psp links the heap calls with --wrap (its main.c heap guard and census); the hybrid uses newlib's own:
   the driver's direct __real_ / __wrap_ calls are the plain functions */
#include <malloc.h>
#ifndef HYB_HEAPGUARD /* the debug heap guard (port_debug/hyb_heapguard.c) links the heap calls with --wrap itself */
void *__real_calloc(size_t a, size_t b) { return calloc(a, b); }
void *__real_memalign(size_t a, size_t n) { return memalign(a, n); }
/* free, realloc, malloc_usable_size: port/hyb_heap.c, linked with --wrap */
#endif

/* persona4-psp's vu_place.h buffers (mesh cache, lock memo, ...): P4 keeps them in its retail image's blanked VU
   microcode, which in P3's image is game data (tools/rwsky_port.py rewrites VU_PLACE to this) */
unsigned char hyb_vu_place[0xB8000] __attribute__((aligned(64)));
