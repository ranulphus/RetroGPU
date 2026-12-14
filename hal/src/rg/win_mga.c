/* win_mga.c - the Matrox device's hooks for a GLOS window the program presents itself (rg/device.h's rg_win_hooks;
 * the windowed DOS-GL plan, W0: written, not yet called; W1 proves them in Loop A). A file of its own (rg/mga.c's
 * functions keep their order); cold, after all other code. */
#include "rg/mga_dev.h"
#include "mga/mmio.h"
#include <string.h>

/* (the Matrox window's own slow path does the same through rg_mga_glos_slow) */
static RG_COLD void win_resync(void) { engine_resync(); }

/* The 2D engine's rules (docs/matrox-2d.md §1-2; rg_mga_pitch_for): the target's pitch a multiple of 32 pixels, at
 * most 4096 (FR-HAL-8); its origin (DSTORG) on 64 bytes from the G200 on (the G400's unit and the HAL's targets'; the
 * G200's own is 32), in whole pixels on the G100 (YDSTORG); the source anywhere on the G200 and G400 (SRCORG on
 * 64 bytes, the rest in AR3: engine_copy_from), in whole pixels on the G100 (its addresses absolute). The clip is the
 * rectangle, trimmed in software first; the target, clip and MACCESS are put back after (engine_save, engine_restore:
 * the HAL's 3D target is the same registers). */
static RG_COLD int win_present_copy(const rg_surface *src, const rg_screen *dst, int x, int y, int w, int h, int dx,
                                    int dy)
{
    mga_engine_state s;
    mga_target t;
    int bytes;
    if (!rg_mga.active || !mga_mmio)
        return RG_PRESENT_ESTATE;
    if (rg_present_format(src, dst) != 0)
        return RG_PRESENT_EFORMAT;
    bytes = src->bpp / 8;
    if (dst->pitch_bytes <= 0 || dst->pitch_bytes % (32 * bytes) || dst->pitch_bytes / bytes > 4096 ||
        src->pitch_bytes <= 0 || src->pitch_bytes % bytes)
        return RG_PRESENT_EALIGN;
    if (mga.has_dstorg ? (dst->off & 63u) != 0
                       : (dst->off % (uint32_t)bytes) != 0 || (src->off % (uint32_t)bytes) != 0)
        return RG_PRESENT_EALIGN;
    if (!rg_present_trim(src, dst, &x, &y, &w, &h, &dx, &dy))
        return 0;
    RG_GPU_ENTER();
    engine_save(&s);
    memset(&t, 0, sizeof t);
    t.color_off = dst->off;
    t.pitch_px = dst->pitch_bytes / bytes;
    t.bpp = (int)dst->bpp;
    engine_set_target(&t);
    engine_set_clip(dx, dy, dx + w, dy + h);
    engine_copy_from(src->off, src->pitch_bytes / bytes, x, y, dx, dy, w, h);
    engine_restore(&s);
    return 0;
}

/* engine_sync: the bus FIFO empty and the drawing engine idle (at least 120 ms before it gives up and resets). */
static RG_COLD int win_present_fence(void)
{
    RG_GPU_ENTER();
    return engine_sync(RG_PRESENT_FENCE_US) == 0 ? 0 : -1;
}

const rg_win_hooks rg_mga_win MGA_COLD_DATA = {
    .resync = win_resync,
    .present_copy = win_present_copy,
    .present_fence = win_present_fence,
};
