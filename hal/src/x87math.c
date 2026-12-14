/* x87math.c - the out-of-line maths functions of mga/x87math.h: exp, log, pow, sin and cos with the x87's F2XM1,
 * FSCALE, FYL2X, FSIN, FCOS and FSINCOS, for DOS-GL in place of DJGPP's libm (fdlibm, software). Empty elsewhere.
 * Each function's special values are sorted out by its argument's bits (no FPU compare: each reads the status word)
 * before the instructions, which then see finite arguments in their ranges only (pow's y log2 |x|, which may
 * overflow, alone is compared on the FPU). gl/Makefile builds this file with -ffunction-sections, as the last of
 * libGL.a's objects: its code lands after the hot code (mga/types.h, MGA_HOT). */
#include "mga/x87math.h"

#ifdef MGA_X87MATH

typedef union { float f; uint32_t u; } fbits;
typedef union { double d; struct { uint32_t lo, hi; } w; } dbits;

#define INFF __builtin_huge_valf()
#define INF  __builtin_huge_val()

/* The value rounded to the type, through memory: GCC (excess precision "fast") would otherwise return the x87's
 * register as it is. */
static inline float to_float(long double v)
{
    float f;
    __asm__("fstps %0" : "=m"(f) : "t"(v) : "st");
    return f;
}
static inline double to_double(long double v)
{
    double d;
    __asm__("fstpl %0" : "=m"(d) : "t"(v) : "st");
    return d;
}

/* 2^t for finite |t| < 2^14: FRNDINT's n leaves t - n within (-1, 1) in any rounding mode (F2XM1's range is
 * [-1, 1]), and FSCALE adds n to the exponent (glibc's old mathinline.h's sequence). */
static inline long double exp2_core(long double t)
{
    long double v, n;
    __asm__("fld %%st(0)\n\t"
            "frndint\n\t"
            "fxch\n\t"
            "fsub %%st(1), %%st\n\t"
            "f2xm1"
            : "=t"(v), "=u"(n) : "0"(t));
    v += 1.0L;
    __asm__("fscale" : "=t"(v) : "0"(v), "u"(n));
    return v;
}

/* e^x = 2^(x log2 e), for finite |x| < 2^14 / log2 e: the float's (x log2 e is rounded at the FPU's precision,
 * which a float result doesn't see at 53 or 64 bits) */
static inline long double exp_core(long double x)
{
    long double v, n;
    __asm__("fldl2e\n\t"
            "fmulp\n\t"
            "fld %%st(0)\n\t"
            "frndint\n\t"
            "fxch\n\t"
            "fsub %%st(1), %%st\n\t"
            "f2xm1"
            : "=t"(v), "=u"(n) : "0"(x));
    v += 1.0L;
    __asm__("fscale" : "=t"(v) : "0"(v), "u"(n));
    return v;
}

/* 2^t for any t (pow's y log2 |x|, which may be infinite): NaN stays, beyond the core's range +inf or 0 */
static long double exp2_any(long double t)
{
    if (t > -16384.0L && t < 16384.0L)
        return exp2_core(t);
    if (t != t)
        return t;
    return t > 0 ? (long double)INF : 0.0L;
}

static inline long double ln_core(long double x)        /* FYL2X with ln 2: ln x; 0 -inf, negative NaN */
{
    long double r;
    __asm__("fldln2\n\tfxch\n\tfyl2x" : "=t"(r) : "0"(x) : "st(1)");
    return r;
}
static inline long double log2_core(long double x)
{
    long double r;
    __asm__("fld1\n\tfxch\n\tfyl2x" : "=t"(r) : "0"(x) : "st(1)");
    return r;
}
static inline long double ylog2x(long double y, long double x)  /* y log2 x */
{
    long double r;
    __asm__("fyl2x" : "=t"(r) : "0"(x), "u"(y) : "st(1)");
    return r;
}

