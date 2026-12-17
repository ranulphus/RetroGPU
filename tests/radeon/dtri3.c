/* dtri3.c - DTRI3: the R300 family's first triangle (docs/radeon.md's R300 part, RX2; bench F's X550): one
 * Gouraud triangle, red, green and blue at its corners, by plain register writes (hal/src/radeon/r300tri.c: a
 * pass-through vertex program, the colour routed by the rasteriser, a one-instruction fragment program) into a
 * 640x480 32-bit screen the 2D engine cleared to black. Then the pixels read back: inside the triangle (a pixel
 * further than 1.5 from every edge) lit and outside dark (the same margin), the colour at the centroid and near
 * each corner within a tolerance of the exact interpolation.
 *
 *   DTRI3 [hold=SECS] [depth=1] (hold: the picture left on the screen that long before text mode, for a watcher)
 *
 * speed=1 (RX4): 20,000 triangles of 8 pixels (a grid, colour only) drawn three ways and timed to idle: register
 * writes, then the ring with a register packet a dword, then the ring with 3D_DRAW_IMMD_2 packets; the last drawing
 * checked. Lines DTRI3-SPEED; HX-TEST speed.
 *
 * crc=1: the screen's CRC-32 after the scene (DTRI3-CRC), to compare one way's picture with another's.
 *
 * agp=1 (or agp=gart), agp=direct (docs/radeon.md's AGP part, t42pro's RV350): the command processor's ring fetched by AGP
 * when it starts (speed=1's ring ways, ring=KB's scenes): through the host bridge's GART, or straight to the ring's own
 * addresses; agprate=N at most N x (else X.org's quirk for the pair, or the fastest both have), sba=1 sideband. Refused
 * anywhere, the AIC's GART as before, said (DGL-WARN); either way the DGL-RADEON dma and agp lines and DTRI3-AGP say
 * which way the ring ran.
 *
 * ring=KB (RX4): every scene through the command processor, a ring of KB in conventional memory fetched through the
 * PCIe GART (an AGP RV350's AIC GART), every register write a packet; the bring-up's steps logged (DTRI3-CP); HX-TEST
 * ring; stopped before text mode. With the ring, tex=1, env=1 and env=2 write their textures through it
 * (radeon_upload: host-data blits in the stream) instead of by the CPU.
 *
 * depth=1 (RX2's second part): a 16-bit depth buffer, linear, the CPU clearing it to the far plane; three flat
 * triangles in one list with the test LESS and writes on: red at z 0.3, green at 0.6 (hidden where the red is),
 * blue at 0.1 (over both). Every pixel further than 1.5 from every edge must show the nearest triangle's colour (or
 * black), and the depth buffer hold its z (65535 z, within 2) or the far plane. Lines DTRI3-DEPTH; HX-TEST
 * depth-cover, depth-values.
 *
 * tex=1 (RX3's first): a 64x64 ARGB8888 texture, every texel different, on a 256x256 quad (two triangles, s and t
 * 0 to 1) with nearest filtering: each pixel must be texel ((x - 100) / 4, (y - 100) / 4) exactly, outside black.
 * Lines DTRI3-TEX; HX-TEST tex-texels, tex-outside.
 *
 * env=1 (RX3: the fragment programs from texture environments, r300_fprog_env): four 256x176 quads, REPLACE,
 * MODULATE, DECAL and ADD, each a colour affine in x and y (red across, green down, blue 0.5, alpha 0.75) and a
 * texture whose alpha rises across (texel u: alpha 4u), magnified 4x, nearest: every pixel's four channels within 2
 * of GL's formula. Lines DTRI3-ENV; HX-TEST env-replace, env-modulate, env-decal, env-add.
 *
 * env=2: BLEND (an environment colour, a fragment constant) on one unit, then two units in turn: MODULATE then
 * DECAL, MODULATE then ADD, REPLACE then MODULATE; unit 1's texture another pattern, repeated twice across the
 * quad on its own coordinates. Every pixel's four channels within 2 of GL's, clamped after each unit. HX-TEST
 * env2-blend, env2-mod-decal, env2-mod-add, env2-rep-mod.
 *
 * blend=1: a background the CPU paints (every pixel its own colour and alpha), then four quads of an affine colour
 * whose alpha rises across: SRC_ALPHA / ONE_MINUS_SRC_ALPHA, ONE / ONE, DST_COLOR / ZERO, and the alpha test
 * (greater than 0.5, no blending: the background kept where the alpha is lower). Every pixel's four channels within
 * 3 of GL's (pixels whose alpha is within a step of the test's reference not judged). HX-TEST blend-alpha,
 * blend-add, blend-dst, atest.
 *
 * stencil=1: a Z24S8 buffer (linear, the CPU clearing it: depth far, stencil 0), the colour writes off: depth=1's
 * three triangles counted (INCR), an occluder at z 0.2 then a quad behind it whose depth failures INVERT, a REPLACE
 * of 0xA5 through the write mask 0xF0; then, the colour on, EQUAL 2 green, EQUAL 0xFF red, 0xA0 under the mask 0xF0
 * blue. Every pixel away from a triangle's edge: its stencil byte and its depth (the top 24 bits) exact, its colour
 * exact. Lines DTRI3-STENCIL; HX-TEST stencil-values, stencil-depth, stencil-colour.
 *
 * fog=1: GL's fog in the fragment program, the factor interpolated from the vertices (1 at a quad's top, 0 at its
 * bottom) towards a fog colour: MODULATE, the colour alone, DECAL and REPLACE, each then fogged. Every pixel's four
 * channels within 3 of GL's (the alpha unfogged). HX-TEST fog-modulate, fog-colour, fog-decal, fog-replace.
 *
 * mip=1: a 128x128 texture of 8 levels, each one colour, in r300_mip_offset's layout; quads of 128, 64, 32 and 16
 * pixels showing all of it (NEAREST_MIPMAP_NEAREST): each its level's colour throughout (levels 0 to 3); then a
 * 2x2 texture magnified onto 128x128 with LINEAR (wrapped): every pixel within 4 of GL's bilinear (the chip's
 * filter weights: up to 4 off, never more, on black to white across a texel 64 pixels wide; GL leaves the
 * sub-texel precision to the implementation). HX-TEST
 * mip-levels, mip-linear.
 *
 * Lines: DTRI3-STATUS (the engine before and after), DTRI3-COVER, DTRI3-COLOUR; HX-TEST mode, idle, cover,
 * colour. If the engine never goes idle: its status logged, an engine reset, text mode, FAIL. */
#include "hx.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs_r300.h"           /* (R300_ZS_*: depth=1) */
#include "mga/sys.h"
#include <stdio.h>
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

static int bpp16;                       /* (bpp=16, XR2: the screen RGB565, the first triangle only) */
static int immd;                        /* (immd=1, XR2: the first triangle by r300_draw: 3D_DRAW_IMMD_2 with the ring) */
static uint32_t draw_off;               /* (off=KB, XR2: the first triangle drawn at that offset, read back from it) */
static uint32_t px(int x, int y, int pitch)
{
    if (bpp16) {                        /* (565 widened to 888, as DOS-GL's snapshot does: the top bits repeated) */
        uint32_t v = *(volatile uint16_t *)(radeon.fb + draw_off + (uint32_t)y * pitch + x * 2u);
        uint32_t r = (v >> 11) & 31u, g = (v >> 5) & 63u, b = v & 31u;
        return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
    }
    return *(volatile uint32_t *)(radeon.fb + draw_off + (uint32_t)y * pitch + x * 4u);
}

