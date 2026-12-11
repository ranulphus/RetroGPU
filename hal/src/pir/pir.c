/* pir.c - the program IR (pir.h): making programs, running them, renumbering their temps. */
#include "pir/pir.h"
#include "mga/x87math.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* (2^x and log2 x as such: F2XM1 and FYL2X under DJGPP, mga/x87math.h. log2 of a power of two is exact, so LOG's
 * exponent is the power's, where logf(x) / ln 2 had come out a little under for some) */
static float ex2(float x) { return mga_exp2f(x); }
static float lg2(float x) { return mga_log2f(x); }

/* ---- The opcodes ---------------------------------------------------------------------------------------------- */

static const struct { const char *name; uint8_t srcs, scalar; } ops[PIR_OP_COUNT] = {
    [PIR_NOP] = { "NOP", 0, 0 }, [PIR_ABS] = { "ABS", 1, 0 }, [PIR_ADD] = { "ADD", 2, 0 }, [PIR_ARL] = { "ARL", 1, 1 },
    [PIR_DP3] = { "DP3", 2, 0 }, [PIR_DP4] = { "DP4", 2, 0 }, [PIR_DPH] = { "DPH", 2, 0 }, [PIR_DST] = { "DST", 2, 0 },
    [PIR_EX2] = { "EX2", 1, 1 }, [PIR_EXP] = { "EXP", 1, 1 }, [PIR_FLR] = { "FLR", 1, 0 }, [PIR_FRC] = { "FRC", 1, 0 },
    [PIR_LG2] = { "LG2", 1, 1 }, [PIR_LIT] = { "LIT", 1, 0 }, [PIR_LOG] = { "LOG", 1, 1 }, [PIR_MAD] = { "MAD", 3, 0 },
    [PIR_MAX] = { "MAX", 2, 0 }, [PIR_MIN] = { "MIN", 2, 0 }, [PIR_MOV] = { "MOV", 1, 0 }, [PIR_MUL] = { "MUL", 2, 0 },
    [PIR_POW] = { "POW", 2, 1 }, [PIR_RCP] = { "RCP", 1, 1 }, [PIR_RSQ] = { "RSQ", 1, 1 }, [PIR_SGE] = { "SGE", 2, 0 },
    [PIR_SLT] = { "SLT", 2, 0 }, [PIR_SUB] = { "SUB", 2, 0 }, [PIR_XPD] = { "XPD", 2, 0 }, [PIR_CMP] = { "CMP", 3, 0 },
    [PIR_COS] = { "COS", 1, 1 }, [PIR_KIL] = { "KIL", 1, 0 }, [PIR_LRP] = { "LRP", 3, 0 }, [PIR_SCS] = { "SCS", 1, 1 },
    [PIR_SIN] = { "SIN", 1, 1 }, [PIR_TEX] = { "TEX", 1, 0 }, [PIR_TXB] = { "TXB", 1, 0 }, [PIR_TXP] = { "TXP", 1, 0 },
};

int pir_op_srcs(int op) { return op >= 0 && op < PIR_OP_COUNT ? ops[op].srcs : 0; }
int pir_op_scalar(int op) { return op >= 0 && op < PIR_OP_COUNT ? ops[op].scalar : 0; }
const char *pir_op_name(int op) { return op >= 0 && op < PIR_OP_COUNT && ops[op].name ? ops[op].name : "?"; }

/* ---- Making programs ------------------------------------------------------------------------------------------ */

void pir_init(pir_prog *p, int kind)
{
    memset(p, 0, sizeof *p);
    p->kind = kind;
}

pir_src pir_s(int file, int index)
{
    pir_src s;
    s.file = (uint8_t)file, s.rel = 0, s.index = (int16_t)index, s.swz = PIR_SWZ_XYZW, s.neg = 0;
    return s;
}

static int sel(uint16_t swz, int c) { return (int)(swz >> (4 * c) & 15u); }

