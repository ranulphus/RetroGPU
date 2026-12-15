/* backend.c - DOS-GL's drawing back end on the S3 ViRGE/DX and the Trio3D (backend.h; RetroGPU's docs/virge.md, V4,
 * the plan of 2026-12-14 as revised): GL's drawing on the ViRGE device (hal/src/rg/virge.c) through the ViRGE layer's
 * 3D triangle (hal/src/virge/tri.c: the host's set-up of each triangle into the engine's registers). The Trio3D has
 * the same engine and takes the same calls.
 *
 * Glide's ViRGE back end (glide/src/backend/virge/virge.c, V5) is the model for what the chip can't do; the shape is
 * the Savage4's and the Permedia 2's, with a CPU front half of its own (clip, project, cull, offset):
 *   - 16-bit pixels as RGB555 only: a 15-bit mode (context.c's fit_colour, by this table's draws_555), Z16;
 *   - the engine takes unsigned window coordinates and has no 3D scissor (tri.c clips to the whole target), so every
 *     primitive is cut on the CPU: in clip space to the near and far planes and a guard band, then in window space,
 *     exactly, to the rectangle the viewport, the scissor and the window share (window position, depth, colour and
 *     fog linear on the screen, as the engine steps them; texture coordinates perspective-correct: 1/w, s/w and t/w
 *     linear). Lines and points are widened to quads first and cut the same way. Every vertex the engine is given
 *     lies inside the target (tests/unit/test_virgebe.c);
 *   - coverage at OpenGL's pixel centres with the top-left rule: tri.c's own, so no bias here (Glide's 64th of a pixel
 *     was the Voodoo's edge rule);
 *   - textures in square slots of at least 8 x 8 (a non-square one repeated to fill its slot, s and t scaled to it),
 *     ARGB1555 (opaque, or one-bit alpha) or ARGB4444 (graded alpha), their mipmaps packed after the base level, in
 *     the device's memory after the buffers (vram.h's heap), evicted oldest first. The engine always wraps. Every
 *     upload waits for the engine first (virge_tex_load), so a freed block is reused at once;
 *   - the chip's own level at each pixel (tri.c's D, a plane through the vertices' levels), one filter a triangle
 *     (GL's choice at its centre where the two filters differ);
 *   - environments: GL_REPLACE and GL_DECAL as the engine's DECAL (the texel), GL_MODULATE as its MODULATE; the
 *     texel blended by the vertex's alpha as MODULATE by a white vertex (the Trio3D's DECAL mixes the vertex's colour
 *     in then: docs/virge.md, Glide's case);
 *   - blending: SRC_ALPHA, ONE_MINUS_SRC_ALPHA by the texel's alpha or the vertex's; ZERO, ONE (and a colour mask
 *     that writes nothing) as a depth-only draw, by the vertex's alpha 0;
 *   - fog per vertex on textured triangles (the engine's: the fog factor in the vertex's alpha), triangles split in
 *     clip space where the factor changes fast;
 *   - clears by the 2D engine on the colour buffer and Z, the engine idle before and after; swaps the device's.
 * What the chip can't do is drawn the nearest way it can and said once (DGL-WARN virge: ...). */
#include "../backend.h"
#include "../../dgl/dgl.h"
#include "../../gl/gl_draw.h"
#include "../mga/vram.h"
#include "rg/virge_dev.h"
#include "virge/virge.h"
#include "mga/prof.h"
#include "mga/fp.h"
#include "mga/x87math.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GUARD 4.0f                      /* clip space: the clipper's x and y planes, NDC units either side */
#define MAX_LOG2 9                      /* the engine's largest texture: 512 x 512 */
#define MIN_LOG2 3                      /* slots at least 8 x 8 (a flat texture's rows 8 bytes at least: tri.c; textures
                                           of 2 texels or fewer are untested on the card) */
#define POLY_MAX 16                     /* a polygon after both cuts: 9 from the clipper, 4 more at most */
#define SPAN_MAX 14.0f                  /* textures repeated across a triangle without perspective: U's 31 bits hold
                                           16 (tri.c, 2^(27 - s) to a texel); more go through the perspective path */

/* A texture's copy in VRAM: a square slot, GL's levels 0 to levels - 1 in it at the engine's mipmap places */
typedef struct {
    uint32_t block;                     /* the heap's block: the base level's first texel */
    int      fmt;                       /* VIRGE_TEX_ARGB1555 or VIRGE_TEX_ARGB4444 */
    int      log2;                      /* the slot: 2^log2 texels a side */
    int      levels;                    /* GL's levels in it */
    float    ks, kt;                    /* GL's s and t to the slot's: its width and height over the slot's side */
    int      lw, lh;                    /* GL's base level: 2^lw x 2^lh */
    int      keeps_alpha;               /* GL's format has alpha (RGBA, alpha, luminance-alpha, intensity) */
    int      has_alpha;                 /* ... and some texel's is below 1 */
    unsigned stamp;
    unsigned palgen;
    const dgl_palette *pal;
} vtex;

static unsigned stamp;
static uint32_t tris, lines_, points_, uploads_, evicts_, dropped_nf;
static int warned[32];

enum { W_SIZE, W_MEM, W_ENV, W_DECAL_RGBA, W_BLEND, W_ALPHA_TEST, W_FOG_UNTEX, W_FOG_SOURCE, W_MASK, W_BPP, W_MODALPHA,
       W_CLAMP, W_STENCIL };

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        DGL_WARN("DGL-WARN virge: %s", what);
    }
}

/* ---- Textures ------------------------------------------------------------- */

static int log2_of(int v) { int l = 0; while ((1 << l) < v) l++; return l; }
static int mipmapped(GLenum f) { return f != GL_NEAREST && f != GL_LINEAR; }
static int min_linear(GLenum f) { return f == GL_LINEAR || f == GL_LINEAR_MIPMAP_NEAREST || f == GL_LINEAR_MIPMAP_LINEAR; }

static uint8_t q4[256];

static void q_tables(void)
{
    static int ready;
    unsigned v;
    if (ready)
        return;
    for (v = 0; v < 256; v++)
        q4[v] = (uint8_t)((v * 15 + 127) / 255);
    ready = 1;
}

/* Plain RGB levels held by GL as RGB565 truncated (texstore.c): their top five bits of each channel are the 555 this
 * back end makes, so GL's copies take half the memory and the texels are the same */
