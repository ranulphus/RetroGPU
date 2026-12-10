/* regs_r300.h - the R300 family's 3D registers r300tri.c uses (docs/radeon.md's R300 part, RX2). The first part
 * taken as it stands from X.org's xf86-video-ati 6.14.6, radeon_reg.h (MIT; by a script that follows the names
 * r300tri.c uses and those their definitions use); the last part from Mesa 7.0.3's r300_reg.h (MIT), which
 * X.org's lacks, confirmed by r300g's own command stream on bench F's card. */
#ifndef RADEON_REGS_R300_H
#define RADEON_REGS_R300_H

#define R300_RB3D_DSTCACHE_CTLSTAT 0x4e4c
#define R300_DC_FLUSH_3D (2 << 0)
#define R300_DC_FREE_3D (2 << 2)
#define R300_RB3D_ZCACHE_CTLSTAT 0x4f18
#define R300_ZC_FLUSH (1 << 0)
#define R300_ZC_FREE (1 << 1)
#define R300_GB_SELECT 0x401c
#define R300_GB_ENABLE 0x4008
#define R300_GB_AA_CONFIG 0x4020
#define R300_GB_MSPOS0 0x4010
#define R300_MS_X0_SHIFT 0
#define R300_MS_Y0_SHIFT 4
#define R300_MS_X1_SHIFT 8
#define R300_MS_Y1_SHIFT 12
#define R300_MS_X2_SHIFT 16
#define R300_MS_Y2_SHIFT 20
#define R300_MSBD0_Y_SHIFT 24
#define R300_MSBD0_X_SHIFT 28
#define R300_GB_MSPOS1 0x4014
#define R300_MS_X3_SHIFT 0
#define R300_MS_Y3_SHIFT 4
#define R300_MS_X4_SHIFT 8
#define R300_MS_Y4_SHIFT 12
#define R300_MS_X5_SHIFT 16
#define R300_MS_Y5_SHIFT 20
#define R300_MSBD1_SHIFT 24
#define R300_GA_ENHANCE 0x4274
#define R300_GA_DEADLOCK_CNTL (1 << 0)
#define R300_GA_FASTSYNC_CNTL (1 << 1)
#define R300_GA_POLY_MODE 0x4288
#define R300_FRONT_PTYPE_TRIANGE (2 << 4)
#define R300_BACK_PTYPE_TRIANGE (2 << 7)
#define R300_GA_ROUND_MODE 0x428c
#define R300_GEOMETRY_ROUND_NEAREST (1 << 0)
#define R300_COLOR_ROUND_NEAREST (1 << 2)
#define R300_GA_COLOR_CONTROL 0x4278
#define R300_RGB0_SHADING_GOURAUD (2 << 0)
#define R300_ALPHA0_SHADING_GOURAUD (2 << 2)
#define R300_RGB1_SHADING_GOURAUD (2 << 4)
#define R300_ALPHA1_SHADING_GOURAUD (2 << 6)
#define R300_RGB2_SHADING_GOURAUD (2 << 8)
#define R300_ALPHA2_SHADING_GOURAUD (2 << 10)
#define R300_RGB3_SHADING_GOURAUD (2 << 12)
#define R300_ALPHA3_SHADING_GOURAUD (2 << 14)
#define R300_GA_OFFSET 0x4290
#define R300_SU_TEX_WRAP 0x42a0
#define R300_SU_POLY_OFFSET_FRONT_SCALE 0x42a4   /* (floats; Mesa's r300_state.c: the slope factor x 12) */
#define R300_SU_POLY_OFFSET_FRONT_OFFSET 0x42a8  /* (the units x 4 on Z16, x 2 on Z24) */
#define R300_SU_POLY_OFFSET_BACK_SCALE 0x42ac
#define R300_SU_POLY_OFFSET_BACK_OFFSET 0x42b0
#define R300_SU_POLY_OFFSET_ENABLE 0x42b4        /* (bit 0 front faces, bit 1 back) */
#define R300_SU_CULL_MODE 0x42b8
#define R300_FACE_NEG (1 << 2)
#define R300_SU_DEPTH_SCALE 0x42c0
#define R300_SU_DEPTH_OFFSET 0x42c4
#define R300_VAP_VTX_STATE_CNTL 0x2180
#define R300_VAP_PVS_STATE_FLUSH_REG 0x2284
#define R300_VAP_CNTL_STATUS 0x2140
#define R300_VAP_CNTL 0x2080
#define R300_PVS_NUM_SLOTS_SHIFT 0
#define R300_PVS_NUM_CNTLRS_SHIFT 4
#define R300_VF_MAX_VTX_NUM_SHIFT 18
#define R300_PVS_NUM_FPUS_SHIFT 8
#define R300_VAP_VTE_CNTL 0x20B0
#define R300_VTX_XY_FMT (1 << 8)
#define R300_VTX_Z_FMT (1 << 9)
#define R300_VAP_PSC_SGN_NORM_CNTL 0x21DC
#define R300_VAP_PROG_STREAM_CNTL_EXT_0 0x21e0
#define R300_SWIZZLE_SELECT_X 0
#define R300_SWIZZLE_SELECT_X_0_SHIFT 0
#define R300_SWIZZLE_SELECT_Y 1
#define R300_SWIZZLE_SELECT_Y_0_SHIFT 3
#define R300_SWIZZLE_SELECT_Z 2
#define R300_SWIZZLE_SELECT_Z_0_SHIFT 6
#define R300_SWIZZLE_SELECT_W 3
#define R300_SWIZZLE_SELECT_W_0_SHIFT 9
#define R300_WRITE_ENA_X 1
#define R300_WRITE_ENA_Y 2
#define R300_WRITE_ENA_Z 4
#define R300_WRITE_ENA_W 8
#define R300_WRITE_ENA_0_SHIFT 12
#define R300_SWIZZLE_SELECT_X_1_SHIFT 16
#define R300_SWIZZLE_SELECT_Y_1_SHIFT 19
#define R300_SWIZZLE_SELECT_Z_1_SHIFT 22
#define R300_SWIZZLE_SELECT_W_1_SHIFT 25
#define R300_WRITE_ENA_1_SHIFT 28
#define R300_VAP_PROG_STREAM_CNTL_EXT_1 0x21e4
#define R300_SWIZZLE_SELECT_X_2_SHIFT 0
#define R300_SWIZZLE_SELECT_Y_2_SHIFT 3
#define R300_SWIZZLE_SELECT_Z_2_SHIFT 6
#define R300_SWIZZLE_SELECT_W_2_SHIFT 9
#define R300_WRITE_ENA_2_SHIFT 12
#define R300_VAP_PVS_FLOW_CNTL_OPC 0x22dc
#define R300_VAP_GB_VERT_CLIP_ADJ 0x2220
#define R300_VAP_GB_VERT_DISC_ADJ 0x2224
#define R300_VAP_GB_HORZ_CLIP_ADJ 0x2228
#define R300_VAP_GB_HORZ_DISC_ADJ 0x222c
#define R300_VAP_CLIP_CNTL 0x221c
#define R300_CLIP_DISABLE (1 << 16)
#define R300_US_W_FMT 0x46b4
#define R300_US_OUT_FMT_1 0x46a8
#define R300_OUT_FMT_UNUSED (15 << 0)
#define R300_OUT_FMT_C0_SEL_BLUE (3 << 8)
#define R300_OUT_FMT_C1_SEL_GREEN (2 << 10)
#define R300_OUT_FMT_C2_SEL_RED (1 << 12)
#define R300_OUT_FMT_C3_SEL_ALPHA (0 << 14)
#define R300_US_OUT_FMT_2 0x46ac
#define R300_US_OUT_FMT_3 0x46b0
#define R300_FG_DEPTH_SRC 0x4bd8
#define R300_FG_FOG_BLEND 0x4bc0
#define R300_FG_ALPHA_FUNC 0x4bd4
#define R300_RB3D_ABLENDCNTL 0x4e08
#define R300_RB3D_ZSTENCILCNTL 0x4f04
#define R300_RB3D_BW_CNTL 0x4f1c
#define R300_RB3D_ZCNTL 0x4f00
#define R300_RB3D_ZTOP 0x4f14
#define R300_RB3D_ROPCNTL 0x4e18
#define R300_RB3D_AARESOLVE_CTL 0x4e88
#define R300_RB3D_AARESOLVE_OFFSET 0x4e80   /* (D3: the resolve's destination, 32-byte aligned; Mesa's r300_reg.h) */
#define R300_RB3D_AARESOLVE_PITCH 0x4e84    /* (its pitch in pixels, bits 1-13) */
#define R300_AARESOLVE_MODE_RESOLVE (1u << 0)
#define R300_AARESOLVE_ALPHA_AVERAGE (1u << 2)
#define R300_COLOR_TILE_ENABLE (1u << 16)    /* RB3D_COLORPITCH0: macro tiles */
#define R300_COLOR_MICROTILE_ENABLE (1u << 17)
#define R300_DEPTHMACROTILE_ENABLE (1u << 16)   /* ZB_DEPTHPITCH */
#define R300_DEPTHMICROTILE_TILED (1u << 17)
#define R300_FG_ALPHA_FUNC_MASK_ENABLE (1u << 16)   /* alpha to coverage */
#define R300_FG_ALPHA_FUNC_CFG_3_OF_6 (1u << 17)
#define R300_RB3D_COLOR_CHANNEL_MASK 0x4e0c
#define R300_BLUE_MASK_EN (1 << 0)
#define R300_GREEN_MASK_EN (1 << 1)
#define R300_RED_MASK_EN (1 << 2)
#define R300_ALPHA_MASK_EN (1 << 3)
#define R300_RB3D_CCTL 0x4e00
#define R300_RB3D_DITHER_CTL 0x4e50
#define R300_SC_EDGERULE 0x43a8
#define R300_SC_CLIP_0_A 0x43b0
#define R300_CLIP_X_SHIFT 0
#define R300_CLIP_Y_SHIFT 13
#define R300_SC_CLIP_0_B 0x43b4
#define R300_SC_CLIP_RULE 0x43d0
#define R300_SC_SCREENDOOR 0x43e8
#define R300_TX_INVALTAGS 0x4100
#define R300_TX_ENABLE 0x4104
#define R300_PVS_SRC_REG_TYPE(x) ((x) << 0)
#define R300_PVS_SRC_REG_INPUT 1
#define R300_PVS_SRC_OFFSET(x) ((x) << 5)
#define R300_PVS_SRC_SWIZZLE_X(x) ((x) << 13)
#define R300_PVS_SRC_SWIZZLE_Y(x) ((x) << 16)
#define R300_PVS_SRC_SWIZZLE_Z(x) ((x) << 19)
#define R300_PVS_SRC_SWIZZLE_W(x) ((x) << 22)
#define R300_PVS_SRC_SELECT_FORCE_0 4
#define R300_PVS_DST_OPCODE(x) ((x) << 0)
#define R300_VE_ADD 3
#define R300_PVS_DST_REG_TYPE(x) ((x) << 8)
#define R300_PVS_DST_REG_OUT 2
#define R300_PVS_DST_OFFSET(x) ((x) << 13)
#define R300_PVS_DST_WE_X (1 << 20)
#define R300_PVS_DST_WE_Y (1 << 21)
#define R300_PVS_DST_WE_Z (1 << 22)
#define R300_PVS_DST_WE_W (1 << 23)
#define R300_VAP_PVS_CODE_CNTL_0 0x22D0
#define R300_PVS_FIRST_INST_SHIFT 0
#define R300_PVS_XYZW_VALID_INST_SHIFT 10
#define R300_PVS_LAST_INST_SHIFT 20
#define R300_VAP_PVS_CODE_CNTL_1 0x22D8
#define R300_PVS_LAST_VTX_SRC_INST_SHIFT 0
#define R300_VAP_PVS_VECTOR_INDX_REG 0x2200
#define R300_PVS_CODE_START 0
#define R300_PVS_VECTOR_INST_INDEX(x) ((x) + R300_PVS_CODE_START)
#define R300_PVS_SRC_SELECT_X 0
#define R300_PVS_SRC_SELECT_Y 1
#define R300_PVS_SRC_SELECT_Z 2
#define R300_PVS_SRC_SELECT_W 3
#define R300_VAP_PVS_CONST_CNTL 0x22d4
#define R300_PVS_CONST_BASE_OFFSET(x) ((x) << 0)
#define R300_PVS_MAX_CONST_ADDR(x) ((x) << 16)
#define R300_VAP_PROG_STREAM_CNTL_0 0x2150
#define R300_DATA_TYPE_FLOAT_4 3
#define R300_DATA_TYPE_BYTE 4         /* (D6, Mesa's r300_reg.h: four unsigned bytes) */
#define R300_DATA_TYPE_SHORT_2 6
#define R300_DATA_TYPE_SHORT_4 7
#define R300_DATA_TYPE_0_SHIFT 0
#define R300_DST_VEC_LOC_0_SHIFT 8
#define R300_DATA_TYPE_1_SHIFT 16
#define R300_DST_VEC_LOC_1_SHIFT 24
#define R300_LAST_VEC_1 (1 << 29)
#define R300_VAP_OUT_VTX_FMT_0 0x2090
#define R300_VTX_POS_PRESENT (1 << 0)
#define R300_VAP_OUT_VTX_FMT_1 0x2094
#define R300_TEX_0_COMP_CNT_SHIFT 0
#define R300_VAP_VTX_SIZE 0x20b4
#define R300_RS_COUNT 0x4300
#define R300_RS_COUNT_IT_COUNT_SHIFT 0
#define R300_RS_COUNT_HIRES_EN (1 << 18)
#define R300_RS_INST_COUNT 0x4304
#define R300_INST_COUNT_RS(x) ((x) << 0)
#define R300_RS_IP_0 0x4310
#define R300_RS_TEX_PTR(x) ((x) << 0)
#define R300_RS_SEL_S(x) ((x) << 13)
#define R300_RS_SEL_C0 0
#define R300_RS_SEL_T(x) ((x) << 16)
#define R300_RS_SEL_C1 1
#define R300_RS_SEL_R(x) ((x) << 19)
#define R300_RS_SEL_C2 2
#define R300_RS_SEL_Q(x) ((x) << 22)
#define R300_RS_SEL_C3 3
#define R300_RS_INST_0 0x4330
#define R300_INST_TEX_ID(x) ((x) << 0)
#define R300_RS_INST_TEX_CN_WRITE (1 << 3)
#define R300_INST_TEX_ADDR(x) ((x) << 6)
#define R300_US_CONFIG 0x4600
#define R300_NLEVEL_SHIFT 0
#define R300_US_PIXSIZE 0x4604
#define R300_US_CODE_OFFSET 0x4608
/* (the R400 family's extended fragment program store, Mesa 20.3.5's Gallium r300_reg.h and r300_fs.c: the bank the
 * instructions go to and the offsets' high bits; 0 for programs of the R300's size, "even if r390_mode is disabled") */
