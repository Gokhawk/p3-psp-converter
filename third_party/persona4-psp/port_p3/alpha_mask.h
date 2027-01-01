/* persona4-psp port/alpha_mask.h (MIT, ../LICENSE), retargeted to P3FES by tools/rwsky_port.py */
/* PSP writes framebuffer alpha through stencil, never fragment output.
 * Reconstruct each bit of textured/interpolated alpha with the GE alpha test.
 * Handles main-screen alpha-only masks (pixel_mask == 0x00ffffff), including Z-writing
 * masks and GS ATEST (AFAIL=KEEP or FB_ONLY) used by the Save/Load menu (issue #39). */

/* Lowest alpha bit reconstructed: crowded frames keep only the high bits (fewer passes, coarser soft edges). */
static unsigned alpha_mask_low = 1;

static void alpha_mask_zpass(int prim, int type, int count, const GuVertex *v, int ate, unsigned atst, int ref)
{
    static const unsigned char gu_atst[8] = { GU_NEVER, GU_ALWAYS, GU_LESS, GU_LEQUAL, GU_EQUAL, GU_GEQUAL, GU_GREATER, GU_NOTEQUAL };
    sceGuPixelMask(0xffffffff);
    sceGuDepthMask(GU_FALSE);
    if (ate) {
        sceGuEnable(GU_ALPHA_TEST);
        sceGuAlphaFunc(gu_atst[atst], ref, 0xff);
    } else {
        sceGuDisable(GU_ALPHA_TEST);
    }
    sceGuDrawArray(prim, type, count, 0, v);
}

/* Reconstruct alpha for AFAIL=KEEP (only pixels passing ATEST may touch framebuffer alpha). */
static void alpha_mask_keep(int prim, int type, int count, const GuVertex *v, unsigned atst, int ref)
{
    static const unsigned char gu_atst[8] = { GU_NEVER, GU_ALWAYS, GU_LESS, GU_LEQUAL, GU_EQUAL, GU_GEQUAL, GU_GREATER, GU_NOTEQUAL };
    sceGuPixelMask(0x00ffffff);
    sceGuEnable(GU_ALPHA_TEST);
    if (atst == 4) { /* GU_EQUAL: passing pixels have alpha == ref */
        sceGuAlphaFunc(GU_EQUAL, ref, 0xff);
        sceGuStencilFunc(GU_ALWAYS, ref, 0xff);
        sceGuDrawArray(prim, type, count, 0, v);
    } else if (atst == 2 || atst == 3) { /* GU_LESS / GU_LEQUAL: step down from ref so failing pixels stay untouched */
        int val = ref > 31 ? ((ref - (atst == 2)) & ~31) : 0;
        sceGuAlphaFunc(gu_atst[atst], ref, 0xff);
        sceGuStencilFunc(GU_ALWAYS, val, 0xff);
        sceGuDrawArray(prim, type, count, 0, v);
        for (int t = val; t > 0; t -= 32) {
            sceGuAlphaFunc(GU_LESS, t, 0xff);
            sceGuStencilFunc(GU_ALWAYS, t - 32, 0xff);
            sceGuDrawArray(prim, 0, count, 0, v);
        }
    } else if (atst == 5 || atst == 6) { /* GU_GEQUAL / GU_GREATER: step up from ref so failing pixels stay untouched */
        int val = ref < 224 ? ((ref + (atst == 6)) & ~31) : 224;
        sceGuAlphaFunc(gu_atst[atst], ref, 0xff);
        sceGuStencilFunc(GU_ALWAYS, val, 0xff);
        sceGuDrawArray(prim, type, count, 0, v);
        for (int t = val + 32; t <= 224; t += 32) {
            sceGuAlphaFunc(GU_GEQUAL, t, 0xff);
            sceGuStencilFunc(GU_ALWAYS, t == 224 ? 255 : t, 0xff);
            sceGuDrawArray(prim, 0, count, 0, v);
        }
    }
}

/* P3: a pass whose stencil value does not depend on the texture (no alpha test, or one that always passes) is drawn without
 * it: the GE fetches no texels. */
