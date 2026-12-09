/* progarb.c - GL_ARB_vertex_program's and GL_ARB_fragment_program's objects and entry points (gl_prog.h; D7, D8):
 * program names, loading through progparse.c, the environment and local parameters, the queries, and the generic
 * vertex attributes. Offered where the back end runs programs (dgl_caps' arb_vp, arb_fp: the extensions in
 * GL_EXTENSIONS); elsewhere the entry points answer GL_INVALID_ENUM for their targets, as for any unknown one. */
#include "gl_prog.h"
#include "progparse.h"
#include "../backend/backend.h"
#include <stdlib.h>
#include <string.h>

static dgl_program *progs;              /* named programs (0 is each target's default: below) */
static dgl_program def_prog[2];         /* the defaults: never loaded until a program is given for name 0 */
static dgl_program *bound[2];
static GLint err_pos = -1;
static char err_str[160];

static int kind_of(GLenum target)       /* PIR_VERTEX, PIR_FRAGMENT, or -1 (GL_INVALID_ENUM) */
{
    dgl_caps c;
    dgl_get_caps(&c);
    if (target == GL_VERTEX_PROGRAM_ARB && c.arb_vp)
        return PIR_VERTEX;
    if (target == GL_FRAGMENT_PROGRAM_ARB && c.arb_fp)
        return PIR_FRAGMENT;
    return -1;
}

static dgl_program *find(GLuint name)
{
    dgl_program *p;
    for (p = progs; p; p = p->next)
        if (p->name == name)
            return p;
    return NULL;
}

static void set_local(int kind)
{
    dgl_gl.prog_local[kind] = (const GLfloat (*)[4])bound[kind]->local;
    DGL_CGEN_BUMP(DGL_CG_PROGRAM);
}

void dgl_progdraw_install(void);       /* progdraw.c */

void dgl_prog_reset(void)
{
    int k;
    dgl_progdraw_install();
    for (k = 0; k < 2; k++) {
        def_prog[k].kind = k;
        if (!bound[k])
            bound[k] = &def_prog[k];
        set_local(k);
    }
    memset(dgl_gl.prog_env, 0, sizeof dgl_gl.prog_env);
    dgl_gl.vp_enabled = dgl_gl.fp_enabled = dgl_gl.vp_point_size = dgl_gl.vp_two_side = 0;
    dgl_progs_on = 0;
    dgl_prog_attr_used = 0;
    dgl_imm_keep_now();
    err_pos = -1;
    err_str[0] = 0;
}

GLint dgl_prog_error_pos(void) { return err_pos; }
const char *dgl_prog_error_string(void) { return err_str; }

const dgl_program *dgl_prog_current(int kind, int *lo, int *hi)
{
    dgl_program *p;
    if (!(kind == PIR_VERTEX ? dgl_gl.vp_enabled : dgl_gl.fp_enabled) || !bound[kind])
        return NULL;
    p = bound[kind];
    if (!p->ap)
        return NULL;
    dgl_ptable_update(&p->ap->tab, lo, hi);
    return p;
}

int dgl_prog_draw_ok(void)
{
    if (dgl_gl.vp_enabled && (!bound[PIR_VERTEX] || !bound[PIR_VERTEX]->ap))
        return 0;
    if (dgl_gl.fp_enabled && (!bound[PIR_FRAGMENT] || !bound[PIR_FRAGMENT]->ap))
        return 0;
    return 1;
}

/* ---- Names -------------------------------------------------------------------------------------------------- */

void APIENTRY glGenProgramsARB(GLsizei n, GLuint *names)
{
    GLuint next = 1;
    GLsizei i;
    if (n < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        dgl_program *p;
        while (find(next))
            next++;
        if (!(p = (dgl_program *)calloc(1, sizeof *p))) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
        p->name = next, p->kind = -1;
        p->next = progs;
        progs = p;
        names[i] = next++;
    }
}

