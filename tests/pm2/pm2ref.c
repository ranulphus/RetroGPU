/* pm2ref.c - the Permedia 2 3D probes' reference (pm2ref.h). */
#include "pm2ref.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

pr_state pr;
uint16_t *pr_col, *pr_lb;
uint8_t *pr_mask;
int pr_w, pr_h;

static double dmin(double a, double b) { return a < b ? a : b; }
static double dmax(double a, double b) { return a > b ? a : b; }
static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

int pr_init(int w, int h)
{
    pr_w = w, pr_h = h;
    pr_col = malloc((size_t)w * (size_t)h * 2);
    pr_lb = malloc((size_t)w * (size_t)h * 2);
    pr_mask = malloc((size_t)w * (size_t)h);
    pr.centre = 0.5, pr.zscale = 65536, pr.zmax = 65535, pr.lin_off[0] = pr.lin_off[1] = -0.5, pr.alpha_rule = 3;
    pr.tex_c[0] = pr.tex_c[1] = -1;
    return pr_col && pr_lb && pr_mask ? 0 : -1;
}

void pr_reset(void)
{
    pr_state keep = pr;
    memset(&pr, 0, sizeof pr);
    pr.centre = keep.centre, pr.zscale = keep.zscale, pr.zmax = keep.zmax ? keep.zmax : 65535;
    pr.alpha_rule = keep.alpha_rule, pr.round = keep.round;
    memcpy(pr.near_off, keep.near_off, sizeof pr.near_off);
    memcpy(pr.lin_off, keep.lin_off, sizeof pr.lin_off);
    memcpy(pr.tex_c, keep.tex_c, sizeof pr.tex_c);
}

void pr_clear(uint16_t colour, uint16_t lb)
{
    long i;
    for (i = 0; i < (long)pr_w * pr_h; i++)
        pr_col[i] = colour, pr_lb[i] = lb;
    memset(pr_mask, 0, (size_t)pr_w * (size_t)pr_h);
}

uint16_t pr_pack(double r, double g, double b)
{
    if (pr.round)                           /* (to the nearest step) */
        return (uint16_t)((int)floor(clampd(r, 0, 255) * 31 / 255 + 0.5) << 11
                          | (int)floor(clampd(g, 0, 255) * 63 / 255 + 0.5) << 5
                          | (int)floor(clampd(b, 0, 255) * 31 / 255 + 0.5));
    /* (truncated; a hair added: a plane through equal colours lands a rounding error under them) */
    return (uint16_t)(((int)clampd(r + 1e-6, 0, 255) >> 3) << 11 | ((int)clampd(g + 1e-6, 0, 255) >> 2) << 5
                      | (int)clampd(b + 1e-6, 0, 255) >> 3);
}

void pr_unpack(uint16_t p, double c[3])
{
    const int r = p >> 11, g = (p >> 5) & 63, b = p & 31;
    c[0] = r << 3 | r >> 2, c[1] = g << 2 | g >> 4, c[2] = b << 3 | b >> 2;
}

static int wrapi(int i, int n, int mode)
{
    if (mode == 1)                          /* repeat */
        return ((i % n) + n) % n;
    if (mode == 2) {                        /* mirror */
        const int k = ((i % (2 * n)) + 2 * n) % (2 * n);
        return k < n ? k : 2 * n - 1 - k;
    }
    return i < 0 ? 0 : i >= n ? n - 1 : i;  /* clamp (to the edge: no border, TI 5.8) */
}

static void texel(int i, int j, double c[4])
{
    const int w = 1 << pr.lw, h = 1 << pr.lh;
    const uint32_t p = pr.texel[wrapi(j, h, pr.wrap_t) * w + wrapi(i, w, pr.wrap_s)];
    c[0] = (p >> 16) & 255, c[1] = (p >> 8) & 255, c[2] = p & 255, c[3] = p >> 24;
}

