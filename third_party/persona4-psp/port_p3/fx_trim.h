/* fx_trim.h (P3FES hybrid, 2026-12-23), included by ptank.h: the empty corners of big particles are not filled.
   The All-Out Attack's cloud is one tank of 45 overlapping quads, 13 screens of blended fill (tools/session/v_fill.py), and only
   55 % of its 32x32 texture lies inside the 8-sided hull of the texels with alpha above 0. draw_ptank_body's alpha test drops
   alpha 0, so a quad cut to that hull gives the same picture for less GE work. */
int p4_fx_trim = 1;
int p4_fx_trim_px = 4000; /* a particle covering fewer pixels stays a quad: more corners would cost more than the fill saves */
enum { FT_TEX = 24, FT_MAX_TEXELS = 128 * 128, FT_CORNERS = 8, FT_MAX_OUT = (FT_CORNERS - 2) * 3 };
typedef struct { const unsigned char *pixels, *palette; unsigned generation, frame, sum; short w, h, ok; float lim[8]; } TrimTex; /* lim: u0 u1 v0 v1 (u+v)0 1 (u-v)0 1, texels */
typedef struct { float x, y, u, v; } TrimCorner; /* x, y: -1..1 along the particle's half axes */
static TrimTex *ft_tex;
static unsigned ft_cut, ft_big, ft_near, ft_built;

