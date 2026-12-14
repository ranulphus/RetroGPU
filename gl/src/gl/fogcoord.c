/* fogcoord.c - GL_EXT_fog_coord: the fog's distance from a coordinate each vertex carries, in place of its eye depth
 * (NFS II SE's Glide fog table, through NFSIISE's Glide-on-OpenGL: a coordinate a vertex in immediate mode, linear
 * fog from 0 to 1); and glPushAttrib's GL_FOG_BIT.
 *
 * With the source GL_FOG_COORDINATE_EXT, fog on and no vertex program (dgl_gl.fogc_live), vertex.c's general path
 * puts each vertex's coordinate in dgl_cvtx.eye_d, where every back end's fog reads it (the factor a vertex by
 * GL_LINEAR, GL_EXP or GL_EXP2, the Matrox's slices and the other cards' splits along it, or the distance per pixel),
 * and gives the draw neither a card's transform engine nor a back end's fast path: both fog by eye z. The coordinate
 * as given, its sign too, as the extension says and Mesa draws it (a negative one is no fog in GL_LINEAR from 0: the
 * factor past 1; the NV30 and R300 back ends' |eye_d|, depth fog's, not taken for it); progff.c's program the same.
 * Programs read it as vertex.fogcoord (progdraw.c's inputs).
 *
 * The coordinates: the current one (glFogCoord*), an array's (glFogCoordPointerEXT, GL_FOG_COORDINATE_ARRAY_EXT;
 * floats or doubles, a buffer object's too), those immediate mode's vertices kept (dgl_fogc_keep, from progdraw.c's
 * dgl_prog_imm while dgl_imm_keep: the source the coordinate, a program on or a list compiling) and a display list's
 * primitives' (their snapshots, installed while each plays). A list compiled before any coordinate was given has
 * none: its vertices' coordinate is 0, as the current one was then.
 *
 * Cold: none of it runs unless a program asks for it. DJGPP builds put its code after all other code (gl/Makefile:
 * -ffunction-sections, and -fno-jump-tables, as a switch's table would go in the object's .text, among the hot
 * code's objects; its one string in a section of its own too); its state is at dgl_gl's end and in buffers made at
 * first use. */
#include "gl_state.h"
#include "gl_draw.h"
#include <stdlib.h>
#include <string.h>

void dgl_stub_hit(const char *name, int *seen);     /* (dgl/log.c: DGL-STUB once) */

static float *imm_fc;                   /* immediate mode's vertices' coordinates (dgl_fogc_keep) */
static int imm_cap, imm_n;
static const float *list_fc;            /* a list's primitive playing (list_on): its coordinates (NULL: all 0) */
static int list_n, list_on;

void dgl_fogc_update(void)
{
    dgl_gl.fogc_live = dgl_gl.fog_src == GL_FOG_COORDINATE_EXT && dgl_gl.fog && !dgl_gl.vp_enabled;
    dgl_imm_keep_now();                 /* (immediate mode's vertices keep their coordinates while it is the source) */
}

/* glFog*'s GL_FOG_COORDINATE_SOURCE_EXT (raster.c): 1 set, 0 refused (GL_INVALID_ENUM) */
int dgl_fogc_source(GLfloat v)
{
    const GLenum src = (GLenum)v;
    if (!dgl_gl.ext_fogc || (src != GL_FOG_COORDINATE_EXT && src != GL_FRAGMENT_DEPTH_EXT)) {
        dgl_gl_error(GL_INVALID_ENUM);
        return 0;
    }
    dgl_gl.fog_src = src;
    dgl_fogc_update();
    return 1;
}

/* ---- The coordinates ------------------------------------------------------------------------------------------ */

void APIENTRY glFogCoordfEXT(GLfloat coord) { dgl_gl.cur_fogc = coord, dgl_gl.fogc_given = 1; }
void APIENTRY glFogCoordfvEXT(const GLfloat *coord) { dgl_gl.cur_fogc = coord[0], dgl_gl.fogc_given = 1; }
void APIENTRY glFogCoorddEXT(GLdouble coord) { dgl_gl.cur_fogc = (GLfloat)coord, dgl_gl.fogc_given = 1; }
void APIENTRY glFogCoorddvEXT(const GLdouble *coord) { dgl_gl.cur_fogc = (GLfloat)coord[0], dgl_gl.fogc_given = 1; }

