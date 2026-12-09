/* progparse.h - GL_ARB_vertex_program 1.0 and GL_ARB_fragment_program 1.0 text into pir (gl/docs/dx9.md, D7 and D8).
 * The parser knows no GL state: a program's parameters become sources in its own constant table (gl_prog.h's
 * dgl_pconst kinds), read when it is drawn; its attributes and results become pir's inputs and outputs. */
#ifndef DGL_PROGPARSE_H
#define DGL_PROGPARSE_H

#include "gl_prog.h"

/* DOS-GL's own program limits (the specs' "program" limits, not a card's native ones) */
#define DGL_ARB_MAX_ENV        96       /* program.env[] per target */
#define DGL_ARB_MAX_LOCAL      96       /* program.local[] per program */
#define DGL_ARB_MAX_TEMPS      64
#define DGL_ARB_MAX_ATTRIBS    16       /* vertex.attrib[] */
#define DGL_ARB_MAX_ADDR       1
#define DGL_ARB_MAX_MATRICES   8        /* GL_MATRIX0_ARB .. 7 */
#define DGL_ARB_MAX_UNITS      16       /* texture[] (fragment programs' image units) */
#define DGL_ARB_MAX_COORDS     8        /* texcoord[] */

typedef struct dgl_arbprog_s {
    pir_prog prog;                      /* constants indexed into tab */
    dgl_ptable tab;                     /* the parameters' sources (literals' values already in tab.v) */
    int position_invariant;             /* vertex: ARB_position_invariant (result.position by the fixed function's) */
    int fog;                            /* fragment: 0, or GL_LINEAR, GL_EXP, GL_EXP2 (ARB_fog_*: appended already) */
    int shadow;                         /* fragment: ARB_fragment_program_shadow asked for */
    /* What the program uses, by the specs' counting (the GL_PROGRAM_* queries' values) */
    int n_instructions, n_temps, n_params, n_attribs, n_addr;
    int n_alu, n_tex, n_indirections;   /* (fragment) */
    unsigned units_used;                /* (fragment) bit u: texture[u] read */
    int error_pos;                      /* -1 when parsed; else the byte offset of the error */
    char error[160];
} dgl_arbprog;

/* Parses len bytes of src as a program of kind (PIR_VERTEX or PIR_FRAGMENT). The fragment programs' shadow targets
 * are accepted when shadow_ok (the context offers GL_ARB_fragment_program_shadow). 0, or -1 with error_pos and
 * error set. */
int dgl_arb_parse(int kind, const char *src, int len, int shadow_ok, dgl_arbprog *out);   /* (shadow_ok: bit 0
                                     * shadow targets; D10b, bit 1: RECT and SHADOWRECT, GL_ARB_texture_rectangle) */
/* The renderer's coordinate sets and image units (GL_MAX_TEXTURE_COORDS/IMAGE_UNITS_ARB): indices at or past them are
 * errors. The parser's own maxima until called. */
void dgl_arb_limits(int coords, int units);

#endif
