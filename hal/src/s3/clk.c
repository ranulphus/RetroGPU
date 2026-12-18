/* The S3 ViRGE family's clocks decoded (s3/clk.h): X.Org's MIT-licensed s3virge driver's formulas (behaviour
 * reference; the code here is this file's own). */
#include "s3/clk.h"

uint32_t s3_clk_khz(unsigned m, unsigned n, unsigned r, uint32_t ref_10hz)
{
    /* (X.Org's integer steps in 10 Hz units: the product over N + 2, then over 2^R, then to kHz rounded) */
    return ((ref_10hz * ((m & 0x7Fu) + 2u)) / ((n & 0x1Fu) + 2u) / (1u << (r & 7u)) + 50u) / 100u;
}

void s3_clk_mclk(uint8_t sr10, uint8_t sr11, struct s3_pll *out)
{
    out->m = (uint8_t)(sr11 & 0x7Fu);
    out->n = (uint8_t)(sr10 & 0x1Fu);
    out->r = (uint8_t)((sr10 >> 5) & 3u);
    out->khz = s3_clk_khz(out->m, out->n, out->r, S3_CLK_REF_10HZ);
}

void s3_clk_dclk(uint8_t sr12, uint8_t sr13, uint8_t sr29, enum s3_clk_layout layout, struct s3_pll *out)
{
    out->m = (uint8_t)(sr13 & 0x7Fu);
    out->n = (uint8_t)(sr12 & 0x1Fu);
    switch (layout) {
    case S3_CLK_R2:
        out->r = (uint8_t)((sr12 >> 5) & 3u);
        break;
    case S3_CLK_GX2:
        out->r = (uint8_t)(((sr12 >> 6) & 3u) | ((sr29 & 1u) << 2));
        break;
    default:
        out->r = (uint8_t)((sr12 >> 5) & 7u);
        break;
    }
    out->khz = s3_clk_khz(out->m, out->n, out->r, S3_CLK_REF_10HZ);
}

enum s3_clk_layout s3_clk_layout_of(uint16_t device)
{
    switch (device) {
    case 0x5631:                                /* ViRGE (86C325) */
        return S3_CLK_R2;
    case 0x8A10:                                /* ViRGE/GX2 */
    case 0x8A13:                                /* Trio3D/2X */
    case 0x8C00: case 0x8C01: case 0x8C02: case 0x8C03:    /* ViRGE/MX, /MX+ and their MV twins */
        return S3_CLK_GX2;
    default:                                    /* ViRGE/DX and /GX (8A01), VX (883D), Trio3D (8904) */
        return S3_CLK_R3;
    }
}

const char *s3_clk_layout_name(enum s3_clk_layout layout)
{
    return layout == S3_CLK_R2 ? "r2" : layout == S3_CLK_GX2 ? "gx2" : "r3";
}
