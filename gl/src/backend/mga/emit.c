/* emit.c - from the vertex stream to the drawing engine (FR-TS-1..3).
 *
 * begin() validates dirty state into registers: DWGCTL (depth), ALPHACTRL
 * (blend, alpha test), MACCESS fog enable, FOGCOL, PLNWT (colour mask) and
 * the scissor. Each triangle is clipped (near/far and a guard band),
 * projected to 1/16-pixel screen coordinates, culled, and handed to the
 * HAL's setup_triangle. Lines and points become screen-space quads. */
#include "../../gl/gl_state.h"
#include "../../gl/gl_draw.h"
#include "../../gl/gl_tex.h"
#include "../../dgl/dgl.h"
#include "mga_be.h"
#include "mga/fp.h"
#include "mga/tex.h"
#include "mga/mmio.h"
#include "mga/regs_mga.h"
#include "mga/setup.h"
#include "mga/warp.h"
#include "mga/x87math.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>


static mga_tri_ctx tctx;
static mga_texstate tstate, tstate1;  /* hardware maps 0 and 1 */
static int textured;                  /* 0 none, 1 the bound texture, 2 the white texture (fog) */
static int dual;                      /* G400: both maps in use (MGA_S_TEX2) */
static int map0_unit;                 /* the GL unit whose coordinates feed map 0 */
static int map1_copy;                 /* map 1 repeats map 0 (a one-texture combiner mode needing dualtex) */
static float tex_scale_s = 1, tex_scale_t = 1;   /* logical / stored size (small textures are widened to 8) */
static float tex_scale_s1 = 1, tex_scale_t1 = 1;
/* Silicon experiments (docs/silicon-experiments.md): DGL_COMBINER=1 draws
 * every environment with the G400's combiner, the legacy modulate off (as
 * Mesa does); DGL_TC2_EXTRA=hex ORs bits into every TEXCTL2 (bit 15, which
 * the Linux and X.org drivers always set on the G400). */
static int force_combiner;
static uint32_t tc2_extra;
/* DGL_GUARD_PX: how far from the viewport's centre screen coordinates may
 * reach before triangles are clipped (default 2000, the setup's range);
 * smaller clips more but keeps edge and texture gradients shorter. Edges
 * stay within 4000 pixels, which the HAL fits into the G200's 18-bit AR
 * fields (up to 8191; RetroGPU's docs/loop-c-results.md). */
static float guard_px = 2000.0f;
static int skip_all;                  /* depth or alpha function NEVER, or no context */
static float tri_offset;              /* glPolygonOffset for the triangle being drawn (depth steps) */
static float guard_x, guard_y;
/* The G200 and the G400 family: triangles set up by the chip's WARP engine from the projected vertices (fog's slices
 * and the quads of lines and points too: draw_projected; RetroGPU's docs/g400-warp.md, docs/g200-warp.md). The CPU's
 * setup_triangle draws them with DGL_WARP=0, in a GLOS window (rg_mga_cpu_setup) and after the WARP fails (t87 checks
 * both ways with two maps of different sizes, triangles that draw no row among them). */
static int warp_on;                   /* asked for, on a chip with a WARP */
static int warp_now;                  /* the current state draws through the WARP */
static int warp_since_cpu;            /* WARP triangles since setup_triangle's last: its shadows are stale */

/* ---- State validation --------------------------------------------------- */
static uint32_t zmode_for(GLenum f)
{
    switch (f) {
    case GL_LESS:     return DWG_ZMODE_ZLT;
    case GL_EQUAL:    return DWG_ZMODE_ZE;
    case GL_LEQUAL:   return DWG_ZMODE_ZLTE;
    case GL_GREATER:  return DWG_ZMODE_ZGT;
    case GL_NOTEQUAL: return DWG_ZMODE_ZNE;
    case GL_GEQUAL:   return DWG_ZMODE_ZGTE;
    default:          return DWG_ZMODE_NOZCMP;       /* ALWAYS */
    }
}

static uint32_t src_factor(GLenum f)
{
    switch (f) {
    case GL_ZERO: return BLEND_ZERO;
    case GL_DST_COLOR: return BLEND_DST_COLOR;
    case GL_ONE_MINUS_DST_COLOR: return BLEND_ONE_MINUS_DST_COLOR;
    case GL_SRC_ALPHA: return BLEND_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return BLEND_ONE_MINUS_SRC_ALPHA;
    case GL_DST_ALPHA: return BLEND_DST_ALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return BLEND_ONE_MINUS_DST_ALPHA;
    case GL_SRC_ALPHA_SATURATE: return BLEND_SRC_ALPHA_SATURATE;
    default: return BLEND_ONE;
    }
}

static uint32_t dst_factor(GLenum f)
{
    switch (f) {
    case GL_ONE: return BLEND_ONE;
    case GL_SRC_COLOR: return BLEND_SRC_COLOR;
    case GL_ONE_MINUS_SRC_COLOR: return BLEND_ONE_MINUS_SRC_COLOR;
    case GL_SRC_ALPHA: return BLEND_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return BLEND_ONE_MINUS_SRC_ALPHA;
    case GL_DST_ALPHA: return BLEND_DST_ALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return BLEND_ONE_MINUS_DST_ALPHA;
    default: return BLEND_ZERO;
    }
}

static uint32_t atmode_for(GLenum f)
{
    static const uint8_t m[8] = { 0, 4, 2, 5, 6, 3, 7, 0 };   /* NEVER..ALWAYS -> ATMODE codes */
    return m[(f - GL_NEVER) & 7];
}

/* The depth buffer's values (X5a): 0..65535 at Z16, 0..2^32-1 at Z32 (32-bit colour); and one step of it for
 * glPolygonOffset's units, 256 at Z32 (the WARP takes z as a float: 24 bits' precision). Set at each open. */
static double zmax = 65535.0, zinv = 1.0 / 65535.0, zstep = 1.0;

static uint32_t plnwt_for(void)
{
    uint32_t m;
    if (rg_mga.bpp == 32)
        return (dgl_gl.color_mask[0] ? 0x00FF0000u : 0) | (dgl_gl.color_mask[1] ? 0x0000FF00u : 0) |
               (dgl_gl.color_mask[2] ? 0x000000FFu : 0) | (dgl_gl.color_mask[3] ? 0xFF000000u : 0);
    m = (dgl_gl.color_mask[0] ? 0xF800u : 0) | (dgl_gl.color_mask[1] ? 0x07E0u : 0) |
        (dgl_gl.color_mask[2] ? 0x001Fu : 0);
    return m | (m << 16);
}

static void scissor_rows(int *x0, int *y0, int *x1, int *y1)
{
    *x0 = 0; *y0 = 0; *x1 = dgl_ctx.width; *y1 = dgl_ctx.height;
    if (dgl_gl.scissor_test) {
        int sx0 = dgl_gl.scissor[0], sx1 = dgl_gl.scissor[0] + dgl_gl.scissor[2];
        int sy0 = dgl_ctx.height - (dgl_gl.scissor[1] + dgl_gl.scissor[3]);     /* GL y is bottom-up */
        int sy1 = dgl_ctx.height - dgl_gl.scissor[1];
        if (sx0 > *x0) *x0 = sx0;
        if (sy0 > *y0) *y0 = sy0;
        if (sx1 < *x1) *x1 = sx1;
        if (sy1 < *y1) *y1 = sy1;
        if (*x1 < *x0) *x1 = *x0;
        if (*y1 < *y0) *y1 = *y0;
    }
}

/* What a primitive may draw: the scissor's rectangle cut to the viewport's.
 * GL clips primitives to the view volume, which the viewport maps onto its
 * rectangle; the clipper here keeps a guard band instead, so the cut is the
 * engine's. Clears take the scissor alone (GL: the viewport doesn't apply).
 * A wide point or line straddling the viewport's edge is cut there too, as
 * on most hardware drivers. */
static void draw_rows(int *x0, int *y0, int *x1, int *y1)
{
    int vx0 = dgl_gl.viewport[0], vx1 = dgl_gl.viewport[0] + dgl_gl.viewport[2];
    int vy0 = dgl_ctx.height - (dgl_gl.viewport[1] + dgl_gl.viewport[3]);    /* GL y is bottom-up */
    int vy1 = dgl_ctx.height - dgl_gl.viewport[1];
    scissor_rows(x0, y0, x1, y1);
    if (vx0 > *x0) *x0 = vx0;
    if (vy0 > *y0) *y0 = vy0;
    if (vx1 < *x1) *x1 = vx1;
    if (vy1 < *y1) *y1 = vy1;
    if (*x1 < *x0) *x1 = *x0;
    if (*y1 < *y0) *y1 = *y0;
}

/* A map's sampler from a texture object. */
static void sampler(mga_texstate *ts, const dgl_texture *tex, float *scale_s, float *scale_t)
{
    int k;
    memset(ts, 0, sizeof *ts);
    ts->org = MT(tex)->level_off[0];
    ts->mip_n = MT(tex)->hw_levels > 1 ? MT(tex)->hw_levels : 0;
    for (k = 0; k < MT(tex)->hw_levels && k < 5; k++)
        ts->mip_org[k] = MT(tex)->level_off[k];
    ts->w_log2 = MT(tex)->hw_w_log2;
    ts->h_log2 = MT(tex)->hw_h_log2;
    *scale_s = (float)tex->level[0].w / (float)(1 << MT(tex)->hw_w_log2);
    *scale_t = (float)tex->level[0].h / (float)(1 << MT(tex)->hw_h_log2);
    ts->pitch = 1 << MT(tex)->hw_w_log2;
    ts->hwfmt = (uint32_t)MT(tex)->hwfmt;
    ts->clamp_u = tex->wrap_s != GL_REPEAT;      /* CLAMP behaves as CLAMP_TO_EDGE */
    ts->clamp_v = tex->wrap_t != GL_REPEAT;
    ts->bilinear = tex->mag_filter == GL_LINEAR || tex->min_filter == GL_LINEAR ||
                   tex->min_filter == GL_LINEAR_MIPMAP_NEAREST || tex->min_filter == GL_LINEAR_MIPMAP_LINEAR;
    ts->trilinear = ts->mip_n > 1 && (tex->min_filter == GL_NEAREST_MIPMAP_LINEAR ||
                                      tex->min_filter == GL_LINEAR_MIPMAP_LINEAR);
}

/* A stage's combiner word for a GL unit's environment; one the combiner
 * cannot do in one stage (GL_BLEND with a colour, some GL_COMBINE_ARB
 * functions, combine.c) is drawn as GL_MODULATE, logged once. */
static uint32_t stage_word(int stage, int unit, const dgl_texture *t)
{
    static int warned;
    const dgl_texenv *e = dgl_tex_env(unit);
    dgl_texenv modulate = *e;
    uint32_t w = 0;
    if (!dgl_stage_word(stage, e, t, &w)) {
        if (!warned++)
            DGL_WARN("DGL-WARN env 0x%x (combine 0x%x/0x%x) is drawn as GL_MODULATE", (unsigned)e->mode,
                     (unsigned)e->combine_rgb, (unsigned)e->combine_alpha);
        modulate.mode = GL_MODULATE;
        dgl_stage_word(stage, &modulate, t, &w);
    }
    return w;
}

/* What validation last wrote, so that a change writes only what differs
 * (fe.md F1): a texture or blend change used to rewrite every register of
 * the block, about 40 writes and 3,000-4,800 cycles on a Pentium II. Valid
 * while ok is set and the HAL's register epoch hasn't moved (resets, resyncs,
 * VRAM copies, presents and WARP starts write some of these registers
 * themselves); anything that marks the target dirty (swaps, clears,
 * read-backs, the scissor) has every group written again too; any texel
 * written (dgl_tex_wgen: the G400's texel cache) both maps' state. */
static struct {
    int ok;
    uint32_t epoch, wgen;
    int textured, dual;                 /* the samplers' last emission */
    mga_texstate t0, t1;
    uint32_t w0, w1;                    /* the combiner's words */
    int wt_set, wt_textured, wt_dual;   /* the WARPs' sizes, last warp_tex */
    int wt_w0, wt_h0, wt_w1, wt_h1;
    uint32_t wt_ctl2;
    uint32_t alphactrl, plnwt, fogcol;
    uint32_t stencil, stencilctl;       /* (Z24 with a stencil only) */
    uint32_t asel;                      /* the alpha source ALPHACTRL was written with */
} regs;

static void regs_forget(void) { regs.ok = 0; }

/* PLNWT as this file last wrote it (the HAL's own writes are all planes). Image loads write through it as drawing does,
 * so a colour mask, a clear's or a GL_NEVER draw's would mask texels: dgl_mga_planes_all before one. */
static uint32_t plnwt_now = 0xFFFFFFFFu;

static void plnwt_write(uint32_t v)
{
    MGA_WR32(MGAREG_PLNWT, v);
    plnwt_now = v;
}

void dgl_mga_planes_all(void)
{
    if (plnwt_now != 0xFFFFFFFFu) {
        fifo_reserve(1);
        plnwt_write(0xFFFFFFFFu);
        regs.plnwt = 0xFFFFFFFFu;       /* (the next draw's validation writes its own again) */
        dgl_gl.dirty |= DGL_DIRTY_RASTER;
    }
}

/* X5a.3: the G400 family's stencil (Z24 with an 8-bit stencil, at 32-bit colour): STENCIL's reference, test mask and
 * write mask; STENCILCTL's test (the reference against the stored value, as GL's) and operations on a failed stencil
 * test, a failed depth test and a pass (Mesa 7.0.3's mgaregs.h and mgaDDStencilFunc/Op, MIT). The increments and
 * decrements saturate, as GL 1.1's. Off: both words 0 (always, keep, nothing written), as Mesa sends them. */
