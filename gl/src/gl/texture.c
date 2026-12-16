/* texture.c - texture objects (PRD §6.1, §8.3, M4): GL's side.
 *
 * Every level keeps an RGBA8 shadow copy, so the drawing back end can build
 * its own copy from it in any format, and again after eviction (the Matrox
 * back end's residency is src/backend/mga/tex.c; docs/b1.md). This file
 * keeps the names, bindings, parameters, environments and the levels, and
 * tells the back end when a texture's levels change (dirty, tex_sub) or it
 * goes (tex_free). */
#include "gl_tex.h"
#include "gl_fbo.h"
#include "../dgl/dgl.h"
#include "../backend/backend.h"
#include "mga/sys.h"                   /* sys_time_us */
#include <stdlib.h>
#include <string.h>
#include "pir/pir.h"

#define MAX_TEXTURES 4096

static dgl_texture *tex[MAX_TEXTURES];
/* Names from MAX_TEXTURES up: GL 1.1 lets a program bind any name without
 * glGenTextures, and some pick large ones (Xash3D binds its sky sides to
 * 5800-5805). Few enough for a list. */
static dgl_texture **far_tex;
static int nfar, capfar;
static GLuint bound_u[DGL_IMAGE_UNITS];  /* names bound to GL_TEXTURE_2D, per texture unit (D8: 16, programs') */
#define bound (bound_u[dgl_gl.active_unit])   /* the active unit's */
static GLuint cube_u[DGL_IMAGE_UNITS];   /* ... to GL_TEXTURE_CUBE_MAP_ARB (0: the default cube map, cube0) */
static GLuint rect_u[DGL_IMAGE_UNITS];   /* ... to GL_TEXTURE_RECTANGLE_ARB (D10b; 0: none drawn) */
#define bound_rect (rect_u[dgl_gl.active_unit])
#define bound_cube (cube_u[dgl_gl.active_unit])
static dgl_texture *cube0;              /* the default cube map (GL_ARB_texture_cube_map's object 0) */
static dgl_texenv env_u[2];             /* per fixed-function unit (env_defaults; D8: none on programs' units) */
#define cur_env (env_u[dgl_gl.active_unit])

dgl_tex_counts dgl_texc;

MGA_HOT const dgl_texenv *dgl_tex_env(int unit) { return &env_u[unit]; }
GLenum dgl_tex_env_mode(int unit) { return env_u[unit].mode; }
const GLfloat *dgl_tex_env_color(int unit) { return env_u[unit].color; }

/* GL's initial environment, with texture_env_combine's defaults. */
static void env_defaults(dgl_texenv *e)
{
    memset(e, 0, sizeof *e);
    e->mode = GL_MODULATE;
    e->combine_rgb = e->combine_alpha = GL_MODULATE;
    e->src_rgb[0] = e->src_alpha[0] = GL_TEXTURE;
    e->src_rgb[1] = e->src_alpha[1] = GL_PREVIOUS_ARB;
    e->src_rgb[2] = e->src_alpha[2] = GL_CONSTANT_ARB;
    e->op_rgb[0] = e->op_rgb[1] = GL_SRC_COLOR;
    e->op_rgb[2] = GL_SRC_ALPHA;
    e->op_alpha[0] = e->op_alpha[1] = e->op_alpha[2] = GL_SRC_ALPHA;
    e->rgb_scale = e->alpha_scale = 1.0f;
}

/* Picture quality for programs that don't ask (docs/dx7.md, X1): DGL_TRILINEAR=1 draws every mipmapping texture
 * GL_LINEAR_MIPMAP_LINEAR, DGL_ANISO=N filters every texture at least N:1 where the card can, DGL_LODBIAS=x adds x
 * to every unit's level-of-detail bias (negative: sharper). Read once. */
static struct { int read, trilinear, aniso_on, bias_on; GLfloat aniso, lod_bias; } q;

int dgl_texq_aniso, dgl_texq_bias[2];  /* (gl_tex.h's inline tests: kept by quality_read and bias_changed) */

static void bias_changed(void)
{
    dgl_texq_bias[0] = env_u[0].bias_on | q.bias_on;
    dgl_texq_bias[1] = env_u[1].bias_on | q.bias_on;
}

static void quality_read(void)
{
    const char *e;
    q.read = 1;
    e = getenv("DGL_TRILINEAR");
    q.trilinear = e && *e && *e != '0';
    e = getenv("DGL_ANISO");
    q.aniso = e && *e ? (GLfloat)atof(e) : 1.0f;
    if (!(q.aniso >= 1.0f))
        q.aniso = 1.0f;
    e = getenv("DGL_LODBIAS");
    q.lod_bias = e && *e ? (GLfloat)atof(e) : 0.0f;
    q.aniso_on = q.aniso > 1.0f;
    q.bias_on = q.lod_bias != 0.0f;
    dgl_texq_aniso = q.aniso_on;
    bias_changed();
}

static GLenum drawn_min_filter(GLenum f)
{
    if (!q.read)
        quality_read();
    return q.trilinear && f >= GL_NEAREST_MIPMAP_NEAREST && f <= GL_LINEAR_MIPMAP_LINEAR ? GL_LINEAR_MIPMAP_LINEAR : f;
}

GLfloat dgl_tex_aniso(const dgl_texture *t)
{
    dgl_caps c;
    GLfloat a = t->max_aniso;
    if (!q.read)
        quality_read();
    dgl_get_caps(&c);
    if (a < q.aniso)
        a = q.aniso;
    return c.max_anisotropy > 1.0f ? (a < c.max_anisotropy ? a : c.max_anisotropy) : 1.0f;
}

GLfloat dgl_tex_lod_bias(int unit)
{
    dgl_caps c;
    GLfloat b;
    if (!q.read)
        quality_read();
    dgl_get_caps(&c);
    b = (unit < 2 ? env_u[unit].lod_bias : 0.0f) + q.lod_bias;
    return b > c.max_lod_bias ? c.max_lod_bias : b < -c.max_lod_bias ? -c.max_lod_bias : b;
}

/* Everything drawn: the device's sync, which runs context.c's hook (the
 * epoch moves on, retired blocks come back) when it completes. */
int dgl_sync(void)
{
    return dgl_dev ? dgl_dev->sync() : -1;
}
GLuint dgl_bound_name(void) { return bound; }

static int far_index(GLuint name)
{
    int i;
    for (i = 0; i < nfar; i++)
        if (far_tex[i]->name == name)
            return i;
    return -1;
}

MGA_HOT static dgl_texture *get(GLuint name, int create)
{
    dgl_texture *t;
    if (name >= MAX_TEXTURES) {
        int i = far_index(name);
        t = i >= 0 ? far_tex[i] : NULL;
        if (t || !create)
            return t;
        if (nfar == capfar) {
            dgl_texture **n = (dgl_texture **)realloc(far_tex, (size_t)(capfar ? capfar * 2 : 16) * sizeof *n);
            if (!n)
                return NULL;
            far_tex = n;
            capfar = capfar ? capfar * 2 : 16;
        }
    } else
        t = tex[name];
    if (!t && create) {
        t = (dgl_texture *)calloc(1, sizeof *t);
        if (!t)
            return NULL;
        t->name = name;
        t->gl_min_filter = GL_NEAREST_MIPMAP_LINEAR;      /* GL defaults */
        t->min_filter = drawn_min_filter(t->gl_min_filter);
        t->max_aniso = 1.0f;
        t->mag_filter = GL_LINEAR;
        t->wrap_s = t->wrap_t = GL_REPEAT;
        t->max_level = 1000;
        t->compare_mode = GL_NONE, t->compare_func = GL_LEQUAL, t->depth_mode = GL_LUMINANCE;
        if (name >= MAX_TEXTURES)
            far_tex[nfar++] = t;
        else
            tex[name] = t;
    }
    return t;
}

/* Every texture object: the table, then the list. */
static dgl_texture *nth(int i)
{
    return i < MAX_TEXTURES ? tex[i] : far_tex[i - MAX_TEXTURES];
}
#define ALL_TEXTURES (MAX_TEXTURES + nfar)

/* Every texture object, in the table's order (the back end's eviction looks
 * through them): how many places, and the object in each (or NULL). */
int dgl_texture_count(void) { return ALL_TEXTURES; }
dgl_texture *dgl_texture_nth(int i) { return nth(i); }

