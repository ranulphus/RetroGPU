/* vtwod.c - VTWOD: the ViRGE/DX layer's 2D drawing (docs/s3.md, V1),
 * as TWODTEST checks the Matrox HAL's: at each depth (8 and 16 bits) it
 * draws with each primitive on the screen and on two surfaces off it, of
 * other pitches, draws the same with the software model (tests/hal/sw2d.c)
 * in a copy of VRAM, and compares the two byte for byte.
 *
 * Then, at 16 bits, the hardware cursor and the display start, read from the
 * emulated monitor (86Box's unit tester).
 *
 *   VTWOD [8] [16] [24] [ops=N]
 *
 * HX-TEST lines: map, mode-BPP, fill-BPP, copy-BPP, copy-from-BPP, mono-BPP,
 * image-BPP, mixed-BPP, cursor, cursor-edge, start, start-high.
 *
 * Built again with VTWOD_ATTACH as VATTACH (docs/s3.md, "The attach"): the attach GLOS's s3 module makes
 * (rg_s3_attach, hal/src/rg/s3_attach.c) checked the same way. The mode set as GLOS sets one (the BIOS's, the linear
 * window opened, nothing else: new MMIO turned off again, which the attach must turn on itself), the screen attached
 * by its address, pitch and depth alone (the card's memory left to the attach's own measure), every drawing through
 * the rg_device it returns (target, clip, fill, copy, copy_from, image, mono, sync), surfaces' offsets counted from
 * the screen's first pixel; then detached, CR53 as it was before. At 15 bits too (GLOS's 555 desktops: the device's
 * bpp 15), and at 24 as VTWOD 24 (a 24-bit screen off the 16-bit mode's where the BIOS has no 24-bit mode: an
 * attach whose screen isn't at the card's memory's start). At each depth, after the drawing, the hardware cursor
 * through the hooks alone (attach_cursor_cases): its image in the card's memory where rg/s3_dev.h says the device keeps
 * it (the caller's offset unused), its registers as each hook leaves them; and where the attached screen is the one on
 * the monitor (Loop A's unit tester, not at 24 bits there), its picture as VTWOD's cursor cases read it, its colours
 * those of the same pixel values on the screen. The detach must hide it. No display start (the attach has none).
 *
 *   VATTACH [8] [15] [16] [24] [ops=N]       (none: all four)
 *
 * HX-TEST lines: map, refuse, then for each depth mode-BPP, attach-BPP, fill-BPP ... mixed-BPP, cursor-BPP,
 * cursor-picture-BPP and cursor-edge-BPP (the unit tester's), detach-BPP; after 8 bits cursor-room. */
#include "hx.h"
#include "sw2d.h"
#include "s3/virge.h"
#ifdef VTWOD_ATTACH
#include "rg/device.h"
#include "rg/s3_dev.h"
#include "s3/regs_virge.h"
#include "mga/sys.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SW 640
#define SH 480

typedef struct {
    const char *name;
    uint32_t off;               /* in VRAM, a multiple of 8 */
    int w, h, pitch_b;          /* the pitch in bytes, a multiple of 8 */
    sw_surf s;
} surface;

static uint8_t *shadow;         /* VRAM [0, used) as it should be */
static uint32_t used;
static int bpp, bpp_b;          /* the engine's and the model's depth (16 for 15-bit pixels) */
static int bits_px;             /* the pixels' (15, 16: a 555 or 565 screen; else bpp) */
static surface scr, s1, s2;
static unsigned seed = 1;
static int nops = 300;
static unsigned mono_n, mono_clear;     /* mono pictures drawn this depth, transparent ones among them */
static volatile uint8_t *vram;  /* the card's memory as the CPU reads it */

#ifdef VTWOD_ATTACH
static const rg_device *dev;
static uint32_t dev_base;       /* the attached screen's offset in VRAM: the device's offsets count from it */
static unsigned mono_skipped;   /* transparent ones left out (a device with RG_DEV_NO_MONO_TRANSPARENT) */

static rg_surface rg_of(const surface *t)
{
    rg_surface r;
    r.off = t->off - dev_base;
    r.pitch_bytes = t->pitch_b;
    r.bpp = bits_px;
    r.width = t->w;
    r.height = t->h;
    return r;
}
#endif

/* The drawing, through the layer (VTWOD) or the attached device's hooks alone (VATTACH). */
static void d_target(const surface *t, int cx0, int cy0, int cx1, int cy1)
{
#ifdef VTWOD_ATTACH
    rg_surface r = rg_of(t);
    dev->target(&r);
    dev->clip(cx0, cy0, cx1, cy1);
#else
    virge_set_target(t->off, t->pitch_b, bpp);
    virge_set_clip(cx0, cy0, cx1, cy1);
#endif
}

static int d_sync(uint32_t us)
{
#ifdef VTWOD_ATTACH
    (void)us;
    return dev->sync();
#else
    return virge_sync(us);
#endif
}

