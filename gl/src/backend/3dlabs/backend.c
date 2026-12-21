/* backend.c - DOS-GL's drawing back end on the 3Dlabs Permedia 2 (backend.h; RetroGPU's docs/3dlabs.md, PM4, the
 * SiS 6326 and Permedia 2 plan's Design 4): GL's drawing on the Permedia 2 device (hal/src/rg/3dlabs.c) through the
 * layer's Delta unit (hal/src/3dlabs/tri.c: three float vertex stores and DrawTriangle).
 *
 * The SiS 6326 back end's shape (and the Savage4's before it): clip-space vertices clipped (the shared clipper, a
 * guard band), projected, culled and offset here, then sent as window-space floats. What PM2's runs measured on the
 * tualatin decides the rest:
 *   - coverage at OpenGL's centres, no bias; Z16 = z x 65536 (Z15 x 32768 with the one-bit stencil);
 *   - one texture unit, no mipmaps: the level, and the one filter bit (magnification or minification), chosen per
 *     triangle piece on the host, pieces split in screen space where the three corners want different ones (Glide's
 *     Voodoo model, glide/src/backend/share.c's mg_split, on GL's vertices); GL's *_MIPMAP_LINEAR as the nearest
 *     level (no trilinear: listed);
 *   - alpha flat across a triangle (the top vertex's): where the blend reads it (or the alpha test GL's), a triangle
 *     is cut along its alpha into slices at most 1/32 apart, each sent with its middle's (emit);
 *   - no alpha test unit: a textured triangle's test is the chroma test on the texel's alpha (bounds on A alone, the
 *     fragment dropped, depth unwritten), its reference divided by the piece's vertex alpha under MODULATE; an
 *     untextured (or DECAL) piece's flat alpha is tested here;
 *   - blending: the chip's 84 (SRC_ALPHA, ONE_MINUS_SRC_ALPHA), 16 (ZERO, ONE) and 81 (ONE, ONE_MINUS_SRC_ALPHA, the
 *     layer setting BlendType Ramp), and GL pairs built from them (PM2TRI's blend-recipes: ONE, ONE and SRC_ALPHA, ONE
 *     through 81 with the source's alpha 0; ZERO, ONE_MINUS_SRC_ALPHA and the modulates through 84 with a black source).
 *     The colour pairs (ZERO, SRC_COLOR, ZERO, ONE_MINUS_SRC_COLOR, ONE, ONE_MINUS_SRC_COLOR) a channel a pass
 *     through the SGRAM's write masks, a texture's channel through a CI8 copy and the LUT (chan_passes; one pass for
 *     a grey source; where the heap can't hold three copies, one CI8 copy through a 256-colour palette of its own,
 *     the LUT loaded a channel a pass; DGL_PM2_PAL=1 that always; DGL_PM2_MODULATE=lum: one pass by the luminance).
 *     docs/3dlabs.md "Blending for PM4" and "PM4
 *     on the card" have the tables;
 *   - luminance, alpha and intensity textures as CI8 through the texel LUT (and the modulate recipes' alphas through
 *     it too), opaque grey ones too; an opaque texture's levels as CI8 through one table shared by every texture
 *     (the global table: 256 colours, filled by base images whose colours fit, a mipmap level only where its colours
 *     are all there already), exact; RGB565, ARGB1555, ARGB4444, ARGB8888 otherwise;
 *   - the one-bit stencil with Z15 (the device's, when stencil is asked for), the colour mask per bit (the SGRAM's
 *     write masks), fog per vertex in TI's direction (f = 1 none), triangles split where it changes fast.
 * Lines and points are drawn as quads. Clears are block fills under the 3D state through the write masks. Textures
 * live in the device's heap, written by the CPU, evicted oldest first. */
#include "../backend.h"
#include "../../dgl/dgl.h"
#include "../../gl/gl_draw.h"
#include "../mga/vram.h"
#include "rg/3dlabs_dev.h"
#include "3dlabs/pm2.h"
#include "3dlabs/tri.h"
#include "mga/prof.h"
#include "mga/fp.h"
#include "mga/x87math.h"
#include "mga/sys.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The clipper's planes, in NDC units either side of the viewport's centre: just beyond its edges. The chip's
   rasteriser walks a triangle's every pixel, the scissor's rejects too, at about one a clock: with 4.0 (the guard
   band until 2026-12-13) GLQuake's frames drew 4.9 M pixels of triangles for 0.8 M on the screen, 132 ms of the chip's
   in a replay (PM2CAP300) where the screen's pixels cost about a third of that. DGL_PM2_GUARD=x: another (A/B) */
static float guard_ndc = 1.01f;
#define GUARD guard_ndc
#define MAX_LOG2 10                     /* 1024 x 1024 (the chip's 2048 seldom fits beside the buffers) */
#define MAX_LEVELS (MAX_LOG2 + 1)

/* A texture's copy in VRAM: each level its own map (no mipmaps on the chip: the host picks one a piece) */
typedef struct {
    uint32_t block;                     /* the heap's block */
    pm2_texture lvl[MAX_LEVELS];
    int      levels;                    /* 1 when drawn without mipmaps */
    int      mm;                        /* made for a mipmapped minification (levels beyond 0 looked for) */
    int      lut;                       /* CI8 copies: the LUT's kind (LK_*), 0 none */
    int      ifc;                       /* GL's base format (DGL_IF_*) */
    int      has_alpha;                 /* texels with alpha below 1 */
    int      grey;                      /* every texel's R, G and B equal */
    int      plain;                     /* lvl's maps made and written (a colour blend's source needs none) */
    int      skip;                      /* GL's levels left out at the top (the heap short): lvl[0] is GL's skip */
    int      lum_kept;                  /* its colour-blend copy made by the luminance for want of room: kept so */
    int      fmt0;                      /* the chip's format for its levels not in the global table */
    uint8_t  glev[MAX_LEVELS];          /* (lut LK_G) the levels CI8 through the global table */
    int      pal_kept;                  /* its colour-blend copy paletted for want of room: kept so */
    uint8_t *pal;                       /* (chans CH_PAL) the palette, RGB a colour; pal_id: the LUT's signature */
    unsigned pal_id;
    unsigned used;                      /* the frame it was last drawn with */
    /* the colour recipes' CI8 copies through the LUT: the index R, G and B (chans 3), the luminance (chans 1), or a
       palette's index (chans CH_PAL: one map, chan[1] and chan[2] the same, the LUT a channel of the palette a pass) */
    uint32_t chan_block;
    int      chans;
    pm2_texture chan[3][MAX_LEVELS];
    /* SRC_ALPHA, ONE of a texture with alpha: a copy with its colour premultiplied by its alpha */
    uint32_t pm_block;
    pm2_texture pm[MAX_LEVELS];
    unsigned stamp;
} xtex;

enum { LK_NONE, LK_L, LK_A, LK_I, LK_G };           /* a CI8 copy's base LUT: luminance, alpha, intensity; the
                                                       global table (some of its levels: glev) */
/* the LUT's transform for the colour recipes (the index i the texel's value): black with 1 - i (ZERO, SRC_COLOR),
   black with i (ZERO, ONE_MINUS_SRC_COLOR), i in every channel and alpha (ONE, ONE_MINUS_SRC_COLOR) */
enum { LT_NONE, LT_MOD, LT_MODINV, LT_SCREEN, LT_PM };      /* (LT_PM: the base premultiplied, SRC_ALPHA, ONE) */
/* how a level is written: as it is, one channel's or the luminance's CI8 index, premultiplied */
enum { UP_PLAIN, UP_R, UP_G, UP_B, UP_LUM, UP_PM, UP_PAL };
#define CH_PAL 4                        /* xtex.chans: one paletted copy */

static unsigned stamp, frame;           /* (frame: a count of the device's swaps, or of depth clears single-buffered) */
static uint32_t uploads_, upload_kb, evicts_, chan_draws, lum_falls, pal_copies;
/* (texture memory's Syncs, and the waits for a finished frame's retired blocks that took their place: DGL-PM2TEX;
   reap_wait 0: DGL_PM2_DRAWN=0, a Sync as before 2026-12-14) */
static uint32_t tex_syncs, reap_waits;
static int reap_wait = 1;

/* A Sync for texture memory: the retired blocks all back */
static void tex_sync(void)
{
    (void)pm2_3d_sync();
    dgl_vram_sync_done();
    dgl_texc.syncs++, tex_syncs++;
}
static int pal_force = 1;               /* every colour blend's colour texture paletted (the default since GTOWN's
                                           frames came out identical with it, its uploads 75 against 201: tualatin
                                           2026-12-13); DGL_PM2_PAL=0: three channel copies where they fit */
static int grey_ci8 = 1;                /* opaque grey RGB textures as CI8 through the luminance LUT (8 bits a channel,
                                           1 byte a texel); DGL_PM2_GREYCI8=0: as 16-bit */
static uint8_t *pal_map;                /* (the palette being written: RGB555 to its index) */
static int shared_ci8 = 1;              /* DGL_PM2_SHARED=0: no global table */

/* ---- The global table: up to 256 opaque colours (RGB, the texels as the front end holds them) for every texture's
   CI8 levels, loaded as the LUT whole; a texture's base image joins when its new colours fit, a mipmap level when it
   has none (a filtered level's averages would fill the table with colours no base image uses); never shrinks while
   the heap lives (tex_reset clears it, with every copy) */
static uint32_t gtab[256];              /* 0xFFRRGGBB */
static unsigned gtab_n;
static uint16_t gtab_hash[1024];        /* index + 1, open addressing on the colour */
static uint32_t gtab_levels, gtab_misses;

static unsigned gtab_slot(uint32_t c) { return (unsigned)((c * 2654435761u) >> 22); }

static int gtab_find(uint32_t c)
{
    unsigned h = gtab_slot(c);
    while (gtab_hash[h]) {
        if (gtab[gtab_hash[h] - 1] == c)
            return gtab_hash[h] - 1;
        h = (h + 1) & 1023u;
    }
    return -1;
}

static void gtab_add(uint32_t c)
{
    unsigned h = gtab_slot(c);
    while (gtab_hash[h])
        h = (h + 1) & 1023u;
    gtab[gtab_n] = c;
    gtab_hash[h] = (uint16_t)(++gtab_n);
}

static void gtab_reset(void)
{
    gtab_n = 0;
    memset(gtab_hash, 0, sizeof gtab_hash);
}

/* Whether a level (RGBA texels) goes CI8 through the table: its colours all there, or (may_add) its new ones added
   while the table has room. 1: it does (the table holds them now). */
static int gtab_level(const uint8_t *src, long n, int may_add)
{
    uint32_t fresh[256];
    uint16_t seen[512];
    unsigned nf = 0, room = 256u - gtab_n, k;
    long i;
    memset(seen, 0, sizeof seen);
    for (i = 0; i < n; i++) {
        const uint32_t c = 0xFF000000u | (uint32_t)src[4 * i] << 16 | (uint32_t)src[4 * i + 1] << 8 | src[4 * i + 2];
        unsigned h;
        if (gtab_find(c) >= 0)
            continue;
        if (!may_add || nf >= room)
            return 0;
        for (h = (unsigned)((c * 2654435761u) >> 23); seen[h] && fresh[seen[h] - 1] != c; h = (h + 1) & 511u)
            ;
        if (!seen[h])
            fresh[nf] = c, seen[h] = (uint16_t)(++nf);
    }
    for (k = 0; k < nf; k++)
        gtab_add(fresh[k]);
    return 1;
}
/* Where the pieces come from, by the draw's kind (0 plain, 1 a colour blend's passes, 2 blended by alpha): GL's
   triangles in, after fog's splits, the fans' triangles (the class splits' roots), after the class splits (level,
   filter), the passes drawn, the slices drawn (flat alpha), the chip's triangles (DGL-PM2CUT; pm2town's breakdown) */
typedef struct { uint32_t tris_in, fog_tris, roots, cls, passes, slices, chip; } pm2_cuts;
pm2_cuts pm2_cut[3];
static int cut_kind(void);
static uint32_t tris, pieces, lines_, points_;
static int warned[32];

