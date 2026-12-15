/* pm2tri.c - PM2TRI: the Permedia 2's 3D against OpenGL's rules (docs/permedia2.md, PM2; VTRI's scenes,
 * tests/virge/vtri.c, with SISTRI's way: tests/sis6326/sistri.c). At 640x480x16 (RGB565) into the screen, Z16 at
 * 1 MB, maps at 2 MB, through the Delta's float vertex stores; each case drawn by the card and by the reference
 * (pm2ref.c), the screen compared pixel by pixel: coverage, and the colour within tol steps of 5 bits, passing when
 * no more than a fraction of the drawn pixels is off. Before the cases: uvscale (pm23d.h: what s and t are in; the
 * layer set from it) and calibrate (one triangle: the sample point at x + 0.5 or x).
 *
 *   PM2TRI [n=N] [only=CASE] [seed=N] [xyb=F] [centre=0|0.5] [alpha=R] [round] [noalpha=A] [ci4high] [packed]
 *          [nosub] [persp=0|1] [param=0|1|2] [st=maps|texels,MUL] [k=MIN,MAX]
 *
 *   n        triangles a case (60; the textured ones half)          only     that case alone (calibrate still runs)
 *   centre   skip calibrate: the reference's sample point            alpha    skip alpha-rule's choice: R (pm2ref.h)
 *   round    the reference rounds colours to 565 (it truncates)      noalpha  a texel without alpha reads A (255)
 *   ci4high  CI4's even texel in the high nibble                     k        texels a pixel in every textured case
 *   xyb, packed, nosub, persp, param, st: as PM2TRI0
 *
 * The cases (each an HX-TEST; PM2TRI-CASE lines give each one's set-up):
 *   random, mesh (shared edges: every pixel once), flat (vertex c's colour), flat-const (ColorDDAMode flat and
 *   ConstantColor), zbuf (LESS, written), zfunc-never ... zfunc-always (each of the eight over a layer at z 0.5);
 *   alpha-rule (flat versus smooth alpha: OpenGL's plane against each flat rule, the best taken), blend (SRC_ALPHA,
 *   ONE_MINUS_SRC_ALPHA by the vertices' alpha, under the rule found), blend-recipes (GL pairs built from the
 *   chip's three blends: PM2TRI-RECIPE lines), blend-codes (all 128 AlphaBlendMode
 *   operations, each against every pair of GLINT's factors: PM2TRI-BLEND lines; passes when TI's three documented
 *   codes do as TI says), fog (the vertices' index: TI's direction and the other tried);
 *   tex-nearest, tex-linear, tex-persp, tex-persp-linear, tex-modulate, tex-decal, tex-8888, tex-5551, tex-4444,
 *   tex-565, tex-332, tex-ci8, tex-ci4, tex-l8, tex-a8, tex-i8 (the LUT), tex-mirror, tex-clamp, tex-nonsquare, tex-alpha
 *   (4444 by the texel's alpha, blended), tex-fog; chroma-pass, chroma-fail, chroma-texel (the chroma test on the
 *   texel: keyed texels kept, dropped, or drawn untextured); chroma-alpha, chroma-alpha-lin, chroma-alpha-mod (PM4's
 *   alpha test: bounds on the texel's alpha alone, NEAREST, LINEAR, under MODULATE).
 *
 * Writes: the layer's (pm2.h, pm2/tri.h); the CPU clears the screen and the localbuffer and writes the maps.
 * Everything put back at the end (test "restore"). Lines on COM1 and in <out>\PM2TRI.TXT. */
#include "pm23d.h"

static const char *only;
static int ntri = 60, centre_given, alpha_given, noalpha = 255;
static float kover[2];
static int want(const char *s) { return !only || !strcmp(only, s); }

static float bx, by;
static void random_box(void) { bx = p3_rf(2, W - 152), by = p3_rf(2, H - 152); }

static uint32_t argb(float r, float g, float b, float a)
{
    return (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)g << 8 | (uint32_t)b;
}

static void random_vertex(pm2_vertex *v)
{
    *v = p3_v(bx + p3_rf(0, 150), by + p3_rf(0, 150), p3_rf(0, 1), argb(p3_rf(16, 255), p3_rf(16, 255),
              p3_rf(16, 255), 255));    /* (never black: black is "not drawn") */
}

/* The screen black, Z far, both state's off */
static void fresh(void)
{
    pr_reset();
    p3_clear(0, 0xFFFF);
    pm2_3d_depth(0, PM2_Z_ALWAYS, 0);
    pm2_3d_blend(0, 0);
    pm2_3d_fog(0, 0);
    pm2_3d_smooth(1);
    pm2_3d_texture(NULL);
    pm2_3d_chroma(0, 0, 0, 0);
}

static void random_case(const char *name, double frac)
{
    int i;
    say("PM2TRI-CASE %s: %d Gouraud triangles, no Z", name, ntri);
    for (i = 0; i < ntri; i++) {
        pm2_vertex a, b, c;
        random_box();
        random_vertex(&a), random_vertex(&b), random_vertex(&c);
        p3_both(&a, &b, &c);
    }
    (void)p3_result(name, frac, 1);
}

/* ---- calibrate: one triangle, coverage against both sample points */
static void calibrate(void)
{
    pm2_vertex v[3];
    pr_vertex r[3];
    pr_result res;
    long halves, wholes;
    int i;
    fresh();
    v[0] = p3_v(100.1875f, 100.3125f, 0, 0xFFFF0000u), v[1] = p3_v(500.4375f, 120.0625f, 0, 0xFF00FF00u);
    v[2] = p3_v(300.5625f, 400.6875f, 0, 0xFF0000FFu);
    if (pm2_tri(&v[0], &v[1], &v[2]) < 0 || !p3_synced("calibrate"))
        return;
    for (i = 0; i < 3; i++)
        p3_to_ref(&v[i], &r[i]);
    pr.centre = 0.5, pr_clear(0, 0xFFFF), pr_tri(&r[0], &r[1], &r[2]), pr_compare(pm2.fb, p3_pitch, 255, &res);
    halves = res.cover;
    pr.centre = 0, pr_clear(0, 0xFFFF), pr_tri(&r[0], &r[1], &r[2]), pr_compare(pm2.fb, p3_pitch, 255, &res);
    wholes = res.cover;
    pr.centre = wholes < halves ? 0 : 0.5;
    check("calibrate", (wholes < halves ? wholes : halves) < 200, "pixels drawn otherwise: %ld against centres at x + "
          "0.5, %ld at x: the reference samples at %s", halves, wholes, pr.centre ? "x + 0.5" : "x");
}

/* ---- alpha-rule: flat versus smooth alpha. Triangles whose corners' alphas differ, blended (84) over a mid grey;
   the screen against the reference with each rule; the best kept for blend */
