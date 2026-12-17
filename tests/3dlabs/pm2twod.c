/* pm2twod.c - PM2TWOD: the 3Dlabs Permedia 2 layer's 2D drawing through the rectangle primitive (docs/3dlabs.md,
 * PM1; STWOD's twin, tests/savage/stwod.c): at each depth it draws with each primitive on the screen (640x480) and on
 * three surfaces off it, draws the same with the software model (tests/hal/sw2d.c) in a copy of video memory, and
 * compares the two byte for byte. Every buffer's width is one of TI's table's: the screen 640, s1 and s3 320 (copies
 * between them one rectangle), s2 512 (copies to and from it a rectangle a row). Each way the layer has of doing a
 * thing is tried: fills by block writes and by a flat colour, copies packed (8 and 16 bits) and a pixel at a time,
 * images through the Color register and through FBSourceData. At 15 bits (a 5551 mode, the engine's 16-bit pixels)
 * and 24 (packed, three bytes a pixel: TI's TVP4020 addition; block fills for greys only, copies a pixel at a time)
 * when asked for by name.
 *
 *   PM2TWOD [8] [15] [16] [24] [32] [ops=N] [seed=N] [size=WxH] [own]      (none: 8, 16 and 32)
 *
 * size=WxH: the screen's size (640x480; a width of TI's table up to 1024). own: each mode set by pm2_own_set (GLOS's
 * own modes' entry: DMT's timing, TI's width, no copy of video memory, the BIOS's text mode at the end without 80h).
 *
 * HX-TEST lines (BPP the depth): map, mode-BPP, fill-BPP (block; at 24 greys by block, the rest flat), fill-flat-BPP,
 * copy-BPP (packed at 8 and 16), copy-plain-BPP (8 and 16), copy-from-BPP, mono-BPP, image-BPP (Color), image-src-BPP
 * (FBSourceData), mixed-BPP (the defaults), restore. A failure names the first pixel that differs, how many do, and
 * their bounding box; ErrorFlags (bit 0: a write into a full FIFO) after each case. Lines also in <out>\PM2TWOD.TXT.
 *
 * Built again with PM2TWOD_ATTACH as PATTACH (docs/3dlabs.md, "The attach"): the attach GLOS's 3dlabs module makes
 * (rg_3dlabs_attach, hal/src/rg/3dlabs_attach.c) checked the same way. The mode set as GLOS will set its own (the
 * layer's mode code: the timing generator, the PLL, the RAMDAC; no BIOS), the test's own mapping of region 0 let go,
 * the screen attached by its address, pitch and depth alone (the card's memory left to the attach's MemConfig
 * measure), every drawing through the rg_device it returns (target, clip, fill, copy, copy_from, image, mono, sync),
 * surfaces' offsets counted from the screen's first pixel; the defaults only (block fills, packed copies, the Color
 * register). At 15, 24 and 32 bits the screen is shown from 192 KB into the card's memory (an attach whose screen
 * isn't at its start), at 32 through BAR1's aperture. Then a target the engine can't address (skipped, counted), at
 * 16 bits the cursor's hooks (the RAMDAC's registers read back), and the detach (the engine idle, the mapping gone,
 * the cursor hidden). First, screens it must refuse.
 *
 *   PATTACH [8] [15] [16] [24] [32] [ops=N] [seed=N] [size=WxH] [own]      (none: all five)
 *
 * HX-TEST lines: map, ports, refuse, then for each depth mode-BPP, attach-BPP, fill-BPP, copy-BPP, copy-from-BPP,
 * mono-BPP, image-BPP, mixed-BPP, bad-target-BPP, (cursor-16), detach-BPP; engine-idle, restore. Lines in
 * <out>\PATTACH.TXT. */
#include "pm2util.h"
#include "sw2d.h"
#include <stdlib.h>
#ifdef PM2TWOD_ATTACH
#include "rg/device.h"
#include "rg/3dlabs_dev.h"
#define NAME "PATTACH"
#else
#define NAME "PM2TWOD"
#endif

#define MAX_W 1024
static int SW = 640, SH = 480;  /* the screen's size (size=WxH: up to 1024 wide) */
static int own_modes;           /* (own: every mode by pm2_own_set, GLOS's entry, from DMT's timing) */

