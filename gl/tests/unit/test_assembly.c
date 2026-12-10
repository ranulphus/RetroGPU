/* test_assembly.c - primitives cut into triangles with GL's winding and
 * provoking vertices, from arrays, indices and immediate mode. */
#include "unit.h"
#include "../../src/gl/gl_state.h"
#include "../../src/gl/gl_draw.h"
#include <string.h>

static int ntri, nline, npoint;
static float tris[64][4];                     /* x of a, b, c and of the provoking vertex */

static void on_tri(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *p)
{
    if (ntri < 64) { tris[ntri][0] = a->x; tris[ntri][1] = b->x; tris[ntri][2] = c->x; tris[ntri][3] = p->x; }
    ntri++;
}
static void on_line(const dgl_cvtx *a, const dgl_cvtx *b) { (void)a; (void)b; nline++; }
static void on_point(const dgl_cvtx *a) { (void)a; npoint++; }

static void reset(void) { ntri = nline = npoint = 0; }

/* As a back end's sink: a triangle with a non-finite vertex dropped (its clipper's), the others kept by their
 * vertices' numbers (in their colour's red: i / 255) */
static int got[32][3], ngot;
static void on_tri_nf(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *p)
{
    (void)p;
    if (dgl_nf4(&a->x) | dgl_nf4(&b->x) | dgl_nf4(&c->x) || ngot == 32)
        return;
    got[ngot][0] = (int)(a->r * 255 + 0.5f), got[ngot][1] = (int)(b->r * 255 + 0.5f);
    got[ngot][2] = (int)(c->r * 255 + 0.5f), ngot++;
}

/* Quads, quad strips and polygons with a NaN or an infinity at each vertex, in each component: the primitive with it
 * dropped whole (vertex.c's assembly for the vertices only some of its triangles have, the sink for the rest), the
 * others' triangles all there, in order */
static void nonfinite(void)
{
    static const unsigned bad[4] = { 0x7FC00000u, 0xFFFFFFFFu, 0x7F800000u, 0xFF800000u };
    static const GLenum modes[3] = { GL_QUADS, GL_QUAD_STRIP, GL_POLYGON };
    float pos[12][4];
    unsigned char col[12][4];
    int m, k, b, c, i, t, fails = 0, cases = 0;
    dgl_sink.triangle = on_tri_nf;
    glVertexPointer(4, GL_FLOAT, 0, pos);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, col);
    glEnableClientState(GL_COLOR_ARRAY);
    for (m = 0; m < 3; m++)
        for (k = 0; k < 12; k++)
            for (b = 0; b < 4; b++)
                for (c = 0; c < 4; c++) {
                    const int n = modes[m] == GL_QUADS ? 12 : modes[m] == GL_QUAD_STRIP ? 8 : 6;
                    int want[32][3], nwant = 0;
                    if (k >= n)
                        continue;
                    for (i = 0; i < n; i++) {
                        pos[i][0] = (float)(i % 3), pos[i][1] = (float)(i / 3), pos[i][2] = 0, pos[i][3] = 1;
                        col[i][0] = (unsigned char)i, col[i][1] = col[i][2] = 0, col[i][3] = 255;
                    }
                    memcpy(&pos[k][c], &bad[b], 4);
                    if (modes[m] == GL_QUADS) {
                        for (t = 0; t < n; t += 4)
                            if (k < t || k > t + 3) {
                                int a1[3] = { t, t + 1, t + 2 }, a2[3] = { t, t + 2, t + 3 };
                                memcpy(want[nwant++], a1, sizeof a1), memcpy(want[nwant++], a2, sizeof a2);
                            }
                    } else if (modes[m] == GL_QUAD_STRIP) {
                        for (t = 0; t + 3 < n; t += 2)
                            if (k < t || k > t + 3) {
                                int a1[3] = { t, t + 1, t + 3 }, a2[3] = { t, t + 3, t + 2 };
                                memcpy(want[nwant++], a1, sizeof a1), memcpy(want[nwant++], a2, sizeof a2);
                            }
                    }                                   /* (a polygon: none) */
                    ngot = 0;
                    glDrawArrays(modes[m], 0, n);
                    cases++;
                    if (ngot != nwant || memcmp(got, want, (size_t)nwant * sizeof want[0])) {
                        if (fails++ < 5)
                            fprintf(stderr, "  mode %04x, %08x in component %d of vertex %d: %d triangles, %d wanted\n",
                                    modes[m], bad[b], c, k, ngot, nwant);
                    }
                }
    CHECK(fails == 0);
    printf("assembly: %d quads, quad strips and polygons with a non-finite vertex, %d not dropped whole\n", cases,
           fails);
    /* Sizes: past 64 (finite too) 64, NaN refused */
    glPointSize(1e8f);
    CHECK(dgl_gl.point_size == 64.0f);
    glLineWidth(__builtin_inff());
    CHECK(dgl_gl.line_width == 64.0f);
    glPointSize(3.5f);
    glPointSize(__builtin_nanf(""));
    CHECK(glGetError() == GL_INVALID_VALUE && dgl_gl.point_size == 3.5f);
    glPointSize(1.0f);
    glLineWidth(1.0f);
    glDisableClientState(GL_COLOR_ARRAY);
    dgl_sink.triangle = on_tri;
}

