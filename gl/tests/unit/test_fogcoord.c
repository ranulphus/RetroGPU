/* test_fogcoord.c - GL_EXT_fog_coord (gl/src/gl/fogcoord.c): its state, its names refused where the context doesn't
 * offer it, the queries fogcoord.c answers for get.c; each vertex's coordinate in eye_d (the distance every back end
 * fogs by) from immediate mode, arrays of floats and of doubles, a buffer object, elements, glArrayElement and display
 * lists, while the source is the coordinate and fog is on, and -z_eye otherwise; such draws given to neither a card's
 * transform engine (tnl) nor a fast path; the fixed-function vertex program's fog output the coordinate too; and
 * glPushAttrib's GL_FOG_BIT. */
#include "unit.h"
#include "../../src/gl/gl_state.h"
#include "../../src/gl/gl_draw.h"
#include "../../src/gl/gl_prog.h"
#include <string.h>

/* lists.c's calls into progdraw.c, which these tests don't link (test_lists.c's stand-ins) */
void *dgl_prog_snapshot_imm(int count) { (void)count; return NULL; }
void *dgl_prog_snapshot_arrays(GLint lo, GLint hi) { (void)lo, (void)hi; return NULL; }
void dgl_prog_imm_use(const void *snap, int n) { (void)snap, (void)n; }
void dgl_prog_imm_done(void) {}

static float eye[64];
static int neye, ntnl, nfast;

static void on_tri(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *p)
{
    (void)p;
    if (neye + 3 <= 64)
        eye[neye] = a->eye_d, eye[neye + 1] = b->eye_d, eye[neye + 2] = c->eye_d;
    neye += 3;
}
static int on_tnl(GLenum m, GLsizei n, const GLint *i, GLint f) { (void)m, (void)n, (void)i, (void)f; ntnl++; return 0; }
static int on_fast(GLenum m, GLsizei n, const GLint *i, GLint f) { (void)m, (void)n, (void)i, (void)f; nfast++; return 0; }

static void reset_sink(void)
{
    memset(&dgl_sink, 0, sizeof dgl_sink);
    dgl_sink.triangle = on_tri;
    dgl_sink.tnl = on_tnl, dgl_sink.tnl_imm = 1;
    dgl_sink.fast = on_fast;
    dgl_prog_imm = dgl_fogc_keep;               /* (progdraw.c's keep_imm hands each vertex to it first) */
    neye = ntnl = nfast = 0;
}

static int same3(float a, float b, float c)
{
    return neye == 3 && fabsf(eye[0] - a) < 1e-6f && fabsf(eye[1] - b) < 1e-6f && fabsf(eye[2] - c) < 1e-6f;
}

static void context(int offered)
{
    dgl_gl_reset();
    dgl_gl_set_window(640, 480);
    dgl_gl.ext_fogc = offered;                  /* (context.c's, from the caps) */
    dgl_gl.ext_d79 = DGL_X_VP;
    dgl_imm_keep_now();
    reset_sink();
}

static void imm_tri(float f0, float f1, float f2)
{
    glBegin(GL_TRIANGLES);
    glFogCoordfEXT(f0); glVertex3f(0, 0, -1);
    glFogCoordfEXT(f1); glVertex3f(1, 0, -2);
    glFogCoordfEXT(f2); glVertex3f(0, 1, -3);
    glEnd();
}

static void not_offered(void)
{
    double v[4];
    context(0);
    CHECK(dgl_gl.fog_src == GL_FRAGMENT_DEPTH_EXT && dgl_gl.cur_fogc == 0.0f);
    CHECK(dgl_gl.fca.size == 1 && dgl_gl.fca.type == GL_FLOAT && !dgl_gl.fca.enabled);
    glGetError();
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);
    CHECK(glGetError() == GL_INVALID_ENUM && dgl_gl.fog_src == GL_FRAGMENT_DEPTH_EXT);
    glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    CHECK(glGetError() == GL_INVALID_ENUM && !dgl_gl.fca.enabled);
    CHECK(glIsEnabled(GL_FOG_COORDINATE_ARRAY_EXT) == GL_FALSE && glGetError() == GL_INVALID_ENUM);
    CHECK(dgl_fogc_query(GL_FOG_COORDINATE_SOURCE_EXT, v) == 0);
    CHECK(dgl_fogc_query(GL_ATTRIB_STACK_DEPTH, v) == 1 && v[0] == 0);
}

