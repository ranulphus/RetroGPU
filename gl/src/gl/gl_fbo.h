/* gl_fbo.h - GL_EXT_framebuffer_object (D10, gl/docs/dx9.md): framebuffer and renderbuffer objects (fbo.c), and
 * what a back end draws into while one is bound.
 *
 * An attachment's image is GL's copy of its texels: a texture level's (dgl_level.rgba) or a renderbuffer's own
 * memory, RGBA8 (bytes R, G, B, A) for colour and 32-bit depths (0..2^32-1 for 0..1) for depth, its rows in GL's order
 * (row 0 the bottom). The software back end draws into those copies themselves; a card's back end into its own
 * surfaces (D10-2). While a framebuffer is bound dgl_ctx.width and height are its size, so the back ends' window
 * arithmetic (GL's rows up, theirs down) works on it as on the window; dgl_ctx.win_w and win_h keep the window's. */
#ifndef DGL_GL_FBO_H
#define DGL_GL_FBO_H
#include "gl_tex.h"

enum { DGL_IMG_COLOR = 1, DGL_IMG_DEPTH = 2, DGL_IMG_STENCIL = 3 };   /* (STENCIL, D10b: a packed image's plane) */

typedef struct dgl_renderbuffer dgl_renderbuffer;

typedef struct dgl_image_s {
    int kind;                       /* 0: none; DGL_IMG_* */
    int w, h;
    GLint ifmt;                     /* its internal format, as the program gave it */
    unsigned char *mem;             /* GL's copy (above) */
    dgl_texture *tex;               /* a texture's level ... */
    int level;
    dgl_renderbuffer *rb;           /* ... or a renderbuffer */
    /* (D10b) */
    int face;                       /* a cube texture's face (0-5: +X -X +Y -Y +Z -Z), else 0 */
    int samples;                    /* a multisample renderbuffer's samples (0: one) */
    unsigned char *stencil;         /* a packed depth-stencil image's 8-bit plane (GL's copy, rows as mem's), else NULL */
} dgl_image;

typedef struct dgl_fbo_target_s {
    int width, height;
    dgl_image color, depth;
    dgl_image stencil;              /* (D10b) the stencil attachment: on the cards only depth's own packed image */
    int draw_color;                 /* colour is drawn: a colour attachment, the draw buffer not GL_NONE */
    unsigned gen;                   /* changes whenever any of the above may have */
} dgl_fbo_target;

/* NULL with the window bound, else the bound framebuffer's images (made again when attachments or their textures
 * change). Only while dgl_fbo_complete() is it drawable. */
const dgl_fbo_target *dgl_fbo_now(void);
extern int dgl_fbo_bound;           /* a framebuffer object is bound (0: the window) */
int  dgl_fbo_complete(void);        /* the bound one is complete (glCheckFramebufferStatusEXT's COMPLETE) */
/* Before drawing, clearing or reading: 1 where it may go on; else GL_INVALID_FRAMEBUFFER_OPERATION_EXT is recorded */
int  dgl_fbo_ok(void);
void dgl_fbo_reset(void);           /* a new context: every object gone, the window bound */
void dgl_fbo_tex_changed(dgl_texture *t);   /* a texture's levels were made again (glTexImage2D) or it went */
/* glReadPixels from the bound framebuffer's colour: RGBA8 rows, GL's order; 0 when there is none to read */
int  dgl_fbo_read(int x, int y, int w, int h, unsigned char *rgba, int stride);
/* Depths 0..1 (rows up) from the bound framebuffer's depth attachment, or the window's (the back end's read_depth):
 * 1, or 0 with nothing to read (no depth attachment or buffer, or a back end that can't read it) */
int  dgl_read_depth(int x, int y, int w, int h, float *out);
/* (D10b) stencil values (rows up) from the bound framebuffer's stencil attachment, or the window's (the back end's
 * read_stencil): 1, or 0 with nothing to read */
int  dgl_read_stencil(int x, int y, int w, int h, unsigned char *out);
/* Around a swap with a framebuffer bound: the window drawn to meanwhile (the back ends' resolve, the snapshot) */
int  dgl_fbo_leave(void);
void dgl_fbo_return(int was);
int  dgl_fbo_buffer(int draw, GLenum mode); /* glDrawBuffer/glReadBuffer with one bound (1: handled) */
int  dgl_fbo_read_bound(void);      /* (D10b) the read binding is a framebuffer object (reads, copies: not the window) */
int  dgl_fbo_read_ok(void);         /* (D10b) ... complete (else GL_INVALID_FRAMEBUFFER_OPERATION_EXT recorded) */
/* (D10b) glBlitFramebufferEXT's destination pixels, resampled from the read target: the destination rectangle d
 * clipped to the draw target's w x h and the scissor into *r (x0, y0, x1, y1; empty: 0), and for it, rows up, RGBA8
 * colour, 0..1 depths and stencil values for what mask asks (malloc'd, freed by the caller). 0, or the GL error. */
GLenum dgl_blit_resample(const int s[4], const int d[4], GLbitfield mask, GLenum filter, int w, int h, int r[4],
                         unsigned char **rgba, float **depth, unsigned char **stencil);
int  dgl_fbo_query(GLenum p, double *v);    /* glGet's values it answers: the count, 0 none */

#endif
