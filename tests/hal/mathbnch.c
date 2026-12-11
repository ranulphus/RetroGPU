/* mathbnch.c - MATHBNCH: DOS-GL's maths (mga/x87math.h: the x87's instructions) against DJGPP's libm (fdlibm, all
 * software), which DOS-GL took them from before 2026-12-11 when a program linked "-lGL -lm". In 86Box (the
 * machinery, and relative costs from its timing tables) or on a bench PC (real ones):
 *
 *   MATHBNCH [passes=N]
 *
 * For each function, the cycles a call by the time-stamp counter (the least of N passes, default 7, over 256
 * arguments of the kind DOS-GL gives it, the loop's own cost taken out), libm's then the x87's, and the largest
 * difference between the two over 4096 arguments, in ulps of the type (sin and cos of doubles: in 2^-53, FSIN's
 * error being absolute). Built with libm before libc (the Makefile's own rule), so that the doubles are fdlibm's
 * too, as they were. sqrtf and sqrt have a third column, GCC's own: FSQRT behind a test for errno, what DOS-GL had
 * (-std=gnu99), where libm's function is what a program built with -fexcess-precision=standard calls (Echoes).
 * The test passes with the floats within an ulp (results beneath the least normal float not counted: fdlibm's powf
 * gives 0 for some of them), the doubles within 4 (86Box's x87 works in doubles: its FYL2X is log(x) / log(2.0)
 * times the constant) and the doubles' sine and cosine within 2^-52.
 *
 * HX-STAT math lines: name libm=cycles x87=cycles [gcc=cycles] worst=ulps. A worst case also gets a line with its
 * arguments and both results. */
#include "hx.h"
#include "mga/x87math.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int have_tsc;
static uint64_t tsc(void)
{
    uint32_t lo, hi;
    if (!have_tsc)
        return 0;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

/* CPUID (EFLAGS.ID toggles) and its TSC bit: a 486 has neither, and then only the differences are measured */
static int cpu_has_tsc(void)
{
    uint32_t a, b, c, d, f0, f1;
    __asm__ __volatile__("pushfl\n\tpopl %0\n\tmovl %0, %1\n\txorl $0x200000, %0\n\tpushl %0\n\tpopfl\n\t"
                         "pushfl\n\tpopl %0\n\tpushl %1\n\tpopfl"
                         : "=&r"(f1), "=&r"(f0));
    if (!((f0 ^ f1) & 0x200000u))
        return 0;
    __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0));
    if (a < 1)
        return 0;
    __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
    return (d >> 4) & 1;
}

static uint32_t seed = 0x2545F491u;
static uint32_t rnd(void)
{
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed;
}
static float frand(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() >> 8) * (1.0f / 16777216.0f); }

static int64_t ford(float f)
{
    union { float f; int32_t i; } u = { f };
    return u.i < 0 ? (int64_t)(int32_t)0x80000000 - u.i : u.i;
}
static int64_t ulpf(float a, float b)
{
    int64_t d;
    if (a != a || b != b)
        return (a != a) == (b != b) ? 0 : 999999999;
    if (fabsf(a) < 1.17549435e-38f && fabsf(b) < 1.17549435e-38f)
        return 0;                               /* (beneath the least normal float: fdlibm's powf gives 0 for some) */
    d = ford(a) - ford(b);
    return d < 0 ? -d : d;
}
static int64_t dord(double f)
{
    union { double f; int64_t i; } u = { f };
    return u.i < 0 ? INT64_MIN - u.i : u.i;
}
static int64_t ulpd(double a, double b)
{
    int64_t d;
    if (a != a || b != b)
        return (a != a) == (b != b) ? 0 : 999999999;
    if (a == b)
        return 0;
    d = dord(a) - dord(b);
    return d < 0 ? -d : d;
}

