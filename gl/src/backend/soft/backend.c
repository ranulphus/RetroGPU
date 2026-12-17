/* backend.c - GL's software drawing back end (backend.h; docs/b2.md): GL's
 * state turned into the software core's (hal/src/soft), clip-space vertices
 * clipped (the shared clipper, a guard band of 8: the core clips its spans
 * to the scissor cut to the viewport), projected to window space, culled,
 * offset; drawn into the buffers in system memory a device gives
 * (rg/softbuf.h: the memory device now, B3's software device next). */
#include "../backend.h"
#include "../../dgl/dgl.h"
#include "../../gl/gl_draw.h"
#include "../../gl/gl_prog.h"
#include "../../gl/progparse.h"
#include "rg/softbuf.h"
#include "soft/soft.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GUARD 8.0f                      /* NDC units either side: the clipper's planes beyond the viewport */

static soft_target tg;
static soft_state st;

static int format_of(int bpp) { return bpp == 32 ? SOFT_XRGB8888 : bpp == 8 ? SOFT_RGB332 : SOFT_RGB565; }

/* ---- Textures ------------------------------------------------------------ */

/* A texture's part here: the core's view of GL's own RGBA8 levels (no copy;
 * colour-index levels expanded through their palette). */
typedef struct {
    soft_texture st;
    uint8_t *expanded[SOFT_MAX_LEVELS];
    int expanded_bytes[SOFT_MAX_LEVELS];
    const dgl_palette *pal;
    unsigned pal_gen;
    int complete;
    int used;                           /* prepared for drawing in epoch `epoch` (the core's tiles) */
    unsigned epoch;
} stex;

/* Drawing the core has kept that samples x's texels is done now (before
 * they change or go). */
static void unkeep(const stex *x)
{
    if (x && x->used && x->epoch == soft_epoch() && soft_pending())
        soft_flush();
}

static int is_mip(GLenum f) { return f >= GL_NEAREST_MIPMAP_NEAREST && f <= GL_LINEAR_MIPMAP_LINEAR; }

static int filter_of(GLenum f)
{
    switch (f) {
    case GL_NEAREST: return SOFT_NEAREST;
    case GL_LINEAR: return SOFT_LINEAR;
    case GL_NEAREST_MIPMAP_NEAREST: return SOFT_NEAREST_MIPMAP_NEAREST;
    case GL_LINEAR_MIPMAP_NEAREST: return SOFT_LINEAR_MIPMAP_NEAREST;
    case GL_NEAREST_MIPMAP_LINEAR: return SOFT_NEAREST_MIPMAP_LINEAR;
    default: return SOFT_LINEAR_MIPMAP_LINEAR;
    }
}

static int wrap_of(GLenum w)
{
    return w == GL_CLAMP ? SOFT_CLAMP : w == GL_CLAMP_TO_EDGE ? SOFT_CLAMP_TO_EDGE
         : w == GL_CLAMP_TO_BORDER_ARB ? SOFT_CLAMP_TO_BORDER : SOFT_REPEAT;
}

static int log2_floor(int v) { int l = 0; while ((2 << l) <= v) l++; return l; }   /* (D10b: GL's level count, NPOT) */

/* Levels (a 2D texture's, or a cube face's) as the core samples them, into x: NULL when they are not complete
 * (GL: texturing is then as if disabled for its unit). dirty: GL's levels changed since x was made. */
static const soft_texture *prepare_levels(stex *x, dgl_texture *t, const dgl_level *lv, const dgl_palette *pal,
                                          int dirty)
{
    int l, n = 0, maxl;
    if (dirty || (pal && (pal != x->pal || pal->gen != x->pal_gen))) {
        maxl = t->max_level < SOFT_MAX_LEVELS - 1 ? t->max_level : SOFT_MAX_LEVELS - 1;
        for (l = 0; l <= maxl; l++) {
            const dgl_level *L = &lv[l];
            if (!DGL_LEVEL_DEFINED(L))
                break;
            if (l && (L->w != (lv[l - 1].w > 1 ? lv[l - 1].w / 2 : 1) ||
                      L->h != (lv[l - 1].h > 1 ? lv[l - 1].h / 2 : 1)))
                break;
            if (L->idx) {
                int bytes = L->w * L->h * 4, i;
                if (!pal)
                    break;
                unkeep(x);                      /* (the expanded texels are rewritten in place) */
                if (x->expanded_bytes[l] < bytes) {
                    uint8_t *p = (uint8_t *)realloc(x->expanded[l], (size_t)bytes);
                    if (!p)
                        break;
                    x->expanded[l] = p, x->expanded_bytes[l] = bytes;
                }
                for (i = 0; i < L->w * L->h; i++)
                    memcpy(x->expanded[l] + i * 4, dgl_palette_texel(pal, L->idx[i]), 4);
                x->st.level[l].rgba = x->expanded[l];
            } else
                x->st.level[l].rgba = L->rgba;
            x->st.level[l].w = L->w;
            x->st.level[l].h = L->h;
            n++;
            if (L->w == 1 && L->h == 1)
                break;
        }
        x->st.levels = n;
        {
            int want = log2_floor(lv[0].w > lv[0].h ? lv[0].w : lv[0].h);
            if (want > t->max_level)
                want = t->max_level;
            x->complete = n > 0 && (!is_mip(t->min_filter) || n - 1 >= want);
        }
        x->pal = pal;
        x->pal_gen = pal ? pal->gen : 0;
    }
    x->st.wrap_s = wrap_of(t->wrap_s);
    x->st.wrap_t = wrap_of(t->wrap_t);
    x->st.min_filter = filter_of(t->min_filter);
    x->st.mag_filter = filter_of(t->mag_filter);
    memcpy(x->st.border, t->border, sizeof x->st.border);
    x->st.depth = lv[0].ifc == DGL_IF_DEPTH;    /* (D10: GL's 32-bit depths, read in place as the rest) */
    x->st.depth_mode = t->depth_mode == GL_INTENSITY ? SOFT_DM_INTENSITY : t->depth_mode == GL_ALPHA ? SOFT_DM_ALPHA
                     : SOFT_DM_LUMINANCE;
    x->st.compare = x->st.depth && t->compare_mode == GL_COMPARE_R_TO_TEXTURE_ARB ? 1 + (int)(t->compare_func - GL_NEVER)
                  : 0;
    x->st.unnorm = t->target == GL_TEXTURE_RECTANGLE_ARB;   /* (D10b: level 0 only, texel coordinates) */
    if (!is_mip(t->min_filter) && x->st.levels > 1)
        x->st.levels = 1;                       /* (re-made from the levels when the filter goes back to a mipmap one) */
    x->used = 1;
    x->epoch = soft_epoch();
    return x->complete ? &x->st : NULL;
}

/* The texture's part (t->be): one stex, or six for a cube map (its faces in GL's order). */
static stex *part(dgl_texture *t, int n)
{
    if (!t->be) {
        if (!(t->be = calloc((size_t)n, sizeof(stex))))
            return NULL;
        t->dirty = 1;
    }
    return (stex *)t->be;
}

