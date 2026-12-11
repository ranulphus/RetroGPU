/* cursor.c - the SiS 6326's hardware cursor (docs/sis6326.md, SI1): 64 x 64, two bits a pixel.
 *
 * The image (XFree86 3.3.6's sis_curs.c writes it explicitly; X.Org's flags for the old series, nibble-swapped
 * interleave-1 with an inverted mask, give the same bytes): 16 bytes a row, four pixels a byte, the leftmost in
 * bits 7:6, each pixel's high bit the inverted X mask (1 = see-through: the AND bit) and its low bit the source
 * (the XOR bit). So 00 colour 0 (SR14-16), 01 colour 1 (SR17-19), 10 the screen, 11 (by the ViRGE's convention) the
 * screen inverted: SISCURS shows which.
 *
 * Its place: SR38[7:4] are address bits 21:18 and SR1E[7:4] a pattern number. XFree86 3.3.6 put the image at the
 * last 16 KB of a 4 MB card with pattern 0, X.Org at the last KB with pattern 15: both are the pattern's KB in the
 * last 16 KB of the 256 KB SR38 names, so the layer takes off's bits 13:10 as the pattern and needs bits 17:14 set.
 * Position, presets and colours as X.Org's SiSSetCursorPosition/SiSSetCursorColors (6 bits a gun, at any depth). */
#include "sis6326/sis6326.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"

int sis_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    volatile uint8_t *d;
    int row, k, px;
    if ((off & 1023u) || (off & 0x3C000u) != 0x3C000u || off + 1024u > SIS6326_LOW_BYTES || !sis.fb)
        return -1;
    d = sis.fb + off;
    for (row = 0; row < 64; row++)
        for (k = 0; k < 16; k++) {             /* byte k of a row: pixels 4k .. 4k + 3 */
            uint8_t b = 0;
            for (px = 0; px < 4; px++) {
                const int x = k * 4 + px, i = row * 8 + x / 8, bit = 0x80 >> (x & 7);
                const unsigned code = ((and_mask[i] & bit) ? 2u : 0u) | ((xor_mask[i] & bit) ? 1u : 0u);
                b |= (uint8_t)(code << (6 - 2 * px));
            }
            d[row * 16 + k] = b;
        }
    sis_sr_write(SIS_SR_MISC7, (uint8_t)((sis_sr_read(SIS_SR_MISC7) & 0x0F) | ((off >> 18) & 0x0F) << 4));
    /* the pattern, and the side pattern off (SR1E D3) */
    sis_sr_write(SIS_SR_CURSOR_YHI, (uint8_t)((sis_sr_read(SIS_SR_CURSOR_YHI) & 0x07) | ((off >> 10) & 0x0F) << 4));
    return 0;
}

void sis_cursor_colours(uint32_t c0, uint32_t c1)
{
    sis_sr_write(SIS_SR_CURSOR_C0 + 0, (uint8_t)((c0 >> 18) & 0x3F));
    sis_sr_write(SIS_SR_CURSOR_C0 + 1, (uint8_t)((c0 >> 10) & 0x3F));
    sis_sr_write(SIS_SR_CURSOR_C0 + 2, (uint8_t)((c0 >> 2) & 0x3F));
    sis_sr_write(SIS_SR_CURSOR_C1 + 0, (uint8_t)((c1 >> 18) & 0x3F));
    sis_sr_write(SIS_SR_CURSOR_C1 + 1, (uint8_t)((c1 >> 10) & 0x3F));
    sis_sr_write(SIS_SR_CURSOR_C1 + 2, (uint8_t)((c1 >> 2) & 0x3F));
}

void sis_cursor_show(int on)
{
    const uint8_t v = sis_sr_read(SIS_SR_GFX_MODE);
    sis_sr_write(SIS_SR_GFX_MODE, (uint8_t)(on ? v | 0x40 : v & ~0x40));
}

void sis_cursor_move(int x, int y)
{
    int ox = 0, oy = 0;
    if (x < 0) ox = -x > 63 ? 63 : -x, x = 0;
    if (y < 0) oy = -y > 63 ? 63 : -y, y = 0;
    if (x > 2047) x = 2047;
    if (y > 2047) y = 2047;
    sis_sr_write(SIS_SR_CURSOR_X, (uint8_t)x);
    sis_sr_write(SIS_SR_CURSOR_XHI, (uint8_t)((sis_sr_read(SIS_SR_CURSOR_XHI) & 0xF8) | ((x >> 8) & 7)));
    sis_sr_write(SIS_SR_CURSOR_Y, (uint8_t)y);
    sis_sr_write(SIS_SR_CURSOR_YHI, (uint8_t)((sis_sr_read(SIS_SR_CURSOR_YHI) & 0xF8) | ((y >> 8) & 7)));
    sis_sr_write(SIS_SR_CURSOR_XPRESET, (uint8_t)ox);
    sis_sr_write(SIS_SR_CURSOR_YPRESET, (uint8_t)oy);
}
