/* gl_prog.h - programs in DOS-GL's front end (gl/docs/dx9.md, D2): the constants a program reads from GL's state,
 * kept by group and generation, and the fixed-function vertex program (progff.c) for the cards whose engines run
 * programs. The programs themselves are pir's (hal/include/pir/pir.h). */
#ifndef DGL_GL_PROG_H
#define DGL_GL_PROG_H

#include "gl_state.h"
#include "pir/pir.h"

/* (the constant groups and their generations, DGL_CG_*: gl_state.h) */

/* A constant's source, named after GL_ARB_vertex_program's state bindings where there is one:
 *   LITERAL       its value
 *   MATRIX        a: DGL_PM_*; b: 0 plain, 1 inverse, 2 transpose, 3 inverse transpose; c: the row
 *   NORMAL_MATRIX c: the row of light.c's normal matrix (the modelview's 3x3, inverse transposed), w 0
 *   LIGHT         a: the light; b: 0 ambient, 1 diffuse, 2 specular, 3 position (eye), 4 attenuation (k0, k1, k2,
 *                 spot exponent), 5 spot (the direction normalised, cos(cutoff)), 6 light.c's vector: a directional
 *                 light's direction normalised (w 0), a positional one's position over its w (w 1)
 *   LIGHTPROD     a: the light; b: the face; c: 0 ambient, 1 diffuse, 2 specular (light x material; w the material's)
 *   LIGHTMODEL    a: 0 the scene ambient; 1 the face b's scene colour (emission + ambient x material ambient, w the
 *                 material's diffuse alpha)
 *   MATERIAL      b: the face; c: 0 ambient, 1 diffuse, 2 specular, 3 emission, 4 shininess (in x)
 *   TEXGEN        a: the unit; b: 0 eye, 1 object; c: the coordinate (s, t, r, q)
 *   FOG           a: 0 the colour, 1 (density, start, end, 1 / (end - start))
 *   CLIP          a: the plane (eye coordinates) */
/* (D7-D9, the ARB programs' bindings:)
 *   PROG_ENV      a: the target (0 vertex, 1 fragment); b: the index: program.env[b]
 *   PROG_LOCAL    a: the target; b: the index: the bound program's program.local[b]
 *   LIGHTHALF     a: the light: state.light[a].half (the infinite viewer's half-angle vector, w 1)
 *   POINT         a: 0 (size, min, max, fade threshold), 1 (the distance attenuation's a, b, c, 1)
 *   TEXENV        a: the unit: its environment colour
 *   DEPTH         (near, far, far - near, 1)
 *   LIGHT b 5, c 1: state.light[n].spot.direction as GL keeps it (not normalised), cos(cutoff) */
enum { DGL_PK_LITERAL, DGL_PK_MATRIX, DGL_PK_NORMAL_MATRIX, DGL_PK_LIGHT, DGL_PK_LIGHTPROD, DGL_PK_LIGHTMODEL,
       DGL_PK_MATERIAL, DGL_PK_TEXGEN, DGL_PK_FOG, DGL_PK_CLIP, DGL_PK_PROG_ENV, DGL_PK_PROG_LOCAL, DGL_PK_LIGHTHALF,
       DGL_PK_POINT, DGL_PK_TEXENV, DGL_PK_DEPTH };
/* (DGL_PM_TEX0 + u: unit u's texture matrix, u 0-7; DGL_PM_PROG0 + i: GL_MATRIXi_ARB, i 0-7) */
enum { DGL_PM_MV, DGL_PM_PROJ, DGL_PM_MVP, DGL_PM_TEX0, DGL_PM_PROG0 = DGL_PM_TEX0 + 8 };

typedef struct { uint8_t kind, a, b, c; } dgl_pconst;

/* A program's constant table: its sources, their values, the generations they were read at */
typedef struct {
    int n;
    dgl_pconst src[PIR_MAX_CONSTS];
    float v[PIR_MAX_CONSTS][4];
    unsigned gen[DGL_CG_COUNT];
    int valid;                          /* (0: everything read at the next update) */
} dgl_ptable;

/* The constant's index in t (an equal source already there, or a new one; -1 when full) */
int dgl_ptable_add(dgl_ptable *t, int kind, int a, int b, int c);
int dgl_ptable_literal(dgl_ptable *t, float x, float y, float z, float w);
/* Appended without looking for an equal one (an ARB program's parameter arrays must be contiguous); -1 when full */
int dgl_ptable_append(dgl_ptable *t, int kind, int a, int b, int c);
int dgl_ptable_append_literal(dgl_ptable *t, const float v[4]);
/* One constant's value now */
void dgl_pconst_eval(const dgl_pconst *k, float v[4]);
unsigned dgl_pconst_groups(const dgl_pconst *k);    /* (bit DGL_CG_*: the groups it reads; 0 a literal) */
/* The values of the groups whose generations moved read again; the first and last index that changed are given
 * (lo > hi: none). Returns how many changed. */
int dgl_ptable_update(dgl_ptable *t, int *lo, int *hi);

/* ---- The fixed-function vertex program ------------------------------------------------------------------------ */

