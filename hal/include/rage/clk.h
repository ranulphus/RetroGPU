/* rage/clk.h - the ATI Rage 128's clocks as the BIOS left them, decoded to kHz (the fleet session's clock reader,
 * RPROBE-CLK): arithmetic only, no card I/O. The formulas are X.Org's MIT-licensed r128 driver's
 * (xf86-video-r128 r128_driver.c, R128GetPLLParameters: the BIOS's PLL block and, where there is no BIOS, XCLK from
 * the PLL registers; ~/bench-archive/radeon-src/dl-20261202/xf86-r128):
 *
 *   XCLK (the engine's and memory's clock) = 2 Nx ref / (M post), Nx = X_MPLL_REF_FB_DIV[15:8] (PLL 0x0A),
 *        M = its [7:0], post = {-, 1, 2, 4, 8, 3, 6, 12}[XCLK_CNTL[2:0]] (PLL 0x0D; code 0 isn't divided by X.Org)
 *   the pixel clock = ref fb / (ref_div post), fb = PPLL_DIV_n[10:0], post = {1, 2, 4, 8, 3, -, 6, 12}[its [18:16]]
 *        (the PPLL_DIV the clock index selects, bits 9:8), ref_div = PPLL_REF_DIV[9:0]
 *
 * ref is the BIOS's reference frequency (its PLL block, +0x0E, 10 kHz units: 29.50 MHz on the owner's Rage 128 Pro).
 * tests/unit/test_clk.c checks them against X.Org's R128Div arithmetic. */
#ifndef RAGE_CLK_H
#define RAGE_CLK_H

#include <stdint.h>

/* The video BIOS's PLL block (header at word 0x48, the block at the header's +0x30), in 10 kHz units. */
struct r128_clk_bios {
    uint16_t header, block;
    uint16_t ref_10khz, ref_div, xclk_10khz;
    uint32_t min_10khz, max_10khz;
};

/* 0, or -1 with no 55 AA signature or a block that lies outside the len bytes. */
int r128_clk_bios(const uint8_t *rom, uint32_t len, struct r128_clk_bios *out);
/* XCLK in kHz from X_MPLL_REF_FB_DIV and XCLK_CNTL; 0 when M or the divider is 0. */
uint32_t r128_clk_xclk_khz(uint32_t x_mpll_ref_fb_div, uint32_t xclk_cntl, uint32_t ref_10khz);
/* The post divider XCLK_CNTL's code gives (0 for code 0). */
unsigned r128_clk_xclk_post(uint32_t xclk_cntl);
/* The pixel clock in kHz from PPLL_REF_DIV and a PPLL_DIV_n; 0 for a reserved post code or a zero divider. */
uint32_t r128_clk_pclk_khz(uint32_t ppll_ref_div, uint32_t ppll_div, uint32_t ref_10khz);

#endif
