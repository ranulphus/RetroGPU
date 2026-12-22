/* backend.c - DOS-GL's drawing back end on the NV30 family (backend.h; RetroGPU's docs/nv30.md, the FX plan's FX4): GL's
 * drawing on the TNT2 device (hal/src/rg/nvidia.c, arch 30: bench G's GeForce FX 5200, NV34) through Rankine, its 3D
 * class (hal/src/nvidia/rankine.c), from the ring the TNT2 layer feeds. Made from the R300's back end (backend/r300),
 * as Rankine is fragment programs like the R300: the same description of GL's texture environments
 * (tnt2_rankine_fprog_gl turns it into an NV30 program).
 *
 * The work is GL's: clip-space vertices clipped (the shared clipper, a guard band), projected, culled and offset by
 * the CPU, then sent inline (VERTEX_DATA) as window coordinates with the clip w as the position's fourth component
 * (DRK2: the chip interpolates every varying with perspective from it), the colour, each unit's s and t, the fog
 * set; batched until the state changes. The fragment programs kept in a few slots of video memory by their
 * description, made once each. Textures swizzled (the TNT2 layer's loader; bytes and pairs swizzled here) in the
 * chip's formats by GL's internal format, as the R300's back end chooses them; S3TC from the program's blocks
 * (linear); levels one after another (Mesa's nv30_miptree.c). Clears by Rankine's clear (sent twice; it ignores the
 * colour mask, DRK2: a masked colour clear is drawn).
 *
 * Sub-images of single-level textures written in place after a sync (the unit's state sent again: Mesa's way).
 *
 * Not yet (said once, DGL-WARN): textures not a power of two or over 2048; the second unit alone (drawn on the first's
 * slot). */
#include "../backend.h"
#include "../../dgl/dgl.h"
#include "../../gl/gl_draw.h"
#include "../mga/vram.h"
#include "../mga/kcache.h"
#include "rg/nvidia_dev.h"
#include "nvidia/tnt2.h"
#include "nvidia/nv40vp.h"
#include "nvidia/nvfp.h"
#include "../../gl/gl_prog.h"
#include "../../gl/progparse.h"
#include "mga/prof.h"
#include "mga/fp.h"
#include "mga/sys.h"
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* (D10b, gap 3) the image units programs get: 16 on the NV40 (Mesa's contiguous unit methods for 8-15, which rnndb
 * doesn't document, proven on the 7600 GT), 8 on the NV30 until proven; DGL_NV_UNITS=8 or 16 to choose */
static int nv_units = 8;
static int nv_units_set;
/* (D10b) the image units programs get: 16, or DGL_NV_UNITS=8; set at the first need, caps() or install() whichever
 * comes first (the front end caches the caps it reads at a context's start, which may be before install) */
static void nv_units_init(void)
{
    const char *u;
    if (nv_units_set)
        return;
    u = getenv("DGL_NV_UNITS");
    nv_units = u ? (atoi(u) == 16 ? 16 : 8) : 16;
    nv_units_set = 1;
}


#define GUARD 2.0f                      /* NDC units either side: the clipper's planes beyond the viewport */
/* (D7-D9's paths after the fixed function's hot code: .text.unlikely, which the linker places after all .text) */
#define D79 __attribute__((cold))
#define BATCH_VERTS 1536                /* vertices kept before they go (a multiple of 3) */
#define MAX_FLOATS 20                   /* a vertex's floats at most: position, colour, two sets, fog */

typedef struct {
    uint32_t block;                     /* the heap's block */
    uint32_t base;                      /* level 0's offset (256-byte aligned); the rest after it, one after another */
    int      levels, w, h, lw, lh, family;
    int      fmt, cpp;                  /* TNT2_RK_*, its bytes a texel (DXT: 0) */
    unsigned stamp;
    unsigned palgen;                    /* colour-index levels: the palette's generation expanded through */
    const dgl_palette *pal;
    int      drawn;                     /* (D10) drawn into by the card (a framebuffer object's): GL's copy older; D10b:
                                         * drawnl[face]'s bit l the levels so */
    uint16_t drawnl[6];
    int      pitch;                     /* (D10b) bytes a row where pitch-linear (NPOT on the NV40, rectangles), else 0 */
    int      rect, cube;                /* (D10b) a rectangle texture (texel coordinates); a cube map (six faces) */
    uint32_t layer;                     /* (D10b) a cube face's bytes (its levels; 128-aligned, Mesa's) */
    uint32_t mark;                      /* (tex_sub) the stream's place after the last draw that could read it: taken
                                         * when it left a unit (unit_leaves) */
    int      held;                      /* (tex_sub) on a unit since it was made (else no draw has read it) */
    int      target;                    /* (tex_sub) drawn into by the card at some time (a framebuffer object's) */
} xtex;

static unsigned stamp;
static uint32_t tris, lines_, points_;
static int warned[16];

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        DGL_WARN("DGL-WARN nv30: %s", what);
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
        return TNT2_FAM_RGB;
    case DGL_IF_ALPHA:
        return TNT2_FAM_ALPHA;
    case DGL_IF_INTENSITY:
        return TNT2_FAM_INT;
    default:
        return TNT2_FAM_RGBA;
    }
}

/* The chip's format for a level (a palette's: ARGB8888). */
static int chip_format(const dgl_level *l, int pal)
{
    if (pal)
        return TNT2_RK_8888;
    switch (l->ifc) {
    case DGL_IF_RGB5_A1: return TNT2_RK_1555;
    case DGL_IF_RGB:
        return rg_tnt2.bpp == 32 || l->ifmt == GL_RGB8 || l->ifmt == GL_RGB10 || l->ifmt == GL_RGB12 ||
               l->ifmt == GL_RGB16 ? TNT2_RK_X888 : TNT2_RK_565;
    case DGL_IF_RGBA: return l->ifmt == GL_RGBA4 || l->ifmt == GL_RGBA2 ? TNT2_RK_4444 : TNT2_RK_8888;
    case DGL_IF_LUMINANCE: return TNT2_RK_L8;
    case DGL_IF_INTENSITY: return TNT2_RK_I8;
    case DGL_IF_ALPHA: return TNT2_RK_A8;
    case DGL_IF_LUMINANCE_ALPHA: return TNT2_RK_L8A8;
    case DGL_IF_DEPTH: return dgl_depth_bits(l->ifmt) == 16 ? TNT2_RK_Z16 : TNT2_RK_Z24;   /* (D10) */
    default: return TNT2_RK_8888;
    }
}

static int is_dxt(int fmt) { return fmt >= TNT2_RK_DXT1 && fmt <= TNT2_RK_DXT5; }

/* bytes a texel (DXT: 0) */
static int cpp_of(int fmt)
{
    return is_dxt(fmt) ? 0 : fmt == TNT2_RK_8888 || fmt == TNT2_RK_X888 || fmt == TNT2_RK_Z24 ? 4
         : fmt == TNT2_RK_L8 || fmt == TNT2_RK_I8 || fmt == TNT2_RK_A8 ? 1 : 2;
}

static uint32_t level_bytes(int fmt, int w, int h)
{
    if (is_dxt(fmt))
        return (uint32_t)((w + 3) / 4) * (uint32_t)((h + 3) / 4) * (fmt == TNT2_RK_DXT1 || fmt == TNT2_RK_DXT1A ? 8u : 16u);
    return (uint32_t)w * (uint32_t)h * (uint32_t)cpp_of(fmt);
}

/* the swizzled index of x, y in a 2^lw x 2^lh level (the TNT2 layer's loader's layout, Mesa's nv30_transfer.c's) */
static uint32_t swz(int x, int y, int lw, int lh)
{
    int k = lw < lh ? lw : lh, i;
    uint32_t v = ((uint32_t)(x >> k) << (2 * k)) | ((uint32_t)(y >> k) << (2 * k));
    for (i = 0; i < k; i++)
        v |= (((uint32_t)x >> i) & 1u) << (2 * i) | (((uint32_t)y >> i) & 1u) << (2 * i + 1);
    return v;
}

static const xtex *cur_tx[2];           /* the copies the state sent draws with */
static void flush(void);
static void readback(dgl_texture *t);

/* (tex_sub, 2026-12-18) The textures on the chip's units as the stream has them, each sent by unit_tex: a texture
 * leaving its unit takes the stream's place then as its mark (the draws that read it are all before). An entry may
 * name a texture the unit no longer has (a path that sets a unit itself, which goes through unit_leaves where it can):
 * that one only waits longer. */
static xtex *hw_tex[16];

static void unit_leaves(int hw)
{
    if (hw_tex[hw]) {
        hw_tex[hw]->mark = tnt2_mark();
        hw_tex[hw] = NULL;
    }
}

static void unit_holds(int hw, xtex *x)
{
    if (hw_tex[hw] != x) {
        unit_leaves(hw);
        hw_tex[hw] = x;
        x->held = 1;
    }
}

static void unit_off(int hw)
{
    unit_leaves(hw);
    tnt2_rankine_unit_off(hw);
}

/* a copy that goes (freed): no unit's entry names it */
static void units_forget(const xtex *x)
{
    int u;
    for (u = 0; u < 16; u++)
        if (hw_tex[u] == x)
            hw_tex[u] = NULL;
}

static int unit_has(const xtex *x)
{
    int u;
    for (u = 0; u < 16; u++)
        if (hw_tex[u] == x)
            return 1;
    return 0;
}

