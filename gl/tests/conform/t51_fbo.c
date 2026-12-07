/* t51: GL_EXT_framebuffer_object (D10). A 128x128 RGBA texture and a DEPTH_COMPONENT24 renderbuffer as a framebuffer
 * object's attachments; drawn into with an asymmetric scene (so a picture upside down, mirrored or culled the wrong
 * way shows): a clear, a gradient quad, two overlapping quads drawn far one first (the depth test), two
 * counter-clockwise triangles and a clockwise one over them with back faces culled, a small viewport and the scissor. The window bound again, the
 * texture drawn on the screen three ways: as it is (nearest), magnified (linear), and minified after
 * glGenerateMipmapEXT (mipmapped). Frame t51_0. Then the framebuffer's pixels read back (glReadPixels with it bound)
 * against the texture's level read back (glGetTexImage), and completeness: complete, no attachment, sizes that
 * differ, a luminance texture as colour, a depth texture as colour; the errors of a clear into an incomplete one
 * and of attaching a texture that doesn't exist. Skipped where the extension isn't advertised. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdlib.h>
#include <string.h>

#define S 128

static void scene(void)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, S, 0, S, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.1f, 0.1f, 0.3f, 1);
    glClearDepth(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glBegin(GL_QUADS);                          /* a gradient along the bottom: red to the right, green upward */
    glColor3f(0, 0, 0); glVertex3f(0, 0, 0.5f);
    glColor3f(1, 0, 0); glVertex3f(S, 0, 0.5f);
    glColor3f(1, 1, 0); glVertex3f(S, 24, 0.5f);
    glColor3f(0, 1, 0); glVertex3f(0, 24, 0.5f);
    glEnd();
    glBegin(GL_QUADS);                          /* far (z -0.5: depth 0.75) white, then near (z 0.2) blue: blue wins */
    glColor3f(1, 1, 1);
    glVertex3f(70, 40, -0.5f); glVertex3f(110, 40, -0.5f); glVertex3f(110, 80, -0.5f); glVertex3f(70, 80, -0.5f);
    glColor3f(0.2f, 0.4f, 1);
    glVertex3f(90, 60, 0.2f); glVertex3f(124, 60, 0.2f); glVertex3f(124, 100, 0.2f); glVertex3f(90, 100, 0.2f);
    glEnd();
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glBegin(GL_TRIANGLES);                      /* counter-clockwise (drawn): orange, pointing up-left */
    glColor3f(1, 0.6f, 0.1f);
    glVertex2f(8, 40); glVertex2f(60, 40); glVertex2f(8, 110);
    glColor3f(1, 0, 1);                         /* counter-clockwise (drawn): magenta */
    glVertex2f(30, 120); glVertex2f(60, 70); glVertex2f(60, 120);
    glColor3f(0, 1, 1);                         /* clockwise (culled): cyan, over the orange */
    glVertex2f(10, 45); glVertex2f(10, 100); glVertex2f(50, 45);
    glEnd();
    glDisable(GL_CULL_FACE);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_SCISSOR_TEST);                  /* a small viewport and the scissor in the top right */
    glScissor(100, 108, 20, 16);
    glViewport(96, 104, 32, 24);
    glColor3f(0, 1, 0.6f);
    glBegin(GL_QUADS);
    glVertex2f(0, 0); glVertex2f(S, 0); glVertex2f(S, S); glVertex2f(0, S);
    glEnd();
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, S, S);
}

static void quad(float x0, float y0, float x1, float y1)
{
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex2f(x0, y0);
    glTexCoord2f(1, 0); glVertex2f(x1, y0);
    glTexCoord2f(1, 1); glVertex2f(x1, y1);
    glTexCoord2f(0, 1); glVertex2f(x0, y1);
    glEnd();
}

