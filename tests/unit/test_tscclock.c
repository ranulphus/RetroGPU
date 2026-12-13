/* The TSC clock's arithmetic and measure (mga/tscclock.h; the DJGPP port's sys_time_us and sys_time_ns): the scales
 * against exact arithmetic from 4 MHz to 5 GHz and over days of counts, continuous across the 32-bit halves of a
 * count; the quick route's verdicts on samples as uclock() and the TSC give them (clean, jittered, a window a tick
 * out, counts not rising, too slow a counter), the tick route's; both routes on simulated machines (plain DOS; a GLOS
 * machine whose virtual PIT reads up to 2 ms behind and whose BIOS tick comes up to 1 ms late; a stopped tick); the
 * BIOS tick over midnight; the watch's drift, its verdicts over an hour of late ticks, lost ones and a slowed
 * counter, and the rate measured again. Built 64-bit and 32-bit (the DOS build's arithmetic: 64-bit products in
 * 32-bit registers). */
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

/* ---- A simulated machine for the measure (tsc_measure): its time advances with each read; the TSC exact; the BIOS
 * tick each up to tick_late ns late (a fixed lateness per tick); uclock() read up to pit_lag ns behind, a new lag
 * each read (a GLOS machine: the virtual PIT's base taken when its thread gets to a GLOS tick, ROSS 2026-12-13). */
static struct {
    uint64_t ns;
    uint64_t hz;
    uint32_t tick_late, pit_lag, lost;
    int stopped;
    uint32_t seed;
} sim;

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16, x *= 0x7feb352du, x ^= x >> 15, x *= 0x846ca68bu, x ^= x >> 16;
    return x;
}

static uint32_t sim_rand(void)
{
    sim.seed = sim.seed * 1103515245u + 12345u;
    return sim.seed >> 8;
}

static uint64_t sim_tsc(void)
{
    sim.ns += 1000u;                                    /* (a read: a microsecond) */
    return (uint64_t)((long double)sim.ns * (long double)sim.hz / 1e9L);
}

static uint32_t sim_tick(void)
{
    uint64_t k;
    sim.ns += 1000u;
    if (sim.stopped)
        return 1234u;
    k = sim.ns / TSC_TICK_NS;
    if (sim.tick_late && sim.ns < k * TSC_TICK_NS + hash32((uint32_t)k) % sim.tick_late)
        k--;                                            /* (tick k not seen yet) */
    return (uint32_t)k - sim.lost;
}

static uint64_t sim_pit(void)
{
    uint64_t t;
    sim.ns += 10000u;                                   /* (three trapped port accesses) */
    t = sim.ns - (sim.pit_lag ? sim_rand() % sim.pit_lag : 0u);
    return (uint64_t)((long double)t * TSC_PIT_HZ / 1e9L);
}

static const tsc_reads sim_reads = { sim_tsc, sim_pit, sim_tick };

static void sim_machine(uint64_t hz, uint32_t tick_late, uint32_t pit_lag)
{
    memset(&sim, 0, sizeof sim);
    sim.ns = 1000000000ull + 12345678u;                 /* (somewhere in a tick) */
    sim.hz = hz, sim.tick_late = tick_late, sim.pit_lag = pit_lag, sim.seed = 1;
}

