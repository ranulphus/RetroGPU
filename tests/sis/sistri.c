/* sistri.c - SISTRI: the SiS 6326's 3D engine against OpenGL's rules (docs/sis6326.md, SI2; VTRI's scenes,
 * tests/virge/vtri.c, with its reference carried to the 6326 in sisref.c). At 640x480 in 16-bit colour (565; 555
 * with "15"), into the screen, with the Z buffer at 5 MB and the textures at 6 MB (the upper 4 MB, through the 8 MB
 * window: whether the 3D engine reaches it is the open question; "low" puts them at 1 MB and 2 MB). Each case:
 * triangles drawn by the chip and by the reference, the screen compared pixel by pixel (coverage, and the colour
 * within tol steps of 5 bits), passing when no more than a fraction of the drawn pixels is off.
 *
 *   SISTRI [n=N] [only=CASE] [xyb=F] [uvb=F] [zs=32768|65535|65536] [zmul=F] [k=MIN,MAX] [low] [15] [notq]
 *          [rawblend] [prset] [nofix] [glref] [texdiag] [texfmt] [tridiag] [mipdiag] [qdiag] [tqdiag] [tqfill] [tqdrain] [clearmix] [cmframes=N] [heapcheck] [qmode=M] [qlimit=N] [tq3d]
 *          [save=CASE[,CASE...]|save=all] [savepfx=NAME]
 *
 *   n         triangles a case (60; the textured ones half)          only=CASE   that case alone
 *   xyb, uvb  sis_3d_xy_bias (-0.5 by default now: the chip samples at whole pixels), sis_3d_uv_bias (0)
 *   zs, zmul  the reference's Z16 scale (32768 by default: the chip's, 15 bits) and sis_3d_zmul (1)
 *   k         texels a pixel for every textured case                  15   the 555 destination (mode 110h)
 *   rawblend  the blend codes sent as given (sis_3d_blend_raw), the reference's destination alpha 0: the chip's own
 *             reading of a destination without alpha (the default sends OpenGL's alpha 1 for it)
 *   prset     TenPRSET on for every case; nofix: sis_3d_span_fix 0 (the layer's centring off)
 *   glref     the plain and textured cases against OpenGL; by default they are compared with the chip's span model
 *             (sisref.h chip_span, the P3's 2026-12-11 finding) with the layer's centring, so they test everything
 *             else; texdiag and tridiag say how far the chip is from OpenGL
 *   texdiag   only the texel diagnostics (td-*): index textures (each texel its own number) drawn REPLACE NEAREST,
 *             the texel each pixel came from against the reference's, as counts of (di, dj), and the wrong ones by
 *             quarter of the quad in x and in y, each case drawn five ways: "model" (as sent, against the span
 *             model), "centred" (the layer's centring, against OpenGL), "centred-model", "prset" (TenPRSET on,
 *             against OpenGL) and "prset-model"; a case passes when both model ways are under 1%;
 *             one factor changed a case (negative or far coordinates, rotation, size, minification, wraps,
 *             perspective). SISTRI-TD lines.
 *   texfmt    only the format checks (tf-*): each format in 8 x 8 blocks, mapped where td-axis is
 *   tridiag   only "random"'s triangles, each alone, its error count beside its shape (SISTRI-TRI lines), the five
 *             ways texdiag draws (SISTRI-TRIS totals); passes when both model ways are under 1% of the pixels
 *   mipdiag   only the level-of-detail checks (mip-nn, mip-nl, mip-ln, mip-ll: GL's mipmap filters): flat
 *             levels, the level (or the blend of two) each of 384 samples shows against the chip's rule (and
 *             OpenGL's), at 16 scales and 12 shapes (SISTRI-MIP lines: the pixels)
 *   tqdiag    only the Turbo Queue's settings (SI6): where its overflow lands in video memory, and Gouraud cells and
 *             mip-nn's screen with bursts that spill into it, under each split, base, size and gating (SISTRI-TQF,
 *             SISTRI-TQ lines)
 *   tqfill    only the Turbo Queue polled with ever more units in flight, its last unit at the end, then small
 *             limits again (SI6: SISTRI-TQ lines); tqdrain: drained bursts of ever more units, then a poll, then
 *             bursts again
 *   qdiag     only the queue check: small triangles (mip-nn's screen, the state before each, Gouraud cells)
 *             under each queue discipline, the Turbo Queue on and off, the textures low, the cache off
 *             (SISTRI-Q lines: CRC, the wrong pixels by kind, the time); passes when the layer's default draws
 *             the same frame every time
 *   heapcheck only the upper 4 MB's uploads (heap-NNNNNN): textures written there as DOS-GL's back end writes them,
 *             their low-4 MB twins checked unchanged (also run last in a full run)
 *   clearmix  only the clears between frames of 3D drawing (cm-2d ... cm-3d: by the 2D engine's fills or the 3D
 *             engine's rectangle, the device's layout, the buffers swapped), cmframes=N frames each (2000): passes
 *             when the engine never sticks; stuck, logged (SISTRI-CM) and brought back for the next
 *   qmode     sis_3d_queue_mode: poll (the default: the FIFO's room), drain, sync (idle after each triangle)
 *   qlimit    sis_3d_queue_limit, the most queue units in flight for drain and poll (0: TSTATUS's room)
 *   tq3d      the Turbo Queue kept on while 3D is on (sis_3d_tq; off by default: it lost triangles)
 *   save      the named cases' frames (td- cases: the "model" way's; "all": every case) as <savepfx>nn.PPM
 *             (SISFnn) beside the log, nn the first number with no file, a SISTRI-SAVE line naming each: for a
 *             host replay pixel by pixel
 *   (with none of the five, every case runs, the td-, tf- and mip- ones last)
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

static uint32_t zoff = 1 * MB, toff = 6 * MB;   /* (Z low: the 3D engine's Z wraps at 4 MB; textures high) */
static int pitch, bpp = 16, low, ntri = 60, fog_inverted = -1, mode_texdiag, mode_texfmt, mode_tridiag, prset;
static int mode_mipdiag, mode_clearmix, mode_heapcheck, mode_tqdiag, mode_tqfill, mode_tqdrain, cm_frames = 2000;
static const char *save_list;           /* save=CASE[,CASE...]: those cases' frames as <savepfx>nn.PPM */
static const char *save_pfx = "SISF";   /* savepfx=: up to 6 characters (the numbers go on past files there) */
static int mode_qdiag;
static void save_frame(const char *name);
static int glref;                       /* 1: the plain cases against OpenGL; 0 (default): against the chip's span
                                           model with the layer's centring (sisref.h), so they test the rest */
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
    if (zoff < SIS6326_LOW_BYTES) {         /* (Z far: 7FFF, the chip's z x 32768 under 1) */
        sis_set_target(zoff, pitch, 16);
        sis_fill(0, 0, W, H, SIS_3D_Z_FAR);
    } else {
        volatile uint32_t *z = (volatile uint32_t *)(sis.fb + zoff);
        uint32_t i;
        (void)sis_sync(2000000);
        for (i = 0; i < (uint32_t)pitch * H / 4; i++)
            z[i] = SIS_3D_Z_FAR << 16 | SIS_3D_Z_FAR;
    }
    (void)sis_sync(2000000);
    sr_reset(bpp);
    sr.dst_alpha = sis_3d_blend_raw ? 0 : 255;
    sr.chip_bias = sis_3d_xy_bias;
    sr.chip_span = !glref, sr.centre_fix = sis_3d_span_fix;
    sr_clear(0, SIS_3D_Z_FAR);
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
    save_frame(name);
    ok = r.expected == 0 ? r.cover == 0
                         : r.drawn > 0 && r.cover <= max_frac * r.drawn && r.colour <= max_frac * r.drawn;
    hx_test(name, ok, "%ld drawn (%ld expected); coverage %ld, colour %ld off (steps 1/2/3+: %ld/%ld/%ld)%s%s", r.drawn,
            r.expected, r.cover, r.colour, r.hist[1], r.hist[2], r.hist[3], r.first[0] ? "; first: " : "", r.first);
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
        compare(n, 0.01, 2);                /* (2 steps: the chip's Gouraud precision, which "random" shows) */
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

/* ---- texdiag: which texel the chip reads. Each texel of a 565 texture holds its own index (j x w + i), drawn
 * with REPLACE and NEAREST, so every pixel says which texel it came from; the differences from OpenGL's texel are
 * counted by (di, dj), for sis_3d_uv_bias 0, -0.5 and +0.5 in turn. One factor changes a case: the sign and size
 * of the coordinates, the rotation, the texture's size, minification, the wraps, perspective. */

static uint16_t *idx16;
static uint32_t *idx32;

static uint32_t expand565(uint16_t p)
{
    const uint32_t r = p >> 11, g = (p >> 5) & 63, b = p & 31;
    return 0xFF000000u | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

/* save=: the chip's frame as it stands, widened to 8 bits a channel (565 or 555 back by the top bits), in
 * <HX_OUT or C:\OUT>\<savepfx>nn.PPM (SISFnn by default, nn the first number with no file there, so an earlier
 * run's frames stay), a SISTRI-SAVE line naming it; for a host replay pixel by pixel (the reference with the same
 * arguments draws the same triangles) */
static void save_frame(const char *name)
{
    static uint8_t *rgb;
    static int saved;
    const size_t n = strlen(name);
    const char *p = save_list;
    char file[16];
    int x, y, hit = 0;
    while (p && *p && !hit) {
        const char *e = strchr(p, ',');
        const size_t l = e ? (size_t)(e - p) : strlen(p);
        hit = (l == n && !strncmp(p, name, n)) || (l == 3 && !strncmp(p, "all", 3));
        p = e ? e + 1 : p + l;
    }
    if (!hit || saved >= 99 || sis_dead)
        return;
    if (!rgb && !(rgb = malloc((size_t)W * H * 3)))
        return;
    (void)sis_3d_sync(4000000);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const uint16_t px = *(volatile uint16_t *)(sis.fb + (uint32_t)y * pitch + (uint32_t)x * 2);
            uint8_t *o = rgb + ((size_t)y * W + (size_t)x) * 3;
            if (bpp == 15) {
                const unsigned r = (px >> 10) & 31, g = (px >> 5) & 31, b = px & 31;
                o[0] = (uint8_t)(r << 3 | r >> 2), o[1] = (uint8_t)(g << 3 | g >> 2), o[2] = (uint8_t)(b << 3 | b >> 2);
            } else {
                const uint32_t c = expand565(px);
                o[0] = (uint8_t)(c >> 16), o[1] = (uint8_t)(c >> 8), o[2] = (uint8_t)c;
            }
        }
    for (;;) {                              /* (the next number with no file: an earlier run's frames stay) */
        char path[160];
        FILE *f;
        snprintf(file, sizeof file, "%.6s%02u", save_pfx, (unsigned)(++saved % 100));
        snprintf(path, sizeof path, "%s\\%s.PPM", hx_args.out, file);
        if (saved >= 99 || !(f = fopen(path, "rb")))
            break;
        fclose(f);
    }
    if (hx_save_ppm(file, W, H, rgb) == 0)
        hx_log("SISTRI-SAVE %s %s.PPM", name, file);
}

