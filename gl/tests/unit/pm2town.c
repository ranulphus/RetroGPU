/* pm2town.c - GLBENCH's Toy Town (GTOWN.PAK) replayed on the host through the Permedia 2 back end
 * (src/backend/3dlabs/backend.c), its chip's triangles counted by cause rather than drawn. The pack's world as
 * t_town.c draws it on one texture unit: the sky (its dome, then its clouds blended by alpha), then each cell in the
 * view, its batches (the base texture modulated over the tint, hazed beyond the fog's start; the props atlas
 * alpha-tested), then its lightmap page as a second pass (DST_COLOR, ZERO, no depth writes, white fog). Not
 * replayed: what moves (vehicles, people, trees and props' instances, the sails), the sun, glows and shadows.
 *
 *   build/host/pm2town GTOWN.PAK [frames=N] [lum] [pal] [split=0..4]
 *
 * (pal: DGL_PM2_PAL=1, every colour blend's texture paletted.) After the frames: the colour copies made (three
 * channels, paletted, luminance) and each lightmap page's palette error (its own 256 colours against its texels).
 *
 * The chip's triangles are rasterised for coverage and depth (Z16 = z x 65536, the test and write the back end
 * set; the depth cleared each frame): the pixels a frame by the chip's state (textured or not, CI8 or 16-bit,
 * blended, depth-tested), and from them a fill-bound frame time at PM2FILL's rates (50 and 83 MHz, tualatin
 * 2026-12-13); and the lamps' glows as t_town.c draws them after the world (a halo facing the camera and, within 90,
 * its pool on the ground 0.06 above it: GT_T_GLOW, ONE, ONE, depth tested, not written), their pixels covered and
 * passing the depth test. Not replayed still: what moves, the sun, shadows, the vehicles' lamps.
 *
 * The camera at N times along the story's keyed flight (12 s on, street level at its start, the overview at its
 * end), each as its own frame of a 640x480x16 context's heap. Per frame and in all: GL's triangles in, after fog's
 * splits, the class splits' roots, after the class splits, the passes, the slices, the chip's triangles, for each
 * kind of draw (plain, a colour blend's passes, blended by alpha); and the heap's uploads. */
#include "unit.h"
#include "../../src/backend/3dlabs/backend.c"
#include <stdarg.h>

int unit_failures, unit_checks;

/* ---- The back end's surroundings: DOS-GL's front end, the device, the layer (counted, not drawn) ------------ */
dgl_gl_state dgl_gl;
dgl_context dgl_ctx;
dgl_prim_counts dgl_prims;
dgl_sinks dgl_sink;
dgl_tex_counts dgl_texc;
rg_pm2_ctx rg_pm2;
const rg_device rg_pm2_device;
pm2_chip pm2;
int pm2_dead;
int rg_pm2_recover(void) { return -1; }
int rg_pm2_glwin_blocks_lost(void) { return 0; }  /* (pm2_glwin.c's: no GLOS window here) */
void pm2_stop_why(char *buf, unsigned len) { if (buf && len) buf[0] = 0; }
int pm2_3d_lb_patch;

void dgl_logf(const char *fmt, ...)
{
    va_list ap;
    if (!getenv("PM2TOWN_LOG"))
        return;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}
uint32_t rg_pm2_color_off(int front) { (void)front; return 0; }
uint32_t sys_time_us(void) { return 0; }

static dgl_texture *bound;
static dgl_texenv env;
static int at_on;
int dgl_alpha_class(const unsigned char *rgba, long n)
{
    int c = DGL_ALPHA_OPAQUE;
    long i;
    for (i = 0; i < n; i++)
        if (rgba[4 * i + 3] != 255)
            c = rgba[4 * i + 3] == 0 && c == DGL_ALPHA_OPAQUE ? DGL_ALPHA_BINARY : DGL_ALPHA_GRADIENT;
    return c;
}
int dgl_alpha_test_eff(GLenum *func, GLfloat *ref)
{
    *func = GL_GEQUAL, *ref = 0.5f;
    return at_on;
}
int dgl_clip_polygon(const dgl_cvtx *in, int n, dgl_cvtx *out, float gx, float gy);
const unsigned char *dgl_level_rgba(const dgl_level *L, int slot) { (void)slot; return L->rgba; }
void dgl_level_rgba_done(void) { }
int dgl_nf_cvtx(const dgl_cvtx *v, int n, int where) { (void)v, (void)n, (void)where; return 0; }
unsigned dgl_outcode(const dgl_cvtx *v, float gx, float gy) { (void)v, (void)gx, (void)gy; return 0; }
const dgl_palette *dgl_palette_for(const dgl_texture *t) { (void)t; return NULL; }
const unsigned char *dgl_palette_texel(const dgl_palette *p, unsigned i) { return p->rgba + 4 * i; }
int dgl_poly_general(const GLint *ids, int n, GLint provoking) { (void)ids, (void)n, (void)provoking; return 0; }
const dgl_texenv *dgl_tex_env(int unit) { (void)unit; return &env; }
static dgl_texture *texs;
static int ntexs;
int dgl_texture_count(void) { return ntexs; }
dgl_texture *dgl_texture_nth(int i) { return i >= 0 && i < ntexs ? &texs[i] : NULL; }
dgl_texture *dgl_unit_texture(int unit) { (void)unit; return bound; }