static void cp_log(const char *stage, uint32_t a, uint32_t b)
{
    hx_log("DTRI3-CP %s %08lx %08lx", stage, (unsigned long)a, (unsigned long)b);
}

/* crc=1: the screen's 640x480 (its bytes a row, the pitch's padding not) as a CRC-32, after the scene: the same
 * picture by AGP and by PCI reads the same (docs/radeon.md's AGP part) */
static int crc_on;
static void frame_crc(int pitch, const char *what)
{
    uint32_t c = 0xFFFFFFFFu;
    int x, y, k, row = W * (bpp16 ? 2 : 4);
    for (y = 0; y < H; y++) {
        const volatile uint8_t *p = radeon.fb + draw_off + (uint32_t)y * (uint32_t)pitch;
        for (x = 0; x < row; x++) {
            c ^= p[x];
            for (k = 0; k < 8; k++)
                c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    hx_log("DTRI3-CRC %s %08lx", what, (unsigned long)(c ^ 0xFFFFFFFFu));
}

/* (agp=) After the ring started: how the chip fetches it */
static void agp_said(void)
{
    if (!radeon_cp_agp_want)
        return;
    radeon_cp_say_dma();
    hx_log("DTRI3-AGP asked %s, the ring by %s at %dx", radeon_cp_agp_want == RADEON_AGP_DIRECT ? "direct" : "gart",
           radeon_cp_agp == RADEON_AGP_DIRECT ? "AGP direct" : radeon_cp_agp == RADEON_AGP_GART ? "AGP through the GART"
           : "the AIC's GART (PCI)", radeon_cp_agp ? radeon_cp_agp_rate_on : 0);
}

/* depth=1: three triangles, their z and flat colours, nearest last but one (blue drawn after green, nearer than
 * both). */
static const float dx[3][3] = { { 100, 560, 300 }, { 60, 620, 340 }, { 250, 450, 330 } };
static const float dy[3][3] = { { 80, 120, 420 }, { 300, 300, 40 }, { 150, 200, 350 } };
static const float dz[3] = { 0.3f, 0.6f, 0.1f };
static const uint32_t dcol[3] = { 0xFF0000u, 0x00FF00u, 0x0000FFu };

/* Where the pixel centre (cx, cy) is against triangle t: 1 further than 1.5 inside every edge, -1 further than 1.5
 * outside one, 0 near an edge. */
static int where(int t, float cx, float cy)
{
    int e, out = 0, near = 0;
    float area = (dx[t][1] - dx[t][0]) * (dy[t][2] - dy[t][0]) - (dy[t][1] - dy[t][0]) * (dx[t][2] - dx[t][0]);
    for (e = 0; e < 3; e++) {
        int a = e, b = (e + 1) % 3;
        float ex = dx[t][b] - dx[t][a], ey = dy[t][b] - dy[t][a], l = ex * ex + ey * ey, s = l, d;
        int i;
        for (i = 0; i < 20; i++)
            s = 0.5f * (s + l / s);
        d = (ex * (cy - dy[t][a]) - ey * (cx - dx[t][a])) / s * (area < 0 ? -1.0f : 1.0f);
        if (d < -1.5f)
            out = 1;
        else if (d <= 1.5f)
            near = 1;
    }
    return out ? -1 : near ? 0 : 1;
}

/* A 64x64 ARGB8888 texture into video memory: through the ring when it runs (radeon_upload: host-data blits in the
 * stream, RX4), else by the CPU */
static uint32_t img[64 * 64], img2[64 * 64];

static void put_tex(volatile uint32_t *tx, uint32_t off, const uint32_t *im)
{
    int i;
    if (radeon_cp_running() && radeon_upload(off, im, sizeof img) == 0) {
        hx_log("DTRI3-UPLOAD %lx: through the ring", (unsigned long)off);
        return;
    }
    hx_log("DTRI3-UPLOAD %lx: by the CPU", (unsigned long)off);
    for (i = 0; i < 64 * 64; i++)
        tx[i] = im[i];
}

/* tex=1's texel at (u, v): every one different */
static uint32_t texel(int u, int v)
{
    return 0xFF000000u | ((uint32_t)(u * 4) << 16) | ((uint32_t)(v * 4) << 8) | (((u ^ v) & 1) ? 0xF0u : 0x30u);
}

/* env=1's texel: tex's, with alpha 4u */
static uint32_t texel_a(int u, int v)
{
    return (texel(u, v) & 0xFFFFFFu) | ((uint32_t)(u * 4) << 24);
}

static int clamp255(float f)
{
    int v = (int)(f * 255.0f + 0.5f);
    return v < 0 ? 0 : v > 255 ? 255 : v;
}

/* The environments' scene. Returns 0 when the engine hung. */
static int env_scene(int pitch)
{
    static const char *name[4] = { "replace", "modulate", "decal", "add" };
    static const int env[4] = { R300_ENV_REPLACE, R300_ENV_MODULATE, R300_ENV_DECAL, R300_ENV_ADD };
    static const int qx[4] = { 40, 344, 40, 344 }, qy[4] = { 40, 40, 264, 264 };
    const uint32_t toff = ((uint32_t)pitch * H + 0xFFFFu) & ~0xFFFFu;
    volatile uint32_t *tx = (volatile uint32_t *)(radeon.fb + toff);
    float v[6 * 12];
    int i, q, x, y, stray = 0;
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++)
            img[y * 64 + x] = texel_a(x, y);
    put_tex(tx, toff, img);
    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    r300_layout(1);
    r300_unit(0, toff, 64, 64, 64, 0);
    for (q = 0; q < 4; q++) {
        static const float c[6][2] = { { 0, 0 }, { 256, 0 }, { 256, 176 }, { 0, 0 }, { 256, 176 }, { 0, 176 } };
        r300_fprog_env(1, &env[q]);
        for (i = 0; i < 6; i++) {
            float *p = v + i * 12;
            p[0] = (float)qx[q] + c[i][0], p[1] = (float)qy[q] + c[i][1], p[2] = 0.5f, p[3] = 1.0f;
            p[4] = c[i][0] / 256.0f, p[5] = c[i][1] / 176.0f, p[6] = 0.5f, p[7] = 0.75f;
            p[8] = c[i][0] / 256.0f, p[9] = c[i][1] / 256.0f, p[10] = 0.0f, p[11] = 1.0f;
        }
        r300_draw(v, 6);
        if (radeon_sync(1000000) < 0)
            return 0;
    }
    for (q = 0; q < 4; q++) {
        int bad = 0, n = 0;
        for (y = qy[q]; y < qy[q] + 176; y++)
            for (x = qx[q]; x < qx[q] + 256; x++) {
                uint32_t t = texel_a((x - qx[q]) / 4, (y - qy[q]) / 4), got = px(x, y, pitch);
                float cr = (x - qx[q] + 0.5f) / 256.0f, cg = (y - qy[q] + 0.5f) / 176.0f, cb = 0.5f, ca = 0.75f;
                float tr = ((t >> 16) & 0xFF) / 255.0f, tg = ((t >> 8) & 0xFF) / 255.0f, tb = (t & 0xFF) / 255.0f,
                      ta = (t >> 24) / 255.0f, r, g, b, a;
                int k, w[4], gc[4];
                switch (env[q]) {
                case R300_ENV_REPLACE: r = tr, g = tg, b = tb, a = ta; break;
                case R300_ENV_MODULATE: r = cr * tr, g = cg * tg, b = cb * tb, a = ca * ta; break;
                case R300_ENV_DECAL: r = cr + (tr - cr) * ta, g = cg + (tg - cg) * ta, b = cb + (tb - cb) * ta, a = ca;
                    break;
                default: r = cr + tr, g = cg + tg, b = cb + tb, a = ca * ta; break;
                }
                w[0] = clamp255(r), w[1] = clamp255(g), w[2] = clamp255(b), w[3] = clamp255(a);
                gc[0] = (int)((got >> 16) & 0xFF), gc[1] = (int)((got >> 8) & 0xFF), gc[2] = (int)(got & 0xFF);
                gc[3] = (int)(got >> 24);
                n++;
                for (k = 0; k < 4; k++)
                    if (abs(gc[k] - w[k]) > 2)
                        break;
                if (k < 4) {
                    if (bad < 3)
                        hx_log("DTRI3-ENV %s at %d,%d got %02x%02x%02x%02x want %02x%02x%02x%02x", name[q], x, y,
                               gc[3], gc[0], gc[1], gc[2], w[3], w[0], w[1], w[2]);
                    bad++;
                }
            }
        hx_log("DTRI3-ENV %s pixels=%d off=%d", name[q], n, bad);
        {
            char t[32];
            snprintf(t, sizeof t, "env-%s", name[q]);
            hx_test(t, bad == 0, "%d of %d pixels more than 2 off GL's formula", bad, n);
        }
    }
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            int in = 0;
            for (q = 0; q < 4; q++)
                in |= x >= qx[q] - 2 && x < qx[q] + 258 && y >= qy[q] - 2 && y < qy[q] + 178;
            if (!in && (px(x, y, pitch) & 0xFFFFFFu))
                stray++;
        }
    hx_log("DTRI3-ENV stray=%d", stray);
    return 1;
}

