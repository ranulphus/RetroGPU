/* clockmon.c - the DJGPP port's clock never goes back, and keeps time (CLOCKMON [S]).
 *
 * uclock() reads a tick (54.9 ms) behind when the PIT has wrapped but IRQ 0
 * hasn't yet counted it at 0x46C: 3 to 5 times a minute of tight reading in
 * 86Box, and a HAL wait's (uint32_t)(now - start) then reads as 71 minutes.
 * The port's clock is the CPU's time-stamp counter where there is one (its
 * rate measured at sys_clock_start, against the PIT or by the BIOS tick:
 * mga/tscclock.h; DGL_CLOCK=ticks takes the second), else
 * uclock() held over those steps. S seconds (60) by the BIOS tick of raw
 * uclock(), then S of sys_time_us() and sys_time_ns(), each read alone as a
 * wait reads it, from one tick's change to another's:
 *   HX-STAT clock uclock_reads=N uclock_backs=K reads=N backs=M ns_backs=M held=C source=tsc khz=F rate_ppm=R
 *   HX-TEST clock PASS|FAIL   (neither clock below its last reading; the
 *                              clock's seconds the BIOS tick's to 0.2%)
 * held is the port's sys_time_backs: the steps back it held uclock() over.
 * source is sys_clock_name's (spaces as _), khz its rate. rate_ppm: how far
 * the clock's time over the second minute is from the BIOS tick's. A line
 * every 10 s keeps the run from looking idle (86Box on a busy host runs the
 * second part at half speed: 20 s of it took more than Loop A's 40 s). */
#include "hx.h"
#include "mga/sys.h"
#include <go32.h>
#include <stdlib.h>
#include <sys/farptr.h>
#include <time.h>

static unsigned long tick(void) { return _farpeekl(_dos_ds, 0x46C); }

int main(int argc, char **argv)
{
    unsigned long t0, t, said, ticks, raw_reads = 0, raw_backs = 0, reads = 0, backs = 0, ns_backs = 0;
    uclock_t raw, raw_last;
    uint32_t us, us_last, us0, khz;
    uint64_t ns, ns_last;
    long ppm;
    char source[48];
    const char *name;
    unsigned i;
    ticks = (argc > 1 ? atoi(argv[1]) : 60) * 182UL / 10;
    hx_init(1, argv, "clockmon");               /* (S is ours, not the shim's) */
    raw_last = uclock();
    t0 = said = tick();
    do {
        raw = uclock();
        if (raw < raw_last)
            raw_backs++;
        raw_last = raw;
        raw_reads++;
        if ((t = tick()) - said >= 182) {
            hx_log("CLOCKMON uclock %lu s, %lu back", (t - t0) * 10 / 182, raw_backs);
            said = t;
        }
    } while (t - t0 < ticks);
    sys_clock_start();                          /* (the TSC's rate measured, as DOS-GL's init does) */
    us_last = sys_time_us();
    ns_last = sys_time_ns();
    name = sys_clock_name(&khz);
    for (i = 0; name[i] && i + 1 < sizeof source; i++)
        source[i] = name[i] == ' ' ? '_' : name[i];
    source[i] = 0;
    hx_log("CLOCKMON clock %s, %lu kHz", name, (unsigned long)khz);
    for (t0 = tick(); (t = tick()) == t0;)
        ;
    us0 = us_last = sys_time_us();
    t0 = said = t;
    do {
        us = sys_time_us();
        if ((int32_t)(us - us_last) < 0)
            backs++;
        us_last = us;
        ns = sys_time_ns();
        if (ns < ns_last)
            ns_backs++;
        ns_last = ns;
        reads++;
        if ((t = tick()) - said >= 182) {
            hx_log("CLOCKMON sys_time_us %lu s, %lu back", (t - t0) * 10 / 182, backs);
            said = t;
        }
    } while (t - t0 < ticks);
    us = sys_time_us() - us0;                   /* (from one tick's change to another's: t - t0 ticks) */
    ppm = (long)(((double)us - (double)(t - t0) * 54925.439) / ((double)(t - t0) * 54925.439) * 1e6);
    hx_stat("clock uclock_reads=%lu uclock_backs=%lu reads=%lu backs=%lu ns_backs=%lu held=%lu source=%s khz=%lu "
            "rate_ppm=%ld", raw_reads, raw_backs, reads, backs, ns_backs, (unsigned long)sys_time_backs, source,
            (unsigned long)khz, ppm);
    hx_test("clock", backs == 0 && ns_backs == 0 && ppm >= -2000 && ppm <= 2000,
            "%lu of %lu readings went back, %lu in ns (uclock alone: %lu of %lu); %s %ld ppm from the BIOS tick",
            backs, reads, ns_backs, raw_backs, raw_reads, name, ppm);
    hx_done(hx_failures() ? HX_FAIL : HX_PASS);
}
