/* pm2twod.c - PM2TWOD: the 3Dlabs Permedia 2 layer's 2D drawing through the rectangle primitive (docs/permedia2.md,
 * PM1; STWOD's twin, tests/savage/stwod.c): at each depth it draws with each primitive on the screen (640x480) and on
 * three surfaces off it, draws the same with the software model (tests/hal/sw2d.c) in a copy of video memory, and
 * compares the two byte for byte. Every buffer's width is one of TI's table's: the screen 640, s1 and s3 320 (copies
 * between them one rectangle), s2 512 (copies to and from it a rectangle a row). Each way the layer has of doing a
 * thing is tried: fills by block writes and by a flat colour, copies packed (8 and 16 bits) and a pixel at a time,
 * images through the Color register and through FBSourceData.
 *
 *   PM2TWOD [8] [16] [32] [ops=N] [seed=N]
 *
 * HX-TEST lines (BPP the depth): map, mode-BPP, fill-BPP (block), fill-flat-BPP, copy-BPP (packed at 8 and 16),
 * copy-plain-BPP, copy-from-BPP, mono-BPP, image-BPP (Color), image-src-BPP (FBSourceData), mixed-BPP (the
 * defaults), restore. A failure names the first pixel that differs, how many do, and their bounding box; ErrorFlags
 * (bit 0: a write into a full FIFO) after each case. Lines also in <out>\PM2TWOD.TXT. */
#include "pm2util.h"
#include "sw2d.h"
#include <stdlib.h>

#define SW 640
#define SH 480

typedef struct {
    const char *name;
    uint32_t off;               /* in video memory, a multiple of 8 */
    int w, h, pitch_b;          /* the pitch a width of TI's table */
    sw_surf s;
} surface;

static uint8_t *shadow;         /* video memory [0, used) as it should be */
static uint32_t used;
static int bpp, bpp_b;
static surface scr, s1, s2, s3;
static unsigned seed = 1;
static int nops = 300;

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}

static int rint_(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }

static uint32_t rpix(void)
{
    uint32_t v = (rnd(65536) << 16) ^ rnd(65536);
    return bpp == 8 ? v & 0xFF : bpp == 16 ? v & 0xFFFF : v;
}

