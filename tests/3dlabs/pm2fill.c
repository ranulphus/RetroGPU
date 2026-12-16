/* pm2fill.c - PM2FILL: where the Permedia 2's time goes. The layer's 3D (3dlabs/tri.h) timed case by case at 640x480x16:
 * big triangles (two a 512 x 384 quad, drawn 16 times) flat, Gouraud, with depth (plain and patched), textured
 * (NEAREST and LINEAR, 1:1, minified 4:1, in perspective; RGB565, ARGB8888, CI8 through the LUT; minified with
 * TextureMapFormat's subpatch mode as well, its picture wrong, its time right), blended, fogged, all of it; tiny
 * triangles (the set-up's rate, the host's share); the host's own costs: words into the FIFO, InFIFOSpace reads.
 * Each line: pixels or triangles a second, the host's polls of InFIFOSpace meanwhile (polls near zero: the host was
 * the limit; many: the chip was). DOS-GL's GLQuake ran 5.95 fps on 2026-12-13 with ~1.3 million polls a second: this
 * says which part of the chip's work costs.
 *
 *   PM2FILL [reps=N] [only=CASE] [mclk=MHZ] [soak=SECONDS [soakparts=dulsvc] [soakidle=MS]] [tras=NS] [pll_n=N]
 *           [heat=83,75,66 [heatlimit=S] [heatwarm=S] [heatcool=S] [start=cold|warm]] [dma=1|2 [dmakb=N]
 *           [pack=0|1]] [reuse=0|1]
 *     dma: the writes through the input DMA (2: even where VDS is present); dmakb its buffer (16-256, 256 as DOS-GL's
 *     device); pack=0 tag/data pairs, as before 2026-12-14 (1, the default: TI's increment and hold formats).
 *     reuse=0: the layer's triangles send every slot of every vertex (1, the default: the Delta's stores reused).
 *           [replay=PM2CAP.BIN [replaymodes=all,clip,noflip,notex,noz,noblend,nodraw]]
 *     mclk: the system clock raised for the cases, 83 at most; put back. soak: a GLQuake-like mix instead of the cases
 *     (below, at soak). tras, pll_n: the raised clock's row-active time (84 ns) and PLL N (the smallest), for A/B.
 *
 * Cases: flat gouraud z z-patch tex-near tex-lin tex-lin-min4 tex-lin-min4-sp tex-lin-persp tex-8888 tex-ci8 tex-z
 * tex-z-patch blend fog all all-zpatch all-backoff all-burst tiny tiny-tex-z host
 *
 * Writes: the layer's (pm2.h, 3dlabs/tri.h); the screen, the localbuffer and a texture at 2 MB. Put back at the end. */
#include "pm2util.h"
#include "3dlabs/tri.h"
#include <stdlib.h>

#define W 640
#define H 480
#define ZOFF (1u << 20)
#define TOFF (2u << 20)

static const char *only;
static int reps = 16;
static unsigned mclk_mhz;                       /* mclk=N: the system clock raised to N MHz (83 at most) for the cases */
static int soak_s;                              /* soak=N: N seconds of a GLQuake-like mix instead of the cases */
static const char *replay_file;                 /* replay=FILE: a frame the device captured (DGL_PM2_CAPTURE), timed */
static const char *replay_modes = "all,clip,noflip,notex,noz,noblend,nodraw";
static const char *soak_parts = "dulsv";
static int use_dma;                             /* dma=1: the cases, the soak or the replay through the input DMA */
static unsigned dma_kb = PM2_DMA_DEFAULT_KB;    /* dmakb=N: its buffer */
static int soak_idle_ms;                        /* soakidle=MS: the chip idle that long after each frame (its duty
                                                   lowered: a stop by heat or by work comes later, one by time not) */
static uint32_t soak_t0;                        /* (the soak's start: the stop's time) */
static double soak_last_s;                      /* (the last soak's length, s) */
static const char *heat_list;                   /* heat=83,75,66: the clock raised to each in turn (below, heat) */
static int heat_limit = 120, heat_warm, heat_cool = 60;
static const char *heat_start = "unknown";      /* start=cold|warm: the card's state before the run, as the operator
                                                   knows it */        /* soakparts=: d draws, u uploads mid-frame, l a lightmap pass, s queued
                                                   swaps, v VRAM checks each second, c CPU checks while the GP draws */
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

/* Off the screen: a triangle of 2.3 M pixels of which about 0.3 M are on the screen (as DOS-GL's 4.0 guard band sent
   GLQuake's near floors), textured with depth as GLQuake's world: its time against its whole area and its screen's
   - does the rasteriser walk the scissor's rejects? */
