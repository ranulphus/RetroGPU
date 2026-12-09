/* fbo.c - GL_EXT_framebuffer_object (D10, gl/docs/dx9.md; gl_fbo.h): framebuffer and renderbuffer objects, their
 * completeness, and the bound one as the target the back end draws into.
 *
 * What this part offers: one colour attachment (a 2D texture's level 0, or an RGB/RGBA renderbuffer) and a depth
 * attachment (a depth texture's level 0, or a DEPTH_COMPONENT renderbuffer); a stencil attachment, another level or
 * a cube face make the framebuffer GL_FRAMEBUFFER_UNSUPPORTED_EXT, truthfully, as does what the back end can't draw
 * (its fbo_check). Objects are found by name each time, so a texture deleted or made again under an attachment is
 * seen at once (an attachment whose texture is gone is incomplete). Errors are the extension's. */
#include "gl_fbo.h"
#include "gl_state.h"
#include "gl_draw.h"
#include "../dgl/dgl.h"
#include "../backend/backend.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

struct dgl_renderbuffer {
    GLuint name;
    GLenum ifmt;
    int kind;                       /* DGL_IMG_*: STENCIL a stencil-only format (never drawn here: unsupported) */
    int w, h;
    unsigned char *mem;             /* RGBA8 or 32-bit depths, GL's row order */
    unsigned char *stc;             /* (D10b) a packed depth-stencil one's stencil bytes, else NULL */
};

typedef struct {
    GLenum type;                    /* GL_NONE, GL_TEXTURE or GL_RENDERBUFFER_EXT */
    GLuint name;
    GLint level;
    GLenum textarget;
} attach;

typedef struct {
    GLuint name;
    attach color, depth, stencil;
    GLenum draw_buffer, read_buffer;    /* GL_COLOR_ATTACHMENT0_EXT or GL_NONE */
} framebuffer;

#define MAX_OBJ 64
static framebuffer *fbs[MAX_OBJ];
static dgl_renderbuffer *rbs[MAX_OBJ];
static GLuint fb_next = 1, rb_next = 1;
static framebuffer *bound_fb;
static GLuint bound_rb;
static dgl_fbo_target cur;
static unsigned cur_gen;
int dgl_fbo_bound;

/* ---- Objects -------------------------------------------------------------- */

static framebuffer *fb_get(GLuint name, int create)
{
    int i, free_at = -1;
    for (i = 0; i < MAX_OBJ; i++) {
        if (fbs[i] && fbs[i]->name == name)
            return fbs[i];
        if (!fbs[i] && free_at < 0)
            free_at = i;
    }
    if (!create || free_at < 0)
        return NULL;
    if (!(fbs[free_at] = (framebuffer *)calloc(1, sizeof(framebuffer))))
        return NULL;
    fbs[free_at]->name = name;
    fbs[free_at]->draw_buffer = fbs[free_at]->read_buffer = GL_COLOR_ATTACHMENT0_EXT;
    return fbs[free_at];
}

static dgl_renderbuffer *rb_get(GLuint name, int create)
{
    int i, free_at = -1;
    for (i = 0; i < MAX_OBJ; i++) {
        if (rbs[i] && rbs[i]->name == name)
            return rbs[i];
        if (!rbs[i] && free_at < 0)
            free_at = i;
    }
    if (!create || free_at < 0)
        return NULL;
    if (!(rbs[free_at] = (dgl_renderbuffer *)calloc(1, sizeof(dgl_renderbuffer))))
        return NULL;
    rbs[free_at]->name = name;
    return rbs[free_at];
}

/* A new target: the back end told, the drawing state validated again. */
static void changed(void)
{
    cur_gen++;
    dgl_gl.dirty |= DGL_DIRTY_RASTER | DGL_DIRTY_TEXTURE;
}

void dgl_fbo_reset(void)
{
    int i;
    for (i = 0; i < MAX_OBJ; i++) {
        free(fbs[i]);
        if (rbs[i])
            free(rbs[i]->mem), free(rbs[i]->stc);
        free(rbs[i]);
        fbs[i] = NULL, rbs[i] = NULL;
    }
    fb_next = rb_next = 1;
    bound_fb = NULL, bound_rb = 0;
    dgl_fbo_bound = 0;
    dgl_draw_gate = NULL;
    memset(&cur, 0, sizeof cur);
    cur_gen++;
}

/* ---- Images and completeness ----------------------------------------------- */

