/* pm2fill.c - PM2FILL: where the Permedia 2's time goes. The layer's 3D (pm2/tri.h) timed case by case at 640x480x16:
 * big triangles (two a 512 x 384 quad, drawn 16 times) flat, Gouraud, with depth (plain and patched), textured
 * (NEAREST and LINEAR, 1:1, minified 4:1, in perspective; RGB565, ARGB8888, CI8 through the LUT; minified with
 * TextureMapFormat's subpatch mode as well, its picture wrong, its time right), blended, fogged, all of it; tiny
 * triangles (the set-up's rate, the host's share); the host's own costs: words into the FIFO, InFIFOSpace reads.
 * Each line: pixels or triangles a second, the host's polls of InFIFOSpace meanwhile (polls near zero: the host was
 * the limit; many: the chip was). DOS-GL's GLQuake ran 5.95 fps on 2026-12-13 with ~1.3 million polls a second: this
 * says which part of the chip's work costs.
 *
 *   PM2FILL [reps=N] [only=CASE] [mclk=MHZ]    (mclk: the system clock raised for the cases, 83 at most; put back)
 *
 * Cases: flat gouraud z z-patch tex-near tex-lin tex-lin-min4 tex-lin-min4-sp tex-lin-persp tex-8888 tex-ci8 tex-z
 * tex-z-patch blend fog all all-zpatch all-backoff all-burst tiny tiny-tex-z host
 *
 * Writes: the layer's (pm2.h, pm2/tri.h); the screen, the localbuffer and a texture at 2 MB. Put back at the end. */
#include "pm2util.h"
#include "pm2/tri.h"
#include <stdlib.h>

#define W 640
#define H 480
#define ZOFF (1u << 20)
#define TOFF (2u << 20)

static const char *only;
static int reps = 16;
static unsigned mclk_mhz;                       /* mclk=N: the system clock raised to N MHz (83 at most) for the cases */
static int want(const char *s) { return !only || !strcmp(only, s); }

typedef struct {
    const char *name;
    int tex;                            /* -1 none, else PM2_TF_* (256 x 256) */
    int linear, persp, z, zpatch, blend, fog, subpatch, smooth;
    float texels;                       /* texels a pixel across (1: 1:1, 4: minified 4:1) */
} fill_case;

static uint32_t lut_grey[256];

static int p3_sync_ok(const char *what)
{
    if (pm2_3d_sync() < 0) {
        check(what, 0, "the engine stopped (a bounded wait ran out): InFIFOSpace %lu FIFODiscon %08lx DMACount %08lx "
              "ErrorFlags %08lx; nothing more is sent", (unsigned long)pm2_rd(PM2_R0_IN_FIFO_SPACE),
              (unsigned long)pm2_rd(PM2_R0_FIFO_DISCON), (unsigned long)pm2_rd(PM2_R0_DMA_COUNT),
              (unsigned long)pm2_rd(PM2_R0_ERROR_FLAGS));
        return 0;
    }
    return 1;
}

static int load_texture(int fmt)
{
    static uint8_t *buf;
    pm2_texture t;
    int x, y;
    if (!buf && !(buf = (uint8_t *)malloc(256 * 256 * 4)))
        return -1;
    memset(&t, 0, sizeof t);
    t.base = TOFF, t.fmt = fmt, t.lw = t.lh = 8;
    for (y = 0; y < 256; y++)
        for (x = 0; x < 256; x++) {
            const unsigned v = (unsigned)((x ^ y) & 255), i = (unsigned)(y * 256 + x);
            if (fmt == PM2_TF_8888)
                ((uint32_t *)buf)[i] = 0xFF000000u | v << 16 | (255 - v) << 8 | (v >> 1);
            else if (fmt == PM2_TF_CI8)
                buf[i] = (uint8_t)v;
            else
                ((uint16_t *)buf)[i] = (uint16_t)((v >> 3) << 11 | ((255 - v) >> 2) << 5 | (v >> 4));
        }
    return pm2_tex_load(&t, buf);
}

static pm2_vertex vx(float x, float y, float q, float u, float v, uint32_t argb, float f)
{
    pm2_vertex p;
    p.x = x, p.y = y, p.z = 0.5f, p.q = q, p.argb = argb, p.f = f, p.u = u, p.v = v;
    return p;
}

