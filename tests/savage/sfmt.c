/* sfmt.c - SFMT: the S3 Savage4's texture formats, wrap modes and bilinear filter (the Savage4 plan's S4-3,
 * docs/savage.md), each against a model in software.
 *
 *   formats   a 32 x 32 texture with every texel random, in each format Mesa uses on the Savage4 (RGB565, ARGB1555,
 *             ARGB4444, ARGB8888, L8, I8, A8, A4L4, DXT1, DXT3, DXT5), in the tiled layout (tex.c), drawn twice size
 *             (64 x 64, point) with TBC_Copy; each pixel against the texel decoded (channels widened by repeating their
 *             bits; DXT's colours 2/3 and 1/3 between, or, in a block with c0 <= c1 in any of the three, the half for
 *             both codes 2 and 3, as the chip decodes them: dxt_colour), within 8
 *             levels a channel at 16 bits (565 quantisation) and 3 at 32 (STEX's bound; 4 for DXT's interpolated
 *             colours). The alpha written (32 bits) is logged, not tested.
 *   wraps     a 4 x 4 texture on 64 x 64 quads with u and v from -1.5 to 2.5 (four periods), point: wrap, clamp and
 *             mirror on both axes, and wrap on u with clamp on v; texel coordinates kept off texel edges.
 *   bilinear  a 4 x 4 texture magnified to 64 x 64 (u, v 0 to 1, clamp), filterMode 1; each pixel against GL's
 *             bilinear model with texel centres at +0.5 and against one with them at 0, the mean and largest error
 *             of each logged; passes when GL's is within 12 levels at its worst.
 *
 *   SFMT [bpp=16|32]
 *
 * Lines: SFMT-FMT (each format: pixels within the bound, exact, the largest error, the alpha seen), SFMT-PIX (the
 * first misses), SFMT-WRAP, SFMT-BILIN. Into a tiled back buffer, blitted to the screen. */
#include "hx.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define BACK (4u << 20)
#define TEX (8u << 20)
#define TS 32

static int bpp = 16;
static uint32_t rng = 12345u;
static uint32_t rnd(void) { rng = rng * 1664525u + 1013904223u; return rng >> 8; }

enum { F565, F1555, F4444, F8888, FL8, FI8, FA8, FA4L4, FDXT1, FDXT3, FDXT5, NF };
static const char *fname[NF] = { "565", "1555", "4444", "8888", "L8", "I8", "A8", "A4L4", "DXT1", "DXT3", "DXT5" };
static const unsigned tft[NF] = { 6, 4, 5, 3, 12, 14, 15, 13, 0, 8, 9 };
static const int kind[NF] = { SAVAGE_TEX_16, SAVAGE_TEX_16, SAVAGE_TEX_16, SAVAGE_TEX_32, SAVAGE_TEX_8, SAVAGE_TEX_8,
                              SAVAGE_TEX_8, SAVAGE_TEX_8, SAVAGE_TEX_DXT1, SAVAGE_TEX_DXTN, SAVAGE_TEX_DXTN };

static uint32_t widen(uint32_t v, int bits)       /* (a channel widened to 8 bits by repeating its bits) */
{
    uint32_t r = v << (8 - bits);
    int have = bits;
    while (have < 8) {
        r |= r >> have;
        have *= 2;
    }
    return r & 0xFFu;
}

static uint32_t argb(uint32_t a, uint32_t r, uint32_t g, uint32_t b) { return a << 24 | r << 16 | g << 8 | b; }

static uint32_t from565(uint32_t c)
{
    return argb(255, widen(c >> 11, 5), widen((c >> 5) & 63u, 6), widen(c & 31u, 5));
}

/* DXT's colour block (8 bytes at p): texel (x, y) of the 4 x 4, as the Savage4 decodes it (measured, docs/savage.md):
 * a block with c0 <= c1 is three-colour in DXT3 and DXT5 too (the D3D rule makes those four-colour always), and its
 * code 3 is the half colour like code 2, transparent (alpha 0) in DXT1 rather than black */
