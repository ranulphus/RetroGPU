/* The TSC clock's arithmetic and measure (mga/tscclock.h; the DJGPP port's sys_time_us and sys_time_ns): the scales
 * against exact arithmetic from 4 MHz to 5 GHz and over days of counts, continuous across the 32-bit halves of a
 * count; the quick route's verdicts on samples as uclock() and the TSC give them (clean, jittered, a window a tick
 * out, counts not rising, too slow a counter), the tick route's; both routes on simulated machines (plain DOS; a GLOS
 * machine whose virtual PIT reads up to 2 ms behind and whose BIOS tick comes up to 1 ms late; a stopped tick); the
 * BIOS tick over midnight; the watch's drift, its verdicts over an hour of late ticks, lost ones and a slowed
 * counter, and the rate measured again. The watch's window less its far-out intervals (tsc_window_look). The whole clock
 * (tsc_clock) on a simulated PC whose program reads it every frame: a program held up 3.5 s (Echoes' frame 40 under
 * GLOS, 2026-12-14), ticks lost or 0x46C jumping either way, a counter slow in the CPU's halts (corrected: uclock()),
 * a BIOS tick that stops during the watch's measure (refused within a quarter second, the counter kept) or for good
 * after uclock() took over (the counter back), a P-state's rate (measured again): never back, never standing still.
 * Built 64-bit and 32-bit (the DOS build's arithmetic: 64-bit products in 32-bit registers). */
#include "unit.h"
#include "mga/tscclock.h"
#include <stdlib.h>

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
    uint32_t tick_every;                                /* (ticks this many times further apart: 0 or 1 as a PC's) */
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
    k = sim.ns / (TSC_TICK_NS * (uint64_t)(sim.tick_every ? sim.tick_every : 1u));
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

static const tsc_reads sim_reads = { sim_tsc, sim_pit, sim_tick, 0, 0, NULL, NULL, NULL };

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

/* A tick waited for by the reads' own limit (the watch's measures: a quarter second of counts), not TSC_WAIT_MAX's. */
static void test_wait(void)
{
    tsc_reads r = sim_reads;
    uint64_t hz, t, pit, start;
    int route;
    sim_machine(350000000u, 0, 0);
    sim.stopped = 1;
    r.wait = 350000000u / 4u;
    start = sim.ns;
    hz = tsc_measure(&r, TSC_ROUTE_PIT, &t, &pit, &route);
    CHECK_EQ(hz, 0);
    CHECK(sim.ns - start < 300000000u);                 /* (TSC_WAIT_MAX's 2^31 counts: 6.1 s at 350 MHz) */
    start = sim.ns;
    hz = tsc_measure(&r, TSC_ROUTE_TICKS, &t, &pit, &route);
    CHECK_EQ(hz, 0);
    CHECK(sim.ns - start < 300000000u);
    sim.stopped = 0;                                    /* (a tick that moves: measured as ever) */
    hz = tsc_measure(&r, TSC_ROUTE_PIT, &t, &pit, &route);
    CHECK(within_ppm(hz, 350000000u, 20));
    /* ticks 0.22 s apart (each just inside the wait), the whole measure's end 3 s on: over by then, not after the 43
       waits the two routes' tries would take (9.5 s) */
    sim_machine(350000000u, 0, 0);
    sim.tick_every = 4;
    start = sim.ns;
    r.until = sim_tsc() + 3u * 350000000ull;
    (void)tsc_measure(&r, TSC_ROUTE_PIT, &t, &pit, &route);
    CHECK(sim.ns - start < 3300000000ull);
    sim.tick_every = 0;
}

/* The window less its far-out intervals, looks every 2 s (as the port's), the counter exact at 350 MHz times
 * (100 - slow_pct)%: a hold-up of 3.5 s at look stall_at (its ticks lost: stall_ticks), 0x46C moved by `jump` at look
 * jump_at, each again every `every` looks after (0: once). The verdicts seen over n looks. */
