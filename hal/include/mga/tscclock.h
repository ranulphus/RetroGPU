/* tscclock.h - the CPU's time-stamp counter as a clock: its arithmetic, and its measure with the reads given (the
 * DJGPP port's sys_time_us and sys_time_ns, hal/port/djgpp.c; tests/unit/test_tscclock.c, on simulated machines).
 *
 * Why: DJGPP's uclock() latches and reads the PIT (OUT 43h, IN 40h twice). Under a virtual machine monitor each of
 * those traps: in GLOS's machines they were 85% of what a machine added to a DOS-GL game (ROSS's profile of Fifth
 * Wheel's FW1, 2026-12-13: 263k uclock() calls in 600 frames, 934k #GPs against 134k in the system VM). RDTSC is
 * read at any privilege without a trap (unless CR4.TSD is set: the port tries one first).
 *
 * Its rate is measured once, when the program asks (sys_clock_start: DOS-GL's dglEnumModes and dglInit; never at a
 * reading, which may be inside GLOS's GPU lock), against the PIT through uclock(): three samples each taken just
 * after the BIOS tick (0x46C) has changed, so that uclock() can't be reading a tick behind (the PIT wrapped, IRQ 0 not
 * yet counted), two windows of a tick each (about 110 ms) whose rates must agree. Where that never holds together,
 * by the BIOS tick alone (no PIT): in a GLOS machine the virtual PIT's count is a GLOS tick's base plus the counter
 * since, the base taken when the machine's thread gets to it, and that lateness jitters a 55 ms window far past
 * 1/2048 (ROSS, 2026-12-13); its BIOS tick is late by the same, which over 8 ticks (440 ms) is a small part. After
 * that the TSC alone, with a
 * watch now and then on the BIOS tick (a memory read, no trap) for a TSC whose rate changes under the program: an AMD
 * K8's counts at the core's clock, its P-state's, and slows in its C1E halts where the BIOS enables them. Nothing
 * changes the P-state under DOS or GLOS, but GLOS halts when idle: tsc_drifted, tsc_rate_changed and the port. */
#ifndef MGA_TSCCLOCK_H
#define MGA_TSCCLOCK_H
#include "mga/types.h"

#define TSC_PIT_HZ    1193180u      /* uclock()'s counts a second (UCLOCKS_PER_SEC), the PIT's input clock */
#define TSC_TICK_NS   54925439u     /* a BIOS tick: 65536 counts of it (as uclock() takes a tick), in nanoseconds */
#define TSC_DAY_TICKS 0x1800B0u     /* BIOS ticks in a day: 0x46C goes back to 0 at midnight */
#define TSC_MIN_HZ    4000000u      /* the slowest counter the scales below take (every CPU with a TSC is faster) */

/* Ticks of the counter to microseconds and nanoseconds by a multiplier at fixed shifts: us = t * mult_us >> 32,
 * ns = t * mult_ns >> 24 (each multiplier below 2^32 for a counter of TSC_MIN_HZ or more). Exact to the multiplier's
 * rounding (under a part in 10^6 at 4 GHz) for any count: the products are taken in 96 bits. */
#define TSC_US_SHIFT 32
#define TSC_NS_SHIFT 24

MGA_INLINE uint32_t tsc_mult(uint64_t hz, uint32_t per_sec, unsigned shift)
{
    return (uint32_t)((((uint64_t)per_sec << shift) + hz / 2) / hz);
}

MGA_INLINE uint64_t tsc_to_us(uint64_t t, uint32_t mult_us)     /* (shift 32) */
{
    return (t >> 32) * mult_us + (((uint64_t)(uint32_t)t * mult_us) >> 32);
}

MGA_INLINE uint64_t tsc_to_ns(uint64_t t, uint32_t mult_ns)     /* (shift 24) */
{
    return (((t >> 32) * mult_ns) << (32 - TSC_NS_SHIFT)) + (((uint64_t)(uint32_t)t * mult_ns) >> TSC_NS_SHIFT);
}

/* uclock()'s counts to nanoseconds, for the clock without a TSC: by 10^9 * 2^22 / TSC_PIT_HZ, rounded (a part in
 * 10^9; no division, so no more of libgcc's 64-bit routines linked than before). */
#define TSC_PIT_NS_MULT 3515231566u
MGA_INLINE uint64_t tsc_pit_to_ns(uint64_t c)
{
    return (((c >> 32) * TSC_PIT_NS_MULT) << 10) + (((uint64_t)(uint32_t)c * TSC_PIT_NS_MULT) >> 22);
}

