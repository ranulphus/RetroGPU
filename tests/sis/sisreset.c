/* sisreset.c - SISRESET: the SiS 6326's 2D engine found stuck, brought back without a power cycle if any of the
 * layer's steps can (docs/sis6326.md, "The stuck engine"; hal/src/sis6326/recover.c). The P3 (df75fa1) found 8284
 * D31 ("Enhanced Color Expansion Busy") set in every program straight after its mode set, before any command of
 * its own, the other busy bits clear.
 *
 *   SISRESET [bpp=16|15|8] [read]      read: the state only, nothing tried
 *
 * Steps (SISRESET-STEP lines): the engine's registers (82AA, 8280, 8284, TSTATUS) and SR00, SR0B, SR27, SR39 as
 * found; a VBE mode set (640x480, the Turbo Queue left off: its switch waits on the engine); the state again; then
 * recover.c's steps in turn, safest first, each logged with the registers before and after, stopping at the first
 * after which the engine reads idle (82AB D6 clear and 8284 D31 clear, twice running). Then everything back as found
 * and text mode (HX-TEST restore). HX-TEST recovered: PASS when the engine was idle already or a step brought it
 * back (the step named), FAIL when none did (a power cycle is the owner's). Writes: SR05's unlock, the windows the
 * layer opens, the mode set, and only the steps that run (each named in its line before it runs). */
#include "hx.h"
#include "sisrun.h"
#include "sis6326/regs_sis6326.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void state_line(const char *when)
{
    sis_engine_state s;
    sis_engine_read(&s);
    hx_log("SISRESET-STATE %s: 82AA=%04x 8280=%08lx 8284=%08lx TSTATUS=%08lx (%s); sr00=%02x sr0b=%02x sr27=%02x "
           "sr39=%02x", when, s.cmd, (unsigned long)s.src, (unsigned long)s.dst, (unsigned long)s.tstatus,
           s.idle ? "idle" : "busy", sis_sr_read(0x00), sis_sr_read(SIS_SR_MISC1), sis_sr_read(SIS_SR_ENGINE),
           sis_sr_read(SIS_SR_3D));
}

static void step_line(int n, const sis_engine_state *b, const sis_engine_state *a, int idle)
{
    hx_log("SISRESET-STEP %d %s: before 82AA=%04x 8280=%08lx 8284=%08lx TSTATUS=%08lx; after 82AA=%04x 8280=%08lx "
           "8284=%08lx TSTATUS=%08lx: %s", n, sis_recover_steps[n], b->cmd, (unsigned long)b->src,
           (unsigned long)b->dst, (unsigned long)b->tstatus, a->cmd, (unsigned long)a->src, (unsigned long)a->dst,
           (unsigned long)a->tstatus, idle ? "IDLE" : "still busy");
    if (n < SIS_RECOVER_STEPS && !idle)
        sisrun_step("recovery step %d: %s", n + 1, sis_recover_steps[n + 1]);
}

int main(int argc, char **argv)
{
    sis_mode m;
    int i, bpp = 16, read_only = 0, n;
    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "bpp=", 4)) bpp = atoi(argv[i] + 4);
        else if (!strcmp(argv[i], "read")) read_only = 1;
    }
    sisrun_init(argv, "SISRESET", "SISRESET.TXT");
    hx_log("SISRESET-ARGS bpp=%d%s", bpp, read_only ? " read" : "");
    sis_auto_recover = 0;                   /* (the steps here, logged one by one) */
    sis_tq_wanted = 0;                      /* (its switch waits on the engine) */
    if (sisrun_open() < 0)
        return 1;
    if (sisrun_mode(640, 480, bpp, &m) < 0) {
        sisrun_close();
        return 1;
    }
    state_line("after the mode set");
    if (sis_engine_settled(200000)) {
        hx_test("recovered", 1, "the engine reads idle: nothing to do");
        sisrun_close();
        return 0;
    }
    if (read_only) {
        hx_test("recovered", 0, "the engine reads busy (read only: no step tried)");
        sisrun_close();
        return 0;
    }
    sisrun_step("recovery step 1: %s", sis_recover_steps[1]);
    n = sis_recover(step_line);
    state_line("after the steps");
    if (n > 0)
        hx_test("recovered", 1, "by step %d, %s", n, sis_recover_steps[n]);
    else if (n == 0)
        hx_test("recovered", 1, "idle by itself");
    else
        hx_test("recovered", 0, "no step brought it back: the PC needs a power cycle (the owner's)");
    sisrun_close();
    return 0;
}
