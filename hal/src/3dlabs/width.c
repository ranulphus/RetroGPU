/* width.c - the Permedia 2's buffer widths (docs/3dlabs.md, PM1): TI's Programmer's Reference, appendix C - every
 * buffer the engine draws or reads is base + y x W + x pixels, W the sum of three partial products 16 << PPn (PPn 0
 * adding nothing), set in FBReadMode, LBReadMode and TextureMapFormat. A file of its own so that the 2D (engine2d.c)
 * and GLOS's loadable 3dlabs module (hal/src/rg/3dlabs_attach.c) have it without the mode code (mode.c). */
#include "3dlabs/pm2.h"

static const struct { uint16_t w; uint8_t pp0, pp1, pp2; } widths[] = {
    { 32, 1, 0, 0 },   { 64, 1, 1, 0 },   { 96, 1, 1, 1 },   { 128, 2, 1, 1 },  { 160, 2, 2, 1 },  { 192, 2, 2, 2 },
    { 224, 3, 2, 1 },  { 256, 3, 2, 2 },  { 288, 3, 3, 1 },  { 320, 3, 3, 2 },  { 384, 3, 3, 3 },  { 416, 4, 3, 1 },
    { 448, 4, 3, 2 },  { 512, 4, 3, 3 },  { 544, 4, 4, 1 },  { 576, 4, 4, 2 },  { 640, 4, 4, 3 },  { 768, 4, 4, 4 },
    { 800, 5, 4, 1 },  { 832, 5, 4, 2 },  { 896, 5, 4, 3 },  { 1024, 5, 4, 4 }, { 1056, 5, 5, 1 }, { 1088, 5, 5, 2 },
    { 1152, 5, 5, 3 }, { 1280, 5, 5, 4 }, { 1536, 5, 5, 5 }, { 1568, 6, 5, 1 }, { 1600, 6, 5, 2 }, { 1664, 6, 5, 3 },
    { 1792, 6, 5, 4 }, { 2048, 6, 5, 5 },
};

unsigned pm2_width_pp(unsigned px, uint32_t *pp)
{
    unsigned i;
    for (i = 0; i < sizeof widths / sizeof widths[0]; i++)
        if (widths[i].w >= px) {
            if (pp)
                *pp = (uint32_t)widths[i].pp0 | (uint32_t)widths[i].pp1 << 3 | (uint32_t)widths[i].pp2 << 6;
            return widths[i].w;
        }
    return 0;
}
