/* test_virgebe.c - the ViRGE back end's cut to the screen (src/backend/s3/backend.c, V4): the engine takes
 * unsigned window coordinates and clips only to the whole target, so the back end cuts every primitive on the CPU to
 * the rectangle the viewport, the scissor and the window share. Here the back end runs on the real clipper
 * (src/gl/clip.c) and heap (vram.c) against a model of the ViRGE layer's calls, and every vertex it gives virge_tri is
 * checked to lie in [0, w] x [0, h] of the target, finite, its depth, colour and 1/w in range. Cases: random
 * triangles and polygons under random, off-centre and oversized viewports and scissors (whose pixels are also
 * compared with the triangle's own, cut to the rectangle, by the top-left rule: none twice, none missing, none
 * outside), textured ones, wide lines, big points, non-finite vertices, and clears. VR2's: the alpha test's exact cut
 * on the vertices' alpha (the pixels against GL's test at their centres), the host's level a piece (its pieces tile
 * the triangle), the keyed and lightmap copies' texels, and fog's white texel; clamped textures' cuts (their pieces
 * tile the triangle, every coordinate sent on the texture); GL_DGL_texture_env_exact's answers against validate's own
 * decisions (t86's MODULATE). */
#include "unit.h"
#include "../../src/backend/s3/backend.c"
#include <stdarg.h>

/* ---- What the back end calls: DOS-GL's front end, the device, the layer ----------------------------------------- */
dgl_gl_state dgl_gl;
dgl_context dgl_ctx;
dgl_prim_counts dgl_prims;
dgl_sinks dgl_sink;
dgl_tex_counts dgl_texc;
int dgl_texq_aniso, dgl_texq_bias[2];
virge_chip virge;

#define W 160
#define H 120
static uint8_t vram[1u << 21];

static int surface(int which, rg_surface *s)
{
    s->off = which == RG_SURF_FRONT ? 0 : 0x10000u;
    s->pitch_bytes = W * 2, s->bpp = 15, s->width = W, s->height = H;
    return 0;
}
const rg_device rg_virge_device = { .name = "s3", .surface = surface };

int rg_virge_layout(uint32_t *front, uint32_t *back, uint32_t *z, int *z_pitch, int *pitch_bytes, int *bpp)
{
    *front = 0, *back = 0x10000u, *z = 0x20000u, *z_pitch = W * 2, *pitch_bytes = W * 2, *bpp = 15;
    return 0;
}

static dgl_texture *bound;
static dgl_texenv env;
dgl_texture *dgl_unit_texture(int unit) { (void)unit; return bound; }
const dgl_texenv *dgl_tex_env(int unit) { (void)unit; return &env; }
static dgl_texture *all[4];
static int nall;
int dgl_texture_count(void) { return nall; }
dgl_texture *dgl_texture_nth(int i) { return i >= 0 && i < nall ? all[i] : NULL; }
const unsigned char *dgl_level_rgba(const dgl_level *L, int slot) { (void)slot; return L->rgba; }
void dgl_level_rgba_done(void) { }
const dgl_palette *dgl_palette_for(const dgl_texture *t) { (void)t; return NULL; }
const unsigned char *dgl_palette_texel(const dgl_palette *p, unsigned i) { return p->rgba + 4 * i; }
int dgl_alpha_class(const unsigned char *rgba, long n)
{
    int c = DGL_ALPHA_OPAQUE;
    long i;
    for (i = 0; i < n; i++)
        if (rgba[4 * i + 3] != 255)
            c = rgba[4 * i + 3] == 0 && c == DGL_ALPHA_OPAQUE ? DGL_ALPHA_BINARY : DGL_ALPHA_GRADIENT;
    return c;
}
int dgl_poly_general(const GLint *ids, int n, GLint provoking) { (void)ids, (void)n, (void)provoking; return 0; }
int dgl_sync(void) { return 0; }
void dgl_yield_maybe(int engine) { (void)engine; }
GLfloat dgl_tex_lod_bias(int unit) { (void)unit; return 0; }
float dgl_texq_fold(dgl_cvtx *c) { (void)c; return 1.0f; }

/* The layer: the target, the state, the triangles */
static int tw, th, tex_on, sent, bad, clamp_check, off_texture;
static virge_texture last_tex;
static int cov[H][W];