/* The clipper: a polygon against w's planes (the guard band's), as DOS-GL's clip.c does it in clip space */
static int clip_plane(const dgl_cvtx *in, int n, dgl_cvtx *out, int axis, float sgn, float g)
{
    int i, m = 0;
    for (i = 0; i < n; i++) {
        const dgl_cvtx *a = &in[i], *b = &in[(i + 1) % n];
        const float *pa = &a->x, *pb = &b->x;
        float da = axis < 0 ? a->w : g * a->w + sgn * pa[axis], db = axis < 0 ? b->w : g * b->w + sgn * pb[axis];
        if (axis == 2)
            da = a->w + sgn * a->z, db = b->w + sgn * b->z;
        if (da >= 0)
            out[m++] = *a;
        if ((da >= 0) != (db >= 0)) {
            const float t = da / (da - db);
            dgl_cvtx *o = &out[m++];
            float *po = &o->x;
            const float *qa = &a->x, *qb = &b->x;
            int k;
            for (k = 0; k < (int)(sizeof(dgl_cvtx) / sizeof(float)); k++)
                po[k] = qa[k] + (qb[k] - qa[k]) * t;
        }
    }
    return m;
}
int dgl_clip_polygon(const dgl_cvtx *in, int n, dgl_cvtx *out, float gx, float gy)
{
    dgl_cvtx a[16], b[16];
    int m = n;
    memcpy(a, in, sizeof *in * (size_t)n);
    m = clip_plane(a, m, b, 2, 1, 0);           /* z >= -w */
    m = clip_plane(b, m, a, 2, -1, 0);          /* z <= w */
    m = clip_plane(a, m, b, 0, 1, gx);
    m = clip_plane(b, m, a, 0, -1, gx);
    m = clip_plane(a, m, b, 1, 1, gy);
    m = clip_plane(b, m, out, 1, -1, gy);
    return m;
}

/* The layer: what's sent, counted */
int pm2_tex_bits(int fmt) { return fmt == PM2_TF_8888 ? 32 : fmt == PM2_TF_CI8 ? 8 : 16; }
uint32_t pm2_tex_bytes(const pm2_texture *t)
{
    const uint32_t w = 1u << t->lw, h = 1u << t->lh;
    return (w < 32 ? 32 : w) * h * (uint32_t)pm2_tex_bits(t->fmt) / 8u;      /* (rows of 32 texels at least) */
}
int pm2_tex_load(const pm2_texture *t, const void *texels) { (void)t, (void)texels; return 0; }
int pm2_tex_load_ex(const pm2_texture *t, const void *texels, int sync) { (void)t, (void)texels, (void)sync; return 0; }
int pm2_3d_begin(void) { return 0; }
static int st_blend, st_test, st_func, st_write, st_tex, st_ci8, replay_cat;
static uint16_t zbuf[480][640];
/* pixels a frame by the chip's state: [textured: 0 no, 1 16-bit, 2 CI8][blended][depth-tested]; and by replay_cat
   (0 sky, 1 base, 2 lightmap, 3 halo, 4 pool): covered, passing the depth test */
static double px_state[3][2][2], px_cat[5][2];
static double px_walked;                        /* the triangles' whole areas: what the chip's rasteriser walks */
void pm2_3d_blend(int on, uint32_t op) { (void)op, st_blend = on != 0; }
void pm2_3d_chroma(int mode, uint32_t lo, uint32_t hi, int reject) { (void)mode, (void)lo, (void)hi, (void)reject; }
void pm2_3d_clear_rect(int x0, int y0, int x1, int y1, int colour, uint32_t pixel, uint32_t colour_mask, int depth,
                       uint32_t z, uint32_t z_mask)
{
    (void)x0, (void)y0, (void)x1, (void)y1, (void)colour, (void)pixel, (void)colour_mask, (void)depth, (void)z;
    (void)z_mask;
}
void pm2_3d_clip(int x0, int y0, int x1, int y1) { (void)x0, (void)y0, (void)x1, (void)y1; }
void pm2_3d_depth(int test, int func, int write) { st_test = test, st_func = func, st_write = write; }
void pm2_3d_dither(int on) { (void)on; }
void pm2_3d_fog(int on, uint32_t rgb) { (void)on, (void)rgb; }
void pm2_3d_lut(int first, const uint32_t *argb, int n) { (void)first, (void)argb, (void)n; }
void pm2_3d_stencil(int test, int func, int ref, int sfail, int dpfail, int dppass)
{
    (void)test, (void)func, (void)ref, (void)sfail, (void)dpfail, (void)dppass;
}
void pm2_3d_stencil_masks(int compare, int write) { (void)compare, (void)write; }
int pm2_3d_sync(void) { return 0; }
int dgl_sync(void) { return 0; }
void dgl_yield_maybe(int engine) { (void)engine; }
int dgl_reap_wait(void) { return 0; }                           /* (no async swaps here: a Sync, counted) */
float dgl_texq_fold(dgl_cvtx *c) { (void)c; return 1.0f; }
int pm2_3d_target(uint32_t off, int pitch_px, int bpp, int w, int h)
{
    (void)off, (void)pitch_px, (void)bpp, (void)w, (void)h;
    return 0;
}
static unsigned long tex_sends;
void pm2_3d_texture(const pm2_texture *t) { tex_sends++, st_tex = t != NULL, st_ci8 = t && t->fmt == PM2_TF_CI8; }
void pm2_3d_write_mask(uint32_t raw) { (void)raw; }
int pm2_3d_zbuf(uint32_t off, int pitch_px, int stencil) { (void)off, (void)pitch_px, (void)stencil; return 0; }
static int zpass(uint32_t z, uint32_t d)
{
    switch (st_func) {
    case PM2_Z_NEVER: return 0;
    case PM2_Z_LESS: return z < d;
    case PM2_Z_EQUAL: return z == d;
    case PM2_Z_LEQUAL: return z <= d;
    case PM2_Z_GREATER: return z > d;
    case PM2_Z_NOTEQUAL: return z != d;
    case PM2_Z_GEQUAL: return z >= d;
    default: return 1;
    }
}

