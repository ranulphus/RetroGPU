/* engine2d.c - the SiS 6326's 2D engine (docs/sis.md, SI1), with the ViRGE layer's calls' meaning
 * (s3/virge.h's engine2d part) so the device and the tests treat both alike: a target in the low 4 MB, a clip
 * (inclusive-exclusive) applied here exactly before anything is sent (the engine's own clip needs SR27's logical
 * width, and its inside/outside bit is read two ways by the sources), fills, copies (overlapping, in all four
 * directions), copies from another surface, images and colour expansion.
 *
 * Every command is a byte rectangle: addresses of a first byte, pitches and widths in bytes; the engine takes the
 * pixel size from the mode. Forms from xf86-video-sis 0.12.0's old-series code (sis_accel.c, MIT):
 *   - fills: the background colour as the source, both ROPs a source copy (SiSSolid);
 *   - copies: from video memory; going left from the row's last byte, going up from the last row (SiSCopy);
 *   - colour expansion: the enhanced form, its one-bit rows in video memory (the CTSCE code's flags: the foreground
 *     colour as the source under a copy ROP for set bits, the background colour as the pattern under a pattern
 *     copy, or the destination kept, for clear bits), the leftmost pixel in bit 7, each row starting on a qword
 *     (sis_mono_row_bytes: X.Org's dword padding misdraws on the P3's card);
 *   - images: the CPU writes the rows into the layer's staging area, then a blit from there.
 * The CPU-driven source (command 0 source 11) is not used: its data port is not documented. At 24 bits (packed) the
 * data sheet lists source/destination and pattern/destination blits and colour expansion for the engine (its
 * "16M-color" list), and X.Org's old-series code fills and copies there as at 8 and 16: the same commands, three
 * bytes a pixel (SISTWOD 24 and SATTACH 24 check them on the card).
 *
 * The staging area is written a row at a time from the caller's pixels or bits (each row padded to its 8-byte
 * multiple with zeros), the same dwords in the same order as a band built in memory first, and with no 64 KB buffer:
 * GLOS's module (rg/sis_dev.h's attach) has no room for one, and DOS-GL's and Glide's no use. */
#include "sis/sis6326.h"
#include "sis/regs_sis6326.h"
#include "mga/sys.h"
#include <string.h>

#define MAXW_BYTES 4096                 /* (the width register's 12 bits) */

static uint32_t t_off;
static int t_pitch, t_bb = 1;
static int c_x0, c_y0, c_x1 = 4096, c_y1 = 4096;
static uint8_t mono_row[MAXW_BYTES / 8];    /* one mono row realigned (at most 4096 pixels: 512 bytes) */
int sis_mono_pad = 8;

/* A mono row's bytes in the staging area: padded to sis_mono_pad (8: the P3's SISTWOD, 2026-12-11, drew rows wrong
 * from their 28th byte on whenever a row started 4 bytes past a qword boundary, at 8 and 16 bits; qword-aligned rows,
 * 190 of 374 pixels at 15 bits, were right. X.Org's CTSCE padded to dwords: its "drawing errors sometimes") */
int sis_mono_row_bytes(int w)
{
    const int pad = sis_mono_pad >= 4 && !(sis_mono_pad & (sis_mono_pad - 1)) ? sis_mono_pad : 8;
    return ((w + 7) / 8 + pad - 1) & ~(pad - 1);
}

static uint32_t pixel(uint32_t v) { return t_bb == 1 ? v & 0xFFu : t_bb == 2 ? v & 0xFFFFu : v & 0xFFFFFFu; }
static uint32_t at(uint32_t off, int pitch, int x, int y) { return off + (uint32_t)y * (uint32_t)pitch + (uint32_t)x * (uint32_t)t_bb; }

void sis_set_target(uint32_t off, int pitch_bytes, int bpp)
{
    t_off = off, t_pitch = pitch_bytes, t_bb = bpp == 8 ? 1 : bpp == 24 ? 3 : 2;
    c_x0 = c_y0 = 0, c_x1 = c_y1 = 4096;
}

void sis_set_clip(int x0, int y0, int x1, int y1)
{
    c_x0 = x0 < 0 ? 0 : x0, c_y0 = y0 < 0 ? 0 : y0;
    c_x1 = x1 > 4096 ? 4096 : x1, c_y1 = y1 > 4096 ? 4096 : y1;
}

/* The rectangle trimmed to the clip; dx, dy: how far its first pixel moved (for sources) */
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

/* The engine idle before the CPU writes the staging area again (a command may still read it) */
static int staging_free(void) { return sis_sync(SIS_WAIT_US) == 0; }

/* One row of n bytes from p to the staging area at d, as dwords, padded with zeros to rb bytes (a multiple of 8);
 * the dword after it returned */
static volatile uint32_t *row_to_staging(volatile uint32_t *d, const uint8_t *p, int n, int rb)
{
    uint32_t v;
    int i;
    for (i = 0; i + 4 <= n; i += 4) {
        memcpy(&v, p + i, 4);
        *d++ = v;
    }
    if (i < n) {                                /* (the row's last bytes, the rest of the dword zeros) */
        v = 0;
        memcpy(&v, p + i, (size_t)(n - i));
        *d++ = v;
        i += 4;
    }
    for (; i < rb; i += 4)
        *d++ = 0;
    return d;
}