void virge_3d_target(uint32_t dest_off, int dest_stride, int bpp, int w, int h, uint32_t zbuf_off, int zbuf_stride)
{
    (void)dest_off, (void)dest_stride, (void)bpp, (void)zbuf_off, (void)zbuf_stride;
    tw = w, th = h;
}
void virge_3d_state(int zfunc, int zwrite) { (void)zfunc, (void)zwrite; }
void virge_3d_texture(const virge_texture *t)
{
    tex_on = t != NULL;
    if (t)
        last_tex = *t;
}
void virge_3d_blend(int mode) { (void)mode; }
void virge_3d_fog(int on, uint32_t rgb888) { (void)on, (void)rgb888; }
uint32_t virge_tex_level_offset(int fmt, int log2size, int level)
{
    uint32_t off = 0;
    int k;
    for (k = 0; k < level && k <= log2size; k++)
        off += (uint32_t)(fmt == VIRGE_TEX_ARGB8888 ? 4 : 2) << (2 * (log2size - k));
    return off;
}
uint32_t virge_tex_bytes(int fmt, int log2size, int levels) { return virge_tex_level_offset(fmt, log2size, levels); }
void virge_tex_load(const virge_texture *t, int level, const void *texels)
{
    const uint32_t n = 2u << (2 * (t->log2size - level)), off = t->offset + virge_tex_level_offset(t->fmt, t->log2size, level);
    CHECK(off + n <= sizeof vram);
    if (off + n <= sizeof vram)
        memcpy(vram + off, texels, n);
}
int virge_sync(uint32_t timeout_us) { (void)timeout_us; return 0; }
static int fill_x0, fill_y0, fill_x1, fill_y1, fills;
void virge_set_target(uint32_t off, int pitch_bytes, int bpp) { (void)off, (void)pitch_bytes, (void)bpp; }
void virge_set_clip(int x0, int y0, int x1, int y1) { fill_x0 = x0, fill_y0 = y0, fill_x1 = x1, fill_y1 = y1; }
void virge_fill(int x, int y, int w, int h, uint32_t value)
{
    (void)value;
    fills++;
    CHECK(x >= 0 && y >= 0 && x + w <= W && y + h <= H && w > 0 && h > 0);
    CHECK(x >= fill_x0 && y >= fill_y0 && x + w <= fill_x1 && y + h <= fill_y1);
}

/* A pixel centre inside, by the top-left rule (top-down rows: an edge whose interior is below it, or to its right
 * when it is vertical, includes its centres) */
static int inside(const double *x, const double *y, double px, double py)
{
    const double area = (x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]);
    int i;
    if (area == 0)
        return 0;
    for (i = 0; i < 3; i++) {
        const int j = (i + 1) % 3, k = (i + 2) % 3;
        double e = ((x[k] - x[j]) * (py - y[j]) - (y[k] - y[j]) * (px - x[j])) / area;
        if (e < 0)
            return 0;
        if (e == 0) {
            double dx = x[k] - x[j], dy = y[k] - y[j];
            if (area < 0)
                dx = -dx, dy = -dy;
            if (!(dy < 0 || (dy == 0 && dx > 0)))
                return 0;
        }
    }
    return 1;
}

static int fin(float f) { return f == f && f - f == 0; }

void virge_tri(const virge_vertex *a, const virge_vertex *b, const virge_vertex *c)
{
    const virge_vertex *v[3];
    double x[3], y[3];
    int i, px, py, ok = 1;
    v[0] = a, v[1] = b, v[2] = c;
    sent++;
    for (i = 0; i < 3; i++) {
        const virge_vertex *p = v[i];
        ok &= fin(p->x) && fin(p->y) && p->x >= 0 && p->x <= tw && p->y >= 0 && p->y <= th;
        ok &= fin(p->z) && p->z >= 0 && p->z <= 65535.0f;
        ok &= p->r >= 0 && p->r <= 255.0f && p->g >= 0 && p->g <= 255.0f && p->b >= 0 && p->b <= 255.0f;
        ok &= p->a >= 0 && p->a <= 255.0f;
        if (tex_on)
            ok &= fin(p->s) && fin(p->t) && fin(p->oow) && p->oow > 0;
        if (clamp_check && cur_x && !(p->s >= -1e-4f * cur_x->ks && p->s <= 1.0001f * cur_x->ks &&
                                      p->t >= -1e-4f * cur_x->kt && p->t <= 1.0001f * cur_x->kt))
            off_texture++;
        x[i] = p->x, y[i] = p->y;
    }
    if (!ok) {
        if (bad++ < 5)
            fprintf(stderr, "  sent (%g,%g z%g) (%g,%g z%g) (%g,%g z%g) in a %dx%d target\n", (double)a->x,
                    (double)a->y, (double)a->z, (double)b->x, (double)b->y, (double)b->z, (double)c->x, (double)c->y,
                    (double)c->z, tw, th);
        return;
    }
    {
        int x0 = (int)floor(fmin(x[0], fmin(x[1], x[2]))), x1 = (int)ceil(fmax(x[0], fmax(x[1], x[2])));
        int y0 = (int)floor(fmin(y[0], fmin(y[1], y[2]))), y1 = (int)ceil(fmax(y[0], fmax(y[1], y[2])));
        for (py = y0 < 0 ? 0 : y0; py < H && py <= y1; py++)
            for (px = x0 < 0 ? 0 : x0; px < W && px <= x1; px++)
                if (inside(x, y, px + 0.5, py + 0.5))
                    cov[py][px]++;
    }
}