static void tex_drop(dgl_texture *t)
{
    xtex *x = (xtex *)t->be;
    if (x == cur_tx[0]) cur_tx[0] = NULL;
    if (x == cur_tx[1]) cur_tx[1] = NULL;
    if (x)
        units_forget(x);
    if (x && x->drawn)
        readback(t);                            /* (D10: what the card drew kept before its copy goes) */
    if (x) {
        if (dgl_vram_retire(x->block) != 0) {   /* (drawing queued may still read it: free after the next sync) */
            flush();
            tnt2_sync(1000000);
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
            tnt2_sync(1000000);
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
    return f == GL_COMPRESSED_RGB_S3TC_DXT1_EXT ? TNT2_RK_DXT1 : f == GL_COMPRESSED_RGBA_S3TC_DXT1_EXT ? TNT2_RK_DXT1A
         : f == GL_COMPRESSED_RGBA_S3TC_DXT3_EXT ? TNT2_RK_DXT3 : TNT2_RK_DXT5;
}

/* A level into VRAM at off, swizzled in the chip's format (DXT's blocks as they are, linear). */
/* (D10b) a texel's index in a level: swizzled, or pitch-linear by pt texels a row */
#define WL_AT(x, y) (pt ? (uint32_t)(y) * (uint32_t)pt + (uint32_t)(x) : swz(x, y, lw, lh))
static void write_level(uint32_t off, const dgl_level *l, const dgl_palette *pal, int fmt, int lw, int lh, int pt)
{
    const uint8_t *src = l->rgba;
    uint8_t *expanded = NULL;
    int x, y;
    if (is_dxt(fmt)) {                                  /* (the program's blocks, linear) */
        memcpy((void *)(tnt2_fb + off), l->comp, level_bytes(fmt, l->w, l->h));
        return;
    }
    if (pal) {
        int k;
        if (!(expanded = (uint8_t *)malloc((size_t)l->w * (size_t)l->h * 4u)))
            return;
        for (k = 0; k < l->w * l->h; k++)
            memcpy(expanded + 4 * k, dgl_palette_texel(pal, l->idx[k]), 4);
        src = expanded;
    }
    switch (fmt) {
    case TNT2_RK_Z24: {                                 /* (D10: GL's 32-bit depths as Z24S8, the depth in bits 8-31) */
        volatile uint32_t *d = (volatile uint32_t *)(tnt2_fb + off);
        const uint32_t *s = (const uint32_t *)(const void *)src;
        for (y = 0; y < l->h; y++)
            for (x = 0; x < l->w; x++)
                d[WL_AT(x, y)] = (s[y * l->w + x] & 0xffffff00u) | (l->stc ? l->stc[y * l->w + x] : 0u);
        break;
    }
    case TNT2_RK_Z16: {
        volatile uint16_t *d = (volatile uint16_t *)(tnt2_fb + off);
        const uint32_t *s = (const uint32_t *)(const void *)src;
        for (y = 0; y < l->h; y++)
            for (x = 0; x < l->w; x++)
                d[WL_AT(x, y)] = (uint16_t)(s[y * l->w + x] >> 16);
        break;
    }
    case TNT2_RK_L8: case TNT2_RK_I8: case TNT2_RK_A8: {
        volatile uint8_t *d = tnt2_fb + off;
        const int c = fmt == TNT2_RK_A8 ? 3 : 0;
        for (y = 0; y < l->h; y++)
            for (x = 0; x < l->w; x++)
                d[WL_AT(x, y)] = src[4 * (y * l->w + x) + c];
        break;
    }
    case TNT2_RK_L8A8: {
        volatile uint16_t *d = (volatile uint16_t *)(tnt2_fb + off);
        for (y = 0; y < l->h; y++)
            for (x = 0; x < l->w; x++) {
                const uint8_t *q = src + 4 * (y * l->w + x);
                d[WL_AT(x, y)] = (uint16_t)(q[0] | q[3] << 8);
            }
        break;
    }
    default: {
        const uint8_t *lv[1];
        if (pt) {                                       /* (D10b: pitch-linear, rounded as the HAL's q_tables) */
            for (y = 0; y < l->h; y++)
                for (x = 0; x < l->w; x++) {
                    const uint8_t *q = src + 4 * (y * l->w + x);
                    const unsigned r5 = (q[0] * 31u + 127u) / 255u, g5 = (q[1] * 31u + 127u) / 255u,
                                   b5 = (q[2] * 31u + 127u) / 255u;
                    if (fmt == TNT2_RK_565)
                        ((volatile uint16_t *)(tnt2_fb + off))[WL_AT(x, y)] =
                            (uint16_t)(r5 << 11 | ((q[1] * 63u + 127u) / 255u) << 5 | b5);
                    else if (fmt == TNT2_RK_1555)
                        ((volatile uint16_t *)(tnt2_fb + off))[WL_AT(x, y)] =
                            (uint16_t)((q[3] >> 7) << 15 | r5 << 10 | g5 << 5 | b5);
                    else if (fmt == TNT2_RK_4444)
                        ((volatile uint16_t *)(tnt2_fb + off))[WL_AT(x, y)] =
                            (uint16_t)(((q[3] * 15u + 127u) / 255u) << 12 | ((q[0] * 15u + 127u) / 255u) << 8 |
                                       ((q[1] * 15u + 127u) / 255u) << 4 | ((q[2] * 15u + 127u) / 255u));
                    else
                        ((volatile uint32_t *)(tnt2_fb + off))[WL_AT(x, y)] =
                            (uint32_t)q[3] << 24 | (uint32_t)q[0] << 16 | (uint32_t)q[1] << 8 | q[2];
                }
            break;
        }
        lv[0] = src;
        tnt2_tex_load_rgba8(off, fmt == TNT2_RK_565 ? TNT2_TEX_R5G6B5 : fmt == TNT2_RK_1555 ? TNT2_TEX_A1R5G5B5
                            : fmt == TNT2_RK_4444 ? TNT2_TEX_A4R4G4B4 : TNT2_TEX_A8R8G8B8, lw, lh, 1, lv);
        break;
    }
    }
    free(expanded);
}

/* (D10) A swizzled level the card drew into, read back into GL's copy (RGBA8, or 32-bit depths), rows in GL's order
 * (a framebuffer object's are drawn so): the engine idle first. */
static void read_level(uint32_t off, int fmt, int lw, int lh, int w, int h, unsigned char *dst, int pt,
                       unsigned char *stc)
{
    int x, y;
    flush();
    tnt2_sync(1000000);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            const uint32_t i = pt ? (uint32_t)y * (uint32_t)pt + (uint32_t)x : swz(x, y, lw, lh);
            if (stc && fmt == TNT2_RK_Z24)      /* (D10b: a packed image's stencil, Z24S8's low byte) */
                stc[(size_t)y * w + x] = (unsigned char)((const volatile uint32_t *)(tnt2_fb + off))[i];
            unsigned char *p = dst + ((size_t)y * w + x) * 4;
            switch (fmt) {
            case TNT2_RK_Z24: {
                uint32_t d = ((const volatile uint32_t *)(tnt2_fb + off))[i] >> 8;
                *(uint32_t *)(void *)p = d << 8 | d >> 16;
                break;
            }
            case TNT2_RK_Z16:
                *(uint32_t *)(void *)p = ((const volatile uint16_t *)(tnt2_fb + off))[i] * 0x10001u;
                break;
            case TNT2_RK_565: {
                unsigned v = ((const volatile uint16_t *)(tnt2_fb + off))[i];
                p[0] = (unsigned char)((v >> 11) << 3 | (v >> 13)), p[1] = (unsigned char)(((v >> 5) & 63) << 2 | ((v >> 9) & 3));
                p[2] = (unsigned char)((v & 31) << 3 | ((v >> 2) & 7)), p[3] = 255;
                break;
            }
            default: {                          /* (A8R8G8B8, X8R8G8B8) */
                uint32_t v = ((const volatile uint32_t *)(tnt2_fb + off))[i];
                p[0] = (unsigned char)(v >> 16), p[1] = (unsigned char)(v >> 8), p[2] = (unsigned char)v;
                p[3] = fmt == TNT2_RK_X888 ? 255 : (unsigned char)(v >> 24);
                break;
            }
            }
        }
}

/* (D10) A texture the card drew into: its level 0 into GL's copy, which is then the newer again. */
/* (D10b) level l of face f: its offset (the layout's: swizzled levels packed, pitch-linear ones a pitch a row, cube
 * faces a layer apart) */
static uint32_t lvl_off(const xtex *x, int f, int l)
{
    uint32_t o = x->base + (uint32_t)f * x->layer;
    int k;
    for (k = 0; k < l; k++) {
        const int w = x->w >> k ? x->w >> k : 1, h = x->h >> k ? x->h >> k : 1;
        o += x->pitch ? (uint32_t)x->pitch * (uint32_t)h : level_bytes(x->fmt, w, h);
    }
    return o;
}

/* (D10b) one level of one face the card drew into, into GL's copy */
static void readback_one(dgl_texture *t, int f, int l)
{
    xtex *x = (xtex *)t->be;
    dgl_level *L;
    int w, h;
    if (!x || !(x->drawnl[f] >> l & 1u))
        return;
    x->drawnl[f] &= (uint16_t)~(1u << l);
    L = DGL_FACE_LEVEL(t, f, l);
    w = x->w >> l ? x->w >> l : 1, h = x->h >> l ? x->h >> l : 1;
    if (!L->rgba || L->w != w || L->h != h)
        return;
    read_level(lvl_off(x, f, l), x->fmt, x->lw > l ? x->lw - l : 0, x->lh > l ? x->lh - l : 0, w, h, L->rgba,
               x->pitch ? x->pitch / x->cpp : 0, L->stc);
}

/* (D10) A texture the card drew into: its levels (D10b: every one drawn, every face) into GL's copy. */
static void readback(dgl_texture *t)
{
    xtex *x = (xtex *)t->be;
    int f, l;
    if (!x || !x->drawn)
        return;
    x->drawn = 0;
    for (f = 0; f < 6; f++)
        for (l = 0; x->drawnl[f] && l < 16; l++)
            readback_one(t, f, l);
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
    int rect, cube, pot, linear, pitch = 0, f;
    uint32_t layer = 0;
    if (x && !t->dirty && (!pal || (x->pal == pal && x->palgen == pal->gen))) {
        x->stamp = ++stamp;
        return x;
    }
    if (!l0->rgba && !l0->idx)
        return NULL;
    if (x && x->drawn)
        readback(t);                            /* (D10: drawn into, then made again: the card's texels kept) */
    lw = log2_of(l0->w), lh = log2_of(l0->h);
    rect = t->target == GL_TEXTURE_RECTANGLE_ARB, cube = t->target == GL_TEXTURE_CUBE_MAP_ARB;
    pot = (1 << lw) == l0->w && (1 << lh) == l0->h;
    if (l0->w > 2048 || l0->h > 2048 || (!pot && !rect && tnt2.arch != 40) || (cube && (!pot || !t->faces))) {
        warn_once(2, "a texture larger than 2048, or not a power of two on the NV30 (but a rectangle): drawn untextured");
        return NULL;
    }
    linear = rect || !pot;                      /* (D10b: pitch-linear, Mesa's nv30_miptree.c; else swizzled) */
    family = pal ? (pal->opaque ? TNT2_FAM_RGB : TNT2_FAM_RGBA) : family_of(l0);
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
    if (rect)
        n = 1;                                  /* (a rectangle: level 0 only) */
    for (f = 1; cube && f < 6; f++) {           /* (a cube map: as many levels as every face has) */
        int k;
        for (k = 0; k < n && DGL_LEVEL_DEFINED(DGL_FACE_LEVEL(t, f, k)); k++)
            ;
        n = k;
    }
    if (!n)
        return NULL;
    fmt = pal ? -1 : dxt_format(t, n);
    if (fmt < 0)
        fmt = chip_format(l0, pal != NULL);
    else {
        static int said;
        if (!said++)
            DGL_WARN("DGL-NV30 S3TC textures drawn from their blocks (the first: DXT%d, %dx%d, %d levels)",
                     fmt <= TNT2_RK_DXT1A ? 1 : fmt == TNT2_RK_DXT3 ? 3 : 5, l0->w, l0->h, n);
    }
    cpp = cpp_of(fmt);
    if (linear && (is_dxt(fmt) || (tnt2.arch != 40 && (fmt == TNT2_RK_Z16 || fmt == TNT2_RK_Z24)) ||
                   (rect && !tnt2_rankine_rect_ok(fmt)))) {
        warn_once(3, "a compressed or depth texture of any size or as a rectangle: drawn untextured");
        return NULL;
    }
    if (linear) {                               /* (one pitch for every level, 64-byte aligned: Mesa's) */
        pitch = (l0->w * cpp + 63) & ~63;
        for (size = 0, i = 0; i < n; i++)
            size += (uint32_t)pitch * (uint32_t)t->level[i].h;
    } else {
        for (size = 0, i = 0; i < n; i++)
            size += level_bytes(fmt, t->level[i].w, t->level[i].h);
        if (cube)
            layer = (size + 127u) & ~127u, size = 6u * layer;
    }
    {
        /* Made again (its levels or palette changed): into a new block, the old one retired until the next sync. */
        xtex *old = (xtex *)t->be;
        uint32_t oldblock = old ? old->block : 0;
        t->be = NULL;
        if (old == cur_tx[0]) cur_tx[0] = NULL;
        if (old == cur_tx[1]) cur_tx[1] = NULL;
        if (old)
            units_forget(old);
        free(old);
        x = (xtex *)calloc(1, sizeof *x);
        if (!x || room(size + 256u, &x->block, t) != 0) {
            free(x);
            if (old) {
                flush();
                tnt2_sync(1000000);
                dgl_vram_free(oldblock);
            }
            warn_once(1, "out of texture memory: a texture drawn untextured");
            return NULL;
        }
        if (old && dgl_vram_retire(oldblock) != 0) {
            flush();
            tnt2_sync(1000000);
            dgl_vram_sync_done();
            dgl_vram_free(oldblock);
        }
    }
    o = (x->block + 255u) & ~255u;
    /* (the engine idle before the CPU writes its memory) */
    flush();
    tnt2_sync(1000000);
    x->base = o;
    for (f = 0; f < (cube ? 6 : 1); f++) {
        o = x->base + (uint32_t)f * layer;
        for (i = 0; i < n; i++) {
            const dgl_level *L = DGL_FACE_LEVEL(t, f, i);
            write_level(o, L, pal, fmt, lw > i ? lw - i : 0, lh > i ? lh - i : 0, linear ? pitch / cpp : 0);
            o += linear ? (uint32_t)pitch * (uint32_t)L->h : level_bytes(fmt, L->w, L->h);
        }
    }
    (void)tnt2_fb[x->base];
    x->levels = n;
    x->w = l0->w, x->h = l0->h, x->lw = lw, x->lh = lh, x->family = family, x->fmt = fmt, x->cpp = cpp;
    x->pitch = linear ? pitch : 0, x->rect = rect, x->cube = cube, x->layer = layer;
    x->stamp = ++stamp;
    x->pal = pal;
    x->palgen = pal ? pal->gen : 0;
    t->be = x;
    t->dirty = 0;
    dgl_texc.uploads++;
    dgl_texc.upload_bytes += size;
    return x;
}

/* ---- Framebuffer objects (D10, gl/docs/dx9.md) ------------------------------------------------------------- */

/* A renderbuffer's surface on the card (swizzled, power-of-two sizes), found by GL's copy of it (dgl_image.mem). */
typedef struct { const void *mem; uint32_t block, base; int w, h, lw, lh, fmt, drawn, pitch, ms; } rbsurf;   /* (D10b:
                                         * pitch-linear where its size isn't a power of two or multisampled (ms 2 or 4:
                                         * the window's layout, twice as wide, 4x twice as high too), else swizzled, 0) */
static int ms_fbo_ctl;                  /* (D10b) the multisample control left on by a multisampled framebuffer */

/* (D10b) an attachment's samples on the card: 0, 2 or 4 */
static int image_ms(const dgl_image *im) { return im->tex || im->samples <= 0 ? 0 : im->samples > 2 ? 4 : 2; }
#define RBS 16
static rbsurf rbs[RBS];

static int rb_format(const dgl_image *im)
{
    if (im->kind == DGL_IMG_DEPTH)
        return dgl_depth_bits(im->ifmt) == 16 ? TNT2_RK_Z16 : TNT2_RK_Z24;
    return im->ifmt == GL_RGB5 || im->ifmt == GL_RGB4 || im->ifmt == GL_R3_G3_B2 ? TNT2_RK_565 : TNT2_RK_8888;
}

static int pot(int v) { return v > 0 && !(v & (v - 1)) && v <= 2048; }

/* The card's format for an attachment (TNT2_RK_*), -1 where it can't be drawn into: colour 8888, X888 or 565,
 * depth Z16 or Z24; power-of-two sizes (swizzled targets). */
static int image_format(const dgl_image *im)
{
    int f;
    if (im->w > 2048 || im->h > 2048)           /* (D10b: any size; a power of two swizzled, else pitch-linear) */
        return -1;
    f = im->tex ? chip_format(&im->tex->level[im->level], 0) : rb_format(im);
    if (im->kind == DGL_IMG_COLOR)
        return f == TNT2_RK_8888 || f == TNT2_RK_X888 || f == TNT2_RK_565 ? f : -1;
    return f == TNT2_RK_Z16 || f == TNT2_RK_Z24 ? f : -1;
}

static int image_surface(const dgl_image *im, uint32_t *off, int *fmt, int mark, int *pitch);
static int nv_d10b(void);

static int fbo_check(const dgl_fbo_target *t)
{
    int cf = t->color.kind ? image_format(&t->color) : -2, zf = t->depth.kind ? image_format(&t->depth) : -2;
    uint32_t o;
    int f, cp = -1, zp = -1;
    if ((tnt2.arch != 40 && !nv_d10b()) || cf == -1 || zf == -1)
        return 0;                               /* (D10b: the NV30's with nv_d10b, DGL_NV30_D10B=0 off) */
    if (tnt2.arch != 40 && (t->color.samples || t->depth.samples))
        return 0;
    if ((t->color.kind && image_surface(&t->color, &o, &f, 0, &cp) != 0) ||
        (t->depth.kind && image_surface(&t->depth, &o, &f, 0, &zp) != 0))
        return 0;                               /* (D10b: a level or face whose offset the target can't take) */
    if (cp >= 0 && zp >= 0 && (cp != 0) != (zp != 0))
        return 0;                               /* (colour and depth both swizzled or both pitch-linear: Mesa's) */
    if (t->stencil.kind && zf != TNT2_RK_Z24)
        return 0;                               /* (a stencil: depth's own Z24S8) */
    if (cf >= 0 && zf >= 0 && (cpp_of(cf) == 4) != (zf == TNT2_RK_Z24))
        return 0;                               /* (colour and depth of one class: Mesa's nv30_state.c) */
    return 1;
}

static rbsurf *rb_surface(const dgl_image *im)
{
    int i, free_at = -1, fmt = rb_format(im);
    rbsurf *s;
    for (i = 0; i < RBS; i++) {
        if (rbs[i].mem == im->mem && rbs[i].w == im->w && rbs[i].h == im->h && rbs[i].fmt == fmt &&
            rbs[i].ms == image_ms(im))
            return &rbs[i];
        if (!rbs[i].mem && free_at < 0)
            free_at = i;
    }
    if (free_at < 0)
        return NULL;
    s = &rbs[free_at];
    s->ms = image_ms(im);
    s->pitch = pot(im->w) && pot(im->h) && !s->ms ? 0 : (im->w * (s->ms ? 2 : 1) * cpp_of(fmt) + 63) & ~63;
    if (room((s->pitch ? (uint32_t)s->pitch * (uint32_t)(im->h * (s->ms == 4 ? 2 : 1)) : level_bytes(fmt, im->w, im->h))
             + 256u, &s->block, NULL) != 0)
        return NULL;
    s->mem = im->mem, s->w = im->w, s->h = im->h, s->fmt = fmt, s->drawn = 0;
    s->lw = log2_of(im->w), s->lh = log2_of(im->h);
    s->base = (s->block + 255u) & ~255u;
    return s;
}

static void fbo_free(const void *mem)
{
    int i;
    for (i = 0; i < RBS; i++)
        if (mem && rbs[i].mem == mem) {
            if (dgl_vram_retire(rbs[i].block) != 0) {
                flush();
                tnt2_sync(1000000);
                dgl_vram_sync_done();
                dgl_vram_free(rbs[i].block);
            }
            memset(&rbs[i], 0, sizeof rbs[i]);
        }
}

/* An image's surface (its offset and format) for the target: a texture's copy made where needed. 0, -1 none. */
static int image_surface(const dgl_image *im, uint32_t *off, int *fmt, int mark, int *pitch)
{
    if (im->tex) {
        xtex *x = prepare(im->tex);
        uint32_t o;
        if (!x || (x->fmt != TNT2_RK_8888 && x->fmt != TNT2_RK_X888 && x->fmt != TNT2_RK_565 &&
                   x->fmt != TNT2_RK_Z16 && x->fmt != TNT2_RK_Z24) || im->level >= x->levels ||
            ((o = lvl_off(x, im->face, im->level)) & 63u))
            return -1;                          /* (D10b: swizzled levels and faces whose offsets the target takes) */
        if (mark) {                             /* (from now its texels are the card's: readback before GL reads) */
            x->drawn = 1;
            x->target = 1;
            x->drawnl[im->face] |= (uint16_t)(1u << im->level);
        }
        *off = o, *fmt = x->fmt, *pitch = x->pitch;
        return 0;
    } else {
        rbsurf *s = rb_surface(im);
        if (!s)
            return -1;
        if (mark)
            s->drawn = 1;
        *pitch = s->pitch;
        *off = s->base, *fmt = s->fmt;
        return 0;
    }
}

/* (D10b) a multisampled renderbuffer into GL's copy: colour the samples' average (2x: the pair across; 4x: the 2x2
 * block), depth and stencil the first sample's */
static void read_ms(const rbsurf *r, unsigned char *dst, unsigned char *stc)
{
    const int sy = r->ms == 4 ? 2 : 1, n = r->ms, cpp = cpp_of(r->fmt);
    int x, y, k;
    flush();
    tnt2_sync(1000000);
    for (y = 0; y < r->h; y++)
        for (x = 0; x < r->w; x++) {
            unsigned char *p = dst + ((size_t)y * r->w + x) * 4;
            const volatile unsigned char *row = tnt2_fb + r->base + (size_t)(y * sy) * (size_t)r->pitch;
            if (r->fmt == TNT2_RK_Z24 || r->fmt == TNT2_RK_Z16) {
                if (r->fmt == TNT2_RK_Z24) {
                    const uint32_t v = ((const volatile uint32_t *)(const volatile void *)row)[x * 2], d = v >> 8;
                    *(uint32_t *)(void *)p = d << 8 | d >> 16;
                    if (stc)
                        stc[(size_t)y * r->w + x] = (unsigned char)v;
                } else
                    *(uint32_t *)(void *)p = ((const volatile uint16_t *)(const volatile void *)row)[x * 2] * 0x10001u;
                continue;
            }
            {
                unsigned sum[4] = { 0, 0, 0, 0 };
                for (k = 0; k < n; k++) {
                    const volatile unsigned char *q = row + (size_t)(k >> 1) * (size_t)r->pitch + (size_t)(x * 2 + (k & 1)) * cpp;
                    if (r->fmt == TNT2_RK_565) {
                        const unsigned v = *(const volatile uint16_t *)(const volatile void *)q;
                        sum[0] += (v >> 11) << 3 | (v >> 13), sum[1] += ((v >> 5) & 63) << 2 | ((v >> 9) & 3);
                        sum[2] += (v & 31) << 3 | ((v >> 2) & 7), sum[3] += 255;
                    } else {
                        const uint32_t v = *(const volatile uint32_t *)(const volatile void *)q;
                        sum[0] += (v >> 16) & 255, sum[1] += (v >> 8) & 255, sum[2] += v & 255;
                        sum[3] += r->fmt == TNT2_RK_X888 ? 255u : v >> 24;
                    }
                }
                for (k = 0; k < 4; k++)
                    p[k] = (unsigned char)((sum[k] + (unsigned)n / 2) / (unsigned)n);
            }
        }
}

static void fbo_readback(const dgl_image *im)
{
    int i;
    if (im->tex) {
        readback(im->tex);
        return;
    }
    for (i = 0; i < RBS; i++)
        if (rbs[i].mem && rbs[i].mem == im->mem && rbs[i].drawn && rbs[i].ms) {
            read_ms(&rbs[i], (unsigned char *)im->mem, im->stencil);
            rbs[i].drawn = 0;
        } else if (rbs[i].mem && rbs[i].mem == im->mem && rbs[i].drawn) {
            read_level(rbs[i].base, rbs[i].fmt, rbs[i].lw, rbs[i].lh, rbs[i].w, rbs[i].h, (unsigned char *)im->mem,
                       rbs[i].pitch ? rbs[i].pitch / cpp_of(rbs[i].fmt) : 0, im->stencil);
            rbs[i].drawn = 0;
        }
}

static void tex_readback(dgl_texture *t, int face, int level)
{
    readback_one(t, face, level);
    {
        xtex *x = (xtex *)t->be;
        int f;
        if (x) {                                /* (none drawn left: the whole texture's flag down) */
            for (f = 0; f < 6 && !x->drawnl[f]; f++)
                ;
            if (f == 6)
                x->drawn = 0;
        }
    }
}

static void tex_change(dgl_texture *t) { readback(t); }   /* (GL's copy about to change: the card's texels first) */

/* (D10b) glBlitFramebufferEXT: the front end's resampled pixels written by the CPU straight into the card's memory, the
 * window's buffers (rows from the top) or the draw framebuffer's surfaces (GL's rows, swizzled or pitch-linear), in
 * their formats; the surfaces then the card's (drawn). */
static int blit(const dgl_fbo_target *src, const int s[4], const dgl_fbo_target *dst, const int d[4], GLbitfield mask,
                GLenum filter)
{
    int r[4], x, y, w, h, cfmt = 0, zfmt = 0, cp = 0, zp = 0, lw = 0, lh = 0, has_c = 0, has_z = 0;   /* (has_*: 565 is 0) */
    uint32_t coff = 0, zoff = 0;
    unsigned char *rgba, *stc;
    float *dep;
    GLenum e;
    (void)src;
    w = dst ? dst->width : rg_tnt2.width, h = dst ? dst->height : rg_tnt2.height;
    if ((e = dgl_blit_resample(s, d, mask, filter, w, h, r, &rgba, &dep, &stc)) != 0) {
        dgl_gl_error(e);
        return 1;
    }
    if (dst) {
        has_c = dst->draw_color && image_surface(&dst->color, &coff, &cfmt, 1, &cp) == 0;
        has_z = dst->depth.kind && image_surface(&dst->depth, &zoff, &zfmt, 1, &zp) == 0;
        lw = log2_of(w), lh = log2_of(h);
    } else {
        coff = rg_tnt2_color_off(dgl_ctx.draw_front), cfmt = rg_tnt2.bpp == 16 ? TNT2_RK_565 : TNT2_RK_X888;
        cp = rg_tnt2.pitch_bytes, has_c = 1;
        if (rg_tnt2.z_off)
            zoff = rg_tnt2.z_off, zfmt = rg_tnt2.depth_bits == 16 ? TNT2_RK_Z16 : TNT2_RK_Z24, zp = rg_tnt2.pitch_bytes,
            has_z = 1;
    }
    flush();
    tnt2_sync(1000000);
    for (y = r[1]; y < r[3]; y++)
        for (x = r[0]; x < r[2]; x++) {
            const size_t o = (size_t)(y - r[1]) * (r[2] - r[0]) + (x - r[0]);
            const int row = dst ? y : h - 1 - y;
            if (rgba && has_c) {
                const unsigned char *c = rgba + o * 4;
                const uint32_t i = cp ? (uint32_t)row * (uint32_t)(cp / cpp_of(cfmt)) + (uint32_t)x : swz(x, row, lw, lh);
                if (cfmt == TNT2_RK_565)
                    ((volatile uint16_t *)(tnt2_fb + coff))[i] =
                        (uint16_t)(((c[0] * 31u + 127u) / 255u) << 11 | ((c[1] * 63u + 127u) / 255u) << 5 |
                                   ((c[2] * 31u + 127u) / 255u));
                else
                    ((volatile uint32_t *)(tnt2_fb + coff))[i] =
                        (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            }
            if ((dep || stc) && has_z) {
                const uint32_t i = zp ? (uint32_t)row * (uint32_t)(zp / cpp_of(zfmt)) + (uint32_t)x : swz(x, row, lw, lh);
                if (zfmt == TNT2_RK_Z16) {
                    if (dep)
                        ((volatile uint16_t *)(tnt2_fb + zoff))[i] =
                            (uint16_t)((dep[o] < 0 ? 0 : dep[o] > 1 ? 1 : dep[o]) * 65535.0 + 0.5);
                } else {
                    volatile uint32_t *p = (volatile uint32_t *)(tnt2_fb + zoff) + i;
                    uint32_t v = *p;
                    if (dep)
                        v = (uint32_t)((dep[o] < 0 ? 0 : dep[o] > 1 ? 1 : dep[o]) * 16777215.0 + 0.5) << 8 | (v & 255u);
                    if (stc)
                        v = (v & 0xffffff00u) | stc[o];
                    *p = v;
                }
            }
        }
    free(rgba), free(dep), free(stc);
    return 1;
}

/* (D10) The window's depths (linear, Z16 or Z24S8 with the depth in bits 8-31), GL's rows up: depth copies and
 * glReadPixels. */
static void read_depth(int x, int y, int w, int h, float *out)
{
    int r, c;
    flush();
    tnt2_sync(1000000);
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            int sx = x + c, sy = rg_tnt2.height - 1 - (y + r);
            float v = 0;
            if (rg_tnt2.z_off && sx >= 0 && sy >= 0 && sx < rg_tnt2.width && sy < rg_tnt2.height) {
                const volatile uint8_t *row = tnt2_fb + rg_tnt2.z_off + (uint32_t)sy * (uint32_t)rg_tnt2.pitch_bytes;
                v = rg_tnt2.depth_bits == 24 ? (float)((((const volatile uint32_t *)row)[sx] >> 8) / 16777215.0)
                                             : (float)(((const volatile uint16_t *)row)[sx] / 65535.0);
            }
            out[(size_t)r * w + c] = v;
        }
}

/* ---- State ------------------------------------------------------------------ */

/* (depth, stencil and blending take GL's enums: Rankine's methods are numbered as GL's) */

static int env_of(const dgl_texenv *e)
{
    switch (e->mode) {
    case GL_REPLACE: return TNT2_ENV_REPLACE;
    case GL_DECAL: return TNT2_ENV_DECAL;
    case GL_BLEND: return TNT2_ENV_BLEND;
    case GL_ADD: return TNT2_ENV_ADD;
    case GL_COMBINE_ARB:
        return TNT2_ENV_COMBINE;
    default: return TNT2_ENV_MODULATE;
    }
}

static int unit_src[2];                 /* which GL unit's coordinates each stage's set carries */
static int nunits;

/* GL_COMBINE_ARB's state as the program generator takes it: the functions, scales and arguments (TEXTURE: the stage's
 * own texel; TEXTUREn: the stage drawing GL unit n, its own when none does). */
static void combine_of(tnt2_stage *s, const dgl_texenv *e, int self)
{
    int h, i;
    for (h = 0; h < 2; h++) {
        GLenum fn = h ? e->combine_alpha : e->combine_rgb;
        const GLenum *src = h ? e->src_alpha : e->src_rgb, *op = h ? e->op_alpha : e->op_rgb;
        switch (fn) {
        case GL_REPLACE: s->fn[h] = TNT2_CMB_REPLACE; break;
        case GL_ADD: s->fn[h] = TNT2_CMB_ADD; break;
        case GL_ADD_SIGNED_ARB: s->fn[h] = TNT2_CMB_ADD_SIGNED; break;
        case GL_INTERPOLATE_ARB: s->fn[h] = TNT2_CMB_INTERPOLATE; break;
        case GL_SUBTRACT_ARB: s->fn[h] = TNT2_CMB_SUBTRACT; break;
        case GL_MODULATE: s->fn[h] = TNT2_CMB_MODULATE; break;
        case GL_DOT3_RGB_ARB: s->fn[h] = h ? TNT2_CMB_MODULATE : TNT2_CMB_DOT3_RGB; break;
        case GL_DOT3_RGBA_ARB: s->fn[h] = h ? TNT2_CMB_MODULATE : TNT2_CMB_DOT3_RGBA; break;
        default:
            warn_once(6, "a GL_COMBINE_ARB function this back end doesn't know: drawn as GL_MODULATE");
            s->fn[h] = TNT2_CMB_MODULATE;
            break;
        }
        s->scale[h] = (int)((h ? e->alpha_scale : e->rgb_scale) + 0.5f);
        for (i = 0; i < 3; i++) {
            tnt2_arg *a = &s->arg[h][i];
            a->src = src[i] == GL_PREVIOUS_ARB ? TNT2_CSRC_PREVIOUS : src[i] == GL_PRIMARY_COLOR_ARB ? TNT2_CSRC_PRIMARY
                   : src[i] == GL_CONSTANT_ARB ? TNT2_CSRC_CONSTANT : -100;
            if (a->src == -100) {
                int k = src[i] >= GL_TEXTURE0_ARB && src[i] <= GL_TEXTURE1_ARB ? (int)(src[i] - GL_TEXTURE0_ARB) : -1, j;
                a->src = self;
                for (j = 0; j <= self && k >= 0; j++)
                    if (unit_src[j] == k)
                        a->src = j;
            }
            a->op = op[i] == GL_ONE_MINUS_SRC_COLOR ? TNT2_COP_ONE_MINUS_COLOR : op[i] == GL_SRC_ALPHA ? TNT2_COP_ALPHA
                  : op[i] == GL_ONE_MINUS_SRC_ALPHA ? TNT2_COP_ONE_MINUS_ALPHA : TNT2_COP_COLOR;
            if (h && (a->op == TNT2_COP_COLOR || a->op == TNT2_COP_ONE_MINUS_COLOR))
                a->op = a->op == TNT2_COP_COLOR ? TNT2_COP_ALPHA : TNT2_COP_ONE_MINUS_ALPHA;   /* (alpha: alphas only) */
        }
    }
}

static int wrap_of(GLenum w)
{
    /* (GL_CLAMP as clamp to the edge, as DOS-GL's other back ends; D10: clamp to the border 4) */
    return w == GL_REPEAT ? 1 : w == GL_CLAMP_TO_BORDER_ARB ? 4 : 3;
}

/* (D10) GL's border colour as TEX_BORDER_COLOR's A8R8G8B8 */
static uint32_t border_of(const dgl_texture *t)
{
    uint32_t c[4];
    int i;
    for (i = 0; i < 4; i++)
        c[i] = (uint32_t)(t->border[i] * 255.0f + 0.5f);
    return c[3] << 24 | c[0] << 16 | c[1] << 8 | c[2];
}

static int valid_ok;                    /* the chip's state is GL's now (until a dirty bit or a texture change) */
/* (D10) The target drawn into: its size, colour bytes (0: none drawn), depth bits (0: none); rows_up while it is a
 * framebuffer object's, drawn in GL's row order (no flip: the viewport, the scissor and culling's sign follow);
 * fbo_sent the framebuffer target last sent (colour, its format, zeta, its format, w, h), valid_proj the projective
 * units validated for (dgl_gl.tex_proj: TXP) */
static int tg_w, tg_h, tg_cbytes, tg_zbits, rows_up;
static int tg_stencil;                  /* (D10b) the target has a stencil: the window's, or a packed attachment's */
static uint32_t fbo_sent[7];
static unsigned valid_proj;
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
    c[0] = 0, c[1] = 0, c[2] = tg_w, c[3] = tg_h;
    if (rows_up) {                              /* (D10: a framebuffer object's rows go up, as GL's) */
        if (dgl_gl.scissor_test)
            cut(c, dgl_gl.scissor[0], dgl_gl.scissor[1], dgl_gl.scissor[0] + dgl_gl.scissor[2],
                dgl_gl.scissor[1] + dgl_gl.scissor[3]);
        if (draw)
            cut(c, dgl_gl.viewport[0], dgl_gl.viewport[1], dgl_gl.viewport[0] + dgl_gl.viewport[2],
                dgl_gl.viewport[1] + dgl_gl.viewport[3]);
        if (c[2] < c[0]) c[2] = c[0];
        if (c[3] < c[1]) c[3] = c[1];
        return;
    }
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
    unit_holds(hw, x);
    mip = t->min_filter != GL_NEAREST && t->min_filter != GL_LINEAR && x->levels > 1;
    min = t->min_filter == GL_LINEAR || t->min_filter == GL_LINEAR_MIPMAP_NEAREST || t->min_filter == GL_LINEAR_MIPMAP_LINEAR;
    mipf = !mip ? 0 : (t->min_filter == GL_NEAREST_MIPMAP_LINEAR || t->min_filter == GL_LINEAR_MIPMAP_LINEAR) ? 2 : 1;
    if (x->fmt == TNT2_RK_Z16 || x->fmt == TNT2_RK_Z24) {  /* (D10: a depth texture, level 0, the compare in RCOMP) */
        static const int rcomp[8] = { 0, 4, 2, 6, 1, 5, 3, 7 };     /* (GL_NEVER .. GL_ALWAYS as Mesa's codes) */
        const int cmp = t->compare_mode == GL_COMPARE_R_TO_TEXTURE_ARB ? rcomp[(t->compare_func - GL_NEVER) & 7] : -1;
        x->family = t->depth_mode == GL_INTENSITY ? TNT2_FAM_INT : t->depth_mode == GL_ALPHA ? TNT2_FAM_ALPHA
                  : TNT2_FAM_RGB;
        tnt2_rankine_unit_z2(hw, x->base, x->fmt, x->w, x->h, x->pitch, x->rect, min, t->mag_filter == GL_LINEAR,
                             wrap_of(t->wrap_s), wrap_of(t->wrap_t), cmp, t->depth_mode == GL_INTENSITY ? 0xaa00u
                             : t->depth_mode == GL_ALPHA ? 0x0200u : 0xa900u, border_of(t));
        return x;
    }
    /* (the anisotropy and bias as drawn: 1 and 0 where the caps offer none, the NV30) */
    {
        const tnt2_rk_layout L = { x->base, x->fmt, x->w, x->h, x->lw, x->lh, mip ? x->levels : 1, x->pitch, x->rect,
                                   x->cube };
        tnt2_rankine_unit_any(hw, &L, min, mipf, t->mag_filter == GL_LINEAR, wrap_of(t->wrap_s), wrap_of(t->wrap_t),
                              dgl_tex_aniso_on(t) ? (int)(dgl_tex_aniso(t) + 0.5f) : 1, bias256(gl_unit));
    }
    if (t->wrap_s == GL_CLAMP_TO_BORDER_ARB || t->wrap_t == GL_CLAMP_TO_BORDER_ARB)
        tnt2_rankine_unit_border(hw, border_of(t));
    return x;
}

