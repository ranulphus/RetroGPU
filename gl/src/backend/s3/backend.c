/* backend.c - DOS-GL's drawing back end on the S3 ViRGE/DX and the Trio3D (backend.h; RetroGPU's docs/s3.md, V4,
 * the plan of 2026-12-14 as revised): GL's drawing on the ViRGE device (hal/src/rg/s3.c) through the ViRGE layer's
 * 3D triangle (hal/src/s3/tri.c: the host's set-up of each triangle into the engine's registers). The Trio3D has
 * the same engine and takes the same calls.
 *
 * Glide's ViRGE back end (glide/src/backend/s3/virge.c, V5) is the model for what the chip can't do; the shape is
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
 *     the device's memory after the buffers (vram.h's heap), evicted oldest first, the approximations' copies before
 *     any texture's own. The engine always wraps. Every upload waits for the engine first (virge_tex_load), so a
 *     freed block is reused at once;
 *   - levels: the chip's own at each pixel by default (tri.c's D, a plane through the vertices' levels), one filter a
 *     triangle (GL's choice at its centre where the two filters differ); DGL_VIRGE_LOD=host: GL's level and filter
 *     chosen on the host a piece at a time, pieces cut where they change (the Permedia 2's);
 *   - environments: GL_REPLACE and GL_DECAL as the engine's DECAL (the texel), GL_MODULATE as its MODULATE, GL_ADD as
 *     its REFLECTION (the sum), GL_REPLACE of an alpha texture as MODULATE by its white texel; the texel blended by the
 *     vertex's alpha as MODULATE by a white vertex (the Trio3D's DECAL mixes the vertex's colour in then:
 *     docs/s3.md, Glide's case); GL_BLEND as MODULATE by an inverted copy (exact with a black environment colour);
 *   - blending: SRC_ALPHA, ONE_MINUS_SRC_ALPHA by the texel's alpha or the vertex's; ZERO, ONE (and a colour mask
 *     that writes nothing) as a depth-only draw, by the vertex's alpha 0; the lightmap pairs (ZERO, SRC_COLOR;
 *     DST_COLOR, ZERO; ZERO, ONE_MINUS_SRC_COLOR) by a black copy whose alpha is 1 - L or L, with the texel's alpha
 *     blend (exact for grey; the luminance for colours), untextured by the vertices' luminance;
 *   - the alpha test: a keyed copy for the texel's alpha (its failing texels alpha 0, drawn with the texel's alpha
 *     blend); for the vertex's, each piece cut exactly where its alpha crosses the reference;
 *   - fog per vertex (the engine's: the fog factor in the vertex's alpha), untextured triangles through a white texel,
 *     triangles split in clip space where the factor changes fast;
 *   - clears by the 2D engine on the colour buffer and Z, the engine idle before and after; swaps the device's.
 * Approximated, each said once (DGL-WARN virge: ...): other blends at 50% (DGL_VIRGE_BLEND=skip: not drawn); a
 * coloured texture's lightmap pair (its luminance); MODULATE's alpha (the texel's or the vertex's, not their
 * product); GL_DECAL of an RGBA texture blended, fogged or alpha-tested (the texel; else two passes, exact);
 * (GL_SRC_ALPHA, GL_ONE) by the alpha blend; GL_BLEND's environment colour; fog with the vertex's alpha blend or the
 * lightmap pairs (none); the keyed texels' depth (written); no trilinear filter; GL_CLAMP (as GL_CLAMP_TO_EDGE); a
 * partial colour mask (all or nothing); no stencil. And, with no control to say it: every 3D pixel dithered (the
 * chip's own: its 3D command has no dither bit), so a blended pixel under an alpha-0 texel is re-quantised where GL
 * leaves it (t76's alpha0; bench C's card and 86Box alike). */
#include "../backend.h"
#include "../../dgl/dgl.h"
#include "../../gl/gl_draw.h"
#include "../mga/vram.h"
#include "rg/s3_dev.h"
#include "s3/virge.h"
#include "mga/prof.h"
#include "mga/fp.h"
#include "mga/x87math.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#if defined(__OPTIMIZE_SIZE__) && defined(MGA_DJGPP)
/* (W3: DOS-GL builds this file for size, its apart code; at -O2 GCC split at_pass's rare branch into .text.unlikely,
 * 12 bytes that the apart rule doesn't rename, in the hot code's .text.* region; built for size it splits nothing, so
 * these 12 bytes, never run, keep that region's size and every .text.* function after them in place: RetroGPU's
 * docs/glwin-w3.md, "Layout") */
__attribute__((used, aligned(4), section(".text.unlikely"))) static const unsigned char keep_unlikely_[12] = { 0 };
#endif

#define GUARD 4.0f                      /* clip space: the clipper's x and y planes, NDC units either side */
#define MAX_LOG2 9                      /* the engine's largest texture: 512 x 512 */
#define MIN_LOG2 3                      /* slots at least 8 x 8 (a flat texture's rows 8 bytes at least: tri.c; textures
                                           of 2 texels or fewer are untested on the card) */
#define MAX_LEVELS (MAX_LOG2 + 1)
#define POLY_MAX 20                     /* a polygon after the cuts: 9 from the clipper, 4 for the rectangle, 1 alpha, 4
                                           the clamps' */
#define SPAN_MAX 14.0f                  /* textures repeated across a triangle without perspective: U's 31 bits hold
                                           16 (tri.c, 2^(27 - s) to a texel); more go through the perspective path */

/* A texture's copies in VRAM, each a square slot holding GL's levels 0 to levels - 1 at the engine's mipmap places:
 * the texture as it is (K_PLAIN), and the copies the approximations draw instead: K_KEYED, the alpha test's (the
 * texels that fail it with alpha 0, drawn with the texel's alpha blend); K_LUM and K_LUMINV, the lightmap blends'
 * (black, alpha 1 - L or L: L the texel's luminance, its grey where R, G and B are equal); K_INV, GL_BLEND's (the
 * colour inverted, modulated by the vertex's: Cf (1 - Ct)) */
enum { K_PLAIN, K_KEYED, K_LUM, K_LUMINV, K_INV, NKINDS };

typedef struct {
    uint32_t block;                     /* the heap's block: the base level's first texel */
    int      fmt;                       /* VIRGE_TEX_ARGB1555 or VIRGE_TEX_ARGB4444 */
    int      made;
    unsigned key;                       /* K_KEYED: the test it was made for (key_of) */
    unsigned stamp;
} vcopy;

typedef struct {
    vcopy    c[NKINDS];
    int      log2;                      /* the slot: 2^log2 texels a side */
    int      levels;                    /* GL's levels in it */
    float    ks, kt;                    /* GL's s and t to the slot's: its width and height over the slot's side */
    int      lw, lh;                    /* GL's base level: 2^lw x 2^lh */
    int      keeps_alpha;               /* GL's format has alpha (RGBA, alpha, luminance-alpha, intensity) */
    int      has_alpha;                 /* ... and some texel's is below 1 */
    int      graded;                    /* ... and some between 0 and 1 */
    int      grey;                      /* every texel's R, G and B equal: the lightmap copies exact */
    int      alpha_only;                /* GL_ALPHA (its copy's colour white) */
    unsigned palgen;
    const dgl_palette *pal;
} vtex;

static unsigned stamp;
static uint32_t tris, pieces_, lines_, points_, uploads_, evicts_, dropped_nf;
static int warned[40];

