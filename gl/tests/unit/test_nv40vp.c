/* test_nv40vp.c - the NV40 vertex program compiler (hal/src/nvidia/nv40vp.c, D2): its words run by an interpreter of
 * the NV40's encoding (Mesa's nv40_vertprog.h fields; each opcode reading the sources the hardware reads: ADD 0 and 2,
 * the scalar unit 2; a source's abs before its negation; RSQ and LG2 of the value as it comes, no |x| of their own)
 * that refuses what the hardware can't do (a temp read before it is written, two opcodes in one instruction, a
 * destination out of range, LAST anywhere but the end), against pir's interpreter: the fixed-function programs of
 * random GL states (ffstate.h), and random programs of every vertex opcode with 0/1 swizzles, mixed negations and
 * several inputs and constants an instruction. The NV30 family's words too (D6: nv30_vp_compile, the FX 5200's): an
 * interpreter of Mesa's nv30_vertprog.h fields that also refuses abs bits, temp 15 as a source, more than 256
 * instructions; a program the compiler refuses there (too long, too many temps) is counted, not failed: the back
 * end's CPU draws it. */
#include "unit.h"
#include "../../src/gl/gl_prog.h"
#include "nvidia/nv40vp.h"
#include "../../src/gl/progparse.h"
#include "ffstate.h"
#include "randprog.h"
#include <string.h>

/* ---- The NV40's interpreter ----------------------------------------------------------------------------------- */

static float R[32][4], O[32][4], C[512][4], IN[16][4];
static int Rdef[32], A0, A0def, Odef[32];
static int bad;

static void complain(const char *why, int pc)
{
    if (bad++ < 5)
        fprintf(stderr, "nv40 interpreter: %s at instruction %d\n", why, pc);
}

static void source(const uint32_t *w, uint32_t sr, int pos, float v[4], int pc)
{
    const float *reg;
    float x[4];
    int c, i;
    const int sw[4] = { (int)(sr >> 14 & 3u), (int)(sr >> 12 & 3u), (int)(sr >> 10 & 3u), (int)(sr >> 8 & 3u) };
    switch (sr & 3u) {
    case 1:
        i = (int)(sr >> 2 & 31u);
        if (!Rdef[i])
            complain("a temp read before it is written", pc);
        reg = R[i];
        break;
    case 2:
        reg = IN[w[1] >> 8 & 15u];
        break;
    case 3:
        i = (int)(w[1] >> 12 & 0x1FFu);
        if (w[3] & 2u) {
            if (!A0def)
                complain("a relative constant before ARL", pc);
            i += A0;
        }
        if (i < 0 || i >= 468)
            complain("a constant out of range", pc), i = 0;
        reg = C[i];
        break;
    default:
        complain("a source of no type", pc);
        reg = C[0];
        break;
    }
    for (c = 0; c < 4; c++)
        x[c] = reg[sw[c]];
    for (c = 0; c < 4; c++) {
        float y = (w[0] >> (21 + pos) & 1u) ? fabsf(x[c]) : x[c];
        v[c] = (sr >> 16 & 1u) ? -y : y;
    }
}

