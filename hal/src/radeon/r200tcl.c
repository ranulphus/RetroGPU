/* r200tcl.c - the R200 family's transform engine (the RV280: the Radeon 9200) behind tcl.c's API (the R200 T&L plan's
 * RT1, docs/radeon.md). The facts are ~/bench-archive/radeon-src/notes/r200-tcl.md's, from Mesa 7.11's r200 driver
 * and the Linux DRM, MIT; "sheet §n" below.
 *
 * As r200tri.c does for the 3D state, this takes the R100's engine words that DOS-GL's engine path builds
 * (radeon_tcl: OUTPUT_VTX_FMT/SEL, LIGHT_MODEL_CTL, TEXTURE_PROC_CTL, UCP_VERT_BLEND_CTL, PER_LIGHT_CTL; the vector
 * memory's R100 addresses; the 17-word material; a light's 24 vectors and 6 scalars; the CP_VC_FRMT vertex format)
 * and gives the R200 its own registers. tcl.c's entry points come here on RADEON_R200, so no R100 engine register is
 * written on an R200: tcl.c's 0x2254-0x227C block lands on the R200's input addresses and light model (sheet §8).
 *
 * - The engine is state on the R200: SE_VAP_CNTL.TCL_ENABLE (behind SE_TCL_STATE_FLUSH), SE_VTE_CNTL's viewport
 *   enables with W0_FMT, the input layout in SE_VTX_FMT_0/1. Window-space draws (r200tri.c) set those three their
 *   own way; both go through r200_vtx_regs, which keeps what was sent, so either side rewrites what the other changed.
 * - The vertices: DOS-GL's interleaved engine vertex (x, y, z, w, [normal], the ARGB dword, [s, t], [s, t]) given to
 *   the chip as one array per attribute, all with the vertex's stride, by 3D_LOAD_VBPNTR (Mesa's AOS form; sheet §5);
 *   unindexed draws by 3D_DRAW_VBUF_2, indexed ones as r200_tcl_index_mode says (DTCL2 settles which works).
 * - The 7500's waits (tcl.c's radeon_tcl_sync, 6) are kept as they are: the R200's own sources issue none, which
 *   proved nothing on the 7500 (sheet §6). */
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs3d_radeon.h"
#include "radeon/r200_reg.h"
#include "mga/sys.h"
#include <string.h>

#ifndef R200_SE_TCL_TEX_CYL_WRAP_CTL
#define R200_SE_TCL_TEX_CYL_WRAP_CTL    0x22b8
#endif
#define VEC_INDX   0x2200u                     /* (the index and data registers are the R100's: sheet §2) */
#define VEC_DATA   0x2204u
#define SCL_INDX   0x2208u
#define SCL_DATA   0x220cu
#define TCL_FLUSH  0x2284u
#define LOAD_VBPNTR   0x00002F00u
#define DRAW_VBUF_2   0x00003400u
#define DRAW_INDX_2   0x00003600u
#define INDX_BUFFER   0x00003300u
#define DRAW_INDX     0x00002A00u              /* (the R100's, inline indices; R200 behaviour to be seen: sheet §5) */
#define RNDR_GEN_INDX 0x00002300u
#define VF_WALK_IND   0x00000010u
#define VF_WALK_LIST  0x00000020u
#define VF_TCL_OUT    0x00000200u              /* (R200_VF_TCL_OUTPUT_VTX_ENABLE: engine primitives only) */
/* R200 vector memory (sheet §2-4): matrices at 0x80 + 4·index (MV 0, IMV 1, MVP 2, TEX0-5 3-8), lights from 0x28,
 * global ambient 0x5C, fog 0x5D, eye 0x5E, clip planes 0x60-0x65, the materials 0xB0-0xB7; scalars: lights from 0,
 * the guard band 0x80-0x83, the shininess 0x100 */
#define V_MATRIX(i)   (0x80u + 4u * (unsigned)(i))
#define V_LIGHT       0x28u
#define V_AMBIENT     0x5cu
#define V_FOG         0x5du
#define V_EYE         0x5eu
#define V_UCP         0x60u
#define V_MATERIAL    0xb0u
#define S_GUARD       0x80u
#define S_SHININESS   0x100u

