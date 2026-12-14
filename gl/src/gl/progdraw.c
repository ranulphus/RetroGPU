/* progdraw.c - drawing with ARB programs where the card's own engine didn't take the draw (D7, D8; gl_draw.h):
 * every vertex's inputs fetched (the conventional attributes and the sixteen generic ones), the vertex program run
 * by pir's interpreter (the bound one, or the fixed function's generated one when only a fragment program is on),
 * its results into wide vertices (dgl_pvtx), clipped, and handed to the sink's ptriangle, pline and ppoint (the
 * soft renderer's, which runs the fragment program; a card's for a vertex program over its native limits).
 * Correct rather than fast: the soft renderer's path and the reference. */
#include "gl_draw.h"
#include "gl_prog.h"
#include "progparse.h"
#include "mga/x87math.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- Immediate mode's program attributes (kept with each vertex while a program is on, or a list compiles) ----- */

/* generics 1-15, sets 2-7 (D8), and sets 0-1 as given, q too (D10b, gap 4) */
typedef struct { float g[15][4], tc[DGL_COORD_SETS - 2][4], tq[2][4]; } imm_extra;
static imm_extra *imm_attr;             /* [vertex] */
static int imm_cap, imm_n;              /* (imm_n: the vertices kept since the primitive's first) */
static const imm_extra *imm_over;       /* while a list's primitive plays: its snapshot (NULL: none) in their place */
static int imm_over_n, imm_over_on;

/* Set u's coordinates now as a program reads them: as given (q too), or the fixed function's (r 0 until given) */
static void raw_coords(int u, float d[4])
{
    if (dgl_gl.tq_live >> u & 1u)
        memcpy(d, dgl_gl.cur_tq[u], 4 * sizeof *d);
    else {
        const float *c = u ? dgl_gl.cur_tex1 : dgl_gl.cur_tex;
        d[0] = c[0], d[1] = c[1], d[2] = dgl_gl.texr_used ? dgl_gl.cur_texr[u] : 0.0f, d[3] = 1.0f;
    }
}

static void keep_imm(int index)
{
    dgl_fogc_keep(index);                       /* (GL_EXT_fog_coord: its coordinate, fogcoord.c's) */
    if (!dgl_progs_on && !dgl_list_compiling)
        return;                                 /* (kept for the fog's source alone: the coordinate only) */
    if (index == 0)
        imm_n = 0;
    if (index >= imm_cap) {
        int nc = imm_cap ? imm_cap * 2 : 1024;
        void *n;
        while (nc <= index)
            nc *= 2;
        if (!(n = realloc(imm_attr, (size_t)nc * sizeof *imm_attr)))
            return;
        imm_attr = (imm_extra *)n;
        imm_cap = nc;
    }
    memcpy(imm_attr[index].g, dgl_gl.vattr[1], sizeof imm_attr[index].g);
    memcpy(imm_attr[index].tc, dgl_gl.cur_tcx, sizeof imm_attr[index].tc);
    raw_coords(0, imm_attr[index].tq[0]);
    raw_coords(1, imm_attr[index].tq[1]);
    imm_n = index + 1;
}

/* ---- Inputs --------------------------------------------------------------------------------------------------- */

void dgl_fetch_vertex(GLint i, dgl_vin *v);     /* vertex.c: element i of the conventional arrays */

static int type_size(GLenum t)
{
    switch (t) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: return 2;
    case GL_DOUBLE: return 8;
    default: return 4;
    }
}

/* A generic array's element i: (0, 0, 0, 1) filled from its size; normalised as GL_ARB_vertex_program says
 * (signed: (2c + 1) / (2^n - 1); unsigned: c / (2^n - 1)) */