/* The case: its state set, then its quads drawn reps times between two Syncs */
static void run_case(const fill_case *c)
{
    const float x0 = 64, y0 = 48, x1 = 576, y1 = 432, s = c->texels * 512.0f / 256.0f;
    pm2_vertex a, b, cc, d;
    pm2_texture t;
    uint32_t polls0, words0, t0, us;
    double pixels, mpix;
    int i;
    if (!want(c->name) || pm2_dead)
        return;
    pm2_3d_lb_patch = c->zpatch, pm2_3d_tex_subpatch = c->subpatch;
    pm2_3d_smooth(c->smooth);
    pm2_3d_depth(c->z, PM2_Z_LEQUAL, c->z);
    pm2_3d_clear_rect(0, 0, W, H, 1, 0, 0xFFFF, c->z, 0xFFFF, 0xFFFF);
    pm2_3d_blend(c->blend, PM2_BLEND_TI_BLEND);
    pm2_3d_fog(c->fog, 0x406080u);
    if (c->tex >= 0) {
        if (load_texture(c->tex) < 0) {
            check(c->name, 0, "the texture couldn't be written");
            return;
        }
        if (c->tex == PM2_TF_CI8)
            pm2_3d_lut(0, lut_grey, 256);
        memset(&t, 0, sizeof t);
        t.base = TOFF, t.fmt = c->tex, t.lw = t.lh = 8, t.linear = c->linear, t.lut = c->tex == PM2_TF_CI8;
        t.wrap_s = t.wrap_t = PM2_WRAP_REPEAT, t.env = PM2_ENV_MODULATE;
        pm2_3d_texture(&t);
    } else
        pm2_3d_texture(NULL);
    /* (in perspective: the far edge four times as deep, q 1 to 0.25) */
    a = vx(x0, y0, c->persp ? 0.25f : 1, 0, 0, 0x80FFFFFFu, 0.3f);
    b = vx(x1, y0, c->persp ? 0.25f : 1, s, 0, 0x80FF8040u, 0.3f);
    cc = vx(x1, y1, 1, s, s * (y1 - y0) / (x1 - x0), 0x804080FFu, 1.0f);
    d = vx(x0, y1, 1, 0, s * (y1 - y0) / (x1 - x0), 0x8040FF40u, 1.0f);
    if (!p3_sync_ok(c->name))
        return;
    polls0 = pm2_wait_polls, words0 = pm2_3d_words;
    t0 = sys_time_us();
    for (i = 0; i < reps && !pm2_dead; i++) {
        (void)pm2_tri(&a, &b, &cc);
        (void)pm2_tri(&a, &cc, &d);
    }
    if (!p3_sync_ok(c->name))
        return;
    us = sys_time_us() - t0;
    pixels = (double)reps * (x1 - x0) * (y1 - y0);
    mpix = us ? pixels / us : 0;
    say("PM2FILL-RATE case=%s mpix_s=%.2f ms=%.1f pixels=%.0f polls=%lu words=%lu", c->name, mpix, us / 1000.0, pixels,
        (unsigned long)(pm2_wait_polls - polls0), (unsigned long)(pm2_3d_words - words0));
    check(c->name, us > 0, "%.2f Mpixels a second (%d quads of 512 x 384 in %.1f ms)", mpix, reps, us / 1000.0);
    pm2_3d_lb_patch = 0, pm2_3d_tex_subpatch = 0;
}

