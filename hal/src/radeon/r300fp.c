/* r300fp.c - pir fragment programs as R300/R420 fragment-program words (D8): GL_ARB_fragment_program on the X300-X850
 * family (the X700's R420 runs the R300's form). After Mesa's r300 compiler (MIT: r300_fragprog_emit.c, radeon_pair_
 * translate.c, radeon_program_alu.c's trigonometry), without its scheduler: each IR instruction its own ALU
 * instructions, correct before quick.
 * - The rasteriser writes each input the program reads into a temp of its own (in_temp: the back end routes them);
 *   the IR's temps follow, then the colour and depth results, then scratch registers (reused instruction to
 *   instruction). fragment.position: not yet (its programs refused).
 * - An ALU instruction is an RGB half and an alpha half, each three operands from three address ports the halves
 *   share (a port: a temp, or a constant). The RGB half reads xyz, xxx, yyy, zzz, www, yzx, zxy or wzy of a port, or
 *   0, 1, 0.5, one negation and abs for all three; the alpha half any one component. Other sources are made in a
 *   scratch temp by masked moves first.
 * - EX2, LG2, RCP, RSQ in the alpha half, the RGB half copying its result (REPL_ALPHA: only theirs, as Mesa); DP3
 *   the RGB half's DP3, DP4 and DPH its DP4 (the alpha half's operands w and w, 1 and w); LRP, XPD, SGE, SLT, FLR, POW, DST, LIT in several; SIN and COS by
 *   Mesa's parabola after reducing the angle to -pi..pi.
 * - TEX, TXP, TXB and KIL are texture instructions (from a temp, into a temp), in up to four nodes: a node's texture
 *   instructions run before its ALU instructions, so one goes into the current node when nothing it needs or
 *   overwrites is an ALU instruction's there, else it opens the next node.
 * - The colour and depth results kept in temps, written out by the last instructions (RGBA_OUT, W_OUT). */
#include "radeon/r300fp.h"
#include <stdlib.h>
#include <string.h>

/* RGB and alpha operations, selectors (Mesa's r300_reg.h) */
enum { RO_MAD = 0, RO_DP3 = 1, RO_DP4 = 2, RO_MIN = 4, RO_MAX = 5, RO_CMP = 8, RO_FRC = 9, RO_REPL = 10 };
enum { AO_MAD = 0, AO_DP = 1, AO_MIN = 2, AO_MAX = 3, AO_CMP = 6, AO_FRC = 7, AO_EX2 = 8, AO_LG2 = 9, AO_RCP = 10,
       AO_RSQ = 11 };
enum { RS_ZERO = 20, RS_ONE = 21, RS_HALF = 22 };
enum { AS_ZERO = 16, AS_ONE = 17, AS_HALF = 18 };
enum { S_X, S_Y, S_Z, S_W, S_0, S_1, S_H };      /* an operand's component selectors */
#define CONSTF 0x20u                            /* (an address port's constant bit) */

typedef struct { uint32_t addr; uint8_t sel[4], neg, abs; } opd;    /* addr: temp, or CONSTF | slot; neg per component */

typedef struct {
    uint32_t port[3];
    int nport;
    int rop, aop, rcl, acl, romod, aomod;
    uint32_t rarg[3], aarg[3];
    int rdst, adst;
    unsigned rwm, row;                          /* RGB: the temp's mask, the output's mask */
    int awm, aout, adepth;
} slot;

typedef struct {
    int tex;                                    /* 1: a texture instruction */
    int dead;                                   /* (paired into an earlier one) */
    uint32_t tw;
    int tsrc, tdst;                             /* (tdst -1: KIL) */
    slot s;
} item;

#define MAX_ITEMS 256
typedef struct {
    r300_fp *o;
    const pir_prog *p;
    item it[MAX_ITEMS];
    int n, bad, maxtemp;
    int base_t;                                 /* the IR's temp 0 */
    int oc, od;                                 /* the colour's and depth's temps (-1 none) */
    int scratch0, scratch;
    int kslot[PIR_MAX_CONSTS];                  /* the program's constant c in slot kslot[c] (-1: none yet) */
    int tex_at[4][MAX_ITEMS], alu_at[4][MAX_ITEMS];     /* (the nodes' items) */
} cc;

static void fail(cc *c, const char *why)
{
    if (!c->o->error)
        c->o->error = why;
    c->bad = 1;
}

static void use_temp(cc *c, int t)
{
    if (t >= R300FP_TEMPS)
        fail(c, "more temps than the R300's 32");
    else if (t > c->maxtemp)
        c->maxtemp = t;
}

static int scratch(cc *c)
{
    const int t = c->scratch++;
    use_temp(c, t);
    return t;
}

static item *new_item(cc *c, int tex)
{
    item *i;
    if (c->n >= MAX_ITEMS) {
        fail(c, "too many instructions");
        return &c->it[0];
    }
    i = &c->it[c->n++];
    memset(i, 0, sizeof *i);
    i->tex = tex;
    if (!tex) {
        i->s.rop = RO_MAD, i->s.aop = AO_MAD;
        i->s.rarg[0] = i->s.rarg[1] = i->s.rarg[2] = RS_ZERO;
        i->s.aarg[0] = i->s.aarg[1] = i->s.aarg[2] = AS_ZERO;
    }
    return i;
}

/* ---- Operands ---------------------------------------------------------------------------------------------- */

static int const_slot(cc *c, int k)
{
    r300_fp *o = c->o;
    if (k < 0 || k >= PIR_MAX_CONSTS) {
        fail(c, "a constant out of range");
        return 0;
    }
    if (c->kslot[k] < 0) {
        if (o->nconst >= R300FP_CONSTS) {
            fail(c, "more constants than the R300's 32");
            return 0;
        }
        c->kslot[k] = o->nconst;
        o->kidx[o->nconst++] = (int16_t)k;
    }
    return c->kslot[k];
}