static uint32_t dxt_colour(const uint8_t *p, int x, int y, int dxt1)
{
    const uint32_t c0 = (uint32_t)p[0] | (uint32_t)p[1] << 8, c1 = (uint32_t)p[2] | (uint32_t)p[3] << 8;
    const uint32_t a = from565(c0), b = from565(c1);
    const int code = (p[4 + y] >> (2 * x)) & 3;
    int i;
    uint32_t out = 0xFF000000u;
    if (code == 0)
        return a;
    if (code == 1)
        return b;
    for (i = 0; i < 24; i += 8) {
        const uint32_t ca = (a >> i) & 0xFFu, cb = (b >> i) & 0xFFu;
        uint32_t v;
        if (c0 <= c1)
            v = (ca + cb) / 2;
        else
            v = code == 2 ? (2 * ca + cb) / 3 : (ca + 2 * cb) / 3;
        out |= v << i;
    }
    if (dxt1 && c0 <= c1 && code == 3)
        out &= 0xFFFFFFu;
    return out;
}

/* The texture data for format f (texels or blocks, row by row) and its decoded 32 x 32 ARGB */
static void make(int f, uint8_t *data, uint32_t *ref)
{
    int x, y, i;
    if (f >= FDXT1) {
        const int bs = f == FDXT1 ? 8 : 16;
        for (i = 0; i < 64 * bs; i++)
            data[i] = (uint8_t)rnd();
        for (y = 0; y < TS; y++)
            for (x = 0; x < TS; x++) {
                const uint8_t *blk = data + ((y / 4) * 8 + x / 4) * bs;
                const int tx = x & 3, ty = y & 3;
                uint32_t c = dxt_colour(blk + (bs == 16 ? 8 : 0), tx, ty, f == FDXT1), a = c >> 24;
                if (f == FDXT3)
                    a = widen((blk[(ty * 4 + tx) / 2] >> (((ty * 4 + tx) & 1) * 4)) & 15u, 4);
                else if (f == FDXT5) {
                    const uint32_t a0 = blk[0], a1 = blk[1];
                    const int bit = 3 * (ty * 4 + tx);
                    uint64_t v = 0;
                    uint32_t code;
                    for (i = 0; i < 6; i++)
                        v |= (uint64_t)blk[2 + i] << (8 * i);
                    code = (uint32_t)(v >> bit) & 7u;
                    if (code == 0) a = a0;
                    else if (code == 1) a = a1;
                    else if (a0 > a1) a = ((8 - code) * a0 + (code - 1) * a1) / 7;
                    else if (code == 6) a = 0;
                    else if (code == 7) a = 255;
                    else a = ((6 - code) * a0 + (code - 1) * a1) / 5;
                }
                ref[y * TS + x] = (c & 0xFFFFFFu) | a << 24;
            }
        return;
    }
    for (i = 0; i < TS * TS; i++) {
        const uint32_t r = rnd();
        switch (f) {
        case F565: ((uint16_t *)data)[i] = (uint16_t)r; ref[i] = from565(r & 0xFFFFu); break;
        case F1555:
            ((uint16_t *)data)[i] = (uint16_t)r;
            ref[i] = argb(r & 0x8000u ? 255 : 0, widen((r >> 10) & 31u, 5), widen((r >> 5) & 31u, 5), widen(r & 31u, 5));
            break;
        case F4444:
            ((uint16_t *)data)[i] = (uint16_t)r;
            ref[i] = argb(widen((r >> 12) & 15u, 4), widen((r >> 8) & 15u, 4), widen((r >> 4) & 15u, 4), widen(r & 15u, 4));
            break;
        case F8888: {
            const uint32_t v = r ^ rnd() << 24;
            ((uint32_t *)data)[i] = v;
            ref[i] = v;
            break;
        }
        case FL8: data[i] = (uint8_t)r; ref[i] = argb(255, r & 255u, r & 255u, r & 255u); break;
        case FI8: data[i] = (uint8_t)r; ref[i] = argb(r & 255u, r & 255u, r & 255u, r & 255u); break;
        case FA8: data[i] = (uint8_t)r; ref[i] = argb(r & 255u, 255, 255, 255); break;   /* (GL's RGB: the
                                                                                   * fragment's; white vertices) */
        default:  /* A4L4 */
            data[i] = (uint8_t)r;
            ref[i] = argb(widen((r >> 4) & 15u, 4), widen(r & 15u, 4), widen(r & 15u, 4), widen(r & 15u, 4));
            break;
        }
    }
}

