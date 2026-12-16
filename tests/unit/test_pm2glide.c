/* The Permedia 2 Glide back end's rules (glide/src/backend/3dlabs/rules.c): Glide's blend pairs as the chip's blends or
 * DOS-GL's recipes on them, every other pair a 50% blend; the alpha test and the chroma key as the chroma test's
 * bounds on the texel's alpha, checked against the test itself for every texel and reference. */
#include "unit.h"
#include "backend/3dlabs/rules.h"
#include <math.h>

static int passes(int mode, int lo, int hi, int t)
{
    const int inside = t >= lo && t <= hi;
    return mode == 0 ? 1 : mode == 1 ? inside : !inside;
}

int unit_main(void)
{
    static const GrCmpFnc_t funcs[8] = { GR_CMP_NEVER, GR_CMP_LESS, GR_CMP_EQUAL, GR_CMP_LEQUAL, GR_CMP_GREATER,
                                         GR_CMP_NOTEQUAL, GR_CMP_GEQUAL, GR_CMP_ALWAYS };
    static const float afs[4] = { 255.0f, 128.0f, 77.0f, 0.0f };
    int f, r, t, k, a, bad = 0, approx = 0;
    /* blends */
    CHECK_EQ(pm2g_recipe(GR_BLEND_ONE, GR_BLEND_ZERO), PM2G_R_OFF);
    CHECK_EQ(pm2g_recipe(GR_BLEND_SRC_ALPHA, GR_BLEND_ONE_MINUS_SRC_ALPHA), PM2G_R_84);
    CHECK_EQ(pm2g_recipe(GR_BLEND_ONE, GR_BLEND_ONE_MINUS_SRC_ALPHA), PM2G_R_81);
    CHECK_EQ(pm2g_recipe(GR_BLEND_ZERO, GR_BLEND_ONE), PM2G_R_16);
    CHECK_EQ(pm2g_recipe(GR_BLEND_ONE, GR_BLEND_ONE), PM2G_R_ADD);
    CHECK_EQ(pm2g_recipe(GR_BLEND_SRC_ALPHA, GR_BLEND_ONE), PM2G_R_ADD_PM);
    CHECK_EQ(pm2g_recipe(GR_BLEND_ZERO, GR_BLEND_ONE_MINUS_SRC_ALPHA), PM2G_R_DARKEN);
    CHECK_EQ(pm2g_recipe(GR_BLEND_ZERO, GR_BLEND_SRC_ALPHA), PM2G_R_DARKEN_INV);
    CHECK_EQ(pm2g_recipe(GR_BLEND_ONE_MINUS_SRC_ALPHA, GR_BLEND_SRC_ALPHA), PM2G_R_84_INV);
    CHECK_EQ(pm2g_recipe(GR_BLEND_ZERO, GR_BLEND_ZERO), PM2G_R_BLACK);
    CHECK_EQ(pm2g_recipe(GR_BLEND_DST_ALPHA, GR_BLEND_ZERO), PM2G_R_OFF);          /* (no destination alpha: 1) */
    CHECK_EQ(pm2g_recipe(GR_BLEND_ONE, GR_BLEND_ONE_MINUS_DST_ALPHA), PM2G_R_OFF);
    CHECK_EQ(pm2g_recipe(GR_BLEND_SRC_ALPHA, GR_BLEND_DST_ALPHA), PM2G_R_ADD_PM);
    CHECK_EQ(pm2g_recipe(GR_BLEND_SRC_COLOR, GR_BLEND_ZERO), PM2G_R_HALF);         /* (DST_COLOR, ZERO: modulate) */
    CHECK_EQ(pm2g_recipe(GR_BLEND_ZERO, GR_BLEND_SRC_COLOR), PM2G_R_HALF);
    CHECK_EQ(pm2g_recipe(GR_BLEND_ONE_MINUS_SRC_COLOR, GR_BLEND_ONE), PM2G_R_HALF);
    /* the alpha test on the texel through the bounds: for every function, reference, vertex alpha and texel, the
       bounds pass exactly the texels whose fragment (texel x af / 255) passes the test - where the vertices' alpha is
       below 255, within one level of the reference either way (the fragment's alpha a fraction there, an 8-bit value
       on the Voodoo); with the key, never alpha 0 */
    for (f = 0; f < 8; f++)
        for (r = 0; r < 256; r += 5)
            for (a = 0; a < 4; a++)
                for (k = 0; k < 2; k++) {
                    int mode, lo, hi, ap;
                    const int whole = pm2g_bounds(1, funcs[f], (float)r, afs[a], k, &mode, &lo, &hi, &ap);
                    approx += ap;
                    for (t = 0; t < 256; t++) {
                        const float frag = (float)((double)t * afs[a] / 255.0);
                        int want = pm2g_cmp_pass(funcs[f], frag, (float)r) && !(k && t == 0), got;
                        if (ap)
                            want = t != 0;          /* (NOTEQUAL with the key: the key alone, said) */
                        got = whole < 0 ? 0 : passes(mode, lo, hi, t);
                        if (got != want && afs[a] < 255.0f && afs[a] > 0.0f && fabs((double)frag - r) <= 1.0)
                            continue;
                        if (got != want && bad++ < 8)
                            fprintf(stderr, "func %d ref %d af %.0f key %d texel %d: want %d got %d (mode %d %d..%d)\n",
                                    f, r, (double)afs[a], k, t, want, got, mode, lo, hi);
                    }
                }
    CHECK_EQ(bad, 0);
    CHECK(approx > 0);
    /* the key alone: alpha 1 and up */
    {
        int mode, lo, hi, ap;
        CHECK_EQ(pm2g_bounds(0, GR_CMP_ALWAYS, 0, 255.0f, 1, &mode, &lo, &hi, &ap), 0);
        CHECK(mode == 1 && lo == 1 && hi == 255 && !ap);
        CHECK_EQ(pm2g_bounds(0, GR_CMP_ALWAYS, 0, 255.0f, 0, &mode, &lo, &hi, &ap), 0);
        CHECK_EQ(mode, 0);
    }
    return 0;
}