static const fill_case cases[] = {
    { "flat",            -1,          0, 0, 0, 0, 0, 0, 0, 0, 1 },
    { "gouraud",         -1,          0, 0, 0, 0, 0, 0, 0, 1, 1 },
    { "z",               -1,          0, 0, 1, 0, 0, 0, 0, 1, 1 },
    { "z-patch",         -1,          0, 0, 1, 1, 0, 0, 0, 1, 1 },
    { "tex-near",        PM2_TF_565,  0, 0, 0, 0, 0, 0, 0, 1, 1 },
    { "tex-lin",         PM2_TF_565,  1, 0, 0, 0, 0, 0, 0, 1, 1 },
    { "tex-lin-min4",    PM2_TF_565,  1, 0, 0, 0, 0, 0, 0, 1, 4 },
    { "tex-lin-min4-sp", PM2_TF_565,  1, 0, 0, 0, 0, 0, 1, 1, 4 },
    { "tex-lin-persp",   PM2_TF_565,  1, 1, 0, 0, 0, 0, 0, 1, 1 },
    { "tex-8888",        PM2_TF_8888, 1, 0, 0, 0, 0, 0, 0, 1, 1 },
    { "tex-ci8",         PM2_TF_CI8,  1, 0, 0, 0, 0, 0, 0, 1, 1 },
    { "tex-z",           PM2_TF_565,  1, 1, 1, 0, 0, 0, 0, 1, 1 },
    { "tex-z-patch",     PM2_TF_565,  1, 1, 1, 1, 0, 0, 0, 1, 1 },
    { "blend",           PM2_TF_565,  1, 0, 0, 0, 1, 0, 0, 1, 1 },
    { "fog",             PM2_TF_565,  1, 0, 0, 0, 0, 1, 0, 1, 1 },
    { "all",             PM2_TF_565,  1, 1, 1, 0, 1, 1, 0, 1, 1 },
    { "all-zpatch",      PM2_TF_565,  1, 1, 1, 1, 1, 1, 0, 1, 1 },
};

/* Small triangles: the set-up's rate and the host's (each 4 x 4 pixels, Gouraud, then textured with depth) */
static void tiny_case(const char *name, int textured)
{
    const int n = 20000;
    uint32_t polls0, words0, t0, us;
    int i;
    if (!want(name) || pm2_dead)
        return;
    pm2_3d_blend(0, 0), pm2_3d_fog(0, 0);
    pm2_3d_depth(textured, PM2_Z_LEQUAL, textured);
    if (textured) {
        pm2_texture t;
        memset(&t, 0, sizeof t);
        t.base = TOFF, t.fmt = PM2_TF_565, t.lw = t.lh = 8, t.linear = 1, t.wrap_s = t.wrap_t = PM2_WRAP_REPEAT;
        (void)load_texture(PM2_TF_565);
        pm2_3d_texture(&t);
    } else
        pm2_3d_texture(NULL);
    if (!p3_sync_ok(name))
        return;
    polls0 = pm2_wait_polls, words0 = pm2_3d_words;
    t0 = sys_time_us();
    for (i = 0; i < n && !pm2_dead; i++) {
        const float x = (float)(16 + (i * 37) % 600), y = (float)(16 + (i * 53) % 440);
        pm2_vertex a = vx(x, y, 1, 0, 0, 0xFFFF0000u, 1), b = vx(x + 4, y, 1, 0.02f, 0, 0xFF00FF00u, 1);
        pm2_vertex c = vx(x, y + 4, 1, 0, 0.02f, 0xFF0000FFu, 1);
        (void)pm2_tri(&a, &b, &c);
    }
    if (!p3_sync_ok(name))
        return;
    us = sys_time_us() - t0;
    say("PM2FILL-TRIS case=%s ktris_s=%.1f ms=%.1f triangles=%d polls=%lu words=%lu", name,
        us ? n * 1000.0 / us : 0.0, us / 1000.0, n, (unsigned long)(pm2_wait_polls - polls0),
        (unsigned long)(pm2_3d_words - words0));
    check(name, us > 0, "%.1f thousand triangles a second", us ? n * 1000.0 / us : 0.0);
}

/* The host: register writes through the FIFO (ConstantColor's, harmless), and InFIFOSpace reads */
static void host_case(void)
{
    const int n = 200000, m = 100000;
    uint32_t t0, us, us2, polls0, sum = 0;
    int i;
    if (!want("host") || pm2_dead)
        return;
    if (!p3_sync_ok("host"))
        return;
    polls0 = pm2_wait_polls;
    t0 = sys_time_us();
    for (i = 0; i < n && !pm2_dead; i += 64) {
        int k;
        if (pm2_fifo_wait(64) < 0)
            break;
        for (k = 0; k < 64; k++)
            pm2_wr(PM2_CONSTANT_COLOR, (uint32_t)(i + k));
    }
    (void)p3_sync_ok("host");
    us = sys_time_us() - t0;
    t0 = sys_time_us();
    for (i = 0; i < m; i++)
        sum += pm2_rd(PM2_R0_IN_FIFO_SPACE);
    us2 = sys_time_us() - t0;
    say("PM2FILL-HOST words_s=%.0f us_a_word=%.3f polls=%lu in_fifo_space_read_us=%.3f (sum %lu)",
        us ? n * 1e6 / us : 0.0, us ? (double)us / n : 0.0, (unsigned long)(pm2_wait_polls - polls0),
        (double)us2 / m, (unsigned long)sum);
    check("host", us > 0 && us2 > 0, "%.0f words a second into the FIFO, %.3f us an InFIFOSpace read",
          us ? n * 1e6 / us : 0.0, (double)us2 / m);
}

