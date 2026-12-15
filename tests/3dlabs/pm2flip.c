/* pm2flip.c - PM2FLIP: when the 3Dlabs Permedia 2 takes a new display start, and by which path (docs/permedia2.md,
 * PM1), for someone watching the screen; SFLIP's way (tests/savage/sflip.c). Two 640x480 16-bit buffers, at 0 and
 * at 1 MB, flipped every frame; after each flip the buffer just hidden is cleared to black by the CPU, left so for
 * 8 ms, then filled with the phase's colour. If the chip shows the new start from the next frame on and the wait
 * catches that, the screen shows one steady colour; black flashes mean the old buffer was still on screen. Four
 * phases of secs seconds each:
 *
 *   1 blue    ScreenBase by the CPU, then BypassPending (VideoControl bit 7) waited out (TI: taken at the end of
 *             vertical blank)
 *   2 green   the next blank's start waited for (LineCount), ScreenBase written in it, BypassPending waited out
 *   3 red     SuspendUntilFrameBlank through the FIFO (its data taken as ScreenBase's 8-byte units), GPPending
 *             (bit 8) waited out
 *   4 white   ScreenBase by the CPU, the hidden buffer cleared at once: the control (black flashes expected)
 *
 *   PM2FLIP [secs=N]           (8 by default)
 *
 * Lines: PM2FLIP-PHASE (frames, waits that timed out, the average frame, how long pending stayed set: least,
 * average, most, and how often it was seen set at all). */
#include "pm2util.h"
#include <stdlib.h>

#define W 640
#define H 480

static void fill(uint32_t off, int pitch, uint16_t c)
{
    const uint32_t two = (uint32_t)c | (uint32_t)c << 16;
    int x, y;
    for (y = 0; y < H; y++) {
        volatile uint32_t *row = (volatile uint32_t *)(pm2.fb + off + (uint32_t)y * (uint32_t)pitch);
        for (x = 0; x < W / 2; x++)
            row[x] = two;
    }
}

enum { CPU_PENDING, CPU_IN_BLANK, QUEUED, CPU_NO_WAIT };

static void phase(const char *name, int how, uint16_t colour, const uint32_t off[2], int pitch, int secs)
{
    const uint32_t t0 = sys_time_us();
    uint32_t t, pmin = 0xFFFFFFFFu, pmax = 0, psum = 0;
    unsigned frames = 0, fails = 0, seen = 0;
    int shown = 0;
    say("PM2FLIP-STEP %s", name);
    fill(off[0], pitch, colour);
    fill(off[1], pitch, colour);
    while (sys_time_us() - t0 < (uint32_t)secs * 1000000u && !pm2_dead) {
        const int next = !shown;
        uint32_t ts;
        int pend = 0, (*pending)(void) = how == QUEUED ? pm2_queued_pending : pm2_start_pending;
        if (how == CPU_IN_BLANK && pm2_vsync_wait(50000u) != 0)
            fails++;
        if (how == QUEUED)
            (void)pm2_queue_start(off[next]);
        else
            (void)pm2_set_start(off[next]);
        ts = sys_time_us();
        if (how != CPU_NO_WAIT) {
            while ((pend = pending()) != 0 && sys_time_us() - ts < 50000u)
                ;
            t = sys_time_us() - ts;
            if (pend)
                fails++;
            if (t > 2u) {
                seen++;
                if (t < pmin) pmin = t;
                if (t > pmax) pmax = t;
                psum += t;
            }
        }
        shown = next;
        fill(off[!shown], pitch, 0);            /* (the buffer just hidden: black for 8 ms, then the colour) */
        t = sys_time_us();
        while (sys_time_us() - t < 8000u)
            ;
        fill(off[!shown], pitch, colour);
        frames++;
    }
    say("PM2FLIP-PHASE %s path=%s frames=%u timeouts=%u frame_us=%lu pending_us least=%lu average=%lu most=%lu "
        "seen=%u", name, how == QUEUED ? "SuspendUntilFrameBlank" : how == CPU_NO_WAIT ? "ScreenBase, no wait"
        : how == CPU_IN_BLANK ? "ScreenBase in the blank" : "ScreenBase", frames, fails,
        frames ? (unsigned long)((sys_time_us() - t0) / frames) : 0ul, seen ? (unsigned long)pmin : 0ul,
        seen ? (unsigned long)(psum / seen) : 0ul, (unsigned long)pmax, seen);
}

int main(int argc, char **argv)
{
    const struct pm2_mode *m;
    uint32_t off[2];
    int i, secs = 8;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "secs=", 5)) secs = atoi(argv[i] + 5);
    hx_init(1, argv, "pm2flip");
    if (pm2u_start("PM2FLIP") < 0)
        finish(1);
    say("PM2FLIP-STEP mode 640x480x16");
    if (pm2_set_mode(W, H, 16) != 0 || !(m = pm2_current())) {
        check("init", 0, "no 640x480x16 mode");
        pm2u_end(1);
        finish(1);
    }
    off[0] = 0, off[1] = 1u << 20;
    phase("blue", CPU_PENDING, 0x001F, off, (int)m->pitch_bytes, secs);
    phase("green", CPU_IN_BLANK, 0x07E0, off, (int)m->pitch_bytes, secs);
    phase("red", QUEUED, 0xF800, off, (int)m->pitch_bytes, secs);
    phase("white", CPU_NO_WAIT, 0xFFFF, off, (int)m->pitch_bytes, secs);
    (void)pm2_set_start(0);
    (void)pm2_sync(1000000u);
    check("ran", !pm2_dead, "the phases shown (the watcher says which flashed)%s", pm2_dead ? "; the engine died" : "");
    pm2u_end(1);
    finish(0);
    return 0;
}
