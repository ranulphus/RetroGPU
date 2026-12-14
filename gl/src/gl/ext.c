/* ext.c - GL_ARB_multitexture, and GL_SGIS_multitexture's names for it
 * (period GLQuake builds): two texture units on the G400 and G450, drawn in
 * one pass by the chip's two texture maps (emit.c). The G200 has one unit:
 * GL_MAX_TEXTURE_UNITS_ARB is 1 and the extensions are not advertised. */
#include "gl_state.h"
#include "../dgl/dgl.h"
#include "../backend/backend.h"
#include <string.h>

/* The back end's caps, zeroed first and made consistent; kept for the device and back end they were asked of
 * (glMultiTexCoord asks for the units each call, GLQuake's world thousands of times a frame). */
void dgl_get_caps(dgl_caps *out)
{
    static const void *be, *dev;
    static dgl_caps c;
    if (be != (const void *)dgl_be || dev != (const void *)dgl_dev) {
        memset(&c, 0, sizeof c);
        dgl_be->caps(&c);
        if (!(c.max_anisotropy >= 1.0f))
            c.max_anisotropy = 1.0f;
        if (!(c.max_lod_bias >= 0.0f))
            c.max_lod_bias = 0.0f;
        be = dgl_be, dev = dgl_dev;
    }
    *out = c;
}

MGA_HOT int dgl_texture_units(void)
{
    static const void *be, *dev;
    static int n;
    if (be != (const void *)dgl_be || dev != (const void *)dgl_dev) {
        dgl_caps c;
        dgl_get_caps(&c);
        n = c.texture_units;
        be = dgl_be, dev = dgl_dev;
    }
    return n;
}

/* D8: with programs, the coordinate sets and image units (GL_MAX_TEXTURE_COORDS/IMAGE_UNITS_ARB); without, the fixed
 * function's units. glActiveTexture selects up to the larger of the two, glClientActiveTexture and glMultiTexCoord
 * up to the coordinate sets. */
/* (cached as dgl_texture_units is: glMultiTexCoord and glActiveTexture ask for them every call, GLQuake's -mtex
 * twice a vertex) */
static const void *lim_be, *lim_dev;
static unsigned lim_x;
static int lim_sets, lim_units;

static void limits(void)
{
    if (lim_be != (const void *)dgl_be || lim_dev != (const void *)dgl_dev || lim_x != dgl_gl.ext_d79) {
        const int ff = dgl_texture_units();
        lim_sets = lim_units = ff;
        if (dgl_gl.ext_d79 & (DGL_X_VP | DGL_X_FP)) {
            dgl_caps c;
            dgl_get_caps(&c);
            lim_sets = c.tex_coords ? c.tex_coords : ff;
            if (lim_sets > DGL_COORD_SETS)
                lim_sets = DGL_COORD_SETS;
            lim_units = c.tex_image_units ? c.tex_image_units : ff;
            if (lim_units < lim_sets)
                lim_units = lim_sets;
            if (lim_units > DGL_IMAGE_UNITS)
                lim_units = DGL_IMAGE_UNITS;
        }
        lim_be = dgl_be, lim_dev = dgl_dev, lim_x = dgl_gl.ext_d79;
    }
}

MGA_HOT int dgl_coord_sets(void)
{
    limits();
    return lim_sets;
}

MGA_HOT int dgl_active_units(void)
{
    limits();
    return lim_units;
}

/* Whether the active unit has the fixed function's state (enables, environments, texgen): GL_INVALID_OPERATION past
 * it (a program's unit) */
int dgl_ff_unit(void)
{
    if (dgl_gl.active_unit < dgl_texture_units())
        return 1;
    dgl_gl_error(GL_INVALID_OPERATION);
    return 0;
}

/* The unit a GL_TEXTUREi_ARB or GL_TEXTUREi_SGIS names, below lim (the fixed function's units unless D8's programs
 * widen it); -1 (and GL_INVALID_ENUM) for any other. */
MGA_HOT static int unit_lim(GLenum target, int lim)
{
    int u = target >= GL_TEXTURE0_ARB && target < GL_TEXTURE0_ARB + 32 ? (int)(target - GL_TEXTURE0_ARB)
          : target == GL_TEXTURE0_SGIS ? 0 : target == GL_TEXTURE1_SGIS ? 1 : -1;
    if (u < 0 || u >= lim) {
        dgl_gl_error(GL_INVALID_ENUM);
        return -1;
    }
    return u;
}
#define unit_of(t) unit_lim((t), dgl_texture_units())
#define set_of(t) unit_lim((t), __builtin_expect(dgl_gl.ext_d79 != 0, 0) ? dgl_coord_sets() : dgl_texture_units())