static void offscreen_case(void)
{
    pm2_vertex a, b, c;
    pm2_texture t;
    uint32_t t0, us;
    const int n = 4;
    int i;
    if (!want("offscreen") || pm2_dead)
        return;
    pm2_3d_blend(0, 0), pm2_3d_fog(0, 0);
    pm2_3d_depth(1, PM2_Z_LEQUAL, 1);
    pm2_3d_clear_rect(0, 0, W, H, 1, 0, 0xFFFF, 1, 0xFFFF, 0xFFFF);
    (void)load_texture(PM2_TF_565);
    memset(&t, 0, sizeof t);
    t.base = TOFF, t.fmt = PM2_TF_565, t.lw = t.lh = 8, t.linear = 1, t.wrap_s = t.wrap_t = PM2_WRAP_REPEAT;
    pm2_3d_texture(&t);
    a = vx(-960, 1080, 1, 0, 0, 0xFFFFFFFFu, 1), b = vx(1600, 1080, 1, 10, 0, 0xFFFFFFFFu, 1);
    c = vx(320, -720, 1, 5, 7, 0xFFFFFFFFu, 1);
    if (!p3_sync_ok("offscreen"))
        return;
    t0 = sys_time_us();
    for (i = 0; i < n && !pm2_dead; i++)
        (void)pm2_tri(&a, &b, &c);
    if (!p3_sync_ok("offscreen"))
        return;
    us = sys_time_us() - t0;
    {
        const double whole = 0.5 * 2560.0 * 1800.0, on = 640.0 * 480.0;      /* (the screen inside it all but corners) */
        say("PM2FILL-OFFSCREEN ms=%.1f a triangle %.1f ms: whole %.0f K px %.1f Mpix/s, on the screen ~%.0f K px %.1f "
            "Mpix/s", us / 1000.0, us / 1000.0 / n, whole / 1000.0, us ? whole * n / us : 0.0, on / 1000.0,
            us ? on * n / us : 0.0);
        check("offscreen", us > 0, "%.1f ms a triangle of %.0f K px (%.0f K on the screen)", us / 1000.0 / n,
              whole / 1000.0, on / 1000.0);
    }
}

/* The host: register writes through the FIFO (ConstantColor's, harmless), and InFIFOSpace reads */
/* ---- The soak: GLQuake's mix for soak_s seconds, to find what stops the engine at a raised clock ------------------
   A frame: colour and depth cleared (block fills); 200 world triangles (70% 6-24 pixels, 30% 40-160; Z LEQUAL
   written; fog on half; textured LINEAR from eight 256 x 256 RGB565 maps, the map changed every 25); uploads (two
   64 x 64 lightmaps rewritten by the CPU between the passes, as GLQuake's dynamic lights, read back and compared;
   a 256 x 256 map every 50 frames); the lightmap pass (the same triangles again, Z EQUAL, blend DST_COLOR x ZERO:
   reads after writes); the queued flip (SuspendUntilFrameBlank, as the device). Each second: the engine synced, a
   256 KB block written at the start and never touched read back (the refresh's test: a second between reads), a
   256 KB scratch block written and read back; with c, a scratch block written and read while 16 large quads draw.
   Lines: PM2FILL-SOAK each second, PM2FILL-SOAK-BAD at a mismatch (its first few), PM2FILL-SOAK-STOP if the engine
   stops (the phase, and pm2_stop_why), PM2FILL-SOAK-END. */
#define S_BUF_A   0x000000u
#define S_BUF_B   0x0A0000u
#define S_Z       0x140000u
#define S_WORLD   0x1E0000u                     /* 8 x 128 KB */
#define S_LMAP    0x2E0000u                     /* 8 x 8 KB */
#define S_STATIC  0x300000u
#define S_SCRATCH 0x340000u
#define S_BLOCK   0x40000u
#define S_TRIS    200

static uint32_t rng_state = 12345u;
static uint32_t rnd(void) { rng_state ^= rng_state << 13, rng_state ^= rng_state >> 17, rng_state ^= rng_state << 5; return rng_state; }
static uint32_t pat(uint32_t seed, uint32_t i) { uint32_t x = seed * 2654435761u ^ i * 40503u; x ^= x >> 15; x *= 2246822519u; return x ^ x >> 13; }

static const char *phase = "start";
static uint32_t bad_lines;

static uint32_t block_write(uint32_t off, uint32_t bytes, uint32_t seed)
{
    volatile uint32_t *d = (volatile uint32_t *)(pm2.fb + off);
    uint32_t i;
    for (i = 0; i < bytes / 4; i++)
        d[i] = pat(seed, i);
    return 0;
}

