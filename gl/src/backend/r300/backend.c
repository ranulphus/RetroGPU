/* backend.c - DOS-GL's drawing back end on the ATI Radeon R300 family (backend.h; RetroGPU's docs/radeon.md, RX5):
 * GL's drawing on the Radeon device (hal/src/rg/radeon.c) through the R300 layer (hal/src/radeon/r300tri.c), the
 * command processor fed from a ring (RX4; register writes where it didn't start).
 *
 * The work is GL's, as on the Rage 128 (gl/src/backend/r128, from which it is made): clip-space vertices clipped
 * (the shared clipper, a guard band), projected, culled and offset by the CPU, then sent as window-space vertices
 * (x, y, z in [0, 1], each times w with w, for perspective-correct varyings; the colour, each unit's s and t, the fog
 * factor) in 3D_DRAW_IMMD_2 packets, batched until the state changes or the drawing ends. GL's state becomes the chip's: a
 * fragment program made from the texture environments and the textures' base formats (r300_fprog: GL 1.3's table),
 * fog per pixel in it (the eye distance interpolated, the factor computed per pixel: LINEAR, EXP and EXP2 exact), blending, the alpha, depth and stencil tests,
 * the colour mask, the scissor. Textures in the chip's formats by GL's internal format (RGB 565 on a 16-bit screen
 * unless eight bits were asked for, RGBA4 4444, RGB5_A1 1555, luminance, intensity and alpha a byte, luminance-alpha
 * two, the rest ARGB8888; converted with rounding, as the Matrox and NV back ends) in the device's heap (the Matrox
 * back end's allocator, vram.c), their levels where the chip looks for them (r300_mip_offset_fmt: Mesa's layout),
 * written by the CPU. S3TC textures whose every level keeps the program's blocks are drawn from those blocks in the
 * chip's DXT1, DXT3 and DXT5 formats (DGL_DXT=0: decoded, as on the cards without them). Clears by the
 * 2D engine, the depth's and the stencil's bits apart by its write mask.
 *
 * Not yet (said once, DGL-WARN): textures not a power of two or over 2048,
 * the second unit alone (drawn on the first's slot). Lines and points are drawn as triangles. */
#include "../backend.h"
#include "../../dgl/dgl.h"
#include "../../gl/gl_draw.h"
#include "../mga/vram.h"
#include "rg/radeon_dev.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs_r300.h"
#include "mga/prof.h"
#include "mga/fp.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GUARD 2.0f                      /* NDC units either side: the clipper's planes beyond the viewport */
#define BATCH_VERTS 1536                /* vertices kept before they go (a multiple of 3) */
#define MAX_FLOATS 20                   /* a vertex's floats at most: position, colour, two sets, fog */

typedef struct {
    uint32_t block;                     /* the heap's block */
    uint32_t base;                      /* level 0's offset (32-byte aligned); the rest at r300_mip_offset_cpp's */
    int      levels, w, h, family;
    int      fmt, cpp;                  /* R300_TEXF_*, its bytes a texel */
    unsigned stamp;
    unsigned palgen;                    /* colour-index levels: the palette's generation expanded through */
    const dgl_palette *pal;
} xtex;

static unsigned stamp;
static uint32_t tris, lines_, points_;
static int warned[12];

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        DGL_WARN("DGL-WARN r300: %s", what);
    }
}

/* ---- Textures ------------------------------------------------------------- */

static int log2_of(int v) { int l = 0; while ((1 << l) < v) l++; return l; }

/* The base format's family (the environments' table): luminance as RGB (its alpha 1), luminance-alpha as RGBA. */
static int family_of(const dgl_level *l)
{
    switch (l->ifc) {
    case DGL_IF_RGB:
    case DGL_IF_LUMINANCE:
        return R300_FAM_RGB;
    case DGL_IF_ALPHA:
        return R300_FAM_ALPHA;
    case DGL_IF_INTENSITY:
        return R300_FAM_INT;
    default:
        return R300_FAM_RGBA;
    }
}

/* The chip's format for a level (a palette's: ARGB8888). */
static int chip_format(const dgl_level *l, int pal)
{
    if (pal)
        return R300_TEXF_ARGB8888;
    switch (l->ifc) {
    case DGL_IF_RGB5_A1: return R300_TEXF_ARGB1555;
    case DGL_IF_RGB:
        return rg_radeon.bpp == 32 || l->ifmt == GL_RGB8 || l->ifmt == GL_RGB10 || l->ifmt == GL_RGB12 ||
               l->ifmt == GL_RGB16 ? R300_TEXF_ARGB8888 : R300_TEXF_RGB565;
    case DGL_IF_RGBA: return l->ifmt == GL_RGBA4 || l->ifmt == GL_RGBA2 ? R300_TEXF_ARGB4444 : R300_TEXF_ARGB8888;
    case DGL_IF_LUMINANCE: return R300_TEXF_L8;
    case DGL_IF_INTENSITY: return R300_TEXF_I8;
    case DGL_IF_ALPHA: return R300_TEXF_A8;
    case DGL_IF_LUMINANCE_ALPHA: return R300_TEXF_LA88;
    default: return R300_TEXF_ARGB8888;
    }
}

/* v (0-255) to b bits, rounded (the NV and Matrox back ends' q(v, b)) */
static uint32_t q(uint32_t v, unsigned b) { return (v * ((1u << b) - 1u) + 127u) / 255u; }

/* RGBA8 texels to the chip's format, n of them at d; ARGB8888 as the family wants it read (an RGB texture's alpha 1,
 * an intensity's every channel I: a palette's). */
static void put_texels(volatile uint8_t *d, const uint8_t *s, int n, int fmt, int family)
{
    int i;
    switch (fmt) {
    case R300_TEXF_RGB565:
        for (i = 0; i < n; i++, s += 4)
            ((volatile uint16_t *)d)[i] = (uint16_t)(q(s[0], 5) << 11 | q(s[1], 6) << 5 | q(s[2], 5));
        break;
    case R300_TEXF_ARGB1555:
        for (i = 0; i < n; i++, s += 4)
            ((volatile uint16_t *)d)[i] = (uint16_t)((s[3] >= 128 ? 0x8000u : 0u) | q(s[0], 5) << 10 | q(s[1], 5) << 5 |
                                                     q(s[2], 5));
        break;
    case R300_TEXF_ARGB4444:
        for (i = 0; i < n; i++, s += 4)
            ((volatile uint16_t *)d)[i] = (uint16_t)(q(s[3], 4) << 12 | q(s[0], 4) << 8 | q(s[1], 4) << 4 | q(s[2], 4));
        break;
    case R300_TEXF_L8:
    case R300_TEXF_I8:
        for (i = 0; i < n; i++, s += 4)
            d[i] = s[0];
        break;
    case R300_TEXF_A8:
        for (i = 0; i < n; i++, s += 4)
            d[i] = s[3];
        break;
    case R300_TEXF_LA88:
        for (i = 0; i < n; i++, s += 4)
            ((volatile uint16_t *)d)[i] = (uint16_t)(s[0] | s[3] << 8);
        break;
    default:
        for (i = 0; i < n; i++, s += 4) {
            uint32_t a = family == R300_FAM_RGB ? 255u : s[3];
            ((volatile uint32_t *)d)[i] = family == R300_FAM_INT ? (uint32_t)s[0] * 0x01010101u
                                                                  : a << 24 | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2];
        }
        break;
    }
}

static const xtex *cur_tx[2];           /* the copies the state sent draws with */
static void flush(void);

