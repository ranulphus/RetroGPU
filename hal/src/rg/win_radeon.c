/* win_radeon.c - the Radeon device's hooks (R100 to R500) for a GLOS window the program presents itself
 * (rg/device.h's rg_win_hooks; the windowed DOS-GL plan, W0; W2 on athlon64's X1650 and t42pro's RV350 through
 * radeon_glwin.c, docs/glwin-w2.md; W4 on the T42's M7). A file of its own (rg/radeon.c's functions keep their
 * order); cold, after all other code. */
#include "rg/device.h"
#include "rg/radeon_dev.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include <stdlib.h>

#define st rg_radeon

/* The engine as the open set it up, without the mode set: a command processor GLOS's session may have stopped or
 * reset under the program abandoned (its queue off at once, the recovery reset, its DOS memory freed once the engine
 * came back: radeon_cp_abandon), the 2D engine set up again (radeon_engine_setup: radeon_set_mode's second half),
 * then, if it ran, the command processor from a new ring, its vertex area too (cp.c keeps what the open asked for),
 * the flips' sequence register given back the last flip the chip had shown, so that rg/radeon.c's next swap finds
 * its count where it left it (a flip the session lost costs that swap its 500 ms bound, once). The layer's embedded
 * microcode: a file's (R100_CP.BIN, R300_CP.BIN) is rg/radeon.c's to pass again (W2). The 3D state is the back
 * end's (its on_lost: radeon_tcl_forget and the rest). Unproven on silicon (W2, W4). */
static RG_COLD void win_resync(void)
{
    const int ring = radeon_cp_running();
    const uint32_t seen = ring ? radeon_flip_seen() : 0u;
    if (!st.active)
        return;
    if (ring)
        (void)radeon_cp_abandon();
    if (radeon_dead)
        return;
    radeon_engine_setup(st.bpp, st.pitch_bytes);
    if (ring && radeon_cp_init(NULL, 0x10000u) == 0)
        radeon_cp_reg(RADEON_GUI_SCRATCH_REG0, seen);
}

/* (W2, 2026-12-19) A 32-bit present copied as pairs of 16-bit pixels: the same bytes (a SRCCOPY between surfaces of
 * one data type moves the bits as they are), x and the width doubled, the rows' bytes and the pitches as they were.
 * Athlon64's X1650 Pro presented a 32-bit window at 52% of full screen (GLQuake 137 fps against 266; 96% at 16 bits):
 * by DGL_STATS the present ~1.5 ms a frame there against ~0.1 at 16 bits, and full screen's own 32-bit cost is its
 * 2D engine's masked depth clear, so the 2D engine's 32-bit path is the likely one; its 16-bit path moved the 16-bit
 * window's frames at full speed. 1: the pairs (a rectangle whose doubled x stays within the scissors' 8191);
 * DGL_RADEON_COPY32=1: the 32-bit copy as before (the A/B). */
static RG_COLD int as_pairs(const rg_surface *src, const rg_screen *dst, int x, int w, int dx)
{
    const char *e = getenv(MGA_COLD_STR("DGL_RADEON_COPY32"));
    return src->bpp == 32 && !(e && *e == '1') && 2u * (uint32_t)(dx + w) + (dst->off & 1023u) / 2u <= 0x1FFFu &&
           2u * (uint32_t)(x + w) + (src->off & 1023u) / 2u <= 0x1FFFu;
}

/* The pitch-and-offset words (radeon_exa.c's RADEONGetOffsetPitch, engine2d.c's pitch_offset): the pitch in 64-byte
 * units at bit 22 (8 bits here), the offset in 1 KB units, its part below 1 KB moved into x as whole pixels; x and y
 * within the engine's widest scissors (DEFAULT_SC_RIGHT_MAX, _BOTTOM_MAX: 8191). The copy trims to the clip in
 * software (radeon_copy_from), its direction left to right and top down (two surfaces). R100 to R500 alike: the
 * R300 family's 2D drawing registers are the R100's. (The R400 family's first megabyte, where the 3D engine drew
 * wrong (rg/radeon.c's probe), holds the screen at offset 0: the 2D engine's writes there are W2's to check.) */
static RG_COLD int win_present_copy(const rg_surface *src, const rg_screen *dst, int x, int y, int w, int h, int dx,
                                    int dy)
{
    uint32_t bytes;
    if (!st.active || radeon_dead)
        return RG_PRESENT_ESTATE;
    if (rg_present_format(src, dst) != 0)
        return RG_PRESENT_EFORMAT;
    bytes = (uint32_t)src->bpp / 8u;
    if (dst->pitch_bytes <= 0 || src->pitch_bytes <= 0 || ((dst->pitch_bytes | src->pitch_bytes) & 63) ||
        dst->pitch_bytes > 255 * 64 || src->pitch_bytes > 255 * 64 || (dst->off & 1023u) % bytes ||
        (src->off & 1023u) % bytes)
        return RG_PRESENT_EALIGN;
    if (!rg_present_trim(src, dst, &x, &y, &w, &h, &dx, &dy))
        return 0;
    if ((uint32_t)(dx + w) + (dst->off & 1023u) / bytes > 0x1FFFu ||
        (uint32_t)(x + w) + (src->off & 1023u) / bytes > 0x1FFFu || dy + h > 0x1FFF || y + h > 0x1FFF)
        return RG_PRESENT_ERANGE;
    RG_GPU_ENTER();
    if (as_pairs(src, dst, x, w, dx)) {         /* (above) */
        radeon_set_target(dst->off, dst->pitch_bytes, 16);
        radeon_set_clip(2 * dx, dy, 2 * (dx + w), dy + h);
        radeon_copy_from(src->off, src->pitch_bytes, 2 * x, y, 2 * dx, dy, 2 * w, h);
        return 0;
    }
    radeon_set_target(dst->off, dst->pitch_bytes, (int)dst->bpp);
    radeon_set_clip(dx, dy, dx + w, dy + h);
    radeon_copy_from(src->off, src->pitch_bytes, x, y, dx, dy, w, h);
    return 0;
}

/* radeon_sync: through the command processor, the caches purged in the stream and the ring fetched with the engine
 * idle; by registers, the FIFO drained, the engine idle and its destination caches flushed to memory. */
static RG_COLD int win_present_fence(void)
{
    RG_GPU_ENTER();
    return radeon_sync(RG_PRESENT_FENCE_US) == 0 ? 0 : -1;
}

const rg_win_hooks rg_radeon_win MGA_COLD_DATA = {
    .resync = win_resync,
    .present_copy = win_present_copy,
    .present_fence = win_present_fence,
    .window_dev = &rg_radeon_win_device,        /* (W2: the window's own table, radeon_glwin.c; its resync the owned
                                                   one, radeon_glwin.c's renew, this file's resync W0's) */
};
