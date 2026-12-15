/* tex.c - the Permedia 2's texture maps in video memory (3dlabs/tri.h; docs/permedia2.md, PM2). TI's Programmer's
 * Reference 4.5: a map is addressed as TextureBaseAddress + T x W + S in texels, W from TextureMapFormat's partial
 * products (TI's table of widths: 32 at least), the texel 4, 8, 16, 24 or 32 bits. Written here by the CPU through
 * the aperture (the bypass, TI 4.5.1), linear: TextureMapFormat's SubPatch stays off, so no patched layout is
 * needed. A Sync first, so no triangle still reading the old texels is overtaken. */
#include "3dlabs/pm2.h"
#include "3dlabs/tri.h"
#include "mga/sys.h"
#include "mga/prof.h"
#include <string.h>

int pm2_tex_ci4_high;

int pm2_tex_bits(int fmt)
{
    switch (fmt) {
    case PM2_TF_8888: case PM2_TF_YUV444: return 32;
    case PM2_TF_5551: case PM2_TF_4444: case PM2_TF_565: case PM2_TF_YUV422: return 16;
    case PM2_TF_332: case PM2_TF_2321: case PM2_TF_CI8: return 8;
    case PM2_TF_CI4: return 4;
    default: return 0;
    }
}

int pm2_tex_stride(const pm2_texture *t)
{
    return (int)pm2_width_pp(1u << (t->lw & 15), NULL);
}

uint32_t pm2_tex_bytes(const pm2_texture *t)
{
    return (uint32_t)pm2_tex_stride(t) * (1u << (t->lh & 15)) * (uint32_t)pm2_tex_bits(t->fmt) / 8u;
}

int pm2_tex_load(const pm2_texture *t, const void *texels) { return pm2_tex_load_ex(t, texels, 1); }

int pm2_tex_load_ex(const pm2_texture *t, const void *texels, int sync)
{
    const int bits = pm2_tex_bits(t->fmt), w = 1 << (t->lw & 15), h = 1 << (t->lh & 15);
    const uint32_t stride = (uint32_t)pm2_tex_stride(t) * (uint32_t)bits / 8u;
    const uint32_t row = ((uint32_t)w * (uint32_t)bits + 7u) / 8u;
    const uint8_t *src = (const uint8_t *)texels;
    int y, po;
    if (!pm2.fb || !bits || t->lw > 11 || t->lh > 11 || !stride || (t->base * 8u) % (uint32_t)bits
        || t->base + pm2_tex_bytes(t) > pm2.vram_bytes)
        return -1;
    if (sync && !pm2_dead && !pm2_quiet)        /* (nothing queued since the last Sync: the engine is idle) */
        (void)pm2_sync(1000000u);
    po = PROF_SWITCH(PROF_STRAP);               /* (PROF=1: the CPU's writes through the aperture, "upload") */
    for (y = 0; y < h; y++, src += row) {
        volatile uint8_t *d = pm2.fb + t->base + (uint32_t)y * stride;
        if (bits == 4 && pm2_tex_ci4_high) {    /* (the even texel in the high nibble) */
            uint32_t i;
            for (i = 0; i < row; i++)
                d[i] = (uint8_t)(src[i] << 4 | src[i] >> 4);
        } else
            memcpy((void *)d, src, row);
    }
    PROF_BACK(po);
    return 0;
}
