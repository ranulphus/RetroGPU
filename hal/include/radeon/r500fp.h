/* r500fp.h - the R500 fragment unit's (US) instruction words (docs/radeon.md's R500 part): an encoder from fields to
 * the six words an instruction takes, with no register access (host-testable); r300tri.c uploads them through
 * GA_US_VECTOR_INDEX/DATA. Fields and encodings from Mesa 20.3.5's r300_reg.h and r500_fragprog_emit.c (MIT); the
 * forms of X.org's xf86-video-ati 6.14.6 radeon_exa_render.c (MIT), which runs on every R500. */
#ifndef RADEON_R500FP_H
#define RADEON_R500FP_H

#include <stdint.h>

/* Swizzle codes for an ALU argument's component */
enum { R500_SW_R, R500_SW_G, R500_SW_B, R500_SW_A, R500_SW_0, R500_SW_HALF, R500_SW_1 };

/* An ALU argument: the source slot (0-2 the addresses, 3 the presubtract), the swizzle (RGB: r, g, b; alpha: the
 * first only), the modifier (0 none, 1 negate, 2 abs, 3 -abs) */
typedef struct {
    uint8_t sel, sw[3], mod;
} r500_arg;

/* One half (RGB or alpha) of an ALU instruction: its three source addresses (a temp, or k | R500_ADDR_CONST), the
 * presubtract's operation (0: 1 - 2 src0, 1: src1 - src0, 2: src1 + src0, 3: 1 - src0), the operation (RGB:
 * R500_ALU_RGBA_OP_*, alpha: R500_ALPHA_OP_*), A, B, C, the output modifier (0 x1, 1 x2, 2 x4, 3 x8, 4 /2, 5 /4,
 * 6 /8), the temp's components written (RGB: bits 0-2 r g b; alpha bit 0) and the output's (the same) */
typedef struct {
    uint32_t addr[3];
    int srcp, op;
    r500_arg a, b, c;
    int omod, wmask, omask;
} r500_half;

/* An ALU instruction: both halves into temp dst; an OUT instruction when either half writes the output; clamped to
 * 0..1 (both halves) if clamp; TEX_SEM_WAIT (the textures loaded before it), LAST (the program's end) */
typedef struct {
    int dst, clamp, sem_wait, last;
    r500_half rgb, alpha;
} r500_alu;

/* Arguments: a source slot's .rgb (or one component, for alpha), a constant 0, 1/2 or 1 (any slot) */
r500_arg r500_rgb(int sel);
r500_arg r500_rgb_sw(int sel, int r, int g, int b);
r500_arg r500_alpha(int sel, int sw);
r500_arg r500_const_arg(int sw);

void r500_alu_words(const r500_alu *a, uint32_t w[6]);
/* A texture load (LD, or LD projected): unit's texture at temp src's s, t (r, q) into temp dst's r, g, b, a; last:
 * the block's last load (it waits for and acquires the texture semaphore) */
void r500_tex_words(int unit, int src, int dst, int proj, int last, uint32_t w[6]);
void r500_tex_op_words(int unit, int src, int dst, int op, int last, int clamp, uint32_t w[6]);   /* (D8) */

/* R5-4: an R300 ALU instruction (its RGB address, RGB instruction, alpha address and alpha instruction words, as
 * r300tri.c builds them) as the R500's: the same operations, modifiers, presubtracts, clamps and masks; the
 * addresses widened (a constant's flag from bit 5 to bit 8); each R300 argument selector as a source slot and a
 * swizzle (SRC0C_XYZ: slot 0 .rgb; SRC1A: slot 1 .aaa; SRCP_*: slot 3; ZERO, ONE, HALF: the inline swizzles). The
 * read ports keep their meaning (an RGB argument's .a through the alpha address of its number). TEX_SEM_WAIT and
 * LAST are the program's to set (r300tri.c's fprog_finish). */
void r500_from_r300(uint32_t rgb_addr, uint32_t rgb_inst, uint32_t a_addr, uint32_t a_inst, uint32_t w[6]);

/* The worked programs (R5-3), their instruction count returned: out = the colour (temp 0); out = unit 0's texture
 * at temp ct's coordinates (loaded into temp ct), times the colour if modulate (ct then not 0) */
int r500_prog_colour(uint32_t *w);
int r500_prog_texture(uint32_t *w, int ct, int modulate);

#endif
