/* sistwod.c - SISTWOD: the SiS 6326 layer's 2D through its engine (docs/sis.md, SI1; STWOD's twin,
 * tests/savage/stwod.c, as TWODTEST checks the Matrox HAL's). At each depth (8, 15 and 16 bits, 640x480 VBE modes;
 * 24, packed, by name) it draws with each primitive on the screen and on two surfaces off it, of other pitches, draws
 * the same with the software model (tests/hal/sw2d.c) in a copy of VRAM, and compares the two byte for byte. Before
 * those, two diagnostics that name a wrong reading of the engine at once:
 *   extent-BPP   a 10 x 5 fill and a 1 x 1 fill on a cleared screen: the rows and bytes the engine wrote (the width
 *                register less one, X.Org's, or the count, Utah-GLX's: §9)
 *   copy-DIR-BPP one overlapping copy in each of the four directions, each checked alone (X decreasing from the
 *                row's last byte, X.Org's)
 * There is no emulator for this chip: the cursor and the display start are SISCURS's and SISFLIP's, watched.
 *
 *   SISTWOD [8] [15] [16] [24] [ops=N] [seed=N] [notq] [queued] [wfull] [xnegpix] [mono1] [pad=N]
 *           [monocases [pads=A,B,...]]
 *
 *   (no depth: 8, 15 and 16)   ops=N: the mixed case's operations (300)
 *   24        the BIOS's 24-bit packed mode (sis_modes_24): the data sheet's "16M-color" engine (source/destination and
 *             pattern/destination blits, colour expansion), X.Org's fills and copies at 24
 *   notq      the Turbo Queue left off (the layer turns it on after each mode set)
 *   queued    after each depth's cases, the mixed case again without the idle wait before each command (the Turbo
 *             Queue takes them): whether registers can be written while the engine is busy (§9)
 *   wfull, xnegpix, mono1   the other readings of §9's unknowns (sis6326.h's SIS_Q_*): the width register as the
 *             count; X-decreasing copies from the last pixel's first byte; colour expansion one row a command
 *   pad=N     mono rows in the staging area padded to N bytes (sis_mono_pad: 8 by default; 4 is X.Org's dwords)
 *   monocases only colour expansion, case by case: 21 widths (1 to 636) x heights 1, 2 and 5, opaque and
 *             transparent, at 2,4 on a cleared band, each checked alone and logged (SISTWOD-MONO: its parameters, the
 *             row padding, and the first wrong pixel with its byte and bit of the row and the row's source address),
 *             once for each padding in pads (8,4 by default: the layer's, then X.Org's dwords); tests
 *             monocases-BPP-padN
 *
 * Writes: the layer's (sis6326.h): SR05, SR0B's MMIO window, SR27 (engine registers, logical width, Turbo Queue),
 * SR2C/SR3C (the queue), the 4F02 mode sets; the engine draws only in [0, 1.5 MB) and reads the staging area; the CPU
 * writes the frame buffer's first 1.5 MB and the staging area. Everything put back at the end (test "restore").
 * Output: HX lines on COM1 and in <HX_OUT or C:\OUT>\SISTWOD.TXT; SISTWOD-STEP lines before each step.
 *
 * Built again with SISTWOD_ATTACH as SATTACH (docs/sis.md, "The attach"): the attach GLOS's sis module makes
 * (rg_sis_attach, hal/src/rg/sis_attach.c) checked the same way. The mode set by the BIOS (the layer's 4F02, the
 * Turbo Queue left off), then the register window's bits (SR0B D[6:5], SR27 D[7:4]) and SR05's lock put back as the
 * BIOS's text mode had them (as GLOS's own 4F02 leaves the card: the attach must turn the window on itself; `keep`
 * leaves them on), the test's own mapping of the registers let go, the screen attached by its address, pitch and
 * depth alone (the memory left to the attach), every drawing through the rg_device it returns (target, clip, fill,
 * copy, copy_from, image, mono, sync), surfaces' offsets counted from the screen's first pixel, plus a window inside
 * the screen at its pitch (copies between the two, overlapping both ways). At 15 and 24 bits the screen is shown from
 * 192 KB into the card's memory (an attach whose screen isn't at its start). Then targets the engine can't address
 * (skipped, counted), at 16 bits the cursor's hooks (its registers and image read back), and the detach (the engine
 * idle, the window's bits and the lock as found, the cursor hidden). First, screens it must refuse. And GLOS's settle
 * and drain (rg/settle.h, hal/src/rg/settle.c linked in) on the test's own mapping of the registers: in text mode (the
 * window reads ffff there: UNKNOWN), and after each detach with the engine idle (IDLE) and straight after a whole-screen
 * fill (DRAINED: the drain writing nothing, the settle's steps not needed).
 *
 *   SATTACH [8] [15] [16] [24] [ops=N] [seed=N] [keep] [tq]      (no depth: all four)
 *
 *   keep      the register window left on and SR05 open after the mode set (the attach then writes no sequencer bit)
 *   tq        the Turbo Queue on after the mode set (and keep): the attach turns it off, the detach back on
 *
 * HX-TEST lines: map, refuse, then for each depth mode-BPP, attach-BPP, extent-BPP, copy-DIR-BPP, fill-BPP, copy-BPP,
 * copy-from-BPP, copy-win-BPP, mono-BPP, image-BPP, mixed-BPP, bad-target-BPP, (cursor-16), detach-BPP; engine,
 * settle-text, settle-BPP, restore. Lines in <out>\SATTACH.TXT. */
#include "hx.h"
#include "sw2d.h"
#include "sisrun.h"
#include "sis/regs_sis6326.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef SISTWOD_ATTACH
#include "rg/device.h"
#include "rg/sis_dev.h"
#include "rg/settle.h"
#define NAME "SATTACH"
#else
#define NAME "SISTWOD"
#endif

#define SW 640
#define SH 480
#define SHADOW_BYTES (2u << 20)

typedef struct {
    const char *name;
    uint32_t off;               /* in VRAM, a multiple of 8 */
    int w, h, pitch_b;          /* the pitch in bytes, a multiple of 8 */
    sw_surf s;
} surface;

static uint8_t *shadow;         /* VRAM [0, used) as it should be */
static uint32_t used;
static int bpp, bpp_b;          /* the mode's bits (8, 15, 16, 24) and bytes a pixel */
static surface scr, s1, s2, win;
static unsigned seed = 1;
static int nops = 300, queued;
static volatile uint8_t *vram;  /* the card's memory as the CPU reads it (the test's own mapping) */

