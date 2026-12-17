/* savage/clk.h - the S3 Savage's clocks as the BIOS left them, decoded to kHz (the fleet session's clock reader,
 * SPROBE-CLK): arithmetic only, no card I/O. The formulas are X.Org's MIT-licensed savage driver's
 * (xf86-video-savage 2.3.9, savage_driver.c: the MCLK detection in PreInit and SavageCalcClock's packing for the
 * DCLK; ~/bench-archive/savage4-src): a PLL's output is ref (M + 2) / ((N + 2) 2^R) from the 14.318 MHz crystal.
 *
 *   memory clock (MCLK):  N = SR10[4:0], R = SR10[6:5], M = SR11[6:0]   (the ViRGE's layout: X.Org's PreInit)
 *   pixel clock (DCLK):   M = SR13 | SR29[3] << 8, N = SR12[5:0] | SR29[4] << 6, R = SR12[7:6] | SR29[2]
 *                         (SavageModeInit: SR12 = R << 6 | N, SR13 = M, SR29 = R & 4 | M >> 8 << 3 | N >> 6 << 4)
 *
 * X.Org reads no other clock on the chip (the engine's isn't its own register there). tests/unit/test_clk.c
 * checks both against X.Org's formula and a double's. */
#ifndef SAVAGE_CLK_H
#define SAVAGE_CLK_H

#include <stdint.h>

#define SAVAGE_CLK_REF_10HZ 1431818u

struct savage_pll {
    uint16_t m;
    uint8_t n, r;
    uint32_t khz;
};

/* ref_10hz (M + 2) / ((N + 2) 2^R) in kHz, rounded as X.Org's MCLK line ((1431818 (M + 2)) / (N + 2) / 2^R + 50)
 * / 100; M up to 9 bits, N 7, R 3. */
uint32_t savage_clk_khz(unsigned m, unsigned n, unsigned r, uint32_t ref_10hz);
void savage_clk_mclk(uint8_t sr10, uint8_t sr11, struct savage_pll *out);
void savage_clk_dclk(uint8_t sr12, uint8_t sr13, uint8_t sr29, struct savage_pll *out);

#endif