static uint32_t smode_for(GLenum f)
{
    switch (f) {
    case GL_NEVER: return 1;
    case GL_EQUAL: return 2;
    case GL_NOTEQUAL: return 3;
    case GL_LESS: return 4;
    case GL_LEQUAL: return 5;
    case GL_GREATER: return 6;
    case GL_GEQUAL: return 7;
    default: return 0;                  /* GL_ALWAYS */
    }
}

static uint32_t sop_for(GLenum o)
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

static uint32_t fogcol_for(void)
{
    return ((uint32_t)mga_lrintf(dgl_gl.fog_color[0] * 255.0f) << 16) |
           ((uint32_t)mga_lrintf(dgl_gl.fog_color[1] * 255.0f) << 8) | (uint32_t)mga_lrintf(dgl_gl.fog_color[2] * 255.0f);
}

/* The last full validation's textures (after its residency checks), for a
 * draw that changes nothing (fe.md F2): every change to what it depends on
 * marks a register group or the clip dirty (binds, deletes, images and
 * sub-images, palettes, glEnable, the viewport). ok only when that
 * validation drew (a texture that could not be made resident tries again). */
#define DGL_DIRTY_REGS (DGL_DIRTY_RASTER | DGL_DIRTY_FOG | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE)
static struct { int ok; dgl_texture *tex, *tex1; } idle;
static float guard_vp[4] = { -1, -1, -1, -1 };     /* the viewport the guard band is for */

/* DGL_NOFOG=1 (diagnosis): GL fog's draws as with fog (textured, white for
 * untextured ones), the engine's fog left off. A real G100 hung its PC on
 * a stall with fog on, and only reset its engine without it. */
static int no_fog;

/* Whether GL's alpha test func/ref passes alpha a. */
static int alpha_passes(GLenum func, float ref, float a)
{
    switch (func) {
    case GL_LESS:     return a < ref;
    case GL_LEQUAL:   return a <= ref;
    case GL_GREATER:  return a > ref;
    case GL_GEQUAL:   return a >= ref;
    case GL_EQUAL:    return a == ref;
    case GL_NOTEQUAL: return a != ref;
    case GL_NEVER:    return 0;
    default:          return 1;
    }
}

static void validate_state(void)
{
    int depth, unit0 = 0, stencil, never_z;
    uint32_t alphactrl, zmode, asel;
    dgl_texture *tex, *tex1;
    const unsigned dirty_in = dgl_gl.dirty;     /* (before a texture's change marks the raster group too) */
    if (idle.ok && dgl_ctx.active && !(dgl_gl.dirty & (DGL_DIRTY_REGS | DGL_DIRTY_CLIP))) {
        if (idle.tex)
            dgl_texture_drawn(idle.tex);    /* (busy until the next completed sync) */
        if (idle.tex1)
            dgl_texture_drawn(idle.tex1);
        return;
    }
    depth = dgl_gl.depth_test && rg_mga.z_off;
    /* A GL_NEVER depth test draws nothing, but with a stencil its depth-fail operation still happens: the engine has
     * no "never", so the depth compare goes off, colour and depth writes too, and a pass does the depth fail's
     * operation (exact). */
    stencil = rg_mga.zbits == 24 && dgl_gl.stencil_test;
    never_z = stencil && depth && dgl_gl.depth_func == GL_NEVER;
    if (never_z)
        depth = 0;
    zmode = depth ? zmode_for(dgl_gl.depth_func) : DWG_ZMODE_NOZCMP;
    tex = dgl_gl.texture_2d ? dgl_unit_texture(0) : NULL;
    tex1 = dgl_gl.texture_2d1 && dgl_texture_units() > 1 ? dgl_unit_texture(1) : NULL;
    if (!tex && tex1) {
        tex = tex1;                     /* GL unit 1 alone drives map 0 */
        tex1 = NULL;
        unit0 = 1;
    }
    skip_all = !dgl_ctx.active || (depth && dgl_gl.depth_func == GL_NEVER) ||
               (dgl_gl.alpha_test && dgl_gl.alpha_func == GL_NEVER);
    if (dgl_gl.dirty & (DGL_DIRTY_TARGET | DGL_DIRTY_CLIP)) {
        /* Anything else that sets the engine's clip (a clear, a swap, a reset)
         * marks the target dirty; a new viewport alone that leaves the
         * rectangle as it was writes nothing. */
        static int last[4];
        int x0, y0, x1, y1;
        draw_rows(&x0, &y0, &x1, &y1);
        if ((dgl_gl.dirty & DGL_DIRTY_TARGET) || x0 != last[0] || y0 != last[1] || x1 != last[2] || y1 != last[3]) {
            engine_set_clip(x0, y0, x1, y1);
            last[0] = x0, last[1] = y0, last[2] = x1, last[3] = y1;
        }
        tctx.clip_y0 = y0;
        tctx.clip_y1 = y1;
    }
    /* An incomplete texture draws untextured (GL); one that cannot be made
     * resident skips the draw (out of memory, PRD §8.3). */
    if (tex && dgl_texture_ready(tex) != 0) {
        skip_all = 1;
        tex = NULL;
    } else if (tex) {
        /* The LUT first: loading it may sync, which ends every texture's
         * busy mark, and this draw's must outlast it (a glTexSubImage2D
         * after the draw would otherwise write in place under it: t19 with
         * the G200's WARP, whose triangles wait in the DMA stream). */
        dgl_texture_lut(tex);          /* TW8: its palette in the LUT (queued before this draw) */
        dgl_texture_drawn(tex);        /* busy until the next completed sync */
    }
    if (tex && tex1) {
        /* Busy, map 0's texture cannot be evicted to make room for map 1's
         * unless a sync frees everything; then make it resident again. */
        if (dgl_texture_ready(tex1) != 0 || dgl_texture_ready(tex) != 0) {
            skip_all = 1;
            tex = tex1 = NULL;
        } else {
            dgl_texture_lut(tex1);     /* both maps share one LUT (the shared palette); first, as above */
            dgl_texture_drawn(tex1);
            dgl_texture_drawn(tex);
        }
    }
    if ((dgl_gl.dirty & DGL_DIRTY_TEXTURE) || !tex != (textured != 1) || (tex1 != NULL) != (dual && !map1_copy) ||
        unit0 != map0_unit)
        dgl_gl.dirty |= DGL_DIRTY_RASTER | DGL_DIRTY_TEXTURE;
    if (dgl_gl.dirty & (DGL_DIRTY_RASTER | DGL_DIRTY_FOG | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE)) {
        uint32_t white, w0 = 0, w1 = 0, plnwt, fogcol;
        const int known = regs.ok && regs.epoch == engine_regs_epoch && !(dgl_gl.dirty & DGL_DIRTY_TARGET);
        /* Texels written since (dgl_tex_wgen): the G400's texel cache keeps
         * what it read until the texture registers are written again (G4EXP
         * E6), so both maps' state goes again, all of it; the rest of the
         * block holds no texels. */
        const int tex_known = known && regs.wgen == dgl_tex_wgen;
        memset(&tstate, 0, sizeof tstate);
        textured = 0;
        dual = map1_copy = 0;
        map0_unit = unit0;
        asel = ALPHASEL_DIFFUSE;
        if (tex) {
            GLenum env = dgl_tex_env_mode(unit0);
            textured = 1;
            sampler(&tstate, tex, &tex_scale_s, &tex_scale_t);
            if (mga.has_dual_tex && (tex1 || force_combiner || dgl_env_needs_combiner(env, tex))) {
                /* G400: the combiner does the environments (Mesa's words);
                 * the legacy modulate stays off. */
                w0 = stage_word(0, unit0, tex);
                if (tex1) {
                    sampler(&tstate1, tex1, &tex_scale_s1, &tex_scale_t1);
                    w1 = stage_word(1, 1, tex1);
                    dual = 1;
                } else if (w0 & (1u << 20)) {
                    /* The blend mode (GL_DECAL on alpha) needs dualtex: map 1
                     * repeats map 0 and stage 1 passes stage 0 through. */
                    tstate1 = tstate;
                    tex_scale_s1 = tex_scale_s;
                    tex_scale_t1 = tex_scale_t;
                    w1 = 0x43200003u;
                    dual = map1_copy = 1;
                } else
                    w1 = w0;                /* single texturing: stage 1 as stage 0 */
                asel = ALPHASEL_TEXTURE;    /* the combiner's alpha */
            } else {
                static int warned;
                if (env == GL_BLEND && !warned++)
                    DGL_WARN("DGL-WARN GL_BLEND is drawn as GL_MODULATE on this card");
                tstate.modulate = env == GL_MODULATE || env == GL_BLEND;
                if (env == GL_DECAL && dgl_env_needs_combiner(env, tex) && mga.has_decalblend)
                    tstate.texctl2 |= TEXCTL2_DECALBLEND;   /* G200: blend by texel alpha */
                asel = tstate.modulate ? ALPHASEL_MODULATED : ALPHASEL_TEXTURE;
            }
            if (!mga.has_alpha_test && dgl_gl.alpha_test && dgl_gl.alpha_func != GL_ALWAYS &&
                dgl_gl.alpha_func != GL_NEVER) {
                /* The G100 has no alpha test. For a texture whose alpha is
                 * only 0 or 1 (1555) and a test that passes alpha 1 and fails
                 * 0 (the usual cut-out), the texture unit's alpha key does it
                 * exactly: alpha-0 texels transparent. The texel's alpha
                 * alone decides (a modulating vertex alpha is not tested). */
                static int warned;
                int p1 = alpha_passes(dgl_gl.alpha_func, dgl_gl.alpha_ref, 1.0f),
                    p0 = alpha_passes(dgl_gl.alpha_func, dgl_gl.alpha_ref, 0.0f);
                int all_pass = p1 && (p0 || tstate.hwfmt == DGL_TW16);   /* (an opaque texture: alpha 1 only) */
                if (tstate.hwfmt == DGL_TW15 && p1 && !p0)
                    tstate.key_alpha0 = 1;
                else if (!all_pass && !warned++)
                    DGL_WARN("DGL-WARN no alpha test on this card: only 1-bit alpha textures are cut out (func %04x)",
                             (unsigned)dgl_gl.alpha_func);
            }
        } else if (dgl_gl.fog && dgl_white_texture(&white) == 0) {
            /* The engine fogs only textured trapezoids (in 86Box, and on the
             * G100): untextured fogged draws sample a white texel. */
            textured = 2;
            tex_scale_s = tex_scale_t = 1;
            tstate.org = white;
            tstate.w_log2 = tstate.h_log2 = 3;
            tstate.pitch = 8;
            tstate.hwfmt = DGL_TW16;
            tstate.modulate = 1;
        }
        tctx.dwgctl = (textured ? DWG_OPCOD_TEXTURE_TRAP : DWG_OPCOD_TRAP) | zmode | DWG_BOP_COPY |
                      ((depth && dgl_gl.depth_mask) ? DWG_ATYPE_ZI : DWG_ATYPE_I);
        tctx.flags = MGA_S_COLOR | (depth ? MGA_S_Z : 0) | (depth && rg_mga.zbits >= 24 ? MGA_S_Z32 : 0) |
                     (textured ? MGA_S_TEX : 0) | (dual ? MGA_S_TEX2 : 0);
        tctx.tex_tw = tstate.w_log2;
        tctx.tex_th = tstate.h_log2;
        tctx.tex_tw1 = tstate1.w_log2;
        tctx.tex_th1 = tstate1.h_log2;
        tstate.texctl2 |= tc2_extra;
        tstate1.texctl2 |= tc2_extra;
        tctx.texctl2_1 = tstate1.texctl2 | TEXCTL2_DUALTEX;
        if (textured) {
            if (!tex_known || regs.textured != textured || regs.dual != dual) {
                if (dual)
                    tex_emit_dual(&tstate, &tstate1);
                else
                    tex_emit(&tstate);
                if (mga.has_dual_tex && (!known || regs.textured != textured || regs.dual != dual || w0 != regs.w0 ||
                                         w1 != regs.w1))
                    tex_emit_combiner(w0, w1);  /* zero words pass the legacy result through */
            } else {
                /* The maps hold regs.t0 and regs.t1: only what differs.
                 * In dual mode map 0's sequence reaches both maps, so a
                 * change there writes both again. */
                if (dual) {
                    if (memcmp(&regs.t0, &tstate, sizeof tstate))
                        tex_emit_dual(&tstate, &tstate1);
                    else if (memcmp(&regs.t1, &tstate1, sizeof tstate1))
                        tex_emit_map1(&tstate1);
                } else if (memcmp(&regs.t0, &tstate, sizeof tstate))
                    tex_emit_change(&tstate, &regs.t0);
                if (mga.has_dual_tex && (w0 != regs.w0 || w1 != regs.w1))
                    tex_emit_combiner(w0, w1);
            }
            regs.t0 = tstate;
            regs.t1 = tstate1;
            regs.w0 = w0;
            regs.w1 = w1;
        }
        regs.textured = textured;
        regs.dual = dual;
        /* The WARP: Mesa's two pipes (everything iterated; DWGCTL, ALPHACTRL,
         * MACCESS and TEXCTL2 decide what is used), DWGCTL written here (the
         * setup writes it otherwise) through setup_dwgctl, so that the HAL's
         * clip barrier draws with it, the maps' sizes as the microcode wants
         * them. */
        warp_now = 0;
        if (warp_on) {
            const uint32_t e0 = engine_regs_epoch;
            if (warp_select(WARP_S | WARP_A | WARP_F | (dual ? WARP_T2 : 0)) == 0) {
                /* (a start moves the epoch: the sizes go again) */
                const int same = known && e0 == engine_regs_epoch && regs.wt_set && regs.wt_textured == !!textured &&
                                 regs.wt_dual == dual &&
                                 (!textured || (regs.wt_w0 == tstate.w_log2 && regs.wt_h0 == tstate.h_log2)) &&
                                 (!dual || (regs.wt_w1 == tstate1.w_log2 && regs.wt_h1 == tstate1.h_log2 &&
                                            regs.wt_ctl2 == tctx.texctl2_1));
                warp_now = 1;
                setup_dwgctl(tctx.dwgctl);
                if (!same) {
                    if (textured) {
                        warp_tex(0, tstate.w_log2, tstate.h_log2, 0);
                        if (dual)
                            warp_tex(1, tstate1.w_log2, tstate1.h_log2, tctx.texctl2_1);
                    } else
                        warp_tex_sizes(0, 0, 0, 0);
                    regs.wt_set = 1;
                    regs.wt_textured = !!textured;
                    regs.wt_dual = dual;
                    regs.wt_w0 = tstate.w_log2;
                    regs.wt_h0 = tstate.h_log2;
                    regs.wt_w1 = tstate1.w_log2;
                    regs.wt_h1 = tstate1.h_log2;
                    regs.wt_ctl2 = tctx.texctl2_1;
                }
            } else {
                warp_on = 0;
                DGL_WARN("DGL-WARN the WARP did not start: triangles are set up by the CPU");
            }
        }
        if (dgl_gl.blend || dgl_gl.alpha_test)
            tctx.flags |= MGA_S_ALPHA;
        if (dgl_gl.fog && textured && !no_fog)
            tctx.flags |= MGA_S_FOG;
        engine_set_maccess_flags(((tctx.flags & MGA_S_FOG) ? MACCESS_FOGEN : 0) |
                                 (dgl_gl.dither ? 0 : MACCESS_NODITHER));
        /* ALPHACTRL, PLNWT, FOGCOL and the stencil follow the raster and fog groups and the alpha source alone: a
         * texture's change alone (Polymost's draws, one texture after another) leaves them as written. */
        if (!known || (dirty_in & (DGL_DIRTY_RASTER | DGL_DIRTY_FOG | DGL_DIRTY_TARGET)) || asel != regs.asel) {
            if (mga.has_alpha_blend) {
                GLenum at_func;
                GLfloat at_ref;
                alphactrl = ALPHACTRL_ALPHASEL(asel);
                if (dgl_gl.blend)
                    alphactrl |= ALPHACTRL_SRC(src_factor(dgl_gl.blend_src)) | ALPHACTRL_DST(dst_factor(dgl_gl.blend_dst));
                else
                    alphactrl |= ALPHACTRL_SRC(BLEND_ONE) | ALPHACTRL_DST(BLEND_ZERO);
                /* (the application's test, or the implicit one discarding alpha-0 fragments under blending: the
                 * dither would shift the pixels they leave as they were; the G100 has no test, its key above) */
                if (mga.has_alpha_test && dgl_alpha_test_eff(&at_func, &at_ref) && at_func != GL_ALWAYS)
                    alphactrl |= ALPHACTRL_ATEN | ALPHACTRL_ATMODE(atmode_for(at_func)) |
                                 ALPHACTRL_ATREF((uint32_t)mga_lrintf(at_ref * 255.0f));
            } else {
                /* G100 (development only): stipple is its only blend (PRD D13). */
                alphactrl = ALPHACTRL_G100_FIXED | ALPHACTRL_ALPHASEL(asel) |
                            (dgl_gl.blend ? ALPHACTRL_ASTIPPLE : 0);
            }
            plnwt = never_z ? 0 : plnwt_for();
            fogcol = (!known || (dgl_gl.dirty & DGL_DIRTY_FOG)) ? fogcol_for() : regs.fogcol;
            if (rg_mga.zbits == 24) {
                uint32_t st = 0, sc = 0;
                if (stencil) {
                    GLint ref = dgl_gl.stencil_ref < 0 ? 0 : dgl_gl.stencil_ref > 255 ? 255 : dgl_gl.stencil_ref;
                    uint32_t zf = sop_for(dgl_gl.stencil_zfail);
                    st = (uint32_t)ref | (dgl_gl.stencil_mask & 255u) << 8 | (dgl_gl.stencil_writemask & 255u) << 16;
                    sc = smode_for(dgl_gl.stencil_func) | sop_for(dgl_gl.stencil_fail) << 3 | zf << 6 |
                         (never_z ? zf : sop_for(dgl_gl.stencil_zpass)) << 9;
                }
                fifo_reserve(2);
                if (!known || st != regs.stencil)
                    MGA_WR32(MGAREG_STENCIL, st);
                if (!known || sc != regs.stencilctl)
                    MGA_WR32(MGAREG_STENCILCTL, sc);
                regs.stencil = st;
                regs.stencilctl = sc;
            }
            fifo_reserve(3);
            if (!known || alphactrl != regs.alphactrl)
                MGA_WR32(MGAREG_ALPHACTRL, alphactrl);
            if (!known || plnwt != regs.plnwt)
                plnwt_write(plnwt);
            if (!known || fogcol != regs.fogcol)
                MGA_WR32(MGAREG_FOGCOL, fogcol);
            regs.alphactrl = alphactrl;
            regs.plnwt = plnwt;
            regs.fogcol = fogcol;
            regs.asel = asel;
        }
        regs.epoch = engine_regs_epoch;
        regs.wgen = dgl_tex_wgen;
        regs.ok = 1;
    }
    dgl_gl.dirty &= ~(DGL_DIRTY_RASTER | DGL_DIRTY_FOG | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_CLIP);
    /* Guard band: keep screen coordinates inside +-2048 (the setup's range);
     * the same viewport, the same band. */
    if (guard_vp[0] != dgl_gl.viewport[0] || guard_vp[1] != dgl_gl.viewport[1] ||
        guard_vp[2] != dgl_gl.viewport[2] || guard_vp[3] != dgl_gl.viewport[3]) {
        float hw = dgl_gl.viewport[2] * 0.5f, hh = dgl_gl.viewport[3] * 0.5f;
        guard_x = hw > 0 ? (guard_px - fabsf(dgl_gl.viewport[0] + hw)) / hw : 1.0f;
        guard_y = hh > 0 ? (guard_px - fabsf(dgl_gl.viewport[1] + hh)) / hh : 1.0f;
        if (guard_x < 1.0f) guard_x = 1.0f;
        if (guard_y < 1.0f) guard_y = 1.0f;
        guard_vp[0] = dgl_gl.viewport[0], guard_vp[1] = dgl_gl.viewport[1];
        guard_vp[2] = dgl_gl.viewport[2], guard_vp[3] = dgl_gl.viewport[3];
    }
    idle.ok = !skip_all;
    idle.tex = tex;
    idle.tex1 = tex1;
}