/* (D10b) a rectangle unit's (1/w, 1/h, 1, 1), which the back end fills at each draw (kidx R300FP_KRECT(unit)) */
static int rect_slot(cc *c, int unit)
{
    r300_fp *o = c->o;
    int i;
    for (i = 0; i < o->nconst; i++)
        if (o->kidx[i] == R300FP_KRECT(unit))
            return i;
    if (o->nconst >= R300FP_CONSTS) {
        fail(c, "more constants than the R300's 32");
        return 0;
    }
    o->kidx[o->nconst] = (int16_t)R300FP_KRECT(unit);
    o->klit[o->nconst][0] = o->klit[o->nconst][1] = o->klit[o->nconst][2] = o->klit[o->nconst][3] = 1.0f;
    return o->nconst++;
}

static int lit_slot(cc *c, float x, float y, float z, float w)
{
    r300_fp *o = c->o;
    int i;
    for (i = 0; i < o->nconst; i++)
        if (o->kidx[i] == -1 && o->klit[i][0] == x && o->klit[i][1] == y && o->klit[i][2] == z && o->klit[i][3] == w)
            return i;
    if (o->nconst >= R300FP_CONSTS) {
        fail(c, "more constants than the R300's 32");
        return 0;
    }
    o->kidx[o->nconst] = -1;
    o->klit[o->nconst][0] = x, o->klit[o->nconst][1] = y, o->klit[o->nconst][2] = z, o->klit[o->nconst][3] = w;
    return o->nconst++;
}

static opd T(int t)
{
    opd o;
    o.addr = (uint32_t)t, o.sel[0] = S_X, o.sel[1] = S_Y, o.sel[2] = S_Z, o.sel[3] = S_W, o.neg = 0, o.abs = 0;
    return o;
}
static opd K(int slot) { opd o = T(0); o.addr = CONSTF | (uint32_t)slot; return o; }
static opd SW(opd o, int x, int y, int z, int w)     /* swizzled again: selectors of o's own */
{
    opd r = o;
    const int s[4] = { x, y, z, w };
    int i;
    r.neg = 0;
    for (i = 0; i < 4; i++) {
        r.sel[i] = s[i] < 4 ? o.sel[s[i]] : (uint8_t)s[i];
        if (s[i] < 4 && (o.neg >> s[i] & 1u))
            r.neg |= (uint8_t)(1u << i);
    }
    return r;
}
static opd REP(opd o, int comp) { return SW(o, comp, comp, comp, comp); }
static opd NEG(opd o) { o.neg ^= 15u; return o; }
static opd ABS(opd o) { o.abs = 1, o.neg = 0; return o; }
static opd ZERO(void) { opd o = T(0); o.sel[0] = o.sel[1] = o.sel[2] = o.sel[3] = S_0; return o; }
static opd ONE(void) { opd o = T(0); o.sel[0] = o.sel[1] = o.sel[2] = o.sel[3] = S_1; return o; }

/* A pir source as an operand (the input's temp, the IR temp's, the constant's slot) */
static opd source(cc *c, pir_src s)
{
    opd o;
    int i;
    switch (s.file) {
    case PIR_TEMP: o = T(c->base_t + s.index); break;
    case PIR_INPUT:
        if (s.index < 0 || s.index >= PIR_FI_COUNT || c->o->in_temp[s.index] < 0) {
            fail(c, "an input the rasteriser doesn't deliver");
            return ZERO();
        }
        o = T(c->o->in_temp[s.index]);
        break;
    case PIR_CONST:
        if (s.rel) {
            fail(c, "relative addressing in a fragment program");
            return ZERO();
        }
        o = K(const_slot(c, s.index));
        break;
    default: return ZERO();
    }
    for (i = 0; i < 4; i++) {
        const unsigned sel = s.swz >> (4 * i) & 15u;
        o.sel[i] = (uint8_t)(sel == PIR_ZERO ? S_0 : sel == PIR_ONE ? S_1 : sel);
    }
    o.neg = (uint8_t)(s.neg & 15u);
    return o;
}

static int port_of(cc *c, slot *s, uint32_t addr)
{
    int i;
    for (i = 0; i < s->nport; i++)
        if (s->port[i] == addr)
            return i;
    if (s->nport >= 3) {
        fail(c, "an instruction reading more than three registers");
        return 0;
    }
    if (!(addr & CONSTF))
        use_temp(c, (int)addr);
    s->port[s->nport] = addr;
    return s->nport++;
}

/* The RGB half's selector for o (its x, y, z), or -1 when not the chip's own */
static int rgb_native(const opd *o)
{
    const int x = o->sel[0], y = o->sel[1], z = o->sel[2];
    const unsigned n = o->neg & 7u;
    if (n != 0 && n != 7)
        return -1;
    if (x == y && y == z)
        return x <= S_W ? 100 + x : x == S_0 ? RS_ZERO : x == S_1 ? RS_ONE : RS_HALF;  /* (100 + c: by port) */
    if (x == S_X && y == S_Y && z == S_Z) return 200;
    if (x == S_Y && y == S_Z && z == S_X) return 201;
    if (x == S_Z && y == S_X && z == S_Y) return 202;
    if (x == S_W && y == S_Z && z == S_Y) return 203;
    return -1;
}