/* ---- The cases ------------------------------------------------------------------------------------------------- */
static unsigned rnd_state = 12345;
static double rnd(void) { rnd_state = rnd_state * 1103515245u + 12345u; return (double)(rnd_state >> 8) / 16777216.0; }
static double between(double lo, double hi) { return lo + (hi - lo) * rnd(); }

static void defaults(void)
{
    memset(&dgl_gl, 0, sizeof dgl_gl);
    dgl_ctx.active = 1, dgl_ctx.width = W, dgl_ctx.height = H, dgl_ctx.draw_front = 0;
    dgl_gl.viewport[0] = 0, dgl_gl.viewport[1] = 0, dgl_gl.viewport[2] = W, dgl_gl.viewport[3] = H;
    dgl_gl.depth_near = 0, dgl_gl.depth_far = 1, dgl_gl.depth_func = GL_LESS, dgl_gl.depth_mask = 1;
    dgl_gl.color_mask[0] = dgl_gl.color_mask[1] = dgl_gl.color_mask[2] = dgl_gl.color_mask[3] = 1;
    dgl_gl.shade_model = GL_SMOOTH, dgl_gl.front_face = GL_CCW, dgl_gl.cull_mode = GL_BACK;
    dgl_gl.line_width = 1, dgl_gl.point_size = 1, dgl_gl.blend_src = GL_ONE, dgl_gl.blend_dst = GL_ZERO;
    dgl_gl.fog_mode = GL_LINEAR, dgl_gl.fog_start = 0, dgl_gl.fog_end = 10;
    dgl_gl.dirty = ~0u;
    bound = NULL;
    env.mode = GL_MODULATE;
}

/* A random viewport (off-centre, oversized, or partly off the window) and scissor (on half the time) */
static void random_view(void)
{
    dgl_gl.viewport[0] = (GLint)between(-150, W + 20), dgl_gl.viewport[1] = (GLint)between(-120, H + 20);
    dgl_gl.viewport[2] = (GLint)between(1, 3 * W), dgl_gl.viewport[3] = (GLint)between(1, 3 * H);
    if (rnd() < 0.2)
        dgl_gl.viewport[0] = 0, dgl_gl.viewport[1] = 0, dgl_gl.viewport[2] = W, dgl_gl.viewport[3] = H;
    dgl_gl.scissor_test = rnd() < 0.5;
    dgl_gl.scissor[0] = (GLint)between(-40, W), dgl_gl.scissor[1] = (GLint)between(-40, H);
    dgl_gl.scissor[2] = (GLint)between(0, W + 60), dgl_gl.scissor[3] = (GLint)between(0, H + 60);
    dgl_gl.dirty = ~0u;
}

/* The rectangle the three share, as the test works it out (top-down rows) */
static void ref_rect(int *r)
{
    int v[4];
    r[0] = 0, r[1] = 0, r[2] = W, r[3] = H;
    v[0] = dgl_gl.viewport[0], v[1] = H - (dgl_gl.viewport[1] + dgl_gl.viewport[3]);
    v[2] = dgl_gl.viewport[0] + dgl_gl.viewport[2], v[3] = H - dgl_gl.viewport[1];
    if (v[0] > r[0]) r[0] = v[0];
    if (v[1] > r[1]) r[1] = v[1];
    if (v[2] < r[2]) r[2] = v[2];
    if (v[3] < r[3]) r[3] = v[3];
    if (dgl_gl.scissor_test) {
        int s[4];
        s[0] = dgl_gl.scissor[0], s[1] = H - (dgl_gl.scissor[1] + dgl_gl.scissor[3]);
        s[2] = dgl_gl.scissor[0] + dgl_gl.scissor[2], s[3] = H - dgl_gl.scissor[1];
        if (s[0] > r[0]) r[0] = s[0];
        if (s[1] > r[1]) r[1] = s[1];
        if (s[2] < r[2]) r[2] = s[2];
        if (s[3] < r[3]) r[3] = s[3];
    }
}