enum { W_SIZE, W_MEM, W_ENV, W_DECAL_RGBA, W_BLEND_HALF, W_BLEND_SKIP, W_LUM_COLOUR, W_LUM_VERTEX, W_FOG_SOURCE,
       W_FOG_BLEND, W_MASK, W_BPP, W_MODALPHA, W_CLAMP, W_STENCIL, W_KEYED_DEPTH, W_KEY_HALF, W_KEY_KIND, W_ENVCOLOR,
       W_TRILINEAR, W_HOST_SMALL, W_AT_EQUAL, W_AT_LUM, W_LUM_MOD, W_ADD_ALPHA };

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        DGL_WARN("DGL-WARN virge: %s", what);
    }
}

/* Switches (install): DGL_VIRGE_BLEND=skip, DGL_VIRGE_LOD=host */
static int blend_skip, lod_host;

/* ---- Textures ------------------------------------------------------------- */

static int log2_of(int v) { int l = 0; while ((1 << l) < v) l++; return l; }
static int mipmapped(GLenum f) { return f != GL_NEAREST && f != GL_LINEAR; }
static int min_linear(GLenum f) { return f == GL_LINEAR || f == GL_LINEAR_MIPMAP_NEAREST || f == GL_LINEAR_MIPMAP_LINEAR; }
static unsigned lum_of(unsigned r, unsigned g, unsigned b) { return (r * 77u + g * 151u + b * 28u + 128u) >> 8; }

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

static void copy_drop(vcopy *c)
{
    if (c->made) {
        dgl_vram_free(c->block);        /* (no wait: the next upload into it waits for the engine first) */
        c->made = 0;
    }
}

static void tex_drop(dgl_texture *t)
{
    vtex *x = (vtex *)t->be;
    int k;
    if (x) {
        for (k = 0; k < NKINDS; k++)
            copy_drop(&x->c[k]);
        free(x);
        t->be = NULL;
    }
}

/* Room for size bytes: the oldest copies evicted for it, the approximations' before any texture's own (keep's
 * copy of that kind not) */
static int room(uint32_t size, uint32_t *block, const dgl_texture *keep, int keep_kind)
{
    while (dgl_vram_alloc(size, block) != 0) {
        vcopy *old = NULL;
        int i, k, n = dgl_texture_count(), pass;
        dgl_texture *u;
        for (pass = 0; pass < 2 && !old; pass++)
            for (i = 0; i < n; i++)
                if ((u = dgl_texture_nth(i)) && u->be)
                    for (k = pass ? K_PLAIN : K_KEYED; k < (pass ? K_KEYED : NKINDS); k++) {
                        vcopy *c = &((vtex *)u->be)->c[k];
                        if (c->made && !(u == keep && k == keep_kind) && (!old || c->stamp < old->stamp))
                            old = c;
                    }
        if (!old)
            return -1;
        copy_drop(old);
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

/* The alpha test a keyed copy is made for: GL's function, the reference in 8 bits (a texel passes as GL's alpha
 * a / 255 would), and whether the passing texels keep their alpha (blended by it) or become opaque */
static unsigned key_of(GLenum func, GLfloat ref, int keep_alpha)
{
    const float r = ref < 0 ? 0 : ref > 1 ? 255.0f : ref * 255.0f;
    return (unsigned)(func - GL_NEVER) | (unsigned)(r * 16.0f + 0.5f) << 3 | (keep_alpha ? 1u << 16 : 0u);
}

static int key_pass(unsigned key, unsigned a8)
{
    const unsigned r16 = (key >> 3) & 0x1FFFu, a16 = a8 * 16u;
    switch (key & 7u) {
    case 0: return 0;                   /* GL_NEVER */
    case 1: return a16 < r16;           /* GL_LESS */
    case 2: return a16 == r16;          /* GL_EQUAL */
    case 3: return a16 <= r16;          /* GL_LEQUAL */
    case 4: return a16 > r16;           /* GL_GREATER */
    case 5: return a16 != r16;          /* GL_NOTEQUAL */
    case 6: return a16 >= r16;          /* GL_GEQUAL */
    default: return 1;
    }
}

/* One texel of a copy of kind k, in the copy's format */
static uint16_t texel_of(const vtex *x, int k, int fmt, unsigned key, const uint8_t *p)
{
    unsigned r = p[0], g = p[1], b = p[2], a = p[3];
    switch (k) {
    case K_KEYED:
        if (!key_pass(key, a))
            a = 0;
        else if (!(key >> 16))
            a = 255;
        break;
    case K_LUM: case K_LUMINV: {
        const unsigned l = x->grey || (r == g && r == b) ? r : lum_of(r, g, b);
        a = k == K_LUM ? 255u - l : l;
        r = g = b = 0;
        break;
    }
    case K_INV:
        r = 255u - r, g = 255u - g, b = 255u - b;
        break;
    default:
        break;
    }
    if (fmt == VIRGE_TEX_ARGB1555)
        return (uint16_t)((a >= 128 ? 0x8000u : 0u) | (r >> 3) << 10 | (g >> 3) << 5 | (b >> 3));
    return (uint16_t)((unsigned)q4[a] << 12 | (unsigned)q4[r] << 8 | (unsigned)q4[g] << 4 | q4[b]);
}

/* GL's level (w x h texels, RGBA8) into copy c's level of the same number, repeated to fill it: ARGB1555 by
 * truncation (the 555 of GL's RGB565T copies), ARGB4444 rounded */
static void put_level(const vtex *x, const vcopy *c, int k, int level, const uint8_t *s, int w, int h)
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
        if (k == K_PLAIN && c->fmt == VIRGE_TEX_ARGB1555)
            for (i = 0; i < n; i++) {
                const uint8_t *p = row + (size_t)(i % w) * 4;
                d[i] = (uint16_t)((p[3] >= 128 ? 0x8000u : 0u) | (unsigned)(p[0] >> 3) << 10 | (unsigned)(p[1] >> 3) << 5 |
                                  (unsigned)(p[2] >> 3));
            }
        else
            for (i = 0; i < n; i++)
                d[i] = texel_of(x, k, c->fmt, c->key, row + (size_t)(i % w) * 4);
    }
    memset(&vt, 0, sizeof vt);
    vt.offset = c->block, vt.fmt = c->fmt, vt.log2size = x->log2, vt.levels = 1;
    virge_tex_load(&vt, level, tmp);
}

/* The texture's description (its slot, levels and texels' kinds), made again when its levels changed (every copy
 * dropped then). NULL: draw untextured. */
static vtex *prepare(dgl_texture *t)
{
    vtex *x = (vtex *)t->be;
    const dgl_level *l0 = &t->level[0];
    const dgl_palette *pal = l0->idx ? dgl_palette_for(t) : NULL;
    int lw, lh, L, n, i, cls = DGL_ALPHA_OPAQUE, grey = 1;
    if (x && !t->dirty && (!pal || (x->pal == pal && x->palgen == pal->gen)))
        return x;
    tex_drop(t);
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
    for (i = 0; i < n && (grey || cls != DGL_ALPHA_GRADIENT); i++) {
        const dgl_level *l = &t->level[i];
        unsigned char *exp;
        const uint8_t *src = level_src(t, i, pal, &exp);
        const long m = (long)l->w * l->h;
        long j;
        if (!src) {
            cls = DGL_ALPHA_GRADIENT, grey = 0;
        } else {
            const int c = dgl_alpha_class(src, m);
            if (c > cls)
                cls = c;
            for (j = 0; j < m && grey; j++)
                grey = src[4 * j] == src[4 * j + 1] && src[4 * j] == src[4 * j + 2];
        }
        free(exp);
    }
    dgl_level_rgba_done();
    if (!(x = (vtex *)calloc(1, sizeof *x)))
        return NULL;
    x->log2 = L, x->levels = n, x->lw = lw, x->lh = lh;
    x->ks = (float)l0->w / (float)(1 << L), x->kt = (float)l0->h / (float)(1 << L);
    x->keeps_alpha = pal || (l0->ifc != DGL_IF_RGB && l0->ifc != DGL_IF_LUMINANCE);
    x->has_alpha = cls != DGL_ALPHA_OPAQUE;
    x->graded = cls == DGL_ALPHA_GRADIENT;
    x->grey = grey;
    x->alpha_only = !pal && l0->ifc == DGL_IF_ALPHA;
    x->pal = pal;
    x->palgen = pal ? pal->gen : 0;
    t->be = x;
    t->dirty = 0;
    return x;
}

