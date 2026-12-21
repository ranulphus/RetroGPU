/* backend.h - GL's drawing back end (docs/backend-interface.md, B0 v2;
 * docs/b1.md): one table of functions for GL's drawing, on a device
 * (rg/device.h). The Matrox one is src/backend/mga; the software one comes
 * in B2.
 *
 * Drawing is today's sink (gl_draw.h's dgl_sink, in clip space): install
 * puts the back end's begin, triangle, line, point, end and fast there, so
 * vertex.c calls them through the same pointers as before. A texture is
 * made drawable inside the back end's begin, so tex_ready is the back end's
 * own business; GL tells it when levels change (t->dirty, tex_sub) and when
 * a texture goes (tex_free). */
#ifndef DGL_BACKEND_H
#define DGL_BACKEND_H
#include "rg/device.h"
#include "../gl/gl_state.h"
#include "../gl/gl_tex.h"
#include "../gl/gl_fbo.h"
#include "pir/pir.h"

/* What glGet and the extensions report. The caller zeroes the struct before caps (dgl_get_caps does), so a back
 * end leaves alone what its card can't do. */
typedef struct {
    const char *renderer;           /* GL_RENDERER's chip ("DOS-GL on ...") */
    int texture_units;              /* 1, or 2 */
    int max_texture_size;
    int sub_narrow;                 /* glTexSubImage2D tells tex_sub only the texels that changed (0: the rectangle
                                     * given) */
    float max_anisotropy;           /* GL_EXT_texture_filter_anisotropic's limit; 0 or 1: none (not advertised) */
    float max_lod_bias;             /* GL_EXT_texture_lod_bias: biases within +-this; 0: none (not advertised) */
    int dot3;                       /* GL_ARB_texture_env_dot3's combines (with two units or more) */
    int cube;                       /* GL_ARB_texture_cube_map (the back end draws dgl_unit_cube's) */
    int hw_tnl;                     /* draws go through the card's transform engine (GL_DGL_hw_tnl; DGL_TNL=0: no) */
    int max_samples;                /* GL_ARB_multisample: the most samples a context can get here; 0 or 1: none */
    /* D10 (gl/docs/dx9.md): */
    int proj_tex;                   /* projective coordinates divided at each pixel (dgl_gl.tex_proj's units carry q) */
    int depth_tex;                  /* GL_ARB_depth_texture: DGL_IF_DEPTH levels drawn (and GL_ARB_shadow's compare,
                                     * GL_EXT_shadow_funcs: all eight functions) */
    int border_clamp;               /* GL_ARB_texture_border_clamp (and the border colour drawn) */
    int fbo;                        /* GL_EXT_framebuffer_object: the back end's fbo hook draws into attachments */
    /* D7-D9 (gl/docs/dx9.md): */
    int arb_vp, arb_fp;             /* GL_ARB_vertex_program, GL_ARB_fragment_program (the card runs them; the
                                     * back end's prog_native says what fits) */
    int tex_coords, tex_image_units;    /* programs' coordinate sets and image units (GL_MAX_TEXTURE_COORDS_ARB,
                                         * GL_MAX_TEXTURE_IMAGE_UNITS_ARB); 0: texture_units */
    int point_sprite;               /* GL_ARB_point_sprite and GL_ARB_point_parameters */
    int stencil_sides;              /* 2: GL_EXT_stencil_two_side (own reference and masks a face); 1: only
                                     * GL_ATI_separate_stencil (functions and operations a face); 0: neither */
    int stencil_wrap;               /* GL_EXT_stencil_wrap */
    int occlusion_query;            /* GL_ARB_occlusion_query: the counter's bits */
    int no_fp_shadow;               /* GL_ARB_fragment_program_shadow's targets not drawn by its fragment programs
                                     * (else offered with arb_fp and depth_tex) */
    /* D10b and the gaps (gl/docs/dx9.md): */
    int npot;                       /* GL_ARB_texture_non_power_of_two: any size, mipmapped, every wrap */
    int rect;                       /* GL_ARB_texture_rectangle (GL_EXT/NV_texture_rectangle): level 0, clamped
                                     * wraps, unnormalised coordinates */
    int packed_ds;                  /* GL_EXT_packed_depth_stencil: DEPTH24_STENCIL8 renderbuffers and textures, a
                                     * stencil attached as depth's own image */
    int fbo_levels;                 /* any level, and a cube texture's faces, as attachments (0: 2D level 0 only) */
    int fbo_blit;                   /* GL_EXT_framebuffer_blit (the back end's blit; else the front end copies) */
    int fbo_samples;                /* GL_EXT_framebuffer_multisample: renderbuffers of up to this many samples
                                     * (GL_MAX_SAMPLES_EXT); 0: not offered */
    int fog_coord;                  /* GL_EXT_fog_coord: the back end fogs each vertex by dgl_cvtx.eye_d on its CPU
                                     * path (the front end puts the vertex's fog coordinate there, its sign kept, and
                                     * gives such draws neither its tnl nor its fast hook: gl/src/gl/fogcoord.c) */
    int q_rhw;                      /* (texq.c) units in dgl_gl.tex_proj (s, t, r undivided, q in dgl_cvtx.q, q1) drawn
                                     * on the CPU path by dividing them at the vertex and multiplying the 1/w the card
                                     * interpolates the textures by with one q (dgl_texq_fold): glTexCoord4's q
                                     * divided at each pixel where the units share it. (Without this or proj_tex: q
                                     * divided at the vertices, as given) */
} dgl_caps;

