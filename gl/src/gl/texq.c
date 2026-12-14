/* texq.c - the q of texture coordinate sets 0 and 1 as given (glTexCoord4, glMultiTexCoord4, a size-4 coordinate
 * array) divided at each pixel, not at the vertices (docs/backend-interface.md, "texq"). NFSIISE (NFS II SE's Glide
 * on OpenGL) draws pre-transformed vertices under a glOrtho, w 1, with glTexCoord4f(s/w, t/w, 0, 1/w): q carries the
 * perspective. GL interpolates s, t, r and q and takes s/q, t/q, r/q at each pixel; divided at the vertices (as
 * glTexCoord4 always did here) the texture is affine and warps along the triangles' edges.
 *
 * The fixed function keeps dividing q out at glTexCoord4 (cur_tex, the vertices' tex); what is kept here is each
 * vertex's q, from the first q other than 1 a context is given on (dgl_texq_given: dgl_gl.proj_ok's bit 1, where the
 * back end takes q, dgl_gl.texq_ok): immediate mode's vertices' (dgl_texq_keep, from vertex.c's imm_extra), a display
 * list's primitives' (their snapshots; a list recorded from arrays has its vertices divided by their q, as
 * glArrayElement's are), and the arrays' own (read at each draw). A draw whose vertices' q varies on a unit that
 * draws a texture (dgl_texq_draw, each draw) is drawn by vertex.c's general path with that unit's coordinates
 * undivided and q in dgl_cvtx.q / q1 (its bit in dgl_gl.tex_proj, as D10's projective units): a back end with
 * dgl_caps.proj_tex divides at each pixel; one with dgl_caps.q_rhw multiplies its 1/w by q (dgl_texq_fold). A q the
 * same at every vertex of an immediate-mode primitive changes nothing there (the divided coordinates are exact): only
 * an array's q, never divided before, counts whenever it isn't 1. A unit with texture generation keeps its old way
 * (q 1 then).
 *
 * Cold: none of it runs unless a program gives a q other than 1 (or an array of four for set 0 or 1). DJGPP builds
 * put its code after all other code (DGL_COLD; gl/Makefile: -ffunction-sections, -fno-jump-tables, -fdata-sections,
 * so nothing of it lands among the hot objects' code or statics); its state is in buffers made at first use and at
 * dgl_gl's end. */
#include "gl_state.h"
#include "gl_draw.h"
#include "../dgl/dgl.h"
#include <stdlib.h>
#include <string.h>

static float (*imm_q)[2];               /* immediate mode's vertices' q of sets 0 and 1 (dgl_texq_keep) */
static int imm_cap, imm_n;
static unsigned imm_var, imm_any;       /* bit u: set u's q varies among them; isn't 1 at one of them */
static int imm_lost;                    /* (no memory: the primitive's q not kept) */

/* A list's primitive's q (lists.c): bit u of var, set u's varies; the vertices' q */
typedef struct { unsigned var; int n; float q[][2]; } texq_snap;
static const texq_snap *list_s;         /* while a list's primitive plays (list_on): its q, NULL: all 1 */
static int list_on;

/* (every function out of line and after all other code, DGL_COLD: -ffunction-sections alone would put them before
 * vertex.c's hot ones, which follow in the link; the statics in sections of their own: gl/Makefile) */
static float set_q(int u) { return dgl_gl.tq_live >> u & 1u ? dgl_gl.cur_tq[u][3] : 1.0f; }

/* A q other than 1 given to set 0 or 1 (or an array of four): from now on each vertex's is kept, where the back end
 * takes q. (The vertices before it in a primitive had q 1: dgl_texq_keep fills them in.) */
DGL_COLD void dgl_texq_given(void)
{
    if ((dgl_gl.proj_ok & 2) || !dgl_gl.texq_ok)
        return;
    dgl_gl.proj_ok |= 2;
    imm_n = 0, imm_var = imm_any = 0, imm_lost = 0;
}

/* Immediate mode's vertex index: sets 0 and 1's current q kept with it (index 0 starts a primitive) */
DGL_COLD void dgl_texq_keep(int index)
{
    const float q0 = set_q(0), q1 = set_q(1);
    if (index == 0)
        imm_n = 0, imm_var = imm_any = 0, imm_lost = 0;
    if (index >= imm_cap) {
        int nc = imm_cap ? imm_cap * 2 : 256;
        void *n;
        while (nc <= index)
            nc *= 2;
        if (!(n = realloc(imm_q, (size_t)nc * sizeof *imm_q))) {
            imm_lost = 1;
            return;
        }
        imm_q = (float (*)[2])n, imm_cap = nc;
    }
    for (; imm_n < index; imm_n++)
        imm_q[imm_n][0] = imm_q[imm_n][1] = 1.0f;
    imm_q[index][0] = q0, imm_q[index][1] = q1;
    imm_n = index + 1;
    imm_any |= (unsigned)(q0 != 1.0f) | (unsigned)(q1 != 1.0f) << 1;
    imm_var |= (unsigned)(q0 != imm_q[0][0]) | (unsigned)(q1 != imm_q[0][1]) << 1;
}