static uint32_t read_px(const savage_mode *m, int x, int y)
{
    const volatile uint8_t *q = savage.fb + (uint32_t)y * m->pitch_bytes + (uint32_t)x * (uint32_t)(bpp / 8);
    if (bpp == 16)
        return from565(*(const volatile uint16_t *)q);
    return *(const volatile uint32_t *)q;
}

static int chan_err(uint32_t a, uint32_t b)       /* (the largest RGB channel difference) */
{
    int c, e = 0;
    for (c = 0; c < 24; c += 8) {
        int d = (int)((a >> c) & 0xFFu) - (int)((b >> c) & 0xFFu);
        if (d < 0) d = -d;
        if (d > e) e = d;
    }
    return e;
}

/* A quad from (x0, y0), w x h pixels, u from u0 to u1 and v from v0 to v1 across it */
static void quad(int x0, int y0, int w, int h, float u0, float u1, float v0, float v1)
{
    static const int corner[6] = { 0, 1, 2, 0, 2, 3 };
    savage_vertex v[6];
    int i;
    memset(v, 0, sizeof v);
    for (i = 0; i < 6; i++) {
        const int c = corner[i], right = c == 1 || c == 2, bottom = c >= 2;
        v[i].x = (float)(x0 + (right ? w : 0)), v[i].y = (float)(y0 + (bottom ? h : 0)), v[i].z = 0.5f, v[i].rhw = 1.0f;
        v[i].argb = 0xFFFFFFFFu;
        v[i].u0 = right ? u1 : u0, v[i].v0 = bottom ? v1 : v0;
    }
    savage_prim(SAVAGE_PRIM_LIST, v, 6);
}

static void unit(uint32_t addr, unsigned fmt, int log2w, unsigned filt, unsigned umode, unsigned vmode)
{
    SAVAGE_3D(SAVAGE_R_TEXDESCR) = (uint32_t)log2w | (uint32_t)log2w << 4 | fmt << 8 | 1u << 25 | 3u << 29;
    SAVAGE_3D(SAVAGE_R_TEXCTRL0) = filt | 8u << 3 | umode << 16 | vmode << 18 | 1u << 21;
    SAVAGE_3D(SAVAGE_R_TEXADDR0) = addr | 2u;
    SAVAGE_3D(SAVAGE_R_TEXBLEND0) = SAVAGE_TBC_COPY;
}

static int wrap_coord(int t, int n, int mode)     /* a texel index under a wrap mode (0 wrap, 1 clamp, 2 mirror) */
{
    if (mode == 0)
        return ((t % n) + n) % n;
    if (mode == 1)
        return t < 0 ? 0 : t >= n ? n - 1 : t;
    t = ((t % (2 * n)) + 2 * n) % (2 * n);
    return t < n ? t : 2 * n - 1 - t;
}

