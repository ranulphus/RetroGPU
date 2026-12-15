/* t27: glCopyTexImage2D and glCopyTexSubImage2D. A scene is drawn, then
 * copied into textures three ways: the whole 640x480 frame into part of a
 * 1024x512 texture (as PrBoom-plus's GL screen wipe does), a 128x64
 * rectangle into a texture of its own, and a 16x16 corner into the middle
 * of an existing checkerboard. The frame is cleared and the copies drawn
 * back 1:1 or magnified (nearest filtering, so every pixel is one texel):
 * the whole frame shifted by (24, 16), the rectangle and the patched
 * checkerboard over it. A card whose GL_MAX_TEXTURE_SIZE is under 1024
 * (the SiS 6326's 512) can't have the 1024x512 texture (GL_INVALID_VALUE,
 * as GL says): the frame is copied into tiles that fit instead, each drawn
 * back 1:1 where its part of the frame goes, so the picture is the same. */
#include "ct_tex.h"
#include <stddef.h>

static void scene(void)
{
    glDisable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);                       /* a Gouraud background */
    glColor3f(0.1f, 0.2f, 0.6f); glVertex2f(0, 0);
    glColor3f(0.6f, 0.2f, 0.1f); glVertex2f(CT_W, 0);
    glColor3f(0.9f, 0.8f, 0.2f); glVertex2f(CT_W, CT_H);
    glColor3f(0.2f, 0.7f, 0.3f); glVertex2f(0, CT_H);
    glEnd();
    glBegin(GL_TRIANGLES);
    glColor3f(1, 1, 1); glVertex2f(60, 60); glVertex2f(260, 90); glVertex2f(150, 260);
    glColor3f(1, 0, 1); glVertex2f(400, 300); glVertex2f(600, 420); glVertex2f(380, 460);
    glEnd();
    glEnable(GL_TEXTURE_2D);
    glColor3f(1, 1, 1);
    ct_texture(64, 64, 8, 0, GL_NEAREST, GL_REPEAT);
    ct_quad2d(300, 100, 428, 228, 0, 0, 2, 2);
}

static GLuint nearest_texture(void)
{
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP);
    return t;
}

static int pot(int v) { int p = 1; while (p < v) p <<= 1; return p; }

#define MAX_TILES 80
static GLuint tile_tex[MAX_TILES];
static int tile_rect[MAX_TILES][4], ntiles;    /* x0, y0, w, h in the frame */

/* The frame into tiles of at most m x m (each in a texture of power-of-two sizes, defined without data) */
static void copy_tiles(int m)
{
    int x0, y0;
    for (y0 = 0; y0 < CT_H; y0 += m)
        for (x0 = 0; x0 < CT_W && ntiles < MAX_TILES; x0 += m) {
            const int w = CT_W - x0 < m ? CT_W - x0 : m, h = CT_H - y0 < m ? CT_H - y0 : m;
            tile_tex[ntiles] = nearest_texture();
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, pot(w), pot(h), 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
            glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, x0, y0, w, h);
            tile_rect[ntiles][0] = x0, tile_rect[ntiles][1] = y0, tile_rect[ntiles][2] = w, tile_rect[ntiles][3] = h;
            ntiles++;
        }
}

void ct_run(void)
{
    GLuint frame = 0, rect, patched;
    GLint max_size = 0;
    int i;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    scene();

    /* The frame into the corner of a 1024x512 texture defined without data (or tiles that fit, below 1024). */
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_size);
    if (max_size >= 1024) {
        frame = nearest_texture();
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 1024, 512, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, CT_W, CT_H);
    } else {
        ct_log("CT-NOTE GL_MAX_TEXTURE_SIZE %d: the frame copied in tiles of at most %d", (int)max_size,
               (int)(max_size >= 64 ? max_size : 64));
        copy_tiles(max_size >= 64 ? max_size : 64);
    }
    /* A rectangle across the white triangle's edge, as a texture of its own. */
    rect = nearest_texture();
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 100, 120, 128, 64, 0);
    /* The bottom-left 16x16 into the middle of a checkerboard. */
    patched = ct_texture(64, 64, 8, 0, GL_NEAREST, GL_CLAMP);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 24, 24, 0, 0, 16, 16);

    glClearColor(0.05f, 0.05f, 0.1f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    glColor3f(1, 1, 1);
    if (frame) {
        glBindTexture(GL_TEXTURE_2D, frame);
        ct_quad2d(24, 16, 24 + CT_W, 16 + CT_H, 0, 0, (float)CT_W / 1024, (float)CT_H / 512);
    }
    for (i = 0; i < ntiles; i++) {
        const int *r = tile_rect[i];
        glBindTexture(GL_TEXTURE_2D, tile_tex[i]);
        ct_quad2d(24 + r[0], 16 + r[1], 24 + r[0] + r[2], 16 + r[1] + r[3], 0, 0, (float)r[2] / pot(r[2]),
                  (float)r[3] / pot(r[3]));
    }
    glBindTexture(GL_TEXTURE_2D, rect);
    ct_quad2d(480, 380, 608, 444, 0, 0, 1, 1);
    glBindTexture(GL_TEXTURE_2D, patched);
    ct_quad2d(440, 40, 632, 232, 0, 0, 1, 1);     /* x3 */
    ct_frame("t27_0");
}