#define R400_US_CODE_BANK 0x46B8
#define R400_US_CODE_EXT 0x46BC
/* (which pipes take the register writes, Mesa's r300_emit.c: 0xF every pipe; it reset it to that after its per-pipe
 * query writes. A one-pipe RV3xx never cares; the X700's two do) */
#define R300_SU_REG_DEST 0x42C8
#define R300_ZB_ZPASS_DATA 0x4f58                /* (D9: the passed-sample counter, cleared by a write) */
#define R300_ZB_ZPASS_ADDR 0x4f5c                /* (... written to this GPU address by the pipes SU_REG_DEST selects) */
#define R300_ZB_STENCIL_FRONT_BACK (1u << 4)     /* (ZB_CNTL: the back faces' function and operations their own) */
#define R300_ZB_BACK_SHIFT 12                    /* (ZSTENCILCNTL: the back faces' fields, the front's 12 bits up) */
#define R300_RASTER_PIPE_SELECT_ALL 0xFu
#define R300_ALU_CODE_OFFSET(x) ((x) << 0)
#define R300_ALU_CODE_SIZE(x) ((x) << 6)
#define R300_TEX_CODE_OFFSET(x) ((x) << 13)
#define R300_TEX_CODE_SIZE(x) ((x) << 18)
#define R300_US_CODE_ADDR_0 0x4610
#define R300_ALU_START(x) ((x) << 0)
#define R300_ALU_SIZE(x) ((x) << 6)
#define R300_TEX_START(x) ((x) << 12)
#define R300_TEX_SIZE(x) ((x) << 17)
#define R300_US_CODE_ADDR_1 0x4614
#define R300_US_CODE_ADDR_2 0x4618
#define R300_US_CODE_ADDR_3 0x461c
#define R300_RGBA_OUT (1 << 22)
#define R300_US_OUT_FMT_0 0x46a4
#define R300_OUT_FMT_C4_8 (0 << 0)
#define R300_US_ALU_RGB_ADDR_0 0x46c0
#define R300_US_ALU_RGB_ADDR(x) (R300_US_ALU_RGB_ADDR_0 + (x)*4)
#define R300_ALU_RGB_ADDR0(x) ((x) << 0)
#define R300_ALU_RGB_ADDR1(x) ((x) << 6)
#define R300_ALU_RGB_ADDR2(x) ((x) << 12)
#define R300_ALU_RGB_ADDRD(x) ((x) << 18)
#define R300_ALU_RGB_OMASK(x) ((x) << 26)
#define R300_ALU_RGB_MASK_R 1
#define R300_ALU_RGB_MASK_G 2
#define R300_ALU_RGB_MASK_B 4
#define R300_ALU_RGB_TARGET_A (0 << 29)
#define R300_US_ALU_RGB_INST_0 0x48c0
#define R300_US_ALU_RGB_INST(x) (R300_US_ALU_RGB_INST_0 + (x)*4)
#define R300_ALU_RGB_SEL_A(x) ((x) << 0)
#define R300_ALU_RGB_SRC0_RGB 0
#define R300_ALU_RGB_MOD_A(x) ((x) << 5)
#define R300_ALU_RGB_MOD_NOP 0
#define R300_ALU_RGB_SEL_B(x) ((x) << 7)
#define R300_ALU_RGB_1_0 21
#define R300_ALU_RGB_MOD_B(x) ((x) << 12)
#define R300_ALU_RGB_SEL_C(x) ((x) << 14)
#define R300_ALU_RGB_0_0 20
#define R300_ALU_RGB_MOD_C(x) ((x) << 19)
#define R300_ALU_RGB_OP(x) ((x) << 23)
#define R300_ALU_RGB_OP_MAD 0
#define R300_ALU_RGB_OMOD(x) ((x) << 27)
#define R300_ALU_RGB_OMOD_NONE 0
#define R300_ALU_RGB_CLAMP (1 << 30)
#define R300_US_ALU_ALPHA_ADDR_0 0x47c0
#define R300_US_ALU_ALPHA_ADDR(x) (R300_US_ALU_ALPHA_ADDR_0 + (x)*4)
#define R300_ALU_ALPHA_ADDR0(x) ((x) << 0)
#define R300_ALU_ALPHA_ADDR1(x) ((x) << 6)
#define R300_ALU_ALPHA_ADDR2(x) ((x) << 12)
#define R300_ALU_ALPHA_ADDRD(x) ((x) << 18)
#define R300_ALU_ALPHA_OMASK(x) ((x) << 24)
#define R300_ALU_ALPHA_MASK_A 1
#define R300_ALU_ALPHA_TARGET_A (0 << 25)
#define R300_ALU_ALPHA_OMASK_W(x) ((x) << 27)
#define R300_ALU_ALPHA_MASK_NONE 0
#define R300_US_ALU_ALPHA_INST_0 0x49c0
#define R300_US_ALU_ALPHA_INST(x) (R300_US_ALU_ALPHA_INST_0 + (x)*4)
#define R300_ALU_ALPHA_SEL_A(x) ((x) << 0)
#define R300_ALU_ALPHA_SRC0_A 9
#define R300_ALU_ALPHA_MOD_A(x) ((x) << 5)
#define R300_ALU_ALPHA_MOD_NOP 0
#define R300_ALU_ALPHA_SEL_B(x) ((x) << 7)
#define R300_ALU_ALPHA_1_0 17
#define R300_ALU_ALPHA_MOD_B(x) ((x) << 12)
#define R300_ALU_ALPHA_SEL_C(x) ((x) << 14)
#define R300_ALU_ALPHA_0_0 16
#define R300_ALU_ALPHA_MOD_C(x) ((x) << 19)
#define R300_ALU_ALPHA_OP(x) ((x) << 23)
#define R300_ALU_ALPHA_OP_MAD 0
#define R300_ALU_ALPHA_OMOD(x) ((x) << 27)
#define R300_ALU_ALPHA_OMOD_NONE 0
#define R300_ALU_ALPHA_CLAMP (1 << 30)
#define R300_RB3D_COLOROFFSET0 0x4e28
#define R300_RB3D_COLORPITCH0 0x4e38
#define R300_COLORFORMAT_ARGB8888 (6 << 21)
#define R300_COLORFORMAT_RGB565 (4 << 21)       /* (RX5: X.org's) */
#define R300_VTX_W0_FMT (1 << 10)               /* (VAP_VTE_CNTL: the vertex's w is 1/w: perspective-correct varyings) */
#define R300_TX_CLAMP_MIRROR 1
#define R300_TX_CLAMP_CLAMP_GL 6                /* (GL_CLAMP: the border colour's share at the edge under linear) */
#define R300_ALU_ALPHA_MOD_NEG 1
#define R300_RB3D_BLENDCNTL 0x4e04
#define R300_SC_SCISSOR0 0x43e0
#define R300_SCISSOR_X_SHIFT 0
#define R300_SCISSOR_Y_SHIFT 13
#define R300_SC_SCISSOR1 0x43e4
#define RADEON_SE_VF_CNTL 0x2084
#define RADEON_VF_PRIM_TYPE_TRIANGLE_LIST 4
#define RADEON_VF_PRIM_WALK_DATA (3<<4)
#define RADEON_VF_NUM_VERTICES_SHIFT 16
#define RADEON_VF_PRIM_WALK_INDEX (1u << 4)       /* (D6: as regs3d_radeon.h's) */
#define RADEON_VF_PRIM_WALK_LIST (2u << 4)
#define RADEON_VF_INDEX_SIZE_SHIFT 11
#define RADEON_SE_PORT_DATA0 0x2000

