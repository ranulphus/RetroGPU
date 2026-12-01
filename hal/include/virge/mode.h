/* S3 ViRGE modes GLOS sets itself (hal/src/virge/mode.c; GLOS's docs/v1/display-modes.md, M8): the CRTC's timing
 * (VGA's registers, S3's overflows CR5D and CR5E, the row's CR13 and CR51) and the DCLK PLL (SR12, SR13), worked
 * out apart from the card (host-tested), then written over a BIOS mode of the depth, which has set the rest (the
 * pixel format, the memory, the RAMDAC's path). Behaviour reference: X.Org's MIT-licensed s3virge driver, and
 * 86Box's model of the chip (its timings as the ViRGE/DX's). */
#ifndef VIRGE_MODE_H
#define VIRGE_MODE_H

#include <stdint.h>

#include "mode/timing.h"

/* The CRTC's registers 0-18h, S3's extensions, and MISC (the syncs' polarities, the programmable clock). */
struct virge_crtc_set {
    uint8_t crtc[0x19];
    uint8_t cr5d, cr5e;                 /* horizontal, vertical overflows */
    uint8_t cr51;                       /* the row's bits 8-9 in <5:4> (the rest of CR51 kept) */
    uint8_t cr3b;                       /* where the display FIFO starts fetching (the total - 5, as BIOSes set) */
    uint8_t misc;
    uint32_t dclk_khz;                  /* the DCLK the line rate needs, the total rounded to characters */
};

/* The DCLK PLL: SR13 = M (7 bits), SR12 = N (5 bits) | R << 5 (the ViRGE/DX's 3 bits of R; the ViRGE's 2),
   Fout = Fref (M + 2) / ((N + 2) 2^R). */
struct virge_pll {
    uint8_t m, n, r;
    uint32_t khz;
};

/* The registers for t (the monitor's timing) at bpp (8 or 16) with a framebuffer pitch_px pixels wide, zoom 1 or 2
   (a quarter mode: half the pixels across at half the clock, each line shown twice by double scan, CR09 bit 7; the
   line and frame rates t's). At 16 bits the ViRGE and ViRGE/DX's CRTC counts two clocks a pixel (its horizontal
   values twice the pixels) and the DCLK stays the pixel clock, as the BIOS's 16-bit modes are in 86Box's model (to
   confirm on bench C). dclk_khz: the clock for t's line rate over the total as rounded to characters.
   0, or -1 (out of the CRTC's ranges, a pitch it can't take). */
int virge_crtc_compute(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom,
                       struct virge_crtc_set *out);
/* M, N, R for khz from ref_khz (14318), the VCO between 135 MHz and vco_max_khz (S3's usual range, to 270 MHz;
   to be confirmed on bench C's ViRGE: 86Box checks none), R up to r_max (3 on the ViRGE, 7 on the ViRGE/DX, as
   86Box decodes SR12): the nearest, within 0.5%. 0, or -1. */
int virge_pll_compute(uint32_t khz, uint32_t ref_khz, uint32_t vco_max_khz, unsigned r_max, struct virge_pll *out);
uint32_t virge_pll_khz(uint8_t m, uint8_t n, uint8_t r, uint32_t ref_khz);

/* On the card, over a BIOS mode of the depth (the VGA ports; S3's registers unlocked here): the screen off, SR12
   and SR13 and the clock loaded, MISC, the CRTC (0-7 unprotected first; CR14 and CR17 left as the BIOS's mode has
   them), S3's overflows, the start at 0, the screen on. 0. */
int virge_mode_set(const struct virge_crtc_set *s, const struct virge_pll *p);

#endif
