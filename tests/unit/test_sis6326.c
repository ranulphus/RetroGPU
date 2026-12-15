/* test_sis6326.c - the SiS 6326 layer's 2D (hal/src/sis6326/engine2d.c, queue.c) and cursor image (cursor.c)
 * against a model of the 2D engine as the sources describe it (docs/sis6326.md, SI1): byte rectangles from a first
 * byte, widths and heights written less one, X decreasing from the row's last byte, Y decreasing from the last row,
 * fills from the background colour, copies from video memory, enhanced colour expansion from one-bit rows in video
 * memory (set bits the foreground colour, clear bits the background colour or the destination kept). The model
 * also checks the layer's discipline: no engine register written while the engine reads busy, no dword write to
 * the queue status or the command word, nothing drawn into the layer's own area, no command left half-written.
 *
 * Random fills, copies (all four directions, overlapping), copies between surfaces, mono and images on three
 * surfaces of different pitches, at one and two bytes a pixel, each compared byte for byte with the software model
 * (tests/hal/sw2d.c) as SISTWOD does on the card. This checks the layer against the sources' reading of the chip,
 * not the chip: SISTWOD does that. */
#include "unit.h"
#include "sw2d.h"
#include "sis6326/sis6326.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include <stdint.h>
#include <stdlib.h>

#define VRAM_BYTES (8u << 20)

sis_chip sis;
static uint8_t *vram, *shadow;
static uint8_t regs[0x10000];
static uint8_t sr[64];
static int bb;                          /* the model's bytes a pixel (the engine takes it from the mode) */
static int busy_reads;                  /* reads of 82AA that still say busy after a command */
static int written_since_cmd;           /* engine registers written since the last command word */
static uint32_t now_us;
static int bad_writes;

uint32_t sys_time_us(void) { return now_us += 7; }
uint8_t sis_sr_read(uint8_t i) { return sr[i & 63]; }
void sis_sr_write(uint8_t i, uint8_t v) { sr[i & 63] = v; }

static uint32_t r32(uint32_t off) { uint32_t v; memcpy(&v, regs + off, 4); return v; }
static uint16_t r16(uint32_t off) { uint16_t v; memcpy(&v, regs + off, 2); return v; }

static void put(uint32_t a, uint8_t v)
{
    if (a >= SIS_STAGING_OFF) {         /* (the layer's own area, or past the low 4 MB) */
        bad_writes++;
        return;
    }
    vram[a] = v;
}