#define PCT(b) ((b)[0] ? (b)[1] * 100 / (b)[0] : 0l)

/* ... and, inside the quad (150..450 x 90..370), the pixels and the wrong ones by quarter of x and of y: a drift
 * along a span or down the triangle shows as quarters that differ, a constant offset as quarters alike */
static void td_stats(int w, int h, long *pix, long *wrong, long hist[9][9], long *far, long bands[2][4][2])
{
    int x, y;
    *pix = *wrong = *far = 0;
    memset(hist, 0, sizeof(long) * 81);
    memset(bands, 0, sizeof(long) * 16);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const long at = (long)y * W + x;
            const int want = sr_col[at], got = *(volatile uint16_t *)(sis.fb + (uint32_t)y * pitch + (uint32_t)x * 2);
            int di, dj;
            const int inq = x >= 152 && x < 448 && y >= 92 && y < 368, qx = (x - 152) * 4 / 296, qy = (y - 92) * 4 / 276;
            if (sr_mask[at] != 1)
                continue;
            (*pix)++;
            if (inq)
                bands[0][qx][0]++, bands[1][qy][0]++;
            if (got == want)
                continue;
            (*wrong)++;
            if (inq)
                bands[0][qx][1]++, bands[1][qy][1]++;
            if (got / w >= h) {
                (*far)++;
                continue;
            }
            di = ((got % w - want % w) % w + w + w / 2) % w - w / 2;
            dj = ((got / w - want / w) % h + h + h / 2) % h - h / 2;
            if (di < -4 || di > 4 || dj < -4 || dj > 4)
                (*far)++;
            else
                hist[dj + 4][di + 4]++;
        }
}

/* The ways each case is drawn: (span_fix, TenPRSET, the reference's chip_span model). "model": the chip as sent
 * against the model of its span start (sisref.h): under 1% confirms the model; "centred": the layer's centring
 * against OpenGL (what's left of the error); "centred-model": the centring against the model with the centring
 * (the layer's arithmetic); "prset": TenPRSET on against OpenGL (under 1%: the chip's own fix); "prset-model":
 * TenPRSET on against the model (under 1%: TenPRSET changes nothing) */
static const struct { const char *name; int fix, prset, model; } ways[5] = {
    { "model", 0, 0, 1 }, { "centred", 1, 0, 0 }, { "centred-model", 1, 0, 1 }, { "prset", 0, 1, 0 },
    { "prset-model", 0, 1, 1 } };
static double way_wrong[5];

static void td_case(const char *name, int lw, int lh, int wrap, int persp, double rot_deg, double k, double u0, double v0)
{
    const int w = 1 << lw, h = 1 << lh;
    const int keep_fix = sis_3d_span_fix;
    const double rot = rot_deg * 3.14159265358979 / 180.0;
    double best = 2;
    int b, i, best_b = 0;
    sis_texture t;
    if (!mode_texdiag && !want(name))
        return;
    if (!idx16 && (!(idx16 = malloc(65536 * 2)) || !(idx32 = malloc(65536 * 4))))
        return;
    for (i = 0; i < w * h; i++)
        idx16[i] = (uint16_t)i, idx32[i] = expand565((uint16_t)i);
    memset(&t, 0, sizeof t);
    t.base = toff, t.fmt = SIS_TEX_RGB565, t.lw = lw, t.lh = lh, t.levels = 1, t.min_filter = SIS_MIN_NEAREST;
    t.wrap_u = t.wrap_v = wrap, t.env = SIS_ENV_REPLACE, t.persp = persp;
    hx_log("SISTRI-CASE %s: an index texture %dx%d, wrap %d%s, rotated %.0f, %.2f texels a pixel, from %.2f,%.2f",
           name, w, h, wrap, persp ? ", perspective" : "", rot_deg, k, u0, v0);
    memset(way_wrong, 0, sizeof way_wrong);
    for (b = 0; b < 5 && !sis_dead; b++) {
        static const float quad[6][3][2] = {
            { { 150, 90 }, { 450, 92 }, { 152, 370 } }, { { 450, 92 }, { 448, 372 }, { 152, 370 } },
            { { 470, 100 }, { 620, 140 }, { 500, 300 } }, { { 30, 120 }, { 130, 110 }, { 60, 420 } },
            { { 200, 390 }, { 600, 400 }, { 380, 470 } }, { { 470, 320 }, { 630, 330 }, { 520, 380 } },
        };
        long pix, wrong, far, hist[9][9], bands[2][4][2];
        char top[160] = "";
        int n = 0, tri, j;
        sisrun_step("%s %s: %d texels, 6 triangles", name, ways[b].name, w * h);
        sis_3d_span_fix = ways[b].fix;
        sis_3d_extra_enables(ways[b].prset || prset ? SIS_EN_PRSET : 0);
        clear();
        sr.chip_span = ways[b].model, sr.centre_fix = ways[b].fix;
        if (sis_tex_load(&t, 0, idx16) < 0) {
            hx_test(name, 0, "the texture couldn't be written");
            break;
        }
        sis_3d_texture(&t);
        sr.tex = 1, sr.env = SIS_ENV_REPLACE, sr.lw = lw, sr.lh = lh, sr.levels = 1, sr.min_filter = SIS_MIN_NEAREST;
        sr.wrap_u = sr.wrap_v = wrap, sr.persp = persp, sr.has_alpha = 0, sr.texel[0] = idx32;
        for (tri = 0; tri < 6; tri++) {
            sis_vertex v[3];
            for (j = 0; j < 3; j++) {
                const double dx = quad[tri][j][0] - 150, dy = quad[tri][j][1] - 90;
                memset(&v[j], 0, sizeof v[j]);
                v[j].x = quad[tri][j][0], v[j].y = quad[tri][j][1], v[j].z = 0.5f;
                v[j].argb = 0xFFFFFFFFu, v[j].fs = 0xFF000000u;
                v[j].u = (float)(u0 + (cos(rot) * dx - sin(rot) * dy) * k / w);
                v[j].v = (float)(v0 + (sin(rot) * dx + cos(rot) * dy) * k / h);
                v[j].w = persp ? (float)(0.4 + 0.6 * ((tri * 3 + j) % 4) / 3.0) : 1.0f;
            }
            both(&v[0], &v[1], &v[2]);
        }
        if (sis_3d_sync(4000000) < 0)
            break;
        td_stats(w, h, &pix, &wrong, hist, &far, bands);
        if (b == 0)
            save_frame(name);               /* (the model way's: the chip as sent, no centring) */
        for (i = 0; i < 6; i++) {           /* the six commonest differences */
            long most = 0;
            int mi = 0, mj = 0, di, dj;
            for (dj = 0; dj < 9; dj++)
                for (di = 0; di < 9; di++)
                    if (hist[dj][di] > most)
                        most = hist[dj][di], mi = di, mj = dj;
            if (!most)
                break;
            n += snprintf(top + n, sizeof top - (size_t)n, " (%+d,%+d):%ld", mi - 4, mj - 4, most);
            hist[mj][mi] = 0;
        }
        way_wrong[b] = pix ? 100.0 * wrong / pix : 100;
        hx_log("SISTRI-TD %s %s: %ld pixels, %ld wrong (%.2f%%); texel differences "
               "(di,dj):count%s; %ld further; wrong in the quad by x quarter %ld/%ld/%ld/%ld%%, by y quarter "
               "%ld/%ld/%ld/%ld%%", name, ways[b].name, pix, wrong,
               pix ? 100.0 * wrong / pix : 0, top, far, PCT(bands[0][0]), PCT(bands[0][1]), PCT(bands[0][2]),
               PCT(bands[0][3]), PCT(bands[1][0]), PCT(bands[1][1]), PCT(bands[1][2]), PCT(bands[1][3]));
    }
    sis_3d_span_fix = keep_fix;
    sis_3d_extra_enables(prset ? SIS_EN_PRSET : 0);
    hx_test(name, way_wrong[0] < 1 && way_wrong[2] < 1, "model %.2f%%, centred-model %.2f%% (under 1%%: the model and "
            "the layer's centring hold); against OpenGL: centred %.2f%%, prset %.2f%% (prset-model %.2f%%)",
            way_wrong[0], way_wrong[2], way_wrong[1], way_wrong[3], way_wrong[4]);
    (void)best, (void)best_b;
}

static void texdiag(void)
{
    td_case("td-axis", 6, 6, SIS_WRAP_REPEAT, 0, 0, 0.6, 0.1, 0.1);
    td_case("td-axis-k2", 6, 6, SIS_WRAP_REPEAT, 0, 0, 2.0, 0.1, 0.1);
    td_case("td-neg", 6, 6, SIS_WRAP_REPEAT, 0, 0, 0.6, -2.0, -2.0);
    td_case("td-negfar", 6, 6, SIS_WRAP_REPEAT, 0, 0, 0.6, -9.0, -9.0);
    td_case("td-big", 6, 6, SIS_WRAP_REPEAT, 0, 0, 0.6, 6.0, 6.0);
    td_case("td-rot90", 6, 6, SIS_WRAP_REPEAT, 0, 90, 0.6, 8.0, 0.1);
    td_case("td-rot30", 6, 6, SIS_WRAP_REPEAT, 0, 30, 0.6, 5.0, 5.0);
    td_case("td-256", 8, 8, SIS_WRAP_REPEAT, 0, 0, 0.6, 0.02, 0.02);
    td_case("td-256-rot30", 8, 8, SIS_WRAP_REPEAT, 0, 30, 1.2, 2.0, 2.0);
    td_case("td-nonsquare", 6, 4, SIS_WRAP_REPEAT, 0, 0, 0.6, 0.1, 0.1);
    td_case("td-mirror", 6, 6, SIS_WRAP_MIRROR, 0, 0, 0.6, 0.1, 0.1);
    td_case("td-clamp", 6, 6, SIS_WRAP_CLAMP, 0, 0, 0.6, -0.3, -0.3);
    td_case("td-persp", 6, 6, SIS_WRAP_REPEAT, 1, 0, 0.6, 0.1, 0.1);
    /* u falling along x (the 80f3fa8 run: U is then taken from the other side): each sign of du/dx and dv/dx */
    td_case("td-rot180", 6, 6, SIS_WRAP_REPEAT, 0, 180, 0.6, 8.0, 8.0);
    td_case("td-rot150", 6, 6, SIS_WRAP_REPEAT, 0, 150, 0.6, 8.0, 8.0);
    td_case("td-rot240", 6, 6, SIS_WRAP_REPEAT, 0, 240, 0.6, 8.0, 8.0);
    td_case("td-rot300", 6, 6, SIS_WRAP_REPEAT, 0, 300, 0.6, 8.0, 8.0);
    td_case("td-rot200-k2", 6, 6, SIS_WRAP_REPEAT, 0, 200, 2.0, 8.0, 8.0);
    td_case("td-persp-rot180", 6, 6, SIS_WRAP_REPEAT, 1, 180, 0.6, 8.0, 8.0);
}

