/* The x87's maths for DOS-GL (mga/x87math.h, hal/src/x87math.c) on the host. Built 32-bit with x87 maths
 * (tests-host's host32 set, MGA_X87MATH_HOST): each function against the C library's long double one, over sweeps
 * of the arguments DOS-GL gives it (fog's exp to the far distances, lighting's pow with cosines to shininesses up to
 * 128, spot cut-offs' and rotations' cosines, levels of detail's log2) and random bits besides, at 53-bit precision
 * (DOS-GL's inside drawing) and 64 (DJGPP's default): within an ulp of the type, and C99's special values exactly.
 * Afterwards the FPU stack must be empty. The 64-bit build has the C library's forms and runs the same checks.
 * tests/hal/mathbnch.c compares them with DJGPP's libm in 86Box, with each one's cost. */
#define MGA_X87MATH_HOST 1
#include "unit.h"
#include "../../hal/src/x87math.c"
#include <math.h>
#include <stdint.h>

static void set_cw(unsigned short cw) { __asm__ __volatile__("fldcw %0" : : "m"(cw) : "memory"); }
static unsigned tags(void)                      /* the x87 tag word: 0xFFFF, every register empty */
{
    uint16_t env[14];
    __asm__ __volatile__("fnstenv %0\n\tfldenv %0" : "=m"(env) : : "memory");
    return env[4];
}

static uint32_t seed = 0x9E3779B9u;
static uint32_t rnd(void)
{
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed;
}
static float frand(float lo, float hi) { return lo + (hi - lo) * (float)(rnd() >> 8) * (1.0f / 16777216.0f); }

/* distance in ulps, with -0 = +0; NaN against NaN 0, NaN against a number huge */
static int64_t ford(float f)
{
    union { float f; int32_t i; } u = { f };
    return u.i < 0 ? (int64_t)(int32_t)0x80000000 - u.i : u.i;
}
static int64_t ulpf(float a, float b)
{
    int64_t d;
    if (a != a || b != b)
        return (a != a) == (b != b) ? 0 : INT64_MAX;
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
        return (a != a) == (b != b) ? 0 : INT64_MAX;
    if (a == b)
        return 0;
    d = dord(a) - dord(b);
    return d < 0 ? -d : d;
}

/* One function's sweep at one precision: the worst distance, and a failure for each case beyond the limit. */
typedef struct {
    const char *name;
    int64_t worst, limit;
    double worst_at, worst_at2;
    long n;
    int shown;
} tally;

static void note(tally *t, int64_t d, double x, double y, double got, double want)
{
    t->n++;
    if (d > t->worst)
        t->worst = d, t->worst_at = x, t->worst_at2 = y;
    unit_checks++;
    if (d > t->limit) {
        unit_failures++;
        if (t->shown++ < 4)
            fprintf(stderr, "x87math: %s(%.9g, %.9g) = %.17g, want %.17g (%lld ulps)\n", t->name, x, y, got, want,
                    (long long)d);
    }
}

static volatile float vf;                       /* (results through memory: rounded to their type) */
static volatile double vd;

#define CW53 0x027F
#define CW64 0x037F

/* f(x) at precision cw against ref(x) at 64 */
static void sweep_f(tally *t, float (*f)(float), long double (*ref)(long double), const float *xs, int n, int cw)
{
    int i;
    for (i = 0; i < n; i++) {
        float want = (float)ref(xs[i]), got;
        set_cw((unsigned short)cw);
        vf = f(xs[i]);
        set_cw(CW64);
        got = vf;
        note(t, ulpf(got, want), xs[i], 0, got, want);
    }
}
static void sweep_d(tally *t, double (*f)(double), long double (*ref)(long double), const double *xs, int n, int cw)
{
    int i;
    for (i = 0; i < n; i++) {
        double want = (double)ref(xs[i]), got;
        set_cw((unsigned short)cw);
        vd = f(xs[i]);
        set_cw(CW64);
        got = vd;
        note(t, ulpd(got, want), xs[i], 0, got, want);
    }
}

