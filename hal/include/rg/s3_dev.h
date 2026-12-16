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
 * again, the first is detached. rg_s3_detach: the engine idle, the registers the attach turned on put back as found,
 * its mapping gone; safe twice. */
int rg_s3_pci_match(unsigned vendor, unsigned device);
const struct rg_device *rg_s3_attach(const struct rg_attach *a);
void rg_s3_detach(void);
const char *rg_s3_attach_why(void);

#endif