pir_src pir_sw(pir_src s, int x, int y, int z, int w)
{
    const int want[4] = { x, y, z, w };
    pir_src r = s;
    int c;
    r.swz = 0, r.neg = 0;
    for (c = 0; c < 4; c++) {
        int t = want[c], v = t <= PIR_W ? sel(s.swz, t) : t;
        r.swz |= (uint16_t)(v << (4 * c));
        if (t <= PIR_W && (s.neg >> t & 1u) && v <= PIR_W)
            r.neg |= (uint8_t)(1u << c);
    }
    return r;
}

pir_src pir_neg(pir_src s) { s.neg ^= 15u; return s; }
pir_src pir_scalar(pir_src s, int c) { return pir_sw(s, c, c, c, c); }

pir_dst pir_d(int file, int index, unsigned mask)
{
    pir_dst d;
    d.file = (uint8_t)file, d.index = (int16_t)index, d.mask = (uint8_t)(mask & 15u);
    return d;
}

static void note_src(pir_prog *p, const pir_src *s)
{
    if (s->file == PIR_TEMP && s->index >= p->ntemps)
        p->ntemps = s->index + 1;
    else if (s->file == PIR_INPUT && s->index >= 0 && s->index < 32)
        p->inputs |= 1u << s->index;
    else if (s->file == PIR_CONST && !s->rel && s->index >= p->nconsts)
        p->nconsts = s->index + 1;
    if (s->rel)
        p->uses_addr = 1;
}

int pir_emit(pir_prog *p, int op, pir_dst d, pir_src a, pir_src b, pir_src c)
{
    pir_inst *in;
    int i;
    if (p->n >= PIR_MAX_INST)
        return -1;
    in = &p->ins[p->n];
    memset(in, 0, sizeof *in);
    in->op = (uint8_t)op, in->d = d, in->s[0] = a, in->s[1] = b, in->s[2] = c;
    for (i = 0; i < pir_op_srcs(op); i++)
        note_src(p, &in->s[i]);
    if ((d.file == PIR_TEMP && d.index >= PIR_MAX_VTEMPS) || p->ntemps >= PIR_MAX_VTEMPS)
        return -1;
    if (d.file == PIR_TEMP && d.index >= p->ntemps)
        p->ntemps = d.index + 1;
    else if (d.file == PIR_OUTPUT && d.index >= 0 && d.index < 32)
        p->outputs |= 1u << d.index;
    else if (d.file == PIR_ADDR)
        p->uses_addr = 1;
    return p->n++;
}

int pir_emit_sat(pir_prog *p, int op, pir_dst d, pir_src a, pir_src b, pir_src c)
{
    int i = pir_emit(p, op, d, a, b, c);
    if (i >= 0)
        p->ins[i].sat = 1;
    return i;
}

int pir_temp(pir_prog *p) { return p->ntemps < PIR_MAX_VTEMPS ? p->ntemps++ : PIR_MAX_VTEMPS; }

/* ---- Running programs ----------------------------------------------------------------------------------------- */

