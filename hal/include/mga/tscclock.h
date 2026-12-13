/* tscclock.h - the CPU's time-stamp counter as a clock: the arithmetic, apart from the reads (the DJGPP port's
 * sys_time_us and sys_time_ns, hal/port/djgpp.c; tests/unit/test_tscclock.c).
 *
 * Why: DJGPP's uclock() latches and reads the PIT (OUT 43h, IN 40h twice). Under a virtual machine monitor each of
 * those traps: in GLOS's machines they were 85% of what a machine added to a DOS-GL game (ROSS's profile of Fifth
 * Wheel's FW1, 2026-12-13: 263k uclock() calls in 600 frames, 934k #GPs against 134k in the system VM). RDTSC is
 * read at any privilege without a trap (unless CR4.TSD is set: the port tries one first).
 *
 * Its rate is measured once, at the first reading, against the PIT through uclock(): three samples each taken just
 * after the BIOS tick (0x46C) has changed, so that uclock() can't be reading a tick behind (the PIT wrapped, IRQ 0 not
 * yet counted), two windows of a tick each (about 110 ms) whose rates must agree. After that the TSC alone, with a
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
