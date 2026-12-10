/* t75: non-finite vertices (gl/docs/backend-interface.md, "Non-finite vertices"): a primitive with a NaN, +Inf or
 * -Inf in a vertex's x, y, z or w is dropped whole (the triangle, quad or polygon, line or point that uses it), and
 * every finite primitive draws as it would without it. GL leaves what such a vertex draws undefined; a card's setup
 * engine can hang on one (the Radeon 9200, 2026-12-09), so DOS-GL never sends one.
 *
 * Each frame is drawn twice: with the bad vertices (each in a sequence of finite primitives, between two finite
 * sequences) and with the primitives that use them left out, through the same path. The two are compared here,
 * pixel for pixel (HX-TEST nonfinite-N), so the result doesn't depend on the reference's handling of NaN; the frame
 * without them is saved and compared with Mesa's as usual (and each cell checked to have drawn something), so
 * dropping too much fails too. The reference's build (not DOS-GL) draws only that one.
 *
 * Frames 0-3: triangles, strips, fans, quads, quad strips and polygons (a row each), with a NaN of sign bit clear
 * (C's NAN; the back ends' outcodes by sign bits took one for inside), one of every bit set (0xFFFFFFFF: what a
 * game's array held on the P3, 2026-12-09), +Inf and -Inf; frames 4-7: lines, line strips, line loops and points,
 * the same. Columns: the paths a position takes: immediate mode, glDrawArrays, glDrawElements, both from a buffer
 * object, and display lists of immediate mode and of glDrawArrays. In each cell four patches, the bad value in x, y,
 * z and w, each at another vertex of its sequence (for quads and quad strips each of a quad's roles: in both of its
 * triangles or in one). */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define CELL 80
#define PATCH 40
#define NPATH 7
#define MAXV 16

typedef struct { float p[4]; GLubyte c[4]; } vtx;

static const GLenum fill_modes[6] = { GL_TRIANGLES, GL_TRIANGLE_STRIP, GL_TRIANGLE_FAN, GL_QUADS, GL_QUAD_STRIP,
                                      GL_POLYGON };
static const GLenum line_modes[4] = { GL_LINES, GL_LINE_STRIP, GL_LINE_LOOP, GL_POINTS };
static int is_dosgl;

/* A mode's sequence in the rectangle (x0, y0, 36 x 10): n vertices */
static int gen(GLenum mode, float x0, float y0, vtx *v, const GLubyte col[4])
{
    int n = 0, i;
#define V(x, y) (v[n].p[0] = (x), v[n].p[1] = (y), v[n].p[2] = 0.0f, v[n].p[3] = 1.0f, memcpy(v[n].c, col, 4), n++)
    switch (mode) {
    case GL_TRIANGLES:
        for (i = 0; i < 4; i++) {
            V(x0 + 9 * i, y0); V(x0 + 9 * i + 8, y0); V(x0 + 9 * i + 4, y0 + 10);
        }
        break;
    case GL_TRIANGLE_STRIP:
        for (i = 0; i < 8; i++)
            V(x0 + 5 * i, i & 1 ? y0 + 10 : y0);
        break;
    case GL_TRIANGLE_FAN:
        V(x0 + 18, y0);
        for (i = 0; i < 7; i++)
            V(x0 + 18 - 18 * cosf(3.14159265f * i / 6), y0 + 10 * sinf(3.14159265f * i / 6));
        break;
    case GL_QUADS:
        for (i = 0; i < 3; i++) {
            V(x0 + 12 * i, y0); V(x0 + 12 * i + 10, y0); V(x0 + 12 * i + 10, y0 + 10); V(x0 + 12 * i, y0 + 10);
        }
        break;
    case GL_QUAD_STRIP:
        for (i = 0; i < 4; i++) {
            V(x0 + 12 * i, y0); V(x0 + 12 * i, y0 + 10);
        }
        break;
    case GL_POLYGON:
        V(x0 + 8, y0); V(x0 + 28, y0); V(x0 + 36, y0 + 5); V(x0 + 28, y0 + 10); V(x0 + 8, y0 + 10); V(x0, y0 + 5);
        break;
    case GL_LINES:
        for (i = 0; i < 3; i++) {
            V(x0 + 12 * i + 0.5f, y0 + 0.5f); V(x0 + 12 * i + 10.5f, y0 + 9.5f);
        }
        break;
    case GL_LINE_STRIP:
        for (i = 0; i < 6; i++)
            V(x0 + 7 * i + 0.5f, (i & 1 ? y0 + 9 : y0) + 0.5f);
        break;
    case GL_LINE_LOOP:
        V(x0 + 6.5f, y0 + 0.5f); V(x0 + 30.5f, y0 + 0.5f); V(x0 + 35.5f, y0 + 5.5f); V(x0 + 30.5f, y0 + 9.5f);
        V(x0 + 6.5f, y0 + 9.5f); V(x0 + 1.5f, y0 + 5.5f);
        break;
    default:                                    /* GL_POINTS */
        for (i = 0; i < 6; i++)
            V(x0 + 6 * i + 3.5f, y0 + 5.5f);
        break;
    }
#undef V
    return n;
}

