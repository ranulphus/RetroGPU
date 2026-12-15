/* drk2.c - DRK2: Rankine's per-fragment state on the NV34 and perspective (docs/nv30.md, the FX plan's FX3). DRK0's
 * set-up on a 640x480x32 screen with Z24S8, then:
 *
 * - depth: three overlapping flat rectangles at z 0.6 (red), 0.3 (green), 0.45 (blue), LEQUAL with writes: every
 *   fourth pixel's winner the nearest, and the depth buffer's value where red stands alone;
 * - stencil: a rectangle written as stencil 1 (ALWAYS, REPLACE, the colour masked off), then a whole-screen green
 *   quad under EQUAL 1: green in the rectangle only;
 * - blending: green at alpha 0.5 over red, SRC_ALPHA and ONE_MINUS_SRC_ALPHA: about 127, 128, 0;
 * - the alpha test: a rectangle whose alpha goes 0 to 1 left to right, GREATER 128: drawn from about x 302;
 * - the colour mask and clears: white cleared under a green-only mask over black (whether the mask holds there);
 * - perspective: a textured trapezoid (the floor: its far edge's w 4, its near edge's 1; the texture's rows coded in
 *   red) sent with 1/w as the position's fourth component, then with w: which one maps rows with perspective.
 *
 *   DRK2
 *
 * HX-TEST lines: map, mode, accel, rankine, depth, zvalue, stencil, blend, alpha-test, clear-mask, persp-rhw,
 * persp-w (the last two: which of them matches perspective, said; one of them should). */
#include "hx.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include "nvidia/tnt2.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define GL_NEVER 0x200
#define GL_EQUAL 0x202
#define GL_LEQUAL 0x203
#define GL_GREATER 0x204
#define GL_ALWAYS 0x207
#define GL_KEEP 0x1E00
#define GL_REPLACE 0x1E01
#define GL_SRC_ALPHA 0x302
#define GL_ONE_MINUS_SRC_ALPHA 0x303

static int pitch_px;
static uint32_t zoff, fp_col, fp_tex, texoff;
static volatile uint32_t *fb;

static const uint32_t vp2[8] = { 0x001f38d8, 0x0080001b, 0x0836106c, 0x2000f800,
                                 0x001f38d8, 0x0080021b, 0x0836106c, 0x2000f80d };
static const uint32_t vp3[12] = { 0x001f38d8, 0x0080001b, 0x0836106c, 0x2000f800,
                                  0x001f38d8, 0x0080021b, 0x0836106c, 0x2000f80c,
                                  0x001f38d8, 0x0080041b, 0x0836106c, 0x2000f821 };

/* The NV40's (docs/nv40.md C4): Mesa's Curie MOV words, outputs HPOS 0, COL0 1, TEX0 7; and the inputs and outputs */
static const uint32_t vp40[12] = { 0x401f9c6c, 0x0040000d, 0x8106c083, 0x6041ff80,
                                   0x401f9c6c, 0x0040010d, 0x8106c083, 0x6041ff84,
                                   0x401f9c6c, 0x0040020d, 0x8106c083, 0x6041ff9d };
static const uint32_t vp40_2[8] = { 0x401f9c6c, 0x0040000d, 0x8106c083, 0x6041ff80,
                                    0x401f9c6c, 0x0040010d, 0x8106c083, 0x6041ff85 };

static void load_vp(int n, const uint32_t *nv30_words)
{
    if (tnt2.arch == 40) {
        tnt2_rankine_vprog(n == 3 ? vp40 : vp40_2, n, 0x103);
        tnt2_curie_vp_io(n == 3 ? 0x7u : 0x3u, n == 3 ? 0x4001u : 0x1u);
    } else
        tnt2_rankine_vprog(nv30_words, n, 0x103);
}
static const uint32_t prog_col[8] = { 0x01003e81, 0x1c9dc801, 0x0001c801, 0x0001c801, 0x00000001, 0, 0, 0 };
static const uint32_t prog_tex[12] = { 0x17009e02, 0x1c9dc801, 0x0001c801, 0x0001c801,
                                       0x01001e81, 0x1c9dc804, 0x0001c801, 0x0001c801, 0x00000001, 0, 0, 0 };

static int trap_ok(const char *name)
{
    uint32_t a, d, i = tnt2_3d_trap(&a, &d);
    if (i)
        hx_test(name, 0, "PGRAPH_INTR %08lx: trapped %08lx (subchannel %lu, method %03lx), data %08lx",
                (unsigned long)i, (unsigned long)a, (unsigned long)((a >> 16) & 7), (unsigned long)(a & 0x1FFC),
                (unsigned long)d);
    return i == 0;
}

