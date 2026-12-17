/* s3/clk.h - the S3 ViRGE family's clocks as the BIOS left them, decoded to kHz (the fleet session's clock reader,
 * VPROBE-CLK): arithmetic only, no card I/O. The formulas are X.Org's MIT-licensed s3virge driver's
 * (s3v_driver.c's MCLK detection and its DCLK programming; ~/bench-archive/s3virge-src): a PLL's output is
 *
 *     ref (M + 2) / ((N + 2) 2^R)
 *
 * from the 14.318 MHz crystal, rounded to kHz as X.Org rounds it. The memory clock: N = SR10[4:0], R = SR10[6:5],
 * M = SR11[6:0], on every chip of the family. The pixel clock (DCLK): M = SR13[6:0], N = SR12[4:0], and R by chip
 * (enum s3_clk_layout). tests/unit/test_clk.c checks both against X.Org's integer formula and a double's. */
#ifndef S3_CLK_H
#define S3_CLK_H

#include <stdint.h>

#define S3_CLK_REF_10HZ 1431818u        /* (the crystal in 10 Hz units: X.Org's 1431818) */

/* Where SR12 keeps the DCLK's R (X.Org's S3VCommonCalcClock packs N | R << 5; the GX2 family moves R's low two
 * bits up one and its third into SR29 bit 0). */
enum s3_clk_layout {
    S3_CLK_R2,      /* R = SR12[6:5]: the ViRGE (86C325; X.Org's R at most 3, as RetroGPU's mode setter takes it) */
    S3_CLK_R3,      /* R = SR12[7:5]: the ViRGE/DX and /GX, the ViRGE/VX, the Trio3D (86C365) */
    S3_CLK_GX2      /* R = SR12[7:6] | SR29[0] << 2: the ViRGE/GX2, the MX family, the Trio3D/2X */
};

struct s3_pll {
    uint8_t m, n, r;
    uint32_t khz;
};

/* ref_10hz (M + 2) / ((N + 2) 2^R) in kHz, rounded to the nearest as X.Org's
 * ((1431818 (M + 2)) / (N + 2) / 2^R + 50) / 100; M 7 bits, N 5, R 3. */
uint32_t s3_clk_khz(unsigned m, unsigned n, unsigned r, uint32_t ref_10hz);
/* The memory clock from SR10 and SR11. */
void s3_clk_mclk(uint8_t sr10, uint8_t sr11, struct s3_pll *out);
/* The pixel clock from SR12, SR13 and (S3_CLK_GX2 only) SR29. */
void s3_clk_dclk(uint8_t sr12, uint8_t sr13, uint8_t sr29, enum s3_clk_layout layout, struct s3_pll *out);
/* The layout for a PCI device ID of the family (vendor 5333); S3_CLK_R3 for an ID it doesn't know. */
enum s3_clk_layout s3_clk_layout_of(uint16_t device);
const char *s3_clk_layout_name(enum s3_clk_layout layout);

#endif