typedef struct {
    const char *name;
    uint32_t off;               /* in video memory, a multiple of 8 (and of 3 at 24 bits) */
    int w, h, pitch_b;          /* the pitch a width of TI's table */
    sw_surf s;
} surface;

static uint8_t *shadow;         /* video memory [0, used) as it should be */
static uint32_t used;
static int bpp, bpp_b;          /* the engine's depth and bytes a pixel (16 for 15-bit pixels) */
static int bits_px;             /* the pixels' (15: a 5551 screen; else bpp) */
static surface scr, s1, s2, s3;
static unsigned seed = 1;
static int nops = 300;
static volatile uint8_t *vram;  /* the card's memory as the CPU reads it (the test's own mapping) */

#ifdef PM2TWOD_ATTACH
static const rg_device *dev;
static uint32_t dev_base;       /* the attached screen's offset in video memory: the device's offsets count from it */
static pm2_chip mine;           /* the test's chip (its map), kept while the attach has the layer */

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

/* The test's region 0 let go (the attach maps its own: one mapping at a time, whatever the DPMI host does with two
   of one range), and taken back after the detach */
static void let_go(void)
{
    mine = pm2;
    if (pm2.r0)
        sys_unmap_phys(pm2.r0, PM2_R0_MAP_BYTES);
    pm2.r0 = NULL;
}

static int take_back(void)
{
    pm2 = mine;
    pm2.r0 = (volatile uint32_t *)sys_map_phys(mine.r0_phys, PM2_R0_MAP_BYTES);
    pm2_fifo_forget();
    if (!pm2.r0)
        check("take-back", 0, "region 0 not mapped again: nothing more can run");
    return pm2.r0 ? 0 : -1;
}

/* (the drawing calls the device skipped since the last look: a target it couldn't address) */
static uint32_t skips_seen;
static uint32_t skips(void)
{
    uint32_t n, d;
    rg_3dlabs_attach_skips(&n, NULL);
    d = n - skips_seen, skips_seen = n;
    return d;
}
#endif

/* The drawing, through the layer (PM2TWOD) or the attached device's hooks alone (PATTACH). */
#ifdef PM2TWOD_ATTACH
#define D_FILL(x, y, w, h, v)                       dev->fill(x, y, w, h, v)
#define D_COPY(sx, sy, dx, dy, w, h)                dev->copy(sx, sy, dx, dy, w, h)
#define D_IMAGE(x, y, w, h, px, stride)             dev->image(x, y, w, h, px, stride)
#define D_MONO(x, y, w, h, b, stride, fg, bg, f)    dev->mono(x, y, w, h, b, stride, fg, bg, \
                                                              (f) ? RG_MONO_TRANSPARENT : 0)
#else
#define D_FILL(x, y, w, h, v)                       pm2_fill(x, y, w, h, v)
#define D_COPY(sx, sy, dx, dy, w, h)                pm2_copy(sx, sy, dx, dy, w, h)
#define D_IMAGE(x, y, w, h, px, stride)             pm2_image(x, y, w, h, px, stride)
#define D_MONO(x, y, w, h, b, stride, fg, bg, f)    pm2_mono(x, y, w, h, b, stride, fg, bg, \
                                                             (f) ? PM2_MONO_TRANSPARENT : 0u)
#endif

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}

static int rint_(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }

/* A pixel value of the depth (15 bits: 555, GLOS's; 24: a grey one time in four, the block fill's case) */
static uint32_t rpix(void)
{
    uint32_t v = (rnd(65536) << 16) ^ rnd(65536);
    if (bits_px == 24 && rnd(4) == 0)
        return (v & 0xFFu) * 0x010101u;
    return bits_px == 8 ? v & 0xFF : bits_px == 15 ? v & 0x7FFF : bits_px == 16 ? v & 0xFFFF
                        : bits_px == 24 ? v & 0xFFFFFF : v;
}

