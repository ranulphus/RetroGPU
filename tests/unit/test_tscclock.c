/* The TSC clock's arithmetic (mga/tscclock.h; the DJGPP port's sys_time_us and sys_time_ns): the scales against
 * exact arithmetic from 4 MHz to 5 GHz and over days of counts, continuous across the 32-bit halves of a count; the
 * measure's verdicts on samples as uclock() and the TSC give them (clean, jittered, a window a tick out, counts not
 * rising, too slow a counter); the BIOS tick over midnight; the watch's drift and the rate measured again. Built
 * 64-bit and 32-bit (the DOS build's arithmetic: 64-bit products in 32-bit registers). */
#include "unit.h"
#include "mga/tscclock.h"

static const uint64_t rates[] = { 4000000u, 33333333u, 60000000u, 75000000u, 233866000u, 400913000u, 1000000000u,
                                  1666000000u, 2400000000u, 3800000000u, 5000000000ull };

/* |got - exact| within the multiplier's rounding (a part in 10^6) and one unit. */
static int near(uint64_t got, long double exact)
{
    long double e = (long double)got - exact;
    if (e < 0)
        e = -e;
    return e <= exact * 1e-6L + 1.0L;
}

static int within_ppm(uint64_t got, uint64_t want, unsigned ppm)
{
    uint64_t d = got > want ? got - want : want - got;
    return d <= want / 1000000u * ppm + 1u;
}

static void test_scales(void)
{
    static const uint64_t counts[] = { 0, 1, 1000, 0xFFFFFFFFull, 0x100000000ull, 0x100000001ull, 123456789012ull,
                                       3600ull * 5000000000ull, 86400ull * 5000000000ull };
    size_t i, j;
    for (i = 0; i < MGA_ARRAY_LEN(rates); i++) {
        uint64_t hz = rates[i];
        uint32_t mu = tsc_mult(hz, 1000000u, TSC_US_SHIFT), mn = tsc_mult(hz, 1000000000u, TSC_NS_SHIFT);
        CHECK(mu > 0);
        CHECK(mn > 0);
        for (j = 0; j < MGA_ARRAY_LEN(counts); j++) {
            uint64_t t = counts[j];
            CHECK(near(tsc_to_us(t, mu), (long double)t * 1e6L / (long double)hz));
            CHECK(near(tsc_to_ns(t, mn), (long double)t * 1e9L / (long double)hz));
        }
    }
    /* (the slowest rate the ns scale takes: its multiplier just under 2^32) */
    CHECK(tsc_mult(TSC_MIN_HZ, 1000000000u, TSC_NS_SHIFT) > 4000000000u);
}

/* Never back across a count's 32-bit halves (the product's two parts meet there) or anywhere near. */
static void test_continuous(void)
{
    size_t i;
    int k;
    for (i = 0; i < MGA_ARRAY_LEN(rates); i++) {
        uint32_t mu = tsc_mult(rates[i], 1000000u, TSC_US_SHIFT), mn = tsc_mult(rates[i], 1000000000u, TSC_NS_SHIFT);
        for (k = 1; k < 64; k += 7) {
            uint64_t t, edge = (uint64_t)k << 32, us0 = 0, ns0 = 0;
            int first = 1, back = 0;
            for (t = edge - 3000u; t < edge + 3000u; t += 7u) {
                uint64_t us = tsc_to_us(t, mu), ns = tsc_to_ns(t, mn);
                if (!first && (us < us0 || ns < ns0))
                    back = 1;
                us0 = us, ns0 = ns, first = 0;
            }
            CHECK(!back);
        }
    }
}

static void test_pit(void)
{
    static const uint64_t counts[] = { 0, 1, 65536, 1193180, 0xFFFFFFFFull, 0x100000000ull, 100000000000ull,
                                       (uint64_t)TSC_DAY_TICKS << 16 };
    size_t j;
    for (j = 0; j < MGA_ARRAY_LEN(counts); j++)
        CHECK(near(tsc_pit_to_ns(counts[j]), (long double)counts[j] * 1e9L / TSC_PIT_HZ));
    CHECK_EQ(tsc_pit_to_ns(1193180), 999999999);     /* (a second, to the nanosecond) */
}

/* Samples as the port takes them: just after the BIOS tick changes, uclock() = tick << 16 | the count since the
 * wrap, the TSC halfway through the reading. */
static void sample(uint64_t hz, uint32_t tick, uint32_t since, double jitter_us, uint64_t *tsc, uint64_t *pit)
{
    *pit = (uint64_t)tick << 16 | since;
    *tsc = (uint64_t)(((long double)*pit / TSC_PIT_HZ + jitter_us * 1e-6L) * (long double)hz);
}