MGA_HOT void APIENTRY glActiveTextureARB(GLenum target)
{
    int u = unit_lim(target, __builtin_expect(dgl_gl.ext_d79 != 0, 0) ? dgl_active_units() : dgl_texture_units());
    if (u >= 0)
        dgl_gl.active_unit = u;
}

void APIENTRY glClientActiveTextureARB(GLenum target)
{
    int u = set_of(target);
    if (u >= 0)
        dgl_gl.client_unit = u;
}

/* Texture coordinates for a unit; q divides, as glTexCoord4 does here. */
static void coords4(GLenum target, float s, float t, float r, float q)
{
    int u = set_of(target);
    float *c;
    if (u < 0)
        return;
    if (u >= 2) {                               /* (D8: a program's set, as given) */
        c = dgl_gl.cur_tcx[u - 2];
        c[0] = s, c[1] = t, c[2] = r, c[3] = q;
        dgl_prog_attr_used = 1;
        return;
    }
    c = dgl_gl.cur_tq[u];                       /* (programs read them as given: D10b, gap 4) */
    c[0] = s, c[1] = t, c[2] = r, c[3] = q;
    dgl_gl.tq_live |= 1u << u;
    dgl_gl.tq_used |= q != 1.0f;
    dgl_prog_attr_used |= q != 1.0f;
    if (q != 1.0f && !(dgl_gl.proj_ok & 2))
        dgl_texq_given();                       /* (texq.c: each vertex's q kept from now on) */
    c = u ? dgl_gl.cur_tex1 : dgl_gl.cur_tex;
    if (q != 0 && q != 1) {
        s /= q;
        t /= q;
        r /= q;
    }
    c[0] = s;
    c[1] = t;
    dgl_gl.cur_texr[u] = r;
    dgl_gl.texr_used = 1;               /* (a third coordinate given: vertices carry r from now on) */
}

/* One and two components: r is 0 (only stored once vertices carry r: GLQuake calls this for every vertex). */
MGA_HOT static void coords(GLenum target, float s, float t, float q)
{
    int u = set_of(target);
    float *c;
    if (u < 0)
        return;
    if (__builtin_expect(u >= 2, 0)) {          /* (D8: a program's set) */
        c = dgl_gl.cur_tcx[u - 2];
        c[0] = s, c[1] = t, c[2] = 0.0f, c[3] = q;
        dgl_prog_attr_used = 1;
        return;
    }
    c = u ? dgl_gl.cur_tex1 : dgl_gl.cur_tex;
    if (q != 0 && q != 1) {
        s /= q;
        t /= q;
    }
    c[0] = s;
    c[1] = t;
    if (dgl_gl.texr_used) {             /* (tq_live is only ever set with texr_used: nothing more on GLQuake's path) */
        dgl_gl.cur_texr[u] = 0;
        dgl_gl.tq_live &= ~(1u << u);
    }
}

/* glMultiTexCoord{1,2,3,4}{d,f,i,s}[v]ARB, written out so dglGetProcAddress's
 * generated table finds them. */
