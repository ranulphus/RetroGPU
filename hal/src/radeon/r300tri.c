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
#include "radeon/regs_r500.h"
#include "radeon/r500fp.h"
#include "radeon/r300fp.h"
#include "mga/sys.h"
#include <string.h>

/* (a register write: a packet in the ring while the command processor runs (RX4), else through the engine's FIFO
 * with room for it first, bounded: radeon_out) */
static void out(uint32_t reg, uint32_t v)
{
    radeon_out(reg, v);
}

static void outf(uint32_t reg, float f)
{
    union { float f; uint32_t u; } v;
    v.f = f;
    out(reg, v.u);
}

/* (the upload ports, GA_US_VECTOR_INDEX/DATA and PVS_VECTOR_INDX_REG/UPLOAD_DATA: their index and data through
 * radeon_out_unit, which gives the chip each instruction or constant whole, never part of one: cp.c) */
#define pout(reg, v) radeon_out_unit((reg), (v))
#define poutf(reg, f) do { union { float f_; uint32_t u_; } pv_; pv_.f_ = (f); pout((reg), pv_.u_); } while (0)

/* The engine's defaults: RADEONInit3DEngine's R300 part, without its preloaded vertex programs (RX2 loads its
 * own) and with one quad pipe (an RV3xx). */
/* The last 32 of the layer's calls (an op letter and three numbers), for a stall's report (r300_trace_dump). */
static uint32_t trace_v[32][4];
static unsigned trace_n;
#define TR(op, a, b, c) do { uint32_t *t_ = trace_v[trace_n++ & 31u]; t_[0] = (op), t_[1] = (uint32_t)(a), \
                             t_[2] = (uint32_t)(b), t_[3] = (uint32_t)(c); } while (0)

static char *hex8(char *d, uint32_t v)
{
    int i;
    for (i = 7; i >= 0; i--)
        *d++ = "0123456789abcdef"[(v >> (4 * i)) & 15u];
    return d;
}

/* (no C library here: the OVL links none) */
void r300_trace_dump(void (*say)(const char *line))
{
    static const char head[] = "DGL-R300TRACE ";
    char line[64], *d;
    unsigned i, j, k = trace_n > 32u ? trace_n - 32u : 0u;
    for (i = k; i < trace_n; i++) {
        const uint32_t *t = trace_v[i & 31u];
        d = line;
        for (j = 0; head[j]; j++)
            *d++ = head[j];
        d = hex8(d, i), *d++ = ' ', *d++ = (char)t[0];
        for (j = 1; j < 4; j++)
            *d++ = ' ', d = hex8(d, t[j]);
        *d = 0;
        say(line);
    }
}

/* US_CODE_OFFSET, and on the R400 family its extension cleared first: Mesa writes R400_US_CODE_EXT 0 for every program
 * that isn't in r390 mode ("appears to affect shaders even if r390_mode is disabled"); left as the chip came up, the
 * X700 ran something else (XR2's first conformance run: flat triangles drawn as an 8-pixel checkerboard) */
static void code_offset(uint32_t v)
{
    if (radeon.flags & RADEON_R420)
        out(R400_US_CODE_EXT, 0);
    out(R300_US_CODE_OFFSET, v);
}

#define R500 (radeon.flags & RADEON_R500)
/* The scissors' and the clip's origin: 1440 on the R300 and R400 families, none on the R500 (Mesa's r300_emit.c,
 * X.org's radeon_commonfuncs.c and radeon_exa_render.c) */
#define SC_OFF (R500 ? 0 : 1440)

/* R500 (R5-3): a fragment program of n instructions (six words each, r500fp.c's) into the unit's instruction memory
 * from 0 through GA_US_VECTOR_INDEX/DATA (the memory isn't mapped: X.org's radeon_reg.h), then the code range, its
 * end the last instruction's index (X.org's and Mesa's END_ADDR and RANGE_SIZE), and the highest temp used */
static void us_program(const uint32_t *w, int n, int pixsize)
{
    int i;
    pout(R500_GA_US_VECTOR_INDEX, R500_GA_US_VECTOR_INDEX_TYPE_INSTR | 0u);
    for (i = 0; i < n * 6; i++)
        pout(R500_GA_US_VECTOR_DATA, w[i]);
    out(R500_US_CONFIG, R500_ZERO_TIMES_ANYTHING_EQUALS_ZERO);
    out(R500_US_PIXSIZE, (uint32_t)(pixsize < 1 ? 1 : pixsize));
    out(R500_US_FC_CTRL, 0);
    out(R500_US_CODE_ADDR, R500_US_CODE_START_ADDR(0) | R500_US_CODE_END_ADDR(n - 1));
    out(R500_US_CODE_RANGE, R500_US_CODE_RANGE_ADDR(0) | R500_US_CODE_RANGE_SIZE(n - 1));
    out(R500_US_CODE_OFFSET, 0);
}

/* The rasteriser's input k (four components from the RS stream's 4k) into the fragment program's temp k, as
 * texture coordinates (the route every varying takes: r300_tri0_state's comment); the R500's tables are elsewhere and
 * point at each component */
static void rs_route(int k)
{
    if (R500) {
        out(R500_RS_IP_0 + 4u * (uint32_t)k, ((uint32_t)(4 * k) << R500_RS_IP_TEX_PTR_S_SHIFT) |
                                             ((uint32_t)(4 * k + 1) << R500_RS_IP_TEX_PTR_T_SHIFT) |
                                             ((uint32_t)(4 * k + 2) << R500_RS_IP_TEX_PTR_R_SHIFT) |
                                             ((uint32_t)(4 * k + 3) << R500_RS_IP_TEX_PTR_Q_SHIFT));
        out(R500_RS_INST_0 + 4u * (uint32_t)k, R500_RS_INST_TEX_ID(k) | R500_RS_INST_TEX_CN_WRITE |
                                               R500_RS_INST_TEX_ADDR(k));
        return;
    }
    out(R300_RS_IP_0 + 4u * (uint32_t)k, R300_RS_TEX_PTR(4 * k) | R300_RS_SEL_S(R300_RS_SEL_C0) |
                                         R300_RS_SEL_T(R300_RS_SEL_C1) | R300_RS_SEL_R(R300_RS_SEL_C2) |
                                         R300_RS_SEL_Q(R300_RS_SEL_C3));
    out(R300_RS_INST_0 + 4u * (uint32_t)k, R300_INST_TEX_ID(k) | R300_RS_INST_TEX_CN_WRITE | R300_INST_TEX_ADDR(k));
}

/* R5-4: the R300's fragment programs on an R500. Never written to its registers: they are others there (0x4620 the
 * flow control's constants, 0x4C00 its integer constants, US_CONFIG's bits; an R300 program hung the X1650 Pro's
 * engine past a reset: R5-3's mip scene, 2026-12-02). The generators below build R300 instructions as ever; on an
 * R500 each is translated as it is made (r500fp.c's r500_from_r300) into r5w, the texture loads first, and
 * fprog_finish uploads the program through the vector port. */
#define R5_MAX 128                          /* (D8: an ARB program's 64 ALU and 32 texture instructions) */
static uint32_t r5w[R5_MAX * 6];
static int r5n, r5tex;

static void prog_begin(void) { r5n = r5tex = 0; }
static void fprog_finish(int n, int pixsize);
/* What the chip has of r300_layout_vec's and r300_fprog's, so that a validation that changes neither sends neither
 * again, its wait for the engine alone (the r300 back end's full validate sent both each time: about 81 register
 * writes in Fifth Wheel's gloss on t42pro's RV350, 2026-12-16, 47 of them these two's with one unit: the layout's 34
 * and the program's 13): lay_sent the layout's nvec (-1: another layout written since); fp_sent 1 while
 * the unit's program and TX_ENABLE are r300_fprog's last, made of fp_n stages fp_st (their fields that make it), the
 * layout's fog fp_fog and the fog's mode fp_fogm. Every other function here that writes them forgets (lay_forget,
 * fp_forget). */
static int lay_sent = -1, fp_sent, fp_n, fp_fog, fp_fogm;
static r300_stage fp_st[2];
static void lay_forget(void) { lay_sent = -1; }
static void fp_forget(void) { fp_sent = 0; }
static int w_fmt;                           /* (D8: US_W_FMT as a program left it: the depth from the program) */
static int face_cw = 1;                     /* (D9: SU_CULL_MODE's FACE as last written; -1 unknown) */

/* Unit u's texture at temp src's coordinates into temp dst (R300_TEX_INST LD; D10: PROJ dividing by q) */
static void tex_inst_p(int u, int src, int dst, int proj)
{
    if (!R500) {
        out(R300_US_TEX_INST(u), R300_TEX_SRC_ADDR(src) | R300_TEX_DST_ADDR(dst) | R300_TEX_ID(u) |
                                 R300_TEX_INST(proj ? R300_TEX_INST_PROJ : R300_TEX_INST_LD));
        return;
    }
    if (r5n < R5_MAX)
        r500_tex_words(u, src, dst, proj, 0, r5w + 6 * r5n++), r5tex++;
}

static void tex_inst(int u, int src, int dst) { tex_inst_p(u, src, dst, 0); }

/* The VAP's FPUs (X.org's RADEONInit3DEngine by family: two on the RV3xx, as the X550 and X700 have run; five on the
 * RV530, the only R500 the layer names) */
static uint32_t vap_fpus(void) { return R500 ? 5u : 2u; }

void r300_3d_init(void)
{
    lay_forget(), fp_forget();
    if (R500)                                           /* (every pipe's bit: Linux's r420_pipes_init, X.org's) */
        out(R500_SU_REG_DEST, (1u << radeon_r300_pipes()) - 1u);
    else if (radeon.flags & RADEON_R420)                /* (every pipe takes the state that follows) */
        out(R300_SU_REG_DEST, R300_RASTER_PIPE_SELECT_ALL);
    out(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_3D_IDLECLEAN);
    out(R300_GB_TILE_CONFIG, radeon_r300_tile_config());
    if (radeon.flags & RADEON_R420) {                   /* (the R400's program bank 0, its offsets' high bits 0) */
        out(R400_US_CODE_BANK, 0);
        out(R400_US_CODE_EXT, 0);
    }
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_3D_IDLECLEAN);
    out(R300_GB_SELECT, 0);
    out(R300_GB_ENABLE, 0);
    if (R500)
        out(R500_VAP_INDEX_OFFSET, 0);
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
    if (R500) {                                         /* (Mesa's invariant state for the R500) */
        out(R500_GA_COLOR_CONTROL_PS3, 0);
        out(R500_SU_TEX_WRAP_PS3, 0);
        out(R500_VAP_TEX_TO_COLOR_CNTL, 0);
    }
    out(R300_SU_POLY_OFFSET_ENABLE, 0);
    out(R300_SU_CULL_MODE, R300_FACE_NEG);
    face_cw = 1, w_fmt = 0;
    out(R300_SU_DEPTH_SCALE, 0x4B7FFFFFu);
    out(R300_SU_DEPTH_OFFSET, 0);
    /* the vertex engine on (a chip with TCL): its slots and controllers, its FPUs */
    out(R300_VAP_VTX_STATE_CNTL, 0);
    out(R300_VAP_PVS_STATE_FLUSH_REG, 0);
    out(R300_VAP_CNTL_STATUS, 0);
    out(R300_VAP_CNTL, (5u << R300_PVS_NUM_SLOTS_SHIFT) | (5u << R300_PVS_NUM_CNTLRS_SHIFT) |
                       (9u << R300_VF_MAX_VTX_NUM_SHIFT) | (vap_fpus() << R300_PVS_NUM_FPUS_SHIFT));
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
     * written, no dithering (on the R500, US_CONFIG's own meaning and no flow control: X.org's) */
    if (R500) {
        out(R500_US_CONFIG, R500_ZERO_TIMES_ANYTHING_EQUALS_ZERO);
        out(R500_US_FC_CTRL, 0);
    }
    out(R300_US_W_FMT, 0);
    /* (output 0: four 8-bit channels from blue, green, red and alpha, as every probe sets it. Never written by the back
     * ends' path before 2026-12-07: a cold boot leaves 0 there on the X1650 Pro, each channel selecting alpha, and
     * every frame drew white (16 and 32 bits) until DTRI3 had run since the power-on. Its 12-03/04 passes had.) */
    out(R300_US_OUT_FMT_0, R300_OUT_FMT_C4_8 | R300_OUT_FMT_C0_SEL_BLUE | R300_OUT_FMT_C1_SEL_GREEN |
                           R300_OUT_FMT_C2_SEL_RED | R300_OUT_FMT_C3_SEL_ALPHA);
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
    /* the rasteriser's edges and the guard band (an R300's clip has the offset 1440, an R500's none) */
    out(R300_SC_EDGERULE, 0xA5294A5u);
    out(R300_SC_CLIP_0_A, ((uint32_t)SC_OFF << R300_CLIP_X_SHIFT) | ((uint32_t)SC_OFF << R300_CLIP_Y_SHIFT));
    out(R300_SC_CLIP_0_B, (4080u << R300_CLIP_X_SHIFT) | (4080u << R300_CLIP_Y_SHIFT));
    out(R300_SC_CLIP_RULE, 0xAAAAu);
    out(R300_SC_SCREENDOOR, 0xFFFFFFu);
    out(R300_TX_INVALTAGS, 0);
    out(R300_TX_ENABLE, 0);
}

/* A stream's swizzle (x, y, z, w as they come) and its four components written, for stream n of a pair (the
 * EXT register's half: n 0 the low, 1 the high) */
#define STREAM_XYZW(n) ((uint32_t)((R300_SWIZZLE_SELECT_X << R300_SWIZZLE_SELECT_X_0_SHIFT) |                          \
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
    pout(R300_VAP_PVS_UPLOAD_DATA, dst);
    pout(R300_VAP_PVS_UPLOAD_DATA, s0);
    pout(R300_VAP_PVS_UPLOAD_DATA, s1);
    pout(R300_VAP_PVS_UPLOAD_DATA, s2);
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

/* The colour buffer (ARGB8888, linear), the whole surface as the scissors (from SC_OFF), no blend */
static void tri0_target(uint32_t off, int pitch_bytes, int w, int h)
{
    out(R300_RB3D_COLOROFFSET0, radeon.fb_location + off);
    out(R300_RB3D_COLORPITCH0, (uint32_t)(pitch_bytes / 4) | R300_COLORFORMAT_ARGB8888);
    out(R300_RB3D_BLENDCNTL, 0);
    out(R300_RB3D_ABLENDCNTL, 0);
    out(R300_SC_SCISSOR0, ((uint32_t)SC_OFF << R300_SCISSOR_X_SHIFT) | ((uint32_t)SC_OFF << R300_SCISSOR_Y_SHIFT));
    out(R300_SC_SCISSOR1, ((uint32_t)(w + SC_OFF - 1) << R300_SCISSOR_X_SHIFT) |
                          ((uint32_t)(h + SC_OFF - 1) << R300_SCISSOR_Y_SHIFT));
}

/* The state for a draw of Gouraud vertices (x, y, z, w, then r, g, b, a: eight floats, window coordinates) into
 * the 32-bit surface at off (bytes into the memory), pitch_bytes a row, w x h pixels: the vertex program (out 0 =
 * in 0, out 1 = in 1), the vertex streams, the rasteriser's colour route, the fragment program (the colour out),
 * the colour buffer and its scissors, no blending. */
