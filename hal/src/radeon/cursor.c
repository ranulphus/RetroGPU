/* cursor.c - the Radeon's hardware cursor (docs/radeon.md, RD1): the Rage 128 layer's cursor.c with the Radeon's
 * names, the registers at the same offsets (X.org's r128_cursor.c and radeon_cursor.c, MIT): 64 x 64 at 2 bits a
 * pixel, each row 8 bytes of the AND mask then 8 of the XOR mask, the leftmost pixel in bit 7; true-colour
 * CUR_CLR0/1; a position off the top or the left made by the offset registers and the image's start. To be checked
 * on the card with the device (RD4).
 * The R500 (AVIVO, docs/radeon.md's R500 part; Linux's radeon_cursor.c and X.org's radeon_cursor.c, MIT): D1's cursor,
 * a 64x64 ARGB8888 image at a GPU address (the layer's own 16 KB, radeon.cursor_reserved, the caller's offset unused),
 * D1CUR_CONTROL's mode 2 (ARGB), the changes made under D1CUR_UPDATE's lock; built from the masks as the NV34's is:
 * transparent 0, the colours opaque, an inverting pixel drawn in colour 1. */
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include <string.h>

static uint32_t cur_off;
static uint8_t av_and[512], av_xor[512];
static uint32_t av_c0 = 0xFF000000u, av_c1 = 0xFFFFFFFFu;

#define AVIVO (radeon.flags & RADEON_R500)

static void av_build(void)
{
    volatile uint32_t *d = (volatile uint32_t *)(radeon.fb + radeon.cursor_reserved);
    int y, x;
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++) {
            const int k = y * 8 + (x >> 3), s = 7 - (x & 7);
            const int a = (av_and[k] >> s) & 1, xo = (av_xor[k] >> s) & 1;
            d[y * 64 + x] = !a ? (xo ? av_c1 : av_c0) : xo ? av_c1 : 0u;
        }
}

static void av_lock(int on) { radeon_wr(0x6424, on ? 0x00010000u : 0u); }   /* (D1CUR_UPDATE's lock) */

int radeon_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    uint32_t gen;
    volatile uint8_t *d;
    int y, i;
    if (AVIVO) {
        (void)off;
        if (!radeon.cursor_reserved)
            return -1;
        for (i = 0; i < 512; i++)
            av_and[i] = and_mask[i], av_xor[i] = xor_mask[i];
        av_build();
        av_lock(1);
        radeon_wr(0x6408, radeon.fb_location + radeon.cursor_reserved);     /* D1CUR_SURFACE_ADDRESS */
        radeon_wr(0x6410, (63u << 16) | 63u);                                /* D1CUR_SIZE: 64x64 */
        radeon_wr(0x6400, (radeon_rd(0x6400) & 1u) | (2u << 8));             /* D1CUR_CONTROL: ARGB, shown as it was */
        av_lock(0);
        return 0;
    }
    if ((off & 15u) || off + RADEON_CURSOR_BYTES > radeon.vram_bytes)
        return -1;
    cur_off = off;
    gen = radeon_rd(RADEON_CRTC_GEN_CNTL);
    radeon_wr(RADEON_CRTC_GEN_CNTL, gen & ~RADEON_CRTC_CUR_EN);      /* (hidden while its image changes) */
    d = radeon.fb + off;
    for (y = 0; y < 64; y++)
        for (i = 0; i < 8; i++) {
            d[y * 16 + i] = and_mask[y * 8 + i];
            d[y * 16 + 8 + i] = xor_mask[y * 8 + i];
        }
    radeon_wr(RADEON_CUR_OFFSET, cur_off);
    radeon_wr(RADEON_CRTC_GEN_CNTL, gen);
    return 0;
}

void radeon_cursor_colours(uint32_t c0, uint32_t c1)
{
    if (AVIVO) {
        av_c0 = 0xFF000000u | (c0 & 0xFFFFFFu), av_c1 = 0xFF000000u | (c1 & 0xFFFFFFu);
        av_build();
        return;
    }
    radeon_wr(RADEON_CUR_CLR0, c0 & 0xFFFFFFu);
    radeon_wr(RADEON_CUR_CLR1, c1 & 0xFFFFFFu);
}

void radeon_cursor_show(int on)
{
    uint32_t gen;
    if (AVIVO) {
        av_lock(1);
        radeon_wr(0x6400, (2u << 8) | (on ? 1u : 0u));
        av_lock(0);
        return;
    }
    gen = radeon_rd(RADEON_CRTC_GEN_CNTL);
    radeon_wr(RADEON_CRTC_GEN_CNTL, on ? gen | RADEON_CRTC_CUR_EN : gen & ~RADEON_CRTC_CUR_EN);
}

/* (radeon_crtc_set_cursor_position's: off the left or the top, the origin moves into the image and its start moves
 * down a row of 16 bytes for each line cut) */
void radeon_cursor_move(int x, int y)
{
    int xo = 0, yo = 0;
    if (x < 0) xo = -x + 1;
    if (y < 0) yo = -y + 1;
    if (xo > 63) xo = 63;
    if (yo > 63) yo = 63;
    if (AVIVO) {                    /* (D1CUR_POSITION in the surface's pixels, D1CUR_HOT_SPOT for the cut-off edge) */
        av_lock(1);
        radeon_wr(0x6414, ((uint32_t)(xo ? 0 : x) << 16) | (uint32_t)(yo ? 0 : y));
        radeon_wr(0x6418, ((uint32_t)xo << 16) | (uint32_t)yo);
        av_lock(0);
        return;
    }
    radeon_wr(RADEON_CUR_HORZ_VERT_OFF, RADEON_CUR_LOCK | ((uint32_t)xo << 16) | (uint32_t)yo);
    radeon_wr(RADEON_CUR_HORZ_VERT_POSN, RADEON_CUR_LOCK | ((uint32_t)(xo ? 0 : x) << 16) | (uint32_t)(yo ? 0 : y));
    radeon_wr(RADEON_CUR_OFFSET, cur_off + (uint32_t)yo * 16u);
}