/* env=2's second texture: another pattern, its alpha falling across */
static uint32_t texel_b(int u, int v)
{
    return ((uint32_t)((63 - u) * 4) << 24) | ((uint32_t)(v * 4) << 16) | ((uint32_t)(u * 4) << 8) | 0x80u;
}

static float stage(int env, float c, float t, float ta, float ec, int alpha, float ca)
{
    float r;
    switch (env) {
    case R300_ENV_REPLACE: r = t; break;
    case R300_ENV_MODULATE: r = c * t; break;
    case R300_ENV_DECAL: r = alpha ? ca : c + (t - c) * ta; break;
    case R300_ENV_ADD: r = alpha ? c * t : c + t; break;
    default: r = alpha ? c * t : c + (ec - c) * t; break;        /* BLEND */
    }
    return r < 0 ? 0 : r > 1 ? 1 : r;
}

static int env2_scene(int pitch)
{
    static const char *name[4] = { "env2-blend", "env2-mod-decal", "env2-mod-add", "env2-rep-mod" };
    static const int nu[4] = { 1, 2, 2, 2 };
    static const int env[4][2] = { { R300_ENV_BLEND, 0 }, { R300_ENV_MODULATE, R300_ENV_DECAL },
                                   { R300_ENV_MODULATE, R300_ENV_ADD }, { R300_ENV_REPLACE, R300_ENV_MODULATE } };
    static const float ec[4] = { 0.2f, 0.6f, 0.9f, 0.5f };
    static const int qx[4] = { 40, 344, 40, 344 }, qy[4] = { 40, 40, 264, 264 };
    const uint32_t toff = ((uint32_t)pitch * H + 0xFFFFu) & ~0xFFFFu, toff2 = toff + 0x10000u;
    volatile uint32_t *tx = (volatile uint32_t *)(radeon.fb + toff), *tx2 = (volatile uint32_t *)(radeon.fb + toff2);
    float v[6 * 16];
    int i, q, x, y;
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++) {
            img[y * 64 + x] = texel_a(x, y);
            img2[y * 64 + x] = texel_b(x, y);
        }
    put_tex(tx, toff, img);
    put_tex(tx2, toff2, img2);
    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    r300_unit(0, toff, 64, 64, 64, 0);
    r300_unit(1, toff2, 64, 64, 64, 0);
    r300_env_color(0, ec);
    for (q = 0; q < 4; q++) {
        static const float c[6][2] = { { 0, 0 }, { 256, 0 }, { 256, 176 }, { 0, 0 }, { 256, 176 }, { 0, 176 } };
        const int nf = 4 * (nu[q] + 2);
        r300_layout(nu[q]);
        r300_fprog_env(nu[q], env[q]);
        for (i = 0; i < 6; i++) {
            float *p = v + i * nf;
            p[0] = (float)qx[q] + c[i][0], p[1] = (float)qy[q] + c[i][1], p[2] = 0.5f, p[3] = 1.0f;
            p[4] = c[i][0] / 256.0f, p[5] = c[i][1] / 176.0f, p[6] = 0.5f, p[7] = 0.75f;
            p[8] = c[i][0] / 256.0f, p[9] = c[i][1] / 256.0f, p[10] = 0.0f, p[11] = 1.0f;
            if (nu[q] > 1)
                p[12] = 2.0f * c[i][0] / 256.0f, p[13] = 2.0f * c[i][1] / 256.0f, p[14] = 0.0f, p[15] = 1.0f;
        }
        r300_draw(v, 6);
        if (radeon_sync(1000000) < 0)
            return 0;
    }
    for (q = 0; q < 4; q++) {
        int bad = 0, n = 0;
        for (y = qy[q]; y < qy[q] + 176; y++)
            for (x = qx[q]; x < qx[q] + 256; x++) {
                uint32_t t[2], got = px(x, y, pitch);
                float cc[4], tt[4], nc[4];
                int k, u, w[4], gc[4];
                t[0] = texel_a((x - qx[q]) / 4, (y - qy[q]) / 4);
                t[1] = texel_b(((x - qx[q]) / 2) & 63, ((y - qy[q]) / 2) & 63);
                cc[0] = (x - qx[q] + 0.5f) / 256.0f, cc[1] = (y - qy[q] + 0.5f) / 176.0f, cc[2] = 0.5f, cc[3] = 0.75f;
                for (u = 0; u < nu[q]; u++) {
                    tt[0] = ((t[u] >> 16) & 0xFF) / 255.0f, tt[1] = ((t[u] >> 8) & 0xFF) / 255.0f;
                    tt[2] = (t[u] & 0xFF) / 255.0f, tt[3] = (t[u] >> 24) / 255.0f;
                    for (k = 0; k < 4; k++)
                        nc[k] = stage(env[q][u], cc[k], tt[k], tt[3], u == 0 ? ec[k] : 0, k == 3, cc[3]);
                    if (env[q][u] == R300_ENV_REPLACE)
                        nc[3] = tt[3];
                    memcpy(cc, nc, sizeof cc);
                }
                for (k = 0; k < 4; k++)
                    w[k] = clamp255(cc[k]);
                gc[0] = (int)((got >> 16) & 0xFF), gc[1] = (int)((got >> 8) & 0xFF), gc[2] = (int)(got & 0xFF);
                gc[3] = (int)(got >> 24);
                n++;
                for (k = 0; k < 4; k++)
                    if (abs(gc[k] - w[k]) > 2)
                        break;
                if (k < 4) {
                    if (bad < 3)
                        hx_log("DTRI3-ENV %s at %d,%d got %02x%02x%02x%02x want %02x%02x%02x%02x", name[q], x, y,
                               gc[3], gc[0], gc[1], gc[2], w[3], w[0], w[1], w[2]);
                    bad++;
                }
            }
        hx_log("DTRI3-ENV %s pixels=%d off=%d", name[q], n, bad);
        hx_test(name[q], bad == 0, "%d of %d pixels more than 2 off GL's formula", bad, n);
    }
    return 1;
}

/* blend=1's background */
static uint32_t bg(int x, int y)
{
    return ((uint32_t)((x * 7) & 255) << 24) | ((uint32_t)(x & 255) << 16) | ((uint32_t)(y & 255) << 8) |
           (uint32_t)((x + y) & 255);
}

