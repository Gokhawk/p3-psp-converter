/* texconv.h (P3FES hybrid, 2026-12-23): the texture conversion of a load, the same texels as swizzle.h's copy and mip_decimate's
   filter, faster. PSP test 29: more than half of the 200-670 ms frames after an area change was this work.
   Compared on every texture of the PC runs by tools/session/texconv_test.c. */
int p4_tex_fast = 1;
/* PS2 order -> rows, 16 (8 bit) or 32 (4 bit) texels from 8 words; 0: a size or address this does not take */
static int tc_copy8(unsigned char *out, int stride, int w, int h, const unsigned char *in, int rect_w)
{
    if ((w & 15) || (stride & 3) || ((uintptr_t)out & 3) || ((uintptr_t)in & 3))
        return 0;
    for (int y = 0; y < h; y++) {
        const unsigned *p = (const unsigned *)(in + (((y & ~15) >> 1) + swizzle_y(y)) * rect_w * 4);
        unsigned *o = (unsigned *)(out + y * stride);
        int sh = (y >> 1 & 1) * 8, s = (y + 2) >> 2 & 1; /* s: the two halves of a block change places */
        for (int x = 0; x < w; x += 16, p += 8, o += 4) {
            unsigned a = p[0] >> sh, b = p[1] >> sh, c = p[2] >> sh, d = p[3] >> sh;
            o[s] = (a & 255) | (b & 255) << 8 | (c & 255) << 16 | d << 24;
            o[2 + s] = (a >> 16 & 255) | (b >> 16 & 255) << 8 | (c & 0xff0000) | (d >> 16 & 255) << 24;
            a = p[4] >> sh, b = p[5] >> sh, c = p[6] >> sh, d = p[7] >> sh;
            o[s ^ 1] = (a & 255) | (b & 255) << 8 | (c & 255) << 16 | d << 24;
            o[2 + (s ^ 1)] = (a >> 16 & 255) | (b >> 16 & 255) << 8 | (c & 0xff0000) | (d >> 16 & 255) << 24;
        }
    }
    return 1;
}
static inline unsigned tc_pack4(const unsigned *p, int sh) /* 8 halfwords, one nibble of each */
{
    unsigned a = p[0] >> sh & 0xf000f, b = p[1] >> sh & 0xf000f, c = p[2] >> sh & 0xf000f, d = p[3] >> sh & 0xf000f;
    return ((a | a >> 12) & 255) | ((b | b >> 12) & 255) << 8 | ((c | c >> 12) & 255) << 16 | (d | d >> 12) << 24;
}
static int tc_copy4(unsigned char *out, int stride, int w, int h, const unsigned char *in, int rect_w)
{
    if ((w & 31) || (stride & 3) || ((uintptr_t)out & 3) || ((uintptr_t)in & 3) || (rect_w & 1))
        return 0;
    for (int y = 0; y < h; y++) {
        const unsigned *p = (const unsigned *)(in + (((y & ~15) >> 1) + swizzle_y(y)) * rect_w * 2);
        unsigned *o = (unsigned *)(out + y * stride);
        int sh = (y >> 1 & 1) * 4, r = ((y + 2) >> 2 & 1) * 16;
        for (int x = 0; x < w; x += 32, p += 8, o += 4) {
            unsigned a = tc_pack4(p, sh), b = tc_pack4(p, sh + 8), c = tc_pack4(p + 4, sh), d = tc_pack4(p + 4, sh + 8);
            if (r)
                a = a << 16 | a >> 16, b = b << 16 | b >> 16, c = c << 16 | c >> 16, d = d << 16 | d >> 16;
            o[0] = a, o[1] = b, o[2] = c, o[3] = d;
        }
    }
    return 1;
}
/* the levels: a 4 bit block is looked up by its entries, any block by its average, then comes the search */
enum { TC_BLOCKS = 1024, TC_MEANS = 1024 };
typedef struct {
    unsigned block[TC_BLOCKS], mean[TC_MEANS];
    unsigned char block_e[TC_BLOCKS], mean_e[TC_MEANS];
    unsigned colour[256]; unsigned char entry[256], start[257]; /* used entries in order of green; start: the first with green >= i (255 at most) */
    const unsigned *pal; int n;
} TcWork;
/* pal, used: the palette and the entries level 0 uses. The order of equal greens is by entry, as mip_decimate's insertion sort */
static void tc_begin(TcWork *w, const unsigned *pal, const unsigned char used[32], int entries)
{
    unsigned count[257];
    memset(count, 0, sizeof count), memset(w->block, 0, sizeof w->block), memset(w->mean, 0, sizeof w->mean);
    w->pal = pal, w->n = 0;
    for (int e = 0; e < entries; e++)
        if (used[e >> 3] >> (e & 7) & 1)
            count[(pal[e] >> 8 & 255) + 1]++, w->n++;
    for (int i = 1; i < 257; i++)
        count[i] += count[i - 1];
    for (int i = 0; i < 257; i++)
        w->start[i] = count[i] > 255 ? 255 : count[i];
    for (int e = 0; e < entries; e++)
        if (used[e >> 3] >> (e & 7) & 1) {
            int at = count[pal[e] >> 8 & 255]++;
            w->colour[at] = pal[e], w->entry[at] = (unsigned char)e;
        }
}
static inline int tc_distance(unsigned c, int cr, int cg, int cb)
{
    int dr = (int)(c & 255) - cr, dg = (int)(c >> 8 & 255) - cg, db = (int)(c >> 16 & 255) - cb;
    return 2 * dr * dr + 4 * dg * dg + 3 * db * db;
}
/* mip_nearest: the least distance; of equal ones the first that a walk out from the green meets, one up, one down in turn. Here all
   of up, then all of down, with that order kept for ties. limit: the distance of the block's nearest own entry, always reached */
