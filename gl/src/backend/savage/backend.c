/* backend.c - DOS-GL's drawing back end on the S3 Savage4 (backend.h; RetroGPU's docs/savage.md, the Savage4 plan's
 * S4-5): GL's drawing on the Savage4 device (hal/src/rg/savage.c) through the Savage layer's 3D engine
 * (hal/src/savage/tri.c: the state registers and DRAW_PRIM through the BCI).
 *
 * The chip sets triangles up itself from window-space vertices (Direct3D's TLVERTEX, the TNT2's), so this is the
 * TNT2 back end's shape (gl/src/backend/riva/backend.c): clip-space vertices clipped (the shared clipper, a guard
 * band), projected, culled and offset here, then sent with their colours, 1/w, two units' coordinates and a fog
 * factor. What S4-3 and S4-4 measured decides the rest:
 *   - the chip samples at whole-pixel centres with Direct3D's top-left rule: vertices go half a pixel up and left;
 *   - the colour and depth buffers are tiled (the device's back and depth buffers), a frame blitted at the swap;
 *   - textures are tiled by the CPU (tex.c, Mesa's layout), in RGB565, ARGB1555, ARGB4444 or ARGB8888;
 *   - the level is floor(1.25 (lambda + dBias/32)) by the footprint's area: dBias +10 puts the first step at GL's
 *     lambda 0.5 (Mesa's SAVAGE4_LOD_OFFSET); there is no trilinear, so GL's *_MIPMAP_LINEAR take the nearer level;
 *   - one filter for minification and magnification (bilinear when GL's magnification filter is);
 *   - the combiner's stages (docs/savage.md's table) carry GL's environments and GL_ARB_texture_env_combine,
 *     GL_BLEND on unit 0 by both stages (Mesa's Blend0/Blend1);
 *   - blending, the alpha test, depth and stencil (Z24S8 at 32 bits) are GL's, function for function;
 *   - fog by a factor per vertex in the specular's top byte (Mesa's way), triangles split where it changes fast;
 *   - no per-channel colour mask (writes all or nothing), no colour-index textures natively (expanded).
 * Lines and points are drawn as quads. */
#include "../backend.h"
#include "../../dgl/dgl.h"
#include "../../gl/gl_draw.h"
#include "../mga/vram.h"
#include "rg/savage_dev.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/prof.h"
#include "mga/fp.h"
#include "mga/x87math.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* NDC units either side: the clipper's planes beyond the viewport. 4.0 kept: the Savage4's GLQuake runs at 640x480 (61-68
   fps, docs/savage.md) couldn't have walked the ~5 M pixels a frame a 4.0 band gives GLQuake's triangles (the
   Permedia 2's chip did, 2026-12-13: docs/3dlabs.md), so its rasteriser doesn't walk what its scissor rejects.
   DGL_SAVAGE_GUARD=x (>= 1; 1.01: the viewport's edges) for the A/B on the card. */
static float guard_ndc = 4.0f;
#define GUARD guard_ndc
#define LOD_OFFSET 10                   /* dBias's 1/32 levels: GL's first level step (docs/savage.md, SMIP) */

/* The combiner's fields (docs/savage.md, S4-4) */
#define TB_A1(s)      ((uint32_t)(s))           /* colour arg1: 0 texel, 1 diffuse, 2 constant, 3 the stage before */
#define TB_A2(s)      ((uint32_t)(s) << 2)      /* colour arg2: 0 the stage before, 1 diffuse, 2 constant, 4 texel */
#define TB_INVALPHA   (1u << 5)
#define TB_INVA2      (1u << 6)
#define TB_MOD1_ZERO  (1u << 8)
#define TB_MOD2(m)    ((uint32_t)(m) << 9)      /* 0 x arg2, 1 x alpha, 2 x 1, 3 x unit 0's texel */
#define TB_ADD_A2     (1u << 11)
#define TB_BLEND      (1u << 13)
#define TB_SUB        (1u << 14)
#define TB_BIAS       (1u << 15)
#define TB_AA1(s)     ((uint32_t)(s) << 16)     /* the alpha's */
#define TB_AA2(s)     ((uint32_t)(s) << 18)
#define TB_AMOD1_ZERO (1u << 21)
#define TB_AMOD2(m)   ((uint32_t)(m) << 22)
#define TB_AADD_A2    (1u << 24)
#define TB_ABLEND     (1u << 25)
#define TB_ASUB       (1u << 26)
#define TB_SHIFT(k)   ((uint32_t)(k) << 30)     /* x 1, 2, 4: TexBlendCtrl0's scales the final colour, TexBlendCtrl1's
                                                 * the final alpha, whichever stage (SCOMB sweep 5) */
enum { S1_TEX = 0, S1_DIFF = 1, S1_CONST = 2, S1_PREV = 3 };
enum { S2_PREV = 0, S2_DIFF = 1, S2_CONST = 2, S2_SPEC = 3, S2_TEX = 4 };
/* TexCtrl's (a unit's): */
#define TC_XPR        (1u << 21)                /* the texel's alpha (and Mesa always) */
#define TC_CBLENDSEL(s) ((uint32_t)(s) << 22)   /* colour's alpha: 0 texel, 1 diffuse, 2 constant, 3 the stage before */
#define TC_A1COPY     (1u << 24)
#define TC_A2COPY     (1u << 25)
#define TC_A1INV      (1u << 26)
#define TC_ABLENDSEL(s) ((uint32_t)(s) << 28)
#define TC_AA1INV     (1u << 30)
#define TC_AA2INV     (1u << 31)

/* A texture's copy in VRAM. */
typedef struct {
    uint32_t block, off;                /* the heap's block and the base level (4 KB aligned) */
    unsigned tft;                       /* SAVAGE_TFT_* */
    int      lw, lh, levels;
    int      has_alpha, has_colour;     /* the format keeps the texel's alpha; its colour (not GL_ALPHA) */
    unsigned stamp;
    unsigned palgen;
    const dgl_palette *pal;
} stex;

static unsigned stamp;
static uint32_t tris, lines_, points_;
static int warned[32];              /* (warn_once's keys: 0-12, the environments' from W_ENV, 16) */

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        DGL_WARN("DGL-WARN savage: %s", what);
    }
}

/* ---- Textures ------------------------------------------------------------- */

static int log2_of(int v) { int l = 0; while ((1 << l) < v) l++; return l; }
static uint8_t q4[256], q5[256], q6[256];

static void q_tables(void)
{
    static int ready;
    unsigned v;
    if (ready)
        return;
    for (v = 0; v < 256; v++)
        q4[v] = (uint8_t)((v * 15 + 127) / 255), q5[v] = (uint8_t)((v * 31 + 127) / 255),
        q6[v] = (uint8_t)((v * 63 + 127) / 255);
    ready = 1;
}

/* Plain RGB and luminance at eight bits a component: asked for by size, or unsized on a 32-bit screen (the TNT2
 * back end's rule); else RGB565. */
static int at_8bits(GLint f)
{
    switch (f) {
    case GL_RGB8: case GL_RGB10: case GL_RGB12: case GL_RGB16:
        return 1;
    case 3: case GL_RGB: case 1: case GL_LUMINANCE: case GL_COMPRESSED_RGB_ARB: case GL_COMPRESSED_RGB_S3TC_DXT1_EXT:
        return rg_savage.bpp == 32;
    default:
        return 0;
    }
}

static int tex_store(int ifc, GLint ifmt)
{
    (void)ifc;
    return at_8bits(ifmt) ? DGL_ST_RGB8 : DGL_ST_RGB565R;   /* (q5/q6's rounding, as here) */
}

static unsigned chip_format(const dgl_level *l, int *has_alpha)
{
    *has_alpha = 1;
    switch (l->ifc) {
    case DGL_IF_RGB5_A1:
        return SAVAGE_TFT_ARGB1555;
    case DGL_IF_RGB:
    case DGL_IF_LUMINANCE:
        *has_alpha = 0;
        return at_8bits(l->ifmt) ? SAVAGE_TFT_ARGB8888 : SAVAGE_TFT_RGB565;
    case DGL_IF_RGBA:
        return l->ifmt == GL_RGBA4 || l->ifmt == GL_RGBA2 ? SAVAGE_TFT_ARGB4444 : SAVAGE_TFT_ARGB8888;
    default:                            /* (luminance-alpha, alpha, intensity: their RGBA8 copies as they are) */
        return SAVAGE_TFT_ARGB8888;
    }
}