static int run_nv40(const nv40_vp *v)
{
    int pc;
    memset(Rdef, 0, sizeof Rdef), memset(Odef, 0, sizeof Odef), A0def = 0;
    for (pc = 0; pc < v->n; pc++) {
        const uint32_t *w = v->w + 4 * pc;
        const uint32_t s0 = ((w[1] & 0xFFu) << 9) | (w[2] >> 23), s1 = (w[2] >> 6) & 0x1FFFFu;
        const uint32_t s2 = ((w[2] & 0x3Fu) << 11) | (w[3] >> 21);
        const int vop = (int)(w[1] >> 22 & 31u), sop = (int)(w[1] >> 27 & 31u);
        float a[4], b[4], c[4], r[4];
        int k, slot, op, dt;
        unsigned m;
        if ((w[0] & 0x1FFCu) != ((7u << 10) | (0x1Bu << 2)))
            complain("a condition other than TR", pc);
        if (vop && sop)
            complain("both units in one instruction", pc);
        if (!vop && !sop) {
            if ((w[3] & 1u) != (pc == v->n - 1))
                complain("LAST misplaced", pc);
            continue;
        }
        slot = sop ? 1 : 0, op = sop ? sop : vop;
        if (slot == 0) {
            source(w, s0, 0, a, pc);
            if (op == NV40VP_VEC_ADD)
                source(w, s2, 2, b, pc);
            else if (op == NV40VP_VEC_MAD)
                source(w, s1, 1, b, pc), source(w, s2, 2, c, pc);
            else if (op != NV40VP_VEC_MOV && op != NV40VP_VEC_FRC && op != NV40VP_VEC_FLR && op != NV40VP_VEC_ARL)
                source(w, s1, 1, b, pc);
            switch (op) {
            case NV40VP_VEC_MOV: pir_eval(PIR_MOV, a, a, a, r); break;
            case NV40VP_VEC_MUL: pir_eval(PIR_MUL, a, b, b, r); break;
            case NV40VP_VEC_ADD: pir_eval(PIR_ADD, a, b, b, r); break;
            case NV40VP_VEC_MAD: pir_eval(PIR_MAD, a, b, c, r); break;
            case NV40VP_VEC_DP3: pir_eval(PIR_DP3, a, b, b, r); break;
            case NV40VP_VEC_DPH: pir_eval(PIR_DPH, a, b, b, r); break;
            case NV40VP_VEC_DP4: pir_eval(PIR_DP4, a, b, b, r); break;
            case NV40VP_VEC_DST: pir_eval(PIR_DST, a, b, b, r); break;
            case NV40VP_VEC_MIN: pir_eval(PIR_MIN, a, b, b, r); break;
            case NV40VP_VEC_MAX: pir_eval(PIR_MAX, a, b, b, r); break;
            case NV40VP_VEC_SLT: pir_eval(PIR_SLT, a, b, b, r); break;
            case NV40VP_VEC_SGE: pir_eval(PIR_SGE, a, b, b, r); break;
            case NV40VP_VEC_FRC: pir_eval(PIR_FRC, a, a, a, r); break;
            case NV40VP_VEC_FLR: pir_eval(PIR_FLR, a, a, a, r); break;
            case NV40VP_VEC_ARL:
                if ((w[0] >> 15 & 63u) != 0 || (w[0] & (1u << 30)) || (w[3] >> 13 & 15u) == 0)
                    complain("ARL not as Mesa's (temp 0 with a mask: the chip skips it without)", pc);
                A0 = (int)floorf(a[0]), A0def = 1;
                continue;
            default: complain("an unknown vector opcode", pc); continue;
            }
            m = w[3] >> 13 & 15u;
            dt = (int)(w[0] >> 15 & 63u);
        } else {
            float x;
            source(w, s2, 2, a, pc);
            x = a[0];
            switch (op) {
            case NV40VP_SCA_RCP: r[0] = 1.0f / x; break;
            case NV40VP_SCA_RSQ: r[0] = 1.0f / sqrtf(x); break;          /* (no |x| of its own) */
            case NV40VP_SCA_LG2: r[0] = logf(x) * 1.44269504088896341f; break;
            case NV40VP_SCA_EX2: r[0] = powf(2.0f, x); break;
            case NV40VP_SCA_SIN: r[0] = sinf(x); break;
            case NV40VP_SCA_COS: r[0] = cosf(x); break;
            case NV40VP_SCA_EXP: pir_eval(PIR_EXP, a, a, a, r); break;
            case NV40VP_SCA_LOG: pir_eval(PIR_LOG, a, a, a, r); break;
            case NV40VP_SCA_LIT: pir_eval(PIR_LIT, a, a, a, r); break;
            default: complain("an unknown scalar opcode", pc); continue;
            }
            if (op != NV40VP_SCA_EXP && op != NV40VP_SCA_LOG && op != NV40VP_SCA_LIT)
                r[1] = r[2] = r[3] = r[0];
            m = w[3] >> 17 & 15u;
            dt = (int)(w[3] >> 7 & 31u);
        }
        if (w[0] & (1u << 26))
            for (k = 0; k < 4; k++)
                r[k] = r[k] < 0 ? 0.0f : r[k] > 1 ? 1.0f : r[k];
        {
            const int result = slot ? (int)(w[3] >> 12 & 1u) : (int)(w[0] >> 30 & 1u), dest = (int)(w[3] >> 2 & 31u);
            float *d;
            if (result) {
                if (dest > 14)
                    complain("an output out of range", pc);
                d = O[dest & 15], Odef[dest & 15] = 1;
            } else if ((slot == 0 && dt != 63) || (slot == 1 && dt != 31)) {
                if (dt > 31)
                    complain("a temp out of range", pc);
                d = R[dt & 31], Rdef[dt & 31] = 1;
            } else {
                complain("a result written nowhere", pc);
                continue;
            }
            for (k = 0; k < 4; k++)     /* (the NV40's mask: x the high bit) */
                if (m >> (3 - k) & 1u)
                    d[k] = r[k];
        }
        if ((w[3] & 1u) != (pc == v->n - 1))
            complain("LAST misplaced", pc);
    }
    return bad == 0;
}