/* Through pointers that the compiler can't see through: libm's functions as calls (no builtin), both sides alike. */
typedef float (*ff)(float);
typedef float (*fff)(float, float);
typedef double (*dd)(double);
typedef double (*ddd)(double, double);
static volatile ff p_sqrtf = sqrtf, p_expf = expf, p_logf = logf, p_sinf = sinf, p_cosf = cosf;
static volatile fff p_powf = powf;
static volatile dd p_sqrt = sqrt, p_exp = exp, p_log = log, p_sin = sin, p_cos = cos;
static volatile ddd p_pow = pow;
static volatile ff q_expf = mga_expf, q_logf = mga_logf, q_sinf = mga_sinf, q_cosf = mga_cosf;
static volatile fff q_powf = mga_powf;
static volatile dd q_exp = mga_exp, q_log = mga_log;
static volatile ddd q_pow = mga_pow;
static double q_sin(double x) { double s, c; mga_sincos(x, &s, &c); return s; }
static double q_cos(double x) { double s, c; mga_sincos(x, &s, &c); return c; }
static volatile dd q_sinp = q_sin, q_cosp = q_cos;
static __attribute__((noinline)) float id_f(float x) { return x; }
static __attribute__((noinline)) float id_ff(float x, float y) { return x + y; }
static __attribute__((noinline)) double id_d(double x) { return x; }
static __attribute__((noinline)) double id_dd(double x, double y) { return x + y; }
static volatile ff p_idf = id_f;
static volatile fff p_idff = id_ff;
static volatile dd p_idd = id_d;
static volatile ddd p_iddd = id_dd;
static float gcc_sqrtf(float x) { return sqrtf(x); }     /* (GCC's builtin: FSQRT, its errno test and call) */
static float x87_sqrtf(float x) { return mga_sqrtf(x); }
static volatile ff p_gsqrtf = gcc_sqrtf, q_sqrtf = x87_sqrtf;
static double gcc_sqrt(double x) { return sqrt(x); }
static double x87_sqrt(double x) { return mga_sqrt(x); }
static volatile dd p_gsqrt = gcc_sqrt, q_sqrt = x87_sqrt;

#define NB 256
#define NA 4096
static float fa[NA], fb[NA];
static double da[NA], db[NA];
static volatile float sinkf;
static volatile double sinkd;
static int passes = 7;

/* cycles a call: the least of the passes over the first NB arguments */
static double time_f(ff f)
{
    uint64_t best = ~0ull, t;
    int p, i;
    for (p = 0; p < passes; p++) {
        float s = 0;
        t = tsc();
        for (i = 0; i < NB; i++)
            s += f(fa[i]);
        t = tsc() - t;
        sinkf = s;
        if (t < best)
            best = t;
    }
    return (double)best / NB;
}
static double time_ff(fff f)
{
    uint64_t best = ~0ull, t;
    int p, i;
    for (p = 0; p < passes; p++) {
        float s = 0;
        t = tsc();
        for (i = 0; i < NB; i++)
            s += f(fa[i], fb[i]);
        t = tsc() - t;
        sinkf = s;
        if (t < best)
            best = t;
    }
    return (double)best / NB;
}
static double time_d(dd f)
{
    uint64_t best = ~0ull, t;
    int p, i;
    for (p = 0; p < passes; p++) {
        double s = 0;
        t = tsc();
        for (i = 0; i < NB; i++)
            s += f(da[i]);
        t = tsc() - t;
        sinkd = s;
        if (t < best)
            best = t;
    }
    return (double)best / NB;
}
static double time_dd(ddd f)
{
    uint64_t best = ~0ull, t;
    int p, i;
    for (p = 0; p < passes; p++) {
        double s = 0;
        t = tsc();
        for (i = 0; i < NB; i++)
            s += f(da[i], db[i]);
        t = tsc() - t;
        sinkd = s;
        if (t < best)
            best = t;
    }
    return (double)best / NB;
}

