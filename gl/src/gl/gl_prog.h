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
enum { DGL_PK_LITERAL, DGL_PK_MATRIX, DGL_PK_NORMAL_MATRIX, DGL_PK_LIGHT, DGL_PK_LIGHTPROD, DGL_PK_LIGHTMODEL,
       DGL_PK_MATERIAL, DGL_PK_TEXGEN, DGL_PK_FOG, DGL_PK_CLIP };
enum { DGL_PM_MV, DGL_PM_PROJ, DGL_PM_MVP, DGL_PM_TEX0 };   /* (DGL_PM_TEX0 + u: unit u's texture matrix) */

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
    uint8_t fog;
    uint8_t clip;                       /* GL_CLIP_PLANEi: bit i */
} dgl_ffv_key;

void dgl_ffv_key_make(dgl_ffv_key *k);
/* The program for k into p, its constants into t (cleared first); 0, or -1 when it doesn't fit */
int dgl_ffv_build(const dgl_ffv_key *k, pir_prog *p, dgl_ptable *t);

/* The fixed-function vertex program for GL's state now, from a small cache: its program, its table (updated: lo
 * and hi as dgl_ptable_update's) and a serial a card's compiled copy is keyed by */
typedef struct {
    dgl_ffv_key key;
    pir_prog prog;
    dgl_ptable table;
    unsigned serial;
} dgl_ffv_entry;
const dgl_ffv_entry *dgl_ffv_current(int *lo, int *hi);

#endif
