/* stri0.c - STRI0: the S3 Savage4's first triangles (the Savage4 plan's S4-3, docs/savage.md), DTRI0's scenes and
 * reference (tests/radeon/dtri0.c): three overlapping Gouraud triangles at depths 0.5, 0.25 and 0.75 (LESS, written)
 * into a tiled 565 back buffer with a tiled 16-bit depth buffer, by the 3D engine through the BCI (the state Mesa
 * 7.11.2's savagestate.c gives a Savage4 context at start, as raw register words; DRAW_PRIM with the DRM's skip
 * flags: x, y, z, 1/w and the colour a vertex), then blitted to the linear screen and read back: coverage (pixel
 * centres at half pixels and at whole ones: which the chip uses), the colours at each pixel (the plane through the
 * vertices), and which triangle won. Vertices at sixteenths of a pixel that keep pixel centres off the edges.
 *
 *   STRI0
 *
 * HX-TEST lines: find, mode, bci, drawn, coverage, colour, depth. */
#include "hx.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define BACK (4u << 20)                 /* the tiled back buffer (2 KB aligned) */
#define ZBUF (6u << 20)                 /* the tiled depth buffer */

typedef struct { double x, y, z; double r, g, b; } V;

static const V tris[3][3] = {
    { { 100.1875, 100.3125, 0.5, 255, 0, 0 }, { 500.4375, 120.0625, 0.5, 0, 255, 0 }, { 300.5625, 400.6875, 0.5, 0, 0, 255 } },
    { { 200.3125, 150.1875, 0.25, 255, 255, 255 }, { 450.0625, 160.5625, 0.25, 255, 255, 255 }, { 320.6875, 350.4375, 0.25, 255, 255, 255 } },
    { { 150.5625, 300.0625, 0.75, 255, 255, 0 }, { 250.1875, 50.4375, 0.75, 255, 255, 0 }, { 400.3125, 380.5625, 0.75, 255, 255, 0 } },
};

static double edge(double ax, double ay, double bx, double by, double px, double py)
{
    return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
}

/* Whether (px, py) is inside triangle t (either winding), with its barycentrics. */
static int inside(const V *t, double px, double py, double l[3])
{
    double area = edge(t[0].x, t[0].y, t[1].x, t[1].y, t[2].x, t[2].y), e0, e1, e2;
    if (area == 0)
        return 0;
    e0 = edge(t[1].x, t[1].y, t[2].x, t[2].y, px, py) / area;
    e1 = edge(t[2].x, t[2].y, t[0].x, t[0].y, px, py) / area;
    e2 = edge(t[0].x, t[0].y, t[1].x, t[1].y, px, py) / area;
    l[0] = e0, l[1] = e1, l[2] = e2;
    return e0 >= 0 && e1 >= 0 && e2 >= 0;
}

static uint32_t argb_of(const V *v)
{
    return 0xFF000000u | (uint32_t)v->r << 16 | (uint32_t)v->g << 8 | (uint32_t)v->b;
}

static signed char *who;        /* the reference's winner per pixel (-1 none) */
static uint16_t *zref;

static void reference(double off)
{
    int x, y, k;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            who[y * W + x] = -1;
            zref[y * W + x] = 0xFFFF;
        }
    for (k = 0; k < 3; k++)
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++) {
                double l[3];
                uint16_t z;
                if (!inside(tris[k], x + off, y + off, l))
                    continue;
                z = (uint16_t)(tris[k][0].z * 65535.0);
                if (z < zref[y * W + x]) {
                    zref[y * W + x] = z;
                    who[y * W + x] = (signed char)k;
                }
            }
}

static uint32_t fbits(float f)
{
    union { float f; uint32_t u; } v;
    v.f = f;
    return v.u;
}