#ifdef VTWOD_ATTACH
#define D_FILL(x, y, w, h, v)            dev->fill(x, y, w, h, v)
#define D_COPY(sx, sy, dx, dy, w, h)     dev->copy(sx, sy, dx, dy, w, h)
#define D_IMAGE(x, y, w, h, px, stride)  dev->image(x, y, w, h, px, stride)
#else
#define D_FILL(x, y, w, h, v)            virge_fill(x, y, w, h, v)
#define D_COPY(sx, sy, dx, dy, w, h)     virge_copy(sx, sy, dx, dy, w, h)
#define D_IMAGE(x, y, w, h, px, stride)  virge_image(x, y, w, h, px, stride)
#endif

static void d_copy_from(const surface *from, int sx, int sy, int dx, int dy, int w, int h)
{
#ifdef VTWOD_ATTACH
    rg_surface r = rg_of(from);
    dev->copy_from(&r, sx, sy, dx, dy, w, h);
#else
    virge_copy_from(from->off, from->pitch_b, sx, sy, dx, dy, w, h);
#endif
}

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}

static int rint_(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }

static uint32_t rpix(void)
{
    uint32_t v = (rnd(65536) << 16) ^ rnd(65536);
    return bpp == 24 ? v & 0xFFFFFF : bits_px == 15 ? v & 0x7FFF : bpp == 16 ? v & 0xFFFF : v & 0xFF;
}

static void target(surface *t, int cx0, int cy0, int cx1, int cy1)
{
    d_target(t, cx0, cy0, cx1, cy1);
    t->s.cx0 = cx0, t->s.cy0 = cy0, t->s.cx1 = cx1, t->s.cy1 = cy1;
}

static void random_clip(surface *t)
{
    if (rnd(3) == 0) {
        target(t, 0, 0, t->w, t->h);
    } else {
        int x0 = rint_(0, t->w - 2), y0 = rint_(0, t->h - 2);
        target(t, x0, y0, rint_(x0 + 1, t->w), rint_(y0 + 1, t->h));
    }
}

static int differs(const surface *t, char *why)
{
    int y, x;
    for (y = 0; y < t->h; y++) {
        const uint8_t *a = (const uint8_t *)vram + t->off + (long)y * t->pitch_b, *b = shadow + t->off + (long)y * t->pitch_b;
        if (memcmp(a, b, (size_t)(t->w * bpp_b)) == 0)
            continue;
        for (x = 0; x < t->w && !memcmp(a + x * bpp_b, b + x * bpp_b, (size_t)bpp_b); x++)
            ;
        {
            sw_surf v = t->s;
            uint32_t want = sw_get(&v, x, y);
            v.mem = (uint8_t *)vram + t->off;
            sprintf(why, "%s at %d,%d: %0*lx, want %0*lx", t->name, x, y, bpp_b * 2, (unsigned long)sw_get(&v, x, y),
                    bpp_b * 2, (unsigned long)want);
        }
        return 1;
    }
    return 0;
}

static int check(const char *name)
{
    char why[160] = "";
    int bad;
    if (d_sync(2000000) < 0) {
        hx_test(name, 0, "the engine never went idle");
        return 0;
    }
    bad = differs(&scr, why) || differs(&s1, why) || differs(&s2, why);
    hx_test(name, !bad, "%s", bad ? why : "same");
    if (bad)                                    /* the next case starts from what the card has */
        memcpy(shadow, (const void *)vram, used);
    return !bad;
}

static void name_of(char *out, const char *what) { sprintf(out, "%s-%d", what, bits_px); }

static void do_fill(surface *t)
{
    int x = rint_(-20, t->w), y = rint_(-20, t->h), w = rint_(1, 200), h = rint_(1, 150);
    uint32_t v = rpix();
    D_FILL(x, y, w, h, v);
    sw_fill(&t->s, x, y, w, h, v);
}

static void do_copy(surface *t)
{
    int w = rint_(1, t->w / 2), h = rint_(1, t->h / 2);
    int sx = rint_(0, t->w - w), sy = rint_(0, t->h - h), dx, dy;
    if (rnd(2)) {
        dx = sx + rint_(-w / 2, w / 2), dy = sy + rint_(-h / 2, h / 2);
    } else {
        dx = rint_(-10, t->w - 1), dy = rint_(-10, t->h - 1);
    }
    D_COPY(sx, sy, dx, dy, w, h);
    sw_copy(&t->s, dx, dy, &t->s, sx, sy, w, h);
}

static void do_copy_from(surface *t, surface *from)
{
    int w = rint_(1, from->w), h = rint_(1, from->h);
    int sx = rint_(0, from->w - w), sy = rint_(0, from->h - h), dx = rint_(-10, t->w - 1), dy = rint_(-10, t->h - 1);
    d_copy_from(from, sx, sy, dx, dy, w, h);
    sw_copy(&t->s, dx, dy, &from->s, sx, sy, w, h);
}

static uint8_t bits[64 * 1024];

