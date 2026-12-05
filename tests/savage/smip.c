/* smip.c - SMIP: which mipmap level the S3 Savage4 samples (the Savage4 plan's S4-3, docs/savage.md), DMIP's twin: a
 * 128 x 128 texture whose eight levels are each one colour, in the chip's tiled layout (tex.c, Mesa's savagetex.c: the
 * last three levels, 4 x 4, 2 x 2 and 1 x 1, share one area), drawn point-sampled with mipmaps (TexCtrl filterMode 0,
 * mipmapEnable, dMax 7) on 22-pixel quads with a chosen footprint: the texture's derivatives (texels a pixel) the same
 * over the quad. The colour at a quad's centre says which level the chip took. Sweeps of the scale k = 2^(j/8):
 *
 *   iso      k along both axes, j = -4..68 (0.7 to 256: every level, the packed small ones too)
 *   rot45    the same turned 45 degrees, j = -4..36       (the longest derivative k; the largest single one k/1.41;
 *                                                           the sum of absolute ones 1.41 k)
 *   rot30    turned 30 degrees                            (k; 0.87 k; 1.37 k)
 *   xonly    k along x, 1 along y                         (a rule by the larger axis: k; by the area: sqrt k)
 *   yonly    1 along x, k along y
 *
 *   SMIP [bpp=16|32] [dbias=B] [dfrac=1]   (TexCtrl's dBias, 9 bits signed, 1/32 of a level by Mesa, 0 by default;
 *                                           its useDFraction bit, which Mesa never sets)
 *   SMIP tri=1 [...]                       (trilinear, TFM_Trilin: level n's green is 32 n and its red full in odd
 *                                           levels, so a quad's green / 32 is the level the chip blended to, its red
 *                                           the fraction; SMIP-LOD lines instead of the level tests; filt=N sets
 *                                           filterMode itself; tri=2 and 3: the same texture in unit 1 as well,
 *                                           texBLoopEn, unit 1 passing unit 0's result on (2) or taking its own
 *                                           texel (3): Mesa's two-unit set-up)
 *
 * Lines: SMIP-SWEEP NAME: a digit for each j (the level, or ? for a pixel that is no level's colour), SMIP-STEP NAME:
 * the k at which each level is first taken. Tests: find, drawn, levels (iso takes every level 0-7 in order, each
 * exactly its colour: the small levels' places in their shared area), clean (no ? anywhere). SMIP-PERSP: the levels down
 * the middle of a quad in perspective (1/w from 1/8 at the top to 1), every 5 rows. Into a tiled back buffer,
 * blitted to the screen. */
#include "hx.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define BACK (4u << 20)
#define TEX (8u << 20)
#define TS 128
#define Q 22
#define NS 5

static const uint32_t col32[8] = { 0xFF0000u, 0x00FF00u, 0x0000FFu, 0xFFFF00u, 0xFF00FFu, 0x00FFFFu, 0xFFFFFFu, 0x808080u };
static int bpp = 16, tri = 0, filt = -1;

static uint32_t col_of(int n)
{
    const uint32_t c = tri ? (n & 1 ? 0xFF0000u : 0u) | (uint32_t)(32 * n) << 8 : col32[n];
    if (bpp == 32)
        return c;
    return ((c >> 8) & 0xF800u) | ((c >> 5) & 0x07E0u) | ((c >> 3) & 0x001Fu);
}

/* (at 32 bits, within 8 levels a channel: STEX found the 32-bit texture path within 3) */
static int level_of(uint32_t p)
{
    int i, c;
    for (i = 0; i < 8; i++) {
        const uint32_t w = col_of(i);
        if (bpp == 16) {
            if (p == w)
                return i;
            continue;
        }
        for (c = 0; c < 24; c += 8) {
            const int d = (int)((p >> c) & 0xFFu) - (int)((w >> c) & 0xFFu);
            if (d > 8 || d < -8)
                break;
        }
        if (c == 24)
            return i;
    }
    return -1;
}

