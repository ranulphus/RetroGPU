/* nv40vp.c - a pir vertex program as NV40 vertex program words (nv40vp.h). Field positions from Mesa 20.3.5's
 * nv40_vertprog.h; the order of operations and the operands each opcode takes from its nvfx_vertprog.c (MIT). */
#include "nvidia/nv40vp.h"
#include <string.h>

/* (word 0: the condition TR with an identity swizzle, as Mesa's arith(); a source no opcode reads: an input with an
 * identity swizzle, 0x1B02, as Mesa's `none`) */
#define W0_COND_TR ((7u << 10) | (0x1Bu << 2))
#define SRC_NONE 0x1B02u
#define VEC_RESULT (1u << 30)
#define SATURATE (1u << 26)
#define INDEX_CONST (1u << 1)
static unsigned arl_var;                /* (D10b: nv40_vp_arl_variant's probe; 0 the default) */

enum { HS_NONE, HS_TEMP, HS_INPUT, HS_CONST };

typedef struct {
    int kind, index, rel, abs, neg;
    uint8_t swz[4];                     /* x..w only */
} hsrc;

typedef struct {
    nv40_vp *v;
    const pir_prog *p;
    int base, scratch0, scratch, nk;
    int nv30;                           /* the NV30 family's words (nv30_vp_compile) */
    int tshift;                         /* (1 with ARL: the program's temps from 1, temp 0 ARL's destination) */
    const char *err;
} cc;

static void fail(cc *c, const char *why) { if (!c->err) c->err = why; }

static unsigned hwmask(unsigned m)      /* (pir: bit 0 x; the NV40's: x the high bit) */
{
    return ((m & 1u) << 3) | ((m & 2u) << 1) | ((m & 4u) >> 1) | ((m & 8u) >> 3);
}

static uint32_t src_word(cc *c, const hsrc *s, uint32_t w[4], int pos)
{
    uint32_t sr;
    if (s->kind == HS_NONE)
        return SRC_NONE;
    sr = ((uint32_t)s->swz[0] << 14) | ((uint32_t)s->swz[1] << 12) | ((uint32_t)s->swz[2] << 10) |
         ((uint32_t)s->swz[3] << 8) | (s->neg ? 1u << 16 : 0u);
    switch (s->kind) {
    case HS_TEMP:
        if (s->index < 0 || s->index >= NV40VP_TEMPS)
            fail(c, "a temp out of range");
        sr |= 1u | ((uint32_t)(s->index & 31) << 2);
        break;
    case HS_INPUT:
        sr |= 2u;
        w[1] |= (uint32_t)(s->index & 15) << 8;
        c->v->attrib_en |= 1u << (s->index & 15);
        break;
    default:
        sr |= 3u;
        if (s->index < 0 || s->index >= 468)
            fail(c, "a constant out of range");
        w[1] |= (uint32_t)(s->index & 0x1FF) << 12;
        if (s->rel) {
            w[3] |= INDEX_CONST;        /* (relative to A0.x: ADDR_SWZ 0, ADDR_REG_SELECT 0) */
            if (arl_var & 4u)
                w[3] |= 1u << 12;       /* (D10b's probe: Mesa's commented SCA_RESULT) */
        }
        break;
    }
    if (s->abs)
        w[0] |= 1u << (21 + pos);
    return sr;
}

/* A source in the NV30's 15 bits (Mesa's NV30_VP_SRC_*): type 0-1, temp 2-5, swizzle w 6-7 .. x 12-13, negation 14;
 * the input's number in word 1 (9-12), the constant's too (14-21) */
