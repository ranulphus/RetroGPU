/* r500vs.c - a pir vertex program as R500 PVS words (r500vs.h). Fields from Mesa 20.3.5's r300_reg.h
 * (PVS_OP_DST_OPERAND, PVS_SRC_OPERAND); each opcode's operands and the source rules from its r3xx_vertprog.c (MIT). */
#include "radeon/r500vs.h"
#include <string.h>

typedef struct {
    int kind, index, rel, abs, used;
    uint8_t sel[4], neg;
} vsrc;

typedef struct {
    r500_vs *v;
    const pir_prog *p;
    const int *in_map, *out_map;
    int base, scratch0, scratch, kconst;
    int r3xx;                           /* the R300 and R400 families: 256 instructions, no saturate or abs bits */
    const char *err;
} cc;

static void fail(cc *c, const char *why) { if (!c->err) c->err = why; }

static uint32_t src_word(cc *c, const vsrc *s)
{
    uint32_t w = (uint32_t)(s->kind & 3) | (s->abs ? 1u << 3 : 0u) | (s->rel ? 1u << 4 : 0u) |
                 ((uint32_t)(s->index & 0xFF) << 5) | ((uint32_t)s->sel[0] << 13) | ((uint32_t)s->sel[1] << 16) |
                 ((uint32_t)s->sel[2] << 19) | ((uint32_t)s->sel[3] << 22) | ((uint32_t)(s->neg & 15u) << 25);
    if (s->kind == R500VS_SRC_TEMP && s->index >= R500VS_TEMPS)
        fail(c, "a temp out of range");
    if (s->kind == R500VS_SRC_CONST && s->index > 255)
        fail(c, "a constant out of range");
    if (s->kind == R500VS_SRC_INPUT) {
        int k, reads = 0;
        for (k = 0; k < 4; k++)
            reads |= s->sel[k] <= PIR_W;
        if (reads)
            c->v->inputs |= 1u << (s->index & 31);
    }
    return w;
}

static void emit(cc *c, int math, int op, int macro, int dtype, int dindex, unsigned mask, int sat, const vsrc *a,
                 const vsrc *b, const vsrc *d)
{
    uint32_t *w;
    if (c->v->n >= (c->r3xx ? R300VS_MAX_INST : R500VS_MAX_INST)) {
        fail(c, "too many instructions");
        return;
    }
    if (c->r3xx && (sat || a->abs || b->abs || d->abs))
        fail(c, "a saturate or abs bit on the R300 family");      /* (never: the compiler's own forms instead) */
    if (dtype == R500VS_DST_TEMP && dindex >= R500VS_TEMPS)
        fail(c, "a temp out of range");
    if (dtype == R500VS_DST_OUT)
        c->v->outputs |= 1u << (dindex & 31);
    w = c->v->w + 4 * c->v->n++;
    w[0] = (uint32_t)(op & 0x3F) | (uint32_t)math << 6 | (uint32_t)macro << 7 | (uint32_t)(dtype & 15) << 8 |
           (uint32_t)(dindex & 0x7F) << 13 | (mask & 15u) << 20 | (sat ? (math ? 1u << 25 : 1u << 24) : 0u);
    w[1] = src_word(c, a), w[2] = src_word(c, b), w[3] = src_word(c, d);
}

/* ---- Sources -------------------------------------------------------------------------------------------------- */

static int scratch(cc *c)
{
    const int t = c->scratch0 + c->scratch++;
    if (t >= R500VS_TEMPS)
        fail(c, "too many temps");
    return t;
}

static vsrc of(cc *c, const pir_src *s)
{
    vsrc h;
    int k;
    memset(&h, 0, sizeof h);
    h.used = 1;
    for (k = 0; k < 4; k++)
        h.sel[k] = (uint8_t)((s->swz >> (4 * k)) & 15u);
    h.neg = s->neg & 15u;
    switch (s->file) {
    case PIR_TEMP: h.kind = R500VS_SRC_TEMP, h.index = s->index; break;
    case PIR_INPUT:
        h.kind = R500VS_SRC_INPUT, h.index = s->index >= 0 && s->index < PIR_VI_COUNT ? c->in_map[s->index] : -1;
        if (h.index < 0)
            fail(c, "an input it has no place for");
        break;
    case PIR_CONST: h.kind = R500VS_SRC_CONST, h.index = c->base + s->index, h.rel = s->rel; break;
    default: h.kind = R500VS_SRC_TEMP, h.index = 0, h.used = 0; break;
    }
    return h;
}

