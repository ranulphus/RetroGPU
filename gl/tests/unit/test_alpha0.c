/* test_alpha0.c - the alpha test a back end draws (raster.c's dgl_alpha_test_eff; docs/backend-interface.md,
 * "Alpha-0 fragments"): GL_GREATER 0 only where a source alpha of 0 changes nothing by GL's rules and discarding the
 * fragment loses nothing else; the application's own test as it is. */
#include "unit.h"
#include "../../src/gl/gl_state.h"

static GLenum f;
static GLfloat r;

/* The implicit test: on, GL_GREATER, 0 */
static int implicit(void)
{
    f = GL_NEVER, r = -1;
    return dgl_alpha_test_eff(&f, &r) && f == GL_GREATER && r == 0.0f;
}

/* No test at all (the application's off) */
static int none(void)
{
    return !dgl_alpha_test_eff(&f, &r);
}

void unit_run(void)
{
    dgl_gl_reset();
    CHECK(none());                                      /* (blending off) */
    CHECK(f == GL_ALWAYS);                              /* (the application's function, as before) */
    glEnable(GL_BLEND);
    CHECK(none());                                      /* (GL_ONE, GL_ZERO) */
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    CHECK(dgl_gl.dirty & DGL_DIRTY_RASTER);
    CHECK(implicit());
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    CHECK(implicit());
    glBlendFunc(GL_ONE, GL_ONE);
    CHECK(none());
    glBlendFunc(GL_SRC_ALPHA, GL_ZERO);                 /* (alpha 0 writes black) */
    CHECK(none());
    glBlendFunc(GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA);
    CHECK(none());
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    /* Depth: written only with the test on and the mask true */
    glEnable(GL_DEPTH_TEST);
    CHECK(none());
    glDepthMask(GL_FALSE);
    CHECK(implicit());
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    CHECK(implicit());

    /* The application's own test: as it is (GL_ALWAYS is no test) */
    glEnable(GL_ALPHA_TEST);
    glAlphaFunc(GL_GEQUAL, 0.5f);
    CHECK(dgl_alpha_test_eff(&f, &r) && f == GL_GEQUAL && r == 0.5f);
    glAlphaFunc(GL_LESS, 0.5f);
    CHECK(dgl_alpha_test_eff(&f, &r) && f == GL_LESS && r == 0.5f);
    glAlphaFunc(GL_ALWAYS, 0.25f);
    CHECK(implicit());
    glDisable(GL_BLEND);
    CHECK(dgl_alpha_test_eff(&f, &r) && f == GL_ALWAYS && r == 0.25f);
    glEnable(GL_BLEND);
    glDisable(GL_ALPHA_TEST);
    glAlphaFunc(GL_ALWAYS, 0);

    /* Stencil: only where nothing is written */
    glEnable(GL_STENCIL_TEST);
    CHECK(implicit());                                  /* (every operation GL_KEEP) */
    glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
    CHECK(none());
    glStencilMask(0);
    CHECK(implicit());
    glStencilMask(~0u);
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    dgl_gl.stencil_bzpass = GL_REPLACE;                 /* (the back face's own, ATI_separate_stencil's) */
    CHECK(none());
    dgl_gl.stencil_bzpass = GL_KEEP;
    dgl_gl.stencil_two_side = 1, dgl_gl.stencil_ezfail = GL_ZERO;   /* (EXT_stencil_two_side's back face) */
    CHECK(none());
    dgl_gl.stencil_two_side = 0;
    CHECK(implicit());
    dgl_gl.stencil_ezfail = GL_KEEP;
    glStencilOp(GL_INCR, GL_KEEP, GL_KEEP);
    glDisable(GL_STENCIL_TEST);
    CHECK(implicit());                                  /* (no stencil test: no operation) */
    glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);

    /* An occlusion query counting, alpha to one */
    dgl_query_active = 1;
    CHECK(none());
    dgl_query_active = 0;
    glEnable(GL_SAMPLE_ALPHA_TO_ONE_ARB);
    CHECK(none());
    glDisable(GL_MULTISAMPLE_ARB);
    CHECK(implicit());
    glEnable(GL_MULTISAMPLE_ARB);
    glDisable(GL_SAMPLE_ALPHA_TO_ONE_ARB);
    CHECK(implicit());
    CHECK(glGetError() == GL_NO_ERROR);
}