static void tex_drop(dgl_texture *t)
{
    xtex *x = (xtex *)t->be;
    if (x == cur_tx[0]) cur_tx[0] = NULL;
    if (x == cur_tx[1]) cur_tx[1] = NULL;
    if (x) {
        if (dgl_vram_retire(x->block) != 0) {   /* (drawing queued may still read it: free after the next sync) */
            flush();
            radeon_sync(1000000);
            dgl_vram_sync_done();
            dgl_vram_free(x->block);
        }
        free(x);
        t->be = NULL;
    }
}

/* Room for size bytes: the least recently drawn textures given up until it fits. */
static int room(uint32_t size, uint32_t *block, const dgl_texture *keep)
{
    while (dgl_vram_alloc(size, block) != 0) {
        dgl_texture *old = NULL, *u;
        int i, n = dgl_texture_count();
        if (dgl_vram_retired()) {               /* (blocks waiting for a sync first: then they are free) */
            flush();
            radeon_sync(1000000);
            dgl_vram_sync_done();
            continue;
        }
        for (i = 0; i < n; i++)
            if ((u = dgl_texture_nth(i)) && u->be && u != keep &&
                (!old || ((xtex *)u->be)->stamp < ((xtex *)old->be)->stamp))
                old = u;
        if (!old)
            return -1;
        tex_drop(old);
        dgl_texc.evictions++;
    }
    return 0;
}

static int is_dxt(int fmt) { return fmt >= R300_TEXF_DXT1 && fmt <= R300_TEXF_DXT5; }

/* The chip's DXT format for a texture whose n levels all keep the program's S3TC blocks (texcomp.c), in one format:
 * the blocks drawn as they are (a quarter or an eighth of the memory). -1 otherwise, or with DGL_DXT=0. */
static int dxt_format(const dgl_texture *t, int n)
{
    static int off = -1;
    const GLint f = t->level[0].ifmt;
    int i;
    if (off < 0) {
        const char *e = getenv("DGL_DXT");
        off = e && e[0] == '0';
    }
    if (off || !dgl_s3tc_format((GLenum)f))
        return -1;
    for (i = 0; i < n; i++)
        if (!t->level[i].comp || t->level[i].ifmt != f ||
            t->level[i].comp_size != dgl_s3tc_size((GLenum)f, t->level[i].w, t->level[i].h))
            return -1;
    return f == GL_COMPRESSED_RGB_S3TC_DXT1_EXT ? R300_TEXF_DXT1 : f == GL_COMPRESSED_RGBA_S3TC_DXT1_EXT ? R300_TEXF_DXT1A
         : f == GL_COMPRESSED_RGBA_S3TC_DXT3_EXT ? R300_TEXF_DXT3 : R300_TEXF_DXT5;
}

/* A level's texels into VRAM at off, its rows 32-byte aligned (r300_level_pitch); DXT's blocks as they are, a row of
 * blocks a row. */
static void write_level(uint32_t off, const dgl_level *l, const dgl_palette *pal, int fmt, int family)
{
    const uint32_t pitch = r300_level_pitch(fmt, l->w);
    int y;
    if (is_dxt(fmt)) {
        const size_t row = (size_t)((l->w + 3) / 4) * (fmt == R300_TEXF_DXT1 || fmt == R300_TEXF_DXT1A ? 8u : 16u);
        for (y = 0; y < (l->h + 3) / 4; y++)
            memcpy((void *)(radeon.fb + off + (uint32_t)y * pitch), l->comp + (size_t)y * row, row);
        return;
    }
    for (y = 0; y < l->h; y++) {
        volatile uint8_t *d = radeon.fb + off + (uint32_t)y * pitch;
        if (pal) {
            uint8_t row[2048 * 4];
            int k;
            for (k = 0; k < l->w; k++)
                memcpy(row + 4 * k, dgl_palette_texel(pal, l->idx[y * l->w + k]), 4);
            put_texels(d, row, l->w, fmt, family);
        } else
            put_texels(d, l->rgba + (size_t)y * (size_t)l->w * 4u, l->w, fmt, family);
    }
}

/* The texture's copy, made or made again when its levels changed. NULL: draw untextured. */
static xtex *prepare(dgl_texture *t)
{
    PROF_SCOPE(PROF_D_TEX);
    xtex *x = (xtex *)t->be;
    const dgl_level *l0 = &t->level[0];
    uint32_t size, o;
    int family, fmt, cpp, n, i, lw, lh;
    const dgl_palette *pal = l0->idx ? dgl_palette_for(t) : NULL;
    if (x && !t->dirty && (!pal || (x->pal == pal && x->palgen == pal->gen))) {
        x->stamp = ++stamp;
        return x;
    }
    if (!l0->rgba && !l0->idx)
        return NULL;
    lw = log2_of(l0->w), lh = log2_of(l0->h);
    if ((1 << lw) != l0->w || (1 << lh) != l0->h || lw > 11 || lh > 11) {
        warn_once(2, "a texture larger than 2048 or not a power of two: drawn untextured");
        return NULL;
    }
    family = pal ? (pal->opaque ? R300_FAM_RGB : R300_FAM_RGBA) : family_of(l0);
    /* The levels after the base, as long as they halve. */
    for (n = 1; n < DGL_MAX_LEVELS && n <= t->max_level; n++) {
        const dgl_level *l = &t->level[n];
        int w = l0->w >> n ? l0->w >> n : 1, h = l0->h >> n ? l0->h >> n : 1;
        if (!(pal ? l->idx != NULL : l->rgba != NULL) || l->w != w || l->h != h)
            break;
        if (w == 1 && h == 1) {
            n++;
            break;
        }
    }
    if (n > 12)
        n = 12;
    fmt = pal ? -1 : dxt_format(t, n);
    if (fmt < 0)
        fmt = chip_format(l0, pal != NULL);
    else {
        static int said;
        if (!said++)
            DGL_WARN("DGL-RADEON S3TC textures drawn from their blocks (the first: DXT%d, %dx%d, %d levels)",
                     fmt <= R300_TEXF_DXT1A ? 1 : fmt == R300_TEXF_DXT3 ? 3 : 5, l0->w, l0->h, n);
    }
    cpp = r300_tex_cpp(fmt);
    size = r300_mip_offset_fmt(fmt, l0->w, l0->h, n);
    {
        /* Made again (its levels or palette changed): into a new block, the old one retired until the next sync. */
        xtex *old = (xtex *)t->be;
        uint32_t oldblock = old ? old->block : 0;
        t->be = NULL;
        if (old == cur_tx[0]) cur_tx[0] = NULL;
        if (old == cur_tx[1]) cur_tx[1] = NULL;
        free(old);
        x = (xtex *)calloc(1, sizeof *x);
        if (!x || room(size + 32u, &x->block, t) != 0) {
            free(x);
            if (old) {
                flush();
                radeon_sync(1000000);
                dgl_vram_free(oldblock);
            }
            warn_once(1, "out of texture memory: a texture drawn untextured");
            return NULL;
        }
        if (old && dgl_vram_retire(oldblock) != 0) {
            flush();
            radeon_sync(1000000);
            dgl_vram_sync_done();
            dgl_vram_free(oldblock);
        }
    }
    o = (x->block + 31u) & ~31u;
    /* (the engine idle before the CPU writes its memory, as on the Rage 128: a clear's fill still queued) */
    flush();
    radeon_sync(1000000);
    for (i = 0; i < n; i++)
        write_level(o + r300_mip_offset_fmt(fmt, l0->w, l0->h, i), &t->level[i], pal, fmt, family);
    x->base = o;
    x->levels = n;
    x->w = l0->w, x->h = l0->h, x->family = family, x->fmt = fmt, x->cpp = cpp;
    x->stamp = ++stamp;
    x->pal = pal;
    x->palgen = pal ? pal->gen : 0;
    t->be = x;
    t->dirty = 0;
    dgl_texc.uploads++;
    dgl_texc.upload_bytes += size;
    return x;
}

