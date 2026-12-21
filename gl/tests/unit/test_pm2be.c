/* test_pm2be.c - the Permedia 2 back end (src/backend/3dlabs/backend.c, PM4) against a model of the chip at the layer's
 * interface (3dlabs/tri.h): triangles with flat alpha (the top vertex's), Gouraud colour, NEAREST texels (CI8 through
 * the LUT, 8888, 565, 4444, 1555), MODULATE / DECAL / COPY, the chip's three blends (84, 81, 16) and the write masks.
 * Each case draws one window-space triangle over a known background through the back end's own validation and
 * compares every covered pixel with GL's result: flat alpha's slices, the colour recipes channel by channel (ZERO,
 * SRC_COLOR and the like), SRC_ALPHA, ONE from the premultiplied copy, the last pass alone writing depth, and that no
 * pass covers a pixel twice. The layer's own registers are test_pm2_tri's; what the chip does with them, PM2TRI's. */
#include "unit.h"
#include "../../src/backend/3dlabs/backend.c"
#include <stdarg.h>

/* ---- What the back end calls: DOS-GL's front end, the device, the layer ----------------------------------------- */
dgl_gl_state dgl_gl;
dgl_context dgl_ctx;
dgl_prim_counts dgl_prims;
dgl_sinks dgl_sink;
dgl_tex_counts dgl_texc;
rg_pm2_ctx rg_pm2;
const rg_device rg_pm2_device;
pm2_chip pm2;
int pm2_dead;
static int recovers;
int rg_pm2_recover(void) { recovers++, pm2_dead = 0; return 0; }
static int win_lost;                    /* (pm2_glwin.c's rg_pm2_glwin_blocks_lost: a GLOS take's word, once) */
int rg_pm2_glwin_blocks_lost(void) { const int r = win_lost; win_lost = 0; return r; }
void pm2_stop_why(char *buf, unsigned len) { if (buf && len) buf[0] = 0; }
int pm2_3d_lb_patch;

void dgl_logf(const char *fmt, ...) { (void)fmt; }
uint32_t rg_pm2_color_off(int front) { (void)front; return 0; }

static dgl_texture *bound;
static dgl_texenv env;
int dgl_alpha_class(const unsigned char *rgba, long n)
{
    int c = DGL_ALPHA_OPAQUE;
    long i;
    for (i = 0; i < n; i++)
        if (rgba[4 * i + 3] != 255)
            c = rgba[4 * i + 3] == 0 && c == DGL_ALPHA_OPAQUE ? DGL_ALPHA_BINARY : DGL_ALPHA_GRADIENT;
    return c;
}
static int at_on;                       /* the alpha test: GL_GREATER at_ref when on */
static float at_ref_gl;
int dgl_alpha_test_eff(GLenum *func, GLfloat *ref)
{
    *func = GL_GREATER, *ref = at_ref_gl;
    return at_on;
}
int dgl_clip_polygon(const dgl_cvtx *in, int n, dgl_cvtx *out, float gx, float gy)
{
    (void)gx, (void)gy;
    memcpy(out, in, sizeof *in * (size_t)n);
    return n;
}
const unsigned char *dgl_level_rgba(const dgl_level *L, int slot) { (void)slot; return L->rgba; }
void dgl_level_rgba_done(void) { }
int dgl_nf_cvtx(const dgl_cvtx *v, int n, int where) { (void)v, (void)n, (void)where; return 0; }
unsigned dgl_outcode(const dgl_cvtx *v, float gx, float gy) { (void)v, (void)gx, (void)gy; return 0; }
const dgl_palette *dgl_palette_for(const dgl_texture *t) { (void)t; return NULL; }
const unsigned char *dgl_palette_texel(const dgl_palette *p, unsigned i) { return p->rgba + 4 * i; }
int dgl_poly_general(const GLint *ids, int n, GLint provoking) { (void)ids, (void)n, (void)provoking; return 0; }
const dgl_texenv *dgl_tex_env(int unit) { (void)unit; return &env; }
static dgl_texture *all[8];             /* the textures the heap may evict (dgl_texture_nth) */
static int nall;
int dgl_texture_count(void) { return nall; }
dgl_texture *dgl_texture_nth(int i) { return i >= 0 && i < nall ? all[i] : NULL; }
uint32_t sys_time_us(void) { return 0; }
dgl_texture *dgl_unit_texture(int unit) { (void)unit; return bound; }

/* The model chip */
#define W 64
#define H 64
static uint8_t vram[1u << 20];
static float fb[H][W][3];
static int cover[H][W];
static pm2_texture tex;
static int tex_on, blend_on, depth_test, depth_write, stencil_write;
static uint32_t blend_op, wmask = 0xFFFFFFFFu, lut[256];
static int npasses_masked, depth_log[16], ndepth;

int pm2_tex_bits(int fmt) { return fmt == PM2_TF_8888 ? 32 : fmt == PM2_TF_CI8 ? 8 : 16; }
uint32_t pm2_tex_bytes(const pm2_texture *t) { return (uint32_t)((1u << t->lw) * (1u << t->lh) * (unsigned)pm2_tex_bits(t->fmt) / 8u); }
int pm2_tex_load(const pm2_texture *t, const void *texels)
{
    if (t->base + pm2_tex_bytes(t) > sizeof vram)
        return -1;
    memcpy(vram + t->base, texels, pm2_tex_bytes(t));
    return 0;
}
int pm2_tex_load_ex(const pm2_texture *t, const void *texels, int sync) { (void)sync; return pm2_tex_load(t, texels); }
int pm2_3d_begin(void) { return 0; }
void pm2_3d_blend(int on, uint32_t op) { blend_on = on, blend_op = op; }
void pm2_3d_chroma(int mode, uint32_t lo, uint32_t hi, int reject) { (void)mode, (void)lo, (void)hi, (void)reject; }
void pm2_3d_clear_rect(int x0, int y0, int x1, int y1, int colour, uint32_t pixel, uint32_t colour_mask, int depth,
                       uint32_t z, uint32_t z_mask)
{
    (void)x0, (void)y0, (void)x1, (void)y1, (void)colour, (void)pixel, (void)colour_mask, (void)depth, (void)z;
    (void)z_mask;
}
void pm2_3d_clip(int x0, int y0, int x1, int y1) { (void)x0, (void)y0, (void)x1, (void)y1; }
void pm2_3d_depth(int test, int func, int write)
{
    (void)func;
    depth_test = test, depth_write = write;
    if (ndepth < 16)
        depth_log[ndepth++] = write;
}
void pm2_3d_dither(int on) { (void)on; }
static int model_fog;
static uint32_t model_fogc;
void pm2_3d_fog(int on, uint32_t rgb) { model_fog = on, model_fogc = rgb; }
void pm2_3d_lut(int first, const uint32_t *argb, int n) { memcpy(lut + first, argb, sizeof *argb * (size_t)n); }
void pm2_3d_stencil(int test, int func, int ref, int sfail, int dpfail, int dppass)
{
    (void)test, (void)func, (void)ref, (void)sfail, (void)dpfail, (void)dppass;
}
void pm2_3d_stencil_masks(int compare, int write) { (void)compare, stencil_write = write; }
int pm2_3d_sync(void) { return 0; }
int pm2_3d_target(uint32_t off, int pitch_px, int bpp, int w, int h)
{
    (void)off, (void)pitch_px, (void)bpp, (void)w, (void)h;
    return 0;
}
void pm2_3d_texture(const pm2_texture *t)
{
    tex_on = t != NULL;
    if (t)
        tex = *t;
}
void pm2_3d_write_mask(uint32_t raw)
{
    if (raw != wmask && raw != 0xFFFFFFFFu && raw != 0xFFFFu * 0x00010001u)
        npasses_masked++;
    wmask = raw;
}
int pm2_3d_zbuf(uint32_t off, int pitch_px, int stencil) { (void)off, (void)pitch_px, (void)stencil; return 0; }