int r200_tcl_index_mode;                /* (indexed draws: 0 3D_DRAW_INDX_2 + INDX_BUFFER from r200_tcl_index_mem;
                                         * 1 the R100's 3D_DRAW_INDX with inline indices; 2 3D_RNDR_GEN_INDX_PRIM.
                                         * DTCL2 tries each; 0 is Mesa's and the one the DRM passes) */
uint32_t r200_tcl_index_mem;            /* (mode 0: a video memory area (offset) for indices, r200_tcl_index_bytes of
                                         * it, used as a ring; the caller owns it) */
uint32_t r200_tcl_index_bytes;
volatile uint8_t *r200_tcl_index_sys;   /* (mode 0, D6: the ring in system memory instead (the command processor's
                                         * vertex area's end), the CPU's pointer and the chip's address of it; then
                                         * r200_tcl_index_bytes is its size and r200_tcl_index_mem unused) */
uint32_t r200_tcl_index_sys_chip;
static uint32_t index_at, index_fence[2];
static int index_half;

typedef struct {
    uint32_t out0, out1, compsel, msel[5], lm0, lm1, plc[4], tpc[5], ucp, inaddr[4];
} r200_tcl_words;
static r200_tcl_words sent;
static int known;
/* (the fog vector as DOS-GL's engine path gives it, the 7500's measured form: (0, e/(e-s), 1/(e-s), 0) linear,
 * (0, 0, density, 0) exp, (0, 0, -density², 0) exp2, the factor from the eye's z, which is negative. The R200's is
 * sent at emit for the fog mode then on, as Mesa's r200 writes it, from the eye distance: the third term negated in
 * linear and exp fog (sheet §4.1; t44 settles it) */
static float fog_v[4];
static int fog_given, fog_sent_mode = -1;

static uint32_t fbits(float f)
{
    union { float f; uint32_t u; } v;
    v.f = f;
    return v.u;
}

void r200_tcl_forget(void)
{
    known = 0;
    fog_sent_mode = -1;
    index_at = 0, index_half = 0, index_fence[0] = index_fence[1] = 0;
}

/* (the chip's reads of indices: in system memory at the vertex area's end, through the GART, or in video memory; with
 * the open's DMA lines, cp.c's radeon_cp_say_dma) */
void r200_tcl_say_index(void)
{
    if (r200_tcl_index_sys)
        RADEON_SAY("DGL-RADEON dma+ idx=lin 0x%08lx-0x%08lx gart 0x%08lx (in the vertex area)",
                   (unsigned long)sys_linear(r200_tcl_index_sys),
                   (unsigned long)(sys_linear(r200_tcl_index_sys) + r200_tcl_index_bytes - 1u),
                   (unsigned long)r200_tcl_index_sys_chip);
    else if (r200_tcl_index_mem)
        RADEON_SAY("DGL-RADEON dma+ idx=vram+0x%08lx-0x%08lx", (unsigned long)r200_tcl_index_mem,
                   (unsigned long)(r200_tcl_index_mem + r200_tcl_index_bytes - 1u));
}

/* An R100 vector address as the R200's (the regions DOS-GL's engine path uses: matrix slots 0-5 (MODEL_PROJ, MODEL,
 * MODEL_IT, TEXMAT_0-2), lights 64-111, clip planes 116-121, ambient 122, fog 123, eye 124) */
static unsigned vec_addr(unsigned a)
{
    static const unsigned slot_matrix[6] = { 2, 0, 1, 3, 4, 5 };
    if (a < 24u)
        return V_MATRIX(slot_matrix[a / 4u]) + a % 4u;
    if (a >= RADEON_TCL_VEC_UCP && a < RADEON_TCL_VEC_UCP + 6u)
        return V_UCP + (a - RADEON_TCL_VEC_UCP);
    if (a == RADEON_TCL_VEC_GLOBAL_AMBIENT)
        return V_AMBIENT;
    if (a == RADEON_TCL_VEC_FOG_PARAM)
        return V_FOG;
    if (a == RADEON_TCL_VEC_EYE)
        return V_EYE;
    if (a >= 64u && a < 112u)
        return V_LIGHT + (a - 64u);            /* (the same six vectors a light at a stride of 8: sheet §3) */
    return a;
}

