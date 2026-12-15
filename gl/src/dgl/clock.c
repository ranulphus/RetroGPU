/* clock.c - DOS-GL's clock for programs (v1.11, dosgl.h: dglTimeNS, dglClockSource) and its DGL-CLOCK line.
 *
 * The clock is the HAL's (hal/port/djgpp.c, mga/tscclock.h): the CPU's time-stamp counter where there is one, its
 * rate measured when DOS-GL starts it (dgl_clock_start: against the PIT, or by the BIOS tick where the PIT jitters: a
 * GLOS machine); uclock() before that and otherwise. SDL's DOS timer reads it for SDL_GetTicks and its waits
 * (gl/tools/sdl/patches/0017), so that neither reads the PIT, whose ports trap in a GLOS machine, once DOS-GL started.
 *
 * This file is the archive's last member (gl/Makefile, DGL_LAST), after the HAL's port, and its code and strings are
 * in sections of their own (DJGPP's strings are .text's otherwise): with the clock's, they go after all the drawing
 * code, which keeps the addresses it had (a game moved 1-3% with its code's addresses alone: gl/docs/dx7.md). */
#include "dgl.h"
#include "mga/sys.h"
#include "mga/tscclock.h"
#include <glos/api.h>
#include <stddef.h>

/* The HAL's port asks GLOS's SYS STAT whether the program runs in a machine (the tick route at once there) with its
 * own copy of GLOS's numbers (mga/tscclock.h: the HAL has no GLOS header): checked here against GLOS's own. */
_Static_assert(TSC_GLOS_SYS_STAT == GLOS_SYS_STAT && TSC_GLOS_STAT_SYSTEM == GLOS_STAT_SYSTEM, "GLOS's SYS STAT");
#if GLOS_MINOR >= 22
_Static_assert(TSC_GLOS_MACHINE_AT == offsetof(struct glos_sys_system, machine), "glos_sys_system's machine");
#endif

#define CLOCK_TEXT __attribute__((section(".text.clock")))
static const char clock_fmt[] __attribute__((section(".text.clockro"))) = "DGL-CLOCK %s %lu.%03lu MHz";

CLOCK_TEXT unsigned long long dglTimeNS(void)
{
    return sys_time_ns();
}

CLOCK_TEXT const char *dglClockSource(unsigned long *khz)
{
    uint32_t k;
    const char *s = sys_clock_name(&k);
    if (khz)
        *khz = k;
    return s;
}

/* GLOS's GPU lock in use: the program has the engine and isn't quiet (rg/device.h's rg_lock), so GLOS, wanting it,
 * waits for the program, and kills it after 500 ms (its GPU watchdog). The clock never measures then (sys.h). */
CLOCK_TEXT static int clock_busy(void)
{
    return rg_lock.on && rg_lock.quiet && !*rg_lock.quiet;
}

/* At dglEnumModes and dglInit (dgl_glos_want, their first step), before a GLOS window or a device takes the lock: the
 * counter's rate measured (110 ms to 2.4 s; once a run), here and never at a reading such as the window's first engine
 * wait inside the lock (a saver's preview, STARS.SCR /P, was killed by GLOS's watchdog: 2026-12-14). Readings before
 * (SDL's timer from SDL_Init) are uclock()'s, and the counter's clock goes on from them. A change mid-run (the port's
 * watch: measured again, kept, or the counter taken back from a uclock() that stopped) logs the DGL-CLOCK line again,
 * with or without DGL_STATS. */
CLOCK_TEXT void dgl_clock_start(void)
{
    sys_clock_busy = clock_busy;
    sys_clock_changed = dgl_log_clock;
    sys_clock_start();
}

CLOCK_TEXT void dgl_log_clock(void)
{
    uint32_t k;
    const char *s = sys_clock_name(&k);
    DGL_ERR(clock_fmt, s, (unsigned long)(k / 1000u), (unsigned long)(k % 1000u));
}