/* (coverage at pixel centres, the top-left rule loosely; z linear in screen space as the chip's) */
int pm2_tri(const pm2_vertex *a, const pm2_vertex *b, const pm2_vertex *c)
{
    const float area = (b->x - a->x) * (c->y - a->y) - (c->x - a->x) * (b->y - a->y);
    int x0, x1, y0, y1, x, y, cov = 0, pass = 0;
    if (area == 0)
        return 0;
    px_walked += fabsf(area) * 0.5;
    x0 = (int)floorf(fminf(a->x, fminf(b->x, c->x))), x1 = (int)ceilf(fmaxf(a->x, fmaxf(b->x, c->x)));
    y0 = (int)floorf(fminf(a->y, fminf(b->y, c->y))), y1 = (int)ceilf(fmaxf(a->y, fmaxf(b->y, c->y)));
    x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0, x1 = x1 > 640 ? 640 : x1, y1 = y1 > 480 ? 480 : y1;
    for (y = y0; y < y1; y++)
        for (x = x0; x < x1; x++) {
            const float px = (float)x + 0.5f, py = (float)y + 0.5f;
            const float w0 = ((b->x - px) * (c->y - py) - (c->x - px) * (b->y - py)) / area;
            const float w1 = ((c->x - px) * (a->y - py) - (a->x - px) * (c->y - py)) / area;
            const float w2 = 1.0f - w0 - w1;
            float zf;
            uint32_t z;
            if (w0 < 0 || w1 < 0 || w2 < 0)
                continue;
            cov++;
            zf = w0 * a->z + w1 * b->z + w2 * c->z;
            z = zf <= 0 ? 0u : zf >= 65535.0f / 65536.0f ? 65535u : (uint32_t)(zf * 65536.0f);
            if (st_test && !zpass(z, zbuf[y][x]))
                continue;
            pass++;
            if (st_test && st_write)
                zbuf[y][x] = (uint16_t)z;
        }
    px_state[st_tex ? 1 + st_ci8 : 0][st_blend][st_test] += cov;
    px_cat[replay_cat][0] += cov, px_cat[replay_cat][1] += pass;
    return 0;
}

/* ---- The pack (glbench/gtown.h's layout) --------------------------------------------------------------------- */
typedef struct { float pos[3], nrm[3]; uint8_t rgba[4]; float uv0[2], uv1[2]; } gt_vtx;
typedef struct { uint16_t w, h; uint8_t bpp, flags; uint16_t pad; uint32_t offset; } gt_image;
typedef struct { float min[3], max[3]; int16_t page; uint16_t nbatch; uint32_t first_batch; } gt_cell;
typedef struct { uint8_t material, lod; uint16_t pad; uint32_t first_vertex, nverts, first_index, nindices; } gt_batch;
enum { GT_M_GRASS, GT_M_ROAD, GT_M_PAVE, GT_M_COBBLE, GT_M_HOUSE, GT_M_CIVIC, GT_M_ROOF, GT_M_ROSE, GT_M_FIELD,
       GT_M_PROPS, GT_M_FAR, GT_M_SKY, GT_M_CLOUDS };
enum { GT_T_GRASS, GT_T_ROAD, GT_T_PAVE, GT_T_COBBLE, GT_T_HOUSE, GT_T_CIVIC, GT_T_ROOF, GT_T_PROPS, GT_T_GLOW,
       GT_T_BLOB, GT_T_CLOUD, GT_T_ROSE, GT_T_FIELD, GT_T_VEHICLE };
enum { GT_LOD_ALL, GT_LOD_NEAR, GT_LOD_FAR };

static uint8_t *pak;
static const gt_cell *cells;
static const gt_batch *bats;
static const gt_vtx *verts;
static const uint16_t *idx;
static uint32_t ncells, nimages, first_page, sky_cell, nsky;

static const uint8_t *section(const char *four, uint32_t *size)
{
    const uint32_t n = *(uint32_t *)(pak + 8), tab = *(uint32_t *)(pak + 12);
    uint32_t i;
    for (i = 0; i < n; i++) {
        const uint32_t *e = (const uint32_t *)(pak + tab + 16 * i);
        if (!memcmp(&e[0], four, 4)) {
            if (size)
                *size = e[2];
            return pak + e[1];
        }
    }
    fprintf(stderr, "pm2town: no section %.4s\n", four);
    exit(1);
}