/* D7/D8: what a program costs on the card (GL_PROGRAM_NATIVE_*), from the back end's compile (prog_native) */
typedef struct {
    int instructions, temps, params, attribs, addr, alu, tex, indirections;
    int under_limits;               /* GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB */
} dgl_prog_native;
void dgl_get_caps(dgl_caps *c);     /* ext.c: the back end's caps, zeroed first and made consistent */

/* The back end's counters (DGL_STATS, DGL_FRAMES). */
typedef struct {
    uint32_t tris;                  /* triangles set up by the CPU */
    uint32_t tris_offloaded;        /* ... and by the card's own setup (the WARP) */
    uint32_t tris_tnl;              /* of those, transformed by the card too (the Radeons' engine, X3) */
    uint32_t mem_used;              /* texture memory in use (bytes) */
    /* (X3b, DGL-TNLSTAT: the engine's draws so far; those fogged; those given back to the CPU's path for fog or for
     * being small; a buffer object's vertices found in video memory, and converted there) */
    uint32_t tnl_draws, tnl_fogged, tnl_fog_cpu, tnl_small_cpu, tnl_vbo_hits, tnl_vbo_made;
    /* (DGL-TNLSTAT, the R300 and NV30 back ends: program draws whose vertices the CPU fetched one at a time
     * (dgl_prog_fetch, inline: not from the arrays' memory); vertex programs compiled for the card; the CPU's waits
     * for the card (room in its ring or queue, fences) and their time, where the back end measures them; the fixed
     * function's draws whose vertices went inline, packed by the CPU, not from the arrays' memory) */
    uint32_t tnl_prog_fetched, tnl_vs_made, tnl_waits, tnl_wait_us, tnl_inline;
    /* (DGL-TNLSTAT, the R300 and NV30 back ends' kept copies, kcache.h: those freed for room (dead, or not drawn
     * lately) once the card had finished with them; the waits for the card when none could be) */
    uint32_t tnl_vbo_evicted, tnl_vbo_drops;
} dgl_be_stats;

