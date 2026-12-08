/* r500fp.c - the R500 fragment unit's instruction words (r500fp.h). Pure: no register access. */
#include "radeon/r500fp.h"
#include "radeon/regs_r500.h"

r500_arg r500_rgb(int sel) { return r500_rgb_sw(sel, R500_SW_R, R500_SW_G, R500_SW_B); }

r500_arg r500_rgb_sw(int sel, int r, int g, int b)
{
    r500_arg x;
    x.sel = (uint8_t)sel, x.sw[0] = (uint8_t)r, x.sw[1] = (uint8_t)g, x.sw[2] = (uint8_t)b, x.mod = 0;
    return x;
}

r500_arg r500_alpha(int sel, int sw) { return r500_rgb_sw(sel, sw, sw, sw); }

r500_arg r500_const_arg(int sw) { return r500_rgb_sw(0, sw, sw, sw); }

static uint32_t addrs(const r500_half *h)
{
    return (h->addr[0] << R500_ADDR0_SHIFT) | (h->addr[1] << R500_ADDR1_SHIFT) | (h->addr[2] << R500_ADDR2_SHIFT) |
           ((uint32_t)h->srcp << R500_SRCP_OP_SHIFT);
}

static uint32_t sw3(const r500_arg *x)
{
    return (uint32_t)x->sw[0] | ((uint32_t)x->sw[1] << 3) | ((uint32_t)x->sw[2] << 6);
}

void r500_alu_words(const r500_alu *a, uint32_t w[6])
{
    const r500_half *c = &a->rgb, *al = &a->alpha;
    const int out = (c->omask & 7) || (al->omask & 1);
    w[0] = (out ? R500_INST_TYPE_OUT : R500_INST_TYPE_ALU) | (a->sem_wait ? R500_INST_TEX_SEM_WAIT : 0u) |
           (a->last ? R500_INST_LAST : 0u) | ((uint32_t)(c->wmask & 7) << R500_INST_RGB_WMASK_SHIFT) |
           ((al->wmask & 1) ? R500_INST_ALPHA_WMASK : 0u) | ((uint32_t)(c->omask & 7) << R500_INST_RGB_OMASK_SHIFT) |
           ((al->omask & 1) ? R500_INST_ALPHA_OMASK : 0u) |
           (a->clamp ? R500_INST_RGB_CLAMP | R500_INST_ALPHA_CLAMP : 0u);
    w[1] = addrs(c);
    w[2] = addrs(al);
    w[3] = ((uint32_t)c->a.sel << R500_ALU_RGB_SEL_A_SHIFT) | (sw3(&c->a) << R500_ALU_RGB_SWIZ_A_SHIFT) |
           ((uint32_t)c->a.mod << R500_ALU_RGB_MOD_A_SHIFT) | ((uint32_t)c->b.sel << R500_ALU_RGB_SEL_B_SHIFT) |
           (sw3(&c->b) << R500_ALU_RGB_SWIZ_B_SHIFT) | ((uint32_t)c->b.mod << R500_ALU_RGB_MOD_B_SHIFT) |
           ((uint32_t)c->omod << R500_ALU_RGB_OMOD_SHIFT) | R500_ALU_RGB_TARGET(0);
    w[4] = (uint32_t)al->op | R500_ALPHA_ADDRD(a->dst) | ((uint32_t)al->a.sel << R500_ALPHA_SEL_A_SHIFT) |
           ((uint32_t)al->a.sw[0] << R500_ALPHA_SWIZ_A_SHIFT) | ((uint32_t)al->a.mod << R500_ALPHA_MOD_A_SHIFT) |
           ((uint32_t)al->b.sel << R500_ALPHA_SEL_B_SHIFT) | ((uint32_t)al->b.sw[0] << R500_ALPHA_SWIZ_B_SHIFT) |
           ((uint32_t)al->b.mod << R500_ALPHA_MOD_B_SHIFT) | ((uint32_t)al->omod << R500_ALPHA_OMOD_SHIFT) |
           R500_ALPHA_TARGET(0);
    w[5] = (uint32_t)c->op | R500_ALU_RGBA_ADDRD(a->dst) | ((uint32_t)c->c.sel << R500_ALU_RGBA_SEL_C_SHIFT) |
           (sw3(&c->c) << R500_ALU_RGBA_SWIZ_C_SHIFT) | ((uint32_t)c->c.mod << R500_ALU_RGBA_MOD_C_SHIFT) |
           ((uint32_t)al->c.sel << R500_ALU_RGBA_ALPHA_SEL_C_SHIFT) |
           ((uint32_t)al->c.sw[0] << R500_ALU_RGBA_ALPHA_SWIZ_C_SHIFT) |
           ((uint32_t)al->c.mod << R500_ALU_RGBA_ALPHA_MOD_C_SHIFT);
}

