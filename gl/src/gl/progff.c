/* progff.c - programs' constants from GL's state, and the fixed-function vertex program (gl_prog.h; gl/docs/dx9.md,
 * D2): GL 1.1's transform, lighting (light.c's formulas), texture-coordinate generation and texture matrices
 * (texgen.c's, vertex.c's), the fog distance and the user clip planes' distances, as a pir program for a card that
 * runs vertex programs. Its results are the CPU path's (dgl_transform): gl/tests/unit/test_progff.c compares them.
 *
 * Where the CPU divides (q of the texture coordinates, w of the eye position for lighting), the program keeps
 * the CPU's arithmetic; the texture coordinates leave with their q for the card to divide by (per pixel). */
#include "gl_prog.h"
#include "mga/x87math.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- Constants ------------------------------------------------------------------------------------------------ */

int dgl_ptable_add(dgl_ptable *t, int kind, int a, int b, int c)
{
    int i;
    for (i = 0; i < t->n; i++)
        if (t->src[i].kind == kind && kind != DGL_PK_LITERAL && t->src[i].a == a && t->src[i].b == b &&
            t->src[i].c == c)
            return i;
    if (t->n >= PIR_MAX_CONSTS)
        return -1;
    t->src[t->n].kind = (uint8_t)kind, t->src[t->n].a = (uint8_t)a, t->src[t->n].b = (uint8_t)b;
    t->src[t->n].c = (uint8_t)c;
    memset(t->v[t->n], 0, sizeof t->v[t->n]);
    t->valid = 0;
    return t->n++;
}

int dgl_ptable_literal(dgl_ptable *t, float x, float y, float z, float w)
{
    const float v[4] = { x, y, z, w };
    int i;
    for (i = 0; i < t->n; i++)
        if (t->src[i].kind == DGL_PK_LITERAL && !memcmp(t->v[i], v, sizeof v))
            return i;
    if (t->n >= PIR_MAX_CONSTS)
        return -1;
    memset(&t->src[t->n], 0, sizeof t->src[t->n]);
    memcpy(t->v[t->n], v, sizeof v);
    return t->n++;
}

int dgl_ptable_append(dgl_ptable *t, int kind, int a, int b, int c)
{
    if (t->n >= PIR_MAX_CONSTS)
        return -1;
    t->src[t->n].kind = (uint8_t)kind, t->src[t->n].a = (uint8_t)a, t->src[t->n].b = (uint8_t)b;
    t->src[t->n].c = (uint8_t)c;
    memset(t->v[t->n], 0, sizeof t->v[t->n]);
    t->valid = 0;
    return t->n++;
}

int dgl_ptable_append_literal(dgl_ptable *t, const float v[4])
{
    if (t->n >= PIR_MAX_CONSTS)
        return -1;
    memset(&t->src[t->n], 0, sizeof t->src[t->n]);
    memcpy(t->v[t->n], v, sizeof t->v[t->n]);
    return t->n++;
}

static const dgl_mat4 *matrix_of(int which)
{
    switch (which) {
    case DGL_PM_MV: return &dgl_gl.mv.stack[dgl_gl.mv.depth - 1];
    case DGL_PM_PROJ: return &dgl_gl.proj.stack[dgl_gl.proj.depth - 1];
    case DGL_PM_MVP: return dgl_mvp();
    default:
        if (which >= DGL_PM_PROG0 && which < DGL_PM_PROG0 + 8) {
            const dgl_mstack *s = &dgl_gl.prog_mat[which - DGL_PM_PROG0];
            return &s->stack[s->depth - 1];
        }
        {
            const dgl_mstack *s = dgl_tex_mstack(which - DGL_PM_TEX0);     /* (D8: sets 2-7 too) */
            return &s->stack[s->depth - 1];
        }
    }
}

static void copy4(float v[4], const float *s) { v[0] = s[0], v[1] = s[1], v[2] = s[2], v[3] = s[3]; }

static const float *mat_attr(const dgl_material *m, int c)
{
    return c == 0 ? m->ambient : c == 1 ? m->diffuse : c == 2 ? m->specular : m->emission;
}

static const float *light_attr(const dgl_light *l, int c) { return c == 0 ? l->ambient : c == 1 ? l->diffuse : l->specular; }

