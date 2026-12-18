/* test_tnt2env.c - the TNT2 back end's texture environments (src/backend/riva/backend.c): the multitexture object's
 * combiner words (each stage in0 x in1 + in2 x in3, an input a source, its alpha and its inverse) for GL 1.3's
 * environments by the texture's family (the alpha and intensity textures' GL_ADD and GL_BLEND among them) and for
 * GL_COMBINE_ARB's functions, which of them the 0x54 object's Direct3D modes may keep (env_needs_mt), what is drawn
 * approximately (SUBTRACT, ADD_SIGNED at 4, two constant colours) and GL_DGL_texture_env_exact's answers (the
 * env_exact hook): the same decision. The words against the stage's arithmetic; what the chip draws with them is
 * silicon's (docs/nvidia.md). Linked with --gc-sections: only what the environments' code reaches is stubbed. */
#include "unit.h"
#include "../../src/backend/riva/backend.c"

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

/* A word's value for one channel (0..1): in0 x in1 + in2 x in3, by the map (1 x1, 2 x2, 3 x4, 4 bias, 7 bias x2),
 * clamped; s[] the sources' values (by CS_*: ZERO 0, CONST, PRIM, PREV, TEX0, TEX1), their alphas in a[]. The alpha
 * combiner (alpha) reads every input's alpha. */
static double eval(uint32_t w, const double *s, const double *a, int alpha)
{
    double in[4], r;
    int i;
    for (i = 0; i < 4; i++) {
        unsigned b = (w >> (8 * i)) & 0x1Fu, src = b >> 2;      /* (the map in bits 29-31) */
        double v = src == CS_ZERO ? 0.0 : (alpha || (b & 2u)) ? a[src] : s[src];
        in[i] = (b & 1u) ? 1.0 - v : v;
    }
    r = in[0] * in[1] + in[2] * in[3];
    switch (w >> 29) {
    case 2: r *= 2; break;
    case 3: r *= 4; break;
    case 4: r -= 0.5; break;
    case 7: r = (r - 0.5) * 2; break;
    default: break;
    }
    return r < 0 ? 0 : r > 1 ? 1 : r;
}

/* GL 1.3's table 3.24 for one channel of unit 0 (the previous the vertex's): mode, family, colour or alpha */
static double gl_env(GLenum mode, int fam, int alpha, double cf, double ct, double cc, double af, double at, double ac)
{
    const int has_c = fam != FAM_ALPHA, has_a = fam != FAM_RGB;
    if (alpha) {
        if (!has_a) return af;
        switch (mode) {
        case GL_REPLACE: return at;
        case GL_DECAL: return af;
        case GL_ADD: return fam == FAM_INTENSITY ? (af + at > 1 ? 1 : af + at) : af * at;
        case GL_BLEND: return fam == FAM_INTENSITY ? af * (1 - at) + ac * at : af * at;
        default: return af * at;
        }
    }
    if (!has_c) return cf;
    switch (mode) {
    case GL_REPLACE: return ct;
    case GL_DECAL: return cf * (1 - (has_a ? at : 1)) + ct * (has_a ? at : 1);
    case GL_ADD: return cf + ct > 1 ? 1 : cf + ct;
    case GL_BLEND: return cf * (1 - ct) + cc * ct;
    default: return cf * ct;
    }
}

static void classic(void)
{
    static const GLenum modes[] = { GL_MODULATE, GL_REPLACE, GL_DECAL, GL_ADD, GL_BLEND };
    int m, fam, why, ch;
    uint32_t aw, cw;
    for (m = 0; m < 5; m++)
        for (fam = FAM_RGBA; fam <= FAM_INTENSITY; fam++) {
            /* the copy's texel as texconv.c leaves it: an alpha texture's colour white, an RGB one's alpha 1, an
             * intensity one's both I */
            const double ct = fam == FAM_ALPHA ? 1.0 : fam == FAM_INTENSITY ? 0.375 : 0.625;
            const double at = fam == FAM_RGB ? 1.0 : fam == FAM_INTENSITY ? 0.375 : 0.25;
            const double cf = 0.5, af = 0.75, cc = 0.125, ac = 0.875;
            double s[8] = { [CS_CONST] = cc, [CS_PRIM] = cf, [CS_PREV] = cf, [CS_TEX0] = ct },
                   a[8] = { [CS_CONST] = ac, [CS_PRIM] = af, [CS_PREV] = af, [CS_TEX0] = at };
            env_reset(&envs[0]);
            envs[0].mode = modes[m];
            why = stage_words(0, 1, &envs[0], fam, &aw, &cw);
            CHECK(why == TX_EXACT);
            if (modes[m] == GL_DECAL && (fam == FAM_ALPHA || fam == FAM_INTENSITY))
                continue;               /* (undefined in GL) */
            for (ch = 0; ch < 2; ch++) {
                double got = eval(ch ? aw : cw, s, a, ch), want = gl_env(modes[m], fam, ch, cf, ct, cc, af, at, ac);
                CHECK_NEAR(got, want, 1e-9);
            }
            /* the 0x54 object keeps MODULATE, REPLACE (not of an alpha texture) and DECAL */
            CHECK(env_needs_mt(&envs[0], fam) == (modes[m] == GL_ADD || modes[m] == GL_BLEND ||
                                                  (modes[m] == GL_REPLACE && fam == FAM_ALPHA)));
        }
    /* the constant: GL_BLEND reads it but of an alpha texture */
    env_reset(&envs[0]);
    envs[0].mode = GL_BLEND;
    CHECK(uses_const(&envs[0], FAM_RGB) && !uses_const(&envs[0], FAM_ALPHA));
}

