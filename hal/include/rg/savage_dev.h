/* savage_dev.h - the S3 Savage4 device's open context (hal/src/rg/savage.c), for DOS-GL's and Glide's Savage4 back
 * ends, as rg/nvidia_dev.h is the TNT2's. The 3D engine draws only into tiled buffers (docs/savage.md, S4-3): the
 * device keeps a tiled back buffer and a tiled depth buffer, and shows frames on two linear screens (the BIOS's
 * mode), the back blitted into the hidden one at a swap, then shown by the display start. */
#ifndef RG_SAVAGE_DEV_H
#define RG_SAVAGE_DEV_H
#include <stdint.h>

typedef struct {
    int      active;
    int      width, height, bpp, pitch_bytes;   /* the mode; the linear screens' pitch */
    int      tile_pitch_bytes;                  /* the tiled buffers' rows: whole tiles' pixels (64 at 16 bits, 32 at 32) */
    int      double_buffer, depth_bits;         /* depth: 0, 16 (with 16-bit colour) or 24 (Z24 + 8 stencil, with 32) */
    uint32_t screen_off[2];                     /* the linear screens (one when single-buffered) */
    uint32_t back_off, z_off, heap_off, heap_end;   /* the tiled back and depth buffers (2 KB aligned), the heap */
    int      shown;                             /* the screen shown: 0 or 1 */
    int      draw_front;                        /* GL's glDrawBuffer(GL_FRONT): drawing still goes to the back */
} rg_savage_ctx;

extern rg_savage_ctx rg_savage;
/* The byte offset of pixel (x, y) in a tiled buffer at off (the colour or depth buffer, bpp 16 or 32) */
uint32_t rg_savage_tiled_at(uint32_t off, int x, int y, int bpp);

#endif