static void texel(float u, float v, float *t)
{
    const int w = 1 << tex.lw, h = 1 << tex.lh;
    int s = (int)floorf(u * (float)w), r = (int)floorf(v * (float)h);
    uint32_t c;
    s = ((s % w) + w) % w, r = ((r % h) + h) % h;
    switch (tex.fmt) {
    case PM2_TF_CI8: c = lut[vram[tex.base + (uint32_t)(r * w + s)]]; break;
    case PM2_TF_8888: memcpy(&c, vram + tex.base + 4u * (uint32_t)(r * w + s), 4); break;
    default: {
        uint16_t p;
        memcpy(&p, vram + tex.base + 2u * (uint32_t)(r * w + s), 2);
        if (tex.fmt == PM2_TF_565)
            c = 0xFF000000u | (uint32_t)((p >> 11) * 255 / 31) << 16 | (uint32_t)(((p >> 5) & 63) * 255 / 63) << 8
                | (uint32_t)((p & 31) * 255 / 31);
        else if (tex.fmt == PM2_TF_5551)
            c = (p >> 15 ? 0xFF000000u : 0) | (uint32_t)(((p >> 10) & 31) * 255 / 31) << 16
                | (uint32_t)(((p >> 5) & 31) * 255 / 31) << 8 | (uint32_t)((p & 31) * 255 / 31);
        else
            c = (uint32_t)((p >> 12) * 17) << 24 | (uint32_t)(((p >> 8) & 15) * 17) << 16
                | (uint32_t)(((p >> 4) & 15) * 17) << 8 | (uint32_t)((p & 15) * 17);
        break;
    }
    }
    t[0] = (float)((c >> 16) & 255), t[1] = (float)((c >> 8) & 255), t[2] = (float)(c & 255), t[3] = (float)(c >> 24);
}

/* Barycentric weights of a pixel's centre, top-left rule; 0 outside */
static int weights(const float *x, const float *y, float px, float py, float *wt)
{
    float area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    int i;
    if (area == 0)
        return 0;
    for (i = 0; i < 3; i++) {
        const int j = (i + 1) % 3, k = (i + 2) % 3;
        float e = ((x[k] - x[j]) * (py - y[j]) - (y[k] - y[j]) * (px - x[j])) / area;
        if (e < 0)
            return 0;
        if (e == 0) {                   /* (on the edge: the top or left edge's only) */
            float dx = x[k] - x[j], dy = y[k] - y[j];
            if (area < 0)
                dx = -dx, dy = -dy;
            if (!(dy < 0 || (dy == 0 && dx > 0)))
                return 0;
        }
        wt[i] = e;
    }
    return 1;
}

int pm2_tri(const pm2_vertex *a, const pm2_vertex *b, const pm2_vertex *c)
{
    const pm2_vertex *v[3];
    float x[3], y[3];
    int px, py, i, top = 0;
    v[0] = a, v[1] = b, v[2] = c;
    for (i = 0; i < 3; i++) {
        x[i] = v[i]->x, y[i] = v[i]->y;
        if (v[i]->y < v[top]->y)
            top = i;
    }
    for (py = 0; py < H; py++)
        for (px = 0; px < W; px++) {
            float wt[3], col[4], q = 0, uq = 0, vq = 0, src[4];
            int k;
            if (!weights(x, y, (float)px + 0.5f, (float)py + 0.5f, wt))
                continue;
            cover[py][px]++;
            for (k = 0; k < 3; k++)
                col[k] = 0;
            for (i = 0; i < 3; i++) {
                col[0] += wt[i] * (float)((v[i]->argb >> 16) & 255);
                col[1] += wt[i] * (float)((v[i]->argb >> 8) & 255);
                col[2] += wt[i] * (float)(v[i]->argb & 255);
                q += wt[i] * v[i]->q, uq += wt[i] * v[i]->u * v[i]->q, vq += wt[i] * v[i]->v * v[i]->q;
            }
            col[3] = (float)(v[top]->argb >> 24);
            memcpy(src, col, sizeof src);
            if (model_fog) {                    /* (the chip's: the factor linear in screen space) */
                float fv = 0;
                for (i = 0; i < 3; i++)
                    fv += wt[i] * v[i]->f;
                for (k = 0; k < 3; k++)
                    col[k] = fv * col[k] + (1 - fv) * (float)((model_fogc >> (16 - 8 * k)) & 255);
                memcpy(src, col, sizeof src);
            }
            if (tex_on) {
                float t[4];
                texel(uq / q, vq / q, t);
                if (tex.env == PM2_ENV_MODULATE)
                    for (k = 0; k < 4; k++)
                        src[k] = t[k] * col[k] / 255;
                else if (tex.env == PM2_ENV_DECAL)
                    for (k = 0; k < 3; k++)
                        src[k] = col[k] * (1 - t[3] / 255) + t[k] * t[3] / 255;
                else
                    memcpy(src, t, sizeof src);
            }
            for (k = 0; k < 3; k++) {
                static const uint32_t m16[3] = { 0xF800u, 0x07E0u, 0x001Fu };
                float *d = &fb[py][px][k], o = src[k];
                if (!(wmask & m16[k]))
                    continue;
                if (blend_on && blend_op == PM2_BLEND_TI_BLEND)
                    o = src[k] * src[3] / 255 + *d * (1 - src[3] / 255);
                else if (blend_on && blend_op == PM2_BLEND_TI_PREMULT)
                    o = src[k] + *d * (1 - src[3] / 255);
                else if (blend_on && blend_op == PM2_BLEND_TI_FORMAT)
                    o = *d;
                *d = o > 255 ? 255 : o;
            }
        }
    return 0;
}

/* ---- The cases ------------------------------------------------------------------------------------------------- */
typedef struct { float x, y, r, g, b, a, s, t; } gv;     /* window coordinates, GL's colour and coordinates */
static float fog_d[3];                  /* with dgl_gl.fog: the vertices' eye distances (linear fog 0 to 10) */

static void background(void)
{
    int x, y;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++)
            fb[y][x][0] = 40.0f + 3.0f * (float)x, fb[y][x][1] = 230.0f - 3.0f * (float)y, fb[y][x][2] = 128.0f;
    memset(cover, 0, sizeof cover);
}

static unsigned char tex_rgba[16 * 16 * 4];
static dgl_texture gltex;