static int done(const char *name)
{
    if (tnt2_sync(1000000) != 0 || !trap_ok(name)) {
        hx_test(name, 0, "the engine didn't go idle, or trapped");
        return 0;
    }
    return 1;
}

static uint32_t px(int x, int y) { return fb[y * pitch_px + x] & 0xFFFFFFu; }

static int near(uint32_t p, uint32_t want, int tol)
{
    int k;
    for (k = 0; k < 24; k += 8) {
        int d = (int)((p >> k) & 255u) - (int)((want >> k) & 255u);
        if (d < -tol || d > tol)
            return 0;
    }
    return 1;
}

/* A flat colour rectangle (x0,y0)-(x1,y1) at depth z: colour layout (x y z w, r g b a); alpha per side (left, right) */
static void rect(float x0, float y0, float x1, float y1, float z, uint32_t rgb, float al, float ar)
{
    float v[6][8];
    static const int cx[6] = { 0, 1, 1, 0, 1, 0 }, cy[6] = { 0, 0, 1, 0, 1, 1 };
    int i;
    for (i = 0; i < 6; i++) {
        v[i][0] = cx[i] ? x1 : x0, v[i][1] = cy[i] ? y1 : y0, v[i][2] = z, v[i][3] = 1.0f;
        v[i][4] = (float)((rgb >> 16) & 255u) / 255.0f, v[i][5] = (float)((rgb >> 8) & 255u) / 255.0f;
        v[i][6] = (float)(rgb & 255u) / 255.0f, v[i][7] = cx[i] ? ar : al;
    }
    tnt2_rankine_tris(&v[0][0], 6, 8);
}

static void colour_mode(void)
{
    static const int comps[2] = { 4, 4 };
    load_vp(2, vp2);
    tnt2_rankine_fprog(fp_col, prog_col, 2, 2, 0);
    tnt2_rankine_unit_off(0);
    tnt2_rankine_layout(2, comps);
}

static void reset_state(void)
{
    tnt2_rankine_depth(0, GL_LEQUAL, 0);
    tnt2_rankine_stencil(0, GL_ALWAYS, 0, 0xFF, 0xFF, GL_KEEP, GL_KEEP, GL_KEEP);
    tnt2_rankine_blend(0, 1, 0);
    tnt2_rankine_alpha_test(0, GL_ALWAYS, 0);
    tnt2_rankine_color_mask(0xF);
}

static void test_depth(void)
{
    int x, y, bad = 0, n = 0;
    uint32_t z;
    char why[120] = "";
    reset_state();
    tnt2_rankine_clear(0, 0xFFFFFF00, 0xF3);
    tnt2_rankine_depth(1, GL_LEQUAL, 1);
    rect(100, 100, 400, 300, 0.6f, 0xFF0000, 1, 1);
    rect(200, 150, 500, 350, 0.3f, 0x00FF00, 1, 1);
    rect(150, 200, 450, 400, 0.45f, 0x0000FF, 1, 1);
    if (!done("depth"))
        return;
    for (y = 90; y < 410; y += 4)
        for (x = 90; x < 510; x += 4) {
            double best = 2.0;
            uint32_t want = 0, got = px(x, y);
            if (x >= 100 && x < 400 && y >= 100 && y < 300 && 0.6 < best) best = 0.6, want = 0xFF0000;
            if (x >= 200 && x < 500 && y >= 150 && y < 350 && 0.3 < best) best = 0.3, want = 0x00FF00;
            if (x >= 150 && x < 450 && y >= 200 && y < 400 && 0.45 < best) best = 0.45, want = 0x0000FF;
            n++;
            if (!near(got, want, 2) && bad++ == 0)
                sprintf(why, ": first at %d,%d %06lx, want %06lx", x, y, (unsigned long)got, (unsigned long)want);
        }
    hx_test("depth", bad == 0, "%d of %d sampled pixels wrong%s", bad, n, why);
    z = *(volatile uint32_t *)(tnt2_fb + zoff + (uint32_t)(120 * pitch_px + 120) * 4u);
    hx_test("zvalue", (z >> 8) > 0x999000u && (z >> 8) < 0x99A000u, "Z24S8 at 120,120 (red alone, z 0.6): %08lx "
            "(depth %06lx; 0.6 is %06lx)", (unsigned long)z, (unsigned long)(z >> 8), (unsigned long)(0.6 * 16777215.0));
}