static uint32_t rgb_arg(cc *c, slot *s, const opd *o)
{
    const int k = rgb_native(o);
    uint32_t sel;
    int p;
    if (k < 0) {
        fail(c, "an RGB operand not made native");
        return RS_ZERO;
    }
    if (k < 100)
        sel = (uint32_t)k;
    else {
        p = port_of(c, s, o->addr);
        if (k == 100 + S_W) sel = 12u + (uint32_t)p;
        else if (k >= 100 && k < 100 + S_W) sel = 4u * (uint32_t)p + 1u + (uint32_t)(k - 100);
        else if (k == 200) sel = 4u * (uint32_t)p;
        else if (k == 201) sel = 23u + (uint32_t)p;
        else if (k == 202) sel = 26u + (uint32_t)p;
        else sel = 29u + (uint32_t)p;
    }
    return sel | ((o->neg & 7u) ? 1u << 5 : 0u) | (o->abs ? 1u << 6 : 0u);
}

/* The alpha half's selector for o's component i */
static uint32_t a_arg(cc *c, slot *s, const opd *o, int i)
{
    const int x = o->sel[i];
    uint32_t sel;
    if (x == S_0) sel = AS_ZERO;
    else if (x == S_1) sel = AS_ONE;
    else if (x == S_H) sel = AS_HALF;
    else {
        const int p = port_of(c, s, o->addr);
        sel = x == S_W ? 9u + (uint32_t)p : 3u * (uint32_t)p + (uint32_t)x;
    }
    return sel | ((o->neg >> i & 1u) ? 1u << 5 : 0u) | (o->abs ? 1u << 6 : 0u);
}

/* o as an RGB operand the chip reads: itself, or made in a scratch temp by masked moves */
static opd native(cc *c, opd o)
{
    int t, comp;
    unsigned done = 0;
    if (rgb_native(&o) >= 0)
        return o;
    t = scratch(c);
    for (comp = 0; comp < 3; comp++) {
        unsigned m = 0;
        int j;
        item *it;
        opd r;
        if (done >> comp & 1u)
            continue;
        for (j = comp; j < 3; j++)                  /* (the components with the same selector and sign at once) */
            if (o.sel[j] == o.sel[comp] && ((o.neg >> j) & 1u) == ((o.neg >> comp) & 1u))
                m |= 1u << j;
        done |= m;
        r = REP(o, comp);
        it = new_item(c, 0);
        it->s.rarg[0] = rgb_arg(c, &it->s, &r), it->s.rarg[1] = RS_ONE;
        it->s.rdst = t, it->s.rwm = m;
    }
    {                                               /* (w too: the operand whole) */
        item *it = new_item(c, 0);
        it->s.aarg[0] = a_arg(c, &it->s, &o, 3), it->s.aarg[1] = AS_ONE;
        it->s.adst = t, it->s.awm = 1;
    }
    return T(t);
}

/* o copied whole into a scratch temp (xyzw, nothing negated) */
static int copy_out(cc *c, opd o)
{
    const int t = scratch(c);
    item *it;
    o = native(c, o);
    it = new_item(c, 0);
    it->s.rarg[0] = rgb_arg(c, &it->s, &o), it->s.rarg[1] = RS_ONE, it->s.rdst = t, it->s.rwm = 7;
    it->s.aarg[0] = a_arg(c, &it->s, &o, 3), it->s.aarg[1] = AS_ONE, it->s.adst = t, it->s.awm = 1;
    return t;
}

static int plain(const opd *o)
{
    return !(o->addr & CONSTF) && o->sel[0] == S_X && o->sel[1] == S_Y && o->sel[2] == S_Z && o->sel[3] == S_W &&
           !o->neg && !o->abs;
}

/* An operand as a texture instruction reads it: a temp, xyzw, nothing negated */
static int as_temp(cc *c, opd o)
{
    return plain(&o) ? (int)o.addr : copy_out(c, o);
}

/* o, read by a lowering that writes temp d in more than one instruction: copied first when it reads d */
static opd unalias(cc *c, opd o, int d)
{
    if ((o.addr & CONSTF) || (int)o.addr != d)
        return o;
    return T(copy_out(c, o));
}

/* ---- Instructions ------------------------------------------------------------------------------------------ */

/* A vector operation into temp d's components m: rop/aop with operands a, b, e (NULL: 0) */
static void vec(cc *c, int rop, int aop, int d, unsigned m, int sat, const opd *a, const opd *b, const opd *e)
{
    opd A = a ? *a : ZERO(), B = b ? *b : ZERO(), E = e ? *e : ZERO();
    item *it;
    if (m & 7u)
        A = native(c, A), B = native(c, B), E = native(c, E);
    it = new_item(c, 0);
    it->s.rop = rop, it->s.aop = aop;
    if (m & 7u) {
        it->s.rarg[0] = rgb_arg(c, &it->s, &A), it->s.rarg[1] = rgb_arg(c, &it->s, &B);
        it->s.rarg[2] = rgb_arg(c, &it->s, &E);
        it->s.rdst = d, it->s.rwm = m & 7u, it->s.rcl = sat;
    }
    if (m & 8u) {
        it->s.aarg[0] = a_arg(c, &it->s, &A, 3), it->s.aarg[1] = a_arg(c, &it->s, &B, 3);
        it->s.aarg[2] = a_arg(c, &it->s, &E, 3);
        it->s.adst = d, it->s.awm = 1, it->s.acl = sat;
    }
    use_temp(c, d);
}

/* A scalar operation (the alpha half's) of o's x into temp d's components m (RGB by REPL_ALPHA) */
static void scal(cc *c, int aop, int d, unsigned m, int sat, opd o)
{
    item *it = new_item(c, 0);
    it->s.aop = aop;
    it->s.aarg[0] = a_arg(c, &it->s, &o, 0);
    it->s.adst = d, it->s.awm = (m & 8u) ? 1 : 0, it->s.acl = sat;
    if (m & 7u)
        it->s.rop = RO_REPL, it->s.rdst = d, it->s.rwm = m & 7u, it->s.rcl = sat;
    use_temp(c, d);
}