void r300_tri0_state(uint32_t off, int pitch_bytes, int w, int h)
{
    lay_forget(), fp_forget();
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
    pout(R300_VAP_PVS_VECTOR_INDX_REG, R300_PVS_VECTOR_INST_INDEX(0));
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
    rs_route(0);
    /* the fragment program: no texture, one ALU instruction, out = temp 0 * 1 + 0 (RGB and alpha), clamped (the
     * R500's: r500fp.c's program A) */
    if (R500) {
        uint32_t prog[6];
        us_program(prog, r500_prog_colour(prog), 1);
        out(R300_US_OUT_FMT_0, R300_OUT_FMT_C4_8 | R300_OUT_FMT_C0_SEL_BLUE | R300_OUT_FMT_C1_SEL_GREEN |
                               R300_OUT_FMT_C2_SEL_RED | R300_OUT_FMT_C3_SEL_ALPHA);
        tri0_target(off, pitch_bytes, w, h);
        return;
    }
    out(R300_US_CONFIG, 0u << R300_NLEVEL_SHIFT);
    out(R300_US_PIXSIZE, 0);
    code_offset(R300_ALU_CODE_OFFSET(0) | R300_ALU_CODE_SIZE(0) | R300_TEX_CODE_OFFSET(0) |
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
    tri0_target(off, pitch_bytes, w, h);
}

/* RX2's second part: a depth buffer, linear (no tiles, no Hi-Z, no compression: the CPU clears and reads it), 16
 * bits a pixel or 24 with an 8-bit stencil, at off (bytes into the memory), pitch_px pixels a row; func the test
 * (R300_ZS_*), write its writes; func < 0 no depth test and nothing written. The depth comes from the vertices' z
 * (0 near, 1 far: window coordinates) by SU_DEPTH_SCALE's 2^24 - 1, the 16-bit format keeping the top 16 bits. The
 * Z cache flushed and freed either side, so a CPU clear before and a CPU read after see the memory itself. */
/* The depth's and the stencil's parts of ZB_CNTL and ZSTENCILCNTL, and the stencil's reference and masks, kept
 * apart so either sets its own and leaves the other's */
static uint32_t zb_cntl_z, zb_zs_z, zb_cntl_s, zb_zs_s, zb_ref;

static void zb_emit(void)
{
    out(R300_ZB_STENCILREFMASK, zb_ref);
    out(R300_RB3D_ZSTENCILCNTL, zb_zs_z | zb_zs_s);
    out(R300_RB3D_ZCNTL, zb_cntl_z | zb_cntl_s);
}

void r300_depth(uint32_t off, int pitch_px, int bits, int func, int write)
{
    TR('Z', off, bits | pitch_px << 8, (uint32_t)func << 4 | (uint32_t)write);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    if (func < 0) {
        zb_cntl_z = zb_zs_z = 0;
        zb_emit();
        return;
    }
    out(R300_ZB_FORMAT, bits == 16 ? R300_DEPTHFORMAT_16BIT_INT_Z : R300_DEPTHFORMAT_24BIT_INT_Z_8BIT_STENCIL);
    out(R300_ZB_DEPTHOFFSET, radeon.fb_location + off);
    out(R300_ZB_DEPTHPITCH, (uint32_t)pitch_px |
                            (r300_ms ? R300_DEPTHMACROTILE_ENABLE | R300_DEPTHMICROTILE_TILED : 0u));
    out(R300_RB3D_ZTOP, 0);
    out(R300_RB3D_BW_CNTL, 0);
    zb_zs_z = (uint32_t)func << R300_ZB_ZFUNC_SHIFT;
    zb_cntl_z = R300_ZB_Z_ENABLE | (write ? R300_ZB_ZWRITE_ENABLE : 0);
    zb_emit();
}

/* GL's stencil (ZB_CNTL bit 0; ZSTENCILCNTL: the function bits 3-5, on a failed stencil test 6-8, on a pass 9-11, on
 * a failed depth test 12-14 (Mesa 7.0.3's FRONT_* shifts), the back faces' the same 12 bits up; STENCILREFMASK the
 * reference, the test's mask and the write mask) */
void r300_stencil(int on, int func, int ref, int mask, int wmask, int fail, int zfail, int zpass)
{
    const uint32_t s = ((uint32_t)func << R300_ZB_SFUNC_SHIFT) | ((uint32_t)fail << R300_ZB_SFAIL_SHIFT) |
                       ((uint32_t)zpass << R300_ZB_SZPASS_SHIFT) | ((uint32_t)zfail << R300_ZB_SZFAIL_SHIFT);
    TR('s', on, func, ref);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    zb_cntl_s = on ? R300_ZB_STENCIL_ENABLE : 0;
    zb_zs_s = on ? s | (s << 12) : 0;
    zb_ref = on ? ((uint32_t)ref & 255u) | ((uint32_t)mask & 255u) << 8 | ((uint32_t)wmask & 255u) << 16 : 0;
    zb_emit();
}

/* (D9) ATI_separate_stencil on the R300 and R400 families: the back faces' function and operations their own
 * (ZB_CNTL's STENCIL_FRONT_BACK; the reference and the masks stay shared: the R500's own are another register), after
 * r300_stencil set both faces alike; on 0: alike again */
void r300_stencil_back(int on, int func, int fail, int zfail, int zpass)
{
    const uint32_t b = ((uint32_t)func << R300_ZB_SFUNC_SHIFT) | ((uint32_t)fail << R300_ZB_SFAIL_SHIFT) |
                       ((uint32_t)zpass << R300_ZB_SZPASS_SHIFT) | ((uint32_t)zfail << R300_ZB_SZFAIL_SHIFT);
    TR('b', on, func, zpass);
    if (!zb_cntl_s)
        return;
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    if (on) {
        zb_zs_s = (zb_zs_s & 0x7FF8u) | b << R300_ZB_BACK_SHIFT;
        zb_cntl_s |= R300_ZB_STENCIL_FRONT_BACK;
    } else {
        zb_zs_s = (zb_zs_s & 0x7FF8u) | (zb_zs_s & 0x7FF8u) << R300_ZB_BACK_SHIFT;
        zb_cntl_s &= ~R300_ZB_STENCIL_FRONT_BACK;
    }
    zb_emit();
}

/* (D9) Which faces the rasteriser calls front, for the stencil's two sides (the CPU culls): cw 1, those clockwise in
 * the target's rows as the chip walks them (SU_CULL_MODE's FACE bit: R300_FACE_NEG, the layer's first setting; the
 * engine's r300_tcl_on/off write the word too: face_cw follows) */
void r300_front_face(int cw)
{
    if (cw == face_cw)
        return;
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_SU_CULL_MODE, cw ? R300_FACE_NEG : 0u);
    face_cw = cw;
}

/* (D9) GL_ARB_occlusion_query on the R300 and R400 families (Mesa's r300_emit_query_start and _end_frag_pipes): the
 * counter cleared at the start for every pipe; at the end each pipe writes its count to its word from off (video
 * memory, 4 bytes a pipe, radeon_r300_pipes of them) in turn, then the writes go back to every pipe */
void r300_query_begin(void)
{
    TR('Q', 0, 0, 0);
    if (radeon.flags & RADEON_RV530)            /* (D10b: the RV530's Z pipes, Mesa's r300_emit_query_start) */
        out(RV530_FG_ZBREG_DEST, RV530_FG_ZBREG_DEST_ALL);
    else if (R500)
        return;
    else
        out(R300_SU_REG_DEST, 0xFu);
    out(R300_ZB_ZPASS_DATA, 0);
}

/* (D10b) the words a query's end writes: the R300/R400's pipes, the RV530's Z pipes */
int r300_query_words(void)
{
    return (radeon.flags & RADEON_RV530) ? radeon_rv530_zpipes() : radeon_r300_pipes();
}

void r300_query_end(uint32_t off)
{
    int p;
    TR('q', off, 0, 0);
    if (radeon.flags & RADEON_RV530) {          /* (D10b: Mesa's rv530_emit_query_end_single_z / _double_z) */
        for (p = 0; p < radeon_rv530_zpipes(); p++) {
            out(RV530_FG_ZBREG_DEST, 1u << p);
            out(R300_ZB_ZPASS_ADDR, radeon.fb_location + off + 4u * (uint32_t)p);
        }
        out(RV530_FG_ZBREG_DEST, RV530_FG_ZBREG_DEST_ALL);
    } else if (R500)
        return;
    else {
        for (p = radeon_r300_pipes() - 1; p >= 0; p--) {
            out(R300_SU_REG_DEST, 1u << p);
            out(R300_ZB_ZPASS_ADDR, radeon.fb_location + off + 4u * (uint32_t)p);
        }
        out(R300_SU_REG_DEST, 0xFu);
    }
    /* (then as the DRM's fences: the caches flushed, the engine idle and clean, the host path's read buffer emptied,
     * so the CPU's reads of the words see what the pipes wrote) */
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    r300_hdp_invalidate();
}

/* The host path's read buffer emptied (in the command stream when it runs: after what is queued) */
void r300_hdp_invalidate(void)
{
    const uint32_t h = radeon_rd(RADEON_HOST_PATH_CNTL) & ~RADEON_HDP_READ_BUFFER_INVALIDATE;
    out(RADEON_HOST_PATH_CNTL, h | RADEON_HDP_READ_BUFFER_INVALIDATE);
    out(RADEON_HOST_PATH_CNTL, h);
}

void r300_color_mask(int on)
{
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_RB3D_COLOR_CHANNEL_MASK, on ? R300_BLUE_MASK_EN | R300_GREEN_MASK_EN | R300_RED_MASK_EN |
                                               R300_ALPHA_MASK_EN : 0u);
}

/* RX3's first: texture unit 0 and a fragment program that samples it. The second stream (texture coordinate 0, as
 * r300_tri0_state routes it into temp 0) carries (s, t, 0, 1); one texture instruction loads unit 0 at temp 0's
 * coordinates into temp 0, and the ALU instruction writes temp 0 out (X.org's R300PrepareComposite without a mask:
 * US_CONFIG's FIRST_TEX, a texture code size of one, TEX_INST LD). The texture: ARGB8888 (X.org's a8r8g8b8: W8Z8Y8X8,
 * the channels in place), linear (no tiles), the pitch through TXPITCH_EN, wrapped, its cache invalidated. */
void r300_tex0(uint32_t off, int w, int h, int pitch_px, int linear)
{
    lay_forget(), fp_forget();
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
    if (R500) {                                 /* (r500fp.c's: TEX temp 0 into temp 0, then out = temp 0) */
        uint32_t prog[12];
        us_program(prog, r500_prog_texture(prog, 0, 0), 1);
        return;
    }
    out(R300_US_CONFIG, (0u << R300_NLEVEL_SHIFT) | R300_FIRST_TEX);
    code_offset(R300_ALU_CODE_OFFSET(0) | R300_ALU_CODE_SIZE(0) | R300_TEX_CODE_OFFSET(0) |
                R300_TEX_CODE_SIZE(0));
    out(R300_US_CODE_ADDR_3, R300_ALU_START(0) | R300_ALU_SIZE(0) | R300_TEX_START(0) | R300_TEX_SIZE(0) |
                             R300_RGBA_OUT);
    out(R300_US_TEX_INST(0), R300_TEX_SRC_ADDR(0) | R300_TEX_DST_ADDR(0) | R300_TEX_ID(0) |
                             R300_TEX_INST(R300_TEX_INST_LD));
}

/* ---- RX3: the general path ---------------------------------------------------------------------------------- */

static int lay_floats = 8;                  /* (a vertex's floats: r300_layout's 4 (n + 2)) */

/* The vertex: position, colour, then n coordinate sets, four floats each, in streams 0 to n + 1 into inputs 0 to
 * n + 1; the vertex program copies input k to output k; the colour and the sets leave as texture coordinates 0 to
 * n (RX2: every varying as a texture coordinate, as r300g carries them), and the rasteriser interpolates each,
 * coordinate k into the fragment program's temp k: the colour in temp 0, set u in temp u + 1. With fog, one more
 * set after them, the fog factor in its first component (temp n + 1): r300_fprog_env then mixes in the fog colour. */
static int lay_fog;

/* (D8) nvec vectors after the position (1-8), each four floats, stream k + 1 into the fragment program's temp k: the
 * general form of the layouts below (the colour, the sets and fog are vectors 0, 1.., the last). Up to nine streams
 * in five stream-control pairs; the VAP's 72 vertex-memory slots hold five vertices of ten vectors (Mesa's
 * r300_emit_vs_state: the slots no more than 72 / outputs; ours 5); the rasteriser's eight interpolators. */
void r300_layout_vec(int nvec)
{
    int k;
    const int ns = nvec + 1;
    uint32_t cntl[5] = { 0, 0, 0, 0, 0 }, ext[5] = { 0, 0, 0, 0, 0 }, fmt1 = 0, in1 = R300_INPUT_CNTL_POS;
    TR('L', nvec, 0, 4 * ns);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    if (nvec == lay_sent) {                     /* (the chip has it: the wait alone, as before) */
        lay_floats = 4 * ns;
        return;
    }
    out(R300_VAP_PVS_STATE_FLUSH_REG, 0);
    out(R300_VAP_PVS_VTX_TIMEOUT_REG, 0xFFFFu);
    out(R300_VAP_PSC_SGN_NORM_CNTL, 0xAAAAAAAAu);
    for (k = 0; k < ns; k++) {
        uint32_t half = (R300_DATA_TYPE_FLOAT_4 << R300_DATA_TYPE_0_SHIFT) | ((uint32_t)k << R300_DST_VEC_LOC_0_SHIFT) |
                        (k == ns - 1 ? (uint32_t)R300_LAST_VEC_0 : 0u);
        cntl[k >> 1] |= half << ((k & 1) * 16);
        ext[k >> 1] |= STREAM_XYZW(k & 1);
        if (k) {
            fmt1 |= 4u << (3 * (k - 1));                    /* (TEX_k-1_COMP_CNT: four) */
            in1 |= (uint32_t)R300_INPUT_CNTL_TC0 << (k - 1);
        }
    }
    for (k = 0; k < (ns + 1) / 2; k++) {
        out(R300_VAP_PROG_STREAM_CNTL_0 + 4u * (uint32_t)k, cntl[k]);
        out(R300_VAP_PROG_STREAM_CNTL_EXT_0 + 4u * (uint32_t)k, ext[k]);
    }
    out(R300_VAP_PVS_CODE_CNTL_0, (0u << R300_PVS_FIRST_INST_SHIFT) | (0u << R300_PVS_XYZW_VALID_INST_SHIFT) |
                                  ((uint32_t)(ns - 1) << R300_PVS_LAST_INST_SHIFT));
    out(R300_VAP_PVS_CODE_CNTL_1, (uint32_t)(ns - 1) << R300_PVS_LAST_VTX_SRC_INST_SHIFT);
    pout(R300_VAP_PVS_VECTOR_INDX_REG, R300_PVS_VECTOR_INST_INDEX(0));
    for (k = 0; k < ns; k++)
        pvs(DST_OUT(k), SRC_IN(k, R300_PVS_SRC_SELECT_X, R300_PVS_SRC_SELECT_Y, R300_PVS_SRC_SELECT_Z, R300_PVS_SRC_SELECT_W),
            SRC_ZERO(k), SRC_ZERO(k));
    out(R300_VAP_PVS_FLOW_CNTL_OPC, 0);
    out(R300_VAP_PVS_CONST_CNTL, R300_PVS_CONST_BASE_OFFSET(0) | R300_PVS_MAX_CONST_ADDR(0));
    out(R300_VAP_INPUT_CNTL_0, 0x5555u);
    out(R300_VAP_INPUT_CNTL_1, in1);
    out(R300_VAP_OUT_VTX_FMT_0, R300_VTX_POS_PRESENT);
    out(R300_VAP_OUT_VTX_FMT_1, fmt1);
    out(R300_RS_COUNT, ((uint32_t)(4 * (ns - 1)) << R300_RS_COUNT_IT_COUNT_SHIFT) | R300_RS_COUNT_HIRES_EN);
    out(R300_RS_INST_COUNT, R300_INST_COUNT_RS(ns - 2));
    for (k = 0; k < ns - 1; k++)
        rs_route(k);
    lay_floats = 4 * ns;
    lay_sent = nvec;
}