static void do_mono(surface *t, int w, int h)
{
    static const int widths[] = { 1, 7, 8, 9, 16, 31, 32, 33, 63, 64, 65, 100, 200 };
    int stride, x, y, i;
    unsigned flags = rnd(2) ? VIRGE_MONO_TRANSPARENT : 0;
    uint32_t fg = rpix(), bg = rpix();
    if (!w)
        w = widths[rnd(sizeof widths / sizeof widths[0])], h = rint_(1, 40);
    stride = (w + 7) / 8 + (int)rnd(3);
    for (i = 0; i < stride * h; i++)
        bits[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    mono_n++;
    mono_clear += flags != 0;
#ifdef VTWOD_ATTACH
    if (flags && (dev->flags & RG_DEV_NO_MONO_TRANSPARENT)) {
        mono_skipped++;                         /* (the caller's CPU draws these: not the device's to check) */
        return;
    }
    dev->mono(x, y, w, h, bits, stride, fg, bg, flags ? RG_MONO_TRANSPARENT : 0);
#else
    virge_mono(x, y, w, h, bits, stride, fg, bg, flags);
#endif
    sw_mono(&t->s, x, y, w, h, bits, stride, fg, bg, flags & VIRGE_MONO_TRANSPARENT);
}

static void do_image(surface *t, int w, int h)
{
    uint8_t *px;
    int x, y, i;
    if (!w)
        w = rint_(1, 150), h = rint_(1, 60);
    px = malloc((size_t)w * (size_t)h * (size_t)bpp_b);
    for (i = 0; i < w * h * bpp_b; i++)
        px[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    D_IMAGE(x, y, w, h, px, w * bpp_b);
    sw_image(&t->s, x, y, w, h, px, w * bpp_b);
    free(px);
}

static void depth_cases(void)
{
    char n[32];
    int i, k;
    surface *ts[3] = { &scr, &s1, &s2 };

    name_of(n, "fill");
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 3];
        random_clip(t);
        do_fill(t);
    }
    check(n);

    name_of(n, "copy");
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 3];
        random_clip(t);
        do_copy(t);
    }
    target(&scr, 0, 0, SW, SH);                 /* the whole screen a line up, a line down, a column each way */
    D_COPY(0, 1, 0, 0, SW, SH - 1);
    sw_copy(&scr.s, 0, 0, &scr.s, 0, 1, SW, SH - 1);
    D_COPY(0, 0, 0, 1, SW, SH - 1);
    sw_copy(&scr.s, 0, 1, &scr.s, 0, 0, SW, SH - 1);
    D_COPY(1, 0, 0, 0, SW - 1, SH);
    sw_copy(&scr.s, 0, 0, &scr.s, 1, 0, SW - 1, SH);
    D_COPY(0, 0, 1, 0, SW - 1, SH);
    sw_copy(&scr.s, 1, 0, &scr.s, 0, 0, SW - 1, SH);
    check(n);

    name_of(n, "copy-from");
    for (i = 0; i < 30; i++) {
        surface *t = ts[i % 3], *f = ts[(i + 1 + (int)rnd(2)) % 3];
        random_clip(t);
        do_copy_from(t, f);
    }
    check(n);

    name_of(n, "mono");
    mono_n = mono_clear = 0;
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 3];
        random_clip(t);
        do_mono(t, 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_mono(&scr, 600, 300);
    check(n);
    hx_stat("%s: %u pictures, %u transparent", n, mono_n, mono_clear);

    name_of(n, "image");
    for (i = 0; i < 30; i++) {
        surface *t = ts[i % 3];
        random_clip(t);
        do_image(t, 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_image(&scr, SW, 200);
    check(n);

    name_of(n, "mixed");
    mono_n = mono_clear = 0;
    for (i = 0; i < nops; i++) {
        surface *t = ts[rnd(3)];
        random_clip(t);
        k = (int)rnd(5);
        if (k == 0)
            do_fill(t);
        else if (k == 1)
            do_copy(t);
        else if (k == 2)
            do_copy_from(t, ts[rnd(3)]);
        else if (k == 3)
            do_mono(t, 0, 0);
        else
            do_image(t, 0, 0);
    }
    check(n);
    hx_stat("%s: %u mono pictures, %u transparent", n, mono_n, mono_clear);
}

/* ---- the cursor and the display start, from the emulated monitor */

static uint8_t *grab(int x, int y, int w, int h)
{
    uint8_t *p = malloc((size_t)w * (size_t)h * 4);
    uint16_t cw, ch;
    virge_vsync_wait(200000);
    virge_vsync_wait(200000);                   /* (a whole frame since the change) */
    if (!p || hx_ut_capture(&cw, &ch) < 0 || hx_ut_read(x, y, w, h, p) < 0) {
        free(p);
        return NULL;
    }
    return p;
}

static uint32_t at_(const uint8_t *p, int w, int x, int y)
{
    const uint8_t *q = p + ((long)y * w + x) * 4;
    return (uint32_t)q[2] << 16 | (uint32_t)q[1] << 8 | q[0];
}

static uint8_t and_mask[512], xor_mask[512];

static void cursor_row(const uint8_t *under, const uint8_t *seen, int w, int y, int x0, int cx, int iy, uint32_t c0,
                       uint32_t c1)
{
    char got[65], want[65];
    int ix;
    for (ix = 0; ix < 64; ix++) {
        int x = cx + ix - x0, a = (and_mask[iy * 8 + ix / 8] >> (7 - ix % 8)) & 1;
        int o = (xor_mask[iy * 8 + ix / 8] >> (7 - ix % 8)) & 1;
        uint32_t u = x >= 0 && x < w ? at_(under, w, x, y) : 0, g = x >= 0 && x < w ? at_(seen, w, x, y) : 0;
        want[ix] = !a ? (o ? '1' : '0') : o ? 'x' : '.';
        got[ix] = x < 0 || x >= w ? ' ' : g == c0 ? '0' : g == c1 ? '1' : g == u ? '.' : g == (u ^ 0xFFFFFF) ? 'x' : '?';
    }
    got[64] = want[64] = 0;
    hx_log("HX-STAT cursor row %d seen %s", iy, got);
    hx_log("HX-STAT cursor row %d want %s", iy, want);
}

static int cursor_differs(const uint8_t *under, const uint8_t *seen, int x0, int y0, int w, int h, int cx, int cy,
                          uint32_t c0, uint32_t c1, char *why)
{
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            int ix = x + x0 - cx, iy = y + y0 - cy;
            uint32_t want = at_(under, w, x, y), got = at_(seen, w, x, y);
            if (ix >= 0 && ix < 64 && iy >= 0 && iy < 64) {
                int a = (and_mask[iy * 8 + ix / 8] >> (7 - ix % 8)) & 1, o = (xor_mask[iy * 8 + ix / 8] >> (7 - ix % 8)) & 1;
                want = !a ? (o ? c1 : c0) : o ? want ^ 0xFFFFFF : want;
            }
            if (got != want) {
                sprintf(why, "at %d,%d (image %d,%d): %06lx, want %06lx", x + x0, y + y0, ix, iy, (unsigned long)got,
                        (unsigned long)want);
                if (iy >= 0 && iy < 64)
                    cursor_row(under, seen, w, y, x0, cx, iy, c0, c1);
                return 1;
            }
        }
    return 0;
}

/* The image: each of the four kinds (colour 0, colour 1, the screen, the screen inverted), in bands and specks */
static void cursor_pattern(void)
{
    int i;
    for (i = 0; i < 512; i++) {
        int y = i / 8, x8 = i % 8;
        and_mask[i] = (uint8_t)(y < 16 ? 0x00 : y < 32 ? 0xFF : (0xF0 >> (x8 & 1)) ^ (uint8_t)(y * 7));
        xor_mask[i] = (uint8_t)(y < 8 ? 0x00 : y < 16 ? 0xFF : y < 24 ? 0x00 : y < 32 ? 0xFF : (uint8_t)(x8 * 37 + y));
    }
}

#ifndef VTWOD_ATTACH
static void cursor_cases(void)
{
    /* Full or empty channels, which 16-bit pixels hold exactly (the cursor's
     * colours are pixel values on this chip); red and blue told apart. */
    const uint32_t c0 = 0x00FFFF, c1 = 0xFF00FF;
    uint32_t off = (virge.vram_bytes - VIRGE_CURSOR_BYTES) & ~1023u;
    uint8_t *under, *seen;
    char why[160] = "";
    int bad;

    cursor_pattern();
    if (virge_cursor_load(off, and_mask, xor_mask) != 0) {
        hx_test("cursor", 0, "no place for the image");
        return;
    }
    hx_stat("cursor at=%08lx", (unsigned long)off);
    virge_cursor_colours(c0, c1);
    virge_cursor_show(0);
    under = grab(80, 40, 96, 96);
    virge_cursor_move(100, 50);
    virge_cursor_show(1);
    seen = grab(80, 40, 96, 96);
    bad = !under || !seen || cursor_differs(under, seen, 80, 40, 96, 96, 100, 50, c0, c1, why);
    hx_test("cursor", !bad, "%s", !under || !seen ? "no capture" : bad ? why : "image, colours and place");
    free(under);
    free(seen);

    virge_cursor_show(0);                       /* partly off the top left corner */
    under = grab(0, 0, 64, 64);
    virge_cursor_move(-10, -20);
    virge_cursor_show(1);
    seen = grab(0, 0, 64, 64);
    bad = !under || !seen || cursor_differs(under, seen, 0, 0, 64, 64, -10, -20, c0, c1, why);
    hx_test("cursor-edge", !bad, "%s", !under || !seen ? "no capture" : bad ? why : "clipped at the top left");
    free(under);
    free(seen);
    virge_cursor_show(0);
}

static void start_case(const char *name, uint32_t at)
{
    uint8_t *before, *after;
    uint32_t row = (uint32_t)scr.pitch_b;
    int bad;
    virge_sync(2000000);
    before = grab(0, 100, SW, 64);              /* rows 100-163, which `at` holds a copy of */
    memcpy((uint8_t *)virge.fb + at, (const uint8_t *)virge.fb + 100 * row, 64 * row);
    virge_vsync_wait(200000);
    virge_set_start(at);
    after = grab(0, 0, SW, 64);
    bad = !before || !after || memcmp(before, after, (size_t)SW * 64 * 4) != 0;
    hx_test(name, !bad, "start=%08lx%s", (unsigned long)at, !before || !after ? " no capture" : bad ? " other pixels" : "");
    free(before);
    free(after);
    virge_vsync_wait(200000);
    virge_set_start(0);
}
#endif

static void place(surface *t, const char *name, uint32_t off, int w, int h, int pitch_px)
{
    t->name = name;
    t->off = off;
    t->w = w, t->h = h, t->pitch_b = pitch_px * bpp_b;
    t->s.mem = shadow + off;
    t->s.pitch_px = pitch_px;
    t->s.bpp = bpp;
}

#ifdef VTWOD_ATTACH
/* The card as the test found it (the attach finds its own: virge is the attach's from then on). */
static uint32_t card_bar0, card_vram;
static volatile uint8_t *card_fb;
static int cursor_shown;        /* the cursor cases left the cursor shown: the detach must hide it */

static void ports_unlock(void)
{
    virge_cr_write(VIRGE_CR_LOCK1, 0x48);
    virge_cr_write(VIRGE_CR_LOCK2, 0xA5);
}

/* The screen at scr attached as GLOS attaches its desktop: new MMIO off first (a BIOS's or GLOS's own mode set may
   leave it so), the card's memory left to the attach's own measure. 0, or -1 (the depth's cases not run). */
static int attach_screen(uint8_t *cr53_was)
{
    char n[32];
    rg_attach a;
    rg_caps c;
    rg_info inf;
    ports_unlock();
    *cr53_was = (uint8_t)(virge_cr_read(VIRGE_CR_MMIO) & ~0x08);
    virge_cr_write(VIRGE_CR_MMIO, *cr53_was);
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.phys = card_bar0 + scr.off;
    a.fb = (void *)(card_fb + scr.off);
    a.pitch_bytes = (uint32_t)scr.pitch_b;
    a.width = SW;
    a.height = SH;
    a.bpp = (uint32_t)bits_px;
    a.vram_bytes = 0;
    dev_base = scr.off;
    name_of(n, "attach");
    if (!(dev = rg_s3_attach(&a))) {
        hx_test(n, 0, "refused: %s", rg_s3_attach_why());
        return -1;
    }
    dev->caps(&c);
    dev->info(&inf);
    if (c.vram_bytes != card_vram || !dev->target || !dev->clip || !dev->fill || !dev->copy || !dev->copy_from ||
        !dev->image || !dev->mono || !dev->sync || !(virge_cr_read(VIRGE_CR_MMIO) & 0x08)) {
        hx_test(n, 0, "%s, %lu KB by CR36 (VBE: %lu), hooks %d%d%d%d%d%d%d%d, CR53 %02x", inf.chip_name,
                (unsigned long)(c.vram_bytes >> 10), (unsigned long)(card_vram >> 10), !!dev->target, !!dev->clip,
                !!dev->fill, !!dev->copy, !!dev->copy_from, !!dev->image, !!dev->mono, !!dev->sync,
                virge_cr_read(VIRGE_CR_MMIO));
        rg_s3_detach();
        return -1;
    }
    hx_test(n, 1, "%s %04x rev %02x, at %08lx (+%lu), pitch %d, %lu KB by CR36, flags %x", inf.chip_name,
            inf.device_id, inf.revision, (unsigned long)a.phys, (unsigned long)dev_base, scr.pitch_b,
            (unsigned long)(c.vram_bytes >> 10), dev->flags);
    return 0;
}

static void detach_screen(uint8_t cr53_was)
{
    char n[32];
    int idle = dev->idle(), mapped, shown;
    uint8_t cr53;
    rg_s3_detach();
    rg_s3_detach();                             /* (safe twice) */
    mapped = virge.mmio != 0;
    ports_unlock();
    cr53 = virge_cr_read(VIRGE_CR_MMIO);
    shown = virge_cr_read(0x45) & 1;            /* (CR45 bit 0: the cursor on) */
    name_of(n, "detach");
    hx_test(n, idle && !mapped && cr53 == cr53_was && !(cursor_shown && shown),
            "idle %d, mapped %d, CR53 %02x (before the attach %02x), cursor %s%s%s", idle, mapped, cr53, cr53_was,
            !cursor_shown ? "not shown" : shown ? "still shown" : "hidden",
            mono_skipped ? ", transparent mono skipped: " : "", mono_skipped ? "RG_DEV_NO_MONO_TRANSPARENT" : "");
    cursor_shown = 0;
    dev = 0;
}

/* ---- the cursor through the hooks (docs/s3.md, "The attach") */

/* The cursor's place as rg/s3_dev.h gives it, worked out here: the card's memory's last kilobyte, of its first 4 MB */
static uint32_t cursor_place(void) { return (card_vram < (4u << 20) ? card_vram : 4u << 20) - 1024u; }

/* 0xRRGGBB as this depth's pixel (8 bits: the low byte, a palette index) */
static uint32_t pixel_of(uint32_t rgb)
{
    uint32_t r = rgb >> 16 & 0xFF, g = rgb >> 8 & 0xFF, b = rgb & 0xFF;
    return bits_px == 15   ? (r >> 3) << 10 | (g >> 3) << 5 | b >> 3
           : bits_px == 16 ? (r >> 3) << 11 | (g >> 2) << 5 | b >> 3
           : bits_px == 24 ? rgb & 0xFFFFFF : rgb & 0xFF;
}

/* CR46-CR49 (the corner on the screen) and CR4E/CR4F (where in the image the cursor starts) as wanted: 1, or 0 with
   why */
static int cursor_regs(int x, int y, int ox, int oy, char *why)
{
    int px = (virge_cr_read(0x46) & 7) << 8 | virge_cr_read(0x47);
    int py = (virge_cr_read(0x48) & 7) << 8 | virge_cr_read(0x49);
    int rx = virge_cr_read(0x4E) & 63, ry = virge_cr_read(0x4F) & 63;
    if (px == x && py == y && rx == ox && ry == oy)
        return 1;
    sprintf(why, "CR46-49 %d,%d CR4E/4F %d,%d, want %d,%d and %d,%d", px, py, rx, ry, x, y, ox, oy);
    return 0;
}

/* The picture from the emulated monitor (VTWOD's cursor cases): inside at 100,50 and clipped at the top left, the
   colours wanted those two swatches of the colours' pixel values show on the screen */
static void cursor_picture(uint32_t c0, uint32_t c1)
{
    char n[32], why[160] = "";
    uint8_t *sw, *under, *seen;
    uint32_t s0, s1;
    rg_surface r = rg_of(&scr);
    int bad;
    dev->target(&r);
    dev->fill(560, 440, 16, 16, pixel_of(c0));
    dev->fill(580, 440, 16, 16, pixel_of(c1));
    dev->sync();
    sw = grab(560, 440, 40, 16);
    if (!sw) {
        name_of(n, "cursor-picture");
        hx_test(n, 0, "no capture");
        return;
    }
    s0 = at_(sw, 40, 8, 8), s1 = at_(sw, 40, 28, 8);
    free(sw);
    hx_stat("cursor colours %06lx %06lx: pixels %06lx %06lx, on the screen %06lx %06lx", (unsigned long)c0,
            (unsigned long)c1, (unsigned long)pixel_of(c0), (unsigned long)pixel_of(c1), (unsigned long)s0,
            (unsigned long)s1);

    dev->cursor_show(0);
    under = grab(80, 40, 96, 96);
    dev->cursor_move(100, 50);
    dev->cursor_show(1);
    seen = grab(80, 40, 96, 96);
    bad = !under || !seen || s0 == s1 || cursor_differs(under, seen, 80, 40, 96, 96, 100, 50, s0, s1, why);
    name_of(n, "cursor-picture");
    hx_test(n, !bad, "%s", !under || !seen ? "no capture" : s0 == s1 ? "the two colours alike on the screen"
            : bad ? why : "image, colours and place");
    free(under);
    free(seen);

    dev->cursor_show(0);
    under = grab(0, 0, 64, 64);
    dev->cursor_move(-10, -20);
    dev->cursor_show(1);
    seen = grab(0, 0, 64, 64);
    bad = !under || !seen || cursor_differs(under, seen, 0, 0, 64, 64, -10, -20, s0, s1, why);
    name_of(n, "cursor-edge");
    hx_test(n, !bad, "%s", !under || !seen ? "no capture" : bad ? why : "clipped at the top left");
    free(under);
    free(seen);
}

/* The cursor's hooks at this depth: the image where the device keeps it (the caller's offset, the kilobyte below,
   untouched), word-interleaved as cursor.c lays it (an AND word, then the XOR word: 16 pixels of a row each), CR4C and
   CR4D its place in kilobytes, CR55 bit 4 clear (the masks the Windows way); nothing shown before an image is
   loaded; CR45 bit 0 as show and hide leave it; the position and the offsets into the image as moves leave them,
   inside, off the top left, past the far edges and far off the top left. Then the picture where the screen is the
   monitor's. Left shown, for the detach to hide. */
static void attach_cursor_cases(void)
{
    const uint32_t cur = cursor_place(), other = cur - 1024u;
    uint32_t c0, c1, place;
    rg_caps c;
    char n[32], why[200] = "";
    int k, cr45, ok = 1;
    name_of(n, "cursor");
    if (bits_px == 8)                           /* (palette indices: the BIOS's light blue and light red) */
        c0 = 0x000009, c1 = 0x00000C;
    else if (bits_px == 24)
        c0 = 0x123456, c1 = 0xABCDEF;
    else                                        /* (full or empty channels, exact in 555 and 565) */
        c0 = 0x00FFFF, c1 = 0xFF00FF;
    dev->caps(&c);
    if (!c.cursor || !dev->cursor_load || !dev->cursor_colours || !dev->cursor_show || !dev->cursor_move) {
        hx_test(n, 0, "caps' cursor %d, hooks %d%d%d%d", c.cursor, !!dev->cursor_load, !!dev->cursor_colours,
                !!dev->cursor_show, !!dev->cursor_move);
        return;
    }
    cursor_pattern();
    for (k = 0; k < 1024; k++)
        card_fb[cur + (uint32_t)k] = 0x5A, card_fb[other + (uint32_t)k] = 0xA5;
    cr45 = virge_cr_read(0x45) & 1;
    dev->cursor_show(1);
    if ((virge_cr_read(0x45) & 1) != cr45)
        ok = 0, sprintf(why, "CR45 %d after a show with no image loaded (%d before)", !cr45, cr45);
    if (ok && dev->cursor_load(other - dev_base, and_mask, xor_mask) != 0)
        ok = 0, sprintf(why, "cursor_load refused");
    for (k = 0; ok && k < 256; k++) {
        const volatile uint8_t *d = card_fb + cur + (uint32_t)k * 4u;
        if (d[0] != and_mask[k * 2] || d[1] != and_mask[k * 2 + 1] || d[2] != xor_mask[k * 2]
            || d[3] != xor_mask[k * 2 + 1])
            ok = 0, sprintf(why, "image word %d at %06lx: %02x%02x %02x%02x, want %02x%02x %02x%02x", k,
                            (unsigned long)(cur + (uint32_t)k * 4u), d[0], d[1], d[2], d[3], and_mask[k * 2],
                            and_mask[k * 2 + 1], xor_mask[k * 2], xor_mask[k * 2 + 1]);
    }
    for (k = 0; ok && k < 1024; k++)
        if (card_fb[other + (uint32_t)k] != 0xA5)
            ok = 0, sprintf(why, "the caller's offset %06lx written (+%d: %02x)", (unsigned long)other, k,
                            card_fb[other + (uint32_t)k]);
    place = ((uint32_t)virge_cr_read(0x4C) & 0x0F) << 8 | virge_cr_read(0x4D);
    if (ok && (place != cur >> 10 || (virge_cr_read(0x55) & 0x10)))
        ok = 0, sprintf(why, "CR4C/4D %03lx (want %03lx), CR55 %02x", (unsigned long)place, (unsigned long)(cur >> 10),
                        virge_cr_read(0x55));
    if (ok) {
        dev->cursor_colours(c0, c1);
        dev->cursor_show(0);
        if (virge_cr_read(0x45) & 1)
            ok = 0, sprintf(why, "CR45 bit 0 set after a hide");
    }
    if (ok) {
        dev->cursor_move(100, 50);
        ok = cursor_regs(100, 50, 0, 0, why);
    }
    if (ok) {
        dev->cursor_show(1);
        if (!(virge_cr_read(0x45) & 1))
            ok = 0, sprintf(why, "CR45 bit 0 clear after a show");
        cursor_shown = 1;
    }
    if (ok) {
        dev->cursor_move(-10, -20);
        ok = cursor_regs(0, 0, 10, 20, why);
    }
    if (ok) {
        dev->cursor_move(5000, 3000);
        ok = cursor_regs(2047, 2047, 0, 0, why);
    }
    if (ok) {
        dev->cursor_move(-100, -70);
        ok = cursor_regs(0, 0, 63, 63, why);
    }
    hx_test(n, ok, "%s", ok ? "image, place, show, hide and moves" : why);
    hx_stat("cursor at=%06lx (the caller's %06lx unused)", (unsigned long)cur, (unsigned long)other);
    if (ok && hx_ut_present() && scr.off == 0)  /* (the attached screen on the monitor) */
        cursor_picture(c0, c1);
}

/* A screen reaching into the cursor's place (the card's memory's last kilobyte) attaches all the same, without a
   cursor */
static void cursor_room(void)
{
    const uint32_t at = card_vram - (uint32_t)SW * SH;
    const rg_device *d;
    rg_attach a;
    rg_caps c;
    int load = 0;
    memset(&a, 0, sizeof a);
    memset(&c, 0, sizeof c);
    a.size = sizeof a;
    a.phys = card_bar0 + at;
    a.fb = (void *)(card_fb + at);
    a.pitch_bytes = SW, a.width = SW, a.height = SH, a.bpp = 8;
    if ((d = rg_s3_attach(&a)) != 0) {
        d->caps(&c);
        load = d->cursor_load(0, and_mask, xor_mask);
        rg_s3_detach();
    }
    hx_test("cursor-room", d && !c.cursor && load == -1, "an 8-bit screen at %06lx to the memory's end: %s",
            (unsigned long)at, !d ? rg_s3_attach_why() : c.cursor ? "a cursor offered" : load != -1 ? "loaded"
            : "attached, no cursor");
}

/* Screens the attach must refuse, before any is attached. */
static void refusals(void)
{
    static const struct { uint32_t off, pitch, bpp; const char *what; } bad[] = {
        { 0, 2560, 32, "32 bits" },
        { 0, 1284, 16, "a pitch not of 8 bytes" },
        { 0, 4096, 8, "a pitch past 4088" },
        { 4, 1280, 16, "a screen not 8-byte aligned" },
        { 0x1000000u, 1280, 16, "an address outside the card's memory" },
    };
    rg_attach a;
    unsigned i;
    char why[200] = "";
    int ok = 1;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        memset(&a, 0, sizeof a);
        a.size = sizeof a;
        a.phys = card_bar0 + bad[i].off;
        a.fb = (void *)card_fb;
        a.pitch_bytes = bad[i].pitch;
        a.width = SW, a.height = SH, a.bpp = bad[i].bpp;
        if (rg_s3_attach(&a)) {
            sprintf(why, "%s attached", bad[i].what);
            rg_s3_detach();
            ok = 0;
            break;
        }
        hx_stat("refused %s: %s", bad[i].what, rg_s3_attach_why());
    }
    hx_test("refuse", ok, "%s", ok ? "32 bits, pitches, alignment, an address elsewhere" : why);
}
#endif