/* The worst case of the last comparison: its arguments and the two results */
static struct { int64_t d; double a0, a1, libm, x87; } w;
static void rec(int64_t d, double a0, double a1, double libm, double x87)
{
    if (d > w.d)
        w.d = d, w.a0 = a0, w.a1 = a1, w.libm = libm, w.x87 = x87;
}
static int64_t worst_f(ff a, ff b)
{
    int i;
    memset(&w, 0, sizeof w);
    for (i = 0; i < NA; i++) {
        volatile float x = a(fa[i]), y = b(fa[i]);
        rec(ulpf(x, y), fa[i], 0, x, y);
    }
    return w.d;
}
static int64_t worst_ff(fff a, fff b)
{
    int i;
    memset(&w, 0, sizeof w);
    for (i = 0; i < NA; i++) {
        volatile float x = a(fa[i], fb[i]), y = b(fa[i], fb[i]);
        rec(ulpf(x, y), fa[i], fb[i], x, y);
    }
    return w.d;
}
static int64_t worst_d(dd a, dd b)
{
    int i;
    memset(&w, 0, sizeof w);
    for (i = 0; i < NA; i++) {
        volatile double x = a(da[i]), y = b(da[i]);
        rec(ulpd(x, y), da[i], 0, x, y);
    }
    return w.d;
}
/* sin and cos: FSIN's error is absolute (its pi has 66 bits), so these count 2^-53 (an ulp of 0.5 to 1) */
static int64_t worst_abs_d(dd a, dd b)
{
    int i;
    memset(&w, 0, sizeof w);
    for (i = 0; i < NA; i++) {
        volatile double x = a(da[i]), y = b(da[i]);
        rec((int64_t)(fabs(x - y) * 9007199254740992.0 + 0.5), da[i], 0, x, y);
    }
    return w.d;
}
static int64_t worst_dd(ddd a, ddd b)
{
    int i;
    memset(&w, 0, sizeof w);
    for (i = 0; i < NA; i++) {
        volatile double x = a(da[i], db[i]), y = b(da[i], db[i]);
        rec(ulpd(x, y), da[i], db[i], x, y);
    }
    return w.d;
}

static double base_f, base_ff, base_d, base_dd;
/* the doubles' allowance: an ulp each side on a real x87; 86Box's works in doubles (FYL2X is log(x) / log(2.0) times
 * the constant: three roundings), so a few */
#define D_ULPS 4
static int bad;

/* allowed: the largest difference allowed (an ulp of the type; for the doubles' sin and cos 2^-53) */
static void line(const char *name, double libm, double x87, double gcc, int64_t worst, int64_t allowed)
{
    char g[24] = "";
    if (gcc >= 0)
        sprintf(g, " gcc=%.0f", gcc);
    hx_stat("math %s libm=%.0f x87=%.0f%s worst=%lld", name, libm, x87, g, (long long)worst);
    hx_log("%-7s libm %5.0f  x87 %5.0f cycles a call%s  (%.1fx)  worst %lld ulp%s", name, libm, x87, g,
           x87 > 0 ? libm / x87 : 0.0, (long long)worst, worst == 1 ? "" : "s");
    if (worst) {
        char a[64];
        sprintf(a, w.a1 != 0 ? "%.9g, %.9g" : "%.17g", w.a0, w.a1);
        hx_log("        worst at %s: libm %.17g, x87 %.17g", a, w.libm, w.x87);
    }
    if (worst > allowed)
        bad++;
}