/* A 16 x 16 texture (NEAREST, REPEAT): ifc and ifmt as GL's, its texels by kind (0 coloured, 1 grey, 2 alpha ramp) */
static void texture(int ifc, GLint ifmt, int kind)
{
    int i;
    for (i = 0; i < 16 * 16; i++) {
        unsigned char *p = &tex_rgba[4 * i];
        const int x = i % 16, y = i / 16;
        p[0] = (unsigned char)(30 + x * 14), p[1] = (unsigned char)(250 - y * 13), p[2] = (unsigned char)((x ^ y) * 15);
        p[3] = 255;
        if (kind == 1)
            p[1] = p[2] = p[0];
        if (kind == 2)
            p[3] = (unsigned char)(x * 17);
        if (ifc == DGL_IF_LUMINANCE)
            p[1] = p[2] = p[0], p[3] = 255;
    }
    tex_drop(&gltex);
    memset(&gltex, 0, sizeof gltex);
    gltex.level[0].w = gltex.level[0].h = 16, gltex.level[0].ifc = ifc, gltex.level[0].ifmt = ifmt;
    gltex.level[0].rgba = tex_rgba;
    gltex.min_filter = gltex.mag_filter = GL_NEAREST, gltex.wrap_s = gltex.wrap_t = GL_REPEAT;
    gltex.dirty = 1;
    bound = &gltex;
    all[0] = &gltex, nall = 1;
}

static void gl_texel(float u, float v, float *t)
{
    int s = (int)floorf(u * 16), r = (int)floorf(v * 16), k;
    s = ((s % 16) + 16) % 16, r = ((r % 16) + 16) % 16;
    for (k = 0; k < 4; k++)
        t[k] = tex_rgba[4 * (r * 16 + s) + k];
}

static float factor(GLenum f, const float *s, const float *d, int k)
{
    switch (f) {
    case GL_ZERO: return 0;
    case GL_ONE: return 255;
    case GL_SRC_COLOR: return s[k];
    case GL_ONE_MINUS_SRC_COLOR: return 255 - s[k];
    case GL_DST_COLOR: return d[k];
    case GL_SRC_ALPHA: return s[3];
    case GL_ONE_MINUS_SRC_ALPHA: return 255 - s[3];
    default: return 255;
    }
}

/* One triangle through the back end; the worst difference from GL over its pixels, *twice: pixels a pass covered
   twice (npass the passes expected) */
static float draw(const gv *g, GLenum src, GLenum dst, GLenum mode, int textured, int npass, int *twice)
{
    static float before[H][W][3];
    dgl_cvtx c[3];
    float worst = 0;
    int i, px, py;
    background();
    memcpy(before, fb, sizeof fb);
    dgl_gl.blend = src != GL_ONE || dst != GL_ZERO;
    dgl_gl.blend_src = src, dgl_gl.blend_dst = dst;
    dgl_gl.texture_2d = textured;
    env.mode = mode;
    dgl_gl.dirty = ~0u;
    if (!textured)
        bound = NULL;
    for (i = 0; i < 3; i++) {
        memset(&c[i], 0, sizeof c[i]);
        c[i].x = g[i].x / W * 2 - 1, c[i].y = 1 - g[i].y / H * 2, c[i].z = 0, c[i].w = 1;
        c[i].r = g[i].r, c[i].g = g[i].g, c[i].b = g[i].b, c[i].a = g[i].a, c[i].s = g[i].s, c[i].t = g[i].t;
        c[i].eye_d = dgl_gl.fog ? fog_d[i] : 1;
    }
    npasses_masked = 0, ndepth = 0;
    CHECK(tb_begin());
    tb_triangle(&c[0], &c[1], &c[2], &c[2]);
    tb_end();
    *twice = 0;
    for (py = 0; py < H; py++)
        for (px = 0; px < W; px++) {
            float x[3], y[3], wt[3], s[4] = { 0, 0, 0, 0 }, u = 0, v = 0, d[3], k, fogf;
            int j;
            for (i = 0; i < 3; i++)
                x[i] = g[i].x, y[i] = g[i].y;
            if (cover[py][px] > npass)
                (*twice)++;
            if (!weights(x, y, (float)px + 0.5f, (float)py + 0.5f, wt))
                continue;
            if (getenv("PM2BE_WHERE") && dgl_gl.fog && cover[py][px] < npass)
                fprintf(stderr, "  (%d,%d) covered %d times of %d\n", px, py, cover[py][px], npass);
            for (i = 0; i < 3; i++) {
                s[0] += wt[i] * g[i].r * 255, s[1] += wt[i] * g[i].g * 255, s[2] += wt[i] * g[i].b * 255;
                s[3] += wt[i] * g[i].a * 255, u += wt[i] * g[i].s, v += wt[i] * g[i].t;
            }
            {
                float fd = 0;
                for (i = 0; i < 3; i++)
                    fd += wt[i] * fog_d[i];
                fogf = dgl_gl.fog ? (10.0f - fd) / 10.0f : 1.0f;
            }
            if (textured) {
                float t[4];
                const float fu = u * 16 - floorf(u * 16), fv = v * 16 - floorf(v * 16);
                if (fu < 0.01f || fu > 0.99f || fv < 0.01f || fv > 0.99f)
                    continue;           /* (a texel's edge: either texel is NEAREST's, as the slices' rounding goes) */
                gl_texel(u, v, t);
                if (mode == GL_REPLACE)
                    memcpy(s, t, sizeof s);
                else
                    for (j = 0; j < 4; j++)
                        s[j] = s[j] * t[j] / 255;
            }
            if (dgl_gl.fog)                     /* (GL fogs the source before blending) */
                for (j = 0; j < 3; j++)
                    s[j] = fogf * s[j] + (1 - fogf) * dgl_gl.fog_color[j] * 255;
            if (at_on && fabsf(s[3] / 255 - at_ref_gl) < 1.0f / 32)
                continue;               /* (within a slice of the reference: either way) */
            for (j = 0; j < 3; j++) {
                d[j] = before[py][px][j];
                if (at_on && !(s[3] / 255 > at_ref_gl)) {
                    if (fabsf(d[j] - fb[py][px][j]) > worst)
                        worst = fabsf(d[j] - fb[py][px][j]);
                    continue;
                }
                k = (s[j] * factor(src, s, d, j) + d[j] * factor(dst, s, d, j)) / 255;
                k = k > 255 ? 255 : k;
                if (fabsf(k - fb[py][px][j]) > worst) {
                    worst = fabsf(k - fb[py][px][j]);
                    if (getenv("PM2BE_WHERE"))
                        fprintf(stderr, "  (%d,%d) ch %d: GL %.1f, drawn %.1f (dst %.1f src %.1f u %.4f v %.4f)\n", px, py,
                                j, (double)k, (double)fb[py][px][j], (double)d[j], (double)s[j], (double)(u * 16),
                                (double)(v * 16));
                }
            }
        }
    return worst;
}

