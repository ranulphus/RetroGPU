/* r300tri.c - the R300 family's 3D engine by plain register writes (docs/radeon.md's R300 part, RX2: bench F's
 * X550, an RV370). No fixed function: every vertex goes through a vertex program (the RV370 has the vertex
 * engine, so it is given one rather than the bypass that X.org keeps for chips without it), every pixel through a
 * fragment program. RX2's first: a Gouraud triangle, its colour passed through both.
 *
 * The sequences after X.org's xf86-video-ati 6.14.6 (MIT): radeon_commonfuncs.c's RADEONInit3DEngine (R300 part)
 * for the engine's defaults, radeon_exa_render.c's R300PrepareComposite for a draw's state and its MMIO path for
 * the draw itself (SE_VF_CNTL, then each vertex's floats into SE_PORT_DATA0); the colour's route through the
 * rasteriser and the one-instruction fragment program after Mesa 7.0.3's r300 driver (r300_ioctl.c's
 * r300EmitClearState, MIT). Register names and values: regs_r300.h, taken from xf86-video-ati's radeon_reg.h. */
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs_r300.h"
#include "mga/sys.h"
#include <string.h>

/* (a register write through the engine's FIFO: room for it first, bounded) */
static void out(uint32_t reg, uint32_t v)
{
    uint32_t t0 = sys_time_us();
    while ((radeon_rd(RADEON_RBBM_STATUS) & RADEON_RBBM_FIFOCNT_MASK) < 1 && sys_time_us() - t0 < 200000u)
        ;
    radeon_wr(reg, v);
}

static void outf(uint32_t reg, float f)
{
    union { float f; uint32_t u; } v;
    v.f = f;
    out(reg, v.u);
}

/* The engine's defaults: RADEONInit3DEngine's R300 part, without its preloaded vertex programs (RX2 loads its
 * own) and with one quad pipe (an RV3xx). */