/* From Mesa's r300_reg.h */
#define R300_VAP_PVS_UPLOAD_DATA 0x2208      /* (the vertex program's words, as Mesa's r300 drivers upload them (X.org's 0x2204, VECTOR_DATA_REG, left every input reading the first stream)) */
#define R300_VAP_INPUT_CNTL_0 0x2180      /* (X.org's VAP_VTX_STATE_CNTL; Mesa writes 0x5555 for every draw) */
#define R300_VAP_INPUT_CNTL_1 0x2184      /* (the components the vertex assembly takes) */
#define R300_INPUT_CNTL_POS 0x00000001
#define R300_INPUT_CNTL_COLOR 0x00000004
#define R300_INPUT_CNTL_TC0 0x00000400
#define R300_VAP_VF_MAX_VTX_INDX 0x2134      /* (r300g: n - 1 before an immediate draw) */
#define R300_VAP_VF_MIN_VTX_INDX 0x2138
#define R300_VAP_PVS_VTX_TIMEOUT_REG 0x2288      /* (r300g writes 0xFFFF; Mesa 7's VAP_UNKNOWN_2288) */

/* The depth and stencil block (ZB) beyond X.org's three: Mesa 7.0.3's r300_reg.h has the registers with their bits
 * guessed; their meanings as AMD's public R5xx acceleration reference gives them (the R300's ZB is the same), the
 * format and pitch confirmed by r300g's stream on bench F (Z16, 0x4F10 = 0; a pitch in pixels, tiles above bit 16). */