/* n words to one register in turn (a type-0 packet with ONE_REG_WR) */
static void table(uint32_t reg, const uint32_t *v, int n)
{
    while (n > 0) {
        const int k = n > 256 ? 256 : n;
        uint32_t *d = radeon_cp_reserve(k + 1);
        int i;
        if (!d)
            return;
        d[0] = RADEON_CP_PACKET0(reg, k - 1) | RADEON_CP_ONE_REG_WR;
        for (i = 0; i < k; i++)
            d[1 + i] = v[i];
        radeon_cp_advance(k + 1);
        v += k, n -= k;
    }
}

/* Vectors at the R200's own address (SE_TCL_STATE_FLUSH before each load: the DRM's rule, sheet §1.2) */
static void vectors(unsigned start, unsigned stride, const float *v, int n)
{
    uint32_t w[64];
    int i;
    radeon_tcl_adjacent = 0;
    radeon_cp_reg(TCL_FLUSH, 0);
    radeon_cp_reg(VEC_INDX, start | stride << 16);
    while (n > 0) {
        const int k = n > 64 ? 64 : n;
        for (i = 0; i < k; i++)
            w[i] = fbits(v[i]);
        table(VEC_DATA, w, k);
        v += k, n -= k;
    }
}

static void scalars(unsigned start, unsigned stride, const float *v, int n)
{
    uint32_t w[64];
    int i;
    radeon_cp_reg(SCL_INDX, start | stride << 16);
    while (n > 0) {
        const int k = n > 64 ? 64 : n;
        for (i = 0; i < k; i++)
            w[i] = fbits(v[i]);
        table(SCL_DATA, w, k);
        v += k, n -= k;
    }
}

void r200_tcl_vectors(unsigned start, unsigned stride, const float *v, int n)
{
    if (start >= 12u && start < 24u && start % 4u == 0 && n == 16 && stride == 1) {
        /* (a texture matrix, TEXMAT_0-2: the R100's rows s, t, q, r (Mesa's radeonUploadTexMatrix for a 2D texture)
         * as the R200's s, t, r, q) */
        float m[16];
        memcpy(m, v, 8 * sizeof *v);
        memcpy(m + 8, v + 12, 4 * sizeof *v);
        memcpy(m + 12, v + 8, 4 * sizeof *v);
        vectors(vec_addr(start), stride, m, n);
        return;
    }
    if (start == RADEON_TCL_VEC_FOG_PARAM && n == 4) {     /* (kept; sent at emit for the mode then: fog_v) */
        memcpy(fog_v, v, sizeof fog_v);
        fog_given = 1, fog_sent_mode = -1;
        return;
    }
    vectors(vec_addr(start), stride, v, n);
}

/* The fog vector for the current mode, where it or the mode changed */
static void fog_emit(void)
{
    const int mode = (int)((radeon_tcl.ucp_vert_blend_ctl & RADEON_TCL_FOG_MASK) >> 8);
    float f[4];
    if (!fog_given || mode == 0 || mode == fog_sent_mode)
        return;
    memcpy(f, fog_v, sizeof f);
    if ((uint32_t)mode << 8 == RADEON_TCL_FOG_LINEAR || (uint32_t)mode << 8 == RADEON_TCL_FOG_EXP)
        f[2] = -f[2];
    if (radeon_tcl_sync >= 6)
        radeon_tcl_settle();
    vectors(V_FOG, 1, f, 4);
    fog_sent_mode = mode;
}

void r200_tcl_scalars(unsigned start, unsigned stride, const float *v, int n)
{
    scalars(start >= 48u && start < 52u ? S_GUARD + (start - 48u) : start, stride, v, n);
}

/* The front material (the R100's 17 registers: emission, ambient, diffuse, specular, shininess) into the vector
 * memory (MAT_0 0xB0-0xB3) and the scalar memory (0x100); the back material the same (no two-sided lighting yet) */
void r200_tcl_material(const float m[17])
{
    if (radeon_tcl_sync >= 6)
        radeon_tcl_settle();
    vectors(V_MATERIAL, 1, m, 16);
    vectors(V_MATERIAL + 4u, 1, m, 16);
    scalars(S_SHININESS, 1, m + 16, 1);
    scalars(S_SHININESS + 1u, 1, m + 16, 1);
}

/* Light i: the R100's 24 floats at 0x28 + i (stride 8: the same order), and its 6 scalars {0, the spot exponent, the
 * cutoff's cosine, 0, the range, the constant attenuation's inverse} as the R200's 7 {DCD, DCM, exponent, cosine,
 * threshold, range, inverse} with DCM 0, as Mesa leaves it (sheet §3) */
