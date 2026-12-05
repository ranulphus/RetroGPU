/* tex.c - the S3 Savage4's textures in VRAM (the Savage4 plan's S4-3): the chip samples textures only in its tiled
 * layout, which the CPU writes. Mesa 7.11.2's savagetex.c (MIT) gives it for the Savage3D and Savage4
 * (tileInfo_s3d_s4, savageUploadTile, savageUploadTiny, savageUploadTexLevel, savageTexImageSize):
 *   - tiles of 2 KB, written one after another across the image, row by row of tiles; inside a tile, subtiles of
 *     4 x 8 texels (1 x 2 blocks of 4 x 4 for DXT), each written row by row, the subtiles row by row;
 *   - 16-bit: tiles of 64 x 16 (16 x 2 subtiles), 32-bit: 32 x 16 (8 x 2), 8-bit: 64 x 32 (16 x 4), DXT1: 16 x 16
 *     blocks (16 x 8 subtiles), DXT3/5: 16 x 8 blocks (16 x 4);
 *   - an image narrower or shorter than a tile takes whole subtiles; under 8 texels a side it is repeated to fill
 *     them; the last three levels (4 x 4, 2 x 2, 1 x 1) share one area, the hardware finding the small two inside it
 *     ("tinyOffset");
 *   - levels one after another (a level of 4 x 4 or less takes no room of its own).
 * The bench's STILE measured the same subtiles in the frame buffer's tiles. */
#include "savage/savage.h"
#include <string.h>

typedef struct {
    unsigned width, height;         /* a tile, in texels (blocks for DXT) */
    unsigned w_in_sub, h_in_sub;    /* ... in subtiles */
    unsigned sub_w, sub_h;          /* a subtile */
    unsigned tiny[2];               /* where the 1 and 2 texel images go in the shared area */
} tile_info;

/* (tileInfo_s3d_s4: DXT1, 8-bit, 16-bit, DXT3/5, 32-bit) */
static const tile_info infos[5] = {
    { 16, 16, 16, 8, 1, 2, { 0x18, 0x10 } },
    { 64, 32, 16, 4, 4, 8, { 0x30, 0x20 } },
    { 64, 16, 16, 2, 4, 8, { 0x60, 0x40 } },
    { 16, 8, 16, 4, 1, 2, { 0x30, 0x20 } },
    { 32, 16, 8, 2, 4, 8, { 0xC0, 0x80 } },
};

/* kind: SAVAGE_TEX_8, _16, _32, _DXT1, _DXTN; bpp: bytes a texel (a block for DXT) */
static const tile_info *info_of(int kind, unsigned *bpp)
{
    switch (kind) {
    case SAVAGE_TEX_8: *bpp = 1; return &infos[1];
    case SAVAGE_TEX_32: *bpp = 4; return &infos[4];
    case SAVAGE_TEX_DXT1: *bpp = 8; return &infos[0];
    case SAVAGE_TEX_DXTN: *bpp = 16; return &infos[3];
    default: *bpp = 2; return &infos[2];
    }
}

static int dxt(int kind) { return kind == SAVAGE_TEX_DXT1 || kind == SAVAGE_TEX_DXTN; }

/* The room one level takes (savageTexImageSize; for DXT, sizes in blocks, Mesa's compressed variant) */
static uint32_t level_bytes(int kind, unsigned w, unsigned h)
{
    unsigned bpp;
    (void)info_of(kind, &bpp);
    if (dxt(kind)) {                            /* (savageCompressedTexImageSize: in blocks) */
        const unsigned bw = (w + 3) / 4, bh = (h + 3) / 4;
        if (bw >= 2 && bh >= 2)
            return bw * bh * bpp;
        if (bw <= 1 && bh <= 1)
            return 0;
        return (bw >= 2 ? bw * 2 : 2 * bh) * bpp;
    }
    if (w >= 8 && h >= 8)
        return w * h * bpp;
    if (w <= 4 && h <= 4)
        return 0;
    if (w >= 8)
        return w * 8 * bpp;
    if (h >= 8)
        return 8 * h * bpp;
    return 64 * bpp;
}

uint32_t savage_tex_level_offset(int kind, unsigned w, unsigned h, int level)
{
    uint32_t off = 0;
    int k;
    for (k = 0; k < level; k++) {
        off += level_bytes(kind, w, h);
        w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
    }
    return off;
}

uint32_t savage_tex_bytes(int kind, unsigned w, unsigned h, int levels)
{
    /* (the levels, then, when the last level took no room of its own, the area the last three share: 64 texels, or
     * 4 blocks; rounded to 2 KB, as Mesa's savageSetTexImages) */
    uint32_t n = savage_tex_level_offset(kind, w, h, levels);
    unsigned bpp, lw = w, lh = h;
    int k;
    (void)info_of(kind, &bpp);
    for (k = 0; k + 1 < levels; k++)
        lw = lw > 1 ? lw / 2 : 1, lh = lh > 1 ? lh / 2 : 1;
    if (level_bytes(kind, lw, lh) == 0)
        n += (dxt(kind) ? 4u : 64u) * bpp;
    return (n + 2047u) & ~2047u;
}

