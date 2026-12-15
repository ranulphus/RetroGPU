/* win_nvidia.c - the TNT2 device's hooks (NV4 to NV4x) for a GLOS window the program presents itself (rg/device.h's
 * rg_win_hooks; the windowed DOS-GL plan, W0: written, not yet called on a card; W3 on p4cuda's 7600 GT and bench G's
 * FX 5200). A file of its own (rg/nvidia.c's functions keep their order); cold, after all other code. */
#include "rg/device.h"
#include "rg/nvidia_dev.h"
#include "nvidia/tnt2.h"

#define st rg_tnt2

/* The engine as the open set it up: PFIFO and PGRAPH reset and set up again, the objects, the ring from its start
 * at fb_usable (tnt2_accel_init); the NV4's and NV1x's 3D objects (tnt2_3d_init). The NV34's and NV4x's Rankine and
 * Curie are their back end's to start, as at the open (its on_lost). Unproven on silicon (W3). */
static RG_COLD void win_resync(void)
{
    if (!st.active || tnt2_accel_init() != 0)
        return;
    if (tnt2.arch < 30)
        (void)tnt2_3d_init();
}

/* The 2D surfaces object's rule (tnt2.h: offsets and pitches multiples of 64 bytes, as nouveau's NV04 2D surfaces,
 * which fall back for anything else; its two pitches 16 bits each in SURFACE_PITCH); the blit's points and size 16
 * bits each. The blit ignores the clip object, so tnt2_copy_from trims to the clip in software. */
static RG_COLD int win_present_copy(const rg_surface *src, const rg_screen *dst, int x, int y, int w, int h, int dx,
                                    int dy)
{
    if (!st.active || !tnt2_regs)
        return RG_PRESENT_ESTATE;
    if (rg_present_format(src, dst) != 0)
        return RG_PRESENT_EFORMAT;
    if (((dst->off | src->off) & 63u) || ((dst->pitch_bytes | src->pitch_bytes) & 63) || dst->pitch_bytes <= 0 ||
        src->pitch_bytes <= 0 || dst->pitch_bytes > 0xFFC0 || src->pitch_bytes > 0xFFC0)
        return RG_PRESENT_EALIGN;
    if (!rg_present_trim(src, dst, &x, &y, &w, &h, &dx, &dy))
        return 0;
    if (dx + w > 0x7FFF || dy + h > 0x7FFF || x + w > 0x7FFF || y + h > 0x7FFF)
        return RG_PRESENT_ERANGE;
    RG_GPU_ENTER();
    tnt2_set_target(dst->off, dst->pitch_bytes, (int)dst->bpp);
    tnt2_set_clip(dx, dy, dx + w, dy + h);
    tnt2_copy_from(src->off, src->pitch_bytes, x, y, dx, dy, w, h);     /* (it kicks the ring) */
    return 0;
}

/* tnt2_sync: the ring read to its end and PGRAPH idle (the surfaces' writes are then in memory). */
static RG_COLD int win_present_fence(void)
{
    RG_GPU_ENTER();
    return tnt2_sync(RG_PRESENT_FENCE_US) == 0 ? 0 : -1;
}

const rg_win_hooks rg_tnt2_win MGA_COLD_DATA = {
    .resync = win_resync,
    .present_copy = win_present_copy,
    .present_fence = win_present_fence,
};
