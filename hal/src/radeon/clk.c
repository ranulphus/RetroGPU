/* The ATI Radeon's legacy clocks decoded (radeon/clk.h): Linux's and X.Org's MIT-licensed radeon drivers' formulas
 * (behaviour reference; the code here is this file's own). */
#include <string.h>

#include "radeon/clk.h"

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }

int radeon_clk_bios(const uint8_t *rom, uint32_t len, struct radeon_clk_bios *out)
{
    uint32_t hdr, blk;
    memset(out, 0, sizeof *out);
    if (!rom || len < 0x4A || rom[0] != 0x55 || rom[1] != 0xAA)
        return -1;
    hdr = rd16(rom + 0x48);
    if (hdr + 0x32 > len)
        return -1;
    blk = rd16(rom + hdr + 0x30);
    if (!blk || blk + 0x2A > len)
        return -1;
    out->header = (uint16_t)hdr;
    out->block = (uint16_t)blk;
    out->rev = rom[blk];
    out->mclk_10khz = (uint16_t)rd16(rom + blk + 0x08);
    out->sclk_10khz = (uint16_t)rd16(rom + blk + 0x0A);
    out->ppll_ref_10khz = (uint16_t)rd16(rom + blk + 0x0E);
    out->ppll_ref_div = (uint16_t)rd16(rom + blk + 0x10);
    out->spll_ref_10khz = (uint16_t)rd16(rom + blk + 0x1A);
    out->spll_ref_div = (uint16_t)rd16(rom + blk + 0x1C);
    out->mpll_ref_10khz = (uint16_t)rd16(rom + blk + 0x26);
    out->mpll_ref_div = (uint16_t)rd16(rom + blk + 0x28);
    return 0;
}

unsigned radeon_clk_src_div(uint32_t cntl)
{
    switch (cntl & 7u) {
    case 2: return 2;
    case 3: return 4;
    case 4: return 8;
    default: return 1;
    }
}

/* 2 fb ref / ref_div over the source's divider, in kHz rounded (Linux's in 10 kHz truncates). */
static uint32_t pll2(uint32_t fb, uint32_t ref_div, uint32_t cntl, uint32_t ref_10khz)
{
    const uint32_t d = ref_div * radeon_clk_src_div(cntl);
    return d ? (2u * fb * ref_10khz * 10u + d / 2u) / d : 0u;  /* (2 x 255 x 65535 x 10 stays under 2^32) */
}

uint32_t radeon_clk_sclk_khz(uint32_t m_spll_ref_fb_div, uint32_t sclk_cntl, uint32_t ref_10khz)
{
    return pll2((m_spll_ref_fb_div >> 16) & 0xFFu, m_spll_ref_fb_div & 0xFFu, sclk_cntl, ref_10khz);
}

uint32_t radeon_clk_mclk_khz(uint32_t m_spll_ref_fb_div, uint32_t mclk_cntl, uint32_t ref_10khz)
{
    return pll2((m_spll_ref_fb_div >> 8) & 0xFFu, m_spll_ref_fb_div & 0xFFu, mclk_cntl, ref_10khz);
}

uint32_t radeon_clk_pclk_khz(uint32_t ppll_ref_div, uint32_t ppll_div, uint32_t ref_10khz, int r300)
{
    static const uint8_t post[8] = { 1, 2, 4, 8, 3, 16, 6, 12 };    /* (legacy_crtc.c's, from the Rage 128 manual) */
    const uint32_t rd = r300 ? (ppll_ref_div >> 18) & 0x3FFu : ppll_ref_div & 0x3FFu;
    const uint32_t d = rd * post[(ppll_div >> 16) & 7u], fb = ppll_div & 0x7FFu;
    return d ? (ref_10khz * 10u * fb + d / 2u) / d : 0u;
}
