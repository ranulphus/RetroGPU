/* vertex.c - vertex arrays, immediate mode and primitive assembly
 * (PRD §6.1, D6). Both paths produce the same stream: each vertex is
 * fetched, transformed to clip coordinates, and primitives are cut into
 * triangles, lines and points for the sinks (emit.c on the card; unit
 * tests capture them). */
#include "gl_state.h"
#include "gl_draw.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

dgl_sinks dgl_sink;
#ifdef MGA_PROF
dgl_pcount_t dgl_pcount;
#endif

/* ---- Array pointers ------------------------------------------------------ */
static int set_array(dgl_array *a, GLint size, GLenum type, GLsizei stride, const GLvoid *p, int min_size,
                     const GLenum *types)
{
    int i;
    if (size < min_size || size > 4 || stride < 0) { dgl_gl_error(GL_INVALID_VALUE); return 0; }
    for (i = 0; types[i] && types[i] != type; i++)
        ;
    if (!types[i]) { dgl_gl_error(GL_INVALID_ENUM); return 0; }
    a->size = size; a->type = type; a->stride = stride; a->ptr = p;
    a->buf = dgl_array_buffer();            /* p is an offset into it, if any (buffer.c) */
    return 1;
}

void dgl_arrays_forget_buffer(const dgl_buffer *b)
{
    dgl_array *a[6] = { &dgl_gl.va, &dgl_gl.ca, &dgl_gl.ta, &dgl_gl.ta1, &dgl_gl.na, &dgl_gl.fca };
    int i;
    for (i = 0; i < 6; i++)
        if (a[i]->buf == b) {
            a[i]->buf = NULL;
            a[i]->ptr = NULL;
        }
}

static const GLenum pos_types[] = { GL_FLOAT, GL_DOUBLE, GL_SHORT, GL_INT, 0 };
static const GLenum col_types[] = { GL_UNSIGNED_BYTE, GL_FLOAT, GL_DOUBLE, 0 };
static const GLenum nrm_types[] = { GL_BYTE, GL_SHORT, GL_INT, GL_FLOAT, GL_DOUBLE, 0 };

void APIENTRY glVertexPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *p)
{ set_array(&dgl_gl.va, size, type, stride, p, 2, pos_types); }
void APIENTRY glColorPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *p)
{ set_array(&dgl_gl.ca, size, type, stride, p, 3, col_types); }
/* A coordinate set's array: units 0 and 1's for the fixed function, D8's sets 2-7 for programs */
dgl_array *dgl_tc_array(int set)
{
    return set <= 0 ? &dgl_gl.ta : set == 1 ? &dgl_gl.ta1
         : &dgl_gl.tax[set < DGL_COORD_SETS ? set - 2 : DGL_COORD_SETS - 3];
}

void APIENTRY glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const GLvoid *p)
{
    if (set_array(dgl_tc_array(dgl_gl.client_unit), size, type, stride, p, 1, pos_types) && size >= 3 &&
        dgl_gl.client_unit < 2) {
        dgl_gl.texr_used = 1;
        if (size == 4 && !(dgl_gl.proj_ok & 2))
            dgl_texq_given();                   /* (texq.c: its q divided at each pixel) */
    }
}
void APIENTRY glNormalPointer(GLenum type, GLsizei stride, const GLvoid *p)
{
    if (set_array(&dgl_gl.na, 3, type, stride, p, 3, nrm_types))
        dgl_gl.nrm_used = 1;
}

static dgl_array *client_array(GLenum a)
{
    switch (a) {
    case GL_VERTEX_ARRAY: return &dgl_gl.va;
    case GL_COLOR_ARRAY: return &dgl_gl.ca;
    case GL_TEXTURE_COORD_ARRAY: return dgl_tc_array(dgl_gl.client_unit);
    case GL_NORMAL_ARRAY: return &dgl_gl.na;
    case GL_FOG_COORDINATE_ARRAY_EXT: return dgl_gl.ext_fogc ? &dgl_gl.fca : NULL;    /* (fogcoord.c's) */
    default: return NULL;
    }
}

void APIENTRY glEnableClientState(GLenum a)
{
    dgl_array *p = client_array(a);
    if (p) p->enabled = 1;
    else dgl_gl_error(GL_INVALID_ENUM);
}

void APIENTRY glDisableClientState(GLenum a)
{
    dgl_array *p = client_array(a);
    if (p) p->enabled = 0;
    else dgl_gl_error(GL_INVALID_ENUM);
}

/* ---- Fetch ------------------------------------------------------------ */
static int type_size(GLenum t)
{
    switch (t) {
    case GL_UNSIGNED_BYTE: case GL_BYTE: return 1;
    case GL_SHORT: return 2;
    case GL_DOUBLE: return 8;
    default: return 4;
    }
}

#define UBF1(i) ((float)(i) / 255.0f)
#define UBF4(i) UBF1(i), UBF1((i) + 1), UBF1((i) + 2), UBF1((i) + 3)
#define UBF16(i) UBF4(i), UBF4((i) + 4), UBF4((i) + 8), UBF4((i) + 12)
#define UBF64(i) UBF16(i), UBF16((i) + 16), UBF16((i) + 32), UBF16((i) + 48)
const float dgl_ub_f[256] = { UBF64(0), UBF64(64), UBF64(128), UBF64(192) };

static void read_comps(const dgl_array *a, GLint i, float *out, int n, int normalise)
{
    const unsigned char *p = (const unsigned char *)dgl_buffer_address(a->buf, a->ptr) +
                             (size_t)i * (a->stride ? (size_t)a->stride : (size_t)(a->size * type_size(a->type)));
    int k;
    for (k = 0; k < n && k < a->size; k++) {
        switch (a->type) {
        case GL_FLOAT: out[k] = ((const float *)p)[k]; break;
        case GL_DOUBLE: out[k] = (float)((const double *)p)[k]; break;
        case GL_SHORT: out[k] = ((const short *)p)[k]; break;
        case GL_INT: out[k] = (float)((const int *)p)[k]; break;
        case GL_UNSIGNED_BYTE: out[k] = normalise ? DGL_UB(p[k]) : p[k]; break;
        }
    }
}

/* A normal from an array: signed integers map to [-1, 1] as (2c + 1) / (2^n - 1). */
static void read_normal(const dgl_array *a, GLint i, float out[3])
{
    const unsigned char *p = (const unsigned char *)dgl_buffer_address(a->buf, a->ptr) +
                             (size_t)i * (a->stride ? (size_t)a->stride : (size_t)(3 * type_size(a->type)));
    int k;
    for (k = 0; k < 3; k++)
        switch (a->type) {
        case GL_BYTE: out[k] = (2.0f * ((const signed char *)p)[k] + 1.0f) / 255.0f; break;
        case GL_SHORT: out[k] = (2.0f * ((const short *)p)[k] + 1.0f) / 65535.0f; break;
        case GL_INT: out[k] = (float)((2.0 * ((const int *)p)[k] + 1.0) / 4294967295.0); break;
        case GL_DOUBLE: out[k] = (float)((const double *)p)[k]; break;
        default: out[k] = ((const float *)p)[k]; break;
        }
}

/* Transform one input vertex (object position + attributes) to clip space. */
/* The texture coordinates' rarer forms out of line, so the plain path stays as compact as before X2 (the P3's
 * instruction cache): r carried (a cube map, glTexCoord3/4) and generated coordinates. */