static uint32_t block_check(const char *what, uint32_t off, uint32_t bytes, uint32_t seed)
{
    volatile uint32_t *d = (volatile uint32_t *)(pm2.fb + off);
    uint32_t i, bad = 0;
    for (i = 0; i < bytes / 4; i++) {
        const uint32_t v = d[i], want = pat(seed, i);
        if (v != want) {
            if (bad_lines < 12) {
                say("PM2FILL-SOAK-BAD %s at %06lx: read %08lx, wrote %08lx (bits %08lx)", what,
                    (unsigned long)(off + i * 4), (unsigned long)v, (unsigned long)want, (unsigned long)(v ^ want));
                bad_lines++;
            }
            bad++;
        }
    }
    return bad;
}

static int tex_upload(uint32_t base, int lw, uint32_t seed, uint16_t *buf, uint32_t *bad)
{
    pm2_texture t;
    const int w = 1 << lw;
    int i, y;
    memset(&t, 0, sizeof t);
    t.base = base, t.fmt = PM2_TF_565, t.lw = t.lh = lw;
    for (i = 0; i < w * w; i++)
        buf[i] = (uint16_t)pat(seed, (uint32_t)i);
    if (pm2_tex_load(&t, buf) < 0)
        return -1;
    if (bad && strchr(soak_parts, 'v'))
        for (y = 0; y < w; y++) {
            const volatile uint16_t *row = (const volatile uint16_t *)(pm2.fb + base + (uint32_t)y * pm2_tex_stride(&t) * 2u);
            int x;
            for (x = 0; x < w; x++)
                if (row[x] != buf[y * w + x]) {
                    if (bad_lines < 12) {
                        say("PM2FILL-SOAK-BAD upload at %06lx: read %04x, wrote %04x", (unsigned long)(base +
                            (uint32_t)y * pm2_tex_stride(&t) * 2u + (uint32_t)x * 2u), row[x], buf[y * w + x]);
                        bad_lines++;
                    }
                    (*bad)++;
                }
        }
    return 0;
}

static void use_tex(uint32_t base, int lw)
{
    pm2_texture t;
    memset(&t, 0, sizeof t);
    t.base = base, t.fmt = PM2_TF_565, t.lw = t.lh = lw, t.linear = 1;
    t.wrap_s = t.wrap_t = PM2_WRAP_REPEAT, t.env = PM2_ENV_MODULATE;
    pm2_3d_texture(&t);
}

static int soak_stopped(void)
{
    char why[400];
    if (!pm2_dead)
        return 0;
    pm2_stop_why(why, sizeof why);
    say("PM2FILL-SOAK-STOP t=%.2f s phase=%s InFIFOSpace %lu FIFODiscon %08lx ErrorFlags %08lx; %s",
        (sys_time_us() - soak_t0) / 1e6, phase,
        (unsigned long)pm2_rd(PM2_R0_IN_FIFO_SPACE), (unsigned long)pm2_rd(PM2_R0_FIFO_DISCON),
        (unsigned long)pm2_rd(PM2_R0_ERROR_FLAGS), why);
    check("soak", 0, "the engine stopped in phase %s", phase);
    return 1;
}

