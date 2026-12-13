/* raster.c - state-setting entry points (PRD §6.1/6.2). Each records state
 * and marks the dirty group it affects; nothing touches the hardware until
 * a draw or clear validates it (FR-ST-1). */
#include "gl_state.h"

static int *cap_flag(GLenum cap)
{
    switch (cap) {
    case GL_DEPTH_TEST:   return &dgl_gl.depth_test;
    case GL_CULL_FACE:    return &dgl_gl.cull_face;
    case GL_BLEND:        return &dgl_gl.blend;
    case GL_ALPHA_TEST:   return &dgl_gl.alpha_test;
    case GL_FOG:          return &dgl_gl.fog;
    case GL_SCISSOR_TEST: return &dgl_gl.scissor_test;
    case GL_TEXTURE_2D:   return dgl_gl.active_unit ? &dgl_gl.texture_2d1 : &dgl_gl.texture_2d;
    case GL_TEXTURE_CUBE_MAP_ARB: return &dgl_gl.texture_cube[dgl_gl.active_unit];
    case GL_TEXTURE_RECTANGLE_ARB: return &dgl_gl.texture_rect[dgl_gl.active_unit];   /* (D10b) */
    case GL_DITHER:       return &dgl_gl.dither;
    case GL_MULTISAMPLE_ARB: return &dgl_gl.multisample;
    case GL_SAMPLE_ALPHA_TO_COVERAGE_ARB: return &dgl_gl.sample_a2c;
    case GL_SAMPLE_ALPHA_TO_ONE_ARB: return &dgl_gl.sample_a2one;
    case GL_SAMPLE_COVERAGE_ARB: return &dgl_gl.sample_coverage;
    case GL_POLYGON_OFFSET_FILL: return &dgl_gl.offset_fill;
    case GL_STENCIL_TEST: return &dgl_gl.stencil_test;
    case GL_SHARED_TEXTURE_PALETTE_EXT: return &dgl_gl.shared_palette;
    case GL_LIGHTING:     return &dgl_gl.lighting;
    case GL_COLOR_MATERIAL: return &dgl_gl.color_material;
    case GL_NORMALIZE:    return &dgl_gl.normalize;
    case GL_RESCALE_NORMAL_EXT: return &dgl_gl.rescale_normal;
    case GL_LIGHT0: case GL_LIGHT1: case GL_LIGHT2: case GL_LIGHT3: case GL_LIGHT4: case GL_LIGHT5: case GL_LIGHT6:
    case GL_LIGHT7:       return &dgl_gl.light[cap - GL_LIGHT0].enabled;
    /* D7-D9: only where offered */
    case GL_VERTEX_PROGRAM_ARB: return dgl_gl.ext_d79 & DGL_X_VP ? &dgl_gl.vp_enabled : 0;
    case GL_VERTEX_PROGRAM_POINT_SIZE_ARB: return dgl_gl.ext_d79 & DGL_X_VP ? &dgl_gl.vp_point_size : 0;
    case GL_VERTEX_PROGRAM_TWO_SIDE_ARB: return dgl_gl.ext_d79 & DGL_X_VP ? &dgl_gl.vp_two_side : 0;
    case GL_FRAGMENT_PROGRAM_ARB: return dgl_gl.ext_d79 & DGL_X_FP ? &dgl_gl.fp_enabled : 0;
    case GL_POINT_SPRITE_ARB: return dgl_gl.ext_d79 & DGL_X_SPRITE ? &dgl_gl.point_sprite : 0;
    case GL_STENCIL_TEST_TWO_SIDE_EXT: return dgl_gl.ext_d79 & DGL_X_TWOSIDE ? &dgl_gl.stencil_two_side : 0;
    default:              return 0;
    }
}

/* The groups a capability feeds (fe.md F1: a dirty target has the Matrox
 * emitter write every register group again, so only the scissor marks it). */
