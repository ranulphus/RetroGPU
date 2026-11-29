/* t45: more of the stencil, and 24-bit depth (X5a.3: the G400 family's Z24 with an 8-bit stencil). Where the
 * context has fewer than 8 stencil bits or 24 depth bits it skips itself.
 *
 * t45_0, all of it GL's rules:
 * - a GL_NEVER depth test with a depth-fail operation (INCR, twice): the stencil counts, and no colour or depth is
 *   written (the Matrox engine has no "never": DOS-GL emulates it);
 * - saturation: 254 incremented three times stays 255, 1 decremented three times stays 0;
 * - depth closer than a 16-bit step but 33 of 24 bits: the nearer quad wins only at 24 bits;
 * - clears by plane: a stencil-only clear keeps the depth, a depth-only clear keeps the stencil.
 * t45_1, the order of the alpha test and the stencil's operations: GL runs the alpha test first, so a fragment it
 * rejects changes no stencil, through a failed stencil test (left) or a failed depth test (right). Kept apart because
 * a chip may not follow GL here (unmeasured on the G400 when written). */
#include "ct.h"

static void quad(float x0, float y0, float x1, float y1, float z)
{
    glBegin(GL_QUADS);
    glVertex3f(x0, y0, z); glVertex3f(x1, y0, z); glVertex3f(x1, y1, z); glVertex3f(x0, y1, z);
    glEnd();
}

/* A white quad whose alpha runs from 0 at x0 to 1 at x1. */
static void ramp(float x0, float y0, float x1, float y1, float z)
{
    glBegin(GL_QUADS);
    glColor4f(1, 1, 1, 0); glVertex3f(x0, y0, z);
    glColor4f(1, 1, 1, 1); glVertex3f(x1, y0, z);
    glColor4f(1, 1, 1, 1); glVertex3f(x1, y1, z);
    glColor4f(1, 1, 1, 0); glVertex3f(x0, y1, z);
    glEnd();
}

static void show(GLint ref, float r, float g, float b, float x0, float y0, float x1, float y1)
{
    glStencilFunc(GL_EQUAL, ref, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glColor3f(r, g, b);
    quad(x0, y0, x1, y1, 0);
}

void ct_run(void)
{
    int i;
    GLint sbits = 0, dbits = 0;
    glGetIntegerv(GL_STENCIL_BITS, &sbits);
    glGetIntegerv(GL_DEPTH_BITS, &dbits);
    if (sbits < 8 || dbits < 24) {
        ct_log("CT-SKIP %d stencil bits, %d depth bits", (int)sbits, (int)dbits);
        return;
    }
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, 640, 0, 480, -1, 1);             /* (window depth = (1 - z) / 2: a larger z is nearer) */
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.1f, 0.1f, 0.1f, 1);
    glClearStencil(0);
    glClearDepth(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    /* A (top left): GL_NEVER, its depth failures counted twice; then green (the green channel alone, so a red that
       leaked through stays visible) where the count is 2, and blue at mid depth over the whole area: drawn
       everywhere unless the GL_NEVER quads wrote depth. */
    glEnable(GL_STENCIL_TEST);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_NEVER);
    glStencilFunc(GL_ALWAYS, 0, 0xFF);
    glStencilOp(GL_KEEP, GL_INCR, GL_KEEP);
    glColor3f(0.9f, 0.1f, 0.1f);
    for (i = 0; i < 2; i++) {
        glBegin(GL_TRIANGLES);
        glVertex3f(40, 280, 0.9f); glVertex3f(280, 300, 0.9f); glVertex3f(150, 450, 0.9f);
        glEnd();
    }
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);
    glColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_FALSE);
    show(2, 0, 0.9f, 0, 20, 260, 300, 470);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_DEPTH_TEST);
    glColorMask(GL_FALSE, GL_FALSE, GL_TRUE, GL_FALSE);
    glColor3f(0, 0, 0.8f);
    quad(20, 260, 300, 470, 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDisable(GL_DEPTH_TEST);

    /* B (top right): saturation, left half 254 + 3 INCR = 255 (magenta), right half 1 + 3 DECR = 0 (orange). */
    glEnable(GL_STENCIL_TEST);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glStencilFunc(GL_ALWAYS, 254, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    quad(360, 280, 480, 440, 0);
    glStencilFunc(GL_ALWAYS, 1, 0xFF);
    quad(480, 280, 600, 440, 0);
    glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
    for (i = 0; i < 3; i++)
        quad(360, 280, 480, 440, 0);
    glStencilOp(GL_KEEP, GL_KEEP, GL_DECR);
    for (i = 0; i < 3; i++)
        quad(480, 280, 600, 440, 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    show(255, 0.9f, 0.2f, 0.8f, 340, 260, 620, 460);
    show(0, 0.9f, 0.6f, 0.1f, 480, 280, 600, 440);
    glDisable(GL_STENCIL_TEST);

    /* C (bottom left): red at window depth 0.25, then green 0.000002 nearer (a seventh of a 16-bit step, 33 steps
       of 24 bits): green wins at 24 bits. */
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glColor3f(0.9f, 0.1f, 0.1f);
    quad(40, 40, 280, 200, 0.5f);
    glColor3f(0.1f, 0.9f, 0.1f);
    quad(60, 60, 260, 180, 0.500004f);

    /* D (bottom right): a depth-only occluder; a stencil-only clear; white behind it (a hole where the occluder's
       depth survived); then a stencil strip, a depth-only clear, and yellow where the strip survived. */
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    quad(380, 60, 580, 180, 0.8f);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClear(GL_STENCIL_BUFFER_BIT);
    glColor3f(0.9f, 0.9f, 0.9f);
    quad(340, 20, 620, 220, 0);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_STENCIL_TEST);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glStencilFunc(GL_ALWAYS, 7, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    quad(340, 100, 620, 140, 0);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    show(7, 0.9f, 0.9f, 0.1f, 340, 20, 620, 220);
    glDisable(GL_STENCIL_TEST);
    ct_frame("t45_0");

    /* t45_1: the alpha test first. Left: stencil test NEVER, its failures REPLACE 3, through an alpha ramp whose
       left half the alpha test rejects; right: an occluder, then the ramp behind it, its depth failures REPLACE 4.
       Shown: 3 yellow, 4 cyan, 0 dark blue. */
    glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GREATER, 0.5f);
    glEnable(GL_STENCIL_TEST);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glStencilFunc(GL_NEVER, 3, 0xFF);
    glStencilOp(GL_REPLACE, GL_KEEP, GL_KEEP);
    ramp(20, 140, 300, 340, 0);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glStencilFunc(GL_ALWAYS, 4, 0xFF);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    glColor4f(1, 1, 1, 1);
    quad(340, 140, 620, 340, 0.8f);
    glStencilOp(GL_KEEP, GL_REPLACE, GL_KEEP);
    ramp(340, 140, 620, 340, 0);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_ALPHA_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    show(3, 0.9f, 0.9f, 0.1f, 10, 130, 310, 350);
    show(4, 0.1f, 0.9f, 0.9f, 330, 130, 630, 350);
    show(0, 0.1f, 0.1f, 0.5f, 10, 130, 630, 350);
    glDisable(GL_STENCIL_TEST);
    ct_frame("t45_1");
}
