/* nv40vp.h - a pir vertex program (hal/include/pir/pir.h) as the NV40 family's vertex program words (Curie, the
 * 6200's and 7600 GT's: docs/nv40.md; gl/docs/dx9.md D2). The encoding and its rules from Mesa 20.3.5's nv30 driver
 * (MIT: nv40_vertprog.h, nvfx_shader.h, nvfx_vertprog.c): four words an instruction, one slot each (the vector or
 * the scalar unit), at most one input attribute and one constant an instruction (the others moved to a temp first),
 * x/y/z/w swizzles and one negation a source (0, 1 and mixed negations made in a temp from a constant of the
 * compiler's own), the scalar unit's operand in the third source, 32 temps (the scalar unit's destination 0-30).
 * The clip distances go to FOGC.yzw and PSZ.yzw (Mesa's), each enabled in VP_RESULT_EN.
 *
 * The NV30 family (Rankine, the FX 5200's; D6) by nv30_vp_compile: the same instructions in its own word layout
 * (Mesa's nv30_vertprog.h, nvfx_vertprog.c's !is_nv4x branches): the scalar opcode split between words 0 and 1, one
 * temp field for both units (15 its "no destination": temps 0-14), writemasks by unit and by temp or output, 15-bit
 * sources, constants 0-255, 256 instructions, no VP_ATTRIB_EN/RESULT_EN (attrib_en and result_en still kept), the
 * clip distances in CLP(n).x, and no saturate bit (the result clamped by MAX and MIN against the compiler's constant)
 * nor abs bits (Mesa's own are guesses: MAX(a, -a) instead). */
#ifndef TNT2_NV40VP_H
#define TNT2_NV40VP_H

#include "pir/pir.h"

#define NV40VP_MAX_INST 512
#define NV40VP_TEMPS 32
#define NV30VP_MAX_INST 256
#define NV30VP_TEMPS 15                         /* (15: the temp field's "no destination") */

typedef struct {
    uint32_t w[NV40VP_MAX_INST * 4];
    int n;                              /* instructions (the last carries LAST) */
    uint32_t attrib_en;                 /* VP_ATTRIB_EN: the inputs read */
    uint32_t result_en;                 /* VP_RESULT_EN: COL0 bit 0 .. PSZ 5, clip distances 6-11, TC n 14 + n */
    int temps;                          /* registers used */
    int kconst;                         /* the compiler's own constant's slot (-1: none): (0, 1, -1, 0) */
    const char *error;                  /* why it failed (NULL: it didn't) */
} nv40_vp;

/* p compiled with its constant i at slot const_base + i (the compiler's own after them); 0, or -1 (v->error says) */
/* (D10b, gap 1) ARL and relative constants on the card, a probe: mask 0 (the default) refuses them (the CPU runs
 * them); bit 7 tries them with the variants of the low bits: 1 constants from slot 6 (the back end's base, Mesa's),
 * 2 a true "none" destination for ARL (0x1F on the NV30, 0x3F on the NV40), 4 the NV40's SCA_RESULT (word 3 bit 12)
 * on ARL and on indexed reads (Mesa's commented line), 8 a NOP after each ARL */
void nv40_vp_arl_variant(unsigned mask);
unsigned nv40_vp_arl_variant_now(void);
int nv40_vp_compile(const pir_prog *p, int const_base, nv40_vp *v);
/* The same in the NV30 family's words */
int nv30_vp_compile(const pir_prog *p, int const_base, nv40_vp *v);

/* The vector and scalar opcodes (Mesa's nvfx_shader.h) and the destinations, for the tests' interpreter */
enum { NV40VP_VEC_NOP, NV40VP_VEC_MOV, NV40VP_VEC_MUL, NV40VP_VEC_ADD, NV40VP_VEC_MAD, NV40VP_VEC_DP3, NV40VP_VEC_DPH,
       NV40VP_VEC_DP4, NV40VP_VEC_DST, NV40VP_VEC_MIN, NV40VP_VEC_MAX, NV40VP_VEC_SLT, NV40VP_VEC_SGE,
       NV40VP_VEC_ARL, NV40VP_VEC_FRC, NV40VP_VEC_FLR };
enum { NV40VP_SCA_NOP, NV40VP_SCA_MOV, NV40VP_SCA_RCP, NV40VP_SCA_RCC, NV40VP_SCA_RSQ, NV40VP_SCA_EXP,
       NV40VP_SCA_LOG, NV40VP_SCA_LIT, NV40VP_SCA_LG2 = 0x0D, NV40VP_SCA_EX2 = 0x0E, NV40VP_SCA_SIN = 0x0F,
       NV40VP_SCA_COS = 0x10 };
enum { NV40VP_OUT_POS, NV40VP_OUT_COL0, NV40VP_OUT_COL1, NV40VP_OUT_BFC0, NV40VP_OUT_BFC1, NV40VP_OUT_FOGC,
       NV40VP_OUT_PSZ, NV40VP_OUT_TC0, NV40VP_OUT_TEMP = 0x1F };
enum { NV30VP_OUT_POS, NV30VP_OUT_BFC0, NV30VP_OUT_BFC1, NV30VP_OUT_COL0, NV30VP_OUT_COL1, NV30VP_OUT_FOGC,
       NV30VP_OUT_PSZ, NV30VP_OUT_TC0 = 8, NV30VP_OUT_CLP0 = 17 };

#endif