void dgl_pconst_eval(const dgl_pconst *k, float v[4])
{
    int i;
    switch (k->kind) {
    case DGL_PK_MATRIX: {
        /* (column-major: M(r, c) = m[c * 4 + r]; a transpose's row r is M's column r) */
        const dgl_mat4 *m = matrix_of(k->a);
        dgl_mat4 inv;
        if (k->b & 1) {
            dgl_mat_inverse(&inv, m);
            m = &inv;
        }
        for (i = 0; i < 4; i++)
            v[i] = (k->b & 2) ? m->m[k->c * 4 + i] : m->m[i * 4 + k->c];
        break;
    }
    case DGL_PK_NORMAL_MATRIX: {
        float nm[3][3];
        dgl_normal_matrix(nm);
        v[0] = nm[k->c][0], v[1] = nm[k->c][1], v[2] = nm[k->c][2], v[3] = 0.0f;
        break;
    }
    case DGL_PK_LIGHT: {
        const dgl_light *l = &dgl_gl.light[k->a & 7];
        if (k->b <= 2)
            copy4(v, light_attr(l, k->b));
        else if (k->b == 3)
            copy4(v, l->position);
        else if (k->b == 4)
            v[0] = l->att[0], v[1] = l->att[1], v[2] = l->att[2], v[3] = l->spot_exp;
        else if (k->b == 5) {
            const float sd = mga_sqrtf(l->spot_dir[0] * l->spot_dir[0] + l->spot_dir[1] * l->spot_dir[1] +
                                       l->spot_dir[2] * l->spot_dir[2]);
            for (i = 0; i < 3; i++)                 /* (c 1: ARB's spot.direction, as GL keeps it) */
                v[i] = k->c ? l->spot_dir[i] : sd > 0 ? l->spot_dir[i] / sd : 0.0f;
            v[3] = mga_cosf(l->spot_cutoff * 3.14159265358979f / 180.0f);
        } else if (l->position[3] == 0) {   /* (light.c's: a direction, normalised) */
            float d = mga_sqrtf(l->position[0] * l->position[0] + l->position[1] * l->position[1] +
                                l->position[2] * l->position[2]);
            d = d > 0 ? 1.0f / d : 0.0f;
            for (i = 0; i < 3; i++)
                v[i] = l->position[i] * d;
            v[3] = 0.0f;
        } else {
            for (i = 0; i < 3; i++)
                v[i] = l->position[i] / l->position[3];
            v[3] = 1.0f;
        }
        break;
    }
    case DGL_PK_LIGHTPROD: {
        const float *lc = light_attr(&dgl_gl.light[k->a & 7], k->c), *mc = mat_attr(&dgl_gl.material[k->b & 1], k->c);
        for (i = 0; i < 3; i++)
            v[i] = lc[i] * mc[i];
        v[3] = mc[3];
        break;
    }
    case DGL_PK_LIGHTMODEL:
        if (k->a == 0)
            copy4(v, dgl_gl.light_model_ambient);
        else {
            const dgl_material *m = &dgl_gl.material[k->b & 1];
            for (i = 0; i < 3; i++)
                v[i] = m->emission[i] + dgl_gl.light_model_ambient[i] * m->ambient[i];
            v[3] = m->diffuse[3];
        }
        break;
    case DGL_PK_MATERIAL: {
        const dgl_material *m = &dgl_gl.material[k->b & 1];
        if (k->c == 4)
            v[0] = m->shininess, v[1] = v[2] = 0.0f, v[3] = 1.0f;
        else
            copy4(v, mat_attr(m, k->c));
        break;
    }
    case DGL_PK_TEXGEN: {
        const dgl_texgen *g = &dgl_gl.texgen[k->a & 1][k->c & 3];
        copy4(v, k->b ? g->object : g->eye);
        break;
    }
    case DGL_PK_FOG:
        if (k->a == 0)
            copy4(v, dgl_gl.fog_color);
        else {
            v[0] = dgl_gl.fog_density, v[1] = dgl_gl.fog_start, v[2] = dgl_gl.fog_end;
            v[3] = dgl_gl.fog_end != dgl_gl.fog_start ? 1.0f / (dgl_gl.fog_end - dgl_gl.fog_start) : 0.0f;
        }
        break;
    case DGL_PK_CLIP:
        copy4(v, dgl_gl.clip_plane[k->a % 6]);
        break;
    case DGL_PK_PROG_ENV:
        copy4(v, dgl_gl.prog_env[k->a & 1][k->b < 96 ? k->b : 0]);
        break;
    case DGL_PK_PROG_LOCAL:
        if (dgl_gl.prog_local[k->a & 1] && k->b < 96)
            copy4(v, dgl_gl.prog_local[k->a & 1][k->b]);
        else
            v[0] = v[1] = v[2] = v[3] = 0.0f;
        break;
    case DGL_PK_LIGHTHALF: {
        /* (ARB_vertex_program: the infinite viewer's half-angle vector, normalise(L + (0, 0, 1)), L the light's
         * direction normalised (a positional light's position taken as a direction, as the spec's table has it)) */
        const dgl_light *l = &dgl_gl.light[k->a & 7];
        float h[3], d = mga_sqrtf(l->position[0] * l->position[0] + l->position[1] * l->position[1] +
                                  l->position[2] * l->position[2]);
        d = d > 0 ? 1.0f / d : 0.0f;
        h[0] = l->position[0] * d, h[1] = l->position[1] * d, h[2] = l->position[2] * d + 1.0f;
        d = mga_sqrtf(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]);
        d = d > 0 ? 1.0f / d : 0.0f;
        v[0] = h[0] * d, v[1] = h[1] * d, v[2] = h[2] * d, v[3] = 1.0f;
        break;
    }
    case DGL_PK_POINT:
        if (k->a == 0)
            v[0] = dgl_gl.point_size, v[1] = dgl_gl.point_min, v[2] = dgl_gl.point_max, v[3] = dgl_gl.point_fade;
        else
            v[0] = dgl_gl.point_att[0], v[1] = dgl_gl.point_att[1], v[2] = dgl_gl.point_att[2], v[3] = 1.0f;
        break;
    case DGL_PK_TEXENV:
        copy4(v, dgl_gl.texenv_color[k->a & 15]);
        break;
    case DGL_PK_DEPTH:
        v[0] = (float)dgl_gl.depth_near, v[1] = (float)dgl_gl.depth_far;
        v[2] = (float)(dgl_gl.depth_far - dgl_gl.depth_near), v[3] = 1.0f;
        break;
    default:
        break;
    }
}