static const gv tri_a[3] = {
    { 4, 6, 1.0f, 0.2f, 0.3f, 0.0f, 0.0f, 0.0f },
    { 60, 10, 0.3f, 0.9f, 0.2f, 1.0f, 1.0f, 0.0f },
    { 20, 58, 0.2f, 0.4f, 1.0f, 0.5f, 0.3f, 1.0f },
};
static const gv tri_odd[3] = {         /* (tri_a off the pixel grid: no centre on an edge or a split's midpoint) */
    { 4.137f, 6.291f, 1.0f, 0.2f, 0.3f, 0.0f, 0.0f, 0.0f },
    { 60.213f, 10.377f, 0.3f, 0.9f, 0.2f, 1.0f, 1.0f, 0.0f },
    { 20.419f, 58.173f, 0.2f, 0.4f, 1.0f, 0.5f, 0.3f, 1.0f },
};
static const gv tri_white[3] = {
    { 4, 6, 1, 1, 1, 0.2f, 0.0f, 0.0f }, { 60, 10, 1, 1, 1, 1.0f, 1.0f, 0.0f }, { 20, 58, 1, 1, 1, 0.6f, 0.3f, 1.0f },
};

/* ---- Levels: a receding floor, each level of its texture a colour of its own ------------------------------------ */
static dgl_texture lod_tex;

static void lod_case(void)
{
    static const float world[4][5] = {          /* (x, y, z in the eye's space; s, t) */
        { -1.0f, -1.0f, -1.1f, 0, 0 }, { 1.0f, -1.0f, -1.1f, 8, 0 }, { 1.0f, -1.0f, -30.0f, 8, 120 },
        { -1.0f, -1.0f, -30.0f, 0, 120 } };
    static const unsigned char level_rgb[7][3] = { { 255, 0, 0 }, { 0, 255, 0 }, { 0, 0, 255 }, { 255, 255, 0 },
                                                   { 0, 255, 255 }, { 255, 0, 255 }, { 255, 255, 255 } };
    const float n = 1.0f, f = 100.0f;
    dgl_cvtx c[4];
    wv w[4];
    int i, l, px, py, covered = 0, wrong = 0, far_off = 0, size = 64;
    /* the texture: 64 x 64, its levels solid colours */
    memset(&lod_tex, 0, sizeof lod_tex);
    for (l = 0; size >= 1; l++, size /= 2) {
        dgl_level *L = &lod_tex.level[l];
        int k;
        L->w = L->h = size, L->ifc = DGL_IF_RGB, L->ifmt = GL_RGB8;
        L->rgba = (unsigned char *)malloc((size_t)size * size * 4);
        for (k = 0; k < size * size; k++)
            memcpy(L->rgba + 4 * k, level_rgb[l], 3), L->rgba[4 * k + 3] = 255;
    }
    lod_tex.max_level = l - 1;
    lod_tex.min_filter = GL_NEAREST_MIPMAP_NEAREST, lod_tex.mag_filter = GL_NEAREST;
    lod_tex.wrap_s = lod_tex.wrap_t = GL_REPEAT, lod_tex.dirty = 1;
    bound = &lod_tex, all[0] = &lod_tex, nall = 1;
    split_depth = 4;                    /* (the slices: an opt-in, DGL_PM2_SPLIT) */
    tex_reset(4096, 4096 + 512u * 1024u);
    /* the floor through a 60-degree projection, square */
    for (i = 0; i < 4; i++) {
        const float cot = 1.7320508f;
        memset(&c[i], 0, sizeof c[i]);
        c[i].x = cot * world[i][0], c[i].y = cot * world[i][1];
        c[i].z = (f + n) / (n - f) * world[i][2] + 2 * f * n / (n - f), c[i].w = -world[i][2];
        c[i].r = c[i].g = c[i].b = c[i].a = 1, c[i].s = world[i][3], c[i].t = world[i][4], c[i].eye_d = 1;
    }
    background();
    dgl_gl.blend = 0, dgl_gl.texture_2d = 1, env.mode = GL_REPLACE, dgl_gl.dirty = ~0u;
    CHECK(tb_begin());
    tb_triangle(&c[0], &c[1], &c[2], &c[2]);
    tb_triangle(&c[0], &c[2], &c[3], &c[3]);
    tb_end();
    /* GL's level at each pixel: lambda there, from the triangle's own planes */
    for (i = 0; i < 4; i++)
        project(&c[i], &w[i], &c[i]);
    for (py = 0; py < H; py++)
        for (px = 0; px < W; px++) {
            const int tri[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } };
            int k, got = -1;
            for (k = 0; k < 2; k++) {
                float x[3], y[3], wt[3];
                planes P;
                int e, want;
                for (e = 0; e < 3; e++)
                    x[e] = w[tri[k][e]].x, y[e] = w[tri[k][e]].y;
                if (!weights(x, y, (float)px + 0.5f, (float)py + 0.5f, wt))
                    continue;
                planes_of(&P, &w[tri[k][0]], &w[tri[k][1]], &w[tri[k][2]]);
                want = class_of(lambda_at(&P, (double)px + 0.5, (double)py + 0.5)) >> 1;
                for (e = 0; e < 7; e++)
                    if (fabsf(fb[py][px][0] - level_rgb[e][0]) < 2 && fabsf(fb[py][px][1] - level_rgb[e][1]) < 2
                        && fabsf(fb[py][px][2] - level_rgb[e][2]) < 2)
                        got = e;
                covered++;
                if (getenv("PM2BE_LOD") && (px % 8 == 0))
                    fprintf(stderr, "  lod (%d,%d) want %d got %d lambda %.2f\n", px, py, want, got,
                            lambda_at(&P, (double)px + 0.5, (double)py + 0.5));
                if (got != want)
                    wrong++, far_off += got < 0 || abs(got - want) > 1;
                break;
            }
        }
    /* (the class taken linear between the corners: off at some boundaries' pixels by a level at most) */
    CHECK(covered > 500);
    CHECK(wrong * 100 <= covered * 6);
    CHECK(far_off == 0);
    if (getenv("PM2BE_WHERE") || wrong * 100 > covered * 6 || far_off)
        fprintf(stderr, "levels: %d of %d pixels at another level than GL's (%d more than one off)\n", wrong, covered,
                far_off);
    split_depth = 0;
    for (l = 0; l < DGL_MAX_LEVELS; l++)
        free(lod_tex.level[l].rgba), lod_tex.level[l].rgba = NULL;
    tex_drop(&lod_tex);
    bound = NULL, nall = 0;
}

/* A receding floor hazed (white, untextured, linear fog to black over 0..30): the chip takes the factor linear in
   screen space, GL in the eye's; fog_split cuts where that would be off by more than 1/32 */
