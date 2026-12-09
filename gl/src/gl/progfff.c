/* progfff.c - the fixed function's fragments as a fragment program (D8): each enabled unit's texel and environment
 * (GL 1.3's texture functions by base format, GL_ARB_texture_env_combine with dot3), then fog by the fragment's fog
 * coordinate, into one pir program with its constant table. Card back ends with a fragment compiler take it instead
 * of their own environment builders; the software renderer draws through it with DGL_FFF=1 (the conformance suite's
 * check of this file against Mesa). */
#include "gl_prog.h"
#include "gl_tex.h"
#include <stdlib.h>
#include <string.h>

/* ---- The key ------------------------------------------------------------------------------------------------- */

/* A unit's base format as its environment sees it (a depth texture's by its DEPTH_TEXTURE_MODE) */
static int env_format(const dgl_texture *t)
{
    int ifc = t->level[0].ifc;
    if (ifc == DGL_IF_DEPTH)
        ifc = t->depth_mode == GL_INTENSITY ? DGL_IF_INTENSITY : t->depth_mode == GL_ALPHA ? DGL_IF_ALPHA
            : DGL_IF_LUMINANCE;
    if (ifc == DGL_IF_RGB5_A1 || ifc == DGL_IF_INDEX)
        ifc = DGL_IF_RGBA;
    return ifc;
}

void dgl_fff_key_make(dgl_fff_key *k)
{
    int u, n = dgl_texture_units();
    memset(k, 0, sizeof *k);
    if (n > DGL_FFF_UNITS)
        n = DGL_FFF_UNITS;
    for (u = 0; u < n && u < 2; u++) {
        const dgl_texenv *e = dgl_tex_env(u);
        const dgl_texture *t = NULL;
        int i;
        if (dgl_gl.texture_cube[u] && (t = dgl_unit_cube(u)) != NULL)
            k->target[u] = 2;
        else if (dgl_gl.texture_rect[u] && (t = dgl_unit_rect(u)) != NULL)     /* (D10b) */
            k->target[u] = t->level[0].ifc == DGL_IF_DEPTH && t->compare_mode == GL_COMPARE_R_TO_TEXTURE_ARB ? 5 : 4;
        else if ((u ? dgl_gl.texture_2d1 : dgl_gl.texture_2d) && (t = dgl_unit_texture(u)) != NULL)
            k->target[u] = t->level[0].ifc == DGL_IF_DEPTH && t->compare_mode == GL_COMPARE_R_TO_TEXTURE_ARB ? 3 : 1;
        else
            continue;
        k->ifc[u] = (uint8_t)env_format(t);
        k->mode[u] = (uint16_t)e->mode;
        if (e->mode == GL_COMBINE_ARB) {
            k->combine_rgb[u] = (uint16_t)e->combine_rgb, k->combine_alpha[u] = (uint16_t)e->combine_alpha;
            for (i = 0; i < 3; i++) {
                k->src_rgb[u][i] = (uint16_t)e->src_rgb[i], k->src_alpha[u][i] = (uint16_t)e->src_alpha[i];
                k->op_rgb[u][i] = (uint16_t)e->op_rgb[i], k->op_alpha[u][i] = (uint16_t)e->op_alpha[i];
            }
            k->rgb_scale[u] = (uint8_t)(e->rgb_scale >= 3.5f ? 4 : e->rgb_scale >= 1.5f ? 2 : 1);
            k->alpha_scale[u] = (uint8_t)(e->alpha_scale >= 3.5f ? 4 : e->alpha_scale >= 1.5f ? 2 : 1);
        }
    }
    if (dgl_gl.fog)
        k->fog = (uint8_t)(dgl_gl.fog_mode == GL_LINEAR ? 1 : dgl_gl.fog_mode == GL_EXP ? 2 : 3);
}

/* ---- The program --------------------------------------------------------------------------------------------- */

typedef struct {
    pir_prog *p;
    dgl_ptable *t;
    int bad;
} fb;

static void E(fb *b, int op, int sat, pir_dst d, pir_src a, pir_src s1, pir_src s2)
{
    if ((sat ? pir_emit_sat(b->p, op, d, a, s1, s2) : pir_emit(b->p, op, d, a, s1, s2)) < 0)
        b->bad = 1;
}

static pir_src NONE(void) { return pir_s(PIR_NONE, 0); }
static pir_src TS(int t) { return pir_s(PIR_TEMP, t); }
static pir_dst TD(int t, unsigned m) { return pir_d(PIR_TEMP, t, m); }
static pir_src W(pir_src s) { return pir_scalar(s, PIR_W); }