/* A soft reset while validating (the WARP's microcode loads take one, and
 * so does a WARP that fails) clears the drawing registers, and a pipe switch
 * in the stream (warp_ucode_cache) writes TEXCTL2, DWGCTL and the WARPs' own
 * registers behind the cache: everything is written again. The second pass
 * finds the pipe running. */
static void validate(void)
{
    uint32_t resets = engine_resets, switches = warp_uc_switches;
    validate_state();
    if (engine_resets != resets || warp_uc_switches != switches) {
        dgl_gl.dirty |= DGL_DIRTY_REGS;
        regs_forget();
        validate_state();
    }
}

static int emit_begin(void)
{
    const int idle = !(dgl_gl.dirty & DGL_DIRTY_REGS);    /* (PROF=2: no register group to write) */
    int prof_o = idle ? DGL_FINE_SWITCH(PROF_D_VIDLE) : 0;
    DGL_GPU_ENTER();
    if (dgl_dev->flip_poll)
        dgl_dev->flip_poll();           /* (a swap's flip once the card has done it: present_lag) */
    validate();
    if (idle)
        DGL_FINE_BACK(prof_o);
    return !skip_all;
}

/* ---- Projection -------------------------------------------------------- */
static float fog_factor(float d)
{
    float f;
    switch (dgl_gl.fog_mode) {
    case GL_LINEAR:
        f = dgl_gl.fog_end != dgl_gl.fog_start ? (dgl_gl.fog_end - d) / (dgl_gl.fog_end - dgl_gl.fog_start) : 1.0f;
        break;
    case GL_EXP:
        f = mga_expf(-dgl_gl.fog_density * d);
        break;
    default:
        f = mga_expf(-(dgl_gl.fog_density * d) * (dgl_gl.fog_density * d));
        break;
    }
    return f < 0 ? 0 : f > 1 ? 1 : f;
}

typedef struct { double x, y; mga_svtx v; } proj;

/* (texq.c) The texture coordinates of a vertex whose units carry q (dgl_gl.tex_proj: the vertices' own, glTexCoord4's)
 * made again: each unit's divided by its q, all multiplied by the 1/w they're interpolated by (the setup's q, the
 * WARP's rhw), which takes map 0's unit's |q| (the maps share it: dgl_texq_fold). Nothing else reads that 1/w: the
 * chip iterates colours, fog and depth linearly on the screen, from the vertex's own values. */
static DGL_COLD void project_q(const dgl_cvtx *c, proj *p, double iw)
{
    dgl_cvtx d = *c;
    const double tw = iw * dgl_texq_fold(&d);
    p->v.q = (float)tw;
    if (map0_unit) {
        p->v.s = (float)(d.s1 * tex_scale_s * tw);
        p->v.t = (float)(d.t1 * tex_scale_t * tw);
    } else {
        p->v.s = (float)(d.s * tex_scale_s * tw);
        p->v.t = (float)(d.t * tex_scale_t * tw);
    }
    if (dual) {
        p->v.s1 = (float)((map1_copy ? p->v.s / tex_scale_s * tex_scale_s1 : d.s1 * tex_scale_s1 * tw));
        p->v.t1 = (float)((map1_copy ? p->v.t / tex_scale_t * tex_scale_t1 : d.t1 * tex_scale_t1 * tw));
    }
}

/* Out of line, as it has always been compiled: its float temporaries stay
 * where they are. */
static __attribute__((noinline)) void project(const dgl_cvtx *c, proj *p)
{
    double iw = 1.0 / c->w;
    double xw = dgl_gl.viewport[0] + (c->x * iw + 1.0) * 0.5 * dgl_gl.viewport[2];
    double yw = dgl_gl.viewport[1] + (c->y * iw + 1.0) * 0.5 * dgl_gl.viewport[3];
    double zw = dgl_gl.depth_near + (c->z * iw + 1.0) * 0.5 * (dgl_gl.depth_far - dgl_gl.depth_near);
    p->x = xw;
    p->y = dgl_ctx.height - yw;                 /* screen rows go down */
    memset(&p->v, 0, sizeof p->v);
    p->v.X16 = mga_irint_nearest(p->x * 16.0);     /* lrint() inside DGL_FPU_ENTER, without the call */
    p->v.Y16 = mga_irint_nearest(p->y * 16.0);
    p->v.z = zw < 0 ? 0 : zw > 1 ? zmax : zw * zmax;
    p->v.r = c->r * 255.0f; p->v.g = c->g * 255.0f; p->v.b = c->b * 255.0f; p->v.a = c->a * 255.0f;
    p->v.fog = dgl_gl.fog ? 255.0f * fog_factor(c->eye_d) : 255.0f;
    /* Texture coordinates for the setup: normalised s, t times q = 1/w. */
    p->v.q = (float)iw;
    if (map0_unit) {                            /* GL unit 1 alone feeds map 0 */
        p->v.s = (float)(c->s1 * tex_scale_s * iw);
        p->v.t = (float)(c->t1 * tex_scale_t * iw);
    } else {
        p->v.s = (float)(c->s * tex_scale_s * iw);
        p->v.t = (float)(c->t * tex_scale_t * iw);
    }
    if (dual) {
        p->v.s1 = (float)((map1_copy ? p->v.s / tex_scale_s * tex_scale_s1 : c->s1 * tex_scale_s1 * iw));
        p->v.t1 = (float)((map1_copy ? p->v.t / tex_scale_t * tex_scale_t1 : c->t1 * tex_scale_t1 * iw));
    }
    if (__builtin_expect(dgl_gl.tex_proj, 0))
        project_q(c, p, iw);                    /* (texq.c: the vertices' own q) */
}

static void clamp_colour(mga_svtx *v)
{
#define C(f) if (v->f < 0) v->f = 0; else if (v->f > 255) v->f = 255
    C(r); C(g); C(b); C(a);
#undef C
}

/* A WARP vertex from a projected one and its setup values (colours clamped,
 * depth offset, texture coordinates adjusted): Mesa's mga vertex, with its
 * subpixel offset from the window coordinates the CPU setup rounds. */
/* (int)(f + 0.5) for f in 0..255, without a cast: the cast wraps its FISTP
 * in two FLDCWs, which cost 59 cycles a conversion on the bench's Pentium
 * II (DGL-MICRO), 24 a triangle here. */
static uint32_t byte_of(float f)
{
    return f <= 0 ? 0 : f >= 255.0f ? 255 : (uint32_t)mga_ifloor((double)f + 0.5);
}