/* x reduced by 2 pi with FPREM1 (partial remainders until C2 clears), for FSIN and FCOS beyond |x| < 2^63 */
static long double reduce_2pi(long double x)
{
    long double r;
    __asm__("fldpi\n\t"
            "fadd %%st(0), %%st\n\t"
            "fxch %%st(1)\n"
            "1:\tfprem1\n\t"
            "fnstsw %%ax\n\t"
            "testl $0x400, %%eax\n\t"
            "jnz 1b\n\t"
            "fstp %%st(1)"
            : "=t"(r) : "0"(x) : "eax", "st(1)");
    return r;
}

/* ---- Float ---------------------------------------------------------------------------------------------------- */

float mga_expf(float x)
{
    fbits b = { x };
    uint32_t a = b.u & 0x7FFFFFFFu;
    if (a >= 0x43000000u)                       /* |x| >= 128 (beyond a float either way), inf, NaN */
        return a > 0x7F800000u ? x + x : (b.u >> 31) ? 0.0f : INFF;
    return to_float(exp_core(x));
}

float mga_exp2f(float x)
{
    fbits b = { x };
    uint32_t a = b.u & 0x7FFFFFFFu;
    if (a >= 0x43800000u)                       /* |x| >= 256, inf, NaN */
        return a > 0x7F800000u ? x + x : (b.u >> 31) ? 0.0f : INFF;
    return to_float(exp2_core(x));
}

float mga_logf(float x)
{
    return to_float(ln_core(x));
}

float mga_log2f(float x)
{
    return to_float(log2_core(x));
}

/* y's kind for pow's negative bases: 0 not an integer, 1 an odd integer, 2 an even one (|y| >= 2^24 and the
 * infinities count as even, as C99's pow has it) */
static int int_kindf(uint32_t a)
{
    int e = (int)(a >> 23) - 127;
    uint32_t m;
    if (e >= 24)
        return 2;
    if (e < 0)
        return 0;
    m = (a & 0x7FFFFFu) | 0x800000u;
    if (m & ((1u << (23 - e)) - 1u))
        return 0;
    return (m >> (23 - e)) & 1u ? 1 : 2;
}

float mga_powf(float x, float y)
{
    fbits bx = { x }, by = { y };
    uint32_t ax = bx.u & 0x7FFFFFFFu, ay = by.u & 0x7FFFFFFFu;
    int odd = 0;
    long double r;
    if (ay == 0 || bx.u == 0x3F800000u)        /* x^0 and 1^y: 1, NaNs too */
        return 1.0f;
    if (ax > 0x7F800000u || ay > 0x7F800000u)
        return x + y;
    if (bx.u >> 31) {                           /* negative, -0 */
        int k = int_kindf(ay);
        if (ax == 0x3F800000u && ay == 0x7F800000u)
            return 1.0f;                        /* (-1)^+-inf */
        if (k == 0 && ax != 0 && ax != 0x7F800000u)
            return (x - x) / (x - x);           /* a finite negative to a power not an integer: NaN */
        odd = k == 1;
    }
    r = exp2_any(ylog2x(y, ax == bx.u ? (long double)x : -(long double)x));
    return to_float(odd ? -r : r);
}

float mga_sinf(float x)
{
    fbits b = { x };
    long double v = x;
    uint32_t a = b.u & 0x7FFFFFFFu;
    if (a >= 0x5F000000u) {                     /* |x| >= 2^63, inf, NaN */
        if (a >= 0x7F800000u)
            return x - x;
        v = reduce_2pi(v);
    }
    __asm__("fsin" : "=t"(v) : "0"(v));
    return to_float(v);
}

float mga_cosf(float x)
{
    fbits b = { x };
    long double v = x;
    uint32_t a = b.u & 0x7FFFFFFFu;
    if (a >= 0x5F000000u) {
        if (a >= 0x7F800000u)
            return x - x;
        v = reduce_2pi(v);
    }
    __asm__("fcos" : "=t"(v) : "0"(v));
    return to_float(v);
}

/* ---- Double --------------------------------------------------------------------------------------------------- */

static int is_nan(dbits b)
{
    uint32_t hi = b.w.hi & 0x7FFFFFFFu;
    return hi > 0x7FF00000u || (hi == 0x7FF00000u && b.w.lo);
}