/* ---- The NV30's interpreter ----------------------------------------------------------------------------------- */

static void source30(const uint32_t *w, uint32_t sr, float v[4], int pc)
{
    const float *reg;
    int c, i;
    const int sw[4] = { (int)(sr >> 12 & 3u), (int)(sr >> 10 & 3u), (int)(sr >> 8 & 3u), (int)(sr >> 6 & 3u) };
    switch (sr & 3u) {
    case 1:
        i = (int)(sr >> 2 & 15u);
        if (i >= NV30VP_TEMPS)
            complain("temp 15 read", pc);
        if (!Rdef[i])
            complain("a temp read before it is written", pc);
        reg = R[i];
        break;
    case 2:
        reg = IN[w[1] >> 9 & 15u];
        break;
    case 3:
        i = (int)(w[1] >> 14 & 0xFFu);
        if (w[3] & 2u) {
            if (!A0def)
                complain("a relative constant before ARL", pc);
            i += A0;
        }
        if (i < 0 || i > 255)
            complain("a constant out of range", pc), i = 0;
        reg = C[i];
        break;
    default:
        complain("a source of no type", pc);
        reg = C[0];
        break;
    }
    for (c = 0; c < 4; c++)
        v[c] = (sr >> 14 & 1u) ? -reg[sw[c]] : reg[sw[c]];
}