static unsigned ft_sum(const Raster *r, const SwizzleHead *sw) /* the texels and the palette: a texture can be replaced in place */
{
    unsigned h = hash_words(2166136261u, r->originalPixels, (sw ? sw->wbytes * sw->rows : r->width * r->height * r->depth / 8) & ~3u);
    return r->depth <= 8 ? hash_words(h, r->palette, r->depth == 8 ? 1024 : 64) : h;
}
static const TrimTex *ft_find(const Raster *r)
{
    if (r->depth != 4 && r->depth != 8)
        return 0;
    if (r->width * r->height > FT_MAX_TEXELS || r->width < 8 || r->height < 8 || (r->width & (r->width - 1)) || (r->height & (r->height - 1)) || !r->palette)
        return 0;
    if (!ft_tex && !(ft_tex = calloc(FT_TEX, sizeof *ft_tex)))
        return 0;
    const SwizzleHead *sw = swizzle_head(r->originalPixels);
    if (sw && sw->levels > 1)
        return 0; /* a mipmap texel reaches further */
    TrimTex *t = 0, *old = ft_tex;
    for (int i = 0; i < FT_TEX && !t; i++) {
        if (ft_tex[i].pixels == r->originalPixels && ft_tex[i].palette == r->palette && ft_tex[i].w == r->width && ft_tex[i].h == r->height)
            t = &ft_tex[i];
        else if (ft_tex[i].frame < old->frame)
            old = &ft_tex[i];
    }
    if (t && t->frame == cache_frame && t->generation == texture_generation)
        return t;
    unsigned sum = ft_sum(r, sw);
    if (t && t->sum == sum) {
        t->frame = cache_frame, t->generation = texture_generation;
        return t;
    }
    t = t ? t : old;
    ft_built++;
    int w = r->width, h = r->height, bpp = r->depth, stride = sw ? (int)sw->wbytes : w * bpp / 8, any = 0;
    int l[8] = { 999, -999, 999, -999, 999, -999, 999, -999 };
    for (int y = -1; y <= h; y++) /* one texel round the edge: the wrapped neighbour a bilinear sample reaches */
        for (int x = -1; x <= w; x++) {
            int tx = x & (w - 1), ty = y & (h - 1), bx = tx * bpp >> 3;
            unsigned c = r->originalPixels[sw ? (ty >> 3) * (stride * 8) + (bx >> 4) * 128 + (ty & 7) * 16 + (bx & 15) : ty * stride + bx];
            if (bpp == 4)
                c = c >> (tx & 1) * 4 & 15;
            if (!r->palette[c * 4 + 3])
                continue;
            int q[4] = { x, y, x + y, x - y };
            for (int i = 0; i < 4; i++) {
                if (q[i] < l[i * 2]) l[i * 2] = q[i];
                if (q[i] > l[i * 2 + 1]) l[i * 2 + 1] = q[i];
            }
            any = 1;
        }
    /* a sample at (u, v) reads the texels whose centres are less than 1 away on both axes */
    static const float reach[8] = { -0.5f, 1.5f, -0.5f, 1.5f, -1, 3, -2, 2 };
    for (int i = 0; i < 8; i++)
        t->lim[i] = l[i] + reach[i];
    int in = 0;
    for (int y = 0; y < h; y += 2)
        for (int x = 0; x < w; x += 2)
            in += any && x + 1 > t->lim[0] && x + 1 < t->lim[1] && y + 1 > t->lim[2] && y + 1 < t->lim[3] && x + y + 2 > t->lim[4] && x + y + 2 < t->lim[5] && x - y > t->lim[6] && x - y < t->lim[7];
    t->pixels = r->originalPixels, t->palette = r->palette, t->w = w, t->h = h, t->sum = sum;
    t->frame = cache_frame, t->generation = texture_generation;
    t->ok = any && in * 400 <= w * h * 88;
    return t;
}
/* the hull of the texture as corners of a particle with these UVs; 0: leave the quad */
static __attribute__((noinline)) int ft_polygon(const TrimTex *t, const float uv[4], TrimCorner out[FT_CORNERS])
{
    for (int i = 0; i < 4; i++)
        if (!(uv[i] >= 0 && uv[i] <= 1))
            return 0;
    const float tw = t->w, th = t->h, du = uv[2] - uv[0], dv = uv[3] - uv[1];
    float p[2][12][2] = { { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } } }; /* along u and v, in the quad's order round the edge */
    int n = 4, s = 0;
    for (int i = 0; i < 8; i++) { /* inside where g0 + gu x + gv y >= 0 */
        float cu = i == 2 || i == 3 ? 0 : 1, cv = i < 2 ? 0 : i < 6 ? 1 : -1, sg = i & 1 ? -1 : 1;
        float g0 = sg * (cu * uv[0] * tw + cv * uv[1] * th - t->lim[i]), gu = sg * cu * du * tw, gv = sg * cv * dv * th;
        int o = 0;
        for (int k = 0; k < n; k++) {
            const float *a = p[s][k], *b = p[s][k + 1 < n ? k + 1 : 0];
            float ga = g0 + gu * a[0] + gv * a[1], gb = g0 + gu * b[0] + gv * b[1];
            if (ga >= 0)
                p[!s][o][0] = a[0], p[!s][o++][1] = a[1];
            if ((ga >= 0) != (gb >= 0)) {
                float y = ga / (ga - gb);
                p[!s][o][0] = a[0] + y * (b[0] - a[0]), p[!s][o++][1] = a[1] + y * (b[1] - a[1]);
            }
            if (o > 10)
                return 0;
        }
        n = o, s = !s;
    }
    if (n < 3 || n > FT_CORNERS)
        return 0;
    float area = 0;
    for (int i = 0; i < n; i++) {
        const float *a = p[s][i], *b = p[s][i + 1 < n ? i + 1 : 0];
        area += a[0] * b[1] - b[0] * a[1];
        out[i] = (TrimCorner){ a[0] * 2 - 1, 1 - a[1] * 2, uv[0] + du * a[0], uv[1] + dv * a[1] };
    }
    return fabsf(area) * 0.5f <= 0.85f ? n : 0;
}
static void fx_trim_report(void)
{
    if (ft_big | ft_near)
        p4_log("fx trim %d: big particles %u cut %u, big at the near plane %u, textures read %u per 256 frames\n", p4_fx_trim, ft_big, ft_cut, ft_near, ft_built);
    ft_cut = ft_big = ft_near = ft_built = 0;
    if (fx_swz_binds | fx_swz_made | fx_swz_no)
        p4_log("fx swz %d: swizzled copies bound %u made %u no memory %u per 256 frames, stale %u\n", p4_fx_swz, fx_swz_binds, fx_swz_made, fx_swz_no, fx_swz_bad);
    fx_swz_binds = fx_swz_made = fx_swz_no = 0;
}