int main(int argc, char **argv)
{
    static uint8_t data[TS * TS * 4];
    static uint32_t ref[NF][TS * TS];
    static uint32_t small[16];
    static const int wrapu[4] = { 0, 1, 2, 0 }, wrapv[4] = { 0, 1, 2, 1 };
    static const char *wname[4] = { "wrap", "clamp", "mirror", "wrap-u clamp-v" };
    savage_mode m;
    int i, f, x, y, ok, tol, tol0, all_fmt = 1, all_wrap = 1;
    uint32_t addr;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "bpp=", 4)) bpp = atoi(argv[i] + 4);
    tol = tol0 = bpp == 16 ? 8 : 3;
    hx_init(1, argv, "sfmt");
    if (savage_find() != 0 || savage_map() != 0 || savage_find_mode(W, H, bpp, &m) != 0 || savage_set_mode(&m) != 0 ||
        savage_bci_init(1) != 0) {
        hx_test("find", 0, "no Savage4, no 640x480x%d mode, or no BCI", bpp);
        hx_done(1);
    }
    hx_test("find", 1, "Savage4 rev %02x, mode %03x", savage.revision, m.mode);
    savage_bci_gbd(0, m.pitch_bytes / (bpp / 8), bpp, SAVAGE_BD_TILE_NONE);
    memset((void *)(savage.fb + BACK), 0, 1300u * 1024u);
    savage_3d_init(BACK, W, H, bpp, 0, 0);
    savage_3d_skip(SAVAGE_SKIP_C1 | SAVAGE_SKIP_ST1);
    /* the formats: 64 x 64 quads, 8 a row from (8, 8), 72 apart */
    for (f = 0, addr = TEX; f < NF; f++, addr += 0x10000u) {
        make(f, data, ref[f]);
        savage_tex_upload(savage.fb + addr, kind[f], TS, TS, 0, data);
        unit(addr, tft[f], 5, 0, 0, 0);
        quad(8 + (f % 8) * 72, 8 + (f / 8) * 72, 64, 64, 0.0f, 1.0f, 0.0f, 1.0f);
    }
    /* the wraps: a 4 x 4 565 texture, 64 x 64 quads at y 168; u, v -1.5..2.5 shifted an eighth of a texel */
    for (i = 0; i < 16; i++) {
        const uint32_t r = rnd() & 0xFFFFu;
        ((uint16_t *)data)[i] = (uint16_t)r;
        small[i] = from565(r);
    }
    savage_tex_upload(savage.fb + addr, SAVAGE_TEX_16, 4, 4, 0, data);
    for (i = 0; i < 4; i++) {
        unit(addr, SAVAGE_TFT_RGB565, 2, 0, (unsigned)wrapu[i], (unsigned)wrapv[i]);
        quad(8 + i * 72, 168, 64, 64, -1.5f + 1.0f / 32, 2.5f + 1.0f / 32, -1.5f + 1.0f / 32, 2.5f + 1.0f / 32);
    }
    /* bilinear: the same texture, 64 x 64 at (8, 248), clamp */
    unit(addr, SAVAGE_TFT_RGB565, 2, 1, 1, 1);
    quad(8, 248, 64, 64, 0.0f, 1.0f, 0.0f, 1.0f);
    ok = savage_bci_idle_wait(2000000u) == 0;
    hx_test("drawn", ok, ok ? "the engine went idle" : "the engine never went idle");
    {   /* the tiled back to the linear screen (STEX's blit) */
        uint32_t b[10];
        const uint32_t bd = SAVAGE_BD_BPP(bpp) | SAVAGE_BD_BW_DISABLE;
        b[0] = SAVAGE_BCI_SET_REG(0xE4, 2), b[1] = BACK;
        b[2] = bd | (bpp == 16 ? SAVAGE_BD_TILE_16 : SAVAGE_BD_TILE_32) | SAVAGE_BD_STRIDE(W);
        b[3] = SAVAGE_BCI_SET_REG(0xE2, 2), b[4] = 0, b[5] = bd | SAVAGE_BD_STRIDE(m.pitch_bytes / (bpp / 8));
        b[6] = SAVAGE_BCI_RECT | 0x01000000u | 0x02000000u | 0x00000800u | 0x00000100u | (0xCCu << 16);
        b[7] = 0, b[8] = 0, b[9] = (uint32_t)H << 16 | (uint32_t)W;
        (void)savage_bci_out(b, 10);
        (void)savage_bci_idle_wait(500000u);
    }
    for (f = 0; f < NF; f++) {
        int within = 0, exact = 0, worst = 0, shown = 0;
        unsigned amin = 255, amax = 0;
        const int tol = f >= FDXT1 && bpp == 32 ? 4 : tol0;    /* (DXT's interpolated colours: 4 at 32 bits) */
        const int qx = 8 + (f % 8) * 72, qy = 8 + (f / 8) * 72;
        for (y = 0; y < 64; y++)
            for (x = 0; x < 64; x++) {
                const uint32_t got = read_px(&m, qx + x, qy + y), want = ref[f][(y / 2) * TS + x / 2];
                const int e = chan_err(got, want);
                if (bpp == 32) {
                    if (got >> 24 < amin) amin = got >> 24;
                    if (got >> 24 > amax) amax = got >> 24;
                }
                if (e <= tol) within++;
                if (e == 0) exact++;
                if (e > worst) worst = e;
                if (e > tol && shown < 3) {
                    hx_log("SFMT-PIX %s %d,%d: got %08lx want %08lx (texel %d,%d)", fname[f], x, y, (unsigned long)got,
                           (unsigned long)want, x / 2, y / 2);
                    shown++;
                }
            }
        if (f >= FDXT1 && within != 4096) {     /* (the first block with a miss: its words and its 16 texels) */
            const int bs = f == FDXT1 ? 8 : 16;
            int bx, by, dumped = 0;
            uint8_t blkd[16];
            rng = 12345u;                       /* (the data again: the same generator from the start) */
            {
                int g;
                for (g = 0; g <= f; g++)
                    make(g, data, ref[g]);
            }
            for (by = 0; by < 8 && !dumped; by++)
                for (bx = 0; bx < 8 && !dumped; bx++) {
                    int tx, ty, miss = 0;
                    for (ty = 0; ty < 4; ty++)
                        for (tx = 0; tx < 4; tx++)
                            if (chan_err(read_px(&m, qx + 2 * (bx * 4 + tx), qy + 2 * (by * 4 + ty)),
                                         ref[f][(by * 4 + ty) * TS + bx * 4 + tx]) > tol)
                                miss = 1;
                    if (!miss)
                        continue;
                    memcpy(blkd, data + (by * 8 + bx) * bs, (size_t)bs);
                    hx_log("SFMT-BLK %s block %d,%d: %02x%02x%02x%02x%02x%02x%02x%02x %02x%02x%02x%02x%02x%02x%02x%02x",
                           fname[f], bx, by, blkd[0], blkd[1], blkd[2], blkd[3], blkd[4], blkd[5], blkd[6], blkd[7],
                           bs == 16 ? blkd[8] : 0, bs == 16 ? blkd[9] : 0, bs == 16 ? blkd[10] : 0, bs == 16 ? blkd[11] : 0,
                           bs == 16 ? blkd[12] : 0, bs == 16 ? blkd[13] : 0, bs == 16 ? blkd[14] : 0, bs == 16 ? blkd[15] : 0);
                    for (ty = 0; ty < 4; ty++)
                        hx_log("SFMT-BLK   row %d got %08lx %08lx %08lx %08lx want %08lx %08lx %08lx %08lx", ty,
                               (unsigned long)read_px(&m, qx + 2 * (bx * 4), qy + 2 * (by * 4 + ty)),
                               (unsigned long)read_px(&m, qx + 2 * (bx * 4 + 1), qy + 2 * (by * 4 + ty)),
                               (unsigned long)read_px(&m, qx + 2 * (bx * 4 + 2), qy + 2 * (by * 4 + ty)),
                               (unsigned long)read_px(&m, qx + 2 * (bx * 4 + 3), qy + 2 * (by * 4 + ty)),
                               (unsigned long)ref[f][(by * 4 + ty) * TS + bx * 4], (unsigned long)ref[f][(by * 4 + ty) * TS + bx * 4 + 1],
                               (unsigned long)ref[f][(by * 4 + ty) * TS + bx * 4 + 2], (unsigned long)ref[f][(by * 4 + ty) * TS + bx * 4 + 3]);
                    dumped = 1;
                }
        }
        if (bpp == 32)
            hx_log("SFMT-FMT %-4s: %4d of 4096 within %d, %4d exact, worst %3d; alpha written %u..%u", fname[f], within,
                   tol, exact, worst, amin, amax);
        else
            hx_log("SFMT-FMT %-4s: %4d of 4096 within %d, %4d exact, worst %3d", fname[f], within, tol, exact, worst);
        if (within != 4096)
            all_fmt = 0;
    }
    hx_test("formats", all_fmt, all_fmt ? "every format's texels right" : "some formats wrong (SFMT-FMT lines)");
    for (i = 0; i < 4; i++) {
        int bad = 0;
        for (y = 0; y < 64; y++)
            for (x = 0; x < 64; x++) {
                /* (texel coordinate: -6 + 1/8 + x/4 a pixel; floor is the index) */
                const int tu = (int)((x + 0.5) / 4.0 + 1000.0) - 1000 - 6, tv = (int)((y + 0.5) / 4.0 + 1000.0) - 1000 - 6;
                const uint32_t want = small[wrap_coord(tv, 4, wrapv[i]) * 4 + wrap_coord(tu, 4, wrapu[i])];
                if (chan_err(read_px(&m, 8 + i * 72 + x, 168 + y), want) > tol) {
                    if (bad < 2)
                        hx_log("SFMT-PIX %s %d,%d: got %08lx want %08lx", wname[i], x, y,
                               (unsigned long)read_px(&m, 8 + i * 72 + x, 168 + y), (unsigned long)want);
                    bad++;
                }
            }
        hx_log("SFMT-WRAP %-14s: %d of 4096 pixels wrong", wname[i], bad);
        if (bad)
            all_wrap = 0;
    }
    hx_test("wraps", all_wrap, all_wrap ? "wrap, clamp and mirror as GL's" : "a wrap mode differs (SFMT-WRAP lines)");
    {   /* bilinear: pixel (x, y) samples s = x / 16 texels (whole-pixel centres); GL's texel centres at +0.5 */
        int o, worst[2] = { 0, 0 };
        long sum[2] = { 0, 0 };
        for (o = 0; o < 2; o++)
            for (y = 0; y < 64; y++)
                for (x = 0; x < 64; x++) {
                    const double s = x / 16.0 - (o == 0 ? 0.5 : 0.0), t = y / 16.0 - (o == 0 ? 0.5 : 0.0);
                    const int s0 = s < 0 ? -1 : (int)s, t0 = t < 0 ? -1 : (int)t;
                    const double fs = s - s0, ft = t - t0;
                    uint32_t want = 0;
                    int c, e;
                    for (c = 0; c < 24; c += 8) {
                        const int sa = s0 < 0 ? 0 : s0 > 3 ? 3 : s0, sb = s0 + 1 > 3 ? 3 : s0 + 1;
                        const int ta = t0 < 0 ? 0 : t0 > 3 ? 3 : t0, tb = t0 + 1 > 3 ? 3 : t0 + 1;
                        const double v = (1 - fs) * (1 - ft) * ((small[ta * 4 + sa] >> c) & 255u) +
                                         fs * (1 - ft) * ((small[ta * 4 + sb] >> c) & 255u) +
                                         (1 - fs) * ft * ((small[tb * 4 + sa] >> c) & 255u) +
                                         fs * ft * ((small[tb * 4 + sb] >> c) & 255u);
                        want |= (uint32_t)(v + 0.5) << c;
                    }
                    e = chan_err(read_px(&m, 8 + x, 248 + y), want);
                    sum[o] += e;
                    if (e > worst[o]) worst[o] = e;
                }
        hx_log("SFMT-BILIN texel centres at +0.5 (GL): mean error %ld.%02ld, worst %d", sum[0] / 4096,
               sum[0] % 4096 * 100 / 4096, worst[0]);
        hx_log("SFMT-BILIN texel centres at 0:          mean error %ld.%02ld, worst %d", sum[1] / 4096,
               sum[1] % 4096 * 100 / 4096, worst[1]);
        hx_test("bilinear", worst[0] <= 12, "GL's model within %d levels at worst (12 allowed)", worst[0]);
    }
    savage_text_mode();
    savage_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
