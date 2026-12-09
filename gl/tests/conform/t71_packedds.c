/* t71: packed depth-stencil (GL_EXT_packed_depth_stencil, D10b) as a framebuffer object's depth and stencil.
 * 1. a 256x256 colour texture with a DEPTH24_STENCIL8 renderbuffer as both depth and stencil: a disc written into the
 *    stencil (colour masked off), then a gradient quad drawn where the stencil is 1, and a bar at mid depth under the depth
 *    test across both;
 * 2. the same with a DEPTH24_STENCIL8 texture as depth and stencil, then that texture shown as luminance (its depths);
 * 3. a two-sided stencil pass (GL_EXT_stencil_two_side: front faces increment, back faces decrement, a fan of
 *    overlapping triangles both ways round) into the renderbuffer framebuffer, shown by stencil EQUAL tests.
 * Frames t71_0 (1 and 2) and t71_1 (3). The test's own checks: complete, GL_STENCIL_BITS 8, stencil values read back (glReadPixels
 * GL_STENCIL_INDEX) inside and outside the disc, a DEPTH_STENCIL read's stencil part. Skipped without the extension
 * and GL_EXT_framebuffer_object (3 without GL_EXT_stencil_two_side). */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <math.h>

#ifndef GL_STENCIL_TEST_TWO_SIDE_EXT
#define GL_STENCIL_TEST_TWO_SIDE_EXT 0x8910
#endif

static void (*active_face)(GLenum);     /* (by ct_proc: OSMesa doesn't export it) */

