/* t70: depth copies into depth textures (glCopyTexImage2D / glCopyTexSubImage2D from the depth buffer; D10b: on the
 * card where the back end can), shown as luminance (GL_DEPTH_TEXTURE_MODE_ARB, no compare).
 * 1. scenes of overlapping depth-tested triangles at many depths drawn into the window, a 128x96 rectangle round one
 *    of them copied (glCopyTexImage2D, GL_DEPTH_COMPONENT24; 128x128: no NPOT needed), drawn on a quad;
 * 2. the same texture with a 48x32 part replaced from elsewhere in the window (glCopyTexSubImage2D at 40, 30);
 * 3. a depth renderbuffer of a framebuffer object drawn into (its own scene), its depths copied while it is bound.
 * Frame t70_0. The test's own checks: the copy read back (glGetTexImage of GL_DEPTH_COMPONENT) against the window's
 * depths (glReadPixels) of the same rectangle, many of them nearer than the clear. Skipped without GL_ARB_depth_texture (3 without
 * GL_EXT_framebuffer_object). */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <math.h>
#include <stdlib.h>

static void scene(float w, float h, float k)
{
    int i;
    glBegin(GL_TRIANGLES);
    for (i = 0; i < 12; i++) {
        const float a = i * 0.52f + k, cx = w * (0.5f + 0.35f * cosf(a)), cy = h * (0.5f + 0.35f * sinf(a));
        const float z0 = -0.9f + 0.15f * i, z1 = 0.9f - 0.12f * i;
        glVertex3f(cx, cy, z0);
        glVertex3f(cx + w * 0.4f * cosf(a + 2.1f), cy + h * 0.4f * sinf(a + 2.1f), z1);
        glVertex3f(cx + w * 0.4f * cosf(a + 4.2f), cy + h * 0.4f * sinf(a + 4.2f), (z0 + z1) * 0.5f);
    }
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

static void show(GLuint t, float x, float y)
{
    glBindTexture(GL_TEXTURE_2D, t);
    glEnable(GL_TEXTURE_2D);
    glBegin(GL_TRIANGLES);
    glTexCoord2f(0, 0); glVertex2f(x, y);
    glTexCoord2f(1, 0); glVertex2f(x + 192, y);
    glTexCoord2f(1, 1); glVertex2f(x + 192, y + 144);
    glTexCoord2f(0, 0); glVertex2f(x, y);
    glTexCoord2f(1, 1); glVertex2f(x + 192, y + 144);
    glTexCoord2f(0, 1); glVertex2f(x, y + 144);
    glEnd();
    glDisable(GL_TEXTURE_2D);
}

static void params(void)
{
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_LUMINANCE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE_ARB, GL_NONE);
}

void ct_run(void)
{
    GLuint tex[3], fb, rb;
    float *got;
    if (!ct_has("GL_ARB_depth_texture")) {
        ct_log("CT-SKIP no GL_ARB_depth_texture");
        return;
    }
    glGenTextures(3, tex);
    ortho(CT_W, CT_H);
    glClearColor(0.1f, 0.1f, 0.1f, 1);
    glClearDepth(1.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glColor3f(0.5f, 0.5f, 0.5f);
    glPushMatrix();                             /* (inside the rectangle copied, and where the part comes from) */
    glTranslatef(200, 150, 0);
    scene(128, 128, 0);
    glPopMatrix();
    glPushMatrix();
    glTranslatef(400, 290, 0);
    scene(80, 60, 0.7f);
    glPopMatrix();

    glBindTexture(GL_TEXTURE_2D, tex[0]);       /* 1 */
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24_ARB, 200, 150, 128, 128, 0);
    params();
    glBindTexture(GL_TEXTURE_2D, tex[1]);       /* 2 */
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24_ARB, 200, 150, 128, 128, 0);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 40, 30, 420, 300, 48, 32);
    params();
    {                                           /* (the whole copy against the window's depths read back) */
        float *want = (float *)malloc(128 * 128 * sizeof(float)), worst = 0;
        int i, near = 0;
        got = (float *)malloc(128 * 128 * sizeof(float));
        glReadPixels(200, 150, 128, 128, GL_DEPTH_COMPONENT, GL_FLOAT, want);
        glBindTexture(GL_TEXTURE_2D, tex[0]);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, got);
        for (i = 0; i < 128 * 128; i++) {
            const float d = fabsf(got[i] - want[i]);
            worst = d > worst ? d : worst;
            near += want[i] < 0.99f;
        }
        ct_check("copy", worst < 1.0f / 4096 && near > 1000, "worst %.6f, %d texels nearer than the clear", worst, near);
        free(want);
        free(got);
    }

    if (ct_has("GL_EXT_framebuffer_object")) {  /* 3 */
        glGenFramebuffersEXT(1, &fb);
        glGenRenderbuffersEXT(1, &rb);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
        glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, rb);
        glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH_COMPONENT24_ARB, 128, 128);
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        if (glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT) {
            ortho(128, 128);
            glClear(GL_DEPTH_BUFFER_BIT);
            scene(128, 128, 1.3f);
            glBindTexture(GL_TEXTURE_2D, tex[2]);
            glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24_ARB, 0, 0, 128, 128, 0);
            params();
        } else
            ct_log("depth-only framebuffer not complete: panel 3 empty");
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
        ortho(CT_W, CT_H);
    }

    glDisable(GL_DEPTH_TEST);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(1, 1, 1);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    show(tex[0], 20, 300);
    show(tex[1], 230, 300);
    if (ct_has("GL_EXT_framebuffer_object"))
        show(tex[2], 440, 300);
    ct_frame("t70_0");
}
