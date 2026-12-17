/* engine2d.c - the Permedia 2's 2D drawing (docs/3dlabs.md, PM1): no 2D engine of its own, so every operation is
 * a rectangle through the one pipeline (TI's Programmer's Reference: the rectangle primitive, IncreaseX/IncreaseY
 * for overlapping copies), with the ViRGE layer's meaning (s3/virge.h) so the device and the tests treat the
 * cards alike. Sequences from X.Org's xf86-video-glint 1.2.9 (pm2_accel.c: Permedia2InitializeEngine, the block
 * fill, the packed copy with PackedDataLimits and its relative offset, the bitmap's two passes with InvertBitMask
 * and a new mask each scanline; MIT/X11) and NetBSD's pm2fb (BSD), with TI's two cautions kept: FBBlockColor not
 * loaded straight after a block fill's Render (a WaitForCompletion first when the colour changes), and a
 * WaitForCompletion after reads are enabled, before a copy's Render. Every colour goes raw: DitherMode (the Color
 * Format unit) and AlphaBlendMode stay off, an 8-bit value repeated in each byte and a 16-bit in both halves.
 *
 * Addresses: every buffer is base + y x W + x in pixels, W one of TI's table's widths (FBReadMode's PP0-PP2), the
 * base FBWindowBase; a copy's source FBSourceOffset pixels away (source - destination, 24 bits, X.Org's Permedia 1
 * and GLINT TX/MX paths). A source of another width goes a row at a time (TI: such bitmaps copy as scanlines). The
 * clip trims everything on the host: the chip gets no negative coordinates and no scissor.
 *
 * 24 bits a pixel (packed, three bytes; TI's TVP4020 addition, FBReadPixel 4: "all pixel operations are available at
 * this size except block fills", which only a colour of three equal bytes, a grey, may use - TI PRM F5.8, 5.10.2):
 * fills by block writes for greys, else a flat colour; copies a pixel at a time (X.Org's at 24 bits; no packed ones);
 * images and mono as at the other depths, the value's low three bytes. */
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "mga/sys.h"
#include <string.h>

static uint32_t t_base, t_pp;           /* the target: its first pixel (pixels), its width's PP fields */
static int t_pitch_px = 640, t_bpp = 8, t_bpb = 1, t_shift = 2;    /* (shift: log2 of pixels in 32 bits) */
static int c_x0, c_y0, c_x1 = 2047, c_y1 = 2047;
static int fill_flat, copy_plain, image_srcdata;
static uint32_t block_colour;
static int block_known;

void pm2_fill_flat(int on) { fill_flat = on; }
void pm2_copy_packed(int on) { copy_plain = !on; }
void pm2_image_source_data(int on) { image_srcdata = on; }

static uint32_t xy(int x, int y) { return ((uint32_t)y & 0xFFFu) << 16 | ((uint32_t)x & 0xFFFu); }

static uint32_t rep(uint32_t v)
{
    return t_bpp == 8 ? (v & 0xFFu) * 0x01010101u : t_bpp == 16 ? (v & 0xFFFFu) * 0x00010001u
                      : t_bpp == 24 ? v & 0xFFFFFFu : v;
}

/* FBReadPixel's pixel size (TI: 0 8 bits, 1 16, 2 32, 4 24) */
static uint32_t read_pixel(int bpp) { return bpp == 8 ? 0u : bpp == 16 ? 1u : bpp == 24 ? 4u : 2u; }

/* n words into one register, as the FIFO has room (every wait bounded): 0, or -1. Each run's room reserved through
   pm2_fifo_wait, which remembers the room it read (fifo.c, c189cd9): a stream that read InFIFOSpace itself and wrote
   the FIFO full left that figure stale, and the next writes went into a full FIFO and were lost (PATTACH on bench E,
   2026-12-17: mono's second pass at 15 and 16 bits, ErrorFlags bit 0). With the input DMA on, the buffer's room. */
#define STREAM_RUN 16u                    /* (write_pairs' run: the room reserved a run at a time) */
static int stream(uint32_t reg, const uint32_t *d, long n)
{
    while (n > 0) {
        uint32_t k = n < (long)STREAM_RUN ? (uint32_t)n : STREAM_RUN;
        if (pm2_fifo_wait(k) < 0)
            return -1;
        n -= (long)k;
        while (k--)
            pm2_wr(reg, *d++);
    }
    return 0;
}

