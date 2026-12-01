/* Matrox modes GLOS sets itself: the first CRTC's timing and the pixel PLL (hal/src/crtc.c; docs/matrox-modes.md;
 * GLOS's docs/v1/display-modes.md, M3). The register values are worked out apart from the card (host-tested), then
 * written in the specification's order. */
#ifndef MGA_CRTC_H
#define MGA_CRTC_H

#include <stdint.h>

#include "mode/timing.h"

/* What a mode sets: the VGA CRTC's 0-18h, CRTCEXT0-6, MISC, XMULCTRL, XZOOMCTRL. */
struct mga_crtc_set {
    uint8_t crtc[0x19];
    uint8_t ext[7];
    uint8_t misc;
    uint8_t mulctrl, zoomctrl;
};

/* The pixel PLL's set C (XPIXPLLCM, CN, CP: P with S in <4:3>) and the clock it makes. */
struct mga_pll {
    uint8_t m, n, ps;
    uint32_t khz;
};

/* The registers for t (its horizontal parts rounded to 8 pixels, as the CRTC counts them) at bpp (8, 16 or 32) with
   a framebuffer pitch_px pixels wide, zoom 1, 2 or 4 each way (the DAC repeats pixels, CRTC9 lines: the timing
   stays the monitor's). mclk_khz: the memory clock for the CRTC's priority fields (0: CRTCEXT6 left 0, the
   default). 0, or -1 (out of the CRTC's ranges or limits, a pitch it can't take). */
int mga_crtc_compute(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom, uint32_t mclk_khz,
                     struct mga_crtc_set *out);
/* M, N, P and S for khz from a reference of ref_khz (the G100-G400's PLL: Fvco = Fref (N + 1) / (M + 1), Fo =
   Fvco / (P + 1), the VCO 50 to vco_max_khz; M up to 31 on the G400 (g400), 6 on the G100 and G200; N from 7; S's
   bands by family): the nearest, within 0.5%. 0, or -1 (out of reach). */
int mga_pll_compute(uint32_t khz, uint32_t ref_khz, uint32_t vco_max_khz, int g400, struct mga_pll *out);
/* The clock a set C makes (XPIXPLLC* as read), for the reference's measure (docs/matrox-modes.md). */
uint32_t mga_pll_khz(uint8_t m, uint8_t n, uint8_t ps, uint32_t ref_khz);

/* On the card (the mga chip found; the G100-G400 alone until the G450's PLL is measured): the screen off, the PLL
   (pixclkdis, set C, its lock waited for, at most 10 ms), MISC, the CRTC, CRTCEXT, the DAC's depth and zoom, the
   screen on. 0, or -1 (the chip, or the PLL didn't lock: the screen left off). */
int mga_mode_set(const struct mga_crtc_set *s, const struct mga_pll *p);
/* The pixel PLL's set C and CRTC's totals as the card has them now (after the BIOS's own mode set). */
void mga_mode_read(struct mga_pll *p, uint32_t *htotal_px, uint32_t *vtotal_lines);

#endif