static uint32_t src30(cc *c, const hsrc *s, uint32_t w[4])
{
    uint32_t sr;
    if (s->kind == HS_NONE)
        return 0x6C2u;                  /* (Mesa's `none`: an input, x y z w) */
    sr = ((uint32_t)s->swz[0] << 12) | ((uint32_t)s->swz[1] << 10) | ((uint32_t)s->swz[2] << 8) |
         ((uint32_t)s->swz[3] << 6) | (s->neg ? 1u << 14 : 0u);
    if (s->abs)
        fail(c, "an abs bit on the NV30");      /* (never: MAX(a, -a) made first) */
    switch (s->kind) {
    case HS_TEMP:
        if (s->index < 0 || s->index >= NV30VP_TEMPS)
            fail(c, "a temp out of range");
        sr |= 1u | ((uint32_t)(s->index & 15) << 2);
        break;
    case HS_INPUT:
        sr |= 2u;
        w[1] |= (uint32_t)(s->index & 15) << 9;
        c->v->attrib_en |= 1u << (s->index & 15);
        break;
    default:
        sr |= 3u;
        if (s->index < 0 || s->index > 255)
            fail(c, "a constant out of range");
        w[1] |= (uint32_t)(s->index & 0xFF) << 14;
        if (s->rel)
            w[3] |= INDEX_CONST;
        break;
    }
    return sr;
}

/* One NV30 instruction (Mesa's nvfx_vp_emit and emit_dst for !is_nv4x) */
static void emit30(cc *c, uint32_t *w, int slot, int op, int dst_kind, int dst_index, unsigned mask, const hsrc *s0,
                   const hsrc *s1, const hsrc *s2)
{
    uint32_t sr;
    w[0] = (7u << 11) | (0x1Bu << 3), w[1] = 0, w[2] = 0, w[3] = 0;   /* (the condition TR, x y z w) */
    if (slot == 0)
        w[1] |= (uint32_t)op << 23;
    else
        w[0] |= (uint32_t)(op >> 4) & 1u, w[1] |= (uint32_t)(op & 15) << 28;
    if (dst_kind == HS_TEMP) {
        if (dst_index < 0 || dst_index >= NV30VP_TEMPS)
            fail(c, "a temp out of range");
        w[0] |= (uint32_t)(dst_index & 15) << 16;
        w[3] |= hwmask(mask) << (slot ? 24 : 20);
    } else if (dst_kind == HS_NONE) {   /* (ARL, A0 its own result: the temp field's "none"; D10b's probe, bit 1: envytools'
                                         * 5-bit field's true none, 0x1F: 15 is a real temp on the NV30) */
        w[0] |= ((arl_var & 2u) ? 0x1Fu : 15u) << 16;
        w[3] |= hwmask(mask) << (slot ? 24 : 20);
    } else                              /* (an output: VEC_RESULT and the temp field's "none", Mesa's 0x800) */
        w[0] |= 0x1Fu << 16, w[3] |= (uint32_t)dst_index << 2 | 0x800u | hwmask(mask) << (slot ? 16 : 12);
    sr = src30(c, s0, w);
    w[1] |= (sr & 0x7FC0u) >> 6, w[2] |= (sr & 0x3Fu) << 26;
    sr = src30(c, s1, w);
    w[2] |= sr << 11;
    sr = src30(c, s2, w);
    w[2] |= (sr & 0x7FF0u) >> 4, w[3] |= (sr & 0xFu) << 28;
}

/* One instruction: slot 0 the vector unit, 1 the scalar; dst_kind HS_TEMP (index), or -1 an output (index the
 * NV40's DEST), or HS_NONE (ARL) */