/* A source no opcode reads: another's register with every component 0 (Mesa's __CONST) */
static vsrc zero_of(const vsrc *s)
{
    vsrc z = *s;
    z.sel[0] = z.sel[1] = z.sel[2] = z.sel[3] = PIR_ZERO, z.neg = 0, z.abs = 0;
    return z;
}

static vsrc scalar(vsrc s)              /* (the math unit's operand: one component, everywhere) */
{
    s.sel[1] = s.sel[2] = s.sel[3] = s.sel[0];
    s.neg = (s.neg & 1u) ? 15u : 0u;
    return s;
}

static vsrc temp_src(int t)
{
    vsrc s;
    memset(&s, 0, sizeof s);
    s.kind = R500VS_SRC_TEMP, s.index = t, s.used = 1;
    s.sel[0] = 0, s.sel[1] = 1, s.sel[2] = 2, s.sel[3] = 3;
    return s;
}

static int conflict(const vsrc *a, const vsrc *b)
{
    if (a->kind != b->kind || a->kind == R500VS_SRC_TEMP)
        return 0;
    return a->rel || b->rel || a->index != b->index;
}

/* s moved whole into a temp (its register as it is), for a conflict */
static vsrc moved(cc *c, vsrc s)
{
    const int t = scratch(c);
    vsrc raw = s, z, r = temp_src(t);
    raw.sel[0] = 0, raw.sel[1] = 1, raw.sel[2] = 2, raw.sel[3] = 3, raw.neg = 0, raw.abs = 0;
    z = zero_of(&raw);
    emit(c, 0, R500VS_VE_ADD, 0, R500VS_DST_TEMP, t, 15, 0, &raw, &z, &z);
    memcpy(r.sel, s.sel, 4), r.neg = s.neg, r.abs = s.abs;
    return r;
}

/* Mesa's transform_source_conflicts: source 2 against 1 and 0, then source 1 against 0 */
static void resolve(cc *c, vsrc *s, int n)
{
    if (n == 3 && (conflict(&s[1], &s[2]) || conflict(&s[0], &s[2])))
        s[2] = moved(c, s[2]);
    if (n >= 2 && conflict(&s[1], &s[0]))
        s[1] = moved(c, s[1]);
}

static int kslot(cc *c)                 /* (the compiler's (1 / 2pi, 0.5, 2pi, -pi): SIN and COS) */
{
    if (c->kconst < 0)
        c->kconst = c->base + c->p->nconsts;
    return c->kconst;
}

/* ---- Instructions --------------------------------------------------------------------------------------------- */

static void math1(cc *c, int op, int dt, int di, unsigned mask, int sat, vsrc s)
{
    vsrc a = scalar(s), z = zero_of(&a);
    emit(c, 1, op, 0, dt, di, mask, sat, &a, &z, &z);
}

static void vec2(cc *c, int op, int dt, int di, unsigned mask, int sat, vsrc a, vsrc b)
{
    vsrc s[2], z;
    s[0] = a, s[1] = b;
    resolve(c, s, 2);
    z = zero_of(&s[1]);
    emit(c, 0, op, 0, dt, di, mask, sat, &s[0], &s[1], &z);
}

/* a x b + d, every MAD the compiler makes: conflicts resolved, the two-clock macro for three different temps
 * (Mesa's ei_mad) */
static void mad(cc *c, int dt, int di, unsigned mask, int sat, vsrc a, vsrc b, vsrc d)
{
    vsrc s[3];
    int macro;
    s[0] = a, s[1] = b, s[2] = d;
    resolve(c, s, 3);
    macro = s[0].kind == R500VS_SRC_TEMP && s[1].kind == R500VS_SRC_TEMP && s[2].kind == R500VS_SRC_TEMP &&
            s[0].index != s[1].index && s[0].index != s[2].index && s[1].index != s[2].index;
    emit(c, 0, macro ? 0 : R500VS_VE_MULTIPLY_ADD, macro, dt, di, mask, sat, &s[0], &s[1], &s[2]);
}