void r300_3d_init(void)
{
    out(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_3D_IDLECLEAN);
    out(R300_GB_TILE_CONFIG, R300_ENABLE_TILING | R300_TILE_SIZE_16 | R300_PIPE_COUNT_RV350);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_3D_IDLECLEAN);
    out(R300_GB_SELECT, 0);
    out(R300_GB_ENABLE, 0);
    out(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_3D_IDLECLEAN);
    out(R300_GB_AA_CONFIG, 0);
    out(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    out(R300_GB_MSPOS0, (6u << R300_MS_X0_SHIFT) | (6u << R300_MS_Y0_SHIFT) | (6u << R300_MS_X1_SHIFT) |
                        (6u << R300_MS_Y1_SHIFT) | (6u << R300_MS_X2_SHIFT) | (6u << R300_MS_Y2_SHIFT) |
                        (6u << R300_MSBD0_Y_SHIFT) | (6u << R300_MSBD0_X_SHIFT));
    out(R300_GB_MSPOS1, (6u << R300_MS_X3_SHIFT) | (6u << R300_MS_Y3_SHIFT) | (6u << R300_MS_X4_SHIFT) |
                        (6u << R300_MS_Y4_SHIFT) | (6u << R300_MS_X5_SHIFT) | (6u << R300_MS_Y5_SHIFT) |
                        (6u << R300_MSBD1_SHIFT));
    out(R300_GA_ENHANCE, R300_GA_DEADLOCK_CNTL | R300_GA_FASTSYNC_CNTL);
    out(R300_GA_POLY_MODE, R300_FRONT_PTYPE_TRIANGE | R300_BACK_PTYPE_TRIANGE);
    out(R300_GA_ROUND_MODE, R300_GEOMETRY_ROUND_NEAREST | R300_COLOR_ROUND_NEAREST);
    out(R300_GA_COLOR_CONTROL, R300_RGB0_SHADING_GOURAUD | R300_ALPHA0_SHADING_GOURAUD | R300_RGB1_SHADING_GOURAUD |
                               R300_ALPHA1_SHADING_GOURAUD | R300_RGB2_SHADING_GOURAUD | R300_ALPHA2_SHADING_GOURAUD |
                               R300_RGB3_SHADING_GOURAUD | R300_ALPHA3_SHADING_GOURAUD);
    out(R300_GA_OFFSET, 0);
    out(R300_SU_TEX_WRAP, 0);
    out(R300_SU_POLY_OFFSET_ENABLE, 0);
    out(R300_SU_CULL_MODE, R300_FACE_NEG);
    out(R300_SU_DEPTH_SCALE, 0x4B7FFFFFu);
    out(R300_SU_DEPTH_OFFSET, 0);
    /* the vertex engine on (a chip with TCL): its slots and controllers, two FPUs on an RV3xx */
    out(R300_VAP_VTX_STATE_CNTL, 0);
    out(R300_VAP_PVS_STATE_FLUSH_REG, 0);
    out(R300_VAP_CNTL_STATUS, 0);
    out(R300_VAP_CNTL, (5u << R300_PVS_NUM_SLOTS_SHIFT) | (5u << R300_PVS_NUM_CNTLRS_SHIFT) |
                       (9u << R300_VF_MAX_VTX_NUM_SHIFT) | (2u << R300_PVS_NUM_FPUS_SHIFT));
    out(R300_VAP_PVS_STATE_FLUSH_REG, 0);
    out(R300_VAP_VTE_CNTL, R300_VTX_XY_FMT | R300_VTX_Z_FMT);
    out(R300_VAP_PSC_SGN_NORM_CNTL, 0);
    out(R300_VAP_PROG_STREAM_CNTL_EXT_0,
        (R300_SWIZZLE_SELECT_X << R300_SWIZZLE_SELECT_X_0_SHIFT) | (R300_SWIZZLE_SELECT_Y << R300_SWIZZLE_SELECT_Y_0_SHIFT) |
        (R300_SWIZZLE_SELECT_Z << R300_SWIZZLE_SELECT_Z_0_SHIFT) | (R300_SWIZZLE_SELECT_W << R300_SWIZZLE_SELECT_W_0_SHIFT) |
        ((R300_WRITE_ENA_X | R300_WRITE_ENA_Y | R300_WRITE_ENA_Z | R300_WRITE_ENA_W) << R300_WRITE_ENA_0_SHIFT) |
        (R300_SWIZZLE_SELECT_X << R300_SWIZZLE_SELECT_X_1_SHIFT) | (R300_SWIZZLE_SELECT_Y << R300_SWIZZLE_SELECT_Y_1_SHIFT) |
        (R300_SWIZZLE_SELECT_Z << R300_SWIZZLE_SELECT_Z_1_SHIFT) | (R300_SWIZZLE_SELECT_W << R300_SWIZZLE_SELECT_W_1_SHIFT) |
        ((R300_WRITE_ENA_X | R300_WRITE_ENA_Y | R300_WRITE_ENA_Z | R300_WRITE_ENA_W) << R300_WRITE_ENA_1_SHIFT));
    out(R300_VAP_PROG_STREAM_CNTL_EXT_1,
        (R300_SWIZZLE_SELECT_X << R300_SWIZZLE_SELECT_X_2_SHIFT) | (R300_SWIZZLE_SELECT_Y << R300_SWIZZLE_SELECT_Y_2_SHIFT) |
        (R300_SWIZZLE_SELECT_Z << R300_SWIZZLE_SELECT_Z_2_SHIFT) | (R300_SWIZZLE_SELECT_W << R300_SWIZZLE_SELECT_W_2_SHIFT) |
        ((R300_WRITE_ENA_X | R300_WRITE_ENA_Y | R300_WRITE_ENA_Z | R300_WRITE_ENA_W) << R300_WRITE_ENA_2_SHIFT));
    out(R300_VAP_PVS_FLOW_CNTL_OPC, 0);
    out(R300_VAP_GB_VERT_CLIP_ADJ, 0x3F800000u);
    out(R300_VAP_GB_VERT_DISC_ADJ, 0x3F800000u);
    out(R300_VAP_GB_HORZ_CLIP_ADJ, 0x3F800000u);
    out(R300_VAP_GB_HORZ_DISC_ADJ, 0x3F800000u);
    out(R300_VAP_CLIP_CNTL, R300_CLIP_DISABLE);
    /* the fragment side's defaults: outputs 1-3 unused, no fog, no alpha test, no blending, no depth, every channel
     * written, no dithering */
    out(R300_US_W_FMT, 0);
    out(R300_US_OUT_FMT_1, R300_OUT_FMT_UNUSED | R300_OUT_FMT_C0_SEL_BLUE | R300_OUT_FMT_C1_SEL_GREEN |
                           R300_OUT_FMT_C2_SEL_RED | R300_OUT_FMT_C3_SEL_ALPHA);
    out(R300_US_OUT_FMT_2, R300_OUT_FMT_UNUSED | R300_OUT_FMT_C0_SEL_BLUE | R300_OUT_FMT_C1_SEL_GREEN |
                           R300_OUT_FMT_C2_SEL_RED | R300_OUT_FMT_C3_SEL_ALPHA);
    out(R300_US_OUT_FMT_3, R300_OUT_FMT_UNUSED | R300_OUT_FMT_C0_SEL_BLUE | R300_OUT_FMT_C1_SEL_GREEN |
                           R300_OUT_FMT_C2_SEL_RED | R300_OUT_FMT_C3_SEL_ALPHA);
    out(R300_FG_DEPTH_SRC, 0);
    out(R300_FG_FOG_BLEND, 0);
    out(R300_FG_ALPHA_FUNC, 0);
    out(R300_RB3D_ABLENDCNTL, 0);
    out(R300_RB3D_ZSTENCILCNTL, 0);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    out(R300_RB3D_BW_CNTL, 0);
    out(R300_RB3D_ZCNTL, 0);
    out(R300_RB3D_ZTOP, 0);
    out(R300_RB3D_ROPCNTL, 0);
    out(R300_RB3D_AARESOLVE_CTL, 0);
    out(R300_RB3D_COLOR_CHANNEL_MASK, R300_BLUE_MASK_EN | R300_GREEN_MASK_EN | R300_RED_MASK_EN | R300_ALPHA_MASK_EN);
    out(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
    out(R300_RB3D_CCTL, 0);
    out(R300_RB3D_DITHER_CTL, 0);
    out(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
    /* the rasteriser's edges and the guard band (an R300's clip has the offset 1440) */
    out(R300_SC_EDGERULE, 0xA5294A5u);
    out(R300_SC_CLIP_0_A, (1440u << R300_CLIP_X_SHIFT) | (1440u << R300_CLIP_Y_SHIFT));
    out(R300_SC_CLIP_0_B, (4080u << R300_CLIP_X_SHIFT) | (4080u << R300_CLIP_Y_SHIFT));
    out(R300_SC_CLIP_RULE, 0xAAAAu);
    out(R300_SC_SCREENDOOR, 0xFFFFFFu);
    out(R300_TX_INVALTAGS, 0);
    out(R300_TX_ENABLE, 0);
}

/* A stream's swizzle (x, y, z, w as they come) and its four components written, for stream n of a pair (the
 * EXT register's half: n 0 the low, 1 the high) */
#define STREAM_XYZW(n) (((R300_SWIZZLE_SELECT_X << R300_SWIZZLE_SELECT_X_0_SHIFT) |                                    \
                         (R300_SWIZZLE_SELECT_Y << R300_SWIZZLE_SELECT_Y_0_SHIFT) |                                    \
                         (R300_SWIZZLE_SELECT_Z << R300_SWIZZLE_SELECT_Z_0_SHIFT) |                                    \
                         (R300_SWIZZLE_SELECT_W << R300_SWIZZLE_SELECT_W_0_SHIFT) |                                    \
                         ((R300_WRITE_ENA_X | R300_WRITE_ENA_Y | R300_WRITE_ENA_Z | R300_WRITE_ENA_W)                  \
                          << R300_WRITE_ENA_0_SHIFT)) << ((n) * 16))