/* ---- texfmt: each format with texels in 8 x 8 blocks of one random colour, mapped as td-axis (positive, along
 * the axes, 0.6 texels a pixel), so a texel's place only matters at a block's edge: what's left is the format */
static void texfmt(void)
{
    static const struct { const char *name; int fmt, env, blend; } f[] = {
        { "tf-565", SIS_TEX_RGB565, SIS_ENV_REPLACE, 0 }, { "tf-555", SIS_TEX_RGB555, SIS_ENV_REPLACE, 0 },
        { "tf-1555", SIS_TEX_ARGB1555, SIS_ENV_REPLACE, 1 }, { "tf-4444", SIS_TEX_ARGB4444, SIS_ENV_REPLACE, 1 },
        { "tf-8888", SIS_TEX_ARGB8888, SIS_ENV_REPLACE, 1 }, { "tf-l8", SIS_TEX_L8, SIS_ENV_REPLACE, 0 },
        { "tf-al88", SIS_TEX_AL88, SIS_ENV_REPLACE, 1 }, { "tf-4444-mod", SIS_TEX_ARGB4444, SIS_ENV_MODULATE, 0 },
        { "tf-4444-decal", SIS_TEX_ARGB4444, SIS_ENV_DECAL, 0 },
    };
    unsigned c;
    for (c = 0; c < sizeof f / sizeof f[0] && !sis_dead; c++) {
        const tex_case_t tc = { f[c].name, f[c].fmt, 6, 6, 1, 0, SIS_MIN_NEAREST, 0, 0, f[c].env, 0, f[c].blend, 0,
                                0.6f, 0.6f, 0.1f, 0.1f, 0.2, 1 };
        sis_texture t;
        int i, j, n, tb;
        if (!mode_texfmt && !want(f[c].name))
            continue;
        clear();
        sisrun_step("%s: a 64x64 texture of 8x8 blocks, format %02x, env %d%s, along the axes", f[c].name, f[c].fmt,
                    f[c].env, f[c].blend ? ", blended by its alpha over a Gouraud layer" : "");
        if (f[c].blend)
            base_layer(8);
        if (make_texture(&tc, &t) < 0) {
            hx_test(f[c].name, 0, "no texture");
            continue;
        }
        tb = sis_tex_texel_bytes(f[c].fmt);
        for (j = 0; j < 64; j++)            /* (the blocks: each texel its block's first) */
            for (i = 0; i < 64; i++) {
                const int src = (j & ~7) * 64 + (i & ~7);
                tl[0][j * 64 + i] = tl[0][src];
                for (n = 0; n < tb; n++)
                    tbuf[(size_t)(j * 64 + i) * (size_t)tb + (size_t)n] = tbuf[(size_t)src * (size_t)tb + (size_t)n];
            }
        if (sis_tex_load(&t, 0, tbuf) < 0)
            continue;
        sis_3d_texture(&t);
        if (f[c].blend)
            sis_3d_blend(1, SIS_BF_SRC_ALPHA, SIS_BF_INV_SRC_ALPHA), sr.blend = 1, sr.src = SIS_BF_SRC_ALPHA,
            sr.dst = SIS_BF_INV_SRC_ALPHA;
        for (i = 0; i < 4; i++) {
            sis_vertex v[3];
            static const float tri[4][3][2] = { { { 100, 60 }, { 400, 70 }, { 110, 350 } },
                                                { { 400, 70 }, { 390, 360 }, { 110, 350 } },
                                                { { 420, 100 }, { 620, 120 }, { 450, 400 } },
                                                { { 20, 380 }, { 600, 420 }, { 300, 470 } } };
            for (j = 0; j < 3; j++) {
                memset(&v[j], 0, sizeof v[j]);
                v[j].x = tri[i][j][0], v[j].y = tri[i][j][1], v[j].z = 0.5f, v[j].w = 1, v[j].fs = 0xFF000000u;
                v[j].argb = argb(rf(128, 255), rf(128, 255), rf(128, 255), rf(128, 255));
                v[j].u = (float)(0.1 + (tri[i][j][0] - 100) * 0.6 / 64), v[j].v = (float)(0.1 + (tri[i][j][1] - 60) * 0.6 / 64);
            }
            both(&v[0], &v[1], &v[2]);
        }
        compare(f[c].name, 0.2, f[c].blend || f[c].env != SIS_ENV_REPLACE ? 2 : 1);
        sis_3d_texture(NULL);
    }
}

/* ---- tridiag: "random"'s triangles each alone, its error count beside its shape (area, its smallest height, its
 * longest edge): whether the chip's misses are on slivers */
static void tridiag(void)
{
    const unsigned keep = seed;
    const int keep_fix = sis_3d_span_fix;
    long total[5] = { 0, 0, 0, 0, 0 }, drawn[5] = { 0, 0, 0, 0, 0 }, bad_tris[5] = { 0, 0, 0, 0, 0 };
    int i, b;
    for (b = 0; b < 5 && !sis_dead; b++) {
        sisrun_step("tridiag %s: random's %d triangles each alone", ways[b].name, ntri);
        seed = 7;
        sis_3d_span_fix = ways[b].fix;
        sis_3d_extra_enables(ways[b].prset || prset ? SIS_EN_PRSET : 0);
        for (i = 0; i < ntri && !sis_dead; i++) {
            sis_vertex v[3];
            sr_result r;
            double a, e0, e1, e2, lmax, hmin;
            clear();
            sr.chip_span = ways[b].model, sr.centre_fix = ways[b].fix;
            random_box();
            random_vertex(&v[0]), random_vertex(&v[1]), random_vertex(&v[2]);
            both(&v[0], &v[1], &v[2]);
            if (sis_3d_sync(2000000) < 0)
                break;
            sr_compare(sis.fb, pitch, 1, &r);
            a = fabs((v[1].x - v[0].x) * (v[2].y - v[0].y) - (v[2].x - v[0].x) * (v[1].y - v[0].y)) / 2;
            e0 = hypot(v[1].x - v[0].x, v[1].y - v[0].y), e1 = hypot(v[2].x - v[1].x, v[2].y - v[1].y);
            e2 = hypot(v[0].x - v[2].x, v[0].y - v[2].y);
            lmax = e0 > e1 ? (e0 > e2 ? e0 : e2) : (e1 > e2 ? e1 : e2);
            hmin = lmax > 0 ? 2 * a / lmax : 0;
            total[b] += r.colour + r.cover, drawn[b] += r.drawn;
            if (r.colour + r.cover) {
                bad_tris[b]++;
                hx_log("SISTRI-TRI %s %d: area %.0f, smallest height %.2f, longest edge %.0f: %ld pixels, coverage %ld, "
                       "colour %ld off (2/3+ steps %ld/%ld)%s%s", ways[b].name, i, a, hmin, lmax, r.drawn, r.cover,
                       r.colour, r.hist[2], r.hist[3], r.first[0] ? "; first: " : "", r.first);
            }
        }
        hx_log("SISTRI-TRIS %s: %ld of %d triangles with pixels off, %ld of %ld pixels", ways[b].name, bad_tris[b], ntri,
               total[b], drawn[b]);
    }
    seed = keep;
    sis_3d_span_fix = keep_fix;
    sis_3d_extra_enables(prset ? SIS_EN_PRSET : 0);
    hx_test("tridiag", total[0] * 100 < drawn[0] + 1 && total[2] * 100 < drawn[2] + 1,
            "pixels off: model %ld, centred-model %ld (under 1%%: the model holds for colours); against OpenGL: centred "
            "%ld, prset %ld (prset-model %ld), of about %ld", total[0], total[2], total[1], total[3], total[4], drawn[0]);
}

/* ---- mipdiag: the level of detail. A 128x128 565 texture whose eight levels are flat: level d green 32 d, red
 * 248 on odd levels and 0 on even ones, blue 128, so a pixel's green says the level and its red how far towards
 * the next (in 31sts). 16 x 12 cells of two triangles each: 16 scales k (level-0 texels a pixel along the longer
 * axis: OpenGL's lambda log2 k, from -0.5 to 4 by quarters) by 12 shapes (rotated, and x and y scaled apart), for
 * each of GL's four mipmap filters (mip-nn, mip-nl, mip-ln, mip-ll: the filter in a level, then between levels).
 * The pixel at each triangle's centre logged in hex (SISTRI-MIP lines, a row of cells a line), the chip's lambda
 * decoded and set against the chip's rule (sis6326.h; ced7a0c's first mip screen fitted it, 384 of 384) and
 * OpenGL's (HX-TEST mip-xx). */
static const float mip_k[16] = { 0.71f, 1.0f, 1.19f, 1.41f, 1.68f, 2.0f, 2.38f, 2.83f, 3.36f, 4.0f, 4.76f, 5.66f, 6.73f,
                                 8.0f, 11.31f, 16.0f };
static const struct { float rot, sx, sy; } mip_shape[12] = {
    { 0, 1, 1 }, { 15, 1, 1 }, { 30, 1, 1 }, { 45, 1, 1 }, { 0, 1, 0.5f }, { 0, 0.5f, 1 }, { 0, 1, 0.25f },
    { 0, 0.25f, 1 }, { 45, 1, 0.5f }, { 45, 0.5f, 1 }, { 30, 1, 0.5f }, { 60, 0.5f, 1 } };
static const struct { const char *name; int filter; } mip_filters[4] = {
    { "mip-nn", SIS_MIN_NEAREST_MIP_NEAREST }, { "mip-nl", SIS_MIN_NEAREST_MIP_LINEAR },
    { "mip-ln", SIS_MIN_LINEAR_MIP_NEAREST }, { "mip-ll", SIS_MIN_LINEAR_MIP_LINEAR } };
static sis_texture mip_tex;