static void alpha_mask_plain(int prim, int type, int count, const GuVertex *v)
{
    int textured = texture_w > 1; /* bind_raster_body: 1 when nothing is bound; st_enable does not tell libgu */
    if (textured)
        ge_word(0x1E, 0); /* TME */
    sceGuDrawArray(prim, type, count, 0, v);
    if (textured)
        ge_word(0x1E, 1);
}

/* P3: a cloud mask is mostly empty, and its high steps pass in the middle only. For an upright quad each step is drawn as a
   sprite over the box of the texels that can reach it (small paletted textures; the boxes are kept per texture). The
   clear stays whole. mask_live: where the last mask can be above 0; the screen copy that follows on the same quad is cut to it.
   The same pixels as with the whole quad. */
int p4_mask_box = 1;
typedef struct { const void *pixels, *palette; unsigned generation, tick; signed char box[17][4]; } MaskBox; /* box[k]: texels with alpha >= 16k (k 0: > 0); x0 > x1: none */
static MaskBox mask_boxes[4];
static float mask_live[4], mask_rect[4];
static int mask_live_ok;

static const MaskBox *mask_box_find(void)
{
    const Raster *r = (const Raster *)render_state[1];
    if (!p4_mask_box || !r || r == &display_raster || r->depth > 8 || !r->palette || !r->originalPixels || rtt_find(r) ||
        r->width > 64 || r->height > 64 || (r->width & (r->width - 1)) || (r->height & (r->height - 1)) || r->width < 8)
        return 0;
    static unsigned tick;
    MaskBox *m = mask_boxes;
    tick++;
    for (int i = 0; i < 4; i++) {
        MaskBox *e = &mask_boxes[i];
        if (e->pixels == r->originalPixels && e->palette == r->palette && e->generation == texture_generation) {
            e->tick = tick;
            return e;
        }
        if (e->tick < m->tick) m = e;
    }
    const SwizzleHead *sw = swizzle_head(r->originalPixels);
    const unsigned *entry = (const unsigned *)r->palette;
    unsigned wbytes = sw ? sw->wbytes : r->width * r->depth / 8;
    m->pixels = r->originalPixels, m->palette = r->palette, m->generation = texture_generation, m->tick = tick;
    for (int k = 0; k < 17; k++)
        m->box[k][0] = m->box[k][1] = 127, m->box[k][2] = m->box[k][3] = -1;
    for (int y = 0; y < r->height; y++)
        for (int x = 0; x < r->width; x++) {
            unsigned xb = x * r->depth / 8, at = sw ? (y & ~7u) * wbytes + (xb & ~15u) * 8 + (y & 7) * 16 + (xb & 15) : y * wbytes + xb;
            unsigned p = r->originalPixels[at], a = entry[r->depth == 8 ? p : x & 1 ? p >> 4 : p & 15] >> 24;
            for (int k = 0; k < 17 && (k ? a >= 16u * k : a > 0); k++) {
                signed char *b = m->box[k];
                if (x < b[0]) b[0] = x;
                if (y < b[1]) b[1] = y;
                if (x > b[2]) b[2] = x;
                if (y > b[3]) b[3] = y;
            }
        }
    return m;
}
/* the upright quad's corners; 0: not one, or its texture coordinates leave the texture */
static int mask_quad_corners(int prim, int count, const GuVertex *v, GuVertex *tl, GuVertex *br)
{
    P4FeedbackRect q;
    if (prim != GU_TRIANGLES || count != 6)
        return 0;
    GuVertex w[6]; /* p4_feedback_rect wants the corners inside the screen: only the shape matters here */
    for (int i = 0; i < 6; i++) {
        if (!(fabsf(v[i].x) < 2048 && fabsf(v[i].y) < 2048))
            return 0;
        w[i] = v[i], w[i].x = v[i].x == v[0].x ? 0 : v[i].x > v[0].x ? 100 : -100, w[i].y = v[i].y == v[0].y ? 0 : v[i].y > v[0].y ? 100 : -100;
    }
    float mx = 0, my = 0;
    for (int i = 0; i < 6; i++) {
        if (w[i].x < mx) mx = w[i].x;
        if (w[i].y < my) my = w[i].y;
    }
    for (int i = 0; i < 6; i++)
        w[i].x -= mx, w[i].y -= my;
    if (!p4_feedback_rect(w, 6, &q))
        return 0;
    for (int i = 0; i < 6; i++) {
        if (w[i].x == 0 && w[i].y == 0) *tl = v[i];
        if (w[i].x == 100 && w[i].y == 100) *br = v[i];
    }
    for (int i = 0; i < 6; i++) /* every vertex on one of the two edges, not merely on the same side */
        if ((v[i].x != tl->x && v[i].x != br->x) || (v[i].y != tl->y && v[i].y != br->y))
            return 0;
    return tl->u >= 0 && tl->v >= 0 && br->u <= texture_w && br->v <= texture_h && tl->u < br->u && tl->v < br->v;
}
/* the part of the quad where the product of texel and vertex alpha can be >= t: a sprite's two corners */
static int mask_cut(const MaskBox *m, const GuVertex *tl, const GuVertex *br, int t, GuVertex *out)
{
    unsigned va = tl->colour >> 24, need = t > 3 && va ? (t - 3) * 255u / va : 0;
    if (need > 255)
        need = 255;
    const signed char *b = m->box[need / 16];
    if (b[0] > b[2])
        return 0;
    /* filtering reaches one texel further; at the texture's edge it can wrap to the other side */
    int w = (int)texture_w, h = (int)texture_h, fx = b[0] == 0 || b[2] == w - 1, fy = b[1] == 0 || b[3] == h - 1;
    float u0 = fx ? 0 : b[0] - 1, u1 = fx ? w : b[2] + 2, v0 = fy ? 0 : b[1] - 1, v1 = fy ? h : b[3] + 2;
    float du = (br->u - tl->u) / (br->x - tl->x), dv = (br->v - tl->v) / (br->y - tl->y);
    float x0 = floorf(tl->x + (u0 - tl->u) / du), x1 = ceilf(tl->x + (u1 - tl->u) / du);
    float y0 = floorf(tl->y + (v0 - tl->v) / dv), y1 = ceilf(tl->y + (v1 - tl->v) / dv);
    out[0] = *tl, out[1] = *br;
    if (x0 > tl->x) out[0].x = x0, out[0].u = tl->u + (x0 - tl->x) * du;
    if (y0 > tl->y) out[0].y = y0, out[0].v = tl->v + (y0 - tl->y) * dv;
    if (x1 < br->x) out[1].x = x1, out[1].u = tl->u + (x1 - tl->x) * du;
    if (y1 < br->y) out[1].y = y1, out[1].v = tl->v + (y1 - tl->y) * dv;
    return out[0].x < out[1].x && out[0].y < out[1].y;
}