static __attribute__((noinline)) void tex_with_r(const dgl_vin *in, dgl_cvtx *o)
{
    /* s, t and r (q already divided out at glTexCoord): through the texture matrix where it isn't the identity.
     * (No arrays, no float compares: X2's first form cost GLQuake a third more in the vertex stage on the P3.) */
    float r0 = in->texr[0], r1 = in->texr[1];
    if (dgl_gl.tex_identity) {
        o->s = in->tex[0]; o->t = in->tex[1]; o->tr = r0; o->q = 1;
    } else {
        const float *t = dgl_gl.tex.stack[dgl_gl.tex.depth - 1].m;
        float q = t[3] * in->tex[0] + t[7] * in->tex[1] + t[11] * r0 + t[15], iq;
        q = q != 0 ? q : 1;
        iq = dgl_gl.tex_proj & 1u ? (o->q = q, 1.0f) : 1.0f / q;   /* (projective: q kept, divided per pixel) */
        o->s = (t[0] * in->tex[0] + t[4] * in->tex[1] + t[8] * r0 + t[12]) * iq;
        o->t = (t[1] * in->tex[0] + t[5] * in->tex[1] + t[9] * r0 + t[13]) * iq;
        o->tr = (t[2] * in->tex[0] + t[6] * in->tex[1] + t[10] * r0 + t[14]) * iq;
    }
    if (dgl_gl.tex1_identity) {
        o->s1 = in->tex1[0]; o->t1 = in->tex1[1]; o->tr1 = r1; o->q1 = 1;
    } else {
        const float *t = dgl_gl.tex1.stack[dgl_gl.tex1.depth - 1].m;
        float q = t[3] * in->tex1[0] + t[7] * in->tex1[1] + t[11] * r1 + t[15], iq;
        q = q != 0 ? q : 1;
        iq = dgl_gl.tex_proj & 2u ? (o->q1 = q, 1.0f) : 1.0f / q;
        o->s1 = (t[0] * in->tex1[0] + t[4] * in->tex1[1] + t[8] * r1 + t[12]) * iq;
        o->t1 = (t[1] * in->tex1[0] + t[5] * in->tex1[1] + t[9] * r1 + t[13]) * iq;
        o->tr1 = (t[2] * in->tex1[0] + t[6] * in->tex1[1] + t[10] * r1 + t[14]) * iq;
    }
}

static __attribute__((noinline)) void tex_generated(const dgl_vin *in, dgl_cvtx *o)
{
    const float *mv = dgl_gl.mv.stack[dgl_gl.mv.depth - 1].m;
    const float *p = in->pos;
    /* Generated coordinates (texgen.c): s, t, r and q made before the texture matrix, q dividing again. */
    float c0[4] = { in->tex[0], in->tex[1], dgl_gl.texr_used ? in->texr[0] : 0.0f, 1 },
          c1[4] = { in->tex1[0], in->tex1[1], dgl_gl.texr_used ? in->texr[1] : 0.0f, 1 };
    float pe[4], ne[3];
    /* (unit 1 drawing nothing, and no fragment program to read its set: neither generated nor through its matrix, its
     * coordinates left as given; Fifth Wheel's gloss, unit 0's sphere map alone, ran unit 1's matrix and a divide a
     * vertex, 2026-12-16) */
    const int units = dgl_gl.texture_2d1 | dgl_gl.texture_cube[1] | dgl_gl.texture_rect[1] | dgl_gl.fp_enabled ? 2 : 1;
    int k, u;
    for (k = 0; k < 4; k++)
        pe[k] = mv[k] * p[0] + mv[4 + k] * p[1] + mv[8 + k] * p[2] + mv[12 + k] * p[3];
    dgl_eye_normal(dgl_gl.nrm_used ? in->nrm : dgl_gl.cur_normal, ne);
    if (dgl_gl.texgen_on[0])
        dgl_texgen_vertex(0, in, pe, ne, c0);
    if (dgl_gl.texgen_on[1] && units == 2)
        dgl_texgen_vertex(1, in, pe, ne, c1);
    if (units == 1)
        o->s1 = c1[0], o->t1 = c1[1], o->tr1 = c1[2], o->q1 = 1.0f;
    for (u = 0; u < units; u++) {
        const float *c = u ? c1 : c0, *t = u ? dgl_gl.tex1.stack[dgl_gl.tex1.depth - 1].m
                                             : dgl_gl.tex.stack[dgl_gl.tex.depth - 1].m;
        float q = t[3] * c[0] + t[7] * c[1] + t[11] * c[2] + t[15] * c[3], s, tt, r, iq;
        q = q != 0 ? q : 1;
        iq = dgl_gl.tex_proj >> u & 1u ? 1.0f : 1.0f / q;          /* (projective: q kept, divided per pixel) */
        s = (t[0] * c[0] + t[4] * c[1] + t[8] * c[2] + t[12] * c[3]) * iq;
        tt = (t[1] * c[0] + t[5] * c[1] + t[9] * c[2] + t[13] * c[3]) * iq;
        r = (t[2] * c[0] + t[6] * c[1] + t[10] * c[2] + t[14] * c[3]) * iq;
        if (u)
            o->s1 = s, o->t1 = tt, o->tr1 = r, o->q1 = q;
        else
            o->s = s, o->t = tt, o->tr = r, o->q = q;
    }
}

MGA_HOT void dgl_transform(const dgl_vin *in, dgl_cvtx *o)
{
    const dgl_mat4 *m = dgl_mvp();
    const float *mv = dgl_gl.mv.stack[dgl_gl.mv.depth - 1].m;
    const float *p = in->pos;
    o->x = m->m[0] * p[0] + m->m[4] * p[1] + m->m[8] * p[2] + m->m[12] * p[3];
    o->y = m->m[1] * p[0] + m->m[5] * p[1] + m->m[9] * p[2] + m->m[13] * p[3];
    o->z = m->m[2] * p[0] + m->m[6] * p[1] + m->m[10] * p[2] + m->m[14] * p[3];
    o->w = m->m[3] * p[0] + m->m[7] * p[1] + m->m[11] * p[2] + m->m[15] * p[3];
    o->r = in->col[0]; o->g = in->col[1]; o->b = in->col[2]; o->a = in->col[3];
    if (__builtin_expect(dgl_gl.texgen_on[0] | dgl_gl.texgen_on[1] | dgl_gl.texr_used, 0)) {
        if (dgl_gl.texgen_on[0] | dgl_gl.texgen_on[1])
            tex_generated(in, o);
        else
            tex_with_r(in, o);
    } else {
        /* Only s and t ever given (GLQuake and most programs): the code before X2, r zero (read only by a cube
         * map's units, and enabling one sets texr_used). */
        o->tr = o->tr1 = 0.0f;
        if (dgl_gl.tex_identity) {
            o->s = in->tex[0]; o->t = in->tex[1];
        } else {
            const float *t = dgl_gl.tex.stack[dgl_gl.tex.depth - 1].m;
            float q = t[3] * in->tex[0] + t[7] * in->tex[1] + t[15];
            q = q != 0 ? q : 1;
            if (__builtin_expect(dgl_gl.tex_proj & 1u, 0)) {      /* (D10: q kept, the back end divides per pixel) */
                o->q = q, o->tr = t[2] * in->tex[0] + t[6] * in->tex[1] + t[14];
                q = 1;
            }
            o->s = (t[0] * in->tex[0] + t[4] * in->tex[1] + t[12]) / q;
            o->t = (t[1] * in->tex[0] + t[5] * in->tex[1] + t[13]) / q;
        }
        if (dgl_gl.tex1_identity) {
            o->s1 = in->tex1[0]; o->t1 = in->tex1[1];
        } else {
            const float *t = dgl_gl.tex1.stack[dgl_gl.tex1.depth - 1].m;
            float q = t[3] * in->tex1[0] + t[7] * in->tex1[1] + t[15];
            q = q != 0 ? q : 1;
            if (__builtin_expect(dgl_gl.tex_proj & 2u, 0)) {
                o->q1 = q, o->tr1 = t[2] * in->tex1[0] + t[6] * in->tex1[1] + t[14];
                q = 1;
            }
            o->s1 = (t[0] * in->tex1[0] + t[4] * in->tex1[1] + t[12]) / q;
            o->t1 = (t[1] * in->tex1[0] + t[5] * in->tex1[1] + t[13]) / q;
        }
    }
    /* Eye distance for fog: -z_eye (PRD §7). */
    o->eye_d = dgl_gl.fog ? -(mv[2] * p[0] + mv[6] * p[1] + mv[10] * p[2] + mv[14] * p[3]) : 0.0f;
    if (__builtin_expect(dgl_gl.lighting, 0))
        dgl_light_vertex(in, o);
}