static void emit(cc *c, int slot, int op, int sat, int dst_kind, int dst_index, unsigned mask, const hsrc *s0,
                 const hsrc *s1, const hsrc *s2)
{
    static const hsrc none = { HS_NONE, 0, 0, 0, 0, { 0, 1, 2, 3 } };
    uint32_t *w, sr;
    if (c->v->n >= (c->nv30 ? NV30VP_MAX_INST : NV40VP_MAX_INST)) {
        fail(c, "too many instructions");
        return;
    }
    w = c->v->w + 4 * c->v->n++;
    if (c->nv30) {
        if (sat)
            fail(c, "saturate on the NV30");    /* (never: one() clamps by MAX and MIN) */
        emit30(c, w, slot, op, dst_kind, dst_index, mask, s0 ? s0 : &none, s1 ? s1 : &none, s2 ? s2 : &none);
        return;
    }
    w[0] = W0_COND_TR | (sat ? SATURATE : 0u), w[1] = 0, w[2] = 0, w[3] = 0;
    if (slot == 0) {
        w[1] |= (uint32_t)op << 22;
        w[3] |= 0x1Fu << 7 | hwmask(mask) << 13;          /* (no scalar destination) */
        if (dst_kind == HS_TEMP)
            w[0] |= (uint32_t)(dst_index & 63) << 15, w[3] |= 0x1Fu << 2;
        else if (dst_kind == HS_NONE)
            w[0] |= 0x3Fu << 15, w[3] |= 0x1Fu << 2;
        else
            w[0] |= VEC_RESULT | 0x3Fu << 15, w[3] |= (uint32_t)dst_index << 2;
    } else {
        w[1] |= (uint32_t)op << 27;
        w[0] |= 0x3Fu << 15;                               /* (no vector destination) */
        w[3] |= hwmask(mask) << 17;
        if (dst_kind == HS_TEMP) {
            if (dst_index > 30)
                fail(c, "the scalar unit's destination past temp 30");
            w[3] |= (uint32_t)(dst_index & 31) << 7 | 0x1Fu << 2;
        } else
            w[3] |= 1u << 12 | 0x1Fu << 7 | (uint32_t)dst_index << 2;
    }
    if (!s0) s0 = &none;
    if (!s1) s1 = &none;
    if (!s2) s2 = &none;
    sr = src_word(c, s0, w, 0);
    w[1] |= (sr >> 9) & 0xFFu, w[2] |= (sr & 0x1FFu) << 23;
    sr = src_word(c, s1, w, 1);
    w[2] |= sr << 6;
    sr = src_word(c, s2, w, 2);
    w[2] |= (sr >> 11) & 0x3Fu, w[3] |= (sr & 0x7FFu) << 21;
}

/* ---- Sources -------------------------------------------------------------------------------------------------- */

static int scratch(cc *c)
{
    const int t = c->scratch0 + c->scratch++;
    if (t >= (c->nv30 ? NV30VP_TEMPS : 31))
        fail(c, "too many temps");
    return t;
}

static int kslot(cc *c);

/* |h| in a temp, for the NV30 (no abs bits): MAX(h, -h), one register twice, then + 0: a 0's MAX with its negation
 * may be -0, and RSQ(-0) is -inf where RSQ(|0|) is +inf (the test's interpreter showed it; -0 + 0 is +0) */
static void unabs(cc *c, hsrc *h)
{
    const int t = scratch(c);
    hsrc p = *h, n = *h, r, k0;
    p.abs = n.abs = 0, p.neg = 0, n.neg = 1;
    emit(c, 0, NV40VP_VEC_MAX, 0, HS_TEMP, t, 15, &p, &n, NULL);
    memset(&r, 0, sizeof r), r.kind = HS_TEMP, r.index = t, r.swz[0] = 0, r.swz[1] = 1, r.swz[2] = 2, r.swz[3] = 3;
    memset(&k0, 0, sizeof k0), k0.kind = HS_CONST, k0.index = kslot(c);          /* (its x: 0) */
    emit(c, 0, NV40VP_VEC_ADD, 0, HS_TEMP, t, 15, &r, NULL, &k0);
    *h = r;
}

static int kslot(cc *c)                 /* (the compiler's (0, 1, -1, 0)) */
{
    if (c->v->kconst < 0)
        c->v->kconst = c->base + c->p->nconsts;
    return c->v->kconst;
}

static hsrc reg_of(cc *c, const pir_src *s)
{
    hsrc h;
    memset(&h, 0, sizeof h);
    h.swz[0] = 0, h.swz[1] = 1, h.swz[2] = 2, h.swz[3] = 3;
    switch (s->file) {
    case PIR_TEMP: h.kind = HS_TEMP, h.index = s->index + c->tshift; break;
    case PIR_INPUT:
        h.kind = HS_INPUT, h.index = s->index;
        if (s->index > 15)
            fail(c, "a generic attribute past 15");
        break;
    case PIR_CONST: h.kind = HS_CONST, h.index = c->base + s->index, h.rel = s->rel; break;
    default: h.kind = HS_NONE; break;
    }
    return h;
}

