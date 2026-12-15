/* win_rage.c - the Rage 128 device's hooks for a GLOS window the program presents itself (rg/device.h's
 * rg_win_hooks; the windowed DOS-GL plan, W0: written, not yet called on a card; W6 when one is in a bench). A file of
 * its own (rg/rage.c's functions keep their order); cold, after all other code. */
#include "rg/device.h"
#include "rg/rage_dev.h"
#include "rage/r128.h"
#include "rage/regs_r128.h"

#define st rg_r128

/* The engine as the open set it up, without the mode set: the CCE stopped (r128_cce_stop: bounded, a ring's engine
 * reset and its DOS memory given back), the 2D engine set up again (r128_engine_setup: r128_set_mode's second half),
 * the CCE started again as the open started it (from a bus-master ring if it had one, else in PIO; PIO's bursts not
 * asked for again), the flips' sequence register given back the last flip the chip had shown (rg/rage.c's swap counts
 * on it); the 3D state sent again at the next triangle (r128_3d_stale). The layer's embedded microcode: a file's
 * (R128_CCE.BIN) is rg/rage.c's to pass again (W6). Unproven on silicon (W6). */
static RG_COLD void win_resync(void)
{
    const int ring = r128_cce_ring();
    const uint32_t seen = r128_flip_seen();
    if (!st.active)
        return;
    r128_cce_stop();
    r128_engine_setup(st.bpp, st.pitch_bytes);
    if (!ring || r128_cce_init_ring(NULL, 0x10000u) != 0)
        (void)r128_cce_init(NULL);
    if (r128_cce_running())
        r128_cce_reg(R128_GUI_SCRATCH_REG0, seen);
    else
        r128_wr(R128_GUI_SCRATCH_REG0, seen);
    r128_3d_stale = 1;
}

/* The pitch-and-offset words (r128_exa.c's R128GetOffsetPitch, engine2d.c's pitch_offset): the pitch in 8-pixel units
 * at bit 21 (10 bits), the offset in 32-byte units, its part below 32 bytes moved into x as whole pixels; x and y
 * within the engine's widest scissors (DEFAULT_SC_RIGHT_MAX, _BOTTOM_MAX: 8191). The copy trims to the clip in
 * software (r128_copy_from). */
static RG_COLD int win_present_copy(const rg_surface *src, const rg_screen *dst, int x, int y, int w, int h, int dx,
                                    int dy)
{
    int bytes;
    if (!st.active)
        return RG_PRESENT_ESTATE;
    if (rg_present_format(src, dst) != 0)
        return RG_PRESENT_EFORMAT;
    bytes = src->bpp / 8;
    if (dst->pitch_bytes <= 0 || src->pitch_bytes <= 0 || dst->pitch_bytes % (8 * bytes) ||
        src->pitch_bytes % (8 * bytes) || dst->pitch_bytes / (8 * bytes) > 1023 ||
        src->pitch_bytes / (8 * bytes) > 1023 || (dst->off & 31u) % (uint32_t)bytes ||
        (src->off & 31u) % (uint32_t)bytes)
        return RG_PRESENT_EALIGN;
    if (!rg_present_trim(src, dst, &x, &y, &w, &h, &dx, &dy))
        return 0;
    if (dx + w + 32 > 0x1FFF || x + w + 32 > 0x1FFF || dy + h > 0x1FFF || y + h > 0x1FFF)
        return RG_PRESENT_ERANGE;
    RG_GPU_ENTER();
    r128_set_target(dst->off, dst->pitch_bytes, (int)dst->bpp);
    r128_set_clip(dx, dy, dx + w, dy + h);
    r128_copy_from(src->off, src->pitch_bytes, x, y, dx, dy, w, h);
    return 0;
}

/* r128_sync: the CCE's ring or PIO stream fetched and the engine idle, or the FIFO drained, the engine idle and its
 * pixel cache flushed. */
static RG_COLD int win_present_fence(void)
{
    RG_GPU_ENTER();
    return r128_sync(RG_PRESENT_FENCE_US) == 0 ? 0 : -1;
}

const rg_win_hooks rg_r128_win MGA_COLD_DATA = {
    .resync = win_resync,
    .present_copy = win_present_copy,
    .present_fence = win_present_fence,
};