static double mip_lambda(uint16_t px, int *frac)
{
    const int r5 = px >> 11, g6 = (px >> 5) & 63, d = g6 >> 3;
    const double fr = (d & 1) ? 1 - r5 / 31.0 : r5 / 31.0;
    *frac = r5 > 0 && r5 < 31;
    return d + fr;
}

/* log2 as the chip takes it: the exponent, plus the mantissa less one */
static double chip_log2(double x)
{
    int e;
    const double m = frexp(x, &e);
    return x > 0 ? (e - 1) + (2 * m - 1) : -16;
}

/* What a cell's sample should read: the chip's rule (chip 1) or OpenGL's (0), as a level (nearest) or lambda */
static double mip_want(int chip, int nearest, int row, int col)
{
    const double k = mip_k[col], th = mip_shape[row].rot * 3.14159265358979 / 180.0, ax = k * mip_shape[row].sx;
    const double l = chip ? chip_log2(ax * (fabs(cos(th)) > fabs(sin(th)) ? fabs(cos(th)) : fabs(sin(th))))
                          : log(k * (mip_shape[row].sx > mip_shape[row].sy ? mip_shape[row].sx : mip_shape[row].sy)) /
                                log(2.0);
    if (nearest) {
        const int d = l <= 0.5 ? 0 : (int)ceil(l + 0.5) - 1;
        return d > 7 ? 7 : d;
    }
    return l < 0 ? 0 : l > 7 ? 7 : l;
}

static int mip_levels(uint32_t base)
{
    uint16_t *lv;
    int d, i;
    if (!(lv = malloc(128 * 128 * 2)))
        return -1;
    memset(&mip_tex, 0, sizeof mip_tex);
    mip_tex.base = base, mip_tex.fmt = SIS_TEX_RGB565, mip_tex.lw = mip_tex.lh = 7, mip_tex.levels = 8;
    mip_tex.wrap_u = mip_tex.wrap_v = SIS_WRAP_REPEAT, mip_tex.env = SIS_ENV_REPLACE;
    for (d = 0; d < 8; d++) {
        const uint16_t c = (uint16_t)(((d & 1) ? 31u : 0u) << 11 | (uint32_t)(8 * d) << 5 | 16u);
        for (i = 0; i < (128 >> d) * (128 >> d); i++)
            lv[i] = c;
        if (sis_tex_load(&mip_tex, d, lv) < 0) {
            free(lv);
            return -1;
        }
    }
    free(lv);
    return 0;
}

/* One screen of cells with the filter. kind 0: mipdiag's; 1 ("states"): the filter NEAREST_MIP_NEAREST and
 * LINEAR_MIP_NEAREST by turns, so the state is sent before every triangle; 2 ("gouraud"): no texture, each cell
 * its own colour. bg: the screen's colour first (0 as clear() leaves it) */
static int mip_screen(int filter, int kind, uint16_t bg)
{
    static const float tri[2][3][2] = { { { 1, 1 }, { 39, 1 }, { 1, 39 } }, { { 39, 1 }, { 39, 39 }, { 1, 39 } } };
    int row, col, h, j;
    clear();
    if (bg) {
        sis_set_target(0, pitch, bpp);
        sis_fill(0, 0, W, H, bg);
        if (sis_sync(2000000) < 0)
            return -1;
    }
    mip_tex.min_filter = filter;
    sis_3d_texture(kind == 2 ? NULL : &mip_tex);
    for (row = 0; row < 12; row++)
        for (col = 0; col < 16; col++) {
            const double k = mip_k[col], th = mip_shape[row].rot * 3.14159265358979 / 180.0;
            const double ax = k * mip_shape[row].sx, ay = k * mip_shape[row].sy;
            const uint32_t cell = argb((float)(64 + col * 12), (float)(40 + row * 16), (float)(200 - col * 8), 255);
            for (h = 0; h < 2; h++) {
                sis_vertex v[3];
                for (j = 0; j < 3; j++) {
                    const double dx = tri[h][j][0], dy = tri[h][j][1];
                    memset(&v[j], 0, sizeof v[j]);
                    v[j].x = (float)(col * 40 + dx), v[j].y = (float)(row * 40 + dy), v[j].z = 0.5f, v[j].w = 1;
                    v[j].argb = kind == 2 ? cell : 0xFFFFFFFFu, v[j].fs = 0xFF000000u;
                    v[j].u = (float)((0.3 + ax * cos(th) * dx - ay * sin(th) * dy) / 128.0);
                    v[j].v = (float)((0.3 + ax * sin(th) * dx + ay * cos(th) * dy) / 128.0);
                }
                if (kind == 1) {
                    mip_tex.min_filter = h ? SIS_MIN_LINEAR_MIP_NEAREST : SIS_MIN_NEAREST_MIP_NEAREST;
                    sis_3d_texture(&mip_tex);
                }
                if (sis_tri(&v[0], &v[1], &v[2]) < 0)
                    return -1;
            }
        }
    return sis_3d_sync(4000000);
}

static uint16_t mip_sample(int row, int col, int h)
{
    const int x = col * 40 + (h ? 27 : 13), y = row * 40 + (h ? 27 : 13);
    return *(volatile uint16_t *)(sis.fb + (uint32_t)y * pitch + (uint32_t)x * 2);
}

/* The samples on the screen that the chip's rule (chip 1) or OpenGL's (0) gives */
static int mip_fit(int filter, int chip)
{
    const int nearest = filter == SIS_MIN_NEAREST_MIP_NEAREST || filter == SIS_MIN_LINEAR_MIP_NEAREST;
    int row, col, h, fit = 0;
    for (row = 0; row < 12; row++)
        for (col = 0; col < 16; col++)
            for (h = 0; h < 2; h++) {
                int fr;
                const double lc = mip_lambda(mip_sample(row, col, h), &fr), want = mip_want(chip, nearest, row, col);
                fit += nearest ? !fr && fabs(lc - want) < 0.01 : fabs(lc - want) <= 0.1;   /* (the weight in 16ths) */
            }
    return fit;
}

static void mipdiag(void)
{
    int f, row, col;
    if (mip_levels(toff) < 0) {
        hx_test("mipdiag", 0, "the levels couldn't be written");
        return;
    }
    for (f = 0; f < 4 && !sis_dead; f++) {
        const char *name = mip_filters[f].name;
        const int filter = mip_filters[f].filter;
        char top[200] = "";
        int blends = 0, n = 0, fit, glfit;
        sisrun_step("%s: 16 x 12 cells, two triangles each, GL's filter %d", name, filter);
        if (mip_screen(filter, 0, 0) < 0) {     /* (kind 0, the screen black) */
            hx_test(name, 0, "the engine stuck: %s", sis_dead_why);
            break;
        }
        for (row = 0; row < 12; row++) {
            char line[200];
            int m = 0;
            for (col = 0; col < 16; col++) {
                int h;
                for (h = 0; h < 2; h++) {
                    const uint16_t px = mip_sample(row, col, h);
                    int fr;
                    const double lc = mip_lambda(px, &fr);
                    blends += fr;
                    if (row == 0 && !h)
                        n += snprintf(top + n, sizeof top - (size_t)n, " %.2f", lc);
                    m += snprintf(line + m, sizeof line - (size_t)m, "%s%04x", h ? "/" : " ", px);
                }
            }
            hx_log("SISTRI-MIP %s row %d (rot %.0f, x %.2f, y %.2f):%s", name, row, mip_shape[row].rot,
                   mip_shape[row].sx, mip_shape[row].sy, line);
        }
        save_frame(name);
        fit = mip_fit(filter, 1), glfit = mip_fit(filter, 0);
        hx_test(name, fit == 384, "%d of 384 samples as the chip's rule (OpenGL's: %d); %d between two levels; row "
                "0's lambda by k (OpenGL's -0.5 to 4 by quarters):%s", fit, glfit, blends, top);
    }
    sis_3d_texture(NULL);
}

/* ---- qdiag: which queue discipline draws small triangles right (docs/sis6326.md "The queue"). d8c5618's qdiag on
 * the P3: with the Turbo Queue on, every discipline letting more than about 64 units into it lost whole triangles,
 * textured or not; with it off, polling the engine's FIFO was right every time and the fastest (the layer's default
 * since). Each discipline draws three kinds of screen: "mip" (mip-nn's 384 small textured triangles), "states" (the
 * texture state before every triangle, the filter alternating between two that give the same picture) and
 * "gouraud" (no texture, each cell its own colour). The screen starts grey (QBG), and the 64 KB at 2 MB (where the
 * textures at 6 MB alias in the low 4 MB) magenta, so a wrong pixel says what it is: grey, not drawn; black, a
 * texel of zeros; magenta, a texel read from the low 4 MB; else a wrong colour. Each frame against its kind's first
 * sync frame; its time. SISTRI-Q lines; the frames by save=q-NAME. "-tq": the Turbo Queue on (sis_3d_tq). */