static uint8_t *subtile(uint8_t *dest, const uint8_t *src, unsigned stride, unsigned wbytes, unsigned rows)
{
    unsigned y;
    for (y = 0; y < rows; ++y) {
        memcpy(dest, src, wbytes);
        src += stride;
        dest += wbytes;
    }
    return dest;
}

/* (savageUploadTile) */
static void upload_tile(const tile_info *ti, unsigned w_in_sub, unsigned h_in_sub, unsigned bpp, const uint8_t *src,
                        unsigned stride, uint8_t *dest)
{
    const unsigned sub_stride = ti->sub_w * bpp;
    const uint8_t *row = src;
    unsigned sx, sy;
    for (sy = 0; sy < h_in_sub; ++sy) {
        const uint8_t *t = row;
        for (sx = 0; sx < w_in_sub; ++sx) {
            dest = subtile(dest, t, stride, sub_stride, ti->sub_h);
            t += sub_stride;
        }
        row += stride * ti->sub_h;
    }
}

/* (savageUploadTiny) */
static void upload_tiny(const tile_info *ti, unsigned pw, unsigned ph, unsigned w, unsigned h, unsigned bpp,
                        const uint8_t *src, uint8_t *dest)
{
    const unsigned size = pw > ph ? pw : ph;
    if (w > ti->sub_w) {
        const unsigned w_in_sub = w / ti->sub_w, stride = w * bpp, sub_stride = ti->sub_w * bpp;
        const unsigned skip = (ti->sub_h - h) * sub_stride;
        unsigned sx, y;
        for (sx = 0; sx < w_in_sub; ++sx) {
            const uint8_t *s = src + sx * sub_stride;
            for (y = 0; y < h; ++y) {
                memcpy(dest, s, sub_stride);
                s += stride;
                dest += sub_stride;
            }
            dest += skip;
        }
    } else if (size > 4) {
        const unsigned stride = w * bpp, sub_stride = ti->sub_w * bpp;
        const unsigned skip = ti->sub_w <= 4 ? sub_stride * ti->sub_h : 0, rem = ti->sub_h - 1;
        unsigned y;
        for (y = 0; y < h; ++y) {
            memcpy(dest, src, stride);
            src += stride;
            dest += sub_stride;
            if ((y & rem) == rem)
                dest += skip;
        }
    } else {
        const unsigned sub_stride = ti->sub_w * bpp;
        unsigned y;
        dest += size <= 2 ? ti->tiny[size - 1] : 0;
        for (y = 0; y < h; ++y) {
            memcpy(dest, src, bpp * w);
            src += w * bpp;
            dest += sub_stride;
        }
    }
}

/* One level of a texture whose first level is at base (VRAM through the frame buffer window): its texels row by row
 * (blocks for DXT), pw x ph texels (the level's own size; a power of two each) (savageUploadTexLevel) */
void savage_tex_upload(volatile uint8_t *base, int kind, unsigned w0, unsigned h0, int level, const void *texels)
{
    unsigned bpp, pw = w0, ph = h0, w, h, k;
    const tile_info *ti = info_of(kind, &bpp);
    uint8_t *dest;
    const uint8_t *data = (const uint8_t *)texels;
    for (k = 0; k < (unsigned)level; k++)
        pw = pw > 1 ? pw / 2 : 1, ph = ph > 1 ? ph / 2 : 1;
    dest = (uint8_t *)(base + savage_tex_level_offset(kind, w0, h0, level));
    if (dxt(kind))
        w = (pw + 3) / 4, h = (ph + 3) / 4;
    else
        w = pw, h = ph;
    if (pw >= 8 && ph >= 8) {
        if (w >= ti->width && h >= ti->height) {
            const unsigned wt = w / ti->width, ht = h / ti->height;
            unsigned x, y;
            for (y = 0; y < ht; ++y)
                for (x = 0; x < wt; ++x) {
                    upload_tile(ti, ti->w_in_sub, ti->h_in_sub, bpp,
                                data + (y * ti->height * w + x * ti->width) * bpp, w * bpp, dest);
                    dest += 2048;
                }
        } else if (w >= ti->width) {
            const unsigned wt = w / ti->width, tstride = ti->width * bpp * h;
            unsigned x;
            for (x = 0; x < wt; ++x) {
                upload_tile(ti, ti->w_in_sub, h / ti->sub_h, bpp, data + x * ti->width * bpp, w * bpp, dest);
                dest += tstride;
            }
        } else
            upload_tile(ti, w / ti->sub_w, h / ti->sub_h, bpp, data, w * bpp, dest);
    } else {
        unsigned minw, minh, hrep, vrep, x, y;
        minw = minh = dxt(kind) ? 1u : 4u;
        if (w > minw || h > minh)
            minw = ti->sub_w, minh = ti->sub_h;
        hrep = w >= minw ? 1 : minw / w;
        vrep = h >= minh ? 1 : minh / h;
        for (y = 0; y < vrep; ++y) {
            unsigned off = y * ti->sub_w * h * bpp;
            for (x = 0; x < hrep; ++x) {
                upload_tiny(ti, pw, ph, w, h, bpp, data, dest + off);
                off += w * bpp;
            }
        }
    }
}