/* GLBENCH's r_tex_make: RGBA levels (each a 2x2 box of the last), a cut-out's alpha kept 0 or 1 */
static void make_texture(dgl_texture *t, const gt_image *im, const uint8_t *base)
{
    int w = im->w, h = im->h, l = 0;
    const uint8_t *src = base + im->offset;
    uint8_t *cur = (uint8_t *)malloc((size_t)w * h * 4);
    long k;
    for (k = 0; k < (long)w * h; k++)
        cur[4 * k] = src[k * im->bpp], cur[4 * k + 1] = src[k * im->bpp + 1], cur[4 * k + 2] = src[k * im->bpp + 2],
        cur[4 * k + 3] = im->bpp == 4 ? src[k * im->bpp + 3] : 255;
    memset(t, 0, sizeof *t);
    for (;;) {
        dgl_level *L = &t->level[l];
        L->w = w, L->h = h, L->ifc = DGL_IF_RGBA, L->ifmt = GL_RGBA, L->rgba = cur;
        if (!(im->flags & 1) || (w == 1 && h == 1))
            break;
        {
            const int nw = w > 1 ? w / 2 : 1, nh = h > 1 ? h / 2 : 1;
            uint8_t *n = (uint8_t *)malloc((size_t)nw * nh * 4);
            int x, y, c;
            for (y = 0; y < nh; y++)
                for (x = 0; x < nw; x++)
                    for (c = 0; c < 4; c++) {
                        const int x0 = 2 * x < w ? 2 * x : w - 1, x1 = 2 * x + 1 < w ? 2 * x + 1 : x0;
                        const int y0 = 2 * y < h ? 2 * y : h - 1, y1 = 2 * y + 1 < h ? 2 * y + 1 : y0;
                        int v = (cur[4 * (y0 * w + x0) + c] + cur[4 * (y0 * w + x1) + c] + cur[4 * (y1 * w + x0) + c]
                                 + cur[4 * (y1 * w + x1) + c] + 2) / 4;
                        if (c == 3 && (im->flags & 2))
                            v = v >= 128 ? 255 : 0;
                        n[4 * (y * nw + x) + c] = (uint8_t)v;
                    }
            cur = n, w = nw, h = nh, l++;
        }
    }
    t->max_level = l;
    t->mag_filter = GL_LINEAR;
    t->min_filter = (im->flags & 1) ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR;
    t->wrap_s = t->wrap_t = (im->flags & 4) ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    t->dirty = 1;
}

/* ---- The camera (t_town.c's keyed flight) and the view ------------------------------------------------------- */
static const float keys[13][6] = {
    { 24.2f, 3.0f, -13.0f, 24.25f, 1.1f, 0.0f }, { 21.5f, 3.8f, -2.0f, 6.0f, 2.0f, 6.0f },
    { 15.5f, 4.8f, 10.5f, 0.0f, 2.2f, 0.0f }, { 6.5f, 5.4f, 16.0f, 0.0f, 3.0f, -6.0f },
    { -2.0f, 6.0f, 16.0f, 0.0f, 7.0f, -25.0f }, { -8.5f, 7.0f, 11.0f, 0.0f, 11.0f, -36.0f },
    { -12.0f, 9.5f, 2.0f, 0.0f, 15.0f, -40.0f }, { -17.0f, 15.0f, -6.0f, -1.0f, 14.0f, -40.0f },
    { -28.0f, 26.0f, 0.0f, 0.0f, 9.0f, -30.0f }, { -50.0f, 44.0f, 22.0f, 2.0f, 4.0f, -20.0f },
    { -78.0f, 64.0f, 52.0f, 12.0f, 0.0f, -18.0f }, { -102.0f, 84.0f, 82.0f, 24.0f, 0.0f, -32.0f },
    { -114.0f, 94.0f, 96.0f, 30.0f, 0.0f, -44.0f },
};

static void catmull(float *r, const float *p0, const float *p1, const float *p2, const float *p3, float t)
{
    const float t2 = t * t, t3 = t2 * t;
    int k;
    for (k = 0; k < 3; k++)
        r[k] = 0.5f * (2 * p1[k] + (-p0[k] + p2[k]) * t + (2 * p0[k] - 5 * p1[k] + 4 * p2[k] - p3[k]) * t2 +
                       (-p0[k] + 3 * p1[k] - 3 * p2[k] + p3[k]) * t3);
}

static void camera(float t, float *eye, float *at, float *fovy)
{
    float u = (t - 12.0f) / 2.0f;
    int i = (int)floorf(u), j;
    const float *p[4];
    if (u < 0)
        u = 0, i = 0;
    if (i > 11)
        i = 11, u = 12;
    for (j = 0; j < 4; j++) {
        const int q = i - 1 + j;
        p[j] = keys[q < 0 ? 0 : q > 12 ? 12 : q];
    }
    catmull(eye, p[0], p[1], p[2], p[3], u - (float)i);
    catmull(at, p[0] + 3, p[1] + 3, p[2] + 3, p[3] + 3, u - (float)i);
    *fovy = t < 26.0f ? 56.0f : t > 35.0f ? 46.0f : 56.0f - 10.0f * (t - 26.0f) / 9.0f;
}

static float view[16], proj[16];                /* column-major, as GL's */

static void look(const float *e, const float *a)
{
    float f[3] = { a[0] - e[0], a[1] - e[1], a[2] - e[2] }, s[3], u[3], l;
    l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]), f[0] /= l, f[1] /= l, f[2] /= l;
    s[0] = f[1] * 0 - f[2] * 1, s[1] = f[2] * 0 - f[0] * 0, s[2] = f[0] * 1 - f[1] * 0;
    l = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]), s[0] /= l, s[1] /= l, s[2] /= l;
    u[0] = s[1] * f[2] - s[2] * f[1], u[1] = s[2] * f[0] - s[0] * f[2], u[2] = s[0] * f[1] - s[1] * f[0];
    memset(view, 0, sizeof view);
    view[0] = s[0], view[4] = s[1], view[8] = s[2];
    view[1] = u[0], view[5] = u[1], view[9] = u[2];
    view[2] = -f[0], view[6] = -f[1], view[10] = -f[2];
    view[12] = -(s[0] * e[0] + s[1] * e[1] + s[2] * e[2]);
    view[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]);
    view[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2];
    view[15] = 1;
}

static void persp(float fovy, float aspect, float n, float f)
{
    const float c = 1.0f / tanf(fovy * 3.14159265f / 360.0f);
    memset(proj, 0, sizeof proj);
    proj[0] = c / aspect, proj[5] = c, proj[10] = (f + n) / (n - f), proj[11] = -1, proj[14] = 2 * f * n / (n - f);
}