static void test_routes(void)
{
    uint64_t hz, t, pit, start;
    int route, k, refused;
    /* plain DOS: the quick route, to a few parts in 10^6, in about 110-170 ms */
    sim_machine(349994000u, 20000u, 0);
    start = sim.ns;
    hz = tsc_measure(&sim_reads, TSC_ROUTE_PIT, &t, &pit, &route);
    CHECK_EQ(route, TSC_ROUTE_PIT);
    CHECK(within_ppm(hz, 349994000u, 20));
    CHECK(sim.ns - start < 200000000u);
    /* a GLOS machine: uclock() up to 2 ms behind, the BIOS tick up to 1 ms late. The quick route never holds
       together; the tick route measures to 0.2% in about 0.9 s (each of 8 machines) */
    refused = 0;
    for (k = 0; k < 8; k++) {
        sim_machine(349994000u + 7919u * (uint32_t)k, 1000000u, 2000000u);
        sim.seed = 77u + (uint32_t)k;
        if (tsc_measure_pit(&sim_reads, &t, &pit) == 0)
            refused++;
        sim_machine(349994000u + 7919u * (uint32_t)k, 1000000u, 2000000u);
        sim.seed = 77u + (uint32_t)k;
        start = sim.ns;
        hz = tsc_measure(&sim_reads, TSC_ROUTE_PIT, &t, &pit, &route);
        CHECK_EQ(route, TSC_ROUTE_TICKS);
        CHECK(within_ppm(hz, 349994000u + 7919u * (uint32_t)k, 2000));
        CHECK(sim.ns - start < 3000000000ull);
    }
    CHECK_EQ(refused, 8);
    /* DGL_CLOCK=ticks on plain DOS: the tick route alone */
    sim_machine(1666000000u, 20000u, 0);
    hz = tsc_measure(&sim_reads, TSC_ROUTE_TICKS, &t, &pit, &route);
    CHECK_EQ(route, TSC_ROUTE_TICKS);
    CHECK(within_ppm(hz, 1666000000u, 100));
    /* a tick 30 ms late at a window's end: that try refused, the next taken */
    sim_machine(400000000u, 30000000u, 0);
    hz = tsc_measure(&sim_reads, TSC_ROUTE_TICKS, &t, &pit, &route);
    CHECK(hz == 0 || within_ppm(hz, 400000000u, 2000));
    /* a tick that never moves: refused after one wait of TSC_WAIT_MAX counts, no more */
    sim_machine(400000000u, 0, 0);
    sim.stopped = 1;
    start = sim.ns;
    hz = tsc_measure(&sim_reads, TSC_ROUTE_PIT, &t, &pit, &route);
    CHECK_EQ(hz, 0);
    CHECK(sim.ns - start < (uint64_t)((long double)TSC_WAIT_MAX * 1e9L / 400000000.0L) + 100000000u);
    sim.stopped = 1;
    hz = tsc_measure(&sim_reads, TSC_ROUTE_TICKS, &t, &pit, &route);
    CHECK_EQ(hz, 0);
}

static void test_calibrate_ticks(void)
{
    uint64_t tsc[3];
    uint32_t tick[3] = { 100, 108, 116 };
    const uint64_t per = 400000000ull * TSC_TICK_NS / 1000000000ull;    /* (counts a tick at 400 MHz) */
    tsc[0] = 1000, tsc[1] = 1000 + 8 * per, tsc[2] = 1000 + 16 * per;
    CHECK(within_ppm(tsc_calibrate_ticks(tsc, tick), 400000000u, 5));
    tsc[1] += per / 100;                                /* (a window's end 0.5 ms late: still within 1/200) */
    CHECK(tsc_calibrate_ticks(tsc, tick) != 0);
    tsc[1] += per / 10;                                 /* (6 ms: refused) */
    CHECK_EQ(tsc_calibrate_ticks(tsc, tick), 0);
    tsc[1] = 1000 + 9 * per, tick[1] = 109;             /* (a late tick caught up: the ticks moved count) */
    tsc[2] = 1000 + 17 * per, tick[2] = 117;
    CHECK(within_ppm(tsc_calibrate_ticks(tsc, tick), 400000000u, 5));
    tick[0] = TSC_DAY_TICKS - 4u, tick[1] = 5, tick[2] = 13;          /* (over midnight) */
    CHECK(within_ppm(tsc_calibrate_ticks(tsc, tick), 400000000u, 5));
    tick[0] = 100, tick[1] = 104, tick[2] = 116;                      /* (a window under 8 ticks) */
    CHECK_EQ(tsc_calibrate_ticks(tsc, tick), 0);
}

/* The watch as the port runs it (a look every 2 s, a new window after a first sighting, a fast or slow verdict, or
 * 4096 ticks), over an hour of a machine whose ticks come late, are lost, or whose counter slows: the verdicts seen. */