void r300_layout_fog(int n, int fog)
{
    r300_layout_vec(n + 1 + (fog != 0));
    lay_fog = fog != 0;
}

void r300_layout(int n) { r300_layout_fog(n, 0); }

/* ---- D6: the card's own transform, a generated vertex program (r500vs.c's words) ---------------------------------- */

/* n instructions at the PVS's instruction base (the CPU path's pass-through stays at 0: the back end's from 16) */
void r300_tcl_load(int base, const uint32_t *w, int n)
{
    int i;
    TR('P', base, n, 0);
    lay_forget();
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_VAP_PVS_STATE_FLUSH_REG, 0);
    pout(R300_VAP_PVS_VECTOR_INDX_REG, R300_PVS_VECTOR_INST_INDEX(base));
    for (i = 0; i < n; i++)
        pvs(w[4 * i], w[4 * i + 1], w[4 * i + 2], w[4 * i + 3]);
}

/* n constants from index, in the family's constant memory (Mesa's R300_PVS_CONST_START 512, R500's 1024) */
void r300_tcl_const(int index, const float (*v)[4], int n)
{
    int i, c;
    out(R300_VAP_PVS_STATE_FLUSH_REG, 0);
    pout(R300_VAP_PVS_VECTOR_INDX_REG, (R500 ? 1024u : 512u) + (uint32_t)index);
    for (i = 0; i < n; i++)
        for (c = 0; c < 4; c++)
            poutf(R300_VAP_PVS_UPLOAD_DATA, v[i][c]);
}

/* The program at base .. base + n - 1 in use (constants 0 .. nconst - 1); its inputs ni streams of four floats into
 * inputs 0 .. ni - 1 (as the CPU path's streams); its outputs the CPU layout's: the position, then nout sets of four
 * (the colour, the units' coordinates, the fog distance) on the rasteriser's routes, so the fragment program is the
 * CPU path's; the VTE's viewport (scale and offset, W0_FMT: perspective as the CPU path's), the VAP's clipping
 * (Mesa's CLIP_AS_TRIFAN, no user planes: the back end keeps those for the CPU), the culling word (SU_CULL_MODE). */
void r300_tcl_on(int base, int n, int nconst, int ni, int nout, const float scale[3], const float offset[3],
                 uint32_t cull)
{
    int k;
    uint32_t cntl[5] = { 0, 0, 0, 0, 0 }, ext[5] = { 0, 0, 0, 0, 0 }, fmt1 = 0, in1 = R300_INPUT_CNTL_POS;
    TR('T', base, n, (uint32_t)ni | (uint32_t)nout << 8);
    lay_forget();
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_VAP_PVS_STATE_FLUSH_REG, 0);
    out(R300_VAP_PVS_VTX_TIMEOUT_REG, 0xFFFFu);
    out(R300_VAP_PSC_SGN_NORM_CNTL, 0xAAAAAAAAu);
    if (ni > 9)                                         /* (D7: up to nine streams, INPUT_CNTL_1's position and sets) */
        ni = 9;
    for (k = 0; k < ni; k++) {
        uint32_t half = (R300_DATA_TYPE_FLOAT_4 << R300_DATA_TYPE_0_SHIFT) | ((uint32_t)k << R300_DST_VEC_LOC_0_SHIFT) |
                        (k == ni - 1 ? (uint32_t)R300_LAST_VEC_0 : 0u);
        cntl[k >> 1] |= half << ((k & 1) * 16);
        ext[k >> 1] |= STREAM_XYZW(k & 1);
        if (k)
            in1 |= (uint32_t)R300_INPUT_CNTL_TC0 << (k - 1);
    }
    for (k = 0; k < (ni + 1) / 2; k++) {
        out(R300_VAP_PROG_STREAM_CNTL_0 + 4u * (uint32_t)k, cntl[k]);
        out(R300_VAP_PROG_STREAM_CNTL_EXT_0 + 4u * (uint32_t)k, ext[k]);
    }
    out(R300_VAP_PVS_CODE_CNTL_0, ((uint32_t)base << R300_PVS_FIRST_INST_SHIFT) |
                                  ((uint32_t)(base + n - 1) << R300_PVS_XYZW_VALID_INST_SHIFT) |
                                  ((uint32_t)(base + n - 1) << R300_PVS_LAST_INST_SHIFT));
    out(R300_VAP_PVS_CODE_CNTL_1, (uint32_t)(base + n - 1) << R300_PVS_LAST_VTX_SRC_INST_SHIFT);
    out(R300_VAP_PVS_FLOW_CNTL_OPC, 0);
    out(R300_VAP_PVS_CONST_CNTL, R300_PVS_CONST_BASE_OFFSET(0) | R300_PVS_MAX_CONST_ADDR(nconst > 0 ? nconst - 1 : 0));
    out(R300_VAP_INPUT_CNTL_0, 0x5555u);
    out(R300_VAP_INPUT_CNTL_1, in1);
    for (k = 0; k < nout; k++)
        fmt1 |= 4u << (3 * k);                          /* (TEX_k_COMP_CNT: four) */
    out(R300_VAP_OUT_VTX_FMT_0, R300_VTX_POS_PRESENT);
    out(R300_VAP_OUT_VTX_FMT_1, fmt1);
    out(R300_RS_COUNT, ((uint32_t)(4 * nout) << R300_RS_COUNT_IT_COUNT_SHIFT) | R300_RS_COUNT_HIRES_EN);
    out(R300_RS_INST_COUNT, R300_INST_COUNT_RS(nout - 1));
    for (k = 0; k < nout; k++)
        rs_route(k);
    out(R300_VAP_VTE_CNTL, R300_VPORT_X_SCALE_ENA | R300_VPORT_X_OFFSET_ENA | R300_VPORT_Y_SCALE_ENA |
                           R300_VPORT_Y_OFFSET_ENA | R300_VPORT_Z_SCALE_ENA | R300_VPORT_Z_OFFSET_ENA | R300_VTX_W0_FMT);
    outf(R300_SE_VPORT_XSCALE, scale[0]);
    outf(R300_SE_VPORT_XOFFSET, offset[0]);
    outf(R300_SE_VPORT_YSCALE, scale[1]);
    outf(R300_SE_VPORT_YOFFSET, offset[1]);
    outf(R300_SE_VPORT_ZSCALE, scale[2]);
    outf(R300_SE_VPORT_ZOFFSET, offset[2]);
    out(R300_VAP_CLIP_CNTL, R300_PS_UCP_MODE_CLIP_AS_TRIFAN);
    out(R300_SU_CULL_MODE, cull);
    face_cw = -1;
    lay_floats = 4 * ni;
    lay_fog = -1;                                       /* (not the CPU path's layout: r300_layout_fog sends it again) */
}

/* The CPU path's own again: its VTE (homogeneous vertices, W0_FMT: r300_perspective), no clipping, no culling (the
 * CPU culls); its layout and pass-through program follow at the back end's next validation */
/* (D6) The setup unit's polygon offset for the engine's own triangles, both faces: scale and units as the chip takes
 * them (r300_state.c's: GL's factor x 12, its units x 4 on Z16 or x 2 on Z24, against SU_DEPTH_SCALE's 2^24 - 1);
 * on 0: off, as r300_3d_init leaves it (the CPU path offsets its window vertices itself). */
void r300_poly_offset(int on, float scale, float units)
{
    TR('o', (uint32_t)on, 0, 0);
    if (on) {
        outf(R300_SU_POLY_OFFSET_FRONT_SCALE, scale);
        outf(R300_SU_POLY_OFFSET_FRONT_OFFSET, units);
        outf(R300_SU_POLY_OFFSET_BACK_SCALE, scale);
        outf(R300_SU_POLY_OFFSET_BACK_OFFSET, units);
    }
    out(R300_SU_POLY_OFFSET_ENABLE, on ? 3u : 0u);
}

void r300_tcl_off(void)
{
    TR('t', 0, 0, 0);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_VAP_VTE_CNTL, R300_VTX_W0_FMT);
    out(R300_VAP_CLIP_CNTL, R300_CLIP_DISABLE);
    out(R300_SU_CULL_MODE, R300_FACE_NEG);
    face_cw = 1;
}

/* (D6) The engine's inputs in their own types: n streams into inputs 0 .. n - 1, each its PROG_STREAM_CNTL half (the
 * data type: R300_DATA_TYPE_*, with SIGNED (1 << 14) and NORMALIZE (1 << 15)) and its PROG_STREAM_CNTL_EXT half (the
 * selects, ZERO 4 and ONE 5 for components the data lacks, every component written). After r300_tcl_on, which leaves
 * n streams of four floats (the inline vertices'). */
void r300_tcl_streams(int n, const uint32_t *type, const uint32_t *swz)
{
    uint32_t cntl[5] = { 0, 0, 0, 0, 0 }, ext[5] = { 0, 0, 0, 0, 0 };
    int k;
    TR('s', n, type[0], swz[0]);
    lay_forget();
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_VAP_PVS_STATE_FLUSH_REG, 0);
    if (n > 9)                                          /* (D7: up to nine, as r300_tcl_on) */
        n = 9;
    for (k = 0; k < n; k++) {
        const uint32_t half = type[k] | ((uint32_t)k << R300_DST_VEC_LOC_0_SHIFT) |
                              (k == n - 1 ? (uint32_t)R300_LAST_VEC_0 : 0u);
        cntl[k >> 1] |= half << ((k & 1) * 16);
        ext[k >> 1] |= swz[k] << ((k & 1) * 16);
    }
    for (k = 0; k < (n + 1) / 2; k++) {
        out(R300_VAP_PROG_STREAM_CNTL_0 + 4u * (uint32_t)k, cntl[k]);
        out(R300_VAP_PROG_STREAM_CNTL_EXT_0 + 4u * (uint32_t)k, ext[k]);
    }
}

/* (D6) The streams' memory, 3D_LOAD_VBPNTR (Mesa's r300_emit_vertex_arrays): each stream's element size and stride in
 * bytes (multiples of 4; a stride of 0: one element for every vertex) and its address in the chip's space (video
 * memory at radeon.fb_location, the GART's area at radeon_cp_varea_gart). Through the ring only. */
void r300_vbpntr(int n, const uint32_t esize[6], const uint32_t stride[6], const uint32_t addr[6], int indexed)
{
    const int words = 1 + (n / 2) * 3 + (n & 1) * 2;
    uint32_t *p;
    int i, w = 0;
    TR('V', n, addr[0], stride[0]);
#if defined(RADEON_FREEZE_PROBE)
    radeon_probe_vbpntr(n, esize, stride, addr);
#endif
    if (!(p = radeon_cp_reserve(1 + words)))
        return;
    p[w++] = RADEON_CP_PACKET3(0x2F00u, (uint32_t)(words - 1));
    p[w++] = (uint32_t)n | (indexed ? 0u : (1u << 5));             /* (VC_FORCE_PREFETCH for arrays: Mesa's) */
    for (i = 0; i + 1 < n; i += 2) {
        p[w++] = (esize[i] >> 2) | (stride[i] >> 2) << 8 | (esize[i + 1] >> 2) << 16 | (stride[i + 1] >> 2) << 24;
        p[w++] = addr[i];
        p[w++] = addr[i + 1];
    }
    if (n & 1) {
        p[w++] = (esize[i] >> 2) | (stride[i] >> 2) << 8;
        p[w++] = addr[i];
    }
    radeon_cp_advance(w);
}

/* (after an engine draw from memory: the caches as r300_draw leaves them, the engine idle; r300_tcl_settle 0: neither,
 * as Mesa's draws (the back end's DGL_R300_SETTLE=0, measured first)) */
int r300_tcl_settle = 1;

static void drawn_from_memory(void)
{
    if (!r300_tcl_settle)
        return;
    out(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
}

/* (D6) The streams' vertices 0 .. count - 1 as a primitive (RADEON_VF_PRIM_TYPE_*): 3D_DRAW_VBUF_2 */
void r300_draw_vbuf(uint32_t prim, uint32_t count)
{
    uint32_t *p;
    TR('B', prim, count, 0);
#if defined(RADEON_FREEZE_PROBE)
    radeon_probe_draw(prim, count, count - 1u, count - 1u);
#endif
    out(R300_VAP_VF_MAX_VTX_INDX, count - 1u);
    out(R300_VAP_VF_MIN_VTX_INDX, 0);
    if (!(p = radeon_cp_reserve(2)))
        return;
    p[0] = RADEON_CP_PACKET3(0x3400u, 0u);
    p[1] = prim | RADEON_VF_PRIM_WALK_LIST | count << RADEON_VF_NUM_VERTICES_SHIFT;
    radeon_cp_advance(2);
    drawn_from_memory();
}

/* (D6) Indices into the streams, in the packet (3D_DRAW_INDX_2 with its indices: Mesa's r300_draw_elements_immediate;
 * the ring is system memory the chip fetches, so they cost the CPU a copy into cached memory): 16 bits each where vmax
 * allows, else 32. 0, or -1 when n is too many for one packet (R300_INDX_MAX) */
#define R300_INDX_MAX 16000
int r300_draw_indices(uint32_t prim, const int32_t *idx, int n, uint32_t vmax)
{
    const int wide = vmax > 65535u, dw = wide ? n : (n + 1) / 2;
    uint32_t *p;
    int i;
    if (n <= 0 || n > R300_INDX_MAX)
        return -1;
    TR('I', prim, (uint32_t)n, vmax);
#if defined(RADEON_FREEZE_PROBE)
    {
        uint32_t top = 0;
        for (i = 0; i < n; i++)
            if ((uint32_t)idx[i] > top)
                top = (uint32_t)idx[i];
        radeon_probe_draw(prim, (uint32_t)n, vmax, top);
    }
#endif
    out(R300_VAP_VF_MAX_VTX_INDX, vmax);
    out(R300_VAP_VF_MIN_VTX_INDX, 0);
    if (!(p = radeon_cp_reserve(2 + dw)))
        return -1;
    p[0] = RADEON_CP_PACKET3(0x3600u, (uint32_t)dw);
    p[1] = prim | RADEON_VF_PRIM_WALK_INDEX | (uint32_t)n << RADEON_VF_NUM_VERTICES_SHIFT |
           (wide ? 1u << RADEON_VF_INDEX_SIZE_SHIFT : 0u);
    if (wide)
        for (i = 0; i < n; i++)
            p[2 + i] = (uint32_t)idx[i];
    else {
        for (i = 0; i + 1 < n; i += 2)
            p[2 + i / 2] = (uint32_t)idx[i] | (uint32_t)idx[i + 1] << 16;
        if (n & 1)
            p[2 + n / 2] = (uint32_t)idx[n - 1];
    }
    radeon_cp_advance(2 + dw);
    drawn_from_memory();
    return 0;
}

/* ---- RX5: the back end's state -------------------------------------------------------------------------------- */

/* (D3) The multisample buffers' tiling: theirs is always macro and micro tiles (Mesa's r300_setup_tiling); the
 * colour and depth pitches say so while r300_ms is set. */
int r300_ms;

void r300_target(uint32_t off, int pitch_bytes, int bpp, int x0, int y0, int x1, int y1)
{
    TR('S', off, (uint32_t)x0 | (uint32_t)y0 << 16, (uint32_t)x1 | (uint32_t)y1 << 16);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_RB3D_COLOROFFSET0, radeon.fb_location + off);
    out(R300_RB3D_COLORPITCH0, (uint32_t)(pitch_bytes / (bpp == 32 ? 4 : 2)) |
                               (bpp == 32 ? R300_COLORFORMAT_ARGB8888 : R300_COLORFORMAT_RGB565) |
                               (r300_ms ? R300_COLOR_TILE_ENABLE | R300_COLOR_MICROTILE_ENABLE : 0u));
    if (x1 <= x0 || y1 <= y0)                   /* (nothing: a scissor off the screen) */
        x0 = y0 = 4000, x1 = y1 = 4001;
    out(R300_SC_SCISSOR0, ((uint32_t)(x0 + SC_OFF) << R300_SCISSOR_X_SHIFT) |
                          ((uint32_t)(y0 + SC_OFF) << R300_SCISSOR_Y_SHIFT));
    out(R300_SC_SCISSOR1, ((uint32_t)(x1 + SC_OFF - 1) << R300_SCISSOR_X_SHIFT) |
                          ((uint32_t)(y1 + SC_OFF - 1) << R300_SCISSOR_Y_SHIFT));
}