unsigned dgl_pconst_groups(const dgl_pconst *k)
{
    switch (k->kind) {
    case DGL_PK_MATRIX:
        return k->a == DGL_PM_MV ? 1u << DGL_CG_MV : k->a == DGL_PM_PROJ ? 1u << DGL_CG_PROJ
             : k->a == DGL_PM_MVP ? (1u << DGL_CG_MV) | (1u << DGL_CG_PROJ)
             : k->a >= DGL_PM_PROG0 ? 1u << DGL_CG_PROGRAM : 1u << DGL_CG_TEX;
    case DGL_PK_NORMAL_MATRIX: return 1u << DGL_CG_MV;
    case DGL_PK_LIGHT: case DGL_PK_LIGHTPROD: case DGL_PK_LIGHTMODEL: case DGL_PK_MATERIAL: return 1u << DGL_CG_LIGHT;
    case DGL_PK_TEXGEN: return 1u << DGL_CG_TEXGEN;
    case DGL_PK_FOG: return 1u << DGL_CG_FOG;
    case DGL_PK_CLIP: return 1u << DGL_CG_CLIP;
    case DGL_PK_LIGHTHALF: return 1u << DGL_CG_LIGHT;
    case DGL_PK_PROG_ENV: case DGL_PK_PROG_LOCAL: case DGL_PK_POINT: case DGL_PK_TEXENV: case DGL_PK_DEPTH:
        return 1u << DGL_CG_PROGRAM;           /* (their setters bump it) */
    default: return 0;
    }
}

int dgl_ptable_update(dgl_ptable *t, int *lo, int *hi)
{
    unsigned moved = 0;
    int g, i, n = 0;
    *lo = t->n, *hi = -1;
    for (g = 0; g < DGL_CG_COUNT; g++)
        if (!t->valid || t->gen[g] != dgl_cgen[g])
            moved |= 1u << g;
    if (!moved && t->valid)
        return 0;
    for (i = 0; i < t->n; i++) {
        float v[4];
        const unsigned gr = dgl_pconst_groups(&t->src[i]);
        if (!(gr & moved) && (t->valid || !gr))
            continue;
        if (!gr) {                      /* (a literal, first time: its value is already there) */
            if (i < *lo) *lo = i;
            if (i > *hi) *hi = i;
            n++;
            continue;
        }
        dgl_pconst_eval(&t->src[i], v);
        if (!t->valid || memcmp(v, t->v[i], sizeof v)) {
            memcpy(t->v[i], v, sizeof v);
            if (i < *lo) *lo = i;
            if (i > *hi) *hi = i;
            n++;
        }
    }
    memcpy(t->gen, dgl_cgen, sizeof t->gen);
    t->valid = 1;
    return n;
}

/* ---- The key -------------------------------------------------------------------------------------------------- */

static int tg_mode(GLenum m)
{
    switch (m) {
    case GL_OBJECT_LINEAR: return 0;
    case GL_EYE_LINEAR: return 1;
    case GL_SPHERE_MAP: return 2;
    case GL_NORMAL_MAP_ARB: return 3;
    default: return 4;                  /* GL_REFLECTION_MAP_ARB */
    }
}