void r200_tcl_light(int i, const float vec[24], const float scl[6])
{
    float s7[7];
    if (radeon_tcl_sync >= 6)
        radeon_tcl_settle();
    s7[0] = scl[0], s7[1] = 0.0f, s7[2] = scl[1], s7[3] = scl[2], s7[4] = scl[3], s7[5] = scl[4], s7[6] = scl[5];
    vectors(V_LIGHT + (unsigned)i, 8, vec, 24);
    scalars((unsigned)i, 8, s7, 7);
}

void r200_tcl_guard_band(void)
{
    static const float one[4] = { 1, 1, 1, 1 };
    scalars(S_GUARD, 1, one, 4);
}

/* ---- The engine's registers from the R100's words ---------------------------------------------------------------- */

static void words_of(r200_tcl_words *r)
{
    const radeon_tcl_regs *t = &radeon_tcl;
    static const uint32_t lm_src[4] = { R200_LM1_SOURCE_LIGHT_PREMULT, R200_LM1_SOURCE_MATERIAL_0,
                                        R200_LM1_SOURCE_VERTEX_COLOR_0, R200_LM1_SOURCE_VERTEX_COLOR_0 + 1u };
    int n;
    memset(r, 0, sizeof *r);
    /* (what the engine hands the rasteriser: x, y, z, w; colour 0 always, colour 1 with the specular (fog's factor
     * in its alpha); each unit's coordinates. Colours as floats: Mesa's outputs, a packed one unproven (sheet §1.1)) */
    r->out0 = R200_VTX_Z0 | R200_VTX_W0 | (uint32_t)R200_VTX_FP_RGBA << R200_VTX_COLOR_0_SHIFT;
    if (t->output_vtx_fmt & RADEON_TCL_VTX_PK_SPEC)
        r->out0 |= (uint32_t)R200_VTX_FP_RGBA << R200_VTX_COLOR_1_SHIFT;
    if (t->output_vtx_fmt & RADEON_TCL_VTX_ST0)
        r->out1 |= ((t->output_vtx_fmt & RADEON_TCL_VTX_Q0) ? 4u : 2u) << R200_VTX_TEX0_COMP_CNT_SHIFT;
    if (t->output_vtx_fmt & RADEON_TCL_VTX_ST1)
        r->out1 |= ((t->output_vtx_fmt & RADEON_TCL_VTX_Q1) ? 4u : 2u) << (R200_VTX_TEX0_COMP_CNT_SHIFT + 3);
    if (t->output_vtx_fmt & RADEON_TCL_VTX_ST2)
        r->out1 |= ((t->output_vtx_fmt & RADEON_TCL_VTX_Q2) ? 4u : 2u) << (R200_VTX_TEX0_COMP_CNT_SHIFT + 6);
    /* (computed outputs: colours by the lighting, a unit's coordinates through its TEXMAT; else passed through) */
    r->compsel = R200_OUTPUT_XYZW;
    if (t->output_vtx_sel & RADEON_TCL_COMPUTE_DIFFUSE)
        r->compsel |= R200_OUTPUT_COLOR_0;
    if (t->output_vtx_sel & RADEON_TCL_COMPUTE_SPECULAR)
        r->compsel |= R200_OUTPUT_COLOR_1;
    for (n = 0; n < 3; n++)
        if (((t->output_vtx_sel >> (RADEON_TCL_TEX_0_OUTPUT_SHIFT + 4 * n)) & 0xFu) >= RADEON_TCL_TEX_COMPUTED_TEX_0)
            r->compsel |= R200_OUTPUT_TEX_0 << n;
    /* (the matrices at Mesa's indices, as vec_addr puts them) */
    r->msel[0] = (uint32_t)R200_MTX_MV << R200_MODELVIEW_0_SHIFT;
    r->msel[1] = (uint32_t)R200_MTX_IMV << R200_IT_MODELVIEW_0_SHIFT;
    r->msel[2] = (uint32_t)R200_MTX_MVP << R200_MODELPROJECT_0_SHIFT;
    r->msel[3] = (uint32_t)R200_MTX_TEX0 | (uint32_t)R200_MTX_TEX1 << 8 | (uint32_t)R200_MTX_TEX2 << 16 |
                 (uint32_t)R200_MTX_TEX3 << 24;
    r->msel[4] = (uint32_t)R200_MTX_TEX4 | (uint32_t)R200_MTX_TEX5 << 8;
    /* (the light model: the R100's bits 0-9 as they are, the shininess from the materials; the sources' 2-bit codes
     * as the R200's 4-bit ones, the back's from the back material) */
    r->lm0 = (t->light_model_ctl & 0x3FFu) | (uint32_t)R200_LM0_SOURCE_MATERIAL_0 << R200_FRONT_SHININESS_SOURCE_SHIFT |
             (uint32_t)R200_LM0_SOURCE_MATERIAL_1 << R200_BACK_SHININESS_SOURCE_SHIFT;
    r->lm1 = lm_src[(t->light_model_ctl >> RADEON_EMISSIVE_SOURCE_SHIFT) & 3u] << R200_FRONT_EMISSIVE_SOURCE_SHIFT |
             lm_src[(t->light_model_ctl >> RADEON_AMBIENT_SOURCE_SHIFT) & 3u] << R200_FRONT_AMBIENT_SOURCE_SHIFT |
             lm_src[(t->light_model_ctl >> RADEON_DIFFUSE_SOURCE_SHIFT) & 3u] << R200_FRONT_DIFFUSE_SOURCE_SHIFT |
             lm_src[(t->light_model_ctl >> RADEON_SPECULAR_SOURCE_SHIFT) & 3u] << R200_FRONT_SPECULAR_SOURCE_SHIFT |
             (uint32_t)R200_LM1_SOURCE_MATERIAL_1 << R200_BACK_EMISSIVE_SOURCE_SHIFT |
             (uint32_t)R200_LM1_SOURCE_MATERIAL_1 << R200_BACK_AMBIENT_SOURCE_SHIFT |
             (uint32_t)R200_LM1_SOURCE_MATERIAL_1 << R200_BACK_DIFFUSE_SOURCE_SHIFT |
             (uint32_t)R200_LM1_SOURCE_MATERIAL_1 << R200_BACK_SPECULAR_SOURCE_SHIFT;
    memcpy(r->plc, t->per_light_ctl, sizeof r->plc);   /* (the R100's layout and addresses: sheet §3) */
    /* (texture coordinates: TEX_PROC_CTL_2 the input components taken from the vertex's coordinates rather than the
     * generated vector (Mesa's init all); a generating unit's planes, concatenated into its TEXMAT, may use any of
     * x, y, z and w, so all four from the generator ("the input will come from texcoord rather than tex gen
     * equation": Mesa's r200_texstate.c; t41_1's t plane is the eye's z), _3 each unit from its own coordinates, _0 the R100's texgen/TEXMAT bits moved, _1 the inputs:
     * the R100's OBJ 4 / EYE 5 as the R200's 8 / 9, a coordinate set's index as it is) */
    r->tpc[0] = 0x00FFFFFFu;
    r->tpc[1] = 0u | 1u << 4 | 2u << 8 | 3u << 12 | 4u << 16 | 5u << 20;
    r->tpc[2] = 0;
    r->tpc[3] = 0u | 1u << 4 | 2u << 8 | 3u << 12 | 4u << 16 | 5u << 20;
    for (n = 0; n < 3; n++) {
        const uint32_t in = (t->texture_proc_ctl >> (RADEON_TEXGEN_0_INPUT_SHIFT + 4 * n)) & 0xFu;
        if (t->texture_proc_ctl & (RADEON_TEXGEN_TEXMAT_0_ENABLE << n)) {
            r->tpc[2] |= R200_TEXGEN_TEXMAT_0_ENABLE << n;
            r->tpc[0] &= ~(15u << (4 * n));
        }
        if (t->texture_proc_ctl & (RADEON_TEXMAT_0_ENABLE << n))
            r->tpc[2] |= R200_TEXMAT_0_ENABLE << n;
        r->tpc[1] = (r->tpc[1] & ~(0xFu << (4 * n))) |
                    (in == RADEON_TEXGEN_INPUT_OBJ ? (uint32_t)R200_TEXGEN_INPUT_OBJ :
                     in == RADEON_TEXGEN_INPUT_EYE ? (uint32_t)R200_TEXGEN_INPUT_EYE : in) << (4 * n);
    }
    r->tpc[4] = 0;
    /* (clip planes, fog mode, culling: the R100's bits but 11, its LIGHT_TWOSIDE, which is CLIP_DISABLE here) */
    r->ucp = t->ucp_vert_blend_ctl & ~RADEON_LIGHT_TWOSIDE;
    /* (where each input lands: position 0, colour 0 2, colour 1 3, textures 6-11; the normal 1: Mesa's fixed map) */
    r->inaddr[0] = 0u << R200_VERTEX_POSITION_ADDR__SHIFT;
    r->inaddr[1] = 2u << R200_VTX_COLOR_0_ADDR__SHIFT | 3u << R200_VTX_COLOR_1_ADDR__SHIFT;
    r->inaddr[2] = 6u << R200_VTX_TEX_0_ADDR__SHIFT | 7u << R200_VTX_TEX_1_ADDR__SHIFT |
                   8u << R200_VTX_TEX_2_ADDR__SHIFT | 9u << R200_VTX_TEX_3_ADDR__SHIFT;
    r->inaddr[3] = 10u << R200_VTX_TEX_4_ADDR__SHIFT | 11u << R200_VTX_TEX_5_ADDR__SHIFT;
}

