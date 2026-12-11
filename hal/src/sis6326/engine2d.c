/* engine2d.c - the SiS 6326's 2D engine (docs/sis6326.md, SI1), with the ViRGE layer's calls' meaning
 * (virge/virge.h's engine2d part) so the device and the tests treat both alike: a target in the low 4 MB, a clip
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
 * The CPU-driven source (command 0 source 11) is not used: its data port is not documented. */
#include "sis6326/sis6326.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include <string.h>

#define MAXW_BYTES 4096                 /* (the width register's 12 bits) */

static uint32_t t_off;
static int t_pitch, t_bb = 1;
static int c_x0, c_y0, c_x1 = 4096, c_y1 = 4096;
static uint8_t band[SIS_STAGING_BYTES];     /* a band of rows built here, then written to the staging area */
int sis_mono_pad = 8;

/* A mono row's bytes in the staging area: padded to sis_mono_pad (8: the P3's SISTWOD, 2026-12-11, drew rows wrong
 * from their 28th byte on whenever a row started 4 bytes past a qword boundary, at 8 and 16 bits; qword-aligned rows,
 * 190 of 374 pixels at 15 bits, were right. X.Org's CTSCE padded to dwords: its "drawing errors sometimes") */
int sis_mono_row_bytes(int w)
{
    const int pad = sis_mono_pad >= 4 && !(sis_mono_pad & (sis_mono_pad - 1)) ? sis_mono_pad : 8;
    return ((w + 7) / 8 + pad - 1) & ~(pad - 1);
}

static uint32_t pixel(uint32_t v) { return t_bb == 1 ? v & 0xFFu : v & 0xFFFFu; }
static uint32_t at(uint32_t off, int pitch, int x, int y) { return off + (uint32_t)y * (uint32_t)pitch + (uint32_t)x * (uint32_t)t_bb; }

void sis_set_target(uint32_t off, int pitch_bytes, int bpp)
{
    t_off = off, t_pitch = pitch_bytes, t_bb = bpp == 8 ? 1 : 2;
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

/* n bytes (a multiple of 4) to the staging area at off, as dwords, then one read back so the chip's write buffer
 * has drained before the engine reads them */
static void to_staging(uint32_t off, const uint8_t *p, uint32_t n)
{
    volatile uint32_t *d = (volatile uint32_t *)(sis.fb + SIS_STAGING_OFF + off);
    uint32_t i, v;
    for (i = 0; i < n / 4; i++) {
        memcpy(&v, p + i * 4, 4);
        d[i] = v;
    }
    if (n)
        (void)d[n / 4 - 1];
}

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
 * staging area,
 * then expanded by one enhanced colour expansion (or one a row: SIS_Q_MONO_ROWS) */
static void mono_piece(int x, int y, int w, int h, const uint8_t *bits, int stride, int bx, int by, uint32_t fg,
                       uint32_t bg, unsigned flags)
{
    sis_2d_regs r;
    const int rb = sis_mono_row_bytes(w), per = SIS_STAGING_BYTES / rb;
    int j, i, b;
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
        memset(band, 0, (size_t)rows * (size_t)rb);
        for (i = 0; i < rows; i++) {
            const uint8_t *src = bits + (long)(by + j + i) * stride;
            uint8_t *o = band + i * rb;
            if ((bx & 7) == 0) {
                memcpy(o, src + bx / 8, (size_t)((w + 7) / 8));
                if (w & 7)                      /* (bits past the row's end clear) */
                    o[(w - 1) >> 3] &= (uint8_t)(0xFF00 >> (w & 7));
            } else
                for (b = 0; b < w; b++)
                    if (src[(bx + b) >> 3] & (0x80 >> ((bx + b) & 7)))
                        o[b >> 3] |= (uint8_t)(0x80 >> (b & 7));
        }
        to_staging(0, band, (uint32_t)(rows * rb));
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
    int j, i;
    for (j = 0; j < h;) {
        const int rows = h - j < per ? h - j : per;
        if (!staging_free())
            return;
        for (i = 0; i < rows; i++) {
            uint8_t *o = band + i * rb;
            memcpy(o, px + (long)(j + i) * stride, (size_t)(w * t_bb));
            memset(o + w * t_bb, 0, (size_t)(rb - w * t_bb));
        }
        to_staging(0, band, (uint32_t)(rows * rb));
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
