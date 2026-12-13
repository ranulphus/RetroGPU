/* clock.c - DOS-GL's clock for programs (v1.11, dosgl.h: dglTimeNS, dglClockSource) and its DGL-CLOCK line.
 *
 * The clock is the HAL's (hal/port/djgpp.c, mga/tscclock.h): the CPU's time-stamp counter where there is one, its
 * rate measured at the first reading (against the PIT, or by the BIOS tick where the PIT jitters: a GLOS machine);
 * uclock() otherwise. SDL's DOS timer reads it for SDL_GetTicks and its waits (gl/tools/sdl/patches/0017), so that
 * neither reads the PIT, whose ports trap in a GLOS machine.
 *
 * This file is the archive's last member (gl/Makefile, DGL_LAST), after the HAL's port, and its code and strings are
 * in sections of their own (DJGPP's strings are .text's otherwise): with the clock's, they go after all the drawing
 * code, which keeps the addresses it had (a game moved 1-3% with its code's addresses alone: gl/docs/dx7.md). */
#include "dgl.h"
#include "mga/sys.h"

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

CLOCK_TEXT void dgl_log_clock(void)
{
    uint32_t k;
    const char *s = sys_clock_name(&k);
    DGL_ERR(clock_fmt, s, (unsigned long)(k / 1000u), (unsigned long)(k % 1000u));
}