static void alpha_rule_case(void)
{
    static const char *const rules[6] = { "OpenGL's plane", "vertex c's", "vertex a's", "the top vertex's",
                                          "the bottom vertex's", "the middle vertex's" };
    static pm2_vertex tv[40][3];
    long err[6];
    int i, k, best = 0, nt = ntri / 2 > 8 ? ntri / 2 : 8;
    say("PM2TRI-CASE alpha-rule: %d triangles, corner alphas 40..230, blended (op 84) over grey 808080; the reference "
        "with each alpha rule", nt);
    for (i = 0; i < nt && i < 40; i++) {
        random_box();
        for (k = 0; k < 3; k++) {
            random_vertex(&tv[i][k]);
            tv[i][k].argb = (tv[i][k].argb & 0xFFFFFFu) | (uint32_t)(40 + p3_rnd(191)) << 24;
        }
    }
    fresh();
    p3_clear(0x8410, 0xFFFF);
    pm2_3d_blend(1, PM2_BLEND_TI_BLEND);
    for (i = 0; i < nt && i < 40; i++)
        (void)pm2_tri(&tv[i][0], &tv[i][1], &tv[i][2]);
    pm2_3d_blend(0, 0);
    if (!p3_synced("alpha-rule"))
        return;
    for (k = 0; k < 6; k++) {
        pr_result r;
        pr.alpha_rule = k;
        pr_clear(0x8410, 0xFFFF);
        pr.blend = 1, pr.bsrc = PM2_BS_SRC_ALPHA, pr.bdst = PM2_BD_INV_SRC_ALPHA;
        for (i = 0; i < nt && i < 40; i++) {
            pr_vertex a, b, c;
            p3_to_ref(&tv[i][0], &a), p3_to_ref(&tv[i][1], &b), p3_to_ref(&tv[i][2], &c);
            pr_tri(&a, &b, &c);
        }
        pr_compare(pm2.fb, p3_pitch, 1, &r);
        err[k] = r.colour + r.cover;
        say("PM2TRI-ALPHA rule %d (%s): %ld of %ld pixels off", k, rules[k], err[k], r.drawn);
        if (err[k] < err[best])
            best = k;
    }
    pr.blend = 0;
    if (!alpha_given)
        pr.alpha_rule = best;
    check("alpha-rule", err[best] * 30 < (long)W * H, "the best: %s (%ld off); OpenGL's plane %ld off; the reference "
          "now uses %s", rules[best], err[best], err[0], rules[pr.alpha_rule]);
}

/* ---- blend-codes: every AlphaBlendMode Operation (0-127) over a horizontal gradient, the source a vertical one at
   alpha C0h; each cell's inner pixels against every pair of GLINT's factors (the destination alpha 1: 565) */
static uint16_t *bg_copy;

static void blend_eval(int op, int x0, int y0, const double top[3], const double bot[3], int *best_s, int *best_d,
                       long *best_e, long *own_e, long *n)
{
    const double as = 192;
    int s, d, x, y, k;
    *best_e = 0x7FFFFFFF, *own_e = -1, *n = 0;
    for (s = 0; s <= 8; s++)
        for (d = 0; d <= 7; d++) {
            long e = 0, cnt = 0;
            for (y = y0 + 6; y < y0 + 24; y++)
                for (x = x0 + 6; x < x0 + 34; x++) {
                    const double f = (y + 0.5 - (y0 + 4)) / 22.0;
                    double cs[4], cd[4], o[3];
                    uint16_t got = *(volatile uint16_t *)(pm2.fb + (uint32_t)(y * W + x) * 2u), want;
                    for (k = 0; k < 3; k++)
                        cs[k] = top[k] + (bot[k] - top[k]) * f;
                    cs[3] = as;
                    pr_unpack(bg_copy[y * W + x], cd);
                    cd[3] = 255;
                    for (k = 0; k < 3; k++)
                        o[k] = cs[k] * pr_factor(s, 1, cs, cd, k) + cd[k] * pr_factor(d, 0, cs, cd, k);
                    want = pr_pack(o[0], o[1], o[2]);
                    {
                        const int dr = abs((got >> 11) - (want >> 11)), dg = abs(((got >> 5) & 63) - ((want >> 5) & 63));
                        const int db = abs((got & 31) - (want & 31));
                        e += dr > 1 || dg > 2 || db > 1;
                    }
                    cnt++;
                }
            if (e < *best_e)
                *best_e = e, *best_s = s, *best_d = d;
            if (s == (op & 15) && d == (op >> 4))
                *own_e = e;
            *n = cnt;
        }
}

/* ramp 0: BlendType RGB, the first run's (2026-12-11: only 84 and 16 blended, every other code wrote the source);
   ramp 1: BlendType Ramp for every code (TI: PreMult, 81, needs it) */
static void blend_codes_case(int ramp)
{
    static const double top[3] = { 250, 250, 30 }, bot[3] = { 20, 120, 240 };
    const char *name = ramp ? "blend-codes-ramp" : "blend-codes";
    int op, ti_ok = 0, own_ok = 0, own_n = 0, copies = 0, x, y;
    say("PM2TRI-CASE %s: 128 cells of 40 x 30 (16 a row), each over a horizontal gradient (28c878 to e63cb4), a source "
        "quad inset 4 (vertical: fafa1e to 1478f0, alpha c0) blended with Operation = the cell's number; BlendType %s",
        name, ramp ? "Ramp" : "RGB");
    if (!bg_copy && !(bg_copy = malloc((size_t)W * H * 2))) {
        check(name, 0, "no memory");
        return;
    }
    fresh();
    for (op = 0; op < 128; op++) {          /* (the backgrounds) */
        const float x0 = (float)(op % 16 * 40), y0 = (float)(op / 16 * 30);
        pm2_vertex v[4];
        int k;
        for (k = 0; k < 4; k++)
            v[k] = p3_v(x0 + (k & 1 ? 40 : 0), y0 + (k & 2 ? 30 : 0), 0, k & 1 ? 0xFFE63CB4u : 0xFF28C878u);
        (void)pm2_tri(&v[0], &v[1], &v[2]);
        (void)pm2_tri(&v[1], &v[3], &v[2]);
    }
    if (!p3_synced(name))
        return;
    for (y = 0; y < 240; y++)
        for (x = 0; x < W; x++)
            bg_copy[y * W + x] = *(volatile uint16_t *)(pm2.fb + (uint32_t)(y * W + x) * 2u);
    pm2_3d_blend_type = ramp;
    for (op = 0; op < 128; op++) {
        const float x0 = (float)(op % 16 * 40) + 4, y0 = (float)(op / 16 * 30) + 4;
        pm2_vertex v[4];
        int k;
        for (k = 0; k < 4; k++)
            v[k] = p3_v(x0 + (k & 1 ? 32 : 0), y0 + (k & 2 ? 22 : 0), 0, k & 2 ? 0xC01478F0u : 0xC0FAFA1Eu);
        pm2_3d_blend(1, (uint32_t)op);
        (void)pm2_tri(&v[0], &v[1], &v[2]);
        (void)pm2_tri(&v[1], &v[3], &v[2]);
    }
    pm2_3d_blend(0, 0);
    pm2_3d_blend_type = -1;
    if (!p3_synced(name))
        return;
    for (op = 0; op < 128; op++) {
        int bs = 0, bd = 0;
        long be, oe, n;
        blend_eval(op, op % 16 * 40, op / 16 * 30, top, bot, &bs, &bd, &be, &oe, &n);
        if (oe >= 0) {
            own_n++;
            own_ok += oe * 50 <= n;
        }
        if ((op == 84 || op == 16 || (ramp && op == 81)) && oe * 50 <= n)
            ti_ok++;
        /* (a code that writes the source, GLINT's ONE ZERO, said once at the end; the rest each a line) */
        if (bs == 1 && bd == 0 && be * 50 <= n && !(oe >= 0 && oe * 50 <= n && (op & 15) != 1))
            copies++;
        else
            say("PM2TRI-BLEND %s op %3d (source %2d, destination %d): %s; the best GLINT pair (%d, %d) %ld of %ld off",
                ramp ? "ramp" : "rgb", op, op & 15, op >> 4, oe < 0 ? "no GLINT meaning" : oe * 50 <= n ?
                "as GLINT means it" : "NOT as GLINT means it", bs, bd, be, n);
    }
    say("PM2TRI-BLEND %s: %d codes write the source unblended (GLINT's ONE, ZERO), not listed", ramp ? "ramp" : "rgb",
        copies);
    if (ramp)
        check(name, 1, "PreMult (81) %s under Ramp; %d of the 72 GLINT pairs as GLINT means them (with no "
              "destination alpha: DST_ALPHA reads as ONE)", ti_ok ? "as TI documents" : "NOT as TI documents",
              own_ok);
    else
        check(name, ti_ok == 2, "TI's Blend (84) and Format (16) %d of 2 as documented; %d of the 72 GLINT pairs as "
              "GLINT means them; %d codes write the source", ti_ok, own_ok, copies);
}