/* The map at (u, v) in maps; *hair: the chroma test's decision a hair away (a LINEAR mix) */
static void sample(double u, double v, double c[4])
{
    const int w = 1 << pr.lw, h = 1 << pr.lh;
    double s = u * w, t = v * h;
    int k;
    if (!pr.linear) {
        texel((int)floor(s + pr.near_off[0]), (int)floor(t + pr.near_off[1]), c);
    } else {
        double t00[4], t10[4], t01[4], t11[4], fu, fv;
        int i0, j0;
        s += pr.lin_off[0], t += pr.lin_off[1];
        i0 = (int)floor(s), j0 = (int)floor(t);
        fu = s - i0, fv = t - j0;
        texel(i0, j0, t00), texel(i0 + 1, j0, t10), texel(i0, j0 + 1, t01), texel(i0 + 1, j0 + 1, t11);
        for (k = 0; k < 4; k++)
            c[k] = (1 - fu) * (1 - fv) * t00[k] + fu * (1 - fv) * t10[k] + (1 - fu) * fv * t01[k] + fu * fv * t11[k];
    }
}

static int cmp(int func, double a, double b)
{
    switch (func) {
    case 0: return 0;
    case 1: return a < b;
    case 2: return a == b;
    case 3: return a <= b;
    case 4: return a > b;
    case 5: return a != b;
    case 6: return a >= b;
    default: return 1;
    }
}

double pr_factor(int code, int is_src, const double s[4], const double d[4], int k)
{
    if (is_src)
        switch (code) {
        case 0: return 0;
        case 1: return 1;
        case 2: return d[k] / 255;
        case 3: return 1 - d[k] / 255;
        case 4: return s[3] / 255;
        case 5: return 1 - s[3] / 255;
        case 6: return d[3] / 255;
        case 7: return 1 - d[3] / 255;
        case 8: return k == 3 ? 1 : dmin(s[3] / 255, 1 - d[3] / 255);
        default: return 0;
        }
    switch (code) {
    case 0: return 0;
    case 1: return 1;
    case 2: return s[k] / 255;
    case 3: return 1 - s[k] / 255;
    case 4: return s[3] / 255;
    case 5: return 1 - s[3] / 255;
    case 6: return d[3] / 255;
    default: return 1 - d[3] / 255;
    }
}

static int stencil_op(int op, int s)
{
    switch (op) {
    case 1: return 0;
    case 2: return pr.sref & 1;
    case 3: return 1;                       /* (incremented, clamped at the one bit's 1) */
    case 4: return 0;
    case 5: return !s;
    default: return s;
    }
}

static double flat_alpha(const pr_vertex *a, const pr_vertex *b, const pr_vertex *c)
{
    const pr_vertex *o[3] = { a, b, c }, *t;
    if (pr.alpha_rule == 1)
        return c->a;
    if (pr.alpha_rule == 2)
        return a->a;
    if (o[1]->y < o[0]->y) t = o[0], o[0] = o[1], o[1] = t;
    if (o[2]->y < o[1]->y) t = o[1], o[1] = o[2], o[2] = t;
    if (o[1]->y < o[0]->y) t = o[0], o[0] = o[1], o[1] = t;
    return pr.alpha_rule == 3 ? o[0]->a : pr.alpha_rule == 4 ? o[2]->a : o[1]->a;
}