static void read_generic(const dgl_array *a, int norm, GLint i, float out[4])
{
    const unsigned char *p = (const unsigned char *)dgl_buffer_address(a->buf, a->ptr) +
                             (size_t)i * (a->stride ? (size_t)a->stride : (size_t)(a->size * type_size(a->type)));
    int k;
    out[0] = out[1] = out[2] = 0.0f, out[3] = 1.0f;
    for (k = 0; k < a->size && k < 4; k++)
        switch (a->type) {
        case GL_BYTE: { const int c = ((const signed char *)p)[k]; out[k] = norm ? (2 * c + 1) / 255.0f : (float)c; break; }
        case GL_UNSIGNED_BYTE: out[k] = norm ? p[k] / 255.0f : (float)p[k]; break;
        case GL_SHORT: { const int c = ((const short *)p)[k]; out[k] = norm ? (2 * c + 1) / 65535.0f : (float)c; break; }
        case GL_UNSIGNED_SHORT: { const int c = ((const unsigned short *)p)[k]; out[k] = norm ? c / 65535.0f : (float)c; break; }
        case GL_INT: {
            const double c = ((const int *)p)[k];
            out[k] = (float)(norm ? (2 * c + 1) / 4294967295.0 : c);
            break;
        }
        case GL_UNSIGNED_INT: {
            const double c = ((const unsigned *)p)[k];
            out[k] = (float)(norm ? c / 4294967295.0 : c);
            break;
        }
        case GL_DOUBLE: out[k] = (float)((const double *)p)[k]; break;
        default: out[k] = ((const float *)p)[k]; break;
        }
}

/* The program attributes kept with an immediate (or a list's) vertex i, or NULL */
static const imm_extra *extra_of(GLint i)
{
    if (imm_over_on)
        return i < imm_over_n && imm_over ? &imm_over[i] : NULL;
    return dgl_progs_on && imm_attr && i < imm_n ? &imm_attr[i] : NULL;
}

/* The vertex program's inputs for vertex i (from the arrays, or immediate mode's vertex i) */
static void inputs(GLint i, const dgl_vin *imm, float in[PIR_VI_COUNT][4])
{
    dgl_vin v;
    int g;
    const imm_extra *ex = imm ? extra_of(i) : NULL;
    memset(in, 0, sizeof(float) * PIR_VI_COUNT * 4);
    if (imm)
        v = imm[i];
    else
        dgl_fetch_vertex(i, &v);
    memcpy(in[PIR_VI_POS], v.pos, sizeof in[0]);
    in[PIR_VI_NORMAL][0] = v.nrm[0], in[PIR_VI_NORMAL][1] = v.nrm[1], in[PIR_VI_NORMAL][2] = v.nrm[2];
    in[PIR_VI_NORMAL][3] = 1.0f;
    if (!dgl_gl.nrm_used && !(!imm && dgl_gl.na.enabled))
        in[PIR_VI_NORMAL][0] = in[PIR_VI_NORMAL][1] = 0.0f, in[PIR_VI_NORMAL][2] = 1.0f;
    memcpy(in[PIR_VI_COL0], v.col, sizeof in[0]);
    in[PIR_VI_COL1][3] = 1.0f;                                  /* (no secondary colour in DOS-GL: black) */
    in[PIR_VI_TEX0][0] = v.tex[0], in[PIR_VI_TEX0][1] = v.tex[1], in[PIR_VI_TEX0][2] = v.texr[0];
    in[PIR_VI_TEX0][3] = 1.0f;
    in[PIR_VI_TEX0 + 1][0] = v.tex1[0], in[PIR_VI_TEX0 + 1][1] = v.tex1[1], in[PIR_VI_TEX0 + 1][2] = v.texr[1];
    in[PIR_VI_TEX0 + 1][3] = 1.0f;
    for (g = 0; g < DGL_COORD_SETS; g++) {     /* (arrays as given, q too; D8's sets 2-7 from their own state) */
        const dgl_array *a = dgl_tc_array(g);
        float *d = in[PIR_VI_TEX0 + g];
        if (!imm && a->enabled)
            read_generic(a, 0, i, d);
        else if (g < 2) {                       /* (D10b: as given, q too: kept with the vertex, or GL's now) */
            if (ex)
                memcpy(d, ex->tq[g], sizeof in[0]);
            else if (!imm)
                raw_coords(g, d);
            else if (dgl_gl.proj_ok & 2) {      /* (texq.c's q of an immediate or a list's vertex: undivided) */
                const float q = dgl_texq_vertex(i, imm, g);
                if (q != 0.0f)
                    d[0] *= q, d[1] *= q, d[2] *= q;
                d[3] = q;
            }
        } else if (ex)
            memcpy(d, ex->tc[g - 2], sizeof in[0]);
        else
            memcpy(d, dgl_gl.cur_tcx[g - 2], sizeof in[0]);
    }
    in[PIR_VI_WEIGHT][3] = in[PIR_VI_FOG][3] = 1.0f;
    in[PIR_VI_FOG][0] = dgl_fogc_vertex(i, imm);   /* (GL_EXT_fog_coord's: vertex.fogcoord, (f, 0, 0, 1)) */
    for (g = 1; g < 16; g++) {
        float *d = in[PIR_VI_GENERIC0 + g];
        if (!imm && dgl_gl.vattr_arr[g].enabled)
            read_generic(&dgl_gl.vattr_arr[g], (int)(dgl_gl.vattr_norm >> g & 1u), i, d);
        else if (ex)
            memcpy(d, ex->g[g - 1], sizeof in[0]);
        else
            memcpy(d, dgl_gl.vattr[g], sizeof in[0]);
    }
    memcpy(in[PIR_VI_GENERIC0], in[PIR_VI_POS], sizeof in[0]);  /* (generic 0 is the position) */
}