/* A pir source as a legal one: x/y/z/w and one negation, else made in a temp by masked moves, exactly (a product
 * by 0 would turn an infinity into NaN): the components as they come, those negated, those 0, 1 or -1 (from the
 * compiler's constant (0, 1, -1, 0)) */
static hsrc legal(cc *c, const pir_src *s)
{
    hsrc h = reg_of(c, s);
    int k, plain = 1;
    for (k = 0; k < 4; k++)
        if (((s->swz >> (4 * k)) & 15u) > PIR_W)
            plain = 0;
    if (s->neg != 0 && s->neg != 15)
        plain = 0;
    if (plain) {
        for (k = 0; k < 4; k++)
            h.swz[k] = (uint8_t)((s->swz >> (4 * k)) & 3u);
        h.neg = s->neg == 15;
        return h;
    } else {
        const int t = scratch(c);
        hsrc r = h, kk;
        unsigned mpos = 0, mneg = 0, mk = 0;
        memset(&kk, 0, sizeof kk), kk.kind = HS_CONST;
        for (k = 0; k < 4; k++) {
            const unsigned sel = (s->swz >> (4 * k)) & 15u, ng = s->neg >> k & 1u;
            r.swz[k] = (uint8_t)(sel <= PIR_W ? sel : 0);
            kk.swz[k] = (uint8_t)(sel == PIR_ONE ? (ng ? 2 : 1) : 0);
            if (sel > PIR_W)
                mk |= 1u << k;
            else if (ng)
                mneg |= 1u << k;
            else
                mpos |= 1u << k;
        }
        if (mpos)
            emit(c, 0, NV40VP_VEC_MOV, 0, HS_TEMP, t, mpos, &r, NULL, NULL);
        if (mneg) {
            r.neg = 1;
            emit(c, 0, NV40VP_VEC_MOV, 0, HS_TEMP, t, mneg, &r, NULL, NULL);
        }
        if (mk) {
            kk.index = kslot(c);
            emit(c, 0, NV40VP_VEC_MOV, 0, HS_TEMP, t, mk, &kk, NULL, NULL);
        }
        r.kind = HS_TEMP, r.index = t, r.rel = 0, r.neg = 0, r.abs = 0;
        for (k = 0; k < 4; k++)
            r.swz[k] = (uint8_t)k;
        return r;
    }
}

/* The instruction's sources made legal together: one input attribute and one constant at most (Mesa's: the
 * first of each kept, the others moved to temps) */
static void legal_set(cc *c, hsrc *h, int n)
{
    int i, in = -1, k = -1, krel = 0;
    for (i = 0; i < n; i++) {
        if (h[i].kind == HS_INPUT) {
            if (in < 0 || in == h[i].index)
                in = h[i].index;
            else
                goto move;
        } else if (h[i].kind == HS_CONST) {
            if (k < 0 || (k == h[i].index && krel == h[i].rel))
                k = h[i].index, krel = h[i].rel;
            else
                goto move;
        }
        continue;
    move: {
            const int t = scratch(c);
            hsrc raw = h[i];
            raw.swz[0] = 0, raw.swz[1] = 1, raw.swz[2] = 2, raw.swz[3] = 3, raw.neg = 0, raw.abs = 0;
            emit(c, 0, NV40VP_VEC_MOV, 0, HS_TEMP, t, 15, &raw, NULL, NULL);
            h[i].kind = HS_TEMP, h[i].index = t, h[i].rel = 0;
        }
    }
}

static hsrc swz4(hsrc h, int x, int y, int z, int w)
{
    const uint8_t s[4] = { h.swz[0], h.swz[1], h.swz[2], h.swz[3] };
    h.swz[0] = s[x], h.swz[1] = s[y], h.swz[2] = s[z], h.swz[3] = s[w];
    return h;
}

