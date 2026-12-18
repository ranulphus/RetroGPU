/* radeon/clk.h - the ATI Radeon's clocks (the R100, R200 and R300 families' legacy PLLs) as the BIOS left them,
 * decoded to kHz (the fleet session's clock reader, DPROBE-CLK): arithmetic only, no card I/O. The formulas are
 * Linux's MIT-licensed radeon DRM's (radeon_clocks.c: radeon_legacy_get_engine_clock and _memory_clock;
 * radeon_combios.c: radeon_combios_get_clock_info) and X.Org's legacy_crtc.c's post dividers
 * (~/bench-archive/radeon-src):
 *
 *   SCLK (the engine) = 2 SPLL_FB ref / ref_div, then SCLK_CNTL[2:0] (PLL 0x0D): 2 halves it, 3 quarters, 4 eighths
 *   MCLK (the memory) = 2 MPLL_FB ref / ref_div, then MCLK_CNTL[2:0] (PLL 0x12) the same
 *       (M_SPLL_REF_FB_DIV, PLL 0x0A: ref_div [7:0], MPLL_FB [15:8], SPLL_FB [23:16]; other codes not divided, as
 *       Linux; the raw code is printed beside the figure)
 *   the pixel clock = ref fb / (ref_div post): fb = PPLL_DIV_n[10:0], post = {1, 2, 4, 8, 3, 16, 6, 12}[[18:16]],
 *       ref_div = PPLL_REF_DIV[9:0] (the R300 family's [27:18], R300_PPLL_REF_DIV_ACC)
 *
 * ref is the BIOS's (its PLL table: the system and memory PLLs' own at +0x1A and +0x26, the pixel PLL's at +0x0E;
 * 27 MHz on the cards seen so far). DHALF's decode (bench E's Radeon 9000, 2026-11-27: PLL 0x0A 006f590c, MCLK_CNTL
 * 553f1212 = 200.25 MHz) is this one. tests/unit/test_clk.c checks them against Linux's arithmetic. */
#ifndef RADEON_CLK_H
#define RADEON_CLK_H

#include <stdint.h>

/* The COMBIOS PLL table (header at word 0x48, the table at the header's +0x30), in 10 kHz units. */
struct radeon_clk_bios {
    uint16_t header, block;
    uint8_t rev;
    uint16_t mclk_10khz, sclk_10khz;                    /* (the clocks the BIOS sets: +0x08, +0x0A) */
    uint16_t ppll_ref_10khz, ppll_ref_div;              /* (+0x0E, +0x10) */
    uint16_t spll_ref_10khz, spll_ref_div;              /* (+0x1A, +0x1C) */
    uint16_t mpll_ref_10khz, mpll_ref_div;              /* (+0x26, +0x28) */
};

/* 0, or -1 with no 55 AA signature or a table outside the len bytes (an ATOMBIOS card's has none). */
int radeon_clk_bios(const uint8_t *rom, uint32_t len, struct radeon_clk_bios *out);
uint32_t radeon_clk_sclk_khz(uint32_t m_spll_ref_fb_div, uint32_t sclk_cntl, uint32_t ref_10khz);
uint32_t radeon_clk_mclk_khz(uint32_t m_spll_ref_fb_div, uint32_t mclk_cntl, uint32_t ref_10khz);
/* The divider a SCLK_CNTL or MCLK_CNTL source code applies, as Linux reads it (1, 2, 4 or 8). */
unsigned radeon_clk_src_div(uint32_t cntl);
uint32_t radeon_clk_pclk_khz(uint32_t ppll_ref_div, uint32_t ppll_div, uint32_t ref_10khz, int r300);

#endif
