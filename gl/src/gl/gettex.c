/* gettex.c - glGetTexImage (PRD §8.3).
 *
 * A level of the active unit's texture, read from texture.c's shadow copy:
 * RGBA8 already reduced to the level's internal format class (what the
 * hardware draws), or for a colour-index level its indices looked up in the
 * effective colour table. As GL defines it, a level is first taken to RGBA
 * by its base format (luminance L as (L, 0, 0, 1), luminance-alpha as
 * (L, 0, 0, A), intensity I as (I, 0, 0, 1), alpha A as (0, 0, 0, A), RGB
 * with alpha 1) and then packed as glReadPixels would (luminance = R + G + B,
 * clamped), rows in the order they were uploaded, with GL_PACK_ALIGNMENT.
 * PrBoom-plus reads its sky texture this way for the sky's average colour. */
#include "gl_state.h"
#include "gl_tex.h"
#include "../backend/backend.h"
#include <string.h>

/* A shadow texel (RGBA8: luminance and intensity replicated into R, G, B)
 * as the RGBA that GL's base format gives it. */
static void base(int ifc, const unsigned char *s, unsigned char *c)
{
    switch (ifc) {
    case DGL_IF_LUMINANCE: case DGL_IF_INTENSITY: c[0] = s[0]; c[1] = c[2] = 0; c[3] = 255; break;
    case DGL_IF_LUMINANCE_ALPHA: c[0] = s[0]; c[1] = c[2] = 0; c[3] = s[3]; break;
    case DGL_IF_ALPHA: c[0] = c[1] = c[2] = 0; c[3] = s[3]; break;
    case DGL_IF_RGB: c[0] = s[0]; c[1] = s[1]; c[2] = s[2]; c[3] = 255; break;
    default: memcpy(c, s, 4); break;            /* RGBA, RGB5_A1, colour index */
    }
}