static pir_src KS(fb *b, int kind, int a, int bb, int c)
{
    int i = dgl_ptable_add(b->t, kind, a, bb, c);
    if (i < 0)
        b->bad = 1, i = 0;
    return pir_s(PIR_CONST, i);
}

static pir_src LIT(fb *b, float x)
{
    int i = dgl_ptable_literal(b->t, x, x, x, x);
    if (i < 0)
        b->bad = 1, i = 0;
    return pir_s(PIR_CONST, i);
}

static int temp(fb *b)
{
    int t = pir_temp(b->p);
    if (t < 0)
        b->bad = 1, t = 0;
    return t;
}

/* A combine argument for the colour (alpha = 0) or the alpha (1): its source by its operand, as a value whose
 * components the function reads (.xyz for the colour, .w for the alpha) */
static pir_src arg(fb *b, int alpha, GLenum src, GLenum op, int u, pir_src tex, pir_src prev)
{
    const pir_src s = src == GL_TEXTURE ? tex : src == GL_CONSTANT_ARB ? KS(b, DGL_PK_TEXENV, u, 0, 0)
                    : src == GL_PRIMARY_COLOR_ARB ? pir_s(PIR_INPUT, PIR_FI_COL0) : prev;
    int t;
    if (alpha || op == GL_SRC_ALPHA || op == GL_ONE_MINUS_SRC_ALPHA) {
        const int one_minus = op == GL_ONE_MINUS_SRC_ALPHA || (alpha && op == GL_ONE_MINUS_SRC_COLOR);
        if (!one_minus)
            return W(s);
        t = temp(b);
        E(b, PIR_ADD, 0, TD(t, 15), LIT(b, 1.0f), pir_neg(W(s)), NONE());
        return TS(t);
    }
    if (op != GL_ONE_MINUS_SRC_COLOR)
        return s;
    t = temp(b);
    E(b, PIR_ADD, 0, TD(t, 15), LIT(b, 1.0f), pir_neg(s), NONE());
    return TS(t);
}

/* One combine function into r's components (mask 7: the colour, 8: the alpha) */
static void func(fb *b, GLenum f, unsigned mask, int r, pir_src a0, pir_src a1, pir_src a2)
{
    const pir_dst d = TD(r, mask);
    switch (f) {
    case GL_MODULATE: E(b, PIR_MUL, 0, d, a0, a1, NONE()); break;
    case GL_ADD: E(b, PIR_ADD, 0, d, a0, a1, NONE()); break;
    case GL_ADD_SIGNED_ARB:
        E(b, PIR_ADD, 0, d, a0, a1, NONE());
        E(b, PIR_ADD, 0, d, TS(r), LIT(b, -0.5f), NONE());
        break;
    case GL_INTERPOLATE_ARB: E(b, PIR_LRP, 0, d, a2, a0, a1); break;
    case GL_SUBTRACT_ARB: E(b, PIR_ADD, 0, d, a0, pir_neg(a1), NONE()); break;
    case GL_DOT3_RGB_ARB: case GL_DOT3_RGBA_ARB: {       /* 4 ((a0 - 0.5) . (a1 - 0.5)) = (2 a0 - 1) . (2 a1 - 1) */
        const int t0 = temp(b), t1 = temp(b);
        E(b, PIR_MAD, 0, TD(t0, 7), a0, LIT(b, 2.0f), LIT(b, -1.0f));
        E(b, PIR_MAD, 0, TD(t1, 7), a1, LIT(b, 2.0f), LIT(b, -1.0f));
        E(b, PIR_DP3, 0, TD(r, f == GL_DOT3_RGBA_ARB ? 15u : 7u), TS(t0), TS(t1), NONE());
        break;
    }
    default: E(b, PIR_MOV, 0, d, a0, NONE(), NONE()); break;     /* GL_REPLACE */
    }
}

/* GL 1.3's texture functions by base format (Table 3.22), as combines: the colour's and the alpha's functions and
 * their arguments (sources and operands), so the fixed modes and GL_COMBINE_ARB take one path */
typedef struct { GLenum f, src[3], op[3]; } comb;

static comb C1(GLenum f, GLenum s0, GLenum s1, GLenum s2, int alpha)
{
    const GLenum o = alpha ? GL_SRC_ALPHA : GL_SRC_COLOR;
    comb c;
    c.f = f, c.src[0] = s0, c.src[1] = s1, c.src[2] = s2, c.op[0] = c.op[1] = c.op[2] = o;
    return c;
}