static void execute(uint16_t cmd)
{
    const uint32_t src = r32(SIS_2D_SRC) & 0x3FFFFFu, dst = r32(SIS_2D_DST) & 0x3FFFFFu;
    const int spitch = r16(SIS_2D_PITCH) & 0xFFF, dpitch = r16(SIS_2D_PITCH + 2) & 0xFFF;
    const int wb = (r16(SIS_2D_WH) & 0xFFF) + 1, h = (r16(SIS_2D_WH + 2) & 0xFFF) + 1;
    const uint32_t fg = r32(SIS_2D_FG) & 0xFFFFFFu, bg = r32(SIS_2D_BG) & 0xFFFFFFu;
    const uint8_t fgrop = regs[SIS_2D_FG + 3], bgrop = regs[SIS_2D_BG + 3];
    const int type = (cmd >> 8) & 3, xinc = !!(cmd & SIS_CMD_XINC), yinc = !!(cmd & SIS_CMD_YINC);
    const int srcsel = cmd & 3, patsel = (cmd >> 2) & 3;
    int i, j, p, k;
    CHECK(!(cmd & (SIS_CMD_CLIP_ON | SIS_CMD_CLIP_D7)));
    CHECK_EQ(written_since_cmd, 6);     /* (every general register written for each command) */
    written_since_cmd = 0;
    if (type == 0 && srcsel == SIS_CMD_SRC_VIDEO) {
        CHECK(fgrop == SIS_ROP_S && bgrop == SIS_ROP_S);
        for (j = 0; j < h; j++)
            for (i = 0; i < wb; i++) {
                const long s = (long)src + (yinc ? j : -j) * spitch + (xinc ? i : -i);
                const long d = (long)dst + (yinc ? j : -j) * dpitch + (xinc ? i : -i);
                CHECK(s >= 0 && d >= 0);
                if (s >= 0 && d >= 0)
                    put((uint32_t)d, vram[s]);
            }
    } else if (type == 0 && (srcsel == SIS_CMD_SRC_BG || srcsel == SIS_CMD_SRC_FG)) {
        const uint32_t c = srcsel == SIS_CMD_SRC_BG ? bg : fg;
        CHECK(fgrop == SIS_ROP_S && bgrop == SIS_ROP_S && xinc && yinc && wb % bb == 0);
        for (j = 0; j < h; j++)
            for (i = 0; i < wb; i++)
                put(dst + (uint32_t)(j * dpitch + i), (uint8_t)(c >> (8 * (i % bb))));
    } else if (type == 2 && (cmd & SIS_CMD_ECE)) {
        CHECK(srcsel == SIS_CMD_SRC_FG && patsel == 0 && xinc && yinc && fgrop == SIS_ROP_S);
        CHECK(bgrop == SIS_ROP_P || bgrop == SIS_ROP_D);
        CHECK(wb % bb == 0 && src >= SIS_STAGING_OFF && spitch % 4 == 0);
        CHECK(src % 8 == 0 && spitch % 8 == 0);     /* (each row on a qword: the P3's card misdraws others) */
        for (j = 0; j < h; j++)
            for (p = 0; p < wb / bb; p++) {
                const int on = (vram[src + (uint32_t)(j * spitch + p / 8)] & (0x80 >> (p & 7))) != 0;
                const uint32_t d = dst + (uint32_t)(j * dpitch + p * bb);
                if (on || bgrop == SIS_ROP_P)
                    for (k = 0; k < bb; k++)
                        put(d + (uint32_t)k, (uint8_t)((on ? fg : bg) >> (8 * k)));
            }
    } else
        CHECK(0);
    busy_reads = 3;
}

uint32_t sis_rd32(uint32_t off)
{
    if (off == SIS_2D_QSTATUS)
        return (uint32_t)r16(off) | (uint32_t)(busy_reads ? SIS_CMD_BUSY : 0) << 16;
    return r32(off);
}

uint16_t sis_rd16(uint32_t off)
{
    if (off == SIS_2D_CMD) {
        if (busy_reads > 0) {
            busy_reads--;
            return SIS_CMD_BUSY;
        }
        return SIS_CMD_QEMPTY;
    }
    return r16(off);
}

void sis_wr32(uint32_t off, uint32_t v)
{
    CHECK(off != SIS_2D_QSTATUS && off != SIS_2D_CMD);
    CHECK(!busy_reads);                 /* (serial: never written while the engine says busy) */
    if (off >= SIS_2D_SRC && off < SIS_2D_QSTATUS)
        written_since_cmd++;
    memcpy(regs + off, &v, 4);
}

void sis_wr16(uint32_t off, uint16_t v)
{
    CHECK(!busy_reads);
    memcpy(regs + off, &v, 2);
    if (off == SIS_2D_CMD)
        execute(v);
}

/* ---- the cases, as SISTWOD's */

#define SW 640
#define SH 480

typedef struct {
    uint32_t off;
    int w, h, pitch_b;
    sw_surf s;
} surface;

static surface scr, s1, s2;
static uint32_t used;
static unsigned seed = 1;

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}
static int rint_(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }
static uint32_t rpix(void) { return ((rnd(65536) << 16) ^ rnd(65536)) & (bb == 2 ? 0xFFFFu : 0xFFu); }