/* ---- blend-recipes: GL blend pairs the chip has no code for, built from the three it does (84 Blend, 16 Format, 81
   PreMult under Ramp: the second run). Each cell: a horizontal gradient under a vertical source quad drawn the
   recipe's way; its inner pixels against GL's own pair on the source as GL would have it (the destination's alpha
   1: 565). PM4's blending is planned on these (docs/permedia2.md, "Blending for PM4"). */
typedef struct {
    const char *name;
    int gl_src, gl_dst;                 /* GL's pair, in GLINT's numbering (pr_factor) */
    uint32_t op;                        /* AlphaBlendMode's Operation */
    int ramp;                           /* BlendType Ramp */
    int how;                            /* the source sent: 0 as is, 1 alpha 0, 2 premultiplied by alpha and alpha 0,
                                           3 black with alpha 1 - its grey (a grey source), 4 black, 5 as is, no
                                           blending, 6 black, no blending */
    int grey;                           /* a constant grey source (alpha is flat on this chip, so a modulate's 1 - L is
                                           one value a triangle; a texture's alpha varies it, tex-a8), 0 the gradient */
} recipe;

static const recipe recipes[] = {
    { "one-one (81, alpha 0)", PM2_BS_ONE, PM2_BD_ONE, PM2_BLEND_TI_PREMULT, 1, 1, 0 },
    { "src_alpha-one (81, premultiplied, alpha 0)", PM2_BS_SRC_ALPHA, PM2_BD_ONE, PM2_BLEND_TI_PREMULT, 1, 2, 0 },
    { "one-one_minus_src_alpha (81)", PM2_BS_ONE, PM2_BD_INV_SRC_ALPHA, PM2_BLEND_TI_PREMULT, 1, 0, 0 },
    { "src_alpha-one_minus_src_alpha (84)", PM2_BS_SRC_ALPHA, PM2_BD_INV_SRC_ALPHA, PM2_BLEND_TI_BLEND, 0, 0, 0 },
    { "zero-one_minus_src_alpha (84, black)", PM2_BS_ZERO, PM2_BD_INV_SRC_ALPHA, PM2_BLEND_TI_BLEND, 0, 4, 0 },
    { "dst_color-zero, grey (84, black, alpha 1 - L)", PM2_BS_DST_COLOR, PM2_BD_ZERO, PM2_BLEND_TI_BLEND, 0, 3, 200 },
    { "zero-src_color, grey (84, black, alpha 1 - L)", PM2_BS_ZERO, PM2_BD_SRC_COLOR, PM2_BLEND_TI_BLEND, 0, 3, 90 },
    { "zero-one (16)", PM2_BS_ZERO, PM2_BD_ONE, PM2_BLEND_TI_FORMAT, 0, 0, 0 },
    { "one-zero (no blending)", PM2_BS_ONE, PM2_BD_ZERO, 0, 0, 5, 0 },
    { "zero-zero (black, no blending)", PM2_BS_ZERO, PM2_BD_ZERO, 0, 0, 6, 0 },
};
#define NRECIPES ((int)(sizeof recipes / sizeof recipes[0]))

static uint32_t recipe_colour(const recipe *r, uint32_t argb)
{
    const unsigned a = argb >> 24, cr = (argb >> 16) & 255, cg = (argb >> 8) & 255, cb = argb & 255;
    switch (r->how) {
    case 1: return argb & 0xFFFFFFu;
    case 2: return (cr * a / 255) << 16 | (cg * a / 255) << 8 | cb * a / 255;
    case 3: return (255 - cr) << 24;
    case 4: case 6: return a << 24;
    default: return argb;
    }
}