static void target(surface *t, int cx0, int cy0, int cx1, int cy1)
{
#ifdef PM2TWOD_ATTACH
    rg_surface r = rg_of(t);
    dev->target(&r);
    dev->clip(cx0, cy0, cx1, cy1);
#else
    if (pm2_set_target(t->off, t->pitch_b, bpp) < 0)
        say(NAME "-TARGET %s refused (off %lx pitch %d)", t->name, (unsigned long)t->off, t->pitch_b);
    pm2_set_clip(cx0, cy0, cx1, cy1);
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
    return bpp == 8 ? p[0] : bpp == 16 ? (uint32_t)(p[0] | p[1] << 8)
         : bpp == 24 ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16
                     : (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* The first pixel that differs, how many, their bounds */
static int differs(const surface *t, char *why, size_t n)
{
    static uint8_t row[MAX_W * 4];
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

static int check_case(const char *name)
{
    char why[200] = "";
    uint32_t err;
    int bad, synced;
#ifdef PM2TWOD_ATTACH
    const uint32_t skipped = skips();
    synced = dev->sync() == 0;
#else
    const uint32_t skipped = 0;
    synced = pm2_sync(2000000u) == 0;
#endif
    if (!synced) {
        check(name, 0, "the engine never came back from a Sync: the layer stops writing (dead)");
        return 0;
    }
    err = pm2_error_flags(1);
    bad = differs(&scr, why, sizeof why) || differs(&s1, why, sizeof why) || differs(&s2, why, sizeof why)
          || differs(&s3, why, sizeof why);
    check(name, !bad && !(err & 1u) && !skipped, "%s; ErrorFlags %08lx%s", bad ? why : "same", (unsigned long)err,
          skipped ? "; drawing calls SKIPPED by the device (a target it couldn't address)" : "");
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
#ifdef PM2TWOD_ATTACH
    rg_surface r = rg_of(from);
    dev->copy_from(&r, sx, sy, dx, dy, w, h);   /* (the hook can't refuse: a skip is counted, check_case says so) */
    sw_copy(&t->s, dx, dy, &from->s, sx, sy, w, h);
#else
    if (pm2_copy_from(from->off, from->pitch_b, sx, sy, dx, dy, w, h) == 0)
        sw_copy(&t->s, dx, dy, &from->s, sx, sy, w, h);
#endif
}

static uint8_t bits[64 * 1024];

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

static void whole_screen_shifts(void)
{
    target(&scr, 0, 0, SW, SH);                 /* the whole screen a line up, a line down, a column each way */
    D_COPY(0, 1, 0, 0, SW, SH - 1);
    sw_copy(&scr.s, 0, 0, &scr.s, 0, 1, SW, SH - 1);
    D_COPY(0, 0, 0, 1, SW, SH - 1);
    sw_copy(&scr.s, 0, 1, &scr.s, 0, 0, SW, SH - 1);
    D_COPY(1, 0, 0, 0, SW - 1, SH);
    sw_copy(&scr.s, 0, 0, &scr.s, 1, 0, SW - 1, SH);
    D_COPY(0, 0, 1, 0, SW - 1, SH);
    sw_copy(&scr.s, 1, 0, &scr.s, 0, 0, SW - 1, SH);
    D_COPY(3, 2, 0, 0, SW - 3, SH - 2);         /* (odd shifts: every packed alignment) */
    sw_copy(&scr.s, 0, 0, &scr.s, 3, 2, SW - 3, SH - 2);
    D_COPY(0, 0, 2, 1, SW - 2, SH - 1);
    sw_copy(&scr.s, 2, 1, &scr.s, 0, 0, SW - 2, SH - 1);
}

static void fills(const char *what, int flat)
{
    static const uint32_t greys[] = { 0x000000u, 0xFFFFFFu, 0xC0C0C0u, 0x808080u, 0x404040u };
    surface *ts[4] = { &scr, &s1, &s2, &s3 };
    char n[32];
    int i;
#ifndef PM2TWOD_ATTACH
    pm2_fill_flat(flat);
#else
    (void)flat;
#endif
    name_of(n, what);
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 4];
        random_clip(t);
        do_fill(t);
    }
    for (i = 0; bpp == 24 && i < 5; i++) {      /* (24 bits: the greys a block fill may do, large) */
        surface *t = ts[i % 4];
        const int x = rint_(-5, 40), y = rint_(-5, 40), w = rint_(1, t->w), h = rint_(1, t->h);
        target(t, 0, 0, t->w, t->h);
        D_FILL(x, y, w, h, greys[i]);
        sw_fill(&t->s, x, y, w, h, greys[i]);
    }
#ifndef PM2TWOD_ATTACH
    pm2_fill_flat(0);
#endif
    check_case(n);
}

static void copies(const char *what, int packed)
{
    surface *ts[4] = { &scr, &s1, &s2, &s3 };
    char n[32];
    int i;
#ifndef PM2TWOD_ATTACH
    pm2_copy_packed(packed);
#else
    (void)packed;
#endif
    name_of(n, what);
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 4];
        random_clip(t);
        do_copy(t);
    }
    whole_screen_shifts();
