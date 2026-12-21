/* gl_state.h - the GL state DOS-GL tracks (PRD §5.3, FR-ST-1..3). */
#ifndef DGL_GL_STATE_H
#define DGL_GL_STATE_H
#define GL_GLEXT_PROTOTYPES 1          /* DOS-GL defines the extension entry points */
#include <GL/gl.h>
#include <GL/glext.h>
#include "mga/prof.h"

/* DOS-GL's profiling stages (make PROF=1; DGL-PROF lines with DGL_STATS=2),
 * after the HAL's (mga/prof.h): time outside the library is app. */
enum {
    PROF_D_XFORM = PROF_CLIENT,     /* dgl_assemble: vertex fetch, transform, copies */
    PROF_D_VALID,                   /* the sink's begin: state into registers */
    PROF_D_CLIP,                    /* dgl_clip_polygon */
    PROF_D_PROJ,                    /* projection, culling */
    PROF_D_SETUP,                   /* draw_projected before setup_triangle; lines, points */
    PROF_D_TEX,                     /* glTexImage2D, glTexSubImage2D */
    PROF_D_CLEAR,                   /* glClear */
    PROF_D_DRAIN,                   /* SwapBuffers waiting for the engine */
    PROF_D_SWAP,                    /* the rest of SwapBuffers (flip, statistics) */
    /* PROF=2 only (DGL_PROF_FINE): inside xform and valid (docs/fe.md F0) */
    PROF_D_FXF,                     /* the fast path's vertex: fetch, transform, outcode, colour */
    PROF_D_FPRJ,                    /* ... its projection, texture coordinates and floors */
    PROF_D_FTRI,                    /* the fast path's triangle or sequence: area, cull, periods */
    PROF_D_RING,                    /* the fast path's writes into the DMA ring and its kicks */
    PROF_D_VIDLE,                   /* the sink's begin with no register group dirty */
    PROF_D_BATCH                    /* the fast path's draw: its set-up and loops */
};
#define PROF_D_VSYNC PROF_VSYNC     /* SwapBuffers waiting for retrace: the device's stage (mga/prof.h) */

/* PROF=2's stages, timed only in those builds: each switch costs about 40
 * cycles on a Pentium II, too much to leave in PROF=1's numbers. */
#if defined(MGA_PROF) && defined(DGL_PROF_FINE)
#  define DGL_FINE_SWITCH(c) PROF_SWITCH(c)
#  define DGL_FINE_BACK(o)   PROF_BACK(o)
#  define DGL_FINE_SCOPE(c)  PROF_SCOPE(c)
#else
static inline int dgl_fine_off(int c) { (void)c; return 0; }
#  define DGL_FINE_SWITCH(c) dgl_fine_off(c)
#  define DGL_FINE_BACK(o)   ((void)(o))
#  define DGL_FINE_SCOPE(c)  ((void)0)
#endif

/* Calls counted in profiling builds (DGL-PCNT lines). */
#ifdef MGA_PROF
typedef struct {
    unsigned long verts;            /* immediate-mode vertices (glVertex*, glArrayElement) */
    unsigned long binds;            /* glBindTexture */
    unsigned long xverts;           /* vertices transformed by the general path (vertex.c's cache misses) */
    unsigned long fverts;           /* ... and by the fast path (emit.c's) */
} dgl_pcount_t;
extern dgl_pcount_t dgl_pcount;
#  define DGL_PCOUNT(f) (dgl_pcount.f++)
#else
#  define DGL_PCOUNT(f) ((void)0)
#endif

/* Column-major 4x4, as GL stores matrices. */
typedef struct { GLfloat m[16]; } dgl_mat4;

enum { DGL_MV_DEPTH = 32, DGL_PROJ_DEPTH = 2, DGL_TEX_DEPTH = 2, DGL_PROGMAT_DEPTH = 4 };
/* D8: programs' coordinate sets and image units. The fixed function keeps its units (dgl_texture_units(): 1 or 2, its
 * state two wide); sets 2-7 and units 2-15 exist only for programs (their own state below, texture.c's bindings). */
enum { DGL_COORD_SETS = 8, DGL_IMAGE_UNITS = 16 };

typedef struct {
    dgl_mat4 *stack;
    int depth, max;
} dgl_mstack;

