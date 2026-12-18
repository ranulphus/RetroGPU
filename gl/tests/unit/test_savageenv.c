/* test_savageenv.c - the Savage4 back end's texture environments (src/backend/savage/backend.c): both stages' words
 * (stages: TexBlendCtrl and TexCtrl's combiner bits, Mesa's two-stage GL_BLEND, the scales on the final result, the
 * one constant colour) for GL 1.3's environments by the texture's family (the alpha and intensity textures' GL_ADD
 * and GL_BLEND among them) and GL_COMBINE_ARB's functions; what is drawn approximately (the DGL-WARN lines' reasons,
 * each its own warn_once key apart from the back end's others); and GL_DGL_texture_env_exact's answers (the
 * env_exact hook), the same decision. The words GLQuake's and t21's cases drew on bench E stay as they were. The
 * fields are docs/savage.md's SCOMB measurements; the new words (the families', the intensity alpha's lerp) are not
 * yet seen on the card. Linked with --gc-sections: only what the environments' code reaches is stubbed. */
#include "unit.h"
#include "../../src/backend/savage/backend.c"

dgl_gl_state dgl_gl;
static dgl_texenv envs[2];
static dgl_texture texs[2];
static int bound[2];
static int warns;

const dgl_texenv *dgl_tex_env(int unit) { return &envs[unit]; }
dgl_texture *dgl_unit_texture(int unit) { return bound[unit] ? &texs[unit] : NULL; }
void dgl_logf(const char *fmt, ...) { (void)fmt; warns++; }

static void env_reset(dgl_texenv *e)
{
    memset(e, 0, sizeof *e);
    e->mode = GL_MODULATE;
    e->combine_rgb = e->combine_alpha = GL_MODULATE;
    e->src_rgb[0] = e->src_alpha[0] = GL_TEXTURE;
    e->src_rgb[1] = e->src_alpha[1] = GL_PREVIOUS_ARB;
    e->src_rgb[2] = e->src_alpha[2] = GL_CONSTANT_ARB;
    e->op_rgb[0] = e->op_rgb[1] = GL_SRC_COLOR;
    e->op_rgb[2] = GL_SRC_ALPHA;
    e->op_alpha[0] = e->op_alpha[1] = e->op_alpha[2] = GL_SRC_ALPHA;
    e->rgb_scale = e->alpha_scale = 1.0f;
}

static void units(int on0, int on1, int ifc0, int ifc1)
{
    dgl_gl.texture_2d = bound[0] = on0;
    dgl_gl.texture_2d1 = bound[1] = on1;
    texs[0].level[0].ifc = ifc0, texs[1].level[0].ifc = ifc1;
}

#define MOD_ (TB_A1(S1_TEX) | TB_MOD2(0) | TB_AA1(S1_TEX) | TB_AMOD2(0))

