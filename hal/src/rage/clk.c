/* The ATI Rage 128's clocks decoded (rage/clk.h): X.Org's MIT-licensed r128 driver's formulas (behaviour reference;
 * the code here is this file's own). */
#include <string.h>

#include "rage/clk.h"

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }

int r128_clk_bios(const uint8_t *rom, uint32_t len, struct r128_clk_bios *out)
{
    uint32_t hdr, blk;
    memset(out, 0, sizeof *out);
    if (!rom || len < 0x4A || rom[0] != 0x55 || rom[1] != 0xAA)
        return -1;
    hdr = rd16(rom + 0x48);
    if (hdr + 0x32 > len)
        return -1;
    blk = rd16(rom + hdr + 0x30);
    if (!blk || blk + 0x1A > len)
        return -1;
    out->header = (uint16_t)hdr;
    out->block = (uint16_t)blk;
    out->xclk_10khz = (uint16_t)rd16(rom + blk + 0x08);
    out->ref_10khz = (uint16_t)rd16(rom + blk + 0x0E);
    out->ref_div = (uint16_t)rd16(rom + blk + 0x10);
    out->min_10khz = rd16(rom + blk + 0x12) | rd16(rom + blk + 0x14) << 16;
    out->max_10khz = rd16(rom + blk + 0x16) | rd16(rom + blk + 0x18) << 16;
    return 0;
}

unsigned r128_clk_xclk_post(uint32_t xclk_cntl)
{
    static const uint8_t post[8] = { 0, 1, 2, 4, 8, 3, 6, 12 };    /* (X.Org's PostDivSet) */
    return post[xclk_cntl & 7u];
}

uint32_t r128_clk_xclk_khz(uint32_t x_mpll_ref_fb_div, uint32_t xclk_cntl, uint32_t ref_10khz)
{
    const uint32_t nx = (x_mpll_ref_fb_div >> 8) & 0xFFu, m = x_mpll_ref_fb_div & 0xFFu;
    const uint32_t d = m * r128_clk_xclk_post(xclk_cntl);
    /* (X.Org's R128Div(2 Nx ref, M post) in 10 kHz, here in kHz: the numerator ten times, rounded the same way) */
    return d ? (2u * nx * ref_10khz * 10u + d / 2u) / d : 0u;
}

uint32_t r128_clk_pclk_khz(uint32_t ppll_ref_div, uint32_t ppll_div, uint32_t ref_10khz)
{
    static const uint8_t post[8] = { 1, 2, 4, 8, 3, 0, 6, 12 };    /* (r128_crtc.c's dividers; code 5 unused) */
    const uint32_t fb = ppll_div & 0x7FFu, rd = ppll_ref_div & 0x3FFu, p = post[(ppll_div >> 16) & 7u];
    const uint32_t d = rd * p;
    return d ? (ref_10khz * 10u * fb + d / 2u) / d : 0u;   /* (65535 x 10 x 2047 stays under 2^32) */
}