/* The counter's rate from three samples (its count and uclock()'s at each, in time order), two windows: each window's
 * rate, which must agree with the other's to 1/1024 (an interrupt, a trap or a stall during a reading shows as a
 * window out of step), then the whole span's. 0: refused (also a counter slower than TSC_MIN_HZ, or counts not
 * rising). */
MGA_INLINE uint64_t tsc_calibrate(const uint64_t tsc[3], const uint64_t pit[3])
{
    uint64_t h1, h2, d;
    if (tsc[1] <= tsc[0] || tsc[2] <= tsc[1] || pit[1] <= pit[0] || pit[2] <= pit[1])
        return 0;
    h1 = (tsc[1] - tsc[0]) * TSC_PIT_HZ / (pit[1] - pit[0]);
    h2 = (tsc[2] - tsc[1]) * TSC_PIT_HZ / (pit[2] - pit[1]);
    d = h1 > h2 ? h1 - h2 : h2 - h1;
    if (d > (h1 + h2) / 2048)
        return 0;
    h1 = ((tsc[2] - tsc[0]) * TSC_PIT_HZ + (pit[2] - pit[0]) / 2) / (pit[2] - pit[0]);
    return h1 < TSC_MIN_HZ ? 0 : h1;
}

/* BIOS ticks from `then` to `now` (0x46C's values), over midnight's return to 0. */
MGA_INLINE uint32_t tsc_ticks_between(uint32_t then, uint32_t now)
{
    return now >= then ? now - then : now + TSC_DAY_TICKS - then;
}

/* The same from the BIOS tick alone: the counter at three of its changes (`tick` the values then, 8 or more apart),
 * each window's rate within 1/200 of the other's (a tick late by a GLOS machine's thread: about 2 ms of 440), then the
 * whole span's, in uclock()'s units (a tick 65536 of its counts) as tsc_calibrate's. 0: refused. */
MGA_INLINE uint64_t tsc_calibrate_ticks(const uint64_t tsc[3], const uint32_t tick[3])
{
    uint64_t pit[3], h1, h2, d;
    uint32_t d1 = tsc_ticks_between(tick[0], tick[1]), d2 = tsc_ticks_between(tick[1], tick[2]);
    if (d1 < 8u || d2 < 8u || d1 > 64u || d2 > 64u || tsc[1] <= tsc[0] || tsc[2] <= tsc[1])
        return 0;
    pit[0] = 0, pit[1] = (uint64_t)d1 << 16, pit[2] = (uint64_t)(d1 + d2) << 16;
    h1 = (tsc[1] - tsc[0]) * TSC_PIT_HZ / pit[1];
    h2 = (tsc[2] - tsc[1]) * TSC_PIT_HZ / (pit[2] - pit[1]);
    d = h1 > h2 ? h1 - h2 : h2 - h1;
    if (d > (h1 + h2) / 400u)
        return 0;
    h1 = ((tsc[2] - tsc[0]) * TSC_PIT_HZ + pit[2] / 2) / pit[2];
    return h1 < TSC_MIN_HZ ? 0 : h1;
}

/* ---- The measure, with the reads given: the port's (RDTSC, uclock(), 0x46C), or a test's simulated machine. */
typedef struct {
    uint64_t (*tsc)(void);
    uint64_t (*pit)(void);          /* uclock(): BIOS ticks << 16 | the PIT's count since the last */
    uint32_t (*tick)(void);         /* the BIOS tick, 0x46C */
} tsc_reads;

#define TSC_WAIT_MAX 0x80000000ull  /* counts a tick may take before it is taken as stopped (0.5 s at 4 GHz) */

/* The BIOS tick past `from`: its value in *now, the counter read just after in *at. -1: it didn't move within
 * TSC_WAIT_MAX counts (IRQ 0 not counted, interrupts off). */
MGA_INLINE int tsc_tick_after(const tsc_reads *r, uint32_t from, uint32_t *now, uint64_t *at)
{
    uint64_t t0 = r->tsc();
    uint32_t k;
    while ((k = r->tick()) == from)
        if (r->tsc() - t0 > TSC_WAIT_MAX)
            return -1;
    *at = r->tsc();
    *now = k;
    return 0;
}