#ifndef PM2TWOD_ATTACH
    pm2_copy_packed(1);
#endif
    check_case(n);
}

static void images(const char *what, int src)
{
    surface *ts[4] = { &scr, &s1, &s2, &s3 };
    char n[32];
    int i;
#ifndef PM2TWOD_ATTACH
    pm2_image_source_data(src);
#else
    (void)src;
#endif
    name_of(n, what);
    for (i = 0; i < 30; i++) {
        surface *t = ts[i % 4];
        random_clip(t);
        do_image(t, 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_image(&scr, SW, 200);
#ifndef PM2TWOD_ATTACH
    pm2_image_source_data(0);
#endif
    check_case(n);
}

static void depth_cases(void)
{
    surface *ts[4] = { &scr, &s1, &s2, &s3 };
    char n[32];
    int i, k;

    fills("fill", 0);
#ifndef PM2TWOD_ATTACH
    fills("fill-flat", 1);
#endif
    copies("copy", 1);
#ifndef PM2TWOD_ATTACH
    if (bpp <= 16)                              /* (24 and 32: never packed, "copy" is the plain one) */
        copies("copy-plain", 0);
#endif

    name_of(n, "copy-from");
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 4], *f = ts[(i + 1 + (int)rnd(3)) % 4];
        random_clip(t);
        do_copy_from(t, f);
    }
    target(&s3, 0, 0, s3.w, s3.h);              /* (s1 and s3 share their width: one rectangle) */
    do_copy_from(&s3, &s1);
    target(&s2, 0, 0, s2.w, s2.h);              /* (another width: a rectangle a row) */
    do_copy_from(&s2, &scr);
    check_case(n);

    name_of(n, "mono");
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 4];
        random_clip(t);
        do_mono(t, 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_mono(&scr, 600, 300);
    check_case(n);

    images("image", 0);
#ifndef PM2TWOD_ATTACH
    images("image-src", 1);
#endif

    name_of(n, "mixed");
    for (i = 0; i < nops; i++) {
        surface *t = ts[rnd(4)];
        random_clip(t);
        k = (int)rnd(5);
        if (k == 0)
            do_fill(t);
        else if (k == 1)
            do_copy(t);
        else if (k == 2)
            do_copy_from(t, ts[rnd(4)]);
        else if (k == 3)
            do_mono(t, 0, 0);
        else
            do_image(t, 0, 0);
    }
    check_case(n);
}

static void place(surface *t, const char *name, uint32_t off, int w, int h, int pitch_px)
{
    t->name = name;
    t->off = off;
    t->w = w, t->h = h, t->pitch_b = pitch_px * bpp_b;
    t->s.mem = shadow + off;
    t->s.pitch_px = pitch_px;
    t->s.bpp = bpp;
}

#ifdef PM2TWOD_ATTACH
/* The screen at scr attached as GLOS will attach its desktop: by its address in an aperture, pitch, size and depth,
   the card's memory left to the attach. 0, or -1 (the depth's cases not run). */
static int attach_screen(uint32_t aperture)
{
    char n[32];
    rg_attach a;
    rg_caps c;
    rg_info inf;
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.phys = aperture + scr.off;
    a.fb = (void *)(vram + scr.off);
    a.pitch_bytes = (uint32_t)scr.pitch_b;
    a.width = SW;
    a.height = SH;
    a.bpp = (uint32_t)bits_px;
    a.vram_bytes = 0;
    dev_base = scr.off;
    name_of(n, "attach");
    let_go();
    if (!(dev = rg_3dlabs_attach(&a))) {
        check(n, 0, "refused: %s", rg_3dlabs_attach_why());
        (void)take_back();
        return -1;
    }
    skips_seen = 0;
    dev->caps(&c);
    dev->info(&inf);
    if (c.vram_bytes != mine.vram_bytes || !dev->target || !dev->clip || !dev->fill || !dev->copy || !dev->copy_from
        || !dev->image || !dev->mono || !dev->sync || !dev->idle || !pm2.r0 || pm2.fb) {
        check(n, 0, "%s, %lu KB by MemConfig (the layer's map: %lu), hooks %d%d%d%d%d%d%d%d, region 0 %s, frame buffer "
              "%s", inf.chip_name, (unsigned long)(c.vram_bytes >> 10), (unsigned long)(mine.vram_bytes >> 10),
              !!dev->target, !!dev->clip, !!dev->fill, !!dev->copy, !!dev->copy_from, !!dev->image, !!dev->mono,
              !!dev->sync, pm2.r0 ? "mapped" : "NOT mapped", pm2.fb ? "mapped (it shouldn't be)" : "not mapped");
        rg_3dlabs_detach();
        (void)take_back();
        return -1;
    }
    check(n, 1, "%s %04x rev %02x, at %08lx (%s +%lu), pitch %d, %lu KB by MemConfig, FIFO room %u, flags %x",
          inf.chip_name, inf.device_id, inf.revision, (unsigned long)a.phys,
          aperture == mine.fb_phys ? "BAR2" : "BAR1", (unsigned long)dev_base, scr.pitch_b,
          (unsigned long)(c.vram_bytes >> 10), inf.fifo_depth, dev->flags);
    return 0;
}