static void test_stencil(void)
{
    uint32_t in, out;
    reset_state();
    tnt2_rankine_clear(0, 0xFFFFFF00, 0xF3);            /* (stencil 0 with it) */
    tnt2_rankine_color_mask(0);
    tnt2_rankine_stencil(1, GL_ALWAYS, 1, 0xFF, 0xFF, GL_KEEP, GL_KEEP, GL_REPLACE);
    rect(100, 100, 300, 300, 0.5f, 0xFF0000, 1, 1);
    tnt2_rankine_color_mask(0xF);
    tnt2_rankine_stencil(1, GL_EQUAL, 1, 0xFF, 0xFF, GL_KEEP, GL_KEEP, GL_KEEP);
    rect(0, 0, W, H, 0.5f, 0x00FF00, 1, 1);
    if (!done("stencil"))
        return;
    in = px(200, 200), out = px(400, 200);
    hx_test("stencil", in == 0x00FF00 && out == 0 && px(99, 200) == 0 && px(100, 200) == 0x00FF00,
            "inside %06lx, outside %06lx (green only where stencil 1)", (unsigned long)in, (unsigned long)out);
}

static void test_blend(void)
{
    uint32_t p;
    reset_state();
    tnt2_rankine_clear(0, 0xFFFFFF00, 0xF3);
    rect(100, 100, 300, 300, 0.5f, 0xFF0000, 1, 1);
    tnt2_rankine_blend(1, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    rect(100, 100, 300, 300, 0.5f, 0x00FF00, 0.5f, 0.5f);
    if (!done("blend"))
        return;
    p = px(200, 200);
    hx_test("blend", near(p, 0x7F8000, 2), "green at 0.5 over red: %06lx (want about 7f8000)", (unsigned long)p);
}

static void test_alpha(void)
{
    int x, first = -1;
    reset_state();
    tnt2_rankine_clear(0, 0xFFFFFF00, 0xF3);
    tnt2_rankine_alpha_test(1, GL_GREATER, 128);
    rect(100, 100, 500, 300, 0.5f, 0xFFFFFF, 0.0f, 1.0f);
    if (!done("alpha-test"))
        return;
    for (x = 100; x < 500 && first < 0; x++)
        if (px(x, 200) != 0)
            first = x;
    /* alpha at a pixel centre x + 0.5: (x + 0.5 - 100) / 400; above 128/255 from x = 301 */
    hx_test("alpha-test", first >= 299 && first <= 304, "the first pixel drawn at x %d (about 301 wanted)", first);
}

static void test_clear_mask(void)
{
    uint32_t p;
    reset_state();
    tnt2_rankine_clear(0, 0xFFFFFF00, 0xF3);
    tnt2_rankine_color_mask(0x2);                       /* green only */
    tnt2_rankine_clear(0xFFFFFFFF, 0xFFFFFF00, 0xF0);
    if (!done("clear-mask"))
        return;
    p = px(320, 240);
    hx_log("DRK2 clear under a green-only mask: %06lx (%s)", (unsigned long)p,
           p == 0x00FF00 ? "the mask holds for clears" : p == 0xFFFFFF ? "the clear ignores the mask" : "neither");
    hx_test("clear-mask", p == 0x00FF00 || p == 0xFFFFFF, "%06lx", (unsigned long)p);
}

/* The floor: far edge y 100 (x 220-420, w 4), near edge y 400 (x 20-620, w 1); t 0 far, 1 near; the texture's row
 * t*64 coded in red (4 a row). fourth: 0 the position's fourth component 1/w, 1 w. Returns the rows read at y 175
 * and 250 on x 320. */
static void floor_rows(int fourth, int *r175, int *r250)
{
    float v[6][12];
    static const float fx[4] = { 220, 420, 620, 20 }, fy[4] = { 100, 100, 400, 400 }, fw[4] = { 4, 4, 1, 1 };
    static const float fs[4] = { 0, 1, 1, 0 }, ft[4] = { 0, 0, 1, 1 };
    static const int tri[6] = { 0, 1, 2, 0, 2, 3 };
    int i;
    for (i = 0; i < 6; i++) {
        int k = tri[i];
        v[i][0] = fx[k], v[i][1] = fy[k], v[i][2] = 0.5f, v[i][3] = fourth ? fw[k] : 1.0f / fw[k];
        v[i][4] = v[i][5] = v[i][6] = v[i][7] = 1.0f;
        v[i][8] = fs[k], v[i][9] = ft[k], v[i][10] = 0.0f, v[i][11] = 1.0f;
    }
    tnt2_rankine_clear(0, 0xFFFFFF00, 0xF3);
    tnt2_rankine_tris(&v[0][0], 6, 12);
    *r175 = *r250 = -1;
    if (tnt2_sync(1000000) != 0 || !trap_ok(fourth ? "persp-w" : "persp-rhw"))
        return;
    *r175 = (int)((px(320, 175) >> 16) & 255u) / 4;
    *r250 = (int)((px(320, 250) >> 16) & 255u) / 4;
}

static void test_persp(void)
{
    static uint8_t rgba[64 * 64 * 4];
    const uint8_t *lv[1];
    static const int comps[3] = { 4, 4, 4 };
    int x, y, a175, a250, b175, b250;
    /* perspective: t = l / (l + (1 - l) / 4) at the edge fraction l: l 0.25 -> 0.571 (row 36), 0.5 -> 0.8 (row 51);
     * affine: rows 16 and 32 */
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++)
            rgba[4 * (y * 64 + x)] = (uint8_t)(y * 4), rgba[4 * (y * 64 + x) + 1] = 128, rgba[4 * (y * 64 + x) + 2] = 0,
            rgba[4 * (y * 64 + x) + 3] = 255;
    lv[0] = rgba;
    reset_state();
    tnt2_sync(1000000);
    tnt2_tex_load_rgba8(texoff, TNT2_TEX_A8R8G8B8, 6, 6, 1, lv);
    load_vp(3, vp3);
    tnt2_rankine_fprog(fp_tex, prog_tex, 3, 2, 1);
    tnt2_rankine_layout(3, comps);
    tnt2_rankine_unit(0, texoff, TNT2_RK_8888, 6, 6, 1, 0, 0, 0, 3, 3);
    floor_rows(0, &a175, &a250);
    floor_rows(1, &b175, &b250);
    hx_test("persp-rhw", 1, "1/w fourth: rows %d at y 175, %d at y 250 (%s)", a175, a250,
            a175 >= 34 && a175 <= 38 && a250 >= 49 && a250 <= 53 ? "PERSPECTIVE" :
            a175 >= 14 && a175 <= 18 && a250 >= 30 && a250 <= 34 ? "affine" : "neither");
    hx_test("persp-w", 1, "w fourth: rows %d at y 175, %d at y 250 (%s)", b175, b250,
            b175 >= 34 && b175 <= 38 && b250 >= 49 && b250 <= 53 ? "PERSPECTIVE" :
            b175 >= 14 && b175 <= 18 && b250 >= 30 && b250 <= 34 ? "affine" : "neither");
}