/* The engine's own registers, those that changed (tcl.c's settle before each, its 6) */
void r200_tcl_emit(void)
{
    static const uint32_t msel_reg[5] = { R200_SE_TCL_MATRIX_SEL_0, R200_SE_TCL_MATRIX_SEL_1, R200_SE_TCL_MATRIX_SEL_2,
                                          R200_SE_TCL_MATRIX_SEL_3, R200_SE_TCL_MATRIX_SEL_4 };
    static const uint32_t tpc_reg[5] = { R200_SE_TCL_TEX_PROC_CTL_2, R200_SE_TCL_TEX_PROC_CTL_3,
                                         R200_SE_TCL_TEX_PROC_CTL_0, R200_SE_TCL_TEX_PROC_CTL_1,
                                         R200_SE_TCL_TEX_CYL_WRAP_CTL };
    r200_tcl_words now;
    int i;
#define W(reg, f) do { if (!known || now.f != sent.f) { if (radeon_tcl_sync >= 6) radeon_tcl_settle(); \
                           radeon_cp_reg(reg, now.f); } } while (0)
    if (radeon_3d_dirty)
        radeon_3d_emit();
    fog_emit();
    words_of(&now);
    W(R200_SE_TCL_OUTPUT_VTX_FMT_0, out0);
    W(R200_SE_TCL_OUTPUT_VTX_FMT_1, out1);
    W(R200_SE_TCL_OUTPUT_VTX_COMP_SEL, compsel);
    for (i = 0; i < 5; i++)
        W(msel_reg[i], msel[i]);
    W(R200_SE_TCL_LIGHT_MODEL_CTL_0, lm0);
    W(R200_SE_TCL_LIGHT_MODEL_CTL_1, lm1);
    for (i = 0; i < 4; i++)
        W(R200_SE_TCL_PER_LIGHT_CTL_0 + 4u * (uint32_t)i, plc[i]);
    /* (tpc[] in the registers' order 2, 3, 0, 1, CYL: the DRM's TEX_PROC_CTL_2 packet) */
    {
        static const int order[5] = { 0, 3, 2, 1, 4 };
        uint32_t v[5], w[5];
        for (i = 0; i < 5; i++)
            v[i] = now.tpc[order[i]], w[i] = sent.tpc[order[i]];
        for (i = 0; i < 5; i++)
            if (!known || v[i] != w[i]) {
                if (radeon_tcl_sync >= 6)
                    radeon_tcl_settle();
                radeon_cp_reg(tpc_reg[i], v[i]);
            }
    }
    W(R200_SE_TCL_UCP_VERT_BLEND_CTL, ucp);
    for (i = 0; i < 4; i++)
        W(R200_SE_TCL_INPUT_VTX_VECTOR_ADDR_0 + 4u * (uint32_t)i, inaddr[i]);