/* One vertex-program instruction: the destination word and three sources. */
/* (through UPLOAD_DATA, 0x2208, as Mesa's r300 drivers upload them, captured from r300g on bench F's own card:
 * through X.org's VECTOR_DATA_REG, 0x2204, the instructions ran but every input read the first stream) */
static void pvs(uint32_t dst, uint32_t s0, uint32_t s1, uint32_t s2)
{
    out(R300_VAP_PVS_UPLOAD_DATA, dst);
    out(R300_VAP_PVS_UPLOAD_DATA, s0);
    out(R300_VAP_PVS_UPLOAD_DATA, s1);
    out(R300_VAP_PVS_UPLOAD_DATA, s2);
}

#define SRC_IN(n, x, y, z, w) (R300_PVS_SRC_REG_TYPE(R300_PVS_SRC_REG_INPUT) | R300_PVS_SRC_OFFSET(n) |              \
                               R300_PVS_SRC_SWIZZLE_X(x) | R300_PVS_SRC_SWIZZLE_Y(y) | R300_PVS_SRC_SWIZZLE_Z(z) |   \
                               R300_PVS_SRC_SWIZZLE_W(w))
/* An unused source: every component forced to 0, from the SAME input register as the instruction's real source.
 * An instruction reads one input register: with its other sources naming input 0, an instruction meant to read
 * input 1 read input 0 instead (every colour came out as the position: RX2, 2026-11-25; r300g's own words name
 * the same register in all three). */
