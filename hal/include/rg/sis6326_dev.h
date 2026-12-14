/* sis6326_dev.h - the SiS 6326 device's open context (hal/src/rg/sis6326.c), for drawing back ends on the SiS
 * layer (DOS-GL's gl/src/backend/sis6326, SI4; Glide's, SI5), as rg/tnt2_dev.h is the TNT2 one's. */
#ifndef RG_SIS6326_DEV_H
#define RG_SIS6326_DEV_H
#include <stdint.h>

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

#endif