/* The bad vertex of the sequence for component c (0-3: x, y, z, w): another vertex, another role, each */
static int bad_index(GLenum mode, int c)
{
    static const int tri[4] = { 1, 5, 6, 11 }, strip[4] = { 1, 3, 5, 7 }, fan[4] = { 0, 1, 4, 7 },
                     quads[4] = { 1, 3, 4, 10 }, qstrip[4] = { 0, 3, 4, 7 }, poly[4] = { 0, 1, 3, 5 },
                     lines[4] = { 1, 2, 3, 4 }, lstrip[4] = { 0, 2, 3, 5 }, loop[4] = { 0, 1, 3, 5 },
                     points[4] = { 2, 3, 4, 5 };
    switch (mode) {
    case GL_TRIANGLES: return tri[c];
    case GL_TRIANGLE_STRIP: return strip[c];
    case GL_TRIANGLE_FAN: return fan[c];
    case GL_QUADS: return quads[c];
    case GL_QUAD_STRIP: return qstrip[c];
    case GL_POLYGON: return poly[c];
    case GL_LINES: return lines[c];
    case GL_LINE_STRIP: return lstrip[c];
    case GL_LINE_LOOP: return loop[c];
    default: return points[c];
    }
}

/* ---- The paths -------------------------------------------------------------------------------------------- */

/* Vertices (v[ix[i]] for i < m) drawn as one draw of mode through path: 0 immediate mode, 1 glDrawArrays,
 * 2 glDrawElements, 3 glDrawArrays from a buffer object, 4 glDrawElements from buffer objects, 5 a display list of
 * immediate mode, 6 a display list of glDrawArrays. The elements' paths keep the vertices in reverse. */
static void draw(int path, GLenum mode, const vtx *v, const int *ix, int m)
{
    vtx a[MAXV];
    GLushort e[MAXV];
    GLuint buf[2], list = 0;
    int i;
    if (m <= 0)
        return;
    for (i = 0; i < m; i++) {
        const int j = path == 2 || path == 4 ? m - 1 - i : i;
        a[j] = v[ix[i]];
        e[i] = (GLushort)j;
    }
    if (path == 5 || path == 6) {
        list = glGenLists(1);
        glNewList(list, GL_COMPILE);
    }
    if (path == 0 || path == 5) {
        glBegin(mode);
        for (i = 0; i < m; i++) {
            glColor4ubv(a[i].c);
            glVertex4fv(a[i].p);
        }
        glEnd();
    } else {
        const GLvoid *base = a;
        if (path == 3 || path == 4) {
            glGenBuffersARB(2, buf);
            glBindBufferARB(GL_ARRAY_BUFFER_ARB, buf[0]);
            glBufferDataARB(GL_ARRAY_BUFFER_ARB, (GLsizeiptrARB)(m * sizeof *a), a, GL_STATIC_DRAW_ARB);
            base = NULL;
        }
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_COLOR_ARRAY);
        glVertexPointer(4, GL_FLOAT, sizeof *a, (const char *)base + offsetof(vtx, p));
        glColorPointer(4, GL_UNSIGNED_BYTE, sizeof *a, (const char *)base + offsetof(vtx, c));
        if (path == 2)
            glDrawElements(mode, m, GL_UNSIGNED_SHORT, e);
        else if (path == 4) {
            glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, buf[1]);
            glBufferDataARB(GL_ELEMENT_ARRAY_BUFFER_ARB, (GLsizeiptrARB)(m * sizeof *e), e, GL_STATIC_DRAW_ARB);
            glDrawElements(mode, m, GL_UNSIGNED_SHORT, NULL);
            glBindBufferARB(GL_ELEMENT_ARRAY_BUFFER_ARB, 0);
        } else
            glDrawArrays(mode, 0, m);
        glDisableClientState(GL_VERTEX_ARRAY);
        glDisableClientState(GL_COLOR_ARRAY);
        if (path == 3 || path == 4) {
            glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
            glDeleteBuffersARB(2, buf);
        }
    }
    if (list) {
        glEndList();
        glCallList(list);
        glDeleteLists(list, 1);
    }
}

