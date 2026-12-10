/* r200tri.c - the R200 family's 3D engine (the RV280: the R200 plan's R2-3) behind tri.c's interface. radeon_3d keeps
 * the R100's words, as the R100 back ends and probes write them; at each emit they become the R200's registers here,
 * and a primitive goes as SE_VTX_FMT_0/1, then 3D_DRAW_IMMD_2 through the ring (no format dword) or SE_VF_CNTL and the
 * words to SE_PORT_DATA0 by registers.
 *
 * Why a translation works: Mesa 7.11's r200 driver builds its stages from GL's texture environments argument for
 * argument as its radeon driver builds the R100's units (r200_texstate.c against radeon_texstate.c): the same source
 * codes (zero, diffuse, specular, the factor, texture n = register Rn), the R100's ADD as MADD, SUBTRACT as MADD with
 * C negated, ADDSIGNED as MADD with C biased, BLEND as LERP with the same slots, and DOT3 with its inputs biased and
 * scaled by the driver (the R100's own x4 is the R200's x1). The R200's stages write a register each: one not read
 * later as a texel, R0 at the last (the result), "current" being the stage before's.
 *
 * Positions: homogeneous (x w, y w, z w, w) with the vertex engine dividing (VTE W0_FMT), as Mesa's r200 software
 * path with textures and as the X550's R300 (window coordinates with 1/w drew the perspective wrong there:
 * r300tri.c's r300_perspective); without 1/w window coordinates and W forced to one.
 *
 * Sources: Mesa 7.11.2's r200 driver (r200_reg.h, r200_state_init.c, r200_texstate.c, r200_swtcl.c, r200_tex.c,
 * r200_blit.c), Linux 2.6.29's DRM (radeon_state.c: SE_TCL_STATE_FLUSH before SE_VAP_CNTL), xf86-video-ati's
 * RADEONInit3DEngine (radeon_commonfuncs.c); all MIT. */
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs3d_radeon.h"
#include "radeon/r200_reg.h"
#include "mga/sys.h"
#include <string.h>

#define R200_SE_TCL_STATE_FLUSH 0x2284u /* (the DRM's: written 0 before every SE_VAP_CNTL) */

/* The R200's words, as last sent */
typedef struct {
    uint32_t pp_misc, pp_fog_color, re_solid_color, rb3d_blendcntl, rb3d_depthoffset, rb3d_depthpitch,
             rb3d_zstencilcntl, pp_cntl, rb3d_cntl, rb3d_coloroffset, re_width_height, rb3d_colorpitch, se_cntl,
             re_cntl, re_top_left, rb3d_stencilrefmask, rb3d_ropcntl, rb3d_planemask;
    struct {
        uint32_t txfilter, txformat, txformat_x, txoffset, border_color, cubic_faces, cubic_off[5];
    } tex[3];
    uint32_t tfactor[3];
    struct {
        uint32_t cblend, cblend2, ablend, ablend2;
    } st[3];
} r200_words;

void (*r200_trace)(uint32_t reg, uint32_t v);   /* (tests, DGL_R200_TRACE=1: every register this file writes, and
                                                 * each primitive as 0xFFFF0000 | its type, its vertices) */
static void out(uint32_t reg, uint32_t v)
{
    if (r200_trace)
        r200_trace(reg, v);
    if (radeon_tcl_pending)             /* (6: as tri.c's out for the R100: a register really written after an engine
                                         * draw meets an idle engine. Without it the R200's window-space draws rewrote
                                         * SE_VTX_FMT_0/VTE/VAP_CNTL straight after an engine draw, and the P3's RV280
                                         * stopped there, deterministically, in Echoes' on-foot scene, 2026-12-10) */
        radeon_tcl_settle();
    radeon_out(reg, v);
}

static r200_words sent;
static int known;                       /* (0: every register written at the next emit) */
static uint32_t fmt0_sent, fmt1_sent, vte_sent, vap_sent;
static int fmt_known;

