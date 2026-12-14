/* win_savage.c - the Savage4 device's hooks for a GLOS window the program presents itself (rg/device.h's
 * rg_win_hooks; the windowed DOS-GL plan, W0: written, not yet called on a card; W6 when one is in a bench). A file of
 * its own (rg/savage.c's functions keep their order); cold, after all other code. */
#include "rg/device.h"
#include "rg/savage_dev.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"

#define st rg_savage

/* The engine as the open set it up, without the mode set: the BCI stopped (bounded), the engine reset
 * (savage_engine_reset: X's SavageGEReset), the BCI with its COB and shadow status started again, command DMA again if
 * it was on, the global bitmap descriptor as the open wrote it; the 3D state sent whole at the next emit
 * (savage_3d_forget). Unproven on silicon (W6). */
static RG_COLD void win_resync(void)
{
    int dma;
    if (!st.active)
        return;
    dma = savage_bci_dma_on();
    savage_bci_stop();
    if (savage_engine_reset() != 0 || savage_bci_init(1) != 0)
        return;
    if (dma)
        (void)savage_bci_dma(1);
    savage_bci_gbd(0, st.pitch_bytes / (st.bpp / 8), st.bpp, SAVAGE_BD_TILE_NONE);
    savage_3d_forget();
}

/* The target's rule (savage.h, engine2d.c: offset and pitch multiples of 8 bytes; the descriptor's stride in pixels,
 * 16 bits); coordinates 12 bits each (engine2d.c's xy()). The source is the 3D engine's tiled back buffer (its rows
 * whole tiles: tile_pitch_bytes), so the copy is the swap's savage_copy_from_tiled; any other surface linear. Trimmed
 * to the clip in software (engine2d.c's copy). */
static RG_COLD int win_present_copy(const rg_surface *src, const rg_screen *dst, int x, int y, int w, int h, int dx,
                                    int dy)
{
    int bytes;
    if (!st.active || savage_dead)
        return RG_PRESENT_ESTATE;
    if (rg_present_format(src, dst) != 0)
        return RG_PRESENT_EFORMAT;
    bytes = src->bpp / 8;
    if (((dst->off | src->off) & 7u) || ((dst->pitch_bytes | src->pitch_bytes) & 7) || dst->pitch_bytes <= 0 ||
        src->pitch_bytes <= 0 || dst->pitch_bytes / bytes > 0xFFFF || src->pitch_bytes / bytes > 0xFFFF)
        return RG_PRESENT_EALIGN;
    if (!rg_present_trim(src, dst, &x, &y, &w, &h, &dx, &dy))
        return 0;
    if (dx + w > 4096 || dy + h > 4096 || x + w > 4096 || y + h > 4096)
        return RG_PRESENT_ERANGE;
    RG_GPU_ENTER();
    savage_set_target(dst->off, dst->pitch_bytes, (int)dst->bpp);
    savage_set_clip(dx, dy, dx + w, dy + h);
    if (src->off == st.back_off)
        savage_copy_from_tiled(src->off, src->pitch_bytes, x, y, dx, dy, w, h);
    else
        savage_copy_from(src->off, src->pitch_bytes, x, y, dx, dy, w, h);
    return 0;
}

/* savage_sync: the BCI's queue empty and the engine idle by the shadow status (never the status register in a loop). */
static RG_COLD int win_present_fence(void)
{
    RG_GPU_ENTER();
    return savage_sync(RG_PRESENT_FENCE_US) == 0 ? 0 : -1;
}

const rg_win_hooks rg_savage_win MGA_COLD_DATA = {
    .resync = win_resync,
    .present_copy = win_present_copy,
    .present_fence = win_present_fence,
};
