/* ATI Rage 128 modes GLOS sets itself (hal/src/r128/mode.c; GLOS's docs/v1/display-modes.md, M8): CRTC 1's timing
 * (the Radeon's register layout, with the Rage 128's sync fudge by depth), the PPLL (the Radeon's, without its gain
 * and errata) and the display FIFO's DDA (DDA_CONFIG, DDA_ON_OFF from the memory's timings), worked out apart from
 * the card (host-tested), then written over a BIOS mode of the depth. The BIOS's PLL table is the Radeon's layout
 * (radeon/mode.h's radeon_bios_pll: its "mclk" is the Rage 128's XCLK). Behaviour reference: xf86-video-r128
 * 6.12.1's r128_crtc.c (R128InitCrtcRegisters, R128InitPLLRegisters, R128RestorePLLRegisters, R128InitDDARegisters)
 * and r128_driver.c's RAM table, MIT-licensed; the code here is this file's own. */
#ifndef R128_MODE_H
#define R128_MODE_H

#include <stdint.h>

#include "mode/timing.h"
#include "radeon/mode.h"

struct r128_crtc_set {
    uint32_t h_total_disp, h_sync_strt_wid, v_total_disp, v_sync_strt_wid;
    uint32_t pitch;                     /* CRTC_PITCH: 8-pixel units */
    uint8_t dblscan;
    uint32_t pclk_khz;                  /* the pixel clock the line rate needs, the total rounded to 8 pixels */
};

/* The PPLL: post dividers 1, 2, 3, 4, 6, 8, 12 (code 5, 16, is reserved on the Rage 128). */
struct r128_ppll {
    uint16_t ref_div, fb_div;
    uint8_t post_div, post_code;
    uint32_t khz;
};

/* The memory's timings in XCLKs (r128_driver.c's R128RAM: the SDK's page 3-21). */
struct r128_ram {
    unsigned ml, mb, trcd, trp, twr, cl, tr2w, rloop;
};

/* The registers for t at bpp (8, 15, 16 or 32) with a framebuffer pitch_px pixels wide (a multiple of 8), zoom 1 or
   2 (a quarter: half across at half the clock, each line twice). 0, or -1. */
int r128_crtc_compute(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom,
                      struct r128_crtc_set *out);
/* The PPLL for khz with the BIOS's reference divider: the nearest of the post dividers that put the VCO within the
   BIOS's range; within 1%. 0, or -1. */
int r128_ppll_compute(uint32_t khz, const struct radeon_pll_info *pi, struct r128_ppll *out);
/* The RAM's timings from MEM_CNTL <1:0> and the device (X.org: 128-bit SDR only on its list of chips). 0. */
int r128_ram_of(uint32_t mem_cntl, uint16_t device, struct r128_ram *out);
/* The DDA for a pixel clock vclk_10khz (as the PLL makes it) at bpp from XCLK xclk_10khz (the BIOS's): the FIFO's
   on and off levels. 0, or -1 (the memory can't keep the FIFO fed: Ron + Rloop >= Roff). */
int r128_dda_compute(uint32_t xclk_10khz, uint32_t vclk_10khz, unsigned bpp, const struct r128_ram *ram,
                     uint32_t *dda_config, uint32_t *dda_on_off);

/* ---- on the card (mmio: the register window) */

/* Over a BIOS mode of the depth: CRTC 1's memory requests off, its timing, the start at 0, the pitch, the double
   scan, the requests on; the PPLL (the CPU's clock meanwhile, reset with atomic updates, PPLL_DIV_3 selected, the
   dividers, the update written and waited for, HTOTAL_CNTL 0, out of reset, 5 ms, the PPLL's clock); the DDA.
   0, or -1 (the PLL's update never taken). */
int r128_mode_write(volatile uint8_t *mmio, const struct r128_crtc_set *s, const struct r128_ppll *p,
                    uint32_t dda_config, uint32_t dda_on_off, void (*delay_us)(uint32_t us));

#endif
