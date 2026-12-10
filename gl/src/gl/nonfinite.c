/* nonfinite.c - the first primitive dropped for a non-finite vertex, said once a run (docs/backend-interface.md,
 * "Non-finite vertices"); and the transform engines' check of a draw's positions and matrix.
 *
 * A NaN in a program's own vertex array is more often a wrong write than the program's arithmetic (the P3's RV280,
 * 2026-12-09: one float of a static text array NaN, its neighbours right), so the note names the memory: the
 * position's words as the card would have been given them, and for a draw from memory the element's address, the
 * array's and its stride, with the element's words as they are now. Two DGL-WARN lines:
 *
 *   DGL-WARN non-finite vertex: primitive dropped (WHERE) clip x=XXXXXXXX y=... z=... w=...; KIND mode M count N
 *   DGL-WARN non-finite vertex: element I at ADDR (array PTR base BASE stride S[, in a buffer object], TYPE xSIZE:
 *            words...)            (immediate mode's and lists': "immediate|list vertex I at ADDR (x, y, z, w: ...)")
 *
 * WHERE: the path that dropped it (clip: the clipper, given it; clip-made: made by the clipper's cuts from finite
 * vertices past about 1e37; assembly: a quad or polygon whole; fast: the Matrox fast path's quads; polygon: a back
 * end's whole polygon; prog: a vertex program's result; user-clip: the user clip planes' clipper). KIND: immediate,
 * arrays, elements or list. The second line only when the vertex's index is known (it is looked up in the vertex
 * cache by its clip position otherwise). Out of line and after all other code (DGL_COLD), reached only from the
 * drops. */
#include "gl_state.h"
#include "gl_draw.h"
#include "../dgl/dgl.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static int said;

static unsigned long word(const float *f)
{
    uint32_t u;
    memcpy(&u, f, sizeof u);
    return (unsigned long)u;
}

DGL_COLD void dgl_nf_note(const float *clip, GLint idx, int where)
{
    static const char *const kinds[] = { "arrays", "elements", "list" };
    static const char *const wheres[] = { "clip", "clip-made", "assembly", "fast", "polygon", "prog", "user-clip" };
    GLenum mode;
    GLsizei count;
    GLint found;
    int im;
    if (said)
        return;
    said = 1;
    im = dgl_nf_draw_info(clip, &found, &mode, &count);
    if (idx < 0)
        idx = found;
    DGL_WARN("DGL-WARN non-finite vertex: primitive dropped (%s) clip x=%08lx y=%08lx z=%08lx w=%08lx; %s mode %u "
             "count %ld (said once)", where >= 0 && where <= DGL_NF_USER_CLIP ? wheres[where] : "?", word(&clip[0]), word(&clip[1]), word(&clip[2]), word(&clip[3]),
             im ? "immediate" : kinds[dgl_nf_draw.kind < 3 ? dgl_nf_draw.kind : 0], (unsigned)mode, (long)count);
    if (idx >= 0 && dgl_pl_v.p) {
        const unsigned char *e = dgl_pl_v.p + (size_t)idx * dgl_pl_v.stride;
        const int bytes = dgl_pl_v.type == GL_DOUBLE ? 8 : dgl_pl_v.type == GL_SHORT ? 2 : 4;
        uint32_t w[4] = { 0, 0, 0, 0 };
        size_t n = (size_t)dgl_pl_v.size * (size_t)bytes;
        memcpy(w, e, n < sizeof w ? n : sizeof w);
        if (im || dgl_nf_draw.kind == 2)        /* (DOS-GL's own copy: glVertex's values, or the list's) */
            DGL_WARN("DGL-WARN non-finite vertex: %s vertex %ld at %p (x, y, z, w: %08lx %08lx %08lx %08lx)",
                     im ? "immediate" : "list", (long)idx, (const void *)e, (unsigned long)w[0], (unsigned long)w[1],
                     (unsigned long)w[2], (unsigned long)w[3]);
        else
            DGL_WARN("DGL-WARN non-finite vertex: element %ld at %p (array %p base %p stride %lu%s, %04x x%d: "
                     "%08lx %08lx %08lx %08lx)", (long)idx, (const void *)e, dgl_gl.va.ptr, (const void *)dgl_pl_v.p,
                     (unsigned long)dgl_pl_v.stride, dgl_gl.va.buf ? ", in a buffer object" : "",
                     (unsigned)dgl_pl_v.type, dgl_pl_v.size, (unsigned long)w[0], (unsigned long)w[1],
                     (unsigned long)w[2], (unsigned long)w[3]);
    }
}

/* ---- Transform engines (r300, nv30; the Radeon's and NV10's check their own packing) ---------------------------
 * The card transforms the positions it reads itself, so a non-finite one, or a non-finite MVP matrix, would reach it:
 * such a draw is the CPU path's (which drops those primitives). The matrix and planes are looked at once a draw
 * (dgl_tnl_nf_state); the positions by the engines as they copy or pack them (DGL_NF_BITS: their words or'ed, one test
 * a draw), dgl_tnl_nf_pos asked only when one there isn't finite (the copy may hold vertices the draw doesn't use) or
 * before a draw the engine couldn't take back once begun (several packets inline). A pass of its own over every
 * index of every draw, as this was first, took the 7600 GT's client-array mesh (GLBENCH GF2M16) from 7,882 to 2,450
 * Ktris/s, and its buffer objects' meshes 6-19% (p4cuda, 2026-12-10; docs/backend-interface.md). */