/* A soak of seconds (setup included: the textures and the static block written): 1 if the engine stopped */
static int soak_for(int seconds)
{
    static pm2_vertex tri[S_TRIS][3];
    static uint16_t buf[256 * 256];
    const int draws = strchr(soak_parts, 'd') != NULL, ups = strchr(soak_parts, 'u') != NULL;
    const int lmaps = strchr(soak_parts, 'l') != NULL, swaps = strchr(soak_parts, 's') != NULL;
    const int checks = strchr(soak_parts, 'v') != NULL, conc = strchr(soak_parts, 'c') != NULL;
    uint32_t t0, sec_t0, frames = 0, tris = 0, uploads = 0, up_kb = 0, flips = 0, f_sec = 0;
    uint32_t static_bad = 0, scratch_bad = 0, up_bad = 0, conc_bad = 0, seed = 1, sec = 0, clock_khz = 0;
    uint32_t back = S_BUF_B;
    int i, k;
    if (pm2.vram_bytes < 0x400000u) {
        check("soak", 0, "needs 4 MB (%lu KB here)", (unsigned long)(pm2.vram_bytes >> 10));
        return -1;
    }
    phase = "setup";
    if (pm2_3d_zbuf(S_Z, W, 0) < 0 || pm2_3d_target(swaps ? back : S_BUF_A, W, 16, W, H) < 0)
        return -1;
    pm2_3d_smooth(1), pm2_3d_lb_patch = 0, pm2_3d_tex_subpatch = 0;
    for (i = 0; i < 8; i++)
        if (tex_upload(S_WORLD + (uint32_t)i * 0x20000u, 8, 100u + (uint32_t)i, buf, NULL) < 0
            || tex_upload(S_LMAP + (uint32_t)i * 0x2000u, 6, 200u + (uint32_t)i, buf, NULL) < 0) {
            check("soak", 0, "the textures couldn't be written");
            return -1;
        }
    if (checks) {
        block_write(S_STATIC, S_BLOCK, 7u);
        static_bad += block_check("static (at once)", S_STATIC, S_BLOCK, 7u);
    }
    say("PM2FILL-SOAK start seconds=%d parts=%s clock_khz=%lu MemConfig %08lx BootAddress %08lx", seconds, soak_parts,
        (unsigned long)pm2_mclk_measure_khz(20000u), (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG),
        (unsigned long)pm2_rd(PM2_R0_BOOT_ADDRESS));
    t0 = sec_t0 = soak_t0 = sys_time_us();
    while (!pm2_dead && sys_time_us() - t0 < (uint32_t)seconds * 1000000u) {
        /* the frame */
        phase = "clear";
        pm2_3d_depth(1, PM2_Z_LEQUAL, 1), pm2_3d_blend(0, 0), pm2_3d_fog(0, 0);
        pm2_3d_clear_rect(0, 0, W, H, 1, 0, 0xFFFF, 1, 0xFFFF, 0xFFFF);
        if (soak_stopped())
            break;
        if (draws) {
            phase = "world";
            for (i = 0; i < S_TRIS && !pm2_dead; i++) {
                const int big = rnd() % 10 < 3;
                const float sz = big ? (float)(40 + rnd() % 120) : (float)(6 + rnd() % 18);
                const float x = (float)(rnd() % (unsigned)(W - 170)), y = (float)(rnd() % (unsigned)(H - 170));
                const float q = 0.3f + (float)(rnd() % 70) / 100.0f;
                if (i % 25 == 0) {
                    use_tex(S_WORLD + (uint32_t)(rnd() % 8u) * 0x20000u, 8);
                    pm2_3d_fog((i / 25) & 1, 0x406080u);
                }
                tri[i][0] = vx(x, y, q, x / 256.0f, y / 256.0f, 0xFFFFFFFFu, 0.5f);
                tri[i][1] = vx(x + sz, y + sz * 0.3f, q, (x + sz) / 256.0f, (y + sz * 0.3f) / 256.0f, 0xFFC0C0C0u, 0.7f);
                tri[i][2] = vx(x + sz * 0.2f, y + sz, q, (x + sz * 0.2f) / 256.0f, (y + sz) / 256.0f, 0xFF808080u, 1.0f);
                if (pm2_tri(&tri[i][0], &tri[i][1], &tri[i][2]) == 0)
                    tris++;
            }
            if (soak_stopped())
                break;
        }
        if (ups) {
            phase = "upload";
            for (k = 0; k < 2; k++, uploads++, up_kb += 8)
                (void)tex_upload(S_LMAP + (uint32_t)((frames * 2u + (uint32_t)k) % 8u) * 0x2000u, 6, ++seed, buf, &up_bad);
            if (frames % 50 == 49) {
                (void)tex_upload(S_WORLD + (uint32_t)(rnd() % 8u) * 0x20000u, 8, ++seed, buf, &up_bad);
                uploads++, up_kb += 128;
            }
            if (soak_stopped())
                break;
        }
        if (draws && lmaps) {
            phase = "lightmap";
            pm2_3d_fog(0, 0);
            pm2_3d_depth(1, PM2_Z_EQUAL, 0);
            pm2_3d_blend(1, PM2_BLEND_OP(PM2_BS_DST_COLOR, PM2_BD_ZERO));
            for (i = 0; i < S_TRIS && !pm2_dead; i++) {
                pm2_vertex a = tri[i][0], b = tri[i][1], c = tri[i][2];
                if (i % 25 == 0)
                    use_tex(S_LMAP + (uint32_t)(rnd() % 8u) * 0x2000u, 6);
                a.u *= 0.25f, a.v *= 0.25f, b.u *= 0.25f, b.v *= 0.25f, c.u *= 0.25f, c.v *= 0.25f;
                a.argb = b.argb = c.argb = 0xFFFFFFFFu;
                if (pm2_tri(&a, &b, &c) == 0)
                    tris++;
            }
            pm2_3d_blend(0, 0);
            if (soak_stopped())
                break;
        }
        if (swaps) {
            phase = "flip";
            if (pm2_queue_start(back) < 0 && soak_stopped())
                break;
            back = back == S_BUF_A ? S_BUF_B : S_BUF_A;
            (void)pm2_3d_target(back, W, 16, W, H);
            flips++;
        }
        frames++, f_sec++;
        if (soak_idle_ms) {
            phase = "idle";
            if (!p3_sync_ok("soak-idle") && soak_stopped())
                break;
            sys_delay_us((uint32_t)soak_idle_ms * 1000u);
        }
        /* each second */
        if (sys_time_us() - sec_t0 >= 1000000u) {
            sec++;
            if (checks) {
                phase = "verify";
                if (!p3_sync_ok("soak-sync") && soak_stopped())
                    break;
                static_bad += block_check("static", S_STATIC, S_BLOCK, 7u);
                block_write(S_SCRATCH, S_BLOCK, 1000u + sec);
                scratch_bad += block_check("scratch", S_SCRATCH, S_BLOCK, 1000u + sec);
            }
            if (conc && draws) {
                /* (the CPU's writes and reads while the GP draws: large quads queued, no Sync) */
                phase = "concurrent";
                use_tex(S_WORLD, 8);
                pm2_3d_depth(0, PM2_Z_LEQUAL, 0);
                for (i = 0; i < 16 && !pm2_dead; i++) {
                    pm2_vertex a = vx(64, 48, 1, 0, 0, 0xFFFFFFFFu, 1), b = vx(576, 48, 1, 2, 0, 0xFFFFFFFFu, 1);
                    pm2_vertex c = vx(576, 432, 1, 2, 1.5f, 0xFFFFFFFFu, 1), d = vx(64, 432, 1, 0, 1.5f, 0xFFFFFFFFu, 1);
                    (void)pm2_tri(&a, &b, &c), (void)pm2_tri(&a, &c, &d);
                    if (i == 3) {
                        block_write(S_SCRATCH, S_BLOCK, 5000u + sec);
                        conc_bad += block_check("concurrent", S_SCRATCH, S_BLOCK, 5000u + sec);
                    }
                }
                if (soak_stopped())
                    break;
            }
            if (sec % 10 == 0)
                clock_khz = pm2_mclk_measure_khz(20000u);
            say("PM2FILL-SOAK t=%lu fps=%lu frames=%lu tris=%lu uploads=%lu up_kb=%lu flips=%lu static_bad=%lu "
                "scratch_bad=%lu up_bad=%lu conc_bad=%lu clock_khz=%lu", (unsigned long)sec, (unsigned long)f_sec,
                (unsigned long)frames, (unsigned long)tris, (unsigned long)uploads, (unsigned long)up_kb,
                (unsigned long)flips, (unsigned long)static_bad, (unsigned long)scratch_bad, (unsigned long)up_bad,
                (unsigned long)conc_bad, (unsigned long)clock_khz);
            /* (the next second from this one's start, not from here: c548119 counted from after the checks, ~0.17 s
               a second, so 60 s read as 51) */
            f_sec = 0, sec_t0 += 1000000u;
            if (sys_time_us() - sec_t0 >= 1000000u)
                sec_t0 = sys_time_us();
        }
    }
    if (!pm2_dead) {
        phase = "end";
        (void)p3_sync_ok("soak-end");
        if (swaps && pm2_queue_start(S_BUF_A) == 0)
            (void)p3_sync_ok("soak-end");
    }
    say("PM2FILL-SOAK-END wall_s=%.1f seconds=%lu frames=%lu tris=%lu uploads=%lu up_kb=%lu flips=%lu static_bad=%lu scratch_bad=%lu "
        "up_bad=%lu conc_bad=%lu stopped=%d phase=%s", (sys_time_us() - t0) / 1e6, (unsigned long)sec,
        (unsigned long)frames, (unsigned long)tris,
        (unsigned long)uploads, (unsigned long)up_kb, (unsigned long)flips, (unsigned long)static_bad,
        (unsigned long)scratch_bad, (unsigned long)up_bad, (unsigned long)conc_bad, pm2_dead, phase);
    check("soak", !pm2_dead && !static_bad && !scratch_bad && !up_bad && !conc_bad,
          "%lu s, %lu frames, %lu flips, %lu uploads; mismatches: static %lu, scratch %lu, uploads %lu, concurrent %lu%s",
          (unsigned long)sec, (unsigned long)frames, (unsigned long)flips, (unsigned long)uploads,
          (unsigned long)static_bad, (unsigned long)scratch_bad, (unsigned long)up_bad, (unsigned long)conc_bad,
          pm2_dead ? "; the engine stopped" : "");
    soak_last_s = (sys_time_us() - t0) / 1e6;
    return pm2_dead ? 1 : 0;
}

