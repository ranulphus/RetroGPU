/* x87math.h - the maths functions DOS-GL and the HAL's renderers call, done with the x87's own instructions under
 * DJGPP and never taken from DJGPP's libm (2026-12-11).
 *
 * DJGPP's libm.a is fdlibm, all software: sinf, cosf, expf, logf and powf are dozens to hundreds of instructions
 * where the x87 has one instruction or a short run of them. libc.a has x87 versions of the double functions (sqrt,
 * sin, cos, exp, log, pow, ldexp), but a program linked "... -lGL -lm" takes every maths function libm has from
 * libm, libGL.a's own calls included, since libc is searched last; the float ones are libm's alone. So libGL.a calls
 * none of them, whatever a program's link order: these are its own, with names of their own (mga_*), so that a
 * program defining sqrtf or expf for itself (Echoes' dosmath.c) never clashes with the library.
 *
 *   inline here     mga_sqrtf, mga_sqrt (FSQRT), mga_lrintf (FISTP), mga_ldexp (FSCALE)
 *   out of line     hal/src/x87math.c: mga_expf, mga_exp2f, mga_logf, mga_log2f, mga_powf, mga_sinf, mga_cosf and
 *                   the doubles mga_exp, mga_log, mga_log2, mga_pow, mga_sincos (in its own sections, after the
 *                   hot code: the call sites keep the size the library calls had)
 *
 * Elsewhere (the host's unit tests, Loop C's rig, the OSMesa references) they are the C library's. The host's
 * 32-bit unit test builds the x87 forms with MGA_X87MATH_HOST (tests/unit/test_x87math.c).
 *
 * What they give:
 * - mga_sqrtf, mga_sqrt: FSQRT, correctly rounded at the FPU's precision. This is what DOS-GL had already: GCC's
 *   sqrtf under -std=gnu99 (excess precision "fast") is FSQRT behind a test for negative input, whose branch
 *   called libm's sqrtf to set errno. That test and its call are gone; the value is the same.
 * - mga_lrintf: FISTP of the float in the current rounding mode, the argument rounded to a float first as a call's
 *   was (the value libm's lrintf and libc's give).
 * - the others: within an ulp of the type at the 53- and 64-bit precisions (inside drawing DOS-GL runs at 53,
 *   DGL_FPU_ENTER; DJGPP starts programs at 64). F2XM1, FYL2X, FSIN, FCOS and FSINCOS ignore the precision
 *   control; the multiply by log2(e) in mga_expf and the adds around F2XM1 don't: at 24-bit precision mga_expf
 *   keeps about 2^-24 |x log2 e| relative, ample for a fog factor but more than an ulp. mga_exp splits x by ln 2
 *   (Cody and Waite) to keep its ulp at 53 bits, in round to nearest (DOS-GL's); the rest take any rounding mode.
 *   FSIN's error is absolute (its pi has 66 bits): near a multiple of pi a double's sine has fewer correct bits
 *   than the type (never a float's, for the angles GL is given).
 * - C99's special values: exp(-inf) and exp of large negatives 0 (fog's far distances), exp(+inf) +inf; log(0)
 *   -inf, log of a negative NaN; pow's zeros, infinities, ones and negative bases; sin and cos of an infinity NaN,
 *   of |x| >= 2^63 (beyond FSIN's range) reduced by FPREM1 first (a value within [-1, 1], not fdlibm's exact
 *   reduction). A NaN in gives a NaN out.
 * - errno is never set (DOS-GL never reads it).
 *
 * Their costs: tests/hal/mathbnch.c (MATHBNCH.EXE) times each against DJGPP's libm, in 86Box or on a bench PC. */
#ifndef MGA_X87MATH_H
#define MGA_X87MATH_H
#include "mga/types.h"

#if defined(__GNUC__) && defined(__i386__) && (defined(__DJGPP__) || defined(MGA_X87MATH_HOST))
#  define MGA_X87MATH 1
#endif

#ifdef MGA_X87MATH

MGA_INLINE float mga_sqrtf(float x)
{
    float r;
    __asm__("fsqrt" : "=t"(r) : "0"(x));
    return r;
}
MGA_INLINE double mga_sqrt(double x)
{
    double r;
    __asm__("fsqrt" : "=t"(r) : "0"(x));
    return r;
}
MGA_INLINE long mga_lrintf(float x)
{
    long r;
    __asm__("" : "+m"(x));              /* (x through memory: rounded to a float, as the call's argument was) */
    __asm__("fistpl %0" : "=m"(r) : "t"(x) : "st");
    return r;
}
MGA_INLINE double mga_ldexp(double x, int n)
{
    double r;
    __asm__("fscale" : "=t"(r) : "0"(x), "u"((double)n));
    return r;
}

float mga_expf(float x);
float mga_exp2f(float x);
float mga_logf(float x);
float mga_log2f(float x);
float mga_powf(float x, float y);
float mga_sinf(float x);
float mga_cosf(float x);
double mga_exp(double x);
double mga_log(double x);
double mga_log2(double x);
double mga_pow(double x, double y);
void mga_sincos(double x, double *s, double *c);

#else
#include <math.h>
MGA_INLINE float mga_sqrtf(float x) { return sqrtf(x); }
MGA_INLINE double mga_sqrt(double x) { return sqrt(x); }
MGA_INLINE long mga_lrintf(float x) { return lrintf(x); }
MGA_INLINE double mga_ldexp(double x, int n) { return ldexp(x, n); }
MGA_INLINE float mga_expf(float x) { return expf(x); }
MGA_INLINE float mga_exp2f(float x) { return exp2f(x); }
MGA_INLINE float mga_logf(float x) { return logf(x); }
MGA_INLINE float mga_log2f(float x) { return log2f(x); }
MGA_INLINE float mga_powf(float x, float y) { return powf(x, y); }
MGA_INLINE float mga_sinf(float x) { return sinf(x); }
MGA_INLINE float mga_cosf(float x) { return cosf(x); }
MGA_INLINE double mga_exp(double x) { return exp(x); }
MGA_INLINE double mga_log(double x) { return log(x); }
MGA_INLINE double mga_log2(double x) { return log2(x); }
MGA_INLINE double mga_pow(double x, double y) { return pow(x, y); }
MGA_INLINE void mga_sincos(double x, double *s, double *c) { *s = sin(x); *c = cos(x); }
#endif

#endif