static const soft_texture *prepare(dgl_texture *t)
{
    stex *x = part(t, 1);
    const soft_texture *r;
    if (!x)
        return NULL;
    r = prepare_levels(x, t, t->level, t->level[0].idx ? dgl_palette_for(t) : NULL, t->dirty);
    t->dirty = 0;
    return r;
}

/* A cube map's six faces (soft.h's soft_stage.cube); 0 when a face isn't complete. */
static int prepare_cube(dgl_texture *t, const soft_texture *faces[6])
{
    stex *x = part(t, 6);
    int f, ok = 1;
    if (!x)
        return 0;
    for (f = 0; f < 6; f++)
        if (!(faces[f] = prepare_levels(&x[f], t, DGL_FACE_LEVEL(t, f, 0), NULL, t->dirty)))
            ok = 0;
    t->dirty = 0;
    return ok;
}

/* ---- Environments in combine terms --------------------------------------- */

static void comb(soft_combine *c, int f, int s0, int o0, int s1, int o1, int s2, int o2)
{
    c->func = f, c->src[0] = s0, c->op[0] = o0, c->src[1] = s1, c->op[1] = o1, c->src[2] = s2, c->op[2] = o2;
    c->scale = 1.0f;
}

static int src_of(GLenum s)
{
    return s == GL_TEXTURE ? SOFT_S_TEXTURE : s == GL_CONSTANT_ARB ? SOFT_S_CONSTANT
         : s == GL_PRIMARY_COLOR_ARB ? SOFT_S_PRIMARY : SOFT_S_PREVIOUS;
}

static int op_of(GLenum o)
{
    return o == GL_SRC_COLOR ? SOFT_O_COLOR : o == GL_ONE_MINUS_SRC_COLOR ? SOFT_O_ONE_MINUS_COLOR
         : o == GL_SRC_ALPHA ? SOFT_O_ALPHA : SOFT_O_ONE_MINUS_ALPHA;
}

static int func_of(GLenum f)
{
    switch (f) {
    case GL_REPLACE: return SOFT_C_REPLACE;
    case GL_MODULATE: return SOFT_C_MODULATE;
    case GL_ADD: return SOFT_C_ADD;
    case GL_ADD_SIGNED_ARB: return SOFT_C_ADD_SIGNED;
    case GL_INTERPOLATE_ARB: return SOFT_C_INTERPOLATE;
    case GL_DOT3_RGB_ARB: return SOFT_C_DOT3_RGB;
    case GL_DOT3_RGBA_ARB: return SOFT_C_DOT3_RGBA;
    default: return SOFT_C_SUBTRACT;
    }
}

/* GL 1.1's environments (with GL_ADD and GL_ARB_texture_env_combine) by the
 * texture's base format. GL keeps the levels reduced to their format as
 * RGBA8 (an ALPHA texture's colour white, a LUMINANCE one's alpha opaque),
 * so MODULATE and DECAL are RGBA's formulas for every format; REPLACE, BLEND
 * and ADD take the format's exceptions. */
static void env_stage(soft_stage *st, const dgl_texenv *e, int ifc)
{
    const int T = SOFT_S_TEXTURE, P = SOFT_S_PREVIOUS, K = SOFT_S_CONSTANT;
    const int C = SOFT_O_COLOR, A = SOFT_O_ALPHA;
    int i;
    for (i = 0; i < 4; i++)
        st->constant[i] = e->color[i];
    switch (e->mode) {
    case GL_COMBINE_ARB:
        comb(&st->rgb, func_of(e->combine_rgb), src_of(e->src_rgb[0]), op_of(e->op_rgb[0]), src_of(e->src_rgb[1]),
             op_of(e->op_rgb[1]), src_of(e->src_rgb[2]), op_of(e->op_rgb[2]));
        comb(&st->alpha, func_of(e->combine_alpha), src_of(e->src_alpha[0]), op_of(e->op_alpha[0]),
             src_of(e->src_alpha[1]), op_of(e->op_alpha[1]), src_of(e->src_alpha[2]), op_of(e->op_alpha[2]));
        st->rgb.scale = e->rgb_scale;
        st->alpha.scale = e->alpha_scale;
        return;
    case GL_REPLACE:
        comb(&st->rgb, SOFT_C_REPLACE, ifc == DGL_IF_ALPHA ? P : T, C, P, C, P, C);
        comb(&st->alpha, SOFT_C_REPLACE, ifc == DGL_IF_LUMINANCE || ifc == DGL_IF_RGB ? P : T, A, P, A, P, A);
        return;
    case GL_DECAL:
        if (ifc == DGL_IF_RGB || ifc == DGL_IF_RGBA || ifc == DGL_IF_RGB5_A1 || ifc == DGL_IF_INDEX)
            comb(&st->rgb, SOFT_C_INTERPOLATE, T, C, P, C, T, A);
        else
            comb(&st->rgb, SOFT_C_REPLACE, P, C, P, C, P, C);   /* (undefined in GL for other formats: unchanged) */
        comb(&st->alpha, SOFT_C_REPLACE, P, A, P, A, P, A);
        return;
    case GL_BLEND:
        if (ifc == DGL_IF_ALPHA)
            comb(&st->rgb, SOFT_C_REPLACE, P, C, P, C, P, C);
        else
            comb(&st->rgb, SOFT_C_INTERPOLATE, K, C, P, C, T, C);
        if (ifc == DGL_IF_INTENSITY)
            comb(&st->alpha, SOFT_C_INTERPOLATE, K, A, P, A, T, A);
        else
            comb(&st->alpha, SOFT_C_MODULATE, T, A, P, A, P, A);
        return;
    case GL_ADD:
        if (ifc == DGL_IF_ALPHA)
            comb(&st->rgb, SOFT_C_REPLACE, P, C, P, C, P, C);
        else
            comb(&st->rgb, SOFT_C_ADD, P, C, T, C, P, C);
        if (ifc == DGL_IF_INTENSITY)
            comb(&st->alpha, SOFT_C_ADD, P, A, T, A, P, A);
        else
            comb(&st->alpha, SOFT_C_MODULATE, T, A, P, A, P, A);
        return;
    default:                                    /* GL_MODULATE */
        comb(&st->rgb, SOFT_C_MODULATE, T, C, P, C, P, C);
        comb(&st->alpha, SOFT_C_MODULATE, T, A, P, A, P, A);
        return;
    }
}

