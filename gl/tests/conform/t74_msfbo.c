/* t74: GL_EXT_framebuffer_multisample (D10b): multisampled renderbuffers, resolved by glBlitFramebufferEXT.
 * 1. GL_MAX_SAMPLES_EXT at least 2; a count asked is given at least (1 gives 2 or more); a colour and a depth
 *    renderbuffer of the most samples, complete; a multisampled colour with a single-sample depth
 *    INCOMPLETE_MULTISAMPLE; GL_SAMPLE_BUFFERS 1 while bound.
 * 2. A scene drawn into them (rectangles on whole pixels, two depth-tested quads crossing, a white triangle whose
 *    lower edge rises 40 rows over 240 columns), blitted 1:1 into the window, and into a single-sample framebuffer's
 *    texture, shown scaled in a corner.
 * 3. Refused (GL_INVALID_OPERATION): a blit out of it at another size, a blit into it, glReadPixels from it.
 * 4. The triangle's edge, read back from the window: pixels between black and white in at least a third of its
 *    columns (the samples averaged; one sample would leave none).
 * Frame t74_0: compared with Mesa, its edges ignored (sample positions differ). Skipped without the extension. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdlib.h>

static void (*blitfb)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
static void (*storagems)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);

#define FW 256
#define FH 192

static void ortho(int w, int h)
{
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, 0, h, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

static void quad(float x0, float y0, float x1, float y1, float z0, float z1)
{
    glVertex3f(x0, y0, z0), glVertex3f(x1, y0, z1), glVertex3f(x1, y1, z1);
    glVertex3f(x0, y0, z0), glVertex3f(x1, y1, z1), glVertex3f(x0, y1, z0);
}

void ct_run(void)
{
    GLuint fb[3], rb[3], tex;
    GLint maxs = 0, got = 0, sb = -1;
    GLenum st, e;
    unsigned char *px;
    int x, y, mixed = 0, cols = 0;
    if (!ct_has("GL_EXT_framebuffer_multisample") || !ct_has("GL_EXT_framebuffer_blit")) {
        ct_log("CT-SKIP no GL_EXT_framebuffer_multisample");
        return;
    }
    blitfb = (void (*)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum))
        ct_proc("glBlitFramebufferEXT");
    storagems = (void (*)(GLenum, GLsizei, GLenum, GLsizei, GLsizei))ct_proc("glRenderbufferStorageMultisampleEXT");
    if (!blitfb || !storagems) {
        ct_log("CT-SKIP no glBlitFramebufferEXT / glRenderbufferStorageMultisampleEXT");
        return;
    }
    glGetIntegerv(GL_MAX_SAMPLES_EXT, &maxs);
    ct_check("maxsamples", maxs >= 2, "GL_MAX_SAMPLES_EXT %d", (int)maxs);
    if (maxs > 4)
        maxs = 4;                               /* (the same count on every card that has it) */
    glGenFramebuffersEXT(3, fb);
    glGenRenderbuffersEXT(3, rb);
    glGenTextures(1, &tex);

    glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, rb[0]);                      /* 1 */
    storagems(GL_RENDERBUFFER_EXT, 1, GL_RGBA8, FW, FH);
    glGetRenderbufferParameterivEXT(GL_RENDERBUFFER_EXT, GL_RENDERBUFFER_SAMPLES_EXT, &got);
    ct_check("atleast", got >= 1, "1 sample asked: %d given", (int)got);
    storagems(GL_RENDERBUFFER_EXT, maxs, GL_RGBA8, FW, FH);
    glGetRenderbufferParameterivEXT(GL_RENDERBUFFER_EXT, GL_RENDERBUFFER_SAMPLES_EXT, &got);
    ct_check("samples", got >= maxs, "%d samples asked: %d given", (int)maxs, (int)got);
    glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, rb[1]);
    storagems(GL_RENDERBUFFER_EXT, maxs, GL_DEPTH_COMPONENT24_ARB, FW, FH);
    glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, rb[2]);
    glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH_COMPONENT24_ARB, FW, FH);

    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb[0]);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_RENDERBUFFER_EXT, rb[0]);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb[2]);
    st = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
    ct_check("mixed", st == GL_FRAMEBUFFER_INCOMPLETE_MULTISAMPLE_EXT, "single-sample depth: status %04x", (unsigned)st);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb[1]);
    st = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
    ct_check("complete", st == GL_FRAMEBUFFER_COMPLETE_EXT, "status %04x", (unsigned)st);
    glGetIntegerv(GL_SAMPLE_BUFFERS_ARB, &sb);
    ct_check("samplebuffers", sb == 1, "GL_SAMPLE_BUFFERS %d", (int)sb);

    ortho(FW, FH);                                                          /* 2 */
    glClearColor(0, 0, 0, 1);
    glClearDepth(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glBegin(GL_TRIANGLES);
    glColor3f(0.9f, 0.3f, 0.2f);
    quad(8, 8, 120, 72, -0.5f, 0.5f);           /* (crossing in depth: each in front over half) */
    glColor3f(0.2f, 0.4f, 0.9f);
    quad(8, 8, 120, 72, 0.5f, -0.5f);
    glColor3f(0.3f, 0.8f, 0.3f);
    quad(136, 8, 248, 40, 0, 0);
    glColor3f(1, 1, 1);
    glVertex3f(8, 100, 0), glVertex3f(248, 140, 0), glVertex3f(248, 184, 0);
    glVertex3f(8, 100, 0), glVertex3f(248, 184, 0), glVertex3f(8, 184, 0);
    glEnd();
    glDisable(GL_DEPTH_TEST);

    glBindFramebufferEXT(GL_DRAW_FRAMEBUFFER_EXT, 0);                       /* into the window, 1:1 */
    glBindFramebufferEXT(GL_READ_FRAMEBUFFER_EXT, fb[0]);
    blitfb(0, 0, FW, FH, 192, 144, 192 + FW, 144 + FH, GL_COLOR_BUFFER_BIT, GL_NEAREST);

    glBindTexture(GL_TEXTURE_2D, tex);                                      /* into a texture */
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, FW, FH, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebufferEXT(GL_DRAW_FRAMEBUFFER_EXT, fb[1]);
    glFramebufferTexture2DEXT(GL_DRAW_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, tex, 0);
    blitfb(0, 0, FW, FH, 0, 0, FW, FH, GL_COLOR_BUFFER_BIT, GL_NEAREST);

    glGetError();                                                           /* 3 */
    blitfb(0, 0, FW, FH, 0, 0, FW / 2, FH / 2, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    e = glGetError();
    ct_check("scaled", e == GL_INVALID_OPERATION, "a scaled blit out of it: %04x", (unsigned)e);
    glBindFramebufferEXT(GL_DRAW_FRAMEBUFFER_EXT, fb[0]);
    glBindFramebufferEXT(GL_READ_FRAMEBUFFER_EXT, fb[1]);
    blitfb(0, 0, FW, FH, 0, 0, FW, FH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    e = glGetError();
    ct_check("into", e == GL_INVALID_OPERATION, "a blit into it: %04x", (unsigned)e);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb[0]);
    {
        unsigned char p4[4];
        glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p4);
        e = glGetError();
        ct_check("readpixels", e == GL_INVALID_OPERATION, "glReadPixels from it: %04x", (unsigned)e);
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);

    px = (unsigned char *)malloc((size_t)FW * 60 * 4);                     /* 4: the edge's rows, from the window */
    glReadPixels(192, 144 + 96, FW, 60, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (x = 16; x < 240; x++) {
        int m = 0;
        for (y = 0; y < 60; y++) {
            const int v = px[((size_t)y * FW + x) * 4];
            if (v > 40 && v < 215)
                m++;
        }
        cols++;
        if (m)
            mixed++;
    }
    free(px);
    ct_check("edge", mixed * 3 >= cols, "mixed pixels in %d of %d columns", mixed, cols);

    ortho(CT_W, CT_H);                          /* (the texture, half size, in the corner) */
    glColor3f(1, 1, 1);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glBegin(GL_TRIANGLES);
    glTexCoord2f(0, 0); glVertex2f(16, 16);
    glTexCoord2f(1, 0); glVertex2f(16 + FW / 2, 16);
    glTexCoord2f(1, 1); glVertex2f(16 + FW / 2, 16 + FH / 2);
    glTexCoord2f(0, 0); glVertex2f(16, 16);
    glTexCoord2f(1, 1); glVertex2f(16 + FW / 2, 16 + FH / 2);
    glTexCoord2f(0, 1); glVertex2f(16, 16 + FH / 2);
    glEnd();
    glDisable(GL_TEXTURE_2D);
    ct_frame("t74_0");
}