/* A surface the engine can't address (600 pixels wide: no such width in TI's table) made the target: the fill skipped
   and counted, nothing drawn; then the screen again */
static void bad_target(void)
{
    char n[32], why[200] = "";
    rg_surface r = rg_of(&s2);
    uint32_t sk0, rf0, sk1, rf1;
    int bad;
    name_of(n, "bad-target");
    rg_3dlabs_attach_skips(&sk0, &rf0);
    r.pitch_bytes = 600 * bpp_b, r.width = 500, r.height = 10;
    dev->target(&r);
    dev->fill(0, 0, 100, 10, rpix());
    rg_3dlabs_attach_skips(&sk1, &rf1);
    skips_seen = sk1;
    target(&scr, 0, 0, SW, SH);
    (void)dev->sync();
    bad = differs(&scr, why, sizeof why) || differs(&s1, why, sizeof why) || differs(&s2, why, sizeof why)
          || differs(&s3, why, sizeof why);
    check(n, sk1 == sk0 + 1 && rf1 == rf0 + 1 && !bad, "a 600-pixel pitch: %lu call skipped, %lu target refused; %s",
          (unsigned long)(sk1 - sk0), (unsigned long)(rf1 - rf0), bad ? why : "nothing drawn");
    if (bad)
        memcpy(shadow, (const void *)vram, used);
}

/* The RAMDAC's cursor through the hooks: the image, the colours, a place and shown; the registers read back (the
   detach must hide it) */
static void cursor_case(void)
{
    static uint8_t and_mask[512], xor_mask[512];
    uint8_t ctl;
    unsigned xl, xh, yl, yh;
    int i;
    for (i = 0; i < 512; i++)
        and_mask[i] = (i % 8) < 2 ? 0x00 : 0xFF, xor_mask[i] = (i / 8) % 2 ? 0xF0 : 0x0F;
    if (dev->cursor_load(0, and_mask, xor_mask) != 0) {
        check("cursor-16", 0, "cursor_load refused");
        return;
    }
    dev->cursor_colours(0xFF0000u, 0x00FF00u);
    dev->cursor_move(100, 50);
    dev->cursor_show(1);
    ctl = pm2_dac_read(PM2_DAC_CURSOR_CONTROL);
    xl = pm2_rd(PM2_R0_DAC_CURSOR_XL) & 0xFF, xh = pm2_rd(PM2_R0_DAC_CURSOR_XH) & 7;
    yl = pm2_rd(PM2_R0_DAC_CURSOR_YL) & 0xFF, yh = pm2_rd(PM2_R0_DAC_CURSOR_YH) & 7;
    check("cursor-16", (ctl & 0x43) == (PM2_CURSOR_XGA | PM2_CURSOR_64) && (xh << 8 | xl) == 164
          && (yh << 8 | yl) == 114, "RAMDAC 06h %02x (XGA, 64x64: 42), position %u,%u (the corner + 64: 164,114); "
          "shown until the detach", ctl, xh << 8 | xl, yh << 8 | yl);
}