void pr_tri(const pr_vertex *a, const pr_vertex *b, const pr_vertex *c)
{
    const pr_vertex *v[3] = { a, b, c };
    double area = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    double q[3], su[3], sv[3], dwx[3], dwy[3];
    const double fa = pr.alpha_rule ? flat_alpha(a, b, c) : 0;
    int x0, x1, y0, y1, x, y, i;
    if (area == 0)
        return;
    if (area < 0) {                         /* (counter-clockwise on the screen, y down) */
        const pr_vertex *t = v[1];
        v[1] = v[2], v[2] = t;
        area = -area;
    }
    for (i = 0; i < 3; i++) {
        const pr_vertex *p = v[(i + 1) % 3], *r = v[(i + 2) % 3];
        dwx[i] = -(r->y - p->y) / area, dwy[i] = (r->x - p->x) / area;
        q[i] = pr.persp ? v[i]->q : 1.0;
        su[i] = v[i]->u * q[i], sv[i] = v[i]->v * q[i];
    }
    (void)dwx, (void)dwy;
    x0 = (int)floor(dmin(a->x, dmin(b->x, c->x))) - 1, x1 = (int)ceil(dmax(a->x, dmax(b->x, c->x))) + 1;
    y0 = (int)floor(dmin(a->y, dmin(b->y, c->y))) - 1, y1 = (int)ceil(dmax(a->y, dmax(b->y, c->y))) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > pr_w) x1 = pr_w;
    if (y1 > pr_h) y1 = pr_h;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) {
            const double px = x + pr.centre, py = y + pr.centre;
            const long at = (long)y * pr_w + x;
            double w[3], col[4], z, f, zq;
            int in = 1, hair = 0, s_now = 0, zpass = 1;
            for (i = 0; i < 3; i++) {
                const pr_vertex *p = v[(i + 1) % 3], *r = v[(i + 2) % 3];
                const double e = (r->x - p->x) * (py - p->y) - (r->y - p->y) * (px - p->x);
                if (e < 0 || (e == 0 && !((r->y == p->y && r->x > p->x) || r->y < p->y)))
                    in = 0;
                w[i] = e / area;
            }
            if (!in)
                continue;
            z = w[0] * v[0]->z + w[1] * v[1]->z + w[2] * v[2]->z;
            f = w[0] * v[0]->f + w[1] * v[1]->f + w[2] * v[2]->f;
            if (pr.flat) {
                col[0] = c->r, col[1] = c->g, col[2] = c->b, col[3] = c->a;
            } else {
                col[0] = w[0] * v[0]->r + w[1] * v[1]->r + w[2] * v[2]->r;
                col[1] = w[0] * v[0]->g + w[1] * v[1]->g + w[2] * v[2]->g;
                col[2] = w[0] * v[0]->b + w[1] * v[1]->b + w[2] * v[2]->b;
                col[3] = w[0] * v[0]->a + w[1] * v[1]->a + w[2] * v[2]->a;
            }
            if (pr.alpha_rule)
                col[3] = fa;
            if (pr.tex) {
                double A = 0, B = 0, Q = 0, t[4], wt[3];
                int textured = 1;
                /* (the weights where the texture is sampled, which may not be where the coverage is) */
                const double tx = x + (pr.tex_c[0] >= 0 ? pr.tex_c[0] : pr.centre);
                const double ty = y + (pr.tex_c[1] >= 0 ? pr.tex_c[1] : pr.centre);
                for (i = 0; i < 3; i++) {
                    const pr_vertex *p = v[(i + 1) % 3], *r = v[(i + 2) % 3];
                    wt[i] = ((r->x - p->x) * (ty - p->y) - (r->y - p->y) * (tx - p->x)) / area;
                }
                for (i = 0; i < 3; i++)
                    A += wt[i] * su[i], B += wt[i] * sv[i], Q += wt[i] * q[i];
                sample(A / Q, B / Q, t);
                if (pr.chroma) {
                    const uint32_t lo = pr.clo, hi = pr.chi;
                    int inside = 1, near = 0, k;
                    for (k = 0; k < 4; k++) {
                        const int sh = k == 3 ? 24 : 16 - 8 * k;
                        const double l = (lo >> sh) & 255, h = (hi >> sh) & 255;
                        if (t[k] < l || t[k] > h)
                            inside = 0;
                        if ((l > 0 && fabs(t[k] - l) < 1) || (h < 255 && fabs(t[k] - h) < 1))
                            near = 1;           /* (a bound the texel could fall either side of) */
                    }
                    if (near)
                        hair = 1;
                    if ((pr.chroma == 1 && !inside) || (pr.chroma == 2 && inside)) {
                        if (!pr.chroma_reject && !hair)
                            continue;
                        textured = 0;
                    }
                }
                if (textured) {
                    if (pr.env == 0) {                      /* MODULATE */
                        for (i = 0; i < 4; i++)
                            col[i] = t[i] * col[i] / 255;
                    } else if (pr.env == 1) {               /* DECAL */
                        for (i = 0; i < 3; i++)
                            col[i] = col[i] * (1 - t[3] / 255) + t[i] * t[3] / 255;
                    } else {                                /* COPY */
                        for (i = 0; i < 4; i++)
                            col[i] = t[i];
                    }
                }
            }
            if (pr.fog) {
                const double ff = clampd(f, 0, 1);
                col[0] = col[0] * ff + ((pr.fogc >> 16) & 255) * (1 - ff);
                col[1] = col[1] * ff + ((pr.fogc >> 8) & 255) * (1 - ff);
                col[2] = col[2] * ff + (pr.fogc & 255) * (1 - ff);
            }
            zq = floor(clampd(z, 0, 1) * pr.zscale);
            if (zq > pr.zmax)
                zq = pr.zmax;
            if (pr.stencil)
                s_now = pr_lb[at] >> 15;
            if (pr.stest && !cmp(pr.sfunc, pr.sref & 1, s_now)) {
                pr_lb[at] = (uint16_t)((pr_lb[at] & 0x7FFFu) | (uint16_t)stencil_op(pr.sfail, s_now) << 15);
                continue;
            }
            if (pr.ztest) {
                const double zb = pr_lb[at] & pr.zmax;
                if (fabs(zq - zb) <= 2)
                    hair = 1;
                zpass = hair || cmp(pr.zfunc, zq, zb);
            }
            if (pr.stest)
                pr_lb[at] = (uint16_t)((pr_lb[at] & 0x7FFFu)
                                       | (uint16_t)stencil_op(zpass ? pr.dppass : pr.dpfail, s_now) << 15);
            if (!zpass)
                continue;
            if (pr.ztest && pr.zwrite && !hair)
                pr_lb[at] = (uint16_t)((pr_lb[at] & ~pr.zmax) | (uint32_t)zq);
            if (pr.blend) {
                double d[4], s[4], o[3];
                pr_unpack(pr_col[at], d);
                d[3] = 255;                         /* (565 has no alpha: NoAlphaBuffer reads 1) */
                for (i = 0; i < 4; i++)
                    s[i] = clampd(col[i], 0, 255);
                for (i = 0; i < 3; i++)
                    o[i] = s[i] * pr_factor(pr.bsrc, 1, s, d, i) + d[i] * pr_factor(pr.bdst, 0, s, d, i);
                col[0] = o[0], col[1] = o[1], col[2] = o[2];
            }
            pr_col[at] = pr_pack(col[0], col[1], col[2]);
            pr_mask[at] = hair ? 2 : 1;
        }
}

