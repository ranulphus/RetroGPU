/* sis_dev.h - the SiS 6326 device's open context (hal/src/rg/sis.c), for drawing back ends on the SiS
 * layer (DOS-GL's gl/src/backend/sis, SI4; Glide's, SI5), as rg/nvidia_dev.h is the TNT2 one's; and the SiS 6326's 2D
 * attached to a screen someone else set (hal/src/rg/sis_attach.c: GLOS's desktop, its loadable sis module;
 * docs/sis.md, "The attach"), as rg/s3_dev.h's rg_s3_attach is the ViRGE's. */
#ifndef RG_SIS6326_DEV_H
#define RG_SIS6326_DEV_H
#include <stdint.h>

struct rg_attach;
struct rg_device;

/* Everything in the low 4 MB (what the display, the 2D engine and the 3D engine's colour and Z writes reach): the
 * colour buffers A and B (B 0 when single buffered), the depth buffer (z_off; Z16 at the colour buffers' pitch,
 * 15 bits used, cleared to SIS_3D_Z_FAR), each 4 KB aligned. The texture heap is heap_off..heap_end: the upper
 * 4 MB on an 8 MB card whose window opened (upper 1), else the low 4 MB's rest. With the upper 4 MB the low 4 MB's
 * rest is a second region, low_heap_off..low_heap_end (0, 0: none; none when a heap size was asked for). A third
 * colour buffer for DOS-GL's swaps without vsync (SI6) is the device's own, after the depth buffer:
 * rg_sis6326_color_off says which buffer is shown and which drawn. */
typedef struct {
    int      active;
    int      width, height, pitch_bytes, bpp;   /* bpp 8, 15 or 16 */
    int      double_buffer, depth_bits;         /* depth: 0 or 15 */
    uint32_t front_off, back_off, z_off, heap_off, heap_end;
    int      front_is_a, draw_front, upper;
    uint32_t low_heap_off, low_heap_end;
} rg_sis6326_ctx;

extern rg_sis6326_ctx rg_sis6326;
uint32_t rg_sis6326_color_off(int front);   /* the colour buffer shown (1) or hidden (0) now */

/* (W5, docs/glwin-w5.md) The SiS 6326's GLOS window (hal/src/rg/sis_glwin.c), on the same context: rg_sis_win, the
 * full-screen table's window hooks (its window_dev the window's own table, rg_sis_win_device, whose drawing back end is
 * the full-screen one's: DOS-GL's dgl_sis_win_backend forwards to it). rg_sis_glwin_on_renew: fn called by the
 * window's resync each time GLOS has taken the engine from it (a session, a mode set: GLOS copies none of the blocks,
 * so their contents are undefined from then), for the textures' copies to be made again; set once a window is open
 * (DOS-GL's back end's install), kept until the next window_ok's state. */
struct rg_win_hooks;
extern const struct rg_win_hooks rg_sis_win;
extern const struct rg_device rg_sis_win_device;
void rg_sis_glwin_on_renew(void (*fn)(void));

/* sis_attach.c. rg_sis_pci_match: 1 for the cards the attach drives (1039:6326, the only SiS chip the layer knows), by
 * their PCI ids alone (a module's start). rg_sis_attach: the 6326's 2D on the screen `a` describes (rg/device.h's
 * rg_attach; the card the one whose BAR 0 holds a->phys in its low 4 MB; 8, 15, 16 or 24 (packed) bits, never 32; a
 * pitch of a multiple of 8 bytes up to 4088 - rg_sis_pitch_ok; at most 4096 x 4096; the whole screen below
 * RG_SIS_SURFACE_END in the card's memory; at 24 bits its first byte and pitch multiples of 3 bytes from the memory's
 * start), or NULL with rg_sis_attach_why() saying why. Attached again, the first is
 * detached. While attached the layer's globals (hal/src/sis: sis, its engine's and 2D's state) are the attach's.
 * rg_sis_detach: the engine idle, the hardware cursor hidden if the device showed it, the sequencer bits the attach
 * turned on (SR0B's register window, SR27's engine registers) put back as found, its mappings gone; safe twice. */
int rg_sis_pci_match(unsigned vendor, unsigned device);
const struct rg_device *rg_sis_attach(const struct rg_attach *a);
void rg_sis_detach(void);
const char *rg_sis_attach_why(void);
/* Where every surface the device draws must lie, from the card's memory's start: the low 4 MB (the display, the 2D
 * engine and the cursor wrap at 22 bits) less the layer's area above 3E0000h (its staging for images and pictures,
 * the Turbo Queue's place and the cursor's image: sis/sis6326.h) */
#define RG_SIS_SURFACE_END 0x3E0000u
/* The engine's surface rule: rg_sis_pitch_ok 1 when pitch_bytes is a pitch the engine takes for bpp (8, 15, 16, 24):
 * a multiple of 8 bytes, at most 4088 (the pitch registers' 12 bits); rg_sis_pitch_bytes the smallest such pitch
 * holding width pixels (0: none). A surface's first byte may be anywhere (the engine's addresses are bytes). */
int rg_sis_pitch_ok(uint32_t pitch_bytes, uint32_t bpp);
uint32_t rg_sis_pitch_bytes(uint32_t width, uint32_t bpp);
/* What the device's hooks skipped since the attach: drawing calls while the target was one the engine can't address
 * (another depth's bytes a pixel than the mode's, a pitch off the rule, a surface not wholly below
 * RG_SIS_SURFACE_END, at 24 bits one not a multiple of 3 bytes in or across), copies from such a source or overlapping the target in a way no copy can order, and the
 * targets so refused. 0 and 0 when the caller keeps to the rule. */
void rg_sis_attach_skips(uint32_t *calls, uint32_t *targets);

/* (2026-12-20) The hook calls the device refused since the attach because the engine was stuck: not read idle within
 * the hook's bounded wait (100 ms when the device gave it nothing since its sync, 500 ms at a sync after its own work;
 * the layer's wait before each command otherwise), or the layer had stopped (sis_dead, its sis_dead_why naming the
 * hook). Nothing was written to the engine by any of them. From the first, the layer writes the engine no more until
 * the next attach: drawing calls draw nothing, the sync returns -1; the cursor's hooks and the detach's sequencer
 * writes work on. 0 on a healthy engine. Kept after the detach until the next attach. */
uint32_t rg_sis_attach_stuck(void);

#endif