void r200_3d_forget(void)
{
    known = 0;
    fmt_known = 0;
}

/* ---- The units' combines as the R200's stages ----------------------------------------------------------------- */

/* An R100 colour source code as the R200's: current (2, 3) is the stage before's register, or the vertex's colour at
 * the first stage; the rest have the same numbers (texture n = register Rn). */
static uint32_t csrc(uint32_t code, int prev)
{
    if (code == 2u || code == 3u)
        return prev < 0 ? code + 2u : 10u + 2u * (uint32_t)prev + (code & 1u);
    return code;
}

/* An R100 alpha source code (zero 0, current 1, diffuse 2, specular 3, factor 4, texture n 5 + n) as the R200's
 * (zero 0, diffuse 4, specular 6, factor 8, register n 10 + 2n) */
static uint32_t asrc(uint32_t code, int prev)
{
    switch (code) {
    case 0: return 0;
    case 1: return prev < 0 ? 4u : 10u + 2u * (uint32_t)prev;
    case 2: return 4;
    case 3: return 6;
    case 4: return 8;
    default: return 10u + 2u * (code - 5u);
    }
}

/* The R100's op and scale as the R200's op bits, argument modifiers and scale field */
static void op_of(uint32_t w, int alpha, uint32_t *op, uint32_t *scale)
{
    const uint32_t k = (w & RADEON_SCALE_MASK) >> RADEON_SCALE_SHIFT;
    *scale = k <= 2u ? k : 0u;          /* (1x, 2x, 4x: the same codes) */
    switch (w & RADEON_BLEND_CTL_MASK) {
    case RADEON_BLEND_CTL_SUBTRACT: *op = R200_TXC_OP_MADD | R200_TXC_NEG_ARG_C; break;
    case RADEON_BLEND_CTL_ADDSIGNED: *op = R200_TXC_OP_MADD | R200_TXC_BIAS_ARG_C; break;
    case RADEON_BLEND_CTL_BLEND: *op = R200_TXC_OP_LERP; break;
    case RADEON_BLEND_CTL_DOT3:
        if (alpha) {                    /* (no alpha dot3 on the R200: the colour's goes there by DOT_ALPHA) */
            *op = R200_TXA_OP_MADD;
            break;
        }
        /* (the R100's dot3 at x4 is GL's at x1; the R200 biases and scales its inputs itself, Mesa's DOT3 case) */
        *op = R200_TXC_OP_DOT3 | R200_TXC_BIAS_ARG_A | R200_TXC_SCALE_ARG_A | R200_TXC_BIAS_ARG_B | R200_TXC_SCALE_ARG_B;
        *scale = k == 2u ? 0u : k == 1u ? 5u : 6u;  /* (x4 → x1, x2 → x1/2, x1 → x1/4) */
        break;
    default: *op = R200_TXC_OP_MADD; break;
    }
}

/* Unit i's R100 colour and alpha words as stage i's four, its result into register out (prev: the stage before's
 * register, -1 for the first) */
