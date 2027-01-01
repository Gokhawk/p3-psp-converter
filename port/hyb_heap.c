/* hyb_heap.c: the last resort when a request of the game finds no memory (persona4-psp has it in main.c's malloc wrappers).
   The game has no answer to a failed allocation: K_Assert is empty in retail and it writes through the null block. The
   renderer's caches share the heap and are only copies, so they are given back and the request is tried again.
   Only the game's own allocator entry (tools/link.py ALLOCATOR) and raster rows (rwsky.c func_004db350) come here; the
   renderer's requests do not: they have a fallback each, and may be in the middle of using a cache. */
#include <pspkernel.h>
#include <malloc.h>
#include <string.h>
#include <unistd.h>
#include <reent.h>
void __malloc_lock(struct _reent *);
void __malloc_unlock(struct _reent *);
void hyb_log(const char *fmt, ...);
unsigned p4_anim_tracks_release(void); /* 0 unless called on the animation thread */
unsigned p4_heap_release_all(void);    /* 0 unless called on the drawing thread; closes the open frame, waits for the GE */
int p4_on_drawing_thread(void);
extern volatile int p4_flush_now;
unsigned hyb_heap_untaken(void);
static unsigned heap_free(void) { return (unsigned)mallinfo().fordblks + hyb_heap_untaken(); }
int p4_heap_last = 1; /* 0: a failed request stays failed, as up to build 29 */
unsigned hyb_heap_saved, hyb_heap_lost;

#ifdef HYB_BTLTEST /* PC test: from SECONDS on leave KB of the heap free, and refuse every Nth request once */
static int test_seconds = 0, test_kb = 0, test_nth = 0;
static unsigned test_calls, test_by[2];
static int test_refuse(size_t n)
{
    static int held_once;
    int drawing = p4_on_drawing_thread();
    if (!(test_kb || test_nth) || sceKernelGetSystemTimeLow() / 1000000 < (unsigned)test_seconds)
        return 0;
    if (!test_by[drawing]++) {
        SceKernelThreadInfo i = { .size = sizeof i };
        sceKernelReferThreadStatus(0, &i);
        hyb_log("heap test: drawing %d is thread %s, first request %u bytes\n", drawing, i.name, (unsigned)n);
    }
    if (test_kb && drawing && !held_once) {
        held_once = 1;
        unsigned held = hyb_heap_untaken(), keep = test_kb * 1024u; /* the untouched end of the heap goes, holes stay as they are */
        held = held > keep ? (held - keep) & ~4095u : 0;
        if (held && sbrk(held) == (void *)-1)
            held = 0;
        hyb_log("heap test: %u KB held, %u KB free\n", held >> 10, heap_free() >> 10);
    }
    return test_nth && drawing && !(++test_calls % test_nth);
}
#else
#define test_refuse(n) 0
#endif

/* The game's large blocks live apart, at the other end of the heap, growing down towards malloc's end. In one heap the
   renderer's and the game's small blocks settle in every hole a large block leaves: after 60 thousand frames (PSP test 67)
   22 MB were free and none of the holes held the 1.8 MB of the dorm, so the loading screen never ended. Here only blocks
   of p4_heap_high_min and more meet each other. Not enough room: malloc as before. */
int p4_heap_high = 1;                   /* 0: all in one heap, as up to build 38 */
unsigned p4_heap_high_min = 64 * 1024;
#define HI_KEEP (512u << 10)            /* left for malloc while there is another way */
#define HI_MOST 512
static struct { unsigned at, size; } hi[HI_MOST]; /* in use, by address */
static int hi_n;
static unsigned hi_floor, hi_end;       /* the region is [hi_floor, hi_end); hi_floor 0: not set up */
unsigned hyb_hi_used, hyb_hi_peak, hyb_hi_floor_low, hyb_hi_spilled;
/* Room kept for them: malloc ends below it for the renderer's caches (arena.h; each can do without a block). They used
   all there was and left the region too small (PC test with a small heap). Everybody else may grow into it, but a game
   whose small blocks do so again and again would use it up: the caches stop p4_heap_high_slack earlier, and when malloc
   has passed the slack too they are given back at the next frame (room_check). */
unsigned p4_heap_high_room = 12u << 20, p4_heap_high_slack = 4u << 20;
unsigned hyb_room_flushes;
static volatile int for_cache; /* under malloc's lock */
static unsigned soft_floor(void)
{
    unsigned f = hi_floor, s = hi_end - p4_heap_high_room - p4_heap_high_slack;
    return f && s < f ? s : f;
}
#include "hyb_pool.h"
/* The caches' own block (hyb_pool.h): two fifths of what the heap has above 11 MB, at most this (PSP: 10 MB of 35.7; a 24 MB test
   heap: 5.2). With 8 MB one Tartarus floor in ten refused thousands of small caches (runs uso8, wsb8). 0: none, as up to build 52 */