/* ---- The replay: a frame of a program's own register writes (the device's DGL_PM2_CAPTURE, PM2CAP.BIN), written
   again into the FIFO as fast as it takes them and timed to the end of its last Sync: the chip's time for that
   frame alone, against the host's time the device measured while capturing. The frame's textures are garbage
   (their places hold what PM2FILL left): the time, not the picture. Each mode drops a part of the chip's work:
   noflip the queued flip's wait for the blank; notex texturing (the texture units' enables); noz the depth test and
   the localbuffer's reads and writes; noblend the blend and the frame buffer's reads; nodraw the drawing commands
   (Render, DrawTriangle): what's left is the writes themselves. Its Syncs are the layer's (their words read). */
/* (clip: a captured triangle clipped to the screen before it's drawn, every slot of its vertices interpolated
   linearly in x and y as the Delta's stores are; then fanned) */
static const int slots[] = { 0, 1, 2, 5, 6, 7, 8, 9, 10, 11, 12 };
static void clip_draw(float v[3][16], uint32_t cmd)
{
    float a[9][16], b[9][16];
    int n = 3, m, i, e, k, j;
    for (i = 0; i < 3; i++)
        memcpy(a[i], v[i], sizeof a[i]);
    for (e = 0; e < 4 && n; e++) {
        const int ax = e & 1 ? 11 : 10;
        const float lim = e < 2 ? 0.0f : e & 1 ? (float)H : (float)W;
        m = 0;
        for (i = 0; i < n; i++) {
            const float *p = a[i], *q = a[(i + 1) % n];
            const int pin = e < 2 ? p[ax] >= lim : p[ax] <= lim, qin = e < 2 ? q[ax] >= lim : q[ax] <= lim;
            if (pin)
                memcpy(b[m++], p, sizeof b[0]);
            if (pin != qin && m < 9) {
                const float t = (lim - p[ax]) / (q[ax] - p[ax]);
                for (k = 0; k < 16; k++)
                    b[m][k] = p[k] + (q[k] - p[k]) * t;
                m++;
            }
        }
        memcpy(a, b, sizeof a[0] * (size_t)m), n = m;
    }
    for (i = 1; i + 1 < n && !pm2_dead; i++) {
        const float *f[3];
        f[0] = a[0], f[1] = a[i], f[2] = a[i + 1];
        if (pm2_fifo_wait(3u * (unsigned)(sizeof slots / sizeof slots[0]) + 1u) < 0)
            return;
        for (k = 0; k < 3; k++)
            for (j = 0; j < (int)(sizeof slots / sizeof slots[0]); j++) {
                union { float f; uint32_t u; } c;
                c.f = f[k][slots[j]];
                pm2_wr(PM2_V0_FLOAT(slots[j]) + (uint32_t)k * 0x80u, c.u);
            }
        pm2_wr(PM2_DRAW_TRIANGLE, cmd);
    }
}