/* As X.org's composite programs load their textures: the temp's four components written (clamped); the block's
 * last load waits for the texture semaphore and acquires it (TEX_SEM_WAIT, SEM_ACQUIRE), the earlier ones neither,
 * and the ALU instruction that reads them waits (sem_wait). Without the acquire, a third of the X1650 Pro's pixels
 * showed the coordinates, read before the load had written them (R5-3, 2026-12-02). */
void r500_tex_words(int unit, int src, int dst, int proj, int last, uint32_t w[6])
{
    r500_tex_op_words(unit, src, dst, proj ? 3 : 1, last, 1, w);
}

/* (D8) The same for an operation (the R300's numbers, the R500's too: 1 LD, 2 KIL, 3 PROJ, 4 LODBIAS); ff: the
 * fixed function's (X.org's) word, clamped and ignoring uncovered pixels; an ARB program's as Mesa's emit_tex: neither
 * (helper pixels' loads feed a dependent read's derivatives; on the X1650 Pro with IGNORE_UNCOVERED t56's dependent
 * read broke along each quad's diagonal and KIL killed nothing, 2026-12-08); KIL writes nothing */
void r500_tex_op_words(int unit, int src, int dst, int op, int last, int ff, uint32_t w[6])
{
    const int kil = op == 2;
    /* (KIL with the write mask xyzw and temp 0, as Mesa's: its instructions start with DstReg's mask XYZW and KIL
     * sets no destination; with the mask 0 the X1650 Pro killed nothing, not even KIL {-1,...}, 2026-12-08) */
    w[0] = R500_INST_TYPE_TEX | (last ? R500_INST_TEX_SEM_WAIT : 0u) |
           (7u << R500_INST_RGB_WMASK_SHIFT) | R500_INST_ALPHA_WMASK |
           (ff ? R500_INST_RGB_CLAMP | R500_INST_ALPHA_CLAMP : 0u);
    w[1] = R500_TEX_ID(kil ? 0 : unit) | ((uint32_t)op << 22) | (last ? R500_TEX_SEM_ACQUIRE : 0u) |
           (ff ? R500_TEX_IGNORE_UNCOVERED : 0u);
    w[2] = R500_TEX_SRC_ADDR(src) | (0xE4u << R500_TEX_SRC_SWIZ_SHIFT) | R500_TEX_DST_ADDR(kil ? 0 : dst) |
           (0xE4u << R500_TEX_DST_SWIZ_SHIFT);
    w[3] = w[4] = w[5] = 0;
}

/* src slot 0's (or 1's) value x 1 + 0, written to the output (RGB and alpha), clamped, the program's last */
static void out_mad(r500_alu *a, int ra, int rb, int modulate)
{
    int k;
    a->dst = 0, a->clamp = 1, a->sem_wait = 1, a->last = 1;
    for (k = 0; k < 3; k++)
        a->rgb.addr[k] = (uint32_t)(k == 1 ? rb : ra), a->alpha.addr[k] = (uint32_t)(k == 1 ? rb : ra);
    a->rgb.srcp = a->alpha.srcp = 0;
    a->rgb.op = R500_ALU_RGBA_OP_MAD, a->alpha.op = R500_ALPHA_OP_MAD;
    a->rgb.a = r500_rgb(0), a->alpha.a = r500_alpha(0, R500_SW_A);
    a->rgb.b = modulate ? r500_rgb(1) : r500_const_arg(R500_SW_1);
    a->alpha.b = modulate ? r500_alpha(1, R500_SW_A) : r500_const_arg(R500_SW_1);
    a->rgb.c = a->alpha.c = r500_const_arg(R500_SW_0);
    a->rgb.omod = a->alpha.omod = 0;
    a->rgb.wmask = a->alpha.wmask = 0;
    a->rgb.omask = 7, a->alpha.omask = 1;
}