/* A vertex's window position as GL defines it (double) */
static void window_of(const dgl_cvtx *c, double *x, double *y)
{
    *x = c->x / c->w * dgl_gl.viewport[2] * 0.5 + dgl_gl.viewport[0] + dgl_gl.viewport[2] * 0.5;
    *y = H - (c->y / c->w * dgl_gl.viewport[3] * 0.5 + dgl_gl.viewport[1] + dgl_gl.viewport[3] * 0.5);
}

static void random_vertex(dgl_cvtx *c, double reach)
{
    memset(c, 0, sizeof *c);
    c->w = (float)between(0.2, 4.0);
    c->x = (float)(between(-reach, reach) * c->w), c->y = (float)(between(-reach, reach) * c->w);
    c->z = (float)(between(-0.9, 0.9) * c->w);
    c->r = (float)rnd(), c->g = (float)rnd(), c->b = (float)rnd(), c->a = (float)rnd();
    c->s = (float)between(-3, 3), c->t = (float)between(-3, 3);
    c->eye_d = (float)between(0, 10);
}

static int covered_ok, covered_twice, covered_missing, covered_outside;
static int ref_at;                      /* compare_cover: GL's alpha test too (its function; 0 none), at ref_at_ref */
static double ref_at_ref;

/* The pixels drawn against polygon v's own (fan from v[0]), cut to the rectangle; centres within a hair of the
 * polygon's own edges either way (the cuts' new vertices are rounded) */
static void compare_cover(const dgl_cvtx *v, int n)
{
    double x[DGL_POLY_MAX], y[DGL_POLY_MAX];
    int r[4], px, py, i;
    ref_rect(r);
    for (i = 0; i < n; i++)
        window_of(&v[i], &x[i], &y[i]);
    for (py = 0; py < H; py++)
        for (px = 0; px < W; px++) {
            const double cx = px + 0.5, cy = py + 0.5;
            int want = 0, near = 0, k;
            if (cov[py][px] > 1) {
                covered_twice++;
                continue;
            }
            for (i = 0; i < n; i++) {
                const int j = i + 1 == n ? 0 : i + 1;
                const double ex = x[j] - x[i], ey = y[j] - y[i], len = sqrt(ex * ex + ey * ey);
                if (len > 0 && fabs(ex * (cy - y[i]) - ey * (cx - x[i])) / len < 1e-2)
                    near = 1;
            }
            if (near)
                continue;
            if (px >= r[0] && px < r[2] && py >= r[1] && py < r[3])
                for (k = 1; k + 1 < n && !want; k++) {
                    double tx[3], ty[3];
                    tx[0] = x[0], ty[0] = y[0], tx[1] = x[k], ty[1] = y[k], tx[2] = x[k + 1], ty[2] = y[k + 1];
                    want = inside(tx, ty, cx, cy);
                }
            if (want && ref_at) {
                /* (the vertices' alpha, linear on the screen: its value at the centre; a hair from the reference either
                 * way) */
                double ax[3], ay[3], area, wgt[3], al = 0;
                int j;
                for (j = 0; j < 3; j++)
                    ax[j] = x[j], ay[j] = y[j];
                area = (ax[1] - ax[0]) * (ay[2] - ay[0]) - (ax[2] - ax[0]) * (ay[1] - ay[0]);
                for (j = 0; j < 3; j++) {
                    const int a1 = (j + 1) % 3, a2 = (j + 2) % 3;
                    wgt[j] = ((ax[a2] - ax[a1]) * (cy - ay[a1]) - (ay[a2] - ay[a1]) * (cx - ax[a1])) / area;
                    al += wgt[j] * v[j].a;
                }
                if (fabs(al - ref_at_ref) < 2e-3)
                    continue;
                want = at_pass((GLenum)ref_at, (float)al, (float)ref_at_ref);
            }
            if (want && !cov[py][px])
                covered_missing++;
            else if (!want && cov[py][px])
                covered_outside++;
            else
                covered_ok++;
        }
}

