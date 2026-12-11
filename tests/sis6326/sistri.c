/* sistri.c - SISTRI: the SiS 6326's 3D engine against OpenGL's rules (docs/sis6326.md, SI2; VTRI's scenes,
 * tests/virge/vtri.c, with its reference carried to the 6326 in sisref.c). At 640x480 in 16-bit colour (565; 555
 * with "15"), into the screen, with the Z buffer at 5 MB and the textures at 6 MB (the upper 4 MB, through the 8 MB
 * window: whether the 3D engine reaches it is the open question; "low" puts them at 1 MB and 2 MB). Each case:
 * triangles drawn by the chip and by the reference, the screen compared pixel by pixel (coverage, and the colour
 * within tol steps of 5 bits), passing when no more than a fraction of the drawn pixels is off.
 *
 *   SISTRI [n=N] [only=CASE] [xyb=F] [uvb=F] [zs=65535|65536] [k=MIN,MAX] [low] [15] [notq]
 *
 *   n         triangles a case (60; the textured ones half)          only=CASE   that case alone
 *   xyb, uvb  sis_3d_xy_bias, sis_3d_uv_bias (SISTRI0's centres: xyb=-0.5 when the chip samples at whole pixels)
 *   zs        the reference's Z16 scale (65536 by default: Utah-GLX's (z + 0.5) / 65536; SISTRI0 measures it)
 *   k         texels a pixel for every textured case                  15   the 555 destination (mode 110h)
 *
 * The cases (each an HX-TEST):
 *   random, mesh (shared edges: every pixel once), flat (vertex c's colour), zbuf (LESS, written),
 *   zfunc-never ... zfunc-always (each of the eight over a layer at z 0.5), blend (SRC_ALPHA, ONE_MINUS_SRC_ALPHA by
 *   the vertices' alpha), blend-S-D (a dozen factor pairs: every source and destination factor at least once; DST_ALPHA
 *   taken as 1 for 565), atest-never ... atest-always (against 128), fog (the vertices' factors: both directions
 *   tried, the one that fits said);
 *   tex-nearest, tex-linear, tex-persp, tex-persp-linear, tex-mip, tex-mip-linear, tex-trilinear, tex-modulate,
 *   tex-decal, tex-8888, tex-1555, tex-555, tex-l8, tex-al88, tex-mirror, tex-clamp, tex-nonsquare, tex-alpha,
 *   tex-fog.
 * HX-STAT-like lines SISTRI-CASE before each give its set-up.
 *
 * Writes: the layer's (sis6326.h) and its 3D registers; the 2D engine clears the screen (and Z with "low"); the CPU
 * writes the Z buffer above 4 MB and the textures. Everything put back at the end (test "restore"). Output: HX lines
 * on COM1 and in <HX_OUT or C:\OUT>\SISTRI.TXT. */
#include "hx.h"
#include "sisrun.h"
#include "sisref.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define MB (1u << 20)

static uint32_t zoff = 5 * MB, toff = 6 * MB;
static int pitch, bpp = 16, low, ntri = 60, fog_inverted = -1;
static const char *only;
static float kover[2];
static unsigned seed = 7;

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}

static float rf(float lo, float hi) { return lo + (hi - lo) * (float)rnd(100000) / 100000.0f; }
static int want(const char *name) { return !only || !strcmp(only, name); }

/* ---- drawing on both */

static void to_ref(const sis_vertex *s, sr_vertex *r)
{
    r->x = s->x, r->y = s->y, r->z = s->z, r->w = s->w;
    r->r = (s->argb >> 16) & 255, r->g = (s->argb >> 8) & 255, r->b = s->argb & 255, r->a = s->argb >> 24;
    r->f = s->fs >> 24, r->u = s->u, r->v = s->v;
}

static void both(const sis_vertex *a, const sis_vertex *b, const sis_vertex *c)
{
    sr_vertex ra, rb, rc;
    to_ref(a, &ra), to_ref(b, &rb), to_ref(c, &rc);
    (void)sis_tri(a, b, c);
    sr_tri(&ra, &rb, &rc);
}

static float bx, by;

static void random_box(void) { bx = rf(2, W - 152), by = rf(2, H - 152); }