static void stage_of(const radeon_ctx3d *c, int i, int prev, int out, r200_words *r)
{
    const uint32_t cw = c->tex[i].txcblend, aw = c->tex[i].txablend;
    uint32_t op, scale, dot_alpha = 0;
    /* (DOT3_RGBA: the colour's product into the alpha too, Mesa's R200_TXA_DOT_ALPHA, the alpha scaled as the colour;
     * the caller says which units: radeon_3d.dot_rgba, as the R100's word can't) */
    if (((c->dot_rgba >> i) & 1u) && (cw & RADEON_BLEND_CTL_MASK) == RADEON_BLEND_CTL_DOT3)
        dot_alpha = R200_TXA_DOT_ALPHA;
    op_of(cw, 0, &op, &scale);
    r->st[i].cblend = csrc(cw & 0x1Fu, prev) | csrc((cw >> 5) & 0x1Fu, prev) << 5 | csrc((cw >> 10) & 0x1Fu, prev) << 10 |
                      ((cw & RADEON_COMP_ARG_A) ? R200_TXC_COMP_ARG_A : 0u) |
                      ((cw & RADEON_COMP_ARG_B) ? R200_TXC_COMP_ARG_B : 0u) |
                      ((cw & RADEON_COMP_ARG_C) ? R200_TXC_COMP_ARG_C : 0u) | op;
    r->st[i].cblend2 = (uint32_t)i << R200_TXC_TFACTOR_SEL_SHIFT | scale << R200_TXC_SCALE_SHIFT | R200_TXC_CLAMP_0_1 |
                       (uint32_t)(out + 1) << R200_TXC_OUTPUT_REG_SHIFT;
    {
        uint32_t cscale = scale;
        op_of(aw, 1, &op, &scale);
        if (dot_alpha)
            scale = cscale;
    }
    r->st[i].ablend = asrc(aw & 0xFu, prev) | asrc((aw >> 4) & 0xFu, prev) << 5 | asrc((aw >> 8) & 0xFu, prev) << 10 |
                      ((aw & RADEON_COMP_ARG_A) ? R200_TXA_COMP_ARG_A : 0u) |
                      ((aw & RADEON_COMP_ARG_B) ? R200_TXA_COMP_ARG_B : 0u) |
                      ((aw & RADEON_COMP_ARG_C) ? R200_TXA_COMP_ARG_C : 0u) | op;
    r->st[i].ablend2 = (uint32_t)i << R200_TXA_TFACTOR_SEL_SHIFT | scale << R200_TXA_SCALE_SHIFT | R200_TXA_CLAMP_0_1 |
                       (uint32_t)(out + 1) << R200_TXA_OUTPUT_REG_SHIFT | dot_alpha;
}

/* ---- The words --------------------------------------------------------------------------------------------- */

