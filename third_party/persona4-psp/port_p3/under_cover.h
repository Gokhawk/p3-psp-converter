/* under_cover.h (P3FES hybrid, 2026-12-24), included by static_list.h. An area is drawn for ~10 frames behind the fade's opaque sheet
   before it is shown (h_fade.c: states HOLD, INIT_IN and WAIT_IN_RESOURCE draw a full-screen quad of alpha 255 over the scene). These
   are the frames in which everything is drawn for the first time: 4-6 frames of 67-118 ms on the PSP (test 34), and what has no
   prepared list yet is drawn the long way in each of them, for nothing. While the sheet is down: a larger share of the frame for
   preparing (p4_cover_us instead of p4_sl_record_budget), and once that is spent an unskinned object without a list is not drawn.
   When the sheet opens everything is drawn as before, ready or not: nothing appears late. 0: as before. */
int p4_cover_skip = 1;
int p4_cover_us = 35000; /* PSP time, ~8000 in PPSSPP: less moves the work behind the opening sheet (2000 there: 107 -> 149 ms in the first 10 visible frames of 4 entries; 8000: 89) */
extern short sFadeState__007cdefc, sFadeType__007cdf08;
extern unsigned sFadeActive__007cded4;
static unsigned uc_frame, uc_us, uc_t0, uc_frames, uc_skipped, uc_bodies, uc_all_us;
static int uc_now;
static unsigned uc_last; /* the last covered frame */
/* a list cut for one view, made under the sheet: the camera is still being placed, so its end says nothing about a view that keeps
   changing (the lounge: such parts went the long way for 300 frames, 0.9 M vertices in 256 frames instead of 0.3 M) */
static int uc_built(unsigned built) { return uc_last && built <= uc_last; }
/* P3 p4_cover_flush N (2026-12-27): with the caches' part of the heap full, the lists of places left long ago stay and the place in
   view gets none (p4_pressure_flush waits for 300 frames without a refusal, which then never come: PSP test 73, 8000 refusals before
   the first release). When a sheet comes down after N refusals or more, the caches go once, at most every p4_cover_flush_gap frames.
   0: as before.
   p4_cover_flush_room KB (2026-12-28): the same when less than this is left for large pieces, refused yet or not. The roof before Nyx
   came after a floor that had just filled the caches: no refusals before the sheet, a thousand in the scene (PSP run of build 59, CPU
   52-68 ms instead of 33). */
int p4_cover_flush = 16, p4_cover_flush_gap = 900, p4_cover_flush_room = 512;
unsigned hyb_pool_large_room(void); /* port/hyb_heap.c */
extern unsigned hyb_cache_refused; /* port/hyb_heap.c */
static unsigned uc_refused, uc_flushed;
static void uc_flush_check(void)
{
    extern volatile int p4_flush_now;
    unsigned more = hyb_cache_refused - uc_refused, room = hyb_pool_large_room() >> 10;
    if (!p4_cover_flush || (more < (unsigned)p4_cover_flush && room >= (unsigned)p4_cover_flush_room) || (uc_flushed && cache_frame - uc_flushed < (unsigned)p4_cover_flush_gap))
        return;
    uc_refused = hyb_cache_refused, uc_flushed = cache_frame, p4_flush_now = 1;
    p4_log("under cover: %u refusals since the last time, %u KB for large pieces, caches go\n", more, room);
}
/* 1: nothing of the 3D scene drawn now can be seen. Types 0-5 only: white, day and custom fades have other rules */
static int under_cover(void)
{
    if (uc_frame == cache_frame)
        return uc_now;
    int was = uc_now;
    uc_all_us += uc_us;
    uc_frame = cache_frame, uc_us = 0;
    uc_now = p4_cover_skip && sFadeActive__007cded4 && (unsigned short)sFadeType__007cdf08 <= 5 &&
             (sFadeState__007cdefc == 3 || sFadeState__007cdefc == 4 || sFadeState__007cdefc == 7);
    if (uc_now && !was)
        uc_t0 = sceKernelGetSystemTimeLow(), uc_frames = uc_skipped = uc_bodies = uc_all_us = 0, uc_flush_check();
    uc_frames += uc_now;
    if (uc_now)
        uc_last = cache_frame;
    if (was && !uc_now)
        p4_log("under cover: %u frames, %u ms; %u draws the long way, %u left out, %u us spent\n", uc_frames,
               (sceKernelGetSystemTimeLow() - uc_t0) / 1000, uc_bodies, uc_skipped, uc_all_us);
    return uc_now;
}
