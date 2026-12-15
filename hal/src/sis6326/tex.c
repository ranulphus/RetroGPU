/* tex.c - the SiS 6326's textures in video memory (docs/sis6326.md, SI2): Utah-GLX's layout (sis6326tex.c's
 * sis6326CreateTexObj: each level linear, levels one after another at 32-byte alignment, the block 64-byte
 * aligned), its pitch control codes (sis6326state.c: "discovered ... by trial and error": for 16-bit texels
 * 128 x (log2 w - 1), for 8-bit 128 x (log2 w - 2), which are log2 of the row's dwords in bits 10:7), and the texels
 * written by the CPU. Rows narrower than a dword are padded to one (Utah-GLX's formula went negative there). */
#include "sis6326/sis6326.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include <string.h>

int sis_tex_texel_bytes(int fmt)
{
    switch (fmt) {
    case SIS_TEX_RGB555: case SIS_TEX_RGB565: case SIS_TEX_ARGB1555: case SIS_TEX_ARGB4444: case SIS_TEX_AL88:
        return 2;
    case SIS_TEX_ARGB8888:
        return 4;
    case SIS_TEX_L8: case SIS_TEX_AL44:
        return 1;
    default:
        return 0;
    }
}

int sis_tex_level_w(const sis_texture *t, int level) { return t->lw - level > 0 ? 1 << (t->lw - level) : 1; }
int sis_tex_level_h(const sis_texture *t, int level) { return t->lh - level > 0 ? 1 << (t->lh - level) : 1; }

int sis_tex_pitch(const sis_texture *t, int level)
{
    const int b = sis_tex_level_w(t, level) * sis_tex_texel_bytes(t->fmt);
    return b < 4 ? 4 : b;
}

uint32_t sis_tex_pitch_code(int pitch_bytes)
{
    uint32_t l = 0;
    while ((4 << l) < pitch_bytes && l < 15)
        l++;
    return l << 7;
}

uint32_t sis_tex_level_offset(const sis_texture *t, int level)
{
    uint32_t off = 0;
    int n;
    for (n = 0; n < level; n++)
        off += ((uint32_t)sis_tex_pitch(t, n) * (uint32_t)sis_tex_level_h(t, n) + 31u) & ~31u;
    return off;
}

uint32_t sis_tex_bytes(const sis_texture *t) { return sis_tex_level_offset(t, t->levels); }

int sis_tex_load(const sis_texture *t, int level, const void *texels)
{
    const int w = sis_tex_level_w(t, level), h = sis_tex_level_h(t, level), tb = sis_tex_texel_bytes(t->fmt);
    const int pitch = sis_tex_pitch(t, level), row = w * tb;
    const uint32_t at = t->base + sis_tex_level_offset(t, level);
    const uint8_t *src = (const uint8_t *)texels;
    uint8_t buf[2048 + 8];
    int y, i;
    if (!sis.fb || !tb || at + (uint32_t)pitch * (uint32_t)h > sis.fb_bytes)
        return -1;
    if (sis.mode_bpp && !sis_dead)
        (void)sis_sync(SIS_WAIT_US);        /* (no triangle still reading them) */
    for (y = 0; y < h; y++) {
        volatile uint32_t *d = (volatile uint32_t *)(sis.fb + at + (uint32_t)y * (uint32_t)pitch);
        memset(buf, 0, (size_t)pitch);
        memcpy(buf, src + (long)y * row, (size_t)row);
        for (i = 0; i < pitch / 4; i++) {
            uint32_t v;
            memcpy(&v, buf + 4 * i, 4);
            d[i] = v;
        }
    }
    sis_3d_tex_written();
    return 0;
}