/* Dirty groups validated at draw time (FR-ST-1). */
enum {
    DGL_DIRTY_MVP     = 1u << 0,
    DGL_DIRTY_RASTER  = 1u << 1,     /* depth, blend, alpha test, fog, masks */
    DGL_DIRTY_TARGET  = 1u << 2,     /* scissor */
    DGL_DIRTY_TEXTURE = 1u << 3,
    DGL_DIRTY_FOG     = 1u << 4,
    DGL_DIRTY_CLIP    = 1u << 5      /* the viewport: what a primitive may draw (a clear ignores it) */
};

/* The groups of state a program's constants come from (gl_prog.h, D2), each with a generation its setters advance
 * (matrix.c's changed, light.c's light, light_model and material, texgen.c's texgen and glClipPlane, raster.c's
 * fog; every one at dgl_gl_reset): a program's table reads a group's constants again only when its generation
 * moved. */
enum { DGL_CG_MV, DGL_CG_PROJ, DGL_CG_TEX, DGL_CG_LIGHT, DGL_CG_TEXGEN, DGL_CG_FOG, DGL_CG_CLIP, DGL_CG_PROGRAM,
       DGL_CG_COUNT };
extern unsigned dgl_cgen[DGL_CG_COUNT];
#define DGL_CGEN_BUMP(g) (dgl_cgen[g]++)

/* A buffer object (GL_ARB_vertex_buffer_object, buffer.c): system memory. */
typedef struct dgl_buffer {
    GLuint name;
    GLsizeiptrARB size;
    void *data;
    GLenum usage, access;
    int mapped;
    unsigned serial, gen;              /* (X3b) its number for life, and its contents' generation: a back end's copy
                                        * in video memory is good while both match */
    struct {                           /* (nonfinite.c) its positions found finite: vertices lo .. nv - 1 of the
                                        * layout at ptr, for its contents' generation gen (nv 0: none yet) */
        unsigned gen;
        const void *ptr;
        GLsizei stride;
        GLenum type;
        GLint size, lo, nv;
    } nf;
} dgl_buffer;

/* Client-side array (glVertexPointer etc.). With a buffer object (buf), ptr
 * is an offset into it (dgl_buffer_address). */
typedef struct {
    GLint size;
    GLenum type;
    GLsizei stride;
    const void *ptr;
    int enabled;
    const dgl_buffer *buf;
} dgl_array;

/* A vertex after the modelview-projection transform: clip coordinates plus
 * attributes (colour 0..1, texture coordinates, eye distance for fog). */
typedef struct {
    float x, y, z, w;
    float r, g, b, a;
    float s, t;
    float s1, t1;                      /* texture unit 1 (GL_ARB_multitexture) */
    float eye_d;
    float tr, tr1;                     /* r of units 0 and 1 (cube maps), after the texture matrix */
    float br, bg, bb, ba;              /* two-sided lighting: the back's colour (light.c; the assembly picks) */
    float q, q1;                       /* D10: units 0 and 1's q where dgl_gl.tex_proj has their bit: s, t and r are
                                        * then not divided by it (the back end divides at each pixel, or folds q into
                                        * its 1/w: texq.c); else unset */
} dgl_cvtx;

/* Lighting's state (light.c, docs/dx7.md X2). Positions and directions in eye coordinates. */
typedef struct {
    int enabled;
    GLfloat ambient[4], diffuse[4], specular[4], position[4], spot_dir[3];
    GLfloat spot_exp, spot_cutoff, att[3];     /* constant, linear, quadratic */
} dgl_light;
typedef struct {
    GLfloat ambient[4], diffuse[4], specular[4], emission[4], shininess;
} dgl_material;
/* A texture coordinate's generation (texgen.c): its mode and planes (the eye plane in eye coordinates). */
typedef struct {
    GLenum  mode;
    GLfloat object[4], eye[4];
} dgl_texgen;