void dgl_fetch_vertex(GLint i, dgl_vin *v);

/* The arrays resolved once a draw (assemble): each one's first element and
 * stride, so a vertex is fetched without dgl_buffer_address, type_size and a
 * type switch for every component. The values are read_comps's. */
typedef dgl_aplan aplan;
dgl_aplan dgl_pl_v, dgl_pl_c, dgl_pl_t, dgl_pl_t1;
#define pl_v dgl_pl_v
#define pl_c dgl_pl_c
#define pl_t dgl_pl_t
#define pl_t1 dgl_pl_t1

static void plan_one(const dgl_array *a, int on, aplan *o)
{
    o->on = on;
    o->uniform = 0;
    if (!on)
        return;
    o->p = (const unsigned char *)dgl_buffer_address(a->buf, a->ptr);
    o->stride = a->stride ? (size_t)a->stride : (size_t)(a->size * type_size(a->type));
    o->type = a->type;
    o->size = a->size;
}

/* An immediate-mode primitive (glBegin to glEnd) for a back end's transform engine: only with DGL_TNL_IMM=n, n
 * vertices or more. Each is a draw of its own there (its state, its packet, the Radeon's wait after it): GLQuake's
 * thousands of small polygons ran 15% slower on the 7500's engine than on the P3's CPU, and still 15% slower batched
 * (X3b, 2026-11-26: 72.5 against 84.6 fps; its -mtex surfaces change a texture or its environment one by one, so
 * few join). Arrays and buffer objects (Echoes, Fifth Wheel, ClassiCube) are what it is for. */
static int imm_tnl_ok(int count)
{
    static int min = -1;
    if (min < 0) {
        const char *e = getenv("DGL_TNL_IMM");
        min = e && atoi(e) > 0 ? atoi(e) : 0;
    }
    return min && count >= min;
}

/* Immediate mode's vertices (glEnd) as arrays, for the fast path: the
 * values fetch() would read from them are these. */
MGA_HOT static void plan_imm(const dgl_vin *v, GLsizei n)
{
    GLsizei i;
    pl_v.p = (const unsigned char *)v->pos; pl_v.stride = sizeof *v; pl_v.type = GL_FLOAT; pl_v.size = 4; pl_v.on = 1;
    pl_c.p = (const unsigned char *)v->col; pl_c.stride = sizeof *v; pl_c.type = GL_FLOAT; pl_c.size = 4; pl_c.on = 1;
    {
        /* (the colour's four floats as words: DJGPP's memcmp is a call and a byte loop) */
        const uint32_t *c0 = (const uint32_t *)v[0].col;
        for (i = 1; i < n; i++) {
            const uint32_t *ci = (const uint32_t *)v[i].col;
            if ((ci[0] ^ c0[0]) | (ci[1] ^ c0[1]) | (ci[2] ^ c0[2]) | (ci[3] ^ c0[3]))
                break;
        }
    }
    pl_c.uniform = i >= n;
    pl_t.p = (const unsigned char *)v->tex; pl_t.stride = sizeof *v; pl_t.type = GL_FLOAT; pl_t.size = 2; pl_t.on = 1;
    pl_t1.p = (const unsigned char *)v->tex1; pl_t1.stride = sizeof *v; pl_t1.type = GL_FLOAT; pl_t1.size = 2;
    pl_t1.on = 1;
}

static void plan_arrays(void)
{
    plan_one(&dgl_gl.va, 1, &pl_v);
    plan_one(&dgl_gl.ca, dgl_gl.ca.enabled, &pl_c);
    plan_one(&dgl_gl.ta, dgl_gl.ta.enabled, &pl_t);
    plan_one(&dgl_gl.ta1, dgl_gl.ta1.enabled, &pl_t1);
}

static void read_plan(const aplan *a, GLint i, float *out, int n, int normalise)
{
    const unsigned char *p = a->p + (size_t)i * a->stride;
    int k, m = n < a->size ? n : a->size;
    switch (a->type) {
    case GL_FLOAT:
        for (k = 0; k < m; k++) out[k] = ((const float *)p)[k];
        break;
    case GL_DOUBLE:
        for (k = 0; k < m; k++) out[k] = (float)((const double *)p)[k];
        break;
    case GL_SHORT:
        for (k = 0; k < m; k++) out[k] = ((const short *)p)[k];
        break;
    case GL_INT:
        for (k = 0; k < m; k++) out[k] = (float)((const int *)p)[k];
        break;
    case GL_UNSIGNED_BYTE:
        for (k = 0; k < m; k++) out[k] = normalise ? DGL_UB(p[k]) : p[k];
        break;
    }
}

