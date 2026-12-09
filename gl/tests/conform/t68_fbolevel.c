/* t68: mip levels other than 0 as framebuffer attachments (D10b). A 64x64 texture's levels uploaded (each its own
 * colour), then levels 1 and 2 drawn into through a framebuffer object (a pattern of triangles each, over a clear),
 * level 3 cleared only; then the texture drawn minified (GL_NEAREST_MIPMAP_NEAREST, six quads repeating it 1, 2, 4 ..
 * 32 times, a level further each) beside level 1 and 2 shown magnified (GL_TEXTURE_BASE_LEVEL is GL 1.2: instead
 * the levels read back with glGetTexImage and uploaded into a texture of their own).
 * Frame t68_0. The test's own checks: each attachment complete, a texel of level 1 and of level 3 read back.
 * Skipped without GL_EXT_framebuffer_object. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdlib.h>

static const unsigned char lc[7][3] = { { 200, 40, 40 }, { 40, 180, 40 }, { 40, 60, 210 }, { 210, 190, 40 },
                                        { 190, 40, 200 }, { 40, 200, 200 }, { 230, 230, 230 } };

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

static void ortho(int w, int h)
{
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, 0, h, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

/* Level l of the bound texture drawn into: a clear and, unless only, triangles */
static int draw_level(GLuint fb, GLuint t, int l, int tris)
{
    const int s = 64 >> l;
    int ok;
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, t, l);
    ok = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT;
    if (ok) {
        ortho(s, s);
        glClearColor(l * 0.3f, 0.2f, 1.0f - l * 0.3f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        if (tris) {
            glBegin(GL_TRIANGLES);
            glColor3f(1, 1, 0.2f); glVertex2f(0, 0); glVertex2f((float)s, 0); glVertex2f(s * 0.5f, (float)s);
            glColor3f(0.1f, 0.9f, 0.4f); glVertex2f(0, (float)s); glVertex2f(s * 0.3f, s * 0.2f); glVertex2f(s * 0.7f, (float)s);
            glEnd();
            glColor3f(1, 1, 1);
        }
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    return ok;
}

void ct_run(void)
{
    GLuint tex[3], fb;
    unsigned char *p = (unsigned char *)malloc(64 * 64 * 4), *q;
    int l, i, ok1, ok2, ok3;
    if (!ct_has("GL_EXT_framebuffer_object")) {
        ct_log("CT-SKIP no GL_EXT_framebuffer_object");
        free(p);
        return;
    }
    glGenTextures(3, tex);
    glGenFramebuffersEXT(1, &fb);
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    for (l = 0; l < 7; l++) {
        const int s = 64 >> l;
        for (i = 0; i < s * s; i++)
            p[i * 4] = lc[l][0], p[i * 4 + 1] = lc[l][1], p[i * 4 + 2] = lc[l][2], p[i * 4 + 3] = 255;
        glTexImage2D(GL_TEXTURE_2D, l, GL_RGBA, s, s, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    ok1 = draw_level(fb, tex[0], 1, 1);
    ok2 = draw_level(fb, tex[0], 2, 1);
    ok3 = draw_level(fb, tex[0], 3, 0);
    ct_check("complete", ok1 && ok2 && ok3, "levels 1, 2, 3 complete: %d %d %d", ok1, ok2, ok3);

    glBindTexture(GL_TEXTURE_2D, tex[0]);       /* level 1 and level 3 read back */
    glGetTexImage(GL_TEXTURE_2D, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    q = (unsigned char *)malloc(8 * 8 * 4);
    glGetTexImage(GL_TEXTURE_2D, 3, GL_RGBA, GL_UNSIGNED_BYTE, q);
    ct_check("level3", q[0] > 220 && q[1] > 40 && q[1] < 60 && q[2] > 15 && q[2] < 40, "level 3 texel %d %d %d", q[0], q[1], q[2]);
    glBindTexture(GL_TEXTURE_2D, tex[1]);       /* (level 1 on a texture of its own, shown magnified) */
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glGetTexImage(GL_TEXTURE_2D, 2, GL_RGBA, GL_UNSIGNED_BYTE, p);
    glBindTexture(GL_TEXTURE_2D, tex[2]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    free(q);
    free(p);

    ortho(CT_W, CT_H);
    glClearColor(0.12f, 0.12f, 0.12f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    for (l = 0; l < 6; l++)
        quad(20 + 100.0f * l, 300, 64, 160, (float)(1 << l), (float)(1 << l));   /* (64 wide: lambda a whole level) */
    glBindTexture(GL_TEXTURE_2D, tex[1]);
    quad(20, 20, 256, 256, 1, 1);
    glBindTexture(GL_TEXTURE_2D, tex[2]);
    quad(340, 20, 256, 256, 1, 1);
    glDisable(GL_TEXTURE_2D);
    ct_frame("t68_0");
}