static void fixed_mode(GLenum mode, int ifc, comb *rgb, comb *a)
{
    const GLenum T = GL_TEXTURE, P = GL_PREVIOUS_ARB, K = GL_CONSTANT_ARB;
    const int alpha_t = ifc == DGL_IF_ALPHA, lum_t = ifc == DGL_IF_LUMINANCE || ifc == DGL_IF_RGB,
              int_t = ifc == DGL_IF_INTENSITY;
    switch (mode) {
    case GL_REPLACE:
        *rgb = C1(GL_REPLACE, alpha_t ? P : T, P, P, 0);
        *a = C1(GL_REPLACE, lum_t ? P : T, P, P, 1);
        return;
    case GL_DECAL:
        if (ifc == DGL_IF_RGB || ifc == DGL_IF_RGBA) {
            *rgb = C1(GL_INTERPOLATE_ARB, T, P, T, 0);
            rgb->op[2] = GL_SRC_ALPHA;          /* (Cf (1 - At) + Ct At; RGB's At is 1) */
        } else
            *rgb = C1(GL_REPLACE, P, P, P, 0);  /* (undefined in GL for other formats: unchanged) */
        *a = C1(GL_REPLACE, P, P, P, 1);
        return;
    case GL_BLEND:
        *rgb = alpha_t ? C1(GL_REPLACE, P, P, P, 0) : C1(GL_INTERPOLATE_ARB, K, P, T, 0);
        *a = int_t ? C1(GL_INTERPOLATE_ARB, K, P, T, 1) : lum_t ? C1(GL_REPLACE, P, P, P, 1)
           : C1(GL_MODULATE, T, P, P, 1);
        return;
    case GL_ADD:
        *rgb = alpha_t ? C1(GL_REPLACE, P, P, P, 0) : C1(GL_ADD, P, T, P, 0);
        *a = int_t ? C1(GL_ADD, P, T, P, 1) : lum_t ? C1(GL_REPLACE, P, P, P, 1) : C1(GL_MODULATE, T, P, P, 1);
        return;
    default:                                    /* GL_MODULATE */
        *rgb = alpha_t ? C1(GL_REPLACE, P, P, P, 0) : C1(GL_MODULATE, T, P, P, 0);
        *a = lum_t ? C1(GL_REPLACE, P, P, P, 1) : C1(GL_MODULATE, T, P, P, 1);
        return;
    }
}