static void to_wvtx(const proj *p, const mga_svtx *v, mga_wvtx *w)
{
    const float rq = 1.0f / (v->q > 0 ? v->q : 1e-9f);   /* one divide, not four */
    w->x = (float)p->x + WARP_SUBPIXEL_X;
    w->y = (float)p->y + WARP_SUBPIXEL_Y;
    w->z = (float)(v->z * zinv);
    w->rhw = v->q;
    w->bgra = byte_of(v->b) | (byte_of(v->g) << 8) | (byte_of(v->r) << 16) | (byte_of(v->a) << 24);
    w->spec = byte_of(v->sb) | (byte_of(v->sg) << 8) | (byte_of(v->sr) << 16) | (byte_of(v->fog) << 24);
    w->u0 = v->s * rq;
    w->v0 = v->t * rq;
    w->u1 = v->s1 * rq;
    w->v1 = v->t1 * rq;
}

/* tex_adjust_coords for the WARP, in its divided coordinates: whole periods
 * off each repeating axis so the smallest lies in [0, 1), without the six
 * divides (the WARP's chips sample at texel centres: no half-texel shift). */
static void warp_wrap(mga_wvtx *w, int map1, const mga_texstate *t)
{
    int axis, i;
    for (axis = 0; axis < 2; axis++) {
        float mn;
        if (axis ? t->clamp_v : t->clamp_u)
            continue;
#define U(k) (*(axis ? (map1 ? &w[k].v1 : &w[k].v0) : (map1 ? &w[k].u1 : &w[k].u0)))
        mn = U(0);
        if (U(1) < mn) mn = U(1);
        if (U(2) < mn) mn = U(2);
        if (!(mn > -1e9f && mn < 1e9f))
            continue;                   /* (mga_ifloor's range; NaN too) */
        mn = (float)mga_ifloor(mn);
        for (i = 0; i < 3; i++)
            U(i) -= mn;
#undef U
    }
}

/* flat: the provoking vertex when its colour is to replace the projected
 * ones (GL_FLAT on the fast path: the same product project() makes). */
static int tri_log;                     /* DGL_TRILOG=1: each triangle to the log before its setup (diagnosis) */
static int tri_sync;                    /* DGL_TRISYNC=1: an engine sync after each, naming one that stalls (diagnosis) */
static unsigned long tri_n;             /* (their count, for both) */
#ifdef MGA_TRACE_MMIO
static unsigned long state_dump_at;     /* DGL_STATEDUMP=N (REGCRC=1 builds): every register's last value after the Nth */

static void state_line(const char *line)
{
    DGL_ERR("%s", line);
}
#endif

static void draw_projected(const proj *p0, const proj *p1, const proj *p2, const dgl_cvtx *flat)
{
    if (dgl_ablate & 1)
        return;
    mga_svtx a = p0->v, b = p1->v, c = p2->v;
    if (flat) {
        a.r = flat->r * 255.0f; a.g = flat->g * 255.0f; a.b = flat->b * 255.0f; a.a = flat->a * 255.0f;
        b.r = a.r; b.g = a.g; b.b = a.b; b.a = a.a;
        c.r = a.r; c.g = a.g; c.b = a.b; c.a = a.a;
    }
    clamp_colour(&a); clamp_colour(&b); clamp_colour(&c);
    if (tri_offset != 0.0f) {
#define OFS(v) v.z += tri_offset; if (v.z < 0) v.z = 0; else if (v.z > zmax) v.z = zmax
        OFS(a); OFS(b); OFS(c);
#undef OFS
    }
    if (warp_now) {
        mga_wvtx w[3];
        to_wvtx(p0, &a, &w[0]);
        to_wvtx(p1, &b, &w[1]);
        to_wvtx(p2, &c, &w[2]);
        if (textured)
            warp_wrap(w, 0, &tstate);
        if (dual)
            warp_wrap(w, 1, &tstate1);
        if (warp_vertices(w, 3) == 0) {
            warp_since_cpu = 1;
            return;
        }
        warp_on = warp_now = 0;                 /* the FIFO stopped draining: the CPU from now on */
        DGL_WARN("DGL-WARN the WARP stopped taking vertices: triangles are set up by the CPU");
        dgl_gl.dirty |= DGL_DIRTY_REGS;         /* (the engine was reset) */
    }
    if (textured)
        tex_adjust_coords(&a, &b, &c, &tstate);
    if (dual)
        tex_adjust_coords1(&a, &b, &c, &tstate1);
    if (warp_since_cpu) {
        setup_invalidate();                     /* the WARP wrote the registers setup_triangle shadows */
        warp_since_cpu = 0;
    }
    tri_n++;
    if (tri_log) {                              /* (DGL_TRILOG=1, diagnosis: what reaches the setup, before it) */
        DGL_ERR("DGL-TRI %lu dw=%08lx fl=%03lx tw=%d th=%d %ld,%ld %ld,%ld %ld,%ld z=%.0f,%.0f,%.0f f=%.0f,%.0f,%.0f "
                "q=%.4g,%.4g,%.4g s=%.4g,%.4g,%.4g t=%.4g,%.4g,%.4g", tri_n, (unsigned long)tctx.dwgctl,
                (unsigned long)tctx.flags, tctx.tex_tw, tctx.tex_th, (long)a.X16, (long)a.Y16, (long)b.X16, (long)b.Y16,
                (long)c.X16, (long)c.Y16, a.z, b.z, c.z, a.fog, b.fog, c.fog, a.q, b.q, c.q, a.s, b.s, c.s, a.t, b.t,
                c.t);
    }
    setup_triangle(&a, &b, &c, &tctx);
    if (tri_sync && engine_sync(100000) != 0) {  /* (DGL_TRISYNC=1: the engine was reset; its state written again) */
        DGL_ERR("DGL-STALL tri %lu dw=%08lx fl=%03lx %ld,%ld %ld,%ld %ld,%ld q=%.4g,%.4g,%.4g", tri_n,
                (unsigned long)tctx.dwgctl, (unsigned long)tctx.flags, (long)a.X16, (long)a.Y16, (long)b.X16,
                (long)b.Y16, (long)c.X16, (long)c.Y16, a.q, b.q, c.q);
        dgl_gl.dirty |= DGL_DIRTY_REGS;
        regs_forget();
        validate_state();
    }
#ifdef MGA_TRACE_MMIO
    if (state_dump_at && tri_n == state_dump_at) {
        DGL_ERR("DGL-STATE after triangle %lu", tri_n);
        mga_trace_state_dump(state_line);
    }
#endif
}

/* ---- Fog subdivision -------------------------------------------------------
 * The fog factor is iterated linearly across the screen, while GL's varies
 * with eye distance (perspective-correct, and exponentially for EXP/EXP2).
 * Where it changes by more than FOG_SPLIT levels over a sizeable triangle,
 * the triangle is split at its clip-space edge midpoints, which puts exact
 * per-vertex fog at the new corners. */
#define FOG_SPLIT 12.0f
#define FOG_SPLIT_DEPTH 4

#define M(f) o->f = 0.5f * (a->f + b->f)
static DGL_COLD void mid_q(dgl_cvtx *o, const dgl_cvtx *a, const dgl_cvtx *b)
{
    M(tr); M(tr1); M(q); M(q1);                 /* (texq.c: units with q, project_q's) */
}

static void mid(dgl_cvtx *o, const dgl_cvtx *a, const dgl_cvtx *b)
{
    M(x); M(y); M(z); M(w); M(r); M(g); M(b); M(a); M(s); M(t); M(s1); M(t1); M(eye_d);
    if (dgl_gl.tex_proj)
        mid_q(o, a, b);
}
#undef M

static void fog_split(const dgl_cvtx *c0, const dgl_cvtx *c1, const dgl_cvtx *c2,
                      const proj *p0, const proj *p1, const proj *p2, int depth, const dgl_cvtx *flat)
{
    float lo = p0->v.fog, hi = p0->v.fog;
    double area;
    dgl_cvtx m01, m12, m20;
    proj q01, q12, q20;
    if (p1->v.fog < lo) lo = p1->v.fog;
    if (p1->v.fog > hi) hi = p1->v.fog;
    if (p2->v.fog < lo) lo = p2->v.fog;
    if (p2->v.fog > hi) hi = p2->v.fog;
    area = fabs((p1->x - p0->x) * (p2->y - p0->y) - (p2->x - p0->x) * (p1->y - p0->y)) * 0.5;
    if (depth >= FOG_SPLIT_DEPTH || hi - lo <= FOG_SPLIT || area < 32.0) {
        draw_projected(p0, p1, p2, flat);
        return;
    }
    mid(&m01, c0, c1); mid(&m12, c1, c2); mid(&m20, c2, c0);
    project(&m01, &q01); project(&m12, &q12); project(&m20, &q20);
    fog_split(c0, &m01, &m20, p0, &q01, &q20, depth + 1, flat);
    fog_split(&m01, c1, &m12, &q01, p1, &q12, depth + 1, flat);
    fog_split(&m20, &m12, c2, &q20, &q12, p2, depth + 1, flat);
    fog_split(&m01, &m12, &m20, &q01, &q12, &q20, depth + 1, flat);
}

/* Fog by slices (2026-12-08): a triangle over which the factor varies by more than FOG_SPLIT levels is cut along lines
 * of equal eye distance, where the factor crosses evenly spaced levels between its vertices' least and greatest, into
 * slabs (each a triangle to a pentagon, drawn as a fan) over which it varies by FOG_SPLIT at most: about two triangles
 * a step of FOG_SPLIT levels, where fog_split's halving made up to 256 for the same range (Polymost's GL_EXP2 floors
 * and walls on the G400). The eye distance is affine over the triangle, so each cut is a straight line, and the
 * factor is exact along it. EXP2's factor depends on the distance's square: a triangle wholly at negative distances
 * (an eye space with z forward, as Polymost's) is cut by the distance's magnitude; one across zero, or LINEAR with
 * start = end, goes fog_split's way as before. */
#define FOG_SLICES_MAX 24

static float fog_dist(float f)          /* the eye distance at which the factor is f, 0 < f < 1 */
{
    switch (dgl_gl.fog_mode) {
    case GL_LINEAR: return dgl_gl.fog_end - f * (dgl_gl.fog_end - dgl_gl.fog_start);
    case GL_EXP:    return -mga_logf(f) / dgl_gl.fog_density;
    default:        return mga_sqrtf(-mga_logf(f)) / dgl_gl.fog_density;
    }
}

static void lerp_cvtx(dgl_cvtx *o, const dgl_cvtx *a, const dgl_cvtx *b, float t)
{
#define L(f) o->f = a->f + (b->f - a->f) * t
    L(x); L(y); L(z); L(w); L(r); L(g); L(b); L(a); L(s); L(t); L(s1); L(t1); L(eye_d); L(tr); L(tr1); L(q); L(q1);
#undef L
}

static void fog_fan(const proj *const *P, int n, const dgl_cvtx *flat)
{
    int i;
    for (i = 1; i + 1 < n; i++)
        if ((int64_t)(P[i]->v.X16 - P[0]->v.X16) * (P[i + 1]->v.Y16 - P[0]->v.Y16) !=
            (int64_t)(P[i + 1]->v.X16 - P[0]->v.X16) * (P[i]->v.Y16 - P[0]->v.Y16))    /* (no slivers of no area) */
            draw_projected(P[0], P[i], P[i + 1], flat);
}

static void fog_slice(const dgl_cvtx *c0, const dgl_cvtx *c1, const dgl_cvtx *c2,
                      const proj *p0, const proj *p1, const proj *p2, const dgl_cvtx *flat)
{
    dgl_cvtx nc[2 * FOG_SLICES_MAX];
    proj np[2 * FOG_SLICES_MAX];
    const dgl_cvtx *C[8];
    const proj *P[8];
    float cut[FOG_SLICES_MAX], lo = p0->v.fog, hi = p0->v.fog, dmin, dmax, sg = 1.0f;
    double area;
    int n, m = 0, k, i, used = 0, cn = 3;
    if (p1->v.fog < lo) lo = p1->v.fog;
    if (p1->v.fog > hi) hi = p1->v.fog;
    if (p2->v.fog < lo) lo = p2->v.fog;
    if (p2->v.fog > hi) hi = p2->v.fog;
    area = fabs((p1->x - p0->x) * (p2->y - p0->y) - (p2->x - p0->x) * (p1->y - p0->y)) * 0.5;
    if (hi - lo <= FOG_SPLIT || area < 32.0) {
        draw_projected(p0, p1, p2, flat);
        return;
    }
    if (dgl_gl.fog_mode == GL_EXP2 && c0->eye_d <= 0 && c1->eye_d <= 0 && c2->eye_d <= 0)
        sg = -1.0f;                     /* (the magnitude: EXP2 is the same either side) */
    if (dgl_gl.fog_mode == GL_LINEAR ? dgl_gl.fog_end == dgl_gl.fog_start
                                     : !(dgl_gl.fog_density > 0) || (dgl_gl.fog_mode == GL_EXP2 && sg > 0 &&
                                                                    (c0->eye_d < 0 || c1->eye_d < 0 || c2->eye_d < 0))) {
        fog_split(c0, c1, c2, p0, p1, p2, 0, flat);
        return;
    }
    dmin = dmax = sg * c0->eye_d;
    if (sg * c1->eye_d < dmin) dmin = sg * c1->eye_d;
    if (sg * c1->eye_d > dmax) dmax = sg * c1->eye_d;
    if (sg * c2->eye_d < dmin) dmin = sg * c2->eye_d;
    if (sg * c2->eye_d > dmax) dmax = sg * c2->eye_d;
    n = (int)ceilf((hi - lo) / FOG_SPLIT);
    if (n > FOG_SLICES_MAX)
        n = FOG_SLICES_MAX;
    for (k = 1; k < n; k++) {           /* the cuts' distances, in order */
        const float d = fog_dist((lo + (hi - lo) * (float)k / (float)n) * (1.0f / 255.0f));
        if (d > dmin && d < dmax) {
            for (i = m++; i > 0 && cut[i - 1] > d; i--)
                cut[i] = cut[i - 1];
            cut[i] = d;
        }
    }
    C[0] = c0, C[1] = c1, C[2] = c2;
    P[0] = p0, P[1] = p1, P[2] = p2;
    for (k = 0; k < m; k++) {
        /* What lies nearer than the cut is drawn; the rest goes on (both keep the triangle's winding). */
        const dgl_cvtx *HC[8];
        const proj *LP[8], *HP[8];
        int nl = 0, nh = 0;
        for (i = 0; i < cn; i++) {
            const dgl_cvtx *a = C[i], *b = C[i + 1 < cn ? i + 1 : 0];
            const float da = sg * a->eye_d - cut[k], db = sg * b->eye_d - cut[k];
            if (da <= 0)
                LP[nl++] = P[i];
            if (da >= 0)
                HC[nh] = a, HP[nh++] = P[i];
            if ((da < 0 && db > 0) || (da > 0 && db < 0)) {
                dgl_cvtx *o = &nc[used];
                proj *po = &np[used++];
                lerp_cvtx(o, a, b, da / (da - db));
                o->eye_d = sg * cut[k];
                project(o, po);
                LP[nl++] = po;
                HC[nh] = o, HP[nh++] = po;
            }
        }
        fog_fan(LP, nl, flat);
        for (i = 0; i < nh; i++)
            C[i] = HC[i], P[i] = HP[i];
        cn = nh;
    }
    fog_fan(P, cn, flat);
}