/* ---- The arrays ------------------------------------------------------------------------------------------------- */

static int type_size(GLenum t) { return t == GL_SHORT ? 2 : t == GL_DOUBLE ? 8 : 4; }

/* Element i's q of a coordinate array of four (floats, doubles, shorts or ints: glTexCoordPointer's types) */
static DGL_COLD float array_q(const dgl_array *a, GLint i)
{
    const size_t stride = a->stride ? (size_t)a->stride : (size_t)(a->size * type_size(a->type));
    const unsigned char *p = (const unsigned char *)dgl_buffer_address(a->buf, a->ptr) + (size_t)i * stride +
                             3 * (size_t)type_size(a->type);
    switch (a->type) {
    case GL_DOUBLE: { double d; memcpy(&d, p, sizeof d); return (float)d; }
    case GL_SHORT: { short s; memcpy(&s, p, sizeof s); return s; }
    case GL_INT: { int k; memcpy(&k, p, sizeof k); return (float)k; }
    default: { float f; memcpy(&f, p, sizeof f); return f; }
    }
}

static const dgl_array *array_of(int u)
{
    const dgl_array *a = u ? &dgl_gl.ta1 : &dgl_gl.ta;
    return a->enabled && a->size >= 4 ? a : NULL;
}

/* ---- A draw ----------------------------------------------------------------------------------------------------- */

/* The units whose vertices carry a q of their own in the draw about to be assembled: imm NULL, the arrays' elements
 * (idx[0..count), or first on); else immediate mode's vertices or the list's primitive playing. Only units that draw
 * a texture, without texture generation. */
static DGL_COLD unsigned units(GLsizei count, const GLint *idx, GLint first, const void *imm)
{
    unsigned b = 0, on = 0;
    int u;
    if (dgl_gl.texture_2d || dgl_gl.texture_cube[0] || dgl_gl.texture_rect[0])
        on |= 1u;
    if (dgl_gl.texture_2d1 || dgl_gl.texture_cube[1] || dgl_gl.texture_rect[1])
        on |= 2u;
    if (dgl_gl.texgen_on[0])
        on &= ~1u;
    if (dgl_gl.texgen_on[1])
        on &= ~2u;
    if (!on)
        return 0;
    if (imm)
        b = list_on ? (list_s ? list_s->var : 0u) : imm_lost || imm_n < count ? 0u : imm_var;
    else
        for (u = 0; u < 2; u++) {
            const dgl_array *a = array_of(u);
            GLsizei k;
            if (!a || !(on >> u & 1u))
                continue;
            for (k = 0; k < count; k++)
                if (array_q(a, idx ? idx[k] : first + k) != 1.0f) {
                    b |= 1u << u;
                    break;
                }
        }
    return b & on;
}

/* (vertex.c's assemble, while proj_ok has bit 1, after D10's units are in tex_proj) the draw's tex_vq, its units in
 * tex_proj too; none where tex_proj is 0xFF (progdraw.c's draws: a program's coordinates, q undivided) */
DGL_COLD void dgl_texq_draw(GLsizei count, const GLint *idx, GLint first, const void *imm)
{
    dgl_gl.tex_vq = dgl_gl.tex_proj == 0xFFu ? 0u : units(count, idx, first, imm);
    dgl_gl.tex_proj |= dgl_gl.tex_vq;
}

/* The draw's vertex i's q of set u (imm as for units()) */
DGL_COLD float dgl_texq_vertex(GLint i, const void *imm, int u)
{
    if (!imm) {
        const dgl_array *a = array_of(u);
        return a ? array_q(a, i) : set_q(u);
    }
    if (list_on)
        return list_s && i < list_s->n ? list_s->q[i][u] : 1.0f;
    return !imm_lost && i < imm_n ? imm_q[i][u] : 1.0f;
}

/* ---- Display lists ---------------------------------------------------------------------------------------------- */

static DGL_COLD texq_snap *snap_new(int n)
{
    texq_snap *s = (texq_snap *)malloc(sizeof *s + (size_t)n * sizeof s->q[0]);
    if (s)
        s->n = n, s->var = 0;
    return s;
}

