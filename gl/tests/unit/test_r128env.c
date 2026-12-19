/* test_r128env.c - the Rage 128 back end's texture environments (src/backend/rage/backend.c): the combine words
 * env_words makes for a table of environments (GL 1.3's by the texture's family, GL_COMBINE_ARB's functions), the
 * operands it puts on the chip's input and factor, what it says it draws approximately (the DGL-WARN lines'
 * reasons), and GL_DGL_texture_env_exact's answers (the env_exact hook), which must be the same decision: exact
 * exactly where no reason is given, with the one constant colour both units share. The words against the fields'
 * values (regs_r128.h, Mesa's r128_reg.h); what the chip draws with them is silicon's (docs/rage.md). Linked with
 * --gc-sections: only what the environments' code reaches is stubbed. */
#include "unit.h"
#include "../../src/backend/rage/backend.c"

/* ---- What the environments' code reaches ------------------------------------------------------------------------ */
dgl_gl_state dgl_gl;
r128_chip r128;
static dgl_texenv envs[2];
static dgl_texture texs[2];
static int bound[2];                    /* a texture bound (complete) to the unit */
static int warns;

const dgl_texenv *dgl_tex_env(int unit) { return &envs[unit]; }
dgl_texture *dgl_unit_texture(int unit) { return bound[unit] ? &texs[unit] : NULL; }
void dgl_logf(const char *fmt, ...) { (void)fmt; warns++; }

/* ---- Helpers ---------------------------------------------------------------------------------------------------- */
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

/* unit u's environment as GL_COMBINE_ARB: colour fn(s0 o0, s1 o1, s2 o2) x scale, alpha REPLACE(PREVIOUS) */
static void combine(int u, GLenum fn, GLenum s0, GLenum o0, GLenum s1, GLenum o1, GLenum s2, GLenum o2, float scale)
{
    dgl_texenv *e = &envs[u];
    env_reset(e);
    e->mode = GL_COMBINE_ARB;
    e->combine_rgb = fn;
    e->src_rgb[0] = s0, e->op_rgb[0] = o0;
    e->src_rgb[1] = s1, e->op_rgb[1] = o1;
    e->src_rgb[2] = s2, e->op_rgb[2] = o2;
    e->rgb_scale = scale;
    e->combine_alpha = GL_REPLACE;
    e->src_alpha[0] = GL_PREVIOUS_ARB;
}

static void units(int on0, int on1, int ifc0, int ifc1)
{
    dgl_gl.texture_2d = bound[0] = on0;
    dgl_gl.texture_2d1 = bound[1] = on1;
    texs[0].level[0].ifc = ifc0, texs[1].level[0].ifc = ifc1;
}

#define FN(w)    (((w) & 15u) | ((w) & R128_COMB_FCN_MSB ? 16u : 0u))
#define CFAC(w)  (((w) >> R128_COLOR_FACTOR_SHIFT) & 15u)
#define CIN(w)   (((w) >> R128_INPUT_FACTOR_SHIFT) & 15u)
#define AFN(w)   (((w) >> R128_COMB_ALPHA_SHIFT) & 15u)
#define AFAC(w)  (((w) >> R128_ALPHA_FACTOR_SHIFT) & 15u)
#define AIN(w)   (((w) >> R128_INP_FACTOR_A_SHIFT) & 7u)

/* unit u's words on the chip's unit hw; why and k */
static uint32_t words(int hw, int u, int family, int *why, int *k)
{
    return env_words(hw, &envs[u], family, why, k);
}

