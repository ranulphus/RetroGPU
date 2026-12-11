/* sisflip.c - SISFLIP: when the SiS 6326 takes a new display start, and by which registers (docs/sis6326.md, SI1),
 * for someone watching the screen; SFLIP's way (tests/savage/sflip.c). Two 640x480 16-bit buffers, at 0 and at
 * 1 MB, flipped every frame; after each flip the buffer just hidden is cleared to black by the CPU, left so for
 * 8 ms, then filled with the phase's colour. If the chip shows a start from the next frame on, the screen shows one
 * steady colour; if it takes the start late (or not at all), black flashes or a frozen picture. Four phases of secs
 * each:
 *
 *   1 blue    the CRTC's start (CR0D/0C, SR27[3:0], in dwords: X.Org's), the retrace wait, then the start written
 *   2 green   the CRTC's start written, then the retrace wait
 *   3 red     the fast page flip (SR2F D4 on, SR30/31/32 latched at SR32: the data sheet's, used by no driver; its
 *             units taken as dwords), retrace then start
 *   4 white   the fast page flip, start then retrace
 *
 * In phases 3 and 4 a wrong unit shows as a picture that isn't the buffers (stripes, a shifted or doubled screen):
 * the watcher says what was seen. nofast leaves them out.
 *
 *   SISFLIP [secs=N] [nofast]          (8 seconds a phase by default)
 *
 * Writes: the layer's (SR05, SR0B, SR27, the 4F02 mode set), CR0C/0D/CR11 and SR27[3:0] for the start, SR2F D4 and
 * SR30-32 in phases 3-4; the CPU writes the frame buffer's first 1.6 MB. All put back (test "restore").
 * Lines: SISFLIP-WATCH (what to look for, before each phase), SISFLIP-PHASE (frames, retrace waits that timed out,
 * the average frame). */
#include "hx.h"
#include "sisrun.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480

static void fill(uint32_t off, int pitch, uint16_t c)
{
    int x, y;
    for (y = 0; y < H; y++) {
        volatile uint32_t *row = (volatile uint32_t *)(sis.fb + off + (uint32_t)y * (uint32_t)pitch);
        const uint32_t two = (uint32_t)c | (uint32_t)c << 16;
        for (x = 0; x < W / 2; x++)
            row[x] = two;
    }
}

static void phase(const char *name, int fast, int start_first, uint16_t colour, const uint32_t off[2], int pitch,
                  int secs)
{
    uint32_t t0, t;
    unsigned frames = 0, fails = 0;
    int shown = 0;
    sisrun_step("phase %s: %s, %s, %d s", name, fast ? "the fast page flip (SR2F D4, SR30-32)" : "the CRTC's start "
                "(CR0D/0C, SR27[3:0])", start_first ? "start then retrace" : "retrace then start", secs);
    hx_log("SISFLIP-WATCH %s: one steady %s screen = the start taken from the next frame; black flashes = taken late "
           "or torn; a frozen or wrong picture = not taken (or other units)", name, name);
    fill(off[0], pitch, colour);
    fill(off[1], pitch, colour);
    t0 = sys_time_us();
    for (;;) {
        const int next = !shown;
        if (sys_time_us() - t0 >= (uint32_t)secs * 1000000u)
            break;
        if (start_first) {
            fast ? sis_set_start_fast(off[next]) : sis_set_start(off[next]);
            if (sis_vsync_wait(50000) != 0)
                fails++;
        } else {
            if (sis_vsync_wait(50000) != 0)
                fails++;
            fast ? sis_set_start_fast(off[next]) : sis_set_start(off[next]);
        }
        shown = next;
        fill(off[!shown], pitch, 0);            /* (the buffer just hidden: black for 8 ms, then the colour) */
        t = sys_time_us();
        while (sys_time_us() - t < 8000u)
            ;
        fill(off[!shown], pitch, colour);
        frames++;
    }
    hx_log("SISFLIP-PHASE %s path=%s order=%s frames=%u retrace_timeouts=%u frame_us=%lu", name, fast ? "fast" : "crtc",
           start_first ? "start-then-retrace" : "retrace-then-start", frames, fails,
           frames ? (unsigned long)((sys_time_us() - t0) / frames) : 0ul);
}

int main(int argc, char **argv)
{
    sis_mode m;
    uint32_t off[2];
    int i, secs = 8, nofast = 0;
    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "secs=", 5)) secs = atoi(argv[i] + 5);
        else if (!strcmp(argv[i], "nofast")) nofast = 1;
    }
    sisrun_init(argv, "SISFLIP", "SISFLIP.TXT");
    sis_tq_wanted = 0;                          /* (no engine here: the CPU draws) */
    if (sisrun_open() < 0)
        return 1;
    if (sisrun_mode(W, H, 16, &m) < 0) {
        sisrun_close();
        return 1;
    }
    off[0] = 0, off[1] = 1u << 20;
    phase("blue", 0, 0, 0x001F, off, m.pitch_bytes, secs);
    phase("green", 0, 1, 0x07E0, off, m.pitch_bytes, secs);
    sis_set_start(0);
    if (!nofast) {
        phase("red", 1, 0, 0xF800, off, m.pitch_bytes, secs);
        phase("white", 1, 1, 0xFFFF, off, m.pitch_bytes, secs);
        sisrun_step("the fast page flip off (SR2F D4 as found), the CRTC's start 0");
        sis_fast_flip_off();
        sis_set_start(0);
    }
    hx_test("ran", 1, "the phases shown (the watcher says which flashed)");
    sisrun_close();
    return 0;
}
