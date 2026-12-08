/* nvfp.c - pir fragment programs as NV30/NV40 fragment-program words (D8): GL_ARB_fragment_program and the fixed
 * function's (progfff.c) on the FX 5200 and the GeForce 6/7. The encoding is rkfprog.c's (Mesa's nvfx_shader.h);
 * the lowering Mesa's nvfx_fragprog.c (MIT):
 * - an instruction reads at most one input (word 0's input field) and one constant (four words right after it):
 *   a second of either goes through a register first;
 * - IR temps are R2 up; R0's low half H0 is the colour output, R1.z the depth (FP_CONTROL 0xe); scratch registers
 *   above the temps, reused instruction to instruction; fragment.fogcoord's w is 0 from the chip (GL: 1) and
 *   fragment.position's y runs down (GL's up): each made once into a register at the start;
 * - KIL and CMP by the condition register (a MOV updating it, then KIL or MOVs tested LT/GE);
 * - the NV40 has no LRP, POW, RSQ or LIT (two MADs; LG2, MUL, EX2; LG2, MUL by -0.5, EX2; Mesa's LITEX2 form);
 * - no destination scale (the NV30 ignores it: rkfprog.c), so RSQ's halving is a MUL;
 * - swizzle selectors 0 and 1 (SWZ) and per-component negation go through a register and literal constants.
 * Constants from the program's table are left zero with a record (k_off, k_idx): tnt2_nvfp_fill writes them, per
 * draw, into the words the chip is given. */
#include "tnt2/nvfp.h"
#include <string.h>

enum {
    OP_NOP = 0x00, OP_MOV = 0x01, OP_MUL = 0x02, OP_ADD = 0x03, OP_MAD = 0x04, OP_DP3 = 0x05, OP_DP4 = 0x06,
    OP_DST = 0x07, OP_MIN = 0x08, OP_MAX = 0x09, OP_SLT = 0x0A, OP_SGE = 0x0B, OP_FRC = 0x10, OP_FLR = 0x11,
    OP_KIL = 0x12, OP_TEX = 0x17, OP_TXP = 0x18, OP_RCP = 0x1A, OP_RSQ30 = 0x1B, OP_EX2 = 0x1C, OP_LG2 = 0x1D,
    OP_LIT30 = 0x1E, OP_LRP30 = 0x1F, OP_COS = 0x22, OP_SIN = 0x23, OP_POW30 = 0x26, OP_TXB = 0x31,
    OP_LITEX2_40 = 0x3C
};
enum { C_TR = 7, C_LT = 1, C_GE = 6 };  /* conditions (NVFX_COND_*) */
enum { S_TEMP = 0, S_INPUT = 1, S_CONST = 2, S_NONE = 3 };
enum { K_TABLE, K_LIT, K_HEIGHT };

typedef struct {
    int type, idx;                      /* temp: the register; input: its number; const: see kind */
    unsigned swz;                       /* 2 bits a component, x's lowest */
    int neg, abs;
    int kind;                           /* const: K_TABLE (idx the table's), K_LIT (lit), K_HEIGHT */
    float lit[4];
} ns;

typedef struct {
    tnt2_nvfp *o;
    int nv40, bad;
    int persist;                        /* the first register past the temps and the start's (fog, position) */
    int scratch;                        /* the next scratch register this instruction */
    int maxreg;
    int fog_reg, wpos_reg;              /* -1: not used */
} cc;

static uint32_t f2u(float f) { union { float f; uint32_t u; } c; c.f = f; return c.u; }

static ns NONE(void) { ns s; memset(&s, 0, sizeof s); s.type = S_NONE, s.swz = 0xE4u; return s; }
static ns R(int r) { ns s = NONE(); s.type = S_TEMP, s.idx = r; return s; }
static ns LIT4(float x, float y, float z, float w)
{
    ns s = NONE();
    s.type = S_CONST, s.kind = K_LIT, s.lit[0] = x, s.lit[1] = y, s.lit[2] = z, s.lit[3] = w;
    return s;
}
static ns SW(ns s, int x, int y, int z, int w)      /* swizzled again: selectors of s's own */
{
    const unsigned o = s.swz;
    s.swz = (o >> (2 * x) & 3u) | (o >> (2 * y) & 3u) << 2 | (o >> (2 * z) & 3u) << 4 | (o >> (2 * w) & 3u) << 6;
    return s;
}
static ns REP(ns s, int c) { return SW(s, c, c, c, c); }
static ns NEG(ns s) { s.neg ^= 1; return s; }

