/* test_clip.c - polygon clipping against near/far and the guard band; non-finite vertices
 * (docs/backend-interface.md): outcodes that flag them, polygons with them dropped whole, and finite ones clipped
 * exactly as before. */
#include "unit.h"
#include "../../src/gl/gl_state.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static dgl_cvtx v(float x, float y, float z, float w, float r)
{
    dgl_cvtx o;
    memset(&o, 0, sizeof o);
    o.x = x; o.y = y; o.z = z; o.w = w; o.r = r;
    return o;
}

/* ---- The clipper as it was before non-finite vertices were dropped (985fcea): finite polygons must clip the same */
enum { P_NEAR, P_FAR, P_LEFT, P_RIGHT, P_BOTTOM, P_TOP, P_COUNT };

static float old_dist(const dgl_cvtx *v, int plane, float gx, float gy)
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

static unsigned old_outcode(const dgl_cvtx *v, float gx, float gy)
{
    unsigned c = 0;
    if (v->z + v->w < 0) c |= 1u << P_NEAR;
    if (v->w - v->z < 0) c |= 1u << P_FAR;
    if (v->x + gx * v->w < 0) c |= 1u << P_LEFT;
    if (gx * v->w - v->x < 0) c |= 1u << P_RIGHT;
    if (v->y + gy * v->w < 0) c |= 1u << P_BOTTOM;
    if (gy * v->w - v->y < 0) c |= 1u << P_TOP;
    return c;
}

static void old_lerp(dgl_cvtx *o, const dgl_cvtx *a, const dgl_cvtx *b, float t)
{
#define L(f) o->f = a->f + (b->f - a->f) * t
    L(x); L(y); L(z); L(w); L(r); L(g); L(b); L(a); L(s); L(t); L(s1); L(t1); L(eye_d); L(tr); L(tr1);
    L(q); L(q1);
#undef L
}

static int old_clip(const dgl_cvtx *in, int n, dgl_cvtx *out, float gx, float gy)
{
    dgl_cvtx buf[2][16];
    const dgl_cvtx *src = in;
    int p, i, m, cur = 0;
    unsigned all = 0;
    if (n < 3 || n > 9)
        return 0;
    for (i = 0; i < n; i++)
        all |= old_outcode(&in[i], gx, gy);
    if (!all) {
        for (i = 0; i < n; i++)
            out[i] = in[i];
        return n;
    }
    for (p = 0; p < P_COUNT; p++) {
        dgl_cvtx *dst = buf[cur];
        if (!(all & (1u << p)))
            continue;
        m = 0;
        for (i = 0; i < n; i++) {
            const dgl_cvtx *a = &src[i], *b = &src[(i + 1) % n];
            float da = old_dist(a, p, gx, gy), db = old_dist(b, p, gx, gy);
            if (da >= 0 && m < 16)              /* (bounded here: the old clipper overran with non-convex ones) */
                dst[m++] = *a;
            if ((da >= 0) != (db >= 0) && m < 16)
                old_lerp(&dst[m++], a, b, da / (da - db));
        }
        n = m;
        if (n < 3)
            return 0;
        src = dst;
        cur ^= 1;
    }
    for (i = 0; i < n; i++)
        out[i] = src[i];
    return n;
}

static int hook_calls, hook_where;
static void on_drop(const float *clip, GLint idx, int where)
{
    (void)clip, (void)idx;
    hook_calls++, hook_where = where;
}