/* ---- Instructions --------------------------------------------------------------------------------------------- */

static int vec_op(int op)
{
    switch (op) {
    case PIR_MOV: case PIR_ABS: return NV40VP_VEC_MOV;
    case PIR_MUL: return NV40VP_VEC_MUL;
    case PIR_ADD: case PIR_SUB: return NV40VP_VEC_ADD;
    case PIR_MAD: return NV40VP_VEC_MAD;
    case PIR_DP3: return NV40VP_VEC_DP3;
    case PIR_DPH: return NV40VP_VEC_DPH;
    case PIR_DP4: return NV40VP_VEC_DP4;
    case PIR_DST: return NV40VP_VEC_DST;
    case PIR_MIN: return NV40VP_VEC_MIN;
    case PIR_MAX: return NV40VP_VEC_MAX;
    case PIR_SLT: return NV40VP_VEC_SLT;
    case PIR_SGE: return NV40VP_VEC_SGE;
    case PIR_FRC: return NV40VP_VEC_FRC;
    case PIR_FLR: return NV40VP_VEC_FLR;
    case PIR_ARL: return NV40VP_VEC_ARL;
    default: return -1;
    }
}

static int sca_op(int op)
{
    switch (op) {
    case PIR_RCP: return NV40VP_SCA_RCP;
    case PIR_RSQ: return NV40VP_SCA_RSQ;
    case PIR_EXP: return NV40VP_SCA_EXP;
    case PIR_LOG: return NV40VP_SCA_LOG;
    case PIR_LIT: return NV40VP_SCA_LIT;
    case PIR_LG2: return NV40VP_SCA_LG2;
    case PIR_EX2: return NV40VP_SCA_EX2;
    case PIR_SIN: return NV40VP_SCA_SIN;
    case PIR_COS: return NV40VP_SCA_COS;
    default: return -1;
    }
}