static void warn_once(int k, const char *what)
{
    if (k >= 0 && k < (int)(sizeof warned / sizeof warned[0]) && !warned[k]) {
        warned[k] = 1;
        DGL_WARN("DGL-WARN pm2: %s", what);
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
    return at_8bits(ifmt) ? DGL_ST_RGB8 : DGL_ST_RGB565R;
}

static unsigned lum_of(unsigned r, unsigned g, unsigned b) { return (r * 77u + g * 151u + b * 28u + 128u) >> 8; }

/* The chip's format for GL's base format (PM2TRI's formats: all as measured); *lut the CI8 copies' LUT */
static int chip_format(const dgl_level *l, int *lut)
{
    *lut = LK_NONE;
    switch (l->ifc) {
    case DGL_IF_RGB5_A1:
        return PM2_TF_5551;
    case DGL_IF_RGB:                    /* (unsized RGB is held as RGB565 by the front end: tex_store) */
        return at_8bits(l->ifmt) ? PM2_TF_8888 : PM2_TF_565;
    case DGL_IF_LUMINANCE:
        return *lut = LK_L, PM2_TF_CI8;
    case DGL_IF_ALPHA:
        return *lut = LK_A, PM2_TF_CI8;
    case DGL_IF_INTENSITY:
        return *lut = LK_I, PM2_TF_CI8;
    case DGL_IF_RGBA:
        return l->ifmt == GL_RGBA4 || l->ifmt == GL_RGBA2 ? PM2_TF_4444 : PM2_TF_8888;
    default:                            /* (luminance-alpha, paletted: their RGBA8 copies) */
        return PM2_TF_8888;
    }
}

static void tex_drop(dgl_texture *t)
{
    xtex *x = (xtex *)t->be;
    if (x) {
        uint32_t b[3];
        int i;
        b[0] = x->block, b[1] = x->chan_block, b[2] = x->pm_block;
        for (i = 0; i < 3; i++)
            if (b[i] && dgl_vram_retire(b[i]) != 0) {  /* (drawing queued may still read it: free after a sync) */
                tex_sync();
                dgl_vram_free(b[i]);
            }
        free(x->pal);
        free(x);
        t->be = NULL;
    }
}

/* A block given back (a copy made again): retired, or freed after a sync */
static void block_drop(uint32_t b)
{
    if (b && dgl_vram_retire(b) != 0) {
        tex_sync();
        dgl_vram_free(b);
    }
}

/* Room for size bytes, textures evicted as needed. Cold ones first (not drawn with in this frame or the last),
   oldest first; when every resident texture is in use (the frame's textures don't all fit), the most recently used
   instead: a frame's cyclic use then reloads about what doesn't fit, not everything (oldest-first would evict each
   texture just before it is needed again). soft: only cold ones; -1 if that isn't enough. */
static int room(uint32_t size, uint32_t *block, const dgl_texture *keep, int soft)
{
    while (dgl_vram_alloc(size, block) != 0) {
        dgl_texture *cold = NULL, *hot = NULL, *u;
        int i, n = dgl_texture_count();
        if (dgl_vram_retired()) {
            /* (the oldest unfinished frame's retired blocks back once the card has drawn it: its fence, not a Sync
               of everything queued, the flip's blank too; a Sync when only this frame's are left) */
            if (reap_wait && dgl_reap_wait()) {
                reap_waits++;
                continue;
            }
            tex_sync();
            continue;
        }
        for (i = 0; i < n; i++) {
            const xtex *x;
            if (!(u = dgl_texture_nth(i)) || !u->be || u == keep)
                continue;
            x = (const xtex *)u->be;
            if (x->used + 1 < frame) {
                if (!cold || x->stamp < ((const xtex *)cold->be)->stamp)
                    cold = u;
            } else if (!hot || x->stamp > ((const xtex *)hot->be)->stamp)
                hot = u;
        }
        if (!cold && (soft || !hot))
            return -1;
        tex_drop(cold ? cold : hot);
        dgl_texc.evictions++;
        evicts_++;
    }
    return 0;
}

/* Whether size bytes fit with cold textures evicted alone (the room given back at once) */
static int fits_soft(uint32_t size, const dgl_texture *keep)
{
    uint32_t b;
    if (room(size, &b, keep, 1) != 0)
        return 0;
    dgl_vram_free(b);
    return 1;
}

/* The plain copy's levels laid out from base: each its format (CI8 where glev, else fmt) at a 64-byte boundary */
static uint32_t lay_out_x(pm2_texture *m, const xtex *x, int fmt, uint32_t base)
{
    const int lw = x->lvl[0].lw, lh = x->lvl[0].lh;
    uint32_t off = 0;
    int i;
    for (i = 0; i < x->levels; i++) {
        memset(&m[i], 0, sizeof m[i]);
        m[i].fmt = x->lut == LK_G && x->glev[i] ? PM2_TF_CI8 : fmt;
        m[i].lw = lw - i > 0 ? lw - i : 0, m[i].lh = lh - i > 0 ? lh - i : 0;
        m[i].base = base + off;
        off += (pm2_tex_bytes(&m[i]) + 63u) & ~63u;
    }
    return off;
}

/* The levels laid out from base: each map at a 64-byte boundary */
static uint32_t lay_out(pm2_texture *m, int n, int fmt, int lw, int lh, uint32_t base)
{
    uint32_t off = 0;
    int i;
    for (i = 0; i < n; i++) {
        memset(&m[i], 0, sizeof m[i]);
        m[i].fmt = fmt;
        m[i].lw = lw - i > 0 ? lw - i : 0, m[i].lh = lh - i > 0 ? lh - i : 0;
        m[i].base = base + off;
        off += (pm2_tex_bytes(&m[i]) + 63u) & ~63u;
    }
    return off;
}

/* One level, RGBA8 rows, converted to the map's format and written by the CPU. CI8: the index is the luminance,
   alpha or intensity's value (lut), or by how: one channel, the luminance. UP_PM: the colour premultiplied by the
   alpha. */
static void upload_level(const pm2_texture *m, const uint8_t *s, int w, int h, int lut, int how)
{
    static uint8_t *tmp;
    static size_t tmp_bytes;
    const int tb = pm2_tex_bits(m->fmt) / 8;
    const size_t bytes = (size_t)w * h * (size_t)(tb ? tb : 1);
    uint8_t px[4];
    int i;
    if (bytes > tmp_bytes) {
        uint8_t *t = (uint8_t *)malloc(bytes);
        if (!t)
            return;
        free(tmp);
        tmp = t, tmp_bytes = bytes;
    }
    q_tables();
    for (i = 0; i < w * h; i++, s += 4) {
        const uint8_t *c = s;
        if (how == UP_PM) {
            px[0] = (uint8_t)((s[0] * s[3] + 127u) / 255u), px[1] = (uint8_t)((s[1] * s[3] + 127u) / 255u);
            px[2] = (uint8_t)((s[2] * s[3] + 127u) / 255u), px[3] = s[3];
            c = px;
        }
        switch (m->fmt) {
        case PM2_TF_8888:
            ((uint32_t *)tmp)[i] = (uint32_t)c[3] << 24 | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2];
            break;
        case PM2_TF_CI8:
            tmp[i] = how == UP_PAL ? pal_map[(c[0] >> 3) << 10 | (c[1] >> 3) << 5 | c[2] >> 3]
                   : lut == LK_G ? (uint8_t)gtab_find(0xFF000000u | (uint32_t)c[0] << 16 | (uint32_t)c[1] << 8 | c[2])
                   : how >= UP_R && how <= UP_B ? c[how - UP_R] : how == UP_LUM ? (uint8_t)lum_of(c[0], c[1], c[2])
                   : lut == LK_A ? c[3] : lut == LK_L || lut == LK_I ? c[0] : (uint8_t)lum_of(c[0], c[1], c[2]);
            break;
        case PM2_TF_565:
            ((uint16_t *)tmp)[i] = (uint16_t)(q5[c[0]] << 11 | q6[c[1]] << 5 | q5[c[2]]);
            break;
        case PM2_TF_5551:
            ((uint16_t *)tmp)[i] = (uint16_t)((c[3] >> 7) << 15 | q5[c[0]] << 10 | q5[c[1]] << 5 | q5[c[2]]);
            break;
        default:                        /* ARGB4444 */
            ((uint16_t *)tmp)[i] = (uint16_t)(q4[c[3]] << 12 | q4[c[0]] << 8 | q4[c[1]] << 4 | q4[c[2]]);
            break;
        }
    }
    (void)pm2_tex_load_ex(m, tmp, 0);   /* (no Sync: a block from the heap has no drawing queued on it - those given
                                           back are retired until a Sync: tex_drop, block_drop, room) */
}

/* Whether GL's minification filter reads more than the base level */
static int mipmapped(GLenum f) { return f != GL_NEAREST && f != GL_LINEAR; }

/* Level i's texels as RGBA8 (a paletted level expanded into *expanded, freed by the caller); NULL: none */
static const uint8_t *level_src(dgl_texture *t, int i, const dgl_palette *pal, unsigned char **expanded)
{
    const dgl_level *l = &t->level[i];
    *expanded = NULL;
    if (pal) {
        int k;
        if (!l->idx || (*expanded = (unsigned char *)malloc((size_t)l->w * l->h * 4)) == NULL)
            return NULL;
        for (k = 0; k < l->w * l->h; k++)
            memcpy(*expanded + 4 * k, dgl_palette_texel(pal, l->idx[k]), 4);
        return *expanded;
    }
    return dgl_level_rgba(l, i);
}

/* The 16-bit format for a texture's texels by their alpha (565 opaque, 1555 cut-out, 4444 otherwise) */
static int fmt16_of(dgl_texture *t, int n, const dgl_palette *pal)
{
    int cls = DGL_ALPHA_OPAQUE, i;
    for (i = 0; i < n && cls != DGL_ALPHA_GRADIENT; i++) {
        const dgl_level *l = &t->level[i];
        unsigned char *ex;
        const uint8_t *src = level_src(t, i, pal, &ex);
        const int c = src ? dgl_alpha_class(src, (long)l->w * l->h) : DGL_ALPHA_GRADIENT;
        if (c > cls)
            cls = c;
        free(ex);
    }
    dgl_level_rgba_done();
    return cls == DGL_ALPHA_OPAQUE ? PM2_TF_565 : cls == DGL_ALPHA_BINARY ? PM2_TF_5551 : PM2_TF_4444;
}

/* lvl's maps made and written (a block, the levels from GL's skip on) */
static int ensure_plain(dgl_texture *t, xtex *x)
{
    const dgl_palette *pal = t->level[0].idx ? dgl_palette_for(t) : NULL;
    pm2_texture probe[MAX_LEVELS];
    uint32_t size;
    int i, fmt = x->fmt0;
    if (x->plain)
        return 0;
    size = lay_out_x(probe, x, fmt, 0);
    if (room(size + 64u, &x->block, t, 0) != 0 && fmt == PM2_TF_8888) {
        /* (the heap can't hold it at 32 bits, as t27's 1024 x 512 frame at 640x480x32: at 16, by its alpha) */
        fmt = x->fmt0 = fmt16_of(t, x->levels, pal);
        size = lay_out_x(probe, x, fmt, 0);
        if (room(size + 64u, &x->block, t, 0) != 0)
            return x->block = 0, -1;
        warn_once(18, "a texture stored at 16 bits a texel: the heap couldn't hold it at 32");
    } else if (!x->block)
        return -1;
    (void)lay_out_x(x->lvl, x, fmt, (x->block + 63u) & ~63u);
    for (i = 0; i < x->levels; i++) {
        const dgl_level *l = &t->level[i + x->skip];
        const int g = x->lut == LK_G && x->glev[i];
        unsigned char *ex;
        const uint8_t *src = level_src(t, i + x->skip, pal, &ex);
        if (src)
            upload_level(&x->lvl[i], src, l->w, l->h, x->lut == LK_G ? (g ? LK_G : LK_NONE) : x->lut, UP_PLAIN);
        x->lvl[i].lut = g || (x->lut != LK_NONE && x->lut != LK_G);
        free(ex);
    }
    dgl_level_rgba_done();
    x->plain = 1;
    uploads_++, upload_kb += size >> 10;
    dgl_texc.uploads++;
    dgl_texc.upload_bytes += size;
    return 0;
}

/* The texture's copy, made or made again when its levels changed (its maps laid out; lvl's written unless only a
   colour blend draws with it: chan). Where the heap is short (the chain wouldn't fit with cold textures evicted
   alone) a mipmapped texture leaves out its top levels, down to 128 on its longer side at the least. NULL: draw
   untextured. */
static xtex *prepare(dgl_texture *t, int chan)
{
    PROF_SCOPE(PROF_D_TEX);
    xtex *x = (xtex *)t->be;
    const dgl_level *l0 = &t->level[0];
    const dgl_palette *pal = l0->idx ? dgl_palette_for(t) : NULL;
    pm2_texture probe[MAX_LEVELS];
    int fmt, lut, n, i, lw, lh, skip = 0;
    if (x && !t->dirty && !pal && (x->mm || !mipmapped(t->min_filter))) {
        x->stamp = ++stamp, x->used = frame;
        if ((!chan || (x->lut != LK_NONE && x->lut != LK_G)) && !x->plain && ensure_plain(t, x) != 0) {
            warn_once(2, "out of texture memory: a texture drawn untextured");
            return NULL;
        }
        return x;
    }
    if (!DGL_LEVEL_DEFINED(l0))
        return NULL;
    lw = log2_of(l0->w), lh = log2_of(l0->h);
    if ((1 << lw) != l0->w || (1 << lh) != l0->h || lw > MAX_LOG2 || lh > MAX_LOG2)
        return NULL;
    fmt = pal ? PM2_TF_8888 : chip_format(l0, &lut);
    if (pal)
        lut = LK_NONE;
    n = 1;
    if (mipmapped(t->min_filter))
        for (; n < MAX_LEVELS && n <= t->max_level; n++) {
            const dgl_level *l = &t->level[n];
            int w = l0->w >> n ? l0->w >> n : 1, h = l0->h >> n ? l0->h >> n : 1;
            if (!(pal ? l->idx != NULL : DGL_LEVEL_TEXELS(l)) || l->w != w || l->h != h)
                break;
            if (w == 1 && h == 1) {
                n++;
                break;
            }
        }
    if (!pal && rg_pm2.bpp == 16 && l0->ifc == DGL_IF_RGBA && (l0->ifmt == 4 || l0->ifmt == GL_RGBA))
        fmt = fmt16_of(t, n, NULL);     /* (unsized RGBA on a 16-bit screen: the other back ends' rule) */
    if (x) {
        t->be = NULL;
        {
            dgl_texture tmp;
            tmp.be = x;                 /* (every block retired as a drop would) */
            tex_drop(&tmp);
        }
    }
    /* (the heap short: the top levels left out, as GL_TEXTURE_BASE_LEVEL would, while the rest wouldn't fit) */
    while (n - skip > 1 && (lw - skip > 7 || lh - skip > 7)
           && !fits_soft(lay_out(probe, n - skip, chan && lut == LK_NONE ? PM2_TF_CI8 : fmt, lw - skip > 0 ? lw - skip : 0,
                                 lh - skip > 0 ? lh - skip : 0, 0) * (chan && lut == LK_NONE ? 3u : 1u) + 64u, NULL))
        skip++;
    if (skip)
        warn_once(22, "the texture heap is short: mipmapped textures drawn from a smaller level (their top left out)");
    x = (xtex *)calloc(1, sizeof *x);
    if (!x)
        return NULL;
    x->levels = n - skip, x->skip = skip;
    (void)lay_out(x->lvl, x->levels, fmt, lw - skip > 0 ? lw - skip : 0, lh - skip > 0 ? lh - skip : 0, 0);
    x->has_alpha = 0, x->grey = 1;
    for (i = 0; i < x->levels; i++) {
        const dgl_level *l = &t->level[i + skip];
        unsigned char *ex;
        const uint8_t *src = level_src(t, i + skip, pal, &ex);
        if (src) {
            long k;
            if (i == 0)
                x->has_alpha = dgl_alpha_class(src, (long)l->w * l->h) != DGL_ALPHA_OPAQUE;
            for (k = 0; k < (long)l->w * l->h && x->grey; k++)
                x->grey = src[4 * k] == src[4 * k + 1] && src[4 * k + 1] == src[4 * k + 2];
        }
        free(ex);
    }
    dgl_level_rgba_done();
    if (grey_ci8 && !pal && lut == LK_NONE && fmt != PM2_TF_CI8 && x->grey && !x->has_alpha) {
        /* (an opaque grey texture: its luminance as CI8 through the luminance LUT, 8 bits where RGB565 kept 5 in red
           and blue: Toy Town's glow, its faint edges, 2026-12-13) */
        fmt = PM2_TF_CI8, lut = LK_L;
        (void)lay_out(x->lvl, x->levels, fmt, lw - skip > 0 ? lw - skip : 0, lh - skip > 0 ? lh - skip : 0, 0);
    }
    x->fmt0 = fmt;
    if (shared_ci8 && lut == LK_NONE && fmt != PM2_TF_CI8 && !x->has_alpha) {
        /* (the global table: the base image's colours may join, a mipmap level's must all be there) */
        int any = 0;
        for (i = 0; i < x->levels; i++) {
            const dgl_level *l = &t->level[i + skip];
            unsigned char *ex;
            const uint8_t *src = level_src(t, i + skip, pal, &ex);
            x->glev[i] = (uint8_t)(src && gtab_level(src, (long)l->w * l->h, i + skip == 0));
            any |= x->glev[i];
            gtab_levels += x->glev[i], gtab_misses += !x->glev[i];
            free(ex);
        }
        dgl_level_rgba_done();
        if (any) {
            lut = LK_G;
            x->lut = LK_G;              /* (lay_out_x reads it) */
            (void)lay_out_x(x->lvl, x, fmt, 0);
        }
    }
    x->mm = mipmapped(t->min_filter);
    x->lut = lut;
    x->ifc = pal ? DGL_IF_RGBA : l0->ifc;
    x->stamp = ++stamp, x->used = frame;
    t->be = x;
    t->dirty = 0;
    if ((!chan || (lut != LK_NONE && lut != LK_G)) && ensure_plain(t, x) != 0) {
        tex_drop(t);
        warn_once(2, "out of texture memory: a texture drawn untextured");
        return NULL;
    }
    return x;
}