static float bits(uint32_t u)
{
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

static int all_finite(const dgl_cvtx *v, int n)
{
    int i;
    for (i = 0; i < n; i++)
        if (!isfinite(v[i].x) || !isfinite(v[i].y) || !isfinite(v[i].z) || !isfinite(v[i].w))
            return 0;
    return 1;
}

/* A random float: mostly ordinary values about the view volume, sometimes on a plane, zero, tiny or huge */
static float rnd(void)
{
    switch (rand() % 16) {
    case 0: return 0.0f;
    case 1: return -0.0f;
    case 2: return (float)(rand() % 7 - 3);
    case 3: return ldexpf((float)(rand() % 1000) / 1000.0f, rand() % 240 - 120);
    case 4: return -ldexpf((float)(rand() % 1000) / 1000.0f, rand() % 240 - 120);
    default: return ((float)rand() / (float)RAND_MAX - 0.5f) * 8.0f;
    }
}

static void nonfinite(void)
{
    static const uint32_t bad[] = { 0x7FC00000u, 0xFFC00000u, 0xFFFFFFFFu, 0x7F800001u, 0x7F800000u, 0xFF800000u };
    dgl_cvtx in[9], out[16], ref[16];
    int b, c, k, n, i, trial, same = 1, finite_out = 1, old_wrong = 0, cut = 0;
    dgl_nf_hook = on_drop;
    /* Every outcode flags a NaN in any component (any sign, quiet or signalling), and an infinity in x, y or z */
    for (b = 0; b < 6; b++)
        for (c = 0; c < 4; c++) {
            in[0] = v(0.25f, -0.25f, 0.5f, 1, 0);
            (&in[0].x)[c] = bits(bad[b]);
            if (b < 4 || c < 3)
                CHECK(dgl_outcode(&in[0], 4, 4) != 0);
        }
    /* (w = +Inf with x, y and z finite: inside every plane, and projected to the viewport's centre, 1/w 0; no
     * non-finite object coordinate gives it through a finite matrix (x, y and z come out NaN or infinite too), only
     * an overflow in w alone or an infinite matrix entry in w's row: docs/backend-interface.md) */
    /* A triangle with such a vertex is dropped, wherever it is, with or without its neighbours outside; the hook
     * hears of it */
    for (b = 0; b < 6; b++)
        for (c = 0; c < 4; c++)
            for (k = 0; k < 3; k++) {
                in[0] = v(0, 0, 0, 1, 0); in[1] = v(0.5f, 0, 0, 1, 1); in[2] = v(0, 0.5f, 0, 1, 0.5f);
                if (k == 1)
                    in[0].x = in[2].x = 10;             /* (the others outside the guard band) */
                if (bad[b] == 0x7F800000u && c == 3 && k != 1)
                    continue;                           /* (w = +Inf, the rest inside: drawn, above) */
                (&in[k].x)[c] = bits(bad[b]);
                hook_calls = 0;
                n = dgl_clip_polygon(in, 3, out, 4, 4);
                CHECK(n == 0);
                if (n)
                    fprintf(stderr, "  bad %08lx in component %d of vertex %d: %d vertices\n", (unsigned long)bad[b],
                            c, k, n);
                CHECK(hook_calls == 1 && hook_where == DGL_NF_CLIP);
            }
    /* A polygon of six with a NaN vertex whose neighbours are both outside its plane: before, the NaN vertex was
     * left out and the rest drawn (another shape); now the whole polygon goes */
    in[0] = v(-5, 0, 0, 1, 0); in[1] = v(-5, 1, 0, 1, 0); in[2] = v(1, 1, 0, 1, 0); in[3] = v(1, -1, 0, 1, 0);
    in[4] = v(-5, -1, 0, 1, 0); in[5] = v(bits(0x7FC00000u), 0, 0, 1, 0);
    CHECK(old_clip(in, 6, ref, 4, 4) >= 3);
    CHECK(dgl_clip_polygon(in, 6, out, 4, 4) == 0);
    /* Finite vertices so large their distances overflow (w past 1e38 with a guard band of 4): before, NaN vertices
     * could come out of the cuts; now nothing that isn't finite */
    for (trial = 0; trial < 20000; trial++) {
        int was;
        for (i = 0; i < 3; i++) {
            const float sx = (float)rand() / (float)RAND_MAX * 8 - 4, sy = (float)rand() / (float)RAND_MAX * 8 - 4,
                        sz = (float)rand() / (float)RAND_MAX * 8 - 4, sw = (float)rand() / (float)RAND_MAX * 4 - 0.5f;
            in[i] = v(ldexpf(sx, 125), ldexpf(sy, 125), ldexpf(sz, 125), ldexpf(sw, 125), 0);
        }
        was = old_clip(in, 3, ref, 4, 4);
        finite_out &= all_finite(in, 3);
        old_wrong += !all_finite(ref, was);             /* (one the old clipper got wrong) */
        n = dgl_clip_polygon(in, 3, out, 4, 4);
        finite_out &= all_finite(out, n);
    }
    CHECK(finite_out);
    CHECK(old_wrong > 0);                               /* (the case arose) */
    /* Finite polygons (3 to 9 vertices, random, many cut, some on a plane, at zero, tiny or huge): outcodes and
     * clipped polygons bit for bit as before, unless the old clipper made a non-finite vertex */
    for (trial = 0; trial < 200000; trial++) {
        float o[4], u[4], w[4];
        int nr, j;
        n = 3 + rand() % 7;
        for (j = 0; j < 4; j++)                         /* (convex: a polygon in a plane of clip space) */
            o[j] = rnd(), u[j] = rnd(), w[j] = rnd();
        if (rand() % 4)
            o[3] = fabsf(o[3]) + 0.5f;
        for (i = 0; i < n; i++) {
            const float a = 6.2831853f * (float)i / (float)n, ca = cosf(a), sa = sinf(a);
            in[i] = v(o[0] + ca * u[0] + sa * w[0], o[1] + ca * u[1] + sa * w[1], o[2] + ca * u[2] + sa * w[2],
                      o[3] + ca * u[3] + sa * w[3], rnd());
            in[i].s = rnd(), in[i].t = rnd();
            if (trial % 5 == 0)                         /* (some on a plane exactly) */
                in[i].z = -in[i].w;
        }
        for (i = 0; i < n; i++) {                       /* (and every outcode as before, any vertex) */
            dgl_cvtx r = v(rnd(), rnd(), rnd(), rnd(), 0);
            if (dgl_outcode(&in[i], 4, 3) != old_outcode(&in[i], 4, 3) ||
                dgl_outcode(&r, 4, 3) != old_outcode(&r, 4, 3)) {
                fprintf(stderr, "  outcode %x/%x %x/%x: %a %a %a %a\n", dgl_outcode(&in[i], 4, 3),
                        old_outcode(&in[i], 4, 3), dgl_outcode(&r, 4, 3), old_outcode(&r, 4, 3), r.x, r.y, r.z, r.w);
                same = 0;
            }
        }
        memset(ref, 0, sizeof ref), memset(out, 0, sizeof out);
        nr = old_clip(in, n, ref, 4, 3);
        if (!all_finite(ref, nr))
            continue;
        cut += nr == 0 || memcmp(in, ref, (size_t)n * sizeof *in) != 0;
        n = dgl_clip_polygon(in, n, out, 4, 3);
        if (n != nr || memcmp(out, ref, (size_t)n * sizeof *out)) {
            same = 0;
            fprintf(stderr, "  finite polygon %d: %d vertices against %d before\n", trial, n, nr);
            break;
        }
    }
    CHECK(same);
    CHECK(cut > 50000);
    printf("clip: 200000 finite convex polygons, %d cut or dropped, all as before; %d of 20000 huge triangles the old "
           "clipper made non-finite vertices of, none now\n", cut, old_wrong);
    dgl_nf_hook = NULL;
}

void unit_run(void)
{
    dgl_cvtx in[3], out[16];
    int n, i;
    /* Inside: unchanged. */
    in[0] = v(0, 0, 0, 1, 0); in[1] = v(0.5f, 0, 0, 1, 1); in[2] = v(0, 0.5f, 0, 1, 0.5f);
    n = dgl_clip_polygon(in, 3, out, 4, 4);
    CHECK(n == 3);
    CHECK(!memcmp(out, in, sizeof in));
    /* Crossing the near plane (z = -w): a quad remains, all outputs on or in front. */
    in[0] = v(0, 0, -2, 1, 0); in[1] = v(0.5f, 0, 0.5f, 1, 1); in[2] = v(0, 0.5f, 0.5f, 1, 1);
    n = dgl_clip_polygon(in, 3, out, 4, 4);
    CHECK(n == 4);
    for (i = 0; i < n; i++)
        CHECK(out[i].z + out[i].w >= -1e-5f);
    /* The new vertices carry interpolated attributes (r goes 1 -> 0 over d = 1.5 -> -1: 0.4 at the plane). */
    CHECK_NEAR(out[n - 1].r, 0.4, 1e-5);
    /* Entirely behind the viewer: rejected. */
    in[0] = v(0, 0, -3, 1, 0); in[1] = v(1, 0, -3, 1, 0); in[2] = v(0, 1, -3, 1, 0);
    CHECK(dgl_clip_polygon(in, 3, out, 4, 4) == 0);
    /* Beyond the guard band in x: cut to it. */
    in[0] = v(-10, 0, 0, 1, 0); in[1] = v(10, 0, 0, 1, 0); in[2] = v(0, 1, 0, 1, 0);
    n = dgl_clip_polygon(in, 3, out, 4, 4);
    CHECK(n >= 3);
    for (i = 0; i < n; i++)
        CHECK(out[i].x >= -4.0001f && out[i].x <= 4.0001f);
    /* Outcodes. */
    CHECK(dgl_outcode(&in[0], 4, 4) != 0);
    CHECK(dgl_outcode(&in[2], 4, 4) == 0);
    nonfinite();
}