static void fog_floor_case(void)
{
    static const float world[4][3] = { { -1.0f, -1.0f, -1.1f }, { 1.0f, -1.0f, -1.1f }, { 1.0f, -1.0f, -30.0f },
                                       { -1.0f, -1.0f, -30.0f } };
    const float n = 1.0f, f = 100.0f;
    dgl_cvtx c[4];
    wv w[4];
    int i, px, py, covered = 0;
    float worst = 0;
    for (i = 0; i < 4; i++) {
        const float cot = 1.7320508f;
        memset(&c[i], 0, sizeof c[i]);
        c[i].x = cot * world[i][0], c[i].y = cot * world[i][1];
        c[i].z = (f + n) / (n - f) * world[i][2] + 2 * f * n / (n - f), c[i].w = -world[i][2];
        c[i].r = c[i].g = c[i].b = c[i].a = 1, c[i].eye_d = -world[i][2];
    }
    background();
    bound = NULL;
    dgl_gl.blend = 0, dgl_gl.texture_2d = 0, dgl_gl.fog = 1, dgl_gl.fog_mode = GL_LINEAR;
    dgl_gl.fog_start = 0, dgl_gl.fog_end = 30;
    dgl_gl.fog_color[0] = dgl_gl.fog_color[1] = dgl_gl.fog_color[2] = 0;
    dgl_gl.dirty = ~0u;
    CHECK(tb_begin());
    tb_triangle(&c[0], &c[1], &c[2], &c[2]);
    tb_triangle(&c[0], &c[2], &c[3], &c[3]);
    tb_end();
    for (i = 0; i < 4; i++)
        project(&c[i], &w[i], &c[i]);
    for (py = 0; py < H; py++)
        for (px = 0; px < W; px++) {
            const int tri[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } };
            int k;
            for (k = 0; k < 2; k++) {
                float x[3], y[3], wt[3], qd = 0, q = 0, gl;
                int e;
                for (e = 0; e < 3; e++)
                    x[e] = w[tri[k][e]].x, y[e] = w[tri[k][e]].y;
                if (!weights(x, y, (float)px + 0.5f, (float)py + 0.5f, wt))
                    continue;
                for (e = 0; e < 3; e++)                 /* (the eye's distance, perspective-correct) */
                    qd += wt[e] * w[tri[k][e]].q * c[tri[k][e]].eye_d, q += wt[e] * w[tri[k][e]].q;
                gl = 255.0f * (30.0f - qd / q) / 30.0f;
                covered++;
                if (fabsf(gl - fb[py][px][0]) > worst)
                    worst = fabsf(gl - fb[py][px][0]);
                break;
            }
        }
    CHECK(covered > 500);
    CHECK(worst <= 12.0f);              /* (1/32 a split's aim, three deep at most: 1.1 to 30 needs more) */
    if (getenv("PM2BE_WHERE") || worst > 12.0f)
        fprintf(stderr, "fog floor: worst %.1f of %d pixels\n", (double)worst, covered);
    dgl_gl.fog = 0;
}

/* ---- The heap: what a frame's textures cost when they don't all fit -------------------------------------------- */
static dgl_texture heap_tex[8];

/* A w x h RGB texture (mipmapped: its whole chain), grey or coloured, its levels GL's copies */
static void heap_texture(dgl_texture *t, int w, int h, int mip, int grey)
{
    int l = 0;
    memset(t, 0, sizeof *t);
    for (;;) {
        dgl_level *L = &t->level[l];
        int i;
        L->w = w, L->h = h, L->ifc = DGL_IF_RGB, L->ifmt = GL_RGB;
        L->rgba = (unsigned char *)malloc((size_t)w * h * 4);
        for (i = 0; i < w * h; i++) {
            unsigned char *p = L->rgba + 4 * i;
            p[0] = (unsigned char)(i * 7), p[1] = grey ? p[0] : (unsigned char)(i * 3), p[2] = grey ? p[0] : 99;
            p[3] = 255;
        }
        if (!mip || (w == 1 && h == 1))
            break;
        w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1, l++;
    }
    t->max_level = l;
    t->min_filter = mip ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR, t->mag_filter = GL_LINEAR;
    t->wrap_s = t->wrap_t = GL_REPEAT;
    t->dirty = 1;
}

static void heap_free(dgl_texture *t)
{
    int l;
    tex_drop(t);
    for (l = 0; l < DGL_MAX_LEVELS; l++)
        free(t->level[l].rgba), t->level[l].rgba = NULL;
}

/* One frame: each of n textures drawn once with (blend: a lightmap's DST_COLOR, ZERO pass for the odd ones) */
static void heap_frame(int n, int lightmaps)
{
    static const gv small[3] = { { 2, 2, 1, 1, 1, 1, 0, 0 }, { 6, 2, 1, 1, 1, 1, 1, 0 }, { 2, 6, 1, 1, 1, 1, 0, 1 } };
    dgl_cvtx c[3];
    int k, i;
    rg_pm2.front_is_a ^= 1;             /* (a swap) */
    for (k = 0; k < n; k++) {
        const int lm = lightmaps && (k & 1);
        bound = &heap_tex[k];
        dgl_gl.texture_2d = 1;
        dgl_gl.blend = lm;
        dgl_gl.blend_src = lm ? GL_DST_COLOR : GL_ONE, dgl_gl.blend_dst = GL_ZERO;
        env.mode = lm ? GL_REPLACE : GL_MODULATE;
        dgl_gl.dirty = ~0u;
        for (i = 0; i < 3; i++) {
            memset(&c[i], 0, sizeof c[i]);
            c[i].x = small[i].x / W * 2 - 1, c[i].y = 1 - small[i].y / H * 2, c[i].w = 1;
            c[i].r = c[i].g = c[i].b = c[i].a = 1, c[i].s = small[i].s, c[i].t = small[i].t, c[i].eye_d = 1;
        }
        CHECK(tb_begin());
        tb_triangle(&c[0], &c[1], &c[2], &c[2]);
        tb_end();
    }
}

/* Texture memory short with blocks retired (an async swap's frames not yet finished): the oldest such frame waited
   for (dgl_reap_wait: here the card "finishes" it at once) before any Sync; nothing to wait for, or DGL_PM2_DRAWN=0
   (reap_wait 0): the Sync, counted in DGL-TEX's syncs and DGL-PM2TEX's */
float dgl_texq_fold(dgl_cvtx *c) { (void)c; return 1.0f; }  /* (texq.c's: no unit with q here) */
static int syncs_asked;
int dgl_sync(void) { syncs_asked++; return 0; }
void dgl_yield_maybe(int engine) { (void)engine; }

/* Depths read back (conform t80): the localbuffer's rows top down, GL's rows up; Z16 over 65535, Z15 (the stencil in
   bit 15) over 32767; outside the window 0; a sync first */
static void depth_cases(void)
{
    static float out[3 * 2];
    volatile uint8_t *was = pm2.fb;
    const rg_pm2_ctx keep = rg_pm2;
    uint16_t *z;
    int x, y;
    pm2.fb = vram;
    rg_pm2.width = 8, rg_pm2.height = 4, rg_pm2.pitch_px = 32, rg_pm2.depth_bits = 16, rg_pm2.stencil_bits = 0;
    rg_pm2.z_off = 4096;
    z = (uint16_t *)(vram + 4096);
    for (y = 0; y < 4; y++)
        for (x = 0; x < 8; x++)
            z[y * 32 + x] = (uint16_t)(y * 1000 + x * 10);
    z[3 * 32 + 1] = 0xFFFF;
    syncs_asked = 0;
    read_depth(1, 0, 3, 2, out);                /* (GL's row 0 is the buffer's bottom row, 3) */
    CHECK(syncs_asked == 1);
    CHECK(out[0] == 1.0f);
    CHECK(fabsf(out[1] - 3020.0f / 65535.0f) < 1e-7f);
    CHECK(fabsf(out[3] - 2010.0f / 65535.0f) < 1e-7f);  /* (GL's row 1: the buffer's row 2) */
    read_depth(7, 3, 3, 2, out);                /* (x 8, 9 and GL's row 4 outside: 0) */
    CHECK(fabsf(out[0] - 70.0f / 65535.0f) < 1e-7f && out[1] == 0 && out[2] == 0 && out[3] == 0);
    rg_pm2.stencil_bits = 1, rg_pm2.depth_bits = 15;
    z[3 * 32 + 1] = 0xFFFF;                     /* (stencil set, Z15 all ones) */
    read_depth(1, 0, 1, 1, out);
    CHECK(out[0] == 1.0f);
    z[3 * 32 + 1] = 0x8000u | 16383u;
    read_depth(1, 0, 1, 1, out);
    CHECK(fabsf(out[0] - 16383.0f / 32767.0f) < 1e-7f);
    rg_pm2 = keep;
    pm2.fb = was;
}

