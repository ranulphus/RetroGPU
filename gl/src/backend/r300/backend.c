/* backend.c - DOS-GL's drawing back end on the ATI Radeon R300 family (backend.h; RetroGPU's docs/radeon.md, RX5):
 * GL's drawing on the Radeon device (hal/src/rg/radeon.c) through the R300 layer (hal/src/radeon/r300tri.c), the
 * command processor fed from a ring (RX4; register writes where it didn't start).
 *
 * The work is GL's, as on the Rage 128 (gl/src/backend/rage, from which it is made): clip-space vertices clipped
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
#include "../mga/kcache.h"
#include "rg/radeon_dev.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs_r300.h"
#include "mga/prof.h"
#include "mga/fp.h"
#include "mga/sys.h"
#include "radeon/r500vs.h"
#include "radeon/r300fp.h"
#include "pir/pir.h"
#include "../../gl/gl_prog.h"
#include "../../gl/progparse.h"
#include "../../gl/gl_state.h"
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
    int      drawn;                     /* (D10) drawn into by the card (a framebuffer object's): GL's copy older; D10b:
                                         * drawnl[face]'s bit l the levels so */
    uint16_t drawnl[6];
    int      cube, pitch_px;            /* (D10b) a cube map (each level's six faces after one another: Mesa's
                                         * calculate_miptree_layout_r300); a rectangle's pitch in texels (0: none) */
} xtex;

static unsigned stamp;
static uint32_t tris, lines_, points_;
static int warned[16];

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
    case DGL_IF_DEPTH: return dgl_depth_bits(l->ifmt) == 16 ? R300_TEXF_Z16 : R300_TEXF_Z24;   /* (D10) */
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
    case R300_TEXF_Z24:                 /* (D10: GL's 32-bit depths as Z24S8, the depth in bits 8-31) */
        for (i = 0; i < n; i++, s += 4)
            ((volatile uint32_t *)d)[i] = *(const uint32_t *)(const void *)s & 0xffffff00u;
        break;
    case R300_TEXF_Z16:
        for (i = 0; i < n; i++, s += 4)
            ((volatile uint16_t *)d)[i] = (uint16_t)(*(const uint32_t *)(const void *)s >> 16);
        break;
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

/* (D10) A linear level the card drew into, read back into GL's copy (RGBA8, or 32-bit depths), rows in GL's order (a
 * framebuffer object's are drawn so): the engine idle first. */
static void read_level(uint32_t off, int fmt, int w, int h, unsigned char *dst, unsigned char *stc)
{
    const uint32_t pitch = r300_level_pitch(fmt, w);
    int x, y;
    flush();
    radeon_sync(1000000);
    for (y = 0; y < h; y++) {
        const volatile uint8_t *row = radeon.fb + off + (uint32_t)y * pitch;
        for (x = 0; x < w; x++) {
            unsigned char *p = dst + ((size_t)y * w + x) * 4;
            if (stc && fmt == R300_TEXF_Z24)    /* (D10b: a packed image's stencil, Z24S8's low byte) */
                stc[(size_t)y * w + x] = row[4 * x];
            switch (fmt) {
            case R300_TEXF_Z24: {
                uint32_t d = ((const volatile uint32_t *)row)[x] >> 8;
                *(uint32_t *)(void *)p = d << 8 | d >> 16;
                break;
            }
            case R300_TEXF_Z16:
                *(uint32_t *)(void *)p = ((const volatile uint16_t *)row)[x] * 0x10001u;
                break;
            case R300_TEXF_RGB565: {
                unsigned v = ((const volatile uint16_t *)row)[x];
                p[0] = (unsigned char)((v >> 11) << 3 | (v >> 13)), p[1] = (unsigned char)(((v >> 5) & 63) << 2 | ((v >> 9) & 3));
                p[2] = (unsigned char)((v & 31) << 3 | ((v >> 2) & 7)), p[3] = 255;
                break;
            }
            default: {                          /* (ARGB8888) */
                uint32_t v = ((const volatile uint32_t *)row)[x];
                p[0] = (unsigned char)(v >> 16), p[1] = (unsigned char)(v >> 8), p[2] = (unsigned char)v;
                p[3] = (unsigned char)(v >> 24);
                break;
            }
            }
        }
    }
}

/* (D10b) one face's level l: its bytes, and its offset (levels after one another, a cube's six faces each) */
static uint32_t lvl_bytes(const xtex *x, int l)
{
    const int w = x->w >> l ? x->w >> l : 1, h = x->h >> l ? x->h >> l : 1;
    return r300_level_pitch(x->fmt, w) * (uint32_t)r300_level_rows(x->fmt, h);
}

static uint32_t lvl_off(const xtex *x, int f, int l)
{
    uint32_t o = x->base;
    int k;
    for (k = 0; k < l; k++)
        o += lvl_bytes(x, k) * (x->cube ? 6u : 1u);
    return o + (uint32_t)f * lvl_bytes(x, l);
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
    read_level(lvl_off(x, f, l), x->fmt, w, h, L->rgba, L->stc);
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

static void tex_drop(dgl_texture *t)
{
    xtex *x = (xtex *)t->be;
    if (x && x->drawn)
        readback(t);                            /* (D10: what the card drew kept before its copy goes) */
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
        if (fmt == R300_TEXF_Z24 && l->stc) {   /* (D10b: a packed one's stencil in Z24S8's low byte) */
            int k;
            for (k = 0; k < l->w; k++)
                d[4 * k] = l->stc[(size_t)y * l->w + k];
        }
    }
}

