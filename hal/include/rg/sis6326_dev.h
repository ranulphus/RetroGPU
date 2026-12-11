/* sis6326_dev.h - the SiS 6326 device's open context (hal/src/rg/sis6326.c), for drawing back ends on the SiS
 * layer (DOS-GL's and Glide's, SI4 and SI5), as rg/virge_dev.h is the ViRGE/DX one's. */
#ifndef RG_SIS6326_DEV_H
#define RG_SIS6326_DEV_H
#include <stdint.h>

/* Where the open context's buffers are, all in the low 4 MB (what the display, the 2D engine and the 3D engine's
 * colour and Z writes reach): the colour buffers A and B (B 0 when single buffered), the depth buffer (0 without
 * one; Z16 at the colour buffers' pitch, cleared to SIS_3D_Z_FAR), the pitch in bytes and the bits a pixel (8, 15
 * or 16). The texture heap is rg_opened's mem_start..mem_end: the upper 4 MB on an 8 MB card whose window opened.
 * 0, or -1 when nothing is open. */
int rg_sis6326_layout(uint32_t *front, uint32_t *back, uint32_t *z, int *pitch_bytes, int *bpp);

#endif