static void xform(const float *m, const float *p, float *o)
{
    int r;
    for (r = 0; r < 4; r++)
        o[r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r] * p[3];
}

static int box_visible(const float *lo, const float *hi, const float *eye_off)
{
    /* (the eight corners against the six clip planes: outside when every corner is outside one) */
    int plane, k;
    for (plane = 0; plane < 6; plane++) {
        int out = 1;
        for (k = 0; k < 8 && out; k++) {
            float p[4] = { (k & 1 ? hi[0] : lo[0]) + eye_off[0], (k & 2 ? hi[1] : lo[1]) + eye_off[1],
                           (k & 4 ? hi[2] : lo[2]) + eye_off[2], 1 }, v[4], c[4];
            xform(view, p, v), xform(proj, v, c);
            out = plane == 0 ? c[0] < -c[3] : plane == 1 ? c[0] > c[3] : plane == 2 ? c[1] < -c[3]
                : plane == 3 ? c[1] > c[3] : plane == 4 ? c[2] < -c[3] : c[2] > c[3];
        }
        if (out)
            return 0;
    }
    return 1;
}

static float box_dist(const float *e, const float *lo, const float *hi, int farthest)
{
    float d = 0;
    int k;
    for (k = 0; k < 3; k++) {
        float v = farthest ? fmaxf(fabsf(e[k] - lo[k]), fabsf(e[k] - hi[k]))
                           : (e[k] < lo[k] ? lo[k] - e[k] : e[k] > hi[k] ? e[k] - hi[k] : 0);
        d += v * v;
    }
    return sqrtf(d);
}

/* A batch's triangles through the back end: uv 0 or 1, colours or white, the eye's offset (the sky's) */
static unsigned long gl_tris;
static void draw_batch(const gt_batch *b, int uv, int colours, const float *eye_off)
{
    uint32_t i;
    if (!tb_begin())
        return;
    for (i = 0; i + 2 < b->nindices; i += 3) {
        dgl_cvtx c[3];
        int k;
        for (k = 0; k < 3; k++) {
            const gt_vtx *v = &verts[b->first_vertex + idx[b->first_index + i + (uint32_t)k]];
            float p[4] = { v->pos[0] + eye_off[0], v->pos[1] + eye_off[1], v->pos[2] + eye_off[2], 1 }, e[4], cl[4];
            xform(view, p, e), xform(proj, e, cl);
            memset(&c[k], 0, sizeof c[k]);
            c[k].x = cl[0], c[k].y = cl[1], c[k].z = cl[2], c[k].w = cl[3];
            c[k].r = colours ? v->rgba[0] / 255.0f : 1, c[k].g = colours ? v->rgba[1] / 255.0f : 1;
            c[k].b = colours ? v->rgba[2] / 255.0f : 1, c[k].a = colours ? v->rgba[3] / 255.0f : 1;
            c[k].s = uv ? v->uv1[0] : v->uv0[0], c[k].t = uv ? v->uv1[1] : v->uv0[1];
            c[k].eye_d = -e[2];
        }
        tb_triangle(&c[0], &c[1], &c[2], &c[2]);
        gl_tris++;
    }
    tb_end();
}

static void state(dgl_texture *t, GLenum src, GLenum dst, int depth_write, int cull, int fog_on, float fog_start,
                  float fog_end, const float *fog_rgb)
{
    bound = t;
    dgl_gl.texture_2d = t != NULL;
    dgl_gl.blend = !(src == GL_ONE && dst == GL_ZERO);
    dgl_gl.blend_src = src, dgl_gl.blend_dst = dst;
    dgl_gl.depth_test = 1, dgl_gl.depth_func = GL_LEQUAL, dgl_gl.depth_mask = (GLboolean)depth_write;
    dgl_gl.cull_face = cull, dgl_gl.cull_mode = GL_BACK, dgl_gl.front_face = GL_CCW;
    dgl_gl.fog = fog_on, dgl_gl.fog_mode = GL_LINEAR, dgl_gl.fog_start = fog_start, dgl_gl.fog_end = fog_end;
    dgl_gl.fog_color[0] = fog_rgb[0], dgl_gl.fog_color[1] = fog_rgb[1], dgl_gl.fog_color[2] = fog_rgb[2];
    env.mode = GL_MODULATE;
    dgl_gl.dirty = ~0u;
}

static int base_tex(int mat)
{
    switch (mat) {
    case GT_M_GRASS: return GT_T_GRASS;
    case GT_M_ROAD: return GT_T_ROAD;
    case GT_M_PAVE: return GT_T_PAVE;
    case GT_M_COBBLE: return GT_T_COBBLE;
    case GT_M_HOUSE: return GT_T_HOUSE;
    case GT_M_CIVIC: return GT_T_CIVIC;
    case GT_M_ROOF: return GT_T_ROOF;
    case GT_M_ROSE: return GT_T_ROSE;
    case GT_M_FIELD: case GT_M_FAR: return GT_T_FIELD;
    case GT_M_CLOUDS: return GT_T_CLOUD;
    default: return GT_T_PROPS;
    }
}

typedef struct { float pos[3]; uint8_t rgba[4]; float ground; } gt_lamp;
static const gt_lamp *lamps;
static uint32_t nlamps;