/* ---- The cases ---------------------------------------------------------------------------------------------------- */
static void classic(void)
{
    static const GLenum modes[] = { GL_MODULATE, GL_REPLACE, GL_DECAL, GL_ADD, GL_BLEND };
    int m, f, why, k;
    uint32_t w;
    r128.device_id = 0x5046;            /* (the P3's Rage 128 Pro PF) */
    for (m = 0; m < 5; m++)
        for (f = FAM_RGBA; f <= FAM_INTENSITY; f++) {
            env_reset(&envs[0]);
            envs[0].mode = modes[m];
            w = words(0, 0, f, &why, &k);
            /* (every family exact but GL_BLEND's intensity alpha) */
            CHECK(why == (modes[m] == GL_BLEND && f == FAM_INTENSITY ? RX_BLEND_I : RX_EXACT));
            CHECK(k == (modes[m] == GL_BLEND && f != FAM_ALPHA));
            CHECK(CIN(w) == IN_VERT && AIN(w) == IA_VERT);     /* (unit 0's input: the vertex's) */
            w = words(1, 0, f, &why, &k);
            CHECK(CIN(w) == IN_PREV && AIN(w) == IA_PREV);     /* (unit 1's: the first unit's) */
        }
    /* GL 1.3's table, as Mesa's driver has it */
    env_reset(&envs[0]);
    envs[0].mode = GL_ADD;
    w = words(0, 0, FAM_ALPHA, &why, &k);
    CHECK(FN(w) == R128_COMB_COPY_INP && AFN(w) == R128_COMB_MODULATE);    /* C = Cf, A = Af At */
    w = words(0, 0, FAM_INTENSITY, &why, &k);
    CHECK(FN(w) == R128_COMB_ADD && AFN(w) == R128_COMB_ADD);              /* C = Cf + It, A = Af + It */
    w = words(0, 0, FAM_RGB, &why, &k);
    CHECK(FN(w) == R128_COMB_ADD && AFN(w) == R128_COMB_COPY_INP);         /* A = Af */
    envs[0].mode = GL_BLEND;
    w = words(0, 0, FAM_RGBA, &why, &k);
    CHECK(FN(w) == F_BLEND_TEXCOLOUR && CFAC(w) == CF_CONST && why == RX_EXACT);
    r128.device_id = 0x5245;            /* (a Rage 128 GL: no blend by the texel's colour) */
    w = words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_NOTPRO);
    w = words(0, 0, FAM_ALPHA, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_COPY_INP && k == 0);      /* (C = Cf, A = Af At: no blend) */
    r128.device_id = 0x5446;            /* (a Pro Ultra) */
    w = words(0, 0, FAM_RGB, &why, &k);
    CHECK(why == RX_EXACT);
    r128.device_id = 0x5046;
}