int dgl_fff_build(const dgl_fff_key *k, pir_prog *p, dgl_ptable *t)
{
    fb b;
    pir_src prev = pir_s(PIR_INPUT, PIR_FI_COL0);
    int u;
    b.p = p, b.t = t, b.bad = 0;
    pir_init(p, PIR_FRAGMENT);
    memset(t, 0, sizeof *t);
    p->inputs |= 1u << PIR_FI_COL0;
    for (u = 0; u < DGL_FFF_UNITS; u++) {
        comb rgb, al;
        pir_src tex, a[3];
        int tx, r, i, n, scale_rgb, scale_a;
        if (!k->target[u])
            continue;
        tx = temp(&b);
        n = pir_emit(p, k->target[u] == 2 ? PIR_TEX : PIR_TXP, pir_d(PIR_TEMP, tx, 15u),
                     pir_s(PIR_INPUT, PIR_FI_TEX0 + u), NONE(), NONE());
        if (n < 0) { b.bad = 1; break; }
        p->ins[n].unit = (uint8_t)u;
        p->ins[n].target = (uint8_t)(k->target[u] == 2 ? PIR_TEX_CUBE : k->target[u] == 3 ? PIR_TEX_SHADOW2D
                                     : k->target[u] == 4 ? PIR_TEX_RECT : k->target[u] == 5 ? PIR_TEX_SHADOWRECT
                                     : PIR_TEX_2D);
        p->inputs |= 1u << (PIR_FI_TEX0 + u);
        tex = TS(tx);
        if (k->mode[u] == GL_COMBINE_ARB) {
            rgb.f = k->combine_rgb[u], al.f = k->combine_alpha[u];
            for (i = 0; i < 3; i++) {
                rgb.src[i] = k->src_rgb[u][i], rgb.op[i] = k->op_rgb[u][i];
                al.src[i] = k->src_alpha[u][i], al.op[i] = k->op_alpha[u][i];
            }
            scale_rgb = k->rgb_scale[u] ? k->rgb_scale[u] : 1, scale_a = k->alpha_scale[u] ? k->alpha_scale[u] : 1;
        } else {
            fixed_mode(k->mode[u], k->ifc[u], &rgb, &al);
            scale_rgb = scale_a = 1;
        }
        r = temp(&b);
        for (i = 0; i < 3; i++)
            a[i] = arg(&b, 0, rgb.src[i], rgb.op[i], u, tex, prev);
        func(&b, rgb.f, 7u, r, a[0], a[1], a[2]);
        if (rgb.f != GL_DOT3_RGBA_ARB) {        /* (DOT3_RGBA: the dot in the alpha too, its own function unused) */
            for (i = 0; i < 3; i++)
                a[i] = arg(&b, 1, al.src[i], al.op[i], u, tex, prev);
            func(&b, al.f, 8u, r, a[0], a[1], a[2]);
        }
        /* the scales, and the clamp each unit's result gets */
        {
            const int nx = temp(&b);
            if (scale_rgb == 1 && scale_a == 1)
                E(&b, PIR_MOV, 1, TD(nx, 15), TS(r), NONE(), NONE());
            else {
                E(&b, PIR_MUL, 1, TD(nx, 7), TS(r), LIT(&b, (float)scale_rgb), NONE());
                E(&b, PIR_MUL, 1, TD(nx, 8), TS(r), LIT(&b, (float)(rgb.f == GL_DOT3_RGBA_ARB ? scale_rgb : scale_a)),
                  NONE());
            }
            prev = TS(nx);
        }
    }
    if (k->fog) {                               /* (the parser's ARB_fog_* lowering: the factor from fogcoord.x) */
        const int f = temp(&b), prm = dgl_ptable_add(t, DGL_PK_FOG, 1, 0, 0), fc = dgl_ptable_add(t, DGL_PK_FOG, 0, 0, 0);
        const pir_src fx = pir_scalar(TS(f), PIR_X), c = pir_scalar(pir_s(PIR_INPUT, PIR_FI_FOGC), PIR_X);
        const pir_dst fd = TD(f, 1u);
        if (prm < 0 || fc < 0)
            return -1;
        p->inputs |= 1u << PIR_FI_FOGC;
        if (k->fog == 1) {                      /* (end - c) / (end - start) */
            const pir_src scale = pir_scalar(pir_s(PIR_CONST, prm), PIR_W), end = pir_scalar(pir_s(PIR_CONST, prm), PIR_Z);
            E(&b, PIR_MUL, 0, fd, end, scale, NONE());
            E(&b, PIR_MAD, 1, fd, pir_neg(c), scale, fx);
        } else {
            const pir_src dens = pir_scalar(pir_s(PIR_CONST, prm), PIR_X);
            E(&b, PIR_MUL, 0, fd, dens, c, NONE());
            if (k->fog == 3)
                E(&b, PIR_MUL, 0, fd, fx, fx, NONE());
            E(&b, PIR_MUL, 0, fd, fx, pir_neg(LIT(&b, 1.4426950409f)), NONE());
            E(&b, PIR_EX2, 1, fd, fx, NONE(), NONE());
        }
        E(&b, PIR_LRP, 0, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 7u), fx, prev, pir_s(PIR_CONST, fc));
        E(&b, PIR_MOV, 0, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 8u), prev, NONE(), NONE());
    } else
        E(&b, PIR_MOV, 0, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 15u), prev, NONE(), NONE());
    p->outputs |= 1u << PIR_FO_COLOR;
    if (b.bad || pir_dead_code(p) < 0 || pir_alloc_temps(p) < 0)
        return -1;
    return 0;
}

/* ---- The cache ------------------------------------------------------------------------------------------------ */

#define FFF_ENTRIES 8
static dgl_fff_entry *fff;              /* (allocated at the first use: programs' cards and the soft check only)
                                         */
static unsigned fff_used[FFF_ENTRIES], fff_clock, fff_serial;
static int fff_live[FFF_ENTRIES];

const dgl_fff_entry *dgl_fff_current(int *lo, int *hi)
{
    dgl_fff_key k;
    int i, victim = 0;
    if (!fff && !(fff = (dgl_fff_entry *)calloc(FFF_ENTRIES, sizeof *fff)))
        return NULL;
    dgl_fff_key_make(&k);
    for (i = 0; i < FFF_ENTRIES; i++)
        if (fff_live[i] && !memcmp(&fff[i].key, &k, sizeof k))
            break;
    if (i == FFF_ENTRIES) {
        for (i = 1; i < FFF_ENTRIES; i++)
            if (!fff_live[i] || (fff_live[victim] && fff_used[i] < fff_used[victim]))
                victim = i;
        i = victim;
        fff[i].key = k;
        fff_live[i] = dgl_fff_build(&k, &fff[i].prog, &fff[i].table) == 0;
        fff[i].serial = ++fff_serial;
        if (!fff_live[i])
            return NULL;
    }
    fff_used[i] = ++fff_clock;
    dgl_ptable_update(&fff[i].table, lo, hi);
    return &fff[i];
}

void dgl_fff_reset(void)
{
    memset(fff_live, 0, sizeof fff_live);
}