static int color_class(int ifc) { return ifc == DGL_IF_RGBA || ifc == DGL_IF_RGB || ifc == DGL_IF_RGB5_A1; }

/* An attachment's image; *bad: it is attached but not an image this kind of attachment can take (incomplete) or
 * one this part doesn't draw (unsupported: 2). */
static void image_of(const attach *a, int kind, dgl_image *im, int *bad)
{
    dgl_caps c;
    memset(im, 0, sizeof *im);
    if (a->type == GL_NONE)
        return;
    dgl_get_caps(&c);
    if (a->type == GL_TEXTURE) {
        dgl_texture *t = dgl_texture_named(a->name);
        const int face = a->textarget >= GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB &&
                         a->textarget <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z_ARB ? (int)(a->textarget - GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB)
                                                                            : 0;
        const int cube = t && t->target == GL_TEXTURE_CUBE_MAP_ARB;
        dgl_level *L;
        if (!t || (cube && !t->faces)) { *bad = 1; return; }
        if (a->textarget == GL_TEXTURE_RECTANGLE_ARB ? a->level != 0 || !c.rect
            : (a->level != 0 || cube) && !c.fbo_levels) { *bad = 2; return; }   /* (D10b: levels and faces) */
        L = DGL_FACE_LEVEL(t, face, a->level);
        if (!L->rgba || L->w <= 0 || L->h <= 0 || L->comp) { *bad = 1; return; }
        if (kind == DGL_IMG_COLOR ? !color_class(L->ifc)
            : L->ifc != DGL_IF_DEPTH || (kind == DGL_IMG_STENCIL && !L->stc)) { *bad = 1; return; }
        im->kind = kind, im->w = L->w, im->h = L->h, im->ifmt = L->ifmt, im->mem = L->rgba;
        im->tex = t, im->level = a->level, im->face = face, im->stencil = L->stc;
    } else {
        dgl_renderbuffer *rb = rb_get(a->name, 0);
        if (!rb || !rb->mem || rb->w <= 0) { *bad = 1; return; }
        if (kind == DGL_IMG_STENCIL ? rb->kind == DGL_IMG_COLOR || (rb->kind == DGL_IMG_DEPTH && !rb->stc)
                                    : rb->kind != kind && !(kind == DGL_IMG_DEPTH && rb->stc)) {
            *bad = rb->kind == DGL_IMG_STENCIL ? 2 : 1;
            return;
        }
        if (rb->kind == DGL_IMG_STENCIL) { *bad = 2; return; }   /* (stencil-only: not drawn here) */
        im->kind = kind, im->w = rb->w, im->h = rb->h, im->ifmt = (GLint)rb->ifmt, im->mem = rb->mem, im->rb = rb;
        im->stencil = rb->stc;
    }
}

/* The bound framebuffer's status (GL_FRAMEBUFFER_COMPLETE_EXT or why not), its images into t. */
static GLenum status_of(const framebuffer *f, dgl_fbo_target *t)
{
    int bc = 0, bd = 0, bs = 0;
    memset(t, 0, sizeof *t);
    image_of(&f->color, DGL_IMG_COLOR, &t->color, &bc);
    image_of(&f->depth, DGL_IMG_DEPTH, &t->depth, &bd);
    image_of(&f->stencil, DGL_IMG_STENCIL, &t->stencil, &bs);
    if (bc == 1 || bd == 1 || bs == 1)
        return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT_EXT;
    if (!t->color.kind && !t->depth.kind && !t->stencil.kind && !bc && !bd && !bs)
        return GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT_EXT;
    if ((t->color.kind && t->depth.kind && (t->color.w != t->depth.w || t->color.h != t->depth.h)) ||
        (t->stencil.kind && t->depth.kind && (t->stencil.w != t->depth.w || t->stencil.h != t->depth.h)) ||
        (t->stencil.kind && t->color.kind && (t->stencil.w != t->color.w || t->stencil.h != t->color.h)))
        return GL_FRAMEBUFFER_INCOMPLETE_DIMENSIONS_EXT;
    if (t->stencil.kind && t->stencil.mem != t->depth.mem)
        bs = 2;                                 /* (D10b: a stencil only as the depth attachment's own packed image) */
    if (f->draw_buffer != GL_NONE && f->color.type == GL_NONE)
        return GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER_EXT;
    if (f->read_buffer != GL_NONE && f->color.type == GL_NONE)
        return GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER_EXT;
    if (bc == 2 || bd == 2 || bs == 2)
        return GL_FRAMEBUFFER_UNSUPPORTED_EXT;
    t->width = t->color.kind ? t->color.w : t->depth.w;
    t->height = t->color.kind ? t->color.h : t->depth.h;
    t->draw_color = t->color.kind && f->draw_buffer != GL_NONE;
    {
        dgl_caps c;
        dgl_get_caps(&c);
        if (!c.fbo || (dgl_be->fbo_check && !dgl_be->fbo_check(t)))
            return GL_FRAMEBUFFER_UNSUPPORTED_EXT;
    }
    return GL_FRAMEBUFFER_COMPLETE_EXT;
}