static void detach_screen(void)
{
    char n[32];
    uint32_t sk, rf;
    const int idle = dev->idle();
    int mapped;
    uint8_t ctl;
    rg_3dlabs_attach_skips(&sk, &rf);
    rg_3dlabs_detach();
    rg_3dlabs_detach();                         /* (safe twice) */
    mapped = pm2.r0 != NULL;
    dev = 0;
    if (take_back() != 0)
        return;
    ctl = pm2_dac_read(PM2_DAC_CURSOR_CONTROL);
    name_of(n, "detach");
    check(n, idle && !mapped && !(ctl & 3) && !strcmp(rg_3dlabs_attach_why(), "detached"),
          "idle %d, its region 0 %s, the cursor %s (06h %02x), %s; %lu calls skipped, %lu targets refused while "
          "attached (the bad target's: 1 and 1)", idle, mapped ? "STILL MAPPED" : "let go", (ctl & 3) ? "SHOWN" :
          "hidden", ctl, rg_3dlabs_attach_why(), (unsigned long)sk, (unsigned long)rf);
}

/* Screens the attach must refuse (the test's region 0 let go meanwhile: some map their own to look) */
static void refusals(void)
{
    static const struct { uint32_t off, pitch, bpp, w; int ap; const char *what; } bad[] = {
        { 0, 1280, 12, 640, 2, "12 bits" },
        { 0, 1200, 16, 600, 2, "a 600-pixel pitch (not in TI's table)" },
        { 0, 1278, 16, 639, 2, "a pitch not of whole pixels" },
        { 0, 1280, 16, 641, 2, "a pitch short of the width" },
        { 4, 1280, 16, 640, 2, "a screen not 8-byte aligned" },
        { 8, 1920, 24, 640, 2, "a 24-bit screen not a whole pixel from the memory's start" },
        { 0, 4096, 16, 2100, 2, "a screen past 2048 pixels" },
        { 0x380000u, 1280, 16, 640, 2, "a screen past the card's memory" },
        { 0, 1280, 16, 640, 0, "an address in no aperture (region 0's)" },
    };
    rg_attach a;
    unsigned i;
    char why[200] = "";
    int ok = 1;
    let_go();
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        memset(&a, 0, sizeof a);
        a.size = sizeof a;
        a.phys = (bad[i].ap ? mine.fb_phys : mine.r0_phys) + bad[i].off;
        a.fb = (void *)vram;
        a.pitch_bytes = bad[i].pitch;
        a.width = bad[i].w, a.height = SH, a.bpp = bad[i].bpp;
        if (rg_3dlabs_attach(&a)) {
            snprintf(why, sizeof why, "%s attached", bad[i].what);
            rg_3dlabs_detach();
            ok = 0;
            break;
        }
        say(NAME "-REFUSED %s: %s", bad[i].what, rg_3dlabs_attach_why());
    }
    if (take_back() != 0)
        ok = 0;
    check("refuse", ok, "%s", ok ? "bpp, pitches, alignment, size, memory, an address elsewhere" : why);
}
#endif

