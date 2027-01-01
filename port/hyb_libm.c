/* EE libm bodies psp_reasm refuses ("no free fp": the routine uses every FPU register). 0x52b800 is __ieee754_powf
   (decomp src/lib/sce/libm/sf_tan.c: the wrapper 0x52ea48 tail-calls it); RW's RwImageSetGamma (0x4cdb50) builds the
   image gamma tables with it: a stub left every texture read through RwImageGammaCorrect black (bust-ups). */
#include <math.h>

float func_0052b800(float x, float y)
{
    return powf(x, y);
}

/* acosf, asinf, acos of the game's own code (link.py --wrap). The EE's FPU cuts towards zero, so the product of two unit
   vectors never passes 1 there; the PSP rounds to nearest: for two EQUAL directions 23 % of the products are 1.0000001,
   and the answer was NaN. Hit: "is the turn / the look-at finished" (btlTargetQuatAngle, mdlHierarchyUpdateWithLookAt),
   both asked exactly when the two directions are equal. Only rwmath.c's func_0052abd8 had this rule, and the game never
   called that one ("acos inputs clamped 0" in every PSP log). */
void hyb_log(const char *fmt, ...);
unsigned hyb_acos_cut;
float __real_acosf(float);
float __real_asinf(float);
double __real_acos(double);
static float unit(float x, void *from)
{
    if (x >= -1.0f && x <= 1.0f)
        return x;
    if (x != x)
        return x;
    unsigned n = ++hyb_acos_cut;
    if (n == 1 || n == 100 || n == 10000)
        hyb_log("acos: input above 1 cut, %u times (from %08x)\n", n, (unsigned)from);
    return x > 0.0f ? 1.0f : -1.0f;
}
float __wrap_acosf(float x) { return __real_acosf(unit(x, __builtin_return_address(0))); }
float __wrap_asinf(float x) { return __real_asinf(unit(x, __builtin_return_address(0))); }
double __wrap_acos(double x) { return __real_acos(x > 1.0 ? 1.0 : x < -1.0 ? -1.0 : x); }