static GLenum cur_status;

/* The target again from the objects (each draw: cheap lookups by name). */
static void refresh(void)
{
    unsigned g = cur.gen;
    cur_status = status_of(bound_fb, &cur);
    cur.gen = g;
    if (cur_status == GL_FRAMEBUFFER_COMPLETE_EXT &&
        (dgl_ctx.width != cur.width || dgl_ctx.height != cur.height)) {
        dgl_ctx.width = cur.width, dgl_ctx.height = cur.height;
        changed();
    }
    if (cur.gen != cur_gen)
        cur.gen = cur_gen;
}

const dgl_fbo_target *dgl_fbo_now(void)
{
    if (!dgl_fbo_bound)
        return NULL;
    refresh();
    return &cur;
}

int dgl_fbo_complete(void)
{
    if (!dgl_fbo_bound)
        return 1;
    refresh();
    return cur_status == GL_FRAMEBUFFER_COMPLETE_EXT;
}

int dgl_fbo_ok(void)
{
    if (dgl_fbo_complete())
        return 1;
    dgl_gl_error(GL_INVALID_FRAMEBUFFER_OPERATION_EXT);
    return 0;
}

void dgl_fbo_tex_changed(dgl_texture *t)
{
    (void)t;
    if (dgl_fbo_bound)
        changed();
}

int dgl_fbo_read(int x, int y, int w, int h, unsigned char *rgba, int stride)
{
    const dgl_fbo_target *t = dgl_fbo_now();
    int r, c;
    if (!t || !t->color.kind || bound_fb->read_buffer == GL_NONE)
        return 0;
    if (dgl_be->fbo_readback)
        dgl_be->fbo_readback(&t->color);        /* (a card's surface into GL's copy first) */
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            int sx = x + c, sy = y + r;
            unsigned char *d = rgba + (size_t)r * stride + (size_t)c * 4;
            if (sx < 0 || sy < 0 || sx >= t->color.w || sy >= t->color.h)
                memset(d, 0, 4);
            else
                memcpy(d, t->color.mem + ((size_t)sy * t->color.w + sx) * 4, 4);
        }
    return 1;
}

int dgl_read_depth(int x, int y, int w, int h, float *out)
{
    const dgl_fbo_target *t = dgl_fbo_now();
    int r, c;
    if (!t) {
        if (!dgl_be->read_depth || !dgl_ctx.depth_bits)
            return 0;
        dgl_be->read_depth(x, y, w, h, out);
        return 1;
    }
    if (!t->depth.kind)
        return 0;
    if (dgl_be->fbo_readback)
        dgl_be->fbo_readback(&t->depth);
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            int sx = x + c, sy = y + r;
            out[(size_t)r * w + c] = sx < 0 || sy < 0 || sx >= t->depth.w || sy >= t->depth.h ? 0.0f
                : (float)(((const uint32_t *)t->depth.mem)[(size_t)sy * t->depth.w + sx] / 4294967295.0);
        }
    return 1;
}

int dgl_read_stencil(int x, int y, int w, int h, unsigned char *out)
{
    const dgl_fbo_target *t = dgl_fbo_now();
    int r, c;
    if (!t) {
        if (!dgl_be->read_stencil || !dgl_ctx.stencil_bits)
            return 0;
        dgl_be->read_stencil(x, y, w, h, out);
        return 1;
    }
    if (!t->stencil.kind || !t->stencil.stencil)
        return 0;
    if (dgl_be->fbo_readback)
        dgl_be->fbo_readback(&t->stencil);
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            int sx = x + c, sy = y + r;
            out[(size_t)r * w + c] = sx < 0 || sy < 0 || sx >= t->stencil.w || sy >= t->stencil.h ? 0
                : t->stencil.stencil[(size_t)sy * t->stencil.w + sx];
        }
    return 1;
}