static unsigned cap_dirty(GLenum cap)
{
    switch (cap) {
    case GL_SCISSOR_TEST: return DGL_DIRTY_TARGET;
    case GL_TEXTURE_2D: case GL_TEXTURE_CUBE_MAP_ARB:
    case GL_SHARED_TEXTURE_PALETTE_EXT: return DGL_DIRTY_TEXTURE | DGL_DIRTY_RASTER;
    case GL_FOG:          return DGL_DIRTY_FOG | DGL_DIRTY_TEXTURE | DGL_DIRTY_RASTER;   /* (a white texel when untextured) */
    case GL_DEPTH_TEST: case GL_CULL_FACE: case GL_BLEND: case GL_ALPHA_TEST: case GL_DITHER:
    case GL_POLYGON_OFFSET_FILL: case GL_STENCIL_TEST: case GL_MULTISAMPLE_ARB: case GL_SAMPLE_ALPHA_TO_COVERAGE_ARB:
    case GL_SAMPLE_ALPHA_TO_ONE_ARB: case GL_SAMPLE_COVERAGE_ARB:
        return DGL_DIRTY_RASTER;
    case GL_FRAGMENT_PROGRAM_ARB: return DGL_DIRTY_RASTER | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG;
    case GL_VERTEX_PROGRAM_ARB: case GL_POINT_SPRITE_ARB: case GL_STENCIL_TEST_TWO_SIDE_EXT: return DGL_DIRTY_RASTER;
    case GL_VERTEX_PROGRAM_POINT_SIZE_ARB: case GL_VERTEX_PROGRAM_TWO_SIDE_ARB: return 0;
    case GL_LIGHTING: case GL_COLOR_MATERIAL: case GL_NORMALIZE: case GL_RESCALE_NORMAL_EXT: case GL_LIGHT0:
    case GL_LIGHT1: case GL_LIGHT2: case GL_LIGHT3: case GL_LIGHT4: case GL_LIGHT5: case GL_LIGHT6: case GL_LIGHT7:
        return 0;                       /* (the vertices' colours only: light.c, each draw) */
    default:              return DGL_DIRTY_RASTER | DGL_DIRTY_TARGET | DGL_DIRTY_TEXTURE | DGL_DIRTY_FOG;
    }
}

/* The enables kept as bits: clip planes, and the active unit's texture-coordinate generation. */
static unsigned *cap_bits(GLenum cap, unsigned *bit)
{
    if (cap >= GL_CLIP_PLANE0 && cap <= GL_CLIP_PLANE5) {
        *bit = 1u << (cap - GL_CLIP_PLANE0);
        return &dgl_gl.clip_enabled;
    }
    if (cap == GL_TEXTURE_GEN_S || cap == GL_TEXTURE_GEN_T || cap == GL_TEXTURE_GEN_R || cap == GL_TEXTURE_GEN_Q) {
        *bit = 1u << (cap == GL_TEXTURE_GEN_S ? 0 : cap == GL_TEXTURE_GEN_T ? 1 : cap == GL_TEXTURE_GEN_R ? 2 : 3);
        return &dgl_gl.texgen_on[dgl_gl.active_unit];
    }
    return NULL;
}

/* The fixed function's per-unit enables: GL_INVALID_OPERATION on a program's unit (D8) */
static int unit_cap(GLenum cap)
{
    return cap == GL_TEXTURE_2D || cap == GL_TEXTURE_CUBE_MAP_ARB || (cap >= GL_TEXTURE_GEN_S && cap <= GL_TEXTURE_GEN_Q);
}