/* A dot product: a.xyz . b.xyz, plus the alpha half's arg0 * arg1 for the RGB half's DP4 (wa 1: a.w, 2: 1;
 * wb 1: b.w; DP3: the RGB half's DP3, which leaves them out). The alpha half's DP takes the RGB half's sum. */
static void dot(cc *c, int d, unsigned m, int sat, opd a, opd b, int wa, int wb)
{
    item *it;
    opd aw, bw;
    a = native(c, a), b = native(c, b);
    aw = wa == 1 ? a : ONE(), bw = wb == 1 ? b : ONE();
    it = new_item(c, 0);
    it->s.rop = wa ? RO_DP4 : RO_DP3, it->s.aop = AO_DP;
    it->s.rarg[0] = rgb_arg(c, &it->s, &a), it->s.rarg[1] = rgb_arg(c, &it->s, &b);
    if (wa)
        it->s.aarg[0] = a_arg(c, &it->s, &aw, 3), it->s.aarg[1] = a_arg(c, &it->s, &bw, 3);
    it->s.rdst = d, it->s.rwm = m & 7u, it->s.rcl = sat;
    it->s.adst = d, it->s.awm = (m & 8u) ? 1 : 0, it->s.acl = sat;
    use_temp(c, d);
}

/* SIN (cos 0) or COS (1) of o's x into temp d's m (Mesa's: the angle to -pi..pi, then a parabola and its
 * correction: y = 4/pi x - 4/pi^2 x|x|, sin = 0.225 (y|y| - y) + y) */
static void trig(cc *c, int cosine, int d, unsigned m, int sat, opd o)
{
    const int k1 = lit_slot(c, 1.27323954f, -0.405284735f, 3.14159265f, 0.225f);
    const int k2 = lit_slot(c, 0.75f, 0.5f, 0.159154943f, 6.28318531f);
    const opd K1 = K(k1), K2 = K(k2);
    const int t = scratch(c), u = scratch(c), v = scratch(c);
    const opd tw = REP(T(t), 3), uw = REP(T(u), 3), vw = REP(T(v), 3);
    opd a = REP(o, 0), x;
    x = REP(K2, 2);
    {
        const opd add = REP(K2, cosine ? 0 : 1);
        vec(c, RO_MAD, AO_MAD, t, 8u, 0, &a, &x, &add);         /* t = x / 2pi + 0.75 (cos) or 0.5 */
    }
    vec(c, RO_FRC, AO_FRC, t, 8u, 0, &tw, NULL, NULL);
    {
        const opd s = REP(K2, 3), mpi = NEG(REP(K1, 2));
        vec(c, RO_MAD, AO_MAD, t, 8u, 0, &tw, &s, &mpi);         /* t = t 2pi - pi */
    }
    {
        const opd at = ABS(tw), ky = REP(K1, 1), kx = REP(K1, 0);
        vec(c, RO_MAD, AO_MAD, u, 8u, 0, &at, &ky, NULL);        /* u = |t| (-4/pi^2) */
        vec(c, RO_MAD, AO_MAD, v, 8u, 0, &tw, &kx, NULL);        /* v = t 4/pi */
        vec(c, RO_MAD, AO_MAD, u, 8u, 0, &uw, &tw, &vw);         /* y = u t + v */
    }
    {
        const opd au = ABS(uw), nu = NEG(uw), kp = REP(K1, 3);
        vec(c, RO_MAD, AO_MAD, v, 8u, 0, &uw, &au, &nu);         /* y|y| - y */
        /* 0.225 (y|y| - y) + y, both halves from the alphas (.www): REPL_ALPHA copies only a transcendental's
         * result (Mesa's use; on the X700 a MAD's came out 0: t56's SCS, 2026-12-08) */
        vec(c, RO_MAD, AO_MAD, d, m, sat, &vw, &kp, &uw);
    }
}

static void tex_item(cc *c, int op, int unit, int src, int dst)
{
    item *it = new_item(c, 1);
    it->tsrc = src, it->tdst = dst;
    it->tw = (uint32_t)src | (uint32_t)(dst < 0 ? 0 : dst) << 6 | (uint32_t)(op == 2 ? 0 : unit) << 11 |
             (uint32_t)op << 15;
    use_temp(c, src);
    if (dst >= 0)
        use_temp(c, dst);
    if (op != 2)
        c->o->tex_units |= 1u << (unit & 15);
}