/* All of a sequence's n vertices */
static void draw_all(int path, GLenum mode, const vtx *v, int n)
{
    int ix[MAXV], i;
    for (i = 0; i < n; i++)
        ix[i] = i;
    draw(path, mode, v, ix, n);
}

/* The sequence with vertex k's primitives left out, as draws of the same primitives in the same order: the vertices
 * before and after it (a strip's bad vertices are at odd places, so the part after starts on an even one and its
 * triangles keep their order), a fan's first vertex again, a loop's as a strip round from after k. */
static void draw_without(int path, GLenum mode, const vtx *v, int n, int k)
{
    int a[MAXV], b[MAXV], na = 0, nb = 0, i, lo, hi;
    switch (mode) {
    case GL_TRIANGLES: case GL_QUADS: case GL_LINES: case GL_POINTS: {
        const int per = mode == GL_TRIANGLES ? 3 : mode == GL_QUADS ? 4 : mode == GL_LINES ? 2 : 1;
        lo = k / per * per, hi = lo + per;
        for (i = 0; i < lo; i++) a[na++] = i;
        for (i = hi; i < n; i++) b[nb++] = i;
        break;
    }
    case GL_TRIANGLE_STRIP: case GL_LINE_STRIP:
        for (i = 0; i < k; i++) a[na++] = i;
        for (i = k + 1; i < n; i++) b[nb++] = i;
        break;
    case GL_QUAD_STRIP:
        for (i = 0; i < k / 2 * 2; i++) a[na++] = i;
        for (i = k / 2 * 2 + 2; i < n; i++) b[nb++] = i;
        break;
    case GL_TRIANGLE_FAN:
        if (k == 0)
            break;
        for (i = 0; i < k; i++) a[na++] = i;
        b[nb++] = 0;
        for (i = k + 1; i < n; i++) b[nb++] = i;
        break;
    case GL_LINE_LOOP:
        for (i = 1; i < n; i++) a[na++] = (k + i) % n;
        draw(path, GL_LINE_STRIP, v, a, na);
        return;
    default:                                    /* GL_POLYGON: nothing */
        break;
    }
    draw(path, mode, v, a, na);
    draw(path, mode, v, b, nb);
}

/* ---- The frames ------------------------------------------------------------------------------------------- */

static float bad_value(int which)
{
    static const unsigned bits[4] = { 0x7FC00000u, 0xFFFFFFFFu, 0x7F800000u, 0xFF800000u };
    float f;
    memcpy(&f, &bits[which], sizeof f);
    return f;
}

/* One frame: modes in rows, paths in columns, the bad value `which` (0 NaN, 1 NaN 0xFFFFFFFF, 2 +Inf, 3 -Inf); with
 * or without the bad vertices */