#define R300_ZB_STENCIL_ENABLE (1u << 0)        /* RB3D_ZCNTL (ZB_CNTL) */
#define R300_ZB_Z_ENABLE (1u << 1)
#define R300_ZB_ZWRITE_ENABLE (1u << 2)
#define R300_ZB_ZFUNC_SHIFT 0                   /* RB3D_ZSTENCILCNTL: the depth test, then the stencil's */
#define R300_ZB_SFUNC_SHIFT 3
#define R300_ZB_SFAIL_SHIFT 6
#define R300_ZB_SZPASS_SHIFT 9
#define R300_ZB_SZFAIL_SHIFT 12
#define R300_ZS_NEVER 0                         /* (the functions, NOT in GL's order) */
#define R300_ZS_LESS 1
#define R300_ZS_LEQUAL 2
#define R300_ZS_EQUAL 3
#define R300_ZS_GEQUAL 4
#define R300_ZS_GREATER 5
#define R300_ZS_NOTEQUAL 6
#define R300_ZS_ALWAYS 7
#define R300_ZB_STENCILREFMASK 0x4f08           /* reference 7:0, test mask 15:8, write mask 23:16 */
#define R300_ZB_FORMAT 0x4f10
#define R300_DEPTHFORMAT_16BIT_INT_Z 0
#define R300_DEPTHFORMAT_24BIT_INT_Z_8BIT_STENCIL 2
#define R300_ZB_DEPTHOFFSET 0x4f20
#define R300_ZB_DEPTHPITCH 0x4f24               /* the pitch in pixels; macro tiles bit 16, micro tiles 17-18 */
#define R300_ZB_DEPTHCLEARVALUE 0x4f28