static void window_run(int n, unsigned slow_pct, int stall_at, uint32_t stall_ticks, int jump_at, int32_t jump,
                       int every, int *slow, int *fast)
{
    const uint64_t hz = 350000000u;
    const uint32_t mult = tsc_mult(hz, 1000000u, TSC_US_SHIFT);
    tsc_window w;
    uint64_t tsc = 1000000ull, real_ns = 3600ull * 1000000000ull;
    int32_t shift = 0;
    int i, step;
    memset(&w, 0, sizeof w);
    *slow = *fast = 0;
    tsc_window_begin(&w, tsc, (uint32_t)(real_ns / TSC_TICK_NS));
    for (i = 0; i < n; i++) {
        real_ns += 2000000000ull;
        tsc += (uint64_t)(2.0L * hz * (100u - slow_pct) / 100u);
        if (i == stall_at || (every && stall_at >= 0 && i > stall_at && (i - stall_at) % every == 0)) {                            /* (held up: both run on, the ticks maybe lost) */
            real_ns += 3500000000ull;
            tsc += (uint64_t)(3.5L * hz);
            shift -= (int32_t)stall_ticks;
        }
        if (i == jump_at || (every && jump_at >= 0 && i > jump_at && (i - jump_at) % every == 0))
            shift += jump;                              /* (0x46C set: forward, or back) */
        step = tsc_window_look(&w, tsc, (uint32_t)((int64_t)(real_ns / TSC_TICK_NS) + shift), mult);
        *slow += step == TSC_WATCH_SLOW;
        *fast += step == TSC_WATCH_FAST;
        if (step == TSC_WATCH_SLOW || step == TSC_WATCH_FAST)
            tsc_window_begin(&w, tsc, (uint32_t)((int64_t)(real_ns / TSC_TICK_NS) + shift));
    }
}

static void test_window(void)
{
    int slow, fast, k;
    /* in agreement: nothing */
    window_run(600, 0, -1, 0, -1, 0, 0, &slow, &fast);
    CHECK_EQ(slow + fast, 0);
    /* a program held up 3.5 s, wherever in a window it falls; the same with the hold-up's ticks lost (a GLOS machine
       not run: its owed ticks capped at 18), or with 0x46C jumping 3.5 s ahead or 10 s back (DOS's set time) */
    for (k = 0; k < 8; k++) {
        window_run(60, 0, 10 + k, 0, -1, 0, 0, &slow, &fast);
        CHECK_EQ(slow + fast, 0);
        window_run(60, 0, 10 + k, 46, -1, 0, 0, &slow, &fast);
        CHECK_EQ(slow + fast, 0);
        window_run(60, 0, -1, 0, 10 + k, 64, 0, &slow, &fast);
        CHECK_EQ(slow + fast, 0);
        window_run(60, 0, -1, 0, 10 + k, -182, 0, &slow, &fast);
        CHECK_EQ(slow + fast, 0);
        /* two at once in one interval: still one interval */
        window_run(60, 0, 10 + k, 46, 10 + k, 64, 0, &slow, &fast);
        CHECK_EQ(slow + fast, 0);
    }
    /* a hold-up every 9.5 to 21.5 s, its ticks lost each time; or 0x46C 3.5 s ahead each time: an interval far out
       among the rest, nothing. (Judged whole, as before, up to 13.5 s apart they drifted two windows running: the
       counter measured again mid-game, and for the jumps, found as before, taken as slow in halts: uclock().) Closer
       still, they are the ticks' own rate, which the watch can't tell from the counter's. */
    for (k = 3; k <= 9; k++) {
        window_run(120, 0, 10, 46, -1, 0, k, &slow, &fast);
        CHECK_EQ(slow + fast, 0);
        window_run(120, 0, -1, 0, 10, 64, k, &slow, &fast);
        CHECK_EQ(slow + fast, 0);
    }
    /* a counter 10% slow (halts): still slow verdicts, in two windows running (about every 20 s) */
    window_run(60, 10u, -1, 0, -1, 0, 0, &slow, &fast);
    CHECK(slow >= 4);
    CHECK_EQ(fast, 0);
    /* and with a hold-up in it, or one in every window */
    window_run(60, 10u, 20, 0, -1, 0, 0, &slow, &fast);
    CHECK(slow >= 4);
    CHECK_EQ(fast, 0);
    window_run(60, 10u, 10, 46, -1, 0, 6, &slow, &fast);
    CHECK(slow >= 4);
    CHECK_EQ(fast, 0);
}