static void fetch(GLint i, dgl_vin *v)
{
    v->pos[0] = v->pos[1] = v->pos[2] = 0; v->pos[3] = 1;
    read_plan(&pl_v, i, v->pos, 4, 0);
    if (pl_c.on) {
        v->col[3] = 1;
        read_plan(&pl_c, i, v->col, 4, 1);
    } else
        memcpy(v->col, dgl_gl.cur_color, sizeof v->col);
    if (!dgl_gl.texr_used) {                    /* (the reads before X2c's r) */
        if (pl_t.on) {
            v->tex[0] = v->tex[1] = 0;
            read_plan(&pl_t, i, v->tex, 2, 0);
        } else
            memcpy(v->tex, dgl_gl.cur_tex, sizeof v->tex);
        if (pl_t1.on) {
            v->tex1[0] = v->tex1[1] = 0;
            read_plan(&pl_t1, i, v->tex1, 2, 0);
        } else
            memcpy(v->tex1, dgl_gl.cur_tex1, sizeof v->tex1);
        v->texr[0] = v->texr[1] = 0;
    } else {
        if (pl_t.on) {
            float c[3] = { 0, 0, 0 };
            read_plan(&pl_t, i, c, 3, 0);
            v->tex[0] = c[0], v->tex[1] = c[1], v->texr[0] = c[2];
        } else {
            memcpy(v->tex, dgl_gl.cur_tex, sizeof v->tex);
            v->texr[0] = dgl_gl.cur_texr[0];
        }
        if (pl_t1.on) {
            float c[3] = { 0, 0, 0 };
            read_plan(&pl_t1, i, c, 3, 0);
            v->tex1[0] = c[0], v->tex1[1] = c[1], v->texr[1] = c[2];
        } else {
            memcpy(v->tex1, dgl_gl.cur_tex1, sizeof v->tex1);
            v->texr[1] = dgl_gl.cur_texr[1];
        }
    }
    if (!dgl_gl.nrm_used)
        v->nrm[0] = v->nrm[1] = 0, v->nrm[2] = 1;
    else if (dgl_gl.na.enabled)
        read_normal(&dgl_gl.na, i, v->nrm);
    else
        memcpy(v->nrm, dgl_gl.cur_normal, sizeof v->nrm);
}

void dgl_fetch_vertex(GLint i, dgl_vin *v)
{
    v->pos[0] = v->pos[1] = v->pos[2] = 0; v->pos[3] = 1;
    read_comps(&dgl_gl.va, i, v->pos, 4, 0);
    if (dgl_gl.ca.enabled) {
        v->col[3] = 1;
        read_comps(&dgl_gl.ca, i, v->col, 4, 1);
    } else
        memcpy(v->col, dgl_gl.cur_color, sizeof v->col);
    if (dgl_gl.ta.enabled) {
        float c[3] = { 0, 0, 0 };
        read_comps(&dgl_gl.ta, i, c, 3, 0);
        v->tex[0] = c[0], v->tex[1] = c[1], v->texr[0] = c[2];
    } else {
        memcpy(v->tex, dgl_gl.cur_tex, sizeof v->tex);
        v->texr[0] = dgl_gl.cur_texr[0];
    }
    if (dgl_gl.ta1.enabled) {
        float c[3] = { 0, 0, 0 };
        read_comps(&dgl_gl.ta1, i, c, 3, 0);
        v->tex1[0] = c[0], v->tex1[1] = c[1], v->texr[1] = c[2];
    } else {
        memcpy(v->tex1, dgl_gl.cur_tex1, sizeof v->tex1);
        v->texr[1] = dgl_gl.cur_texr[1];
    }
    if (dgl_gl.na.enabled)
        read_normal(&dgl_gl.na, i, v->nrm);
    else
        memcpy(v->nrm, dgl_gl.cur_normal, sizeof v->nrm);
}

/* ---- Assembly --------------------------------------------------------- */
/* A small direct-mapped cache of transformed vertices by source index:
 * shared vertices (quads, strips, indexed meshes) are transformed once.
 * The slots are dgl_vslot (gl_draw.h). */
#define VCACHE DGL_VSLOTS
typedef struct { GLint key[VCACHE]; unsigned gen[VCACHE], cur; } vcache;
static vcache vc;
dgl_cvtx dgl_vslot[DGL_VSLOTS];
unsigned char dgl_vslot_sink[DGL_VSLOTS];

/* The general path's vertex o (the draw's idx) after its transform, out of line: GL_EXT_fog_coord's fog by the vertex's
 * own coordinate (in eye_d); (texq.c) the units in dgl_gl.tex_vq, whose vertices carry a q of their own: their
 * coordinates (s, t, r, q) as given, through the texture matrix, undivided: the back end divides them (their bits in
 * dgl_gl.tex_proj). Immediate mode's and a list's were divided by q as given (glTexCoord4, a list's arrays):
 * multiplied back here. */
static DGL_COLD void vtx_post(dgl_cvtx *o, GLint idx, const dgl_vin *imm)
{
    dgl_vin in;
    int u, k;
    if (dgl_gl.fogc_live)
        o->eye_d = dgl_fogc_eye(idx);
    if (!dgl_gl.tex_vq)
        return;
    if (imm)
        in = imm[idx];
    else
        dgl_fetch_vertex(idx, &in);     /* (not fetch(): its callers, and so get()'s code, as they were) */
    for (u = 0; u < 2; u++) {
        float c[4], r[4];
        if (!(dgl_gl.tex_vq >> u & 1u))
            continue;
        c[0] = u ? in.tex1[0] : in.tex[0];
        c[1] = u ? in.tex1[1] : in.tex[1];
        c[2] = in.texr[u];
        c[3] = dgl_texq_vertex(idx, imm, u);
        if (imm && c[3] != 0.0f)
            c[0] *= c[3], c[1] *= c[3], c[2] *= c[3];
        if (!(u ? dgl_gl.tex1_identity : dgl_gl.tex_identity)) {
            const float *t = u ? dgl_gl.tex1.stack[dgl_gl.tex1.depth - 1].m : dgl_gl.tex.stack[dgl_gl.tex.depth - 1].m;
            for (k = 0; k < 4; k++)
                r[k] = t[k] * c[0] + t[4 + k] * c[1] + t[8 + k] * c[2] + t[12 + k] * c[3];
            memcpy(c, r, sizeof c);
        }
        if (u)
            o->s1 = c[0], o->t1 = c[1], o->tr1 = c[2], o->q1 = c[3];
        else
            o->s = c[0], o->t = c[1], o->tr = c[2], o->q = c[3];
    }
}

MGA_HOT static const dgl_cvtx *get(GLint idx, const dgl_vin *imm)
{
    unsigned slot = (unsigned)idx & (VCACHE - 1);
    dgl_vin in;
    if (vc.gen[slot] == vc.cur && vc.key[slot] == idx)
        return &dgl_vslot[slot];
    DGL_PCOUNT(xverts);
    if (imm)
        dgl_transform(&imm[idx], &dgl_vslot[slot]);    /* the same values as through a copy */
    else {
        fetch(idx, &in);
        dgl_transform(&in, &dgl_vslot[slot]);
    }
    if (__builtin_expect(dgl_gl.fogc_live | (int)dgl_gl.tex_vq, 0))   /* (GL_EXT_fog_coord: fog by the vertex's own
                                                                        * coordinate; texq.c: q of its own) */
        vtx_post(&dgl_vslot[slot], idx, imm);
    vc.key[slot] = idx;
    vc.gen[slot] = vc.cur;
    dgl_vslot_sink[slot] = 0;
    return &dgl_vslot[slot];
}

/* Triangles carry their provoking vertex for flat shading (GL: the last
 * vertex, except the first for GL_POLYGON, so it is one of a, b, c). The
 * sink gets the cache's slots unless two of the vertices share one (a
 * later get() would refill it); then copies, as it always had. */
/* Two-sided lighting: a back-facing triangle drawn with its vertices' back colours. Facing by the sign of the
 * homogeneous determinant of (x, y, w): the orientation of the part in front of the eye, as clipping leaves it. */
static int clip_user;                   /* user clip planes enabled for the draw being assembled (texgen.c) */
static int tri_slow;                    /* clip_user or two-sided lighting: tri() through tri_extra (once a draw) */