static int bfactor(GLenum f)
{
    switch (f) {
    case GL_ZERO: return SOFT_B_ZERO;
    case GL_ONE: return SOFT_B_ONE;
    case GL_SRC_COLOR: return SOFT_B_SRC_COLOR;
    case GL_ONE_MINUS_SRC_COLOR: return SOFT_B_ONE_MINUS_SRC_COLOR;
    case GL_DST_COLOR: return SOFT_B_DST_COLOR;
    case GL_ONE_MINUS_DST_COLOR: return SOFT_B_ONE_MINUS_DST_COLOR;
    case GL_SRC_ALPHA: return SOFT_B_SRC_ALPHA;
    case GL_ONE_MINUS_SRC_ALPHA: return SOFT_B_ONE_MINUS_SRC_ALPHA;
    case GL_DST_ALPHA: return SOFT_B_DST_ALPHA;
    case GL_ONE_MINUS_DST_ALPHA: return SOFT_B_ONE_MINUS_DST_ALPHA;
    default: return SOFT_B_SRC_ALPHA_SATURATE;
    }
}

static int sop(GLenum o)
{
    switch (o) {
    case GL_ZERO: return SOFT_SO_ZERO;
    case GL_REPLACE: return SOFT_SO_REPLACE;
    case GL_INCR: return SOFT_SO_INCR;
    case GL_DECR: return SOFT_SO_DECR;
    case GL_INVERT: return SOFT_SO_INVERT;
    case GL_INCR_WRAP_EXT: return SOFT_SO_INCR_WRAP;       /* (D9) */
    case GL_DECR_WRAP_EXT: return SOFT_SO_DECR_WRAP;
    default: return SOFT_SO_KEEP;
    }
}

static void stage_for(soft_stage *st, int unit, int on)
{
    dgl_texture *t = NULL;
    const soft_texture *tx = NULL, *faces[6];
    if (dgl_gl.texture_cube[unit] && (t = dgl_unit_cube(unit)) != NULL) {    /* (a cube map over GL_TEXTURE_2D) */
        memset(st, 0, sizeof *st);
        if (!prepare_cube(t, faces))
            return;
        memcpy(st->cube, faces, sizeof faces);
        tx = faces[0];
    } else if (dgl_gl.texture_rect[unit] && (t = dgl_unit_rect(unit)) != NULL) {   /* (D10b: over GL_TEXTURE_2D) */
        tx = prepare(t);
        memset(st, 0, sizeof *st);
    } else {
        t = on ? dgl_unit_texture(unit) : NULL;
        tx = t ? prepare(t) : NULL;
        memset(st, 0, sizeof *st);
    }
    if (!tx)
        return;
    st->tex = tx;
    st->coord = unit;
    st->lod_bias = dgl_tex_lod_bias_on(unit) ? dgl_tex_lod_bias(unit) : 0.0f;
    st->aniso = dgl_tex_aniso_on(t) ? dgl_tex_aniso(t) : 1.0f;
    st->proj = (int)(dgl_gl.tex_proj >> unit & 1u);
    {
        /* (a depth texture reads as its mode's format: luminance, intensity or alpha, for the environment) */
        int ifc = t->level[0].ifc;
        if (ifc == DGL_IF_DEPTH)
            ifc = t->depth_mode == GL_INTENSITY ? DGL_IF_INTENSITY : t->depth_mode == GL_ALPHA ? DGL_IF_ALPHA
                : DGL_IF_LUMINANCE;
        env_stage(st, dgl_tex_env(unit), ifc);
    }
}

/* The buffers drawing goes into now: the window's, or (D10) a framebuffer object's images, GL's own copies drawn into
 * in place, their rows in GL's order (the core's rows go down: the last row first, the pitch negative). With no
 * colour drawn, one scratch row stands for every row (pitch 0) and the colour mask is off (validate). */
static uint8_t *scratch;
static int scratch_w;
static double depth_res;                /* polygon offset's unit: the depth buffer's (an attachment's as its format) */

static void target_now(void)
{
    const dgl_fbo_target *f = dgl_fbo_now();
    memset(&tg, 0, sizeof tg);
    if (f) {
        tg.format = SOFT_RGBA8888;
        tg.width = f->width, tg.height = f->height;
        if (f->draw_color) {
            tg.color = f->color.mem + (size_t)(f->height - 1) * f->width * 4;
            tg.color_pitch = -4 * f->width;
        } else {
            if (scratch_w < f->width) {
                uint8_t *p = (uint8_t *)realloc(scratch, (size_t)f->width * 4);
                if (p)
                    scratch = p, scratch_w = f->width;
            }
            tg.color = scratch, tg.color_pitch = 0;
        }
        if (f->depth.kind) {
            tg.depth = f->depth.mem + (size_t)(f->height - 1) * f->width * 4;
            tg.depth_pitch = -4 * f->width;
            tg.depth_bits = 32;
        }
        if (f->stencil.kind && f->stencil.stencil) {    /* (D10b: a packed image's plane, GL's rows up as the rest) */
            tg.stencil = f->stencil.stencil + (size_t)(f->height - 1) * f->width;
            tg.stencil_pitch = -f->width;
        }
        {
            int bits = f->depth.kind ? dgl_depth_bits(f->depth.ifmt) : 16;
            depth_res = bits >= 32 ? 4294967295.0 : (double)((1u << bits) - 1u);
        }
        soft_target_set(&tg);
        return;
    }
    depth_res = rg_sb.depth_bits == 32 ? 4294967295.0 : 65535.0;
    tg.color = rg_sb_color(dgl_ctx.draw_front);
    tg.color_pitch = rg_sb.pitch;
    tg.format = format_of(rg_sb.bpp);
    tg.depth = rg_sb.depth;
    tg.depth_pitch = rg_sb.depth_pitch;
    tg.depth_bits = rg_sb.depth_bits;
    tg.stencil = rg_sb.stencil;
    tg.stencil_pitch = rg_sb.stencil_pitch;
    tg.width = rg_sb.width;
    tg.height = rg_sb.height;
    soft_target_set(&tg);
}

static void cut(int x0, int y0, int x1, int y1)
{
    if (x0 > st.scissor[0]) st.scissor[0] = x0;
    if (y0 > st.scissor[1]) st.scissor[1] = y0;
    if (x1 < st.scissor[2]) st.scissor[2] = x1;
    if (y1 < st.scissor[3]) st.scissor[3] = y1;
}

/* GL's raster state as the core's. For drawing (draw set) the core's scissor
 * is GL's cut to the viewport's rectangle: GL clips primitives to the view
 * volume, the clipper here keeps a guard band, so the cut is the core's (a
 * wide point or line straddling the viewport's edge is cut there, as on the
 * Matrox path). Clears take GL's scissor alone. */