/* Clear the covered pixels' alpha, then reconstruct it with a byte-aligned GU_GEQUAL ramp.
 * Uses only PixelMask(0x00ffffff) so PPSSPP stays on the native stencil path (no bit-level
 * PixelMask fallback) and PSP runs fewer full-screen passes when limit < 255 or coarse. */
static void alpha_mask_bits(int prim, int type, int count, const GuVertex *v, unsigned limit)
{
    sceGuPixelMask(0x00ffffff);
    sceGuAlphaFunc(GU_ALWAYS, 0, 0xff);
    sceGuStencilFunc(GU_ALWAYS, 0, 0xff);
    alpha_mask_plain(prim, type, count, v);
    if (!limit)
        return;
    /* P3: an untextured gradient (the opening circle of a battle, btlFade.c) shows its steps as rings: half as wide there */
    unsigned step = !render_state[1] ? 16 : alpha_mask_low >= 32 ? 64 : 32;
    GuVertex tl, br;
    const MaskBox *boxes = 0;
    int upright = mask_quad_corners(prim, count, v, &tl, &br);
    if (upright && (boxes = mask_box_find())) {
        int first = 1;
        mask_live_ok = 1;
        mask_rect[0] = tl.x, mask_rect[1] = tl.y, mask_rect[2] = br.x, mask_rect[3] = br.y;
        mask_live[0] = mask_live[1] = mask_live[2] = mask_live[3] = 0;
        for (unsigned t = limit < step ? 0 : step; t <= limit && t <= 224; t += step, first = 0) {
            unsigned pass = limit < step ? (limit + 1) / 2 : t, val = limit < step ? limit : t + step > 255 ? 255 : t;
            GuVertex *q = sceGuGetMemory(2 * sizeof *q);
            if (!mask_cut(boxes, &tl, &br, pass, q))
                break;
            if (first)
                mask_live[0] = q[0].x, mask_live[1] = q[0].y, mask_live[2] = q[1].x, mask_live[3] = q[1].y;
            sceGuAlphaFunc(GU_GEQUAL, (int)pass, 0xff);
            sceGuStencilFunc(GU_ALWAYS, (int)val, 0xff);
            sceGuDrawArray(GU_SPRITES, type, 2, 0, q);
            if (limit < step)
                break;
        }
        return;
    }
    if (limit < step) {
        sceGuAlphaFunc(GU_GEQUAL, (int)((limit + 1) / 2), 0xff);
        sceGuStencilFunc(GU_ALWAYS, (int)limit, 0xff);
        sceGuDrawArray(prim, 0, count, 0, v);
        return;
    }
    for (unsigned t = step; t <= limit && t <= 256 - step; t += step) {
        unsigned val = (t + step > 255) ? 255 : t;
        sceGuAlphaFunc(GU_GEQUAL, (int)t, 0xff);
        sceGuStencilFunc(GU_ALWAYS, (int)val, 0xff);
        sceGuDrawArray(prim, 0, count, 0, v);
    }
}