/* ---- The whole clock on a simulated PC: real time in ns; a counter at `hz` while busy, `idle_slow` percent slower
 * in the program's idle part of each frame (a K8's C1E halts); 0x46C the real tick less `lost`, or held still
 * (`stopped`); uclock() its value << 16 and the PIT's count, so that with the tick held it wraps in the same tick;
 * the port's hold on it (uc). Every read takes a microsecond, uclock() 10. */
static struct {
    long double ns, tsc, hz;
    unsigned idle_slow;
    int64_t lost;
    int stopped, stop_at_pit, said, busy, ints_off, measured_off, mr_on;
    long double pace, pace_v0, pace_t0;                 /* (0x46C at `pace` times its rate from pace_t0, pace_v0 then) */
    long double mr_rate, mr_len, mr_v0, mr_t0, mr_end;  /* (and at mr_rate for mr_len once a measure begins) */
    uint32_t stop_value;
    long double resume_ns, stop_len;
    uint64_t uc_last;
} pc;

static uint32_t pc_real_tick(void)
{
    return (uint32_t)((int64_t)(pc.ns / TSC_TICK_NS) - pc.lost);
}

/* 0x46C's position in ticks (its fraction the PIT's count): paced, inside a measure's own pace, or the real tick. */
static long double pc_pos(void)
{
    if (pc.mr_on)
        return pc.mr_v0 + (pc.ns - pc.mr_t0) * pc.mr_rate / TSC_TICK_NS;
    if (pc.pace > 0)
        return pc.pace_v0 + (pc.ns - pc.pace_t0) * pc.pace / TSC_TICK_NS;
    return pc.ns / TSC_TICK_NS - (long double)pc.lost;
}

static void pc_set_pace(long double pace)
{
    long double v = pc_pos();
    pc.pace = pace, pc.pace_v0 = v, pc.pace_t0 = pc.ns;
    if (pace <= 0)
        pc.lost = (int64_t)(pc.ns / TSC_TICK_NS) - (int64_t)v;
}

static void pc_go(long double ns, int idle)
{
    if (pc.ints_off && !pc.stopped) {                   /* (0x46C stands still while the program's IF is clear) */
        pc.stopped = 1, pc.stop_value = pc_real_tick(), pc.resume_ns = 0;
    }
    pc.ns += ns;
    pc.tsc += ns * pc.hz / 1e9L * (idle ? (100u - pc.idle_slow) / 100.0L : 1.0L);
    if (pc.mr_on && pc.ns >= pc.mr_end) {               /* (the measure's pace over: on from there) */
        long double v = pc_pos();
        pc.mr_on = 0;
        if (pc.pace > 0)
            pc.pace_v0 = v, pc.pace_t0 = pc.ns;
        else
            pc.lost = (int64_t)(pc.ns / TSC_TICK_NS) - (int64_t)v;
    }
    if (pc.stopped && pc.resume_ns > 0 && pc.ns >= pc.resume_ns)
        pc.stopped = 0;                                 /* (and caught up: 0x46C the real tick again) */
}

static uint64_t pc_tsc(void)
{
    pc_go(1000, 0);
    return (uint64_t)pc.tsc;
}

static uint32_t pc_tick_now(void)
{
    if (pc.stopped)
        return pc.stop_value;
    return pc.mr_on || pc.pace > 0 ? (uint32_t)pc_pos() : pc_real_tick();
}

