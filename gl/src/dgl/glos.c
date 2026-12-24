/* glos.c - DOS-GL in a window on a GLOS desktop, by GLOS's API 2.0 (GLOS PRD §9.7, §10.3; GLOS
 * docs/milestones-m8.md step D): GL's side. The window, its memory and GLOS's GPU lock are the
 * device's (rg_device's window_ok, window_modes and open_glos: the Matrox one is
 * hal/src/rg/mga_glos.c; gl/docs/b1.md).
 *
 * When the program runs under GLOS and GLOS says a device's GL can have a window there, dglInit
 * opens one of the context's size instead of setting a video mode. Without GLOS, without such a
 * device, or with DGL_FULLSCREEN set, the program takes the screen as it always has (under
 * GLOS, as a session). */
#include "dgl.h"
#include <stdlib.h>
#include <string.h>

/* GLOS N6g.5 (2026-12-08, ROSS): every DOS program runs in a native machine by default, but a DOS-GL program keeps
 * its GLWIN window in the system VM while GLOS's desktop is up. The shell tells one before it starts it by this
 * mark in the EXE's .data, as GLOS's apps carry "GLOS-APP" (libglos's __glos_app_mark): "GLOS-GLW", NUL, version 1.
 * In .data (not const: DJGPP puts read-only data in .text), kept by `used`; this file is linked into every program
 * (dglInit asks dgl_glos_want). */
__attribute__((used)) char __dgl_glwin_mark[16] = { 'G', 'L', 'O', 'S', '-', 'G', 'L', 'W', 0, 1 };

/* libGL's cold region at its fixed size (gl/docs/layout.md): the pad tools/coldpad.py writes (build/gen/coldpad.s, the
 * archive's last member), linked by this word wherever this file is, as dglInit is. Its anchors link every object
 * with cold code or data, so libGL's part of each cold run is its cap in every such program, and a change in the cold
 * code or data moves no hot code, .data, .bss, stack or heap. The word is in the cold data; it is here, in gl/src, not
 * the HAL, as GLOS's kernel builds HAL files and has no pad. */
#if defined(MGA_DJGPP) && defined(__GNUC__)
extern const char dgl_cold_pad[];
__attribute__((used)) static const char *const cold_pad_ MGA_COLD_DATA = dgl_cold_pad;
#endif

/* (Its environment variable's name beside the clock's strings, after the code: DJGPP's strings are .text's, and
   this file's .text keeps its size with the clock's call below, so the code after it keeps its addresses.) */
static const char fullscreen_env[] __attribute__((section(".text.clockro"))) = "DGL_FULLSCREEN";

int dgl_glos_want(void)
{
    const char *e = getenv(fullscreen_env);
    dgl_clock_start();                  /* (dglEnumModes' and dglInit's first step: the clock measured before any
                                           window's GPU lock, clock.c) */
    if (e && *e && *e != '0')
        return 0;
    return rg_window_device() != NULL;
}

/* The sizes a window can have: the device's (those that fit in the desktop's work area). */
int dgl_glos_modes(DGLMode *out, int max)
{
    const rg_device *d = rg_window_device();
    rg_mode m[16];
    int n, i;
    if (!d)
        return 0;
    n = d->window_modes(m, 16);
    for (i = 0; i < n && i < 16 && out && i < max; i++)
        dgl_mode_out(&out[i], &m[i]);
    return n;
}

unsigned int dglGetGlosWindow(void) { return dgl_ctx.window; }   /* (0 full-screen: no window was opened) */

/* The full-screen device for an open that wants the screen (W5 step 8; RetroGPU's docs/glwin-w5.md): dgl_pick_device's,
 * and when that choice stopped on a Permedia 2 with its VGA off under GLOS (whose desktop draws in its own modes with
 * the VGA off: a program started full screen from it, a glw=1 session, has no take yet), once more after GLOS was
 * asked for the screen (rg_pm2_glos_screen: INT 10h 0003h, which GLOS takes for the session; never without GLOS,
 * where that call is the hang), the choice's stop forgotten; GLOS not switching stops it for good with that reason,
 * so GLOS is asked once (rg_choose_final). Only the opens that want the screen call it: dglInit's after the window
 * path, and dglEnumModes' when no window is wanted (dgl_glos_want 0: DGL_FULLSCREEN, or no window device; dglInit's
 * choice too). Never dglGetDeviceInfo's: a windowed program asking before its dglInit would be taken full screen.
 * Cold (run once); its callers' code as it was, the same call to another function. */
MGA_COLD_ONCE const rg_device *dgl_glos_screen(void)
{
    const rg_device *d = dgl_pick_device();
    int r;
    if (d || rg_choose_final())
        return d;
    r = rg_pm2_glos_screen();
    if (r < 0)
        rg_choose_stop();                       /* (GLOS's reason, every later choice's) */
    if (r <= 0)
        return NULL;
    rg_choose_reset();
    return dgl_pick_device();
}