static void replay(void)
{
    static const char *const names[] = { "all", "clip", "noflip", "notex", "noz", "noblend", "nodraw" };
    FILE *f;
    char magic[8];
    uint32_t head[8], *w = NULL, n = 0, i;
    int m, r;
    if (!(f = fopen(replay_file, "rb")) || fread(magic, 1, 8, f) != 8 || memcmp(magic, "PM2CAP01", 8)
        || fread(head, sizeof head, 1, f) != 1 || !(w = (uint32_t *)malloc(head[0] * 8u + 8u))
        || fread(w, 8, head[0], f) != head[0]) {
        check("replay", 0, "%s: not a capture (PM2CAP01) or unreadable", replay_file);
        if (f)
            fclose(f);
        free(w);
        return;
    }
    fclose(f);
    n = head[0];
    say("PM2FILL-REPLAY %s: %lu writes, captured at %lux%lu in %lu us of the host's (front %06lx back %06lx z %06lx)",
        replay_file, (unsigned long)n, (unsigned long)head[2], (unsigned long)head[3], (unsigned long)head[1],
        (unsigned long)head[4], (unsigned long)head[5], (unsigned long)head[6]);
    if (head[2] != W || head[3] != H || pm2_3d_target(head[5], W, 16, W, H) < 0
        || (head[6] && pm2_3d_zbuf(head[6], W, 0) < 0)) {
        check("replay", 0, "the capture's %lux%lu or its buffers don't fit PM2FILL's 640x480x16",
              (unsigned long)head[2], (unsigned long)head[3]);
        free(w);
        return;
    }
    for (m = 0; m < (int)(sizeof names / sizeof names[0]); m++) {
        uint32_t t0, us_best = 0xFFFFFFFFu, syncs = 0, dropped = 0;
        if (!strstr(replay_modes, names[m]) || pm2_dead)
            continue;
        for (r = 0; r < (reps < 3 ? reps : 3) && !pm2_dead; r++) {
            static float vs[3][16];
            if (!p3_sync_ok("replay"))
                break;
            pm2_3d_forget();                    /* (the capture writes the Delta's stores itself) */
            syncs = dropped = 0;
            t0 = sys_time_us();
            for (i = 0; i < n && !pm2_dead; i++) {
                const uint32_t off = w[2 * i];
                uint32_t v = w[2 * i + 1];
                if (off == PM2_SYNC) {
                    (void)pm2_sync(1000000u);
                    syncs++;
                    continue;
                }
                if (m == 1 && off >= PM2_V0_FLOAT(0) && off < PM2_V0_FLOAT(0) + 3u * 0x80u) {
                    union { uint32_t u; float f; } c;
                    c.u = v;
                    vs[(off - PM2_V0_FLOAT(0)) / 0x80u][((off - PM2_V0_FLOAT(0)) % 0x80u) / 8u] = c.f;
                    continue;
                }
                if (m == 1 && off == PM2_DRAW_TRIANGLE) {
                    clip_draw(vs, v);
                    continue;
                }
                if ((m == 2 && off == PM2_SUSPEND_UNTIL_FRAME_BLANK)
                    || (m == 6 && (off == PM2_RENDER || off == PM2_DRAW_TRIANGLE))) {
                    dropped++;
                    continue;
                }
                if (m == 3 && (off == PM2_TEXTURE_ADDR_MODE || off == PM2_TEXTURE_READ_MODE
                               || off == PM2_TEXTURE_COLOR_MODE))
                    v &= ~1u;
                if (m == 4 && (off == PM2_DEPTH_MODE || off == PM2_LB_READ_MODE || off == PM2_LB_WRITE_MODE))
                    v = off == PM2_LB_READ_MODE ? v & ~0x00000600u : v & ~1u;
                if (m == 5 && (off == PM2_ALPHA_BLEND_MODE || off == PM2_FB_READ_MODE))
                    v = off == PM2_FB_READ_MODE ? v & ~0x00000600u : v & ~1u;
                if (pm2_fifo_wait(1) < 0)
                    break;
                pm2_wr(off, v);
            }
            if (!p3_sync_ok("replay"))
                break;
            if (sys_time_us() - t0 < us_best)
                us_best = sys_time_us() - t0;
        }
        if (pm2_dead)
            break;
        say("PM2FILL-REPLAY mode=%s ms=%.1f (best of %d) writes=%lu syncs=%lu dropped=%lu; the host took %.1f ms for "
            "this frame", names[m], us_best / 1000.0, reps < 3 ? reps : 3, (unsigned long)n, (unsigned long)syncs,
            (unsigned long)dropped, head[1] / 1000.0);
        check("replay", 1, "%s: %.1f ms of the chip's (the frame took the host %.1f ms)", names[m], us_best / 1000.0,
              head[1] / 1000.0);
    }
    pm2_3d_forget();
    free(w);
}