#ifdef SISTWOD_ATTACH
static const rg_device *dev;
static uint32_t dev_base;       /* the attached screen's offset in VRAM: the device's offsets count from it */
static sis_chip mine;           /* the test's chip (its maps), kept while the attach has the layer */
static int keep_window, tq_on;
static uint8_t glos_sr0b, glos_sr27, glos_lock;     /* the sequencer as GLOS's mode set leaves it (or keep's) */

static rg_surface rg_of(const surface *t)
{
    rg_surface r;
    r.off = t->off - dev_base;
    r.pitch_bytes = t->pitch_b;
    r.bpp = bpp;
    r.width = t->w;
    r.height = t->h;
    return r;
}

/* A sequencer register read with the lock opened and put back as it was */
static uint8_t sr_peek(uint8_t i)
{
    const uint8_t lock = sis_sr_read(SIS_SR_LOCK);
    uint8_t v;
    if (lock != 0xA1)
        sis_sr_write(SIS_SR_LOCK, 0x86);
    v = sis_sr_read(i);
    if (lock != 0xA1)
        sis_sr_write(SIS_SR_LOCK, 0x00);
    return v;
}

/* The test's registers' mapping let go (the attach maps its own: one at a time, whatever the DPMI host does with two
   of one range), the layer's chip kept */
static void let_go(void)
{
    mine = sis;
    if (sis.mmio)
        sys_unmap_phys(sis.mmio, SIS6326_MMIO_BYTES);
    sis.mmio = NULL;
}

/* After a detach: the layer's chip again, both its maps afresh (the attach's unmap of its own, under a DPMI host that
   gives one range one linear address, may have taken the test's with it), the window on and the lock open as the
   layer keeps them (pitch: the mode's, for engine_regs_on through sis_set_pitch; 0 in text mode) */
static int take_back(int pitch)
{
    sis = mine;
    sis.mmio = (volatile uint8_t *)sys_map_phys(mine.mmio_phys, SIS6326_MMIO_BYTES);
    sis.fb = (volatile uint8_t *)sys_map_phys(mine.fb_phys, mine.fb_bytes);
    vram = sis.fb;
    sis_sr_write(SIS_SR_LOCK, 0x86);
    if (pitch && sis.mmio && sis.mode_bpp)
        (void)sis_set_pitch(pitch);
    if (!sis.mmio || !sis.fb)
        hx_test("take-back", 0, "the registers or the frame buffer not mapped again: nothing more can run");
    return sis.mmio && sis.fb ? 0 : -1;
}

static void settle_case(int text);

static uint32_t skips_seen;
static uint32_t skips(void)
{
    uint32_t n, d;
    rg_sis_attach_skips(&n, NULL);
    d = n - skips_seen, skips_seen = n;
    return d;
}
#endif

/* The drawing, through the layer (SISTWOD) or the attached device's hooks alone (SATTACH) */
#ifdef SISTWOD_ATTACH
#define D_FILL(x, y, w, h, v)                       dev->fill(x, y, w, h, v)
#define D_COPY(sx, sy, dx, dy, w, h)                dev->copy(sx, sy, dx, dy, w, h)
#define D_IMAGE(x, y, w, h, px, stride)             dev->image(x, y, w, h, px, stride)
#define D_MONO(x, y, w, h, b, stride, fg, bg, f)    dev->mono(x, y, w, h, b, stride, fg, bg, \
                                                              (f) ? RG_MONO_TRANSPARENT : 0)
#define D_SYNC()                                    (dev->sync() == 0)
#else
#define D_FILL(x, y, w, h, v)                       sis_fill(x, y, w, h, v)
#define D_COPY(sx, sy, dx, dy, w, h)                sis_copy(sx, sy, dx, dy, w, h)
#define D_IMAGE(x, y, w, h, px, stride)             sis_image(x, y, w, h, px, stride)
#define D_MONO(x, y, w, h, b, stride, fg, bg, f)    sis_mono(x, y, w, h, b, stride, fg, bg, \
                                                             (f) ? SIS_MONO_TRANSPARENT : 0u)
#define D_SYNC()                                    (sis_sync(2000000) == 0)
#endif

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}

static int rint_(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }

/* (15 bits: values without bit 15, which the engine may or may not keep at 555: SISTWOD-BIT15 says) */
static uint32_t rpix(void)
{
    uint32_t v = (rnd(65536) << 16) ^ rnd(65536);
    return bpp == 8 ? v & 0xFF : bpp == 15 ? v & 0x7FFF : bpp == 16 ? v & 0xFFFF : v & 0xFFFFFF;
}

