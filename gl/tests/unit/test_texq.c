/* test_texq.c - glTexCoord4's q divided at each pixel (gl/src/gl/texq.c): from immediate mode (glTexCoord4f,
 * glMultiTexCoord4fARB), glArrayElement, arrays of four (glDrawArrays, glDrawElements) and display lists, a draw whose
 * q varies on a textured unit reaches the triangle sink with that unit in tex_proj, its coordinates undivided (through
 * the texture matrix) and q in dgl_cvtx.q / q1, and goes to neither the tnl nor the fast hook; a q the same at every
 * vertex, a unit without a texture or with texture generation, or a back end that takes no q keep the old way (the
 * coordinates divided at the vertices); dgl_texq_fold's division and weight. */
#include "unit.h"
#include "../../src/gl/gl_state.h"
#include "../../src/gl/gl_draw.h"
#include "../../src/backend/backend.h"
#include "../../src/dgl/dgl.h"
#include <string.h>

/* ext.c's units and caps (glMultiTexCoord4fARB) from a back end of two units */
static void caps(dgl_caps *c) { c->texture_units = 2; c->q_rhw = 1; }
static dgl_backend be = { .name = "test", .caps = caps };
const dgl_backend *dgl_be = &be;
const rg_device *dgl_dev;

/* lists.c's calls into progdraw.c, which these tests don't link (test_lists.c's stand-ins) */
void *dgl_prog_snapshot_imm(int count) { (void)count; return NULL; }
void *dgl_prog_snapshot_arrays(GLint lo, GLint hi) { (void)lo, (void)hi; return NULL; }
void dgl_prog_imm_use(const void *snap, int n) { (void)snap, (void)n; }
void dgl_prog_imm_done(void) {}

static dgl_cvtx got[12];
static unsigned got_proj;
static int ngot, ntnl, nfast;

static void on_tri(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *p)
{
    (void)p;
    if (ngot + 3 <= 12)
        got[ngot] = *a, got[ngot + 1] = *b, got[ngot + 2] = *c;
    ngot += 3;
    got_proj = dgl_gl.tex_proj;
}
static int on_tnl(GLenum m, GLsizei n, const GLint *i, GLint f) { (void)m, (void)n, (void)i, (void)f; ntnl++; return 0; }
static int on_fast(GLenum m, GLsizei n, const GLint *i, GLint f) { (void)m, (void)n, (void)i, (void)f; nfast++; return 0; }

static void reset_sink(void)
{
    ngot = ntnl = nfast = 0;
    got_proj = 0;
}

/* A context whose back end takes q (texq_ok: proj_tex or q_rhw) or not; unit 0 textured */
static void context(int texq_ok)
{
    dgl_gl_reset();
    dgl_gl_set_window(640, 480);
    dgl_gl.texq_ok = texq_ok;                   /* (context.c's, from the caps) */
    dgl_gl.texture_2d = 1;
    memset(&dgl_sink, 0, sizeof dgl_sink);
    dgl_sink.triangle = on_tri;
    dgl_sink.tnl = on_tnl, dgl_sink.tnl_imm = 1;
    dgl_sink.fast = on_fast;
    reset_sink();
}

static const float qv[3] = { 1.0f, 0.5f, 0.25f }, sv[3] = { 0.0f, 3.0f, 1.0f }, tv[3] = { 0.0f, 1.0f, 2.0f };

static void imm_tri(int multi, const float *q)
{
    int k;
    glBegin(GL_TRIANGLES);
    for (k = 0; k < 3; k++) {
        if (multi)
            glMultiTexCoord4fARB(GL_TEXTURE0_ARB, sv[k] * q[k], tv[k] * q[k], 0.0f, q[k]);
        else
            glTexCoord4f(sv[k] * q[k], tv[k] * q[k], 0.0f, q[k]);
        glVertex3f((float)k, (float)(k & 1), 0.0f);
    }
    glEnd();
}

/* The sink's triangle has the coordinates as given (s q, t q, q) undivided, unit 0 projective */
static int undivided(const float *q)
{
    int k, ok = ngot == 3 && (got_proj & 1u) && ntnl == 0 && nfast == 0;
    for (k = 0; ok && k < 3; k++)
        ok = fabsf(got[k].s - sv[k] * q[k]) < 1e-6f && fabsf(got[k].t - tv[k] * q[k]) < 1e-6f &&
             fabsf(got[k].q - q[k]) < 1e-6f;
    return ok;
}

/* ... or divided at the vertices (the old way), with the fast and tnl hooks asked first */
static int divided(void)
{
    int k, ok = ngot == 3 && !(got_proj & 1u) && nfast == 1;
    for (k = 0; ok && k < 3; k++)
        ok = fabsf(got[k].s - sv[k]) < 1e-6f && fabsf(got[k].t - tv[k]) < 1e-6f;
    return ok;
}

