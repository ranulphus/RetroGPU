/* drk1.c - DRK1: Rankine's textures on the NV34 (docs/nv30.md, the FX plan's FX3). DRK0's set-up, then a texture
 * unit read by the fragment program (TEX R1, f[TEX0], t0; MOV H0, R1), checked pixel by pixel on a 640x480x32 screen:
 *
 * - formats: a random 64x64 texture as R5G6B5, A8R8G8B8, A1R5G5B5, A4R4G4B4 (swizzled by the layer's loader), L8 and
 *   L8A8 (swizzled here), each drawn NEAREST on a 256x256 quad (four pixels a texel): every pixel the texel under its
 *   centre, within 2 levels (8-bit expansion);
 * - DXT1: 64x64 of random four-colour blocks, linear, decoded here and compared within 4 levels;
 * - mipmaps: a 64x64 A8R8G8B8 texture whose seven levels are solid colours, NEAREST_MIPMAP_NEAREST, on quads of 64,
 *   32, 16 and 8 pixels: each the colour of level 0, 1, 2 and 3;
 * - w: the colour program again, DRK0's triangle sent as (x w, y w, z w, w) with w 2: whether the chip divides by
 *   the w given (perspective's way) or takes x and y as they are.
 *
 *   DRK1
 *
 * HX-TEST lines: map, mode, accel, rankine, tex-565, tex-8888, tex-1555, tex-4444, tex-l8, tex-l8a8, tex-dxt1,
 * mip, w-divides. */
#include "hx.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include "nvidia/tnt2.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480

static int pitch_px;
static uint32_t zoff, fp_col, fp_tex, texoff;
static volatile uint32_t *fb;
static unsigned rnd_state = 12345;

static unsigned rnd(void) { rnd_state = rnd_state * 1103515245u + 12345u; return (rnd_state >> 8) & 0xFFFFu; }

static int trap_ok(const char *name)
{
    uint32_t a, d, i = tnt2_3d_trap(&a, &d);
    if (i)
        hx_test(name, 0, "PGRAPH_INTR %08lx: trapped %08lx (subchannel %lu, method %03lx), data %08lx",
                (unsigned long)i, (unsigned long)a, (unsigned long)((a >> 16) & 7), (unsigned long)(a & 0x1FFC),
                (unsigned long)d);
    return i == 0;
}

/* a[0] -> HPOS, a[1] -> COL0, a[2] -> TEX0 (Mesa's pass-through words) */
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
static const uint32_t prog_tex[12] = { 0x17009e02, 0x1c9dc801, 0x0001c801, 0x0001c801,     /* TEX R1, f[TEX0], t0 */
                                       0x01001e81, 0x1c9dc804, 0x0001c801, 0x0001c801,     /* MOV H0, R1 (the end) */
                                       0x00000001, 0, 0, 0 };

/* A quad at x0,y0 of size w x h, s and t 0 to 1, as two triangles of {x y z w, r g b a, s t 0 1} */
static void quad(float x0, float y0, float w, float h)
{
    float v[6][12];
    static const int cx[6] = { 0, 1, 1, 0, 1, 0 }, cy[6] = { 0, 0, 1, 0, 1, 1 };
    int i;
    for (i = 0; i < 6; i++) {
        v[i][0] = x0 + w * (float)cx[i], v[i][1] = y0 + h * (float)cy[i], v[i][2] = 0.5f, v[i][3] = 1.0f;
        v[i][4] = v[i][5] = v[i][6] = v[i][7] = 1.0f;
        v[i][8] = (float)cx[i], v[i][9] = (float)cy[i], v[i][10] = 0.0f, v[i][11] = 1.0f;
    }
    tnt2_rankine_tris(&v[0][0], 6, 12);
}

static void clear_screen(void)
{
    tnt2_rankine_clear(0x00000000, 0xFFFFFF00, 0xF3);
}