static void target(surface *t, int cx0, int cy0, int cx1, int cy1)
{
#ifdef SISTWOD_ATTACH
    rg_surface r = rg_of(t);
    dev->target(&r);
    dev->clip(cx0, cy0, cx1, cy1);
#else
    sis_set_target(t->off, t->pitch_b, bpp);
    sis_set_clip(cx0, cy0, cx1, cy1);
#endif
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

static uint32_t px_of(const uint8_t *p)
{
    return bpp_b == 1 ? p[0] : bpp_b == 2 ? (uint32_t)(p[0] | p[1] << 8)
                                          : (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16;
}

/* The first pixel that differs, how many, their bounds */
static int differs(const surface *t, char *why, size_t n)
{
    static uint8_t row[SW * 4];
    int y, x, count = 0, fx = -1, fy = -1, x0 = 1 << 20, y0 = 1 << 20, x1 = -1, y1 = -1;
    uint32_t got = 0, want = 0;
    for (y = 0; y < t->h; y++) {
        const uint8_t *b = shadow + t->off + (long)y * t->pitch_b;
        memcpy(row, (const void *)(vram + t->off + (uint32_t)y * (uint32_t)t->pitch_b), (size_t)(t->w * bpp_b));
        if (memcmp(row, b, (size_t)(t->w * bpp_b)) == 0)
            continue;
        for (x = 0; x < t->w; x++)
            if (memcmp(row + x * bpp_b, b + x * bpp_b, (size_t)bpp_b)) {
                if (!count)
                    fx = x, fy = y, got = px_of(row + x * bpp_b), want = px_of(b + x * bpp_b);
                count++;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
            }
    }
    if (count)
        snprintf(why, n, "%s at %d,%d: %0*lx, want %0*lx; %d pixels in %d,%d-%d,%d", t->name, fx, fy, bpp_b * 2,
                 (unsigned long)got, bpp_b * 2, (unsigned long)want, count, x0, y0, x1, y1);
    return count != 0;
}

static int check(const char *name)
{
    char why[200] = "";
    int bad;
#ifdef SISTWOD_ATTACH
    const uint32_t skipped = skips();
#else
    const uint32_t skipped = 0;
#endif
    if (!D_SYNC()) {
        hx_test(name, 0, "the engine stuck: %s (82AA %04x)", sis_dead_why, sis_dead_status);
        return 0;
    }
    bad = differs(&scr, why, sizeof why) || differs(&s1, why, sizeof why) || differs(&s2, why, sizeof why);
    hx_test(name, !bad && !skipped, "%s%s", bad ? why : "same",
            skipped ? "; drawing calls SKIPPED by the device (a target or source it couldn't address)" : "");
    if (bad)                                    /* the next case starts from what the card has */
        memcpy(shadow, (const void *)vram, used);
    return !bad;
}

static void name_of(char *out, const char *what) { sprintf(out, "%s-%d", what, bpp); }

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

/* A copy from another surface (sx, sy) w x h to the target at (dx, dy) */
static void copy_from(surface *t, surface *from, int sx, int sy, int dx, int dy, int w, int h)
{
#ifdef SISTWOD_ATTACH
    rg_surface r = rg_of(from);
    dev->copy_from(&r, sx, sy, dx, dy, w, h);
#else
    sis_copy_from(from->off, from->pitch_b, sx, sy, dx, dy, w, h);
#endif
    sw_copy(&t->s, dx, dy, &from->s, sx, sy, w, h);
}

static void do_copy_from(surface *t, surface *from)
{
    int w = rint_(1, from->w), h = rint_(1, from->h);
    int sx = rint_(0, from->w - w), sy = rint_(0, from->h - h), dx = rint_(-10, t->w - 1), dy = rint_(-10, t->h - 1);
    if (t != from)
        copy_from(t, from, sx, sy, dx, dy, w, h);
}

static uint8_t bits[64 * 1024];
static uint32_t mono_n, mono_transparent;

static void do_mono(surface *t, int w, int h)
{
    static const int widths[] = { 1, 7, 8, 9, 16, 31, 32, 33, 63, 64, 65, 100, 200 };
    int stride, x, y, i;
    int transparent = (int)rnd(2);
    uint32_t fg = rpix(), bg = rpix();
    if (!w)
        w = widths[rnd(sizeof widths / sizeof widths[0])], h = rint_(1, 40);
    stride = (w + 7) / 8 + (int)rnd(3);
    for (i = 0; i < stride * h; i++)
        bits[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    D_MONO(x, y, w, h, bits, stride, fg, bg, transparent);
    sw_mono(&t->s, x, y, w, h, bits, stride, fg, bg, transparent);
    mono_n++, mono_transparent += (uint32_t)transparent;
}

static void do_image(surface *t, int w, int h)
{
    uint8_t *px;
    int x, y, i;
    if (!w)
        w = rint_(1, 150), h = rint_(1, 60);
    px = malloc((size_t)w * (size_t)h * (size_t)bpp_b);
    if (!px)
        return;
    for (i = 0; i < w * h * bpp_b; i++)
        px[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    D_IMAGE(x, y, w, h, px, w * bpp_b);
    sw_image(&t->s, x, y, w, h, px, w * bpp_b);
    free(px);
}

/* ---- the diagnostics */

/* The rows and bytes of the screen's first 32 rows x 128 bytes that differ from zero */
static void extent_of(int *r0, int *r1, int *b0, int *b1)
{
    int y, x;
    *r0 = *b0 = 9999, *r1 = *b1 = -1;
    for (y = 0; y < 32; y++)
        for (x = 0; x < 128; x++)
            if (vram[scr.off + (uint32_t)y * (uint32_t)scr.pitch_b + (uint32_t)x]) {
                if (y < *r0) *r0 = y;
                if (y > *r1) *r1 = y;
                if (x < *b0) *b0 = x;
                if (x > *b1) *b1 = x;
            }
}

/* The screen's top 32 rows cleared by the CPU, and in the copy */
static void clear_top(void)
{
    int y;
    for (y = 0; y < 32; y++) {
        memset((void *)(vram + scr.off + (uint32_t)y * (uint32_t)scr.pitch_b), 0, (size_t)scr.pitch_b);
        memset(shadow + scr.off + (uint32_t)y * (uint32_t)scr.pitch_b, 0, (size_t)scr.pitch_b);
    }
}

static void extent_case(void)
{
    char n[32];
    int r0, r1, b0, b1, ok;
    const uint32_t v = bpp == 8 ? 0x5A : bpp == 24 ? 0x5A5A5A : 0x5A5A;
    name_of(n, "extent");
    sisrun_step("%s: the screen's top 32 rows cleared by the CPU, then a 10 x 5 fill at 20,4 by the engine", n);
    clear_top();
    target(&scr, 0, 0, SW, SH);
    D_FILL(20, 4, 10, 5, v);
    if (!D_SYNC()) {
        hx_test(n, 0, "the engine stuck: %s (82AA %04x)", sis_dead_why, sis_dead_status);
        return;
    }
    extent_of(&r0, &r1, &b0, &b1);
    ok = r0 == 4 && r1 == 8 && b0 == 20 * bpp_b && b1 == 30 * bpp_b - 1;
    hx_log(NAME "-EXTENT %d bits: a 10 x 5 fill at 20,4 wrote rows %d-%d, bytes %d-%d (want rows 4-8, bytes %d-%d); "
           "width register %s", bpp, r0, r1, b0, b1, 20 * bpp_b, 30 * bpp_b - 1,
           (sis_2d_quirks & SIS_Q_WIDTH_FULL) ? "the count (wfull)" : "less one");
    sisrun_step("%s: the area cleared again, then a 1 x 1 fill at 40,10", n);
    clear_top();
    D_FILL(40, 10, 1, 1, v);
    if (!D_SYNC()) {
        hx_test(n, 0, "the engine stuck: %s (82AA %04x)", sis_dead_why, sis_dead_status);
        return;
    }
    {
        int q0, q1, c0, c1;
        extent_of(&q0, &q1, &c0, &c1);
        hx_log(NAME "-EXTENT %d bits: a 1 x 1 fill at 40,10 wrote rows %d-%d, bytes %d-%d (want row 10, bytes %d-%d)",
               bpp, q0, q1, c0, c1, 40 * bpp_b, 41 * bpp_b - 1);
        ok = ok && q0 == 10 && q1 == 10 && c0 == 40 * bpp_b && c1 == 41 * bpp_b - 1;
        hx_test(n, ok, "10x5: rows %d-%d bytes %d-%d; 1x1: rows %d-%d bytes %d-%d", r0, r1, b0, b1, q0, q1, c0, c1);
    }
    clear_top();
}

/* One overlapping copy that needs the given direction, on a fresh pattern, checked alone */
static void dir_case(const char *dir, int ddx, int ddy)
{
    char n[32];
    int x, y;
    const uint32_t mask = bpp == 8 ? 0xFFu : bpp == 24 ? 0xFFFFFFu : 0x7FFFu;
    sprintf(n, "copy-%s-%d", dir, bpp);
    sisrun_step("%s: a 40 x 20 pattern at 30,30 by the CPU, copied by the engine to %d,%d (overlapping)", n, 30 + ddx,
                30 + ddy);
    target(&scr, 0, 0, SW, SH);
    for (y = 20; y < 60; y++)
        for (x = 20; x < 80; x++) {
            const uint32_t v = (uint32_t)(x * 7 + y * 13 + (x ^ y) + (x << 9) + (y << 17)) & mask;
            sw_put(&scr.s, x, y, (y >= 30 && y < 50 && x >= 30 && x < 70) ? v : 0);
        }
    for (y = 20; y < 60; y++)
        memcpy((void *)(vram + scr.off + (uint32_t)y * (uint32_t)scr.pitch_b + 20u * (uint32_t)bpp_b),
               shadow + scr.off + (uint32_t)y * (uint32_t)scr.pitch_b + 20u * (uint32_t)bpp_b, (size_t)(60 * bpp_b));
    D_COPY(30, 30, 30 + ddx, 30 + ddy, 40, 20);
    sw_copy(&scr.s, 30 + ddx, 30 + ddy, &scr.s, 30, 30, 40, 20);
    check(n);
}

static void depth_cases(void)
{
    char n[32];
    int i, k;
    surface *ts[3] = { &scr, &s1, &s2 };

    extent_case();
    if (sis_dead)
        return;
    dir_case("xinc-yinc", -5, -4);
    dir_case("xdec-yinc", 5, -4);
    dir_case("xinc-ydec", -5, 4);
    dir_case("xdec-ydec", 5, 4);
    if (sis_dead)
        return;

    name_of(n, "fill");
    sisrun_step("%s: 40 random fills on the screen and two surfaces, random clips", n);
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 3];
        random_clip(t);
        do_fill(t);
    }
    check(n);

    name_of(n, "copy");
    sisrun_step("%s: 40 random copies within a surface (overlapping), then the screen a line and a column each way", n);
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 3];
        random_clip(t);
        do_copy(t);
    }
    target(&scr, 0, 0, SW, SH);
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
    sisrun_step("%s: 30 random copies between surfaces of other pitches", n);
    for (i = 0; i < 30; i++) {
        surface *t = ts[i % 3], *f = ts[(i + 1 + (int)rnd(2)) % 3];
        random_clip(t);
        do_copy_from(t, f);
    }
    check(n);

#ifdef SISTWOD_ATTACH
    name_of(n, "copy-win");
    sisrun_step("%s: 40 copies between the screen and a window inside it at its pitch (%d x %d at 100,80), "
                "overlapping both ways (up to 8 pixels apart)", n, win.w, win.h);
    for (i = 0; i < 40; i++) {
        const int w = rint_(1, win.w), h = rint_(1, win.h), wx = rint_(0, win.w - w), wy = rint_(0, win.h - h);
        const int d = rint_(-8, 8), e = rint_(-8, 8);
        if (i % 2) {                            /* (the window to the screen) */
            random_clip(&scr);
            copy_from(&scr, &win, wx, wy, 100 + wx + d, 80 + wy + e, w, h);
        } else {                                /* (the screen to the window) */
            random_clip(&win);
            copy_from(&win, &scr, 100 + wx + d, 80 + wy + e, wx, wy, w, h);
        }
    }
    check(n);
#endif

    name_of(n, "mono");
    mono_n = mono_transparent = 0;
    sisrun_step("%s: 40 colour expansions (enhanced, from the staging area at %06lx), then one of 600 x 300", n,
                (unsigned long)SIS_STAGING_OFF);
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 3];
        random_clip(t);
        do_mono(t, 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_mono(&scr, 600, 300);
    check(n);
    hx_stat("%s: %lu pictures, %lu transparent", n, (unsigned long)mono_n, (unsigned long)mono_transparent);

    name_of(n, "image");
    sisrun_step("%s: 30 images through the staging area, then one of 640 x 200", n);
    for (i = 0; i < 30; i++) {
        surface *t = ts[i % 3];
        random_clip(t);
        do_image(t, 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_image(&scr, SW, 200);
    check(n);

    for (k = 0; k < (queued && sis.tq ? 2 : 1); k++) {
        if (k) {
            sis_2d_quirks |= SIS_Q_QUEUED;
            name_of(n, "mixed-queued");
        } else
            name_of(n, "mixed");
        mono_n = mono_transparent = 0;
        sisrun_step("%s: %d random operations of every kind%s", n, nops,
                    k ? ", no idle wait before each command (the Turbo Queue takes them)" : "");
        for (i = 0; i < nops; i++) {
            surface *t = ts[rnd(3)];
            int kind = (int)rnd(5);
            random_clip(t);
            if (kind == 0)
                do_fill(t);
            else if (kind == 1)
                do_copy(t);
            else if (kind == 2)
                do_copy_from(t, ts[rnd(3)]);
            else if (kind == 3)
                do_mono(t, 0, 0);
            else
                do_image(t, 0, 0);
        }
        check(n);
        hx_stat("%s: %lu pictures, %lu transparent", n, (unsigned long)mono_n, (unsigned long)mono_transparent);
#ifndef SISTWOD_ATTACH
        hx_log("SISTWOD-QUEUE after %s: 82AA=%04x 82A8=%04x", n, sis_rd16(SIS_2D_CMD), sis_rd16(SIS_2D_QSTATUS));
#endif
        sis_2d_quirks &= ~SIS_Q_QUEUED;
    }

    if (bpp == 15 && !sis_dead) {               /* (whether a 15-bit mode's fills keep bit 15) */
        sisrun_step("bit15: a 4 x 1 fill of ffff at 0,0 of the 15-bit screen");
        target(&scr, 0, 0, SW, SH);
        D_FILL(0, 0, 4, 1, 0xFFFF);
        if (D_SYNC())
            hx_log(NAME "-BIT15 a fill of ffff reads back %04x (bit 15 %s)", *(volatile uint16_t *)(vram + scr.off),
                   (*(volatile uint16_t *)(vram + scr.off) & 0x8000) ? "kept" : "dropped");
        memcpy(shadow + scr.off, (const void *)(vram + scr.off), 8);    /* (whichever it was: the copy follows) */
    }
}

/* ---- monocases: colour expansion case by case (the P3's mono-8/16 failures, 2026-12-11) */

static int monocases;
#ifndef SISTWOD_ATTACH
static int npads = 2, pads[8] = { 8, 4 };

/* One expansion at 2,4 on a cleared band of the screen, checked alone; its parameters and its first wrong pixel */
static int mono_case(int w, int h, int transparent, uint32_t fg, uint32_t bg, unsigned *lcg)
{
    const int x = 2, y = 4, stride = (w + 7) / 8 + 1, rb = sis_mono_row_bytes(w);
    char got_want[64] = "";
    int i, r, c, bad = 0, gx = 0, gy = 0;
    for (i = 0; i < stride * h; i++) {
        *lcg = *lcg * 1103515245u + 12345u;
        bits[i] = (uint8_t)(*lcg >> 16);
    }
    for (r = y - 1; r <= y + h; r++) {
        memset((void *)(vram + scr.off + (uint32_t)r * (uint32_t)scr.pitch_b), 0, (size_t)scr.pitch_b);
        memset(shadow + scr.off + (uint32_t)r * (uint32_t)scr.pitch_b, 0, (size_t)scr.pitch_b);
    }
    target(&scr, 0, 0, SW, SH);
    D_MONO(x, y, w, h, bits, stride, fg, bg, transparent);
    sw_mono(&scr.s, x, y, w, h, bits, stride, fg, bg, transparent);
    if (!D_SYNC()) {
        hx_log(NAME "-MONO the engine stuck: %s (82AA %04x)", sis_dead_why, sis_dead_status);
        return 0;
    }
    for (r = y - 1; r <= y + h && !bad; r++)
        for (c = 0; c < SW && !bad; c++) {
            const uint32_t o = scr.off + (uint32_t)r * (uint32_t)scr.pitch_b + (uint32_t)(c * bpp_b);
            if (memcmp((const void *)(vram + o), shadow + o, (size_t)bpp_b)) {
                uint8_t g[4];
                bad = 1, gx = c, gy = r;
                memcpy(g, (const void *)(vram + o), (size_t)bpp_b);
                sprintf(got_want, "%0*lx, want %0*lx", bpp_b * 2, (unsigned long)px_of(g), bpp_b * 2,
                        (unsigned long)px_of(shadow + o));
            }
        }
    if (!bad)
        hx_log(NAME "-MONO %d bits pad=%d w=%d h=%d %s rb=%d: same", bpp, sis_mono_pad, w, h,
               transparent ? "transparent" : "opaque", rb);
    else {
        const int ic = gx - x, ir = gy - y;
        const uint32_t row_at = SIS_STAGING_OFF + (uint32_t)(ir >= 0 ? ir : 0) * (uint32_t)rb;
        hx_log(NAME "-MONO %d bits pad=%d w=%d h=%d %s rb=%d: first wrong at screen %d,%d = image %d,%d: %s; byte %d "
               "bit %d of the row; the row's source at %06lx (mod 8 = %lu)", bpp, sis_mono_pad, w, h,
               transparent ? "transparent" : "opaque", rb, gx, gy, ic, ir, got_want, ic >= 0 ? ic / 8 : -1,
               ic >= 0 ? ic % 8 : -1, (unsigned long)row_at, (unsigned long)(row_at % 8));
    }
    return !bad;
}

static void mono_grid(void)
{
    static const int widths[] = { 1, 7, 8, 9, 31, 32, 33, 63, 64, 65, 200, 224, 225, 232, 256, 257, 374, 512, 521, 600,
                                  636 };
    static const int heights[] = { 1, 2, 5 };
    const uint32_t fg = bpp == 8 ? 0x94 : bpp == 15 ? 0x0A21 : bpp == 16 ? 0x8A21 : 0xC38A21,
                   bg = bpp == 8 ? 0x78 : bpp == 15 ? 0x1234 : bpp == 16 ? 0x9234 : 0x569234;
    const int keep = sis_mono_pad;
    int p, wi, hi, tr;
    for (p = 0; p < npads && !sis_dead; p++) {
        char n[40];
        unsigned lcg = 0x6326u;
        int cases = 0, right = 0;
        sis_mono_pad = pads[p];
        snprintf(n, sizeof n, "monocases-%d-pad%d", bpp, sis_mono_pad);
        sisrun_step("%s: %d widths x %d heights, opaque and transparent, at 2,4 each alone (rows padded to %d bytes)",
                    n, (int)(sizeof widths / sizeof widths[0]), (int)(sizeof heights / sizeof heights[0]), sis_mono_pad);
        for (wi = 0; wi < (int)(sizeof widths / sizeof widths[0]) && !sis_dead; wi++)
            for (hi = 0; hi < (int)(sizeof heights / sizeof heights[0]) && !sis_dead; hi++)
                for (tr = 0; tr < 2 && !sis_dead; tr++) {
                    cases++;
                    right += mono_case(widths[wi], heights[hi], tr, fg, bg, &lcg);
                }
        hx_test(n, right == cases && !sis_dead, "%d of %d cases right", right, cases);
    }
    sis_mono_pad = keep;
}
#endif

static void place(surface *t, const char *name, uint32_t off, int w, int h, int pitch_px)
{
    t->name = name;
    t->off = off;
    t->w = w, t->h = h, t->pitch_b = pitch_px * bpp_b;
    t->s.mem = shadow + off;
    t->s.pitch_px = pitch_px;
    t->s.bpp = bpp_b * 8;
}

#ifdef SISTWOD_ATTACH
/* The sequencer as GLOS's own 4F02 leaves it (the register window's bits and SR27 D[7:4] as the BIOS's text mode had
   them, SR05 locked as found), or (keep) as the layer's mode set left it; then the test's registers let go */
static void as_glos_leaves_it(void)
{
    if (!keep_window) {
        sis_sr_write(SIS_SR_MISC1, (uint8_t)((sis_sr_read(SIS_SR_MISC1) & ~0x60) | (sis_found_sr[SIS_SR_MISC1] & 0x60)));
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)((sis_sr_read(SIS_SR_ENGINE) & 0x0F) | (sis_found_sr[SIS_SR_ENGINE] & 0xF0)));
    }
    glos_sr0b = sis_sr_read(SIS_SR_MISC1), glos_sr27 = sis_sr_read(SIS_SR_ENGINE);
    if (!keep_window)
        sis_sr_write(SIS_SR_LOCK, sis_found_sr[SIS_SR_LOCK] == 0xA1 ? 0x86 : 0x00);
    glos_lock = sis_sr_read(SIS_SR_LOCK);
    let_go();
}