int r500_prog_colour(uint32_t *w)
{
    r500_alu a;
    out_mad(&a, 0, 0, 0);
    r500_alu_words(&a, w);
    return 1;
}

int r500_prog_texture(uint32_t *w, int ct, int modulate)
{
    r500_alu a;
    r500_tex_words(0, ct, ct, 0, 1, w);
    out_mad(&a, modulate ? 0 : ct, ct, modulate);
    r500_alu_words(&a, w + 6);
    return 2;
}

/* ---- R5-4: the R300's instructions in the R500's encoding ------------------------------------------------------ */

/* An R300 ALU address (5 bits, the constant flag at bit 5) as the R500's (8 bits, the flag at bit 8) */
static uint32_t addr_of(uint32_t a) { return (a & 31u) | ((a & 32u) ? R500_ADDR_CONST : 0u); }

static uint32_t addrs3(uint32_t f, uint32_t srcp)
{
    return (addr_of(f & 63u) << R500_ADDR0_SHIFT) | (addr_of(f >> 6 & 63u) << R500_ADDR1_SHIFT) |
           (addr_of(f >> 12 & 63u) << R500_ADDR2_SHIFT) | (srcp << R500_SRCP_OP_SHIFT);
}

/* An RGB argument selector (Mesa's R300_ALU_ARGC_*) */
static r500_arg rgb_sel(uint32_t s, uint32_t mod)
{
    static const uint8_t comp[4][3] = { { R500_SW_R, R500_SW_G, R500_SW_B }, { R500_SW_R, R500_SW_R, R500_SW_R },
                                        { R500_SW_G, R500_SW_G, R500_SW_G }, { R500_SW_B, R500_SW_B, R500_SW_B } };
    r500_arg x;
    if (s < 12)                                     /* SRCn C_XYZ, C_XXX, C_YYY, C_ZZZ */
        x = r500_rgb_sw((int)(s / 4), comp[s % 4][0], comp[s % 4][1], comp[s % 4][2]);
    else if (s < 15)                                /* SRCn A */
        x = r500_alpha((int)(s - 12), R500_SW_A);
    else if (s < 19)                                /* SRCP XYZ, XXX, YYY, ZZZ */
        x = r500_rgb_sw(3, comp[s - 15][0], comp[s - 15][1], comp[s - 15][2]);
    else if (s == 19)                               /* SRCP WWW */
        x = r500_alpha(3, R500_SW_A);
    else if (s < 23)                                /* ZERO, ONE, HALF */
        x = r500_const_arg(s == 20 ? R500_SW_0 : s == 21 ? R500_SW_1 : R500_SW_HALF);
    else if (s < 26)                                /* SRCn C_YZX */
        x = r500_rgb_sw((int)(s - 23), R500_SW_G, R500_SW_B, R500_SW_R);
    else if (s < 29)                                /* SRCn C_ZXY */
        x = r500_rgb_sw((int)(s - 26), R500_SW_B, R500_SW_R, R500_SW_G);
    else                                            /* SRCn CA_WZY */
        x = r500_rgb_sw((int)(s - 29), R500_SW_A, R500_SW_B, R500_SW_G);
    x.mod = (uint8_t)mod;
    return x;
}

/* An alpha argument selector (Mesa's R300_ALU_ARGA_*) */
static r500_arg alpha_sel(uint32_t s, uint32_t mod)
{
    r500_arg x;
    if (s < 9)                                      /* SRCn C_X, C_Y, C_Z */
        x = r500_alpha((int)(s / 3), (int)(s % 3));
    else if (s < 12)                                /* SRCn A */
        x = r500_alpha((int)(s - 9), R500_SW_A);
    else if (s < 16)                                /* SRCP X, Y, Z, W */
        x = r500_alpha(3, s == 15 ? R500_SW_A : (int)(s - 12));
    else                                            /* ZERO, ONE, HALF */
        x = r500_const_arg(s == 16 ? R500_SW_0 : s == 17 ? R500_SW_1 : R500_SW_HALF);
    x.mod = (uint8_t)mod;
    return x;
}

