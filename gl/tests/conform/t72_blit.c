/* t72: glBlitFramebufferEXT (GL_EXT_framebuffer_blit, D10b): the read and draw bindings apart.
 * 1. a scene drawn into the window, a 160x120 part of it blitted (GL_LINEAR, scaled up to 256x256) into a framebuffer
 *    object's colour texture, then that texture shown;
 * 2. the framebuffer's colour blitted back into the window, mirrored (GL_NEAREST, the source's x ends swapped);
 * 3. the same blit again with the scissor test on: only the scissor box written;
 * 4. depth and stencil (a DEPTH24_STENCIL8 renderbuffer drawn into: a disc in the stencil) blitted into a second
 *    framebuffer's, then its stencil shown by a stencil EQUAL pass (needs GL_EXT_packed_depth_stencil).
 * Frame t72_0. The test's own checks: GL_LINEAR with depth refused (GL_INVALID_OPERATION), the read binding read back.
 * Skipped without the extension. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <math.h>

static void (*blitfb)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);   /* (ct_proc) */

static void ortho(int w, int h)
{
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, 0, h, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

static void tri(float x0, float y0, float x1, float y1, float x2, float y2, float r, float g, float b)
{
    glColor3f(r, g, b);
    glVertex2f(x0, y0), glVertex2f(x1, y1), glVertex2f(x2, y2);
}

static void disc(float cx, float cy, float rad)
{
    int i;
    for (i = 0; i < 24; i++) {
        const float a = i * 6.2831853f / 24, b = (i + 1) * 6.2831853f / 24;
        glVertex2f(cx, cy), glVertex2f(cx + rad * cosf(a), cy + rad * sinf(a)), glVertex2f(cx + rad * cosf(b), cy + rad * sinf(b));
    }
}

void ct_run(void)
{
    GLuint tex, fb[3], rb[2];
    GLint v = -1;
    GLenum e;
    int packed;
    if (!ct_has("GL_EXT_framebuffer_blit")) {
        ct_log("CT-SKIP no GL_EXT_framebuffer_blit");
        return;
    }
    packed = ct_has("GL_EXT_packed_depth_stencil");
    blitfb = (void (*)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum))
        ct_proc("glBlitFramebufferEXT");
    if (!blitfb) {
        ct_log("CT-SKIP no glBlitFramebufferEXT");
        return;
    }
    glGenTextures(1, &tex);
    glGenFramebuffersEXT(3, fb);
    glGenRenderbuffersEXT(2, rb);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 256, 256, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb[0]);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, tex, 0);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);

    ortho(CT_W, CT_H);                          /* the window's scene */
    glClearColor(0.1f, 0.1f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glBegin(GL_TRIANGLES);
    tri(20, 20, 180, 30, 60, 140, 1, 0.3f, 0.2f);
    tri(40, 130, 170, 40, 160, 130, 0.2f, 0.9f, 0.3f);
    tri(90, 20, 120, 140, 60, 70, 0.3f, 0.4f, 1);
    glEnd();

    glBindFramebufferEXT(GL_DRAW_FRAMEBUFFER_EXT, fb[0]);   /* 1: window -> texture, scaled */
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING_EXT, &v);
    ct_check("readbinding", v == 0, "read binding %d (the window)", (int)v);
    blitfb(20, 20, 180, 140, 0, 0, 256, 256, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    blitfb(0, 0, 10, 10, 0, 0, 10, 10, GL_DEPTH_BUFFER_BIT, GL_LINEAR);
    e = glGetError();
    ct_check("lineardepth", e == GL_INVALID_OPERATION, "GL_LINEAR with depth: %04x", (unsigned)e);
    glBindFramebufferEXT(GL_DRAW_FRAMEBUFFER_EXT, 0);

    glBindFramebufferEXT(GL_READ_FRAMEBUFFER_EXT, fb[0]);   /* 2: texture -> window, mirrored */
    blitfb(256, 0, 0, 256, 380, 216, 636, 472, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glEnable(GL_SCISSOR_TEST);                              /* 3: with the scissor */
    glScissor(420, 40, 120, 80);
    blitfb(0, 0, 256, 256, 380, 20, 636, 276, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebufferEXT(GL_READ_FRAMEBUFFER_EXT, 0);

    if (packed) {                               /* 4: depth and stencil, framebuffer to framebuffer */
        glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, rb[0]);
        glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH24_STENCIL8_EXT, 256, 256);
        glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, rb[1]);
        glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH24_STENCIL8_EXT, 256, 256);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb[1]);
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb[0]);
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb[0]);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        ortho(256, 256);
        glClearStencil(0);
        glClear(GL_STENCIL_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_ALWAYS, 1, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
        glBegin(GL_TRIANGLES);
        disc(128, 128, 80);
        glEnd();
        glDisable(GL_STENCIL_TEST);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb[2]);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, tex, 0);
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb[1]);
        glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_STENCIL_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb[1]);
        glBindFramebufferEXT(GL_READ_FRAMEBUFFER_EXT, fb[1]);
        glBindFramebufferEXT(GL_DRAW_FRAMEBUFFER_EXT, fb[2]);
        blitfb(0, 0, 256, 256, 0, 0, 256, 256, GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb[2]);
        ortho(256, 256);
        glClearColor(0.3f, 0.3f, 0.3f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_EQUAL, 1, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
        glBegin(GL_TRIANGLES);
        tri(0, 0, 256, 0, 256, 256, 1, 0.8f, 0.2f);
        tri(0, 0, 256, 256, 0, 256, 1, 0.8f, 0.2f);
        glEnd();
        glDisable(GL_STENCIL_TEST);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    }

    ortho(CT_W, CT_H);
    glColor3f(1, 1, 1);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glBindTexture(GL_TEXTURE_2D, tex);
    glBegin(GL_TRIANGLES);                      /* (the texture: 1's blit, or 4's pass over it) */
    glTexCoord2f(0, 0); glVertex2f(200, 160);
    glTexCoord2f(1, 0); glVertex2f(360, 160);
    glTexCoord2f(1, 1); glVertex2f(360, 280);
    glTexCoord2f(0, 0); glVertex2f(200, 160);
    glTexCoord2f(1, 1); glVertex2f(360, 280);
    glTexCoord2f(0, 1); glVertex2f(200, 280);
    glEnd();
    glDisable(GL_TEXTURE_2D);
    ct_frame("t72_0");
}
