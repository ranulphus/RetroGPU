/* sflip.c - SFLIP: when the S3 Savage4 takes a new display start, and by which registers (the Savage4 plan's S4-1),
 * for someone watching the screen; DFLIP's way (tests/radeon/dflip.c). Two 640x480 16-bit buffers, at 0 and at 1 MB,
 * flipped every frame; after each flip the buffer just hidden is cleared to black by the CPU, left so for 8 ms, then
 * filled with the phase's colour. If the chip shows a start from the next frame on, the screen shows one steady
 * colour; if it takes the start late (or not at all), black flashes or a frozen picture. Four phases of secs each:
 *
 *   1 blue    the CRTC's start (CR0D/0C/69, CR69 bit 7 clear), the retrace wait, then the start written
 *   2 green   the CRTC's start written, then the retrace wait
 *   3 red     the primary stream's (CR69 bit 7, MM81C0/81C4, X's way), retrace then start
 *   4 white   the primary stream's, start then retrace
 *
 *   SFLIP [secs=N]           (8 by default)
 *
 * Lines: SFLIP-PHASE (frames, retrace waits that timed out, the average frame). */
#include "hx.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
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
        volatile uint32_t *row = (volatile uint32_t *)(savage.fb + off + (uint32_t)y * (uint32_t)pitch);
        const uint32_t two = (uint32_t)c | (uint32_t)c << 16;
        for (x = 0; x < W / 2; x++)
            row[x] = two;
    }
}

static void phase(const char *name, int ps, int start_first, uint16_t colour, const uint32_t off[2], int pitch, int secs)
{
    uint32_t t0 = sys_time_us(), t;
    unsigned frames = 0, fails = 0;
    int shown = 0;
    fill(off[0], pitch, colour);
    fill(off[1], pitch, colour);
    for (;;) {
        const int next = !shown;
        if (sys_time_us() - t0 >= (uint32_t)secs * 1000000u)
            break;
        if (start_first) {
            ps ? savage_set_start_ps(off[next], pitch) : savage_set_start(off[next]);
            if (savage_vsync_wait(50000) != 0)
                fails++;
        } else {
            if (savage_vsync_wait(50000) != 0)
                fails++;
            ps ? savage_set_start_ps(off[next], pitch) : savage_set_start(off[next]);
        }
        shown = next;
        fill(off[!shown], pitch, 0);                /* (the buffer just hidden: black for 8 ms, then the colour) */
        t = sys_time_us();
        while (sys_time_us() - t < 8000u)
            ;
        fill(off[!shown], pitch, colour);
        frames++;
    }
    hx_log("SFLIP-PHASE %s path=%s order=%s frames=%u retrace_timeouts=%u frame_us=%lu", name, ps ? "stream" : "crtc",
           start_first ? "start-then-retrace" : "retrace-then-start", frames, fails,
           frames ? (unsigned long)((sys_time_us() - t0) / frames) : 0ul);
}

int main(int argc, char **argv)
{
    savage_mode m;
    uint32_t off[2];
    int i, secs = 8;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "secs=", 5)) secs = atoi(argv[i] + 5);
    hx_init(1, argv, "sflip");
    if (savage_find() != 0 || savage_map() != 0 || savage_find_mode(W, H, 16, &m) != 0 || savage_set_mode(&m) != 0) {
        hx_test("init", 0, "no Savage4 or no 640x480x16 mode");
        hx_done(1);
    }
    off[0] = 0, off[1] = 1u << 20;
    phase("blue", 0, 0, 0x001F, off, m.pitch_bytes, secs);
    phase("green", 0, 1, 0x07E0, off, m.pitch_bytes, secs);
    savage_set_start(0);
    phase("red", 1, 0, 0xF800, off, m.pitch_bytes, secs);
    phase("white", 1, 1, 0xFFFF, off, m.pitch_bytes, secs);
    savage_text_mode();
    savage_unmap();
    hx_test("ran", 1, "the phases shown (the watcher says which flashed)");
    hx_done(0);
}