static void words_of(const radeon_ctx3d *c, r200_words *r)
{
    const uint32_t blends = c->pp_cntl & (RADEON_TEX_BLEND_0_ENABLE | RADEON_TEX_BLEND_1_ENABLE |
                                          RADEON_TEX_BLEND_2_ENABLE);
    int i, last = -1, prev = -1;
    memset(r, 0, sizeof *r);
    r->pp_misc = c->pp_misc & ~(7u << 20);                  /* (the R100's shadow bits: none on the R200) */
    r->pp_fog_color = c->pp_fog_color;
    r->re_solid_color = c->re_solid_color;
    r->rb3d_blendcntl = c->rb3d_blendcntl;
    r->rb3d_depthoffset = c->rb3d_depthoffset;
    r->rb3d_depthpitch = c->rb3d_depthpitch;
    r->rb3d_zstencilcntl = c->rb3d_zstencilcntl;
    /* (units 0-2 and stages 0-2 at the same bits; the R100's scissor bit is RE_CNTL's on the R200) */
    r->pp_cntl = c->pp_cntl & (RADEON_TEX_0_ENABLE | RADEON_TEX_1_ENABLE | RADEON_TEX_2_ENABLE | blends |
                               RADEON_SPECULAR_ENABLE | RADEON_FOG_ENABLE | RADEON_ALPHA_TEST_ENABLE | (3u << 24));
    if (!blends)                        /* (a stage always: the vertex's colour into R0, Mesa's first stage) */
        r->pp_cntl |= R200_TEX_BLEND_0_ENABLE;
    r->rb3d_cntl = c->rb3d_cntl & ~RADEON_ZBLOCK16;         /* (not an R200 bit: the DRM's R100-only) */
    r->rb3d_coloroffset = c->rb3d_coloroffset;
    r->re_width_height = c->re_width_height;
    r->rb3d_colorpitch = c->rb3d_colorpitch;
    r->se_cntl = c->se_cntl & ~(3u << 24);                  /* (the R100's viewport transform bits: fog shade here) */
    /* (perspective on always, as Mesa's r200_state_init: with W forced to one it changes nothing) */
    r->re_cntl = ((c->pp_cntl & RADEON_SCISSOR_ENABLE) ? R200_SCISSOR_ENABLE : 0u) | R200_PERSPECTIVE_ENABLE;
    r->re_top_left = c->re_top_left;
    r->rb3d_stencilrefmask = c->rb3d_stencilrefmask;
    r->rb3d_ropcntl = c->rb3d_ropcntl;
    r->rb3d_planemask = c->rb3d_planemask;
    for (i = 0; i < 3; i++) {
        const uint32_t f = c->tex[i].txfilter, t = c->tex[i].txformat;
        int bias = (int)(int8_t)((f & RADEON_LOD_BIAS_MASK) >> RADEON_LOD_BIAS_SHIFT);
        /* (filters, anisotropy, levels, wraps and the border mode at the R100's bits; its LOD bias, a 128th of a level,
         * in TXFORMAT_X as Mesa's r200 sets it: a level 0x08000000, plus its correction) */
        r->tex[i].txfilter = f & ~(RADEON_LOD_BIAS_MASK | (7u << 20) | (1u << 26) | (1u << 30));
        r->tex[i].txformat = (t & 0x00FFFFFFu) | (t & RADEON_TXFORMAT_ST_ROUTE_MASK) |
                             (t & (RADEON_TXFORMAT_ALPHA_MASK_ENABLE | RADEON_TXFORMAT_CHROMA_KEY_ENABLE |
                                   RADEON_TXFORMAT_CUBIC_MAP_ENABLE));
        r->tex[i].txformat_x = ((t & RADEON_TXFORMAT_CUBIC_MAP_ENABLE) ? R200_TEXCOORD_CUBIC_ENV : R200_TEXCOORD_NONPROJ) |
                               ((uint32_t)(bias * 0x100000 + (int)R200_LOD_BIAS_CORRECTION) & R200_LOD_BIAS_MASK);
        r->tex[i].border_color = c->tex[i].border_color;
        if (t & RADEON_TXFORMAT_CUBIC_MAP_ENABLE) {
            /* (the R100's faces 0-4 at CUBIC_OFFSET 0-4 and face 5 at TXOFFSET; the R200's face 0 at TXOFFSET and 1-5
             * at CUBIC_OFFSET_F1-F5) */
            r->tex[i].txoffset = c->tex[i].cubic_off[0];
            r->tex[i].cubic_off[0] = c->tex[i].cubic_off[1], r->tex[i].cubic_off[1] = c->tex[i].cubic_off[2];
            r->tex[i].cubic_off[2] = c->tex[i].cubic_off[3], r->tex[i].cubic_off[3] = c->tex[i].cubic_off[4];
            r->tex[i].cubic_off[4] = c->tex[i].txoffset;
            r->tex[i].cubic_faces = c->tex[i].cubic_faces;
        } else
            r->tex[i].txoffset = c->tex[i].txoffset;
        r->tfactor[i] = c->tex[i].tfactor;
        /* (a cube map's unit: its third coordinate r, not q: RE_CNTL's VTX_STQn_D3D, Mesa's set_re_cntl_d3d. Without it
         * the chip divided by r and sampled one face: conformance t42 on the P3) */
        if (t & RADEON_TXFORMAT_CUBIC_MAP_ENABLE)
            r->re_cntl |= R200_VTX_STQ0_D3D << (2 * i);
        if (r->pp_cntl & (RADEON_TEX_BLEND_0_ENABLE << i))
            last = i;
    }
    /* Each stage's result: into R0 at the last; before that into R3 or R4 in turn (never a texel register a later
     * stage reads: units 0-2's texels are R0-R2) */
    for (i = 0; i <= last; i++) {
        int out;
        if (!(r->pp_cntl & (RADEON_TEX_BLEND_0_ENABLE << i)))
            continue;
        out = i == last ? 0 : 3 + (i & 1);
        if (blends)
            stage_of(c, i, prev, out, r);
        else {                          /* (the vertex's colour and alpha) */
            r->st[0].cblend = R200_TXC_ARG_C_DIFFUSE_COLOR | R200_TXC_OP_MADD;
            r->st[0].cblend2 = R200_TXC_CLAMP_0_1 | R200_TXC_OUTPUT_REG_R0;
            r->st[0].ablend = R200_TXA_ARG_C_DIFFUSE_ALPHA | R200_TXA_OP_MADD;
            r->st[0].ablend2 = R200_TXA_CLAMP_0_1 | R200_TXA_OUTPUT_REG_R0;
        }
        prev = out;
    }
}

