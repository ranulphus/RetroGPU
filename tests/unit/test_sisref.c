/* test_sisref.c - the SiS 6326 3D probes' reference (tests/sis6326/sisref.c) checked against itself and by hand:
 * a jittered mesh drawn additively touches every pixel inside it once (the top-left rule), a flat colour stays
 * flat, a texture mapped one texel a pixel comes back texel for texel (NEAREST, at OpenGL's pixel centres), wrap,
 * mirror and clamp place texels where OpenGL does, the Z test keeps the nearer, blending and fog compute what the
 * factors say, and a buffer compared with itself has nothing off. */
#include "unit.h"
#include "../sis6326/sisref.h"
#include <stdint.h>
#include <stdlib.h>

#define W 320
#define H 240

static sr_vertex vx(double x, double y, double z, double r, double g, double b, double a)
{
    sr_vertex v;
    memset(&v, 0, sizeof v);
    v.x = x, v.y = y, v.z = z, v.w = 1, v.r = r, v.g = g, v.b = b, v.a = a, v.f = 255;
    return v;
}

static void mesh_once(void)
{
    static sr_vertex g[5][6];
    unsigned seed = 3;
    int j, k, x, y, once = 0, twice = 0;
    sr_reset(16);
    sr_clear(0, 0xFFFF);
    sr.blend = 1, sr.src = 1, sr.dst = 1;           /* (ONE, ONE: a pixel drawn twice adds up) */
    for (j = 0; j < 5; j++)
        for (k = 0; k < 6; k++) {
            seed = seed * 1103515245u + 12345u;
            g[j][k] = vx(20 + k * 50.0 + (k && k < 5 ? (int)(seed >> 20) % 21 - 10 + 0.37 : 0),
                         20 + j * 45.0 + (j && j < 4 ? (int)(seed >> 12) % 21 - 10 + 0.61 : 0), 0, 12, 6, 12, 255);
        }
    for (j = 0; j < 4; j++)
        for (k = 0; k < 5; k++) {
            sr_tri(&g[j][k], &g[j][k + 1], &g[j + 1][k]);
            sr_tri(&g[j][k + 1], &g[j + 1][k + 1], &g[j + 1][k]);
        }
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const uint16_t p = sr_col[y * W + x];
            if (!p)
                continue;
            if (p == (1u << 11 | 1u << 5 | 1u))
                once++;
            else
                twice++;
        }
    CHECK(once > 40000);
    CHECK_EQ(twice, 0);
    /* every pixel of the mesh's inside (away from its outer jitter-free border) drawn */
    for (y = 22; y < 200; y++)
        for (x = 22; x < 268; x++)
            if (!sr_col[y * W + x]) {
                CHECK(0);
                return;
            }
}

static void flat_and_z(void)
{
    sr_vertex a = vx(10, 10, 0.5, 200, 100, 50, 255), b = vx(200, 30, 0.5, 200, 100, 50, 255),
              c = vx(60, 180, 0.5, 200, 100, 50, 255);
    sr_vertex d = vx(10, 10, 0.25, 10, 200, 10, 255), e = vx(200, 30, 0.75, 10, 200, 10, 255),
              f = vx(60, 180, 0.75, 10, 200, 10, 255);
    sr_reset(16);
    sr_clear(0, 0xFFFF);
    sr_tri(&a, &b, &c);
    CHECK_EQ(sr_col[60 * W + 80], sr_pack(200, 100, 50));
    sr.ztest = 1, sr.zfunc = 1, sr.zwrite = 1;       /* LESS */
    sr_clear(0, 0xFFFF);
    sr_tri(&a, &b, &c);
    sr_tri(&d, &e, &f);                              /* nearer at a's corner, farther elsewhere */
    CHECK_EQ(sr_col[15 * W + 20], sr_pack(10, 200, 10));
    CHECK_EQ(sr_col[60 * W + 120], sr_pack(200, 100, 50));
    CHECK_EQ(sr_z[60 * W + 120], 32768);
}

