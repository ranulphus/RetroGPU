/* rgpresent.c - what every device's present_copy shares (rg/device.h; the windowed-GL plan, W0): the screen's format
 * against the source's, and a copy's rectangle trimmed to both. Cold: no hot path runs it (RG_COLD). */
#include "rg/device.h"

RG_COLD int rg_present_format(const rg_surface *src, const rg_screen *dst)
{
    if (src->bpp == 16 && dst->bpp == 16 && dst->rpos == 11 && dst->rsize == 5 && dst->gpos == 5 && dst->gsize == 6 &&
        dst->bpos == 0 && dst->bsize == 5)
        return 0;                               /* R5G6B5 */
    if (src->bpp == 32 && dst->bpp == 32 && dst->rpos == 16 && dst->rsize == 8 && dst->gpos == 8 && dst->gsize == 8 &&
        dst->bpos == 0 && dst->bsize == 8)
        return 0;                               /* X8R8G8B8 (the top byte not the screen's) */
    return RG_PRESENT_EFORMAT;
}

RG_COLD int rg_present_trim(const rg_surface *src, const rg_screen *dst, int *x, int *y, int *w, int *h, int *dx,
                            int *dy)
{
    int d;
    if (*x < 0)
        d = -*x, *x = 0, *dx += d, *w -= d;
    if (*y < 0)
        d = -*y, *y = 0, *dy += d, *h -= d;
    if (*dx < 0)
        d = -*dx, *dx = 0, *x += d, *w -= d;
    if (*dy < 0)
        d = -*dy, *dy = 0, *y += d, *h -= d;
    if (*x + *w > src->width)
        *w = src->width - *x;
    if (*y + *h > src->height)
        *h = src->height - *y;
    if (*dx + *w > dst->width)
        *w = dst->width - *dx;
    if (*dy + *h > dst->height)
        *h = dst->height - *dy;
    return *w > 0 && *h > 0;
}