int main(int argc, char **argv)
{
    int i;
    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "reps=", 5)) reps = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "mclk=", 5)) mclk_mhz = (unsigned)atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "only=", 5)) only = argv[i] + 5;
    }
    hx_init(1, argv, "pm2fill");
    if (pm2u_start("PM2FILL") < 0)
        finish(1);
    for (i = 0; i < 256; i++)
        lut_grey[i] = 0xFF000000u | (uint32_t)i * 0x010101u;
    if (pm2_set_mode(W, H, 16) < 0 || pm2_3d_target(0, W, 16, W, H) < 0 || pm2_3d_zbuf(ZOFF, W, 0) < 0
        || pm2_3d_begin() < 0) {
        check("mode", 0, "640x480x16 and the 3D state couldn't be set (the engine %s)", pm2_dead ? "dead" : "alive");
        pm2u_end(1);
        finish(1);
    }
    check("mode", 1, "640x480x16, 3D on; %d quads a case", reps);
    /* the system clock (Count, which runs on MClk, against the host's clock over 100 ms), then raised if asked */
    {
        const uint32_t before = pm2_mclk_measure_khz(100000u);
        say("PM2FILL-CLOCK before mclk_khz=%lu", (unsigned long)before);
        if (mclk_mhz) {
            struct pm2_pll pll;
            const int r = mclk_mhz > 83 ? -1 : pm2_mclk_set(mclk_mhz * 1000u, &pll);
            const uint32_t after = r == 0 ? pm2_mclk_measure_khz(100000u) : before;
            say("PM2FILL-CLOCK set mclk=%u MHz: %s; M %u N %u P %u (%lu kHz) MemConfig %08lx BootAddress %08lx; "
                "measured mclk_khz=%lu", mclk_mhz, r == 0 ? "done" : r == -2 ? "refused (the clock found isn't the "
                "power-on 50.11 MHz)" : mclk_mhz > 83 ? "refused (83 MHz at most: the chip's 12 ns, this card's "
                "rating)" : "refused or no lock (put back)", r == 0 ? pll.m : 0, r == 0 ? pll.n : 0,
                r == 0 ? pll.p : 0, (unsigned long)(r == 0 ? pll.khz : 0),
                (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG), (unsigned long)pm2_rd(PM2_R0_BOOT_ADDRESS),
                (unsigned long)after);
            check("mclk", r == 0, "the system clock at %lu kHz (asked %u MHz)", (unsigned long)after, mclk_mhz);
        }
    }
    for (i = 0; i < (int)(sizeof cases / sizeof cases[0]); i++)
        run_case(&cases[i]);
    /* the host's waits for a full FIFO: a 2 us pause between polls, then waiting for 128 words of room (bursts) */
    {
        fill_case c = cases[(int)(sizeof cases / sizeof cases[0]) - 2];      /* ("all") */
        c.name = "all-backoff";
        pm2_fifo_backoff_us = 2;
        run_case(&c);
        pm2_fifo_backoff_us = 0;
        c.name = "all-burst";
        pm2_fifo_burst = 128;
        run_case(&c);
        pm2_fifo_burst = 0;
    }
    tiny_case("tiny", 0);
    tiny_case("tiny-tex-z", 1);
    host_case();
    pm2_3d_end();
    if (pm2_mclk_raised()) {
        (void)pm2_mclk_restore();
        say("PM2FILL-CLOCK restored mclk_khz=%lu MemConfig %08lx", (unsigned long)pm2_mclk_measure_khz(100000u),
            (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG));
    }
    pm2u_end(1);
    finish(0);
    return 0;
}
