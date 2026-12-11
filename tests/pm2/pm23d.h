/* pm23d.h - what the Permedia 2 3D probes (PM2TRI0, PM2TRI; docs/permedia2.md, PM2) share, after pm2util.h: the
 * memory layout at 640x480x16, the mode and the 3D state, the clears by the CPU, a Sync that names a stopped
 * engine, the vertices drawn by the card and the reference alike, the comparison as an HX-TEST, and the texture
 * coordinates' scale measured (uvscale: the references don't say what s and t are in). */
#ifndef PM2_PM23D_H
#define PM2_PM23D_H
#include "pm2util.h"
#include "pm2/tri.h"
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

/* ---- uvscale: what the chip makes of s and t. A map of ARGB8888 texels whose red is the column and green the row
   (exact through the units at 32 bits), drawn COPY NEAREST REPEAT on a 256 x 4 strip at 32 bits off screen, u from
   0 to U across it: the texel each pixel shows, unwrapped, gives texels a pixel, so texels per unit of the s the
   layer sent (st_texels 0, st_mul 1: s = u). Done for several U (the first whose rate lies in 1/16..16 texels a
   pixel is taken), on a 256-wide map and a 64-wide one (texels per s the same: s counts texels; four times fewer:
   s counts maps), and in v. The sample's offset is fitted too: pixel centres at x or x + 0.5, the texel floor
   with 0 or -0.5. */
typedef struct {
    double tps;                         /* texels per unit of s (0: no good measurement) */
    double rate;                        /* texels a pixel at the U taken */
    double U;
    int fit_c2, fit_o2;                 /* the best: pixel centre (0 or 1 halves), texel offset (-1, 0, 1 halves) */
    long fit_bad, fit_n;
} p3_uv;

static uint32_t *p3_idx256, *p3_idx64;
static int p3_fit_c2 = 1, p3_fit_o2;          /* uvscale's fit on the 256 map (centre x + 0.5, offset 0 by default) */

static int p3_index_maps(void)
{
    static pm2_texture t;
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
            p3_idx64[j * 64 + i] = 0xFF000000u | (uint32_t)i << 16 | (uint32_t)j << 8 | 0xA5u;
    memset(&t, 0, sizeof t);
    t.base = P3_TOFF, t.fmt = PM2_TF_8888, t.lw = t.lh = 8;
    if (pm2_tex_load(&t, p3_idx256) < 0)
        return -1;
    t.base = P3_TOFF2, t.lw = t.lh = 6;
    return pm2_tex_load(&t, p3_idx64);
}

/* One strip: s from 0 to U across 256 pixels (vertical: t, the column fixed), the map lg x lg; reads the middle
   row back. Returns texels a pixel (unwrapped), and the fit's counts. */
static double p3_uv_strip(int lg, int vertical, double U, p3_uv *o)
{
    const int n = 1 << lg;
    pm2_texture t;
    pm2_vertex v[4];
    static int idx[256];
    volatile uint32_t *row = (volatile uint32_t *)(pm2.fb + P3_UVOFF + 2u * 256u * 4u);
    long steps = 0;
    int x, k, c2, o2;
    memset(&t, 0, sizeof t);
    t.base = lg == 8 ? P3_TOFF : P3_TOFF2, t.fmt = PM2_TF_8888, t.lw = t.lh = lg;
    t.wrap_s = t.wrap_t = PM2_WRAP_REPEAT, t.env = PM2_ENV_COPY;
    for (x = 0; x < 256 * 4; x++)
        ((volatile uint32_t *)(pm2.fb + P3_UVOFF))[x] = 0;
    pm2_3d_target(P3_UVOFF, 256, 32, 256, 4);
    pm2_3d_texture(&t);
    for (k = 0; k < 4; k++) {
        v[k] = p3_v(k & 1 ? 256.0f : 0.0f, k & 2 ? 4.0f : 0.0f, 0, 0xFFFFFFFFu);
        if (vertical)
            v[k].u = (float)(3.5 / n), v[k].v = (float)(k & 1 ? U : 0);
        else
            v[k].u = (float)(k & 1 ? U : 0), v[k].v = (float)(3.5 / n);
    }
    (void)pm2_tri(&v[0], &v[1], &v[2]);
    (void)pm2_tri(&v[1], &v[3], &v[2]);
    pm2_3d_texture(NULL);
    pm2_3d_target(0, W, 16, W, H);
    if (!p3_synced("uvscale"))
        return 0;
    for (x = 0; x < 256; x++)
        idx[x] = (int)((row[x] >> (vertical ? 8 : 16)) & 0xFFu);
    for (x = 9; x < 248; x++)                   /* (unwrapped: the step mod n, at most half the map) */
        steps += ((idx[x] - idx[x - 1]) % n + n) % n;
    /* the fit: texel = floor(T s(x + c) + o), T from the rate */
    o->fit_n = 0, o->fit_bad = 0x7FFFFFFF;
    for (c2 = 0; c2 <= 1; c2++)
        for (o2 = -1; o2 <= 1; o2++) {
            const double rate = (double)steps / 239.0;
            long bad = 0;
            for (x = 8; x < 248; x++) {
                const double tex = rate * (x + 0.5 * c2) + 0.5 * o2;
                bad += ((int)floor(tex) % n + n) % n != idx[x];
            }
            if (bad < o->fit_bad)
                o->fit_bad = bad, o->fit_c2 = c2, o->fit_o2 = o2;
        }
    o->fit_n = 240;
    say("%s-UV map %d, %s from 0 to %.6g across 256 pixels: %ld texel steps in 239 pixels (%.5f a pixel); texels "
        "at x 8, 128, 247: %d %d %d; the fit: centre %s, texel offset %+.1f, %ld of 240 off", pm2u_name, n,
        vertical ? "t" : "s", U, steps, steps / 239.0, idx[8], idx[128], idx[247], o->fit_c2 ? "x + 0.5" : "x",
        0.5 * o->fit_o2, o->fit_bad);
    return steps / 239.0;
}