static int run_nv30(const nv40_vp *v)
{
    int pc;
    memset(Rdef, 0, sizeof Rdef), memset(Odef, 0, sizeof Odef), A0def = 0;
    if (v->n > NV30VP_MAX_INST)
        complain("more than 256 instructions", 0);
    for (pc = 0; pc < v->n; pc++) {
        const uint32_t *w = v->w + 4 * pc;
        const uint32_t s0 = ((w[1] & 0x1FFu) << 6) | (w[2] >> 26), s1 = (w[2] >> 11) & 0x7FFFu;
        const uint32_t s2 = ((w[2] & 0x7FFu) << 4) | (w[3] >> 28);
        const int vop = (int)(w[1] >> 23 & 31u), sop = (int)(((w[0] & 1u) << 4) | (w[1] >> 28 & 15u));
        const unsigned vdest = w[3] >> 12 & 15u, sdest = w[3] >> 16 & 15u, vtemp = w[3] >> 20 & 15u, stemp = w[3] >> 24 & 15u;
        const int tid = (int)(w[0] >> 16 & 15u);
        float a[4], b[4], c[4], r[4];
        int k, slot, op;
        unsigned m;
        if ((w[0] & 0x3FF8u) != ((7u << 11) | (0x1Bu << 3)))
            complain("a condition other than TR", pc);
        if (w[0] & (7u << 21))
            complain("an abs bit (Mesa's guess) used", pc);
        if (vop && sop)
            complain("both units in one instruction", pc);
        if ((w[3] & 1u) != (pc == v->n - 1))
            complain("LAST misplaced", pc);
        if (!vop && !sop)
            continue;
        slot = sop ? 1 : 0, op = sop ? sop : vop;
        if (slot == 0) {
            source30(w, s0, a, pc);
            if (op == NV40VP_VEC_ADD)
                source30(w, s2, b, pc);
            else if (op == NV40VP_VEC_MAD)
                source30(w, s1, b, pc), source30(w, s2, c, pc);
            else if (op != NV40VP_VEC_MOV && op != NV40VP_VEC_FRC && op != NV40VP_VEC_FLR && op != NV40VP_VEC_ARL)
                source30(w, s1, b, pc);
            switch (op) {
            case NV40VP_VEC_MOV: pir_eval(PIR_MOV, a, a, a, r); break;
            case NV40VP_VEC_MUL: pir_eval(PIR_MUL, a, b, b, r); break;
            case NV40VP_VEC_ADD: pir_eval(PIR_ADD, a, b, b, r); break;
            case NV40VP_VEC_MAD: pir_eval(PIR_MAD, a, b, c, r); break;
            case NV40VP_VEC_DP3: pir_eval(PIR_DP3, a, b, b, r); break;
            case NV40VP_VEC_DPH: pir_eval(PIR_DPH, a, b, b, r); break;
            case NV40VP_VEC_DP4: pir_eval(PIR_DP4, a, b, b, r); break;
            case NV40VP_VEC_DST: pir_eval(PIR_DST, a, b, b, r); break;
            case NV40VP_VEC_MIN: pir_eval(PIR_MIN, a, b, b, r); break;
            case NV40VP_VEC_MAX: pir_eval(PIR_MAX, a, b, b, r); break;
            case NV40VP_VEC_SLT: pir_eval(PIR_SLT, a, b, b, r); break;
            case NV40VP_VEC_SGE: pir_eval(PIR_SGE, a, b, b, r); break;
            case NV40VP_VEC_FRC: pir_eval(PIR_FRC, a, a, a, r); break;
            case NV40VP_VEC_FLR: pir_eval(PIR_FLR, a, a, a, r); break;
            case NV40VP_VEC_ARL:
                if (tid != 0 || vdest || !(w[3] >> 20 & 15u))
                    complain("ARL not as Mesa's (temp 0 with a mask: the chip skips it without)", pc);
                A0 = (int)floorf(a[0]), A0def = 1;
                continue;
            default: complain("an unknown vector opcode", pc); continue;
            }
        } else {
            float x;
            source30(w, s2, a, pc);
            x = a[0];
            switch (op) {
            case NV40VP_SCA_RCP: r[0] = 1.0f / x; break;
            case NV40VP_SCA_RSQ: r[0] = 1.0f / sqrtf(x); break;
            case NV40VP_SCA_LG2: r[0] = logf(x) * 1.44269504088896341f; break;
            case NV40VP_SCA_EX2: r[0] = powf(2.0f, x); break;
            case NV40VP_SCA_SIN: r[0] = sinf(x); break;
            case NV40VP_SCA_COS: r[0] = cosf(x); break;
            case NV40VP_SCA_EXP: pir_eval(PIR_EXP, a, a, a, r); break;
            case NV40VP_SCA_LOG: pir_eval(PIR_LOG, a, a, a, r); break;
            case NV40VP_SCA_LIT: pir_eval(PIR_LIT, a, a, a, r); break;
            default: complain("an unknown scalar opcode", pc); continue;
            }
            if (op != NV40VP_SCA_EXP && op != NV40VP_SCA_LOG && op != NV40VP_SCA_LIT)
                r[1] = r[2] = r[3] = r[0];
        }
        {
            const unsigned om = slot ? sdest : vdest, tm = slot ? stemp : vtemp;
            const unsigned other = slot ? (vdest | vtemp) : (sdest | stemp);
            float *d;
            if (other)
                complain("the other unit's writemask set", pc);
            if (om && tm)
                complain("an output and a temp written at once", pc);
            if (om) {
                const int dest = (int)(w[3] >> 2 & 31u);
                if ((w[0] >> 16 & 31u) != 31u || !(w[3] & 0x800u))
                    complain("an output without Mesa's VEC_RESULT/0x800", pc);
                if (dest > 22 || dest == 7)
                    complain("an output out of range", pc);
                d = O[dest], Odef[dest] = 1, m = om;
            } else if (tm) {
                if (tid >= NV30VP_TEMPS)
                    complain("temp 15 written", pc);
                d = R[tid], Rdef[tid] = 1, m = tm;
            } else {
                complain("a result written nowhere", pc);
                continue;
            }
            for (k = 0; k < 4; k++)     /* (x the high bit) */
                if (m >> (3 - k) & 1u)
                    d[k] = r[k];
        }
    }
    return bad == 0;
}

