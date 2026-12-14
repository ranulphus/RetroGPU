/* readpix.c - colour buffer selection and glReadPixels (PRD §8.4).
 * glReadPixels reads the glReadBuffer buffer (the back buffer by default when
 * double-buffered): RGB565 expanded to 8 bits per channel by bit
 * replication, alpha 255, rows bottom-up as GL numbers them. */
#include "gl_state.h"
#include "gl_tex.h"
#include "gl_fbo.h"
#include "../dgl/dgl.h"
#include <stdlib.h>
#include <string.h>

void APIENTRY glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, GLvoid *pixels)
{
    static uint8_t px[4 * 4096];            /* one row as the device reads it: RGBA8 */
    unsigned char *row = (unsigned char *)pixels;
    int bpp, stride, i, j, n;
    if (w < 0 || h < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    if (format == GL_STENCIL_INDEX || format == GL_DEPTH_STENCIL_EXT) {     /* (D10b) stencil values, or packed */
        const int ds = format == GL_DEPTH_STENCIL_EXT;
        int b = ds ? (type == GL_UNSIGNED_INT_24_8_EXT ? 4 : 0)
              : type == GL_UNSIGNED_BYTE || type == GL_BYTE ? 1 : type == GL_UNSIGNED_SHORT || type == GL_SHORT ? 2
              : type == GL_UNSIGNED_INT || type == GL_INT || type == GL_FLOAT ? 4 : 0;
        unsigned char *sv;
        float *d = NULL;
        if (!b) { dgl_gl_error(GL_INVALID_ENUM); return; }
        if (!dgl_ctx.active || (dgl_fbo_read_bound() && !dgl_fbo_read_ok()))
            return;
        if (!(sv = (unsigned char *)malloc((size_t)(w ? w : 1) * (h ? h : 1))) ||
            (ds && !(d = (float *)malloc((size_t)(w ? w : 1) * (h ? h : 1) * sizeof(float))))) {
            free(sv);
            dgl_gl_error(GL_OUT_OF_MEMORY);
            return;
        }
        dgl_sync();
        if (!dgl_read_stencil(x, y, w, h, sv) || (ds && !dgl_read_depth(x, y, w, h, d))) {
            free(sv), free(d);
            dgl_gl_error(GL_INVALID_OPERATION);
            return;
        }
        stride = (w * b + dgl_gl.pack_align - 1) / dgl_gl.pack_align * dgl_gl.pack_align;
        for (j = 0; j < h; j++, row += stride)
            for (i = 0; i < w; i++) {
                const size_t k = (size_t)j * w + i;
                if (ds) {
                    const double v = d[k] < 0 ? 0 : d[k] > 1 ? 1 : d[k];
                    ((uint32_t *)row)[i] = (uint32_t)(v * 16777215.0 + 0.5) << 8 | sv[k];
                } else
                    switch (type) {
                    case GL_FLOAT: ((float *)row)[i] = sv[k]; break;
                    case GL_UNSIGNED_INT: case GL_INT: ((uint32_t *)row)[i] = sv[k]; break;
                    case GL_UNSIGNED_SHORT: case GL_SHORT: ((uint16_t *)row)[i] = sv[k]; break;
                    default: row[i] = sv[k]; break;
                    }
            }
        free(sv), free(d);
        return;
    }
    if (format == GL_DEPTH_COMPONENT) {     /* (D10: where the back end reads depths, or a framebuffer object's) */
        float *d;
        int b = type == GL_FLOAT || type == GL_UNSIGNED_INT ? 4 : type == GL_UNSIGNED_SHORT ? 2 : type == GL_UNSIGNED_BYTE ? 1 : 0;
        if (!b) { dgl_gl_error(GL_INVALID_ENUM); return; }
        if (!dgl_ctx.active || (dgl_fbo_read_bound() && !dgl_fbo_read_ok()))
            return;
        if (!(d = (float *)malloc((size_t)(w ? w : 1) * (h ? h : 1) * sizeof(float)))) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
        dgl_sync();
        if (!dgl_read_depth(x, y, w, h, d)) {
            free(d);
            dgl_gl_error(GL_INVALID_OPERATION);
            return;
        }
        stride = (w * b + dgl_gl.pack_align - 1) / dgl_gl.pack_align * dgl_gl.pack_align;
        for (j = 0; j < h; j++, row += stride)
            for (i = 0; i < w; i++) {
                double v = d[(size_t)j * w + i];
                switch (type) {
                case GL_FLOAT: ((float *)row)[i] = (float)v; break;
                case GL_UNSIGNED_INT: ((uint32_t *)row)[i] = (uint32_t)(v * 4294967295.0 + 0.5); break;
                case GL_UNSIGNED_SHORT: ((uint16_t *)row)[i] = (uint16_t)(v * 65535.0 + 0.5); break;
                default: row[i] = (unsigned char)(v * 255.0 + 0.5); break;
                }
            }
        free(d);
        return;
    }
    if (type != GL_UNSIGNED_BYTE) {         /* (GL 1.2's packed types: read as bytes, then packed: pixpack.c) */
        dgl_px_read_pixels(x, y, w, h, format, type, pixels);
        return;
    }
    switch (format) {
    case GL_RGBA: case GL_BGRA_EXT: bpp = 4; break;
    case GL_RGB: case GL_BGR_EXT: bpp = 3; break;
    default: dgl_gl_error(GL_INVALID_ENUM); return;
    }
    if (!dgl_ctx.active)
        return;
    stride = w * bpp;
    stride = (stride + dgl_gl.pack_align - 1) / dgl_gl.pack_align * dgl_gl.pack_align;
    if (dgl_fbo_read_bound()) {             /* (D10: the bound framebuffer's colour, GL's rows already; D10b: the read
                                             * binding's) */
        if (!dgl_fbo_read_ok())
            return;
        dgl_sync();
        for (j = 0; j < h; j++, row += stride) {
            unsigned char *p = row;
            for (i = 0; i < w; i += n) {
                const uint8_t *q = px;
                int k;
                n = w - i < 4096 ? w - i : 4096;
                if (!dgl_fbo_read(x + i, y + j, n, 1, px, 4 * n)) {
                    dgl_gl_error(GL_INVALID_OPERATION);     /* (no colour, or GL_NONE to read) */
                    return;
                }
                for (k = 0; k < n; k++, q += 4, p += bpp) {
                    if (format == GL_RGBA || format == GL_RGB) { p[0] = q[0]; p[2] = q[2]; }
                    else { p[0] = q[2]; p[2] = q[0]; }
                    p[1] = q[1];
                    if (bpp == 4)
                        p[3] = q[3];
                }
            }
        }
        return;
    }
    dgl_resolve();                          /* (multisampled: the samples averaged first) */
    dgl_sync();                             /* the LFB is not ordered with queued draws */
    dgl_regcrc("read");
    DGL_GPU_QUIET();                        /* (the CPU's work from here) */
    for (j = 0; j < h; j++, row += stride) {
        int sy = dgl_ctx.win_h - 1 - (y + j);     /* GL row -> screen row (D10b: the window's, a framebuffer may be drawn) */
        unsigned char *p = row;
        if ((j & 15) == 15)
            dgl_yield_maybe(0);                    /* (a whole frame read back takes a while: the sound's turn) */
        for (i = 0; i < w; i += n) {
            const uint8_t *q = px;
            int k;
            n = w - i < 4096 ? w - i : 4096;
            dgl_dev->read(dgl_ctx.read_front, x + i, sy, n, 1, px, 4 * n);   /* (outside the buffer: black) */
            for (k = 0; k < n; k++, q += 4, p += bpp) {
                if (format == GL_RGBA || format == GL_RGB) { p[0] = q[0]; p[2] = q[2]; }
                else { p[0] = q[2]; p[2] = q[0]; }
                p[1] = q[1];
                if (bpp == 4)
                    p[3] = 255;
            }
        }
    }
}

/* ---- Colour buffer selection --------------------------------------------- */
/* 1 = the shown buffer, 0 = the hidden one, -1 = not a buffer DOS-GL has.
 * Both-buffer modes draw into the hidden one only (logged once). */
static int which_buffer(GLenum mode)
{
    static int warned;
    switch (mode) {
    case GL_FRONT: case GL_FRONT_LEFT:
        return 1;
    case GL_BACK: case GL_BACK_LEFT:
        return dgl_ctx.active && !dgl_ctx.double_buffer ? -1 : 0;
    case GL_FRONT_AND_BACK: case GL_LEFT:
        if (!warned++)
            DGL_WARN("glDrawBuffer 0x%x draws the back buffer only", (unsigned)mode);
        return 0;
    default:
        return -1;
    }
}

void APIENTRY glDrawBuffer(GLenum mode)
{
    int front;
    if (dgl_fbo_buffer(1, mode))            /* (D10: a framebuffer object's own) */
        return;
    front = which_buffer(mode);
    if (front < 0) { dgl_gl_error(mode == GL_BACK || mode == GL_BACK_LEFT ? GL_INVALID_OPERATION : GL_INVALID_ENUM); return; }
    dgl_gl.draw_buffer = mode;
    if (front == dgl_ctx.draw_front)
        return;
    dgl_ctx.draw_front = front;
    dgl_retarget();
    dgl_gl.dirty |= DGL_DIRTY_TARGET | DGL_DIRTY_RASTER;    /* the target write reset MACCESS */
}

void APIENTRY glReadBuffer(GLenum mode)
{
    int front;
    if (dgl_fbo_buffer(0, mode))
        return;
    front = mode == GL_FRONT_AND_BACK || mode == GL_LEFT ? -1 : which_buffer(mode);
    if (front < 0) { dgl_gl_error(mode == GL_BACK || mode == GL_BACK_LEFT ? GL_INVALID_OPERATION : GL_INVALID_ENUM); return; }
    dgl_gl.read_buffer = mode;
    dgl_ctx.read_front = front;
}