static int reap_calls, reap_answer;
int dgl_reap_wait(void)
{
    reap_calls++;
    if (reap_answer)
        dgl_vram_sync_done();
    return reap_answer;
}

static void reap_cases(void)
{
    uint32_t a, b, c;
    const uint32_t s0 = tex_syncs, w0 = reap_waits, d0 = dgl_texc.syncs;
    tex_reset(4096, 4096 + 64u * 1024u);
    CHECK(dgl_vram_alloc(32u * 1024u, &a) == 0);
    CHECK(dgl_vram_alloc(32u * 1024u, &b) == 0);
    CHECK(dgl_vram_retire(a) == 0);
    reap_answer = 1, reap_calls = 0;
    CHECK(room(32u * 1024u, &c, NULL, 0) == 0);             /* (the frame waited for: its block back, no Sync) */
    CHECK(reap_calls == 1 && reap_waits - w0 == 1 && tex_syncs == s0 && dgl_texc.syncs == d0);
    CHECK(dgl_vram_retire(b) == 0);
    reap_answer = 0, reap_calls = 0;
    CHECK(room(32u * 1024u, &a, NULL, 0) == 0);             /* (nothing to wait for: the Sync) */
    CHECK(reap_calls == 1 && tex_syncs == s0 + 1u && dgl_texc.syncs == d0 + 1u);
    CHECK(dgl_vram_retire(c) == 0);
    reap_wait = 0, reap_answer = 1, reap_calls = 0;
    CHECK(room(32u * 1024u, &b, NULL, 0) == 0);             /* (DGL_PM2_DRAWN=0: the Sync, as before) */
    CHECK(reap_calls == 0 && tex_syncs == s0 + 2u);
    reap_wait = 1;
    dgl_vram_free(a), dgl_vram_free(b);
    tex_reset(4096, (uint32_t)sizeof vram);
}

static void heap_cases(void)
{
    uint32_t u0;
    int k, f;
    dgl_gl.depth_test = 0;
    /* Six 128 x 128 textures (32 KB each at 565) in a 160 KB heap, drawn in turn every frame: oldest-first would
       upload all six each frame; the frame-aware choice reloads what doesn't fit */
    for (k = 0; k < 6; k++)
        heap_texture(&heap_tex[k], 128, 128, 0, 0);
    nall = 6;
    for (k = 0; k < 6; k++)
        all[k] = &heap_tex[k];
    tex_reset(4096, 4096 + 160u * 1024u);
    for (f = 0; f < 3; f++)
        heap_frame(6, 0);
    u0 = uploads_;
    for (f = 0; f < 4; f++)
        heap_frame(6, 0);
    CHECK((uploads_ - u0) <= 4 * 3);    /* (four fit: two a frame at best; oldest-first, all six) */
    if ((uploads_ - u0) > 12) fprintf(stderr, "heap: %lu uploads in 4 frames of 6 textures\n", (unsigned long)(uploads_ - u0));
    /* Nothing reloaded once the frame's textures fit */
    tex_reset(4096, 4096 + 256u * 1024u);
    for (f = 0; f < 2; f++)
        heap_frame(6, 0);
    u0 = uploads_;
    heap_frame(6, 0);
    CHECK(uploads_ - u0 == 0);
    for (k = 0; k < 6; k++)
        heap_free(&heap_tex[k]);

    /* Coloured lightmaps (the odd ones, DST_COLOR, ZERO: no plain copy, three CI8 channels: 48 KB) beside bases (32
       KB) in 140 KB: the channels would evict what the frame draws with, so a lightmap's copy is one through its own
       palette (16 KB; until 2026-12-13 its luminance: Toy Town's light grey on the card), kept so; then nothing
       reloads */
    for (k = 0; k < 4; k++)
        heap_texture(&heap_tex[k], 128, 128, 0, 0);
    nall = 4;
    for (k = 0; k < 4; k++)
        all[k] = &heap_tex[k];
    tex_reset(4096, 4096 + 140u * 1024u);
    lum_falls = 0, pal_copies = 0;
    for (f = 0; f < 3; f++)
        heap_frame(4, 1);
    CHECK(pal_copies >= 1);
    CHECK(lum_falls == 0);
    CHECK(((xtex *)heap_tex[1].be) != NULL && !((xtex *)heap_tex[1].be)->plain);
    CHECK(((xtex *)heap_tex[3].be) != NULL && ((xtex *)heap_tex[3].be)->chans == CH_PAL);
    u0 = uploads_;
    heap_frame(4, 1);
    CHECK(uploads_ - u0 == 0);
    for (k = 0; k < 4; k++)
        heap_free(&heap_tex[k]);

    /* A mipmapped 256 x 256 (170 KB at 565) where a frame's other texture leaves 120 KB: drawn from its 128 x 128 */
    heap_texture(&heap_tex[0], 128, 128, 0, 0);
    heap_texture(&heap_tex[1], 256, 256, 1, 0);
    nall = 2, all[0] = &heap_tex[0], all[1] = &heap_tex[1];
    tex_reset(4096, 4096 + 160u * 1024u);
    for (f = 0; f < 3; f++)
        heap_frame(2, 0);
    CHECK(heap_tex[1].be && ((xtex *)heap_tex[1].be)->skip == 1);
    CHECK(heap_tex[1].be && ((xtex *)heap_tex[1].be)->lvl[0].lw == 7);
    u0 = uploads_;
    heap_frame(2, 0);
    CHECK(uploads_ - u0 == 0);
    heap_free(&heap_tex[0]), heap_free(&heap_tex[1]);
    nall = 0;
    bound = NULL;
}