/* t_town.c's sprite: a quad round c along rx (w) and ry (h), uv 0..1, its colour */
static void sprite(const float *ctr, const float *rx, const float *ry, float w, float h, const uint8_t *rgb)
{
    static const int tri[2][3] = { { 0, 1, 2 }, { 0, 2, 3 } };
    dgl_cvtx q[4];
    int k, j;
    for (k = 0; k < 4; k++) {
        const float sx = (k == 1 || k == 2) ? 1.0f : -1.0f, sy = k >= 2 ? 1.0f : -1.0f;
        float p[4], e[4], cl[4];
        for (j = 0; j < 3; j++)
            p[j] = ctr[j] + rx[j] * sx * w + ry[j] * sy * h;
        p[3] = 1;
        xform(view, p, e), xform(proj, e, cl);
        memset(&q[k], 0, sizeof q[k]);
        q[k].x = cl[0], q[k].y = cl[1], q[k].z = cl[2], q[k].w = cl[3];
        q[k].r = rgb[0] / 255.0f, q[k].g = rgb[1] / 255.0f, q[k].b = rgb[2] / 255.0f, q[k].a = 1;
        q[k].s = sx > 0 ? 1.0f : 0.0f, q[k].t = sy > 0 ? 0.0f : 1.0f, q[k].eye_d = -e[2];
    }
    if (!tb_begin())
        return;
    for (k = 0; k < 2; k++)
        tb_triangle(&q[tri[k][0]], &q[tri[k][1]], &q[tri[k][2]], &q[tri[k][2]]);
    tb_end();
}

/* the street lamps' glows as t_town.c draws them: a halo (1.7) facing the camera, and its pool (5.5) on the ground
   within 90; ONE, ONE of GT_T_GLOW, depth tested, not written, culled as the rest */
static void glows(const float *eye, float fog_start, float fog_end)
{
    static const float zero[3] = { 0, 0, 0 }, gx[3] = { 1, 0, 0 }, gz[3] = { 0, 0, 1 };
    const float rx[3] = { view[0], view[4], view[8] }, ry[3] = { view[1], view[5], view[9] };
    uint32_t k;
    for (k = 0; k < nlamps; k++) {
        const gt_lamp *lp = &lamps[k];
        const float dx = lp->pos[0] - eye[0], dy = lp->pos[1] - eye[1], dz = lp->pos[2] - eye[2];
        const float d = sqrtf(dx * dx + dy * dy + dz * dz);
        float fade = 1.0f - (d - fog_start) / (fog_end - fog_start), g[3];
        uint8_t c[3];
        fade = (fade > 1 ? 1 : fade < 0 ? 0 : fade) * 0.9f;
        c[0] = (uint8_t)(lp->rgba[0] * fade), c[1] = (uint8_t)(lp->rgba[1] * fade), c[2] = (uint8_t)(lp->rgba[2] * fade);
        state(&texs[GT_T_GLOW], GL_ONE, GL_ONE, 0, 1, 0, 0, 1, zero);
        replay_cat = 3;
        sprite(lp->pos, rx, ry, 1.7f, 1.7f, c);
        if (d < 90.0f) {
            const float k2 = fade * (d < 60.0f ? 1.0f : (90.0f - d) / 30.0f);
            g[0] = lp->pos[0], g[1] = lp->ground + 0.06f, g[2] = lp->pos[2];
            c[0] = (uint8_t)(185 * k2), c[1] = (uint8_t)(132 * k2), c[2] = (uint8_t)(66 * k2);
            replay_cat = 4;
            sprite(g, gz, gx, 5.5f, 5.5f, c);
        }
    }
    replay_cat = 0;
}

static void town_frame(float t)
{
    static const float zero[3] = { 0, 0, 0 }, white[3] = { 1, 1, 1 }, haze[3] = { 0.8f, 0.7f, 0.6f };
    float eye[3], at[3], fovy, fog_start, fog_end;
    uint32_t c;
    int k, pass;
    camera(t, eye, at, &fovy);
    fog_start = 150.0f + 0.6f * eye[1], fog_end = 470.0f + 1.6f * eye[1];
    look(eye, at);
    persp(fovy, 640.0f / 480.0f, 1.0f, 900.0f);
    rg_pm2.front_is_a ^= 1;                     /* (the swap: a new frame for the heap) */
    memset(zbuf, 0xFF, sizeof zbuf);            /* (the depth cleared to its far end) */
    replay_cat = 0;
    /* the sky round the eye: its dome (colours), then its clouds (blended by alpha), no depth, no cull, no fog */
    for (pass = 0; pass < 2; pass++)
        for (c = sky_cell; c < sky_cell + nsky; c++) {
            const gt_cell *cell = &cells[c];
            if (!box_visible(cell->min, cell->max, eye))
                continue;
            for (k = 0; k < cell->nbatch; k++) {
                const gt_batch *b = &bats[cell->first_batch + (uint32_t)k];
                if (b->material == GT_M_SKY && pass == 0) {
                    state(NULL, GL_ONE, GL_ZERO, 0, 0, 0, 0, 1, zero);
                    dgl_gl.depth_test = 0;
                    draw_batch(b, 0, 1, eye);
                } else if (b->material == GT_M_CLOUDS && pass == 1) {
                    state(&texs[GT_T_CLOUD], GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, 0, 0, 0, 0, 1, zero);
                    dgl_gl.depth_test = 0;
                    draw_batch(b, 0, 1, eye);
                }
            }
        }
    /* the cells: the base, then the lightmap (DST_COLOR, ZERO, white fog) */
    for (c = 0; c < ncells; c++) {
        const gt_cell *cell = &cells[c];
        int near_, fogged;
        if ((c >= sky_cell && c < sky_cell + nsky) || !cell->nbatch || !box_visible(cell->min, cell->max, zero))
            continue;
        near_ = box_dist(eye, cell->min, cell->max, 0) < 42.0f;
        fogged = box_dist(eye, cell->min, cell->max, 1) > fog_start;
        for (pass = 0; pass < 2; pass++)
            for (k = 0; k < cell->nbatch; k++) {
                const gt_batch *b = &bats[cell->first_batch + (uint32_t)k];
                const int lit = b->material <= GT_M_FIELD && cell->page >= 0;
                if ((b->lod == GT_LOD_NEAR && !near_) || (b->lod == GT_LOD_FAR && near_))
                    continue;
                if (pass == 1 && !lit)
                    continue;
                at_on = b->material == GT_M_PROPS;
                replay_cat = pass == 1 ? 2 : 1;
                if (pass == 1) {
                    state(&texs[first_page + (uint32_t)cell->page], GL_DST_COLOR, GL_ZERO, 0, 1, fogged, fog_start,
                          fog_end, white);
                    draw_batch(b, 1, 0, zero);
                } else {
                    state(&texs[base_tex(b->material)], GL_ONE, GL_ZERO, 1, 1, fogged, fog_start, fog_end, haze);
                    draw_batch(b, 0, 1, zero);
                }
                at_on = 0;
            }
    }
    glows(eye, fog_start, fog_end);
}