/* ---- Triangles ---------------------------------------------------------- */
/* Per-slot outcodes and projections of vertex.c's cache (gl_draw.h): a
 * vertex shared by several triangles of one dgl_assemble is projected
 * once. project() is out of line and deterministic, so a cached result is
 * the one a fresh call would give. */
enum { VS_OC = 1, VS_PROJ = 2, VS_WARP = 4 };
static struct { proj p; unsigned oc; mga_wvtx w; } vs[DGL_VSLOTS];

static int slot_of(const dgl_cvtx *v)
{
    uintptr_t d = (uintptr_t)v - (uintptr_t)dgl_vslot;
    return d < sizeof dgl_vslot ? (int)(d / sizeof dgl_vslot[0]) : -1;
}

static unsigned slot_oc(int s, const dgl_cvtx *v)
{
    if (!(dgl_vslot_sink[s] & VS_OC)) {
        vs[s].oc = dgl_outcode(v, guard_x, guard_y);
        dgl_vslot_sink[s] |= VS_OC;
    }
    return vs[s].oc;
}

static const proj *slot_proj(int s, const dgl_cvtx *v)
{
    if (!(dgl_vslot_sink[s] & VS_PROJ)) {
        project(v, &vs[s].p);
        dgl_vslot_sink[s] |= VS_PROJ;
    }
    return &vs[s].p;
}

/* The WARP's vertex for a projected one, made once a vertex (the slots keep
 * it): as to_wvtx makes it from the setup vertex, but with the texture
 * coordinates undivided from the GL vertex (the same values but for
 * rounding), and before anything a triangle changes (flat colour, polygon
 * offset, the shift by whole periods: draw_warp). */
static void warp_form(const dgl_cvtx *c, const proj *p, mga_wvtx *w)
{
    const mga_svtx *v = &p->v;
    w->x = (float)p->x + WARP_SUBPIXEL_X;
    w->y = (float)p->y + WARP_SUBPIXEL_Y;
    w->z = (float)(v->z * zinv);
    w->rhw = v->q;
    w->bgra = byte_of(v->b) | (byte_of(v->g) << 8) | (byte_of(v->r) << 16) | (byte_of(v->a) << 24);
    w->spec = byte_of(v->sb) | (byte_of(v->sg) << 8) | (byte_of(v->sr) << 16) | (byte_of(v->fog) << 24);
    if (map0_unit) {
        w->u0 = c->s1 * tex_scale_s;
        w->v0 = c->t1 * tex_scale_t;
    } else {
        w->u0 = c->s * tex_scale_s;
        w->v0 = c->t * tex_scale_t;
    }
    if (dual) {
        w->u1 = map1_copy ? w->u0 / tex_scale_s * tex_scale_s1 : c->s1 * tex_scale_s1;
        w->v1 = map1_copy ? w->v0 / tex_scale_t * tex_scale_t1 : c->t1 * tex_scale_t1;
    } else
        w->u1 = w->v1 = 0;
}

static const mga_wvtx *slot_warp(int s, const dgl_cvtx *v)
{
    if (!(dgl_vslot_sink[s] & VS_WARP)) {
        warp_form(v, slot_proj(s, v), &vs[s].w);
        dgl_vslot_sink[s] |= VS_WARP;
    }
    return &vs[s].w;
}

/* One triangle through the WARP from its vertices' WARP forms: 0, or -1
 * when the WARP failed (the CPU sets up this triangle and the rest). */
static int draw_warp(const mga_wvtx *a, const mga_wvtx *b, const mga_wvtx *c, const dgl_cvtx *flat)
{
    if (dgl_ablate & 1)
        return 0;
    mga_wvtx w[3];
    int i;
    w[0] = *a; w[1] = *b; w[2] = *c;
    if (flat) {
        const uint32_t k = byte_of(flat->b * 255.0f) | (byte_of(flat->g * 255.0f) << 8) |
                           (byte_of(flat->r * 255.0f) << 16) | (byte_of(flat->a * 255.0f) << 24);
        w[0].bgra = w[1].bgra = w[2].bgra = k;
    }
    if (tri_offset != 0.0f)
        for (i = 0; i < 3; i++) {
            double z = w[i].z * zmax + tri_offset;
            w[i].z = (float)((z < 0 ? 0 : z > zmax ? zmax : z) * zinv);
        }
    if (textured)
        warp_wrap(w, 0, &tstate);
    if (dual)
        warp_wrap(w, 1, &tstate1);
    if (warp_vertices(w, 3) == 0) {
        warp_since_cpu = 1;
        return 0;
    }
    warp_on = warp_now = 0;                     /* the FIFO stopped draining: the CPU from now on */
    DGL_WARN("DGL-WARN the WARP stopped taking vertices: triangles are set up by the CPU");
    dgl_gl.dirty |= DGL_DIRTY_REGS;             /* (the engine was reset) */
    return -1;
}

/* glPolygonOffset for the triangle (P0, P1, P2): GL's o = factor * max
 * |dz/dx|, |dz/dy| + units * r, with z in depth-buffer steps (r = one step). */
static float offset_for(const proj *p0, const proj *p1, const proj *p2)
{
    if (dgl_gl.offset_fill && (dgl_gl.offset_factor != 0.0f || dgl_gl.offset_units != 0.0f)) {
        double x1 = p1->x - p0->x, y1 = p1->y - p0->y, z1 = p1->v.z - p0->v.z;
        double x2 = p2->x - p0->x, y2 = p2->y - p0->y, z2 = p2->v.z - p0->v.z;
        double det = x1 * y2 - x2 * y1, m = 0;
        if (det != 0) {
            double dzdx = fabs((z1 * y2 - z2 * y1) / det), dzdy = fabs((x1 * z2 - x2 * z1) / det);
            m = dzdx > dzdy ? dzdx : dzdy;
        }
        return (float)(dgl_gl.offset_factor * m + dgl_gl.offset_units * zstep);
    }
    return 0.0f;
}

static void emit_triangle(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov)
{
    dgl_cvtx in[3], out[9];
    proj p[9];
    const proj *P[9];
    const dgl_cvtx *C[9], *flat = NULL;
    int n, i, sa = slot_of(a), sb = slot_of(b), sc = slot_of(c), fast = 0;
    int64_t area2;
    PROF_SCOPE(PROF_D_CLIP);
    dgl_prims.tris_in++;
    if (sa >= 0 && sb >= 0 && sc >= 0 && !(slot_oc(sa, a) | slot_oc(sb, b) | slot_oc(sc, c))) {
        /* Nothing to clip: the vertices as they are, projected once each;
         * flat colour replaced after projection instead of before. */
        PROF_SWITCH(PROF_D_PROJ);
        P[0] = slot_proj(sa, a); P[1] = slot_proj(sb, b); P[2] = slot_proj(sc, c);
        C[0] = a; C[1] = b; C[2] = c;
        n = 3;
        fast = 1;
        if (dgl_gl.shade_model == GL_FLAT)
            flat = prov;
    } else {
        in[0] = *a; in[1] = *b; in[2] = *c;
        if (dgl_gl.shade_model == GL_FLAT)
            for (i = 0; i < 3; i++) {
                in[i].r = prov->r; in[i].g = prov->g; in[i].b = prov->b; in[i].a = prov->a;
            }
        n = dgl_clip_polygon(in, 3, out, guard_x, guard_y);
        if (n < 3) {
            dgl_prims.clipped++;
            return;
        }
        PROF_SWITCH(PROF_D_PROJ);
        for (i = 0; i < n; i++) {
            project(&out[i], &p[i]);
            P[i] = &p[i];
            C[i] = &out[i];
        }
    }
    /* Cull on the (unclipped-equivalent) winding of the first three screen
     * vertices; y runs down on screen, so GL's counter-clockwise is area < 0. */
    area2 = (int64_t)(P[1]->v.X16 - P[0]->v.X16) * (P[2]->v.Y16 - P[0]->v.Y16) -
            (int64_t)(P[2]->v.X16 - P[0]->v.X16) * (P[1]->v.Y16 - P[0]->v.Y16);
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
    PROF_SWITCH(PROF_D_SETUP);
    if (warp_now && !(dgl_gl.fog | (int)dgl_gl.tex_proj)) {
        /* The WARP from the vertices' WARP forms (made once each); fog's slices
         * and units with q are made from the setup vertices below, and drawn by the
         * WARP all the same (draw_projected; texq.c: to_wvtx divides by its 1/w). */
        const mga_wvtx *W[9];
        mga_wvtx wl[9];
        for (i = 0; i < n; i++) {
            if (fast)
                W[i] = slot_warp(i == 0 ? sa : i == 1 ? sb : sc, C[i]);
            else {
                warp_form(C[i], P[i], &wl[i]);
                W[i] = &wl[i];
            }
        }
        for (i = 1; i + 1 < n; i++) {
            tri_offset = offset_for(P[0], P[i], P[i + 1]);
            if (!warp_now || draw_warp(W[0], W[i], W[i + 1], flat) != 0)
                draw_projected(P[0], P[i], P[i + 1], flat);
        }
        return;
    }
    for (i = 1; i + 1 < n; i++) {
        tri_offset = offset_for(P[0], P[i], P[i + 1]);
        if (dgl_gl.fog)
            fog_slice(C[0], C[i], C[i + 1], P[0], P[i], P[i + 1], flat);
        else
            draw_projected(P[0], P[i], P[i + 1], flat);
    }
}

/* A whole convex polygon that needs clipping (g4path.md, E1): clipped once
 * rather than triangle by triangle, culled on its whole signed area, then
 * drawn as emit_triangle draws its clipped fan. */
static void emit_polygon(const dgl_cvtx *v, int nv, const dgl_cvtx *prov)
{
    dgl_cvtx in[DGL_POLY_MAX], out[16];
    proj p[16];
    const proj *P[16];
    const dgl_cvtx *C[16];
    int n, i;
    int64_t area2 = 0;
    PROF_SCOPE(PROF_D_CLIP);
    dgl_prims.tris_in += (unsigned long)(nv - 2);
    memcpy(in, v, (size_t)nv * sizeof *v);
    if (dgl_gl.shade_model == GL_FLAT)
        for (i = 0; i < nv; i++) {
            in[i].r = prov->r; in[i].g = prov->g; in[i].b = prov->b; in[i].a = prov->a;
        }
    n = dgl_clip_polygon(in, nv, out, guard_x, guard_y);
    if (n < 3) {
        dgl_prims.clipped += (unsigned long)(nv - 2);
        return;
    }
    PROF_SWITCH(PROF_D_PROJ);
    for (i = 0; i < n; i++) {
        project(&out[i], &p[i]);
        P[i] = &p[i];
        C[i] = &out[i];
    }
    for (i = 1; i + 1 < n; i++)
        area2 += (int64_t)(P[i]->v.X16 - P[0]->v.X16) * (P[i + 1]->v.Y16 - P[0]->v.Y16) -
                 (int64_t)(P[i + 1]->v.X16 - P[0]->v.X16) * (P[i]->v.Y16 - P[0]->v.Y16);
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
    PROF_SWITCH(PROF_D_SETUP);
    if (warp_now && !(dgl_gl.fog | (int)dgl_gl.tex_proj)) {      /* (texq.c's q: as emit_triangle) */
        mga_wvtx wl[16];
        for (i = 0; i < n; i++)
            warp_form(C[i], P[i], &wl[i]);
        for (i = 1; i + 1 < n; i++) {
            tri_offset = offset_for(P[0], P[i], P[i + 1]);
            if (!warp_now || draw_warp(&wl[0], &wl[i], &wl[i + 1], NULL) != 0)
                draw_projected(P[0], P[i], P[i + 1], NULL);
        }
        return;
    }
    for (i = 1; i + 1 < n; i++) {
        tri_offset = offset_for(P[0], P[i], P[i + 1]);
        if (dgl_gl.fog)
            fog_slice(C[0], C[i], C[i + 1], P[0], P[i], P[i + 1], NULL);
        else
            draw_projected(P[0], P[i], P[i + 1], NULL);
    }
}