#define QBG 0x4208u                     /* (grey: no level's colour, no cell's) */
#define QALIAS 0xF81Fu
static void qdiag(void)
{
    enum { MIP, STATES, GOURAUD };
    static const struct { const char *name; int kind, mode; uint32_t limit; int tq, low, cache, idle_state, reps; } q[] = {
        { "sync", MIP, SIS_QM_SYNC, 0, 0, 0, 2, 0, 2 },
        { "poll", MIP, SIS_QM_POLL, 0, 0, 0, 2, 0, 2 },
        { "drain", MIP, SIS_QM_DRAIN, 0, 0, 0, 2, 0, 2 },
        { "sync-tq", MIP, SIS_QM_SYNC, 0, 1, 0, 2, 0, 1 },
        { "drain-64-tq", MIP, SIS_QM_DRAIN, 64, 1, 0, 2, 0, 2 },
        { "poll-1024-tq", MIP, SIS_QM_POLL, 1024, 1, 0, 2, 0, 2 },
        { "poll-low", MIP, SIS_QM_POLL, 0, 0, 1, 2, 0, 1 },
        { "poll-nocache", MIP, SIS_QM_POLL, 0, 0, 0, 0, 0, 1 },
        { "states-sync", STATES, SIS_QM_SYNC, 0, 0, 0, 2, 0, 2 },
        { "states-poll", STATES, SIS_QM_POLL, 0, 0, 0, 2, 0, 2 },
        { "states-poll-tq", STATES, SIS_QM_POLL, 0, 1, 0, 2, 0, 1 },
        { "gouraud-sync", GOURAUD, SIS_QM_SYNC, 0, 0, 0, 2, 0, 2 },
        { "gouraud-poll", GOURAUD, SIS_QM_POLL, 0, 0, 0, 2, 0, 2 },
        { "gouraud-poll-tq", GOURAUD, SIS_QM_POLL, 0, 1, 0, 2, 0, 1 } };
    const int keep_mode = sis_3d_queue_mode, keep_cache = sis_3d_tex_cache, keep_tq = sis.tq;
    const uint32_t keep_limit = sis_3d_queue_limit;
    uint16_t *truth[3] = { NULL, NULL, NULL }, *row;
    char good[300] = "", bad[300] = "";
    int ng = 0, nb = 0, k, r, have[3] = { 0, 0, 0 }, cur_low = -1, default_ok = 1;
    uint32_t i;
    if (!(truth[0] = malloc((size_t)W * H * 2)) || !(truth[1] = malloc((size_t)W * H * 2)) ||
        !(truth[2] = malloc((size_t)W * H * 2)) || !(row = malloc((size_t)W * 2))) {
        hx_test("qdiag", 0, "no memory");
        return;
    }
    (void)sis_sync(2000000);
    for (i = 0; i < 65536u / 2; i++)        /* (the alias of the textures at 6 MB) */
        *(volatile uint16_t *)(sis.fb + 2 * MB + 2 * i) = QALIAS;
    for (k = 0; k < (int)(sizeof q / sizeof q[0]) && !sis_dead; k++) {
        long worst = 0;
        int same = 1;
        uint32_t first_crc = 0;
        if (q[k].low != cur_low) {
            if (mip_levels(q[k].low ? 3 * MB : toff) < 0) {
                hx_test("qdiag", 0, "the levels couldn't be written");
                break;
            }
            cur_low = q[k].low;
        }
        for (r = 0; r < q[k].reps && !sis_dead; r++) {
            const uint32_t waits = sis_3d_queue_waits;
            uint32_t crc = 0, t0;
            long differ = 0, grey = 0, black = 0, alias = 0, other = 0;
            int y, x, fit;
            char nm[24];
            sisrun_step("qdiag %s %d: %s, queue mode %d, limit %lu%s%s%s%s", q[k].name, r + 1,
                        q[k].kind == MIP ? "mip-nn's screen" : q[k].kind == STATES ? "the state before each triangle"
                                                                                  : "Gouraud cells",
                        q[k].mode, (unsigned long)q[k].limit, q[k].tq ? ", the Turbo Queue on" : "",
                        q[k].low ? ", textures at 3 MB" : "", q[k].cache < 2 ? (q[k].cache ? ", small cache" : ", no cache") : "",
                        q[k].idle_state ? ", idle before the state" : "");
            if (q[k].tq != sis.tq && sis_tq_wanted) {   /* (the Turbo Queue as named: its room read again) */
                (void)sis_sync(2000000);
                (void)sis_tq(q[k].tq);
                (void)sis_sync(2000000);
                sis_3d_queue_idle = SIS_3D_STATUS_FREE(sis_3d_status());
            }
            sis_3d_queue_mode = q[k].mode, sis_3d_queue_limit = q[k].limit, sis_3d_tex_cache = q[k].cache;
            sis_3d_idle_before_state = q[k].idle_state, sis_3d_queue_low = 0xFFFFu;
            t0 = sys_time_us();
            if (mip_screen(SIS_MIN_NEAREST_MIP_NEAREST, q[k].kind, QBG) < 0) {
                hx_test("qdiag", 0, "%s: the engine stuck: %s", q[k].name, sis_dead_why);
                break;
            }
            t0 = sys_time_us() - t0;
            sis_3d_queue_mode = keep_mode, sis_3d_queue_limit = keep_limit, sis_3d_tex_cache = keep_cache;
            sis_3d_idle_before_state = 0;
            if (sis.tq != keep_tq) {
                (void)sis_sync(2000000);
                (void)sis_tq(keep_tq);
                (void)sis_sync(2000000);
                sis_3d_queue_idle = SIS_3D_STATUS_FREE(sis_3d_status());
                sis_3d_texture(NULL);       /* (the state sent again) */
            }
            for (y = 0; y < H; y++) {
                uint16_t *t = truth[q[k].kind] + (size_t)y * W;
                for (x = 0; x < W; x++)
                    row[x] = *(volatile uint16_t *)(sis.fb + (uint32_t)y * pitch + (uint32_t)x * 2);
                crc = hx_crc32(crc, row, W * 2);
                if (!have[q[k].kind])
                    memcpy(t, row, (size_t)W * 2);
                else
                    for (x = 0; x < W; x++)
                        if (row[x] != t[x]) {
                            differ++;
                            if (row[x] == QBG) grey++;
                            else if (row[x] == 0) black++;
                            else if (row[x] == QALIAS) alias++;
                            else other++;
                        }
            }
            fit = q[k].kind == MIP ? mip_fit(SIS_MIN_NEAREST_MIP_NEAREST, 1) : -1;
            hx_log("SISTRI-Q %s %d: crc %08lx, %ld pixels unlike %s's first sync frame (grey %ld, black %ld, magenta "
                   "%ld, other %ld), samples off the chip's rule %d, %lu queue waits, least room %lu, %lu us",
                   q[k].name, r + 1, (unsigned long)crc, differ, q[k].kind == MIP ? "mip" : q[k].kind == STATES ?
                   "states" : "gouraud", grey, black, alias, other, fit < 0 ? -1 : 384 - fit,
                   (unsigned long)(sis_3d_queue_waits - waits), (unsigned long)sis_3d_queue_low, (unsigned long)t0);
            snprintf(nm, sizeof nm, "q-%s", q[k].name);
            if (r == 0)
                save_frame(nm);
            have[q[k].kind] = 1;
            if (r == 0)
                first_crc = crc;
            same &= crc == first_crc;
            if (differ > worst)
                worst = differ;
        }
        if (worst || !same) {
            if (nb < (int)sizeof bad - 40)
                nb += snprintf(bad + nb, sizeof bad - (size_t)nb, " %s:%ld", q[k].name, worst);
            if (q[k].mode == keep_mode && q[k].limit == keep_limit && q[k].tq == keep_tq && !q[k].low &&
                q[k].cache == keep_cache && !q[k].idle_state)
                default_ok = 0;
        } else if (ng < (int)sizeof good - 30)
            ng += snprintf(good + ng, sizeof good - (size_t)ng, " %s", q[k].name);
    }
    sis_3d_queue_mode = keep_mode, sis_3d_queue_limit = keep_limit, sis_3d_tex_cache = keep_cache;
    sis_3d_idle_before_state = 0;
    hx_test("qdiag", default_ok && !sis_dead, "the layer's default (queue mode %d) %s; right every time:%s; wrong "
            "(most pixels):%s", keep_mode, default_ok ? "right every time" : "wrong", ng ? good : " none",
            nb ? bad : " none");
    free(truth[0]), free(truth[1]), free(truth[2]), free(row);
    sis_3d_texture(NULL);
}

/* ---- tqdiag (SI6): where the Turbo Queue's overflow goes, and whether any of its settings draws 3D right. With the
 * Turbo Queue off the engine's FIFO holds one triangle, so the CPU can't run ahead of a large one (SI6's profile:
 * the chip idle ~30% of Canyon's frame); with it on, qdiag lost triangles whenever more than ~64 units were in it
 * (SI2). For each setting (the split, the base, SR3D D7, SR34 D0's threshold), in turn:
 *   - the overflow found: two screen-sized trilinear triangles keep the engine busy while up to 1024 writes of
 *     TEXBORDER, each its own marked value, go in behind them; then all of video memory is searched for the marks
 *     (SISTRI-TQF: how many, where, the dwords around the first: the queue's entries in memory, if that is where
 *     they went);
 *   - Gouraud cells and mip-nn's screen drawn by drain-256 (bursts from idle that spill into it) and poll (to the
 *     queue's last unit), twice each, against the Turbo Queue off's sync frames (SISTRI-TQ).
 * The riskiest setting (SR3D D7 set: X.Org's "62K" of the 530) last; a stuck engine ends it. Passes when the engine
 * never stuck: the lines are the result. */
#define TQ_MARK 0x5A5A0000u
static uint32_t tq_scan(uint32_t mark, uint32_t *first, uint32_t *last, uint32_t *in_order, int show)
{
    const uint32_t top = low ? SIS6326_LOW_BYTES : sis.fb_bytes;
    uint32_t off, n = 0, prev = 0;
    *first = *last = 0, *in_order = 1;
    for (off = 0; off < top; off += 4) {
        const uint32_t v = *(volatile uint32_t *)(sis.fb + off);
        if ((v & 0xFFFFF000u) != mark)
            continue;
        if (!n++) {
            *first = off;
            if (show) {
                const uint32_t a = off >= 16 ? off - 16 : 0;
                const volatile uint32_t *d = (const volatile uint32_t *)(sis.fb + a);
                hx_log("SISTRI-TQF the first at %06lx: %06lx: %08lx %08lx %08lx %08lx | %08lx %08lx %08lx %08lx %08lx "
                       "%08lx", (unsigned long)off, (unsigned long)a, (unsigned long)d[0], (unsigned long)d[1],
                       (unsigned long)d[2], (unsigned long)d[3], (unsigned long)d[4], (unsigned long)d[5],
                       (unsigned long)d[6], (unsigned long)d[7], (unsigned long)d[8], (unsigned long)d[9]);
            }
        } else if ((v & 0xFFFu) <= prev)
            *in_order = 0;
        prev = v & 0xFFFu;
        *last = off;
    }
    return n;
}