typedef struct {
    /* Matrices */
    GLenum      matrix_mode;
    dgl_mstack  mv, proj, tex, tex1;
    dgl_mat4    mv_stack[DGL_MV_DEPTH], proj_stack[DGL_PROJ_DEPTH], tex_stack[DGL_TEX_DEPTH],
                tex1_stack[DGL_TEX_DEPTH];
    dgl_mat4    mvp;                   /* proj * mv, valid unless DGL_DIRTY_MVP */
    int         tex_identity, tex1_identity;   /* texture matrices are the identity */
    int         tex_pm[2];             /* D10: a unit's texture matrix is projective (its last row not 0 0 0 1) */
    /* D10: units whose coordinates go to the back end projective (bit per unit; q in dgl_cvtx.q, q1): where the back
     * end divides at each pixel (proj_ok's bit 0, its caps' proj_tex) and the unit's q can differ from 1 by texgen on
     * Q or a projective texture matrix; and (texq.c) where the draw's vertices carry a q of their own (tex_vq).
     * Set at each draw's start (vertex.c). proj_ok: bit 0 the caps' proj_tex; bit 1 (texq.c) a q other than 1 was
     * given to set 0 or 1 (or an array of four), where the back end takes q (texq_ok) */
    unsigned    tex_proj;
    int         proj_ok;
    /* Enables */
    int depth_test, cull_face, blend, alpha_test, fog, scissor_test, texture_2d, dither;
    int texture_2d1;                   /* GL_TEXTURE_2D on texture unit 1 */
    int texture_cube[2];               /* GL_TEXTURE_CUBE_MAP_ARB per unit (above GL_TEXTURE_2D where both are on) */
    int active_unit, client_unit;      /* GL_ARB_multitexture: 0 or 1; D8: to the image units / coordinate sets */
    /* GL_ARB_multisample (D3): GL_MULTISAMPLE (on by default), alpha to coverage and to one, the sample coverage */
    int multisample, sample_a2c, sample_a2one, sample_coverage, sample_cov_invert;
    GLfloat sample_cov_value;
    /* Raster state */
    GLenum  depth_func, blend_src, blend_dst, alpha_func, cull_mode, front_face, shade_model;
    GLenum  fog_mode, polygon_mode;
    int     depth_mask;
    GLboolean color_mask[4];
    GLfloat alpha_ref;
    GLint   viewport[4], scissor[4];
    GLfloat clear_color[4];
    GLdouble clear_depth, depth_near, depth_far;
    GLfloat fog_density, fog_start, fog_end, fog_color[4];
    GLenum  hint_perspective, hint_fog;
    GLint   pack_align, unpack_align, unpack_row_length;
    /* Rasterisation extras (GL 1.1): point size and line width (screen-space
     * quads), polygon offset, and stencil state accepted with no stencil
     * buffer (0 bits: the test always passes, PRD §2.2). */
    GLfloat point_size, line_width, offset_factor, offset_units;
    int     offset_fill, stencil_test, shared_palette;
    GLenum  stencil_func, stencil_fail, stencil_zfail, stencil_zpass;
    GLint   stencil_ref, clear_stencil;
    GLuint  stencil_mask, stencil_writemask;
    GLenum  draw_buffer, read_buffer;
    /* Current vertex attributes and arrays */
    GLfloat cur_color[4], cur_tex[2], cur_tex1[2], cur_normal[3];
    GLfloat cur_texr[2];               /* r of each unit (cube maps: over q, as s and t are) */
    int     nrm_used, texr_used;        /* a normal or an r other than the default was given (glNormal, glTexCoord3,
                                         * arrays): till then vertices carry neither (the hot paths skip them) */
    dgl_array va, ca, ta, ta1;         /* ta1: unit 1's texture coordinates */
    dgl_array na;                      /* normals */
    /* Lighting (light.c) */
    int     lighting, color_material, normalize, rescale_normal, light_two_side, light_local_viewer;
    GLenum  color_material_face, color_material_mode;
    GLfloat light_model_ambient[4];
    dgl_light light[8];
    dgl_material material[2];          /* front, back */
    /* Clip planes and texture-coordinate generation (texgen.c) */
    GLfloat clip_plane[6][4];          /* eye coordinates */
    unsigned clip_enabled;             /* GL_CLIP_PLANEi: bit i */
    dgl_texgen texgen[2][4];           /* per unit: s, t, r, q */
    unsigned texgen_on[2];             /* per unit: GL_TEXTURE_GEN_S .. Q as bits 0..3 */
    /* Errors */
    GLenum      error;
    unsigned    dirty;
    /* (D7-D9's state last: the fixed function's fields at main's offsets, its hot ones where they were) */
    /* D7-D9 (progarb.c, raster.c): GL_ARB_vertex_program and GL_ARB_fragment_program's enables, environment
     * parameters (per target), the bound programs' local parameters, the program matrices (GL_MATRIX0-7_ARB);
     * the generic vertex attributes (current values, arrays, normalised arrays: bit i); the point parameters and
     * sprites (GL_COORD_REPLACE_ARB: bit per unit); two-sided and separate stencil (the back face's state) */
    int     vp_enabled, fp_enabled, vp_point_size, vp_two_side;
    GLfloat prog_env[2][96][4];
    const GLfloat (*prog_local[2])[4];
    dgl_mstack prog_mat[8];
    dgl_mat4 prog_mat_stack[8][DGL_PROGMAT_DEPTH];
    GLfloat vattr[16][4];
    dgl_array vattr_arr[16];
    /* D8: coordinate sets 2-7 (programs only): current coordinates as given (q not divided out), arrays, matrices */
    GLfloat cur_tcx[DGL_COORD_SETS - 2][4];
    dgl_array tax[DGL_COORD_SETS - 2];
    dgl_mstack texx[DGL_COORD_SETS - 2];
    dgl_mat4 texx_stack[DGL_COORD_SETS - 2][DGL_TEX_DEPTH];
    unsigned vattr_norm;
    GLfloat point_min, point_max, point_fade, point_att[3];
    int     point_sprite;
    unsigned coord_replace;
    int     stencil_two_side, active_face;     /* (active_face: 0 front, 1 back: EXT_stencil_two_side's) */
    /* (two back faces, as Mesa keeps them: b* GL_ATI_separate_stencil's (set with the front by the plain calls), e*
     * GL_EXT_stencil_two_side's own (set while the active face is the back, used while its test is on)) */
    GLenum  stencil_bfunc, stencil_bfail, stencil_bzfail, stencil_bzpass;
    GLint   stencil_bref;
    GLuint  stencil_bmask, stencil_bwritemask;
    GLenum  stencil_efunc, stencil_efail, stencil_ezfail, stencil_ezpass;
    GLint   stencil_eref;
    GLuint  stencil_emask, stencil_ewritemask;
    GLfloat texenv_color[16][4];        /* (texture.c's environment colours, mirrored for the programs' bindings) */
    unsigned ext_d79;                   /* the D7-D9 extensions this context offers (DGL_X_*: context.c from the caps):
                                         * their enables and calls are GL_INVALID_ENUM without */
    /* (D10b, gap 4) sets 0 and 1's coordinates as glTexCoord4 / glMultiTexCoord4 / a size-4 array's glArrayElement
     * gave them, q undivided, for programs (cur_tex, cur_tex1 and cur_texr keep them divided, for the fixed
     * function): bit u of tq_live while cur_tq[u] holds the coordinates now; tq_used, a q other than 1 was given (the
     * fixed function's vertex program then hands q on to a fragment program) */
    GLfloat cur_tq[2][4];
    unsigned tq_live;
    int     tq_used;
    int     texture_rect[2];            /* (D10b) GL_TEXTURE_RECTANGLE_ARB per unit (below cube maps, above 2D) */
    /* GL_EXT_fog_coord (fogcoord.c): the fog's source (GL_FRAGMENT_DEPTH_EXT or GL_FOG_COORDINATE_EXT), the current
     * coordinate and its array (size 1). fogc_live: the fixed function fogs by the vertices' own coordinates (that
     * source, fog on, no vertex program): vertex.c's general path puts each vertex's coordinate in eye_d, where every
     * back end's fog reads it, and no card's transform engine or fast path takes the draw (they fog by eye z).
     * fogc_given: a coordinate was given (display lists then keep them); ext_fogc: the context offers the extension
     * (the caps' fog_coord: its names GL_INVALID_ENUM without); attrib_depth: glPushAttrib's stack (GL_FOG_BIT) */
    GLenum  fog_src;
    GLfloat cur_fogc;
    dgl_array fca;
    int     fogc_live, fogc_given, ext_fogc, attrib_depth;
    /* (texq.c) texq_ok: the back end takes q in dgl_cvtx.q, q1 (the caps' proj_tex or q_rhw); tex_vq: the units of the
     * draw being assembled whose vertices carry a q of their own (glTexCoord4's, an array's): vertex.c's general
     * path gives their coordinates undivided, q in dgl_cvtx.q / q1 (their bits in tex_proj), and no card's transform
     * engine or fast path takes the draw */
    int     texq_ok;
    unsigned tex_vq;
} dgl_gl_state;