/* A compiled immediate-mode primitive's q (NULL: all 1) */
DGL_COLD void *dgl_texq_snapshot_imm(int count)
{
    texq_snap *s;
    if (!(dgl_gl.proj_ok & 2) || imm_lost || !imm_any || count <= 0 || imm_n < count || !(s = snap_new(count)))
        return NULL;
    memcpy(s->q, imm_q, (size_t)count * sizeof s->q[0]);
    s->var = imm_var;
    return s;
}

/* A compiled array draw's vertices lo..hi (v: their copies, from lo): an array of four's q divides their coordinates
 * there (as glArrayElement divides them), and is kept where it isn't 1 (NULL: all 1) */
DGL_COLD void *dgl_texq_snapshot_arrays(GLint lo, GLint hi, dgl_vin *v)
{
    texq_snap *s = NULL;
    GLint k;
    int u;
    if (!array_of(0) && !array_of(1))
        return NULL;
    for (u = 0; u < 2; u++) {
        const dgl_array *a = array_of(u);
        if (!a)
            continue;
        for (k = lo; k <= hi; k++) {
            const float q = array_q(a, k);
            dgl_vin *o = &v[k - lo];
            if (q == 1.0f)
                continue;
            if (q != 0.0f) {
                float *c = u ? o->tex1 : o->tex;
                c[0] /= q, c[1] /= q, o->texr[u] /= q;
            }
            if (!s) {
                GLint j;
                if (!(s = snap_new((int)(hi - lo + 1))))
                    return NULL;
                for (j = 0; j < s->n; j++)
                    s->q[j][0] = s->q[j][1] = 1.0f;
            }
            s->q[k - lo][u] = q;
        }
    }
    if (s)
        for (k = 1; k < s->n; k++)
            s->var |= (unsigned)(s->q[k][0] != s->q[0][0]) | (unsigned)(s->q[k][1] != s->q[0][1]) << 1;
    return s;
}

DGL_COLD void dgl_texq_list_use(const void *snap) { list_s = (const texq_snap *)snap, list_on = 1; }
DGL_COLD void dgl_texq_list_done(void) { list_s = NULL, list_on = 0; }

/* ---- Back ends whose units share the vertex's 1/w (dgl_caps.q_rhw) ---------------------------------------------- */

/* For a vertex c of a draw with units in dgl_gl.tex_proj (their s, t, r undivided, q in c->q / q1): those units'
 * coordinates divided by their own q, in place, and the weight the back end multiplies its 1/w by for the textures
 * (its colours, fog and depth keep the vertex's 1/w): |q| of the unit drawn, or of unit 0 when both are (every such
 * back end draws GL's unit 0 on its first map then). Exact when the units drawn share q at each vertex (NFSIISE's
 * one unit; two given the same q); a unit 1 whose q differs from unit 0's has its coordinates divided at the
 * vertices and interpolated by unit 0's weights (said once, DGL-WARN). A q of 0, or not finite, divides nothing and
 * weighs 1 (as glTexCoord4 leaves the coordinates then). */
DGL_COLD float dgl_texq_fold(dgl_cvtx *c)
{
    static int warned;
    const float q0 = dgl_gl.tex_proj & 1u ? c->q : 1.0f, q1 = dgl_gl.tex_proj & 2u ? c->q1 : 1.0f;
    const int on0 = dgl_gl.texture_2d || dgl_gl.texture_cube[0] || dgl_gl.texture_rect[0];
    const int on1 = dgl_gl.texture_2d1 || dgl_gl.texture_cube[1] || dgl_gl.texture_rect[1];
    const float qr = on0 || !on1 ? q0 : q1;
    if (dgl_gl.tex_proj & 1u && q0 != 0.0f && __builtin_isfinite(q0)) {
        const float r = 1.0f / q0;
        c->s *= r, c->t *= r, c->tr *= r;
    }
    if (dgl_gl.tex_proj & 2u && q1 != 0.0f && __builtin_isfinite(q1)) {
        const float r = 1.0f / q1;
        c->s1 *= r, c->t1 *= r, c->tr1 *= r;
    }
    if (on0 && on1 && q0 != q1 && !warned) {
        static const char note[] __attribute__((section(".rodata.dgl_texq"))) =
            "DGL-WARN texture units 0 and 1 with different q share one 1/w on this card: unit 1's coordinates divided "
            "at the vertices";
        warned = 1;
        DGL_WARN("%s", note);
    }
    return qr != 0.0f && __builtin_isfinite(qr) ? __builtin_fabsf(qr) : 1.0f;
}