/* ---- Display lists' snapshots (D10b): a program's attributes of each vertex recorded, installed while it plays -- */

void *dgl_prog_snapshot_imm(int count)
{
    imm_extra *s;
    if (!dgl_prog_attr_used || count <= 0 || imm_n < count || !imm_attr || !(s = malloc((size_t)count * sizeof *s)))
        return NULL;
    memcpy(s, imm_attr, (size_t)count * sizeof *s);
    return s;
}

void *dgl_prog_snapshot_arrays(GLint lo, GLint hi)
{
    imm_extra *s;
    GLint k;
    int g;
    if (!dgl_prog_attr_used || hi < lo || !(s = malloc((size_t)(hi - lo + 1) * sizeof *s)))
        return NULL;
    for (k = lo; k <= hi; k++) {
        imm_extra *e = &s[k - lo];
        for (g = 0; g < DGL_COORD_SETS; g++) {
            const dgl_array *a = dgl_tc_array(g);
            float *d = g < 2 ? e->tq[g] : e->tc[g - 2];
            if (a->enabled)
                read_generic(a, 0, k, d);
            else if (g < 2)
                raw_coords(g, d);
            else
                memcpy(d, dgl_gl.cur_tcx[g - 2], 4 * sizeof *d);
        }
        for (g = 1; g < 16; g++)
            if (dgl_gl.vattr_arr[g].enabled)
                read_generic(&dgl_gl.vattr_arr[g], (int)(dgl_gl.vattr_norm >> g & 1u), k, e->g[g - 1]);
            else
                memcpy(e->g[g - 1], dgl_gl.vattr[g], 4 * sizeof(float));
    }
    return s;
}

void dgl_prog_imm_use(const void *snap, int n)
{
    imm_over = (const imm_extra *)snap;
    imm_over_n = snap ? n : 0;
    imm_over_on = 1;
}

void dgl_prog_imm_done(void) { imm_over = NULL, imm_over_n = 0, imm_over_on = 0; }

/* The draw's vertex i as a vertex program reads it (D7: a card's own transform packs its slots from these) */
void dgl_prog_fetch(GLint i, float in[PIR_VI_COUNT][4])
{
    inputs(i, dgl_draw_imm(), in);                         /* (an immediate draw's vertex i too) */
}

/* ---- Vertices --------------------------------------------------------------------------------------------------- */

static const pir_prog *vprog;           /* the draw's vertex program and its constants */
static const float (*vconst)[4];
static int user_vp, two_side, psize_from_vp;

static float clamp01(float v) { return v < 0 ? 0.0f : v > 1 ? 1.0f : v; }

/* GL_ARB_point_parameters: the size from the eye distance (the fixed function's points) */
static float point_size_of(const float pos[4], float *fade)
{
    const float *mv = dgl_gl.mv.stack[dgl_gl.mv.depth - 1].m;
    float e[3], d, s;
    int k;
    for (k = 0; k < 3; k++)
        e[k] = mv[k] * pos[0] + mv[4 + k] * pos[1] + mv[8 + k] * pos[2] + mv[12 + k] * pos[3];
    d = mga_sqrtf(e[0] * e[0] + e[1] * e[1] + e[2] * e[2]);
    s = dgl_gl.point_att[0] + dgl_gl.point_att[1] * d + dgl_gl.point_att[2] * d * d;
    s = dgl_gl.point_size * (s > 0 ? mga_sqrtf(1.0f / s) : 1.0f);
    if (s < dgl_gl.point_min) s = dgl_gl.point_min;
    if (s > dgl_gl.point_max) s = dgl_gl.point_max;
    *fade = 1.0f;
    if (s < dgl_gl.point_fade && dgl_gl.point_fade > 0) {   /* (thinner than the threshold: faded instead) */
        const float r = s / dgl_gl.point_fade;
        *fade = r * r;
        s = dgl_gl.point_fade;
    }
    return s;
}