void dgl_ffv_key_make(dgl_ffv_key *k)
{
    int i, u, c;
    memset(k, 0, sizeof *k);
    k->normalize = (uint8_t)(dgl_gl.normalize || dgl_gl.rescale_normal);
    if (dgl_gl.lighting) {
        k->lighting = 1;
        k->two_side = (uint8_t)(dgl_gl.light_two_side != 0);
        k->local_viewer = (uint8_t)(dgl_gl.light_local_viewer != 0);
        if (dgl_gl.color_material) {
            switch (dgl_gl.color_material_mode) {
            case GL_AMBIENT: k->cm_mode = 1; break;
            case GL_DIFFUSE: k->cm_mode = 2; break;
            case GL_SPECULAR: k->cm_mode = 4; break;
            case GL_EMISSION: k->cm_mode = 5; break;
            default: k->cm_mode = 3; break;
            }
            k->cm_faces = dgl_gl.color_material_face == GL_FRONT ? 1 : dgl_gl.color_material_face == GL_BACK ? 2 : 3;
        }
        for (i = 0; i < 8; i++) {
            const dgl_light *l = &dgl_gl.light[i];
            if (!l->enabled)
                continue;
            k->light[k->nlights] = (uint8_t)i;
            k->light_kind[k->nlights] = (uint8_t)((l->position[3] != 0 ? 1 : 0) | (l->spot_cutoff != 180.0f ? 2 : 0) |
                                                  (l->att[0] != 1 || l->att[1] != 0 || l->att[2] != 0 ? 4 : 0) |
                                                  (l->spot_exp == 0 ? 8 : 0));
            k->nlights++;
        }
        k->shine_zero = (uint8_t)((dgl_gl.material[0].shininess == 0 ? 1 : 0) |
                                  (dgl_gl.material[1].shininess == 0 ? 2 : 0));
    }
    k->units = 2;
    for (u = 0; u < 2; u++) {
        k->texgen_on[u] = (uint8_t)dgl_gl.texgen_on[u];
        for (c = 0; c < 4; c++)
            if (k->texgen_on[u] >> c & 1u)
                k->texgen_mode[u][c] = (uint8_t)tg_mode(dgl_gl.texgen[u][c].mode);
        k->tex_matrix[u] = (uint8_t)!(u ? dgl_gl.tex1_identity : dgl_gl.tex_identity);
    }
    k->texr_used = (uint8_t)(dgl_gl.texr_used != 0);
    k->texq = (uint8_t)(dgl_gl.fp_enabled && dgl_gl.tq_used);
    k->fog = (uint8_t)(!dgl_gl.fog ? 0 : dgl_gl.fog_src == GL_FOG_COORDINATE_EXT ? 2 : 1);
    k->clip = (uint8_t)dgl_gl.clip_enabled;
}

/* ---- The program ---------------------------------------------------------------------------------------------- */

typedef struct {
    pir_prog *p;
    dgl_ptable *t;
    int bad;
} ffb;

static pir_src K(ffb *b, int kind, int a, int bb, int c)
{
    int i = dgl_ptable_add(b->t, kind, a, bb, c);
    if (i < 0)
        b->bad = 1, i = 0;
    return pir_s(PIR_CONST, i);
}

/* (out of line, a call each: what that saves in the generator pays for the cache's code below, so progff.o's code
 * stays main's size and no later object's code moves) */
static MGA_NOINLINE pir_src LIT(ffb *b, float x, float y, float z, float w)
{
    int i = dgl_ptable_literal(b->t, x, y, z, w);
    if (i < 0)
        b->bad = 1, i = 0;
    return pir_s(PIR_CONST, i);
}

static pir_src T(int t) { return pir_s(PIR_TEMP, t); }
static pir_src X(pir_src s) { return pir_scalar(s, PIR_X); }
static pir_src NONE(void) { return pir_s(PIR_NONE, 0); }
static pir_dst DT(int t, unsigned m) { return pir_d(PIR_TEMP, t, m); }
static pir_dst DO(int o, unsigned m) { return pir_d(PIR_OUTPUT, o, m); }

static void E(ffb *b, int op, pir_dst d, pir_src a, pir_src s1, pir_src s2)
{
    if (pir_emit(b->p, op, d, a, s1, s2) < 0)
        b->bad = 1;
}

static void ES(ffb *b, int op, pir_dst d, pir_src a, pir_src s1, pir_src s2)
{
    if (pir_emit_sat(b->p, op, d, a, s1, s2) < 0)
        b->bad = 1;
}

/* (GL_EXT_fog_coord, out of line and after all other code) result.fogcoord.x = vertex.fogcoord.x */
static DGL_COLD void fog_coord_out(ffb *b)
{
    E(b, PIR_MOV, DO(PIR_VO_FOGC, 1), X(pir_s(PIR_INPUT, PIR_VI_FOG)), NONE(), NONE());
}

/* Does colour material put the vertex's colour in place of attribute c (0 ambient, 1 diffuse, 2 specular,
 * 3 emission) of face f? */
static int cm_on(const dgl_ffv_key *k, int c, int f)
{
    static const uint8_t attrs[6] = { 0, 1, 2, 3, 4, 8 };   /* (cm_mode: the attributes, a bit each) */
    return k->cm_mode && (k->cm_faces >> f & 1u) && (attrs[k->cm_mode] >> c & 1u);
}

