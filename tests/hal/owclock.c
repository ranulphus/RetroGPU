/* owclock.c - the Open Watcom port's clock (hal/port/ow_dos4g.c: the TSC, or the PC's timer with the BIOS tick) read
 * as Glide's waits read it: OWCLOCK [S] [auto|pit|tsc|ticks|bios]
 *
 * Two parts of S seconds (2) each, from one BIOS tick's change to another's: the clock before sys_clock_start (the
 * timer's), then after it (the TSC's where there is one, measured as grGlideInit measures it; else the timer's
 * again), each read back to back:
 *   HX-STAT clock part=P source=S reads=N distinct=D back=B held=H min_step_us=A median_step_us=M max_step_us=X
 *           us=U ticks=T rate_ppm=R
 * min_step_us is the smallest step between two readings that differ (the clock's resolution as a wait sees it, its
 * reading's own cost included), median (255: that or more) and max of those steps; back the readings below the one before; held the
 * port's sys_time_backs (readings held over IRQ 0's lateness); rate_ppm how far the clock's time over the part is from
 * the BIOS tick's (54925.4 us a tick). Then sys_delay_us: 1 ms, 10 ms and 50 ms, each 20 times, against the clock.
 *   HX-TEST clock-P PASS|FAIL  (no reading back, the rate within 0.2% of the BIOS tick's)
 *   HX-TEST delay PASS|FAIL    (each delay at least its length, and under twice it with a millisecond besides; not
 *                              judged with clock=bios, whose 54.9 ms steps can't measure them)
 *   HX-TEST trap PASS|FAIL     (the catch the port tries RDTSC under at ring 3, on UD2: caught, the program on)
 * In 86Box the rate and the delays are the emulator's time, not a PC's: the steps and the order are the news. */
#include "hx.h"
#include "mga/sys.h"
#include <stdlib.h>
#include <string.h>

static uint32_t tick(void) { return *(volatile uint32_t *)0x46C; }
int ow_clock_trap_check(void);                  /* (hal/port/ow_dos4g.c: the catch RDTSC is tried under, on UD2) */

#define BUCKETS 256

static int part(int n, uint32_t ticks)
{
    static uint32_t hist[BUCKETS];
    uint32_t t0, t, us0, us, last, d, reads = 0, distinct = 0, back = 0, min_step = 0xFFFFFFFFu, max_step = 0;
    uint32_t held0 = sys_time_backs, khz, i, sum, median = 0;
    long ppm;
    char source[64];
    const char *name = sys_clock_name(&khz);
    for (i = 0; name[i] && i + 1 < sizeof source; i++)
        source[i] = name[i] == ' ' ? '_' : name[i];
    source[i] = 0;
    memset(hist, 0, sizeof hist);
    for (t0 = tick(); (t = tick()) == t0;)
        ;
    us0 = last = sys_time_us();
    t0 = t;
    do {
        us = sys_time_us();
        reads++;
        if ((int32_t)(us - last) < 0)
            back++;
        else if (us != last) {
            d = us - last;
            distinct++;
            if (d < min_step)
                min_step = d;
            if (d > max_step)
                max_step = d;
            hist[d < BUCKETS ? d : BUCKETS - 1]++;
        }
        last = us;
    } while ((t = tick()) - t0 < ticks);
    us = sys_time_us() - us0;                   /* (from one tick's change to another's: t - t0 ticks) */
    for (i = 0, sum = 0; i < BUCKETS && distinct; i++)
        if ((sum += hist[i]) * 2u >= distinct) {
            median = i;
            break;
        }
    ppm = (long)(((double)us - (double)(t - t0) * 54925.439) / ((double)(t - t0) * 54925.439) * 1e6);
    hx_stat("clock part=%d source=%s khz=%lu reads=%lu distinct=%lu back=%lu held=%lu min_step_us=%lu median_step_us=%lu"
            " max_step_us=%lu us=%lu ticks=%lu rate_ppm=%ld", n, source, (unsigned long)khz, (unsigned long)reads,
            (unsigned long)distinct, (unsigned long)back, (unsigned long)(sys_time_backs - held0),
            (unsigned long)(distinct ? min_step : 0), (unsigned long)median, (unsigned long)max_step,
            (unsigned long)us, (unsigned long)(t - t0), ppm);
    hx_test(n == 1 ? "clock-1" : "clock-2", back == 0 && ppm >= -2000 && ppm <= 2000,
            "%s: %lu of %lu readings back, %ld ppm from the BIOS tick, steps %lu-%lu us (median %lu)", name,
            (unsigned long)back, (unsigned long)reads, ppm, (unsigned long)(distinct ? min_step : 0),
            (unsigned long)max_step, (unsigned long)median);
    return back == 0;
}

static int delays(void)
{
    static const uint32_t lens[] = { 1000u, 10000u, 50000u };
    int ok = 1;
    unsigned i, k;
    for (i = 0; i < sizeof lens / sizeof lens[0]; i++) {
        uint32_t lo = 0xFFFFFFFFu, hi = 0, t0, d, k0 = tick();
        for (k = 0; k < 20; k++) {
            t0 = sys_time_us();
            sys_delay_us(lens[i]);
            d = sys_time_us() - t0;
            if (d < lo)
                lo = d;
            if (d > hi)
                hi = d;
        }
        hx_stat("delay us=%lu min=%lu max=%lu ticks=%lu", (unsigned long)lens[i], (unsigned long)lo, (unsigned long)hi,
                (unsigned long)(tick() - k0));
        ok &= lo >= lens[i] && hi < 2u * lens[i] + 1000u;
    }
    if (!strncmp(sys_clock_name(NULL), "bios", 4)) {
        hx_test("delay", 1, "not judged: the BIOS tick's clock (clock=bios) measures them to 54.9 ms");
        return 1;
    }
    hx_test("delay", ok, "sys_delay_us 1, 10, 50 ms by the clock");
    return ok;
}

int main(int argc, char **argv)
{
    uint32_t ticks = 2u * 182u / 10u;
    int i;
    hx_init(1, argv, "owclock");                /* (its own arguments only) */
    for (i = 1; i < argc; i++) {
        if (argv[i][0] >= '0' && argv[i][0] <= '9')
            ticks = (uint32_t)atoi(argv[i]) * 182u / 10u;
        else if (!strcmp(argv[i], "pit"))
            sys_clock_how = SYS_CLOCK_PIT;
        else if (!strcmp(argv[i], "tsc"))
            sys_clock_how = SYS_CLOCK_TSC;
        else if (!strcmp(argv[i], "ticks"))
            sys_clock_how = SYS_CLOCK_TICKS;
        else if (!strcmp(argv[i], "bios"))
            sys_clock_how = SYS_CLOCK_BIOS;
    }
    hx_log("OWCLOCK ring %d", sys_cpu_ring0() ? 0 : 3);
    {
        int r = ow_clock_trap_check();
        hx_test("trap", r == 1, "UD2 under the port's RDTSC catch: %d (1: caught and stepped over)", r);
    }
    part(1, ticks);
    sys_clock_start();                          /* (as Glide's grGlideInit) */
    part(2, ticks);
    delays();
    hx_done(hx_failures() ? HX_FAIL : HX_PASS);
    return 0;
}