/* The screen at scr attached as GLOS will attach its desktop: by its address, pitch, size and depth, the card's
   memory left to the attach. 0, or -1 (the depth's cases not run). */
static int attach_screen(void)
{
    char n[32];
    rg_attach a;
    rg_caps c;
    rg_info inf;
    const uint32_t flushes = sis_ece_flushes;
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.phys = mine.fb_phys + scr.off;
    a.fb = (void *)(vram + scr.off);
    a.pitch_bytes = (uint32_t)scr.pitch_b;
    a.width = SW;
    a.height = SH;
    a.bpp = (uint32_t)bpp;
    a.vram_bytes = 0;
    dev_base = scr.off;
    name_of(n, "attach");
    sisrun_step("%s: the screen at %08lx (+%lu), pitch %d, attached (SR0B %02x, SR27 %02x, SR05 %02x as GLOS's mode set "
                "leaves them)", n, (unsigned long)a.phys, (unsigned long)dev_base, scr.pitch_b, glos_sr0b, glos_sr27,
                glos_lock);
    if (!(dev = rg_sis_attach(&a))) {
        hx_test(n, 0, "refused: %s", rg_sis_attach_why());
        return -1;
    }
    skips_seen = 0;
    dev->caps(&c);
    dev->info(&inf);
    if (!dev->target || !dev->clip || !dev->fill || !dev->copy || !dev->copy_from || !dev->image || !dev->mono
        || !dev->sync || !dev->idle || !dev->cursor_load || !sis.mmio || !sis.top || sis.fb) {
        hx_test(n, 0, "%s, hooks %d%d%d%d%d%d%d%d%d, registers %s, the layer's area %s, frame buffer %s", inf.chip_name,
                !!dev->target, !!dev->clip, !!dev->fill, !!dev->copy, !!dev->copy_from, !!dev->image, !!dev->mono,
                !!dev->sync, !!dev->cursor_load, sis.mmio ? "mapped" : "NOT mapped", sis.top ? "mapped" : "NOT mapped",
                sis.fb ? "mapped (it shouldn't be)" : "not mapped");
        rg_sis_detach();
        return -1;
    }
    hx_test(n, 1, "%s %04x rev %02x, at %08lx (+%lu), pitch %d, %lu KB for 2D, flags %x; SR0B %02x SR27 %02x SR05 %02x "
            "while attached; 8284 D31 flushes %lu", inf.chip_name, inf.device_id, inf.revision, (unsigned long)a.phys,
            (unsigned long)dev_base, scr.pitch_b, (unsigned long)(c.vram_bytes >> 10), dev->flags,
            sr_peek(SIS_SR_MISC1), sr_peek(SIS_SR_ENGINE), sis_sr_read(SIS_SR_LOCK),
            (unsigned long)(sis_ece_flushes - flushes));
    return 0;
}