static void write_pairs(const uint32_t (*p)[2], int n)
{
    int i, j, k;
    for (i = 0; i < n; i += k) {
        k = n - i < 16 ? n - i : 16;
        if (pm2_fifo_wait((unsigned)k) < 0)
            return;
        for (j = 0; j < k; j++)
            pm2_wr(p[i + j][0], p[i + j][1]);
    }
}

/* X.Org's Permedia2InitializeEngine, the registers TI's table lists for the Permedia 2 (not GLINT's RouterMode,
   AntialiasMode or AlphaTestMode), with the localbuffer's writes off and NetBSD's ScreenSize (the screen scissor
   is off anyway), for buffers whose width's PP fields are pp at bpp (8, 16, 24 or 32) */
void pm2_engine_state(uint32_t pp, int bpp)
{
    uint32_t r[48][2];
    int n = 0;
#define R(reg, v) (r[n][0] = (reg), r[n][1] = (v), n++)
    R(PM2_SCISSOR_MODE, 0);
    R(PM2_FB_WRITE_MODE, 1);
    R(PM2_DX_SUB, 0);
    R(PM2_WINDOW, PM2_WINDOW_NO_LB_UPDATE);
    R(PM2_DITHER_MODE, 0);
    R(PM2_ALPHA_BLEND_MODE, 0);
    R(PM2_COLOR_DDA_MODE, 0);
    R(PM2_TEXTURE_COLOR_MODE, 0);
    R(PM2_TEXTURE_ADDR_MODE, 0);
    R(PM2_TEXTURE_READ_MODE, 0);
    R(PM2_LB_READ_MODE, pp);
    R(PM2_TEXEL_LUT_MODE, 0);
    R(PM2_YUV_MODE, 0);
    R(PM2_DEPTH_MODE, 0);
    R(PM2_FOG_MODE, 0);
    R(PM2_STENCIL_MODE, 0);
    R(PM2_AREA_STIPPLE_MODE, 0);
    R(PM2_LOGICAL_OP_MODE, 0);
    R(PM2_STATISTIC_MODE, 0);
    R(PM2_FILTER_MODE, PM2_FILTER_PASS_SYNC);
    R(PM2_FB_HARD_WRITE_MASK, 0xFFFFFFFFu);
    R(PM2_FB_SOFT_WRITE_MASK, 0xFFFFFFFFu);
    R(PM2_RASTERIZER_MODE, 0);
    R(PM2_DEPTH, 0);
    R(PM2_FB_SOURCE_OFFSET, 0);
    R(PM2_FB_PIXEL_OFFSET, 0);
    R(PM2_LB_SOURCE_OFFSET, 0);
    R(PM2_WINDOW_ORIGIN, 0);
    R(PM2_FB_WINDOW_BASE, 0);
    R(PM2_FB_SOURCE_BASE, 0);
    R(PM2_LB_WINDOW_BASE, 0);
    R(PM2_LB_WRITE_MODE, 0);
    R(PM2_SCREEN_SIZE, 0x0FFF0FFFu);
    R(PM2_FB_READ_PIXEL, read_pixel(bpp));
    R(PM2_TEXTURE_MAP_FORMAT, pp | (bpp == 16 ? 1u << 19 : bpp >= 24 ? 2u << 19 : 0u));   /* (X.Org's at 24: 2) */
    R(PM2_FB_READ_MODE, pp);
    R(PM2_RECTANGLE_SIZE, 0);
    R(PM2_RECTANGLE_ORIGIN, 0);
    R(PM2_DX_DOM, 0);
    R(PM2_DY, 1u << 16);
    R(PM2_START_X_DOM, 0);
    R(PM2_START_X_SUB, 0);
    R(PM2_START_Y, 0);
    R(PM2_COUNT, 0);
#undef R
    write_pairs((const uint32_t (*)[2])r, n);
    block_known = 0;
}

int pm2_engine_init_at(uint32_t off, int pitch_bytes, int bpp)
{
    uint32_t pp;
    const int bpb = bpp / 8;
    if ((bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) || pitch_bytes <= 0 || pitch_bytes % bpb
        || (int)pm2_width_pp((unsigned)(pitch_bytes / bpb), &pp) != pitch_bytes / bpb)
        return -1;
    pm2_engine_state(pp, bpp);
    if (pm2_set_target(off, pitch_bytes, bpp) < 0 || pm2_sync(1000000u) < 0)
        return -1;
    (void)pm2_error_flags(1);
    return 0;
}

