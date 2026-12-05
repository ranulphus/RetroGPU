/* stile.c - STILE: the S3 Savage4's tiled surfaces (the Savage4 plan's S4-3, docs/savage.md): the 3D engine draws only
 * into tiled colour and depth buffers, so their layout first. A linear pattern (every pixel its own value) is blitted
 * by the BCI into a tiled surface (the destination descriptor's tile code: 2 at 16 bits, 3 at 32), the tiled memory
 * read raw and checked against the layout measured (2 KB tiles of 64 x 16 pixels at 16 bits and 32 x 16 at 32, as X
 * savage_driver.h:252-264 gives, but inside each tile subtiles of 4 x 8 pixels, row-major, each row-major: the layout
 * Mesa's savagetex.c gives textures; tiles row-major across the surface's width in tiles), then blitted back
 * to a linear surface and compared with the pattern.
 *
 *   STILE [bpp=16|32]
 *
 * Lines: STILE-LAYOUT (the first mismatches against the expected layout, if any); tests "to-tiled", "layout",
 * "round-trip". */
#include "hx.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480

static uint32_t value(int x, int y, int bpp)
{
    const uint32_t v = (uint32_t)(y * 1031 + x * 7 + 0x1234) * 2654435761u;
    return bpp == 16 ? (v >> 16) & 0xFFFFu : v;
}

/* A copy between two surfaces of the same depth, each with its own tiling (both descriptors by SET_REGISTER, as the
 * layer's copies) */
static int blit(uint32_t src, uint32_t src_tile, int src_stride_px, uint32_t dst, uint32_t dst_tile, int dst_stride_px,
                int bpp)
{
    uint32_t p[10];
    const uint32_t bd = SAVAGE_BD_BPP(bpp) | SAVAGE_BD_BW_DISABLE;
    p[0] = SAVAGE_BCI_SET_REG(0xE4, 2), p[1] = src, p[2] = bd | src_tile | SAVAGE_BD_STRIDE(src_stride_px);
    p[3] = SAVAGE_BCI_SET_REG(0xE2, 2), p[4] = dst, p[5] = bd | dst_tile | SAVAGE_BD_STRIDE(dst_stride_px);
    p[6] = SAVAGE_BCI_RECT | 0x01000000u | 0x02000000u | 0x00000800u | 0x00000100u | (0xCCu << 16);
    p[7] = 0, p[8] = 0, p[9] = (uint32_t)H << 16 | (uint32_t)W;
    return savage_bci_out(p, 10) == 0 && savage_bci_idle_wait(500000u) == 0 ? 0 : -1;
}

int main(int argc, char **argv)
{
    int i, x, y, bpp = 16, bpb, tw, ok, bad = 0;
    savage_mode m;
    uint32_t lin, tiled, back, tile;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "bpp=", 4)) bpp = atoi(argv[i] + 4);
    hx_init(1, argv, "stile");
    bpb = bpp / 8;
    tw = bpp == 16 ? 64 : 32;                   /* (pixels a tile is wide) */
    tile = bpp == 16 ? SAVAGE_BD_TILE_16 : SAVAGE_BD_TILE_32;
    if (savage_find() != 0 || savage_map() != 0 || savage_find_mode(W, H, bpp, &m) != 0 || savage_set_mode(&m) != 0 ||
        savage_bci_init(1) != 0) {
        hx_test("to-tiled", 0, "no Savage4, no 640x480x%d mode, or no BCI", bpp);
        hx_done(1);
    }
    savage_bci_gbd(0, m.pitch_bytes / bpb, bpp, SAVAGE_BD_TILE_NONE);
    /* (the linear pattern at 4 MB, the tiled surface at 8 MB, the way back at 12 MB: past the screen) */
    lin = 4u << 20, tiled = 8u << 20, back = 12u << 20;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            volatile uint8_t *q = savage.fb + lin + (uint32_t)(y * W + x) * (uint32_t)bpb;
            if (bpp == 16) *(volatile uint16_t *)q = (uint16_t)value(x, y, bpp);
            else *(volatile uint32_t *)q = value(x, y, bpp);
        }
    memset((void *)(savage.fb + tiled), 0, (size_t)W * H * bpb);
    ok = blit(lin, SAVAGE_BD_TILE_NONE, W, tiled, tile, W, bpp) == 0;
    hx_test("to-tiled", ok, ok ? "the BCI blit into a tiled surface finished" : "the blit never finished");
    if (!ok) {
        savage_text_mode();
        savage_unmap();
        hx_done(1);
    }
    /* The expected layout: tile (x / tw, y / 16), tiles row-major W / tw across, 2 KB each; inside, row y % 16 of
     * 128 bytes, pixel x % tw */
    for (y = 0; y < H && bad < 8; y++)
        for (x = 0; x < W && bad < 8; x++) {
            /* (measured 2026-12-05: inside a tile, subtiles of 4 x 8 pixels, row-major, each subtile's pixels row-major:
             * the layout Mesa's savagetex.c gives textures; tiles row-major) */
            const uint32_t t = (uint32_t)(y / 16) * (uint32_t)(W / tw) + (uint32_t)(x / tw);
            const uint32_t sub = (uint32_t)((y % 16) / 8) * (uint32_t)(tw / 4) + (uint32_t)((x % tw) / 4);
            const uint32_t at = tiled + t * 2048u + sub * (32u * (uint32_t)bpb) + (uint32_t)(y % 8) * (4u * (uint32_t)bpb) +
                                (uint32_t)(x % 4) * (uint32_t)bpb;
            const uint32_t got = bpp == 16 ? *(volatile uint16_t *)(savage.fb + at) : *(volatile uint32_t *)(savage.fb + at);
            if (got != value(x, y, bpp)) {
                if (bad == 0)
                    hx_log("STILE-LAYOUT first mismatch at %d,%d: at %08lx got %08lx want %08lx", x, y,
                           (unsigned long)at, (unsigned long)got, (unsigned long)value(x, y, bpp));
                bad++;
            }
        }
    if (bad) {                                  /* (where did pixel (0,1) and (tw,0) go? hints for another layout) */
        uint32_t a;
        for (a = 0; a < 4096u; a += 2u * (uint32_t)bpb) {
            const uint32_t g = bpp == 16 ? *(volatile uint16_t *)(savage.fb + tiled + a)
                                         : *(volatile uint32_t *)(savage.fb + tiled + a);
            if (g == value(0, 1, bpp) || g == value(tw, 0, bpp) || g == value(1, 0, bpp))
                hx_log("STILE-LAYOUT at +%lu: %s", (unsigned long)a,
                       g == value(0, 1, bpp) ? "pixel 0,1" : g == value(tw, 0, bpp) ? "pixel tw,0" : "pixel 1,0");
        }
    }
    hx_test("layout", bad == 0, bad ? "%d+ pixels not where the subtile layout puts them" : "2 KB tiles of %d x 16 "
            "pixels, subtiles of 4 x 8", tw);
    memset((void *)(savage.fb + back), 0, (size_t)W * H * bpb);
    ok = blit(tiled, tile, W, back, SAVAGE_BD_TILE_NONE, W, bpp) == 0;
    bad = 0;
    for (i = 0; ok && i < W * H * bpb; i++)
        if (savage.fb[back + i] != savage.fb[lin + i]) {
            if (!bad)
                hx_log("STILE-BACK first byte differing at %d", i);
            bad++;
        }
    hx_test("round-trip", ok && bad == 0, ok ? "%d bytes differ after tiled and back" : "the blit back never finished",
            bad);
    savage_text_mode();
    savage_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