/* One face's lit colour into output o: light.c's shade() over the key's lights */
static void light_face(ffb *b, const dgl_ffv_key *k, int f, pir_src n, int pel, int vn, int o)
{
    const pir_src col = pir_s(PIR_INPUT, PIR_VI_COL0), zero = LIT(b, 0, 0, 0, 0);
    const int C = pir_temp(b->p);
    int i;
    /* the scene: emission + the model's ambient x the material's ambient */
    if (cm_on(k, 0, f) || cm_on(k, 3, f))
        E(b, PIR_MAD, DT(C, 7), K(b, DGL_PK_LIGHTMODEL, 0, 0, 0),
          cm_on(k, 0, f) ? col : K(b, DGL_PK_MATERIAL, 0, f, 0), cm_on(k, 3, f) ? col : K(b, DGL_PK_MATERIAL, 0, f, 3));
    else
        E(b, PIR_MOV, DT(C, 7), K(b, DGL_PK_LIGHTMODEL, 1, f, 0), NONE(), NONE());
    for (i = 0; i < k->nlights; i++) {
        const int li = k->light[i], kind = k->light_kind[i];
        pir_src L, fs = zero, prod[3];
        int have_f = 0, c, ndl, don, term, g;
        if (kind & 1) {                 /* positional: towards it from the vertex, normalised; its attenuation */
            const int lt = pir_temp(b->p), d2 = pir_temp(b->p), rs = pir_temp(b->p);
            E(b, PIR_ADD, DT(lt, 7), K(b, DGL_PK_LIGHT, li, 6, 0), pir_neg(T(pel)), NONE());
            E(b, PIR_DP3, DT(d2, 1), T(lt), T(lt), NONE());
            E(b, PIR_RSQ, DT(rs, 1), X(T(d2)), NONE(), NONE());
            if (kind & 4) {             /* 1 / (k0 + k1 d + k2 d^2), d = d^2 / sqrt(d^2) */
                const pir_src att = K(b, DGL_PK_LIGHT, li, 4, 0);
                const int d = pir_temp(b->p), a = pir_temp(b->p);
                E(b, PIR_MUL, DT(d, 1), X(T(d2)), X(T(rs)), NONE());
                E(b, PIR_MAD, DT(a, 1), pir_scalar(att, PIR_Z), X(T(d2)), X(att));
                E(b, PIR_MAD, DT(a, 1), pir_scalar(att, PIR_Y), X(T(d)), X(T(a)));
                E(b, PIR_RCP, DT(a, 1), X(T(a)), NONE(), NONE());
                fs = X(T(a)), have_f = 1;
            }
            E(b, PIR_MUL, DT(lt, 7), T(lt), X(T(rs)), NONE());
            L = T(lt);
        } else
            L = K(b, DGL_PK_LIGHT, li, 6, 0);
        if (kind & 2) {                 /* the spotlight: (cos >= cos cutoff) x max(cos, 0)^exponent */
            const pir_src spot = K(b, DGL_PK_LIGHT, li, 5, 0);
            const int cs = pir_temp(b->p), s = pir_temp(b->p);
            E(b, PIR_DP3, DT(cs, 1), pir_neg(L), spot, NONE());
            E(b, PIR_SGE, DT(s, 1), X(T(cs)), pir_scalar(spot, PIR_W), NONE());
            if (!(kind & 8)) {
                E(b, PIR_MAX, DT(cs, 1), X(T(cs)), X(zero), NONE());
                E(b, PIR_POW, DT(cs, 1), X(T(cs)), pir_scalar(K(b, DGL_PK_LIGHT, li, 4, 0), PIR_W), NONE());
                E(b, PIR_MUL, DT(s, 1), X(T(s)), X(T(cs)), NONE());
            }
            if (have_f)
                E(b, PIR_MUL, DT(s, 1), X(T(s)), fs, NONE());
            fs = X(T(s)), have_f = 1;
        }
        for (c = 0; c < 3; c++)         /* light x material: the vertex's colour in place where colour material says */
            if (cm_on(k, c, f)) {
                const int t = pir_temp(b->p);
                E(b, PIR_MUL, DT(t, 7), K(b, DGL_PK_LIGHT, li, c, 0), col, NONE());
                prod[c] = T(t);
            } else
                prod[c] = K(b, DGL_PK_LIGHTPROD, li, f, c);
        if (have_f)                     /* the ambient, whatever n.L */
            E(b, PIR_MAD, DT(C, 7), fs, prod[0], T(C));
        else
            E(b, PIR_ADD, DT(C, 7), prod[0], T(C), NONE());
        ndl = pir_temp(b->p), don = pir_temp(b->p), term = pir_temp(b->p);
        E(b, PIR_DP3, DT(ndl, 1), n, L, NONE());
        E(b, PIR_SLT, DT(don, 1), X(zero), X(T(ndl)), NONE());
        E(b, PIR_MUL, DT(term, 7), prod[1], X(T(ndl)), NONE());
        if (k->shine_zero >> f & 1u)    /* (n.h)^0: 1 */
            E(b, PIR_ADD, DT(term, 7), prod[2], T(term), NONE());
        else {
            const int h = pir_temp(b->p), hh = pir_temp(b->p), ndh = pir_temp(b->p);
            if (k->local_viewer)
                E(b, PIR_ADD, DT(h, 7), L, pir_neg(T(vn)), NONE());
            else
                E(b, PIR_ADD, DT(h, 7), L, LIT(b, 0, 0, 1, 0), NONE());
            E(b, PIR_DP3, DT(hh, 1), T(h), T(h), NONE());
            E(b, PIR_RSQ, DT(hh, 1), X(T(hh)), NONE(), NONE());
            E(b, PIR_DP3, DT(ndh, 1), n, T(h), NONE());
            E(b, PIR_MUL, DT(ndh, 1), X(T(ndh)), X(T(hh)), NONE());
            E(b, PIR_MAX, DT(ndh, 1), X(T(ndh)), X(zero), NONE());
            E(b, PIR_POW, DT(ndh, 1), X(T(ndh)), X(K(b, DGL_PK_MATERIAL, 0, f, 4)), NONE());
            E(b, PIR_MAD, DT(term, 7), prod[2], X(T(ndh)), T(term));
        }
        g = don;
        if (have_f) {
            g = pir_temp(b->p);
            E(b, PIR_MUL, DT(g, 1), X(T(don)), fs, NONE());
        }
        E(b, PIR_MAD, DT(C, 7), T(term), X(T(g)), T(C));
    }
    ES(b, PIR_MOV, DO(o, 7), T(C), NONE(), NONE());
    ES(b, PIR_MOV, DO(o, 8), cm_on(k, 1, f) ? col : K(b, DGL_PK_LIGHTMODEL, 1, f, 0), NONE(), NONE());
}

