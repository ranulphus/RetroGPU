/* The S3 Savage's clocks decoded (savage/clk.h): X.Org's MIT-licensed savage driver's formulas (behaviour reference;
 * the code here is this file's own). */
#include "savage/clk.h"

uint32_t savage_clk_khz(unsigned m, unsigned n, unsigned r, uint32_t ref_10hz)
{
    /* (in 10 Hz units: ref x 513 at most stays under 2^32) */
    return ((ref_10hz * ((m & 0x1FFu) + 2u)) / ((n & 0x7Fu) + 2u) / (1u << (r & 7u)) + 50u) / 100u;
}

void savage_clk_mclk(uint8_t sr10, uint8_t sr11, struct savage_pll *out)
{
    out->m = (uint16_t)(sr11 & 0x7Fu);
    out->n = (uint8_t)(sr10 & 0x1Fu);
    out->r = (uint8_t)((sr10 >> 5) & 3u);
    out->khz = savage_clk_khz(out->m, out->n, out->r, SAVAGE_CLK_REF_10HZ);
}

void savage_clk_dclk(uint8_t sr12, uint8_t sr13, uint8_t sr29, struct savage_pll *out)
{
    out->m = (uint16_t)(sr13 | ((sr29 & 0x08u) << 5));
    out->n = (uint8_t)((sr12 & 0x3Fu) | ((sr29 & 0x10u) << 2));
    out->r = (uint8_t)((sr12 >> 6) | (sr29 & 0x04u));
    out->khz = savage_clk_khz(out->m, out->n, out->r, SAVAGE_CLK_REF_10HZ);
}