/* The last dword written to the staging area read back, so the chip's write buffer has drained before the engine
 * reads the rows */
static void staging_done(volatile uint32_t *end) { (void)end[-1]; }

void sis_fill(int x, int y, int w, int h, uint32_t value)
{
    sis_2d_regs r;
    int dx, dy, c;
    const int maxw = MAXW_BYTES / t_bb;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    memset(&r, 0, sizeof r);
    r.spitch = r.dpitch = (uint16_t)t_pitch;
    r.fg = r.bg = pixel(value);
    r.fgrop = r.bgrop = SIS_ROP_S;
    r.cmd = SIS_CMD_BLT | SIS_CMD_SRC_BG | SIS_CMD_XINC | SIS_CMD_YINC;
    r.h = (uint16_t)h;
    for (c = 0; c < w; c += maxw) {
        const int pw = w - c < maxw ? w - c : maxw;
        r.dst = at(t_off, t_pitch, x + c, y);
        r.wbytes = (uint16_t)(pw * t_bb);
        if (sis_2d_issue(&r) < 0)
            return;
    }
}

/* One rectangle copied, its direction given: from the last row going up, from the row's last byte (or its last
 * pixel's first, SIS_Q_XNEG_PIXEL) going left */
static int blt(uint32_t src_off, int src_pitch, int sx, int sy, int dx, int dy, int w, int h, int xneg, int yneg)
{
    sis_2d_regs r;
    const uint32_t last = xneg && !(sis_2d_quirks & SIS_Q_XNEG_PIXEL) ? (uint32_t)t_bb - 1u : 0u;
    memset(&r, 0, sizeof r);
    if (yneg)
        sy += h - 1, dy += h - 1;
    if (xneg)
        sx += w - 1, dx += w - 1;
    r.src = at(src_off, src_pitch, sx, sy) + last;
    r.dst = at(t_off, t_pitch, dx, dy) + last;
    r.spitch = (uint16_t)src_pitch, r.dpitch = (uint16_t)t_pitch;
    r.wbytes = (uint16_t)(w * t_bb), r.h = (uint16_t)h;
    r.fgrop = r.bgrop = SIS_ROP_S;
    r.cmd = (uint16_t)(SIS_CMD_BLT | SIS_CMD_SRC_VIDEO | (xneg ? 0u : SIS_CMD_XINC) | (yneg ? 0u : SIS_CMD_YINC));
    return sis_2d_issue(&r);
}

/* A copy from a surface to the target, the two possibly the same and overlapping: the direction chosen so the
 * source is read before it is written (the ViRGE's and EXA's rule), in pieces of the width register's 4096 bytes
 * taken in that direction's order */
static void copy(uint32_t src_off, int src_pitch, int sx, int sy, int dx, int dy, int w, int h)
{
    const int same = src_off == t_off && src_pitch == t_pitch, maxw = MAXW_BYTES / t_bb;
    int ox = dx, oy = dy, mx, my, xneg, yneg, c;
    if (w <= 0 || h <= 0 || sx < 0 || sy < 0 || !trim(&dx, &dy, &w, &h, &mx, &my))
        return;
    sx += dx - ox, sy += dy - oy;
    xneg = same && sx < dx;
    yneg = same && sy < dy;
    for (c = 0; c < w; c += maxw) {
        const int pw = w - c < maxw ? w - c : maxw, px = xneg ? w - c - pw : c;
        if (blt(src_off, src_pitch, sx + px, sy, dx + px, dy, pw, h, xneg, yneg) < 0)
            return;
    }
}

void sis_copy(int sx, int sy, int dx, int dy, int w, int h)
{
    copy(t_off, t_pitch, sx, sy, dx, dy, w, h);
}

void sis_copy_from(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h)
{
    copy(src_off, src_pitch_bytes, sx, sy, dx, dy, w, h);
}

/* One-bit pixels: each band of rows realigned to its first pixel in bit 7 and padded (sis_mono_row_bytes) in the
 * staging area, then expanded by one enhanced colour expansion (or one a row: SIS_Q_MONO_ROWS). At 24 bits the
 * engine expands a bit a byte, not a pixel (XFree86 3.3.6: "the enhanced color expansion is not supported by the
 * engine in 16M-color graphic mode"; the P3's SISTWOD 24 monocases, 2026-12-18: each byte of a pixel took its own bit,
 * its own byte of the foreground or background colour), so there each pixel's bit goes in three times. */