int dgl_ffv_build(const dgl_ffv_key *k, pir_prog *p, dgl_ptable *t)
{
    ffb b;
    const pir_src pos = pir_s(PIR_INPUT, PIR_VI_POS);
    int r, u, c, pe = -1, pel = -1, vn = -1, ne = -1, rr = -1, need_pe = 0, need_pel = 0, need_ne = 0, need_rr = 0;
    memset(t, 0, sizeof *t);
    pir_init(p, PIR_VERTEX);
    b.p = p, b.t = t, b.bad = 0;
    /* what the vertex needs: its eye position (lighting from positions, a local viewer, eye-linear, sphere and
     * reflection coordinates, clip planes), its eye normal (lighting, normal, sphere and reflection coordinates) */
    if (k->lighting) {
        need_ne = 1;
        for (r = 0; r < k->nlights; r++)
            need_pel |= k->light_kind[r] & 1;
        need_pel |= k->local_viewer;
    }
    for (u = 0; u < k->units && u < 2; u++)
        for (c = 0; c < 4; c++)
            if (k->texgen_on[u] >> c & 1u) {
                need_pe |= k->texgen_mode[u][c] != 0 && k->texgen_mode[u][c] != 3;
                need_ne |= k->texgen_mode[u][c] >= 2;
                need_rr |= k->texgen_mode[u][c] == 2 || k->texgen_mode[u][c] == 4;
            }
    need_pe |= need_pel || k->clip;
    for (r = 0; r < 4; r++)             /* the clip position */
        E(&b, PIR_DP4, DO(PIR_VO_HPOS, 1u << r), pos, K(&b, DGL_PK_MATRIX, DGL_PM_MVP, 0, r), NONE());
    if (need_pe) {
        pe = pir_temp(p);
        for (r = 0; r < 4; r++)
            E(&b, PIR_DP4, DT(pe, 1u << r), pos, K(&b, DGL_PK_MATRIX, DGL_PM_MV, 0, r), NONE());
    }
    if (need_ne) {                      /* light.c's: the normal matrix, then normalised where GL says */
        ne = pir_temp(p);
        for (r = 0; r < 3; r++)
            E(&b, PIR_DP3, DT(ne, 1u << r), pir_s(PIR_INPUT, PIR_VI_NORMAL), K(&b, DGL_PK_NORMAL_MATRIX, 0, 0, r), NONE());
        if (k->normalize) {
            const int l = pir_temp(p);
            E(&b, PIR_DP3, DT(l, 1), T(ne), T(ne), NONE());
            E(&b, PIR_RSQ, DT(l, 1), X(T(l)), NONE(), NONE());
            E(&b, PIR_MUL, DT(ne, 7), T(ne), X(T(l)), NONE());
        }
    }
    if (need_pel) {
        /* light.c divides the eye position by its w unless w is 0 or 1: f = z + (1 - z) / (w + z), z = (w == 0) */
        const int z = pir_temp(p), q = pir_temp(p);
        pel = pir_temp(p);
        E(&b, PIR_ABS, DT(z, 1), pir_scalar(T(pe), PIR_W), NONE(), NONE());
        E(&b, PIR_SGE, DT(z, 1), pir_neg(X(T(z))), X(LIT(&b, 0, 0, 0, 0)), NONE());
        E(&b, PIR_ADD, DT(q, 1), pir_scalar(T(pe), PIR_W), X(T(z)), NONE());
        E(&b, PIR_RCP, DT(q, 1), X(T(q)), NONE(), NONE());
        E(&b, PIR_MAD, DT(q, 1), pir_neg(X(T(z))), X(T(q)), X(T(q)));
        E(&b, PIR_ADD, DT(q, 1), X(T(q)), X(T(z)), NONE());
        E(&b, PIR_MUL, DT(pel, 7), T(pe), X(T(q)), NONE());
        if (k->local_viewer) {          /* the direction to the viewer's opposite: pel normalised */
            vn = pir_temp(p);
            E(&b, PIR_DP3, DT(vn, 1), T(pel), T(pel), NONE());
            E(&b, PIR_RSQ, DT(vn, 1), X(T(vn)), NONE(), NONE());
            E(&b, PIR_MUL, DT(vn, 7), T(pel), X(T(vn)), NONE());
        }
    }
    if (k->lighting) {
        light_face(&b, k, 0, T(ne), pel, vn, PIR_VO_COL0);
        if (k->two_side)
            light_face(&b, k, 1, pir_neg(T(ne)), pel, vn, PIR_VO_BCOL0);
    } else
        E(&b, PIR_MOV, DO(PIR_VO_COL0, 15), pir_s(PIR_INPUT, PIR_VI_COL0), NONE(), NONE());
    if (need_rr) {                      /* texgen.c's reflection: u - 2 n (n . u), u the eye position normalised */
        const int uu = pir_temp(p), d = pir_temp(p);
        rr = pir_temp(p);
        E(&b, PIR_DP3, DT(uu, 8), T(pe), T(pe), NONE());
        E(&b, PIR_RSQ, DT(uu, 8), pir_scalar(T(uu), PIR_W), NONE(), NONE());
        E(&b, PIR_MUL, DT(uu, 7), T(pe), pir_scalar(T(uu), PIR_W), NONE());
        E(&b, PIR_DP3, DT(d, 1), T(ne), T(uu), NONE());
        E(&b, PIR_MUL, DT(d, 1), X(T(d)), X(LIT(&b, -2, 0, 0, 0)), NONE());
        E(&b, PIR_MAD, DT(rr, 7), T(ne), X(T(d)), T(uu));
    }
    for (u = 0; u < k->units && u < 2; u++) {
        /* vertex.c's: (s, t, r if given else 0, 1), the enabled coordinates generated, then the texture matrix */
        const pir_src in = pir_sw(pir_s(PIR_INPUT, PIR_VI_TEX0 + u), PIR_X, PIR_Y, k->texr_used ? PIR_Z : PIR_ZERO,
                                  k->texq ? PIR_W : PIR_ONE);
        pir_src tc = in;
        if (k->texgen_on[u]) {
            const int g = pir_temp(p);
            int sphere = -1;
            E(&b, PIR_MOV, DT(g, 15), in, NONE(), NONE());
            for (c = 0; c < 4; c++) {
                if (!(k->texgen_on[u] >> c & 1u))
                    continue;
                switch (k->texgen_mode[u][c]) {
                case 0: E(&b, PIR_DP4, DT(g, 1u << c), pos, K(&b, DGL_PK_TEXGEN, u, 1, c), NONE()); break;
                case 1: E(&b, PIR_DP4, DT(g, 1u << c), T(pe), K(&b, DGL_PK_TEXGEN, u, 0, c), NONE()); break;
                case 3: E(&b, PIR_MOV, DT(g, 1u << c), T(ne), NONE(), NONE()); break;
                case 4: E(&b, PIR_MOV, DT(g, 1u << c), T(rr), NONE(), NONE()); break;
                default:                /* sphere: r / (2 sqrt(rx^2 + ry^2 + (rz + 1)^2)) + 0.5 */
                    if (sphere < 0) {
                        sphere = pir_temp(p);
                        E(&b, PIR_ADD, DT(sphere, 7), T(rr), LIT(&b, 0, 0, 1, 0), NONE());
                        E(&b, PIR_DP3, DT(sphere, 8), T(sphere), T(sphere), NONE());
                        E(&b, PIR_RSQ, DT(sphere, 8), pir_scalar(T(sphere), PIR_W), NONE(), NONE());
                        E(&b, PIR_MUL, DT(sphere, 8), pir_scalar(T(sphere), PIR_W), X(LIT(&b, 0.5f, 0, 0, 0)), NONE());
                    }
                    E(&b, PIR_MAD, DT(g, 1u << c), T(rr), pir_scalar(T(sphere), PIR_W), X(LIT(&b, 0.5f, 0, 0, 0)));
                    break;
                }
            }
            tc = T(g);
        }
        if (k->tex_matrix[u] || k->texgen_on[u])
            for (r = 0; r < 4; r++)
                E(&b, PIR_DP4, DO(PIR_VO_TEX0 + u, 1u << r), tc, K(&b, DGL_PK_MATRIX, DGL_PM_TEX0 + u, 0, r), NONE());
        else
            E(&b, PIR_MOV, DO(PIR_VO_TEX0 + u, 15), tc, NONE(), NONE());
    }
    if (k->fog == 2)                    /* (GL_EXT_fog_coord) the vertex's own coordinate, as vertex.c's */
        fog_coord_out(&b);
    else if (k->fog)                    /* vertex.c's eye distance: -z_eye */
        E(&b, PIR_DP4, DO(PIR_VO_FOGC, 1), pos, pir_neg(K(&b, DGL_PK_MATRIX, DGL_PM_MV, 0, 2)), NONE());
    for (c = 0; c < 6; c++)             /* the planes' distances, in eye coordinates */
        if (k->clip >> c & 1u)
            E(&b, PIR_DP4, DO(PIR_VO_CLIP0 + c, 1), T(pe), K(&b, DGL_PK_CLIP, c, 0, 0), NONE());
    if (b.bad)
        return -1;
    pir_alloc_temps(p);
    return 0;
}