static void inst(cc *c, const pir_inst *in)
{
    opd a, b, e;
    int d, sat = in->sat;
    unsigned m;
    const int ns = pir_op_srcs(in->op);
    c->scratch = c->scratch0;
    a = source(c, in->s[0]);
    b = ns > 1 ? source(c, in->s[1]) : ZERO();
    e = ns > 2 ? source(c, in->s[2]) : ZERO();
    if (in->op == PIR_KIL) {
        tex_item(c, 2, 0, as_temp(c, a), -1);
        return;
    }
    if (in->d.file == PIR_OUTPUT) {
        if (in->d.index == PIR_FO_DEPTH) {
            if (c->od < 0)
                c->od = c->scratch0++, c->scratch = c->scratch0;
            d = c->od;
        } else {
            if (c->oc < 0)
                c->oc = c->scratch0++, c->scratch = c->scratch0;
            d = c->oc;
        }
    } else
        d = c->base_t + in->d.index;
    m = in->d.mask & 15u;
    switch (in->op) {
    case PIR_NOP: break;
    case PIR_MOV: vec(c, RO_MAD, AO_MAD, d, m, sat, &a, NULL, NULL); c->it[c->n - 1].s.rarg[1] = RS_ONE,
                  c->it[c->n - 1].s.aarg[1] = AS_ONE; break;
    case PIR_ABS: { const opd o = ABS(a), one = ONE(); vec(c, RO_MAD, AO_MAD, d, m, sat, &o, &one, NULL); break; }
    case PIR_ADD: { const opd one = ONE(); vec(c, RO_MAD, AO_MAD, d, m, sat, &a, &one, &b); break; }
    case PIR_SUB: { const opd one = ONE(), nb = NEG(b); vec(c, RO_MAD, AO_MAD, d, m, sat, &a, &one, &nb); break; }
    case PIR_MUL: vec(c, RO_MAD, AO_MAD, d, m, sat, &a, &b, NULL); break;
    case PIR_MAD: vec(c, RO_MAD, AO_MAD, d, m, sat, &a, &b, &e); break;
    case PIR_MIN: vec(c, RO_MIN, AO_MIN, d, m, sat, &a, &b, NULL); break;
    case PIR_MAX: vec(c, RO_MAX, AO_MAX, d, m, sat, &a, &b, NULL); break;
    case PIR_CMP: vec(c, RO_CMP, AO_CMP, d, m, sat, &e, &b, &a); break;       /* (C >= 0 ? A : B) */
    case PIR_FRC: vec(c, RO_FRC, AO_FRC, d, m, sat, &a, NULL, NULL); break;
    case PIR_FLR: {
        const int t = scratch(c);
        const opd one = ONE(), nt = NEG(T(t));
        vec(c, RO_FRC, AO_FRC, t, m, 0, &a, NULL, NULL);
        vec(c, RO_MAD, AO_MAD, d, m, sat, &a, &one, &nt);
        break;
    }
    case PIR_SGE: case PIR_SLT: {
        const int t = scratch(c);
        const opd one = ONE(), nb = NEG(b), z = ZERO(), tt = T(t);
        vec(c, RO_MAD, AO_MAD, t, m, 0, &a, &one, &nb);
        if (in->op == PIR_SGE)
            vec(c, RO_CMP, AO_CMP, d, m, sat, &one, &z, &tt);
        else
            vec(c, RO_CMP, AO_CMP, d, m, sat, &z, &one, &tt);
        break;
    }
    case PIR_LRP: {                                 /* a (b - c) + c */
        const int t = scratch(c);
        const opd one = ONE(), ne = NEG(e), tt = T(t);
        vec(c, RO_MAD, AO_MAD, t, m, 0, &b, &one, &ne);
        vec(c, RO_MAD, AO_MAD, d, m, sat, &a, &tt, &e);
        break;
    }
    case PIR_DP3: dot(c, d, m, sat, a, b, 0, 0); break;
    case PIR_DP4: dot(c, d, m, sat, a, b, 1, 1); break;
    case PIR_DPH: dot(c, d, m, sat, a, b, 2, 1); break;
    case PIR_XPD: {                                 /* a.yzx b.zxy - a.zxy b.yzx; w 1 */
        const int t = scratch(c);
        opd ta, tb, p, q;
        ta = T(as_temp(c, a)), tb = T(as_temp(c, b));
        p = SW(ta, 2, 0, 1, 3), q = SW(tb, 1, 2, 0, 3);
        vec(c, RO_MAD, AO_MAD, t, 7u, 0, &p, &q, NULL);
        {
            const opd p2 = SW(ta, 1, 2, 0, 3), q2 = SW(tb, 2, 0, 1, 3), nt = NEG(T(t)), one = ONE();
            vec(c, RO_MAD, AO_MAD, d, m & 7u, sat, &p2, &q2, &nt);
            if (m & 8u)
                vec(c, RO_MAD, AO_MAD, d, 8u, sat, &one, &one, NULL);
        }
        break;
    }
    case PIR_DST: {                                 /* (1, a.y b.y, a.z, b.w) */
        opd one, ay, by, az, bw;
        a = unalias(c, a, d), b = unalias(c, b, d);
        one = ONE(), ay = REP(a, 1), by = REP(b, 1), az = REP(a, 2), bw = REP(b, 3);
        if (m & 1u) vec(c, RO_MAD, AO_MAD, d, 1u, sat, &one, &one, NULL);
        if (m & 2u) vec(c, RO_MAD, AO_MAD, d, 2u, sat, &ay, &by, NULL);
        if (m & 4u) vec(c, RO_MAD, AO_MAD, d, 4u, sat, &az, &one, NULL);
        if (m & 8u) vec(c, RO_MAD, AO_MAD, d, 8u, sat, &bw, &one, NULL);
        break;
    }
    case PIR_EX2: scal(c, AO_EX2, d, m, sat, a); break;
    case PIR_LG2: scal(c, AO_LG2, d, m, sat, ABS(a)); break;      /* (ARB's: of |x|) */
    case PIR_RCP: scal(c, AO_RCP, d, m, sat, a); break;
    case PIR_RSQ: scal(c, AO_RSQ, d, m, sat, ABS(a)); break;
    case PIR_POW: {                                 /* 2^(b log2 a) */
        const int t = scratch(c);
        const opd tw = REP(T(t), 3), bx = REP(b, 0);
        scal(c, AO_LG2, t, 8u, 0, a);
        vec(c, RO_MAD, AO_MAD, t, 8u, 0, &tw, &bx, NULL);
        scal(c, AO_EX2, d, m, sat, tw);
        break;
    }
    case PIR_LIT: {                                 /* (1, max(x, 0), x > 0 ? max(y, 0)^clamp(w) : 0, 1) */
        int t, u, kc;
        opd ax, ay, aw, z, one, tw, uw, hi, lo, nax;
        a = unalias(c, a, d);
        t = scratch(c), u = scratch(c), kc = lit_slot(c, 128.0f, -128.0f, 0.0f, 0.0f);
        ax = REP(a, 0), ay = REP(a, 1), aw = REP(a, 3), z = ZERO(), one = ONE();
        tw = REP(T(t), 3), uw = REP(T(u), 3), hi = REP(K(kc), 0), lo = REP(K(kc), 1), nax = NEG(ax);
        if (m & 4u) {
            vec(c, RO_MAX, AO_MAX, t, 8u, 0, &ay, &z, NULL);
            scal(c, AO_LG2, t, 8u, 0, tw);
            vec(c, RO_MAX, AO_MAX, u, 8u, 0, &aw, &lo, NULL);
            vec(c, RO_MIN, AO_MIN, u, 8u, 0, &uw, &hi, NULL);
            vec(c, RO_MAD, AO_MAD, t, 8u, 0, &tw, &uw, NULL);
            scal(c, AO_EX2, t, 8u, 0, tw);
            vec(c, RO_CMP, AO_CMP, d, 4u, sat, &z, &tw, &nax);    /* (-x >= 0 ? 0 : the power) */
        }
        if (m & 2u) vec(c, RO_MAX, AO_MAX, d, 2u, sat, &ax, &z, NULL);
        if (m & 9u) vec(c, RO_MAD, AO_MAD, d, m & 9u, sat, &one, &one, NULL);
        break;
    }
    case PIR_SIN: trig(c, 0, d, m, sat, a); break;
    case PIR_COS: trig(c, 1, d, m, sat, a); break;
    case PIR_SCS:
        a = unalias(c, a, d);
        if (m & 1u) trig(c, 1, d, 1u, sat, a);
        if (m & 2u) trig(c, 0, d, 2u, sat, a);
        break;
    case PIR_TEX: case PIR_TXB: case PIR_TXP: {
        const int op = in->op == PIR_TEX ? 1 : in->op == PIR_TXP ? 3 : 4;
        int src, dst;
        if (in->target >= PIR_TEX_SHADOW1D) {
            fail(c, "a shadow target (the R300 family compares in its programs: not yet)");
            break;
        }
        if (in->target == PIR_TEX_RECT) {       /* (D10b: the chip's coordinates normalized: s, t times 1/w, 1/h) */
            const int t = scratch(c), ks = rect_slot(c, (int)in->unit);
            const opd one = ONE(), kk = K(ks);
            vec(c, RO_MAD, AO_MAD, t, 15u, 0, &a, &one, NULL);
            vec(c, RO_MAD, AO_MAD, t, 3u, 0, &a, &kk, NULL);
            a = T(t);
        }
        src = as_temp(c, a);
        dst = in->d.file == PIR_TEMP && m == 15u ? d : scratch(c);
        tex_item(c, op, in->unit, src, dst);
        if (dst != d) {
            const opd one = ONE(), td = T(dst);
            vec(c, RO_MAD, AO_MAD, d, m, sat, &td, &one, NULL);
        } else if (sat) {
            const opd one = ONE(), td = T(dst);
            vec(c, RO_MAD, AO_MAD, d, 15u, 1, &td, &one, NULL);
        }
        break;
    }
    default:
        fail(c, "an instruction the R300 family's programs don't take");
        break;
    }
}