#define SRC_ZERO(n) SRC_IN(n, R300_PVS_SRC_SELECT_FORCE_0, R300_PVS_SRC_SELECT_FORCE_0, R300_PVS_SRC_SELECT_FORCE_0,   \
                           R300_PVS_SRC_SELECT_FORCE_0)
#define DST_OUT(n) (R300_PVS_DST_OPCODE(R300_VE_ADD) | R300_PVS_DST_REG_TYPE(R300_PVS_DST_REG_OUT) |                  \
                    R300_PVS_DST_OFFSET(n) | R300_PVS_DST_WE_X | R300_PVS_DST_WE_Y | R300_PVS_DST_WE_Z |                \
                    R300_PVS_DST_WE_W)

/* The state for a draw of Gouraud vertices (x, y, z, w, then r, g, b, a: eight floats, window coordinates) into
 * the 32-bit surface at off (bytes into the memory), pitch_bytes a row, w x h pixels: the vertex program (out 0 =
 * in 0, out 1 = in 1), the vertex streams, the rasteriser's colour route, the fragment program (the colour out),
 * the colour buffer and its scissors, no blending. */
void r300_tri0_state(uint32_t off, int pitch_bytes, int w, int h)
{
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_3D_IDLECLEAN);
    out(R300_VAP_PVS_STATE_FLUSH_REG, 0);
    out(R300_VAP_PVS_VTX_TIMEOUT_REG, 0xFFFFu);
    out(R300_VAP_PSC_SGN_NORM_CNTL, 0xAAAAAAAAu);
    /* two streams of four floats (no SIGNED, as r300g has them), into inputs 0 and 1, written before the vertex
     * program as r300g orders them (after it, the second stream never reached its input: RX2, 2026-11-25) */
    out(R300_VAP_PROG_STREAM_CNTL_0, (R300_DATA_TYPE_FLOAT_4 << R300_DATA_TYPE_0_SHIFT) | (0u << R300_DST_VEC_LOC_0_SHIFT) |
                                     (R300_DATA_TYPE_FLOAT_4 << R300_DATA_TYPE_1_SHIFT) | (1u << R300_DST_VEC_LOC_1_SHIFT) |
                                     R300_LAST_VEC_1);
    out(R300_VAP_PROG_STREAM_CNTL_EXT_0, STREAM_XYZW(0) | STREAM_XYZW(1));
    /* the vertex program: out 0 = in 0 (the position), out 1 = in 1 (the colour); its words through UPLOAD_DATA */
    out(R300_VAP_PVS_CODE_CNTL_0, (0u << R300_PVS_FIRST_INST_SHIFT) | (0u << R300_PVS_XYZW_VALID_INST_SHIFT) |
                                  (1u << R300_PVS_LAST_INST_SHIFT));
    out(R300_VAP_PVS_CODE_CNTL_1, 1u << R300_PVS_LAST_VTX_SRC_INST_SHIFT);
    out(R300_VAP_PVS_VECTOR_INDX_REG, R300_PVS_VECTOR_INST_INDEX(0));
    pvs(DST_OUT(0), SRC_IN(0, R300_PVS_SRC_SELECT_X, R300_PVS_SRC_SELECT_Y, R300_PVS_SRC_SELECT_Z, R300_PVS_SRC_SELECT_W),
        SRC_ZERO(0), SRC_ZERO(0));
    pvs(DST_OUT(1), SRC_IN(1, R300_PVS_SRC_SELECT_X, R300_PVS_SRC_SELECT_Y, R300_PVS_SRC_SELECT_Z, R300_PVS_SRC_SELECT_W),
        SRC_ZERO(1), SRC_ZERO(1));
    out(R300_VAP_PVS_FLOW_CNTL_OPC, 0);
    out(R300_VAP_PVS_CONST_CNTL, R300_PVS_CONST_BASE_OFFSET(0) | R300_PVS_MAX_CONST_ADDR(0));
    out(R300_VAP_INPUT_CNTL_0, 0x5555u);
    out(R300_VAP_INPUT_CNTL_1, R300_INPUT_CNTL_POS | R300_INPUT_CNTL_TC0);      /* (the second as texture coord 0) */
    /* The colour leaves the vertex program as texture coordinate 0 (four components) and crosses the rasteriser
     * on the texture interpolators into the fragment program's temp 0, as r300g carries every varying. As colour 0
     * (VAP_OUT_VTX_FMT_0's COLOR_0, the rasteriser's colour route) the position arrived instead, whatever the
     * vertex program wrote: RX2, 2026-11-25, found by r300g's own command stream on this card. */
    out(R300_VAP_OUT_VTX_FMT_0, R300_VTX_POS_PRESENT);
    out(R300_VAP_OUT_VTX_FMT_1, 4u << R300_TEX_0_COMP_CNT_SHIFT);
    out(R300_TX_ENABLE, 0);
    out(R300_RS_COUNT, (4u << R300_RS_COUNT_IT_COUNT_SHIFT) | R300_RS_COUNT_HIRES_EN);
    out(R300_RS_INST_COUNT, R300_INST_COUNT_RS(0));
    out(R300_RS_IP_0, R300_RS_TEX_PTR(0) | R300_RS_SEL_S(R300_RS_SEL_C0) | R300_RS_SEL_T(R300_RS_SEL_C1) |
                      R300_RS_SEL_R(R300_RS_SEL_C2) | R300_RS_SEL_Q(R300_RS_SEL_C3));
    out(R300_RS_INST_0, R300_INST_TEX_ID(0) | R300_RS_INST_TEX_CN_WRITE | R300_INST_TEX_ADDR(0));
    /* the fragment program: no texture, one ALU instruction, out = temp 0 * 1 + 0 (RGB and alpha), clamped */
    out(R300_US_CONFIG, 0u << R300_NLEVEL_SHIFT);
    out(R300_US_PIXSIZE, 0);
    out(R300_US_CODE_OFFSET, R300_ALU_CODE_OFFSET(0) | R300_ALU_CODE_SIZE(0) | R300_TEX_CODE_OFFSET(0) |
                             R300_TEX_CODE_SIZE(0));
    out(R300_US_CODE_ADDR_0, R300_ALU_START(0) | R300_ALU_SIZE(0) | R300_TEX_START(0) | R300_TEX_SIZE(0));
    out(R300_US_CODE_ADDR_1, R300_ALU_START(0) | R300_ALU_SIZE(0) | R300_TEX_START(0) | R300_TEX_SIZE(0));
    out(R300_US_CODE_ADDR_2, R300_ALU_START(0) | R300_ALU_SIZE(0) | R300_TEX_START(0) | R300_TEX_SIZE(0));
    out(R300_US_CODE_ADDR_3, R300_ALU_START(0) | R300_ALU_SIZE(0) | R300_TEX_START(0) | R300_TEX_SIZE(0) |
                             R300_RGBA_OUT);
    out(R300_US_OUT_FMT_0, R300_OUT_FMT_C4_8 | R300_OUT_FMT_C0_SEL_BLUE | R300_OUT_FMT_C1_SEL_GREEN |
                           R300_OUT_FMT_C2_SEL_RED | R300_OUT_FMT_C3_SEL_ALPHA);
    out(R300_US_ALU_RGB_ADDR(0), R300_ALU_RGB_ADDR0(0) | R300_ALU_RGB_ADDR1(0) | R300_ALU_RGB_ADDR2(0) |
                                 R300_ALU_RGB_ADDRD(0) |
                                 R300_ALU_RGB_OMASK(R300_ALU_RGB_MASK_R | R300_ALU_RGB_MASK_G | R300_ALU_RGB_MASK_B) |
                                 R300_ALU_RGB_TARGET_A);
    out(R300_US_ALU_RGB_INST(0), R300_ALU_RGB_SEL_A(R300_ALU_RGB_SRC0_RGB) |
                                 R300_ALU_RGB_MOD_A(R300_ALU_RGB_MOD_NOP) |
                                 R300_ALU_RGB_SEL_B(R300_ALU_RGB_1_0) | R300_ALU_RGB_MOD_B(R300_ALU_RGB_MOD_NOP) |
                                 R300_ALU_RGB_SEL_C(R300_ALU_RGB_0_0) | R300_ALU_RGB_MOD_C(R300_ALU_RGB_MOD_NOP) |
                                 R300_ALU_RGB_OP(R300_ALU_RGB_OP_MAD) | R300_ALU_RGB_OMOD(R300_ALU_RGB_OMOD_NONE) |
                                 R300_ALU_RGB_CLAMP);
    out(R300_US_ALU_ALPHA_ADDR(0), R300_ALU_ALPHA_ADDR0(0) | R300_ALU_ALPHA_ADDR1(0) | R300_ALU_ALPHA_ADDR2(0) |
                                   R300_ALU_ALPHA_ADDRD(0) | R300_ALU_ALPHA_OMASK(R300_ALU_ALPHA_MASK_A) |
                                   R300_ALU_ALPHA_TARGET_A | R300_ALU_ALPHA_OMASK_W(R300_ALU_ALPHA_MASK_NONE));
    out(R300_US_ALU_ALPHA_INST(0), R300_ALU_ALPHA_SEL_A(R300_ALU_ALPHA_SRC0_A) |
                                   R300_ALU_ALPHA_MOD_A(R300_ALU_ALPHA_MOD_NOP) |
                                   R300_ALU_ALPHA_SEL_B(R300_ALU_ALPHA_1_0) | R300_ALU_ALPHA_MOD_B(R300_ALU_ALPHA_MOD_NOP) |
                                   R300_ALU_ALPHA_SEL_C(R300_ALU_ALPHA_0_0) | R300_ALU_ALPHA_MOD_C(R300_ALU_ALPHA_MOD_NOP) |
                                   R300_ALU_ALPHA_OP(R300_ALU_ALPHA_OP_MAD) |
                                   R300_ALU_ALPHA_OMOD(R300_ALU_ALPHA_OMOD_NONE) | R300_ALU_ALPHA_CLAMP);
    /* the colour buffer (ARGB8888, linear), the whole surface as the scissors (an R300's offset 1440), no blend */
    out(R300_RB3D_COLOROFFSET0, radeon.fb_location + off);
    out(R300_RB3D_COLORPITCH0, (uint32_t)(pitch_bytes / 4) | R300_COLORFORMAT_ARGB8888);
    out(R300_RB3D_BLENDCNTL, 0);
    out(R300_RB3D_ABLENDCNTL, 0);
    out(R300_SC_SCISSOR0, (1440u << R300_SCISSOR_X_SHIFT) | (1440u << R300_SCISSOR_Y_SHIFT));
    out(R300_SC_SCISSOR1, ((uint32_t)(w + 1440 - 1) << R300_SCISSOR_X_SHIFT) |
                          ((uint32_t)(h + 1440 - 1) << R300_SCISSOR_Y_SHIFT));
}