/* The instruction's own words, into dt/di with sat as given (the R300 family's clamp is one()'s) */
static void body(cc *c, const pir_inst *in, vsrc *s, int dt, int di, unsigned mask, int sat)
{
    switch (in->op) {
    case PIR_NOP:
        return;
    case PIR_MOV: case PIR_ABS: {       /* (ADD of nothing: Mesa's MOV) */
        vsrc z = zero_of(&s[0]);
        if (in->op == PIR_ABS && c->r3xx) {     /* (no abs bit: MAX(a, -a), one register) */
            vsrc n = s[0];
            n.neg ^= 15u;
            vec2(c, R500VS_VE_MAXIMUM, dt, di, mask, sat, s[0], n);
            return;
        }
        if (in->op == PIR_ABS)
            s[0].abs = 1, s[0].neg = 0;
        emit(c, 0, R500VS_VE_ADD, 0, dt, di, mask, sat, &s[0], &z, &z);
        return;
    }
    case PIR_ADD: case PIR_SUB:
        if (in->op == PIR_SUB)
            s[1].neg ^= 15u;
        vec2(c, R500VS_VE_ADD, dt, di, mask, sat, s[0], s[1]);
        return;
    case PIR_MUL: vec2(c, R500VS_VE_MULTIPLY, dt, di, mask, sat, s[0], s[1]); return;
    case PIR_DP4: vec2(c, R500VS_VE_DOT_PRODUCT, dt, di, mask, sat, s[0], s[1]); return;
    case PIR_DP3: case PIR_DPH:
        /* (DP4: DP3 with both sources' w forced to 0, an unwritten w that may hold anything never multiplied in;
         * DPH with the first's forced to 1) */
        s[0].sel[3] = in->op == PIR_DP3 ? PIR_ZERO : PIR_ONE, s[0].neg &= 7u;
        if (in->op == PIR_DP3)
            s[1].sel[3] = PIR_ZERO, s[1].neg &= 7u;
        vec2(c, R500VS_VE_DOT_PRODUCT, dt, di, mask, sat, s[0], s[1]);
        return;
    case PIR_DST: vec2(c, R500VS_VE_DISTANCE_VECTOR, dt, di, mask, sat, s[0], s[1]); return;
    case PIR_MIN: vec2(c, R500VS_VE_MINIMUM, dt, di, mask, sat, s[0], s[1]); return;
    case PIR_MAX: vec2(c, R500VS_VE_MAXIMUM, dt, di, mask, sat, s[0], s[1]); return;
    case PIR_SGE: vec2(c, R500VS_VE_SET_GREATER_THAN_EQUAL, dt, di, mask, sat, s[0], s[1]); return;
    case PIR_SLT: vec2(c, R500VS_VE_SET_LESS_THAN, dt, di, mask, sat, s[0], s[1]); return;
    case PIR_MAD:
        mad(c, dt, di, mask, sat, s[0], s[1], s[2]);
        return;
    case PIR_FRC: case PIR_FLR: case PIR_ARL: {
        vsrc z = zero_of(&s[0]);
        if (in->op == PIR_ARL) {
            emit(c, 0, R500VS_VE_FLT2FIX_DX, 0, R500VS_DST_A0, 0, 1, 0, &s[0], &z, &z);
            return;
        }
        if (in->op == PIR_FRC) {
            emit(c, 0, R500VS_VE_FRACTION, 0, dt, di, mask, sat, &s[0], &z, &z);
            return;
        } else {                        /* x - FRC(x) */
            const int t = scratch(c);
            vsrc f = temp_src(t);
            emit(c, 0, R500VS_VE_FRACTION, 0, R500VS_DST_TEMP, t, 15, 0, &s[0], &z, &z);
            f.neg = 15;
            vec2(c, R500VS_VE_ADD, dt, di, mask, sat, s[0], f);
            return;
        }
    }
    case PIR_XPD: {                     /* a.yzx b.zxy - a.zxy b.yzx: the second product first, into a temp */
        const int t = scratch(c);
        vsrc a1 = s[0], b1 = s[1], a2 = s[0], b2 = s[1], q = temp_src(t);
        static const int rot1[4] = { 2, 0, 1, 3 }, rot2[4] = { 1, 2, 0, 3 };
        int k;
        for (k = 0; k < 4; k++) {
            a1.sel[k] = s[0].sel[rot1[k]], a1.neg = (uint8_t)((a1.neg & ~(1u << k)) | ((s[0].neg >> rot1[k] & 1u) << k));
            b1.sel[k] = s[1].sel[rot2[k]], b1.neg = (uint8_t)((b1.neg & ~(1u << k)) | ((s[1].neg >> rot2[k] & 1u) << k));
            a2.sel[k] = s[0].sel[rot2[k]], a2.neg = (uint8_t)((a2.neg & ~(1u << k)) | ((s[0].neg >> rot2[k] & 1u) << k));
            b2.sel[k] = s[1].sel[rot1[k]], b2.neg = (uint8_t)((b2.neg & ~(1u << k)) | ((s[1].neg >> rot1[k] & 1u) << k));
        }
        vec2(c, R500VS_VE_MULTIPLY, R500VS_DST_TEMP, t, 15, 0, a1, b1);
        q.neg = 15;
        mad(c, dt, di, mask & 7u, sat, a2, b2, q);
        return;
    }
    case PIR_EX2: math1(c, R500VS_ME_EXP_BASE2_FULL_DX, dt, di, mask, sat, s[0]); return;
    case PIR_LG2: math1(c, R500VS_ME_LOG_BASE2_FULL_DX, dt, di, mask, sat, s[0]); return;
    case PIR_RCP: math1(c, R500VS_ME_RECIP_DX, dt, di, mask, sat, s[0]); return;
    case PIR_RSQ: math1(c, R500VS_ME_RECIP_SQRT_DX, dt, di, mask, sat, s[0]); return;
    case PIR_EXP: math1(c, R500VS_ME_EXP_BASE2_DX, dt, di, mask, sat, s[0]); return;
    case PIR_LOG: math1(c, R500VS_ME_LOG_BASE2_DX, dt, di, mask, sat, s[0]); return;
    case PIR_POW: {                     /* (Mesa's ei_pow: the base in source 0, the exponent in source 2) */
        vsrc m[3];
        m[0] = scalar(s[0]), m[2] = scalar(s[1]);
        m[1] = zero_of(&m[0]);
        resolve(c, m, 3);
        emit(c, 1, R500VS_ME_POWER_FUNC_FF, 0, dt, di, mask, sat, &m[0], &m[1], &m[2]);
        return;
    }
    case PIR_LIT: {                     /* (Mesa's ei_lit: (x, w, 0, y), (y, w, 0, x), (y, x, 0, w)) */
        vsrc m[3];
        uint8_t x, y, w;
        if (s[0].neg != 0 && s[0].neg != 15) {     /* (Mesa's negates every operand or none: a mixed one first made) */
            const int t = scratch(c);
            vsrc z = zero_of(&s[0]);
            emit(c, 0, R500VS_VE_ADD, 0, R500VS_DST_TEMP, t, 15, 0, &s[0], &z, &z);
            s[0] = temp_src(t);
        }
        x = s[0].sel[0], y = s[0].sel[1], w = s[0].sel[3];
        m[0] = m[1] = m[2] = s[0];
        m[0].sel[0] = x, m[0].sel[1] = w, m[0].sel[2] = PIR_ZERO, m[0].sel[3] = y;
        m[1].sel[0] = y, m[1].sel[1] = w, m[1].sel[2] = PIR_ZERO, m[1].sel[3] = x;
        m[2].sel[0] = y, m[2].sel[1] = x, m[2].sel[2] = PIR_ZERO, m[2].sel[3] = w;
        emit(c, 1, R500VS_ME_LIGHT_COEFF_DX, 0, dt, di, mask, sat, &m[0], &m[1], &m[2]);
        return;
    }
    case PIR_SIN: case PIR_COS: {
        /* (Mesa's R500 transform: x reduced to [-pi, pi] by fract(x / 2pi + 0.5) 2pi - pi first; the R300 family's
         * math unit isn't trusted with them: Mesa expands them in MADs there, the CPU draws such a program here) */
        if (c->r3xx) {
            fail(c, "SIN or COS on the R300 family");
            return;
        }
        const int t = scratch(c);
        vsrc a = scalar(s[0]), k, r = temp_src(t), m[3];
        memset(&k, 0, sizeof k), k.kind = R500VS_SRC_CONST, k.index = kslot(c), k.used = 1;
        m[0] = a, m[1] = k, m[2] = k;
        m[1].sel[0] = m[1].sel[1] = m[1].sel[2] = m[1].sel[3] = 0;      /* 1 / 2pi */
        m[2].sel[0] = m[2].sel[1] = m[2].sel[2] = m[2].sel[3] = 1;      /* 0.5 */
        mad(c, R500VS_DST_TEMP, t, 1, 0, m[0], m[1], m[2]);
        r.sel[0] = r.sel[1] = r.sel[2] = r.sel[3] = 0;
        m[1] = zero_of(&r);
        emit(c, 0, R500VS_VE_FRACTION, 0, R500VS_DST_TEMP, t, 1, 0, &r, &m[1], &m[1]);
        m[0] = r, m[1] = k, m[2] = k;
        m[1].sel[0] = m[1].sel[1] = m[1].sel[2] = m[1].sel[3] = 2;      /* 2pi */
        m[2].sel[0] = m[2].sel[1] = m[2].sel[2] = m[2].sel[3] = 3;      /* -pi */
        mad(c, R500VS_DST_TEMP, t, 1, 0, m[0], m[1], m[2]);
        math1(c, in->op == PIR_SIN ? R500VS_ME_SIN : R500VS_ME_COS, dt, di, mask, sat, r);
        return;
    }
    default:
        fail(c, "an opcode a vertex program can't run");
        return;
    }
}

