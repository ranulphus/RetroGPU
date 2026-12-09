/* t63: triangles whose vertices are 256 apart in the arrays (the Matrox fast path's vertex cache has 256 slots, one
 * vertex each by index & 255; Pilot Islands found it, 2026-12-09: two of a triangle's vertices in one slot, the
 * triangle lost). A 17x17 grid of float positions and unsigned-byte colours, by glDrawElements with GL_UNSIGNED_SHORT:
 * left, the coarsest level of detail (stride 16: triangles (0,16,272) and (16,288,272), 16 and 272 in one slot);
 * middle, single triangles such as (3,259,4) in each position of the clash, and a GL_QUADS quad (1,257,258,2); right,
 * a non-indexed GL_TRIANGLE_FAN of 300 vertices (vertex 0 against 256 and on). No depth, texture or blend. Frame t63_0. */
#include "ct.h"
#include <math.h>

#define G 17

static GLfloat pos[G * G + 300][3];
static GLubyte col[G * G + 300][4];

static void grid(float x0, float y0, float step)
{
    int i, j;
    for (j = 0; j < G; j++)
        for (i = 0; i < G; i++) {
            const int k = j * G + i;
            pos[k][0] = x0 + step * (float)i;
            pos[k][1] = y0 + step * (float)j;
            pos[k][2] = 0;
            col[k][0] = (GLubyte)(40 + 13 * i);
            col[k][1] = (GLubyte)(40 + 13 * j);
            col[k][2] = (GLubyte)(200 - 6 * (i + j));
            col[k][3] = 255;
        }
}

void ct_run(void)
{
    static const GLushort coarse[] = { 0, 16, 272, 16, 288, 272 };
    static const GLushort single[] = { 3, 259, 4,  21, 5, 277,  6, 23, 262,  280, 264, 281 };
    static const GLushort quad[] = { 1, 257, 258, 2 };
    int k;
    glViewport(0, 0, CT_W, CT_H);
    glClearColor(0.1f, 0.1f, 0.1f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glShadeModel(GL_SMOOTH);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pos);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, col);

    grid(20, 120, 12);                          /* left: 192 x 192 */
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, coarse);

    grid(230, 120, 12);                         /* middle */
    glDrawElements(GL_TRIANGLES, 12, GL_UNSIGNED_SHORT, single);
    glDrawElements(GL_QUADS, 4, GL_UNSIGNED_SHORT, quad);

    for (k = 0; k < 300; k++) {                 /* right: a fan of 300 vertices round (530, 216), a 298-gon */
        GLfloat *p = pos[G * G + k];
        GLubyte *c = col[G * G + k];
        if (k == 0) {
            p[0] = 530; p[1] = 216;
        } else {
            const double a = 6.283185307179586 * (double)(k - 1) / 298.0;
            p[0] = (GLfloat)(530 + 90 * cos(a));
            p[1] = (GLfloat)(216 + 90 * sin(a));
        }
        p[2] = 0;
        c[0] = (GLubyte)(k < 256 ? 220 : 60);
        c[1] = (GLubyte)(k * 255 / 299);
        c[2] = (GLubyte)(k < 256 ? 60 : 220);
        c[3] = 255;
    }
    glDrawArrays(GL_TRIANGLE_FAN, G * G, 300);

    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    ct_frame("t63_0");
}