/* The instruction's own words into dk/di/mask with sat as given (the NV30's clamp is one()'s) */
static void body(cc *c, const pir_inst *in, hsrc *s, int dk, int di, unsigned mask, int sat)
{
    switch (in->op) {
    case PIR_NOP:
        return;
    case PIR_ABS:                       /* (|x| of -x is |x|: the hardware takes abs, then the negation) */
        if (c->nv30) {                  /* (MAX(a, -a): one register twice) */
            hsrc n = s[0];
            s[0].neg = 0, n.neg = 1;
            emit(c, 0, NV40VP_VEC_MAX, sat, dk, di, mask, &s[0], &n, NULL);
            return;
        }
        s[0].abs = 1, s[0].neg = 0;
        emit(c, 0, NV40VP_VEC_MOV, sat, dk, di, mask, &s[0], NULL, NULL);
        return;
    case PIR_MOV: case PIR_FRC: case PIR_FLR: case PIR_ARL:
        legal_set(c, s, 1);
        emit(c, 0, vec_op(in->op), sat, dk, di, in->op == PIR_ARL ? 1u : mask, &s[0], NULL, NULL);
        if (in->op == PIR_ARL && !c->err) {     /* (D10b's probe) */
            if ((arl_var & 4u) && !c->nv30)
                c->v->w[4 * (c->v->n - 1) + 3] |= 1u << 12;
            if (arl_var & 8u)
                emit(c, 0, NV40VP_VEC_NOP, 0, HS_NONE, 0, 0, NULL, NULL, NULL);
        }
        return;
    case PIR_ADD: case PIR_SUB:         /* (ADD takes its operands in sources 0 and 2) */
        if (in->op == PIR_SUB)
            s[1].neg = !s[1].neg;
        legal_set(c, s, 2);
        emit(c, 0, NV40VP_VEC_ADD, sat, dk, di, mask, &s[0], NULL, &s[1]);
        return;
    case PIR_MUL: case PIR_DP3: case PIR_DPH: case PIR_DP4: case PIR_DST: case PIR_MIN: case PIR_MAX:
    case PIR_SLT: case PIR_SGE:
        legal_set(c, s, 2);
        emit(c, 0, vec_op(in->op), sat, dk, di, mask, &s[0], &s[1], NULL);
        return;
    case PIR_MAD:
        legal_set(c, s, 3);
        emit(c, 0, NV40VP_VEC_MAD, sat, dk, di, mask, &s[0], &s[1], &s[2]);
        return;
    case PIR_XPD: {                     /* a.yzx b.zxy - a.zxy b.yzx: the second product first, into a temp */
        const int t = scratch(c);
        hsrc m[2], q;
        legal_set(c, s, 2);
        m[0] = swz4(s[0], 2, 0, 1, 3), m[1] = swz4(s[1], 1, 2, 0, 3);
        emit(c, 0, NV40VP_VEC_MUL, 0, HS_TEMP, t, 15, &m[0], &m[1], NULL);
        memset(&q, 0, sizeof q), q.kind = HS_TEMP, q.index = t, q.swz[0] = 0, q.swz[1] = 1, q.swz[2] = 2, q.swz[3] = 3;
        q.neg = 1;
        m[0] = swz4(s[0], 1, 2, 0, 3), m[1] = swz4(s[1], 2, 0, 1, 3);
        emit(c, 0, NV40VP_VEC_MAD, sat, dk, di, mask & 7u, &m[0], &m[1], &q);
        return;
    }
    case PIR_POW: {                     /* EX2(b.x LG2(|a.x|)) */
        const int t = scratch(c);
        hsrc a = swz4(s[0], 0, 0, 0, 0), bx = swz4(s[1], 0, 0, 0, 0), q;
        a.neg = 0;
        legal_set(c, &a, 1);
        if (c->nv30)
            unabs(c, &a);
        else
            a.abs = 1;
        emit(c, 1, NV40VP_SCA_LG2, 0, HS_TEMP, t, 1, NULL, NULL, &a);
        memset(&q, 0, sizeof q), q.kind = HS_TEMP, q.index = t;
        legal_set(c, &bx, 1);
        emit(c, 0, NV40VP_VEC_MUL, 0, HS_TEMP, t, 1, &q, &bx, NULL);
        emit(c, 1, NV40VP_SCA_EX2, sat, dk, di, mask, NULL, NULL, &q);
        return;
    }
    default:
        if (sca_op(in->op) >= 0) {      /* (the scalar unit: its operand in source 2; RSQ and LG2 of |x|, ARB's) */
            legal_set(c, s, 1);
            if (in->op == PIR_RSQ || in->op == PIR_LG2) {
                s[0].neg = 0;
                if (c->nv30)
                    unabs(c, &s[0]);
                else
                    s[0].abs = 1;
            }
            emit(c, 1, sca_op(in->op), sat, dk, di, mask, NULL, NULL, &s[0]);
            return;
        }
        fail(c, "an opcode a vertex program can't run");
        return;
    }
}