static int tex_store(int ifc, GLint ifmt)
{
    (void)ifc, (void)ifmt;
    return DGL_ST_RGB565T;
}

static void tex_drop(dgl_texture *t)
{
    vtex *x = (vtex *)t->be;
    if (x) {
        dgl_vram_free(x->block);        /* (no wait: the next upload into it waits for the engine first) */
        free(x);
        t->be = NULL;
    }
}

/* Room for size bytes, the oldest textures evicted for it (keep's not) */
static int room(uint32_t size, uint32_t *block, const dgl_texture *keep)
{
    while (dgl_vram_alloc(size, block) != 0) {
        dgl_texture *old = NULL, *u;
        int i, n = dgl_texture_count();
        for (i = 0; i < n; i++)
            if ((u = dgl_texture_nth(i)) && u->be && u != keep &&
                (!old || ((vtex *)u->be)->stamp < ((vtex *)old->be)->stamp))
                old = u;
        if (!old)
            return -1;
        tex_drop(old);
        dgl_texc.evictions++, evicts_++;
    }
    return 0;
}

/* GL's level i as RGBA8: the front end's copy, or a paletted one's colours (expanded: freed by the caller) */
static const uint8_t *level_src(dgl_texture *t, int i, const dgl_palette *pal, unsigned char **expanded)
{
    const dgl_level *l = &t->level[i];
    *expanded = NULL;
    if (pal) {
        int k;
        if ((*expanded = (unsigned char *)malloc((size_t)l->w * l->h * 4)) != NULL)
            for (k = 0; k < l->w * l->h; k++)
                memcpy(*expanded + 4 * k, dgl_palette_texel(pal, l->idx[k]), 4);
        return *expanded;
    }
    return dgl_level_rgba(l, i);
}

/* GL's level (w x h texels, RGBA8) into the slot's level of the same number, repeated to fill it, in the chip's
 * format: ARGB1555 by truncation (the 555 of GL's RGB565T copies), ARGB4444 rounded */
static void put_level(const vtex *x, int level, const uint8_t *s, int w, int h)
{
    static uint16_t *tmp;
    static size_t tmp_n;
    const int n = 1 << (x->log2 - level);
    virge_texture vt;
    int i, j;
    if ((size_t)n * n > tmp_n) {
        uint16_t *p = (uint16_t *)malloc((size_t)n * n * sizeof *p);
        if (!p)
            return;
        free(tmp);
        tmp = p, tmp_n = (size_t)n * n;
    }
    q_tables();
    for (j = 0; j < n; j++) {
        const uint8_t *row = s + (size_t)(j % h) * (size_t)w * 4;
        uint16_t *d = tmp + (size_t)j * n;
        if (x->fmt == VIRGE_TEX_ARGB1555)
            for (i = 0; i < n; i++) {
                const uint8_t *p = row + (size_t)(i % w) * 4;
                d[i] = (uint16_t)((p[3] >= 128 ? 0x8000u : 0u) | (unsigned)(p[0] >> 3) << 10 | (unsigned)(p[1] >> 3) << 5 |
                                  (unsigned)(p[2] >> 3));
            }
        else
            for (i = 0; i < n; i++) {
                const uint8_t *p = row + (size_t)(i % w) * 4;
                d[i] = (uint16_t)((unsigned)q4[p[3]] << 12 | (unsigned)q4[p[0]] << 8 | (unsigned)q4[p[1]] << 4 |
                                  q4[p[2]]);
            }
    }
    memset(&vt, 0, sizeof vt);
    vt.offset = x->block, vt.fmt = x->fmt, vt.log2size = x->log2, vt.levels = 1;
    virge_tex_load(&vt, level, tmp);
}

/* The texture's copy, made or made again when its levels changed. NULL: draw untextured. */
static vtex *prepare(dgl_texture *t)
{
    PROF_SCOPE(PROF_D_TEX);
    vtex *x = (vtex *)t->be;
    const dgl_level *l0 = &t->level[0];
    const dgl_palette *pal = l0->idx ? dgl_palette_for(t) : NULL;
    int lw, lh, L, n, i, cls = DGL_ALPHA_OPAQUE, fmt;
    uint32_t size;
    if (x && !t->dirty && (!pal || (x->pal == pal && x->palgen == pal->gen))) {
        x->stamp = ++stamp;
        return x;
    }
    if (!DGL_LEVEL_DEFINED(l0))
        return NULL;
    lw = log2_of(l0->w), lh = log2_of(l0->h);
    if ((1 << lw) != l0->w || (1 << lh) != l0->h || lw > MAX_LOG2 || lh > MAX_LOG2) {
        warn_once(W_SIZE, "a texture larger than 512 or not a power of two: drawn untextured");
        return NULL;
    }
    L = lw > lh ? lw : lh;
    if (L < MIN_LOG2)
        L = MIN_LOG2;
    for (n = 1; n < DGL_MAX_LEVELS && n <= t->max_level; n++) {
        const dgl_level *l = &t->level[n];
        int w = l0->w >> n ? l0->w >> n : 1, h = l0->h >> n ? l0->h >> n : 1;
        if (!(pal ? l->idx != NULL : DGL_LEVEL_TEXELS(l)) || l->w != w || l->h != h)
            break;
        if (w == 1 && h == 1) {
            n++;
            break;
        }
    }
    if (pal || (l0->ifc != DGL_IF_RGB && l0->ifc != DGL_IF_LUMINANCE))
        for (i = 0; i < n && cls != DGL_ALPHA_GRADIENT; i++) {
            const dgl_level *l = &t->level[i];
            unsigned char *exp;
            const uint8_t *src = level_src(t, i, pal, &exp);
            const int c = src ? dgl_alpha_class(src, (long)l->w * l->h) : DGL_ALPHA_GRADIENT;
            free(exp);
            if (c > cls)
                cls = c;
        }
    fmt = cls == DGL_ALPHA_GRADIENT ? VIRGE_TEX_ARGB4444 : VIRGE_TEX_ARGB1555;
    size = virge_tex_bytes(fmt, L, n);
    tex_drop(t);
    if (!(x = (vtex *)calloc(1, sizeof *x)) || room(size, &x->block, t) != 0) {
        free(x);
        dgl_level_rgba_done();
        warn_once(W_MEM, "out of texture memory: a texture drawn untextured");
        return NULL;
    }
    x->fmt = fmt, x->log2 = L, x->levels = n, x->lw = lw, x->lh = lh;
    x->ks = (float)l0->w / (float)(1 << L), x->kt = (float)l0->h / (float)(1 << L);
    x->keeps_alpha = pal || (l0->ifc != DGL_IF_RGB && l0->ifc != DGL_IF_LUMINANCE);
    x->has_alpha = cls != DGL_ALPHA_OPAQUE;
    for (i = 0; i < n; i++) {
        const dgl_level *l = &t->level[i];
        unsigned char *exp;
        const uint8_t *src = level_src(t, i, pal, &exp);
        if (src)
            put_level(x, i, src, l->w, l->h);
        free(exp);
    }
    dgl_level_rgba_done();
    x->stamp = ++stamp;
    x->pal = pal;
    x->palgen = pal ? pal->gen : 0;
    t->be = x;
    t->dirty = 0;
    dgl_texc.uploads++, uploads_++;
    dgl_texc.upload_bytes += size;
    return x;
}

