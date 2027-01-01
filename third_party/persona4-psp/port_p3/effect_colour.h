/* The RGB mix of mdlEffectSamplePackedColor without the VU0 / MMI helpers (they unpack and pack byte by byte; on the PSP 1.5-2 ms a
   frame in battle windows full of effects). Same operations in the same order, so the same bits; vf2, vf10 and vf11 are left as the
   helpers leave them. 0: a blend that is not small and finite, the helpers do it (their Inf and NaN rules matter there). */
int p4_effect_colour = 1;
int p4_effect_rgb(unsigned start, unsigned end, float blend, int *out)
{
    if (!p4_effect_colour || !(blend > -65536.0f && blend < 65536.0f))
        return 0;
    const float n = 0.003921569f, inverse = 1.0f - blend;
    P4Reg *mix = &p4vu.vf[10], *to = &p4vu.vf[11], *scale = &p4vu.vf[2];
    unsigned packed = 0;
#define LANE(i) { \
        float a = (float)(int)(start >> (i) * 8 & 255) * n * inverse, b = (float)(int)(end >> (i) * 8 & 255) * n * blend; \
        int c = (int)((a + b) * 255.0f); \
        to->f[i] = b, mix->s[i] = c, packed |= (unsigned)(c & 255) << (i) * 8; }
    LANE(0) LANE(1) LANE(2) LANE(3)
#undef LANE
    scale->f[0] = 255.0f, scale->w[1] = scale->w[2] = scale->w[3] = 0;
    *out = (int)packed;
    return 1;
}
