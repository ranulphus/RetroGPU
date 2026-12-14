/* t85: glTexCoord4's q divided at each pixel, as NFSIISE (NFS II SE's Glide on OpenGL) draws: pre-transformed
 * vertices under a glOrtho (w 1), each with glTexCoord4f(s/w, t/w, 0, 1/w), so q carries the perspective. GL
 * interpolates s, t and q linearly here and takes s/q, t/q at each pixel: the texture is perspective-correct. Divided
 * at the vertices (DOS-GL before, every renderer) it is affine: the checker bends along the triangles' edges.
 * Floors in perspective, a 2x2 grid of cells (eight triangles), a checker in GL_LINEAR, colours varying (they stay
 * linear on the screen: w is 1).
 * t85_0, one unit:
 *   1. NFSIISE's way exactly (immediate mode, glColor4f, glTexCoord4f, glVertex3f(x, y, 1/w), depth GL_LEQUAL);
 *   2. glMultiTexCoord4fARB on unit 0, through a texture matrix (scaled and moved: q passes through it);
 *   3. glDrawElements from arrays of four coordinates (floats);
 *   4. glDrawArrays from arrays of four coordinates (doubles, a stride);
 *   5. glArrayElement from the same arrays as 3;
 *   6. a display list of 1's floor, compiled then played (its coordinates as given then).
 * t85_1, two units (a stripe texture on unit 1, GL_MODULATE; two passes, blended, where the renderer has one unit):
 *   1. both units' coordinates with the same q (NFSIISE's own case, were it to use two);
 *   2. unit 0 with q, unit 1 plain 2D coordinates linear on the screen (q 1): GL interpolates unit 1 linearly and
 *      unit 0 in perspective. Cards whose units share one 1/w (docs/dx9.md, texq) take unit 0's q for both: the
 *      manifest leaves this panel out on them.
 *   3. q on unit 1 alone (unit 0 plain 2D coordinates linear on the screen).
 * The test's own checks: no GL errors; GL_CURRENT_TEXTURE_COORDS as given (q too). */
#define GL_GLEXT_PROTOTYPES 1
#include "ct_mtex.h"
#include <GL/glext.h>
#include <math.h>
#include <string.h>

/* A floor in perspective inside a panel: eye-space x in [-1, 1], y = -1, z from -1.25 to -5; the screen position of
 * its vertex (i, j) (a 3x3 grid), its 1/w, its texture coordinates (s, t) and colour. */
typedef struct { float x, y, oow, s, t, c[3]; } fvtx;

static void floor_grid(float px, float py, float pw, float ph, fvtx v[9])
{
    const float zn = 1.25f, zf = 5.0f, ny = 1.0f / zn, fy = 1.0f / zf;
    int i, j;
    for (j = 0; j < 3; j++)
        for (i = 0; i < 3; i++) {
            const float u = i * 0.5f, k = j * 0.5f;
            const float x = -1.0f + 2.0f * u, w = zn + (zf - zn) * k, nx = x / w, ndy = 1.0f / w;
            fvtx *o = &v[j * 3 + i];
            o->x = px + pw * 0.5f + nx * pw * 0.5f / ny * 0.98f;
            o->y = py + 4.0f + (ph - 8.0f) * (ndy - fy) / (ny - fy);   /* (near at the bottom: rows go down) */
            o->oow = 1.0f / w;
            o->s = 2.0f * u;
            o->t = 4.0f * k;
            o->c[0] = 1.0f - 0.45f * u, o->c[1] = 0.55f + 0.45f * k, o->c[2] = 0.7f + 0.3f * u * k;
        }
}

/* The grid's eight triangles as indices (two a cell, the cells' diagonals alternating) */
static const GLushort tri_idx[24] = { 0, 1, 4, 0, 4, 3, 1, 2, 4, 2, 5, 4, 3, 4, 6, 4, 7, 6, 4, 5, 8, 4, 8, 7 };

static void floor_imm(const fvtx *v, int multi)
{
    int k;
    glBegin(GL_TRIANGLES);
    for (k = 0; k < 24; k++) {
        const fvtx *p = &v[tri_idx[k]];
        glColor4f(p->c[0], p->c[1], p->c[2], 1.0f);
        if (multi)
            glMultiTexCoord4fARB(GL_TEXTURE0_ARB, p->s * p->oow, p->t * p->oow, 0.0f, p->oow);
        else
            glTexCoord4f(p->s * p->oow, p->t * p->oow, 0.0f, p->oow);
        glVertex3f(p->x, p->y, p->oow);
    }
    glEnd();
}