static int depth(int b)
{
    virge_mode m;
    char n[32];
    uint32_t off;
    bits_px = b;
    bpp = b == 15 ? 16 : b, bpp_b = bpp / 8;
    uint32_t scr_off = 0;
    int scr_pitch_px;
#ifdef VTWOD_ATTACH
    uint8_t cr53_was;
#endif
    name_of(n, "mode");
    if (virge_find_mode(SW, SH, b, &m) == 0 && virge_set_mode(&m) == 0) {
        hx_test(n, 1, "mode %03x, pitch %u", m.mode, m.pitch_bytes);
        off = (uint32_t)m.pitch_bytes * SH;
        scr_pitch_px = m.pitch_bytes / bpp_b;
    } else if (b == 24 && virge_find_mode(SW, SH, 16, &m) == 0 && virge_set_mode(&m) == 0) {
        /* No 24-bit packed mode in this BIOS's list (86Box's 86C375/385 ROM offers 32-bit true colour only),
         * so the engine's 24-bit format is checked on surfaces off screen, the 16-bit mode showing: the
         * "screen" surface a 640x480 24-bit one after it. */
        scr_off = ((uint32_t)m.pitch_bytes * SH + 7) & ~7u;
        scr_pitch_px = SW;
        off = scr_off + (uint32_t)SW * 3u * SH;
        hx_test(n, 1, "no %dx%dx24 VBE mode: 24-bit surfaces off screen under mode %03x", SW, SH, m.mode);
    } else {
        hx_test(n, 0, "no %dx%dx%d mode", SW, SH, b);
        return 0;
    }
    /* The screen, then two surfaces of other pitches off it. */
    used = off + 400u * 1024u;
    place(&scr, "screen", scr_off, SW, SH, scr_pitch_px);
    place(&s1, "s1", off, 300, 200, 328);
    place(&s2, "s2", (off + 328u * bpp_b * 200 + 7) & ~7u, 500, 120, 520);
    memset((void *)vram, 0, used);
    memset(shadow, 0, used);
#ifdef VTWOD_ATTACH
    if (attach_screen(&cr53_was) != 0)
        return 0;
    mono_skipped = 0;
    depth_cases();
    attach_cursor_cases();
    detach_screen(cr53_was);
    if (b == 8)
        cursor_room();
#else
    depth_cases();
    if (b == 16 && hx_ut_present()) {
        cursor_cases();
        start_case("start", (used + 4095) & ~4095u);           /* past 1 MB: CR69's bits */
        start_case("start-high", 3u << 20);                    /* bit 19 of the 4-byte units */
    }
#endif
    return 1;
}