#define W1(reg, f) do { if (all || now.f != sent.f) out(reg, now.f); } while (0)

/* The state's registers that differ from what the chip has (all: every one, after texels were written too) */
void r200_3d_emit(const radeon_ctx3d *c, int all)
{
    static const uint32_t tx[3] = { R200_PP_TXFILTER_0, R200_PP_TXFILTER_0 + 0x20u, R200_PP_TXFILTER_0 + 0x40u };
    static const uint32_t to[3] = { R200_PP_TXOFFSET_0, R200_PP_TXOFFSET_0 + 0x18u, R200_PP_TXOFFSET_0 + 0x30u };
    r200_words now;
    int i, k;
    words_of(c, &now);
    if (!known) {
        /* (xf86's RADEONInit3DEngine for the R200 and Mesa's defaults: no TCL, no second pass, no aux scissors;
         * stages 3-7 off by PP_CNTL) */
        out(R200_SE_VAP_CNTL_STATUS, 0);
        out(R200_SE_VTX_STATE_CNTL, 0);
        out(R200_PP_CNTL_X, 0);
        out(R200_RE_AUX_SCISSOR_CNTL, 0);
        for (i = 0; i < 6; i++)
            out(R200_PP_TXMULTI_CTL_0 + 0x20u * (uint32_t)i, 0);
        all = 1;
    }
    W1(R200_RE_CNTL, re_cntl);
    W1(R200_RE_TOP_LEFT, re_top_left);
    W1(R200_RE_WIDTH_HEIGHT, re_width_height);
    W1(R200_RB3D_PLANEMASK, rb3d_planemask);
    W1(R200_SE_CNTL, se_cntl);
    W1(R200_PP_MISC, pp_misc);
    W1(R200_PP_FOG_COLOR, pp_fog_color);
    W1(R200_RE_SOLID_COLOR, re_solid_color);
    W1(R200_RB3D_BLENDCNTL, rb3d_blendcntl);
    W1(R200_RB3D_DEPTHOFFSET, rb3d_depthoffset);
    W1(R200_RB3D_DEPTHPITCH, rb3d_depthpitch);
    W1(R200_RB3D_ZSTENCILCNTL, rb3d_zstencilcntl);
    W1(R200_PP_CNTL, pp_cntl);
    W1(R200_RB3D_CNTL, rb3d_cntl);
    W1(R200_RB3D_COLOROFFSET, rb3d_coloroffset);
    W1(R200_RB3D_COLORPITCH, rb3d_colorpitch);
    W1(R200_RB3D_STENCILREFMASK, rb3d_stencilrefmask);
    W1(R200_RB3D_ROPCNTL, rb3d_ropcntl);
    for (i = 0; i < 3; i++) {
        const int cube = (now.tex[i].txformat | sent.tex[i].txformat) & RADEON_TXFORMAT_CUBIC_MAP_ENABLE;
        /* (a unit's words and a stage's four go together when any of them changed, as Mesa's r200 emits them in
         * atoms: with one word of a stage sent alone, the next primitive drew with the combine before it: Glide's
         * conformance t13 on the P3, cells 8, 15 and 22) */
        const int unit = all || memcmp(&now.tex[i], &sent.tex[i], sizeof now.tex[i]) != 0;
        const int stage = all || memcmp(&now.st[i], &sent.st[i], sizeof now.st[i]) != 0;
        if (unit) {
            out(tx[i], now.tex[i].txfilter);
            out(tx[i] + 4u, now.tex[i].txformat);
            out(tx[i] + 8u, now.tex[i].txformat_x);
            out(tx[i] + 0x14u, now.tex[i].border_color);
            if (all || cube) {
                out(tx[i] + 0x18u, now.tex[i].cubic_faces);
                for (k = 0; k < 5; k++)
                    out(to[i] + 4u + 4u * (uint32_t)k, now.tex[i].cubic_off[k]);
            }
            out(to[i], now.tex[i].txoffset);
        }
        W1(R200_PP_TFACTOR_0 + 4u * (uint32_t)i, tfactor[i]);
        if (stage) {
            out(R200_PP_TXCBLEND_0 + 0x10u * (uint32_t)i, now.st[i].cblend);
            out(R200_PP_TXCBLEND2_0 + 0x10u * (uint32_t)i, now.st[i].cblend2);
            out(R200_PP_TXABLEND_0 + 0x10u * (uint32_t)i, now.st[i].ablend);
            out(R200_PP_TXABLEND2_0 + 0x10u * (uint32_t)i, now.st[i].ablend2);
        }
    }
    sent = now;
    known = 1;
}

