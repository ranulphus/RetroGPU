/* clip.c - polygon clipping in clip coordinates (FR-TS-1).
 *
 * The near and far planes are real clips (GL discards what lies beyond
 * them). In x and y the hardware clips to the scissor itself, so polygons
 * are only cut against a guard band well outside the screen, which keeps
 * vertex coordinates inside the setup's range while leaving nearly every
 * triangle unclipped. Attributes are interpolated linearly in clip space,
 * which is correct before the perspective divide.
 *
 * Non-finite vertices (NaN or an infinity in x, y, z or w; GL leaves what
 * they draw undefined, and a NaN window coordinate can hang a card's setup
 * engine) never reach a card: dgl_outcode sets a bit for a NaN distance, so
 * a primitive with such a vertex leaves the trivially accepted path, and
 * the clipper drops it whole (docs/backend-interface.md, "Non-finite vertices"). */
#include "gl_state.h"

enum { P_NEAR, P_FAR, P_LEFT, P_RIGHT, P_BOTTOM, P_TOP, P_COUNT };

static float dist(const dgl_cvtx *v, int plane, float gx, float gy)
{
    switch (plane) {
    case P_NEAR:   return v->z + v->w;
    case P_FAR:    return v->w - v->z;
    case P_LEFT:   return v->x + gx * v->w;
    case P_RIGHT:  return gx * v->w - v->x;
    case P_BOTTOM: return v->y + gy * v->w;
    default:       return gy * v->w - v->y;
    }
}

void (*dgl_nf_hook)(const float *clip, GLint idx, int where);

/* dist() for each plane, written out: the same sums and products. Each test is !(d >= 0) (DGL_NGE0): for a number
 * the same bit as d < 0, and set for NaN (d < 0 is false for NaN, which counted a NaN vertex inside: projected,
 * sent). */
unsigned dgl_outcode(const dgl_cvtx *v, float gx, float gy)
{
    unsigned c = 0;
    if (DGL_NGE0(v->z + v->w)) c |= 1u << P_NEAR;
    if (DGL_NGE0(v->w - v->z)) c |= 1u << P_FAR;
    if (DGL_NGE0(v->x + gx * v->w)) c |= 1u << P_LEFT;
    if (DGL_NGE0(gx * v->w - v->x)) c |= 1u << P_RIGHT;
    if (DGL_NGE0(v->y + gy * v->w)) c |= 1u << P_BOTTOM;
    if (DGL_NGE0(gy * v->w - v->y)) c |= 1u << P_TOP;
    return c;
}

/* The first of n vertices whose position isn't finite (its index + 1), 0 when all are: the drop's test, noted once a
 * run (dgl_nf_hook). Out of line, after all other code (DGL_COLD): only primitives that need clipping get here. */
DGL_COLD int dgl_nf_cvtx(const dgl_cvtx *v, int n, int where)
{
    int i;
    for (i = 0; i < n; i++)
        if (dgl_nf4(&v[i].x)) {                 /* (x, y, z, w: one after another in dgl_cvtx) */
            if (dgl_nf_hook)
                dgl_nf_hook(&v[i].x, -1, where);
            return i + 1;
        }
    return 0;
}

static void lerp(dgl_cvtx *o, const dgl_cvtx *a, const dgl_cvtx *b, float t)
{
#define L(f) o->f = a->f + (b->f - a->f) * t
    L(x); L(y); L(z); L(w); L(r); L(g); L(b); L(a); L(s); L(t); L(s1); L(t1); L(eye_d); L(tr); L(tr1);
    L(q); L(q1);                        /* (D10: projective units' q; unset and unread otherwise) */
#undef L
}

int dgl_clip_polygon(const dgl_cvtx *in, int n, dgl_cvtx *out, float gx, float gy)
{
    dgl_cvtx buf[2][16];
    const dgl_cvtx *src = in;
    int p, i, m, cur = 0;
    unsigned all = 0;
    if (n < 3 || n > 9)
        return 0;
    for (i = 0; i < n; i++)
        all |= dgl_outcode(&in[i], gx, gy);
    if (!all) {
        for (i = 0; i < n; i++)
            out[i] = in[i];
        return n;
    }
    /* A non-finite vertex sets bits (dgl_outcode), so it is here: dropped with its polygon, before any cut
     * interpolates from it (da / (da - db) of a NaN or infinite distance makes NaN vertices). A code alone doesn't
     * say: a finite vertex behind the eye sets every bit. */
    if (dgl_nf_cvtx(in, n, DGL_NF_CLIP))
        return 0;
    for (p = 0; p < P_COUNT; p++) {
        dgl_cvtx *dst = buf[cur];
        if (!(all & (1u << p)))
            continue;
        m = 0;
        for (i = 0; i < n; i++) {
            const dgl_cvtx *a = &src[i], *b = &src[(i + 1) % n];
            float da = dist(a, p, gx, gy), db = dist(b, p, gx, gy);
            if (da >= 0 && m < 16)              /* (a convex polygon grows by one a plane at most: 15 of 16;
                                                 * GL_POLYGON's caller's one may not be, and overran the stack) */
                dst[m++] = *a;
            if ((da >= 0) != (db >= 0) && m < 16)
                lerp(&dst[m++], a, b, da / (da - db));
        }
        n = m;
        if (n < 3)
            return 0;
        src = dst;
        cur ^= 1;
    }
    if (dgl_nf_cvtx(src, n, DGL_NF_CLIP_MADE))       /* (finite vertices past about 1e37: a distance overflowed) */
        return 0;
    for (i = 0; i < n; i++)
        out[i] = src[i];
    return n;
}