static uint32_t pc_tick(void)
{
    pc_go(1000, 0);
    return pc_tick_now();
}

static uint64_t pc_uclock(void)
{
    long double in;
    pc_go(10000, 0);
    if (pc.stop_at_pit && !pc.stopped) {                /* (the tick stops as a measure begins) */
        pc.stop_at_pit = 0;
        pc.stopped = 1;
        pc.stop_value = pc_real_tick();
        pc.resume_ns = pc.stop_len > 0 ? pc.ns + pc.stop_len : 0;
    }
    if (!pc.stopped && (pc.mr_on || pc.pace > 0)) {    /* (uclock() as 0x46C and the PIT's count go together) */
        long double p = pc_pos();
        return (uint64_t)p << 16 | (uint32_t)((p - (long double)(uint64_t)p) * 65536.0L);
    }
    in = pc.ns - (long double)(uint64_t)(pc.ns / TSC_TICK_NS) * TSC_TICK_NS;
    return (uint64_t)pc_tick_now() << 16 | (uint32_t)(in * 65536.0L / TSC_TICK_NS);
}

static uint64_t pc_pit(void)                            /* (the measure's: never with interrupts off) */
{
    pc.measured_off += pc.ints_off;
    if (pc.mr_rate > 0 && !pc.mr_on && !pc.stopped) {  /* (a measure begun: 0x46C at its own pace a while) */
        long double v = pc_pos();
        pc.mr_v0 = v, pc.mr_t0 = pc.ns, pc.mr_end = pc.ns + pc.mr_len, pc.mr_on = 1;
    }
    return pc_uclock();
}

static uint64_t pc_uc(void)
{
    uint64_t u = pc_uclock();
    if (u < pc.uc_last)
        u = pc.uc_last;                                 /* (the port's uclock_us: held, never behind) */
    return pc.uc_last = u;
}

/* The program's interrupts back on: IRQ 0 taken again (the PIC kept one: 0x46C one on), the ticks in between lost. */
static void pc_ints_on(void)
{
    if (pc.ints_off && pc.stopped) {
        pc.lost += (int64_t)pc_real_tick() - (int64_t)pc.stop_value - 1;
        if ((int64_t)pc_real_tick() - (int64_t)pc.stop_value < 1)
            pc.lost += 1;
        pc.stopped = 0;
    }
    pc.ints_off = 0;
}

static int pc_busy(void) { return pc.busy || pc.ints_off; }
static void pc_said(void)
{
    CHECK(!pc.busy && !pc.ints_off);
    pc.said++;
}

static const tsc_reads pc_reads = { pc_tsc, pc_pit, pc_tick, 0, 0, pc_uc, pc_busy, pc_said };

static void pc_new(uint64_t hz, unsigned idle_slow)
{
    memset(&pc, 0, sizeof pc);
    pc.ns = 3600.0L * 1e9L + 12345678.0L;               /* (an hour into the day, somewhere in a tick) */
    pc.hz = (long double)hz;
    pc.idle_slow = idle_slow;
}

/* The clock started as the port's clk_start does with a TSC: uclock()'s readings first (SDL_Init), then the measure. */
static void pc_start(tsc_clock *c, int force)
{
    memset(c, 0, sizeof *c);
    c->watch = 1;
    c->force = force;
    (void)tsc_clk_us(c, &pc_reads);
    pc_go(30000000.0L, 0);
    (void)tsc_clk_us(c, &pc_reads);
    CHECK_EQ(tsc_clk_to_tsc(c, &pc_reads), 0);
    CHECK_EQ(c->mode, TSC_CLK_TSC);
}

/* What a run's readings did: steps back, the longest real time the clock stood still between readings, the longest a
 * reading took, and the clock's time against real time. */
typedef struct {
    uint32_t us;
    uint64_t ns;
    long double moved_ns, t0_ns;
    uint64_t c0_ns;
    int backs, any;
    long double still_max, read_max;
} pc_check;