static void blend_recipes_case(void)
{
    /* (the source gradients: colour, or grey for the modulates; alpha c0; the bright end over the bright background
       tests additive saturation) */
    static const double top[3] = { 250, 250, 30 }, bot[3] = { 20, 120, 240 };
    int k, x, y, ok_n = 0;
    say("PM2TRI-CASE blend-recipes: %d cells of 64 x 60, each a horizontal gradient (28c878 to e63cb4) under a source "
        "quad inset 8 (fafa1e to 1478f0, or grey e6 to 28, alpha c0) drawn the recipe's way", NRECIPES);
    if (!bg_copy && !(bg_copy = malloc((size_t)W * H * 2))) {
        check("blend-recipes", 0, "no memory");
        return;
    }
    fresh();
    for (k = 0; k < NRECIPES; k++) {
        const float x0 = (float)(k * 64), y0 = 0;
        pm2_vertex v[4];
        int i;
        for (i = 0; i < 4; i++)
            v[i] = p3_v(x0 + (i & 1 ? 64 : 0), y0 + (i & 2 ? 60 : 0), 0, i & 1 ? 0xFFE63CB4u : 0xFF28C878u);
        (void)pm2_tri(&v[0], &v[1], &v[2]);
        (void)pm2_tri(&v[1], &v[3], &v[2]);
    }
    if (!p3_synced("blend-recipes"))
        return;
    for (y = 0; y < 60; y++)
        for (x = 0; x < W; x++)
            bg_copy[y * W + x] = *(volatile uint16_t *)(pm2.fb + (uint32_t)(y * W + x) * 2u);
    for (k = 0; k < NRECIPES; k++) {
        const recipe *r = &recipes[k];
        const float x0 = (float)(k * 64) + 8, y0 = 8;
        pm2_vertex v[4];
        int i;
        for (i = 0; i < 4; i++) {
            const uint32_t gl = r->grey ? 0xC0000000u | (uint32_t)r->grey * 0x010101u
                                        : i & 2 ? 0xC01478F0u : 0xC0FAFA1Eu;
            v[i] = p3_v(x0 + (i & 1 ? 48 : 0), y0 + (i & 2 ? 44 : 0), 0, recipe_colour(r, gl));
        }
        pm2_3d_blend_type = r->ramp;
        pm2_3d_blend(r->op != 0, r->op);
        (void)pm2_tri(&v[0], &v[1], &v[2]);
        (void)pm2_tri(&v[1], &v[3], &v[2]);
    }
    pm2_3d_blend(0, 0);
    pm2_3d_blend_type = -1;
    if (!p3_synced("blend-recipes"))
        return;
    for (k = 0; k < NRECIPES; k++) {
        const recipe *r = &recipes[k];
        long bad = 0, n = 0;
        for (y = 10; y < 50; y++)
            for (x = k * 64 + 10; x < k * 64 + 54; x++) {
                const double f = (y + 0.5 - 8) / 44.0;
                double cs[4], cd[4], o[3];
                const uint16_t got = *(volatile uint16_t *)(pm2.fb + (uint32_t)(y * W + x) * 2u);
                uint16_t want;
                int c, dr, dg, db;
                for (c = 0; c < 3; c++)
                    cs[c] = r->grey ? r->grey : top[c] + (bot[c] - top[c]) * f;
                cs[3] = 192;
                pr_unpack(bg_copy[y * W + x], cd);
                cd[3] = 255;
                for (c = 0; c < 3; c++) {
                    o[c] = cs[c] * pr_factor(r->gl_src, 1, cs, cd, c) + cd[c] * pr_factor(r->gl_dst, 0, cs, cd, c);
                    if (o[c] > 255)
                        o[c] = 255;             /* (GL clamps) */
                }
                want = pr_pack(o[0], o[1], o[2]);
                dr = abs((got >> 11) - (want >> 11)), dg = abs(((got >> 5) & 63) - ((want >> 5) & 63));
                db = abs((got & 31) - (want & 31));
                bad += dr > 1 || dg > 2 || db > 1;
                n++;
            }
        say("PM2TRI-RECIPE %-48s %ld of %ld off (%s)", r->name, bad, n, bad * 50 <= n ? "as GL's pair" : "NOT GL's");
        ok_n += bad * 50 <= n;
    }
    check("blend-recipes", ok_n == NRECIPES, "%d of %d recipes give GL's pair (PM2TRI-RECIPE lines)", ok_n, NRECIPES);
}

/* A blend case by the vertices' alpha (under the alpha rule) */
static void blend_case(const char *name, uint32_t op)
{
    int i;
    say("PM2TRI-CASE %s: %d triangles, 3 in 4 blended with Operation %lu (source %lu, destination %lu), alpha by %d",
        name, ntri, (unsigned long)op, (unsigned long)(op & 15), (unsigned long)(op >> 4), pr.alpha_rule);
    for (i = 0; i < ntri; i++) {
        pm2_vertex a, b, c;
        if (i % 4 == 0)
            random_box();
        random_vertex(&a), random_vertex(&b), random_vertex(&c);
        a.argb = (a.argb & 0xFFFFFFu) | p3_rnd(256) << 24;
        b.argb = (b.argb & 0xFFFFFFu) | p3_rnd(256) << 24;
        c.argb = (c.argb & 0xFFFFFFu) | p3_rnd(256) << 24;
        pm2_3d_blend(i % 4 != 0, op);
        pr.blend = i % 4 != 0, pr.bsrc = (int)(op & 15), pr.bdst = (int)(op >> 4);
        p3_both(&a, &b, &c);
    }
    pm2_3d_blend(0, 0);
    pr.blend = 0;
    (void)p3_result(name, 0.01, 2);
}

/* ---- fog: the vertices' index, TI's direction (C = f Ci + (1 - f) Cfog) and the other */
static void fog_case(void)
{
    static pm2_vertex tv[60][3];
    pr_result r1, r2;
    const uint32_t fc = 0xC86432;
    int i, k;
    say("PM2TRI-CASE fog: %d triangles, the vertices' fog index 0..1, the fog colour c86432", ntri);
    for (i = 0; i < ntri && i < 60; i++) {
        random_box();
        for (k = 0; k < 3; k++)
            random_vertex(&tv[i][k]), tv[i][k].f = p3_rf(0, 1);
    }
    fresh();
    pm2_3d_fog(1, fc);
    for (i = 0; i < ntri && i < 60; i++)
        (void)pm2_tri(&tv[i][0], &tv[i][1], &tv[i][2]);
    pm2_3d_fog(0, 0);
    if (!p3_synced("fog"))
        return;
    for (k = 0; k < 2; k++) {
        pr_clear(0, 0xFFFF);
        pr.fog = 1, pr.fogc = fc;
        for (i = 0; i < ntri && i < 60; i++) {
            pr_vertex a, b, c;
            p3_to_ref(&tv[i][0], &a), p3_to_ref(&tv[i][1], &b), p3_to_ref(&tv[i][2], &c);
            if (k)
                a.f = 1 - a.f, b.f = 1 - b.f, c.f = 1 - c.f;
            pr_tri(&a, &b, &c);
        }
        pr_compare(pm2.fb, p3_pitch, 2, k ? &r2 : &r1);
    }
    pr.fog = 0;
    check("fog", r1.drawn > 0 && r1.colour + r1.cover <= 0.01 * r1.drawn, "TI's direction (f = 1 no fog): %ld drawn, "
          "%ld off; the other (f = 0 no fog): %ld off%s%s", r1.drawn, r1.colour + r1.cover, r2.colour + r2.cover,
          r1.first[0] ? "; first: " : "", r1.first);
}

/* ---- textures */
static uint32_t *tex_ref;               /* the map as ARGB8888 for the reference */
static uint8_t *tex_buf;                /* as the chip takes it */
static uint32_t lut[256];

static unsigned ch(unsigned lo) { return lo + p3_rnd(256 - lo); }