/* Mesa's Savage4 start state (savageDDInitState_s4), the units off, Gouraud, no dither; registers 0x1E-0x39 */
static void state(void)
{
    uint32_t p[2 + 28];
    int n = 0, k;
    p[n++] = SAVAGE_BCI_WAIT | SAVAGE_BCI_WAIT_3D | SAVAGE_BCI_WAIT_2D;
    p[n++] = SAVAGE_BCI_SET_REG(0x1E, 28);
    for (k = 0; k < 28; k++)
        p[n + k] = 0;
    p[n + 0x1E - 0x1E] = 1u << 4 | 1u << 26 | 1u << 27 | 1u << 30 | 1u << 31;   /* DrawLocalCtrl: src One, draw, z, flushes */
    p[n + 0x20 - 0x1E] = 0x0020F040u;                   /* TexCtrl0, 1: Mesa's disabled unit */
    p[n + 0x21 - 0x1E] = 0x0020F040u;
    p[n + 0x22 - 0x1E] = (16u << 20) | 2u;              /* TexAddr0, 1: a valid local address (Mesa) */
    p[n + 0x23 - 0x1E] = (16u << 20) | 2u;
    p[n + 0x24 - 0x1E] = 0x00850405u;                   /* TexBlendCtrl0: NoTexMap */
    p[n + 0x25 - 0x1E] = 0x00870407u;                   /* TexBlendCtrl1: NoTexMap1 */
    p[n + 0x27 - 0x1E] = 3u << 29;                      /* TexDescr: palSize 256, both units off */
    p[n + 0x31 - 0x1E] = 7u | 0xFFu << 4 | 0xFFu << 12; /* StencilCtrl: Always, masks 0xFF, off */
    p[n + 0x32 - 0x1E] = 1u | 1u << 5 | 1u << 31;       /* ZBufCtrl: Less, on, wToZEn (Mesa's) */
    p[n + 0x33 - 0x1E] = (ZBUF >> 11) | 10u << 25;      /* ZBufOffset: 2 KB units, 10 tiles wide, 16-bit */
    p[n + 0x34 - 0x1E] = 10u | 1u << 7 | (BACK >> 11) << 8;     /* DestCtrl: 10 tiles wide, Mesa's bit 7, 565 */
    p[n + 0x35 - 0x1E] = 1u << 11;                      /* DrawCtrl0: scissor from 0,0; dPerfAccelEn */
    p[n + 0x36 - 0x1E] = (W - 1u) | (H - 1u) << 12 | 1u << 26;  /* DrawCtrl1: scissor to 639,479; cull none */
    p[n + 0x37 - 0x1E] = 24u | 24u << 8;                /* ZWatermarks: Mesa's */
    p[n + 0x38 - 0x1E] = 15u << 24 | 1u << 30;          /* DestTexWatermarks: texRead 15, destFlush 1 */
    (void)savage_bci_out(p, n + 28);
}