static void test_calibrate(void)
{
    uint64_t tsc[3], pit[3], hz;
    size_t i;
    int k;
    for (i = 0; i < MGA_ARRAY_LEN(rates); i++) {
        for (k = 0; k < 3; k++)
            sample(rates[i], 1000u + (uint32_t)k, 40u + 13u * (uint32_t)k, 0, &tsc[k], &pit[k]);
        hz = tsc_calibrate(tsc, pit);
        CHECK(hz != 0);
        CHECK(within_ppm(hz, rates[i], 10));        /* (the samples' counts whole: 2 in 10^6 at 4 MHz) */
    }
    /* a reading 20 us late in the middle sample (a trap, an interrupt): the windows still agree, the span exact */
    sample(400000000u, 5000u, 30u, 0, &tsc[0], &pit[0]);
    sample(400000000u, 5001u, 25u, 20, &tsc[1], &pit[1]);
    sample(400000000u, 5002u, 50u, 0, &tsc[2], &pit[2]);
    hz = tsc_calibrate(tsc, pit);
    CHECK(hz != 0);
    CHECK(within_ppm(hz, 400000000u, 1));
    /* 100 us late: refused */
    sample(400000000u, 5001u, 25u, 100, &tsc[1], &pit[1]);
    CHECK_EQ(tsc_calibrate(tsc, pit), 0);
    /* uclock() a tick behind in one sample (the PIT wrapped, IRQ 0 not yet counted): refused */
    sample(400000000u, 5001u, 25u, 0, &tsc[1], &pit[1]);
    pit[1] -= 65536u;
    CHECK_EQ(tsc_calibrate(tsc, pit), 0);
    /* counts not rising, the counter's or uclock's */
    sample(400000000u, 5001u, 25u, 0, &tsc[1], &pit[1]);
    tsc[2] = tsc[1];
    CHECK_EQ(tsc_calibrate(tsc, pit), 0);
    sample(400000000u, 5002u, 50u, 0, &tsc[2], &pit[2]);
    pit[2] = pit[1];
    CHECK_EQ(tsc_calibrate(tsc, pit), 0);
    /* a counter too slow for the scales */
    for (k = 0; k < 3; k++)
        sample(3000000u, 7000u + (uint32_t)k, 20u, 0, &tsc[k], &pit[k]);
    CHECK_EQ(tsc_calibrate(tsc, pit), 0);
}

static void test_ticks(void)
{
    CHECK_EQ(tsc_ticks_between(100, 100), 0);
    CHECK_EQ(tsc_ticks_between(100, 250), 150);
    CHECK_EQ(tsc_ticks_between(TSC_DAY_TICKS - 10u, 5), 15);       /* (over midnight: 0x46C back to 0) */
}

static void test_watch(void)
{
    const uint64_t tick_us = TSC_TICK_NS / 1000u;
    /* under 8 s: never judged, however far out */
    CHECK_EQ(tsc_drifted(0, TSC_WATCH_TICKS - 1u), 0);
    /* 60 s (1092 ticks): agreeing, 2% either way, 5% slow, 5% fast */
    CHECK_EQ(tsc_drifted(1092u * tick_us, 1092u), 0);
    CHECK_EQ(tsc_drifted(1092u * tick_us * 98u / 100u, 1092u), 0);
    CHECK_EQ(tsc_drifted(1092u * tick_us * 102u / 100u, 1092u), 0);
    CHECK_EQ(tsc_drifted(1092u * tick_us * 95u / 100u, 1092u), 1);
    CHECK_EQ(tsc_drifted(1092u * tick_us * 105u / 100u, 1092u), -1);
    /* at 8 s the three ticks' margin counts: 4 ticks out is a drift, 2 isn't */
    CHECK_EQ(tsc_drifted((TSC_WATCH_TICKS - 2u) * tick_us, TSC_WATCH_TICKS), 0);
    CHECK_EQ(tsc_drifted((uint64_t)(TSC_WATCH_TICKS * tick_us * 31u / 32u - 4u * tick_us), TSC_WATCH_TICKS), 1);
    /* measured again: taken only for a change of more than 1/64 in the drift's direction */
    CHECK(tsc_rate_changed(2000000000u, 1000000000u, 1));
    CHECK(!tsc_rate_changed(2000000000u, 1990000000u, 1));
    CHECK(!tsc_rate_changed(2000000000u, 2500000000u, 1));
    CHECK(tsc_rate_changed(1000000000u, 2000000000u, -1));
    CHECK(!tsc_rate_changed(1000000000u, 900000000u, -1));
    CHECK(!tsc_rate_changed(1000000000u, 0, 1));
}

int unit_main(void)
{
    test_scales();
    test_continuous();
    test_pit();
    test_calibrate();
    test_ticks();
    test_watch();
    return 0;
}
