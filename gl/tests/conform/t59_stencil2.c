/* t59: two-sided stencil (D9): a shadow volume in one pass. A floor and a box are drawn with depth; then a volume
 * (a closed box straddling the floor) with colour and depth writes off, culling off, and GL_EXT_stencil_two_side:
 * front faces GL_INCR_WRAP_EXT, back faces GL_DECR_WRAP_EXT on the depth test's pass (z-pass); then a dark quad over
 * the screen where the stencil isn't 0: the volume's shadow on the floor (frame t59_0). Then the same with
 * GL_ATI_separate_stencil's calls instead, into a cleared stencil (frame t59_1). Each skipped without its
 * extensions (and GL_EXT_stencil_wrap): a frame alone by a CT-SKIP-FRAME line (the runner's). */
#include "ct.h"
#include <GL/glext.h>

static void (*active_face)(GLenum);                                      /* (by ct_proc: OSMesa doesn't export them) */
static void (*func_sep)(GLenum, GLenum, GLint, GLuint);
static void (*op_sep)(GLenum, GLenum, GLenum, GLenum);

static void box(float x0, float y0, float z0, float x1, float y1, float z1)
{
    glBegin(GL_QUADS);
    glVertex3f(x0, y0, z1); glVertex3f(x1, y0, z1); glVertex3f(x1, y1, z1); glVertex3f(x0, y1, z1);   /* front */
    glVertex3f(x1, y0, z0); glVertex3f(x0, y0, z0); glVertex3f(x0, y1, z0); glVertex3f(x1, y1, z0);   /* back */
    glVertex3f(x0, y0, z0); glVertex3f(x0, y0, z1); glVertex3f(x0, y1, z1); glVertex3f(x0, y1, z0);   /* left */
    glVertex3f(x1, y0, z1); glVertex3f(x1, y0, z0); glVertex3f(x1, y1, z0); glVertex3f(x1, y1, z1);   /* right */
    glVertex3f(x0, y1, z1); glVertex3f(x1, y1, z1); glVertex3f(x1, y1, z0); glVertex3f(x0, y1, z0);   /* top */
    glVertex3f(x0, y0, z0); glVertex3f(x1, y0, z0); glVertex3f(x1, y0, z1); glVertex3f(x0, y0, z1);   /* bottom */
    glEnd();
}

static void scene(void)
{
    glClearColor(0.15f, 0.15f, 0.2f, 1);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.8, 0.8, -0.6, 0.6, 1, 30);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTranslatef(0, -1.5f, -8);
    glRotatef(25, 1, 0, 0);
    glRotatef(-30, 0, 1, 0);
    glEnable(GL_DEPTH_TEST);
    glColor3f(0.8f, 0.8f, 0.7f);
    glBegin(GL_QUADS);
    glVertex3f(-5, 0, -5); glVertex3f(-5, 0, 5); glVertex3f(5, 0, 5); glVertex3f(5, 0, -5);
    glEnd();
    glColor3f(0.9f, 0.4f, 0.2f);
    box(-0.5f, 0, -0.5f, 0.5f, 1.2f, 0.5f);
}

static void shade_where_stencil(void)
{
    glDisable(GL_DEPTH_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glStencilFunc(GL_NOTEQUAL, 0, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glEnable(GL_BLEND);
    glBlendFunc(GL_ZERO, GL_SRC_COLOR);
    glColor3f(0.4f, 0.4f, 0.5f);
    glBegin(GL_QUADS);
    glVertex2f(-1, -1); glVertex2f(1, -1); glVertex2f(1, 1); glVertex2f(-1, 1);
    glEnd();
    glDisable(GL_BLEND);
    glDisable(GL_STENCIL_TEST);
}

void ct_run(void)
{
    const int two = ct_has("GL_EXT_stencil_two_side"), ati = ct_has("GL_ATI_separate_stencil"),
              wrap = ct_has("GL_EXT_stencil_wrap");
    GLint bits = 0;
    glGetIntegerv(GL_STENCIL_BITS, &bits);
    active_face = (void (*)(GLenum))ct_proc("glActiveStencilFaceEXT");
    func_sep = (void (*)(GLenum, GLenum, GLint, GLuint))ct_proc("glStencilFuncSeparateATI");
    op_sep = (void (*)(GLenum, GLenum, GLenum, GLenum))ct_proc("glStencilOpSeparateATI");
    if (!bits || !wrap || (!two && !ati) || (two && !active_face) || (ati && (!func_sep || !op_sep))) {
        ct_log("CT-SKIP no stencil bits, GL_EXT_stencil_wrap, or two-sided/separate stencil");
        return;
    }
    if (two) {
        scene();
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glEnable(GL_STENCIL_TEST);
        glEnable(GL_STENCIL_TEST_TWO_SIDE_EXT);
        active_face(GL_BACK);
        glStencilOp(GL_KEEP, GL_KEEP, GL_DECR_WRAP_EXT);
        glStencilFunc(GL_ALWAYS, 0, 0xFF);
        active_face(GL_FRONT);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INCR_WRAP_EXT);
        glStencilFunc(GL_ALWAYS, 0, 0xFF);
        box(0.2f, -1.0f, 0.4f, 2.6f, 0.8f, 1.6f);
        glDisable(GL_STENCIL_TEST_TWO_SIDE_EXT);
        glDepthMask(GL_TRUE);
        shade_where_stencil();
        ct_frame("t59_0");
    } else
        ct_log("CT-SKIP-FRAME t59_0 no GL_EXT_stencil_two_side");     /* (the R300 and R400 families: ATI's only) */
    if (ati) {
        scene();
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glEnable(GL_STENCIL_TEST);
        func_sep(GL_ALWAYS, GL_ALWAYS, 0, 0xFF);
        op_sep(GL_FRONT, GL_KEEP, GL_KEEP, GL_INCR_WRAP_EXT);
        op_sep(GL_BACK, GL_KEEP, GL_KEEP, GL_DECR_WRAP_EXT);
        box(0.2f, -1.0f, 0.4f, 2.6f, 0.8f, 1.6f);
        glDepthMask(GL_TRUE);
        shade_where_stencil();
        ct_frame("t59_1");
    } else
        ct_log("CT-SKIP-FRAME t59_1 no GL_ATI_separate_stencil");
}