int main(int argc, char **argv)
{
    savage_mode m;
    uint32_t coff = 0, p[3 + 3 * 5];
    int k, i, x, y, cov_half = 0, cov_whole = 0, worst = 0, wrong_winner = 0, drawn = 0, n;
    char where[96] = "";
    static int hist[256];
    int p999 = 0;
    (void)argc;
    hx_init(1, argv, "stri0");
    if (savage_find() != 0 || savage_map() != 0) {
        hx_test("find", 0, "no Savage4 mapped");
        hx_done(1);
    }
    hx_test("find", 1, "Savage4 rev %02x, %lu MB", savage.revision, (unsigned long)(savage.vram_bytes >> 20));
    if (savage_find_mode(W, H, 16, &m) != 0 || savage_set_mode(&m) != 0) {
        hx_test("mode", 0, "no 640x480x16 mode");
        hx_done(1);
    }
    hx_test("mode", 1, "mode %03x pitch %u", m.mode, m.pitch_bytes);
    if (savage_bci_init(1) != 0) {
        hx_test("bci", 0, "the BCI didn't start");
        savage_text_mode();
        hx_done(1);
    }
    savage_bci_gbd(0, m.pitch_bytes / 2, 16, SAVAGE_BD_TILE_NONE);
    memset((void *)(savage.fb + BACK), 0, 10u * 30u * 2048u);           /* (black, far: uniform, any layout) */
    memset((void *)(savage.fb + ZBUF), 0xFF, 10u * 30u * 2048u);
    state();
    for (k = 0; k < 3; k++) {
        n = 0;
        /* DRAW_PRIM: a list of 3, the specular and both units' coordinates skipped (the DRM's SKIP_C1 | ST0 | ST1) */
        p[n++] = 0x80000000u | 0u << 25 | 3u << 16 | 0xF8u;
        for (i = 0; i < 3; i++) {
            p[n++] = fbits((float)tris[k][i].x), p[n++] = fbits((float)tris[k][i].y), p[n++] = fbits((float)tris[k][i].z);
            p[n++] = fbits(1.0f);
            p[n++] = argb_of(&tris[k][i]);
        }
        (void)savage_bci_out(p, n);
    }
    k = savage_bci_idle_wait(2000000u) == 0;
    hx_test("drawn", k, k ? "the 3D engine went idle" : "the 3D engine never went idle");
    {   /* the tiled back to the linear screen (STILE's blit) */
        uint32_t b[10];
        const uint32_t bd = SAVAGE_BD_BPP(16) | SAVAGE_BD_BW_DISABLE;
        b[0] = SAVAGE_BCI_SET_REG(0xE4, 2), b[1] = BACK, b[2] = bd | SAVAGE_BD_TILE_16 | SAVAGE_BD_STRIDE(W);
        b[3] = SAVAGE_BCI_SET_REG(0xE2, 2), b[4] = coff, b[5] = bd | SAVAGE_BD_STRIDE(m.pitch_bytes / 2);
        b[6] = SAVAGE_BCI_RECT | 0x01000000u | 0x02000000u | 0x00000800u | 0x00000100u | (0xCCu << 16);
        b[7] = 0, b[8] = 0, b[9] = (uint32_t)H << 16 | (uint32_t)W;
        (void)savage_bci_out(b, 10);
        (void)savage_bci_idle_wait(500000u);
    }
    who = malloc(W * H);
    zref = malloc(W * H * 2);
    if (!who || !zref)
        hx_done(1);
    /* Coverage both ways; the colours and winners against the centres that match better. */
    for (k = 0; k < 2; k++) {
        int miss = 0;
        reference(k ? 0.0 : 0.5);
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++) {
                uint16_t p = *(volatile uint16_t *)(savage.fb + coff + (uint32_t)y * m.pitch_bytes + (uint32_t)x * 2);
                miss += (p != 0) != (who[y * W + x] >= 0);
            }
        if (k) cov_whole = miss; else cov_half = miss;
    }
    reference(cov_whole < cov_half ? 0.0 : 0.5);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            uint16_t p = *(volatile uint16_t *)(savage.fb + coff + (uint32_t)y * m.pitch_bytes + (uint32_t)x * 2);
            int w = who[y * W + x];
            double l[3], off = cov_whole < cov_half ? 0.0 : 0.5;
            int r = ((p >> 11) & 31) * 255 / 31, g = ((p >> 5) & 63) * 255 / 63, b = (p & 31) * 255 / 31, e;
            if (w < 0 || p == 0)
                continue;
            drawn++;
            inside(tris[w], x + off, y + off, l);
            e = abs(r - (int)(l[0] * tris[w][0].r + l[1] * tris[w][1].r + l[2] * tris[w][2].r));
            if (abs(g - (int)(l[0] * tris[w][0].g + l[1] * tris[w][1].g + l[2] * tris[w][2].g)) > e)
                e = abs(g - (int)(l[0] * tris[w][0].g + l[1] * tris[w][1].g + l[2] * tris[w][2].g));
            if (abs(b - (int)(l[0] * tris[w][0].b + l[1] * tris[w][1].b + l[2] * tris[w][2].b)) > e)
                e = abs(b - (int)(l[0] * tris[w][0].b + l[1] * tris[w][1].b + l[2] * tris[w][2].b));
            hist[e > 255 ? 255 : e]++;
            if (e > worst && e <= 40) {            /* (beyond 40: counted below, another triangle's or a pixel the
                                                    * P3's card's memory lost a byte of) */
                worst = e;
                sprintf(where, "at %d,%d (triangle %d): %04x", x, y, w, p);
            }
            if (e > 40) {
                if (wrong_winner < 8)
                    hx_log("STRI0-PIX %d,%d: %04x (r %d g %d b %d), the reference's triangle %d wants r %d g %d b %d", x, y,
                           p, r, g, b, w, (int)(l[0] * tris[w][0].r + l[1] * tris[w][1].r + l[2] * tris[w][2].r),
                           (int)(l[0] * tris[w][0].g + l[1] * tris[w][1].g + l[2] * tris[w][2].g),
                           (int)(l[0] * tris[w][0].b + l[1] * tris[w][1].b + l[2] * tris[w][2].b));
                wrong_winner++;
            }
        }
    hx_test("coverage", (cov_half < cov_whole ? cov_half : cov_whole) < 200,
            "pixels differing: %d with centres at halves, %d at wholes", cov_half, cov_whole);
    /* The colours by the error 999 pixels in 1,000 stay within (the P3's card loses a byte of a few pixels a frame,
     * at the same places run after run: those are beyond it, and listed). */
    {
        long seen = 0, sum = 0;
        int beyond = 0;
        for (i = 0; i < 256; i++) {
            if (seen * 1000 < (long)drawn * 999)
                p999 = i;
            seen += hist[i];
            sum += (long)hist[i] * i;
            if (i > 16)
                beyond += hist[i];
        }
        hx_test("colour", drawn > 0 && p999 <= 16, "999 in 1,000 within %d of 255, mean %ld.%02ld, %d beyond 16; worst "
                "under 40: %d %s (%d drawn)", p999, drawn ? sum / drawn : 0, drawn ? sum * 100 / drawn % 100 : 0, beyond,
                worst, where, drawn);
    }
    hx_test("depth", wrong_winner < 50, "%d pixels far from the reference's colour (another triangle's at an edge, or "
            "a byte the card's memory lost: STRI0-PIX)", wrong_winner);
    savage_text_mode();
    savage_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
