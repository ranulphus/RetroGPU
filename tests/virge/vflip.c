/* vflip.c - when the ViRGE/DX takes a new display start (docs/virge.md, V5's W1), for someone watching the screen.
 * Two 640x480 15-bit buffers are flipped every frame; after each flip the buffer just hidden is cleared to black,
 * left so for 8 ms, then filled with the phase's colour. If the chip shows a start from the next frame on, the
 * screen shows only finished frames: one steady colour. If it takes the start a frame late, the cleared buffer is
 * still on screen while it is black: black flashes.
 *
 *   VFLIP [secs=N]           each phase N seconds (8)
 *
 * Phase 1, blue: the retrace wait, then the start written (the Matrox order).
 * Phase 2, green: virge_flip, the swaps' own: the start written, then its latch waited for (the TNT2's order).
 * Phase 3, red: the start written and no wait at all, the hidden buffer cleared at once (a swap that returns before
 *   the start's latch, as Glide's interval 0 did: the next frame drawn into the buffer still on screen).
 * Phase 4, cyan: the swaps' flip, then at once the hidden buffer cleared black by the 2D engine and covered by the 3D
 *   engine's triangles (400, Gouraud, cyan), the engine synced as a swap does, flipped again: no hold. Steady cyan:
 *   the sync waits for the engine to finish; black or part-drawn flashes: a flip showed the buffer before it had.
 * Bench C's ViRGE/DX, watched by the owner 2026-12-15: blue flashed black (more blue than black), green steady.
 * Lines: VFLIP-PHASE (frames, retrace waits that timed out, the average frame in microseconds). */
#include "hx.h"
#include "virge/virge.h"
#include "mga/sys.h"
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480

static uint32_t zoff;                   /* (phase 4's Z buffer, unused: no depth test) */

/* Phase 4's frame: 20 x 10 cells of two triangles each over the whole buffer */
static void engine_draw(uint32_t at, int pitch)
{
    int cx, cy;
    virge_3d_target(at, pitch, 16, W, H, zoff, pitch);
    virge_3d_state(-1, 0);
    virge_3d_texture(NULL);
    virge_3d_blend(VIRGE_BLEND_NONE);
    virge_3d_fog(0, 0);
    for (cy = 0; cy < 10; cy++)
        for (cx = 0; cx < 20; cx++) {
            virge_vertex a, b, c, d;
            memset(&a, 0, sizeof a);
            a.g = a.b = a.a = 255.0f;
            b = c = d = a;
            a.x = (float)(cx * 32), a.y = (float)(cy * 48);
            b.x = a.x + 32.0f, b.y = a.y;
            c.x = a.x, c.y = a.y + 48.0f;
            d.x = b.x, d.y = c.y;
            virge_tri(&a, &b, &c);
            virge_tri(&b, &d, &c);
        }
}

static void phase(const char *name, int order, uint16_t colour, uint32_t off[2], int pitch, int secs)
{
    uint32_t t0 = sys_time_us(), t;
    unsigned frames = 0, fails = 0;
    int shown = 0;
    for (;;) {
        int hidden;
        t = sys_time_us();
        if (t - t0 >= (uint32_t)secs * 1000000u)
            break;
        virge_sync(500000);
        if (order == 2)                         /* (no wait: the latch comes while the buffer is cleared) */
            virge_set_start(off[!shown]);
        else if (order == 1 || order == 3) {    /* (the swaps' own flip: the start, then its latch) */
            if (virge_flip(off[!shown], 1) != 0)
                fails++;
        } else {
            if (virge_vsync_wait(50000) != 0)
                fails++;
            virge_set_start(off[!shown]);
        }
        shown = !shown;
        hidden = !shown;
        virge_set_target(off[hidden], pitch, 16);
        virge_set_clip(0, 0, W, H);
        virge_fill(0, 0, W, H, 0);
        if (order == 3) {                       /* (cleared, drawn by the 3D engine at once, synced at the loop's top) */
            engine_draw(off[hidden], pitch);
            frames++;
            continue;
        }
        /* The buffer just hidden: black, held 8 ms, then the phase's colour. */
        virge_sync(500000);
        t = sys_time_us();
        while (sys_time_us() - t < 8000u)
            ;
        virge_fill(0, 0, W, H, colour);
        frames++;
    }
    hx_log("VFLIP-PHASE %s order=%s frames=%u retrace_timeouts=%u frame_us=%lu", name,
           order == 3 ? "engine-no-hold" : order == 2 ? "start-no-wait" : order == 1 ? "start-then-retrace"
           : "retrace-then-start", frames, fails,
           frames ? (unsigned long)((sys_time_us() - t0) / frames) : 0ul);
}

int main(int argc, char **argv)
{
    virge_mode m;
    uint32_t off[2];
    int i, secs = 8;
    hx_init(1, argv, "vflip");                  /* (its own arguments only) */
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "secs=", 5))
            secs = atoi(argv[i] + 5);
    if (virge_find() < 0 || virge_map() < 0) {
        hx_test("map", 0, "no ViRGE/DX mapped");
        hx_done(1);
    }
    if (virge_find_mode(W, H, 15, &m) < 0 || virge_set_mode(&m) < 0) {
        hx_test("mode", 0, "no 640x480x15 mode");
        virge_unmap();
        hx_done(1);
    }
    off[0] = 0;
    off[1] = ((uint32_t)m.pitch_bytes * H + 4095u) & ~4095u;
    zoff = off[1] * 2;
    for (i = 0; i < 2; i++) {               /* both buffers start finished: the first phase's colour */
        virge_set_target(off[i], m.pitch_bytes, 16);
        virge_set_clip(0, 0, W, H);
        virge_fill(0, 0, W, H, 0x001F);
    }
    virge_sync(500000);
    virge_set_start(off[0]);
    phase("blue", 0, 0x001F, off, m.pitch_bytes, secs);       /* RGB555 blue */
    phase("green", 1, 0x03E0, off, m.pitch_bytes, secs);      /* RGB555 green */
    phase("red", 2, 0x7C00, off, m.pitch_bytes, secs);        /* RGB555 red */
    phase("cyan", 3, 0x03FF, off, m.pitch_bytes, secs);       /* (the 3D engine's cyan) */
    virge_text_mode();
    virge_unmap();
    hx_test("ran", 1, "the four phases shown");
    hx_done(0);
}