/* A triangle cut by the user clip planes: the pieces fanned to the sink with the original provoking vertex. */
static void tri_clipped(dgl_cvtx *v)
{
    dgl_cvtx out[16];
    unsigned ca = dgl_clip_user_code(&v[0]), cb = dgl_clip_user_code(&v[1]), cc = dgl_clip_user_code(&v[2]);
    int n, i;
    if (!(ca | cb | cc)) {
        dgl_sink.triangle(&v[0], &v[1], &v[2], &v[3]);
        return;
    }
    if (ca & cb & cc)
        return;
    n = dgl_clip_user(v, 3, out);
    for (i = 1; i + 1 < n; i++)
        dgl_sink.triangle(&out[0], &out[i], &out[i + 1], &v[3]);
}

/* Two-sided lighting (a back-facing triangle takes its vertices' back colours; facing by the homogeneous
 * determinant of x, y and w, which holds for the part a clip leaves), then the user clip planes. v: the triangle
 * and its provoking vertex, copies. */
static void tri_extra(dgl_cvtx *v)
{
    if (dgl_gl.lighting && dgl_gl.light_two_side) {
        double det = (double)v[0].x * ((double)v[1].y * v[2].w - (double)v[2].y * v[1].w) -
                     (double)v[1].x * ((double)v[0].y * v[2].w - (double)v[2].y * v[0].w) +
                     (double)v[2].x * ((double)v[0].y * v[1].w - (double)v[1].y * v[0].w);
        int i;
        if ((det >= 0) != (dgl_gl.front_face != GL_CW))
            for (i = 0; i < 4; i++)
                v[i].r = v[i].br, v[i].g = v[i].bg, v[i].b = v[i].bb, v[i].a = v[i].ba;
    }
    if (clip_user)
        tri_clipped(v);
    else
        dgl_sink.triangle(&v[0], &v[1], &v[2], &v[3]);
}

/* (out of line: tri_extra's clipping arrays inline made tri's frame 1.5 KB and its code three times the size) */
static __attribute__((noinline)) void tri_slow_path(GLint a, GLint b, GLint c, GLint prov, const dgl_vin *imm)
{
    dgl_cvtx v[4];
    v[0] = *get(a, imm); v[1] = *get(b, imm); v[2] = *get(c, imm); v[3] = *get(prov, imm);
    tri_extra(v);
}

MGA_HOT static void tri(GLint a, GLint b, GLint c, GLint prov, const dgl_vin *imm)
{
#define CLASH(x, y) ((x) != (y) && !(((x) ^ (y)) & (VCACHE - 1)))
    if (__builtin_expect(tri_slow, 0) && dgl_sink.triangle) {
        tri_slow_path(a, b, c, prov, imm);
        return;
    }
    if (!CLASH(a, b) && !CLASH(a, c) && !CLASH(b, c)) {
        const dgl_cvtx *va = get(a, imm), *vb = get(b, imm), *vcx = get(c, imm), *vp = get(prov, imm);
        if (dgl_sink.triangle)
            dgl_sink.triangle(va, vb, vcx, vp);
    } else {
        dgl_cvtx v[3], pv;
        v[0] = *get(a, imm); v[1] = *get(b, imm); v[2] = *get(c, imm);
        pv = *get(prov, imm);
        if (dgl_sink.triangle)
            dgl_sink.triangle(&v[0], &v[1], &v[2], &pv);
    }
#undef CLASH
}

MGA_HOT void dgl_tri_general(GLint a, GLint b, GLint c, GLint provoking)
{
    tri(a, b, c, provoking, NULL);
}

/* The immediate vertices of the primitive being assembled (NULL: arrays), for a back end's fast hook calling
 * dgl_poly_general: read directly, not through the arrays' general reader (fetch: a third of GLQuake's vertex time
 * on the P3 when the TNT2's polygons went this way). */
static const dgl_vin *cur_imm;

int dgl_draw_from_arrays(void) { return cur_imm == NULL; }
const dgl_vin *dgl_draw_imm(void) { return cur_imm; }      /* (D7: the immediate draw's vertices, NULL: arrays) */

dgl_elems dgl_cur_elems;

void dgl_vertex_of(GLint i, dgl_vin *v)
{
    if (cur_imm) {
        *v = cur_imm[i];
        if (!dgl_gl.nrm_used)
            memcpy(v->nrm, dgl_gl.cur_normal, sizeof v->nrm);
        if (!dgl_gl.texr_used)
            v->texr[0] = v->texr[1] = 0;
    } else
        fetch(i, v);
}

/* ---- Non-finite vertices (docs/backend-interface.md): primitives of several triangles dropped whole ---------------
 * A triangle with a NaN or infinite position is dropped at the sink (its outcodes send it to dgl_clip_polygon, which
 * drops it). A quad or polygon is cut into triangles first, so the triangles without the vertex would still draw:
 * the positions of the vertices only some of its triangles have are looked at here first, as the draw gives them,
 * and a non-finite one drops the whole primitive. A vertex every triangle has (a quad's 0 and 2, a polygon's first)
 * drops them all at the sink. The position as given is enough: with a finite matrix a non-finite input makes a
 * non-finite clip position (NaN or an infinity times anything), and a non-finite matrix makes every vertex's so (all
 * the triangles dropped at the sink: whole anyway); only finite values whose transform overflows (past about 1e38)
 * are left to the sink, which drops the triangles with them. */
dgl_nf_draw_t dgl_nf_draw;              /* the array draw or list primitive being drawn, for the note (dgl_nf_hook) */

/* Vertex i's position as the draw gives it (dgl_pl_v: glVertex's, a list's or an array's) not finite: floats by
 * their bits, doubles as floats, integers never */
static DGL_COLD int nf_in(GLint i)
{
    const unsigned char *p = dgl_pl_v.p + (size_t)i * dgl_pl_v.stride;
    float f[4] = { 0, 0, 0, 1 };
    const int n = dgl_pl_v.size < 4 ? dgl_pl_v.size : 4;
    int k;
    if (dgl_pl_v.type == GL_FLOAT) {
        if (n == 4)
            return dgl_nf4((const float *)p);
        memcpy(f, p, (size_t)n * sizeof *f);
    } else if (dgl_pl_v.type == GL_DOUBLE)
        for (k = 0; k < n; k++)
            f[k] = (float)((const double *)p)[k];
    else
        return 0;
    return dgl_nf4(f);
}

/* The drop's note (once a run, nonfinite.c), with the vertex's clip position and index in the draw */
static DGL_COLD int nf_dropped(GLint i, const dgl_vin *imm)
{
    if (dgl_nf_hook)
        dgl_nf_hook(&get(i, imm)->x, i, DGL_NF_ASSEMBLY);
    return 1;
}

/* A quad's vertices b and d (those only one of its triangles has) not both finite: the quad is dropped. (Out of line
 * and after all other code, as nf_poly: the general path's quads and polygons only; a back end's fast path takes
 * GLQuake's.) */
static DGL_COLD int nf_quad(GLint b, GLint d, const dgl_vin *imm)
{
    if (__builtin_expect(nf_in(b), 0))
        return nf_dropped(b, imm);
    if (__builtin_expect(nf_in(d), 0))
        return nf_dropped(d, imm);
    return 0;
}

/* A polygon's vertices after the first (every triangle of its fan has the first) not all finite: it is dropped.
 * (glBegin's and lists' positions, four floats one after another: a loop of its own.) */