static void pc_read(tsc_clock *c, pc_check *k)
{
    long double before = pc.ns, took;
    uint32_t us = tsc_clk_us(c, &pc_reads);
    uint64_t ns = tsc_clk_ns(c, &pc_reads);
    took = pc.ns - before;
    if (took > k->read_max)
        k->read_max = took;
    if (!k->any) {
        k->any = 1, k->moved_ns = k->t0_ns = pc.ns, k->c0_ns = ns;
    } else {
        if ((int32_t)(us - k->us) < 0 || ns < k->ns)
            k->backs++;
        if (ns > k->ns && us != k->us)
            k->moved_ns = pc.ns;
        else if (pc.ns - k->moved_ns > k->still_max)
            k->still_max = pc.ns - k->moved_ns;
    }
    k->us = us, k->ns = ns;
}

/* `secs` of frames of `frame_ms` (half busy, half idle), the clock read twice a frame. */
static void pc_frames(tsc_clock *c, pc_check *k, long double secs, long double frame_ms)
{
    long double end = pc.ns + secs * 1e9L;
    while (pc.ns < end) {
        pc_go(frame_ms * 0.5e6L, 0);
        pc_read(c, k);
        pc_go(frame_ms * 0.5e6L, 1);
        pc_read(c, k);
    }
}

/* The clock's seconds against real seconds since the first reading, in parts per thousand. */
static long pc_off_ppt(const pc_check *k)
{
    long double real = pc.ns - k->t0_ns, clock = (long double)(k->ns - k->c0_ns);
    return (long)((clock - real) * 1000.0L / real);
}

