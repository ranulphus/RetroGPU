/* dtri3.c - DTRI3: the R300 family's first triangle (docs/radeon.md's R300 part, RX2; bench F's X550): one
 * Gouraud triangle, red, green and blue at its corners, by plain register writes (hal/src/radeon/r300tri.c: a
 * pass-through vertex program, the colour routed by the rasteriser, a one-instruction fragment program) into a
 * 640x480 32-bit screen the 2D engine cleared to black. Then the pixels read back: inside the triangle (a pixel
 * further than 1.5 from every edge) lit and outside dark (the same margin), the colour at the centroid and near
 * each corner within a tolerance of the exact interpolation.
 *
 *   DTRI3 [hold=SECS]           (hold: the picture left on the screen that long before text mode, for a watcher)
 *
 * Lines: DTRI3-STATUS (the engine before and after), DTRI3-COVER, DTRI3-COLOUR; HX-TEST mode, idle, cover,
 * colour. If the engine never goes idle: its status logged, an engine reset, text mode, FAIL. */
#include "hx.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "mga/sys.h"
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480

static float vx[3] = { 100.0f, 560.0f, 300.0f }, vy[3] = { 80.0f, 120.0f, 420.0f };
static const float col[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };

/* Twice the signed area of a, b, p: which side of the edge a-b the point p is on. */
static float edge(int a, int b, float px, float py)
{
    return (vx[b] - vx[a]) * (py - vy[a]) - (vy[b] - vy[a]) * (px - vx[a]);
}

static float elen(int a, int b)
{
    float dx = vx[b] - vx[a], dy = vy[b] - vy[a], l = dx * dx + dy * dy, s = l;
    int i;
    for (i = 0; i < 20; i++)                    /* (a square root without the library's: Newton's) */
        s = 0.5f * (s + l / s);
    return s;
}

static uint32_t px(int x, int y, int pitch) { return *(volatile uint32_t *)(radeon.fb + (uint32_t)y * pitch + x * 4u); }

/* The expected colour (0-255 each) at the point with barycentric weights l0, l1, l2. */
static int near_ok(uint32_t p, float l0, float l1, float l2, int tol, int *r, int *g, int *b)
{
    int er = (int)(255.0f * (l0 * col[0][0] + l1 * col[1][0] + l2 * col[2][0]) + 0.5f);
    int eg = (int)(255.0f * (l0 * col[0][1] + l1 * col[1][1] + l2 * col[2][1]) + 0.5f);
    int eb = (int)(255.0f * (l0 * col[0][2] + l1 * col[1][2] + l2 * col[2][2]) + 0.5f);
    *r = (int)((p >> 16) & 0xFF), *g = (int)((p >> 8) & 0xFF), *b = (int)(p & 0xFF);
    return abs(*r - er) <= tol && abs(*g - eg) <= tol && abs(*b - eb) <= tol;
}