/* ---- Heat: the clock raised to each of heat_list's in turn, a soak until it stops or heat_limit seconds pass, then
   back at 50 MHz for heat_cool seconds of the same work (the chip cooling under load) before the next. A stop: the
   clock and timings put back, the graphics processor's software reset, its mode and state set again, and on at
   50 MHz - or, if the reset doesn't bring it back, the run ends there (a power cycle). One PM2FILL-HEAT line a raised
   clock: clock, start state, result (stop or clean), seconds since the clock went up; for a table. */
static void heat(void)
{
    const char *p = heat_list;
    char start[64];
    snprintf(start, sizeof start, "%s", heat_start);
    if (heat_warm > 0) {
        say("PM2FILL-HEAT warm-up %d s at the power-on clock", heat_warm);
        if (soak_for(heat_warm) != 0) {
            say("PM2FILL-HEAT stop at the power-on clock in the warm-up (%.1f s): not the clock", soak_last_s);
            check("heat", 0, "the engine stopped at 50 MHz");
            return;
        }
        snprintf(start, sizeof start, "%s+%ds_at_50", heat_start, heat_warm);
    }
    while (*p && !pm2_dead) {
        struct pm2_pll pll;
        const unsigned mhz = (unsigned)atoi(p);
        uint32_t t_up;
        int stopped, r;
        while (*p && *p != ',')
            p++;
        if (*p == ',')
            p++;
        if (!mhz)
            continue;
        if ((r = mhz > 83 ? -1 : pm2_mclk_set(mhz * 1000u, &pll)) != 0) {
            say("PM2FILL-HEAT clock=%u MHz refused (%d)", mhz, r);
            check("heat", 0, "the clock %u MHz refused", mhz);
            break;
        }
        t_up = sys_time_us();
        stopped = soak_for(heat_limit);
        {
            const double since = (sys_time_us() - t_up) / 1e6;
            say("PM2FILL-HEAT clock_khz=%lu mclk=%u start=%s result=%s seconds=%.1f%s", (unsigned long)pll.khz, mhz,
                start, stopped ? "stop" : "clean", stopped ? since - 1.0 : soak_last_s,
                stopped ? " (since the clock went up, less the 1 s wait that found it)" : "");
            check("heat", 1, "%u MHz from %s: %s after %.1f s", mhz, start, stopped ? "a stop" : "clean",
                  stopped ? since - 1.0 : soak_last_s);
        }
        (void)pm2_mclk_restore();
        if (stopped) {
            if (pm2_soft_reset() != 0) {
                say("PM2FILL-HEAT reset failed: the engine stays stopped (switch the PC off and on)");
                pm2_dead = 1;
                break;
            }
            pm2_mclk_forget();
            if (pm2_set_mode(W, H, 16) < 0 || pm2_3d_target(0, W, 16, W, H) < 0 || pm2_3d_zbuf(ZOFF, W, 0) < 0
                || pm2_3d_begin() < 0) {
                say("PM2FILL-HEAT reset done but the mode and 3D state couldn't be set again (the engine %s)",
                    pm2_dead ? "dead" : "alive");
                pm2_dead = 1;
                break;
            }
            say("PM2FILL-HEAT reset ok: the engine back, clock_khz=%lu MemConfig %08lx",
                (unsigned long)pm2_mclk_measure_khz(20000u), (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG));
        }
        if (*p && heat_cool > 0) {
            if (soak_for(heat_cool) != 0) {
                say("PM2FILL-HEAT stop at the power-on clock while cooling: not the clock alone");
                check("heat", 0, "the engine stopped at 50 MHz while cooling");
                break;
            }
            snprintf(start, sizeof start, "after_%ds_at_50", heat_cool);
        }
    }
}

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
        else if (!strncmp(argv[i], "soak=", 5)) soak_s = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "replay=", 7)) replay_file = argv[i] + 7;
        else if (!strncmp(argv[i], "replaymodes=", 12)) replay_modes = argv[i] + 12;
        else if (!strncmp(argv[i], "soakparts=", 10)) soak_parts = argv[i] + 10;
        else if (!strncmp(argv[i], "soakidle=", 9)) soak_idle_ms = atoi(argv[i] + 9);
        else if (!strncmp(argv[i], "dma=", 4)) use_dma = atoi(argv[i] + 4);
        else if (!strncmp(argv[i], "dmapoll=", 8)) pm2_dma_poll_us = (unsigned)atoi(argv[i] + 8);
        else if (!strncmp(argv[i], "dmakb=", 6)) dma_kb = (unsigned)atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "pack=", 5)) pm2_dma_pack = atoi(argv[i] + 5) != 0;
        else if (!strncmp(argv[i], "reuse=", 6)) pm2_3d_reuse = atoi(argv[i] + 6) != 0;
        else if (!strncmp(argv[i], "heat=", 5)) heat_list = argv[i] + 5;
        else if (!strncmp(argv[i], "heatlimit=", 10)) heat_limit = atoi(argv[i] + 10);
        else if (!strncmp(argv[i], "heatwarm=", 9)) heat_warm = atoi(argv[i] + 9);
        else if (!strncmp(argv[i], "heatcool=", 9)) heat_cool = atoi(argv[i] + 9);
        else if (!strncmp(argv[i], "start=", 6)) heat_start = argv[i] + 6;
        else if (!strncmp(argv[i], "tras=", 5)) pm2_mclk_tras_ns = (unsigned)atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "pll_n=", 6)) pm2_mclk_n = (unsigned)atoi(argv[i] + 6);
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
    if (use_dma) {
        const char *why;
        const int got = pm2_dma_start(dma_kb, use_dma == 2, &why);
        say("PM2FILL-DMA %s%s (%d KB, %s; the stores %s)", got > 0 ? "on" : "refused: ", got > 0 ? "" : why, got,
            pm2_dma_pack ? "packed" : "tag/data pairs", pm2_3d_reuse ? "reused" : "sent whole");
        check("dma", got > 0, "the input DMA %s", got > 0 ? "on" : why);
    }
    if (heat_list) {
        heat();
        goto done;
    }
    if (soak_s > 0) {
        (void)soak_for(soak_s);
        goto done;
    }
    if (replay_file) {
        replay();
        goto done;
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
    offscreen_case();
    tiny_case("tiny", 0);
    tiny_case("tiny-tex-z", 1);
    host_case();
done:
    if (!pm2_dead)
        pm2_3d_end();
    if (pm2_mclk_raised()) {
        const int r = pm2_mclk_restore();
        say("PM2FILL-CLOCK restored %s mclk_khz=%lu MemConfig %08lx BootAddress %08lx", r > 0 ? "(locked)" : "(NO LOCK)",
            (unsigned long)pm2_mclk_measure_khz(100000u), (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG),
            (unsigned long)pm2_rd(PM2_R0_BOOT_ADDRESS));
    }
    pm2u_end(1);
    finish(0);
    return 0;
}