/* The fragment programs: SLOTS slots in video memory (from the heap's start: tex_reset), kept by what made them; a slot
 * written again only after a sync (the engine may be reading its old program). */
#define SLOTS 32
#define SLOT_BYTES (TNT2_FPROG_WORDS * 4u)
typedef struct { int n, fog, txp; tnt2_stage st[2]; float env[2][4], fa, fb, fogc[3]; } fpkey;
static fpkey slot_key[SLOTS];
static int slot_ok[SLOTS], slot_next, slot_cur = -1;
static unsigned slot_tex[SLOTS];
static uint32_t fp_area;
static uint32_t target_now = ~0u;       /* the colour buffer the target has (~0: none sent) */
/* (D3, gl/docs/dx9.md) Multisampling on the NV40: the back end's own colour and depth buffers, the image at twice the
 * width (2x) or both ways (4x), linear (Mesa's nv30_miptree.c); drawing and clears go there, resolve averages them
 * into the buffer GL draws to. ms_n 0: none. */
static int ms_n, ms_pitch;
static uint32_t ms_col, ms_z, ms_col_blk, ms_z_blk;
static int lay_n = -1, lay_fog = -1;    /* the layout sent */
/* (D7-D9) a program draw's state: prog_mode set at its begin (validate leaves the layout and fragment program to the
 * program path), valid_prog the mode validated in, pready its state sent this draw; p_lay, pr_active the program
 * path's layout and fragment program as the chip has them; p_units the units it turned on past the fixed function's */
static int prog_mode, valid_prog, pready, pr_active;
static unsigned p_lay = ~0u, p_units;
static uint32_t p_cc;                   /* COORD_CONVENTIONS as the program path sent it (0: the target's height) */
/* (D4, gl/docs/dx9.md) The NV40's own transform (DGL_TNL=1): tnl_now while the card's program, viewport and state are
 * the ones sent (the CPU path's entry points switch back: cpu_mode); tvp_ok, tattr_ok, trast_ok: its viewport,
 * attributes and raster state sent as last recorded */
static int tnl_now, tvp_ok, tattr_ok, trast_ok;
static void cpu_mode(void);

static void program(int n, const tnt2_stage *st, float env[2][4], int fog, float fa, float fb, const float *fogc)
{
    fpkey k;
    int i;
    memset(&k, 0, sizeof k);
    k.n = n, k.fog = fog, k.fa = fa, k.fb = fb;
    k.txp = tnl_now || dgl_gl.tex_proj;         /* (the card's transform, or D10's projective units: TXP, q kept) */
    memcpy(k.st, st, (size_t)n * sizeof *st);
    memcpy(k.env, env, sizeof k.env);
    if (fog)
        memcpy(k.fogc, fogc, sizeof k.fogc);
    for (i = 0; i < SLOTS; i++)
        if (slot_ok[i] && !memcmp(&slot_key[i], &k, sizeof k)) {
            if (i != slot_cur) {
                tnt2_rankine_fprog_use(fp_area + (uint32_t)i * SLOT_BYTES, slot_tex[i]);
                pr_active = 0;
            }
            slot_cur = i;
            return;
        }
    i = slot_next;
    slot_next = (slot_next + 1) % SLOTS;
    if (slot_ok[i]) {
        flush();
        tnt2_sync(1000000);
    }
    tnt2_rk_fp_txp = k.txp;
    slot_tex[i] = tnt2_rankine_fprog_gl(fp_area + (uint32_t)i * SLOT_BYTES, n, st, (const float (*)[4])env, fog, fa,
                                        fb, fogc);
    tnt2_rk_fp_txp = 0;
    slot_key[i] = k;
    slot_ok[i] = 1;
    slot_cur = i;
    pr_active = 0;
}

static void layout(int n, int fog)
{
    if (n == lay_n && fog == lay_fog)
        return;
    tnt2_rankine_layout_gl(n, fog);
    lay_n = n, lay_fog = fog;
    p_lay = ~0u;
}

/* (D9) The back faces' stencil: EXT_stencil_two_side's own state while its test is on, else ATI_separate_stencil's
 * where it differs from the front's; off when the front's serves both. The CPU path's triangles are faced by the chip
 * too: its front face sent as the card's transform sends it (GL's; turned for a framebuffer's rows up) */
static int back_on;
static uint32_t cpu_ff = 0x901u;                /* (the front face the CPU path last sent: tnl_leave's) */
D79 static void stencil_back(void)
{
    const int two = dgl_gl.stencil_two_side;
    const GLenum f = two ? dgl_gl.stencil_efunc : dgl_gl.stencil_bfunc;
    const GLint r = two ? dgl_gl.stencil_eref : dgl_gl.stencil_bref;
    const GLuint m = two ? dgl_gl.stencil_emask : dgl_gl.stencil_bmask, w = two ? dgl_gl.stencil_ewritemask
                                                                               : dgl_gl.stencil_bwritemask;
    const GLenum o0 = two ? dgl_gl.stencil_efail : dgl_gl.stencil_bfail, o1 = two ? dgl_gl.stencil_ezfail
                                                                                  : dgl_gl.stencil_bzfail,
                 o2 = two ? dgl_gl.stencil_ezpass : dgl_gl.stencil_bzpass;
    if (!two && f == dgl_gl.stencil_func && r == dgl_gl.stencil_ref && m == dgl_gl.stencil_mask &&
        w == dgl_gl.stencil_writemask && o0 == dgl_gl.stencil_fail && o1 == dgl_gl.stencil_zfail &&
        o2 == dgl_gl.stencil_zpass) {
        if (back_on) {
            tnt2_rankine_stencil_back(0, GL_ALWAYS, 0, 0xFF, 0xFF, GL_KEEP, GL_KEEP, GL_KEEP);
            back_on = 0;
        }
        return;
    }
    tnt2_rankine_stencil_back(1, f, r < 0 ? 0 : r > 255 ? 255 : r, (int)(m & 255u), (int)(w & 255u), o0, o1, o2);
    back_on = 1;
    if (!tnl_now) {
        const uint32_t ff = (uint32_t)(rows_up ? (dgl_gl.front_face == GL_CCW ? GL_CW : GL_CCW) : dgl_gl.front_face);
        if (ff != cpu_ff) {
            tnt2_curie_raster(0, GL_BACK, ff, 0, 0, 0);
            cpu_ff = ff;
        }
    }
}

/* (D10b) a fixed-function unit's texture: a cube map over a rectangle over GL_TEXTURE_2D, as the front end orders them */
static dgl_texture *ff_tex(int u)
{
    dgl_texture *t;
    if (__builtin_expect(dgl_ff_targets, 0)) {  /* (one load in the common case: texture_rect is in dgl_gl's tail) */
        if (dgl_gl.texture_cube[u] && (t = dgl_unit_cube(u)) != NULL)
            return t;
        if (dgl_gl.texture_rect[u] && (t = dgl_unit_rect(u)) != NULL)
            return t;
    }
    return (u ? dgl_gl.texture_2d1 : dgl_gl.texture_2d) ? dgl_unit_texture(u) : NULL;
}

/* (D10b) the target a program samples unit u by (its first texture instruction there; one target a unit) */
static int prog_target(const pir_prog *p, unsigned u)
{
    int i;
    for (i = 0; i < p->n; i++)
        if ((p->ins[i].op == PIR_TEX || p->ins[i].op == PIR_TXP || p->ins[i].op == PIR_TXB) && p->ins[i].unit == u)
            return p->ins[i].target;
    return PIR_TEX_2D;
}

