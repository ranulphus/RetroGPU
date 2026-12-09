/* t69: glGenerateMipmapEXT (D10b): levels made from level 0, then drawn minified (GL_LINEAR_MIPMAP_NEAREST, six quads
 * repeating the texture 1, 2, 4 .. 32 times, about a level further each).
 * 1. a 64x64 texture uploaded, its levels generated;
 * 2. a 128x128 texture drawn into through a framebuffer object (a few coloured triangles), then generated (on a card:
 *    the levels from the card's own level 0);
 * 3. a 45x27 texture generated (odd sizes: GL_ARB_texture_non_power_of_two): frame t69_1 (skipped without it);
 * Frames t69_0 (1 and 2) and t69_1. The test's own checks: GL_TEXTURE_MAX_LEVEL 2 stops it at level 2 (level 3 stays undefined); a cube
 * map's six faces get their levels (sizes read back). Skipped without GL_EXT_framebuffer_object. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdlib.h>

static unsigned char *pattern(int w, int h)
{
    unsigned char *p = (unsigned char *)malloc((size_t)w * h * 4);
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            unsigned char *d = p + ((size_t)y * w + x) * 4;
            d[0] = (unsigned char)((x * 7 + y * 3) & 255);
            d[1] = (unsigned char)(((x >> 2) + (y >> 2)) & 1 ? 230 : 30);
            d[2] = (unsigned char)(y * 255 / (h > 1 ? h - 1 : 1));
            d[3] = 255;
        }
    return p;
}

static void quad(float x, float y, float w, float h, float s1, float t1)
{
    glBegin(GL_TRIANGLES);
    glTexCoord2f(0, 0); glVertex2f(x, y);
    glTexCoord2f(s1, 0); glVertex2f(x + w, y);
    glTexCoord2f(s1, t1); glVertex2f(x + w, y + h);
    glTexCoord2f(0, 0); glVertex2f(x, y);
    glTexCoord2f(s1, t1); glVertex2f(x + w, y + h);
    glTexCoord2f(0, t1); glVertex2f(x, y + h);
    glEnd();
}

static void row(GLuint t, float y)
{
    int l;
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (l = 0; l < 6; l++)
        quad(20 + 100.0f * l, y, 64, 130, (float)(1 << l), (float)(1 << l));   /* (64 wide: lambda a whole level, no card at a rounding point) */
}

static void ortho(int w, int h)
{
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, 0, h, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

void ct_run(void)
{
    GLuint tex[5], fb;
    unsigned char *p;
    GLint v = -1;
    int f;
    if (!ct_has("GL_EXT_framebuffer_object")) {
        ct_log("CT-SKIP no GL_EXT_framebuffer_object");
        return;
    }
    glGenTextures(5, tex);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);

    glBindTexture(GL_TEXTURE_2D, tex[0]);       /* 1 */
    p = pattern(64, 64);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    free(p);
    glGenerateMipmapEXT(GL_TEXTURE_2D);

    glBindTexture(GL_TEXTURE_2D, tex[1]);       /* 2: drawn into, then generated */
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 128, 128, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glGenFramebuffersEXT(1, &fb);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, tex[1], 0);
    if (glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT) {
        ortho(128, 128);
        glClearColor(0.2f, 0.3f, 0.8f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glBegin(GL_TRIANGLES);
        glColor3f(1, 0.2f, 0.2f); glVertex2f(0, 0); glVertex2f(128, 20); glVertex2f(30, 128);
        glColor3f(0.2f, 1, 0.3f); glVertex2f(128, 128); glVertex2f(60, 40); glVertex2f(128, 0);
        glColor3f(1, 1, 0.2f); glVertex2f(10, 120); glVertex2f(50, 70); glVertex2f(90, 125);
        glEnd();
        glColor3f(1, 1, 1);
    } else
        ct_log("framebuffer not complete: panel 2 empty");
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    glBindTexture(GL_TEXTURE_2D, tex[1]);
    glGenerateMipmapEXT(GL_TEXTURE_2D);

    glBindTexture(GL_TEXTURE_2D, tex[3]);       /* the test's own: GL_TEXTURE_MAX_LEVEL */
    p = pattern(32, 32);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    free(p);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 2);
    glGenerateMipmapEXT(GL_TEXTURE_2D);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 2, GL_TEXTURE_WIDTH, &v);
    ct_check("maxlevel2", v == 8, "level 2 width %d", (int)v);
    v = -1;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 3, GL_TEXTURE_WIDTH, &v);
    ct_check("maxlevel3", v == 0, "level 3 width %d (not made)", (int)v);
    if (ct_has("GL_ARB_texture_cube_map")) {    /* the test's own: a cube map's faces */
        int ok = 1;
        glBindTexture(GL_TEXTURE_CUBE_MAP_ARB, tex[4]);
        p = pattern(16, 16);
        for (f = 0; f < 6; f++)
            glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB + f, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
        free(p);
        glGenerateMipmapEXT(GL_TEXTURE_CUBE_MAP_ARB);
        for (f = 0; f < 6; f++) {
            v = -1;
            glGetTexLevelParameteriv(GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB + f, 4, GL_TEXTURE_WIDTH, &v);
            ok &= v == 1;
        }
        ct_check("cube", ok, "every face's level 4 1x1");
    }

    ortho(CT_W, CT_H);
    glClearColor(0.12f, 0.12f, 0.12f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    row(tex[0], 330);
    row(tex[1], 175);
    glDisable(GL_TEXTURE_2D);
    ct_frame("t69_0");
    if (ct_has("GL_ARB_texture_non_power_of_two")) {   /* 3: a frame of its own */
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, tex[2]);
        p = pattern(45, 27);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 45, 27, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
        free(p);
        glGenerateMipmapEXT(GL_TEXTURE_2D);
        row(tex[2], 20);
        glDisable(GL_TEXTURE_2D);
        ct_frame("t69_1");
    } else
        ct_log("CT-SKIP-FRAME t69_1 no GL_ARB_texture_non_power_of_two");
}