/* The map: random texels (each channel cmin..255; alpha random when alpha is set), packed for fmt */
static int make_map(pm2_texture *t, int cmin, int alpha)
{
    const int w = 1 << t->lw, h = 1 << t->lh, n = w * h;
    int i;
    free(tex_ref), free(tex_buf);
    tex_ref = malloc((size_t)n * 4), tex_buf = malloc((size_t)n * 4 + 4);
    if (!tex_ref || !tex_buf)
        return -1;
    memset(tex_buf, 0, (size_t)n * 4 + 4);
    if (t->fmt == PM2_TF_CI8 || t->fmt == PM2_TF_CI4) {
        const int entries = t->fmt == PM2_TF_CI8 ? 256 : 16;
        for (i = 0; i < entries; i++)
            if (!lut[i] || cmin >= 0)
                lut[i] = (alpha ? p3_rnd(256) : 255u) << 24 | ch((unsigned)(cmin < 0 ? 40 : cmin)) << 16
                         | ch((unsigned)(cmin < 0 ? 40 : cmin)) << 8 | ch((unsigned)(cmin < 0 ? 40 : cmin));
    }
    for (i = 0; i < n; i++) {
        unsigned r = ch((unsigned)cmin), g = ch((unsigned)cmin), b = ch((unsigned)cmin), a = alpha ? p3_rnd(256) : 255;
        uint32_t p;
        switch (t->fmt) {
        case PM2_TF_8888:
            p = a << 24 | r << 16 | g << 8 | b;
            memcpy(tex_buf + 4 * i, &p, 4);
            break;
        case PM2_TF_5551: {
            const uint16_t hh = (uint16_t)((a >= 128) << 15 | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3));
            r = (r >> 3) << 3 | r >> 5, g = (g >> 3) << 3 | g >> 5, b = (b >> 3) << 3 | b >> 5;
            a = a >= 128 ? 255 : 0;
            tex_buf[2 * i] = (uint8_t)hh, tex_buf[2 * i + 1] = (uint8_t)(hh >> 8);
            break;
        }
        case PM2_TF_4444: {
            const uint16_t hh = (uint16_t)((a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | (b >> 4));
            r = (r >> 4) * 17, g = (g >> 4) * 17, b = (b >> 4) * 17, a = (a >> 4) * 17;
            tex_buf[2 * i] = (uint8_t)hh, tex_buf[2 * i + 1] = (uint8_t)(hh >> 8);
            break;
        }
        case PM2_TF_565: {
            const uint16_t hh = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
            r = (r >> 3) << 3 | r >> 5, g = (g >> 2) << 2 | g >> 6, b = (b >> 3) << 3 | b >> 5, a = (unsigned)noalpha;
            tex_buf[2 * i] = (uint8_t)hh, tex_buf[2 * i + 1] = (uint8_t)(hh >> 8);
            break;
        }
        case PM2_TF_332:
            tex_buf[i] = (uint8_t)((r >> 5) << 5 | (g >> 5) << 2 | (b >> 6));
            r = (r >> 5) * 0x24 | (r >> 5) >> 1, g = (g >> 5) * 0x24 | (g >> 5) >> 1, b = (b >> 6) * 0x55;
            a = (unsigned)noalpha;
            break;
        case PM2_TF_CI8: {
            const unsigned k = p3_rnd(256);
            tex_buf[i] = (uint8_t)k;
            p = lut[k];
            a = p >> 24, r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
            break;
        }
        case PM2_TF_CI4: {
            const unsigned k = p3_rnd(16);
            tex_buf[i / 2] |= (uint8_t)(i & 1 ? k << 4 : k);
            p = lut[k];
            a = p >> 24, r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
            break;
        }
        default:
            return -1;
        }
        tex_ref[i] = (uint32_t)a << 24 | r << 16 | g << 8 | b;
    }
    if (t->lut)
        pm2_3d_lut(t->fmt == PM2_TF_CI4 ? t->lut_page << 4 : 0, lut, t->fmt == PM2_TF_CI4 ? 16 : 256);
    return pm2_tex_load(t, tex_buf);
}

/* Texture coordinates: a random rotation and scale of the screen (k texels of the map a pixel, kmin..kmax) and
   offset, with q from qmin to 1 */
static void map_coords(pm2_vertex *v, int lw, float kmin, float kmax, float qmin)
{
    const double th = p3_rf(0, 6.2832f), k = p3_rf(kmin, kmax) / (double)(1 << lw);
    const double s0 = p3_rf(-2, 2), t0 = p3_rf(-2, 2), cs = cos(th) * k, sn = sin(th) * k;
    int i;
    for (i = 0; i < 3; i++) {
        const double dx = v[i].x - bx, dy = v[i].y - by;
        v[i].u = (float)(s0 + dx * cs - dy * sn);
        v[i].v = (float)(t0 + dx * sn + dy * cs);
        v[i].q = qmin < 1 ? p3_rf(qmin, 1) : 1.0f;
    }
}

typedef struct {
    const char *name;
    int fmt, lw, lh, linear, persp, env, wrap, lut, alpha, blend, fog, chroma, chroma_reject;
    float kmin, kmax;
    double frac;
    int tol;
} tex_spec;

/* The case's triangles kept, so a failing case can be scored again under other texture conventions */
#define MAXREC 40
static pm2_vertex lay[MAXREC][3], texd[MAXREC][3];
static int nlay, ntex;

static long ref_replay(const pr_state *cs, int tol)
{
    pr_result r;
    int i;
    pr = *cs;
    pr.tex = 0, pr.blend = 0, pr.fog = 0, pr.chroma = 0;
    pr_clear(0, 0xFFFF);
    for (i = 0; i < nlay; i++) {
        pr_vertex a, b, c;
        p3_to_ref(&lay[i][0], &a), p3_to_ref(&lay[i][1], &b), p3_to_ref(&lay[i][2], &c);
        pr_tri(&a, &b, &c);
    }
    pr = *cs;
    for (i = 0; i < ntex; i++) {
        pr_vertex a, b, c;
        p3_to_ref(&texd[i][0], &a), p3_to_ref(&texd[i][1], &b), p3_to_ref(&texd[i][2], &c);
        pr_tri(&a, &b, &c);
    }
    pr_compare(pm2.fb, p3_pitch, tol, &r);
    return r.colour + r.cover;
}

/* PM2TRI-TEXALT: the failed case's screen against the reference sampling the texture at x and y + 0 or 0.5, with
   NEAREST's offset -0.5, 0 or +0.5 (or LINEAR's -0.5 or 0): the three closest */
static void tex_alternatives(const tex_spec *c)
{
    const pr_state keep = pr;
    long best[3] = { 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF }, now;
    int bv[3] = { 0, 0, 0 }, v, k;
    const int nv = c->linear ? 8 : 12;
    now = ref_replay(&keep, c->tol);
    for (v = 0; v < nv; v++) {
        pr_state t = keep;
        const double o = c->linear ? (v / 4 ? 0.0 : -0.5) : (v / 4 - 1) * 0.5;
        long e;
        t.tex_c[0] = (v & 1) ? 0.5 : 0, t.tex_c[1] = (v & 2) ? 0.5 : 0;
        if (c->linear)
            t.lin_off[0] = t.lin_off[1] = o;
        else
            t.near_off[0] = t.near_off[1] = o;
        e = ref_replay(&t, c->tol);
        for (k = 0; k < 3; k++)
            if (e < best[k]) {
                int j;
                for (j = 2; j > k; j--)
                    best[j] = best[j - 1], bv[j] = bv[j - 1];
                best[k] = e, bv[k] = v;
                break;
            }
    }
    pr = keep;
    say("PM2TRI-TEXALT %s: as scored %ld off; texture sampled at (x+cx, y+cy), %s offset o: best cx %.1f cy %.1f "
        "o %+.1f: %ld; %.1f %.1f %+.1f: %ld; %.1f %.1f %+.1f: %ld", c->name, now, c->linear ? "LINEAR" : "NEAREST",
        (bv[0] & 1) * 0.5, (bv[0] & 2) * 0.25, c->linear ? (bv[0] / 4 ? 0.0 : -0.5) : (bv[0] / 4 - 1) * 0.5,
        best[0], (bv[1] & 1) * 0.5, (bv[1] & 2) * 0.25, c->linear ? (bv[1] / 4 ? 0.0 : -0.5) : (bv[1] / 4 - 1) * 0.5,
        best[1], (bv[2] & 1) * 0.5, (bv[2] & 2) * 0.25, c->linear ? (bv[2] / 4 ? 0.0 : -0.5) : (bv[2] / 4 - 1) * 0.5,
        best[2]);
}