int main(int argc, char **argv)
{
    int i, d8 = 0, d15 = 0, d16 = 0, d24 = 0;
#ifdef VTWOD_ATTACH
    hx_init(1, argv, "vattach");                /* (its own arguments only: 8, 15, 16, 24, ops=N; hx refuses others) */
#else
    hx_init(1, argv, "vtwod");                  /* (its own arguments only: 8, 16, 24, ops=N; hx refuses others) */
#endif
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "8")) d8 = 1;
        else if (!strcmp(argv[i], "15")) d15 = 1;     /* (a 555 screen: the engine's 16-bit format, GLOS's bpp 15) */
        else if (!strcmp(argv[i], "16")) d16 = 1;
        else if (!strcmp(argv[i], "24")) d24 = 1;     /* (24 packed: asked for by name, as GLOS's 24-bit desktop needs) */
        else if (!strncmp(argv[i], "ops=", 4)) nops = atoi(argv[i] + 4);
    }
#ifdef VTWOD_ATTACH
    if (!d8 && !d15 && !d16 && !d24)
        d8 = d15 = d16 = d24 = 1;
    /* The card found and its memory mapped as GLOS has them (the PCI scan, the BIOS's memory figure; the test's own
       mapping of the frame buffer), not the layer's virge_map: the attach maps its registers itself. */
    if (virge_find() < 0 || !(card_fb = (volatile uint8_t *)sys_map_phys(virge.bar0, virge.vram_bytes))) {
        hx_test("map", 0, "no ViRGE/DX mapped");
        hx_done(1);
    }
    card_bar0 = virge.bar0, card_vram = virge.vram_bytes, vram = card_fb;
#else
    if (!d8 && !d16 && !d24)
        d8 = d16 = 1;
    if (virge_find() < 0 || virge_map() < 0) {
        hx_test("map", 0, "no ViRGE/DX mapped");
        hx_done(1);
    }
    vram = virge.fb;
#endif
    hx_test("map", 1, "ViRGE %04x rev %02x at %08x, %u KB", virge.device_id, virge.revision, (unsigned)virge.bar0,
            (unsigned)(virge.vram_bytes >> 10));
    shadow = malloc(2u << 20);
    if (!shadow)
        hx_done(1);
#ifdef VTWOD_ATTACH
    refusals();
#endif
    if (d8)
        depth(8);
    if (d15)
        depth(15);
    if (d16)
        depth(16);
    if (d24)
        depth(24);
    virge_text_mode();
#ifdef VTWOD_ATTACH
    sys_unmap_phys(card_fb, card_vram);
#else
    virge_unmap();
#endif
    hx_done(hx_failures() ? 1 : 0);
}