int hyb_pool_kb = 10240;
static void pool_init(void)
{
    static int tried;
    if (tried || hyb_pool_kb <= 0) return;
    tried = 1;
    unsigned all = (unsigned)mallinfo().arena + (hi_end ? hi_end - (unsigned)sbrk(0) : hyb_heap_untaken()), kb = all > 12u << 20 ? ((all >> 10) - 11264) * 2 / 5 & ~63u : 0;
    if (kb > (unsigned)hyb_pool_kb) kb = hyb_pool_kb;
    if (!kb) return;
    void *mem = memalign(64, kb << 10);
    if (mem) pool_start(mem, kb << 10);
    hyb_log("heap: %u KB at %p for the caches\n", kb, mem);
}
unsigned hyb_pool_room(void) { return pool_room(); }
unsigned hyb_cache_refused;
/* What does not fit into the block goes to malloc, but only large pieces (meshes, skins, lists: a flush gives them back). Small
   tables outlive a flush: a dozen of them, 1-12 KB each, held 5 MB of an empty arena (map of run hp24b). A quarter of the block is
   kept for the small ones (an eighth: 28 thousand refused in 9 minutes on high floors, run uso8). */
enum { POOL_SMALL = 16 * 1024 };
unsigned hyb_pool_small; /* small ones refused */
/* room left for large pieces: what is free above the quarter kept for the small ones */
unsigned hyb_pool_large_room(void)
{
    unsigned room = pool_room(), keep = (pool_to - pool_from) / 4;
    return !pool_from ? ~0u : room > keep ? room - keep : 0;
}
void *hyb_cache_alloc(unsigned align, size_t n)
{
    int small = n < POOL_SMALL;
    void *p = !small && pool_from && pool_room() < (pool_to - pool_from) / 4 + n ? 0 : pool_take(align, n);
    if (p) return p;
    __malloc_lock(_REENT);
    if (!pool_from) {
        pool_init(); /* nothing, once tried */
        if ((p = pool_take(align, n))) { __malloc_unlock(_REENT); return p; }
    }
    if (small && pool_from) { /* never among the game's blocks */
        __malloc_unlock(_REENT);
        hyb_pool_small++, hyb_cache_refused++;
        return 0;
    }
    hyb_pool_over++;
    for_cache = 1;
    p = align <= 16 ? malloc(n) : memalign(align, n);
    for_cache = 0;
    __malloc_unlock(_REENT);
    if (!p) hyb_cache_refused++;
    return p;
}
extern void *__real__sbrk(int n);
void *__wrap__sbrk(int n)               /* malloc must not grow into the region */
{
    unsigned floor = for_cache ? soft_floor() : hi_floor;
    if (floor && n > 0 && (unsigned)__real__sbrk(0) + n > floor)
        return (void *)-1;
    return __real__sbrk(n);
}
unsigned p4_heap_floor(void) { return soft_floor(); }
unsigned hyb_hi_free(unsigned *largest) /* holes between the blocks */
{
    unsigned all = 0, most = 0, at = hi_floor;
    int intr = sceKernelCpuSuspendIntr();
    for (int i = 0; i <= hi_n; i++) {
        unsigned next = i < hi_n ? hi[i].at : hi_end, hole = next - at;
        all += hole;
        if (hole > most) most = hole;
        if (i < hi_n) at = hi[i].at + hi[i].size;
    }
    sceKernelCpuResumeIntr(intr);
    if (largest) *largest = most;
    return all;
}
/* The largest free block of malloc's arena, and the room between its top and the high region: what one large request can really
   get (hyb_heap_untaken answers for the caches, whose limit lies 16 MB below the end). newlib's bins: a block's size is at +4,
   the first of the highest bin in use is the largest; bin 0 holds the top block, bin 1 the last remainder. */