static void one(cc *c, const pir_inst *in)
{
    hsrc s[3];
    int i, ns = pir_op_srcs(in->op), dk, di, clipc = -1;
    unsigned mask = in->d.mask;
    if (!c->nv30 && in->d.file == PIR_OUTPUT && in->d.index >= PIR_VO_CLIP0 && in->d.index < PIR_VO_CLIP0 + 6 &&
        (in->op == PIR_EXP || in->op == PIR_LOG || in->op == PIR_LIT || in->op == PIR_DST || in->op == PIR_XPD)) {
        /* (results whose components differ: made in a staging temp past the scratch ones, then its x moved to the
         * distance's place) */
        pir_inst t = *in;
        pir_src x;
        const int stage = c->scratch0 + 4 - c->tshift;     /* (a pir temp: + tshift where it's mapped) */
        if (stage + c->tshift >= 31)
            fail(c, "too many temps");
        t.d = pir_d(PIR_TEMP, stage, 1u), t.sat = in->sat;
        one(c, &t);
        x = pir_s(PIR_TEMP, stage);
        t.op = PIR_MOV, t.sat = 0, t.d = in->d, t.s[0] = x;
        one(c, &t);
        return;
    }
    c->scratch = 0;
    for (i = 0; i < ns; i++)
        s[i] = legal(c, &in->s[i]);
    /* the destination */
    if (in->d.file == PIR_TEMP)
        dk = HS_TEMP, di = in->d.index + c->tshift;
    else if (in->d.file == PIR_ADDR)        /* (ARL: A0 the opcode's, the destination temp 0 with the mask, as Mesa's
                                             * r_address (NVFXSR_TEMP 0); with the temp field's "none" the 7600 GT and
                                             * the FX 5200 left A0 unset: t55's palette black, 2026-12-08) */
        dk = (arl_var & 2u) ? HS_NONE : HS_TEMP, di = 0;
    else if (c->nv30) {                 /* (the NV30's numbers: Mesa's NV30_VP_INST_DEST_*) */
        const int o = in->d.index;
        dk = -1;
        if (o == PIR_VO_HPOS) di = NV30VP_OUT_POS;
        else if (o == PIR_VO_COL0) di = NV30VP_OUT_COL0, c->v->result_en |= 1u << 0;
        else if (o == PIR_VO_COL1) di = NV30VP_OUT_COL1, c->v->result_en |= 1u << 1;
        else if (o == PIR_VO_BCOL0) di = NV30VP_OUT_BFC0, c->v->result_en |= 1u << 2;
        else if (o == PIR_VO_BCOL1) di = NV30VP_OUT_BFC1, c->v->result_en |= 1u << 3;
        else if (o == PIR_VO_FOGC) di = NV30VP_OUT_FOGC, c->v->result_en |= 1u << 4;
        else if (o == PIR_VO_PSIZ) di = NV30VP_OUT_PSZ, c->v->result_en |= 1u << 5;
        else if (o >= PIR_VO_TEX0 && o < PIR_VO_TEX0 + 8)
            di = NV30VP_OUT_TC0 + (o - PIR_VO_TEX0), c->v->result_en |= 1u << (14 + o - PIR_VO_TEX0);
        else if (o >= PIR_VO_CLIP0 && o < PIR_VO_CLIP0 + 6) {
            di = NV30VP_OUT_CLP0 + (o - PIR_VO_CLIP0), c->v->result_en |= 1u << (6 + o - PIR_VO_CLIP0);
            if (mask != 1u)
                fail(c, "a clip distance not written as x alone");
        } else {
            fail(c, "an output it has no place for");
            return;
        }
    } else {
        const int o = in->d.index;
        dk = -1;
        if (o == PIR_VO_HPOS) di = NV40VP_OUT_POS;
        else if (o == PIR_VO_COL0) di = NV40VP_OUT_COL0, c->v->result_en |= 1u << 0;
        else if (o == PIR_VO_COL1) di = NV40VP_OUT_COL1, c->v->result_en |= 1u << 1;
        else if (o == PIR_VO_BCOL0) di = NV40VP_OUT_BFC0, c->v->result_en |= 1u << 2;
        else if (o == PIR_VO_BCOL1) di = NV40VP_OUT_BFC1, c->v->result_en |= 1u << 3;
        else if (o == PIR_VO_FOGC) di = NV40VP_OUT_FOGC, c->v->result_en |= 1u << 4;
        else if (o == PIR_VO_PSIZ) di = NV40VP_OUT_PSZ, c->v->result_en |= 1u << 5;
        else if (o >= PIR_VO_TEX0 && o < PIR_VO_TEX0 + 8)
            di = NV40VP_OUT_TC0 + (o - PIR_VO_TEX0), c->v->result_en |= 1u << (14 + o - PIR_VO_TEX0);
        else if (o >= PIR_VO_CLIP0 && o < PIR_VO_CLIP0 + 6) {
            /* (Mesa's: clip distance i in FOGC's y, z, w (0-2) or PSZ's (3-5); x moved there by the swizzles) */
            const int ci = o - PIR_VO_CLIP0;
            di = ci < 3 ? NV40VP_OUT_FOGC : NV40VP_OUT_PSZ, clipc = 1 + ci % 3;
            c->v->result_en |= 1u << (6 + ci);
            if (mask != 1u)
                fail(c, "a clip distance not written as x alone");
            mask = 1u << clipc;
            /* (a componentwise operation's x moved there; a dot product's and the scalar unit's results are every
             * component's already) */
            if (in->op != PIR_DP3 && in->op != PIR_DP4 && in->op != PIR_DPH && sca_op(in->op) < 0 && in->op != PIR_POW)
                for (i = 0; i < ns; i++)
                    s[i].swz[clipc] = s[i].swz[0];
        } else {
            fail(c, "an output it has no place for");
            return;
        }
    }
    if (c->nv30 && in->sat && dk != HS_NONE) {
        /* (no saturate bit: the result into a temp, then MAX against the compiler's 0 and MIN against its 1) */
        const int t = scratch(c);
        hsrc r, k0, k1;
        memset(&r, 0, sizeof r), r.kind = HS_TEMP, r.index = t, r.swz[0] = 0, r.swz[1] = 1, r.swz[2] = 2, r.swz[3] = 3;
        memset(&k0, 0, sizeof k0), k0.kind = HS_CONST, k0.index = kslot(c);
        k1 = k0, k1.swz[0] = k1.swz[1] = k1.swz[2] = k1.swz[3] = 1;    /* ((0, 1, -1, 0): x 0, y 1) */
        body(c, in, s, HS_TEMP, t, mask, 0);
        emit(c, 0, NV40VP_VEC_MAX, 0, HS_TEMP, t, mask, &r, &k0, NULL);
        emit(c, 0, NV40VP_VEC_MIN, 0, dk, di, mask, &r, &k1, NULL);
        return;
    }
    body(c, in, s, dk, di, mask, in->sat);
}