static void state(void)
{
    double v[4];
    context(1);
    CHECK(dgl_fogc_query(GL_FOG_COORDINATE_SOURCE_EXT, v) == 1 && v[0] == GL_FRAGMENT_DEPTH_EXT);
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);
    CHECK(glGetError() == GL_NO_ERROR && dgl_fogc_query(GL_FOG_COORDINATE_SOURCE_EXT, v) == 1 &&
          v[0] == GL_FOG_COORDINATE_EXT);
    CHECK(dgl_imm_keep);                        /* (immediate mode keeps the coordinates while it is the source) */
    CHECK(!dgl_gl.fogc_live);                   /* (fog off) */
    glEnable(GL_FOG);
    CHECK(dgl_gl.fogc_live);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    CHECK(glGetError() == GL_NO_ERROR && !dgl_gl.fogc_live);     /* (a vertex program writes its own) */
    glDisable(GL_VERTEX_PROGRAM_ARB);
    CHECK(dgl_gl.fogc_live);
    glFogf(GL_FOG_COORDINATE_SOURCE_EXT, (GLfloat)GL_LINEAR);
    CHECK(glGetError() == GL_INVALID_ENUM && dgl_gl.fog_src == GL_FOG_COORDINATE_EXT);
    {
        const GLint src = GL_FRAGMENT_DEPTH_EXT;
        glFogiv(GL_FOG_COORDINATE_SOURCE_EXT, &src);
        CHECK(dgl_gl.fog_src == GL_FRAGMENT_DEPTH_EXT && !dgl_gl.fogc_live && !dgl_imm_keep);
    }
    glFogCoordfEXT(0.5f);
    CHECK(dgl_fogc_query(GL_CURRENT_FOG_COORDINATE_EXT, v) == 1 && v[0] == 0.5);
    { const GLfloat f = 0.25f; glFogCoordfvEXT(&f); CHECK(dgl_gl.cur_fogc == 0.25f); }
    glFogCoorddEXT(-1.5); CHECK(dgl_gl.cur_fogc == -1.5f);
    { const GLdouble d = 3.0; glFogCoorddvEXT(&d); CHECK(dgl_gl.cur_fogc == 3.0f); }
    glFogCoordPointerEXT(GL_INT, 0, NULL);
    CHECK(glGetError() == GL_INVALID_ENUM && dgl_gl.fca.type == GL_FLOAT);
    glFogCoordPointerEXT(GL_FLOAT, -4, NULL);
    CHECK(glGetError() == GL_INVALID_VALUE);
    {
        static const GLdouble d[4] = { 0 };
        glFogCoordPointerEXT(GL_DOUBLE, 16, d);
        CHECK(dgl_gl.fca.ptr == d && dgl_fogc_query(GL_FOG_COORDINATE_ARRAY_TYPE_EXT, v) == 1 && v[0] == GL_DOUBLE);
        CHECK(dgl_fogc_query(GL_FOG_COORDINATE_ARRAY_STRIDE_EXT, v) == 1 && v[0] == 16);
    }
    glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    CHECK(glGetError() == GL_NO_ERROR && glIsEnabled(GL_FOG_COORDINATE_ARRAY_EXT) == GL_TRUE);
    CHECK(dgl_fogc_query(GL_FOG_COORDINATE_ARRAY_EXT, v) == 1 && v[0] == 1);
    glDisableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    CHECK(glIsEnabled(GL_FOG_COORDINATE_ARRAY_EXT) == GL_FALSE);
}