static void textures(void)
{
    static uint32_t tex[64 * 64];
    sr_vertex a, b, c;
    int i, j, bad = 0;
    for (j = 0; j < 64; j++)
        for (i = 0; i < 64; i++)
            tex[j * 64 + i] = 0xFF000000u | (uint32_t)(i * 4) << 16 | (uint32_t)(j * 4) << 8 | 0x80;
    sr_reset(16);
    sr.tex = 1, sr.lw = sr.lh = 6, sr.levels = 1, sr.texel[0] = tex, sr.env = 0;
    /* one texel a pixel: pixel (x, y) is texel (x, y) */
    a = vx(0, 0, 0, 255, 255, 255, 255), b = vx(64, 0, 0, 255, 255, 255, 255), c = vx(0, 64, 0, 255, 255, 255, 255);
    a.u = 0, a.v = 0, b.u = 1, b.v = 0, c.u = 0, c.v = 1;
    sr_clear(0, 0xFFFF);
    sr_tri(&a, &b, &c);
    for (j = 0; j < 60; j++)
        for (i = 0; i < 60 - j; i++)
            bad += sr_col[j * W + i] != sr_pack(i * 4, j * 4, 0x80);
    CHECK_EQ(bad, 0);
    /* mirror: u from 1 to 2 runs the texels backwards; clamp: past 1 the last texel */
    b.u = 2, c.u = 1, a.u = 1;                       /* (u 1..2 across x 0..64 on the top row) */
    sr.wrap_u = 1;
    sr_clear(0, 0xFFFF);
    sr_tri(&a, &b, &c);
    CHECK_EQ(sr_col[0 * W + 5], sr_pack((63 - 5) * 4, 0, 0x80));
    sr.wrap_u = 2;
    sr_clear(0, 0xFFFF);
    sr_tri(&a, &b, &c);
    CHECK_EQ(sr_col[0 * W + 5], sr_pack(63 * 4, 0, 0x80));
    sr.wrap_u = 0;
    sr_clear(0, 0xFFFF);
    sr_tri(&a, &b, &c);
    CHECK_EQ(sr_col[0 * W + 5], sr_pack(5 * 4, 0, 0x80));
}

static void blend_and_fog(void)
{
    sr_vertex a = vx(0, 0, 0, 100, 100, 100, 128), b = vx(100, 0, 0, 100, 100, 100, 128),
              c = vx(0, 100, 0, 100, 100, 100, 128);
    double r;
    sr_reset(16);
    sr_clear(sr_pack(200, 200, 200), 0xFFFF);
    sr.blend = 1, sr.src = 4, sr.dst = 5;            /* SRC_ALPHA, ONE_MINUS_SRC_ALPHA */
    sr_tri(&a, &b, &c);
    r = 100 * 128 / 255.0 + 206 * (1 - 128 / 255.0);         /* (200 as 565 reads back 206) */
    CHECK_EQ(sr_col[10 * W + 10], sr_pack(r, 100 * 128 / 255.0 + 202 * (1 - 128 / 255.0), r));
    sr_reset(16);
    sr_clear(0, 0xFFFF);
    sr.fog = 1, sr.fogc = 0xFF0000;
    a.f = b.f = c.f = 0;                             /* (0: all fog by Direct3D's rule) */
    sr_tri(&a, &b, &c);
    CHECK_EQ(sr_col[10 * W + 10], sr_pack(255, 0, 0));
    sr.fog_inverted = 1;
    sr_clear(0, 0xFFFF);
    sr_tri(&a, &b, &c);
    CHECK_EQ(sr_col[10 * W + 10], sr_pack(100, 100, 100));
}

static void compare_self(void)
{
    static uint16_t fb[W * H];
    sr_vertex a = vx(5, 5, 0, 90, 180, 30, 255), b = vx(300, 20, 0, 30, 60, 250, 255), c = vx(40, 230, 0, 250, 30, 90, 255);
    sr_result r;
    sr_reset(16);
    sr_clear(0, 0xFFFF);
    sr_tri(&a, &b, &c);
    memcpy(fb, sr_col, sizeof fb);
    sr_compare((const volatile uint8_t *)fb, W * 2, 0, &r);
    CHECK(r.drawn > 20000);
    CHECK_EQ(r.cover, 0);
    CHECK_EQ(r.colour, 0);
    fb[100 * W + 100] ^= 0x0800;                     /* one red step */
    sr_compare((const volatile uint8_t *)fb, W * 2, 0, &r);
    CHECK_EQ(r.colour, 1);
    sr_compare((const volatile uint8_t *)fb, W * 2, 1, &r);
    CHECK_EQ(r.colour, 0);
}

int unit_main(void)
{
    if (sr_init(W, H) < 0)
        return 1;
    mesh_once();
    flat_and_z();
    textures();
    blend_and_fog();
    compare_self();
    return 0;
}