/* ---- Against pir ---------------------------------------------------------------------------------------------- */

static int compared, programs, refused, nv30;

static int close(float got, float want)
{
    /* (infinities and NaNs alike: a random program's RSQ of 0 met by FLR or a product by 0, whose results at
     * infinity are no card's promise) */
    return got == want || fabsf(got - want) <= 2e-4f * (1.0f + fabsf(want)) || (!isfinite(got) && !isfinite(want)) ||
           isnan(want);                 /* (a NaN made 0 by the NV30's clamp (MAX and MIN), kept by a saturate bit) */
}

/* p run both ways on random inputs; its constants k; 1 when they agree */
static int compare(const pir_prog *p, const float (*k)[4], const char *what)
{
    static nv40_vp v;
    float in[PIR_VI_COUNT][4], out[PIR_VO_COUNT][4];
    pir_env e;
    int i, c, ok = 1, vtx, base = 3;
    if ((nv30 ? nv30_vp_compile(p, base, &v) : nv40_vp_compile(p, base, &v)) < 0) {
        if (nv30 && v.error && (!strcmp(v.error, "too many instructions") || !strcmp(v.error, "too many temps"))) {
            refused++;                  /* (the CPU draws it) */
            return 1;
        }
        unit_failures++;
        fprintf(stderr, "%s: no compile: %s\n", what, v.error);
        return 0;
    }
    programs++;
    for (i = 0; i < p->nconsts; i++)
        memcpy(C[base + i], k[i], sizeof k[i]);
    if (v.kconst >= 0)
        C[v.kconst][0] = 0, C[v.kconst][1] = 1, C[v.kconst][2] = -1, C[v.kconst][3] = 0;
    {
        /* (an input read: a source naming it with some selector x .. w; one of 0s and 1s reads nothing) */
        uint32_t read = 0;
        int j, q;
        for (i = 0; i < p->n; i++)
            for (j = 0; j < pir_op_srcs(p->ins[i].op); j++)
                if (p->ins[i].s[j].file == PIR_INPUT)
                    for (q = 0; q < 4; q++)
                        if ((p->ins[i].s[j].swz >> (4 * q) & 15u) <= PIR_W)
                            read |= 1u << p->ins[i].s[j].index;
        for (i = 0; i < 16; i++)
            if ((read >> i & 1u) && !(v.attrib_en >> i & 1u))
                ok = 0, fprintf(stderr, "%s: input %d read, not enabled\n", what, i);
    }
    for (vtx = 0; vtx < 8; vtx++) {
        memset(in, 0, sizeof in), memset(out, 0, sizeof out), memset(O, 0, sizeof O);
        for (i = 0; i < 16; i++)
            for (c = 0; c < 4; c++)
                in[i][c] = IN[i][c] = rr(-2, 2);
        memset(&e, 0, sizeof e);
        e.in = (const float (*)[4])in, e.out = out, e.k = k;
        pir_run(p, &e);
        bad = 0;
        if (!(nv30 ? run_nv30(&v) : run_nv40(&v)))
            ok = 0;
        for (i = 0; i < PIR_VO_COUNT; i++) {
            int hw = -1, hc = -1;
            unsigned bit = 0;
            if (!(p->outputs >> i & 1u))
                continue;
            if (nv30) {                 /* (the NV30's numbers; the distances in CLP(n).x) */
                if (i == PIR_VO_HPOS) hw = NV30VP_OUT_POS;
                else if (i == PIR_VO_COL0) hw = NV30VP_OUT_COL0;
                else if (i == PIR_VO_COL1) hw = NV30VP_OUT_COL1;
                else if (i == PIR_VO_BCOL0) hw = NV30VP_OUT_BFC0;
                else if (i == PIR_VO_BCOL1) hw = NV30VP_OUT_BFC1;
                else if (i == PIR_VO_FOGC) hw = NV30VP_OUT_FOGC, hc = 0;
                else if (i >= PIR_VO_TEX0 && i < PIR_VO_TEX0 + 8) hw = NV30VP_OUT_TC0 + i - PIR_VO_TEX0;
                else if (i >= PIR_VO_CLIP0) hw = NV30VP_OUT_CLP0 + i - PIR_VO_CLIP0, hc = 0;
            } else if (i == PIR_VO_HPOS) hw = NV40VP_OUT_POS;
            else if (i == PIR_VO_COL0) hw = NV40VP_OUT_COL0, bit = 1u;
            else if (i == PIR_VO_COL1) hw = NV40VP_OUT_COL1, bit = 2u;
            else if (i == PIR_VO_BCOL0) hw = NV40VP_OUT_BFC0, bit = 4u;
            else if (i == PIR_VO_BCOL1) hw = NV40VP_OUT_BFC1, bit = 8u;
            else if (i == PIR_VO_FOGC) hw = NV40VP_OUT_FOGC, hc = 0, bit = 16u;
            else if (i >= PIR_VO_TEX0 && i < PIR_VO_TEX0 + 8) hw = NV40VP_OUT_TC0 + i - PIR_VO_TEX0, bit = 1u << (14 + i - PIR_VO_TEX0);
            else if (i >= PIR_VO_CLIP0) {
                const int ci = i - PIR_VO_CLIP0;
                hw = ci < 3 ? NV40VP_OUT_FOGC : NV40VP_OUT_PSZ, hc = 1 + ci % 3, bit = 1u << (6 + ci);
            }
            if (bit && !(v.result_en & bit))
                ok = 0, fprintf(stderr, "%s: output %d not enabled\n", what, i);
            for (c = 0; c < 4; c++) {
                const int hcomp = hc >= 0 ? hc : c;
                if (hc >= 0 && c > 0)
                    break;
                if (!close(O[hw][hcomp], out[i][c])) {
                    if (ok)
                        fprintf(stderr, "%s: output %d.%d %g, want %g\n", what, i, c, O[hw][hcomp], out[i][c]);
                    ok = 0;
                }
            }
        }
        compared++;
    }
    if (!ok) {
        static const char *const fn[] = { "-", "r", "v", "o", "c", "a" };
        unit_failures++;
        for (i = 0; i < p->n; i++) {
            const pir_inst *q = &p->ins[i];
            int j;
            fprintf(stderr, "  %2d %s%s %s%d.%x", i, pir_op_name(q->op), q->sat ? "_SAT" : "", fn[q->d.file], q->d.index,
                    q->d.mask);
            for (j = 0; j < pir_op_srcs(q->op); j++)
                fprintf(stderr, ", %s%s%d.%04x", q->s[j].neg ? "-" : "", fn[q->s[j].file], q->s[j].index, q->s[j].swz),
                    q->s[j].neg && q->s[j].neg != 15 ? fprintf(stderr, "(neg %x)", q->s[j].neg) : 0;
            fprintf(stderr, "\n");
        }
    }
    return ok;
}