static void triangles(int textured)
{
    static unsigned char texels[16 * 8 * 4];
    static dgl_texture tex;
    int i, k;
    for (i = 0; i < (int)sizeof texels; i++)
        texels[i] = (unsigned char)(i * 37 + 11);
    memset(&tex, 0, sizeof tex);
    tex.level[0].w = 16, tex.level[0].h = 8, tex.level[0].ifc = DGL_IF_RGBA, tex.level[0].ifmt = GL_RGBA;
    tex.level[0].rgba = texels;
    tex.min_filter = GL_NEAREST_MIPMAP_NEAREST, tex.mag_filter = GL_LINEAR, tex.wrap_s = tex.wrap_t = GL_REPEAT;
    tex.dirty = 1;
    for (k = 0; k < 400; k++) {
        dgl_cvtx v[3];
        defaults();
        random_view();
        if (textured) {
            bound = &tex, all[0] = &tex, nall = 1;
            dgl_gl.texture_2d = 1;
            dgl_gl.fog = k & 1;
        }
        memset(cov, 0, sizeof cov);
        for (i = 0; i < 3; i++)
            random_vertex(&v[i], k % 3 == 0 ? 1.2 : 6.0);
        if (k % 5 == 0)
            dgl_gl.shade_model = GL_FLAT;
        CHECK(tb_begin() || skip_all);
        if (!skip_all)
            tb_triangle(&v[0], &v[1], &v[2], &v[2]);
        if (!textured && !skip_all)
            compare_cover(v, 3);
    }
}

static void polygons(void)
{
    int k, i;
    for (k = 0; k < 200; k++) {
        dgl_cvtx v[8];
        double a0 = between(0, 6.28), cx = between(-3, 3), cy = between(-3, 3), rad = between(0.1, 4);
        const int n = 3 + k % 6;
        defaults();
        random_view();
        memset(cov, 0, sizeof cov);
        for (i = 0; i < n; i++) {          /* (a convex polygon: points on a circle, in order) */
            const double ang = a0 + 6.283185307 * i / n;
            memset(&v[i], 0, sizeof v[i]);
            v[i].w = 1;
            v[i].x = (float)(cx + rad * cos(ang)), v[i].y = (float)(cy + rad * sin(ang)), v[i].z = 0.25f;
            v[i].r = v[i].g = v[i].b = v[i].a = 0.5f;
        }
        CHECK(tb_begin() || skip_all);
        if (!skip_all) {
            tb_polygon(v, n, &v[0]);
            compare_cover(v, n);
        }
    }
}

static void lines_points(void)
{
    int k;
    for (k = 0; k < 300; k++) {
        dgl_cvtx a, b;
        defaults();
        random_view();
        dgl_gl.line_width = (GLfloat)between(1, 12);
        dgl_gl.point_size = (GLfloat)between(1, 64);
        random_vertex(&a, 1.5), random_vertex(&b, 6.0);
        if (tb_begin()) {
            tb_line(&a, &b);
            tb_point(&a);
            tb_point(&b);
        }
    }
}

static void non_finite(void)
{
    const float nan = NAN, inf = INFINITY;
    const float bad_vals[4] = { nan, inf, -inf, 1e38f };
    int k, f;
    for (k = 0; k < 4; k++)
        for (f = 0; f < 4; f++) {
            dgl_cvtx v[4];
            int i;
            defaults();
            for (i = 0; i < 4; i++)
                random_vertex(&v[i], 1.0);
            (&v[1].x)[f] = bad_vals[k];
            if (tb_begin()) {
                tb_triangle(&v[0], &v[1], &v[2], &v[2]);
                tb_polygon(v, 4, &v[0]);
                tb_line(&v[1], &v[0]);
                tb_point(&v[1]);
            }
        }
    {   /* (a vertex at the eye: w 0, inside every plane) */
        dgl_cvtx v[3];
        int i;
        defaults();
        for (i = 0; i < 3; i++)
            random_vertex(&v[i], 1.0);
        memset(&v[0], 0, 4 * sizeof(float));
        if (tb_begin())
            tb_triangle(&v[0], &v[1], &v[2], &v[2]);
    }
}

/* The alpha test on untextured triangles: cut where the vertices' alpha crosses the reference (w 1: the clipper and
 * the screen interpolate alike) */
