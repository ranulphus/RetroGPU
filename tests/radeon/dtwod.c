/* dtwod.c - DTWOD: the Radeon layer's 2D drawing (docs/radeon.md, RD1), as RTWOD checks the Rage 128's
 * (tests/rage/rtwod.c, from which it is made) and TWODTEST the Matrox HAL's: at each depth (8, 16 and 32 bits) it
 * draws with each primitive on the screen and on two surfaces off it, of
 * other pitches, draws the same with the software model (tests/hal/sw2d.c)
 * in a copy of VRAM, and compares the two byte for byte.
 *
 * Then, at 16 bits, the hardware cursor and the display start, read from the
 * emulated monitor (86Box's unit tester).
 *
 *   DTWOD [8] [16] [32] [ops=N] [each] [base=MB] [size=WxH]   (each: checked after every operation, DTWOD-OP lines;
 *                                              base: the surfaces from that megabyte of VRAM on, the screen shown there)
 *
 * HX-TEST lines: map, mode-BPP, fill-BPP, copy-BPP, copy-from-BPP, mono-BPP,
 * image-BPP, mixed-BPP, cursor, cursor-edge, start, start-high.
 *
 * Built again with DTWOD_ATTACH as RATTACH (docs/radeon.md, "The attach"): the attach GLOS's radeon module makes
 * (rg_radeon_attach, hal/src/rg/radeon_attach.c) checked the same way, as VATTACH checks the s3's and PATTACH the
 * 3dlabs'. The mode set as GLOS sets one (the BIOS's VBE mode with its linear window, nothing else: not
 * radeon_set_mode, whose engine set-up the attach must do itself), the engine's 2D state then left as a program might
 * leave it (a write mask, small scissors, host data big-endian, other pitch-and-offsets; the R300 family's 2D cache
 * not flushing itself), the test's own mapping of the registers let go (its frame buffer mapping kept: the caller's,
 * rg_attach.fb), the screen attached by its address, pitch and depth alone (the memory left to CONFIG_MEMSIZE), every
 * drawing through the rg_device it returns (target, clip, fill, copy, copy_from, image, mono, sync), surfaces'
 * offsets counted from the screen's first pixel. A third surface, a window inside the screen at its pitch, for copies
 * between two surfaces that overlap; images into the two surfaces off the screen are the device's to skip
 * (RG_DEV_IMAGE_SCREEN_ONLY), counted and checked; a picture wider than 2048 (the attach's strips). At 32 bits the
 * screen is 192 KB and 256 bytes in (an attach whose screen isn't at the memory's start, its offset's part below 1 KB
 * in x). Then a target the engine can't address and an image off the screen (skipped, counted), at 16 bits the
 * cursor's hooks (the registers and the image read back), and the detach (the engine idle, the mapping gone, the
 * cursor hidden). First, screens it must refuse.
 *
 *   RATTACH [8] [16] [32] [ops=N] [seed=N] [base=MB] [size=WxH]      (none: all three)
 *
 * HX-TEST lines: map, refuse, then for each depth mode-BPP, attach-BPP, fill-BPP, copy-BPP, copy-from-BPP, mono-BPP,
 * image-BPP, mixed-BPP, bad-target-BPP, image-off-BPP, (cursor-16), detach-BPP; engine-idle. */
#include "hx.h"
#include "sw2d.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef DTWOD_ATTACH
#include "rg/device.h"
#include "rg/radeon_dev.h"
#define NAME "RATTACH"
/* GLOS's window mark (tests/3dlabs/pm2util.h's): a marked program runs in GLOS's system VM with the card's own ports */
__attribute__((used)) char __rattach_glwin_mark[16] = { 'G', 'L', 'O', 'S', '-', 'G', 'L', 'W', 0, 1 };
#else
#define NAME "DTWOD"
#endif

static int SW = 640, SH = 480;

typedef struct {
    const char *name;
    uint32_t off;               /* in VRAM, from vbase (the layer moves what is below 1 KB of it into x) */
    int w, h, pitch_b;          /* the pitch in bytes, a multiple of 64 */
    sw_surf s;
} surface;

static uint8_t *shadow;         /* VRAM [vbase, vbase + used) as it should be */
static uint32_t used, shadow_bytes;
static uint32_t vbase;                  /* (DTWOD base=MB: everything that far into VRAM; the display start too) */
static int bpp, bpp_b;
static surface scr, s1, s2, s3;
static surface *all[4] = { &scr, &s1, &s2, &s3 };
static int nsurf = 3;                   /* (RATTACH: s3 too, a window inside the screen) */
static unsigned seed = 1;
static int nops = 300;
static volatile uint8_t *vram;          /* the card's memory as the test maps it (radeon_map's) */

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}

static int rint_(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }

static uint32_t rpix(void)
{
    uint32_t v = (rnd(65536) << 16) ^ rnd(65536);
    return bpp == 32 ? v : bpp == 24 ? v & 0xFFFFFF : bpp == 16 ? v & 0xFFFF : v & 0xFF;
}

#ifdef DTWOD_ATTACH
static const rg_device *dev;
static radeon_chip mine;                /* the test's chip (its maps), kept while the attach has the layer */
#define TEST_MMIO_BYTES 0x10000u        /* (chip.c's radeon_map's) */
static uint32_t skips_seen, skips_owed; /* (the device's skips since the last look; images off the screen owed) */
static uint32_t skips_at, owed_all;     /* (the device's count at the attach; every image owed since: per operation) */

static rg_surface rg_of(const surface *t)
{
    rg_surface r;
    r.off = t->off - scr.off;
    r.pitch_bytes = t->pitch_b;
    r.bpp = bpp;
    r.width = t->w;
    r.height = t->h;
    return r;
}

/* The test's register mapping let go (the attach maps its own: one mapping at a time, whatever the DPMI host does with
   two of one range), and taken back after the detach; the frame buffer's stays */
static void let_go(void)
{
    mine = radeon;
    if (radeon.mmio)
        sys_unmap_phys(radeon.mmio, TEST_MMIO_BYTES);
    radeon.mmio = NULL;
}

static int take_back(void)
{
    radeon = mine;
    radeon.mmio = (volatile uint8_t *)sys_map_phys(mine.mmio_phys, TEST_MMIO_BYTES);
    if (!radeon.mmio)
        hx_test("take-back", 0, "the registers not mapped again: nothing more can run");
    return radeon.mmio ? 0 : -1;
}

static uint32_t skips(void)
{
    uint32_t n, d;
    rg_radeon_attach_skips(&n, NULL);
    d = n - skips_seen, skips_seen = n;
    return d;
}