static void tex_case(const tex_spec *c)
{
    const int nt = ntri / 2 > 4 ? ntri / 2 : 4;
    const uint32_t key = 0xFFFF00FFu;           /* (chroma: magenta, alpha any) */
    pm2_texture t;
    int i, k;
    float kmin = c->kmin, kmax = c->kmax;
    if (!want(c->name))
        return;
    if (kover[1] > 0)
        kmin = kover[0], kmax = kover[1];
    fresh();
    memset(&t, 0, sizeof t);
    t.base = P3_TOFF, t.fmt = c->fmt, t.lw = c->lw, t.lh = c->lh, t.linear = c->linear, t.env = c->env;
    t.wrap_s = t.wrap_t = c->wrap, t.lut = c->lut;
    nlay = ntex = 0;
    if (c->blend) {                             /* (a Gouraud layer under the blended ones) */
        for (i = 0; i < nt; i++) {
            pm2_vertex g[3];
            random_box();
            random_vertex(&g[0]), random_vertex(&g[1]), random_vertex(&g[2]);
            p3_both(&g[0], &g[1], &g[2]);
            if (nlay < MAXREC)
                memcpy(lay[nlay++], g, sizeof g);
        }
    }
    if (c->lut >= 2)                            /* (L8: grey; A8: white with the index as alpha; I8: both) */
        for (i = 0; i < 256; i++)
            lut[i] = c->lut == 3 ? (uint32_t)i << 24 | (uint32_t)i * 0x010101u
                   : c->alpha ? (uint32_t)i << 24 | 0xFFFFFFu : 0xFF000000u | (uint32_t)i * 0x010101u;
    if (make_map(&t, c->lut >= 2 ? -1 : c->env == PM2_ENV_MODULATE ? 96 : 40, c->alpha && c->lut < 2) < 0) {
        check(c->name, 0, "the map couldn't be made or written");
        return;
    }
    if (c->lut >= 2) {                          /* (make_map kept the LUT: the indices' texels again) */
        for (i = 0; i < (1 << c->lw) * (1 << c->lh); i++)
            tex_ref[i] = lut[tex_buf[i]];
    }
    if (c->chroma & 4) {                        /* (bounds on alpha alone, alpha 80h-FFh passing: PM4's alpha test) */
        const uint32_t lo = (c->chroma & 3) == 1 ? 0x80000000u : 0, hi = (c->chroma & 3) == 1 ? 0xFFFFFFFFu : 0x7FFFFFFFu;
        pm2_3d_chroma(c->chroma & 3, lo, hi, 0);
        pr.chroma = c->chroma & 3, pr.chroma_reject = 0, pr.clo = lo, pr.chi = hi;
    } else if (c->chroma) {                     /* (one texel in three the key) */
        const int n = (1 << c->lw) * (1 << c->lh);
        for (i = 0; i < n; i++)
            if (p3_rnd(3) == 0) {
                tex_ref[i] = key;
                tex_buf[2 * i] = 0x1F, tex_buf[2 * i + 1] = 0xF8;
            } else if (((tex_ref[i] >> 16) & 255) >= 0xC0) {    /* (the others well outside the bounds) */
                const uint16_t hh = (uint16_t)(tex_buf[2 * i] | tex_buf[2 * i + 1] << 8) & 0x07FFu;
                tex_buf[2 * i] = (uint8_t)hh, tex_buf[2 * i + 1] = (uint8_t)(hh >> 8);
                tex_ref[i] &= 0xFF00FFFFu;
            }
        (void)pm2_tex_load(&t, tex_buf);
        pm2_3d_chroma(c->chroma, 0x00E000E0u, 0xFFFF20FFu, c->chroma_reject);
        pr.chroma = c->chroma, pr.chroma_reject = c->chroma_reject, pr.clo = 0x00E000E0u, pr.chi = 0xFFFF20FFu;
    }
    pm2_3d_texture(&t);
    pr.tex = 1, pr.env = c->env, pr.lw = c->lw, pr.lh = c->lh, pr.linear = c->linear, pr.texel = tex_ref;
    pr.wrap_s = pr.wrap_t = c->wrap, pr.persp = c->persp;
    if (c->blend) {
        pm2_3d_blend(1, PM2_BLEND_TI_BLEND);
        pr.blend = 1, pr.bsrc = PM2_BS_SRC_ALPHA, pr.bdst = PM2_BD_INV_SRC_ALPHA;
    }
    if (c->fog) {
        pm2_3d_fog(1, 0xC86432u);
        pr.fog = 1, pr.fogc = 0xC86432u;
    }
    say("PM2TRI-CASE %s: %d triangles, format %d, %d x %d, %s, %s, wrap %d, env %d%s%s%s%s, %.2f..%.2f texels a pixel",
        c->name, nt, c->fmt, 1 << c->lw, 1 << c->lh, c->linear ? "LINEAR" : "NEAREST", c->persp ? "perspective" :
        "affine", c->wrap, c->env, c->lut ? ", the LUT" : "", c->blend ? ", blended (84)" : "", c->fog ? ", fogged" : "",
        c->chroma & 4 ? ((c->chroma & 3) == 1 ? ", chroma: alpha 80h-FFh passes" : ", chroma: alpha 0-7Fh fails") :
        c->chroma ? (c->chroma == 1 ? ", chroma: keys pass" : c->chroma_reject ? ", chroma: keys untextured" :
        ", chroma: keys fail") : "", (double)kmin, (double)kmax);
    for (i = 0; i < nt; i++) {
        pm2_vertex v[3];
        random_box();
        for (k = 0; k < 3; k++) {
            random_vertex(&v[k]);
            if (c->env == PM2_ENV_MODULATE)
                v[k].argb = argb(p3_rf(128, 255), p3_rf(128, 255), p3_rf(128, 255), 255);
            if (c->fog)
                v[k].f = p3_rf(0, 1);
        }
        map_coords(v, c->lw, kmin, kmax, c->persp ? 0.25f : 1);
        p3_both(&v[0], &v[1], &v[2]);
        if (ntex < MAXREC)
            memcpy(texd[ntex++], v, sizeof v);
    }
    pm2_3d_texture(NULL);
    pm2_3d_blend(0, 0);
    pm2_3d_fog(0, 0);
    pm2_3d_chroma(0, 0, 0, 0);
    if (!p3_result(c->name, c->frac, c->tol) && !pm2_dead)
        tex_alternatives(c);
    pr_reset();
}

/* A layer at z 0.5 (ALWAYS, written), then triangles at random z tested by func and not written. lbu 1: Window's
   DisableLBUpdate set too, as the first runs' layer did whenever nothing was written (every test then passed on the
   card: TI's Window says the bit overrides the tests' results); the line says how many rejected pixels drew. */