static void alpha_cut(void)
{
    static const GLenum funcs[4] = { GL_GREATER, GL_GEQUAL, GL_LESS, GL_LEQUAL };
    int k, i;
    for (k = 0; k < 300; k++) {
        dgl_cvtx v[3];
        defaults();
        random_view();
        dgl_gl.alpha_test = 1, dgl_gl.alpha_func = funcs[k & 3], dgl_gl.alpha_ref = (GLfloat)between(0.05, 0.95);
        memset(cov, 0, sizeof cov);
        for (i = 0; i < 3; i++) {
            random_vertex(&v[i], 1.2);
            v[i].x /= v[i].w, v[i].y /= v[i].w, v[i].z /= v[i].w, v[i].w = 1;
        }
        if (!tb_begin())
            continue;
        CHECK(at_cut == (int)dgl_gl.alpha_func);
        tb_triangle(&v[0], &v[1], &v[2], &v[2]);
        ref_at = (int)dgl_gl.alpha_func, ref_at_ref = dgl_gl.alpha_ref;
        compare_cover(v, 3);
        ref_at = 0;
    }
}

/* DGL_VIRGE_LOD=host: a mipmapped texture's triangles a level at a time, pieces cut where GL's level changes */
static void host_levels(void)
{
    static unsigned char lv[8][32 * 32 * 4];
    static dgl_texture tex;
    int k, i, n;
    memset(&tex, 0, sizeof tex);
    for (n = 0; n < 6; n++) {
        const int s = 32 >> n;
        memset(lv[n], 40 * n, sizeof lv[n]);
        tex.level[n].w = tex.level[n].h = s, tex.level[n].ifc = DGL_IF_RGB, tex.level[n].ifmt = GL_RGB;
        tex.level[n].rgba = lv[n];
    }
    tex.max_level = 1000;
    tex.min_filter = GL_LINEAR_MIPMAP_NEAREST, tex.mag_filter = GL_LINEAR, tex.wrap_s = tex.wrap_t = GL_REPEAT;
    tex.dirty = 1;
    lod_host = 1;
    pieces_ = 0;
    for (k = 0; k < 300; k++) {
        dgl_cvtx v[3];
        defaults();
        random_view();
        bound = &tex, all[0] = &tex, nall = 1;
        dgl_gl.texture_2d = 1;
        memset(cov, 0, sizeof cov);
        for (i = 0; i < 3; i++) {
            random_vertex(&v[i], 1.5);
            v[i].s *= 8, v[i].t *= 8;
        }
        if (!tb_begin())
            continue;
        CHECK(host_lod == 1);
        tb_triangle(&v[0], &v[1], &v[2], &v[2]);
        compare_cover(v, 3);
    }
    lod_host = 0;
    printf("virgebe: the host's levels: %lu pieces\n", (unsigned long)pieces_);
    CHECK(pieces_ > 100);
}