static void free_prog(dgl_program *p)
{
    free(p->string);
    free(p->ap);
    p->string = NULL, p->ap = NULL;
}

void APIENTRY glDeleteProgramsARB(GLsizei n, const GLuint *names)
{
    GLsizei i;
    if (n < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    for (i = 0; i < n; i++) {
        dgl_program **pp, *p;
        int k;
        if (!names[i])
            continue;
        for (pp = &progs; *pp && (*pp)->name != names[i]; pp = &(*pp)->next)
            ;
        if (!(p = *pp))
            continue;
        for (k = 0; k < 2; k++)
            if (bound[k] == p) {            /* (a bound program deleted: the default bound in its place) */
                bound[k] = &def_prog[k];
                set_local(k);
            }
        *pp = p->next;
        free_prog(p);
        free(p);
    }
}

GLboolean APIENTRY glIsProgramARB(GLuint name)
{
    const dgl_program *p = name ? find(name) : NULL;
    return p && p->kind >= 0 ? GL_TRUE : GL_FALSE;
}

void APIENTRY glBindProgramARB(GLenum target, GLuint name)
{
    const int kind = kind_of(target);
    dgl_program *p;
    if (kind < 0) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (!name)
        p = &def_prog[kind];
    else if (!(p = find(name))) {               /* (a name never generated: made by its first bind, as for textures) */
        if (!(p = (dgl_program *)calloc(1, sizeof *p))) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
        p->name = name, p->kind = -1;
        p->next = progs;
        progs = p;
    }
    if (p->kind >= 0 && p->kind != kind) { dgl_gl_error(GL_INVALID_OPERATION); return; }
    p->kind = kind;
    if (bound[kind] != p) {
        bound[kind] = p;
        set_local(kind);
    }
}

/* ---- Loading -------------------------------------------------------------------------------------------------- */

void APIENTRY glProgramStringARB(GLenum target, GLenum format, GLsizei len, const void *string)
{
    const int kind = kind_of(target);
    dgl_program *p;
    dgl_arbprog *ap;
    dgl_caps c;
    if (kind < 0) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (format != GL_PROGRAM_FORMAT_ASCII_ARB) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (len < 0 || (!string && len)) { dgl_gl_error(GL_INVALID_VALUE); return; }
    p = bound[kind];
    if (!(ap = (dgl_arbprog *)malloc(sizeof *ap))) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    dgl_get_caps(&c);
    {                                           /* (get.c's figures for GL_MAX_TEXTURE_COORDS/IMAGE_UNITS_ARB) */
        extern int dgl_texture_units(void);
        dgl_arb_limits(c.tex_coords ? c.tex_coords : dgl_texture_units(),
                       c.tex_image_units ? c.tex_image_units : dgl_texture_units());
    }
    if (dgl_arb_parse(kind, (const char *)string, (int)len, (c.depth_tex && !c.no_fp_shadow) | (c.rect ? 2 : 0), ap)
        != 0) {
        /* (the program as it was: the error's position and text for the queries) */
        err_pos = ap->error_pos;
        memcpy(err_str, ap->error, sizeof err_str);
        err_str[sizeof err_str - 1] = 0;
        free(ap);
        dgl_gl_error(GL_INVALID_OPERATION);
        return;
    }
    err_pos = -1;
    err_str[0] = 0;
    free_prog(p);
    if ((p->string = (char *)malloc((size_t)len + 1)) != NULL) {
        memcpy(p->string, string, (size_t)len);
        p->string[len] = 0;
    }
    p->len = len;
    p->ap = ap;
    {                                           /* (one counter for every object: the cards' caches of compiled
                                                 * vertex programs are keyed by the serial alone; per object, two
                                                 * programs loaded once each shared serial 1: t55 on the X700) */
        static unsigned serial_next;
        p->serial = ++serial_next;
    }
    DGL_CGEN_BUMP(DGL_CG_PROGRAM);
}

/* ---- Parameters ----------------------------------------------------------------------------------------------- */

static GLfloat *env_slot(GLenum target, GLuint index)
{
    const int kind = kind_of(target);
    if (kind < 0) { dgl_gl_error(GL_INVALID_ENUM); return NULL; }
    if (index >= DGL_ARB_MAX_ENV) { dgl_gl_error(GL_INVALID_VALUE); return NULL; }
    return dgl_gl.prog_env[kind][index];
}

static GLfloat *local_slot(GLenum target, GLuint index)
{
    const int kind = kind_of(target);
    if (kind < 0) { dgl_gl_error(GL_INVALID_ENUM); return NULL; }
    if (index >= DGL_ARB_MAX_LOCAL) { dgl_gl_error(GL_INVALID_VALUE); return NULL; }
    return bound[kind]->local[index];
}

static void put4(GLfloat *d, GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    if (!d)
        return;
    d[0] = x, d[1] = y, d[2] = z, d[3] = w;
    DGL_CGEN_BUMP(DGL_CG_PROGRAM);
}

void APIENTRY glProgramEnvParameter4fARB(GLenum target, GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    put4(env_slot(target, index), x, y, z, w);
}
void APIENTRY glProgramEnvParameter4fvARB(GLenum target, GLuint index, const GLfloat *v)
{
    put4(env_slot(target, index), v[0], v[1], v[2], v[3]);
}
void APIENTRY glProgramEnvParameter4dARB(GLenum target, GLuint index, GLdouble x, GLdouble y, GLdouble z, GLdouble w)
{
    put4(env_slot(target, index), (GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)w);
}
void APIENTRY glProgramEnvParameter4dvARB(GLenum target, GLuint index, const GLdouble *v)
{
    put4(env_slot(target, index), (GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]);
}
void APIENTRY glProgramLocalParameter4fARB(GLenum target, GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    put4(local_slot(target, index), x, y, z, w);
}
void APIENTRY glProgramLocalParameter4fvARB(GLenum target, GLuint index, const GLfloat *v)
{
    put4(local_slot(target, index), v[0], v[1], v[2], v[3]);
}
void APIENTRY glProgramLocalParameter4dARB(GLenum target, GLuint index, GLdouble x, GLdouble y, GLdouble z,
                                           GLdouble w)
{
    put4(local_slot(target, index), (GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)w);
}
void APIENTRY glProgramLocalParameter4dvARB(GLenum target, GLuint index, const GLdouble *v)
{
    put4(local_slot(target, index), (GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]);
}

void APIENTRY glGetProgramEnvParameterfvARB(GLenum target, GLuint index, GLfloat *v)
{
    const GLfloat *s = env_slot(target, index);
    if (s)
        memcpy(v, s, 4 * sizeof *v);
}
void APIENTRY glGetProgramEnvParameterdvARB(GLenum target, GLuint index, GLdouble *v)
{
    const GLfloat *s = env_slot(target, index);
    int i;
    if (s)
        for (i = 0; i < 4; i++)
            v[i] = s[i];
}
void APIENTRY glGetProgramLocalParameterfvARB(GLenum target, GLuint index, GLfloat *v)
{
    const GLfloat *s = local_slot(target, index);
    if (s)
        memcpy(v, s, 4 * sizeof *v);
}
void APIENTRY glGetProgramLocalParameterdvARB(GLenum target, GLuint index, GLdouble *v)
{
    const GLfloat *s = local_slot(target, index);
    int i;
    if (s)
        for (i = 0; i < 4; i++)
            v[i] = s[i];
}

/* ---- Queries -------------------------------------------------------------------------------------------------- */

/* The native counts: the back end's compile, or the program's own (the soft renderer's: everything native) */
static void native_of(const dgl_arbprog *ap, dgl_prog_native *n)
{
    memset(n, 0, sizeof *n);
    if (dgl_be && dgl_be->prog_native) {
        dgl_be->prog_native(&ap->prog, n);
        return;
    }
    n->instructions = ap->n_instructions, n->temps = ap->n_temps, n->params = ap->n_params;
    n->attribs = ap->n_attribs, n->addr = ap->n_addr, n->alu = ap->n_alu, n->tex = ap->n_tex;
    n->indirections = ap->n_indirections, n->under_limits = 1;
}

void APIENTRY glGetProgramivARB(GLenum target, GLenum pname, GLint *v)
{
    const int kind = kind_of(target);
    const dgl_program *p;
    const dgl_arbprog *ap;
    dgl_prog_native n;
    const int frag = kind == PIR_FRAGMENT;
    if (kind < 0) { dgl_gl_error(GL_INVALID_ENUM); return; }
    p = bound[kind];
    ap = p->ap;
    memset(&n, 0, sizeof n);
    if (ap)
        native_of(ap, &n);
    switch (pname) {
    case GL_PROGRAM_LENGTH_ARB: *v = p->len; break;
    case GL_PROGRAM_FORMAT_ARB: *v = GL_PROGRAM_FORMAT_ASCII_ARB; break;
    case GL_PROGRAM_BINDING_ARB: *v = (GLint)p->name; break;
    case GL_PROGRAM_INSTRUCTIONS_ARB: *v = ap ? ap->n_instructions : 0; break;
    case GL_MAX_PROGRAM_INSTRUCTIONS_ARB: *v = PIR_MAX_INST; break;
    case GL_PROGRAM_NATIVE_INSTRUCTIONS_ARB: *v = n.instructions; break;
    case GL_MAX_PROGRAM_NATIVE_INSTRUCTIONS_ARB: *v = PIR_MAX_INST; break;
    case GL_PROGRAM_TEMPORARIES_ARB: *v = ap ? ap->n_temps : 0; break;
    case GL_MAX_PROGRAM_TEMPORARIES_ARB: case GL_MAX_PROGRAM_NATIVE_TEMPORARIES_ARB: *v = DGL_ARB_MAX_TEMPS; break;
    case GL_PROGRAM_NATIVE_TEMPORARIES_ARB: *v = n.temps; break;
    case GL_PROGRAM_PARAMETERS_ARB: *v = ap ? ap->n_params : 0; break;
    case GL_MAX_PROGRAM_PARAMETERS_ARB: case GL_MAX_PROGRAM_NATIVE_PARAMETERS_ARB: *v = PIR_MAX_CONSTS; break;
    case GL_PROGRAM_NATIVE_PARAMETERS_ARB: *v = n.params; break;
    case GL_PROGRAM_ATTRIBS_ARB: *v = ap ? ap->n_attribs : 0; break;
    case GL_MAX_PROGRAM_ATTRIBS_ARB: case GL_MAX_PROGRAM_NATIVE_ATTRIBS_ARB: *v = frag ? 10 : DGL_ARB_MAX_ATTRIBS; break;
    case GL_PROGRAM_NATIVE_ATTRIBS_ARB: *v = n.attribs; break;
    case GL_PROGRAM_ADDRESS_REGISTERS_ARB: *v = ap ? ap->n_addr : 0; break;
    case GL_MAX_PROGRAM_ADDRESS_REGISTERS_ARB: case GL_MAX_PROGRAM_NATIVE_ADDRESS_REGISTERS_ARB:
        *v = frag ? 0 : DGL_ARB_MAX_ADDR;
        break;
    case GL_PROGRAM_NATIVE_ADDRESS_REGISTERS_ARB: *v = n.addr; break;
    case GL_MAX_PROGRAM_LOCAL_PARAMETERS_ARB: *v = DGL_ARB_MAX_LOCAL; break;
    case GL_MAX_PROGRAM_ENV_PARAMETERS_ARB: *v = DGL_ARB_MAX_ENV; break;
    case GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB: *v = ap ? n.under_limits : 1; break;
    case GL_PROGRAM_ALU_INSTRUCTIONS_ARB: *v = ap ? ap->n_alu : 0; break;
    case GL_PROGRAM_TEX_INSTRUCTIONS_ARB: *v = ap ? ap->n_tex : 0; break;
    case GL_PROGRAM_TEX_INDIRECTIONS_ARB: *v = ap ? ap->n_indirections : 0; break;
    case GL_PROGRAM_NATIVE_ALU_INSTRUCTIONS_ARB: *v = n.alu; break;
    case GL_PROGRAM_NATIVE_TEX_INSTRUCTIONS_ARB: *v = n.tex; break;
    case GL_PROGRAM_NATIVE_TEX_INDIRECTIONS_ARB: *v = n.indirections; break;
    case GL_MAX_PROGRAM_ALU_INSTRUCTIONS_ARB: case GL_MAX_PROGRAM_TEX_INSTRUCTIONS_ARB:
    case GL_MAX_PROGRAM_NATIVE_ALU_INSTRUCTIONS_ARB: case GL_MAX_PROGRAM_NATIVE_TEX_INSTRUCTIONS_ARB:
        if (!frag) { dgl_gl_error(GL_INVALID_ENUM); return; }
        *v = PIR_MAX_INST;
        break;
    case GL_MAX_PROGRAM_TEX_INDIRECTIONS_ARB: case GL_MAX_PROGRAM_NATIVE_TEX_INDIRECTIONS_ARB:
        if (!frag) { dgl_gl_error(GL_INVALID_ENUM); return; }
        *v = PIR_MAX_INST;
        break;
    default:
        dgl_gl_error(GL_INVALID_ENUM);
    }
}

void APIENTRY glGetProgramStringARB(GLenum target, GLenum pname, void *string)
{
    const int kind = kind_of(target);
    if (kind < 0 || pname != GL_PROGRAM_STRING_ARB) { dgl_gl_error(GL_INVALID_ENUM); return; }
    if (bound[kind]->string)
        memcpy(string, bound[kind]->string, (size_t)bound[kind]->len);
}

/* ---- Generic vertex attributes (the current values and arrays; drawing them: the programs' vertices, D7) -------- */

static int attr_ok(GLuint index)
{
    dgl_caps c;
    dgl_get_caps(&c);
    if (!c.arb_vp) { dgl_gl_error(GL_INVALID_OPERATION); return 0; }
    if (index >= 16) { dgl_gl_error(GL_INVALID_VALUE); return 0; }
    return 1;
}

static void attr4(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w)
{
    if (!attr_ok(index))
        return;
    if (index == 0) {                   /* (attribute 0 is the position: it provokes a vertex) */
        glVertex4f(x, y, z, w);
        return;
    }
    dgl_gl.vattr[index][0] = x, dgl_gl.vattr[index][1] = y, dgl_gl.vattr[index][2] = z, dgl_gl.vattr[index][3] = w;
    dgl_prog_attr_used = 1;
}

void APIENTRY glVertexAttrib4fARB(GLuint i, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { attr4(i, x, y, z, w); }
void APIENTRY glVertexAttrib4fvARB(GLuint i, const GLfloat *v) { attr4(i, v[0], v[1], v[2], v[3]); }
void APIENTRY glVertexAttrib3fARB(GLuint i, GLfloat x, GLfloat y, GLfloat z) { attr4(i, x, y, z, 1.0f); }
void APIENTRY glVertexAttrib3fvARB(GLuint i, const GLfloat *v) { attr4(i, v[0], v[1], v[2], 1.0f); }
void APIENTRY glVertexAttrib2fARB(GLuint i, GLfloat x, GLfloat y) { attr4(i, x, y, 0.0f, 1.0f); }
void APIENTRY glVertexAttrib2fvARB(GLuint i, const GLfloat *v) { attr4(i, v[0], v[1], 0.0f, 1.0f); }
void APIENTRY glVertexAttrib1fARB(GLuint i, GLfloat x) { attr4(i, x, 0.0f, 0.0f, 1.0f); }
void APIENTRY glVertexAttrib1fvARB(GLuint i, const GLfloat *v) { attr4(i, v[0], 0.0f, 0.0f, 1.0f); }
void APIENTRY glVertexAttrib4NubARB(GLuint i, GLubyte x, GLubyte y, GLubyte z, GLubyte w)
{
    attr4(i, x / 255.0f, y / 255.0f, z / 255.0f, w / 255.0f);
}
void APIENTRY glVertexAttrib4NubvARB(GLuint i, const GLubyte *v)
{
    attr4(i, v[0] / 255.0f, v[1] / 255.0f, v[2] / 255.0f, v[3] / 255.0f);
}

void APIENTRY glVertexAttribPointerARB(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride,
                                       const void *pointer)
{
    dgl_array *a;
    if (!attr_ok(index))
        return;
    if (size < 1 || size > 4 || stride < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    if (type != GL_BYTE && type != GL_UNSIGNED_BYTE && type != GL_SHORT && type != GL_UNSIGNED_SHORT &&
        type != GL_INT && type != GL_UNSIGNED_INT && type != GL_FLOAT && type != GL_DOUBLE) {
        dgl_gl_error(GL_INVALID_ENUM);
        return;
    }
    a = &dgl_gl.vattr_arr[index];
    a->size = size, a->type = type, a->stride = stride, a->ptr = pointer;
    a->buf = dgl_array_buffer();          /* (an offset into it, if one is bound: buffer.c) */
    dgl_gl.vattr_norm = normalized ? dgl_gl.vattr_norm | (1u << index) : dgl_gl.vattr_norm & ~(1u << index);
}

void APIENTRY glEnableVertexAttribArrayARB(GLuint index)
{
    if (attr_ok(index))
        dgl_gl.vattr_arr[index].enabled = 1;
}

void APIENTRY glDisableVertexAttribArrayARB(GLuint index)
{
    if (attr_ok(index))
        dgl_gl.vattr_arr[index].enabled = 0;
}

void APIENTRY glGetVertexAttribfvARB(GLuint index, GLenum pname, GLfloat *v)
{
    const dgl_array *a;
    if (!attr_ok(index))
        return;
    a = &dgl_gl.vattr_arr[index];
    switch (pname) {
    case GL_CURRENT_VERTEX_ATTRIB_ARB:
        if (!index) { dgl_gl_error(GL_INVALID_OPERATION); return; }
        memcpy(v, dgl_gl.vattr[index], 4 * sizeof *v);
        break;
    case GL_VERTEX_ATTRIB_ARRAY_ENABLED_ARB: *v = (GLfloat)a->enabled; break;
    case GL_VERTEX_ATTRIB_ARRAY_SIZE_ARB: *v = (GLfloat)(a->size ? a->size : 4); break;
    case GL_VERTEX_ATTRIB_ARRAY_STRIDE_ARB: *v = (GLfloat)a->stride; break;
    case GL_VERTEX_ATTRIB_ARRAY_TYPE_ARB: *v = (GLfloat)(a->type ? a->type : GL_FLOAT); break;
    case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED_ARB: *v = (GLfloat)(dgl_gl.vattr_norm >> index & 1u); break;
    default: dgl_gl_error(GL_INVALID_ENUM);
    }
}

void APIENTRY glGetVertexAttribivARB(GLuint index, GLenum pname, GLint *v)
{
    GLfloat f[4];
    int i, n = pname == GL_CURRENT_VERTEX_ATTRIB_ARB ? 4 : 1;
    glGetVertexAttribfvARB(index, pname, f);
    for (i = 0; i < n; i++)
        v[i] = (GLint)f[i];
}

void APIENTRY glGetVertexAttribPointervARB(GLuint index, GLenum pname, void **pointer)
{
    if (!attr_ok(index))
        return;
    if (pname != GL_VERTEX_ATTRIB_ARRAY_POINTER_ARB) { dgl_gl_error(GL_INVALID_ENUM); return; }
    *pointer = (void *)dgl_gl.vattr_arr[index].ptr;
}