static void mono_piece(int x, int y, int w, int h, const uint8_t *bits, int stride, int bx, int by, uint32_t fg,
                       uint32_t bg, unsigned flags)
{
    sis_2d_regs r;
    const int tri = t_bb == 3;                  /* (24 bits: each pixel's bit three times, sis_mono's note) */
    const int rb = sis_mono_row_bytes(tri ? 3 * w : w), per = SIS_STAGING_BYTES / rb;
    volatile uint32_t *const stage = (volatile uint32_t *)sis_card(SIS_STAGING_OFF);
    volatile uint32_t *d;
    int j, i, b;
    if (!stage)
        return;
    memset(&r, 0, sizeof r);
    r.fg = pixel(fg), r.fgrop = SIS_ROP_S;
    r.bg = pixel(bg), r.bgrop = (flags & SIS_MONO_TRANSPARENT) ? SIS_ROP_D : SIS_ROP_P;
    r.cmd = SIS_CMD_COLEXP | SIS_CMD_ECE | SIS_CMD_SRC_FG | SIS_CMD_PAT_BG | SIS_CMD_XINC | SIS_CMD_YINC;
    r.spitch = (uint16_t)rb, r.dpitch = (uint16_t)t_pitch;
    r.wbytes = (uint16_t)(w * t_bb);
    for (j = 0; j < h;) {
        const int rows = h - j < per ? h - j : per;
        if (!staging_free())
            return;
        d = stage;
        for (i = 0; i < rows; i++) {
            const uint8_t *src = bits + (long)(by + j + i) * stride;
            uint8_t *o = mono_row;
            memset(o, 0, (size_t)rb);
            if ((bx & 7) == 0 && !tri) {
                memcpy(o, src + bx / 8, (size_t)((w + 7) / 8));
                if (w & 7)                      /* (bits past the row's end clear) */
                    o[(w - 1) >> 3] &= (uint8_t)(0xFF00 >> (w & 7));
            } else if (!tri) {
                for (b = 0; b < w; b++)
                    if (src[(bx + b) >> 3] & (0x80 >> ((bx + b) & 7)))
                        o[b >> 3] |= (uint8_t)(0x80 >> (b & 7));
            } else
                for (b = 0; b < w; b++)
                    if (src[(bx + b) >> 3] & (0x80 >> ((bx + b) & 7))) {
                        const int k = 3 * b;
                        o[k >> 3] |= (uint8_t)(0x80 >> (k & 7));
                        o[(k + 1) >> 3] |= (uint8_t)(0x80 >> ((k + 1) & 7));
                        o[(k + 2) >> 3] |= (uint8_t)(0x80 >> ((k + 2) & 7));
                    }
            d = row_to_staging(d, o, rb, rb);
        }
        staging_done(d);
        if (sis_2d_quirks & SIS_Q_MONO_ROWS) {
            r.h = 1;
            for (i = 0; i < rows; i++) {
                r.src = SIS_STAGING_OFF + (uint32_t)(i * rb);
                r.dst = at(t_off, t_pitch, x, y + j + i);
                if (sis_2d_issue(&r) < 0)
                    return;
            }
        } else {
            r.src = SIS_STAGING_OFF, r.dst = at(t_off, t_pitch, x, y + j), r.h = (uint16_t)rows;
            if (sis_2d_issue(&r) < 0)
                return;
        }
        j += rows;
    }
}

void sis_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, unsigned flags)
{
    const int maxw = MAXW_BYTES / t_bb;
    int dx, dy, c;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    for (c = 0; c < w; c += maxw)
        mono_piece(x + c, y, w - c < maxw ? w - c : maxw, h, bits, stride, dx + c, dy, fg, bg, flags);
}

/* Pixels from the CPU in the target's format: bands of rows in the staging area (each row padded to 8 bytes), each
 * band blitted from there */
static void image_piece(int x, int y, int w, int h, const uint8_t *px, int stride)
{
    const int rb = (w * t_bb + 7) & ~7, per = SIS_STAGING_BYTES / rb;
    volatile uint32_t *const stage = (volatile uint32_t *)sis_card(SIS_STAGING_OFF);
    volatile uint32_t *d;
    int j, i;
    if (!stage)
        return;
    for (j = 0; j < h;) {
        const int rows = h - j < per ? h - j : per;
        if (!staging_free())
            return;
        d = stage;
        for (i = 0; i < rows; i++)
            d = row_to_staging(d, px + (long)(j + i) * stride, w * t_bb, rb);
        staging_done(d);
        {
            sis_2d_regs r;
            memset(&r, 0, sizeof r);
            r.src = SIS_STAGING_OFF, r.dst = at(t_off, t_pitch, x, y + j);
            r.spitch = (uint16_t)rb, r.dpitch = (uint16_t)t_pitch;
            r.wbytes = (uint16_t)(w * t_bb), r.h = (uint16_t)rows;
            r.fgrop = r.bgrop = SIS_ROP_S;
            r.cmd = SIS_CMD_BLT | SIS_CMD_SRC_VIDEO | SIS_CMD_XINC | SIS_CMD_YINC;
            if (sis_2d_issue(&r) < 0)
                return;
        }
        j += rows;
    }
}

void sis_image(int x, int y, int w, int h, const void *px, int stride)
{
    const int maxw = MAXW_BYTES / t_bb;
    int dx, dy, c;
    const uint8_t *p = (const uint8_t *)px;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    p += (long)dy * stride + (long)dx * t_bb;
    for (c = 0; c < w; c += maxw)
        image_piece(x + c, y, w - c < maxw ? w - c : maxw, h, p + (long)c * t_bb, stride);
}