/* RX2's second part: a depth buffer, linear (no tiles, no Hi-Z, no compression: the CPU clears and reads it), 16
 * bits a pixel or 24 with an 8-bit stencil, at off (bytes into the memory), pitch_px pixels a row; func the test
 * (R300_ZS_*), write its writes; func < 0 no depth test and nothing written. The depth comes from the vertices' z
 * (0 near, 1 far: window coordinates) by SU_DEPTH_SCALE's 2^24 - 1, the 16-bit format keeping the top 16 bits. The
 * Z cache flushed and freed either side, so a CPU clear before and a CPU read after see the memory itself. */
void r300_depth(uint32_t off, int pitch_px, int bits, int func, int write)
{
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    if (func < 0) {
        out(R300_RB3D_ZCNTL, 0);
        out(R300_RB3D_ZSTENCILCNTL, 0);
        return;
    }
    out(R300_ZB_FORMAT, bits == 16 ? R300_DEPTHFORMAT_16BIT_INT_Z : R300_DEPTHFORMAT_24BIT_INT_Z_8BIT_STENCIL);
    out(R300_ZB_DEPTHOFFSET, radeon.fb_location + off);
    out(R300_ZB_DEPTHPITCH, (uint32_t)pitch_px);
    out(R300_RB3D_ZTOP, 0);
    out(R300_RB3D_BW_CNTL, 0);
    out(R300_ZB_STENCILREFMASK, 0);
    out(R300_RB3D_ZSTENCILCNTL, (uint32_t)func << R300_ZB_ZFUNC_SHIFT);
    out(R300_RB3D_ZCNTL, R300_ZB_Z_ENABLE | (write ? R300_ZB_ZWRITE_ENABLE : 0));
}

