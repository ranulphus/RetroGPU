/* regs_r500.h - the R500 family's (RV530: the X1650 Pro) 3D registers that differ from the R300's, for r300tri.c and
 * r500fp.c (docs/radeon.md's R500 part). Taken from Mesa 20.3.5's r300_reg.h (MIT), names and values as there; the
 * pipe mask and the VAP's FPU count as X.org's xf86-video-ati 6.14.6 radeon_commonfuncs.c (MIT) and Linux's r420.c
 * (MIT) set them. */
#ifndef RADEON_REGS_R500_H
#define RADEON_REGS_R500_H

/* Set-up (r300_3d_init): the pipes the state goes to, the VAP's extra registers, the PS3 controls left 0 */
#define R500_SU_REG_DEST 0x42c8                 /* (every pipe's bit: (1 << pipes) - 1) */
#define RV530_FG_ZBREG_DEST 0x4be8              /* (D10b) the Z pipes ZB_ZPASS_DATA/ADDR go to: 1, 2, or 3 both */
#define RV530_FG_ZBREG_DEST_ALL 3u
#define RV530_GB_PIPE_SELECT2 0x4124            /* (D10b) low bits 3: two Z pipes (Linux's rv515.c) */
#define R500_VAP_INDEX_OFFSET 0x208c
#define R500_VAP_TEX_TO_COLOR_CNTL 0x2218
#define R500_GA_COLOR_CONTROL_PS3 0x4258
#define R500_SU_TEX_WRAP_PS3 0x4114
#define R500_RB3D_CCTL_INDEPENDENT_COLORFORMAT_ENABLE (1u << 14)

/* The rasteriser's tables, moved: an input's S, T, R, Q pointers into the RS stream (62 = 0.0, 63 = 1.0), and an
 * instruction's texture route (the RS entry, the fragment temp it writes) */
#define R500_RS_IP_0 0x4074
#define R500_RS_IP_TEX_PTR_S_SHIFT 0
#define R500_RS_IP_TEX_PTR_T_SHIFT 6
#define R500_RS_IP_TEX_PTR_R_SHIFT 12
#define R500_RS_IP_TEX_PTR_Q_SHIFT 18
#define R500_RS_IP_PTR_K0 62
#define R500_RS_IP_PTR_K1 63
#define R500_RS_INST_0 0x4320
#define R500_RS_INST_TEX_ID(x) ((uint32_t)(x) << 0)
#define R500_RS_INST_TEX_CN_WRITE (1u << 4)
#define R500_RS_INST_TEX_ADDR(x) ((uint32_t)(x) << 5)

/* The alpha test's reference as 8 bits (else 10), and its float16 copy */
#define R500_FG_ALPHA_FUNC_8BIT (1u << 12)
#define R500_FG_ALPHA_VALUE 0x4be0

/* The fragment unit (US): instructions and constants through an index and a data port (the banks aren't mapped) */
#define R500_GA_US_VECTOR_INDEX 0x4250
#define R500_GA_US_VECTOR_INDEX_TYPE_INSTR (0u << 16)
#define R500_GA_US_VECTOR_INDEX_TYPE_CONST (1u << 16)
#define R500_GA_US_VECTOR_DATA 0x4254
#define R500_US_CONFIG 0x4600                   /* (R300_US_CONFIG's address, another meaning) */
#define R500_ZERO_TIMES_ANYTHING_EQUALS_ZERO (1u << 1)
#define R500_US_PIXSIZE 0x4604                  /* (the highest temp the program uses, at least 1) */
#define R500_US_FC_CTRL 0x4624
#define R500_US_CODE_ADDR 0x4630
#define R500_US_CODE_START_ADDR(x) ((uint32_t)(x) << 0)
#define R500_US_CODE_END_ADDR(x) ((uint32_t)(x) << 16)
#define R500_US_CODE_RANGE 0x4634
#define R500_US_CODE_RANGE_ADDR(x) ((uint32_t)(x) << 0)
#define R500_US_CODE_RANGE_SIZE(x) ((uint32_t)(x) << 16)
#define R500_US_CODE_OFFSET 0x4638
#define R500_US_FC_INT_CONST_0 0x4c00           /* (R300_PFS_PARAM_0_X's address: never written as that on an R500) */

/* An instruction's six words (Mesa's US_CMN_INST, ALU_RGB_ADDR, ALU_ALPHA_ADDR, ALU_RGB_INST, ALU_ALPHA_INST,
 * ALU_RGBA_INST; for TEX: CMN, TEX_INST, TEX_ADDR, TEX_ADDR_DXDY, 0, 0) */
#define R500_INST_TYPE_ALU (0u << 0)
#define R500_INST_TYPE_OUT (1u << 0)
#define R500_INST_TYPE_FC (2u << 0)
#define R500_INST_TYPE_TEX (3u << 0)
#define R500_INST_TEX_SEM_WAIT (1u << 2)
#define R500_INST_LAST (1u << 8)
#define R500_INST_NOP (1u << 9)
#define R500_INST_ALU_WAIT (1u << 10)
#define R500_INST_RGB_WMASK_SHIFT 11            /* (r, g, b: the temp's components written) */
#define R500_INST_ALPHA_WMASK (1u << 14)
#define R500_INST_RGB_OMASK_SHIFT 15            /* (r, g, b: the output's components written) */
#define R500_INST_ALPHA_OMASK (1u << 18)
#define R500_INST_RGB_CLAMP (1u << 19)
#define R500_INST_ALPHA_CLAMP (1u << 20)
/* ALU_RGB_ADDR and ALU_ALPHA_ADDR: three source addresses (a temp, or a constant with CONST; bit 7 alone = unused)
 * and the presubtract's operation */
