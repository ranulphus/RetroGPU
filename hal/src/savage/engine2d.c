/* engine2d.c - the S3 Savage4's 2D drawing through the BCI (the Savage4 plan's S4-2), with the ViRGE layer's calls'
 * meaning (virge/virge.h's engine2d part) so the device and the tests treat both alike: a target in VRAM, a clip
 * (inclusive-exclusive) trimming everything drawn, fills, copies (overlapping), copies from another surface,
 * colour expansion from the CPU and images from the CPU. Each is a RECT command with bitmap descriptors (X's EXA
 * and XAA forms, savage_exa.c and savage_xaa.c, MIT): the destination's descriptor after the command (DEST_PBD_NEW),
 * or both descriptors loaded by SET_REGISTER first for copies (EXA's way: "_NEW" twice has an order the sources
 * don't settle). Data from the CPU go in bands of rows under the BCI's largest command (2560 entries), each band its
 * own command, so no write ever waits on the bus. The clip is applied here, exactly, before anything is sent. */
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <string.h>

#define RECT_XP     0x01000000u
#define RECT_YP     0x02000000u
#define SEND_COLOR  0x00008000u
#define CLIP_LR     0x00004000u
#define DEST_PBD    0x00000800u
#define DEST_PBD_NEW 0x00000C00u
#define SRC_TRANSP  0x00000200u
#define SRC_SOLID   0x00000000u
#define SRC_COLOR   0x00000040u     /* host colour data */
#define SRC_MONO    0x00000060u     /* host mono data */
#define SRC_SBD_COLOR 0x00000100u
#define ROP_S       (0xCCu << 16)   /* GXcopy (the DRM's clears use it with SEND_COLOR too) */
#define REG_WMASK   0xD7u
#define REG_PBD     0xE2u
#define REG_SBD     0xE4u
#define BAND        2400            /* (words a command: under the BCI's 2560) */

static uint32_t t_off, t_tile;
static int t_pitch, t_bpp, t_bpb;
static int c_x0, c_y0, c_x1 = 4095, c_y1 = 4095;

static uint32_t xy(int x, int y) { return ((uint32_t)y << 16 | (uint32_t)x) & 0x0FFF0FFFu; }
/* (a tiled surface's stride is its width in pixels, whole tiles: STILE's) */
static uint32_t bd_hi(int pitch_bytes, int bpp, uint32_t tile)
{
    return SAVAGE_BD_STRIDE(pitch_bytes / (bpp / 8)) | SAVAGE_BD_BPP(bpp) | tile | SAVAGE_BD_BW_DISABLE;
}
static uint32_t pixel(uint32_t v) { return t_bpp == 8 ? v & 0xFFu : t_bpp == 16 ? v & 0xFFFFu : v; }

int savage_sync(uint32_t timeout_us) { return savage_bci_idle_wait(timeout_us); }
int savage_idle(void) { return savage_bci_idle_wait(2000u) == 0; }

void savage_set_target(uint32_t off, int pitch_bytes, int bpp) { savage_set_target_tiled(off, pitch_bytes, bpp, 0); }

/* A target in the chip's tiles (tiled != 0: the 3D engine's colour and depth buffers, S4-3's layout), its pitch
 * bytes a row of whole tiles' pixels */
void savage_set_target_tiled(uint32_t off, int pitch_bytes, int bpp, int tiled)
{
    uint32_t p[2];
    t_off = off, t_pitch = pitch_bytes, t_bpp = bpp, t_bpb = bpp / 8;
    t_tile = !tiled ? SAVAGE_BD_TILE_NONE : bpp == 32 ? SAVAGE_BD_TILE_32 : SAVAGE_BD_TILE_16;
    c_x0 = c_y0 = 0, c_x1 = c_y1 = 4095;
    p[0] = SAVAGE_BCI_SET_REG(REG_WMASK, 1), p[1] = 0xFFFFFFFFu;  /* (every plane written: X's planemask) */
    (void)savage_bci_out(p, 2);
}

/* The planes 2D writes (X's planemask: a fill or copy changes only the bits set; savage_set_target puts all back) */
void savage_set_planemask(uint32_t mask)
{
    uint32_t p[2];
    p[0] = SAVAGE_BCI_SET_REG(REG_WMASK, 1), p[1] = mask;
    (void)savage_bci_out(p, 2);
}

void savage_set_clip(int x0, int y0, int x1, int y1)
{
    c_x0 = x0, c_y0 = y0, c_x1 = x1, c_y1 = y1;
}

/* The rectangle trimmed to the clip; dx, dy: how far its first pixel moved (for sources from the CPU) */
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

void savage_fill(int x, int y, int w, int h, uint32_t value)
{
    uint32_t p[6];
    int dx, dy;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    p[0] = SAVAGE_BCI_RECT | RECT_XP | RECT_YP | DEST_PBD_NEW | SRC_SOLID | SEND_COLOR | ROP_S;
    p[1] = t_off, p[2] = bd_hi(t_pitch, t_bpp, t_tile);
    p[3] = pixel(value);
    p[4] = xy(x, y), p[5] = xy(w, h);
    (void)savage_bci_out(p, 6);
}

/* A copy from a surface (src_off, src_pitch) to the target, the two possibly the same and overlapping: the direction
 * chosen so the source is read before it is written (EXA's SavageCopy: going left or up, from the last pixel) */