static int tc_nearest(const TcWork *w, unsigned key, int limit)
{
    int cr = key & 255, cg = key >> 8 & 255, cb = key >> 16 & 255, n = w->n, lo = w->start[cg], best = -1, best_d = limit;
    unsigned alpha = key >> 24;
    while (lo < n && (int)(w->colour[lo] >> 8 & 255) < cg) /* 256 entries used and start cut at 255 */
        lo++;
    const unsigned *first = w->colour, *p, *end = first + n;
    for (p = first + lo; p < end; p++) {
        unsigned c = *p;
        int dg = (int)(c >> 8 & 255) - cg, d = 4 * dg * dg;
        if (d > best_d)
            break;
        if (c >> 24 != alpha)
            continue;
        int dr = (int)(c & 255) - cr, db = (int)(c >> 16 & 255) - cb;
        d += 2 * dr * dr + 3 * db * db;
        if (d < best_d || (d == best_d && best < 0))
            best_d = d, best = p - first;
    }
    int steps = best < 0 ? n : best - lo; /* down at the same step comes after up */
    for (p = first + lo - 1; p >= first; p--) {
        unsigned c = *p;
        int dg = (int)(c >> 8 & 255) - cg, d = 4 * dg * dg;
        if (d > best_d)
            break;
        if (c >> 24 != alpha)
            continue;
        int dr = (int)(c & 255) - cr, db = (int)(c >> 16 & 255) - cb;
        d += 2 * dr * dr + 3 * db * db;
        int at = lo - 1 - (p - first);
        if (d < best_d || (d == best_d && at < steps))
            best_d = d, best = p - first, steps = at;
    }
    return best < 0 ? -1 : w->entry[best];
}
static int tc_block(TcWork *w, int e0, int e1, int e2, int e3)
{
    unsigned a = w->pal[e0], b = w->pal[e1], c = w->pal[e2], d = w->pal[e3];
    if (((a ^ b) | (a ^ c) | (a ^ d)) >> 24)
        return e0; /* alphas differ: the corner texel */
    unsigned rb = ((a & 0xff00ff) + (b & 0xff00ff) + (c & 0xff00ff) + (d & 0xff00ff) + 0x20002) >> 2 & 0xff00ff;
    unsigned g = ((a & 0xff00) + (b & 0xff00) + (c & 0xff00) + (d & 0xff00) + 0x200) >> 2 & 0xff00;
    unsigned key = rb | g | (a & 0xff000000), slot = key * 2654435761u >> 22, tag = key ^ 0xffffffff; /* 0: empty */
    if (w->mean[slot] == tag && tag)
        return w->mean_e[slot];
    int cr = key & 255, cg = key >> 8 & 255, cb = key >> 16 & 255, near = tc_distance(a, cr, cg, cb), t;
    if ((t = tc_distance(b, cr, cg, cb)) < near) near = t;
    if ((t = tc_distance(c, cr, cg, cb)) < near) near = t;
    if ((t = tc_distance(d, cr, cg, cb)) < near) near = t;
    int e = tc_nearest(w, key, near);
    if (e < 0)
        return e0;
    w->mean[slot] = tag, w->mean_e[slot] = (unsigned char)e;
    return e;
}
/* one level from the level above (sw x 2h' texels in rows of src_stride bytes); out may be src: a texel is written after it was read */
static void tc_level8(TcWork *w, const unsigned char *src, int src_stride, unsigned char *out, int stride, int width, int height)
{
    for (int y = 0; y < height; y++) {
        const unsigned char *a = src + 2 * y * src_stride, *b = a + src_stride;
        unsigned char *o = out + y * stride;
        for (int x = 0; x < width; x++, a += 2, b += 2) {
            unsigned p = *(const unsigned short *)a, q = *(const unsigned short *)b, k = p | q << 16;
            if (p == q && (p & 255) == p >> 8) {
                o[x] = (unsigned char)p;
                continue;
            }
            o[x] = (unsigned char)tc_block(w, k & 255, k >> 8 & 255, k >> 16 & 255, k >> 24); /* blocks seldom repeat in 8 bit */
        }
    }
}
static inline int tc_block4(TcWork *w, unsigned p, unsigned q)
{
    if (p == q && (p & 15) == p >> 4)
        return p & 15;
    unsigned k = p | q << 8, slot = k * 2654435761u >> 22;
    if (w->block[slot] != k)
        w->block_e[slot] = (unsigned char)tc_block(w, p & 15, p >> 4, q & 15, q >> 4), w->block[slot] = k;
    return w->block_e[slot];
}
static void tc_level4(TcWork *w, const unsigned char *src, int src_stride, unsigned char *out, int stride, int width, int height)
{
    for (int y = 0; y < height; y++) {
        const unsigned char *a = src + 2 * y * src_stride, *b = a + src_stride;
        unsigned char *o = out + y * stride;
        for (int x = 0; x < width; x += 2, a += 2, b += 2) {
            int e = tc_block4(w, a[0], b[0]);
            *o++ = (unsigned char)(e | tc_block4(w, a[1], b[1]) << 4);
        }
    }
}
/* raster_used_entries of whole rows: a word at a time */
static void tc_used(const unsigned char *pixels, int bytes, int depth, unsigned char used[32])
{
    unsigned char seen[256];
    memset(seen, 0, sizeof seen), memset(used, 0, 32);
    const unsigned *p = (const unsigned *)pixels, *end = p + bytes / 4;
    unsigned last = ~*p;
    while (p < end) {
        const unsigned *stop = end - p > 512 ? p + 512 : end;
        for (; p < stop; p++) {
            unsigned v = *p;
            if (v == last)
                continue;
            last = v;
            seen[v & 255] = seen[v >> 8 & 255] = seen[v >> 16 & 255] = seen[v >> 24] = 1;
        }
        if (p == end)
            break;
        /* every 2 KB: nothing more to learn once the whole palette was seen */
        if (depth == 8) {
            int k = 0;
            while (k < 256 && seen[k])
                k++;
            if (k == 256)
                break;
        } else {
            unsigned nib = 0;
            for (int k = 0; k < 256 && nib != 0xffff; k++)
                if (seen[k])
                    nib |= 1u << (k & 15) | 1u << (k >> 4);
            if (nib == 0xffff)
                break;
        }
    }
    for (int i = 0; i < 256; i++)
        if (seen[i]) {
            if (depth == 8)
                used[i >> 3] |= 1 << (i & 7);
            else
                used[(i & 15) >> 3] |= 1 << (i & 7), used[i >> 7] |= 1 << (i >> 4 & 7);
        }
}
