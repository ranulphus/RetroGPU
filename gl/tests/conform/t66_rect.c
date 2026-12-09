/* t66: rectangle textures (GL_ARB_texture_rectangle, D10b): coordinates in texels, edges clamped, no mipmaps.
 * 1. a 64x48 rectangle texture, LINEAR, GL_CLAMP_TO_EDGE, the fixed function (GL_TEXTURE_RECTANGLE_ARB enabled, over
 *    GL_TEXTURE_2D on the same unit), coordinates 0..64 by 0..48;
 * 2. a 70x30 one, NEAREST, GL_CLAMP_TO_EDGE, coordinates -10..80 by -5..35 (the edges stretched);
 * 3. the 64x48 one by a fragment program's TEX ... RECT;
 * 4. the 70x30 one by TXP ... RECT, q 2 (coordinates doubled).
 * Frame t66_0. The test's own checks: GL_REPEAT and a mipmap filter refused (GL_INVALID_ENUM), a level other than 0
 * refused (GL_INVALID_VALUE), the binding and GL_MAX_RECTANGLE_TEXTURE_SIZE_ARB read back. Skipped without the
 * extension (3 and 4 without GL_ARB_fragment_program). */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *pattern(int w, int h, int k)
{
    unsigned char *p = (unsigned char *)malloc((size_t)w * h * 4);
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            unsigned char *d = p + ((size_t)y * w + x) * 4;
            d[0] = (unsigned char)(x * 255 / (w - 1));
            d[1] = (unsigned char)(((x / k + y / k) & 1) ? 220 : 50);
            d[2] = (unsigned char)(y * 255 / (h - 1));
            d[3] = 255;
        }
    return p;
}

static void quad(float x, float y, float w, float h, float s0, float t0, float s1, float t1, float q)
{
    glBegin(GL_TRIANGLES);
    glTexCoord4f(s0 * q, t0 * q, 0, q); glVertex2f(x, y);
    glTexCoord4f(s1 * q, t0 * q, 0, q); glVertex2f(x + w, y);
    glTexCoord4f(s1 * q, t1 * q, 0, q); glVertex2f(x + w, y + h);
    glTexCoord4f(s0 * q, t0 * q, 0, q); glVertex2f(x, y);
    glTexCoord4f(s1 * q, t1 * q, 0, q); glVertex2f(x + w, y + h);
    glTexCoord4f(s0 * q, t1 * q, 0, q); glVertex2f(x, y + h);
    glEnd();
}

static GLuint fprog(const char *s)
{
    GLuint p;
    glGenProgramsARB(1, &p);
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p);
    glProgramStringARB(GL_FRAGMENT_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(s), s);
    if (glGetError() != GL_NO_ERROR)
        ct_log("program error: %s", (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
    return p;
}

void ct_run(void)
{
    GLuint tex[3], fp1, fp2;
    unsigned char *p;
    GLint v = 0;
    GLenum e;
    if (!ct_has("GL_ARB_texture_rectangle")) {
        ct_log("CT-SKIP no GL_ARB_texture_rectangle");
        return;
    }
    glClearColor(0.15f, 0.15f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glGenTextures(3, tex);

    glBindTexture(GL_TEXTURE_2D, tex[2]);       /* (a 2D texture on the unit too: the rectangle one is above it) */
    p = pattern(8, 8, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 8, 8, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    free(p);
    glEnable(GL_TEXTURE_2D);

    glBindTexture(GL_TEXTURE_RECTANGLE_ARB, tex[0]);
    p = pattern(64, 48, 8);
    glTexImage2D(GL_TEXTURE_RECTANGLE_ARB, 0, GL_RGBA, 64, 48, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    free(p);
    glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_WRAP_S, GL_REPEAT);
    e = glGetError();
    ct_check("repeat", e == GL_INVALID_ENUM, "GL_REPEAT on a rectangle texture: %04x", (unsigned)e);
    glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    e = glGetError();
    ct_check("mipmap", e == GL_INVALID_ENUM, "a mipmap filter on a rectangle texture: %04x", (unsigned)e);
    glTexImage2D(GL_TEXTURE_RECTANGLE_ARB, 1, GL_RGBA, 32, 24, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    e = glGetError();
    ct_check("level1", e == GL_INVALID_VALUE, "level 1 of a rectangle texture: %04x", (unsigned)e);
    glGetIntegerv(GL_TEXTURE_BINDING_RECTANGLE_ARB, &v);
    ct_check("binding", v == (GLint)tex[0], "binding %d", (int)v);
    glGetIntegerv(GL_MAX_RECTANGLE_TEXTURE_SIZE_ARB, &v);
    ct_check("max", v >= 64, "GL_MAX_RECTANGLE_TEXTURE_SIZE_ARB %d", (int)v);

    glEnable(GL_TEXTURE_RECTANGLE_ARB);
    quad(20, 260, 280, 200, 0, 0, 64, 48, 1);   /* 1 */

    glBindTexture(GL_TEXTURE_RECTANGLE_ARB, tex[1]);
    p = pattern(70, 30, 5);
    glTexImage2D(GL_TEXTURE_RECTANGLE_ARB, 0, GL_RGBA, 70, 30, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    free(p);
    glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_RECTANGLE_ARB, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    quad(340, 260, 280, 200, -10, -5, 80, 35, 1);   /* 2 */
    glDisable(GL_TEXTURE_RECTANGLE_ARB);
    glDisable(GL_TEXTURE_2D);

    if (ct_has("GL_ARB_fragment_program")) {
        fp1 = fprog("!!ARBfp1.0\nTEX result.color, fragment.texcoord[0], texture[0], RECT;\nEND\n");
        fp2 = fprog("!!ARBfp1.0\nTXP result.color, fragment.texcoord[0], texture[0], RECT;\nEND\n");
        glEnable(GL_FRAGMENT_PROGRAM_ARB);
        glBindTexture(GL_TEXTURE_RECTANGLE_ARB, tex[0]);
        glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, fp1);
        quad(20, 20, 280, 200, 0, 0, 64, 48, 1);    /* 3 */
        glBindTexture(GL_TEXTURE_RECTANGLE_ARB, tex[1]);
        glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, fp2);
        quad(340, 20, 280, 200, 0, 0, 70, 30, 2);   /* 4 */
        glDisable(GL_FRAGMENT_PROGRAM_ARB);
    }
    ct_frame("t66_0");
}
