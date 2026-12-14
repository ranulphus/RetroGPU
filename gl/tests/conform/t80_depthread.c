/* t80: the depth buffer read back, glReadPixels of GL_DEPTH_COMPONENT from the window (Return to Castle Wolfenstein's
 * light flares read one depth each, RB_TestFlare: 1x1 as GL_FLOAT). Drawn depth-tested in an ortho projection (depth
 * (1 - z) / 2): overlapping quads at known depths, a triangle, a quad sloped in x and y, a scissored clear at 0.5, and
 * the clear's 1.0 where nothing is drawn. Then, each against the depth at the pixel's centre within the depth
 * buffer's precision (GL_DEPTH_BITS: STEPS steps, the sloped quad also SLOPE_PX of a pixel's change):
 * - "points": 1x1 reads (GL_FLOAT) inside each part; "corners": the window's four corner pixels, three covered at
 *   different depths and the top-left the clear's (a reader that turns y the wrong way reads another's there);
 * - "queued": a quad drawn and the depth under it read at once (what was queued is drawn first);
 * - "rect-*": 64x48 across three depths and 80x60 of the sloped quad, as GL_FLOAT, GL_UNSIGNED_SHORT and
 *   GL_UNSIGNED_INT; "pack": 5x3 as GL_UNSIGNED_SHORT under GL_PACK_ALIGNMENT 4 (rows padded, the padding untouched);
 * - "window": the whole window (GL_FLOAT), every pixel but those within a pixel of the triangle's edges.
 * Frames: t80_0 the scene; t80_1 the window's depths read back as greys, a 20x20 cell each (its centre's). */
#include "ct.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Allowed: two of the depth buffer's steps (its rounding, and Mesa's); where the depth slopes, also an eighth of a
 * pixel's change, for chips whose setup interpolates from another sub-pixel origin (the read is what is tested: in
 * Loop A the G200, G400 and G450 came within 1.2 steps there at 16 and 24 bits, Mesa within 0.5) */
#define STEPS 2.0
#define SLOPE_PX 0.125

typedef struct { float x0, y0, x1, y1, d; } rect;
static const rect quads[3] = {
    { 0, 0, 400, 300, 0.75f },          /* A: the bottom-left corner */
    { 200, 200, 640, 480, 0.25f },      /* B: the top-right corner, in front of A */
    { 100, 100, 300, 400, 0.9f },       /* C: behind A and B and the scissored clear: seen at x 100-200, y 300-360 */
};
static const rect sbox = { 40, 360, 120, 440, 0.5f };   /* the scissored clear */
static const rect late = { 20, 20, 60, 60, 0.1f };      /* drawn after the first reads ("queued") */
static const float tri[3][2] = { { 240, 20 }, { 380, 20 }, { 310, 160 } };     /* in front of A */
#define TRI_D 0.4f
static int late_drawn;
static double step;                     /* one step of the depth buffer: 1 / (2^bits - 1) */

/* The sloped quad: x 440-640, y 0-180 (the bottom-right corner) */
static double sloped(double x, double y)
{
    return 0.05 + 0.6 * (x - 440.0) / 200.0 + 0.3 * y / 180.0;
}

static int inside(const rect *r, double x, double y)
{
    return x >= r->x0 && x < r->x1 && y >= r->y0 && y < r->y1;
}

static double side(int i, double x, double y)
{
    const float *a = tri[i], *b = tri[(i + 1) % 3];
    return (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]);
}

/* Within a pixel of the triangle's edges (where renderers may cover a pixel differently) */
static int near_tri(double x, double y)
{
    int i;
    for (i = 0; i < 3; i++) {
        const float *a = tri[i], *b = tri[(i + 1) % 3];
        const double dx = b[0] - a[0], dy = b[1] - a[1], len = sqrt(dx * dx + dy * dy);
        double t = ((x - a[0]) * dx + (y - a[1]) * dy) / (len * len), px, py;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        px = a[0] + t * dx - x, py = a[1] + t * dy - y;
        if (px * px + py * py <= 1.0)
            return 1;
    }
    return 0;
}

/* The depth GL gives pixel (px, py) (rows up), and whether it is the sloped quad's */
static double expect(int px, int py, int *slope)
{
    const double x = px + 0.5, y = py + 0.5;
    double d = inside(&sbox, x, y) ? 0.5 : 1.0;
    int i;
    *slope = 0;
    for (i = 0; i < 3; i++)
        if (inside(&quads[i], x, y) && quads[i].d < d)
            d = quads[i].d;
    if (side(0, x, y) > 0 && side(1, x, y) > 0 && side(2, x, y) > 0 && TRI_D < d)
        d = TRI_D;
    if (x >= 440 && y < 180 && sloped(x, y) < d) {
        d = sloped(x, y);
        *slope = 1;
    }
    if (late_drawn && inside(&late, x, y) && late.d < d)
        d = late.d;
    return d;
}