static void target(surface *t, int cx0, int cy0, int cx1, int cy1)
{
    if (pm2_set_target(t->off, t->pitch_b, bpp) < 0)
        say("PM2TWOD-TARGET %s refused (off %lx pitch %d)", t->name, (unsigned long)t->off, t->pitch_b);
    pm2_set_clip(cx0, cy0, cx1, cy1);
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
                                       : (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16
                                         | (uint32_t)p[3] << 24;
}

/* The first pixel that differs, how many, their bounds */
static int differs(const surface *t, char *why, size_t n)
{
    static uint8_t row[SW * 4];
    int y, x, count = 0, fx = -1, fy = -1, x0 = 1 << 20, y0 = 1 << 20, x1 = -1, y1 = -1;
    uint32_t got = 0, want = 0;
    for (y = 0; y < t->h; y++) {
        const uint8_t *b = shadow + t->off + (long)y * t->pitch_b;
        memcpy(row, (const void *)(pm2.fb + t->off + (uint32_t)y * (uint32_t)t->pitch_b), (size_t)(t->w * bpp_b));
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
    int bad;
    if (pm2_sync(2000000u) < 0) {
        check(name, 0, "the engine never came back from a Sync: the layer stops writing (dead)");
        return 0;
    }
    err = pm2_error_flags(1);
    bad = differs(&scr, why, sizeof why) || differs(&s1, why, sizeof why) || differs(&s2, why, sizeof why)
          || differs(&s3, why, sizeof why);
    check(name, !bad && !(err & 1u), "%s; ErrorFlags %08lx", bad ? why : "same", (unsigned long)err);
    if (bad)                                    /* the next case starts from what the card has */
        memcpy(shadow, (const void *)pm2.fb, used);
    return !bad;
}

static void name_of(char *out, const char *what) { sprintf(out, "%s-%d", what, bpp); }

static void do_fill(surface *t)
{
    int x = rint_(-20, t->w), y = rint_(-20, t->h), w = rint_(1, 200), h = rint_(1, 150);
    uint32_t v = rpix();
    pm2_fill(x, y, w, h, v);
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
    pm2_copy(sx, sy, dx, dy, w, h);
    sw_copy(&t->s, dx, dy, &t->s, sx, sy, w, h);
}

static void do_copy_from(surface *t, surface *from)
{
    int w = rint_(1, from->w), h = rint_(1, from->h);
    int sx = rint_(0, from->w - w), sy = rint_(0, from->h - h), dx = rint_(-10, t->w - 1), dy = rint_(-10, t->h - 1);
    if (pm2_copy_from(from->off, from->pitch_b, sx, sy, dx, dy, w, h) == 0)
        sw_copy(&t->s, dx, dy, &from->s, sx, sy, w, h);
}

static uint8_t bits[64 * 1024];

static void do_mono(surface *t, int w, int h)
{
    static const int widths[] = { 1, 7, 8, 9, 16, 31, 32, 33, 63, 64, 65, 100, 200 };
    int stride, x, y, i;
    unsigned flags = rnd(2) ? PM2_MONO_TRANSPARENT : 0;
    uint32_t fg = rpix(), bg = rpix();
    if (!w)
        w = widths[rnd(sizeof widths / sizeof widths[0])], h = rint_(1, 40);
    stride = (w + 7) / 8 + (int)rnd(3);
    for (i = 0; i < stride * h; i++)
        bits[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    pm2_mono(x, y, w, h, bits, stride, fg, bg, flags);
    sw_mono(&t->s, x, y, w, h, bits, stride, fg, bg, flags & PM2_MONO_TRANSPARENT);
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
    pm2_image(x, y, w, h, px, w * bpp_b);
    sw_image(&t->s, x, y, w, h, px, w * bpp_b);
    free(px);
}

static void whole_screen_shifts(void)
{
    target(&scr, 0, 0, SW, SH);                 /* the whole screen a line up, a line down, a column each way */
    pm2_copy(0, 1, 0, 0, SW, SH - 1);
    sw_copy(&scr.s, 0, 0, &scr.s, 0, 1, SW, SH - 1);
    pm2_copy(0, 0, 0, 1, SW, SH - 1);
    sw_copy(&scr.s, 0, 1, &scr.s, 0, 0, SW, SH - 1);
    pm2_copy(1, 0, 0, 0, SW - 1, SH);
    sw_copy(&scr.s, 0, 0, &scr.s, 1, 0, SW - 1, SH);
    pm2_copy(0, 0, 1, 0, SW - 1, SH);
    sw_copy(&scr.s, 1, 0, &scr.s, 0, 0, SW - 1, SH);
    pm2_copy(3, 2, 0, 0, SW - 3, SH - 2);       /* (odd shifts: every packed alignment) */
    sw_copy(&scr.s, 0, 0, &scr.s, 3, 2, SW - 3, SH - 2);
    pm2_copy(0, 0, 2, 1, SW - 2, SH - 1);
    sw_copy(&scr.s, 2, 1, &scr.s, 0, 0, SW - 2, SH - 1);
}

static void fills(const char *what, int flat)
{
    surface *ts[4] = { &scr, &s1, &s2, &s3 };
    char n[32];
    int i;
    pm2_fill_flat(flat);
    name_of(n, what);
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 4];
        random_clip(t);
        do_fill(t);
    }
    pm2_fill_flat(0);
    check_case(n);
}

static void copies(const char *what, int packed)
{
    surface *ts[4] = { &scr, &s1, &s2, &s3 };
    char n[32];
    int i;
    pm2_copy_packed(packed);
    name_of(n, what);
    for (i = 0; i < 40; i++) {
        surface *t = ts[i % 4];
        random_clip(t);
        do_copy(t);
    }
    whole_screen_shifts();
    pm2_copy_packed(1);
    check_case(n);
}

static void images(const char *what, int src)
{
    surface *ts[4] = { &scr, &s1, &s2, &s3 };
    char n[32];
    int i;
    pm2_image_source_data(src);
    name_of(n, what);
    for (i = 0; i < 30; i++) {
        surface *t = ts[i % 4];
        random_clip(t);
        do_image(t, 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_image(&scr, SW, 200);
    pm2_image_source_data(0);
    check_case(n);
}

static void depth_cases(void)
{
    surface *ts[4] = { &scr, &s1, &s2, &s3 };
    char n[32];
    int i, k;

    fills("fill", 0);
    fills("fill-flat", 1);
    copies("copy", 1);
    if (bpp < 32)
        copies("copy-plain", 0);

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
    images("image-src", 1);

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

static int depth(int b)
{
    const struct pm2_mode *m;
    char n[32];
    uint32_t off;
    bpp = b, bpp_b = b / 8;
    name_of(n, "mode");
    say("PM2TWOD-STEP mode %dx%dx%d", SW, SH, b);
    if (pm2_set_mode(SW, SH, (unsigned)b) < 0 || !(m = pm2_current())) {
        check(n, 0, "no %dx%dx%d mode (the PLL's lock %lu us, the engine %s)", SW, SH, b, (unsigned long)pm2_lock_us,
              pm2_dead ? "dead" : "alive");
        return 0;
    }
    check(n, 1, "pitch %u bytes, PLL %02x %02x %02x locked in %lu us", m->pitch_bytes, m->pll.m, m->pll.n,
          m->pll.p | PM2_PLL_ENABLE, (unsigned long)pm2_lock_us);
    /* The screen, then three surfaces off it. */
    off = m->pitch_bytes * SH;
    place(&scr, "screen", 0, SW, SH, (int)m->pitch_px);
    place(&s1, "s1", off, 300, 200, 320);
    off += 320u * (uint32_t)bpp_b * 200u;
    place(&s2, "s2", off, 500, 120, 512);
    off += 512u * (uint32_t)bpp_b * 120u;
    place(&s3, "s3", off, 200, 100, 320);
    used = off + 320u * (uint32_t)bpp_b * 100u;
    say("PM2TWOD-SURFACES screen 0 (640), s1 %lx (320), s2 %lx (512), s3 %lx (320); %lu bytes in use",
        (unsigned long)s1.off, (unsigned long)s2.off, (unsigned long)s3.off, (unsigned long)used);
    memset((void *)pm2.fb, 0, used);
    memset(shadow, 0, used);
    depth_cases();
    return 1;
}

int main(int argc, char **argv)
{
    int i, d8 = 0, d16 = 0, d32 = 0;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "8")) d8 = 1;
        else if (!strcmp(argv[i], "16")) d16 = 1;
        else if (!strcmp(argv[i], "32")) d32 = 1;
        else if (!strncmp(argv[i], "ops=", 4)) nops = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "seed=", 5)) seed = (unsigned)atoi(argv[i] + 5);
    }
    if (!d8 && !d16 && !d32)
        d8 = d16 = d32 = 1;
    hx_init(1, argv, "pm2twod");                /* (its own arguments only) */
    if (pm2u_start("PM2TWOD") < 0)
        finish(1);
    shadow = malloc(4u << 20);
    if (!shadow) {
        check("shadow", 0, "no 4 MB for the copy of video memory");
        pm2_unmap();
        finish(1);
    }
    if (d8)
        depth(8);
    if (d16 && !pm2_dead)
        depth(16);
    if (d32 && !pm2_dead)
        depth(32);
    pm2u_end(1);
    finish(0);
    return 0;
}