#define R500_ADDR_CONST (1u << 8)
#define R500_ADDR_UNUSED (1u << 7)
#define R500_ADDR0_SHIFT 0
#define R500_ADDR1_SHIFT 10
#define R500_ADDR2_SHIFT 20
#define R500_SRCP_OP_SHIFT 30                   /* (0: 1 - 2 src0, 1: src1 - src0, 2: src1 + src0, 3: 1 - src0) */
/* ALU_RGB_INST (inst3): A's and B's selectors (src0-2, 3 = the presubtract), swizzles and modifiers */
#define R500_ALU_RGB_SEL_A_SHIFT 0
#define R500_ALU_RGB_SWIZ_A_SHIFT 2             /* (r, g, b at 2, 5, 8: 0 R, 1 G, 2 B, 3 A, 4 zero, 5 half, 6 one) */
#define R500_ALU_RGB_MOD_A_SHIFT 11             /* (0 nop, 1 neg, 2 abs, 3 -abs) */
#define R500_ALU_RGB_SEL_B_SHIFT 13
#define R500_ALU_RGB_SWIZ_B_SHIFT 15
#define R500_ALU_RGB_MOD_B_SHIFT 24
#define R500_ALU_RGB_OMOD_SHIFT 26              /* (0 x1, 1 x2, 2 x4, 3 x8, 4 /2, 5 /4, 6 /8, 7 off) */
#define R500_ALU_RGB_TARGET(x) ((uint32_t)(x) << 29)
/* ALU_ALPHA_INST (inst4): the alpha half's operation, destination temp, A, B */
#define R500_ALPHA_OP_MAD 0
#define R500_ALPHA_OP_DP 1
#define R500_ALPHA_OP_MIN 2
#define R500_ALPHA_OP_MAX 3
#define R500_ALPHA_OP_CND 5
#define R500_ALPHA_OP_CMP 6
#define R500_ALPHA_OP_FRC 7
#define R500_ALPHA_OP_EX2 8
#define R500_ALPHA_OP_LN2 9
#define R500_ALPHA_OP_RCP 10
#define R500_ALPHA_ADDRD(x) ((uint32_t)(x) << 4)
#define R500_ALPHA_SEL_A_SHIFT 12
#define R500_ALPHA_SWIZ_A_SHIFT 14
#define R500_ALPHA_MOD_A_SHIFT 17
#define R500_ALPHA_SEL_B_SHIFT 19
#define R500_ALPHA_SWIZ_B_SHIFT 21
#define R500_ALPHA_MOD_B_SHIFT 24
#define R500_ALPHA_OMOD_SHIFT 26
#define R500_ALPHA_TARGET(x) ((uint32_t)(x) << 29)
/* ALU_RGBA_INST (inst5): the RGB half's operation, destination temp, and both halves' C */
#define R500_ALU_RGBA_OP_MAD 0
#define R500_ALU_RGBA_OP_DP3 1
#define R500_ALU_RGBA_OP_DP4 2
#define R500_ALU_RGBA_OP_MIN 4
#define R500_ALU_RGBA_OP_MAX 5
#define R500_ALU_RGBA_OP_CND 7
#define R500_ALU_RGBA_OP_CMP 8
#define R500_ALU_RGBA_OP_FRC 9
#define R500_ALU_RGBA_ADDRD(x) ((uint32_t)(x) << 4)
#define R500_ALU_RGBA_SEL_C_SHIFT 12
#define R500_ALU_RGBA_SWIZ_C_SHIFT 14           /* (r, g, b at 14, 17, 20) */
#define R500_ALU_RGBA_MOD_C_SHIFT 23
#define R500_ALU_RGBA_ALPHA_SEL_C_SHIFT 25
#define R500_ALU_RGBA_ALPHA_SWIZ_C_SHIFT 27
#define R500_ALU_RGBA_ALPHA_MOD_C_SHIFT 30
/* TEX (inst1 TEX_INST, inst2 TEX_ADDR) */
#define R500_TEX_ID(x) ((uint32_t)(x) << 16)
#define R500_TEX_INST_LD (1u << 22)
#define R500_TEX_INST_TEXKILL (2u << 22)
#define R500_TEX_INST_PROJ (3u << 22)
#define R500_TEX_SEM_ACQUIRE (1u << 25)
#define R500_TEX_IGNORE_UNCOVERED (1u << 26)
#define R500_TEX_SRC_ADDR(x) ((uint32_t)(x) << 0)
#define R500_TEX_SRC_SWIZ_SHIFT 8               /* (s, t, r, q: two bits each, R G B A) */
#define R500_TEX_DST_ADDR(x) ((uint32_t)(x) << 16)
#define R500_TEX_DST_SWIZ_SHIFT 24              /* (r, g, b, a: two bits each) */

#endif