static int blend_scene(int pitch)
{
    static const char *name[4] = { "blend-alpha", "blend-add", "blend-dst", "atest" };
    static const int qx[4] = { 40, 344, 40, 344 }, qy[4] = { 40, 40, 264, 264 };
    static const float c[6][2] = { { 0, 0 }, { 256, 0 }, { 256, 176 }, { 0, 0 }, { 256, 176 }, { 0, 176 } };
    float v[6 * 8];
    int i, q, x, y;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
            *(volatile uint32_t *)(radeon.fb + (uint32_t)y * pitch + x * 4u) = bg(x, y);
    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    r300_layout(0);
    r300_fprog_env(0, NULL);
    for (q = 0; q < 4; q++) {
        if (q == 0)
            r300_blend(1, R300_BLEND_GL_SRC_ALPHA, R300_BLEND_GL_ONE_MINUS_SRC_ALPHA);
        else if (q == 1)
            r300_blend(1, R300_BLEND_GL_ONE, R300_BLEND_GL_ONE);
        else if (q == 2)
            r300_blend(1, R300_BLEND_GL_DST_COLOR, R300_BLEND_GL_ZERO);
        else
            r300_blend(0, 0, 0);
        r300_alpha_test(q == 3, 4, 128);                    /* (GL_GREATER, 128 / 255) */
        for (i = 0; i < 6; i++) {
            float *p = v + i * 8;
            p[0] = (float)qx[q] + c[i][0], p[1] = (float)qy[q] + c[i][1], p[2] = 0.5f, p[3] = 1.0f;
            p[4] = c[i][0] / 256.0f, p[5] = c[i][1] / 176.0f, p[6] = 0.5f, p[7] = c[i][0] / 256.0f;
        }
        r300_draw(v, 6);
        if (radeon_sync(1000000) < 0)
            return 0;
    }
    r300_blend(0, 0, 0);
    r300_alpha_test(0, 0, 0);
    for (q = 0; q < 4; q++) {
        int bad = 0, n = 0;
        for (y = qy[q]; y < qy[q] + 176; y++)
            for (x = qx[q]; x < qx[q] + 256; x++) {
                uint32_t d = bg(x, y), got = px(x, y, pitch);
                float s[4], dd[4], r[4];
                int k, w[4], gc[4];
                s[0] = (x - qx[q] + 0.5f) / 256.0f, s[1] = (y - qy[q] + 0.5f) / 176.0f, s[2] = 0.5f;
                s[3] = (x - qx[q] + 0.5f) / 256.0f;
                dd[0] = ((d >> 16) & 0xFF) / 255.0f, dd[1] = ((d >> 8) & 0xFF) / 255.0f, dd[2] = (d & 0xFF) / 255.0f;
                dd[3] = (d >> 24) / 255.0f;
                if (q == 3 && s[3] * 255.0f > 127.0f && s[3] * 255.0f < 129.5f)
                    continue;                               /* (at the reference: either way) */
                for (k = 0; k < 4; k++)
                    r[k] = q == 0 ? s[k] * s[3] + dd[k] * (1 - s[3]) : q == 1 ? s[k] + dd[k] : q == 2 ? s[k] * dd[k]
                         : s[3] * 255.0f > 128.0f ? s[k] : dd[k];
                for (k = 0; k < 4; k++)
                    w[k] = clamp255(r[k]);
                gc[0] = (int)((got >> 16) & 0xFF), gc[1] = (int)((got >> 8) & 0xFF), gc[2] = (int)(got & 0xFF);
                gc[3] = (int)(got >> 24);
                n++;
                for (k = 0; k < 4; k++)
                    if (abs(gc[k] - w[k]) > 3)
                        break;
                if (k < 4) {
                    if (bad < 3)
                        hx_log("DTRI3-BLEND %s at %d,%d got %02x%02x%02x%02x want %02x%02x%02x%02x", name[q], x, y,
                               gc[3], gc[0], gc[1], gc[2], w[3], w[0], w[1], w[2]);
                    bad++;
                }
            }
        hx_log("DTRI3-BLEND %s pixels=%d off=%d", name[q], n, bad);
        hx_test(name[q], bad == 0, "%d of %d pixels more than 3 off GL's", bad, n);
    }
    return 1;
}

