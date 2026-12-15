/* 3dlabs_dev.h - the Permedia 2 device's open context (hal/src/rg/3dlabs.c), for drawing back ends on the Permedia 2 layer
 * (DOS-GL's gl/src/backend/3dlabs, PM4; Glide's, PM5), as rg/sis_dev.h is the SiS 6326 one's. */
#ifndef RG_PM2_DEV_H
#define RG_PM2_DEV_H
#include <stdint.h>

/* In the card's 4 MB: colour buffers A at 0 and B after it (B 0 when single buffered), the localbuffer (z_off; Z16,
 * or Z15 and a one-bit stencil in bit 15, at the colour buffers' pitch in pixels: the same PP), each 4 KB aligned;
 * the texture heap heap_off..heap_end, the rest. pitch_px is one of TI's widths (pm2_width_pp). */
typedef struct {
    int      active;
    int      width, height, pitch_px, pitch_bytes, bpp;    /* bpp 8, 16 or 32 */
    int      double_buffer, depth_bits, stencil_bits;      /* depth 0, 15 or 16; stencil 0 or 1 (with 15) */
    uint32_t front_off, back_off, z_off, heap_off, heap_end;
    int      front_is_a, draw_front;
} rg_pm2_ctx;

extern rg_pm2_ctx rg_pm2;
/* The memory clock a caller asks for before the open, in MHz as DGL_PM2_MCLK's word (0 or 50 the power-on clock, 83
   at most): -1 (the default) the environment's or, without one, 75 on the proven CT6610. Glide's back end sets it
   from MGAGLIDE.CFG's pm2_mclk (its runtime has no environment of the C library's). */
extern int rg_pm2_mclk_mhz;
uint32_t rg_pm2_color_off(int front);   /* the colour buffer shown (1) or hidden (0) now */
/* After the engine stopped (pm2_dead): the clock put back if it was raised, the graphics processor's soft reset (the
   BIOS's memory timings again), the mode set again (blank until the next frame's flip). 0: on - the caller sends its
   3D state again and drops its textures (their copies needn't have survived); -1: the reset didn't bring it back.
   (bench E 2026-12-14: PM2FILL's heat runs came back from every stop this way) */
int rg_pm2_recover(void);

#endif