/* ---- The fast path: vertex arrays straight to the WARP (S1) ---------------
 * A draw of triangles from vertex arrays (or immediate mode's vertices,
 * planned as arrays at glEnd: vertex.c), while the WARP draws the state and
 * there is no fog, texture matrix, polygon offset, repeated map 1 or
 * remapped unit (G400 dual texturing is drawn, map 1 from unit 1): each vertex is fetched, transformed, given its outcode and projected
 * straight into its WARP form once (a direct-mapped cache by index), and a
 * triangle is culled and sent as three copies. A triangle with a vertex
 * outside the guard band goes the general way (dgl_tri_general: clipping).
 * The arithmetic is project()'s; the CPU setup's path is not used here, so
 * its frames are unchanged. */
#define FAST_SLOTS 256
typedef struct { GLint key; unsigned gen, oc; int32_t X16, Y16, fu, fv, fu1, fv1; mga_wvtx w; } fast_vtx;
#define NO_FLOOR INT32_MIN              /* (a coordinate wrap_dw leaves alone, or a reason to ask it) */
static fast_vtx fv[FAST_SLOTS];
static unsigned fgen;
static const float *fm;                 /* the MVP matrix */
static const float *fmv;                /* the modelview matrix, for fog's eye distance */
static uint32_t fbgra;                  /* the current colour, without a colour array (or one colour throughout) */
static int fcol;                        /* per-vertex colours from the colour plan (not uniform) */
static float fs0, ft0;                  /* the current texture coordinates, without an array */
static float fs1, ft1;                  /* unit 1's */

static const fast_vtx *fast_get(GLint i)
{
    fast_vtx *f = &fv[(unsigned)i & (FAST_SLOTS - 1)];
    const float *p, *m = fm;
    volatile float x, y, z, w;          /* stored as floats, as dgl_transform's: the general path's values exactly */
    float p3;
    double iw, xw, yw, zw;
    int prof_o;
    if (f->gen == fgen && f->key == i)
        return f;
    prof_o = DGL_FINE_SWITCH(PROF_D_FXF);
    DGL_PCOUNT(fverts);
    f->key = i;
    f->gen = fgen;
    p = (const float *)(dgl_pl_v.p + (size_t)i * dgl_pl_v.stride);
    p3 = dgl_pl_v.size > 3 ? p[3] : 1.0f;
    x = m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12] * p3;
    y = m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13] * p3;
    z = m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14] * p3;
    w = m[3] * p[0] + m[7] * p[1] + m[11] * p[2] + m[15] * p3;
    /* (dgl_outcode's tests, DGL_NGE0: set for a NaN distance too, so a non-finite vertex goes the general way, to be
     * dropped there) */
    f->oc = DGL_NGE0(z + w) | DGL_NGE0(w - z) << 1 | DGL_NGE0(x + guard_x * w) << 2 | DGL_NGE0(guard_x * w - x) << 3 |
            DGL_NGE0(y + guard_y * w) << 4 | DGL_NGE0(guard_y * w - y) << 5;
    if (fcol && dgl_pl_c.type == GL_FLOAT) {
        /* project()'s products, stored as floats, then warp_form's bytes */
        const float *c = (const float *)(dgl_pl_c.p + (size_t)i * dgl_pl_c.stride);
        volatile float r = c[0] * 255.0f, g = c[1] * 255.0f, b = c[2] * 255.0f,
                       a = (dgl_pl_c.size > 3 ? c[3] : 1.0f) * 255.0f;
        f->w.bgra = byte_of(b) | (byte_of(g) << 8) | (byte_of(r) << 16) | (byte_of(a) << 24);
    } else if (fcol) {
        const unsigned char *c = dgl_pl_c.p + (size_t)i * dgl_pl_c.stride;
        f->w.bgra = (uint32_t)c[2] | ((uint32_t)c[1] << 8) | ((uint32_t)c[0] << 16) |
                    ((uint32_t)(dgl_pl_c.size > 3 ? c[3] : 255) << 24);
    } else
        f->w.bgra = fbgra;
    if (f->oc) {
        DGL_FINE_BACK(prof_o);
        return f;
    }
    DGL_FINE_SWITCH(PROF_D_FPRJ);
    iw = 1.0 / w;
    xw = dgl_gl.viewport[0] + (x * iw + 1.0) * 0.5 * dgl_gl.viewport[2];
    yw = dgl_ctx.height - (dgl_gl.viewport[1] + (y * iw + 1.0) * 0.5 * dgl_gl.viewport[3]);
    zw = dgl_gl.depth_near + (z * iw + 1.0) * 0.5 * (dgl_gl.depth_far - dgl_gl.depth_near);
    f->X16 = mga_irint_nearest(xw * 16.0);
    f->Y16 = mga_irint_nearest(yw * 16.0);
    f->w.x = (float)xw + WARP_SUBPIXEL_X;
    f->w.y = (float)yw + WARP_SUBPIXEL_Y;
    f->w.z = (float)(zw < 0 ? 0 : zw > 1 ? 1 : zw);
    f->w.rhw = (float)iw;
    if (dgl_gl.fog) {                   /* project()'s factor from dgl_transform's eye distance */
        const float *mv = fmv;
        float d = -(mv[2] * p[0] + mv[6] * p[1] + mv[10] * p[2] + mv[14] * p3);
        f->w.spec = byte_of(255.0f * fog_factor(d)) << 24;
    } else
        f->w.spec = 0xFF000000u;        /* (no fog: its factor 255) */
    if (textured == 2) {                /* the white texel of untextured fogged draws */
        f->w.u0 = f->w.v0 = 0;
    } else if (dgl_pl_t.on) {
        const float *t = (const float *)(dgl_pl_t.p + (size_t)i * dgl_pl_t.stride);
        f->w.u0 = t[0] * tex_scale_s;
        f->w.v0 = t[1] * tex_scale_t;
    } else {
        f->w.u0 = fs0;
        f->w.v0 = ft0;
    }
    if (textured == 1) {                /* wrap_dw's floor, ahead: the smallest of three is the floor of the smallest */
        f->fu = f->w.u0 > -1e9f && f->w.u0 < 1e9f ? mga_ifloor(f->w.u0) : NO_FLOOR;
        f->fv = f->w.v0 > -1e9f && f->w.v0 < 1e9f ? mga_ifloor(f->w.v0) : NO_FLOOR;
    }
    if (dual) {                         /* warp_form's map 1, from unit 1 (not map1_copy: emit_fast) */
        if (dgl_pl_t1.on) {
            const float *t = (const float *)(dgl_pl_t1.p + (size_t)i * dgl_pl_t1.stride);
            f->w.u1 = t[0] * tex_scale_s1;
            f->w.v1 = t[1] * tex_scale_t1;
        } else {
            f->w.u1 = fs1;
            f->w.v1 = ft1;
        }
        f->fu1 = f->w.u1 > -1e9f && f->w.u1 < 1e9f ? mga_ifloor(f->w.u1) : NO_FLOOR;
        f->fv1 = f->w.v1 > -1e9f && f->w.v1 < 1e9f ? mga_ifloor(f->w.v1) : NO_FLOOR;
    } else
        f->w.u1 = f->w.v1 = 0;
    DGL_FINE_BACK(prof_o);
    return f;
}

static int32_t min3i(int32_t a, int32_t b, int32_t c)
{
    int32_t m = a < b ? a : b;
    return c < m ? c : m;
}

/* A WARP vertex into the stream, its words in order (a write-combining ring
 * takes whole lines best), with the colour given and its coordinates moved
 * by whole periods (wrap_dw's result). */
static void put8(uint32_t *d, const mga_wvtx *w, uint32_t bgra, int32_t su, int32_t sv)
{
    float u = w->u0, v = w->v0;
    if (su)
        u = w->u0 - (float)su;
    if (sv)
        v = w->v0 - (float)sv;
    memcpy(d, w, 16);                   /* x, y, z, rhw */
    d[4] = bgra;
    d[5] = w->spec;
    memcpy(d + 6, &u, 4);
    memcpy(d + 7, &v, 4);
}

/* The same for the T2 pipes: map 1's coordinates after, moved by their own
 * whole periods. */
static void put10(uint32_t *d, const mga_wvtx *w, uint32_t bgra, int32_t su, int32_t sv, int32_t su1, int32_t sv1)
{
    float u = w->u1, v = w->v1;
    put8(d, w, bgra, su, sv);
    if (su1)
        u = w->u1 - (float)su1;
    if (sv1)
        v = w->v1 - (float)sv1;
    memcpy(d + 8, &u, 4);
    memcpy(d + 9, &v, 4);
}

/* warp_wrap on three vertices already in the DMA stream: f[idx] of each
 * (dw floats apart) shifted by whole periods so the smallest is in [0, 1). */
static void wrap_dw(float *f, int dw, int idx)
{
    float mn = f[idx];
    if (f[idx + dw] < mn) mn = f[idx + dw];
    if (f[idx + 2 * dw] < mn) mn = f[idx + 2 * dw];
    if (!(mn > -1e9f && mn < 1e9f))
        return;
    mn = (float)mga_ifloor(mn);
    if (mn != 0) {
        f[idx] -= mn;
        f[idx + dw] -= mn;
        f[idx + 2 * dw] -= mn;
    }
}

/* Two vertices of one triangle in one slot of fv[] (indices FAST_SLOTS apart: a 17x17 grid's 16 and 272, or a long
 * fan's 0 and 256): the later fast_get refills the slot, so the earlier's pointer would show the later vertex and the
 * triangle come out zero in area, lost (Pilot Islands' terrain, 2026-12-09). */
#define FAST_CLASH(i, j) ((((unsigned)(i) ^ (unsigned)(j)) & (FAST_SLOTS - 1)) == 0 && (i) != (j))
static __attribute__((noinline, cold)) const fast_vtx *fast_keep(const fast_vtx *f, fast_vtx *copy)
{
    *copy = *f;
    return copy;
}

static void fast_tri(GLint ia, GLint ib, GLint ic, GLint ip)
{
    const uint32_t flat = dgl_gl.shade_model == GL_FLAT ? fast_get(ip)->w.bgra : 0;    /* (first: its slot may be a's) */
    const fast_vtx *a = fast_get(ia), *b, *c;
    fast_vtx ka, kb;
    mga_wvtx w[3];
    if (FAST_CLASH(ia, ib) || FAST_CLASH(ia, ic))
        a = fast_keep(a, &ka);
    b = fast_get(ib);
    if (FAST_CLASH(ib, ic))
        b = fast_keep(b, &kb);
    c = fast_get(ic);
    int64_t area2;
    DGL_FINE_SCOPE(PROF_D_FTRI);
    if ((a->oc | b->oc | c->oc) || !warp_now) {
        dgl_tri_general(ia, ib, ic, ip);        /* (counts itself) */
        return;
    }
    dgl_prims.tris_in++;
    area2 = (int64_t)(b->X16 - a->X16) * (c->Y16 - a->Y16) - (int64_t)(c->X16 - a->X16) * (b->Y16 - a->Y16);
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
    if (dgl_gl.fog) {
        /* fog_split's test: a large triangle over which the factor varies
         * much goes the general way, to be subdivided (area2 is in 1/256
         * square pixels, doubled). */
        uint32_t fa = a->w.spec >> 24, fb = b->w.spec >> 24, fc = c->w.spec >> 24;
        uint32_t lo = fa < fb ? fa : fb, hi = fa > fb ? fa : fb;
        if (fc < lo) lo = fc;
        if (fc > hi) hi = fc;
        if (hi - lo > FOG_SPLIT && (area2 < 0 ? -area2 : area2) >= 32 * 512) {
            dgl_prims.tris_in--;
            dgl_tri_general(ia, ib, ic, ip);
            return;
        }
    }
    {
        int dw;
        uint32_t *d;
        DGL_FINE_SWITCH(PROF_D_RING);           /* (the scope's end puts the caller's stage back) */
        if (dgl_ablate & 1)
            return;
        d = warp_reserve(3, &dw);
        if (d) {                                /* straight into the DMA stream */
            int32_t su = 0, sv = 0, su1 = 0, sv1 = 0;
            int whole = dw == (dual ? 10 : 8);
            if (textured == 1 && whole) {
                if (!tstate.clamp_u) {
                    su = min3i(a->fu, b->fu, c->fu);
                    whole = whole && a->fu != NO_FLOOR && b->fu != NO_FLOOR && c->fu != NO_FLOOR;
                }
                if (!tstate.clamp_v) {
                    sv = min3i(a->fv, b->fv, c->fv);
                    whole = whole && a->fv != NO_FLOOR && b->fv != NO_FLOOR && c->fv != NO_FLOOR;
                }
            }
            if (dual && whole) {
                if (!tstate1.clamp_u) {
                    su1 = min3i(a->fu1, b->fu1, c->fu1);
                    whole = whole && a->fu1 != NO_FLOOR && b->fu1 != NO_FLOOR && c->fu1 != NO_FLOOR;
                }
                if (!tstate1.clamp_v) {
                    sv1 = min3i(a->fv1, b->fv1, c->fv1);
                    whole = whole && a->fv1 != NO_FLOOR && b->fv1 != NO_FLOOR && c->fv1 != NO_FLOOR;
                }
            }
            if (whole) {                        /* each word written once, in order */
                int fl = dgl_gl.shade_model == GL_FLAT;
                if (dual) {
                    put10(d, &a->w, fl ? flat : a->w.bgra, su, sv, su1, sv1);
                    put10(d + 10, &b->w, fl ? flat : b->w.bgra, su, sv, su1, sv1);
                    put10(d + 20, &c->w, fl ? flat : c->w.bgra, su, sv, su1, sv1);
                } else {
                    put8(d, &a->w, fl ? flat : a->w.bgra, su, sv);
                    put8(d + 8, &b->w, fl ? flat : b->w.bgra, su, sv);
                    put8(d + 16, &c->w, fl ? flat : c->w.bgra, su, sv);
                }
                warp_commit(3);
                warp_since_cpu = 1;
                return;
            }
            memcpy(d, &a->w, (size_t)dw * 4u);
            memcpy(d + dw, &b->w, (size_t)dw * 4u);
            memcpy(d + 2 * dw, &c->w, (size_t)dw * 4u);
            if (dgl_gl.shade_model == GL_FLAT)
                d[4] = d[4 + dw] = d[4 + 2 * dw] = flat;
            if (textured == 1) {
                if (!tstate.clamp_u)
                    wrap_dw((float *)d, dw, 6);
                if (!tstate.clamp_v)
                    wrap_dw((float *)d, dw, 7);
            }
            if (dual && dw == 10) {
                if (!tstate1.clamp_u)
                    wrap_dw((float *)d, dw, 8);
                if (!tstate1.clamp_v)
                    wrap_dw((float *)d, dw, 9);
            }
            warp_commit(3);
            warp_since_cpu = 1;
            return;
        }
    }
    w[0] = a->w; w[1] = b->w; w[2] = c->w;
    if (dgl_gl.shade_model == GL_FLAT)
        w[0].bgra = w[1].bgra = w[2].bgra = flat;
    if (textured)
        warp_wrap(w, 0, &tstate);
    if (dual)
        warp_wrap(w, 1, &tstate1);
    if (warp_vertices(w, 3) == 0) {
        warp_since_cpu = 1;
        return;
    }
    warp_on = warp_now = 0;                     /* the FIFO stopped draining: the CPU from now on */
    DGL_WARN("DGL-WARN the WARP stopped taking vertices: triangles are set up by the CPU");
    dgl_gl.dirty |= DGL_DIRTY_REGS;
    dgl_prims.tris_in--;
    dgl_tri_general(ia, ib, ic, ip);
}