typedef struct dgl_backend {
    const char *name;
    const rg_device *dev;           /* the device it draws on */
    void (*caps)(dgl_caps *c);

    /* Drawing */
    void (*install)(void);          /* its drawing into dgl_sink (after each open) */
    /* GL_ARB_multisample (D3), after install: buffers for up to `samples` samples a pixel (the back end's own, in
     * the card's memory; the device's stay single-sample): the count it gave, 0 none (or NULL: never). resolve
     * then averages them into the buffer drawn to (dgl_ctx.draw_front's), at a swap and before any read. */
    int  (*msaa)(int samples);
    void (*resolve)(void);
    void (*clear)(GLbitfield mask); /* colour, depth: dgl_gl's values, scissor and masks */
    void (*synced)(void);           /* the device's sync completed: queued drawing has read everything */

    /* Textures */
    int  (*tex_sub)(dgl_texture *t, int level, int x, int y, int w, int h);   /* a rectangle of its levels
                                       changed: 1 written into its copy, 0 the copy is stale (t->dirty) */
    void (*tex_free)(dgl_texture *t);                               /* its back-end part gone */
    int  (*tex_info)(const dgl_texture *t, int rgba_bits[4]);       /* its copy: resident (1), bits a component */
    void (*tex_reset)(uint32_t mem_start, uint32_t mem_end);        /* every texture freed: a new context's memory */
    void (*tex_change)(dgl_texture *t);     /* GL's copy of its levels is about to change (glTexImage2D,
                                       glTexSubImage2D): drawing kept that samples it is done first (the
                                       software back end's tiles); NULL: nothing reads GL's copy later */
    int  (*tex_store)(int ifc, GLint ifmt); /* how GL's copy of a plain RGB level may be held (texstore.c):
                                       DGL_ST_RGB565T or R (as this back end quantises it), DGL_ST_RGB8 (drawn at
                                       eight bits), or DGL_ST_RGBA8 (every level as RGBA8: also NULL) */

    /* D10: GL_EXT_framebuffer_object (gl/gl_fbo.h). fbo: the target changed (the bound framebuffer's images, NULL the
     * window again); fbo_check: whether the back end draws this complete one (0: GL_FRAMEBUFFER_UNSUPPORTED_EXT;
     * NULL: every one); fbo_readback: an image it drew into, copied into GL's copy (glReadPixels, NULL: GL's copy is
     * drawn into); fbo_free: a renderbuffer's memory goes; tex_readback: a texture's level it drew into, into GL's copy
     * (glGetTexImage, glGenerateMipmapEXT, glTexSubImage2D). */
    void (*fbo)(const dgl_fbo_target *t);
    int  (*fbo_check)(const dgl_fbo_target *t);
    void (*fbo_readback)(const dgl_image *im);
    void (*fbo_free)(const void *mem);
    void (*tex_readback)(dgl_texture *t, int face, int level);   /* (D10b: a cube texture's face, else 0) */
    /* The window's depths 0..1 at GL's (x, y) (rows up), for glReadPixels and depth textures' copies (D10); outside
     * the buffer 0. NULL: not read (GL_DEPTH_COMPONENT reads are then GL_INVALID_OPERATION). */
    void (*read_depth)(int x, int y, int w, int h, float *out);
    /* D7/D8: a program compiled as the card would run it, for its native counts (NULL: the program's own counts,
     * under the limits: the soft renderer's) */
    void (*prog_native)(const pir_prog *p, dgl_prog_native *n);
    /* D9: GL_ARB_occlusion_query: begin counts samples passed from now (into a query's slot), end stops; poll: the
     * result once the card has it (1; 0 not yet), wait: until it has (NULL: the soft renderer's counter) */
    void (*query_begin)(int slot);
    void (*query_end)(int slot);
    int  (*query_poll)(int slot, uint32_t *samples, int wait);
    /* D10b. blit: glBlitFramebufferEXT from the read target to the draw target (src or dst NULL: the window), its
     * rectangles x0, y0, x1, y1 in GL's rows-up pixels, mask GL_*_BUFFER_BIT, filter GL_NEAREST/LINEAR, the scissor
     * as dgl_gl has it; 1 done, 0 the front end writes GL's copies of the draw target's images instead (a window
     * destination must be the back end's: fbo.c's dgl_blit_resample makes its pixels). gen_mipmap: levels base+1 to
     * last of a face made from base on the card, returning the last it made (base: none; the front end makes the
     * rest). copy_depth: glCopyTex(Sub)Image2D from the read target's depth into a depth texture's existing level
     * (dx, dy in it; sx, sy rows up in the source): 1 done on the card, 0 not (the front end reads and uploads).
     * read_stencil: the window's stencil at GL's (x, y), rows up (NULL: not read). */
    int  (*blit)(const dgl_fbo_target *src, const int srect[4], const dgl_fbo_target *dst, const int drect[4],
                 GLbitfield mask, GLenum filter);
    int  (*gen_mipmap)(dgl_texture *t, int face, int base, int last);
    int  (*copy_depth)(dgl_texture *t, int face, int level, int dx, int dy, int sx, int sy, int w, int h);
    void (*read_stencil)(int x, int y, int w, int h, unsigned char *out);

    /* Diagnostics */
    void (*stats)(dgl_be_stats *s);
    void (*prof_micro)(void);       /* DGL_STATS=3 in PROF=1 builds: single operations' costs (or NULL) */

    /* (at the end: every other field keeps its place) The card's 3D draws 16-bit pixels only as RGB555 (the
     * ViRGE/DX's and the Trio3D's): dglInit's colour fit (context.c's fit_colour) opens a 15-bit mode where a program
     * asks for 16 bits, or for a depth the card doesn't draw, and refuses 16 bits asked for exactly. */
    int draws_555;
    /* GL_DGL_texture_env_exact (gl/src/gl/envexact.c): 1 where the back end draws GL unit `unit`'s environment as now
     * set exactly (dgl_tex_env(unit) on the texture bound to it, its base format: RGBA with none; the other unit as it
     * is), 0 where it draws an approximation, which it says once (DGL-WARN) when it draws it. The decision the back
     * end's combine builder makes when it draws (that code, not a copy of its rules), with nothing written to the card.
     * NULL: every environment GL defines is drawn exactly (the software renderer; the R300 and NV30 back ends, which
     * generate a fragment program for each). Never on a drawing path: DGL_COLD. */
    int (*env_exact)(int unit);

    /* (at the end too) Its big tables (vertex caches, index and staging buffers) made on the heap at its first context,
     * before tex_reset and install, and kept: 0 done (or made already), -1 no memory (dglInit fails, saying so); NULL:
     * none. As statics they were in every program's image whatever its card: 2 MB of the Radeons', the GeForces' and
     * the Rage 128's in GLQuake's on a Matrox, which put its heap under QDOS's 16 MB minimum on Loop A's 64 MB PC
     * under GLOS (2026-12-17). */
    int (*tables)(void);
} dgl_backend;

extern const dgl_backend dgl_mga_backend, dgl_soft_backend, dgl_tnt2_backend, dgl_r128_backend, dgl_radeon_backend,
                         dgl_nv10_backend, dgl_r300_backend, dgl_nv30_backend, dgl_savage_backend,
                         dgl_pm2_backend, dgl_sis6326_backend, dgl_virge_backend;
extern const dgl_backend dgl_sis_win_backend;   /* (W5: the SiS 6326's GLOS window, backend.c's through window.c) */
int dgl_r300_wanted(void);           /* the Radeon device found an R300-family chip: its own back end (RX5) */
int dgl_nv10_wanted(void);           /* the TNT2 device found an NV1x: Celsius's back end (DGL_NV_CLASS=95: not) */
int dgl_tnt2_drawn(void);            /* the TNT2 device's chip has the TNT classes (not the NV34's: Rankine, below) */
int dgl_nv30_wanted(void);           /* the TNT2 device found an NV34: Rankine's back end (FX4) */
extern const dgl_backend *dgl_be;   /* the one in use (the Matrox one until a context opens on another device) */

#endif