#undef W1

/* ---- Vertices ------------------------------------------------------------------------------------------------ */

static uint32_t fbits(float f)
{
    union { float f; uint32_t u; } v;
    v.f = f;
    return v.u;
}

/* A vertex's words in the R200's order (XY, Z, W, colour 0, colour 1, then each unit's coordinates): with 1/w the
 * position homogeneous, the engine dividing */
static int pack(uint32_t *d, const radeon_vertex *v, int what)
{
    int n = 0;
    if (what & RADEON_VTX_RHW) {
        const float w = v->rhw > 0.0f ? 1.0f / v->rhw : 1.0f;
        d[n++] = fbits(v->x * w), d[n++] = fbits(v->y * w), d[n++] = fbits(v->z * w), d[n++] = fbits(w);
    } else
        d[n++] = fbits(v->x), d[n++] = fbits(v->y), d[n++] = fbits(v->z);
    if (what & RADEON_VTX_ARGB) d[n++] = v->argb;
    if (what & RADEON_VTX_SPEC) d[n++] = v->spec;
    if (what & RADEON_VTX_ST) d[n++] = fbits(v->s), d[n++] = fbits(v->t);
    if (what & RADEON_VTX_Q) d[n++] = fbits(v->q);
    if (what & RADEON_VTX_ST2) d[n++] = fbits(v->s2), d[n++] = fbits(v->t2);
    if (what & RADEON_VTX_Q2) d[n++] = fbits(v->q2);
    if (what & RADEON_VTX_ST3) d[n++] = fbits(v->s3), d[n++] = fbits(v->t3);
    if (what & RADEON_VTX_Q3) d[n++] = fbits(v->q3);
    return n;
}

/* A vertex's words (pack's count) */
static int vwords(int what)
{
    return 3 + !!(what & RADEON_VTX_RHW) + !!(what & RADEON_VTX_ARGB) + !!(what & RADEON_VTX_SPEC) +
           2 * (!!(what & RADEON_VTX_ST) + !!(what & RADEON_VTX_ST2) + !!(what & RADEON_VTX_ST3)) +
           !!(what & RADEON_VTX_Q) + !!(what & RADEON_VTX_Q2) + !!(what & RADEON_VTX_Q3);
}