/* ---- The cache ------------------------------------------------------------------------------------------------ */

/* 16 programs by key, the least recently used one made again for a new key. A frame's draws come in runs of one
 * state, so the run's own program is looked at first (one key compared, as a draw's first compare was before); a new
 * run's program is found or made out of line. Four entries thrashed with Fifth Wheel's shadow maps: its
 * frame at HIGH goes through 7 keys in turn (the world, the depth pass's plain and glossy casters, the map's receivers
 * by eye-linear S, T, R and Q through the texture matrix, the lit vehicles plain and glossy, the plain textured rest),
 * at ULTRA 9 with the mirror, and the least recently used of 4 was always the one wanted next: 4.7 programs made a
 * frame on the 7600 GT and the X1650 Pro, each one a card's compile (gl/docs/dx9.md, "The fixed function's program
 * caches"; test_ffvcache replays those frames). An entry (37 KB: its pir program and constant table) is allocated at
 * its first use: programs' cards and the soft renderer's programs only, as many as a game's states take. */
#define FFV_ENTRIES 16
typedef struct {
    dgl_ffv_entry e;
    unsigned used;                      /* (ffv_clock when it last became the current one) */
    int live;                           /* (its program made: a key whose program doesn't fit is kept, not live, and
                                           not made again) */
} ffv_slot;
static ffv_slot *ffv[FFV_ENTRIES];
static ffv_slot *ffv_cur;               /* (the last one found: live) */
static unsigned ffv_clock;
unsigned long dgl_ffv_built;            /* (DGL-TNLSTAT: the programs made, each a new serial: a card's compile) */

