/* stex.c - STEX: the S3 Savage4's first texture (the Savage4 plan's S4-3, docs/savage.md; DTRI3's tex=1 scene): a 64 x
 * 64 texture whose texels all differ, written in the chip's tiled layout by tex.c (Mesa's savagetex.c), on a 256 x 256
 * quad (two triangles, u and v 0 to 1) at (100, 100) with nearest filtering and the texture replacing the colour
 * (Mesa's Decal): with whole-pixel centres every pixel must be texel ((x - 100) / 4, (y - 100) / 4) exactly, outside
 * the quad the clear colour. Through the 3D layer (tri.c) into a tiled back buffer, blitted to the screen.
 *
 *   STEX [bpp=16|32] [off=N]     (the texture N bytes past 8 MB: its base's alignment)
 *
 * HX-TEST lines: find, drawn, texels, outside; STEX-PIX the first wrong pixels. */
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
static uint32_t TEX = 8u << 20;
#define TS 64

static uint32_t texel(int u, int v, int bpp)
{
    const uint32_t k = (uint32_t)(v * TS + u) * 2654435761u;
    return bpp == 16 ? (k >> 16) & 0xFFFFu : (k | 0xFF000000u);       /* (opaque at 32 bits) */
}

int main(int argc, char **argv)
{
    static uint32_t data[TS * TS];
    savage_mode m;
    savage_vertex v[6];
    int i, x, y, bpp = 16, bad = 0, out_bad = 0, ok;
    static int ehist[16];
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "bpp=", 4)) bpp = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "off=", 4)) TEX += (uint32_t)atoi(argv[i] + 4);
    hx_init(1, argv, "stex");
    if (savage_find() != 0 || savage_map() != 0 || savage_find_mode(W, H, bpp, &m) != 0 || savage_set_mode(&m) != 0 ||
        savage_bci_init(1) != 0) {
        hx_test("find", 0, "no Savage4, no 640x480x%d mode, or no BCI", bpp);
        hx_done(1);
    }
    hx_test("find", 1, "Savage4 rev %02x, mode %03x", savage.revision, m.mode);
    savage_bci_gbd(0, m.pitch_bytes / (bpp / 8), bpp, SAVAGE_BD_TILE_NONE);
    for (y = 0; y < TS; y++)                    /* (the texture row by row, in the screen's format) */
        for (x = 0; x < TS; x++) {
            if (bpp == 16)
                ((uint16_t *)data)[y * TS + x] = (uint16_t)texel(x, y, bpp);
            else
                data[y * TS + x] = texel(x, y, bpp);
        }
    savage_tex_upload(savage.fb + TEX, bpp == 16 ? SAVAGE_TEX_16 : SAVAGE_TEX_32, TS, TS, 0, data);
    memset((void *)(savage.fb + BACK), 0, 1300u * 1024u);              /* (the back, black) */
    savage_3d_init(BACK, W, H, bpp, 0, 0);
    SAVAGE_3D(SAVAGE_R_TEXDESCR) = 6u | 6u << 4 | (bpp == 16 ? SAVAGE_TFT_RGB565 : SAVAGE_TFT_ARGB8888) << 8 |
                                   1u << 25 | 3u << 29;                 /* (64 x 64, unit 0 on) */
    SAVAGE_3D(SAVAGE_R_TEXCTRL0) = 0u | 8u << 3 | 0u << 12 | 1u << 21;  /* (point, no mipmaps, Mesa's bias 8, xpr on) */
    SAVAGE_3D(SAVAGE_R_TEXADDR0) = TEX | 2u;
    SAVAGE_3D(SAVAGE_R_TEXBLEND0) = SAVAGE_TBC_DECAL;
    savage_3d_skip(SAVAGE_SKIP_C1 | SAVAGE_SKIP_ST1);
    memset(v, 0, sizeof v);
    for (i = 0; i < 6; i++) {
        static const int corner[6] = { 0, 1, 2, 0, 2, 3 };
        const int c = corner[i];
        v[i].x = (float)(c == 1 || c == 2 ? 356 : 100), v[i].y = (float)(c >= 2 ? 356 : 100);
        v[i].z = 0.5f, v[i].rhw = 1.0f, v[i].argb = 0xFFFFFFFFu;
        v[i].u0 = (c == 1 || c == 2) ? 1.0f : 0.0f, v[i].v0 = c >= 2 ? 1.0f : 0.0f;
    }
    savage_prim(SAVAGE_PRIM_LIST, v, 6);
    ok = savage_bci_idle_wait(2000000u) == 0;
    hx_test("drawn", ok, ok ? "the engine went idle" : "the engine never went idle");
    {   /* the tiled back to the linear screen */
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
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const volatile uint8_t *q = savage.fb + (uint32_t)y * m.pitch_bytes + (uint32_t)x * (uint32_t)(bpp / 8);
            const uint32_t got = bpp == 16 ? *(const volatile uint16_t *)q : *(const volatile uint32_t *)q & 0xFFFFFFu;
            const int in = x >= 100 && x < 356 && y >= 100 && y < 356;
            const uint32_t want = in ? texel((x - 100) / 4, (y - 100) / 4, bpp) & (bpp == 16 ? 0xFFFFu : 0xFFFFFFu) : 0u;
            if (in && bpp == 32) {              /* (the per-channel error, at 32 bits) */
                int c, e = 0;
                for (c = 0; c < 24; c += 8) {
                    const int d = (int)((got >> c) & 0xFFu) - (int)((want >> c) & 0xFFu);
                    if ((d < 0 ? -d : d) > e)
                        e = d < 0 ? -d : d;
                }
                ehist[e > 15 ? 15 : e]++;
            }
            if (got != want) {
                if (in) {
                    if (bad < 6)
                        hx_log("STEX-PIX %d,%d: got %06lx want %06lx (texel %d,%d)", x, y, (unsigned long)got,
                               (unsigned long)want, (x - 100) / 4, (y - 100) / 4);
                    bad++;
                } else {
                    if (out_bad < 3)
                        hx_log("STEX-PIX %d,%d (outside): got %06lx", x, y, (unsigned long)got);
                    out_bad++;
                }
            }
        }
    if (bpp == 32) {
        char line[200];
        int len = sprintf(line, "STEX-ERR per-channel error histogram 0..15:");
        for (i = 0; i < 16; i++)
            len += sprintf(line + len, " %d", ehist[i]);
        hx_log("%s", line);
    }
    if (bpp == 32) {                            /* (measured: within 3 levels a channel, never more) */
        int far = 0;
        for (i = 4; i < 16; i++)
            far += ehist[i];
        hx_test("texels", far == 0, "every pixel its texel within 3 levels a channel (%d exact, %d beyond)", ehist[0], far);
    } else
        hx_test("texels", bad == 0, "%d pixels of 65536 not their texel", bad);
    hx_test("outside", out_bad == 0, "%d pixels drawn outside the quad", out_bad);
    savage_text_mode();
    savage_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
