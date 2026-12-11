/* sisref.c - the SiS 6326 3D probes' reference (sisref.h). */
#include "sisref.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

sr_state sr;
uint16_t *sr_col, *sr_z;
uint8_t *sr_mask;
int sr_w, sr_h;

static double dmin(double a, double b) { return a < b ? a : b; }
static double dmax(double a, double b) { return a > b ? a : b; }
static double clampd(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

int sr_init(int w, int h)
{
    sr_w = w, sr_h = h;
    sr_col = malloc((size_t)w * (size_t)h * 2);
    sr_z = malloc((size_t)w * (size_t)h * 2);
    sr_mask = malloc((size_t)w * (size_t)h);
    sr.bpp = 16, sr.centre = 0.5, sr.zscale = 65536, sr.dst_alpha = 255, sr.chip_bias = -0.5;
    return sr_col && sr_z && sr_mask ? 0 : -1;
}

void sr_reset(int bpp)
{
    const double centre = sr.centre;
    const int zscale = sr.zscale;
    memset(&sr, 0, sizeof sr);
    sr.bpp = bpp, sr.centre = centre, sr.zscale = zscale ? zscale : 65536;
    sr.dst_alpha = 255, sr.chip_bias = -0.5;
}

void sr_clear(uint16_t colour, uint16_t z)
{
    long i;
    for (i = 0; i < (long)sr_w * sr_h; i++)
        sr_col[i] = colour, sr_z[i] = z;
    memset(sr_mask, 0, (size_t)sr_w * (size_t)sr_h);
}

uint16_t sr_pack(double r, double g, double b)
{
    /* (a hair added: a plane through equal colours lands a rounding error under them, which would drop a step) */
    const int ri = (int)clampd(r + 1e-6, 0, 255), gi = (int)clampd(g + 1e-6, 0, 255), bi = (int)clampd(b + 1e-6, 0, 255);
    return sr.bpp == 15 ? (uint16_t)((ri >> 3) << 10 | (gi >> 3) << 5 | bi >> 3)
                        : (uint16_t)((ri >> 3) << 11 | (gi >> 2) << 5 | bi >> 3);
}

static void unpack(uint16_t p, double c[3])
{
    if (sr.bpp == 15) {
        const int r = (p >> 10) & 31, g = (p >> 5) & 31, b = p & 31;
        c[0] = r << 3 | r >> 2, c[1] = g << 3 | g >> 2, c[2] = b << 3 | b >> 2;
    } else {
        const int r = p >> 11, g = (p >> 5) & 63, b = p & 31;
        c[0] = r << 3 | r >> 2, c[1] = g << 2 | g >> 4, c[2] = b << 3 | b >> 2;
    }
}

static int wrap(int i, int n, int mode)
{
    if (mode == 0)                          /* repeat */
        return ((i % n) + n) % n;
    if (mode == 1) {                        /* mirror */
        const int k = ((i % (2 * n)) + 2 * n) % (2 * n);
        return k < n ? k : 2 * n - 1 - k;
    }
    return i < 0 ? 0 : i >= n ? n - 1 : i;  /* clamp to the edge */
}

static void texel(int n, int i, int j, double c[4])
{
    const int w = sr.lw - n > 0 ? 1 << (sr.lw - n) : 1, h = sr.lh - n > 0 ? 1 << (sr.lh - n) : 1;
    const uint32_t p = sr.texel[n][wrap(j, h, sr.wrap_v) * w + wrap(i, w, sr.wrap_u)];
    c[0] = (p >> 16) & 255, c[1] = (p >> 8) & 255, c[2] = p & 255, c[3] = p >> 24;
}

/* OpenGL's sample of level n at (u, v) normalised; linear: the four texels' blend */
static void sample(int n, int linear, double u, double v, double c[4])
{
    const int w = sr.lw - n > 0 ? 1 << (sr.lw - n) : 1, h = sr.lh - n > 0 ? 1 << (sr.lh - n) : 1;
    double s = u * w, t = v * h;
    int k;
    if (!linear) {
        texel(n, (int)floor(s), (int)floor(t), c);
    } else {
        double t00[4], t10[4], t01[4], t11[4], fu, fv;
        int i0, j0;
        s -= 0.5, t -= 0.5;
        i0 = (int)floor(s), j0 = (int)floor(t);
        fu = s - i0, fv = t - j0;
        texel(n, i0, j0, t00), texel(n, i0 + 1, j0, t10), texel(n, i0, j0 + 1, t01), texel(n, i0 + 1, j0 + 1, t11);
        for (k = 0; k < 4; k++)
            c[k] = (1 - fu) * (1 - fv) * t00[k] + fu * (1 - fv) * t10[k] + (1 - fu) * fv * t01[k] + fu * fv * t11[k];
    }
}

/* The minification and magnification filters, the level from lambda (OpenGL 1.1 3.8.1) */
static void filter(double u, double v, double lambda, double c[4])
{
    const int last = sr.levels - 1;
    int k;
    if (lambda <= 0 || sr.min_filter <= 1) {
        sample(0, lambda <= 0 ? sr.mag_linear : sr.min_filter == 1, u, v, c);
        return;
    }
    if (sr.min_filter == 2 || sr.min_filter == 4) {          /* *_MIPMAP_NEAREST */
        int d = lambda <= 0.5 ? 0 : (int)ceil(lambda + 0.5) - 1;
        if (d > last) d = last;
        sample(d, sr.min_filter == 4, u, v, c);
    } else {                                                /* *_MIPMAP_LINEAR */
        const int d1 = (int)floor(lambda) > last ? last : (int)floor(lambda), d2 = d1 + 1 > last ? last : d1 + 1;
        const double fr = lambda - floor(lambda);
        double c1[4], c2[4];
        sample(d1, sr.min_filter == 5, u, v, c1);
        sample(d2, sr.min_filter == 5, u, v, c2);
        for (k = 0; k < 4; k++)
            c[k] = (1 - fr) * c1[k] + fr * c2[k];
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

/* A blend factor's value for channel k (0-2 colour, 3 alpha): s the source, d the destination (d[3]: 255, no
 * destination alpha in 565) */
static double factor(int code, int is_src, const double s[4], const double d[4], int k)
{
    switch (code) {
    case 0: return 0;
    case 1: return 1;
    case 2: return s[k] / 255;
    case 3: return 1 - s[k] / 255;
    case 4: return s[3] / 255;
    case 5: return 1 - s[3] / 255;
    case 6: return d[3] / 255;
    case 7: return 1 - d[3] / 255;
    case 8: return d[k] / 255;
    case 9: return 1 - d[k] / 255;
    case 10: return k == 3 ? 1 : dmin(s[3] / 255, 1 - d[3] / 255);
    case 11: return is_src ? s[3] / 255 : 1 - s[3] / 255;
    case 12: return is_src ? 1 - s[3] / 255 : s[3] / 255;
    default: return 0;
    }
}

static double *chanp(sr_vertex *p, int k) { return k == 0 ? &p->r : k == 1 ? &p->g : k == 2 ? &p->b : k == 3 ? &p->a : &p->f; }
static double chan(const sr_vertex *p, int k) { return *chanp((sr_vertex *)p, k); }

void sr_tri(const sr_vertex *a, const sr_vertex *b, const sr_vertex *c)
{
    const sr_vertex *v[3] = { a, b, c };
    double area = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    double span_xt, span_yt, span_xb, span_yb, span_xl = 0, eA = 0, eC = 0, eU = 0;
    int span_dir, bytes_centred = 0;
    sr_vertex cv[3];
    double dwx[3], dwy[3], q[3], su[3], sv[3];
    const double tw = ldexp(1.0, sr.lw), th = ldexp(1.0, sr.lh);
    int x0, x1, y0, y1, x, y, i;
    if (area == 0)
        return;
    if (area < 0) {                         /* counter-clockwise on the screen (y down) */
        const sr_vertex *t = v[1];
        v[1] = v[2], v[2] = t;
        area = -area;
    }
    for (i = 0; i < 3; i++) {
        const sr_vertex *p = v[(i + 1) % 3], *r = v[(i + 2) % 3];
        dwx[i] = -(r->y - p->y) / area, dwy[i] = (r->x - p->x) / area;
        q[i] = sr.persp ? v[i]->w : 1.0;
        su[i] = v[i]->u * q[i], sv[i] = v[i]->v * q[i];
    }
    {   /* the chip's view (as tri.c sorts and picks the direction, in its coordinates) */
        const sr_vertex *o[3] = { a, b, c }, *t;
        if (o[1]->y < o[0]->y) t = o[0], o[0] = o[1], o[1] = t;
        if (o[2]->y < o[1]->y) t = o[1], o[1] = o[2], o[2] = t;
        if (o[1]->y < o[0]->y) t = o[0], o[0] = o[1], o[1] = t;
        span_xt = o[0]->x + sr.chip_bias, span_yt = o[0]->y + sr.chip_bias;
        span_xb = o[2]->x + sr.chip_bias, span_yb = o[2]->y + sr.chip_bias;
        {
            const double xm = o[1]->x + sr.chip_bias, ym = o[1]->y + sr.chip_bias;
            if (xm <= span_xt && xm <= span_xb)
                span_dir = 1;
            else if (xm >= span_xt && xm >= span_xb)
                span_dir = 0;
            else
                span_dir = xm - (span_xb + (ym - span_yb) * (span_xt - span_xb) / (span_yt - span_yb)) > 0 ? 0 : 1;
        }
    }
    if (sr.chip_span && sr.centre_fix == 1 && !sr.flat) {
        /* (the layer sends the centred colour and fog as bytes, rounded and clamped: the chip interpolates those) */
        const double cA = span_dir ? -0.5 : 0.5;
        int k;
        for (i = 0; i < 3; i++)
            cv[i] = *v[i];
        for (k = 0; k < 5; k++) {
            double d = 0;
            for (i = 0; i < 3; i++)
                d += dwx[i] * chan(v[i], k);
            for (i = 0; i < 3; i++)
                *chanp(&cv[i], k) = clampd(floor(chan(v[i], k) + cA * d + 0.5), 0, 255);
        }
        for (i = 0; i < 3; i++)
            v[i] = &cv[i];
        bytes_centred = 1;
    }
    x0 = (int)floor(dmin(a->x, dmin(b->x, c->x))) - 1, x1 = (int)ceil(dmax(a->x, dmax(b->x, c->x))) + 1;
    y0 = (int)floor(dmin(a->y, dmin(b->y, c->y))) - 1, y1 = (int)ceil(dmax(a->y, dmax(b->y, c->y))) + 1;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > sr_w) x1 = sr_w;
    if (y1 > sr_h) y1 = sr_h;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) {
            const double px = x + sr.centre, py = y + sr.centre;
            double w[3], col[4], z, f, zq;
            if (x == x0) {                  /* (each row: the long edge's x in the chip's coordinates) */
                const double yc = py + sr.chip_bias;
                /* (the centring is what the layer sent the chip: part of the chip's model, never OpenGL's) */
                const double cA = sr.centre_fix ? (span_dir ? -0.5 : 0.5) : 0;
                span_xl = span_xb + (yc - span_yb) * (span_xt - span_xb) / (span_yt - span_yb);
                eA = sr.chip_span ? cA + span_xl - (span_dir ? floor(span_xl) : ceil(span_xl)) : 0;
                eC = sr.chip_span && bytes_centred ? eA - cA : eA;
            }
            int in = 1, hair = 0;
            const long at = (long)y * sr_w + x;
            for (i = 0; i < 3; i++) {
                const sr_vertex *p = v[(i + 1) % 3], *r = v[(i + 2) % 3];
                const double e = (r->x - p->x) * (py - p->y) - (r->y - p->y) * (px - p->x);
                if (e < 0 || (e == 0 && !((r->y == p->y && r->x > p->x) || r->y < p->y)))
                    in = 0;
                w[i] = e / area;
            }
            if (!in)
                continue;
            z = w[0] * v[0]->z + w[1] * v[1]->z + w[2] * v[2]->z;
            f = w[0] * v[0]->f + w[1] * v[1]->f + w[2] * v[2]->f + eC * (dwx[0] * v[0]->f + dwx[1] * v[1]->f + dwx[2] * v[2]->f);
            if (sr.flat) {
                col[0] = c->r, col[1] = c->g, col[2] = c->b, col[3] = c->a;
            } else {
                col[0] = w[0] * v[0]->r + w[1] * v[1]->r + w[2] * v[2]->r + eC * (dwx[0] * v[0]->r + dwx[1] * v[1]->r + dwx[2] * v[2]->r);
                col[1] = w[0] * v[0]->g + w[1] * v[1]->g + w[2] * v[2]->g + eC * (dwx[0] * v[0]->g + dwx[1] * v[1]->g + dwx[2] * v[2]->g);
                col[2] = w[0] * v[0]->b + w[1] * v[1]->b + w[2] * v[2]->b + eC * (dwx[0] * v[0]->b + dwx[1] * v[1]->b + dwx[2] * v[2]->b);
                col[3] = w[0] * v[0]->a + w[1] * v[1]->a + w[2] * v[2]->a + eC * (dwx[0] * v[0]->a + dwx[1] * v[1]->a + dwx[2] * v[2]->a);
            }
            if (sr.tex) {
                double A = 0, Ax = 0, Ay = 0, B = 0, Bx = 0, By = 0, Q = 0, Qx = 0, Qy = 0, u, vv, t[4], rho2, lambda;
                for (i = 0; i < 3; i++) {
                    A += w[i] * su[i], Ax += dwx[i] * su[i], Ay += dwy[i] * su[i];
                    B += w[i] * sv[i], Bx += dwx[i] * sv[i], By += dwy[i] * sv[i];
                    Q += w[i] * q[i], Qx += dwx[i] * q[i], Qy += dwy[i] * q[i];
                }
                if (sr.chip_span) {             /* U: from the side where u w grows (eU per triangle, by Ax) */
                    const double cU = sr.centre_fix ? (Ax >= 0 ? 0.5 : -0.5) : 0;
                    eU = cU + span_xl - (Ax >= 0 ? ceil(span_xl) : floor(span_xl));
                }
                A += Ax * eU, B += Bx * eA, Q += Qx * eA;   /* (the chip's span start: u w, v w, w) */
                u = A / Q, vv = B / Q;
                {   /* the footprint in level 0's texels */
                    const double ux = (Ax - u * Qx) / Q * tw, uy = (Ay - u * Qy) / Q * tw;
                    const double vx = (Bx - vv * Qx) / Q * th, vy = (By - vv * Qy) / Q * th;
                    /* (the chip's rule with chip_span: the larger x step, log2 by exponent and mantissa) */
                    const int lr = sr.lod_rule ? sr.lod_rule : sr.chip_span ? 7 : 8;
                    if (lr == 1)
                        rho2 = dmax(fabs(ux) + fabs(vx), fabs(uy) + fabs(vy)), rho2 *= rho2;
                    else if (lr == 2)
                        rho2 = dmax(dmax(fabs(ux), fabs(vx)), dmax(fabs(uy), fabs(vy))), rho2 *= rho2;
                    else if (lr == 3)
                        rho2 = fabs(ux * vy - uy * vx);
                    else if (lr == 4)
                        rho2 = ux * ux + vx * vx;
                    else if (lr == 5)
                        rho2 = uy * uy + vy * vy;
                    else if (lr == 6)
                        rho2 = dmin(ux * ux + vx * vx, uy * uy + vy * vy);
                    else if (lr == 7)
                        rho2 = dmax(fabs(ux), fabs(vx)), rho2 *= rho2;
                    else
                        rho2 = dmax(ux * ux + vx * vx, uy * uy + vy * vy);
                    lambda = rho2 > 0 ? 0.5 * log(rho2) / log(2.0) : -16;
                    if (lr == 7 && rho2 > 0) {     /* (log2 as a float's exponent and mantissa) */
                        int e;
                        const double m = frexp(sqrt(rho2), &e);    /* rho = m 2^e, m in [0.5, 1) */
                        lambda = (e - 1) + (2 * m - 1);
                    }
                    if (sr.lod_sel)
                        lambda += sr.lod_sel == 1 ? -0.5 : sr.lod_sel == 2 ? 0.5 : sr.lod_sel == 3 ? -1 : 1;
                }
                filter(u, vv, lambda, t);
                if (!sr.has_alpha)
                    t[3] = 255;
                if (sr.env == 1) {                          /* MODULATE */
                    for (i = 0; i < 3; i++)
                        col[i] = t[i] * col[i] / 255;
                    if (sr.has_alpha)
                        col[3] = t[3] * col[3] / 255;
                } else if (sr.env == 2) {                   /* DECAL */
                    for (i = 0; i < 3; i++)
                        col[i] = col[i] * (1 - t[3] / 255) + t[i] * t[3] / 255;
                } else {                                    /* REPLACE */
                    for (i = 0; i < 3; i++)
                        col[i] = t[i];
                    if (sr.has_alpha)
                        col[3] = t[3];
                }
            }
            if (sr.fog) {
                double ff = clampd(f, 0, 255) / 255;
                if (sr.fog_inverted)
                    ff = 1 - ff;
                col[0] = col[0] * ff + ((sr.fogc >> 16) & 255) * (1 - ff);
                col[1] = col[1] * ff + ((sr.fogc >> 8) & 255) * (1 - ff);
                col[2] = col[2] * ff + (sr.fogc & 255) * (1 - ff);
            }
            if (sr.atest) {
                const double al = clampd(col[3], 0, 255);
                if (fabs(al - sr.aref) <= 4)
                    hair = 1;
                if (!hair && !cmp(sr.afunc, floor(al), sr.aref))
                    continue;
            }
            zq = floor(clampd(z, 0, 1) * sr.zscale);
            if (zq > (sr.zscale == 32768 ? 32767 : 65535))
                zq = sr.zscale == 32768 ? 32767 : 65535;
            if (sr.ztest) {
                if (fabs(zq - sr_z[at]) <= 2)
                    hair = 1;
                if (!hair && !cmp(sr.zfunc, zq, sr_z[at]))
                    continue;
            }
            if (sr.zwrite && !hair)
                sr_z[at] = (uint16_t)zq;
            if (sr.blend) {
                double d[4], s[4], o[3];
                const int dcode = sr.src == 11 || sr.src == 12 ? sr.src : sr.dst;    /* (BOTH_*: both factors) */
                unpack(sr_col[at], d);
                d[3] = sr.dst_alpha;
                for (i = 0; i < 4; i++)
                    s[i] = clampd(col[i], 0, 255);
                for (i = 0; i < 3; i++)
                    o[i] = s[i] * factor(sr.src, 1, s, d, i) + d[i] * factor(dcode, 0, s, d, i);
                col[0] = o[0], col[1] = o[1], col[2] = o[2];
            }
            sr_col[at] = sr_pack(col[0], col[1], col[2]);
            sr_mask[at] = hair ? 2 : 1;
        }
}

void sr_compare(const volatile uint8_t *fb, int pitch, int tol, sr_result *o)
{
    int x, y;
    memset(o, 0, sizeof *o);
    for (y = 0; y < sr_h; y++) {
        const volatile uint16_t *row = (const volatile uint16_t *)(fb + (long)y * pitch);
        for (x = 0; x < sr_w; x++) {
            const long at = (long)y * sr_w + x;
            const uint16_t got = (uint16_t)(sr.bpp == 15 ? row[x] & 0x7FFF : row[x]), want = sr_col[at];
            int dr, dg, db;
            if (sr_mask[at] == 2)
                continue;
            if (sr_mask[at] == 1)
                o->expected++;
            if (!sr_mask[at]) {
                if (got != want && o->cover++ == 0)
                    snprintf(o->first, sizeof o->first, "coverage at %d,%d: %04x, want %04x (none)", x, y, got, want);
                continue;
            }
            o->drawn++;
            if (got == 0 && want != 0) {
                if (o->cover++ == 0)
                    snprintf(o->first, sizeof o->first, "coverage at %d,%d: none, want %04x", x, y, want);
                continue;
            }
            if (sr.bpp == 15)
                dr = abs((got >> 10) - (want >> 10)), dg = abs(((got >> 5) & 31) - ((want >> 5) & 31));
            else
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
