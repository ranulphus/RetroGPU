/* 3dlabs_dev.h - the Permedia 2 device's open context (hal/src/rg/3dlabs.c), for drawing back ends on the Permedia 2 layer
 * (DOS-GL's gl/src/backend/3dlabs, PM4; Glide's, PM5), as rg/sis_dev.h is the SiS 6326 one's; and the Permedia 2's 2D
 * attached to a screen someone else set (hal/src/rg/3dlabs_attach.c: GLOS's desktop, its loadable 3dlabs module;
 * docs/3dlabs.md, "The attach"), as rg/s3_dev.h's rg_s3_attach is the ViRGE's. */
#ifndef RG_PM2_DEV_H
#define RG_PM2_DEV_H
#include <stdint.h>

struct rg_attach;
struct rg_device;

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

/* 3dlabs_attach.c. rg_3dlabs_pci_match: 1 for the cards the attach drives (104C:3D07, TI's TVP4020; 3D3D:0007, 3Dlabs'
 * own Permedia 2; not the Permedia 2v), by their PCI ids alone (a module's start). rg_3dlabs_attach: the Permedia 2's 2D
 * on the screen `a` describes (rg/device.h's rg_attach; the card the one whose BAR2 or BAR1 aperture, 8 MB each, holds
 * a->phys; 8, 15, 16, 24 (packed) or 32 bits; the pitch a width of TI's table in pixels - rg_3dlabs_pitch_ok; at most
 * 2048 x 2048), or NULL with rg_3dlabs_attach_why() saying why. Attached again, the first is detached. While attached
 * the layer's globals (hal/src/3dlabs: pm2, its FIFO's and 2D's state) are the attach's. rg_3dlabs_detach: the engine
 * idle (a Sync), the hardware cursor hidden if the device showed it, region 0's mapping gone; safe twice. */
int rg_3dlabs_pci_match(unsigned vendor, unsigned device);
const struct rg_device *rg_3dlabs_attach(const struct rg_attach *a);
void rg_3dlabs_detach(void);
const char *rg_3dlabs_attach_why(void);
/* The engine's surface rule (TI's table of partial products: every buffer's width W in pixels is one of 32 sums of
 * three of 0, 32, 64, ..., 1024, from 32 to 2048): rg_3dlabs_pitch_ok 1 when pitch_bytes is W pixels of bpp (8, 15,
 * 16, 24, 32) for such a W, so the device's target takes it; rg_3dlabs_pitch_bytes: the smallest such pitch in bytes
 * holding width pixels (0: wider than 2048), for a caller laying out its screen or a surface in the card's memory. */
int rg_3dlabs_pitch_ok(uint32_t pitch_bytes, uint32_t bpp);
uint32_t rg_3dlabs_pitch_bytes(uint32_t width, uint32_t bpp);
/* What the device's hooks skipped since the attach: drawing calls while the target was one the engine can't address
 * (rg_3dlabs_pitch_ok's rule, a first pixel not 8-byte aligned or not a whole pixel from the card's memory's start, past
 * its memory: the hooks can't refuse, so they draw nothing then) and the targets so refused. 0 and 0 when the caller
 * keeps to the rule. */
void rg_3dlabs_attach_skips(uint32_t *calls, uint32_t *targets);

/* (2026-12-20) The hook calls the device refused since the attach because the engine was stuck: it didn't take writes
 * within the hook's bounded wait, by region 0's reads alone (idle - no input DMA, the FIFO empty, the graphics
 * processor not active - within 100 ms when the device gave it nothing since its Sync, within 500 ms at a sync after
 * its own work; with its own work going, room in the FIFO for the call's first writes), or the layer had stopped
 * writing it (pm2_dead); drawing calls with no target after it count here too. Nothing was written to the FIFO by any
 * of them. From the first, the layer writes the engine no more until the next attach: drawing calls draw nothing, the
 * sync returns -1, the detach sends no Sync; the cursor's hooks (the RAMDAC's) work on. 0 on a healthy engine. Kept
 * after the detach until the next attach. */
uint32_t rg_3dlabs_attach_stuck(void);

/* (W5) The Permedia 2's GLOS window, presented by the program itself (hal/src/rg/pm2_glwin.c; docs/glwin-w5.md): its
 * table (rg_pm2_win's window_dev, which rg_window_device hands out in rg_pm2_device's place) and its window hooks.
 * rg_pm2_glwin_blocks_lost: 1 once after GLOS took the engine from a window that presents (a session, a mode set: its
 * blocks not copied, the texel LUT and the engine's state gone), for the back end's device-sync hook to drop every
 * texture's copy and send its state again; else 0. */
struct rg_win_hooks;
extern const struct rg_device rg_pm2_win_device;
extern const struct rg_win_hooks rg_pm2_win;
int rg_pm2_glwin_blocks_lost(void);

#endif