static int scratch(cc *c)
{
    const int r = c->scratch++;
    if (r >= 64)
        c->bad = 1;
    if (r > c->maxreg)
        c->maxreg = r;
    return r < 64 ? r : 2;
}

static int same_const(const ns *a, const ns *b)
{
    if (a->kind != b->kind)
        return 0;
    if (a->kind == K_LIT)
        return !memcmp(a->lit, b->lit, sizeof a->lit);
    return a->kind == K_HEIGHT || a->idx == b->idx;
}

static uint32_t src_word(const ns *s)
{
    uint32_t w = (uint32_t)(s->type == S_NONE ? S_INPUT : s->type) | (s->swz & 0xFFu) << 9 | (s->neg ? 1u << 17 : 0u);
    if (s->type == S_TEMP)
        w |= (uint32_t)s->idx << 2;
    return w;
}

/* One instruction, as it is: dst -1 H0, -2 none (condition only), else the register; the sources already obey the
 * one-input, one-constant rule */
static void put(cc *c, int op, int dst, unsigned mask, int sat, int cc_update, int cond, int unit, ns a, ns b, ns s2)
{
    tnt2_nvfp *o = c->o;
    const ns *src[3];
    uint32_t *w;
    int i, input = -1, k = -1;
    src[0] = &a, src[1] = &b, src[2] = &s2;
    if (o->n + 12 > TNT2_NVFP_WORDS) {
        c->bad = 1;
        return;
    }
    w = o->w + o->n;
    for (i = 0; i < 3; i++) {
        if (src[i]->type == S_INPUT) {
            if (input >= 0 && input != src[i]->idx)
                c->bad = 1;
            input = src[i]->idx;
        } else if (src[i]->type == S_CONST) {
            if (k >= 0 && !same_const(src[k], src[i]))
                c->bad = 1;
            k = i;
        } else if (src[i]->type == S_TEMP && src[i]->idx > c->maxreg)
            c->maxreg = src[i]->idx;
    }
    if (dst >= 0 && dst > c->maxreg)
        c->maxreg = dst;
    w[0] = (uint32_t)op << 24 | (dst == -1 ? 0x80u : dst == -2 ? 1u << 30 : (uint32_t)dst << 1) | (mask & 0xFu) << 9 |
           (input >= 0 ? (uint32_t)input << 13 : 0u) | (uint32_t)(unit & 15) << 17 | (sat ? 0x80000000u : 0u) |
           (cc_update ? 1u << 8 : 0u);
    w[1] = (uint32_t)cond << 18 | 0xE4u << 21 | src_word(&a) | (a.abs ? 1u << 29 : 0u) | (b.abs ? 1u << 30 : 0u) |
           (s2.abs ? 1u << 31 : 0u);
    w[2] = src_word(&b);
    w[3] = src_word(&s2);
    o->n += 4;
    o->insns++;
    if (k >= 0) {
        const ns *ks = src[k];
        if (ks->kind == K_LIT)
            for (i = 0; i < 4; i++)
                o->w[o->n + i] = f2u(ks->lit[i]);
        else {
            memset(o->w + o->n, 0, 4 * sizeof(uint32_t));
            if (o->nk >= TNT2_NVFP_KMAX)
                c->bad = 1;
            else {
                o->k_off[o->nk] = (uint16_t)o->n;
                o->k_idx[o->nk] = (uint16_t)(ks->kind == K_HEIGHT ? TNT2_NVFP_K_HEIGHT : (unsigned)ks->idx);
                o->nk++;
            }
        }
        o->n += 4;
    }
    if (op == OP_KIL)
        o->control |= 0x80u;
    if (op == OP_TEX || op == OP_TXP || op == OP_TXB)
        o->tex_units |= 1u << (unit & 15);
}

/* An instruction whose sources may break the rule: a second input or constant moved to a scratch register first;
 * cond the condition it is written under */
