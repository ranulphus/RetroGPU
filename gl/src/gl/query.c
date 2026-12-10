/* query.c - GL_ARB_occlusion_query's objects (D9, gl/docs/dx9.md): names, one active query at a time, its count of
 * samples that passed the depth and stencil tests from the back end (query_begin/end/poll in a slot of its own per
 * object), read without waiting where the program asks only whether it is there. Offered where the caps say. */
#include "gl_state.h"
#include "../backend/backend.h"
#include <stdlib.h>
#include <string.h>

#define MAX_QUERIES 64                  /* (a back end's slots: an object keeps the one it was given) */

typedef struct {
    GLuint name;
    int used, issued, ready;            /* issued: ended, its count still the card's; ready: result read */
    GLuint result;
} query;

static query q[MAX_QUERIES];
static int active = -1;                 /* the slot counting now */

static int offered(void)
{
    if (dgl_gl.ext_d79 & DGL_X_QUERY)
        return 1;
    dgl_gl_error(GL_INVALID_ENUM);
    return 0;
}

/* While a query counts, raster.c's implicit alpha test stays off (dgl_alpha_test_eff): the fragments it would discard
 * pass the depth test, and GL counts them. Only blending makes it apply, so the raster group is dirty only then. */
static void counting(int on)
{
    dgl_query_active = on;
    if (dgl_gl.blend)
        dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

static int slot_of(GLuint name)
{
    int i;
    for (i = 0; name && i < MAX_QUERIES; i++)
        if (q[i].used && q[i].name == name)
            return i;
    return -1;
}

void APIENTRY glGenQueriesARB(GLsizei n, GLuint *ids)
{
    static GLuint next = 1;
    GLsizei i;
    if (!offered())
        return;
    if (n < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        int k;
        for (k = 0; k < MAX_QUERIES && q[k].used; k++)
            ;
        if (k == MAX_QUERIES) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
        while (slot_of(next) >= 0 || !next)
            next++;
        memset(&q[k], 0, sizeof q[k]);
        q[k].used = 1, q[k].name = next;
        ids[i] = next++;
    }
}

void APIENTRY glDeleteQueriesARB(GLsizei n, const GLuint *ids)
{
    GLsizei i;
    if (!offered())
        return;
    if (n < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        const int k = slot_of(ids[i]);
        if (k < 0)
            continue;
        if (k == active) {              /* (the active one deleted: it ends) */
            if (dgl_be->query_end)
                dgl_be->query_end(k);
            active = -1;
            counting(0);
        }
        q[k].used = 0;
    }
}

GLboolean APIENTRY glIsQueryARB(GLuint id)
{
    return (dgl_gl.ext_d79 & DGL_X_QUERY) && slot_of(id) >= 0 ? GL_TRUE : GL_FALSE;
}

void APIENTRY glBeginQueryARB(GLenum target, GLuint id)
{
    int k;
    if (!offered())
        return;
    if (target != GL_SAMPLES_PASSED_ARB) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (!id || active >= 0) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    if ((k = slot_of(id)) < 0) {        /* (a name never generated: made by its first use) */
        for (k = 0; k < MAX_QUERIES && q[k].used; k++)
            ;
        if (k == MAX_QUERIES) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
        memset(&q[k], 0, sizeof q[k]);
        q[k].used = 1, q[k].name = id;
    }
    q[k].issued = q[k].ready = 0;
    q[k].result = 0;
    active = k;
    counting(1);
    if (dgl_be->query_begin)
        dgl_be->query_begin(k);
}

void APIENTRY glEndQueryARB(GLenum target)
{
    if (!offered())
        return;
    if (target != GL_SAMPLES_PASSED_ARB) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (active < 0) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    if (dgl_be->query_end)
        dgl_be->query_end(active);
    q[active].issued = 1;
    active = -1;
    counting(0);
}

void APIENTRY glGetQueryivARB(GLenum target, GLenum pname, GLint *params)
{
    dgl_caps c;
    if (!offered())
        return;
    if (target != GL_SAMPLES_PASSED_ARB) { dgl_gl_error(GL_INVALID_ENUM); return; }
    dgl_get_caps(&c);
    if (pname == GL_QUERY_COUNTER_BITS_ARB)
        *params = c.occlusion_query;
    else if (pname == GL_CURRENT_QUERY_ARB)
        *params = active >= 0 ? (GLint)q[active].name : 0;
    else
        dgl_gl_error(GL_INVALID_ENUM);
}

static void get_object(GLuint id, GLenum pname, GLuint *out)
{
    const int k = slot_of(id);
    if (!offered())
        return;
    if (k < 0 || k == active) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    if (pname != GL_QUERY_RESULT_ARB && pname != GL_QUERY_RESULT_AVAILABLE_ARB) {
        dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    if (q[k].issued && !q[k].ready) {
        uint32_t s = 0;
        const int wait = pname == GL_QUERY_RESULT_ARB;
        if (!dgl_be->query_poll || dgl_be->query_poll(k, &s, wait))
            q[k].ready = 1, q[k].result = s;
    }
    *out = pname == GL_QUERY_RESULT_ARB ? q[k].result : (GLuint)(q[k].ready || !q[k].issued);
}

void APIENTRY glGetQueryObjectuivARB(GLuint id, GLenum pname, GLuint *params) { get_object(id, pname, params); }

void APIENTRY glGetQueryObjectivARB(GLuint id, GLenum pname, GLint *params)
{
    GLuint v = 0;
    get_object(id, pname, &v);
    *params = (GLint)(v > 0x7FFFFFFFu ? 0x7FFFFFFFu : v);
}