static void test_ff(void)
{
    static pir_prog p;
    static dgl_ptable t;
    int s, lo, hi, maxn = 0, maxt = 0;
    char what[64];
    rng = 999u;
    for (s = 0; s < 300; s++) {
        dgl_ffv_key key;
        rand_state();
        dgl_ffv_key_make(&key);
        CHECK(dgl_ffv_build(&key, &p, &t) == 0);
        dgl_ptable_update(&t, &lo, &hi);
        snprintf(what, sizeof what, "fixed-function state %d", s);
        if (!compare(&p, (const float (*)[4])t.v, what))
            break;
        if (p.n > maxn) maxn = p.n;
        if (p.ntemps > maxt) maxt = p.ntemps;
    }
    fprintf(stderr, "fixed function: the longest program %d instructions, %d temps\n", maxn, maxt);
}

static void test_random(void)
{
    static pir_prog p;
    float k[16][4];
    int prog;
    char what[64];
    rng = 31337u;
    for (prog = 0; prog < 400; prog++) {
        rand_vprog(&p, k);
        snprintf(what, sizeof what, "random program %d", prog);
        if (!compare(&p, (const float (*)[4])k, what))
            break;
    }
}

/* t55's vertex programs (DOS-GL's parser), generics on their aliasing slots as the back end's vp_generics puts them */
static const char *const conf_vp[] = {
    "!!ARBvp1.0\nATTRIB pos = vertex.position;\nATTRIB col = vertex.attrib[3];\nPARAM mvp[4] = { state.matrix.mvp };\n"
    "PARAM tint = program.local[1];\nPARAM shift = program.env[2];\nTEMP p;\nADD p, pos, shift;\n"
    "DP4 result.position.x, mvp[0], p;\nDP4 result.position.y, mvp[1], p;\nDP4 result.position.z, mvp[2], p;\n"
    "DP4 result.position.w, mvp[3], p;\nMUL result.color, col, tint;\nEND\n",
    "!!ARBvp1.0\nPARAM pal[4] = { {1,0,0,1}, {0,1,0,1}, {0,0,1,1}, {1,1,0,1} };\nADDRESS a;\n"
    "ARL a.x, vertex.attrib[5].x;\nMOV result.color, pal[a.x];\n"
    "DP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\n"
    "DP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n"
    "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\n"
    "DP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\nEND\n",
    "!!ARBvp1.0\nOPTION ARB_position_invariant;\nPARAM m[4] = { state.matrix.program[0] };\n"
    "PARAM amb = state.lightprod[0].front.ambient;\nTEMP c;\nDP4 c.x, m[0], vertex.color;\nDP4 c.y, m[1], vertex.color;\n"
    "DP4 c.z, m[2], vertex.color;\nADD result.color.xyz, c, amb;\nMOV result.color.w, 1.0;\nEND\n",
};