static void quad8(float *v, float x0, float y0, float x1, float y1, float z, float r, float g, float b)
{
    static const int c[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
    int i;
    for (i = 0; i < 6; i++) {
        float *p = v + i * 8;
        p[0] = c[i][0] ? x1 : x0, p[1] = c[i][1] ? y1 : y0, p[2] = z, p[3] = 1.0f;
        p[4] = r, p[5] = g, p[6] = b, p[7] = 1.0f;
    }
}

static int in_rect(int x, int y, int x0, int y0, int x1, int y1) { return x >= x0 && x < x1 && y >= y0 && y < y1; }

static int stencil_scene(int pitch)
{
    const uint32_t zoff = ((uint32_t)pitch * H + 0xFFFFu) & ~0xFFFFu;
    volatile uint32_t *zs = (volatile uint32_t *)(radeon.fb + zoff);
    float v[9 * 8];
    int i, t, x, y, judged = 0, bad_s = 0, bad_z = 0, bad_c = 0;
    for (i = 0; i < W * H; i++)
        zs[i] = 0xFFFFFF00u;
    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    r300_layout(0);
    r300_fprog_env(0, NULL);
    r300_color_mask(0);
    /* the count */
    r300_depth(zoff, W, 24, R300_ZS_ALWAYS, 0);
    r300_stencil(1, R300_ZS_ALWAYS, 0, 0xFF, 0xFF, R300_SOP_KEEP, R300_SOP_KEEP, R300_SOP_INCR);
    for (t = 0; t < 3; t++)
        for (i = 0; i < 3; i++) {
            float *p = v + (t * 3 + i) * 8;
            p[0] = dx[t][i], p[1] = dy[t][i], p[2] = 0.5f, p[3] = 1.0f, p[4] = p[5] = p[6] = p[7] = 1.0f;
        }
    r300_draw(v, 9);
    /* the occluder, then the inverting quad behind it */
    r300_depth(zoff, W, 24, R300_ZS_LESS, 1);
    r300_stencil(1, R300_ZS_ALWAYS, 0, 0xFF, 0xFF, R300_SOP_KEEP, R300_SOP_KEEP, R300_SOP_KEEP);
    quad8(v, 440, 320, 600, 440, 0.2f, 1, 1, 1);
    r300_draw(v, 6);
    r300_depth(zoff, W, 24, R300_ZS_LESS, 0);
    r300_stencil(1, R300_ZS_ALWAYS, 0, 0xFF, 0xFF, R300_SOP_KEEP, R300_SOP_INVERT, R300_SOP_KEEP);
    quad8(v, 400, 310, 620, 460, 0.8f, 1, 1, 1);
    r300_draw(v, 6);
    /* the write mask */
    r300_depth(zoff, W, 24, R300_ZS_ALWAYS, 0);
    r300_stencil(1, R300_ZS_ALWAYS, 0xA5, 0xFF, 0xF0, R300_SOP_KEEP, R300_SOP_KEEP, R300_SOP_REPLACE);
    quad8(v, 20, 400, 80, 470, 0.5f, 1, 1, 1);
    r300_draw(v, 6);
    /* the colour where the stencil says */
    r300_color_mask(1);
    r300_stencil(1, R300_ZS_EQUAL, 2, 0xFF, 0, R300_SOP_KEEP, R300_SOP_KEEP, R300_SOP_KEEP);
    quad8(v, 0, 0, W, H, 0.5f, 0, 1, 0);
    r300_draw(v, 6);
    r300_stencil(1, R300_ZS_EQUAL, 0xFF, 0xFF, 0, R300_SOP_KEEP, R300_SOP_KEEP, R300_SOP_KEEP);
    quad8(v, 0, 0, W, H, 0.5f, 1, 0, 0);
    r300_draw(v, 6);
    r300_stencil(1, R300_ZS_EQUAL, 0xA0, 0xF0, 0, R300_SOP_KEEP, R300_SOP_KEEP, R300_SOP_KEEP);
    quad8(v, 0, 0, W, H, 0.5f, 0, 0, 1);
    r300_draw(v, 6);
    if (radeon_sync(1000000) < 0)
        return 0;
    r300_stencil(0, 0, 0, 0, 0, 0, 0, 0);
    r300_depth(0, 0, 24, -1, 0);
    if (radeon_sync(1000000) < 0)
        return 0;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            float cx = x + 0.5f, cy = y + 0.5f;
            int count = 0, edge = 0;
            unsigned ws, wz = 0xFFFFFFu, gs, gz;
            uint32_t wc, gc, w = zs[y * W + x];
            for (t = 0; t < 3; t++) {
                int k = where(t, cx, cy);
                edge |= k == 0;
                count += k == 1;
            }
            if (edge)
                continue;
            judged++;
            ws = (unsigned)count;
            if (in_rect(x, y, 440, 320, 600, 440)) {
                wz = (unsigned)(0.2f * 16777215.0f + 0.5f);
                if (in_rect(x, y, 400, 310, 620, 460))
                    ws = ~ws & 0xFFu;
            }
            if (in_rect(x, y, 20, 400, 80, 470))
                ws = (ws & 0x0Fu) | 0xA0u;
            wc = ws == 2 ? 0x00FF00u : ws == 0xFF ? 0xFF0000u : (ws & 0xF0u) == 0xA0u ? 0x0000FFu : 0;
            gs = w & 0xFFu, gz = w >> 8, gc = px(x, y, pitch) & 0xFFFFFFu;
            if (gs != ws) {
                if (bad_s < 4)
                    hx_log("DTRI3-STENCIL stencil at %d,%d word %08lx want stencil %02x depth %06x", x, y,
                           (unsigned long)w, ws, wz);
                bad_s++;
            }
            if ((int)gz - (int)wz > 2 || (int)wz - (int)gz > 2)
                bad_z++;
            if (gc != wc) {
                if (bad_c < 4)
                    hx_log("DTRI3-STENCIL colour at %d,%d got %06lx want %06lx (stencil %02x)", x, y,
                           (unsigned long)gc, (unsigned long)wc, ws);
                bad_c++;
            }
        }
    hx_log("DTRI3-STENCIL judged=%d stencil-off=%d depth-off=%d colour-off=%d (words: %08lx %08lx %08lx)", judged,
           bad_s, bad_z, bad_c, (unsigned long)zs[200 * W + 330], (unsigned long)zs[380 * W + 520],
           (unsigned long)zs[430 * W + 50]);
    hx_test("stencil-values", bad_s == 0, "%d of %d stencil bytes wrong", bad_s, judged);
    hx_test("stencil-depth", bad_z == 0, "%d of %d depths off by more than 2", bad_z, judged);
    hx_test("stencil-colour", bad_c == 0, "%d of %d pixels the wrong colour", bad_c, judged);
    return 1;
}

static int fog_scene(int pitch)
{
    static const char *name[4] = { "fog-modulate", "fog-colour", "fog-decal", "fog-replace" };
    static const int nu[4] = { 1, 0, 1, 1 }, env[4] = { R300_ENV_MODULATE, 0, R300_ENV_DECAL, R300_ENV_REPLACE };
    static const int qx[4] = { 40, 344, 40, 344 }, qy[4] = { 40, 40, 264, 264 };
    static const float c[6][2] = { { 0, 0 }, { 256, 0 }, { 256, 176 }, { 0, 0 }, { 256, 176 }, { 0, 176 } };
    static const float fogc[3] = { 0.8f, 0.3f, 0.1f };
    const uint32_t toff = ((uint32_t)pitch * H + 0xFFFFu) & ~0xFFFFu;
    volatile uint32_t *tx = (volatile uint32_t *)(radeon.fb + toff);
    float v[6 * 16];
    int i, q, x, y;
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++)
            tx[y * 64 + x] = texel_a(x, y);
    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    r300_unit(0, toff, 64, 64, 64, 0);
    r300_fog_color(fogc);
    for (q = 0; q < 4; q++) {
        const int nf = 4 * (nu[q] + 3);
        r300_layout_fog(nu[q], 1);
        r300_fprog_env(nu[q], &env[q]);
        for (i = 0; i < 6; i++) {
            float *p = v + i * nf, *f = p + 8 + 4 * nu[q];
            p[0] = (float)qx[q] + c[i][0], p[1] = (float)qy[q] + c[i][1], p[2] = 0.5f, p[3] = 1.0f;
            p[4] = c[i][0] / 256.0f, p[5] = c[i][1] / 176.0f, p[6] = 0.5f, p[7] = 0.75f;
            if (nu[q])
                p[8] = c[i][0] / 256.0f, p[9] = c[i][1] / 256.0f, p[10] = 0.0f, p[11] = 1.0f;
            f[0] = 1.0f - c[i][1] / 176.0f, f[1] = 0.0f, f[2] = 0.0f, f[3] = 1.0f;
        }
        r300_draw(v, 6);
        if (radeon_sync(1000000) < 0)
            return 0;
    }
    for (q = 0; q < 4; q++) {
        int bad = 0, n = 0;
        for (y = qy[q]; y < qy[q] + 176; y++)
            for (x = qx[q]; x < qx[q] + 256; x++) {
                uint32_t t = texel_a((x - qx[q]) / 4, (y - qy[q]) / 4), got = px(x, y, pitch);
                float cc[4], tt[4], r[4], f = 1.0f - (y - qy[q] + 0.5f) / 176.0f;
                int k, w[4], gc[4];
                cc[0] = (x - qx[q] + 0.5f) / 256.0f, cc[1] = (y - qy[q] + 0.5f) / 176.0f, cc[2] = 0.5f, cc[3] = 0.75f;
                tt[0] = ((t >> 16) & 0xFF) / 255.0f, tt[1] = ((t >> 8) & 0xFF) / 255.0f, tt[2] = (t & 0xFF) / 255.0f;
                tt[3] = (t >> 24) / 255.0f;
                for (k = 0; k < 4; k++)
                    r[k] = nu[q] ? stage(env[q], cc[k], tt[k], tt[3], 0, k == 3, cc[3]) : cc[k];
                if (nu[q] && env[q] == R300_ENV_REPLACE)
                    r[3] = tt[3];
                for (k = 0; k < 3; k++)
                    r[k] = f * r[k] + (1.0f - f) * fogc[k];
                for (k = 0; k < 4; k++)
                    w[k] = clamp255(r[k]);
                gc[0] = (int)((got >> 16) & 0xFF), gc[1] = (int)((got >> 8) & 0xFF), gc[2] = (int)(got & 0xFF);
                gc[3] = (int)(got >> 24);
                n++;
                for (k = 0; k < 4; k++)
                    if (abs(gc[k] - w[k]) > 3)
                        break;
                if (k < 4) {
                    if (bad < 3)
                        hx_log("DTRI3-FOG %s at %d,%d got %02x%02x%02x%02x want %02x%02x%02x%02x", name[q], x, y,
                               gc[3], gc[0], gc[1], gc[2], w[3], w[0], w[1], w[2]);
                    bad++;
                }
            }
        hx_log("DTRI3-FOG %s pixels=%d off=%d", name[q], n, bad);
        hx_test(name[q], bad == 0, "%d of %d pixels more than 3 off GL's", bad, n);
    }
    return 1;
}