/* ---- Nodes and words ---------------------------------------------------------------------------------------- */

static uint64_t bit(int t) { return t >= 0 && t < 64 ? (uint64_t)1 << t : 0; }

static void slot_rw(const slot *s, uint64_t *rd, uint64_t *wr)
{
    int i;
    for (i = 0; i < s->nport; i++)
        if (!(s->port[i] & CONSTF))
            *rd |= bit((int)s->port[i]);
    if (s->rwm)
        *wr |= bit(s->rdst);
    if (s->awm)
        *wr |= bit(s->adst);
}

static void encode(const slot *s, uint32_t w[4])
{
    w[0] = s->port[0] | s->port[1] << 6 | s->port[2] << 12 | (uint32_t)(s->rdst & 31) << 18 | (s->rwm & 7u) << 23 |
           (s->row & 7u) << 26;
    w[1] = s->rarg[0] | s->rarg[1] << 7 | s->rarg[2] << 14 | (uint32_t)s->rop << 23 | (uint32_t)s->romod << 27 |
           (s->rcl ? 1u << 30 : 0u);
    w[2] = s->port[0] | s->port[1] << 6 | s->port[2] << 12 | (uint32_t)(s->adst & 31) << 18 | (s->awm ? 1u << 23 : 0u) |
           (s->aout ? 1u << 24 : 0u) | (s->adepth ? 1u << 27 : 0u);
    w[3] = s->aarg[0] | s->aarg[1] << 7 | s->aarg[2] << 14 | (uint32_t)s->aop << 23 | (uint32_t)s->aomod << 27 |
           (s->acl ? 1u << 30 : 0u);
}

/* ---- Pairing (Mesa's scheduler's main gain, in a small form) ----------------------------------------------- */

static int rgb_free(const slot *s)
{
    return !s->rwm && !s->row && s->rop != RO_DP3 && s->rop != RO_DP4;
}
static int alpha_free(const slot *s)
{
    return !s->awm && !s->aout && !s->adepth && s->rop != RO_REPL && s->aop != AO_DP;
}
static int has_result(const slot *s) { return s->row || s->aout || s->adepth; }