static void watch_run(uint32_t late_ns, uint32_t lose_every, unsigned slow_pct, int *slow, int *fast)
{
    const uint64_t hz = 350000000u;
    const uint32_t mult = tsc_mult(hz, 1000000u, TSC_US_SHIFT);
    uint64_t real_ns = 0, tsc = 0, w_tsc = 0;
    uint32_t lost = 0, w_tick = 0, tick;
    int seen = 0, step;
    *slow = *fast = 0;
    sim.seed = 5;
    while (real_ns < 3600ull * 1000000000ull) {
        real_ns += 2000000000ull;                       /* (two seconds of counts between looks) */
        tsc += (uint64_t)((long double)2e9L * hz / 1e9L * (100u - slow_pct) / 100u);
        if (lose_every && sim_rand() % lose_every == 0)
            lost += 1u + sim_rand() % 20u;              /* (a machine not run a while: ticks lost) */
        tick = (uint32_t)((real_ns - (late_ns ? sim_rand() % late_ns : 0u)) / TSC_TICK_NS) - lost;
        step = tsc_watch_look(tsc_to_us(tsc - w_tsc, mult), tick - w_tick, &seen);
        *slow += step == TSC_WATCH_SLOW;
        *fast += step == TSC_WATCH_FAST;
        if (step != TSC_WATCH_KEEP || tick - w_tick >= 4096u)
            w_tsc = tsc, w_tick = tick;
    }
}

static void test_watch_machine(void)
{
    int slow, fast, seen = 0;
    /* the verdicts in turn: once is a new window, twice the same way acts, the other way starts again */
    CHECK_EQ(tsc_watch_step(0, &seen), TSC_WATCH_KEEP);
    CHECK_EQ(tsc_watch_step(1, &seen), TSC_WATCH_RESTART);
    CHECK_EQ(tsc_watch_step(-1, &seen), TSC_WATCH_RESTART);
    CHECK_EQ(tsc_watch_step(1, &seen), TSC_WATCH_RESTART);
    CHECK_EQ(tsc_watch_step(1, &seen), TSC_WATCH_SLOW);
    CHECK_EQ(tsc_watch_step(-1, &seen), TSC_WATCH_RESTART);
    CHECK_EQ(tsc_watch_step(-1, &seen), TSC_WATCH_FAST);
    CHECK_EQ(tsc_watch_step(-1, &seen), TSC_WATCH_RESTART);
    CHECK_EQ(tsc_watch_look(0, TSC_WATCH_TICKS - 1u, &seen), TSC_WATCH_KEEP);   /* (too soon: seen kept) */
    CHECK_EQ(seen, -1);
    /* ticks up to 50 ms late: nothing, ever */
    watch_run(50000000u, 0, 0, &slow, &fast);
    CHECK_EQ(slow, 0);
    CHECK_EQ(fast, 0);
    /* ticks lost now and then (a machine not run up to a second): only fast verdicts, never slow (so never uclock();
       the port measures again for those only by the quick route, at most three times) */
    watch_run(5000000u, 40u, 0, &slow, &fast);
    CHECK_EQ(slow, 0);
    /* a counter 10% slow (halts): slow verdicts */
    watch_run(5000000u, 0, 10u, &slow, &fast);
    CHECK(slow > 0);
    CHECK_EQ(fast, 0);
}

/* STAT SYSTEM's answer: the machine's number from GLOS 2.22's structure; nothing from an older (shorter) one. */
static void test_glos_machine(void)
{
    unsigned char b[400];
    memset(b, 0, sizeof b);
    b[0] = 316 & 0xFF, b[1] = 316 >> 8;                 /* (2.22's size) */
    b[TSC_GLOS_MACHINE_AT] = 3;
    CHECK_EQ(tsc_glos_machine(b, 316), 3);
    CHECK_EQ(tsc_glos_machine(b, 400), 3);
    b[TSC_GLOS_MACHINE_AT] = 0;                         /* (the system VM) */
    CHECK_EQ(tsc_glos_machine(b, 316), 0);
    b[TSC_GLOS_MACHINE_AT] = 7;
    b[0] = 312 & 0xFF, b[1] = 312 >> 8;                 /* (2.21's, ending before the field) */
    CHECK_EQ(tsc_glos_machine(b, 312), 0);
    b[0] = 316 & 0xFF, b[1] = 316 >> 8;
    CHECK_EQ(tsc_glos_machine(b, 200), 0);              /* (cut short) */
}

int unit_main(void)
{
    test_glos_machine();
    test_calibrate_ticks();
    test_routes();
    test_watch_machine();
    test_scales();
    test_continuous();
    test_pit();
    test_calibrate();
    test_ticks();
    test_watch();
    return 0;
}