/* The MVP matrix not all finite */
DGL_COLD int dgl_mvp_nonfinite(void)
{
    const float *m = dgl_mvp()->m;
    return dgl_nf4(m) | dgl_nf4(m + 4) | dgl_nf4(m + 8) | dgl_nf4(m + 12);
}

/* Element i's position finite, as the vertex path reads it (dgl_pl_v): floats by their bits, doubles as floats (past
 * the float range: infinite), integers always */
static int pos_ok(GLint i)
{
    const unsigned char *p = dgl_pl_v.p + (size_t)i * dgl_pl_v.stride;
    const int n = dgl_pl_v.size < 4 ? dgl_pl_v.size : 4;
    unsigned a = 0;
    int k;
    if (dgl_pl_v.type == GL_FLOAT) {
        const dgl_bits32 *u = (const dgl_bits32 *)p;
        for (k = 0; k < n; k++)
            a |= DGL_NF_BITS(u[k]);
    } else if (dgl_pl_v.type == GL_DOUBLE)
        for (k = 0; k < n; k++) {
            const float f = (float)((const double *)p)[k];
            dgl_bits32 u;
            memcpy(&u, &f, sizeof u);
            a |= DGL_NF_BITS(u);
        }
    return !(a >> 31);
}

/* Float positions' words, n components (2 to 4) of each element (idx's, else first .. first + count - 1) at p a stride
 * apart, or'ed by DGL_NF_BITS: bit 31 a non-finite one (one pass, no call an element; pos_ok names it after) */
static unsigned nf_floats(const unsigned char *p, size_t stride, int n, GLsizei count, const GLint *idx, GLint first)
{
    unsigned a = 0;
    GLsizei i;
    for (i = 0; i < count; i++) {
        const dgl_bits32 *u = (const dgl_bits32 *)(p + (size_t)(idx ? idx[i] : first + i) * stride);
        a |= DGL_NF_BITS(u[0]);
        if (n > 1)
            a |= DGL_NF_BITS(u[1]);
        if (n > 2)
            a |= DGL_NF_BITS(u[2]);
        if (n > 3)
            a |= DGL_NF_BITS(u[3]);
    }
    return a;
}

static int engine_refuse(GLint i)
{
    static int warned;
    if (!warned++)
        DGL_WARN("DGL-TNLDIAG a draw with a non-finite %s (element %ld): the CPU's path takes it, dropping such "
                 "primitives", i < 0 ? "MVP matrix or clip plane" : "position", (long)i);
    return 0;
}

DGL_COLD int dgl_tnl_nf_state(void)
{
    int i;
    if (dgl_mvp_nonfinite())
        return engine_refuse(-1);
    for (i = 0; i < 6; i++)                     /* (the enabled clip planes, in eye coordinates, as the engines' tables
                                                 * take them) */
        if ((dgl_gl.clip_enabled >> i & 1u) && dgl_nf4(dgl_gl.clip_plane[i]))
            return engine_refuse(-1);
    return 1;
}

DGL_COLD int dgl_tnl_nf_pos(GLsizei count, const GLint *idx, GLint first)
{
    dgl_buffer *b = dgl_draw_from_arrays() ? (dgl_buffer *)dgl_gl.va.buf : NULL;
    const int fl = dgl_pl_v.type == GL_FLOAT;
    GLint lo, hi, i;
    if (count <= 0 || (!fl && dgl_pl_v.type != GL_DOUBLE))
        return 1;
    if (b && !b->mapped) {
        /* A buffer object's: the range looked at kept with it for its contents' generation and the array's layout
         * (a static one's draws pay once), joined with the last where they meet */
        int same;
        lo = first, hi = first + count - 1;
        if (idx)
            for (lo = hi = idx[0], i = 1; i < count; i++) {
                if (idx[i] < lo) lo = idx[i];
                if (idx[i] > hi) hi = idx[i];
            }
        same = b->nf.nv && b->nf.gen == b->gen && b->nf.ptr == dgl_gl.va.ptr && b->nf.stride == dgl_gl.va.stride &&
               b->nf.type == dgl_gl.va.type && b->nf.size == dgl_gl.va.size;
        if (same && lo >= b->nf.lo && hi < b->nf.nv)
            return 1;
        if (!fl || (nf_floats(dgl_pl_v.p, dgl_pl_v.stride, dgl_pl_v.size, hi - lo + 1, NULL, lo) >> 31))
            for (i = lo; i <= hi; i++)
                if (!pos_ok(i))
                    return engine_refuse(i);
        if (same && lo <= b->nf.nv && hi + 1 >= b->nf.lo) {
            b->nf.lo = lo < b->nf.lo ? lo : b->nf.lo;
            b->nf.nv = hi + 1 > b->nf.nv ? hi + 1 : b->nf.nv;
        } else
            b->nf.lo = lo, b->nf.nv = hi + 1;
        b->nf.gen = b->gen, b->nf.ptr = dgl_gl.va.ptr, b->nf.stride = dgl_gl.va.stride;
        b->nf.type = dgl_gl.va.type, b->nf.size = dgl_gl.va.size;
        return 1;
    }
    if (fl && !(nf_floats(dgl_pl_v.p, dgl_pl_v.stride, dgl_pl_v.size, count, idx, first) >> 31))
        return 1;                               /* (the elements the draw uses, as it gives them) */
    for (i = 0; i < count; i++)
        if (!pos_ok(idx ? idx[i] : first + i))
            return engine_refuse(idx ? idx[i] : first + i);
    return 1;
}