void APIENTRY glGetTexImage(GLenum target, GLint level, GLenum format, GLenum type, GLvoid *pixels)
{
    const dgl_texture *t;
    const dgl_level *L;
    const dgl_palette *pal;
    unsigned char *row = (unsigned char *)pixels;
    int bpp, stride, x, y;
    if ((format == GL_DEPTH_COMPONENT || format == GL_DEPTH_STENCIL_EXT) &&
        (target == GL_TEXTURE_2D || target == GL_TEXTURE_RECTANGLE_ARB)) {     /* (D10: a depth texture's level) */
        const int ds = format == GL_DEPTH_STENCIL_EXT;     /* (D10b: packed, GL_UNSIGNED_INT_24_8_EXT) */
        int b = ds ? (type == GL_UNSIGNED_INT_24_8_EXT ? 4 : 0)
              : type == GL_FLOAT || type == GL_UNSIGNED_INT ? 4 : type == GL_UNSIGNED_SHORT ? 2 : type == GL_UNSIGNED_BYTE ? 1 : 0;
        int face;
        dgl_texture *dt;
        if (!b) { dgl_gl_error(GL_INVALID_ENUM); return; }
        if (level < 0 || level >= DGL_MAX_LEVELS) { dgl_gl_error(GL_INVALID_VALUE); return; }
        dt = target == GL_TEXTURE_2D ? dgl_unit_texture(dgl_gl.active_unit) : dgl_target_texture(target, &face);
        if (!dt || !dt->level[level].rgba || dt->level[level].ifc != DGL_IF_DEPTH || (ds && !dt->level[level].stc)) {
            dgl_gl_error(GL_INVALID_OPERATION);
            return;
        }
        if (dgl_be->tex_readback)
            dgl_be->tex_readback(dt, 0, level);   /* (drawn into by the card: its texels first) */
        L = &dt->level[level];
        stride = (L->w * b + dgl_gl.pack_align - 1) / dgl_gl.pack_align * dgl_gl.pack_align;
        for (y = 0; y < L->h; y++, row += stride)
            for (x = 0; x < L->w; x++) {
                uint32_t v = ((const uint32_t *)L->rgba)[(size_t)y * L->w + x];
                if (ds) {
                    ((uint32_t *)row)[x] = (v >> 8) << 8 | L->stc[(size_t)y * L->w + x];
                    continue;
                }
                switch (type) {
                case GL_FLOAT: ((float *)row)[x] = (float)(v / 4294967295.0); break;
                case GL_UNSIGNED_INT: ((uint32_t *)row)[x] = v; break;
                case GL_UNSIGNED_SHORT: ((uint16_t *)row)[x] = (uint16_t)(v >> 16); break;
                default: row[x] = (unsigned char)(v >> 24); break;
                }
            }
        return;
    }
    if (!dgl_tex_target_ok(target) || type != GL_UNSIGNED_BYTE) {
        dgl_px_get_tex_image(target, level, format, type, pixels);     /* (GL 1.2's packed types: pixpack.c; and the
                                                                         * error for a target or type not taken) */
        return;
    }
    if (level < 0 || level >= DGL_MAX_LEVELS) { dgl_gl_error(GL_INVALID_VALUE); return; }
    switch (format) {
    case GL_RGBA: case GL_BGRA_EXT: bpp = 4; break;
    case GL_RGB: case GL_BGR_EXT: bpp = 3; break;
    case GL_LUMINANCE_ALPHA: bpp = 2; break;
    case GL_RED: case GL_GREEN: case GL_BLUE: case GL_ALPHA: case GL_LUMINANCE: bpp = 1; break;
    default: dgl_gl_error(GL_INVALID_ENUM); return;
    }
    if (target != GL_TEXTURE_2D) {             /* (a cube face; D10b: a rectangle) */
        int face;
        dgl_texture *ft = dgl_target_texture(target, &face);
        t = NULL;
        if (ft && dgl_be->tex_readback)
            dgl_be->tex_readback(ft, face, level);     /* (D10b: drawn into by a framebuffer object) */
        L = dgl_target_level(target, level);
        if (!L || !DGL_LEVEL_DEFINED(L))
            return;
    } else {
        t = dgl_unit_texture(dgl_gl.active_unit);
        if (!t)
            return;
        if (dgl_be->tex_readback)
            dgl_be->tex_readback((dgl_texture *)t, 0, level);   /* (D10: drawn into by a framebuffer object) */
        L = &t->level[level];
        if (!DGL_LEVEL_DEFINED(L))
            return;
    }
    pal = t ? dgl_palette_for(t) : NULL;
    stride = L->w * bpp;
    stride = (stride + dgl_gl.pack_align - 1) / dgl_gl.pack_align * dgl_gl.pack_align;
    for (y = 0; y < L->h; y++, row += stride) {
        unsigned char *p = row;
        for (x = 0; x < L->w; x++, p += bpp) {
            size_t i = (size_t)y * L->w + x;
            unsigned char e[4], c[4];
            const unsigned char *s = L->idx ? dgl_palette_texel(pal, L->idx[i]) : dgl_level_span(L, i, 1, e);
            unsigned l;
            base(L->ifc, s, c);
            switch (format) {
            case GL_RGBA: memcpy(p, c, 4); break;
            case GL_BGRA_EXT: p[0] = c[2]; p[1] = c[1]; p[2] = c[0]; p[3] = c[3]; break;
            case GL_RGB: memcpy(p, c, 3); break;
            case GL_BGR_EXT: p[0] = c[2]; p[1] = c[1]; p[2] = c[0]; break;
            case GL_LUMINANCE_ALPHA: case GL_LUMINANCE:
                l = (unsigned)c[0] + c[1] + c[2];
                p[0] = (unsigned char)(l > 255 ? 255 : l);
                if (format == GL_LUMINANCE_ALPHA)
                    p[1] = c[3];
                break;
            case GL_RED: p[0] = c[0]; break;
            case GL_GREEN: p[0] = c[1]; break;
            case GL_BLUE: p[0] = c[2]; break;
            default: p[0] = c[3]; break;          /* GL_ALPHA */
            }
        }
    }
}