void pr_compare(const volatile uint8_t *fb, int pitch, int tol, pr_result *o)
{
    int x, y;
    memset(o, 0, sizeof *o);
    for (y = 0; y < pr_h; y++) {
        const volatile uint16_t *row = (const volatile uint16_t *)(fb + (long)y * pitch);
        for (x = 0; x < pr_w; x++) {
            const long at = (long)y * pr_w + x;
            const uint16_t got = row[x], want = pr_col[at];
            int dr, dg, db;
            if (pr_mask[at] == 2)
                continue;
            if (pr_mask[at] == 1)
                o->expected++;
            if (!pr_mask[at]) {
                if (got != want && o->cover++ == 0)
                    snprintf(o->first, sizeof o->first, "coverage at %d,%d: %04x, want %04x (none)", x, y, got, want);
                continue;
            }
            o->drawn++;
            if (got == 0 && want != 0) {        /* (the scenes' colours are never black: not drawn) */
                if (o->cover++ == 0)
                    snprintf(o->first, sizeof o->first, "coverage at %d,%d: none, want %04x", x, y, want);
                continue;
            }
            dr = abs((got >> 11) - (want >> 11)), dg = abs(((got >> 5) & 63) - ((want >> 5) & 63)) / 2;
            db = abs((got & 31) - (want & 31));
            if (dg > dr) dr = dg;
            if (db > dr) dr = db;
            o->hist[dr > 3 ? 3 : dr]++;
            if (dr > tol && o->colour++ == 0 && !o->first[0])
                snprintf(o->first, sizeof o->first, "colour at %d,%d: %04x, want %04x", x, y, got, want);
        }
    }
}