static void immediate(void)
{
    static const float same[3] = { 2.0f, 2.0f, 2.0f };
    context(1);
    imm_tri(0, qv);                             /* (the first q other than 1 mid-primitive: the vertices before, 1) */
    CHECK(undivided(qv));
    CHECK(dgl_gl.tex_vq == 1u && (dgl_gl.proj_ok & 2));
    reset_sink();
    imm_tri(0, same);                           /* (a q the same everywhere: exact divided, the old paths) */
    CHECK(divided() && dgl_gl.tex_vq == 0);
    reset_sink();
    imm_tri(1, qv);
    CHECK(undivided(qv));
    /* no texture on the unit: q doesn't matter */
    reset_sink();
    dgl_gl.texture_2d = 0;
    imm_tri(0, qv);
    CHECK(ngot == 3 && !(got_proj & 1u) && nfast == 1);
    dgl_gl.texture_2d = 1;
    /* through a texture matrix: (s, t, r, q) as given times it */
    reset_sink();
    glMatrixMode(GL_TEXTURE);
    glTranslatef(0.25f, 0.5f, 0.0f);
    glScalef(2.0f, 1.0f, 1.0f);
    glMatrixMode(GL_MODELVIEW);
    imm_tri(0, qv);
    CHECK(ngot == 3 && (got_proj & 1u));
    {
        int k, ok = 1;
        for (k = 0; k < 3; k++)
            ok &= fabsf(got[k].s - (2.0f * sv[k] * qv[k] + 0.25f * qv[k])) < 1e-6f &&
                  fabsf(got[k].t - (tv[k] * qv[k] + 0.5f * qv[k])) < 1e-6f && fabsf(got[k].q - qv[k]) < 1e-6f;
        CHECK(ok);
    }
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    /* texture generation on the unit: its old way */
    reset_sink();
    dgl_gl.texgen_on[0] = 1;
    imm_tri(0, qv);
    CHECK(ngot == 3 && !(got_proj & 1u));
    dgl_gl.texgen_on[0] = 0;
}

static void not_taken(void)
{
    context(0);                                 /* (a back end without proj_tex or q_rhw) */
    imm_tri(0, qv);
    CHECK(divided() && !(dgl_gl.proj_ok & 2));
}

static float arr_pos[3][3], arr_tc[3][4];

static void arrays(void)
{
    static const GLushort idx[3] = { 0, 1, 2 };
    int k;
    context(1);
    for (k = 0; k < 3; k++) {
        arr_pos[k][0] = (float)k, arr_pos[k][1] = (float)(k & 1), arr_pos[k][2] = 0.0f;
        arr_tc[k][0] = sv[k] * qv[k], arr_tc[k][1] = tv[k] * qv[k], arr_tc[k][2] = 0.0f, arr_tc[k][3] = qv[k];
    }
    glVertexPointer(3, GL_FLOAT, 0, arr_pos);
    glTexCoordPointer(4, GL_FLOAT, 0, arr_tc);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(undivided(qv));
    reset_sink();
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, idx);
    CHECK(undivided(qv));
    reset_sink();
    glBegin(GL_TRIANGLES);
    for (k = 0; k < 3; k++)
        glArrayElement(k);
    glEnd();
    CHECK(undivided(qv));
    /* q 1 everywhere: the arrays' old way */
    for (k = 0; k < 3; k++)
        arr_tc[k][0] = sv[k], arr_tc[k][1] = tv[k], arr_tc[k][3] = 1.0f;
    reset_sink();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(divided() && dgl_gl.tex_vq == 0);
    /* a list recorded from an array of four whose q is 2 everywhere: its vertices divided by it (exact), the old way */
    for (k = 0; k < 3; k++)
        arr_tc[k][0] = 2.0f * sv[k], arr_tc[k][1] = 2.0f * tv[k], arr_tc[k][3] = 2.0f;
    glNewList(1, GL_COMPILE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glEndList();
    for (k = 0; k < 3; k++)
        arr_tc[k][0] = sv[k] * qv[k], arr_tc[k][1] = tv[k] * qv[k], arr_tc[k][3] = qv[k];
    glNewList(2, GL_COMPILE);
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, idx);
    glEndList();
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    reset_sink();
    glCallList(1);
    CHECK(divided());
    reset_sink();
    glCallList(2);
    CHECK(undivided(qv));
}

static void lists(void)
{
    context(1);
    glNewList(1, GL_COMPILE);
    imm_tri(0, qv);
    glEndList();
    CHECK(ngot == 0);
    glTexCoord4f(9.0f, 9.0f, 0.0f, 3.0f);       /* (the current coordinates after: the list keeps its own) */
    glCallList(1);
    CHECK(undivided(qv));
}

static void fold(void)
{
    dgl_cvtx c;
    float w;
    context(1);
    memset(&c, 0, sizeof c);
    dgl_gl.tex_proj = 1u;
    c.s = 2.0f, c.t = -1.0f, c.tr = 0.5f, c.q = -4.0f;
    w = dgl_texq_fold(&c);                      /* (one unit: its q's magnitude weighs, the coordinates divided) */
    CHECK_NEAR(w, 4.0, 0);
    CHECK_NEAR(c.s, -0.5, 1e-7);
    CHECK_NEAR(c.t, 0.25, 1e-7);
    CHECK_NEAR(c.tr, -0.125, 1e-7);
    dgl_gl.texture_2d1 = 1;                     /* (both units drawn: unit 0's q weighs; unit 1 divided by its own) */
    dgl_gl.tex_proj = 3u;
    c.s = 1.0f, c.q = 2.0f, c.s1 = 3.0f, c.q1 = 3.0f;
    w = dgl_texq_fold(&c);
    CHECK_NEAR(w, 2.0, 0);
    CHECK_NEAR(c.s, 0.5, 1e-7);
    CHECK_NEAR(c.s1, 1.0, 1e-7);
    dgl_gl.texture_2d = 0;                      /* (unit 1 alone: its q weighs) */
    dgl_gl.tex_proj = 2u;
    c.s1 = 3.0f, c.q1 = 1.5f;
    w = dgl_texq_fold(&c);
    CHECK_NEAR(w, 1.5, 0);
    CHECK_NEAR(c.s1, 2.0, 1e-7);
    c.q1 = 0.0f, c.s1 = 5.0f;                   /* (q 0: nothing divided, weight 1) */
    w = dgl_texq_fold(&c);
    CHECK_NEAR(w, 1.0, 0);
    CHECK_NEAR(c.s1, 5.0, 0);
    dgl_gl.tex_proj = 0;
}

void unit_run(void)
{
    immediate();
    not_taken();
    arrays();
    lists();
    fold();
}