/* Targets the engine can't address: skipped and counted, nothing drawn; then the screen again */
static void bad_target(void)
{
    char n[32], why[200] = "";
    rg_surface r = rg_of(&s2);
    uint32_t sk0, rf0, sk1, rf1;
    int bad;
    name_of(n, "bad-target");
    rg_sis_attach_skips(&sk0, &rf0);
    r.pitch_bytes = s2.pitch_b + 4;             /* (not a multiple of 8) */
    dev->target(&r);
    dev->fill(0, 0, 100, 10, rpix());
    r = rg_of(&s2);
    r.off = SIS_STAGING_OFF - 2000u - dev_base;  /* (over the layer's area) */
    dev->target(&r);
    dev->fill(0, 0, 100, 10, rpix());
    r = rg_of(&s2);
    r.bpp = bpp == 8 ? 16 : 8;                  /* (another depth's bytes than the mode's) */
    dev->target(&r);
    dev->fill(0, 0, 100, 10, rpix());
    rg_sis_attach_skips(&sk1, &rf1);
    skips_seen = sk1;
    target(&scr, 0, 0, SW, SH);
    (void)dev->sync();
    bad = differs(&scr, why, sizeof why) || differs(&s1, why, sizeof why) || differs(&s2, why, sizeof why);
    hx_test(n, sk1 == sk0 + 3 && rf1 == rf0 + 3 && !bad, "a pitch of %d, a surface over 3E0000h, %d bits: %lu calls "
            "skipped, %lu targets refused; %s", s2.pitch_b + 4, r.bpp, (unsigned long)(sk1 - sk0),
            (unsigned long)(rf1 - rf0), bad ? why : "nothing drawn");
    if (bad)
        memcpy(shadow, (const void *)vram, used);
}