static void set_cap(GLenum cap, int on)
{
    unsigned bit, *bits;
    int *f;
    if (unit_cap(cap) && !dgl_ff_unit())
        return;
    bits = cap_bits(cap, &bit);
    f = cap_flag(cap);
    if (bits) {
        *bits = on ? *bits | bit : *bits & ~bit;
        return;
    }
    if (!f) {
        switch (cap) {                                       /* accepted and ignored (PRD §2.2) */
        case GL_POINT_SMOOTH: case GL_LINE_SMOOTH: case GL_POLYGON_SMOOTH:
        case GL_LINE_STIPPLE: case GL_POLYGON_STIPPLE: case GL_POLYGON_OFFSET_POINT: case GL_POLYGON_OFFSET_LINE:
        case GL_TEXTURE_1D:
            break;
        default:
            dgl_gl_error(GL_INVALID_ENUM);
        }
        return;
    }
    if (*f != on) {
        *f = on;
        dgl_gl.dirty |= cap_dirty(cap);
        if (cap == GL_COLOR_MATERIAL && on)
            dgl_color_material_apply();         /* (the current colour is the tracked parameters' from now) */
        if (cap == GL_TEXTURE_CUBE_MAP_ARB && on)
            dgl_gl.texr_used = 1;               /* (vertices carry r from now on) */
        if (cap == GL_TEXTURE_CUBE_MAP_ARB || cap == GL_TEXTURE_RECTANGLE_ARB)
            dgl_prog_route_update();            /* (D10b: the back end may draw them by progdraw.c) */
        if (cap == GL_VERTEX_PROGRAM_ARB || cap == GL_FRAGMENT_PROGRAM_ARB) {
            dgl_progs_on = (dgl_gl.vp_enabled ? 1 : 0) | (dgl_gl.fp_enabled ? 2 : 0);
            dgl_imm_keep_now();
        }
        if (cap == GL_FOG || cap == GL_VERTEX_PROGRAM_ARB)
            dgl_fogc_update();                  /* (GL_EXT_fog_coord: whether the vertices' coordinates fog) */
    }
}

void APIENTRY glEnable(GLenum cap) { set_cap(cap, 1); }
void APIENTRY glDisable(GLenum cap) { set_cap(cap, 0); }

GLboolean APIENTRY glIsEnabled(GLenum cap)
{
    unsigned bit, *bits;
    int *f;
    if (unit_cap(cap) && !dgl_ff_unit())
        return GL_FALSE;
    bits = cap_bits(cap, &bit);
    f = cap_flag(cap);
    if (bits)
        return (GLboolean)((*bits & bit) != 0);
    if (f)
        return (GLboolean)(*f != 0);
    switch (cap) {
    case GL_VERTEX_ARRAY:        return (GLboolean)dgl_gl.va.enabled;
    case GL_COLOR_ARRAY:         return (GLboolean)dgl_gl.ca.enabled;
    case GL_TEXTURE_COORD_ARRAY: return (GLboolean)dgl_tc_array(dgl_gl.client_unit)->enabled;
    case GL_NORMAL_ARRAY:        return (GLboolean)dgl_gl.na.enabled;
    case GL_FOG_COORDINATE_ARRAY_EXT:           /* (GL_EXT_fog_coord, where offered) */
        if (dgl_gl.ext_fogc)
            return (GLboolean)dgl_gl.fca.enabled;
        dgl_gl_error(GL_INVALID_ENUM);
        return GL_FALSE;
    case GL_POINT_SMOOTH: case GL_LINE_SMOOTH: case GL_POLYGON_SMOOTH:
    case GL_LINE_STIPPLE: case GL_POLYGON_STIPPLE: case GL_POLYGON_OFFSET_POINT: case GL_POLYGON_OFFSET_LINE:
    case GL_TEXTURE_1D:
        return GL_FALSE;
    default: dgl_gl_error(GL_INVALID_ENUM); return GL_FALSE;
    }
}

static int is_func(GLenum f) { return f >= GL_NEVER && f <= GL_ALWAYS; }