static void emitc(cc *c, int op, int dst, unsigned mask, int sat, int cond, int unit, ns a, ns b, ns s2)
{
    ns *src[3];
    int i, input = -1, k = -1;
    src[0] = &a, src[1] = &b, src[2] = &s2;
    for (i = 0; i < 3; i++) {
        ns *s = src[i];
        if (s->type == S_INPUT) {
            if (input < 0 || input == s->idx) {
                input = s->idx;
                continue;
            }
        } else if (s->type == S_CONST) {
            if (k < 0 || same_const(src[k], s)) {
                if (k < 0) k = i;
                continue;
            }
        } else
            continue;
        {                                           /* (moved as it is read: swizzle and negation kept after) */
            const int r = scratch(c);
            ns m = *s, t = R(r);
            m.swz = 0xE4u, m.neg = 0, m.abs = 0;
            put(c, OP_MOV, r, 15u, 0, 0, C_TR, 0, m, NONE(), NONE());
            t.swz = s->swz, t.neg = s->neg, t.abs = s->abs;
            *s = t;
        }
    }
    put(c, op, dst, mask, sat, 0, cond, unit, a, b, s2);
}

static void emit(cc *c, int op, int dst, unsigned mask, int sat, int unit, ns a, ns b, ns s2)
{
    emitc(c, op, dst, mask, sat, C_TR, unit, a, b, s2);
}

/* A pir source as the chip reads it; 0/1 selectors and per-component negation through a scratch register */
static ns source(cc *c, pir_src p)
{
    ns s = NONE();
    int i, special = 0, negs = 0;
    switch (p.file) {
    case PIR_TEMP: s.type = S_TEMP, s.idx = 2 + p.index; break;
    case PIR_CONST: s.type = S_CONST, s.kind = K_TABLE, s.idx = p.index; break;
    case PIR_INPUT:
        if (p.index == PIR_FI_FOGC && c->fog_reg >= 0)
            s = R(c->fog_reg);
        else if (p.index == PIR_FI_WPOS && c->wpos_reg >= 0)
            s = R(c->wpos_reg);
        else
            s.type = S_INPUT, s.idx = p.index == PIR_FI_COL0 ? 1 : p.index == PIR_FI_COL1 ? 2 : p.index == PIR_FI_FOGC ? 3
                                       : p.index == PIR_FI_WPOS ? 0 : 4 + (p.index - PIR_FI_TEX0);
        break;
    default: return s;
    }
    s.swz = 0;
    for (i = 0; i < 4; i++) {
        const unsigned sel = p.swz >> (4 * i) & 15u;
        if (sel > PIR_W)
            special = 1;
        s.swz |= (sel > PIR_W ? (unsigned)i : sel) << (2 * i);
        if (p.neg >> i & 1u)
            negs++;
    }
    if (!special && (negs == 0 || negs == 4)) {
        s.neg = negs == 4;
        return s;
    }
    {
        const int r = scratch(c);
        float lit[4], sign[4];
        unsigned m01 = 0;
        for (i = 0; i < 4; i++) {
            const unsigned sel = p.swz >> (4 * i) & 15u;
            lit[i] = sel == PIR_ONE ? 1.0f : 0.0f;
            if (sel > PIR_W)
                m01 |= 1u << i;
            sign[i] = p.neg >> i & 1u ? -1.0f : 1.0f;
        }
        if (m01 != 15u)
            emit(c, OP_MOV, r, 15u & ~m01, 0, 0, s, NONE(), NONE());
        if (m01)
            put(c, OP_MOV, r, m01, 0, 0, C_TR, 0, LIT4(lit[0], lit[1], lit[2], lit[3]), NONE(), NONE());
        if (negs)
            put(c, OP_MUL, r, 15u, 0, 0, C_TR, 0, R(r), LIT4(sign[0], sign[1], sign[2], sign[3]), NONE());
        return R(r);
    }
}

/* The destination: the register (-1 H0, the colour; 1 the depth's R1) and its mask */
static int dest(cc *c, pir_dst d, unsigned *mask)
{
    *mask = d.mask & 15u;
    if (d.file == PIR_OUTPUT) {
        if (d.index == PIR_FO_DEPTH) {
            c->o->control |= 0xEu;
            *mask &= 4u;                        /* (result.depth.z only) */
            return 1;
        }
        return -1;
    }
    return 2 + d.index;
}