/* What decides its shape (dgl_ffv_key_make: from GL's state) */
typedef struct {
    uint8_t lighting, two_side, local_viewer, normalize;
    uint8_t cm_mode;                    /* colour material: 0 off, else GL_AMBIENT .. as 1 ambient, 2 diffuse, 3 both,
                                         * 4 specular, 5 emission */
    uint8_t cm_faces;                   /* bit 0 front, bit 1 back */
    uint8_t nlights;
    uint8_t light[8];                   /* the enabled lights in order */
    uint8_t light_kind[8];              /* bit 0 positional, bit 1 spot, bit 2 attenuation other than (1, 0, 0),
                                         * bit 3 spot exponent 0 */
    uint8_t shine_zero;                 /* bit f: face f's shininess is 0 */
    uint8_t units;                      /* texture coordinate sets out */
    uint8_t texgen_on[2];               /* per unit: s, t, r, q */
    uint8_t texgen_mode[2][4];          /* 0 object, 1 eye, 2 sphere, 3 normal, 4 reflection */
    uint8_t tex_matrix[2];              /* the unit's texture matrix isn't the identity */
    uint8_t texr_used;                  /* r carried */
    uint8_t fog;                        /* 0 off, 1 the eye distance, 2 the vertex's fog coordinate (GL_EXT_fog_coord) */
    uint8_t clip;                       /* GL_CLIP_PLANEi: bit i */
    uint8_t texq;                       /* (D10b, gap 4) sets 0-1's q handed on as given (a fragment program on, and a
                                         * q other than 1 given): else 1, as the fixed function divided it out */
} dgl_ffv_key;

void dgl_ffv_key_make(dgl_ffv_key *k);
/* The program for k into p, its constants into t (cleared first); 0, or -1 when it doesn't fit */
int dgl_ffv_build(const dgl_ffv_key *k, pir_prog *p, dgl_ptable *t);

/* The fixed-function vertex program for GL's state now, from a cache of 16 by key (the least recently used made
 * again): its program, its table (updated: lo and hi as dgl_ptable_update's) and a serial a card's compiled copy is
 * keyed by (new at each program made) */
typedef struct {
    dgl_ffv_key key;
    pir_prog prog;
    dgl_ptable table;
    unsigned serial;
} dgl_ffv_entry;
const dgl_ffv_entry *dgl_ffv_current(int *lo, int *hi);
extern unsigned long dgl_ffv_built;     /* (how many it has made: DGL-TNLSTAT's ffv_built) */
/* The programs the NV30 and R300 back ends keep compiled on the card (their TNL_VPC), keyed by the serial and the draw's
 * sets: Fifth Wheel's frame with shadow maps draws by 10 (gl/docs/dx9.md, "The fixed function's program caches";
 * test_ffvcache models the tables) */
#define DGL_TNL_PROGRAMS 16

/* ---- The fixed function's fragments as a program (progfff.c; D8) ------------------------------------------------ */

#define DGL_FFF_UNITS 8
typedef struct {
    uint8_t  target[DGL_FFF_UNITS];     /* 0 off, 1 2D, 2 cube, 3 2D with GL_ARB_shadow's compare */
    uint8_t  ifc[DGL_FFF_UNITS];        /* the base format the environment sees (DGL_IF_*; depth by its mode) */
    uint16_t mode[DGL_FFF_UNITS];       /* the environment's mode */
    uint16_t combine_rgb[DGL_FFF_UNITS], combine_alpha[DGL_FFF_UNITS];          /* GL_COMBINE_ARB's */
    uint16_t src_rgb[DGL_FFF_UNITS][3], src_alpha[DGL_FFF_UNITS][3], op_rgb[DGL_FFF_UNITS][3], op_alpha[DGL_FFF_UNITS][3];
    uint8_t  rgb_scale[DGL_FFF_UNITS], alpha_scale[DGL_FFF_UNITS];              /* 1, 2, 4 */
    uint8_t  fog;                       /* 0 off, 1 linear, 2 exp, 3 exp2 */
} dgl_fff_key;
void dgl_fff_key_make(dgl_fff_key *k);
int dgl_fff_build(const dgl_fff_key *k, pir_prog *p, dgl_ptable *t);  /* 0, or -1 when it doesn't fit */
typedef struct {
    dgl_fff_key key;
    pir_prog prog;
    dgl_ptable table;
    unsigned serial;
} dgl_fff_entry;
const dgl_fff_entry *dgl_fff_current(int *lo, int *hi);        /* as dgl_ffv_current */
void dgl_fff_reset(void);

/* vertex.c: the fixed function's draws through progdraw.c too (a back end that draws its fixed function by programs;
 * the soft renderer's DGL_FFF=1 check) */
extern int dgl_prog_route;
extern int dgl_prog_route_all, dgl_prog_route_tgt;     /* (D10b) what dgl_prog_route is made of */
/* progdraw.c: an array draw's vertex i as a vertex program reads it (every input: conventional, generic) */
void dgl_prog_fetch(GLint i, float in[PIR_VI_COUNT][4]);

/* ---- ARB programs (progarb.c; D7, D8) -------------------------------------------------------------------------- */

struct dgl_arbprog_s;
typedef struct dgl_program {
    GLuint name;
    int kind;                           /* PIR_VERTEX, PIR_FRAGMENT; -1 before its first bind */
    char *string;                       /* the text as loaded (GL_PROGRAM_STRING_ARB) */
    int len;
    struct dgl_arbprog_s *ap;           /* the parsed program (progparse.h's dgl_arbprog); NULL none loaded */
    unsigned serial;                    /* new at each load, unique across objects: a card's compiled copy is
                                         * keyed by it */
    GLfloat local[96][4];
    struct dgl_program *next;
} dgl_program;

/* The program a draw runs for kind: the bound one with its target enabled and a program loaded (NULL: the fixed
 * function's). Its constant table updated (lo, hi as dgl_ptable_update's). */
const dgl_program *dgl_prog_current(int kind, int *lo, int *hi);
/* A draw may go ahead (GL_INVALID_OPERATION otherwise: an enabled target without a loaded program) */
int dgl_prog_draw_ok(void);
void dgl_prog_reset(void);              /* (context creation: the defaults, the programs kept) */

#endif
