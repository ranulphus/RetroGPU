/* t46: perspective-correct texturing over a deep range. A floor from 1.2 to 12 units away (w 10:1) carrying bands
 * across the depth, four colours in turn, nearest filtered without levels: with the perspective right the bands
 * crowd towards the horizon as their depths do; interpolated with the wrong weight (affine, or w and 1/w confused)
 * they land far from their rows. Frame t46_0 against Mesa as any frame, and a check of the test's own: the first
 * band's far edge in the middle column, at the row the projection puts it (GL row 114.5, from the bottom), within
 * 3 rows. The earlier tests' depth ranges (t07, t13) are too short to show the fault, t37's floor runs only where
 * anisotropy is offered: the GeForce FX 5200's 1/w went unseen there (2026-12-02). */
#include "ct.h"

#define BAND_ROWS 16                    /* texels a band: four bands to t's unit */

static const unsigned char band_rgb[4][3] = { { 220, 40, 40 }, { 40, 200, 60 }, { 50, 70, 230 }, { 230, 210, 40 } };

static void bands(void)
{
    static unsigned char a[64 * 64 * 4];
    int x, y;
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++) {
            unsigned char *p = a + (y * 64 + x) * 4;
            const unsigned char *c = band_rgb[(y / BAND_ROWS) & 3];
            p[0] = c[0], p[1] = c[1], p[2] = c[2], p[3] = 255;
        }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, a);
}

/* The GL row (from the bottom) in the middle column where the first band (red) gives way to the second (green),
 * scanning up from the bottom; -1 when not found. */
static int first_edge(void)
{
    static unsigned char px[CT_H * 4];
    int y;
    glReadPixels(CT_W / 2, 0, 1, CT_H, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (y = 1; y < CT_H; y++) {
        const unsigned char *a = px + (y - 1) * 4, *b = px + y * 4;
        if (a[0] > 150 && a[1] < 110 && b[1] > 150 && b[0] < 110)
            return y;
    }
    return -1;
}

void ct_run(void)
{
    GLuint t;
    int edge;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -0.75, 0.75, 1, 50);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.1f, 0.1f, 0.2f, 1);
    glEnable(GL_TEXTURE_2D);
    glColor3f(1, 1, 1);
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    bands();
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);

    glClear(GL_COLOR_BUFFER_BIT);
    /* t from 0 at 1.2 to 2 at 12 (eight bands); the first band's far edge, t 0.25, at depth 2.55: the eye 1 above
       the floor puts it 1/2.55 below the centre, 240 - 320/2.55 = 114.5 in GL rows */
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex3f(-3, -1, -1.2f);
    glTexCoord2f(1, 0); glVertex3f(3, -1, -1.2f);
    glTexCoord2f(1, 2); glVertex3f(3, -1, -12);
    glTexCoord2f(0, 2); glVertex3f(-3, -1, -12);
    glEnd();
    edge = first_edge();
    ct_frame("t46_0");
    glDisable(GL_TEXTURE_2D);
    ct_check("persp-row", edge >= 112 && edge <= 117,
             "the first band's far edge at GL row %d in the middle column (perspective's: 114.5; affine's: 3)", edge);
}
