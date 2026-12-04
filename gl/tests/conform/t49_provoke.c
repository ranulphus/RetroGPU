/* t49: flat shading's provoking vertex for every primitive (D5, gl/docs/dx9.md): each vertex its own colour, so
 * the colour drawn says which vertex gave it. GL's rule: a polygon its first vertex; independent quads the fourth of
 * each, a quad strip the last of each quad (2i + 4); triangles, strips and fans the last of each triangle. Compared
 * with Mesa as any frame. */
#include "ct.h"
#include <math.h>

static const float pal[12][3] = {
    { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 1, 1, 0 }, { 1, 0, 1 }, { 0, 1, 1 },
    { 1, 0.5f, 0 }, { 0.5f, 0, 1 }, { 0, 0.5f, 0.25f }, { 0.75f, 0.75f, 0.75f }, { 0.5f, 0.25f, 0 }, { 1, 1, 1 } };

static void v(int i, float x, float y)
{
    glColor3fv(pal[i % 12]);
    glVertex2f(x, y);
}

void ct_run(void)
{
    int i;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glShadeModel(GL_FLAT);

    /* a pentagon (the first vertex's colour, red) */
    glBegin(GL_POLYGON);
    v(0, 100, 380), v(1, 180, 420), v(2, 160, 470), v(3, 60, 470), v(4, 40, 420);
    glEnd();
    /* two quads (each its fourth vertex's: yellow, then 0.5 0.25 0) */
    glBegin(GL_QUADS);
    v(0, 220, 380), v(1, 300, 380), v(2, 300, 460), v(3, 220, 460);
    v(4, 320, 380), v(5, 400, 380), v(6, 400, 460), v(10, 320, 460);
    glEnd();
    /* a quad strip of three (each its last vertex's: 3, 5, 7) */
    glBegin(GL_QUAD_STRIP);
    for (i = 0; i < 8; i++)
        v(i, 430.0f + (float)(i / 2) * 60.0f, (i & 1) ? 460.0f : 380.0f);
    glEnd();
    /* independent triangles (the third of each) */
    glBegin(GL_TRIANGLES);
    v(0, 40, 220), v(1, 140, 220), v(2, 90, 320);
    v(3, 160, 220), v(4, 260, 220), v(5, 210, 320);
    glEnd();
    /* a strip of four triangles (each its last vertex's) */
    glBegin(GL_TRIANGLE_STRIP);
    for (i = 0; i < 6; i++)
        v(i + 6, 290.0f + (float)(i / 2) * 70.0f, (i & 1) ? 320.0f : 220.0f);
    glEnd();
    /* a fan of four triangles (each its last vertex's) */
    glBegin(GL_TRIANGLE_FAN);
    v(11, 320, 100);
    for (i = 0; i < 5; i++) {
        const float a = 3.14159265f * (float)i / 4.0f;
        v(i + 1, 320.0f + 160.0f * cosf(a), 100.0f + 90.0f * sinf(a));
    }
    glEnd();
    ct_frame("t49_0");
}