static double tol(int slope)
{
    return STEPS * step + (slope ? SLOPE_PX * (0.6 / 200.0 + 0.3 / 180.0) : 0.0);
}

static void quad(const rect *r, float g, float b)
{
    const float z = 1.0f - 2.0f * r->d;
    glColor3f(r->d, g, b);
    glBegin(GL_QUADS);
    glVertex3f(r->x0, r->y0, z); glVertex3f(r->x1, r->y0, z); glVertex3f(r->x1, r->y1, z); glVertex3f(r->x0, r->y1, z);
    glEnd();
}

static void scene(void)
{
    static const float x[4] = { 440, 640, 640, 440 }, y[4] = { 0, 0, 180, 180 };
    int i;
    glClearColor(0.1f, 0.1f, 0.12f, 1);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor((GLint)sbox.x0, (GLint)sbox.y0, (GLsizei)(sbox.x1 - sbox.x0), (GLsizei)(sbox.y1 - sbox.y0));
    glClearDepth(sbox.d);
    glClear(GL_DEPTH_BUFFER_BIT);
    glClearDepth(1.0);
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    quad(&quads[0], 0.2f, 0.2f);
    quad(&quads[1], 0.8f, 0.3f);
    quad(&quads[2], 0.4f, 1.0f);
    glColor3f(1, 1, 0.2f);
    glBegin(GL_TRIANGLES);
    for (i = 0; i < 3; i++)
        glVertex3f(tri[i][0], tri[i][1], 1.0f - 2.0f * TRI_D);
    glEnd();
    glBegin(GL_QUADS);
    for (i = 0; i < 4; i++) {
        const double d = sloped(x[i], y[i]);
        glColor3f(0.9f, (float)d, 0.9f);
        glVertex3f(x[i], y[i], (float)(1.0 - 2.0 * d));
    }
    glEnd();
}

/* The worst of a set of reads, in the tolerance's units (<= 1 passes) */
typedef struct { double worst, got, want; int x, y, n; } result;

static void note(result *r, int x, int y, double got, double want, double t)
{
    const double e = fabs(got - want) / t;
    if (!r->n++ || e > r->worst) {
        r->worst = e;
        r->got = got, r->want = want, r->x = x, r->y = y;
    }
}

static void report(const char *name, const result *r)
{
    ct_check(name, r->n > 0 && r->worst <= 1.0, "%d read, worst %.3f of the tolerance at (%d, %d): %.8f, %.8f wanted",
             r->n, r->worst, r->x, r->y, r->got, r->want);
}

static void points(const char *name, const int (*p)[2], int n)
{
    result r = { 0, 0, 0, 0, 0, 0 };
    int i, s;
    for (i = 0; i < n; i++) {
        GLfloat v = -1.0f;
        const double want = expect(p[i][0], p[i][1], &s);
        glReadPixels(p[i][0], p[i][1], 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &v);
        note(&r, p[i][0], p[i][1], v, want, tol(s));
    }
    report(name, &r);
}

/* A rectangle read as `type`, each value against the depth wanted */
static void area(result *r, int x0, int y0, int w, int h, GLenum type)
{
    const int size = type == GL_UNSIGNED_SHORT ? 2 : 4;
    unsigned char *buf = (unsigned char *)malloc((size_t)w * h * size);
    int x, y, s;
    memset(buf, 0xA5, (size_t)w * h * size);
    glReadPixels(x0, y0, w, h, GL_DEPTH_COMPONENT, type, buf);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            const size_t k = (size_t)y * w + x;
            const double want = expect(x0 + x, y0 + y, &s);
            double got, t = tol(s);
            if (type == GL_FLOAT)
                got = ((const GLfloat *)buf)[k];
            else if (type == GL_UNSIGNED_SHORT) {
                got = ((const GLushort *)buf)[k] / 65535.0;
                t += 0.5 / 65535.0;                     /* (a deeper buffer's value rounded to 16 bits) */
            } else
                got = ((const GLuint *)buf)[k] / 4294967295.0;
            note(r, x0 + x, y0 + y, got, want, t);
        }
    free(buf);
}