extern dgl_gl_state dgl_gl;
extern int dgl_prog_attr_used;          /* (D10b, vertex.c) a program attribute was given: lists keep them */
void dgl_prog_route_update(void);        /* (D10b, vertex.c) after a cube map or rectangle enable changes */
extern int dgl_ff_targets;              /* (D10b, vertex.c) a cube map or rectangle enabled on unit 0 or 1 */
void dgl_imm_keep_now(void);            /* (D10b, vertex.c) after dgl_progs_on or a list's compiling changes */
enum { DGL_X_VP = 1, DGL_X_FP = 2, DGL_X_SPRITE = 4, DGL_X_TWOSIDE = 8, DGL_X_SEPSTENCIL = 16, DGL_X_WRAP = 32,
       DGL_X_QUERY = 64 };

void dgl_gl_reset(void);                                  /* GL defaults for a w x h window */
void dgl_gl_set_window(int w, int h);
void dgl_gl_error(GLenum e);                              /* record the first error */
extern void (*dgl_gl_error_hook)(GLenum e, void *caller); /* context.c logs the first few */

/* The x87 control word inside drawing entry points. Games may run the FPU
 * at 24-bit precision (Quake 2 does, for its software renderer), where
 * libm's lrint returns 0 for everything and the setup maths loses bits:
 * drawing switches to 53-bit, round-to-nearest, exceptions masked (the
 * HAL's FPU_ENTER) and restores the caller's word. Host builds use SSE. */