static uint32_t level_col(int l)
{
    static const uint32_t c[8] = { 0xFFFF0000u, 0xFF00FF00u, 0xFF0000FFu, 0xFFFFFF00u, 0xFFFF00FFu, 0xFF00FFFFu,
                                   0xFF808080u, 0xFFFFFFFFu };
    return c[l & 7];
}

static int mip_scene(int pitch)
{
    static const int qs[4] = { 128, 64, 32, 16 }, qx[4] = { 20, 170, 260, 320 };
    static const uint32_t t4[4] = { 0xFF000000u, 0xFFFFFFFFu, 0xFFFF0000u, 0xFF0000FFu };   /* (2x2: rows of 2) */
    const uint32_t toff = ((uint32_t)pitch * H + 0xFFFFu) & ~0xFFFFu, toff2 = toff + 0x20000u;
    float v[6 * 12];
    int i, l, q, x, y, bad = 0, n = 0, badl = 0, nl = 0, maxd = 0, hist[4] = { 0, 0, 0, 0 };
    for (l = 0; l < 8; l++) {
        int w = 128 >> l, rowb = (int)(((uint32_t)w * 4u + 31u) & ~31u);
        volatile uint8_t *b = radeon.fb + toff + r300_mip_offset(128, 128, l);
        for (y = 0; y < w; y++)
            for (x = 0; x < w; x++)
                *(volatile uint32_t *)(b + y * rowb + x * 4) = level_col(l);
    }
    for (i = 0; i < 4; i++)                     /* (the 2x2: rows padded to 32 bytes, one level) */
        *(volatile uint32_t *)(radeon.fb + toff2 + (i / 2) * 32 + (i % 2) * 4) = t4[i];
    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    r300_layout(1);
    {
        static const int e = R300_ENV_REPLACE;
        r300_fprog_env(1, &e);
    }
    r300_unit_mip(0, toff, 128, 128, 8, 0, 1, 0);
    for (q = 0; q < 5; q++) {
        static const float c[6][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 0 }, { 1, 1 }, { 0, 1 } };
        const float s = q < 4 ? (float)qs[q] : 128.0f, x0 = q < 4 ? (float)qx[q] : 400.0f, y0 = q < 4 ? 40.0f : 200.0f;
        if (q == 4)
            r300_unit_mip(0, toff2, 2, 2, 1, 1, 0, 1);
        for (i = 0; i < 6; i++) {
            float *p = v + i * 12;
            p[0] = x0 + c[i][0] * s, p[1] = y0 + c[i][1] * s, p[2] = 0.5f, p[3] = 1.0f;
            p[4] = p[5] = p[6] = p[7] = 1.0f;
            p[8] = c[i][0], p[9] = c[i][1], p[10] = 0.0f, p[11] = 1.0f;
        }
        r300_draw(v, 6);
        if (radeon_sync(1000000) < 0)
            return 0;
    }
    for (q = 0; q < 4; q++) {
        int off = 0;
        for (y = 40; y < 40 + qs[q]; y++)
            for (x = qx[q]; x < qx[q] + qs[q]; x++) {
                nl++;
                if ((px(x, y, pitch) & 0xFFFFFFu) != (level_col(q) & 0xFFFFFFu)) {
                    if (off < 2)
                        hx_log("DTRI3-MIP quad %d (level %d) at %d,%d got %06lx", q, q, x, y,
                               (unsigned long)(px(x, y, pitch) & 0xFFFFFFu));
                    off++;
                }
            }
        hx_log("DTRI3-MIP quad %d: %d of %d not level %d's colour", q, off, qs[q] * qs[q], q);
        badl += off;
    }
    hx_test("mip-levels", badl == 0, "%d of %d pixels not their level's colour", badl, nl);
    for (y = 200; y < 328; y++)
        for (x = 400; x < 528; x++) {
            float u = (x - 400 + 0.5f) / 128.0f * 2.0f - 0.5f, vv = (y - 200 + 0.5f) / 128.0f * 2.0f - 0.5f;
            int i0 = (int)(u + 2.0f) - 2, j0 = (int)(vv + 2.0f) - 2, k, w[3], g[3];
            float a = u - (float)i0, b = vv - (float)j0;
            uint32_t got = px(x, y, pitch), t00, t10, t01, t11;
            t00 = t4[((j0 & 1) * 2) + (i0 & 1)], t10 = t4[((j0 & 1) * 2) + ((i0 + 1) & 1)];
            t01 = t4[(((j0 + 1) & 1) * 2) + (i0 & 1)], t11 = t4[(((j0 + 1) & 1) * 2) + ((i0 + 1) & 1)];
            for (k = 0; k < 3; k++) {
                int sh = 16 - 8 * k;
                float f = (1 - a) * (1 - b) * ((t00 >> sh) & 0xFF) + a * (1 - b) * ((t10 >> sh) & 0xFF) +
                          (1 - a) * b * ((t01 >> sh) & 0xFF) + a * b * ((t11 >> sh) & 0xFF);
                w[k] = (int)(f + 0.5f), g[k] = (int)((got >> sh) & 0xFF);
            }
            n++;
            for (k = 0; k < 3; k++) {
                int d = abs(w[k] - g[k]);
                maxd = d > maxd ? d : maxd;
                hist[d <= 2 ? 0 : d <= 4 ? 1 : d <= 8 ? 2 : 3]++;
            }
            if (abs(w[0] - g[0]) > 4 || abs(w[1] - g[1]) > 4 || abs(w[2] - g[2]) > 4) {
                if (bad < 3)
                    hx_log("DTRI3-MIP linear at %d,%d got %02x%02x%02x want %02x%02x%02x", x, y, g[0], g[1], g[2],
                           w[0], w[1], w[2]);
                bad++;
            }
        }
    hx_log("DTRI3-MIP linear pixels=%d off=%d max=%d (channels off by <=2 %d, 3-4 %d, 5-8 %d, more %d)", n, bad, maxd,
           hist[0], hist[1], hist[2], hist[3]);
    hx_test("mip-linear", bad == 0, "%d of %d pixels more than 4 off GL's bilinear", bad, n);
    return 1;
}