static void say_cuts(const char *what, const pm2_cuts *c, double frames)
{
    static const char *const kind[3] = { "plain", "colour", "alpha" };
    int g;
    for (g = 0; g < 3; g++)
        if (c[g].chip)
            printf("%s %-6s tris %7.0f  after fog %7.0f (x%.2f)  roots %7.0f  after levels %7.0f (x%.2f)  passes %7.0f "
                   "(x%.2f)  slices %7.0f (x%.2f)  chip %7.0f (x%.2f)\n", what, kind[g], c[g].tris_in / frames,
                   c[g].fog_tris / frames, c[g].tris_in ? (double)c[g].fog_tris / c[g].tris_in : 0,
                   c[g].roots / frames, c[g].cls / frames, c[g].roots ? (double)c[g].cls / c[g].roots : 0,
                   c[g].passes / frames, c[g].cls ? (double)c[g].passes / c[g].cls : 0, c[g].slices / frames,
                   c[g].passes ? (double)c[g].slices / c[g].passes : 0, c[g].chip / frames,
                   c[g].slices ? (double)c[g].chip / c[g].slices : 0);
}

int main(int argc, char **argv)
{
    FILE *f;
    long n;
    int frames = 24, i, a;
    uint32_t sz;
    const uint8_t *im, *head;
    if (argc < 2) {
        fprintf(stderr, "usage: pm2town GTOWN.PAK [frames=N] [lum] [split=0..4]\n");
        return 2;
    }
    if (!(f = fopen(argv[1], "rb")))
        return perror(argv[1]), 1;
    fseek(f, 0, SEEK_END), n = ftell(f), fseek(f, 0, SEEK_SET);
    pak = (uint8_t *)malloc((size_t)n);
    if (fread(pak, 1, (size_t)n, f) != (size_t)n)
        return 1;
    fclose(f);
    for (a = 2; a < argc; a++) {
        if (!strncmp(argv[a], "frames=", 7))
            frames = atoi(argv[a] + 7);
        else if (!strcmp(argv[a], "lum"))
            setenv("DGL_PM2_MODULATE", "lum", 1);
        else if (!strcmp(argv[a], "pal"))
            setenv("DGL_PM2_PAL", "1", 1);
        else if (!strncmp(argv[a], "split=", 6))
            setenv("DGL_PM2_SPLIT", argv[a] + 6, 1);
    }
    head = section("GTHD", NULL);
    ncells = ((const uint32_t *)head)[1], nimages = ((const uint32_t *)head)[5], first_page = ((const uint32_t *)head)[6];
    sky_cell = ((const uint32_t *)head)[14], nsky = ((const uint32_t *)head)[15];
    cells = (const gt_cell *)section("GTCE", NULL);
    bats = (const gt_batch *)section("GTBA", NULL);
    verts = (const gt_vtx *)section("GTVX", NULL);
    idx = (const uint16_t *)section("GTIX", NULL);
    im = section("GTIM", &sz);
    lamps = (const gt_lamp *)section("GTLA", &sz);
    nlamps = lamps ? sz / (uint32_t)sizeof(gt_lamp) : 0;
    texs = (dgl_texture *)calloc(nimages, sizeof *texs);
    for (i = 0; i < (int)nimages; i++)
        make_texture(&texs[i], (const gt_image *)im + i, im);
    ntexs = (int)nimages;

    rg_pm2.active = 1, rg_pm2.width = 640, rg_pm2.height = 480, rg_pm2.pitch_px = 640, rg_pm2.bpp = 16;
    rg_pm2.depth_bits = 16, rg_pm2.double_buffer = 1;
    dgl_ctx.active = 1, dgl_ctx.width = 640, dgl_ctx.height = 480;
    dgl_gl.viewport[2] = 640, dgl_gl.viewport[3] = 480, dgl_gl.depth_far = 1;
    dgl_gl.color_mask[0] = dgl_gl.color_mask[1] = dgl_gl.color_mask[2] = dgl_gl.color_mask[3] = 1;
    dgl_gl.shade_model = GL_SMOOTH;
    install();
    tex_reset(1843200u, 4194304u);              /* (the device's heap at 640x480x16, double, Z16: RGDEV's) */

    printf("pm2town: %u cells, %u images (pages from %u), sky %u+%u; %d frames on the keyed flight\n", ncells,
           nimages, first_page, sky_cell, nsky, frames);
    {
        pm2_cuts all0[3];
        uint32_t up0 = uploads_;
        memcpy(all0, pm2_cut, sizeof all0);
        for (i = 0; i < frames; i++) {
            pm2_cuts before[3];
            const unsigned long t0 = gl_tris;
            const float t = 12.0f + 24.0f * (float)i / (float)(frames > 1 ? frames - 1 : 1);
            char what[32];
            memcpy(before, pm2_cut, sizeof before);
            town_frame(t);
            {
                pm2_cuts d[3];
                int g;
                for (g = 0; g < 3; g++) {
                    d[g].tris_in = pm2_cut[g].tris_in - before[g].tris_in;
                    d[g].fog_tris = pm2_cut[g].fog_tris - before[g].fog_tris;
                    d[g].roots = pm2_cut[g].roots - before[g].roots;
                    d[g].cls = pm2_cut[g].cls - before[g].cls;
                    d[g].passes = pm2_cut[g].passes - before[g].passes;
                    d[g].slices = pm2_cut[g].slices - before[g].slices;
                    d[g].chip = pm2_cut[g].chip - before[g].chip;
                }
                snprintf(what, sizeof what, "t=%5.1f", (double)t);
                if (getenv("PM2TOWN_FRAMES"))
                    say_cuts(what, d, 1);
                printf("t=%5.1f  GL triangles %5lu  chip %6lu\n", (double)t, gl_tris - t0,
                       (unsigned long)(d[0].chip + d[1].chip + d[2].chip));
            }
        }
        {
            pm2_cuts d[3];
            int g;
            for (g = 0; g < 3; g++) {
                d[g].tris_in = pm2_cut[g].tris_in - all0[g].tris_in;
                d[g].fog_tris = pm2_cut[g].fog_tris - all0[g].fog_tris;
                d[g].roots = pm2_cut[g].roots - all0[g].roots;
                d[g].cls = pm2_cut[g].cls - all0[g].cls;
                d[g].passes = pm2_cut[g].passes - all0[g].passes;
                d[g].slices = pm2_cut[g].slices - all0[g].slices;
                d[g].chip = pm2_cut[g].chip - all0[g].chip;
            }
            printf("a frame, on average:\n");
            say_cuts("", d, frames);
            printf("uploads %lu in all; texture sends %.0f a frame; colour copies: lum_falls %lu, paletted %lu; the global "
                   "table %u colours, levels through it %lu, not %lu\n", (unsigned long)(uploads_ - up0),
                   (double)tex_sends / frames, (unsigned long)lum_falls, (unsigned long)pal_copies, gtab_n,
                   (unsigned long)gtab_levels, (unsigned long)gtab_misses);
        }
        /* the pixels a frame by the chip's state, and a fill-bound frame time at PM2FILL's rates (the back end's
           fill_rate50 and fill_gain83: the tualatin 2026-12-13) */
        {
            static const double (*const r50)[2][2] = fill_rate50, (*const gain)[2][2] = fill_gain83;
            static const char *const tk[3] = { "untextured", "16-bit", "CI8" };
            double ms50 = 0, ms83 = 0, all = 0;
            int a2, b2, c2;
            printf("pixels a frame by the chip's state (fill-bound ms at 50 / 83 MHz):\n");
            for (a2 = 0; a2 < 3; a2++)
                for (b2 = 0; b2 < 2; b2++)
                    for (c2 = 0; c2 < 2; c2++) {
                        const double px = px_state[a2][b2][c2] / frames;
                        const double m50 = px / (r50[a2][b2][c2] * 1000.0), m83 = m50 / gain[a2][b2][c2];
                        if (px < 1)
                            continue;
                        printf("  %-10s %-8s %-9s %9.0f px  %6.1f / %6.1f ms\n", tk[a2], b2 ? "blended" : "opaque",
                               c2 ? "depth" : "no depth", px, m50, m83);
                        ms50 += m50, ms83 += m83, all += px;
                    }
            printf("  in all     %9.0f px (%.2f screens)  %6.1f / %6.1f ms: %.1f / %.1f fps at most (not replayed: "
                   "what moves, the sun, shadows)\n", all, all / (640.0 * 480.0), ms50, ms83, 1000.0 / ms50,
                   1000.0 / ms83);
            printf("the triangles' whole areas a frame (the chip walks them, off the screen too): %.0f K px, %.2f x "
                   "the drawn\n", px_walked / frames / 1000.0, all > 0 ? px_walked / frames / all : 0.0);
            printf("lamps' glows a frame: halos %.0f px covered, %.0f past the depth test; pools %.0f covered, %.0f "
                   "past it\n", px_cat[3][0] / frames, px_cat[3][1] / frames, px_cat[4][0] / frames,
                   px_cat[4][1] / frames);
        }
        /* each page's palette: its 256 colours against its level 0's texels (mean and worst over the channels) */
        for (i = (int)first_page; i < ntexs; i++) {
            xtex px;
            const dgl_level *l = &texs[i].level[0];
            double sum = 0;
            int worst = 0;
            long k;
            memset(&px, 0, sizeof px);
            px.levels = 1;
            if (!l->rgba || quantize(&texs[i], &px) != 0)
                continue;
            for (k = 0; k < (long)l->w * l->h; k++) {
                const uint8_t *q = l->rgba + 4 * k;
                const uint8_t *c = px.pal + 3 * pal_map[(q[0] >> 3) << 10 | (q[1] >> 3) << 5 | q[2] >> 3];
                int j;
                for (j = 0; j < 3; j++) {
                    const int d = q[j] > c[j] ? q[j] - c[j] : c[j] - q[j];
                    sum += d, worst = d > worst ? d : worst;
                }
            }
            printf("page %2d %4dx%-4d palette error: mean %.2f, worst %d (of 255)\n", i, l->w, l->h,
                   sum / (3.0 * l->w * l->h), worst);
            free(px.pal);
        }
    }
    return 0;
}