/* The texture's copy, made or made again when its levels changed. NULL: draw untextured. */
static xtex *prepare(dgl_texture *t)
{
    PROF_SCOPE(PROF_D_TEX);
    xtex *x = (xtex *)t->be;
    const dgl_level *l0 = &t->level[0];
    uint32_t size, o;
    int family, fmt, cpp, n, i, lw, lh, f;
    const int rect = t->target == GL_TEXTURE_RECTANGLE_ARB, cube = t->target == GL_TEXTURE_CUBE_MAP_ARB;
    const dgl_palette *pal = l0->idx ? dgl_palette_for(t) : NULL;
    if (x && !t->dirty && (!pal || (x->pal == pal && x->palgen == pal->gen))) {
        x->stamp = ++stamp;
        return x;
    }
    if (!l0->rgba && !l0->idx)
        return NULL;
    if (x && x->drawn)
        readback(t);                            /* (D10: drawn into, then made again: the card's texels kept) */
    lw = log2_of(l0->w), lh = log2_of(l0->h);
    if (rect ? l0->w > 2048 || l0->h > 2048 || pal || l0->ifc == DGL_IF_DEPTH || l0->comp
             : (1 << lw) != l0->w || (1 << lh) != l0->h || lw > 11 || lh > 11 || (cube && pal)) {
        warn_once(2, "a texture larger than 2048, not a power of two (but a rectangle), or a paletted cube map or "
                     "compressed, paletted or depth rectangle: drawn untextured");
        return NULL;
    }
    family = pal ? (pal->opaque ? R300_FAM_RGB : R300_FAM_RGBA) : family_of(l0);
    /* The levels after the base, as long as they halve (D10b: a rectangle one; a cube map's on every face). */
    for (n = 1; !rect && n < DGL_MAX_LEVELS && n <= t->max_level; n++) {
        int w = l0->w >> n ? l0->w >> n : 1, h = l0->h >> n ? l0->h >> n : 1, ok = 1;
        for (f = 0; f < (cube ? 6 : 1) && ok; f++) {
            const dgl_level *l = DGL_FACE_LEVEL(t, f, n);
            ok = (pal ? l->idx != NULL : l->rgba != NULL) && l->w == w && l->h == h;
        }
        if (!ok)
            break;
        if (w == 1 && h == 1) {
            n++;
            break;
        }
    }
    if (n > 12)
        n = 12;
    fmt = pal || cube ? -1 : dxt_format(t, n);
    if (fmt < 0)
        fmt = chip_format(l0, pal != NULL);
    else {
        static int said;
        if (!said++)
            DGL_WARN("DGL-RADEON S3TC textures drawn from their blocks (the first: DXT%d, %dx%d, %d levels)",
                     fmt <= R300_TEXF_DXT1A ? 1 : fmt == R300_TEXF_DXT3 ? 3 : 5, l0->w, l0->h, n);
    }
    cpp = r300_tex_cpp(fmt);
    size = r300_mip_offset_fmt(fmt, l0->w, l0->h, n) * (cube ? 6u : 1u);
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
    x->base = o;
    x->levels = n;
    x->w = l0->w, x->h = l0->h, x->family = family, x->fmt = fmt, x->cpp = cpp;
    x->cube = cube, x->pitch_px = rect ? (int)(r300_level_pitch(fmt, l0->w) / (uint32_t)cpp) : 0;
    for (i = 0; i < n; i++)
        for (f = 0; f < (cube ? 6 : 1); f++)
            write_level(lvl_off(x, f, i), DGL_FACE_LEVEL(t, f, i), pal, fmt, family);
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

/* A renderbuffer's surface on the card (linear, the rows 32-byte aligned as a texture level's), found by GL's copy of
 * it (dgl_image.mem). */
typedef struct { const void *mem; uint32_t block, base; int w, h, fmt, drawn; } rbsurf;
#define RBS 16
static rbsurf rbs[RBS];

static int rb_format(const dgl_image *im)
{
    if (im->kind == DGL_IMG_DEPTH)
        return dgl_depth_bits(im->ifmt) == 16 ? R300_TEXF_Z16 : R300_TEXF_Z24;
    return im->ifmt == GL_RGB5 || im->ifmt == GL_RGB4 || im->ifmt == GL_R3_G3_B2 ? R300_TEXF_RGB565 : R300_TEXF_ARGB8888;
}

/* The card's format for an attachment, -1 where it can't be drawn into: colour ARGB8888 or RGB565, depth Z16 or Z24 */
static int image_format(const dgl_image *im)
{
    int f;
    if (im->w < 1 || im->h < 1 || im->w > 2048 || im->h > 2048)
        return -1;
    f = im->tex ? chip_format(&im->tex->level[im->level], 0) : rb_format(im);
    if (im->kind == DGL_IMG_COLOR)
        return f == R300_TEXF_ARGB8888 || f == R300_TEXF_RGB565 ? f : -1;
    return f == R300_TEXF_Z16 || f == R300_TEXF_Z24 ? f : -1;
}

static int fbo_check(const dgl_fbo_target *t)
{
    if (!(radeon.flags & (RADEON_R420 | RADEON_R500 | RADEON_RV350)))
        return 0;                               /* (the X700, the X1650 Pro and t42pro's RV350 are where it was proved) */
    if ((t->color.kind && image_format(&t->color) < 0) || (t->depth.kind && image_format(&t->depth) < 0))
        return 0;
    if (t->stencil.kind && (!t->depth.kind || image_format(&t->depth) != R300_TEXF_Z24))
        return 0;                               /* (D10b: a stencil only as depth's own Z24S8) */
    if (t->color.samples || t->depth.samples)
        return 0;                               /* (no multisampled framebuffer objects here yet) */
    return 1;
}

static rbsurf *rb_surface(const dgl_image *im)
{
    int i, free_at = -1, fmt = rb_format(im);
    rbsurf *s;
    for (i = 0; i < RBS; i++) {
        if (rbs[i].mem == im->mem && rbs[i].w == im->w && rbs[i].h == im->h && rbs[i].fmt == fmt)
            return &rbs[i];
        if (!rbs[i].mem && free_at < 0)
            free_at = i;
    }
    if (free_at < 0)
        return NULL;
    s = &rbs[free_at];
    if (room(r300_level_pitch(fmt, im->w) * (uint32_t)im->h + 32u, &s->block, NULL) != 0)
        return NULL;
    s->mem = im->mem, s->w = im->w, s->h = im->h, s->fmt = fmt, s->drawn = 0;
    s->base = (s->block + 31u) & ~31u;
    return s;
}

static void fbo_free(const void *mem)
{
    int i;
    for (i = 0; i < RBS; i++)
        if (mem && rbs[i].mem == mem) {
            if (dgl_vram_retire(rbs[i].block) != 0) {
                flush();
                radeon_sync(1000000);
                dgl_vram_sync_done();
                dgl_vram_free(rbs[i].block);
            }
            memset(&rbs[i], 0, sizeof rbs[i]);
        }
}

/* An image's surface (its offset, format, pitch in bytes) for the target: a texture's copy made where needed. */
static int image_surface(const dgl_image *im, uint32_t *off, int *fmt, uint32_t *pitch)
{
    if (im->tex) {
        xtex *x = prepare(im->tex);
        uint32_t o;
        if (!x || (x->fmt != R300_TEXF_ARGB8888 && x->fmt != R300_TEXF_RGB565 && x->fmt != R300_TEXF_Z16 &&
                   x->fmt != R300_TEXF_Z24) || im->level >= x->levels || ((o = lvl_off(x, im->face, im->level)) & 31u))
            return -1;                          /* (D10b: any level and face, its rows 32-byte aligned as targets') */
        x->drawn = 1;                           /* (from now its texels are the card's: readback before GL reads) */
        x->drawnl[im->face] |= (uint16_t)(1u << im->level);
        *off = o, *fmt = x->fmt, *pitch = r300_level_pitch(x->fmt, x->w >> im->level ? x->w >> im->level : 1);
        return 0;
    } else {
        rbsurf *s = rb_surface(im);
        if (!s)
            return -1;
        s->drawn = 1;
        *off = s->base, *fmt = s->fmt, *pitch = r300_level_pitch(s->fmt, s->w);
        return 0;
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
        if (rbs[i].mem && rbs[i].mem == im->mem && rbs[i].drawn) {
            read_level(rbs[i].base, rbs[i].fmt, rbs[i].w, rbs[i].h, (unsigned char *)im->mem, im->stencil);
            rbs[i].drawn = 0;
        }
}

static void tex_readback(dgl_texture *t, int face, int level)
{
    xtex *x = (xtex *)t->be;
    int f;
    readback_one(t, face, level);
    if (x) {                                    /* (none drawn left: the whole texture's flag down) */
        for (f = 0; f < 6 && !x->drawnl[f]; f++)
            ;
        if (f == 6)
            x->drawn = 0;
    }
}

static void tex_change(dgl_texture *t) { readback(t); }   /* (GL's copy about to change: the card's texels first) */

static int ms_n;
static void target_vars(const dgl_fbo_target *fbt);

/* (D10b) glBlitFramebufferEXT: the front end's resampled pixels written by the CPU straight into the card's memory, the
 * window's buffers (rows from the top, linear: 565 or ARGB8888, Z16 or Z24S8 with its stencil byte) or the draw
 * framebuffer's surfaces (linear, GL's rows), then the card's (drawn). Not into a multisampled window (its buffers
 * tiled): refused. */
static int blit(const dgl_fbo_target *src, const int s[4], const dgl_fbo_target *dst, const int d[4], GLbitfield mask,
                GLenum filter)
{
    int r[4], x, y, w, h, cfmt = 0, zfmt = 0, has_c = 0, has_z = 0;
    uint32_t coff = 0, zoff = 0, cp = 0, zp = 0;
    unsigned char *rgba, *stc;
    float *dep;
    GLenum e;
    (void)src;
    if (!dst && ms_n)
        return 0;
    w = dst ? dst->width : rg_radeon.width, h = dst ? dst->height : rg_radeon.height;
    if ((e = dgl_blit_resample(s, d, mask, filter, w, h, r, &rgba, &dep, &stc)) != 0) {
        dgl_gl_error(e);
        return 1;
    }
    if (dst) {
        has_c = dst->draw_color && image_surface(&dst->color, &coff, &cfmt, &cp) == 0;
        has_z = dst->depth.kind && image_surface(&dst->depth, &zoff, &zfmt, &zp) == 0;
    } else {
        coff = rg_radeon_color_off(dgl_ctx.draw_front), cp = (uint32_t)rg_radeon.pitch_bytes, has_c = 1;
        cfmt = rg_radeon.bpp == 32 ? R300_TEXF_ARGB8888 : R300_TEXF_RGB565;
        if (rg_radeon.z_off)
            zoff = rg_radeon.z_off, zp = (uint32_t)rg_radeon.z_pitch_bytes, has_z = 1,
            zfmt = rg_radeon.depth_bits == 24 ? R300_TEXF_Z24 : R300_TEXF_Z16;
    }
    flush();
    radeon_sync(1000000);
    for (y = r[1]; y < r[3]; y++)
        for (x = r[0]; x < r[2]; x++) {
            const size_t o = (size_t)(y - r[1]) * (r[2] - r[0]) + (x - r[0]);
            const uint32_t row = (uint32_t)(dst ? y : h - 1 - y);
            if (rgba && has_c) {
                const unsigned char *c = rgba + o * 4;
                volatile uint8_t *q = radeon.fb + coff + row * cp;
                if (cfmt == R300_TEXF_RGB565)
                    ((volatile uint16_t *)q)[x] = (uint16_t)(((c[0] * 31u + 127u) / 255u) << 11 |
                                                             ((c[1] * 63u + 127u) / 255u) << 5 | ((c[2] * 31u + 127u) / 255u));
                else
                    ((volatile uint32_t *)q)[x] = (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            }
            if ((dep || stc) && has_z) {
                volatile uint8_t *q = radeon.fb + zoff + row * zp;
                if (zfmt == R300_TEXF_Z16) {
                    if (dep)
                        ((volatile uint16_t *)q)[x] = (uint16_t)((dep[o] < 0 ? 0 : dep[o] > 1 ? 1 : dep[o]) * 65535.0 + 0.5);
                } else {
                    uint32_t v = ((volatile uint32_t *)q)[x];
                    if (dep)
                        v = (uint32_t)((dep[o] < 0 ? 0 : dep[o] > 1 ? 1 : dep[o]) * 16777215.0 + 0.5) << 8 | (v & 255u);
                    if (stc)
                        v = (v & 0xffffff00u) | stc[o];
                    ((volatile uint32_t *)q)[x] = v;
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
    radeon_sync(1000000);
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            int sx = x + c, sy = rg_radeon.height - 1 - (y + r);
            float v = 0;
            if (rg_radeon.z_off && sx >= 0 && sy >= 0 && sx < rg_radeon.width && sy < rg_radeon.height) {
                const volatile uint8_t *row = radeon.fb + rg_radeon.z_off + (uint32_t)sy * (uint32_t)rg_radeon.z_pitch_bytes;
                v = rg_radeon.depth_bits == 24 ? (float)((((const volatile uint32_t *)row)[sx] >> 8) / 16777215.0)
                                               : (float)(((const volatile uint16_t *)row)[sx] / 65535.0);
            }
            out[(size_t)r * w + c] = v;
        }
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
    case GL_INCR_WRAP_EXT: return R300_SOP_INCR_WRAP;     /* (D9: EXT_stencil_wrap) */
    case GL_DECR_WRAP_EXT: return R300_SOP_DECR_WRAP;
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
    return w == GL_REPEAT ? R300_TX_CLAMP_WRAP : w == GL_CLAMP_TO_BORDER_ARB ? R300_TX_CLAMP_CLAMP_BORDER   /* (D10) */
         : R300_TX_CLAMP_CLAMP_LAST;
}

/* (D10) GL's border colour as TX_BORDER_COLOR's ARGB8888 */
static uint32_t border_of(const dgl_texture *t)
{
    uint32_t c[4];
    int i;
    for (i = 0; i < 4; i++)
        c[i] = (uint32_t)(t->border[i] * 255.0f + 0.5f);
    return c[3] << 24 | c[0] << 16 | c[1] << 8 | c[2];
}

static int valid_ok;                    /* the chip's state is GL's now (until a dirty bit or a texture change) */
/* (D10) The target drawn into: its size, colour bytes (0: none drawn), depth bits (0: none), depth offset and pitch in
 * pixels, colour offset and pitch in bytes; rows_up while it is a framebuffer object's, drawn in GL's row order (no
 * flip: the viewport, the scissor and culling's sign follow); valid_proj the projective units validated for */
static int tg_w, tg_h, tg_cbytes, tg_zbits, tg_zpx, rows_up;
static int q_live;                              /* (D9) a query counting: r3_query_begin to r3_query_end */
static int tg_stencil;                  /* (D10b) the target has a stencil: the window's Z24S8, or a packed attachment's */
static uint32_t tg_zoff, tg_coff, tg_cpitch;
static unsigned valid_proj;
static const dgl_texture *valid_tex[2];
static int fogging, vfloats;            /* fog, the vertex's floats */
static unsigned valid_n;                /* (D6) the CPU layout sent again: the engine's state with it gone */
static int tnl_now;                     /* (D6) the card's own transform drew last: the CPU path's state to send again */
static void cpu_mode(void);
/* (D7-D9) a program draw's state: prog_mode set at its begin (validate leaves the layout, the units and the fragment
 * program to the program path), valid_prog the mode validated in, pready its state sent this draw; p_loaded the
 * compiled program the chip has (NULL: the fixed function's since), p_lay its layout's vectors (-1: another's),
 * p_tx the units it turned on (~0: the fixed function's since) */
#define D79 __attribute__((cold))
static int prog_mode, valid_prog, pready, p_lay = -1;
static const void *p_loaded;
static uint32_t p_tx = ~0u;
/* (the R300 and R400 families; the R500 by r300fp.c's words translated (r300_fprog_load): the X1650 Pro's conformance
 * 62/62 at 16 and 32 bits, 2026-12-08; DGL_R500_PROGS=0 leaves them out there) */
static int progs_ok(void)
{
    static int r500 = -1;
    if (r500 < 0) {
        const char *e = getenv("DGL_R500_PROGS");
        r500 = !(e && *e == '0');
    }
    return (radeon.flags & RADEON_R300) && (!(radeon.flags & RADEON_R500) || r500);
}
static void stencil_back(void);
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
    mip = t->min_filter != GL_NEAREST && t->min_filter != GL_LINEAR && x->levels > 1;
    min = t->min_filter == GL_LINEAR || t->min_filter == GL_LINEAR_MIPMAP_NEAREST || t->min_filter == GL_LINEAR_MIPMAP_LINEAR;
    mipf = !mip ? 0 : (t->min_filter == GL_NEAREST_MIPMAP_LINEAR || t->min_filter == GL_LINEAR_MIPMAP_LINEAR) ? 2 : 1;
    if (x->fmt == R300_TEXF_Z16 || x->fmt == R300_TEXF_Z24) {  /* (D10: a depth texture, level 0; the compare is the
                                                                  * program's: validate's stage) */
        const int dm = t->depth_mode == GL_INTENSITY ? 1 : t->depth_mode == GL_ALPHA ? 2 : 0;
        x->family = dm == 1 ? R300_FAM_INT : dm == 2 ? R300_FAM_ALPHA : R300_FAM_RGB;
        r300_unit_z(hw, x->base, x->w, x->h, min, t->mag_filter == GL_LINEAR, wrap_of(t->wrap_s), wrap_of(t->wrap_t),
                    x->fmt, t->compare_mode == GL_COMPARE_R_TO_TEXTURE_ARB, dm, t->border[0]);
        return x;
    }
    /* (the anisotropy and bias as drawn: 1 and 0 where the caps offer none, every chip but the R500) */
    r300_unit_tex_x(hw, x->base, x->w, x->h, mip ? x->levels : 1, min, mipf, t->mag_filter == GL_LINEAR,
                    wrap_of(t->wrap_s), wrap_of(t->wrap_t), x->fmt,
                    dgl_tex_aniso_on(t) ? (int)(dgl_tex_aniso(t) + 0.5f) : 1, bias256(gl_unit), x->pitch_px, x->cube);
    if (t->wrap_s == GL_CLAMP_TO_BORDER_ARB || t->wrap_t == GL_CLAMP_TO_BORDER_ARB)
        r300_unit_border(hw, border_of(t));
    return x;
}

/* (D10) The target's tg_* and rows_up: the window's, or the framebuffer object's surfaces (made where needed) */
static int ms_pitch, ms_rows;
static uint32_t ms_col, ms_z, ms_col_blk, ms_z_blk;
static void target_vars(const dgl_fbo_target *fbt)
{
    rows_up = fbt != NULL;
    if (fbt) {
        uint32_t co = 0, cp = 0, zo = 0, zp = 0;
        int cf = -1, zf = -1;
        if (fbt->draw_color && image_surface(&fbt->color, &co, &cf, &cp) != 0)
            cf = -1;
        if (fbt->depth.kind && image_surface(&fbt->depth, &zo, &zf, &zp) != 0)
            zf = -1;
        tg_w = fbt->width, tg_h = fbt->height;
        tg_cbytes = cf < 0 ? 0 : cf == R300_TEXF_RGB565 ? 2 : 4;
        tg_zbits = zf < 0 ? 0 : zf == R300_TEXF_Z16 ? 16 : 24;
        tg_zoff = zo, tg_zpx = zf < 0 ? 0 : (int)(zp / (zf == R300_TEXF_Z16 ? 2u : 4u));
        tg_coff = co, tg_cpitch = cp;
        tg_stencil = tg_zbits == 24 && fbt->stencil.kind;
        return;
    }
    tg_stencil = rg_radeon.z_off && rg_radeon.depth_bits == 24;
    tg_w = rg_radeon.width, tg_h = rg_radeon.height;
    tg_cbytes = rg_radeon.bpp == 32 ? 4 : 2;
    tg_zbits = rg_radeon.z_off ? rg_radeon.depth_bits : 0;
    tg_zoff = ms_n ? ms_z : rg_radeon.z_off;
    tg_zpx = ms_n ? ms_pitch : rg_radeon.z_pitch_bytes / (rg_radeon.depth_bits == 16 ? 2 : 4);
}

/* (D3, gl/docs/dx9.md) Multisampling on the R500 at 32 bits: the back end's own colour and depth buffers, macro and
 * micro tiled, samples times a pixel's (Mesa's r300_texture_desc.c: the layer the single-sample size x samples, the
 * pitch the single-sample one, 32 x 16 pixel tiles); drawing goes there, and resolve averages them into the buffer
 * GL draws to. ms_n 0: none. */

static void validate(void)
{
    dgl_texture *t0 = dgl_gl.texture_2d ? dgl_unit_texture(0) : NULL;
    dgl_texture *t1 = dgl_gl.texture_2d1 ? dgl_unit_texture(1) : NULL;
    xtex *x[2] = { NULL, NULL };
    r300_stage st[2];
    int k[4], n = 0, u;
    const dgl_fbo_target *fbt = dgl_fbo_now();
    if (valid_ok && t0 == valid_tex[0] && t1 == valid_tex[1] && !(t0 && (t0->dirty || t0->level[0].idx)) &&
        !(t1 && (t1->dirty || t1->level[0].idx)) && dgl_gl.tex_proj == valid_proj && prog_mode == valid_prog &&
        !(dgl_gl.dirty & (DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP)))
        return;
    flush();
    rows_up = fbt != NULL;
    vx_s = dgl_gl.viewport[2] * 0.5f, vx_o = dgl_gl.viewport[0] + dgl_gl.viewport[2] * 0.5f;
    if (rows_up)
        vy_s = dgl_gl.viewport[3] * 0.5f, vy_o = dgl_gl.viewport[1] + dgl_gl.viewport[3] * 0.5f;
    else
        vy_s = -dgl_gl.viewport[3] * 0.5f, vy_o = dgl_ctx.height - (dgl_gl.viewport[1] + dgl_gl.viewport[3] * 0.5f);
    vz_s = (float)((dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    vz_o = (float)(dgl_gl.depth_near + (dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    target_vars(fbt);
    if (fbt) {                                  /* (D10: a framebuffer object's images, linear, rows in GL's order) */
        if (ms_n && r300_ms) {                  /* (no multisampling into a framebuffer object) */
            r300_ms = 0;
            r300_msaa(0);
        }
        scissor(1, k);
        if (tg_cbytes)
            r300_target(tg_coff, (int)tg_cpitch, tg_cbytes * 8, k[0], k[1], k[2], k[3]);
        else                                    /* (no colour: the zeta's memory named, every colour write off below) */
            r300_target(tg_zoff, tg_zpx ? tg_zpx * (tg_zbits == 16 ? 2 : 4) : 64, tg_zbits == 16 ? 16 : 32, k[0], k[1],
                        k[2], k[3]);
    } else {
        if (ms_n && !r300_ms) {
            r300_ms = 1;
            r300_msaa(ms_n);
        }
        scissor(1, k);
        if (ms_n)
            r300_target(ms_col, ms_pitch * 4, 32, k[0], k[1], k[2], k[3]);
        else
            r300_target(rg_radeon_color_off(dgl_ctx.draw_front), rg_radeon.pitch_bytes, rg_radeon.bpp, k[0], k[1],
                        k[2], k[3]);
    }

    /* Textures: stage 0 the first unit with one (unit 1 alone takes stage 0), then the second. (D7-D9: a program
     * draw's units, layout and fragment program are the program path's: pstate) */
    for (u = 0; u < 2 && !prog_mode; u++) {
        dgl_texture *t = u ? t1 : t0;
        if (!t || !(x[n] = unit_tex(n, u, t)))
            continue;
        unit_src[n] = u;
        st[n].env = env_of(dgl_tex_env(u));
        st[n].family = x[n]->family;
        st[n].proj = (int)(dgl_gl.tex_proj >> u & 1u);      /* (D10: TXP; the compare in the program) */
        st[n].cmp = (x[n]->fmt == R300_TEXF_Z16 || x[n]->fmt == R300_TEXF_Z24) && t->compare_mode == GL_COMPARE_R_TO_TEXTURE_ARB
                  ? 1 + (int)((t->compare_func - GL_NEVER) & 7u) : 0;
        st[n].dmode = t->depth_mode == GL_INTENSITY ? 1 : t->depth_mode == GL_ALPHA ? 2 : 0;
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
    if (!prog_mode) {
        r300_layout_fog(n, fogging);
        valid_n++;
        r300_fprog(n, st);
        vfloats = 4 * (2 + n + fogging);
        p_loaded = NULL, p_lay = -1, p_tx = ~0u;    /* (D7-D9: the program path's sent again at its next draw) */
    }

    /* The tests, the blend, the mask. */
    r300_blend(dgl_gl.blend, bfactor(dgl_gl.blend_src), bfactor(dgl_gl.blend_dst));
    r300_a2c = ms_n && !rows_up && dgl_gl.multisample && dgl_gl.sample_a2c;   /* (D3: with r300_ms, through
                                                                                 * r300_alpha_test) */
    {
        GLenum at_func;                         /* (the application's test, or alpha-0 fragments' under blending) */
        GLfloat at_ref;
        if (dgl_alpha_test_eff(&at_func, &at_ref)) {
            float rf = at_ref * 255.0f + 0.5f;
            r300_alpha_test(1, (int)(at_func - GL_NEVER), rf < 0.0f ? 0 : rf > 255.0f ? 255 : mga_ifloor(rf));
        } else
            r300_alpha_test(0, 0, 0);
    }
    if (tg_zbits) {
        if (dgl_gl.depth_test)
            r300_depth(tg_zoff, tg_zpx, tg_zbits, zs_of(dgl_gl.depth_func), dgl_gl.depth_mask);
        else if (dgl_gl.stencil_test && tg_zbits == 24 && tg_stencil)
            r300_depth(tg_zoff, tg_zpx, 24, R300_ZS_ALWAYS, 0);    /* (the buffer bound for the stencil) */
        else if (q_live)                        /* (a query's samples are the Z unit's count: with the unit off the
                                                 * X1650 counted none, t76's additive quad 2026-12-10; on, always
                                                 * passing, writing nothing, the same picture) */
            r300_depth(tg_zoff, tg_zpx, tg_zbits, R300_ZS_ALWAYS, 0);
        else
            r300_depth(0, 0, tg_zbits, -1, 0);
    } else
        r300_depth(0, 0, 16, -1, 0);            /* (D10: a framebuffer object without depth: the test off) */
    if (dgl_gl.stencil_test && tg_zbits == 24 && tg_stencil) {  /* (D10b: a framebuffer object's packed one too) */
        r300_stencil(1, zs_of(dgl_gl.stencil_func), dgl_gl.stencil_ref < 0 ? 0 : dgl_gl.stencil_ref > 255 ? 255 : dgl_gl.stencil_ref,
                     (int)(dgl_gl.stencil_mask & 255u), (int)(dgl_gl.stencil_writemask & 255u), sop(dgl_gl.stencil_fail),
                     sop(dgl_gl.stencil_zfail), sop(dgl_gl.stencil_zpass));
        if (progs_ok())
            stencil_back();                     /* (D9: ATI_separate_stencil's back faces) */
    } else {
        r300_stencil(0, 0, 0, 0, 0, 0, 0, 0);
        if (dgl_gl.stencil_test)
            warn_once(5, "the stencil test needs a 32-bit context (Z24S8): not drawn at 16 bits");
    }
    r300_color_mask4(!tg_cbytes ? 0u : (dgl_gl.color_mask[0] ? 1u : 0u) | (dgl_gl.color_mask[1] ? 2u : 0u) |
                                       (dgl_gl.color_mask[2] ? 4u : 0u) | (dgl_gl.color_mask[3] ? 8u : 0u));
    if (!tg_cbytes)
        r300_blend(0, 0, 0);                    /* (D10: no colour drawn: no blending reads it either) */
    dgl_gl.dirty &= ~(DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP);
    valid_ok = 1;
    valid_prog = prog_mode;
    valid_tex[0] = t0, valid_tex[1] = t1;
    valid_proj = dgl_gl.tex_proj;
}

/* ---- Drawing ---------------------------------------------------------------- */

static float batch[BATCH_VERTS * MAX_FLOATS];
static int nbatch;                      /* vertices in it */

/* A stuck engine (the ring fetched nothing for half a second, or a wait for the engine ran out): the program ends
 * here with what was last sent. No reset: on bench F's X550 a reset didn't clear a hung 3D engine and the next
 * program's register writes froze the PC (2026-11-25); the ring's queue off, no more engine writes (radeon_dead), the
 * PC to be switched off and on. */
static void trace_say(const char *line) { DGL_ERR("%s", line); }
static DGL_COLD void cp_lost_resync(void);

static void stuck_end(void)
{
    if (radeon_cp_lost) {                       /* (not stuck: the ring turned off under the program, the engine idle) */
        cp_lost_resync();
        return;
    }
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
    prog_mode = (dgl_gl.vp_enabled | dgl_gl.fp_enabled | dgl_prog_route_all) && progs_ok();     /* (D7-D9; D10b: a
                                                 * cube map's or rectangle's route sets it at its own draws) */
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
    PROF_SCOPE(PROF_D_PROJ);
    dgl_cvtx in[3], out[9];
    float v[9 * MAX_FLOATS];
    int n, i, flat = dgl_gl.shade_model == GL_FLAT;
    unsigned ga, gb, gc;
    if (tnl_now | prog_mode)
        cpu_mode();                     /* (D6: the CPU path's state again after the card's transform; D8 a program's) */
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
    if (tnl_now | prog_mode)
        cpu_mode();                     /* (D6: the CPU path's state again after the card's transform; D8 a program's) */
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
    dgl_cvtx in[3], out[9];
    float p[2 * MAX_FLOATS], q[4 * MAX_FLOATS];
    float hw = (dgl_gl.line_width > 1.0f ? dgl_gl.line_width : 1.0f) * 0.5f;
    int i;
    if (tnl_now | prog_mode)
        cpu_mode();                     /* (D6: the CPU path's state again after the card's transform; D8 a program's) */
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
    if (tnl_now | prog_mode)
        cpu_mode();                     /* (D6: the CPU path's state again after the card's transform; D8 a program's) */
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

/* ---- D6: the card's own transform (the R300, R400 and R500 families' PVS) ---------------------------------------
 *
 * The fixed-function generator's program (progff.c) compiled for the family (r500vs.c), its vertices in object space
 * through 3D_DRAW_IMMD_2 as the CPU path's window vertices go (r300_draw), each input a stream of four floats; its
 * outputs the CPU layout's (the position, the colour, the units' coordinates, the fog distance), so the textures,
 * the fragment program and the rest of validate's state are the CPU path's own. The card clips (no user planes)
 * and transforms to the viewport; culling by the setup unit. The CPU's path for what this doesn't take: lines and
 * points, polygon modes and offset, flat shading, two-sided lighting, cube maps, user clip planes, texture
 * coordinates of a projective q (texgen on q, a texture matrix's last row), a program over the family's length.
 * On by default on the R500 (the X1650 Pro, athlon64 2026-12-07: FW1 451.7 fps with write-combining, 425.0 without,
 * against the CPU's 371.1) and the R400 (the X700 Pro there the same evening: FW1 529.8 uncached, 576.8 with
 * write-combining, against 392.0). Off on the R300 family (DGL_TNL=1 turns it on): measured on t42pro's RV350
 * (2026-12-16, AGP not enabled, the ring and the vertex area fetched over PCI through the AIC's GART), it lost in
 * GLQuake (130.7 fps against the CPU's 182.6 with write-combining) and Quake 2 (59.5 against 101.0), and won only
 * Fifth Wheel's FW1 with write-combining (189.9 against 172.3; uncached 92.1); FW1H level (105.8, 106.1). DGL_TNL=0:
 * never. */
#define TNL_VPC DGL_TNL_PROGRAMS                 /* (programs resident: 16, gl_prog.h; 8 thrashed under Fifth Wheel's
                                                 * shadow maps) */
#define TNL_STAGE 3999                          /* (floats staged: whole triangles of up to 5 streams of four) */
/* (serial 0: an empty entry, the generator's and the ARB programs' serials counting from 1; imap: each input's stream,
 * -1 none; 64 bytes, the 16 in the bytes the 8 had before (tnl_vpcs), so no static after them moves) */
typedef struct { unsigned serial; int sig, slot, n, kconst, nconst, ni, kbase; int8_t imap[PIR_VI_COUNT]; } tnl_vpc;
/* (kbase, D10b: the slot the program's constants start at, above 0 by its most negative relative offset: the PVS's
 * constant index is unsigned, so pal[A0.x - 3] with pal at 0 can't be encoded; Mesa's rc_emulate_negative_addressing
 * moves the offset into the ARL instead) */
static int rel_shift(const pir_prog *p)
{
    int i, k, m = 0;
    for (i = 0; i < p->n; i++)
        for (k = 0; k < 3; k++)
            if (p->ins[i].s[k].file == PIR_CONST && p->ins[i].s[k].rel && p->ins[i].s[k].index < m)
                m = p->ins[i].s[k].index;
    return -m;
}
static union { tnl_vpc e[TNL_VPC]; char was[8 * 164]; } tnl_vpcs;     /* (164: the entry's size with 8 of them) */
#define vpc (tnl_vpcs.e)
_Static_assert(sizeof tnl_vpcs == 8 * 164, "the programs' table in the bytes it had");
static int vpc_next, vp_slot_next = 16, tcl_cur = -1, tconst_of = -1, tnl_on = -1, tnl_trace;
static unsigned tcl_valid_n;
static float tcl_last[7];
static pir_prog *tnl_prog;               /* (a program's compile: the heap's, made with the back end's tables, 32 KB) */
static r500_vs *tnl_vs;                 /* (16 KB, likewise) */
static float tnl_buf[TNL_STAGE];
static unsigned long tnl_draws_n, tnl_tris_n, tnl_no[5];
static unsigned long tnl_vs_made, tnlp_fetched, tnl_inline_n;   /* (DGL-TNLSTAT: vertex programs compiled and
                                                 * loaded; program draws whose vertices dgl_prog_fetch read, a corner at
                                                 * a time, inline; the fixed function's draws inline, not from memory) */

static int tnl_enabled(void)
{
    if (tnl_on < 0) {
        const char *e = getenv("DGL_TNL"), *t = getenv("DGL_TNL_TRACE");
        tnl_on = (radeon.flags & RADEON_R300) && radeon_cp_running() &&
                 (e && (*e == '0' || *e == '1') ? *e == '1' : (radeon.flags & (RADEON_R500 | RADEON_R420)) != 0);
        tnl_trace = t && *t == '1';
    }
    return tnl_on;
}

/* The chip's polygon offset as last written (r300_3d_init leaves it off): on the engine's own triangles only, the CPU
 * path offsetting its window vertices itself (offset_for). engine_offset(1) at each engine draw sets it from GL's
 * (r300_poly_offset's scale), engine_offset(0) on leaving the engine turns it off. */
static int hw_off;
static float hw_off_s, hw_off_u;
/* Whether the engine draws polygon-offset triangles (Forest's shadow pass on the X1650: every such draw the CPU's,
 * 2026-12-10); DGL_R300_HWOFFSET=0: the CPU's path for them, as before. */
static int hw_offset_ok(void)
{
    static int ok = -1;
    if (ok < 0) {
        const char *e = getenv("DGL_R300_HWOFFSET");
        ok = !(e && *e == '0');
    }
    return ok;
}
static void engine_offset(int engine)
{
    const int on = engine && dgl_gl.offset_fill && (dgl_gl.offset_factor != 0.0f || dgl_gl.offset_units != 0.0f);
    const float sc = on ? dgl_gl.offset_factor * 12.0f : 0.0f;
    const float un = on ? dgl_gl.offset_units * (tg_zbits == 24 ? 2.0f : 4.0f) : 0.0f;
    if (on == hw_off && (!on || (sc == hw_off_s && un == hw_off_u)))
        return;
    flush();
    r300_poly_offset(on, sc, un);
    hw_off = on, hw_off_s = sc, hw_off_u = un;
}

static void tnl_leave(void)
{
    if (!tnl_now)
        return;
    tnl_now = 0;
    engine_offset(0);
    r300_tcl_off();
    valid_ok = 0;                               /* (the layout and the pass-through program at the next validate) */
    p_lay = -1;
    tcl_cur = -1;
}

static void cpu_mode(void)
{
    tnl_leave();
    prog_mode = 0;
    validate();
}

/* The generator's outputs moved where the CPU layout carries them: unit u's coordinates to its stage's set, the fog
 * distance to the set after them; the others but the position and the colour dropped (the NV30 back end's vp_remap) */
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
            } else if (o != PIR_VO_HPOS && o != PIR_VO_COL0)
                continue;
            p->outputs |= 1u << in.d.index;
        }
        p->ins[j++] = in;
    }
    p->n = j;
    pir_dead_code(p);
}

/* A texture matrix with a projective last row (q from s, t or r): not for this path, whose sets carry q 1 */
static int tex_projective(int unit)
{
    const float *m = unit ? dgl_gl.tex1.stack[dgl_gl.tex1.depth - 1].m : dgl_gl.tex.stack[dgl_gl.tex.depth - 1].m;
    return m[3] != 0.0f || m[7] != 0.0f || m[11] != 0.0f || m[15] != 1.0f;
}

/* (non-finite vertices) tnl_pack's positions' DGL_NF_BITS or'ed: bit 31 set by a non-finite one since its caller
 * cleared it (x, y, z and w as fetched: w is 1 where the array has none) */
static unsigned pack_nf;

/* One vertex's inputs as streams of four floats (the program's inputs in the stream order of c->imap) */
static int tnl_pack(float *o, GLint i, const tnl_vpc *c)
{
    dgl_vin v;
    int k = 0;
    dgl_vertex_of(i, &v);
    {
        const dgl_bits32 *u = (const dgl_bits32 *)v.pos;
        pack_nf |= DGL_NF_BITS(u[0]) | DGL_NF_BITS(u[1]) | DGL_NF_BITS(u[2]) | DGL_NF_BITS(u[3]);
    }
    if (c->imap[PIR_VI_POS] >= 0)
        o[k] = v.pos[0], o[k + 1] = v.pos[1], o[k + 2] = v.pos[2], o[k + 3] = v.pos[3], k += 4;
    if (c->imap[PIR_VI_NORMAL] >= 0)
        o[k] = v.nrm[0], o[k + 1] = v.nrm[1], o[k + 2] = v.nrm[2], o[k + 3] = 0.0f, k += 4;
    if (c->imap[PIR_VI_COL0] >= 0)
        o[k] = v.col[0], o[k + 1] = v.col[1], o[k + 2] = v.col[2], o[k + 3] = v.col[3], k += 4;
    if (c->imap[PIR_VI_TEX0] >= 0)
        o[k] = v.tex[0], o[k + 1] = v.tex[1], o[k + 2] = v.texr[0], o[k + 3] = 1.0f, k += 4;
    if (c->imap[PIR_VI_TEX0 + 1] >= 0)
        o[k] = v.tex1[0], o[k + 1] = v.tex1[1], o[k + 2] = v.texr[1], o[k + 3] = 1.0f, k += 4;
    return k;
}

/* The draw's triangles as a list, GL's winding kept (a strip's odd ones turned, a quad's two, a fan's and a
 * polygon's from the first vertex) */
static int tri_of(GLenum mode, GLsizei count, int t, int v[3])
{
    switch (mode) {
    case GL_TRIANGLES:
        if (3 * t + 2 >= count) return 0;
        v[0] = 3 * t, v[1] = 3 * t + 1, v[2] = 3 * t + 2;
        return 1;
    case GL_TRIANGLE_STRIP:
        if (t + 2 >= count) return 0;
        if (t & 1)
            v[0] = t + 1, v[1] = t, v[2] = t + 2;
        else
            v[0] = t, v[1] = t + 1, v[2] = t + 2;
        return 1;
    case GL_TRIANGLE_FAN: case GL_POLYGON:
        if (t + 2 >= count) return 0;
        v[0] = 0, v[1] = t + 1, v[2] = t + 2;
        return 1;
    case GL_QUADS: {
        const int q = t >> 1;
        if (4 * q + 3 >= count) return 0;
        if (t & 1)
            v[0] = 4 * q, v[1] = 4 * q + 2, v[2] = 4 * q + 3;
        else
            v[0] = 4 * q, v[1] = 4 * q + 1, v[2] = 4 * q + 2;
        return 1;
    }
    case GL_QUAD_STRIP: {
        const int q = t >> 1;
        if (2 * q + 3 >= count) return 0;
        if (t & 1)
            v[0] = 2 * q, v[1] = 2 * q + 3, v[2] = 2 * q + 2;
        else
            v[0] = 2 * q, v[1] = 2 * q + 1, v[2] = 2 * q + 3;
        return 1;
    }
    }
    return 0;
}

/* ---- D6: the engine's vertices from memory, the shared approach (the NV30 back end's): each array the program reads
 * copied in its own type (floats, shorts, bytes; PROG_STREAM_CNTL's types, the swizzles filling what the data lacks),
 * a buffer object's kept in video memory and copied once, the rest streamed: into video memory where the CPU writes it
 * write-combining, else into the command processor's area in system memory (rg/radeon.c asks for it then), which the
 * chip fetches through its GART; indices in the draw's packet (the ring is system memory: a copy into cached memory),
 * the primitive the card's own. An attribute without an array: its value in a one-element stream (stride 0). What
 * this doesn't take goes inline as before (four floats a stream, triangle lists): float colours (clamped there),
 * types the card hasn't, sparse or huge index ranges. DGL_TNL_FEED=0: always inline. (A program's draw: up to nine
 * streams, r300_tcl_on's, its coordinate sets 2-7 too: fd_sets.) */
#define FD_N 9
#define R300_INDX_MAX_BE 16000                  /* (r300tri.c's R300_INDX_MAX: indices in one packet) */
#define R300_INDX_PIECE (R300_INDX_MAX_BE / 3 * 3)  /* (a longer list of triangles: packets of whole triangles) */
#define FD_SA_SIZE (2u << 20)
#define FD_SA_PARTS 4u
#define FD_SA_PART (FD_SA_SIZE / FD_SA_PARTS)
#define SWZ(x, y, z, w) ((uint32_t)(x) | (uint32_t)(y) << 3 | (uint32_t)(z) << 6 | (uint32_t)(w) << 9 | 0xFu << 12)
#define SX 0
#define SY 1
#define SZ 2
#define SW 3
#define S0 4
#define S1 5
typedef struct {
    int n;
    const dgl_array *arr[FD_N];                 /* (the array each stream copies; NULL: the value for every vertex) */
    const unsigned char *src[FD_N];             /* (NULL: the value for every vertex, cval) */
    uint32_t sstride[FD_N], esize[FD_N], dstride[FD_N], type[FD_N], swz[FD_N];
    float cval[FD_N][4];
    int posf;                                   /* (the positions, stream 0, floats: tested as fd_copy copies them) */
} r3lay;
static int fd_on = -1, fd_fmt_ok;
static uint32_t fd_type_last[FD_N], fd_swz_last[FD_N];
static int fd_n_last;
static uint32_t fd_sa_block, fd_sa_off, fd_sa_n, fd_sa_mark[FD_SA_PARTS];
static uint32_t fd_va_used, fd_va_fence[2];
static int fd_va_half;
static unsigned long fd_draws, fd_streamed, fd_bytes;

/* stream k from array a: size the components the program may read, colour the unsigned bytes only */
static int fd_arr(r3lay *L, int k, const dgl_array *a, int size, int kind)   /* kind: 0 position/coords, 1 normal, 2 colour */
{
    uint32_t ts;
    if (size > a->size)
        size = a->size;
    L->arr[k] = a;
    L->src[k] = (const unsigned char *)dgl_buffer_address(a->buf, a->ptr);
    switch (a->type) {
    case GL_FLOAT:
        if (kind == 2) return 0;
        ts = 4;
        L->type[k] = (uint32_t)(size - 1);      /* (FLOAT_1 0 .. FLOAT_4 3) */
        L->esize[k] = 4u * (uint32_t)size;
        break;
    case GL_SHORT:
        if (kind == 2) return 0;
        ts = 2;
        L->type[k] = (size <= 2 ? R300_DATA_TYPE_SHORT_2 : R300_DATA_TYPE_SHORT_4) | (1u << 14) |
                     (kind == 1 ? 1u << 15 : 0u);                       /* (SIGNED; NORMALIZE for normals) */
        L->esize[k] = size <= 2 ? 4u : 8u;
        break;
    case GL_UNSIGNED_BYTE:
        if (kind != 2) return 0;
        ts = 1;
        L->type[k] = R300_DATA_TYPE_BYTE | (1u << 15);                  /* (four bytes, NORMALIZE) */
        L->esize[k] = 4u;
        break;
    default:
        return 0;
    }
    L->sstride[k] = a->stride ? (uint32_t)a->stride : (uint32_t)a->size * ts;
    L->dstride[k] = L->esize[k];
    L->swz[k] = SWZ(SX, size >= 2 ? SY : S0, size >= 3 ? SZ : S0, size >= 4 ? SW : S1);
    return (int)((uint32_t)size * ts);          /* (the bytes copied a vertex: the element padded after them) */
}

static void fd_con(r3lay *L, int k, float x, float y, float z, float w)
{
    L->arr[k] = NULL;
    L->src[k] = NULL;
    L->type[k] = R300_DATA_TYPE_FLOAT_4;
    L->swz[k] = SWZ(SX, SY, SZ, SW);
    L->esize[k] = 16u, L->dstride[k] = 0u, L->sstride[k] = 0u;
    L->cval[k][0] = x, L->cval[k][1] = y, L->cval[k][2] = z, L->cval[k][3] = w;
}

static float fd_clamp(float v) { return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v; }

static int fd_prog;                     /* (D10b) fd_plan for a program's draw: sets 0 and 1 with their q (a size-4 array's
                                         * w, the current q given), not the fixed function's 2 or 3 components */

/* (D10b) set g's (0 or 1) component count from its array, and its current coordinates, for fd_plan */
static int fd_tsize(const dgl_array *a) { return fd_prog && a->size > 3 ? 4 : dgl_gl.texr_used ? 3 : 2; }
static void fd_tcur(r3lay *L, int k, int g)
{
    if (fd_prog && (dgl_gl.tq_live >> g & 1u))
        fd_con(L, k, dgl_gl.cur_tq[g][0], dgl_gl.cur_tq[g][1], dgl_gl.cur_tq[g][2], dgl_gl.cur_tq[g][3]);
    else
        fd_con(L, k, g ? dgl_gl.cur_tex1[0] : dgl_gl.cur_tex[0], g ? dgl_gl.cur_tex1[1] : dgl_gl.cur_tex[1],
               dgl_gl.texr_used ? dgl_gl.cur_texr[g] : 0.0f, 1.0f);
}

/* (a program's draw) Its coordinate sets 2-7 after stream k, in c->imap's order: each array as progdraw.c's inputs read
 * it (its own size, (0, 0, 0, 1) filling the rest; fd_arr's floats and shorts), else the set's current coordinates.
 * The streams then, or -1: not this way. Echoes' plants (EV16, eight a draw by one-hot weights in sets 1-3) went
 * through dgl_prog_fetch a vertex a corner, inline, while the fixed function's sets were the only ones streamed: about
 * 8.5 ms of the X1650's Ultra walk frame (34.6 against the CPU batch's 25.3), 2026-12-11. DGL_TNL_SETS=0: as then. */
static int fd_sets_on = -1;
D79 static int fd_sets(r3lay *L, const tnl_vpc *c, uint32_t srcb[FD_N], int k)
{
    int g, b;
    if (fd_sets_on < 0) {
        const char *e = getenv("DGL_TNL_SETS");
        fd_sets_on = !(e && *e == '0');
    }
    for (g = 2; g < DGL_COORD_SETS; g++) {
        const dgl_array *a;
        if (c->imap[PIR_VI_TEX0 + g] < 0)
            continue;
        if (!fd_sets_on || k >= FD_N)
            return -1;
        a = dgl_tc_array(g);
        if (a->enabled) {
            if (!(b = fd_arr(L, k, a, 4, 0)))
                return -1;
            srcb[k++] = (uint32_t)b;
        } else
            fd_con(L, k++, dgl_gl.cur_tcx[g - 2][0], dgl_gl.cur_tcx[g - 2][1], dgl_gl.cur_tcx[g - 2][2],
                   dgl_gl.cur_tcx[g - 2][3]);
    }
    return k;
}

/* The program's inputs in c->imap's order (tnl_pack's) from the arrays; srcb: bytes a vertex each copies (0 constant) */
static int fd_plan(r3lay *L, const tnl_vpc *c, uint32_t srcb[FD_N])
{
    int k = 0, b;
    if (fd_on < 0) {
        const char *e = getenv("DGL_TNL_FEED"), *w = getenv("DGL_R300_SETTLE");
        fd_on = !(e && *e == '0');
        r300_tcl_settle = !(w && *w == '0');    /* (the flush and idle wait after each draw: a measure) */
    }
    if (!fd_on || !dgl_draw_from_arrays())
        return 0;
    memset(srcb, 0, FD_N * sizeof *srcb);
    if (c->imap[PIR_VI_POS] >= 0) {
        if (!(b = fd_arr(L, k, &dgl_gl.va, 4, 0)))
            return 0;
        srcb[k++] = (uint32_t)b;
    }
    if (c->imap[PIR_VI_NORMAL] >= 0) {
        if (!dgl_gl.nrm_used)
            fd_con(L, k++, 0.0f, 0.0f, 1.0f, 0.0f);
        else if (dgl_gl.na.enabled) {
            if (!(b = fd_arr(L, k, &dgl_gl.na, 3, 1)))
                return 0;
            srcb[k++] = (uint32_t)b;
        } else
            fd_con(L, k++, dgl_gl.cur_normal[0], dgl_gl.cur_normal[1], dgl_gl.cur_normal[2], 0.0f);
    }
    if (c->imap[PIR_VI_COL0] >= 0) {
        if (dgl_gl.ca.enabled) {
            if (!(b = fd_arr(L, k, &dgl_gl.ca, 4, 2)))
                return 0;
            srcb[k++] = (uint32_t)b;
        } else
            fd_con(L, k++, fd_clamp(dgl_gl.cur_color[0]), fd_clamp(dgl_gl.cur_color[1]), fd_clamp(dgl_gl.cur_color[2]),
                   fd_clamp(dgl_gl.cur_color[3]));
    }
    if (c->imap[PIR_VI_TEX0] >= 0) {
        if (dgl_gl.ta.enabled) {
            if (!(b = fd_arr(L, k, &dgl_gl.ta, fd_tsize(&dgl_gl.ta), 0)))
                return 0;
            srcb[k++] = (uint32_t)b;
        } else
            fd_tcur(L, k++, 0);
    }
    if (c->imap[PIR_VI_TEX0 + 1] >= 0) {
        if (dgl_gl.ta1.enabled) {
            if (!(b = fd_arr(L, k, &dgl_gl.ta1, fd_tsize(&dgl_gl.ta1), 0)))
                return 0;
            srcb[k++] = (uint32_t)b;
        } else
            fd_tcur(L, k++, 1);
    }
    if (fd_prog && k < c->ni && (k = fd_sets(L, c, srcb, k)) < 0)
        return 0;
    L->n = k;
    L->posf = c->imap[PIR_VI_POS] >= 0 && dgl_gl.va.type == GL_FLOAT;
    return k == c->ni;
}

static uint32_t fd_bytes_of(const r3lay *L, uint32_t nv)
{
    uint32_t b = 0;
    int k;
    for (k = 0; k < L->n; k++)
        b += L->src[k] ? (nv * L->dstride[k] + 63u) & ~63u : 64u;
    return b;
}

/* Vertices v0 .. v0 + nv - 1 copied to dst (a CPU pointer) at chip address base; addr: each stream's address (its
 * element 0 is vertex v0: the draw's indices less v0). arrays_only: the values for every vertex left out (a kept
 * copy's; its draws put them in the streaming area). Bit 31 of the result: a position among them not finite (float
 * positions' words tested as they're copied) */
static unsigned fd_copy(const r3lay *L, const uint32_t srcb[FD_N], GLint v0, uint32_t nv, volatile uint8_t *dst,
                        uint32_t base, uint32_t addr[FD_N], int arrays_only)
{
    uint32_t at = 0, i;
    unsigned nf = 0;
    int k;
    for (k = 0; k < L->n; k++) {
        volatile uint32_t *d = (volatile uint32_t *)(dst + at);
        if (!L->src[k]) {                       /* (the value for every vertex) */
            uint32_t w[4];
            if (arrays_only)
                continue;
            memcpy(w, L->cval[k], 16);
            d[0] = w[0], d[1] = w[1], d[2] = w[2], d[3] = w[3];
            addr[k] = base + at;
            at += 64u;
            continue;
        }
        {
            const unsigned char *s = L->src[k] + (size_t)v0 * L->sstride[k];
            const uint32_t ds = L->dstride[k], nw = ds / 4u, sb = srcb[k];
            if (!k && L->posf) {                /* (the positions as floats: whole words, sb == ds, each tested) */
                if (L->sstride[k] == ds) {      /* (tightly packed: one run) */
                    const dgl_bits32 *q = (const dgl_bits32 *)s;
                    for (i = nv * nw; i; i--) {
                        const uint32_t w = *q++;
                        nf |= DGL_NF_BITS(w);
                        *d++ = w;
                    }
                } else
                    for (i = 0; i < nv; i++, s += L->sstride[k]) {
                        const dgl_bits32 *q = (const dgl_bits32 *)s;
                        uint32_t j;
                        for (j = 0; j < nw; j++) {
                            const uint32_t w = q[j];
                            nf |= DGL_NF_BITS(w);
                            *d++ = w;
                        }
                    }
            } else if (L->sstride[k] == ds && sb == ds)
                memcpy((void *)d, s, (size_t)nv * ds);
            else
                for (i = 0; i < nv; i++, s += L->sstride[k]) {
                    uint32_t w[4] = { 0, 0, 0, 0 }, j;
                    memcpy(w, s, sb);
                    for (j = 0; j < nw; j++)
                        *d++ = w[j];
                }
            addr[k] = base + at;
            at += (nv * ds + 63u) & ~63u;
        }
    }
    fd_bytes += at;
    return nf;
}

/* Room for bytes in the streaming area: the CPU's pointer and the chip's address, or 0 */
static int fd_room(uint32_t bytes, volatile uint8_t **cpu, uint32_t *chip)
{
    if (radeon_cp_varea) {                      /* (system memory: two halves, a fence after each half's last draw) */
        const uint32_t half = ((radeon_cp_varea_bytes) / 2u) & ~63u;
        if (bytes > half)
            return 0;
        fd_va_used = (fd_va_used + 63u) & ~63u;
        if (fd_va_used + bytes > half) {
            fd_va_fence[fd_va_half] = radeon_cp_fence();
            fd_va_half ^= 1;
            fd_va_used = 0;
            if (fd_va_fence[fd_va_half] && radeon_cp_fence_wait(fd_va_fence[fd_va_half], 1000000u) != 0)
                return 0;
        }
        *cpu = radeon_cp_varea + (uint32_t)fd_va_half * half + fd_va_used;
        *chip = radeon_cp_varea_gart + (uint32_t)fd_va_half * half + fd_va_used;
        fd_va_used += bytes;
        return 1;
    }
    if (bytes > FD_SA_PART)
        return 0;
    if (!fd_sa_off) {
        if (dgl_vram_alloc(FD_SA_SIZE + 256u, &fd_sa_block) != 0)
            return 0;
        fd_sa_off = (fd_sa_block + 255u) & ~255u;
        fd_sa_n = 0;
        memset(fd_sa_mark, 0, sizeof fd_sa_mark);
    }
    {
        uint32_t end = fd_sa_n + bytes, part0 = fd_sa_n ? (fd_sa_n - 1u) / FD_SA_PART : (uint32_t)-1, q;
        if (end > FD_SA_SIZE) {
            fd_sa_n = 0;
            part0 = (uint32_t)-1;
            end = bytes;
        }
        for (q = part0 + 1u; q * FD_SA_PART < end; q++)
            if (fd_sa_mark[q] && radeon_cp_fence_wait(fd_sa_mark[q], 1000000u) != 0)
                return 0;
        for (q = fd_sa_n / FD_SA_PART; q <= (fd_sa_n + bytes - 1u) / FD_SA_PART; q++)
            fd_sa_mark[q] = 0;                  /* (marked after the draw) */
    }
    *cpu = radeon.fb + fd_sa_off + fd_sa_n;
    *chip = radeon.fb_location + fd_sa_off + fd_sa_n;
    fd_sa_n += bytes;
    return 1;
}

/* (D6) Buffer objects' vertices kept in video memory (the NV30 back end's cache): a draw whose every array is in a
 * GL_STATIC_DRAW buffer has its vertices 0..its highest index copied once in the streams' own types, and drawn from
 * there while nothing they came from changed (the buffers' generations, the arrays' layout, the streams' types). The
 * values for every vertex go to the streaming area at each draw. The block as the NV back end's: at most a third of the
 * heap, 64 MB down to 4 MB, a slot a 16 KB; each copy its own room in it (kcache.h), freed once the card has finished
 * the frame that last drew it, if it was remade bigger, its buffer changed or it hasn't been drawn lately; the CPU
 * waits for the card only when nothing can go without it (fkc.drops; before, everything went at that wait, the block
 * full). */
#define FK_SLOTS_PER (16u << 10)
#define FK_HASH 1024
typedef struct {
    struct { const void *b, *ptr; unsigned serial, gen; GLsizei stride; GLenum type; GLint size; } a[FD_N];
    uint32_t type[FD_N];
    int n;
} fkey;
static struct fkent { fkey k; uint32_t off, nv; int live, next; unsigned nf, h; } *fk;   /* (nf: a position in the
                                                 * copy not finite, bit 31; h: its bucket; fk_slots of them, with the
                                                 * block, each fkc's slot of the same index) */
static int fk_head[FK_HASH], fk_slots;
static uint32_t fk_block, fk_bytes, fk_heap;
static unsigned long fk_hits, fk_made;
static kcache fkc;                              /* (the copies' room in the block) */

static int fk_eq(const fkey *x, const fkey *y)
{
    const uint32_t *a = (const uint32_t *)x, *b = (const uint32_t *)y;
    size_t i;
    for (i = 0; i < sizeof *x / 4u; i++)
        if (a[i] != b[i])
            return 0;
    return 1;
}

static int fk_key(fkey *k, const r3lay *L)
{
    int i, any = 0;
    memset(k, 0, sizeof *k);
    for (i = 0; i < L->n; i++) {
        const dgl_array *a = L->arr[i];
        k->type[i] = L->type[i];
        if (!a)
            continue;
        if (!a->buf || a->buf->usage != GL_STATIC_DRAW_ARB || a->buf->mapped)
            return 0;
        k->a[i].b = a->buf, k->a[i].ptr = a->ptr, k->a[i].serial = a->buf->serial, k->a[i].gen = a->buf->gen;
        k->a[i].stride = a->stride, k->a[i].type = a->type, k->a[i].size = a->size;
        any = 1;
    }
    k->n = L->n;
    return any;
}

static unsigned fk_hash(const fkey *k)
{
    uint32_t h = (uint32_t)k->n;
    int i;
    for (i = 0; i < FD_N; i++)
        h = (h ^ (uint32_t)(uintptr_t)k->a[i].ptr ^ (uint32_t)(uintptr_t)k->a[i].b ^ k->a[i].gen << 7 ^ k->type[i] << 13)
            * 0x9E3779B1u;
    return (h ^ h >> 16) & (FK_HASH - 1);
}

/* (kcache) Copy `slot` freed: out of its bucket */
static DGL_COLD void fk_gone(int slot)
{
    int *p = &fk_head[fk[slot].h];
    while (*p && *p != slot + 1)
        p = &fk[*p - 1].next;
    if (*p)
        *p = fk[slot].next;
    fk[slot].live = 0;
}

/* (kcache) Nothing could be freed without the card reaching what it was given: a fence, waited for */
static DGL_COLD int fk_wait(void) { return radeon_cp_fence_wait(radeon_cp_fence(), 1000000u); }

/* The block, at the first copy (kc_want's size, halved while the heap refuses it, down to 4 MB) and its slots; -1:
 * none (tried again at the next copy) */
static DGL_COLD int fk_start(void)
{
    for (fk_bytes = kc_want(fk_heap); fk_bytes >= (4u << 20); fk_bytes >>= 1)
        if (dgl_vram_alloc(fk_bytes + 256u, &fk_block) == 0)
            break;
    if (fk_block) {
        fk_slots = (int)(fk_bytes / FK_SLOTS_PER);
        free(fk);
        if (!(fk = (struct fkent *)malloc((size_t)fk_slots * sizeof *fk)) ||
            kc_init(&fkc, (fk_block + 255u) & ~255u, fk_bytes, fk_slots) != 0) {
            dgl_vram_free(fk_block);
            fk_block = 0;
        }
        fkc.gone = fk_gone, fkc.wait = fk_wait;
    }
    return fk_block ? 0 : -1;
}

/* The arrays' vertices 0 .. vmax kept: the copy's video memory offset (0: not this way); *nv_kept its vertex count;
 * *nf: bit 31 when a position in the copy isn't finite (tested once, as it was made) */
static uint32_t fk_get(const fkey *k, const r3lay *L, const uint32_t srcb[FD_N], GLint vmax, uint32_t *nv_kept,
                       unsigned *nf)
{
    const uint32_t nv = (uint32_t)vmax + 1u;
    const unsigned h = fk_hash(k);
    uint32_t bytes = 0, off, a[FD_N];
    int i, slot;
    for (i = fk_head[h] - 1; i >= 0; i = fk[i].next - 1)
        if (fk[i].live && fk_eq(&fk[i].k, k)) {
            if (fk[i].nv >= nv) {
                fk_hits++;
                kc_drawn(&fkc, i);              /* (not reused until the card has finished this segment) */
                *nv_kept = fk[i].nv;
                *nf = fk[i].nf;
                return fk[i].off;
            }
            fk[i].live = 0;                     /* (kept for fewer vertices: copied again, bigger) */
            kc_kill(&fkc, i);
            break;
        }
    for (i = 0; i < L->n; i++)
        if (L->src[i])
            bytes += (nv * L->dstride[i] + 63u) & ~63u;
    if (!fk_block && fk_start() != 0)
        return 0;
    if (bytes > fk_bytes / 4u)
        return 0;
    if ((slot = kc_alloc(&fkc, bytes, &off)) < 0)
        return 0;
    *nf = fd_copy(L, srcb, 0, nv, radeon.fb + off, radeon.fb_location + off, a, 1);
    fk[slot].k = *k, fk[slot].off = off, fk[slot].nv = nv, fk[slot].live = 1, fk[slot].nf = *nf, fk[slot].h = h;
    fk[slot].next = fk_head[h], fk_head[h] = slot + 1;
    fk_made++;
    *nv_kept = nv;
    return off;
}

/* The streams' addresses in a kept copy of nv vertices at off (fd_copy's layout of the arrays alone) */
static void fk_addr(const r3lay *L, uint32_t off, uint32_t nv, uint32_t addr[FD_N])
{
    uint32_t at = 0;
    int i;
    for (i = 0; i < L->n; i++)
        if (L->src[i]) {
            addr[i] = radeon.fb_location + off + at;
            at += (nv * L->dstride[i] + 63u) & ~63u;
        }
}

static uint32_t fd_prim(GLenum m)
{
    switch (m) {
    case GL_TRIANGLES: return RADEON_VF_PRIM_TYPE_TRIANGLE_LIST;
    case GL_TRIANGLE_STRIP: return 6u;
    case GL_TRIANGLE_FAN: return 5u;
    case GL_QUADS: return 13u;
    case GL_QUAD_STRIP: return 14u;
    case GL_POLYGON: return 15u;
    }
    return 0;
}

/* The streaming area's quarters that bytes at chip took, fenced (fd_room cleared their marks: marked after the draw) */
static void fd_fence(uint32_t chip, uint32_t bytes)
{
    const uint32_t m = radeon_cp_fence(), end = chip - radeon.fb_location - fd_sa_off + bytes;
    uint32_t q;
    for (q = (end - bytes) / FD_SA_PART; q <= (end - 1u) / FD_SA_PART && q < FD_SA_PARTS; q++)
        fd_sa_mark[q] = m;
}

static int fd_draw(GLenum mode, GLsizei count, const GLint *idx, GLint first, const tnl_vpc *c);

/* (a program's draw) Quads, quad strips and polygons from memory as a list of triangles by indices, split as GL's (and
 * the inline path's, tri_of): the chip's own QUAD_LIST splits a quad along its other diagonal, so a quad whose corners'
 * values don't lie in a plane came out shaded differently: t57's set 5 from an array on the X1650 once sets 2-7 were
 * streamed (worst-frac 0.157 at 16 and 32 bits, 2026-12-11). The fixed function's draws keep the chip's primitives. */
static GLint *fq;
static int fq_cap;
D79 static int fd_tris(GLenum mode, GLsizei count, const GLint *idx, GLint first, const tnl_vpc *c)
{
    int t, k, n = 0, v[3];
    const int need = 3 * (mode == GL_QUADS ? count / 2 : count - 2);
    if (need <= 0 || need > 3 * 65535)
        return 0;
    if (need > fq_cap) {
        GLint *q = (GLint *)realloc(fq, (size_t)need * sizeof *q);
        if (!q)
            return 0;
        fq = q, fq_cap = need;
    }
    for (t = 0; tri_of(mode, count, t, v) && n + 3 <= need; t++)
        for (k = 0; k < 3; k++)
            fq[n++] = idx ? idx[v[k]] : first + v[k];
    return n ? fd_draw(GL_TRIANGLES, n, fq, 0, c) : 0;
}

static int32_t *fd_ibuf;                /* (fd_draw's indices, rebased: R300_INDX_MAX_BE, the heap's, made with the back
                                           end's tables, 62.5 KB) */

/* The draw from memory: 1 drawn, 0 not this way (inline then), -1 a position the draw uses not finite (the copy's
 * positions tested as written, dgl_tnl_nf_pos asked on a hit; no draw sent: the CPU's path) */
static int fd_draw(GLenum mode, GLsizei count, const GLint *idx, GLint first, const tnl_vpc *c)
{
    int32_t *const ibuf = fd_ibuf;
    r3lay L;
    unsigned nf;
    uint32_t srcb[FD_N], nv, bytes, chip, addr[FD_N], esz[FD_N], str[FD_N];
    volatile uint8_t *cpu;
    GLint vmin, vmax;
    int k, i, kept = 0;
    if (fd_prog && (mode == GL_QUADS || mode == GL_QUAD_STRIP || mode == GL_POLYGON))
        return fd_tris(mode, count, idx, first, c);
    if (!fd_plan(&L, c, srcb) || !fd_prim(mode))
        return 0;
    if (idx) {
        if (count > R300_INDX_MAX_BE && mode != GL_TRIANGLES)
            return 0;                           /* (a list of triangles is cut below; a strip or fan the CPU's) */
        vmin = vmax = idx[0];
        for (i = 1; i < count; i++) {
            if (idx[i] < vmin) vmin = idx[i];
            if (idx[i] > vmax) vmax = idx[i];
        }
    } else
        vmin = first, vmax = first + count - 1;
    {   /* (static buffers: from their kept copy, the indices as they are; the values for every vertex streamed) */
        fkey key;
        uint32_t off, nvk;
        if (vmax < 65535 && fk_key(&key, &L) && (off = fk_get(&key, &L, srcb, vmax, &nvk, &nf)) != 0) {
            int nc = 0;
            if ((nf >> 31) && !dgl_tnl_nf_pos(count, idx, first))
                return -1;
            for (k = 0; k < L.n; k++)
                nc += !L.src[k];
            fk_addr(&L, off, nvk, addr);
            bytes = 64u * (uint32_t)nc;
            if (nc) {
                uint32_t a2[FD_N];
                if (!fd_room(bytes, &cpu, &chip))
                    return 0;
                fd_copy(&L, srcb, 0, 0, cpu, chip, a2, 0);      /* (nv 0: the values alone) */
                for (k = 0; k < L.n; k++)
                    if (!L.src[k])
                        addr[k] = a2[k];
            }
            vmin = 0;
            nv = nvk;
            kept = 1;
            goto draw;
        }
    }
    nv = (uint32_t)(vmax - vmin + 1);
    if (nv > 65535u || (idx && nv > 4u * (uint32_t)count))
        return 0;
    bytes = fd_bytes_of(&L, nv);
    if (!fd_room(bytes, &cpu, &chip))
        return 0;
    nf = fd_copy(&L, srcb, vmin, nv, cpu, chip, addr, 0);
    if ((nf >> 31) && !dgl_tnl_nf_pos(count, idx, first)) {
        if (!radeon_cp_varea)
            fd_fence(chip, bytes);              /* (the room taken left as nothing's, its quarters fenced as a draw's) */
        return -1;
    }
draw:
    if (!fd_fmt_ok || fd_n_last != L.n || memcmp(fd_type_last, L.type, (size_t)L.n * 4u) ||
        memcmp(fd_swz_last, L.swz, (size_t)L.n * 4u)) {
        r300_tcl_streams(L.n, L.type, L.swz);
        memcpy(fd_type_last, L.type, (size_t)L.n * 4u), memcpy(fd_swz_last, L.swz, (size_t)L.n * 4u);
        fd_n_last = L.n, fd_fmt_ok = 1;
    }
    for (k = 0; k < L.n; k++) {
        esz[k] = L.src[k] ? L.dstride[k] : 16u, str[k] = L.dstride[k];
        if (kept && !idx && L.src[k])           /* (in order from a kept copy: vertex first drawn as 0) */
            addr[k] += (uint32_t)first * L.dstride[k];
    }
    r300_vbpntr(L.n, esz, str, addr, idx != NULL);
    if (idx) {                                  /* (rebased: the copy starts at vmin) */
        GLsizei at, n;
        /* More indices than a packet holds (GF5VP's grid, 43,740; GF2HL1's meshes, 30,000: sent inline, a vertex at a
         * time, on the X1650 until 2026-12-10): packets of whole triangles over the one set of vertices. */
        for (at = 0; at < count; at += n) {
            n = count - at > R300_INDX_PIECE ? R300_INDX_PIECE : count - at;
            for (i = 0; i < n; i++)
                ibuf[i] = idx[at + i] - vmin;
            if (r300_draw_indices(fd_prim(mode), ibuf, n, nv - 1u) != 0) {
                if (!at)
                    return 0;
                break;                          /* (can't be: n is within a packet; what was sent stays drawn) */
            }
        }
    } else
        r300_draw_vbuf(fd_prim(mode), (uint32_t)count);
    if (!radeon_cp_varea && bytes)              /* (the streaming area's quarters: fenced after their draws) */
        fd_fence(chip, bytes);
    if (!fd_draws++)
        DGL_WARN("DGL-R300 the engine's vertices from memory (%s)", radeon_cp_varea ? "system memory" : "video memory");
    fd_streamed += !kept;
    return 1;
}

static int tnl_draw(GLenum mode, GLsizei count, const GLint *idx, GLint first)
{
    const dgl_ffv_entry *e;
    tnl_vpc *c = NULL;
    int lo, hi, i, ci, sig, t, k, nf, nb, out_map[PIR_VO_COUNT], v3[3], r, one;
    uint32_t cull;
    float cur[7];
    unsigned long tris = 0;
    if (!tnl_enabled() || !dgl_ctx.active || !rg_radeon.active || prog_mode)
        return 0;                               /* (D7-D9: a program's draws are the program path's) */
    if (count < 3 || mode < GL_TRIANGLES || mode > GL_POLYGON) {
        tnl_no[0]++;
        return 0;
    }
    if (radeon_cp_stuck || radeon_stalled)
        return 0;                               /* (rb_begin's stop says it) */
    if (dgl_gl.polygon_mode != GL_FILL || (dgl_gl.offset_fill && !hw_offset_ok()) || dgl_gl.shade_model == GL_FLAT ||
        (dgl_gl.lighting && dgl_gl.light_two_side) || dgl_gl.texture_cube[0] || dgl_gl.texture_cube[1] ||
        dgl_gl.texture_rect[0] || dgl_gl.texture_rect[1]) {    /* (D10b: those by progdraw.c's route) */
        tnl_no[1]++;
        return 0;
    }
    if (!dgl_tnl_nf_state())
        return 0;                               /* (the matrix or a clip plane not finite: the CPU's path drops it) */
    validate();
    if (!(e = dgl_ffv_current(&lo, &hi))) {
        tnl_no[2]++;
        return 0;
    }
    if (e->key.clip || (!dgl_gl.proj_ok && ((e->key.texgen_on[0] & 8u) || (e->key.texgen_on[1] & 8u) ||
                                            (e->key.tex_matrix[0] && tex_projective(0)) ||
                                            (e->key.tex_matrix[1] && tex_projective(1))))) {
        /* (D10: with proj_ok the program's lookups divide by q, TXP, for the projective units) */
        tnl_no[3]++;
        return 0;
    }
    sig = nunits | (nunits > 0 ? unit_src[0] << 2 : 0) | (nunits > 1 ? unit_src[1] << 3 : 0) | (fogging ? 16 : 0);
    c = tcl_cur >= 0 ? &vpc[tcl_cur] : vpc;  /* (the program on first: most draws', before the 16 are looked through;
                                                 * an empty entry's serial 0 never matches) */
    if (c->serial != e->serial || c->sig != sig)
        for (c = NULL, i = 0; i < TNL_VPC; i++)
            if (vpc[i].serial == e->serial && vpc[i].sig == sig) {
                c = &vpc[i];
                break;
            }
    if (!c) {
        const int fam = (radeon.flags & RADEON_R500) ? R500VS_FAMILY_R5XX : R500VS_FAMILY_R3XX;
        const int room = (radeon.flags & RADEON_R500) ? R500VS_MAX_INST : R300VS_MAX_INST;
        int imap[PIR_VI_COUNT], ni = 0;
        vp_remap(tnl_prog, &e->prog);
        for (i = 0; i < PIR_VI_COUNT; i++)
            imap[i] = -1;
        /* (the streams in this order, as tnl_pack packs them) */
        if (tnl_prog->inputs & (1u << PIR_VI_POS)) imap[PIR_VI_POS] = ni++;
        if (tnl_prog->inputs & (1u << PIR_VI_NORMAL)) imap[PIR_VI_NORMAL] = ni++;
        if (tnl_prog->inputs & (1u << PIR_VI_COL0)) imap[PIR_VI_COL0] = ni++;
        if (tnl_prog->inputs & (1u << PIR_VI_TEX0)) imap[PIR_VI_TEX0] = ni++;
        if (tnl_prog->inputs & (1u << (PIR_VI_TEX0 + 1))) imap[PIR_VI_TEX0 + 1] = ni++;
        for (i = 0; i < PIR_VO_COUNT; i++)
            out_map[i] = -1;
        out_map[PIR_VO_HPOS] = 0, out_map[PIR_VO_COL0] = 1;
        for (k = 0; k < nunits + fogging; k++)
            out_map[PIR_VO_TEX0 + k] = 2 + k;
        if (r500_vs_compile_family(tnl_prog, imap, out_map, 0, fam, tnl_vs) != 0 || ni == 0) {
            tnl_no[4]++;
            if (tnl_trace)
                DGL_WARN("DGL-TNL a program the card doesn't take: %s", tnl_vs->error ? tnl_vs->error : "no inputs");
            return 0;
        }
        if (vp_slot_next + tnl_vs->n > room) {
            if (16 + tnl_vs->n > room) {
                tnl_no[4]++;
                return 0;
            }
            for (i = 0; i < TNL_VPC; i++)
                vpc[i].serial = 0;              /* (the slots used again: the loads follow the draws in the ring) */
            vp_slot_next = 16;
            tcl_cur = tconst_of = -1;
        }
        c = &vpc[vpc_next];
        if (tcl_cur == vpc_next)
            tcl_cur = -1;
        if (tconst_of == vpc_next)
            tconst_of = -1;
        vpc_next = (vpc_next + 1) % TNL_VPC;
        c->serial = e->serial, c->sig = sig, c->slot = vp_slot_next, c->n = tnl_vs->n, c->kconst = tnl_vs->kconst;
        c->kbase = 0;
        c->nconst = e->table.n, c->ni = ni;
        for (i = 0; i < PIR_VI_COUNT; i++)
            c->imap[i] = (int8_t)imap[i];
        if (!tnl_now)
            flush();                            /* (the CPU path's triangles first) */
        r300_tcl_load(c->slot, tnl_vs->w, tnl_vs->n);
        vp_slot_next += tnl_vs->n;
        tnl_vs_made++;
        if (tnl_trace)
            DGL_WARN("DGL-TNL program %u sets %02x at slot %d: %d instructions, %d temps, %d constants, %d streams",
                     e->serial, sig, c->slot, c->n, tnl_vs->temps, c->nconst, ni);
    }
    ci = (int)(c - vpc);
    if (!tnl_now) {
        flush();
        tnl_now = 1;
    }
    engine_offset(1);                           /* (the polygon offset by the chip: the CPU path's is per window vertex) */
    /* culling: GL's front face as the setup unit sees it after the viewport: turned when the viewport's y scale is
     * positive (the X1650 Pro, t05 2026-12-07: with the turn for a negative scale, as Mesa's st has for a y-0-top
     * framebuffer, every front face was culled instead of the back); DGL_R300_FACE=1 turns it the other way */
    {
        static int flip = -1;
        int ccw = dgl_gl.front_face == GL_CCW;
        if (flip < 0) {
            const char *f = getenv("DGL_R300_FACE");
            flip = f && *f == '1';
        }
        if (vy_s >= 0)
            ccw = !ccw;
        if (flip)
            ccw = !ccw;
        cull = ccw ? R300_FRONT_FACE_CCW : R300_FRONT_FACE_CW;
        if (dgl_gl.cull_face)
            cull |= dgl_gl.cull_mode == GL_FRONT ? R300_CULL_FRONT : dgl_gl.cull_mode == GL_BACK ? R300_CULL_BACK
                    : R300_CULL_FRONT | R300_CULL_BACK;
    }
    cur[0] = vx_s, cur[1] = vy_s, cur[2] = vz_s, cur[3] = vx_o, cur[4] = vy_o, cur[5] = vz_o, cur[6] = (float)cull;
    if (tcl_cur != ci || tcl_valid_n != valid_n || memcmp(cur, tcl_last, sizeof cur)) {
        const float sc[3] = { vx_s, vy_s, vz_s }, of[3] = { vx_o, vy_o, vz_o };
        r300_tcl_on(c->slot, c->n, c->nconst + (c->kconst >= 0), c->ni, 1 + nunits + fogging, sc, of, cull);
        fd_fmt_ok = 0;                          /* (its streams are four floats each: the inline vertices') */
        tcl_cur = ci, tcl_valid_n = valid_n;
        memcpy(tcl_last, cur, sizeof cur);
    }
    if (tconst_of != ci) {
        r300_tcl_const(0, (const float (*)[4])e->table.v, e->table.n);
        if (c->kconst >= 0) {                   /* (r500vs's own: (1 / 2pi, 0.5, 2pi, -pi), SIN and COS) */
            static const float kc[1][4] = { { 0.159154943f, 0.5f, 6.28318531f, -3.14159265f } };
            r300_tcl_const(c->kconst, kc, 1);
        }
        tconst_of = ci;
    } else if (lo <= hi)
        r300_tcl_const(lo, (const float (*)[4])(e->table.v + lo), hi - lo + 1);
    PROF_SWITCH(PROF_D_XFORM);
    tris = mode == GL_TRIANGLES ? (unsigned long)count / 3u : mode == GL_QUADS ? (unsigned long)count / 4u * 2u :
           mode == GL_QUAD_STRIP ? (unsigned long)(count - 2) / 2u * 2u : (unsigned long)count - 2u;
    if ((r = fd_draw(mode, count, idx, first, c)) > 0) {   /* (D6: from memory) */
        PROF_SWITCH(PROF_D_SETUP);
        goto drawn;
    }
    nf = 4 * c->ni;
    /* (inline: one packet's positions tested as packed, several packets' looked at first: a draw begun can't be taken
     * back) */
    one = tris < (unsigned long)(TNL_STAGE / (3 * nf));      /* ((3 tris + 3) nf <= TNL_STAGE: never sent in the loop) */
    if (r < 0 || (!one && !dgl_tnl_nf_pos(count, idx, first))) {
        cpu_mode();                             /* (a position not finite: the CPU's path drops its primitives) */
        return 0;
    }
    tnl_inline_n++;
    tris = 0;
    if (fd_fmt_ok) {                            /* (inline: four floats a stream again) */
        uint32_t ty[FD_N], sw[FD_N];
        for (k = 0; k < c->ni && k < FD_N; k++)
            ty[k] = R300_DATA_TYPE_FLOAT_4, sw[k] = SWZ(SX, SY, SZ, SW);
        r300_tcl_streams(c->ni, ty, sw);
        fd_fmt_ok = 0;
    }
    pack_nf = 0;
    for (nb = 0, t = 0; tri_of(mode, count, t, v3); t++, tris++) {
        for (k = 0; k < 3; k++) {
            const int vi = idx ? idx[v3[k]] : first + v3[k];
            tnl_pack(tnl_buf + (nb + k) * nf, vi, c);
        }
        nb += 3;
        if ((nb + 3) * nf > TNL_STAGE) {
            PROF_SWITCH(PROF_D_SETUP);
            r300_draw(tnl_buf, nb);
            PROF_SWITCH(PROF_D_XFORM);
            nb = 0;
        }
    }
    PROF_SWITCH(PROF_D_SETUP);
    if (nb) {
        if (one && (pack_nf >> 31) && !dgl_tnl_nf_pos(count, idx, first)) {
            cpu_mode();                         /* (nothing of the draw sent) */
            return 0;
        }
        r300_draw(tnl_buf, nb);
    }
drawn:
    dgl_prims.tris_in += tris;
    if (!tnl_draws_n++)
        DGL_WARN("DGL-R300 the card's own transform draws");
    tnl_tris_n += tris;
    return 1;
}

static int tnl_prog_draw(GLenum mode, GLsizei count, const GLint *idx, GLint first);     /* (D7-D9, below) */
/* D10b's route (a cube map or rectangle on the fixed function's units, dgl_prog_route) to the card's transform by the
 * program path: the fixed function's vertex program (progff.c) and fragment program (progfff.c) on the card, where
 * progdraw.c's route ran the vertex program on the CPU, vertex by vertex (Harbour's reflections on the X1650: 73% of
 * its frame, about 9,000 cycles a triangle, 2026-12-10). Refused there, the CPU's route as before. DGL_TNL_ROUTE=0:
 * the CPU's route always. */
static int route_tnl = -1;
static int rb_tnl(GLenum mode, GLsizei count, const GLint *idx, GLint first)
{
    int o = PROF_SWITCH(PROF_D_VALID), r;
    if (prog_mode)
        r = tnl_prog_draw(mode, count, idx, first);
    else if (dgl_prog_route && mode >= GL_TRIANGLES) {
        if (route_tnl < 0) {
            const char *e = getenv("DGL_TNL_ROUTE");
            route_tnl = !(e && *e == '0') && progs_ok();
        }
        r = route_tnl ? tnl_prog_draw(mode, count, idx, first) : 0;
    } else
        r = tnl_draw(mode, count, idx, first);
    PROF_BACK(o);
    return r;
}

/* ---- D7-D9: programs on the R300 and R400 families (gl/docs/dx9.md) ------------------------------------------------
 *
 * progdraw.c's wide vertices (a vertex program run by the CPU, or the fixed function's) to the window as the CPU path's
 * go, each input the fragment program reads a four-float vector the rasteriser puts in a temp of its own (r300fp.c's
 * in_temp, r300_layout_vec); the fragment program the ARB one, else the fixed function's (progfff.c), compiled by
 * r300fp.c: past the R300's 64 ALU and 32 texture instructions, four indirections, 32 temps and constants or eight
 * inputs its draws are skipped (said once). Image unit u is the chip's unit u. */
typedef struct {
    const void *src;
    unsigned serial;
    int ok;
    unsigned su;                                /* (its SHADOW lookups' units, and their compares as compiled) */
    uint8_t cmp[16];
    r300_fp f;
} pfp_t;
#define PFP_N 6
static pfp_t *pfp;                              /* (the compiled programs: made at the first program draw) */
static int pfp_next;
static float (*p_kv)[4];                        /* the constants sent with p_loaded (p_kn of them; -1 none yet) */
static int p_kn = -1;
static int p_src[8], p_nvec;                    /* each vector's input (PIR_FI_*), how many */
static unsigned long pdraws, pskipped;

/* A program's lookups the chip draws: 1D and 2D textures, D10b cube maps and rectangles, their SHADOW forms (no 3D) */
D79 static int targets_ok(const pir_prog *p)
{
    int i;
    for (i = 0; i < p->n; i++)
        if ((p->ins[i].op == PIR_TEX || p->ins[i].op == PIR_TXB || p->ins[i].op == PIR_TXP) &&
            (p->ins[i].target == PIR_TEX_3D || p->ins[i].target > PIR_TEX_SHADOWRECT))
            return 0;
    return 1;
}

/* (D10b) the target a program's lookups on unit u take (2D where none: one per unit, the parser's rule) */
D79 static int prog_target(const pir_prog *p, unsigned u)
{
    int i;
    for (i = 0; i < p->n; i++)
        if ((p->ins[i].op == PIR_TEX || p->ins[i].op == PIR_TXP || p->ins[i].op == PIR_TXB) && p->ins[i].unit == u)
            return p->ins[i].target;
    return PIR_TEX_2D;
}

/* (GL_ARB_fragment_program_shadow) The units a program's SHADOW lookups read; the compare each unit's texture asks of
 * them (r300fp.c compiles it in: R300FP_CMP, 0 none) */
D79 static unsigned shadow_units(const pir_prog *p)
{
    unsigned m = 0;
    int i;
    for (i = 0; i < p->n; i++)
        if ((p->ins[i].op == PIR_TEX || p->ins[i].op == PIR_TXP || p->ins[i].op == PIR_TXB) &&
            p->ins[i].target >= PIR_TEX_SHADOW1D)
            m |= 1u << (p->ins[i].unit & 15u);
    return m;
}

D79 static void shadow_key(const pir_prog *p, unsigned units, uint8_t *key)
{
    unsigned u;
    memset(key, 0, 16);
    for (u = 0; u < 16; u++)
        if (units >> u & 1u) {
            const dgl_texture *t = dgl_unit_target_texture((int)u, prog_target(p, u));
            if (t && t->level[0].ifc == DGL_IF_DEPTH && t->compare_mode == GL_COMPARE_R_TO_TEXTURE_ARB)
                key[u] = (uint8_t)R300FP_CMP(t->compare_func - GL_NEVER, t->depth_mode == GL_INTENSITY ? 1
                                             : t->depth_mode == GL_ALPHA ? 2 : 0);
        }
}

D79 static pfp_t *pfp_get(const pir_prog **prog, const float (**k)[4])
{
    int lo, hi, i;
    const void *src;
    unsigned serial;
    uint8_t key[16];
    const dgl_program *fp = dgl_prog_current(PIR_FRAGMENT, &lo, &hi);
    if (!pfp) {
        pfp = (pfp_t *)calloc(PFP_N, sizeof *pfp);
        p_kv = (float (*)[4])malloc(R300FP_CONSTS * sizeof *p_kv);
        if (!pfp || !p_kv) {
            free(pfp), free(p_kv);
            pfp = NULL, p_kv = NULL;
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
        if (pfp[i].src == src && pfp[i].serial == serial) {
            if (!pfp[i].su)
                return pfp[i].ok ? &pfp[i] : NULL;
            shadow_key(*prog, pfp[i].su, key);  /* (a unit's compare changed since: compiled again in its place) */
            if (!memcmp(key, pfp[i].cmp, sizeof key))
                return pfp[i].ok ? &pfp[i] : NULL;
            break;
        }
    if (i == PFP_N) {
        i = pfp_next;
        pfp_next = (pfp_next + 1) % PFP_N;
    }
    if (p_loaded == &pfp[i])
        p_loaded = NULL;
    pfp[i].src = src, pfp[i].serial = serial;
    pfp[i].su = shadow_units(*prog);
    shadow_key(*prog, pfp[i].su, pfp[i].cmp);
    pfp[i].ok = r300_fp_compile_cmp(*prog, pfp[i].cmp, &pfp[i].f) == 0 && targets_ok(*prog);
    if (!pfp[i].ok && !warned[7]) {
        warned[7] = 1;
        DGL_WARN("DGL-WARN r300: a fragment program the chip can't run (%s): its draws skipped",
                 pfp[i].f.error ? pfp[i].f.error : "a cube map, 3D or rectangle lookup");
    }
    return pfp[i].ok ? &pfp[i] : NULL;
}

/* A program draw's fragment side: validate's state (the target, the tests, the blend), then the units the program
 * reads, its words and constants where they changed; the compiled program (NULL: it can't be drawn) */
static const r300_fp *pr_fp;                    /* (the one pstate_frag sent) */
D79 static const r300_fp *pstate_frag(void)
{
    const pir_prog *prog;
    const float (*k)[4];
    pfp_t *e;
    float kv[R300FP_CONSTS][4];
    uint32_t tx = 0;
    int u;
    prog_mode = 1;
    validate();
    flush();
    if (!(e = pfp_get(&prog, &k))) {
        pskipped++;
        return NULL;
    }
    for (u = 0; u < 16; u++)                    /* (GL's image unit u on the chip's u) */
        if (e->f.tex_units >> u & 1u) {
            dgl_texture *t = dgl_unit_target_texture(u, prog_target(prog, (unsigned)u));   /* (D10b: by the target) */
            if (t && unit_tex(u, u, t))
                tx |= 1u << u;
        }
    if (tx != p_tx) {
        r300_tx_enable(tx);
        p_tx = tx;
    }
    if (p_loaded != e) {
        r300_fprog_load(&e->f);
        p_loaded = e;
        p_kn = -1;
    }
    r300_fp_consts(&e->f, k, kv);
    for (u = 0; u < e->f.nconst; u++)           /* (D10b: rectangles' 1/w, 1/h, the compiler's R300FP_KRECT slots) */
        if (e->f.kidx[u] <= R300FP_KRECT(0)) {
            const dgl_texture *t = dgl_unit_target_texture(R300FP_KRECT(0) - e->f.kidx[u], PIR_TEX_RECT);
            kv[u][0] = t && t->level[0].w ? 1.0f / (float)t->level[0].w : 1.0f;
            kv[u][1] = t && t->level[0].h ? 1.0f / (float)t->level[0].h : 1.0f;
            kv[u][2] = kv[u][3] = 1.0f;
        }
    if (p_kn != e->f.nconst || memcmp(kv, p_kv, (size_t)e->f.nconst * sizeof kv[0])) {
        r300_fprog_consts((const float (*)[4])kv, e->f.nconst);
        memcpy(p_kv, kv, (size_t)e->f.nconst * sizeof kv[0]);
        p_kn = e->f.nconst;
    }
    pr_fp = &e->f;
    return pr_fp;
}

/* The CPU path's program draw: the fragment side, then the layout for its inputs */
D79 static int pstate(void)
{
    const r300_fp *f;
    int i;
    if (pready)
        return 1;
    if (tnl_now)
        tnl_leave();
    if (!(f = pstate_frag()))
        return 0;
    p_nvec = f->nin;
    for (i = 0; i < PIR_FI_COUNT; i++)
        if (f->in_temp[i] >= 0)
            p_src[(int)f->in_temp[i]] = i;
    if (p_lay != p_nvec) {
        r300_layout_vec(p_nvec);
        p_lay = p_nvec;
    }
    vfloats = 4 + 4 * p_nvec;
    pdraws++;
    pready = 1;
    return 1;
}

/* (D7) A program draw through the card's own transform: the ARB vertex program (or the fixed function's under an ARB
 * fragment program) compiled by r500vs.c for the family, each attribute it reads a stream of four floats (the
 * draw's vertices from dgl_prog_fetch, inline), its outputs on the routes the fragment program reads them from
 * (position, then the fragment program's inputs in its temps' order), culled by the setup unit as the fixed
 * function's engine draws. The CPU's path (progdraw.c) for what this doesn't take: lines and points,
 * polygon modes and offset, flat shading, two-sided colours, user clip planes, more than nine attributes, programs
 * the family doesn't run (SIN and COS on the R300 and R400 families, past 256 instructions). */
static unsigned long tnl_prog_draws;
/* Why a program route's draw went to the CPU's path (DGL_STATS's DGL-R300 line): 0 the engine off, inactive or
 * stuck; 1 the primitive or the polygon state; 2 a matrix or clip plane not finite; 3 two-sided colours or clip
 * planes; 4 no fixed-function program for it; 5 its compile refused; 6 no room in the program store; 7 a position
 * not finite. */
static unsigned long tnlp_no[8];
D79 static int tnl_prog_draw(GLenum mode, GLsizei count, const GLint *idx, GLint first)
{
    const dgl_program *vp;
    const pir_prog *src;
    const r300_fp *f;
    const float (*tab)[4];
    int ntab, lo = 0, hi = -1, i, ci, k, nf, nb, t, v3[3], out_map[PIR_VO_COUNT], kb;
    unsigned serial;
    int sig;
    uint32_t cull;
    float cur[7];
    tnl_vpc *c = NULL;
    unsigned long tris = 0;
    if (!tnl_enabled() || !dgl_ctx.active || !rg_radeon.active || radeon_cp_stuck || radeon_stalled) {
        tnlp_no[0]++;
        return 0;
    }
    if (count < 3 || mode < GL_TRIANGLES || mode > GL_POLYGON || dgl_gl.polygon_mode != GL_FILL ||
        (dgl_gl.offset_fill && !hw_offset_ok()) || dgl_gl.shade_model == GL_FLAT) {   /* (immediate mode too: as the fixed function's
                                                                  * engine, so ARB_position_invariant's passes agree) */
        tnl_no[1]++;
        tnlp_no[1]++;
        return 0;
    }
    if (!dgl_tnl_nf_state()) {
        tnlp_no[2]++;
        return 0;                               /* (progdraw.c's path drops such a program's primitives) */
    }
    if ((vp = dgl_prog_current(PIR_VERTEX, &lo, &hi)) != NULL) {
        if (dgl_gl.vp_two_side || dgl_gl.clip_enabled) {
            tnlp_no[3]++;
            return 0;                           /* (two-sided colours, user clip planes: the CPU's) */
        }
        src = &vp->ap->prog, tab = (const float (*)[4])vp->ap->tab.v, ntab = vp->ap->tab.n;
        serial = vp->serial, sig = 0x1000;
    } else {
        const dgl_ffv_entry *e = dgl_ffv_current(&lo, &hi);
        if (!e || e->key.clip || (dgl_gl.lighting && dgl_gl.light_two_side)) {
            tnlp_no[!e ? 4 : 3]++;
            return 0;
        }
        src = &e->prog, tab = (const float (*)[4])e->table.v, ntab = e->table.n;
        serial = e->serial, sig = 0x2000;
    }
    if (!(f = pstate_frag()))                   /* (the fragment program, its units, the state) */
        return 1;                               /* (skipped: said once) */
    sig |= (int)(f->in_temp[PIR_FI_COL0] >= 0) | (int)(f->in_temp[PIR_FI_COL1] >= 0) << 1 |
           (int)(f->in_temp[PIR_FI_FOGC] >= 0) << 2;
    for (k = 0; k < 8; k++)
        sig |= (int)(f->in_temp[PIR_FI_TEX0 + k] >= 0) << (3 + k);
    for (i = -1; i < TNL_VPC; i++) {           /* (the program on first: most draws'; then the 16. An empty entry's
                                                 * serial 0 never matches) */
        ci = i < 0 ? tcl_cur : i;
        if (ci >= 0 && vpc[ci].serial == serial && vpc[ci].sig == sig) {
            c = &vpc[ci];
            break;
        }
    }
    if (!c) {
        const int fam = (radeon.flags & RADEON_R500) ? R500VS_FAMILY_R5XX : R500VS_FAMILY_R3XX;
        const int room = (radeon.flags & RADEON_R500) ? R500VS_MAX_INST : R300VS_MAX_INST;
        int imap[PIR_VI_COUNT], ni = 0;
        static const int fo[3][2] = { { PIR_FI_COL0, PIR_VO_COL0 }, { PIR_FI_COL1, PIR_VO_COL1 },
                                      { PIR_FI_FOGC, PIR_VO_FOGC } };
        for (i = 0; i < PIR_VI_COUNT; i++)
            imap[i] = src->inputs >> i & 1u ? ni++ : -1;
        for (i = 0; i < PIR_VO_COUNT; i++)
            out_map[i] = -1;
        out_map[PIR_VO_HPOS] = 0;
        for (i = 0; i < 3; i++)
            if (f->in_temp[fo[i][0]] >= 0)
                out_map[fo[i][1]] = 1 + f->in_temp[fo[i][0]];
        for (k = 0; k < 8; k++)
            if (f->in_temp[PIR_FI_TEX0 + k] >= 0)
                out_map[PIR_VO_TEX0 + k] = 1 + f->in_temp[PIR_FI_TEX0 + k];
        kb = rel_shift(src);
        if (ni == 0 || ni > 9 || kb + ntab + 1 > 256 || r500_vs_compile_family(src, imap, out_map, kb, fam, tnl_vs) != 0) {
            tnl_no[4]++;
            tnlp_no[5]++;
            if (!warned[9]) {
                warned[9] = 1;
                DGL_WARN("DGL-WARN r300: a vertex program the card's transform doesn't take (%s): the CPU's",
                         ni > 9 ? "more than nine attributes" : tnl_vs->error ? tnl_vs->error : "no attributes");
            }
            return 0;
        }
        if (vp_slot_next + tnl_vs->n > room) {
            if (16 + tnl_vs->n > room) {
                tnl_no[4]++;
                tnlp_no[6]++;
                return 0;
            }
            for (i = 0; i < TNL_VPC; i++)
                vpc[i].serial = 0;
            vp_slot_next = 16;
            tcl_cur = tconst_of = -1;
        }
        c = &vpc[vpc_next];
        if (tcl_cur == vpc_next)
            tcl_cur = -1;
        if (tconst_of == vpc_next)
            tconst_of = -1;
        vpc_next = (vpc_next + 1) % TNL_VPC;
        c->serial = serial, c->sig = sig, c->slot = vp_slot_next, c->n = tnl_vs->n, c->kconst = tnl_vs->kconst;
        c->nconst = ntab, c->ni = ni, c->kbase = kb;
        for (i = 0; i < PIR_VI_COUNT; i++)
            c->imap[i] = (int8_t)imap[i];
        r300_tcl_load(c->slot, tnl_vs->w, tnl_vs->n);
        vp_slot_next += tnl_vs->n;
        tnl_vs_made++;
    }
    ci = (int)(c - vpc);
    if (!tnl_now) {
        flush();
        tnl_now = 1;
    }
    engine_offset(1);                           /* (the polygon offset by the chip: the CPU path's is per window vertex) */
    {                                           /* (the fixed function's engine draws' culling and face) */
        static int flip = -1;
        int ccw = dgl_gl.front_face == GL_CCW;
        if (flip < 0) {
            const char *e = getenv("DGL_R300_FACE");
            flip = e && *e == '1';
        }
        if (vy_s >= 0)
            ccw = !ccw;
        if (flip)
            ccw = !ccw;
        cull = ccw ? R300_FRONT_FACE_CCW : R300_FRONT_FACE_CW;
        if (dgl_gl.cull_face)
            cull |= dgl_gl.cull_mode == GL_FRONT ? R300_CULL_FRONT : dgl_gl.cull_mode == GL_BACK ? R300_CULL_BACK
                    : R300_CULL_FRONT | R300_CULL_BACK;
    }
    cur[0] = vx_s, cur[1] = vy_s, cur[2] = vz_s, cur[3] = vx_o, cur[4] = vy_o, cur[5] = vz_o, cur[6] = (float)cull;
    if (tcl_cur != ci || tcl_valid_n != valid_n || p_lay != -2 || memcmp(cur, tcl_last, sizeof cur)) {
        const float sc[3] = { vx_s, vy_s, vz_s }, of[3] = { vx_o, vy_o, vz_o };
        r300_tcl_on(c->slot, c->n, c->kbase + c->nconst + (c->kconst >= 0), c->ni, f->nin, sc, of, cull);
        fd_fmt_ok = 0;                          /* (its streams four floats each) */
        tcl_cur = ci, tcl_valid_n = valid_n;
        memcpy(tcl_last, cur, sizeof cur);
        p_lay = -2;                             /* (the routes are this program's: the CPU path's layout again later) */
    }
    if (tconst_of != ci) {
        r300_tcl_const(c->kbase, tab, ntab);
        if (c->kconst >= 0) {                   /* (r500vs's own: (1 / 2pi, 0.5, 2pi, -pi)) */
            static const float kc[1][4] = { { 0.159154943f, 0.5f, 6.28318531f, -3.14159265f } };
            r300_tcl_const(c->kconst, kc, 1);
        }
        tconst_of = ci;
    } else if (lo <= hi)
        r300_tcl_const(c->kbase + lo, tab + lo, hi - lo + 1);
    fd_prog = 1;
    k = fd_draw(mode, count, idx, first, c);    /* (the fixed function's attributes only: from memory, kept copies;
                                                 * D10b: sets 0 and 1 with their q) */
    fd_prog = 0;
    if (k < 0 || (!k && !dgl_tnl_nf_pos(count, idx, first))) {
        tnlp_no[7]++;
        return 0;                               /* (a position not finite: progdraw.c's path drops its primitives;
                                                 * inline, dgl_prog_fetch's vertices, looked at first) */
    }
    if (k) {
        tris = mode == GL_TRIANGLES ? (unsigned long)count / 3u : mode == GL_QUADS ? (unsigned long)count / 4u * 2u :
               mode == GL_QUAD_STRIP ? (unsigned long)(count - 2) / 2u * 2u : (unsigned long)count - 2u;
        goto drawn;
    }
    if (fd_fmt_ok) {                            /* (inline: four floats a stream again) */
        uint32_t ty[9], sw[9];
        for (k = 0; k < c->ni && k < 9; k++)
            ty[k] = R300_DATA_TYPE_FLOAT_4, sw[k] = SWZ(SX, SY, SZ, SW);
        r300_tcl_streams(c->ni, ty, sw);
        fd_fmt_ok = 0;
    }
    nf = 4 * c->ni;
    tnlp_fetched++;
    {                                           /* (DGL_R300_PTRACE=1: the first program draws, their inputs) */
        static int tr = -1, n_tr;
        if (tr < 0) {
            const char *e = getenv("DGL_R300_PTRACE");
            tr = e && *e == '1';
        }
        if (tr && n_tr < 12) {
            float in[PIR_VI_COUNT][4];
            n_tr++;
            dgl_prog_fetch(idx ? idx[0] : first, in);
            DGL_WARN("DGL-R300-PTRACE mode %x count %d first %d idx %d imm %d ni %d nin %d slot %d n %d consts %d",
                     (unsigned)mode, (int)count, (int)first, idx != NULL, !dgl_draw_from_arrays(), c->ni, f->nin,
                     c->slot, c->n, c->nconst);
            for (i = 0; i < PIR_VI_COUNT; i++)
                if (c->imap[i] >= 0)
                    DGL_WARN("DGL-R300-PTRACE  input %d -> stream %d: %g %g %g %g", i, c->imap[i], in[i][0], in[i][1],
                             in[i][2], in[i][3]);
            for (i = 0; i < ntab && i < 12; i++)
                DGL_WARN("DGL-R300-PTRACE  const %d: %g %g %g %g", i, tab[i][0], tab[i][1], tab[i][2], tab[i][3]);
        }
    }
    for (nb = 0, t = 0; tri_of(mode, count, t, v3); t++, tris++) {
        for (k = 0; k < 3; k++) {
            float in[PIR_VI_COUNT][4];
            float *o = tnl_buf + (nb + k) * nf;
            dgl_prog_fetch(idx ? idx[v3[k]] : first + v3[k], in);
            for (i = 0; i < PIR_VI_COUNT; i++)
                if (c->imap[i] >= 0)
                    memcpy(o + 4 * c->imap[i], in[i], 4 * sizeof(float));
        }
        nb += 3;
        if ((nb + 3) * nf > TNL_STAGE) {
            r300_draw(tnl_buf, nb);
            nb = 0;
        }
    }
    if (nb)
        r300_draw(tnl_buf, nb);
drawn:
    dgl_prims.tris_in += tris;
    if (!tnl_prog_draws++)
        DGL_WARN("DGL-R300 the card's own transform draws programs' draws");
    tnl_tris_n += tris;
    return 1;
}

/* A wide vertex to the window: x, y, z, 1/w, then each input the program reads in its temp's order */
D79 static void pvert(const dgl_pvtx *p, const float *c0, const float *c1, float *v)
{
    const float iw = 1.0f / p->w;
    int k;
    v[0] = p->x * iw * vx_s + vx_o, v[1] = p->y * iw * vy_s + vy_o, v[2] = p->z * iw * vz_s + vz_o, v[3] = iw;
    for (k = 0; k < p_nvec; k++) {
        float *d = v + 4 + 4 * k;
        const int in = p_src[k];
        if (in == PIR_FI_COL0)
            memcpy(d, c0, 4 * sizeof(float));
        else if (in == PIR_FI_COL1)
            memcpy(d, c1, 4 * sizeof(float));
        else if (in == PIR_FI_FOGC)
            d[0] = p->fog, d[1] = 0.0f, d[2] = 0.0f, d[3] = 1.0f;
        else
            memcpy(d, p->tex[in - PIR_FI_TEX0], 4 * sizeof(float));
    }
}

D79 static void ptri_out(const float *a, const float *b, const float *c)
{
    const int most = (BATCH_VERTS * MAX_FLOATS / vfloats) / 3 * 3;
    if (nbatch + 3 > most)
        flush();
    put_vertex(a), put_vertex(b), put_vertex(c);
    tris++;
}

#define PV_FLOATS (4 + 4 * 8)
D79 static void rb_ptriangle(const dgl_pvtx *a, const dgl_pvtx *b, const dgl_pvtx *c, const dgl_pvtx *prov, int two_side)
{
    const dgl_pvtx *P[3];
    float v[3][PV_FLOATS];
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

/* A square of the point's size (two triangles); with sprites on, the sets GL_COORD_REPLACE_ARB names run 0..1 across
 * it from its top (GL's upper-left origin) */
D79 static void rb_ppoint(const dgl_pvtx *a)
{
    static const float cs[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    float v[4][PV_FLOATS], base[PV_FLOATS];
    const float h = (a->psize < 1.0f ? 1.0f : a->psize) * 0.5f;
    int k, j;
    if (!pstate())
        return;
    pvert(a, a->col[0], a->col[1], base);
    for (k = 0; k < 4; k++) {
        memcpy(v[k], base, sizeof base);
        v[k][0] = base[0] + (cs[k][0] ? h : -h), v[k][1] = base[1] + (cs[k][1] ? h : -h);
        for (j = 0; j < p_nvec; j++) {
            const int in = p_src[j], u = in - PIR_FI_TEX0;
            if (u >= 0 && u < 8 && dgl_gl.point_sprite && (dgl_gl.coord_replace >> u & 1u)) {
                float *d = v[k] + 4 + 4 * j;
                d[0] = cs[k][0], d[1] = rows_up ? 1.0f - cs[k][1] : cs[k][1], d[2] = 0.0f, d[3] = 1.0f;
            }
        }
    }
    ptri_out(v[0], v[1], v[2]);
    ptri_out(v[0], v[2], v[3]);
}

/* A line: a quad of its width across its major axis, as GL widens lines */
D79 static void rb_pline(const dgl_pvtx *a, const dgl_pvtx *b)
{
    float v[4][PV_FLOATS];
    const float h = (dgl_gl.line_width < 1.0f ? 1.0f : dgl_gl.line_width) * 0.5f;
    const dgl_pvtx *c = dgl_gl.shade_model == GL_FLAT ? b : a;
    int xmajor;
    if (!pstate())
        return;
    pvert(a, c->col[0], c->col[1], v[0]);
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

/* (D9) ATI_separate_stencil: the back faces' function and operations where they differ from the front's (the reference
 * and masks shared, as the extension has them); the faces the chip calls front as the engine path's culling found
 * them on the X1650 Pro (GL's, turned where the viewport's y scale is positive; DGL_R300_FACE=1 the other way) */
D79 static void stencil_back(void)
{
    static int flip = -1;
    int ccw;
    if (dgl_gl.stencil_bfunc == dgl_gl.stencil_func && dgl_gl.stencil_bfail == dgl_gl.stencil_fail &&
        dgl_gl.stencil_bzfail == dgl_gl.stencil_zfail && dgl_gl.stencil_bzpass == dgl_gl.stencil_zpass)
        return;                                 /* (r300_stencil set both faces alike) */
    if (flip < 0) {
        const char *f = getenv("DGL_R300_FACE");
        flip = f && *f == '1';
    }
    ccw = dgl_gl.front_face == GL_CCW;
    if (vy_s >= 0)
        ccw = !ccw;
    if (flip)
        ccw = !ccw;
    r300_front_face(!ccw);
    r300_stencil_back(1, zs_of(dgl_gl.stencil_bfunc), sop(dgl_gl.stencil_bfail), sop(dgl_gl.stencil_bzfail),
                      sop(dgl_gl.stencil_bzpass));
}

/* (D7/D8) What a program costs on the chip (GL_PROGRAM_NATIVE_*): r300fp.c's compile for a fragment program (over the
 * limits: its draws skipped); a vertex program the CPU runs (progdraw.c) */
D79 static void r3_prog_native(const pir_prog *p, dgl_prog_native *n)
{
    static r300_fp *f;                          /* (the compile's room: at the first query) */
    int i;
    memset(n, 0, sizeof *n);
    for (i = 0; i < 32; i++)
        n->attribs += (int)(p->inputs >> i & 1u);
    n->params = p->nconsts, n->addr = p->uses_addr, n->indirections = 1;
    if (p->kind != PIR_FRAGMENT) {
        n->under_limits = 1;
        n->instructions = n->alu = p->n, n->temps = p->ntemps;
        return;
    }
    if (!f && !(f = (r300_fp *)malloc(sizeof *f)))
        return;
    n->under_limits = r300_fp_compile(p, f) == 0 && targets_ok(p);
    n->alu = f->nalu, n->tex = f->ntex, n->instructions = f->nalu + f->ntex, n->temps = f->pixsize + 1;
    n->indirections = f->nodes, n->params = f->nconst;
}

/* ---- D9: occlusion queries: each slot's words in video memory (a pipe each), set to ~0 before the end's writes, the
 * pipes' counts summed once none is ~0 (r300_query_end, Mesa's r300_emit_query_end_frag_pipes) ------------------ */
#define QSLOTS 64
static uint32_t q_block, q_off;

D79 static int q_area(void)
{
    if (q_off)
        return 1;
    if (!q_block && dgl_vram_alloc(QSLOTS * 16u + 64u, &q_block) != 0) {
        q_block = 0;
        return 0;
    }
    q_off = (q_block + 63u) & ~63u;
    return 1;
}

/* (D10b) the RV530's queries: on unless DGL_R500_QUERY=0 (the other R500s: none) */
D79 static int r500_query_on(void)
{
    const char *e = getenv("DGL_R500_QUERY");
    return (radeon.flags & RADEON_RV530) && !(e && *e == '0');
}

D79 static void r3_query_begin(int slot)
{
    (void)slot;
    if (!q_area())
        return;
    flush();
    r300_query_begin();
    q_live = 1;
    if (!dgl_gl.depth_test)
        valid_ok = 0;                           /* (validate's depth state: the Z unit on while counting; with the
                                                 * test on the unit is on anyway, and a validate a query cost
                                                 * GF5OCC's 40%) */
}

D79 static void r3_query_end(int slot)
{
    const uint32_t o = q_off + (uint32_t)(slot % QSLOTS) * 16u;
    int p;
    if (!q_off)
        return;
    flush();
    q_live = 0;
    if (!dgl_gl.depth_test)
        valid_ok = 0;
    for (p = 0; p < 4; p++)
        *(volatile uint32_t *)(radeon.fb + o + 4u * (uint32_t)p) = ~0u;
    r300_query_end(o);
    radeon_cp_flush();                          /* (the ring's words to the chip: a poll sees them done) */
}

D79 static int r3_query_poll(int slot, uint32_t *samples, int wait)
{
    const uint32_t o = q_off + (uint32_t)(slot % QSLOTS) * 16u;
    const int pipes = r300_query_words();
    int p, tries;
    if (!q_off) {
        *samples = 0;
        return 1;
    }
    for (tries = 0;; tries++) {
        uint32_t sum = 0;
        int ready = 1;
        for (p = 0; p < pipes; p++) {
            const uint32_t v = *(volatile uint32_t *)(radeon.fb + o + 4u * (uint32_t)p);
            if (v == ~0u)
                ready = 0;
            else
                sum += v;
        }
        if (ready) {
            *samples = sum;
            return 1;
        }
        if (!wait)
            return 0;
        if (tries) {                            /* (the engine idle and still no count: none will come) */
            if (!warned[8])
                DGL_WARN("DGL-WARN r300: an occlusion query's count never came (words %08lx %08lx %08lx %08lx at "
                         "%08lx, %d pipes): 0 given", (unsigned long)((volatile uint32_t *)(radeon.fb + o))[0],
                         (unsigned long)((volatile uint32_t *)(radeon.fb + o))[1],
                         (unsigned long)((volatile uint32_t *)(radeon.fb + o))[2],
                         (unsigned long)((volatile uint32_t *)(radeon.fb + o))[3], (unsigned long)o, pipes);
            warned[8] = 1;
            *samples = 0;
            return 1;
        }
        flush();
        radeon_cp_flush();
        radeon_sync(1000000);
        r300_hdp_invalidate();                  /* (a read before the pipes wrote may still be held there) */
        radeon_sync(1000000);
    }
}

static void install(void)
{
    valid_ok = 0;
    tnl_now = 0, tcl_cur = tconst_of = -1, vp_slot_next = 16, vpc_next = 0;
    memset(vpc, 0, sizeof vpc);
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
    hw_off = 0;                                 /* (r300_3d_init: the chip's polygon offset off) */
    r300_perspective(1);
    dgl_sink.begin = rb_begin;
    dgl_sink.triangle = rb_triangle;
    dgl_sink.fast = rb_fast;
    dgl_sink.polygon = rb_polygon;
    dgl_sink.line = rb_line;
    dgl_sink.point = rb_point;
    dgl_sink.end = rb_end;
    dgl_sink.tnl = tnl_enabled() ? rb_tnl : NULL;      /* (D6) */
    dgl_sink.tnl_imm = tnl_enabled();
    dgl_prog_route_all = dgl_prog_route_tgt = 0;
    dgl_prog_route_update();
    if (progs_ok()) {                           /* (D7-D9: programs' wide vertices on the R300 and R400 families) */
        const char *f = getenv("DGL_R300_FFF");  /* (D8: the fixed function's triangles by progfff.c, as a check) */
        dgl_prog_route_all = f && f[0] == '1';
        dgl_prog_route_tgt = (radeon.flags & (RADEON_R420 | RADEON_R500 | RADEON_RV350)) != 0;  /* (D10b: cube maps,
                                                 * rectangles) */
        dgl_prog_route_update();
        dgl_sink.ptriangle = rb_ptriangle;
        dgl_sink.pline = rb_pline;
        dgl_sink.ppoint = rb_ppoint;
    }
    prog_mode = valid_prog = pready = 0;
    p_loaded = NULL, p_lay = -1, p_tx = ~0u, p_kn = -1;
    if (pfp)
        memset(pfp, 0, PFP_N * sizeof *pfp);
    pfp_next = 0;
}

/* The command processor turned off under the program (radeon_cp_lost: GLOS's settle or another program; the engine
 * idle, so not stuck: cp.c, docs/radeon.md "A ring turned off under DOS-GL"). What the lost ring held never reached
 * the chip: the ring stopped as at a close (no recovery, no card-dead marker), then everything sent again by register
 * writes for the rest of the run: every texture's copy made again at its next use (uploads went through the ring), the
 * 3D state from r300_3d_init on (install), the engine's own transform off (it needs the ring). Not restarted: whoever
 * turned it off wanted it off (a settle, AGP put back), and the register path asks nothing of the bus.
 * In a GLOS window (the windowed-GL plan's W2, RetroGPU's docs/glwin-w2.md) the engine is the program's for its claim,
 * and GLOS stops the ring only when it takes the engine for a session, a mode set or a machine, then gives it back:
 * the ring is made new. Either the window's lock found it so first (rg_radeon_win_device's resync: radeon_cp_renewed
 * with the flags, the new ring running) or cp.c's waits did (the program touched the card before its next look:
 * rg_radeon_glwin_renew makes it new here). The state and textures go again as above, through the new ring, the
 * engine's transform kept. GLOS's take copies none of the window's blocks (W2, agreed with GLOS 2026-12-19): their
 * contents are undefined from it, so what the card alone held, the levels a framebuffer object drew (`drawn`) and its
 * renderbuffers', is given up, not read back: GL's own copy stands, said once a run. */
static DGL_COLD void cp_lost_resync(void)
{
    static int lost_said MGA_COLD_BSS;
    int i, n = dgl_texture_count(), dropped = 0, renewed = radeon_cp_renewed, lost = 0;
    dgl_texture *t;
    if (renewed) {                              /* (made new by the window's resync: kept) */
        radeon_cp_renewed = 0;
        radeon_cp_lost = radeon_cp_stuck = radeon_stalled = 0;
    } else {
        radeon_cp_lost_stop();                  /* (radeon_cp_lost, _stuck and radeon_stalled cleared) */
        renewed = rg_lock.on && rg_radeon_glwin_renew() == 0;      /* (a GLOS window's: a new ring) */
    }
    if (!renewed)
        tnl_on = 0;
    if (rg_lock.on && rg_radeon_glwin_blocks_lost()) {         /* (a GLOS window's take: none of it read back) */
        for (i = 0; i < n; i++)
            if ((t = dgl_texture_nth(i)) && t->be && ((xtex *)t->be)->drawn) {
                ((xtex *)t->be)->drawn = 0;
                memset(((xtex *)t->be)->drawnl, 0, sizeof ((xtex *)t->be)->drawnl);
                lost++;
            }
        for (i = 0; i < RBS; i++)
            if (rbs[i].mem && rbs[i].drawn) {
                rbs[i].drawn = 0;
                lost++;
            }
        if (lost && !lost_said)
            DGL_WARN(MGA_COLD_STR("DGL-WARN r300: render-to-texture results lost at a GLOS session switch (%d "
                                  "surfaces: GL's own copies used)"), lost);
        lost_said |= lost != 0;
    }
    nbatch = 0;
    for (i = 0; i < n; i++)
        if ((t = dgl_texture_nth(i)) && t->be) {
            tex_drop(t);
            dropped++;
        }
    install();
    if (renewed)
        DGL_WARN(MGA_COLD_STR("DGL-WARN r300: the ring made new in a GLOS window (the GPU lock came back): the state "
                              "and %d textures sent again"), dropped);
    else
        DGL_WARN("DGL-WARN r300: the ring lost (turned off under DOS-GL, the engine idle): register writes for the "
                 "rest of the run, the state and %d textures sent again", dropped);
}

/* (D10b) A framebuffer object's surface filled in the clip c: by the 2D engine where its pitch is a whole number of
 * 64-byte units (the engine's), else (a small level's 32-byte rows) by the CPU, the engine idle first */
static void fbo_fill(uint32_t off, int pitch, int bytes, const int c[4], uint32_t v, uint32_t wm)
{
    int x, y;
    if (!(pitch & 63)) {
        radeon_set_target(off, pitch, bytes * 8);
        radeon_set_clip(c[0], c[1], c[2], c[3]);
        radeon_fill_masked(c[0], c[1], c[2] - c[0], c[3] - c[1], v, wm);
        return;
    }
    flush();
    radeon_sync(1000000);
    for (y = c[1]; y < c[3]; y++)
        for (x = c[0]; x < c[2]; x++) {
            volatile uint8_t *q = radeon.fb + off + (uint32_t)y * (uint32_t)pitch;
            if (bytes == 2)
                ((volatile uint16_t *)q)[x] = (uint16_t)((((volatile uint16_t *)q)[x] & ~wm) | (v & wm));
            else
                ((volatile uint32_t *)q)[x] = (((volatile uint32_t *)q)[x] & ~wm) | (v & wm);
        }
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
    tnl_leave();                                /* (D6: the CPU path's state first: leaving it later, at the quad,
                                                 * validated over r300_resolve_begin's destination: t47) */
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
    tnl_leave();                                /* (D6: as resolve's) */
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
    target_vars(dgl_fbo_now());                         /* (D10: the target's surfaces, tg_*) */
    scissor(0, c);
    if (rows_up) {                                      /* (D10: a framebuffer object's surfaces, by the 2D engine) */
        if ((mask & GL_COLOR_BUFFER_BIT) && tg_cbytes) {
            const GLfloat *k = dgl_gl.clear_color;
            const GLboolean *m = dgl_gl.color_mask;
            uint32_t v, wm;
            if (tg_cbytes == 4) {
                v = ub(k[3]) << 24 | ub(k[0]) << 16 | ub(k[1]) << 8 | ub(k[2]);
                wm = (m[3] ? 0xFF000000u : 0) | (m[0] ? 0xFF0000u : 0) | (m[1] ? 0xFF00u : 0) | (m[2] ? 0xFFu : 0);
            } else {
                v = (ub(k[0]) >> 3) << 11 | (ub(k[1]) >> 2) << 5 | (ub(k[2]) >> 3);
                wm = (m[0] ? 0xF800u : 0) | (m[1] ? 0x07E0u : 0) | (m[2] ? 0x001Fu : 0);
                wm |= wm << 16;
            }
            fbo_fill(tg_coff, (int)tg_cpitch, tg_cbytes, c, v, wm);
        }
        {
            const int dz = (mask & GL_DEPTH_BUFFER_BIT) && dgl_gl.depth_mask && tg_zbits;
            const int ds = (mask & GL_STENCIL_BUFFER_BIT) && tg_stencil;   /* (D10b: a packed stencil) */
            if (dz || ds) {
                double d = dgl_gl.clear_depth < 0 ? 0 : dgl_gl.clear_depth > 1 ? 1 : dgl_gl.clear_depth;
                uint32_t v = tg_zbits == 24 ? (uint32_t)(d * 16777215.0 + 0.5) << 8 | ((uint32_t)dgl_gl.clear_stencil & 255u)
                                            : (uint32_t)(d * 65535.0 + 0.5);
                const uint32_t wm = tg_zbits == 24 ? (dz ? 0xFFFFFF00u : 0u) | (ds ? dgl_gl.stencil_writemask & 255u : 0u)
                                                   : 0xFFFFFFFFu;
                if (tg_zbits == 16)
                    v |= v << 16;
                fbo_fill(tg_zoff, tg_zpx * (tg_zbits == 16 ? 2 : 4), tg_zbits == 16 ? 2 : 4, c, v, wm);
            }
        }
        return;
    }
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
    /* (D1: 16:1 and the bias on the R500, drawn on athlon64's X1650 Pro, and on t42pro's RV350 (2026-12-16: t36 and
     * t37); the RV370/RV380 and the R400 have them too, but no bench to prove them on now: not offered there) */
    if (radeon.flags & (RADEON_R500 | RADEON_RV350)) {
        c->max_anisotropy = 16;
        c->max_lod_bias = 15;                   /* (TX_FILTER1's 10 bits: -16 to +15 31/32; Mesa's 16) */
    }
    if (radeon.flags & RADEON_R500)
        c->max_samples = 6;                     /* (D3: 2, 4 or 6, at 32 bits only: GL_SAMPLES says) */
    if (radeon.flags & (RADEON_R420 | RADEON_R500 | RADEON_RV350)) {    /* (D10: the X700, the X1650 Pro and t42pro's
                                                 * RV350; not yet the PCIe RV370/RV380) */
        c->fbo = 1;
        c->depth_tex = 1;
        c->border_clamp = 1;
        c->proj_tex = 1;
        c->packed_ds = 1;                       /* (D10b: Z24S8's low byte the stencil) */
        c->fbo_levels = 1;                      /* (linear levels and cube faces, their rows 32-byte aligned) */
        c->fbo_blit = 1;                        /* (the CPU's, into the card's linear memory: blit) */
        if (progs_ok())
            c->cube = c->rect = 1;              /* (D10b: drawn by programs, the fixed function's through progdraw.c's
                                                 * route; rectangles' coordinates scaled in r300fp.c) */
    }
    c->hw_tnl = tnl_enabled();                  /* (D6: GL_DGL_hw_tnl while the card's transform draws) */
    if (progs_ok()) {                           /* (D7-D9 on the R300, R400 and R500 families) */
        c->arb_vp = c->arb_fp = 1;
        c->tex_coords = 8;                      /* (the rasteriser's eight interpolators: colours and sets alike) */
        c->tex_image_units = 16;
        c->point_sprite = 1;
        c->stencil_sides = 1;                   /* (ATI_separate_stencil: the reference and masks shared) */
        c->stencil_wrap = 1;
        if (!(radeon.flags & RADEON_R500) || r500_query_on())
            c->occlusion_query = 32;            /* (ZB_ZPASS's counts, a pipe each, summed; D10b: the RV530's by its Z
                                                 * pipes, DGL_R500_QUERY=0 off) */
    }
    c->fog_coord = 1;                           /* (GL_EXT_fog_coord: |eye_d| per pixel) */
}

static void synced(void) { dgl_vram_sync_done(); }   /* (the blocks retired before it are free) */

/* tex_sub's rows, converted before the ring takes them (radeon_upload copies them into it): the heap's, made with the
 * back end's tables. */
#define UP_BYTES 65536u
static uint32_t *up_rows;

/* Rows y to y + h - 1 of a single-level texture's level, whole (the card's copy is GL's but where the rectangle
 * changed, so the rest of each row goes again as it is), through the command stream: radeon_upload's host-data blits,
 * after the drawing queued before them is done with the texture (the 3D engine waited for in the stream) and before
 * the drawing after them (its R300 branch: the 2D cache flushed, the engine waited for, the texture cache's tags
 * invalidated). No sync: the CPU goes on while the card draws. 0, or -1 when the stream can't take them (nothing sent:
 * the caller writes them itself, with the engine idle). A chunk refused after others went (it can't be: the same
 * alignment) is written by the CPU after a sync, which waits for those too. */
static int sub_rows(const xtex *tx, const dgl_level *l, uint32_t pitch, int y, int h)
{
    static int off = -1;
    const int per = (int)(UP_BYTES / pitch);
    int r, j;
    if (off < 0) {
        const char *e = getenv("DGL_R300_TEXRING");     /* (0: the CPU's writes after a sync, as before 2026-12-18) */
        off = e && e[0] == '0';
    }
    if (off || !up_rows || per < 1 || !radeon_cp_running() || tx->drawn || tx->fmt == R300_TEXF_Z24 ||
        tx->fmt == R300_TEXF_Z16)       /* (a depth texture's stencil bytes stay the CPU path's: write_level's) */
        return -1;
    radeon_cp_reg(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);    /* (r300_draw's own, whatever DGL_R300_SETTLE) */
    for (r = y; r < y + h; r += per) {
        const int k = y + h - r < per ? y + h - r : per;
        const uint32_t at = tx->base + (uint32_t)r * pitch, bytes = pitch * (uint32_t)k;
        if ((uint32_t)l->w * (uint32_t)tx->cpp != pitch)
            memset(up_rows, 0, bytes);
        for (j = 0; j < k; j++)
            put_texels((volatile uint8_t *)up_rows + (uint32_t)j * pitch, l->rgba + (size_t)(r + j) * (size_t)l->w * 4u,
                       l->w, tx->fmt, tx->family);
        if (radeon_upload(at, up_rows, bytes) != 0) {
            volatile uint32_t *v = (volatile uint32_t *)(radeon.fb + at);
            uint32_t i;
            if (r == y || radeon_sync(1000000) != 0)
                return -1;
            for (i = 0; i < bytes / 4u; i++)
                v[i] = up_rows[i];
        }
    }
    return 0;
}

/* A rectangle of a single-level texture (GLQuake's lightmaps, ClassiCube's water and lava) written in place: its rows
 * through the command stream (sub_rows), else by the CPU once the engine is idle; anything else is made again whole at
 * its next use (t->dirty). (The CPU's alone until 2026-12-18: a sync each, mid-frame in GLQuake, ~290 us a rectangle
 * on athlon64's X1650 Pro, a tenth of demo1's time.) */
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
    if (sub_rows(tx, l, pitch, y, h) == 0) {
        valid_ok = 0;                           /* (the unit set again, as after the CPU's writes) */
        dgl_texc.sub_fast++;
        dgl_texc.sub_iload++;
        return 1;
    }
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
    memset(rbs, 0, sizeof rbs);                 /* (D10: the renderbuffers' surfaces go with the heap) */
    for (i = 0; i < n; i++)
        if ((t = dgl_texture_nth(i)) && t->be) {
            free(t->be);
            t->be = NULL;
        }
    dgl_vram_init(start, end);
    fk_heap = end > start ? end - start : 0;    /* (the kept copies' block is sized from it) */
    fd_sa_off = fd_sa_block = fd_sa_n = 0;      /* (D6: the streaming area and the kept copies with the heap) */
    fk_block = 0;                               /* (its copies forgotten: kc_init again with the block) */
    memset(fk_head, 0, sizeof fk_head);
    fd_fmt_ok = 0;
    q_block = q_off = 0;                        /* (D9: the queries' words with the heap) */
}

static void stats(dgl_be_stats *s)
{
    static unsigned long pd0 = ~0ul, ps0 = ~0ul;
    static uint32_t said_us;
    const uint32_t now = sys_time_us();
    /* (at most once a second: stats runs at every swap, through the front end's triangle count; a line a frame cost
     * about 12 ms a frame under GLOS, the X1650's program tests -55%, Forest's frame 12 ms longer, 2026-12-10) */
    if ((pdraws + tnl_prog_draws != pd0 || pskipped != ps0) && (pdraws || pskipped || tnl_prog_draws) &&
        (pd0 == ~0ul || now - said_us >= 1000000u)) {
        said_us = now;
        DGL_WARN("DGL-R300 programs (D7-D9): the card's transform draws %lu, the CPU path's %lu, skipped %lu",
                 tnl_prog_draws, pdraws, pskipped);
        DGL_WARN("DGL-R300 to the CPU: fixed function prim=%lu state=%lu ffv=%lu clip=%lu prog=%lu; program route "
                 "off=%lu state=%lu nf=%lu clip=%lu ffv=%lu compile=%lu room=%lu pos=%lu",
                 tnl_no[0], tnl_no[1], tnl_no[2], tnl_no[3], tnl_no[4], tnlp_no[0], tnlp_no[1], tnlp_no[2],
                 tnlp_no[3], tnlp_no[4], tnlp_no[5], tnlp_no[6], tnlp_no[7]);
        pd0 = pdraws + tnl_prog_draws, ps0 = pskipped;
    }
    memset(s, 0, sizeof *s);
    s->tris_offloaded = tris + (uint32_t)tnl_tris_n;   /* (every triangle: the chip sets them up; DGL-STAT's tris/s) */
    s->tris_tnl = (uint32_t)tnl_tris_n;         /* (D6: and transforms these: tnl/s; both read 0 on the X1650 and X700
                                                 * while the engine drew Echoes, 2026-12-10) */
    s->tnl_draws = (uint32_t)(tnl_draws_n + tnl_prog_draws);
    s->mem_used = dgl_vram_used();
    s->tnl_vbo_hits = (uint32_t)fk_hits, s->tnl_vbo_made = (uint32_t)fk_made;     /* (the kept copies, D6) */
    s->tnl_vbo_evicted = (uint32_t)(fkc.evicted + fkc.freed), s->tnl_vbo_drops = (uint32_t)fkc.drops;
    s->tnl_prog_fetched = (uint32_t)tnlp_fetched, s->tnl_vs_made = (uint32_t)tnl_vs_made;
    s->tnl_inline = (uint32_t)tnl_inline_n;
    s->tnl_wait_us = radeon_cp_wait_us, s->tnl_waits = radeon_cp_waits;
}

/* The Radeon device found an R300-family chip: this back end, not the R100's (context.c's backend_for). */
int dgl_r300_wanted(void) { return (radeon.flags & RADEON_R300) != 0; }

/* The big tables, made at the first context and kept (dgl_backend.tables): the draws' rebased indices and the vertex
 * programs' compile (110 KB as statics, in every program's image whatever its card; the CPU's batch stays static), and
 * tex_sub's rows (sub_rows). */
static DGL_COLD_ONCE int tables(void)
{
    void *a, *b, *c, *d;
    if (fd_ibuf)
        return 0;
    a = malloc(R300_INDX_MAX_BE * sizeof *fd_ibuf), b = calloc(1, sizeof *tnl_prog), c = calloc(1, sizeof *tnl_vs);
    d = malloc(UP_BYTES);
    if (!a || !b || !c || !d) {
        free(a), free(b), free(c), free(d);
        return -1;
    }
    fd_ibuf = a, tnl_prog = b, tnl_vs = c, up_rows = d;
    return 0;
}

/* (No env_exact hook: the fixed function's environments become a fragment program each (GL 1.3's by the texture's
 * family, every GL_COMBINE_ARB function and dot3, the scales), so GL_DGL_texture_env_exact answers 1 here: envexact.c) */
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
    .tex_change = tex_change,
    .fbo_check = fbo_check,
    .fbo_readback = fbo_readback,
    .fbo_free = fbo_free,
    .tex_readback = tex_readback,
    .blit = blit,
    .read_depth = read_depth,
    .prog_native = r3_prog_native,
    .query_begin = r3_query_begin,
    .query_end = r3_query_end,
    .query_poll = r3_query_poll,
    .stats = stats,
    .tables = tables,
};
