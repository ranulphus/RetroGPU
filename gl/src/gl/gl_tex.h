/* gl_tex.h - textures: conversion and texture objects (GL's side; the
 * drawing back end keeps its own copy: src/backend/mga/mga_be.h). */
#ifndef DGL_GL_TEX_H
#define DGL_GL_TEX_H
#include "gl_state.h"
#include <stdint.h>

enum { DGL_ALPHA_OPAQUE, DGL_ALPHA_BINARY, DGL_ALPHA_GRADIENT };
/* Internal format classes (what the texture keeps of its texels). */
enum { DGL_IF_RGBA, DGL_IF_RGB, DGL_IF_RGB5_A1, DGL_IF_LUMINANCE, DGL_IF_LUMINANCE_ALPHA, DGL_IF_ALPHA,
       DGL_IF_INTENSITY, DGL_IF_INDEX,
       DGL_IF_DEPTH };          /* (D10, GL_ARB_depth_texture: rgba holds a 32-bit depth a texel, 0..2^32-1 for 0..1, as
                                 * precise as the internal format: dgl_depth_bits) */
int dgl_depth_bits(GLint internalformat);      /* a depth format's bits: 16, 24 (GL_DEPTH_COMPONENT too) or 32 */

/* texconv.c */
int      dgl_alpha_class(const unsigned char *rgba, long n);
int      dgl_to_rgba(GLenum format, const unsigned char *src, long n, unsigned char *dst);
int      dgl_ifmt_class(GLint internalformat);                 /* DGL_IF_*, -1 if not a GL 1.1 format */
void     dgl_apply_ifmt(int ifc, unsigned char *rgba, long n);  /* keep what the class keeps */
int      dgl_format_bytes(GLenum format);

/* pixpack.c: the packed pixel types (GL 1.2, GL_EXT_packed_pixels) with GL_RGB, or GL_RGBA and GL_BGRA. Out of line and,
 * under DJGPP, after all other code. dgl_px_error: 0 a pair GL takes, GL_INVALID_ENUM not a packed type,
 * GL_INVALID_OPERATION a format the type doesn't go with; dgl_px_bytes: a pixel's bytes (0: not a packed type). */
int      dgl_px_error(GLenum format, GLenum type);
int      dgl_px_bytes(GLenum type);
int      dgl_px_unpack(GLenum format, GLenum type, const unsigned char *src, long n, unsigned char *rgba);   /* 0, -1 */
int      dgl_px_pack(GLenum format, GLenum type, const unsigned char *rgba, long n, unsigned char *dst);     /* 0, -1 */
int      dgl_px_upload_ok(GLenum format, GLenum type);              /* (texture.c) 1, or 0 with the error recorded */
void     dgl_px_unpack_rows(GLenum format, GLenum type, const void *pixels, int w, int h, unsigned char *dst,
                            int dst_stride, int ifc);                  /* (texture.c's unpack, for a packed type) */
void     dgl_px_read_pixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, GLvoid *pixels);
void     dgl_px_get_tex_image(GLenum target, GLint level, GLenum format, GLenum type, GLvoid *pixels);

/* texture.c */
#define DGL_MAX_LEVELS 12

/* How a level's shadow copy holds its texels (texstore.c): RGBA8; RGB in 3 bytes; RGB565 quantised as the back end
 * quantises it, truncating (the NV layer's) or rounding (the Matrox's); one byte (luminance, alpha, intensity, grey
 * RGB); luminance and alpha. Every form but RGBA8 lives in px, read through dgl_level_span / dgl_level_rgba. */
enum { DGL_ST_RGBA8, DGL_ST_RGB8, DGL_ST_RGB565T, DGL_ST_RGB565R, DGL_ST_X8, DGL_ST_XA8 };

typedef struct {
    int      w, h;                 /* as uploaded */
    int      ifc;                  /* internal format class, DGL_IF_* */
    GLint    ifmt;                 /* the internal format as given */
    unsigned char *rgba;           /* shadow copy, RGBA8, already reduced to the class (DGL_ST_RGBA8) */
    unsigned char *px;             /* ... or held smaller (st), rgba NULL */
    int      st;                   /* DGL_ST_* */
    unsigned char *idx;            /* DGL_IF_INDEX instead: the colour indices */
    unsigned char *comp;           /* glCompressedTexImage2DARB's blocks as given (texcomp.c), or NULL */
    int      comp_size;
    unsigned char *stc;            /* (D10b) a packed depth-stencil level's stencil, a byte a texel beside rgba's
                                    * depths (GL_EXT_packed_depth_stencil), else NULL */
} dgl_level;
#define DGL_LEVEL_TEXELS(L)  ((L)->rgba || (L)->px)          /* (colour texels, as opposed to indices) */
#define DGL_LEVEL_DEFINED(L) ((L)->rgba || (L)->px || (L)->idx)