#undef W
    sent = now;
    known = 1;
}

/* ---- Draws ------------------------------------------------------------------------------------------------------- */

/* The vertices' arrays and the input layout from the R100's vertex format: DOS-GL's engine vertex, interleaved, as
 * one array per attribute (position 3 or 4 floats, the normal 3, the colour one dword, each unit 2 or 3), every one
 * at the vertex's stride; LOAD_VBPNTR's packet into the ring. The engine on: VAP TCL_ENABLE, VTE's viewport enables
 * and W0_FMT (Mesa's r200_state_init.c). */
static int arrays(uint32_t vfmt, uint32_t addr, int stride)
{
    uint32_t comp[6], off[6], f0 = R200_VTX_XY | R200_VTX_Z0, f1 = 0, at = 0;
    int n = 0, i, words;
    uint32_t *d;
    comp[n] = (vfmt & RADEON_CP_VC_FRMT_W0) ? 4u : 3u, off[n++] = at, at += comp[0];
    if (vfmt & RADEON_CP_VC_FRMT_W0)
        f0 |= R200_VTX_W0;
    if (vfmt & RADEON_CP_VC_FRMT_N0)
        comp[n] = 3, off[n++] = at, at += 3, f0 |= R200_VTX_N0;
    if (vfmt & RADEON_CP_VC_FRMT_PKCOLOR)
        comp[n] = 1, off[n++] = at, at += 1, f0 |= (uint32_t)R200_VTX_PK_RGBA << R200_VTX_COLOR_0_SHIFT;
    if (vfmt & RADEON_CP_VC_FRMT_ST0) {
        const uint32_t c = (vfmt & RADEON_CP_VC_FRMT_Q0) ? 3u : 2u;
        comp[n] = c, off[n++] = at, at += c, f1 |= c << R200_VTX_TEX0_COMP_CNT_SHIFT;
    }
    if (vfmt & RADEON_CP_VC_FRMT_ST1) {
        const uint32_t c = (vfmt & RADEON_CP_VC_FRMT_Q1) ? 3u : 2u;
        comp[n] = c, off[n++] = at, at += c, f1 |= c << (R200_VTX_TEX0_COMP_CNT_SHIFT + 3);
    }
    r200_vtx_regs(f0, f1,
                  R200_VPORT_X_SCALE_ENA | R200_VPORT_Y_SCALE_ENA | R200_VPORT_Z_SCALE_ENA | R200_VPORT_X_OFFSET_ENA |
                  R200_VPORT_Y_OFFSET_ENA | R200_VPORT_Z_OFFSET_ENA | R200_VTX_W0_FMT,
                  R200_VAP_TCL_ENABLE | 9u << R200_VAP_VF_MAX_VTX_NUM__SHIFT);
    words = 1 + (n / 2) * 3 + (n & 1) * 2;
    d = radeon_cp_reserve(1 + words);
    if (!d)
        return -1;
    d[0] = RADEON_CP_PACKET3(LOAD_VBPNTR, (uint32_t)(words - 1));
    d[1] = (uint32_t)n;
    for (i = 0; i + 1 < n; i += 2) {
        uint32_t *p = d + 2 + (i / 2) * 3;
        p[0] = comp[i] | (uint32_t)stride << 8 | comp[i + 1] << 16 | (uint32_t)stride << 24;
        p[1] = addr + off[i] * 4u;
        p[2] = addr + off[i + 1] * 4u;
    }
    if (n & 1) {
        uint32_t *p = d + 2 + (n / 2) * 3;
        p[0] = comp[n - 1] | (uint32_t)stride << 8;
        p[1] = addr + off[n - 1] * 4u;
    }
    radeon_cp_advance(1 + words);
    return 0;
}