void r500_from_r300(uint32_t ra, uint32_t ri, uint32_t aa, uint32_t ai, uint32_t w[6])
{
    /* (the R300's instruction words: selector A 4:0, its modifier 6:5, B 11:7 and 13:12, C 18:14 and 20:19, the
     * presubtract 22:21, the operation 26:23, the output modifier 29:27, the clamp 30; the addresses' destination
     * 22:18, the RGB write mask 25:23 and output mask 28:26, the alpha's 23 and 24) */
    const r500_arg rA = rgb_sel(ri & 31u, ri >> 5 & 3u), rB = rgb_sel(ri >> 7 & 31u, ri >> 12 & 3u);
    const r500_arg rC = rgb_sel(ri >> 14 & 31u, ri >> 19 & 3u);
    const r500_arg aA = alpha_sel(ai & 31u, ai >> 5 & 3u), aB = alpha_sel(ai >> 7 & 31u, ai >> 12 & 3u);
    const r500_arg aC = alpha_sel(ai >> 14 & 31u, ai >> 19 & 3u);
    const uint32_t romask = ra >> 26 & 7u, aomask = aa >> 24 & 1u, depth = aa >> 27 & 1u;
    w[0] = ((romask || aomask || depth) ? R500_INST_TYPE_OUT : R500_INST_TYPE_ALU) |
           ((ra >> 23 & 7u) << R500_INST_RGB_WMASK_SHIFT) | ((aa >> 23 & 1u) ? R500_INST_ALPHA_WMASK : 0u) |
           (romask << R500_INST_RGB_OMASK_SHIFT) | (aomask ? R500_INST_ALPHA_OMASK : 0u) |
           ((ri >> 30 & 1u) ? R500_INST_RGB_CLAMP : 0u) | ((ai >> 30 & 1u) ? R500_INST_ALPHA_CLAMP : 0u);
    w[1] = addrs3(ra, ri >> 21 & 3u);
    w[2] = addrs3(aa, ai >> 21 & 3u);
    w[3] = ((uint32_t)rA.sel << R500_ALU_RGB_SEL_A_SHIFT) | (sw3(&rA) << R500_ALU_RGB_SWIZ_A_SHIFT) |
           ((uint32_t)rA.mod << R500_ALU_RGB_MOD_A_SHIFT) | ((uint32_t)rB.sel << R500_ALU_RGB_SEL_B_SHIFT) |
           (sw3(&rB) << R500_ALU_RGB_SWIZ_B_SHIFT) | ((uint32_t)rB.mod << R500_ALU_RGB_MOD_B_SHIFT) |
           ((ri >> 27 & 7u) << R500_ALU_RGB_OMOD_SHIFT) | R500_ALU_RGB_TARGET(0);
    w[4] = (ai >> 23 & 15u) | R500_ALPHA_ADDRD(aa >> 18 & 31u) | ((uint32_t)aA.sel << R500_ALPHA_SEL_A_SHIFT) |
           ((uint32_t)aA.sw[0] << R500_ALPHA_SWIZ_A_SHIFT) | ((uint32_t)aA.mod << R500_ALPHA_MOD_A_SHIFT) |
           ((uint32_t)aB.sel << R500_ALPHA_SEL_B_SHIFT) | ((uint32_t)aB.sw[0] << R500_ALPHA_SWIZ_B_SHIFT) |
           ((uint32_t)aB.mod << R500_ALPHA_MOD_B_SHIFT) | ((ai >> 27 & 7u) << R500_ALPHA_OMOD_SHIFT) |
           R500_ALPHA_TARGET(0) | (depth ? 1u << 31 : 0u);     /* (D8: the R300's DSTA_DEPTH: R500_ALPHA_W_OMASK) */
    w[5] = (ri >> 23 & 15u) | R500_ALU_RGBA_ADDRD(ra >> 18 & 31u) | ((uint32_t)rC.sel << R500_ALU_RGBA_SEL_C_SHIFT) |
           (sw3(&rC) << R500_ALU_RGBA_SWIZ_C_SHIFT) | ((uint32_t)rC.mod << R500_ALU_RGBA_MOD_C_SHIFT) |
           ((uint32_t)aC.sel << R500_ALU_RGBA_ALPHA_SEL_C_SHIFT) |
           ((uint32_t)aC.sw[0] << R500_ALU_RGBA_ALPHA_SWIZ_C_SHIFT) |
           ((uint32_t)aC.mod << R500_ALU_RGBA_ALPHA_MOD_C_SHIFT);
}
