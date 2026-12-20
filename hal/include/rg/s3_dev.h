/* s3_dev.h - the ViRGE/DX device's open context (hal/src/rg/s3.c), for drawing back ends on the ViRGE layer
 * (Glide's glide/src/backend/s3), as rg/nvidia_dev.h is the TNT2 one's; and the ViRGE's 2D attached to a screen
 * someone else set (hal/src/rg/s3_attach.c: GLOS's desktop, its loadable s3 module; docs/s3.md, "The attach"). */
#ifndef RG_VIRGE_DEV_H
#define RG_VIRGE_DEV_H
#include <stdint.h>

struct rg_attach;
struct rg_device;

/* Where the open context's buffers are: the colour buffers A and B (B 0 when single buffered), the depth buffer and
 * its pitch in bytes (0 without one), and the colour buffers' pitch and bits a pixel (15, 16 or 24). 0, or -1 when
 * nothing is open. */
int rg_virge_layout(uint32_t *front, uint32_t *back, uint32_t *z, int *z_pitch, int *pitch_bytes, int *bpp);

/* s3_attach.c. rg_s3_pci_match: 1 for the cards the attach drives (5333:8A01, the ViRGE/DX and /GX; 5333:8904, the
 * Trio3D), by their PCI ids alone (a module's start). rg_s3_attach: the ViRGE's 2D on the screen `a` describes
 * (rg/device.h's rg_attach; the card the one whose PCI window holds a->phys; 8, 15, 16 or 24 bits, never 32; a pitch
 * of a multiple of 8 bytes up to 4088; at most 2048 x 2048), or NULL with rg_s3_attach_why() saying why. Attached
 * again, the first is detached. rg_s3_detach: the engine idle, the hardware cursor hidden if the device showed it, the
 * registers the attach turned on put back as found, its mappings gone; safe twice. */
int rg_s3_pci_match(unsigned vendor, unsigned device);
const struct rg_device *rg_s3_attach(const struct rg_attach *a);
void rg_s3_detach(void);
const char *rg_s3_attach_why(void);

/* The attach's hardware cursor (its device's cursor_* hooks; docs/s3.md, "The attach"): its image, 1 KB (64 x 64, the
 * AND and XOR masks word-interleaved: cursor.c's layout), always at RG_S3_CURSOR_OFF(vram) from the card's memory's
 * start, whatever offset cursor_load is given: the memory's last kilobyte, or its first 4 MB's where there is more
 * (CR4C/CR4D, 12 bits of 1 KB units, reach 4 MB), where X.Org's s3virge (MIT) keeps it (FBCursorOffset: videoRam less
 * 1 KB). vram is the attach's figure: rg_attach's vram_bytes, else CR36's. The layer's own, as RG_SIS_SURFACE_END's
 * area is the SiS's: GLOS's VRAM manager learns it from rg_vram_reserved (rg/vramres.h: one RG_VRES_LAYER range for
 * 5333:8A01 and 8904), and no surface the device draws may lie there (the hooks can't refuse one); a screen reaching
 * into it attaches without a cursor (caps' cursor 0, cursor_load -1). */
#define RG_S3_CURSOR_BYTES 1024u
#define RG_S3_CURSOR_OFF(vram) \
    ((((uint32_t)(vram) < 0x400000u ? (uint32_t)(vram) : 0x400000u) & ~1023u) - RG_S3_CURSOR_BYTES)
/* The card's memory by CR36 (the attach's measure and rg_vram_measure's): its bits 7-5 by X.Org's s3virge table (MIT;
 * the ViRGE/DX and /GX, 5333:8A01: 0 4 MB, 4 2 MB, 6 1 MB; the Trio3D, 5333:8904: 0 and 2 4 MB, 4 2 MB), 0 for a value
 * the table hasn't */
#define RG_S3_CR36_MEM(cr36) ((unsigned)(cr36) >> 5 & 7u)
#define RG_S3_CR36_BYTES(device, cr36)                                                                   \
    (RG_S3_CR36_MEM(cr36) == 0u || (RG_S3_CR36_MEM(cr36) == 2u && (device) == 0x8904u) ? 4u << 20 \
     : RG_S3_CR36_MEM(cr36) == 4u                                                     ? 2u << 20 \
     : RG_S3_CR36_MEM(cr36) == 6u && (device) == 0x8A01u                              ? 1u << 20 \
                                                                                       : 0u)

/* (2026-12-20) The hook calls the device refused since the attach because the engine was stuck: it didn't take writes
 * within the hook's bounded wait, by SUBSYS_STAT's reads alone (idle with the FIFO's 16 slots free within 100 ms when
 * the device gave it nothing since its sync, within 500 ms at a sync after its own work; with its own work going,
 * slots for the call's first writes). Nothing was written to the engine by any of them. From the first, the device
 * writes the engine no more until the next attach: drawing calls draw nothing, the sync returns -1; the cursor's hooks
 * and the detach's CRTC writes work on. 0 on a healthy engine. Kept after the detach until the next attach. */
uint32_t rg_s3_attach_stuck(void);

#endif
