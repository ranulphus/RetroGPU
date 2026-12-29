/* vramres_mga.c - rg_vram_measure's Matrox measure (rg/vramres.h), apart from vramres.c because it names the Matrox
 * HAL (mga_fb, mga.fb_size, mga_probe_vram): GLOS's kernel builds vramres.c, and its Matrox HAL - and this file with
 * it - is a loadable module, which calls rg_vram_mga_install at its load. Until an install vramres.c measures no
 * Matrox card (0) and touches nothing. No C library: GLOS builds this file with its kernel's flags. */
#include "rg/vramres.h"
#include "mga/hal.h"

#define MGA_PROBE_MAX_MB 64u            /* (the largest aperture the HAL maps: the G400's and G550's 32 MB) */

uint32_t rg_vram_mga_measure(volatile void *fbp)
{
    uint32_t saved[MGA_PROBE_MAX_MB + 1], n, mb, r;
    volatile uint8_t *fb = mga_fb;
    if (!fb || (fbp && fbp != (volatile void *)fb) || mga.fb_size < (1u << 20))
        return 0;
    n = mga.fb_size >> 20;
    if (n > MGA_PROBE_MAX_MB)
        return 0;
    /* (the words mga_probe_vram writes: each megabyte's first, and the first megabyte's second) */
    for (mb = 0; mb < n; mb++)
        saved[mb] = *(volatile uint32_t *)(fb + (mb << 20));
    saved[n] = *(volatile uint32_t *)(fb + 4);
    r = mga_probe_vram();
    /* (back from the top: a megabyte that mirrors the first (an aperture larger than the memory) gives the first's
     * word back before the first's own is written last) */
    for (mb = n; mb-- > 1;)
        *(volatile uint32_t *)(fb + (mb << 20)) = saved[mb];
    *(volatile uint32_t *)(fb + 4) = saved[n];
    *(volatile uint32_t *)fb = saved[0];
    return r;
}

void rg_vram_mga_install(void)
{
    rg_vram_mga_hook = rg_vram_mga_measure;
}