/* A selector's port (-1: none) and the selector with another port */
static int rsel_port(uint32_t a)
{
    const uint32_t k = a & 31u;
    return k < 12 ? (int)(k / 4) : k < 15 ? (int)k - 12 : k < 20 ? -1 : k < 23 ? -1 : k < 26 ? (int)k - 23 :
           k < 29 ? (int)k - 26 : (int)k - 29;
}
static uint32_t rsel_move(uint32_t a, int p)
{
    const uint32_t k = a & 31u, m = a & ~31u;
    if (k < 12) return m | (4u * (uint32_t)p + k % 4);
    if (k < 15) return m | (12u + (uint32_t)p);
    if (k < 23) return a;
    if (k < 26) return m | (23u + (uint32_t)p);
    if (k < 29) return m | (26u + (uint32_t)p);
    return m | (29u + (uint32_t)p);
}
static int asel_port(uint32_t a)
{
    const uint32_t k = a & 31u;
    return k < 9 ? (int)(k / 3) : k < 12 ? (int)k - 9 : -1;
}
static uint32_t asel_move(uint32_t a, int p)
{
    const uint32_t k = a & 31u, m = a & ~31u;
    if (k < 9) return m | (3u * (uint32_t)p + k % 3);
    if (k < 12) return m | (9u + (uint32_t)p);
    return a;
}

/* d's ports, then the ports of src's half (alpha: 1) added, its selectors moved: 0, or -1 when they don't fit */
static int take_half(slot *d, const slot *src, int alpha)
{
    uint32_t port[3];
    int n = d->nport, i, j;
    uint32_t args[3];
    memcpy(port, d->port, sizeof port);
    for (i = 0; i < 3; i++) {
        const uint32_t a = alpha ? src->aarg[i] : src->rarg[i];
        const int sp = alpha ? asel_port(a) : rsel_port(a);
        int np;
        if (sp < 0) {
            args[i] = a;
            continue;
        }
        for (np = 0; np < n && port[np] != src->port[sp]; np++)
            ;
        if (np == n) {
            if (n == 3)
                return -1;
            port[n++] = src->port[sp];
        }
        args[i] = alpha ? asel_move(a, np) : rsel_move(a, np);
    }
    memcpy(d->port, port, sizeof port), d->nport = n;
    for (j = 0; j < 3; j++) {
        if (alpha) d->aarg[j] = args[j];
        else d->rarg[j] = args[j];
    }
    if (alpha)
        d->aop = src->aop, d->adst = src->adst, d->awm = src->awm, d->acl = src->acl, d->aomod = src->aomod;
    else
        d->rop = src->rop, d->rdst = src->rdst, d->rwm = src->rwm, d->rcl = src->rcl, d->romod = src->romod;
    return 0;
}

#define PAIR_WINDOW 12
static void pair_items(cc *c)
{
    int i, j, k;
    for (i = 0; i < c->n; i++) {
        item *a = &c->it[i];
        if (a->tex || a->dead || has_result(&a->s))
            continue;
        if (!rgb_free(&a->s) && !alpha_free(&a->s))
            continue;
        for (j = i + 1; j < c->n && j <= i + PAIR_WINDOW; j++) {
            item *b = &c->it[j];
            uint64_t rd = 0, wr = 0, brd = 0, bwr = 0;
            int ok;
            if (b->tex)
                break;
            if (b->dead)
                continue;
            slot_rw(&b->s, &brd, &bwr);
            ok = !has_result(&b->s) && ((alpha_free(&a->s) && rgb_free(&b->s) && !rgb_free(&a->s) &&
                                          !alpha_free(&b->s)) ||
                                         (rgb_free(&a->s) && alpha_free(&b->s) && !alpha_free(&a->s) &&
                                          !rgb_free(&b->s)));
            /* (b moves up past a and everything between: it reads nothing they write; between them, nothing
             * reads or writes what it writes) */
            if (ok) {
                slot_rw(&a->s, &rd, &wr);
                if (brd & wr)
                    ok = 0;
                for (k = i + 1; k < j && ok; k++) {
                    uint64_t krd = 0, kwr = 0;
                    if (c->it[k].dead)
                        continue;
                    slot_rw(&c->it[k].s, &krd, &kwr);
                    if ((brd & kwr) || (bwr & (krd | kwr)))
                        ok = 0;
                }
            }
            if (ok) {
                slot m = a->s;
                if (take_half(&m, &b->s, alpha_free(&a->s)) == 0) {
                    a->s = m;
                    b->dead = 1;
                    break;
                }
            }
            /* (b stays: later ones may still move past it if it doesn't block them) */
        }
    }
}