/* The copies' texels: the alpha test's keyed one, the lightmap blends', GL_BLEND's; fog's white texel */
static void copies(void)
{
    static unsigned char texels[8 * 8 * 4];
    static dgl_texture tex;
    const uint16_t *p;
    dgl_cvtx v[3];
    int i;
    for (i = 0; i < 64; i++)
        texels[4 * i] = texels[4 * i + 1] = texels[4 * i + 2] = texels[4 * i + 3] = (unsigned char)(i * 4);
    memset(&tex, 0, sizeof tex);
    tex.level[0].w = tex.level[0].h = 8, tex.level[0].ifc = DGL_IF_RGBA, tex.level[0].ifmt = GL_RGBA;
    tex.level[0].rgba = texels;
    tex.min_filter = tex.mag_filter = GL_NEAREST, tex.wrap_s = tex.wrap_t = GL_REPEAT;
    tex.dirty = 1;
    for (i = 0; i < 3; i++)
        random_vertex(&v[i], 0.5);
    /* the alpha test, GL_GREATER 0.5, unblended: a one-bit copy, opaque where the texel passes */
    defaults();
    bound = &tex, all[0] = &tex, nall = 1;
    dgl_gl.texture_2d = 1, env.mode = GL_REPLACE;
    dgl_gl.alpha_test = 1, dgl_gl.alpha_func = GL_GREATER, dgl_gl.alpha_ref = 0.5f;
    CHECK(tb_begin());
    CHECK(cur_c == &cur_x->c[K_KEYED] && cur_c->fmt == VIRGE_TEX_ARGB1555 && last_tex.offset == cur_c->block);
    p = (const uint16_t *)(vram + cur_c->block);
    CHECK((p[10] & 0x8000u) == 0 && (p[40] & 0x8000u) != 0);     /* (alphas 40 and 160 of 255) */
    /* the lightmap blend (ZERO, SRC_COLOR): black, alpha 1 - L, by the texel's alpha */
    defaults();
    bound = &tex, all[0] = &tex, nall = 1;
    dgl_gl.texture_2d = 1, env.mode = GL_REPLACE;
    dgl_gl.blend = 1, dgl_gl.blend_src = GL_ZERO, dgl_gl.blend_dst = GL_SRC_COLOR;
    CHECK(tb_begin());
    CHECK(cur_c == &cur_x->c[K_LUM] && cur_c->fmt == VIRGE_TEX_ARGB4444);
    p = (const uint16_t *)(vram + cur_c->block);
    CHECK((p[0] >> 12) == 15 && (p[63] >> 12) == q4[255 - 252] && (p[63] & 0xFFFu) == 0);
    /* (ZERO, ONE_MINUS_SRC_COLOR): alpha L */
    dgl_gl.blend_dst = GL_ONE_MINUS_SRC_COLOR, dgl_gl.dirty = ~0u;
    CHECK(tb_begin());
    p = (const uint16_t *)(vram + cur_c->block);
    CHECK(cur_c == &cur_x->c[K_LUMINV] && (p[63] >> 12) == q4[252] && (p[0] >> 12) == 0);
    /* GL_BLEND: the colour inverted */
    defaults();
    bound = &tex, all[0] = &tex, nall = 1;
    dgl_gl.texture_2d = 1, env.mode = GL_BLEND;
    CHECK(tb_begin());
    p = (const uint16_t *)(vram + cur_c->block);
    CHECK(cur_c == &cur_x->c[K_INV] && ((p[0] >> 8) & 15u) == 15);
    /* GL_DECAL of a texture with alpha, unblended: two passes (the vertices' colour, then the texel by its alpha) */
    defaults();
    bound = &tex, all[0] = &tex, nall = 1;
    dgl_gl.texture_2d = 1, env.mode = GL_DECAL;
    CHECK(tb_begin() && decal2);
    i = sent;
    tb_triangle(&v[0], &v[1], &v[2], &v[2]);
    CHECK(sent == i + 2 && tex_on && last_tex.env == VIRGE_TEXENV_DECAL);
    dgl_gl.blend = 1, dgl_gl.blend_src = GL_SRC_ALPHA, dgl_gl.blend_dst = GL_ONE_MINUS_SRC_ALPHA, dgl_gl.dirty = ~0u;
    CHECK(tb_begin() && !decal2);       /* (blended: the texel alone) */
    /* (GL_SRC_ALPHA, GL_ONE): the alpha blend, by the texel's */
    dgl_gl.blend_dst = GL_ONE, env.mode = GL_MODULATE, dgl_gl.dirty = ~0u;
    CHECK(tb_begin() && cur_c == &cur_x->c[K_PLAIN] && alpha_as == A_GL);
    /* fog on untextured triangles: the white texel, MODULATE */
    defaults();
    dgl_gl.fog = 1;
    CHECK(tb_begin());
    CHECK(textured && !cur_x && last_tex.offset == white_block && last_tex.env == VIRGE_TEXENV_MODULATE);
    p = (const uint16_t *)(vram + white_block);
    CHECK(p[0] == 0xFFFFu && p[63] == 0xFFFFu);
    tb_triangle(&v[0], &v[1], &v[2], &v[2]);
    /* a context's heap again: every copy gone, the white texel made anew */
    tex_reset(0x30000u, sizeof vram);
    CHECK(tex.be == NULL && white_ok);
}

/* GL_DGL_texture_env_exact as validate draws: MODULATE and GL_BLEND (whose alpha is MODULATE's) exact for an opaque
 * texture alone (the texel's alpha alone where it has some: validate's mod_alpha, blended), DECAL blended likewise
 * (decal2 off), REPLACE always; an opaque texture by its format, or by its copy once made and while it is the one
 * drawn (a texture with alpha in its format not known opaque before, nor once changed) */