extern unsigned __malloc_av_[];
unsigned hyb_heap_largest(unsigned *gap)
{
    unsigned most = 0;
    __malloc_lock(_REENT);
    unsigned brk = (unsigned)sbrk(0);
    if (gap) *gap = hi_floor > brk ? hi_floor - brk : 0;
    for (int i = 127, big = 0; i >= 0; i--) {
        unsigned at = __malloc_av_[2 * i + 2];
        if ((big && i > 1) || !at || at == (unsigned)&__malloc_av_[2 * i])
            continue;
        unsigned size = *(unsigned *)(at + 4) & ~3u;
        big = 1;
        if (size > most) most = size;
    }
    __malloc_unlock(_REENT);
    return most;
}
static void *hi_take(size_t n, unsigned keep)
{
    if (!p4_heap_high)
        return 0;
    if (!hi_floor) {
        unsigned left = hyb_heap_untaken(), brk = (unsigned)sbrk(0);
        if (!left)
            return 0;
        hi_end = (brk + left) & ~63u, hyb_hi_floor_low = hi_end, hi_floor = hi_end;
    }
    unsigned size = (n + 63) & ~63u, p = 0;
    if (size < n)
        return 0;
    __malloc_lock(_REENT); /* no sbrk while the floor moves; the loader is not stopped in here (hyb_kernel.c in_lock) */
    unsigned brk = (unsigned)sbrk(0);
    int intr = sceKernelCpuSuspendIntr();
    if (hi_n < HI_MOST) {
        unsigned best = ~0u, at = hi_floor;
        int put = -1;
        for (int i = 0; i <= hi_n; i++) { /* the smallest hole that holds it, its upper end */
            unsigned next = i < hi_n ? hi[i].at : hi_end, hole = next - at;
            if (hole >= size && hole < best)
                best = hole, put = i, p = next - size;
            if (i < hi_n) at = hi[i].at + hi[i].size;
        }
        if (put < 0) { /* down from the lowest block, over the hole below it */
            unsigned low = hi_n ? hi[0].at : hi_end;
            if (low > brk + keep && low - brk - keep >= size)
                put = 0, p = low - size;
        }
        if (put >= 0) {
            memmove(hi + put + 1, hi + put, (hi_n - put) * sizeof *hi);
            hi[put].at = p, hi[put].size = size, hi_n++;
            if (p < hi_floor) hi_floor = p;
            if (hi_floor < hyb_hi_floor_low) hyb_hi_floor_low = hi_floor;
            if ((hyb_hi_used += size) > hyb_hi_peak) hyb_hi_peak = hyb_hi_used;
        }
    }
    sceKernelCpuResumeIntr(intr);
    __malloc_unlock(_REENT);
    if (!p) hyb_hi_spilled++;
    return (void *)p;
}
/* the block's size, 0: not one of the region; drop: it is free now */
static unsigned hi_block(const void *v, int drop)
{
    unsigned p = (unsigned)v, size = 0;
    if (!hi_floor || p < hi_floor || p >= hi_end)
        return 0;
    int intr = sceKernelCpuSuspendIntr();
    int lo = 0, up = hi_n;
    while (lo < up) {
        int m = (lo + up) / 2;
        if (hi[m].at < p) lo = m + 1; else up = m;
    }
    if (lo < hi_n && hi[lo].at == p) {
        size = hi[lo].size;
        if (drop) {
            hi_n--;
            memmove(hi + lo, hi + lo + 1, (hi_n - lo) * sizeof *hi);
            hyb_hi_used -= size;
            hi_floor = hi_n ? hi[0].at : hi_end;
        }
    }
    sceKernelCpuResumeIntr(intr);
    return size;
}
/* every free, realloc and malloc_usable_size of the program (tools/link.py HEAP_WRAP) */
void __real_free(void *);
void *__real_realloc(void *, size_t);
size_t __real_malloc_usable_size(void *);
static int hi_address(const void *p) { return hi_floor && (unsigned)p >= hi_floor && (unsigned)p < hi_end; }
void __wrap_free(void *p)
{
    if (pool_address(p)) {
        if (!pool_free(p))
            hyb_log("heap: free of %p, not a block of the caches\n", p);
        return;
    }
    if (hi_address(p)) {
        if (!hi_block(p, 1))
            hyb_log("heap: free of %p, not a block of the high region\n", p);
        return;
    }
    __real_free(p);
}
size_t __wrap_malloc_usable_size(void *p) { return pool_address(p) ? pool_block(p) : hi_address(p) ? hi_block(p, 0) : __real_malloc_usable_size(p); }
void *hyb_heap_take(unsigned align, size_t n);
void *__wrap_realloc(void *p, size_t n)
{
    if (pool_address(p)) { /* a cache: grows as a cache */
        unsigned had = pool_block(p);
        if (!n) { __wrap_free(p); return 0; }
        if (n <= had && n >= had / 2) return p;
        void *to = hyb_cache_alloc(16, n);
        if (to) memcpy(to, p, n < had ? n : had), __wrap_free(p);
        return to;
    }
    if (!hi_address(p))
        return __real_realloc(p, n);
    unsigned had = hi_block(p, 0);
    if (!n) { __wrap_free(p); return 0; }
    if (n <= had && n >= had / 2)
        return p;
    void *to = hyb_heap_take(16, n);
    if (to)
        memcpy(to, p, n < had ? n : had), __wrap_free(p);
    return to;
}