void pir_eval(int op, const float a[4], const float b[4], const float c[4], float r[4])
{
    int i;
    float x;
    switch (op) {
    case PIR_ABS: for (i = 0; i < 4; i++) r[i] = fabsf(a[i]); break;
    case PIR_ADD: for (i = 0; i < 4; i++) r[i] = a[i] + b[i]; break;
    case PIR_SUB: for (i = 0; i < 4; i++) r[i] = a[i] - b[i]; break;
    case PIR_MUL: for (i = 0; i < 4; i++) r[i] = a[i] * b[i]; break;
    case PIR_MAD: for (i = 0; i < 4; i++) r[i] = a[i] * b[i] + c[i]; break;
    case PIR_MIN: for (i = 0; i < 4; i++) r[i] = a[i] < b[i] ? a[i] : b[i]; break;
    case PIR_MAX: for (i = 0; i < 4; i++) r[i] = a[i] > b[i] ? a[i] : b[i]; break;
    case PIR_MOV: for (i = 0; i < 4; i++) r[i] = a[i]; break;
    case PIR_SGE: for (i = 0; i < 4; i++) r[i] = a[i] >= b[i] ? 1.0f : 0.0f; break;
    case PIR_SLT: for (i = 0; i < 4; i++) r[i] = a[i] < b[i] ? 1.0f : 0.0f; break;
    case PIR_FLR: for (i = 0; i < 4; i++) r[i] = floorf(a[i]); break;
    case PIR_FRC: for (i = 0; i < 4; i++) r[i] = a[i] - floorf(a[i]); break;
    case PIR_CMP: for (i = 0; i < 4; i++) r[i] = a[i] < 0 ? b[i] : c[i]; break;
    case PIR_LRP: for (i = 0; i < 4; i++) r[i] = a[i] * b[i] + (1.0f - a[i]) * c[i]; break;
    case PIR_DP3: x = a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; r[0] = r[1] = r[2] = r[3] = x; break;
    case PIR_DP4: x = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; r[0] = r[1] = r[2] = r[3] = x; break;
    case PIR_DPH: x = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + b[3]; r[0] = r[1] = r[2] = r[3] = x; break;
    case PIR_DST: r[0] = 1.0f, r[1] = a[1] * b[1], r[2] = a[2], r[3] = b[3]; break;
    case PIR_XPD:
        r[0] = a[1] * b[2] - a[2] * b[1], r[1] = a[2] * b[0] - a[0] * b[2], r[2] = a[0] * b[1] - a[1] * b[0];
        r[3] = 1.0f;
        break;
    case PIR_EX2: x = ex2(a[0]); r[0] = r[1] = r[2] = r[3] = x; break;
    case PIR_LG2: x = lg2(fabsf(a[0])); r[0] = r[1] = r[2] = r[3] = x; break;
    case PIR_RCP: x = 1.0f / a[0]; r[0] = r[1] = r[2] = r[3] = x; break;
    case PIR_RSQ: x = 1.0f / mga_sqrtf(fabsf(a[0])); r[0] = r[1] = r[2] = r[3] = x; break;
    case PIR_POW: x = mga_powf(a[0], b[0]); r[0] = r[1] = r[2] = r[3] = x; break;
    case PIR_COS: x = mga_cosf(a[0]); r[0] = r[1] = r[2] = r[3] = x; break;
    case PIR_SIN: x = mga_sinf(a[0]); r[0] = r[1] = r[2] = r[3] = x; break;
    case PIR_SCS: r[0] = mga_cosf(a[0]), r[1] = mga_sinf(a[0]), r[2] = r[3] = 0.0f; break;
    case PIR_EXP:
        x = floorf(a[0]);
        r[0] = ex2(x), r[1] = a[0] - x, r[2] = ex2(a[0]), r[3] = 1.0f;
        break;
    case PIR_LOG:
        x = fabsf(a[0]);
        if (x == 0)
            r[0] = r[2] = (float)-HUGE_VAL, r[1] = 0.0f;
        else {
            float e = floorf(lg2(x));
            r[0] = e, r[1] = x / ex2(e), r[2] = lg2(x);
        }
        r[3] = 1.0f;
        break;
    case PIR_LIT: {
        /* (GL_ARB_vertex_program's: x and y at least 0, the exponent clamped within +-128; 0^0 = 1) */
        float lx = a[0] > 0 ? a[0] : 0.0f, ly = a[1] > 0 ? a[1] : 0.0f, w = a[3];
        w = w > 128.0f ? 128.0f : w < -128.0f ? -128.0f : w;
        r[0] = 1.0f, r[1] = lx, r[2] = lx > 0 ? (ly == 0 && w == 0 ? 1.0f : mga_powf(ly, w)) : 0.0f, r[3] = 1.0f;
        break;
    }
    default: r[0] = r[1] = r[2] = r[3] = 0.0f; break;
    }
}

