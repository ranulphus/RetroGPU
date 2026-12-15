/* pm23d.h - what the Permedia 2 3D probes (PM2TRI0, PM2TRI; docs/permedia2.md, PM2) share, after pm2util.h: the
 * memory layout at 640x480x16, the mode and the 3D state, the clears by the CPU, a Sync that names a stopped
 * engine, the vertices drawn by the card and the reference alike, the comparison as an HX-TEST, and the texture
 * coordinates' scale measured (uvscale: the references don't say what s and t are in). */
#ifndef PM2_PM23D_H
#define PM2_PM23D_H
#include "pm2util.h"
#include "3dlabs/tri.h"
#include "pm2ref.h"
#include <math.h>
#include <stdlib.h>

#define W 640
#define H 480
#define MB (1u << 20)
#define P3_ZOFF   (1u * MB)             /* the localbuffer: 640 x 480 x 2 */
#define P3_TOFF   (2u * MB)             /* textures: 2 MB .. 3 MB */
#define P3_TOFF2  (0x280000u)           /* a second map */
#define P3_UVOFF  (0x300000u)           /* uvscale's 32-bit strip, 256 wide */
#define P3_AUXOFF (0x340000u)           /* scratch targets */

static const int p3_pitch = W * 2;      /* bytes */

static uint32_t p3_rnd_seed = 7;
static unsigned p3_rnd(unsigned n)
{
    p3_rnd_seed = p3_rnd_seed * 1103515245u + 12345u;
    return n ? (p3_rnd_seed >> 8) % n : 0;
}
static __attribute__((unused)) float p3_rf(float lo, float hi) { return lo + (hi - lo) * (float)p3_rnd(100000) / 100000.0f; }

/* The engine's registers when it stops, said in the test's line */
static int p3_synced(const char *what)
{
    uint32_t e;
    if (pm2_3d_sync() < 0) {
        check(what, 0, "the engine stopped (a bounded wait ran out): InFIFOSpace %lu FIFODiscon %08lx DMACount %08lx "
              "ErrorFlags %08lx; nothing more is sent", (unsigned long)pm2_rd(PM2_R0_IN_FIFO_SPACE),
              (unsigned long)pm2_rd(PM2_R0_FIFO_DISCON), (unsigned long)pm2_rd(PM2_R0_DMA_COUNT),
              (unsigned long)pm2_rd(PM2_R0_ERROR_FLAGS));
        return 0;
    }
    if ((e = pm2_error_flags(1)) != 0)
        say("%s-ERRORS after %s: ErrorFlags %08lx (bit 0: a write into a full FIFO)", pm2u_name, what,
            (unsigned long)e);
    return 1;
}

/* 640x480 at bpp (16 for the scenes), the target the screen, the localbuffer at 1 MB (Z16), 3D on */
static int p3_mode(int bpp)
{
    char n[16];
    snprintf(n, sizeof n, "mode-%d", bpp);
    if (pm2_set_mode(W, H, (unsigned)bpp) < 0 || !pm2_current()) {
        check(n, 0, "no 640x480x%d (the PLL's lock %lu us, the engine %s)", bpp, (unsigned long)pm2_lock_us,
              pm2_dead ? "dead" : "alive");
        return -1;
    }
    if (pm2_3d_target(0, W, bpp, W, H) < 0 || pm2_3d_zbuf(P3_ZOFF, W, 0) < 0 || pm2_3d_begin() < 0) {
        check(n, 0, "the 3D state couldn't be set (%s)", pm2_dead ? "the engine stopped" : "refused");
        return -1;
    }
    check(n, 1, "the PLL locked in %lu us; 3D on: DeltaMode %08lx", (unsigned long)pm2_lock_us,
          (unsigned long)pm2_3d_delta_mode);
    return 0;
}

/* The screen and the localbuffer by the CPU (after a Sync), the reference likewise */
static void p3_clear(uint16_t colour, uint16_t lb)
{
    volatile uint16_t *p = (volatile uint16_t *)pm2.fb, *z = (volatile uint16_t *)(pm2.fb + P3_ZOFF);
    long i;
    (void)pm2_3d_sync();
    for (i = 0; i < (long)W * H; i++)
        p[i] = colour, z[i] = lb;
    pr_clear(colour, lb);
}

static void p3_to_ref(const pm2_vertex *s, pr_vertex *r)
{
    r->x = s->x, r->y = s->y, r->z = s->z, r->q = s->q;
    r->r = (s->argb >> 16) & 255, r->g = (s->argb >> 8) & 255, r->b = s->argb & 255, r->a = s->argb >> 24;
    r->f = s->f, r->u = s->u, r->v = s->v;
}