static void zfunc_case(const char *name, int func, int lbu)
{
    pr_result r;
    int k;
    fresh();
    say("PM2TRI-CASE %s: a layer at z 0.5 (ALWAYS, written), then %d triangles at random z with test %d, not "
        "written%s", name, ntri / 2, func, lbu ? ", Window's DisableLBUpdate set (the first runs' rule)" : "");
    pm2_3d_depth(1, PM2_Z_ALWAYS, 1);
    pr.ztest = 1, pr.zfunc = PM2_Z_ALWAYS, pr.zwrite = 1;
    {
        pm2_vertex q[4];
        for (k = 0; k < 4; k++)
            q[k] = p3_v(k & 1 ? 620.0f : 20.0f, k & 2 ? 460.0f : 20.0f, 0.5f, 0xFF404040u);
        p3_both(&q[0], &q[1], &q[2]);
        p3_both(&q[1], &q[3], &q[2]);
    }
    pm2_3d_lb_update_off = lbu;
    pm2_3d_depth(1, func, 0);
    pr.zfunc = func, pr.zwrite = 0;
    for (k = 0; k < ntri / 2; k++) {
        pm2_vertex a, b, c;
        random_box();
        random_vertex(&a), random_vertex(&b), random_vertex(&c);
        if (func == PM2_Z_EQUAL)                /* (some at z 0.5 exactly, or EQUAL draws nothing) */
            a.z = b.z = c.z = 0.5f;
        p3_both(&a, &b, &c);
    }
    pm2_3d_depth(0, PM2_Z_ALWAYS, 0);
    pm2_3d_lb_update_off = 0;
    if (!lbu) {
        (void)p3_result(name, 0.005, 1);
        return;
    }
    if (!p3_synced(name))
        return;
    pr_compare(pm2.fb, p3_pitch, 1, &r);
    check(name, 1, "with DisableLBUpdate: %ld of %ld pixels unlike LESS's (the first runs' zfunc-less: 17082 of "
          "264000): %s", r.colour + r.cover, r.drawn, (r.colour + r.cover) * 50 > r.drawn ?
          "the bit overrides the depth test, as found" : "the test held: the cause lies elsewhere");
}

static const tex_spec tex_cases[] = {
    /* name             fmt          lw lh lin persp env               wrap               lut alpha blend fog chr rej
       kmin  kmax  frac  tol */
    { "tex-nearest",    PM2_TF_565,  8, 8, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.2f, 1.5f, 0.03, 1 },
    { "tex-linear",     PM2_TF_565,  8, 8, 1, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.2f, 1.5f, 0.02, 2 },
    { "tex-persp",      PM2_TF_565,  8, 8, 0, 1, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.2f, 1.0f, 0.03, 1 },
    { "tex-persp-linear", PM2_TF_565, 8, 8, 1, 1, PM2_ENV_COPY,    PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.2f, 1.0f, 0.02, 2 },
    { "tex-modulate",   PM2_TF_4444, 6, 6, 1, 0, PM2_ENV_MODULATE, PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.1f, 1.0f, 0.02, 2 },
    { "tex-decal",      PM2_TF_4444, 6, 6, 0, 0, PM2_ENV_DECAL,    PM2_WRAP_REPEAT, 0, 1, 0, 0, 0, 0, 0.2f, 1.0f, 0.03, 1 },
    { "tex-8888",       PM2_TF_8888, 5, 5, 0, 1, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.05f, 0.5f, 0.03, 1 },
    { "tex-5551",       PM2_TF_5551, 7, 7, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.2f, 1.0f, 0.03, 1 },
    { "tex-4444",       PM2_TF_4444, 7, 7, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.2f, 1.0f, 0.03, 1 },
    { "tex-565",        PM2_TF_565,  7, 7, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.2f, 1.0f, 0.03, 1 },
    { "tex-332",        PM2_TF_332,  7, 7, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.2f, 1.0f, 0.03, 1 },
    { "tex-ci8",        PM2_TF_CI8,  7, 7, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 1, 0, 0, 0, 0, 0, 0.2f, 1.0f, 0.03, 1 },
    { "tex-ci4",        PM2_TF_CI4,  7, 7, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 1, 0, 0, 0, 0, 0, 0.2f, 1.0f, 0.03, 1 },
    { "tex-l8",         PM2_TF_CI8,  7, 7, 1, 0, PM2_ENV_MODULATE, PM2_WRAP_REPEAT, 2, 0, 0, 0, 0, 0, 0.2f, 1.0f, 0.02, 2 },
    { "tex-a8",         PM2_TF_CI8,  7, 7, 0, 0, PM2_ENV_MODULATE, PM2_WRAP_REPEAT, 2, 1, 1, 0, 0, 0, 0.2f, 1.0f, 0.03, 2 },
    { "tex-i8",         PM2_TF_CI8,  7, 7, 0, 0, PM2_ENV_MODULATE, PM2_WRAP_REPEAT, 3, 1, 1, 0, 0, 0, 0.2f, 1.0f, 0.03, 2 },
    { "tex-mirror",     PM2_TF_565,  6, 6, 0, 0, PM2_ENV_COPY,     PM2_WRAP_MIRROR, 0, 0, 0, 0, 0, 0, 0.5f, 2.0f, 0.03, 1 },
    { "tex-clamp",      PM2_TF_565,  6, 6, 0, 0, PM2_ENV_COPY,     PM2_WRAP_CLAMP,  0, 0, 0, 0, 0, 0, 0.5f, 2.0f, 0.03, 1 },
    { "tex-nonsquare",  PM2_TF_565,  7, 4, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 0, 0, 0.2f, 1.0f, 0.03, 1 },
    { "tex-alpha",      PM2_TF_4444, 8, 8, 1, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 1, 1, 0, 0, 0, 0.2f, 1.0f, 0.02, 2 },
    { "tex-fog",        PM2_TF_565,  8, 8, 1, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 1, 0, 0, 0.2f, 1.0f, 0.02, 2 },
    { "chroma-pass",    PM2_TF_565,  6, 6, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 1, 0, 0.2f, 1.0f, 0.03, 1 },
    { "chroma-fail",    PM2_TF_565,  6, 6, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 2, 0, 0.2f, 1.0f, 0.03, 1 },
    { "chroma-texel",   PM2_TF_565,  6, 6, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 0, 0, 0, 2, 1, 0.2f, 1.0f, 0.03, 1 },
    /* (PM4's alpha test: the chroma test's bounds on the texel's alpha (TI: all four components, all 8 bits), the
       fragment rejected; LINEAR: the filtered texel tested; MODULATE: the texel's alpha, before the vertex's) */
    { "chroma-alpha",   PM2_TF_8888, 6, 6, 0, 0, PM2_ENV_COPY,     PM2_WRAP_REPEAT, 0, 1, 0, 0, 5, 0, 0.2f, 1.0f, 0.03, 1 },
    { "chroma-alpha-lin", PM2_TF_8888, 6, 6, 1, 0, PM2_ENV_COPY,   PM2_WRAP_REPEAT, 0, 1, 0, 0, 6, 0, 0.2f, 1.0f, 0.03, 2 },
    { "chroma-alpha-mod", PM2_TF_4444, 6, 6, 0, 0, PM2_ENV_MODULATE, PM2_WRAP_REPEAT, 0, 1, 0, 0, 5, 0, 0.2f, 1.0f, 0.03, 2 },
};

