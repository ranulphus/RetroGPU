/* t77: two textures as Quake 3 draws its walls: a 128x128 lightmap on unit 1
 * (GL_REPLACE: the frame shows the lightmap alone, as Quake 3's r_lightmap 1
 * does) over a smaller surface texture on unit 0, where a draw has triangles
 * that cover no pixel row before the ones that do: above the window's top
 * edge, or a sliver between two rows' centres; in a list, in strips and a fan
 * (vertex arrays) and in immediate mode. They draw nothing; the triangles
 * after them sample the lightmap at its own size. 86Box's model of the G400's
 * WARPs took map 0's size for map 1's after such a triangle (Quake 3's walls
 * lit from the wrong part of their lightmaps, 2026-12-11; its local patch
 * 0141). With one unit (the G200) the lightmap alone, on unit 0. */
#include "ct_mtex.h"

static int two;

static GLuint lightmap(void)
{
    static unsigned char px[128 * 128 * 3];
    GLuint t;
    int x, y;
    for (y = 0; y < 128; y++)
        for (x = 0; x < 128; x++) {
            int d = (x - 80) * (x - 80) + (y - 40) * (y - 40);
            unsigned char *p = px + (y * 128 + x) * 3;
            p[0] = (unsigned char)(30 + x * 7 / 4);
            p[1] = (unsigned char)(30 + y * 7 / 4);
            p[2] = (unsigned char)(d < 900 ? 250 - d / 5 : 40);
        }
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 128, 128, 0, GL_RGB, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

/* Vertices: x, y (window, GL's y up), then each unit's s, t. */
typedef struct { float x, y, s0, t0, s1, t1; } vtx;

/* The two units bound (or the lightmap alone on unit 0) and the arrays set. */
static void units(GLuint t0, GLuint t1, const vtx *v)
{
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(2, GL_FLOAT, sizeof *v, &v->x);
    if (two) {
        glActiveTextureARB(GL_TEXTURE0_ARB);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, t0);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glClientActiveTextureARB(GL_TEXTURE0_ARB);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glTexCoordPointer(2, GL_FLOAT, sizeof *v, &v->s0);
        glActiveTextureARB(GL_TEXTURE1_ARB);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, t1);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
        glClientActiveTextureARB(GL_TEXTURE1_ARB);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glTexCoordPointer(2, GL_FLOAT, sizeof *v, &v->s1);
    } else {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, t1);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glTexCoordPointer(2, GL_FLOAT, sizeof *v, &v->s1);
    }
}

static void units_off(void)
{
    if (two) {
        glActiveTextureARB(GL_TEXTURE1_ARB);
        glDisable(GL_TEXTURE_2D);
        glClientActiveTextureARB(GL_TEXTURE1_ARB);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glActiveTextureARB(GL_TEXTURE0_ARB);
        glClientActiveTextureARB(GL_TEXTURE0_ARB);
    }
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisable(GL_TEXTURE_2D);
    glDisableClientState(GL_VERTEX_ARRAY);
}

/* A quad as two triangles: corners (x0, y0)-(x1, y1), unit 1 over [a, b] of the lightmap, unit 0 repeating. */
static vtx *quad(vtx *v, float x0, float y0, float x1, float y1, float a, float b)
{
    const vtx c[4] = { { x0, y0, 0, 0, a, a }, { x1, y0, 3, 0, b, a }, { x1, y1, 3, 3, b, b }, { x0, y1, 0, 3, a, b } };
    v[0] = c[0]; v[1] = c[1]; v[2] = c[2];
    v[3] = c[0]; v[4] = c[2]; v[5] = c[3];
    return v + 6;
}

/* Triangles that cover no row: above the top edge (window y over 480), and a sliver whose rows' centres (y + 0.5)
 * all lie outside it (window y 279.05 to 279.45). */
static vtx *rowless(vtx *v, int sliver, float x)
{
    if (sliver) {
        const vtx s[3] = { { x, 279.05f, 0, 0, 0.1f, 0.1f }, { x + 260, 279.2f, 2, 0, 0.9f, 0.2f },
                           { x + 120, 279.45f, 1, 1, 0.5f, 0.9f } };
        v[0] = s[0]; v[1] = s[1]; v[2] = s[2];
    } else {
        const vtx s[3] = { { x, 486, 0, 0, 0.1f, 0.1f }, { x + 200, 490, 2, 0, 0.9f, 0.2f },
                           { x + 90, 503, 1, 1, 0.5f, 0.9f } };
        v[0] = s[0]; v[1] = s[1]; v[2] = s[2];
    }
    return v + 3;
}