/* (surfaces inside the screen the attach was given: the caller's mapping, where its images go) */
static int in_screen(const surface *t)
{
    return t->off >= scr.off && t->off + (uint32_t)t->pitch_b * (uint32_t)(t->h - 1) + (uint32_t)(t->w * bpp_b)
                                <= scr.off + (uint32_t)scr.pitch_b * (uint32_t)SH;
}

/* (the rectangle left of x, y, w, h by t's clip: what a device draws, or counts when it skips) */
static int clipped_any(const surface *t, int x, int y, int w, int h)
{
    int x0 = x > t->s.cx0 ? x : t->s.cx0, y0 = y > t->s.cy0 ? y : t->s.cy0;
    int x1 = x + w < t->s.cx1 ? x + w : t->s.cx1, y1 = y + h < t->s.cy1 ? y + h : t->s.cy1;
    return w > 0 && h > 0 && x1 > x0 && y1 > y0;
}
#endif

/* The drawing, through the layer (DTWOD) or the attached device's hooks alone (RATTACH). */
#ifdef DTWOD_ATTACH
#define D_FILL(x, y, w, h, v)                       dev->fill(x, y, w, h, v)
#define D_COPY(sx, sy, dx, dy, w, h)                dev->copy(sx, sy, dx, dy, w, h)
#define D_IMAGE(x, y, w, h, px, stride)             dev->image(x, y, w, h, px, stride)
#define D_MONO(x, y, w, h, b, stride, fg, bg, f)    dev->mono(x, y, w, h, b, stride, fg, bg, \
                                                              (f) ? RG_MONO_TRANSPARENT : 0)
#define D_SYNC()                                    dev->sync()
#else
#define D_FILL(x, y, w, h, v)                       radeon_fill(x, y, w, h, v)
#define D_COPY(sx, sy, dx, dy, w, h)                radeon_copy(sx, sy, dx, dy, w, h)
#define D_IMAGE(x, y, w, h, px, stride)             radeon_image(x, y, w, h, px, stride)
#define D_MONO(x, y, w, h, b, stride, fg, bg, f)    radeon_mono(x, y, w, h, b, stride, fg, bg, f)
#define D_SYNC()                                    radeon_sync(2000000)
#endif