int dgl_fbo_leave(void)
{
    if (!dgl_fbo_bound)
        return 0;
    dgl_fbo_bound = 0;
    dgl_draw_gate = NULL;
    dgl_ctx.width = dgl_ctx.win_w, dgl_ctx.height = dgl_ctx.win_h;
    changed();
    if (dgl_be->fbo)
        dgl_be->fbo(NULL);
    return 1;
}

void dgl_fbo_return(int was)
{
    if (!was)
        return;
    dgl_fbo_bound = 1;
    dgl_draw_gate = dgl_fbo_ok;
    changed();
    refresh();
    if (dgl_be->fbo)
        dgl_be->fbo(&cur);
}

/* ---- Renderbuffers ---------------------------------------------------------- */

GLboolean APIENTRY glIsRenderbufferEXT(GLuint name)
{
    return (GLboolean)(name && rb_get(name, 0) != NULL);
}

void APIENTRY glGenRenderbuffersEXT(GLsizei n, GLuint *names)
{
    GLsizei i;
    if (n < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        while (rb_get(rb_next, 0))
            rb_next++;
        names[i] = rb_next++;
    }
}

void APIENTRY glBindRenderbufferEXT(GLenum target, GLuint name)
{
    if (target != GL_RENDERBUFFER_EXT) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (name && !rb_get(name, 1)) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    bound_rb = name;
}

static void detach_rb(attach *a, GLuint name)
{
    if (a->type == GL_RENDERBUFFER_EXT && a->name == name)
        memset(a, 0, sizeof *a);
}

void APIENTRY glDeleteRenderbuffersEXT(GLsizei n, const GLuint *names)
{
    GLsizei i;
    int k;
    if (n < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        dgl_renderbuffer *rb = names[i] ? rb_get(names[i], 0) : NULL;
        if (!rb)
            continue;
        if (bound_rb == names[i])
            bound_rb = 0;
        if (bound_fb) {                         /* (detached from the bound framebuffer only, as the extension says) */
            detach_rb(&bound_fb->color, names[i]), detach_rb(&bound_fb->depth, names[i]);
            detach_rb(&bound_fb->stencil, names[i]);
            changed();
        }
        if (dgl_be->fbo_free)
            dgl_be->fbo_free(rb->mem);
        for (k = 0; k < MAX_OBJ; k++)
            if (rbs[k] == rb)
                rbs[k] = NULL;
        free(rb->mem), free(rb->stc);
        free(rb);
    }
}

