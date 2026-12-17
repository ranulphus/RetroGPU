/* S3 ViRGE modes GLOS sets itself (hal/src/s3/mode.c; GLOS's docs/v1/display-modes.md, M8): the CRTC's timing
 * (VGA's registers, S3's overflows CR5D and CR5E, the row's CR13 and CR51) and the DCLK PLL (SR12, SR13), worked
 * out apart from the card (host-tested), then written over a BIOS mode of the depth, which has set the rest (the
 * pixel format, the memory, the RAMDAC's path). At 24 bits (packed), which no ViRGE BIOS offers, over a BIOS mode of
 * another depth, the pixel format and the streams processor that reads such a screen set here as well
 * (virge_mode_set24; the owner's choice, 2026-12-17: GLOS's true colour on the ViRGE/DX drawn by its 2D engine,
 * which has 8, 16 and 24 bits but not 32). Behaviour reference: X.Org's MIT-licensed s3virge driver, and 86Box's
 * model of the chip (its timings as the ViRGE/DX's). FPU-free (GLOS's kernel builds it). */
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

/* The registers for t (the monitor's timing) at bpp (8, 16 or 24) with a framebuffer pitch_px pixels wide, zoom 1
   or 2 (a quarter mode: half the pixels across at half the clock, each line shown twice by double scan, CR09 bit 7;
   the line and frame rates t's). At 16 bits the ViRGE and ViRGE/DX's CRTC counts two clocks a pixel (its horizontal
   values twice the pixels) and the DCLK stays the pixel clock, as the BIOS's 16-bit modes are in 86Box's model (to
   confirm on bench C). At 24 bits (packed, through the streams processor: virge_mode_set24) one clock a pixel, as
   at 8 (X.Org's horizontal factor 1 there), the row pitch_px x 3 bytes (pitch_px a multiple of 8), no zoom (X.Org
   keeps double scan out of the streams processor's modes). dclk_khz: the clock for t's line rate over the total as
   rounded to characters. 0, or -1 (out of the CRTC's ranges, a pitch it can't take). */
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

/* ---- 24 bits, packed (three bytes a pixel, blue first), through the streams processor (X.Org's s3virge: "the
   streams processor must be used for 24bpp"; on the ViRGE and the ViRGE/DX/GX its CR67 DCh: the DAC's 24-bit colour
   one pixel a DCLK, full streams). Its primary stream reads the screen from fb_off, stride bytes a line, and shows
   it in a window of the CRTC's active size at the top left; CR0C/CR0D/CR69 (the display start) and CR13 no longer
   place it (virge_stream24_start does). */
struct virge_stream24 {
    uint32_t fb_off;                    /* MM81C0: the screen's first byte in the card's memory, a multiple of 8 */
    uint32_t stride;                    /* MM81C8: bytes a line, pitch_px x 3 (a multiple of 8, at most 4088: the
                                           stream's 12 bits and the 2D engine's strides) */
    uint32_t size;                      /* MM81F4: (width - 1) << 16 | height, t's active size */
    uint8_t cr90, cr91;                 /* the ViRGE/DX's line fetch (X.Org's, for its DX/GX at every depth): the
                                           stride in 8 bytes, CR90 bit 7 on; not written on the first ViRGE */
};

/* The stream for t's active size, the screen at fb_off pitch_px pixels wide. 0, or -1 (fb_off not a multiple of 8,
   a pitch the stride can't take or narrower than t, a size past the window's 11 bits). */
int virge_stream24_compute(const struct hal_timing *t, uint32_t fb_off, unsigned pitch_px, struct virge_stream24 *out);

/* On the card, over any BIOS graphics mode (8, 16 or 32 bits: its memory set-up and enhanced functions kept; the
   ViRGE's 32-bit modes are the nearest, the DAC's path the same), s and p from virge_crtc_compute(t, 24, ...) and
   virge_pll_compute, st from virge_stream24_compute; mmio the new MMIO window (BAR 0 + 16 MB, 64 KB, mapped by the
   caller; its decoding, CR53 bit 3, turned on here as X.Org's S3VEnableMmio does), device_id 5631h (the ViRGE) or
   8A01h (the ViRGE/DX and /GX). X.Org's S3VWriteMode's order for its 24-bit modes: streams off if a mode had them on
   (S3VDisableSTREAMS); the screen off; CR67 to 24-bit colour without streams; CR43 0, CR65's blank delay 4, the
   DX's CR90/CR91; CR33 bit 5 (BLANK the whole display-inactive time, X.Org's CR33 20h: bench C's DX showed black
   bars at the top and left without it); SR18's pixel multiplexing and SR15's DCLK/2 off; then virge_mode_set's
   clock, MISC and CRTC; at a retrace CR67 DCh (streams on), the streams' registers (S3VRestoreSTREAMS's values: the
   primary stream RGB-24 over the secondary, which is parked off the screen), the 2D engine reset (CR66 bit 1, its
   mono pattern solid again), the MIU's FIFO (C000h) and time-outs (0, 0808h, 08080810h); the screen on. About 60 ms
   of waits (X.Org's).
   0, or -1 (no mmio: nothing written). */
int virge_mode_set24(const struct virge_crtc_set *s, const struct virge_pll *p, const struct virge_stream24 *st,
                     volatile uint8_t *mmio, unsigned device_id);

/* The display start at 24 bits: the primary stream's first byte (MM81C0), a multiple of 8 (rounded down), from the
   next frame (call it in the vertical blank, as virge_set_start). */
void virge_stream24_start(volatile uint8_t *mmio, uint32_t byte_off);

/* 1 if the streams processor is on (CR67 bits 3-2: a virge_mode_set24 mode, or a BIOS's mode that has it). */
int virge_streams_on(void);

/* The streams processor off (X.Org's S3VDisableSTREAMS: at a retrace the FIFO C000h, CR67's streams bits cleared),
   if it is on: before any BIOS mode set over a 24-bit mode ("or we risk locking up the machine": X.Org's
   S3VWriteMode, which does it before every mode change). Then the 24-bit set's other registers as the BIOS's modes
   have them, which its mode sets may not write: CR33 bit 5 clear, and CR90/CR91 00h except on the first ViRGE
   (CR2E 31h). The screen shows nothing useful until the next mode. */
void virge_streams_off(volatile uint8_t *mmio);

#endif