static void copy(uint32_t src_off, int src_pitch, uint32_t src_tile, int sx, int sy, int dx, int dy, int w, int h)
{
    uint32_t p[10], cmd = SAVAGE_BCI_RECT | DEST_PBD | SRC_SBD_COLOR | ROP_S;
    int ox, oy, ddx, ddy;
    /* (trimmed by the clip on the destination; the source moves with it) */
    ox = dx, oy = dy;
    if (w <= 0 || h <= 0 || !trim(&dx, &dy, &w, &h, &ddx, &ddy))
        return;
    sx += dx - ox, sy += dy - oy;
    (void)ddx, (void)ddy;
    if (src_off != t_off || sx >= dx)
        cmd |= RECT_XP;
    if (src_off != t_off || sy >= dy)
        cmd |= RECT_YP;
    if (!(cmd & RECT_XP))
        sx += w - 1, dx += w - 1;
    if (!(cmd & RECT_YP))
        sy += h - 1, dy += h - 1;
    p[0] = SAVAGE_BCI_SET_REG(REG_SBD, 2), p[1] = src_off, p[2] = bd_hi(src_pitch, t_bpp, src_tile);
    p[3] = SAVAGE_BCI_SET_REG(REG_PBD, 2), p[4] = t_off, p[5] = bd_hi(t_pitch, t_bpp, t_tile);
    p[6] = cmd, p[7] = xy(sx, sy), p[8] = xy(dx, dy), p[9] = xy(w, h);
    (void)savage_bci_out(p, 10);
}

void savage_copy(int sx, int sy, int dx, int dy, int w, int h)
{
    copy(t_off, t_pitch, t_tile, sx, sy, dx, dy, w, h);
}

void savage_copy_from(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h)
{
    copy(src_off, src_pitch_bytes, SAVAGE_BD_TILE_NONE, sx, sy, dx, dy, w, h);
}

/* ... from a tiled source (the 3D engine's back buffer to a linear screen: the device's swap) */
void savage_copy_from_tiled(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h)
{
    copy(src_off, src_pitch_bytes, t_bpp == 32 ? SAVAGE_BD_TILE_32 : SAVAGE_BD_TILE_16, sx, sy, dx, dy, w, h);
}

/* One-bit pixels (X's SavageWriteBitmapCPUToScreenColorExpand): the command, the destination's descriptor, the
 * left-right clip, the colours; then for each row its place, its size (w x 1) and its bits, the leftmost in a byte's
 * bit 7 as given here, each row padded to whole dwords and aligned to x by this code */
void savage_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, unsigned flags)
{
    static uint32_t p[BAND + 16];
    int dx, dy, j, i, n, dw;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    dw = (w + 31) / 32;
    for (j = 0; j < h;) {
        const int rows = (BAND - 8) / (2 + dw) < h - j ? (BAND - 8) / (2 + dw) : h - j;
        n = 0;
        p[n++] = SAVAGE_BCI_RECT | RECT_XP | RECT_YP | SEND_COLOR | CLIP_LR | DEST_PBD_NEW | SRC_MONO | ROP_S |
                 ((flags & SAVAGE_MONO_TRANSPARENT) ? SRC_TRANSP : 0u);
        p[n++] = t_off, p[n++] = bd_hi(t_pitch, t_bpp, t_tile);
        p[n++] = xy(x, x + w - 1);              /* (left, right: BCI_CLIP_LR) */
        p[n++] = pixel(fg);
        if (!(flags & SAVAGE_MONO_TRANSPARENT))
            p[n++] = pixel(bg);
        for (i = 0; i < rows; i++, j++) {
            const uint8_t *src = bits + (long)(dy + j) * stride;
            uint8_t *o = (uint8_t *)(p + n + 2);
            int b;
            p[n] = xy(x, y + j), p[n + 1] = xy(w, 1);
            memset(o, 0, (size_t)dw * 4);
            if ((dx & 7) == 0)
                memcpy(o, src + dx / 8, (size_t)((w + 7) / 8));
            else
                for (b = 0; b < w; b++)
                    if (src[(dx + b) >> 3] & (0x80 >> ((dx + b) & 7)))
                        o[b >> 3] |= (uint8_t)(0x80 >> (b & 7));
            n += 2 + dw;
        }
        if (savage_bci_out(p, n) != 0)
            return;
    }
}

/* Pixels from the CPU in the target's format (EXA's upload): the command, the descriptor, the left-right clip (rows
 * go in whole dwords), the place, the size, then the rows, in bands */
void savage_image(int x, int y, int w, int h, const void *px, int stride)
{
    static uint32_t p[BAND + 16];
    int dx, dy, j, i, n, dw;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    dw = (w * t_bpb + 3) / 4;
    if (dw > BAND - 8)
        return;                                 /* (wider than a band: not for this layer's users) */
    for (j = 0; j < h;) {
        const int rows = (BAND - 8) / dw < h - j ? (BAND - 8) / dw : h - j;
        n = 0;
        p[n++] = SAVAGE_BCI_RECT | RECT_XP | RECT_YP | CLIP_LR | DEST_PBD_NEW | SRC_COLOR | ROP_S;
        p[n++] = t_off, p[n++] = bd_hi(t_pitch, t_bpp, t_tile);
        p[n++] = xy(x, x + w - 1);
        p[n++] = xy(x, y + j), p[n++] = xy(w, rows);
        for (i = 0; i < rows; i++) {
            const uint8_t *src = (const uint8_t *)px + (long)(dy + j + i) * stride + (long)dx * t_bpb;
            p[n + dw - 1] = 0;
            memcpy(p + n, src, (size_t)w * (size_t)t_bpb);
            n += dw;
        }
        j += rows;
        if (savage_bci_out(p, n) != 0)
            return;
    }
}