/* The vertex layout's registers for what a vertex carries, where they changed */
static void layout(int what)
{
    const int w0 = (what & RADEON_VTX_RHW) != 0;
    uint32_t f0 = R200_VTX_XY | R200_VTX_Z0, f1 = 0, vte, vap;
    if (w0) f0 |= R200_VTX_W0;
    if (what & RADEON_VTX_ARGB) f0 |= (uint32_t)R200_VTX_PK_RGBA << R200_VTX_COLOR_0_SHIFT;
    if (what & RADEON_VTX_SPEC) f0 |= (uint32_t)R200_VTX_PK_RGBA << R200_VTX_COLOR_1_SHIFT;
    if (what & RADEON_VTX_ST) f1 |= (uint32_t)((what & RADEON_VTX_Q) ? 3 : 2) << R200_VTX_TEX0_COMP_CNT_SHIFT;
    if (what & RADEON_VTX_ST2) f1 |= (uint32_t)((what & RADEON_VTX_Q2) ? 3 : 2) << R200_VTX_TEX1_COMP_CNT_SHIFT;
    if (what & RADEON_VTX_ST3) f1 |= (uint32_t)((what & RADEON_VTX_Q3) ? 3 : 2) << R200_VTX_TEX2_COMP_CNT_SHIFT;
    /* (homogeneous: x, y and z divided by w, the W given 1/W'd; else window coordinates as they are, W one) */
    vte = w0 ? R200_VTX_W0_FMT : R200_VTX_XY_FMT | R200_VTX_Z_FMT;
    vap = 9u << R200_VAP_VF_MAX_VTX_NUM__SHIFT | (w0 ? 0u : R200_VAP_FORCE_W_TO_ONE);
    r200_vtx_regs(f0, f1, vte, vap);
}

/* The input layout, the vertex engine's control and SE_VAP_CNTL, those that changed: window-space draws (layout) and
 * the transform engine's (r200tcl.c) share what was sent, as they alternate within a frame (SE_VAP_CNTL after
 * SE_TCL_STATE_FLUSH, the DRM's rule) */
void r200_vtx_regs(uint32_t f0, uint32_t f1, uint32_t vte, uint32_t vap)
{
    if (!fmt_known || f0 != fmt0_sent)
        out(R200_SE_VTX_FMT_0, f0);
    if (!fmt_known || f1 != fmt1_sent)
        out(R200_SE_VTX_FMT_1, f1);
    if (!fmt_known || vte != vte_sent)
        out(R200_SE_VTE_CNTL, vte);
    if (!fmt_known || vap != vap_sent) {
        out(R200_SE_TCL_STATE_FLUSH, 0);
        out(R200_SE_VAP_CNTL, vap);
    }
    fmt0_sent = f0, fmt1_sent = f1, vte_sent = vte, vap_sent = vap, fmt_known = 1;
}

/* A primitive of nv vertices (tri.c's prim on the R200, its state emitted) */
void r200_prim(uint32_t type, const radeon_vertex *const *v, int nv, int what)
{
    uint32_t p[16 * 16];
    int n = 0, i;
    layout(what);
    if (r200_trace)
        r200_trace(0xFFFF0000u | type, (uint32_t)nv);
    if (radeon_cp_running()) {
        const int words = vwords(what) * nv;
        uint32_t *d = radeon_cp_reserve(2 + words);
        if (!d)
            return;
        /* (3D_DRAW_IMMD_2: the count the payload's dwords - 1, the control word, the vertices; no format dword;
         * the vertices packed straight into the ring) */
        d[0] = RADEON_CP_PACKET3(0x00003500u, (uint32_t)words);
        d[1] = type | R200_VF_PRIM_WALK_RING | (uint32_t)nv << R200_VF_VERTEX_NUMBER_SHIFT;
        for (i = 0, n = 2; i < nv; i++)
            n += pack(d + n, v[i], what);
        radeon_cp_advance(n);
        return;
    }
    for (i = 0; i < nv; i++)
        n += pack(p + n, v[i], what);
    out(R200_SE_VF_CNTL, type | R200_VF_PRIM_WALK_RING | (uint32_t)nv << R200_VF_VERTEX_NUMBER_SHIFT);
    for (i = 0; i < n; i++)
        out(RADEON_SE_PORT_DATA0, p[i]);
}