/* A texture's 256 colours (median cut on its levels' RGB555 histogram, each colour its box's mean of the texels'
   own values) and pal_map (RGB555 to the nearest), for its paletted copy. x->pal: 256 x RGB. 0, or -1 (memory). */
static int quantize(dgl_texture *t, xtex *x)
{
    typedef struct { uint8_t lo[3], hi[3]; uint32_t n; } box;
    const dgl_palette *gp = t->level[0].idx ? dgl_palette_for(t) : NULL;
    uint32_t *hist = (uint32_t *)calloc(32768u, 4u * sizeof(uint32_t));      /* (count, then R, G, B sums) */
    box b[256];
    int nb = 1, i, k, c;
    if (!hist || (!x->pal && !(x->pal = (uint8_t *)malloc(256u * 3u))) || (!pal_map && !(pal_map = (uint8_t *)malloc(32768u)))) {
        free(hist);
        return -1;
    }
    for (i = 0; i < x->levels; i++) {
        const dgl_level *l = &t->level[i + x->skip];
        unsigned char *ex;
        const uint8_t *src = level_src(t, i + x->skip, gp, &ex);
        long n;
        for (n = 0; src && n < (long)l->w * l->h; n++) {
            const uint8_t *q = src + 4 * n;
            uint32_t *h = &hist[4u * (uint32_t)((q[0] >> 3) << 10 | (q[1] >> 3) << 5 | q[2] >> 3)];
            h[0]++, h[1] += q[0], h[2] += q[1], h[3] += q[2];
        }
        free(ex);
    }
    dgl_level_rgba_done();
    /* (one box round every colour, then the most-filled box that can be split, split at its longest side's median) */
    for (k = 0; k < 3; k++)
        b[0].lo[k] = 31, b[0].hi[k] = 0;
    b[0].n = 0;
    for (c = 0; c < 32768; c++)
        if (hist[4 * c]) {
            const int v[3] = { c >> 10, (c >> 5) & 31, c & 31 };
            for (k = 0; k < 3; k++) {
                if (v[k] < b[0].lo[k]) b[0].lo[k] = (uint8_t)v[k];
                if (v[k] > b[0].hi[k]) b[0].hi[k] = (uint8_t)v[k];
            }
            b[0].n += hist[4 * c];
        }
    while (nb < 256) {
        int pick = -1, axis = 0, len = 0, r, g, bl, cut;
        uint32_t best = 0, run = 0, along[32];
        for (i = 0; i < nb; i++)
            for (k = 0; k < 3; k++)
                if (b[i].hi[k] > b[i].lo[k] && (uint64_t)b[i].n * (uint32_t)(b[i].hi[k] - b[i].lo[k]) > best)
                    best = (uint32_t)((uint64_t)b[i].n * (uint32_t)(b[i].hi[k] - b[i].lo[k]) > 0xFFFFFFFFu ? 0xFFFFFFFFu
                           : (uint64_t)b[i].n * (uint32_t)(b[i].hi[k] - b[i].lo[k])),
                    pick = i, axis = k, len = b[i].hi[k] - b[i].lo[k];
        if (pick < 0 || !len)
            break;
        memset(along, 0, sizeof along);
        for (r = b[pick].lo[0]; r <= b[pick].hi[0]; r++)
            for (g = b[pick].lo[1]; g <= b[pick].hi[1]; g++)
                for (bl = b[pick].lo[2]; bl <= b[pick].hi[2]; bl++)
                    along[axis == 0 ? r : axis == 1 ? g : bl] += hist[4 * (r << 10 | g << 5 | bl)];
        for (cut = b[pick].lo[axis]; cut < b[pick].hi[axis] - 1 && run + along[cut] < b[pick].n / 2; cut++)
            run += along[cut];
        b[nb] = b[pick];
        b[pick].hi[axis] = (uint8_t)cut, b[nb].lo[axis] = (uint8_t)(cut + 1);
        for (k = 0; k < 2; k++) {               /* (each half's count, its bounds shrunk to what it holds) */
            box *o = &b[k ? nb : pick];
            uint8_t lo[3] = { 31, 31, 31 }, hi[3] = { 0, 0, 0 };
            o->n = 0;
            for (r = o->lo[0]; r <= o->hi[0]; r++)
                for (g = o->lo[1]; g <= o->hi[1]; g++)
                    for (bl = o->lo[2]; bl <= o->hi[2]; bl++)
                        if (hist[4 * (r << 10 | g << 5 | bl)]) {
                            const int v[3] = { r, g, bl };
                            int j;
                            o->n += hist[4 * (r << 10 | g << 5 | bl)];
                            for (j = 0; j < 3; j++) {
                                if (v[j] < lo[j]) lo[j] = (uint8_t)v[j];
                                if (v[j] > hi[j]) hi[j] = (uint8_t)v[j];
                            }
                        }
            if (o->n)
                memcpy(o->lo, lo, 3), memcpy(o->hi, hi, 3);
        }
        nb++;
    }
    /* (each box's colour the mean of its texels; then every colour present to the nearest) */
    memset(x->pal, 0, 256u * 3u);
    for (i = 0; i < nb; i++) {
        uint64_t sum[3] = { 0, 0, 0 }, n = 0;
        int r, g, bl;
        for (r = b[i].lo[0]; r <= b[i].hi[0]; r++)
            for (g = b[i].lo[1]; g <= b[i].hi[1]; g++)
                for (bl = b[i].lo[2]; bl <= b[i].hi[2]; bl++) {
                    const uint32_t *h = &hist[4 * (r << 10 | g << 5 | bl)];
                    n += h[0], sum[0] += h[1], sum[1] += h[2], sum[2] += h[3];
                }
        for (k = 0; n && k < 3; k++)
            x->pal[3 * i + k] = (uint8_t)((sum[k] + n / 2) / n);
    }
    for (c = 0; c < 32768; c++)
        if (hist[4 * c]) {
            const uint32_t n = hist[4 * c];
            const int v[3] = { (int)((hist[4 * c + 1] + n / 2) / n), (int)((hist[4 * c + 2] + n / 2) / n),
                               (int)((hist[4 * c + 3] + n / 2) / n) };
            int near_ = 0, d0 = 1 << 30;
            for (i = 0; i < nb; i++) {
                const int dr = v[0] - x->pal[3 * i], dg = v[1] - x->pal[3 * i + 1], db = v[2] - x->pal[3 * i + 2];
                const int d = dr * dr + dg * dg + db * db;
                if (d < d0)
                    d0 = d, near_ = i;
            }
            pal_map[c] = (uint8_t)near_;
        }
    free(hist);
    return 0;
}

/* The colour recipes' CI8 copies: want 3, one a channel (the index R, G, B); 1, the luminance; CH_PAL, one through a
   palette of its own. -1: no room (soft: with cold textures evicted alone). */
static int chan_copy(dgl_texture *t, xtex *x, int want, int soft)
{
    const dgl_palette *pal = t->level[0].idx ? dgl_palette_for(t) : NULL;
    pm2_texture probe[MAX_LEVELS];
    uint32_t one, base;
    int i, k;
    const int copies = want == CH_PAL ? 1 : want;
    if (x->chans == want)
        return 0;
    block_drop(x->chan_block);
    x->chan_block = 0, x->chans = 0;
    one = lay_out(probe, x->levels, PM2_TF_CI8, x->lvl[0].lw, x->lvl[0].lh, 0);
    if (room(one * (uint32_t)copies + 64u, &x->chan_block, t, soft) != 0) {
        x->chan_block = 0;
        return -1;
    }
    if (want == CH_PAL && quantize(t, x) != 0) {
        block_drop(x->chan_block);
        x->chan_block = 0;
        return -1;
    }
    base = (x->chan_block + 63u) & ~63u;
    for (k = 0; k < copies; k++)
        (void)lay_out(x->chan[k], x->levels, PM2_TF_CI8, x->lvl[0].lw, x->lvl[0].lh, base + (uint32_t)k * one);
    for (i = 0; i < x->levels; i++) {
        const dgl_level *l = &t->level[i + x->skip];
        unsigned char *ex;
        const uint8_t *src = level_src(t, i + x->skip, pal, &ex);
        for (k = 0; k < copies && src; k++)
            upload_level(&x->chan[k][i], src, l->w, l->h, LK_NONE,
                         want == CH_PAL ? UP_PAL : want == 3 ? UP_R + k : UP_LUM);
        free(ex);
    }
    dgl_level_rgba_done();
    uploads_++, upload_kb += (one * (uint32_t)copies) >> 10;
    for (k = 0; k < copies; k++)
        for (i = 0; i < x->levels; i++)
            x->chan[k][i].lut = 1;
    if (want == CH_PAL) {
        static unsigned ids;
        memcpy(x->chan[1], x->chan[0], sizeof x->chan[0]);
        memcpy(x->chan[2], x->chan[0], sizeof x->chan[0]);
        x->pal_id = ++ids & 0xFFFFFu;
    }
    x->chans = want;
    return 0;
}

/* The premultiplied copy (SRC_ALPHA, ONE of a texture with alpha). -1: no room. */
static int pm_copy(dgl_texture *t, xtex *x)
{
    const dgl_palette *pal = t->level[0].idx ? dgl_palette_for(t) : NULL;
    pm2_texture probe[MAX_LEVELS];
    uint32_t size;
    int i;
    if (x->pm_block)
        return 0;
    size = lay_out(probe, x->levels, x->lvl[0].fmt, x->lvl[0].lw, x->lvl[0].lh, 0);
    if (room(size + 64u, &x->pm_block, t, 0) != 0) {
        x->pm_block = 0;
        return -1;
    }
    (void)lay_out(x->pm, x->levels, x->lvl[0].fmt, x->lvl[0].lw, x->lvl[0].lh, (x->pm_block + 63u) & ~63u);
    for (i = 0; i < x->levels; i++) {
        const dgl_level *l = &t->level[i + x->skip];
        unsigned char *ex;
        const uint8_t *src = level_src(t, i + x->skip, pal, &ex);
        if (src)
            upload_level(&x->pm[i], src, l->w, l->h, x->lut, UP_PM);
        x->pm[i].lut = x->lvl[i].lut;
        free(ex);
    }
    dgl_level_rgba_done();
    return 0;
}

/* ---- The LUT: a CI8 copy's base entries, under a colour recipe's transform; sent when it changes */
static uint32_t lut_sig = 0xFFFFFFFFu;

/* A paletted copy's LUT for the pass of channel chan: the palette's channel through the colour recipe's transform */
static void lut_load_pal(const xtex *x, int chan, int transform)
{
    uint32_t e[256];
    unsigned i;
    const uint32_t sig = 0x40000000u | x->pal_id << 8 | (uint32_t)chan << 4 | (uint32_t)transform;
    if (sig == lut_sig || !x->pal)
        return;
    for (i = 0; i < 256; i++) {
        const unsigned c = x->pal[3 * i + (unsigned)chan];
        e[i] = transform == LT_MOD ? (255u - c) << 24 : transform == LT_MODINV ? c << 24 : c * 0x01010101u;
    }
    pm2_3d_lut(0, e, 256);
    lut_sig = sig;
}