/* Each vertex's distance: the coordinate (as given, sign too), or -z_eye; the engine and fast hooks left out */
static void drawing(void)
{
    static const GLfloat pos[6][3] = { { 0, 0, -1 }, { 1, 0, -2 }, { 0, 1, -3 }, { 1, 1, -4 }, { 2, 0, -5 },
                                       { 2, 1, -6 } };
    static const GLfloat ff[6] = { 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f };
    static const GLdouble fd[6][2] = { { 1, 9 }, { 2, 9 }, { 3, 9 }, { 4, 9 }, { 5, 9 }, { 6, 9 } };
    static const GLushort idx[3] = { 5, 0, 3 };
    GLuint buf;
    int k;
    context(1);
    /* fog by depth: -z_eye, the engine's and fast path's as before */
    glEnable(GL_FOG);
    imm_tri(0.25f, -0.5f, 2.0f);
    CHECK(same3(1, 2, 3) && ntnl == 1);
    /* the coordinate: as given, sign too; neither the engine nor the fast path */
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);
    reset_sink();
    imm_tri(0.25f, -0.5f, 2.0f);
    CHECK(same3(0.25f, -0.5f, 2.0f) && ntnl == 0 && nfast == 0);
    /* arrays: of floats (drawn and by element), of doubles with a stride, off (the current coordinate) */
    glVertexPointer(3, GL_FLOAT, 0, pos);
    glEnableClientState(GL_VERTEX_ARRAY);
    glFogCoordPointerEXT(GL_FLOAT, 0, ff);
    glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    reset_sink();
    glDrawArrays(GL_TRIANGLES, 1, 3);
    CHECK(same3(0.2f, 0.3f, 0.4f) && ntnl == 0 && nfast == 0);
    reset_sink();
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, idx);
    CHECK(same3(0.6f, 0.1f, 0.4f));
    reset_sink();
    glBegin(GL_TRIANGLES);
    glArrayElement(4); glArrayElement(2); glArrayElement(0);
    glEnd();
    CHECK(same3(0.5f, 0.3f, 0.1f) && dgl_gl.cur_fogc == 0.1f);
    glFogCoordPointerEXT(GL_DOUBLE, (GLsizei)sizeof fd[0], fd);
    reset_sink();
    glDrawArrays(GL_TRIANGLES, 3, 3);
    CHECK(same3(4, 5, 6));
    glDisableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    glFogCoordfEXT(0.75f);
    reset_sink();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(same3(0.75f, 0.75f, 0.75f));
    /* a buffer object's array (an offset into it), and the binding queried */
    glGenBuffersARB(1, &buf);
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, buf);
    glBufferDataARB(GL_ARRAY_BUFFER_ARB, (GLsizeiptrARB)sizeof ff, ff, GL_STATIC_DRAW_ARB);
    glFogCoordPointerEXT(GL_FLOAT, 0, (const GLvoid *)(2 * sizeof(float)));
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
    glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    reset_sink();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(same3(0.3f, 0.4f, 0.5f));
    {
        double v[1];
        CHECK(dgl_fogc_query(GL_FOG_COORDINATE_ARRAY_BUFFER_BINDING_ARB, v) == 1 && v[0] == buf);
    }
    glDeleteBuffersARB(1, &buf);
    CHECK(dgl_gl.fca.buf == NULL);              /* (the arrays let go of a deleted buffer) */
    glDisableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    /* fog off again: the depth, the engine's and fast path's */
    glDisable(GL_FOG);
    reset_sink();
    glDrawArrays(GL_TRIANGLES, 0, 3);
    CHECK(ntnl == 1 && nfast == 1);
    for (k = 0; k < 3 && k < neye; k++)
        CHECK(eye[k] == 0.0f);                  /* (no fog: no distance made) */
}

/* Display lists: an immediate primitive's coordinates and an indexed draw's over vertices past its index count, kept
 * through the current coordinate and the array changing; compiled while the source is the depth */
static void lists(void)
{
    static GLfloat pos[100][3], ff[100];
    static const GLushort idx[3] = { 0, 99, 50 };
    GLuint l;
    int k;
    context(1);
    for (k = 0; k < 100; k++)
        pos[k][0] = (float)k, pos[k][1] = 0, pos[k][2] = -1, ff[k] = (float)k / 100;
    l = glGenLists(2);
    glNewList(l, GL_COMPILE);
    imm_tri(0.125f, 0.25f, 0.375f);
    glEndList();
    glVertexPointer(3, GL_FLOAT, 0, pos);
    glEnableClientState(GL_VERTEX_ARRAY);
    glFogCoordPointerEXT(GL_FLOAT, 0, ff);
    glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    glNewList(l + 1, GL_COMPILE);
    glDrawElements(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, idx);
    glEndList();
    for (k = 0; k < 100; k++)
        ff[k] = -1;
    glFogCoordfEXT(9);
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);
    glEnable(GL_FOG);
    reset_sink();
    glCallList(l);
    CHECK(same3(0.125f, 0.25f, 0.375f));
    reset_sink();
    glCallList(l + 1);
    CHECK(same3(0.0f, 0.99f, 0.5f));
    /* immediate mode after a list: its own coordinates again */
    reset_sink();
    imm_tri(1, 2, 3);
    CHECK(same3(1, 2, 3));
    glDeleteLists(l, 2);
}