/* The words as the back end drew them on bench E (conformance 49 of 49 at 16 and 32 bits) */
static void unchanged(void)
{
    sstages s;
    env_reset(&envs[0]), env_reset(&envs[1]);
    /* MODULATE alone */
    stages(1, 0, &envs[0], &envs[1], FAM_RGBA, FAM_RGBA, &s);
    CHECK(s.tb0 == (MOD_ | TB_A2(S2_DIFF) | TB_AA2(S2_DIFF)) && s.tc0 == 0 && s.tb1 == SAVAGE_TBC_NOTEXMAP1);
    CHECK(!s.why0 && !s.why1 && !s.blend_two);
    /* GLQuake's -mtex: REPLACE, then GL_BLEND (black) on unit 1 */
    envs[0].mode = GL_REPLACE, envs[1].mode = GL_BLEND;
    stages(1, 1, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(s.tb0 == (TB_A1(S1_TEX) | TB_MOD2(2) | TB_AA1(S1_DIFF) | TB_AMOD2(2)));
    CHECK(s.tb1 == (MOD_ | TB_A2(S2_PREV) | TB_AA2(S2_PREV)) && s.tc1 == TC_A1INV && !s.why1);
    /* GL_BLEND on unit 0 alone: Mesa's two stages, the colour's constant */
    envs[0].mode = GL_BLEND, envs[0].color[0] = 0.5f;
    stages(1, 0, &envs[0], &envs[1], FAM_RGBA, FAM_RGBA, &s);
    CHECK(s.blend_two && !s.why0);
    CHECK(s.tb0 == (MOD_ | TB_A2(S2_DIFF) | TB_AA2(S2_DIFF)) && s.tc0 == TC_A1INV);
    CHECK(s.tb1 == (TB_A1(S1_CONST) | TB_MOD2(3) | TB_A2(S2_PREV) | TB_ADD_A2 | TB_AA1(S1_PREV) | TB_AMOD2(2)));
    CHECK(s.colour == 0x00800000u);     /* (ub's rounding: 0.5 -> 128) */
    /* Xash3D's overbright lightmaps: unit 1's MODULATE x2 on the final colour */
    env_reset(&envs[0]), env_reset(&envs[1]);
    envs[1].mode = GL_COMBINE_ARB, envs[1].rgb_scale = 2;
    envs[1].src_rgb[0] = GL_PREVIOUS_ARB, envs[1].src_rgb[1] = GL_TEXTURE;
    stages(1, 1, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK((s.tb0 >> 30) == 1 && (s.tb1 >> 30) == 0 && !s.why0 && !s.why1);
}

static void families(void)
{
    sstages s;
    env_reset(&envs[0]), env_reset(&envs[1]);
    /* GL_ADD: an alpha texture's colour the fragment's, its alpha the product; an intensity texture's alpha the sum */
    envs[0].mode = GL_ADD;
    stages(1, 0, &envs[0], &envs[1], FAM_ALPHA, FAM_RGBA, &s);
    CHECK((s.tb0 & 0xFFFFu) == (TB_A1(S1_DIFF) | TB_MOD2(2)) && !(s.tb0 & TB_ADD_A2));
    CHECK((s.tb0 & 0x3FF0000u) == (TB_AA1(S1_TEX) | TB_AA2(S2_DIFF) | TB_AMOD2(0)));
    stages(1, 0, &envs[0], &envs[1], FAM_INTENSITY, FAM_RGBA, &s);
    CHECK((s.tb0 & 0xFFFFu) == (TB_A1(S1_TEX) | TB_MOD2(2) | TB_A2(S2_DIFF) | TB_ADD_A2));
    CHECK((s.tb0 & 0x3FF0000u) == (TB_AA1(S1_TEX) | TB_AMOD2(2) | TB_AA2(S2_DIFF) | TB_AADD_A2));
    stages(1, 0, &envs[0], &envs[1], FAM_RGBA, FAM_RGBA, &s);       /* (as it was) */
    CHECK(s.tb0 == (TB_A1(S1_TEX) | TB_MOD2(2) | TB_A2(S2_DIFF) | TB_ADD_A2 | TB_AA1(S1_TEX) | TB_AA2(S2_DIFF) |
                    TB_AMOD2(0)));
    /* GL_BLEND of an alpha texture: C = Cf, A = Af At, one stage, any colour, the constant unread */
    envs[0].mode = GL_BLEND, envs[0].color[1] = 1.0f;
    stages(1, 0, &envs[0], &envs[1], FAM_ALPHA, FAM_RGBA, &s);
    CHECK(!s.blend_two && !s.why0 && !uses_const(&envs[0], FAM_ALPHA));
    CHECK(s.tb0 == (MOD_ | TB_A2(S2_DIFF) | TB_AA2(S2_DIFF)));
    /* ... of an intensity texture: the alpha Af (1 - It) + Ac It by stage 0's lerp (the texel's alpha) */
    envs[0].color[3] = 0.25f;
    stages(1, 0, &envs[0], &envs[1], FAM_INTENSITY, FAM_RGBA, &s);
    CHECK(s.blend_two && !s.why0);
    CHECK((s.tb0 & 0x3FF0000u) == (TB_AA1(S1_CONST) | TB_AA2(S2_DIFF) | TB_ABLEND | TB_AADD_A2));
    CHECK((s.tc0 & (3u << 28)) == TC_ABLENDSEL(0) && (s.tc0 & TC_A1INV));
    /* ... on unit 1: the colour exact only black; the intensity alpha the lerp of the previous */
    env_reset(&envs[0]);
    envs[1].mode = GL_BLEND;
    envs[1].color[0] = envs[1].color[1] = envs[1].color[2] = 0, envs[1].color[3] = 0.5f;
    stages(1, 1, &envs[0], &envs[1], FAM_RGB, FAM_INTENSITY, &s);
    CHECK(!s.why1 && (s.tb1 & 0x3FF0000u) == (TB_AA1(S1_CONST) | TB_AA2(S2_PREV) | TB_ABLEND | TB_AADD_A2));
    envs[1].color[0] = 0.5f;
    stages(1, 1, &envs[0], &envs[1], FAM_RGB, FAM_INTENSITY, &s);
    CHECK(s.why1 == SX_BLEND_COLOUR);
}

static void combines(void)
{
    sstages s;
    env_reset(&envs[0]), env_reset(&envs[1]);
    envs[0].mode = GL_COMBINE_ARB;
    /* INTERPOLATE by an alpha (the stage's lerp, its alpha select): exact; by a colour: by its alpha */
    envs[0].combine_rgb = GL_INTERPOLATE_ARB;
    envs[0].src_rgb[2] = GL_PRIMARY_COLOR_ARB, envs[0].op_rgb[2] = GL_SRC_ALPHA;
    stages(1, 0, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(!s.why0 && (s.tb0 & TB_BLEND) && (s.tc0 & (3u << 22)) == TC_CBLENDSEL(1));
    envs[0].op_rgb[2] = GL_ONE_MINUS_SRC_ALPHA;
    stages(1, 0, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(!s.why0 && (s.tb0 & TB_INVALPHA));
    envs[0].op_rgb[2] = GL_SRC_COLOR;
    stages(1, 0, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(s.why0 == SX_INTERP_COLOUR);
    /* the alpha's: INTERPOLATE by one less an alpha, ADD_SIGNED */
    envs[0].combine_rgb = GL_MODULATE;
    envs[0].combine_alpha = GL_INTERPOLATE_ARB, envs[0].op_alpha[2] = GL_ONE_MINUS_SRC_ALPHA;
    stages(1, 0, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(s.why0 == SX_INTERP_AINV);
    envs[0].combine_alpha = GL_ADD_SIGNED_ARB;
    stages(1, 0, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(s.why0 == SX_SIGNED_A);
    /* the colour's ADD_SIGNED and SUBTRACT: exact */
    envs[0].combine_alpha = GL_MODULATE, envs[0].combine_rgb = GL_ADD_SIGNED_ARB;
    stages(1, 0, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(!s.why0 && (s.tb0 & TB_BIAS));
    envs[0].combine_rgb = GL_SUBTRACT_ARB;
    stages(1, 0, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(!s.why0 && (s.tb0 & TB_SUB));
    /* a scale on unit 0 under unit 1 (combine or not there): the final result's, said */
    envs[0].combine_rgb = GL_MODULATE, envs[0].rgb_scale = 2;
    stages(1, 0, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(!s.why0 && (s.tb0 >> 30) == 1);
    stages(1, 1, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(s.why0 == SX_SCALE0);
    /* one constant: unit 0's; unit 1's lost where they differ */
    env_reset(&envs[0]), env_reset(&envs[1]);
    envs[0].mode = envs[1].mode = GL_COMBINE_ARB;
    envs[0].src_rgb[1] = envs[1].src_rgb[1] = GL_CONSTANT_ARB;
    envs[0].color[0] = 1, envs[1].color[0] = 1;
    stages(1, 1, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(!s.why1 && s.colour == 0x00FF0000u);
    envs[1].color[0] = 0, envs[1].color[2] = 1;
    stages(1, 1, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);
    CHECK(s.why1 == SX_CONST2 && s.colour == 0x00FF0000u);
    stages(0, 1, &envs[0], &envs[1], FAM_RGB, FAM_RGB, &s);        /* (unit 0 untextured: unit 1's) */
    CHECK(!s.why1 && s.colour == 0x000000FFu);
}

/* The hook: stages' reasons for the unit as validate would place it */
static void hook(void)
{
    env_reset(&envs[0]), env_reset(&envs[1]);
    units(1, 1, DGL_IF_RGBA, DGL_IF_RGB);
    CHECK(env_exact(0) == 1 && env_exact(1) == 1);
    envs[0].mode = GL_COMBINE_ARB, envs[0].rgb_scale = 4;
    CHECK(env_exact(0) == 0 && env_exact(1) == 1);
    units(1, 0, DGL_IF_RGBA, DGL_IF_RGB);
    CHECK(env_exact(0) == 1);
    /* GL_BLEND with a colour: unit 0 alone exact (two stages), with unit 1 drawn not; unit 1 alone (hardware unit 0)
     * exact */
    env_reset(&envs[0]);
    envs[0].mode = GL_BLEND, envs[0].color[0] = 1;
    CHECK(env_exact(0) == 1);
    units(1, 1, DGL_IF_RGB, DGL_IF_RGB);
    CHECK(env_exact(0) == 0);
    env_reset(&envs[0]), env_reset(&envs[1]);
    envs[1].mode = GL_BLEND, envs[1].color[0] = 1;
    CHECK(env_exact(1) == 0);
    units(0, 1, DGL_IF_RGB, DGL_IF_RGB);
    CHECK(env_exact(1) == 1);
    units(0, 0, DGL_IF_RGB, DGL_IF_RGB);        /* (asked of a unit off, no texture: as if on, RGBA) */
    CHECK(env_exact(1) == 1);
    /* the hook and stages agree over the classic modes and families on both units */
    {
        static const GLenum modes[] = { GL_MODULATE, GL_REPLACE, GL_DECAL, GL_ADD, GL_BLEND };
        static const int ifcs[] = { DGL_IF_RGBA, DGL_IF_RGB, DGL_IF_ALPHA, DGL_IF_INTENSITY };
        sstages s;
        int m, i, j;
        for (m = 0; m < 5; m++)
            for (i = 0; i < 4; i++)
                for (j = 0; j < 4; j++) {
                    env_reset(&envs[0]), env_reset(&envs[1]);
                    envs[0].mode = modes[m], envs[1].mode = modes[(m + j) % 5];
                    envs[0].color[0] = envs[1].color[1] = 0.5f;
                    units(1, 1, ifcs[i], ifcs[j]);
                    stages(1, 1, &envs[0], &envs[1], family_of(&texs[0]), family_of(&texs[1]), &s);
                    CHECK(env_exact(0) == !s.why0 && env_exact(1) == !s.why1);
                }
    }
    /* Fifth Wheel's ground (conformance t87): an RGBA atlas by GL_MODULATE on unit 0, an RGB grain on unit 1 by
     * COMBINE MODULATE(TEXTURE, PREVIOUS) x2 (GL's combine defaults but the scale), the alpha MODULATE: exact */
    units(1, 1, DGL_IF_RGBA, DGL_IF_RGB);
    env_reset(&envs[0]), env_reset(&envs[1]);
    envs[1].mode = GL_COMBINE_ARB, envs[1].rgb_scale = 2;
    CHECK(env_exact(0) == 1 && env_exact(1) == 1);
}

static void warnings(void)
{
    int i, before = warns;
    env_warn(SX_SCALE0, SX_EXACT);
    env_warn(SX_SCALE0, SX_CONST2);
    CHECK(warns == before + 2);
    for (i = 1; i < SX_N; i++)
        CHECK(sx_why[i] != NULL && W_ENV + i < (int)(sizeof warned / sizeof warned[0]));
    CHECK(W_ENV > 12);                  /* (the back end's other keys 0-12: the 16-bit stencil's 5 not shared) */
}

void unit_run(void)
{
    unchanged();
    families();
    combines();
    hook();
    warnings();
}