static void test_clock(void)
{
    tsc_clock c;
    pc_check k;
    int force;
    for (force = TSC_ROUTE_PIT; force <= TSC_ROUTE_TICKS; force++) {
        /* a program held up 3.5 s (no readings; the counter and the BIOS tick run on): nothing measured, kept */
        pc_new(349993000u, 0);
        pc_start(&c, force);
        memset(&k, 0, sizeof k);
        pc_frames(&c, &k, 20, 20);
        pc_go(3.5e9L, 0);
        pc_frames(&c, &k, 60, 20);
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK_EQ(c.again + c.kept + pc.said, 0);
        CHECK_EQ(k.backs, 0);
        CHECK(k.still_max < 0.05e9L);
        CHECK(k.read_max < 0.01e9L);
        CHECK(labs(pc_off_ppt(&k)) <= 1);
        /* the same with its ticks lost (a GLOS machine not run: 46 ticks), then 0x46C set 3.5 s ahead, then 10 s back:
           nothing measured, never back */
        pc_frames(&c, &k, 5, 20);
        pc_go(3.5e9L, 0);
        pc.lost += 46;
        pc_frames(&c, &k, 30, 20);
        pc.lost -= 64;
        pc_frames(&c, &k, 30, 20);
        pc.lost += 182;
        pc_frames(&c, &k, 30, 20);
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK_EQ(c.again + c.kept, 0);
        CHECK_EQ(k.backs, 0);
        CHECK(k.still_max < 0.05e9L);
        CHECK(k.read_max < 0.01e9L);                    /* (no measure) */
        CHECK(labs(pc_off_ppt(&k)) <= 1);               /* (by the counter, which kept the time) */
    }

    /* 0x46C 3.5 s ahead after a hold-up, every 8 s (ticks a machine owed, given at once twice over): an interval far
       out among the rest, nothing measured, the counter kept (judged whole: measured again, taken as slow in halts) */
    for (force = TSC_ROUTE_PIT; force <= TSC_ROUTE_TICKS; force++) {
        int i;
        pc_new(349993000u, 0);
        pc_start(&c, force);
        memset(&k, 0, sizeof k);
        pc_frames(&c, &k, 20, 20);
        for (i = 0; i < 8; i++) {
            pc_go(3.5e9L, 0);
            pc.lost -= 64;
            pc_frames(&c, &k, 4.5L, 20);
        }
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK_EQ(c.again + c.kept + pc.said, 0);
        CHECK(k.read_max < 0.01e9L);
        CHECK_EQ(k.backs, 0);
    }

    /* a counter 20% slow in the program's halts (half of each frame: 10% in all): the watch measures again, finds the
       rate as before, and takes uclock(): corrected */
    for (force = TSC_ROUTE_PIT; force <= TSC_ROUTE_TICKS; force++) {
        pc_new(349993000u, 20u);
        pc_start(&c, force);
        memset(&k, 0, sizeof k);
        pc_frames(&c, &k, 60, 20);
        CHECK_EQ(c.mode, TSC_CLK_UCLOCK);
        CHECK_EQ(c.name, TSC_NM_UC_DRIFT);
        CHECK_EQ(pc.said, 1);
        memset(&k, 0, sizeof k);
        pc_frames(&c, &k, 60, 20);
        CHECK(labs(pc_off_ppt(&k)) <= 2);
        CHECK_EQ(k.backs, 0);
        CHECK(k.still_max < 0.05e9L);
        /* then the BIOS tick stops for good (IRQ 0 no longer counted): uclock() wraps in one tick and its hold stands
           still; the counter's clock back within a quarter second of counts, at its rate, kept (Echoes froze here) */
        pc.stopped = 1, pc.stop_value = pc_real_tick(), pc.resume_ns = 0;
        pc_frames(&c, &k, 60, 20);
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK(c.kept & TSC_KEPT_STOPPED);
        CHECK_EQ(pc.said, 2);
        CHECK_EQ(k.backs, 0);
        CHECK(k.still_max < 0.35e9L);
        CHECK(k.read_max < 0.01e9L);                    /* (no measure: the tick stopped, no verdict) */
        CHECK(pc_off_ppt(&k) <= 1 && pc_off_ppt(&k) >= -110);  /* (the counter 10% slow, and the quarter second) */
        /* and when it comes back (caught up), still the counter: never uclock() again this run */
        pc.stopped = 0;
        memset(&k, 0, sizeof k);
        pc_frames(&c, &k, 120, 20);
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK_EQ(k.backs, 0);
        CHECK(k.still_max < 0.05e9L);
    }

    /* the slow counter again, the BIOS tick stopping as the watch's measure begins (EV11 b's default clock, 2026-12-14:
       6.4 s held at TSC_WAIT_MAX, then uclock() on a stopped tick, the game's clock stopped for good): the measure
       refused within a quarter second, the counter kept at its rate, the clock never still */
    for (force = TSC_ROUTE_PIT; force <= TSC_ROUTE_TICKS; force++) {
        pc_new(349993000u, 20u);
        pc_start(&c, force);
        memset(&k, 0, sizeof k);
        pc.stop_at_pit = 1;
        pc.stop_len = 0;                                /* (for good) */
        pc_frames(&c, &k, 120, 20);
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK(c.kept & TSC_KEPT_REFUSED);
        CHECK_EQ(pc.said, 1);
        CHECK_EQ(k.backs, 0);
        CHECK(k.still_max < 0.05e9L);
        CHECK(k.read_max < 0.3e9L);
        CHECK(k.read_max > 0.2e9L);                     /* (the quarter second's wait: the measure was asked) */
        /* stopped 2 s only, then caught up: that measure refused and the counter kept, never uclock() on its word;
           the next two slow windows measure again with the tick back, and take uclock() */
        pc_new(349993000u, 20u);
        pc_start(&c, force);
        memset(&k, 0, sizeof k);
        pc.stop_at_pit = 1;
        pc.stop_len = 2e9L;
        pc_frames(&c, &k, 30, 20);
        CHECK(c.kept & TSC_KEPT_REFUSED);
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK(k.read_max < 0.3e9L);
        pc_frames(&c, &k, 60, 20);
        CHECK_EQ(c.mode, TSC_CLK_UCLOCK);
        CHECK_EQ(pc.said, 2);
        CHECK_EQ(k.backs, 0);
        CHECK(k.still_max < 0.05e9L);
    }

    /* a P-state's rate: the counter at half its rate from now on, busy or idle: measured again and taken */
    for (force = TSC_ROUTE_PIT; force <= TSC_ROUTE_TICKS; force++) {
        pc_new(2000000000u, 0);
        pc_start(&c, force);
        memset(&k, 0, sizeof k);
        pc_frames(&c, &k, 10, 20);
        pc.hz = 1000000000.0L;
        pc_frames(&c, &k, 60, 20);
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK_EQ(c.again, 1);
        CHECK_EQ(c.kept, 0);
        CHECK_EQ(pc.said, 1);
        CHECK(within_ppm(c.hz, 1000000000u, 2000));
        CHECK_EQ(k.backs, 0);
        memset(&k, 0, sizeof k);
        pc_frames(&c, &k, 60, 20);
        CHECK(labs(pc_off_ppt(&k)) <= 2);
    }

    /* interrupts off in half of every frame (a CLI'd wait, an interrupt handler), the clock read there too: 0x46C
       stands still in it (GLOS: the system VM takes no IRQ 0 while the program's virtual IF is clear). No look or
       measure there, ever; a counter slow in halts still corrected by the looks outside */
    {
        long double end;
        pc_new(349993000u, 20u);
        pc_start(&c, TSC_ROUTE_PIT);
        memset(&k, 0, sizeof k);
        end = pc.ns + 120e9L;
        while (pc.ns < end) {
            pc.ints_off = 1;
            pc_go(5e6L, 0);
            pc_read(&c, &k);
            pc_go(5e6L, 0);
            pc_read(&c, &k);
            pc_ints_on();
            pc_go(5e6L, 1);
            pc_read(&c, &k);
            pc_go(5e6L, 1);
            pc_read(&c, &k);
        }
        CHECK_EQ(pc.measured_off, 0);
        CHECK_EQ(c.mode, TSC_CLK_UCLOCK);
        CHECK_EQ(k.backs, 0);
        CHECK(k.still_max < 0.05e9L);
    }
    /* 7 s with interrupts off, the clock read all the while (a handler or a CLI'd wait spinning; EV11 b's 6.4-6.8 s
       hold-up at frame 67 with the default clock, 2026-12-15): no look, no measure, the counter on; after, its ticks
       lost: fast verdicts, never measured again, the counter kept */
    for (force = TSC_ROUTE_PIT; force <= TSC_ROUTE_TICKS; force++) {
        long double end;
        int i;
        pc_new(349993000u, 0);
        pc_start(&c, force);
        memset(&k, 0, sizeof k);
        pc_frames(&c, &k, 30, 20);
        for (i = 0; i < 3; i++) {
            pc.ints_off = 1;
            end = pc.ns + 7e9L;
            while (pc.ns < end) {
                pc_go(1e6L, 0);
                pc_read(&c, &k);
            }
            pc_ints_on();
            pc_frames(&c, &k, 20, 20);
        }
        CHECK_EQ(pc.measured_off, 0);
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK_EQ(c.kept, 0);
        CHECK_EQ(k.backs, 0);
        CHECK(k.still_max < 0.05e9L);
        CHECK(k.read_max < 0.01e9L);                    /* (no measure) */
        CHECK(labs(pc_off_ppt(&k)) <= 1);
    }

    /* EV11 b on main's EXE (2026-12-15): 0x46C lagging the counter while the game runs (the VM taking 60% of its IRQ
       0s), and slower still while a measure spins on it (a quarter): fast verdicts, and the quick route's measure
       found the counter four times faster, which a fast drift took: the clock ran four times slow and SDL_Delay's
       loop crawled. Now a fast drift never measures: the counter keeps the time */
    for (force = TSC_ROUTE_PIT; force <= TSC_ROUTE_TICKS; force++) {
        pc_new(349993000u, 0);
        pc_start(&c, force);
        memset(&k, 0, sizeof k);
        pc_set_pace(0.6L);
        pc.mr_rate = 0.25L, pc.mr_len = 4e9L;
        pc_frames(&c, &k, 120, 20);
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK_EQ(c.again + c.kept + pc.said, 0);
        CHECK(within_ppm(c.hz, 349993000u, 20));
        CHECK(labs(pc_off_ppt(&k)) <= 1);
        CHECK(k.read_max < 0.01e9L);
        CHECK_EQ(k.backs, 0);
    }
    /* a counter slow in halts (10% in all) whose measure sees 0x46C race (twice its rate: a burst of owed ticks): the
       rate it finds (half) isn't the drift's (nine tenths): refused, the counter kept, never taken (the clock would
       have run twice as fast) */
    for (force = TSC_ROUTE_PIT; force <= TSC_ROUTE_TICKS; force++) {
        pc_new(349993000u, 20u);
        pc_start(&c, force);
        memset(&k, 0, sizeof k);
        pc.mr_rate = 2.0L, pc.mr_len = 4e9L;
        pc_frames(&c, &k, 60, 20);
        CHECK_EQ(c.mode, TSC_CLK_TSC);
        CHECK_EQ(c.again, 0);
        CHECK(c.kept & TSC_KEPT_REFUSED);
        CHECK(within_ppm(c.hz, 349993000u, 20));
        CHECK_EQ(k.backs, 0);
        CHECK(k.still_max < 0.05e9L);
    }
    /* the rate the drift says, checked: a P-state's half (the window's counter at half the ticks' microseconds)
       fits a measured half to 1/8, not a quarter or a whole */
    CHECK(tsc_rate_fits(2000000000u, 1000000000u, 5000000u, 182u));
    CHECK(!tsc_rate_fits(2000000000u, 500000000u, 5000000u, 182u));
    CHECK(!tsc_rate_fits(2000000000u, 2000000000u, 5000000u, 182u));
    CHECK(!tsc_rate_fits(2000000000u, 1000000000u, 0, 182u));

    /* busy (GLOS's GPU lock in use) through a slow counter's windows: no look, no measure, nothing told; the window
       judged at the first reading outside */
    pc_new(349993000u, 20u);
    pc_start(&c, TSC_ROUTE_PIT);
    memset(&k, 0, sizeof k);
    pc.busy = 1;
    pc_frames(&c, &k, 60, 20);
    CHECK_EQ(c.mode, TSC_CLK_TSC);
    CHECK_EQ(pc.said, 0);
    CHECK(k.read_max < 0.01e9L);
    pc.busy = 0;
    pc_frames(&c, &k, 60, 20);
    CHECK_EQ(c.mode, TSC_CLK_UCLOCK);
    CHECK_EQ(pc.said, 1);
    CHECK_EQ(k.backs, 0);

    /* DGL_CLOCK=tsc (not watched): never a look's measure, held up or not */
    pc_new(349993000u, 20u);
    memset(&c, 0, sizeof c);
    c.watch = 0;
    CHECK_EQ(tsc_clk_to_tsc(&c, &pc_reads), 0);
    memset(&k, 0, sizeof k);
    pc_frames(&c, &k, 60, 20);
    CHECK_EQ(c.mode, TSC_CLK_TSC);
    CHECK_EQ(c.again + c.kept + pc.said, 0);
    CHECK_EQ(k.backs, 0);

    /* uclock() alone (DGL_CLOCK=uclock, or no counter): as ever, the counter never asked for */
    pc_new(349993000u, 0);
    memset(&c, 0, sizeof c);
    tsc_clk_to_uclock(&c, &pc_reads, TSC_NM_UC_ENV);
    memset(&k, 0, sizeof k);
    pc_frames(&c, &k, 10, 20);
    CHECK_EQ(c.mode, TSC_CLK_UCLOCK);
    CHECK_EQ(k.backs, 0);
    CHECK(labs(pc_off_ppt(&k)) <= 1);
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
    test_wait();
    test_window();
    test_clock();
    return 0;
}