void unit_run(void)
{
    int twice;
    float e;
    rg_pm2.active = 1, rg_pm2.width = W, rg_pm2.height = H, rg_pm2.pitch_px = W, rg_pm2.bpp = 16;
    rg_pm2.depth_bits = 16;
    dgl_ctx.active = 1, dgl_ctx.width = dgl_ctx.height = H, dgl_ctx.width = W;
    dgl_gl.viewport[0] = dgl_gl.viewport[1] = 0, dgl_gl.viewport[2] = W, dgl_gl.viewport[3] = H;
    dgl_gl.depth_near = 0, dgl_gl.depth_far = 1;
    dgl_gl.color_mask[0] = dgl_gl.color_mask[1] = dgl_gl.color_mask[2] = dgl_gl.color_mask[3] = 1;
    dgl_gl.shade_model = GL_SMOOTH;
    dgl_vram_init(4096, sizeof vram);
    install();
    pal_force = 0;                      /* (the three channel copies first; the paletted copy below) */

    /* Flat alpha: SRC_ALPHA, ONE_MINUS_SRC_ALPHA with alpha 0 to 1 across, sliced to 1/32 (half a slice: 4 of 255) */
    e = draw(tri_a, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_MODULATE, 0, 1, &twice);
    CHECK(e <= 5.0f);
    CHECK(twice == 0);
    if (e > 5.0f) fprintf(stderr, "84 sliced: worst %.1f\n", (double)e);
    e = draw(tri_a, GL_SRC_ALPHA, GL_ONE, GL_MODULATE, 0, 1, &twice);     /* (premultiplied: exact per vertex) */
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "SRC_ALPHA, ONE: worst %.1f\n", (double)e);
    e = draw(tri_a, GL_ONE, GL_ONE, GL_MODULATE, 0, 1, &twice);
    CHECK(e <= 1.0f);

    /* The colour recipes, untextured coloured vertices: a pass a channel, each sliced by its own alpha */
    e = draw(tri_a, GL_ZERO, GL_SRC_COLOR, GL_MODULATE, 0, 3, &twice);
    CHECK(e <= 5.0f);
    CHECK(npasses_masked == 3);
    CHECK(twice == 0);
    if (e > 5.0f) fprintf(stderr, "ZERO, SRC_COLOR: worst %.1f\n", (double)e);
    e = draw(tri_a, GL_DST_COLOR, GL_ZERO, GL_MODULATE, 0, 3, &twice);
    CHECK(e <= 5.0f);
    e = draw(tri_a, GL_ZERO, GL_ONE_MINUS_SRC_COLOR, GL_MODULATE, 0, 3, &twice);
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "ZERO, 1-SRC_COLOR: worst %.1f\n", (double)e);
    e = draw(tri_a, GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_MODULATE, 0, 3, &twice);
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "ONE, 1-SRC_COLOR: worst %.1f\n", (double)e);

    /* Textured: an RGB texture (REPLACE: one pass a channel through its CI8 copies), then under coloured vertices
       (MODULATE: ZERO, SRC_COLOR adds a pass a channel for the vertices) */
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_white, GL_ZERO, GL_SRC_COLOR, GL_REPLACE, 1, 3, &twice);
    CHECK(e <= 2.0f);
    CHECK(npasses_masked == 3);
    if (e > 2.0f) fprintf(stderr, "textured ZERO, SRC_COLOR (REPLACE): worst %.1f\n", (double)e);
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_a, GL_ZERO, GL_SRC_COLOR, GL_MODULATE, 1, 6, &twice);
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "textured ZERO, SRC_COLOR (MODULATE): worst %.1f\n", (double)e);
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_a, GL_ZERO, GL_ONE_MINUS_SRC_COLOR, GL_MODULATE, 1, 3, &twice);
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "textured ZERO, 1-SRC_COLOR: worst %.1f\n", (double)e);
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_a, GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_MODULATE, 1, 3, &twice);
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "textured ONE, 1-SRC_COLOR: worst %.1f\n", (double)e);

    /* The same through a paletted copy (the default; DGL_PM2_PAL=0 gave the three copies above): one CI8 map, the LUT
       the palette's channel a pass; the 16 x 16's colours within the palette's RGB555 cells */
    pal_force = 1;
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_white, GL_ZERO, GL_SRC_COLOR, GL_REPLACE, 1, 3, &twice);
    CHECK(e <= 2.0f);
    CHECK(npasses_masked == 3);
    CHECK(gltex.be && ((xtex *)gltex.be)->chans == CH_PAL);
    if (e > 2.0f) fprintf(stderr, "paletted ZERO, SRC_COLOR (REPLACE): worst %.1f\n", (double)e);
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_a, GL_DST_COLOR, GL_ZERO, GL_MODULATE, 1, 6, &twice);
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "paletted DST_COLOR, ZERO (MODULATE): worst %.1f\n", (double)e);
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_a, GL_ZERO, GL_ONE_MINUS_SRC_COLOR, GL_MODULATE, 1, 3, &twice);
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "paletted ZERO, 1-SRC_COLOR: worst %.1f\n", (double)e);
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_a, GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_MODULATE, 1, 3, &twice);
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "paletted ONE, 1-SRC_COLOR: worst %.1f\n", (double)e);
    pal_force = 0;

    /* The global table: an opaque RGB texture of 256 colours goes CI8 through it (the LUT the table), drawn as GL
       would; the rules on synthetic levels: a base image's new colours join while there's room, all or none; a
       mipmap level only with every colour there already */
    {
        uint8_t lv[4 * 300];
        int k2;
        texture(DGL_IF_RGB, GL_RGB8, 0);
        e = draw(tri_a, GL_ONE, GL_ZERO, GL_MODULATE, 1, 1, &twice);
        CHECK(e <= 2.0f);
        CHECK(gltex.be && ((xtex *)gltex.be)->lut == LK_G && ((xtex *)gltex.be)->lvl[0].fmt == PM2_TF_CI8);
        CHECK(gtab_n >= 1 && lut[0] == gtab[0] && lut[gtab_n - 1] == gtab[gtab_n - 1]);
        if (e > 2.0f) fprintf(stderr, "RGB through the global table: worst %.1f\n", (double)e);
        tex_drop(&gltex);
        gtab_reset();
        for (k2 = 0; k2 < 300; k2++)
            lv[4 * k2] = (uint8_t)k2, lv[4 * k2 + 1] = (uint8_t)(k2 >> 8), lv[4 * k2 + 2] = 7, lv[4 * k2 + 3] = 255;
        CHECK(gtab_level(lv, 200, 1) == 1);             /* (200 colours join) */
        CHECK(gtab_n == 200);
        CHECK(gtab_level(lv, 300, 1) == 0);             /* (100 new: 56 places) */
        CHECK(gtab_n == 200);
        CHECK(gtab_level(lv, 150, 0) == 1);             /* (a mipmap level within the table) */
        CHECK(gtab_level(lv + 4 * 150, 60, 0) == 0);    /* (ten new colours: a mipmap level can't add) */
        CHECK(gtab_n == 200);
        CHECK(gtab_level(lv + 4 * 190, 66, 1) == 1);    /* (56 new: exactly the room) */
        CHECK(gtab_n == 256);
        CHECK(gtab_find(0xFF000000u | 255u << 16 | 7u) == 255);
        gtab_reset();
    }

    /* An opaque grey RGB texture: CI8 through the luminance LUT (8 bits a channel), drawn plain and as a glow */
    texture(DGL_IF_RGB, GL_RGB8, 1);
    e = draw(tri_a, GL_ONE, GL_ZERO, GL_MODULATE, 1, 1, &twice);
    CHECK(e <= 2.0f);
    CHECK(gltex.be && ((xtex *)gltex.be)->lvl[0].fmt == PM2_TF_CI8 && ((xtex *)gltex.be)->lut == LK_L);
    if (e > 2.0f) fprintf(stderr, "grey RGB as CI8 (MODULATE): worst %.1f\n", (double)e);
    texture(DGL_IF_RGB, GL_RGB8, 1);
    e = draw(tri_a, GL_ONE, GL_ONE, GL_MODULATE, 1, 1, &twice);
    CHECK(e <= 2.0f);
    if (e > 2.0f) fprintf(stderr, "grey RGB as CI8 (ONE, ONE): worst %.1f\n", (double)e);

    /* Toy Town's glows: ONE, ONE of an RGB texture under coloured vertices (MODULATE), one pass through 81 with the
       source's alpha 0 */
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_a, GL_ONE, GL_ONE, GL_MODULATE, 1, 1, &twice);
    CHECK(e <= 2.0f);
    if (e > 2.0f) fprintf(stderr, "textured ONE, ONE (MODULATE): worst %.1f\n", (double)e);

    /* GLQuake's lightmaps: a luminance texture, ZERO, ONE_MINUS_SRC_COLOR, one pass with no masks */
    texture(DGL_IF_LUMINANCE, GL_LUMINANCE, 1);
    e = draw(tri_white, GL_ZERO, GL_ONE_MINUS_SRC_COLOR, GL_REPLACE, 1, 1, &twice);
    CHECK(e <= 2.0f);
    CHECK(npasses_masked == 0);

    /* SRC_ALPHA, ONE of a texture with alpha: its premultiplied copy */
    texture(DGL_IF_RGBA, GL_RGBA8, 2);
    e = draw(tri_a, GL_SRC_ALPHA, GL_ONE, GL_MODULATE, 1, 1, &twice);
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "textured SRC_ALPHA, ONE: worst %.1f\n", (double)e);

    /* The alpha test on the vertices' alpha (untextured: the host's, a slice at a time), and on a texture's under
       MODULATE (the chroma test's, which the model leaves out: the slices' host decisions alone are checked) */
    bound = NULL;
    at_on = 1, at_ref_gl = 0.5f;
    e = draw(tri_a, GL_ONE, GL_ZERO, GL_MODULATE, 0, 1, &twice);
    CHECK(e <= 1.0f);
    if (e > 1.0f) fprintf(stderr, "alpha test GREATER 0.5: worst %.1f\n", (double)e);
    e = draw(tri_a, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_MODULATE, 0, 1, &twice);
    CHECK(e <= 5.0f);
    at_on = 0;

    /* SRC_ALPHA, ONE_MINUS_SRC_ALPHA of a texture with alpha under coloured vertices of varying alpha */
    texture(DGL_IF_RGBA, GL_RGBA8, 2);
    e = draw(tri_a, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_MODULATE, 1, 1, &twice);
    CHECK(e <= 5.0f);
    if (e > 5.0f) fprintf(stderr, "textured 84: worst %.1f\n", (double)e);

    /* Fog under the colour blends: white fog folded into ZERO, SRC_COLOR's alpha (a hazed lightmap pass), black fog
       into ZERO, ONE_MINUS_SRC_COLOR's; the chip's fog off for them */
    dgl_gl.fog = 1, dgl_gl.fog_mode = GL_LINEAR, dgl_gl.fog_start = 0, dgl_gl.fog_end = 10;
    fog_d[0] = 1, fog_d[1] = 9, fog_d[2] = 5;
    dgl_gl.fog_color[0] = dgl_gl.fog_color[1] = dgl_gl.fog_color[2] = 1;
    bound = NULL;
    e = draw(tri_odd, GL_ZERO, GL_SRC_COLOR, GL_MODULATE, 0, 3, &twice);
    CHECK(e <= 6.0f);
    if (e > 6.0f) fprintf(stderr, "white fog, ZERO, SRC_COLOR: worst %.1f\n", (double)e);
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_white, GL_DST_COLOR, GL_ZERO, GL_REPLACE, 1, 3, &twice);
    CHECK(e <= 9.0f);
    if (e > 6.0f) fprintf(stderr, "white fog, textured DST_COLOR, ZERO: worst %.1f\n", (double)e);
    dgl_gl.fog_color[0] = dgl_gl.fog_color[1] = dgl_gl.fog_color[2] = 0;
    e = draw(tri_white, GL_ZERO, GL_ONE_MINUS_SRC_COLOR, GL_REPLACE, 1, 3, &twice);
    CHECK(e <= 9.0f);                   /* (fog alone in the alpha: slices of 1/16, 1/32 of the haze at most) */
    if (e > 9.0f) fprintf(stderr, "black fog, textured ZERO, 1-SRC_COLOR: worst %.1f\n", (double)e);
    dgl_gl.fog = 0;

    /* Depth written by a pass set's last pass only */
    dgl_gl.depth_test = 1, dgl_gl.depth_func = GL_LEQUAL, dgl_gl.depth_mask = 1;
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_white, GL_ZERO, GL_SRC_COLOR, GL_REPLACE, 1, 3, &twice);
    CHECK(ndepth >= 4);
    CHECK(ndepth >= 4 && depth_log[ndepth - 1] == 1 && depth_log[ndepth - 2] == 0 && depth_log[ndepth - 3] == 0);
    dgl_gl.depth_test = 0;
    /* A stopped engine: the device's reset (here a stub that brings it back), the textures dropped, the state sent
       again, the program going on; the allowance spent */
    texture(DGL_IF_RGB, GL_RGB8, 0);
    e = draw(tri_a, GL_ONE, GL_ZERO, GL_MODULATE, 1, 1, &twice);
    CHECK(gltex.be != NULL);
    {
        const int left = recover_left;
        rg_pm2.heap_off = 4096, rg_pm2.heap_end = (uint32_t)sizeof vram;    /* (the heap tex_reset makes again) */
        static uint32_t regs[0x1000];
        pm2.r0 = regs;                           /* (the stop's report reads region 0) */
        pm2_dead = 1, recovers = 0;
        engine_check();
        CHECK(recovers == 1 && pm2_dead == 0 && recover_left == left - 1);
        CHECK(gltex.be == NULL);                 /* (dropped: written again when next drawn with) */
        e = draw(tri_a, GL_ONE, GL_ZERO, GL_MODULATE, 1, 1, &twice);
        CHECK(e <= 2.0f && gltex.be != NULL);
    }
    /* (W5) The device's sync in a GLOS window (synced_win, the table's synced): nothing more without a take; after
       GLOS took the window's engine (its blocks not copied, the LUT gone) every texture's copy dropped and the state
       sent again before the next draw, which writes the texture again */
    win_lost = 0;
    dgl_pm2_backend.synced();
    CHECK(gltex.be != NULL);
    win_lost = 1;
    dgl_pm2_backend.synced();
    CHECK(gltex.be == NULL && lut_sig == 0xFFFFFFFFu && valid_ok == 0 && win_lost == 0);
    e = draw(tri_a, GL_ONE, GL_ZERO, GL_MODULATE, 1, 1, &twice);
    CHECK(e <= 2.0f && gltex.be != NULL);
    tex_drop(&gltex);
    lod_case();
    fog_floor_case();
    heap_cases();
    reap_cases();
    depth_cases();
}