/* The cursor through the hooks: the image, the colours, a place and shown; its registers and image read back (the
   detach must hide it) */
static void cursor_case(void)
{
    static uint8_t and_mask[512], xor_mask[512];
    uint8_t want[16], got[16];
    int i, k, ok;
    for (i = 0; i < 512; i++)
        and_mask[i] = (i % 8) < 2 ? 0x00 : 0xFF, xor_mask[i] = (i / 8) % 2 ? 0xF0 : 0x0F;
    if (dev->cursor_load(0, and_mask, xor_mask) != 0) {
        hx_test("cursor-16", 0, "cursor_load refused");
        return;
    }
    dev->cursor_colours(0xFF0000u, 0x00FF00u);
    dev->cursor_move(100, 50);
    dev->cursor_show(1);
    for (k = 0; k < 16; k++) {                  /* (row 0, as cursor.c packs it: four pixels a byte, AND high) */
        uint8_t b = 0;
        int px;
        for (px = 0; px < 4; px++) {
            const int x = k * 4 + px, bit = 0x80 >> (x & 7);
            const unsigned code = ((and_mask[x / 8] & bit) ? 2u : 0u) | ((xor_mask[x / 8] & bit) ? 1u : 0u);
            b |= (uint8_t)(code << (6 - 2 * px));
        }
        want[k] = b, got[k] = vram[SIS_CURSOR_OFF + (uint32_t)k];
    }
    ok = !memcmp(want, got, 16) && (sr_peek(SIS_SR_GFX_MODE) & 0x40) && (sr_peek(SIS_SR_MISC7) >> 4) == 0xF
         && (sr_peek(SIS_SR_CURSOR_YHI) >> 4) == 0xF && sr_peek(SIS_SR_CURSOR_X) == 100 && sr_peek(SIS_SR_CURSOR_Y) == 50
         && sr_peek(SIS_SR_CURSOR_C0) == 0x3F && sr_peek(SIS_SR_CURSOR_C1 + 1) == 0x3F;
    hx_test("cursor-16", ok, "image row 0 %02x %02x %02x .. (want %02x %02x %02x ..), SR06 %02x SR38 %02x SR1E %02x, "
            "at %u,%u, colours SR14 %02x SR18 %02x; shown until the detach", got[0], got[1], got[2], want[0], want[1],
            want[2], sr_peek(SIS_SR_GFX_MODE), sr_peek(SIS_SR_MISC7), sr_peek(SIS_SR_CURSOR_YHI),
            sr_peek(SIS_SR_CURSOR_X), sr_peek(SIS_SR_CURSOR_Y), sr_peek(SIS_SR_CURSOR_C0), sr_peek(SIS_SR_CURSOR_C1 + 1));
}