#ifdef MGA_DJGPP
#  include "mga/fp.h"
#  define DGL_FPU_ENTER() FPU_ENTER()
#  define DGL_FPU_LEAVE() FPU_LEAVE()
#else
#  define DGL_FPU_ENTER() ((void)0)
#  define DGL_FPU_LEAVE() ((void)0)
#endif

/* Where primitives go (DGL_STATS=2 prints them every second as DGL-PRIMS). */
typedef struct {
    unsigned long begins, skipped;              /* primitives; skipped by validation */
    unsigned long tris_in, clipped, zero_area, culled;
    unsigned long seqs;                         /* fans and strips sent as one sequence of the WARPs' */
} dgl_prim_counts;
extern dgl_prim_counts dgl_prims;
extern unsigned long dgl_frame_no;            /* (context.c: swaps so far; a back end's traces) */

/* buffer.c */
const dgl_buffer *dgl_array_buffer(void);                 /* bound to GL_ARRAY_BUFFER_ARB, or NULL */
const dgl_buffer *dgl_element_buffer(void);               /* bound to GL_ELEMENT_ARRAY_BUFFER_ARB */
const void *dgl_buffer_address(const dgl_buffer *b, const void *p);
int dgl_buffer_query(GLenum p, double *v);                /* glGet* of the bindings */
void dgl_buffers_reset(void);
/* vertex.c: the arrays let go of a buffer being deleted */
void dgl_arrays_forget_buffer(const dgl_buffer *b);

/* light.c */
void dgl_light_reset(void);
void dgl_color_material_apply(void);
extern int dgl_nm_ok;                  /* the normal matrix is the modelview's (dgl_mvp clears it) */
void dgl_normal_matrix(float out[3][3]);   /* the normal matrix the vertices are lit with (rows: n_eye = nm n) */
/* The state needs the general vertex path (a back end's fast path transforms without it): lighting, clip
 * planes, texture-coordinate generation, fog by the vertices' own coordinates (GL_EXT_fog_coord), vertices with a q
 * of their own (texq.c). */
#define DGL_VTX_EXTRA() (dgl_gl.lighting | dgl_gl.clip_enabled | dgl_gl.texgen_on[0] | dgl_gl.texgen_on[1] | \
                         dgl_gl.texture_cube[0] | dgl_gl.texture_cube[1] | dgl_gl.fogc_live | (int)dgl_gl.tex_vq)
void dgl_eye_normal(const float n[3], float out[3]);       /* light.c: n into eye coordinates (normalised if asked) */

/* texgen.c */
int  dgl_mat_inverse(dgl_mat4 *r, const dgl_mat4 *m);
void dgl_texgen_reset(void);
int  dgl_clip_user_begin(void);                            /* a draw's planes; nonzero when any are enabled */
unsigned dgl_clip_user_code(const dgl_cvtx *v);
int  dgl_clip_user(const dgl_cvtx *in, int n, dgl_cvtx *out);   /* n 2: a segment; out holds n + 6 */

