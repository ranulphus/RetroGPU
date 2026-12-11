/* sistwod.c - SISTWOD: the SiS 6326 layer's 2D through its engine (docs/sis6326.md, SI1; STWOD's twin,
 * tests/savage/stwod.c, as TWODTEST checks the Matrox HAL's). At each depth (8, 15 and 16 bits, 640x480 VBE modes)
 * it draws with each primitive on the screen and on two surfaces off it, of other pitches, draws the same with the
 * software model (tests/hal/sw2d.c) in a copy of VRAM, and compares the two byte for byte. Before those, two
 * diagnostics that name a wrong reading of the engine at once:
 *   extent-BPP   a 10 x 5 fill and a 1 x 1 fill on a cleared screen: the rows and bytes the engine wrote (the width
 *                register less one, X.Org's, or the count, Utah-GLX's: §9)
 *   copy-DIR-BPP one overlapping copy in each of the four directions, each checked alone (X decreasing from the
 *                row's last byte, X.Org's)
 * There is no emulator for this chip: the cursor and the display start are SISCURS's and SISFLIP's, watched.
 *
 *   SISTWOD [8] [15] [16] [ops=N] [notq] [queued] [wfull] [xnegpix] [mono1] [pad=N] [monocases [pads=A,B,...]]
 *
 *   (no depth: all three)   ops=N: the mixed case's operations (300)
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
 * SR2C/SR3C (the queue), the 4F02 mode sets; the engine draws only in [0, 1 MB) and reads the staging area; the CPU
 * writes the frame buffer's first 1 MB and the staging area. Everything put back at the end (test "restore").
 * Output: HX lines on COM1 and in <HX_OUT or C:\OUT>\SISTWOD.TXT; SISTWOD-STEP lines before each step. */
#include "hx.h"
#include "sw2d.h"
#include "sisrun.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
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
static int bpp, bpp_b;          /* the mode's bits (8, 15, 16) and bytes a pixel */
static surface scr, s1, s2;
static unsigned seed = 1;
static int nops = 300, queued;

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
    return bpp == 8 ? v & 0xFF : bpp == 15 ? v & 0x7FFF : v & 0xFFFF;
}