void APIENTRY glDepthFunc(GLenum func)
{
    if (!is_func(func)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (dgl_gl.depth_func == func)
        return;                         /* (as it was: no group to validate again; Polymost sets state before each draw) */
    dgl_gl.depth_func = func;
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

void APIENTRY glDepthMask(GLboolean flag)
{
    if (dgl_gl.depth_mask == (flag != 0))
        return;
    dgl_gl.depth_mask = flag != 0;
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

void APIENTRY glAlphaFunc(GLenum func, GLfloat ref)
{
    if (!is_func(func)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    ref = ref < 0 ? 0 : ref > 1 ? 1 : ref;
    if (dgl_gl.alpha_func == func && dgl_gl.alpha_ref == ref)
        return;
    dgl_gl.alpha_func = func;
    dgl_gl.alpha_ref = ref;
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

/* The alpha test a back end whose card has one draws (docs/backend-interface.md, "Alpha-0 fragments"). With
 * GL_SRC_ALPHA blending against GL_ONE_MINUS_SRC_ALPHA or GL_ONE, a fragment of alpha 0 leaves the colour buffer as it
 * was by GL's rules; a card that dithers every blended pixel at 16 bits re-quantises the destination there instead (a
 * G400: about +4 in red and green over a transparent quad's whole rectangle). Where discarding such a fragment loses
 * nothing else it does (no depth written, no stencil written, no query counting), GL_GREATER 0 discards it: the same
 * pixels by GL's rules, without the shift. The application's own test, while it is on, as it is. Every input marks
 * the raster group (DGL_DIRTY_RASTER: the setters, query.c), so a back end asks in that group's validation, not each
 * draw. (Cold: placed after all code, moving no hot function.) */
int dgl_query_active;

static inline int stencil_keeps(GLenum fail, GLenum zfail, GLenum zpass, GLuint writemask)
{
    return !(writemask & 255u) || (fail == GL_KEEP && zfail == GL_KEEP && zpass == GL_KEEP);
}

DGL_COLD int dgl_alpha_test_eff(GLenum *func, GLfloat *ref)
{
    if ((!dgl_gl.alpha_test || dgl_gl.alpha_func == GL_ALWAYS) && dgl_gl.blend &&
        dgl_gl.blend_src == GL_SRC_ALPHA &&
        (dgl_gl.blend_dst == GL_ONE_MINUS_SRC_ALPHA || dgl_gl.blend_dst == GL_ONE) &&
        !(dgl_gl.depth_test && dgl_gl.depth_mask) && !dgl_query_active &&
        !(dgl_gl.multisample && dgl_gl.sample_a2one) &&
        (!dgl_gl.stencil_test ||
         (stencil_keeps(dgl_gl.stencil_fail, dgl_gl.stencil_zfail, dgl_gl.stencil_zpass, dgl_gl.stencil_writemask) &&
          stencil_keeps(dgl_gl.stencil_bfail, dgl_gl.stencil_bzfail, dgl_gl.stencil_bzpass,
                        dgl_gl.stencil_bwritemask) &&
          (!dgl_gl.stencil_two_side || stencil_keeps(dgl_gl.stencil_efail, dgl_gl.stencil_ezfail, dgl_gl.stencil_ezpass,
                                                     dgl_gl.stencil_ewritemask))))) {
        *func = GL_GREATER, *ref = 0.0f;
        return 1;
    }
    *func = dgl_gl.alpha_func, *ref = dgl_gl.alpha_ref;
    return dgl_gl.alpha_test;
}

void APIENTRY glBlendFunc(GLenum s, GLenum d)
{
    /* GL 1.1: SRC_COLOR factors are destination-only, DST_COLOR and
     * SRC_ALPHA_SATURATE source-only. */
    int s_ok = s == GL_ZERO || s == GL_ONE || s == GL_DST_COLOR || s == GL_ONE_MINUS_DST_COLOR ||
               (s >= GL_SRC_ALPHA && s <= GL_ONE_MINUS_DST_ALPHA) || s == GL_SRC_ALPHA_SATURATE;
    int d_ok = d == GL_ZERO || d == GL_ONE || d == GL_SRC_COLOR || d == GL_ONE_MINUS_SRC_COLOR ||
               (d >= GL_SRC_ALPHA && d <= GL_ONE_MINUS_DST_ALPHA);
    if (!s_ok || !d_ok) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (dgl_gl.blend_src == s && dgl_gl.blend_dst == d)
        return;
    dgl_gl.blend_src = s;
    dgl_gl.blend_dst = d;
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

void APIENTRY glCullFace(GLenum mode)
{
    if (mode != GL_FRONT && mode != GL_BACK && mode != GL_FRONT_AND_BACK) { dgl_gl_error(GL_INVALID_ENUM); return; }
    dgl_gl.cull_mode = mode;
}

void APIENTRY glFrontFace(GLenum mode)
{
    if (mode != GL_CW && mode != GL_CCW) { dgl_gl_error(GL_INVALID_ENUM); return; }
    dgl_gl.front_face = mode;
}

void APIENTRY glShadeModel(GLenum mode)
{
    if (mode != GL_FLAT && mode != GL_SMOOTH) { dgl_gl_error(GL_INVALID_ENUM); return; }
    dgl_gl.shade_model = mode;
}

void APIENTRY glPolygonMode(GLenum face, GLenum mode)
{
    if ((face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) ||
        (mode != GL_POINT && mode != GL_LINE && mode != GL_FILL)) {
        dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    dgl_gl.polygon_mode = mode;          /* fill only (PRD §6.2); others recorded */
}

void APIENTRY glColorMask(GLboolean r, GLboolean g, GLboolean b, GLboolean a)
{
    if (dgl_gl.color_mask[0] == r && dgl_gl.color_mask[1] == g && dgl_gl.color_mask[2] == b && dgl_gl.color_mask[3] == a)
        return;
    dgl_gl.color_mask[0] = r; dgl_gl.color_mask[1] = g; dgl_gl.color_mask[2] = b; dgl_gl.color_mask[3] = a;
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

void APIENTRY glViewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    if (w < 0 || h < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    if (x == dgl_gl.viewport[0] && y == dgl_gl.viewport[1] && w == dgl_gl.viewport[2] && h == dgl_gl.viewport[3])
        return;
    dgl_gl.viewport[0] = x; dgl_gl.viewport[1] = y; dgl_gl.viewport[2] = w; dgl_gl.viewport[3] = h;
    dgl_gl.dirty |= DGL_DIRTY_CLIP;
}

void APIENTRY glScissor(GLint x, GLint y, GLsizei w, GLsizei h)
{
    if (w < 0 || h < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    dgl_gl.scissor[0] = x; dgl_gl.scissor[1] = y; dgl_gl.scissor[2] = w; dgl_gl.scissor[3] = h;
    dgl_gl.dirty |= DGL_DIRTY_TARGET;
}

static float clampf(float v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

void APIENTRY glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    dgl_gl.clear_color[0] = clampf(r); dgl_gl.clear_color[1] = clampf(g);
    dgl_gl.clear_color[2] = clampf(b); dgl_gl.clear_color[3] = clampf(a);
}

/* (The clamps' tests the other way round and quiet (as DGL_NGE0): a NaN is 0 here, not kept. A NaN depth range made
 * every vertex's window z NaN, on every back end; docs/backend-interface.md, "Non-finite vertices".) */
void APIENTRY glClearDepth(GLclampd d) { dgl_gl.clear_depth = __builtin_isgreaterequal(d, 0) ? (d <= 1 ? d : 1) : 0; }

void APIENTRY glDepthRange(GLclampd n, GLclampd f)
{
    dgl_gl.depth_near = __builtin_isgreaterequal(n, 0) ? (n <= 1 ? n : 1) : 0;
    dgl_gl.depth_far = __builtin_isgreaterequal(f, 0) ? (f <= 1 ? f : 1) : 0;
}

void APIENTRY glHint(GLenum target, GLenum mode)
{
    if (mode != GL_DONT_CARE && mode != GL_FASTEST && mode != GL_NICEST) { dgl_gl_error(GL_INVALID_ENUM); return; }
    switch (target) {
    case GL_PERSPECTIVE_CORRECTION_HINT: dgl_gl.hint_perspective = mode; break;
    case GL_FOG_HINT: dgl_gl.hint_fog = mode; break;
    case GL_POINT_SMOOTH_HINT: case GL_LINE_SMOOTH_HINT: case GL_POLYGON_SMOOTH_HINT: break;
    case GL_TEXTURE_COMPRESSION_HINT_ARB: break;     /* (compressed blocks decoded; nothing compressed) */
    default: dgl_gl_error(GL_INVALID_ENUM);
    }
}

void APIENTRY glPixelStorei(GLenum pname, GLint param)
{
    if (param != 1 && param != 2 && param != 4 && param != 8) { dgl_gl_error(GL_INVALID_VALUE); return; }
    if (pname == GL_PACK_ALIGNMENT) dgl_gl.pack_align = param;
    else if (pname == GL_UNPACK_ALIGNMENT) dgl_gl.unpack_align = param;
    else dgl_gl_error(GL_INVALID_ENUM);
}

/* ---- Fog (the factor is computed per vertex, PRD §7) ---------------------- */
static void fog_param(GLenum pname, const GLfloat *v)
{
    switch (pname) {                    /* (a value as it was changes nothing: no group to validate again) */
    case GL_FOG_MODE:    if ((GLfloat)dgl_gl.fog_mode == v[0]) return; break;
    case GL_FOG_DENSITY: if (dgl_gl.fog_density == v[0]) return; break;
    case GL_FOG_START:   if (dgl_gl.fog_start == v[0]) return; break;
    case GL_FOG_END:     if (dgl_gl.fog_end == v[0]) return; break;
    case GL_FOG_COLOR:
        if (dgl_gl.fog_color[0] == clampf(v[0]) && dgl_gl.fog_color[1] == clampf(v[1]) &&
            dgl_gl.fog_color[2] == clampf(v[2]) && dgl_gl.fog_color[3] == clampf(v[3]))
            return;
        break;
    }
    switch (pname) {
    case GL_FOG_MODE: {
        GLenum m = (GLenum)v[0];
        if (m != GL_LINEAR && m != GL_EXP && m != GL_EXP2) { dgl_gl_error(GL_INVALID_ENUM); return; }
        dgl_gl.fog_mode = m;
        break;
    }
    case GL_FOG_DENSITY:
        if (v[0] < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
        dgl_gl.fog_density = v[0];
        break;
    case GL_FOG_START: dgl_gl.fog_start = v[0]; break;
    case GL_FOG_END:   dgl_gl.fog_end = v[0]; break;
    case GL_FOG_COLOR:
        dgl_gl.fog_color[0] = clampf(v[0]); dgl_gl.fog_color[1] = clampf(v[1]);
        dgl_gl.fog_color[2] = clampf(v[2]); dgl_gl.fog_color[3] = clampf(v[3]);
        break;
    case GL_FOG_INDEX: break;
    case GL_FOG_COORDINATE_SOURCE_EXT:          /* (GL_EXT_fog_coord, where offered: fogcoord.c) */
        if (!dgl_fogc_source(v[0]))
            return;
        break;
    default: dgl_gl_error(GL_INVALID_ENUM); return;
    }
    dgl_gl.dirty |= DGL_DIRTY_FOG;
    DGL_CGEN_BUMP(DGL_CG_FOG);
}

void APIENTRY glFogf(GLenum pname, GLfloat param)
{
    if (pname == GL_FOG_COLOR) { dgl_gl_error(GL_INVALID_ENUM); return; }
    fog_param(pname, &param);
}

void APIENTRY glFogi(GLenum pname, GLint param)
{
    GLfloat f = (GLfloat)param;
    if (pname == GL_FOG_COLOR) { dgl_gl_error(GL_INVALID_ENUM); return; }
    fog_param(pname, &f);
}

void APIENTRY glFogfv(GLenum pname, const GLfloat *params) { fog_param(pname, params); }

void APIENTRY glFogiv(GLenum pname, const GLint *params)
{
    GLfloat f[4];
    int i;
    if (pname == GL_FOG_COLOR) {
        for (i = 0; i < 4; i++)          /* integer colours map [0, INT_MAX] to [0, 1] */
            f[i] = (GLfloat)((double)params[i] / 2147483647.0);
    } else
        f[0] = (GLfloat)params[0];
    fog_param(pname, f);
}

/* ---- Points, lines, polygon offset (GL 1.1) --------------------------------- */
/* (Sizes: NaN refused as a size <= 0 is; past 64, the largest GL_POINT_SIZE_RANGE and GL_LINE_WIDTH_RANGE give, 64:
 * an infinite one put the corners of a point's or line's quad at an infinity, sent to the card, and a huge finite one
 * (1e8) made the Matrox CPU setup split its quad in four some fourteen levels deep, a hang; docs/backend-interface.md,
 * "Non-finite vertices") */
#define SIZE_OF(s) ((s) <= 64.0f ? (s) : 64.0f)

void APIENTRY glPointSize(GLfloat size)
{
    if (!__builtin_isgreater(size, 0)) { dgl_gl_error(GL_INVALID_VALUE); return; }
    dgl_gl.point_size = SIZE_OF(size);
    DGL_CGEN_BUMP(DGL_CG_PROGRAM);              /* (state.point.size) */
}

void APIENTRY glLineWidth(GLfloat width)
{
    if (!__builtin_isgreater(width, 0)) { dgl_gl_error(GL_INVALID_VALUE); return; }
    dgl_gl.line_width = SIZE_OF(width);
}

/* Applied to filled polygons at setup (emit.c): factor x the triangle's
 * steepest depth slope plus units, in 16-bit depth-buffer steps. */
void APIENTRY glPolygonOffset(GLfloat factor, GLfloat units)
{
    /* (not finite: none, 0; an infinite factor made a flat triangle's offset infinity x 0, NaN, its window z NaN) */
    dgl_gl.offset_factor = factor - factor == 0 ? factor : 0.0f;
    dgl_gl.offset_units = units - units == 0 ? units : 0.0f;
}

/* ---- Stencil: accepted with no stencil buffer (0 bits) --------------------
 * GL: without a stencil buffer the test always passes and nothing is
 * written, so the state is only recorded for queries. */
static int is_stencil_op(GLenum op)
{
    return op == GL_KEEP || op == GL_ZERO || op == GL_REPLACE || op == GL_INCR || op == GL_DECR || op == GL_INVERT ||
           ((op == GL_INCR_WRAP_EXT || op == GL_DECR_WRAP_EXT) && (dgl_gl.ext_d79 & DGL_X_WRAP));
}

/* D9, GL_EXT_stencil_two_side: glStencilFunc, glStencilOp and glStencilMask set the active face's state (the back
 * face's after glActiveStencilFaceEXT(GL_BACK)); the test uses it while GL_STENCIL_TEST_TWO_SIDE_EXT is on */
static int back_active(void) { return dgl_gl.active_face && (dgl_gl.ext_d79 & DGL_X_TWOSIDE); }

void APIENTRY glStencilFunc(GLenum func, GLint ref, GLuint mask)
{
    if (!is_func(func)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (back_active()) {
        dgl_gl.stencil_efunc = func, dgl_gl.stencil_eref = ref, dgl_gl.stencil_emask = mask;
        dgl_gl.dirty |= DGL_DIRTY_RASTER;
        return;
    }
    dgl_gl.stencil_func = func;
    dgl_gl.stencil_ref = ref;
    dgl_gl.stencil_mask = mask;
    dgl_gl.stencil_bfunc = func, dgl_gl.stencil_bref = ref, dgl_gl.stencil_bmask = mask;     /* (ATI's back: both) */
    dgl_gl.dirty |= DGL_DIRTY_RASTER;   /* (before X5a.3 none of the three said so: a change alone was missed) */
}

void APIENTRY glStencilOp(GLenum fail, GLenum zfail, GLenum zpass)
{
    if (!is_stencil_op(fail) || !is_stencil_op(zfail) || !is_stencil_op(zpass)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (back_active()) {
        dgl_gl.stencil_efail = fail, dgl_gl.stencil_ezfail = zfail, dgl_gl.stencil_ezpass = zpass;
        dgl_gl.dirty |= DGL_DIRTY_RASTER;
        return;
    }
    dgl_gl.stencil_bfail = fail, dgl_gl.stencil_bzfail = zfail, dgl_gl.stencil_bzpass = zpass;
    dgl_gl.stencil_fail = fail;
    dgl_gl.stencil_zfail = zfail;
    dgl_gl.stencil_zpass = zpass;
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

void APIENTRY glStencilMask(GLuint mask)
{
    if (back_active())
        dgl_gl.stencil_ewritemask = mask;
    else
        dgl_gl.stencil_writemask = dgl_gl.stencil_bwritemask = mask;
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

void APIENTRY glActiveStencilFaceEXT(GLenum face)
{
    if (!(dgl_gl.ext_d79 & DGL_X_TWOSIDE) || (face != GL_FRONT && face != GL_BACK)) {
        dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    dgl_gl.active_face = face == GL_BACK;
}

/* GL_ATI_separate_stencil: the operations a face (or both), the functions both at once (one reference and mask) */
void APIENTRY glStencilOpSeparateATI(GLenum face, GLenum sfail, GLenum dpfail, GLenum dppass)
{
    if (!(dgl_gl.ext_d79 & DGL_X_SEPSTENCIL) || (face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) ||
        !is_stencil_op(sfail) || !is_stencil_op(dpfail) || !is_stencil_op(dppass)) {
        dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    if (face != GL_BACK)
        dgl_gl.stencil_fail = sfail, dgl_gl.stencil_zfail = dpfail, dgl_gl.stencil_zpass = dppass;
    if (face != GL_FRONT)
        dgl_gl.stencil_bfail = sfail, dgl_gl.stencil_bzfail = dpfail, dgl_gl.stencil_bzpass = dppass;
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

void APIENTRY glStencilFuncSeparateATI(GLenum frontfunc, GLenum backfunc, GLint ref, GLuint mask)
{
    if (!(dgl_gl.ext_d79 & DGL_X_SEPSTENCIL) || !is_func(frontfunc) || !is_func(backfunc)) {
        dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    dgl_gl.stencil_func = frontfunc, dgl_gl.stencil_bfunc = backfunc;
    dgl_gl.stencil_ref = dgl_gl.stencil_bref = ref;
    dgl_gl.stencil_mask = dgl_gl.stencil_bmask = mask;
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}

/* D9, GL_ARB_point_parameters (and the EXT's names): the size's clamp, the fade threshold, the attenuation */
static void point_param(GLenum pname, const GLfloat *v)
{
    if (!(dgl_gl.ext_d79 & DGL_X_SPRITE)) { dgl_gl_error(GL_INVALID_ENUM); return; }
    switch (pname) {
    /* (a NaN refused as a negative size is: quiet compares, DGL_NGE0's) */
    case GL_POINT_SIZE_MIN_ARB: if (DGL_NGE0(v[0])) goto bad; dgl_gl.point_min = v[0]; break;
    case GL_POINT_SIZE_MAX_ARB: if (DGL_NGE0(v[0])) goto bad; dgl_gl.point_max = v[0]; break;
    case GL_POINT_FADE_THRESHOLD_SIZE_ARB: if (DGL_NGE0(v[0])) goto bad; dgl_gl.point_fade = v[0]; break;
    case GL_POINT_DISTANCE_ATTENUATION_ARB:
        dgl_gl.point_att[0] = v[0], dgl_gl.point_att[1] = v[1], dgl_gl.point_att[2] = v[2];
        break;
    default: dgl_gl_error(GL_INVALID_ENUM); return;
    }
    DGL_CGEN_BUMP(DGL_CG_PROGRAM);              /* (state.point.*) */
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
    return;
bad:
    dgl_gl_error(GL_INVALID_VALUE);
}

void APIENTRY glPointParameterfARB(GLenum pname, GLfloat param)
{
    if (pname == GL_POINT_DISTANCE_ATTENUATION_ARB) { dgl_gl_error(GL_INVALID_ENUM); return; }
    point_param(pname, &param);
}
void APIENTRY glPointParameterfvARB(GLenum pname, const GLfloat *params) { point_param(pname, params); }
void APIENTRY glPointParameterfEXT(GLenum pname, GLfloat param) { glPointParameterfARB(pname, param); }
void APIENTRY glPointParameterfvEXT(GLenum pname, const GLfloat *params) { point_param(pname, params); }
void APIENTRY glClearStencil(GLint s) { dgl_gl.clear_stencil = s; }

/* ---- Accepted, no effect (PRD §2.2, §6.2) ------------------------------ */
void APIENTRY glNormal3f(GLfloat nx, GLfloat ny, GLfloat nz)
{
    dgl_gl.cur_normal[0] = nx, dgl_gl.cur_normal[1] = ny, dgl_gl.cur_normal[2] = nz;
    dgl_gl.nrm_used = 1;
}

/* GL_ARB_multisample's coverage: the fraction of samples written (clamped), inverted on request. */
void APIENTRY glSampleCoverageARB(GLclampf value, GLboolean invert)
{
    dgl_gl.sample_cov_value = value < 0 ? 0.0f : value > 1 ? 1.0f : value;
    dgl_gl.sample_cov_invert = invert != GL_FALSE;
    dgl_gl.dirty |= DGL_DIRTY_RASTER;
}