static void target(surface *t, int cx0, int cy0, int cx1, int cy1)
{
    sis_set_target(t->off, t->pitch_b, bb * 8);
    sis_set_clip(cx0, cy0, cx1, cy1);
    t->s.cx0 = cx0, t->s.cy0 = cy0, t->s.cx1 = cx1, t->s.cy1 = cy1;
}

static void random_clip(surface *t)
{
    if (rnd(3) == 0)
        target(t, 0, 0, t->w, t->h);
    else {
        int x0 = rint_(0, t->w - 2), y0 = rint_(0, t->h - 2);
        target(t, x0, y0, rint_(x0 + 1, t->w), rint_(y0 + 1, t->h));
    }
}

static void place(surface *t, uint32_t off, int w, int h, int pitch_px)
{
    t->off = off, t->w = w, t->h = h, t->pitch_b = pitch_px * bb;
    t->s.mem = shadow + off, t->s.pitch_px = pitch_px, t->s.bpp = bb * 8;
}

static int same(const char *what)
{
    uint32_t i;
    for (i = 0; i < used; i++)
        if (vram[i] != shadow[i]) {
            fprintf(stderr, "%s at %d bytes a pixel: byte %lu is %02x, want %02x\n", what, bb, (unsigned long)i,
                    vram[i], shadow[i]);
            memcpy(shadow, vram, used);
            return 0;
        }
    return 1;
}

static void do_fill(surface *t)
{
    int x = rint_(-20, t->w), y = rint_(-20, t->h), w = rint_(1, 200), h = rint_(1, 150);
    uint32_t v = rpix();
    sis_fill(x, y, w, h, v);
    sw_fill(&t->s, x, y, w, h, v);
}

static void do_copy(surface *t)
{
    int w = rint_(1, t->w / 2), h = rint_(1, t->h / 2), sx = rint_(0, t->w - w), sy = rint_(0, t->h - h), dx, dy;
    if (rnd(2))
        dx = sx + rint_(-w / 2, w / 2), dy = sy + rint_(-h / 2, h / 2);
    else
        dx = rint_(-10, t->w - 1), dy = rint_(-10, t->h - 1);
    sis_copy(sx, sy, dx, dy, w, h);
    sw_copy(&t->s, dx, dy, &t->s, sx, sy, w, h);
}

static void do_copy_from(surface *t, surface *f)
{
    int w = rint_(1, f->w), h = rint_(1, f->h), sx = rint_(0, f->w - w), sy = rint_(0, f->h - h);
    int dx = rint_(-10, t->w - 1), dy = rint_(-10, t->h - 1);
    sis_copy_from(f->off, f->pitch_b, sx, sy, dx, dy, w, h);
    sw_copy(&t->s, dx, dy, &f->s, sx, sy, w, h);
}

static uint8_t bits[64 * 1024];