/* Are two keys the same: word by word, unrolled (DJGPP's memcmp goes a byte at a time: 41 bytes a draw before) */
typedef uint32_t ffv_word __attribute__((may_alias, aligned(1)));
static inline int key_same(const dgl_ffv_key *a, const dgl_ffv_key *b)
{
    const ffv_word *x = (const ffv_word *)a, *y = (const ffv_word *)b;
    unsigned d = 0, i;
#pragma GCC unroll 16
    for (i = 0; i < sizeof *a / 4; i++)
        d |= x[i] ^ y[i];
    for (i = sizeof *a & ~3u; i < sizeof *a; i++)
        d |= (unsigned)(((const uint8_t *)a)[i] ^ ((const uint8_t *)b)[i]);
    return !d;
}

/* k's program made in an empty entry (they fill in order) or else the least recently used one; NULL when it can't be
 * made */
static MGA_NOINLINE ffv_slot *ffv_make(const dgl_ffv_key *k)
{
    ffv_slot *s = NULL;
    int i;
    for (i = 0; i < FFV_ENTRIES; i++) {
        if (!ffv[i]) {                  /* (no memory for another: the least recently used of those there are) */
            if ((ffv[i] = (ffv_slot *)calloc(1, sizeof *ffv[i])) != NULL)
                s = ffv[i];
            break;
        }
        if (!s || ffv[i]->used < s->used)
            s = ffv[i];
    }
    if (!s)
        return NULL;
    if (s == ffv_cur)
        ffv_cur = NULL;
    s->e.key = *k;
    s->live = dgl_ffv_build(k, &s->e.prog, &s->e.table) == 0;
    s->e.serial = (unsigned)++dgl_ffv_built;
    return s->live ? s : NULL;
}

/* The program for k when it isn't the current one: one of the entries, or made (NULL when it can't be) */
static MGA_NOINLINE ffv_slot *ffv_find(const dgl_ffv_key *k)
{
    ffv_slot *s = NULL;
    int i;
    for (i = 0; i < FFV_ENTRIES; i++)
        if (ffv[i] && key_same(&ffv[i]->e.key, k)) {
            if (!ffv[i]->live)
                return NULL;
            s = ffv[i];
            break;
        }
    if (!s && !(s = ffv_make(k)))
        return NULL;
    s->used = ++ffv_clock;
    ffv_cur = s;
    return s;
}

const dgl_ffv_entry *dgl_ffv_current(int *lo, int *hi)
{
    dgl_ffv_key k;
    ffv_slot *s = ffv_cur;
    dgl_ffv_key_make(&k);
    if ((!s || !key_same(&s->e.key, &k)) && !(s = ffv_find(&k)))
        return NULL;
    dgl_ptable_update(&s->e.table, lo, hi);
    return &s->e;
}