/* RX3: the texture units and the fragment program's texture instructions (X.org's radeon_reg.h, by hand). */
#define R300_TX_FILTER0_0 0x4400                /* (unit n: + 4 n, as the rest) */
#define R300_TX_CLAMP_S(x) ((x) << 0)
#define R300_TX_CLAMP_T(x) ((x) << 3)
#define R300_TX_CLAMP_WRAP 0
#define R300_TX_CLAMP_CLAMP_LAST 2
#define R300_TX_MAG_FILTER_NEAREST (1 << 9)
#define R300_TX_MIN_FILTER_NEAREST (1 << 11)
#define R300_TX_MAG_FILTER_LINEAR (2 << 9)
#define R300_TX_MIN_FILTER_LINEAR (2 << 11)
#define R300_TX_ID_SHIFT 28
#define R300_TX_MIN_FILTER_SHIFT 11             /* (Mesa 7.0.3: the min filter bits 11-12, the mip filter 13-14) */
#define R300_TX_MIP_FILTER_SHIFT 13
#define R300_TX_MAX_MIP_LEVEL_SHIFT 26          /* (TX_FORMAT0: the levels - 1, without TXPITCH_EN) */
#define R300_TX_FILTER1_0 0x4440
#define R300_LOD_BIAS_SHIFT 3                   /* (TX_FILTER1: signed, 32nds of a level; Mesa's r300_reg.h) */
#define R300_LOD_BIAS_MASK 0x1ff8
#define R300_TX_FORMAT0_0 0x4480
#define R300_TXWIDTH_SHIFT 0
#define R300_TXHEIGHT_SHIFT 11
#define R300_TXPITCH_EN (1u << 31)
#define R300_TX_FORMAT_CUBIC_MAP (2u << 25)      /* (D10b, TX_FORMAT1: Mesa 20.3.5's r300_reg.h) */
#define R300_TX_FORMAT1_0 0x44c0
#define R300_TX_FORMAT_W8Z8Y8X8 0xC
#define R300_TX_FORMAT_X8 0x0                   /* (RX5's further formats, X.org's) */
#define R300_TX_FORMAT_Y8X8 0x3
#define R300_TX_FORMAT_Z5Y6X5 0x6
#define R300_TX_FORMAT_W4Z4Y4X4 0xA
#define R300_TX_FORMAT_W1Z5Y5X5 0xB
#define R300_TX_FORMAT_DXT1 0xF                 /* (S3TC: Mesa 20.3.5's r300_texture.c, MIT) */
#define R300_TX_FORMAT_DXT3 0x10
#define R300_TX_FORMAT_DXT5 0x11
#define R300_TX_FORMAT_X16 0x1                  /* (D10: depth textures; Mesa 20.3.5's r300_reg.h) */
#define R300_TX_FORMAT_Y16X16 0x4
#define R300_TX_FORMAT_Y8X24 0x6                /* (the R500's, with TX_FORMAT2's MSB) */
#define R500_TXFORMAT_MSB (1u << 14)
#define R300_TX_CLAMP_CLAMP_BORDER 6              /* (Mesa's CLAMP_TO_BORDER: 4 is GL_CLAMP; t52 on the X700) */
#define R300_TEX_INST_PROJ 3
#define R300_ALU_RGB_OP_CMP 8                   /* (C >= 0 ? A : B) */
#define R300_ALU_ALPHA_OP_CMP 6
#define R300_ALU_ALPHA_OP_RCP 10
#define R300_ALU_ALPHA_SRC0_B 2
#define R300_ALU_RGB_SRC1_RRR 5
#define R300_TX_FORMAT_X 0
#define R300_TX_FORMAT_Y 1
#define R300_TX_FORMAT_Z 2
#define R300_TX_FORMAT_W 3
#define R300_TX_FORMAT_ZERO 4
#define R300_TX_FORMAT_ONE 5
#define R300_TX_FORMAT_B_SHIFT 18
#define R300_TX_FORMAT_G_SHIFT 15
#define R300_TX_FORMAT_R_SHIFT 12
#define R300_TX_FORMAT_A_SHIFT 9
#define R300_EASY_TX_FORMAT(B, G, R, A, FMT) (((R300_TX_FORMAT_##B) << R300_TX_FORMAT_B_SHIFT) |                     \
                                              ((R300_TX_FORMAT_##G) << R300_TX_FORMAT_G_SHIFT) |                     \
                                              ((R300_TX_FORMAT_##R) << R300_TX_FORMAT_R_SHIFT) |                     \
                                              ((R300_TX_FORMAT_##A) << R300_TX_FORMAT_A_SHIFT) | (R300_TX_FORMAT_##FMT))
#define R300_TX_FORMAT2_0 0x4500                /* the pitch in texels - 1 (with TXPITCH_EN) */
#define R300_TX_OFFSET_0 0x4540
#define R300_TX_BORDER_COLOR_0 0x45c0
#define R300_FIRST_TEX (1 << 3)                 /* (US_CONFIG: the program starts with its texture instructions) */
#define R300_US_TEX_INST_0 0x4620
#define R300_US_TEX_INST(x) (R300_US_TEX_INST_0 + (x) * 4)
#define R300_TEX_SRC_ADDR(x) ((x) << 0)
#define R300_TEX_DST_ADDR(x) ((x) << 6)
#define R300_TEX_ID(x) ((x) << 11)
#define R300_TEX_INST(x) ((x) << 15)
#define R300_TEX_INST_LD 1
/* RX3's general path: the third and fourth streams, the ALU's write masks, sources and presubtract (X.org). */
#define R300_VAP_PROG_STREAM_CNTL_1 0x2154      /* (streams 2 and 3, laid out as CNTL_0's 0 and 1) */
#define R300_VAP_PROG_STREAM_CNTL_2 0x2158      /* (streams 4 and 5; Mesa's r300_reg.h) */
#define R300_VAP_PROG_STREAM_CNTL_EXT_2 0x21e8
#define R300_LAST_VEC_0 (1 << 13)
#define R300_INPUT_CNTL_TC1 0x00000800          /* (Mesa's; TC2 0x1000 is its guess) */
#define R300_ALU_RGB_WMASK(x) ((x) << 23)
#define R300_ALU_RGB_MASK_RGB 7
#define R300_ALU_RGB_SRC1_RGB 4
#define R300_ALU_RGB_SRC2_RGB 8
#define R300_ALU_RGB_SRC1_AAA 13
#define R300_ALU_RGB_SRCP_RGB 15
#define R300_ALU_RGB_SRCP_OP(x) ((x) << 21)
#define R300_ALU_RGB_SRCP_OP_RGB1_MINUS_RGB0 1
#define R300_ALU_ALPHA_WMASK(x) ((x) << 23)
#define R300_ALU_ALPHA_SRC1_A 10
#define R300_ALU_ALPHA_SRC2_A 11
#define R300_ALU_RGB_MOD_NEG 1                  /* (an operand negated) */
#define R300_ALU_RGB_SRC0_RRR 1
#define R300_ALU_RGB_SRC0_AAA 12
#define R300_ALU_ALPHA_SRC0_R 0                 /* (the alpha half's operands may take a source's r, g or b) */
#define R300_ALU_ALPHA_SRC1_R 3
#define R300_ALU_ALPHA_SRC1_G 4
#define R300_ALU_ALPHA_SRC2_R 6
#define R300_ALU_RGB_0_5 22
#define R300_ALU_ALPHA_0_5 18
#define R300_ALU_RGB_SRC2_AAA 14
#define R300_ALU_ALPHA_OP_EX2 8
#define R300_ALU_ALPHA_OP_DP 1                  /* (the alpha half takes the RGB half's dot product) */
#define R300_ALU_RGB_OP_DP3 1
/* Blending and the alpha test (Mesa 7.0.3's r300_reg.h; X.org names BLENDCNTL's bits 0-2) */
#define R300_BLEND_ENABLE_BITS 7u               /* (BLENDCNTL: enable, separate alpha, read: Mesa's ENABLE | UNKNOWN) */
#define R300_COMB_FCN_ADD_CLAMP (0 << 12)
#define R300_SRC_BLEND_SHIFT 16
#define R300_DST_BLEND_SHIFT 24
#define R300_BLEND_GL_ZERO 32                   /* (then ONE, SRC_COLOR, ONE_MINUS_SRC_COLOR, DST_COLOR, ONE_MINUS_DST_COLOR, */
#define R300_BLEND_GL_ONE 33                    /*  SRC_ALPHA, ONE_MINUS_SRC_ALPHA, DST_ALPHA, ONE_MINUS_DST_ALPHA, */
#define R300_BLEND_GL_SRC_COLOR 34              /*  SRC_ALPHA_SATURATE: 32 to 42) */
#define R300_BLEND_GL_DST_COLOR 36
#define R300_BLEND_GL_SRC_ALPHA 38
#define R300_BLEND_GL_ONE_MINUS_SRC_ALPHA 39
#define R300_ALPHA_TEST_ENABLE (1 << 11)        /* FG_ALPHA_FUNC: the reference 7:0, the function 10:8 (GL's order) */
#define R300_ALU_RGB_CONST(x) ((uint32_t)(x) | (1u << 5))  /* (an ALU address of a constant, not a temp) */
#define R300_ALU_ALPHA_CONST(x) ((uint32_t)(x) | (1u << 5))
#define R300_PFS_PARAM_0_X 0x4c00               /* (Mesa's: fragment constant k's x at + 16 k, then y, z, w; 24-bit floats) */

/* (D6: the card's own transform; Mesa 20.3.5's r300_reg.h) */
#define R300_VPORT_X_SCALE_ENA (1 << 0)
#define R300_VPORT_X_OFFSET_ENA (1 << 1)
#define R300_VPORT_Y_SCALE_ENA (1 << 2)
#define R300_VPORT_Y_OFFSET_ENA (1 << 3)
#define R300_VPORT_Z_SCALE_ENA (1 << 4)
#define R300_VPORT_Z_OFFSET_ENA (1 << 5)
#define R300_SE_VPORT_XSCALE 0x1D98
#define R300_SE_VPORT_XOFFSET 0x1D9C
#define R300_SE_VPORT_YSCALE 0x1DA0
#define R300_SE_VPORT_YOFFSET 0x1DA4
#define R300_SE_VPORT_ZSCALE 0x1DA8
#define R300_SE_VPORT_ZOFFSET 0x1DAC
#define R300_PS_UCP_MODE_CLIP_AS_TRIFAN (3 << 14)
#define R300_CULL_FRONT (1 << 0)
#define R300_CULL_BACK (1 << 1)
#define R300_FRONT_FACE_CCW (0 << 2)
#define R300_FRONT_FACE_CW (1 << 2)
#endif
