/* copytex.c - glCopyTexImage2D and glCopyTexSubImage2D (PRD §8.3, §8.4).
 *
 * The rectangle is read from the read buffer as glReadPixels reads it
 * (RGB565 widened to 8 bits, alpha 255) and loaded as glTexImage2D or
 * glTexSubImage2D would load it, so the texture's shadow copy, format class
 * and VRAM upload follow the usual paths. PrBoom-plus's GL screen wipes copy
 * the frame into a texture this way. */
#include "gl_state.h"
#include "gl_tex.h"
#include "gl_fbo.h"
#include "../dgl/dgl.h"
#include "../backend/backend.h"
#include <stdlib.h>

/* (D10b) a depth copy on the card: the back end's copy_depth into the level now there; 1 done */
static int card_depth(GLenum target, GLint level, GLint dx, GLint dy, GLint x, GLint y, GLsizei w, GLsizei h)
{
    int f;
    dgl_texture *t;
    const dgl_level *L;
    if (!dgl_be->copy_depth || !(t = dgl_target_texture(target, &f)) || !(L = dgl_target_level(target, level)) ||
        !L->rgba || L->ifc != DGL_IF_DEPTH)
        return 0;
    return dgl_be->copy_depth(t, f, level, dx, dy, x, y, w, h);
}

/* D10: the rectangle's depths (0..1, rows up), the depth buffer's or a framebuffer object's depth attachment; NULL
 * (the error recorded) when there are none to read. */
static float *read_depths(GLint x, GLint y, GLsizei w, GLsizei h)
{
    float *d = (float *)malloc((size_t)(w ? w : 1) * (h ? h : 1) * sizeof(float));
    if (!d) {
        dgl_gl_error(GL_OUT_OF_MEMORY);
        return NULL;
    }
    dgl_sync();
    if (!dgl_read_depth(x, y, w, h, d)) {
        free(d);
        dgl_gl_error(GL_INVALID_OPERATION);
        return NULL;
    }
    return d;
}

/* The rectangle as tightly packed RGBA8 rows, bottom-up; NULL on no memory. */
static unsigned char *read_rect(GLint x, GLint y, GLsizei w, GLsizei h)
{
    unsigned char *buf = (unsigned char *)malloc((size_t)(w ? w : 1) * (h ? h : 1) * 4);
    GLint pack = dgl_gl.pack_align;
    if (!buf) {
        dgl_gl_error(GL_OUT_OF_MEMORY);
        return NULL;
    }
    dgl_gl.pack_align = 1;
    glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    dgl_gl.pack_align = pack;
    return buf;
}

void APIENTRY glCopyTexImage2D(GLenum target, GLint level, GLenum internalformat, GLint x, GLint y,
                               GLsizei w, GLsizei h, GLint border)
{
    unsigned char *buf;
    GLint unpack = dgl_gl.unpack_align, rowlen = dgl_gl.unpack_row_length;
    if (!dgl_tex_target_ok(target)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (border != 0 || w < 0 || h < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    if (dgl_ifmt_class((GLint)internalformat) == DGL_IF_DEPTH) {    /* (D10: from the depth buffer) */
        float *d;
        if (dgl_be->copy_depth) {               /* (D10b: the level made, then the card copies into it) */
            dgl_gl.unpack_align = 1, dgl_gl.unpack_row_length = 0;
            glTexImage2D(target, level, (GLint)internalformat, w, h, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
            dgl_gl.unpack_align = unpack, dgl_gl.unpack_row_length = rowlen;
            if (card_depth(target, level, 0, 0, x, y, w, h))
                return;
        }
        d = read_depths(x, y, w, h);
        if (!d)
            return;
        dgl_gl.unpack_align = 1, dgl_gl.unpack_row_length = 0;
        glTexImage2D(target, level, (GLint)internalformat, w, h, 0, GL_DEPTH_COMPONENT, GL_FLOAT, d);
        dgl_gl.unpack_align = unpack, dgl_gl.unpack_row_length = rowlen;
        free(d);
        return;
    }
    if (!(buf = read_rect(x, y, w, h)))
        return;
    dgl_gl.unpack_align = 1;
    dgl_gl.unpack_row_length = 0;
    glTexImage2D(target, level, (GLint)internalformat, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    dgl_gl.unpack_align = unpack;
    dgl_gl.unpack_row_length = rowlen;
    free(buf);
}

void APIENTRY glCopyTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y,
                                  GLsizei w, GLsizei h)
{
    unsigned char *buf;
    GLint unpack = dgl_gl.unpack_align, rowlen = dgl_gl.unpack_row_length;
    if (!dgl_tex_target_ok(target)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (w < 0 || h < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    if (!w || !h)
        return;
    {
        const dgl_level *L = dgl_target_level(target, level);
        if (L && L->rgba && L->ifc == DGL_IF_DEPTH) {   /* (D10: into a depth texture, from the depth buffer) */
            float *d;
            if (card_depth(target, level, xoffset, yoffset, x, y, w, h))   /* (D10b: on the card) */
                return;
            d = read_depths(x, y, w, h);
            if (!d)
                return;
            dgl_gl.unpack_align = 1, dgl_gl.unpack_row_length = 0;
            glTexSubImage2D(target, level, xoffset, yoffset, w, h, GL_DEPTH_COMPONENT, GL_FLOAT, d);
            dgl_gl.unpack_align = unpack, dgl_gl.unpack_row_length = rowlen;
            free(d);
            return;
        }
    }
    if (!(buf = read_rect(x, y, w, h)))
        return;
    dgl_gl.unpack_align = 1;
    dgl_gl.unpack_row_length = 0;
    glTexSubImage2D(target, level, xoffset, yoffset, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    dgl_gl.unpack_align = unpack;
    dgl_gl.unpack_row_length = rowlen;
    free(buf);
}