static void lut_load(int kind, int transform)
{
    uint32_t e[256];
    unsigned i;
    const uint32_t sig_g = (uint32_t)(kind * 8 + transform) + (kind == LK_G ? gtab_n << 8 : 0u);  /* (the table's
                                                                                         size: entries only added) */
    if (sig_g == lut_sig)
        return;
    for (i = 0; i < 256; i++) {
        unsigned a = 255, r = i, g = i, b = i, l;
        if (kind == LK_A)
            a = i, r = g = b = 255;
        else if (kind == LK_I)
            a = i;
        else if (kind == LK_G)
            r = (gtab[i] >> 16) & 255u, g = (gtab[i] >> 8) & 255u, b = gtab[i] & 255u;
        l = lum_of(r, g, b);
        if (transform == LT_MOD)
            a = 255u - l, r = g = b = 0;
        else if (transform == LT_MODINV)
            a = l, r = g = b = 0;
        else if (transform == LT_SCREEN)
            a = r = g = b = l;
        else if (transform == LT_PM)
            r = r * a / 255u, g = g * a / 255u, b = b * a / 255u;
        e[i] = a << 24 | r << 16 | g << 8 | b;
    }
    pm2_3d_lut(0, e, 256);
    lut_sig = sig_g;
}

/* ---- Blending: GL's pair as one of the chip's three blends or a recipe on them -------------------------------- */

enum { R_OFF, R_BLACK, R_84, R_81, R_16, R_ADD, R_ADD_PM, R_DARKEN, R_DARKEN_INV, R_84_INV, R_MOD, R_MODINV,
       R_SCREEN };

static int recipe_of(GLenum s, GLenum d)
{
    /* (no destination alpha at 16 bits: it reads 1; at 32 none of the chip's blends reads it either: listed) */
    if (s == GL_DST_ALPHA) s = GL_ONE;
    else if (s == GL_ONE_MINUS_DST_ALPHA || s == GL_SRC_ALPHA_SATURATE) s = GL_ZERO;
    if (d == GL_DST_ALPHA) d = GL_ONE;
    else if (d == GL_ONE_MINUS_DST_ALPHA) d = GL_ZERO;
    switch (s) {
    case GL_ONE:
        if (d == GL_ZERO) return R_OFF;
        if (d == GL_ONE_MINUS_SRC_ALPHA) return R_81;
        if (d == GL_ONE) return R_ADD;
        if (d == GL_ONE_MINUS_SRC_COLOR) return R_SCREEN;
        break;
    case GL_ZERO:
        if (d == GL_ZERO) return R_BLACK;
        if (d == GL_ONE) return R_16;
        if (d == GL_ONE_MINUS_SRC_ALPHA) return R_DARKEN;
        if (d == GL_SRC_ALPHA) return R_DARKEN_INV;
        if (d == GL_SRC_COLOR) return R_MOD;
        if (d == GL_ONE_MINUS_SRC_COLOR) return R_MODINV;
        break;
    case GL_SRC_ALPHA:
        if (d == GL_ONE_MINUS_SRC_ALPHA) return R_84;
        if (d == GL_ONE) return R_ADD_PM;
        break;
    case GL_ONE_MINUS_SRC_ALPHA:
        if (d == GL_SRC_ALPHA) return R_84_INV;
        break;
    case GL_DST_COLOR:
        if (d == GL_ZERO) return R_MOD;
        if (d == GL_SRC_COLOR) return warn_once(6, "blend DST_COLOR, SRC_COLOR (2x modulate) drawn as a modulate"),
                                      R_MOD;
        break;
    default:
        break;
    }
    if (s == GL_DST_COLOR && d == GL_ONE)
        return warn_once(19, "blend DST_COLOR, ONE (doubling) not drawn: the destination kept"), R_16;
    if (d == GL_ONE)
        return warn_once(7, "a blend pair with destination ONE drawn as additive (ONE, ONE)"), R_ADD;
    warn_once(8, "a blend pair the Permedia 2 can't build drawn as SRC_ALPHA, ONE_MINUS_SRC_ALPHA");
    return R_84;
}

static uint32_t op_of(int r)
{
    switch (r) {
    case R_81: case R_ADD: case R_ADD_PM: case R_SCREEN: return PM2_BLEND_TI_PREMULT;
    case R_16: return PM2_BLEND_TI_FORMAT;
    case R_OFF: case R_BLACK: return 0;
    default: return PM2_BLEND_TI_BLEND;
    }
}

/* ---- State ------------------------------------------------------------------ */

static int fogging, fog_alpha, skip_all, recipe, z15;  /* (fog_alpha: fog folded into a colour blend's alpha) */
static int al_key;                      /* the blend reads the source's alpha: pieces sliced flat by it */
static int chan_recipe;                 /* a colour recipe (ZERO, SRC_COLOR and the like): channel by channel */
static int lum_only;                    /* DGL_PM2_MODULATE=lum: colour recipes by the luminance, one pass */
static int tex_grey;                    /* the colour recipe's texture is grey: one map for every channel */
static int writes_on;                   /* depth or stencil written: only a pass set's last pass writes */
static int valid_ok;
static const dgl_texture *valid_tex;
static float vx_s, vx_o, vy_s, vy_o, vz_s, vz_o;
/* the texture as drawn: its copy, GL's filters and environment; the level and filter last sent */
static xtex *cur_x;
static dgl_texture *cur_t;
static GLenum cur_min, cur_mag;
static int cur_env, chip_env, env_white, tex_lut_transform, sent_level, sent_linear, cur_level, cur_linear;
static const pm2_texture *cur_maps, *sent_maps;    /* the level maps drawn from (lvl, pm, chan[k]) and as sent */
static float lod_bias;
/* A/B knobs for the texture cache (minified pieces read scattered texels): DGL_PM2_LODBIAS=x added to every lambda
   (GL's LOD bias's place: coarser levels for x > 0); DGL_PM2_LOD=far, an unsplit triangle's level its coarsest
   corner's (or centroid's) rather than its centroid's (the far end of a floor not finer than GL's) */
static float lod_user_bias;
static int lod_far;
/* DGL_PM2_SPLIT: 0 (the default since 2026-12-13): one level a triangle, its centroid's; 1-4: cut along lambda a slice a
   level (piece). The owner saw horizontal lines along the slices' boundaries on walls and floors that SPLIT=0 didn't
   show, at 6.08 fps against 6.17: slicing stays an opt-in until it is crack-free (shared vertices on shared edges) */
static int split_depth = 0;
/* the alpha test: off, by the chroma test on the texel, or on the CPU (each piece's flat alpha) */
static int at_mode;                     /* 0 off, 1 chroma, 2 CPU, 3 never */
static GLenum at_func;
static float at_ref;
static uint32_t ch_sent;               /* the chroma test as sent: mode << 16 | lo << 8 | hi (0: off) */

static int cf_of(GLenum f) { return (int)((f - GL_NEVER) & 7u); }    /* (the chip's order is GL's) */

static int sop(GLenum op)
{
    switch (op) {
    case GL_ZERO: return PM2_S_ZERO;
    case GL_REPLACE: return PM2_S_REPLACE;
    case GL_INCR: return PM2_S_INCR;
    case GL_DECR: return PM2_S_DECR;
    case GL_INVERT: return PM2_S_INVERT;
    default: return PM2_S_KEEP;
    }
}

static uint32_t ub(float v)
{
    union { float f; int32_t i; } u;
    int32_t i;
    u.f = v * 255.0f + 12582912.0f;
    i = u.i - 0x4B400000;
    return (uint32_t)(i < 0 ? 0 : i > 255 ? 255 : i);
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
    c[0] = 0, c[1] = 0, c[2] = rg_pm2.width, c[3] = rg_pm2.height;
    if (dgl_gl.scissor_test)
        cut(c, dgl_gl.scissor[0], h - (dgl_gl.scissor[1] + dgl_gl.scissor[3]), dgl_gl.scissor[0] + dgl_gl.scissor[2],
            h - dgl_gl.scissor[1]);
    if (draw)
        cut(c, dgl_gl.viewport[0], h - (dgl_gl.viewport[1] + dgl_gl.viewport[3]),
            dgl_gl.viewport[0] + dgl_gl.viewport[2], h - dgl_gl.viewport[1]);
    if (c[2] < c[0]) c[2] = c[0];
    if (c[3] < c[1]) c[3] = c[1];
}

static int wrap_of(GLenum w) { return w == GL_REPEAT ? PM2_WRAP_REPEAT : PM2_WRAP_CLAMP; }  /* (GL_CLAMP as EDGE) */

/* The colour mask as the frame buffer's raw bits */
static uint32_t write_mask(void)
{
    const GLboolean *m = dgl_gl.color_mask;
    if (rg_pm2.bpp == 16)
        return (m[0] ? 0xF800u : 0u) | (m[1] ? 0x07E0u : 0u) | (m[2] ? 0x001Fu : 0u);
    if (rg_pm2.bpp == 32)
        return (m[0] ? 0x00FF0000u : 0u) | (m[1] ? 0x0000FF00u : 0u) | (m[2] ? 0x000000FFu : 0u)
               | (m[3] ? 0xFF000000u : 0u);
    return m[0] || m[1] || m[2] ? 0xFFu : 0u;
}

/* The texture map sent for a level and filter, from cur_maps */
static void send_texture(int level, int linear)
{
    pm2_texture m;
    if (!cur_x || !cur_maps)
        return;
    if (level >= cur_x->levels)
        level = cur_x->levels - 1;
    if (level == sent_level && linear == sent_linear && cur_maps == sent_maps)
        return;
    m = cur_maps[level];
    m.linear = linear;
    m.wrap_s = wrap_of(cur_t->wrap_s), m.wrap_t = wrap_of(cur_t->wrap_t);
    m.env = chip_env;
    pm2_3d_texture(&m);
    sent_level = level, sent_linear = linear, sent_maps = cur_maps;
}