/* The arrays: positions (x, y, 1/w), colours, coordinates (s/w, t/w, 0, 1/w) in floats and in doubles (a stride) */
static GLfloat a_pos[9][3], a_col[9][4], a_tc[9][4];
static GLdouble a_tcd[9][6];

static void floor_arrays(const fvtx *v)
{
    int k;
    for (k = 0; k < 9; k++) {
        a_pos[k][0] = v[k].x, a_pos[k][1] = v[k].y, a_pos[k][2] = v[k].oow;
        a_col[k][0] = v[k].c[0], a_col[k][1] = v[k].c[1], a_col[k][2] = v[k].c[2], a_col[k][3] = 1.0f;
        a_tc[k][0] = v[k].s * v[k].oow, a_tc[k][1] = v[k].t * v[k].oow, a_tc[k][2] = 0.0f, a_tc[k][3] = v[k].oow;
        a_tcd[k][0] = a_tc[k][0], a_tcd[k][1] = a_tc[k][1], a_tcd[k][2] = 0.0, a_tcd[k][3] = a_tc[k][3];
        a_tcd[k][4] = a_tcd[k][5] = -7.0;               /* (the stride's padding) */
    }
    glVertexPointer(3, GL_FLOAT, 0, a_pos);
    glColorPointer(4, GL_FLOAT, 0, a_col);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
}

static void arrays_off(void)
{
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
}

/* A stripe texture for unit 1: bands across t, a ramp across s */
static GLuint stripes(void)
{
    static unsigned char p[32 * 32 * 4];
    GLuint t;
    int x, y;
    for (y = 0; y < 32; y++)
        for (x = 0; x < 32; x++) {
            unsigned char *d = p + (y * 32 + x) * 4;
            const int on = (y / 4) & 1;
            d[0] = (unsigned char)(on ? 255 : 120);
            d[1] = (unsigned char)(on ? 255 : 160 + x * 3);
            d[2] = (unsigned char)(on ? 200 + x : 255);
            d[3] = 255;
        }
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    return t;
}

/* t85_1's floors. mode 0: both units q = 1/w; 1: unit 0 q, unit 1 plain on the screen; 2: unit 0 plain, unit 1 q.
 * pass: -1 both units in one; 0 or 1 that unit alone (a renderer with one unit: two passes). */
static void floor_two(const fvtx *v, float px, float py, float pw, float ph, int mode, int pass)
{
    int k;
    glBegin(GL_TRIANGLES);
    for (k = 0; k < 24; k++) {
        const fvtx *p = &v[tri_idx[k]];
        const float ls = (p->x - px) / pw * 1.5f, lt = (p->y - py) / ph * 3.0f;   /* (linear on the screen) */
        float c0[4], c1[4];
        c0[0] = p->s * p->oow, c0[1] = p->t * p->oow, c0[2] = 0.0f, c0[3] = p->oow;
        c1[0] = 0.5f * p->s * p->oow, c1[1] = 2.0f * p->t * p->oow, c1[2] = 0.0f, c1[3] = p->oow;
        if (mode == 1)
            c1[0] = ls, c1[1] = lt, c1[3] = 1.0f;
        if (mode == 2)
            c0[0] = ls, c0[1] = lt, c0[3] = 1.0f;
        glColor4f(p->c[0], p->c[1], p->c[2], 1.0f);
        if (pass < 0) {
            glMultiTexCoord4fvARB(GL_TEXTURE0_ARB, c0);
            glMultiTexCoord4fvARB(GL_TEXTURE1_ARB, c1);
        } else
            glTexCoord4fv(pass ? c1 : c0);
        glVertex3f(p->x, p->y, p->oow);
    }
    glEnd();
}