void r300_color_mask4(unsigned rgba)
{
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_RB3D_COLOR_CHANNEL_MASK, ((rgba & 1u) ? R300_RED_MASK_EN : 0u) | ((rgba & 2u) ? R300_GREEN_MASK_EN : 0u) |
                                          ((rgba & 4u) ? R300_BLUE_MASK_EN : 0u) | ((rgba & 8u) ? R300_ALPHA_MASK_EN : 0u));
}

/* Perspective: the vertices homogeneous, (x w, y w, z w, w), the VTE dividing by w (no viewport transform), so the
 * rasteriser has w and interpolates every varying perspective-correctly: XY_FMT and Z_FMT clear (divide them), W0_FMT
 * set (the VTE takes 1/W of the W given), as Mesa's hardware-T&L path. Bench F, 2026-11-30: window coordinates with
 * 1/w as W and W0_FMT interpolated by the inverse (t07's floor in stripes); homogeneous without W0_FMT divided nothing
 * (every triangle with w != 1 off the screen). Off: window coordinates, w 1. */
void r300_perspective(int on)
{
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_VAP_VTE_CNTL, on ? R300_VTX_W0_FMT : R300_VTX_XY_FMT | R300_VTX_Z_FMT);
}

int r300_aniso_hq;

void r300_unit_tex(int u, uint32_t off, int w, int h, int levels, int min, int mip, int mag, int wrap_s, int wrap_t,
                   int fmt)
{
    r300_unit_tex_q(u, off, w, h, levels, min, mip, mag, wrap_s, wrap_t, fmt, 1, 0);
}

void r300_unit_tex_q(int u, uint32_t off, int w, int h, int levels, int min, int mip, int mag, int wrap_s, int wrap_t,
                     int fmt, int aniso, int bias256)
{
    r300_unit_tex_x(u, off, w, h, levels, min, mip, mag, wrap_s, wrap_t, fmt, aniso, bias256, 0, 0);
}

/* (D10b) as r300_unit_tex_q, and: pitch_px non-zero, a rectangle's single level at that pitch (TXPITCH_EN, TX_FORMAT2:
 * Mesa's stride addressing); cube, a cube map (TX_FORMAT1's CUBIC_MAP, the faces of each level after one another) */
void r300_unit_tex_x(int u, uint32_t off, int w, int h, int levels, int min, int mip, int mag, int wrap_s, int wrap_t,
                     int fmt, int aniso, int bias256, int pitch_px, int cube)
{
    const uint32_t o = 4u * (uint32_t)u;
    int bias;
    uint32_t hq;
    /* (anisotropic: the linear filters' field 3, the ratio's code 0-4 for 1:1 to 16:1) */
    const uint32_t an = aniso > 1 ? 3u : 0u,
                   ratio = aniso >= 16 ? 4u : aniso >= 8 ? 3u : aniso >= 4 ? 2u : aniso >= 2 ? 1u : 0u;
    TR('T', off, (uint32_t)w | (uint32_t)h << 16, (uint32_t)u | (uint32_t)levels << 4 | (uint32_t)fmt << 8 | (uint32_t)mip << 12);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_TX_INVALTAGS, 0);
    out(R300_TX_FILTER0_0 + o, ((uint32_t)u << R300_TX_ID_SHIFT) | R300_TX_CLAMP_S((uint32_t)wrap_s) |
                               R300_TX_CLAMP_T((uint32_t)wrap_t) |
                               (mag ? (an ? an << 9 : R300_TX_MAG_FILTER_LINEAR) : R300_TX_MAG_FILTER_NEAREST) |
                               ((uint32_t)(min ? (an ? an : 2) : 1) << R300_TX_MIN_FILTER_SHIFT) |
                               ((uint32_t)(levels > 1 ? mip : 0) << R300_TX_MIP_FILTER_SHIFT) | ratio << 21);
    /* (the R500's own ratio, 0-63 for 1-16, and HIGH_QUALITY, only when asked: Mesa's r500_anisotropy; the bias,
       signed 10 bits in 32nds, rounded (Mesa's adds a 32nd to every bias, 0 included) */
    bias = (bias256 + (bias256 >= 0 ? 4 : -4)) / 8;
    bias = bias > 511 ? 511 : bias < -512 ? -512 : bias;
    hq = (aniso - 1) * 42 / 10 > 63 ? 63u : (uint32_t)((aniso - 1) * 42 / 10);
    out(R300_TX_FILTER1_0 + o, ((radeon.flags & RADEON_R500) && r300_aniso_hq && aniso > 1 ? hq << 23 | 1u << 30 : 0u) |
                               ((uint32_t)bias << R300_LOD_BIAS_SHIFT & R300_LOD_BIAS_MASK));
    out(R300_TX_FORMAT0_0 + o, ((uint32_t)(w - 1) << R300_TXWIDTH_SHIFT) | ((uint32_t)(h - 1) << R300_TXHEIGHT_SHIFT) |
                               (pitch_px ? R300_TXPITCH_EN : (uint32_t)(levels - 1) << R300_TX_MAX_MIP_LEVEL_SHIFT));
    out(R300_TX_FORMAT1_0 + o, r300_tex_format(fmt) | (cube ? R300_TX_FORMAT_CUBIC_MAP : 0u));
    out(R300_TX_FORMAT2_0 + o, pitch_px ? (uint32_t)(pitch_px - 1) & 0x1fffu : 0u);
    out(R300_TX_OFFSET_0 + o, radeon.fb_location + off);
    out(R300_TX_BORDER_COLOR_0 + o, 0);
}

void r300_unit_border(int u, uint32_t border) { out(R300_TX_BORDER_COLOR_0 + 4u * (uint32_t)u, border); }

void r300_unit_z(int u, uint32_t off, int w, int h, int min, int mag, int wrap_s, int wrap_t, int fmt, int cmp,
                 int dmode, float border)
{
    const uint32_t o = 4u * (uint32_t)u;
    /* (the depth's channel: X, but Y16X16's Y for Z24 on the R300/R420) */
    const uint32_t c = fmt == R300_TEXF_Z24 && !R500 ? R300_TX_FORMAT_Y : R300_TX_FORMAT_X;
    const uint32_t lay = fmt == R300_TEXF_Z16 ? R300_TX_FORMAT_X16 : R500 ? R300_TX_FORMAT_Y8X24 : R300_TX_FORMAT_Y16X16;
    uint32_t rgb = c, a = cmp ? c : dmode == 0 ? R300_TX_FORMAT_ONE : c;
    double b = border < 0 ? 0 : border > 1 ? 1 : border;
    if (!cmp && dmode == 2)
        rgb = R300_TX_FORMAT_ZERO;
    TR('T', off, (uint32_t)w | (uint32_t)h << 16, (uint32_t)u | 1u << 4 | (uint32_t)fmt << 8);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_TX_INVALTAGS, 0);
    out(R300_TX_FILTER0_0 + o, ((uint32_t)u << R300_TX_ID_SHIFT) | R300_TX_CLAMP_S((uint32_t)wrap_s) |
                               R300_TX_CLAMP_T((uint32_t)wrap_t) |
                               (mag ? R300_TX_MAG_FILTER_LINEAR : R300_TX_MAG_FILTER_NEAREST) |
                               ((uint32_t)(min ? 2 : 1) << R300_TX_MIN_FILTER_SHIFT));
    out(R300_TX_FILTER1_0 + o, 0);
    out(R300_TX_FORMAT0_0 + o, ((uint32_t)(w - 1) << R300_TXWIDTH_SHIFT) | ((uint32_t)(h - 1) << R300_TXHEIGHT_SHIFT));
    out(R300_TX_FORMAT1_0 + o, rgb << R300_TX_FORMAT_B_SHIFT | rgb << R300_TX_FORMAT_G_SHIFT |
                               rgb << R300_TX_FORMAT_R_SHIFT | a << R300_TX_FORMAT_A_SHIFT | lay);
    out(R300_TX_FORMAT2_0 + o, fmt == R300_TEXF_Z24 && R500 ? R500_TXFORMAT_MSB : 0u);
    out(R300_TX_OFFSET_0 + o, radeon.fb_location + off);
    /* (the border as the texture's own depth: Mesa's r300_state_derived.c) */
    out(R300_TX_BORDER_COLOR_0 + o, fmt == R300_TEXF_Z16 ? (uint32_t)(b * 65535.0 + 0.5)
                                    : R500 ? (uint32_t)(b * 16777215.0 + 0.5) << 8 : (uint32_t)(b * 65535.0 + 0.5) << 16);
}

/* GL's fog per pixel (RX5): mode 1 LINEAR, 2 EXP, 3 EXP2 from the distance the fog set carries, its constants in the
 * alpha of fragment constants 6 (LINEAR's scale, or EXP's and EXP2's exponent factor, log2 e folded in for EX2) and 5
 * (LINEAR's offset): the alpha half reads them through its own ports (an alpha operand's r, g or b comes through the
 * RGB half's ports: bench F, 2026-11-30, the factor read the colour's red); mode 0 (the default): the set carries the
 * factor itself (DTRI3 fog=1). */
static int fog_mode;

void r300_fog(int mode, float start, float end, float density)
{
    float a[4] = { 0, 0, 0, 0 }, b[4] = { 0, 0, 0, 0 };
    fog_mode = mode;
    if (mode == 1) {
        if (end != start)
            a[3] = -1.0f / (end - start), b[3] = end / (end - start);
        else
            b[3] = 1.0f;
    } else if (mode == 2)
        a[3] = -density * 1.44269504f;
    else if (mode == 3)
        a[3] = -density * density * 1.44269504f;
    r300_env_color(6, a);
    r300_env_color(5, b);
}

/* GL_FOG_COLOR: fragment constant 7 */
void r300_fog_color(const float *rgb)
{
    float c[4];
    c[0] = rgb[0], c[1] = rgb[1], c[2] = rgb[2], c[3] = 1.0f;     /* (no initialiser from variables: Open Watcom's C89) */
    r300_env_color(7, c);
}

/* Texture unit u as r300_tex0 sets unit 0 (the enable bit left to the program: r300_fprog_env) */
void r300_unit(int u, uint32_t off, int w, int h, int pitch_px, int linear)
{
    const uint32_t o = 4u * (uint32_t)u;
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_TX_INVALTAGS, 0);
    out(R300_TX_FILTER0_0 + o, ((uint32_t)u << R300_TX_ID_SHIFT) | R300_TX_CLAMP_S(R300_TX_CLAMP_WRAP) |
                               R300_TX_CLAMP_T(R300_TX_CLAMP_WRAP) |
                               (linear ? R300_TX_MAG_FILTER_LINEAR | R300_TX_MIN_FILTER_LINEAR
                                       : R300_TX_MAG_FILTER_NEAREST | R300_TX_MIN_FILTER_NEAREST));
    out(R300_TX_FILTER1_0 + o, 0);
    out(R300_TX_FORMAT0_0 + o, ((uint32_t)(w - 1) << R300_TXWIDTH_SHIFT) | ((uint32_t)(h - 1) << R300_TXHEIGHT_SHIFT) |
                               R300_TXPITCH_EN);
    out(R300_TX_FORMAT1_0 + o, R300_EASY_TX_FORMAT(X, Y, Z, W, W8Z8Y8X8));
    out(R300_TX_FORMAT2_0 + o, (uint32_t)(pitch_px - 1));
    out(R300_TX_OFFSET_0 + o, radeon.fb_location + off);
    out(R300_TX_BORDER_COLOR_0 + o, 0);
}

/* Mipmapped textures, linear (Mesa 7.0.3's r300SetTexImages): each level's rows padded to 32 bytes, the levels one
 * after another from the base, each at a 32-byte boundary; the size word with the levels - 1 and no TXPITCH_EN. */
uint32_t r300_mip_offset_cpp(int w, int h, int level, int cpp)
{
    uint32_t off = 0;
    int l;
    for (l = 0; l < level; l++) {
        off = (off + 31u) & ~31u;
        off += (((uint32_t)w * (uint32_t)cpp + 31u) & ~31u) * (uint32_t)h;
        w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
    }
    return (off + 31u) & ~31u;
}

uint32_t r300_mip_offset(int w, int h, int level) { return r300_mip_offset_cpp(w, h, level, 4); }

static int dxt_of(int f) { return f == R300_TEXF_DXT1 || f == R300_TEXF_DXT1A ? 8 : f == R300_TEXF_DXT3 || f == R300_TEXF_DXT5 ? 16 : 0; }

uint32_t r300_level_pitch(int f, int w)
{
    const int b = dxt_of(f);
    const uint32_t n = b ? (uint32_t)((w + 3) / 4) * (uint32_t)b : (uint32_t)w * (uint32_t)r300_tex_cpp(f);
    return (n + 31u) & ~31u;
}

int r300_level_rows(int f, int h) { return dxt_of(f) ? (h + 3) / 4 : h; }

uint32_t r300_mip_offset_fmt(int f, int w, int h, int level)
{
    uint32_t off = 0;
    int l;
    for (l = 0; l < level; l++) {
        off += r300_level_pitch(f, w) * (uint32_t)r300_level_rows(f, h);
        w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1;
    }
    return off;
}

uint32_t r300_tex_format(int f)
{
    switch (f) {
    case R300_TEXF_RGB565: return R300_EASY_TX_FORMAT(X, Y, Z, ONE, Z5Y6X5);
    case R300_TEXF_ARGB1555: return R300_EASY_TX_FORMAT(X, Y, Z, W, W1Z5Y5X5);
    case R300_TEXF_ARGB4444: return R300_EASY_TX_FORMAT(X, Y, Z, W, W4Z4Y4X4);
    case R300_TEXF_L8: return R300_EASY_TX_FORMAT(X, X, X, ONE, X8);
    case R300_TEXF_I8: return R300_EASY_TX_FORMAT(X, X, X, X, X8);
    case R300_TEXF_A8: return R300_EASY_TX_FORMAT(ZERO, ZERO, ZERO, X, X8);
    case R300_TEXF_LA88: return R300_EASY_TX_FORMAT(X, X, X, Y, Y8X8);
    /* (DXT: Mesa's swizzle for S3TC, red and blue the other way round from the plain formats' in its terms: here,
     * whose arguments are blue, green, red, alpha, the same as ARGB8888's; DXT1 without alpha, one) */
    case R300_TEXF_DXT1: return R300_EASY_TX_FORMAT(X, Y, Z, ONE, DXT1);
    case R300_TEXF_DXT1A: return R300_EASY_TX_FORMAT(X, Y, Z, W, DXT1);
    case R300_TEXF_DXT3: return R300_EASY_TX_FORMAT(X, Y, Z, W, DXT3);
    case R300_TEXF_DXT5: return R300_EASY_TX_FORMAT(X, Y, Z, W, DXT5);
    case R300_TEXF_Z16: return R300_EASY_TX_FORMAT(X, X, X, X, X16);           /* (D10: r300_unit_z's own swizzles) */
    case R300_TEXF_Z24: return R500 ? R300_EASY_TX_FORMAT(X, X, X, X, Y8X24) : R300_EASY_TX_FORMAT(Y, Y, Y, Y, Y16X16);
    default: return R300_EASY_TX_FORMAT(X, Y, Z, W, W8Z8Y8X8);
    }
}