int tnt2_nvfp_compile(const pir_prog *p, int nv40, tnt2_nvfp *o)
{
    cc c;
    int i;
    memset(o, 0, sizeof *o);
    memset(&c, 0, sizeof c);
    c.o = o, c.nv40 = nv40, c.maxreg = 1;
    c.persist = 2 + p->ntemps;
    c.fog_reg = c.wpos_reg = -1;
    c.scratch = c.persist;
    if (p->inputs >> PIR_FI_FOGC & 1u) {        /* (GL's fogcoord.w 1; the chip's 0) */
        c.fog_reg = scratch(&c);
        put(&c, OP_ADD, c.fog_reg, 15u, 0, 0, C_TR, 0, (ns){ S_INPUT, 3, 0xE4u, 0, 0, 0, { 0 } },
            LIT4(0, 0, 0, 1), NONE());
    }
    if (p->inputs >> PIR_FI_WPOS & 1u) {        /* (GL's y up from the bottom: (x, H - y, z, w)) */
        ns h = NONE();
        h.type = S_CONST, h.kind = K_HEIGHT;
        c.wpos_reg = scratch(&c);
        put(&c, OP_MAD, c.wpos_reg, 15u, 0, 0, C_TR, 0, (ns){ S_INPUT, 0, 0xE4u, 0, 0, 0, { 0 } }, SW(h, 0, 1, 0, 0),
            SW(h, 3, 2, 3, 3));
    }
    c.persist = c.scratch;
    for (i = 0; i < p->n; i++) {
        const pir_inst *in = &p->ins[i];
        unsigned m;
        int d, sat = in->sat;
        ns a, b, s2;
        c.scratch = c.persist;
        if (in->op == PIR_NOP)
            continue;
        d = in->op == PIR_KIL ? -2 : dest(&c, in->d, &m);
        if (in->op == PIR_KIL)
            m = 0;
        a = source(&c, in->s[0]);
        b = pir_op_srcs(in->op) > 1 ? source(&c, in->s[1]) : NONE();
        s2 = pir_op_srcs(in->op) > 2 ? source(&c, in->s[2]) : NONE();
        if (pir_op_scalar(in->op))
            a = REP(a, 0), b = b.type == S_NONE ? b : REP(b, 0);
        switch (in->op) {
        case PIR_ABS: a.abs = 1, a.neg = 0; emit(&c, OP_MOV, d, m, sat, 0, a, NONE(), NONE()); break;
        case PIR_ADD: emit(&c, OP_ADD, d, m, sat, 0, a, b, NONE()); break;
        case PIR_SUB: emit(&c, OP_ADD, d, m, sat, 0, a, NEG(b), NONE()); break;
        case PIR_MUL: emit(&c, OP_MUL, d, m, sat, 0, a, b, NONE()); break;
        case PIR_MAD: emit(&c, OP_MAD, d, m, sat, 0, a, b, s2); break;
        case PIR_DP3: emit(&c, OP_DP3, d, m, sat, 0, a, b, NONE()); break;
        case PIR_DP4: emit(&c, OP_DP4, d, m, sat, 0, a, b, NONE()); break;
        case PIR_DPH: {                         /* a.xyz . b.xyz + b.w */
            const int t = scratch(&c);
            emit(&c, OP_DP3, t, 1u, 0, 0, a, b, NONE());
            emit(&c, OP_ADD, d, m, sat, 0, REP(R(t), 0), REP(b, 3), NONE());
            break;
        }
        case PIR_DST: emit(&c, OP_DST, d, m, sat, 0, a, b, NONE()); break;
        case PIR_MIN: emit(&c, OP_MIN, d, m, sat, 0, a, b, NONE()); break;
        case PIR_MAX: emit(&c, OP_MAX, d, m, sat, 0, a, b, NONE()); break;
        case PIR_SLT: emit(&c, OP_SLT, d, m, sat, 0, a, b, NONE()); break;
        case PIR_SGE: emit(&c, OP_SGE, d, m, sat, 0, a, b, NONE()); break;
        case PIR_FLR: emit(&c, OP_FLR, d, m, sat, 0, a, NONE(), NONE()); break;
        case PIR_FRC: emit(&c, OP_FRC, d, m, sat, 0, a, NONE(), NONE()); break;
        case PIR_MOV: emit(&c, OP_MOV, d, m, sat, 0, a, NONE(), NONE()); break;
        case PIR_EX2: emit(&c, OP_EX2, d, m, sat, 0, a, NONE(), NONE()); break;
        case PIR_LG2: a.abs = 1, a.neg = 0; emit(&c, OP_LG2, d, m, sat, 0, a, NONE(), NONE()); break;   /* (ARB: |x|) */
        case PIR_RCP: emit(&c, OP_RCP, d, m, sat, 0, a, NONE(), NONE()); break;
        case PIR_COS: emit(&c, OP_COS, d, m, sat, 0, a, NONE(), NONE()); break;
        case PIR_SIN: emit(&c, OP_SIN, d, m, sat, 0, a, NONE(), NONE()); break;
        case PIR_SCS:                           /* x: cos, y: sin; when d is a's register, the half a doesn't read first */
            if (a.type == S_TEMP && a.idx == d && (a.swz & 3u) == 0) {
                if (m & 2u) emit(&c, OP_SIN, d, 2u, sat, 0, a, NONE(), NONE());
                if (m & 1u) emit(&c, OP_COS, d, 1u, sat, 0, a, NONE(), NONE());
            } else {
                if (m & 1u) emit(&c, OP_COS, d, 1u, sat, 0, a, NONE(), NONE());
                if (m & 2u) emit(&c, OP_SIN, d, 2u, sat, 0, a, NONE(), NONE());
            }
            break;
        case PIR_RSQ:
            a.abs = 1, a.neg = 0;
            if (!c.nv40)
                emit(&c, OP_RSQ30, d, m, sat, 0, a, NONE(), NONE());
            else {                              /* 2^(-log2|x| / 2) */
                const int t = scratch(&c);
                emit(&c, OP_LG2, t, 1u, 0, 0, a, NONE(), NONE());
                put(&c, OP_MUL, t, 1u, 0, 0, C_TR, 0, REP(R(t), 0), LIT4(-0.5f, -0.5f, -0.5f, -0.5f), NONE());
                emit(&c, OP_EX2, d, m, sat, 0, REP(R(t), 0), NONE(), NONE());
            }
            break;
        case PIR_POW:
            if (!c.nv40)
                emit(&c, OP_POW30, d, m, sat, 0, a, b, NONE());
            else {
                const int t = scratch(&c);
                emit(&c, OP_LG2, t, 1u, 0, 0, a, NONE(), NONE());
                emit(&c, OP_MUL, t, 1u, 0, 0, REP(R(t), 0), b, NONE());
                emit(&c, OP_EX2, d, m, sat, 0, REP(R(t), 0), NONE(), NONE());
            }
            break;
        case PIR_LIT:
            if (!c.nv40)
                emit(&c, OP_LIT30, d, m, sat, 0, a, NONE(), NONE());
            else {                              /* (Mesa's: FLT_MIN keeps log2 finite, so 0^0 is 1) */
                const int t = scratch(&c);
                emit(&c, OP_MAX, t, 2u | 8u, 0, 0, SW(a, 0, 0, 0, 1), SW(LIT4(0.0f, 1.17549435e-38f, 0.0f, 0.0f), 0, 0, 1, 1),
                     NONE());                   /* (t.y = max(x, 0), t.w = max(y, FLT_MIN)) */
                put(&c, OP_LG2, t, 8u, 0, 0, C_TR, 0, REP(R(t), 3), NONE(), NONE());
                emit(&c, OP_MUL, t, 8u, 0, 0, REP(R(t), 3), REP(a, 3), NONE());
                put(&c, OP_LITEX2_40, d, m, sat, 0, C_TR, 0, SW(R(t), 1, 1, 3, 3), NONE(), NONE());
            }
            break;
        case PIR_LRP:
            if (!c.nv40)
                emit(&c, OP_LRP30, d, m, sat, 0, a, b, s2);
            else {                              /* t = c - a c; d = a b + t */
                const int t = scratch(&c);
                emit(&c, OP_MAD, t, m, 0, 0, NEG(a), s2, s2);
                emit(&c, OP_MAD, d, m, sat, 0, a, b, R(t));
            }
            break;
        case PIR_XPD: {                         /* a.yzx b.zxy - a.zxy b.yzx */
            const int t = scratch(&c);
            emit(&c, OP_MUL, t, 7u, 0, 0, SW(a, 2, 0, 1, 3), SW(b, 1, 2, 0, 3), NONE());
            emit(&c, OP_MAD, d, m & 7u, sat, 0, SW(a, 1, 2, 0, 3), SW(b, 2, 0, 1, 3), NEG(R(t)));
            if (m & 8u)                         /* (w undefined in ARB; 1, as pir_eval gives) */
                put(&c, OP_MOV, d, 8u, sat, 0, C_TR, 0, LIT4(1, 1, 1, 1), NONE(), NONE());
            break;
        }
        case PIR_CMP: {                         /* a < 0 ? b : c, component by component */
            ns bb = b, a1 = a;
            if (d >= 0 && bb.type == S_TEMP && bb.idx == d && bb.swz != 0xE4u) {
                const int t = scratch(&c);      /* (b read after d's GE half is written) */
                emit(&c, OP_MOV, t, 15u, 0, 0, bb, NONE(), NONE());
                bb = R(t);
            }
            put(&c, OP_MOV, -2, m, 0, 1, C_TR, 0, a1, NONE(), NONE());     /* (the condition from a) */
            emitc(&c, OP_MOV, d, m, sat, C_GE, 0, s2, NONE(), NONE());
            emitc(&c, OP_MOV, d, m, sat, C_LT, 0, bb, NONE(), NONE());
            break;
        }
        case PIR_KIL: {                         /* any component below 0: the fragment gone */
            ns a1 = a;
            if (a1.type == S_CONST) {
                const int t = scratch(&c);
                emit(&c, OP_MOV, t, 15u, 0, 0, a1, NONE(), NONE());
                a1 = R(t);
            }
            put(&c, OP_MOV, -2, 15u, 0, 1, C_TR, 0, a1, NONE(), NONE());
            put(&c, OP_KIL, -2, 0u, 0, 0, C_LT, 0, NONE(), NONE(), NONE());
            break;
        }
        case PIR_TEX: case PIR_TXB: case PIR_TXP:
            emit(&c, in->op == PIR_TEX ? OP_TEX : in->op == PIR_TXB ? OP_TXB : OP_TXP, d, m, sat, in->unit, a, NONE(),
                 NONE());
            break;
        default:
            c.bad = 1;                          /* (ARL, EXP, LOG: vertex programs' only) */
            break;
        }
    }
    if (!o->insns)
        put(&c, OP_NOP, -2, 0u, 0, 0, C_TR, 0, NONE(), NONE(), NONE());
    {                                           /* the end bit on the last instruction, then Mesa's closing one */
        int at = 0, last = 0;
        while (at < o->n) {
            const uint32_t *w = o->w + at;
            const int has_k = (w[1] & 3u) == S_CONST || (w[2] & 3u) == S_CONST || (w[3] & 3u) == S_CONST;
            last = at;
            at += has_k ? 8 : 4;
        }
        o->w[last] |= 1u;
        if (o->n + 4 > TNT2_NVFP_WORDS)
            c.bad = 1;
        else {
            o->w[o->n] = 1, o->w[o->n + 1] = 0, o->w[o->n + 2] = 0, o->w[o->n + 3] = 0;
            o->n += 4;
        }
    }
    o->regs = c.maxreg + 1;
    if (c.bad || o->regs > 32 || o->insns > (nv40 ? 4096 : 1024))
        return -1;
    return 0;
}

void tnt2_nvfp_fill(tnt2_nvfp *o, const float (*k)[4], float height)
{
    int i, j;
    for (i = 0; i < o->nk; i++) {
        uint32_t *w = o->w + o->k_off[i];
        if (o->k_idx[i] == TNT2_NVFP_K_HEIGHT) {
            w[0] = f2u(1.0f), w[1] = f2u(-1.0f), w[2] = f2u(height), w[3] = f2u(0.0f);
        } else
            for (j = 0; j < 4; j++)
                w[j] = f2u(k[o->k_idx[i]][j]);
    }
}