/* matrix.c */
void dgl_mat_identity(dgl_mat4 *r);
void dgl_mat_mul(dgl_mat4 *r, const dgl_mat4 *a, const dgl_mat4 *b);     /* r = a * b */
const dgl_mat4 *dgl_mvp(void);                            /* recomputed when dirty */
void dgl_matrix_reset(void);

/* clip.c: clip a convex polygon (in clip coordinates) against the near and
 * far planes and a guard band of +-g in x and y (NDC units); returns the
 * output vertex count (0 = rejected). out must hold n + 6 vertices. */
int dgl_clip_polygon(const dgl_cvtx *in, int n, dgl_cvtx *out, float gx, float gy);
/* Outcode of one vertex against the same planes (0 = inside all); a NaN distance sets its plane's bit. */
unsigned dgl_outcode(const dgl_cvtx *v, float gx, float gy);
/* !(d >= 0) as a quiet compare: set for a negative d and for NaN (unordered), the same as d < 0 for every number.
 * GCC makes it FLDZ, FUCOMP and FNSTSW on the x87, the instructions "d < 0" was (FCOMP); written "!(d >= 0)" it
 * becomes FTST, which 86Box's interpreter (not its recompiler) answers "greater" for a NaN, so Loop A would see NaN
 * vertices inside where a Pentium sees them outside. */
#define DGL_NGE0(d) (!__builtin_isgreaterequal((d), 0.0f))

/* Non-finite vertices (docs/backend-interface.md, "Non-finite vertices"): a primitive with a NaN or an infinity in a
 * vertex's x, y, z or w is dropped whole, on the paths where it would otherwise reach a card. DGL_COLD: their code,
 * out of line and, under DJGPP, placed after all other code (the linker script's *(.ro*) comes after every .text and
 * .text.* section), so that it moves no hot function: GLQuake's speed on the Matrox cards moves 1-3% with code
 * layout alone. Not the cold attribute: GCC would take a call to one for a rare path, and move the caller's code
 * after it (the clipper's cuts) into .text.unlikely. */
#if defined(__GNUC__) && defined(MGA_DJGPP)
#define DGL_COLD __attribute__((noinline, section(".rodata.dgl_cold")))
#elif defined(__GNUC__)
#define DGL_COLD __attribute__((noinline))
#else
#define DGL_COLD
#endif
/* DGL_COLD code that runs once or on demand and that no hot function of its file reaches: built for size
 * (mga/types.h's MGA_COLD_ONCE) */
#define DGL_COLD_ONCE MGA_COLD_ONCE
/* Four floats (a position) not all finite, by their bits (an exponent of all ones): no FPU compare, the words read
 * as they are (no load into the x87; may_alias: no copy through the stack either). */
typedef unsigned dgl_bits32 __attribute__((may_alias));
static inline int dgl_nf4(const float *p)
{
    const dgl_bits32 *u = (const dgl_bits32 *)p;
    return (int)((((u[0] & 0x7F800000u) + 0x00800000u) | ((u[1] & 0x7F800000u) + 0x00800000u) |
                  ((u[2] & 0x7F800000u) + 0x00800000u) | ((u[3] & 0x7F800000u) + 0x00800000u)) >> 31);
}
/* raster.c: the alpha test to draw, for a back end whose card has one (docs/backend-interface.md, "Alpha-0
 * fragments"): 1 on, with its function and reference; 0 off. The application's own, or GL_GREATER 0 where blending
 * makes a source alpha of 0 leave the colour buffer as it was and nothing else a fragment does would be lost: asked
 * in the raster group's validation (DGL_DIRTY_RASTER), never each draw. dgl_query_active: query.c's (an occlusion
 * query counting: its fragments must all reach it). */
int dgl_alpha_test_eff(GLenum *func, GLfloat *ref);
extern int dgl_query_active;
/* Where a primitive was dropped (the note's word for it; no strings in the hot objects' code sections) */
enum { DGL_NF_CLIP, DGL_NF_CLIP_MADE, DGL_NF_ASSEMBLY, DGL_NF_FAST, DGL_NF_POLY, DGL_NF_PROG, DGL_NF_USER_CLIP };
int dgl_nf_cvtx(const dgl_cvtx *v, int n, int where);   /* clip.c: the first non-finite position's index + 1 */
/* clip.c: a drop's note (nonfinite.c's dgl_nf_note, from dglInit; NULL in the host unit tests): the vertex's clip
 * position, its index in the draw (-1: not known) and where it was dropped (DGL_NF_*) */