void APIENTRY glFogCoordPointerEXT(GLenum type, GLsizei stride, const GLvoid *pointer)
{
    if (type != GL_FLOAT && type != GL_DOUBLE) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (stride < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    dgl_gl.fca.size = 1, dgl_gl.fca.type = type, dgl_gl.fca.stride = stride, dgl_gl.fca.ptr = pointer;
    dgl_gl.fca.buf = dgl_array_buffer();        /* (pointer an offset into it, if any) */
}

/* The array's element i */
static float array_fc(GLint i)
{
    const dgl_array *a = &dgl_gl.fca;
    const size_t stride = a->stride ? (size_t)a->stride : a->type == GL_DOUBLE ? sizeof(double) : sizeof(float);
    const unsigned char *p = (const unsigned char *)dgl_buffer_address(a->buf, a->ptr) + (size_t)i * stride;
    if (a->type == GL_DOUBLE) {
        double d;
        memcpy(&d, p, sizeof d);
        return (float)d;
    } else {
        float f;
        memcpy(&f, p, sizeof f);
        return f;
    }
}

void dgl_fogc_element(GLint i)
{
    dgl_gl.cur_fogc = array_fc(i);
    dgl_gl.fogc_given = 1;
}

/* The draw's vertex i's coordinate: imm NULL, the arrays' element i (or the current coordinate); else a list's
 * primitive's vertex i while one plays, or immediate mode's */
float dgl_fogc_vertex(GLint i, const void *imm)
{
    if (!imm)
        return dgl_gl.fca.enabled ? array_fc(i) : dgl_gl.cur_fogc;
    if (list_on)
        return list_fc && i < list_n ? list_fc[i] : 0.0f;
    return i < imm_n ? imm_fc[i] : dgl_gl.cur_fogc;
}

/* vertex.c's get(), for its cache's vertex i: whether the draw is immediate mode's (or a list's) by its plans
 * (dgl_nf_draw_info's test), so the hot path hands over the index alone */
float dgl_fogc_eye(GLint i)
{
    GLint k;
    GLenum m;
    GLsizei n;
    return dgl_fogc_vertex(i, list_on || dgl_nf_draw_info(NULL, &k, &m, &n) ? (const void *)&list_on : NULL);
}

void dgl_fogc_keep(int index)
{
    if (index >= imm_cap) {
        int nc = imm_cap ? imm_cap * 2 : 1024;
        float *n;
        while (nc <= index)
            nc *= 2;
        if (!(n = (float *)realloc(imm_fc, (size_t)nc * sizeof *n)))
            return;                     /* (not kept: the current coordinate stands in) */
        imm_fc = n, imm_cap = nc;
    }
    imm_fc[index] = dgl_gl.cur_fogc;
    imm_n = index + 1;
}

/* ---- Display lists ---------------------------------------------------------------------------------------------- */

float *dgl_fogc_snapshot_imm(int count)
{
    float *s;
    if (!dgl_gl.fogc_given || count <= 0 || imm_n < count || !(s = (float *)malloc((size_t)count * sizeof *s)))
        return NULL;
    memcpy(s, imm_fc, (size_t)count * sizeof *s);
    return s;
}

float *dgl_fogc_snapshot_arrays(GLint lo, GLint hi)
{
    float *s;
    GLint k;
    if ((!dgl_gl.fogc_given && !dgl_gl.fca.enabled) || hi < lo ||
        !(s = (float *)malloc((size_t)(hi - lo + 1) * sizeof *s)))
        return NULL;
    for (k = lo; k <= hi; k++)
        s[k - lo] = dgl_gl.fca.enabled ? array_fc(k) : dgl_gl.cur_fogc;
    return s;
}

void dgl_fogc_list_use(const float *snap, int n)
{
    list_fc = snap, list_n = snap ? n : 0, list_on = 1;
}

void dgl_fogc_list_done(void) { list_fc = NULL, list_n = 0, list_on = 0; }

/* ---- Queries ------------------------------------------------------------------------------------------------------ */

int dgl_fogc_query(GLenum p, double *v)
{
    if (p == GL_ATTRIB_STACK_DEPTH) {
        v[0] = dgl_gl.attrib_depth;
        return 1;
    }
    if (!dgl_gl.ext_fogc)
        return 0;
    switch (p) {
    case GL_FOG_COORDINATE_SOURCE_EXT: v[0] = dgl_gl.fog_src; return 1;
    case GL_CURRENT_FOG_COORDINATE_EXT: v[0] = dgl_gl.cur_fogc; return 1;
    case GL_FOG_COORDINATE_ARRAY_EXT: v[0] = dgl_gl.fca.enabled; return 1;
    case GL_FOG_COORDINATE_ARRAY_TYPE_EXT: v[0] = dgl_gl.fca.type; return 1;
    case GL_FOG_COORDINATE_ARRAY_STRIDE_EXT: v[0] = dgl_gl.fca.stride; return 1;
    case GL_FOG_COORDINATE_ARRAY_BUFFER_BINDING_ARB: v[0] = dgl_gl.fca.buf ? dgl_gl.fca.buf->name : 0; return 1;
    default: return 0;
    }
}

/* ---- glPushAttrib, glPopAttrib: GL_FOG_BIT ----------------------------------------------------------------------
 * The fog's enable, mode, density, start, end, colour and source. The other groups aren't kept: a push naming any says
 * so once (DGL-STUB, as when both calls were stubs) and its pop restores the fog's alone. */
#define ATTRIB_DEPTH 16                 /* (GL_MAX_ATTRIB_STACK_DEPTH: get.c's) */
typedef struct {
    GLbitfield mask;
    int fog;
    GLenum mode, src;
    GLfloat density, start, end, color[4];
} attrib_rec;
static attrib_rec *attrib_stack;        /* (at the first push) */

void APIENTRY glPushAttrib(GLbitfield mask)
{
    attrib_rec *r;
    if (dgl_gl.attrib_depth >= ATTRIB_DEPTH) { dgl_gl_error(GL_STACK_OVERFLOW); return; }
    if (!attrib_stack && !(attrib_stack = (attrib_rec *)malloc(ATTRIB_DEPTH * sizeof *attrib_stack))) {
        dgl_gl_error(GL_OUT_OF_MEMORY);
        return;
    }
    if (mask & ~(GLbitfield)GL_FOG_BIT) {
        static int seen;
        static const char note[] __attribute__((section(".rodata.dgl_fogc"))) = "glPushAttrib (only GL_FOG_BIT kept)";
        dgl_stub_hit(note, &seen);      /* (the string after all code, as the functions: not in .text) */
    }
    r = &attrib_stack[dgl_gl.attrib_depth++];
    r->mask = mask;
    if (mask & GL_FOG_BIT) {
        r->fog = dgl_gl.fog, r->mode = dgl_gl.fog_mode, r->src = dgl_gl.fog_src;
        r->density = dgl_gl.fog_density, r->start = dgl_gl.fog_start, r->end = dgl_gl.fog_end;
        memcpy(r->color, dgl_gl.fog_color, sizeof r->color);
    }
}

void APIENTRY glPopAttrib(void)
{
    const attrib_rec *r;
    if (!dgl_gl.attrib_depth) { dgl_gl_error(GL_STACK_UNDERFLOW); return; }
    r = &attrib_stack[--dgl_gl.attrib_depth];
    if (r->mask & GL_FOG_BIT) {         /* (through the entry points: the dirty groups, the generations, fogc_live) */
        glFogi(GL_FOG_MODE, (GLint)r->mode);
        glFogf(GL_FOG_DENSITY, r->density);
        glFogf(GL_FOG_START, r->start);
        glFogf(GL_FOG_END, r->end);
        glFogfv(GL_FOG_COLOR, r->color);
        if (dgl_gl.ext_fogc)
            glFogi(GL_FOG_COORDINATE_SOURCE_EXT, (GLint)r->src);
        if (r->fog)
            glEnable(GL_FOG);
        else
            glDisable(GL_FOG);
    }
}