/* Sign of point against the line a-b, 0 when too close to call after GE subpixel rounding. */
static int alpha_mask_side(const GuVertex *a, const GuVertex *b, const GuVertex *p)
{
    float dx = b->x - a->x, dy = b->y - a->y, x = p->x - a->x, y = p->y - a->y;
    float area = dx * y - dy * x, margin = (fabsf(dx) + fabsf(dy) + fabsf(x) + fabsf(y) + 1.0f) / 8;
    return area > margin ? 1 : area < -margin ? -1 : 0;
}

/* Two triangles on opposite sides of a shared diagonal: a convex quad, each pixel covered once. */
static int alpha_mask_quad(int prim, int count, const GuVertex *v)
{
    if ((prim != GU_TRIANGLE_STRIP || count != 4) && (prim != GU_TRIANGLES || count != 6))
        return 0;
    for (int i = 0; i < count; i++)
        if (!(fabsf(v[i].x) < 1024 && fabsf(v[i].y) < 1024))
            return 0;
    if (count == 4)
        return alpha_mask_side(v + 1, v + 2, v) * alpha_mask_side(v + 1, v + 2, v + 3) == -1;
    if (v[0].x == v[3].x && v[0].y == v[3].y && v[2].x == v[4].x && v[2].y == v[4].y)
        return alpha_mask_side(v, v + 2, v + 1) * alpha_mask_side(v, v + 2, v + 5) == -1;
    return 0;
}