static DGL_COLD int nf_poly(GLsizei count, const GLint *idx, GLint first, const dgl_vin *imm)
{
    GLsizei k;
    if (!idx && dgl_pl_v.type == GL_FLOAT && dgl_pl_v.size == 4) {
        const size_t stride = dgl_pl_v.stride;
        const unsigned char *p = dgl_pl_v.p + (size_t)(first + 1) * stride;
        for (k = 1; k < count; k++, p += stride)
            if (__builtin_expect(dgl_nf4((const float *)p), 0))
                return nf_dropped(first + k, imm);
        return 0;
    }
    for (k = 1; k < count; k++) {
        const GLint i = idx ? idx[k] : first + k;
        if (__builtin_expect(nf_in(i), 0))
            return nf_dropped(i, imm);
    }
    return 0;
}

MGA_HOT int dgl_poly_general(const GLint *ids, int n, GLint provoking)
{
    dgl_cvtx v[DGL_POLY_MAX], pv;
    int i;
    if (!dgl_sink.polygon || n < 3 || n > DGL_POLY_MAX)
        return 0;
    for (i = 0; i < n; i++)
        v[i] = *get(ids[i], cur_imm);   /* (copies: two of them may share a cache slot) */
    pv = *get(provoking, cur_imm);
    dgl_sink.polygon(v, n, &pv);
    return 1;
}

static void line(GLint a, GLint b, const dgl_vin *imm)
{
    dgl_cvtx v[2], out[8];
    v[0] = *get(a, imm), v[1] = *get(b, imm);
    if (clip_user && (dgl_clip_user_code(&v[0]) | dgl_clip_user_code(&v[1]))) {
        if (dgl_clip_user(v, 2, out) == 2 && dgl_sink.line)
            dgl_sink.line(&out[0], &out[1]);
        return;
    }
    if (dgl_sink.line)
        dgl_sink.line(&v[0], &v[1]);
}

static void point(GLint a, const dgl_vin *imm)
{
    dgl_cvtx v = *get(a, imm);
    if (clip_user && dgl_clip_user_code(&v))
        return;
    if (dgl_sink.point)
        dgl_sink.point(&v);
}

/* D10: while a framebuffer object is bound, whether it may be drawn into (fbo.c's dgl_fbo_ok); NULL otherwise. */
int (*dgl_draw_gate)(void);
void (*dgl_prog_draw)(GLenum mode, GLsizei count, const GLint *idx, GLint first, const void *imm);
void (*dgl_prog_imm)(int index);
int (*dgl_prog_gate)(void);
int dgl_prog_route;
int dgl_prog_route_all;                 /* (D10b) the back end's: every fixed-function triangle by progdraw.c (a check) */
int dgl_prog_route_tgt;                 /* (D10b) the back end's: those with a cube map or rectangle enabled (units the
                                         * back end's own fixed function doesn't draw) */
int dgl_ff_targets;                     /* (D10b) a cube map or rectangle enabled on unit 0 or 1: the back ends' unit
                                         * choice looks past GL_TEXTURE_2D only then */
void dgl_prog_route_update(void)
{
    dgl_ff_targets = (dgl_gl.texture_cube[0] | dgl_gl.texture_cube[1] | dgl_gl.texture_rect[0] |
                      dgl_gl.texture_rect[1]) != 0;
    dgl_prog_route = dgl_prog_route_all || (dgl_prog_route_tgt && dgl_ff_targets);
}
int dgl_progs_on;                       /* (D7/D8: bit 0 vertex, bit 1 fragment programs on: dgl_gl's two flags
                                         * mirrored here, beside the vertex path's data, for its per-vertex test) */
int dgl_imm_keep;                       /* (D10b) dgl_progs_on, or a list being compiled: immediate mode's vertices
                                         * keep a program's attributes; or the fog's source the vertices' coordinates
                                         * (GL_EXT_fog_coord): they keep their fog coordinate */
int dgl_prog_attr_used;                 /* (D10b) a program was enabled, or a generic attribute, a set 2-7 or a q
                                         * other than 1 was given: lists keep a program's attributes */
int dgl_list_compiling;
void dgl_imm_keep_now(void)
{
    dgl_prog_attr_used |= dgl_progs_on != 0;
    dgl_imm_keep = dgl_progs_on != 0 || dgl_list_compiling || dgl_gl.fog_src == GL_FOG_COORDINATE_EXT;
}

/* D9: whether points need more than the plain square: a sprite, or ARB_point_parameters' size by distance and its
 * clamps away from their defaults */
static int point_wide(void)
{
    return dgl_gl.point_sprite || dgl_gl.point_att[0] != 1.0f || dgl_gl.point_att[1] != 0.0f ||
           dgl_gl.point_att[2] != 0.0f || dgl_gl.point_min > dgl_gl.point_size || dgl_gl.point_max < dgl_gl.point_size;
}