int pm2_set_target(uint32_t off, int pitch_bytes, int bpp)
{
    uint32_t pp;
    int bpb = bpp / 8, px;
    if ((bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) || (off & 7u) || off % (uint32_t)bpb || pitch_bytes <= 0
        || pitch_bytes % bpb)
        return -1;
    px = pitch_bytes / bpb;
    if ((int)pm2_width_pp((unsigned)px, &pp) != px || pm2_fifo_wait(3) < 0)
        return -1;
    t_base = off / (uint32_t)bpb, t_pp = pp, t_pitch_px = px;
    t_bpp = bpp, t_bpb = bpb, t_shift = bpp == 8 ? 2 : bpp == 16 ? 1 : 0;
    pm2_wr(PM2_FB_WINDOW_BASE, t_base);
    pm2_wr(PM2_FB_READ_PIXEL, read_pixel(bpp));
    pm2_wr(PM2_FB_READ_MODE, pp);
    c_x0 = c_y0 = 0, c_x1 = c_y1 = 2047;
    return 0;
}

void pm2_set_clip(int x0, int y0, int x1, int y1)
{
    c_x0 = x0 < 0 ? 0 : x0, c_y0 = y0 < 0 ? 0 : y0;
    c_x1 = x1 > 2047 ? 2047 : x1, c_y1 = y1 > 2047 ? 2047 : y1;
}

/* The rectangle trimmed to the clip; dx, dy: how far its first pixel moved */
static int trim(int *x, int *y, int *w, int *h, int *dx, int *dy)
{
    int x0 = *x, y0 = *y, x1 = *x + *w, y1 = *y + *h;
    if (x0 < c_x0) x0 = c_x0;
    if (y0 < c_y0) y0 = c_y0;
    if (x1 > c_x1) x1 = c_x1;
    if (y1 > c_y1) y1 = c_y1;
    if (x0 >= x1 || y0 >= y1)
        return 0;
    *dx = x0 - *x, *dy = y0 - *y;
    *x = x0, *y = y0, *w = x1 - x0, *h = y1 - y0;
    return 1;
}

void pm2_fill(int x, int y, int w, int h, uint32_t value)
{
    uint32_t c = rep(value);
    int dx, dy, flat = fill_flat;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    if (t_bpp == 24) {                  /* (block writes only for a grey, its byte in each of FBBlockColor's) */
        if ((c & 0xFFu) * 0x010101u == c)
            c = (c & 0xFFu) * 0x01010101u;
        else
            flat = 1;
    }
    if (!flat) {                        /* (SGRAM's block writes: 32 pixels at a time, partial blocks the chip's) */
        if (pm2_fifo_wait(6) < 0)
            return;
        pm2_wr(PM2_FB_READ_MODE, t_pp);
        if (!block_known || c != block_colour) {
            pm2_wr(PM2_WAIT_FOR_COMPLETION, 0);
            pm2_wr(PM2_FB_BLOCK_COLOR, c);
            block_colour = c, block_known = 1;
        }
        pm2_wr(PM2_RECTANGLE_ORIGIN, xy(x, y));
        pm2_wr(PM2_RECTANGLE_SIZE, xy(w, h));
        pm2_wr(PM2_RENDER, PM2_RENDER_RECTANGLE | PM2_RENDER_INC_X | PM2_RENDER_INC_Y | PM2_RENDER_FAST_FILL);
    } else {                            /* (a flat colour through the pipeline) */
        if (pm2_fifo_wait(7) < 0)
            return;
        pm2_wr(PM2_FB_READ_MODE, t_pp);
        pm2_wr(PM2_COLOR_DDA_MODE, 1);
        pm2_wr(PM2_CONSTANT_COLOR, c);
        pm2_wr(PM2_RECTANGLE_ORIGIN, xy(x, y));
        pm2_wr(PM2_RECTANGLE_SIZE, xy(w, h));
        pm2_wr(PM2_RENDER, PM2_RENDER_RECTANGLE | PM2_RENDER_INC_X | PM2_RENDER_INC_Y);
        pm2_wr(PM2_COLOR_DDA_MODE, 0);
    }
}