static void tex_drop(dgl_texture *t)
{
    stex *x = (stex *)t->be;
    if (x) {
        if (dgl_vram_retire(x->block) != 0) {   /* (drawing queued may still read it: free after the next sync) */
            savage_sync(1000000);
            dgl_vram_sync_done();
            dgl_vram_free(x->block);
        }
        free(x);
        t->be = NULL;
    }
}

static int room(uint32_t size, uint32_t *block, const dgl_texture *keep)
{
    while (dgl_vram_alloc(size, block) != 0) {
        dgl_texture *old = NULL, *u;
        int i, n = dgl_texture_count();
        if (dgl_vram_retired()) {
            savage_sync(1000000);
            dgl_vram_sync_done();
            continue;
        }
        for (i = 0; i < n; i++)
            if ((u = dgl_texture_nth(i)) && u->be && u != keep &&
                (!old || ((stex *)u->be)->stamp < ((stex *)old->be)->stamp))
                old = u;
        if (!old)
            return -1;
        tex_drop(old);
        dgl_texc.evictions++;
    }
    return 0;
}

/* One level, RGBA8 rows, converted to the chip's format and written tiled (tex.c) */
static void upload_level(uint32_t off, unsigned tft, int w0, int h0, int level, const uint8_t *s, int w, int h)
{
    static uint8_t *tmp;
    static size_t tmp_bytes;
    const int kind = tft == SAVAGE_TFT_ARGB8888 ? SAVAGE_TEX_32 : SAVAGE_TEX_16;
    const size_t bytes = (size_t)w * h * (kind == SAVAGE_TEX_32 ? 4 : 2);
    int i;
    if (bytes > tmp_bytes) {
        uint8_t *t = (uint8_t *)malloc(bytes);
        if (!t)
            return;
        free(tmp);
        tmp = t, tmp_bytes = bytes;
    }
    q_tables();
    if (kind == SAVAGE_TEX_32) {
        uint32_t *d = (uint32_t *)tmp;
        for (i = 0; i < w * h; i++, s += 4)
            d[i] = (uint32_t)s[3] << 24 | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2];
    } else {
        uint16_t *d = (uint16_t *)tmp;
        if (tft == SAVAGE_TFT_RGB565)
            for (i = 0; i < w * h; i++, s += 4)
                d[i] = (uint16_t)(q5[s[0]] << 11 | q6[s[1]] << 5 | q5[s[2]]);
        else if (tft == SAVAGE_TFT_ARGB1555)
            for (i = 0; i < w * h; i++, s += 4)
                d[i] = (uint16_t)((s[3] >> 7) << 15 | q5[s[0]] << 10 | q5[s[1]] << 5 | q5[s[2]]);
        else
            for (i = 0; i < w * h; i++, s += 4)
                d[i] = (uint16_t)(q4[s[3]] << 12 | q4[s[0]] << 8 | q4[s[1]] << 4 | q4[s[2]]);
    }
    savage_tex_upload(savage.fb + off, kind, (unsigned)w0, (unsigned)h0, level, tmp);
}