static void p3_both(const pm2_vertex *a, const pm2_vertex *b, const pm2_vertex *c)
{
    pr_vertex ra, rb, rc;
    p3_to_ref(a, &ra), p3_to_ref(b, &rb), p3_to_ref(c, &rc);
    (void)pm2_tri(a, b, c);
    pr_tri(&ra, &rb, &rc);
}

/* The card's screen against the reference: passes with no more than max_frac of the drawn pixels off */
static int p3_result(const char *name, double max_frac, int tol)
{
    pr_result r;
    int pass;
    if (!p3_synced(name))
        return 0;
    pr_compare(pm2.fb, p3_pitch, tol, &r);
    pass = r.expected == 0 ? r.cover == 0 : r.drawn > 0 && r.cover <= max_frac * r.drawn
                                            && r.colour <= max_frac * r.drawn;
    check(name, pass, "%ld drawn; coverage %ld, colour %ld off (beyond %d step%s; steps 1/2/3+: %ld/%ld/%ld)%s%s",
          r.drawn, r.cover, r.colour, tol, tol == 1 ? "" : "s", r.hist[1], r.hist[2], r.hist[3],
          r.first[0] ? "; first: " : "", r.first);
    return pass;
}

static pm2_vertex p3_v(float x, float y, float z, uint32_t argb)
{
    pm2_vertex v;
    memset(&v, 0, sizeof v);
    v.x = x, v.y = y, v.z = z, v.q = 1.0f, v.argb = argb, v.f = 1.0f;
    return v;
}

/* ---- uvscale: what the chip makes of s and t, and where it samples. Maps of ARGB8888 texels whose red is the column
   and green the row (the 256 map: i and j; the 64 map: 4i and 4j, a steeper ramp), drawn COPY NEAREST REPEAT (or
   LINEAR) at 32 bits off screen on 256 x 4 strips (s along x) or 4 x 256 (t along y), the middle row or column read
   back. Four steps (the first run, 2026-12-11, counted steps at half a texel a pixel and was 0.4% short of 2048):
     1. coarse: the first U giving 1/16..16 texels a pixel, as the layer sends s = u x 2^lw x st_mul;
     2. fine: at about 24 texels a pixel (12 on the 64 map), where a pixel's rounding is 0.02% of the span; a value
        within 0.4% of a power of two is taken as it; the same on the 64 map (the same: s counts texels; a quarter:
        s counts maps) and in t; the layer set from it;
     3. the sample point and NEAREST's offset: texel = floor(r (x + c) + o) at two rates, 0.3711 and 0.8932 texels a
        pixel (not simple fractions, so each pixel's fraction differs); d = r c + o fitted at each, then c and o; in x
        with s and in y with t;
     4. LINEAR's offset: the ramps read as a value, R = k (r (x + c) + lin) less the output's rounding; slopes k = 1
        (the 256 map) and 4 (the 64 map) separate the two. */
typedef struct {
    double T[3];                        /* texels per unit of s: the 256 map, the 64 map, t on the 256 map */
    int snapped;
    double c[2], o[2], lin[2], round_bias[2];   /* x (s) and y (t) */
    long bad[2];                        /* the NEAREST fit's mismatches */
    int ok;
} p3_uvfit;
static p3_uvfit p3_fit;
static uint32_t *p3_idx256, *p3_idx64;

static int p3_index_maps(void)
{
    pm2_texture t;
    int i, j;
    if (!p3_idx256 && !(p3_idx256 = malloc(256u * 256u * 4u)))
        return -1;
    if (!p3_idx64 && !(p3_idx64 = malloc(64u * 64u * 4u)))
        return -1;
    for (j = 0; j < 256; j++)
        for (i = 0; i < 256; i++)
            p3_idx256[j * 256 + i] = 0xFF000000u | (uint32_t)i << 16 | (uint32_t)j << 8 | 0x5Au;
    for (j = 0; j < 64; j++)
        for (i = 0; i < 64; i++)
            p3_idx64[j * 64 + i] = 0xFF000000u | (uint32_t)(4 * i) << 16 | (uint32_t)(4 * j) << 8 | 0xA5u;
    memset(&t, 0, sizeof t);
    t.base = P3_TOFF, t.fmt = PM2_TF_8888, t.lw = t.lh = 8;
    if (pm2_tex_load(&t, p3_idx256) < 0)
        return -1;
    t.base = P3_TOFF2, t.lw = t.lh = 6;
    return pm2_tex_load(&t, p3_idx64);
}

/* One strip of 256 pixels on the lg map, texels from 0 to `texels` along it (s along x, or t along y with vertical),
   NEAREST or LINEAR; val[] the channel read back (red for s, green for t), 0..255 */
