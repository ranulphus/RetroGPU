/* nvidia_dev.h - the TNT2 device's open context (hal/src/rg/nvidia.c), for DOS-GL's TNT2 drawing back end
 * (gl/src/backend/riva), as rg/mga_dev.h is the Matrox one's. */
#ifndef RG_TNT2_DEV_H
#define RG_TNT2_DEV_H
#include <stdint.h>

typedef struct {
    int      active;
    int      width, height, pitch_bytes, bpp;
    int      double_buffer, depth_bits;     /* depth: 16 with 16-bit colour, 24 (Z24S8) with 32 */
    uint32_t front_off, back_off, z_off, heap_off, heap_end;
    int      front_is_a, draw_front;
} rg_tnt2_ctx;

extern rg_tnt2_ctx rg_tnt2;
uint32_t rg_tnt2_color_off(int front);     /* the colour buffer shown (1) or hidden (0) now */

/* (W3, docs/glwin-w3.md) The NV30 and NV40 families' GLOS window (hal/src/rg/nv_glwin.c), on the same context:
 * rg_tnt2_win, the full-screen table's window hooks (its window_dev the window's own table, rg_nv_win_device, whose
 * drawing back end is the full-screen one's: DOS-GL's nv30). rg_nv_glwin_renewed: 1 once after each renew (GLOS took
 * the engine from the window - a session, a mode set - and the device set PFIFO, PGRAPH, the ring and the objects up
 * again; GLOS copies none of the blocks), asked by the back end's sync hook, which the device calls at once after the
 * renew, before anything more is drawn: the back end's 3D class started again (tnt2_rankine_init), its state and its
 * copies in video memory forgotten (textures, programs, the vertex streams and caches); 0 otherwise. */
struct rg_win_hooks;
extern const struct rg_win_hooks rg_tnt2_win;
int rg_nv_glwin_renewed(void);

#endif