static int sweep_len(int s) { return s == 0 ? 73 : 41; }

/* A quad at (x, y), Q pixels a side, its centre the texture's (0.5, 0.5), with the derivatives m (texels a pixel) */
static void quad(float x, float y, const double m[4])
{
    static const int corner[6] = { 0, 1, 2, 0, 2, 3 };
    savage_vertex v[6];
    int i;
    memset(v, 0, sizeof v);
    for (i = 0; i < 6; i++) {
        const int c = corner[i];
        const double dx = ((c == 1 || c == 2) ? Q : 0) - Q / 2.0, dy = (c >= 2 ? Q : 0) - Q / 2.0;
        v[i].x = x + (float)(dx + Q / 2.0), v[i].y = y + (float)(dy + Q / 2.0), v[i].z = 0.5f, v[i].rhw = 1.0f;
        v[i].argb = 0xFFFFFFFFu;
        v[i].u0 = (float)(0.5 + (m[0] * dx + m[1] * dy) / TS), v[i].v0 = (float)(0.5 + (m[2] * dx + m[3] * dy) / TS);
        v[i].u1 = v[i].u0, v[i].v1 = v[i].v0;
    }
    savage_prim(SAVAGE_PRIM_LIST, v, 6);
}

int main(int argc, char **argv)
{
    static const char *names[NS] = { "iso", "rot45", "rot30", "xonly", "yonly" };
    static uint32_t data[TS * TS];
    savage_mode m;
    int i, j, s, n, idx, dbias = 0, dfrac = 0, ok, unknown = 0, ordered = 1, last_iso = -1, seen = 0;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "bpp=", 4)) bpp = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "dbias=", 6)) dbias = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "dfrac=", 6)) dfrac = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "tri=", 4)) tri = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "filt=", 5)) filt = atoi(argv[i] + 5);
    hx_init(1, argv, "smip");
    if (savage_find() != 0 || savage_map() != 0 || savage_find_mode(W, H, bpp, &m) != 0 || savage_set_mode(&m) != 0 ||
        savage_bci_init(1) != 0) {
        hx_test("find", 0, "no Savage4, no 640x480x%d mode, or no BCI", bpp);
        hx_done(1);
    }
    hx_test("find", 1, "Savage4 rev %02x, mode %03x, dbias %d, dfrac %d, tri %d", savage.revision, m.mode, dbias, dfrac,
            tri);
    savage_bci_gbd(0, m.pitch_bytes / (bpp / 8), bpp, SAVAGE_BD_TILE_NONE);
    for (n = 0; n < 8; n++) {                   /* (each level one colour, uploaded at its own place) */
        const int sz = TS >> n;
        for (i = 0; i < sz * sz; i++) {
            if (bpp == 16)
                ((uint16_t *)data)[i] = (uint16_t)col_of(n);
            else
                data[i] = 0xFF000000u | col_of(n);
        }
        savage_tex_upload(savage.fb + TEX, bpp == 16 ? SAVAGE_TEX_16 : SAVAGE_TEX_32, TS, TS, n, data);
    }
    hx_log("SMIP texture %lu bytes", (unsigned long)savage_tex_bytes(bpp == 16 ? SAVAGE_TEX_16 : SAVAGE_TEX_32, TS, TS, 8));
    memset((void *)(savage.fb + BACK), 0, 1300u * 1024u);
    savage_3d_init(BACK, W, H, bpp, 0, 0);
    SAVAGE_3D(SAVAGE_R_TEXDESCR) = 7u | 7u << 4 | (bpp == 16 ? SAVAGE_TFT_RGB565 : SAVAGE_TFT_ARGB8888) << 8 |
                                   1u << 25 | 3u << 29;                 /* (128 x 128, unit 0 on) */
    SAVAGE_3D(SAVAGE_R_TEXCTRL0) = (filt >= 0 ? (uint32_t)filt & 3u : tri ? 3u : 0u) | 1u << 2 | ((uint32_t)dbias & 0x1FFu) << 3 | 7u << 12 |
                                   (dfrac ? 1u << 20 : 0u) | 1u << 21;
    SAVAGE_3D(SAVAGE_R_TEXADDR0) = TEX | 2u;
    SAVAGE_3D(SAVAGE_R_TEXBLEND0) = SAVAGE_TBC_DECAL;
    savage_3d_skip(SAVAGE_SKIP_C1 | SAVAGE_SKIP_ST1);
    if (tri >= 2) {     /* (tri=2: unit 1 too, the same texture, texBLoopEn, trilinear on both; unit 1 passes unit 0's
                         * result (tri=2) or takes its own texel (tri=3)) */
        SAVAGE_3D(SAVAGE_R_TEXDESCR) |= (7u | 7u << 4 | (bpp == 16 ? SAVAGE_TFT_RGB565 : SAVAGE_TFT_ARGB8888) << 8) << 12 |
                                        1u << 26 | 1u << 24;
        SAVAGE_3D(SAVAGE_R_TEXCTRL1) = SAVAGE_3D(SAVAGE_R_TEXCTRL0);
        SAVAGE_3D(SAVAGE_R_TEXADDR1) = TEX | 2u;
        SAVAGE_3D(SAVAGE_R_TEXBLEND1) = tri == 2 ? SAVAGE_TBC_NOTEXMAP1 : 0x00870410u;    /* (Mesa's Decal1) */
        savage_3d_skip(SAVAGE_SKIP_C1);
    }
    for (s = 0, idx = 0; s < NS; s++)
        for (j = 0; j < sweep_len(s); j++, idx++) {
            const double k = pow(2.0, (j - 4) / 8.0), a = s == 1 ? 0.78539816 : 0.52359878;
            double mm[4];
            if (s == 0) mm[0] = k, mm[1] = 0, mm[2] = 0, mm[3] = k;
            else if (s <= 2) mm[0] = k * cos(a), mm[1] = -k * sin(a), mm[2] = k * sin(a), mm[3] = k * cos(a);
            else if (s == 3) mm[0] = k, mm[1] = 0, mm[2] = 0, mm[3] = 1;
            else mm[0] = 1, mm[1] = 0, mm[2] = 0, mm[3] = k;
            quad((float)(2 + (idx % 26) * 24), (float)(2 + (idx / 26) * 24), mm);
        }
    {   /* (a quad in perspective, 200 x 200 at (420, 260): its top edge 8 times as far as its bottom (1/w 1/8 to 1),
         * the texture 8 times across: per-pixel levels change down its middle column; per-triangle ones don't) */
        static const int corner[6] = { 0, 1, 2, 0, 2, 3 };
        savage_vertex v[6];
        memset(v, 0, sizeof v);
        for (i = 0; i < 6; i++) {
            const int c = corner[i], right = c == 1 || c == 2, bottom = c >= 2;
            v[i].x = right ? 620.0f : 420.0f, v[i].y = bottom ? 460.0f : 260.0f, v[i].z = 0.5f;
            v[i].rhw = bottom ? 1.0f : 0.125f, v[i].argb = 0xFFFFFFFFu;
            v[i].u0 = right ? 8.0f : 0.0f, v[i].v0 = bottom ? 8.0f : 0.0f;
        }
        savage_prim(SAVAGE_PRIM_LIST, v, 6);
    }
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
    for (s = 0, idx = 0; s < NS; s++) {
        char line[80], steps[200];
        int last = -1, pos = 0;
        steps[0] = 0;
        if (tri) {                              /* (the level blended to: green / 32; the fraction: red) */
            char l[200];
            int len = 0;
            for (j = 0; j < sweep_len(s); j++, idx++) {
                /* (the mean over the quad's middle 16 x 16 pixels, and how many differ from its first: a level
                 * dithered pixel by pixel shows as a mean between levels with mixed pixels) */
                long gs = 0, rs = 0;
                int mixed = 0, xx, yy, g, r;
                uint32_t first = 0;
                for (yy = 0; yy < 16; yy++)
                    for (xx = 0; xx < 16; xx++) {
                        const int x = 2 + (idx % 26) * 24 + 3 + xx, y = 2 + (idx / 26) * 24 + 3 + yy;
                        const volatile uint8_t *q = savage.fb + (uint32_t)y * m.pitch_bytes + (uint32_t)x * (uint32_t)(bpp / 8);
                        const uint32_t p = bpp == 16 ? *(const volatile uint16_t *)q : *(const volatile uint32_t *)q & 0xFFFFFFu;
                        gs += bpp == 16 ? (long)((p >> 5) & 0x3Fu) * 4 : (long)((p >> 8) & 0xFFu);
                        rs += bpp == 16 ? (long)((p >> 11) & 0x1Fu) * 8 : (long)((p >> 16) & 0xFFu);
                        if (xx == 0 && yy == 0)
                            first = p;
                        else if (p != first)
                            mixed++;
                    }
                g = (int)(gs * 100 / 256 / 32), r = (int)(rs / 256);
                if (j % 10 == 0)
                    len = sprintf(l, "SMIP-LOD %-5s j=%2d:", names[s], j - 4);
                len += sprintf(l + len, " %d.%02d/%d/%d", g / 100, g % 100, r, mixed);
                if (j % 10 == 9 || j + 1 == sweep_len(s))
                    hx_log("%s", l);
            }
            continue;
        }
        for (j = 0; j < sweep_len(s); j++, idx++) {
            const int x = 2 + (idx % 26) * 24 + Q / 2, y = 2 + (idx / 26) * 24 + Q / 2;
            const volatile uint8_t *q = savage.fb + (uint32_t)y * m.pitch_bytes + (uint32_t)x * (uint32_t)(bpp / 8);
            const uint32_t p = bpp == 16 ? *(const volatile uint16_t *)q : *(const volatile uint32_t *)q & 0xFFFFFFu;
            const int lv = level_of(p);
            line[j] = lv < 0 ? '?' : (char)('0' + lv);
            if (lv < 0) {
                if (unknown < 4)
                    hx_log("SMIP-PIX %s j=%d: %06lx is no level's colour", names[s], j, (unsigned long)p);
                unknown++;
            }
            if (lv > last && lv >= 0) {
                pos += sprintf(steps + pos, " %d@%.2f", lv, pow(2.0, (j - 4) / 8.0));
                last = lv;
            }
            if (s == 0 && lv >= 0) {
                if (lv < last_iso)
                    ordered = 0;
                if (lv > last_iso)
                    seen |= 1 << lv;
                last_iso = lv;
            }
        }
        line[sweep_len(s)] = 0;
        hx_log("SMIP-SWEEP %-5s: %s", names[s], line);
        hx_log("SMIP-STEP  %-5s:%s", names[s], steps);
    }
    {   /* the perspective quad's middle column, every 5 rows from the top */
        char line[48];
        int k2 = 0, y;
        for (y = 262; y < 460; y += 5) {
            const volatile uint8_t *q = savage.fb + (uint32_t)y * m.pitch_bytes + 520u * (uint32_t)(bpp / 8);
            const uint32_t p = bpp == 16 ? *(const volatile uint16_t *)q : *(const volatile uint32_t *)q & 0xFFFFFFu;
            const int lv = tri ? (int)(((bpp == 16 ? ((p >> 5) & 0x3Fu) * 4 : (p >> 8) & 0xFFu) + 16) / 32) : level_of(p);
            line[k2++] = lv < 0 ? '?' : (char)('0' + lv);
        }
        line[k2] = 0;
        hx_log("SMIP-PERSP top to bottom: %s", line);
    }
    if (!tri) {
        hx_test("levels", ordered && seen == 0xFF, "iso took levels %02x (all eight: ff)%s", seen,
                ordered ? "" : ", not in order");
        hx_test("clean", unknown == 0, "%d quad centres no level's colour", unknown);
    }
    savage_text_mode();
    savage_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
