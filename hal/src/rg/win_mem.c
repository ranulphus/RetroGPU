/* win_mem.c - the memory device's hooks for a GLOS window the program presents itself (rg/device.h's rg_win_hooks;
 * the windowed DOS-GL plan, W0), for completeness: its windows are GLOS_DRAW_BLIT's. The host's tests run it on a
 * screen in memory. A file of its own (rg/mem.c's functions keep their order); cold, after all other code. */
#include "rg/softbuf.h"
#include <string.h>

/* For completeness (this device's windows are GLOS_DRAW_BLIT's): the frame just finished, the hidden buffer
 * (rg_sb_color(0); the one buffer when single-buffered), copied by the CPU into the screen's CPU view (dst->base, its
 * first pixel); src gives only its size and format, which must be the buffers'. Any offset and pitch. */
static RG_COLD int win_present_copy(const rg_surface *src, const rg_screen *dst, int x, int y, int w, int h, int dx,
                                    int dy)
{
    const uint8_t *from;
    volatile uint8_t *to;
    int bytes, j;
    if (!rg_sb.active || !dst->base)
        return RG_PRESENT_ESTATE;
    if (rg_present_format(src, dst) != 0 || src->bpp != rg_sb.bpp)
        return RG_PRESENT_EFORMAT;
    if (dst->pitch_bytes <= 0)
        return RG_PRESENT_EALIGN;
    if (!rg_present_trim(src, dst, &x, &y, &w, &h, &dx, &dy))
        return 0;
    bytes = rg_sb.bpp / 8;
    from = rg_sb_color(0) + (size_t)y * (size_t)rg_sb.pitch + (size_t)x * (size_t)bytes;
    to = dst->base + (size_t)dy * (size_t)dst->pitch_bytes + (size_t)dx * (size_t)bytes;
    for (j = 0; j < h; j++, from += rg_sb.pitch, to += dst->pitch_bytes)
        memcpy((void *)(uintptr_t)to, from, (size_t)w * (size_t)bytes);
    return 0;
}

static RG_COLD int win_present_fence(void) { return 0; }   /* (the CPU's copies are done) */

const rg_win_hooks rg_mem_win MGA_COLD_DATA = {
    .resync = NULL,                     /* (no engine) */
    .present_copy = win_present_copy,
    .present_fence = win_present_fence,
};