static void conf_vps(void)
{
    static dgl_arbprog ap;
    static pir_prog q;
    float k[64][4];
    int i, j, c;
    for (i = 0; i < (int)(sizeof conf_vp / sizeof conf_vp[0]); i++) {
        char what[48];
        CHECK(dgl_arb_parse(PIR_VERTEX, conf_vp[i], (int)strlen(conf_vp[i]), 0, &ap) == 0);
        q = ap.prog;                            /* (vp_generics: generic n read from slot n) */
        for (j = 0; j < q.n; j++)
            for (c = 0; c < 3; c++)
                if (q.ins[j].s[c].file == PIR_INPUT && q.ins[j].s[c].index >= PIR_VI_GENERIC0)
                    q.ins[j].s[c].index = (int16_t)(q.ins[j].s[c].index - PIR_VI_GENERIC0);
        for (j = 0; j < ap.tab.n && j < 64; j++)
            for (c = 0; c < 4; c++)
                k[j][c] = ap.tab.src[j].kind == DGL_PK_LITERAL ? ap.tab.v[j][c] : rr(-2, 2);
        snprintf(what, sizeof what, "%s t55 program %d", nv30 ? "NV30" : "NV40", i);
        if (q.uses_addr) {                      /* (refused: the CPU runs it) */
            static nv40_vp v;
            CHECK((nv30 ? nv30_vp_compile(&q, 0, &v) : nv40_vp_compile(&q, 0, &v)) != 0);
            continue;
        }
        if (!compare(&q, (const float (*)[4])k, what))
            fprintf(stderr, "%s WRONG\n", what);
    }
}

void unit_run(void)
{
    conf_vps();
    nv30 = 1, conf_vps(), nv30 = 0;
    test_ff();
    test_random();
    fprintf(stderr, "NV40: %d programs, %d vertices compared\n", programs, compared);
    CHECK(programs >= 700);
    nv30 = 1, programs = compared = refused = 0;
    test_ff();
    {
        const int ff_refused = refused;
        test_random();
        fprintf(stderr, "NV30: %d programs, %d vertices compared; refused %d fixed-function states, %d random programs\n",
                programs, compared, ff_refused, refused - ff_refused);
        CHECK(programs + refused == 700 && ff_refused <= 30);
    }
}