static void validate(int draw)
{
    int h = dgl_ctx.height;
    memset(&st, 0, sizeof st);
    st.scissor[0] = 0, st.scissor[1] = 0, st.scissor[2] = tg.width, st.scissor[3] = tg.height;
    if (dgl_gl.scissor_test)                    /* (GL's rows go up) */
        cut(dgl_gl.scissor[0], h - (dgl_gl.scissor[1] + dgl_gl.scissor[3]), dgl_gl.scissor[0] + dgl_gl.scissor[2],
            h - dgl_gl.scissor[1]);
    if (draw)
        cut(dgl_gl.viewport[0], h - (dgl_gl.viewport[1] + dgl_gl.viewport[3]), dgl_gl.viewport[0] + dgl_gl.viewport[2],
            h - dgl_gl.viewport[1]);
    if (st.scissor[2] < st.scissor[0]) st.scissor[2] = st.scissor[0];
    if (st.scissor[3] < st.scissor[1]) st.scissor[3] = st.scissor[1];
    st.color_mask = (dgl_gl.color_mask[0] ? 1u : 0) | (dgl_gl.color_mask[1] ? 2u : 0) | (dgl_gl.color_mask[2] ? 4u : 0) |
                    (dgl_gl.color_mask[3] ? 8u : 0);
    if (tg.color_pitch == 0 && dgl_fbo_bound)
        st.color_mask = 0;                      /* (D10: a framebuffer drawing no colour) */
    st.smooth = dgl_gl.shade_model != GL_FLAT;
    st.fill_rule = SOFT_FILL_BOTTOM_LEFT;       /* (OpenGL's with y down, as the references draw) */
    st.dither = dgl_gl.dither;
    st.depth_test = dgl_gl.depth_test && tg.depth;
    st.depth_func = (int)(dgl_gl.depth_func - GL_NEVER);
    st.depth_write = dgl_gl.depth_mask;
    stage_for(&st.stage[0], 0, dgl_gl.texture_2d);
    stage_for(&st.stage[1], 1, dgl_gl.texture_2d1);
    st.fog = dgl_gl.fog;
    st.fog_mode = dgl_gl.fog_mode == GL_LINEAR ? SOFT_FOG_LINEAR : dgl_gl.fog_mode == GL_EXP ? SOFT_FOG_EXP : SOFT_FOG_EXP2;
    st.fog_per_vertex = 0;                      /* (per pixel: OSMesa's gallium drivers fog each fragment; t10) */
    st.fog_signed = dgl_gl.fogc_live;           /* (GL_EXT_fog_coord's coordinate as given: Mesa's too) */
    st.fog_start = dgl_gl.fog_start, st.fog_end = dgl_gl.fog_end, st.fog_density = dgl_gl.fog_density;
    st.fog_color[0] = dgl_gl.fog_color[0], st.fog_color[1] = dgl_gl.fog_color[1], st.fog_color[2] = dgl_gl.fog_color[2];
    {
        GLenum f;                               /* (the application's test, or alpha-0 fragments' under blending) */
        GLfloat r;
        st.alpha_test = dgl_alpha_test_eff(&f, &r);
        st.alpha_func = (int)(f - GL_NEVER);
        st.alpha_ref = r;
    }
    st.stencil_test = dgl_gl.stencil_test && tg.stencil;
    st.stencil_func = (int)(dgl_gl.stencil_func - GL_NEVER);
    st.stencil_ref = (unsigned)dgl_gl.stencil_ref & 255u;
    st.stencil_mask = dgl_gl.stencil_mask & 255u;
    st.stencil_writemask = dgl_gl.stencil_writemask & 255u;
    st.stencil_fail = sop(dgl_gl.stencil_fail), st.stencil_zfail = sop(dgl_gl.stencil_zfail);
    st.stencil_zpass = sop(dgl_gl.stencil_zpass);
    /* (D9: the back face's state for back-facing primitives: EXT_stencil_two_side's own while its test is on, else
     * ATI_separate_stencil's (the front's, unless set apart)) */
    st.stencil_two_side = 1;
    if (dgl_gl.stencil_two_side) {
        st.bstencil_func = (int)(dgl_gl.stencil_efunc - GL_NEVER);
        st.bstencil_ref = (unsigned)dgl_gl.stencil_eref & 255u, st.bstencil_mask = dgl_gl.stencil_emask & 255u;
        st.bstencil_writemask = dgl_gl.stencil_ewritemask & 255u;
        st.bstencil_fail = sop(dgl_gl.stencil_efail), st.bstencil_zfail = sop(dgl_gl.stencil_ezfail);
        st.bstencil_zpass = sop(dgl_gl.stencil_ezpass);
    } else {
        st.bstencil_func = (int)(dgl_gl.stencil_bfunc - GL_NEVER);
        st.bstencil_ref = (unsigned)dgl_gl.stencil_bref & 255u, st.bstencil_mask = dgl_gl.stencil_bmask & 255u;
        st.bstencil_writemask = dgl_gl.stencil_bwritemask & 255u;
        st.bstencil_fail = sop(dgl_gl.stencil_bfail), st.bstencil_zfail = sop(dgl_gl.stencil_bzfail);
        st.bstencil_zpass = sop(dgl_gl.stencil_bzpass);
    }
    st.blend = dgl_gl.blend;
    st.blend_src = bfactor(dgl_gl.blend_src), st.blend_dst = bfactor(dgl_gl.blend_dst);
    soft_state_set(&st);
}

static int sb_begin(void)
{
    if (!dgl_ctx.active)
        return 0;
    target_now();
    validate(1);
    return 1;
}

static void sb_end(void) { }

static void project(const dgl_cvtx *c, soft_vertex *v)
{
    double iw = 1.0 / c->w;
    v->x = (float)(dgl_gl.viewport[0] + (c->x * iw + 1.0) * 0.5 * dgl_gl.viewport[2]);
    v->y = (float)(dgl_ctx.height - (dgl_gl.viewport[1] + (c->y * iw + 1.0) * 0.5 * dgl_gl.viewport[3]));
    v->z = (float)(dgl_gl.depth_near + (c->z * iw + 1.0) * 0.5 * (dgl_gl.depth_far - dgl_gl.depth_near));
    v->oow = (float)iw;
    v->r = c->r, v->g = c->g, v->b = c->b, v->a = c->a;
    v->tex[0][0] = c->s, v->tex[0][1] = c->t, v->tex[0][2] = dgl_gl.tex_proj & 1u ? c->q : 1.0f;
    v->tex[1][0] = c->s1, v->tex[1][1] = c->t1, v->tex[1][2] = dgl_gl.tex_proj & 2u ? c->q1 : 1.0f;
    v->texr[0] = c->tr, v->texr[1] = c->tr1;
    v->fog = c->eye_d;
}

/* Polygon offset (GL 1.1): the factor times the triangle's largest depth
 * slope, plus units of the depth buffer's resolution. */
static double offset_for(const soft_vertex *p0, const soft_vertex *p1, const soft_vertex *p2)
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
    return dgl_gl.offset_factor * m + dgl_gl.offset_units / depth_res;
}