/* A result not finite (docs/backend-interface.md, "Non-finite vertices"): the position (a program's arithmetic can
 * make NaN from finite inputs: RCP of 0, LG2 of a negative), or an enabled clip distance (its cut would interpolate
 * from NaN). Either drops the vertex's primitives: vtx() gives NULL, and ptri, pline and ppoint draw nothing. A
 * point size, the program's or by distance, is put in the range instead (NaN to 1, past 64 to 64): a sprite's corners
 * would be NaN, or far enough out to hang a setup. */
static int nf_result(dgl_pvtx *o)
{
    unsigned bad = (unsigned)dgl_nf4(&o->x), u;
    int k;
    for (k = 0; k < 6; k++)
        if (dgl_gl.clip_enabled >> k & 1u) {
            const float d[4] = { o->clipd[k], 0, 0, 0 };
            bad |= (unsigned)dgl_nf4(d);
        }
    memcpy(&u, &o->psize, sizeof u);
    if ((u & 0x7F800000u) == 0x7F800000u)
        o->psize = u == 0x7F800000u ? 64.0f : 1.0f;
    else if (o->psize > 64.0f)
        o->psize = 64.0f;                       /* (the largest size, as glPointSize's: raster.c) */
    return (int)bad;
}

static DGL_COLD int nf_drop(GLint i, const dgl_pvtx *o)
{
    if (dgl_nf_hook)
        dgl_nf_hook(&o->x, i, DGL_NF_PROG);
    return -1;
}

static int make(GLint i, const dgl_vin *imm, dgl_pvtx *o)
{
    float in[PIR_VI_COUNT][4], out[PIR_VO_COUNT][4];
    pir_env e;
    int k, c;
    inputs(i, imm, in);
    memset(out, 0, sizeof out);
    out[PIR_VO_COL0][3] = out[PIR_VO_COL1][3] = 1.0f;          /* (results a program doesn't write: GL's) */
    for (k = 0; k < 8; k++)
        out[PIR_VO_TEX0 + k][3] = 1.0f;
    out[PIR_VO_PSIZ][0] = dgl_gl.point_size;
    memset(&e, 0, sizeof e);
    e.in = (const float (*)[4])in, e.out = out, e.k = vconst;
    if (pir_run(vprog, &e) != 0)
        return -1;
    o->x = out[PIR_VO_HPOS][0], o->y = out[PIR_VO_HPOS][1], o->z = out[PIR_VO_HPOS][2], o->w = out[PIR_VO_HPOS][3];
    for (c = 0; c < 4; c++) {
        o->col[0][c] = clamp01(out[PIR_VO_COL0][c]), o->col[1][c] = clamp01(out[PIR_VO_COL1][c]);
        o->bcol[0][c] = clamp01(out[two_side ? PIR_VO_BCOL0 : PIR_VO_COL0][c]);
        o->bcol[1][c] = clamp01(out[two_side ? PIR_VO_BCOL1 : PIR_VO_COL1][c]);
    }
    o->fog = out[PIR_VO_FOGC][0];
    memcpy(o->tex, out[PIR_VO_TEX0], sizeof o->tex);
    for (k = 0; k < 6; k++)
        o->clipd[k] = (dgl_gl.clip_enabled >> k & 1u) ? out[PIR_VO_CLIP0 + k][0] : 1.0f;
    if (psize_from_vp)
        o->psize = out[PIR_VO_PSIZ][0];
    else {
        float fade;
        o->psize = point_size_of(in[PIR_VI_POS], &fade);
        o->col[0][3] *= fade, o->bcol[0][3] *= fade;
    }
    if (__builtin_expect(nf_result(o), 0))
        return nf_drop(i, o);
    return 0;
}