/* Copy k of the texture (made for key: K_KEYED's test), made when missing or made for another key. NULL: none (no
 * room). */
static vcopy *copy_of(dgl_texture *t, vtex *x, int k, unsigned key)
{
    PROF_SCOPE(PROF_D_TEX);
    vcopy *c = &x->c[k];
    const dgl_palette *pal = x->pal;
    uint32_t size;
    int i;
    if (c->made && (k != K_KEYED || c->key == key)) {
        c->stamp = ++stamp;
        return c;
    }
    copy_drop(c);
    switch (k) {
    case K_KEYED: c->fmt = (key >> 16) && x->graded ? VIRGE_TEX_ARGB4444 : VIRGE_TEX_ARGB1555; break;
    case K_LUM: case K_LUMINV: c->fmt = VIRGE_TEX_ARGB4444; break;
    default: c->fmt = x->graded ? VIRGE_TEX_ARGB4444 : VIRGE_TEX_ARGB1555; break;
    }
    c->key = key;
    size = virge_tex_bytes(c->fmt, x->log2, x->levels);
    if (room(size, &c->block, t, k) != 0) {
        warn_once(W_MEM, "out of texture memory: a texture drawn untextured");
        return NULL;
    }
    c->made = 1;
    for (i = 0; i < x->levels; i++) {
        const dgl_level *l = &t->level[i];
        unsigned char *exp;
        const uint8_t *src = level_src(t, i, pal, &exp);
        if (src)
            put_level(x, c, k, i, src, l->w, l->h);
        free(exp);
    }
    dgl_level_rgba_done();
    c->stamp = ++stamp;
    dgl_texc.uploads++, uploads_++;
    dgl_texc.upload_bytes += size;
    return c;
}

/* A white texel's texture (8 x 8, ARGB1555) for fog on untextured triangles: the engine fogs textured ones only
 * (Glide's tex_white). Made at each context's heap, at its start. */
static uint32_t white_block;
static int white_ok;