static void sb_triangle(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *prov)
{
    dgl_cvtx in[3], out[9];
    soft_vertex v[9];
    double area2;
    int n, i, flat = dgl_gl.shade_model == GL_FLAT;
    dgl_prims.tris_in++;
    if (!(dgl_outcode(a, GUARD, GUARD) | dgl_outcode(b, GUARD, GUARD) | dgl_outcode(c, GUARD, GUARD))) {
        n = 3;                                  /* (wholly inside the guard band: nothing to clip, nothing copied) */
        project(a, &v[0]), project(b, &v[1]), project(c, &v[2]);
        if (flat)
            for (i = 0; i < 3; i++)
                v[i].r = prov->r, v[i].g = prov->g, v[i].b = prov->b, v[i].a = prov->a;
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
            project(&out[i], &v[i]);
    }
    /* Cull on the first three window vertices' winding; y runs down on the
     * screen, so GL's counter-clockwise is area < 0. */
    area2 = (double)(v[1].x - v[0].x) * (v[2].y - v[0].y) - (double)(v[2].x - v[0].x) * (v[1].y - v[0].y);
    if (area2 == 0) {
        dgl_prims.zero_area++;
        return;
    }
    {
        const int front = (dgl_gl.front_face == GL_CCW) ? area2 < 0 : area2 > 0;
        if (dgl_gl.cull_face && (dgl_gl.cull_mode == GL_FRONT_AND_BACK || (dgl_gl.cull_mode == GL_BACK) != front)) {
            dgl_prims.culled++;
            return;
        }
        soft_face(!front);                      /* (D9: two-sided stencil's face) */
    }
    {
        double off = offset_for(&v[0], &v[1], &v[2]);
        if (off != 0)
            for (i = 0; i < n; i++) {
                double z = v[i].z + off;
                v[i].z = (float)(z < 0 ? 0 : z > 1 ? 1 : z);
            }
    }
    for (i = 1; i + 1 < n; i++)
        soft_triangle(&v[0], &v[i], &v[i + 1]);
}

/* A line: clipped as a degenerate triangle (its first two outputs are the
 * segment, in a's direction), flat shading with b's colour. */
static void sb_line(const dgl_cvtx *a, const dgl_cvtx *b)
{
    dgl_cvtx in[3], out[9];
    soft_vertex v[2];
    in[0] = *a; in[1] = *b; in[2] = *b;
    if (dgl_gl.shade_model == GL_FLAT) {
        in[0].r = b->r; in[0].g = b->g; in[0].b = b->b; in[0].a = b->a;
    }
    if (dgl_clip_polygon(in, 3, out, GUARD, GUARD) < 2)
        return;
    project(&out[0], &v[0]);
    project(&out[1], &v[1]);
    soft_face(0);
    soft_line(&v[0], &v[1], dgl_gl.line_width);
}
/* A point: none when its centre is outside the view volume (OpenGL's rule). */
static void sb_point(const dgl_cvtx *a)
{
    soft_vertex v;
    if (dgl_outcode(a, 1.0f, 1.0f))
        return;
    project(a, &v);
    soft_face(0);
    soft_point(&v, dgl_gl.point_size);
}

/* ---- D7-D9: programs' primitives (progdraw.c's wide vertices) ------------------------------------------------ */

/* A wide vertex to the window (x, y down, z, 1/w), with its colours for the face (two-sided) */
static void wproject(const dgl_pvtx *c, double *x, double *y, double *z, double *oow)
{
    const double iw = 1.0 / c->w;
    *x = dgl_gl.viewport[0] + (c->x * iw + 1.0) * 0.5 * dgl_gl.viewport[2];
    *y = dgl_ctx.height - (dgl_gl.viewport[1] + (c->y * iw + 1.0) * 0.5 * dgl_gl.viewport[3]);
    *z = dgl_gl.depth_near + (c->z * iw + 1.0) * 0.5 * (dgl_gl.depth_far - dgl_gl.depth_near);
    *oow = iw;
}

/* The fixed function's fragments from a vertex program's results (units 0 and 1, their q per pixel) */
static void to_soft(const dgl_pvtx *p, const float *col, soft_vertex *v)
{
    double x, y, z, oow;
    int u;
    wproject(p, &x, &y, &z, &oow);
    v->x = (float)x, v->y = (float)y, v->z = (float)z, v->oow = (float)oow;
    v->r = col[0], v->g = col[1], v->b = col[2], v->a = col[3];
    for (u = 0; u < 2; u++) {
        v->tex[u][0] = p->tex[u][0], v->tex[u][1] = p->tex[u][1], v->tex[u][2] = p->tex[u][3];
        v->texr[u] = p->tex[u][2];
    }
    v->fog = p->fog;
}

/* The fragment program's draw: its table and the textures its units read */
static const pir_prog *fprog;
static const float (*fconst)[4];
static int fp_depth;                    /* result.depth written */

static void sample4(pir_quad *q, int unit, int target, int op, const float c[4][4], float out[4][4])
{
    dgl_texture *t;
    int p;
    (void)q;
    memset(out, 0, sizeof(float) * 16);
    for (p = 0; p < 4; p++)
        out[p][3] = 1.0f;
    if (unit >= DGL_IMAGE_UNITS)
        return;
    if (target == PIR_TEX_CUBE) {
        soft_stage stg;
        const soft_texture *faces[6];
        if (!(t = dgl_unit_cube(unit)) || !prepare_cube(t, faces))
            return;
        memset(&stg, 0, sizeof stg);
        memcpy(stg.cube, faces, sizeof faces);
        stg.tex = faces[0];
        stg.lod_bias = dgl_tex_lod_bias_on(unit) ? dgl_tex_lod_bias(unit) : 0.0f;
        stg.aniso = 1.0f;
        for (p = 0; p < 4; p++) {
            double d[3], ddx[3], ddy[3];
            const int px = p & 2, py = p & 1;
            int m;
            for (m = 0; m < 3; m++) {
                d[m] = c[p][m];
                ddx[m] = c[px | 1][m] - c[px][m];
                ddy[m] = c[py | 2][m] - c[py][m];
            }
            if (op == PIR_TXB)
                stg.lod_bias += c[p][3];
            soft_sample_cube(&stg, d, ddx, ddy, out[p]);
            if (op == PIR_TXB)
                stg.lod_bias -= c[p][3];
        }
        return;
    }
    {
        const soft_texture *tx;
        float bias;
        if (!(t = dgl_unit_target_texture(unit, target)) || !(tx = prepare(t)))   /* (D10b: by the target) */
            return;
        bias = dgl_tex_lod_bias_on(unit) ? dgl_tex_lod_bias(unit) : 0.0f;
        for (p = 0; p < 4; p++) {
            const int px = p & 2, py = p & 1;
            if (tx->compare && target >= PIR_TEX_SHADOW1D)
                soft_sample_ref(c[p][2]);       /* (the compare against r: ARB_fragment_program_shadow) */
            soft_sample(tx, bias + (op == PIR_TXB ? c[p][3] : 0.0f), dgl_tex_aniso_on(t) ? dgl_tex_aniso(t) : 1.0,
                        c[p][0], c[p][1], c[px | 1][0] - c[px][0], c[py | 2][0] - c[py][0], c[px | 1][1] - c[px][1],
                        c[py | 2][1] - c[py][1], out[p]);
        }
        if (t->level[0].ifc == DGL_IF_ALPHA || (t->level[0].ifc == DGL_IF_DEPTH && t->depth_mode == GL_ALPHA))
                                                /* (an ALPHA texel is (0, 0, 0, A) to a program, a depth texture's in
                                                 * GL_ALPHA mode too, compared or not, as Mesa's: t81; kept as
                                                 * (1, 1, 1, A) for the core's environments) */
            for (p = 0; p < 4; p++)
                out[p][0] = out[p][1] = out[p][2] = 0.0f;
    }
}