static void do_mono(surface *t, int w, int h)
{
    static const int widths[] = { 1, 7, 8, 9, 16, 31, 32, 33, 63, 64, 65, 100, 200 };
    unsigned flags = rnd(2) ? SIS_MONO_TRANSPARENT : 0;
    uint32_t fg = rpix(), bg = rpix();
    int stride, x, y, i;
    if (!w)
        w = widths[rnd(sizeof widths / sizeof widths[0])], h = rint_(1, 40);
    stride = (w + 7) / 8 + (int)rnd(3);
    for (i = 0; i < stride * h; i++)
        bits[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    sis_mono(x, y, w, h, bits, stride, fg, bg, flags);
    sw_mono(&t->s, x, y, w, h, bits, stride, fg, bg, flags & SIS_MONO_TRANSPARENT);
}

static void do_image(surface *t, int w, int h)
{
    uint8_t *px;
    int x, y, i;
    if (!w)
        w = rint_(1, 150), h = rint_(1, 60);
    px = malloc((size_t)(w * h * bb));
    for (i = 0; i < w * h * bb; i++)
        px[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    sis_image(x, y, w, h, px, w * bb);
    sw_image(&t->s, x, y, w, h, px, w * bb);
    free(px);
}

static void depth(int b, unsigned quirks)
{
    surface *ts[3] = { &scr, &s1, &s2 };
    int i, k;
    uint32_t off;
    bb = b;
    sis_2d_quirks = quirks;
    place(&scr, 0, SW, SH, SW);
    off = (uint32_t)(SW * bb * SH);
    place(&s1, off, 300, 200, 328);
    place(&s2, (off + 328u * (uint32_t)bb * 200 + 7) & ~7u, 500, 120, 520);
    used = off + 400u * 1024u;
    memset(vram, 0, used);
    memset(shadow, 0, used);

    for (i = 0; i < 60; i++) {
        random_clip(ts[i % 3]);
        do_fill(ts[i % 3]);
    }
    CHECK(same("fill"));
    for (i = 0; i < 60; i++) {
        random_clip(ts[i % 3]);
        do_copy(ts[i % 3]);
    }
    target(&scr, 0, 0, SW, SH);                 /* the whole screen a line up, a line down, a column each way */
    sis_copy(0, 1, 0, 0, SW, SH - 1), sw_copy(&scr.s, 0, 0, &scr.s, 0, 1, SW, SH - 1);
    sis_copy(0, 0, 0, 1, SW, SH - 1), sw_copy(&scr.s, 0, 1, &scr.s, 0, 0, SW, SH - 1);
    sis_copy(1, 0, 0, 0, SW - 1, SH), sw_copy(&scr.s, 0, 0, &scr.s, 1, 0, SW - 1, SH);
    sis_copy(0, 0, 1, 0, SW - 1, SH), sw_copy(&scr.s, 1, 0, &scr.s, 0, 0, SW - 1, SH);
    CHECK(same("copy"));
    for (i = 0; i < 40; i++) {
        random_clip(ts[i % 3]);
        do_copy_from(ts[i % 3], ts[(i + 1 + (int)rnd(2)) % 3]);
    }
    CHECK(same("copy-from"));
    for (i = 0; i < 60; i++) {
        random_clip(ts[i % 3]);
        do_mono(ts[i % 3], 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_mono(&scr, 600, 300);                    /* (more rows than one staging band) */
    CHECK(same("mono"));
    for (i = 0; i < 40; i++) {
        random_clip(ts[i % 3]);
        do_image(ts[i % 3], 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_image(&scr, SW, 200);
    CHECK(same("image"));
    for (i = 0; i < 400; i++) {
        surface *t = ts[rnd(3)];
        random_clip(t);
        k = (int)rnd(5);
        if (k == 0) do_fill(t);
        else if (k == 1) do_copy(t);
        else if (k == 2) do_copy_from(t, ts[rnd(3)]);
        else if (k == 3) do_mono(t, 0, 0);
        else do_image(t, 0, 0);
    }
    CHECK(same("mixed"));
    CHECK_EQ(bad_writes, 0);
    CHECK_EQ(sis_sync(SIS_WAIT_US), 0);
    CHECK_EQ(sis_dead, 0);
}

/* The cursor's bytes: four pixels a byte, the leftmost in bits 7:6, AND high, XOR low; SR38 and SR1E's pattern */
static void cursor_bytes(void)
{
    uint8_t am[512], xm[512];
    memset(am, 0, sizeof am);
    memset(xm, 0, sizeof xm);
    am[0] = 0x80;                               /* pixel 0: see-through */
    xm[0] = 0x40;                               /* pixel 1: colour 1 */
    am[0] |= 0x20, xm[0] |= 0x20;               /* pixel 2: inverted */
    am[8 * 63 + 7] = 0x01, xm[8 * 63 + 7] = 0x01;   /* the last pixel: inverted */
    sr[SIS_SR_MISC7] = 0x05, sr[SIS_SR_CURSOR_YHI] = 0x0B;
    CHECK_EQ(sis_cursor_load(SIS_CURSOR_OFF, am, xm), 0);
    CHECK_EQ(vram[SIS_CURSOR_OFF], 0x9C);       /* 10 01 11 00 */
    CHECK_EQ(vram[SIS_CURSOR_OFF + 1], 0x00);
    CHECK_EQ(vram[SIS_CURSOR_OFF + 1023], 0x03);
    CHECK_EQ(sr[SIS_SR_MISC7], 0xF5);           /* bits 21:18 = F, the low nibble kept */
    CHECK_EQ(sr[SIS_SR_CURSOR_YHI], 0xF3);      /* pattern F, the side pattern off, y bits kept */
    CHECK_EQ(sis_cursor_load(0x3FF800u, am, xm), 0);
    CHECK_EQ(sr[SIS_SR_CURSOR_YHI] >> 4, 0xE);
    CHECK(sis_cursor_load(0x200000u, am, xm) < 0);   /* (bits 17:14 clear: not a place the chip can take) */
    CHECK(sis_cursor_load(0x3FFC10u, am, xm) < 0);
    sis_cursor_move(-5, -70);
    CHECK_EQ(sr[SIS_SR_CURSOR_XPRESET], 5);
    CHECK_EQ(sr[SIS_SR_CURSOR_YPRESET], 63);
    sis_cursor_move(0x345, 0x2AB);
    CHECK_EQ(sr[SIS_SR_CURSOR_X], 0x45);
    CHECK_EQ(sr[SIS_SR_CURSOR_XHI] & 7, 3);
    CHECK_EQ(sr[SIS_SR_CURSOR_Y], 0xAB);
    CHECK_EQ(sr[SIS_SR_CURSOR_YHI], 0xE2);
    sis_cursor_colours(0xFF8040u, 0x00FC04u);
    CHECK_EQ(sr[0x14], 0x3F);
    CHECK_EQ(sr[0x15], 0x20);
    CHECK_EQ(sr[0x16], 0x10);
    CHECK_EQ(sr[0x17], 0x00);
    CHECK_EQ(sr[0x18], 0x3F);
    CHECK_EQ(sr[0x19], 0x01);
}

/* The queue's set-up: SR2C = 126 (4 MB - 64 KB in 32 KB units), SR3C all 2D, SR3D D7 clear on rev 0B, SR27 D7 */
static void queue_setup(void)
{
    sr[SIS_SR_TQ_SPLIT] = 0x03, sr[SIS_SR_TQ_SIZE] = 0xA2, sr[SIS_SR_ENGINE] = 0x35;
    sis.revision = 0x0B;
    CHECK_EQ(sis_tq(1), 0);
    CHECK_EQ(sr[SIS_SR_TQ_BASE], 126);
    CHECK_EQ(sr[SIS_SR_TQ_SPLIT], 0x00);
    CHECK_EQ(sr[SIS_SR_TQ_SIZE], 0x22);
    CHECK_EQ(sr[SIS_SR_ENGINE], 0xF5);
    CHECK_EQ(sis.tq, 1);
    CHECK_EQ(sis_tq(0), 0);
    CHECK_EQ(sr[SIS_SR_ENGINE], 0x75);
}

int unit_main(void)
{
    vram = calloc(1, VRAM_BYTES);
    shadow = calloc(1, 4u << 20);
    if (!vram || !shadow)
        return 1;
    sis.fb = vram, sis.mmio = regs;
    sis.mode_bpp = 16;                          /* (the layer waits on and drives the engine only after a mode set) */
    sis.vram_bytes = sis.fb_bytes = VRAM_BYTES;
    queue_setup();
    depth(1, 0);
    depth(2, 0);
    depth(2, SIS_Q_MONO_ROWS);
    cursor_bytes();
    free(vram);
    free(shadow);
    return 0;
}
