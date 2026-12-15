/* tri.c - the Permedia 2's 3D by register writes (3dlabs/tri.h; docs/permedia2.md, PM2). Every register and bit here is
 * from TI's TVP4020 Programmer's Reference (private: facts only; its section beside each), GLINT's encodings in
 * Mesa's gamma driver (MIT) for the blend factors, and X.Org's xf86-video-glint 1.2.9 (MIT/X11) for the colour
 * formats' words (its Xv DitherMode and AlphaBlendMode for 5:6:5). No open driver drives this chip's 3D.
 *
 * A triangle is three vertex stores of IEEE floats (V0Float-V2Float: s, t, q, red, green, blue, alpha, fog, x, y, z,
 * or the packed colour) and DrawTriangle, whose data is Render's (trapezoid, texture, fog, sub-pixel correction,
 * which face to reject): the Delta sorts the vertices, culls, and loads the rasteriser's and every enabled unit's
 * start and gradients, then sends Render and ContinueNewSub itself (TI 5.2.1). RasterizerMode's BiasCoordinates
 * stay 0 with the Delta (TI 5.2.5). The state is kept here and sent whole at pm2_3d_begin (2D shares the units and
 * sets its own), and each setter sends what it changes while 3D is on. */
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "3dlabs/tri.h"
#include "mga/sys.h"
#include <string.h>

/* (s and t count texels, 2048 to 1.0 whatever the map: the tualatin's uvscale, 2026-12-11) */
float pm2_3d_xy_bias = 0.0f, pm2_3d_st_mul = 1.0f / 2048.0f, pm2_3d_st_bias = 0.0f, pm2_3d_colour_scale = 255.0f;
int pm2_3d_st_texels = 1, pm2_3d_persp = 1, pm2_3d_tex_param = 2, pm2_3d_packed = 0, pm2_3d_flat_const = 0;
int pm2_3d_subpixel = 1, pm2_3d_blend_type = -1, pm2_3d_lb_update_off = 0;
int pm2_3d_lb_patch = 0, pm2_3d_tex_subpatch = 0;
/* (the read enables last sent: a WaitForCompletion follows each that turns reads on, TI 5.10.1) */
static int fb_reading = -1, lb_reading = -1;
uint32_t pm2_3d_delta_mode, pm2_3d_draw_cmd, pm2_3d_triangles, pm2_3d_words;
int pm2_3d_reuse = 1;
/* (the Delta's three vertex stores as this layer last wrote them, a valid bit a slot: TI 5.2's stores keep their values
   between triangles, so a triangle sends only the slots that differ - pm2_3d_reuse) */
static struct {
    uint32_t v[16];
    uint32_t valid;
} vst[3];
uint32_t pm2_3d_reused;

static struct {
    int on;                             /* between pm2_3d_begin and pm2_3d_end */
    uint32_t fb_base, fb_pp, w, h;
    int bpp;
    int have_lb, stencil;
    uint32_t lb_base, lb_pp;
    int ztest, zfunc, zwrite;
    int stest, sfunc, sref, sfail, dpfail, dppass;
    int blend;
    uint32_t op;
    int fog;
    uint32_t fogc;
    int dither, smooth, cull;
    int tex;
    pm2_texture t;
    int chroma, chroma_reject;
    uint32_t clo, chi;
    uint32_t tam;                       /* TextureAddressMode as last sent */
    uint32_t wmask;                     /* FBHardwareWriteMask */
    int scmp, swr;                      /* the stencil's compare and write masks */
    int cx0, cy0, cx1, cy1;             /* the user scissor */
} st = { 0, 0, 0, 640, 480, 16, 0, 0, 0, 0, 0, PM2_Z_LESS, 0, 0, PM2_Z_ALWAYS, 0, 0, 0, 0, 0,
         PM2_BLEND_TI_BLEND, 0, 0, 0, 1, 0, 0, { 0 }, 0, 0, 0, 0, 0, 0xFFFFFFFFu, 1, 1, 0, 0, 640, 480 };