static int p3_strip(int lg, int vertical, double texels, int linear, int val[256])
{
    const int n = 1 << lg;
    pm2_texture t;
    pm2_vertex v[4];
    int k, i;
    memset(&t, 0, sizeof t);
    t.base = lg == 8 ? P3_TOFF : P3_TOFF2, t.fmt = PM2_TF_8888, t.lw = t.lh = lg, t.linear = linear;
    t.wrap_s = t.wrap_t = PM2_WRAP_REPEAT, t.env = PM2_ENV_COPY;
    (void)pm2_3d_sync();
    for (i = 0; i < 256 * 4; i++)               /* (the strip's pixels black) */
        ((volatile uint32_t *)(pm2.fb + P3_UVOFF))[vertical ? (i >> 2) * 256 + (i & 3) : i] = 0;
    pm2_3d_target(P3_UVOFF, 256, 32, 256, 256);
    pm2_3d_texture(&t);
    for (k = 0; k < 4; k++) {
        const float along = k & 1 ? 256.0f : 0.0f, across = k & 2 ? 4.0f : 0.0f;
        const double a = (k & 1 ? texels : 0) / n, fixed = 3.5 / n;   /* (the row or column's centre texel) */
        v[k] = p3_v(vertical ? across : along, vertical ? along : across, 0, 0xFFFFFFFFu);
        v[k].u = (float)(vertical ? fixed : a), v[k].v = (float)(vertical ? a : fixed);
    }
    if (vertical) {                             /* (k & 1 down the strip, k & 2 across it) */
        (void)pm2_tri(&v[0], &v[2], &v[1]);
        (void)pm2_tri(&v[2], &v[3], &v[1]);
    } else {
        (void)pm2_tri(&v[0], &v[1], &v[2]);
        (void)pm2_tri(&v[1], &v[3], &v[2]);
    }
    pm2_3d_texture(NULL);
    pm2_3d_target(0, W, 16, W, H);
    if (!p3_synced("uvscale"))
        return -1;
    for (i = 0; i < 256; i++) {
        const uint32_t p = ((volatile uint32_t *)(pm2.fb + P3_UVOFF))[vertical ? i * 256 + 2 : 2 * 256 + i];
        val[i] = (int)((p >> (vertical ? 8 : 16)) & 0xFFu);
    }
    return 0;
}

/* Texels a pixel along a NEAREST strip, unwrapped (each pixel's step taken mod the map, under half of it) */
static double p3_rate(int lg, const int *val)
{
    const int n = 1 << lg, sh = lg == 8 ? 0 : 2;
    long steps = 0;
    int x;
    for (x = 9; x < 248; x++)
        steps += (((val[x] >> sh) - (val[x - 1] >> sh)) % n + n) % n;
    return steps / 239.0;
}

/* texels per unit of s (or t) on the lg map: the coarse U first, then about `fine` texels a pixel */
static double p3_tps(int lg, int vertical, double fine)
{
    static const double Us[] = { 1.0 / 65536, 1.0 / 4096, 1.0 / 256, 1.0 / 16, 1.0, 8.0, 64.0, 512.0 };
    int val[256];
    double sent, r, T = 0;
    unsigned i;
    const double per_texel = (double)pm2_3d_st_mul * (pm2_3d_st_texels ? 1.0 : 1.0 / (1 << lg));
    for (i = 0; i < sizeof Us / sizeof Us[0] && !pm2_dead; i++) {
        sent = Us[i];                           /* (s sent across the strip) */
        if (p3_strip(lg, vertical, sent / per_texel, 0, val) < 0)
            return 0;
        r = p3_rate(lg, val);
        if (r >= 1.0 / 16 && r <= 16) {
            T = r * 256.0 / sent;
            break;
        }
    }
    if (!T)
        return 0;
    sent = fine * 256.0 / T;
    if (p3_strip(lg, vertical, sent / per_texel, 0, val) < 0)
        return 0;
    r = p3_rate(lg, val);
    say("%s-UV map %d %s: coarse %.6g texels per unit, fine (s 0..%.6g) %.5f texels a pixel: %.6g", pm2u_name, 1 << lg,
        vertical ? "t" : "s", T, sent, r, r * 256.0 / sent);
    return r * 256.0 / sent;
}

/* d = r c + o for one strip: the d (in 1/1024ths) with the fewest pixels unlike floor(r x + d) (the middle of the
   run of the best) */