static float w_sqrtf(float x) { return mga_sqrtf(x); }
static double w_sqrt(double x) { return mga_sqrt(x); }
static float w_expf(float x) { return mga_expf(x); }
static float w_exp2f(float x) { return mga_exp2f(x); }
static float w_logf(float x) { return mga_logf(x); }
static float w_log2f(float x) { return mga_log2f(x); }
static float w_sinf(float x) { return mga_sinf(x); }
static float w_cosf(float x) { return mga_cosf(x); }
static double w_exp(double x) { return mga_exp(x); }
static double w_log(double x) { return mga_log(x); }
static double w_log2(double x) { return mga_log2(x); }
static long double r_sqrt(long double x) { return sqrtl(x); }
static long double r_exp(long double x) { return expl(x); }
static long double r_exp2(long double x) { return exp2l(x); }
static long double r_log(long double x) { return logl(x); }
static long double r_log2(long double x) { return log2l(x); }
static long double r_sin(long double x) { return sinl(x); }
static long double r_cos(long double x) { return cosl(x); }

#define N 40000
static float fx[N], fy[N];
static double dx[N], dy[N];

static float rbits_pos(void)                    /* any positive float, denormals and all */
{
    union { uint32_t u; float f; } c;
    do
        c.u = rnd() & 0x7FFFFFFFu;
    while (c.u >= 0x7F800000u || c.u == 0);
    return c.f;
}

static void report(tally *t)
{
    printf("x87math: %-8s %6ld cases, worst %lld ulp%s (at %.9g%s)\n", t->name, t->n, (long long)t->worst,
           t->worst == 1 ? "" : "s", t->worst_at, t->worst_at2 != 0 ? ", with a second argument" : "");
}