MGA_HOT static void assemble(GLenum mode, GLsizei count, const GLint *idx, GLint first, const dgl_vin *imm)
{
    GLsizei i;
#define I(k) (idx ? idx[k] : first + (k))
    if (__builtin_expect(dgl_draw_gate != NULL, 0) && !dgl_draw_gate())
        return;                                 /* (D10: an incomplete framebuffer object draws nothing) */
    if (__builtin_expect(dgl_progs_on, 0) && dgl_prog_gate && !dgl_prog_gate()) {
        dgl_gl_error(GL_INVALID_OPERATION);     /* (D7/D8: a target enabled with no program loaded) */
        return;
    }
    vc.cur++;
    dgl_prims.begins++;
    if (__builtin_expect(dgl_gl.proj_ok, 0)) { /* (D10: which units' q the back end divides per pixel; texq.c:
                                                * and whose vertices carry a q of their own) */
        if (!(dgl_gl.proj_ok & 1))
            dgl_gl.tex_proj = 0;                /* (texq.c: a back end folding q into its 1/w: the vertices' alone) */
        else if (dgl_progs_on || (mode == GL_POINTS && (dgl_gl.ext_d79 & DGL_X_SPRITE) &&
                                                        point_wide()))
            dgl_gl.tex_proj = 0xFFu;            /* (D7-D9: progdraw.c's coordinates are a program's, q undivided) */
        else if (__builtin_expect(dgl_prog_route, 0) && mode >= GL_TRIANGLES)
            dgl_gl.tex_proj = 0xFFu;
        else
            dgl_gl.tex_proj = (((dgl_gl.texgen_on[0] >> 3) | (unsigned)dgl_gl.tex_pm[0]) & 1u) |
                              (((dgl_gl.texgen_on[1] >> 3) | (unsigned)dgl_gl.tex_pm[1]) & 1u) << 1;
        if (dgl_gl.proj_ok & 2)
            dgl_texq_draw(count, idx, first, imm);     /* (texq.c: tex_vq, and its units in tex_proj) */
    }
    if (dgl_sink.begin) {
        int ok, o = PROF_SWITCH(PROF_D_VALID);
        ok = dgl_sink.begin();
        PROF_BACK(o);
        if (!ok) {
            dgl_prims.skipped++;
            return;
        }
    }
    if (imm)
        plan_imm(imm, count);
    else
        plan_arrays();
    clip_user = dgl_gl.clip_enabled ? dgl_clip_user_begin() : 0;    /* (no call into texgen.c's code without planes:
                                                                     * each draw's call there cost the P3 its
                                                                     * instruction-cache lines) */
    tri_slow = clip_user || (dgl_gl.lighting && dgl_gl.light_two_side);
    cur_imm = imm;
    if (__builtin_expect(mode == GL_POINTS, 0) && (dgl_gl.ext_d79 & DGL_X_SPRITE) && point_wide() && dgl_prog_draw) {
        cur_imm = NULL;                         /* (D9: sprites, sizes by distance: progdraw.c's points, the fixed
                                                 * function's vertex program feeding them) */
        dgl_prog_draw(mode, count, idx, first, imm);
        if (dgl_sink.end)
            dgl_sink.end();
        return;
    }
    if (dgl_sink.tnl && (!imm || dgl_sink.tnl_imm || imm_tnl_ok(count)) && !(dgl_gl.fogc_live | (int)dgl_gl.tex_vq) &&
        dgl_sink.tnl(mode, count, idx, first)) {   /* (GL_EXT_fog_coord's fog: the engines' is by eye z; texq.c's q:
                                                    * the engines take the divided coordinates) */
        cur_imm = NULL;
        if (dgl_sink.end)
            dgl_sink.end();
        return;
    }
    if (__builtin_expect(dgl_progs_on | (dgl_prog_route & (mode >= GL_TRIANGLES)), 0) &&
        dgl_prog_draw) {
        cur_imm = NULL;                         /* (D7/D8: a program's draw the card didn't take: progdraw.c) */
        dgl_prog_draw(mode, count, idx, first, imm);
        if (dgl_sink.end)
            dgl_sink.end();
        return;
    }
    if (dgl_sink.fast && !DGL_VTX_EXTRA() && dgl_sink.fast(mode, count, idx, first)) {     /* (a list's: indices into
                                                                                         * its vertices) */
        cur_imm = NULL;
        if (dgl_sink.end)
            dgl_sink.end();
        return;
    }
    cur_imm = NULL;
    switch (mode) {
    case GL_TRIANGLES:
        for (i = 0; i + 2 < count; i += 3)
            tri(I(i), I(i + 1), I(i + 2), I(i + 2), imm);
        break;
    case GL_TRIANGLE_STRIP:
        for (i = 0; i + 2 < count; i++) {
            if (i & 1) tri(I(i + 1), I(i), I(i + 2), I(i + 2), imm);   /* keep the winding */
            else       tri(I(i), I(i + 1), I(i + 2), I(i + 2), imm);
        }
        break;
    case GL_TRIANGLE_FAN:
        for (i = 1; i + 1 < count; i++)
            tri(I(0), I(i), I(i + 1), I(i + 1), imm);
        break;
    case GL_QUADS:
        for (i = 0; i + 3 < count; i += 4) {
            if (nf_quad(I(i + 1), I(i + 3), imm))
                continue;                       /* (not finite: the whole quad dropped) */
            tri(I(i), I(i + 1), I(i + 2), I(i + 3), imm);
            tri(I(i), I(i + 2), I(i + 3), I(i + 3), imm);
        }
        break;
    case GL_QUAD_STRIP:
        for (i = 0; i + 3 < count; i += 2) {
            if (nf_quad(I(i + 1), I(i + 2), imm))
                continue;
            tri(I(i), I(i + 1), I(i + 3), I(i + 3), imm);
            tri(I(i), I(i + 3), I(i + 2), I(i + 3), imm);
        }
        break;
    case GL_POLYGON:
        if (count > 3 && nf_poly(count, idx, first, imm))
            break;
        for (i = 1; i + 1 < count; i++)
            tri(I(0), I(i), I(i + 1), I(0), imm);
        break;
    case GL_LINES:
        for (i = 0; i + 1 < count; i += 2)
            line(I(i), I(i + 1), imm);
        break;
    case GL_LINE_STRIP:
    case GL_LINE_LOOP:
        for (i = 0; i + 1 < count; i++)
            line(I(i), I(i + 1), imm);
        if (mode == GL_LINE_LOOP && count > 2)
            line(I(count - 1), I(0), imm);
        break;
    case GL_POINTS:
        for (i = 0; i < count; i++)
            point(I(i), imm);
        break;
    }
#undef I
    if (dgl_sink.end)
        dgl_sink.end();
}

MGA_HOT void dgl_assemble(GLenum mode, GLsizei count, const GLint *idx, GLint first, const dgl_vin *imm)
{
    PROF_SCOPE(PROF_D_XFORM);
    DGL_FPU_ENTER();
    assemble(mode, count, idx, first, imm);
    DGL_FPU_LEAVE();
}

static int valid_mode(GLenum mode) { return mode <= GL_POLYGON; }