void APIENTRY glMultiTexCoord1dARB(GLenum u, GLdouble s) { coords(u, (float)s, 0, 1); }
void APIENTRY glMultiTexCoord2dARB(GLenum u, GLdouble s, GLdouble t) { coords(u, (float)s, (float)t, 1); }
void APIENTRY glMultiTexCoord3dARB(GLenum u, GLdouble s, GLdouble t, GLdouble r) { coords4(u, (float)s, (float)t, (float)r, 1); }
void APIENTRY glMultiTexCoord4dARB(GLenum u, GLdouble s, GLdouble t, GLdouble r, GLdouble q) { coords4(u, (float)s, (float)t, (float)r, (float)q); }
void APIENTRY glMultiTexCoord1dvARB(GLenum u, const GLdouble *v) { coords(u, (float)v[0], 0, 1); }
void APIENTRY glMultiTexCoord2dvARB(GLenum u, const GLdouble *v) { coords(u, (float)v[0], (float)v[1], 1); }
void APIENTRY glMultiTexCoord3dvARB(GLenum u, const GLdouble *v) { coords4(u, (float)v[0], (float)v[1], (float)v[2], 1); }
void APIENTRY glMultiTexCoord4dvARB(GLenum u, const GLdouble *v) { coords4(u, (float)v[0], (float)v[1], (float)v[2], (float)v[3]); }
void APIENTRY glMultiTexCoord1fARB(GLenum u, GLfloat s) { coords(u, (float)s, 0, 1); }
MGA_HOT void APIENTRY glMultiTexCoord2fARB(GLenum u, GLfloat s, GLfloat t) { coords(u, (float)s, (float)t, 1); }
void APIENTRY glMultiTexCoord3fARB(GLenum u, GLfloat s, GLfloat t, GLfloat r) { coords4(u, (float)s, (float)t, (float)r, 1); }
void APIENTRY glMultiTexCoord4fARB(GLenum u, GLfloat s, GLfloat t, GLfloat r, GLfloat q) { coords4(u, (float)s, (float)t, (float)r, (float)q); }
void APIENTRY glMultiTexCoord1fvARB(GLenum u, const GLfloat *v) { coords(u, (float)v[0], 0, 1); }
MGA_HOT void APIENTRY glMultiTexCoord2fvARB(GLenum u, const GLfloat *v) { coords(u, (float)v[0], (float)v[1], 1); }
void APIENTRY glMultiTexCoord3fvARB(GLenum u, const GLfloat *v) { coords4(u, (float)v[0], (float)v[1], (float)v[2], 1); }
void APIENTRY glMultiTexCoord4fvARB(GLenum u, const GLfloat *v) { coords4(u, (float)v[0], (float)v[1], (float)v[2], (float)v[3]); }
void APIENTRY glMultiTexCoord1iARB(GLenum u, GLint s) { coords(u, (float)s, 0, 1); }
void APIENTRY glMultiTexCoord2iARB(GLenum u, GLint s, GLint t) { coords(u, (float)s, (float)t, 1); }
void APIENTRY glMultiTexCoord3iARB(GLenum u, GLint s, GLint t, GLint r) { coords4(u, (float)s, (float)t, (float)r, 1); }
void APIENTRY glMultiTexCoord4iARB(GLenum u, GLint s, GLint t, GLint r, GLint q) { coords4(u, (float)s, (float)t, (float)r, (float)q); }
void APIENTRY glMultiTexCoord1ivARB(GLenum u, const GLint *v) { coords(u, (float)v[0], 0, 1); }
void APIENTRY glMultiTexCoord2ivARB(GLenum u, const GLint *v) { coords(u, (float)v[0], (float)v[1], 1); }
void APIENTRY glMultiTexCoord3ivARB(GLenum u, const GLint *v) { coords4(u, (float)v[0], (float)v[1], (float)v[2], 1); }
void APIENTRY glMultiTexCoord4ivARB(GLenum u, const GLint *v) { coords4(u, (float)v[0], (float)v[1], (float)v[2], (float)v[3]); }
void APIENTRY glMultiTexCoord1sARB(GLenum u, GLshort s) { coords(u, (float)s, 0, 1); }
void APIENTRY glMultiTexCoord2sARB(GLenum u, GLshort s, GLshort t) { coords(u, (float)s, (float)t, 1); }
void APIENTRY glMultiTexCoord3sARB(GLenum u, GLshort s, GLshort t, GLshort r) { coords4(u, (float)s, (float)t, (float)r, 1); }
void APIENTRY glMultiTexCoord4sARB(GLenum u, GLshort s, GLshort t, GLshort r, GLshort q) { coords4(u, (float)s, (float)t, (float)r, (float)q); }
void APIENTRY glMultiTexCoord1svARB(GLenum u, const GLshort *v) { coords(u, (float)v[0], 0, 1); }
void APIENTRY glMultiTexCoord2svARB(GLenum u, const GLshort *v) { coords(u, (float)v[0], (float)v[1], 1); }
void APIENTRY glMultiTexCoord3svARB(GLenum u, const GLshort *v) { coords4(u, (float)v[0], (float)v[1], (float)v[2], 1); }
void APIENTRY glMultiTexCoord4svARB(GLenum u, const GLshort *v) { coords4(u, (float)v[0], (float)v[1], (float)v[2], (float)v[3]); }

/* GL_SGIS_multitexture: one selector for both texture state and coordinates. */
MGA_HOT void APIENTRY glSelectTextureSGIS(GLenum target)
{
    int u = unit_of(target);
    if (u >= 0)
        dgl_gl.active_unit = dgl_gl.client_unit = u;
}

void APIENTRY glSelectTextureCoordSetSGIS(GLenum target)
{
    int u = unit_of(target);
    if (u >= 0)
        dgl_gl.client_unit = u;
}

MGA_HOT void APIENTRY glMTexCoord2fSGIS(GLenum target, GLfloat s, GLfloat t) { coords(target, s, t, 1); }
MGA_HOT void APIENTRY glMTexCoord2fvSGIS(GLenum target, const GLfloat *v) { coords(target, v[0], v[1], 1); }
