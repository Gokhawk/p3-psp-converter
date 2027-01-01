/* miplater.h (P3FES hybrid, 2026-12-23), included by rwsky.c before swizzle_raster_body. The smaller levels of a loaded texture take a
   palette search per texel: most of a 100-350 ms frame after an area change (PSP test 30). The load fills them with every 2nd, 4th ...
   texel (cheap; the level count, the block and the head are final), and the filtered texels are written over them in the next frames,
   8 rows at a time, in the time a frame has left. The end state is the one of p4_mips_later 0. */
int p4_mips_later = 1;
int p4_mips_later_min = 2500, p4_mips_later_until = 29000; /* us: at least this much a frame; go on to this point of the 33 ms */
/* A frame that is already late (the game's own work took it past until - min) does no texture work, PSP test 33: 2.5 ms and more were
   added to 45-60 ms frames of an area entry. Every 4th late frame still does the minimum, every 2nd once the queue is 64 late
   frames old, so that it ends in a scene that is always slow. 0: every frame, as before. */
int p4_mips_later_late = 4;
enum { ML_JOBS = 512, ML_STRIDE = 512 };
typedef struct { Raster *r; unsigned char *pixels; unsigned short level, row; } MipJob;
typedef struct { MipJob job[ML_JOBS]; unsigned char in[16 * ML_STRIDE], out[8 * ML_STRIDE / 2]; } MipLater;
static MipLater *ml; /* heap, on first use */
static TcWork *tc_work; /* kept: 12 KB; shared with swizzle_raster_body */
static const unsigned char *ml_ready; /* the texture tc_work is set up for; 0: none */
static unsigned ml_head, ml_tail, ml_t0, ml_made, ml_done, ml_dropped, ml_eager, ml_us, ml_frames, ml_most, ml_late;

static int ml_take(const Raster *r, int levels) /* 1: this texture's levels can wait */
{
    if (!p4_mips_later || levels < 2 || r->stride > ML_STRIDE || (r->stride & 15) || (r->height & 7))
        return 0;
    if ((!ml && !(ml = memalign(64, sizeof *ml))) || ml_head - ml_tail == ML_JOBS) {
        ml_eager++;
        return 0;
    }
    return 1;
}
/* the first look: level l takes texel (x << l, y << l) of the rows, written in GE order */
static void ml_point(const Raster *r, unsigned char *level, int levels)
{
    for (int l = 1; l < levels; l++) {
        int wb = r->stride >> l, h = r->height >> l;
        for (int y = 0; y < h; y += 8)
            for (int x = 0; x < wb; x += 16)
                for (int k = 0; k < 8; k++, level += 16) {
                    const unsigned char *s = r->originalPixels + ((y + k) << l) * r->stride + (x << l);
                    if (r->depth == 8)
                        for (int i = 0; i < 16; i++)
                            level[i] = s[i << l];
                    else /* texels 2i and 2i + 1: both even texels above, so low nibbles */
                        for (int i = 0; i < 16; i++)
                            level[i] = (s[i << l] & 15) | (s[(i << l) + (1 << (l - 1))] & 15) << 4;
                }
    }
}
static int ml_waits(const unsigned char *pixels) /* the levels of this texture are not made yet */
{
    for (unsigned i = ml_tail; ml && i != ml_head; i++)
        if (ml->job[i % ML_JOBS].pixels == pixels)
            return 1;
    return 0;
}
static void ml_forget(const unsigned char *pixels)
{
    for (unsigned i = ml_tail; pixels && i != ml_head; i++)
        if (ml->job[i % ML_JOBS].pixels == pixels)
            ml->job[i % ML_JOBS].pixels = 0, ml_dropped++;
    if (ml_ready == pixels)
        ml_ready = 0;
}
static void ml_add(Raster *r)
{
    ml->job[ml_head++ % ML_JOBS] = (MipJob){ r, r->originalPixels, 1, 0 };
    ml_made++;
}
/* 8 rows of one level; 1: the texture is finished or gone */
static int ml_step(MipJob *j)
{
    Raster *r = j->r;
    const SwizzleHead *h;
    if (!j->pixels)
        return 1;
    if (r->originalPixels != j->pixels || !(h = swizzle_head(j->pixels)) || !r->palette) {
        ml_dropped++;
        return 1;
    }
    if (ml_ready != j->pixels)
        tc_begin(tc_work, (const unsigned *)r->palette, h->used, 1 << r->depth), ml_ready = j->pixels;
    unsigned char *to = j->pixels, *from = to;
    for (int l = 0; l < j->level; l++)
        from = to, to += (r->stride >> l) * (r->height >> l);
    int wb = r->stride >> j->level, sb = 2 * wb;
    ge_swizzle(from + 2 * j->row * sb, ml->in, sb, 16, sb, 16, 0);
    (r->depth == 8 ? tc_level8 : tc_level4)(tc_work, ml->in, sb, ml->out, wb, r->width >> j->level, 8);
    to += j->row * wb;
    ge_swizzle(to, ml->out, wb, 8, wb, 8, 1);
    sceKernelDcacheWritebackRange(to, 8 * wb);
    if ((j->row += 8) < r->height >> j->level)
        return 0;
    j->row = 0;
    if (++j->level < h->levels)
        return 0;
    ml_done++;
    return 1;
}
/* once a frame, before the wait for the GE */
static void ml_frame(void)
{
    if (ml_head == ml_tail)
        return;
    unsigned t0 = sceKernelGetSystemTimeLow(), t = t0;
    int left = (int)(ml_t0 + p4_mips_later_until - t0);
    if (left > p4_mips_later_until || left < p4_mips_later_min)
    {
        if (p4_mips_later_late && ++ml_late % (unsigned)(ml_late > 64 && p4_mips_later_late > 2 ? 2 : p4_mips_later_late))
            return;
        left = p4_mips_later_min;
    }
    while (ml_head != ml_tail && (int)(t - t0) < left) {
        MipJob *j = &ml->job[ml_tail % ML_JOBS];
        if (j->pixels && j->r->originalPixels == j->pixels && (j->r->privateFlags & 0x18))
            break; /* the game is writing the palette (PALETTE_LOCKED_*): next frame */
        if (ml_step(j))
            ml_tail++, ml_ready = 0;
        t = sceKernelGetSystemTimeLow();
    }
    ml_us += t - t0, ml_frames++;
    if (t - t0 > ml_most)
        ml_most = t - t0;
    if (ml_head == ml_tail) {
        p4_log("mips later: textures %u done %u dropped %u at once %u, %u us in %u frames, most %u, late frames %u\n", ml_made, ml_done, ml_dropped, ml_eager, ml_us, ml_frames, ml_most, ml_late);
        ml_made = ml_done = ml_dropped = ml_eager = ml_us = ml_frames = ml_most = ml_late = 0;
    }
}