static void target(surface *t, int cx0, int cy0, int cx1, int cy1)
{
#ifdef DTWOD_ATTACH
    rg_surface r = rg_of(t);
    dev->target(&r);
    dev->clip(cx0, cy0, cx1, cy1);
#else
    radeon_set_target(vbase + t->off, t->pitch_b, bpp);
    radeon_set_clip(cx0, cy0, cx1, cy1);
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

static int each;                        /* (DTWOD each: below) */
static int use_ring;                    /* (DTWOD ring: the command processor from a ring, RD3) */
static int aligned;                     /* (DTWOD aligned: s2 on the engine's 1 KB grid too) */

static int differs(const surface *t, char *why)
{
    int y, x;
    for (y = 0; y < t->h; y++) {
        const uint8_t *a = (const uint8_t *)vram + vbase + t->off + (long)y * t->pitch_b, *b = shadow + t->off + (long)y * t->pitch_b;
        if (memcmp(a, b, (size_t)(t->w * bpp_b)) == 0)
            continue;
        for (x = 0; x < t->w && !memcmp(a + x * bpp_b, b + x * bpp_b, (size_t)bpp_b); x++)
            ;
        {
            sw_surf v = t->s;
            uint32_t want = sw_get(&v, x, y);
            int n = 0, x0 = x, x1 = x, y1 = y, xx, yy;
            /* (how many pixels differ, and the box they are in) */
            for (yy = y; yy < t->h; yy++) {
                const uint8_t *a2 = (const uint8_t *)vram + vbase + t->off + (long)yy * t->pitch_b;
                const uint8_t *b2 = shadow + t->off + (long)yy * t->pitch_b;
                for (xx = 0; xx < t->w; xx++)
                    if (memcmp(a2 + xx * bpp_b, b2 + xx * bpp_b, (size_t)bpp_b)) {
                        n++;
                        if (xx < x0) x0 = xx;
                        if (xx > x1) x1 = xx;
                        y1 = yy;
                    }
            }
            v.mem = (uint8_t *)vram + vbase + t->off;
            sprintf(why, "%s at %d,%d: %0*lx, want %0*lx; %d pixels differ in %d,%d-%d,%d (byte %lu)", t->name, x, y,
                    bpp_b * 2, (unsigned long)sw_get(&v, x, y), bpp_b * 2, (unsigned long)want, n, x0, y, x1, y1,
                    (unsigned long)(t->off + (uint32_t)y * (uint32_t)t->pitch_b + (uint32_t)(x * bpp_b)));
#ifndef DTWOD_ATTACH
            if (each) {
                /* Read again: at once, after reading far away (another megabyte), after another sync, and after
                 * half a second: a value that comes right was a stale read, one that stays is in the memory. */
                volatile uint32_t *far_ = (volatile uint32_t *)(radeon.fb + (30u << 20));
                uint32_t r1 = sw_get(&v, x, y), r2, r3, r4, t0, sink = 0;
                int k;
                for (k = 0; k < 64; k++)
                    sink += far_[k * 16];
                r2 = sw_get(&v, x, y);
                radeon_sync(1000000);
                r3 = sw_get(&v, x, y);
                t0 = sys_time_us();
                while ((uint32_t)(sys_time_us() - t0) < 500000u)
                    ;
                r4 = sw_get(&v, x, y);
                hx_log("DTWOD-REREAD %s %d,%d: again %lx, after far reads %lx, after a sync %lx, after 0.5 s %lx (want %lx) %lx",
                       t->name, x, y, (unsigned long)r1, (unsigned long)r2, (unsigned long)r3, (unsigned long)r4,
                       (unsigned long)want, (unsigned long)(sink & 0));
            }
#endif
        }
        return 1;
    }
    return 0;
}

static int differs_any(char *why)
{
    int k;
    for (k = 0; k < nsurf; k++)
        if (differs(all[k], why))
            return 1;
    return 0;
}

/* (the R200 plan's R2-2) The last eight operations, and the engine's state when it never goes idle */
static char hist[8][200];
static int nhist;

/* 1 once the engine stuck: no more cases (the card neither drawn on nor its memory read again), the hard recovery
 * at once, and no text mode if it stays stuck (DTWOD's run 7 on the RV280 held the P3 past the kill hotkey, 12-04).
 * RATTACH: no recovery here (GLOS's settle owns the resets) and no PLL read: the state said, no more cases; the end's
 * text mode recovers as DTWOD's does. */
static int stuck;

static void stuck_say(void)
{
    int k;
#ifdef DTWOD_ATTACH
    hx_log("RATTACH-STUCK rbbm_status=%08lx cp_csq_stat=%08lx cp_csq_cntl=%08lx",
           (unsigned long)radeon_rd(RADEON_RBBM_STATUS), (unsigned long)radeon_rd(RADEON_CP_CSQ_STAT),
           (unsigned long)radeon_rd(RADEON_CP_CSQ_CNTL));
    for (k = nhist > 8 ? nhist - 8 : 0; k < nhist; k++)
        hx_log("RATTACH-STUCK op %d: %s", k, hist[k % 8]);
    stuck = 1;
#else
    int r;
    hx_log("DTWOD-STUCK rbbm_status=%08lx cp_csq_stat=%08lx cp_rb_rptr=%08lx cp_rb_wptr=%08lx sclk_cntl=%08lx",
           (unsigned long)radeon_rd(RADEON_RBBM_STATUS), (unsigned long)radeon_rd(RADEON_CP_CSQ_STAT),
           (unsigned long)radeon_rd(RADEON_CP_RB_RPTR), (unsigned long)radeon_rd(RADEON_CP_RB_WPTR),
           (unsigned long)radeon_pll_rd(RADEON_PLL_SCLK_CNTL));
    for (k = nhist > 8 ? nhist - 8 : 0; k < nhist; k++)
        hx_log("DTWOD-STUCK op %d: %s", k, hist[k % 8]);
    {   /* the ring's words around the read pointer: what the command processor was at */
        const uint32_t rp = radeon_rd(RADEON_CP_RB_RPTR);
        uint32_t a;
        for (a = rp >= 24u ? rp - 24u : 0u; a < rp + 8u; a += 8u)
            hx_log("DTWOD-RING %04lx: %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx", (unsigned long)a,
                   (unsigned long)radeon_cp_word(a), (unsigned long)radeon_cp_word(a + 1), (unsigned long)radeon_cp_word(a + 2),
                   (unsigned long)radeon_cp_word(a + 3), (unsigned long)radeon_cp_word(a + 4), (unsigned long)radeon_cp_word(a + 5),
                   (unsigned long)radeon_cp_word(a + 6), (unsigned long)radeon_cp_word(a + 7));
    }
    stuck = 1;
    r = radeon_cp_running() ? radeon_cp_abandon() : radeon_engine_recover();
    hx_log("DTWOD-STUCK recovery %s: rbbm_status=%08lx%s", r == 0 ? "came back" : "FAILED",
           (unsigned long)radeon_rd(RADEON_RBBM_STATUS), radeon_dead ? ", the engine dead: no text mode" : "");
#endif
}

static int check(const char *name)
{
    char why[240] = "";
    int bad;
#ifdef DTWOD_ATTACH
    uint32_t skipped, owed;
#endif
    if (stuck)
        return 0;
    if (D_SYNC() < 0) {
        hx_test(name, 0, "the engine never went idle");
        stuck_say();
        return 0;
    }
    bad = differs_any(why);
#ifdef DTWOD_ATTACH
    skipped = skips(), owed = skips_owed, skips_owed = 0;
    hx_test(name, !bad && skipped == owed, "%s; %lu calls skipped by the device (images off the screen: %lu)%s",
            bad ? why : "same", (unsigned long)skipped, (unsigned long)owed,
            radeon_stalled ? "; a wait for the engine ran out (radeon_stalled)" : "");
    radeon_stalled = 0;
#else
    hx_test(name, !bad, "%s", bad ? why : "same");
#endif
    if (bad)                                    /* the next case starts from what the card has */
        memcpy(shadow, (const void *)(vram + vbase), used);
    return !bad;
}

static void name_of(char *out, const char *what) { sprintf(out, "%s-%d", what, bpp); }

/* (the layer's steps at the CP's start: the R200's clocks forced on among them) */
static void cp_trace(const char *stage, uint32_t a, uint32_t b)
{
    hx_log("DTWOD-CP %s: %08lx %08lx", stage, (unsigned long)a, (unsigned long)b);
}

/* DTWOD each: the three surfaces compared after every operation, the first that leaves a difference named with its
 * numbers (DTWOD-OP lines, up to 12); the model then takes what the card has and the case goes on. */
static int each_said;
static char last_op[200];
static surface *op_t;

static void after_op(void)
{
    char why[240] = "";
    strcpy(hist[nhist++ % 8], last_op);
#ifdef DTWOD_ATTACH
    {   /* (a call the device skipped that the test didn't expect it to: named at once) */
        uint32_t n;
        rg_radeon_attach_skips(&n, NULL);
        if (n - skips_at > owed_all) {
            hx_log("RATTACH-OP %d bits, on %s clip %d,%d-%d,%d: %s SKIPPED by the device%s", bpp, op_t ? op_t->name : "?",
                   op_t ? op_t->s.cx0 : 0, op_t ? op_t->s.cy0 : 0, op_t ? op_t->s.cx1 : 0, op_t ? op_t->s.cy1 : 0,
                   last_op, radeon_stalled ? " (radeon_stalled: a wait for the engine ran out)" : "");
            owed_all = n - skips_at;
        }
    }
#endif
    if (!each || each_said >= 12)
        return;
    if (D_SYNC() < 0) {
        hx_log("DTWOD-OP %s: the engine never went idle", last_op);
        each_said++;
        return;
    }
    if (differs_any(why)) {
        hx_log("DTWOD-OP %d bits, on %s clip %d,%d-%d,%d: %s -> %s", bpp, op_t ? op_t->name : "?", op_t ? op_t->s.cx0 : 0,
               op_t ? op_t->s.cy0 : 0, op_t ? op_t->s.cx1 : 0, op_t ? op_t->s.cy1 : 0, last_op, why);
        each_said++;
        memcpy(shadow, (const void *)(vram + vbase), used);
    }
}

static void do_fill(surface *t)
{
    int x = rint_(-20, t->w), y = rint_(-20, t->h), w = rint_(1, 200), h = rint_(1, 150);
    uint32_t v = rpix();
    D_FILL(x, y, w, h, v);
    sw_fill(&t->s, x, y, w, h, v);
    sprintf(last_op, "fill %d,%d %dx%d", x, y, w, h), op_t = t;
    after_op();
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
    sprintf(last_op, "copy %d,%d -> %d,%d %dx%d", sx, sy, dx, dy, w, h), op_t = t;
    after_op();
}

static void copy_from_at(surface *t, surface *from, int sx, int sy, int dx, int dy, int w, int h)
{
#ifdef DTWOD_ATTACH
    rg_surface r = rg_of(from);
    dev->copy_from(&r, sx, sy, dx, dy, w, h);
#else
    radeon_copy_from(vbase + from->off, from->pitch_b, sx, sy, dx, dy, w, h);
#endif
    sw_copy(&t->s, dx, dy, &from->s, sx, sy, w, h);
    sprintf(last_op, "copy-from %s %d,%d -> %d,%d %dx%d", from->name, sx, sy, dx, dy, w, h), op_t = t;
    after_op();
}

static void do_copy_from(surface *t, surface *from)
{
    int w = rint_(1, from->w), h = rint_(1, from->h);
    int sx = rint_(0, from->w - w), sy = rint_(0, from->h - h), dx = rint_(-10, t->w - 1), dy = rint_(-10, t->h - 1);
    copy_from_at(t, from, sx, sy, dx, dy, w, h);
}

static uint8_t bits[64 * 1024];

static void mono_at(surface *t, int x, int y, int w, int h, int stride, uint32_t fg, uint32_t bg, unsigned flags)
{
    D_MONO(x, y, w, h, bits, stride, fg, bg, flags);
    sw_mono(&t->s, x, y, w, h, bits, stride, fg, bg, flags & RADEON_MONO_TRANSPARENT);
    sprintf(last_op, "mono %d,%d %dx%d stride %d flags %u", x, y, w, h, stride, flags), op_t = t;
    after_op();
}

static void do_mono(surface *t, int w, int h)
{
    static const int widths[] = { 1, 7, 8, 9, 16, 31, 32, 33, 63, 64, 65, 100, 200 };
    int stride, x, y, i;
    unsigned flags = rnd(2) ? RADEON_MONO_TRANSPARENT : 0;
    uint32_t fg = rpix(), bg = rpix();
    if (!w)
        w = widths[rnd(sizeof widths / sizeof widths[0])], h = rint_(1, 40);
    stride = (w + 7) / 8 + (int)rnd(3);
    for (i = 0; i < stride * h; i++)
        bits[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    mono_at(t, x, y, w, h, stride, fg, bg, flags);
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
#ifdef DTWOD_ATTACH
    if ((dev->flags & RG_DEV_IMAGE_SCREEN_ONLY) && !in_screen(t)) {
        const uint32_t k = (uint32_t)clipped_any(t, x, y, w, h);     /* (the device's to skip: nothing drawn) */
        skips_owed += k, owed_all += k;
    }
    else
#endif
    sw_image(&t->s, x, y, w, h, px, w * bpp_b);
    sprintf(last_op, "image %d,%d %dx%d", x, y, w, h), op_t = t;
    after_op();
    free(px);
}

static void depth_cases(void)
{
    char n[32];
    int i, k;

    name_of(n, "fill");
    for (i = 0; i < 40; i++) {
        surface *t = all[i % nsurf];
        random_clip(t);
        do_fill(t);
    }
    if (!check(n) && stuck)
        return;

    name_of(n, "copy");
    for (i = 0; i < 40; i++) {
        surface *t = all[i % nsurf];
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
    if (!check(n) && stuck)
        return;

    name_of(n, "copy-from");
    for (i = 0; i < 30; i++) {
        surface *t = all[i % nsurf], *f = all[(i + 1 + (int)rnd((unsigned)nsurf - 1u)) % nsurf];
        random_clip(t);
        do_copy_from(t, f);
    }
#ifdef DTWOD_ATTACH
    /* The window (s3: inside the screen at 40,30, at its pitch) and the screen overlapping, each way a surface to the
       other: down and right, then up and left (the attach puts the two in one frame: the copy's direction) */
    target(&scr, 0, 0, SW, SH);
    copy_from_at(&scr, &s3, 0, 0, 40 + 7, 30 + 5, s3.w, s3.h);
    target(&s3, 0, 0, s3.w, s3.h);
    copy_from_at(&s3, &scr, 40 + 9, 30 + 3, 0, 0, s3.w, s3.h);
    target(&scr, 0, 0, SW, SH);
    copy_from_at(&scr, &s3, 5, 4, 40, 30, s3.w - 5, s3.h - 4);
    target(&s3, 0, 0, s3.w, s3.h);
    copy_from_at(&s3, &scr, 40 - 6, 30 - 2, 0, 0, s3.w, s3.h);
#endif
    if (!check(n) && stuck)
        return;

    name_of(n, "mono");
    for (i = 0; i < 40; i++) {
        surface *t = all[i % nsurf];
        random_clip(t);
        do_mono(t, 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_mono(&scr, 600, 300);
#ifdef DTWOD_ATTACH
    {   /* wider than the layer's 2048: the attach's strips, the second's bits 256 bytes on, its start on the screen */
        const int w = 2100, stride = (w + 7) / 8 + 1;
        for (i = 0; i < stride * 24; i++)
            bits[i] = (uint8_t)rnd(256);
        mono_at(&scr, SW - 2048 - 30, 100, w, 24, stride, rpix(), rpix(), 0);
        for (i = 0; i < stride * 24; i++)
            bits[i] = (uint8_t)rnd(256);
        mono_at(&scr, SW - 2048 - 30, 140, w, 24, stride, rpix(), 0, RADEON_MONO_TRANSPARENT);
    }
#endif
    if (!check(n) && stuck)
        return;

    name_of(n, "image");
    for (i = 0; i < 30; i++) {
        surface *t = all[i % nsurf];
        random_clip(t);
        do_image(t, 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_image(&scr, SW, 200);
    if (!check(n) && stuck)
        return;

    name_of(n, "mixed");
    for (i = 0; i < nops; i++) {
        surface *t = all[rnd((unsigned)nsurf)];
        random_clip(t);
        k = (int)rnd(5);
        if (k == 0)
            do_fill(t);
        else if (k == 1)
            do_copy(t);
        else if (k == 2)
            do_copy_from(t, all[rnd((unsigned)nsurf)]);
        else if (k == 3)
            do_mono(t, 0, 0);
        else
            do_image(t, 0, 0);
    }
    check(n);
}

static uint8_t and_mask[512], xor_mask[512];

static void cursor_masks(void)
{
    int i;
    for (i = 0; i < 512; i++) {                 /* each of the four kinds, in bands and specks */
        int y = i / 8, x8 = i % 8;
        and_mask[i] = (uint8_t)(y < 16 ? 0x00 : y < 32 ? 0xFF : (0xF0 >> (x8 & 1)) ^ (uint8_t)(y * 7));
        xor_mask[i] = (uint8_t)(y < 8 ? 0x00 : y < 16 ? 0xFF : y < 24 ? 0x00 : y < 32 ? 0xFF : (uint8_t)(x8 * 37 + y));
    }
}

#ifndef DTWOD_ATTACH
/* ---- the cursor and the display start, from the emulated monitor */

static uint8_t *grab(int x, int y, int w, int h)
{
    uint8_t *p = malloc((size_t)w * (size_t)h * 4);
    uint16_t cw, ch;
    radeon_vsync_wait(200000);
    radeon_vsync_wait(200000);                   /* (a whole frame since the change) */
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

static void cursor_cases(void)
{
    /* Full or empty channels, which 16-bit pixels hold exactly; red and blue told apart. */
    const uint32_t c0 = 0x00FFFF, c1 = 0xFF00FF;
    uint32_t off = (radeon.vram_bytes - RADEON_CURSOR_BYTES) & ~1023u;
    uint8_t *under, *seen;
    char why[160] = "";
    int bad;

    cursor_masks();
    if (radeon_cursor_load(off, and_mask, xor_mask) != 0) {
        hx_test("cursor", 0, "no place for the image");
        return;
    }
    hx_stat("cursor at=%08lx", (unsigned long)off);
    radeon_cursor_colours(c0, c1);
    radeon_cursor_show(0);
    under = grab(80, 40, 96, 96);
    radeon_cursor_move(100, 50);
    radeon_cursor_show(1);
    seen = grab(80, 40, 96, 96);
    bad = !under || !seen || cursor_differs(under, seen, 80, 40, 96, 96, 100, 50, c0, c1, why);
    hx_test("cursor", !bad, "%s", !under || !seen ? "no capture" : bad ? why : "image, colours and place");
    free(under);
    free(seen);

    radeon_cursor_show(0);                       /* partly off the top left corner */
    under = grab(0, 0, 64, 64);
    radeon_cursor_move(-10, -20);
    radeon_cursor_show(1);
    seen = grab(0, 0, 64, 64);
    bad = !under || !seen || cursor_differs(under, seen, 0, 0, 64, 64, -10, -20, c0, c1, why);
    hx_test("cursor-edge", !bad, "%s", !under || !seen ? "no capture" : bad ? why : "clipped at the top left");
    free(under);
    free(seen);
    radeon_cursor_show(0);
}

static void start_case(const char *name, uint32_t at)
{
    uint8_t *before, *after;
    uint32_t row = (uint32_t)scr.pitch_b;
    int bad;
    radeon_sync(2000000);
    before = grab(0, 100, SW, 64);              /* rows 100-163, which `at` holds a copy of */
    memcpy((uint8_t *)radeon.fb + at, (const uint8_t *)radeon.fb + 100 * row, 64 * row);
    radeon_vram_written(at + 64u * row - 4u);
    radeon_vsync_wait(200000);
    radeon_set_start(at);
    after = grab(0, 0, SW, 64);
    bad = !before || !after || memcmp(before, after, (size_t)SW * 64 * 4) != 0;
    hx_test(name, !bad, "start=%08lx%s", (unsigned long)at, !before || !after ? " no capture" : bad ? " other pixels" : "");
    free(before);
    free(after);
    radeon_vsync_wait(200000);
    radeon_set_start(0);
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

#ifdef DTWOD_ATTACH
/* The mode as GLOS sets one: the BIOS's, with its linear window, and nothing of the layer's (radeon_set_mode's engine
   set-up after it is what the attach must do itself) */
static int bios_mode(const radeon_mode *m)
{
    sys_rmregs r;
    (void)radeon_sync(100000);                  /* (the engine idle before the BIOS writes its registers) */
    memset(&r, 0, sizeof r);
    r.eax = 0x4F02;
    r.ebx = 0x4000u | m->mode;
    if (sys_rm_int(0x10, &r) < 0 || (r.eax & 0xFFFF) != 0x004F)
        return -1;
    radeon_mode_bpp = m->bpp;
    return 0;
}

/* The engine's 2D state as a program might leave it (each of what the attach must set: a write mask, small scissors,
   host data big-endian, pitch-and-offsets elsewhere; the R300 family's 2D cache not flushing itself) */
static void dirty(void)
{
    const uint32_t po = (1u << 22) | ((radeon.fb_location + (1u << 20)) >> 10);
    char n[32];
    if (radeon_sync(100000) != 0)               /* (the FIFO empty: room for every write below) */
        return;
    radeon_wr(RADEON_DP_WRITE_MASK, 0x00FF00FFu);
    radeon_wr(RADEON_DEFAULT_SC_BOTTOM_RIGHT, (100u << 16) | 100u);
    radeon_wr(RADEON_SC_TOP_LEFT, (5u << 16) | 5u);
    radeon_wr(RADEON_SC_BOTTOM_RIGHT, (50u << 16) | 50u);
    radeon_wr(RADEON_DP_DATATYPE, radeon_rd(RADEON_DP_DATATYPE) | RADEON_HOST_BIG_ENDIAN_EN);
    radeon_wr(RADEON_DST_PITCH_OFFSET, po);
    radeon_wr(RADEON_SRC_PITCH_OFFSET, po);
    if (radeon.flags & RADEON_R300)
        radeon_wr(R300_RB2D_DSTCACHE_MODE, radeon_rd(R300_RB2D_DSTCACHE_MODE) &
                                           ~(R300_DC_AUTOFLUSH_ENABLE | R300_DC_DC_DISABLE_IGNORE_PE));
    (void)radeon_sync(100000);
    name_of(n, "dirty");
    hx_stat("%s DP_WRITE_MASK=%08lx DEFAULT_SC_BOTTOM_RIGHT=%08lx DP_DATATYPE=%08lx CP_CSQ_CNTL=%08lx "
            "RBBM_STATUS=%08lx", n, (unsigned long)radeon_rd(RADEON_DP_WRITE_MASK), (unsigned long)radeon_rd(RADEON_DEFAULT_SC_BOTTOM_RIGHT),
            (unsigned long)radeon_rd(RADEON_DP_DATATYPE), (unsigned long)radeon_rd(RADEON_CP_CSQ_CNTL),
            (unsigned long)radeon_rd(RADEON_RBBM_STATUS));
}

/* The screen at scr attached as GLOS will attach its desktop: its address, pitch, size and depth, its mapping (the
   test's), the card's memory left to the attach. 0, or -1 (the depth's cases not run). */
static int attach_screen(void)
{
    char n[32];
    rg_attach a;
    rg_caps c;
    rg_info inf;
    uint32_t mask, sc, dt;
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.phys = radeon.fb_phys + vbase + scr.off;
    a.fb = (void *)(vram + vbase + scr.off);
    a.pitch_bytes = (uint32_t)scr.pitch_b;
    a.width = (uint32_t)SW;
    a.height = (uint32_t)SH;
    a.bpp = (uint32_t)bpp;
    a.vram_bytes = 0;
    name_of(n, "attach");
    let_go();
    if (!(dev = rg_radeon_attach(&a))) {
        hx_test(n, 0, "refused: %s", rg_radeon_attach_why());
        (void)take_back();
        return -1;
    }
    skips_seen = skips_owed = owed_all = 0;
    rg_radeon_attach_skips(&skips_at, NULL);
    dev->caps(&c);
    dev->info(&inf);
    mask = radeon_rd(RADEON_DP_WRITE_MASK), sc = radeon_rd(RADEON_DEFAULT_SC_BOTTOM_RIGHT);
    dt = radeon_rd(RADEON_DP_DATATYPE);
    if (c.vram_bytes < mine.vram_bytes || !dev->target || !dev->clip || !dev->fill || !dev->copy || !dev->copy_from
        || !dev->image || !dev->mono || !dev->sync || !dev->idle || !dev->cursor_load || !radeon.mmio || radeon.fb
        || radeon.fb_location != mine.fb_location
        || sc != (RADEON_DEFAULT_SC_RIGHT_MAX | RADEON_DEFAULT_SC_BOTTOM_MAX)) {
        hx_test(n, 0, "%s, %lu KB (the layer's map: %lu), hooks %d%d%d%d%d%d%d%d%d, registers %s, frame buffer %s, the "
                "engine at %08lx (the layer's %08lx), DP_WRITE_MASK %08lx DEFAULT_SC_BOTTOM_RIGHT %08lx DP_DATATYPE "
                "%08lx", inf.chip_name, (unsigned long)(c.vram_bytes >> 10), (unsigned long)(mine.vram_bytes >> 10),
                !!dev->target, !!dev->clip, !!dev->fill, !!dev->copy, !!dev->copy_from, !!dev->image, !!dev->mono,
                !!dev->sync, !!dev->idle, radeon.mmio ? "mapped" : "NOT mapped",
                radeon.fb ? "mapped (it shouldn't be)" : "not mapped", (unsigned long)radeon.fb_location,
                (unsigned long)mine.fb_location, (unsigned long)mask, (unsigned long)sc, (unsigned long)dt);
        rg_radeon_detach();
        (void)take_back();
        return -1;
    }
    /* (DP_WRITE_MASK and DP_DATATYPE's host byte order don't read back on the RV350: 0, and the GMC's datatype; the
       cases below are their check, the dirty mask and big-endian host data each spoiling them if left) */
    hx_test(n, 1, "%s %04x rev %02x, at %08lx (+%lu), pitch %d, %lu KB, the engine's memory at %08lx, flags %x; the "
            "2D state set again (DEFAULT_SC_BOTTOM_RIGHT %08lx; DP_WRITE_MASK reads %08lx, DP_DATATYPE %08lx)",
            inf.chip_name,
            inf.device_id, inf.revision, (unsigned long)a.phys, (unsigned long)vbase, scr.pitch_b,
            (unsigned long)(c.vram_bytes >> 10), (unsigned long)radeon.fb_location, dev->flags, (unsigned long)sc,
            (unsigned long)mask, (unsigned long)dt);
    return 0;
}

/* A surface the engine can't address (a pitch of 600 pixels: not a multiple of 64 bytes at any depth) made the target:
   the fill skipped and counted, nothing drawn; then an image into s1 (off the screen: the device's to skip) */
static void bad_target(void)
{
    char n[32], why[240] = "";
    rg_surface r = rg_of(&s2);
    uint32_t sk0, rf0, sk1, rf1, sk2, rf2;
    uint8_t px[64 * 4];
    int bad;
    name_of(n, "bad-target");
    rg_radeon_attach_skips(&sk0, &rf0);
    r.pitch_bytes = 600 * bpp_b, r.width = 500, r.height = 10;
    dev->target(&r);
    dev->fill(0, 0, 100, 10, rpix());
    rg_radeon_attach_skips(&sk1, &rf1);
    target(&scr, 0, 0, SW, SH);
    (void)dev->sync();
    bad = differs_any(why);
    hx_test(n, sk1 == sk0 + 1 && rf1 == rf0 + 1 && !bad, "a 600-pixel pitch: %lu call skipped, %lu target refused; %s",
            (unsigned long)(sk1 - sk0), (unsigned long)(rf1 - rf0), bad ? why : "nothing drawn");
    if (bad)
        memcpy(shadow, (const void *)(vram + vbase), used);
    name_of(n, "image-off");
    memset(px, 0x5A, sizeof px);
    target(&s1, 0, 0, s1.w, s1.h);
    dev->image(3, 4, 8, 8, px, 8 * bpp_b);
    rg_radeon_attach_skips(&sk2, &rf2);
    skips_seen = sk2;
    (void)dev->sync();
    bad = differs_any(why);
    hx_test(n, sk2 == sk1 + 1 && rf2 == rf1 && !bad, "an image into s1, off the screen: %lu call skipped "
            "(RG_DEV_IMAGE_SCREEN_ONLY), %lu target refused; %s", (unsigned long)(sk2 - sk1),
            (unsigned long)(rf2 - rf1), bad ? why : "nothing drawn");
    if (bad)
        memcpy(shadow, (const void *)(vram + vbase), used);
}

/* The CRTC's cursor through the hooks (R100 to R400): the image at a place past the surfaces, the colours, a place,
   shown; the registers and the image read back; then off the top left corner. Left shown: the detach hides it. */
static int cursor_loaded;               /* (the attach mapped a page of the card's memory: its unmap, below) */

static void cursor_case(void)
{
    const uint32_t card = (vbase + used + 4095u) & ~4095u, c0 = 0xFF0000u, c1 = 0x00FF00u;
    uint32_t off, posn, voff, gen, clr0, clr1, voff2, posn2, off2;
    int y, i, img = 0;
    if (radeon.flags & RADEON_R500) {
        hx_stat("cursor-16: the R500's AVIVO cursor isn't read back here (reviewed only)");
        return;
    }
    cursor_masks();
    if (dev->cursor_load(card - vbase, and_mask, xor_mask) != 0) {
        hx_test("cursor-16", 0, "cursor_load refused (at %08lx)", (unsigned long)card);
        return;
    }
    cursor_loaded = 1;
    dev->cursor_colours(c0, c1);
    dev->cursor_move(100, 50);
    dev->cursor_show(1);
    off = radeon_rd(RADEON_CUR_OFFSET), posn = radeon_rd(RADEON_CUR_HORZ_VERT_POSN);
    voff = radeon_rd(RADEON_CUR_HORZ_VERT_OFF), gen = radeon_rd(RADEON_CRTC_GEN_CNTL);
    clr0 = radeon_rd(RADEON_CUR_CLR0), clr1 = radeon_rd(RADEON_CUR_CLR1);
    for (y = 0; y < 64; y++)
        for (i = 0; i < 8; i++)
            img += vram[card + (uint32_t)y * 16u + (uint32_t)i] != and_mask[y * 8 + i]
                   || vram[card + (uint32_t)y * 16u + 8u + (uint32_t)i] != xor_mask[y * 8 + i];
    dev->cursor_move(-10, -20);
    off2 = radeon_rd(RADEON_CUR_OFFSET), posn2 = radeon_rd(RADEON_CUR_HORZ_VERT_POSN);
    voff2 = radeon_rd(RADEON_CUR_HORZ_VERT_OFF);
    hx_test("cursor-16", off == card && (posn & 0x7FFFFFFFu) == ((100u << 16) | 50u) && (voff & 0x7FFFFFFFu) == 0
            && (gen & RADEON_CRTC_CUR_EN) && (clr0 & 0xFFFFFFu) == c0 && (clr1 & 0xFFFFFFu) == c1 && !img
            && off2 == card + 21u * 16u && (posn2 & 0x7FFFFFFFu) == 0 && (voff2 & 0x7FFFFFFFu) == ((11u << 16) | 21u),
            "CUR_OFFSET %08lx (the image at %08lx), POSN %08lx OFF %08lx, CRTC_GEN_CNTL %08lx, CLR %06lx %06lx, %d image "
            "bytes wrong; at -10,-20: CUR_OFFSET %08lx (+21 rows), POSN %08lx OFF %08lx; shown until the detach",
            (unsigned long)off, (unsigned long)card, (unsigned long)posn, (unsigned long)voff, (unsigned long)gen,
            (unsigned long)clr0, (unsigned long)clr1, img, (unsigned long)off2, (unsigned long)posn2,
            (unsigned long)voff2);
}

static void detach_screen(void)
{
    char n[32];
    uint32_t sk, rf, gen;
    const int idle = dev->idle();
    int mapped;
    rg_radeon_attach_skips(&sk, &rf);
    rg_radeon_detach();
    rg_radeon_detach();                         /* (safe twice) */
    mapped = radeon.mmio != NULL;
    dev = 0;
    if (take_back() != 0)
        return;
    if (cursor_loaded) {
        /* (GLOS's DPMI maps a physical range at one linear address however often it's asked: the attach's map of the
           cursor's page was the test's frame buffer mapping again, and its unmap took that whole mapping away (t42pro,
           2026-12-17: the next depth's first write faulted). The frame buffer mapped again; GLOS's kernel gives each
           mapping its own addresses) */
        volatile uint8_t *fb = (volatile uint8_t *)sys_map_phys(mine.fb_phys, mine.vram_bytes);
        cursor_loaded = 0;
        if (!fb) {
            hx_test("remap", 0, "the frame buffer not mapped again: nothing more can run");
            stuck = 1;
        } else {
            hx_stat("remap: the frame buffer mapped again at %p (was %p)", (void *)fb, (void *)vram);
            vram = mine.fb = radeon.fb = fb;
        }
    }
    gen = radeon_rd(RADEON_CRTC_GEN_CNTL);
    name_of(n, "detach");
    hx_test(n, idle && !mapped && !(gen & RADEON_CRTC_CUR_EN) && !strcmp(rg_radeon_attach_why(), "detached"),
            "idle %d, its registers %s, the cursor %s (CRTC_GEN_CNTL %08lx), %s; %lu calls skipped, %lu targets refused "
            "while attached (the bad target's 1 and 1, the images off the screen)", idle,
            mapped ? "STILL MAPPED" : "let go", (gen & RADEON_CRTC_CUR_EN) ? "SHOWN" : "hidden", (unsigned long)gen,
            rg_radeon_attach_why(), (unsigned long)sk, (unsigned long)rf);
}

/* Screens the attach must refuse (the test's registers let go meanwhile: some map their own to look); each leaves
   nothing mapped */
static void refusals(void)
{
    static const struct { uint32_t off, pitch, bpp, w, h; int at; const char *what; } bad[] = {
        { 0, 1280, 12, 640, 480, 0, "12 bits" },
        { 0, 1280, 15, 640, 480, 0, "15 bits (not offered)" },
        { 0, 1920, 24, 640, 480, 0, "24 bits (the engine's 24-bit 2D)" },
        { 0, 2800, 16, 1400, 1050, 0, "1400x1050x16's VBE pitch, 2800 bytes (not a multiple of 64)" },
        { 0, 16384, 32, 4096, 480, 0, "a pitch past 16320" },
        { 0, 1280, 16, 641, 480, 0, "a pitch short of the width" },
        { 0, 8192, 8, 8192, 480, 0, "a screen past x 8191" },
        { 2, 2560, 32, 640, 480, 0, "a 32-bit screen not a whole pixel from the memory's start" },
        { 0, 1280, 16, 640, 480, 1, "an address in no Radeon's window (the registers')" },
        { 0, 1280, 16, 640, 480, 2, "a screen past the CPU's window (4 KB before its end)" },
    };
    rg_attach a;
    unsigned i;
    char why[240] = "";
    int ok = 1;
    let_go();
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        memset(&a, 0, sizeof a);
        a.size = sizeof a;
        a.phys = bad[i].at == 1 ? mine.mmio_phys : bad[i].at == 2 ? mine.fb_phys + mine.vram_bytes - 4096u
                                                                   : mine.fb_phys + bad[i].off;
        a.fb = (void *)vram;
        a.pitch_bytes = bad[i].pitch;
        a.width = bad[i].w, a.height = bad[i].h, a.bpp = bad[i].bpp;
        if (rg_radeon_attach(&a)) {
            snprintf(why, sizeof why, "%s attached", bad[i].what);
            rg_radeon_detach();
            ok = 0;
            break;
        }
        if (radeon.mmio) {
            snprintf(why, sizeof why, "%s: refused (%s) with the registers still mapped", bad[i].what,
                     rg_radeon_attach_why());
            ok = 0;
            break;
        }
        hx_stat("refused %s: %s", bad[i].what, rg_radeon_attach_why());
    }
    if (take_back() != 0)
        ok = 0;
    hx_test("refuse", ok, "%s", ok ? "12, 15 and 24 bits, pitches, the width, x, alignment, an address elsewhere, past "
            "the window" : why);
}
#endif

static int depth(int b)
{
    radeon_mode m;
    char n[32];
    uint32_t off;
    bpp = b, bpp_b = b / 8;
    name_of(n, "mode");
#ifdef DTWOD_ATTACH
    {
        static uint32_t vbase0, got0;
        if (!got0)
            vbase0 = vbase, got0 = 1;
        vbase = vbase0 + (b == 32 ? 0x30100u : 0u);     /* (32 bits: the screen 192 KB and 256 bytes in) */
    }
    if (radeon_find_mode(SW, SH, b, &m) < 0 || bios_mode(&m) < 0) {
#else
    if (radeon_find_mode(SW, SH, b, &m) < 0 || radeon_set_mode(&m) < 0) {
#endif
        hx_test(n, 0, "no %dx%dx%d mode", SW, SH, b);
        return 0;
    }
    hx_test(n, 1, "mode %03x, pitch %u", m.mode, m.pitch_bytes);
    if (use_ring) {
        int rc;
        radeon_cp_trace = cp_trace;
        rc = radeon_cp_init(NULL, 65536u);
        name_of(n, "cp");
        hx_test(n, rc == 0, rc == 0 ? "running from a 64 KB ring" : "did not start: plain register writes");
    }
    /* The screen, then two surfaces of other pitches off it. */
    off = (uint32_t)m.pitch_bytes * SH;
    used = off + 1024u * 1024u;                 /* (s1 and s2 at 32 bits: 512 KB) */
    if (vbase + used > radeon.vram_bytes) {
        hx_test(n, 0, "the screen and its surfaces (%lu bytes from %lu) past the card's %lu", (unsigned long)used,
                (unsigned long)vbase, (unsigned long)radeon.vram_bytes);
        return 0;
    }
    if (used > shadow_bytes) {
        free(shadow);
        if (!(shadow = malloc(used)))
            hx_done(1);
        shadow_bytes = used;
    }
    place(&scr, "screen", 0, SW, SH, m.pitch_bytes / bpp_b);
    /* (pitches a multiple of 64 bytes at every depth, the engine's unit; s1 a whole number of kilobytes in, s2 not:
     * the layer moves the rest of its offset into x) */
    place(&s1, "s1", off, 300, 200, 384);
    place(&s2, "s2", ((off + 384u * bpp_b * 200 + 1023) & ~1023u) + (aligned ? 0u : 64u), 500, 120, 576);
    /* (RATTACH: a window inside the screen at 40,30, its pitch the screen's) */
    place(&s3, "window", 30u * (uint32_t)m.pitch_bytes + 40u * (uint32_t)bpp_b, 300, 200, m.pitch_bytes / bpp_b);
    memset((void *)(vram + vbase), 0, used);
    radeon_vram_written(vbase + used - 4u);     /* (the CPU's writes out of a write-combining buffer before the engine
                                                 * draws over them: GLOS sets the frame buffer write-combining, and
                                                 * without this every case failed on the P3 under GLOS, 2026-12-10) */
    radeon_set_start(vbase);                    /* (the test's screen shown) */
    memset(shadow, 0, used);
#ifdef DTWOD_ATTACH
    dirty();
    if (attach_screen() != 0)
        return 0;
    depth_cases();
    if (!stuck)
        bad_target();
    if (b == 16 && !stuck)
        cursor_case();
    detach_screen();
#else
    depth_cases();
    if (b == 16 && hx_ut_present() && !stuck) {
        cursor_cases();
        start_case("start", (used + 4095) & ~4095u);           /* past 1 MB: CR69's bits */
        start_case("start-high", 3u << 20);                    /* bit 19 of the 4-byte units */
    }
#endif
    return 1;
}

int main(int argc, char **argv)
{
    int i, d8 = 0, d16 = 0, d32 = 0, d24 = 0;
#ifdef DTWOD_ATTACH
    hx_init(1, argv, "rattach");                /* (its own arguments only) */
    nsurf = 4;
#else
    hx_init(1, argv, "dtwod");                  /* (its own arguments only) */
#endif
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "8")) d8 = 1;
        else if (!strcmp(argv[i], "16")) d16 = 1;
        else if (!strcmp(argv[i], "32")) d32 = 1;
        else if (!strcmp(argv[i], "each")) each = 1;
#ifndef DTWOD_ATTACH
        else if (!strcmp(argv[i], "24")) d24 = 1;    /* (24 packed, asked for by name: t42pro RV1, GLOS's 24-bit desktops) */
        else if (!strcmp(argv[i], "ring")) use_ring = 1;
        else if (!strcmp(argv[i], "aligned")) aligned = 1;
#endif
        else if (!strncmp(argv[i], "base=", 5)) vbase += (uint32_t)atoi(argv[i] + 5) << 20;
        else if (!strncmp(argv[i], "shift=", 6)) vbase += (uint32_t)atoi(argv[i] + 6) << 10;   /* (KB more) */
        else if (!strncmp(argv[i], "ops=", 4)) nops = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "seed=", 5)) seed = (unsigned)atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "size=", 5)) sscanf(argv[i] + 5, "%dx%d", &SW, &SH);
    }
    if (SW < 640 || SW > 2048 || SH < 480 || SH > 1536)
        SW = 640, SH = 480;
    if (!d8 && !d16 && !d32 && !d24)
        d8 = d16 = d32 = 1;
    if (radeon_find() < 0 || radeon_map() < 0) {
        hx_test("map", 0, "no Radeon mapped");
        hx_done(1);
    }
    vram = radeon.fb;
    hx_test("map", 1, "Radeon %04x rev %02x at %08x, %u KB", radeon.device_id, radeon.revision, (unsigned)radeon.fb_phys,
            (unsigned)(radeon.vram_bytes >> 10));
#ifdef DTWOD_ATTACH
    mine = radeon;
    refusals();
#endif
    if (d8)
        depth(8);
    if (d16 && !stuck)
        depth(16);
    if (d32 && !stuck)
        depth(32);
    if (d24 && !stuck)
        depth(24);
#ifdef DTWOD_ATTACH
    {
        const uint32_t st = radeon_rd(RADEON_RBBM_STATUS);
        hx_test("engine-idle", (st & RADEON_RBBM_FIFOCNT_MASK) >= 64u && !(st & RADEON_RBBM_ACTIVE),
                "RBBM_STATUS %08lx after every detach", (unsigned long)st);
    }
#endif
    radeon_text_mode();
    radeon_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