/* A small cache by index, as vertex.c's: shared vertices run once */
#define PC 64
typedef struct { GLint key; unsigned gen; dgl_pvtx v; } pc_slot;
static pc_slot *pc;                     /* (PC slots, allocated at the first program draw) */
static unsigned pc_gen;

static const dgl_vin *imm_cur;          /* (the draw's immediate-mode vertices, or NULL: the arrays) */

static const dgl_pvtx *vtx(GLint i)
{
    const unsigned slot = (unsigned)i & (PC - 1);
    if (!pc && !(pc = (pc_slot *)calloc(PC, sizeof *pc)))
        return NULL;
    if (pc[slot].gen != pc_gen || pc[slot].key != i) {
        if (make(i, imm_cur, &pc[slot].v) != 0) {
            pc[slot].gen = pc_gen - 1;          /* (the slot's vertex is gone: made again when next asked for) */
            return NULL;
        }
        pc[slot].key = i, pc[slot].gen = pc_gen;
    }
    return &pc[slot].v;
}

/* ---- Clipping (the view volume and the user planes' distances, in clip space) -------------------------------- */

#define NF ((int)(sizeof(dgl_pvtx) / sizeof(float)))

static void lerp(dgl_pvtx *o, const dgl_pvtx *a, const dgl_pvtx *b, float t)
{
    const float *pa = (const float *)a, *pb = (const float *)b;
    float *po = (float *)o;
    int k;
    for (k = 0; k < NF; k++)
        po[k] = pa[k] + (pb[k] - pa[k]) * t;
}

static float plane_d(const dgl_pvtx *v, int p)
{
    switch (p) {
    case 0: return v->w + v->x;
    case 1: return v->w - v->x;
    case 2: return v->w + v->y;
    case 3: return v->w - v->y;
    case 4: return v->w + v->z;
    case 5: return v->w - v->z;
    default: return v->clipd[p - 6];
    }
}

/* in (n vertices) clipped into out; the count (0: nothing left) */
static int clip_poly(const dgl_pvtx *in, int n, dgl_pvtx *out)
{
    static dgl_pvtx buf[2][24];
    const dgl_pvtx *src = in;
    int p, i, m = n, cur = 0;
    for (p = 0; p < 12; p++) {
        dgl_pvtx *dst;
        int any = 0;
        if (p >= 6 && !(dgl_gl.clip_enabled >> (p - 6) & 1u))
            continue;
        for (i = 0; i < m; i++)
            if (plane_d(&src[i], p) < 0)
                any = 1;
        if (!any)
            continue;
        dst = buf[cur];
        {
            int k = 0;
            for (i = 0; i < m && k < 22; i++) {
                const dgl_pvtx *a = &src[i], *b = &src[(i + 1) % m];
                const float da = plane_d(a, p), db = plane_d(b, p);
                if (da >= 0)
                    dst[k++] = *a;
                if ((da >= 0) != (db >= 0))
                    lerp(&dst[k++], a, b, da / (da - db));
            }
            m = k;
        }
        src = dst;
        cur ^= 1;
        if (m < 3)
            return 0;
    }
    if (src != in)
        for (i = 0; i < m; i++)                 /* (cut: finite vertices past about 1e37 can make NaN ones) */
            if (dgl_nf4(&src[i].x))
                return 0;
    memcpy(out, src, (size_t)m * sizeof *out);
    return m;
}

static void ptri(GLint a, GLint b, GLint c, GLint prov)
{
    const dgl_pvtx *A = vtx(a), *B = vtx(b), *C = vtx(c), *P = vtx(prov);
    dgl_pvtx in[3], out[24];
    int n, i;
    if (!A || !B || !C || !P || !dgl_sink.ptriangle)
        return;
    in[0] = *A, in[1] = *B, in[2] = *C;
    n = clip_poly(in, 3, out);
    for (i = 1; i + 1 < n; i++)
        dgl_sink.ptriangle(&out[0], &out[i], &out[i + 1], P, two_side);
}