static int speed_scene(int pitch)
{
    enum { NT = 20000 };
    static float v[NT * 3 * 8];
    const char *how[3] = { "registers", "ring, a packet a dword", "ring, 3D_DRAW_IMMD_2" };
    double us[3];
    int i, m, x, y, bad = 0;
    for (i = 0; i < NT; i++) {                  /* (a 200 x 100 grid of 3x3-pixel cells, a triangle each) */
        float x0 = 20.0f + (float)(i % 200) * 3.0f, y0 = 20.0f + (float)(i / 200) * 3.0f;
        float *p = v + i * 24;
        int k;
        for (k = 0; k < 3; k++) {
            p[k * 8 + 0] = x0 + (k == 1 ? 3.0f : 0.0f), p[k * 8 + 1] = y0 + (k == 2 ? 3.0f : 0.0f);
            p[k * 8 + 2] = 0.5f, p[k * 8 + 3] = 1.0f;
            p[k * 8 + 4] = 0.2f, p[k * 8 + 5] = 0.8f, p[k * 8 + 6] = 0.4f, p[k * 8 + 7] = 1.0f;
        }
    }
    for (m = 0; m < 3; m++) {
        uint32_t t0;
        if (m == 1 && radeon_cp_init(NULL, 65536u) != 0) {
            hx_test("speed", 0, "the command processor didn't start");
            return 1;
        }
        if (m == 1)
            agp_said();
        r300_immd = m == 2;
        r300_3d_init();
        r300_tri0_state(0, pitch, W, H);
        r300_layout(0);
        r300_fprog_env(0, NULL);
        if (radeon_sync(1000000) < 0)
            return 0;
        t0 = sys_time_us();
        r300_draw(v, NT * 3);
        if (radeon_sync(5000000) < 0)
            return 0;
        us[m] = (double)(sys_time_us() - t0);
        hx_log("DTRI3-SPEED %s: %.0f us, %.0f triangles/s", how[m], us[m], NT * 1e6 / us[m]);
    }
    for (y = 20; y < 20 + 300; y += 3)              /* (each cell's pixel (0,0) is inside its triangle: drawn) */
        for (x = 20; x < 20 + 600; x += 3)
            bad += (px(x, y, pitch) & 0xFFFFFFu) != 0x33CC66u;
    hx_log("DTRI3-SPEED cells not drawn: %d of 20000 (the last way)", bad);
    hx_test("speed", bad == 0, "registers %.0f, ring packets %.0f, ring IMMD_2 %.0f triangles/s", NT * 1e6 / us[0],
            NT * 1e6 / us[1], NT * 1e6 / us[2]);
    r300_immd = 1;
    return 1;
}

/* The texture scene. Returns 0 when the engine hung. */
static int tex_scene(int pitch)
{
    const uint32_t toff = ((uint32_t)pitch * H + 0xFFFFu) & ~0xFFFFu;
    volatile uint32_t *tx = (volatile uint32_t *)(radeon.fb + toff);
    static const float q[6][4] = { { 100, 100, 0, 0 }, { 356, 100, 1, 0 }, { 356, 356, 1, 1 },
                                   { 100, 100, 0, 0 }, { 356, 356, 1, 1 }, { 100, 356, 0, 1 } };
    float v[48];
    int i, x, y, inside = 0, bad = 0, stray = 0;
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++)
            img[y * 64 + x] = texel(x, y);
    put_tex(tx, toff, img);
    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    r300_tex0(toff, 64, 64, 64, 0);
    for (i = 0; i < 6; i++) {
        float *p = v + i * 8;
        p[0] = q[i][0], p[1] = q[i][1], p[2] = 0.5f, p[3] = 1.0f;
        p[4] = q[i][2], p[5] = q[i][3], p[6] = 0.0f, p[7] = 1.0f;
    }
    r300_tri0_draw(v, 6);
    if (radeon_sync(1000000) < 0)
        return 0;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            uint32_t got = px(x, y, pitch) & 0xFFFFFFu;
            if (x >= 100 && x < 356 && y >= 100 && y < 356) {
                uint32_t want = texel((x - 100) / 4, (y - 100) / 4) & 0xFFFFFFu;
                inside++;
                if (got != want) {
                    if (bad < 5)
                        hx_log("DTRI3-TEX at %d,%d got %06lx want %06lx", x, y, (unsigned long)got,
                               (unsigned long)want);
                    bad++;
                }
            } else if ((x < 98 || x > 357 || y < 98 || y > 357) && got != 0)
                stray++;
        }
    hx_log("DTRI3-TEX inside=%d off=%d stray=%d (at 100,100 %06lx; 355,355 %06lx)", inside, bad, stray,
           (unsigned long)(px(100, 100, pitch) & 0xFFFFFFu), (unsigned long)(px(355, 355, pitch) & 0xFFFFFFu));
    hx_test("tex-texels", bad == 0, "%d of %d pixels not their texel", bad, inside);
    hx_test("tex-outside", stray == 0, "%d pixels drawn outside the quad", stray);
    return 1;
}