static void fetch(const pir_prog *p, const pir_env *e, const float (*t)[4], int addr, const pir_src *s, float v[4])
{
    const float *reg;
    static const float zero[4];
    int c, i = s->index;
    (void)p;
    switch (s->file) {
    case PIR_TEMP: reg = (i >= 0 && i < PIR_MAX_VTEMPS) ? t[i] : zero; break;
    case PIR_INPUT: reg = (i >= 0 && i < 32) ? e->in[i] : zero; break;
    case PIR_CONST:
        if (s->rel)
            i += addr;
        reg = (i >= 0 && i < PIR_MAX_CONSTS) ? e->k[i] : zero;
        break;
    default: reg = zero; break;
    }
    for (c = 0; c < 4; c++) {
        int k = sel(s->swz, c);
        float x = k <= PIR_W ? reg[k] : k == PIR_ONE ? 1.0f : 0.0f;
        v[c] = (s->neg >> c & 1u) ? -x : x;
    }
}

int pir_run(const pir_prog *p, pir_env *e)
{
    static float t[PIR_MAX_VTEMPS][4];
    int pc, addr = 0, c;
    memset(t, 0, sizeof(float) * 4 * (size_t)(p->ntemps < PIR_MAX_VTEMPS ? p->ntemps : PIR_MAX_VTEMPS));
    e->killed = 0;
    for (pc = 0; pc < p->n; pc++) {
        const pir_inst *in = &p->ins[pc];
        float a[4] = { 0, 0, 0, 0 }, b[4] = { 0, 0, 0, 0 }, cc[4] = { 0, 0, 0, 0 }, r[4];
        float *dst;
        const int ns = pir_op_srcs(in->op);
        if (in->op == PIR_NOP)
            continue;
        if (ns > 0) fetch(p, e, (const float (*)[4])t, addr, &in->s[0], a);
        if (ns > 1) fetch(p, e, (const float (*)[4])t, addr, &in->s[1], b);
        if (ns > 2) fetch(p, e, (const float (*)[4])t, addr, &in->s[2], cc);
        switch (in->op) {
        case PIR_KIL:
            if (a[0] < 0 || a[1] < 0 || a[2] < 0 || a[3] < 0) {
                e->killed = 1;
                return 0;
            }
            continue;
        case PIR_ARL:
            addr = (int)floorf(a[0]);
            continue;
        case PIR_TEX: case PIR_TXB: case PIR_TXP:
            if (in->op == PIR_TXP && a[3] != 0)
                a[0] /= a[3], a[1] /= a[3], a[2] /= a[3];
            if (!e->sample)
                return -1;
            e->sample(e, in->unit, in->target, in->op, a, r);
            break;
        default:
            if (in->op >= PIR_OP_COUNT)
                return -1;
            pir_eval(in->op, a, b, cc, r);
            break;
        }
        if (in->sat)
            for (c = 0; c < 4; c++)
                r[c] = r[c] < 0 ? 0.0f : r[c] > 1 ? 1.0f : r[c];
        if (in->d.file == PIR_TEMP && in->d.index >= 0 && in->d.index < PIR_MAX_VTEMPS)
            dst = t[in->d.index];
        else if (in->d.file == PIR_OUTPUT && in->d.index >= 0 && in->d.index < 32)
            dst = e->out[in->d.index];
        else
            continue;
        for (c = 0; c < 4; c++)
            if (in->d.mask >> c & 1u)
                dst[c] = r[c];
    }
    return 0;
}

static void fetch_q(const pir_quad *q, const float (*t)[4], int px, const pir_src *s, float v[4])
{
    static const float zero[4];
    const float *reg;
    int c, i = s->index;
    switch (s->file) {
    case PIR_TEMP: reg = (i >= 0 && i < PIR_MAX_VTEMPS) ? t[i] : zero; break;
    case PIR_INPUT: reg = (i >= 0 && i < 32) ? q->in[px][i] : zero; break;
    case PIR_CONST: reg = (i >= 0 && i < PIR_MAX_CONSTS) ? q->k[i] : zero; break;
    default: reg = zero; break;
    }
    for (c = 0; c < 4; c++) {
        int k = sel(s->swz, c);
        float x = k <= PIR_W ? reg[k] : k == PIR_ONE ? 1.0f : 0.0f;
        v[c] = (s->neg >> c & 1u) ? -x : x;
    }
}