static void sweeps(int cw)
{
    int i;
    const char *p = cw == CW53 ? "53" : "64";
    tally t;
#define T(nm, lim) (memset(&t, 0, sizeof t), t.name = nm, t.limit = lim, &t)
    printf("x87math: at %s-bit precision\n", p);

    for (i = 0; i < N; i++)
        fx[i] = i < N / 2 ? frand(0, 4) : rbits_pos();
    sweep_f(T("sqrtf", 0), w_sqrtf, r_sqrt, fx, N, cw), report(&t);
    for (i = 0; i < N; i++)
        dx[i] = (double)rbits_pos() * (1.0 + (double)(rnd() & 0xFFFFF) / 1048576.0);
    sweep_d(T("sqrt", 1), w_sqrt, r_sqrt, dx, N, cw), report(&t);     /* (the reference is rounded twice) */

    /* fog: -density d, and its square, from near to beyond a float's range (-103.97: the last denormal) */
    for (i = 0; i < N; i++)
        fx[i] = i < N / 2 ? frand(-110.0f, 95.0f) : frand(-8.0f, 1.0f);
    sweep_f(T("expf", 1), w_expf, r_exp, fx, N, cw), report(&t);
    for (i = 0; i < N; i++)
        fx[i] = frand(-155.0f, 130.0f);
    sweep_f(T("exp2f", 1), w_exp2f, r_exp2, fx, N, cw), report(&t);
    for (i = 0; i < N; i++)
        fx[i] = i < N / 2 ? frand(0, 2) : rbits_pos();
    sweep_f(T("logf", 1), w_logf, r_log, fx, N, cw), report(&t);
    sweep_f(T("log2f", 1), w_log2f, r_log2, fx, N, cw), report(&t);

    /* spot cut-offs, rotations in degrees as radians, programs' SIN and COS */
    for (i = 0; i < N; i++)
        fx[i] = i < N / 4 ? frand(0, 3.1415927f) : i < N / 2 ? frand(-1000, 1000) : frand(-7, 7);
    sweep_f(T("sinf", 1), w_sinf, r_sin, fx, N, cw), report(&t);
    sweep_f(T("cosf", 1), w_cosf, r_cos, fx, N, cw), report(&t);
    for (i = 0; i < N; i++)
        dx[i] = (double)frand(-3600, 3600) * 3.14159265358979323846 / 180.0;
    {   /* (FSINCOS's error is absolute, its pi having 66 bits: near a multiple of pi a double sine has fewer correct
         * bits than the type, so these count 2^-53, an ulp of 0.5 to 1) */
        tally *ts = T("sincos.s", 1), tc;
        memset(&tc, 0, sizeof tc), tc.name = "sincos.c", tc.limit = 1;
        for (i = 0; i < N; i++) {
            double s, c, ws = (double)sinl(dx[i]), wc = (double)cosl(dx[i]);
            set_cw((unsigned short)cw);
            mga_sincos(dx[i], &s, &c);
            set_cw(CW64);
            note(ts, (int64_t)(fabs(s - ws) * 9007199254740992.0 + 0.5), dx[i], 0, s, ws);
            note(&tc, (int64_t)(fabs(c - wc) * 9007199254740992.0 + 0.5), dx[i], 0, c, wc);
        }
        report(ts), report(&tc);
    }

    /* the soft renderer's fog (double) and level of detail */
    for (i = 0; i < N; i++)
        dx[i] = i < N / 2 ? (double)frand(-40, 1) + (double)(rnd() & 0xFFFF) / 1e10 : (double)frand(-745, 709);
    sweep_d(T("exp", 1), w_exp, r_exp, dx, N, cw), report(&t);
    for (i = 0; i < N; i++)
        dx[i] = (double)rbits_pos() * (1.0 + (double)(rnd() & 0xFFFFF) / 1048576.0);
    sweep_d(T("log", 1), w_log, r_log, dx, N, cw), report(&t);
    sweep_d(T("log2", 1), w_log2, r_log2, dx, N, cw), report(&t);

    /* pow: lighting's (n.h)^shininess and spot^exponent, programs' POW and LIT, the CPU rating's cube root */
    {
        tally *tp = T("powf", 1);
        for (i = 0; i < N; i++) {
            fx[i] = i < N / 2 ? frand(0, 1) : frand(0, 8);
            fy[i] = i < N / 2 ? frand(0, 128) : frand(-30, 30);
        }
        for (i = 0; i < N; i++) {
            float want = (float)powl(fx[i], fy[i]), got;
            set_cw((unsigned short)cw);
            vf = mga_powf(fx[i], fy[i]);
            set_cw(CW64);
            got = vf;
            note(tp, ulpf(got, want), fx[i], fy[i], got, want);
        }
        report(tp);
        tp = T("pow", 2);
        for (i = 0; i < N; i++) {
            dx[i] = i < N / 2 ? (double)frand(0, 100) : (double)frand(0, 4);
            dy[i] = i < N / 2 ? 1.0 / 3.0 : (double)frand(-60, 60);
        }
        for (i = 0; i < N; i++) {
            double want = (double)powl(dx[i], dy[i]), got;
            set_cw((unsigned short)cw);
            vd = mga_pow(dx[i], dy[i]);
            set_cw(CW64);
            got = vd;
            note(tp, ulpd(got, want), dx[i], dy[i], got, want);
        }
        report(tp);
    }
#undef T
}