static void tq_find(const char *name, int idx)
{
    static const float big[2][3][2] = { { { 0, 0 }, { 640, 0 }, { 0, 480 } }, { { 640, 0 }, { 640, 480 }, { 0, 480 } } };
    const uint32_t mark = TQ_MARK | (uint32_t)(idx & 15) << 12;
    uint32_t before, first, last, ordered, n, room0, room1, room2, i, t0, t_idle;
    int h, j;
    before = tq_scan(mark, &first, &last, &ordered, 0);
    room0 = SIS_3D_STATUS_FREE(sis_3d_status());
    clear();
    mip_tex.min_filter = SIS_MIN_LINEAR_MIP_LINEAR;
    sis_3d_texture(&mip_tex);
    for (h = 0; h < 2; h++) {
        sis_vertex v[3];
        for (j = 0; j < 3; j++) {
            memset(&v[j], 0, sizeof v[j]);
            v[j].x = big[h][j][0], v[j].y = big[h][j][1], v[j].z = 0.5f, v[j].w = 1;
            v[j].argb = 0xFFFFFFFFu, v[j].fs = 0xFF000000u;
            v[j].u = big[h][j][0] / 16.0f, v[j].v = big[h][j][1] / 16.0f;     /* (8 texels a pixel: level 3) */
        }
        if (sis_tri(&v[0], &v[1], &v[2]) < 0)
            return;
    }
    room1 = SIS_3D_STATUS_FREE(sis_3d_status());
    n = room1 > 72u ? room1 - 64u : 8u;     /* (never more than the room it says: a full queue holds the bus) */
    if (n > 1024u)
        n = 1024u;
    for (i = 0; i < n; i++)
        sis_wr32(SIS_3D_TEXBORDER, mark | i);
    room2 = SIS_3D_STATUS_FREE(sis_3d_status());
    t0 = sys_time_us();
    if (sis_sync(2000000) < 0) {
        hx_log("SISTRI-TQF %s: the engine never went idle after the burst (%s)", name, sis_dead_why);
        return;
    }
    t_idle = sys_time_us() - t0;
    i = tq_scan(mark, &first, &last, &ordered, 1);
    hx_log("SISTRI-TQF %s: room %lu idle, %lu after the two triangles, %lu after %lu marked writes; idle %lu us "
           "later; marks in memory %lu (before %lu), %06lx..%06lx, %s; sr2c=%02x sr3c=%02x sr3d=%02x sr0b=%02x "
           "sr27=%02x sr34=%02x", name, (unsigned long)room0, (unsigned long)room1, (unsigned long)room2, (unsigned long)n,
           (unsigned long)t_idle, (unsigned long)i, (unsigned long)before, (unsigned long)first, (unsigned long)last,
           ordered ? "in order" : "out of order", sis_sr_read(SIS_SR_TQ_BASE), sis_sr_read(SIS_SR_TQ_SPLIT),
           sis_sr_read(SIS_SR_TQ_SIZE), sis_sr_read(SIS_SR_MISC1), sis_sr_read(SIS_SR_ENGINE),
           sis_sr_read(SIS_SR_TQ_THRESH));
    sis_3d_texture(NULL);
}

/* One screen under a discipline, against its truth: the pixels unlike it (SISTRI-TQ); -1 if the engine stuck */
static long tq_screen(const char *cfg, const char *name, int kind, int mode, uint32_t limit, int rep,
                      const uint16_t *truth, uint16_t *row)
{
    const uint32_t waits = sis_3d_queue_waits;
    long differ = 0, grey = 0;
    uint32_t t0;
    int x, y;
    sis_3d_queue_mode = mode, sis_3d_queue_limit = limit, sis_3d_queue_low = 0xFFFFu;
    t0 = sys_time_us();
    if (mip_screen(SIS_MIN_NEAREST_MIP_NEAREST, kind, QBG) < 0)
        return -1;
    (void)sis_sync(2000000);
    t0 = sys_time_us() - t0;
    for (y = 0; y < H; y++) {
        const uint16_t *t = truth + (size_t)y * W;
        for (x = 0; x < W; x++)
            row[x] = *(volatile uint16_t *)(sis.fb + (uint32_t)y * pitch + (uint32_t)x * 2);
        for (x = 0; x < W; x++)
            if (row[x] != t[x])
                differ++, grey += row[x] == QBG;
    }
    hx_log("SISTRI-TQ %s %s %d: %ld pixels unlike the sync frame (grey %ld), %lu queue waits, least room %lu, %lu us",
           cfg, name, rep, differ, grey, (unsigned long)(sis_3d_queue_waits - waits), (unsigned long)sis_3d_queue_low,
           (unsigned long)t0);
    return differ;
}

/* tqfill (SI6, after tqdiag): the Turbo Queue as SI2 set it (split 3, X.Org's place and size), polled with ever more
 * units in flight, the queue's last unit (poll to TSTATUS's 0) only at the end, then the small limits again: is it
 * the full queue that loses triangles, and does that harm what follows? Kinds: mip-nn's screen (0), the state before
 * each triangle (1), Gouraud cells (2). SISTRI-TQ lines; passes when the engine never stuck. */
static void tqfill(int drain)
{
    static const struct { const char *name; int kind, mode; uint32_t limit; } dd[] = {
        { "gouraud-drain-64", 2, SIS_QM_DRAIN, 64 }, { "mip-drain-64", 0, SIS_QM_DRAIN, 64 },
        { "mip-drain-128", 0, SIS_QM_DRAIN, 128 }, { "states-drain-128", 1, SIS_QM_DRAIN, 128 },
        { "mip-drain-256", 0, SIS_QM_DRAIN, 256 }, { "gouraud-drain-256", 2, SIS_QM_DRAIN, 256 },
        { "states-drain-256", 1, SIS_QM_DRAIN, 256 }, { "mip-drain-512", 0, SIS_QM_DRAIN, 512 },
        { "states-drain-512", 1, SIS_QM_DRAIN, 512 }, { "gouraud-drain-512", 2, SIS_QM_DRAIN, 512 },
        { "mip-drain-1024", 0, SIS_QM_DRAIN, 1024 }, { "mip-drain-2048", 0, SIS_QM_DRAIN, 2048 },
        { "mip-drain-3500", 0, SIS_QM_DRAIN, 3500 },
        { "then-mip-poll-64", 0, SIS_QM_POLL, 64 }, { "after-mip-drain-256", 0, SIS_QM_DRAIN, 256 },
        { "after-states-drain-512", 1, SIS_QM_DRAIN, 512 } };
    static const struct { const char *name; int kind, mode; uint32_t limit; } dp[] = {
        { "gouraud-poll-64", 2, SIS_QM_POLL, 64 }, { "mip-poll-64", 0, SIS_QM_POLL, 64 }, { "mip-poll-128", 0, SIS_QM_POLL, 128 },
        { "states-poll-128", 1, SIS_QM_POLL, 128 }, { "mip-poll-512", 0, SIS_QM_POLL, 512 }, { "states-poll-512", 1, SIS_QM_POLL, 512 },
        { "mip-poll-1024", 0, SIS_QM_POLL, 1024 }, { "mip-poll-2048", 0, SIS_QM_POLL, 2048 }, { "states-poll-2048", 1, SIS_QM_POLL, 2048 },
        { "gouraud-poll-2048", 2, SIS_QM_POLL, 2048 }, { "mip-poll-3000", 0, SIS_QM_POLL, 3000 }, { "mip-poll-3500", 0, SIS_QM_POLL, 3500 },
        { "mip-poll-3700", 0, SIS_QM_POLL, 3700 }, { "mip-poll-full", 0, SIS_QM_POLL, 0 },
        { "after-mip-poll-128", 0, SIS_QM_POLL, 128 }, { "after-mip-poll-1024", 0, SIS_QM_POLL, 1024 }, { "after-states-poll-512", 1, SIS_QM_POLL, 512 } };
    const int keep_mode = sis_3d_queue_mode;
    const uint32_t keep_limit = sis_3d_queue_limit;
    const int nd = drain ? (int)(sizeof dd / sizeof dd[0]) : (int)(sizeof dp / sizeof dp[0]);
    uint16_t *truth[3] = { NULL, NULL, NULL }, *row;
    char res[600] = "";
    int nr = 0, k, m, r, x, y, stuck = 0;
    if (!(truth[0] = malloc((size_t)W * H * 2)) || !(truth[1] = malloc((size_t)W * H * 2)) ||
        !(truth[2] = malloc((size_t)W * H * 2)) || !(row = malloc((size_t)W * 2))) {
        hx_test("tqfill", 0, "no memory");
        return;
    }
    if (mip_levels(toff) < 0) {
        hx_test("tqfill", 0, "the levels couldn't be written");
        return;
    }
    (void)sis_sync(2000000);
    if (sis.tq)
        (void)sis_tq(0);
    for (k = 0; k < 3 && !sis_dead; k++) {      /* (the truths: the Turbo Queue off, idle after each triangle) */
        sis_3d_queue_mode = SIS_QM_SYNC, sis_3d_queue_limit = 0;
        if (mip_screen(SIS_MIN_NEAREST_MIP_NEAREST, k, QBG) < 0)
            break;
        (void)sis_sync(2000000);
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++)
                truth[k][(size_t)y * W + x] = *(volatile uint16_t *)(sis.fb + (uint32_t)y * pitch + (uint32_t)x * 2);
    }
    sisrun_step("tqfill: the Turbo Queue on (split 3 at %06lx), polled with ever more units in flight",
                (unsigned long)SIS_TQ_OFF);
    (void)sis_sync(2000000);
    if (sis_tq(1) < 0) {
        hx_test("tqfill", 0, "the Turbo Queue didn't go on");
        return;
    }
    (void)sis_sync(2000000);
    sis_3d_queue_idle = SIS_3D_STATUS_FREE(sis_3d_status());
    for (m = 0; m < nd && !sis_dead; m++) {
        const char *name = drain ? dd[m].name : dp[m].name;
        const int kind = drain ? dd[m].kind : dp[m].kind, mode = drain ? dd[m].mode : dp[m].mode;
        const uint32_t limit = drain ? dd[m].limit : dp[m].limit;
        long worst = 0;
        for (r = 1; r <= 2 && !sis_dead; r++) {
            const long w = tq_screen("tq", name, kind, mode, limit, r, truth[kind], row);
            if (w < 0) {
                stuck = 1;
                break;
            }
            if (w > worst)
                worst = w;
        }
        if (nr < (int)sizeof res - 40)
            nr += snprintf(res + nr, sizeof res - (size_t)nr, " %s:%ld", name, worst);
    }
    sis_3d_queue_mode = SIS_QM_POLL, sis_3d_queue_limit = 0;
    (void)sis_sync(2000000);
    (void)sis_tq(0);
    sis_3d_queue_idle = SIS_3D_STATUS_FREE(sis_3d_status());
    sis_3d_queue_mode = keep_mode, sis_3d_queue_limit = keep_limit;
    hx_test("tqfill", !sis_dead && !stuck, "%s; the most pixels wrong of two:%s", sis_dead ? sis_dead_why :
            "the engine never stuck", res);
    free(truth[0]), free(truth[1]), free(truth[2]), free(row);
    sis_3d_texture(NULL);
}