/* texstore.c */
int  dgl_st_bytes(int st);                                  /* bytes a texel */
void dgl_level_compact(dgl_level *L);   /* RGBA8 into the form the back end allows (dgl_backend.tex_store) */
void dgl_level_store_rows(dgl_level *L, const unsigned char *rgba, int x, int y, int w, int h, int narrow, int *box);
const unsigned char *dgl_level_span(const dgl_level *L, size_t i, long n, unsigned char *buf);
const unsigned char *dgl_level_rgba(const dgl_level *L, int slot);
const unsigned char *dgl_level_rgba_rect(const dgl_level *L, int slot, int x, int y, int w, int h);
void dgl_level_rgba_done(void);
int  dgl_level_uncompact(dgl_level *L);  /* back to RGBA8 (0, or -1 out of memory) */

/* A colour table (palette.c): 256 entries at most, reduced to its internal
 * format; gen changes with every load. */
typedef struct {
    unsigned char rgba[256 * 4];
    int      width;                 /* entries, a power of two; 0 = none */
    int      opaque;                /* every entry has alpha 255 */
    GLenum   ifmt;
    unsigned gen;
} dgl_palette;

typedef struct dgl_texture {
    GLuint   name;
    int      used;
    dgl_level level[DGL_MAX_LEVELS];
    GLenum   min_filter, mag_filter, wrap_s, wrap_t;  /* min_filter as drawn: DGL_TRILINEAR=1 makes a mipmapping
                                       one GL_LINEAR_MIPMAP_LINEAR (gl_min_filter is what the program set) */
    GLenum   gl_min_filter;
    GLfloat  max_aniso;             /* GL_TEXTURE_MAX_ANISOTROPY_EXT as set (1: none); dgl_tex_aniso: as drawn */
    int      aniso_on;              /* max_aniso above 1 (tested without the FPU in the drawing paths) */
    int      max_level;
    int      dirty;                 /* its levels changed since the back end's copy was made */
    dgl_palette *own;               /* its GL_TEXTURE_2D colour table, if loaded */
    void    *be;                    /* the drawing back end's part (its copy), NULL until it makes one */
    GLenum   target;                /* GL_TEXTURE_2D or GL_TEXTURE_CUBE_MAP_ARB once bound (0 before) */
    dgl_level (*faces)[DGL_MAX_LEVELS];   /* a cube map's faces 1-5 (-X, +Y, -Y, +Z, -Z; +X is level[]) */
    /* D10: GL_ARB_shadow's compare (GL_NONE or GL_COMPARE_R_TO_TEXTURE_ARB) and its function, GL_ARB_depth_texture's
     * mode (GL_LUMINANCE, GL_INTENSITY, GL_ALPHA), the border colour (GL_CLAMP and GL_CLAMP_TO_BORDER's) */
    GLenum   compare_mode, compare_func, depth_mode;
    GLfloat  border[4];
} dgl_texture;
/* A cube map's face (0 +X .. 5 -Z, GL's order) level, or a 2D texture's (face 0). */
#define DGL_FACE_LEVEL(t, f, l) ((f) ? &(t)->faces[(f) - 1][l] : &(t)->level[l])
/* Every texture object, in the table's order (texture.c). */
int dgl_texture_count(void);
void dgl_tex_mem_report(void);          /* DGL-TEXMEM: the shadow copies' bytes by class */
dgl_texture *dgl_texture_nth(int i);    /* NULL for an empty place */

/* Engine syncs (texture.c): everything drawn (the device's sync). */
int  dgl_sync(void);                            /* 0 = idle, -1 = timed out */

/* Texture traffic, printed and reset by DGL_STATS=2 (DGL-TEX). */
typedef struct {
    unsigned long uploads, upload_bytes;    /* whole textures written to VRAM */
    unsigned long sub_fast, sub_full;       /* glTexSubImage2D: rectangle written / whole re-upload */
    unsigned long sub_sync;                 /* rectangles written after waiting for the engine */
    unsigned long sub_iload;                /* rectangles written through the engine (ILOAD) */
    unsigned long sub_move;                 /* of sub_fast, those into a new block (sub_move) */
    unsigned long lut_loads;                /* palettes loaded into the texture LUT (TW8) */
    unsigned long renames, evictions, syncs;
} dgl_tex_counts;
extern dgl_tex_counts dgl_texc;