/* ---- C99's special values -------------------------------------------------------------------------------------- */
#define SAME_F(got, want) do { float g_ = (got), w_ = (want); unit_checks++; \
    if (ulpf(g_, w_) != 0 || (g_ == 0 && w_ == 0 && !signbit(g_) != !signbit(w_))) { unit_failures++; \
    fprintf(stderr, "%s:%d: %s = %.9g, want %.9g\n", __FILE__, __LINE__, #got, g_, w_); } } while (0)
#define SAME_D(got, want) do { double g_ = (got), w_ = (want); unit_checks++; \
    if (ulpd(g_, w_) != 0 || (g_ == 0 && w_ == 0 && !signbit(g_) != !signbit(w_))) { unit_failures++; \
    fprintf(stderr, "%s:%d: %s = %.17g, want %.17g\n", __FILE__, __LINE__, #got, g_, w_); } } while (0)

static void specials(void)
{
    const float inf = __builtin_huge_valf(), nan = __builtin_nanf("");
    const double dinf = __builtin_huge_val(), dnan = __builtin_nan("");
    double s, c;
    float ys[] = { 0.0f, -0.0f, 0.5f, -0.5f, 1.0f, -1.0f, 2.0f, -2.0f, 3.0f, -3.0f, 1e30f, -1e30f, 16777217.0f, inf, -inf,
                   nan };
    float xs[] = { 0.0f, -0.0f, 0.25f, -0.25f, 1.0f, -1.0f, 2.0f, -2.0f, 1e-40f, 1e30f, -1e30f, inf, -inf, nan };
    unsigned i, j;

    SAME_F(mga_sqrtf(0.0f), 0.0f);
    SAME_F(mga_sqrtf(-0.0f), -0.0f);
    SAME_F(mga_sqrtf(inf), inf);
    CHECK(mga_sqrtf(-1.0f) != mga_sqrtf(-1.0f));
    SAME_F(mga_expf(0.0f), 1.0f);
    SAME_F(mga_expf(-0.0f), 1.0f);
    SAME_F(mga_expf(-inf), 0.0f);
    SAME_F(mga_expf(-1e30f), 0.0f);
    SAME_F(mga_expf(-104.0f), 0.0f);
    SAME_F(mga_expf(-127.99f), 0.0f);
    SAME_F(mga_expf(-128.0f), 0.0f);
    SAME_F(mga_expf(inf), inf);
    SAME_F(mga_expf(89.0f), inf);
    SAME_F(mga_expf(1e30f), inf);
    SAME_F(mga_expf(nan), nan);
    SAME_F(mga_exp2f(10.0f), 1024.0f);
    SAME_F(mga_exp2f(-149.0f), 1e-45f);
    SAME_F(mga_exp2f(-200.0f), 0.0f);
    SAME_F(mga_exp2f(128.0f), inf);
    SAME_F(mga_exp2f(-inf), 0.0f);
    SAME_F(mga_logf(1.0f), 0.0f);
    SAME_F(mga_logf(0.0f), -inf);
    SAME_F(mga_logf(-0.0f), -inf);
    SAME_F(mga_logf(inf), inf);
    SAME_F(mga_logf(-1.0f), nan);
    SAME_F(mga_logf(nan), nan);
    for (i = 0; i < 150; i++)                   /* log2 of a power of two: the exponent, exactly (PIR's LOG) */
        SAME_F(mga_log2f(ldexpf(1.0f, (int)i - 75)), (float)((int)i - 75));
    SAME_F(mga_log2f(1e-45f), -149.0f);
    SAME_F(mga_sinf(0.0f), 0.0f);
    SAME_F(mga_sinf(-0.0f), -0.0f);
    SAME_F(mga_cosf(0.0f), 1.0f);
    SAME_F(mga_sinf(inf), nan);
    SAME_F(mga_cosf(-inf), nan);
    SAME_F(mga_sinf(nan), nan);
    CHECK(fabsf(mga_sinf(1e30f)) <= 1.0f);     /* beyond FSIN's 2^63: FPREM1 first, by 2 pi to 64 bits (a sine) */
    CHECK(fabsf(mga_cosf(-1e30f)) <= 1.0f);
    CHECK(fabsf(mga_sinf(9.3e18f)) <= 1.0f);
    for (i = 0; i < sizeof xs / sizeof xs[0]; i++)
        for (j = 0; j < sizeof ys / sizeof ys[0]; j++) {
            float g = mga_powf(xs[i], ys[j]), w = powf(xs[i], ys[j]);
            unit_checks++;
            if (ulpf(g, w) > 1 || (g == 0 && w == 0 && !signbit(g) != !signbit(w)) || (isinf(w) && g != w)) {
                unit_failures++;
                fprintf(stderr, "x87math: powf(%g, %g) = %.9g, want %.9g\n", xs[i], ys[j], g, w);
            }
        }
    SAME_F(mga_powf(nan, 0.0f), 1.0f);
    SAME_F(mga_powf(1.0f, nan), 1.0f);
    SAME_F(mga_powf(-1.0f, inf), 1.0f);
    SAME_F(mga_powf(-8.0f, 1.0f / 3.0f), nan);
    SAME_F(mga_powf(-2.0f, 3.0f), -8.0f);
    SAME_F(mga_powf(0.0f, 128.0f), 0.0f);
    SAME_F(mga_powf(0.5f, 128.0f), 2.93873588e-39f);

    SAME_D(mga_exp(0.0), 1.0);
    SAME_D(mga_exp(-dinf), 0.0);
    SAME_D(mga_exp(-1e300), 0.0);
    SAME_D(mga_exp(-746.0), 0.0);
    SAME_D(mga_exp(dinf), dinf);
    SAME_D(mga_exp(710.0), dinf);
    SAME_D(mga_exp(dnan), dnan);
    SAME_D(mga_log(1.0), 0.0);
    SAME_D(mga_log(0.0), -dinf);
    SAME_D(mga_log(-1.0), dnan);
    SAME_D(mga_log2(1024.0), 10.0);
    SAME_D(mga_log2(0.0), -dinf);
    SAME_D(mga_pow(0.0, -1.0), dinf);
    SAME_D(mga_pow(-0.0, -1.0), -dinf);
    SAME_D(mga_pow(-0.0, 3.0), -0.0);
    SAME_D(mga_pow(-0.0, 2.0), 0.0);
    SAME_D(mga_pow(-2.0, 0.5), dnan);
    SAME_D(mga_pow(-2.0, 2.0), 4.0);
    SAME_D(mga_pow(-2.0, -3.0), -0.125);
    SAME_D(mga_pow(-2.0, 9007199254740993.0), dinf);
    SAME_D(mga_pow(-0.5, dinf), 0.0);
    SAME_D(mga_pow(-0.5, -dinf), dinf);
    SAME_D(mga_pow(8.0, 1.0 / 3.0), pow(8.0, 1.0 / 3.0));
    SAME_D(mga_pow(dnan, 0.0), 1.0);
    SAME_D(mga_pow(1.0, dnan), 1.0);
    SAME_D(mga_pow(-dinf, 3.0), -dinf);
    SAME_D(mga_pow(-dinf, -3.0), -0.0);
    SAME_D(mga_pow(-dinf, 2.5), dinf);
    mga_sincos(0.0, &s, &c);
    SAME_D(s, 0.0);
    SAME_D(c, 1.0);
    mga_sincos(dinf, &s, &c);
    SAME_D(s, dnan);
    SAME_D(c, dnan);
    mga_sincos(1e300, &s, &c);
    CHECK(fabs(s) <= 1.0 && fabs(c) <= 1.0 && fabs(s * s + c * c - 1.0) < 1e-12);

    SAME_D(mga_ldexp(3.0, 4), 48.0);
    SAME_D(mga_ldexp(1.0, -1074), 4.9406564584124654e-324);
    SAME_D(mga_ldexp(-1.5, -2), -0.375);
    CHECK_EQ(mga_lrintf(2.5f), 2);
    CHECK_EQ(mga_lrintf(3.5f), 4);
    CHECK_EQ(mga_lrintf(-2.5f), -2);
    CHECK_EQ(mga_lrintf(254.49998f), 254);
    CHECK_EQ(mga_lrintf(0.0f), 0);
    for (i = 0; i < 1000; i++) {                /* as lrintf, the argument a float */
        float v = frand(0, 255);
        CHECK_EQ(mga_lrintf(v), lrintf(v));
    }
}

int unit_main(void)
{
    sweeps(CW53);
    sweeps(CW64);
    set_cw(CW64);
    specials();
    unit_checks++;
    if (tags() != 0xFFFFu) {
        unit_failures++;
        fprintf(stderr, "x87math: the FPU stack is not empty afterwards (tags %04x)\n", tags());
    }
#ifdef MGA_X87MATH
    printf("x87math: the x87 forms\n");
#else
    printf("x87math: the C library's forms (the x87 ones: the 32-bit build)\n");
#endif
    return 0;
}