/* the swizzled index of x, y in a 2^lw x 2^lh level (as the layer's tnt2_tex_load: Mesa's nv30_transfer.c layout) */
static uint32_t swz(int x, int y, int lw, int lh)
{
    int k = lw < lh ? lw : lh, i;
    uint32_t v = ((uint32_t)(x >> k) << (2 * k)) | ((uint32_t)(y >> k) << (2 * k));
    for (i = 0; i < k; i++)
        v |= (((uint32_t)x >> i) & 1u) << (2 * i) | (((uint32_t)y >> i) & 1u) << (2 * i + 1);
    return v;
}

/* every pixel of the 256x256 quad at 32,32 against want(x>>2, y>>2) within tol */
static int check_quad(const uint32_t *want, int tol, char *why)
{
    int x, y, bad = 0;
    for (y = 0; y < 256; y++)
        for (x = 0; x < 256; x++) {
            uint32_t p = fb[(32 + y) * pitch_px + 32 + x], e = want[(y >> 2) * 64 + (x >> 2)];
            int k, worst = 0;
            for (k = 0; k < 24; k += 8) {
                int d = (int)((p >> k) & 255u) - (int)((e >> k) & 255u);
                if (d < 0) d = -d;
                if (d > worst) worst = d;
            }
            if (worst > tol && bad++ == 0)
                sprintf(why, "first at %d,%d: %06lx, want %06lx", x, y, (unsigned long)(p & 0xFFFFFFu),
                        (unsigned long)(e & 0xFFFFFFu));
        }
    return bad;
}

static uint32_t x5(uint32_t v) { return v << 3 | v >> 2; }
static uint32_t x6(uint32_t v) { return v << 2 | v >> 4; }
static uint32_t x4(uint32_t v) { return v << 4 | v; }

static int run_quad(const char *name)
{
    clear_screen();
    quad(32, 32, 256, 256);
    if (tnt2_sync(1000000) != 0 || !trap_ok(name)) {
        hx_test(name, 0, "the engine didn't go idle, or trapped");
        return 0;
    }
    return 1;
}

static void test_rgba(const char *name, int tnt2fmt, int rkfmt)
{
    static uint8_t rgba[64 * 64 * 4];
    static uint32_t want[64 * 64];
    const uint8_t *lv[1];
    char why[120] = "";
    int i, bad;
    for (i = 0; i < 64 * 64; i++) {
        uint8_t r = (uint8_t)rnd(), g = (uint8_t)rnd(), b = (uint8_t)rnd(), a = (uint8_t)rnd();
        rgba[4 * i] = r, rgba[4 * i + 1] = g, rgba[4 * i + 2] = b, rgba[4 * i + 3] = a;
        /* (the layer rounds: q(v) = (v (2^b - 1) + 127) / 255) */
        if (rkfmt == TNT2_RK_565)
            want[i] = x5((r * 31u + 127u) / 255u) << 16 | x6((g * 63u + 127u) / 255u) << 8 | x5((b * 31u + 127u) / 255u);
        else if (rkfmt == TNT2_RK_1555)
            want[i] = x5((r * 31u + 127u) / 255u) << 16 | x5((g * 31u + 127u) / 255u) << 8 | x5((b * 31u + 127u) / 255u);
        else if (rkfmt == TNT2_RK_4444)
            want[i] = x4((r * 15u + 127u) / 255u) << 16 | x4((g * 15u + 127u) / 255u) << 8 | x4((b * 15u + 127u) / 255u);
        else
            want[i] = (uint32_t)r << 16 | (uint32_t)g << 8 | b;
    }
    lv[0] = rgba;
    tnt2_sync(1000000);
    tnt2_tex_load_rgba8(texoff, tnt2fmt, 6, 6, 1, lv);
    tnt2_rankine_unit(0, texoff, rkfmt, 6, 6, 1, 0, 0, 0, 3, 3);
    if (!run_quad(name))
        return;
    bad = check_quad(want, 2, why);
    hx_test(name, bad == 0, "%d of 65536 pixels off by more than 2%s%s", bad, bad ? ": " : "", why);
}