/* A sample of the counter against uclock(), just after the BIOS tick has changed: then uclock() can't read a tick
 * behind (IRQ 0 has counted the PIT's wrap), unless the reading came late, which its count since the wrap says (a
 * quarter tick at most here) or the measure's two windows will. The narrowest of three readings, the counter halfway
 * through it. 0, -1 (late), or -2 (the tick stopped). */
MGA_INLINE int tsc_sample_pit(const tsc_reads *r, uint64_t *tsc, uint64_t *pit)
{
    uint64_t a, b, u = 0, best = ~0ull, at;
    uint32_t k;
    int i;
    if (tsc_tick_after(r, r->tick(), &k, &at) != 0)
        return -2;
    for (i = 0; i < 3; i++) {
        a = r->tsc();
        u = r->pit();
        b = r->tsc();
        if (b - a < best) {
            best = b - a;
            *tsc = a + (b - a) / 2;
            *pit = u;
        }
    }
    return (u & 0xFFFFu) < 0x4000u ? 0 : -1;
}

/* The quick route: three samples a tick apart (tsc_calibrate), up to three tries, about 110 to 170 ms each. 0
 * refused, TSC_STOPPED the BIOS tick stopped (no try at the tick route then); else the rate, *tsc_at and *pit_at the
 * last sample's. */
#define TSC_STOPPED 1u              /* (no rate: below TSC_MIN_HZ) */
MGA_INLINE uint64_t tsc_measure_pit(const tsc_reads *r, uint64_t *tsc_at, uint64_t *pit_at)
{
    uint64_t tsc[3], pit[3], hz;
    int i, n, got = 0;
    for (n = 0; n < 3; n++) {
        for (i = 0; i < 3 && (got = tsc_sample_pit(r, &tsc[i], &pit[i])) == 0; i++)
            ;
        if (got == -2)
            return TSC_STOPPED;
        if (i == 3 && (hz = tsc_calibrate(tsc, pit)) != 0) {
            *tsc_at = tsc[2];
            *pit_at = pit[2];
            return hz;
        }
    }
    return 0;
}

/* The tick route: the counter at a change of the BIOS tick, and at the changes 8 and 16 ticks on (a tick's value
 * jumping, a late one caught up, counts as the ticks it moved; tsc_calibrate_ticks), up to two tries of about
 * 0.9 s (with the quick route's three, a measure takes 2.4 s at the most). 0 refused (or a tick that stopped); else
 * the rate, *tsc_at the counter at the last change. */
#define TSC_TICK_WINDOW 8u
MGA_INLINE uint64_t tsc_measure_ticks(const tsc_reads *r, uint64_t *tsc_at)
{
    uint64_t tsc[3], hz;
    uint32_t tick[3], k;
    int n, i;
    for (n = 0; n < 2; n++) {
        if (tsc_tick_after(r, r->tick(), &tick[0], &tsc[0]) != 0)
            return 0;
        for (i = 1; i < 3; i++) {
            k = tick[i - 1];
            do {
                if (tsc_tick_after(r, k, &k, &tsc[i]) != 0)
                    return 0;
            } while (tsc_ticks_between(tick[i - 1], k) < TSC_TICK_WINDOW);
            tick[i] = k;
        }
        if ((hz = tsc_calibrate_ticks(tsc, tick)) != 0) {
            *tsc_at = tsc[2];
            return hz;
        }
    }
    return 0;
}

/* GLOS's SYS STAT, STAT SYSTEM (API 2.22; any program, before INIT; no GLOS or an older one: the call fails, or its
 * structure ends before the field): struct glos_sys_system's `machine`, 0 for the system VM, else the native machine
 * the program runs in, whose virtual PIT jitters (the quick route never holds together there): the port goes
 * straight to the tick route then. The numbers are GLOS's include/glos/api.h's (gl/src/dgl/clock.c checks them
 * against it). */
#define TSC_GLOS_SYS_STAT    0x00020E00u    /* GLOS_SYS_STAT: GLOS_FN(GLOS_AREA_SYS, 0) */
#define TSC_GLOS_STAT_SYSTEM 0u             /* GLOS_STAT_SYSTEM */
#define TSC_GLOS_MACHINE_AT  312u           /* offsetof(struct glos_sys_system, machine) */