/* ---- State ------------------------------------------------------------------ */

/* GL's comparison functions (GL_NEVER..GL_ALWAYS in order) to the chip's depth and stencil codes (never, <, <=, =,
 * >=, >, !=, always) */
static int zs_of(GLenum f)
{
    static const uint8_t m[8] = { R300_ZS_NEVER, R300_ZS_LESS, R300_ZS_EQUAL, R300_ZS_LEQUAL, R300_ZS_GREATER,
                                  R300_ZS_NOTEQUAL, R300_ZS_GEQUAL, R300_ZS_ALWAYS };
    unsigned i = (unsigned)(f - GL_NEVER);
    return i < 8 ? m[i] : R300_ZS_ALWAYS;
}

static int bfactor(GLenum f)
{
    switch (f) {
    case GL_ZERO: return R300_BLEND_GL_ZERO;
    case GL_ONE: return R300_BLEND_GL_ONE;
    case GL_SRC_COLOR: return 34;
    case GL_ONE_MINUS_SRC_COLOR: return 35;
    case GL_DST_COLOR: return 36;
    case GL_ONE_MINUS_DST_COLOR: return 37;
    case GL_SRC_ALPHA: return 38;
    case GL_ONE_MINUS_SRC_ALPHA: return 39;
    case GL_DST_ALPHA: return 40;
    case GL_ONE_MINUS_DST_ALPHA: return 41;
    case GL_SRC_ALPHA_SATURATE: return 42;
    default: return R300_BLEND_GL_ONE;
    }
}

static int sop(GLenum o)
{
    switch (o) {
    case GL_ZERO: return R300_SOP_ZERO;
    case GL_REPLACE: return R300_SOP_REPLACE;
    case GL_INCR: return R300_SOP_INCR;
    case GL_DECR: return R300_SOP_DECR;
    case GL_INVERT: return R300_SOP_INVERT;
    default: return R300_SOP_KEEP;
    }
}

static int env_of(const dgl_texenv *e)
{
    switch (e->mode) {
    case GL_REPLACE: return R300_ENV_REPLACE;
    case GL_DECAL: return R300_ENV_DECAL;
    case GL_BLEND: return R300_ENV_BLEND;
    case GL_ADD: return R300_ENV_ADD;
    case GL_COMBINE_ARB:
        return R300_ENV_COMBINE;
    default: return R300_ENV_MODULATE;
    }
}

static int unit_src[2];                 /* which GL unit's coordinates each stage's set carries */
static int nunits;

/* GL_COMBINE_ARB's state as the program generator takes it: the functions, scales and arguments (TEXTURE: the stage's
 * own texel; TEXTUREn: the stage drawing GL unit n, its own when none does). */
static void combine_of(r300_stage *s, const dgl_texenv *e, int self)
{
    int h, i;
    for (h = 0; h < 2; h++) {
        GLenum fn = h ? e->combine_alpha : e->combine_rgb;
        const GLenum *src = h ? e->src_alpha : e->src_rgb, *op = h ? e->op_alpha : e->op_rgb;
        switch (fn) {
        case GL_REPLACE: s->fn[h] = R300_CMB_REPLACE; break;
        case GL_ADD: s->fn[h] = R300_CMB_ADD; break;
        case GL_ADD_SIGNED_ARB: s->fn[h] = R300_CMB_ADD_SIGNED; break;
        case GL_INTERPOLATE_ARB: s->fn[h] = R300_CMB_INTERPOLATE; break;
        case GL_SUBTRACT_ARB: s->fn[h] = R300_CMB_SUBTRACT; break;
        case GL_MODULATE: s->fn[h] = R300_CMB_MODULATE; break;
        case GL_DOT3_RGB_ARB: s->fn[h] = h ? R300_CMB_MODULATE : R300_CMB_DOT3_RGB; break;
        case GL_DOT3_RGBA_ARB: s->fn[h] = h ? R300_CMB_MODULATE : R300_CMB_DOT3_RGBA; break;
        default:
            warn_once(6, "a GL_COMBINE_ARB function this back end doesn't know: drawn as GL_MODULATE");
            s->fn[h] = R300_CMB_MODULATE;
            break;
        }
        s->scale[h] = (int)((h ? e->alpha_scale : e->rgb_scale) + 0.5f);
        for (i = 0; i < 3; i++) {
            r300_arg *a = &s->arg[h][i];
            a->src = src[i] == GL_PREVIOUS_ARB ? R300_CSRC_PREVIOUS : src[i] == GL_PRIMARY_COLOR_ARB ? R300_CSRC_PRIMARY
                   : src[i] == GL_CONSTANT_ARB ? R300_CSRC_CONSTANT : -100;
            if (a->src == -100) {
                int k = src[i] >= GL_TEXTURE0_ARB && src[i] <= GL_TEXTURE1_ARB ? (int)(src[i] - GL_TEXTURE0_ARB) : -1, j;
                a->src = self;
                for (j = 0; j <= self && k >= 0; j++)
                    if (unit_src[j] == k)
                        a->src = j;
            }
            a->op = op[i] == GL_ONE_MINUS_SRC_COLOR ? R300_COP_ONE_MINUS_COLOR : op[i] == GL_SRC_ALPHA ? R300_COP_ALPHA
                  : op[i] == GL_ONE_MINUS_SRC_ALPHA ? R300_COP_ONE_MINUS_ALPHA : R300_COP_COLOR;
            if (h && (a->op == R300_COP_COLOR || a->op == R300_COP_ONE_MINUS_COLOR))
                a->op = a->op == R300_COP_COLOR ? R300_COP_ALPHA : R300_COP_ONE_MINUS_ALPHA;   /* (alpha: alphas only) */
        }
    }
}

static int wrap_of(GLenum w)
{
    /* (GL_CLAMP as clamp to the edge, as DOS-GL's other back ends: the chip's GL clamp drew the border colour beyond
     * the edge even with nearest sampling, where GL and Mesa give the edge texel: t06) */
    return w == GL_REPEAT ? R300_TX_CLAMP_WRAP : R300_TX_CLAMP_CLAMP_LAST;
}

static int valid_ok;                    /* the chip's state is GL's now (until a dirty bit or a texture change) */
static const dgl_texture *valid_tex[2];
static int fogging, vfloats;            /* fog, the vertex's floats */
static float vx_s, vx_o, vy_s, vy_o, vz_s, vz_o;    /* the viewport's scale and offset, from the last validate */
static void cut(int *c, int x0, int y0, int x1, int y1)
{
    if (x0 > c[0]) c[0] = x0;
    if (y0 > c[1]) c[1] = y0;
    if (x1 < c[2]) c[2] = x1;
    if (y1 < c[3]) c[3] = y1;
}

