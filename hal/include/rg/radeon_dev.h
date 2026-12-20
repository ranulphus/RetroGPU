/* radeon_dev.h - the Radeon device's open context (hal/src/rg/radeon.c), for the drawing back ends (DOS-GL's
 * gl/src/backend/radeon, Glide's glide/src/backend/radeon), as rg/radeon_dev.h is the Rage 128's. Offsets are from
 * the start of the card's memory (inside DGL_RADEON_VRAM's megabytes when that is set). And the Radeon's 2D attached
 * to a screen someone else set (hal/src/rg/radeon_attach.c: GLOS's desktop, its loadable radeon module;
 * docs/radeon.md, "The attach"), as rg/s3_dev.h's rg_s3_attach is the ViRGE's. */
#ifndef RG_RADEON_DEV_H
#define RG_RADEON_DEV_H
#include <stdint.h>

struct rg_attach;
struct rg_device;

typedef struct {
    int      active;
    int      width, height, pitch_bytes, bpp;
    int      double_buffer, depth_bits;     /* depth: 16 with 16-bit colour, 24 (Z24S8) with 32 */
    int      z_pitch_bytes;                 /* the depth buffer's rows (its own pixels' size at the colour's pitch: rounded
                                             * up to 32 pixels where depth is tiled, RADEON_TILED_Z) */
    int      z_rows;                        /* its rows in memory (the height; rounded up to 16 where tiled) */
    uint32_t front_off, back_off, z_off, heap_off, heap_end;
    int      front_is_a, draw_front;
} rg_radeon_ctx;

extern rg_radeon_ctx rg_radeon;
extern int rg_radeon_vram_mb[2];            /* megabytes A and B the device may use, set before its probe (0, 0: all) */
uint32_t rg_radeon_color_off(int front);     /* the colour buffer shown (1) or hidden (0) now */

/* radeon_attach.c. rg_radeon_pci_match: 1 for every Radeon the layer knows (1002 and an ID of radeon.h's
 * RADEON_CHIP_LIST: R100, R200, R300, R400 and R500 families), by its PCI ids alone (a module's start).
 * rg_radeon_attach: the Radeon's 2D engine on the screen `a` describes (rg/device.h's rg_attach; the card the one
 * whose BAR 0 window holds a->phys, inside its CPU aperture, CONFIG_APER_SIZE), by register writes (no command
 * processor), or NULL with rg_radeon_attach_why() saying why. 8, 16 or 32 bits (15 and 24 refused: the engine's 24-bit
 * 2D is broken, t42pro's RV1); every surface's pitch a multiple of 64 bytes up to 16320 (rg_radeon_pitch_ok), its first
 * pixel a whole pixel from the card's memory's start, x (with the pixels its offset's part below 1 KB adds) and y below
 * 8191. Attached again, the first is detached. While attached the layer's globals (hal/src/radeon: radeon, radeon_dead,
 * engine2d.c's state) are the attach's. rg_radeon_detach: the engine idle (a sync), the hardware cursor hidden if the
 * device showed it, the registers' and the cursor's mappings gone; safe twice. */
int rg_radeon_pci_match(unsigned vendor, unsigned device);
const struct rg_device *rg_radeon_attach(const struct rg_attach *a);
void rg_radeon_detach(void);
const char *rg_radeon_attach_why(void);
/* The engine's rule for a surface's pitch at bpp (8, 16, 32): a multiple of 64 bytes (the pitch-and-offset word's
 * unit) of whole pixels, at most 255 x 64 = 16320. rg_radeon_pitch_bytes: the smallest such pitch holding width pixels
 * (0: none), for a caller laying out its screen (1400x1050's VBE pitches, 2800 and 5600 bytes, aren't: 2816 and 5632,
 * 1408 pixels, are). */
int rg_radeon_pitch_ok(uint32_t pitch_bytes, uint32_t bpp);
uint32_t rg_radeon_pitch_bytes(uint32_t width, uint32_t bpp);
/* What the device's hooks skipped since the attach: drawing calls while the target broke the rule above (or a copy's
 * source did, or an image's target lay outside the caller's mapping of the screen: RG_DEV_IMAGE_SCREEN_ONLY), and the
 * targets so refused. 0 and 0 when the caller keeps to the rule (GLOS's rgdesk, with the module's limits, does). */
void rg_radeon_attach_skips(uint32_t *calls, uint32_t *targets);

/* radeon_glwin.c (the windowed-GL plan's W2, docs/glwin-w2.md): the Radeon's GLOS window, its table rg/device.h's
 * rg_radeon_win_device. rg_radeon_glwin_renew: for a drawing layer that found its ring lost in a window (cp.c's waits:
 * radeon_cp_lost without radeon_cp_renewed) after radeon_cp_lost_stop: the lock taken, the 2D engine set up again and
 * a new ring, the four flags cleared; 0 with the ring running (the layer sends its state and textures again and keeps
 * it), -1 (no window, or no ring: register writes). */
int rg_radeon_glwin_renew(void);
/* 1 once after each renew (GLOS took the engine: its take copies none of the window's blocks, so what only the card held
 * there, a framebuffer object's drawing, is undefined from it), then 0 until the next; 0 outside a window. */
int rg_radeon_glwin_blocks_lost(void);

/* (2026-12-20) The hook calls the device refused since the attach because the engine was stuck: it didn't take writes
 * within the hook's bounded wait, by RBBM_STATUS's reads alone (idle - its FIFO empty, not active - within 100 ms when
 * the device gave it nothing since its sync, within 500 ms at a sync after its own work; with its own work going, room
 * in the FIFO for the call's first writes), or the layer had stopped writing it (radeon_dead). Nothing was written to
 * the engine by any of them. From the first, the layer writes the engine no more until the next attach: drawing calls
 * draw nothing, the sync returns -1, the detach writes only the cursor's display register; the cursor's hooks work
 * on. 0 on a healthy engine. Kept after the detach until the next attach. */
uint32_t rg_radeon_attach_stuck(void);

#endif