static void detach_screen(int pitch)
{
    char n[32];
    uint32_t sk, rf;
    const int idle = dev->idle();
    int mapped, window, lock, cursor;
    uint8_t s0b, s27, s05, s06;
    rg_sis_attach_skips(&sk, &rf);
    rg_sis_detach();
    rg_sis_detach();                            /* (safe twice) */
    mapped = sis.mmio != NULL || sis.top != NULL;
    dev = 0;
    s05 = sis_sr_read(SIS_SR_LOCK);
    s0b = sr_peek(SIS_SR_MISC1), s27 = sr_peek(SIS_SR_ENGINE), s06 = sr_peek(SIS_SR_GFX_MODE);
    window = (s0b & 0x60) == (glos_sr0b & 0x60) && (s27 & 0xC0) == (glos_sr27 & 0xC0);
    lock = s05 == glos_lock;
    cursor = !(s06 & 0x40);
    name_of(n, "detach");
    hx_test(n, idle && !mapped && window && lock && cursor && !strcmp(rg_sis_attach_why(), "detached"),
            "idle %d, its maps %s, SR0B %02x SR27 %02x (as GLOS left them: %02x %02x), SR05 %02x (%02x), the cursor %s "
            "(SR06 %02x), %s; %lu calls skipped, %lu targets refused while attached (the bad targets': 3 and 3)", idle,
            mapped ? "STILL THERE" : "let go", s0b, s27, glos_sr0b, glos_sr27, s05, glos_lock,
            cursor ? "hidden" : "SHOWN", s06, rg_sis_attach_why(), (unsigned long)sk, (unsigned long)rf);
    if (take_back(pitch) == 0)
        settle_case(0);
}

static const char *settle_word(int r)
{
    return r == RG_SETTLE_IDLE ? "IDLE" : r == RG_SETTLE_DRAINED ? "DRAINED" : r == RG_SETTLE_RESET ? "RESET"
         : r == RG_SETTLE_DEAD ? "DEAD" : r == RG_SETTLE_UNKNOWN ? "UNKNOWN" : "?";
}

/* GLOS's settle and drain on the test's own registers' mapping (sis.mmio): idle, then straight after a whole-screen
   fill (in a graphics mode), or in text mode (text: the window reads ffff, UNKNOWN; or IDLE if it decodes) */
static void settle_case(int text)
{
    char n[32];
    uint8_t s0b, s27, s05;
    uint32_t dst;
    int a, b, c = RG_SETTLE_IDLE, d = RG_SETTLE_IDLE, ok;
    if (text)
        strcpy(n, "settle-text");
    else
        name_of(n, "settle");
    sisrun_step("%s: rg_engine_settle and rg_engine_drain on the test's mapping of BAR 1%s", n,
                text ? " in text mode" : ", idle, then each straight after a whole-screen fill");
    s0b = sis_sr_read(SIS_SR_MISC1), s27 = sis_sr_read(SIS_SR_ENGINE), s05 = sis_sr_read(SIS_SR_LOCK);
    a = rg_engine_settle(SIS6326_PCI_VENDOR, SIS6326_PCI_DEVICE, sis.mmio, NULL);
    b = rg_engine_drain(SIS6326_PCI_VENDOR, SIS6326_PCI_DEVICE, sis.mmio);
    if (!text) {
        sis_set_target(scr.off, scr.pitch_b, bpp);
        sis_set_clip(0, 0, SW, SH);
        sis_fill(0, 0, SW, SH, 0);              /* (queued, not waited for: the layer waits before a command) */
        dst = sis_rd32(SIS_2D_DST);
        d = rg_engine_drain(SIS6326_PCI_VENDOR, SIS6326_PCI_DEVICE, sis.mmio);
        dst ^= sis_rd32(SIS_2D_DST);            /* (the drain wrote nothing: 8284 as the fill left it) */
        sis_fill(0, 0, SW, SH, 0);
        c = rg_engine_settle(SIS6326_PCI_VENDOR, SIS6326_PCI_DEVICE, sis.mmio, NULL);
        (void)sis_sync(SIS_WAIT_US);
    } else
        dst = 0;
    ok = sis_sr_read(SIS_SR_MISC1) == s0b && sis_sr_read(SIS_SR_ENGINE) == s27 && sis_sr_read(SIS_SR_LOCK) == s05
         && !dst && !sis_dead;
    if (text)
        ok = ok && (a == RG_SETTLE_UNKNOWN || a == RG_SETTLE_IDLE) && a == b;
    else
        ok = ok && a == RG_SETTLE_IDLE && b == RG_SETTLE_IDLE && (c == RG_SETTLE_DRAINED || c == RG_SETTLE_IDLE)
             && (d == RG_SETTLE_DRAINED || d == RG_SETTLE_IDLE);
    hx_test(n, ok, "settle %s, drain %s%s%s%s%s; the sequencer %s, 8284 %s by the drain", settle_word(a), settle_word(b),
            text ? "" : "; after a fill: drain ", text ? "" : settle_word(d), text ? "" : ", settle ",
            text ? "" : settle_word(c),
            ok || (sis_sr_read(SIS_SR_MISC1) == s0b && sis_sr_read(SIS_SR_ENGINE) == s27) ? "as it was" : "CHANGED",
            dst ? "CHANGED" : "untouched");
}

/* Screens the attach must refuse (in text mode, before any depth: the last one for that alone) */
static void refusals(void)
{
    static const struct { uint32_t off, pitch, bpp, w, h; int where; const char *what; } bad[] = {
        { 0, 2560, 32, 640, 480, 0, "32 bits" },
        { 0, 1280, 12, 640, 480, 0, "12 bits" },
        { 0, 1284, 16, 642, 480, 0, "a pitch not of 8 bytes" },
        { 0, 4096, 16, 2048, 480, 0, "a pitch past 4088" },
        { 0, 1280, 16, 641, 480, 0, "a pitch short of the width" },
        { 0, 1280, 16, 640, 5000, 0, "a screen past 4096 rows" },
        { 0x3D0000u, 1280, 16, 640, 480, 0, "a screen over the layer's area (3E0000h)" },
        { 0x400000u, 1280, 16, 640, 480, 0, "a screen past the low 4 MB" },
        { 8, 1920, 24, 640, 480, 0, "a 24-bit screen not a multiple of 3 bytes in" },
        { 0, 1280, 16, 640, 480, 1, "an address in no 6326's BAR 0 (BAR 1's)" },
        { 0, 1280, 16, 640, 480, 0, "a text mode" },
    };
    rg_attach a;
    unsigned i;
    char why[200] = "";
    int ok = 1;
    const uint8_t s0b = sis_sr_read(SIS_SR_MISC1), s27 = sis_sr_read(SIS_SR_ENGINE);
    sisrun_step("refuse: %d screens the attach must refuse, in text mode", (int)(sizeof bad / sizeof bad[0]));
    let_go();
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        memset(&a, 0, sizeof a);
        a.size = sizeof a;
        a.phys = (bad[i].where ? mine.mmio_phys : mine.fb_phys) + bad[i].off;
        a.fb = (void *)vram;
        a.pitch_bytes = bad[i].pitch;
        a.width = bad[i].w, a.height = bad[i].h, a.bpp = bad[i].bpp;
        if (rg_sis_attach(&a)) {
            snprintf(why, sizeof why, "%s attached", bad[i].what);
            rg_sis_detach();
            ok = 0;
            break;
        }
        hx_log(NAME "-REFUSED %s: %s", bad[i].what, rg_sis_attach_why());
    }
    if (take_back(0) != 0)
        ok = 0;
    if (ok && (sis_sr_read(SIS_SR_MISC1) != s0b || sis_sr_read(SIS_SR_ENGINE) != s27)) {
        snprintf(why, sizeof why, "SR0B %02x SR27 %02x, were %02x %02x", sis_sr_read(SIS_SR_MISC1),
                 sis_sr_read(SIS_SR_ENGINE), s0b, s27);
        ok = 0;
    }
    hx_test("refuse", ok, "%s", ok ? "bpp, pitches, size, the layer's area, the low 4 MB, an address elsewhere, a text "
                                     "mode; the sequencer as it was" : why);
    settle_case(1);
}
#endif