static int drawing_known(void) { int p4_drawing_thread_known(void); return p4_drawing_thread_known(); } /* before the first mesh there is nothing to give back */
/* One block kept whole. Caches are many small blocks between the game's, so 4 MB of them given back did not hold a
   315 KB effect file (PC test with the rest of the heap taken away). The reserve goes first, without a pause, the caches
   follow at the next frame; it is taken again once the heap's untouched end has room. */
int p4_heap_reserve_kb = 1024;
static void *reserve;
static void reserve_keep(void)
{
    static unsigned calls;
    if (reserve || p4_heap_reserve_kb <= 0 || (calls++ & 255) || hyb_heap_untaken() < p4_heap_reserve_kb * 1024u + (2u << 20))
        return;
    if (!(reserve = hi_take(p4_heap_reserve_kb * 1024u, 2u << 20)) && !p4_heap_high)
        reserve = malloc(p4_heap_reserve_kb * 1024u);
}
static void *take(unsigned align, size_t n, unsigned keep)
{
    int large = n >= p4_heap_high_min && align <= 64;
    void *p = large ? hi_take(n, keep) : 0;
    if (!p && (!large || !keep || !p4_heap_high)) /* a large one among the small: only when the caches are gone */
        p = align <= 16 ? malloc(n) : memalign(align, n);
    return p;
}
/* For a cache whose absence costs far more than its bytes (env_list.h: a 90 KB list refused at the Tartarus entrance put the
   reflections of 3800 vertices a pass on the CPU, 64 frames at a time, PSP test 73): when the caches' part of the heap is full, a
   block of the high region. The caller keeps its total small. */
unsigned hyb_cache_high_n;
void *hyb_cache_alloc_high(unsigned align, size_t n)
{
    void *p = hyb_cache_alloc(align, n);
    if (!p && align <= 64 && (p = hi_take(n, HI_KEEP)))
        hyb_cache_high_n++;
    return p;
}
static void room_check(void)
{
    static unsigned at;
    if (!hi_floor || (unsigned)sbrk(0) <= hi_end - p4_heap_high_room)
        return;
    unsigned now = sceKernelGetSystemTimeLow();
    if (at && now - at < 10000000) /* what the caches left between live blocks stays; not every frame */
        return;
    at = now | 1, p4_flush_now = 1;
    if (++hyb_room_flushes <= 16)
        hyb_log("heap: malloc is %u KB into the room of the large blocks, caches go\n", ((unsigned)sbrk(0) - (hi_end - p4_heap_high_room)) >> 10);
}
void *hyb_heap_take(unsigned align, size_t n)
{
    room_check();
    if (p4_heap_last)
        reserve_keep();
    void *p = test_refuse(n) ? 0 : take(align, n, HI_KEEP);
    if (p || !n)
        return p;
    static volatile int busy; /* a request made while the caches go */
    unsigned t0 = sceKernelGetSystemTimeLow(), tracks = 0, caches = 0, whole = 0;
    int drawing = p4_on_drawing_thread();
    /* a release that did not help is not repeated for two seconds, for a request as large: it would empty the caches every frame */
    static unsigned failed_size, failed_at;
    int hopeless = failed_size && n >= failed_size && t0 - failed_at < 2000000;
    if (p4_heap_last && !(drawing && busy) && (!hopeless || reserve)) {
        if (reserve) {
            free(reserve), reserve = 0, whole = 1;
            p4_flush_now = 1;
            p = take(align, n, 0);
        }
        if (!p && (tracks = p4_anim_tracks_release()))
            p = take(align, n, 0);
        if (!p && drawing) {
            busy = 1;
            caches = p4_heap_release_all();
            busy = 0;
            p = take(align, n, 0);
        } else if (!p && drawing_known()) { /* another thread: the drawing thread gives the caches back at its next frame */
            p4_flush_now = 2;
            for (int i = 0; i < 200 && !(p = take(align, n, 0)); i++)
                sceKernelDelayThread(5000);
        }
    }
    p ? hyb_heap_saved++ : hyb_heap_lost++;
    if (!p && !hopeless)
        failed_size = n, failed_at = t0;
    if (hyb_heap_saved + hyb_heap_lost <= 32 || (!p && !hopeless)) {
        hyb_log("heap last resort: %u bytes %s after %u us (drawing thread %d, reserve %u, tracks %u, caches %u), %u KB free now; saved %u lost %u\n",
                (unsigned)n, p ? "found" : "NOT FOUND", sceKernelGetSystemTimeLow() - t0, drawing, whole, tracks, caches,
                heap_free() >> 10, hyb_heap_saved, hyb_heap_lost);
    }
    return p;
}
void *hyb_game_malloc(size_t n) { return hyb_heap_take(16, n); }