int main(int argc, char **argv)
{
    radeon_mode m;
    float v[24], area, l[3];
    float zq = 0.5f;
    int i, x, y, hold = 0, pitch, inside = 0, lit = 0, outside = 0, stray = 0, ok_col = 1;
    uint32_t t0;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "hold=", 5))
            hold = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "z=", 2))
            zq = (float)atoi(argv[i] + 2) / 100.0f;      /* (z in hundredths: RX2's probe of where the colour comes from) */
    hx_init(1, argv, "dtri3");
    if (radeon_find() < 0 || !(radeon.flags & RADEON_R300) || radeon_map() < 0) {
        hx_test("map", 0, "no R300-family Radeon");
        hx_done(1);
    }
    /* Nothing is written to an engine that isn't idle: a 3D engine left waiting for vertex data (RX2's probe of a
     * vertex longer than VAP_VTX_SIZE, 2026-11-25) survived the soft reset, and the next run's first writes froze
     * bench F. */
    if ((radeon_rd(RADEON_RBBM_STATUS) & RADEON_RBBM_ACTIVE) ||
        (radeon_rd(RADEON_RBBM_STATUS) & RADEON_RBBM_FIFOCNT_MASK) < 64) {
        hx_log("DTRI3-STATUS busy at the start rbbm=%08lx: nothing written (the card wants a power cycle)",
               (unsigned long)radeon_rd(RADEON_RBBM_STATUS));
        hx_test("idle-before", 0, "the engine was busy before the test");
        hx_done(1);
    }
    if (radeon_find_mode(W, H, 32, &m) < 0 || radeon_set_mode(&m) < 0) {
        hx_test("mode", 0, "no %dx%dx32 mode", W, H);
        hx_done(1);
    }
    pitch = m.pitch_bytes;
    hx_test("mode", 1, "mode %03x, pitch %d", m.mode, pitch);
    radeon_set_target(0, pitch, 32);
    radeon_set_clip(0, 0, W, H);
    radeon_fill(0, 0, W, H, 0);
    radeon_sync(500000);
    hx_log("DTRI3-STATUS before rbbm=%08lx", (unsigned long)radeon_rd(RADEON_RBBM_STATUS));

    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    for (i = 0; i < 3; i++) {
        v[i * 8 + 0] = vx[i], v[i * 8 + 1] = vy[i], v[i * 8 + 2] = zq, v[i * 8 + 3] = 1.0f;
        v[i * 8 + 4] = col[i][0], v[i * 8 + 5] = col[i][1], v[i * 8 + 6] = col[i][2], v[i * 8 + 7] = 1.0f;
    }
    r300_tri0_draw(v, 3);
    t0 = sys_time_us();
    if (radeon_sync(1000000) < 0) {
        hx_log("DTRI3-STATUS hung rbbm=%08lx after %lu us", (unsigned long)radeon_rd(RADEON_RBBM_STATUS),
               (unsigned long)(sys_time_us() - t0));
        hx_test("idle", 0, "the engine never went idle");
        radeon_engine_reset();
        hx_log("DTRI3-STATUS after the reset rbbm=%08lx%s", (unsigned long)radeon_rd(RADEON_RBBM_STATUS),
               (radeon_rd(RADEON_RBBM_STATUS) & RADEON_RBBM_ACTIVE) ? ": STILL BUSY, the card wants a power cycle" : "");
        radeon_text_mode();
        hx_done(1);
    }
    hx_log("DTRI3-STATUS after rbbm=%08lx", (unsigned long)radeon_rd(RADEON_RBBM_STATUS));
    hx_test("idle", 1, "idle after the draw");

    area = edge(0, 1, vx[2], vy[2]);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            float cx = x + 0.5f, cy = y + 0.5f;
            float e0 = edge(1, 2, cx, cy) / area, e1 = edge(2, 0, cx, cy) / area, e2 = edge(0, 1, cx, cy) / area;
            float d0 = e0 * area / elen(1, 2), d1 = e1 * area / elen(2, 0), d2 = e2 * area / elen(0, 1);
            uint32_t p = px(x, y, pitch) & 0xFFFFFFu;
            if (d0 > 1.5f && d1 > 1.5f && d2 > 1.5f) {
                inside++;
                lit += p != 0;
            } else if (d0 < -1.5f || d1 < -1.5f || d2 < -1.5f) {
                outside++;
                stray += p != 0;
            }
        }
    hx_log("DTRI3-COVER inside=%d lit=%d outside=%d stray=%d", inside, lit, outside, stray);
    hx_test("cover", lit == inside && stray == 0, "%d of %d inside lit, %d of %d outside not dark", lit, inside, stray,
            outside);

    {
        /* the centroid, and a point 80% of the way to each corner */
        static const float w3[4][3] = { { 1.0f / 3, 1.0f / 3, 1.0f / 3 }, { 0.8f, 0.1f, 0.1f }, { 0.1f, 0.8f, 0.1f },
                                        { 0.1f, 0.1f, 0.8f } };
        for (i = 0; i < 4; i++) {
            int r, g, b, ok;
            float fx = w3[i][0] * vx[0] + w3[i][1] * vx[1] + w3[i][2] * vx[2];
            float fy = w3[i][0] * vy[0] + w3[i][1] * vy[1] + w3[i][2] * vy[2];
            l[0] = edge(1, 2, (float)(int)fx + 0.5f, (float)(int)fy + 0.5f) / area;
            l[1] = edge(2, 0, (float)(int)fx + 0.5f, (float)(int)fy + 0.5f) / area;
            l[2] = 1.0f - l[0] - l[1];
            ok = near_ok(px((int)fx, (int)fy, pitch), l[0], l[1], l[2], 6, &r, &g, &b);
            ok_col &= ok;
            hx_log("DTRI3-COLOUR at %d,%d got %d,%d,%d want %.0f,%.0f,%.0f %s", (int)fx, (int)fy, r, g, b,
                   255.0f * l[0], 255.0f * l[1], 255.0f * l[2], ok ? "ok" : "OFF");
        }
    }
    hx_test("colour", ok_col, ok_col ? "the centroid and the corners within 6" : "a colour off by more than 6");
    if (hold > 0)
        sys_delay_us((uint32_t)hold * 1000000u);
    radeon_text_mode();
    hx_done(0);
}