/* The shadow copies' bytes now and at most, and the levels loaded (DGL-TEXMEM). */
static unsigned long shadow_now, shadow_peak, shadow_loads, cls_now[8], cls_peak[8];
static unsigned long level_bytes(const dgl_level *L)
{
    return L->rgba ? (unsigned long)L->w * L->h * 4u
         : L->px ? (unsigned long)L->w * L->h * (unsigned)dgl_st_bytes(L->st)
         : L->idx ? (unsigned long)L->w * L->h : 0;
}
static int level_class(const dgl_level *L) { return L->idx ? DGL_IF_INDEX : L->ifc >= 0 && L->ifc < 8 ? L->ifc : 0; }
static void shadow_sub(const dgl_level *L)
{
    shadow_now -= level_bytes(L);
    cls_now[level_class(L)] -= level_bytes(L);
}
static void shadow_add(const dgl_level *L)
{
    shadow_now += level_bytes(L);
    cls_now[level_class(L)] += level_bytes(L);
    if (shadow_now > shadow_peak)
        shadow_peak = shadow_now, memcpy(cls_peak, cls_now, sizeof cls_peak);
}

/* DGL-TEXMEM (at exit, DGL_STATS): the shadow copies' bytes by internal format class, all textures and faces. */
void dgl_tex_mem_report(void)
{
    static const char *const cls[] = { "rgba", "rgb", "rgb5a1", "l", "la", "a", "i", "idx" };
    unsigned long kb[8] = { 0 }, comp = 0, levels = 0, total = 0;
    int i, f, l, c;
    for (i = 0; i < ALL_TEXTURES; i++) {
        dgl_texture *t = nth(i);
        if (!t)
            continue;
        for (f = 0; f < (t->faces ? 6 : 1); f++)
            for (l = 0; l < DGL_MAX_LEVELS; l++) {
                const dgl_level *L = f ? &t->faces[f - 1][l] : &t->level[l];
                unsigned long b = level_bytes(L);
                if (!b)
                    continue;
                c = L->idx ? DGL_IF_INDEX : L->ifc;
                kb[c >= 0 && c < 8 ? c : 0] += b;
                total += b, levels++;
                comp += (unsigned long)L->comp_size;
            }
    }
    DGL_ERR("DGL-TEXMEM levels=%lu kb=%lu peak_kb=%lu loads=%lu %s=%lu %s=%lu %s=%lu %s=%lu %s=%lu %s=%lu %s=%lu %s=%lu "
            "comp_kb=%lu", levels, total >> 10, shadow_peak >> 10, shadow_loads, cls[0], kb[0] >> 10, cls[1], kb[1] >> 10, cls[2], kb[2] >> 10, cls[3], kb[3] >> 10, cls[4],
            kb[4] >> 10, cls[5], kb[5] >> 10, cls[6], kb[6] >> 10, cls[7], kb[7] >> 10, comp >> 10);
    DGL_ERR("DGL-TEXMEM at the peak: %s=%lu %s=%lu %s=%lu %s=%lu %s=%lu %s=%lu %s=%lu %s=%lu (kb)", cls[0],
            cls_peak[0] >> 10, cls[1], cls_peak[1] >> 10, cls[2], cls_peak[2] >> 10, cls[3], cls_peak[3] >> 10, cls[4],
            cls_peak[4] >> 10, cls[5], cls_peak[5] >> 10, cls[6], cls_peak[6] >> 10, cls[7], cls_peak[7] >> 10);
}

static void free_levels(dgl_level *L)
{
    int l;
    for (l = 0; l < DGL_MAX_LEVELS; l++) {
        shadow_sub(&L[l]);
        free(L[l].rgba);
        free(L[l].px);
        free(L[l].idx);
        free(L[l].comp);
        free(L[l].stc);
    }
}

static void free_texture(dgl_texture *t)
{
    int f;
    dgl_be->tex_free(t);
    free_levels(t->level);
    if (t->faces)
        for (f = 0; f < 5; f++)
            free_levels(t->faces[f]);
    free(t->faces);
    free(t->own);
    free(t);
}

static void destroy(GLuint name)
{
    dgl_texture *t = get(name, 0);
    int far = name >= MAX_TEXTURES ? far_index(name) : -1;   /* before t is freed */
    if (!t)
        return;
    free_texture(t);
    if (far >= 0)
        far_tex[far] = far_tex[--nfar];
    else
        tex[name] = NULL;
}

void dgl_textures_reset(uint32_t heap_start, uint32_t heap_end)
{
    GLuint i;
    for (i = 0; i < MAX_TEXTURES; i++)
        destroy(i);
    while (nfar)
        destroy(far_tex[nfar - 1]->name);
    memset(bound_u, 0, sizeof bound_u);
    memset(cube_u, 0, sizeof cube_u);
    if (cube0)
        free_texture(cube0);
    cube0 = NULL;
    dgl_palettes_reset();
    env_defaults(&env_u[0]);
    env_defaults(&env_u[1]);
    quality_read();                             /* (the settings, before anything draws: gl_tex.h's tests read them) */
    dgl_be->tex_reset(heap_start, heap_end);
}

MGA_HOT dgl_texture *dgl_unit_texture(int unit)
{
    dgl_texture *t = get(bound_u[unit], 0);
    return t && DGL_LEVEL_DEFINED(&t->level[0]) ? t : NULL;
}

dgl_texture *dgl_texture_named(GLuint name) { return name ? get(name, 0) : NULL; }
dgl_texture *dgl_unit_texture_bound(void) { return get(bound, 0); }

int dgl_tex_level_alloc(dgl_texture *t, int level, int w, int h, int ifc, GLint ifmt)
{
    return dgl_tex_face_level_alloc(t, 0, level, w, h, ifc, ifmt);
}

/* (D10b) a cube face's level too (face 0: a 2D texture's, or +X) */
int dgl_tex_face_level_alloc(dgl_texture *t, int face, int level, int w, int h, int ifc, GLint ifmt)
{
    dgl_level *L;
    if (face && !t->faces)
        return -1;
    L = DGL_FACE_LEVEL(t, face, level);
    if (dgl_be->tex_change)
        dgl_be->tex_change(t);
    shadow_sub(L);
    free(L->rgba), free(L->px), free(L->idx), free(L->comp), free(L->stc);
    L->rgba = L->px = L->idx = L->comp = L->stc = NULL;
    L->st = DGL_ST_RGBA8;
    L->comp_size = 0;
    if (!(L->rgba = (unsigned char *)calloc((size_t)w * h, 4))) {
        L->w = L->h = 0;
        return -1;
    }
    L->w = w, L->h = h, L->ifc = ifc, L->ifmt = ifmt;
    shadow_add(L);
    t->dirty = 1;
    return 0;
}

/* ---- Cube maps (GL_ARB_texture_cube_map, docs/dx7.md X2) -------------------------------------------------- */

static int cube_caps(void)
{
    dgl_caps c;
    dgl_get_caps(&c);
    return c.cube;
}

static int depth_caps(void)                     /* (D10: GL_ARB_depth_texture and GL_ARB_shadow drawn) */
{
    dgl_caps c;
    dgl_get_caps(&c);
    return c.depth_tex;
}

static int rect_caps(void)                      /* (D10b: GL_ARB_texture_rectangle) */
{
    dgl_caps c;
    dgl_get_caps(&c);
    return c.rect;
}

static int packed_caps(void)                    /* (D10b: GL_EXT_packed_depth_stencil) */
{
    dgl_caps c;
    dgl_get_caps(&c);
    return c.packed_ds && c.depth_tex;
}

static int is_packed(GLint f) { return f == GL_DEPTH_STENCIL_EXT || f == GL_DEPTH24_STENCIL8_EXT; }

static int npot_caps(void)                      /* (D10b: GL_ARB_texture_non_power_of_two) */
{
    dgl_caps c;
    dgl_get_caps(&c);
    return c.npot;
}

/* A rectangle texture by name (D10b), its parameters the extension's (edges clamped, no mipmaps) when it is new */
static dgl_texture *get_rect(GLuint name, int create)
{
    dgl_texture *t = name ? get(name, create) : NULL;
    if (t && create && !t->target) {
        t->target = GL_TEXTURE_RECTANGLE_ARB;
        t->wrap_s = t->wrap_t = GL_CLAMP_TO_EDGE;
        t->gl_min_filter = GL_LINEAR;
        t->min_filter = drawn_min_filter(GL_LINEAR);
    }
    return t && t->target == GL_TEXTURE_RECTANGLE_ARB ? t : NULL;
}