/* The varyings: the two colours, the fog coordinate, eight sets */
enum { V_COL0 = 0, V_COL1 = 4, V_FOG = 8, V_TEX0 = 12, V_N = 44 };

static unsigned shade(void *user, int x, int y, const float vary[4][SOFT_FP_VARY], unsigned cover, float rgba[4][4],
                      double z[4])
{
    float in[4][PIR_FI_COUNT][4], out[4][PIR_FO_COUNT][4];
    pir_quad q;
    int p, u;
    (void)user, (void)cover;
    memset(&q, 0, sizeof q);
    for (p = 0; p < 4; p++) {
        const double sy = y + (p >> 1) + 0.5;
        in[p][PIR_FI_WPOS][0] = (float)(x + (p & 1) + 0.5);
        in[p][PIR_FI_WPOS][1] = (float)(dgl_fbo_bound ? sy : dgl_ctx.height - sy);  /* (GL's rows go up) */
        in[p][PIR_FI_WPOS][2] = (float)z[p], in[p][PIR_FI_WPOS][3] = 1.0f;
        memcpy(in[p][PIR_FI_COL0], &vary[p][V_COL0], 4 * sizeof(float));
        memcpy(in[p][PIR_FI_COL1], &vary[p][V_COL1], 4 * sizeof(float));
        memcpy(in[p][PIR_FI_FOGC], &vary[p][V_FOG], 4 * sizeof(float));
        for (u = 0; u < 8; u++)
            memcpy(in[p][PIR_FI_TEX0 + u], &vary[p][V_TEX0 + 4 * u], 4 * sizeof(float));
        memset(out[p], 0, sizeof out[p]);
        out[p][PIR_FO_COLOR][3] = 1.0f;
        out[p][PIR_FO_DEPTH][2] = (float)z[p];
        q.in[p] = (const float (*)[4])in[p], q.out[p] = out[p];
    }
    q.k = fconst, q.sample = sample4;
    if (pir_run_quad(fprog, &q) != 0)
        return 0;
    for (p = 0; p < 4; p++) {
        memcpy(rgba[p], out[p][PIR_FO_COLOR], sizeof rgba[p]);
        if (fp_depth)
            z[p] = out[p][PIR_FO_DEPTH][2] < 0 ? 0.0 : out[p][PIR_FO_DEPTH][2] > 1 ? 1.0 : out[p][PIR_FO_DEPTH][2];
    }
    return ~q.killed & 15u;
}

static int fp_on(void)
{
    int lo, hi;
    const dgl_program *fp = dgl_prog_current(PIR_FRAGMENT, &lo, &hi);
    if (!fp)
        return 0;
    fprog = &fp->ap->prog;
    fconst = (const float (*)[4])fp->ap->tab.v;
    fp_depth = (int)(fprog->outputs >> PIR_FO_DEPTH & 1u);
    return 1;
}

/* D8's check of progfff.c (DGL_FFF=1): the fixed function's triangles drawn by its fragments as a program */
static int fff_on(void)
{
    int lo, hi;
    const dgl_fff_entry *e;
    if (!dgl_prog_route || dgl_gl.fp_enabled || !(e = dgl_fff_current(&lo, &hi)))
        return 0;
    fprog = &e->prog;
    fconst = (const float (*)[4])e->table.v;
    fp_depth = 0;
    return 1;
}

static void fvert(const dgl_pvtx *p, const float (*col)[4], soft_fvertex *f, double zoff)
{
    double x, y, z, oow;
    int u;
    wproject(p, &x, &y, &z, &oow);
    z += zoff;
    f->x = (float)x, f->y = (float)y, f->z = (float)(z < 0 ? 0 : z > 1 ? 1 : z), f->oow = (float)oow;
    memcpy(&f->v[V_COL0], col[0], 4 * sizeof(float));
    memcpy(&f->v[V_COL1], col[1], 4 * sizeof(float));
    f->v[V_FOG] = p->fog, f->v[V_FOG + 1] = f->v[V_FOG + 2] = 0.0f, f->v[V_FOG + 3] = 1.0f;
    for (u = 0; u < 8; u++)
        memcpy(&f->v[V_TEX0 + 4 * u], p->tex[u], 4 * sizeof(float));
}

static void sb_ptriangle(const dgl_pvtx *a, const dgl_pvtx *b, const dgl_pvtx *c, const dgl_pvtx *prov, int two_side)
{
    const dgl_pvtx *P[3] = { a, b, c };
    double x[3], y[3], z[3], w[3], area2;
    int i, front, flat = dgl_gl.shade_model == GL_FLAT;
    for (i = 0; i < 3; i++)
        wproject(P[i], &x[i], &y[i], &z[i], &w[i]);
    area2 = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    if (area2 == 0)
        return;
    front = (dgl_gl.front_face == GL_CCW) ? area2 < 0 : area2 > 0;
    if (dgl_gl.cull_face && (dgl_gl.cull_mode == GL_FRONT_AND_BACK || (dgl_gl.cull_mode == GL_BACK) != front))
        return;
    soft_face(!front);
    if (fp_on() || fff_on()) {
        soft_fvertex f[3];
        double off;
        soft_vertex sv[3];
        for (i = 0; i < 3; i++) {                       /* (the offset as the fixed function's: from window z) */
            sv[i].x = (float)x[i], sv[i].y = (float)y[i], sv[i].z = (float)z[i];
        }
        off = offset_for(&sv[0], &sv[1], &sv[2]);
        for (i = 0; i < 3; i++) {
            const dgl_pvtx *cs = flat ? prov : P[i];
            fvert(P[i], (const float (*)[4])(two_side && !front ? cs->bcol : cs->col), &f[i], off);
        }
        soft_triangle_fp(&f[0], &f[1], &f[2], V_N, shade, NULL);
        return;
    }
    {
        soft_vertex v[3];
        double off;
        for (i = 0; i < 3; i++) {
            const dgl_pvtx *cs = flat ? prov : P[i];
            to_soft(P[i], (two_side && !front ? cs->bcol : cs->col)[0], &v[i]);
        }
        off = offset_for(&v[0], &v[1], &v[2]);
        if (off != 0)
            for (i = 0; i < 3; i++) {
                const double zz = v[i].z + off;
                v[i].z = (float)(zz < 0 ? 0 : zz > 1 ? 1 : zz);
            }
        soft_triangle(&v[0], &v[1], &v[2]);
    }
}

/* A point: with sprites on, a quad of its exact size (two triangles), GL_COORD_REPLACE_ARB's units' (s, t) running 0..1
 * across it (t down: the upper-left origin); without sprites or a fragment program, the core's own point */