static void depth(int b)
{
    sis_mode m;
    uint32_t off, base = 0;
    bpp = b, bpp_b = b == 8 ? 1 : b == 24 ? 3 : 2;
    if (sis_dead || sisrun_mode(SW, SH, b, &m) < 0)
        return;
#ifdef SISTWOD_ATTACH
    if (b == 15 || b == 24) {                   /* (the screen 192 KB in: an attach at a place not the start) */
        base = 0x30000u;
        if (sis_set_start(base) < 0)
            hx_log(NAME "-START %lx refused", (unsigned long)base);
    }
#endif
    /* The screen, then two surfaces of other pitches off it (all under 1.5 MB), and a window inside the screen. */
    off = base + (uint32_t)m.pitch_bytes * SH;
    used = off + 400u * 1024u;
    place(&scr, "screen", base, SW, SH, m.pitch_bytes / bpp_b);
    place(&s1, "s1", off, 300, 200, 328);
    place(&s2, "s2", (off + 328u * (uint32_t)bpp_b * 200 + 7) & ~7u, 500, 120, 520);
    place(&win, "window", base + 80u * (uint32_t)m.pitch_bytes + 100u * (uint32_t)bpp_b, 200, 150,
          m.pitch_bytes / bpp_b);
    sisrun_step("clear VRAM [0, %lu) by the CPU and its copy", (unsigned long)used);
    memset((void *)vram, 0, used);
    memset(shadow, 0, used);
#ifdef SISTWOD_ATTACH
    as_glos_leaves_it();
    if (attach_screen() != 0) {
        (void)take_back(m.pitch_bytes);
        return;
    }
    depth_cases();
    bad_target();
    if (b == 16)
        cursor_case();
    detach_screen(m.pitch_bytes);
#else
    hx_log("SISTWOD-QUEUE at %d bits: queue %s, 82AA=%04x 82A8=%04x", b, sis.tq ? "on" : "off",
           sis_rd16(SIS_2D_CMD), sis_rd16(SIS_2D_QSTATUS));
    if (monocases)
        mono_grid();
    else
        depth_cases();
#endif
}

int main(int argc, char **argv)
{
    int i, d8 = 0, d15 = 0, d16 = 0, d24 = 0;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "8")) d8 = 1;
        else if (!strcmp(argv[i], "15")) d15 = 1;
        else if (!strcmp(argv[i], "16")) d16 = 1;
        else if (!strcmp(argv[i], "24")) d24 = 1;
        else if (!strncmp(argv[i], "ops=", 4)) nops = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "seed=", 5)) seed = (unsigned)atoi(argv[i] + 5);
#ifdef SISTWOD_ATTACH
        else if (!strcmp(argv[i], "keep")) keep_window = 1;
        else if (!strcmp(argv[i], "tq")) tq_on = keep_window = 1;
#else
        else if (!strcmp(argv[i], "notq")) sis_tq_wanted = 0;
        else if (!strcmp(argv[i], "queued")) queued = 1;
        else if (!strcmp(argv[i], "wfull")) sis_2d_quirks |= SIS_Q_WIDTH_FULL;
        else if (!strcmp(argv[i], "xnegpix")) sis_2d_quirks |= SIS_Q_XNEG_PIXEL;
        else if (!strcmp(argv[i], "mono1")) sis_2d_quirks |= SIS_Q_MONO_ROWS;
        else if (!strcmp(argv[i], "monocases")) monocases = 1;
        else if (!strncmp(argv[i], "pad=", 4)) sis_mono_pad = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "pads=", 5)) {
            const char *q = argv[i] + 5;
            for (npads = 0; *q && npads < 8;) {
                pads[npads++] = atoi(q);
                while (*q && *q != ',') q++;
                if (*q == ',') q++;
            }
        }
#endif
    }
#ifdef SISTWOD_ATTACH
    if (!d8 && !d15 && !d16 && !d24)
        d8 = d15 = d16 = d24 = 1;
    sis_tq_wanted = tq_on;                      /* (GLOS's mode set never turns the Turbo Queue on) */
#else
    if (!d8 && !d15 && !d16 && !d24)
        d8 = d15 = d16 = 1;
#endif
    sis_modes_24 = d24;
    sisrun_init(argv, NAME, NAME ".TXT");
    hx_log(NAME "-ARGS depths%s%s%s%s ops=%d seed=%u queue %s%s, quirks %x%s%s%s, mono rows padded to %d%s",
           d8 ? " 8" : "", d15 ? " 15" : "", d16 ? " 16" : "", d24 ? " 24" : "", nops, seed,
           sis_tq_wanted ? "on" : "off", queued ? " (and queued)" : "", sis_2d_quirks,
           (sis_2d_quirks & SIS_Q_WIDTH_FULL) ? " wfull" : "", (sis_2d_quirks & SIS_Q_XNEG_PIXEL) ? " xnegpix" : "",
           (sis_2d_quirks & SIS_Q_MONO_ROWS) ? " mono1" : "", sis_mono_pad, monocases ? "; monocases only" : "");
    if (sisrun_open() < 0)
        return 1;
    vram = sis.fb;
    shadow = malloc(SHADOW_BYTES);
    if (!shadow) {
        hx_test("memory", 0, "no 2 MB for VRAM's copy");
        sisrun_close();
        return 1;
    }
#ifdef SISTWOD_ATTACH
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
    sisrun_close();
    return 1;
}