int r300_tex_cpp(int f)
{
    return f == R300_TEXF_ARGB8888 || f == R300_TEXF_Z24 ? 4 : f == R300_TEXF_L8 || f == R300_TEXF_I8 || f == R300_TEXF_A8
         ? 1 : 2;
}

void r300_unit_mip(int u, uint32_t off, int w, int h, int levels, int min, int mip, int mag)
{
    const uint32_t o = 4u * (uint32_t)u;
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_TX_INVALTAGS, 0);
    out(R300_TX_FILTER0_0 + o, ((uint32_t)u << R300_TX_ID_SHIFT) | R300_TX_CLAMP_S(R300_TX_CLAMP_WRAP) |
                               R300_TX_CLAMP_T(R300_TX_CLAMP_WRAP) |
                               (mag ? R300_TX_MAG_FILTER_LINEAR : R300_TX_MAG_FILTER_NEAREST) |
                               ((uint32_t)(min ? 2 : 1) << R300_TX_MIN_FILTER_SHIFT) |
                               ((uint32_t)mip << R300_TX_MIP_FILTER_SHIFT));
    out(R300_TX_FILTER1_0 + o, 0);
    out(R300_TX_FORMAT0_0 + o, ((uint32_t)(w - 1) << R300_TXWIDTH_SHIFT) | ((uint32_t)(h - 1) << R300_TXHEIGHT_SHIFT) |
                               ((uint32_t)(levels - 1) << R300_TX_MAX_MIP_LEVEL_SHIFT));
    out(R300_TX_FORMAT1_0 + o, R300_EASY_TX_FORMAT(X, Y, Z, W, W8Z8Y8X8));
    out(R300_TX_FORMAT2_0 + o, 0);
    out(R300_TX_OFFSET_0 + o, radeon.fb_location + off);
    out(R300_TX_BORDER_COLOR_0 + o, 0);
}

/* One ALU instruction, its RGB and alpha halves: sources by address (temps 0-31), the result into temp d, or (out)
 * to the output, clamped. */
/* (set for one instruction: alu_cl the halves clamped, bit 0 RGB, bit 1 alpha (a difference may be negative: 0); alu_aop
 * the alpha half's operation, 0 MAD (8 EX2: fog)) */
static int nalu, alu_cl = 3, alu_aop, alu_rop, alu_wm = 3, alu_omod[2];
static void alu(uint32_t rgb_src, uint32_t rgb_sel, uint32_t a_src, uint32_t a_sel, int d, int to_out)
{
    /* (alu_wm: the halves written, bit 0 RGB, bit 1 alpha; alu_omod: each half's output modifier, 1 x2, 2 x4) */
    const uint32_t clamp = (alu_cl & 1) ? R300_ALU_RGB_CLAMP : 0u, aclamp = (alu_cl & 2) ? R300_ALU_ALPHA_CLAMP : 0u;
    const uint32_t aop = (uint32_t)alu_aop, rop = (uint32_t)alu_rop, wm = (uint32_t)alu_wm;
    const uint32_t om0 = (uint32_t)alu_omod[0], om1 = (uint32_t)alu_omod[1];
    const uint32_t ra = rgb_src | R300_ALU_RGB_ADDRD(d) | R300_ALU_RGB_TARGET_A |
                        (!(wm & 1u) ? 0u : to_out ? R300_ALU_RGB_OMASK(R300_ALU_RGB_MASK_RGB)
                                                   : R300_ALU_RGB_WMASK(R300_ALU_RGB_MASK_RGB));
    const uint32_t ri = rgb_sel | R300_ALU_RGB_OP(rop) | R300_ALU_RGB_OMOD(om0) | clamp;
    const uint32_t aa = a_src | R300_ALU_ALPHA_ADDRD(d) | R300_ALU_ALPHA_TARGET_A |
                        R300_ALU_ALPHA_OMASK_W(R300_ALU_ALPHA_MASK_NONE) |
                        (!(wm & 2u) ? 0u : to_out ? R300_ALU_ALPHA_OMASK(R300_ALU_ALPHA_MASK_A)
                                                   : R300_ALU_ALPHA_WMASK(R300_ALU_ALPHA_MASK_A));
    const uint32_t ai = a_sel | R300_ALU_ALPHA_OP(aop) | R300_ALU_ALPHA_OMOD(om1) | aclamp;
    alu_cl = 3, alu_aop = alu_rop = 0, alu_wm = 3, alu_omod[0] = alu_omod[1] = 0;
    if (R500) {
        if (r5n < R5_MAX)
            r500_from_r300(ra, ri, aa, ai, r5w + 6 * r5n++);
    } else {
        out(R300_US_ALU_RGB_ADDR(nalu), ra);
        out(R300_US_ALU_RGB_INST(nalu), ri);
        out(R300_US_ALU_ALPHA_ADDR(nalu), aa);
        out(R300_US_ALU_ALPHA_INST(nalu), ai);
    }
    nalu++;
}

/* MAD's three operands (a * b + c), each a selector (and no modifier) */
#define RGB3(a, b, c) (R300_ALU_RGB_SEL_A(a) | R300_ALU_RGB_SEL_B(b) | R300_ALU_RGB_SEL_C(c))
#define ALPHA3(a, b, c) (R300_ALU_ALPHA_SEL_A(a) | R300_ALU_ALPHA_SEL_B(b) | R300_ALU_ALPHA_SEL_C(c))

/* The fragment program for n units: a texture instruction each (unit u at temp u + 1's coordinates into temp u + 1),
 * then each unit's environment on the colour in temp 0 (GL's: REPLACE takes the texel, MODULATE multiplies, DECAL
 * mixes by the texel's alpha and keeps the colour's, ADD adds the colours and multiplies the alphas, BLEND mixes the
 * colour towards the unit's environment colour by the texel and multiplies the alphas), one MAD each, the last one
 * to the output. Source 0 is the current colour, source 1 the texel; DECAL's texel minus colour comes from the
 * presubtract (src1 - src0). BLEND's sources: 0 the colour, 1 the environment colour (constant u), 2 the texel,
 * the presubtract giving environment colour minus colour.
 *
 * The presubtract only in the program's first ALU instruction: there it reads the rasteriser's colour; after an ALU
 * instruction has written temp 0, it read temp 0 as it was before (bench F, 2026-11-29: MODULATE then DECAL mixed
 * by texel minus the colour from before the MODULATE, 43,340 of 45,056 pixels off; a NOP between didn't help). So
 * from the second unit on, DECAL and BLEND take two instructions: the difference into temp n + 1 (a MAD with the
 * colour negated), then the mix, each reading the previous result through a plain operand. */
void r300_fprog_env(int n, const int *env)
{
    int u;
    fp_forget();
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_TX_ENABLE, (1u << n) - 1u);
    prog_begin();
    for (u = 0; u < n; u++)
        tex_inst(u, u + 1, u + 1);
    nalu = 0;
    if (!n && !lay_fog)
        alu(R300_ALU_RGB_ADDR0(0), RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0),
            R300_ALU_ALPHA_ADDR0(0), ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), 0, 1);
    for (u = 0; u < n; u++) {
        const uint32_t ra = R300_ALU_RGB_ADDR0(0) | R300_ALU_RGB_ADDR1(u + 1) | R300_ALU_RGB_ADDR2(0);
        const uint32_t aa = R300_ALU_ALPHA_ADDR0(0) | R300_ALU_ALPHA_ADDR1(u + 1) | R300_ALU_ALPHA_ADDR2(0);
        const int last = u == n - 1 && !lay_fog;
        const int k = n + 1 + lay_fog;                      /* (the spare temp for a difference) */
        if (nalu && (env[u] == R300_ENV_DECAL || env[u] == R300_ENV_BLEND)) {
            const uint32_t src = env[u] == R300_ENV_BLEND ? R300_ALU_RGB_CONST(u) : (uint32_t)(u + 1);
            /* temp k = (texel or environment colour) - colour, unclamped (it may be negative: clamped, a texel darker
             * than the colour left the colour as it was, bench F 2026-11-29) */
            alu_cl = 0;
            alu(R300_ALU_RGB_ADDR0(0) | R300_ALU_RGB_ADDR1(src) | R300_ALU_RGB_ADDR2(0),
                RGB3(R300_ALU_RGB_SRC1_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_SRC0_RGB) |
                    R300_ALU_RGB_MOD_C(R300_ALU_RGB_MOD_NEG),
                aa, ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), k, 0);
            if (env[u] == R300_ENV_DECAL)           /* colour + texel alpha (alpha source 1) * difference */
                alu(R300_ALU_RGB_ADDR0(0) | R300_ALU_RGB_ADDR1(u + 1) | R300_ALU_RGB_ADDR2(k),
                    RGB3(R300_ALU_RGB_SRC1_AAA, R300_ALU_RGB_SRC2_RGB, R300_ALU_RGB_SRC0_RGB),
                    aa, ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), 0, last);
            else                                    /* colour + texel * difference; alphas multiplied */
                alu(R300_ALU_RGB_ADDR0(0) | R300_ALU_RGB_ADDR1(k) | R300_ALU_RGB_ADDR2(u + 1),
                    RGB3(R300_ALU_RGB_SRC2_RGB, R300_ALU_RGB_SRC1_RGB, R300_ALU_RGB_SRC0_RGB),
                    aa, ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_0_0), 0, last);
            continue;
        }
        switch (env[u]) {
        case R300_ENV_BLEND:
            alu(R300_ALU_RGB_ADDR0(0) | R300_ALU_RGB_ADDR1(R300_ALU_RGB_CONST(u)) | R300_ALU_RGB_ADDR2(u + 1),
                RGB3(R300_ALU_RGB_SRC2_RGB, R300_ALU_RGB_SRCP_RGB, R300_ALU_RGB_SRC0_RGB) |
                    R300_ALU_RGB_SRCP_OP(R300_ALU_RGB_SRCP_OP_RGB1_MINUS_RGB0),
                aa, ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_0_0), 0, last);
            break;
        case R300_ENV_REPLACE:
            alu(ra, RGB3(R300_ALU_RGB_SRC1_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0),
                aa, ALPHA3(R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), 0, last);
            break;
        case R300_ENV_DECAL:
            alu(ra, RGB3(R300_ALU_RGB_SRC1_AAA, R300_ALU_RGB_SRCP_RGB, R300_ALU_RGB_SRC0_RGB) |
                        R300_ALU_RGB_SRCP_OP(R300_ALU_RGB_SRCP_OP_RGB1_MINUS_RGB0),
                aa, ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), 0, last);
            break;
        case R300_ENV_ADD:
            alu(ra, RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_SRC1_RGB),
                aa, ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_0_0), 0, last);
            break;
        default:                                            /* MODULATE */
            alu(ra, RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_SRC1_RGB, R300_ALU_RGB_0_0),
                aa, ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_0_0), 0, last);
            break;
        }
    }
    if (lay_fog) {
        /* GL's fog: the colour mixed towards the fog colour (constant 7) by the interpolated factor f (temp n + 1's
         * first component): temp n + 2 = colour - fog colour, unclamped; out = f * that + fog colour; alpha kept.
         * Plain operands only (a presubtract after an ALU write reads the old value). */
        const int f = n + 1, k = n + 2;
        alu_cl = 0;
        alu(R300_ALU_RGB_ADDR0(0) | R300_ALU_RGB_ADDR1(R300_ALU_RGB_CONST(7)) | R300_ALU_RGB_ADDR2(0),
            RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_SRC1_RGB) | R300_ALU_RGB_MOD_C(R300_ALU_RGB_MOD_NEG),
            R300_ALU_ALPHA_ADDR0(0), ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), k, 0);
        alu(R300_ALU_RGB_ADDR0(f) | R300_ALU_RGB_ADDR1(k) | R300_ALU_RGB_ADDR2(R300_ALU_RGB_CONST(7)),
            RGB3(R300_ALU_RGB_SRC0_RRR, R300_ALU_RGB_SRC1_RGB, R300_ALU_RGB_SRC2_RGB),
            R300_ALU_ALPHA_ADDR0(0), ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), 0, 1);
    }
    fprog_finish(n, n + 1 + lay_fog);       /* (the highest temp used: the spare for a difference) */
}

/* A float as the fragment unit's 24-bit float (Mesa 7.0.3's r300PackFloat24: the sign, a 7-bit exponent biased 63,
 * the fraction's top 16 bits): IEEE's exponent less 64, its fraction less its 7 low bits; 0 and the tiny as 0. */
static uint32_t float24(float f)
{
    union { float f; uint32_t u; } v;
    uint32_t e;
    v.f = f;
    e = (v.u >> 23) & 0xFFu;
    if (e <= 64u)
        return 0;
    return ((v.u >> 8) & 0x800000u) | ((e - 64u) << 16) | ((v.u & 0x7FFFFFu) >> 7);
}

void r300_env_color(int u, const float *rgba)
{
    int i;
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    if (R500) {                                 /* (the R500's constants: IEEE floats through the vector port) */
        pout(R500_GA_US_VECTOR_INDEX, R500_GA_US_VECTOR_INDEX_TYPE_CONST | (uint32_t)u);
        for (i = 0; i < 4; i++)
            poutf(R500_GA_US_VECTOR_DATA, rgba[i]);
        return;
    }
    for (i = 0; i < 4; i++)
        out(R300_PFS_PARAM_0_X + 16u * (uint32_t)u + 4u * (uint32_t)i, float24(rgba[i]));
}

/* GL's blending (Mesa 7.0.3's r300SetBlendState): the colour's control with the enable, separate alpha and read
 * bits, the alpha's the same factors, the equation add clamped; off, ONE and ZERO without the enable. */
void r300_blend(int on, int src, int dst)
{
    const uint32_t f = on ? ((uint32_t)src << R300_SRC_BLEND_SHIFT) | ((uint32_t)dst << R300_DST_BLEND_SHIFT)
                          : ((uint32_t)R300_BLEND_GL_ONE << R300_SRC_BLEND_SHIFT) |
                                ((uint32_t)R300_BLEND_GL_ZERO << R300_DST_BLEND_SHIFT);
    TR('B', on, src, dst);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_RB3D_BLENDCNTL, f | R300_COMB_FCN_ADD_CLAMP | (on ? R300_BLEND_ENABLE_BITS : 0u));
    out(R300_RB3D_ABLENDCNTL, f | R300_COMB_FCN_ADD_CLAMP);
}

/* GL's alpha test: FG_ALPHA_FUNC's reference (8 bits), the function (GL's order: never, less, equal, lequal, greater,
 * notequal, gequal, always) and the enable; the R500's reference 10 bits unless told 8 (Mesa's r300_emit.c) */
int r300_a2c;