static int border_caps(void)                    /* (GL_ARB_texture_border_clamp) */
{
    dgl_caps c;
    dgl_get_caps(&c);
    return c.border_clamp;
}

/* A cube map by name (0: the default one), made a cube map with its faces when created. */
static dgl_texture *get_cube(GLuint name, int create)
{
    dgl_texture *t = name ? get(name, create) : cube0;
    if (!t && !name && create) {
        t = cube0 = (dgl_texture *)calloc(1, sizeof *t);
        if (!t)
            return NULL;
        t->gl_min_filter = GL_NEAREST_MIPMAP_LINEAR;
        t->min_filter = drawn_min_filter(t->gl_min_filter);
        t->mag_filter = GL_LINEAR;
        t->wrap_s = t->wrap_t = GL_REPEAT;
        t->max_level = 1000;
        t->max_aniso = 1.0f;
        t->compare_mode = GL_NONE, t->compare_func = GL_LEQUAL, t->depth_mode = GL_LUMINANCE;
        t->target = GL_TEXTURE_CUBE_MAP_ARB;
    }
    if (t && create && !t->faces && (!t->target || t->target == GL_TEXTURE_CUBE_MAP_ARB)) {
        t->faces = (dgl_level (*)[DGL_MAX_LEVELS])calloc(5, sizeof *t->faces);
        if (!t->faces)
            return NULL;
        t->target = GL_TEXTURE_CUBE_MAP_ARB;
    }
    return t;
}

static int face_of(GLenum target)
{
    return target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB && target <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z_ARB
               ? (int)(target - GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB) : -1;
}

int dgl_tex_target_ok(GLenum target)
{
    return target == GL_TEXTURE_2D || (face_of(target) >= 0 && cube_caps()) ||
           (target == GL_TEXTURE_RECTANGLE_ARB && rect_caps());
}

static dgl_texture *target_texture(GLenum target, int create, int *face);

/* (D10b) the texture and face a glTexImage target names for the active unit (NULL: none) */
dgl_texture *dgl_target_texture(GLenum target, int *face) { return target_texture(target, 0, face); }

/* The texture a target names for the active unit, and its face (0 for GL_TEXTURE_2D); NULL when none. */
static dgl_texture *target_texture(GLenum target, int create, int *face)
{
    *face = 0;
    if (target == GL_TEXTURE_2D)
        return get(bound, create);
    if (target == GL_TEXTURE_RECTANGLE_ARB)
        return rect_caps() ? get_rect(bound_rect, create) : NULL;
    if (face_of(target) < 0 || !cube_caps())
        return NULL;
    *face = face_of(target);
    return get_cube(bound_cube, create);
}

dgl_level *dgl_target_level(GLenum target, int level)
{
    int f;
    dgl_texture *t = target_texture(target, 0, &f);
    return t && level >= 0 && level < DGL_MAX_LEVELS && (!f || t->faces) ? DGL_FACE_LEVEL(t, f, level) : NULL;
}

dgl_texture *dgl_unit_cube(int unit)
{
    dgl_texture *t = get_cube(cube_u[unit], 0);
    int f;
    if (!t || !t->faces || !DGL_LEVEL_DEFINED(&t->level[0]))
        return NULL;
    for (f = 1; f < 6; f++) {                   /* (six square faces of one size) */
        const dgl_level *L = DGL_FACE_LEVEL(t, f, 0);
        if (!DGL_LEVEL_DEFINED(L) || L->w != t->level[0].w || L->h != t->level[0].h)
            return NULL;
    }
    return t;
}

GLuint dgl_bound_cube_name(void) { return bound_cube; }
GLuint dgl_bound_rect_name(void) { return bound_rect; }

dgl_texture *dgl_unit_rect(int unit)
{
    dgl_texture *t = get_rect(rect_u[unit], 0);
    return t && DGL_LEVEL_DEFINED(&t->level[0]) ? t : NULL;
}

/* The texture a program's instruction samples on a unit by its target (pir.h's PIR_TEX_*: D10b; NULL: none) */
dgl_texture *dgl_unit_target_texture(int unit, int pir_target)
{
    switch (pir_target) {
    case PIR_TEX_CUBE: return dgl_unit_cube(unit);
    case PIR_TEX_RECT: case PIR_TEX_SHADOWRECT: return dgl_unit_rect(unit);
    default: return dgl_unit_texture(unit);
    }
}

dgl_palette *dgl_bound_palette(void)
{
    dgl_texture *t = get(bound, 1);
    if (t && !t->own)
        t->own = (dgl_palette *)calloc(1, sizeof *t->own);
    return t ? t->own : NULL;
}

/* ---- Names -------------------------------------------------------------- */
void APIENTRY glGenTextures(GLsizei n, GLuint *names)
{
    GLuint next = 1;
    GLsizei i;
    if (n < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        while (next < MAX_TEXTURES && tex[next])
            next++;
        if (next == MAX_TEXTURES || !get(next, 1)) {
            dgl_gl_error(GL_OUT_OF_MEMORY);
            names[i] = 0;
            continue;
        }
        names[i] = next++;
    }
}

/* (D10b) */
static __attribute__((noinline, cold)) void bind_rect(GLuint name)
{
    dgl_texture *t = name ? get(name, 1) : NULL;
    if (name && !t) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    if (t && t->target && t->target != GL_TEXTURE_RECTANGLE_ARB) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    if (name)
        get_rect(name, 1);
    bound_rect = name;
    dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
}

/* (out of line: glBindTexture is called for every surface in GLQuake) */
static __attribute__((noinline)) void bind_cube(GLenum target, GLuint name)
{
    dgl_texture *t = name ? get(name, 1) : NULL;
    if (name && !t) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    if (t && t->target && t->target != target) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    if (name && !get_cube(name, 1)) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    bound_cube = name;
    dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
}