static void sb_ppoint(const dgl_pvtx *a)
{
    const int sprite = dgl_gl.point_sprite;     /* (a quad of the exact size while sprites are on, as Mesa) */
    double x, y, z, oow, h;
    float size = a->psize;
    soft_face(0);
    if (size < 1.0f)
        size = 1.0f;
    if (!sprite && !fp_on()) {
        soft_vertex v;
        to_soft(a, a->col[0], &v);
        soft_point(&v, size);
        return;
    }
    wproject(a, &x, &y, &z, &oow);
    h = size * 0.5;
    {
        static const float cs[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
        int k, u;
        if (fp_on()) {
            soft_fvertex f[4];
            for (k = 0; k < 4; k++) {
                fvert(a, (const float (*)[4])a->col, &f[k], 0.0);
                f[k].x = (float)(x + (cs[k][0] ? h : -h)), f[k].y = (float)(y + (cs[k][1] ? h : -h));
                for (u = 0; u < 8; u++)
                    if (dgl_gl.point_sprite && (dgl_gl.coord_replace >> u & 1u))
                        f[k].v[V_TEX0 + 4 * u] = cs[k][0], f[k].v[V_TEX0 + 4 * u + 1] = cs[k][1],
                        f[k].v[V_TEX0 + 4 * u + 2] = 0.0f, f[k].v[V_TEX0 + 4 * u + 3] = 1.0f;
            }
            soft_triangle_fp(&f[0], &f[1], &f[2], V_N, shade, NULL);
            soft_triangle_fp(&f[0], &f[2], &f[3], V_N, shade, NULL);
        } else {
            soft_vertex v[4];
            for (k = 0; k < 4; k++) {
                to_soft(a, a->col[0], &v[k]);
                v[k].x = (float)(x + (cs[k][0] ? h : -h)), v[k].y = (float)(y + (cs[k][1] ? h : -h));
                for (u = 0; u < 2; u++)
                    if (dgl_gl.coord_replace >> u & 1u)
                        v[k].tex[u][0] = cs[k][0], v[k].tex[u][1] = cs[k][1], v[k].tex[u][2] = 1.0f, v[k].texr[u] = 0;
            }
            soft_triangle(&v[0], &v[1], &v[2]);
            soft_triangle(&v[0], &v[2], &v[3]);
        }
    }
}

/* A line: the core's (a vertex program's results); with a fragment program, a quad of its width across the major
 * axis, as GL widens lines */
static void sb_pline(const dgl_pvtx *a, const dgl_pvtx *b)
{
    soft_face(0);
    if (!fp_on()) {
        soft_vertex v[2];
        to_soft(a, b->col[0], &v[0]);                   /* (flat lines: the second vertex's colour) */
        to_soft(b, b->col[0], &v[1]);
        if (dgl_gl.shade_model != GL_FLAT)
            to_soft(a, a->col[0], &v[0]);
        soft_line(&v[0], &v[1], dgl_gl.line_width);
        return;
    }
    {
        soft_fvertex f[4];
        double xa, ya, za, wa, xb, yb, zb, wb, h = (dgl_gl.line_width < 1 ? 1 : dgl_gl.line_width) * 0.5;
        int xmajor;
        wproject(a, &xa, &ya, &za, &wa);
        wproject(b, &xb, &yb, &zb, &wb);
        xmajor = fabs(xb - xa) >= fabs(yb - ya);
        fvert(a, (const float (*)[4])a->col, &f[0], 0.0);
        f[1] = f[0];
        fvert(b, (const float (*)[4])b->col, &f[2], 0.0);
        f[3] = f[2];
        if (xmajor)
            f[0].y -= (float)h, f[1].y += (float)h, f[2].y += (float)h, f[3].y -= (float)h;
        else
            f[0].x -= (float)h, f[1].x += (float)h, f[2].x += (float)h, f[3].x -= (float)h;
        soft_triangle_fp(&f[0], &f[1], &f[2], V_N, shade, NULL);
        soft_triangle_fp(&f[0], &f[2], &f[3], V_N, shade, NULL);
    }
}

/* D9: occlusion queries: the core's written-pixel count between begin and end (tiles drawn first) */
static uint32_t q_start[64], q_count[64];
static void query_begin(int slot) { soft_flush(); q_start[slot & 63] = soft_count.pixels; }
static void query_end(int slot) { soft_flush(); q_count[slot & 63] = soft_count.pixels - q_start[slot & 63]; }
static int query_poll(int slot, uint32_t *samples, int wait)
{
    (void)wait;
    *samples = q_count[slot & 63];
    return 1;
}

/* DGL_SOFT_TILE: the tiles' side in pixels (gl/docs/b2.md B2.7); 0, the
 * default (the owner's answer after bench-g400 showed tiles slower there,
 * 2026-11-14), draws each primitive at once. DGL_SOFT_EXACT: the core's spans (B2.8):
 * 1 the reference ones (double precision), 2 the general integer ones without
 * the specialised runs; 0 (the default) all of them. DGL_SOFT_MMX=0: no MMX
 * spans (else used where the CPU has MMX). */
static void install(void)
{
    const char *e = getenv("DGL_SOFT_TILE");
    soft_tiles(e && *e ? atoi(e) : 0);
    e = getenv("DGL_SOFT_EXACT");
    soft_exact(e && *e ? atoi(e) : 0);
    e = getenv("DGL_SOFT_MMX");
    soft_mmx(!(e && *e == '0'));
    rg_sb.flush = soft_flush;
    rg_sb.drop = soft_drop;
    dgl_sink.begin = sb_begin;
    dgl_sink.triangle = sb_triangle;
    dgl_sink.fast = NULL;                       /* (the general path only) */
    dgl_sink.polygon = NULL;                    /* (triangle by triangle) */
    dgl_sink.line = sb_line;
    dgl_sink.point = sb_point;
    dgl_sink.ptriangle = sb_ptriangle;          /* (D7-D9: programs' wide vertices) */
    {
        const char *f = getenv("DGL_FFF");      /* (D8: the fixed function's fragments by progfff.c, its check) */
        dgl_prog_route_all = f && f[0] == '1';
        dgl_prog_route_tgt = 0;
        dgl_prog_route_update();
    }
    dgl_sink.pline = sb_pline;
    dgl_sink.ppoint = sb_ppoint;
    dgl_sink.end = sb_end;
}

static void clear(GLbitfield mask)
{
    unsigned what = 0;
    target_now();
    validate(0);
    if (mask & GL_COLOR_BUFFER_BIT)
        what |= SOFT_CLEAR_COLOR;
    if ((mask & GL_DEPTH_BUFFER_BIT) && dgl_gl.depth_mask)
        what |= SOFT_CLEAR_DEPTH;
    if (mask & GL_STENCIL_BUFFER_BIT)
        what |= SOFT_CLEAR_STENCIL;
    soft_clear(what, dgl_gl.clear_color, dgl_gl.clear_depth, (unsigned)dgl_gl.clear_stencil & dgl_gl.stencil_writemask);
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

static void caps(dgl_caps *c)
{
    memset(c, 0, sizeof *c);
    c->renderer = "Software";
    c->texture_units = 2;
    c->max_texture_size = 1024;
    c->max_anisotropy = 16;                     /* (the reference span's soft_sample) */
    c->max_lod_bias = 15;
    c->dot3 = 1;
    c->cube = 1;
    c->npot = 1;                                /* (D10b: the reference sampler's any size; the fast spans refuse NPOT) */
    c->rect = 1;
    c->packed_ds = 1;                           /* (its own stencil plane on a packed image) */
    c->fbo_levels = 1;                          /* (any level and face: GL's copies drawn into) */
    c->fbo_blit = 1;                            /* (glBlitFramebufferEXT: the front end's resampling; no multisample) */
    c->proj_tex = 1;                            /* (D10: the reference spans divide by q at each pixel) */
    c->depth_tex = 1;
    c->border_clamp = 1;
    c->fbo = 1;                                 /* (GL's copies of the attachments drawn into: target_now) */
    c->arb_vp = c->arb_fp = 1;                  /* (D7-D9: progdraw.c's wide vertices, the quads' fragment programs) */
    c->tex_coords = 8;
    c->tex_image_units = 16;                    /* (D8: programs' units; the fixed function keeps 2) */
    c->point_sprite = 1;
    c->stencil_sides = 2;
    c->stencil_wrap = 1;
    c->occlusion_query = 32;
    c->fog_coord = 1;                           /* (GL_EXT_fog_coord: eye_d per pixel) */
}

static void synced(void) { }

/* The window's depths (D10: glReadPixels, depth textures' copies): GL's rows up, the buffer's down. */
static void read_depth(int x, int y, int w, int h, float *out)
{
    int r, c;
    if (soft_pending())
        soft_flush();                           /* (kept drawing done first) */
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            int sx = x + c, sy = rg_sb.height - 1 - (y + r);
            const uint8_t *row;
            float v = 0;
            if (rg_sb.depth && sx >= 0 && sy >= 0 && sx < rg_sb.width && sy < rg_sb.height) {
                row = rg_sb.depth + (size_t)sy * rg_sb.depth_pitch;
                v = rg_sb.depth_bits == 32 ? (float)(((const uint32_t *)row)[sx] / 4294967295.0)
                                           : (float)(((const uint16_t *)row)[sx] / 65535.0);
            }
            out[(size_t)r * w + c] = v;
        }
}

/* (D10b) glBlitFramebufferEXT into the window (the front end writes GL's copies of a framebuffer object itself) */
static int blit(const dgl_fbo_target *src, const int s[4], const dgl_fbo_target *dst, const int d[4], GLbitfield mask,
                GLenum filter)
{
    int r[4], x, y;
    unsigned char *rgba, *stc;
    float *dep;
    GLenum e;
    (void)src;
    if (dst)
        return 0;
    if ((e = dgl_blit_resample(s, d, mask, filter, dgl_ctx.width, dgl_ctx.height, r, &rgba, &dep, &stc)) != 0) {
        dgl_gl_error(e);
        return 1;
    }
    if (soft_pending())
        soft_flush();
    target_now();                               /* (the window's buffers, the one drawn to) */
    for (y = r[1]; y < r[3]; y++)
        for (x = r[0]; x < r[2]; x++) {
            const size_t o = (size_t)(y - r[1]) * (r[2] - r[0]) + (x - r[0]);
            const int cy = tg.height - 1 - y;   /* (the core's rows from the top) */
            if (rgba)
                soft_put_rgba(x, cy, rgba + o * 4);
            if (dep)
                soft_put_depth(x, cy, dep[o]);
            if (stc)
                soft_put_stencil(x, cy, stc[o]);
        }
    free(rgba), free(dep), free(stc);
    return 1;
}

/* (D10b) the window's stencil values at GL's (x, y), rows up */
static void read_stencil(int x, int y, int w, int h, unsigned char *out)
{
    int r, c;
    if (soft_pending())
        soft_flush();
    for (r = 0; r < h; r++)
        for (c = 0; c < w; c++) {
            int sx = x + c, sy = rg_sb.height - 1 - (y + r);
            out[(size_t)r * w + c] = rg_sb.stencil && sx >= 0 && sy >= 0 && sx < rg_sb.width && sy < rg_sb.height
                ? rg_sb.stencil[(size_t)sy * rg_sb.stencil_pitch + sx] : 0;
        }
}

/* A rectangle of a level changed: GL's own levels are what the core reads,
 * so written already; a colour-index level's expansion is made again. */
static int tex_sub(dgl_texture *t, int level, int x, int y, int w, int h)
{
    (void)level, (void)x, (void)y, (void)w, (void)h;
    return !t->level[0].idx;
}

static void tex_free(dgl_texture *t)
{
    stex *x = (stex *)t->be;
    int l;
    unkeep(x);                                  /* (GL frees its levels next) */
    if (x)
        for (l = 0; l < SOFT_MAX_LEVELS; l++)
            free(x->expanded[l]);
    free(x);
    t->be = NULL;
}

static int tex_info(const dgl_texture *t, int rgba[4])
{
    (void)t;
    rgba[0] = rgba[1] = rgba[2] = rgba[3] = 8;
    return 1;
}

static void tex_reset(uint32_t start, uint32_t end) { (void)start, (void)end; }

static void tex_change(dgl_texture *t) { unkeep((const stex *)t->be); }

/* (D10) A level a framebuffer object drew into is GL's own copy: only the drawing kept for it is done first. */
static void tex_readback(dgl_texture *t, int face, int level)
{
    (void)t, (void)face, (void)level;
    if (soft_pending())
        soft_flush();
}

static void fbo_readback(const dgl_image *im)
{
    (void)im;
    if (soft_pending())
        soft_flush();
}

static void stats(dgl_be_stats *s)
{
    memset(s, 0, sizeof *s);
    s->tris = soft_count.tris;
}

/* (No env_exact hook: the rasteriser's combiner computes every environment GL defines (env_stage: GL 1.3's by the
 * texture's family, every GL_COMBINE_ARB function and dot3), so GL_DGL_texture_env_exact answers 1 here: envexact.c) */
const dgl_backend dgl_soft_backend = {
    .name = "soft",
    .dev = &rg_mem_device,
    .caps = caps,
    .install = install,
    .clear = clear,
    .synced = synced,
    .read_depth = read_depth,
    .read_stencil = read_stencil,
    .blit = blit,
    .query_begin = query_begin,
    .query_end = query_end,
    .query_poll = query_poll,
    .tex_sub = tex_sub,
    .tex_free = tex_free,
    .tex_info = tex_info,
    .tex_reset = tex_reset,
    .tex_change = tex_change,
    .tex_readback = tex_readback,
    .fbo_readback = fbo_readback,
    .stats = stats,
};