/* Frame 1: one glDrawArrays of a list: a triangle above the top, two quads, a sliver, two quads. */
static void frame_list(GLuint t0, GLuint t1)
{
    static vtx v[64];
    vtx *p = v;
    p = rowless(p, 0, 60);
    p = quad(p, 20, 250, 300, 460, 0.0f, 1.0f);
    p = quad(p, 20, 20, 300, 230, 0.25f, 0.75f);
    p = rowless(p, 1, 330);
    p = quad(p, 330, 290, 620, 460, 0.05f, 0.55f);
    p = quad(p, 330, 20, 620, 270, 0.4f, 0.95f);
    units(t0, t1, v);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(p - v));
    units_off();
}

/* A strip of quads down a column at the window heights y[0..n-1] (the first two above the window's top edge: the
 * strip's first two triangles cover no row), unit 1 over [a, b] across and down. */
static int strip(vtx *v, float x0, float x1, const float *y, int n, float a, float b)
{
    int i, k = 0;
    for (i = 0; i < n; i++) {
        float f = (float)i / (float)(n - 1), t = a + (b - a) * f;
        const vtx l = { x0, y[i], 0, 2 * f, a, t }, r = { x1, y[i], 2, 2 * f, b, t };
        v[k++] = l;
        v[k++] = r;
    }
    return k;
}

/* Frame 2: two strips that start above the top edge, a fan whose first triangle is above it too, and immediate
 * mode (a list with a sliver first), over a 64x32 texture on unit 0. */
static void frame_seq(GLuint t0, GLuint t1)
{
    static vtx v[64];
    static const float ya[6] = { 497, 486, 420, 340, 260, 180 }, yb[7] = { 492, 484, 400, 300, 200, 110, 40 };
    /* the fan: its centre and first two rim vertices above the top edge */
    static const vtx f[6] = { { 520, 497, 1, 1, 0.5f, 0.05f }, { 420, 488, 0, 0, 0.0f, 0.1f },
                              { 460, 484, 0, 0, 0.2f, 0.15f }, { 430, 300, 0, 2, 0.1f, 0.9f },
                              { 600, 300, 2, 2, 0.9f, 0.95f }, { 615, 489, 2, 0, 1.0f, 0.1f } };
    static const float imm[9][6] = {
        { 420, 279.05f, 0, 0, 0.1f, 0.1f }, { 600, 279.2f, 2, 0, 0.9f, 0.2f }, { 500, 279.45f, 1, 1, 0.5f, 0.9f },
        { 420, 20, 0, 0, 0.1f, 0.1f }, { 620, 20, 2, 0, 0.9f, 0.1f }, { 620, 200, 2, 2, 0.9f, 0.9f },
        { 420, 20, 0, 0, 0.1f, 0.1f }, { 620, 200, 2, 2, 0.9f, 0.9f }, { 420, 200, 0, 2, 0.1f, 0.9f } };
    int n, i;
    n = strip(v, 20, 190, ya, 6, 0.0f, 1.0f);
    units(t0, t1, v);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, n);
    units_off();
    n = strip(v, 210, 390, yb, 7, 0.2f, 0.7f);
    units(t0, t1, v);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, n);
    units_off();
    units(t0, t1, f);
    glDrawArrays(GL_TRIANGLE_FAN, 0, 6);
    units_off();
    /* immediate mode: the sliver, then a quad as two triangles */
    if (two) {
        glActiveTextureARB(GL_TEXTURE0_ARB);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, t0);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glActiveTextureARB(GL_TEXTURE1_ARB);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, t1);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    } else {
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, t1);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    }
    glBegin(GL_TRIANGLES);
    for (i = 0; i < 9; i++) {
        if (two) {
            glMultiTexCoord2fARB(GL_TEXTURE0_ARB, imm[i][2], imm[i][3]);
            glMultiTexCoord2fARB(GL_TEXTURE1_ARB, imm[i][4], imm[i][5]);
        } else
            glTexCoord2f(imm[i][4], imm[i][5]);
        glVertex2f(imm[i][0], imm[i][1]);
    }
    glEnd();
    if (two) {
        glDisable(GL_TEXTURE_2D);
        glActiveTextureARB(GL_TEXTURE0_ARB);
    }
    glDisable(GL_TEXTURE_2D);
}

void ct_run(void)
{
    GLuint small, wide, light;
    two = ct_units() >= 2;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glColor3f(1, 1, 1);
    small = ct_texture(32, 32, 4, 0, GL_LINEAR, GL_REPEAT);
    wide = ct_texture(64, 32, 8, 0, GL_LINEAR, GL_REPEAT);
    light = lightmap();
    glClearColor(0.1f, 0.1f, 0.12f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    frame_list(small, light);
    ct_frame("t77_list");
    glClear(GL_COLOR_BUFFER_BIT);
    frame_seq(wide, light);
    ct_frame("t77_seq");
    ct_log("units=%d", two ? 2 : 1);
}