/* ---- State ------------------------------------------------------------------ */

/* The target as the last validation found it (the device's layout and the buffer drawn to) */
static struct {
    int ok;
    uint32_t colour_off, z_off;
    int pitch, z_pitch, bpp, w, h;
} tg;

static int valid_ok, skip_all, fogging;
static const dgl_texture *valid_tex;
static float vx_s, vx_o, vy_s, vy_o, vz_s, vz_o;
static int rect[4];                     /* the viewport, the scissor and the window's rectangle: x0, y0, x1, y1 */
static vtex *cur_x;                     /* the texture drawn (NULL: none) */
static virge_texture vt;                /* ... its engine words as last sent */
static GLenum cur_min, cur_mag;
static int lin_split;                   /* the filters differ in kind: one a triangle, GL's at its centre */
static float lod_bias;
static int col_white;                   /* the vertices' colour white (the engine's DECAL lit; MODULATE by white) */
enum { A_GL, A_ZERO, A_FOG };
static int alpha_as;                    /* what the vertices' alpha carries: GL's, 0 (a depth-only draw), the fog */

/* GL's comparison (GL_NEVER .. GL_ALWAYS) as the engine's (0 never, 1 >, 2 =, 3 >=, 4 <, 5 !=, 6 <=, 7 always: the new
 * value against the stored, as VTRI found it) */