static void ortho(int w, int h)
{
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, 0, h, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

static void disc(float cx, float cy, float r)
{
    int i;
    glBegin(GL_TRIANGLES);
    for (i = 0; i < 32; i++) {
        const float a = i * 6.2831853f / 32, b = (i + 1) * 6.2831853f / 32;
        glVertex3f(cx, cy, 0);
        glVertex3f(cx + r * cosf(a), cy + r * sinf(a), 0);
        glVertex3f(cx + r * cosf(b), cy + r * sinf(b), 0);
    }
    glEnd();
}

/* 1 and 2's drawing into the bound 256x256 framebuffer */
static void scene(void)
{
    ortho(256, 256);
    glClearColor(0.1f, 0.1f, 0.3f, 1);
    glClearDepth(1);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glEnable(GL_STENCIL_TEST);
    glStencilFunc(GL_ALWAYS, 1, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    disc(128, 128, 70);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilFunc(GL_EQUAL, 1, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glEnable(GL_DEPTH_TEST);
    glBegin(GL_TRIANGLES);                      /* (z 0.5 at the left to -0.5 at the right) */
    glColor3f(1, 0.3f, 0.2f); glVertex3f(0, 0, -0.5f);
    glColor3f(0.2f, 1, 0.3f); glVertex3f(256, 0, 0.5f);
    glColor3f(0.3f, 0.2f, 1); glVertex3f(256, 256, 0.5f);
    glColor3f(1, 0.3f, 0.2f); glVertex3f(0, 0, -0.5f);
    glColor3f(0.3f, 0.2f, 1); glVertex3f(256, 256, 0.5f);
    glColor3f(1, 1, 0.3f); glVertex3f(0, 256, -0.5f);
    glEnd();
    glDisable(GL_STENCIL_TEST);
    glColor3f(0.95f, 0.95f, 0.95f);             /* (a bar at z 0: in front of the left half only) */
    glBegin(GL_TRIANGLES);
    glVertex3f(20, 112, 0); glVertex3f(236, 112, 0); glVertex3f(236, 144, 0);
    glVertex3f(20, 112, 0); glVertex3f(236, 144, 0); glVertex3f(20, 144, 0);
    glEnd();
    glDisable(GL_DEPTH_TEST);
    glColor3f(1, 1, 1);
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
}

void ct_run(void)
{
    GLuint col[3], ds, fb[2], rb;
    GLint bits = -1;
    GLubyte sv[2] = { 9, 9 };
    GLuint dsv = 0;
    int i;
    if (!ct_has("GL_EXT_packed_depth_stencil") || !ct_has("GL_EXT_framebuffer_object")) {
        ct_log("CT-SKIP no GL_EXT_packed_depth_stencil/GL_EXT_framebuffer_object");
        return;
    }
    glGenTextures(3, col);
    glGenTextures(1, &ds);
    glGenFramebuffersEXT(2, fb);
    glGenRenderbuffersEXT(1, &rb);
    for (i = 0; i < 3; i++) {
        glBindTexture(GL_TEXTURE_2D, col[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        params();
    }

    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb[0]);   /* 1: a renderbuffer */
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, col[0], 0);
    glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, rb);
    glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH24_STENCIL8_EXT, 256, 256);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb);
    ct_check("complete1", glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT, "renderbuffer");
    glGetIntegerv(GL_STENCIL_BITS, &bits);
    ct_check("bits", bits == 8, "GL_STENCIL_BITS %d", (int)bits);
    scene();
    glReadPixels(128, 128, 1, 1, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, &sv[0]);
    glReadPixels(5, 5, 1, 1, GL_STENCIL_INDEX, GL_UNSIGNED_BYTE, &sv[1]);
    ct_check("stencil", sv[0] == 1 && sv[1] == 0, "inside %d outside %d", sv[0], sv[1]);
    glReadPixels(128, 128, 1, 1, GL_DEPTH_STENCIL_EXT, GL_UNSIGNED_INT_24_8_EXT, &dsv);
    ct_check("ds", (dsv & 0xFF) == 1, "DEPTH_STENCIL read %08x", (unsigned)dsv);

    glBindTexture(GL_TEXTURE_2D, ds);           /* 2: a texture */
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8_EXT, 256, 256, 0, GL_DEPTH_STENCIL_EXT,
                 GL_UNSIGNED_INT_24_8_EXT, NULL);
    params();
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_LUMINANCE);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb[1]);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, col[1], 0);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_TEXTURE_2D, ds, 0);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_TEXTURE_2D, ds, 0);
    ct_check("complete2", glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT, "texture");
    scene();

    if (ct_has("GL_EXT_stencil_two_side") && (active_face = (void (*)(GLenum))ct_proc("glActiveStencilFaceEXT"))) {   /* 3 */
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb[0]);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, col[2], 0);
        ortho(256, 256);
        glClearColor(0, 0, 0, 1);
        glClearStencil(4);
        glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        glEnable(GL_STENCIL_TEST);
        glEnable(GL_STENCIL_TEST_TWO_SIDE_EXT);
        active_face(GL_BACK);
        glStencilOp(GL_KEEP, GL_KEEP, GL_DECR);
        glStencilFunc(GL_ALWAYS, 0, 0xFF);
        active_face(GL_FRONT);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
        glStencilFunc(GL_ALWAYS, 0, 0xFF);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glBegin(GL_TRIANGLES);
        for (i = 0; i < 6; i++) {               /* (alternately counter-clockwise and clockwise, overlapping) */
            const float x = 30 + 30.0f * i;
            if (i & 1) { glVertex2f(x, 20); glVertex2f(x + 40, 170); glVertex2f(x + 80, 20); }
            else { glVertex2f(x, 20); glVertex2f(x + 80, 20); glVertex2f(x + 40, 170); }
        }
        glEnd();
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDisable(GL_STENCIL_TEST_TWO_SIDE_EXT);
        glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
        for (i = 2; i <= 6; i++) {              /* (each count its own grey) */
            glStencilFunc(GL_EQUAL, i, 0xFF);
            glColor3f(0.15f * i, 0.1f * i, 1.0f - 0.12f * i);
            glBegin(GL_TRIANGLES);
            glVertex2f(0, 0); glVertex2f(256, 0); glVertex2f(256, 256);
            glVertex2f(0, 0); glVertex2f(256, 256); glVertex2f(0, 256);
            glEnd();
        }
        glDisable(GL_STENCIL_TEST);
        glColor3f(1, 1, 1);
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);

    ortho(CT_W, CT_H);
    glClearColor(0.12f, 0.12f, 0.12f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    show(col[0], 20, 300);
    show(col[1], 230, 300);
    show(ds, 440, 300);
    ct_frame("t71_0");
    if (ct_has("GL_EXT_stencil_two_side")) {    /* (3: a frame of its own) */
        glClear(GL_COLOR_BUFFER_BIT);
        show(col[2], 20, 120);
        ct_frame("t71_1");
    } else
        ct_log("CT-SKIP-FRAME t71_1 no GL_EXT_stencil_two_side");   /* (the R300 and R400 families: ATI's only) */
}
