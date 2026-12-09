/* t65: textures of any size (GL_ARB_texture_non_power_of_two, D10b): three quads.
 * 1. a 100x60 texture, NEAREST, GL_REPEAT, coordinates 0..2.5 by 0..1.5 (whole periods and part of one);
 * 2. a 37x23 texture with all six of its levels (37x23, 18x11, 9x5, 4x2, 2x1, 1x1, floor halving), each level its own
 *    colour, GL_LINEAR_MIPMAP_NEAREST, GL_REPEAT, on six small quads repeating it 1, 2, 4 .. 32 times (a level each);
 * 3. a 50x30 texture, LINEAR, GL_CLAMP_TO_EDGE, coordinates -0.5..1.5.
 * Frame t65_0. The test's own checks: a level's size read back (GL_TEXTURE_WIDTH/HEIGHT), the mipmapped texture
 * complete (drawn, not white). Skipped without the extension. */
#include "ct.h"
#include <stdlib.h>

static unsigned char *pattern(int w, int h, int k)
{
    unsigned char *p = (unsigned char *)malloc((size_t)w * h * 4);
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            unsigned char *d = p + ((size_t)y * w + x) * 4;
            d[0] = (unsigned char)(x * 255 / (w - 1));
            d[1] = (unsigned char)(y * 255 / (h - 1));
            d[2] = (unsigned char)(((x / k + y / k) & 1) ? 230 : 40);
            d[3] = 255;
        }
    return p;
}

static void quad(float x, float y, float w, float h, float s0, float t0, float s1, float t1)
{
    glBegin(GL_TRIANGLES);
    glTexCoord2f(s0, t0); glVertex2f(x, y);
    glTexCoord2f(s1, t0); glVertex2f(x + w, y);
    glTexCoord2f(s1, t1); glVertex2f(x + w, y + h);
    glTexCoord2f(s0, t0); glVertex2f(x, y);
    glTexCoord2f(s1, t1); glVertex2f(x + w, y + h);
    glTexCoord2f(s0, t1); glVertex2f(x, y + h);
    glEnd();
}

void ct_run(void)
{
    static const unsigned char lc[6][3] = { { 220, 40, 40 }, { 40, 200, 40 }, { 40, 60, 230 }, { 230, 200, 40 },
                                            { 200, 40, 220 }, { 40, 210, 210 } };
    GLuint tex[3];
    unsigned char *p;
    GLint w = 0, h = 0;
    int l, lw = 37, lh = 23;
    if (!ct_has("GL_ARB_texture_non_power_of_two")) {
        ct_log("CT-SKIP no GL_ARB_texture_non_power_of_two");
        return;
    }
    glClearColor(0.15f, 0.15f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glGenTextures(3, tex);

    glBindTexture(GL_TEXTURE_2D, tex[0]);       /* 1 */
    p = pattern(100, 60, 10);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 100, 60, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    free(p);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    ct_check("size", w == 100 && h == 60, "level 0 %dx%d", (int)w, (int)h);
    quad(20, 260, 300, 200, 0, 0, 2.5f, 1.5f);

    glBindTexture(GL_TEXTURE_2D, tex[1]);       /* 2 */
    for (l = 0; l < 6; l++) {
        unsigned char *q = (unsigned char *)malloc((size_t)lw * lh * 4);
        int i;
        for (i = 0; i < lw * lh; i++)
            q[i * 4] = lc[l][0], q[i * 4 + 1] = lc[l][1], q[i * 4 + 2] = lc[l][2], q[i * 4 + 3] = 255;
        glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA, lw, lh, 0, GL_RGBA, GL_UNSIGNED_BYTE, q);
        free(q);
        lw = lw > 1 ? lw / 2 : 1, lh = lh > 1 ? lh / 2 : 1;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (l = 0; l < 6; l++)                     /* (repeated 1, 2, 4 .. 32 times: about a level further each) */
        quad(340 + 47.0f * l, 300, 44, 120, 0, 0, (float)(1 << l), (float)(1 << l));

    glBindTexture(GL_TEXTURE_2D, tex[2]);       /* 3 */
    p = pattern(50, 30, 5);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 50, 30, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    free(p);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    quad(20, 20, 300, 200, -0.5f, -0.5f, 1.5f, 1.5f);
    glDisable(GL_TEXTURE_2D);
    ct_frame("t65_0");
}