static uint32_t argb(float r, float g, float b, float a)
{
    return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

static void random_vertex(sis_vertex *v)
{
    memset(v, 0, sizeof *v);
    v->x = bx + rf(0, 150), v->y = by + rf(0, 150), v->z = rf(0, 1), v->w = 1;
    v->argb = argb(rf(16, 255), rf(16, 255), rf(16, 255), 255);     /* (never black: black is "not drawn") */
    v->fs = 0xFF000000u;
}

/* The screen black, Z far, the reference likewise; the state off on both */
static void clear(void)
{
    sis_set_target(0, pitch, bpp);
    sis_set_clip(0, 0, W, H);
    sis_fill(0, 0, W, H, 0);
    if (low) {
        sis_set_target(zoff, pitch, 16);
        sis_fill(0, 0, W, H, 0xFFFF);
    } else {
        volatile uint32_t *z = (volatile uint32_t *)(sis.fb + zoff);
        uint32_t i;
        (void)sis_sync(2000000);
        for (i = 0; i < (uint32_t)pitch * H / 4; i++)
            z[i] = 0xFFFFFFFFu;
    }
    (void)sis_sync(2000000);
    sr_reset(bpp);
    sr_clear(0, 0xFFFF);
    sis_3d_texture(NULL);
    sis_3d_depth(0, SIS_Z_ALWAYS, 0);
    sis_3d_blend(0, SIS_BF_ONE, SIS_BF_ZERO);
    sis_3d_alpha_test(0, SIS_Z_ALWAYS, 0);
    sis_3d_fog(0, 0);
    sis_3d_flat(0);
}

static int compare(const char *name, double max_frac, int tol)
{
    sr_result r;
    int ok;
    if (sis_3d_sync(4000000) < 0) {
        hx_test(name, 0, "the engine stuck: %s (%04x)", sis_dead_why, sis_dead_status);
        return 0;
    }
    sr_compare(sis.fb, pitch, tol, &r);
    ok = r.drawn > 0 && r.cover <= max_frac * r.drawn && r.colour <= max_frac * r.drawn;
    hx_test(name, ok, "%ld drawn; coverage %ld, colour %ld off (steps 1/2/3+: %ld/%ld/%ld)%s%s", r.drawn, r.cover,
            r.colour, r.hist[1], r.hist[2], r.hist[3], r.first[0] ? "; first: " : "", r.first);
    return ok;
}

/* A layer of Gouraud triangles under what follows (for blending: a background that isn't black) */
static void base_layer(int n)
{
    int i;
    for (i = 0; i < n; i++) {
        sis_vertex v[3];
        random_box();
        random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
        both(&v[0], &v[1], &v[2]);
    }
}

/* ---- the untextured cases */

static void plain_cases(void)
{
    static const char *zname[8] = { "never", "less", "equal", "lequal", "greater", "notequal", "gequal", "always" };
    static const int pairs[][2] = {
        { SIS_BF_ONE, SIS_BF_ZERO }, { SIS_BF_ONE, SIS_BF_ONE }, { SIS_BF_ZERO, SIS_BF_SRC_COLOR },
        { SIS_BF_DST_COLOR, SIS_BF_ZERO }, { SIS_BF_INV_DST_COLOR, SIS_BF_ONE }, { SIS_BF_SRC_ALPHA, SIS_BF_ONE },
        { SIS_BF_INV_SRC_ALPHA, SIS_BF_SRC_ALPHA }, { SIS_BF_ONE, SIS_BF_INV_SRC_COLOR },
        { SIS_BF_SRC_ALPHA_SAT, SIS_BF_ONE }, { SIS_BF_DST_ALPHA, SIS_BF_ZERO }, { SIS_BF_ONE, SIS_BF_INV_DST_ALPHA },
        { SIS_BF_ONE, SIS_BF_DST_ALPHA }, { SIS_BF_INV_DST_ALPHA, SIS_BF_ONE }, { SIS_BF_BOTH_SRC_ALPHA, SIS_BF_ZERO },
        { SIS_BF_BOTH_INV_SRC_ALPHA, SIS_BF_ZERO },
    };
    sis_vertex v[3];
    char n[40];
    int i, f, p;

    if (want("random")) {
        clear();
        sisrun_step("random: %d Gouraud triangles, no Z, drawn over each other", ntri);
        for (i = 0; i < ntri; i++) {
            random_box();
            random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
            both(&v[0], &v[1], &v[2]);
        }
        compare("random", 0.002, 1);
    }
    if (want("mesh")) {
        static sis_vertex g[7][9];
        int j, k;
        clear();
        sisrun_step("mesh: 8 x 6 jittered quads, two triangles each (a gap or a pixel twice shows as coverage)");
        for (j = 0; j < 7; j++)
            for (k = 0; k < 9; k++) {
                sis_vertex *q = &g[j][k];
                memset(q, 0, sizeof *q);
                q->x = 100 + k * 37.5f + (k && k < 8 ? rf(-12, 12) : 0);
                q->y = 100 + j * 37.0f + (j && j < 6 ? rf(-12, 12) : 0);
                q->w = 1, q->argb = argb(rf(20, 255), rf(20, 255), rf(20, 255), 255), q->fs = 0xFF000000u;
            }
        for (j = 0; j < 6; j++)
            for (k = 0; k < 8; k++) {
                both(&g[j][k], &g[j][k + 1], &g[j + 1][k]);
                both(&g[j][k + 1], &g[j + 1][k + 1], &g[j + 1][k]);
            }
        compare("mesh", 0.002, 1);
    }
    if (want("flat")) {
        clear();
        sisrun_step("flat: %d triangles flat-shaded (vertex c's colour, TSHMD from where c sorted)", ntri);
        sis_3d_flat(1), sr.flat = 1;
        for (i = 0; i < ntri; i++) {
            random_box();
            random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
            both(&v[0], &v[1], &v[2]);
        }
        compare("flat", 0.002, 1);
    }
    if (want("zbuf")) {
        clear();
        sisrun_step("zbuf: %d triangles with depth, LESS and written, Z at %06lx", ntri, (unsigned long)zoff);
        sis_3d_depth(1, SIS_Z_LESS, 1), sr.ztest = 1, sr.zfunc = SIS_Z_LESS, sr.zwrite = 1;
        for (i = 0; i < ntri; i++) {
            if (i % 6 == 0)
                random_box();
            random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
            both(&v[0], &v[1], &v[2]);
        }
        compare("zbuf", 0.005, 1);
    }
    for (f = 0; f < 8; f++) {
        snprintf(n, sizeof n, "zfunc-%s", zname[f]);
        if (!want(n) && !want("zfunc"))
            continue;
        clear();
        sisrun_step("%s: a layer at z 0.5 (ALWAYS, written), then triangles at z 0.5 or random (%s, written)", n,
                    zname[f]);
        sis_3d_depth(1, SIS_Z_ALWAYS, 1), sr.ztest = 1, sr.zfunc = SIS_Z_ALWAYS, sr.zwrite = 1;
        for (i = 0; i < 12; i++) {
            if (i % 3 == 0)
                random_box();
            random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
            v[0].z = v[1].z = v[2].z = 0.5f;
            both(&v[0], &v[1], &v[2]);
        }
        sis_3d_depth(1, f, 1), sr.zfunc = f;
        for (i = 0; i < 24; i++) {
            if (i % 3 == 0)
                random_box();
            random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
            if (i & 1)
                v[0].z = v[1].z = v[2].z = 0.5f;
            both(&v[0], &v[1], &v[2]);
        }
        compare(n, 0.01, 1);
    }
    if (want("blend")) {
        clear();
        sisrun_step("blend: %d triangles, a quarter opaque, the rest SRC_ALPHA / ONE_MINUS_SRC_ALPHA by the "
                    "vertices' alpha", ntri);
        for (i = 0; i < ntri; i++) {
            if (i % 4 == 0)
                random_box();
            random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
            sis_3d_blend(i % 4 != 0, SIS_BF_SRC_ALPHA, SIS_BF_INV_SRC_ALPHA);
            sr.blend = i % 4 != 0, sr.src = SIS_BF_SRC_ALPHA, sr.dst = SIS_BF_INV_SRC_ALPHA;
            v[0].argb = (v[0].argb & 0xFFFFFFu) | (uint32_t)rf(0, 255) << 24;
            v[1].argb = (v[1].argb & 0xFFFFFFu) | (uint32_t)rf(0, 255) << 24;
            v[2].argb = (v[2].argb & 0xFFFFFFu) | (uint32_t)rf(0, 255) << 24;
            both(&v[0], &v[1], &v[2]);
        }
        compare("blend", 0.005, 2);
    }
    for (p = 0; p < (int)(sizeof pairs / sizeof pairs[0]); p++) {
        snprintf(n, sizeof n, "blend-%d-%d", pairs[p][0], pairs[p][1]);
        if (!want(n) && !want("blendfactors"))
            continue;
        clear();
        sisrun_step("%s: a Gouraud layer, then 16 triangles blended, source factor %d, destination %d (the chip's "
                    "codes; DST_ALPHA taken as 1)", n, pairs[p][0], pairs[p][1]);
        base_layer(12);
        sis_3d_blend(1, pairs[p][0], pairs[p][1]), sr.blend = 1, sr.src = pairs[p][0], sr.dst = pairs[p][1];
        for (i = 0; i < 16; i++) {
            if (i % 4 == 0)
                random_box();
            random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
            v[0].argb = (v[0].argb & 0xFFFFFFu) | (uint32_t)rf(0, 255) << 24;
            v[1].argb = (v[1].argb & 0xFFFFFFu) | (uint32_t)rf(0, 255) << 24;
            v[2].argb = (v[2].argb & 0xFFFFFFu) | (uint32_t)rf(0, 255) << 24;
            both(&v[0], &v[1], &v[2]);
        }
        compare(n, 0.01, 2);
    }
    for (f = 0; f < 8; f++) {
        snprintf(n, sizeof n, "atest-%s", zname[f]);
        if (!want(n) && !want("atest"))
            continue;
        clear();
        sisrun_step("%s: %d triangles with random vertex alpha, the alpha test %s against 128", n, ntri / 2, zname[f]);
        sis_3d_alpha_test(1, f, 128), sr.atest = 1, sr.afunc = f, sr.aref = 128;
        for (i = 0; i < ntri / 2; i++) {
            random_box();
            random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
            v[0].argb = (v[0].argb & 0xFFFFFFu) | (uint32_t)rf(0, 255) << 24;
            v[1].argb = (v[1].argb & 0xFFFFFFu) | (uint32_t)rf(0, 255) << 24;
            v[2].argb = (v[2].argb & 0xFFFFFFu) | (uint32_t)rf(0, 255) << 24;
            both(&v[0], &v[1], &v[2]);
        }
        compare(n, 0.01, 1);
    }
    if (want("fog")) {
        int inv, fits[2] = { 0, 0 };
        const unsigned keep = seed;
        for (inv = 0; inv < 2; inv++) {
            sr_result r;
            seed = keep;                    /* (the same triangles both times) */
            clear();
            sisrun_step("fog: %d Gouraud triangles, random fog factors, the fog colour c86432; the reference's fog "
                        "with 255 = %s", ntri, inv ? "all fog" : "no fog (Direct3D's)");
            sis_3d_fog(1, 0xC86432), sr.fog = 1, sr.fogc = 0xC86432, sr.fog_inverted = inv;
            for (i = 0; i < ntri; i++) {
                random_box();
                random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
                v[0].fs = (uint32_t)rf(0, 255) << 24, v[1].fs = (uint32_t)rf(0, 255) << 24;
                v[2].fs = (uint32_t)rf(0, 255) << 24;
                both(&v[0], &v[1], &v[2]);
            }
            if (sis_3d_sync(4000000) < 0)
                break;
            sr_compare(sis.fb, pitch, 2, &r);
            fits[inv] = r.drawn > 0 && r.cover <= 0.005 * r.drawn && r.colour <= 0.005 * r.drawn;
            hx_log("SISTRI-FOG 255 = %s: %ld drawn, coverage %ld, colour %ld off (1/2/3+: %ld/%ld/%ld)%s%s",
                   inv ? "all fog" : "no fog", r.drawn, r.cover, r.colour, r.hist[1], r.hist[2], r.hist[3],
                   r.first[0] ? "; first: " : "", r.first);
        }
        fog_inverted = fits[1] && !fits[0] ? 1 : 0;
        hx_test("fog", fits[0] || fits[1], "%s", fits[0] && fits[1] ? "both directions fit (?)" : fits[0] ?
                "255 = no fog (Direct3D's)" : fits[1] ? "255 = all fog" : "neither direction fits (SISTRI-FOG)");
    }
}

/* ---- textures */

typedef struct {
    const char *name;
    int fmt, lw, lh, levels, mag, min, wrap_u, wrap_v, env, persp, blend, fog;
    float kmin, kmax, tmin, tmax;           /* texels a pixel; the coordinates' offset range */
    double frac;
    int tol;
} tex_case_t;

static const tex_case_t tex_cases[] = {
    { "tex-nearest", SIS_TEX_RGB565, 8, 8, 1, 0, SIS_MIN_NEAREST, 0, 0, SIS_ENV_REPLACE, 0, 0, 0, 0.2f, 1.5f, -2, 2, 0.03, 1 },
    { "tex-linear", SIS_TEX_RGB565, 8, 8, 1, 1, SIS_MIN_LINEAR, 0, 0, SIS_ENV_REPLACE, 0, 0, 0, 0.2f, 1.5f, -2, 2, 0.01, 2 },
    { "tex-persp", SIS_TEX_RGB565, 8, 8, 1, 0, SIS_MIN_NEAREST, 0, 0, SIS_ENV_REPLACE, 1, 0, 0, 0.2f, 1.0f, -2, 2, 0.03, 1 },
    { "tex-persp-linear", SIS_TEX_RGB565, 8, 8, 1, 1, SIS_MIN_LINEAR, 0, 0, SIS_ENV_REPLACE, 1, 0, 0, 0.2f, 1.0f, -2, 2, 0.01, 2 },
    { "tex-mip", SIS_TEX_RGB565, 7, 7, 8, 0, SIS_MIN_NEAREST_MIP_NEAREST, 0, 0, SIS_ENV_REPLACE, 0, 0, 0, 0.5f, 6.0f, -2, 2, 0.05, 1 },
    { "tex-mip-linear", SIS_TEX_RGB565, 7, 7, 8, 1, SIS_MIN_LINEAR_MIP_NEAREST, 0, 0, SIS_ENV_REPLACE, 0, 0, 0, 0.5f, 6.0f, -2, 2, 0.05, 2 },
    { "tex-trilinear", SIS_TEX_RGB565, 7, 7, 8, 1, SIS_MIN_LINEAR_MIP_LINEAR, 0, 0, SIS_ENV_REPLACE, 0, 0, 0, 0.5f, 6.0f, -2, 2, 0.08, 3 },
    { "tex-modulate", SIS_TEX_ARGB4444, 6, 6, 1, 1, SIS_MIN_LINEAR, 0, 0, SIS_ENV_MODULATE, 0, 0, 0, 0.1f, 1.0f, -2, 2, 0.02, 1 },
    { "tex-decal", SIS_TEX_ARGB4444, 6, 6, 1, 0, SIS_MIN_NEAREST, 0, 0, SIS_ENV_DECAL, 0, 0, 0, 0.1f, 1.0f, -2, 2, 0.02, 2 },
    { "tex-8888", SIS_TEX_ARGB8888, 5, 5, 1, 0, SIS_MIN_NEAREST, 0, 0, SIS_ENV_REPLACE, 1, 0, 0, 0.05f, 0.5f, -2, 2, 0.03, 1 },
    { "tex-1555", SIS_TEX_ARGB1555, 8, 8, 1, 0, SIS_MIN_NEAREST, 0, 0, SIS_ENV_REPLACE, 0, 0, 0, 0.2f, 1.5f, -2, 2, 0.03, 1 },
    { "tex-555", SIS_TEX_RGB555, 8, 8, 1, 0, SIS_MIN_NEAREST, 0, 0, SIS_ENV_REPLACE, 0, 0, 0, 0.2f, 1.5f, -2, 2, 0.03, 1 },
    { "tex-l8", SIS_TEX_L8, 6, 6, 1, 0, SIS_MIN_NEAREST, 0, 0, SIS_ENV_REPLACE, 0, 0, 0, 0.1f, 1.0f, -2, 2, 0.03, 1 },
    { "tex-al88", SIS_TEX_AL88, 6, 6, 1, 0, SIS_MIN_NEAREST, 0, 0, SIS_ENV_MODULATE, 0, 1, 0, 0.1f, 1.0f, -2, 2, 0.03, 2 },
    { "tex-mirror", SIS_TEX_RGB565, 6, 6, 1, 0, SIS_MIN_NEAREST, 1, 1, SIS_ENV_REPLACE, 0, 0, 0, 0.5f, 3.0f, -3, 3, 0.03, 1 },
    { "tex-clamp", SIS_TEX_RGB565, 6, 6, 1, 0, SIS_MIN_NEAREST, 2, 2, SIS_ENV_REPLACE, 0, 0, 0, 0.5f, 2.0f, -1, 1, 0.03, 1 },
    { "tex-nonsquare", SIS_TEX_RGB565, 6, 4, 1, 0, SIS_MIN_NEAREST, 0, 0, SIS_ENV_REPLACE, 0, 0, 0, 0.2f, 1.0f, -2, 2, 0.03, 1 },
    { "tex-alpha", SIS_TEX_ARGB4444, 8, 8, 1, 1, SIS_MIN_LINEAR, 0, 0, SIS_ENV_REPLACE, 0, 1, 0, 0.2f, 1.0f, -2, 2, 0.02, 2 },
    { "tex-fog", SIS_TEX_RGB565, 8, 8, 1, 1, SIS_MIN_LINEAR, 0, 0, SIS_ENV_REPLACE, 0, 0, 1, 0.2f, 1.0f, -2, 2, 0.02, 2 },
};

static uint32_t *tl[10];
static uint8_t *tbuf;

/* A texel of the format from 8-bit channels: its bytes at out, its value as the chip reads it (ARGB8888) returned */
static uint32_t make_texel(int fmt, unsigned r, unsigned g, unsigned b, unsigned a, uint8_t *out)
{
    uint32_t h;
    switch (fmt) {
    case SIS_TEX_RGB565:
        h = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
        r = (r >> 3) << 3 | r >> 5, g = (g >> 2) << 2 | g >> 6, b = (b >> 3) << 3 | b >> 5, a = 255;
        break;
    case SIS_TEX_RGB555:
        h = (r >> 3) << 10 | (g >> 3) << 5 | b >> 3;
        r = (r >> 3) << 3 | r >> 5, g = (g >> 3) << 3 | g >> 5, b = (b >> 3) << 3 | b >> 5, a = 255;
        break;
    case SIS_TEX_ARGB1555:
        h = (a >= 128u) << 15 | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3;
        r = (r >> 3) << 3 | r >> 5, g = (g >> 3) << 3 | g >> 5, b = (b >> 3) << 3 | b >> 5, a = a >= 128 ? 255 : 0;
        break;
    case SIS_TEX_ARGB4444:
        h = (a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4;
        r = (r >> 4) * 17, g = (g >> 4) * 17, b = (b >> 4) * 17, a = (a >> 4) * 17;
        break;
    case SIS_TEX_L8:
        out[0] = (uint8_t)r;
        return 0xFF000000u | r << 16 | r << 8 | r;
    case SIS_TEX_AL88:                      /* (A the high byte, L the low: as ARGB's order; SISTRI says) */
        out[0] = (uint8_t)r, out[1] = (uint8_t)a;
        return a << 24 | r << 16 | r << 8 | r;
    default:                                /* ARGB8888 */
        h = a << 24 | r << 16 | g << 8 | b;
        memcpy(out, &h, 4);
        return h;
    }
    out[0] = (uint8_t)h, out[1] = (uint8_t)(h >> 8);
    return a << 24 | r << 16 | g << 8 | b;
}

static int make_texture(const tex_case_t *c, sis_texture *t)
{
    const int tb = sis_tex_texel_bytes(c->fmt), cmin = c->env == SIS_ENV_MODULATE ? 96 : 40;
    const int alpha = c->fmt == SIS_TEX_ARGB1555 || c->fmt == SIS_TEX_ARGB4444 || c->fmt == SIS_TEX_ARGB8888 ||
                      c->fmt == SIS_TEX_AL88;
    int n, i;
    memset(t, 0, sizeof *t);
    t->base = toff, t->fmt = c->fmt, t->lw = c->lw, t->lh = c->lh, t->levels = c->levels;
    t->mag_linear = c->mag, t->min_filter = c->min, t->wrap_u = c->wrap_u, t->wrap_v = c->wrap_v;
    t->env = c->env, t->persp = c->persp;
    if (!tbuf && !(tbuf = malloc(256 * 256 * 4)))
        return -1;
    for (n = 0; n < c->levels; n++) {
        const int w = sis_tex_level_w(t, n), h = sis_tex_level_h(t, n);
        free(tl[n]);
        if (!(tl[n] = malloc((size_t)w * (size_t)h * 4)))
            return -1;
        for (i = 0; i < w * h; i++) {
            const unsigned r = cmin + rnd(256 - cmin), g = cmin + rnd(256 - cmin), b = cmin + rnd(256 - cmin);
            const unsigned a = alpha ? (c->env == SIS_ENV_DECAL || c->blend ? rnd(256) : 128 + rnd(128)) : 255;
            tl[n][i] = make_texel(c->fmt, r, g, b, a, tbuf + (size_t)i * (size_t)tb);
        }
        if (sis_tex_load(t, n, tbuf) < 0)
            return -1;
    }
    sr.tex = 1, sr.env = c->env, sr.lw = c->lw, sr.lh = c->lh, sr.levels = c->levels, sr.mag_linear = c->mag;
    sr.min_filter = c->min, sr.wrap_u = c->wrap_u, sr.wrap_v = c->wrap_v, sr.persp = c->persp, sr.has_alpha = alpha;
    for (n = 0; n < c->levels; n++)
        sr.texel[n] = tl[n];
    return 0;
}

/* Texture coordinates: a random rotation and scale of the screen (k texels of level 0 a pixel) and offset; 1/w from
 * qmin to 1 with perspective (the chip's W, at most 1 as Utah-GLX keeps it) */
static void map_texture(sis_vertex *v, float kmin, float kmax, float tmin, float tmax, float qmin, int lw, int lh)
{
    const double th = rf(0, 6.2832f), k = rf(kmin, kmax), s0 = rf(tmin, tmax), t0 = rf(tmin, tmax);
    const double cs = cos(th) * k, sn = sin(th) * k;
    int i;
    for (i = 0; i < 3; i++) {
        const double dx = v[i].x - bx, dy = v[i].y - by;
        v[i].u = (float)(s0 + (dx * cs - dy * sn) / ldexp(1.0, lw));
        v[i].v = (float)(t0 + (dx * sn + dy * cs) / ldexp(1.0, lh));
        v[i].w = qmin < 1 ? rf(qmin, 1) : 1;
    }
}

static void tex_cases_run(void)
{
    unsigned k;
    for (k = 0; k < sizeof tex_cases / sizeof tex_cases[0]; k++) {
        const tex_case_t *c = &tex_cases[k];
        sis_texture t;
        int i, ntex = ntri / 2 > 4 ? ntri / 2 : 4;
        float kmin = c->kmin, kmax = c->kmax;
        if (!want(c->name) || sis_dead)
            continue;
        if (kover[1] > 0)
            kmin = kover[0], kmax = kover[1];
        clear();
        hx_log("SISTRI-CASE %s: format %02x %dx%d, %d levels, mag %d min %d, wrap %d/%d, env %d%s%s%s, %.2f-%.2f "
               "texels a pixel, at %06lx", c->name, c->fmt, 1 << c->lw, 1 << c->lh, c->levels, c->mag, c->min,
               c->wrap_u, c->wrap_v, c->env, c->persp ? ", perspective" : "", c->blend ? ", blended by its alpha" : "",
               c->fog ? ", fogged" : "", kmin, kmax, (unsigned long)toff);
        sisrun_step("%s: %s%d triangles textured", c->name, c->blend ? "a Gouraud layer, then " : "", ntex);
        if (c->blend)
            base_layer(ntex / 2);
        if (make_texture(c, &t) < 0) {
            hx_test(c->name, 0, "the texture couldn't be made or written at %06lx", (unsigned long)toff);
            continue;
        }
        sis_3d_texture(&t);
        if (c->blend)
            sis_3d_blend(1, SIS_BF_SRC_ALPHA, SIS_BF_INV_SRC_ALPHA), sr.blend = 1, sr.src = SIS_BF_SRC_ALPHA,
            sr.dst = SIS_BF_INV_SRC_ALPHA;
        if (c->fog)
            sis_3d_fog(1, 0xC86432), sr.fog = 1, sr.fogc = 0xC86432, sr.fog_inverted = fog_inverted > 0;
        for (i = 0; i < ntex; i++) {
            sis_vertex v[3];
            int j;
            random_box();
            for (j = 0; j < 3; j++) {
                random_vertex(&v[j]);
                if (c->env == SIS_ENV_MODULATE)
                    v[j].argb = argb(rf(128, 255), rf(128, 255), rf(128, 255), rf(128, 255));
                if (c->fog)
                    v[j].fs = (uint32_t)rf(0, 255) << 24;
            }
            map_texture(v, kmin, kmax, c->tmin, c->tmax, c->persp ? 0.25f : 1, c->lw, c->lh);
            both(&v[0], &v[1], &v[2]);
        }
        compare(c->name, c->frac, c->tol);
        sis_3d_texture(NULL);
    }
}

int main(int argc, char **argv)
{
    sis_mode m;
    int i;
    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "n=", 2)) ntri = atoi(argv[i] + 2);
        else if (!strncmp(argv[i], "only=", 5)) only = argv[i] + 5;
        else if (!strncmp(argv[i], "xyb=", 4)) sis_3d_xy_bias = (float)atof(argv[i] + 4);
        else if (!strncmp(argv[i], "uvb=", 4)) sis_3d_uv_bias = (float)atof(argv[i] + 4);
        else if (!strncmp(argv[i], "zs=", 3)) sr.zscale = atoi(argv[i] + 3);
        else if (!strncmp(argv[i], "k=", 2)) sscanf(argv[i] + 2, "%f,%f", &kover[0], &kover[1]);
        else if (!strcmp(argv[i], "low")) low = 1;
        else if (!strcmp(argv[i], "15")) bpp = 15;
        else if (!strcmp(argv[i], "notq")) sis_tq_wanted = 0;
    }
    if (sr.zscale != 65535)
        sr.zscale = 65536;
    sisrun_init(argv, "SISTRI", "SISTRI.TXT");
    hx_log("SISTRI-ARGS n=%d%s%s xyb=%.3f uvb=%.3f zs=%d %d bits, Z/textures %s, queue %s", ntri, only ? " only=" : "",
           only ? only : "", sis_3d_xy_bias, sis_3d_uv_bias, sr.zscale, bpp, low ? "low (1 MB, 2 MB)" :
           "high (5 MB, 6 MB)", sis_tq_wanted ? "on" : "off");
    if (low)
        zoff = 1 * MB, toff = 2 * MB;
    if (sisrun_open() < 0)
        return 1;
    {
        const int zscale = sr.zscale;
        if (sr_init(W, H) < 0 || sisrun_mode(W, H, bpp, &m) < 0) {
            sisrun_close();
            return 1;
        }
        sr.zscale = zscale;
    }
    pitch = m.pitch_bytes;
    if (!low) {
        sisrun_step("the 8 MB window (SR21 D7) checked: the CPU reaches the upper 4 MB");
        if (!sis_open_upper()) {
            hx_log("SISTRI-UPPER the upper 4 MB isn't reachable: Z and textures in the low 4 MB");
            low = 1, zoff = 1 * MB, toff = 2 * MB;
        }
    }
    sisrun_step("3D on (SR39 D2, the queue split for 3D), the target the screen, Z16 at %06lx", (unsigned long)zoff);
    if (sis_3d_begin() < 0) {
        hx_test("3d-on", 0, "sis_3d_begin failed");
        sisrun_close();
        return 1;
    }
    hx_test("3d-on", 1, "sr39=%02x sr3c=%02x sr27=%02x; TSTATUS %08lx", sis_sr_read(SIS_SR_3D),
            sis_sr_read(SIS_SR_TQ_SPLIT), sis_sr_read(SIS_SR_ENGINE), (unsigned long)sis_3d_status());
    sis_3d_target(0, pitch, bpp, W, H);
    sis_3d_zbuf(zoff, pitch);
    plain_cases();
    if (!sis_dead)
        tex_cases_run();
    hx_log("SISTRI-COUNT %lu triangles, %lu queue waits", (unsigned long)sis_3d_triangles,
           (unsigned long)sis_3d_queue_waits);
    sisrun_close();
    return 0;
}