/* The scissor cut (draw: also to the viewport, as the clipper keeps a guard band), in window rows (down). */
static void scissor(int draw, int *c)
{
    int h = dgl_ctx.height;
    c[0] = 0, c[1] = 0, c[2] = rg_radeon.width, c[3] = rg_radeon.height;
    if (dgl_gl.scissor_test)
        cut(c, dgl_gl.scissor[0], h - (dgl_gl.scissor[1] + dgl_gl.scissor[3]), dgl_gl.scissor[0] + dgl_gl.scissor[2],
            h - dgl_gl.scissor[1]);
    if (draw)
        cut(c, dgl_gl.viewport[0], h - (dgl_gl.viewport[1] + dgl_gl.viewport[3]),
            dgl_gl.viewport[0] + dgl_gl.viewport[2], h - dgl_gl.viewport[1]);
    if (c[2] < c[0]) c[2] = c[0];
    if (c[3] < c[1]) c[3] = c[1];
}

/* (D1) unit gl_unit's level-of-detail bias as drawn, in 256ths of a level: 0 where the caps offer none */
static int bias256(int gl_unit)
{
    GLfloat b;
    if (!dgl_tex_lod_bias_on(gl_unit))
        return 0;
    b = dgl_tex_lod_bias(gl_unit) * 256.0f;
    return (int)(b + (b >= 0 ? 0.5f : -0.5f));
}

/* A unit's texture to the chip (its copy made where needed); NULL: none. */
static xtex *unit_tex(int hw, int gl_unit, dgl_texture *t)
{
    xtex *x = t ? prepare(t) : NULL;
    int mip, min, mipf;
    if (!x)
        return NULL;
    mip = t->min_filter != GL_NEAREST && t->min_filter != GL_LINEAR && x->levels > 1;
    min = t->min_filter == GL_LINEAR || t->min_filter == GL_LINEAR_MIPMAP_NEAREST || t->min_filter == GL_LINEAR_MIPMAP_LINEAR;
    mipf = !mip ? 0 : (t->min_filter == GL_NEAREST_MIPMAP_LINEAR || t->min_filter == GL_LINEAR_MIPMAP_LINEAR) ? 2 : 1;
    /* (the anisotropy and bias as drawn: 1 and 0 where the caps offer none, every chip but the R500) */
    r300_unit_tex_q(hw, x->base, x->w, x->h, mip ? x->levels : 1, min, mipf, t->mag_filter == GL_LINEAR,
                    wrap_of(t->wrap_s), wrap_of(t->wrap_t), x->fmt,
                    dgl_tex_aniso_on(t) ? (int)(dgl_tex_aniso(t) + 0.5f) : 1, bias256(gl_unit));
    return x;
}

/* (D3, gl/docs/dx9.md) Multisampling on the R500 at 32 bits: the back end's own colour and depth buffers, macro and
 * micro tiled, samples times a pixel's (Mesa's r300_texture_desc.c: the layer the single-sample size x samples, the
 * pitch the single-sample one, 32 x 16 pixel tiles); drawing goes there, and resolve averages them into the buffer
 * GL draws to. ms_n 0: none. */
static int ms_n, ms_pitch, ms_rows;
static uint32_t ms_col, ms_z, ms_col_blk, ms_z_blk;