int pir_run_quad(const pir_prog *p, pir_quad *q)
{
    static float (*t)[PIR_MAX_VTEMPS][4];      /* (64 KB: allocated at the first quad, not in every program's .bss) */
    const size_t nt = (size_t)(p->ntemps < PIR_MAX_VTEMPS ? p->ntemps : PIR_MAX_VTEMPS);
    int pc, px, c;
    if (!t && !(t = (float (*)[PIR_MAX_VTEMPS][4])malloc(4 * sizeof *t)))
        return -1;
    for (px = 0; px < 4; px++)
        memset(t[px], 0, sizeof(float) * 4 * nt);
    q->killed = 0;
    for (pc = 0; pc < p->n; pc++) {
        const pir_inst *in = &p->ins[pc];
        float a[4][4], b[4][4], cc[4][4], r[4][4];
        const int ns = pir_op_srcs(in->op);
        if (in->op == PIR_NOP)
            continue;
        if (in->op >= PIR_OP_COUNT || in->op == PIR_ARL)
            return -1;
        for (px = 0; px < 4; px++) {
            memset(a[px], 0, sizeof a[px]), memset(b[px], 0, sizeof b[px]), memset(cc[px], 0, sizeof cc[px]);
            if (ns > 0) fetch_q(q, (const float (*)[4])t[px], px, &in->s[0], a[px]);
            if (ns > 1) fetch_q(q, (const float (*)[4])t[px], px, &in->s[1], b[px]);
            if (ns > 2) fetch_q(q, (const float (*)[4])t[px], px, &in->s[2], cc[px]);
        }
        if (in->op == PIR_KIL) {
            for (px = 0; px < 4; px++)
                if (a[px][0] < 0 || a[px][1] < 0 || a[px][2] < 0 || a[px][3] < 0)
                    q->killed |= 1u << px;
            continue;
        }
        if (in->op == PIR_TEX || in->op == PIR_TXB || in->op == PIR_TXP) {
            if (!q->sample)
                return -1;
            if (in->op == PIR_TXP)
                for (px = 0; px < 4; px++)
                    if (a[px][3] != 0)
                        a[px][0] /= a[px][3], a[px][1] /= a[px][3], a[px][2] /= a[px][3];
            q->sample(q, in->unit, in->target, in->op, (const float (*)[4])a, r);
        } else
            for (px = 0; px < 4; px++)
                pir_eval(in->op, a[px], b[px], cc[px], r[px]);
        for (px = 0; px < 4; px++) {
            float *dst;
            if (in->sat)
                for (c = 0; c < 4; c++)
                    r[px][c] = r[px][c] < 0 ? 0.0f : r[px][c] > 1 ? 1.0f : r[px][c];
            if (in->d.file == PIR_TEMP && in->d.index >= 0 && in->d.index < PIR_MAX_VTEMPS)
                dst = t[px][in->d.index];
            else if (in->d.file == PIR_OUTPUT && in->d.index >= 0 && in->d.index < 32)
                dst = q->out[px][in->d.index];
            else
                continue;
            for (c = 0; c < 4; c++)
                if (in->d.mask >> c & 1u)
                    dst[c] = r[px][c];
        }
    }
    return 0;
}

/* ---- Temps ---------------------------------------------------------------------------------------------------- */