void r300_alpha_test(int on, int func, int ref)
{
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_FG_ALPHA_FUNC, (on ? ((uint32_t)ref & 255u) | ((uint32_t)func << 8) | R300_ALPHA_TEST_ENABLE |
                                  (R500 ? R500_FG_ALPHA_FUNC_8BIT : 0u) : 0u) |
                            /* (D3: alpha to coverage while multisampling; Mesa sets 3 of 6 for every count) */
                            (r300_a2c && r300_ms ? R300_FG_ALPHA_FUNC_MASK_ENABLE | R300_FG_ALPHA_FUNC_CFG_3_OF_6
                                                 : 0u));
}

/* (D3) GB_AA_CONFIG and the sample positions (Mesa's r300_emit.c: twelfths of a pixel, GB_TILE_CONFIG's SUBPIXEL;
 * unused samples at valid ones' places; D0 the least x and y over all six, an x of 8 written as 7). 0 or 1: off. */
void r300_msaa(int samples)
{
    static const uint8_t l1[12] = { 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6 },
                         l2[12] = { 3, 9, 9, 3, 9, 3, 9, 3, 9, 3, 9, 3 },
                         l4[12] = { 4, 4, 8, 8, 2, 10, 10, 2, 10, 2, 10, 2 },
                         l6[12] = { 3, 1, 7, 3, 11, 5, 1, 7, 5, 9, 9, 10 };
    const uint8_t *p = samples == 6 ? l6 : samples == 4 ? l4 : samples == 2 ? l2 : l1;
    uint32_t dx = 11, dy = 11, d1 = 11;
    int i;
    for (i = 0; i < 12; i++) {
        if (p[i] < d1) d1 = p[i];
        if (!(i & 1) && p[i] < dx) dx = p[i];
        if ((i & 1) && p[i] < dy) dy = p[i];
    }
    if (dx == 8)
        dx = 7;
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_GB_AA_CONFIG, samples > 1 ? 1u | (samples == 6 ? 3u : samples == 4 ? 2u : 0u) << 1 : 0u);
    out(R300_GB_MSPOS0, (uint32_t)p[0] | (uint32_t)p[1] << 4 | (uint32_t)p[2] << 8 | (uint32_t)p[3] << 12 |
                        (uint32_t)p[4] << 16 | (uint32_t)p[5] << 20 | dy << 24 | dx << 28);
    out(R300_GB_MSPOS1, (uint32_t)p[6] | (uint32_t)p[7] << 4 | (uint32_t)p[8] << 8 | (uint32_t)p[9] << 12 |
                        (uint32_t)p[10] << 16 | (uint32_t)p[11] << 20 | d1 << 24);
}

/* (D3) The resolve around a quad the caller draws over the whole multisample buffer: the chip writes each pixel's
 * samples averaged (alpha too) to dst (Mesa's r300_simple_msaa_resolve). The colour pitch carries the destination's
 * tiling meanwhile (linear: none). */
void r300_resolve_begin(uint32_t ms_off, int pitch_px, uint32_t dst_off, int dst_pitch_px)
{
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_RB3D_COLOROFFSET0, radeon.fb_location + ms_off);
    out(R300_RB3D_COLORPITCH0, (uint32_t)pitch_px | R300_COLORFORMAT_ARGB8888);
    out(R300_RB3D_AARESOLVE_OFFSET, radeon.fb_location + dst_off);
    out(R300_RB3D_AARESOLVE_PITCH, (uint32_t)dst_pitch_px & 0x3ffeu);
    out(R300_RB3D_AARESOLVE_CTL, R300_AARESOLVE_MODE_RESOLVE | R300_AARESOLVE_ALPHA_AVERAGE);
}

void r300_resolve_end(void)
{
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
    out(R300_RB3D_AARESOLVE_CTL, 0);
}

/* r300_fprog: each stage's colour and alpha operations by GL 1.3's table of environments and base formats (GL_ADD's
 * from GL 1.3 too), on the colour Cf in temp 0, the texel Ct in temp u + 1 and the environment colour Cc in constant
 * u. A mix (DECAL's by the texel's alpha, BLEND's towards Cc) takes a first instruction for the difference into the
 * spare temp (unclamped), then the stage's own, all with plain operands: never the presubtract (bench F: after an
 * ALU write it reads the old value). */
enum { R_CUR, R_TEX, R_MOD, R_ADD, R_DECAL, R_BLEND };
enum { A_CUR, A_TEX, A_MOD, A_ADD, A_BLEND };

static void stage_ops(int env, int fam, int *r, int *a)
{
    const int rgbless = fam == R300_FAM_ALPHA, alphaless = fam == R300_FAM_RGB || fam == R300_FAM_LUM;
    switch (env) {
    case R300_ENV_REPLACE:
        *r = rgbless ? R_CUR : R_TEX, *a = alphaless ? A_CUR : A_TEX;
        break;
    case R300_ENV_DECAL:
        *r = fam == R300_FAM_RGBA ? R_DECAL : fam == R300_FAM_RGB ? R_TEX : R_CUR, *a = A_CUR;
        break;
    case R300_ENV_BLEND:
        *r = rgbless ? R_CUR : R_BLEND, *a = alphaless ? A_CUR : fam == R300_FAM_INT ? A_BLEND : A_MOD;
        break;
    case R300_ENV_ADD:
        *r = rgbless ? R_CUR : R_ADD, *a = alphaless ? A_CUR : fam == R300_FAM_INT ? A_ADD : A_MOD;
        break;
    default:                                                /* MODULATE */
        *r = rgbless ? R_CUR : R_MOD, *a = alphaless ? A_CUR : A_MOD;
        break;
    }
}

static int combine_tmp, combine_prim;

/* GL_COMBINE_ARB (RX5): a stage's colour, then its alpha, each its own instruction (an RGB operand's alpha comes through
 * the alpha half's port of the same number, which the alpha half's own operands would want too), into temp 0. An
 * argument's 1 - x first into a temp of its own (tmp + i); INTERPOLATE's and ADD_SIGNED's partial results into tmp + 3.
 * Sources: PREVIOUS temp 0, a unit's texel temp u + 1, CONSTANT the stage's constant u, PRIMARY_COLOR temp prim (the
 * rasteriser's colour, copied there first). */
static uint32_t csrc_reg(const r300_arg *a, int u, int prim)
{
    if (a->src == R300_CSRC_PREVIOUS)
        return 0;
    if (a->src == R300_CSRC_PRIMARY)
        return (uint32_t)prim;
    if (a->src == R300_CSRC_CONSTANT)
        return R300_ALU_RGB_CONST(u);
    return (uint32_t)(a->src + 1);
}

static void combine_half(int alpha, const r300_stage *s, int u, int prim, int tmp)
{
    uint32_t reg[3], sel[3], addr = 0, ins;
    int i, fn = s->fn[alpha];
    const int nargs = fn == R300_CMB_REPLACE ? 1 : fn == R300_CMB_INTERPOLATE ? 3 : 2;
    if (alpha && s->fn[0] == R300_CMB_DOT3_RGBA)
        return;                             /* (DOT3_RGBA's colour instruction wrote the alpha too) */
    for (i = 0; i < nargs; i++) {
        const r300_arg *a = &s->arg[alpha][i];
        const int use_alpha = alpha || a->op == R300_COP_ALPHA || a->op == R300_COP_ONE_MINUS_ALPHA;
        const int minus = a->op == R300_COP_ONE_MINUS_COLOR || a->op == R300_COP_ONE_MINUS_ALPHA;
        reg[i] = csrc_reg(a, u, prim);
        if (minus) {                        /* temp tmp + i = 1 - x (x the colour, its alpha, or the alpha) */
            alu_cl = 0, alu_wm = alpha ? 2 : 1;
            if (alpha)
                alu(0, 0, R300_ALU_ALPHA_ADDR0(reg[i]),
                    ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_1_0) |
                        R300_ALU_ALPHA_MOD_A(R300_ALU_ALPHA_MOD_NEG), tmp + i, 0);
            else
                alu(R300_ALU_RGB_ADDR0(reg[i]),
                    RGB3(use_alpha ? R300_ALU_RGB_SRC0_AAA : R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_1_0) |
                        R300_ALU_RGB_MOD_A(R300_ALU_RGB_MOD_NEG), R300_ALU_ALPHA_ADDR0(reg[i]), 0, tmp + i, 0);
            reg[i] = (uint32_t)(tmp + i);
            sel[i] = alpha ? R300_ALU_ALPHA_SRC0_A + (uint32_t)i : R300_ALU_RGB_SRC0_RGB + 4u * (uint32_t)i;
        } else
            sel[i] = alpha ? R300_ALU_ALPHA_SRC0_A + (uint32_t)i
                   : use_alpha ? R300_ALU_RGB_SRC0_AAA + (uint32_t)i : R300_ALU_RGB_SRC0_RGB + 4u * (uint32_t)i;
    }
    /* (ports: argument i on port i, RGB's and alpha's alike, so an RGB operand's alpha reads the same register) */
    for (i = 0; i < nargs; i++)
        addr |= alpha ? reg[i] << (6 * i) : reg[i] << (6 * i);
    if (!alpha && (fn == R300_CMB_DOT3_RGB || fn == R300_CMB_DOT3_RGBA)) {
        /* GL_ARB_texture_env_dot3: 4 ((a0 - 0.5) . (a1 - 0.5)) = (2 a0 - 1) . (2 a1 - 1): each argument's 2 a - 1 into
         * tmp + i (a - 0.5, the output doubled, unclamped), then DP3 (the dot on every channel; DOT3_RGBA's alpha the
         * same, by the alpha half's DP) */
        for (i = 0; i < 2; i++) {
            alu_cl = 0, alu_wm = 1, alu_omod[0] = 1;
            alu(addr, RGB3(sel[i], R300_ALU_RGB_1_0, R300_ALU_RGB_0_5) | R300_ALU_RGB_MOD_C(R300_ALU_RGB_MOD_NEG), addr, 0,
                tmp + i, 0);
        }
        alu_rop = R300_ALU_RGB_OP_DP3;
        alu_omod[0] = alu_omod[1] = s->scale[0] >= 4 ? 2 : s->scale[0] >= 2 ? 1 : 0;
        if (fn == R300_CMB_DOT3_RGBA)
            alu_aop = R300_ALU_ALPHA_OP_DP;
        else
            alu_wm = 1;
        alu((uint32_t)tmp | (uint32_t)(tmp + 1) << 6, RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_SRC1_RGB, R300_ALU_RGB_0_0),
            (uint32_t)tmp | (uint32_t)(tmp + 1) << 6, 0, 0, 0);
        return;
    }
    if (fn == R300_CMB_INTERPOLATE || fn == R300_CMB_ADD_SIGNED) {
        /* temp tmp + 3 = a0 - a1 (INTERPOLATE) or a0 + a1 (ADD_SIGNED), unclamped */
        const uint32_t neg1 = fn == R300_CMB_INTERPOLATE ? 1u : 0u;
        alu_cl = 0, alu_wm = alpha ? 2 : 1;
        if (alpha)
            alu(0, 0, addr, ALPHA3(sel[0], R300_ALU_ALPHA_1_0, sel[1]) | R300_ALU_ALPHA_MOD_C(neg1), tmp + 3, 0);
        else
            alu(addr, RGB3(sel[0], R300_ALU_RGB_1_0, sel[1]) | R300_ALU_RGB_MOD_C(neg1), addr, 0, tmp + 3, 0);
    }
    alu_wm = alpha ? 2 : 1;
    alu_omod[alpha] = s->scale[alpha] >= 4 ? 2 : s->scale[alpha] >= 2 ? 1 : 0;
    if (fn == R300_CMB_INTERPOLATE) {       /* a2 (a0 - a1) + a1 */
        uint32_t a3 = reg[1] | reg[2] << 6 | (uint32_t)(tmp + 3) << 12;
        if (alpha)
            alu(0, 0, a3, ALPHA3(R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_SRC2_A, R300_ALU_ALPHA_SRC0_A), 0, 0);
        else {
            /* (a2's selector moved to port 1, a1's to port 0, the difference on port 2) */
            uint32_t s2 = sel[2] == R300_ALU_RGB_SRC2_AAA ? R300_ALU_RGB_SRC1_AAA : R300_ALU_RGB_SRC1_RGB;
            uint32_t s1 = sel[1] == R300_ALU_RGB_SRC1_AAA ? R300_ALU_RGB_SRC0_AAA : R300_ALU_RGB_SRC0_RGB;
            alu(a3, RGB3(s2, R300_ALU_RGB_SRC2_RGB, s1), a3, 0, 0, 0);
        }
        return;
    }
    if (fn == R300_CMB_ADD_SIGNED) {        /* (a0 + a1) - 0.5 */
        if (alpha)
            alu(0, 0, (uint32_t)(tmp + 3), ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_5) |
                                                R300_ALU_ALPHA_MOD_C(R300_ALU_ALPHA_MOD_NEG), 0, 0);
        else
            alu((uint32_t)(tmp + 3), RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_0_5) |
                                         R300_ALU_RGB_MOD_C(R300_ALU_RGB_MOD_NEG), 0, 0, 0, 0);
        return;
    }
    switch (fn) {
    case R300_CMB_REPLACE:
        ins = alpha ? ALPHA3(sel[0], R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0) : RGB3(sel[0], R300_ALU_RGB_1_0, R300_ALU_RGB_0_0);
        break;
    case R300_CMB_ADD:
        ins = alpha ? ALPHA3(sel[0], R300_ALU_ALPHA_1_0, sel[1]) : RGB3(sel[0], R300_ALU_RGB_1_0, sel[1]);
        break;
    case R300_CMB_SUBTRACT:
        ins = alpha ? ALPHA3(sel[0], R300_ALU_ALPHA_1_0, sel[1]) | R300_ALU_ALPHA_MOD_C(R300_ALU_ALPHA_MOD_NEG)
                    : RGB3(sel[0], R300_ALU_RGB_1_0, sel[1]) | R300_ALU_RGB_MOD_C(R300_ALU_RGB_MOD_NEG);
        break;
    default:                                /* MODULATE */
        ins = alpha ? ALPHA3(sel[0], sel[1], R300_ALU_ALPHA_0_0) : RGB3(sel[0], sel[1], R300_ALU_RGB_0_0);
        break;
    }
    if (alpha)
        alu(0, 0, addr, ins, 0, 0);
    else
        alu(addr, ins, addr, 0, 0, 0);
}