static const int zfunc_of[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static uint32_t ub(float v)
{
    const float f = clamp01(v) * 255.0f + 0.5f;
    return (uint32_t)f;
}

static void cut(int *c, int x0, int y0, int x1, int y1)
{
    if (x0 > c[0]) c[0] = x0;
    if (y0 > c[1]) c[1] = y0;
    if (x1 < c[2]) c[2] = x1;
    if (y1 < c[3]) c[3] = y1;
}

/* The window (or the target's size), the scissor, and with draw the viewport, top-down: x0, y0, x1, y1 */
static void scissor(int draw, int *c)
{
    int h = dgl_ctx.height;
    c[0] = 0, c[1] = 0, c[2] = tg.w, c[3] = tg.h;
    if (dgl_gl.scissor_test)
        cut(c, dgl_gl.scissor[0], h - (dgl_gl.scissor[1] + dgl_gl.scissor[3]), dgl_gl.scissor[0] + dgl_gl.scissor[2],
            h - dgl_gl.scissor[1]);
    if (draw)
        cut(c, dgl_gl.viewport[0], h - (dgl_gl.viewport[1] + dgl_gl.viewport[3]),
            dgl_gl.viewport[0] + dgl_gl.viewport[2], h - dgl_gl.viewport[1]);
    if (c[2] < c[0]) c[2] = c[0];
    if (c[3] < c[1]) c[3] = c[1];
}

/* The buffer drawn to and the depth buffer, from the device (after every open and swap: DGL_DIRTY_TARGET) */
static void target(void)
{
    rg_surface s;
    uint32_t a, b;
    tg.ok = rg_virge_layout(&a, &b, &tg.z_off, &tg.z_pitch, &tg.pitch, &tg.bpp) == 0 &&
            rg_virge_device.surface(dgl_ctx.draw_front ? RG_SURF_FRONT : RG_SURF_BACK, &s) == 0;
    if (!tg.ok)
        return;
    tg.colour_off = s.off, tg.w = s.width, tg.h = s.height;
    virge_3d_target(tg.colour_off, tg.pitch, tg.bpp == 24 ? 24 : 16, tg.w, tg.h, tg.z_off, tg.z_pitch);
}

static void validate(void)
{
    dgl_texture *t0 = dgl_gl.texture_2d ? dgl_unit_texture(0) : NULL;
    const dgl_texenv *e = dgl_tex_env(0);
    int env = VIRGE_TEXENV_MODULATE, blend = VIRGE_BLEND_NONE, depth_only = 0, fog;
    char asrc = 'v';                    /* the source alpha blending reads: the vertex's, the texel's, one */
    if (valid_ok && t0 == valid_tex && !(t0 && (t0->dirty || t0->level[0].idx)) &&
        !(dgl_gl.dirty & (DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP)))
        return;
    vx_s = dgl_gl.viewport[2] * 0.5f, vx_o = dgl_gl.viewport[0] + dgl_gl.viewport[2] * 0.5f;
    vy_s = -dgl_gl.viewport[3] * 0.5f, vy_o = dgl_ctx.height - (dgl_gl.viewport[1] + dgl_gl.viewport[3] * 0.5f);
    vz_s = (float)((dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    vz_o = (float)(dgl_gl.depth_near + (dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    if (!valid_ok || (dgl_gl.dirty & DGL_DIRTY_TARGET))
        target();
    scissor(1, rect);
    skip_all = !tg.ok || rect[2] <= rect[0] || rect[3] <= rect[1];
    if (tg.ok && tg.bpp != 15) {
        warn_once(W_BPP, "3D at 15 bits only (RGB555): nothing drawn");
        skip_all = 1;
    }
    /* Depth */
    if (dgl_gl.depth_test && tg.z_pitch)
        virge_3d_state(zfunc_of[(dgl_gl.depth_func - GL_NEVER) & 7u], dgl_gl.depth_mask);
    else
        virge_3d_state(-1, 0);
    /* Writes: none of the colour's (a colour mask of nothing, or ZERO, ONE) is a depth-only draw */
    if (!dgl_gl.color_mask[0] && !dgl_gl.color_mask[1] && !dgl_gl.color_mask[2])
        depth_only = 1;
    else if (!dgl_gl.color_mask[0] || !dgl_gl.color_mask[1] || !dgl_gl.color_mask[2])
        warn_once(W_MASK, "a partial colour mask writes every channel (the engine writes all or none)");
    if (dgl_gl.blend && dgl_gl.blend_src == GL_ZERO && dgl_gl.blend_dst == GL_ONE)
        depth_only = 1;
    if (depth_only && !(dgl_gl.depth_test && dgl_gl.depth_mask && tg.z_pitch))
        skip_all = 1;                   /* (nothing written at all) */
    /* The texture and its environment */
    cur_x = NULL;
    col_white = 0;
    if (t0 && !depth_only)
        cur_x = prepare(t0);
    if (cur_x) {
        cur_min = t0->min_filter, cur_mag = t0->mag_filter;
        lin_split = min_linear(cur_min) != (cur_mag == GL_LINEAR);
        lod_bias = dgl_tex_lod_bias_on(0) ? dgl_tex_lod_bias(0) : 0.0f;
        switch (e->mode) {
        case GL_REPLACE:                /* C = Ct, A = At (Af for RGB and luminance) */
            env = VIRGE_TEXENV_DECAL;
            asrc = !cur_x->keeps_alpha ? 'v' : cur_x->has_alpha ? 't' : '1';
            break;
        case GL_DECAL:                  /* C = Ct for RGB (Cf (1 - At) + Ct At for RGBA), A = Af */
            env = VIRGE_TEXENV_DECAL;
            if (cur_x->has_alpha)
                warn_once(W_DECAL_RGBA, "GL_DECAL with an RGBA texture drawn as the texel (its alpha not mixed)");
            break;
        case GL_MODULATE:               /* C = Cf Ct, A = Af At */
            env = VIRGE_TEXENV_MODULATE;
            asrc = cur_x->has_alpha ? 't' : 'v';
            break;
        default:
            warn_once(W_ENV, "GL_ADD, GL_BLEND and GL_COMBINE_ARB drawn as GL_MODULATE");
            env = VIRGE_TEXENV_MODULATE;
            break;
        }
        if (t0->wrap_s != GL_REPEAT || t0->wrap_t != GL_REPEAT)
            warn_once(W_CLAMP, "clamped textures wrap (the engine always does)");
    }
    /* Blending (with the source alpha the environment leaves) */
    if (depth_only)
        blend = VIRGE_BLEND_SOURCE;
    else if (!dgl_gl.blend || (dgl_gl.blend_src == GL_ONE && dgl_gl.blend_dst == GL_ZERO))
        blend = VIRGE_BLEND_NONE;
    else if (dgl_gl.blend_src == GL_SRC_ALPHA && dgl_gl.blend_dst == GL_ONE_MINUS_SRC_ALPHA)
        blend = asrc == 't' ? VIRGE_BLEND_TEXTURE : asrc == 'v' ? VIRGE_BLEND_SOURCE : VIRGE_BLEND_NONE;
    else {
        warn_once(W_BLEND, "a blend the engine has not: drawn unblended");
        blend = VIRGE_BLEND_NONE;
    }
    if (cur_x && env == VIRGE_TEXENV_DECAL) {
        col_white = 1;                  /* (the lit DECAL, for fog: the texel as it is) */
        if (blend == VIRGE_BLEND_SOURCE)
            env = VIRGE_TEXENV_MODULATE;    /* (the texel by the vertex's alpha: MODULATE by white on both chips) */
    }
    if (dgl_gl.alpha_test && dgl_gl.alpha_func != GL_ALWAYS)
        warn_once(W_ALPHA_TEST, "the alpha test not drawn (the engine has none)");
    if (dgl_gl.stencil_test && dgl_ctx.stencil_bits)
        warn_once(W_STENCIL, "no stencil");
    /* Fog: the engine's on textured triangles, its factor in the vertex's alpha (so not under the vertex's alpha's
     * blend) */
    fog = dgl_gl.fog && !depth_only;
    if (fog && !cur_x) {
        warn_once(W_FOG_UNTEX, "fog on untextured triangles not drawn");
        fog = 0;
    }
    if (fog && blend == VIRGE_BLEND_SOURCE) {
        warn_once(W_FOG_SOURCE, "fog under the vertex's alpha blend not drawn");
        fog = 0;
    }
    fogging = fog;
    alpha_as = depth_only ? A_ZERO : fog ? A_FOG : A_GL;
    virge_3d_fog(fog, ub(dgl_gl.fog_color[0]) << 16 | ub(dgl_gl.fog_color[1]) << 8 | ub(dgl_gl.fog_color[2]));
    virge_3d_blend(blend);
    if (cur_x) {
        memset(&vt, 0, sizeof vt);
        vt.offset = cur_x->block;
        vt.fmt = cur_x->fmt;
        vt.log2size = cur_x->log2;
        vt.levels = mipmapped(cur_min) ? cur_x->levels : 1;
        vt.linear = cur_mag == GL_LINEAR;
        vt.persp = 0;
        vt.env = env;
        virge_3d_texture(&vt);
    } else
        virge_3d_texture(NULL);
    dgl_gl.dirty &= ~(DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP);
    valid_ok = 1;
    valid_tex = t0;
}

/* ---- Drawing ---------------------------------------------------------------- */

/* A window-space vertex: position (top-down), depth 0..1, 1/w, GL's s and t, the fog factor, GL's colour 0..1 */
typedef struct { float x, y, z, q, u, v, f, r, g, b, a; } wv;

static int tb_begin(void)
{
    if (!dgl_ctx.active)
        return 0;
    validate();
    return !skip_all;
}

static void tb_end(void) { }

static float fog_factor(float d)
{
    float f;
    d = fabsf(d);
    if (dgl_gl.fog_mode == GL_LINEAR)
        f = dgl_gl.fog_end != dgl_gl.fog_start ? (dgl_gl.fog_end - d) / (dgl_gl.fog_end - dgl_gl.fog_start) : 1.0f;
    else if (dgl_gl.fog_mode == GL_EXP)
        f = mga_expf(-dgl_gl.fog_density * d);
    else
        f = mga_expf(-(dgl_gl.fog_density * d) * (dgl_gl.fog_density * d));
    return f < 0 ? 0 : f > 1 ? 1 : f;
}

static void project(const dgl_cvtx *c, wv *v, const dgl_cvtx *colour)
{
    float iw = 1.0f / c->w;
    v->x = c->x * iw * vx_s + vx_o;
    v->y = c->y * iw * vy_s + vy_o;
    v->z = c->z * iw * vz_s + vz_o;
    v->q = iw;
    v->u = c->s, v->v = c->t;
    v->f = fogging ? fog_factor(c->eye_d) : 1.0f;
    v->r = clamp01(colour->r), v->g = clamp01(colour->g), v->b = clamp01(colour->b), v->a = clamp01(colour->a);
}

/* GL's lambda at the triangle's centre (its level of detail, from the texture coordinates' gradients in level 0's
 * texels: GL's rho, the longer of the x and y steps), for the one filter a triangle */
static double lambda_centre(const wv *a, const wv *b, const wv *c)
{
    const wv *v[3];
    double x[3], y[3], S[3], T[3], Q[3], area, sx, sy, tx, ty, qx, qy, px, py, s0, t0, q0, u, w, gx, gy, g;
    const double W = (double)(1 << cur_x->lw), H = (double)(1 << cur_x->lh);
    int i;
    v[0] = a, v[1] = b, v[2] = c;
    for (i = 0; i < 3; i++)
        x[i] = v[i]->x, y[i] = v[i]->y, Q[i] = v[i]->q, S[i] = v[i]->u * v[i]->q * W, T[i] = v[i]->v * v[i]->q * H;
    area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (area == 0)
        return -100;
#define PL(A, gx_, gy_) do { \
        gx_ = ((A[1] - A[0]) * (y[2] - y[0]) - (A[2] - A[0]) * (y[1] - y[0])) / area; \
        gy_ = ((x[1] - x[0]) * (A[2] - A[0]) - (x[2] - x[0]) * (A[1] - A[0])) / area; } while (0)
    PL(S, sx, sy); PL(T, tx, ty); PL(Q, qx, qy);
#undef PL
    px = (x[0] + x[1] + x[2]) / 3.0 - x[0], py = (y[0] + y[1] + y[2]) / 3.0 - y[0];
    s0 = S[0] + sx * px + sy * py, t0 = T[0] + tx * px + ty * py, q0 = Q[0] + qx * px + qy * py;
    if (q0 <= 1e-12)
        return -100;
    u = s0 / q0, w = t0 / q0;
    gx = (sx - u * qx) * (sx - u * qx) + (tx - w * qx) * (tx - w * qx);
    gy = (sy - u * qy) * (sy - u * qy) + (ty - w * qy) * (ty - w * qy);
    g = (gx > gy ? gx : gy) / (q0 * q0);
    return g > 0 ? 0.5 * mga_log(g) / 0.69314718055994531 + lod_bias : -100;
}

/* One triangle inside the target to the engine */
static void emit(const wv *a, const wv *b, const wv *c)
{
    const wv *w[3];
    virge_vertex v[3];
    int i;
    w[0] = a, w[1] = b, w[2] = c;
    if (cur_x) {
        int persp = !(a->q == b->q && a->q == c->q), linear = cur_mag == GL_LINEAR;
        if (!persp) {
            /* (more repeats than U holds without perspective: through the perspective path, its W all the same) */
            float s0 = a->u, s1 = a->u, t0 = a->v, t1 = a->v;
            for (i = 1; i < 3; i++) {
                if (w[i]->u < s0) s0 = w[i]->u;
                if (w[i]->u > s1) s1 = w[i]->u;
                if (w[i]->v < t0) t0 = w[i]->v;
                if (w[i]->v > t1) t1 = w[i]->v;
            }
            persp = (s1 - s0) * cur_x->ks > SPAN_MAX || (t1 - t0) * cur_x->kt > SPAN_MAX;
        }
        if (lin_split) {
            /* (GL's c: 0.5 between a LINEAR magnification and a NEAREST_MIPMAP minification, else 0) */
            const double cm = cur_mag == GL_LINEAR && (cur_min == GL_NEAREST_MIPMAP_NEAREST ||
                                                       cur_min == GL_NEAREST_MIPMAP_LINEAR) ? 0.5 : 0.0;
            linear = lambda_centre(a, b, c) > cm ? min_linear(cur_min) : cur_mag == GL_LINEAR;
        }
        if (persp != vt.persp || linear != vt.linear) {
            vt.persp = persp, vt.linear = linear;
            virge_3d_texture(&vt);
        }
    }
    for (i = 0; i < 3; i++) {
        const wv *p = w[i];
        v[i].x = p->x, v[i].y = p->y, v[i].z = p->z * 65535.0f;
        if (col_white)
            v[i].r = v[i].g = v[i].b = 255.0f;
        else
            v[i].r = p->r * 255.0f, v[i].g = p->g * 255.0f, v[i].b = p->b * 255.0f;
        v[i].a = alpha_as == A_GL ? p->a * 255.0f : alpha_as == A_FOG ? p->f * 255.0f : 0.0f;
        if (cur_x)
            v[i].s = p->u * cur_x->ks, v[i].t = p->v * cur_x->kt;
        else
            v[i].s = v[i].t = 0;
        v[i].oow = p->q;
    }
    virge_tri(&v[0], &v[1], &v[2]);
    tris++;
}

/* p to q at s (on the screen): position, depth, colour and fog linear, as the engine steps them; texture coordinates
 * perspective-correct (1/w linear, and s/w and t/w) */
static void wlerp(wv *o, const wv *p, const wv *q, float s)
{
    const float qp = p->q * (1.0f - s), qq = q->q * s, qs = qp + qq;
#define L(f) o->f = p->f + (q->f - p->f) * s
    L(x); L(y); L(z); L(f); L(r); L(g); L(b); L(a);
#undef L
    o->q = qs;
    o->u = qs != 0 ? (p->u * qp + q->u * qq) / qs : p->u + (q->u - p->u) * s;
    o->v = qs != 0 ? (p->v * qp + q->v * qq) / qs : p->v + (q->v - p->v) * s;
}

/* The part of a convex polygon where x (axis 0) or y (1) is at least (keep_greater) or at most bound; the new vertices
 * on the bound exactly. Each crossing edge is cut from its end with the lesser x (then y), so a neighbour sharing the
 * edge cuts it at the same bits. */
static int cut_axis(wv *out, const wv *in, int n, int axis, float bound, int keep_greater)
{
    int i, m = 0;
    for (i = 0; i < n; i++) {
        const wv *a = &in[i], *b = &in[i + 1 == n ? 0 : i + 1];
        const float va = axis ? a->y : a->x, vb = axis ? b->y : b->x;
        const int ina = keep_greater ? va >= bound : va <= bound, inb = keep_greater ? vb >= bound : vb <= bound;
        if (ina)
            out[m++] = *a;
        if (ina != inb) {
            const int ab = a->x < b->x || (a->x == b->x && a->y < b->y);
            const wv *p = ab ? a : b, *q = ab ? b : a;
            const float vp = axis ? p->y : p->x, vq = axis ? q->y : q->x;
            wlerp(&out[m], p, q, (bound - vp) / (vq - vp));
            if (axis)
                out[m].y = bound;
            else
                out[m].x = bound;
            m++;
        }
    }
    return m;
}

/* A projected convex polygon (n vertices, n <= 12) cut to the rectangle and sent as a fan: the engine's coordinates
 * are unsigned and it clips only to the whole target, so nothing reaches it outside the rectangle */
static void draw_poly(const wv *v, int n)
{
    wv a[POLY_MAX], b[POLY_MAX];
    const float x0 = (float)rect[0], y0 = (float)rect[1], x1 = (float)rect[2], y1 = (float)rect[3];
    int i;
    for (i = 0; i < n; i++)
        if (!(v[i].x >= x0 && v[i].x <= x1 && v[i].y >= y0 && v[i].y <= y1))
            break;
    if (i < n) {
        for (i = 0; i < n; i++)
            if (!__builtin_isfinite(v[i].x) || !__builtin_isfinite(v[i].y)) {
                dropped_nf++;           /* (the clipper drops non-finite vertices: a w of 0 at the eye) */
                return;
            }
        n = cut_axis(a, v, n, 0, x0, 1);
        n = cut_axis(b, a, n, 0, x1, 0);
        n = cut_axis(a, b, n, 1, y0, 1);
        n = cut_axis(b, a, n, 1, y1, 0);
        if (n < 3)
            return;
        for (i = 0; i < n; i++) {       /* (a cut's sums rounded a hair outside) */
            b[i].x = b[i].x < x0 ? x0 : b[i].x > x1 ? x1 : b[i].x;
            b[i].y = b[i].y < y0 ? y0 : b[i].y > y1 ? y1 : b[i].y;
        }
        v = b;
    }
    for (i = 1; i + 1 < n; i++)
        emit(&v[0], &v[i], &v[i + 1]);
}

static double offset_for(const wv *p0, const wv *p1, const wv *p2)
{
    double x1, y1, z1, x2, y2, z2, det, m = 0;
    if (!dgl_gl.offset_fill || (dgl_gl.offset_factor == 0.0f && dgl_gl.offset_units == 0.0f))
        return 0;
    x1 = p1->x - p0->x, y1 = p1->y - p0->y, z1 = p1->z - p0->z;
    x2 = p2->x - p0->x, y2 = p2->y - p0->y, z2 = p2->z - p0->z;
    det = x1 * y2 - x2 * y1;
    if (det != 0) {
        double dzdx = fabs((z1 * y2 - z2 * y1) / det), dzdy = fabs((x1 * z2 - x2 * z1) / det);
        m = dzdx > dzdy ? dzdx : dzdy;
    }
    return dgl_gl.offset_factor * m + dgl_gl.offset_units / 65535.0;
}

/* A polygon already projected: area, cull, offset, then cut and sent */
static void send_poly(wv *v, int n)
{
    double area2 = 0;
    int i;
    for (i = 0; i < n; i++) {
        int j = i + 1 == n ? 0 : i + 1;
        area2 += (double)v[i].x * v[j].y - (double)v[j].x * v[i].y;
    }
    if (area2 == 0) {
        dgl_prims.zero_area++;
        return;
    }
    if (dgl_gl.cull_face) {
        int front = (dgl_gl.front_face == GL_CCW) ? area2 < 0 : area2 > 0;
        if (dgl_gl.cull_mode == GL_FRONT_AND_BACK || (dgl_gl.cull_mode == GL_BACK) != front) {
            dgl_prims.culled++;
            return;
        }
    }
    {
        double off = offset_for(&v[0], &v[1], &v[2]);
        if (off != 0)
            for (i = 0; i < n; i++) {
                double z = v[i].z + off;
                v[i].z = (float)(z < 0 ? 0 : z > 1 ? 1 : z);
            }
    }
    PROF_SWITCH(PROF_D_SETUP);
    draw_poly(v, n);
}

/* Outside, or NaN (docs/backend-interface.md, "Non-finite vertices"; the Savage4's test): the view volume's near
 * and far planes and the guard band's x and y planes. ((u + 0x7FFFFF) | u: bit 31 for any negative value and for a
 * positive NaN.) */
#define OUT_NF(u) ((((u) + 0x007FFFFFu) | (u)) >> 31)

static unsigned outcodes(const dgl_cvtx *v)
{
    union { float f; uint32_t u; } d[6];
    const float gw = GUARD * v->w;
    d[0].f = v->z + v->w, d[1].f = v->w - v->z;
    d[2].f = v->x + gw, d[3].f = gw - v->x, d[4].f = v->y + gw, d[5].f = gw - v->y;
    return OUT_NF(d[0].u) | (d[1].u >> 31) << 1 | OUT_NF(d[2].u) << 2 | (d[3].u >> 31) << 3 | OUT_NF(d[4].u) << 4 |
           (d[5].u >> 31) << 5;
}

static void draw_triangle(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov)
{
    PROF_SCOPE(PROF_D_PROJ);
    dgl_cvtx in[3], out[9];
    wv v[9];
    int n, i, flat = dgl_gl.shade_model == GL_FLAT;
    unsigned oa = outcodes(a), ob = outcodes(b), oc = outcodes(c);
    dgl_prims.tris_in++;
    if (oa & ob & oc) {
        dgl_prims.clipped++;
        return;
    }
    if (!(oa | ob | oc)) {
        n = 3;
        project(a, &v[0], flat ? prov : a), project(b, &v[1], flat ? prov : b), project(c, &v[2], flat ? prov : c);
    } else {
        in[0] = *a; in[1] = *b; in[2] = *c;
        if (flat)
            for (i = 0; i < 3; i++) {
                in[i].r = prov->r; in[i].g = prov->g; in[i].b = prov->b; in[i].a = prov->a;
            }
        {
            int o = PROF_SWITCH(PROF_D_CLIP);
            n = dgl_clip_polygon(in, 3, out, GUARD, GUARD);
            PROF_BACK(o);
        }
        if (n < 3) {
            dgl_prims.clipped++;
            return;
        }
        for (i = 0; i < n; i++)
            project(&out[i], &v[i], &out[i]);
    }
    send_poly(v, n);
}

static void cmid(dgl_cvtx *o, const dgl_cvtx *a, const dgl_cvtx *b)
{
#define M(f) o->f = (a->f + b->f) * 0.5f
    M(x); M(y); M(z); M(w); M(r); M(g); M(b); M(a); M(s); M(t); M(s1); M(t1); M(eye_d);
    if (dgl_gl.tex_proj) {
        M(tr); M(tr1); M(q); M(q1);
    }
#undef M
}

/* Fog: a factor per vertex, which the engine takes linear on the screen where GL's is linear in the eye's space.
 * Split in clip space where that would be off by more than 1/32 somewhere: along an edge from w to r w with the
 * factor changing by d, screen-linear is off by at most d (sqrt r - 1) / (sqrt r + 1) (the Permedia 2's rule) */
static void fog_split(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov, int depth)
{
    float fa, fb, fc, lo, hi;
    dgl_cvtx ab, bc, ca;
    if (depth >= 3) {
        draw_triangle(a, b, c, prov);
        return;
    }
    fa = fog_factor(a->eye_d), fb = fog_factor(b->eye_d), fc = fog_factor(c->eye_d);
    lo = fa < fb ? fa : fb, lo = fc < lo ? fc : lo;
    hi = fa > fb ? fa : fb, hi = fc > hi ? fc : hi;
    {
        const float wa = fabsf(a->w), wb = fabsf(b->w), wc = fabsf(c->w);
        const float wl = wa < wb ? (wa < wc ? wa : wc) : (wb < wc ? wb : wc);
        const float wh = wa > wb ? (wa > wc ? wa : wc) : (wb > wc ? wb : wc);
        const float sr = wl > 0 ? mga_sqrtf(wh / wl) : 1e9f;
        if ((hi - lo) * (sr - 1.0f) <= (sr + 1.0f) * (1.0f / 32.0f))
            hi = lo;
    }
    if (hi - lo <= 0.0f) {
        draw_triangle(a, b, c, prov);
        return;
    }
    cmid(&ab, a, b), cmid(&bc, b, c), cmid(&ca, c, a);
    fog_split(a, &ab, &ca, prov, depth + 1);
    fog_split(&ab, b, &bc, prov, depth + 1);
    fog_split(&ca, &bc, c, prov, depth + 1);
    fog_split(&ab, &bc, &ca, prov, depth + 1);
}

static void tb_triangle(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov)
{
    if (fogging)
        fog_split(a, b, c, prov, 0);
    else
        draw_triangle(a, b, c, prov);
}

static void tb_polygon(const dgl_cvtx *v, int n, const dgl_cvtx *prov)
{
    PROF_SCOPE(PROF_D_PROJ);
    wv w[DGL_POLY_MAX];
    unsigned oc = 0, out = ~0u;
    int i, flat = dgl_gl.shade_model == GL_FLAT;
    if (n < 3)
        return;
    for (i = 0; i < n; i++) {
        unsigned g = outcodes(&v[i]);
        out &= g;
        oc |= g;
    }
    if (out) {
        dgl_prims.clipped++;
        return;
    }
    if (fogging || n > DGL_POLY_MAX || oc) {
        if (oc && dgl_nf_cvtx(v, n, DGL_NF_POLY))
            return;                     /* (a vertex not finite: the whole polygon dropped) */
        for (i = 1; i + 1 < n; i++)
            tb_triangle(&v[0], &v[i], &v[i + 1], prov);
        return;
    }
    dgl_prims.tris_in += (unsigned)(n - 2);
    for (i = 0; i < n; i++)
        project(&v[i], &w[i], flat ? prov : &v[i]);
    send_poly(w, n);
    dgl_prims.seqs++;
}

/* A line: clipped in clip space, projected, widened to a quad across its major axis, then cut as a polygon */
static void tb_line(const dgl_cvtx *a, const dgl_cvtx *b)
{
    dgl_cvtx in[3], out[9];
    wv p[2], q[4];
    float hw = (dgl_gl.line_width > 1.0f ? dgl_gl.line_width : 1.0f) * 0.5f;
    int i;
    in[0] = *a; in[1] = *b; in[2] = *b;
    if (dgl_gl.shade_model == GL_FLAT) {
        in[0].r = b->r; in[0].g = b->g; in[0].b = b->b; in[0].a = b->a;
    }
    if (dgl_clip_polygon(in, 3, out, GUARD, GUARD) < 2)
        return;
    project(&out[0], &p[0], &out[0]);
    project(&out[1], &p[1], &out[1]);
    for (i = 0; i < 4; i++)
        q[i] = p[i < 2 ? 0 : 1];
    if (fabsf(p[1].x - p[0].x) >= fabsf(p[1].y - p[0].y)) {
        q[0].y -= hw, q[1].y += hw, q[2].y += hw, q[3].y -= hw;
    } else {
        q[0].x -= hw, q[1].x += hw, q[2].x += hw, q[3].x -= hw;
    }
    draw_poly(q, 4);
    lines_++;
}

/* A point: its centre in the view volume (GL's clip), a square of its size about it, cut as a polygon */
static void tb_point(const dgl_cvtx *a)
{
    wv p, q[4];
    float h = (dgl_gl.point_size > 1.0f ? dgl_gl.point_size : 1.0f) * 0.5f;
    int i;
    if (dgl_outcode(a, 1.0f, 1.0f))
        return;
    project(a, &p, a);
    for (i = 0; i < 4; i++)
        q[i] = p;
    q[0].x -= h, q[0].y -= h;
    q[1].x += h, q[1].y -= h;
    q[2].x += h, q[2].y += h;
    q[3].x -= h, q[3].y += h;
    draw_poly(q, 4);
    points_++;
}

static int tb_fast(GLenum mode, GLsizei count, const GLint *idx, GLint first)
{
    GLint ids[DGL_POLY_MAX];
    GLsizei i;
    if (mode != GL_POLYGON || count < 4 || count > DGL_POLY_MAX)
        return 0;
    for (i = 0; i < count; i++)
        ids[i] = idx ? idx[i] : first + i;
    return dgl_poly_general(ids, (int)count, ids[0]);
}

static void install(void)
{
    valid_ok = 0;
    tg.ok = 0;
    dgl_sink.begin = tb_begin;
    dgl_sink.triangle = tb_triangle;
    dgl_sink.fast = tb_fast;
    dgl_sink.polygon = tb_polygon;
    dgl_sink.line = tb_line;
    dgl_sink.point = tb_point;
    dgl_sink.end = tb_end;
}

/* Clears by the 2D engine on the buffer drawn to and the depth buffer, in the scissor; the engine idle before (a
 * triangle still drawing when the fill's registers are written) and after (Glide's t27: a triangle drawn into a fill
 * once survived it) */
static void clear(GLbitfield mask)
{
    int c[4], colour, depth;
    if (!dgl_ctx.active)
        return;
    validate();                         /* (the target: the buffer GL draws into) */
    if (!tg.ok)
        return;
    scissor(0, c);
    if (c[2] <= c[0] || c[3] <= c[1])
        return;
    colour = (mask & GL_COLOR_BUFFER_BIT) && (dgl_gl.color_mask[0] || dgl_gl.color_mask[1] || dgl_gl.color_mask[2]);
    depth = (mask & GL_DEPTH_BUFFER_BIT) && dgl_gl.depth_mask && tg.z_pitch;
    if (!colour && !depth)
        return;
    virge_sync(500000);
    if (colour) {
        const GLfloat *k = dgl_gl.clear_color;
        if (!dgl_gl.color_mask[0] || !dgl_gl.color_mask[1] || !dgl_gl.color_mask[2])
            warn_once(W_MASK, "a partial colour mask writes every channel (the engine writes all or none)");
        virge_set_target(tg.colour_off, tg.pitch, 16);
        virge_set_clip(c[0], c[1], c[2], c[3]);
        virge_fill(c[0], c[1], c[2] - c[0], c[3] - c[1], (ub(k[0]) >> 3) << 10 | (ub(k[1]) >> 3) << 5 | (ub(k[2]) >> 3));
    }
    if (depth) {
        const double d = dgl_gl.clear_depth < 0 ? 0 : dgl_gl.clear_depth > 1 ? 1 : dgl_gl.clear_depth;
        virge_set_target(tg.z_off, tg.z_pitch, 16);
        virge_set_clip(c[0], c[1], c[2], c[3]);
        virge_fill(c[0], c[1], c[2] - c[0], c[3] - c[1], (uint32_t)(d * 65535.0 + 0.5));
    }
    virge_sync(500000);
}

static void caps(dgl_caps *c)
{
    memset(c, 0, sizeof *c);
    c->renderer = virge.device_id == VIRGE_PCI_TRIO3D ? "S3 Trio3D" : "S3 ViRGE/DX";
    c->texture_units = 1;
    c->sub_narrow = 0;
    c->max_texture_size = 1 << MAX_LOG2;
}

static void synced(void) { dgl_vram_sync_done(); }

static int tex_sub(dgl_texture *t, int level, int x, int y, int w, int h)
{
    (void)t, (void)level, (void)x, (void)y, (void)w, (void)h;
    return 0;                                   /* (made again whole at its next use, as the Permedia 2's) */
}

static void tex_free(dgl_texture *t) { tex_drop(t); }

static int tex_info(const dgl_texture *t, int rgba[4])
{
    const vtex *x = (const vtex *)t->be;
    if (!x)
        return 0;
    if (x->fmt == VIRGE_TEX_ARGB4444)
        rgba[0] = rgba[1] = rgba[2] = rgba[3] = 4;
    else
        rgba[0] = rgba[1] = rgba[2] = 5, rgba[3] = 1;
    return 1;
}

static void tex_reset(uint32_t start, uint32_t end)
{
    int i, n = dgl_texture_count();
    dgl_texture *t;
    valid_ok = 0;
    for (i = 0; i < n; i++)
        if ((t = dgl_texture_nth(i)) && t->be) {
            free(t->be);
            t->be = NULL;
        }
    dgl_vram_init(start, end);
}

static void stats(dgl_be_stats *s)
{
    memset(s, 0, sizeof *s);
    s->tris = tris;
    s->mem_used = dgl_vram_used();
    (void)lines_, (void)points_, (void)uploads_, (void)evicts_, (void)dropped_nf;
}

/* (D10) The window's depths, GL's rows up (glReadPixels of GL_DEPTH_COMPONENT, depth copies: conform t80): Z16 at the
 * device's z_off, rows top down at its pitch, over 65535; read through the window after a sync */
static DGL_COLD void read_depth(int x, int y, int w, int h, float *out)
{
    int r, c;
    if (!tg.ok)
        validate();
    dgl_sync();
    for (r = 0; r < h; r++) {
        const int sy = dgl_ctx.height - 1 - (y + r);
        const volatile uint16_t *row = NULL;
        if ((r & 15) == 15)
            dgl_yield_maybe(0);
        if (tg.ok && tg.z_pitch && sy >= 0 && sy < tg.h)
            row = (const volatile uint16_t *)(virge.fb + tg.z_off + (uint32_t)sy * (uint32_t)tg.z_pitch);
        for (c = 0; c < w; c++) {
            const int sx = x + c;
            out[(size_t)r * (size_t)w + (size_t)c] = row && sx >= 0 && sx < tg.w ? (float)(row[sx] / 65535.0) : 0.0f;
        }
    }
}

const dgl_backend dgl_virge_backend = {
    .name = "virge",
    .dev = &rg_virge_device,
    .caps = caps,
    .install = install,
    .clear = clear,
    .synced = synced,
    .tex_sub = tex_sub,
    .tex_free = tex_free,
    .tex_info = tex_info,
    .tex_reset = tex_reset,
    .tex_store = tex_store,
    .tex_change = NULL,
    .read_depth = read_depth,
    .stats = stats,
    .draws_555 = 1,
};