static void combines(void)
{
    uint32_t aw, cw;
    int why;
    double s[8] = { [CS_CONST] = 0.125, [CS_PRIM] = 0.25, [CS_PREV] = 0.625, [CS_TEX0 + 1] = 0.375 },
           a[8] = { [CS_CONST] = 0.875, [CS_PRIM] = 0.5, [CS_PREV] = 0.25, [CS_TEX0 + 1] = 0.625 };
    env_reset(&envs[1]);
    envs[1].mode = GL_COMBINE_ARB;
    /* INTERPOLATE(TEXTURE, PREVIOUS, PRIMARY_COLOR's alpha) on unit 1: exact */
    envs[1].combine_rgb = GL_INTERPOLATE_ARB;
    envs[1].src_rgb[0] = GL_TEXTURE, envs[1].src_rgb[1] = GL_PREVIOUS_ARB, envs[1].src_rgb[2] = GL_PRIMARY_COLOR_ARB;
    envs[1].op_rgb[2] = GL_SRC_ALPHA;
    why = stage_words(1, 1, &envs[1], FAM_RGB, &aw, &cw);
    CHECK(why == TX_EXACT);
    CHECK_NEAR(eval(cw, s, a, 0), s[CS_TEX0 + 1] * a[CS_PRIM] + s[CS_PREV] * (1 - a[CS_PRIM]), 1e-9);
    /* ADD_SIGNED x1, x2 exact; x4 drawn at 2 */
    envs[1].combine_rgb = GL_ADD_SIGNED_ARB;
    envs[1].rgb_scale = 2;
    why = stage_words(1, 1, &envs[1], FAM_RGB, &aw, &cw);
    CHECK(why == TX_EXACT);
    CHECK_NEAR(eval(cw, s, a, 0), (s[CS_TEX0 + 1] + s[CS_PREV] - 0.5) * 2, 1e-9);
    envs[1].rgb_scale = 4;
    why = stage_words(1, 1, &envs[1], FAM_RGB, &aw, &cw);
    CHECK(why == TX_SIGNED4);
    /* SUBTRACT: drawn as MODULATE */
    envs[1].rgb_scale = 1;
    envs[1].combine_rgb = GL_SUBTRACT_ARB;
    why = stage_words(1, 1, &envs[1], FAM_RGB, &aw, &cw);
    CHECK(why == TX_SUBTRACT);
    envs[1].combine_rgb = GL_MODULATE;
    envs[1].combine_alpha = GL_SUBTRACT_ARB;
    why = stage_words(1, 1, &envs[1], FAM_RGB, &aw, &cw);
    CHECK(why == TX_SUBTRACT);
    /* MODULATE x4 and the constant: exact */
    envs[1].combine_alpha = GL_MODULATE;
    envs[1].src_rgb[1] = GL_CONSTANT_ARB, envs[1].rgb_scale = 4;
    why = stage_words(1, 1, &envs[1], FAM_RGB, &aw, &cw);
    CHECK(why == TX_EXACT);
    CHECK_NEAR(eval(cw, s, a, 0), s[CS_TEX0 + 1] * s[CS_CONST] * 4, 1e-9);
}

static void hook(void)
{
    units(1, 1, DGL_IF_RGBA, DGL_IF_RGB);
    env_reset(&envs[0]), env_reset(&envs[1]);
    CHECK(env_exact(0) == 1 && env_exact(1) == 1);
    envs[1].mode = GL_COMBINE_ARB, envs[1].combine_rgb = GL_SUBTRACT_ARB;
    CHECK(env_exact(0) == 1 && env_exact(1) == 0);
    /* GL_ADD of an alpha texture: exact (the multitexture object's, by its family) */
    env_reset(&envs[1]);
    envs[1].mode = GL_ADD;
    units(1, 1, DGL_IF_RGBA, DGL_IF_ALPHA);
    CHECK(env_exact(1) == 1);
    /* one constant: two GL_BLENDs, the same colour exact; different, unit 1's approximated; an alpha texture's
     * GL_BLEND reads none */
    units(1, 1, DGL_IF_RGB, DGL_IF_RGB);
    env_reset(&envs[0]), env_reset(&envs[1]);
    envs[0].mode = envs[1].mode = GL_BLEND;
    envs[0].color[2] = envs[1].color[2] = 0.5f;
    CHECK(env_exact(0) == 1 && env_exact(1) == 1);
    envs[1].color[0] = 1.0f;
    CHECK(env_exact(0) == 1 && env_exact(1) == 0);
    units(1, 1, DGL_IF_ALPHA, DGL_IF_RGB);
    CHECK(env_exact(1) == 1);
    units(0, 1, DGL_IF_RGB, DGL_IF_RGB);        /* (unit 0 off: its constant not loaded) */
    CHECK(env_exact(1) == 1);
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
    env_warn(TX_SUBTRACT, TX_EXACT);
    env_warn(TX_SUBTRACT, TX_CONST2);
    CHECK(warns == before + 2);
    for (i = 1; i < TX_N; i++)
        CHECK(tx_why[i] != NULL && W_ENV + i < (int)(sizeof warned / sizeof warned[0]));
    CHECK(W_ENV > 7);                   /* (the clears' keys 6 and 7, the stencil's 5: none shared) */
}

void unit_run(void)
{
    classic();
    combines();
    hook();
    warnings();
}