/* e^x = 2^n e^r: n = round(x log2 e), r = x - n ln 2 by Cody and Waite's split (fdlibm's ln2 halves: n ln2_hi is
 * exact for |n| < 2^21 and x - n ln2_hi as the two are close), so that x log2 e's rounding at 53 bits (DOS-GL's
 * precision) costs a double nothing; e^r = 2^(r log2 e) by F2XM1. */
static const double ln2_hi = 6.93147180369123816490e-01, ln2_lo = 1.90821492927058770002e-10;

double mga_exp(double x)
{
    dbits b = { x };
    long double n, v;
    if ((b.w.hi & 0x7FFFFFFFu) >= 0x40900000u)  /* |x| >= 1024, inf, NaN */
        return is_nan(b) ? x + x : (b.w.hi >> 31) ? 0.0 : INF;
    n = x * 1.442695040888963407359924681001892137L;
    __asm__("frndint" : "=t"(n) : "0"(n));
    v = ((long double)x - n * ln2_hi) - n * ln2_lo;
    v *= 1.442695040888963407359924681001892137L;
    __asm__("f2xm1" : "=t"(v) : "0"(v));
    v += 1.0L;
    __asm__("fscale" : "=t"(v) : "0"(v), "u"(n));
    return to_double(v);
}

double mga_log(double x)
{
    return to_double(ln_core(x));
}

double mga_log2(double x)
{
    return to_double(log2_core(x));
}

static int int_kind(dbits b)                    /* as int_kindf: |y| >= 2^53 and the infinities even */
{
    uint32_t hi = b.w.hi & 0x7FFFFFFFu;
    int e = (int)(hi >> 20) - 1023, sh;
    uint32_t bit;
    if (e >= 53)
        return 2;
    if (e < 0)
        return 0;
    sh = 52 - e;                                /* fraction bits below the units */
    if (sh >= 32) {                             /* the units bit in hi */
        uint32_t mh = (hi & 0xFFFFFu) | 0x100000u;
        if (b.w.lo || (mh & ((1u << (sh - 32)) - 1u)))
            return 0;
        bit = (mh >> (sh - 32)) & 1u;
    } else {
        if (sh && (b.w.lo & ((1u << sh) - 1u)))
            return 0;
        bit = sh ? (b.w.lo >> sh) & 1u : b.w.lo & 1u;
    }
    return bit ? 1 : 2;
}

double mga_pow(double x, double y)
{
    dbits bx = { x }, by = { y };
    uint32_t hx = bx.w.hi & 0x7FFFFFFFu, hy = by.w.hi & 0x7FFFFFFFu;
    int odd = 0;
    long double r;
    if ((hy | by.w.lo) == 0 || (bx.w.hi == 0x3FF00000u && bx.w.lo == 0))
        return 1.0;
    if (is_nan(bx) || is_nan(by))
        return x + y;
    if (bx.w.hi >> 31) {
        int k = int_kind(by);
        int xzero = (hx | bx.w.lo) == 0, xinf = hx == 0x7FF00000u && !bx.w.lo;
        if (hx == 0x3FF00000u && !bx.w.lo && hy == 0x7FF00000u && !by.w.lo)
            return 1.0;
        if (k == 0 && !xzero && !xinf)
            return (x - x) / (x - x);
        odd = k == 1;
    }
    r = exp2_any(ylog2x(y, (bx.w.hi >> 31) ? -(long double)x : (long double)x));
    return to_double(odd ? -r : r);
}

void mga_sincos(double x, double *s, double *c)
{
    dbits b = { x };
    long double v = x, sv, cv;
    uint32_t hi = b.w.hi & 0x7FFFFFFFu;
    if (hi >= 0x43E00000u) {                    /* |x| >= 2^63, inf, NaN */
        if (hi >= 0x7FF00000u) {
            *s = *c = x - x;
            return;
        }
        v = reduce_2pi(v);
    }
    __asm__("fsincos" : "=t"(cv), "=u"(sv) : "0"(v));
    *s = (double)sv;
    *c = (double)cv;
}

#endif