void unit_run(void)
{
    /* Vertex i sits at x = i, so triangles are identified by their x values. */
    float pos[8][3];
    unsigned short idx[6] = { 0, 1, 2, 2, 1, 3 };
    int i;
    for (i = 0; i < 8; i++) { pos[i][0] = (float)i; pos[i][1] = 0; pos[i][2] = 0; }
    dgl_gl_reset();
    memset(&dgl_sink, 0, sizeof dgl_sink);
    dgl_sink.triangle = on_tri; dgl_sink.line = on_line; dgl_sink.point = on_point;
    glVertexPointer(3, GL_FLOAT, 0, pos);
    glEnableClientState(GL_VERTEX_ARRAY);

    reset(); glDrawArrays(GL_TRIANGLES, 0, 7);
    CHECK(ntri == 2);
    CHECK(tris[1][0] == 3 && tris[1][3] == 5);
    reset(); glDrawArrays(GL_TRIANGLE_STRIP, 0, 5);
    CHECK(ntri == 3);
    CHECK(tris[1][0] == 2 && tris[1][1] == 1 && tris[1][2] == 3);   /* odd: (i+1, i, i+2) */
    CHECK(tris[2][3] == 4);
    reset(); glDrawArrays(GL_TRIANGLE_FAN, 0, 5);
    CHECK(ntri == 3 && tris[2][0] == 0 && tris[2][2] == 4);
    reset(); glDrawArrays(GL_QUADS, 0, 8);
    CHECK(ntri == 4 && tris[1][3] == 3 && tris[3][3] == 7);
    reset(); glDrawArrays(GL_POLYGON, 0, 5);
    CHECK(ntri == 3 && tris[2][3] == 0);                           /* provoking = first */
    reset(); glDrawArrays(GL_LINE_LOOP, 0, 4);
    CHECK(nline == 4);
    reset(); glDrawArrays(GL_POINTS, 2, 3);
    CHECK(npoint == 3);
    reset(); glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, idx);
    CHECK(ntri == 2 && tris[1][0] == 2 && tris[1][2] == 3);
    /* Immediate mode gives the same triangles. */
    reset();
    glBegin(GL_QUADS);
    for (i = 0; i < 4; i++) glVertex3f((float)i, 0, 0);
    glEnd();
    CHECK(ntri == 2 && tris[0][0] == 0 && tris[1][2] == 3);
    /* Vertices sharing a cache slot (index mod 64): the sink gets copies, so
     * each is still the right vertex; elsewhere the slots themselves. */
    {
        static float far[200][3];
        static const unsigned short clash[6] = { 0, 64, 128, 1, 65, 2 };
        for (i = 0; i < 200; i++) { far[i][0] = (float)i; far[i][1] = 0; far[i][2] = 0; }
        glVertexPointer(3, GL_FLOAT, 0, far);
        reset(); glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, clash);
        CHECK(ntri == 2 && tris[0][0] == 0 && tris[0][1] == 64 && tris[0][2] == 128 && tris[0][3] == 128);
        CHECK(tris[1][0] == 1 && tris[1][1] == 65 && tris[1][2] == 2 && tris[1][3] == 2);
        reset(); glDrawArrays(GL_TRIANGLE_FAN, 0, 70);                /* (0, 64, 65) clashes */
        CHECK(ntri == 68 && tris[62][0] == 0 && tris[62][1] == 63 && tris[62][2] == 64);
        CHECK(tris[63][0] == 0 && tris[63][1] == 64 && tris[63][2] == 65 && tris[63][3] == 65);
        glVertexPointer(3, GL_FLOAT, 0, pos);
    }
    /* dgl_ub_f: each byte's quotient by 255, as the divide gives it. */
    for (i = 0; i < 256; i++) {
        volatile float num = (float)i, q = num / 255.0f;
        CHECK(memcmp((const void *)&q, &dgl_ub_f[i], sizeof q) == 0);
    }
    glColor4ub(0, 51, 128, 255);
    CHECK(dgl_gl.cur_color[0] == 0.0f && dgl_gl.cur_color[3] == 1.0f && dgl_gl.cur_color[1] == 0.2f);
    /* Errors. */
    glBegin(GL_TRIANGLES); glBegin(GL_TRIANGLES);
    CHECK(glGetError() == GL_INVALID_OPERATION);
    glEnd();
    glDrawArrays(0x77, 0, 3);
    CHECK(glGetError() == GL_INVALID_ENUM);
    glVertexPointer(5, GL_FLOAT, 0, pos);
    CHECK(glGetError() == GL_INVALID_VALUE);
    nonfinite();
}