void APIENTRY glDrawArrays(GLenum mode, GLint first, GLsizei count)
{
    if (!valid_mode(mode)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (count < 0 || first < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    if (!dgl_gl.va.enabled || !count)
        return;
    if (dgl_sink.record && dgl_sink.record(mode, count, NULL, first))
        return;                             /* captured into a display list */
    dgl_nf_draw.mode = mode, dgl_nf_draw.count = count, dgl_nf_draw.kind = 0;
    dgl_assemble(mode, count, NULL, first, NULL);
}

void APIENTRY glDrawElements(GLenum mode, GLsizei count, GLenum type, const GLvoid *indices)
{
    static GLint *buf;
    static GLsizei cap;
    GLsizei i;
    if (!valid_mode(mode)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (count < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    if (type != GL_UNSIGNED_BYTE && type != GL_UNSIGNED_SHORT && type != GL_UNSIGNED_INT) {
        dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    if (!dgl_gl.va.enabled || !count)
        return;
    indices = dgl_buffer_address(dgl_element_buffer(), indices);   /* an offset with a buffer bound */
    if (count > cap) {
        GLint *n = (GLint *)realloc(buf, (size_t)count * sizeof *n);
        if (!n) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
        buf = n; cap = count;
    }
    for (i = 0; i < count; i++)
        buf[i] = type == GL_UNSIGNED_SHORT ? ((const unsigned short *)indices)[i] :
                 type == GL_UNSIGNED_BYTE ? ((const unsigned char *)indices)[i] :
                 (GLint)((const unsigned int *)indices)[i];
    if (dgl_sink.record && dgl_sink.record(mode, count, buf, 0))
        return;
    dgl_cur_elems.p = indices, dgl_cur_elems.type = type, dgl_cur_elems.count = count;
    dgl_cur_elems.buf = dgl_element_buffer();
    dgl_nf_draw.mode = mode, dgl_nf_draw.count = count, dgl_nf_draw.kind = 1;
    dgl_assemble(mode, count, buf, 0, NULL);
    dgl_cur_elems.p = NULL;
}

/* ---- Immediate mode (D6): the same stream from a vertex buffer -------- */
static struct { int active; GLenum mode; dgl_vin *v; GLsizei n, cap; } imm;

MGA_HOT void APIENTRY glBegin(GLenum mode)
{
    if (imm.active) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    if (!valid_mode(mode)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    imm.active = 1; imm.mode = mode; imm.n = 0;
}

void dgl_imm_vertex(float x, float y, float z, float w);

int dgl_ablate;

/* (a normal and r given: out of line, as imm_vertex runs for every immediate-mode vertex) */
static __attribute__((noinline)) void imm_extra(dgl_vin *v)
{
    if (dgl_gl.nrm_used)                /* (not yet given: left unwritten, the readers take GL's defaults) */
        memcpy(v->nrm, dgl_gl.cur_normal, sizeof v->nrm);
    if (dgl_gl.texr_used)
        memcpy(v->texr, dgl_gl.cur_texr, sizeof v->texr);
    if (dgl_gl.proj_ok & 2)             /* (texq.c: sets 0 and 1's q, once one other than 1 was given) */
        dgl_texq_keep((int)(v - imm.v));
}

MGA_HOT static void imm_vertex(float x, float y, float z, float w)
{
    dgl_vin *v;
    if (!imm.active || (dgl_ablate & 8))
        return;
    if (imm.n == imm.cap) {
        GLsizei nc = imm.cap ? imm.cap * 2 : 1024;
        dgl_vin *nv = (dgl_vin *)realloc(imm.v, (size_t)nc * sizeof *nv);
        if (!nv) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
        imm.v = nv; imm.cap = nc;
    }
    DGL_PCOUNT(verts);
    v = &imm.v[imm.n++];
    v->pos[0] = x; v->pos[1] = y; v->pos[2] = z; v->pos[3] = w;
    memcpy(v->col, dgl_gl.cur_color, sizeof v->col);
    memcpy(v->tex, dgl_gl.cur_tex, sizeof v->tex);
    memcpy(v->tex1, dgl_gl.cur_tex1, sizeof v->tex1);
    if (__builtin_expect(dgl_gl.nrm_used | dgl_gl.texr_used, 0))
        imm_extra(v);
    if (__builtin_expect(dgl_imm_keep, 0) && dgl_prog_imm)
        dgl_prog_imm((int)(imm.n - 1));         /* (D7: the generic attributes with it; D10b: and q) */
}

MGA_HOT void APIENTRY glEnd(void)
{
    if (!imm.active) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    imm.active = 0;
    if (dgl_ablate & 12)
        return;
    if (dgl_sink.record_imm && dgl_sink.record_imm(imm.mode, imm.n, imm.v))
        return;
    dgl_assemble(imm.mode, imm.n, NULL, 0, imm.v);
}

MGA_HOT void dgl_imm_vertex(float x, float y, float z, float w) { imm_vertex(x, y, z, w); }

/* glArrayElement's coordinates of set u from its array: as glTexCoord with the array's size (q divided for the fixed
 * function, kept as given for programs: D10b, gap 4) */
static void array_coords(const dgl_array *a, GLint i, int u)
{
    float c[4] = { 0, 0, 0, 1 };
    float *d = u ? dgl_gl.cur_tex1 : dgl_gl.cur_tex;
    read_comps(a, i, c, a->size >= 4 ? 4 : 3, 0);
    if (a->size >= 4 || dgl_gl.texr_used) {
        memcpy(dgl_gl.cur_tq[u], c, sizeof c);
        dgl_gl.tq_live |= 1u << u;
        dgl_gl.tq_used |= c[3] != 1.0f;
        dgl_prog_attr_used |= c[3] != 1.0f;
        dgl_gl.texr_used = 1;
        if (c[3] != 1.0f && !(dgl_gl.proj_ok & 2))
            dgl_texq_given();                   /* (texq.c) */
    }
    if (c[3] != 1.0f && c[3] != 0.0f)
        c[0] /= c[3], c[1] /= c[3], c[2] /= c[3];
    d[0] = c[0], d[1] = c[1], dgl_gl.cur_texr[u] = c[2];
}

/* glArrayElement: the attribute commands for element i of each enabled array,
 * then (with the vertex array enabled) the vertex itself, as GL 1.1 defines. */
void APIENTRY glArrayElement(GLint i)
{
    dgl_vin v;
    memset(&v, 0, sizeof v);
    v.pos[3] = 1;
    if (dgl_gl.ca.enabled) {
        v.col[3] = 1;
        read_comps(&dgl_gl.ca, i, v.col, 4, 1);
        memcpy(dgl_gl.cur_color, v.col, sizeof v.col);
    }
    if (dgl_gl.ta.enabled)
        array_coords(&dgl_gl.ta, i, 0);
    if (dgl_gl.ta1.enabled)
        array_coords(&dgl_gl.ta1, i, 1);
    if (dgl_gl.na.enabled)
        read_normal(&dgl_gl.na, i, dgl_gl.cur_normal);
    if (dgl_gl.fca.enabled)
        dgl_fogc_element(i);                    /* (GL_EXT_fog_coord) */
    if (dgl_gl.va.enabled) {
        read_comps(&dgl_gl.va, i, v.pos, 4, 0);
        imm_vertex(v.pos[0], v.pos[1], v.pos[2], v.pos[3]);
    }
}

MGA_HOT void APIENTRY glVertex3f(GLfloat x, GLfloat y, GLfloat z) { imm_vertex(x, y, z, 1); }
MGA_HOT void APIENTRY glVertex2f(GLfloat x, GLfloat y) { imm_vertex(x, y, 0, 1); }
MGA_HOT void APIENTRY glVertex3fv(const GLfloat *v) { imm_vertex(v[0], v[1], v[2], 1); }
MGA_HOT void APIENTRY glTexCoord2f(GLfloat s, GLfloat t)
{
    dgl_gl.cur_tex[0] = s;
    dgl_gl.cur_tex[1] = t;
    if (dgl_gl.texr_used) {             /* (tq_live is only ever set with texr_used: nothing more on GLQuake's path) */
        dgl_gl.cur_texr[0] = 0;
        dgl_gl.tq_live &= ~1u;
    }
}

MGA_HOT void APIENTRY glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    dgl_gl.cur_color[0] = r; dgl_gl.cur_color[1] = g; dgl_gl.cur_color[2] = b; dgl_gl.cur_color[3] = a;
    if (dgl_gl.color_material)
        dgl_color_material_apply();
}
MGA_HOT void APIENTRY glColor3f(GLfloat r, GLfloat g, GLfloat b) { glColor4f(r, g, b, 1.0f); }
MGA_HOT void APIENTRY glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a)
{
    glColor4f(DGL_UB(r), DGL_UB(g), DGL_UB(b), DGL_UB(a));
}
MGA_HOT void APIENTRY glColor3ub(GLubyte r, GLubyte g, GLubyte b) { glColor4ub(r, g, b, 255); }

/* (nonfinite.c's note) The draw being assembled: whether it is immediate mode's, its mode and count (glBegin's or
 * dgl_nf_draw's), and the cache's index of a transformed vertex at clip position c (-1: none there) */
DGL_COLD int dgl_nf_draw_info(const float *c, GLint *idx, GLenum *mode, GLsizei *count)
{
    int s, im = imm.v && dgl_pl_v.p == (const unsigned char *)imm.v->pos;
    *idx = -1;
    for (s = 0; c && s < VCACHE; s++)
        if (vc.gen[s] == vc.cur && !memcmp(&dgl_vslot[s].x, c, 4 * sizeof *c)) {
            *idx = vc.key[s];
            break;
        }
    *mode = im ? imm.mode : dgl_nf_draw.mode;
    *count = im ? imm.n : dgl_nf_draw.count;
    return im;
}