void APIENTRY glRenderbufferStorageEXT(GLenum target, GLenum ifmt, GLsizei w, GLsizei h)
{
    dgl_renderbuffer *rb;
    dgl_caps c;
    int kind;
    if (target != GL_RENDERBUFFER_EXT) { dgl_gl_error(GL_INVALID_ENUM); return; }
    switch (ifmt) {
    case GL_RGB: case GL_RGBA: case GL_RGB4: case GL_RGB5: case GL_RGB8: case GL_RGB10: case GL_RGB12: case GL_RGB16:
    case GL_RGBA2: case GL_RGBA4: case GL_RGB5_A1: case GL_RGBA8: case GL_RGB10_A2: case GL_RGBA12: case GL_RGBA16:
    case GL_R3_G3_B2:
        kind = DGL_IMG_COLOR;
        break;
    case GL_DEPTH_COMPONENT: case GL_DEPTH_COMPONENT16_ARB: case GL_DEPTH_COMPONENT24_ARB:
    case GL_DEPTH_COMPONENT32_ARB:
        kind = DGL_IMG_DEPTH;
        break;
    case GL_STENCIL_INDEX: case GL_STENCIL_INDEX1_EXT: case GL_STENCIL_INDEX4_EXT: case GL_STENCIL_INDEX8_EXT:
    case GL_STENCIL_INDEX16_EXT:
        kind = DGL_IMG_STENCIL;                 /* (kept; a framebuffer with it is unsupported: stencil only packed) */
        break;
    case GL_DEPTH_STENCIL_EXT: case GL_DEPTH24_STENCIL8_EXT: {   /* (D10b: GL_EXT_packed_depth_stencil) */
        dgl_caps pc;
        dgl_get_caps(&pc);
        if (!pc.packed_ds) { dgl_gl_error(GL_INVALID_ENUM); return; }
        kind = DGL_IMG_DEPTH;
        break;
    }
    default:
        dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    dgl_get_caps(&c);
    if (w < 0 || h < 0 || w > c.max_texture_size || h > c.max_texture_size) { dgl_gl_error(GL_INVALID_VALUE); return; }
    if (!bound_rb || !(rb = rb_get(bound_rb, 0))) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    if (dgl_be->fbo_free)
        dgl_be->fbo_free(rb->mem);
    free(rb->mem), free(rb->stc);
    rb->mem = rb->stc = NULL;
    rb->w = rb->h = 0;
    if (w && h && !(rb->mem = (unsigned char *)calloc((size_t)w * h, 4))) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    if (w && h && (ifmt == GL_DEPTH_STENCIL_EXT || ifmt == GL_DEPTH24_STENCIL8_EXT) &&
        !(rb->stc = (unsigned char *)calloc((size_t)w * h, 1))) {
        free(rb->mem);
        rb->mem = NULL;
        dgl_gl_error(GL_OUT_OF_MEMORY);
        return;
    }
    rb->ifmt = ifmt, rb->kind = kind, rb->w = w, rb->h = h;
    if (kind == DGL_IMG_COLOR) {                /* (GL: a new image's contents are undefined; opaque black here) */
        long i;
        for (i = 0; i < (long)w * h; i++)
            rb->mem[i * 4 + 3] = 255;
    }
    changed();
}

void APIENTRY glGetRenderbufferParameterivEXT(GLenum target, GLenum pname, GLint *v)
{
    dgl_renderbuffer *rb;
    if (target != GL_RENDERBUFFER_EXT) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (!bound_rb || !(rb = rb_get(bound_rb, 0))) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    switch (pname) {
    case GL_RENDERBUFFER_WIDTH_EXT: v[0] = rb->w; break;
    case GL_RENDERBUFFER_HEIGHT_EXT: v[0] = rb->h; break;
    case GL_RENDERBUFFER_INTERNAL_FORMAT_EXT: v[0] = rb->ifmt ? (GLint)rb->ifmt : GL_RGBA; break;
    case GL_RENDERBUFFER_RED_SIZE_EXT: case GL_RENDERBUFFER_GREEN_SIZE_EXT: case GL_RENDERBUFFER_BLUE_SIZE_EXT:
    case GL_RENDERBUFFER_ALPHA_SIZE_EXT:
        v[0] = rb->kind == DGL_IMG_COLOR ? 8 : 0;
        break;
    case GL_RENDERBUFFER_DEPTH_SIZE_EXT: v[0] = rb->kind == DGL_IMG_DEPTH ? dgl_depth_bits((GLint)rb->ifmt) : 0; break;
    case GL_RENDERBUFFER_STENCIL_SIZE_EXT: v[0] = rb->kind == DGL_IMG_STENCIL || rb->stc ? 8 : 0; break;
    default: dgl_gl_error(GL_INVALID_ENUM); break;
    }
}

/* ---- Framebuffers ----------------------------------------------------------- */

GLboolean APIENTRY glIsFramebufferEXT(GLuint name)
{
    return (GLboolean)(name && fb_get(name, 0) != NULL);
}

void APIENTRY glGenFramebuffersEXT(GLsizei n, GLuint *names)
{
    GLsizei i;
    if (n < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        while (fb_get(fb_next, 0))
            fb_next++;
        names[i] = fb_next++;
    }
}

static void bind(framebuffer *f)
{
    int was = dgl_fbo_bound;
    if (f == bound_fb && (f != NULL) == (was != 0))
        return;
    bound_fb = f;
    dgl_fbo_bound = f != NULL;
    dgl_draw_gate = f ? dgl_fbo_ok : NULL;
    if (f) {
        refresh();
        if (cur_status == GL_FRAMEBUFFER_COMPLETE_EXT)
            dgl_ctx.width = cur.width, dgl_ctx.height = cur.height;
    } else {
        dgl_ctx.width = dgl_ctx.win_w, dgl_ctx.height = dgl_ctx.win_h;
        dgl_retarget();                         /* (the window's buffer, GL_FRONT or GL_BACK, again) */
    }
    changed();
    if (dgl_be->fbo)
        dgl_be->fbo(f ? &cur : NULL);
}

void APIENTRY glBindFramebufferEXT(GLenum target, GLuint name)
{
    framebuffer *f = NULL;
    if (target != GL_FRAMEBUFFER_EXT) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (name && !(f = fb_get(name, 1))) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    bind(f);
}

void APIENTRY glDeleteFramebuffersEXT(GLsizei n, const GLuint *names)
{
    GLsizei i;
    int k;
    if (n < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        framebuffer *f = names[i] ? fb_get(names[i], 0) : NULL;
        if (!f)
            continue;
        if (f == bound_fb)
            bind(NULL);                         /* (deleting the bound one binds the window) */
        for (k = 0; k < MAX_OBJ; k++)
            if (fbs[k] == f)
                fbs[k] = NULL;
        free(f);
    }
}

GLenum APIENTRY glCheckFramebufferStatusEXT(GLenum target)
{
    dgl_fbo_target t;
    if (target != GL_FRAMEBUFFER_EXT) { dgl_gl_error(GL_INVALID_ENUM); return 0; }
    if (!bound_fb)
        return GL_FRAMEBUFFER_COMPLETE_EXT;
    return status_of(bound_fb, &t);
}

static attach *attachment(GLenum a)
{
    if (!bound_fb) { dgl_gl_error(GL_INVALID_OPERATION); return NULL; }
    switch (a) {
    case GL_COLOR_ATTACHMENT0_EXT: return &bound_fb->color;
    case GL_DEPTH_ATTACHMENT_EXT: return &bound_fb->depth;
    case GL_STENCIL_ATTACHMENT_EXT: return &bound_fb->stencil;
    default: dgl_gl_error(GL_INVALID_ENUM); return NULL;      /* (GL_MAX_COLOR_ATTACHMENTS_EXT is 1) */
    }
}

void APIENTRY glFramebufferTexture2DEXT(GLenum target, GLenum a, GLenum textarget, GLuint texture, GLint level)
{
    attach *p;
    if (target != GL_FRAMEBUFFER_EXT) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (!(p = attachment(a)))
        return;
    if (texture) {
        dgl_texture *t = dgl_texture_named(texture);
        int cube = textarget >= GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB && textarget <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z_ARB;
        if (textarget != GL_TEXTURE_2D && !cube) { dgl_gl_error(GL_INVALID_ENUM); return; }
        if (!t || (cube != (t->target == GL_TEXTURE_CUBE_MAP_ARB))) { dgl_gl_error(GL_INVALID_OPERATION); return; }
        if (level < 0 || level >= DGL_MAX_LEVELS) { dgl_gl_error(GL_INVALID_VALUE); return; }
        p->type = GL_TEXTURE, p->name = texture, p->level = level, p->textarget = textarget;
    } else
        memset(p, 0, sizeof *p);
    changed();
    if (dgl_be->fbo)
        dgl_be->fbo(dgl_fbo_now());
}

void APIENTRY glFramebufferTexture1DEXT(GLenum target, GLenum a, GLenum textarget, GLuint texture, GLint level)
{
    (void)textarget, (void)level;
    if (target != GL_FRAMEBUFFER_EXT) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (!attachment(a))
        return;
    if (texture)
        dgl_gl_error(GL_INVALID_OPERATION);     /* (no 1D textures here) */
    else
        glFramebufferTexture2DEXT(target, a, GL_TEXTURE_2D, 0, 0);
}

void APIENTRY glFramebufferTexture3DEXT(GLenum target, GLenum a, GLenum textarget, GLuint texture, GLint level,
                                        GLint zoffset)
{
    (void)textarget, (void)level, (void)zoffset;
    if (target != GL_FRAMEBUFFER_EXT) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (!attachment(a))
        return;
    if (texture)
        dgl_gl_error(GL_INVALID_OPERATION);     /* (no 3D textures here) */
    else
        glFramebufferTexture2DEXT(target, a, GL_TEXTURE_2D, 0, 0);
}

void APIENTRY glFramebufferRenderbufferEXT(GLenum target, GLenum a, GLenum rbtarget, GLuint rb)
{
    attach *p;
    if (target != GL_FRAMEBUFFER_EXT || (rb && rbtarget != GL_RENDERBUFFER_EXT)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (!(p = attachment(a)))
        return;
    if (rb) {
        if (!rb_get(rb, 0)) { dgl_gl_error(GL_INVALID_OPERATION); return; }
        p->type = GL_RENDERBUFFER_EXT, p->name = rb, p->level = 0, p->textarget = 0;
    } else
        memset(p, 0, sizeof *p);
    changed();
    if (dgl_be->fbo)
        dgl_be->fbo(dgl_fbo_now());
}

void APIENTRY glGetFramebufferAttachmentParameterivEXT(GLenum target, GLenum a, GLenum pname, GLint *v)
{
    attach *p;
    if (target != GL_FRAMEBUFFER_EXT) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (!(p = attachment(a)))
        return;
    switch (pname) {
    case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE_EXT: v[0] = (GLint)p->type; break;
    case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME_EXT:
        if (p->type == GL_NONE) { dgl_gl_error(GL_INVALID_ENUM); return; }
        v[0] = (GLint)p->name;
        break;
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL_EXT:
        if (p->type != GL_TEXTURE) { dgl_gl_error(GL_INVALID_ENUM); return; }
        v[0] = p->level;
        break;
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_CUBE_MAP_FACE_EXT:
        if (p->type != GL_TEXTURE) { dgl_gl_error(GL_INVALID_ENUM); return; }
        v[0] = p->textarget == GL_TEXTURE_2D ? 0 : (GLint)p->textarget;
        break;
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_3D_ZOFFSET_EXT:
        if (p->type != GL_TEXTURE) { dgl_gl_error(GL_INVALID_ENUM); return; }
        v[0] = 0;
        break;
    default:
        dgl_gl_error(GL_INVALID_ENUM);
        break;
    }
}

/* ---- The draw and read buffers, queries ------------------------------------- */

/* glDrawBuffer/glReadBuffer while a framebuffer is bound (readpix.c asks): 1 handled here. */
int dgl_fbo_buffer(int draw, GLenum mode)
{
    if (!bound_fb)
        return 0;
    if (mode != GL_NONE && mode != GL_COLOR_ATTACHMENT0_EXT) {
        dgl_gl_error(mode >= GL_COLOR_ATTACHMENT0_EXT && mode <= GL_COLOR_ATTACHMENT3_EXT ? GL_INVALID_OPERATION
                     : mode == GL_FRONT || mode == GL_BACK || mode == GL_FRONT_AND_BACK || mode == GL_LEFT ||
                       mode == GL_FRONT_LEFT || mode == GL_BACK_LEFT ? GL_INVALID_OPERATION : GL_INVALID_ENUM);
        return 1;
    }
    if (draw)
        bound_fb->draw_buffer = mode;
    else
        bound_fb->read_buffer = mode;
    changed();
    if (dgl_be->fbo)
        dgl_be->fbo(dgl_fbo_now());
    return 1;
}

/* glGet's values while a framebuffer is bound, and the objects' bindings: the count (0: not ours). */
int dgl_fbo_query(GLenum p, double *v)
{
    const dgl_fbo_target *t;
    switch (p) {
    case GL_FRAMEBUFFER_BINDING_EXT: v[0] = bound_fb ? bound_fb->name : 0; return 1;
    case GL_RENDERBUFFER_BINDING_EXT: v[0] = bound_rb; return 1;
    case GL_MAX_COLOR_ATTACHMENTS_EXT: v[0] = 1; return 1;
    case GL_MAX_RENDERBUFFER_SIZE_EXT: {
        dgl_caps c;
        dgl_get_caps(&c);
        v[0] = c.max_texture_size;
        return 1;
    }
    default:
        break;
    }
    if (!(t = dgl_fbo_now()))
        return 0;
    switch (p) {
    case GL_RED_BITS: case GL_GREEN_BITS: case GL_BLUE_BITS: case GL_ALPHA_BITS:
        v[0] = t->color.kind ? 8 : 0;
        return 1;
    case GL_DEPTH_BITS: v[0] = t->depth.kind ? dgl_depth_bits(t->depth.ifmt) : 0; return 1;
    case GL_STENCIL_BITS: v[0] = t->stencil.kind ? 8 : 0; return 1;
    case GL_DRAW_BUFFER: v[0] = bound_fb->draw_buffer; return 1;
    case GL_READ_BUFFER: v[0] = bound_fb->read_buffer; return 1;
    case GL_DOUBLEBUFFER: v[0] = 0; return 1;
    default: return 0;
    }
}

/* ---- Mipmaps ---------------------------------------------------------------- */

/* Level L from level P (GL's copies; RGBA8 or 32-bit depths): each new texel a bilinear sample of P at its centre, as
 * Mesa's blit-based generation makes them (a 2x2 average where a size halves exactly; odd sizes, which
 * GL_ARB_texture_non_power_of_two allows, as its LINEAR blit samples them), edges clamped. */
static void downsample(const dgl_level *P, const unsigned char *src, dgl_level *L)
{
    int x, y, k;
    for (y = 0; y < L->h; y++) {
        const double v = (y + 0.5) * P->h / L->h - 0.5;
        int y0 = (int)floor(v), y1;
        const double fy = v - y0;
        y1 = y0 + 1 < P->h ? y0 + 1 : P->h - 1;
        y0 = y0 < 0 ? 0 : y0 >= P->h ? P->h - 1 : y0;
        for (x = 0; x < L->w; x++) {
            const double u = (x + 0.5) * P->w / L->w - 0.5;
            int x0 = (int)floor(u), x1;
            const double fx = u - x0;
            const double w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
            const size_t a = (size_t)y0 * P->w, b = (size_t)y1 * P->w;
            x1 = x0 + 1 < P->w ? x0 + 1 : P->w - 1;
            x0 = x0 < 0 ? 0 : x0 >= P->w ? P->w - 1 : x0;
            if (P->ifc == DGL_IF_DEPTH) {
                const uint32_t *s = (const uint32_t *)src;
                const double d = w00 * s[a + x0] + w10 * s[a + x1] + w01 * s[b + x0] + w11 * s[b + x1];
                ((uint32_t *)L->rgba)[(size_t)y * L->w + x] = d >= 4294967295.0 ? 0xFFFFFFFFu : (uint32_t)(d + 0.5);
            } else
                for (k = 0; k < 4; k++) {
                    const double c = w00 * src[(a + x0) * 4 + k] + w10 * src[(a + x1) * 4 + k] +
                                     w01 * src[(b + x0) * 4 + k] + w11 * src[(b + x1) * 4 + k];
                    L->rgba[((size_t)y * L->w + x) * 4 + k] = (unsigned char)(c + 0.5);
                }
        }
    }
}

/* One face's levels 1 to the last (1x1, or max_level) from its level 0; 0, or the GL error */
static GLenum gen_face(dgl_texture *t, int face)
{
    const dgl_level *L0 = DGL_FACE_LEVEL(t, face, 0);
    int last = 0, made = 0, l, w, h;
    if (!DGL_LEVEL_DEFINED(L0) || L0->comp)
        return GL_INVALID_OPERATION;
    for (w = L0->w, h = L0->h; (w > 1 || h > 1) && last < t->max_level && last < DGL_MAX_LEVELS - 1; last++)
        w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
    if (!last)
        return 0;
    if (dgl_be->tex_readback)
        dgl_be->tex_readback(t, face, 0);       /* (drawn into by the card: its texels first) */
    for (l = 1, w = L0->w, h = L0->h; l <= last; l++) {
        const dgl_level *P = DGL_FACE_LEVEL(t, face, l - 1);
        w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
        if (dgl_tex_face_level_alloc(t, face, l, w, h, P->ifc, P->ifmt) != 0)
            return GL_OUT_OF_MEMORY;
    }
    if (dgl_be->gen_mipmap)                     /* (the card's own: the levels it made stay drawn there) */
        made = dgl_be->gen_mipmap(t, face, 0, last);
    if (made > 0 && made < last && dgl_be->tex_readback)
        dgl_be->tex_readback(t, face, made);
    for (l = made + 1; l <= last; l++) {
        const dgl_level *P = DGL_FACE_LEVEL(t, face, l - 1);
        const unsigned char *src = dgl_level_rgba(P, 0);
        if (!src)
            return GL_OUT_OF_MEMORY;
        downsample(P, src, DGL_FACE_LEVEL(t, face, l));
    }
    return 0;
}

/* glGenerateMipmapEXT (D10b): a 2D texture's levels, or each of a cube map's six faces', made from level 0, on the
 * card where the back end can, the rest here; the back end's copy made again. */
void APIENTRY glGenerateMipmapEXT(GLenum target)
{
    dgl_texture *t;
    int f, nf = 1;
    GLenum e = 0;
    if (target == GL_TEXTURE_2D)
        t = dgl_unit_texture_bound();
    else if (target == GL_TEXTURE_CUBE_MAP_ARB && dgl_tex_target_ok(GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB)) {
        if (!(t = dgl_unit_cube(dgl_gl.active_unit))) { dgl_gl_error(GL_INVALID_OPERATION); return; }   /* (faces) */
        nf = 6;
    } else { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (!t) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    for (f = 0; f < nf && !e; f++)
        e = gen_face(t, f);
    if (e)
        dgl_gl_error(e);
    t->dirty = 1;
    dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
}