void ct_run(void)
{
    GLuint fb, rb, tex, fb2, t2, tl, td;
    GLenum st, st_missing, st_dims, st_lum, st_depthcol, e_clear, e_tex;
    static unsigned char rp[S * S * 4], gt[S * S * 4], small[64 * 64 * 4];
    int i, diff = 0, black = 0;
    if (!ct_has("GL_EXT_framebuffer_object")) {
        ct_log("CT-SKIP no GL_EXT_framebuffer_object");
        return;
    }
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, S, S, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenRenderbuffersEXT(1, &rb);
    glBindRenderbufferEXT(GL_RENDERBUFFER_EXT, rb);
    glRenderbufferStorageEXT(GL_RENDERBUFFER_EXT, GL_DEPTH_COMPONENT24, S, S);
    glGenFramebuffersEXT(1, &fb);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, tex, 0);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb);
    st = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
    glViewport(0, 0, S, S);
    scene();
    glReadPixels(0, 0, S, S, GL_RGBA, GL_UNSIGNED_BYTE, rp);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);

    /* On the screen. */
    glViewport(0, 0, CT_W, CT_H);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.25f, 0.25f, 0.25f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(1, 1, 1);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    quad(20, 20, 20 + S, 20 + S);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    quad(180, 20, 180 + 2.5f * S, 20 + 2.5f * S);
    glGenerateMipmapEXT(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    quad(20, 200, 20 + 40, 200 + 40);
    quad(80, 200, 80 + 64, 200 + 64);
    glDisable(GL_TEXTURE_2D);
    ct_frame("t51_0");

    /* The framebuffer's pixels against the texture's level. */
    glBindTexture(GL_TEXTURE_2D, tex);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, gt);
    for (i = 0; i < S * S * 4; i++)
        diff += rp[i] != gt[i];
    for (i = 0; i < S * S; i++)
        black += !rp[i * 4] && !rp[i * 4 + 1] && !rp[i * 4 + 2];
    ct_check("fbo-read", st == GL_FRAMEBUFFER_COMPLETE_EXT && !diff && rp[4 * (10 * S + 64)] > 100 &&
                         black < S * S / 2,
             "status 0x%x; glReadPixels and glGetTexImage differ in %d bytes; (64,10) red %d; %d black pixels",
             (unsigned)st, diff, rp[4 * (10 * S + 64)], black);

    /* Completeness. */
    glGenFramebuffersEXT(1, &fb2);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb2);
    st_missing = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
    glGenTextures(1, &t2);
    glBindTexture(GL_TEXTURE_2D, t2);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE, small);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, t2, 0);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, rb);
    st_dims = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
    glFramebufferRenderbufferEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_RENDERBUFFER_EXT, 0);
    glGenTextures(1, &tl);
    glBindTexture(GL_TEXTURE_2D, tl);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, 64, 64, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE, small);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, tl, 0);
    st_lum = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
    st_depthcol = 0;
    if (ct_has("GL_ARB_depth_texture")) {
        glGenTextures(1, &td);
        glBindTexture(GL_TEXTURE_2D, td);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 64, 64, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, td, 0);
        st_depthcol = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, tl, 0);
    }
    while (glGetError() != GL_NO_ERROR)
        ;
    glClear(GL_COLOR_BUFFER_BIT);               /* (incomplete: nothing, and the error) */
    e_clear = glGetError();
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_2D, 4321, 0);
    e_tex = glGetError();
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    ct_check("fbo-errors", e_clear == 0x0506 && e_tex == GL_INVALID_OPERATION,
             "a clear of an incomplete framebuffer 0x%x (want GL_INVALID_FRAMEBUFFER_OPERATION_EXT); a texture that "
             "doesn't exist attached 0x%x", (unsigned)e_clear, (unsigned)e_tex);
    ct_check("fbo-status", st_missing == GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT_EXT &&
                           st_dims == GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS_EXT &&
                           (st_lum == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT_EXT ||
                            st_lum == GL_FRAMEBUFFER_UNSUPPORTED_EXT) &&
                           (!st_depthcol || st_depthcol == GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT_EXT),
             "no attachment 0x%x, sizes 0x%x, luminance colour 0x%x, depth as colour 0x%x", (unsigned)st_missing,
             (unsigned)st_dims, (unsigned)st_lum, (unsigned)st_depthcol);
    glDeleteFramebuffersEXT(1, &fb);
    glDeleteFramebuffersEXT(1, &fb2);
    glDeleteRenderbuffersEXT(1, &rb);
}
