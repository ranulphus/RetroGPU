/* ATI Radeon modes GLOS sets itself (hal/src/radeon/mode.c; GLOS's docs/v1/display-modes.md, M8): the R100 family
 * (the R100, RV100, RV200: bench B's Radeon 7500), CRTC 1. The CRTC's timing (CRTC_H/V_TOTAL_DISP, _SYNC_STRT_WID,
 * CRTC_PITCH, the double scan in CRTC_GEN_CNTL), the pixel clock's PPLL (PPLL_REF_DIV, PPLL_DIV_3, HTOTAL_CNTL) and
 * the display FIFO's request levels (GRPH_BUFFER_CNTL), worked out apart from the card (host-tested), then written
 * over a BIOS mode of the depth, which has set the rest (the pixel format, the DAC). Behaviour references, all
 * MIT-licensed: xf86-video-ati 6.14.6's legacy_crtc.c (RADEONInitCrtcRegisters, RADEONRestorePLLRegisters), Linux
 * 6.6's radeon_combios.c (the BIOS's PLL table) and r100.c (r100_bandwidth_update, its R100 path, in the same
 * 20.12 fixed point); the code here is this file's own. */
#ifndef RADEON_MODE_H
#define RADEON_MODE_H

#include <stdint.h>

#include "mode/timing.h"

/* CRTC 1's registers for a mode. */
struct radeon_crtc_set {
    uint32_t h_total_disp, h_sync_strt_wid, v_total_disp, v_sync_strt_wid;
    uint32_t pitch;                     /* CRTC_PITCH: 8-pixel units, in both halves */
    uint8_t dblscan;                    /* CRTC_GEN_CNTL <0> */
    uint8_t htotal_cntl;                /* (PLL 09h) the total's pixels past its last 8 */
    uint16_t h_display;                 /* pixels across (the FIFO's stop level) */
    uint16_t v_display;                 /* lines (the flat panel's vertical size) */
    uint32_t pclk_khz;                  /* the pixel clock the CRTC needs (t's, halved for a quarter) */
};

/* The video BIOS's PLL table (COMBIOS: the header at 48h, its table at +30h): the pixel PLL's crystal, reference
   divider and output range, the default engine and memory clocks; in 10 kHz units, as the BIOS has them. */
struct radeon_pll_info {
    uint32_t ref_10khz, ref_div, out_min, out_max, sclk, mclk;
};

/* The PPLL: Fout = Fref fb_div / (ref_div post_div). post_code: PPLL_DIV_3's <18:16> for post_div. */
struct radeon_ppll {
    uint16_t ref_div, fb_div;
    uint8_t post_div, post_code;
    uint32_t khz;
};

/* What the FIFO's levels need of the card (radeon_mem_read): the engine's and memory's clocks (10 kHz), the
   memory's width in bits and whether it is DDR, its timings (MEM_TIMING_CNTL, MEM_SDRAM_MODE_REG); rv100: an RV100
   (its timings' layout, its CAS table, its delay); small_fifo: the RV100's stop level (0x5C: the RV100 and RV200,
   X.org's IS_RV100_VARIANT; the R100's 0x7C); agp_mode: the engine's clock lent to AGP transfers (X.org: with its
   DRI on; 0 here, GLOS's own use of the card has none). */
struct radeon_mem {
    uint32_t sclk, mclk;
    unsigned width, ddr, rv100, small_fifo, agp_mode;
    uint32_t timing_cntl, sdram_mode;
};

/* The registers for t at bpp (8, 15, 16 or 32: the BIOS's mode has the format) with a framebuffer pitch_px pixels
   wide (a multiple of 8), zoom 1 or 2 (a quarter: half the pixels across at half the clock, each line twice; t's
   line and frame rates). Exact to the pixel: the total's last pixels in HTOTAL_CNTL. 0, or -1 (out of the
   registers' ranges, a size across not in 8s). */
int radeon_crtc_compute(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom,
                        struct radeon_crtc_set *out);
/* The PLL table of a video BIOS image (rom: its first len bytes, C000:0000's). 0, or -1 (no table). */
int radeon_bios_pll(const uint8_t *rom, uint32_t len, struct radeon_pll_info *out);
/* The PPLL for khz with the BIOS's reference divider: of the post dividers (1, 2, 3, 4, 6, 8, 12, 16) that put
   the VCO within the BIOS's range, the nearest clock; within 1%. 0, or -1. */
int radeon_ppll_compute(uint32_t khz, const struct radeon_pll_info *pi, struct radeon_ppll *out);
/* GRPH_BUFFER_CNTL for CRTC 1 alone at pclk_khz, h_display pixels across of pixel_bytes, from old (its other
   bits): r100_bandwidth_update's stop and start levels and critical point. 0, or -1 (clocks unknown). */
int radeon_bw_compute(const struct radeon_mem *m, uint32_t pclk_khz, unsigned h_display, unsigned pixel_bytes,
                      uint32_t old, uint32_t *grph_buffer_cntl);

/* ---- on the card (mmio: its register window, 64 KB; flags: radeon.h's RADEON_PLL_DUMMYREADS, RADEON_PLL_DELAY) */