void nv40_vp_arl_variant(unsigned mask) { arl_var = mask; }
unsigned nv40_vp_arl_variant_now(void) { return arl_var; }

static int compile(const pir_prog *p, int const_base, int nv30, nv40_vp *v)
{
    cc c;
    int i;
    memset(v, 0, sizeof *v);
    v->kconst = -1;
    c.tshift = p->uses_addr ? 1 : 0;
    c.v = v, c.p = p, c.base = const_base, c.scratch0 = p->ntemps + c.tshift, c.scratch = 0, c.nk = 0, c.err = NULL;
    c.nv30 = nv30;
    if (p->kind != PIR_VERTEX)
        fail(&c, "not a vertex program");
    if (p->uses_addr && !(arl_var & 0x80u))   /* (relative addressing: every constant read through A0 came out 0 on the
                                         * 7600 GT and the FX 5200, from ARL of a literal too, with Mesa's encoding,
                                         * 2026-12-08: the CPU runs these, GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB 0;
                                         * D10b: nv40_vp_arl_variant's probe) */
        fail(&c, "relative addressing (ARL): not on the NV cards yet");
    for (i = 0; i < p->n && !c.err; i++)
        one(&c, &p->ins[i]);
    if (!c.err && v->n == 0)            /* (a program of nothing: one NOP to carry LAST) */
        emit(&c, 0, NV40VP_VEC_NOP, 0, HS_NONE, 0, 0, NULL, NULL, NULL);
    if (c.err) {
        v->error = c.err;
        return -1;
    }
    v->w[4 * (v->n - 1) + 3] |= 1u;    /* LAST (word 3's bit 0 on both) */
    v->temps = p->ntemps + c.tshift + 5 < (nv30 ? NV30VP_TEMPS : NV40VP_TEMPS) ? p->ntemps + c.tshift + 5
                                                                             : (nv30 ? NV30VP_TEMPS : NV40VP_TEMPS);
    return 0;
}

int nv40_vp_compile(const pir_prog *p, int const_base, nv40_vp *v) { return compile(p, const_base, 0, v); }
int nv30_vp_compile(const pir_prog *p, int const_base, nv40_vp *v) { return compile(p, const_base, 1, v); }