static void pline(GLint a, GLint b)
{
    const dgl_pvtx *A = vtx(a), *B = vtx(b);
    dgl_pvtx in[2];
    int p;
    if (!A || !B || !dgl_sink.pline)
        return;
    in[0] = *A, in[1] = *B;
    for (p = 0; p < 12; p++) {
        float da, db;
        if (p >= 6 && !(dgl_gl.clip_enabled >> (p - 6) & 1u))
            continue;
        da = plane_d(&in[0], p), db = plane_d(&in[1], p);
        if (da < 0 && db < 0)
            return;
        if (da < 0)
            lerp(&in[0], &in[0], &in[1], da / (da - db));
        else if (db < 0)
            lerp(&in[1], &in[0], &in[1], da / (da - db));
    }
    if (dgl_nf4(&in[0].x) | dgl_nf4(&in[1].x))
        return;                                 /* (as clip_poly's) */
    dgl_sink.pline(&in[0], &in[1]);
}

static void ppoint(GLint a)
{
    const dgl_pvtx *A = vtx(a);
    int p;
    if (!A || !dgl_sink.ppoint)
        return;
    for (p = 0; p < 12; p++) {
        if (p >= 6 && !(dgl_gl.clip_enabled >> (p - 6) & 1u))
            continue;
        if (plane_d(A, p) < 0)
            return;
    }
    dgl_sink.ppoint(A);
}

/* ---- The draw ------------------------------------------------------------------------------------------------- */

static void draw(GLenum mode, GLsizei count, const GLint *idx, GLint first, const void *imm_v)
{
    const dgl_vin *imm = (const dgl_vin *)imm_v;
    const dgl_program *vp;
    int lo, hi;
    GLsizei i;
#define I(k) (idx ? idx[k] : first + (k))
    vp = dgl_prog_current(PIR_VERTEX, &lo, &hi);
    if (vp) {
        vprog = &vp->ap->prog;
        vconst = (const float (*)[4])vp->ap->tab.v;
        user_vp = 1;
        two_side = dgl_gl.vp_two_side;
        psize_from_vp = dgl_gl.vp_point_size;
    } else {
        const dgl_ffv_entry *ff = dgl_ffv_current(&lo, &hi);
        if (!ff)
            return;
        vprog = &ff->prog;
        vconst = (const float (*)[4])ff->table.v;
        user_vp = 0;
        two_side = dgl_gl.lighting && dgl_gl.light_two_side;
        psize_from_vp = 0;
    }
    pc_gen++;
    imm_cur = imm;
    switch (mode) {
    case GL_POINTS:
        for (i = 0; i < count; i++)
            ppoint(I(i));
        break;
    case GL_LINES:
        for (i = 0; i + 1 < count; i += 2)
            pline(I(i), I(i + 1));
        break;
    case GL_LINE_STRIP: case GL_LINE_LOOP:
        for (i = 0; i + 1 < count; i++)
            pline(I(i), I(i + 1));
        if (mode == GL_LINE_LOOP && count > 2)
            pline(I(count - 1), I(0));
        break;
    case GL_TRIANGLES:
        for (i = 0; i + 2 < count; i += 3)
            ptri(I(i), I(i + 1), I(i + 2), I(i + 2));
        break;
    case GL_TRIANGLE_STRIP:
        for (i = 0; i + 2 < count; i++)
            if (i & 1) ptri(I(i + 1), I(i), I(i + 2), I(i + 2));
            else       ptri(I(i), I(i + 1), I(i + 2), I(i + 2));
        break;
    case GL_TRIANGLE_FAN:
        for (i = 1; i + 1 < count; i++)
            ptri(I(0), I(i), I(i + 1), I(i + 1));
        break;
    case GL_QUADS:                              /* (vertex.c's splits: the diagonals Mesa draws) */
        for (i = 0; i + 3 < count; i += 4) {
            ptri(I(i), I(i + 1), I(i + 2), I(i + 3));
            ptri(I(i), I(i + 2), I(i + 3), I(i + 3));
        }
        break;
    case GL_QUAD_STRIP:
        for (i = 0; i + 3 < count; i += 2) {
            ptri(I(i), I(i + 1), I(i + 3), I(i + 3));
            ptri(I(i), I(i + 3), I(i + 2), I(i + 3));
        }
        break;
    case GL_POLYGON:
        for (i = 1; i + 1 < count; i++)
            ptri(I(0), I(i), I(i + 1), I(0));
        break;
    }
    imm_cur = NULL;
#undef I
}

void dgl_progdraw_install(void)
{
    dgl_prog_draw = draw;
    dgl_prog_imm = keep_imm;
    dgl_prog_gate = dgl_prog_draw_ok;
}