/* The source's pixel (sx, sy) less the target's (dx, dy), in pixels */
static int32_t src_offset(uint32_t sbase, int spitch, int sx, int sy, int dx, int dy)
{
    return (int32_t)(sbase + (uint32_t)(sy * spitch + sx)) - (int32_t)(t_base + (uint32_t)(dy * t_pitch_px + dx));
}

/* A copy from (sbase, spitch) to the target, the two possibly the same and overlapping: the scan's direction so the
   source is read before it is written. Packed (X's Permedia2SubsequentScreenToScreenCopy): the rectangle in 32-bit
   words from the destination's word, (w + 7) >> shift of them, PackedDataLimits clipping to the pixels, its
   relative offset the two starts' misalignment, the source the destination's word's distance away. */
static void copy_core(uint32_t sbase, int spitch, int sx, int sy, int dx, int dy, int w, int h)
{
    const int same = sbase == t_base && spitch == t_pitch_px, a = (1 << t_shift) - 1;
    const int packed = !copy_plain && t_bpp <= 16 && (int32_t)(sbase - t_base) % (a + 1) == 0
                       && spitch % (a + 1) == 0;
    const int one = spitch == t_pitch_px;       /* (one rectangle; else one a row) */
    uint32_t dir = PM2_RENDER_INC_X | PM2_RENDER_INC_Y;
    int ox = dx, oy = dy, tx, ty, j;
    if (w <= 0 || h <= 0 || !trim(&dx, &dy, &w, &h, &tx, &ty))
        return;
    sx += dx - ox, sy += dy - oy;
    if (same && sx < dx)
        dir &= ~PM2_RENDER_INC_X;
    if (same && sy < dy)
        dir &= ~PM2_RENDER_INC_Y;
    if (pm2_fifo_wait(4) < 0)
        return;
    pm2_wr(PM2_COLOR_DDA_MODE, 0);
    pm2_wr(PM2_FB_READ_MODE, t_pp | PM2_FBRM_READ_SOURCE | (packed ? PM2_FBRM_PACKED : 0u));
    pm2_wr(PM2_WAIT_FOR_COMPLETION, 0);
    if (packed) {
        const int align = (dx & a) - (sx & a);
        pm2_wr(PM2_PACKED_DATA_LIMITS, ((uint32_t)align & 7u) << 29 | ((uint32_t)dx & 0xFFFu) << 16
                                       | ((uint32_t)(dx + w) & 0xFFFu));
    }
    for (j = 0; j < h; j += one ? h : 1) {
        const int rows = one ? h : 1;
        const int32_t off = packed ? src_offset(sbase, spitch, sx & ~a, sy + j, dx & ~a, dy + j)
                                   : src_offset(sbase, spitch, sx, sy + j, dx, dy + j);
        if (pm2_fifo_wait(4) < 0)
            return;
        pm2_wr(PM2_FB_SOURCE_OFFSET, (uint32_t)off & 0xFFFFFFu);
        if (packed) {
            pm2_wr(PM2_RECTANGLE_ORIGIN, xy(dx >> t_shift, dy + j));
            pm2_wr(PM2_RECTANGLE_SIZE, xy((w + 7) >> t_shift, rows));
        } else {
            pm2_wr(PM2_RECTANGLE_ORIGIN, xy(dx, dy + j));
            pm2_wr(PM2_RECTANGLE_SIZE, xy(w, rows));
        }
        pm2_wr(PM2_RENDER, PM2_RENDER_RECTANGLE | dir);
    }
}

void pm2_copy(int sx, int sy, int dx, int dy, int w, int h)
{
    copy_core(t_base, t_pitch_px, sx, sy, dx, dy, w, h);
}

int pm2_copy_from(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h)
{
    if ((src_off & 7u) || src_off % (uint32_t)t_bpb || src_pitch_bytes <= 0 || src_pitch_bytes % t_bpb)
        return -1;
    copy_core(src_off / (uint32_t)t_bpb, src_pitch_bytes / t_bpb, sx, sy, dx, dy, w, h);
    return 0;
}

static uint32_t *words;
static long words_n;

static uint32_t *words_for(long n)
{
    if (n > words_n) {
        if (words)
            sys_free(words);
        words = (uint32_t *)sys_alloc((uint32_t)n * 4u);
        words_n = words ? n : 0;
    }
    return words;
}