/* The texture's copy, made or made again when its levels changed. NULL: draw untextured. */
static stex *prepare(dgl_texture *t)
{
    PROF_SCOPE(PROF_D_TEX);
    stex *x = (stex *)t->be;
    const dgl_level *l0 = &t->level[0];
    unsigned tft;
    uint32_t size;
    int alpha, n, i, lw, lh;
    const dgl_palette *pal = l0->idx ? dgl_palette_for(t) : NULL;
    if (x && !t->dirty && (!pal || (x->pal == pal && x->palgen == pal->gen))) {
        x->stamp = ++stamp;
        return x;
    }
    if (!DGL_LEVEL_DEFINED(l0))
        return NULL;
    lw = log2_of(l0->w), lh = log2_of(l0->h);
    if ((1 << lw) != l0->w || (1 << lh) != l0->h || lw > 11 || lh > 11)
        return NULL;
    if (pal)
        tft = SAVAGE_TFT_ARGB8888, alpha = 1;
    else
        tft = chip_format(l0, &alpha);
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
    if (!pal && rg_savage.bpp == 16 && l0->ifc == DGL_IF_RGBA && (l0->ifmt == 4 || l0->ifmt == GL_RGBA)) {
        /* An unsized RGBA texture on a 16-bit screen in a 16-bit format by its texels' alpha, as the Matrox back end
         * stores them (GL leaves an unsized format's precision to the implementation): RGB565 opaque, ARGB1555
         * cut-out, ARGB4444 any other. The Savage4 is held back by its memory's bandwidth: half the texels' bytes
         * took Polymost's demo 1 on bench E from 87.0 to 96.6 fps (2026-12-08). A sized GL_RGBA8 keeps ARGB8888. */
        int cls = DGL_ALPHA_OPAQUE;
        for (i = 0; i < n && cls != DGL_ALPHA_GRADIENT; i++) {
            const dgl_level *l = &t->level[i];
            const uint8_t *src = dgl_level_rgba(l, i);
            const int c = src ? dgl_alpha_class(src, (long)l->w * l->h) : DGL_ALPHA_GRADIENT;
            if (c > cls)
                cls = c;
        }
        tft = cls == DGL_ALPHA_OPAQUE ? SAVAGE_TFT_RGB565 : cls == DGL_ALPHA_BINARY ? SAVAGE_TFT_ARGB1555
                                                                                     : SAVAGE_TFT_ARGB4444;
    }
    size = savage_tex_bytes(tft == SAVAGE_TFT_ARGB8888 ? SAVAGE_TEX_32 : SAVAGE_TEX_16, (unsigned)l0->w,
                            (unsigned)l0->h, n);
    {
        stex *old = (stex *)t->be;
        uint32_t oldblock = old ? old->block : 0;
        t->be = NULL;
        free(old);
        x = (stex *)calloc(1, sizeof *x);
        if (!x || room(size + 4096u, &x->block, t) != 0) {
            free(x);
            if (old) {
                savage_sync(1000000);
                dgl_vram_free(oldblock);
            }
            warn_once(1, "out of texture memory: a texture drawn untextured");
            return NULL;
        }
        if (old && dgl_vram_retire(oldblock) != 0) {
            savage_sync(1000000);
            dgl_vram_sync_done();
            dgl_vram_free(oldblock);
        }
    }
    x->off = (x->block + 4095u) & ~4095u;
    for (i = 0; i < n; i++) {
        const dgl_level *l = &t->level[i];
        const uint8_t *src = dgl_level_rgba(l, i);
        unsigned char *expanded = NULL;
        if (pal) {
            int k;
            if ((expanded = (unsigned char *)malloc((size_t)l->w * l->h * 4)) != NULL)
                for (k = 0; k < l->w * l->h; k++)
                    memcpy(expanded + 4 * k, dgl_palette_texel(pal, l->idx[k]), 4);
            src = expanded;
        }
        if (src)
            upload_level(x->off, tft, l0->w, l0->h, i, src, l->w, l->h);
        free(expanded);
    }
    dgl_level_rgba_done();
    savage_3d_tex_written();            /* (its address may be a freed one's: the texture cache flushed) */
    x->tft = tft;
    x->lw = lw, x->lh = lh, x->levels = n;
    x->has_alpha = alpha;
    x->has_colour = l0->ifc != DGL_IF_ALPHA;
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

static uint32_t cf_of(GLenum f) { return (uint32_t)(f - GL_NEVER) & 7u; }  /* (the chip's order is GL's) */
static uint32_t wrap_of(GLenum w) { return w == GL_REPEAT ? 0u : 1u; }     /* (GL_CLAMP as CLAMP_TO_EDGE) */

static uint32_t sfactor(GLenum f)                   /* (Mesa's SAM_ order; DST_ALPHA with no destination alpha) */
{
    switch (f) {
    case GL_ZERO: return 0;
    case GL_ONE: return 1;
    case GL_DST_COLOR: return 2;
    case GL_ONE_MINUS_DST_COLOR: return 3;
    case GL_SRC_ALPHA: return 4;
    case GL_ONE_MINUS_SRC_ALPHA: return 5;
    case GL_DST_ALPHA: return rg_savage.bpp == 32 ? 6 : 1;
    case GL_ONE_MINUS_DST_ALPHA: return rg_savage.bpp == 32 ? 7 : 0;
    default:
        warn_once(2, "GL_SRC_ALPHA_SATURATE drawn as GL_ONE (the Savage4 has none)");
        return 1;
    }
}

static uint32_t dfactor(GLenum f)                   /* (Mesa's DAM_ order) */
{
    switch (f) {
    case GL_ZERO: return 0;
    case GL_ONE: return 1;
    case GL_SRC_COLOR: return 2;
    case GL_ONE_MINUS_SRC_COLOR: return 3;
    case GL_SRC_ALPHA: return 4;
    case GL_ONE_MINUS_SRC_ALPHA: return 5;
    case GL_DST_ALPHA: return rg_savage.bpp == 32 ? 6 : 1;
    case GL_ONE_MINUS_DST_ALPHA: return rg_savage.bpp == 32 ? 7 : 0;
    default: return 0;
    }
}

static uint32_t sop(GLenum o)                       /* (Mesa's STENCIL_ order) */
{
    switch (o) {
    case GL_ZERO: return 1;
    case GL_REPLACE: return 2;
    case GL_INCR: return 3;
    case GL_DECR: return 4;
    case GL_INVERT: return 5;
    default: return 0;                  /* GL_KEEP */
    }
}

static int fogging;
static int valid_ok;
static const dgl_texture *valid_tex, *valid_tex1;
static float vx_s, vx_o, vy_s, vy_o, vz_s, vz_o;
static int shift_s, shift_t, shift_s1, shift_t1;
static int unit1_from;                  /* the GL unit hardware unit 1 draws (1; -1 none) */
static int unit0_from;                  /* the GL unit hardware unit 0 draws (0, or 1 when only unit 1 is on; -1) */
static uint32_t skip_now;

static uint32_t ub(float v)
{
    union { float f; int32_t i; } u;
    int32_t i;
    u.f = v * 255.0f + 12582912.0f;
    i = u.i - 0x4B400000;
    return (uint32_t)(i < 0 ? 0 : i > 255 ? 255 : i);
}

static uint32_t col_key[4], col_val, col_set;

static uint32_t colour_of(const dgl_cvtx *c)
{
    uint32_t k[4];
    memcpy(k, &c->r, sizeof k);
    if (col_set && k[0] == col_key[0] && k[1] == col_key[1] && k[2] == col_key[2] && k[3] == col_key[3])
        return col_val;
    memcpy(col_key, k, sizeof k);
    col_set = 1;
    return col_val = ub(c->a) << 24 | ub(c->r) << 16 | ub(c->g) << 8 | ub(c->b);
}

/* Outside, or NaN (docs/backend-interface.md, "Non-finite vertices"): a sign bit alone counted a NaN distance whose
 * sign was clear inside, and the guard band's trivial accept sent such a vertex to the card. A NaN in x, y, z or w
 * reaches d[0] (z, w), d[6] (x, w) or d[8] (y, w) unchanged, as an operand's NaN does; one made here (an infinity
 * less an infinity) is the default NaN, negative, so their partners' signs serve. ((u + 0x7FFFFF) | u: bit 31 for
 * any negative value and for a positive NaN, above 0x7F800000.) */
#define OUT_NF(u) ((((u) + 0x007FFFFFu) | (u)) >> 31)

static unsigned outcodes(const dgl_cvtx *v, unsigned *guard)
{
    union { float f; uint32_t u; } d[10];
    float gw = GUARD * v->w;
    d[0].f = v->z + v->w, d[1].f = v->w - v->z;
    d[2].f = v->x + v->w, d[3].f = v->w - v->x, d[4].f = v->y + v->w, d[5].f = v->w - v->y;
    d[6].f = v->x + gw, d[7].f = gw - v->x, d[8].f = v->y + gw, d[9].f = gw - v->y;
    *guard = OUT_NF(d[0].u) | (d[1].u >> 31) << 1 | OUT_NF(d[6].u) << 2 | (d[7].u >> 31) << 3 |
             OUT_NF(d[8].u) << 4 | (d[9].u >> 31) << 5;
    return (d[0].u >> 31) | (d[1].u >> 31) << 1 | (d[2].u >> 31) << 2 | (d[3].u >> 31) << 3 |
           (d[4].u >> 31) << 4 | (d[5].u >> 31) << 5;
}

static void cut(int *c, int x0, int y0, int x1, int y1)
{
    if (x0 > c[0]) c[0] = x0;
    if (y0 > c[1]) c[1] = y0;
    if (x1 < c[2]) c[2] = x1;
    if (y1 < c[3]) c[3] = y1;
}

static void scissor(int draw, int *c)
{
    int h = dgl_ctx.height;
    c[0] = 0, c[1] = 0, c[2] = rg_savage.width, c[3] = rg_savage.height;
    if (dgl_gl.scissor_test)
        cut(c, dgl_gl.scissor[0], h - (dgl_gl.scissor[1] + dgl_gl.scissor[3]), dgl_gl.scissor[0] + dgl_gl.scissor[2],
            h - dgl_gl.scissor[1]);
    if (draw)
        cut(c, dgl_gl.viewport[0], h - (dgl_gl.viewport[1] + dgl_gl.viewport[3]),
            dgl_gl.viewport[0] + dgl_gl.viewport[2], h - dgl_gl.viewport[1]);
    if (c[2] < c[0]) c[2] = c[0];
    if (c[3] < c[1]) c[3] = c[1];
}

/* A unit's TexCtrl filter, mipmap, bias and wrap fields for texture t in copy x (GL unit u's bias) */
static uint32_t unit_ctrl(const dgl_texture *t, const stex *x, int u)
{
    const int mip = t->min_filter != GL_NEAREST && t->min_filter != GL_LINEAR && x->levels > 1;
    const int lin = t->mag_filter == GL_LINEAR;
    int bias = LOD_OFFSET;
    if ((t->min_filter == GL_LINEAR || t->min_filter == GL_LINEAR_MIPMAP_NEAREST ||
         t->min_filter == GL_LINEAR_MIPMAP_LINEAR) != lin)
        warn_once(3, "one filter for minification and magnification: GL's magnification filter's");
    if (dgl_tex_lod_bias_on(u)) {
        float b = dgl_tex_lod_bias(u) * 32.0f;
        bias += b < -250.0f ? -250 : b > 250.0f ? 250 : (int)b;
    }
    if (bias < -256) bias = -256;
    if (bias > 255) bias = 255;
    return (lin ? 1u : 0u) | (mip ? 1u << 2 : 0u) | ((uint32_t)bias & 0x1FFu) << 3 |
           (uint32_t)(mip ? x->levels - 1 : 0) << 12 | wrap_of(t->wrap_s) << 16 | wrap_of(t->wrap_t) << 18 | TC_XPR;
}

/* What a unit's environment draws approximately (SX_EXACT: nothing), each said once (warn_once's keys from W_ENV) */
enum { SX_EXACT, SX_OTHER_TEX, SX_SIGNED_A, SX_INTERP_COLOUR, SX_INTERP_AINV, SX_SCALE0, SX_BLEND_COLOUR, SX_CONST2,
       SX_N };
enum { W_ENV = 16 };
/* (the reasons with the cold data, as the hooks are: DJGPP keeps a string in its object's .text) */
static const char sx_why_1[] MGA_COLD_DATA =
    "a combine argument from the other unit's texture: this unit's drawn";
static const char sx_why_2[] MGA_COLD_DATA =
    "GL_ADD_SIGNED_ARB on alpha drawn as GL_ADD (the alpha has no bias)";
static const char sx_why_3[] MGA_COLD_DATA =
    "GL_INTERPOLATE_ARB by a colour: by its alpha";
static const char sx_why_4[] MGA_COLD_DATA =
    "GL_INTERPOLATE_ARB's alpha by one minus an alpha: by the alpha";
static const char sx_why_5[] MGA_COLD_DATA =
    "a GL_COMBINE_ARB scale on unit 0 under unit 1: applied to the final result (the chip scales only that)";
static const char sx_why_6[] MGA_COLD_DATA =
    "GL_BLEND on unit 1, or on unit 0 with two textures: drawn as with a black environment colour";
static const char sx_why_7[] MGA_COLD_DATA =
    "two different texture environment colours (one constant for both stages): unit 0's for both";
static const char *const sx_why[SX_N] MGA_COLD_DATA = { NULL, sx_why_1, sx_why_2, sx_why_3, sx_why_4, sx_why_5,
    sx_why_6, sx_why_7 };

/* GL_COMBINE_ARB's arguments: a source as arg1 (s1) or arg2 (s2) codes, and its operand's copy-alpha and invert */
static int src1(int unit, GLenum src, int *why)
{
    switch (src) {
    case GL_TEXTURE: return S1_TEX;
    case GL_TEXTURE0_ARB: case GL_TEXTURE1_ARB:
        if ((int)(src - GL_TEXTURE0_ARB) != unit && !*why)
            *why = SX_OTHER_TEX;
        return S1_TEX;
    case GL_CONSTANT_ARB: return S1_CONST;
    case GL_PRIMARY_COLOR_ARB: return S1_DIFF;
    default: return unit ? S1_PREV : S1_DIFF;
    }
}

static int src2(int unit, GLenum src, int *why)
{
    switch (src) {
    case GL_TEXTURE: return S2_TEX;
    case GL_TEXTURE0_ARB: case GL_TEXTURE1_ARB:
        if ((int)(src - GL_TEXTURE0_ARB) != unit && !*why)
            *why = SX_OTHER_TEX;
        return S2_TEX;
    case GL_CONSTANT_ARB: return S2_CONST;
    case GL_PRIMARY_COLOR_ARB: return S2_DIFF;
    default: return unit ? S2_PREV : S2_DIFF;
    }
}

static int src_alphasel(int unit, GLenum src)       /* (an alpha as a lerp's factor: TexCtrl's alpha selects) */
{
    switch (src) {
    case GL_TEXTURE: case GL_TEXTURE0_ARB: case GL_TEXTURE1_ARB: return 0;
    case GL_CONSTANT_ARB: return 2;
    case GL_PRIMARY_COLOR_ARB: return 1;
    default: return unit ? 3 : 1;
    }
}

static int shift_of(float scale) { return scale >= 3.0f ? 2 : scale >= 1.5f ? 1 : 0; }

/* One function's words for the colour (colour 1) or alpha part: TexBlendCtrl's bits and TexCtrl's; *why what it
 * draws approximately (unchanged when exact) */
static void comb_fn(int unit, int colour, GLenum fn, const GLenum *src, const GLenum *op, uint32_t *tb, uint32_t *tc,
                    int *why)
{
    const int a1 = src1(unit, src[0], why), a2 = src2(unit, src[1], why);
    const int alpha0 = op[0] == GL_SRC_ALPHA || op[0] == GL_ONE_MINUS_SRC_ALPHA;
    const int inv0 = op[0] == GL_ONE_MINUS_SRC_COLOR || op[0] == GL_ONE_MINUS_SRC_ALPHA;
    const int alpha1 = op[1] == GL_SRC_ALPHA || op[1] == GL_ONE_MINUS_SRC_ALPHA;
    const int inv1 = op[1] == GL_ONE_MINUS_SRC_COLOR || op[1] == GL_ONE_MINUS_SRC_ALPHA;
    uint32_t b = 0, c = 0;
    /* (arg1 and arg2's sources, copy-alpha and invert: the colour's in TexBlendCtrl and TexCtrl, the alpha's too) */
    if (colour) {
        b |= TB_A1(a1) | TB_A2(a2) | (inv1 ? TB_INVA2 : 0u);
        c |= (alpha0 ? TC_A1COPY : 0u) | (alpha1 ? TC_A2COPY : 0u) | (inv0 ? TC_A1INV : 0u);
    } else {
        b |= TB_AA1(a1) | TB_AA2(a2);
        c |= (inv0 ? TC_AA1INV : 0u) | (inv1 ? TC_AA2INV : 0u);
    }
    switch (fn) {
    case GL_REPLACE:
        b |= colour ? TB_MOD2(2) : TB_AMOD2(2);
        break;
    case GL_ADD: case GL_ADD_SIGNED_ARB: case GL_SUBTRACT_ARB:
        b |= colour ? TB_MOD2(2) | TB_ADD_A2 : TB_AMOD2(2) | TB_AADD_A2;
        if (fn == GL_SUBTRACT_ARB)
            b |= colour ? TB_SUB : TB_ASUB;
        if (fn == GL_ADD_SIGNED_ARB) {
            if (colour)
                b |= TB_BIAS;
            else if (!*why)
                *why = SX_SIGNED_A;
        }
        break;
    case GL_INTERPOLATE_ARB: {
        /* a0 a2 + a1 (1 - a2) by the stage's lerp, a2 an alpha (its source's): a colour a2 can't be */
        const int sel = src_alphasel(unit, src[2]);
        if (colour && (op[2] == GL_SRC_COLOR || op[2] == GL_ONE_MINUS_SRC_COLOR) && !*why)
            *why = SX_INTERP_COLOUR;
        b |= colour ? TB_BLEND | TB_ADD_A2 : TB_ABLEND | TB_AADD_A2;
        if (op[2] == GL_ONE_MINUS_SRC_ALPHA || op[2] == GL_ONE_MINUS_SRC_COLOR) {
            if (colour)
                b |= TB_INVALPHA;       /* (the lerp's alpha inverted: SCOMB sweep 6) */
            else if (!*why)
                *why = SX_INTERP_AINV;
        }
        c |= colour ? TC_CBLENDSEL(sel) : TC_ABLENDSEL(sel);
        break;
    }
    default:                            /* GL_MODULATE */
        b |= colour ? TB_MOD2(0) : TB_AMOD2(0);
        break;
    }
    *tb |= b, *tc |= c;
}

/* The texture families GL's environments treat differently (OpenGL 1.3's table 3.24, as the Radeon's back end has
 * them): RGB and luminance (no alpha in the copy), alpha (no colour: its copy's white), intensity, the rest */
enum { FAM_RGBA, FAM_RGB, FAM_ALPHA, FAM_INTENSITY };

static int family_of(const dgl_texture *t)
{
    switch (t ? t->level[0].ifc : DGL_IF_RGBA) {
    case DGL_IF_RGB: case DGL_IF_LUMINANCE: return FAM_RGB;
    case DGL_IF_ALPHA: return FAM_ALPHA;
    case DGL_IF_INTENSITY: return FAM_INTENSITY;
    default: return FAM_RGBA;
    }
}

/* A unit's stage for GL's environment e on a texture of a family (on: textured): TexBlendCtrl and TexCtrl's combiner
 * bits; what it draws approximately (SX_EXACT: nothing). unit: the hardware unit (its "stage before": the diffuse
 * colour on unit 0). GL_BLEND is stages' (one or two stages, by what else is drawn). */
static int stage_words(int unit, int on, const dgl_texenv *e, int family, uint32_t *tb, uint32_t *tc)
{
    const int P1 = unit ? S1_PREV : S1_DIFF, P2 = unit ? S2_PREV : S2_DIFF;
    int why = SX_EXACT;
    *tc = 0;
    if (!on) {
        *tb = TB_A1(P1) | TB_MOD2(2) | TB_AA1(P1) | TB_AMOD2(2);
        return why;
    }
    switch (e->mode) {
    case GL_REPLACE:                    /* C = Ct (Cf for GL_ALPHA), A = At (Af without alpha) */
        *tb = TB_A1(family != FAM_ALPHA ? S1_TEX : P1) | TB_MOD2(2) | TB_AA1(family != FAM_RGB ? S1_TEX : P1) |
              TB_AMOD2(2);
        break;
    case GL_DECAL:                      /* C = Cf (1 - At) + Ct At, A = Af */
        *tb = TB_A1(S1_TEX) | TB_A2(P2) | TB_BLEND | TB_ADD_A2 | TB_AA1(P1) | TB_AMOD2(2);
        *tc = TC_CBLENDSEL(0);
        break;
    case GL_ADD:                        /* C = Cf + Ct (Cf for alpha), A = Af At (Af + At for intensity) */
        *tb = (family == FAM_ALPHA ? TB_A1(P1) | TB_MOD2(2) : TB_A1(S1_TEX) | TB_MOD2(2) | TB_A2(P2) | TB_ADD_A2) |
              (family == FAM_INTENSITY ? TB_AA1(S1_TEX) | TB_AMOD2(2) | TB_AA2(P2) | TB_AADD_A2
                                       : TB_AA1(S1_TEX) | TB_AA2(P2) | TB_AMOD2(0));
        break;
    case GL_COMBINE_ARB: {
        uint32_t b = 0, c = 0;
        comb_fn(unit, 1, e->combine_rgb, e->src_rgb, e->op_rgb, &b, &c, &why);
        comb_fn(unit, 0, e->combine_alpha, e->src_alpha, e->op_alpha, &b, &c, &why);
        *tb = b, *tc = c;               /* (the scales: stages', on the final result) */
        break;
    }
    default:                            /* GL_MODULATE (GL_BLEND's alpha texture: C = Cf, A = Af At, as this) */
        *tb = TB_A1(S1_TEX) | TB_A2(P2) | TB_MOD2(0) | TB_AA1(S1_TEX) | TB_AA2(P2) | TB_AMOD2(0);
        break;
    }
    return why;
}

static int uses_const(const dgl_texenv *e, int family)
{
    int i;
    if (e->mode == GL_BLEND)
        return family != FAM_ALPHA;
    if (e->mode != GL_COMBINE_ARB)
        return 0;
    for (i = 0; i < 3; i++)
        if (e->src_rgb[i] == GL_CONSTANT_ARB || e->src_alpha[i] == GL_CONSTANT_ARB)
            return 1;
    return 0;
}

/* Both hardware units' stages (on0, on1: textured; GL's unit 1 alone is unit 0's, e0 its environment) for the
 * environments: their TexBlendCtrl and TexCtrl bits, GL_BLEND on unit 0 alone by Mesa's two stages (blend_two: unit
 * 1's stage then reads unit 0's texture), the scales on the final result, the one constant colour; why0 and why1
 * what each draws approximately. validate's and the env_exact hook's. */
typedef struct { uint32_t tb0, tc0, tb1, tc1, colour; int blend_two, why0, why1; } sstages;

static void stages(int on0, int on1, const dgl_texenv *e0, const dgl_texenv *e1, int fam0, int fam1, sstages *s)
{
    const int k0 = on0 && uses_const(e0, fam0), k1 = on1 && uses_const(e1, fam1);
    const dgl_texenv *ce = k1 && !k0 ? e1 : e0;
    int cs = 0, as = 0;
    /* GL_BLEND on unit 0 alone: Mesa's two stages (unit 1's stage multiplies by unit 0's texel: mod2 3) */
    s->blend_two = on0 && !on1 && e0->mode == GL_BLEND && fam0 != FAM_ALPHA;
    s->why0 = stage_words(0, on0, e0, fam0, &s->tb0, &s->tc0);
    s->why1 = stage_words(1, on1, e1, fam1, &s->tb1, &s->tc1);
    if (on0 && e0->mode == GL_BLEND && fam0 != FAM_ALPHA) {
        if (s->blend_two) {
            /* C = Cf (1 - Ct) + Cc Ct: stage 0 Cf x (1 - Ct) (arg1 inverted), stage 1 Cc x Ct + that; A = Af At */
            s->tb0 = TB_A1(S1_TEX) | TB_A2(S2_DIFF) | TB_MOD2(0) | TB_AA1(S1_TEX) | TB_AA2(S2_DIFF) | TB_AMOD2(0);
            s->tc0 = TC_A1INV;
            s->tb1 = TB_A1(S1_CONST) | TB_MOD2(3) | TB_A2(S2_PREV) | TB_ADD_A2 | TB_AA1(S1_PREV) | TB_AMOD2(2);
            s->tc1 = 0;
        } else {
            /* (unit 1 taken: one stage, Cf (1 - Ct), exact with a black environment colour: GLQuake's) */
            s->tb0 = TB_A1(S1_TEX) | TB_A2(S2_DIFF) | TB_MOD2(0) | TB_AA1(S1_TEX) | TB_AA2(S2_DIFF) | TB_AMOD2(0);
            s->tc0 = TC_A1INV;
            if (e0->color[0] != 0 || e0->color[1] != 0 || e0->color[2] != 0)
                s->why0 = SX_BLEND_COLOUR;
        }
        if (fam0 == FAM_INTENSITY) {    /* (A = Af (1 - It) + Ac It: stage 0's alpha the lerp by the texel's) */
            s->tb0 = (s->tb0 & ~(TB_AA1(3) | TB_AA2(7) | TB_AMOD2(3))) | TB_AA1(S1_CONST) | TB_AA2(S2_DIFF) |
                     TB_ABLEND | TB_AADD_A2;
            s->tc0 |= TC_ABLENDSEL(0);
        }
    }
    if (on1 && e1->mode == GL_BLEND && fam1 != FAM_ALPHA) {
        /* Cp (1 - Ct) + Cc Ct, A = Ap At: one stage, exact with a black environment colour (GLQuake's lightmaps;
         * Mesa's "hack for GLQuake"); an intensity texture's alpha the lerp, Ap (1 - It) + Ac It */
        s->tb1 = TB_A1(S1_TEX) | TB_A2(S2_PREV) | TB_MOD2(0) |
                 (fam1 == FAM_INTENSITY ? TB_AA1(S1_CONST) | TB_AA2(S2_PREV) | TB_ABLEND | TB_AADD_A2
                                        : TB_AA1(S1_TEX) | TB_AA2(S2_PREV) | TB_AMOD2(0));
        s->tc1 = TC_A1INV | (fam1 == FAM_INTENSITY ? TC_ABLENDSEL(0) : 0u);
        if (e1->color[0] != 0 || e1->color[1] != 0 || e1->color[2] != 0)
            s->why1 = SX_BLEND_COLOUR;
    }
    if (!on1 && !s->blend_two)
        s->tb1 = SAVAGE_TBC_NOTEXMAP1;
    if (!on0 && !s->blend_two)
        s->tb0 = SAVAGE_TBC_NOTEXMAP;
    /* GL_COMBINE_ARB's scales: the last stage's on the final colour (TexBlendCtrl0) and alpha (1); unit 0's under
     * unit 1 scales the final result too (exact only where nothing after it clamps or doesn't pass it on: said) */
    if (on0 && e0->mode == GL_COMBINE_ARB)
        cs += shift_of(e0->rgb_scale), as += shift_of(e0->alpha_scale);
    if (on1 && e1->mode == GL_COMBINE_ARB)
        cs += shift_of(e1->rgb_scale), as += shift_of(e1->alpha_scale);
    if (on0 && on1 && e0->mode == GL_COMBINE_ARB && (shift_of(e0->rgb_scale) || shift_of(e0->alpha_scale)) &&
        !s->why0)
        s->why0 = SX_SCALE0;
    s->tb0 = (s->tb0 & ~TB_SHIFT(3)) | TB_SHIFT(cs > 2 ? 2 : cs);
    s->tb1 = (s->tb1 & ~TB_SHIFT(3)) | TB_SHIFT(as > 2 ? 2 : as);
    /* (one constant for both stages: unit 0's when both read one) */
    s->colour = ub(ce->color[3]) << 24 | ub(ce->color[0]) << 16 | ub(ce->color[1]) << 8 | ub(ce->color[2]);
    if (k0 && k1 && memcmp(e0->color, e1->color, sizeof e0->color) && !s->why1)
        s->why1 = SX_CONST2;
}

/* What the stages draw approximately, each thing said once (out of line and cold: validate's rare path) */
static DGL_COLD void env_warn(int why0, int why1)
{
    if (why0)
        warn_once(W_ENV + why0, sx_why[why0]);
    if (why1)
        warn_once(W_ENV + why1, sx_why[why1]);
}

/* GL_DGL_texture_env_exact (backend.h's env_exact): GL unit `unit`'s environment as validate would draw it now, on
 * the hardware unit it would take (GL's unit 1 alone: unit 0), with what the other unit's stage does to it. */
static DGL_COLD int env_exact(int unit)
{
    const dgl_texture *t0 = dgl_gl.texture_2d ? dgl_unit_texture(0) : NULL;
    const dgl_texture *t1 = dgl_gl.texture_2d1 ? dgl_unit_texture(1) : NULL;
    sstages s;
    if (unit ? !t1 : !t0) {                     /* (asked of a unit off: as if on) */
        if (unit)
            t1 = dgl_unit_texture(1);
        else
            t0 = dgl_unit_texture(0);
    }
    if (unit && !t0) {                          /* (unit 1 alone: hardware unit 0's) */
        stages(1, 0, dgl_tex_env(1), dgl_tex_env(1), family_of(t1), FAM_RGBA, &s);
        return s.why0 == SX_EXACT;
    }
    stages(1, unit || t1, dgl_tex_env(0), dgl_tex_env(1), family_of(t0), family_of(t1), &s);
    return (unit ? s.why1 : s.why0) == SX_EXACT;
}

static stex *cur_x0, *cur_x1;

static void validate(void)
{
    dgl_texture *t0 = dgl_gl.texture_2d ? dgl_unit_texture(0) : NULL;
    dgl_texture *t1 = dgl_gl.texture_2d1 ? dgl_unit_texture(1) : NULL;
    const int stencil = dgl_gl.stencil_test && rg_savage.depth_bits == 24;
    dgl_texture *h0, *h1;               /* the textures in hardware units 0 and 1 */
    const dgl_texenv *e0, *e1;
    stex *x0, *x1;
    uint32_t dlc, zb, d0, d1, desc;
    sstages st;
    int c[4], at;
    GLenum at_func;
    GLfloat at_ref;
    if (valid_ok && t0 == valid_tex && t1 == valid_tex1 && !(t0 && (t0->dirty || t0->level[0].idx)) &&
        !(t1 && (t1->dirty || t1->level[0].idx)) &&
        !(dgl_gl.dirty & (DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP)))
        return;
    vx_s = dgl_gl.viewport[2] * 0.5f, vx_o = dgl_gl.viewport[0] + dgl_gl.viewport[2] * 0.5f - 0.5f;
    vy_s = -dgl_gl.viewport[3] * 0.5f, vy_o = dgl_ctx.height - (dgl_gl.viewport[1] + dgl_gl.viewport[3] * 0.5f) - 0.5f;
    vz_s = (float)((dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    vz_o = (float)(dgl_gl.depth_near + (dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    if (dgl_ctx.draw_front)
        warn_once(9, "drawing to the front buffer: drawn to the back (shown at the next swap)");
    /* The units: GL's unit 1 alone goes to hardware unit 0 (its coordinates with it) */
    h0 = t0, h1 = t1, unit0_from = t0 ? 0 : -1, unit1_from = t1 ? 1 : -1;
    e0 = dgl_tex_env(0), e1 = dgl_tex_env(1);
    if (!t0 && t1)
        h0 = t1, h1 = NULL, e0 = e1, unit0_from = 1, unit1_from = -1;
    x0 = h0 ? prepare(h0) : NULL;
    x1 = h1 ? prepare(h1) : NULL;
    if (h0 && !x0)
        unit0_from = -1;
    if (h1 && !x1)
        unit1_from = -1;
    cur_x0 = x0, cur_x1 = x1;
    stages(x0 != NULL, x1 != NULL, e0, e1, family_of(h0), family_of(h1), &st);
    if (__builtin_expect(st.why0 | st.why1, 0))
        env_warn(st.why0, st.why1);
    {   /* the units' registers */
        uint32_t ctrl0 = SAVAGE_TEXCTRL_OFF, ctrl1 = SAVAGE_TEXCTRL_OFF;
        desc = 3u << 29;
        if (x0) {
            const int u = unit0_from;
            ctrl0 = unit_ctrl(h0, x0, u) | st.tc0;
            desc |= (uint32_t)x0->lw | (uint32_t)x0->lh << 4 | x0->tft << 8 | 1u << 25;
            SAVAGE_3D(SAVAGE_R_TEXADDR0) = x0->off | 2u;
            shift_s = h0->wrap_s == GL_REPEAT, shift_t = h0->wrap_t == GL_REPEAT;
        } else
            shift_s = shift_t = 0;
        if (x1) {
            ctrl1 = unit_ctrl(h1, x1, 1) | st.tc1;
            desc |= ((uint32_t)x1->lw | (uint32_t)x1->lh << 4 | x1->tft << 8) << 12 | 1u << 26 | 1u << 24;
            SAVAGE_3D(SAVAGE_R_TEXADDR1) = x1->off | 2u;
            shift_s1 = h1->wrap_s == GL_REPEAT, shift_t1 = h1->wrap_t == GL_REPEAT;
        } else {
            shift_s1 = shift_t1 = 0;
            if (st.blend_two) {         /* (unit 1's stage on, its unit reading unit 0's texture: Mesa's) */
                ctrl1 = (ctrl0 & 0x000FFFFFu) | TC_XPR;
                desc |= (desc & 0xFFFu) << 12 | 1u << 26 | 1u << 24;
                SAVAGE_3D(SAVAGE_R_TEXADDR1) = x0->off | 2u;
            }
        }
        SAVAGE_3D(SAVAGE_R_TEXCTRL0) = ctrl0;
        SAVAGE_3D(SAVAGE_R_TEXCTRL1) = ctrl1;
        SAVAGE_3D(SAVAGE_R_TEXBLEND0) = st.tb0;
        SAVAGE_3D(SAVAGE_R_TEXBLEND1) = st.tb1;
        SAVAGE_3D(SAVAGE_R_TEXDESCR) = desc;
        SAVAGE_3D(SAVAGE_R_TEXBLENDCOLOR) = st.colour;
    }
    /* Blending, writes, the alpha test's Z, flushes */
    dlc = SAVAGE_DLC_FLUSH_DEST | SAVAGE_DLC_FLUSH_Z;
    if (dgl_gl.blend)
        dlc |= sfactor(dgl_gl.blend_src) << 4 | dfactor(dgl_gl.blend_dst);
    else
        dlc |= 1u << 4;                 /* (ONE, ZERO) */
    if (dgl_gl.color_mask[0] || dgl_gl.color_mask[1] || dgl_gl.color_mask[2] || dgl_gl.color_mask[3]) {
        dlc |= SAVAGE_DLC_DRAW_UPDATE;
        if (!dgl_gl.color_mask[0] || !dgl_gl.color_mask[1] || !dgl_gl.color_mask[2] ||
            (!dgl_gl.color_mask[3] && rg_savage.bpp == 32))
            warn_once(0, "a partial colour mask writes every channel (the Savage4 writes all or none)");
    }
    zb = SAVAGE_ZB_W_TO_Z;
    if (dgl_gl.depth_test && rg_savage.depth_bits) {
        zb |= SAVAGE_ZB_ENABLE | cf_of(dgl_gl.depth_func);
        if (dgl_gl.depth_mask)
            dlc |= SAVAGE_DLC_Z_UPDATE;
    } else if (stencil)
        zb |= SAVAGE_ZB_ENABLE | SAVAGE_CF_ALWAYS;  /* (the stencil test needs the depth unit on: Mesa) */
    else
        zb |= SAVAGE_CF_ALWAYS;
    at = dgl_alpha_test_eff(&at_func, &at_ref);    /* (the application's test, or alpha-0 fragments' under blending) */
    if (at) {
        /* (DrawLocalCtrl bit 25, Mesa's wrZafterAlphaTst: fragments the alpha test rejects then write no depth, as GL
         * wants; but with it the stencil isn't written at all (SDEPTH's sfail cases). With stencil writes it stays
         * off, and rejected fragments write stencil and depth as passing ones do.) */
        const int swrites = stencil && (dgl_gl.stencil_writemask & 255u) &&
                            (sop(dgl_gl.stencil_fail) | sop(dgl_gl.stencil_zfail) | sop(dgl_gl.stencil_zpass));
        if (!swrites)
            dlc |= 1u << 25;
        else
            warn_once(12, "the alpha test with stencil writes: rejected fragments write the stencil and depth too");
    }
    if (stencil) {
        zb |= ((uint32_t)dgl_gl.stencil_ref & 255u) << 16;
        SAVAGE_3D(SAVAGE_R_STENCILCTRL) = cf_of(dgl_gl.stencil_func) | 1u << 3 | (dgl_gl.stencil_mask & 255u) << 4 |
                                          (dgl_gl.stencil_writemask & 255u) << 12 | sop(dgl_gl.stencil_fail) << 20 |
                                          sop(dgl_gl.stencil_zfail) << 23 | sop(dgl_gl.stencil_zpass) << 26;
    } else {
        SAVAGE_3D(SAVAGE_R_STENCILCTRL) = 7u | 0xFFu << 4 | 0xFFu << 12;
        if (dgl_gl.stencil_test)
            warn_once(5, "the stencil test needs a 32-bit context (Z24S8): not drawn at 16 bits");
    }
    SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc;
    SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = zb;
    /* Scissor (inclusive ends), the alpha test, dither */
    scissor(1, c);
    if (c[2] <= c[0] || c[3] <= c[1])
        c[2] = c[0] + 1, c[3] = c[1] + 1, SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) &= ~(SAVAGE_DLC_DRAW_UPDATE |
                                                                                  SAVAGE_DLC_Z_UPDATE);
    d0 = (uint32_t)c[0] | 1u << 11 | (uint32_t)c[1] << 12;
    d1 = (uint32_t)(c[2] - 1) | (uint32_t)(c[3] - 1) << 12 | SAVAGE_CULL_NONE;
    if (at) {
        float rf = at_ref * 255.0f + 0.5f;
        int ref = rf < 0.0f ? 0 : rf > 255.0f ? 255 : mga_ifloor(rf);
        d0 |= (uint32_t)ref << 24;
        d1 |= 1u << 31 | cf_of(at_func) << 28;
    }
    if (dgl_gl.dither && rg_savage.bpp == 16)
        d1 |= 1u << 24;
    SAVAGE_3D(SAVAGE_R_DRAWCTRL0) = d0;
    SAVAGE_3D(SAVAGE_R_DRAWCTRL1) = d1;
    fogging = dgl_gl.fog;
    SAVAGE_3D(SAVAGE_R_FOGCTRL) = fogging ? 1u << 28 | 1u << 29 | ub(dgl_gl.fog_color[0]) << 16 |
                                            ub(dgl_gl.fog_color[1]) << 8 | ub(dgl_gl.fog_color[2]) : 0u;
    skip_now = (fogging ? 0u : SAVAGE_SKIP_C1) | (x0 ? 0u : SAVAGE_SKIP_ST0) | (x1 ? 0u : SAVAGE_SKIP_ST1);
    if (st.blend_two)
        skip_now &= ~SAVAGE_SKIP_ST1;   /* (unit 1 reads unit 0's texture at unit 0's coordinates) */
    savage_3d_skip(skip_now);
    dgl_gl.dirty &= ~(DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP);
    valid_ok = 1;
    valid_tex = t0;
    valid_tex1 = t1;
}

/* ---- Drawing ---------------------------------------------------------------- */

static int tb_begin(void)
{
    if (!dgl_ctx.active || !rg_savage.active)
        return 0;
    validate();
    return 1;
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

/* (texq.c) A vertex whose units carry q (dgl_gl.tex_proj: glTexCoord4's own): the coordinates divided by it and the
 * 1/w the chip interpolates them by multiplied by it (dgl_texq_fold). By review: the Savage4 may interpolate the
 * colour and the specular's fog factor by that 1/w too (then weighted by q; w is 1 in NFSIISE's draws). */
static DGL_COLD void project_q(const dgl_cvtx *c, savage_vertex *v, float iw)
{
    dgl_cvtx d = *c;
    v->rhw = iw * dgl_texq_fold(&d);
    if (unit0_from == 1)
        v->u0 = d.s1, v->v0 = d.t1;
    else
        v->u0 = d.s, v->v0 = d.t;
    if (unit1_from == 1)
        v->u1 = d.s1, v->v1 = d.t1;
    else
        v->u1 = d.s, v->v1 = d.t;
}

static void project(const dgl_cvtx *c, savage_vertex *v, const dgl_cvtx *colour)
{
    float iw = 1.0f / c->w;
    v->x = c->x * iw * vx_s + vx_o;
    v->y = c->y * iw * vy_s + vy_o;
    v->z = c->z * iw * vz_s + vz_o;
    v->rhw = iw;
    v->argb = colour_of(colour);
    v->spec = (fogging ? ub(fog_factor(c->eye_d)) : 255u) << 24;
    if (unit0_from == 1)
        v->u0 = c->s1, v->v0 = c->t1;
    else
        v->u0 = c->s, v->v0 = c->t;
    if (unit1_from == 1)
        v->u1 = c->s1, v->v1 = c->t1;
    else
        v->u1 = c->s, v->v1 = c->t;     /* (GL_BLEND's second stage: unit 0's) */
    if (__builtin_expect(dgl_gl.tex_proj, 0))
        project_q(c, v, iw);
}

static double offset_for(const savage_vertex *p0, const savage_vertex *p1, const savage_vertex *p2)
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
    return dgl_gl.offset_factor * m + dgl_gl.offset_units / (rg_savage.depth_bits == 24 ? 16777215.0 : 65535.0);
}

/* By whole periods so that the smallest coordinate is in [0, 1) (a float's interpolation loses huge coordinates'
 * fractions: conformance t14) */
static void wrap_shift(savage_vertex *v, int n)
{
    int i;
    if (shift_s1 || shift_t1) {
        float m1 = v[0].u1, n1 = v[0].v1;
        for (i = 1; i < n; i++) {
            if (v[i].u1 < m1) m1 = v[i].u1;
            if (v[i].v1 < n1) n1 = v[i].v1;
        }
        m1 = shift_s1 && m1 > -1e9f && m1 < 1e9f ? (float)mga_ifloor(m1) : 0;
        n1 = shift_t1 && n1 > -1e9f && n1 < 1e9f ? (float)mga_ifloor(n1) : 0;
        for (i = 0; i < n; i++)
            v[i].u1 -= m1, v[i].v1 -= n1;
    }
    if (shift_s || shift_t) {
        float ms = v[0].u0, mt = v[0].v0;
        for (i = 1; i < n; i++) {
            if (v[i].u0 < ms) ms = v[i].u0;
            if (v[i].v0 < mt) mt = v[i].v0;
        }
        ms = shift_s && ms > -1e9f && ms < 1e9f ? (float)mga_ifloor(ms) : 0;
        mt = shift_t && mt > -1e9f && mt < 1e9f ? (float)mga_ifloor(mt) : 0;
        for (i = 0; i < n; i++)
            v[i].u0 -= ms, v[i].v0 -= mt;
    }
}

/* A polygon already projected: area, cull, offset, wrap, then sent as a fan */
static void send_poly(savage_vertex *v, int n)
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
    if (shift_s || shift_t || shift_s1 || shift_t1)
        wrap_shift(v, n);
    PROF_SWITCH(PROF_D_SETUP);
    savage_prim(SAVAGE_PRIM_FAN, v, n);
    tris += (unsigned)(n - 2);
}

static void draw_triangle(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov)
{
    PROF_SCOPE(PROF_D_PROJ);
    dgl_cvtx in[3], out[9];
    savage_vertex v[9];
    int n, i, flat = dgl_gl.shade_model == GL_FLAT;
    unsigned ga, gb, gc;
    dgl_prims.tris_in++;
    if (outcodes(a, &ga) & outcodes(b, &gb) & outcodes(c, &gc)) {
        dgl_prims.clipped++;
        return;
    }
    if (!(ga | gb | gc)) {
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

static void mid(dgl_cvtx *o, const dgl_cvtx *a, const dgl_cvtx *b)
{
#define M(f) o->f = (a->f + b->f) * 0.5f
    M(x); M(y); M(z); M(w); M(r); M(g); M(b); M(a); M(s); M(t); M(s1); M(t1); M(eye_d);
    if (dgl_gl.tex_proj) {                      /* (texq.c: units with q, project_q's) */
        M(tr); M(tr1); M(q); M(q1);
    }
#undef M
}

/* Fog: a factor per vertex; a triangle whose factor changes by more than a tenth is split in four in clip space (up
 * to three times), so the factor follows the fog's curve as GL's per-pixel fog does (the TNT2's, conformance t10) */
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
    if (hi - lo <= 0.1f) {
        draw_triangle(a, b, c, prov);
        return;
    }
    mid(&ab, a, b), mid(&bc, b, c), mid(&ca, c, a);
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
    savage_vertex w[DGL_POLY_MAX];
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
    if (fogging || n > DGL_POLY_MAX || oc) {
        if (oc && dgl_nf_cvtx(v, n, DGL_NF_POLY))
            return;                     /* (a vertex not finite: the whole polygon dropped, not only its triangles) */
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

static void quad_of(savage_vertex *q)
{
    savage_prim(SAVAGE_PRIM_FAN, q, 4);
}

static void tb_line(const dgl_cvtx *a, const dgl_cvtx *b)
{
    dgl_cvtx in[3], out[9];
    savage_vertex p[2], q[4];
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
    if (shift_s || shift_t || shift_s1 || shift_t1)
        wrap_shift(q, 4);
    quad_of(q);
    lines_++;
}

static void tb_point(const dgl_cvtx *a)
{
    savage_vertex p, q[4];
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
    if (shift_s || shift_t || shift_s1 || shift_t1)
        wrap_shift(q, 4);
    quad_of(q);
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
    const char *g = getenv("DGL_SAVAGE_GUARD");
    guard_ndc = g && atof(g) >= 1.0 ? (float)atof(g) : 4.0f;
    valid_ok = 0;
    col_set = 0;
    savage_3d_init(rg_savage.back_off, rg_savage.width, rg_savage.height, rg_savage.bpp, rg_savage.z_off,
                   rg_savage.depth_bits);
    dgl_sink.begin = tb_begin;
    dgl_sink.triangle = tb_triangle;
    dgl_sink.fast = tb_fast;
    dgl_sink.polygon = tb_polygon;
    dgl_sink.line = tb_line;
    dgl_sink.point = tb_point;
    dgl_sink.end = tb_end;
}

/* Clears by the 2D engine on the tiled back and depth buffers, in the scissor */
static void clear(GLbitfield mask)
{
    int c[4];
    if (!dgl_ctx.active || !rg_savage.active)
        return;
    scissor(0, c);
    savage_3d_wait_engines();           /* (the 3D drawing before the fills, the fills before the 3D after) */
    if (mask & GL_COLOR_BUFFER_BIT) {
        const GLfloat *k = dgl_gl.clear_color;
        uint32_t v = rg_savage.bpp == 32
                   ? ub(k[3]) << 24 | ub(k[0]) << 16 | ub(k[1]) << 8 | ub(k[2])
                   : (ub(k[0]) >> 3) << 11 | (ub(k[1]) >> 2) << 5 | (ub(k[2]) >> 3);
        if (!dgl_gl.color_mask[0] || !dgl_gl.color_mask[1] || !dgl_gl.color_mask[2])
            warn_once(0, "a partial colour mask writes every channel (the Savage4 writes all or none)");
        savage_set_target_tiled(rg_savage.back_off, rg_savage.tile_pitch_bytes, rg_savage.bpp, 1);
        savage_set_clip(c[0], c[1], c[2], c[3]);
        savage_fill(c[0], c[1], c[2] - c[0], c[3] - c[1], v);
    }
    if (rg_savage.depth_bits && (((mask & GL_DEPTH_BUFFER_BIT) && dgl_gl.depth_mask) || (mask & GL_STENCIL_BUFFER_BIT))) {
        double d = dgl_gl.clear_depth < 0 ? 0 : dgl_gl.clear_depth > 1 ? 1 : dgl_gl.clear_depth;
        uint32_t v = rg_savage.depth_bits == 24
                   ? ((unsigned)dgl_gl.clear_stencil & 255u) << 24 | (uint32_t)(d * 16777215.0 + 0.5)
                   : (uint32_t)(d * 65535.0 + 0.5);
        savage_set_target_tiled(rg_savage.z_off, rg_savage.tile_pitch_bytes, rg_savage.bpp, 1);
        if (rg_savage.depth_bits == 24) {   /* (by plane: the depth's 23-0, the stencil's 31-24 under its write mask) */
            uint32_t planes = (mask & GL_DEPTH_BUFFER_BIT) && dgl_gl.depth_mask ? 0x00FFFFFFu : 0;
            if (mask & GL_STENCIL_BUFFER_BIT)
                planes |= (dgl_gl.stencil_writemask & 255u) << 24;
            savage_set_planemask(planes);
            if (planes) {
                savage_set_clip(c[0], c[1], c[2], c[3]);
                savage_fill(c[0], c[1], c[2] - c[0], c[3] - c[1], v);
            }
            savage_set_planemask(0xFFFFFFFFu);
        } else {
            savage_set_clip(c[0], c[1], c[2], c[3]);
            savage_fill(c[0], c[1], c[2] - c[0], c[3] - c[1], v);
        }
    }
    savage_3d_wait_engines();
}

static void caps(dgl_caps *c)
{
    memset(c, 0, sizeof *c);
    c->renderer = "S3 Savage4";
    c->texture_units = 2;
    c->sub_narrow = 0;
    c->max_texture_size = 2048;
    c->max_lod_bias = 4.0f;                     /* (dBias: 8 levels either way, less the offset) */
    c->fog_coord = 1;                           /* (GL_EXT_fog_coord: a factor a vertex from eye_d) */
    c->q_rhw = 1;                               /* (texq.c: q in the 1/w the textures are interpolated by, project_q) */
}

static void synced(void) { dgl_vram_sync_done(); }

static int tex_sub(dgl_texture *t, int level, int x, int y, int w, int h)
{
    (void)t, (void)level, (void)x, (void)y, (void)w, (void)h;
    return 0;                                   /* (made again whole at its next use: S4-7 may write in place) */
}

static void tex_free(dgl_texture *t) { tex_drop(t); }

static int tex_info(const dgl_texture *t, int rgba[4])
{
    const stex *x = (const stex *)t->be;
    if (!x)
        return 0;
    if (x->tft == SAVAGE_TFT_RGB565) rgba[0] = 5, rgba[1] = 6, rgba[2] = 5, rgba[3] = 0;
    else if (x->tft == SAVAGE_TFT_ARGB1555) rgba[0] = rgba[1] = rgba[2] = 5, rgba[3] = 1;
    else if (x->tft == SAVAGE_TFT_ARGB4444) rgba[0] = rgba[1] = rgba[2] = rgba[3] = 4;
    else rgba[0] = rgba[1] = rgba[2] = rgba[3] = 8;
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
    s->tris_offloaded = tris;
    s->mem_used = dgl_vram_used();
}

const dgl_backend dgl_savage_backend = {
    .name = "savage",
    .env_exact = env_exact,
    .dev = &rg_savage_device,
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
    .stats = stats,
};
