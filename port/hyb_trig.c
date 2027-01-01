/* The arithmetic below is after fdlibm (e_rem_pio2f, k_sinf, k_cosf):
 * ====================================================
 * Copyright (C) 1993 by Sun Microsystems, Inc. All rights reserved.
 *
 * Developed at SunPro, a Sun Microsystems, Inc. business.
 * Permission to use, copy, modify, and distribute this
 * software is freely granted, provided that this notice
 * is preserved.
 * ====================================================
 */
/* sinf and cosf (P3FES hybrid, 2026-12-23): newlib's arithmetic (fdlibm: e_rem_pio2f, k_sinf, k_cosf; Copyright (C) 1993 by
   Sun Microsystems, Inc., freely granted) in one function without calls, bit for bit the same results. The effects ask for
   thousands of angles a frame; newlib's four calls each were 1.5 ms of the heaviest battle frames (PSP test 24). An angle
   close to a multiple of pi/2 or above 128 pi/2 takes newlib's own reduction. tools/session/trigtest.c compares them. */
extern int __ieee754_rem_pio2f(float x, float *y);
#ifndef HYB_SINF
#define HYB_SINF sinf
#define HYB_COSF cosf
#endif
typedef union { float f; unsigned u; } Bits;
#define F(h) (((Bits){ .u = (h) }).f)

/* invpio2, pio2_1, pio2_1t; C1-C6; S2-S6, S1; 1/2, 1, 9/32 */
static const Bits table[] __attribute__((aligned(64))) = {{ .u = 0x3f22f984 }, { .u = 0x3fc90f80 }, { .u = 0x37354443 }, { .u = 0x3d2aaaab }, { .u = 0xbab60b61 }, { .u = 0x37d00d01 }, { .u = 0xb493f27c }, { .u = 0x310f74f6 }, { .u = 0xad47d74e }, { .u = 0x3c088889 }, { .u = 0xb9500d01 }, { .u = 0x3638ef1b }, { .u = 0xb2d72f34 }, { .u = 0x2f2ec9d3 }, { .u = 0xbe2aaaab }, { .u = 0x3f000000 }, { .u = 0x3f800000 }, { .u = 0x3e900000 }};

static inline __attribute__((always_inline)) float trig(float x, int quarter)
{
    Bits b = { x };
    const float *c = &table[0].f;
    __asm__("" : "+r"(c)); /* loads from one place instead of an address for each constant */
    unsigned ix = b.u & 0x7fffffff;
    float y = 0;
    int n = 0, tail = 0;
    if (ix > 0x3f490fd8) {
        if (ix >= 0x7f800000)
            return x - x;
        tail = 1;
        if (ix <= 0x43490f80) {
            Bits a = { .u = ix }, z;
            n = (int)(a.f * c[0] + c[15]);
            float fn = (float)n, r = a.f - fn * c[1], w = fn * c[2];
            z.f = r - w;
            if ((int)(ix >> 23) - (int)(z.u >> 23 & 0xff) > 8)
                goto newlib;
            y = (r - z.f) - w;
            x = z.f;
            if (b.u >> 31)
                x = -x, y = -y, n = -n;
        } else {
            float v[2];
        newlib:
            n = __ieee754_rem_pio2f(b.f, v);
            x = v[0], y = v[1];
        }
    }
    n += quarter;
    b.f = x, ix = b.u & 0x7fffffff;
    float z = x * x, r;
    if (n & 1) { /* k_cosf */
        if (ix < 0x32000000)
            r = c[16];
        else {
            float p = z * (c[3] + z * (c[4] + z * (c[5] + z * (c[6] + z * (c[7] + z * c[8])))));
            if (ix < 0x3e99999a)
                r = c[16] - (c[15] * z - (z * p - x * y));
            else {
                float q = ix > 0x3f480000 ? c[17] : F(ix - 0x01000000);
                r = (c[16] - q) - ((c[15] * z - q) - (z * p - x * y));
            }
        }
    } else if (ix < 0x32000000) /* k_sinf */
        r = x;
    else {
        float v = z * x, s = c[9] + z * (c[10] + z * (c[11] + z * (c[12] + z * c[13])));
        r = tail ? x - ((z * (c[15] * y - v * s) - y) - v * c[14]) : x + v * (c[14] + z * s);
    }
    return n & 2 ? -r : r;
}
float HYB_SINF(float x) { return trig(x, 0); }
float HYB_COSF(float x) { return trig(x, 1); }