static void test_bytes(const char *name, int rkfmt)
{
    static uint32_t want[64 * 64];
    volatile uint8_t *t = (volatile uint8_t *)(tnt2_fb + texoff);
    char why[120] = "";
    int x, y, bad, cpp = rkfmt == TNT2_RK_L8A8 ? 2 : 1;
    tnt2_sync(1000000);
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++) {
            uint8_t l = (uint8_t)rnd(), a = (uint8_t)rnd();
            uint32_t at = swz(x, y, 6, 6) * (uint32_t)cpp;
            t[at] = l;
            if (cpp == 2)
                t[at + 1] = a;
            want[y * 64 + x] = (uint32_t)l * 0x010101u;
        }
    (void)t[0];
    tnt2_rankine_unit(0, texoff, rkfmt, 6, 6, 1, 0, 0, 0, 3, 3);
    if (!run_quad(name))
        return;
    bad = check_quad(want, 2, why);
    hx_test(name, bad == 0, "%d of 65536 pixels off by more than 2%s%s", bad, bad ? ": " : "", why);
}

static void test_dxt1(void)
{
    static uint32_t want[64 * 64];
    volatile uint8_t *t = (volatile uint8_t *)(tnt2_fb + texoff);
    char why[120] = "";
    int bx, by, i, bad;
    tnt2_sync(1000000);
    for (by = 0; by < 16; by++)
        for (bx = 0; bx < 16; bx++) {
            uint32_t c0 = rnd(), c1 = rnd(), bits = (uint32_t)rnd() | (uint32_t)rnd() << 16, pal[4];
            volatile uint8_t *b = t + (by * 16 + bx) * 8;
            int k, j;
            if (c0 == c1) c1 ^= 1;
            if (c0 < c1) { uint32_t s = c0; c0 = c1; c1 = s; }  /* (c0 > c1: four colours) */
            b[0] = (uint8_t)c0, b[1] = (uint8_t)(c0 >> 8), b[2] = (uint8_t)c1, b[3] = (uint8_t)(c1 >> 8);
            for (k = 0; k < 4; k++)
                b[4 + k] = (uint8_t)(bits >> (8 * k));
            for (k = 0; k < 2; k++) {
                uint32_t c = k ? c1 : c0;
                pal[k] = x5(c >> 11) << 16 | x6((c >> 5) & 63u) << 8 | x5(c & 31u);
            }
            for (k = 2; k < 4; k++) {
                uint32_t v = 0;
                for (j = 0; j < 24; j += 8) {
                    uint32_t a = (pal[0] >> j) & 255u, c = (pal[1] >> j) & 255u;
                    v |= (k == 2 ? (2 * a + c + 1) / 3 : (a + 2 * c + 1) / 3) << j;
                }
                pal[k] = v;
            }
            for (i = 0; i < 16; i++)
                want[(by * 4 + i / 4) * 64 + bx * 4 + i % 4] = pal[(bits >> (2 * i)) & 3u];
        }
    (void)t[0];
    tnt2_rankine_unit(0, texoff, TNT2_RK_DXT1, 6, 6, 1, 0, 0, 0, 3, 3);
    if (!run_quad("tex-dxt1"))
        return;
    bad = check_quad(want, 4, why);
    hx_test("tex-dxt1", bad == 0, "%d of 65536 pixels off by more than 4%s%s", bad, bad ? ": " : "", why);
}