dgl_texture *dgl_unit_texture(int unit);        /* a unit's bound texture; NULL when none or incomplete */
dgl_texture *dgl_texture_named(GLuint name);    /* D10: the 2D texture or cube map of that name (NULL: none) */
dgl_texture *dgl_unit_texture_bound(void);      /* the active unit's bound GL_TEXTURE_2D object (NULL: none yet) */
int dgl_tex_level_alloc(dgl_texture *t, int level, int w, int h, int ifc, GLint ifmt);   /* a 2D level's GL copy made
                                                   anew, RGBA8 or 32-bit depths, contents unset: 0, -1 no memory */
int dgl_tex_face_level_alloc(dgl_texture *t, int face, int level, int w, int h, int ifc, GLint ifmt);   /* (D10b) */
dgl_texture *dgl_target_texture(GLenum target, int *face);     /* (D10b) a glTexImage target's texture and face */
/* A texture unit's environment (glTexEnv): the mode, its colour, and
 * GL_ARB_texture_env_combine's parameters for mode GL_COMBINE_ARB. */
typedef struct {
    GLenum  mode;
    GLfloat color[4];
    GLenum  combine_rgb, combine_alpha;
    GLenum  src_rgb[3], src_alpha[3], op_rgb[3], op_alpha[3];
    GLfloat rgb_scale, alpha_scale;
    GLfloat lod_bias;               /* GL_EXT_texture_lod_bias (GL_TEXTURE_FILTER_CONTROL_EXT); dgl_tex_lod_bias: as drawn */
    int     bias_on;                /* lod_bias not 0 */
} dgl_texenv;
/* What a back end draws with, the program's values with DGL_ANISO and DGL_LODBIAS applied, within the card's limits
 * (texture.c): an anisotropy of 1 or more, and a unit's level-of-detail bias. */
GLfloat dgl_tex_aniso(const dgl_texture *t);
GLfloat dgl_tex_lod_bias(int unit);
/* Whether either is other than none (integers only: a back end validating on every bind asks these first; GLQuake on
 * the P3's 7500 lost 6-14% to the float work when it didn't). */
extern int dgl_texq_aniso, dgl_texq_bias[2];  /* (texture.c; read at dgl_textures_reset) */
static inline int dgl_tex_aniso_on(const dgl_texture *t) { return t->aniso_on | dgl_texq_aniso; }
static inline int dgl_tex_lod_bias_on(int unit) { return unit < 2 && dgl_texq_bias[unit]; }
const dgl_texenv *dgl_tex_env(int unit);
int dgl_texture_units(void);                    /* ext.c: 2 with the G400's combiner, else 1 */
GLenum dgl_tex_env_mode(int unit);
const GLfloat *dgl_tex_env_color(int unit);
/* envexact.c: GL_DGL_texture_env_exact. glGetTexEnv's value of GL_DGL_TEXTURE_ENV_EXACT for the active unit, the back
 * end's answer (1: that was its name; 0: not); the extension's GL_EXTENSIONS entry (get.c) */
int dgl_env_exact_value(GLenum pname, GLfloat *v);
extern const char dgl_env_exact_ext[];
dgl_palette *dgl_bound_palette(void);          /* the bound texture's own table (created) */

dgl_level *dgl_bound_level(int level);          /* the active unit's bound texture's level (NULL: none) */
dgl_level *dgl_target_level(GLenum target, int level);  /* ... of GL_TEXTURE_2D or a cube face (NULL: none) */
int dgl_tex_target_ok(GLenum target);           /* GL_TEXTURE_2D, or a cube face where the card has cube maps */
dgl_texture *dgl_unit_cube(int unit);           /* a unit's cube map, NULL when none or its faces incomplete */
dgl_texture *dgl_unit_rect(int unit);           /* (D10b) a unit's rectangle texture, NULL when none or no level 0 */
dgl_texture *dgl_unit_target_texture(int unit, int pir_target);  /* (D10b) what a program's PIR_TEX_* target samples */

/* texcomp.c: S3TC (DXT1, 3, 5) blocks */
int  dgl_s3tc_format(GLenum f);
int  dgl_s3tc_size(GLenum f, int w, int h);     /* bytes of a w x h image's blocks */
void dgl_s3tc_decode(GLenum f, const unsigned char *src, int w, int h, unsigned char *dst);

/* palette.c */
void dgl_palettes_reset(void);
const dgl_palette *dgl_palette_for(const dgl_texture *t);           /* shared or its own */
const unsigned char *dgl_palette_texel(const dgl_palette *p, unsigned i);
void dgl_textures_reset(uint32_t heap_start, uint32_t heap_end);   /* every texture gone; the back end's memory */

#endif