static void validate(void)
{
    dgl_texture *t0 = ff_tex(0);
    dgl_texture *t1 = ff_tex(1);
    xtex *x[2] = { NULL, NULL };
    tnt2_stage st[2];
    float env[2][4];
    int k[4], n = 0, u, fogmode = 0;
    float fa = 0, fb = 1;
    uint32_t colour;
    const dgl_fbo_target *fbt = dgl_fbo_now();
    if (valid_ok && t0 == valid_tex[0] && t1 == valid_tex[1] && !(t0 && (t0->dirty || t0->level[0].idx)) &&
        !(t1 && (t1->dirty || t1->level[0].idx)) && dgl_gl.tex_proj == valid_proj && prog_mode == valid_prog &&
        !(dgl_gl.dirty & (DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP)))
        return;
    flush();
    memset(st, 0, sizeof st);
    memset(env, 0, sizeof env);
    rows_up = fbt != NULL;
    vx_s = dgl_gl.viewport[2] * 0.5f, vx_o = dgl_gl.viewport[0] + dgl_gl.viewport[2] * 0.5f;
    if (rows_up)
        vy_s = dgl_gl.viewport[3] * 0.5f, vy_o = dgl_gl.viewport[1] + dgl_gl.viewport[3] * 0.5f;
    else
        vy_s = -dgl_gl.viewport[3] * 0.5f, vy_o = dgl_ctx.height - (dgl_gl.viewport[1] + dgl_gl.viewport[3] * 0.5f);
    vz_s = (float)((dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    vz_o = (float)(dgl_gl.depth_near + (dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    if (fbt) {                                  /* (D10: a framebuffer object's images, swizzled, rows in GL's order) */
        const int msn = image_ms(fbt->color.kind ? &fbt->color : &fbt->depth);
        uint32_t s[7] = { 0, 0, 0, 0, (uint32_t)fbt->width, (uint32_t)fbt->height, (uint32_t)msn };
        int cf = 0, zf = 0, cp = 0, zp = 0;
        if (fbt->draw_color && image_surface(&fbt->color, &s[0], &cf, 1, &cp) == 0)
            s[1] = cf == TNT2_RK_565 ? 3u : cf == TNT2_RK_X888 ? 5u : 8u;
        if (fbt->depth.kind && image_surface(&fbt->depth, &s[2], &zf, 1, &zp) == 0)
            s[3] = zf == TNT2_RK_Z16 ? 0x20u : 0x40u;
        tg_w = fbt->width, tg_h = fbt->height;
        tg_cbytes = s[1] ? (s[1] == 3u ? 2 : 4) : 0;
        tg_zbits = s[3] ? (s[3] == 0x20u ? 16 : 24) : 0;
        tg_stencil = tg_zbits == 24 && fbt->stencil.kind;
        if (memcmp(s, fbo_sent, sizeof s)) {
            tnt2_rk_ms = msn;
            tnt2_rankine_target_fbo(s[0], (int)s[1], s[2], (int)s[3], fbt->width, fbt->height, !(cp | zp), cp | zp);
            tnt2_rk_ms = 0;
            p_cc = 0;
            memcpy(fbo_sent, s, sizeof s);
            target_now = ~0u;                   /* (the window's sent again after) */
            tvp_ok = 0;
        }
        if (msn) {                              /* (D10b: a multisampled one's, as the window's) */
            tnt2_rankine_ms_control(0xffff0000u | (dgl_gl.multisample ? 1u : 0u) |
                                    (dgl_gl.multisample && dgl_gl.sample_a2c ? 0x10u : 0u));
            ms_fbo_ctl = 1;
        } else if (ms_n || ms_fbo_ctl) {
            tnt2_rankine_ms_control(0xffff0000u);   /* (no multisampling into a single-sample framebuffer object) */
            ms_fbo_ctl = 0;
        }
    } else {
    tg_w = rg_tnt2.width, tg_h = rg_tnt2.height;
    tg_cbytes = rg_tnt2.bpp == 32 ? 4 : 2;
    tg_zbits = rg_tnt2.z_off ? rg_tnt2.depth_bits : 0;
    tg_stencil = tg_zbits == 24;
    memset(fbo_sent, 0, sizeof fbo_sent);
    colour = ms_n ? ms_col : rg_tnt2_color_off(dgl_ctx.draw_front);
    if (colour != target_now) {
        tnt2_rk_ms = ms_n;
        if (ms_n)
            tnt2_rankine_target(ms_col, ms_z, ms_pitch, rg_tnt2.width, rg_tnt2.height, rg_tnt2.bpp);
        else
            tnt2_rankine_target(colour, rg_tnt2.z_off, rg_tnt2.pitch_bytes, rg_tnt2.width, rg_tnt2.height,
                                rg_tnt2.bpp);
        tnt2_rk_ms = 0;
        target_now = colour;
        p_cc = 0;
        tvp_ok = 0;                             /* (the target sets the window coordinates' viewport) */
    }
    if (ms_n)                                   /* (all samples; GL_MULTISAMPLE and alpha to coverage) */
        tnt2_rankine_ms_control(0xffff0000u | (dgl_gl.multisample ? 1u : 0u) |
                                (dgl_gl.multisample && dgl_gl.sample_a2c ? 0x10u : 0u));
    else if (ms_fbo_ctl) {                      /* (D10b: off again after a multisampled framebuffer object) */
        tnt2_rankine_ms_control(0xffff0000u);
        ms_fbo_ctl = 0;
    }
    }
    scissor(1, k);
    tnt2_rankine_scissor(k[0], k[1], k[2], k[3]);

    /* Textures: stage 0 the first unit with one (unit 1 alone takes stage 0), then the second. */
    for (u = 0; u < 2; u++) {
        dgl_texture *t = u ? t1 : t0;
        if (!t || !(x[n] = unit_tex(n, u, t)))
            continue;
        unit_src[n] = u;
        st[n].env = env_of(dgl_tex_env(u));
        st[n].family = x[n]->family;
        if (st[n].env == TNT2_ENV_COMBINE)
            combine_of(&st[n], dgl_tex_env(u), n);
        memcpy(env[n], dgl_tex_env(u)->color, sizeof env[n]);
        n++;
    }
    for (u = n; u < 2; u++)
        unit_off(u);
    if (!prog_mode && p_units) {                /* (D8: the units a program had past the fixed function's) */
        for (u = 2; u < nv_units; u++)
            if (p_units >> u & 1u)
                unit_off(u);
        p_units = 0;
    }
    cur_tx[0] = x[0], cur_tx[1] = x[1];
    nunits = n;
    fogging = dgl_gl.fog;
    if (fogging) {
        fogmode = dgl_gl.fog_mode == GL_LINEAR ? 1 : dgl_gl.fog_mode == GL_EXP ? 2 : 3;
        if (fogmode == 1) {
            if (dgl_gl.fog_end != dgl_gl.fog_start)
                fa = -1.0f / (dgl_gl.fog_end - dgl_gl.fog_start), fb = dgl_gl.fog_end / (dgl_gl.fog_end - dgl_gl.fog_start);
            else
                fa = 0, fb = 1;
        } else if (fogmode == 2)
            fa = -dgl_gl.fog_density * 1.44269504f;
        else
            fa = -dgl_gl.fog_density * dgl_gl.fog_density * 1.44269504f;
    }
    if (!tnl_now && !prog_mode)
        layout(n, fogging);                     /* (the card's transform: its own attributes, rb_tnl's) */
    if (!prog_mode)
        program(n, st, env, fogmode, fa, fb, dgl_gl.fog_color);
    vfloats = 4 * (2 + n + fogging);

    /* The tests, the blend, the mask (GL's enums as they are). */
    tnt2_rankine_blend(dgl_gl.blend, dgl_gl.blend_src, dgl_gl.blend_dst);
    {
        GLenum at_func;                         /* (the application's test, or alpha-0 fragments' under blending) */
        GLfloat at_ref;
        if (dgl_alpha_test_eff(&at_func, &at_ref)) {
            float rf = at_ref * 255.0f + 0.5f;
            tnt2_rankine_alpha_test(1, at_func, rf < 0.0f ? 0 : rf > 255.0f ? 255 : mga_ifloor(rf));
        } else
            tnt2_rankine_alpha_test(0, GL_ALWAYS, 0);
    }
    if (tg_zbits && dgl_gl.depth_test)
        tnt2_rankine_depth(1, dgl_gl.depth_func, dgl_gl.depth_mask);
    else
        tnt2_rankine_depth(0, GL_ALWAYS, 0);
    if (dgl_gl.stencil_test && tg_zbits == 24 && tg_stencil) {  /* (D10b: a framebuffer object's packed one too) */
        tnt2_rankine_stencil(1, dgl_gl.stencil_func, dgl_gl.stencil_ref < 0 ? 0 : dgl_gl.stencil_ref > 255 ? 255 : dgl_gl.stencil_ref,
                             (int)(dgl_gl.stencil_mask & 255u), (int)(dgl_gl.stencil_writemask & 255u),
                             dgl_gl.stencil_fail, dgl_gl.stencil_zfail, dgl_gl.stencil_zpass);
        if (tnt2.arch >= 30)
            stencil_back();
    } else {
        tnt2_rankine_stencil(0, GL_ALWAYS, 0, 0xFF, 0xFF, GL_KEEP, GL_KEEP, GL_KEEP);
        if (back_on) {
            tnt2_rankine_stencil_back(0, GL_ALWAYS, 0, 0xFF, 0xFF, GL_KEEP, GL_KEEP, GL_KEEP);
            back_on = 0;
        }
        if (dgl_gl.stencil_test)
            warn_once(5, "the stencil test needs a 32-bit context (Z24S8): not drawn at 16 bits");
    }
    tnt2_rankine_color_mask((dgl_gl.color_mask[0] ? 1u : 0u) | (dgl_gl.color_mask[1] ? 2u : 0u) |
                            (dgl_gl.color_mask[2] ? 4u : 0u) | (dgl_gl.color_mask[3] ? 8u : 0u));
    dgl_gl.dirty &= ~(DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP);
    valid_ok = 1;
    valid_prog = prog_mode;
    valid_tex[0] = t0, valid_tex[1] = t1;
    valid_proj = dgl_gl.tex_proj;
}

/* ---- Drawing ---------------------------------------------------------------- */

static float batch[BATCH_VERTS * MAX_FLOATS];
static int nbatch;                      /* vertices in it */

static void pflush(void);
static int pnbatch;

static void flush(void)
{
    if (pnbatch)                                /* (D7-D9: the program path's triangles first) */
        pflush();
    if (nbatch) {
        PROF_SCOPE(PROF_D_SETUP);
        tnt2_rankine_tris(batch, nbatch, vfloats);
        nbatch = 0;
    }
}

static int rb_begin(void)
{
    if (!dgl_ctx.active || !rg_tnt2.active)
        return 0;
    prog_mode = (dgl_gl.vp_enabled | dgl_gl.fp_enabled | dgl_prog_route) && tnt2.arch >= 30;  /* (D7-D9) */
    pready = 0;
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
    for (u = 0; u < nunits; u++) {             /* (D10: r for a depth texture's compare, q for projective units) */
        float *p = v + 8 + 4 * u;
        const int g = unit_src[u];
        p[0] = g ? c->s1 : c->s, p[1] = g ? c->t1 : c->t, p[2] = g ? c->tr1 : c->tr;
        p[3] = dgl_gl.tex_proj >> g & 1u ? (g ? c->q1 : c->q) : 1.0f;
    }
    if (fogging) {                      /* (the distance: the factor per pixel in the fragment program; GL_EXT_fog_coord's
                                         * coordinate as given, its sign too) */
        float *p = v + 8 + 4 * nunits;
        p[0] = dgl_gl.fogc_live ? c->eye_d : fabsf(c->eye_d), p[1] = 0.0f, p[2] = 0.0f, p[3] = 1.0f;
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
    return dgl_gl.offset_factor * m + dgl_gl.offset_units / (tg_zbits == 24 ? 16777215.0 : 65535.0);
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
        int front = (dgl_gl.front_face == GL_CCW) != rows_up ? area2 < 0 : area2 > 0;    /* (D10: rows up flip it) */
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

/* One window vertex (x, y, z, 1/w, ...) into the batch as the chip takes it: window x, y, z and w. */
static void put_vertex(const float *v)
{
    float *d = batch + (size_t)nbatch * (size_t)vfloats;
    d[0] = v[0], d[1] = v[1], d[2] = v[2], d[3] = 1.0f / v[3];     /* (window x, y, z; w itself: DRK2) */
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

static void rb_triangle(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov)
{
    if (tnl_now || prog_mode) {           /* (D8: the fixed function's own program and layout again) */
        prog_mode = 0;
        cpu_mode();
    }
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
    if (tnl_now || prog_mode) {           /* (D8: the fixed function's own program and layout again) */
        prog_mode = 0;
        cpu_mode();
    }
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
        if (oc && dgl_nf_cvtx(v, n, DGL_NF_POLY))
            return;                     /* (a vertex not finite: the whole polygon dropped, not only its triangles) */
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
    if (tnl_now || prog_mode) {           /* (D8: the fixed function's own program and layout again) */
        prog_mode = 0;
        cpu_mode();
    }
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
    if (tnl_now || prog_mode) {           /* (D8: the fixed function's own program and layout again) */
        prog_mode = 0;
        cpu_mode();
    }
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

static int msaa(int samples);
static void resolve(void);

/* ---- D4: the NV40's own transform (gl/docs/dx9.md) ------------------------------------------------------------ */

/* GL's fixed function as a vertex program (progff.c's, nv40vp.c's words) run by the card: object-space vertices
 * inline, the card clipping and transforming to the viewport, the fog distance per pixel. On by default on the NV40
 * (the owner, 2026-12-04, after D5's ports; DGL_TNL=0: the CPU's transform), every triangle draw this way, immediate
 * mode's too (one transform for every draw:
 * multipass stays exact); lines, points, polygon modes, polygon offset, two-sided lighting and cube maps the CPU's
 * path. The programs sit at slots from 16 (the CPU path's pass-through at 0), several resident by the generator's
 * serial and the sets' mapping; constants from 0, all of them on a program change, else the groups that moved. */
#define TNL_STAGE 2000                  /* (floats staged a packet) */
#define TNL_VPC DGL_TNL_PROGRAMS        /* (programs resident: 16, gl_prog.h; 8 thrashed under Fifth Wheel's shadow
                                         * maps) */
#define TNL_ATTRS 0x30du                /* (the inputs sent: position 0, normal 2, colour 3, the sets 8 and 9) */
/* (20 bytes, so the 16 take the bytes 8 took before and no static after them moves: serial 0 an empty entry, the
 * generator's and the ARB programs' serials counting from 1; the attributes are 16, the slots 512) */
typedef struct {
    unsigned serial;
    uint32_t result_en;
    uint16_t attrib_en, sig, slot, n;
    int16_t kconst;
    uint8_t kbase, spare;
} tnl_vpc;

/* (D10b) cube maps, rectangles (and on the NV40 any size), and on the NV30 D10's framebuffer objects and depth textures:
 * on both since bench G's session (2026-12-09: the FX 5200 74/74 at 16 and 32 bits); DGL_NV30_D10B=0 turns the NV30's
 * off */
static int nv_d10b(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("DGL_NV30_D10B");
        on = tnt2.arch == 40 || !(e && e[0] == '0');
    }
    return on;
}

/* (D10b's ARL probe, bit 0) a program's constants from slot 6, where Mesa puts them (0-5 its clip planes) */
static int kbase_of(const pir_prog *p)
{
    return p->uses_addr && (nv40_vp_arl_variant_now() & 0x81u) == 0x81u ? 6 : 0;
}
static tnl_vpc vpc[TNL_VPC];
_Static_assert(sizeof vpc == 8 * 40, "the programs' table in the bytes it had");
static int vpc_next, vp_slot_next = 16, tvp_cur = -1, tconst_of = -1, tnl_on = -1, tnl_trace = -1;
static float tnl_buf[TNL_STAGE], tvp_last[6];
static int tvp_rect[4];
static uint32_t trast_last[6];
static pir_prog *tnl_prog;               /* (a program's compile: the heap's, made with the back end's tables, 32 KB) */
static nv40_vp *tnl_vp;                 /* (8 KB, likewise) */
static unsigned long tnl_draws_n, tnl_tris_n, tnl_streamed_n;
static unsigned long tnl_vs_made, tnlp_fetched, tnl_inline_n;   /* (DGL-TNLSTAT: vertex programs compiled and
                                                 * loaded; program draws whose vertices dgl_prog_fetch read one at a
                                                 * time, inline; draws packed inline by tnl_inline, not streamed) */
static unsigned long tnl_no[4];                 /* (refused: the primitive or count, the state, flat polygons/quads, the
                                                   program: DGL_NV_RING's line) */

/* (D5) The streaming area: each draw's vertices written into video memory once (as the inline ones are packed), the
 * indices through the ring; fenced a quarter at a time (the NV10 back end's vertex area). Taken from the heap at the
 * first draw that uses it (0: none; DGL_TNL_STREAM=0 keeps every draw inline). */
#define SA_SIZE (2u << 20)
#define SA_PARTS 4u
#define SA_PART (SA_SIZE / SA_PARTS)
static uint32_t sa_block, sa_off, sa_n, sa_mark[SA_PARTS];
static int sa_on = -1;

static int sa_room(uint32_t bytes)
{
    uint32_t end = sa_n + bytes, part0 = sa_n ? (sa_n - 1u) / SA_PART : (uint32_t)-1, p;
    if (end > SA_SIZE) {
        sa_n = 0;
        part0 = (uint32_t)-1;
        end = bytes;
    }
    for (p = part0 + 1u; p * SA_PART < end; p++)
        if (tnt2_mark_wait(sa_mark[p], 1000000) != 0) {
            warn_once(9, "the chip didn't finish with the streaming area: drawn inline");
            return -1;
        }
    return 0;
}

static int tnl_enabled(void)
{
    if (tnl_on < 0) {
        const char *e = getenv("DGL_TNL"), *t = getenv("DGL_TNL_TRACE");
        /* (on by default on the NV40: the owner, 2026-12-04; on the NV30 too since D6 (the owner's "on by default on
         * every T&L card", 2026-12-07): with its vertices streamed the FX 5200 drew FW1 at 131.6 fps against the
         * CPU's 122.8 on bench G, FW1H 86.7 against 77.3; inline it lost, 107.6 and 64.9) */
        tnl_on = (tnt2.arch == 40 || tnt2.arch == 30) && !(e && *e == '0');
        tnl_trace = t && *t == '1';
    }
    return tnl_on;
}

/* The card's transform left for the CPU path's: culling, flat shading, two sides and clip planes off; the target
 * (the window coordinates' viewport), the pass-through program and the layout sent again at the next validate */
/* The chip's polygon offset as last sent (the set-up leaves it off): on the engine's own triangles only, the CPU path
 * offsetting its window vertices itself. engine_offset(1) at each engine draw sets it from GL's, (0) on leaving the
 * engine turns it off. DGL_NV_HWOFFSET=0: polygon-offset draws the CPU's path's, as before (GLOS Bench's Forest's
 * shadow pass on the 7600 GT: every one of its draws the CPU's, 2026-12-11). */
static int hw_off;
static float hw_off_f, hw_off_u;
static int hw_offset_ok(void)
{
    static int ok = -1;
    if (ok < 0) {
        const char *e = getenv("DGL_NV_HWOFFSET");
        ok = !(e && *e == '0');
    }
    return ok;
}
static void engine_offset(int engine)
{
    const int on = engine && dgl_gl.offset_fill && (dgl_gl.offset_factor != 0.0f || dgl_gl.offset_units != 0.0f);
    const float f = on ? dgl_gl.offset_factor : 0.0f, u = on ? dgl_gl.offset_units : 0.0f;
    if (on == hw_off && (!on || (f == hw_off_f && u == hw_off_u)))
        return;
    flush();
    tnt2_rankine_poly_offset(on, f, u);
    hw_off = on, hw_off_f = f, hw_off_u = u;
}

static void tnl_leave(void)
{
    if (!tnl_now)
        return;
    tnl_now = 0;
    engine_offset(0);
    tnt2_curie_raster(0, GL_BACK, 0x901u, 0, 0, 0);
    cpu_ff = 0x901u;
    valid_ok = 0;
    lay_n = lay_fog = -1;
    p_lay = ~0u;                                /* (D7-D9: the engine's program replaced the pass-through) */
    target_now = ~0u;
    memset(fbo_sent, 0, sizeof fbo_sent);       /* (D10: a framebuffer object's target sent again too) */
    tvp_ok = tattr_ok = trast_ok = 0;
    tvp_cur = -1;
}

static void cpu_mode(void)
{
    tnl_leave();
    validate();
}

/* The generator's outputs moved to the sets the fragment program reads, as the CPU path sends them: unit u's
 * coordinates to its stage's set, the fog distance (FOGC.x) to the set after them; the others dropped */
static void vp_remap(pir_prog *p, const pir_prog *src)
{
    int i, j = 0, s;
    *p = *src;
    p->outputs = 0;
    for (i = 0; i < src->n; i++) {
        pir_inst in = src->ins[i];
        if (in.d.file == PIR_OUTPUT) {
            const int o = in.d.index;
            if (o >= PIR_VO_TEX0 && o < PIR_VO_TEX0 + 8) {
                int to = -1;
                for (s = 0; s < nunits; s++)
                    if (o == PIR_VO_TEX0 + unit_src[s])
                        to = PIR_VO_TEX0 + s;
                if (to < 0)
                    continue;
                in.d.index = (int16_t)to;
            } else if (o == PIR_VO_FOGC) {
                if (!fogging)
                    continue;
                in.d.index = (int16_t)(PIR_VO_TEX0 + nunits);
            }
            p->outputs |= 1u << in.d.index;
        }
        p->ins[j++] = in;
    }
    p->n = j;
    pir_dead_code(p);
}

static uint32_t ub(float v);

/* (non-finite vertices) tnl_pack's positions' DGL_NF_BITS or'ed: bit 31 set by a non-finite one since its caller
 * cleared it (x, y, z and w as fetched: w is 1 where the array has none) */
static unsigned pack_nf;

/* One vertex of the draw packed as the attributes say (comps: floats a slot, the colour as four bytes in a word) */
static int tnl_pack(float *o, GLint i, const int *comps)
{
    dgl_vin v;
    int k;
    dgl_vertex_of(i, &v);
    {
        const dgl_bits32 *u = (const dgl_bits32 *)v.pos;
        pack_nf |= DGL_NF_BITS(u[0]) | DGL_NF_BITS(u[1]) | DGL_NF_BITS(u[2]) | DGL_NF_BITS(u[3]);
    }
    o[0] = v.pos[0], o[1] = v.pos[1], o[2] = v.pos[2];
    k = 3;
    if (comps[0] == 4)
        o[k++] = v.pos[3];
    if (comps[2])
        o[k] = v.nrm[0], o[k + 1] = v.nrm[1], o[k + 2] = v.nrm[2], k += 3;
    if (comps[3]) {
        const uint32_t w = ub(v.col[0]) | ub(v.col[1]) << 8 | ub(v.col[2]) << 16 | ub(v.col[3]) << 24;
        memcpy(o + k++, &w, 4);
    }
    if (comps[8]) {
        o[k++] = v.tex[0], o[k++] = v.tex[1];
        if (comps[8] == 3)
            o[k++] = v.texr[0];
    }
    if (comps[9]) {
        o[k++] = v.tex1[0], o[k++] = v.tex1[1];
        if (comps[9] == 3)
            o[k++] = v.texr[1];
    }
    return k;
}

/* (D6) The formats sent (packed: tnl_pack's interleaved floats, tnt2_rankine_attrs; native: nat_plan's), so a draw sends
 * them only when they change; each invalidates the other's. con_ok: a bit a slot whose value for every vertex is
 * con_last's as sent (a packed or inline draw's vertices overwrite them all) */
static int fmt_packed_ok, fmt_nat_ok;
static int pfmt_ok;                             /* (D7: tnl_prog_draw's four-float formats sent) */
static uint32_t con_ok;
static int fmt_packed_last[16];
static uint32_t fmt_nat_last[16];
static float con_last[16][4];
static unsigned long tnl_vbytes;                /* (vertex bytes written into video memory: DGL_NV_RING's line) */

static void packed_fmt(const int *comps)
{
    static const int bytes[16] = { 0, 0, 0, 1 };
    if (!tattr_ok)                              /* (all sent again after the CPU's path or at a new context) */
        fmt_packed_ok = fmt_nat_ok = con_ok = 0, tattr_ok = 1;
    if (!fmt_packed_ok || memcmp(comps, fmt_packed_last, sizeof fmt_packed_last)) {
        tnt2_rankine_attrs(comps, bytes);
        memcpy(fmt_packed_last, comps, sizeof fmt_packed_last);
        fmt_packed_ok = 1, fmt_nat_ok = 0;
        pfmt_ok = 0;                            /* (D7: the program path's four-float formats replaced) */
    }
    con_ok = 0;
}

/* (D6) A draw's arrays in their own types, the card converting as it fetches (Mesa's nv30_format.c vertex types:
 * V32_FLOAT 2, V16_SNORM 1, U8_UNORM 4, V16_SSCALED 5), not turned into floats a vertex by the CPU (tnl_pack: about
 * half the 7600 GT's frame in Fifth Wheel's FW1, 2026-12-07). The values are fetch()'s: positions FLOAT or SHORT;
 * normals FLOAT or SHORT (V16_SNORM: c / 32767 against GL's (2c + 1) / 65535, within 2^-15); colours UNSIGNED_BYTE
 * only (float colours go packed, which clamps them to bytes); texture coordinates FLOAT or SHORT, s and t (and r when
 * the program reads it: never q from an array, as fetch()). An attribute without an array: its value for every
 * vertex. Each copied to 4-byte-aligned elements in a block of its own. 0: the packed path. DGL_TNL_NATIVE=0: never. */
#define NAT_N 11                                /* (the position, the normal, the colour, sets 0-7: D7-D9's programs) */
typedef struct {
    int n, slot[NAT_N];
    const unsigned char *src[NAT_N];
    uint32_t sstride[NAT_N], esize[NAT_N], dstride[NAT_N], fmt[16];
    int ncon, cslot[NAT_N];
    float cval[NAT_N][4];
    int posf;                                   /* (the positions, block 0, floats: tested as nat_copy copies them) */
} nlay;
static int nat_on = -1;

static int nat_one(nlay *L, int slot, const dgl_array *a, int size, int colour)
{
    const int i = L->n;
    uint32_t type, ts;
    switch (a->type) {
    case GL_FLOAT:
        if (colour) return 0;
        type = 2, ts = 4;
        break;
    case GL_SHORT:
        if (colour) return 0;
        type = slot == 2 ? 1u : 5u, ts = 2;
        break;
    case GL_UNSIGNED_BYTE:
        if (!colour) return 0;
        type = 4, ts = 1;
        break;
    default:
        return 0;
    }
    if (size > a->size)
        size = a->size;
    L->slot[i] = slot;
    L->src[i] = (const unsigned char *)dgl_buffer_address(a->buf, a->ptr);
    L->sstride[i] = a->stride ? (uint32_t)a->stride : (uint32_t)a->size * ts;
    L->esize[i] = (uint32_t)size * ts;
    L->dstride[i] = (L->esize[i] + 3u) & ~3u;
    L->fmt[slot] = type | (uint32_t)size << 4 | L->dstride[i] << 8;
    L->n++;
    return 1;
}

static void nat_con(nlay *L, int slot, float x, float y, float z, float w)
{
    const int i = L->ncon++;
    L->cslot[i] = slot;
    L->cval[i][0] = x, L->cval[i][1] = y, L->cval[i][2] = z, L->cval[i][3] = w;
}

static float clamp01(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

/* (D7-D9) A program's coordinate sets 2-7 on their slots (10-15): each array as progdraw.c's inputs read it (its own size,
 * the card filling (0, 0, 0, 1)), else its current coordinates. Only by the native copy: tnl_pack has no such sets.
 * Echoes' plants (EV16, eight a draw by one-hot weights in sets 1-3) read every vertex through dgl_prog_fetch, inline,
 * a corner at a time while the fixed function's slots were the only ones streamed: about 17 ms of the 7600 GT's Ultra
 * walk frame (52.0 against the CPU batch's 35.4), 2026-12-11. DGL_TNL_SETS=0: as then. */
D79 static int tnl_sets_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("DGL_TNL_SETS");
        on = !(e && *e == '0');
    }
    return on;
}
D79 static int nat_sets(nlay *L, const int *comps)
{
    int slot;
    if (!tnl_sets_on())
        return 0;
    for (slot = 10; slot < 16; slot++)
        if (comps[slot]) {
            const dgl_array *a = dgl_tc_array(slot - 8);
            const float *c = dgl_gl.cur_tcx[slot - 10];
            if (a->enabled) {
                if (!nat_one(L, slot, a, 4, 0))
                    return 0;
            } else
                nat_con(L, slot, c[0], c[1], c[2], c[3]);
        }
    return 1;
}

static int nat_plan(nlay *L, const int *comps)
{
    int i;
    if (nat_on < 0) {
        const char *e = getenv("DGL_TNL_NATIVE");
        nat_on = !(e && *e == '0');
    }
    if (!nat_on || !dgl_draw_from_arrays())
        return 0;
    L->n = L->ncon = 0;
    for (i = 0; i < 16; i++)
        L->fmt[i] = 2u;                         /* (float, size 0: off, or the value for every vertex) */
    if (!nat_one(L, 0, &dgl_gl.va, 4, 0))
        return 0;
    L->posf = dgl_gl.va.type == GL_FLOAT;
    if (comps[2]) {
        if (!dgl_gl.nrm_used)
            nat_con(L, 2, 0.0f, 0.0f, 1.0f, 1.0f);
        else if (dgl_gl.na.enabled) {
            if (!nat_one(L, 2, &dgl_gl.na, 3, 0))
                return 0;
        } else
            nat_con(L, 2, dgl_gl.cur_normal[0], dgl_gl.cur_normal[1], dgl_gl.cur_normal[2], 1.0f);
    }
    if (comps[3]) {
        if (dgl_gl.ca.enabled) {
            if (!nat_one(L, 3, &dgl_gl.ca, 4, 1))
                return 0;
        } else
            nat_con(L, 3, clamp01(dgl_gl.cur_color[0]), clamp01(dgl_gl.cur_color[1]), clamp01(dgl_gl.cur_color[2]),
                    clamp01(dgl_gl.cur_color[3]));
    }
    if (comps[8]) {
        if (dgl_gl.ta.enabled) {
            if (!nat_one(L, 8, &dgl_gl.ta, comps[8], 0))
                return 0;
        } else
            nat_con(L, 8, dgl_gl.cur_tex[0], dgl_gl.cur_tex[1], dgl_gl.texr_used ? dgl_gl.cur_texr[0] : 0.0f, 1.0f);
    }
    if (comps[9]) {
        if (dgl_gl.ta1.enabled) {
            if (!nat_one(L, 9, &dgl_gl.ta1, comps[9], 0))
                return 0;
        } else
            nat_con(L, 9, dgl_gl.cur_tex1[0], dgl_gl.cur_tex1[1], dgl_gl.texr_used ? dgl_gl.cur_texr[1] : 0.0f, 1.0f);
    }
    if ((comps[10] | comps[11] | comps[12] | comps[13] | comps[14] | comps[15]) && !nat_sets(L, comps))
        return 0;
    return 1;
}

/* (each attribute's block rounded to 64 bytes) */
static uint32_t nat_bytes(const nlay *L, uint32_t nv)
{
    uint32_t b = 0;
    int i;
    for (i = 0; i < L->n; i++)
        b += (nv * L->dstride[i] + 63u) & ~63u;
    return b;
}

/* Vertices v0..v0+nv-1 copied to video memory at base, each attribute's block in turn; off: each slot's offset. Bit
 * 31 of the result: a position among them not finite (float positions' words tested as they're copied) */
static unsigned nat_copy(const nlay *L, GLint v0, uint32_t nv, uint32_t base, uint32_t off[16])
{
    int i;
    uint32_t k, at = base;
    unsigned nf = 0;
    memset(off, 0, 16 * sizeof *off);
    for (i = 0; i < L->n; i++) {
        const unsigned char *src = L->src[i] + (size_t)v0 * L->sstride[i];
        const uint32_t es = L->esize[i], ds = L->dstride[i];
        off[L->slot[i]] = at;
        if (!i && L->posf) {                    /* (the positions as floats: whole words, es == ds, each tested) */
            volatile uint32_t *d = (volatile uint32_t *)(tnt2_fb + at);
            const uint32_t nw = es / 4u;
            if (L->sstride[i] == ds) {          /* (tightly packed: one run) */
                const dgl_bits32 *s = (const dgl_bits32 *)src;
                for (k = nv * nw; k; k--) {
                    const uint32_t w = *s++;
                    nf |= DGL_NF_BITS(w);
                    *d++ = w;
                }
            } else
                for (k = 0; k < nv; k++, src += L->sstride[i]) {
                    const dgl_bits32 *s = (const dgl_bits32 *)src;
                    uint32_t j;
                    for (j = 0; j < nw; j++) {
                        const uint32_t w = s[j];
                        nf |= DGL_NF_BITS(w);
                        *d++ = w;
                    }
                }
        } else if (L->sstride[i] == ds && es == ds)     /* (tightly packed, whole words: as it is) */
            memcpy((void *)(tnt2_fb + at), src, (size_t)nv * ds);
        else {
            volatile uint32_t *d = (volatile uint32_t *)(tnt2_fb + at);
            uint32_t w[4];
            const uint32_t nw = ds / 4u;
            for (k = 0; k < nv; k++, src += L->sstride[i]) {
                uint32_t j;
                w[nw - 1] = 0;
                memcpy(w, src, es);
                for (j = 0; j < nw; j++)
                    *d++ = w[j];
            }
        }
        at += (nv * ds + 63u) & ~63u;
    }
    tnl_vbytes += at - base;
    return nf;
}

/* The slots' offsets of nv vertices laid out by nat_copy at base (a kept copy's) */
static void nat_offsets(const nlay *L, uint32_t base, uint32_t nv, uint32_t off[16])
{
    int i;
    memset(off, 0, 16 * sizeof *off);
    for (i = 0; i < L->n; i++) {
        off[L->slot[i]] = base;
        base += (nv * L->dstride[i] + 63u) & ~63u;
    }
}

static void nat_send(const nlay *L)
{
    int i;
    if (!tattr_ok)
        fmt_packed_ok = fmt_nat_ok = con_ok = 0, tattr_ok = 1;
    if (!fmt_nat_ok || memcmp(L->fmt, fmt_nat_last, sizeof fmt_nat_last)) {
        tnt2_rankine_vtxfmt(L->fmt);
        memcpy(fmt_nat_last, L->fmt, sizeof fmt_nat_last);
        fmt_nat_ok = 1, fmt_packed_ok = 0, con_ok = 0;
        pfmt_ok = 0;
    }
    for (i = 0; i < L->ncon; i++) {
        const int sl = L->cslot[i];
        if (!(con_ok >> sl & 1u) || memcmp(L->cval[i], con_last[sl], sizeof L->cval[i])) {
            tnt2_rankine_attr4f(sl, L->cval[i]);
            memcpy(con_last[sl], L->cval[i], sizeof L->cval[i]);
            con_ok |= 1u << sl;
        }
    }
}

/* (D5) The buffer objects' cache: a draw whose every array it reads is in a GL_STATIC_DRAW buffer has its vertices
 * 0..its highest index packed once into video memory and drawn from there, indices only, while nothing they came from
 * changed (the buffers' generations, the arrays' layout, the current values standing for arrays that are off, the
 * packed layout). The card transforms, so nothing in the copy depends on the matrices (the NV10's cache does).
 * DGL_TNL_VBO=0: every draw streamed. The block at most a third of the textures' heap, from 64 MB down to 4 MB, with a
 * slot for each 16 KB of it: a 256 MB card's 64 MB and 4096 copies hold a whole flight's worth (PilotIslands,
 * 2026-12-11: 16 MB dropped every second or two). Each copy has its own room in it (kcache.h: a ring with holes swept
 * by a clock): a copy remade bigger, one whose buffer changed (never drawn again) or one not drawn lately is freed
 * once the card has finished the frame that last drew it; only when nothing can go without it does the CPU wait for
 * the card (bcc.drops: before, everything went at that wait, once the block had filled). */
#define BC_SLOTS_PER (16u << 10)
#define BC_HASH 2048
typedef struct { const void *b, *ptr; unsigned serial, gen; GLsizei stride; GLenum type; GLint size, en; } bkarr;
typedef struct {
    bkarr a[5];
    float cur[13];
    int comps[16];
    int nx;                                     /* (D7-D9) x's entries the key holds: a program's sets 2-7 (their
                                                 * current coordinates aren't in the copy: only the native copy
                                                 * takes them); 0 the fixed function's, compared no further */
    bkarr x[6];
} bkey;
#define BKEY_LEN(k) (offsetof(bkey, x) + (size_t)(k)->nx * sizeof(bkarr))
static struct bcent { bkey k; uint32_t off, nv; int live, next; unsigned nf, h; } *bc;   /* (nf: a position in the
                                                 * copy not finite, bit 31; h: its bucket; bc_slots of them, with the
                                                 * block, each bcc's slot of the same index) */
static int bc_head[BC_HASH], bc_on = -1, bc_slots;
static uint32_t bc_block, bc_bytes, bc_heap;
static unsigned long bc_hits, bc_made;
static kcache bcc;                              /* (the copies' room in the block) */

static int bc_arr(bkarr *k, const dgl_array *a, int needed)
{
    if (!needed || !a->enabled)
        return 1;
    if (!a->buf || a->buf->usage != GL_STATIC_DRAW_ARB || a->buf->mapped)
        return 0;
    k->b = a->buf, k->ptr = a->ptr, k->serial = a->buf->serial, k->gen = a->buf->gen;
    k->stride = a->stride, k->type = a->type, k->size = a->size, k->en = 1;
    return 1;
}

/* (D7-D9) A program's sets 2-7 in the key (x's entries up to the last set read; those off, nothing): 0 when an array
 * isn't a kept buffer's */
D79 static int bc_sets(bkey *k, const int *comps)
{
    int i;
    for (i = 10; i < 16; i++)
        if (comps[i]) {
            while (k->nx <= i - 10)
                memset(&k->x[k->nx++], 0, sizeof k->x[0]);
            if (!bc_arr(&k->x[i - 10], dgl_tc_array(i - 8), 1))
                return 0;
        }
    return 1;
}

static int bc_key(bkey *k, const int *comps, int nat)
{
    if (bc_on < 0) {
        const char *e = getenv("DGL_TNL_VBO");
        bc_on = !(e && *e == '0');
    }
    if (!bc_on || !dgl_draw_from_arrays() || !dgl_gl.va.enabled || !dgl_gl.va.buf)
        return 0;
    memset(k, 0, offsetof(bkey, x));
    if (!bc_arr(&k->a[0], &dgl_gl.va, 1) || !bc_arr(&k->a[1], &dgl_gl.ca, comps[3] != 0) ||
        !bc_arr(&k->a[2], &dgl_gl.ta, comps[8] != 0) || !bc_arr(&k->a[3], &dgl_gl.ta1, comps[9] != 0) ||
        !bc_arr(&k->a[4], &dgl_gl.na, comps[2] != 0))
        return 0;
    if ((comps[10] | comps[11] | comps[12] | comps[13] | comps[14] | comps[15]) && !bc_sets(k, comps))
        return 0;
    if (comps[3] && !dgl_gl.ca.enabled)
        memcpy(k->cur, dgl_gl.cur_color, 4 * sizeof(float));
    if (comps[8] && !dgl_gl.ta.enabled)
        memcpy(k->cur + 4, dgl_gl.cur_tex, 2 * sizeof(float));
    if (comps[9] && !dgl_gl.ta1.enabled)
        memcpy(k->cur + 6, dgl_gl.cur_tex1, 2 * sizeof(float));
    if (comps[8] == 3 || comps[9] == 3)
        k->cur[8] = dgl_gl.cur_texr[0], k->cur[9] = dgl_gl.cur_texr[1];
    if (comps[2] && !dgl_gl.na.enabled)
        memcpy(k->cur + 10, dgl_gl.cur_normal, 3 * sizeof(float));
    memcpy(k->comps, comps, sizeof k->comps);
    k->comps[15] = nat;                         /* (D6: kept in the arrays' own types, or packed) */
    return 1;
}

/* (D6) The bucket from the fields that tell draws apart (the arrays' addresses and buffers' generations, the layout
 * flag), not all 276 bytes one by one: at a multiply's latency a byte that was about 4,000 of the P4's cycles a draw,
 * 120,000 draws a second of Fifth Wheel's FW1 on the 7600 GT (2026-12-07). The whole key is still compared. */
static unsigned bc_hash(const bkey *k)
{
    uint32_t h = (uint32_t)k->comps[15];
    int i;
    for (i = 0; i < 5; i++)
        h = (h ^ (uint32_t)(uintptr_t)k->a[i].ptr ^ (uint32_t)(uintptr_t)k->a[i].b ^ k->a[i].gen << 7 ^ k->a[i].serial << 13)
            * 0x9E3779B1u;
    return (h ^ h >> 16) & (BC_HASH - 1);
}

/* (D6) Whole words compared (DJGPP's memcmp is a call and a byte loop); n bytes, any tail by bytes */
static int words_eq(const void *a, const void *b, size_t n)
{
    const uint32_t *x = (const uint32_t *)a, *y = (const uint32_t *)b;
    size_t i, w = n / 4u;
    for (i = 0; i < w; i++)
        if (x[i] != y[i])
            return 0;
    for (i = w * 4u; i < n; i++)
        if (((const unsigned char *)a)[i] != ((const unsigned char *)b)[i])
            return 0;
    return 1;
}

/* (kcache) Copy `slot` freed: out of its bucket */
static DGL_COLD void bc_gone(int slot)
{
    int *p = &bc_head[bc[slot].h];
    while (*p && *p != slot + 1)
        p = &bc[*p - 1].next;
    if (*p)
        *p = bc[slot].next;
    bc[slot].live = 0;
}

/* (kcache) Nothing could be freed without the card finishing what it was given: wait */
static DGL_COLD int bc_wait(void) { return tnt2_sync(1000000); }

/* The block, at the first copy (kc_want's size, halved while the heap refuses it, down to 4 MB) and its slots; -1:
 * none, the cache off */
static DGL_COLD int bc_start(void)
{
    for (bc_bytes = kc_want(bc_heap); bc_bytes >= (4u << 20); bc_bytes >>= 1)
        if (dgl_vram_alloc(bc_bytes + 256u, &bc_block) == 0)
            break;
    if (bc_block) {
        bc_slots = (int)(bc_bytes / BC_SLOTS_PER);
        free(bc);
        if (!(bc = (struct bcent *)malloc((size_t)bc_slots * sizeof *bc)) ||
            kc_init(&bcc, (bc_block + 255u) & ~255u, bc_bytes, bc_slots) != 0) {
            dgl_vram_free(bc_block);
            bc_block = 0;
        }
        bcc.gone = bc_gone, bcc.wait = bc_wait;
    }
    if (!bc_block)
        bc_on = 0;
    return bc_block ? 0 : -1;
}

/* The video memory offset of the draw's vertices 0..vmax, packed now if they aren't kept yet (D6: copied in their own
 * types with L, nat_copy's layout); 0: they can't be. *kept: how many vertices the copy holds (its layout's size);
 * *nf: bit 31 when a position in the copy isn't finite (tested once, as it was made) */
static uint32_t bc_get(const bkey *k, GLint vmax, int fl, const nlay *L, uint32_t *kept, unsigned *nf)
{
    const uint32_t nv = (uint32_t)vmax + 1u,
                   bytes = L ? nat_bytes(L, nv) : (nv * (uint32_t)fl * 4u + 63u) & ~63u;
    const unsigned h = bc_hash(k);
    uint32_t off;
    int i, slot;
    for (i = bc_head[h] - 1; i >= 0; i = bc[i].next - 1)
        if (bc[i].live && words_eq(&bc[i].k, k, BKEY_LEN(k))) {
            if (bc[i].nv >= nv) {
                bc_hits++;
                kc_drawn(&bcc, i);              /* (not reused until the card has finished this segment) */
                *kept = bc[i].nv;
                *nf = bc[i].nf;
                return bc[i].off;
            }
            bc[i].live = 0;                     /* (kept for fewer vertices: made again, bigger) */
            kc_kill(&bcc, i);
            break;
        }
    if (!bc_block && bc_start() != 0)
        return 0;
    if (bytes > bc_bytes / 4u)
        return 0;
    if ((slot = kc_alloc(&bcc, bytes, &off)) < 0)
        return 0;
    if (L) {
        uint32_t o[16];
        *nf = nat_copy(L, 0, nv, off, o);
    } else {
        volatile uint32_t *d = (volatile uint32_t *)(tnt2_fb + off);
        float o[16];
        uint32_t w[16];
        GLint vi;
        int n, c;
        pack_nf = 0;
        for (vi = 0; vi <= vmax; vi++) {
            n = tnl_pack(o, vi, k->comps);
            memcpy(w, o, (size_t)n * 4u);
            for (c = 0; c < n; c++)
                *d++ = w[c];
        }
        tnl_vbytes += nv * (uint32_t)fl * 4u;
        *nf = pack_nf;
    }
    *kept = nv;
    memcpy(&bc[slot].k, k, BKEY_LEN(k));       /* (D7-D9: as far as it is compared) */
    bc[slot].off = off, bc[slot].nv = nv, bc[slot].live = 1, bc[slot].nf = *nf, bc[slot].h = h;
    bc[slot].next = bc_head[h], bc_head[h] = slot + 1;
    bc_made++;
    return off;
}

/* (D6; the 7600 GT's NV40 class: Mesa uses index buffers there, never on the NV30's) Indices kept in video memory: a
 * glDrawElements' indices copied once and drawn from there (IDXBUF + VB_INDEX_BATCH), not sent through the ring at
 * every draw (about 12,000 of its words a frame of Fifth Wheel's FW1, the ring itself in video memory across the 7600
 * GT's PCIe x1 link: 2026-12-07). A program's own memory may change between draws: a copy in system memory compared
 * before each use (memcmp: microseconds a frame); a GL_STATIC_DRAW element buffer's by its generation. Full: everything
 * kept goes once the chip has drawn. DGL_TNL_IDXBUF=0: never. */
#define IC_SLOTS 1024
#define IC_HASH 1024
#define IC_BYTES (1u << 20)
static struct {
    const void *p;
    const dgl_buffer *b;
    unsigned serial, gen;
    GLenum type;
    GLsizei count;
    uint32_t off;
    void *shadow;
    int next, live, u16;
} *ic;                                  /* (IC_SLOTS: the heap's, made with the back end's tables, 44 KB) */
static int ic_head[IC_HASH], ic_count, ic_on = -1;
static uint32_t ic_block, ic_used;
static unsigned long ic_hits, ic_made;
static int32_t eb_now;
static int eb_known;

static void ic_clear(void)
{
    int i;
    for (i = 0; i < ic_count; i++)
        free(ic[i].shadow), ic[i].shadow = NULL, ic[i].live = 0;
    memset(ic_head, 0, sizeof ic_head);
    ic_count = 0, ic_used = 0;
}

/* The video memory offset of the current glDrawElements' indices (dgl_cur_elems, count of them), copied now if not
 * kept; 0: not this way. *u16: 16-bit (bytes widened), else 32-bit */
static uint32_t ic_get(GLsizei count, int *u16)
{
    const dgl_elems *E = &dgl_cur_elems;
    const size_t sz = E->type == GL_UNSIGNED_INT ? 4u : E->type == GL_UNSIGNED_SHORT ? 2u : 1u;
    const size_t nb = (size_t)count * sz;
    const int w16 = E->type != GL_UNSIGNED_INT;
    const uint32_t bytes = ((uint32_t)count * (w16 ? 2u : 4u) + 63u) & ~63u;
    unsigned h;
    int i, slot;
    uint32_t off;
    if (ic_on < 0) {
        const char *e = getenv("DGL_TNL_IDXBUF");
        ic_on = tnt2.arch == 40 && !(e && *e == '0');
    }
    if (!ic_on || !E->p || E->count != count || count < 3)
        return 0;
    if (E->buf && (E->buf->usage != GL_STATIC_DRAW_ARB || E->buf->mapped))
        return 0;
    h = (unsigned)(((uintptr_t)E->p >> 1) ^ ((uint32_t)count * 2654435761u)) & (IC_HASH - 1);
    for (i = ic_head[h] - 1; i >= 0; i = ic[i].next - 1)
        if (ic[i].live && ic[i].p == E->p && ic[i].count == count && ic[i].type == E->type && ic[i].b == E->buf) {
            if (E->buf ? ic[i].serial == E->buf->serial && ic[i].gen == E->buf->gen
                       : words_eq(ic[i].shadow, E->p, nb)) {
                ic_hits++;
                *u16 = ic[i].u16;
                return ic[i].off;
            }
            ic[i].live = 0;                     /* (changed: copied again) */
            break;
        }
    if (!ic_block) {
        if (dgl_vram_alloc(IC_BYTES + 256u, &ic_block) != 0) {
            ic_block = 0;
            ic_on = 0;
            return 0;
        }
    }
    if (bytes > IC_BYTES / 4u)
        return 0;
    if (ic_used + bytes > IC_BYTES || ic_count == IC_SLOTS) {
        if (tnt2_sync(1000000) != 0)            /* (full: everything kept goes, once the chip has drawn from it) */
            return 0;
        ic_clear();
    }
    slot = ic_count;
    ic[slot].shadow = NULL;
    if (!E->buf && !(ic[slot].shadow = malloc(nb)))
        return 0;
    off = ((ic_block + 255u) & ~255u) + ic_used;
    if (E->type == GL_UNSIGNED_BYTE) {          /* (widened to 16 bits: the card has no 8-bit indices) */
        volatile uint32_t *d = (volatile uint32_t *)(tnt2_fb + off);
        const unsigned char *q = (const unsigned char *)E->p;
        GLsizei k;
        for (k = 0; k + 1 < count; k += 2)
            *d++ = (uint32_t)q[k] | (uint32_t)q[k + 1] << 16;
        if (count & 1)
            *d = q[count - 1];
    } else
        memcpy((void *)(tnt2_fb + off), E->p, nb);
    if (ic[slot].shadow)
        memcpy(ic[slot].shadow, E->p, nb);
    tnl_vbytes += bytes;
    ic_count++;
    ic_used += bytes;
    ic[slot].p = E->p, ic[slot].b = E->buf, ic[slot].type = E->type, ic[slot].count = count;
    ic[slot].serial = E->buf ? E->buf->serial : 0, ic[slot].gen = E->buf ? E->buf->gen : 0;
    ic[slot].off = off, ic[slot].u16 = w16, ic[slot].live = 1;
    ic[slot].next = ic_head[h], ic_head[h] = slot + 1;
    ic_made++;
    *u16 = w16;
    return off;
}

/* The value the NV40 adds to every index, set only when it changes (the NV30 hasn't the method: always 0 there) */
static void elem_base(int32_t b)
{
    if (tnt2.arch != 40 || (eb_known && eb_now == b))
        return;
    tnt2_curie_elem_base(b);
    eb_now = b, eb_known = 1;
}

/* (D5) The draw from the streaming area: its vertices vmin..vmax written once, the slots pointed at them, the indices
 * (rebased to vmin) or runs through the ring. 0 when it doesn't suit (small, sparse, too many vertices): inline. D6:
 * the arrays in their own types where nat_plan takes them (copied, not packed). -1: a position the draw uses isn't
 * finite (the copy's positions tested as written, dgl_tnl_nf_pos asked on a hit; nothing sent yet, the streaming
 * area's room not taken): the CPU's path. */
static int tnl_stream(GLenum mode, GLsizei count, const GLint *idx, GLint first, const int *comps, int fl)
{
    static uint32_t pairs[1024];
    GLint vmin, vmax;
    uint32_t nv, bytes, base, off[16], m, p;
    int i, k, at, nat;
    unsigned nf;
    nlay L;
    if (sa_on < 0) {
        const char *e = getenv("DGL_TNL_STREAM");
        sa_on = !(e && *e == '0');              /* (VTXBUF on the NV34 too since D6: inline lost to the CPU) */
    }
    if (!sa_on || count <= 8)
        return 0;
    if (idx) {
        vmin = vmax = idx[0];
        for (i = 1; i < count; i++) {
            if (idx[i] < vmin) vmin = idx[i];
            if (idx[i] > vmax) vmax = idx[i];
        }
    } else
        vmin = first, vmax = first + count - 1;
    nat = nat_plan(&L, comps);
    if (!nat && (comps[8] == 4 || comps[9] == 4 || (comps[10] | comps[11] | comps[12] | comps[13] | comps[14] |
                                                    comps[15])))
        return 0;                               /* (a set of four: its raw q only by the native copy; D7-D9's sets
                                                 * 2-7 likewise) */
    {   /* (static buffers: from their kept copy, the indices as they are) */
        bkey key;
        uint32_t kept;
        if (vmax < 65535 && bc_key(&key, comps, nat) &&
            (kept = bc_get(&key, vmax, fl, nat ? &L : NULL, &nv, &nf)) != 0) {
            if ((nf >> 31) && !dgl_tnl_nf_pos(count, idx, first))
                return -1;
            vmin = 0;
            base = kept;
            bytes = 0;
            goto draw;
        }
    }
    nv = (uint32_t)(vmax - vmin + 1);
    bytes = nat ? nat_bytes(&L, nv) : (nv * (uint32_t)fl * 4u + 15u) & ~15u;
    if (nv > 65535u || bytes > SA_PART || (idx && nv > 4u * (uint32_t)count))
        return 0;
    if (!sa_off) {
        if (dgl_vram_alloc(SA_SIZE + 256u, &sa_block) != 0) {
            sa_on = 0;
            warn_once(8, "no room for the streaming area: every draw inline");
            return 0;
        }
        sa_off = (sa_block + 255u) & ~255u;
        sa_n = 0;
        memset(sa_mark, 0, sizeof sa_mark);
    }
    if (sa_room(bytes) != 0)
        return 0;
    base = sa_off + sa_n;
    if (nat)
        nf = nat_copy(&L, vmin, nv, base, off);
    else {
        volatile uint32_t *d = (volatile uint32_t *)(tnt2_fb + base);
        float o[16];
        uint32_t w[16];
        GLint vi;
        pack_nf = 0;
        for (vi = vmin; vi <= vmax; vi++) {
            const int n = tnl_pack(o, vi, comps);
            memcpy(w, o, (size_t)n * 4u);
            for (k = 0; k < n; k++)
                *d++ = w[k];
        }
        tnl_vbytes += nv * (uint32_t)fl * 4u;
        nf = pack_nf;
    }
    if ((nf >> 31) && !dgl_tnl_nf_pos(count, idx, first))
        return -1;                              /* (sa_n moves only once drawn: the copy is left as nothing's) */
draw:
    if (nat) {
        if (!bytes)                             /* (kept: the blocks after its start, as nat_copy laid them) */
            nat_offsets(&L, base, nv, off);
        PROF_SWITCH(PROF_D_SETUP);
        nat_send(&L);
    } else {
        memset(off, 0, sizeof off);
        for (at = 0, i = 0; i < 16; i++)
            if (comps[i]) {
                off[i] = base + (uint32_t)at * 4u;
                at += i == 3 ? 1 : comps[i];
            }
        PROF_SWITCH(PROF_D_SETUP);
        packed_fmt(comps);
    }
    tnt2_rankine_vtxbuf(off);
    if (idx) {                                  /* (D6: from video memory where kept; the index added: -vmin) */
        int u16;
        const uint32_t io = ic_get(count, &u16);
        if (io) {
            elem_base(-vmin);
            tnt2_curie_idxbuf_draw((int)mode, io, u16, 0, (uint32_t)count);
            goto drawn;
        }
    }
    elem_base(0);
    tnt2_rankine_prim_begin((int)mode);
    if (idx) {
        int np = 0;
        for (i = 0; i + 1 < count; i += 2) {
            pairs[np++] = (uint32_t)(idx[i + 1] - vmin) << 16 | (uint32_t)(idx[i] - vmin);
            if (np == 1024) {
                tnt2_rankine_elements16(pairs, np);
                np = 0;
            }
        }
        if (np)
            tnt2_rankine_elements16(pairs, np);
        if (count & 1)
            tnt2_rankine_element32((uint32_t)(idx[count - 1] - vmin));
    } else
        tnt2_rankine_batch((uint32_t)(first - vmin), (uint32_t)count);
    tnt2_rankine_prim_end();
drawn:
    if (bytes) {                                /* (streamed: its quarters fenced) */
        m = tnt2_mark();
        for (p = sa_n / SA_PART; p <= (sa_n + bytes - 1u) / SA_PART; p++)
            sa_mark[p] = m;
        sa_n += bytes;
        tnl_streamed_n++;
    }
    return 1;
}

/* The draw inline through the ring (tnl_pack's vertices, TNL_STAGE floats a packet). One packet's: packed, its
 * positions tested as packed, then sent; several packets': their positions looked at first (dgl_tnl_nf_pos), as a
 * draw begun can't be taken back. 0: a position the draw uses isn't finite, nothing sent (the CPU's path). */
static int tnl_inline(GLenum mode, GLsizei count, const GLint *idx, GLint first, const int *comps, int fl)
{
    const int one = count < TNL_STAGE / fl;     /* ((count + 1) * fl <= TNL_STAGE: the loop's packet never full) */
    int nb = 0, i;
    tnl_inline_n++;
    if (one) {
        pack_nf = 0;
        for (i = 0; i < count; i++)
            tnl_pack(tnl_buf + i * fl, idx ? idx[i] : first + i, comps);
        if ((pack_nf >> 31) && !dgl_tnl_nf_pos(count, idx, first))
            return 0;
        nb = count;
    } else if (!dgl_tnl_nf_pos(count, idx, first))
        return 0;
    packed_fmt(comps);                          /* (D6: the inline vertices' layout, after a native draw's) */
    tnt2_rankine_prim_begin((int)mode);
    for (i = one ? count : 0; i < count; i++) {
        tnl_pack(tnl_buf + nb * fl, idx ? idx[i] : first + i, comps);
        if (++nb * fl + fl > TNL_STAGE) {
            PROF_SWITCH(PROF_D_SETUP);          /* (into the ring) */
            tnt2_rankine_prim_data(tnl_buf, nb, fl);
            PROF_SWITCH(PROF_D_XFORM);
            nb = 0;
        }
    }
    PROF_SWITCH(PROF_D_SETUP);
    if (nb)
        tnt2_rankine_prim_data(tnl_buf, nb, fl);
    tnt2_rankine_prim_end();
    return 1;
}

static int tnl_prog_draw(GLenum mode, GLsizei count, const GLint *idx, GLint first);   /* (D7-D9, below) */
static int pstate_frag(void);
static uint32_t pr_vp_or;

static int tnl_draw(GLenum mode, GLsizei count, const GLint *idx, GLint first)
{
    static const float kc[1][4] = { { 0.0f, 1.0f, -1.0f, 0.0f } };   /* (nv40vp's own constant) */
    const dgl_ffv_entry *e;
    tnl_vpc *c = NULL;
    int lo, hi, i, ci, sig, comps[16], fl, nb;
    unsigned long tris;
    if (!tnl_enabled() || !dgl_ctx.active || !rg_tnt2.active)
        return 0;
    if (dgl_gl.vp_enabled | dgl_gl.fp_enabled | dgl_prog_route) {  /* (D7-D9: programs, P3b; the NV30's from P4) */
        if (tnt2.arch < 30 || tnt2_ring_stuck || count < 3 || mode < GL_TRIANGLES || mode > GL_POLYGON)
            return 0;
        return tnl_prog_draw(mode, count, idx, first);
    }
    if (count < 3 || mode < GL_TRIANGLES || mode > GL_POLYGON) {
        tnl_no[0]++;
        return 0;
    }
    if (tnt2_ring_stuck) {
        warn_once(10, "the ring stopped moving: the card's transform no longer used (DGL_TNL_TRACE=1 names the "
                      "programs sent)");
        return 0;
    }
    if (dgl_gl.polygon_mode != GL_FILL || (dgl_gl.offset_fill && !hw_offset_ok()) ||
        (dgl_gl.lighting && dgl_gl.light_two_side) ||
        ((dgl_gl.texture_cube[0] || dgl_gl.texture_cube[1]) && !nv_d10b())) {   /* (D10b: cube maps by texgen too) */
        tnl_no[1]++;
        return 0;                               /* (the CPU's path: its offsets and faces) */
    }
    if (!dgl_tnl_nf_state())
        return 0;                               /* (the matrix or a clip plane not finite: the CPU's path drops it) */
    if (!tnl_now) {
        flush();                                /* (the CPU path's triangles first) */
        tnl_now = 1;
        valid_ok = 0;
        tvp_ok = tattr_ok = trast_ok = 0;
        tvp_cur = -1;
    }
    validate();
    engine_offset(1);                           /* (the polygon offset by the chip: the CPU path's is per window vertex) */
    if (!(e = dgl_ffv_current(&lo, &hi))) {
        tnl_no[3]++;
        cpu_mode();
        return 0;
    }
    sig = nunits | (nunits > 0 ? unit_src[0] << 2 : 0) | (nunits > 1 ? unit_src[1] << 3 : 0) | (fogging ? 16 : 0);
    for (i = 0; i < TNL_VPC; i++)
        if (vpc[i].serial == e->serial && vpc[i].sig == sig) {
            c = &vpc[i];
            break;
        }
    if (!c) {
        vp_remap(tnl_prog, &e->prog);
        if ((tnt2.arch == 30 ? nv30_vp_compile(tnl_prog, 0, tnl_vp) : nv40_vp_compile(tnl_prog, 0, tnl_vp)) != 0 ||
            (tnl_vp->attrib_en & ~TNL_ATTRS)) {
            warn_once(11, tnl_vp->error ? tnl_vp->error : "a program reading an input not sent: the CPU's path");
            cpu_mode();
            return 0;
        }
        if (vp_slot_next + tnl_vp->n > (tnt2.arch == 30 ? NV30VP_MAX_INST : NV40VP_MAX_INST)) {
            for (i = 0; i < TNL_VPC; i++)
                vpc[i].serial = 0;              /* (the slots used again: loads follow the draws in the stream) */
            vp_slot_next = 16;
            tvp_cur = tconst_of = -1;
        }
        c = &vpc[vpc_next];
        if (tvp_cur == vpc_next)
            tvp_cur = -1;
        if (tconst_of == vpc_next)
            tconst_of = -1;
        vpc_next = (vpc_next + 1) % TNL_VPC;
        c->serial = e->serial, c->sig = (uint16_t)sig, c->slot = (uint16_t)vp_slot_next, c->n = (uint16_t)tnl_vp->n;
        c->kconst = (int16_t)tnl_vp->kconst, c->kbase = 0;
        c->attrib_en = (uint16_t)tnl_vp->attrib_en, c->result_en = tnl_vp->result_en;
        tnt2_curie_vp_load(c->slot, tnl_vp->w, tnl_vp->n);
        vp_slot_next += tnl_vp->n;
        tnl_vs_made++;
        if (tnl_trace)
            DGL_WARN("DGL-TNL program %u sets %02x at slot %d: %d instructions, %d temps, %d constants, inputs %04lx "
                     "outputs %08lx", e->serial, sig, c->slot, c->n, tnl_vp->temps, e->table.n,
                     (unsigned long)c->attrib_en, (unsigned long)c->result_en);
    }
    ci = (int)(c - vpc);
    if (tvp_cur != ci) {
        tnt2_curie_vp_start(c->slot, c->attrib_en, c->result_en, tnt2.arch == 30 ? 0x13u : 0x11u);   /* (Mesa's) */
        tvp_cur = ci;
    }
    if (tconst_of != ci) {
        tnt2_curie_vp_const(0, (const float (*)[4])e->table.v, e->table.n);
        if (c->kconst >= 0)
            tnt2_curie_vp_const(c->kconst, kc, 1);
        tconst_of = ci;
    } else if (lo <= hi)
        tnt2_curie_vp_const(lo, (const float (*)[4])(e->table.v + lo), hi - lo + 1);
    {   /* the viewport (validate's terms), the depth range they span, the rectangle with y down */
        const float t[6] = { vx_o, vy_o, vz_o, vx_s, vy_s, vz_s };
        const int r[4] = { dgl_gl.viewport[0], rows_up ? dgl_gl.viewport[1]   /* (D10: a framebuffer's rows up) */
                                               : dgl_ctx.height - (dgl_gl.viewport[1] + dgl_gl.viewport[3]),
                           dgl_gl.viewport[2], dgl_gl.viewport[3] };
        if (!tvp_ok || memcmp(t, tvp_last, sizeof t) || memcmp(r, tvp_rect, sizeof r)) {
            tnt2_curie_viewport(t, t + 3, r[0], r[1], r[2], r[3]);
            memcpy(tvp_last, t, sizeof t), memcpy(tvp_rect, r, sizeof r);
            tvp_ok = 1;
        }
    }
    {   /* culling (GL's front face as it is: the card's facing allows for the viewport's flip, t05), shading,
         * clip planes */
        uint32_t r[6];
        r[0] = (uint32_t)!!dgl_gl.cull_face, r[1] = (uint32_t)dgl_gl.cull_mode;
        r[2] = (uint32_t)(rows_up ? (dgl_gl.front_face == GL_CCW ? GL_CW : GL_CCW)   /* (D10: rows up turn it) */
                                  : dgl_gl.front_face);
        /* (flat: GL's provoking vertex, a polygon's first (FLATSHADE_FIRST), the rest's last: t49) */
        r[3] = dgl_gl.shade_model != GL_FLAT ? 0u : mode == GL_POLYGON ? 2u : 1u, r[4] = 0, r[5] = 0;
        for (i = 0; i < 6; i++)
            if (e->key.clip >> i & 1u)
                r[5] |= 2u << (4 * i);
        if (!trast_ok || memcmp(r, trast_last, sizeof r)) {
            tnt2_curie_raster((int)r[0], r[1], r[2], (int)r[3], 0, r[5]);
            memcpy(trast_last, r, sizeof r);
            trast_ok = 1;
        }
    }
    memset(comps, 0, sizeof comps);
    /* (the ring's words are the cost, D4's measure: positions without w when the arrays have none, the colour as four
     * bytes in one word) */
    comps[0] = dgl_draw_from_arrays() && dgl_pl_v.size <= 3 ? 3 : 4;
    if (c->attrib_en & 0x4u)
        comps[2] = 3;
    if (c->attrib_en & 0x8u)
        comps[3] = 4;
    if (c->attrib_en & 0x100u)
        comps[8] = e->key.texr_used ? 3 : 2;
    if (c->attrib_en & 0x200u)
        comps[9] = e->key.texr_used ? 3 : 2;
    for (fl = 0, i = 0; i < 16; i++)
        fl += i == 3 && comps[3] ? 1 : comps[i];
    PROF_SWITCH(PROF_D_XFORM);                  /* (the vertices fetched: the front end's stage for it) */
    nb = tnl_stream(mode, count, idx, first, comps, fl);
    if (nb < 0 || (!nb && !tnl_inline(mode, count, idx, first, comps, fl))) {
        cpu_mode();                             /* (a position not finite: the CPU's path drops its primitives) */
        return 0;
    }
    tris = mode == GL_TRIANGLES ? (unsigned long)count / 3u : mode == GL_QUADS ? (unsigned long)count / 4u * 2u :
           mode == GL_QUAD_STRIP ? (unsigned long)(count - 2) / 2u * 2u : (unsigned long)count - 2u;
    dgl_prims.tris_in += tris;
    if (!tnl_draws_n++)
        DGL_WARN("DGL-NV%d the card's own transform draws", tnt2.arch);
    tnl_tris_n += tris;
    return 1;
}

/* (D7-D9, P3b) A program draw by the card's transform: the ARB vertex program (or the fixed function's) by nv40vp,
 * its generic attributes on the slots they alias (Mesa's: generic n on attribute n; generic 0 the position), every
 * slot read sent as four floats from dgl_prog_fetch (the inline path: arrays and immediate mode);
 * the fragment program nvfp.c's as pstate sends it for the CPU path. 0: the CPU's path (progdraw.c) */
/* A vertex program with its generic attributes on the slots they alias (dst a copy of src): 0, or -1 when a slot is
 * read both as itself and as its generic */
D79 static int vp_generics(pir_prog *dst, const pir_prog *src)
{
    uint32_t conv = 0, gen = 0;
    int i, j;
    *dst = *src;
    for (i = 0; i < dst->n; i++)
        for (j = 0; j < 3; j++) {
            pir_src *q = &dst->ins[i].s[j];
            if (q->file != PIR_INPUT)
                continue;
            if (q->index >= PIR_VI_GENERIC0) {
                q->index = (int16_t)(q->index - PIR_VI_GENERIC0);
                gen |= 1u << q->index;
            } else
                conv |= 1u << q->index;
        }
    return conv & gen & ~1u ? -1 : 0;
}

/* (D7/D8) What a program costs on the chip: nvfp.c's or nv40vp.c's compile (GL_PROGRAM_NATIVE_*); a vertex program
 * over the limits still draws (by the CPU, progdraw.c), a fragment program's draws are skipped */
D79 static void nv_prog_native(const pir_prog *p, dgl_prog_native *n)
{
    static tnt2_nvfp *f;                        /* (the compiles' room: at the first query) */
    static pir_prog *q;
    static nv40_vp *v;
    int i;
    memset(n, 0, sizeof *n);
    if (!f && (!(f = (tnt2_nvfp *)malloc(sizeof *f)) || !(q = (pir_prog *)malloc(sizeof *q)) ||
               !(v = (nv40_vp *)malloc(sizeof *v)))) {
        free(f), free(q);
        f = NULL, q = NULL;
        return;
    }
    for (i = 0; i < 32; i++)
        n->attribs += (int)(p->inputs >> i & 1u);
    n->params = p->nconsts, n->addr = p->uses_addr, n->indirections = 1;
    if (p->kind == PIR_FRAGMENT) {
        n->under_limits = tnt2_nvfp_compile(p, tnt2.arch == 40, f) == 0;
        n->instructions = f->insns, n->temps = f->regs;
        for (i = 0; i < p->n; i++)
            n->tex += p->ins[i].op == PIR_TEX || p->ins[i].op == PIR_TXB || p->ins[i].op == PIR_TXP;
        n->alu = n->instructions - n->tex;
        return;
    }
    n->under_limits = vp_generics(q, p) == 0 &&
                      (tnt2.arch == 30 ? nv30_vp_compile(q, kbase_of(q), v) : nv40_vp_compile(q, kbase_of(q), v)) == 0;
    n->instructions = v->n, n->temps = v->temps;
    n->alu = n->instructions;
}

static int pfmt_last[16];
static uint32_t tres_last;
static unsigned long tnl_prog_draws;
D79 static int tnl_prog_draw(GLenum mode, GLsizei count, const GLint *idx, GLint first)
{
    static const float kc[1][4] = { { 0.0f, 1.0f, -1.0f, 0.0f } };
    static const int zero[16];
    const dgl_program *vp;
    const pir_prog *src;
    const float (*tab)[4];
    int ntab, lo = 0, hi = -1, i, ci, comps[16], fl, nb, two = 0, q4;
    unsigned serial, sig, hs;
    uint32_t clip = 0;
    tnl_vpc *c = NULL;
    unsigned long tris;
    if (dgl_gl.polygon_mode != GL_FILL || (dgl_gl.offset_fill && !hw_offset_ok())) {   /* (immediate mode too: dgl_prog_fetch reads
                                                                         * it, and the fixed function's engine takes
                                                                         * it: ARB_position_invariant's passes agree
                                                                         * under GL_EQUAL at Z24 (t55 on the FX 5200)) */
        tnl_no[1]++;
        return 0;
    }
    if (!dgl_tnl_nf_state())
        return 0;                               /* (progdraw.c's path drops such a program's primitives) */
    if ((vp = dgl_prog_current(PIR_VERTEX, &lo, &hi)) != NULL) {
        src = &vp->ap->prog, tab = (const float (*)[4])vp->ap->tab.v, ntab = vp->ap->tab.n;
        serial = vp->serial, sig = 0x100u;
        two = dgl_gl.vp_two_side;
        if (dgl_gl.clip_enabled)
            return 0;                           /* (user clip planes under a vertex program: the CPU's) */
    } else {
        const dgl_ffv_entry *e = dgl_ffv_current(&lo, &hi);
        if (!e)
            return 0;
        src = &e->prog, tab = (const float (*)[4])e->table.v, ntab = e->table.n;
        serial = e->serial, sig = 0x200u;
        two = dgl_gl.lighting && dgl_gl.light_two_side;
        for (i = 0; i < 6; i++)
            if (e->key.clip >> i & 1u)
                clip |= 2u << (4 * i);
    }
    /* the program with its generic attributes on their slots (refused when a slot is read both ways): the one on
     * first (most draws'), before the 16 are looked through; an empty entry's serial 0 never matches */
    if ((unsigned)tvp_cur < TNL_VPC && vpc[tvp_cur].serial == serial && vpc[tvp_cur].sig == sig)
        c = &vpc[tvp_cur];
    else
        for (i = 0; i < TNL_VPC; i++)
            if (vpc[i].serial == serial && vpc[i].sig == sig) {
                c = &vpc[i];
                break;
            }
    if (!c) {
        if (vp_generics(tnl_prog, src) != 0) {
            warn_once(12, "a vertex program reading an attribute both as itself and as the generic it aliases: the "
                          "CPU's path");
            return 0;
        }
        if ((tnt2.arch == 30 ? nv30_vp_compile(tnl_prog, kbase_of(tnl_prog), tnl_vp)
                             : nv40_vp_compile(tnl_prog, kbase_of(tnl_prog), tnl_vp)) != 0) {
            warn_once(13, tnl_vp->error ? tnl_vp->error : "a vertex program the card can't run: the CPU's path");
            return 0;
        }
        if (vp_slot_next + tnl_vp->n > (tnt2.arch == 30 ? NV30VP_MAX_INST : NV40VP_MAX_INST)) {
            for (i = 0; i < TNL_VPC; i++)
                vpc[i].serial = 0;
            vp_slot_next = 16;
            tvp_cur = tconst_of = -1;
        }
        c = &vpc[vpc_next];
        if (tvp_cur == vpc_next)
            tvp_cur = -1;
        if (tconst_of == vpc_next)
            tconst_of = -1;
        vpc_next = (vpc_next + 1) % TNL_VPC;
        c->serial = serial, c->sig = (uint16_t)sig, c->slot = (uint16_t)vp_slot_next, c->n = (uint16_t)tnl_vp->n;
        c->kconst = (int16_t)tnl_vp->kconst, c->attrib_en = (uint16_t)tnl_vp->attrib_en, c->result_en = tnl_vp->result_en;
        c->kbase = (uint8_t)kbase_of(tnl_prog);
        tnt2_curie_vp_load(c->slot, tnl_vp->w, tnl_vp->n);
        vp_slot_next += tnl_vp->n;
        tnl_vs_made++;
    }
    if (!tnl_now) {
        flush();
        tnl_now = 1;
        valid_ok = 0;
        tvp_ok = tattr_ok = trast_ok = 0;
        tvp_cur = -1;
    }
    engine_offset(1);                           /* (the polygon offset by the chip: the CPU path's is per window vertex) */
    if (!pstate_frag())                         /* (the fragment program, its units, the state) */
        return 0;
    ci = (int)(c - vpc);
    {
        /* the outputs the fragment program reads enabled too (Mesa's vp->or | fp->vp_or) */
        const uint32_t res = c->result_en | pr_vp_or;
        if (tvp_cur != ci || res != tres_last) {
            tnt2_curie_vp_start(c->slot, c->attrib_en, res, tnt2.arch == 30 ? 0x13u : 0x11u);  /* (as tnl_draw's) */
            tvp_cur = ci, tres_last = res;
        }
    }
    if (tconst_of != ci) {
        tnt2_curie_vp_const(c->kbase, tab, ntab);
        if (c->kconst >= 0)
            tnt2_curie_vp_const(c->kconst, kc, 1);
        tconst_of = ci;
    } else if (lo <= hi)
        tnt2_curie_vp_const(c->kbase + lo, tab + lo, hi - lo + 1);
    {
        const float t[6] = { vx_o, vy_o, vz_o, vx_s, vy_s, vz_s };
        const int r[4] = { dgl_gl.viewport[0], rows_up ? dgl_gl.viewport[1]
                                               : dgl_ctx.height - (dgl_gl.viewport[1] + dgl_gl.viewport[3]),
                           dgl_gl.viewport[2], dgl_gl.viewport[3] };
        if (!tvp_ok || memcmp(t, tvp_last, sizeof t) || memcmp(r, tvp_rect, sizeof r)) {
            tnt2_curie_viewport(t, t + 3, r[0], r[1], r[2], r[3]);
            memcpy(tvp_last, t, sizeof t), memcpy(tvp_rect, r, sizeof r);
            tvp_ok = 1;
        }
    }
    {
        uint32_t r[6];
        r[0] = (uint32_t)!!dgl_gl.cull_face, r[1] = (uint32_t)dgl_gl.cull_mode;
        r[2] = (uint32_t)(rows_up ? (dgl_gl.front_face == GL_CCW ? GL_CW : GL_CCW) : dgl_gl.front_face);
        r[3] = dgl_gl.shade_model != GL_FLAT ? 0u : mode == GL_POLYGON ? 2u : 1u, r[4] = (uint32_t)two, r[5] = clip;
        if (!trast_ok || memcmp(r, trast_last, sizeof r)) {
            tnt2_curie_raster((int)r[0], r[1], r[2], (int)r[3], (int)r[4], r[5]);
            memcpy(trast_last, r, sizeof r);
            trast_ok = 1;
        }
    }
    memset(comps, 0, sizeof comps);
    /* A set read from an array of four (GLOS Bench's Forest's instancing data in set 1) is streamed as it is, its q
     * included, where nat_plan copies the arrays in their own types (tnl_pack has no raw q): every Forest draw went
     * through the general path's dgl_prog_fetch, a vertex at a time, on the 7600 GT until 2026-12-11. A set with its
     * array off after a q other than 1 was given still takes the general path (the current q). */
    {
        static int set4 = -1;                   /* (DGL_TNL_SET4=0: such a set the general path's, as before) */
        if (set4 < 0) {
            const char *e = getenv("DGL_TNL_SET4");
            set4 = !(e && *e == '0');
        }
        q4 = !set4 ? 0 :
             (int)(dgl_draw_from_arrays() && dgl_gl.ta.enabled && dgl_gl.ta.size == 4 && (c->attrib_en & 0x100u)) |
             (int)(dgl_draw_from_arrays() && dgl_gl.ta1.enabled && dgl_gl.ta1.size == 4 && (c->attrib_en & 0x200u)) << 1;
    }
    hs = tnl_sets_on() ? c->attrib_en & 0xFC00u : 0u;     /* (sets 2-7 read: their slots too, natively; nat_sets) */
    if (!(c->attrib_en & ~(TNL_ATTRS | hs)) && !(src->inputs >> (PIR_VI_GENERIC0 + 1) & 0x7FFFu) &&
        !(dgl_gl.tq_used && (((c->attrib_en & 0x100u) && !dgl_gl.ta.enabled) ||
                             ((c->attrib_en & 0x200u) && !dgl_gl.ta1.enabled))) &&
        !((c->attrib_en & 0x100u) && dgl_gl.ta.enabled && dgl_gl.ta.size > 3 && !(q4 & 1)) &&
        !((c->attrib_en & 0x200u) && dgl_gl.ta1.enabled && dgl_gl.ta1.size > 3 && !(q4 & 2))) {
        /* (D10b: not when a set's current q matters, or an array of four the native copy can't take: the general
         * path's four floats; only the sets the program reads: an array of four left on for set 1 sent Forest's
         * draws that don't read it the general path's way too, 7,035 of its draws in 100 frames, 2026-12-11) */
        /* (only the attributes the fixed function's engine draws: its slots, kept buffers and streams, Echoes'
         * plants: many small draws from one buffer, local parameters between them) */
        comps[0] = dgl_draw_from_arrays() && dgl_pl_v.size <= 3 ? 3 : 4;     /* (immediate mode's w: tnl_draw's) */
        if (c->attrib_en & 0x4u)
            comps[2] = 3;
        if (c->attrib_en & 0x8u)
            comps[3] = 4;
        if (c->attrib_en & 0x100u)
            comps[8] = q4 & 1 ? 4 : dgl_gl.texr_used ? 3 : 2;
        if (c->attrib_en & 0x200u)
            comps[9] = q4 & 2 ? 4 : dgl_gl.texr_used ? 3 : 2;
        for (i = 10; i < 16; i++)
            if (hs >> i & 1u)
                comps[i] = 4;                   /* (as the array has them: nat_one takes its size) */
        for (fl = 0, i = 0; i < 16; i++)
            fl += i == 3 && comps[3] ? 1 : comps[i];
        nb = tnl_stream(mode, count, idx, first, comps, fl);
        if (nb < 0)
            return 0;                           /* (a position not finite: progdraw.c's path drops its primitives) */
        if (nb || (!q4 && !hs && tnl_inline(mode, count, idx, first, comps, fl)))
            goto counted;
        if (!q4 && !hs)
            return 0;
        memset(comps, 0, sizeof comps);         /* (not streamed: a set of four, or sets 2-7, by the general path
                                                 * below: tnl_pack has neither) */
    }
    for (fl = 0, i = 0; i < 16; i++)
        if (c->attrib_en >> i & 1u)
            comps[i] = 4, fl += 4;
    if (!fl)
        return 0;
    if (!dgl_tnl_nf_pos(count, idx, first))
        return 0;                               /* (dgl_prog_fetch's vertices, several packets: looked at first) */
    tnlp_fetched++;
    if (!tattr_ok || !pfmt_ok || memcmp(comps, pfmt_last, sizeof comps)) {
        tnt2_rankine_attrs(comps, zero);        /* (every slot four floats) */
        memcpy(pfmt_last, comps, sizeof comps);
        pfmt_ok = 1, tattr_ok = 1;
        fmt_packed_ok = fmt_nat_ok = 0, con_ok = 0;     /* (the fixed function's formats sent again after) */
    }
    tnt2_rankine_prim_begin((int)mode);
    for (nb = 0, i = 0; i < count; i++) {
        float in[PIR_VI_COUNT][4];
        float *o = tnl_buf + nb * fl;
        int k = 0, sl;
        dgl_prog_fetch(idx ? idx[i] : first + i, in);
        for (sl = 0; sl < 16; sl++)
            if (comps[sl]) {
                /* (slot sl: the conventional attribute, or the generic aliasing it) */
                const float *v = sl && (src->inputs >> (PIR_VI_GENERIC0 + sl) & 1u) ? in[PIR_VI_GENERIC0 + sl]
                                                                                    : in[sl];
                memcpy(o + k, v, 4 * sizeof(float));
                k += 4;
            }
        if (++nb * fl + fl > TNL_STAGE) {
            tnt2_rankine_prim_data(tnl_buf, nb, fl);
            nb = 0;
        }
    }
    if (nb)
        tnt2_rankine_prim_data(tnl_buf, nb, fl);
    tnt2_rankine_prim_end();
counted:
    tris = mode == GL_TRIANGLES ? (unsigned long)count / 3u : mode == GL_QUADS ? (unsigned long)count / 4u * 2u :
           mode == GL_QUAD_STRIP ? (unsigned long)(count - 2) / 2u * 2u : (unsigned long)count - 2u;
    dgl_prims.tris_in += tris;
    if (!tnl_prog_draws++)
        DGL_WARN("DGL-NV%d the card's own transform draws programs' draws", tnt2.arch);
    tnl_tris_n += tris;
    return 1;
}

/* (profiled: the state as validation, the vertices' fetch as the front end's, the ring's writes as setup) */
static int rb_tnl(GLenum mode, GLsizei count, const GLint *idx, GLint first)
{
    int o = PROF_SWITCH(PROF_D_VALID), r = tnl_draw(mode, count, idx, first);
    PROF_BACK(o);
    return r;
}

/* ---- D7-D9: programs on the CPU path (progdraw.c's wide vertices; the NV40) ---------------------------------------
 * The draw's vertex program has run on the CPU (progdraw.c: an ARB vertex program or the fixed function's, clipped);
 * its results go as window-space vertices through a pass-through program carrying what the fragment program reads
 * (both colours, the fog coordinate, up to 8 sets, four floats each). The fragment program is the ARB one, or the
 * fixed function's (progfff.c) under a vertex program alone, compiled by nvfp.c and written with its constants into
 * a ring in video memory (a new place each time either changes; the ring reused after a sync). */
#define PFP_N 6
typedef struct { const void *src; unsigned serial; int ok; unsigned sets; tnt2_nvfp f; } pfp_t;   /* (sets: the
                                                 * coordinate sets it reads: the NV30's TEX_UNITS_ENABLE) */
static pfp_t *pfp;                              /* (PFP_N, allocated at the first program draw) */
static int pfp_next;
#define PR_SIZE (256u << 10)
static uint32_t pr_block, pr_n, pr_off = ~0u;   /* the ring, its next byte, the program in use (~0u: none of ours) */
static const pfp_t *pr_prog;
static uint32_t *pr_words;                      /* what was written at pr_off (TNT2_NVFP_WORDS, with pfp) */
static int pr_nw;
#define PB_FLOATS 48                            /* position, two colours, fog, 8 sets */
static float *pbatch;                           /* (BATCH_VERTS * PB_FLOATS, with pfp) */
static int pfloats, p_col1, p_fog;
static unsigned p_sets;                         /* the sets sent */
static unsigned long pdraws, pskipped;

D79 static void pflush(void)
{
    if (pnbatch) {
        tnt2_rankine_tris(pbatch, pnbatch, pfloats);
        pnbatch = 0;
    }
}

/* The fragment program the draw needs, compiled: the ARB one, else the fixed function's; NULL when it can't be */
D79 static pfp_t *pfp_get(const pir_prog **prog, const float (**k)[4])
{
    int lo, hi, i;
    const void *src;
    unsigned serial;
    const dgl_program *fp = dgl_prog_current(PIR_FRAGMENT, &lo, &hi);
    if (!pfp) {                                 /* (the program path's buffers: only when programs draw) */
        pfp = (pfp_t *)calloc(PFP_N, sizeof *pfp);
        pr_words = (uint32_t *)malloc(TNT2_NVFP_WORDS * sizeof *pr_words);
        pbatch = (float *)malloc((size_t)BATCH_VERTS * PB_FLOATS * sizeof *pbatch);
        if (!pfp || !pr_words || !pbatch) {
            free(pfp), free(pr_words), free(pbatch);
            pfp = NULL, pr_words = NULL, pbatch = NULL;
            return NULL;
        }
    }
    if (fp) {
        *prog = &fp->ap->prog, *k = (const float (*)[4])fp->ap->tab.v;
        src = fp->ap, serial = fp->serial;
    } else {
        const dgl_fff_entry *e = dgl_fff_current(&lo, &hi);
        if (!e)
            return NULL;
        *prog = &e->prog, *k = (const float (*)[4])e->table.v;
        src = e, serial = e->serial;
    }
    for (i = 0; i < PFP_N; i++)
        if (pfp[i].src == src && pfp[i].serial == serial)
            return pfp[i].ok ? &pfp[i] : NULL;
    i = pfp_next;
    pfp_next = (pfp_next + 1) % PFP_N;
    if (&pfp[i] == pr_prog)
        pr_prog = NULL, pr_off = ~0u;
    pfp[i].src = src, pfp[i].serial = serial;
    pfp[i].ok = tnt2_nvfp_compile(*prog, tnt2.arch == 40, &pfp[i].f) == 0;
    pfp[i].sets = (*prog)->inputs >> PIR_FI_TEX0 & 0xFFu;
    if (!pfp[i].ok)
        warn_once(14, "a fragment program over the chip's registers or instructions: its draws skipped");
    return pfp[i].ok ? &pfp[i] : NULL;
}

/* The program's words with its constants now, written to the ring when they differ from those in use */
D79 static void pfp_send(pfp_t *e, const float (*k)[4])
{
    tnt2_nvfp *f = &e->f;
    const uint32_t bytes = ((uint32_t)f->n * 4u + 255u) & ~255u;
    volatile uint32_t *d;
    int i;
    tnt2_nvfp_fill(f, k, (float)tg_h);
    if (pr_prog == e && pr_off != ~0u && pr_nw == f->n && !memcmp(pr_words, f->w, (size_t)f->n * 4u)) {
        if (!pr_active) {                       /* (in the ring still: made the program in use again) */
            tnt2_curie_fprog_use(pr_off, f->regs, f->control, tnt2.arch == 30 ? e->sets : f->tex_units);
            pr_active = 1;
            slot_cur = -1;
        }
        return;
    }
    if (!pr_block && dgl_vram_alloc(PR_SIZE + 256u, &pr_block) != 0) {
        pr_block = 0;
        return;
    }
    if (pr_n + bytes > PR_SIZE) {               /* (the ring again from its start: nothing queued may read it) */
        flush();
        pflush();
        tnt2_sync(1000000);
        pr_n = 0;
    }
    pr_off = ((pr_block + 255u) & ~255u) + pr_n;
    d = (volatile uint32_t *)(tnt2_fb + pr_off);
    for (i = 0; i < f->n; i++)
        d[i] = f->w[i];
    (void)d[0];
    pr_n += bytes;
    memcpy(pr_words, f->w, (size_t)f->n * 4u);
    pr_nw = f->n;
    pr_prog = e;
    tnt2_curie_fprog_use(pr_off, f->regs, f->control, tnt2.arch == 30 ? e->sets : f->tex_units);
    pr_active = 1;
    slot_cur = -1;                              /* (the fixed function's made the one in use again when it's next used) */
}

/* A program draw's fragment side sent: the state (validate's), the units the fragment program reads, the program,
 * COORD_CONVENTIONS; pr_vp_or the vertex outputs it reads (Mesa's fp->vp_or: COL0 0, COL1 1, FOGC 4, the sets 14 up).
 * 0 when it can't be drawn */
static uint32_t pr_vp_or;
static const pir_prog *pr_fprog;                /* the fragment program sent (its inputs: the layout's) */
D79 static int pstate_frag(void)
{
    const pir_prog *prog;
    const float (*k)[4];
    pfp_t *e;
    unsigned u;
    uint32_t cc;
    prog_mode = 1;
    validate();
    flush();
    if (!(e = pfp_get(&prog, &k))) {
        pskipped++;
        return 0;
    }
    for (u = 0; u < (unsigned)nv_units; u++)    /* (the units it reads: GL's image unit u on the chip's u) */
        if (e->f.tex_units >> u & 1u) {
            dgl_texture *t = dgl_unit_target_texture((int)u, prog_target(prog, u));   /* (D10b: by the target) */
            if (!unit_tex((int)u, (int)u, t))
                unit_off((int)u);
            p_units |= 1u << u;
        }
    valid_ok = 0;                               /* (the fixed function's units sent again at its next validate) */
    pfp_send(e, k);
    if (pr_prog != e || !pr_active)
        return 0;
    pr_fprog = prog;
    pr_vp_or = 1u | (prog->inputs >> PIR_FI_COL1 & 1u) << 1 | (prog->inputs >> PIR_FI_FOGC & 1u) << 4 |
               (prog->inputs >> PIR_FI_TEX0 & 0xFFu) << 14;
    cc = (uint32_t)tg_h | (e->f.wpos && !rows_up ? 0x1000u : 0u);  /* (fragment.position's y up, GL's) */
    if (cc != p_cc) {
        tnt2_rankine_coord_conv(cc);
        p_cc = cc;
    }
    return 1;
}

/* The CPU path's program draw: the fragment side, then the pass-through layout for what the program reads */
D79 static int pstate(void)
{
    const pir_prog *prog;
    unsigned sets, lay, u;
    int out[12], na = 0;
    uint32_t res = 1u;
    if (pready)
        return 1;
    if (tnl_now)
        tnl_leave();
    if (!pstate_frag())
        return 0;
    prog = pr_fprog;
    p_col1 = (int)(prog->inputs >> PIR_FI_COL1 & 1u), p_fog = (int)(prog->inputs >> PIR_FI_FOGC & 1u);
    sets = prog->inputs >> PIR_FI_TEX0 & 0xFFu;
    lay = sets | (unsigned)p_col1 << 8 | (unsigned)p_fog << 9;
    if (lay != p_lay) {
        out[na++] = 0, out[na++] = 1;
        if (p_col1) out[na++] = 2, res |= 2u;
        if (p_fog) out[na++] = 5, res |= 0x10u;
        for (u = 0; u < (unsigned)nv_units; u++)
            if (sets >> u & 1u)
                out[na++] = 7 + (int)u, res |= 0x4000u << u;
        tnt2_curie_layout_prog(na, out, res);
        p_lay = lay;
        p_sets = sets;
        pfloats = 4 * na;
        lay_n = lay_fog = -1;                   /* (the fixed function's layout sent again when it's next used) */
    }
    vfloats = pfloats;
    pdraws++;
    pready = 1;
    return 1;
}

/* A wide vertex to the window as the pass-through takes it: x, y, z, 1/w; the colour (and the second); fog; sets */
D79 static void pvert(const dgl_pvtx *p, const float *c0, const float *c1, float *v)
{
    const float iw = 1.0f / p->w;
    int k = 8, u;
    v[0] = p->x * iw * vx_s + vx_o, v[1] = p->y * iw * vy_s + vy_o, v[2] = p->z * iw * vz_s + vz_o, v[3] = iw;
    memcpy(v + 4, c0, 4 * sizeof(float));
    if (p_col1)
        memcpy(v + k, c1, 4 * sizeof(float)), k += 4;
    if (p_fog)
        v[k] = p->fog, v[k + 1] = 0.0f, v[k + 2] = 0.0f, v[k + 3] = 1.0f, k += 4;
    for (u = 0; u < nv_units; u++)
        if (p_sets >> u & 1u)
            memcpy(v + k, p->tex[u], 4 * sizeof(float)), k += 4;
}

D79 static void pput(const float *v)
{
    float *d = pbatch + (size_t)pnbatch * (size_t)pfloats;
    d[0] = v[0], d[1] = v[1], d[2] = v[2], d[3] = 1.0f / v[3];
    memcpy(d + 4, v + 4, (size_t)(pfloats - 4) * 4u);
    pnbatch++;
}

D79 static void ptri_out(const float *a, const float *b, const float *c)
{
    if (pnbatch + 3 > BATCH_VERTS)
        pflush();
    pput(a), pput(b), pput(c);
    tris++;
}

D79 static void nv_ptriangle(const dgl_pvtx *a, const dgl_pvtx *b, const dgl_pvtx *c, const dgl_pvtx *prov, int two_side)
{
    const dgl_pvtx *P[3];
    float v[3][PB_FLOATS];
    double area2, off;
    int i, front, flat = dgl_gl.shade_model == GL_FLAT;
    P[0] = a, P[1] = b, P[2] = c;
    if (!pstate())
        return;
    for (i = 0; i < 3; i++) {
        const float iw = 1.0f / P[i]->w;
        v[i][0] = P[i]->x * iw * vx_s + vx_o, v[i][1] = P[i]->y * iw * vy_s + vy_o;
    }
    area2 = ((double)v[1][0] - v[0][0]) * ((double)v[2][1] - v[0][1]) -
            ((double)v[2][0] - v[0][0]) * ((double)v[1][1] - v[0][1]);
    if (area2 == 0)
        return;
    front = (dgl_gl.front_face == GL_CCW) != rows_up ? area2 < 0 : area2 > 0;
    if (dgl_gl.cull_face && (dgl_gl.cull_mode == GL_FRONT_AND_BACK || (dgl_gl.cull_mode == GL_BACK) != front))
        return;
    for (i = 0; i < 3; i++) {
        const dgl_pvtx *cs = flat ? prov : P[i];
        const int back = two_side && !front;
        pvert(P[i], back ? cs->bcol[0] : cs->col[0], back ? cs->bcol[1] : cs->col[1], v[i]);
    }
    if ((off = offset_for(v[0], v[1], v[2])) != 0)
        for (i = 0; i < 3; i++) {
            const double z = v[i][2] + off;
            v[i][2] = (float)(z < 0 ? 0 : z > 1 ? 1 : z);
        }
    ptri_out(v[0], v[1], v[2]);
}

/* A square of the point's size (two triangles); with sprites on, the sets GL_COORD_REPLACE_ARB names run 0..1
 * across it from its top (GL's upper-left origin) */
D79 static void nv_ppoint(const dgl_pvtx *a)
{
    static const float cs[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    float v[4][PB_FLOATS], base[PB_FLOATS];
    const float h = (a->psize < 1.0f ? 1.0f : a->psize) * 0.5f;
    int k, u;
    if (!pstate())
        return;
    pvert(a, a->col[0], a->col[1], base);
    for (k = 0; k < 4; k++) {
        int at = 4 + 4 * (1 + p_col1 + p_fog);
        memcpy(v[k], base, sizeof base);
        v[k][0] = base[0] + (cs[k][0] ? h : -h), v[k][1] = base[1] + (cs[k][1] ? h : -h);
        for (u = 0; u < nv_units; u++)
            if (p_sets >> u & 1u) {
                if (dgl_gl.point_sprite && (dgl_gl.coord_replace >> u & 1u)) {
                    v[k][at] = cs[k][0], v[k][at + 1] = rows_up ? 1.0f - cs[k][1] : cs[k][1];
                    v[k][at + 2] = 0.0f, v[k][at + 3] = 1.0f;
                }
                at += 4;
            }
    }
    ptri_out(v[0], v[1], v[2]);
    ptri_out(v[0], v[2], v[3]);
}

/* A line: a quad of its width across its major axis, as GL widens lines */
D79 static void nv_pline(const dgl_pvtx *a, const dgl_pvtx *b)
{
    float v[4][PB_FLOATS];
    const float h = (dgl_gl.line_width < 1.0f ? 1.0f : dgl_gl.line_width) * 0.5f;
    int xmajor;
    if (!pstate())
        return;
    pvert(a, (dgl_gl.shade_model == GL_FLAT ? b : a)->col[0], (dgl_gl.shade_model == GL_FLAT ? b : a)->col[1], v[0]);
    pvert(b, b->col[0], b->col[1], v[2]);
    memcpy(v[1], v[0], sizeof v[0]);
    memcpy(v[3], v[2], sizeof v[2]);
    xmajor = fabsf(v[2][0] - v[0][0]) >= fabsf(v[2][1] - v[0][1]);
    if (xmajor)
        v[0][1] -= h, v[1][1] += h, v[2][1] += h, v[3][1] -= h;
    else
        v[0][0] -= h, v[1][0] += h, v[2][0] += h, v[3][0] -= h;
    ptri_out(v[0], v[1], v[2]);
    ptri_out(v[0], v[2], v[3]);
}

/* ---- D9: occlusion queries (the NV40): a report each query slot (32 bytes in video memory below 16 MB, QUERY_GET's
 * reach), its word 3 set before the chip writes it and cleared by the chip (Mesa's nv30_query.c) ------------------ */
#define QSLOTS 64
static uint32_t q_block, q_off;                 /* (q_off 0: none: the area not taken, or past 16 MB) */
static int q_dma;

D79 static int q_area(void)
{
    if (q_off)
        return 1;
    if (!q_block && dgl_vram_alloc(QSLOTS * 32u + 256u, &q_block) != 0) {
        q_block = 0;
        return 0;
    }
    q_off = (q_block + 255u) & ~255u;
    if (q_off + QSLOTS * 32u > 0x01000000u) {
        warn_once(15, "the occlusion queries' reports would lie past 16 MB of video memory: no counts");
        q_off = 0;
        return 0;
    }
    return 1;
}

D79 static void nv_query_begin(int slot)
{
    (void)slot;
    if (!q_area())
        return;
    flush();
    if (!q_dma) {
        tnt2_curie_query_dma();
        q_dma = 1;
    }
    tnt2_curie_query_begin();
}

D79 static void nv_query_end(int slot)
{
    volatile uint32_t *r;
    if (!q_off)
        return;
    flush();
    r = (volatile uint32_t *)(tnt2_fb + q_off + (uint32_t)(slot % QSLOTS) * 32u);
    r[0] = r[1] = r[2] = 0, r[3] = 0x01000000u;
    (void)r[3];
    tnt2_curie_query_end(q_off + (uint32_t)(slot % QSLOTS) * 32u);
}

D79 static int nv_query_poll(int slot, uint32_t *samples, int wait)
{
    volatile uint32_t *r;
    uint64_t t0;
    if (!q_off) {
        *samples = 0;
        return 1;
    }
    r = (volatile uint32_t *)(tnt2_fb + q_off + (uint32_t)(slot % QSLOTS) * 32u);
    t0 = sys_time_us();
    while (r[3] & 0xFF000000u) {
        if (!wait)
            return 0;
        if (sys_time_us() - t0 > 1000000u) {    /* (a report never written: said once, counted as nothing) */
            warn_once(15, "an occlusion query's report wasn't written within a second: counted as 0");
            *samples = 0;
            return 1;
        }
    }
    *samples = r[2];
    return 1;
}

static void install(void)
{
    const char *why;
    valid_ok = 0;
    nbatch = 0;
    target_now = ~0u;
    ms_n = 0;                                   /* (D3: a new context's heap) */
    lay_n = lay_fog = -1;
    slot_cur = -1;
    if (tnt2_rankine_init(&why) != 0)
        DGL_ERR("DGL-ERR nv30: Rankine didn't start: %s", why);
    if (tnt2.arch >= 30)                        /* (D9: no back faces' stencil left on from a context before) */
        tnt2_rankine_stencil_back(0, GL_ALWAYS, 0, 0xFF, 0xFF, GL_KEEP, GL_KEEP, GL_KEEP);
    dgl_sink.begin = rb_begin;
    dgl_sink.triangle = rb_triangle;
    dgl_sink.fast = rb_fast;
    dgl_sink.polygon = rb_polygon;
    dgl_sink.line = rb_line;
    dgl_sink.point = rb_point;
    dgl_sink.end = rb_end;
    dgl_sink.tnl = rb_tnl;                      /* (D4: DGL_TNL=1 on the NV40; else it says no at once) */
    if (tnt2.arch >= 30) {                      /* (D7-D9: programs' wide vertices; the NV30's from P4) */
        const char *f = getenv("DGL_NV_FFF");  /* (D8: the fixed function's triangles by progfff.c, as a check) */
        const char *a = getenv("DGL_NV_ARL");  /* (D10b, gap 1: ARL on the card, nv40vp.h's probe variants) */
        dgl_prog_route_all = f && f[0] == '1';
        dgl_prog_route_tgt = 0;
        dgl_prog_route_update();
        nv40_vp_arl_variant(a ? (unsigned)strtoul(a, NULL, 0) : 0u);
        nv_units_init();
        dgl_sink.ptriangle = nv_ptriangle;
        dgl_sink.pline = nv_pline;
        dgl_sink.ppoint = nv_ppoint;
    }
    prog_mode = valid_prog = pready = pr_active = 0;
    back_on = 0, cpu_ff = 0x901u;               /* (D9: the chip's state from tnt2_rankine_init) */
    hw_off = 0;                                 /* (and its polygon offset off) */
    q_dma = 0;                                  /* (DMA_QUERY bound again at the first query) */
    p_lay = ~0u, p_units = 0, p_cc = 0;
    pnbatch = 0;
    if (pfp)
        memset(pfp, 0, PFP_N * sizeof *pfp);
    pfp_next = 0;
    dgl_sink.tnl_imm = tnl_enabled();
    tnl_now = tvp_ok = tattr_ok = trast_ok = 0;
    memset(vpc, 0, sizeof vpc);
    vpc_next = 0, vp_slot_next = 16, tvp_cur = tconst_of = -1;
    sa_off = sa_block = sa_n = 0;               /* (D5: a new context's heap; taken at the first streamed draw) */
    bc_block = 0;                               /* (its copies forgotten: kc_init again with the block) */
    ic_clear();                                 /* (D6: the index copies with it; the element base sent again) */
    ic_block = 0, eb_known = 0;
    memset(bc_head, 0, sizeof bc_head);
}

static uint32_t ub(float v)
{
    float f = v * 255.0f + 0.5f;
    return f <= 0.0f ? 0u : f >= 255.0f ? 255u : (uint32_t)f;
}

/* Clears by the 2D engine, in the scissor: colour (the colour mask by the write mask), and the depth buffer, the
 * depth's and the stencil's bits each by its own (Z24S8: the depth in the top 24 bits, the stencil the low 8). */
static void clear(GLbitfield mask)
{
    int c[4];
    unsigned bits = 0;
    uint32_t colour = 0, depth = 0;
    int masked = 0;
    if (!dgl_ctx.active || !rg_tnt2.active)
        return;
    tnl_leave();                                        /* (D4: the masked quad's window coordinates) */
    validate();                                         /* (the target set) */
    flush();
    scissor(0, c);
    tnt2_rankine_scissor(c[0], c[1], c[2], c[3]);
    if ((mask & GL_COLOR_BUFFER_BIT) && tg_cbytes) {   /* (D10: the target's: a framebuffer object's, or none) */
        const GLfloat *k = dgl_gl.clear_color;
        const GLboolean *m = dgl_gl.color_mask;
        if (tg_cbytes == 4)
            colour = ub(k[3]) << 24 | ub(k[0]) << 16 | ub(k[1]) << 8 | ub(k[2]);
        else
            colour = (ub(k[0]) >> 3) << 11 | (ub(k[1]) >> 2) << 5 | (ub(k[2]) >> 3);
        if (m[0] && m[1] && m[2] && (m[3] || tg_cbytes != 4))
            bits |= 0xF0u;
        else if (m[0] || m[1] || m[2] || m[3])
            masked = 1;                                 /* (Rankine's clear ignores the colour mask: drawn below) */
    }
    if (tg_zbits) {
        const int dz = (mask & GL_DEPTH_BUFFER_BIT) && dgl_gl.depth_mask;
        const int ds = (mask & GL_STENCIL_BUFFER_BIT) && tg_zbits == 24 && tg_stencil;
        double d = dgl_gl.clear_depth < 0 ? 0 : dgl_gl.clear_depth > 1 ? 1 : dgl_gl.clear_depth;
        if (dz)
            bits |= 1u;
        if (ds) {
            bits |= 2u;
            if ((dgl_gl.stencil_writemask & 255u) != 255u)
                warn_once(7, "a stencil clear under a partial write mask clears every bit");
        }
        depth = tg_zbits == 24 ? (uint32_t)(d * 16777215.0 + 0.5) << 8 | ((uint32_t)dgl_gl.clear_stencil & 255u)
                                         : (uint32_t)(d * 65535.0 + 0.5);
    }
    if (bits)
        tnt2_rankine_clear(colour, depth, bits);
    if (masked) {
        /* the colour under the mask: a quad of the clear colour over the scissor, every test off */
        static const tnt2_stage none[2];
        float env[2][4], v[6][8];
        static const int cx[6] = { 0, 1, 1, 0, 1, 0 }, cy[6] = { 0, 0, 1, 0, 1, 1 };
        int i;
        memset(env, 0, sizeof env);
        tnt2_rankine_depth(0, GL_ALWAYS, 0);
        tnt2_rankine_stencil(0, GL_ALWAYS, 0, 0xFF, 0xFF, GL_KEEP, GL_KEEP, GL_KEEP);
        tnt2_rankine_blend(0, GL_ONE, GL_ZERO);
        tnt2_rankine_alpha_test(0, GL_ALWAYS, 0);
        unit_off(0);
        unit_off(1);
        layout(0, 0);
        program(0, none, env, 0, 0, 1, NULL);
        for (i = 0; i < 6; i++) {
            v[i][0] = (float)(cx[i] ? c[2] : c[0]), v[i][1] = (float)(cy[i] ? c[3] : c[1]), v[i][2] = 0, v[i][3] = 1;
            v[i][4] = dgl_gl.clear_color[0], v[i][5] = dgl_gl.clear_color[1], v[i][6] = dgl_gl.clear_color[2];
            v[i][7] = dgl_gl.clear_color[3];
        }
        tnt2_rankine_tris(&v[0][0], 6, 8);
    }
    valid_ok = 0;                                       /* (the scissor and the state set again at the next draw) */
}

static void caps(dgl_caps *c)
{
    static char name[64];
    memset(c, 0, sizeof *c);
    strcpy(name, "NVIDIA ");
    strncat(name, tnt2.name ? tnt2.name : "GeForce FX (NV34)", sizeof name - 8);
    c->renderer = name;
    c->texture_units = 2;
    c->max_texture_size = 2048;
    c->dot3 = 1;                                /* (GL_ARB_texture_env_dot3: DP3) */
    /* (D1: 16x on the NV40 family, drawn on p4cuda's 7600 GT; the NV30's 8x not offered: m925g's to prove it on) */
    if (tnt2.arch == 40) {
        const char *e = getenv("DGL_NV_FILTOPT");  /* (the NV40's filter optimisation word, an experiment's) */
        c->max_anisotropy = 16;
        c->max_lod_bias = 15;                   /* (TEX_FILTER's 13 bits: -16 to +15.996; Mesa's 15) */
        c->max_samples = 4;                     /* (D3: 2 or 4: GL_SAMPLES says) */
        c->cube = c->rect = c->npot = 1;        /* (D10b: Mesa's layouts; the 7600 GT's B1 session decides) */
        c->packed_ds = 1;                       /* (Z24S8: the stencil its low byte) */
        c->fbo_levels = 1;                      /* (swizzled levels and cube faces whose offsets are 64-byte aligned) */
        c->fbo_blit = 1;                        /* (the CPU's, into the card's memory: blit) */
        c->fbo_samples = 4;                     /* (renderbuffers 2x and 4x in the window's layout, read back averaged) */
        c->fbo = 1;                             /* (D10: swizzled framebuffer objects, depth textures, the compare) */
        c->depth_tex = 1;
        c->border_clamp = 1;
        c->proj_tex = 1;                        /* (TXP: q divided at each pixel) */
        /* (D7-D9, P3a: programs on the CPU path: vertex programs by progdraw.c, fragment programs by nvfp.c; 8 sets,
         * 8 units until DRK4 proves units 8-15; sprites as quads) */
        c->arb_vp = c->arb_fp = 1;
        c->tex_coords = 8;
        nv_units_init();
        c->tex_image_units = nv_units;
        c->point_sprite = 1;
        c->stencil_sides = 2;                   /* (D9: STENCIL(1), the back faces'; GL's wrap operations as they are) */
        c->stencil_wrap = 1;
        c->occlusion_query = 32;                /* (D9: QUERY_GET's report, its 32-bit count) */
        if (e && *e)
            tnt2_rk_filtopt40 = (uint32_t)strtoul(e, NULL, 0);
    }
    if (tnt2.arch == 30) {                      /* (D7-D9, P4: the FX 5200: as the NV40's, nvfp.c's NV30 words and
                                                 * nv30_vp_compile; D10b: 16 units, t57 on bench G) */
        c->arb_vp = c->arb_fp = 1;
        c->tex_coords = 8;
        nv_units_init();
        c->tex_image_units = nv_units;
        c->point_sprite = 1;
        c->stencil_sides = 2;
        c->stencil_wrap = 1;
        c->occlusion_query = 32;
        if (nv_d10b()) {                        /* (D10b: proven on bench G's FX 5200; DGL_NV30_D10B=0 off) */
            c->cube = c->rect = 1;
            c->fbo = c->depth_tex = c->border_clamp = c->proj_tex = 1;   /* (D10's, on the NV30) */
            c->packed_ds = c->fbo_levels = c->fbo_blit = 1;
        }
    }
    c->hw_tnl = tnl_enabled();                  /* (D4, D6: GL_DGL_hw_tnl while the card's transform draws) */
    c->fog_coord = 1;                           /* (GL_EXT_fog_coord: |eye_d| per pixel) */
}

/* (D3) The buffers for `samples` on the NV40 (2 or 4: the closest at or below the count asked; DGL_MSAA_MAX caps it,
 * for probing), from the texture heap at the context's start: the count given, 0 none. */
static int msaa(int samples)
{
    const char *e = getenv("DGL_MSAA_MAX");
    int n = samples >= 4 ? 4 : 2, sy, bpp = rg_tnt2.bpp == 32 ? 4 : 2;
    uint32_t bytes;
    if (tnt2.arch != 40)
        return 0;
    if (e && *e && atoi(e) < n)
        n = atoi(e) >= 2 ? 2 : 0;
    if (!n)
        return 0;
    sy = n == 4 ? 2 : 1;
    ms_pitch = ((rg_tnt2.width * 2 * bpp) + 63) & ~63;
    bytes = (uint32_t)ms_pitch * (uint32_t)(rg_tnt2.height * sy);
    if (dgl_vram_alloc(bytes + 64u, &ms_col_blk) != 0)
        return 0;
    if (rg_tnt2.z_off && dgl_vram_alloc(bytes + 64u, &ms_z_blk) != 0) {
        dgl_vram_free(ms_col_blk);
        return 0;
    }
    ms_col = (ms_col_blk + 63u) & ~63u;
    ms_z = rg_tnt2.z_off ? (ms_z_blk + 63u) & ~63u : 0u;
    ms_n = n;
    valid_ok = 0;
    target_now = ~0u;
    dgl_gl.dirty |= DGL_DIRTY_RASTER | DGL_DIRTY_TARGET;
    DGL_WARN("DGL-MSAA %d samples: colour at %08lx, depth at %08lx, %lu KB", n, (unsigned long)ms_col,
             (unsigned long)ms_z, (unsigned long)((rg_tnt2.z_off ? 2u : 1u) * bytes >> 10));
    return n;
}

/* (D3) The samples averaged into the buffer GL draws to: the doubled image as a linear texture, bilinear, a quad over
 * the window whose pixel centres fall midway between each pixel's samples (2x: across; 4x: both ways), with
 * multisampling off, in a plain state; GL's state sent again after. */
static void resolve(void)
{
    tnt2_stage st[1];
    float env[2][4], q[4 * 12];
    const float w = (float)rg_tnt2.width, h = (float)rg_tnt2.height;
    int i;
    if (!ms_n)
        return;
    flush();
    tnl_leave();                                /* (D4: window coordinates for the quad) */
    tnt2_rk_ms = 0;
    tnt2_rankine_target(rg_tnt2_color_off(dgl_ctx.draw_front), rg_tnt2.z_off, rg_tnt2.pitch_bytes, rg_tnt2.width,
                        rg_tnt2.height, rg_tnt2.bpp);
    target_now = ~0u;
    tnt2_rankine_ms_control(0xffff0000u);      /* (multisampling off, every sample written: a mask of 0 writes none) */
    tnt2_rankine_scissor(0, 0, rg_tnt2.width, rg_tnt2.height);
    tnt2_rankine_blend(0, GL_ONE, GL_ZERO);
    tnt2_rankine_alpha_test(0, GL_ALWAYS, 0);
    tnt2_rankine_depth(0, GL_ALWAYS, 0);
    tnt2_rankine_stencil(0, GL_ALWAYS, 0, 0, 0, GL_KEEP, GL_KEEP, GL_KEEP);
    tnt2_rankine_color_mask(15);
    unit_leaves(0);
    tnt2_rankine_unit_linear(0, ms_col, rg_tnt2.bpp == 32 ? TNT2_RK_X888 : TNT2_RK_565, rg_tnt2.width * 2,
                             rg_tnt2.height * (ms_n == 4 ? 2 : 1), ms_pitch);
    unit_off(1);
    memset(st, 0, sizeof st);
    memset(env, 0, sizeof env);
    st[0].env = TNT2_ENV_REPLACE;
    st[0].family = TNT2_FAM_RGB;
    layout(1, 0);
    program(1, st, env, 0, 0.0f, 1.0f, NULL);
    for (i = 0; i < 4; i++) {
        float *v = q + 12 * i;
        const int r = i == 1 || i == 2, b = i >= 2;
        v[0] = r ? w : 0.0f, v[1] = b ? h : 0.0f, v[2] = 0.0f, v[3] = 1.0f;
        v[4] = v[5] = v[6] = v[7] = 1.0f;
        v[8] = r ? 1.0f : 0.0f, v[9] = b ? 1.0f : 0.0f, v[10] = 0.0f, v[11] = 1.0f;
    }
    {
        float t[6 * 12];                        /* (two triangles: 0 1 2, 0 2 3) */
        memcpy(t, q, 12 * 4), memcpy(t + 12, q + 12, 12 * 4), memcpy(t + 24, q + 24, 12 * 4);
        memcpy(t + 36, q, 12 * 4), memcpy(t + 48, q + 24, 12 * 4), memcpy(t + 60, q + 36, 12 * 4);
        tnt2_rankine_tris(t, 6, 12);
    }
    valid_ok = 0;
    dgl_gl.dirty |= DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG;
}

static MGA_NOINLINE void synced(void) { dgl_vram_sync_done(); }   /* (the blocks retired before it are free;
                                                                       out of line: synced_win calls it) */

/* (tex_sub) A swizzled level's rectangle of one- or two-byte texels (luminance, intensity, alpha; luminance-alpha)
 * rounded out to whole 64-byte lines of the layout (8 x 8 texels of a byte, 8 x 4 of two: the swizzle's low bits),
 * each line made in order and written as 16 dwords: write-combining's whole bursts. Texel by texel along GL's rows a
 * line took eight partial writes, each its own transfer: p4cuda's 7600 GT, on a PCIe x1 link, took GLQuake's
 * lightmaps at 21 MB/s, 217 us a rectangle. The texels round about go again as GL's copy has them, which is the card's
 * (a texture the card drew into is read back first: tex_change). -1 where the level is under 8 texels a side (the
 * caller's loops). */
static int sub_lines(const xtex *tx, const dgl_level *l, int x, int y, int w, int h)
{
    static uint8_t ox[64], oy[64];
    const int bw = 8, bh = tx->cpp == 1 ? 8 : 4, n = tx->cpp == 1 ? 64 : 32, c = tx->fmt == TNT2_RK_A8 ? 3 : 0;
    const int x0 = x & ~(bw - 1), y0 = y & ~(bh - 1), x1 = (x + w + bw - 1) & ~(bw - 1), y1 = (y + h + bh - 1) & ~(bh - 1);
    int bx, by, o;
    if (tx->lw < 3 || tx->lh < 3 || (tx->cpp != 1 && tx->cpp != 2))
        return -1;
    if (!oy[63])                                /* (a line's offset o: x from its even bits, y from its odd ones) */
        for (o = 0; o < 64; o++) {
            ox[o] = (uint8_t)((o & 1) | (o >> 1 & 2) | (o >> 2 & 4));
            oy[o] = (uint8_t)((o >> 1 & 1) | (o >> 2 & 2) | (o >> 3 & 4));
        }
    for (by = y0; by < y1; by += bh)
        for (bx = x0; bx < x1; bx += bw) {
            uint32_t line[16];
            uint8_t *b = (uint8_t *)line;
            volatile uint32_t *d = (volatile uint32_t *)(tnt2_fb + tx->base + swz(bx, by, tx->lw, tx->lh) * (uint32_t)tx->cpp);
            const uint8_t *src = l->rgba + 4 * ((size_t)by * (size_t)l->w + (size_t)bx);
            int i;
            if (tx->cpp == 1)
                for (o = 0; o < n; o++)
                    b[o] = src[4 * (oy[o] * l->w + ox[o]) + c];
            else
                for (o = 0; o < n; o++) {
                    const uint8_t *q = src + 4 * (oy[o] * l->w + ox[o]);
                    b[2 * o] = q[0], b[2 * o + 1] = q[3];
                }
            for (i = 0; i < 16; i++)
                d[i] = line[i];
        }
    return 0;
}

/* A rectangle of a single-level swizzled texture (GLQuake's lightmaps) written in place into its texels, then the
 * unit set again before the next triangle (Mesa's way on the NV30: the texture's state sent again, no cache flush);
 * anything else is made again whole at its next use (t->dirty). The engine needn't be idle (2026-12-18): a texture on
 * no unit waits for its mark, the stream's place when it left the last one (hw_tex), and one never on a unit since it
 * was made not at all; one on a unit now, or ever drawn into (its writes aren't marked), waits for every command as
 * before. The mark is the layer's fence (the chip's read pointer 2,048 dwords past on the NV40 family, 1,024 on the
 * NV30, or every command done), as the vertex streams' (sa_mark) and the NV1x's textures. One- and two-byte texels go
 * in whole lines (sub_lines). DGL_NV30_TEXMARK=0: the old way (every command done first, texel by texel). (Until then
 * GLQuake's demo1 on p4cuda's 7600 GT spent 13% of its time here: 17 us of each rectangle's 261 in the sync, the rest
 * the writes.) */
static int tex_sub(dgl_texture *t, int level, int x, int y, int w, int h)
{
    static int marks = -1;
    xtex *tx = (xtex *)t->be;
    const dgl_level *l = &t->level[level];
    int i, j;
    if (!tx || level != 0 || tx->levels != 1 || tx->pal || !l->rgba || t->dirty || l->w != tx->w || l->h != tx->h ||
        x < 0 || y < 0 || x + w > l->w || y + h > l->h || is_dxt(tx->fmt) || tx->pitch)
        return 0;           /* (a pitch-linear one, NPOT or a rectangle: made again; texels went in swizzled before) */
    if (marks < 0) {
        const char *e = getenv("DGL_NV30_TEXMARK");     /* (0: every command done first, texel by texel, as before
                                                         * 2026-12-18) */
        marks = !(e && e[0] == '0');
    }
    flush();
    if (!marks || tx->target || unit_has(tx)) {
        int o = PROF_SWITCH(PROF_D_DRAIN), r = tnt2_sync(1000000);
        PROF_BACK(o);
        if (r != 0)
            return 0;
        dgl_texc.sub_sync++;
    } else if (tx->held) {
        int o = PROF_SWITCH(PROF_D_DRAIN), r = tnt2_mark_wait(tx->mark, 1000000);
        PROF_BACK(o);
        if (r != 0)
            return 0;
    }
    if (!marks || sub_lines(tx, l, x, y, w, h) != 0)
        switch (tx->fmt) {
        case TNT2_RK_L8: case TNT2_RK_I8: case TNT2_RK_A8: {
            volatile uint8_t *d = tnt2_fb + tx->base;
            const int c = tx->fmt == TNT2_RK_A8 ? 3 : 0;
            for (j = y; j < y + h; j++)
                for (i = x; i < x + w; i++)
                    d[swz(i, j, tx->lw, tx->lh)] = l->rgba[4 * (j * l->w + i) + c];
            break;
        }
        case TNT2_RK_L8A8: {
            volatile uint16_t *d = (volatile uint16_t *)(tnt2_fb + tx->base);
            for (j = y; j < y + h; j++)
                for (i = x; i < x + w; i++) {
                    const uint8_t *q = l->rgba + 4 * (j * l->w + i);
                    d[swz(i, j, tx->lw, tx->lh)] = (uint16_t)(q[0] | q[3] << 8);
                }
            break;
        }
        default:
            tnt2_tex_sub_rgba8(tx->base, tx->fmt == TNT2_RK_565 ? TNT2_TEX_R5G6B5 : tx->fmt == TNT2_RK_1555 ?
                               TNT2_TEX_A1R5G5B5 : tx->fmt == TNT2_RK_4444 ? TNT2_TEX_A4R4G4B4 : TNT2_TEX_A8R8G8B8,
                               tx->lw, tx->lh, x, y, w, h, l->rgba, l->w);
            break;
        }
    (void)tnt2_fb[tx->base];
    valid_ok = 0;                               /* (the unit set again) */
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
    case TNT2_RK_565: rgba[0] = 5, rgba[1] = 6, rgba[2] = 5, rgba[3] = 0; break;
    case TNT2_RK_1555: rgba[0] = rgba[1] = rgba[2] = 5, rgba[3] = 1; break;
    case TNT2_RK_4444: rgba[0] = rgba[1] = rgba[2] = rgba[3] = 4; break;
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
    memset(hw_tex, 0, sizeof hw_tex);           /* (the copies go with the heap) */
    memset(rbs, 0, sizeof rbs);                 /* (D10: the renderbuffers' surfaces go with the heap) */
    memset(fbo_sent, 0, sizeof fbo_sent);
    for (i = 0; i < n; i++)
        if ((t = dgl_texture_nth(i)) && t->be) {
            free(t->be);
            t->be = NULL;
        }
    /* (the fragment programs' slots first, then the textures' heap) */
    fp_area = (start + 255u) & ~255u;
    for (i = 0; i < SLOTS; i++)
        slot_ok[i] = 0;
    pr_block = pr_n = 0, pr_off = ~0u, pr_prog = NULL, pr_active = 0;    /* (D8: the program ring with the heap) */
    q_block = q_off = 0;                        /* (D9: the queries' reports too) */
    slot_next = 0, slot_cur = -1;
    dgl_vram_init(fp_area + SLOTS * SLOT_BYTES, end);
    bc_heap = end > fp_area + SLOTS * SLOT_BYTES ? end - (fp_area + SLOTS * SLOT_BYTES) : 0;   /* (the cache's size) */
}

static void stats(dgl_be_stats *s)
{
    static int ring_say = -1;
    static uint32_t w0, us0, n0, t0;
    static unsigned long vb0;
    if (ring_say < 0) {
        const char *e = getenv("DGL_NV_RING");
        ring_say = e && *e == '1';
        tnt2_ring_measure = ring_say;
        t0 = sys_time_us();
    }
    if (ring_say && sys_time_us() - t0 >= 1000000u) {
        /* (D4's measure, once a second (the hook runs every swap): the ring's words and its waits for room) */
        DGL_WARN("DGL-NVRING words=%lu waits=%lu wait_ms=%lu over %lu ms; card draws %lu, streamed %lu",
                 (unsigned long)(tnt2_ring_words - w0), (unsigned long)(tnt2_ring_waits - n0),
                 (unsigned long)((tnt2_ring_wait_us - us0) / 1000u), (unsigned long)((sys_time_us() - t0) / 1000u),
                 tnl_draws_n, tnl_streamed_n);
        DGL_WARN("DGL-NVRING buffer copies: %lu hits, %lu made, %lu evicted, %lu dead freed, %lu drops (waits; %lu of "
                 "%lu KB in %d of %d slots); refused: primitive %lu, state %lu, flat %lu, program %lu", bc_hits, bc_made,
                 bcc.evicted, bcc.freed, bcc.drops, (unsigned long)(bcc.used >> 10), (unsigned long)(bc_bytes >> 10),
                 bcc.count, bc_slots, tnl_no[0], tnl_no[1], tnl_no[2], tnl_no[3]);
        DGL_WARN("DGL-NVRING vertex and index bytes into video memory %lu over the second; index copies: %lu hits, %lu "
                 "made (D6)", tnl_vbytes - vb0, ic_hits, ic_made);
        DGL_WARN("DGL-NVRING programs (D7-D9): card draws %lu, CPU path's draws %lu, skipped %lu", tnl_prog_draws,
                 pdraws, pskipped);
        w0 = tnt2_ring_words, n0 = tnt2_ring_waits, us0 = tnt2_ring_wait_us, t0 = sys_time_us();
        vb0 = tnl_vbytes;
    }
    memset(s, 0, sizeof *s);
    s->tris_offloaded = tris + (uint32_t)tnl_tris_n;   /* (every triangle: the chip sets them up) */
    s->tris_tnl = (uint32_t)tnl_tris_n;         /* (D4: and transforms these) */
    s->tnl_draws = (uint32_t)(tnl_draws_n + tnl_prog_draws);
    s->mem_used = dgl_vram_used();
    s->tnl_vbo_hits = (uint32_t)bc_hits, s->tnl_vbo_made = (uint32_t)bc_made;     /* (the kept copies, D5/D6) */
    s->tnl_vbo_evicted = (uint32_t)(bcc.evicted + bcc.freed), s->tnl_vbo_drops = (uint32_t)bcc.drops;
    s->tnl_prog_fetched = (uint32_t)tnlp_fetched, s->tnl_vs_made = (uint32_t)tnl_vs_made;
    s->tnl_inline = (uint32_t)tnl_inline_n;
    s->tnl_waits = tnt2_ring_waits, s->tnl_wait_us = tnt2_ring_wait_us;          /* (the time: DGL_NV_RING=1's) */
}

/* The TNT2 device found an NV34: this back end (context.c's backend_for). */
int dgl_nv30_wanted(void) { return tnt2.arch == 30 || tnt2.arch == 40; }    /* (the NV34; the NV43: docs/nv40.md) */

/* The big tables, made at the first context and kept (dgl_backend.tables): the index cache's entries and the vertex
 * programs' compile (84 KB as statics, in every program's image whatever its card; the CPU's batch stays static). */
static DGL_COLD_ONCE int tables(void)
{
    void *a, *b, *c;
    if (ic)
        return 0;
    a = calloc(IC_SLOTS, sizeof *ic), b = calloc(1, sizeof *tnl_prog), c = calloc(1, sizeof *tnl_vp);
    if (!a || !b || !c) {
        free(a), free(b), free(c);
        return -1;
    }
    ic = a, tnl_prog = b, tnl_vp = c;
    return 0;
}

/* (W3) The device's sync hook, through which the NVIDIA GLOS window (RetroGPU's docs/glwin-w3.md; the HAL's
 * nv_glwin.c) tells this back end at once of a renew: GLOS took the engine from the window (a session, a mode set) and
 * copied none of the blocks, and the device has set PFIFO, PGRAPH, the ring and the objects up again. Before anything
 * more is drawn: the heap's copies given up (tex_reset: the textures, the programs' slots and ring, the queries'
 * reports; GL's own copies stand, each made again at its next use; a level a framebuffer object drew is lost, as W2's),
 * the 3D class started again and the chip's state forgotten (install: Rankine or Curie, the vertex programs, the
 * streaming area and the caches), the multisample buffers made again. Full screen: one call more each sync. Cold:
 * the table's pointer is all that changed of the drawing paths. */
static DGL_COLD void synced_win(void)
{
    if (rg_nv_glwin_renewed()) {
        tex_reset(rg_tnt2.heap_off, rg_tnt2.heap_end);
        install();
        if (dgl_ctx.samples > 1)
            (void)msaa(dgl_ctx.samples);
    }
    synced();
}

/* (No env_exact hook: the fixed function's environments become a fragment program each (GL 1.3's by the texture's
 * family, every GL_COMBINE_ARB function and dot3, the scales), so GL_DGL_texture_env_exact answers 1 here: envexact.c) */
const dgl_backend dgl_nv30_backend = {
    .name = "nv30",
    .dev = &rg_tnt2_device,
    .caps = caps,
    .install = install,
    .clear = clear,
    .synced = synced_win,                       /* (a GLOS window's take answered: W3) */
    .msaa = msaa,
    .resolve = resolve,
    .tex_sub = tex_sub,
    .tex_free = tex_free,
    .tex_info = tex_info,
    .tex_reset = tex_reset,
    .tex_change = tex_change,
    .fbo_check = fbo_check,
    .fbo_readback = fbo_readback,
    .fbo_free = fbo_free,
    .tex_readback = tex_readback,
    .blit = blit,
    .read_depth = read_depth,
    .prog_native = nv_prog_native,
    .query_begin = nv_query_begin,
    .query_end = nv_query_end,
    .query_poll = nv_query_poll,
    .stats = stats,
    .tables = tables,
};