static uint32_t fbits(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

/* 0xAARRGGBB to the chip's colour words (FogColor, ConstantColor, the LUT, the bounds): red in bits 0-7 */
static uint32_t abgr(uint32_t argb)
{
    return (argb & 0xFF00FF00u) | (argb >> 16 & 0xFFu) | (argb & 0xFFu) << 16;
}

/* ---- The state's words */
static uint32_t colour_format(void) { return st.bpp == 16 ? 16u : 0u; }    /* (5:6:5 Front, or 8:8:8:8) */

static uint32_t dither_mode(void)
{
    const uint32_t f = colour_format();
    return 1u | (st.dither ? 2u : 0u) | (f & 15u) << 2 | PM2_DITHER_RGB | (f >> 4) << 16;
}

static uint32_t blend_mode(void)
{
    const uint32_t f = colour_format();
    const int ramp = pm2_3d_blend_type < 0 ? st.op == PM2_BLEND_TI_PREMULT : pm2_3d_blend_type;
    if (!st.blend)
        return 0;
    return 1u | (st.op & 0x7Fu) << 1 | (f & 15u) << 8 | (st.bpp == 16 ? PM2_ABM_NO_ALPHA_BUFFER : 0u)
           | PM2_ABM_RGB | (ramp ? PM2_ABM_RAMP : 0u) | (f >> 4) << 16;
}

static int lb_reads(void) { return st.have_lb && (st.ztest || st.stest); }
static int lb_writes(void) { return st.have_lb && ((st.ztest && st.zwrite) || st.stest); }
static int smooth_dda(void) { return st.smooth || !pm2_3d_flat_const; }

static uint32_t delta_mode(void)
{
    uint32_t v = PM2_DM_CLAMP | (uint32_t)(pm2_3d_tex_param & 3) << 14;
    if (!st.stencil)
        v |= PM2_DM_DEPTH_16;
    if (st.fog)
        v |= PM2_DM_FOG;
    if (st.tex)
        v |= PM2_DM_TEXTURE;
    if (smooth_dda())
        v |= PM2_DM_SMOOTH;
    if (lb_reads() || lb_writes())
        v |= PM2_DM_DEPTH;
    if (pm2_3d_subpixel)
        v |= PM2_DM_SUBPIXEL;
    if (st.cull)
        v |= PM2_DM_BACKFACE_CULL;
    if (pm2_3d_packed)
        v |= PM2_DM_COLOR_ORDER_RGB;
    return v;
}

static uint32_t tex_texel_size(int fmt)
{
    const int b = pm2_tex_bits(fmt);
    return b == 4 ? 3u : b == 8 ? 0u : b == 16 ? 1u : 2u;
}

static uint32_t tex_base(const pm2_texture *t) { return t->base * 8u / (uint32_t)pm2_tex_bits(t->fmt); }

/* n (reg, value) pairs, 16 at a time as the FIFO has room */
static void send(const uint32_t (*p)[2], int n)
{
    int i, j, k;
    for (i = 0; i < n; i += k) {
        k = n - i < 16 ? n - i : 16;
        if (pm2_fifo_wait((unsigned)k) < 0)
            return;
        for (j = 0; j < k; j++)
            pm2_wr(p[i + j][0], p[i + j][1]);
        pm2_3d_words += (uint32_t)k;
    }
}

#define R(reg, v) (r[n][0] = (reg), r[n][1] = (v), n++)

static int fb_regs(uint32_t (*r)[2], int n)
{
    R(PM2_FB_READ_MODE, st.fb_pp | (st.blend ? PM2_FBRM_READ_DEST : 0u));
    /* (TI 5.10.1: "Incorrect data can be read if reads are enabled but the same data had just been written with
       reads disabled": a WaitForCompletion after enabling reads, before the next primitive. A blended pass over what an
       opaque one had just drawn (GLQuake's lightmaps over its walls) read stale pixels without it: the owner's
       horizontal lines, 2026-12-13) */
    if (st.blend && fb_reading != 1)
        R(PM2_WAIT_FOR_COMPLETION, 0);
    fb_reading = st.blend;
    R(PM2_FB_READ_PIXEL, st.bpp == 16 ? 1u : 2u);
    R(PM2_FB_WINDOW_BASE, st.fb_base);
    R(PM2_SCISSOR_MIN_XY, (uint32_t)st.cy0 << 16 | (uint32_t)st.cx0);
    R(PM2_SCISSOR_MAX_XY, (uint32_t)st.cy1 << 16 | (uint32_t)st.cx1);
    R(PM2_DITHER_MODE, dither_mode());
    R(PM2_ALPHA_BLEND_MODE, blend_mode());
    R(PM2_FB_HARD_WRITE_MASK, st.wmask);
    return n;
}

static int lb_regs(uint32_t (*r)[2], int n)
{
    const uint32_t fmt = st.stencil ? PM2_LBF_DEPTH15 | PM2_LBF_STENCIL1 : 0u;
    R(PM2_LB_READ_MODE, st.lb_pp | (lb_reads() ? PM2_LBRM_READ_DEST : 0u) | (pm2_3d_lb_patch ? PM2_LBRM_PATCH : 0u));
    if (lb_reads() && lb_reading != 1)  /* (the same for the localbuffer's reads, though TI says they're ordered) */
        R(PM2_WAIT_FOR_COMPLETION, 0);
    lb_reading = lb_reads();
    R(PM2_LB_READ_FORMAT, fmt);
    R(PM2_LB_WRITE_FORMAT, fmt);
    R(PM2_LB_WINDOW_BASE, st.lb_base);
    R(PM2_LB_WRITE_MODE, lb_writes() ? 1u : 0u);
    /* (DisableLBUpdate overrides the depth and stencil tests' results as well as the writes, TI's Window: with a test
       and no writes, every fragment passed on the card, PM2TRI's zfunc-* 2026-12-11. So only with neither) */
    R(PM2_WINDOW, lb_writes() || (lb_reads() && !pm2_3d_lb_update_off) ? 0u : PM2_WINDOW_NO_LB_UPDATE);
    R(PM2_DEPTH_MODE, st.ztest ? 1u | (st.zwrite ? 2u : 0u) | (uint32_t)(st.zfunc & 7) << 4 : 0u);
    R(PM2_STENCIL_MODE, st.stest ? 1u | (uint32_t)(st.dppass & 7) << 1 | (uint32_t)(st.dpfail & 7) << 4
                                   | (uint32_t)(st.sfail & 7) << 7 | (uint32_t)(st.sfunc & 7) << 10 : 0u);
    R(PM2_STENCIL_DATA, (uint32_t)(st.sref & 1) | (uint32_t)(st.scmp & 1) << 8 | (uint32_t)(st.swr & 1) << 16);
    R(PM2_DELTA_MODE, pm2_3d_delta_mode = delta_mode());
    return n;
}

static int tex_regs(uint32_t (*r)[2], int n)
{
    const pm2_texture *t = &st.t;
    uint32_t pp = 0;
    if (!st.tex) {
        R(PM2_TEXTURE_COLOR_MODE, 0);
        R(PM2_TEXTURE_ADDR_MODE, st.tam = 0);
        R(PM2_TEXTURE_READ_MODE, 0);
        R(PM2_TEXEL_LUT_MODE, 0);
        R(PM2_YUV_MODE, 0);
        R(PM2_DELTA_MODE, pm2_3d_delta_mode = delta_mode());
        return n;
    }
    (void)pm2_width_pp((unsigned)pm2_tex_stride(t), &pp);
    R(PM2_TEXTURE_COLOR_MODE, 1u | (uint32_t)(t->env & 7) << 1);
    R(PM2_TEXTURE_ADDR_MODE, st.tam = 1u | (pm2_3d_persp ? 2u : 0u));
    R(PM2_TEXTURE_READ_MODE, 1u | (uint32_t)(t->wrap_s & 3) << 1 | (uint32_t)(t->wrap_t & 3) << 3
                             | (uint32_t)(t->lw & 15) << 9 | (uint32_t)(t->lh & 15) << 13 | (t->linear ? 1u << 17 : 0u));
    R(PM2_TEXTURE_MAP_FORMAT, pp | tex_texel_size(t->fmt) << 19 | (pm2_3d_tex_subpatch ? 1u << 17 : 0u));
    R(PM2_TEXTURE_DATA_FORMAT, (uint32_t)(t->fmt & 15) | (t->no_alpha ? 1u << 4 : 0u) | 1u << 5
                               | (uint32_t)(t->fmt >> 4 & 1) << 6 | (uint32_t)(t->alpha_map & 3) << 7);
    R(PM2_TEXTURE_BASE_ADDRESS, tex_base(t) & 0xFFFFFFu);
    R(PM2_TEXEL_LUT_MODE, t->lut ? 1u : 0u);
    if (t->lut && t->fmt == PM2_TF_CI4)
        R(PM2_TEXEL_LUT_INDEX, (uint32_t)(t->lut_page & 15) << 4);
    R(PM2_ALPHA_MAP_UPPER, abgr(t->am_hi));
    R(PM2_ALPHA_MAP_LOWER, abgr(t->am_lo));
    R(PM2_YUV_MODE, st.chroma ? (uint32_t)(st.chroma & 3) << 1 | (st.chroma_reject ? 1u << 4 : 0u) : 0u);
    R(PM2_CHROMA_UPPER, abgr(st.chi));
    R(PM2_CHROMA_LOWER, abgr(st.clo));
    R(PM2_DELTA_MODE, pm2_3d_delta_mode = delta_mode());
    return n;
}

/* Everything, the units 3D doesn't use off (TI 6.4's list) */
int pm2_3d_begin(void)
{
    uint32_t r[64][2];
    int n = 0;
    if (pm2_dead || !pm2.r0)
        return -1;
    fb_reading = lb_reading = -1;
    pm2_3d_forget();
    R(PM2_RASTERIZER_MODE, 0);          /* (BiasCoordinates 0 with the Delta: TI 5.2.5) */
    R(PM2_SCISSOR_MODE, 1);             /* (the user scissor: the target) */
    R(PM2_SCREEN_SIZE, 0x0FFF0FFFu);
    R(PM2_WINDOW_ORIGIN, 0);
    R(PM2_AREA_STIPPLE_MODE, 0);
    R(PM2_LOGICAL_OP_MODE, 0);
    R(PM2_STATISTIC_MODE, 0);
    R(PM2_FILTER_MODE, PM2_FILTER_PASS_SYNC);
    R(PM2_FB_WRITE_MODE, 1);
    R(PM2_FB_SOFT_WRITE_MASK, 0xFFFFFFFFu);
    R(PM2_FB_PIXEL_OFFSET, 0);
    R(PM2_LB_SOURCE_OFFSET, 0);
    R(PM2_COLOR_DDA_MODE, 1u | (smooth_dda() ? 2u : 0u));
    R(PM2_FOG_MODE, st.fog ? 1u : 0u);
    R(PM2_FOG_COLOR, abgr(st.fogc));
    n = fb_regs(r, n);
    n = lb_regs(r, n);
    n = tex_regs(r, n);
    send((const uint32_t (*)[2])r, n);
    st.on = 1;
    return pm2_dead ? -1 : 0;
}

void pm2_3d_forget(void) { vst[0].valid = vst[1].valid = vst[2].valid = 0; }

int pm2_3d_is_on(void) { return st.on && !pm2_dead; }

void pm2_3d_end(void)
{
    if (!st.on)
        return;
    st.on = 0;
    pm2_3d_forget();
    (void)pm2_sync(1000000u);
    pm2_engine_init();
}

int pm2_3d_target(uint32_t off, int pitch_px, int bpp, int w, int h)
{
    uint32_t pp;
    const int bytes = bpp / 8;
    if ((bpp != 16 && bpp != 32) || off % (uint32_t)bytes || pitch_px <= 0
        || (int)pm2_width_pp((unsigned)pitch_px, &pp) != pitch_px || w <= 0 || h <= 0 || w > 2047 || h > 2047)
        return -1;
    st.fb_base = off / (uint32_t)bytes, st.fb_pp = pp, st.bpp = bpp, st.w = (uint32_t)w, st.h = (uint32_t)h;
    st.cx0 = st.cy0 = 0, st.cx1 = w, st.cy1 = h;
    if (st.on) {
        uint32_t r[12][2];
        int n = fb_regs(r, 0);
        send((const uint32_t (*)[2])r, n);
    }
    return 0;
}

static void send_lb(void)
{
    if (st.on) {
        uint32_t r[16][2];
        int n = lb_regs(r, 0);
        send((const uint32_t (*)[2])r, n);
    }
}

int pm2_3d_zbuf(uint32_t off, int pitch_px, int stencil)
{
    uint32_t pp;
    if ((off & 1u) || pitch_px <= 0 || (int)pm2_width_pp((unsigned)pitch_px, &pp) != pitch_px)
        return -1;
    st.have_lb = 1, st.lb_base = off / 2u, st.lb_pp = pp, st.stencil = stencil != 0;
    send_lb();
    return 0;
}

void pm2_3d_depth(int test, int func, int write)
{
    st.ztest = test != 0, st.zfunc = func & 7, st.zwrite = write != 0;
    send_lb();
}

void pm2_3d_stencil(int test, int func, int ref, int sfail, int dpfail, int dppass)
{
    st.stest = test != 0, st.sfunc = func & 7, st.sref = ref & 1;
    st.sfail = sfail, st.dpfail = dpfail, st.dppass = dppass;
    send_lb();
}

static void send_fb(void)
{
    if (st.on) {
        uint32_t r[12][2];
        int n = fb_regs(r, 0);
        send((const uint32_t (*)[2])r, n);
    }
}

void pm2_3d_blend(int on, uint32_t op)
{
    st.blend = on != 0, st.op = op & 0x7Fu;
    send_fb();
}

void pm2_3d_dither(int on)
{
    st.dither = on != 0;
    send_fb();
}

void pm2_3d_fog(int on, uint32_t rgb)
{
    st.fog = on != 0, st.fogc = rgb & 0xFFFFFFu;
    if (st.on) {
        uint32_t r[3][2];
        int n = 0;
        R(PM2_FOG_MODE, st.fog ? 1u : 0u);
        R(PM2_FOG_COLOR, abgr(st.fogc));
        R(PM2_DELTA_MODE, pm2_3d_delta_mode = delta_mode());
        send((const uint32_t (*)[2])r, n);
    }
}

void pm2_3d_smooth(int on)
{
    st.smooth = on != 0;
    if (st.on) {
        uint32_t r[2][2];
        int n = 0;
        R(PM2_COLOR_DDA_MODE, 1u | (smooth_dda() ? 2u : 0u));
        R(PM2_DELTA_MODE, pm2_3d_delta_mode = delta_mode());
        send((const uint32_t (*)[2])r, n);
    }
}

void pm2_3d_cull(int which)
{
    st.cull = which < 0 || which > 2 ? 0 : which;
    if (st.on) {
        uint32_t r[1][2];
        int n = 0;
        R(PM2_DELTA_MODE, pm2_3d_delta_mode = delta_mode());
        send((const uint32_t (*)[2])r, n);
    }
}

static void send_tex(void)
{
    if (st.on) {
        uint32_t r[20][2];
        int n = tex_regs(r, 0);
        send((const uint32_t (*)[2])r, n);
    }
}

void pm2_3d_texture(const pm2_texture *t)
{
    st.tex = t != NULL && pm2_tex_bits(t->fmt) != 0;
    if (st.tex)
        st.t = *t;
    send_tex();
}

void pm2_3d_chroma(int mode, uint32_t lo, uint32_t hi, int reject_texel)
{
    st.chroma = mode & 3, st.clo = lo, st.chi = hi, st.chroma_reject = reject_texel != 0;
    send_tex();
}

void pm2_3d_lut(int first, const uint32_t *argb, int n)
{
    int i, j, k;
    if (n <= 0 || pm2_fifo_wait(1) < 0)
        return;
    pm2_wr(PM2_TEXEL_LUT_INDEX, (uint32_t)first & 0xFFu);
    for (i = 0; i < n; i += k) {
        k = n - i < 32 ? n - i : 32;
        if (pm2_fifo_wait((unsigned)k) < 0)
            return;
        for (j = 0; j < k; j++)
            pm2_wr(PM2_TEXEL_LUT_DATA, abgr(argb[i + j]));
        pm2_3d_words += (uint32_t)k;
    }
    if (st.on && st.tex && st.t.lut && st.t.fmt == PM2_TF_CI4 && pm2_fifo_wait(1) == 0)
        pm2_wr(PM2_TEXEL_LUT_INDEX, (uint32_t)(st.t.lut_page & 15) << 4);
}

/* ---- Triangles */

/* u or v to the chip's s or t: in maps (st_texels 0) or texels (1), times st_mul; bias in texels */
static float st_of(float u, int lg)
{
    const float size = (float)(1u << lg);
    const float texels = u * size + pm2_3d_st_bias;
    return (pm2_3d_st_texels ? texels : texels / size) * pm2_3d_st_mul;
}

/* The whole repeats (even ones for mirror) taken off so the triangle's least coordinate lies in [0, 1) or [0, 2) */
static float repeat_shift(float a, float b, float c, int wrap)
{
    float lo = a < b ? a : b;
    if (c < lo)
        lo = c;
    if (wrap == PM2_WRAP_REPEAT)
        return (float)(int)(lo < 0 ? lo - 1.0f + 1e-6f : lo);
    if (wrap == PM2_WRAP_MIRROR) {
        const int k = (int)(lo < 0 ? lo - 1.0f + 1e-6f : lo);
        return (float)(k & ~1);
    }
    return 0.0f;
}

/* pm2_tri with the stores reused (pm2_3d_reuse, the default): each vertex's slots worked out as pm2_tri does, the slots
   this state reads only (z only with the localbuffer read or written: the Delta's depth gradients feed nothing else),
   then each vertex put in the store that already holds most of it - any order while the Delta culls nothing (it sorts
   the vertices itself: TI 5.2), the three rotations alone while it culls (an odd order would turn the face) - and
   only the slots that differ sent, each store's in rising tag order (the input DMA packs runs of them: dma.c). A fan
   of GLQuake's sends one new vertex a triangle, and a colour or q the same throughout not at all. */
static int tri_reuse(const pm2_vertex *const v[3], float su, float sv, int persp)
{
    /* (vertex i to store perm[k][i]: the rotations first, identity before them all) */
    static const uint8_t perm[6][3] = { { 0, 1, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 0, 2, 1 }, { 2, 1, 0 }, { 1, 0, 2 } };
    const int tex = st.tex, fog = st.fog, flat = !st.smooth;
    uint32_t w[3][16], mask, cost[3][3], cmd, tam, words = 1, best = 0xFFFFFFFFu;
    int i, s, k, pick = 0;
    mask = 1u << PM2_VS_X | 1u << PM2_VS_Y | (lb_reads() || lb_writes() ? 1u << PM2_VS_Z : 0u)
           | (pm2_3d_packed ? 1u << PM2_VS_PACKED : 15u << PM2_VS_R) | (fog ? 1u << PM2_VS_F : 0u) | (tex ? 7u : 0u);
    for (i = 0; i < 3; i++) {
        const pm2_vertex *p = v[i];
        const uint32_t argb = flat ? v[2]->argb : p->argb;
        w[i][PM2_VS_X] = fbits(p->x + pm2_3d_xy_bias);
        w[i][PM2_VS_Y] = fbits(p->y + pm2_3d_xy_bias);
        w[i][PM2_VS_Z] = fbits(p->z < 0 ? 0.0f : p->z > 1 ? 1.0f : p->z);
        if (pm2_3d_packed)
            w[i][PM2_VS_PACKED] = argb;
        else {
            const float kc = 1.0f / pm2_3d_colour_scale;
            w[i][PM2_VS_R] = fbits((float)(argb >> 16 & 0xFFu) * kc);
            w[i][PM2_VS_G] = fbits((float)(argb >> 8 & 0xFFu) * kc);
            w[i][PM2_VS_B] = fbits((float)(argb & 0xFFu) * kc);
            w[i][PM2_VS_A] = fbits((float)(argb >> 24) * kc);
        }
        w[i][PM2_VS_F] = fbits(p->f);
        if (tex) {
            const float q = persp ? p->q : 1.0f;
            w[i][PM2_VS_S] = fbits(st_of(p->u - su, st.t.lw) * q);
            w[i][PM2_VS_T] = fbits(st_of(p->v - sv, st.t.lh) * q);
            w[i][PM2_VS_Q] = fbits(q);
        }
    }
    for (i = 0; i < 3; i++)
        for (s = 0; s < 3; s++) {
            uint32_t m = mask, n = 0;
            int b;
            for (b = 0; m; b++, m >>= 1)
                if ((m & 1u) && !((vst[s].valid >> b & 1u) && vst[s].v[b] == w[i][b]))
                    n++;
            cost[i][s] = n;
        }
    for (k = 0; k < (st.cull ? 3 : 6); k++) {
        const uint32_t c = cost[0][perm[k][0]] + cost[1][perm[k][1]] + cost[2][perm[k][2]];
        if (c < best)
            best = c, pick = k;
    }
    if (pm2_fifo_wait(best + 3u) < 0)
        return -1;
    tam = tex ? 1u | (persp ? 2u : 0u) : st.tam;
    if (tex && tam != st.tam)
        pm2_wr(PM2_TEXTURE_ADDR_MODE, st.tam = tam), words++;
    if (flat && pm2_3d_flat_const)
        pm2_wr(PM2_CONSTANT_COLOR, abgr(v[2]->argb)), words++;
    for (i = 0; i < 3; i++) {
        const int sto = perm[pick][i];
        const uint32_t base = PM2_V0_FLOAT(0) + (uint32_t)sto * 0x80u;
        uint32_t m = mask;
        int b;
        for (b = 0; m; b++, m >>= 1)
            if (m & 1u) {
                if ((vst[sto].valid >> b & 1u) && vst[sto].v[b] == w[i][b]) {
                    pm2_3d_reused++;
                    continue;
                }
                pm2_wr(base + 8u * (uint32_t)b, w[i][b]);
                vst[sto].v[b] = w[i][b], vst[sto].valid |= 1u << b;
                words++;
            }
    }
    cmd = PM2_RENDER_TRAPEZOID | (tex ? PM2_RENDER_TEXTURE : 0u) | (fog ? PM2_RENDER_FOG : 0u)
          | (pm2_3d_subpixel ? PM2_RENDER_SUBPIXEL : 0u) | (st.cull == 1 ? PM2_RENDER_REJECT_NEGATIVE : 0u);
    pm2_wr(PM2_DRAW_TRIANGLE, pm2_3d_draw_cmd = cmd);
    pm2_3d_words += words;
    pm2_3d_triangles++;
    return pm2_dead ? -1 : 0;
}

int pm2_tri(const pm2_vertex *a, const pm2_vertex *b, const pm2_vertex *c)
{
    const pm2_vertex *v[3];
    const float area = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    const int tex = st.tex, fog = st.fog, flat = !st.smooth;
    float su = 0, sv = 0;
    uint32_t words = 1, cmd, tam;
    int i, persp = 0;
    if (pm2_dead || !st.on)
        return -1;
    if (area == 0.0f)
        return 1;
    v[0] = a, v[1] = b, v[2] = c;
    if (tex) {
        su = repeat_shift(a->u, b->u, c->u, st.t.wrap_s);
        sv = repeat_shift(a->v, b->v, c->v, st.t.wrap_t);
        persp = pm2_3d_persp || a->q != b->q || a->q != c->q;
    }
    if (pm2_3d_reuse)
        return tri_reuse(v, su, sv, persp);
    words += 3u * (3u + (pm2_3d_packed ? 1u : 4u) + (fog ? 1u : 0u) + (tex ? 3u : 0u));
    words += 2;                         /* (TextureAddressMode, ConstantColor when they change) */
    if (pm2_fifo_wait(words) < 0)
        return -1;
    words = 1;
    tam = tex ? 1u | (persp ? 2u : 0u) : st.tam;
    if (tex && tam != st.tam)
        pm2_wr(PM2_TEXTURE_ADDR_MODE, st.tam = tam), words++;
    if (flat && pm2_3d_flat_const)
        pm2_wr(PM2_CONSTANT_COLOR, abgr(c->argb)), words++;
    for (i = 0; i < 3; i++) {
        const pm2_vertex *p = v[i];
        const uint32_t base = PM2_V0_FLOAT(0) + (uint32_t)i * 0x80u;  /* (V0, V1, V2: tags 0x230, 0x240, 0x250) */
        const uint32_t argb = flat ? c->argb : p->argb;
        pm2_wr(base + 8u * PM2_VS_X, fbits(p->x + pm2_3d_xy_bias));
        pm2_wr(base + 8u * PM2_VS_Y, fbits(p->y + pm2_3d_xy_bias));
        pm2_wr(base + 8u * PM2_VS_Z, fbits(p->z < 0 ? 0.0f : p->z > 1 ? 1.0f : p->z));
        words += 3;
        if (pm2_3d_packed) {
            pm2_wr(base + 8u * PM2_VS_PACKED, argb), words++;
        } else {
            const float k = 1.0f / pm2_3d_colour_scale;
            pm2_wr(base + 8u * PM2_VS_R, fbits((float)(argb >> 16 & 0xFFu) * k));
            pm2_wr(base + 8u * PM2_VS_G, fbits((float)(argb >> 8 & 0xFFu) * k));
            pm2_wr(base + 8u * PM2_VS_B, fbits((float)(argb & 0xFFu) * k));
            pm2_wr(base + 8u * PM2_VS_A, fbits((float)(argb >> 24) * k));
            words += 4;
        }
        if (fog)
            pm2_wr(base + 8u * PM2_VS_F, fbits(p->f)), words++;
        if (tex) {
            const float q = persp ? p->q : 1.0f;
            pm2_wr(base + 8u * PM2_VS_S, fbits(st_of(p->u - su, st.t.lw) * q));
            pm2_wr(base + 8u * PM2_VS_T, fbits(st_of(p->v - sv, st.t.lh) * q));
            pm2_wr(base + 8u * PM2_VS_Q, fbits(q));
            words += 3;
        }
    }
    cmd = PM2_RENDER_TRAPEZOID | (tex ? PM2_RENDER_TEXTURE : 0u) | (fog ? PM2_RENDER_FOG : 0u)
          | (pm2_3d_subpixel ? PM2_RENDER_SUBPIXEL : 0u) | (st.cull == 1 ? PM2_RENDER_REJECT_NEGATIVE : 0u);
    pm2_wr(PM2_DRAW_TRIANGLE, pm2_3d_draw_cmd = cmd);
    pm2_3d_words += words;
    pm2_3d_triangles++;
    return pm2_dead ? -1 : 0;
}

int pm2_3d_sync(void) { return pm2_sync(1000000u); }

void pm2_3d_write_mask(uint32_t raw)
{
    if (raw == st.wmask)
        return;
    st.wmask = raw;
    if (st.on && pm2_fifo_wait(1) == 0)
        pm2_wr(PM2_FB_HARD_WRITE_MASK, raw), pm2_3d_words++;
}

void pm2_3d_stencil_masks(int compare, int write)
{
    st.scmp = compare & 1, st.swr = write & 1;
    if (st.on && pm2_fifo_wait(1) == 0)
        pm2_wr(PM2_STENCIL_DATA, (uint32_t)(st.sref & 1) | (uint32_t)st.scmp << 8 | (uint32_t)st.swr << 16),
        pm2_3d_words++;
}

void pm2_3d_clip(int x0, int y0, int x1, int y1)
{
    st.cx0 = x0 < 0 ? 0 : x0, st.cy0 = y0 < 0 ? 0 : y0;
    st.cx1 = x1 > (int)st.w ? (int)st.w : x1, st.cy1 = y1 > (int)st.h ? (int)st.h : y1;
    if (st.on && pm2_fifo_wait(2) == 0) {
        pm2_wr(PM2_SCISSOR_MIN_XY, (uint32_t)st.cy0 << 16 | (uint32_t)st.cx0);
        pm2_wr(PM2_SCISSOR_MAX_XY, (uint32_t)st.cy1 << 16 | (uint32_t)st.cx1);
        pm2_3d_words += 2;
    }
}

void pm2_3d_chroma_bounds(uint32_t lo, uint32_t hi)
{
    st.clo = lo, st.chi = hi;
    if (st.on && pm2_fifo_wait(2) == 0) {
        pm2_wr(PM2_CHROMA_UPPER, abgr(hi));
        pm2_wr(PM2_CHROMA_LOWER, abgr(lo));
        pm2_3d_words += 2;
    }
}

void pm2_3d_clear_rect(int x0, int y0, int x1, int y1, int colour, uint32_t pixel, uint32_t colour_mask, int depth,
                       uint32_t z, uint32_t z_mask)
{
    const uint32_t render = PM2_RENDER_RECTANGLE | PM2_RENDER_INC_X | PM2_RENDER_INC_Y | PM2_RENDER_FAST_FILL;
    uint32_t r[64][2], org, size;
    int n = 0;
    if (pm2_dead || !st.on)
        return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > (int)st.w) x1 = (int)st.w;
    if (y1 > (int)st.h) y1 = (int)st.h;
    if (x1 <= x0 || y1 <= y0)
        return;
    org = (uint32_t)y0 << 16 | (uint32_t)x0, size = (uint32_t)(y1 - y0) << 16 | (uint32_t)(x1 - x0);
    /* (TI 5.3.6: the user scissor clips block fills, so it's the rectangle meanwhile; TI 5.8.7: with texture
       mapping on, a block fill's mask is read as a texture, so texturing is off meanwhile) */
    R(PM2_SCISSOR_MIN_XY, org);
    R(PM2_SCISSOR_MAX_XY, (uint32_t)y1 << 16 | (uint32_t)x1);
    if (st.tex) {
        R(PM2_TEXTURE_ADDR_MODE, 0);
        R(PM2_TEXTURE_READ_MODE, 0);
    }
    if (colour) {
        const uint32_t m = st.bpp == 16 ? (colour_mask & 0xFFFFu) * 0x00010001u : colour_mask;
        R(PM2_FB_READ_MODE, st.fb_pp);
        R(PM2_FB_HARD_WRITE_MASK, m);
        R(PM2_WAIT_FOR_COMPLETION, 0);
        R(PM2_FB_BLOCK_COLOR, st.bpp == 16 ? (pixel & 0xFFFFu) * 0x00010001u : pixel);
        R(PM2_RECTANGLE_ORIGIN, org);
        R(PM2_RECTANGLE_SIZE, size);
        R(PM2_RENDER, render);
    }
    if (depth && st.have_lb) {          /* (the localbuffer as a 16-bit frame buffer for the fill) */
        R(PM2_FB_WINDOW_BASE, st.lb_base);
        R(PM2_FB_READ_PIXEL, 1);
        R(PM2_FB_READ_MODE, st.lb_pp | (pm2_3d_lb_patch ? PM2_FBRM_PATCH : 0u));  /* (patch mode 0: the localbuffer's) */
        R(PM2_FB_HARD_WRITE_MASK, (z_mask & 0xFFFFu) * 0x00010001u);
        R(PM2_WAIT_FOR_COMPLETION, 0);
        R(PM2_FB_BLOCK_COLOR, (z & 0xFFFFu) * 0x00010001u);
        R(PM2_RECTANGLE_ORIGIN, org);
        R(PM2_RECTANGLE_SIZE, size);
        R(PM2_RENDER, render);
        R(PM2_FB_WINDOW_BASE, st.fb_base);
        R(PM2_FB_READ_PIXEL, st.bpp == 16 ? 1u : 2u);
    }
    R(PM2_FB_READ_MODE, st.fb_pp | (st.blend ? PM2_FBRM_READ_DEST : 0u));
    R(PM2_WAIT_FOR_COMPLETION, 0);      /* (after the reads are on again, before the next primitive reads the
                                           localbuffer or the target: TI 5.5, 5.10.1) */
    fb_reading = st.blend;
    R(PM2_FB_HARD_WRITE_MASK, st.wmask);
    R(PM2_SCISSOR_MIN_XY, (uint32_t)st.cy0 << 16 | (uint32_t)st.cx0);
    R(PM2_SCISSOR_MAX_XY, (uint32_t)st.cy1 << 16 | (uint32_t)st.cx1);
    if (st.tex)
        n = tex_regs(r, n);
    send((const uint32_t (*)[2])r, n);
}