static void scene(const GLenum *modes, int nmodes, int which, int with_bad)
{
    int r, path, c;
    glClear(GL_COLOR_BUFFER_BIT);
    for (r = 0; r < nmodes; r++)
        for (path = 0; path < NPATH; path++)
            for (c = 0; c < 4; c++) {
                const float x0 = (float)(path * CELL + (c & 1) * PATCH + 2), y0 = (float)(r * CELL + (c >> 1) * PATCH + 2);
                const GLubyte ca[4] = { (GLubyte)(60 + 25 * path), (GLubyte)(90 + 30 * c), 200, 255 },
                              cb[4] = { 240, (GLubyte)(60 + 25 * path), (GLubyte)(80 + 40 * c), 255 },
                              cc[4] = { (GLubyte)(80 + 40 * c), 220, (GLubyte)(60 + 25 * path), 255 };
                vtx v[MAXV];
                int n, k;
                n = gen(modes[r], x0, y0, v, ca);
                draw_all(path, modes[r], v, n);
                n = gen(modes[r], x0, y0 + 12, v, cb);
                k = bad_index(modes[r], c);
                if (with_bad) {
                    v[k].p[c] = bad_value(which);
                    draw_all(path, modes[r], v, n);
                } else
                    draw_without(path, modes[r], v, n, k);
                n = gen(modes[r], x0, y0 + 24, v, cc);
                draw_all(path, modes[r], v, n);
            }
}

static unsigned char with_bad[CT_W * CT_H * 4], without[CT_W * CT_H * 4];

static void frame(int f, const GLenum *modes, int nmodes, int which)
{
    static const char *const names[4] = { "NaN", "NaN ffffffff", "+Inf", "-Inf" };
    char name[16];
    int r, path, empty = 0;
    long diff = 0, first = -1, i;
    if (is_dosgl) {
        scene(modes, nmodes, which, 1);
        glReadPixels(0, 0, CT_W, CT_H, GL_RGBA, GL_UNSIGNED_BYTE, with_bad);
    }
    scene(modes, nmodes, which, 0);
    glReadPixels(0, 0, CT_W, CT_H, GL_RGBA, GL_UNSIGNED_BYTE, without);
    snprintf(name, sizeof name, "t75_%d", f);
    ct_frame(name);
    /* Each cell drew something (an implementation dropping too much shows here as in the comparison with Mesa) */
    for (r = 0; r < nmodes; r++)
        for (path = 0; path < NPATH; path++) {
            int x, y, lit = 0;
            for (y = r * CELL; y < (r + 1) * CELL; y++)
                for (x = path * CELL; x < (path + 1) * CELL; x++)
                    lit += without[(y * CT_W + x) * 4 + 0] > 40 || without[(y * CT_W + x) * 4 + 1] > 40;
            if (lit < 40) {
                ct_log("t75 frame %d: mode %04x path %d drew %d pixels", f, modes[r], path, lit);
                empty++;
            }
        }
    snprintf(name, sizeof name, "drawn-%d", f);
    ct_check(name, empty == 0, "%s: %d of %d cells drew almost nothing", names[which], empty, nmodes * NPATH);
    if (!is_dosgl)
        return;
    for (i = 0; i < CT_W * CT_H * 4; i++)
        if (with_bad[i] != without[i]) {
            if (first < 0)
                first = i / 4;
            diff++;
        }
    snprintf(name, sizeof name, "nonfinite-%d", f);
    ct_check(name, diff == 0, "%s in x, y, z, w: %ld bytes differ from the frame without them%s", names[which], diff,
             first < 0 ? "" : " (first at a cell below)");
    if (first >= 0)
        ct_log("t75 frame %d: first difference at x %ld y %ld (cell: mode row %ld, path %ld, patch %ld)", f,
               first % CT_W, first / CT_W, first / CT_W / CELL, first % CT_W / CELL,
               (first % CT_W % CELL) / PATCH + 2 * ((first / CT_W % CELL) / PATCH));
}

void ct_run(void)
{
    const char *vendor = (const char *)glGetString(GL_VENDOR);
    int which;
    is_dosgl = vendor && !strcmp(vendor, "DOS-GL");
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.05f, 0.05f, 0.1f, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glShadeModel(GL_SMOOTH);
    for (which = 0; which < 4; which++)
        frame(which, fill_modes, 6, which);
    for (which = 0; which < 4; which++)
        frame(4 + which, line_modes, 4, which);
}