void r200_tcl_draw(uint32_t prim, uint32_t vfmt, uint32_t addr, int dwords, int n)
{
    uint32_t *d;
    r200_tcl_emit();
    if (radeon_tcl_sync == 8 || (radeon_tcl_sync == 6 && radeon_tcl_adjacent))
        radeon_tcl_settle();
    radeon_tcl_adjacent = 0;
    if (arrays(vfmt, addr, dwords) != 0)
        return;
    d = radeon_cp_reserve(2);
    if (!d)
        return;
    d[0] = RADEON_CP_PACKET3(DRAW_VBUF_2, 0);
    d[1] = prim | VF_WALK_LIST | VF_TCL_OUT | (uint32_t)n << 16;
    radeon_cp_advance(2);
    radeon_tcl_pending = radeon_tcl_adjacent = radeon_tcl_sync >= 6;
}

/* Indices into the ring area (mode 0): n 16-bit indices, the chip's address of them, or 0 without one. The area in two
 * halves, as the vertex area: a fence when one is left, waited on (from a frame or two before, as a rule passed)
 * before it is written again, so the CPU never waits for the whole engine to go idle (it did at every wrap: Fifth
 * Wheel's FW1 2026-12-06) */
static uint32_t index_copy(const uint16_t *idx, int n)
{
    const uint32_t bytes = ((uint32_t)n * 2u + 31u) & ~31u, half = (r200_tcl_index_bytes / 2u) & ~31u;
    uint32_t off;
    if ((!r200_tcl_index_mem && !r200_tcl_index_sys) || bytes > half)
        return 0;
    if (index_at + bytes > half) {
        index_fence[index_half] = radeon_cp_fence();
        index_half ^= 1;
        index_at = 0;
        if (index_fence[index_half] && radeon_cp_fence_wait(index_fence[index_half], 1000000u) != 0)
            return 0;
    }
    off = (uint32_t)index_half * half + index_at;
    index_at += bytes;
    if (r200_tcl_index_sys) {                   /* (cached memory the chip fetches through its GART) */
        memcpy((void *)(r200_tcl_index_sys + off), idx, (size_t)n * 2u);
        return r200_tcl_index_sys_chip + off;
    }
    off += r200_tcl_index_mem;
    memcpy((void *)(radeon.fb + off), idx, (size_t)n * 2u);
    (void)((volatile uint8_t *)radeon.fb)[off];
    return radeon.fb_location + off;            /* (the chip's space) */
}