static void tqdiag(void)
{
    enum { MIP, GOURAUD };
    static const struct { const char *name; int split; uint32_t base; int size, thr; } c[] = {
        { "tq", 3, SIS_TQ_OFF, -1, -1 },            /* (SI2's: Utah-GLX's split, X.Org's place and size) */
        { "tq-base-3.5mb", 3, 0x380000u, -1, -1 },
        { "tq-thr0", 3, SIS_TQ_OFF, -1, 0 },        /* (SR34 D0 clear: the BIOS sets the low threshold) */
        { "tq-split2", 2, SIS_TQ_OFF, -1, -1 },
        { "tq-split1", 1, SIS_TQ_OFF, -1, -1 },
        { "tq-split0", 0, SIS_TQ_OFF, -1, -1 },
        { "tq-62k", 3, SIS_TQ_OFF, 1, -1 } };
    static const struct { const char *name; int kind, mode; uint32_t limit; } d[] = {
        { "gouraud-drain-256", GOURAUD, SIS_QM_DRAIN, 256 }, { "gouraud-poll", GOURAUD, SIS_QM_POLL, 0 },
        { "mip-drain-256", MIP, SIS_QM_DRAIN, 256 }, { "mip-poll", MIP, SIS_QM_POLL, 0 },
        { "mip-poll-128", MIP, SIS_QM_POLL, 128 } };
    const int keep_mode = sis_3d_queue_mode, keep_split = sis_tq_split;
    const uint32_t keep_limit = sis_3d_queue_limit;
    uint16_t *truth[2] = { NULL, NULL }, *row;
    char good[400] = "", bad[400] = "";
    int ng = 0, nb = 0, k, m, r, x, y;
    if (!(truth[0] = malloc((size_t)W * H * 2)) || !(truth[1] = malloc((size_t)W * H * 2)) ||
        !(row = malloc((size_t)W * 2))) {
        hx_test("tqdiag", 0, "no memory");
        return;
    }
    if (mip_levels(toff) < 0) {
        hx_test("tqdiag", 0, "the levels couldn't be written");
        return;
    }
    (void)sis_sync(2000000);
    if (sis.tq)
        (void)sis_tq(0);
    for (k = 0; k < 2 && !sis_dead; k++) {      /* (the truths: the Turbo Queue off, idle after each triangle) */
        sis_3d_queue_mode = SIS_QM_SYNC, sis_3d_queue_limit = 0;
        if (mip_screen(SIS_MIN_NEAREST_MIP_NEAREST, k == MIP ? 0 : 2, QBG) < 0)
            break;
        (void)sis_sync(2000000);
        for (y = 0; y < H; y++)
            for (x = 0; x < W; x++)
                truth[k][(size_t)y * W + x] = *(volatile uint16_t *)(sis.fb + (uint32_t)y * pitch + (uint32_t)x * 2);
    }
    sisrun_step("tqdiag: the Turbo Queue off, a burst behind two big triangles (the FIFO alone)");
    tq_find("off", 0);
    for (k = 0; k < (int)(sizeof c / sizeof c[0]) && !sis_dead; k++) {
        long worst = 0;
        sisrun_step("tqdiag %s: split %d, base %06lx, SR3D D7 %d, SR34 D0 %d", c[k].name, c[k].split,
                    (unsigned long)c[k].base, c[k].size, c[k].thr);
        sis_tq_split = c[k].split, sis_tq_base = c[k].base, sis_tq_size_bit = c[k].size, sis_tq_threshold = c[k].thr;
        (void)sis_sync(2000000);
        if (sis_tq(1) < 0)
            break;
        (void)sis_sync(2000000);
        sis_3d_queue_idle = SIS_3D_STATUS_FREE(sis_3d_status());
        sis_3d_queue_mode = SIS_QM_POLL, sis_3d_queue_limit = 0;
        tq_find(c[k].name, k + 1);
        for (m = 0; m < (int)(sizeof d / sizeof d[0]) && !sis_dead; m++)
            for (r = 0; r < 2 && !sis_dead; r++) {
                const uint32_t waits = sis_3d_queue_waits;
                long differ = 0, grey = 0;
                uint32_t t0;
                sis_3d_queue_mode = d[m].mode, sis_3d_queue_limit = d[m].limit, sis_3d_queue_low = 0xFFFFu;
                t0 = sys_time_us();
                if (mip_screen(SIS_MIN_NEAREST_MIP_NEAREST, d[m].kind == MIP ? 0 : 2, QBG) < 0)
                    break;
                (void)sis_sync(2000000);
                t0 = sys_time_us() - t0;
                for (y = 0; y < H; y++) {
                    const uint16_t *t = truth[d[m].kind] + (size_t)y * W;
                    for (x = 0; x < W; x++)
                        row[x] = *(volatile uint16_t *)(sis.fb + (uint32_t)y * pitch + (uint32_t)x * 2);
                    for (x = 0; x < W; x++)
                        if (row[x] != t[x])
                            differ++, grey += row[x] == QBG;
                }
                hx_log("SISTRI-TQ %s %s %d: %ld pixels unlike the sync frame (grey %ld), %lu queue waits, least room "
                       "%lu, %lu us", c[k].name, d[m].name, r + 1, differ, grey,
                       (unsigned long)(sis_3d_queue_waits - waits), (unsigned long)sis_3d_queue_low,
                       (unsigned long)t0);
                if (differ > worst)
                    worst = differ;
            }
        sis_3d_queue_mode = SIS_QM_POLL, sis_3d_queue_limit = 0;
        (void)sis_sync(2000000);
        (void)sis_tq(0);
        if (c[k].thr >= 0)                  /* (SR34 as found again) */
            sis_sr_write(SIS_SR_TQ_THRESH, sis_found_sr[SIS_SR_TQ_THRESH]);
        if (c[k].size >= 0)
            sis_sr_write(SIS_SR_TQ_SIZE, sis_found_sr[SIS_SR_TQ_SIZE]);
        sis_tq_split = keep_split, sis_tq_base = SIS_TQ_OFF, sis_tq_size_bit = -1, sis_tq_threshold = -1;
        sis_3d_queue_idle = SIS_3D_STATUS_FREE(sis_3d_status());
        sis_3d_texture(NULL);
        if (sis_dead)
            nb += snprintf(bad + nb, sizeof bad - (size_t)nb, " %s:stuck", c[k].name);
        else if (worst) {
            if (nb < (int)sizeof bad - 40)
                nb += snprintf(bad + nb, sizeof bad - (size_t)nb, " %s:%ld", c[k].name, worst);
        } else if (ng < (int)sizeof good - 30)
            ng += snprintf(good + ng, sizeof good - (size_t)ng, " %s", c[k].name);
    }
    sis_3d_queue_mode = keep_mode, sis_3d_queue_limit = keep_limit;
    hx_test("tqdiag", !sis_dead, "%s; right every time:%s; wrong (most pixels):%s",
            sis_dead ? sis_dead_why : "the engine never stuck", ng ? good : " none", nb ? bad : " none");
    free(truth[0]), free(truth[1]), free(row);
    sis_3d_texture(NULL);
}

/* ---- heapcheck: textures into the upper 4 MB the way DOS-GL's back end writes them (sis_tex_load: the CPU through
 * the 8 MB window; no texture goes through the 2D engine, which wraps at 4 MB: SIS8MB), each at an address whose
 * low-4 MB twin (4 MB down) holds a known pattern first: the twin unchanged and the texture read back right. The
 * twins: the screen, the device's depth buffer (12C000h, the address in 380ea39's 8284), 2 MB, under the staging. */
static void heapcheck(void)
{
    static const uint32_t at[4] = { 0x480000u, 0x52C000u, 0x600000u, 0x7C0000u };
    uint16_t *tex = malloc(128 * 128 * 2);
    unsigned k;
    int i;
    if (!tex) {
        hx_test("heapcheck", 0, "no memory");
        return;
    }
    if (sis.fb_bytes < 8u * MB) {
        hx_test("heapcheck", 0, "only %lu KB mapped: no upper 4 MB", (unsigned long)(sis.fb_bytes >> 10));
        free(tex);
        return;
    }
    for (k = 0; k < 4; k++) {
        const uint32_t twin = at[k] - 4u * MB;
        volatile uint16_t *lo = (volatile uint16_t *)(sis.fb + twin), *hi = (volatile uint16_t *)(sis.fb + at[k]);
        sis_texture t;
        char name[24];
        long twin_bad = 0, tex_bad = 0;
        snprintf(name, sizeof name, "heap-%06lx", (unsigned long)at[k]);
        sisrun_step("%s: a 128x128 565 texture there by sis_tex_load, its twin at %06lx checked", name,
                    (unsigned long)twin);
        (void)sis_3d_sync(1000000);
        for (i = 0; i < 128 * 128; i++) {
            lo[i] = (uint16_t)(0xA55A ^ (unsigned)i);
            tex[i] = (uint16_t)(0x1234 + (unsigned)i * 7u + k);
        }
        memset(&t, 0, sizeof t);
        t.base = at[k], t.fmt = SIS_TEX_RGB565, t.lw = t.lh = 7, t.levels = 1;
        if (sis_tex_load(&t, 0, tex) < 0) {
            hx_test(name, 0, "sis_tex_load refused %06lx", (unsigned long)at[k]);
            continue;
        }
        for (i = 0; i < 128 * 128; i++) {
            twin_bad += lo[i] != (uint16_t)(0xA55A ^ (unsigned)i);
            tex_bad += hi[i] != tex[i];
        }
        hx_test(name, !twin_bad && !tex_bad, "the twin at %06lx %s (%ld of 16384 changed); the texture %s (%ld wrong)",
                (unsigned long)twin, twin_bad ? "CHANGED" : "unchanged", twin_bad, tex_bad ? "wrong" : "right", tex_bad);
    }
    free(tex);
    sis_3d_tex_written();
}

/* ---- clearmix: clears between frames of 3D drawing, the way DOS-GL's back end draws (docs/sis6326.md, "The
 * stuck engine"). GLBENCH on b35c811 left 8284 D31 stuck ("Enhanced Color Expansion Busy") within two frames: its
 * last command a 2D fill of the depth buffer at 12C000h after 3D drawing. Here the device's layout (colour A at 0,
 * B at 96000h, Z16 at 12C000h, pitch 1280) and, each frame: the clear (by the 2D engine's fills or the 3D engine's
 * rectangle, as the variant says), 30 textured triangles Z-tested into the hidden buffer, the engine waited for,
 * then the hidden buffer shown by the display start and the retrace (the device's swap). A variant passes when
 * cm_frames frames (cmframes=N, 2000) go by with the engine never stuck; stuck, the frame and the registers are
 * logged (SISTRI-CM lines), the layer's recovery steps run, and the next variant starts. */