static void test_mip(void)
{
    static const uint32_t col[7] = { 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF, 0xFFFFFF };
    static uint8_t lvl[7][64 * 64 * 4];
    const uint8_t *lv[7];
    static const int size[4] = { 64, 32, 16, 8 };
    char line[200];
    int l, i, n = 0, ok = 1;
    for (l = 0; l < 7; l++) {
        for (i = 0; i < (64 >> l) * (64 >> l); i++)
            lvl[l][4 * i] = (uint8_t)(col[l] >> 16), lvl[l][4 * i + 1] = (uint8_t)(col[l] >> 8),
            lvl[l][4 * i + 2] = (uint8_t)col[l], lvl[l][4 * i + 3] = 255;
        lv[l] = lvl[l];
    }
    tnt2_sync(1000000);
    tnt2_tex_load_rgba8(texoff, TNT2_TEX_A8R8G8B8, 6, 6, 7, lv);
    tnt2_rankine_unit(0, texoff, TNT2_RK_8888, 6, 6, 7, 0, 1, 0, 3, 3);
    clear_screen();
    for (i = 0; i < 4; i++)
        quad(32.0f + 80.0f * (float)i, 320, (float)size[i], (float)size[i]);
    if (tnt2_sync(1000000) != 0 || !trap_ok("mip")) {
        hx_test("mip", 0, "the engine didn't go idle, or trapped");
        return;
    }
    for (i = 0; i < 4; i++) {
        uint32_t p = fb[(320 + size[i] / 2) * pitch_px + 32 + 80 * i + size[i] / 2] & 0xFFFFFFu;
        ok &= p == col[i];
        n += sprintf(line + n, "%d px: %06lx (want %06lx); ", size[i], (unsigned long)p, (unsigned long)col[i]);
    }
    hx_test("mip", ok, "%s", line);
}

static void test_w(void)
{
    /* DRK0's triangle with every coordinate times 2 and w 2 */
    float v[3][8] = { { 100, H - 100, 0.5f, 1, 1, 0, 0, 1 }, { 500, H - 120, 0.5f, 1, 0, 1, 0, 1 },
                      { 300, H - 400, 0.5f, 1, 0, 0, 1, 1 } };
    static const int comps2[2] = { 4, 4 };
    static const uint32_t vp2[8] = { 0x001f38d8, 0x0080001b, 0x0836106c, 0x2000f800,     /* (DRK0's: a[1] the last) */
                                     0x001f38d8, 0x0080021b, 0x0836106c, 0x2000f80d };
    int i, inside = 0, outside = 0;
    for (i = 0; i < 3; i++)
        v[i][0] *= 2, v[i][1] *= 2, v[i][2] *= 2, v[i][3] = 2;
    load_vp(2, vp2);
    tnt2_rankine_fprog(fp_col, prog_col, 2, 2, 0);
    tnt2_rankine_unit_off(0);
    tnt2_rankine_layout(2, comps2);
    clear_screen();
    tnt2_rankine_tris(&v[0][0], 3, 8);
    if (tnt2_sync(1000000) != 0 || !trap_ok("w-divides")) {
        hx_test("w-divides", 0, "the engine didn't go idle, or trapped");
        return;
    }
    /* two points inside the w-1 triangle (its centroid, DRK0's red sample): drawn only if the chip divides by w (taken
     * as they are, the coordinates would put the triangle at twice the distance, its corner at 200,200 and beyond) */
    inside = (fb[(H - 207) * pitch_px + 300] & 0xFFFFFFu) != 0;
    outside = (fb[(H - 108) * pitch_px + 130] & 0xFFFFFFu) != 0;
    hx_test("w-divides", inside && outside, "at the w-1 triangle's centroid %s, near its red corner %s",
            inside ? "drawn" : "empty", outside ? "drawn" : "empty");
}

int main(int argc, char **argv)
{
    static const int comps[3] = { 4, 4, 4 };
    mga_vbe_mode m;
    const char *why;
    hx_init(1, argv, "drk1");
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
    load_vp(3, vp3);
    tnt2_rankine_fprog(fp_tex, prog_tex, 3, 2, 1);
    tnt2_rankine_layout(3, comps);
    test_rgba("tex-565", TNT2_TEX_R5G6B5, TNT2_RK_565);
    test_rgba("tex-8888", TNT2_TEX_A8R8G8B8, TNT2_RK_8888);
    test_rgba("tex-1555", TNT2_TEX_A1R5G5B5, TNT2_RK_1555);
    test_rgba("tex-4444", TNT2_TEX_A4R4G4B4, TNT2_RK_4444);
    test_bytes("tex-l8", TNT2_RK_L8);
    test_bytes("tex-l8a8", TNT2_RK_L8A8);
    test_dxt1();
    test_mip();
    test_w();
out:
    tnt2_sync(1000000);
    vbe_set_text_mode();
    hx_done(0);
    return 0;
}