static double p3_fit_d(int lg, const int *val, double r, long *bad)
{
    const int n = 1 << lg, sh = lg == 8 ? 0 : 2;
    long best = 0x7FFFFFFF, m;
    int k, x, first = 0, last = 0;
    for (k = -2048; k < 2048; k++) {
        const double d = k / 1024.0;
        m = 0;
        for (x = 8; x < 248; x++)
            m += ((int)floor(r * x + d) % n + n) % n != (val[x] >> sh);
        if (m < best)
            best = m, first = last = k;
        else if (m == best && k == last + 1)
            last = k;
    }
    *bad = best;
    return (first + last) / 2048.0;
}

/* set_layer 0: measured, and the layer's s and t left as given (st= on the command line) */
static int p3_uvscale(int set_layer)
{
    const int texels0 = pm2_3d_st_texels;
    const float mul0 = pm2_3d_st_mul;
    static const double r1 = 0.3711, r2 = 0.8932;
    int val[256], ax;
    double T, ratio;
    say("%s-STEP uvscale: 8888 index maps at %lx (256: red i, green j) and %lx (64: 4i, 4j), 32-bit strips at %lx; the "
        "layer's s = u x %s%.8g; persp %d, TextureParameterMode %d", pm2u_name, (unsigned long)P3_TOFF,
        (unsigned long)P3_TOFF2, (unsigned long)P3_UVOFF, pm2_3d_st_texels ? "2^lw x " : "", (double)pm2_3d_st_mul,
        pm2_3d_persp, pm2_3d_tex_param);
    memset(&p3_fit, 0, sizeof p3_fit);
    if (p3_index_maps() < 0) {
        check("uvscale", 0, "the index maps couldn't be written");
        return 0;
    }
    p3_fit.T[0] = p3_tps(8, 0, 24);
    p3_fit.T[1] = p3_tps(6, 0, 12);
    p3_fit.T[2] = p3_tps(8, 1, 24);
    if (!p3_fit.T[0] || !p3_fit.T[1] || pm2_dead) {
        check("uvscale", 0, "no strip measured (256: %.6g, 64: %.6g): the layer left as it was", p3_fit.T[0],
              p3_fit.T[1]);
        return 0;
    }
    ratio = p3_fit.T[0] / p3_fit.T[1];          /* (texels per unit of the s sent: absolute, whatever the layer's) */
    T = p3_fit.T[0];
    {
        const double p2 = pow(2.0, floor(log(T) / log(2.0) + 0.5));
        if (fabs(T / p2 - 1) < 0.004)
            T = p2, p3_fit.snapped = 1;
    }
    if (fabs(ratio - 4) < 0.1)                  /* (s counts maps: c maps to 1) */
        pm2_3d_st_texels = 0, pm2_3d_st_mul = (float)(256.0 / T);
    else if (fabs(ratio - 1) < 0.02)            /* (s counts texels, whatever the map) */
        pm2_3d_st_texels = 1, pm2_3d_st_mul = (float)(1.0 / T);
    else {
        check("uvscale", 0, "texels per s %.6g on the 256 map, %.6g on the 64 (ratio %.4f: neither 4 nor 1): the "
              "layer left as it was", p3_fit.T[0], p3_fit.T[1], ratio);
        return 0;
    }
    if (!set_layer)
        pm2_3d_st_texels = texels0, pm2_3d_st_mul = mul0;
    say("%s-UV texels per s %.6g (256), %.6g (64), %.6g (t)%s: the layer sends s = u x %s%.10g", pm2u_name,
        p3_fit.T[0], p3_fit.T[1], p3_fit.T[2], p3_fit.snapped ? ", a power of two within 0.4%: taken as it" : "",
        pm2_3d_st_texels ? "2^lw x " : "", (double)pm2_3d_st_mul);
    /* 3. the sample point and NEAREST's offset, in x (s) and y (t), at two rates */
    for (ax = 0; ax < 2 && !pm2_dead; ax++) {
        double d1, d2;
        long b1, b2;
        if (p3_strip(8, ax, r1 * 256, 0, val) < 0)
            return 0;
        d1 = p3_fit_d(8, val, r1, &b1);
        if (p3_strip(8, ax, r2 * 256, 0, val) < 0)
            return 0;
        d2 = p3_fit_d(8, val, r2, &b2);
        p3_fit.c[ax] = (d1 - d2) / (r1 - r2);
        p3_fit.o[ax] = d1 - r1 * p3_fit.c[ax];
        p3_fit.bad[ax] = b1 + b2;
        say("%s-UV NEAREST in %c: d = %.4f at %.4f texels a pixel (%ld of 240 off), %.4f at %.4f (%ld off): sampled at "
            "%c + %.3f, texel offset %+.3f", pm2u_name, ax ? 'y' : 'x', d1, r1, b1, d2, r2, b2, ax ? 'y' : 'x',
            p3_fit.c[ax], p3_fit.o[ax]);
        {   /* (a drift along the span? the faster strip refitted with its rate free by +-0.3%: a best rate other than
               the one sent says the DDA's step is rounded, not the sample point moved) */
            long best = 0x7FFFFFFF, m;
            double bk = 0, bd = 0;
            int k, j, x;
            for (k = -30; k <= 30; k++) {
                const double rr = r2 * (1 + k / 10000.0);
                for (j = -2048; j < 2048; j++) {
                    const double d = j / 1024.0;
                    m = 0;
                    for (x = 8; x < 248 && m < best; x++)
                        m += ((int)floor(rr * x + d) % 256 + 256) % 256 != val[x];
                    if (m < best || (m == best && abs(k) < abs((int)(bk * 10000))))
                        best = m, bk = k / 10000.0, bd = d;
                }
            }
            say("%s-UV NEAREST in %c, the rate free: %+.2f%% of %.4f texels a pixel, d %.4f, %ld of 240 off (the "
                "rate as sent: %ld off)", pm2u_name, ax ? 'y' : 'x', bk * 100, r2, bd, best, b2);
        }
    }
    /* 4. LINEAR's offset: slopes 1 (the 256 map) and 4 (the 64 map, at 0.2 texels a pixel: no wrap) */
    for (ax = 0; ax < 2 && !pm2_dead; ax++) {
        double m1 = 0, m4 = 0;
        int x;
        if (p3_strip(8, ax, r1 * 256, 1, val) < 0)
            return 0;
        for (x = 8; x < 248; x++)
            m1 += val[x] - r1 * (x + p3_fit.c[ax]);
        if (p3_strip(6, ax, 0.2 * 256, 1, val) < 0)
            return 0;
        for (x = 8; x < 248; x++)
            m4 += val[x] / 4.0 - 0.2 * (x + p3_fit.c[ax]);
        m1 /= 240, m4 /= 240;
        p3_fit.lin[ax] = (4 * m4 - m1) / 3;     /* (m = lin - bias / k: k 1 and 4) */
        p3_fit.round_bias[ax] = (m4 - m1) * 4 / 3;
        say("%s-UV LINEAR in %c: value less the texel position %.4f (slope 1), %.4f (slope 4): offset %+.3f texels, the "
            "output %s (%.3f)", pm2u_name, ax ? 'y' : 'x', m1, m4, p3_fit.lin[ax], p3_fit.round_bias[ax] > 0.25 ?
            "truncated" : "rounded", p3_fit.round_bias[ax]);
    }
    p3_fit.ok = !pm2_dead;
    check("uvscale", p3_fit.ok && fabs(p3_fit.T[2] - p3_fit.T[0]) < 0.01 * p3_fit.T[0], "%.6g texels per s (%s); "
          "sampled at x + %.3f, y + %.3f; NEAREST offset %+.3f, %+.3f (%ld, %ld off); LINEAR %+.3f, %+.3f",
          T, pm2_3d_st_texels ? "texels" : "maps", p3_fit.c[0], p3_fit.c[1], p3_fit.o[0], p3_fit.o[1], p3_fit.bad[0],
          p3_fit.bad[1], p3_fit.lin[0], p3_fit.lin[1]);
    return p3_fit.ok;
}

/* The reference set from uvscale: the texture's sample point and the offsets, snapped to the nearest quarter (a
   fitted 0.497 is the chip's 0.5) */
static void p3_uv_to_ref(void)
{
    int ax;
    if (!p3_fit.ok)
        return;
    /* (the sample point and NEAREST's offset as fitted, to 1/256: the second run's x + 0.475 snapped to 0.5 left
       every NEAREST case ~2.5% off at texel edges; LINEAR's offset to the quarter: its fit carries the output's
       truncation, -0.527 for the chip's -0.5) */
    for (ax = 0; ax < 2; ax++) {
        pr.tex_c[ax] = floor(p3_fit.c[ax] * 256 + 0.5) / 256;
        pr.near_off[ax] = floor(p3_fit.o[ax] * 256 + 0.5) / 256;
        pr.lin_off[ax] = floor(p3_fit.lin[ax] * 4 + 0.5) / 4;
    }
    say("%s-UV the reference: texture sampled at x + %.4f, y + %.4f; NEAREST offsets %+.4f %+.4f, LINEAR %+.2f %+.2f",
        pm2u_name, pr.tex_c[0], pr.tex_c[1], pr.near_off[0], pr.near_off[1], pr.lin_off[0], pr.lin_off[1]);
}

#endif