static void clearmix(void)
{
    static const struct { const char *name; int colour2d, z2d, swap, sync_first; uint32_t z_off; } cm[] = {
        { "cm-2d", 1, 1, 1, 0, 0x12C000u },        /* (the back end's clears on b35c811) */
        { "cm-2d-noswap", 1, 1, 0, 0, 0x12C000u },
        { "cm-2d-z1mb", 1, 1, 1, 0, 0x100000u },   /* (SISTRI's own depth buffer's place) */
        { "cm-2d-sync", 1, 1, 1, 1, 0x12C000u },   /* (both engines waited for, then 1 ms, before the fills) */
        { "cm-2d-colour", 1, 0, 1, 0, 0x12C000u }, /* (2D colour, the depth by the 3D engine) */
        { "cm-2d-z", 0, 1, 1, 0, 0x12C000u },      /* (3D colour, the depth by the 2D engine) */
        { "cm-3d", 0, 0, 1, 0, 0x12C000u } };      /* (both by the 3D engine: the back end's now) */
    static const uint32_t buf[2] = { 0, 0x96000u };
    uint16_t *tex = malloc(64 * 64 * 2);
    sis_texture t;
    unsigned k;
    int i;
    if (!tex) {
        hx_test("clearmix", 0, "no memory");
        return;
    }
    for (i = 0; i < 64 * 64; i++)
        tex[i] = (uint16_t)(((i >> 6) ^ i) & 8 ? 0xF81F : 0x07E0) ^ (uint16_t)(i * 37);
    memset(&t, 0, sizeof t);
    t.base = toff, t.fmt = SIS_TEX_RGB565, t.lw = t.lh = 6, t.levels = 1, t.mag_linear = 1;
    t.min_filter = SIS_MIN_LINEAR, t.env = SIS_ENV_MODULATE, t.persp = 1;
    if (sis_tex_load(&t, 0, tex) < 0) {
        hx_test("clearmix", 0, "the texture couldn't be written");
        free(tex);
        return;
    }
    free(tex);
    for (k = 0; k < sizeof cm / sizeof cm[0]; k++) {
        int f, shown = 0, stuck = -1;
        uint32_t t0;
        sisrun_step("%s: %d frames of a clear (colour by the %s engine, depth by the %s, at %06lx) then 30 "
                    "triangles%s", cm[k].name, cm_frames, cm[k].colour2d ? "2D" : "3D", cm[k].z2d ? "2D" : "3D",
                    (unsigned long)cm[k].z_off, cm[k].swap ? ", the buffers swapped" : "");
        t0 = sys_time_us();
        for (f = 0; f < cm_frames && stuck < 0; f++) {
            const uint32_t back = buf[shown ^ 1];
            sis_3d_target(back, pitch, bpp, W, H);
            sis_3d_zbuf(cm[k].z_off, pitch);
            if (cm[k].sync_first) {
                (void)sis_3d_sync(1000000);
                sys_delay_us(1000);
            }
            if (cm[k].colour2d) {
                sis_set_target(back, pitch, bpp);
                sis_set_clip(0, 0, W, H);
                sis_fill(0, 0, W, H, (uint32_t)(f * 0x0841u) & 0xFFFFu);
            }
            if (cm[k].z2d) {
                sis_set_target(cm[k].z_off, pitch, 16);
                sis_set_clip(0, 0, W, H);
                sis_fill(0, 0, W, H, SIS_3D_Z_FAR);
            }
            if (cm[k].colour2d || cm[k].z2d)
                (void)sis_sync(1000000);
            if (!cm[k].colour2d || !cm[k].z2d)
                (void)sis_3d_clear(0, 0, W, H, !cm[k].colour2d, 0xFF000000u | (uint32_t)f * 0x010203u, !cm[k].z2d,
                                   1.0f);
            sis_3d_depth(1, SIS_Z_LESS, 1);
            sis_3d_texture(&t);
            for (i = 0; i < 30; i++) {
                sis_vertex v[3];
                int j;
                random_box();
                for (j = 0; j < 3; j++) {
                    random_vertex(&v[j]);
                    v[j].u = rf(-1, 2), v[j].v = rf(-1, 2), v[j].w = rf(0.3f, 1);
                }
                (void)sis_tri(&v[0], &v[1], &v[2]);
            }
            sis_3d_texture(NULL);
            sis_3d_depth(0, SIS_Z_ALWAYS, 0);
            if (sis_3d_sync(1000000) < 0 || !sis_engine_settled(20000)) {
                stuck = f;
                break;
            }
            if (cm[k].swap) {
                shown ^= 1;
                (void)sis_set_start(buf[shown]);
                (void)sis_vsync_wait(50000);
            }
        }
        t0 = sys_time_us() - t0;
        if (stuck >= 0) {
            sis_engine_state st0;
            int n;
            sis_engine_read(&st0);
            n = sis_recover(NULL);
            hx_log("SISTRI-CM %s stuck at frame %d (82AA=%04x 8280=%08lx 8284=%08lx TSTATUS=%08lx; %s): %s", cm[k].name,
                   stuck, st0.cmd, (unsigned long)st0.src, (unsigned long)st0.dst, (unsigned long)st0.tstatus,
                   sis_dead_why, n > 0 ? sis_recover_steps[n] : "no recovery step worked");
            hx_test(cm[k].name, 0, "the engine stuck at frame %d of %d (8284 %08lx); %s", stuck, cm_frames,
                    (unsigned long)st0.dst, n > 0 ? "recovered" : "not recovered");
            if (n <= 0)
                break;
        } else
            hx_test(cm[k].name, 1, "%d frames, the engine never stuck; %lu ms", cm_frames, (unsigned long)(t0 / 1000));
        (void)sis_set_start(0);
    }
    sis_3d_texture(NULL);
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
        else if (!strncmp(argv[i], "zmul=", 5)) sis_3d_zmul = (float)atof(argv[i] + 5);
        else if (!strcmp(argv[i], "rawblend")) sis_3d_blend_raw = 1;
        else if (!strcmp(argv[i], "texdiag")) mode_texdiag = 1;
        else if (!strcmp(argv[i], "texfmt")) mode_texfmt = 1;
        else if (!strcmp(argv[i], "tridiag")) mode_tridiag = 1;
        else if (!strcmp(argv[i], "mipdiag")) mode_mipdiag = 1;
        else if (!strcmp(argv[i], "qdiag")) mode_qdiag = 1;
        else if (!strcmp(argv[i], "tqdiag")) mode_tqdiag = 1;
        else if (!strcmp(argv[i], "tqfill")) mode_tqfill = 1;
        else if (!strcmp(argv[i], "tqdrain")) mode_tqdrain = 1;
        else if (!strcmp(argv[i], "clearmix")) mode_clearmix = 1;
        else if (!strcmp(argv[i], "heapcheck")) mode_heapcheck = 1;
        else if (!strncmp(argv[i], "cmframes=", 9)) cm_frames = atoi(argv[i] + 9);
        else if (!strncmp(argv[i], "savepfx=", 8)) save_pfx = argv[i] + 8;
        else if (!strncmp(argv[i], "qlimit=", 7)) sis_3d_queue_limit = (uint32_t)atol(argv[i] + 7);
        else if (!strcmp(argv[i], "tq3d")) sis_3d_tq = 1;
        else if (!strncmp(argv[i], "qmode=", 6)) sis_3d_queue_mode = !strcmp(argv[i] + 6, "poll") ? SIS_QM_POLL :
                                                                   !strcmp(argv[i] + 6, "drain") ? SIS_QM_DRAIN : SIS_QM_SYNC;
        else if (!strncmp(argv[i], "save=", 5)) save_list = argv[i] + 5;
        else if (!strcmp(argv[i], "prset")) prset = 1;
        else if (!strcmp(argv[i], "nofix")) sis_3d_span_fix = 0;
        else if (!strcmp(argv[i], "glref")) glref = 1;
    }
    if (sr.zscale != 65535 && sr.zscale != 65536)
        sr.zscale = 32768;                  /* (the chip's: z x 32768, SISTRI0's zrange) */
    sisrun_init(argv, "SISTRI", "SISTRI.TXT");
    hx_log("SISTRI-ARGS n=%d%s%s xyb=%.3f uvb=%.3f zs=%d zmul=%.3f span fix %d%s %d bits, Z/textures %s, queue "
           "%s%s%s%s%s%s%s%s%s; queue mode %d (0 poll, 1 drain, 2 sync), limit %lu, Turbo Queue for 3D %d", ntri,
           only ? " only=" : "", only ? only : "", sis_3d_xy_bias, sis_3d_uv_bias, sr.zscale, sis_3d_zmul,
           sis_3d_span_fix, prset ? " prset" : glref ? " glref" : "", bpp,
           low ? "low (1 MB, 2 MB)" : "Z low (1 MB), textures high (6 MB)", sis_tq_wanted ? "on" : "off",
           sis_3d_blend_raw ? ", raw blend codes" : "", mode_texdiag ? "; texdiag" : "", mode_texfmt ? "; texfmt" : "",
           mode_tridiag ? "; tridiag" : "", mode_mipdiag ? "; mipdiag" : "",
           mode_qdiag ? "; qdiag" : mode_tqdiag ? "; tqdiag" : mode_clearmix ? "; clearmix" : "",
           save_list ? "; save=" : "", save_list ? save_list : "", sis_3d_queue_mode,
           (unsigned long)sis_3d_queue_limit, sis_3d_tq);
    if (low)
        toff = 2 * MB;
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
            hx_log("SISTRI-UPPER the upper 4 MB isn't reachable: textures in the low 4 MB");
            low = 1, toff = 2 * MB;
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
    if (prset)
        sis_3d_extra_enables(SIS_EN_PRSET);
    sis_3d_target(0, pitch, bpp, W, H);
    sis_3d_zbuf(zoff, pitch);
    if (mode_texdiag || mode_texfmt || mode_tridiag || mode_mipdiag || mode_qdiag || mode_clearmix || mode_heapcheck ||
        mode_tqdiag || mode_tqfill || mode_tqdrain) {
        if (mode_heapcheck)
            heapcheck();
        if (mode_tqdrain && !sis_dead)
            tqfill(1);
        if (mode_tqfill && !sis_dead)
            tqfill(0);
        if (mode_tqdiag && !sis_dead)
            tqdiag();
        if (mode_clearmix && !sis_dead)
            clearmix();
        if (mode_qdiag && !sis_dead)
            qdiag();
        if (mode_tridiag && !sis_dead)
            tridiag();
        if (mode_texdiag && !sis_dead)
            texdiag();
        if (mode_texfmt && !sis_dead)
            texfmt();
        if (mode_mipdiag && !sis_dead)
            mipdiag();
    } else {
        plain_cases();
        if (!sis_dead)
            tex_cases_run();
        if (!sis_dead)
            texdiag();                      /* (only= names a td- case to run one: texdiag runs them all) */
        if (!sis_dead)
            texfmt();
        if (!sis_dead)
            mipdiag();
        if (!sis_dead)
            heapcheck();
    }
    hx_log("SISTRI-COUNT %lu triangles, %lu queue waits, least room %lu of %lu", (unsigned long)sis_3d_triangles,
           (unsigned long)sis_3d_queue_waits, (unsigned long)sis_3d_queue_low, (unsigned long)sis_3d_queue_idle);
    sisrun_close();
    return 0;
}
