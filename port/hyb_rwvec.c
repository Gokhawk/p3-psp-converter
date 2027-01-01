/* The RW Sky driver's VU0 vector bodies (the engine's vector module calls them for RwV3dTransformPoint(s) and
   RwV3dTransformVector; psp_reasm refuses VU0 macro code). persona4-psp's rwmath.c has the fourth one, 0x4e4020
   (TransformVectors). Retail 0x4e3ec0..0x4e4018: out = x * right + y * up + z * at (+ pos for points), xyz only; the
   matrix rows are 16-byte RwMatrix rows. Point loops read the next input before storing: in place is fine. */
typedef struct { float x, y, z; } V3;

static inline void rot(V3 *o, const V3 *v, const float *m, int point)
{
    float x = v->x, y = v->y, z = v->z;
    o->x = x * m[0] + y * m[4] + z * m[8] + (point ? m[12] : 0.0f);
    o->y = x * m[1] + y * m[5] + z * m[9] + (point ? m[13] : 0.0f);
    o->z = x * m[2] + y * m[6] + z * m[10] + (point ? m[14] : 0.0f);
}

V3 *func_004e3ec0(V3 *out, const V3 *in, const float *m) /* PointSingle */
{
    rot(out, in, m, 1);
    return out;
}

V3 *func_004e3f20(V3 *out, const V3 *in, int count, const float *m) /* Points */
{
    for (int i = 0; i < count; i++)
        rot(&out[i], &in[i], m, 1);
    return out;
}

V3 *func_004e3fc0(V3 *out, const V3 *in, const float *m) /* VectorSingle */
{
    rot(out, in, m, 0);
    return out;
}