int main(int argc, char **argv)
{
    int i;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "passes=", 7))
            passes = atoi(argv[i] + 7) > 0 ? atoi(argv[i] + 7) : passes;
    hx_init(1, argv, "MATHBNCH");               /* (its own arguments only: the shim's would be refused) */
    hx_log("MATHBNCH: cycles a call (rdtsc, least of %d passes over %d arguments, the loop taken out); worst: "
           "the largest difference over %d arguments, ulps", passes, NB, NA);
    have_tsc = cpu_has_tsc();
    if (!have_tsc)
        hx_log("no time-stamp counter (a 486?): the differences only, every cost 0");
    for (i = 0; i < NA; i++)
        fa[i] = frand(0, 1), fb[i] = frand(0, 1);
    base_f = time_f(p_idf), base_ff = time_ff(p_idff);
    for (i = 0; i < NA; i++)
        da[i] = frand(0, 1), db[i] = frand(0, 1);
    base_d = time_d(p_idd), base_dd = time_dd(p_iddd);
    hx_log("loop and call alone: %.0f (float) %.0f (two floats) %.0f (double) %.0f (two doubles) cycles", base_f,
           base_ff, base_d, base_dd);

    /* lighting's normals and half-angles: sums of squares */
    for (i = 0; i < NA; i++)
        fa[i] = frand(0.01f, 3.0f);
    line("sqrtf", time_f(p_sqrtf) - base_f, time_f(q_sqrtf) - base_f, time_f(p_gsqrtf) - base_f,
         worst_f(p_sqrtf, q_sqrtf), 0);
    /* fog: exp(-density d) and exp(-(density d)^2), near to far */
    for (i = 0; i < NA; i++)
        fa[i] = frand(-20.0f, 0.0f);
    line("expf", time_f(p_expf) - base_f, time_f(q_expf) - base_f, -1, worst_f(p_expf, q_expf), 1);
    /* fog's slices (the factor's distance, -log f) */
    for (i = 0; i < NA; i++)
        fa[i] = frand(0.001f, 1.0f);
    line("logf", time_f(p_logf) - base_f, time_f(q_logf) - base_f, -1, worst_f(p_logf, q_logf), 1);
    /* specular: (n.h)^shininess */
    for (i = 0; i < NA; i++)
        fa[i] = frand(0.0f, 1.0f), fb[i] = frand(1.0f, 128.0f);
    line("powf", time_ff(p_powf) - base_ff, time_ff(q_powf) - base_ff, -1, worst_ff(p_powf, q_powf), 1);
    /* spot cut-offs, programs' SIN and COS */
    for (i = 0; i < NA; i++)
        fa[i] = frand(-3.1415927f, 3.1415927f);
    line("sinf", time_f(p_sinf) - base_f, time_f(q_sinf) - base_f, -1, worst_f(p_sinf, q_sinf), 1);
    line("cosf", time_f(p_cosf) - base_f, time_f(q_cosf) - base_f, -1, worst_f(p_cosf, q_cosf), 1);

    /* glRotatef's axis length and angle (degrees as radians); one FSINCOS gives both, so each column is half */
    for (i = 0; i < NA; i++)
        da[i] = (double)frand(0.1f, 3.0f);
    line("sqrt", time_d(p_sqrt) - base_d, time_d(q_sqrt) - base_d, time_d(p_gsqrt) - base_d, worst_d(p_sqrt, q_sqrt), D_ULPS);
    for (i = 0; i < NA; i++)
        da[i] = (double)frand(-360.0f, 360.0f) * 3.14159265358979323846 / 180.0;
    line("sin", time_d(p_sin) - base_d, time_d(q_sinp) - base_d, -1, worst_abs_d(p_sin, q_sinp), 2);
    line("cos", time_d(p_cos) - base_d, time_d(q_cosp) - base_d, -1, worst_abs_d(p_cos, q_cosp), 2);
    /* the soft renderer's fog and level of detail, the CPU rating's cube root */
    for (i = 0; i < NA; i++)
        da[i] = (double)frand(-20.0f, 0.0f);
    line("exp", time_d(p_exp) - base_d, time_d(q_exp) - base_d, -1, worst_d(p_exp, q_exp), D_ULPS);
    for (i = 0; i < NA; i++)
        da[i] = (double)frand(0.001f, 64.0f);
    line("log", time_d(p_log) - base_d, time_d(q_log) - base_d, -1, worst_d(p_log, q_log), D_ULPS);
    for (i = 0; i < NA; i++)
        da[i] = (double)frand(0.1f, 8.0f), db[i] = 1.0 / 3.0;
    line("pow", time_dd(p_pow) - base_dd, time_dd(q_pow) - base_dd, -1, worst_dd(p_pow, q_pow), D_ULPS);

    hx_test("mathbnch", bad == 0, "the x87's maths within an ulp of libm's (floats; the doubles 4, their sin and cos 2^-52)");
    hx_done(bad ? HX_FAIL : HX_PASS);
    return 0;
}