static void exact(void)
{
    static const int ifc[4] = { DGL_IF_RGB, DGL_IF_LUMINANCE, DGL_IF_RGBA, DGL_IF_LUMINANCE_ALPHA };
    static const GLenum ifmt[4] = { GL_RGB, GL_LUMINANCE, GL_RGBA, GL_LUMINANCE_ALPHA };
    static unsigned char texels[8 * 8 * 4];
    static dgl_texture tex;
    int i, k, opaque;
    for (opaque = 0; opaque < 2; opaque++)
        for (k = 0; k < 4; k++) {
            const int by_format = k < 2, known = by_format || opaque;
            for (i = 0; i < 64; i++) {
                texels[4 * i] = texels[4 * i + 1] = texels[4 * i + 2] = (unsigned char)(i * 4);
                texels[4 * i + 3] = known ? 255 : (unsigned char)(i * 4);
            }
            memset(&tex, 0, sizeof tex);
            tex.level[0].w = tex.level[0].h = 8, tex.level[0].ifc = ifc[k], tex.level[0].ifmt = (GLint)ifmt[k];
            tex.level[0].rgba = texels;
            tex.min_filter = tex.mag_filter = GL_NEAREST, tex.wrap_s = tex.wrap_t = GL_REPEAT;
            tex.dirty = 1;
            defaults();
            bound = &tex, all[0] = &tex, nall = 1;
            dgl_gl.texture_2d = 1, env.mode = GL_MODULATE;
            dgl_gl.blend = 1, dgl_gl.blend_src = GL_SRC_ALPHA, dgl_gl.blend_dst = GL_ONE_MINUS_SRC_ALPHA;
            CHECK(env_exact(0) == by_format);                   /* (no copy yet) */
            CHECK(tb_begin());
            CHECK(env_exact(0) == known && env_exact(0) == !mod_alpha);
            env.mode = GL_BLEND;
            CHECK(env_exact(0) == known);
            env.mode = GL_REPLACE;
            CHECK(env_exact(0) == 1);
            env.mode = GL_DECAL, dgl_gl.dirty = ~0u;
            CHECK(tb_begin() && !decal2 && env_exact(0) == known);
            dgl_gl.blend = 0, dgl_gl.dirty = ~0u;
            CHECK(tb_begin() && decal2 == !known && env_exact(0) == 1);
            env.mode = GL_MODULATE, tex.dirty = 1;              /* (changed: its copy not the one drawn) */
            CHECK(env_exact(0) == by_format);
        }
    tex_reset(0x30000u, sizeof vram);
}

/* Clamped textures: each triangle cut where s or t leaves the texture, the pieces outside held at its edge texel */
static void clamps(void)
{
    static unsigned char texels[16 * 8 * 4];
    static dgl_texture tex;
    int k, i;
    memset(&tex, 0, sizeof tex);
    tex.level[0].w = 16, tex.level[0].h = 8, tex.level[0].ifc = DGL_IF_RGB, tex.level[0].ifmt = GL_RGB;
    tex.level[0].rgba = texels;
    tex.dirty = 1;
    clamp_check = 1;
    for (k = 0; k < 300; k++) {
        dgl_cvtx v[3];
        defaults();
        random_view();
        tex.min_filter = tex.mag_filter = k & 1 ? GL_LINEAR : GL_NEAREST;
        tex.wrap_s = k & 2 ? GL_CLAMP_TO_EDGE : GL_REPEAT, tex.wrap_t = k & 4 ? GL_CLAMP : GL_CLAMP_TO_EDGE;
        bound = &tex, all[0] = &tex, nall = 1;
        dgl_gl.texture_2d = 1;
        memset(cov, 0, sizeof cov);
        for (i = 0; i < 3; i++) {
            random_vertex(&v[i], 1.5);
            if (!(k & 2))
                v[i].s = (float)rnd();          /* (s repeats here: on the texture to be checked) */
        }
        if (!tb_begin())
            continue;
        CHECK(clamp_t == 1 && clamp_s == !!(k & 2));
        tb_triangle(&v[0], &v[1], &v[2], &v[2]);
        compare_cover(v, 3);
    }
    clamp_check = 0;
    printf("virgebe: clamped: %d vertices off the texture\n", off_texture);
    CHECK(off_texture == 0);
}

static void clears(void)
{
    int k;
    for (k = 0; k < 100; k++) {
        defaults();
        random_view();
        clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    }
}

void unit_run(void)
{
    virge.fb = vram;
    install();
    tex_reset(0x30000u, sizeof vram);
    triangles(0);
    triangles(1);
    polygons();
    lines_points();
    non_finite();
    alpha_cut();
    host_levels();
    copies();
    exact();
    clamps();
    clears();
    printf("virgebe: %d triangles sent, %d outside the target; pixels %d right, %d twice, %d missing, %d outside the "
           "rectangle; %d clears\n", sent, bad, covered_ok, covered_twice, covered_missing, covered_outside, fills);
    CHECK(sent > 1000);
    CHECK(bad == 0);
    CHECK(covered_twice == 0);
    CHECK(covered_missing == 0);
    CHECK(covered_outside == 0);
    CHECK(covered_ok > 100000);
    CHECK(fills > 50);
}
