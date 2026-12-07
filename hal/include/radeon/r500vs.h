/* r500vs.h - a pir vertex program (hal/include/pir/pir.h) as the R300 family's vertex shader (PVS) words, for the
 * R500 (athlon64's X1650 Pro; gl/docs/dx9.md D2). The encoding and its rules from Mesa 20.3.5's r300_reg.h and
 * compiler/r3xx_vertprog.c (MIT): four words an instruction (the destination, then three sources with x/y/z/w/0/1
 * selectors and a negation each component: pir's own), the vector unit's opcodes and the math unit's (the flag at
 * bit 6), no two different input registers and no two different constants in one instruction (one moved to a temp
 * first), a MAD of three different temps as the two-clock macro, a source no opcode reads made of another's register
 * with 0 selectors, the math unit's operand replicated from one component, SIN and COS reduced to [-pi, pi] first
 * (Mesa's R500 transform), the DX math ops taking |x| themselves (RSQ, LG2, LOG).
 *
 * Inputs and outputs go where the caller's maps say (the VAP's stream and output slots: the back end's); an output
 * mapped to -1 isn't written (the R500 clips by its VAP's user planes, not by the program's distances).
 *
 * The R300 and R400 families (D6: the X550, X700 and the nc6000's Mobility 9600) take the same words with fewer
 * instructions and without the R500's extras (Mesa's compiler/r3xx_vertprog.c and radeon_code.h): 256 instructions,
 * no saturate bit (the result clamped by MAX against 0 and MIN against 1, the selectors' own 0 and 1), no abs bit
 * (MAX(a, -a)), no SIN or COS of the math unit's (Mesa expands them there: refused here, the CPU draws). */
#ifndef RADEON_R500VS_H
#define RADEON_R500VS_H

#include "pir/pir.h"

#define R500VS_MAX_INST 1024
#define R300VS_MAX_INST 256                    /* the R300 and R400 families' */
#define R500VS_TEMPS 32
enum { R500VS_FAMILY_R3XX, R500VS_FAMILY_R5XX };       /* the R300 and R400 families; the R500 */

typedef struct {
    uint32_t w[R500VS_MAX_INST * 4];
    int n;                              /* instructions */
    uint32_t inputs;                    /* PVS input registers read (bits) */
    uint32_t outputs;                   /* PVS output registers written (bits) */
    int temps;
    int kconst;                         /* the compiler's own constant's slot (-1: none): (1 / 2pi, 0.5, 2pi, -pi) */
    const char *error;
} r500_vs;

/* p compiled: its input i read from PVS input in_map[i], its output o written to out_map[o] (-1: not written), its
 * constant i at const_base + i (0 .. 255); 0, or -1 (v->error says) */
int r500_vs_compile(const pir_prog *p, const int *in_map, const int *out_map, int const_base, r500_vs *v);
/* The same for a family (R500VS_FAMILY_): r500_vs_compile is the R500's */
int r500_vs_compile_family(const pir_prog *p, const int *in_map, const int *out_map, int const_base, int family,
                           r500_vs *v);

/* The opcodes (Mesa's r300_reg.h), for the tests' interpreter */
enum { R500VS_VE_NOP, R500VS_VE_DOT_PRODUCT, R500VS_VE_MULTIPLY, R500VS_VE_ADD, R500VS_VE_MULTIPLY_ADD,
       R500VS_VE_DISTANCE_VECTOR, R500VS_VE_FRACTION, R500VS_VE_MAXIMUM, R500VS_VE_MINIMUM,
       R500VS_VE_SET_GREATER_THAN_EQUAL, R500VS_VE_SET_LESS_THAN, R500VS_VE_FLT2FIX_DX = 13 };
enum { R500VS_ME_NOP, R500VS_ME_EXP_BASE2_DX, R500VS_ME_LOG_BASE2_DX, R500VS_ME_LIGHT_COEFF_DX = 4,
       R500VS_ME_POWER_FUNC_FF = 5, R500VS_ME_RECIP_DX = 6, R500VS_ME_RECIP_SQRT_DX = 8,
       R500VS_ME_EXP_BASE2_FULL_DX = 11, R500VS_ME_LOG_BASE2_FULL_DX = 12, R500VS_ME_SIN = 16, R500VS_ME_COS = 17 };
enum { R500VS_SRC_TEMP, R500VS_SRC_INPUT, R500VS_SRC_CONST };
enum { R500VS_DST_TEMP, R500VS_DST_A0, R500VS_DST_OUT };

#endif