/* The components of source i an instruction reads (a mask over the register's x, y, z, w, after the swizzle) */
static unsigned src_reads(const pir_inst *in, int i)
{
    unsigned used, m = 0;
    int c;
    switch (in->op) {
    case PIR_DP3: case PIR_XPD: used = 7u; break;
    case PIR_DPH: used = i ? 15u : 7u; break;
    case PIR_DP4: case PIR_KIL: case PIR_TEX: case PIR_TXB: case PIR_TXP: case PIR_LIT: used = 15u; break;
    case PIR_DST: used = i ? 10u : 6u; break;
    default: used = pir_op_scalar(in->op) ? 1u : in->d.mask; break;
    }
    for (c = 0; c < 4; c++)
        if (used >> c & 1u) {
            int k = sel(in->s[i].swz, c);
            if (k <= PIR_W)
                m |= 1u << k;
        }
    return m;
}

int pir_dead_code(pir_prog *p)
{
    static unsigned char live[PIR_MAX_VTEMPS];
    static unsigned char keep[PIR_MAX_INST];
    int i, j, n = 0, removed;
    memset(live, 0, sizeof live);
    for (i = p->n - 1; i >= 0; i--) {
        const pir_inst *in = &p->ins[i];
        int need = in->d.file == PIR_OUTPUT || in->d.file == PIR_ADDR || in->op == PIR_KIL ||
                   (in->d.file == PIR_TEMP && (live[in->d.index] & in->d.mask));
        keep[i] = (unsigned char)need;
        if (!need)
            continue;
        if (in->d.file == PIR_TEMP)                 /* (a whole write ends what came before it) */
            live[in->d.index] &= (unsigned char)~in->d.mask;
        for (j = 0; j < pir_op_srcs(in->op); j++)
            if (in->s[j].file == PIR_TEMP)
                live[in->s[j].index] |= (unsigned char)src_reads(in, j);
    }
    for (i = 0; i < p->n; i++)
        if (keep[i])
            p->ins[n++] = p->ins[i];
    removed = p->n - n;
    p->n = n;
    return removed;
}

int pir_alloc_temps(pir_prog *p)
{
    static int first[PIR_MAX_VTEMPS], last[PIR_MAX_VTEMPS], map[PIR_MAX_VTEMPS], busy_to[PIR_MAX_VTEMPS];
    int i, j, t, nregs = 0;
    for (t = 0; t < PIR_MAX_VTEMPS; t++)
        first[t] = -1, last[t] = -1, map[t] = -1;
    for (i = 0; i < p->n; i++) {
        const pir_inst *in = &p->ins[i];
        for (j = 0; j < pir_op_srcs(in->op); j++)
            if (in->s[j].file == PIR_TEMP) {
                t = in->s[j].index;
                if (first[t] < 0)
                    first[t] = i;
                last[t] = i;
            }
        if (in->d.file == PIR_TEMP) {
            t = in->d.index;
            if (first[t] < 0)
                first[t] = i;
            /* (a write after the last read: the register holds it until the instruction itself) */
            if (last[t] < i)
                last[t] = i;
        }
    }
    /* In order of first use, each temp takes the lowest register whose holder's last use came strictly before its
     * first (a register read and written by one instruction stays one temp's: reuse within an instruction is left
     * to the cards' compilers). A temp keeps its register from its first reference to its last, so components a
     * partial write left alone are never another temp's. */
    for (i = 0; i < p->n; i++)
        for (t = 0; t < p->ntemps && t < PIR_MAX_VTEMPS; t++) {
            if (first[t] != i || map[t] >= 0)
                continue;
            for (j = 0; j < nregs; j++)
                if (busy_to[j] < first[t])
                    break;
            if (j == nregs)
                nregs++;
            map[t] = j, busy_to[j] = last[t];
        }
    for (i = 0; i < p->n; i++) {
        pir_inst *in = &p->ins[i];
        for (j = 0; j < pir_op_srcs(in->op); j++)
            if (in->s[j].file == PIR_TEMP)
                in->s[j].index = (int16_t)map[in->s[j].index];
        if (in->d.file == PIR_TEMP)
            in->d.index = (int16_t)map[in->d.index];
    }
    p->ntemps = nregs;
    return nregs;
}
