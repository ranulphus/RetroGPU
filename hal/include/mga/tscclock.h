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
 * changes the P-state under DOS or GLOS, but GLOS halts when idle: tsc_drifted, tsc_rate_changed and the clock
 * (tsc_clock, at the end; the port keeps only its reads and the readings' inline part). */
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

/* ---- The measure, with the reads given: the port's (RDTSC, uclock(), 0x46C), or a test's simulated machine. The
 * measure reads the first three; the clock (tsc_clock, below) the rest too. */
typedef struct {
    uint64_t (*tsc)(void);
    uint64_t (*pit)(void);          /* uclock(): BIOS ticks << 16 | the PIT's count since the last */
    uint32_t (*tick)(void);         /* the BIOS tick, 0x46C */
    uint64_t wait;                  /* counts a tick may take before it is taken as stopped (0: TSC_WAIT_MAX) */
    uint64_t until;                 /* the counter past which no tick is waited for any more (0: no such end) */
    uint64_t (*uc)(void);           /* uclock() as the clock reads it: held, never behind its last (the port's uclock_us) */
    int (*busy)(void);              /* a lock nothing may hold up is held (sys_clock_busy), or the program's interrupts
                                       are off (0x46C stands still): no look, no measure, nothing told */
    void (*said)(void);             /* the clock changed mid-run (sys_clock_changed): told outside such a lock */
} tsc_reads;

#define TSC_WAIT_MAX 0x80000000ull  /* counts a tick may take before it is taken as stopped (0.5 s at 4 GHz, 6.1 s at
                                       350 MHz: the first measure's, the rate not known yet) */

/* The BIOS tick past `from`: its value in *now, the counter read just after in *at. -1: it didn't move within the
 * reads' `wait` counts, or TSC_WAIT_MAX (IRQ 0 not counted, interrupts off), or the counter passed their `until`. */
MGA_INLINE int tsc_tick_after(const tsc_reads *r, uint32_t from, uint32_t *now, uint64_t *at)
{
    uint64_t t0 = r->tsc(), t, wait = r->wait ? r->wait : TSC_WAIT_MAX;
    uint32_t k;
    while ((k = r->tick()) == from) {
        t = r->tsc();
        if (t - t0 > wait || (r->until && t > r->until))
            return -1;
    }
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
#define TSC_WATCH_FAST    3         /* fast twice running: BIOS ticks lost (the counter goes on) */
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

/* A rate measured again after a slow drift is taken only where it agrees, to 1/8, with the rate the drift itself says
 * (old_hz times the window's counter microseconds over its ticks' microseconds, tsc_window's judged_): a measure on
 * a BIOS tick that comes irregularly (under GLOS 0x46C moves when the system VM takes IRQ 0, which a program spinning
 * on it may hold off) gives a rate that fits neither. */
MGA_INLINE int tsc_rate_fits(uint64_t old_hz, uint64_t new_hz, uint64_t us, uint32_t ticks)
{
    uint64_t tick_us = (uint64_t)ticks * TSC_TICK_NS / 1000u, want, d;
    if (!tick_us || !us)
        return 0;
    want = old_hz / 1024u * us / tick_us * 1024u;   /* (old_hz / 1024 times a window's microseconds: under 2^64) */
    d = new_hz > want ? new_hz - want : want - new_hz;
    return d <= want / 8u;
}

/* ---- The watch's window: the counter and the BIOS tick from its start, look by look, judged (tsc_watch_look) less
 * the intervals between looks that were far out (more than TSC_FAR_US and a quarter of their own length), while those
 * are fewer than half its intervals. A program held up a while, a BIOS tick that jumped (DOS's set time) or ticks a
 * machine owed and then gave at once land between two looks: one interval far out where the rest agree. A counter
 * slow in the CPU's halts is out in every interval (far out or not), so it still shows. Judged whole, two hold-ups
 * of that kind up to 13 s apart drifted two windows running and had the counter measured again mid-game; Echoes'
 * 3.5 s hold-up at its frame 40 under GLOS (EV11 b, 2026-12-14) is the kind. */
typedef struct {
    uint64_t tsc, last_tsc;         /* the counter at the window's start, and at its last look */
    uint32_t last_tick;             /* the BIOS tick at its last look */
    uint32_t ticks, far_ticks;      /* its ticks, look by look (over midnight, or 0x46C set back: an interval's own),
                                       and those of its far-out intervals */
    uint64_t us, far_us;            /* the counter's microseconds the same */
    uint32_t n, n_far;              /* its intervals, and those far out */
    int seen;                       /* the last window's drift (tsc_watch_step) */
    uint64_t judged_us;             /* what its last look judged: the counter's microseconds and the ticks */
    uint32_t judged_ticks;
} tsc_window;

#define TSC_WINDOW_MAX 4096u        /* ticks (3.75 min) in agreement: a new window */
#define TSC_FAR_US     500000u      /* an interval further out than this (and a quarter of its length) is far out */

MGA_INLINE void tsc_window_begin(tsc_window *w, uint64_t tsc, uint32_t tick)
{
    w->tsc = w->last_tsc = tsc;
    w->last_tick = tick;
    w->ticks = w->far_ticks = w->n = w->n_far = 0;
    w->us = w->far_us = 0;
}

/* A look at counter `tsc` and BIOS tick `tick` (the counter's microsecond scale mult_us): the verdict (TSC_WATCH_).
 * A first sighting (TSC_WATCH_RESTART) and a long window in agreement begin a new window here; after SLOW or FAST the
 * caller begins one (tsc_window_begin) when it has done what it does. */
MGA_INLINE int tsc_window_look(tsc_window *w, uint64_t tsc, uint32_t tick, uint32_t mult_us)
{
    uint32_t it = tsc_ticks_between(w->last_tick, tick);
    uint64_t ius = tsc_to_us(tsc - w->last_tsc, mult_us), tick_us = (uint64_t)it * TSC_TICK_NS / 1000u;
    int step;
    w->us += ius;
    w->ticks += it;
    w->n++;
    if ((tick_us > ius ? tick_us - ius : ius - tick_us) > TSC_FAR_US + ius / 4u)
        w->far_us += ius, w->far_ticks += it, w->n_far++;
    w->last_tsc = tsc, w->last_tick = tick;
    if (2u * w->n_far < w->n)
        w->judged_us = w->us - w->far_us, w->judged_ticks = w->ticks - w->far_ticks;
    else
        w->judged_us = w->us, w->judged_ticks = w->ticks;
    step = tsc_watch_look(w->judged_us, w->judged_ticks, &w->seen);
    if (step == TSC_WATCH_RESTART || (step == TSC_WATCH_KEEP && w->ticks >= TSC_WINDOW_MAX))
        tsc_window_begin(w, tsc, tick);
    return step;
}

/* ---- The clock (the DJGPP port's sys_time_us and sys_time_ns; tests/unit/test_tscclock.c's simulated machines).
 * Until the program asks for the counter (the port's sys_clock_start), and without one, uclock()'s readings. Then the
 * counter at its measured rate: a reading is base + the counter since base_tsc, by the port inline while under `span`
 * counts; past it (every 2 s), the watch's look (tsc_clk_look). Every change goes on from where the clock was: it never
 * goes back, and while the counter runs it never stands still.
 *
 * The watch: two windows running that drift the same way (each less its far-out intervals: tsc_window_look). Slow twice:
 * the rate measured again by the route that measured it, a tick waited for a quarter second at most (a stopped tick
 * held Echoes' game 6.4 s at TSC_WAIT_MAX, 2026-12-14). A new rate that way is taken (a K8's counter runs at its
 * P-state's clock); the same rate means the counter slows in the CPU's halts (a K8's in C1E, GLOS idle): uclock()'s
 * clock from then on; a measure refused (the tick didn't come, or its windows disagreed) keeps the counter at its rate,
 * never uclock() on a word it couldn't check; a new rate is taken only where it agrees with the drift's own
 * (tsc_rate_fits). Fast twice: BIOS ticks lost; the counter goes on, never measured again. (It was, by the quick
 * route: under GLOS, whose 0x46C moves only when the system VM takes IRQ 0, the measure's spin on it saw the same lost
 * ticks, found the counter many times faster and took it: the clock ran that many times slow, SDL_Delay's loop never
 * reached its end. EV11 b, main's EXE, 2026-12-15: hung at frame 11 after 5.2 s, 0x46C moving.)
 *
 * uclock()'s clock after the counter's: uclock() is the BIOS tick << 16 and the PIT's count, so where 0x46C stops
 * (IRQ 0 not counted) it wraps inside one tick and the port's hold (never behind its last reading) stands it still.
 * Standing still while the counter runs a quarter second: the counter's clock again, at its rate, from uclock's last
 * reading plus the counter's time since, and never uclock() again this run (Echoes froze there: its game's clock
 * stopped for good, 2026-12-14). A change mid-run is told (the reads' said: DOS-GL's DGL-CLOCK line again) at a
 * reading outside the lock.
 *
 * Nothing looks or measures while the reads' busy says so: a lock nothing may hold up, or the program's interrupts
 * off. Under GLOS 0x46C moves only when the system VM takes IRQ 0, which it doesn't while the program's virtual IF is
 * clear (a CLI, an interrupt handler: GLOS, 2026-12-15): a look there sees the tick stand still, and a measure waits
 * for a tick that can't come. */
enum { TSC_CLK_START, TSC_CLK_TSC, TSC_CLK_UCLOCK };
enum { TSC_NM_TSC, TSC_NM_UC_ENV, TSC_NM_UC_NONE, TSC_NM_UC_FAULTS, TSC_NM_UC_REFUSED, TSC_NM_UC_BACK, TSC_NM_UC_DRIFT,
       TSC_NM_UC_NOTYET };          /* why the clock is what it is (the port's sys_clock_name) */
#define TSC_KEPT_REFUSED 1          /* (kept) the watch's measure refused: the counter kept at its rate */
#define TSC_KEPT_STOPPED 2          /* uclock() stood still while the counter ran: the counter again, and kept */

typedef struct {
    int mode;                       /* TSC_CLK_ */
    uint32_t base_us, mult_us, mult_ns;
    uint64_t base_tsc;              /* the counter where the clock read base_us and base_ns */
    uint64_t span;                  /* counts past base_tsc before a look: the watch's, or a counter gone back */
    uint64_t base_ns;
    uint64_t hz;                    /* the counter's measured rate (0: never measured) */
    int watch;                      /* 0 with DGL_CLOCK=tsc */
    int force;                      /* TSC_ROUTE_TICKS with DGL_CLOCK=ticks, or in a GLOS machine */
    int route;                      /* the route that measured the rate: TSC_ROUTE_ */
    int again;                      /* the rate measured again by the watch */
    uint32_t machine;               /* GLOS's native machine the program runs in, 0 none */
    uint32_t uc_us;                 /* uclock's clock: its readings plus these (going on from the counter's) */
    uint64_t uc_ns;
    int name;                       /* TSC_NM_ */
    tsc_window w;
    uint64_t uc_last, uc_last_tsc;  /* uclock's clock after the counter's: its latest reading, the counter then */
    int kept;                       /* TSC_KEPT_ */
    int tell;                       /* a change not yet told (the reads' said) */
} tsc_clock;

#define TSC_AGAIN_WAIT 4u           /* the watch's measures: a tick waited for 1/4 s of counts at most, */
#define TSC_AGAIN_MAX  3u           /* and the whole measure over in 3 s of counts (the tick route's two tries: 1.8 s) */
#define TSC_UC_STILL   4u           /* uclock's clock after the counter's: standing still 1/4 s of counts is stopped */

/* uclock()'s units (UCLOCKS_PER_SEC: the PIT's) to microseconds, as the port's uclock_us gives them. */
MGA_INLINE uint32_t tsc_uc_us(uint64_t u)
{
    return (uint32_t)(u * 1000000ull / TSC_PIT_HZ);
}

/* The counter at hz from counter t on, the clock there us and ns; the watch's window begun. */
MGA_INLINE void tsc_clk_tsc(tsc_clock *c, const tsc_reads *r, uint64_t hz, uint64_t t, uint32_t us, uint64_t ns)
{
    c->hz = hz;
    c->mult_us = tsc_mult(hz, 1000000u, TSC_US_SHIFT);
    c->mult_ns = tsc_mult(hz, 1000000000u, TSC_NS_SHIFT);
    c->base_tsc = t;
    c->base_us = us;
    c->base_ns = ns;
    c->span = c->watch ? 2u * hz : 1ull << 62;
    tsc_window_begin(&c->w, t, r->tick());
    c->w.seen = 0;
    c->mode = TSC_CLK_TSC;
}

/* The rate by the routes (tsc_measure; `force` TSC_ROUTE_TICKS for the tick route alone), the route in *route: 0
 * refused. *tsc_at and *pit_at: the quick route's last sample (*pit_at ~0 after the tick route). */
MGA_INLINE uint64_t tsc_clk_measure(const tsc_reads *r, int force, uint64_t *tsc_at, uint64_t *pit_at, int *route)
{
    (void)r->pit();                 /* (uclock()'s first call sets the PIT counting linearly, mode 2, and waits a tick) */
    *pit_at = ~0ull;
    return tsc_measure(r, force, tsc_at, pit_at, route);
}

/* The counter's clock from now on, going on from uclock's (or starting where uclock() reads): 0, or -1 when both routes
 * were refused. After the quick route the clock goes on from its last sample; after the tick route, from uclock's
 * clock read now (held: never behind a reading already given). */
MGA_INLINE int tsc_clk_to_tsc(tsc_clock *c, const tsc_reads *r)
{
    uint64_t t, pit, u, hz = tsc_clk_measure(r, c->force, &t, &pit, &c->route);
    if (!hz)
        return -1;
    if (c->route == TSC_ROUTE_PIT) {
        tsc_clk_tsc(c, r, hz, t, tsc_uc_us(pit) + c->uc_us, tsc_pit_to_ns(pit) + c->uc_ns);
    } else {
        u = r->uc();
        t = r->tsc();
        tsc_clk_tsc(c, r, hz, t, tsc_uc_us(u) + c->uc_us, tsc_pit_to_ns(u) + c->uc_ns);
    }
    c->name = TSC_NM_TSC;
    return 0;
}

/* uclock's clock from now on, going on from where the clock is (at the start, uclock's own readings: as before). No
 * second try at the counter's measure: it takes up to 2.4 s, and must not come in the middle of a program's run (in a
 * GLOS app, inside its GPU lock: GLOS's watchdog ends it after 500 ms). */
MGA_INLINE void tsc_clk_to_uclock(tsc_clock *c, const tsc_reads *r, int name)
{
    if (c->mode == TSC_CLK_TSC) {
        uint64_t t = r->tsc(), d = t - c->base_tsc, u;
        if (d >= 1ull << 63)
            d = c->span;            /* (a counter gone back: on from the latest it could have read) */
        u = r->uc();
        c->uc_us = c->base_us + (uint32_t)tsc_to_us(d, c->mult_us) - tsc_uc_us(u);
        c->uc_ns = c->base_ns + tsc_to_ns(d, c->mult_ns) - tsc_pit_to_ns(u);
        c->uc_last = u, c->uc_last_tsc = t;
    }
    c->mode = TSC_CLK_UCLOCK;
    c->name = name;
}

/* The rate measured again after a slow drift by `force`'s route, a tick waited for 1/TSC_AGAIN_WAIT s at most and the
 * whole over within TSC_AGAIN_MAX s: 1 taken (lower, and as the drift says: tsc_rate_fits), 0 the rate as before (the
 * counter slows in the CPU's halts), -1 refused (no rate, or one that fits neither). */
MGA_INLINE int tsc_clk_again(tsc_clock *c, const tsc_reads *r, int force)
{
    tsc_reads q = *r;
    uint64_t t, pit, d, hz;
    int route;
    q.wait = c->hz / TSC_AGAIN_WAIT;
    q.until = r->tsc() + TSC_AGAIN_MAX * c->hz;
    hz = tsc_clk_measure(&q, force, &t, &pit, &route);
    if (!hz)
        return -1;
    if (!tsc_rate_changed(c->hz, hz, 1))
        return hz <= c->hz + c->hz / 64u ? 0 : -1;  /* (as before; or higher: a slow drift's measure can't say so) */
    if (!tsc_rate_fits(c->hz, hz, c->w.judged_us, c->w.judged_ticks))
        return -1;
    t = r->tsc();
    d = t - c->base_tsc;
    tsc_clk_tsc(c, r, hz, t, c->base_us + (uint32_t)tsc_to_us(d, c->mult_us), c->base_ns + tsc_to_ns(d, c->mult_ns));
    c->route = route;
    c->again = 1;
    return 1;
}

/* The watch's look, every 2 s of counts (and a counter gone back). */
MGA_INLINE void tsc_clk_look(tsc_clock *c, const tsc_reads *r)
{
    uint64_t t = r->tsc(), d = t - c->base_tsc;
    int step, got;
    if (d >= 1ull << 63) {
        tsc_clk_to_uclock(c, r, TSC_NM_UC_BACK);
        c->tell = 1;
        return;
    }
    c->span = d + 2u * c->hz;
    if (!c->watch || (r->busy && r->busy()))
        return;                     /* (busy: the window goes on, judged at a look outside the lock) */
    step = tsc_window_look(&c->w, t, r->tick(), c->mult_us);
    if (step == TSC_WATCH_SLOW) {
        got = tsc_clk_again(c, r, c->route);
        if (got > 0) {
            c->tell = 1;
            return;
        }
        if (got == 0 && !(c->kept & TSC_KEPT_STOPPED)) {
            tsc_clk_to_uclock(c, r, TSC_NM_UC_DRIFT);   /* (slow in the halts) */
            c->tell = 1;
            return;
        }
        if (got < 0 && !(c->kept & TSC_KEPT_REFUSED)) {
            c->kept |= TSC_KEPT_REFUSED;                /* (the counter kept at its rate) */
            c->tell = 1;
        }
    }
    if (step == TSC_WATCH_SLOW || step == TSC_WATCH_FAST)
        tsc_window_begin(&c->w, r->tsc(), r->tick());   /* (after the measure: from now) */
}

/* uclock()'s reading for the clock in *u: 1. After the counter's clock, uclock() standing still while the counter runs
 * on 1/TSC_UC_STILL s: the counter's clock again (and kept), from where uclock's stood plus the counter's time since
 * it last moved: 0, the reading the counter's. */
MGA_INLINE int tsc_clk_uc(tsc_clock *c, const tsc_reads *r, uint64_t *u)
{
    uint64_t t, d;
    *u = r->uc();
    if (c->mode != TSC_CLK_UCLOCK || !c->hz)
        return 1;                   /* (no counter measured: uclock() alone, as ever) */
    t = r->tsc();
    d = t - c->uc_last_tsc;
    if (*u != c->uc_last || d >= 1ull << 63) {
        c->uc_last = *u, c->uc_last_tsc = t;
        return 1;
    }
    if (d < c->hz / TSC_UC_STILL)
        return 1;
    tsc_clk_tsc(c, r, c->hz, t, tsc_uc_us(*u) + c->uc_us + (uint32_t)tsc_to_us(d, c->mult_us),
                tsc_pit_to_ns(*u) + c->uc_ns + tsc_to_ns(d, c->mult_ns));
    c->name = TSC_NM_TSC;
    c->kept |= TSC_KEPT_STOPPED;
    c->tell = 1;
    return 0;
}

/* A change told (the reads' said), outside the lock: before a reading is taken, so that one the teller reads (a
 * reading inside said) is never after the one returned. */
MGA_INLINE void tsc_clk_told(tsc_clock *c, const tsc_reads *r)
{
    if (c->tell && r->said && !(r->busy && r->busy())) {
        c->tell = 0;
        r->said();
    }
}

/* What a reading leaves to the slow path: the watch's look; before the counter's measure, and after uclock() took
 * over, uclock's reading. */
MGA_INLINE uint32_t tsc_clk_slow_us(tsc_clock *c, const tsc_reads *r)
{
    uint64_t u;
    if (c->mode == TSC_CLK_TSC)
        tsc_clk_look(c, r);
    if (c->tell)
        tsc_clk_told(c, r);
    if (c->mode != TSC_CLK_TSC && tsc_clk_uc(c, r, &u))
        return tsc_uc_us(u) + c->uc_us;
    return c->base_us + (uint32_t)tsc_to_us(r->tsc() - c->base_tsc, c->mult_us);
}

MGA_INLINE uint64_t tsc_clk_slow_ns(tsc_clock *c, const tsc_reads *r)
{
    uint64_t u;
    if (c->mode == TSC_CLK_TSC)
        tsc_clk_look(c, r);
    if (c->tell)
        tsc_clk_told(c, r);
    if (c->mode != TSC_CLK_TSC && tsc_clk_uc(c, r, &u))
        return tsc_pit_to_ns(u) + c->uc_ns;
    return c->base_ns + tsc_to_ns(r->tsc() - c->base_tsc, c->mult_ns);
}

/* A whole reading, as the port's sys_time_us and sys_time_ns take it (they read the counter inline). */
MGA_INLINE uint32_t tsc_clk_us(tsc_clock *c, const tsc_reads *r)
{
    uint64_t d;
    if (c->mode == TSC_CLK_TSC && (d = r->tsc() - c->base_tsc) < c->span)
        return c->base_us + (uint32_t)tsc_to_us(d, c->mult_us);
    return tsc_clk_slow_us(c, r);
}

MGA_INLINE uint64_t tsc_clk_ns(tsc_clock *c, const tsc_reads *r)
{
    uint64_t d;
    if (c->mode == TSC_CLK_TSC && (d = r->tsc() - c->base_tsc) < c->span)
        return c->base_ns + tsc_to_ns(d, c->mult_ns);
    return tsc_clk_slow_ns(c, r);
}

#endif