int r300_fp_compile(const pir_prog *p, r300_fp *o)
{
    static cc *c;                               /* (large: made at the first compile, not in the BSS) */
    int i, k, node, first_tex[4], first_alu[4], node_tex[4], node_alu[4];
    uint64_t alu_rd = 0, alu_wr = 0, tex_wr = 0;
    memset(o, 0, sizeof *o);
    if (!c && !(c = (cc *)malloc(sizeof *c))) {
        o->error = "out of memory";
        return -1;
    }
    memset(c, 0, sizeof *c);
    c->o = o, c->p = p;
    c->oc = c->od = -1;
    c->maxtemp = 0;
    for (i = 0; i < PIR_MAX_CONSTS; i++)
        c->kslot[i] = -1;
    for (i = 0; i < PIR_FI_COUNT; i++)
        o->in_temp[i] = -1;
    if (p->kind != PIR_FRAGMENT) {
        o->error = "not a fragment program";
        return -1;
    }
    if (p->inputs >> PIR_FI_WPOS & 1u) {
        o->error = "fragment.position (not yet on the R300 family)";
        return -1;
    }
    for (i = 0; i < PIR_FI_COUNT; i++)                  /* (the inputs read, each into a temp of its own) */
        if (p->inputs >> i & 1u) {
            o->in_temp[i] = (int8_t)o->nin;
            use_temp(c, o->nin++);
        }
    if (o->nin > 8) {
        o->error = "more than eight inputs (the rasteriser's eight interpolators: colours and sets alike)";
        return -1;
    }
    if (!o->nin) {                                      /* (none read: the colour delivered all the same) */
        o->in_temp[PIR_FI_COL0] = 0;
        o->nin = 1;
    }
    c->base_t = o->nin;
    c->scratch0 = c->base_t + p->ntemps;
    c->scratch = c->scratch0;
    for (i = 0; i < p->n && !c->bad; i++)
        inst(c, &p->ins[i]);
    if (!c->bad) {                                      /* the results out */
        item *it;
        opd col = c->oc >= 0 ? T(c->oc) : ZERO();
        if (c->oc < 0)
            col.sel[3] = S_1;                           /* (no colour written: (0, 0, 0, 1)) */
        it = new_item(c, 0);
        it->s.rarg[0] = rgb_arg(c, &it->s, &col), it->s.rarg[1] = RS_ONE, it->s.row = 7u;
        it->s.aarg[0] = a_arg(c, &it->s, &col, 3), it->s.aarg[1] = AS_ONE, it->s.aout = 1;
        if (c->od >= 0) {
            const opd dz = REP(T(c->od), 2);
            it = new_item(c, 0);
            it->s.aarg[0] = a_arg(c, &it->s, &dz, 0), it->s.aarg[1] = AS_ONE, it->s.adepth = 1;
            o->writes_depth = 1;
        }
    }
    if (c->bad)
        return -1;
    pair_items(c);
    /* the nodes: texture instructions ahead of their node's ALU instructions where nothing there feeds them */
    node = 0;
    memset(first_tex, 0, sizeof first_tex), memset(first_alu, 0, sizeof first_alu);
    memset(node_tex, 0, sizeof node_tex), memset(node_alu, 0, sizeof node_alu);
    {
        int (*tex_at)[MAX_ITEMS] = c->tex_at, (*alu_at)[MAX_ITEMS] = c->alu_at;
        for (i = 0; i < c->n; i++) {
            const item *it = &c->it[i];
            if (it->dead)
                continue;
            if (it->tex) {
                const int hoist = !(alu_wr & bit(it->tsrc)) && !(tex_wr & bit(it->tsrc)) &&
                                  (it->tdst < 0 || !((alu_rd | alu_wr) & bit(it->tdst)));
                if (!hoist) {                   /* (a dependent read: the next node) */
                    if (node == R300FP_NODES - 1) {
                        o->error = "more than four texture indirections";
                        return -1;
                    }
                    node++;
                    alu_rd = alu_wr = tex_wr = 0;
                }
                tex_at[node][node_tex[node]++] = i;
                if (it->tdst >= 0)
                    tex_wr |= bit(it->tdst);
            } else {
                alu_at[node][node_alu[node]++] = i;
                slot_rw(&it->s, &alu_rd, &alu_wr);
            }
        }
        o->nodes = node + 1;
        for (k = 0; k < o->nodes; k++) {
            first_tex[k] = o->ntex, first_alu[k] = o->nalu;
            for (i = 0; i < node_tex[k]; i++) {
                if (o->ntex >= R300FP_TEX) {
                    o->error = "more than 32 texture instructions";
                    return -1;
                }
                o->tex[o->ntex++] = c->it[tex_at[k][i]].tw;
            }
            if (!node_alu[k]) {                         /* (a node's ALU block can't be empty: a NOP) */
                slot nop;
                memset(&nop, 0, sizeof nop);
                nop.rarg[0] = nop.rarg[1] = nop.rarg[2] = RS_ZERO, nop.aarg[0] = nop.aarg[1] = nop.aarg[2] = AS_ZERO;
                if (o->nalu >= R300FP_ALU) {
                    o->error = "more than 64 ALU instructions";
                    return -1;
                }
                encode(&nop, o->alu[o->nalu++]);
            }
            for (i = 0; i < node_alu[k]; i++) {
                if (o->nalu >= R300FP_ALU) {
                    o->error = "more than 64 ALU instructions";
                    return -1;
                }
                encode(&c->it[alu_at[k][i]].s, o->alu[o->nalu++]);
            }
            o->code_addr[k] = (uint32_t)first_alu[k] | (uint32_t)(o->nalu - first_alu[k] - 1) << 6 |
                              (uint32_t)(node_tex[k] ? first_tex[k] : 0) << 12 |
                              (uint32_t)(node_tex[k] ? node_tex[k] - 1 : 0) << 17;
        }
    }
    o->code_addr[o->nodes - 1] |= 1u << 22 | (o->writes_depth ? 1u << 23 : 0u);     /* RGBA_OUT, W_OUT */
    if (o->nodes < 4) {                                 /* (the chip runs the last nodes: Mesa's shift) */
        const int sh = 4 - o->nodes;
        for (k = o->nodes - 1; k >= 0; k--)
            o->code_addr[k + sh] = o->code_addr[k];
        for (k = 0; k < sh; k++)
            o->code_addr[k] = 0;
    }
    o->config = (uint32_t)(o->nodes - 1) | (node_tex[0] ? 1u << 3 : 0u);
    o->code_offset = (uint32_t)(o->nalu - 1) << 6 | (uint32_t)(o->ntex ? o->ntex - 1 : 0) << 18;
    o->pixsize = c->maxtemp;
    return 0;
}

void r300_fp_consts(const r300_fp *o, const float (*k)[4], float out[R300FP_CONSTS][4])
{
    int i;
    for (i = 0; i < o->nconst; i++)
        if (o->kidx[i] >= 0)
            memcpy(out[i], k[o->kidx[i]], sizeof out[i]);
        else
            memcpy(out[i], o->klit[i], sizeof out[i]);
}
