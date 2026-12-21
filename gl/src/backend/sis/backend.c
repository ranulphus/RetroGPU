/* backend.c - DOS-GL's drawing back end on the SiS 6326 (backend.h; RetroGPU's docs/sis.md, the SiS 6326 and
 * Permedia 2 plan's SI4): GL's drawing on the SiS 6326 device (hal/src/rg/sis.c) through the SiS layer's 3D
 * engine (hal/src/sis/tri.c: float vertices into the chip's three slots, the engine's FIFO polled).
 *
 * The chip sets triangles up from window-space vertices, so this is the Savage4 back end's shape
 * (gl/src/backend/savage/backend.c): clip-space vertices clipped (the shared clipper, a guard band), projected,
 * culled and offset here, then sent with their colours, 1/w, one unit's coordinates and a fog factor. What SI2
 * measured on the P3 decides the rest, most of it inside the layer:
 *   - the chip samples at whole-pixel centres: the layer moves vertices half a pixel (sis_3d_xy_bias), so GL's
 *     window coordinates go as they are;
 *   - each span starts at the long edge without its sub-pixel step: the layer centres colour, fog and texture
 *     coordinates (sis_3d_span_fix);
 *   - Z is z x 32768 in a 16-bit word: 15 bits, told as 15 (the device's depth_bits); 1.0 is held under 1;
 *   - one texture unit, every GL 1.1 filter (the layer sends the chip's codes, 3 and 4 swapped), its own level of
 *     detail (the larger of |du/dx| and |dv/dx|, log2 by exponent and mantissa: close to GL's, listed);
 *   - environments: REPLACE, MODULATE and DECAL natively; BLEND of luminance (and luminance-alpha) textures by the
 *     chip's (1 - L) Cpix + L Cr with the environment colour as Cr; BLEND of colour textures and GL_ADD drawn as
 *     MODULATE (said once);
 *   - every GL 1.1 blend; destination alpha read as GL's 1 (no alpha buffer: the layer's remap);
 *   - the alpha test, depth's eight functions, fog by a factor per vertex (Direct3D's: 255 none), triangles split
 *     where it changes fast (the TNT2's fog_split);
 *   - no stencil buffer (0 bits: the stencil test passes, as GL has it without one);
 *   - no per-channel colour mask: all channels or none (the raster operation NOP keeps the colour, depth still
 *     written); a partial mask writes every channel (said once);
 *   - perspective-correct texture coordinates always, each triangle's 1/w scaled so the largest is 1 (the chip's
 *     W at most 1, as Utah-GLX keeps it; the divide is unchanged by the scale).
 * Lines and points are drawn as quads. Clears are the 2D engine's fills (DGL_SIS6326_CLEAR=3d: the 3D engine's
 * rectangle). A stopped engine is brought back mid-run by the layer's recovery steps, or the program ends with the
 * reason. Textures live in the device's heap (the upper 4 MB, and the low 4 MB's rest beside it), written by the CPU,
 * evicted oldest first; a sub-image goes in place where the copy is one level in a fixed format (tex_sub). */
#include "../backend.h"
#include "../../dgl/dgl.h"
#include "../../gl/gl_draw.h"
#include "../mga/vram.h"
#include "rg/sis_dev.h"
#include "sis/sis6326.h"
#include "sis/regs_sis6326.h"
#include "mga/prof.h"
#include "mga/sys.h"
#include "mga/fp.h"
#include "mga/x87math.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GUARD 4.0f                      /* NDC units either side: the clipper's planes beyond the viewport */
#define MAX_LOG2 9                      /* 512 x 512 */

/* A texture's copy in VRAM. */
typedef struct {
    uint32_t block, off;                /* the heap's block and the base level (4 KB aligned) */
    int      fmt;                       /* SIS_TEX_* */
    int      lw, lh, levels;            /* levels: the copy's (1 when drawn without mipmaps) */
    int      ifc;                       /* GL's base format (DGL_IF_*) */
    unsigned stamp;
    unsigned palgen;
    const dgl_palette *pal;
} xtex;

static unsigned stamp;
static uint32_t tris, lines_, points_;
static int warned[16];

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        DGL_WARN("DGL-WARN sis6326: %s", what);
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

/* Plain RGB at eight bits a component only when asked for by size (the screen is 16 bits at most); else RGB565 */
static int at_8bits(GLint f)
{
    switch (f) {
    case GL_RGB8: case GL_RGB10: case GL_RGB12: case GL_RGB16:
        return 1;
    default:
        return 0;
    }
}

static int tex_store(int ifc, GLint ifmt)
{
    (void)ifc;
    return at_8bits(ifmt) ? DGL_ST_RGB8 : DGL_ST_RGB565R;   /* (q5/q6's rounding, as here) */
}

/* The chip's format for a level of GL's base format: luminance as L8, luminance-alpha as AL88 (BLEND of them is
 * the chip's own mode), RGB as RGB565 (ARGB8888 when sized at 8 bits), RGBA by its size, the rest (alpha,
 * intensity) as their RGBA8 copies */
static int chip_format(const dgl_level *l)
{
    switch (l->ifc) {
    case DGL_IF_RGB5_A1:
        return SIS_TEX_ARGB1555;
    case DGL_IF_RGB:
        return at_8bits(l->ifmt) ? SIS_TEX_ARGB8888 : SIS_TEX_RGB565;
    case DGL_IF_LUMINANCE:
        return SIS_TEX_L8;
    case DGL_IF_LUMINANCE_ALPHA:
        return SIS_TEX_AL88;
    case DGL_IF_RGBA:
        return l->ifmt == GL_RGBA4 || l->ifmt == GL_RGBA2 ? SIS_TEX_ARGB4444 : SIS_TEX_ARGB8888;
    default:
        return SIS_TEX_ARGB8888;
    }
}