/* A frame's fence (the device's async swap): value written into video memory at off by a one-pixel block fill
   through the pipeline - after everything before it, and after a queued flip's blank (SuspendUntilFrameBlank holds
   later frame-buffer writes) - so the host reads in the frame buffer which frames the chip has finished, never the
   output FIFO. pm2_3d_clear_rect's colour fill with the frame buffer's base moved to off (as its localbuffer fill
   moves it), the user scissor the one pixel; everything it changes put back from the layer's state. 16 bits: the low
   half of value; 32 bits: all of it. 0 sent, -1 not (3D off, the engine dead, off not 8-byte aligned). */
int pm2_3d_fence(uint32_t off, uint32_t value)
{
    const uint32_t render = PM2_RENDER_RECTANGLE | PM2_RENDER_INC_X | PM2_RENDER_INC_Y | PM2_RENDER_FAST_FILL;
    uint32_t r[40][2];
    int n = 0;
    if (pm2_dead || !st.on || (off & 7u))
        return -1;
    R(PM2_SCISSOR_MIN_XY, 0);
    R(PM2_SCISSOR_MAX_XY, 1u << 16 | 1u);
    if (st.tex) {
        R(PM2_TEXTURE_ADDR_MODE, 0);
        R(PM2_TEXTURE_READ_MODE, 0);
    }
    R(PM2_FB_WINDOW_BASE, off / (uint32_t)(st.bpp / 8));
    R(PM2_FB_READ_MODE, st.fb_pp);
    R(PM2_FB_HARD_WRITE_MASK, 0xFFFFFFFFu);
    R(PM2_WAIT_FOR_COMPLETION, 0);
    R(PM2_FB_BLOCK_COLOR, st.bpp == 16 ? (value & 0xFFFFu) * 0x00010001u : value);
    R(PM2_RECTANGLE_ORIGIN, 0);
    R(PM2_RECTANGLE_SIZE, 1u << 16 | 1u);
    R(PM2_RENDER, render);
    R(PM2_FB_WINDOW_BASE, st.fb_base);
    R(PM2_FB_READ_MODE, st.fb_pp | (st.blend ? PM2_FBRM_READ_DEST : 0u));
    R(PM2_WAIT_FOR_COMPLETION, 0);      /* (the fill's write done before the next primitive; the reads on again) */
    fb_reading = st.blend;
    R(PM2_FB_HARD_WRITE_MASK, st.wmask);
    R(PM2_SCISSOR_MIN_XY, (uint32_t)st.cy0 << 16 | (uint32_t)st.cx0);
    R(PM2_SCISSOR_MAX_XY, (uint32_t)st.cy1 << 16 | (uint32_t)st.cx1);
    if (st.tex)
        n = tex_regs(r, n);
    send((const uint32_t (*)[2])r, n);
    return pm2_dead ? -1 : 0;
}

void pm2_3d_clear(int colour, uint32_t pixel, int depth, uint32_t z)
{
    pm2_3d_clear_rect(0, 0, (int)st.w, (int)st.h, colour, pixel, 0xFFFFFFFFu, depth, z, 0xFFFFu);
}
#undef R