static int depth(int b)
{
    const struct pm2_mode *m;
    char n[32];
    uint32_t off, base = 0;
#ifdef PM2TWOD_ATTACH
    uint32_t aperture = mine.fb_phys;
#endif
    bits_px = b, bpp = b == 15 ? 16 : b, bpp_b = bpp / 8;
    name_of(n, "mode");
    say(NAME "-STEP mode %dx%dx%d%s", SW, SH, b, own_modes ? " by pm2_own_set" : "");
    if (own_modes) {
        struct hal_timing t;
        uint32_t khz = 0;
        const char *why = "no DMT timing";
        if (hal_timing_dmt((unsigned)SW, (unsigned)SH, 60, 0, &t) != 0
            || pm2_own_set(&t, (unsigned)b, pm2_width_pp((unsigned)SW, NULL), &khz, &why) != 0 || !(m = pm2_current())) {
            check(n, 0, "pm2_own_set %dx%dx%d refused: %s (the PLL's lock %lu us)", SW, SH, b, why,
                  (unsigned long)pm2_lock_us);
            return 0;
        }
        say(NAME "-OWN %dx%dx%d: pixel clock %lu kHz, pitch %u bytes, video memory kept %lu", SW, SH, b,
            (unsigned long)khz, m->pitch_bytes, (unsigned long)pm2_vram_saved);
    } else if (pm2_set_mode((unsigned)SW, (unsigned)SH, (unsigned)b) < 0 || !(m = pm2_current())) {
        check(n, 0, "no %dx%dx%d mode (the PLL's lock %lu us, the engine %s)", SW, SH, b, (unsigned long)pm2_lock_us,
              pm2_dead ? "dead" : "alive");
        return 0;
    }
#ifdef PM2TWOD_ATTACH
    if (b == 15 || b == 24 || b == 32) {        /* (the screen 192 KB in: an attach at a place not the start) */
        base = 0x30000u;
        if (pm2_set_start(base) < 0)
            say(NAME "-START %lx refused", (unsigned long)base);
        if (b == 32)
            aperture = mine.ap1_phys;           /* (and BAR1's aperture, the same memory) */
    }
#endif
    check(n, 1, "pitch %u bytes, PLL %02x %02x %02x locked in %lu us, colour mode %02x, the screen at %lx",
          m->pitch_bytes, m->pll.m, m->pll.n, m->pll.p | PM2_PLL_ENABLE, (unsigned long)pm2_lock_us, m->colour_mode,
          (unsigned long)base);
    /* The screen, then three surfaces off it. */
    off = base + m->pitch_bytes * SH;
    place(&scr, "screen", base, SW, SH, (int)m->pitch_px);
    place(&s1, "s1", off, 300, 200, 320);
    off += 320u * (uint32_t)bpp_b * 200u;
    place(&s2, "s2", off, 500, 120, 512);
    off += 512u * (uint32_t)bpp_b * 120u;
    place(&s3, "s3", off, 200, 100, 320);
    used = off + 320u * (uint32_t)bpp_b * 100u;
    if (used > pm2.vram_bytes) {
        name_of(n, "fit");
        check(n, 0, "the screen and its three surfaces (%lu bytes) don't fit the card's %lu", (unsigned long)used,
              (unsigned long)pm2.vram_bytes);
        return 0;
    }
    say(NAME "-SURFACES screen %lx (640), s1 %lx (320), s2 %lx (512), s3 %lx (320); %lu bytes in use",
        (unsigned long)scr.off, (unsigned long)s1.off, (unsigned long)s2.off, (unsigned long)s3.off,
        (unsigned long)used);
    memset((void *)vram, 0, used);
    memset(shadow, 0, used);
#ifdef PM2TWOD_ATTACH
    if (attach_screen(aperture) != 0)
        return 0;
    depth_cases();
    bad_target();
    if (b == 16)
        cursor_case();
    detach_screen();
#else
    depth_cases();
#endif
    return 1;
}

int main(int argc, char **argv)
{
    int i, d8 = 0, d15 = 0, d16 = 0, d24 = 0, d32 = 0;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "8")) d8 = 1;
        else if (!strcmp(argv[i], "15")) d15 = 1;
        else if (!strcmp(argv[i], "16")) d16 = 1;
        else if (!strcmp(argv[i], "24")) d24 = 1;
        else if (!strcmp(argv[i], "32")) d32 = 1;
        else if (!strncmp(argv[i], "ops=", 4)) nops = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "seed=", 5)) seed = (unsigned)atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "size=", 5)) sscanf(argv[i] + 5, "%dx%d", &SW, &SH);
        else if (!strcmp(argv[i], "own")) own_modes = 1;
    }
    if (SW < 640 || SW > MAX_W || SH < 480 || SH > 2048)
        SW = 640, SH = 480;
#ifdef PM2TWOD_ATTACH
    if (!d8 && !d15 && !d16 && !d24 && !d32)
        d8 = d15 = d16 = d24 = d32 = 1;
    hx_init(1, argv, "pattach");                /* (its own arguments only) */
#else
    if (!d8 && !d15 && !d16 && !d24 && !d32)
        d8 = d16 = d32 = 1;
    hx_init(1, argv, "pm2twod");                /* (its own arguments only) */
#endif
    if (pm2u_start(NAME) < 0)
        finish(1);
    vram = pm2.fb;
    shadow = malloc(4u << 20);
    if (!shadow) {
        check("shadow", 0, "no 4 MB for the copy of video memory");
        pm2_unmap();
        finish(1);
    }
#ifdef PM2TWOD_ATTACH
    mine = pm2;
    refusals();
#endif
    if (d8 && !pm2_dead)
        depth(8);
    if (d15 && !pm2_dead)
        depth(15);
    if (d16 && !pm2_dead)
        depth(16);
    if (d24 && !pm2_dead)
        depth(24);
    if (d32 && !pm2_dead)
        depth(32);
    pm2u_end(1);
    finish(0);
    return 0;
}