int main(int argc, char **argv)
{
    mga_vbe_mode m;
    const char *why;
    hx_init(1, argv, "drk2");
    (void)argc;
    if (tnt2_find() != 0 || tnt2_map() != 0 || (tnt2.arch != 30 && tnt2.arch != 40)) {
        hx_test("map", 0, "no NV34");
        hx_done(1);
    }
    hx_test("map", 1, "%s, %lu MB", tnt2.name, (unsigned long)(tnt2.fb_size >> 20));
    if (vbe_find_mode(W, H, 32, &m) != 0 || vbe_set_mode(&m, 0, &pitch_px) != 0) {
        hx_test("mode", 0, "no 640x480x32 mode");
        hx_done(1);
    }
    hx_test("mode", 1, "mode %03x, pitch %d bytes", m.mode, pitch_px * 4);
    if (tnt2_accel_init() != 0) {
        vbe_set_text_mode();
        hx_test("accel", 0, "the ring never started");
        hx_done(1);
    }
    hx_test("accel", 1, "the ring started");
    if (tnt2_rankine_init(&why) != 0 || !trap_ok("rankine")) {
        hx_test("rankine", 0, "%s", why);
        goto out;
    }
    hx_test("rankine", 1, "0x0697 on subchannel 7");
    fb = (volatile uint32_t *)tnt2_fb;
    zoff = ((uint32_t)pitch_px * 4u * H + 4095u) & ~4095u;
    fp_col = zoff + (((uint32_t)pitch_px * 4u * H + 4095u) & ~4095u);
    fp_tex = fp_col + 256u;
    texoff = fp_col + 0x10000u;
    tnt2_rankine_target(0, zoff, pitch_px * 4, W, H, 32);
    colour_mode();
    test_depth();
    test_stencil();
    test_blend();
    test_alpha();
    test_clear_mask();
    test_persp();
out:
    tnt2_sync(1000000);
    vbe_set_text_mode();
    hx_done(0);
    return 0;
}