int main(int argc, char **argv)
{
    int i, st_given = 0;
    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "n=", 2)) ntri = atoi(argv[i] + 2);
        else if (!strncmp(argv[i], "only=", 5)) only = argv[i] + 5;
        else if (!strncmp(argv[i], "seed=", 5)) p3_rnd_seed = (uint32_t)atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "xyb=", 4)) pm2_3d_xy_bias = (float)atof(argv[i] + 4);
        else if (!strncmp(argv[i], "centre=", 7)) pr.centre = atof(argv[i] + 7), centre_given = 1;
        else if (!strncmp(argv[i], "alpha=", 6)) pr.alpha_rule = atoi(argv[i] + 6), alpha_given = 1;
        else if (!strcmp(argv[i], "round")) pr.round = 1;
        else if (!strncmp(argv[i], "noalpha=", 8)) noalpha = atoi(argv[i] + 8);
        else if (!strcmp(argv[i], "ci4high")) pm2_tex_ci4_high = 1;
        else if (!strcmp(argv[i], "packed")) pm2_3d_packed = 1;
        else if (!strcmp(argv[i], "nosub")) pm2_3d_subpixel = 0;
        else if (!strncmp(argv[i], "persp=", 6)) pm2_3d_persp = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "param=", 6)) pm2_3d_tex_param = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "st=", 3)) {
            pm2_3d_st_texels = !strncmp(argv[i] + 3, "texels", 6);
            pm2_3d_st_mul = strchr(argv[i], ',') ? (float)atof(strchr(argv[i], ',') + 1) : 1.0f;
            st_given = 1;
        } else if (!strncmp(argv[i], "k=", 2))
            sscanf(argv[i] + 2, "%f,%f", &kover[0], &kover[1]);
    }
    hx_init(1, argv, "pm2tri");                 /* (its own arguments only) */
    if (pm2u_start("PM2TRI") < 0)
        finish(1);
    {
        const double centre = pr.centre;
        const int rule = pr.alpha_rule, round = pr.round;
        if (pr_init(W, H) < 0) {
            check("memory", 0, "no room for the reference");
            pm2_unmap();
            finish(1);
        }
        if (centre_given)
            pr.centre = centre;
        pr.alpha_rule = rule, pr.round = round;
    }
    say("PM2TRI-ARGS n=%d seed=%lu xyb=%g centre=%s alpha=%s round=%d noalpha=%d ci4high=%d packed=%d subpixel=%d "
        "persp=%d param=%d st=%s", ntri, (unsigned long)p3_rnd_seed, (double)pm2_3d_xy_bias,
        centre_given ? (pr.centre ? "0.5" : "0") : "calibrate", alpha_given ? "given" : "alpha-rule", pr.round,
        noalpha, pm2_tex_ci4_high, pm2_3d_packed, pm2_3d_subpixel, pm2_3d_persp, pm2_3d_tex_param,
        st_given ? "given" : "uvscale");
    if (p3_mode(16) < 0) {
        pm2u_end(1);
        finish(1);
    }
    if (p3_uvscale(!st_given))
        p3_uv_to_ref();
    if (!centre_given && !pm2_dead)
        calibrate();
    if (!pm2_dead && want("random")) {
        fresh();
        random_case("random", 0.002);
    }
    if (!pm2_dead && want("mesh")) {
        static pm2_vertex g[7][9];
        int j, k;
        fresh();
        say("PM2TRI-CASE mesh: 8 x 6 quads, jittered");
        for (j = 0; j < 7; j++)
            for (k = 0; k < 9; k++)
                g[j][k] = p3_v(100 + k * 37.5f + (k && k < 8 ? p3_rf(-12, 12) : 0),
                               100 + j * 37.0f + (j && j < 6 ? p3_rf(-12, 12) : 0), 0,
                               argb(p3_rf(20, 255), p3_rf(20, 255), p3_rf(20, 255), 255));
        for (j = 0; j < 6; j++)
            for (k = 0; k < 8; k++) {
                p3_both(&g[j][k], &g[j][k + 1], &g[j + 1][k]);
                p3_both(&g[j][k + 1], &g[j + 1][k + 1], &g[j + 1][k]);
            }
        (void)p3_result("mesh", 0.002, 1);
    }
    for (i = 0; i < 2 && !pm2_dead; i++) {
        const char *name = i ? "flat-const" : "flat";
        if (!want(name))
            continue;
        fresh();
        pm2_3d_flat_const = i;
        pm2_3d_smooth(0);
        pr.flat = 1;
        random_case(name, 0.002);
        pm2_3d_smooth(1);
        pm2_3d_flat_const = 0;
    }
    if (!pm2_dead && want("zbuf")) {
        fresh();
        pm2_3d_depth(1, PM2_Z_LESS, 1);
        pr.ztest = 1, pr.zfunc = PM2_Z_LESS, pr.zwrite = 1;
        say("PM2TRI-CASE zbuf: %d triangles, LESS and written, six a box", ntri);
        for (i = 0; i < ntri; i++) {
            pm2_vertex a, b, c;
            if (i % 6 == 0)
                random_box();
            random_vertex(&a), random_vertex(&b), random_vertex(&c);
            p3_both(&a, &b, &c);
        }
        pm2_3d_depth(0, PM2_Z_ALWAYS, 0);
        (void)p3_result("zbuf", 0.005, 1);
    }
    for (i = 0; i < 8 && !pm2_dead; i++) {
        static const char *const fn[8] = { "never", "less", "equal", "lequal", "greater", "notequal", "gequal",
                                           "always" };
        char name[24];
        snprintf(name, sizeof name, "zfunc-%s", fn[i]);
        if (want(name))
            zfunc_case(name, i, 0);
    }
    if (!pm2_dead && want("zfunc-lbu"))         /* (the first run's Window rule, to show it was the cause) */
        zfunc_case("zfunc-lbu", PM2_Z_LESS, 1);
    if (!pm2_dead && (want("alpha-rule") || want("blend")))
        alpha_rule_case();
    if (!pm2_dead && want("blend")) {
        fresh();
        blend_case("blend", PM2_BLEND_TI_BLEND);
    }
    if (!pm2_dead && want("blend-codes"))
        blend_codes_case(0);
    if (!pm2_dead && want("blend-codes-ramp"))
        blend_codes_case(1);
    if (!pm2_dead && want("blend-recipes"))
        blend_recipes_case();
    if (!pm2_dead && want("fog"))
        fog_case();
    for (i = 0; i < (int)(sizeof tex_cases / sizeof tex_cases[0]) && !pm2_dead; i++)
        tex_case(&tex_cases[i]);
    say("PM2TRI-COUNT %lu triangles, %lu words through the FIFO", (unsigned long)pm2_3d_triangles,
        (unsigned long)pm2_3d_words);
    pm2_3d_end();
    pm2u_end(1);
    finish(0);
    return 0;
}