void ct_run(void)
{
    static const float panel[6][2] = { { 8, 8 }, { 220, 8 }, { 432, 8 }, { 8, 248 }, { 220, 248 }, { 432, 248 } };
    const float pw = 200, ph = 224;
    fvtx v[9];
    GLuint checker, stripe, list;
    GLfloat cur[4];
    GLenum e;
    int p, units = ct_units();

    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glOrtho(0, CT_W, CT_H, 0, -1.0f, 0.0f);         /* (NFSIISE's: rows down, z = 1/w from -1 to 0) */
    glViewport(0, 0, CT_W, CT_H);
    glClearColor(0.12f, 0.12f, 0.18f, 1);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    checker = ct_texture(64, 64, 8, 0, GL_LINEAR, GL_REPEAT);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);

    /* ---- t85_0 ---- */
    /* 1. NFSIISE's way */
    floor_grid(panel[0][0], panel[0][1], pw, ph, v);
    floor_imm(v, 0);
    glGetFloatv(GL_CURRENT_TEXTURE_COORDS, cur);
    ct_check("current", cur[0] == v[7].s * v[7].oow && cur[1] == v[7].t * v[7].oow && cur[2] == 0.0f &&
                        cur[3] == v[7].oow, "%g %g %g %g", cur[0], cur[1], cur[2], cur[3]);
    /* 6. (compiled now, from 1's floor moved to its panel) */
    floor_grid(panel[5][0], panel[5][1], pw, ph, v);
    list = glGenLists(1);
    glNewList(list, GL_COMPILE);
    floor_imm(v, 0);
    glEndList();

    /* 2. glMultiTexCoord4fARB through a texture matrix */
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glTranslatef(0.25f, 0.125f, 0.0f);
    glScalef(1.5f, 0.75f, 1.0f);
    glMatrixMode(GL_MODELVIEW);
    floor_grid(panel[1][0], panel[1][1], pw, ph, v);
    floor_imm(v, 1);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);

    /* 3. glDrawElements, four floats a coordinate */
    floor_grid(panel[2][0], panel[2][1], pw, ph, v);
    floor_arrays(v);
    glTexCoordPointer(4, GL_FLOAT, 0, a_tc);
    glDrawElements(GL_TRIANGLES, 24, GL_UNSIGNED_SHORT, tri_idx);
    arrays_off();

    /* 4. glDrawArrays, four doubles a coordinate with a stride (the vertices in triangle order) */
    {
        static GLfloat pos[24][3], col[24][4];
        static GLdouble tcd[24][6];
        int k;
        floor_grid(panel[3][0], panel[3][1], pw, ph, v);
        floor_arrays(v);
        for (k = 0; k < 24; k++) {
            memcpy(pos[k], a_pos[tri_idx[k]], sizeof pos[k]);
            memcpy(col[k], a_col[tri_idx[k]], sizeof col[k]);
            memcpy(tcd[k], a_tcd[tri_idx[k]], sizeof tcd[k]);
        }
        glVertexPointer(3, GL_FLOAT, 0, pos);
        glColorPointer(4, GL_FLOAT, 0, col);
        glTexCoordPointer(4, GL_DOUBLE, 6 * sizeof(GLdouble), tcd);
        glDrawArrays(GL_TRIANGLES, 0, 24);
        arrays_off();
    }

    /* 5. glArrayElement */
    floor_grid(panel[4][0], panel[4][1], pw, ph, v);
    floor_arrays(v);
    glTexCoordPointer(4, GL_FLOAT, 0, a_tc);
    glBegin(GL_TRIANGLES);
    for (p = 0; p < 24; p++)
        glArrayElement(tri_idx[p]);
    glEnd();
    arrays_off();

    /* 6. the list, played after the current coordinates changed */
    glTexCoord4f(0.3f, 0.6f, 0.0f, 2.0f);
    glCallList(list);
    glTexCoord2f(0, 0);
    ct_frame("t85_0");

    /* ---- t85_1 ---- */
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    stripe = stripes();
    for (p = 0; p < 3; p++) {
        const float px = panel[p][0], py = panel[p][1] + 120;
        floor_grid(px, py, pw, ph, v);
        if (units >= 2) {
            glActiveTextureARB(GL_TEXTURE0_ARB);
            glBindTexture(GL_TEXTURE_2D, checker);
            glEnable(GL_TEXTURE_2D);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
            glActiveTextureARB(GL_TEXTURE1_ARB);
            glBindTexture(GL_TEXTURE_2D, stripe);
            glEnable(GL_TEXTURE_2D);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
            floor_two(v, px, py, pw, ph, p, -1);
            glDisable(GL_TEXTURE_2D);
            glActiveTextureARB(GL_TEXTURE0_ARB);
        } else {
            /* (one unit: the floor with unit 0's texture, then unit 1's multiplied in where the depth is equal) */
            glBindTexture(GL_TEXTURE_2D, checker);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
            floor_two(v, px, py, pw, ph, p, 0);
            glBindTexture(GL_TEXTURE_2D, stripe);
            ct_second_pass(GL_MODULATE);
            glDepthMask(GL_FALSE);
            floor_two(v, px, py, pw, ph, p, 1);
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        }
    }
    ct_frame("t85_1");
    e = glGetError();
    ct_check("errors", e == GL_NO_ERROR, "0x%x", (unsigned)e);
    ct_log("units %d", units);
}