static void white_make(void)
{
    static uint16_t px[64];
    virge_texture vt;
    int i;
    white_ok = dgl_vram_alloc(virge_tex_bytes(VIRGE_TEX_ARGB1555, MIN_LOG2, 1), &white_block) == 0;
    if (!white_ok)
        return;
    for (i = 0; i < 64; i++)
        px[i] = 0xFFFFu;
    memset(&vt, 0, sizeof vt);
    vt.offset = white_block, vt.fmt = VIRGE_TEX_ARGB1555, vt.log2size = MIN_LOG2, vt.levels = 1;
    virge_tex_load(&vt, 0, px);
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
static vtex *cur_x;                     /* the texture drawn (NULL: none, or the white texel) */
static vcopy *cur_c;                    /* ... the copy of it */
static int textured;                    /* the engine draws a texture (cur_c's, or the white texel's) */
static virge_texture vt;                /* ... its engine words as last sent */
static int vt_levels;                   /* ... its levels for the chip's own level (1 without mipmaps) */
static GLenum cur_min, cur_mag;
static int lin_split;                   /* the filters differ in kind: one a triangle, GL's at its centre */
static float lod_bias;
static int host_lod;                    /* the host's level a piece (DGL_VIRGE_LOD=host, a mipmapped minification) */
static int col_as;                      /* the vertices' colour: GL's, white, black */
enum { C_GL, C_WHITE, C_BLACK };
static int alpha_as;                    /* what the vertices' alpha carries */
enum { A_GL, A_ZERO, A_FOG, A_HALF, A_LUM, A_LUMINV, A_ONE };
static int at_cut;                      /* the alpha test on the vertices' alpha, cut exactly: GL's function */
static int clamp_s, clamp_t;            /* the texture clamped in s, in t: cut where it leaves [lo, hi] (clamp_cut) */
static float clamp_lo[2], clamp_hi[2];  /* ... s's and t's bounds: 0 and 1, or half a texel inside them (LINEAR) */
static float at_ref;
static int mod_alpha;                   /* MODULATE by the texel's alpha: the vertices' alpha is left out (said once) */
static int lum_tex;                     /* a lightmap pair through a texture's copy: its vertices' colour left out */
static int decal2;                      /* GL_DECAL of a texture with alpha in two passes: Cf, then Ct by At (emit) */
static int zf_gl, zw_gl;                /* GL's depth test as the engine's (-1 none) and write: decal2's first pass */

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

/* GL's alpha test passed by alpha a (the whole draw's, where its alpha is one value) */
static int at_pass(GLenum f, float a, float ref)
{
    switch (f) {
    case GL_NEVER: return 0;
    case GL_LESS: return a < ref;
    case GL_EQUAL: return a == ref;
    case GL_LEQUAL: return a <= ref;
    case GL_GREATER: return a > ref;
    case GL_NOTEQUAL: return a != ref;
    case GL_GEQUAL: return a >= ref;
    default: return 1;
    }
}

/* The blending GL asks for, as the engine draws it */
enum { B_NONE, B_ALPHA, B_DEPTH, B_LUM, B_LUMINV, B_HALF, B_SKIP };

static int blend_kind(void)
{
    const GLenum s = dgl_gl.blend_src, d = dgl_gl.blend_dst;
    if (!dgl_gl.color_mask[0] && !dgl_gl.color_mask[1] && !dgl_gl.color_mask[2])
        return B_DEPTH;
    if (!dgl_gl.color_mask[0] || !dgl_gl.color_mask[1] || !dgl_gl.color_mask[2])
        warn_once(W_MASK, "a partial colour mask writes every channel (the engine writes all or none)");
    if (!dgl_gl.blend || (s == GL_ONE && d == GL_ZERO))
        return B_NONE;
    if (s == GL_SRC_ALPHA && d == GL_ONE_MINUS_SRC_ALPHA)
        return B_ALPHA;
    if (s == GL_ZERO && d == GL_ONE)
        return B_DEPTH;
    if ((s == GL_ZERO && d == GL_SRC_COLOR) || (s == GL_DST_COLOR && d == GL_ZERO))
        return B_LUM;
    if (s == GL_ZERO && d == GL_ONE_MINUS_SRC_COLOR)
        return B_LUMINV;
    if (s == GL_SRC_ALPHA && d == GL_ONE) {
        /* (additive by alpha, soft particles and clouds: by the alpha blend, so alpha 0 leaves the colour as GL does
         * (t76), the rest dimming what is under it by 1 - alpha where GL keeps it) */
        warn_once(W_ADD_ALPHA, "(GL_SRC_ALPHA, GL_ONE) drawn as (GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA)");
        return B_ALPHA;
    }
    if (blend_skip) {
        warn_once(W_BLEND_SKIP, "a blend the engine has not: not drawn (DGL_VIRGE_BLEND=skip)");
        return B_SKIP;
    }
    warn_once(W_BLEND_HALF, "a blend the engine has not (additive and others): drawn as a 50% blend");
    return B_HALF;
}

static void validate(void)
{
    dgl_texture *t0 = dgl_gl.texture_2d ? dgl_unit_texture(0) : NULL;
    const dgl_texenv *e = dgl_tex_env(0);
    int env = VIRGE_TEXENV_MODULATE, blend = VIRGE_BLEND_NONE, bk, kind = K_PLAIN, fog, at;
    unsigned key = 0;
    char asrc = 'v';                    /* the fragment's alpha (GL's, after the environment): the vertex's, the
                                           texel's, one */
    GLenum at_func;
    GLfloat at_r;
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
    zf_gl = dgl_gl.depth_test && tg.z_pitch ? zfunc_of[(dgl_gl.depth_func - GL_NEVER) & 7u] : -1;
    zw_gl = zf_gl >= 0 && dgl_gl.depth_mask;
    virge_3d_state(zf_gl, zw_gl);
    if (dgl_gl.stencil_test && dgl_ctx.stencil_bits)
        warn_once(W_STENCIL, "no stencil");
    bk = blend_kind();
    if (bk == B_SKIP || (bk == B_DEPTH && !(dgl_gl.depth_test && dgl_gl.depth_mask && tg.z_pitch)))
        skip_all = 1;                   /* (nothing written at all) */

    /* The texture and its environment: the engine's environment, the vertices' colour and the fragment's alpha */
    cur_x = NULL, cur_c = NULL, textured = 0, clamp_s = clamp_t = 0;
    col_as = C_GL, alpha_as = A_GL, at_cut = 0, mod_alpha = 0, lum_tex = 0, decal2 = 0;
    if (t0 && bk != B_DEPTH)
        cur_x = prepare(t0);
    if (cur_x) {
        cur_min = t0->min_filter, cur_mag = t0->mag_filter;
        lin_split = min_linear(cur_min) != (cur_mag == GL_LINEAR);
        lod_bias = dgl_tex_lod_bias_on(0) ? dgl_tex_lod_bias(0) : 0.0f;
        switch (e->mode) {
        case GL_REPLACE:                /* C = Ct (Cf for alpha), A = At (Af for RGB and luminance) */
            if (cur_x->alpha_only)      /* (MODULATE by its white texels: the vertex's colour) */
                env = VIRGE_TEXENV_MODULATE, asrc = 't';
            else
                env = VIRGE_TEXENV_DECAL, asrc = !cur_x->keeps_alpha ? 'v' : cur_x->has_alpha ? 't' : '1';
            break;
        case GL_DECAL:                  /* C = Ct for RGB (Cf (1 - At) + Ct At for RGBA), A = Af */
            env = VIRGE_TEXENV_DECAL;
            decal2 = cur_x->has_alpha;  /* (two passes where nothing else needs the alpha: below) */
            break;
        case GL_BLEND:                  /* C = Cf (1 - Ct) + Cc Ct, A = Af At: Cf times the inverted copy */
            kind = K_INV;
            if (e->color[0] != 0 || e->color[1] != 0 || e->color[2] != 0)
                warn_once(W_ENVCOLOR, "GL_BLEND drawn as with a black environment colour");
            /* fall through */
        case GL_MODULATE:               /* C = Cf Ct, A = Af At */
        case GL_ADD:                    /* C = Cf + Ct, A = Af At */
            env = e->mode == GL_ADD ? VIRGE_TEXENV_REFLECTION : VIRGE_TEXENV_MODULATE;
            asrc = cur_x->keeps_alpha && cur_x->has_alpha ? 't' : 'v';
            mod_alpha = asrc == 't';    /* (where the texel's alpha is blended by or tested: below) */
            break;
        default:
            warn_once(W_ENV, "GL_COMBINE_ARB drawn as GL_MODULATE");
            env = VIRGE_TEXENV_MODULATE;
            asrc = cur_x->keeps_alpha && cur_x->has_alpha ? 't' : 'v';
            break;
        }
        if (env == VIRGE_TEXENV_DECAL)
            col_as = C_WHITE;           /* (the lit DECAL, for fog: the texel as it is) */
        /* (the engine always wraps: a clamped axis is cut where the coordinate leaves the texture, the pieces outside
         * held at the centre of its edge texel: Glide's clamp_axis; GL_CLAMP as GL_CLAMP_TO_EDGE) */
        clamp_s = t0->wrap_s != GL_REPEAT, clamp_t = t0->wrap_t != GL_REPEAT;
        if (clamp_s || clamp_t) {
            const int lin = cur_mag == GL_LINEAR || min_linear(cur_min);
            const float hs = 0.5f / (float)(1 << cur_x->lw), ht = 0.5f / (float)(1 << cur_x->lh);
            clamp_lo[0] = lin ? hs : 0.0f, clamp_hi[0] = lin ? 1.0f - hs : 1.0f;
            clamp_lo[1] = lin ? ht : 0.0f, clamp_hi[1] = lin ? 1.0f - ht : 1.0f;
            if (t0->wrap_s == GL_CLAMP || t0->wrap_t == GL_CLAMP)
                warn_once(W_CLAMP, "GL_CLAMP drawn as GL_CLAMP_TO_EDGE (no border colour)");
        }
    }

    /* Blending */
    switch (bk) {
    case B_ALPHA:
        blend = asrc == 't' ? VIRGE_BLEND_TEXTURE : asrc == 'v' ? VIRGE_BLEND_SOURCE : VIRGE_BLEND_NONE;
        break;
    case B_DEPTH:                       /* (the vertex's alpha 0: the colour as it was, depth written) */
        cur_x = NULL, clamp_s = clamp_t = 0, blend = VIRGE_BLEND_SOURCE, alpha_as = A_ZERO;
        break;
    case B_LUM: case B_LUMINV:
        /* dst times the source's colour (or 1 - it): a black source blended by 1 - L (or L). The texel's colour when
         * the environment's colour is the texel's alone; else the vertices' (GL_ALPHA's, GL_BLEND's...) */
        if (cur_x && !cur_x->alpha_only && kind == K_PLAIN && env != VIRGE_TEXENV_REFLECTION) {
            kind = bk == B_LUM ? K_LUM : K_LUMINV;
            env = VIRGE_TEXENV_DECAL, col_as = C_WHITE, blend = VIRGE_BLEND_TEXTURE;
            lum_tex = e->mode == GL_MODULATE;
            if (!cur_x->grey)
                warn_once(W_LUM_COLOUR, "a coloured texture's lightmap blend by its luminance");
        } else {
            if (cur_x)
                warn_once(W_LUM_VERTEX, "a lightmap blend of a texture drawn by its vertices' colour alone");
            cur_x = NULL, clamp_s = clamp_t = 0, col_as = C_BLACK, blend = VIRGE_BLEND_SOURCE;
            alpha_as = bk == B_LUM ? A_LUM : A_LUMINV;
        }
        asrc = '-';
        break;
    case B_HALF:
        blend = VIRGE_BLEND_SOURCE, alpha_as = A_HALF;
        break;
    default:
        break;
    }
    if (cur_x && env == VIRGE_TEXENV_DECAL && blend == VIRGE_BLEND_SOURCE)
        env = VIRGE_TEXENV_MODULATE;    /* (the texel by the vertex's alpha: MODULATE by white on both chips) */

    /* The alpha test: the application's (the alpha-0 one dgl_alpha_test_eff adds under blending needs nothing: those
     * fragments' blend leaves the colour as it was, and it is asked only where depth isn't written) */
    at = dgl_gl.alpha_test && dgl_gl.alpha_func != GL_ALWAYS && bk != B_DEPTH && !skip_all;
    at_func = dgl_gl.alpha_func, at_r = dgl_gl.alpha_ref;
    if (at && asrc == 't' && cur_x) {
        /* a copy with the failing texels' alpha 0, drawn with the texel's alpha blend (they leave the colour as it was;
         * the engine still writes their depth) */
        if (kind != K_PLAIN)
            warn_once(W_KEY_KIND, "the alpha test with GL_BLEND's environment: not drawn");
        else if (blend == VIRGE_BLEND_SOURCE)
            warn_once(W_KEY_HALF, "the alpha test under the vertex's alpha blend: not drawn");
        else {
            key = key_of(at_func, at_r, blend == VIRGE_BLEND_TEXTURE);
            kind = K_KEYED, blend = VIRGE_BLEND_TEXTURE;
            if (dgl_gl.depth_test && dgl_gl.depth_mask)
                warn_once(W_KEYED_DEPTH, "the alpha test's failing texels write depth (a blend, not a test)");
        }
    } else if (at && asrc == 'v') {
        at_cut = at_func, at_ref = at_r;    /* (cut where the vertices' alpha crosses the reference: draw_poly) */
        if (at_func == GL_EQUAL || at_func == GL_NOTEQUAL)
            warn_once(W_AT_EQUAL, "the alpha test GL_EQUAL or GL_NOTEQUAL on the vertices' alpha: a piece whole");
    } else if (at && asrc == '1') {
        if (!at_pass(at_func, 1.0f, at_r))
            skip_all = 1;
    } else if (at && asrc == '-')
        warn_once(W_AT_LUM, "the alpha test under a lightmap blend not drawn");

    /* Fog: the engine's on textured triangles (the white texel's for untextured ones), its factor in the vertex's
     * alpha, so not under the vertex's alpha blend */
    fog = dgl_gl.fog && bk != B_DEPTH;
    if (fog && (bk == B_LUM || bk == B_LUMINV)) {
        warn_once(W_FOG_BLEND, "fog under a lightmap blend not drawn");
        fog = 0;
    }
    if (fog && blend == VIRGE_BLEND_SOURCE) {
        warn_once(W_FOG_SOURCE, "fog under the vertex's alpha blend (and the 50% blend) not drawn");
        fog = 0;
    }
    fogging = fog;
    if (fog)
        alpha_as = A_FOG;
    virge_3d_fog(fog, ub(dgl_gl.fog_color[0]) << 16 | ub(dgl_gl.fog_color[1]) << 8 | ub(dgl_gl.fog_color[2]));

    /* The texture's words */
    memset(&vt, 0, sizeof vt);
    host_lod = 0;
    if (cur_x && !skip_all && (cur_c = copy_of(t0, cur_x, kind, key)) == NULL) {
        cur_x = NULL, clamp_s = clamp_t = 0;    /* (no room: untextured, said; a lightmap pair by its vertices) */
        if (kind == K_LUM || kind == K_LUMINV)
            col_as = C_BLACK, alpha_as = kind == K_LUM ? A_LUM : A_LUMINV, blend = VIRGE_BLEND_SOURCE;
        else {
            if (col_as == C_WHITE)
                col_as = C_GL;
            if (blend == VIRGE_BLEND_TEXTURE)
                blend = VIRGE_BLEND_NONE;
        }
    }
    mod_alpha &= cur_x && blend == VIRGE_BLEND_TEXTURE;
    if (decal2 && (!cur_x || blend != VIRGE_BLEND_NONE || fog || at_cut || kind != K_PLAIN)) {
        decal2 = 0;                     /* (blended, fogged or alpha-tested: the texel alone, said) */
        if (cur_x)
            warn_once(W_DECAL_RGBA, "GL_DECAL with an RGBA texture, blended, fogged or alpha-tested: the texel alone");
    }
    virge_3d_blend(blend);
    if (cur_x && cur_c) {
        vt.offset = cur_c->block;
        vt.fmt = cur_c->fmt;
        vt.log2size = cur_x->log2;
        vt_levels = mipmapped(cur_min) ? cur_x->levels : 1;
        vt.levels = vt_levels;
        vt.linear = cur_mag == GL_LINEAR;
        vt.env = env;
        host_lod = lod_host && mipmapped(cur_min) && cur_x->levels > 1;
        if (cur_min == GL_NEAREST_MIPMAP_LINEAR || cur_min == GL_LINEAR_MIPMAP_LINEAR)
            warn_once(W_TRILINEAR, "no trilinear filter: GL's *_MIPMAP_LINEAR draw the nearer level");
        textured = 1;
        virge_3d_texture(&vt);
    } else if (fog && white_ok && !skip_all) {
        vt.offset = white_block, vt.fmt = VIRGE_TEX_ARGB1555, vt.log2size = MIN_LOG2, vt.levels = vt_levels = 1;
        vt.env = VIRGE_TEXENV_MODULATE;
        textured = 1;
        virge_3d_texture(&vt);
    } else {
        if (fog) {
            fogging = 0, alpha_as = A_GL;
            virge_3d_fog(0, 0);
        }
        virge_3d_texture(NULL);
    }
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
    if (!dgl_gl.fogc_live)
        d = fabsf(d);                   /* (the eye's distance; GL_EXT_fog_coord's keeps its sign: fogcoord.c) */
    if (dgl_gl.fog_mode == GL_LINEAR)
        f = dgl_gl.fog_end != dgl_gl.fog_start ? (dgl_gl.fog_end - d) / (dgl_gl.fog_end - dgl_gl.fog_start) : 1.0f;
    else if (dgl_gl.fog_mode == GL_EXP)
        f = mga_expf(-dgl_gl.fog_density * d);
    else
        f = mga_expf(-(dgl_gl.fog_density * d) * (dgl_gl.fog_density * d));
    return f < 0 ? 0 : f > 1 ? 1 : f;
}

/* (texq.c) A vertex whose unit carries q (dgl_gl.tex_proj: glTexCoord4's own): its coordinates divided by it and the
 * 1/w the engine interpolates the texture by multiplied by it (dgl_texq_fold), as the Permedia 2's and the Savage4's
 * do. The engine takes the colour and the fog linear on the screen: nothing else moves. Perspective goes on wherever
 * that 1/w differs at the vertices (emit), as it does where w does. */
static DGL_COLD void project_q(const dgl_cvtx *c, wv *v, float iw)
{
    dgl_cvtx d = *c;
    v->q = iw * dgl_texq_fold(&d);
    v->u = d.s, v->v = d.t;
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
    if (__builtin_expect(dgl_gl.tex_proj, 0))
        project_q(c, v, iw);
}

/* GL's level of detail at a point of a triangle: lambda from the texture coordinates' gradients (GL's rho: the longer
 * of the x and y steps, in level 0's texels), with the planes of s/w, t/w and 1/w over the screen */
typedef struct { double s0, sx, sy, t0, tx, ty, q0, qx, qy, x0, y0; int ok; } planes;

static void planes_of(planes *P, const wv *a, const wv *b, const wv *c)
{
    const wv *v[3];
    double x[3], y[3], S[3], T[3], Q[3], area;
    const double W = (double)(1 << cur_x->lw), H = (double)(1 << cur_x->lh);
    int i;
    v[0] = a, v[1] = b, v[2] = c;
    for (i = 0; i < 3; i++)
        x[i] = v[i]->x, y[i] = v[i]->y, Q[i] = v[i]->q, S[i] = v[i]->u * v[i]->q * W, T[i] = v[i]->v * v[i]->q * H;
    area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    P->ok = area != 0;
    if (!P->ok)
        return;
#define PL(A, o) do { \
        P->o##x = ((A[1] - A[0]) * (y[2] - y[0]) - (A[2] - A[0]) * (y[1] - y[0])) / area; \
        P->o##y = ((x[1] - x[0]) * (A[2] - A[0]) - (x[2] - x[0]) * (A[1] - A[0])) / area; \
        P->o##0 = A[0]; } while (0)
    PL(S, s); PL(T, t); PL(Q, q);
#undef PL
    P->x0 = x[0], P->y0 = y[0];
}

/* GL's rho squared at (px, py), in level 0's texels (0: no gradient) */
static double rho2_at(const planes *P, double px, double py)
{
    double dx = px - P->x0, dy = py - P->y0, S, T, Q, u, v, gx, gy;
    if (!P->ok)
        return 0;
    S = P->s0 + P->sx * dx + P->sy * dy, T = P->t0 + P->tx * dx + P->ty * dy, Q = P->q0 + P->qx * dx + P->qy * dy;
    if (Q <= 1e-12)
        return 0;
    u = S / Q, v = T / Q;
    gx = (P->sx - u * P->qx) * (P->sx - u * P->qx) + (P->tx - v * P->qx) * (P->tx - v * P->qx);
    gy = (P->sy - u * P->qy) * (P->sy - u * P->qy) + (P->ty - v * P->qy) * (P->ty - v * P->qy);
    return (gx > gy ? gx : gy) / (Q * Q);
}

/* GL's lambda at (px, py) (-100: no gradient, as magnified as can be) */
static double lambda_at(const planes *P, double px, double py)
{
    const double g = rho2_at(P, px, py);
    return g > 0 ? 0.5 * mga_log(g) / 0.69314718055994531 + lod_bias : -100;
}

/* (GL's c: 0.5 between a LINEAR magnification and a NEAREST_MIPMAP minification, else 0) */
static double mag_c(void)
{
    return cur_mag == GL_LINEAR && (cur_min == GL_NEAREST_MIPMAP_NEAREST || cur_min == GL_NEAREST_MIPMAP_LINEAR)
           ? 0.5 : 0.0;
}

/* The class for lambda (DGL_VIRGE_LOD=host): level << 1 | linear; GL's *_MIPMAP_LINEAR as the nearer level */
static int class_of(double lambda)
{
    int level = 0, linear;
    GLenum f;
    if (lambda <= mag_c())
        return cur_mag == GL_LINEAR;
    f = cur_min;
    linear = min_linear(f);
    if (f == GL_NEAREST_MIPMAP_NEAREST || f == GL_LINEAR_MIPMAP_NEAREST)
        level = lambda <= 0.5 ? 0 : -mga_ifloor(-(lambda + 0.5)) - 1;     /* (ceil(lambda + 1/2) - 1) */
    else if (f == GL_NEAREST_MIPMAP_LINEAR || f == GL_LINEAR_MIPMAP_LINEAR)
        level = mga_ifloor(lambda + 0.5);
    if (level < 0) level = 0;
    if (level >= cur_x->levels) level = cur_x->levels - 1;
    return level << 1 | linear;
}

/* One triangle inside the target to the engine: cls -1 at the chip's own level (D, a plane), else the host's
 * (DGL_VIRGE_LOD=host: level << 1 | linear) */
static void emit(const wv *a, const wv *b, const wv *c, int cls)
{
    const wv *w[3];
    virge_vertex v[3];
    int i;
    w[0] = a, w[1] = b, w[2] = c;
    if (cur_x) {
        int persp = !(a->q == b->q && a->q == c->q), linear = cur_mag == GL_LINEAR, log2 = cur_x->log2;
        int levels = vt_levels;
        uint32_t off = cur_c->block;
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
        if (cls >= 0) {
            int lev = cls >> 1;
            if (log2 - lev < 2) {       /* (a flat texture's rows 8 bytes at least: tri.c) */
                warn_once(W_HOST_SMALL, "DGL_VIRGE_LOD=host: levels under 4 x 4 drawn as the 4 x 4 one");
                lev = log2 - 2;
            }
            off += virge_tex_level_offset(cur_c->fmt, log2, lev);
            log2 -= lev, levels = 1, linear = cls & 1;
        } else if (lin_split) {
            planes P;
            planes_of(&P, a, b, c);
            linear = lambda_at(&P, (a->x + b->x + c->x) / 3.0, (a->y + b->y + c->y) / 3.0) > mag_c()
                     ? min_linear(cur_min) : cur_mag == GL_LINEAR;
        }
        if (persp != vt.persp || linear != vt.linear || off != vt.offset || log2 != vt.log2size ||
            levels != vt.levels) {
            vt.persp = persp, vt.linear = linear, vt.offset = off, vt.log2size = log2, vt.levels = levels;
            virge_3d_texture(&vt);
        }
        if (mod_alpha && (a->a < 1 || b->a < 1 || c->a < 1))
            warn_once(W_MODALPHA, "MODULATE's alpha (the texel's times the vertex's): the texel's alone");
        if (lum_tex && (a->r < 1 || a->g < 1 || a->b < 1 || b->r < 1 || b->g < 1 || b->b < 1 || c->r < 1 ||
                        c->g < 1 || c->b < 1))
            warn_once(W_LUM_MOD, "a lightmap blend of a modulated texture: the vertices' colour left out");
    }
    for (i = 0; i < 3; i++) {
        const wv *p = w[i];
        v[i].x = p->x, v[i].y = p->y, v[i].z = p->z * 65535.0f;
        if (col_as == C_GL)
            v[i].r = p->r * 255.0f, v[i].g = p->g * 255.0f, v[i].b = p->b * 255.0f;
        else
            v[i].r = v[i].g = v[i].b = col_as == C_WHITE ? 255.0f : 0.0f;
        switch (alpha_as) {
        case A_GL: v[i].a = p->a * 255.0f; break;
        case A_FOG: v[i].a = p->f * 255.0f; break;
        case A_HALF: v[i].a = 128.0f; break;
        case A_LUM: v[i].a = 255.0f - (p->r * 77.0f + p->g * 151.0f + p->b * 28.0f) * (255.0f / 256.0f); break;
        case A_LUMINV: v[i].a = (p->r * 77.0f + p->g * 151.0f + p->b * 28.0f) * (255.0f / 256.0f); break;
        default: v[i].a = 0; break;
        }
        if (cur_x)
            v[i].s = p->u * cur_x->ks, v[i].t = p->v * cur_x->kt;
        else
            v[i].s = v[i].t = 0.5f;     /* (the white texel's, for fog) */
        v[i].oow = p->q;
    }
    if (decal2) {
        /* GL_DECAL of a texture with alpha, Cf (1 - At) + Ct At: the vertices' colour, then the texel by its alpha over
         * it, at the same depths (EQUAL where the first pass wrote them, else GL's test again), writing none */
        for (i = 0; i < 3; i++)
            v[i].r = w[i]->r * 255.0f, v[i].g = w[i]->g * 255.0f, v[i].b = w[i]->b * 255.0f;
        virge_3d_texture(NULL);
        virge_3d_blend(VIRGE_BLEND_NONE);
        virge_3d_state(zf_gl, zw_gl);
        virge_tri(&v[0], &v[1], &v[2]);
        for (i = 0; i < 3; i++)
            v[i].r = v[i].g = v[i].b = 255.0f;
        virge_3d_texture(&vt);
        virge_3d_blend(VIRGE_BLEND_TEXTURE);
        virge_3d_state(zf_gl < 0 ? -1 : zw_gl ? 2 : zf_gl, 0);
        tris++;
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

/* Where along p to q GL's lambda is L (DGL_VIRGE_LOD=host): rho squared against 4^(L - bias) by bisection (lambda
 * along an edge is far from linear under perspective; the Permedia 2's) */
static float lod_cross(const planes *P, const wv *p, const wv *q, double L)
{
    const double target = mga_exp(2.0 * (L - lod_bias) * 0.69314718055994531);
    const int up = rho2_at(P, q->x, q->y) > rho2_at(P, p->x, p->y);
    double lo = 0, hi = 1;
    int i;
    for (i = 0; i < 16; i++) {
        const double m = 0.5 * (lo + hi);
        const double g = rho2_at(P, p->x + (q->x - p->x) * m, p->y + (q->y - p->y) * m);
        if ((g < target) == up)
            lo = m;
        else
            hi = m;
    }
    return (float)(0.5 * (lo + hi));
}

/* A triangle a class (level, filter) at a time (DGL_VIRGE_LOD=host): cut where GL's lambda crosses a class's bound,
 * found along each edge and joined straight across, each slice drawn with its middle's class (the Permedia 2's
 * piece). Edges cut from their end with the lesser x (then y), so a neighbour cuts a shared edge at the same bits. */
static void piece(const wv *a, const wv *b, const wv *c)
{
    const wv *t[3];
    planes P;
    double lam[3], lo, hi, cuts[MAX_LEVELS + 2];
    int ncut = 0, k, e, cl[3];
    planes_of(&P, a, b, c);
    t[0] = a, t[1] = b, t[2] = c;
    for (k = 0; k < 3; k++) {
        lam[k] = lambda_at(&P, t[k]->x, t[k]->y);
        if (lam[k] < -2) lam[k] = -2;
        if (lam[k] > MAX_LEVELS + 1) lam[k] = MAX_LEVELS + 1;
        cl[k] = class_of(lam[k]);
    }
    if (cl[0] == cl[1] && cl[0] == cl[2]) {
        emit(a, b, c, cl[0]);
        return;
    }
    lo = lam[0] < lam[1] ? lam[0] : lam[1], lo = lam[2] < lo ? lam[2] : lo;
    hi = lam[0] > lam[1] ? lam[0] : lam[1], hi = lam[2] > hi ? lam[2] : hi;
    {   /* (where the class can change: the switch from magnification, and each level's bound) */
        const double cm = mag_c();
        if (cm > lo && cm < hi)
            cuts[ncut++] = cm;
        for (k = 0; k + 1 < cur_x->levels && ncut < MAX_LEVELS + 1; k++) {
            const double bnd = k + 0.5;
            if (bnd > lo && bnd < hi && bnd > cm && (ncut == 0 || bnd > cuts[ncut - 1]))
                cuts[ncut++] = bnd;
        }
    }
    for (k = 0; k <= ncut; k++) {
        const double l0 = k ? cuts[k - 1] : lo, l1 = k < ncut ? cuts[k] : hi;
        wv poly[9];
        int m = 0, i;
        for (e = 0; e < 3; e++) {
            const int f = e == 2 ? 0 : e + 1;
            const double ka = lam[e], kb = lam[f];
            const int first = t[e]->x < t[f]->x || (t[e]->x == t[f]->x && t[e]->y < t[f]->y);
            const int pa = first ? e : f, pb = first ? f : e;
            double ends[2];
            int ne = 0, z;
            if (ka >= l0 && ka <= l1)
                poly[m++] = *t[e];
            if (ka < kb) {
                if (l0 > ka && l0 < kb) ends[ne++] = l0;
                if (l1 > ka && l1 < kb) ends[ne++] = l1;
            } else if (ka > kb) {
                if (l1 < ka && l1 > kb) ends[ne++] = l1;
                if (l0 < ka && l0 > kb) ends[ne++] = l0;
            }
            for (z = 0; z < ne; z++)
                wlerp(&poly[m++], t[pa], t[pb], lod_cross(&P, t[pa], t[pb], ends[z]));
        }
        if (m < 3)
            continue;
        {
            const int cls = class_of(0.5 * (l0 + l1));
            for (i = 1; i + 1 < m; i++)
                emit(&poly[0], &poly[i], &poly[i + 1], cls), pieces_++;
        }
    }
}

/* The part of a convex polygon where x (axis 0), y (1) or GL's alpha (2) is at least (keep_greater) or at most bound,
 * strictly where strict; the new vertices on the bound exactly. Each crossing edge is cut from its end with the lesser
 * x (then y), so a neighbour sharing the edge cuts it at the same bits. */
static int cut_on(wv *out, const wv *in, int n, int axis, float bound, int keep_greater, int strict)
{
    int i, m = 0;
    for (i = 0; i < n; i++) {
        const wv *a = &in[i], *b = &in[i + 1 == n ? 0 : i + 1];
        const float va = axis == 2 ? a->a : axis ? a->y : a->x, vb = axis == 2 ? b->a : axis ? b->y : b->x;
        const int ina = keep_greater ? (strict ? va > bound : va >= bound) : (strict ? va < bound : va <= bound);
        const int inb = keep_greater ? (strict ? vb > bound : vb >= bound) : (strict ? vb < bound : vb <= bound);
        if (ina)
            out[m++] = *a;
        if (ina != inb && va != vb) {
            const int ab = a->x < b->x || (a->x == b->x && a->y < b->y);
            const wv *p = ab ? a : b, *q = ab ? b : a;
            const float vp = axis == 2 ? p->a : axis ? p->y : p->x, vq = axis == 2 ? q->a : axis ? q->y : q->x;
            wlerp(&out[m], p, q, (bound - vp) / (vq - vp));
            if (axis == 2)
                out[m].a = bound;
            else if (axis)
                out[m].y = bound;
            else
                out[m].x = bound;
            m++;
        }
    }
    return m;
}

/* The part of a convex polygon where GL's s (axis 0) or t (1) is at least (keep_greater) or at most bound, cut where
 * it crosses on the screen: (s - bound) / w is linear there (s/w and 1/w are), so each crossing is where that is zero,
 * and wlerp's perspective-correct s is the bound there (set exactly). Each crossing edge is cut from its end with the
 * lesser x (then y), as cut_on's. */
static int cut_tex(wv *out, const wv *in, int n, int axis, float bound, int keep_greater)
{
    int i, m = 0;
    for (i = 0; i < n; i++) {
        const wv *a = &in[i], *b = &in[i + 1 == n ? 0 : i + 1];
        const float va = axis ? a->v : a->u, vb = axis ? b->v : b->u;
        const int ina = keep_greater ? va >= bound : va <= bound, inb = keep_greater ? vb >= bound : vb <= bound;
        if (ina)
            out[m++] = *a;
        if (ina != inb) {
            const int ab = a->x < b->x || (a->x == b->x && a->y < b->y);
            const wv *p = ab ? a : b, *q = ab ? b : a;
            const float gp = ((axis ? p->v : p->u) - bound) * p->q, gq = ((axis ? q->v : q->u) - bound) * q->q;
            wlerp(&out[m], p, q, gp != gq ? gp / (gp - gq) : 0.5f);
            if (axis)
                out[m].v = bound;
            else
                out[m].u = bound;
            m++;
        }
    }
    return m;
}

static void fan(const wv *v, int n)
{
    int i;
    for (i = 1; i + 1 < n; i++)
        if (host_lod)
            piece(&v[0], &v[i], &v[i + 1]);
        else
            emit(&v[0], &v[i], &v[i + 1], -1);
}

/* A clamped axis (0 s, 1 t): the polygon in up to three pieces, below the texture, on it, past it; the outer ones
 * with the coordinate held at the edge texel's centre (GL's CLAMP_TO_EDGE, NEAREST or LINEAR), each handed on to t's
 * cut when t clamps too (Glide's clamp_axis, on GL's vertices) */
static void clamp_cut(const wv *v, int n, int axis)
{
    wv lo[POLY_MAX], mid[POLY_MAX], hi[POLY_MAX], tmp[POLY_MAX];
    const float b0 = clamp_lo[axis], b1 = clamp_hi[axis];
    const float h0 = 0.5f / (float)(1 << (axis ? cur_x->lh : cur_x->lw)), h1 = 1.0f - h0;
    int i, nl, nm, nh, outside = 0;
    for (i = 0; i < n; i++) {
        const float c = axis ? v[i].v : v[i].u;
        outside |= !(c >= b0 && c <= b1);
    }
    if (!outside) {
        if (axis == 0 && clamp_t)
            clamp_cut(v, n, 1);
        else
            fan(v, n);
        return;
    }
    nl = cut_tex(lo, v, n, axis, b0, 0);
    i = cut_tex(tmp, v, n, axis, b0, 1);
    nm = cut_tex(mid, tmp, i, axis, b1, 0);
    nh = cut_tex(hi, v, n, axis, b1, 1);
    for (i = 0; i < nl; i++)
        *(axis ? &lo[i].v : &lo[i].u) = h0;
    for (i = 0; i < nh; i++)
        *(axis ? &hi[i].v : &hi[i].u) = h1;
    if (axis == 0 && clamp_t) {
        if (nl >= 3) clamp_cut(lo, nl, 1);
        if (nm >= 3) clamp_cut(mid, nm, 1);
        if (nh >= 3) clamp_cut(hi, nh, 1);
    } else {
        if (nl >= 3) fan(lo, nl);
        if (nm >= 3) fan(mid, nm);
        if (nh >= 3) fan(hi, nh);
    }
}

/* A projected convex polygon (n vertices, n <= 12) cut to the rectangle (the engine's coordinates are unsigned and it
 * clips only to the whole target: nothing reaches it outside), then where the alpha test on the vertices' alpha
 * passes, and sent as a fan */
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
        n = cut_on(a, v, n, 0, x0, 1, 0);
        n = cut_on(b, a, n, 0, x1, 0, 0);
        n = cut_on(a, b, n, 1, y0, 1, 0);
        n = cut_on(b, a, n, 1, y1, 0, 0);
        if (n < 3)
            return;
        for (i = 0; i < n; i++) {       /* (a cut's sums rounded a hair outside) */
            b[i].x = b[i].x < x0 ? x0 : b[i].x > x1 ? x1 : b[i].x;
            b[i].y = b[i].y < y0 ? y0 : b[i].y > y1 ? y1 : b[i].y;
        }
        v = b;
    }
    if (at_cut) {
        /* (the alpha test on the vertices' alpha, which the engine steps linearly on the screen: GL_EQUAL and
         * GL_NOTEQUAL by the piece's mean alpha, the rest cut exactly where it crosses the reference) */
        float mean = 0;
        int keep_greater = at_cut == GL_GREATER || at_cut == GL_GEQUAL;
        switch (at_cut) {
        case GL_NEVER:
            return;
        case GL_EQUAL: case GL_NOTEQUAL:
            for (i = 0; i < n; i++)
                mean += v[i].a;
            if (!at_pass(at_cut, mean / (float)n, at_ref))
                return;
            break;
        default:
            n = cut_on(a, v, n, 2, at_ref, keep_greater, at_cut == GL_GREATER || at_cut == GL_LESS);
            if (n < 3)
                return;
            v = a;
            break;
        }
    }
    if (clamp_s || clamp_t)
        clamp_cut(v, n, clamp_s ? 0 : 1);
    else
        fan(v, n);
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
    const char *b = getenv("DGL_VIRGE_BLEND"), *l = getenv("DGL_VIRGE_LOD");
    blend_skip = b && !strcmp(b, "skip");
    lod_host = l && !strcmp(l, "host");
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
    c->fog_coord = 1;                           /* (GL_EXT_fog_coord: a factor a vertex from eye_d) */
    c->q_rhw = 1;                               /* (texq.c: q in the 1/w the engine interpolates by, project_q) */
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
    if (x->c[K_PLAIN].made ? x->c[K_PLAIN].fmt == VIRGE_TEX_ARGB4444 : x->graded)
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
    white_make();
}

static void stats(dgl_be_stats *s)
{
    memset(s, 0, sizeof *s);
    s->tris = tris;
    s->mem_used = dgl_vram_used();
    (void)lines_, (void)points_, (void)uploads_, (void)evicts_, (void)dropped_nf, (void)pieces_;
}

/* (D10) The window's depths, GL's rows up (glReadPixels of GL_DEPTH_COMPONENT, depth copies: conform t80): Z16 at the
 * device's z_off, rows top down at its pitch, over 65535; read through the window after a sync */
static DGL_COLD_ONCE void read_depth(int x, int y, int w, int h, float *out)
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

/* GL_DGL_texture_env_exact (backend.h's env_exact): the one unit's environment as validate draws it, as far as it can
 * be told before drawing. A texture is opaque by its format (RGB or luminance texels), or where prepare's copy is the
 * one validate draws and every texel's alpha in it is 1 (a palette's never: its colours may change). REPLACE exact
 * (an alpha texture's REPLACE as MODULATE by its white texels); MODULATE exact for an opaque texture alone: its alpha,
 * the texel's times the vertex's, is drawn as the texel's alone (the engine takes one of the two); DECAL of a texture
 * with alpha in two passes, exact, but the texel alone where blending, fog or the alpha test needs the one pass
 * (validate's decal2; an opaque texture's exact anyway); GL_BLEND as MODULATE by the texel's inverted copy, exact for a
 * black environment colour and an opaque texture with colour (an alpha texture's white copy inverts to black; an
 * intensity texture's alpha modulated, not blended; a texture with alpha, MODULATE's alpha). */
static DGL_COLD_ONCE int env_exact(int unit)
{
    const dgl_texture *t = dgl_unit_texture(unit);
    const dgl_texenv *e = dgl_tex_env(unit);
    const vtex *x = t ? (const vtex *)t->be : NULL;
    const int ifc = t ? t->level[0].ifc : DGL_IF_RGBA;
    const int opaque = ifc == DGL_IF_RGB || ifc == DGL_IF_LUMINANCE || (x && !t->dirty && !x->pal && !x->has_alpha);
    if (e->mode == GL_DECAL)
        return opaque || !(dgl_gl.blend || dgl_gl.fog || (dgl_gl.alpha_test && dgl_gl.alpha_func != GL_ALWAYS));
    if (e->mode == GL_BLEND)
        return opaque && e->color[0] == 0 && e->color[1] == 0 && e->color[2] == 0 && ifc != DGL_IF_ALPHA &&
               ifc != DGL_IF_INTENSITY;
    return e->mode == GL_REPLACE || (e->mode == GL_MODULATE && opaque);
}

const dgl_backend dgl_virge_backend = {
    .name = "s3",
    .env_exact = env_exact,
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