/* One-bit pixels (X's Permedia2WriteBitmap, its path with logic ops): the foreground through the mask, then (opaque)
   the background through it inverted, a flat colour each; the mask a new word each scanline (RasterizerMode bit 9),
   X's order in a word: bit 0 the leftmost pixel. The rows repacked here, from the clip's first pixel. */
void pm2_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, unsigned flags)
{
    uint32_t *m;
    int dx, dy, nw, r, i, pass;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    nw = (w + 31) / 32;
    if (!(m = words_for((long)nw * h)))
        return;
    memset(m, 0, (size_t)nw * (size_t)h * 4u);
    for (r = 0; r < h; r++) {
        const uint8_t *src = bits + (long)(dy + r) * stride;
        for (i = 0; i < w; i++)
            if (src[(dx + i) >> 3] & (0x80 >> ((dx + i) & 7)))
                m[r * nw + (i >> 5)] |= 1u << (i & 31);
    }
    for (pass = 0; pass < ((flags & PM2_MONO_TRANSPARENT) ? 1 : 2); pass++) {
        if (pm2_fifo_wait(7) < 0)
            return;
        pm2_wr(PM2_FB_READ_MODE, t_pp);
        pm2_wr(PM2_COLOR_DDA_MODE, 1);
        pm2_wr(PM2_CONSTANT_COLOR, rep(pass ? bg : fg));
        pm2_wr(PM2_RASTERIZER_MODE, PM2_RM_MASK_EACH_LINE | (pass ? PM2_RM_INVERT_MASK : 0u));
        pm2_wr(PM2_RECTANGLE_ORIGIN, xy(x, y));
        pm2_wr(PM2_RECTANGLE_SIZE, xy(w, h));
        pm2_wr(PM2_RENDER, PM2_RENDER_RECTANGLE | PM2_RENDER_INC_X | PM2_RENDER_INC_Y | PM2_RENDER_SYNC_ON_MASK);
        if (stream(PM2_BITMASK_PATTERN, m, (long)nw * h) < 0)
            return;
    }
    if (pm2_fifo_wait(2) < 0)
        return;
    pm2_wr(PM2_RASTERIZER_MODE, 0);
    pm2_wr(PM2_COLOR_DDA_MODE, 0);
}

/* Pixels from the CPU, a fragment each (SyncOnHostData): raw into the Color register with the Color DDA and the
   Color Format unit off (TI's raw download), or X.Org's FBSourceData; each value repeated across its word */
void pm2_image(int x, int y, int w, int h, const void *px, int stride)
{
    const uint32_t reg = image_srcdata ? PM2_FB_SOURCE_DATA : PM2_COLOR;
    uint32_t *row;
    int dx, dy, r, i;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    if (!(row = words_for(w)))
        return;
    if (pm2_fifo_wait(7) < 0)
        return;
    pm2_wr(PM2_COLOR_DDA_MODE, 0);
    pm2_wr(PM2_FB_READ_MODE, t_pp);
    pm2_wr(PM2_RASTERIZER_MODE, 0);
    pm2_wr(PM2_RECTANGLE_ORIGIN, xy(x, y));
    pm2_wr(PM2_RECTANGLE_SIZE, xy(w, h));
    pm2_wr(PM2_RENDER, PM2_RENDER_RECTANGLE | PM2_RENDER_INC_X | PM2_RENDER_INC_Y | PM2_RENDER_SYNC_ON_HOST);
    for (r = 0; r < h; r++) {
        const uint8_t *src = (const uint8_t *)px + (long)(dy + r) * stride + (long)dx * t_bpb;
        for (i = 0; i < w; i++)
            row[i] = rep(t_bpp == 8 ? src[i] : t_bpp == 16 ? (uint32_t)(src[2 * i] | src[2 * i + 1] << 8)
                         : t_bpp == 24 ? (uint32_t)src[3 * i] | (uint32_t)src[3 * i + 1] << 8
                                         | (uint32_t)src[3 * i + 2] << 16
                                       : (uint32_t)src[4 * i] | (uint32_t)src[4 * i + 1] << 8
                                         | (uint32_t)src[4 * i + 2] << 16 | (uint32_t)src[4 * i + 3] << 24);
        if (stream(reg, row, w) < 0)
            return;
    }
}