extern void (*dgl_nf_hook)(const float *clip, GLint idx, int where);
/* nonfinite.c: for a transform engine (it reads positions and the matrix itself). dgl_tnl_nf_state, once a draw: its
 * MVP matrix and, with planes enabled, the user clip planes all finite; dgl_tnl_nf_pos: the draw's positions all
 * finite (a buffer object's looked at once a generation). 0: the engine isn't to take the draw (the CPU's path then
 * drops the primitives with such vertices). The engines test the positions as they copy or pack them (DGL_NF_BITS)
 * and ask dgl_tnl_nf_pos only when one isn't finite there, or before a draw they couldn't take back once begun. */
int dgl_tnl_nf_state(void);
int dgl_tnl_nf_pos(GLsizei count, const GLint *idx, GLint first);
int dgl_mvp_nonfinite(void);            /* nonfinite.c: the MVP matrix not all finite */
/* A float's word with bit 31 set when it isn't finite (an exponent of all ones), else clear: or'ed over the words of
 * the positions a packer copies, one test after (no FPU compare, no branch a word) */
#define DGL_NF_BITS(u) (((unsigned)(u) & 0x7F800000u) + 0x00800000u)

/* i / 255.0f for each byte (vertex.c): the quotients, not their products
 * with 1/255, without a divide. (i / 255 repeats i's eight bits forever, so
 * it is never halfway between two floats: the table's constants are the
 * divides' results at any x87 precision.) */
extern const float dgl_ub_f[256];
#define DGL_UB(c) (dgl_ub_f[(unsigned char)(c)])

/* GL_EXT_fog_coord (fogcoord.c; out of line and, under DJGPP, after all other code: -ffunction-sections) */
void  dgl_fogc_update(void);            /* after the fog's enable or source, or the vertex program's enable, changes */
int   dgl_fogc_source(GLfloat v);       /* glFog*'s source (raster.c): 1 set, 0 refused (GL_INVALID_ENUM) */
float dgl_fogc_vertex(GLint i, const void *imm);   /* the draw's vertex i's coordinate (imm: its immediate vertices) */
float dgl_fogc_eye(GLint i);            /* ... the general path's (vertex.c: in eye_d; the draw's source by its plans) */
void  dgl_fogc_element(GLint i);        /* glArrayElement: the coordinate array's element i made current */
void  dgl_fogc_keep(int index);         /* immediate mode's vertex index: the current coordinate kept with it */
float *dgl_fogc_snapshot_imm(int count);            /* (lists.c) a compiled primitive's coordinates, or NULL: none */
float *dgl_fogc_snapshot_arrays(GLint lo, GLint hi);
void  dgl_fogc_list_use(const float *snap, int n);  /* (lists.c) a list's primitive plays: its coordinates */
void  dgl_fogc_list_done(void);
int   dgl_fogc_query(GLenum p, double *v);          /* (get.c) glGet* of its state; 0: not its name */
/* texq.c (gl_draw.h has the rest): a q other than 1 given to set 0 or 1, or an array of four for one, where
 * dgl_gl.proj_ok hasn't bit 1 yet: each vertex's q kept from now on, divided at each pixel */
void  dgl_texq_given(void);

/* D8: units and coordinate sets (ext.c, vertex.c, matrix.c) */
extern int dgl_progs_on;                /* vertex.c: bit 0 vertex, bit 1 fragment programs on (raster.c keeps it) */
int dgl_coord_sets(void);               /* GL_MAX_TEXTURE_COORDS_ARB with programs, else the fixed function's units */
int dgl_active_units(void);             /* units glActiveTexture selects (image units and coordinate sets) */
int dgl_ff_unit(void);                  /* the active unit has fixed-function state; else GL_INVALID_OPERATION, 0 */
dgl_array *dgl_tc_array(int set);       /* a coordinate set's array (ta, ta1, tax[]) */
dgl_mstack *dgl_tex_mstack(int set);    /* a coordinate set's texture matrix stack (tex, tex1, texx[]) */

#endif