static void tex_drop(dgl_texture *t)
{
    xtex *x = (xtex *)t->be;
    if (x) {
        if (dgl_vram_retire(x->block) != 0) {   /* (drawing queued may still read it: free after the next sync) */
            (void)sis_3d_sync(1000000);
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
            (void)sis_3d_sync(1000000);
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

/* n texels, RGBA8, into the chip's format at out */
static void convert(int fmt, const uint8_t *s, int n, uint8_t *out)
{
    int i;
    q_tables();
    switch (fmt) {
    case SIS_TEX_ARGB8888: {
        uint32_t *d = (uint32_t *)out;
        for (i = 0; i < n; i++, s += 4)
            d[i] = (uint32_t)s[3] << 24 | (uint32_t)s[0] << 16 | (uint32_t)s[1] << 8 | s[2];
        break;
    }
    case SIS_TEX_L8:
        for (i = 0; i < n; i++, s += 4)
            out[i] = s[0];
        break;
    case SIS_TEX_AL88: {                /* (the alpha in the high byte: SISTRI's tf-al88) */
        uint16_t *d = (uint16_t *)out;
        for (i = 0; i < n; i++, s += 4)
            d[i] = (uint16_t)(s[3] << 8 | s[0]);
        break;
    }
    case SIS_TEX_RGB565: {
        uint16_t *d = (uint16_t *)out;
        for (i = 0; i < n; i++, s += 4)
            d[i] = (uint16_t)(q5[s[0]] << 11 | q6[s[1]] << 5 | q5[s[2]]);
        break;
    }
    case SIS_TEX_ARGB1555: {
        uint16_t *d = (uint16_t *)out;
        for (i = 0; i < n; i++, s += 4)
            d[i] = (uint16_t)((s[3] >> 7) << 15 | q5[s[0]] << 10 | q5[s[1]] << 5 | q5[s[2]]);
        break;
    }
    default: {                          /* ARGB4444 */
        uint16_t *d = (uint16_t *)out;
        for (i = 0; i < n; i++, s += 4)
            d[i] = (uint16_t)(q4[s[3]] << 12 | q4[s[0]] << 8 | q4[s[1]] << 4 | q4[s[2]]);
        break;
    }
    }
}

/* One level, RGBA8 rows, converted to the chip's format and written (tex.c: rows at their pitch, through the 8 MB
 * window when the heap is above 4 MB) */
static void upload_level(const sis_texture *st, int level, const uint8_t *s, int w, int h)
{
    static uint8_t *tmp;
    static size_t tmp_bytes;
    const int tb = sis_tex_texel_bytes(st->fmt);
    const size_t bytes = (size_t)w * h * (size_t)tb;
    if (bytes > tmp_bytes) {
        uint8_t *t = (uint8_t *)malloc(bytes);
        if (!t)
            return;
        free(tmp);
        tmp = t, tmp_bytes = bytes;
    }
    convert(st->fmt, s, w * h, tmp);
    (void)sis_tex_load(st, level, tmp);
}

/* The texture's copy, made or made again when its levels changed. NULL: draw untextured. */
static xtex *prepare(dgl_texture *t)
{
    PROF_SCOPE(PROF_D_TEX);
    xtex *x = (xtex *)t->be;
    const dgl_level *l0 = &t->level[0];
    const dgl_palette *pal = l0->idx ? dgl_palette_for(t) : NULL;
    sis_texture st;
    uint32_t size;
    int fmt, n, i, lw, lh;
    if (x && !t->dirty && (!pal || (x->pal == pal && x->palgen == pal->gen))) {
        x->stamp = ++stamp;
        return x;
    }
    if (!DGL_LEVEL_DEFINED(l0))
        return NULL;
    lw = log2_of(l0->w), lh = log2_of(l0->h);
    if ((1 << lw) != l0->w || (1 << lh) != l0->h || lw > MAX_LOG2 || lh > MAX_LOG2)
        return NULL;
    fmt = pal ? SIS_TEX_ARGB8888 : chip_format(l0);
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
    if (n > 1 && n < (lw > lh ? lw : lh) + 1) {
        /* (the chip takes every level down to 1 x 1: a chain cut short by GL_TEXTURE_MAX_LEVEL is drawn from its
         * base alone) */
        warn_once(1, "a mipmap chain short of 1x1 drawn from its base level alone");
        n = 1;
    }
    if (!pal && rg_sis6326.bpp != 8 && l0->ifc == DGL_IF_RGBA && (l0->ifmt == 4 || l0->ifmt == GL_RGBA)) {
        /* An unsized RGBA texture on a 16-bit screen in a 16-bit format by its texels' alpha (the Matrox and Savage4
         * back ends' rule: GL leaves an unsized format's precision to the implementation): RGB565 opaque,
         * ARGB1555 cut-out, ARGB4444 any other. A sized GL_RGBA8 keeps ARGB8888. */
        int cls = DGL_ALPHA_OPAQUE;
        for (i = 0; i < n && cls != DGL_ALPHA_GRADIENT; i++) {
            const dgl_level *l = &t->level[i];
            const uint8_t *src = dgl_level_rgba(l, i);
            const int c = src ? dgl_alpha_class(src, (long)l->w * l->h) : DGL_ALPHA_GRADIENT;
            if (c > cls)
                cls = c;
        }
        fmt = cls == DGL_ALPHA_OPAQUE ? SIS_TEX_RGB565 : cls == DGL_ALPHA_BINARY ? SIS_TEX_ARGB1555 : SIS_TEX_ARGB4444;
    }
    memset(&st, 0, sizeof st);
    st.fmt = fmt, st.lw = lw, st.lh = lh, st.levels = n;
    size = sis_tex_bytes(&st);
    {
        xtex *old = (xtex *)t->be;
        uint32_t oldblock = old ? old->block : 0;
        t->be = NULL;
        free(old);
        x = (xtex *)calloc(1, sizeof *x);
        if (!x || room(size + 4096u, &x->block, t) != 0) {
            free(x);
            if (old) {
                (void)sis_3d_sync(1000000);
                dgl_vram_free(oldblock);
            }
            warn_once(2, "out of texture memory: a texture drawn untextured");
            return NULL;
        }
        if (old && dgl_vram_retire(oldblock) != 0) {
            (void)sis_3d_sync(1000000);
            dgl_vram_sync_done();
            dgl_vram_free(oldblock);
        }
    }
    x->off = (x->block + 4095u) & ~4095u;
    st.base = x->off;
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
            upload_level(&st, i, src, l->w, l->h);   /* (sis_tex_load waits for the engine, then clears the cache) */
        free(expanded);
    }
    dgl_level_rgba_done();
    x->fmt = fmt;
    x->lw = lw, x->lh = lh, x->levels = n;
    x->ifc = pal ? DGL_IF_RGBA : l0->ifc;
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

static int cf_of(GLenum f) { return (int)((f - GL_NEVER) & 7u); }     /* (the chip's order is GL's) */

static int sfactor(GLenum f)
{
    switch (f) {
    case GL_ZERO: return SIS_BF_ZERO;
    case GL_ONE: return SIS_BF_ONE;
    case GL_DST_COLOR: return SIS_BF_DST_COLOR;
    case GL_ONE_MINUS_DST_COLOR: return SIS_BF_INV_DST_COLOR;
    case GL_SRC_ALPHA: return SIS_BF_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return SIS_BF_INV_SRC_ALPHA;
    case GL_DST_ALPHA: return SIS_BF_DST_ALPHA;                 /* (the layer: GL's 1 without an alpha buffer) */
    case GL_ONE_MINUS_DST_ALPHA: return SIS_BF_INV_DST_ALPHA;
    case GL_SRC_ALPHA_SATURATE: return SIS_BF_SRC_ALPHA_SAT;
    default: return SIS_BF_ONE;
    }
}

static int dfactor(GLenum f)
{
    switch (f) {
    case GL_ZERO: return SIS_BF_ZERO;
    case GL_ONE: return SIS_BF_ONE;
    case GL_SRC_COLOR: return SIS_BF_SRC_COLOR;
    case GL_ONE_MINUS_SRC_COLOR: return SIS_BF_INV_SRC_COLOR;
    case GL_SRC_ALPHA: return SIS_BF_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return SIS_BF_INV_SRC_ALPHA;
    case GL_DST_ALPHA: return SIS_BF_DST_ALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return SIS_BF_INV_DST_ALPHA;
    default: return SIS_BF_ZERO;
    }
}

static int fogging, skip_all;
static int valid_ok;
static const dgl_texture *valid_tex;
static float vx_s, vx_o, vy_s, vy_o, vz_s, vz_o;
static int shift_s, shift_t;
static uint32_t col_key[4], col_val, col_set;

static uint32_t ub(float v)
{
    union { float f; int32_t i; } u;
    int32_t i;
    u.f = v * 255.0f + 12582912.0f;
    i = u.i - 0x4B400000;
    return (uint32_t)(i < 0 ? 0 : i > 255 ? 255 : i);
}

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

/* Outside, or NaN (the Savage4 back end's, docs/backend-interface.md "Non-finite vertices") */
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
    c[0] = 0, c[1] = 0, c[2] = rg_sis6326.width, c[3] = rg_sis6326.height;
    if (dgl_gl.scissor_test)
        cut(c, dgl_gl.scissor[0], h - (dgl_gl.scissor[1] + dgl_gl.scissor[3]), dgl_gl.scissor[0] + dgl_gl.scissor[2],
            h - dgl_gl.scissor[1]);
    if (draw)
        cut(c, dgl_gl.viewport[0], h - (dgl_gl.viewport[1] + dgl_gl.viewport[3]),
            dgl_gl.viewport[0] + dgl_gl.viewport[2], h - dgl_gl.viewport[1]);
    if (c[2] < c[0]) c[2] = c[0];
    if (c[3] < c[1]) c[3] = c[1];
}

/* GL's minification filter as the copy draws it (no mipmaps when the copy has one level) */
static int min_of(GLenum f, int levels)
{
    switch (f) {
    case GL_NEAREST_MIPMAP_NEAREST: return levels > 1 ? SIS_MIN_NEAREST_MIP_NEAREST : SIS_MIN_NEAREST;
    case GL_LINEAR_MIPMAP_NEAREST: return levels > 1 ? SIS_MIN_LINEAR_MIP_NEAREST : SIS_MIN_LINEAR;
    case GL_NEAREST_MIPMAP_LINEAR: return levels > 1 ? SIS_MIN_NEAREST_MIP_LINEAR : SIS_MIN_NEAREST;
    case GL_LINEAR_MIPMAP_LINEAR: return levels > 1 ? SIS_MIN_LINEAR_MIP_LINEAR : SIS_MIN_LINEAR;
    case GL_LINEAR: return SIS_MIN_LINEAR;
    default: return SIS_MIN_NEAREST;
    }
}

static int wrap_of(GLenum w) { return w == GL_REPEAT ? SIS_WRAP_REPEAT : SIS_WRAP_CLAMP; }  /* (GL_CLAMP as EDGE) */

/* GL's environment on the copy's format (its base format ifc, the chip's fmt): the chip's mode (and the texture
 * colour it uses); *why the warning key of what it draws approximately (0: exact). validate's and the env_exact
 * hook's. */
static int env_of(const dgl_texenv *e, int ifc, int fmt, uint32_t *cr, int *why)
{
    const int lum = fmt == SIS_TEX_L8 || fmt == SIS_TEX_AL88;
    *cr = 0xFFFFFFu;
    *why = 0;
    switch (e->mode) {
    case GL_REPLACE:
        /* (C = Ct, A = At, the pixel's alpha for formats without: TTXBLAMD 0; a GL_ALPHA texture keeps Cf) */
        return ifc == DGL_IF_ALPHA ? SIS_ENV_RAW(1, 0) : SIS_ENV_REPLACE;
    case GL_DECAL:
        return SIS_ENV_DECAL;
    case GL_BLEND:
        if (lum) {                      /* C = Cf (1 - L) + Cc L; A = Af (luminance), Af At (luminance-alpha) */
            *cr = ub(e->color[0]) << 16 | ub(e->color[1]) << 8 | ub(e->color[2]);
            return SIS_ENV_RAW(4, fmt == SIS_TEX_AL88 ? 2 : 0);
        }
        if (ifc != DGL_IF_ALPHA)        /* (GL_ALPHA's BLEND is MODULATE's: C = Cf, A = Af At) */
            *why = 3;
        return SIS_ENV_MODULATE;
    case GL_MODULATE:
        return SIS_ENV_MODULATE;
    default:
        *why = 4;
        return SIS_ENV_MODULATE;
    }
}

static const char *const env_why[5] = {
    NULL, NULL, NULL, "GL_BLEND of a colour texture drawn as GL_MODULATE (the chip blends only luminance)",
    "GL_ADD (or GL_COMBINE) drawn as GL_MODULATE (the SiS 6326 has neither)",
};

/* GL_DGL_texture_env_exact (backend.h's env_exact): the one unit's environment on the bound texture's copy as it
 * would be made (chip_format), env_of's decision */
static DGL_COLD_ONCE int env_exact(int unit)
{
    const dgl_texture *t = dgl_unit_texture(unit);
    const dgl_level rgba = { 0 };
    const dgl_level *l = t ? &t->level[0] : &rgba;       /* (none: as RGBA, DGL_IF_RGBA) */
    uint32_t cr;
    int why;
    (void)env_of(dgl_tex_env(unit), l->ifc, chip_format(l), &cr, &why);
    return !why;
}

static void validate(void)
{
    dgl_texture *t0 = dgl_gl.texture_2d ? dgl_unit_texture(0) : NULL;
    xtex *x0;
    int c[4], at, zfunc;
    GLenum at_func;
    GLfloat at_ref;
    if (valid_ok && t0 == valid_tex && !(t0 && (t0->dirty || t0->level[0].idx)) &&
        !(dgl_gl.dirty & (DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP)))
        return;
    /* GL's window coordinates as they are: the layer moves them half a pixel (the chip's whole-pixel centres) */
    vx_s = dgl_gl.viewport[2] * 0.5f, vx_o = dgl_gl.viewport[0] + dgl_gl.viewport[2] * 0.5f;
    vy_s = -dgl_gl.viewport[3] * 0.5f, vy_o = dgl_ctx.height - (dgl_gl.viewport[1] + dgl_gl.viewport[3] * 0.5f);
    vz_s = (float)((dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    vz_o = (float)(dgl_gl.depth_near + (dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    /* The target: the buffer GL draws into (the shown one too: glDrawBuffer(GL_FRONT)), the depth buffer */
    sis_3d_target(rg_sis6326_color_off(dgl_ctx.draw_front), rg_sis6326.pitch_bytes, rg_sis6326.bpp,
                  rg_sis6326.width, rg_sis6326.height);
    if (rg_sis6326.depth_bits)
        sis_3d_zbuf(rg_sis6326.z_off, rg_sis6326.pitch_bytes);
    scissor(1, c);
    skip_all = c[2] <= c[0] || c[3] <= c[1];
    sis_3d_clip(c[0], c[1], c[2], c[3]);
    /* The texture */
    x0 = t0 ? prepare(t0) : NULL;
    if (x0) {
        sis_texture tx;
        uint32_t cr;
        memset(&tx, 0, sizeof tx);
        tx.base = x0->off, tx.fmt = x0->fmt, tx.lw = x0->lw, tx.lh = x0->lh, tx.levels = x0->levels;
        tx.mag_linear = t0->mag_filter == GL_LINEAR;
        tx.min_filter = min_of(t0->min_filter, x0->levels);
        tx.wrap_u = wrap_of(t0->wrap_s), tx.wrap_v = wrap_of(t0->wrap_t);
        int why;
        tx.env = env_of(dgl_tex_env(0), x0->ifc, x0->fmt, &cr, &why);
        if (why)
            warn_once(why, env_why[why]);
        tx.persp = 1;
        sis_3d_tex_colour(cr);
        sis_3d_texture(&tx);
        shift_s = t0->wrap_s == GL_REPEAT, shift_t = t0->wrap_t == GL_REPEAT;
    } else {
        sis_3d_texture(NULL);
        shift_s = shift_t = 0;
    }
    /* Blending, writes, depth, the alpha test, dither, fog */
    sis_3d_blend(dgl_gl.blend, dgl_gl.blend ? sfactor(dgl_gl.blend_src) : SIS_BF_ONE,
                 dgl_gl.blend ? dfactor(dgl_gl.blend_dst) : SIS_BF_ZERO);
    if (dgl_gl.color_mask[0] && dgl_gl.color_mask[1] && dgl_gl.color_mask[2])
        sis_3d_rop(SIS_ROP_COPY);
    else if (!dgl_gl.color_mask[0] && !dgl_gl.color_mask[1] && !dgl_gl.color_mask[2])
        sis_3d_rop(SIS_ROP_NOP);        /* (no colour written; depth as asked) */
    else {
        sis_3d_rop(SIS_ROP_COPY);
        warn_once(0, "a partial colour mask writes every channel (the SiS 6326 writes all or none)");
    }
    zfunc = cf_of(dgl_gl.depth_func);
    if (dgl_gl.depth_test && rg_sis6326.depth_bits)
        sis_3d_depth(1, zfunc, dgl_gl.depth_mask);
    else
        sis_3d_depth(0, SIS_Z_ALWAYS, 0);
    at = dgl_alpha_test_eff(&at_func, &at_ref);    /* (the application's test, or alpha-0 fragments' under blending) */
    if (at) {
        float rf = at_ref * 255.0f + 0.5f;
        sis_3d_alpha_test(1, cf_of(at_func), rf < 0.0f ? 0 : rf > 255.0f ? 255 : mga_ifloor(rf));
    } else
        sis_3d_alpha_test(0, SIS_Z_ALWAYS, 0);
    sis_3d_dither(dgl_gl.dither && rg_sis6326.bpp != 8);
    fogging = dgl_gl.fog;
    sis_3d_fog(fogging, ub(dgl_gl.fog_color[0]) << 16 | ub(dgl_gl.fog_color[1]) << 8 | ub(dgl_gl.fog_color[2]));
    dgl_gl.dirty &= ~(DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP);
    valid_ok = 1;
    valid_tex = t0;
}

/* ---- A stopped engine ------------------------------------------------------- */

/* The engine stopped (a wait ran out: sis_dead). recover.c's steps, mid-run (the P3: a stuck 8284 D31 came back by
 * the fourth, at once), said each time, the state sent again; none works: the program ends here with the reason,
 * as the R300 back end ends on a stuck engine, rather than run on drawing nothing (GLBENCH on b35c811 ran a whole
 * benchmark so). */
static unsigned recoveries;

static void engine_check(void)
{
    sis_engine_state s;
    const char *why;
    int n;
    if (!sis_dead)
        return;
    why = sis_dead_why;
    sis_engine_read(&s);
    n = sis_recover(NULL);
    if (n > 0) {
        recoveries++;
        DGL_WARN("DGL-WARN sis6326: the engine stopped (%s; 82AA %04x, 8284 %08lx) and came back by %s (%u so far)",
                 why, (unsigned)s.cmd, (unsigned long)s.dst, sis_recover_steps[n], recoveries);
        valid_ok = 0;                   /* (every register sent again) */
        return;
    }
    DGL_ERR("DGL-ERR sis6326: the engine stopped (%s; 82AA %04x, 8280 %08lx, 8284 %08lx, TSTATUS %08lx) and none of the "
            "recovery steps brought it back; the program ends here. SISRESET.EXE may clear it, else switch the PC off "
            "and on.", why, (unsigned)s.cmd, (unsigned long)s.src, (unsigned long)s.dst, (unsigned long)s.tstatus);
    exit(3);
}

/* ---- Drawing ---------------------------------------------------------------- */

static int tb_begin(void)
{
    if (!dgl_ctx.active || !rg_sis6326.active)
        return 0;
    engine_check();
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

/* (texq.c, main's ab51a70) A vertex whose unit carries q (dgl_gl.tex_proj: glTexCoord4's own): its coordinates
 * divided by it and the 1/w the chip interpolates the texture by multiplied by it (dgl_texq_fold), as the Savage4's
 * and the TNT2's do. With perspective on (always here) the chip steps u w, v w and w alone and takes the colour and
 * the fog linear on the screen (hal/src/sis/tri.c), so nothing else moves; send_poly's scale of the 1/w to at
 * most 1 keeps the divide. By review, as the others; t85 on the card. */
static DGL_COLD void project_q(const dgl_cvtx *c, sis_vertex *v, float iw)
{
    dgl_cvtx d = *c;
    v->w = iw * dgl_texq_fold(&d);
    v->u = d.s, v->v = d.t;
}

static void project(const dgl_cvtx *c, sis_vertex *v, const dgl_cvtx *colour)
{
    float iw = 1.0f / c->w;
    v->x = c->x * iw * vx_s + vx_o;
    v->y = c->y * iw * vy_s + vy_o;
    v->z = c->z * iw * vz_s + vz_o;
    v->w = iw;
    v->argb = colour_of(colour);
    v->fs = (fogging ? ub(fog_factor(c->eye_d)) : 255u) << 24;
    v->u = c->s, v->v = c->t;
    if (__builtin_expect(dgl_gl.tex_proj, 0))
        project_q(c, v, iw);
}

static double offset_for(const sis_vertex *p0, const sis_vertex *p1, const sis_vertex *p2)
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
    return dgl_gl.offset_factor * m + dgl_gl.offset_units / 32767.0;    /* (15 bits) */
}

/* By whole periods so that the smallest coordinate is in [0, 1) (a float's interpolation loses huge coordinates'
 * fractions: conformance t14) */
static void wrap_shift(sis_vertex *v, int n)
{
    float ms = v[0].u, mt = v[0].v;
    int i;
    for (i = 1; i < n; i++) {
        if (v[i].u < ms) ms = v[i].u;
        if (v[i].v < mt) mt = v[i].v;
    }
    ms = shift_s && ms > -1e9f && ms < 1e9f ? (float)mga_ifloor(ms) : 0;
    mt = shift_t && mt > -1e9f && mt < 1e9f ? (float)mga_ifloor(mt) : 0;
    for (i = 0; i < n; i++)
        v[i].u -= ms, v[i].v -= mt;
}

/* A polygon already projected: area, cull, offset, wrap, 1/w scaled, then sent as triangles of a fan */
static void send_poly(sis_vertex *v, int n)
{
    double area2 = 0;
    float wmax = 0;
    int i;
    if (skip_all)
        return;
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
    if (shift_s || shift_t)
        wrap_shift(v, n);
    for (i = 0; i < n; i++)
        if (v[i].w > wmax)
            wmax = v[i].w;
    if (wmax > 0 && wmax != 1.0f) {     /* (the chip's W at most 1; the perspective divide doesn't change) */
        const float k = 1.0f / wmax;
        for (i = 0; i < n; i++)
            v[i].w *= k;
    }
    PROF_SWITCH(PROF_D_SETUP);
    for (i = 1; i + 1 < n; i++)
        if (sis_tri(&v[0], &v[i], &v[i + 1]) < 0)
            break;
    tris += (unsigned)(n - 2);
}

static void draw_triangle(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov)
{
    PROF_SCOPE(PROF_D_PROJ);
    dgl_cvtx in[3], out[9];
    sis_vertex v[9];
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
    sis_vertex w[DGL_POLY_MAX];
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

static void quad_of(sis_vertex *q)
{
    float wmax = q[0].w;
    int i;
    if (skip_all)
        return;
    for (i = 1; i < 4; i++)
        if (q[i].w > wmax)
            wmax = q[i].w;
    if (wmax > 0 && wmax != 1.0f)
        for (i = 0; i < 4; i++)
            q[i].w /= wmax;
    if (sis_tri(&q[0], &q[1], &q[2]) == 0)
        (void)sis_tri(&q[0], &q[2], &q[3]);
}

static void tb_line(const dgl_cvtx *a, const dgl_cvtx *b)
{
    dgl_cvtx in[3], out[9];
    sis_vertex p[2], q[4];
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
    if (shift_s || shift_t)
        wrap_shift(q, 4);
    quad_of(q);
    lines_++;
}

static void tb_point(const dgl_cvtx *a)
{
    sis_vertex p, q[4];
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
    if (shift_s || shift_t)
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

/* SI6's experiments, by the environment, said when set: DGL_SIS6326_QM=poll|drain|sync (the 3D queue's discipline:
 * sis6326.h; sync times the chip's own share of a frame), DGL_SIS6326_QLIMIT=N (units in flight), DGL_SIS6326_TQ=1
 * (the Turbo Queue on for 3D: it loses triangles on the P3, docs/sis.md SI6) with DGL_SIS6326_TQCFG */
static void experiments(void)
{
    static int done;
    const char *e;
    if (done)
        return;
    done = 1;
    if ((e = getenv("DGL_SIS6326_QM")) != NULL && *e)
        sis_3d_queue_mode = !strcmp(e, "sync") ? SIS_QM_SYNC : !strcmp(e, "drain") ? SIS_QM_DRAIN : SIS_QM_POLL;
    if ((e = getenv("DGL_SIS6326_QLIMIT")) != NULL && *e)
        sis_3d_queue_limit = (uint32_t)strtoul(e, NULL, 10);
    if ((e = getenv("DGL_SIS6326_TQ")) != NULL && *e)
        sis_3d_tq = *e != '0';
    if ((e = getenv("DGL_SIS6326_TQCFG")) != NULL && *e) {     /* split,base KB,SR3D D7,SR34 D0 (-1: as found) */
        int split = 3, size = -1, thr = -1;
        unsigned long base_kb = SIS_TQ_OFF >> 10;
        if (sscanf(e, "%d,%lu,%d,%d", &split, &base_kb, &size, &thr) >= 1) {
            sis_tq_base = (uint32_t)(base_kb << 10) & 0x3F8000u, sis_tq_size_bit = size, sis_tq_threshold = thr;
            sis_3d_tq_split = split & 3;
            DGL_WARN("DGL-WARN sis6326: Turbo Queue split %d, base %06lx, SR3D D7 %d, SR34 D0 %d (DGL_SIS6326_TQCFG)",
                     split & 3, (unsigned long)sis_tq_base, size, thr);
        }
    }
    if (sis_3d_queue_mode != SIS_QM_POLL || sis_3d_queue_limit || sis_3d_tq)
        DGL_WARN("DGL-WARN sis6326: queue %s, limit %lu, Turbo Queue %s (DGL_SIS6326_*)",
                 sis_3d_queue_mode == SIS_QM_SYNC ? "sync" : sis_3d_queue_mode == SIS_QM_DRAIN ? "drain" : "poll",
                 (unsigned long)sis_3d_queue_limit, sis_3d_tq ? "on" : "off");
}

static void install(void)
{
    valid_ok = 0;
    col_set = 0;
    experiments();
    if (!sis.d3 && sis_3d_begin() != 0)
        warn_once(5, "the 3D engine didn't start: nothing will be drawn");
    dgl_sink.begin = tb_begin;
    dgl_sink.triangle = tb_triangle;
    dgl_sink.fast = tb_fast;
    dgl_sink.polygon = tb_polygon;
    dgl_sink.line = tb_line;
    dgl_sink.point = tb_point;
    dgl_sink.end = tb_end;
}

/* Clears by the 2D engine's fills of the drawn colour buffer and the depth buffer, in the scissor, as on b35c811 (the
 * P3's SISTRI clearmix, 380ea39: fills between frames of 3D drawing, 2,000 frames a variant, never stuck, and ~9 ms a
 * 640x480 frame quicker than the 3D engine's clear). 3D drawing may leave 8284 D31 set (380ea39's GLBENCH): an
 * expansion clears it first (sis_ece_flush), so the fills start from the state clearmix proved.
 * DGL_SIS6326_CLEAR=3d: the 3D engine's rectangle instead (sis_3d_clear). 8-bit modes: the 2D engine always. */
static int clear_3d(void)
{
    static int v = -1;
    if (v < 0) {
        const char *e = getenv("DGL_SIS6326_CLEAR");
        v = e && !strcmp(e, "3d");
        if (v)
            DGL_WARN("DGL-WARN sis6326: clears by the 3D engine (DGL_SIS6326_CLEAR=3d)");
    }
    return v && rg_sis6326.bpp != 8;
}

static void clear(GLbitfield mask)
{
    int c[4], colour, depth;
    const GLfloat *k = dgl_gl.clear_color;
    if (!dgl_ctx.active || !rg_sis6326.active)
        return;
    engine_check();
    scissor(0, c);
    if (c[2] <= c[0] || c[3] <= c[1])
        return;
    colour = (mask & GL_COLOR_BUFFER_BIT) && (dgl_gl.color_mask[0] || dgl_gl.color_mask[1] || dgl_gl.color_mask[2]);
    depth = rg_sis6326.depth_bits && (mask & GL_DEPTH_BUFFER_BIT) && dgl_gl.depth_mask;
    if (colour && (!dgl_gl.color_mask[0] || !dgl_gl.color_mask[1] || !dgl_gl.color_mask[2]))
        warn_once(0, "a partial colour mask writes every channel (the SiS 6326 writes all or none)");
    if (clear_3d()) {
        const double d = dgl_gl.clear_depth < 0 ? 0 : dgl_gl.clear_depth > 1 ? 1 : dgl_gl.clear_depth;
        validate();                     /* (the target: the buffer GL draws into) */
        (void)sis_3d_clear(c[0], c[1], c[2], c[3], colour,
                           ub(k[3]) << 24 | ub(k[0]) << 16 | ub(k[1]) << 8 | ub(k[2]), depth, (float)d);
        return;
    }
    (void)sis_ece_flush();              /* (8284 D31 left by 3D drawing cleared first) */
    if (colour) {
        const uint32_t v = rg_sis6326.bpp == 15 ? (ub(k[0]) >> 3) << 10 | (ub(k[1]) >> 3) << 5 | (ub(k[2]) >> 3)
                         : rg_sis6326.bpp == 8 ? ub(k[0])
                         : (ub(k[0]) >> 3) << 11 | (ub(k[1]) >> 2) << 5 | (ub(k[2]) >> 3);
        sis_set_target(rg_sis6326_color_off(dgl_ctx.draw_front), rg_sis6326.pitch_bytes, rg_sis6326.bpp);
        sis_set_clip(c[0], c[1], c[2], c[3]);
        sis_fill(c[0], c[1], c[2] - c[0], c[3] - c[1], v);
    }
    if (depth) {
        const double d = dgl_gl.clear_depth < 0 ? 0 : dgl_gl.clear_depth > 1 ? 1 : dgl_gl.clear_depth;
        sis_set_target(rg_sis6326.z_off, rg_sis6326.pitch_bytes, rg_sis6326.bpp);
        sis_set_clip(c[0], c[1], c[2], c[3]);
        sis_fill(c[0], c[1], c[2] - c[0], c[3] - c[1], sis_3d_z_value(d));
    }
    (void)sis_sync(500000);             /* (the fills done before the 3D engine draws over them) */
}

static void caps(dgl_caps *c)
{
    memset(c, 0, sizeof *c);
    c->renderer = "SiS 6326";
    c->texture_units = 1;
    c->sub_narrow = 0;
    c->max_texture_size = 1 << MAX_LOG2;
    c->q_rhw = 1;                               /* (texq.c: q in the 1/w the texture is interpolated by, project_q) */
}

static void synced(void) { dgl_vram_sync_done(); }

/* A rectangle of a texture written in place (SI6: GLQuake's lightmaps, 13 a second in demo1, were each made again
 * whole, after an idle wait, at its next use): where the copy is level 0 alone, at that level's size, from colour
 * texels (no palette), in a format not chosen by its texels' alpha (an unsized RGBA texture's on a 16-bit screen:
 * prepare's rule; any rectangle could change the choice). The engine idle first (a queued triangle may read it), the
 * rows converted as upload_level's and written at their pitch, the texture cache cleared before the next drawing.
 * Anything else: made again whole at its next use. */
static int tex_sub(dgl_texture *t, int level, int x, int y, int w, int h)
{
    static uint8_t *row;
    static size_t row_bytes;
    xtex *tx = (xtex *)t->be;
    const dgl_level *l = &t->level[level];
    const unsigned char *rgba;
    sis_texture st;
    int tb, pitch, r;
    if (!tx || level != 0 || tx->levels != 1 || tx->pal || !DGL_LEVEL_TEXELS(l) || t->dirty ||
        l->w != (1 << tx->lw) || l->h != (1 << tx->lh) || x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > l->w ||
        y + h > l->h || !rg_sis6326.active || sis_dead)
        return 0;
    if (rg_sis6326.bpp != 8 && l->ifc == DGL_IF_RGBA && (l->ifmt == 4 || l->ifmt == GL_RGBA))
        return 0;                               /* (its format follows its texels' alpha: prepare) */
    memset(&st, 0, sizeof st);
    st.base = tx->off, st.fmt = tx->fmt, st.lw = tx->lw, st.lh = tx->lh, st.levels = 1;
    tb = sis_tex_texel_bytes(tx->fmt);
    pitch = sis_tex_pitch(&st, 0);
    if (!tb || (size_t)w * (size_t)tb > row_bytes) {
        uint8_t *n = tb ? (uint8_t *)malloc((size_t)w * (size_t)tb) : NULL;
        if (!n)
            return 0;
        free(row);
        row = n, row_bytes = (size_t)w * (size_t)tb;
    }
    if (!(rgba = dgl_level_rgba_rect(l, 0, x, y, w, h)))
        return 0;
    {
        PROF_SCOPE(PROF_D_TEX);
        if (sis_3d_sync(1000000) < 0) {         /* (no triangle still reading it) */
            dgl_level_rgba_done();
            return 0;
        }
        for (r = 0; r < h; r++) {
            convert(tx->fmt, rgba + ((size_t)(y + r) * (size_t)l->w + (size_t)x) * 4, w, row);
            memcpy((void *)(sis.fb + tx->off + (uint32_t)(y + r) * (uint32_t)pitch + (uint32_t)x * (uint32_t)tb), row,
                   (size_t)w * (size_t)tb);
        }
        sis_3d_tex_written();
    }
    dgl_level_rgba_done();
    tx->stamp = ++stamp;
    dgl_texc.sub_fast++;
    return 1;
}

static void tex_free(dgl_texture *t) { tex_drop(t); }

static int tex_info(const dgl_texture *t, int rgba[4])
{
    const xtex *x = (const xtex *)t->be;
    if (!x)
        return 0;
    switch (x->fmt) {
    case SIS_TEX_RGB565: rgba[0] = 5, rgba[1] = 6, rgba[2] = 5, rgba[3] = 0; break;
    case SIS_TEX_ARGB1555: rgba[0] = rgba[1] = rgba[2] = 5, rgba[3] = 1; break;
    case SIS_TEX_ARGB4444: rgba[0] = rgba[1] = rgba[2] = rgba[3] = 4; break;
    case SIS_TEX_L8: rgba[0] = rgba[1] = rgba[2] = 8, rgba[3] = 0; break;
    case SIS_TEX_AL88: rgba[0] = rgba[1] = rgba[2] = rgba[3] = 8; break;
    default: rgba[0] = rgba[1] = rgba[2] = rgba[3] = 8; break;
    }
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
    /* (the device's heap, and below it the low 4 MB's rest when the heap is the upper 4 MB) */
    if (start == rg_sis6326.heap_off && rg_sis6326.low_heap_end > rg_sis6326.low_heap_off &&
        rg_sis6326.low_heap_end <= start)
        dgl_vram_init2(rg_sis6326.low_heap_off, rg_sis6326.low_heap_end, start, end);
    else
        dgl_vram_init(start, end);
}

#ifdef MGA_PROF
/* DGL-MICRO (PROF builds, DGL_STATS=3, at start): what single operations cost on this PC, in cycles, so the
 * DGL-SIS6326 line's counts read as time: a register write (16 at a time from idle, to the 2D foreground colour,
 * which every 2D command sets anew), a TSTATUS read (a poll of the queue's room), a clock read (sys_time_us: DJGPP's
 * uclock, trapped under GLOS) */
static volatile uint32_t micro_out;

static void prof_micro(void)
{
    uint64_t t0, wr = 0, rd, clk;
    int i, r;
    if (!rg_sis6326.active || sis_3d_sync(500000) < 0)
        return;
    for (r = 0; r < 50; r++) {
        (void)sis_3d_sync(500000);
        t0 = prof_rdtsc();
        for (i = 0; i < 16; i++)
            sis_wr32(SIS_2D_FG, 0);
        wr += prof_rdtsc() - t0;
    }
    (void)sis_3d_sync(500000);
    t0 = prof_rdtsc();
    for (i = 0; i < 1000; i++)
        micro_out = sis_rd32(SIS_3D_STATUS);
    rd = (prof_rdtsc() - t0) / 1000;
    t0 = prof_rdtsc();
    for (i = 0; i < 20; i++)
        micro_out = sys_time_us();
    clk = (prof_rdtsc() - t0) / 20;
    DGL_ERR("DGL-MICRO sis6326 write=%lu tstatus_read=%lu clock_read=%lu (cycles each)", (unsigned long)(wr / 800),
            (unsigned long)rd, (unsigned long)clk);
}
#endif

/* The window's depths for glReadPixels(GL_DEPTH_COMPONENT) and depth textures' copies (t80): the Z16 words at the
 * colour buffers' pitch, GL's rows up; the chip writes z x 32768 held under 1 (15 bits), so 7FFF (the clear's far
 * value, and anything at the far plane) reads as 1, the rest as v / 32768. The engine idle first. */
static void read_depth(int x, int y, int w, int h, float *out)
{
    int r, c;
    (void)sis_3d_sync(1000000);
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            const int sx = x + c, sy = rg_sis6326.height - 1 - (y + r);
            float d = 0.0f;
            if (rg_sis6326.active && rg_sis6326.depth_bits && sx >= 0 && sy >= 0 && sx < rg_sis6326.width &&
                sy < rg_sis6326.height) {
                const uint16_t v = *(const volatile uint16_t *)(sis.fb + rg_sis6326.z_off +
                                                                (uint32_t)sy * (uint32_t)rg_sis6326.pitch_bytes +
                                                                (uint32_t)sx * 2u);
                d = v >= SIS_3D_Z_FAR ? 1.0f : (float)v / 32768.0f;
            }
            out[(size_t)r * (size_t)w + (size_t)c] = d;
        }
}

static void stats(dgl_be_stats *s)
{
    memset(s, 0, sizeof *s);
    s->tris_offloaded = tris;
    s->mem_used = dgl_vram_used();
}

const dgl_backend dgl_sis6326_backend = {
    .name = "sis",
    .env_exact = env_exact,
    .dev = &rg_sis6326_device,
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
    .read_depth = read_depth,
#ifdef MGA_PROF
    .prof_micro = prof_micro,
#endif
};