/* RX3's first: texture unit 0 and a fragment program that samples it. The second stream (texture coordinate 0, as
 * r300_tri0_state routes it into temp 0) carries (s, t, 0, 1); one texture instruction loads unit 0 at temp 0's
 * coordinates into temp 0, and the ALU instruction writes temp 0 out (X.org's R300PrepareComposite without a mask:
 * US_CONFIG's FIRST_TEX, a texture code size of one, TEX_INST LD). The texture: ARGB8888 (X.org's a8r8g8b8: W8Z8Y8X8,
 * the channels in place), linear (no tiles), the pitch through TXPITCH_EN, wrapped, its cache invalidated. */
void r300_tex0(uint32_t off, int w, int h, int pitch_px, int linear)
{
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_TX_INVALTAGS, 0);
    out(R300_TX_FILTER0_0, (0u << R300_TX_ID_SHIFT) | R300_TX_CLAMP_S(R300_TX_CLAMP_WRAP) |
                           R300_TX_CLAMP_T(R300_TX_CLAMP_WRAP) |
                           (linear ? R300_TX_MAG_FILTER_LINEAR | R300_TX_MIN_FILTER_LINEAR
                                   : R300_TX_MAG_FILTER_NEAREST | R300_TX_MIN_FILTER_NEAREST));
    out(R300_TX_FILTER1_0, 0);
    out(R300_TX_FORMAT0_0, ((uint32_t)(w - 1) << R300_TXWIDTH_SHIFT) | ((uint32_t)(h - 1) << R300_TXHEIGHT_SHIFT) |
                           R300_TXPITCH_EN);
    out(R300_TX_FORMAT1_0, R300_EASY_TX_FORMAT(X, Y, Z, W, W8Z8Y8X8));
    out(R300_TX_FORMAT2_0, (uint32_t)(pitch_px - 1));
    out(R300_TX_OFFSET_0, radeon.fb_location + off);
    out(R300_TX_BORDER_COLOR_0, 0);
    out(R300_TX_ENABLE, 1);
    out(R300_US_CONFIG, (0u << R300_NLEVEL_SHIFT) | R300_FIRST_TEX);
    out(R300_US_CODE_OFFSET, R300_ALU_CODE_OFFSET(0) | R300_ALU_CODE_SIZE(0) | R300_TEX_CODE_OFFSET(0) |
                             R300_TEX_CODE_SIZE(0));
    out(R300_US_CODE_ADDR_3, R300_ALU_START(0) | R300_ALU_SIZE(0) | R300_TEX_START(0) | R300_TEX_SIZE(0) |
                             R300_RGBA_OUT);
    out(R300_US_TEX_INST(0), R300_TEX_SRC_ADDR(0) | R300_TEX_DST_ADDR(0) | R300_TEX_ID(0) |
                             R300_TEX_INST(R300_TEX_INST_LD));
}

/* n vertices (a multiple of 3) of eight floats as a triangle list, then the 3D cache flushed and the queue held
 * until the 3D engine is idle and clean. */
void r300_tri0_draw(const float *v, int n)
{
    int i;
    /* (the vertices' index range, as r300g sets it before an immediate draw) */
    out(R300_VAP_VF_MAX_VTX_INDX, (uint32_t)(n - 1));
    out(R300_VAP_VF_MIN_VTX_INDX, 0);
    out(R300_VAP_VTX_SIZE, 8);                  /* (the last before the draw, as r300g writes it) */
    out(RADEON_SE_VF_CNTL, RADEON_VF_PRIM_TYPE_TRIANGLE_LIST | RADEON_VF_PRIM_WALK_DATA |
                           ((uint32_t)n << RADEON_VF_NUM_VERTICES_SHIFT));
    for (i = 0; i < n * 8; i++)
        outf(RADEON_SE_PORT_DATA0, v[i]);
    out(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
}