MGA_INLINE uint32_t tsc_le32(const unsigned char *b)
{
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

/* The machine's number from what STAT SYSTEM wrote: `length` bytes, the structure's size first. */
MGA_INLINE uint32_t tsc_glos_machine(const unsigned char *buf, uint32_t length)
{
    if (length < TSC_GLOS_MACHINE_AT + 4u || tsc_le32(buf) < TSC_GLOS_MACHINE_AT + 4u)
        return 0;
    return tsc_le32(buf + TSC_GLOS_MACHINE_AT);
}

/* Either: the quick route, then (refused) the tick route; TSC_ROUTE_TICKS in `force` the tick route alone. The route
 * taken in *route. 0: both refused, or the tick stopped (one wait of TSC_WAIT_MAX counts, then no more). */
#define TSC_ROUTE_PIT   0
#define TSC_ROUTE_TICKS 1
MGA_INLINE uint64_t tsc_measure(const tsc_reads *r, int force, uint64_t *tsc_at, uint64_t *pit_at, int *route)
{
    uint64_t hz = 0;
    *route = TSC_ROUTE_PIT;
    if (force != TSC_ROUTE_TICKS && (hz = tsc_measure_pit(r, tsc_at, pit_at)) != 0)
        return hz == TSC_STOPPED ? 0 : hz;
    *route = TSC_ROUTE_TICKS;
    return tsc_measure_ticks(r, tsc_at);
}

/* The watch: since a reading of the BIOS tick and the counter together, `tsc_us` microseconds by the counter at its
 * measured rate and `ticks` BIOS ticks. Judged only over 8 s of ticks or more; a drift is more than 1/32 (3%) of the
 * span and three ticks besides (a tick read just before or after it changes, interrupts held off a while). 1 the
 * counter ran slow, -1 fast, 0 neither (or too soon to say). */
#define TSC_WATCH_TICKS 146u        /* 8 s */
MGA_INLINE int tsc_drifted(uint64_t tsc_us, uint32_t ticks)
{
    uint64_t tick_us = (uint64_t)ticks * TSC_TICK_NS / 1000u, margin = tick_us / 32u + 3u * TSC_TICK_NS / 1000u;
    if (ticks < TSC_WATCH_TICKS)
        return 0;
    if (tsc_us + margin < tick_us)
        return 1;
    if (tsc_us > tick_us + margin)
        return -1;
    return 0;
}

/* The watch's verdicts in turn. A drift counts only when the window before drifted the same way too: a tick late
 * where a window ends shows in that window one way and in the next the other (and a window's start is the last's
 * end), so late ticks never act. A first sighting starts a new window. *seen: the last window's drift. */
#define TSC_WATCH_KEEP    0         /* nothing: the window goes on */
#define TSC_WATCH_RESTART 1         /* a drift seen once: a new window */
#define TSC_WATCH_SLOW    2         /* the counter slow twice running: measure again (else it slows in halts) */
#define TSC_WATCH_FAST    3         /* fast twice running: BIOS ticks lost, or the counter's rate rose */
MGA_INLINE int tsc_watch_step(int drift, int *seen)
{
    if (!drift) {
        *seen = 0;
        return TSC_WATCH_KEEP;
    }
    if (drift != *seen) {
        *seen = drift;
        return TSC_WATCH_RESTART;
    }
    *seen = 0;
    return drift > 0 ? TSC_WATCH_SLOW : TSC_WATCH_FAST;
}

/* A look: the window's `tsc_us` and `ticks` (tsc_drifted), its verdict (tsc_watch_step); a window too short to judge
 * (under TSC_WATCH_TICKS) leaves *seen as it was, so that a drift in the window before still counts. */
MGA_INLINE int tsc_watch_look(uint64_t tsc_us, uint32_t ticks, int *seen)
{
    if (ticks < TSC_WATCH_TICKS)
        return TSC_WATCH_KEEP;
    return tsc_watch_step(tsc_drifted(tsc_us, ticks), seen);
}

/* After a drift, the rate measured again (new_hz; 0 the measure refused): taken when it differs from the old by
 * more than 1/64 in the drift's direction (slow: lower). Else the rate is what it was while busy and the BIOS tick says
 * otherwise: a counter that ran slow slows in the CPU's halts (K8 C1E); one that ran fast saw BIOS ticks lost
 * (interrupts held off, a virtual machine not run for a while). */
MGA_INLINE int tsc_rate_changed(uint64_t old_hz, uint64_t new_hz, int drift)
{
    if (!new_hz)
        return 0;
    if (drift > 0)
        return new_hz < old_hz - old_hz / 64u;
    return new_hz > old_hz + old_hz / 64u;
}

#endif