/* Fog after the colour in temp src (n units: the fog set in temp n + 1), to the output. */
static void fog_tail(int n, int src)
{
    /* Fog: temp kf's RGB the colour less the fog colour (constant 7), unclamped, its alpha the factor from the fog
     * set's first component d (temp f, read by the alpha half through RGB port 2): given, or LINEAR's d a + b
     * clamped, or EXP's 2^(d a), EXP2's 2^(d d a) (EX2 on the alpha half; a and b the alphas of constants 6 and 5
     * through alpha ports 0 and 1); then out = factor * that + the fog colour, the colour's alpha kept. Plain
     * operands only. */
    const int f = n + 1, kf = n + 2;
    const uint32_t ra0 = R300_ALU_RGB_ADDR0((uint32_t)src) | R300_ALU_RGB_ADDR1(R300_ALU_RGB_CONST(7)) | R300_ALU_RGB_ADDR2(f);
    const uint32_t rdiff = RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_SRC1_RGB) |
                           R300_ALU_RGB_MOD_C(R300_ALU_RGB_MOD_NEG);
    const uint32_t rkeep_a = R300_ALU_RGB_ADDR0(kf), rkeep = RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0);
    const uint32_t af = R300_ALU_ALPHA_ADDR0(R300_ALU_ALPHA_CONST(6)) | R300_ALU_ALPHA_ADDR1(R300_ALU_ALPHA_CONST(5));
    if (fog_mode == 1) {                    /* LINEAR: d a + b, clamped */
        alu_cl = 2;
        alu(ra0, rdiff, af, ALPHA3(R300_ALU_ALPHA_SRC2_R, R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_SRC1_A), kf, 0);
    } else if (fog_mode == 2 || fog_mode == 3) {
        alu_cl = 0;                         /* d a (EXP) or d d (EXP2) */
        alu(ra0, rdiff, af, fog_mode == 2 ? ALPHA3(R300_ALU_ALPHA_SRC2_R, R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_0_0)
                                          : ALPHA3(R300_ALU_ALPHA_SRC2_R, R300_ALU_ALPHA_SRC2_R, R300_ALU_ALPHA_0_0), kf, 0);
        if (fog_mode == 3) {                /* ... times a */
            alu_cl = 0;
            alu(rkeep_a, rkeep, R300_ALU_ALPHA_ADDR0(kf) | R300_ALU_ALPHA_ADDR1(R300_ALU_ALPHA_CONST(6)),
                ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_0_0), kf, 0);
        }
        alu_cl = 2, alu_aop = R300_ALU_ALPHA_OP_EX2;    /* 2^that, clamped */
        alu(rkeep_a, rkeep, R300_ALU_ALPHA_ADDR0(kf),
            ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), kf, 0);
    } else {                                /* the factor given, clamped */
        alu_cl = 2;
        alu(ra0, rdiff, af, ALPHA3(R300_ALU_ALPHA_SRC2_R, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), kf, 0);
    }
    alu(R300_ALU_RGB_ADDR0(kf) | R300_ALU_RGB_ADDR2(R300_ALU_RGB_CONST(7)),
        RGB3(R300_ALU_RGB_SRC0_AAA, R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_SRC2_RGB),
        R300_ALU_ALPHA_ADDR0(kf) | R300_ALU_ALPHA_ADDR1((uint32_t)src),
        ALPHA3(R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), 0, 1);
}

/* The program's control words: n texture instructions, the ALU's nalu, temps up to pixsize. */
static void fprog_finish(int n, int pixsize)
{
    if (w_fmt) {                                /* (an ARB program's depth output no more: the scan's again) */
        out(R300_US_W_FMT, 0);
        out(R300_FG_DEPTH_SRC, 0);
        w_fmt = 0;
    }
    if (R500) {
        /* (the block's last texture load waits for and acquires the texture semaphore, the first ALU instruction and
         * the last wait for it: X.org's single-texture program, Mesa's last instruction; the last ends the program) */
        if (r5tex) {
            r5w[6 * (r5tex - 1)] |= R500_INST_TEX_SEM_WAIT;
            r5w[6 * (r5tex - 1) + 1] |= R500_TEX_SEM_ACQUIRE;
            if (r5n > r5tex)
                r5w[6 * r5tex] |= R500_INST_TEX_SEM_WAIT;
        }
        if (r5n) {
            r5w[6 * (r5n - 1)] |= R500_INST_TEX_SEM_WAIT | R500_INST_LAST;
            us_program(r5w, r5n, pixsize);
        }
        return;
    }
    out(R300_US_CONFIG, (0u << R300_NLEVEL_SHIFT) | (n ? R300_FIRST_TEX : 0u));
    out(R300_US_PIXSIZE, (uint32_t)pixsize);
    code_offset(R300_ALU_CODE_OFFSET(0) | R300_ALU_CODE_SIZE(nalu - 1) | R300_TEX_CODE_OFFSET(0) |
                R300_TEX_CODE_SIZE(n ? n - 1 : 0));
    out(R300_US_CODE_ADDR_0, R300_ALU_START(0) | R300_ALU_SIZE(0) | R300_TEX_START(0) | R300_TEX_SIZE(0));
    out(R300_US_CODE_ADDR_1, R300_ALU_START(0) | R300_ALU_SIZE(0) | R300_TEX_START(0) | R300_TEX_SIZE(0));
    out(R300_US_CODE_ADDR_2, R300_ALU_START(0) | R300_ALU_SIZE(0) | R300_TEX_START(0) | R300_TEX_SIZE(0));
    out(R300_US_CODE_ADDR_3, R300_ALU_START(0) | R300_ALU_SIZE(nalu - 1) | R300_TEX_START(0) |
                             R300_TEX_SIZE(n ? n - 1 : 0) | R300_RGBA_OUT);
}

/* ---- D8: an ARB fragment program, compiled by r300fp.c (the R300 and R400 families; not the R500's unit) --------- */

void r300_fprog_load(const r300_fp *f)
{
    int i;
    fp_forget();
    TR('P', (uint32_t)f->nalu, (uint32_t)f->ntex, f->config);
    if (R500) {
        /* (the R500: r300fp.c's words translated as the fixed function's are (r500_from_r300), each node's texture
         * loads then its ALU instructions, a node's last load waiting for and acquiring the texture semaphore and
         * the ALU instruction after it waiting, the last instruction waiting and ending the program; the R300's
         * limits stand) */
        int n = 0, k, i;
        for (k = 4 - f->nodes; k < 4; k++) {
            const uint32_t ca = f->code_addr[k];
            const int a0 = (int)(ca & 63u), an = (int)(ca >> 6 & 63u) + 1;
            const int t0 = (int)(ca >> 12 & 31u), tn = (int)(ca >> 17 & 31u) + 1;
            const int has_tex = k > 4 - f->nodes || (f->config >> 3 & 1u);
            if (has_tex)
                for (i = 0; i < tn && n < R5_MAX; i++) {
                    const uint32_t tw = f->tex[t0 + i];
                    r500_tex_op_words((int)(tw >> 11 & 15u), (int)(tw & 31u), (int)(tw >> 6 & 31u),
                                      (int)(tw >> 15 & 7u), i == tn - 1, 0, r5w + 6 * n++);
                }
            for (i = 0; i < an && n < R5_MAX; i++) {
                const uint32_t *a = f->alu[a0 + i];
                r500_from_r300(a[0], a[1], a[2], a[3], r5w + 6 * n);
                if (i == 0 && has_tex)
                    r5w[6 * n] |= R500_INST_TEX_SEM_WAIT;
                n++;
            }
        }
        r5w[6 * (n - 1)] |= R500_INST_TEX_SEM_WAIT | R500_INST_LAST;
        us_program(r5w, n, f->pixsize);
        if (f->writes_depth != w_fmt) {
            out(R300_US_W_FMT, f->writes_depth ? 1u : 0u);
            out(R300_FG_DEPTH_SRC, f->writes_depth ? 1u : 0u);
            w_fmt = f->writes_depth;
        }
        return;
    }
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    for (i = 0; i < f->ntex; i++)
        out(R300_US_TEX_INST(i), f->tex[i]);
    for (i = 0; i < f->nalu; i++) {
        out(R300_US_ALU_RGB_ADDR(i), f->alu[i][0]);
        out(R300_US_ALU_RGB_INST(i), f->alu[i][1]);
        out(R300_US_ALU_ALPHA_ADDR(i), f->alu[i][2]);
        out(R300_US_ALU_ALPHA_INST(i), f->alu[i][3]);
    }
    out(R300_US_CONFIG, f->config);
    out(R300_US_PIXSIZE, (uint32_t)f->pixsize);
    code_offset(f->code_offset);
    for (i = 0; i < 4; i++)
        out(R300_US_CODE_ADDR_0 + 4u * (uint32_t)i, f->code_addr[i]);
    if (f->writes_depth != w_fmt) {             /* (Mesa's r300_fs.c: W24 from the unit, the depth the shader's) */
        out(R300_US_W_FMT, f->writes_depth ? 1u : 0u);
        out(R300_FG_DEPTH_SRC, f->writes_depth ? 1u : 0u);
        w_fmt = f->writes_depth;
    }
}

/* The texture units the program reads (bit u: unit u; r300_unit_* set each) */
void r300_tx_enable(uint32_t mask)
{
    fp_forget();
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_TX_INVALTAGS, 0);
    out(R300_TX_ENABLE, mask);
}

/* Its constants (slot k at PFS_PARAM k, 24-bit floats); n slots */
void r300_fprog_consts(const float (*k)[4], int n)
{
    int i, c;
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    if (R500) {                                 /* (the R500's: IEEE floats through the vector port, in turn) */
        pout(R500_GA_US_VECTOR_INDEX, R500_GA_US_VECTOR_INDEX_TYPE_CONST | 0u);
        for (i = 0; i < n; i++)
            for (c = 0; c < 4; c++)
                poutf(R500_GA_US_VECTOR_DATA, k[i][c]);
        return;
    }
    for (i = 0; i < n; i++)
        for (c = 0; c < 4; c++)
            out(R300_PFS_PARAM_0_X + 16u * (uint32_t)i + 4u * (uint32_t)c, float24(k[i][c]));
}

/* (D10) A depth texture's compare for a unit (Mesa's radeon_program_tex.c, but EQUAL and NOTEQUAL exact, by two
 * compares): its texel looked up into temp d, r (temp c's z, over its w when projective) held to 0..1 into temp r's
 * alpha, the difference r - d (d - r for LEQUAL and GREATER) into temp t's alpha, then CMP (C >= 0 ? A : B) into
 * temp c: 1 where the function passes, else 0, by the mode (s->dmode: luminance (v, v, v, 1), intensity, alpha
 * (1, 1, 1, v)). Each instruction's RGB and alpha ports read the same temps: an alpha operand's r or b comes through
 * the RGB port of its number, an RGB operand's alpha through the alpha port. */
#define PORTS_RGB(a, b, c) (R300_ALU_RGB_ADDR0(a) | R300_ALU_RGB_ADDR1(b) | R300_ALU_RGB_ADDR2(c))
#define PORTS_A(a, b, c) (R300_ALU_ALPHA_ADDR0(a) | R300_ALU_ALPHA_ADDR1(b) | R300_ALU_ALPHA_ADDR2(c))
static void cmp_unit(const r300_stage *s, int c, int d, int r, int t)
{
    const int f = s->cmp - 1;
    const uint32_t Z3 = RGB3(R300_ALU_RGB_0_0, R300_ALU_RGB_0_0, R300_ALU_RGB_0_0);
    uint32_t rs, as;
    if (s->proj) {                                      /* r.a = 1 / q */
        alu_aop = R300_ALU_ALPHA_OP_RCP, alu_wm = 2, alu_cl = 0;
        alu(PORTS_RGB(c, c, c), Z3, PORTS_A(c, c, c), ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_0_0, R300_ALU_ALPHA_0_0),
            r, 0);
    }
    alu_wm = 2, alu_cl = 2;                             /* r.a = sat(r (* 1 / q)) */
    alu(PORTS_RGB(c, r, c), Z3, PORTS_A(c, r, c),
        ALPHA3(R300_ALU_ALPHA_SRC0_B, s->proj ? R300_ALU_ALPHA_SRC1_A : R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), r, 0);
    if (f != 0 && f != 7) {                             /* t.a = r - d, or d - r (LEQUAL 3, GREATER 4) */
        const int dr = f == 3 || f == 4;
        alu_wm = 2, alu_cl = 0;
        alu(PORTS_RGB(r, d, r), Z3, PORTS_A(r, d, r),
            (dr ? ALPHA3(R300_ALU_ALPHA_SRC1_R, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_SRC0_A)
                : ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_SRC1_R)) |
                R300_ALU_ALPHA_MOD_C(R300_ALU_ALPHA_MOD_NEG), t, 0);
    }
    if (f == 2 || f == 5) {                             /* EQUAL, NOTEQUAL: r >= d (r < d) into t's RGB, then d - r */
        alu_rop = R300_ALU_RGB_OP_CMP, alu_wm = 1, alu_cl = 0;
        alu(PORTS_RGB(t, t, t), RGB3(f == 2 ? R300_ALU_RGB_1_0 : R300_ALU_RGB_0_0, f == 2 ? R300_ALU_RGB_0_0
                                     : R300_ALU_RGB_1_0, R300_ALU_RGB_SRC0_AAA),
            PORTS_A(t, t, t), ALPHA3(R300_ALU_ALPHA_0_0, R300_ALU_ALPHA_0_0, R300_ALU_ALPHA_0_0), t, 0);
        alu_wm = 2, alu_cl = 0;
        alu(PORTS_RGB(r, d, r), Z3, PORTS_A(r, d, r),
            ALPHA3(R300_ALU_ALPHA_SRC1_R, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_SRC0_A) |
                R300_ALU_ALPHA_MOD_C(R300_ALU_ALPHA_MOD_NEG), t, 0);
    }
    {                                                   /* the result into c */
        uint32_t ra, rb, aa_, ab;
        const int cmp = f != 0 && f != 7;
        if (f == 2 || f == 5)
            ra = R300_ALU_RGB_SRC0_RRR, rb = f == 2 ? R300_ALU_RGB_0_0 : R300_ALU_RGB_1_0,
            aa_ = R300_ALU_ALPHA_SRC0_R, ab = f == 2 ? R300_ALU_ALPHA_0_0 : R300_ALU_ALPHA_1_0;
        else if (f == 6 || f == 3)                      /* (GEQUAL r - d >= 0, LEQUAL d - r >= 0: pass) */
            ra = R300_ALU_RGB_1_0, rb = R300_ALU_RGB_0_0, aa_ = R300_ALU_ALPHA_1_0, ab = R300_ALU_ALPHA_0_0;
        else if (f == 1 || f == 4)                      /* (LESS r - d < 0, GREATER d - r < 0: pass) */
            ra = R300_ALU_RGB_0_0, rb = R300_ALU_RGB_1_0, aa_ = R300_ALU_ALPHA_0_0, ab = R300_ALU_ALPHA_1_0;
        else                                            /* (NEVER 0, ALWAYS 1: the constant, by MAD) */
            ra = rb = f == 7 ? R300_ALU_RGB_1_0 : R300_ALU_RGB_0_0,
            aa_ = ab = f == 7 ? R300_ALU_ALPHA_1_0 : R300_ALU_ALPHA_0_0;
        if (s->dmode == 2)                              /* (alpha: the colour white) */
            rs = RGB3(R300_ALU_RGB_1_0, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0);
        else if (cmp)
            alu_rop = R300_ALU_RGB_OP_CMP, rs = RGB3(ra, rb, R300_ALU_RGB_SRC0_AAA);
        else
            rs = RGB3(ra, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0);
        if (s->dmode == 0)                              /* (luminance: alpha 1) */
            as = ALPHA3(R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0);
        else if (cmp)
            alu_aop = R300_ALU_ALPHA_OP_CMP, as = ALPHA3(aa_, ab, R300_ALU_ALPHA_SRC0_A);
        else
            as = ALPHA3(aa_, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0);
        alu_cl = 3;
        alu(PORTS_RGB(t, t, t), rs, PORTS_A(t, t, t), as, c, 0);
    }
}

/* (fp_sent) Whether two stages make the same program: the fields r300_fprog reads (a combine's only for one) */
static int stage_same(const r300_stage *a, const r300_stage *b)
{
    int h, j;
    if (a->env != b->env || a->family != b->family || a->proj != b->proj || a->cmp != b->cmp || a->dmode != b->dmode)
        return 0;
    if (a->env == R300_ENV_COMBINE)
        for (h = 0; h < 2; h++) {
            if (a->fn[h] != b->fn[h] || a->scale[h] != b->scale[h])
                return 0;
            for (j = 0; j < 3; j++)
                if (a->arg[h][j].src != b->arg[h][j].src || a->arg[h][j].op != b->arg[h][j].op)
                    return 0;
        }
    return 1;
}