static void validate(void)
{
    dgl_texture *t0 = dgl_gl.texture_2d ? dgl_unit_texture(0) : NULL;
    dgl_texture *t1 = dgl_gl.texture_2d1 ? dgl_unit_texture(1) : NULL;
    xtex *x[2] = { NULL, NULL };
    r300_stage st[2];
    int k[4], n = 0, u;
    if (valid_ok && t0 == valid_tex[0] && t1 == valid_tex[1] && !(t0 && (t0->dirty || t0->level[0].idx)) &&
        !(t1 && (t1->dirty || t1->level[0].idx)) &&
        !(dgl_gl.dirty & (DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP)))
        return;
    flush();
    vx_s = dgl_gl.viewport[2] * 0.5f, vx_o = dgl_gl.viewport[0] + dgl_gl.viewport[2] * 0.5f;
    vy_s = -dgl_gl.viewport[3] * 0.5f, vy_o = dgl_ctx.height - (dgl_gl.viewport[1] + dgl_gl.viewport[3] * 0.5f);
    vz_s = (float)((dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    vz_o = (float)(dgl_gl.depth_near + (dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    scissor(1, k);
    if (ms_n)
        r300_target(ms_col, ms_pitch * 4, 32, k[0], k[1], k[2], k[3]);
    else
        r300_target(rg_radeon_color_off(dgl_ctx.draw_front), rg_radeon.pitch_bytes, rg_radeon.bpp, k[0], k[1], k[2],
                    k[3]);

    /* Textures: stage 0 the first unit with one (unit 1 alone takes stage 0), then the second. */
    for (u = 0; u < 2; u++) {
        dgl_texture *t = u ? t1 : t0;
        if (!t || !(x[n] = unit_tex(n, u, t)))
            continue;
        unit_src[n] = u;
        st[n].env = env_of(dgl_tex_env(u));
        st[n].family = x[n]->family;
        if (st[n].env == R300_ENV_COMBINE)
            combine_of(&st[n], dgl_tex_env(u), n);
        r300_env_color(n, dgl_tex_env(u)->color);
        n++;
    }
    cur_tx[0] = x[0], cur_tx[1] = x[1];
    nunits = n;
    fogging = dgl_gl.fog;
    if (fogging) {
        r300_fog_color(dgl_gl.fog_color);
        r300_fog(dgl_gl.fog_mode == GL_LINEAR ? 1 : dgl_gl.fog_mode == GL_EXP ? 2 : 3, dgl_gl.fog_start, dgl_gl.fog_end,
                 dgl_gl.fog_density);
    }
    r300_layout_fog(n, fogging);
    r300_fprog(n, st);
    vfloats = 4 * (2 + n + fogging);

    /* The tests, the blend, the mask. */
    r300_blend(dgl_gl.blend, bfactor(dgl_gl.blend_src), bfactor(dgl_gl.blend_dst));
    r300_a2c = ms_n && dgl_gl.multisample && dgl_gl.sample_a2c;   /* (D3: with r300_ms, through r300_alpha_test) */
    if (dgl_gl.alpha_test) {
        float rf = dgl_gl.alpha_ref * 255.0f + 0.5f;
        r300_alpha_test(1, (int)(dgl_gl.alpha_func - GL_NEVER), rf < 0.0f ? 0 : rf > 255.0f ? 255 : mga_ifloor(rf));
    } else
        r300_alpha_test(0, 0, 0);
    if (rg_radeon.z_off) {
        const int zpx = ms_n ? ms_pitch : rg_radeon.z_pitch_bytes / (rg_radeon.depth_bits == 16 ? 2 : 4);
        const uint32_t zoff = ms_n ? ms_z : rg_radeon.z_off;
        if (dgl_gl.depth_test)
            r300_depth(zoff, zpx, rg_radeon.depth_bits, zs_of(dgl_gl.depth_func), dgl_gl.depth_mask);
        else if (dgl_gl.stencil_test && rg_radeon.depth_bits == 24)
            r300_depth(zoff, zpx, 24, R300_ZS_ALWAYS, 0);    /* (the buffer bound for the stencil) */
        else
            r300_depth(0, 0, rg_radeon.depth_bits, -1, 0);
    }
    if (dgl_gl.stencil_test && rg_radeon.depth_bits == 24)
        r300_stencil(1, zs_of(dgl_gl.stencil_func), dgl_gl.stencil_ref < 0 ? 0 : dgl_gl.stencil_ref > 255 ? 255 : dgl_gl.stencil_ref,
                     (int)(dgl_gl.stencil_mask & 255u), (int)(dgl_gl.stencil_writemask & 255u), sop(dgl_gl.stencil_fail),
                     sop(dgl_gl.stencil_zfail), sop(dgl_gl.stencil_zpass));
    else {
        r300_stencil(0, 0, 0, 0, 0, 0, 0, 0);
        if (dgl_gl.stencil_test)
            warn_once(5, "the stencil test needs a 32-bit context (Z24S8): not drawn at 16 bits");
    }
    r300_color_mask4((dgl_gl.color_mask[0] ? 1u : 0u) | (dgl_gl.color_mask[1] ? 2u : 0u) |
                     (dgl_gl.color_mask[2] ? 4u : 0u) | (dgl_gl.color_mask[3] ? 8u : 0u));
    dgl_gl.dirty &= ~(DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP);
    valid_ok = 1;
    valid_tex[0] = t0, valid_tex[1] = t1;
}

/* ---- Drawing ---------------------------------------------------------------- */

static float batch[BATCH_VERTS * MAX_FLOATS];
static int nbatch;                      /* vertices in it */

/* A stuck engine (the ring fetched nothing for half a second, or a wait for the engine ran out): the program ends
 * here with what was last sent. No reset: on bench F's X550 a reset didn't clear a hung 3D engine and the next
 * program's register writes froze the PC (2026-11-25); the ring's queue off, no more engine writes (radeon_dead), the
 * PC to be switched off and on. */
static void trace_say(const char *line) { DGL_ERR("%s", line); }

static void stuck_end(void)
{
    DGL_ERR("DGL-ERR r300: the engine stopped (%s; RBBM_STATUS %08lx, CP_RB_RPTR %08lx, CP_RB_WPTR %08lx); the "
            "program ends here, the engine not reset. Switch the PC off and on to clear the card.",
            radeon_cp_stuck ? "the ring not fetched for half a second" : "a wait for it ran out",
            (unsigned long)radeon_rd(RADEON_RBBM_STATUS), (unsigned long)radeon_rd(RADEON_CP_RB_RPTR),
            (unsigned long)radeon_rd(RADEON_CP_RB_WPTR));
    r300_trace_dump(trace_say);
    radeon_wr(RADEON_CP_CSQ_CNTL, RADEON_CSQ_PRIDIS_INDDIS);
    radeon_cp_forget();
    radeon_dead = 1;
    exit(3);
}

static void flush(void)
{
    if (nbatch) {
        PROF_SCOPE(PROF_D_SETUP);
        r300_draw(batch, nbatch);
        nbatch = 0;
    }
    if (radeon_cp_stuck || radeon_stalled)
        stuck_end();
}

static int rb_begin(void)
{
    if (!dgl_ctx.active || !rg_radeon.active)
        return 0;
    if (radeon_cp_stuck || radeon_stalled)
        stuck_end();
    validate();
    return 1;
}

static void rb_end(void) { flush(); }


/* A window-space vertex: x, y, z, 1/w; r, g, b, a; each set's s, t, 0, 1; the fog factor, 0, 0, 1. */
static void project(const dgl_cvtx *c, float *v, const dgl_cvtx *colour)
{
    float iw = 1.0f / c->w;
    int u;
    v[0] = c->x * iw * vx_s + vx_o;
    v[1] = c->y * iw * vy_s + vy_o;
    v[2] = c->z * iw * vz_s + vz_o;
    v[3] = iw;
    v[4] = colour->r, v[5] = colour->g, v[6] = colour->b, v[7] = colour->a;
    for (u = 0; u < nunits; u++) {
        float *p = v + 8 + 4 * u;
        p[0] = unit_src[u] ? c->s1 : c->s, p[1] = unit_src[u] ? c->t1 : c->t, p[2] = 0.0f, p[3] = 1.0f;
    }
    if (fogging) {                      /* (the distance: the factor per pixel in the fragment program) */
        float *p = v + 8 + 4 * nunits;
        p[0] = fabsf(c->eye_d), p[1] = 0.0f, p[2] = 0.0f, p[3] = 1.0f;
    }
}

static double offset_for(const float *p0, const float *p1, const float *p2)
{
    double x1, y1, z1, x2, y2, z2, det, m = 0;
    if (!dgl_gl.offset_fill || (dgl_gl.offset_factor == 0.0f && dgl_gl.offset_units == 0.0f))
        return 0;
    x1 = p1[0] - p0[0], y1 = p1[1] - p0[1], z1 = p1[2] - p0[2];
    x2 = p2[0] - p0[0], y2 = p2[1] - p0[1], z2 = p2[2] - p0[2];
    det = x1 * y2 - x2 * y1;
    if (det != 0) {
        double dzdx = fabs((z1 * y2 - z2 * y1) / det), dzdy = fabs((x1 * z2 - x2 * z1) / det);
        m = dzdx > dzdy ? dzdx : dzdy;
    }
    return dgl_gl.offset_factor * m + dgl_gl.offset_units / (rg_radeon.depth_bits == 24 ? 16777215.0 : 65535.0);
}

/* Culling and the polygon offset on the window vertices (vfloats apart): 0 when culled or of no area. */
static int finish(float *v, int n)
{
    double area2 = 0;
    int i;
    for (i = 0; i < n; i++) {
        const float *a = v + i * vfloats, *b = v + (i + 1 == n ? 0 : i + 1) * vfloats;
        area2 += (double)a[0] * b[1] - (double)b[0] * a[1];
    }
    if (area2 == 0) {
        dgl_prims.zero_area++;
        return 0;
    }
    if (dgl_gl.cull_face) {
        int front = (dgl_gl.front_face == GL_CCW) ? area2 < 0 : area2 > 0;
        if (dgl_gl.cull_mode == GL_FRONT_AND_BACK || (dgl_gl.cull_mode == GL_BACK) != front) {
            dgl_prims.culled++;
            return 0;
        }
    }
    {
        double off = offset_for(v, v + vfloats, v + 2 * vfloats);
        if (off != 0)
            for (i = 0; i < n; i++) {
                double z = v[i * vfloats + 2] + off;
                v[i * vfloats + 2] = (float)(z < 0 ? 0 : z > 1 ? 1 : z);
            }
    }
    return 1;
}

/* One window vertex (x, y, z, 1/w, ...) into the batch as the chip takes it: x, y and z times w, then w (r300_perspective:
 * the VTE divides). */
static void put_vertex(const float *v)
{
    float *d = batch + (size_t)nbatch * (size_t)vfloats, w = 1.0f / v[3];
    d[0] = v[0] * w, d[1] = v[1] * w, d[2] = v[2] * w, d[3] = w;
    memcpy(d + 4, v + 4, (size_t)(vfloats - 4) * 4u);
    nbatch++;
}

/* A convex polygon of n window vertices into the batch as a fan of triangles. */
static void emit_fan(const float *v, int n)
{
    int i;
    for (i = 1; i + 1 < n; i++) {
        if (nbatch + 3 > BATCH_VERTS)
            flush();
        put_vertex(v);
        put_vertex(v + (size_t)i * (size_t)vfloats);
        put_vertex(v + (size_t)(i + 1) * (size_t)vfloats);
    }
    tris += (unsigned)(n - 2);
}

static unsigned outcodes(const dgl_cvtx *v, unsigned *guard)
{
    union { float f; uint32_t u; } d[10];
    float gw = GUARD * v->w;
    d[0].f = v->z + v->w, d[1].f = v->w - v->z;
    d[2].f = v->x + v->w, d[3].f = v->w - v->x, d[4].f = v->y + v->w, d[5].f = v->w - v->y;
    d[6].f = v->x + gw, d[7].f = gw - v->x, d[8].f = v->y + gw, d[9].f = gw - v->y;
    *guard = (d[0].u >> 31) | (d[1].u >> 31) << 1 | (d[6].u >> 31) << 2 | (d[7].u >> 31) << 3 |
             (d[8].u >> 31) << 4 | (d[9].u >> 31) << 5;
    return (d[0].u >> 31) | (d[1].u >> 31) << 1 | (d[2].u >> 31) << 2 | (d[3].u >> 31) << 3 |
           (d[4].u >> 31) << 4 | (d[5].u >> 31) << 5;
}

static void rb_triangle(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov)
{
    PROF_SCOPE(PROF_D_PROJ);
    dgl_cvtx in[3], out[9];
    float v[9 * MAX_FLOATS];
    int n, i, flat = dgl_gl.shade_model == GL_FLAT;
    unsigned ga, gb, gc;
    dgl_prims.tris_in++;
    if (outcodes(a, &ga) & outcodes(b, &gb) & outcodes(c, &gc)) {
        dgl_prims.clipped++;
        return;
    }
    if (!(ga | gb | gc)) {
        n = 3;
        project(a, v, flat ? prov : a), project(b, v + vfloats, flat ? prov : b);
        project(c, v + 2 * vfloats, flat ? prov : c);
    } else {
        in[0] = *a; in[1] = *b; in[2] = *c;
        if (flat)
            for (i = 0; i < 3; i++) {
                in[i].r = prov->r; in[i].g = prov->g; in[i].b = prov->b; in[i].a = prov->a;
            }
        n = dgl_clip_polygon(in, 3, out, GUARD, GUARD);
        if (n < 3) {
            dgl_prims.clipped++;
            return;
        }
        for (i = 0; i < n; i++)
            project(&out[i], v + i * vfloats, &out[i]);
    }
    if (!finish(v, n))
        return;
    emit_fan(v, n);
}

/* A polygon wholly inside the guard band, of up to 16 vertices: each vertex projected once, sent as a fan; else
 * triangle by triangle. */
static void rb_polygon(const dgl_cvtx *v, int n, const dgl_cvtx *prov)
{
    PROF_SCOPE(PROF_D_PROJ);
    float w[16 * MAX_FLOATS];
    unsigned oc = 0, out = ~0u;
    int i, flat = dgl_gl.shade_model == GL_FLAT;
    if (n < 3)
        return;
    for (i = 0; i < n; i++) {
        unsigned g;
        out &= outcodes(&v[i], &g);
        oc |= g;
    }
    if (out) {
        dgl_prims.clipped++;
        return;
    }
    if (n > 16 || oc) {
        for (i = 1; i + 1 < n; i++)
            rb_triangle(&v[0], &v[i], &v[i + 1], prov);
        return;
    }
    dgl_prims.tris_in += (unsigned)(n - 2);
    for (i = 0; i < n; i++)
        project(&v[i], w + i * vfloats, flat ? prov : &v[i]);
    if (!finish(w, n))
        return;
    emit_fan(w, n);
    dgl_prims.seqs++;
}

/* A line: a quad half the width either side, across its minor axis, b's colour when flat. */
static void rb_line(const dgl_cvtx *a, const dgl_cvtx *b)
{
    dgl_cvtx in[3], out[9];
    float p[2 * MAX_FLOATS], q[4 * MAX_FLOATS];
    float hw = (dgl_gl.line_width > 1.0f ? dgl_gl.line_width : 1.0f) * 0.5f;
    int i;
    in[0] = *a; in[1] = *b; in[2] = *b;
    if (dgl_gl.shade_model == GL_FLAT) {
        in[0].r = b->r; in[0].g = b->g; in[0].b = b->b; in[0].a = b->a;
    }
    if (dgl_clip_polygon(in, 3, out, GUARD, GUARD) < 2)
        return;
    project(&out[0], p, &out[0]);
    project(&out[1], p + vfloats, &out[1]);
    for (i = 0; i < 4; i++)
        memcpy(q + i * vfloats, p + (i < 2 ? 0 : vfloats), (size_t)vfloats * 4u);
    if (fabsf(p[vfloats] - p[0]) >= fabsf(p[vfloats + 1] - p[1])) {    /* x-major: widen in y */
        q[1] -= hw, q[vfloats + 1] += hw, q[2 * vfloats + 1] += hw, q[3 * vfloats + 1] -= hw;
    } else {
        q[0] -= hw, q[vfloats] += hw, q[2 * vfloats] += hw, q[3 * vfloats] -= hw;
    }
    emit_fan(q, 4);
    lines_++;
}

/* A point: a square of the point size about its centre; none when the centre is outside the view volume. */
static void rb_point(const dgl_cvtx *a)
{
    float p[MAX_FLOATS], q[4 * MAX_FLOATS];
    float h = (dgl_gl.point_size > 1.0f ? dgl_gl.point_size : 1.0f) * 0.5f;
    int i;
    if (dgl_outcode(a, 1.0f, 1.0f))
        return;
    project(a, p, a);
    for (i = 0; i < 4; i++)
        memcpy(q + i * vfloats, p, (size_t)vfloats * 4u);
    q[0] -= h, q[1] -= h;
    q[vfloats] += h, q[vfloats + 1] -= h;
    q[2 * vfloats] += h, q[2 * vfloats + 1] += h;
    q[3 * vfloats] -= h, q[3 * vfloats + 1] += h;
    emit_fan(q, 4);
    points_++;
}

/* GL_POLYGON whole to rb_polygon (each vertex projected and sent once), as the Rage 128's. */
static int rb_fast(GLenum mode, GLsizei count, const GLint *idx, GLint first)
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
    nbatch = 0;
    ms_n = 0;                                   /* (D3: a new context's heap; r300_3d_init turns GB_AA_CONFIG off) */
    r300_ms = r300_a2c = 0;
    {
        const char *e = getenv("DGL_ANISO_HQ");         /* (1: the R500's high-quality anisotropy, D1) */
        r300_aniso_hq = e && *e && *e != '0';
    }
    {
        const char *e = getenv("DGL_R300_IMMD");        /* (0: the ring's vertices as register packets; XR2's test) */
        if (e)
            r300_immd = e[0] != '0';
    }
    r300_3d_init();
    r300_perspective(1);
    dgl_sink.begin = rb_begin;
    dgl_sink.triangle = rb_triangle;
    dgl_sink.fast = rb_fast;
    dgl_sink.polygon = rb_polygon;
    dgl_sink.line = rb_line;
    dgl_sink.point = rb_point;
    dgl_sink.end = rb_end;
}

static uint32_t ub(float v)
{
    float f = v * 255.0f + 0.5f;
    return f <= 0.0f ? 0u : f >= 255.0f ? 255u : (uint32_t)f;
}

/* Clears by the 2D engine, in the scissor: colour (the colour mask by the write mask), and the depth buffer, the
 * depth's and the stencil's bits each by its own (Z24S8: the depth in the top 24 bits, the stencil the low 8). */
/* (D3) A multisample buffer cleared: every sample takes the value, so a clear of the whole window fills its memory
 * whole, tiles and all (a surface of ms_pitch by ms_rows x samples). A scissored one is ms_clear_quad's. */
static void ms_fill(uint32_t off, int bytes, uint32_t v, uint32_t wm)
{
    radeon_set_target(off, ms_pitch * bytes, bytes * 8);
    radeon_set_clip(0, 0, ms_pitch, ms_rows * ms_n);
    radeon_fill_masked(0, 0, ms_pitch, ms_rows * ms_n, v, wm);
}

/* (D3) The buffers for `samples` at 32 bits on the R500 (2, 4 or 6: the closest at or below the count asked), from
 * the texture heap just after the context's start: the count given, 0 none. */
static int msaa(int samples)
{
    const int n = samples >= 6 ? 6 : samples >= 4 ? 4 : 2, zb = rg_radeon.depth_bits == 16 ? 2 : 4;
    uint32_t cbytes, zbytes;
    if (!(radeon.flags & RADEON_R500) || rg_radeon.bpp != 32)
        return 0;                               /* (Mesa's r300_screen.c: RGBA8 or depth formats only) */
    ms_pitch = (dgl_ctx.width + 31) & ~31;
    ms_rows = (dgl_ctx.height + 15) & ~15;
    cbytes = (uint32_t)ms_pitch * 4u * (uint32_t)ms_rows * (uint32_t)n;
    zbytes = rg_radeon.z_off ? (uint32_t)ms_pitch * (uint32_t)zb * (uint32_t)ms_rows * (uint32_t)n : 0u;
    if (dgl_vram_alloc(cbytes + 4096u, &ms_col_blk) != 0)
        return 0;
    if (zbytes && dgl_vram_alloc(zbytes + 4096u, &ms_z_blk) != 0) {
        dgl_vram_free(ms_col_blk);
        return 0;
    }
    ms_col = (ms_col_blk + 4095u) & ~4095u;
    ms_z = zbytes ? (ms_z_blk + 4095u) & ~4095u : 0u;
    ms_n = n;
    r300_ms = 1;
    r300_msaa(n);
    valid_ok = 0;
    dgl_gl.dirty |= DGL_DIRTY_RASTER | DGL_DIRTY_TARGET;
    DGL_WARN("DGL-MSAA %d samples: colour at %08lx, depth at %08lx, %lu KB", n, (unsigned long)ms_col,
             (unsigned long)ms_z, (unsigned long)((cbytes + zbytes) >> 10));
    return n;
}

/* (D3) The samples averaged into the buffer GL draws to: a quad over the whole window in a plain state, the
 * resolve's registers around it (r300_resolve_begin: the destination's linear pitch meanwhile), then GL's state
 * back and validated again. */
static void resolve(void)
{
    static dgl_gl_state keep;
    dgl_cvtx q[4];
    int i;
    if (!ms_n)
        return;
    keep = dgl_gl;
    dgl_gl.texture_2d = dgl_gl.texture_2d1 = dgl_gl.texture_cube[0] = dgl_gl.texture_cube[1] = 0;
    dgl_gl.blend = dgl_gl.depth_test = dgl_gl.stencil_test = dgl_gl.alpha_test = dgl_gl.fog = 0;
    dgl_gl.cull_face = dgl_gl.scissor_test = dgl_gl.sample_a2c = 0;
    dgl_gl.color_mask[0] = dgl_gl.color_mask[1] = dgl_gl.color_mask[2] = dgl_gl.color_mask[3] = GL_TRUE;
    dgl_gl.polygon_mode = GL_FILL;
    dgl_gl.shade_model = GL_SMOOTH;
    dgl_gl.viewport[0] = dgl_gl.viewport[1] = 0;
    dgl_gl.viewport[2] = dgl_ctx.width;
    dgl_gl.viewport[3] = dgl_ctx.height;
    dgl_gl.dirty |= DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG;
    valid_ok = 0;
    validate();
    r300_resolve_begin(ms_col, ms_pitch, rg_radeon_color_off(dgl_ctx.draw_front), rg_radeon.pitch_bytes / 4);
    memset(q, 0, sizeof q);
    for (i = 0; i < 4; i++) {
        q[i].x = (i == 1 || i == 2) ? 1.0f : -1.0f;
        q[i].y = i >= 2 ? 1.0f : -1.0f;
        q[i].w = 1.0f;
        q[i].a = 1.0f;
    }
    rb_polygon(q, 4, &q[0]);
    flush();
    r300_resolve_end();
    dgl_gl = keep;
    dgl_gl.dirty |= DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG;
    valid_ok = 0;
}

/* (D3) A scissored clear while multisampling: a quad over the window, cut by GL's scissor, in the clear's own state,
 * so every sample of the pixels inside takes the colour (under GL's colour mask), the depth (the test always passing)
 * and the stencil (replaced, under its write mask); GL's state back after, as resolve's. */
static void ms_clear_quad(GLbitfield mask)
{
    static dgl_gl_state keep;
    dgl_cvtx q[4];
    const int dc = (mask & GL_COLOR_BUFFER_BIT) != 0;
    const int dz = (mask & GL_DEPTH_BUFFER_BIT) && dgl_gl.depth_mask && rg_radeon.z_off;
    const int ds = (mask & GL_STENCIL_BUFFER_BIT) && rg_radeon.z_off && rg_radeon.depth_bits == 24;
    const double d = dgl_gl.clear_depth < 0 ? 0 : dgl_gl.clear_depth > 1 ? 1 : dgl_gl.clear_depth;
    int i;
    if (!dc && !dz && !ds)
        return;
    keep = dgl_gl;
    dgl_gl.texture_2d = dgl_gl.texture_2d1 = dgl_gl.texture_cube[0] = dgl_gl.texture_cube[1] = 0;
    dgl_gl.blend = dgl_gl.alpha_test = dgl_gl.fog = dgl_gl.cull_face = dgl_gl.offset_fill = 0;
    dgl_gl.sample_a2c = dgl_gl.sample_a2one = dgl_gl.sample_coverage = 0;
    if (!dc)
        dgl_gl.color_mask[0] = dgl_gl.color_mask[1] = dgl_gl.color_mask[2] = dgl_gl.color_mask[3] = GL_FALSE;
    dgl_gl.depth_test = dz;
    dgl_gl.depth_func = GL_ALWAYS;
    dgl_gl.depth_mask = 1;
    dgl_gl.stencil_test = ds;
    dgl_gl.stencil_func = GL_ALWAYS;
    dgl_gl.stencil_ref = dgl_gl.clear_stencil;
    dgl_gl.stencil_mask = 255u;
    dgl_gl.stencil_fail = dgl_gl.stencil_zfail = dgl_gl.stencil_zpass = GL_REPLACE;
    dgl_gl.polygon_mode = GL_FILL;
    dgl_gl.shade_model = GL_SMOOTH;
    dgl_gl.viewport[0] = dgl_gl.viewport[1] = 0;
    dgl_gl.viewport[2] = dgl_ctx.width;
    dgl_gl.viewport[3] = dgl_ctx.height;
    dgl_gl.depth_near = 0.0, dgl_gl.depth_far = 1.0;
    dgl_gl.dirty |= DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP;
    valid_ok = 0;
    validate();                                 /* (the quad's state, the scissor's included, sent before it) */
    memset(q, 0, sizeof q);
    for (i = 0; i < 4; i++) {
        q[i].x = (i == 1 || i == 2) ? 1.0f : -1.0f;
        q[i].y = i >= 2 ? 1.0f : -1.0f;
        q[i].z = (float)(2.0 * d - 1.0);
        q[i].w = 1.0f;
        q[i].r = keep.clear_color[0], q[i].g = keep.clear_color[1], q[i].b = keep.clear_color[2];
        q[i].a = keep.clear_color[3];
    }
    rb_polygon(q, 4, &q[0]);
    flush();
    dgl_gl = keep;
    dgl_gl.dirty |= DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP;
    valid_ok = 0;
}

static void clear(GLbitfield mask)
{
    int c[4];
    if (!dgl_ctx.active || !rg_radeon.active)
        return;
    flush();
    scissor(0, c);
    if (ms_n && (c[0] > 0 || c[1] > 0 || c[2] < dgl_ctx.width || c[3] < dgl_ctx.height)) {
        ms_clear_quad(mask);
        return;
    }
    if (mask & GL_COLOR_BUFFER_BIT) {
        const GLfloat *k = dgl_gl.clear_color;
        const GLboolean *m = dgl_gl.color_mask;
        uint32_t v, wm;
        if (rg_radeon.bpp == 32) {
            v = ub(k[3]) << 24 | ub(k[0]) << 16 | ub(k[1]) << 8 | ub(k[2]);
            wm = (m[3] ? 0xFF000000u : 0) | (m[0] ? 0xFF0000u : 0) | (m[1] ? 0xFF00u : 0) | (m[2] ? 0xFFu : 0);
        } else {
            v = (ub(k[0]) >> 3) << 11 | (ub(k[1]) >> 2) << 5 | (ub(k[2]) >> 3);
            wm = (m[0] ? 0xF800u : 0) | (m[1] ? 0x07E0u : 0) | (m[2] ? 0x001Fu : 0);
            wm |= wm << 16;
        }
        if (ms_n)
            ms_fill(ms_col, 4, v, wm);
        else {
            radeon_set_target(rg_radeon_color_off(dgl_ctx.draw_front), rg_radeon.pitch_bytes, rg_radeon.bpp);
            radeon_set_clip(c[0], c[1], c[2], c[3]);
            radeon_fill_masked(c[0], c[1], c[2] - c[0], c[3] - c[1], v, wm);
        }
    }
    if (rg_radeon.z_off) {
        const int dz = (mask & GL_DEPTH_BUFFER_BIT) && dgl_gl.depth_mask;
        const int ds = (mask & GL_STENCIL_BUFFER_BIT) && rg_radeon.depth_bits == 24;
        if (dz || ds) {
            double d = dgl_gl.clear_depth < 0 ? 0 : dgl_gl.clear_depth > 1 ? 1 : dgl_gl.clear_depth;
            uint32_t v, wm;
            if (rg_radeon.depth_bits == 24) {
                v = (uint32_t)(d * 16777215.0 + 0.5) << 8 | ((uint32_t)dgl_gl.clear_stencil & 255u);
                wm = (dz ? 0xFFFFFF00u : 0u) | (ds ? dgl_gl.stencil_writemask & 255u : 0u);
            } else {
                v = (uint32_t)(d * 65535.0 + 0.5);
                v |= v << 16;
                wm = 0xFFFFFFFFu;
            }
            if (ms_n)
                ms_fill(ms_z, rg_radeon.depth_bits == 24 ? 4 : 2, v, wm);
            else {
                radeon_set_target(rg_radeon.z_off, rg_radeon.z_pitch_bytes, rg_radeon.depth_bits == 24 ? 32 : 16);
                radeon_set_clip(c[0], c[1], c[2], c[3]);
                radeon_fill_masked(c[0], c[1], c[2] - c[0], c[3] - c[1], v, wm);
            }
        }
    }
}

static void caps(dgl_caps *c)
{
    static char name[64];
    memset(c, 0, sizeof *c);
    strcpy(name, "ATI ");
    strncat(name, radeon.name ? radeon.name : "Radeon (R300)", sizeof name - 5);
    c->renderer = name;
    c->texture_units = 2;
    c->sub_narrow = 1;
    c->max_texture_size = 2048;
    c->dot3 = 1;                                /* (GL_ARB_texture_env_dot3: the RGB unit's DP3) */
    /* (D1: 16:1 and the bias on the R500, drawn on athlon64's X1650 Pro; the R300 and R400 have them too, but no bench
     * to prove them on now: not offered there) */
    if (radeon.flags & RADEON_R500) {
        c->max_anisotropy = 16;
        c->max_lod_bias = 15;                   /* (TX_FILTER1's 10 bits: -16 to +15 31/32; Mesa's 16) */
        c->max_samples = 6;                     /* (D3: 2, 4 or 6, at 32 bits only: GL_SAMPLES says) */
    }
}

static void synced(void) { dgl_vram_sync_done(); }   /* (the blocks retired before it are free) */

/* A rectangle of a single-level texture (GLQuake's lightmaps) written in place once the engine is idle; anything else
 * is made again whole at its next use (t->dirty). */
static int tex_sub(dgl_texture *t, int level, int x, int y, int w, int h)
{
    xtex *tx = (xtex *)t->be;
    const dgl_level *l = &t->level[level];
    uint32_t pitch;
    int j;
    if (!tx || level != 0 || tx->levels != 1 || tx->pal || !l->rgba || t->dirty || l->w != tx->w || l->h != tx->h ||
        x < 0 || y < 0 || x + w > l->w || y + h > l->h || is_dxt(tx->fmt))
        return 0;           /* (DXT's blocks: made again from the program's, glCompressedTexSubImage2DARB's included) */
    pitch = ((uint32_t)l->w * (uint32_t)tx->cpp + 31u) & ~31u;
    flush();
    if (radeon_sync(1000000) != 0)
        return 0;
    for (j = 0; j < h; j++)
        put_texels(radeon.fb + tx->base + (uint32_t)(y + j) * pitch + (uint32_t)x * (uint32_t)tx->cpp,
                   l->rgba + ((size_t)(y + j) * (size_t)l->w + (size_t)x) * 4u, w, tx->fmt, tx->family);
    valid_ok = 0;                               /* (the unit set again: its texture cache invalidated) */
    dgl_texc.sub_fast++;
    dgl_texc.sub_sync++;
    return 1;
}

static void tex_free(dgl_texture *t) { tex_drop(t); }

static int tex_info(const dgl_texture *t, int rgba[4])
{
    const xtex *x = (const xtex *)t->be;
    if (!x)
        return 0;
    switch (x->fmt) {
    case R300_TEXF_RGB565: rgba[0] = 5, rgba[1] = 6, rgba[2] = 5, rgba[3] = 0; break;
    case R300_TEXF_ARGB1555: rgba[0] = rgba[1] = rgba[2] = 5, rgba[3] = 1; break;
    case R300_TEXF_ARGB4444: rgba[0] = rgba[1] = rgba[2] = rgba[3] = 4; break;
    default: rgba[0] = rgba[1] = rgba[2] = rgba[3] = 8; break;
    }
    return 1;
}

static void tex_reset(uint32_t start, uint32_t end)
{
    int i, n = dgl_texture_count();
    dgl_texture *t;
    valid_ok = 0;
    cur_tx[0] = cur_tx[1] = NULL;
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
    s->tris_offloaded = tris;                   /* (every triangle: the chip sets them up) */
    s->mem_used = dgl_vram_used();
}

/* The Radeon device found an R300-family chip: this back end, not the R100's (context.c's backend_for). */
int dgl_r300_wanted(void) { return (radeon.flags & RADEON_R300) != 0; }
int dgl_r200_found(void) { return (radeon.flags & RADEON_R200) != 0; }   /* (the R200 plan: no back end yet) */

const dgl_backend dgl_r300_backend = {
    .name = "r300",
    .dev = &rg_radeon_device,
    .caps = caps,
    .install = install,
    .clear = clear,
    .synced = synced,
    .msaa = msaa,
    .resolve = resolve,
    .tex_sub = tex_sub,
    .tex_free = tex_free,
    .tex_info = tex_info,
    .tex_reset = tex_reset,
    .tex_change = NULL,
    .stats = stats,
};