/* A fan (GL_TRIANGLE_FAN, GL_POLYGON) or strip (GL_TRIANGLE_STRIP) as one
 * sequence of the WARPs' (warp_reserve_seq): each vertex once in the DMA
 * stream, not three times a triangle. Only when it draws the triangles
 * fast_tri would: every vertex inside the guard band, none of the triangles
 * zero in area or culled, no fog, smooth shading (or GL_POLYGON's one flat
 * colour). The texture coordinates move by the sequence's whole periods,
 * not each triangle's. 1 when sent; 0: the caller sends triangles. */
#define SEQ_MAX 64
static int seq_kinds = 7;               /* DGL_SEQ: 1 fans and polygons, 2 strips, 4 flat polygons (0: none) */
/* A GL_POLYGON with a vertex that needs clipping, whole (E1): one clip
 * instead of one per triangle, as Mesa clips polygons. Not fans or strips:
 * their triangles are GL's, and a clipped fan drawn from a new first vertex
 * interpolates non-planar attributes differently (GLQuake's weapon's
 * texture moved on bench-g400). 1 when sent. */
static int poly_whole = 1;              /* DGL_POLYCLIP=0: triangle by triangle, as before */
static int fast_poly_general(GLenum mode, GLsizei count, const GLint *idx, GLint first)
{
    GLint ids[DGL_POLY_MAX];
    GLsizei i;
    unsigned oc = 0;
    if (!poly_whole || mode != GL_POLYGON || count < 4 || count > DGL_POLY_MAX)
        return 0;
    for (i = 0; i < count; i++) {
        ids[i] = idx ? idx[i] : first + i;
        oc |= fast_get(ids[i])->oc;
    }
    if (!oc)
        return 0;
    return dgl_poly_general(ids, (int)count, ids[0]);    /* (a polygon's provoking vertex: its first) */
}

static int fast_seq(GLenum mode, GLsizei count, const GLint *idx, GLint first)
{
    /* The vertices' slots; with indices, copies (a slot may be refilled
     * within the sequence). Consecutive vertices (count <= FAST_SLOTS) never
     * share a slot. */
    static const fast_vtx *V[SEQ_MAX];
    static fast_vtx cp[SEQ_MAX];
    const int fan = mode != GL_TRIANGLE_STRIP, flat = dgl_gl.shade_model == GL_FLAT;
    int32_t su = 0, sv = 0, su1 = 0, sv1 = 0;
    uint32_t *d;
    GLsizei i;
    int dw;
    if (count < 5 || count > SEQ_MAX || dgl_gl.fog || (flat && (mode != GL_POLYGON || !(seq_kinds & 4))) ||
        !(seq_kinds & (fan ? 1 : 2)))
        return 0;

    for (i = 0; i < count; i++) {
        const fast_vtx *f = fast_get(idx ? idx[i] : first + i);
        if (f->oc)
            return 0;
        if (idx) {
            cp[i] = *f;
            f = &cp[i];
        }
        V[i] = f;
    }
    {
    DGL_FINE_SCOPE(PROF_D_FTRI);
    for (i = 0; i + 2 < count; i++) {   /* fast_tri's triangles: none zero in area, none culled */
        const int a = fan ? 0 : (i & 1) ? i + 1 : i, b = fan ? i + 1 : (i & 1) ? i : i + 1, c = i + 2;
        const int64_t area2 = (int64_t)(V[b]->X16 - V[a]->X16) * (V[c]->Y16 - V[a]->Y16) - (int64_t)(V[c]->X16 - V[a]->X16) * (V[b]->Y16 - V[a]->Y16);
        if (area2 == 0)
            return 0;
        if (dgl_gl.cull_face) {
            int front = (dgl_gl.front_face == GL_CCW) ? area2 < 0 : area2 > 0;
            if (dgl_gl.cull_mode == GL_FRONT_AND_BACK || (dgl_gl.cull_mode == GL_BACK) != front)
                return 0;
        }
    }
    if (textured == 1) {
        if (!tstate.clamp_u)
            for (su = V[0]->fu, i = 0; i < count; i++) {
                if (V[i]->fu == NO_FLOOR)
                    return 0;
                if (V[i]->fu < su) su = V[i]->fu;
            }
        if (!tstate.clamp_v)
            for (sv = V[0]->fv, i = 0; i < count; i++) {
                if (V[i]->fv == NO_FLOOR)
                    return 0;
                if (V[i]->fv < sv) sv = V[i]->fv;
            }
    }
    if (dual) {
        if (!tstate1.clamp_u)
            for (su1 = V[0]->fu1, i = 0; i < count; i++) {
                if (V[i]->fu1 == NO_FLOOR)
                    return 0;
                if (V[i]->fu1 < su1) su1 = V[i]->fu1;
            }
        if (!tstate1.clamp_v)
            for (sv1 = V[0]->fv1, i = 0; i < count; i++) {
                if (V[i]->fv1 == NO_FLOOR)
                    return 0;
                if (V[i]->fv1 < sv1) sv1 = V[i]->fv1;
            }
    }
    DGL_FINE_SWITCH(PROF_D_RING);
    if (dgl_ablate & 1)
        return 1;
    d = warp_reserve_seq(fan, (int)count, &dw);
    if (!d)
        return 0;
    if (dw == 10)
        for (i = 0; i < count; i++)
            put10(d + 10 * i, &V[i]->w, flat ? V[0]->w.bgra : V[i]->w.bgra, su, sv, su1, sv1);
    else
        for (i = 0; i < count; i++)
            put8(d + 8 * i, &V[i]->w, flat ? V[0]->w.bgra : V[i]->w.bgra, su, sv);
    warp_commit_seq((int)count);
    warp_since_cpu = 1;
    dgl_prims.tris_in += (unsigned)(count - 2);
    dgl_prims.seqs++;
    return 1;
    }
}

/* A quad's vertex i, which only one of its two triangles has, with an outcode: whether its position isn't finite
 * (the general path's transform, the same values). Then the whole quad is dropped: the triangle without the vertex
 * would draw (docs/backend-interface.md, "Non-finite vertices"). A vertex both triangles have drops both on the
 * general path. */
static DGL_COLD int fast_quad_nf(GLint i)
{
    dgl_vin in;
    dgl_cvtx c;
    dgl_vertex_of(i, &in);
    dgl_transform(&in, &c);
    if (!dgl_nf4(&c.x))
        return 0;
    if (dgl_nf_hook)
        dgl_nf_hook(&c.x, i, DGL_NF_FAST);
    return 1;
}

static int emit_fast(GLenum mode, GLsizei count, const GLint *idx, GLint first)
{
    GLsizei i;
    if (!warp_now || !dgl_gl.tex_identity || map0_unit ||
        (dual && (map1_copy || !dgl_gl.tex1_identity ||
                  (dgl_pl_t1.on && (dgl_pl_t1.type != GL_FLOAT || dgl_pl_t1.size < 2)))) ||
        (dgl_gl.offset_fill && (dgl_gl.offset_factor != 0.0f || dgl_gl.offset_units != 0.0f)) ||
        dgl_pl_v.type != GL_FLOAT || dgl_pl_v.size < 3 ||
        (dgl_pl_c.on && dgl_pl_c.type != GL_UNSIGNED_BYTE && dgl_pl_c.type != GL_FLOAT) ||
        (dgl_pl_c.on && dgl_pl_c.size < 3) ||
        (dgl_pl_t.on && (dgl_pl_t.type != GL_FLOAT || dgl_pl_t.size < 2)))
        return 0;
    switch (mode) {
    case GL_TRIANGLES: case GL_TRIANGLE_STRIP: case GL_TRIANGLE_FAN:
    case GL_QUADS: case GL_QUAD_STRIP: case GL_POLYGON:
        break;
    default:
        return 0;
    }
    if (dgl_ablate & 2)
        return 1;
    DGL_FINE_SCOPE(PROF_D_BATCH);
    if (++fgen == 0) {                          /* (a wrapped generation: every slot stale) */
        memset(fv, 0, sizeof fv);
        fgen = 1;
    }
    fm = dgl_mvp()->m;
    fmv = dgl_gl.mv.stack[dgl_gl.mv.depth - 1].m;
    /* The current colour and coordinates stand in for an array that is off
     * (fast_get); immediate mode's vertices carry their own (plan_imm). */
    fcol = dgl_pl_c.on && !dgl_pl_c.uniform;
    if (!dgl_pl_c.on)
        fbgra = byte_of(dgl_gl.cur_color[2] * 255.0f) | (byte_of(dgl_gl.cur_color[1] * 255.0f) << 8) |
                (byte_of(dgl_gl.cur_color[0] * 255.0f) << 16) | (byte_of(dgl_gl.cur_color[3] * 255.0f) << 24);
    else if (!fcol) {                           /* (immediate mode's one colour: fast_get's conversion, once) */
        const float *c = (const float *)dgl_pl_c.p;
        volatile float r = c[0] * 255.0f, g = c[1] * 255.0f, b = c[2] * 255.0f, a = c[3] * 255.0f;
        fbgra = byte_of(b) | (byte_of(g) << 8) | (byte_of(r) << 16) | (byte_of(a) << 24);
    }
    if (!dgl_pl_t.on) {
        fs0 = dgl_gl.cur_tex[0] * tex_scale_s;
        ft0 = dgl_gl.cur_tex[1] * tex_scale_t;
    }
    if (!dgl_pl_t1.on) {
        fs1 = dgl_gl.cur_tex1[0] * tex_scale_s1;
        ft1 = dgl_gl.cur_tex1[1] * tex_scale_t1;
    }
#define I(k) (idx ? idx[k] : first + (k))
    switch (mode) {
    case GL_TRIANGLES:
        for (i = 0; i + 2 < count; i += 3)
            fast_tri(I(i), I(i + 1), I(i + 2), I(i + 2));
        break;
    case GL_TRIANGLE_STRIP:
        if (fast_seq(mode, count, idx, first))
            break;
        for (i = 0; i + 2 < count; i++) {
            if (i & 1) fast_tri(I(i + 1), I(i), I(i + 2), I(i + 2));
            else       fast_tri(I(i), I(i + 1), I(i + 2), I(i + 2));
        }
        break;
    case GL_TRIANGLE_FAN:
        if (fast_seq(mode, count, idx, first))
            break;
        for (i = 1; i + 1 < count; i++)
            fast_tri(I(0), I(i), I(i + 1), I(i + 1));
        break;
    case GL_QUADS:
        for (i = 0; i + 3 < count; i += 4) {
            if (__builtin_expect(fast_get(I(i + 1))->oc, 0) && fast_quad_nf(I(i + 1)))
                continue;                       /* (not finite: the whole quad dropped) */
            if (__builtin_expect(fast_get(I(i + 3))->oc, 0) && fast_quad_nf(I(i + 3)))
                continue;
            fast_tri(I(i), I(i + 1), I(i + 2), I(i + 3));
            fast_tri(I(i), I(i + 2), I(i + 3), I(i + 3));
        }
        break;
    case GL_QUAD_STRIP:
        for (i = 0; i + 3 < count; i += 2) {
            if (__builtin_expect(fast_get(I(i + 1))->oc, 0) && fast_quad_nf(I(i + 1)))
                continue;
            if (__builtin_expect(fast_get(I(i + 2))->oc, 0) && fast_quad_nf(I(i + 2)))
                continue;
            fast_tri(I(i), I(i + 1), I(i + 3), I(i + 3));
            fast_tri(I(i), I(i + 3), I(i + 2), I(i + 3));
        }
        break;
    case GL_POLYGON:
        if (fast_seq(mode, count, idx, first) || fast_poly_general(mode, count, idx, first))
            break;
        for (i = 1; i + 1 < count; i++)
            fast_tri(I(0), I(i), I(i + 1), I(0));
        break;
    }
#undef I
    return 1;
}