void r300_fprog(int n, const r300_stage *st)
{
    int u, any_cmp = 0;
    const int k = n + 1 + lay_fog;                          /* (the spare temp for a difference) */
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    TR('P', n, lay_fog, st && n ? st[0].env | st[n - 1].env << 4 : 0);
    if (fp_sent && n == fp_n && lay_fog == fp_fog && fog_mode == fp_fogm &&
        (n < 1 || stage_same(&st[0], &fp_st[0])) && (n < 2 || stage_same(&st[1], &fp_st[1])))
        return;                                 /* (the chip has it: the wait alone, as before) */
    fp_sent = 0;
    if (n >= 0 && n <= 2) {                     /* (kept for the next: sent below) */
        for (u = 0; u < n; u++)
            fp_st[u] = st[u];
        fp_n = n, fp_fog = lay_fog, fp_fogm = fog_mode, fp_sent = 1;
    }
    out(R300_TX_ENABLE, (1u << n) - 1u);
    prog_begin();
    for (u = 0; u < n; u++) {                               /* (D10: a compare's texel into its own temp: k + 6 + u) */
        const int c = st[u].cmp != 0;
        tex_inst_p(u, u + 1, c ? k + 6 + u : u + 1, st[u].proj);
        any_cmp |= c;
    }
    nalu = 0;
    for (u = 0; u < n; u++)
        if (st[u].cmp)
            cmp_unit(&st[u], u + 1, k + 6 + u, k + 8, k + 9);
    if (!n && !lay_fog)
        alu(R300_ALU_RGB_ADDR0(0), RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0),
            R300_ALU_ALPHA_ADDR0(0), ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), 0, 1);
    {
        /* (GL_COMBINE_ARB's temps: four from tmp, and the rasteriser's colour copied to prim when a stage after the
         * first reads PRIMARY_COLOR: temp 0 is the previous stage's result by then) */
        const int tmp = k + 1, prim = k + 5;
        int need_prim = 0, i, j;
        for (u = 1; u < n; u++)
            if (st[u].env == R300_ENV_COMBINE)
                for (i = 0; i < 2; i++)
                    for (j = 0; j < 3; j++)
                        need_prim |= st[u].arg[i][j].src == R300_CSRC_PRIMARY;
        if (need_prim)
            alu(R300_ALU_RGB_ADDR0(0), RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0),
                R300_ALU_ALPHA_ADDR0(0), ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), prim, 0);
        combine_tmp = tmp, combine_prim = need_prim ? prim : 0;
    }
    for (u = 0; u < n; u++) {
        int r, a;
        uint32_t rs, as;
        const int last = u == n - 1 && !lay_fog;
        if (st[u].env == R300_ENV_COMBINE) {
            combine_half(0, &st[u], u, combine_prim, combine_tmp);
            combine_half(1, &st[u], u, combine_prim, combine_tmp);
            if (last)                       /* (the result out: its own instruction) */
                alu(R300_ALU_RGB_ADDR0(0), RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0),
                    R300_ALU_ALPHA_ADDR0(0), ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), 0, 1);
            continue;
        }
        const uint32_t ra = R300_ALU_RGB_ADDR0(0) | R300_ALU_RGB_ADDR1(u + 1) | R300_ALU_RGB_ADDR2(k);
        const uint32_t aa = R300_ALU_ALPHA_ADDR0(0) | R300_ALU_ALPHA_ADDR1(u + 1) | R300_ALU_ALPHA_ADDR2(k);
        stage_ops(st[u].env, st[u].family, &r, &a);
        if (r == R_DECAL || r == R_BLEND || a == A_BLEND) {
            /* temp k: rgb (texel or Cc) - Cf, alpha Ac - Af: source 1 the texel (DECAL) or the constant */
            const int c = r == R_BLEND || a == A_BLEND;
            alu_cl = 0;
            alu(R300_ALU_RGB_ADDR0(0) | R300_ALU_RGB_ADDR1(r == R_DECAL ? (uint32_t)(u + 1) : R300_ALU_RGB_CONST(u)) |
                    R300_ALU_RGB_ADDR2(0),
                RGB3(R300_ALU_RGB_SRC1_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_SRC0_RGB) | R300_ALU_RGB_MOD_C(R300_ALU_RGB_MOD_NEG),
                R300_ALU_ALPHA_ADDR0(0) | R300_ALU_ALPHA_ADDR1(c ? R300_ALU_ALPHA_CONST(u) : (uint32_t)(u + 1)) |
                    R300_ALU_ALPHA_ADDR2(0),
                ALPHA3(R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_SRC0_A) |
                    R300_ALU_ALPHA_MOD_C(R300_ALU_ALPHA_MOD_NEG), k, 0);
        }
        switch (r) {                        /* (source 0 Cf, 1 the texel, 2 the difference) */
        case R_TEX: rs = RGB3(R300_ALU_RGB_SRC1_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0); break;
        case R_MOD: rs = RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_SRC1_RGB, R300_ALU_RGB_0_0); break;
        case R_ADD: rs = RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_SRC1_RGB); break;
        case R_DECAL: rs = RGB3(R300_ALU_RGB_SRC1_AAA, R300_ALU_RGB_SRC2_RGB, R300_ALU_RGB_SRC0_RGB); break;
        case R_BLEND: rs = RGB3(R300_ALU_RGB_SRC1_RGB, R300_ALU_RGB_SRC2_RGB, R300_ALU_RGB_SRC0_RGB); break;
        default: rs = RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0); break;
        }
        switch (a) {
        case A_TEX: as = ALPHA3(R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0); break;
        case A_MOD: as = ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_0_0); break;
        case A_ADD: as = ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_SRC1_A); break;
        case A_BLEND: as = ALPHA3(R300_ALU_ALPHA_SRC1_A, R300_ALU_ALPHA_SRC2_A, R300_ALU_ALPHA_SRC0_A); break;
        default: as = ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0); break;
        }
        alu(ra, rs, aa, as, 0, last);
    }
    if (lay_fog)
        fog_tail(n, 0);
    fprog_finish(n, any_cmp ? n + 10 + lay_fog : n + 6 + lay_fog);  /* (the highest temp: GL_COMBINE_ARB's prim, or
                                                                      * D10's compare's last) */
}

/* ---- RX6: Glide's combines ------------------------------------------------------------------------------------
 * A half (the colour's or the alpha's) as up to four MADs on temps, unclamped until the last: 1 - f into tf when the
 * factor is complemented, other - local into td for the forms that subtract, the form (r300_ghalf's func, Glide's
 * numbering) into tr, its complement when inverted. Each instruction writes its half only; its operands on ports 0
 * to 2 in turn, the RGB and alpha ports alike (an RGB operand's alpha comes through the alpha port of its number). */
typedef struct { uint32_t reg; int kind, alpha, neg; } gop;       /* kind: 0 a register, 1 zero, 2 one */

static gop gop_of(const r300_gsrc *s, int half)
{
    gop o;
    o.reg = 0, o.kind = 0, o.alpha = half || s->alpha, o.neg = 0;
    switch (s->src) {
    case R300_GS_ZERO: o.kind = 1; break;
    case R300_GS_ONE: o.kind = 2; break;
    case R300_GS_CONST: o.reg = R300_ALU_RGB_CONST(0); break;
    case R300_GS_TEX: o.reg = 1; break;
    default: o.reg = 0; break;                              /* (ITER: the rasteriser's colour) */
    }
    return o;
}

static gop gop_tmp(int t, int half) { gop o; o.reg = (uint32_t)t, o.kind = 0, o.alpha = half, o.neg = 0; return o; }

static void gmad(int half, gop A, gop B, gop C, int d, int clamp)
{
    const gop *op[3];
    uint32_t addr = 0, sel[3];
    int i, port = 0;
    op[0] = &A, op[1] = &B, op[2] = &C;
    for (i = 0; i < 3; i++) {
        const gop *o = op[i];
        if (o->kind == 1)
            sel[i] = half ? R300_ALU_ALPHA_0_0 : R300_ALU_RGB_0_0;
        else if (o->kind == 2)
            sel[i] = half ? R300_ALU_ALPHA_1_0 : R300_ALU_RGB_1_0;
        else {
            addr |= o->reg << (6 * port);
            sel[i] = half ? R300_ALU_ALPHA_SRC0_A + (uint32_t)port
                   : o->alpha ? R300_ALU_RGB_SRC0_AAA + (uint32_t)port : R300_ALU_RGB_SRC0_RGB + 4u * (uint32_t)port;
            port++;
        }
    }
    alu_cl = clamp ? (half ? 2 : 1) : 0, alu_wm = half ? 2 : 1;
    if (half)
        alu(0, 0, addr, ALPHA3(sel[0], sel[1], sel[2]) | (A.neg ? R300_ALU_ALPHA_MOD_A(R300_ALU_ALPHA_MOD_NEG) : 0u) |
                            (B.neg ? R300_ALU_ALPHA_MOD_B(R300_ALU_ALPHA_MOD_NEG) : 0u) |
                            (C.neg ? R300_ALU_ALPHA_MOD_C(R300_ALU_ALPHA_MOD_NEG) : 0u), d, 0);
    else
        alu(addr, RGB3(sel[0], sel[1], sel[2]) | (A.neg ? R300_ALU_RGB_MOD_A(R300_ALU_RGB_MOD_NEG) : 0u) |
                      (B.neg ? R300_ALU_RGB_MOD_B(R300_ALU_RGB_MOD_NEG) : 0u) |
                      (C.neg ? R300_ALU_RGB_MOD_C(R300_ALU_RGB_MOD_NEG) : 0u), addr, 0, d, 0);
}

static gop neg(gop o) { o.neg ^= 1; return o; }

static void glide_half(int half, const r300_ghalf *g, int base, int tr)
{
    const int tf = base, td = base + 1;
    gop zero, one, L = gop_of(&g->local, half), O = gop_of(&g->other, half), AL = gop_of(&g->alocal, half), F;
    zero.reg = 0, zero.kind = 1, zero.alpha = half, zero.neg = 0;
    one = zero, one.kind = 2;
    AL.alpha = 1;
    F = gop_of(&g->factor, half);
    if (g->factor_inv) {
        if (F.kind == 1)
            F = one;
        else if (F.kind == 2)
            F = zero;
        else {
            gmad(half, neg(F), one, one, tf, 0);            /* tf = 1 - f */
            F = gop_tmp(tf, half);
        }
    }
    switch (g->func) {
    case R300_GF_ZERO: gmad(half, zero, zero, zero, tr, 1); break;
    case R300_GF_LOCAL: gmad(half, L, one, zero, tr, 1); break;
    case R300_GF_LOCAL_ALPHA: gmad(half, AL, one, zero, tr, 1); break;
    case R300_GF_SCALE_OTHER: gmad(half, F, O, zero, tr, 1); break;
    case R300_GF_SCALE_OTHER_ADD_LOCAL: gmad(half, F, O, L, tr, 1); break;
    case R300_GF_SCALE_OTHER_ADD_LOCAL_ALPHA: gmad(half, F, O, AL, tr, 1); break;
    case R300_GF_SCALE_OTHER_MINUS_LOCAL:
    case R300_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL:
    case R300_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA:
        gmad(half, O, one, neg(L), td, 0);                  /* td = other - local */
        gmad(half, F, gop_tmp(td, half),
             g->func == R300_GF_SCALE_OTHER_MINUS_LOCAL ? zero : g->func == R300_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL ? L : AL,
             tr, 1);
        break;
    case R300_GF_SCALE_MINUS_LOCAL_ADD_LOCAL: gmad(half, F, neg(L), L, tr, 1); break;
    case R300_GF_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA: gmad(half, F, neg(L), AL, tr, 1); break;
    default: gmad(half, F, O, zero, tr, 1); break;
    }
    if (g->invert)
        gmad(half, neg(gop_tmp(tr, half)), one, one, tr, 1);   /* 1 - it */
}

void r300_fprog_glide(int textured, const r300_ghalf *c, const r300_ghalf *a, int alpha_times_texel)
{
    const int n = textured ? 1 : 0, base = n + 3 + lay_fog, tr = base + 2;
    TR('G', textured, c->func | a->func << 8, lay_fog);
    fp_forget();
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
    out(R300_TX_ENABLE, (1u << n) - 1u);
    prog_begin();
    if (n)
        tex_inst(0, 1, 1);
    nalu = 0;
    glide_half(0, c, base, tr);
    glide_half(1, a, base, tr);
    if (alpha_times_texel && n) {                           /* (keyed texels' alpha 0 into the alpha: for the test) */
        gop t = gop_tmp(1, 1), zero;
        zero = t, zero.kind = 1;
        gmad(1, gop_tmp(tr, 1), t, zero, tr, 1);
    }
    if (lay_fog)
        fog_tail(n, tr);
    else
        alu(R300_ALU_RGB_ADDR0((uint32_t)tr), RGB3(R300_ALU_RGB_SRC0_RGB, R300_ALU_RGB_1_0, R300_ALU_RGB_0_0),
            R300_ALU_ALPHA_ADDR0((uint32_t)tr), ALPHA3(R300_ALU_ALPHA_SRC0_A, R300_ALU_ALPHA_1_0, R300_ALU_ALPHA_0_0), 0, 1);
    fprog_finish(n, tr);
}

/* n vertices (a multiple of 3) of r300_layout's floats as a triangle list, then flushed (r300_tri0_draw's way) */
int r300_immd = 1;

void r300_draw(const float *v, int n)
{
    int i;
    TR('D', n, lay_floats, radeon_cp_running() && r300_immd);
    if (radeon_cp_running() && r300_immd) {
        /* RX4: the vertices in 3D_DRAW_IMMD_2 packets (Mesa 7.0.3's r300_emit.h: 0xC0003500, its count the payload's
         * dwords - 1; the payload the draw's VF_CNTL word, the vertices embedded, then their floats), whole
         * triangles, about 4000 dwords a packet; the index range and the vertex size before each */
        const int per = (4000 / (3 * lay_floats)) * 3;
        for (i = 0; i < n; i += per) {
            const int k = n - i < per ? n - i : per, dw = k * lay_floats;
            uint32_t *p;
            out(R300_VAP_VF_MAX_VTX_INDX, (uint32_t)(k - 1));
            out(R300_VAP_VF_MIN_VTX_INDX, 0);
            out(R300_VAP_VTX_SIZE, (uint32_t)lay_floats);   /* (the floats sent: never otherwise, RX2's hang) */
            p = radeon_cp_reserve(dw + 2);
            if (!p)
                return;
            p[0] = 0xC0003500u | ((uint32_t)dw << 16);
            p[1] = RADEON_VF_PRIM_TYPE_TRIANGLE_LIST | RADEON_VF_PRIM_WALK_DATA |
                   ((uint32_t)k << RADEON_VF_NUM_VERTICES_SHIFT);
            memcpy(p + 2, v + (size_t)i * (size_t)lay_floats, (size_t)dw * 4u);
            radeon_cp_advance(dw + 2);
        }
    } else {
        out(R300_VAP_VF_MAX_VTX_INDX, (uint32_t)(n - 1));
        out(R300_VAP_VF_MIN_VTX_INDX, 0);
        out(R300_VAP_VTX_SIZE, (uint32_t)lay_floats);   /* (the floats sent below: never otherwise, RX2's hang) */
        out(RADEON_SE_VF_CNTL, RADEON_VF_PRIM_TYPE_TRIANGLE_LIST | RADEON_VF_PRIM_WALK_DATA |
                               ((uint32_t)n << RADEON_VF_NUM_VERTICES_SHIFT));
        for (i = 0; i < n * lay_floats; i++)
            outf(RADEON_SE_PORT_DATA0, v[i]);
    }
    out(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
    out(R300_RB3D_ZCACHE_CTLSTAT, R300_ZC_FLUSH | R300_ZC_FREE);
    out(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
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