/* The depth scene: drawn, then every pixel judged. Returns 0 when the engine hung (already reported). */
static int depth_scene(int pitch)
{
    const uint32_t zoff = ((uint32_t)pitch * H + 0xFFFFu) & ~0xFFFFu;
    volatile uint16_t *zb = (volatile uint16_t *)(radeon.fb + zoff);
    float v[72];
    int i, t, x, y, judged = 0, bad_c = 0, bad_z = 0, shown = 0;
    for (i = 0; i < W * H; i++)
        zb[i] = 0xFFFF;                         /* (the far plane, by the CPU: the buffer is linear) */
    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    r300_depth(zoff, W, 16, R300_ZS_LESS, 1);
    for (t = 0; t < 3; t++)
        for (i = 0; i < 3; i++) {
            float *p = v + (t * 3 + i) * 8;
            p[0] = dx[t][i], p[1] = dy[t][i], p[2] = dz[t], p[3] = 1.0f;
            p[4] = (float)((dcol[t] >> 16) & 0xFF) / 255.0f, p[5] = (float)((dcol[t] >> 8) & 0xFF) / 255.0f;
            p[6] = (float)(dcol[t] & 0xFF) / 255.0f, p[7] = 1.0f;
        }
    r300_tri0_draw(v, 9);
    if (radeon_sync(1000000) < 0)
        return 0;
    r300_depth(0, 0, 16, -1, 0);
    if (radeon_sync(1000000) < 0)
        return 0;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            float cx = x + 0.5f, cy = y + 0.5f;
            int w[3], near = -1, edge = 0;
            uint32_t want_c = 0, got_c;
            unsigned want_z = 0xFFFF, got_z;
            for (t = 0; t < 3; t++) {
                w[t] = where(t, cx, cy);
                edge |= w[t] == 0;
                if (w[t] == 1 && (near < 0 || dz[t] < dz[near]))
                    near = t;
            }
            if (edge)
                continue;
            judged++;
            if (near >= 0) {
                want_c = dcol[near];
                want_z = (unsigned)(dz[near] * 65535.0f + 0.5f);
                shown++;
            }
            got_c = px(x, y, pitch) & 0xFFFFFFu;
            got_z = zb[y * W + x];
            if (got_c != want_c) {
                if (bad_c < 5)
                    hx_log("DTRI3-DEPTH colour at %d,%d got %06lx want %06lx", x, y, (unsigned long)got_c,
                           (unsigned long)want_c);
                bad_c++;
            }
            if ((int)got_z - (int)want_z > 2 || (int)want_z - (int)got_z > 2) {
                if (bad_z < 5)
                    hx_log("DTRI3-DEPTH depth at %d,%d got %u want %u", x, y, got_z, want_z);
                bad_z++;
            }
        }
    hx_log("DTRI3-DEPTH judged=%d drawn=%d colour-off=%d depth-off=%d (red z %u, green %u, blue %u)", judged, shown,
           bad_c, bad_z, zb[110 * W + 200], zb[290 * W + 560], zb[220 * W + 330]);
    hx_test("depth-cover", bad_c == 0, "%d of %d pixels the wrong colour", bad_c, judged);
    hx_test("depth-values", bad_z == 0, "%d of %d depths off by more than 2", bad_z, judged);
    return 1;
}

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
    int i, x, y, hold = 0, depth = 0, tex = 0, envs = 0, blend = 0, sten = 0, fog = 0, mip = 0, ring_kb = 0, speed = 0,
        pitch, inside = 0, lit = 0, outside = 0, stray = 0, ok_col = 1;
    uint32_t t0;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "hold=", 5))
            hold = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "speed=", 6))
            speed = atoi(argv[i] + 6);
        else if (!strcmp(argv[i], "bpp=16"))
            bpp16 = 1;
        else if (!strcmp(argv[i], "immd=1"))
            immd = 1;
        else if (!strncmp(argv[i], "off=", 4))
            draw_off = (uint32_t)atoi(argv[i] + 4) * 1024u;
        else if (!strncmp(argv[i], "ring=", 5))
            ring_kb = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "agp=", 4))
            radeon_cp_agp_want = !strcmp(argv[i] + 4, "direct") ? RADEON_AGP_DIRECT
                               : strcmp(argv[i] + 4, "0") ? RADEON_AGP_GART : RADEON_AGP_OFF;
        else if (!strncmp(argv[i], "agprate=", 8))
            radeon_cp_agp_rate = atoi(argv[i] + 8);
        else if (!strcmp(argv[i], "sba=1"))
            radeon_cp_agp_sba = 1;
        else if (!strcmp(argv[i], "crc=1"))
            crc_on = 1;
        else if (!strncmp(argv[i], "mip=", 4))
            mip = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "fog=", 4))
            fog = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "stencil=", 8))
            sten = atoi(argv[i] + 8);
        else if (!strncmp(argv[i], "blend=", 6))
            blend = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "env=", 4))
            envs = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "tex=", 4))
            tex = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "depth=", 6))
            depth = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "z=", 2))
            zq = (float)atoi(argv[i] + 2) / 100.0f;      /* (z in hundredths: RX2's probe of where the colour comes from) */
    hx_init(1, argv, "dtri3");
    if (radeon_cp_agp_want)
        radeon_log = hx_log;                    /* (the layer's DGL-RADEON lines: the agp line, a refusal's why) */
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
    if (radeon_find_mode(W, H, bpp16 ? 16 : 32, &m) < 0 || radeon_set_mode(&m) < 0) {
        hx_test("mode", 0, "no %dx%dx%d mode", W, H, bpp16 ? 16 : 32);
        hx_done(1);
    }
    pitch = m.pitch_bytes;
    hx_test("mode", 1, "mode %03x, pitch %d", m.mode, pitch);
    radeon_set_target(draw_off, pitch, bpp16 ? 16 : 32);
    radeon_set_clip(0, 0, W, H);
    radeon_fill(0, 0, W, H, 0);
    radeon_sync(500000);
    hx_log("DTRI3-STATUS before rbbm=%08lx", (unsigned long)radeon_rd(RADEON_RBBM_STATUS));
    if (ring_kb) {
        radeon_cp_trace = cp_log;
        if (radeon_cp_init(NULL, (uint32_t)ring_kb * 1024u) != 0) {
            hx_test("ring", 0, "the command processor didn't start (DTRI3-CP lines)");
            radeon_cp_stop();
    radeon_text_mode();
            hx_done(1);
        }
        hx_test("ring", 1, "a %d KB ring fetched %s", ring_kb,
                radeon_cp_agp == RADEON_AGP_DIRECT ? "by AGP, no GART" : radeon_cp_agp ? "by AGP through the host bridge's GART"
                : (radeon.flags & RADEON_PCIE) ? "through the PCIe GART" : "through the AIC's GART");
        agp_said();
    }
    if (depth || tex || envs || blend || sten || fog || mip || speed) {
        if (!(speed ? speed_scene(pitch) : mip ? mip_scene(pitch) : fog ? fog_scene(pitch) : sten ? stencil_scene(pitch) : blend ? blend_scene(pitch) : envs == 2 ? env2_scene(pitch) : envs ? env_scene(pitch) : tex ? tex_scene(pitch) : depth_scene(pitch))) {
            hx_log("DTRI3-STATUS hung rbbm=%08lx", (unsigned long)radeon_rd(RADEON_RBBM_STATUS));
            hx_test("idle", 0, "the engine never went idle");
            radeon_engine_reset();
            hx_log("DTRI3-STATUS after the reset rbbm=%08lx%s", (unsigned long)radeon_rd(RADEON_RBBM_STATUS),
                   (radeon_rd(RADEON_RBBM_STATUS) & RADEON_RBBM_ACTIVE) ? ": STILL BUSY, the card wants a power cycle" : "");
            radeon_cp_stop();
    radeon_text_mode();
            hx_done(1);
        }
        hx_test("idle", 1, "idle after the draws");
        if (crc_on)
            frame_crc(pitch, speed ? "speed" : mip ? "mip" : fog ? "fog" : sten ? "stencil" : blend ? "blend"
                             : envs == 2 ? "env2" : envs ? "env" : tex ? "tex" : "depth");
        if (hold > 0)
            sys_delay_us((uint32_t)hold * 1000000u);
        radeon_cp_stop();
    radeon_text_mode();
        hx_done(0);
    }

    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    if (bpp16 || draw_off)
        r300_target(draw_off, pitch, bpp16 ? 16 : 32, 0, 0, W, H);
    for (i = 0; i < 3; i++) {
        v[i * 8 + 0] = vx[i], v[i * 8 + 1] = vy[i], v[i * 8 + 2] = zq, v[i * 8 + 3] = 1.0f;
        v[i * 8 + 4] = col[i][0], v[i * 8 + 5] = col[i][1], v[i * 8 + 6] = col[i][2], v[i * 8 + 7] = 1.0f;
    }
    if (immd)
        r300_draw(v, 3);
    else
        r300_tri0_draw(v, 3);
    t0 = sys_time_us();
    if (radeon_sync(1000000) < 0) {
        hx_log("DTRI3-STATUS hung rbbm=%08lx after %lu us", (unsigned long)radeon_rd(RADEON_RBBM_STATUS),
               (unsigned long)(sys_time_us() - t0));
        hx_test("idle", 0, "the engine never went idle");
        radeon_engine_reset();
        hx_log("DTRI3-STATUS after the reset rbbm=%08lx%s", (unsigned long)radeon_rd(RADEON_RBBM_STATUS),
               (radeon_rd(RADEON_RBBM_STATUS) & RADEON_RBBM_ACTIVE) ? ": STILL BUSY, the card wants a power cycle" : "");
        radeon_cp_stop();
    radeon_text_mode();
        hx_done(1);
    }
    hx_log("DTRI3-STATUS after rbbm=%08lx", (unsigned long)radeon_rd(RADEON_RBBM_STATUS));
    hx_test("idle", 1, "idle after the draw");
    if (crc_on)
        frame_crc(pitch, "triangle");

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
            ok = near_ok(px((int)fx, (int)fy, pitch), l[0], l[1], l[2], bpp16 ? 10 : 6, &r, &g, &b);
            ok_col &= ok;
            hx_log("DTRI3-COLOUR at %d,%d got %d,%d,%d want %.0f,%.0f,%.0f %s", (int)fx, (int)fy, r, g, b,
                   255.0f * l[0], 255.0f * l[1], 255.0f * l[2], ok ? "ok" : "OFF");
        }
    }
    hx_test("colour", ok_col, ok_col ? "the centroid and the corners within the tolerance" : "a colour off");
    if (bpp16) {                        /* the raw words of the 16x16 tiles round the centroid: one pipe's, the other's */
        int tx, ty;
        for (ty = 0; ty < 2; ty++)
            for (tx = 0; tx < 4; tx++) {
                const int x0 = 288 + tx * 16 + 8, y0 = 192 + ty * 16 + 8;
                hx_log("DTRI3-RAW16 tile %d,%d at %d,%d: %04x", 18 + tx, 12 + ty, x0, y0,
                       (unsigned)*(volatile uint16_t *)(radeon.fb + draw_off + (uint32_t)y0 * pitch + x0 * 2u));
            }
    }
    if (hold > 0)
        sys_delay_us((uint32_t)hold * 1000000u);
    radeon_cp_stop();
    radeon_text_mode();
    hx_done(0);
}