/* The memory's width, type and timings; the clocks are the BIOS table's (pi); rv100 and small_fifo the chip's
   (radeon_mem's). 0. */
int radeon_mem_read(volatile uint8_t *mmio, const struct radeon_pll_info *pi, unsigned rv100, unsigned small_fifo,
                    struct radeon_mem *out);
/* Over a BIOS mode of the depth: CRTC 1's memory requests off, its timing, the start at 0, the pitch, the double
   scan, the requests on; then the PPLL (the CPU's clock meanwhile, the dividers by atomic update, 50 ms to lock,
   the PPLL's clock again) and the FIFO's levels. delay_us: the caller's wait. 0, or -1 (the PLL's update never
   taken). */
int radeon_mode_write(volatile uint8_t *mmio, unsigned flags, const struct radeon_crtc_set *s,
                      const struct radeon_ppll *p, uint32_t grph_buffer_cntl, void (*delay_us)(uint32_t us));
/* (p NULL: the CRTC and the FIFO's levels alone, the PPLL and HTOTAL_CNTL as they are: a Mobility's panel, whose
   clock the BIOS keeps at the panel's own) */
/* A PLL register written (index 0-3Fh) with the chip's errata: HTOTAL_CNTL (09h) back to 0 after a BIOS mode set
   that may not clear what radeon_mode_write left there. */
void radeon_pll_write(volatile uint8_t *mmio, unsigned flags, uint8_t index, uint32_t v, void (*delay_us)(uint32_t us));
uint32_t radeon_pll_read(volatile uint8_t *mmio, unsigned flags, uint8_t index, void (*delay_us)(uint32_t us));
/* (bench B, 2026-12-02: the 7500's DVI showed no picture of GLOS's own mode) The flat panel's side when the BIOS has
   the DVI port on (FP_GEN_CNTL's FPON or TMDS_EN): its copies of the timing (FP_CRTC_H/V_TOTAL_DISP,
   FP_H/V_SYNC_STRT_WID), no scaling (FP_HORZ/VERT_STRETCH: the size, their own reserved bits kept; an external
   monitor scales itself), CRTC_MORE_CNTL and FP_HORZ_VERT_ACTIVE 0, and the TMDS PLL's setting for the clock (below
   tmds_split_10khz the low one, A1Bh, else A3Fh: X.org's defaults for the R100 family, split 12000 on the R100 and
   RV100, 15000 on the RV200), as xf86-video-ati's RADEONInitRMXRegisters and RADEONInitFPRegisters. 1 if written,
   0 (no DVI on). */
int radeon_fp_write(volatile uint8_t *mmio, const struct radeon_crtc_set *s, uint32_t tmds_split_10khz);

/* ---- (the Mobility M6 and M7: an LVDS panel, the T42's 1024x768, GLOS branch m7-lvds) */

/* The panel's own size and timing from the video BIOS's LCD table (COMBIOS: the header's word at +40h; its size at
   +19h and +1Bh; the words at +64 point at its modes' entries, the panel's own size among them: the totals, the
   syncs and the clock as radeon_combios.c's radeon_combios_get_lvds_info reads them; behaviour only). 0, or -1 (no
   table, or no entry of the panel's size). */
int radeon_bios_lcd(const uint8_t *rom, uint32_t len, struct hal_timing *native);
/* A mode w by h on the panel, its scaler stretching it to the panel's size: the picture w by h within the panel's
   own blanking, syncs and clock (the legacy chips' panel mode fix-up: X.org's RMX, Linux's
   radeon_panel_mode_fixup), at most the panel's size. 0, or -1 (larger than the panel, or not in 8s across). */
int radeon_lvds_timing(const struct hal_timing *native, unsigned w, unsigned h, struct hal_timing *out);
/* The panel's scaler for CRTC 1's mode s (radeon_crtc_compute's, of radeon_lvds_timing's timing): the stretch to
   the panel's size (FP_HORZ_STRETCH and FP_VERT_STRETCH: the ratio, blended, on; the size alone where the mode is
   the panel's; the auto-ratio increment and reserved bits kept), the timing's copies (FP_CRTC_H/V_TOTAL_DISP,
   FP_H/V_SYNC_STRT_WID), CRTC_MORE_CNTL and FP_HORZ_VERT_ACTIVE 0, as xf86-video-ati's RADEONInitRMXRegisters for
   an LCD. LVDS_GEN_CNTL (the panel's power, backlight and CRTC) is left as the BIOS set it. 1 if written, 0 (no
   panel on: LVDS_GEN_CNTL's LVDS_ON clear). */
int radeon_lvds_write(volatile uint8_t *mmio, const struct hal_timing *native, const struct radeon_crtc_set *s);
/* The stretch registers' values alone (radeon_lvds_write's, from the registers as they were): host-tested. */
void radeon_lvds_stretch(const struct hal_timing *native, unsigned w, unsigned h, uint32_t horz_was,
                         uint32_t vert_was, uint32_t *horz, uint32_t *vert);

#endif