/* ---- Lines and points: one-pixel screen-space quads (PRD §7) ------------ */
static void quad(proj *a, proj *b, double ox, double oy)
{
    proj q[4];
    q[0] = *a; q[1] = *b; q[2] = *b; q[3] = *a;
    q[0].x -= ox; q[0].y -= oy; q[1].x -= ox; q[1].y -= oy;
    q[2].x += ox; q[2].y += oy; q[3].x += ox; q[3].y += oy;
    {
        int i;
        for (i = 0; i < 4; i++) {
            q[i].v.X16 = mga_irint_nearest(q[i].x * 16.0);
            q[i].v.Y16 = mga_irint_nearest(q[i].y * 16.0);
        }
    }
    draw_projected(&q[0], &q[1], &q[2], NULL);
    draw_projected(&q[0], &q[2], &q[3], NULL);
}

static void emit_line(const dgl_cvtx *a, const dgl_cvtx *b)
{
    dgl_cvtx in[3], out[9];
    proj p0, p1;
    int n;
    double dx, dy, hw;
    PROF_SCOPE(PROF_D_SETUP);
    /* Clip the segment as a degenerate triangle, keep the first two outputs. */
    in[0] = *a; in[1] = *b; in[2] = *b;
    if (dgl_gl.shade_model == GL_FLAT) {
        in[0].r = b->r; in[0].g = b->g; in[0].b = b->b; in[0].a = b->a;
    }
    n = dgl_clip_polygon(in, 3, out, guard_x, guard_y);
    if (n < 2)
        return;
    project(&out[0], &p0);
    project(&out[1], &p1);
    tri_offset = 0.0f;
    dx = p1.x - p0.x; dy = p1.y - p0.y;
    hw = 0.5 * (dgl_gl.line_width < 1.0f ? 1.0 : dgl_gl.line_width);
    if (fabs(dx) >= fabs(dy))
        quad(&p0, &p1, 0.0, hw);              /* x-major: widen vertically */
    else
        quad(&p0, &p1, hw, 0.0);
}

static void emit_point(const dgl_cvtx *a)
{
    proj p, q;
    double s = dgl_gl.point_size < 1.0f ? 1.0 : dgl_gl.point_size;   /* a square s pixels wide */
    PROF_SCOPE(PROF_D_SETUP);
    if (dgl_outcode(a, guard_x, guard_y))
        return;
    project(a, &p);
    tri_offset = 0.0f;
    p.x -= 0.5 * s;
    q = p;
    q.x += s;
    quad(&p, &q, 0.0, 0.5 * s);
}

static void emit_end(void) { }

/* The CPU's setup from now on (GLOS windows). */
static void dgl_emit_no_warp(void)
{
    if (warp_tris || warp_failures)
        warp_stop();
    warp_on = warp_now = 0;
    dgl_gl.dirty |= DGL_DIRTY_REGS;
}

void dgl_emit_install(void)
{
    const char *e = getenv("DGL_WARP");
    /* (Z24: the depth in a word's top 24 bits, so 0xFFFFFF00 at the far plane, Mesa's clear scale; a unit of depth is
     * 256, as Z32's is for the WARP's 24-bit float) */
    zmax = rg_mga.zbits == 32 ? 4294967295.0 : rg_mga.zbits == 24 ? 4294967040.0 : 65535.0;
    zinv = 1.0 / zmax;
    zstep = rg_mga.zbits >= 24 ? 256.0 : 1.0;
    if (rg_mga_cpu_setup)
        dgl_emit_no_warp();                     /* (a GLOS window: the CPU's setup; hal/src/rg/mga_glwin.c) */
    warp_on = !(e && *e == '0') && warp_available() && !rg_mga_cpu_setup;  /* (not in such a window) */
    e = getenv("DGL_WARPDMA");
    warp_use_dma = !(e && *e == '0');          /* DGL_WARPDMA=0: vertices by the CPU, no DMA stream */
    e = getenv("DGL_TRILOG");
    tri_log = e && *e == '1';
#ifdef MGA_TRACE_MMIO
    e = getenv("DGL_STATEDUMP");
    state_dump_at = e ? strtoul(e, NULL, 10) : 0;
#endif
    e = getenv("DGL_TRISYNC");
    tri_sync = e && *e == '1';
    e = getenv("DGL_NOFOG");
    no_fog = e && *e == '1';
    e = dgl_mga_warp_env("DGL_WARPCACHE");      /* (getenv, and DGL_WARPDRAIN and DGL_WARPSTALL_MS: backend.c) */
    warp_ucode_cache = !(e && *e == '0');       /* the G400's pipes from memory (no reloads); DGL_WARPCACHE=0: loaded */
    e = getenv("DGL_AGP");
    warp_use_agp = !(e && *e == '0');          /* DGL_AGP=0: cached rings fetched by PCI, under GLOS too */
    warp_agp_rate = e && (*e == '1' || *e == '2') ? *e - '0' : 0;   /* DGL_AGP=1 or 2: at most 1x or 2x */
    if ((e = getenv("DGL_SEQ")) != NULL)
        seq_kinds = atoi(e) & 7;
    if ((e = getenv("DGL_KICK")) != NULL && atoi(e) >= 512)
        warp_kick_bytes = (uint32_t)atoi(e);    /* (tuning: vertex bytes between kicks) */
    if ((e = getenv("DGL_RING")) != NULL && atoi(e) >= 32768)
        warp_ring_bytes = (uint32_t)atoi(e);    /* (tuning: the rings' size at most) */
    warp_now = warp_since_cpu = 0;
    e = getenv("DGL_COMBINER");
    force_combiner = e && *e && *e != '0';
    e = getenv("DGL_TC2_EXTRA");
    tc2_extra = e && *e && mga.has_dual_tex ? (uint32_t)strtoul(e, NULL, 16) : 0;
    e = getenv("DGL_POLYCLIP");
    poly_whole = !(e && *e == '0');
    e = getenv("DGL_GUARD_PX");
    guard_px = e && atoi(e) > 0 && atoi(e) <= 2000 ? (float)atoi(e) : 2000.0f;
    dgl_sink.begin = emit_begin;
    dgl_sink.triangle = emit_triangle;
    dgl_sink.polygon = emit_polygon;
    e = getenv("DGL_FAST");
    dgl_sink.fast = e && *e == '0' ? NULL : emit_fast;     /* DGL_FAST=0: the general path only */
    dgl_sink.line = emit_line;
    dgl_sink.point = emit_point;
    dgl_sink.end = emit_end;
}

/* ---- Clears -------------------------------------------------------------- */
void dgl_mga_clear(GLbitfield mask)
{
    int x0, y0, x1, y1;
    PROF_SCOPE(PROF_D_CLEAR);
    DGL_FPU_ENTER();
    DGL_GPU_ENTER();
    if (dgl_dev->flip_poll)
        dgl_dev->flip_poll();
    scissor_rows(&x0, &y0, &x1, &y1);
    engine_set_clip(x0, y0, x1, y1);
    /* Clears are engine fills: no blending or fog; the colour mask applies. */
    regs_forget();                      /* (ALPHACTRL and PLNWT below) */
    engine_set_maccess_flags(0);
    fifo_reserve(2);
    MGA_WR32(MGAREG_ALPHACTRL, mga.has_alpha_blend ? ALPHACTRL_SRC(BLEND_ONE) | ALPHACTRL_DST(BLEND_ZERO)
                                                   : ALPHACTRL_G100_FIXED);
    plnwt_write(plnwt_for());
    if (mask & GL_COLOR_BUFFER_BIT) {
        if (rg_mga.bpp == 32) {
            uint32_t r = (uint32_t)mga_lrintf(dgl_gl.clear_color[0] * 255.0f);
            uint32_t g = (uint32_t)mga_lrintf(dgl_gl.clear_color[1] * 255.0f);
            uint32_t b = (uint32_t)mga_lrintf(dgl_gl.clear_color[2] * 255.0f);
            uint32_t a = (uint32_t)mga_lrintf(dgl_gl.clear_color[3] * 255.0f);
            engine_fill(x0, y0, x1 - x0, y1 - y0, (a << 24) | (r << 16) | (g << 8) | b);
        } else {
            uint32_t r = (uint32_t)mga_lrintf(dgl_gl.clear_color[0] * 31.0f);
            uint32_t g = (uint32_t)mga_lrintf(dgl_gl.clear_color[1] * 63.0f);
            uint32_t b = (uint32_t)mga_lrintf(dgl_gl.clear_color[2] * 31.0f);
            engine_fill(x0, y0, x1 - x0, y1 - y0, (r << 11) | (g << 5) | b);
        }
    }
    {
        /* Depth and (Z24) the stencil in one fill of the depth buffer, each by its plane mask: the depth's top 24 bits,
         * the stencil's byte under its write mask (GL). */
        const int zs = rg_mga.zbits == 24 && rg_mga.z_off;
        const int dz = (mask & GL_DEPTH_BUFFER_BIT) && rg_mga.z_off && dgl_gl.depth_mask;
        const uint32_t sw = zs && (mask & GL_STENCIL_BUFFER_BIT) ? dgl_gl.stencil_writemask & 255u : 0;
        if (dz || sw) {
            /* (through a double: lrint's long is 32 bits here, and Z32's top values don't fit one) */
            double d = dgl_gl.clear_depth < 0 ? 0 : dgl_gl.clear_depth > 1 ? zmax : dgl_gl.clear_depth * zmax + 0.5;
            uint32_t v = d >= zmax ? (uint32_t)zmax : (uint32_t)d, pw = 0xFFFFFFFFu;
            if (zs) {
                v = (v & 0xFFFFFF00u) | ((uint32_t)dgl_gl.clear_stencil & 255u);
                pw = (dz ? 0xFFFFFF00u : 0) | sw;
            }
            fifo_reserve(1);
            plnwt_write(pw);
            engine_fill_depth(x0, y0, x1 - x0, y1 - y0, v);
        }
    }
    dgl_gl.dirty |= DGL_DIRTY_RASTER | DGL_DIRTY_TARGET;
    DGL_FPU_LEAVE();
}

/* GL_DGL_texture_env_exact (backend.h's env_exact; gl/src/gl/envexact.c): GL unit `unit`'s environment as validation
 * (begin) would draw it now. On the G400 family the combiner draws it where validation takes the combiner (two textures,
 * DGL_COMBINER=1, or an environment TEXCTL's modulate and replace can't do: dgl_env_needs_combiner): exact where
 * dgl_stage_word makes its stage word, else GL_MODULATE (stage_word above says so): GL_INTERPOLATE_ARB,
 * GL_CONSTANT_ARB, two sources other than the texture, x4 on an add, GL_BLEND with a colour. Otherwise, and on the
 * G200 and G100 (one unit, no combiner), TEXCTL's modulate or replace draw it, the alpha the modulated one or the
 * texel's (ALPHACTRL's alphasel): GL_MODULATE exact; GL_REPLACE only of a texture with colour and alpha (an alpha
 * texture's colour is its texels' white, an RGB or luminance texture's alpha its 1: GL takes the fragment's; 86Box's
 * TW16 texel has alpha 255 too); GL_DECAL never (the texel's alpha, GL's the fragment's; of a texture with alpha the
 * G200's decal blend mixes the colour right, the G100 draws the texel); GL_BLEND as GL_MODULATE (said there).
 * DGL_COLD, no constants, and last in the file: nothing of it in this file's .text, and GCC's order of the functions
 * before it as it was (one placed beside stage_word moved them), so the drawing code keeps its places. */
DGL_COLD_ONCE int dgl_mga_env_exact(int unit)
{
    const dgl_texenv *e = dgl_tex_env(unit);
    dgl_texture *t = dgl_unit_texture(unit), none;
    const GLenum env = e->mode;
    uint32_t w;
    int two;
    if (!t) {
        memset(&none, 0, sizeof none);  /* (no texture: as RGBA, DGL_IF_RGBA) */
        t = &none;
    }
    two = dgl_texture_units() > 1 && (unit ? dgl_gl.texture_2d && dgl_unit_texture(0)
                                           : dgl_gl.texture_2d1 && dgl_unit_texture(1));
    if (mga.has_dual_tex && (two || force_combiner || dgl_env_needs_combiner(env, t)))
        return dgl_stage_word(unit, e, t, &w);
    if (env == GL_REPLACE)
        return t->level[0].ifc != DGL_IF_ALPHA && t->level[0].ifc != DGL_IF_RGB && t->level[0].ifc != DGL_IF_LUMINANCE;
    return env == GL_MODULATE;
}
