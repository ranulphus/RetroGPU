/* NVIDIA modes GLOS sets itself (hal/src/nvidia/mode.c; GLOS's docs/v1/display-modes.md, M8): the TNT and TNT2 (arch
 * 4) and the GeForce FX 5200 (NV34, arch 30). The CRTC's timing (VGA's registers and NV's extended ones: CR19, CR1A,
 * CR25, CR2D, CR41), the pixel clock's VPLL (PRAMDAC 0x680508) and the display FIFO's arbitration (CR1B, CR20,
 * CR47), worked out apart from the card (host-tested), then written over a BIOS mode of the depth, which has set the
 * rest (the pixel format CR28, PRAMDAC's general control, the memory). The NV1x (arch 10: the NV11 of bench E) is
 * refused: its PLL writes lock it up (docs/nv10.md). Behaviour reference: X.Org's MIT-licensed nv driver 2.1.23
 * (nv_dac.c's NVDACInit, nv_hw.c's CalcVClock, nv4CalcArbitration, nv30UpdateArbitrationSettings, NVLoadStateExt);
 * the code here is this file's own. */
#ifndef TNT2_MODE_H
#define TNT2_MODE_H

#include <stdint.h>

#include "mode/timing.h"

/* The CRTC's registers 0-18h, NV's extended ones, MISC. */
struct tnt2_crtc_set {
    uint8_t crtc[0x19];
    uint8_t cr19;                       /* the row's bits 10-8 in <7:5> (the start's high bits, <4:0>, 0) */
    uint8_t cr1a;                       /* 04h below 1280 pixels across, else 0 (the syncs on: <7:6> clear) */
    uint8_t cr25;                       /* the vertical values' bit 10, the blank's end's bit 6 */
    uint8_t cr2d;                       /* the horizontal values' bit 8 */
    uint8_t cr41;                       /* the vertical values' bit 11 (arch 30) */
    uint8_t misc;
    uint8_t dblscan;                    /* 1: each line twice (CR09 <7>; the cursor's too) */
    uint16_t v_display;                 /* the lines shown (arch 30's PCRTC 0x600830 and 0x600834) */
    uint32_t pitch_bytes;
    uint32_t vclk_khz;                  /* the pixel clock the line rate needs, the total rounded to characters */
};

/* The VPLL: PRAMDAC 0x680508 = P << 16 | N << 8 | M, Fout = Fref N / M / 2^P, the VCO (Fout 2^P) 128-350 MHz. */
struct tnt2_pll {
    uint8_t m, n, p;
    uint32_t khz;
};

/* What the FIFO's arbitration needs of the card (tnt2_mem_read): the crystal, the memory's and the core's clocks,
   the memory's width in bits and timings (PFB 0x100204: the CAS latency, the page miss). */
struct tnt2_mem {
    uint32_t ref_khz, mclk_khz, nvclk_khz;
    unsigned width, cas, page_miss;
};

/* The arbitration: CR1B (the burst, log2 of 16-byte units), CR20 (the low-water mark in 8 bytes; CR47 its bits
   above 8 on arch 30). */
struct tnt2_arb {
    uint8_t burst, lwm, lwm_hi;
};

/* The registers for t (the monitor's timing) at bpp (8, 16 or 32) with a framebuffer pitch_px pixels wide, zoom 1
   or 2 (a quarter mode: half the pixels across at half the clock, each line twice by double scan; the line and frame
   rates t's). NV's CRTC counts pixels at every depth (characters of 8). arch 4 or 30. 0, or -1 (out of the CRTC's
   ranges, a sync too long, a pitch it can't take). */
int tnt2_crtc_compute(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom, int arch,
                      struct tnt2_crtc_set *out);
/* M, N, P for khz from ref_khz (13500, 14318 or 27000: tnt2_mem_read's), as CalcVClock searches: M 7-13 on a 13.5 MHz
   crystal, else 8-14; the nearest, within 0.5%. 0, or -1. */
int tnt2_vpll_compute(uint32_t khz, uint32_t ref_khz, struct tnt2_pll *out);
/* A one-stage PLL register's clock (the VPLL, and the NV4 and NV34's NVPLL and MPLL: PRAMDAC 0x680500, 0x680504). */
uint32_t tnt2_pll_khz(uint32_t reg, uint32_t ref_khz);
/* The FIFO's arbitration for a pixel clock at bpp: arch 4 nv4CalcArbitration's simulation (-1 where no setting keeps
   the CRTC fed: the mode is beyond the memory), arch 30 its fixed values. 0, or -1. */
int tnt2_arb_compute(int arch, uint32_t vclk_khz, unsigned bpp, const struct tnt2_mem *mem, struct tnt2_arb *out);
/* The largest pixel clock GLOS times modes to: the TNT's RAMDAC 250 MHz, the TNT2's 300, the NV34's 350; 0 for a
   family it doesn't (arch 10). */
uint32_t tnt2_vclk_max(int arch, uint16_t device);

/* ---- on the card (regs: BAR0, its 16 MB window mapped) */

/* The crystal (PEXTDEV 0x101000 <6>, <22> on arch 30), the MPLL's and NVPLL's clocks, the memory's width (<4> on
   arch 4; 128 on arch 30, unused there) and timings. 0, or -1 (a clock unreadable). */
int tnt2_mem_read(volatile uint8_t *regs, int arch, struct tnt2_mem *out);
/* Over a BIOS mode of the depth: the extended registers unlocked (CR1F 57h, CR11 <7>), the screen off, the
   arbitration, the VPLL (PRAMDAC 0x68050C's programmable selects, then 0x680508), MISC, the CRTC (CR0C-0F, CR14 and
   CR17 left as the BIOS's mode has them), NV's extended registers, the cursor's double scan, the display's start at
   0, the screen on. 0, or -1 (arch 10). */
int tnt2_mode_write(volatile uint8_t *regs, int arch, const struct tnt2_crtc_set *s, const struct tnt2_pll *p,
                    const struct tnt2_arb *a);

#endif