static void rects(const char *name, GLenum type)
{
    result r = { 0, 0, 0, 0, 0, 0 };
    area(&r, 368, 168, 64, 48, type);           /* A 0.75, B 0.25 and the clear's 1.0 */
    area(&r, 500, 100, 80, 60, type);           /* the sloped quad */
    report(name, &r);
}

/* 5x3 as GL_UNSIGNED_SHORT across A and B under GL_PACK_ALIGNMENT 4: rows of 12 bytes, the last two of each not
 * written */
static void pack(void)
{
    unsigned char buf[36];
    result r = { 0, 0, 0, 0, 0, 0 };
    int x, y, s, pad = 1;
    memset(buf, 0xA5, sizeof buf);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(380, 198, 5, 3, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, buf);
    for (y = 0; y < 3; y++) {
        for (x = 0; x < 5; x++) {
            GLushort u;
            memcpy(&u, buf + y * 12 + x * 2, 2);
            note(&r, 380 + x, 198 + y, u / 65535.0, expect(380 + x, 198 + y, &s), tol(s) + 0.5 / 65535.0);
        }
        pad &= buf[y * 12 + 10] == 0xA5 && buf[y * 12 + 11] == 0xA5;
    }
    ct_check("pack", pad && r.worst <= 1.0, "padding %s; worst %.3f of the tolerance at (%d, %d): %.8f, %.8f wanted",
             pad ? "untouched" : "WRITTEN", r.worst, r.x, r.y, r.got, r.want);
}

void ct_run(void)
{
    static const int corners[4][2] = { { 0, 0 }, { 0, CT_H - 1 }, { CT_W - 1, CT_H - 1 }, { CT_W - 1, 0 } };
    static const int inner[9][2] = { { 50, 50 }, { 500, 400 }, { 300, 250 }, { 150, 350 }, { 60, 400 },
                                     { 110, 380 }, { 310, 60 }, { 540, 90 }, { 420, 100 } };
    static const int under[1][2] = { { 40, 40 } };
    GLint bits = 0;
    float *all;
    double worst[2] = { 0, 0 };
    result r = { 0, 0, 0, 0, 0, 0 };
    int x, y, s, skipped = 0;
    glGetIntegerv(GL_DEPTH_BITS, &bits);
    if (bits <= 0) {
        ct_log("CT-SKIP no depth buffer");
        return;
    }
    step = 1.0 / (bits >= 32 ? 4294967295.0 : (double)((1u << bits) - 1u));
    ct_log("depth bits %d", (int)bits);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    scene();
    points("corners", corners, 4);
    points("points", inner, 9);
    quad(&late, 1, 1);                          /* (and its depth read at once) */
    late_drawn = 1;
    points("queued", under, 1);
    rects("rect-float", GL_FLOAT);
    rects("rect-ushort", GL_UNSIGNED_SHORT);
    rects("rect-uint", GL_UNSIGNED_INT);
    pack();
    ct_frame("t80_0");

    all = (float *)malloc((size_t)CT_W * CT_H * sizeof(float));
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, CT_W, CT_H, GL_DEPTH_COMPONENT, GL_FLOAT, all);
    for (y = 0; y < CT_H; y++)
        for (x = 0; x < CT_W; x++) {
            const double want = expect(x, y, &s);
            if (near_tri(x + 0.5, y + 0.5))
                skipped++;
            else {
                const double e = fabs(all[(size_t)y * CT_W + x] - want) / step;
                note(&r, x, y, all[(size_t)y * CT_W + x], want, tol(s));
                if (e > worst[s])
                    worst[s] = e;
            }
        }
    report("window", &r);
    ct_log("window: %d pixels by the triangle's edges not compared; worst %.2f steps flat, %.2f sloped", skipped,
           worst[0], worst[1]);
    glDisable(GL_DEPTH_TEST);                   /* t80_1: the depths read, a grey cell each */
    glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_QUADS);
    for (y = 0; y < CT_H; y += 20)
        for (x = 0; x < CT_W; x += 20) {
            const int o = near_tri(x + 10.5, y + 10.5) ? 4 : 0;     /* (a centre by the triangle's edge: beside it) */
            const float d = all[(size_t)(y + 10 + o) * CT_W + x + 10 + o];
            glColor3f(d, d, d);
            glVertex2i(x, y); glVertex2i(x + 20, y); glVertex2i(x + 20, y + 20); glVertex2i(x, y + 20);
        }
    glEnd();
    free(all);
    ct_frame("t80_1");
}