static int draw_2d_alpha_mask(int prim, int count, const GuVertex *v)
{
    if (count <= 0) return 0;
    if (pixel_mask == 0x00ffffff) mask_live_ok = 0;
    unsigned test = sky_state[3], alpha = v[0].colour >> 24;
    if (!p4_2d_alpha_masks || pixel_mask != 0x00ffffff || rtt_target || (test & (1u << 14)) ||
        (prim != GU_TRIANGLES && prim != GU_TRIANGLE_STRIP && prim != GU_TRIANGLE_FAN))
        return 0;
    unsigned atst = (test >> 1) & 7, afail = (test >> 12) & 3;
    int ate = (test & 1) && atst != 1;
    if (ate && afail > 1)
        return 0;
    int keep_atest = ate && afail == 0;
    if (keep_atest && atst == 0) /* GU_NEVER + KEEP: no pixel passes */
        return 1;
    if (keep_atest && atst == 7) /* GU_NOTEQUAL + KEEP: not handled */
        return 0;
    int ref = (int)((test >> 4) & 0xff) * 2;
    if (ref > 255) ref = 255;
    int zwrite = render_state[RS_ZWRITE];
    int uniform = !render_state[1] || (bound_alpha_min == 255 && bound_alpha_max == 255) || !alpha;
    for (int i = 1; i < count && uniform; ++i)
        uniform = (v[i].colour >> 24) == alpha;
    const int type = GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D;
    static const unsigned char gu_atst[8] = { GU_NEVER, GU_ALWAYS, GU_LESS, GU_LEQUAL, GU_EQUAL, GU_GEQUAL, GU_GREATER, GU_NOTEQUAL };
    sceGuEnable(GU_STENCIL_TEST);
    sceGuStencilOp(GU_KEEP, GU_KEEP, GU_REPLACE);
    if (uniform) {
        if (keep_atest) {
            sceGuEnable(GU_ALPHA_TEST);
            sceGuAlphaFunc(gu_atst[atst], ref, 0xff);
            sceGuStencilFunc(GU_ALWAYS, alpha, 0xff);
            sceGuDrawArray(prim, type, count, 0, v);
            sceGuDisable(GU_ALPHA_TEST);
        } else if (ate && zwrite) { /* FB_ONLY with ZWRITE: all pixels write stencil, passing pixels write Z */
            sceGuDisable(GU_ALPHA_TEST);
            sceGuDepthMask(GU_TRUE);
            sceGuStencilFunc(GU_ALWAYS, alpha, 0xff);
            alpha_mask_plain(prim, type, count, v);
            alpha_mask_zpass(prim, type, count, v, 1, atst, ref);
            sceGuDisable(GU_ALPHA_TEST);
            sceGuPixelMask(pixel_mask);
        } else {
            sceGuDisable(GU_ALPHA_TEST);
            sceGuStencilFunc(GU_ALWAYS, alpha, 0xff);
            alpha_mask_plain(prim, type, count, v);
        }
    } else if (keep_atest) {
        if (zwrite && atst != 4)
            sceGuDepthMask(GU_TRUE);
        alpha_mask_keep(prim, type, count, v, atst, ref);
        if (zwrite && atst != 4)
            alpha_mask_zpass(prim, type, count, v, 1, atst, ref);
        sceGuDisable(GU_ALPHA_TEST);
        sceGuPixelMask(pixel_mask);
        sceGuStencilFunc(GU_ALWAYS, alpha, 0xff);
    } else {
        /* MODULATE cannot raise alpha: bits above the product's ceiling stay 0 (cleared). */
        unsigned vmax = 0;
        for (int i = 0; i < count; ++i)
            if ((v[i].colour >> 24) > vmax) vmax = v[i].colour >> 24;
        unsigned limit = render_state[1] ? p4_alpha_product_ceiling(bound_alpha_max, vmax) : vmax;
        if (zwrite)
            sceGuDepthMask(GU_TRUE);
        sceGuEnable(GU_ALPHA_TEST);
        if (alpha_mask_quad(prim, count, v)) {
            /* One fragment per pixel: the whole quad at once (from the persona4-portable fork, home21-22). */
            alpha_mask_bits(prim, type, count, v, limit);
        } else {
            /* Finish each triangle before the next: overlapping triangles must
             * overwrite alpha, rather than OR their separate bit planes. */
            int triangles = prim == GU_TRIANGLES ? count / 3 : count - 2;
            for (int i = 0; i < triangles; ++i) {
                const GuVertex *tri = v + i * 3;
                if (prim != GU_TRIANGLES) {
                    GuVertex *copy = sceGuGetMemory(3 * sizeof *copy);
                    if (prim == GU_TRIANGLE_FAN) {
                        copy[0] = v[0]; copy[1] = v[i + 1]; copy[2] = v[i + 2];
                    } else {
                        copy[0] = v[i + (i & 1)]; copy[1] = v[i + !(i & 1)]; copy[2] = v[i + 2];
                    }
                    tri = copy;
                }
                alpha_mask_bits(GU_TRIANGLES, type, 3, tri, limit);
            }
        }
        if (zwrite)
            alpha_mask_zpass(prim, type, count, v, ate, atst, ref);
        sceGuDisable(GU_ALPHA_TEST);
        sceGuPixelMask(pixel_mask);
        sceGuStencilFunc(GU_ALWAYS, alpha, 0xff);
    }
    return 1;
}