static void combines(void)
{
    int why, k;
    uint32_t w;
    /* MODULATE(TEXTURE, PRIMARY_COLOR's alpha): the vertex's alpha as the input (unit 0) */
    combine(0, GL_MODULATE, GL_TEXTURE, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB, GL_SRC_ALPHA, GL_CONSTANT_ARB, GL_SRC_ALPHA, 1);
    w = words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_MODULATE && CFAC(w) == CF_TEX && CIN(w) == IN_VERTA && !k);
    CHECK(AFN(w) == R128_COMB_COPY_INP && AIN(w) == IA_VERT);             /* (alpha REPLACE(PREVIOUS): the vertex's) */
    /* ... either order, x2 and x4 */
    combine(0, GL_MODULATE, GL_PRIMARY_COLOR_ARB, GL_SRC_ALPHA, GL_TEXTURE, GL_ONE_MINUS_SRC_COLOR, 0, GL_SRC_ALPHA, 2);
    w = words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_MODULATE2X && CFAC(w) == CF_NTEX && CIN(w) == IN_VERTA);
    envs[0].rgb_scale = 4;
    w = words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_MODULATE4X);
    /* the constant: as the factor, as the input */
    combine(0, GL_MODULATE, GL_PRIMARY_COLOR_ARB, GL_SRC_COLOR, GL_CONSTANT_ARB, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    w = words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_EXACT && CFAC(w) == CF_CONST && CIN(w) == IN_VERT && k);
    combine(1, GL_ADD, GL_TEXTURE, GL_SRC_ALPHA, GL_CONSTANT_ARB, GL_SRC_ALPHA, 0, GL_SRC_ALPHA, 1);
    w = words(1, 1, FAM_RGBA, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_ADD && CFAC(w) == CF_TEXA && CIN(w) == IN_CONSTA && k);
    combine(0, GL_REPLACE, GL_CONSTANT_ARB, GL_SRC_COLOR, 0, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    w = words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_COPY_INP && CIN(w) == IN_CONST && k);
    /* REPLACE(PREVIOUS) on unit 1; ADD(PREVIOUS, TEXTURE) (t25) */
    combine(1, GL_REPLACE, GL_PREVIOUS_ARB, GL_SRC_COLOR, 0, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    w = words(1, 1, FAM_RGB, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_COPY_INP && CIN(w) == IN_PREV);
    combine(1, GL_ADD, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_TEXTURE, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    w = words(1, 1, FAM_RGB, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_ADD && CFAC(w) == CF_TEX && CIN(w) == IN_PREV);
    /* ADD_SIGNED: x1, x2 exact, x4 at 2; ADD at 2: the scale dropped */
    combine(1, GL_ADD_SIGNED_ARB, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_TEXTURE, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 2);
    w = words(1, 1, FAM_RGB, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_ADD_SIGNED2X);
    envs[1].rgb_scale = 4;
    w = words(1, 1, FAM_RGB, &why, &k);
    CHECK(why == RX_SCALE && FN(w) == R128_COMB_ADD_SIGNED2X);
    combine(1, GL_ADD, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_TEXTURE, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 2);
    w = words(1, 1, FAM_RGB, &why, &k);
    CHECK(why == RX_SCALE && FN(w) == R128_COMB_ADD);
    /* the alpha's ADD_SIGNED x2 (its own function, 14), and its SUBTRACT */
    combine(0, GL_MODULATE, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    envs[0].combine_alpha = GL_ADD_SIGNED_ARB, envs[0].src_alpha[0] = GL_TEXTURE, envs[0].src_alpha[1] = GL_PREVIOUS_ARB;
    envs[0].alpha_scale = 2;
    w = words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_EXACT && AFN(w) == R128_COMB_ADD_SIGNED2X && AFAC(w) == AF_TEXA && AIN(w) == IA_VERT);
    envs[0].combine_alpha = GL_SUBTRACT_ARB;
    w = words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_ALPHA_FN);
    /* INTERPOLATE: by the texel's alpha (DECAL's), by the vertex's alpha on either unit (the boats' form), by the
     * texel's colour (the Pro's), the weight inverted (the operands swapped) */
    combine(0, GL_INTERPOLATE_ARB, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_TEXTURE, GL_SRC_ALPHA, 1);
    w = words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_BLEND_TEXTURE && CFAC(w) == CF_TEX && CIN(w) == IN_VERT);
    combine(1, GL_INTERPOLATE_ARB, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB,
            GL_SRC_ALPHA, 1);
    w = words(1, 1, FAM_RGB, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_BLEND_VERTEX && CFAC(w) == CF_TEX && CIN(w) == IN_PREV);
    combine(0, GL_INTERPOLATE_ARB, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB,
            GL_ONE_MINUS_SRC_ALPHA, 1);
    w = words(0, 0, FAM_RGB, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == R128_COMB_BLEND_VERTEX && CFAC(w) == CF_TEX && CIN(w) == IN_VERT);
    combine(0, GL_INTERPOLATE_ARB, GL_CONSTANT_ARB, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_TEXTURE,
            GL_SRC_COLOR, 1);
    w = words(0, 0, FAM_RGB, &why, &k);
    CHECK(why == RX_EXACT && FN(w) == F_BLEND_TEXCOLOUR && CFAC(w) == CF_CONST && CIN(w) == IN_VERT && k);
    /* ... and what it can't: the operands the other way round (the factor slot a vertex colour), by a constant,
     * the alpha's INTERPOLATE, a scale */
    combine(1, GL_INTERPOLATE_ARB, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_TEXTURE, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB,
            GL_SRC_ALPHA, 1);
    (void)words(1, 1, FAM_RGB, &why, &k);
    CHECK(why == RX_ARGS);
    combine(0, GL_INTERPOLATE_ARB, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_CONSTANT_ARB,
            GL_SRC_ALPHA, 1);
    (void)words(0, 0, FAM_RGB, &why, &k);
    CHECK(why == RX_FN);
    combine(0, GL_INTERPOLATE_ARB, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_TEXTURE, GL_SRC_ALPHA, 2);
    (void)words(0, 0, FAM_RGB, &why, &k);
    CHECK(why == RX_SCALE);
    combine(0, GL_MODULATE, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    envs[0].combine_alpha = GL_INTERPOLATE_ARB;
    (void)words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_ALPHA_FN);
    /* the rest: SUBTRACT, two textures, an inverted vertex colour, unit 1's PRIMARY_COLOR, REPLACE of one less the
     * texel */
    combine(0, GL_SUBTRACT_ARB, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    (void)words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_FN);
    combine(0, GL_MODULATE, GL_TEXTURE, GL_SRC_COLOR, GL_TEXTURE, GL_SRC_ALPHA, 0, GL_SRC_ALPHA, 1);
    (void)words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_ARGS);
    combine(0, GL_MODULATE, GL_TEXTURE, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB, GL_ONE_MINUS_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    (void)words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_ARGS);
    combine(1, GL_MODULATE, GL_TEXTURE, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    w = words(1, 1, FAM_RGBA, &why, &k);
    CHECK(why == RX_PRIMARY1 && CIN(w) == IN_PREV);
    w = words(0, 1, FAM_RGBA, &why, &k);        /* (GL's unit 1 alone, on the chip's unit 0: the vertex's, exact) */
    CHECK(why == RX_EXACT && CIN(w) == IN_VERT);
    combine(0, GL_REPLACE, GL_TEXTURE, GL_ONE_MINUS_SRC_COLOR, 0, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    (void)words(0, 0, FAM_RGBA, &why, &k);
    CHECK(why == RX_TEXOP);
}

/* The hook's answers: the same as the words' reasons, the units as they are, the constant shared */
static void hook(void)
{
    int why, k;
    units(1, 1, DGL_IF_RGBA, DGL_IF_RGB);
    combine(0, GL_MODULATE, GL_TEXTURE, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB, GL_SRC_ALPHA, 0, GL_SRC_ALPHA, 1);
    combine(1, GL_INTERPOLATE_ARB, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB,
            GL_SRC_ALPHA, 1);
    CHECK(env_exact(0) == 1 && env_exact(1) == 1);
    combine(1, GL_SUBTRACT_ARB, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    CHECK(env_exact(0) == 1 && env_exact(1) == 0);
    /* unit 1's PRIMARY_COLOR: approximated with unit 0 drawn, exact alone (the chip's unit 0) */
    combine(1, GL_MODULATE, GL_TEXTURE, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB, GL_SRC_COLOR, 0, GL_SRC_ALPHA, 1);
    CHECK(env_exact(1) == 0);
    units(0, 1, DGL_IF_RGBA, DGL_IF_RGB);
    CHECK(env_exact(1) == 1);
    /* one constant: both units' GL_BLEND, the same colour exact, different ones unit 1's approximated */
    units(1, 1, DGL_IF_RGB, DGL_IF_RGB);
    env_reset(&envs[0]), env_reset(&envs[1]);
    envs[0].mode = envs[1].mode = GL_BLEND;
    envs[0].color[0] = envs[1].color[0] = 0.5f;
    CHECK(env_exact(0) == 1 && env_exact(1) == 1);
    envs[1].color[1] = 0.25f;
    CHECK(env_exact(0) == 1 && env_exact(1) == 0);
    units(1, 0, DGL_IF_RGB, DGL_IF_RGB);        /* (unit 1 off: asked as if on, the constant then unit 0's) */
    CHECK(env_exact(1) == 0);
    envs[0].mode = GL_MODULATE;                 /* (only unit 1 reads one) */
    CHECK(env_exact(1) == 1);
    /* a unit with no texture: as RGBA */
    units(0, 0, DGL_IF_RGBA, DGL_IF_RGBA);
    envs[0].mode = GL_BLEND;
    CHECK(env_exact(0) == 1);
    r128.device_id = 0x5245;
    CHECK(env_exact(0) == 0);
    r128.device_id = 0x5046;
    /* the hook and the words agree over every family and classic mode on both units */
    {
        static const GLenum modes[] = { GL_MODULATE, GL_REPLACE, GL_DECAL, GL_ADD, GL_BLEND };
        static const int ifcs[] = { DGL_IF_RGBA, DGL_IF_RGB, DGL_IF_ALPHA, DGL_IF_INTENSITY, DGL_IF_LUMINANCE,
                                    DGL_IF_LUMINANCE_ALPHA };
        int m, i, fam, cpp;
        units(1, 0, DGL_IF_RGBA, DGL_IF_RGBA);
        env_reset(&envs[1]);
        for (m = 0; m < 5; m++)
            for (i = 0; i < 6; i++) {
                env_reset(&envs[0]);
                envs[0].mode = modes[m];
                texs[0].level[0].ifc = ifcs[i];
                (void)chip_format(&texs[0].level[0], &cpp, &fam);
                (void)words(0, 0, fam, &why, &k);
                CHECK(env_exact(0) == (why == RX_EXACT));
            }
    }
    /* Fifth Wheel's ground (conformance t87): an RGBA atlas by GL_MODULATE on unit 0, an RGB grain on unit 1 by
     * COMBINE MODULATE(TEXTURE, PREVIOUS) x2 (GL's combine defaults but the scale), the alpha MODULATE: exact */
    units(1, 1, DGL_IF_RGBA, DGL_IF_RGB);
    env_reset(&envs[0]), env_reset(&envs[1]);
    envs[1].mode = GL_COMBINE_ARB, envs[1].rgb_scale = 2;
    CHECK(env_exact(0) == 1 && env_exact(1) == 1);
}

/* What validate says (env_warn) is what the hook answers: each reason once */
static void warnings(void)
{
    int before = warns;
    env_warn(RX_FN, RX_EXACT);
    env_warn(RX_FN, RX_SCALE);
    CHECK(warns == before + 2);
    CHECK(rx_why[RX_EXACT] == NULL);
    {
        int i;
        for (i = 1; i < RX_N; i++)
            CHECK(rx_why[i] != NULL && W_ENV + i < (int)(sizeof warned / sizeof warned[0]));
    }
}

void unit_run(void)
{
    classic();
    combines();
    hook();
    warnings();
}