void r200_tcl_draw_indexed_s(uint32_t prim, uint32_t vfmt, uint32_t addr, int dwords, int stride, const uint16_t *idx,
                             int n)
{
    uint32_t *d;
    int i, first = 1;
    const int whole = prim == RADEON_PRIM_TRI_STRIP || prim == RADEON_PRIM_TRI_FAN || prim == RADEON_PRIM_LINE_STRIP;
    (void)dwords;
    r200_tcl_emit();
    if (radeon_tcl_sync == 8 || (radeon_tcl_sync == 6 && radeon_tcl_adjacent))
        radeon_tcl_settle();
    radeon_tcl_adjacent = 0;
    if (arrays(vfmt, addr, stride) != 0)
        return;
    while (n > 0) {
        const int k = n > radeon_tcl_piece && !whole ? radeon_tcl_piece : n, words = (k + 1) / 2;
        if (radeon_tcl_sync >= 4 && !first)
            radeon_cp_reg(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLE);
        first = 0;
        if (r200_tcl_index_mode == 0) {
            const uint32_t at = index_copy(idx, k);
            if (!at)
                return;
            d = radeon_cp_reserve(6);
            if (!d)
                return;
            d[0] = RADEON_CP_PACKET3(DRAW_INDX_2, 0);
            d[1] = prim | VF_WALK_IND | VF_TCL_OUT | (uint32_t)k << 16;
            d[2] = RADEON_CP_PACKET3(INDX_BUFFER, 2);
            d[3] = 0x80000810u;                 /* ((0x80 << 24) | 0x810: the DRM insists on it) */
            d[4] = at;
            d[5] = (uint32_t)words;
            radeon_cp_advance(6);
        } else {
            const int head = r200_tcl_index_mode == 1 ? 2 : 4;
            d = radeon_cp_reserve(1 + head + words);
            if (!d)
                return;
            if (r200_tcl_index_mode == 1) {
                d[0] = RADEON_CP_PACKET3(DRAW_INDX, (uint32_t)(head + words - 1));
                d[1] = 0;                       /* (the R100's format dword: the R200 takes SE_VTX_FMT_0/1) */
                d[2] = prim | VF_WALK_IND | VF_TCL_OUT | (uint32_t)k << 16;
            } else {
                d[0] = RADEON_CP_PACKET3(RNDR_GEN_INDX, (uint32_t)(head + words - 1));
                d[1] = addr;
                d[2] = 0xFFFFu;
                d[3] = 0;
                d[4] = prim | VF_WALK_IND | VF_TCL_OUT | (uint32_t)k << 16;
            }
            for (i = 0; i < words; i++)
                d[1 + head + i] = (uint32_t)idx[2 * i] | (2 * i + 1 < k ? (uint32_t)idx[2 * i + 1] << 16 : 0u);
            radeon_cp_advance(1 + head + words);
        }
        idx += k, n -= k;
    }
    radeon_tcl_pending = radeon_tcl_adjacent = radeon_tcl_sync >= 6;
}