static void target(surface *t, int cx0, int cy0, int cx1, int cy1)
{
    sis_set_target(t->off, t->pitch_b, bpp);
    sis_set_clip(cx0, cy0, cx1, cy1);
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
        const uint8_t *a = (const uint8_t *)sis.fb + t->off + (long)y * t->pitch_b, *b = shadow + t->off + (long)y * t->pitch_b;
        if (memcmp(a, b, (size_t)(t->w * bpp_b)) == 0)
            continue;
        for (x = 0; x < t->w && !memcmp(a + x * bpp_b, b + x * bpp_b, (size_t)bpp_b); x++)
            ;
        {
            sw_surf v = t->s;
            uint32_t want = sw_get(&v, x, y);
            v.mem = (uint8_t *)sis.fb + t->off;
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
    if (sis_sync(2000000) < 0) {
        hx_test(name, 0, "the engine stuck: %s (82AA %04x)", sis_dead_why, sis_dead_status);
        return 0;
    }
    bad = differs(&scr, why) || differs(&s1, why) || differs(&s2, why);
    hx_test(name, !bad, "%s", bad ? why : "same");
    if (bad)                                    /* the next case starts from what the card has */
        memcpy(shadow, (const void *)sis.fb, used);
    return !bad;
}

static void name_of(char *out, const char *what) { sprintf(out, "%s-%d", what, bpp); }

static void do_fill(surface *t)
{
    int x = rint_(-20, t->w), y = rint_(-20, t->h), w = rint_(1, 200), h = rint_(1, 150);
    uint32_t v = rpix();
    sis_fill(x, y, w, h, v);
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
    sis_copy(sx, sy, dx, dy, w, h);
    sw_copy(&t->s, dx, dy, &t->s, sx, sy, w, h);
}

static void do_copy_from(surface *t, surface *from)
{
    int w = rint_(1, from->w), h = rint_(1, from->h);
    int sx = rint_(0, from->w - w), sy = rint_(0, from->h - h), dx = rint_(-10, t->w - 1), dy = rint_(-10, t->h - 1);
    sis_copy_from(from->off, from->pitch_b, sx, sy, dx, dy, w, h);
    sw_copy(&t->s, dx, dy, &from->s, sx, sy, w, h);
}

static uint8_t bits[64 * 1024];

static void do_mono(surface *t, int w, int h)
{
    static const int widths[] = { 1, 7, 8, 9, 16, 31, 32, 33, 63, 64, 65, 100, 200 };
    int stride, x, y, i;
    unsigned flags = rnd(2) ? SIS_MONO_TRANSPARENT : 0;
    uint32_t fg = rpix(), bg = rpix();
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
    px = malloc((size_t)w * (size_t)h * (size_t)bpp_b);
    for (i = 0; i < w * h * bpp_b; i++)
        px[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    sis_image(x, y, w, h, px, w * bpp_b);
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
            if (sis.fb[(uint32_t)y * (uint32_t)scr.pitch_b + (uint32_t)x]) {
                if (y < *r0) *r0 = y;
                if (y > *r1) *r1 = y;
                if (x < *b0) *b0 = x;
                if (x > *b1) *b1 = x;
            }
}

static void extent_case(void)
{
    char n[32];
    int r0, r1, b0, b1, y, ok;
    const uint32_t v = bpp == 8 ? 0x5A : 0x5A5A;
    name_of(n, "extent");
    sisrun_step("%s: the screen's top 32 rows cleared by the CPU, then a 10 x 5 fill at 20,4 by the engine", n);
    for (y = 0; y < 32; y++)
        memset((void *)(sis.fb + (uint32_t)y * (uint32_t)scr.pitch_b), 0, (size_t)scr.pitch_b);
    target(&scr, 0, 0, SW, SH);
    sis_fill(20, 4, 10, 5, v);
    if (sis_sync(2000000) < 0) {
        hx_test(n, 0, "the engine stuck: %s (82AA %04x)", sis_dead_why, sis_dead_status);
        return;
    }
    extent_of(&r0, &r1, &b0, &b1);
    ok = r0 == 4 && r1 == 8 && b0 == 20 * bpp_b && b1 == 30 * bpp_b - 1;
    hx_log("SISTWOD-EXTENT %d bits: a 10 x 5 fill at 20,4 wrote rows %d-%d, bytes %d-%d (want rows 4-8, bytes %d-%d); "
           "width register %s", bpp, r0, r1, b0, b1, 20 * bpp_b, 30 * bpp_b - 1,
           (sis_2d_quirks & SIS_Q_WIDTH_FULL) ? "the count (wfull)" : "less one");
    sisrun_step("%s: the area cleared again, then a 1 x 1 fill at 40,10", n);
    for (y = 0; y < 32; y++)
        memset((void *)(sis.fb + (uint32_t)y * (uint32_t)scr.pitch_b), 0, (size_t)scr.pitch_b);
    sis_fill(40, 10, 1, 1, v);
    if (sis_sync(2000000) < 0) {
        hx_test(n, 0, "the engine stuck: %s (82AA %04x)", sis_dead_why, sis_dead_status);
        return;
    }
    {
        int q0, q1, c0, c1;
        extent_of(&q0, &q1, &c0, &c1);
        hx_log("SISTWOD-EXTENT %d bits: a 1 x 1 fill at 40,10 wrote rows %d-%d, bytes %d-%d (want row 10, bytes %d-%d)",
               bpp, q0, q1, c0, c1, 40 * bpp_b, 41 * bpp_b - 1);
        ok = ok && q0 == 10 && q1 == 10 && c0 == 40 * bpp_b && c1 == 41 * bpp_b - 1;
        hx_test(n, ok, "10x5: rows %d-%d bytes %d-%d; 1x1: rows %d-%d bytes %d-%d", r0, r1, b0, b1, q0, q1, c0, c1);
    }
    for (y = 0; y < 32; y++)
        memset((void *)(sis.fb + (uint32_t)y * (uint32_t)scr.pitch_b), 0, (size_t)scr.pitch_b);
}

/* One overlapping copy that needs the given direction, on a fresh pattern, checked alone */
static void dir_case(const char *dir, int ddx, int ddy)
{
    char n[32];
    int x, y;
    sprintf(n, "copy-%s-%d", dir, bpp);
    sisrun_step("%s: a 40 x 20 pattern at 30,30 by the CPU, copied by the engine to %d,%d (overlapping)", n, 30 + ddx,
                30 + ddy);
    target(&scr, 0, 0, SW, SH);
    for (y = 20; y < 60; y++)
        for (x = 20; x < 80; x++) {
            const uint32_t v = (uint32_t)(x * 7 + y * 13 + (x ^ y)) & (bpp == 8 ? 0xFFu : 0x7FFFu);
            sw_put(&scr.s, x, y, (y >= 30 && y < 50 && x >= 30 && x < 70) ? v : 0);
        }
    for (y = 20; y < 60; y++)
        memcpy((void *)(sis.fb + (uint32_t)y * (uint32_t)scr.pitch_b + 20u * (uint32_t)bpp_b),
               shadow + (uint32_t)y * (uint32_t)scr.pitch_b + 20u * (uint32_t)bpp_b, (size_t)(60 * bpp_b));
    sis_copy(30, 30, 30 + ddx, 30 + ddy, 40, 20);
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
    sis_copy(0, 1, 0, 0, SW, SH - 1);
    sw_copy(&scr.s, 0, 0, &scr.s, 0, 1, SW, SH - 1);
    sis_copy(0, 0, 0, 1, SW, SH - 1);
    sw_copy(&scr.s, 0, 1, &scr.s, 0, 0, SW, SH - 1);
    sis_copy(1, 0, 0, 0, SW - 1, SH);
    sw_copy(&scr.s, 0, 0, &scr.s, 1, 0, SW - 1, SH);
    sis_copy(0, 0, 1, 0, SW - 1, SH);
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

    name_of(n, "mono");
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
        hx_log("SISTWOD-QUEUE after %s: 82AA=%04x 82A8=%04x", n, sis_rd16(SIS_2D_CMD), sis_rd16(SIS_2D_QSTATUS));
        sis_2d_quirks &= ~SIS_Q_QUEUED;
    }

    if (bpp == 15 && !sis_dead) {               /* (whether a 15-bit mode's fills keep bit 15) */
        sisrun_step("bit15: a 4 x 1 fill of ffff at 0,0 of the 15-bit screen");
        target(&scr, 0, 0, SW, SH);
        sis_fill(0, 0, 4, 1, 0xFFFF);
        if (sis_sync(2000000) == 0)
            hx_log("SISTWOD-BIT15 a fill of ffff reads back %04x (bit 15 %s)", *(volatile uint16_t *)sis.fb,
                   (*(volatile uint16_t *)sis.fb & 0x8000) ? "kept" : "dropped");
    }
}

/* ---- monocases: colour expansion case by case (the P3's mono-8/16 failures, 2026-12-11) */

static int monocases, npads = 2, pads[8] = { 8, 4 };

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
        memset((void *)(sis.fb + (uint32_t)r * (uint32_t)scr.pitch_b), 0, (size_t)scr.pitch_b);
        memset(shadow + (uint32_t)r * (uint32_t)scr.pitch_b, 0, (size_t)scr.pitch_b);
    }
    target(&scr, 0, 0, SW, SH);
    sis_mono(x, y, w, h, bits, stride, fg, bg, transparent ? SIS_MONO_TRANSPARENT : 0);
    sw_mono(&scr.s, x, y, w, h, bits, stride, fg, bg, transparent);
    if (sis_sync(2000000) < 0) {
        hx_log("SISTWOD-MONO the engine stuck: %s (82AA %04x)", sis_dead_why, sis_dead_status);
        return 0;
    }
    for (r = y - 1; r <= y + h && !bad; r++)
        for (c = 0; c < SW && !bad; c++) {
            const uint32_t o = (uint32_t)r * (uint32_t)scr.pitch_b + (uint32_t)(c * bpp_b);
            if (memcmp((const void *)(sis.fb + o), shadow + o, (size_t)bpp_b)) {
                sw_surf v = scr.s;
                bad = 1, gx = c, gy = r;
                v.mem = (uint8_t *)sis.fb;
                sprintf(got_want, "%0*lx, want %0*lx", bpp_b * 2, (unsigned long)sw_get(&v, c, r), bpp_b * 2,
                        (unsigned long)sw_get(&scr.s, c, r));
            }
        }
    if (!bad)
        hx_log("SISTWOD-MONO %d bits pad=%d w=%d h=%d %s rb=%d: same", bpp, sis_mono_pad, w, h,
               transparent ? "transparent" : "opaque", rb);
    else {
        const int ic = gx - x, ir = gy - y;
        const uint32_t row_at = SIS_STAGING_OFF + (uint32_t)(ir >= 0 ? ir : 0) * (uint32_t)rb;
        hx_log("SISTWOD-MONO %d bits pad=%d w=%d h=%d %s rb=%d: first wrong at screen %d,%d = image %d,%d: %s; byte %d "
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
    const uint32_t fg = bpp == 8 ? 0x94 : bpp == 15 ? 0x0A21 : 0x8A21, bg = bpp == 8 ? 0x78 : bpp == 15 ? 0x1234 : 0x9234;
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

static void place(surface *t, const char *name, uint32_t off, int w, int h, int pitch_px)
{
    t->name = name;
    t->off = off;
    t->w = w, t->h = h, t->pitch_b = pitch_px * bpp_b;
    t->s.mem = shadow + off;
    t->s.pitch_px = pitch_px;
    t->s.bpp = bpp_b * 8;
}

static void depth(int b)
{
    sis_mode m;
    uint32_t off;
    bpp = b, bpp_b = b == 8 ? 1 : 2;
    if (sis_dead || sisrun_mode(SW, SH, b, &m) < 0)
        return;
    /* The screen, then two surfaces of other pitches off it (all under 1 MB). */
    off = (uint32_t)m.pitch_bytes * SH;
    used = off + 400u * 1024u;
    place(&scr, "screen", 0, SW, SH, m.pitch_bytes / bpp_b);
    place(&s1, "s1", off, 300, 200, 328);
    place(&s2, "s2", (off + 328u * (uint32_t)bpp_b * 200 + 7) & ~7u, 500, 120, 520);
    sisrun_step("clear VRAM [0, %lu) by the CPU and its copy", (unsigned long)used);
    memset((void *)sis.fb, 0, used);
    memset(shadow, 0, used);
    hx_log("SISTWOD-QUEUE at %d bits: queue %s, 82AA=%04x 82A8=%04x", b, sis.tq ? "on" : "off",
           sis_rd16(SIS_2D_CMD), sis_rd16(SIS_2D_QSTATUS));
    if (monocases)
        mono_grid();
    else
        depth_cases();
}

int main(int argc, char **argv)
{
    int i, d8 = 0, d15 = 0, d16 = 0;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "8")) d8 = 1;
        else if (!strcmp(argv[i], "15")) d15 = 1;
        else if (!strcmp(argv[i], "16")) d16 = 1;
        else if (!strncmp(argv[i], "ops=", 4)) nops = atoi(argv[i] + 4);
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
    }
    if (!d8 && !d15 && !d16)
        d8 = d15 = d16 = 1;
    sisrun_init(argv, "SISTWOD", "SISTWOD.TXT");
    hx_log("SISTWOD-ARGS depths%s%s%s ops=%d queue %s%s, quirks %x%s%s%s, mono rows padded to %d%s", d8 ? " 8" : "",
           d15 ? " 15" : "", d16 ? " 16" : "", nops, sis_tq_wanted ? "on" : "off", queued ? " (and queued)" : "",
           sis_2d_quirks, (sis_2d_quirks & SIS_Q_WIDTH_FULL) ? " wfull" : "",
           (sis_2d_quirks & SIS_Q_XNEG_PIXEL) ? " xnegpix" : "", (sis_2d_quirks & SIS_Q_MONO_ROWS) ? " mono1" : "",
           sis_mono_pad, monocases ? "; monocases only" : "");
    if (sisrun_open() < 0)
        return 1;
    shadow = malloc(1u << 20);
    if (!shadow) {
        hx_test("memory", 0, "no 1 MB for VRAM's copy");
        sisrun_close();
        return 1;
    }
    if (d8)
        depth(8);
    if (d15)
        depth(15);
    if (d16)
        depth(16);
    sisrun_close();
    return 1;
}