/* GL_FOG_BIT: pushed and popped back; the stack's depth, overflow and underflow */
static void attrib(void)
{
    static const GLfloat red[4] = { 1, 0, 0, 1 };
    double v[1];
    int k;
    context(1);
    glEnable(GL_FOG);
    glFogi(GL_FOG_MODE, GL_LINEAR);
    glFogf(GL_FOG_START, 2), glFogf(GL_FOG_END, 7);
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);
    glPushAttrib(GL_FOG_BIT);
    CHECK(dgl_fogc_query(GL_ATTRIB_STACK_DEPTH, v) == 1 && v[0] == 1);
    glDisable(GL_FOG);
    glFogi(GL_FOG_MODE, GL_EXP2);
    glFogf(GL_FOG_START, 0), glFogf(GL_FOG_END, 1), glFogf(GL_FOG_DENSITY, 0.5f);
    glFogfv(GL_FOG_COLOR, red);
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FRAGMENT_DEPTH_EXT);
    CHECK(!dgl_gl.fogc_live);
    glPopAttrib();
    CHECK(dgl_gl.fog && dgl_gl.fog_mode == GL_LINEAR && dgl_gl.fog_start == 2 && dgl_gl.fog_end == 7);
    CHECK(dgl_gl.fog_density == 1.0f && dgl_gl.fog_color[0] == 0.0f);
    CHECK(dgl_gl.fog_src == GL_FOG_COORDINATE_EXT && dgl_gl.fogc_live && dgl_imm_keep);
    CHECK(glGetError() == GL_NO_ERROR);
    glPopAttrib();
    CHECK(glGetError() == GL_STACK_UNDERFLOW);
    for (k = 0; k < 16; k++)
        glPushAttrib(GL_ALL_ATTRIB_BITS);
    CHECK(glGetError() == GL_NO_ERROR);
    glPushAttrib(GL_FOG_BIT);
    CHECK(glGetError() == GL_STACK_OVERFLOW);
    for (k = 0; k < 16; k++)
        glPopAttrib();
    CHECK(glGetError() == GL_NO_ERROR && dgl_fogc_query(GL_ATTRIB_STACK_DEPTH, v) == 1 && v[0] == 0);
}

/* The fixed function's vertex program (progff.c): its fog output the vertex's coordinate, as vertex.c's eye_d */
static void program(void)
{
    static pir_prog p;
    static dgl_ptable t;
    float in[PIR_VI_COUNT][4], out[PIR_VO_COUNT][4];
    dgl_ffv_key k;
    pir_env e;
    context(1);
    glEnable(GL_FOG);
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);
    dgl_ffv_key_make(&k);
    CHECK(k.fog == 2);
    CHECK(dgl_ffv_build(&k, &p, &t) == 0 && (p.inputs >> PIR_VI_FOG & 1u));
    memset(in, 0, sizeof in), memset(out, 0, sizeof out);
    in[PIR_VI_POS][2] = -4, in[PIR_VI_POS][3] = 1;
    in[PIR_VI_FOG][0] = -0.625f, in[PIR_VI_FOG][3] = 1;
    {
        int lo, hi;
        dgl_ptable_update(&t, &lo, &hi);
    }
    memset(&e, 0, sizeof e);
    e.in = (const float (*)[4])in, e.out = out, e.k = (const float (*)[4])t.v;
    CHECK(pir_run(&p, &e) == 0 && out[PIR_VO_FOGC][0] == -0.625f);
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FRAGMENT_DEPTH_EXT);
    dgl_ffv_key_make(&k);
    CHECK(k.fog == 1);
}

void unit_run(void)
{
    not_offered();
    state();
    drawing();
    lists();
    attrib();
    program();
}