/* texels per unit of s on an lg map: the first U giving 1/16..16 texels a pixel */
static void p3_uv_measure(int lg, int vertical, p3_uv *o)
{
    static const double Us[] = { 1.0 / 65536, 1.0 / 4096, 1.0 / 256, 1.0 / 16, 1.0, 8.0, 64.0, 512.0 };
    unsigned i;
    memset(o, 0, sizeof *o);
    for (i = 0; i < sizeof Us / sizeof Us[0] && !pm2_dead; i++) {
        const double r = p3_uv_strip(lg, vertical, Us[i], o);
        if (r >= 1.0 / 16 && r <= 16) {
            o->rate = r, o->U = Us[i], o->tps = r * 256.0 / Us[i];
            return;
        }
    }
}

/* All of it: the layer's st_texels and st_mul set from s on the two maps (t checked against s); 1 if set */
static int p3_uvscale(void)
{
    p3_uv s256, s64, t256;
    double ratio;
    const int texels0 = pm2_3d_st_texels;
    const float mul0 = pm2_3d_st_mul;
    say("%s-STEP uvscale: 8888 index maps (red the column, green the row) at %lx (256) and %lx (64), strips of 256 x 4 "
        "at 32 bits at %lx; the layer's s = u (st_texels 0, st_mul 1); persp %d, TextureParameterMode %d", pm2u_name,
        (unsigned long)P3_TOFF, (unsigned long)P3_TOFF2, (unsigned long)P3_UVOFF, pm2_3d_persp, pm2_3d_tex_param);
    if (p3_index_maps() < 0) {
        check("uvscale", 0, "the index maps couldn't be written");
        return 0;
    }
    pm2_3d_st_texels = 0, pm2_3d_st_mul = 1.0f;
    p3_uv_measure(8, 0, &s256);
    p3_uv_measure(6, 0, &s64);
    p3_uv_measure(8, 1, &t256);
    pm2_3d_st_texels = texels0, pm2_3d_st_mul = mul0;
    if (!s256.tps || !s64.tps) {
        check("uvscale", 0, "no strip gave 1/16..16 texels a pixel (256: %.6g, 64: %.6g texels per s): the layer's "
              "s and t left as they were (st_texels %d, st_mul %g)", s256.tps, s64.tps, pm2_3d_st_texels,
              (double)pm2_3d_st_mul);
        return 0;
    }
    p3_fit_c2 = s256.fit_c2, p3_fit_o2 = s256.fit_o2;
    ratio = s256.tps / s64.tps;
    if (fabs(ratio - 4) < 0.2)                  /* (s counts maps: 1 = c maps) */
        pm2_3d_st_texels = 0, pm2_3d_st_mul = (float)(256.0 / s256.tps);
    else if (fabs(ratio - 1) < 0.05)            /* (s counts texels: 1 = T texels whatever the map) */
        pm2_3d_st_texels = 1, pm2_3d_st_mul = (float)(1.0 / s256.tps);
    else {
        check("uvscale", 0, "texels per s %.6g on the 256 map, %.6g on the 64 (ratio %.3f: neither 4, maps, nor 1, "
              "texels): left as they were", s256.tps, s64.tps, ratio);
        return 0;
    }
    check("uvscale", fabs(t256.tps - s256.tps) < 0.05 * s256.tps, "texels per unit of s: %.6g on a 256 map, %.6g on a "
          "64 (s counts %s); t %.6g; the layer now sends s = u x %s%.6g (st_texels %d, st_mul %.8g); the sample: "
          "centre %s, texel offset %+.1f (%ld of 240 off)", s256.tps, s64.tps, pm2_3d_st_texels ? "texels" : "maps",
          t256.tps, pm2_3d_st_texels ? "2^lw x " : "", (double)pm2_3d_st_mul, pm2_3d_st_texels,
          (double)pm2_3d_st_mul, s256.fit_c2 ? "x + 0.5" : "x", 0.5 * s256.fit_o2, s256.fit_bad);
    return 1;
}

#endif