static void validate(void)
{
    dgl_texture *t0 = dgl_gl.texture_2d ? dgl_unit_texture(0) : NULL;
    const dgl_texenv *e;
    int c[4], at;
    GLenum f;
    GLfloat r;
    if (valid_ok && t0 == valid_tex && !(t0 && (t0->dirty || t0->level[0].idx)) &&
        !(dgl_gl.dirty & (DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP)))
        return;
    vx_s = dgl_gl.viewport[2] * 0.5f, vx_o = dgl_gl.viewport[0] + dgl_gl.viewport[2] * 0.5f;
    vy_s = -dgl_gl.viewport[3] * 0.5f, vy_o = dgl_ctx.height - (dgl_gl.viewport[1] + dgl_gl.viewport[3] * 0.5f);
    vz_s = (float)((dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    vz_o = (float)(dgl_gl.depth_near + (dgl_gl.depth_far - dgl_gl.depth_near) * 0.5);
    /* The target and the localbuffer (Z15 + S1 when the device made one) */
    if (rg_pm2.bpp == 8)
        warn_once(16, "8-bit modes: nothing drawn (PM4 draws at 16 and 32 bits)");
    else
        (void)pm2_3d_target(rg_pm2_color_off(dgl_ctx.draw_front), rg_pm2.pitch_px, rg_pm2.bpp, rg_pm2.width,
                            rg_pm2.height);
    z15 = rg_pm2.stencil_bits != 0;
    if (rg_pm2.depth_bits)
        (void)pm2_3d_zbuf(rg_pm2.z_off, rg_pm2.pitch_px, z15);
    scissor(1, c);
    skip_all = c[2] <= c[0] || c[3] <= c[1] || rg_pm2.bpp == 8;
    pm2_3d_clip(c[0], c[1], c[2], c[3]);
    pm2_3d_write_mask(write_mask() * (rg_pm2.bpp == 16 ? 0x00010001u : 1u));
    /* Blending (as a recipe) */
    recipe = dgl_gl.blend ? recipe_of(dgl_gl.blend_src, dgl_gl.blend_dst) : R_OFF;
    if (dgl_gl.blend && rg_pm2.bpp == 32 && (dgl_gl.blend_src == GL_DST_ALPHA || dgl_gl.blend_src == GL_ONE_MINUS_DST_ALPHA
                                             || dgl_gl.blend_dst == GL_DST_ALPHA
                                             || dgl_gl.blend_dst == GL_ONE_MINUS_DST_ALPHA))
        warn_once(9, "destination alpha at 32 bits read as 1 (none of the chip's blends reads it)");
    pm2_3d_blend(op_of(recipe) != 0, op_of(recipe));
    chan_recipe = recipe == R_MOD || recipe == R_MODINV || recipe == R_SCREEN;
    al_key = recipe == R_84 || recipe == R_81 || recipe == R_ADD_PM || recipe == R_DARKEN || recipe == R_DARKEN_INV
             || recipe == R_84_INV || chan_recipe;
    /* The texture: GL's environment on the chip's (a recipe may change it) */
    cur_t = t0;
    cur_x = t0 ? prepare(t0, chan_recipe) : NULL;
    if (recipe == R_BLACK)
        cur_x = NULL;                   /* (black whatever the texture) */
    e = dgl_tex_env(0);
    cur_env = e->mode;
    env_white = 0, tex_lut_transform = LT_NONE, tex_grey = 1;
    cur_maps = cur_x ? cur_x->lvl : NULL;
    if (cur_x) {
        cur_min = t0->min_filter, cur_mag = t0->mag_filter;
        switch (cur_env) {
        case GL_REPLACE: chip_env = PM2_ENV_COPY; break;
        case GL_DECAL: chip_env = PM2_ENV_DECAL; break;
        case GL_MODULATE: chip_env = PM2_ENV_MODULATE; break;
        default:
            warn_once(3, "GL_BLEND, GL_ADD and GL_COMBINE environments drawn as GL_MODULATE");
            chip_env = PM2_ENV_MODULATE;
            break;
        }
        if (recipe == R_ADD || recipe == R_ADD_PM) {
            /* (the source's alpha 0: REPLACE as MODULATE with white vertices of alpha 0; SRC_ALPHA, ONE of a texture
               with alpha from its premultiplied copy) */
            if (chip_env == PM2_ENV_COPY)
                chip_env = PM2_ENV_MODULATE, env_white = 1;
            if (recipe == R_ADD_PM && cur_x->has_alpha && cur_x->lut != LK_NONE)
                tex_lut_transform = LT_PM;      /* (a CI8 copy: premultiplied through the LUT) */
            else if (recipe == R_ADD_PM && cur_x->has_alpha) {
                if (pm_copy(t0, cur_x) == 0)
                    cur_maps = cur_x->pm;
                else
                    warn_once(11, "blend SRC_ALPHA, ONE of a texture with alpha drawn without the texel's alpha (no "
                                  "room for its premultiplied copy)");
            }
        } else if (recipe == R_DARKEN || recipe == R_DARKEN_INV) {
            if (chip_env == PM2_ENV_DECAL)
                cur_x = NULL;           /* (DECAL's alpha is the vertex's: drawn untextured) */
            else
                chip_env = PM2_ENV_MODULATE, env_white = cur_env == GL_REPLACE;  /* (C = 0 by black vertices) */
            if (recipe == R_DARKEN_INV && cur_x && cur_x->has_alpha)
                warn_once(12, "blend ZERO, SRC_ALPHA of a texture with alpha by the vertices' alpha alone");
        } else if (recipe == R_84_INV) {
            if (cur_x->has_alpha && chip_env != PM2_ENV_DECAL)
                warn_once(17, "blend ONE_MINUS_SRC_ALPHA, SRC_ALPHA of a texture with alpha: At (1 - Af), not 1 - At Af");
        } else if (chan_recipe) {
            /* (the texel's value through the LUT, channel by channel: CI8 copies whose index is R, G or B, or one for
               a grey texture; an alpha texture's colour is the vertices') */
            tex_lut_transform = recipe == R_MOD ? LT_MOD : recipe == R_MODINV ? LT_MODINV : LT_SCREEN;
            env_white = cur_env == GL_REPLACE;
            if (cur_env == GL_DECAL)
                warn_once(20, "a colour blend (ZERO, SRC_COLOR and the like) of a DECAL texture drawn as MODULATE");
            if (cur_x->lut == LK_A)
                cur_x = NULL;
            else if (cur_x->lut == LK_L || cur_x->lut == LK_I)
                ;                       /* (its own CI8 maps: grey) */
            else if (cur_x->grey || lum_only || cur_x->lum_kept) {
                if (chan_copy(t0, cur_x, 1, 0) == 0)
                    cur_maps = cur_x->chan[0];
                else
                    cur_x = NULL;
                if (cur_x && !cur_x->grey && lum_only)
                    warn_once(13, "a colour blend of a colour texture by its luminance (DGL_PM2_MODULATE=lum)");
            } else if (!pal_force && !cur_x->pal_kept && chan_copy(t0, cur_x, 3, 1) == 0)
                cur_maps = cur_x->chan[0], tex_grey = 0;
            else if (chan_copy(t0, cur_x, CH_PAL, 0) == 0) {
                /* (the heap short for three: one copy through its own palette, a LUT a channel's pass) */
                cur_maps = cur_x->chan[0], tex_grey = 0;
                if (!cur_x->pal_kept)
                    cur_x->pal_kept = 1, pal_copies++;
                if (!pal_force)
                    warn_once(24, "the texture heap is short: a colour blend's texture (a lightmap) through a 256-colour "
                                  "palette of its own");
            } else if (chan_copy(t0, cur_x, 1, 0) == 0) {
                /* (the heap short: three bytes a texel would evict what this frame draws with) */
                cur_maps = cur_x->chan[0], cur_x->lum_kept = 1, lum_falls++;
                warn_once(23, "the texture heap is short: a colour blend's texture (a lightmap) by its luminance");
            } else
                cur_x = NULL;
            if (!cur_x && t0)
                warn_once(21, "a colour blend's texture copies don't fit: drawn untextured");
            chip_env = PM2_ENV_MODULATE;
        }
    }
    if (cur_x) {
        if ((cur_x->lut != LK_NONE || tex_lut_transform) && !(chan_recipe && cur_x->chans == CH_PAL))
            lut_load(chan_recipe ? LK_L : cur_x->lut, tex_lut_transform);
        sent_level = -1, sent_linear = -1, sent_maps = NULL;
        lod_bias = lod_user_bias;
        cur_level = 0, cur_linear = cur_mag == GL_LINEAR;
        send_texture(0, cur_mag == GL_LINEAR);
    } else {
        sent_maps = NULL;
        pm2_3d_texture(NULL);
    }
    /* Depth and stencil */
    writes_on = 0;
    if (dgl_gl.depth_test && rg_pm2.depth_bits) {
        pm2_3d_depth(1, cf_of(dgl_gl.depth_func), dgl_gl.depth_mask);
        writes_on = dgl_gl.depth_mask != 0;
    } else
        pm2_3d_depth(0, PM2_Z_ALWAYS, 0);
    if (dgl_gl.stencil_test && z15) {
        pm2_3d_stencil_masks((int)(dgl_gl.stencil_mask & 1u), (int)(dgl_gl.stencil_writemask & 1u));
        pm2_3d_stencil(1, cf_of(dgl_gl.stencil_func), dgl_gl.stencil_ref & 1, sop(dgl_gl.stencil_fail),
                       sop(dgl_gl.stencil_zfail), sop(dgl_gl.stencil_zpass));
        writes_on |= (dgl_gl.stencil_writemask & 1u) != 0;
    } else {
        if (dgl_gl.stencil_test)
            warn_once(14, "the stencil test without a stencil buffer: passes (as GL has it)");
        pm2_3d_stencil(0, PM2_Z_ALWAYS, 0, PM2_S_KEEP, PM2_S_KEEP, PM2_S_KEEP);
    }
    /* The alpha test: the texel's by the chroma test, or each piece's flat alpha here */
    at = dgl_alpha_test_eff(&f, &r);
    at_mode = 0;
    pm2_3d_chroma(0, 0, 0, 0);
    ch_sent = 0;
    if (at) {
        at_func = f, at_ref = r;
        if (f == GL_NEVER)
            at_mode = 3;
        else if (f == GL_ALWAYS)
            at_mode = 0;
        else if (cur_x && (chip_env == PM2_ENV_COPY || chip_env == PM2_ENV_MODULATE)
                 && (tex_lut_transform == LT_NONE || tex_lut_transform == LT_PM))
            at_mode = 1;
        else
            at_mode = 2;
    }
    pm2_3d_dither(dgl_gl.dither && rg_pm2.bpp == 16);
    fogging = dgl_gl.fog, fog_alpha = 0;
    if (fogging && (recipe == R_BLACK || recipe == R_DARKEN || recipe == R_DARKEN_INV))
        fogging = 0;                    /* (the source's colour is multiplied by ZERO: fog changes nothing) */
    else if (fogging && (recipe == R_MOD || recipe == R_MODINV)) {
        /* GL fogs the source before the blend: S' = f S + (1 - f) F. ZERO, SRC_COLOR under white fog (a lightmap
           pass hazed, as Toy Town's) is dst (1 - f (1 - S)), and ZERO, ONE_MINUS_SRC_COLOR under black fog dst
           (1 - f S): f multiplies the pass's alpha, the chip's fog off. Other fog colours aren't built. */
        const GLfloat *fc = dgl_gl.fog_color;
        if (recipe == R_MOD ? fc[0] >= 0.999f && fc[1] >= 0.999f && fc[2] >= 0.999f
                            : fc[0] <= 0.001f && fc[1] <= 0.001f && fc[2] <= 0.001f)
            fog_alpha = 1;
        else {
            fogging = 0;
            warn_once(15, "fog with a modulating blend not drawn (white fog under ZERO, SRC_COLOR and black under ZERO, "
                          "ONE_MINUS_SRC_COLOR are)");
        }
    }
    pm2_3d_fog(fogging && !fog_alpha,
               ub(dgl_gl.fog_color[0]) << 16 | ub(dgl_gl.fog_color[1]) << 8 | ub(dgl_gl.fog_color[2]));
    dgl_gl.dirty &= ~(DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG | DGL_DIRTY_CLIP);
    valid_ok = 1;
    valid_tex = t0;
}

static int at_pass(float a)
{
    switch (at_func) {
    case GL_LESS: return a < at_ref;
    case GL_LEQUAL: return a <= at_ref;
    case GL_EQUAL: return a == at_ref;
    case GL_NOTEQUAL: return a != at_ref;
    case GL_GREATER: return a > at_ref;
    case GL_GEQUAL: return a >= at_ref;
    case GL_NEVER: return 0;
    default: return 1;
    }
}

/* The alpha test on the texel by the chroma test (TI 5.9.1: Texel0's four components against the bounds, all 8
   bits; the fragment rejected before the localbuffer's write): the bounds on alpha alone, RGB any. Under MODULATE the
   fragment's alpha is At Af with Af flat a piece: the reference divided by Af. -1: the piece fails whole (no texel
   passes); 0: drawn under the test as sent */
static int chroma_for(float af)
{
    float ref = at_ref, r8;
    int lo = 0, hi = 255, mode = 1;
    uint32_t want;
    if (chip_env == PM2_ENV_MODULATE && !env_white) {
        if (af <= 0.0f) {               /* (the fragment's alpha 0 whatever the texel) */
            if (!at_pass(0.0f))
                return -1;
            mode = 0;
        } else
            ref /= af;
    }
    if (mode) {
        r8 = ref * 255.0f;
        switch (at_func) {
        case GL_LESS: hi = (int)ceilf(r8) - 1; break;
        case GL_LEQUAL: hi = (int)floorf(r8); break;
        case GL_GREATER: lo = (int)floorf(r8) + 1; break;
        case GL_GEQUAL: lo = (int)ceilf(r8); break;
        case GL_EQUAL: lo = hi = (int)floorf(r8 + 0.5f); break;
        case GL_NOTEQUAL: lo = hi = (int)floorf(r8 + 0.5f), mode = 2; break;
        default: break;
        }
        if (lo < 0) lo = 0;
        if (hi > 255) hi = 255;
        if (mode == 1 && lo > hi)
            return -1;                  /* (nothing passes) */
        if (mode == 2 && (lo > 255 || hi < 0))
            mode = 0;                   /* (nothing fails) */
        if (mode == 1 && lo == 0 && hi == 255)
            mode = 0;                   /* (everything passes) */
    }
    want = mode ? (uint32_t)mode << 16 | (uint32_t)lo << 8 | (uint32_t)hi : 0;
    if (want != ch_sent) {
        if (mode)
            pm2_3d_chroma(mode, (uint32_t)lo << 24, (uint32_t)hi << 24 | 0xFFFFFFu, 0);
        else
            pm2_3d_chroma(0, 0, 0, 0);
        ch_sent = want;
    }
    return 0;
}

/* ---- A stopped engine ------------------------------------------------------- */

static int recover_left = 3;            /* DGL_PM2_RECOVER=N: the engine's resets allowed (0: a stop ends the program) */
static void chan_flush_drop(void);
static void tex_reset(uint32_t start, uint32_t end);
static void install(void);

static void engine_check(void)
{
    char why[400];
    if (!pm2_dead)
        return;
    DGL_ERR("DGL-ERR pm2: the engine stopped (a bounded wait ran out: InFIFOSpace %lu, FIFODiscon %08lx, DMACount "
            "%08lx, ErrorFlags %08lx); the program ends here. Switch the PC off and on if the card stays so.",
            (unsigned long)pm2_rd(PM2_R0_IN_FIFO_SPACE), (unsigned long)pm2_rd(PM2_R0_FIFO_DISCON),
            (unsigned long)pm2_rd(PM2_R0_DMA_COUNT), (unsigned long)pm2_rd(PM2_R0_ERROR_FLAGS));
    pm2_stop_why(why, sizeof why);
    DGL_ERR("DGL-ERR pm2: at the stop: %s (FIFODiscon bit 31: the GP active)", why);
    if (recover_left > 0 && rg_pm2_recover() == 0) {
        /* (the engine reset and the mode set again: the 3D state sent again, every texture dropped - the front end
           holds their texels, so each is written again when next drawn with; this frame's drawing so far lost) */
        recover_left--;
        chan_flush_drop();
        tex_reset(rg_pm2.heap_off, rg_pm2.heap_end);
        install();
        DGL_ERR("DGL-ERR pm2: going on after the reset (%d more allowed; DGL_PM2_RECOVER=0: end instead)",
                recover_left);
        return;
    }
    exit(3);
}

/* ---- Drawing ---------------------------------------------------------------- */

/* A window-space vertex with GL's colour (floats), before the recipe's change */
typedef struct { float x, y, z, q, u, v, f, r, g, b, a; } wv;

static void chan_flush(void);

/* A new frame for the texture heap's eviction (room): the device swapped (double-buffered) */
static int last_front = -1;
static void frame_tick(void)
{
    if (rg_pm2.front_is_a != last_front)
        last_front = rg_pm2.front_is_a, frame++;
}

static int tb_begin(void)
{
    chan_flush();                       /* (before any state changes: the last draw's kept pieces) */
    if (!dgl_ctx.active || !rg_pm2.active)
        return 0;
    frame_tick();
    engine_check();
    validate();
    return 1;
}

static void tb_end(void) { chan_flush(); }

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

static float clamp01(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

/* (texq.c, main's ab51a70) A vertex whose unit carries q (dgl_gl.tex_proj: glTexCoord4's own): its coordinates
 * divided by it and the 1/w the Delta interpolates the texture by multiplied by it (dgl_texq_fold), as the Savage4's
 * and the TNT2's do. The Delta takes the colour and the fog linear on the screen (gl/docs/backend-interface.md:
 * nothing else moves). By review, as the others; t85 on the card. */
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

/* GL's level and filter for a point of a piece: lambda from the texture coordinates' gradients (GL's rho: the
   longer of the x and y steps, in level 0's texels) */
typedef struct { double s0, sx, sy, t0, tx, ty, q0, qx, qy, x0, y0; int ok; } planes;

static void planes_of(planes *P, const wv *a, const wv *b, const wv *c)
{
    const wv *v[3];
    double x[3], y[3], S[3], T[3], Q[3], area;
    const double W = (double)(1 << cur_x->lvl[0].lw), H = (double)(1 << cur_x->lvl[0].lh);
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

/* The class for lambda: level << 1 | linear */
static int class_of(double lambda)
{
    int level = 0, linear;
    GLenum f;
    if (lambda <= mag_c())
        return cur_mag == GL_LINEAR;
    f = cur_min;
    linear = f == GL_LINEAR || f == GL_LINEAR_MIPMAP_NEAREST || f == GL_LINEAR_MIPMAP_LINEAR;
    if (f == GL_NEAREST_MIPMAP_NEAREST || f == GL_LINEAR_MIPMAP_NEAREST)
        level = lambda <= 0.5 ? 0 : (int)ceil(lambda + 0.5) - 1;
    else if (f == GL_NEAREST_MIPMAP_LINEAR || f == GL_LINEAR_MIPMAP_LINEAR)
        level = (int)floor(lambda + 0.5);       /* (the nearer level: no trilinear) */
    if (level < 0) level = 0;
    if (level >= cur_x->levels) level = cur_x->levels - 1;
    return level << 1 | linear;
}


/* A vertex as sent: the recipe's colour and alpha (al), and GL's alpha (ga, the alpha test's) */
typedef struct { float x, y, z, q, u, v, f, r, g, b, al, ga; } sv;

#define ASTEP (1.0f / 32.0f)            /* flat alpha's slices: within 1/64 of the plane */
#define MAX_SLICES 32

/* p to q at s (screen-space): texture coordinates perspective-correct, the rest linear as the chip's Gouraud */
static void svlerp(sv *o, const sv *p, const sv *q, float s)
{
    const float qp = p->q * (1.0f - s), qq = q->q * s, qs = qp + qq;
#define L(f) o->f = p->f + (q->f - p->f) * s
    L(x); L(y); L(z); L(f); L(r); L(g); L(b); L(al); L(ga);
#undef L
    o->q = qs;
    o->u = qs != 0 ? (p->u * qp + q->u * qq) / qs : p->u + (q->u - p->u) * s;
    o->v = qs != 0 ? (p->v * qp + q->v * qq) / qs : p->v + (q->v - p->v) * s;
}

/* ---- Fill accounting: each chip triangle's pixels on the screen by the chip's state, and the frame's fill-bound
   time at PM2FILL's rates (Mpixels/s, the tualatin 2026-12-13 at 50 MHz; the 83 MHz gains measured likewise):
   [texture: 0 none, 1 16-bit or 32-bit, 2 CI8][blended][depth-tested]. Untextured: z 45.0 / flat 49.4; 16-bit:
   tex-z 15.1 / tex-lin 18.9; CI8: those x 24.0 / 18.9; blended: all 10.6 with depth, blend 14.1 without. A floor:
   texture cache misses (minification), setup and the host aren't in it. DGL-PM2FILL once a second. */
static const double fill_rate50[3][2][2] = { { { 49.4, 45.0 }, { 49.4, 45.0 } }, { { 18.9, 15.1 }, { 14.1, 10.6 } },
                                             { { 24.0, 19.2 }, { 14.1, 10.6 } } };
static const double fill_gain83[3][2][2] = { { { 1.65, 1.65 }, { 1.65, 1.65 } }, { { 1.37, 1.37 }, { 1.42, 1.45 } },
                                             { { 1.55, 1.55 }, { 1.42, 1.45 } } };
static double fill_px[3][2][2];
static double fill_walk;                /* the chip triangles' whole areas: the rasteriser walks off the screen too */

/* (a triangle's area within the screen: clipped to it, Sutherland-Hodgman) */
static double screen_area(const pm2_vertex *t)
{
    float a[9][2], b[9][2];
    int n = 3, m, i, e;
    double s = 0;
    for (i = 0; i < 3; i++) {
        if (!isfinite(t[i].x) || !isfinite(t[i].y))
            return 0;           /* (a vertex at infinity, w near 0: inf/inf at the clip made the second's totals NaN,
                                   NFS II's races on bench E, 2026-12-18; the statistics only) */
        a[i][0] = t[i].x, a[i][1] = t[i].y;
    }
    for (e = 0; e < 4 && n; e++) {
        const int ax = e & 1;
        const float lim = e < 2 ? 0.0f : ax ? (float)rg_pm2.height : (float)rg_pm2.width;
        m = 0;
        for (i = 0; i < n; i++) {
            const float *p = a[i], *q = a[(i + 1) % n];
            const int pin = e < 2 ? p[ax] >= lim : p[ax] <= lim, qin = e < 2 ? q[ax] >= lim : q[ax] <= lim;
            if (pin)
                b[m][0] = p[0], b[m][1] = p[1], m++;
            if (pin != qin && m < 9) {
                const float k = (lim - p[ax]) / (q[ax] - p[ax]);
                b[m][0] = p[0] + (q[0] - p[0]) * k, b[m][1] = p[1] + (q[1] - p[1]) * k, m++;
            }
        }
        memcpy(a, b, sizeof a[0] * (size_t)m), n = m;
    }
    for (i = 1; i + 1 < n; i++)
        s += ((double)a[i][0] - a[0][0]) * ((double)a[i + 1][1] - a[0][1])
             - ((double)a[i + 1][0] - a[0][0]) * ((double)a[i][1] - a[0][1]);
    return fabs(s) * 0.5;
}

/* A convex polygon of sent vertices with one alpha: the alpha test (the host's on ga, or the chroma test's bounds
   for it), then its fan */
static void strip(const sv *p, int n, float al, float ga)
{
    pm2_cuts *cut = &pm2_cut[cut_kind()];
    pm2_vertex t[3];
    const int pm = recipe == R_ADD_PM;  /* (SRC_ALPHA, ONE: the colour times the slice's alpha, sent with alpha 0) */
    const uint32_t a8 = pm ? 0u : ub(al) << 24;
    int i, k;
    if (at_mode == 2 && !at_pass(ga))
        return;
    if (at_mode == 1 && chroma_for(ga) < 0)
        return;
    cut->slices++;
    for (i = 1; i + 1 < n && !pm2_dead; i++) {
        const sv *v[3];
        v[0] = &p[0], v[1] = &p[i], v[2] = &p[i + 1];
        for (k = 0; k < 3; k++) {
            t[k].x = v[k]->x, t[k].y = v[k]->y, t[k].z = v[k]->z, t[k].q = v[k]->q;
            t[k].u = v[k]->u, t[k].v = v[k]->v, t[k].f = v[k]->f;
            t[k].argb = pm ? a8 | ub(v[k]->r * al) << 16 | ub(v[k]->g * al) << 8 | ub(v[k]->b * al)
                           : a8 | ub(v[k]->r) << 16 | ub(v[k]->g) << 8 | ub(v[k]->b);
        }
        {
            /* (PROF=1: the layer's writes of a triangle into the FIFO, "emit" - the HAL's sinc stage; its waits for
               room are fifo's) */
            const int o = PROF_SWITCH(PROF_SINC);
            (void)pm2_tri(&t[0], &t[1], &t[2]);
            PROF_BACK(o);
        }
        pieces++, cut->chip++;
        fill_px[sent_maps ? (sent_maps[sent_level < 0 ? 0 : sent_level].fmt == PM2_TF_CI8 ? 2 : 1) : 0]
               [op_of(recipe) != 0][dgl_gl.depth_test && rg_pm2.depth_bits] += screen_area(t);
        {
            const double w = fabs(((double)t[1].x - t[0].x) * ((double)t[2].y - t[0].y)
                                  - ((double)t[2].x - t[0].x) * ((double)t[1].y - t[0].y)) * 0.5;
            if (isfinite(w))
                fill_walk += w;
        }
    }
}

/* Edge e-f's point where key = L, from its end with the lesser x (then y): the same bits for every slice that
   shares the edge, in this triangle or its neighbour across it (whose vertices come in another order) */
static void cross(sv *o, const sv *t, const float *kv, int e, int f, float L)
{
    const int first = t[e].x < t[f].x || (t[e].x == t[f].x && t[e].y < t[f].y);
    const int a = first ? e : f, b = first ? f : e;
    svlerp(o, &t[a], &t[b], (L - kv[a]) / (kv[b] - kv[a]));
}

/* A triangle drawn with flat alpha (the chip's): sliced along the key (key 1: the sent alpha, which the blend reads;
   2: GL's alpha, for the alpha test alone; 0: neither matters) into strips of at most ASTEP, each with its middle */
static void emit(const sv *t, int key)
{
    /* (a colour blend whose alpha varies by the fog's factor alone (a hazed lightmap pass): slices of 1/16, the
       haze off by 1/32 at most; else 1/32) */
    const float step = fog_alpha && cur_x && (recipe == R_MOD || recipe == R_MODINV) ? 2 * ASTEP : ASTEP;
    float kv[3], kmin, kmax, h;
    int n, j, e;
    if (!key) {
        strip(t, 3, t[0].al, (t[0].ga + t[1].ga + t[2].ga) * (1.0f / 3.0f));
        return;
    }
    for (e = 0; e < 3; e++)
        kv[e] = key == 1 ? t[e].al : t[e].ga;
    kmin = kv[0] < kv[1] ? kv[0] : kv[1], kmin = kv[2] < kmin ? kv[2] : kmin;
    kmax = kv[0] > kv[1] ? kv[0] : kv[1], kmax = kv[2] > kmax ? kv[2] : kmax;
    if (kmax - kmin <= step) {
        const float mid = (kmin + kmax) * 0.5f, other = key == 1 ? (t[0].ga + t[1].ga + t[2].ga) * (1.0f / 3.0f)
                                                                 : (t[0].al + t[1].al + t[2].al) * (1.0f / 3.0f);
        strip(t, 3, key == 1 ? mid : other, key == 1 ? other : mid);
        return;
    }
    n = (int)ceilf((kmax - kmin) / step);
    if (n > MAX_SLICES)
        n = MAX_SLICES;
    h = (kmax - kmin) / (float)n;
    for (j = 0; j < n; j++) {
        const float lo = kmin + (float)j * h, hi = j == n - 1 ? kmax : kmin + (float)(j + 1) * h;
        sv poly[9];
        float osum = 0;
        int m = 0, i;
        for (e = 0; e < 3; e++) {
            const int f = e == 2 ? 0 : e + 1;
            const float ka = kv[e], kb = kv[f];
            if (ka >= lo && ka <= hi)
                poly[m++] = t[e];
            if (ka < kb) {
                if (lo > ka && lo < kb) cross(&poly[m++], t, kv, e, f, lo);
                if (hi > ka && hi < kb) cross(&poly[m++], t, kv, e, f, hi);
            } else if (ka > kb) {
                if (hi < ka && hi > kb) cross(&poly[m++], t, kv, e, f, hi);
                if (lo < ka && lo > kb) cross(&poly[m++], t, kv, e, f, lo);
            }
        }
        if (m < 3)
            continue;
        for (i = 0; i < m; i++)
            osum += key == 1 ? poly[i].ga : poly[i].al;
        osum /= (float)m;
        strip(poly, m, key == 1 ? (lo + hi) * 0.5f : osum, key == 1 ? osum : (lo + hi) * 0.5f);
    }
}

static float lum_f(float r, float g, float b) { return r * (77.0f / 256) + g * (151.0f / 256) + b * (28.0f / 256); }

/* The recipe's colour and alpha for a vertex (chan: the channel drawn, 0-2, or -1 all; untex: a colour recipe's
   pass of the vertices' colour alone) */
static void sent_of(const wv *w, int chan, int untex, sv *o)
{
    float r = w->r, g = w->g, b = w->b, al = w->a;
    const float ck = chan == 0 ? r : chan == 1 ? g : chan == 2 ? b : lum_f(r, g, b);
    const int tex = cur_x && !untex;
    switch (recipe) {
    case R_BLACK: r = g = b = 0; break;
    case R_ADD:
        if (env_white) r = g = b = 1;
        al = 0;
        break;
    case R_ADD_PM:                      /* (premultiplied by the slice's alpha in strip(); a texture with alpha
                                         * from its premultiplied copy; REPLACE: the vertices' alpha doesn't count) */
        if (env_white)
            r = g = b = 1, al = 1;
        break;
    case R_DARKEN:
        if (env_white) al = 1;
        r = g = b = 0;
        break;
    case R_DARKEN_INV: r = g = b = 0, al = 1 - al; break;
    case R_84_INV: al = 1 - al; break;
    /* the colour recipes, a channel a pass (through the write masks): ZERO, SRC_COLOR as 84 with a black source of
       alpha 1 - S (the texel's through the LUT); ZERO, ONE_MINUS_SRC_COLOR with alpha S; ONE, ONE_MINUS_SRC_COLOR as 81
       with alpha S (the LUT's texel S in every channel and alpha) */
    case R_MOD:
        r = g = b = 0;
        al = tex ? 1.0f : 1.0f - ck;
        if (fog_alpha)
            al *= w->f;                 /* (white fog: dst (1 - f (1 - S))) */
        break;
    case R_MODINV:
        r = g = b = 0;
        al = tex && env_white ? 1.0f : ck;
        if (fog_alpha)
            al *= w->f;                 /* (black fog: dst (1 - f S)) */
        break;
    case R_SCREEN:
        if (tex && env_white)
            r = g = b = 1, al = 1;
        else
            al = ck;
        break;
    default: break;
    }
    o->x = w->x, o->y = w->y, o->z = w->z, o->q = w->q, o->u = w->u, o->v = w->v, o->f = w->f;
    o->r = r, o->g = g, o->b = b, o->al = al, o->ga = w->a;
}

static int cut_kind(void) { return chan_recipe ? 1 : al_key ? 2 : 0; }

static void pass(const wv *a, const wv *b, const wv *c, int chan, int untex)
{
    pm2_cut[cut_kind()].passes++;
    sv t[3];
    sent_of(a, chan, untex, &t[0]), sent_of(b, chan, untex, &t[1]), sent_of(c, chan, untex, &t[2]);
    emit(t, al_key ? 1 : at_mode == 1 || at_mode == 2 ? 2 : 0);
}

/* The colour recipes: one pass where the source is grey (a grey texture, or none, and grey vertices or REPLACE),
   else a pass a channel through the SGRAM's write masks (TI 5.10.7); ZERO, SRC_COLOR of a texture under coloured
   vertices (MODULATE) a second pass a channel for the vertices' colour (dst Tk Ck). A draw's pieces are kept
   (cb) and drawn a pass at a time, so a pass's mask and texture are sent once for the lot, not once a piece:
   the passes' products commute (as ONE, ONE_MINUS_SRC_COLOR's do), so the order is GL's result. Where depth or
   stencil is written each piece is drawn whole first (only its last pass writes, so every pass sees what the
   first did, and a later piece the earlier one's depth). */
#define CBATCH 128
static struct { wv v[3]; int cls; } cb[CBATCH];
static int ncb;

static void chan_flush_drop(void) { ncb = 0; }      /* (a stopped engine's kept pieces: lost with the frame) */

static void chan_flush(void)
{
    static const uint32_t bits16[3] = { 0xF800u, 0x07E0u, 0x001Fu };
    static const uint32_t bits32[3] = { 0x00FF0000u, 0x0000FF00u, 0x000000FFu };
    const uint32_t mask = write_mask();
    int list[6][2], np = 0, i, j, k, grey_v = 1, white = 1;
    if (!ncb)
        return;
    for (j = 0; j < ncb; j++)
        for (i = 0; i < 3; i++) {
            const wv *w = &cb[j].v[i];
            grey_v &= fabsf(w->r - w->g) < 1.0f / 512 && fabsf(w->g - w->b) < 1.0f / 512;
            white &= w->r > 1 - 1.0f / 512 && w->g > 1 - 1.0f / 512 && w->b > 1 - 1.0f / 512;
        }
    if (cur_x && env_white)
        grey_v = white = 1;             /* (REPLACE: the vertices' colour doesn't count) */
    if (lum_only || (grey_v && (!cur_x || tex_grey))) {
        list[np][0] = -1, list[np++][1] = 0;
        if (recipe == R_MOD && cur_x && !white)
            list[np][0] = -1, list[np++][1] = 1;
    } else
        for (k = 0; k < 3; k++) {
            if (!(mask & (rg_pm2.bpp == 32 ? bits32[k] : bits16[k])))
                continue;               /* (a channel GL's colour mask leaves) */
            list[np][0] = k, list[np++][1] = 0;
            if (recipe == R_MOD && cur_x && !white)
                list[np][0] = k, list[np++][1] = 1;
        }
    for (i = 0; i < np && !pm2_dead; i++) {
        const int chan = list[i][0], untex = list[i][1], last = i == np - 1;
        if (chan >= 0)
            pm2_3d_write_mask(rg_pm2.bpp == 32 ? bits32[chan] : bits16[chan] * 0x00010001u);
        if (writes_on && np > 1) {
            if (dgl_gl.depth_test && rg_pm2.depth_bits)
                pm2_3d_depth(1, cf_of(dgl_gl.depth_func), last && dgl_gl.depth_mask);
            if (dgl_gl.stencil_test && z15)
                pm2_3d_stencil_masks((int)(dgl_gl.stencil_mask & 1u), last && (dgl_gl.stencil_writemask & 1u));
        }
        if (cur_x && untex && sent_maps) {
            pm2_3d_texture(NULL);
            sent_maps = NULL;
        } else if (cur_x && !untex) {
            cur_maps = tex_grey || chan < 0 ? cur_maps : cur_x->chan[chan];
            if (cur_x->chans == CH_PAL && chan >= 0)
                lut_load_pal(cur_x, chan, tex_lut_transform);     /* (the palette's channel for this pass) */
        }
        for (j = 0; j < ncb && !pm2_dead; j++) {
            if (cur_x && !untex) {
                if (cb[j].cls >= 0)
                    cur_level = cb[j].cls >> 1, cur_linear = cb[j].cls & 1;
                send_texture(cur_level, cur_linear);
            }
            pass(&cb[j].v[0], &cb[j].v[1], &cb[j].v[2], chan, untex);
        }
        chan_draws++;
    }
    if (np && list[0][0] >= 0)
        pm2_3d_write_mask(rg_pm2.bpp == 16 ? mask * 0x00010001u : mask);
    ncb = 0;
}

/* One piece: its class (level, filter) decided, then drawn by the recipe */
static void draw_piece(const wv *a, const wv *b, const wv *c, int cls)
{
    pm2_cut[cut_kind()].cls++;
    if (at_mode == 3)
        return;
    if (chan_recipe) {
        if (ncb == CBATCH)
            chan_flush();
        cb[ncb].v[0] = *a, cb[ncb].v[1] = *b, cb[ncb].v[2] = *c, cb[ncb].cls = cur_x ? cls : -1;
        ncb++;
        if (writes_on)
            chan_flush();
        return;
    }
    if (cur_x && cls >= 0)
        cur_level = cls >> 1, cur_linear = cls & 1;
    if (cur_x)
        send_texture(cur_level, cur_linear);
    pass(a, b, c, -1, 0);
}


/* p to q at s (screen-space): texture coordinates perspective-correct, the rest linear as the chip's Gouraud */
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

/* Where along p to q (from p) GL's lambda is L: rho squared against 4^(L - bias) by bisection (lambda along an edge
   is far from linear under perspective: a receding floor's runs from 3 to 12 over a third of its height) */
static float lod_cross(const planes *P, const wv *p, const wv *q, double L)
{
    const double target = exp2(2.0 * (L - lod_bias));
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

/* A triangle drawn a class (level, filter) at a time: cut where GL's lambda crosses a class boundary, found along
   each edge (lod_cross) and joined straight across (for a plane under perspective the boundaries are nearly
   straight), each slice drawn with its middle's class. Edges cut from their end with the lesser x (then y), as
   emit's slices, so a neighbour cuts a shared edge at the same bits. A slice a class, instead of the four-way splits
   four deep the first runs had (Toy Town's base pass: 7.6 pieces a triangle, pm2town). DGL_PM2_SPLIT=0: one class a
   triangle, its centroid's. */
static void piece(const wv *a, const wv *b, const wv *c, int depth)
{
    const wv *t[3];
    planes P;
    double lam[3], lo, hi, cuts[MAX_LEVELS + 2];
    int ncut = 0, k, e, cl[3];
    (void)depth;
    if (!cur_x) {
        draw_piece(a, b, c, -1);
        return;
    }
    if (cur_x->levels == 1 && cur_min == cur_mag) {
        draw_piece(a, b, c, cur_mag == GL_LINEAR);
        return;
    }
    planes_of(&P, a, b, c);
    if (!split_depth) {
        double l = lambda_at(&P, (a->x + b->x + c->x) / 3.0, (a->y + b->y + c->y) / 3.0);
        if (lod_far) {
            const double la = lambda_at(&P, a->x, a->y), lb = lambda_at(&P, b->x, b->y), lc = lambda_at(&P, c->x, c->y);
            l = la > l ? la : l, l = lb > l ? lb : l, l = lc > l ? lc : l;
        }
        draw_piece(a, b, c, class_of(l));
        return;
    }
    t[0] = a, t[1] = b, t[2] = c;
    for (k = 0; k < 3; k++) {
        lam[k] = lambda_at(&P, t[k]->x, t[k]->y);
        if (lam[k] < -2) lam[k] = -2;
        if (lam[k] > MAX_LEVELS + 1) lam[k] = MAX_LEVELS + 1;
        cl[k] = class_of(lam[k]);
    }
    if (cl[0] == cl[1] && cl[0] == cl[2]) {
        draw_piece(a, b, c, cl[0]);
        return;
    }
    lo = lam[0] < lam[1] ? lam[0] : lam[1], lo = lam[2] < lo ? lam[2] : lo;
    hi = lam[0] > lam[1] ? lam[0] : lam[1], hi = lam[2] > hi ? lam[2] : hi;
    /* (where the class can change: the switch from magnification, and each level's boundary) */
    {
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
            for (i = 1; i + 1 < m && !pm2_dead; i++)
                draw_piece(&poly[0], &poly[i], &poly[i + 1], cls);
        }
    }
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
    return dgl_gl.offset_factor * m + dgl_gl.offset_units / (z15 ? 32768.0 : 65536.0);
}

/* A polygon already projected: area, cull, offset, then its fan's triangles as pieces */
static void send_poly(wv *v, int n)
{
    double area2 = 0;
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
    PROF_SWITCH(PROF_D_SETUP);
    for (i = 1; i + 1 < n && !pm2_dead; i++)
        piece(&v[0], &v[i], &v[i + 1], 0), pm2_cut[cut_kind()].roots++;
    tris += (unsigned)(n - 2);
}

static void draw_triangle(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov)
{
    PROF_SCOPE(PROF_D_PROJ);
    dgl_cvtx in[3], out[9];
    wv v[9];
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

static void cmid(dgl_cvtx *o, const dgl_cvtx *a, const dgl_cvtx *b)
{
#define M(f) o->f = (a->f + b->f) * 0.5f
    M(x); M(y); M(z); M(w); M(r); M(g); M(b); M(a); M(s); M(t); M(s1); M(t1); M(eye_d);
    if (dgl_gl.tex_proj) {                      /* (texq.c: units with q, project_q's) */
        M(tr); M(tr1); M(q); M(q1);
    }
#undef M
}

/* Fog: a factor per vertex, which the chip (or a colour blend's slices) takes linear in screen space where GL's is
   linear in the eye's space. Split in clip space where that would be off by more than 1/32 somewhere: along an edge
   from w to r w with the factor changing by d, screen-linear is off by at most d (sqrt r - 1) / (sqrt r + 1). (The
   TNT2's and SiS's split wherever the factor changed by a tenth: Toy Town's far cells, whose w hardly changes across
   a triangle, 1.55 triangles each for nothing, pm2town.) */
static void fog_split(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov, int depth)
{
    float fa, fb, fc, lo, hi;
    dgl_cvtx ab, bc, ca;
    if (depth >= 3) {
        pm2_cut[cut_kind()].fog_tris++;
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
        /* (fog folded into a colour blend's alpha times the vertices' colour (fog_alpha, the colour not the same at
           every corner): a product of two planes the slices take as one, so the tenth's splits as before) */
        const int product = fog_alpha && (a->r != b->r || a->r != c->r || a->g != b->g || a->g != c->g
                                          || a->b != b->b || a->b != c->b);
        if (product ? hi - lo <= 0.1f : (hi - lo) * (sr - 1.0f) <= (sr + 1.0f) * (1.0f / 32.0f))
            hi = lo;                    /* (off by 1/32 at most: drawn whole) */
    }
    if (hi - lo <= 0.0f) {
        pm2_cut[cut_kind()].fog_tris++;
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
    pm2_cut[cut_kind()].tris_in++;
    if (!fogging)
        pm2_cut[cut_kind()].fog_tris++;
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
            return;                     /* (a vertex not finite: the whole polygon dropped) */
        for (i = 1; i + 1 < n; i++)
            tb_triangle(&v[0], &v[i], &v[i + 1], prov);
        return;
    }
    dgl_prims.tris_in += (unsigned)(n - 2);
    pm2_cut[cut_kind()].tris_in += (uint32_t)(n - 2), pm2_cut[cut_kind()].fog_tris += (uint32_t)(n - 2);
    for (i = 0; i < n; i++)
        project(&v[i], &w[i], flat ? prov : &v[i]);
    send_poly(w, n);
    dgl_prims.seqs++;
}

static void quad_of(wv *q)
{
    if (skip_all)
        return;
    piece(&q[0], &q[1], &q[2], 0);
    piece(&q[0], &q[2], &q[3], 0);
}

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
    quad_of(q);
    lines_++;
}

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
    const char *e = getenv("DGL_PM2_SPLIT"), *m = getenv("DGL_PM2_MODULATE"), *zp = getenv("DGL_PM2_ZPATCH");
    static int recover_read;
    if (!recover_read) {                /* (once a program: install runs again after a recovery) */
        const char *r = getenv("DGL_PM2_RECOVER");
        recover_read = 1;
        if (r && *r)
            recover_left = atoi(r);
    }
    valid_ok = 0;
    lut_sig = 0xFFFFFFFFu;
    if (e && *e >= '0' && *e <= '4')
        split_depth = *e - '0';
    lum_only = m && !strcmp(m, "lum");
    pal_force = !(getenv("DGL_PM2_PAL") && *getenv("DGL_PM2_PAL") == '0');
    /* DGL_PM2_DRAWN=0: texture memory short, a Sync (as before 2026-12-14) rather than a wait for the oldest frame's
       drawn fence (the device's frames_done counts frames shown then, too) */
    reap_wait = !(getenv("DGL_PM2_DRAWN") && *getenv("DGL_PM2_DRAWN") == '0');
    guard_ndc = getenv("DGL_PM2_GUARD") && atof(getenv("DGL_PM2_GUARD")) >= 1.0 ? (float)atof(getenv("DGL_PM2_GUARD"))
                                                                          : 1.01f;
    grey_ci8 = !(getenv("DGL_PM2_GREYCI8") && *getenv("DGL_PM2_GREYCI8") == '0');
    shared_ci8 = !(getenv("DGL_PM2_SHARED") && *getenv("DGL_PM2_SHARED") == '0');
    lod_user_bias = getenv("DGL_PM2_LODBIAS") ? (float)atof(getenv("DGL_PM2_LODBIAS")) : 0.0f;
    lod_far = getenv("DGL_PM2_LOD") && !strcmp(getenv("DGL_PM2_LOD"), "far");
    pm2_3d_lb_patch = zp && *zp == '1';     /* (the localbuffer patched: PM2FILL's z-patch cases say whether it pays) */
    if (pm2_3d_begin() != 0)
        warn_once(5, "the 3D state couldn't be sent: nothing will be drawn");
    dgl_sink.begin = tb_begin;
    dgl_sink.triangle = tb_triangle;
    dgl_sink.fast = tb_fast;
    dgl_sink.polygon = tb_polygon;
    dgl_sink.line = tb_line;
    dgl_sink.point = tb_point;
    dgl_sink.end = tb_end;
}

/* Clears: block fills of the drawn buffer and the localbuffer in the scissor, under the 3D state, through the write
   masks (the colour mask's bits; the depth's 15 or 16 bits and the stencil's bit 15 apart) */
static void clear(GLbitfield mask)
{
    int c[4], colour, depth, stencil;
    const GLfloat *k = dgl_gl.clear_color;
    uint32_t pixel, zmask = 0, z = 0;
    chan_flush();
    if (!dgl_ctx.active || !rg_pm2.active)
        return;
    frame_tick();
    if (!rg_pm2.double_buffer && (mask & GL_DEPTH_BUFFER_BIT))
        frame++;                        /* (single-buffered: a depth clear starts a frame) */
    engine_check();
    validate();                         /* (the target: the buffer GL draws into) */
    scissor(0, c);
    if (c[2] <= c[0] || c[3] <= c[1])
        return;
    colour = (mask & GL_COLOR_BUFFER_BIT) && write_mask() != 0;
    if (rg_pm2.bpp == 8) {              /* (the device's 2D fill: no 3D at 8 bits) */
        if (colour && rg_pm2_device.fill)
            rg_pm2_device.fill(c[0], c[1], c[2] - c[0], c[3] - c[1], (ub(k[0]) >> 5) << 5 | (ub(k[1]) >> 5) << 2 |
                               (ub(k[2]) >> 6));
        return;
    }
    depth = rg_pm2.depth_bits && (mask & GL_DEPTH_BUFFER_BIT) && dgl_gl.depth_mask;
    stencil = z15 && (mask & GL_STENCIL_BUFFER_BIT) && (dgl_gl.stencil_writemask & 1u);
    pixel = rg_pm2.bpp == 32 ? ub(k[3]) << 24 | ub(k[0]) << 16 | ub(k[1]) << 8 | ub(k[2])
          : (ub(k[0]) >> 3) << 11 | (ub(k[1]) >> 2) << 5 | (ub(k[2]) >> 3);
    if (depth) {
        const double d = dgl_gl.clear_depth < 0 ? 0 : dgl_gl.clear_depth > 1 ? 1 : dgl_gl.clear_depth;
        const double scale = z15 ? 32768.0 : 65536.0, top = z15 ? 32767.0 : 65535.0;
        const double zz = floor(d * scale);
        z = (uint32_t)(zz > top ? top : zz);
        zmask = z15 ? 0x7FFFu : 0xFFFFu;
    }
    if (stencil) {
        z |= ((uint32_t)dgl_gl.clear_stencil & 1u) << 15;
        zmask |= 0x8000u;
    }
    pm2_3d_clear_rect(c[0], c[1], c[2], c[3], colour, pixel, write_mask(), depth || stencil, z, zmask);
}

static void caps(dgl_caps *c)
{
    memset(c, 0, sizeof *c);
    c->renderer = "Permedia 2";
    c->texture_units = 1;
    c->sub_narrow = 0;
    c->max_texture_size = 1 << MAX_LOG2;
    c->q_rhw = 1;                               /* (texq.c: q in the Delta's 1/w, project_q) */
}

static MGA_NOINLINE void synced(void) { dgl_vram_sync_done(); }  /* (out of line: synced_win's, below, calls it) */

static int tex_sub(dgl_texture *t, int level, int x, int y, int w, int h)
{
    (void)t, (void)level, (void)x, (void)y, (void)w, (void)h;
    return 0;                                   /* (made again whole at its next use) */
}

static void tex_free(dgl_texture *t) { chan_flush(); tex_drop(t); }

static int tex_info(const dgl_texture *t, int rgba[4])
{
    const xtex *x = (const xtex *)t->be;
    if (!x)
        return 0;
    switch (x->lvl[0].fmt) {
    case PM2_TF_565: rgba[0] = 5, rgba[1] = 6, rgba[2] = 5, rgba[3] = 0; break;
    case PM2_TF_5551: rgba[0] = rgba[1] = rgba[2] = 5, rgba[3] = 1; break;
    case PM2_TF_4444: rgba[0] = rgba[1] = rgba[2] = rgba[3] = 4; break;
    default: rgba[0] = rgba[1] = rgba[2] = rgba[3] = 8; break;
    }
    return 1;
}

static void tex_reset(uint32_t start, uint32_t end)
{
    int i, n = dgl_texture_count();
    dgl_texture *t;
    valid_ok = 0;
    lut_sig = 0xFFFFFFFFu;
    for (i = 0; i < n; i++)
        if ((t = dgl_texture_nth(i)) && t->be) {
            free(((xtex *)t->be)->pal);
            free(t->be);
            t->be = NULL;
        }
    gtab_reset();
    dgl_vram_init(start, end);
}

static void stats(dgl_be_stats *s)
{
    memset(s, 0, sizeof *s);
    s->tris_offloaded = tris;
    s->mem_used = dgl_vram_used();
    (void)lines_, (void)points_;
    {
        /* (DGL-STAT's once a second: the heap's traffic since then) */
        static uint32_t t_last, f0, u0, k0, e0, c0, l0, p0;
        const uint32_t now = sys_time_us();
        if (now - t_last >= 900000u) {
            static uint32_t pc0;
            static uint32_t sy0, rw0;
            DGL_ERR("DGL-PM2TEX frames=%lu uploads=%lu upload_kb=%lu evictions=%lu syncs=%lu reap_waits=%lu "
                    "colour_passes=%lu lum_falls=%lu pal_copies=%lu pieces=%lu shared=%u/256 shared_levels=%lu "
                    "(not %lu) (since the last)",
                    (unsigned long)(frame - f0),
                    (unsigned long)(uploads_ - u0), (unsigned long)(upload_kb - k0), (unsigned long)(evicts_ - e0),
                    (unsigned long)(tex_syncs - sy0), (unsigned long)(reap_waits - rw0),
                    (unsigned long)(chan_draws - c0), (unsigned long)(lum_falls - l0),
                    (unsigned long)(pal_copies - pc0), (unsigned long)(pieces - p0), gtab_n,
                    (unsigned long)gtab_levels, (unsigned long)gtab_misses);
            t_last = now, f0 = frame, u0 = uploads_, k0 = upload_kb, e0 = evicts_, c0 = chan_draws, l0 = lum_falls;
            pc0 = pal_copies, sy0 = tex_syncs, rw0 = reap_waits;
            {
                /* (the pixels and the fill-bound time a frame, against the time a frame took) */
                static double was[3][2][2], walk_was;
                static uint32_t f_was, t_was;
                double ms = 0, ms83 = 0, mpx = 0;
                int a2, b2, c2;
                const uint32_t nf = frame - f_was;
                for (a2 = 0; a2 < 3; a2++)
                    for (b2 = 0; b2 < 2; b2++)
                        for (c2 = 0; c2 < 2; c2++) {
                            const double px = fill_px[a2][b2][c2] - was[a2][b2][c2];
                            ms += px / (fill_rate50[a2][b2][c2] * 1000.0), mpx += px / 1e6;
                            ms83 += px / (fill_rate50[a2][b2][c2] * fill_gain83[a2][b2][c2] * 1000.0);
                        }
                if (nf && t_was)
                    DGL_ERR("DGL-PM2FILL frames=%lu mpix=%.2f a frame %.0f K px (%.2f screens), fill-bound %.1f ms at 50 MHz "
                            "(%.1f at 83); took %.1f ms: untextured %.0f K, textured %.0f K (blended %.0f K), CI8 %.0f K "
                            "(blended %.0f K); walked=%.0fK", (unsigned long)nf, mpx, mpx * 1000.0 / nf,
                            mpx * 1e6 / nf / ((double)rg_pm2.width * rg_pm2.height), ms / nf,
                            ms83 / nf, (double)(now - t_was) / 1000.0 / nf,
                            (fill_px[0][0][0] + fill_px[0][0][1] + fill_px[0][1][0] + fill_px[0][1][1] - was[0][0][0]
                             - was[0][0][1] - was[0][1][0] - was[0][1][1]) / 1000.0 / nf,
                            (fill_px[1][0][0] + fill_px[1][0][1] + fill_px[1][1][0] + fill_px[1][1][1] - was[1][0][0]
                             - was[1][0][1] - was[1][1][0] - was[1][1][1]) / 1000.0 / nf,
                            (fill_px[1][1][0] + fill_px[1][1][1] - was[1][1][0] - was[1][1][1]) / 1000.0 / nf,
                            (fill_px[2][0][0] + fill_px[2][0][1] + fill_px[2][1][0] + fill_px[2][1][1] - was[2][0][0]
                             - was[2][0][1] - was[2][1][0] - was[2][1][1]) / 1000.0 / nf,
                            (fill_px[2][1][0] + fill_px[2][1][1] - was[2][1][0] - was[2][1][1]) / 1000.0 / nf,
                            (fill_walk - walk_was) / 1000.0 / nf);
                memcpy(was, fill_px, sizeof was);
                walk_was = fill_walk;
                f_was = frame, t_was = now;
            }
            p0 = pieces;
            {
                static const char *const kind[3] = { "plain", "colour", "alpha" };
                static pm2_cuts was[3];
                int g;
                for (g = 0; g < 3; g++)
                    if (pm2_cut[g].chip != was[g].chip)
                        DGL_ERR("DGL-PM2CUT %s tris=%lu fog_tris=%lu roots=%lu levels=%lu passes=%lu slices=%lu "
                                "chip=%lu (since the last)", kind[g],
                                (unsigned long)(pm2_cut[g].tris_in - was[g].tris_in),
                                (unsigned long)(pm2_cut[g].fog_tris - was[g].fog_tris),
                                (unsigned long)(pm2_cut[g].roots - was[g].roots),
                                (unsigned long)(pm2_cut[g].cls - was[g].cls),
                                (unsigned long)(pm2_cut[g].passes - was[g].passes),
                                (unsigned long)(pm2_cut[g].slices - was[g].slices),
                                (unsigned long)(pm2_cut[g].chip - was[g].chip));
                memcpy(was, pm2_cut, sizeof was);
            }
        }
    }
}

/* (D10) The window's depths, GL's rows up (glReadPixels of GL_DEPTH_COMPONENT, depth copies: conform t80): the
   localbuffer at the device's z_off, linear, rows top down at the colour buffers' pitch in pixels, two bytes a pixel;
   Z16 read back over 65535 (the chip's z x 65536, clamped), or with the one-bit stencil Z15 (bits 0-14) over 32767.
   Read through the aperture after a sync. DGL_COLD: after the drawing code, which keeps its addresses */
static DGL_COLD void read_depth(int x, int y, int w, int h, float *out)
{
    const int z15 = rg_pm2.stencil_bits != 0;
    const uint32_t pitch = (uint32_t)rg_pm2.pitch_px * 2u;
    uint32_t zmax = z15 ? 0x7FFFu : 0xFFFFu;
    int r, c;
    if (pm2_3d_lb_patch)
        warn_once(25, "depths read back from a patched localbuffer (DGL_PM2_ZPATCH): read as linear, wrong");
    __asm__("" : "+r"(zmax));                   /* (no floating-point constants in this file's hot text) */
    dgl_sync();
    for (r = 0; r < h; r++) {
        const int sy = rg_pm2.height - 1 - (y + r);
        const volatile uint16_t *row = NULL;
        if ((r & 15) == 15)
            dgl_yield_maybe(0);
        if (rg_pm2.depth_bits && sy >= 0 && sy < rg_pm2.height)
            row = (const volatile uint16_t *)(pm2.fb + rg_pm2.z_off + (uint32_t)sy * pitch);
        for (c = 0; c < w; c++) {
            const int sx = x + c;
            float v = 0;
            if (row && sx >= 0 && sx < rg_pm2.width)
                v = (float)((double)(row[sx] & zmax) / (double)zmax);
            out[(size_t)r * (size_t)w + (size_t)c] = v;
        }
    }
}

/* (the back end's name in the cold data, mga/types.h: "3dlabs" in .text, longer than the name it had, would have
 * moved the code after it) */
/* GL_DGL_texture_env_exact (backend.h's env_exact): the one unit's environment on the chip's (validate): MODULATE and
 * DECAL exact; REPLACE as COPY, the texel whole (PM2TRI; test_pm2be's model), so exact only for a texture with colour
 * and alpha: an alpha texture's colour is its copy's white (GL: the fragment's), an RGB or luminance texture's alpha
 * its 1 (GL: the fragment's); GL_BLEND as GL_MODULATE (said there). Blending's recipes, which change the environment
 * further where the chip has no such blend, are blending's (not this answer's). */
static DGL_COLD int env_exact(int unit)
{
    const dgl_texture *t = dgl_unit_texture(unit);
    const GLenum env = dgl_tex_env(unit)->mode;
    const int ifc = t ? t->level[0].ifc : DGL_IF_RGBA;
    if (env == GL_REPLACE)
        return ifc != DGL_IF_ALPHA && ifc != DGL_IF_RGB && ifc != DGL_IF_LUMINANCE;
    return env == GL_MODULATE || env == GL_DECAL;
}

/* The device's sync completed (rg_open's on_sync), in a GLOS window that presents (W5: the Permedia 2's window table,
   hal/src/rg/pm2_glwin.c; RetroGPU's docs/glwin-w5.md): a take of the engine by GLOS since (a session, a mode set)
   answered first, as engine_check answers the engine's reset - every texture's copy dropped and the 3D state sent
   again before anything more is drawn: the take copied none of the window's blocks, and the texel LUT and the engine's
   registers went with it. The window's swap syncs at once after such a take, so the next frame draws whole. Cold:
   the table's pointer is all that changed of the drawing paths. */
static DGL_COLD void synced_win(void)
{
    if (rg_pm2_glwin_blocks_lost()) {
        chan_flush_drop();
        tex_reset(rg_pm2.heap_off, rg_pm2.heap_end);
        install();
    }
    synced();
}

static const char labs3d_name[] MGA_COLD_DATA = "3dlabs";

const dgl_backend dgl_pm2_backend = {
    .name = labs3d_name,
    .env_exact = env_exact,
    .dev = &rg_pm2_device,
    .caps = caps,
    .install = install,
    .clear = clear,
    .synced = synced_win,                       /* (a GLOS window's take answered: W5) */
    .tex_sub = tex_sub,
    .tex_free = tex_free,
    .tex_info = tex_info,
    .tex_reset = tex_reset,
    .tex_store = tex_store,
    .tex_change = NULL,
    .stats = stats,
    .read_depth = read_depth,
};