MGA_HOT void APIENTRY glBindTexture(GLenum target, GLuint name)
{
    dgl_texture *t;
    if (__builtin_expect(target != GL_TEXTURE_2D, 0)) {
        if (target == GL_TEXTURE_CUBE_MAP_ARB && cube_caps())
            bind_cube(target, name);
        else if (target == GL_TEXTURE_RECTANGLE_ARB && rect_caps())
            bind_rect(name);
        else
            dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    t = name ? get(name, 1) : NULL;
    if (name && !t) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    if (t && t->target && t->target != target) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    if (t)
        t->target = GL_TEXTURE_2D;
    DGL_PCOUNT(binds);
    bound = name;
    dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
}

void APIENTRY glDeleteTextures(GLsizei n, const GLuint *names)
{
    GLsizei i;
    if (n < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        if (!names[i])
            continue;
        {
            int u;
            for (u = 0; u < DGL_IMAGE_UNITS; u++)
                if (names[i] == bound_u[u] || names[i] == cube_u[u]) {
                    if (names[i] == bound_u[u]) bound_u[u] = 0;
                    if (names[i] == cube_u[u]) cube_u[u] = 0;
                    dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
                }
        }
        destroy(names[i]);
        dgl_fbo_tex_changed(NULL);              /* (an attachment's texture may have gone: D10) */
    }
}

GLboolean APIENTRY glIsTexture(GLuint name)
{
    return (GLboolean)(name && get(name, 0) != NULL);
}

/* ---- Parameters and environment ---------------------------------------- */
static void param(GLenum target, GLenum pname, GLfloat f)
{
    dgl_texture *t;
    GLint v = (GLint)f;
    if (target == GL_TEXTURE_CUBE_MAP_ARB && cube_caps())
        t = get_cube(bound_cube, 1);
    else if (target == GL_TEXTURE_RECTANGLE_ARB && rect_caps()) {
        if (!bound_rect) { dgl_gl_error(GL_INVALID_OPERATION); return; }   /* (no default rectangle texture here) */
        t = get_rect(bound_rect, 1);
        if (((pname == GL_TEXTURE_WRAP_S || pname == GL_TEXTURE_WRAP_T) && v == GL_REPEAT) ||
            (pname == GL_TEXTURE_MIN_FILTER && v != GL_NEAREST && v != GL_LINEAR)) {
            dgl_gl_error(GL_INVALID_ENUM);      /* (the extension's: edges clamped, no mipmaps) */
            return;
        }
    } else if (target != GL_TEXTURE_2D) { dgl_gl_error(GL_INVALID_ENUM); return; }
    else
        t = get(bound, 1);
    if (!t) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    switch (pname) {
    case GL_TEXTURE_MIN_FILTER:
        if (v != GL_NEAREST && v != GL_LINEAR && (v < GL_NEAREST_MIPMAP_NEAREST || v > GL_LINEAR_MIPMAP_LINEAR)) {
            dgl_gl_error(GL_INVALID_ENUM);
            return;
        }
        t->gl_min_filter = (GLenum)v;
        t->min_filter = drawn_min_filter(t->gl_min_filter);
        t->dirty = 1;                   /* the mip window may change */
        break;
    case GL_TEXTURE_MAG_FILTER:
        if (v != GL_NEAREST && v != GL_LINEAR) { dgl_gl_error(GL_INVALID_ENUM); return; }
        t->mag_filter = (GLenum)v;
        break;
    case GL_TEXTURE_WRAP_S: case GL_TEXTURE_WRAP_T:
        if (v != GL_REPEAT && v != GL_CLAMP && v != GL_CLAMP_TO_EDGE && (v != GL_CLAMP_TO_BORDER_ARB || !border_caps())) {
            dgl_gl_error(GL_INVALID_ENUM);
            return;
        }
        if (pname == GL_TEXTURE_WRAP_S) t->wrap_s = (GLenum)v; else t->wrap_t = (GLenum)v;
        t->dirty = 1;                   /* small levels are widened differently */
        break;
    case GL_TEXTURE_MAX_LEVEL:
        if (v < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
        t->max_level = v;
        t->dirty = 1;
        break;
    case GL_TEXTURE_MAX_ANISOTROPY_EXT:
        if (!(f >= 1.0f)) { dgl_gl_error(GL_INVALID_VALUE); return; }
        t->max_aniso = f;               /* (above the card's limit: drawn at the limit, as the extension says) */
        t->aniso_on = f > 1.0f;
        break;
    case GL_TEXTURE_PRIORITY:
        return;                         /* accepted, no effect */
    case GL_TEXTURE_COMPARE_MODE_ARB:   /* (D10: GL_ARB_shadow) */
        if (!depth_caps()) { dgl_gl_error(GL_INVALID_ENUM); return; }
        if (v != GL_NONE && v != GL_COMPARE_R_TO_TEXTURE_ARB) { dgl_gl_error(GL_INVALID_ENUM); return; }
        t->compare_mode = (GLenum)v;
        break;
    case GL_TEXTURE_COMPARE_FUNC_ARB:   /* (GL_EXT_shadow_funcs: all eight) */
        if (!depth_caps()) { dgl_gl_error(GL_INVALID_ENUM); return; }
        if (v < GL_NEVER || v > GL_ALWAYS) { dgl_gl_error(GL_INVALID_ENUM); return; }
        t->compare_func = (GLenum)v;
        break;
    case GL_DEPTH_TEXTURE_MODE_ARB:
        if (!depth_caps()) { dgl_gl_error(GL_INVALID_ENUM); return; }
        if (v != GL_LUMINANCE && v != GL_INTENSITY && v != GL_ALPHA) { dgl_gl_error(GL_INVALID_ENUM); return; }
        t->depth_mode = (GLenum)v;
        break;
    default:
        dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
}

/* The border colour (clamped to 0..1, as GL keeps it). */
static void set_border(GLenum target, const GLfloat *c)
{
    dgl_texture *t;
    int i;
    if (target == GL_TEXTURE_CUBE_MAP_ARB && cube_caps())
        t = get_cube(bound_cube, 1);
    else if (target == GL_TEXTURE_RECTANGLE_ARB && rect_caps() && bound_rect)
        t = get_rect(bound_rect, 1);
    else if (target != GL_TEXTURE_2D) { dgl_gl_error(GL_INVALID_ENUM); return; }
    else
        t = get(bound, 1);
    if (!t) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    for (i = 0; i < 4; i++)
        t->border[i] = c[i] < 0 ? 0 : c[i] > 1 ? 1 : c[i];
    t->dirty = 1;
    dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
}

void APIENTRY glTexParameteri(GLenum target, GLenum pname, GLint v) { param(target, pname, (GLfloat)v); }
void APIENTRY glTexParameterf(GLenum target, GLenum pname, GLfloat v) { param(target, pname, v); }

void APIENTRY glTexParameterfv(GLenum target, GLenum pname, const GLfloat *v)
{
    if (pname == GL_TEXTURE_BORDER_COLOR) {         /* (kept; drawn where the back end draws borders: D10) */
        set_border(target, v);
        return;
    }
    param(target, pname, v[0]);
}

void APIENTRY glTexParameteriv(GLenum target, GLenum pname, const GLint *v)
{
    if (pname == GL_TEXTURE_BORDER_COLOR) {
        GLfloat c[4];
        int i;
        for (i = 0; i < 4; i++)                     /* (integers map -2^31..2^31-1 onto -1..1, as GL says) */
            c[i] = (GLfloat)((2.0 * v[i] + 1.0) / 4294967295.0);
        set_border(target, c);
        return;
    }
    param(target, pname, (GLfloat)v[0]);
}

static int get_param(GLenum target, GLenum pname, GLfloat *v)
{
    dgl_texture *t = target == GL_TEXTURE_CUBE_MAP_ARB && cube_caps() ? get_cube(bound_cube, 1)
                   : target == GL_TEXTURE_RECTANGLE_ARB && rect_caps() ? get_rect(bound_rect, 1)
                   : target == GL_TEXTURE_2D ? get(bound, 1) : NULL;
    if (!t) { dgl_gl_error(GL_INVALID_ENUM); return 0; }
    switch (pname) {
    case GL_TEXTURE_MIN_FILTER: v[0] = (GLfloat)t->gl_min_filter; return 1;
    case GL_TEXTURE_MAX_ANISOTROPY_EXT: v[0] = t->max_aniso; return 1;
    case GL_TEXTURE_MAG_FILTER: v[0] = (GLfloat)t->mag_filter; return 1;
    case GL_TEXTURE_WRAP_S: v[0] = (GLfloat)t->wrap_s; return 1;
    case GL_TEXTURE_WRAP_T: v[0] = (GLfloat)t->wrap_t; return 1;
    case GL_TEXTURE_MAX_LEVEL: v[0] = (GLfloat)t->max_level; return 1;
    case GL_TEXTURE_PRIORITY: v[0] = 1.0f; return 1;
    case GL_TEXTURE_RESIDENT: { int rgba[4]; v[0] = (GLfloat)dgl_be->tex_info(t, rgba); return 1; }
    case GL_TEXTURE_BORDER_COLOR: v[0] = t->border[0], v[1] = t->border[1], v[2] = t->border[2], v[3] = t->border[3];
        return 4;
    case GL_TEXTURE_COMPARE_MODE_ARB: case GL_TEXTURE_COMPARE_FUNC_ARB: case GL_DEPTH_TEXTURE_MODE_ARB:
        if (!depth_caps()) { dgl_gl_error(GL_INVALID_ENUM); return 0; }
        v[0] = (GLfloat)(pname == GL_TEXTURE_COMPARE_MODE_ARB ? t->compare_mode : pname == GL_TEXTURE_COMPARE_FUNC_ARB
                         ? t->compare_func : t->depth_mode);
        return 1;
    default: dgl_gl_error(GL_INVALID_ENUM); return 0;
    }
}

void APIENTRY glGetTexParameterfv(GLenum target, GLenum pname, GLfloat *out)
{
    GLfloat v[4];
    int n = get_param(target, pname, v), i;
    for (i = 0; i < n; i++)
        out[i] = v[i];
}

void APIENTRY glGetTexParameteriv(GLenum target, GLenum pname, GLint *out)
{
    GLfloat v[4];
    int n = get_param(target, pname, v), i;
    for (i = 0; i < n; i++)
        out[i] = (GLint)v[i];
}

/* Level parameters of the bound texture, as uploaded (the internal format
 * is the base format DOS-GL stores). */
dgl_level *dgl_bound_level(int level)
{
    dgl_texture *t = get(bound, 0);
    return t && level >= 0 && level < DGL_MAX_LEVELS ? &t->level[level] : NULL;
}

void APIENTRY glGetTexLevelParameteriv(GLenum target, GLint level, GLenum pname, GLint *out)
{
    int face;
    dgl_texture *t = target_texture(target, 0, &face);
    const dgl_level *L;
    if (!dgl_tex_target_ok(target) || level < 0 || level >= DGL_MAX_LEVELS) { dgl_gl_error(GL_INVALID_VALUE); return; }
    L = t && (!face || t->faces) ? DGL_FACE_LEVEL(t, face, level) : NULL;
    switch (pname) {
    case GL_TEXTURE_WIDTH: out[0] = L ? L->w : 0; break;
    case GL_TEXTURE_HEIGHT: out[0] = L ? L->h : 0; break;
    case GL_TEXTURE_BORDER: out[0] = 0; break;
    case GL_TEXTURE_INTERNAL_FORMAT: out[0] = L && DGL_LEVEL_DEFINED(L) ? L->ifmt : 1; break;
    case GL_TEXTURE_INDEX_SIZE_EXT: out[0] = L && L->idx ? 8 : 0; break;
    case GL_TEXTURE_RED_SIZE: case GL_TEXTURE_GREEN_SIZE: case GL_TEXTURE_BLUE_SIZE: case GL_TEXTURE_ALPHA_SIZE: {
        int rgba[4];                            /* (the back end's copy: what it stores) */
        if (!t) { out[0] = 0; break; }
        dgl_be->tex_info(t, rgba);
        out[0] = rgba[pname == GL_TEXTURE_RED_SIZE ? 0 : pname == GL_TEXTURE_GREEN_SIZE ? 1 : pname == GL_TEXTURE_BLUE_SIZE ? 2 : 3];
        break;
    }
    case GL_TEXTURE_LUMINANCE_SIZE: case GL_TEXTURE_INTENSITY_SIZE: out[0] = 0; break;
    case GL_TEXTURE_DEPTH_SIZE_ARB:             /* (D10: a depth level's bits as its format asked) */
        out[0] = L && L->rgba && L->ifc == DGL_IF_DEPTH ? dgl_depth_bits(L->ifmt) : 0;
        break;
    case GL_TEXTURE_COMPRESSED_ARB: out[0] = L && L->comp ? 1 : 0; break;
    case GL_TEXTURE_COMPRESSED_IMAGE_SIZE_ARB:
        if (!L || !L->comp) { dgl_gl_error(GL_INVALID_OPERATION); return; }
        out[0] = L->comp_size;
        break;
    default: dgl_gl_error(GL_INVALID_ENUM);
    }
}

void APIENTRY glGetTexLevelParameterfv(GLenum target, GLint level, GLenum pname, GLfloat *out)
{
    GLint v = 0;
    glGetTexLevelParameteriv(target, level, pname, &v);
    out[0] = (GLfloat)v;
}

/* ---- Texture environment ------------------------------------------------- */
/* texture_env_combine's enumerants, for validation. */
static int one_of(GLenum x, const GLenum *set)
{
    for (; *set; set++)
        if (*set == x)
            return 1;
    return 0;
}
/* (combine_rgb_funcs with the cold data: GL_DGL_texture_env_exact's getters grew this file's .text by as much, so the
 * code after it keeps its places: gl/docs/backend-interface.md) */
static const GLenum combine_rgb_funcs[] MGA_COLD_DATA = { GL_REPLACE, GL_MODULATE, GL_ADD, GL_ADD_SIGNED_ARB,
                                                          GL_INTERPOLATE_ARB, GL_SUBTRACT_ARB, 0 };
static const GLenum combine_srcs[] = { GL_TEXTURE, GL_CONSTANT_ARB, GL_PRIMARY_COLOR_ARB, GL_PREVIOUS_ARB, 0 };
static const GLenum rgb_operands[] = { GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, 0 };
static const GLenum alpha_operands[] = { GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, 0 };

static void env(GLenum target, GLenum pname, const GLfloat *v)
{
    dgl_texenv *e, before;
    GLenum x = (GLenum)(GLint)v[0];
    int i;
    if (target == GL_POINT_SPRITE_ARB && dgl_gl.active_unit >= dgl_coord_sets()) {
        dgl_gl_error(GL_INVALID_OPERATION);     /* (D8: a coordinate set's, not an image unit's) */
        return;
    }
    if (target != GL_POINT_SPRITE_ARB && !dgl_ff_unit())
        return;                                 /* (D8: environments only on the fixed function's units) */
    e = &cur_env;
    if (target == GL_TEXTURE_FILTER_CONTROL_EXT) {     /* GL_EXT_texture_lod_bias (any value: clamped when drawn) */
        dgl_caps c;
        dgl_get_caps(&c);
        if (pname != GL_TEXTURE_LOD_BIAS_EXT || c.max_lod_bias <= 0) { dgl_gl_error(GL_INVALID_ENUM); return; }
        e->lod_bias = v[0];
        e->bias_on = v[0] != 0.0f;
        bias_changed();
        dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
        return;
    }
    if (target == GL_POINT_SPRITE_ARB && (dgl_gl.ext_d79 & DGL_X_SPRITE)) {     /* (D9: the unit's coordinates
                                                                                 * replaced across a sprite) */
        const unsigned bit = 1u << dgl_gl.active_unit;
        if (pname != GL_COORD_REPLACE_ARB) { dgl_gl_error(GL_INVALID_ENUM); return; }
        dgl_gl.coord_replace = v[0] != 0.0f ? dgl_gl.coord_replace | bit : dgl_gl.coord_replace & ~bit;
        dgl_gl.dirty |= DGL_DIRTY_RASTER;
        return;
    }
    if (target != GL_TEXTURE_ENV) { dgl_gl_error(GL_INVALID_ENUM); return; }
    before = *e;
    switch (pname) {
    case GL_TEXTURE_ENV_MODE:
        /* GL_BLEND is drawn by the G400's combiner (with a black environment
         * colour; otherwise as GL_MODULATE, logged); GL_ADD (GL 1.3) and
         * GL_COMBINE_ARB by the combiner (combine.c: what it cannot do is
         * drawn as GL_MODULATE, logged) */
        if ((x != GL_MODULATE && x != GL_REPLACE && x != GL_DECAL && x != GL_BLEND && x != GL_ADD &&
             x != GL_COMBINE_ARB) ||
            ((x == GL_ADD || x == GL_COMBINE_ARB) && dgl_texture_units() < 2)) {   /* no combiner */
            dgl_gl_error(GL_INVALID_ENUM);
            return;
        }
        e->mode = x;
        break;
    case GL_TEXTURE_ENV_COLOR:
        for (i = 0; i < 4; i++)
            e->color[i] = dgl_gl.texenv_color[dgl_gl.active_unit][i] = v[i] < 0 ? 0 : v[i] > 1 ? 1 : v[i];
        DGL_CGEN_BUMP(DGL_CG_PROGRAM);          /* (state.texenv[n].color) */
        break;
    case GL_COMBINE_RGB_ARB:
    case GL_COMBINE_ALPHA_ARB:
        if (pname == GL_COMBINE_RGB_ARB && (x == GL_DOT3_RGB_ARB || x == GL_DOT3_RGBA_ARB)) {
            dgl_caps c;                 /* (GL_ARB_texture_env_dot3: the colour's combine only) */
            dgl_get_caps(&c);
            if (!c.dot3) { dgl_gl_error(GL_INVALID_ENUM); return; }
        } else if (!one_of(x, combine_rgb_funcs)) { dgl_gl_error(GL_INVALID_ENUM); return; }
        *(pname == GL_COMBINE_RGB_ARB ? &e->combine_rgb : &e->combine_alpha) = x;
        break;
    case GL_SOURCE0_RGB_ARB: case GL_SOURCE1_RGB_ARB: case GL_SOURCE2_RGB_ARB:
        if (!one_of(x, combine_srcs)) { dgl_gl_error(GL_INVALID_ENUM); return; }
        e->src_rgb[pname - GL_SOURCE0_RGB_ARB] = x;
        break;
    case GL_SOURCE0_ALPHA_ARB: case GL_SOURCE1_ALPHA_ARB: case GL_SOURCE2_ALPHA_ARB:
        if (!one_of(x, combine_srcs)) { dgl_gl_error(GL_INVALID_ENUM); return; }
        e->src_alpha[pname - GL_SOURCE0_ALPHA_ARB] = x;
        break;
    case GL_OPERAND0_RGB_ARB: case GL_OPERAND1_RGB_ARB: case GL_OPERAND2_RGB_ARB:
        if (!one_of(x, rgb_operands)) { dgl_gl_error(GL_INVALID_ENUM); return; }
        e->op_rgb[pname - GL_OPERAND0_RGB_ARB] = x;
        break;
    case GL_OPERAND0_ALPHA_ARB: case GL_OPERAND1_ALPHA_ARB: case GL_OPERAND2_ALPHA_ARB:
        if (!one_of(x, alpha_operands)) { dgl_gl_error(GL_INVALID_ENUM); return; }
        e->op_alpha[pname - GL_OPERAND0_ALPHA_ARB] = x;
        break;
    case GL_RGB_SCALE_ARB:
    case GL_ALPHA_SCALE:
        if (v[0] != 1.0f && v[0] != 2.0f && v[0] != 4.0f) { dgl_gl_error(GL_INVALID_VALUE); return; }
        *(pname == GL_RGB_SCALE_ARB ? &e->rgb_scale : &e->alpha_scale) = v[0];
        break;
    default:
        dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    if (!memcmp(&before, e, sizeof before))
        return;                         /* (as it was: no group to validate again) */
    dgl_gl.dirty |= DGL_DIRTY_TEXTURE | DGL_DIRTY_RASTER;
}

/* One value of glGetTexEnv (colour aside); 0 for an unknown name. */
static int env_value(const dgl_texenv *e, GLenum pname, GLfloat *v)
{
    switch (pname) {
    case GL_TEXTURE_ENV_MODE: *v = (GLfloat)e->mode; return 1;
    case GL_COMBINE_RGB_ARB: *v = (GLfloat)e->combine_rgb; return 1;
    case GL_COMBINE_ALPHA_ARB: *v = (GLfloat)e->combine_alpha; return 1;
    case GL_SOURCE0_RGB_ARB: case GL_SOURCE1_RGB_ARB: case GL_SOURCE2_RGB_ARB:
        *v = (GLfloat)e->src_rgb[pname - GL_SOURCE0_RGB_ARB]; return 1;
    case GL_SOURCE0_ALPHA_ARB: case GL_SOURCE1_ALPHA_ARB: case GL_SOURCE2_ALPHA_ARB:
        *v = (GLfloat)e->src_alpha[pname - GL_SOURCE0_ALPHA_ARB]; return 1;
    case GL_OPERAND0_RGB_ARB: case GL_OPERAND1_RGB_ARB: case GL_OPERAND2_RGB_ARB:
        *v = (GLfloat)e->op_rgb[pname - GL_OPERAND0_RGB_ARB]; return 1;
    case GL_OPERAND0_ALPHA_ARB: case GL_OPERAND1_ALPHA_ARB: case GL_OPERAND2_ALPHA_ARB:
        *v = (GLfloat)e->op_alpha[pname - GL_OPERAND0_ALPHA_ARB]; return 1;
    case GL_RGB_SCALE_ARB: *v = e->rgb_scale; return 1;
    case GL_ALPHA_SCALE: *v = e->alpha_scale; return 1;
    default: return 0;
    }
}

void APIENTRY glTexEnvi(GLenum target, GLenum pname, GLint p)
{
    GLfloat f = (GLfloat)p;
    if (pname == GL_TEXTURE_ENV_COLOR) { dgl_gl_error(GL_INVALID_ENUM); return; }
    env(target, pname, &f);
}

void APIENTRY glTexEnvf(GLenum target, GLenum pname, GLfloat p)
{
    if (pname == GL_TEXTURE_ENV_COLOR) { dgl_gl_error(GL_INVALID_ENUM); return; }
    env(target, pname, &p);
}

void APIENTRY glTexEnvfv(GLenum target, GLenum pname, const GLfloat *v) { env(target, pname, v); }

void APIENTRY glTexEnviv(GLenum target, GLenum pname, const GLint *v)
{
    GLfloat f[4];
    int i;
    if (pname == GL_TEXTURE_ENV_COLOR)
        for (i = 0; i < 4; i++)          /* integer colours map [0, INT_MAX] to [0, 1] */
            f[i] = (GLfloat)((double)v[i] / 2147483647.0);
    else
        f[0] = (GLfloat)v[0];
    env(target, pname, f);
}

/* glGetTexEnv of GL_TEXTURE_FILTER_CONTROL_EXT: 1 when it was that target (the value or the error given). */
static int filter_control(GLenum target, GLenum pname, GLfloat *v)
{
    if (!dgl_ff_unit()) {
        *v = 0.0f;
        return 1;                               /* (D8: a program's unit: GL_INVALID_OPERATION) */
    }
    if (target != GL_TEXTURE_FILTER_CONTROL_EXT)
        return 0;
    if (pname == GL_TEXTURE_LOD_BIAS_EXT)
        *v = cur_env.lod_bias;
    else
        dgl_gl_error(GL_INVALID_ENUM);
    return 1;
}

void APIENTRY glGetTexEnvfv(GLenum target, GLenum pname, GLfloat *v)
{
    int i;
    if (filter_control(target, pname, v)) return;
    if (target != GL_TEXTURE_ENV) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (pname == GL_TEXTURE_ENV_COLOR) for (i = 0; i < 4; i++) v[i] = cur_env.color[i];
    else if (!env_value(&cur_env, pname, v) && !dgl_env_exact_value(pname, v)) dgl_gl_error(GL_INVALID_ENUM);
}

void APIENTRY glGetTexEnviv(GLenum target, GLenum pname, GLint *v)
{
    int i;
    GLfloat f;
    if (filter_control(target, pname, &f)) { if (pname == GL_TEXTURE_LOD_BIAS_EXT) v[0] = (GLint)f; return; }
    if (target != GL_TEXTURE_ENV) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (pname == GL_TEXTURE_ENV_COLOR) for (i = 0; i < 4; i++) v[i] = (GLint)(cur_env.color[i] * 2147483647.0);
    else if (env_value(&cur_env, pname, &f) || dgl_env_exact_value(pname, &f)) v[0] = (GLint)f;
    else dgl_gl_error(GL_INVALID_ENUM);
}

/* ---- Uploads ------------------------------------------------------------- */
static int is_pow2(int v) { return v > 0 && !(v & (v - 1)); }

static int depth_type_bytes(GLenum type)
{
    switch (type) {
    case GL_UNSIGNED_BYTE: case GL_BYTE: return 1;
    case GL_UNSIGNED_SHORT: case GL_SHORT: return 2;
    case GL_UNSIGNED_INT: case GL_INT: case GL_FLOAT: return 4;
    default: return 0;
    }
}

static int check_upload(GLenum target, GLint level, GLenum format, GLenum type)
{
    if (format == GL_DEPTH_STENCIL_EXT && packed_caps()) {  /* (D10b: packed depth-stencil, GL_UNSIGNED_INT_24_8) */
        if ((target != GL_TEXTURE_2D && !(target == GL_TEXTURE_RECTANGLE_ARB && rect_caps())) ||
            type != GL_UNSIGNED_INT_24_8_EXT) {
            dgl_gl_error(GL_INVALID_ENUM);
            return 0;
        }
    } else if (format == GL_DEPTH_COMPONENT && depth_caps()) {  /* (D10: depth textures, 2D only, as the extension) */
        if ((target != GL_TEXTURE_2D && !(target == GL_TEXTURE_RECTANGLE_ARB && rect_caps())) ||
            !depth_type_bytes(type)) {
            dgl_gl_error(GL_INVALID_ENUM);
            return 0;
        }
    } else if (!dgl_tex_target_ok(target) || !dgl_format_bytes(format)) {
        dgl_gl_error(GL_INVALID_ENUM);
        return 0;
    } else if (type != GL_UNSIGNED_BYTE && !dgl_px_upload_ok(format, type))
        return 0;                               /* (GL 1.2's packed types with their formats: pixpack.c) */
    if (level < 0 || level >= DGL_MAX_LEVELS || (target == GL_TEXTURE_RECTANGLE_ARB && level != 0)) {
        dgl_gl_error(GL_INVALID_VALUE);
        return 0;
    }
    return 1;
}

/* Copy client rows (with GL_UNPACK_ALIGNMENT) into RGBA8 (a packed type's: pixpack.c). */
static void unpack(GLenum format, GLenum type, const void *pixels, int w, int h, unsigned char *dst, int dst_stride,
                   int ifc)
{
    int bytes = dgl_format_bytes(format), y;
    int stride = (w * bytes + dgl_gl.unpack_align - 1) / dgl_gl.unpack_align * dgl_gl.unpack_align;
    if (type != GL_UNSIGNED_BYTE) {
        dgl_px_unpack_rows(format, type, pixels, w, h, dst, dst_stride, ifc);
        return;
    }
    for (y = 0; y < h; y++) {
        unsigned char *d = dst + (size_t)y * dst_stride;
        if ((y & 15) == 15)
            dgl_yield_maybe(0);
        dgl_to_rgba(format, (const unsigned char *)pixels + (size_t)y * stride, w, d);
        dgl_apply_ifmt(ifc, d, w);
    }
}

/* A sub-image's texels (unpacked into tmp, w by h) into the level, and the rectangle cut down to those that
 * changed: in each row the first and last texel that differ, then the box round them (GLQuake re-sends 128-texel
 * lightmap rows when one surface's patch of ~18 changed: a back end that writes texels into place one by one
 * converts and writes a sixth as many). *w = 0 when nothing changed. */
static void narrow_rect(dgl_level *L, const uint32_t *tmp, GLint *x, GLint *y, GLsizei *w, GLsizei *h)
{
    int r, x0 = *w, x1 = -1, y0 = -1, y1 = -1;
    for (r = 0; r < *h; r++) {
        uint32_t *d = (uint32_t *)(L->rgba + ((size_t)(*y + r) * L->w + *x) * 4);
        const uint32_t *s = tmp + (size_t)r * *w;
        int a = 0, b = *w - 1;
        while (a <= b && d[a] == s[a])
            a++;
        if (a > b)
            continue;                           /* (the row as it was) */
        while (d[b] == s[b])
            b--;
        memcpy(d + a, s + a, (size_t)(b - a + 1) * 4);
        if (a < x0) x0 = a;
        if (b > x1) x1 = b;
        if (y0 < 0) y0 = r;
        y1 = r;
    }
    if (y0 < 0) {
        *w = 0;
        return;
    }
    *x += x0, *y += y0, *w = x1 - x0 + 1, *h = y1 - y0 + 1;
}

/* (D10b) client GL_DEPTH_STENCIL_EXT / GL_UNSIGNED_INT_24_8_EXT texels: 24-bit depths widened to the level's 32-bit
 * form (as unpack_depth widens 24 bits), the stencil bytes beside */
static void unpack_ds(const void *pixels, int w, int h, uint32_t *dst, unsigned char *stc, int dst_stride)
{
    int stride = (w * 4 + dgl_gl.unpack_align - 1) / dgl_gl.unpack_align * dgl_gl.unpack_align, y, x;
    for (y = 0; y < h; y++) {
        const uint32_t *s = (const uint32_t *)((const unsigned char *)pixels + (size_t)y * stride);
        for (x = 0; x < w; x++) {
            const uint32_t d = s[x] >> 8;
            dst[(size_t)y * dst_stride + x] = d << 8 | d >> 16;
            stc[(size_t)y * dst_stride + x] = (unsigned char)s[x];
        }
    }
}

/* Client depths (GL_DEPTH_COMPONENT of any of GL's integer types or GL_FLOAT; integers normalised as GL converts
 * them) into a depth level's 32-bit form, rounded to bits (dgl_depth_bits) and widened again so that 0 and the most
 * stay 0 and 2^32-1: what OSMesa keeps of a DEPTH_COMPONENT24 texture, to within 2^-24. */
static void unpack_depth(GLenum type, const void *pixels, int w, int h, uint32_t *dst, int dst_stride, int bits)
{
    int b = depth_type_bytes(type), y, x;
    int stride = (w * b + dgl_gl.unpack_align - 1) / dgl_gl.unpack_align * dgl_gl.unpack_align;
    double top = bits == 32 ? 4294967295.0 : (double)((1u << bits) - 1u);
    for (y = 0; y < h; y++) {
        const unsigned char *s = (const unsigned char *)pixels + (size_t)y * stride;
        uint32_t *d = dst + (size_t)y * dst_stride;
        for (x = 0; x < w; x++) {
            double v;
            uint32_t q;
            switch (type) {
            case GL_UNSIGNED_BYTE: v = s[x] / 255.0; break;
            case GL_BYTE: v = ((const signed char *)s)[x] / 127.0; break;
            case GL_UNSIGNED_SHORT: v = ((const uint16_t *)s)[x] / 65535.0; break;
            case GL_SHORT: v = ((const int16_t *)s)[x] / 32767.0; break;
            case GL_UNSIGNED_INT: v = ((const uint32_t *)s)[x] / 4294967295.0; break;
            case GL_INT: v = ((const int32_t *)s)[x] / 2147483647.0; break;
            default: v = ((const float *)s)[x]; break;
            }
            v = v < 0 ? 0 : v > 1 ? 1 : v;
            q = (uint32_t)(v * top + 0.5);
            d[x] = bits == 32 ? q : bits == 16 ? q * 0x10001u : q << 8 | q >> 16;
        }
    }
}

/* Copy client rows of 8-bit colour indices. */
static void unpack_idx(const void *pixels, int w, int h, unsigned char *dst, int dst_stride)
{
    int stride = (w + dgl_gl.unpack_align - 1) / dgl_gl.unpack_align * dgl_gl.unpack_align, y;
    for (y = 0; y < h; y++)
        memcpy(dst + (size_t)y * dst_stride, (const unsigned char *)pixels + (size_t)y * stride, (size_t)w);
}

void APIENTRY glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei w, GLsizei h,
                           GLint border, GLenum format, GLenum type, const GLvoid *pixels)
{
    dgl_texture *t;
    dgl_level *L;
    dgl_caps caps;
    int max, ifc = dgl_ifmt_class(internalformat);
    FT_START();
    PROF_SCOPE(PROF_D_TEX);
    DGL_GPU_QUIET();                            /* (the texels into the shadow copy: the CPU's work) */
    dgl_get_caps(&caps);
    max = caps.max_texture_size;
    if (!check_upload(target, level, format, type))
        return;
    if (ifc < 0 || border != 0 || w < 0 || h < 0 ||
        ((!is_pow2(w) || !is_pow2(h)) && target != GL_TEXTURE_RECTANGLE_ARB && !npot_caps()) || w > max || h > max ||
        (ifc == DGL_IF_DEPTH && !depth_caps())) {
        dgl_gl_error(GL_INVALID_VALUE);
        return;
    }
    if (is_packed(internalformat) && !packed_caps()) {
        dgl_gl_error(GL_INVALID_VALUE);
        return;
    }
    if (format == GL_DEPTH_STENCIL_EXT && ifc != DGL_IF_DEPTH) {
        dgl_gl_error(GL_INVALID_OPERATION);          /* (depth-stencil texels only into a packed texture) */
        return;
    }
    if (ifc == DGL_IF_DEPTH && format != GL_DEPTH_COMPONENT && is_packed(internalformat) == (format == GL_DEPTH_STENCIL_EXT))
        format = GL_DEPTH_COMPONENT;            /* (D10b: DEPTH_STENCIL into a packed one: depths, stencil beside) */
    if ((ifc == DGL_IF_DEPTH) != (format == GL_DEPTH_COMPONENT) ||
        (format == GL_DEPTH_COMPONENT && (type == GL_UNSIGNED_INT_24_8_EXT) != is_packed(internalformat))) {
        dgl_gl_error(GL_INVALID_OPERATION);          /* (depths only into depth textures, and back) */
        return;
    }
    if ((ifc == DGL_IF_INDEX) != (format == GL_COLOR_INDEX)) {
        dgl_gl_error(GL_INVALID_OPERATION);          /* indices only into COLOR_INDEX textures (no pixel maps) */
        return;
    }
    if (face_of(target) >= 0 && (w != h || ifc == DGL_IF_INDEX)) {
        dgl_gl_error(GL_INVALID_VALUE);              /* (a cube map's faces are square; no paletted cube maps) */
        return;
    }
    {
        int face;
        t = target_texture(target, 1, &face);
        if (!t) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
        L = DGL_FACE_LEVEL(t, face, level);
    }
    if (dgl_be->tex_change)
        dgl_be->tex_change(t);
    shadow_sub(L);
    free(L->rgba);
    free(L->px);
    free(L->idx);
    free(L->comp);
    free(L->stc);
    L->rgba = L->px = L->idx = L->comp = L->stc = NULL;
    L->st = DGL_ST_RGBA8;
    L->comp_size = 0;
    if (ifc == DGL_IF_INDEX)
        L->idx = (unsigned char *)calloc((size_t)w * h, 1);
    else
        L->rgba = (unsigned char *)calloc((size_t)w * h, 4);
    if (is_packed(internalformat) && L->rgba && !(L->stc = (unsigned char *)calloc((size_t)(w ? w : 1) * (h ? h : 1), 1))) {
        free(L->rgba);
        L->rgba = NULL;
    }
    if (!DGL_LEVEL_DEFINED(L)) { L->w = L->h = 0; dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    L->w = w; L->h = h;
    L->ifc = ifc;
    L->ifmt = internalformat;
    if (L->idx) {
        if (pixels)
            unpack_idx(pixels, w, h, L->idx, w);
    } else if (ifc == DGL_IF_DEPTH) {               /* (D10: 32-bit depths, never held smaller) */
        if (pixels && L->stc)
            unpack_ds(pixels, w, h, (uint32_t *)L->rgba, L->stc, w);
        else if (pixels)
            unpack_depth(type, pixels, w, h, (uint32_t *)L->rgba, w, dgl_depth_bits(internalformat));
    } else {
        if (pixels)
            unpack(format, type, pixels, w, h, L->rgba, w * 4, ifc);
        else
            dgl_apply_ifmt(ifc, L->rgba, (long)w * h);   /* undefined texels: at least the right class */
        dgl_level_compact(L);                       /* (held as the back end allows: texstore.c) */
    }
    shadow_add(L);
    shadow_loads++;
    t->dirty = 1;
    dgl_fbo_tex_changed(t);                     /* (D10: an attachment's image may be this level) */
    dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
    FT_END();
}

void APIENTRY glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum format,
                              GLenum type, const GLvoid *pixels)
{
    dgl_texture *t;
    dgl_level *L;
    FT_START();
    PROF_SCOPE(PROF_D_TEX);
    DGL_GPU_QUIET();                            /* (the texels into the shadow copy; the engine only if it loads them) */
    if (!check_upload(target, level, format, type))
        return;
    if (format == GL_DEPTH_COMPONENT || format == GL_DEPTH_STENCIL_EXT) {   /* (D10: a depth texture's rectangle) */
        int face;
        t = target_texture(target, 0, &face);
        L = t ? &t->level[level] : NULL;
        if (!L || !L->rgba || L->ifc != DGL_IF_DEPTH || (format == GL_DEPTH_STENCIL_EXT) != (L->stc != NULL)) {
            dgl_gl_error(GL_INVALID_OPERATION);
            return;
        }
        if (x < 0 || y < 0 || w < 0 || h < 0 || x + w > L->w || y + h > L->h) {
            dgl_gl_error(GL_INVALID_VALUE);
            return;
        }
        if (w && h) {
            if (dgl_be->tex_change)
                dgl_be->tex_change(t);
            if (L->stc)
                unpack_ds(pixels, w, h, (uint32_t *)L->rgba + (size_t)y * L->w + x, L->stc + (size_t)y * L->w + x, L->w);
            else
                unpack_depth(type, pixels, w, h, (uint32_t *)L->rgba + (size_t)y * L->w + x, L->w, dgl_depth_bits(L->ifmt));
            t->dirty = 1;
            dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
        }
        FT_END();
        return;
    }
    {
        int face;
        t = target_texture(target, 0, &face);
        L = t && (!face || t->faces) ? DGL_FACE_LEVEL(t, face, level) : NULL;
        if (face && L) {                        /* (a cube face: the back end makes its copy again) */
            if (x < 0 || y < 0 || w < 0 || h < 0 || x + w > L->w || y + h > L->h || !DGL_LEVEL_DEFINED(L) || L->idx) {
                dgl_gl_error(!DGL_LEVEL_DEFINED(L) || L->idx ? GL_INVALID_OPERATION : GL_INVALID_VALUE);
                return;
            }
            if (dgl_be->tex_change)
                dgl_be->tex_change(t);
            free(L->comp);
            L->comp = NULL;
            L->comp_size = 0;
            shadow_sub(L);
            if (dgl_level_uncompact(L) != 0) {
                shadow_add(L);
                dgl_gl_error(GL_OUT_OF_MEMORY);
                return;
            }
            unpack(format, type, pixels, w, h, L->rgba + ((size_t)y * L->w + x) * 4, L->w * 4, L->ifc);
            dgl_level_compact(L);
            shadow_add(L);
            t->dirty = 1;
            dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
            FT_END();
            return;
        }
    }
    if (!L || !DGL_LEVEL_DEFINED(L) || (L->idx != NULL) != (format == GL_COLOR_INDEX)) {
        dgl_gl_error(GL_INVALID_OPERATION);
        return;
    }
    if (x < 0 || y < 0 || w < 0 || h < 0 || x + w > L->w || y + h > L->h) {
        dgl_gl_error(GL_INVALID_VALUE);
        return;
    }
    if (w && h && dgl_be->tex_change)
        dgl_be->tex_change(t);
    if (w && h && L->comp) {                    /* (the blocks no longer the texels: compressed no longer) */
        free(L->comp);
        L->comp = NULL;
        L->comp_size = 0;
    }
    {
        static uint32_t *tmp;
        static size_t tmp_n;
        dgl_caps caps;
        size_t n = (size_t)w * (size_t)h;
        dgl_get_caps(&caps);
        if ((caps.sub_narrow || L->px) && !L->idx && n > tmp_n && n <= 262144) {
            uint32_t *p = (uint32_t *)realloc(tmp, n * 4);
            if (p)
                tmp = p, tmp_n = n;
        }
        if (L->idx)
            unpack_idx(pixels, w, h, L->idx + (size_t)y * L->w + x, L->w);
        else if (L->px && n) {
            /* (a level held smaller: the texels unpacked, then into its form, narrowed as below) */
            unsigned char *buf = n <= tmp_n ? (unsigned char *)tmp : (unsigned char *)malloc(n * 4);
            int box[4];
            if (!buf) {
                dgl_gl_error(GL_OUT_OF_MEMORY);
                return;
            }
            unpack(format, type, pixels, w, h, buf, w * 4, L->ifc);
            shadow_sub(L);
            dgl_level_store_rows(L, buf, x, y, w, h, caps.sub_narrow && !t->dirty, box);
            shadow_add(L);
            if (buf != (unsigned char *)tmp)
                free(buf);
            if (box[2] < box[0]) {
                FT_END();
                return;                         /* (every texel as it was) */
            }
            x = box[0], y = box[1], w = box[2] - box[0] + 1, h = box[3] - box[1] + 1;
        } else if (caps.sub_narrow && n && n <= tmp_n && !t->dirty) {
            unpack(format, type, pixels, w, h, (unsigned char *)tmp, w * 4, L->ifc);
            narrow_rect(L, tmp, &x, &y, &w, &h);
            if (!w) {
                FT_END();
                return;                         /* (every texel as it was: nothing to tell the back end) */
            }
        } else {
            unpack(format, type, pixels, w, h, L->rgba + ((size_t)y * L->w + x) * 4, L->w * 4, L->ifc);
        }
    }
    if (w && h && !dgl_be->tex_sub(t, level, x, y, w, h)) {
        dgl_texc.sub_full++;
        t->dirty = 1;
        dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
    } else if (w && h) {
        /* Written in place: the G400's texture cache keeps the texels it
         * read before (engine or CPU writes alike) until the texture
         * registers are written again, so the next draw re-emits them
         * (bench-g400, G4EXP E6; docs/silicon-experiments.md). */
        dgl_gl.dirty |= DGL_DIRTY_TEXTURE;
    }
    FT_END();
}