static void one(cc *c, const pir_inst *in)
{
    vsrc s[3];
    int i, ns = pir_op_srcs(in->op), dt, di;
    const unsigned mask = in->d.mask;
    c->scratch = 0;
    for (i = 0; i < ns; i++)
        s[i] = of(c, &in->s[i]);
    if (in->d.file == PIR_TEMP)
        dt = R500VS_DST_TEMP, di = in->d.index;
    else if (in->d.file == PIR_ADDR)
        dt = R500VS_DST_A0, di = 0;
    else if (in->d.file == PIR_OUTPUT) {
        di = in->d.index >= 0 && in->d.index < PIR_VO_COUNT ? c->out_map[in->d.index] : -1;
        if (di < 0)
            return;                     /* (an output the VAP doesn't take: Mesa's valid_dst) */
        dt = R500VS_DST_OUT;
    } else
        return;
    if (c->r3xx && in->sat && dt != R500VS_DST_A0) {
        /* (no saturate bit: the result into a temp, then MAX against 0 and MIN against 1 into the destination, both
         * the temp's own register with the selectors' 0 and 1) */
        const int t = scratch(c);
        vsrc r = temp_src(t), lo = r, hi = r;
        lo.sel[0] = lo.sel[1] = lo.sel[2] = lo.sel[3] = PIR_ZERO;
        hi.sel[0] = hi.sel[1] = hi.sel[2] = hi.sel[3] = PIR_ONE;
        body(c, in, s, R500VS_DST_TEMP, t, mask, 0);
        vec2(c, R500VS_VE_MAXIMUM, R500VS_DST_TEMP, t, mask, 0, r, lo);
        vec2(c, R500VS_VE_MINIMUM, dt, di, mask, 0, r, hi);
        return;
    }
    body(c, in, s, dt, di, mask, in->sat);
}

int r500_vs_compile(const pir_prog *p, const int *in_map, const int *out_map, int const_base, r500_vs *v)
{
    return r500_vs_compile_family(p, in_map, out_map, const_base, R500VS_FAMILY_R5XX, v);
}

int r500_vs_compile_family(const pir_prog *p, const int *in_map, const int *out_map, int const_base, int family,
                           r500_vs *v)
{
    cc c;
    int i;
    memset(v, 0, sizeof *v);
    c.v = v, c.p = p, c.in_map = in_map, c.out_map = out_map, c.base = const_base, c.scratch0 = p->ntemps;
    c.scratch = 0, c.kconst = -1, c.err = NULL, c.r3xx = family == R500VS_FAMILY_R3XX;
    if (p->kind != PIR_VERTEX)
        fail(&c, "not a vertex program");
    for (i = 0; i < p->n && !c.err; i++)
        one(&c, &p->ins[i]);
    if (c.err) {
        v->error = c.err;
        return -1;
    }
    v->temps = p->ntemps + 3 < R500VS_TEMPS ? p->ntemps + 3 : R500VS_TEMPS;
    v->kconst = c.kconst;
    return 0;
}
