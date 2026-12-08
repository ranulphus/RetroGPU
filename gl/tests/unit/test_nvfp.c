/* test_nvfp.c - hal/src/tnt2/nvfp.c's NV30 and NV40 fragment programs, run by an interpreter of the chip's encoding
 * (Mesa's nvfx_shader.h, as rkfprog.c and test_rkfprog.c read it) that refuses what the chip refuses: two inputs or
 * two constants in an instruction, a register past the declared count, the condition swizzle not xyzw, opcodes the
 * NV40 lacks (LRP, RSQ, LIT, POW) or the NV30 lacks (LITEX2), H0 other than R0's, a missing END. Random fragment
 * programs (every fragment opcode but LIT, sources of temps, inputs and constants with 0/1 selectors and mixed
 * negation, KIL, TEX/TXB/TXP on four units, result.color and sometimes result.depth) against pir_run, fragment by
 * fragment: colours, depth and whether the fragment was killed. The chip's own oddities are given to the interpreter
 * (fragment.fogcoord's w 0, fragment.position's y down) so the compiler's fixes are tested too. */
#include "unit.h"
#include "tnt2/nvfp.h"
#include <math.h>
#include <string.h>

static unsigned rng = 0x2468ACEu;
static unsigned rnd(unsigned n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }
static float frnd(float lo, float hi) { return lo + (hi - lo) * (float)rnd(10001) / 10000.0f; }

/* ---- The sampler both sides call ----------------------------------------------------------------------------- */

static void texel_at(int unit, const float c[4], float out[4])
{
    int i;
    for (i = 0; i < 4; i++)
        out[i] = 0.25f + 0.5f * sinf(c[i & 1] * (1.0f + (float)unit) + (float)(i * 2 + unit));
}

static void ref_sample(pir_env *e, int unit, int target, int op, const float coords[4], float out[4])
{
    (void)e, (void)target, (void)op;
    texel_at(unit, coords, out);
}

/* ---- The chip's interpreter ------------------------------------------------------------------------------------ */

typedef struct { float v[4]; } vec;
static vec R[64], H0, CC, in[16];
static int bad, killed, nv40, reg_limit;
static float u2f(uint32_t u) { union { float f; uint32_t u; } c; c.u = u; return c.f; }

static vec src(uint32_t s, int input, const uint32_t *k, int abs_)
{
    vec v, r;
    int c;
    const int type = (int)(s & 3), idx = (int)(s >> 2 & 63), neg = (int)(s >> 17 & 1);
    const unsigned swz = s >> 9 & 0xFFu;
    memset(&v, 0, sizeof v);
    if (type == 0) {
        if (idx >= reg_limit) bad++;
        v = R[idx];
    } else if (type == 1) {
        if (input >= 0) v = in[input];
    } else if (type == 2) {
        if (!k) bad++;
        else for (c = 0; c < 4; c++) v.v[c] = u2f(k[c]);
    } else
        bad++;
    for (c = 0; c < 4; c++) {
        float x = v.v[swz >> (2 * c) & 3];
        if (abs_) x = fabsf(x);
        r.v[c] = neg ? -x : x;
    }
    return r;
}

static int cond_true(int cond, float x)
{
    switch (cond) {
    case 7: return 1;
    case 1: return x < 0;
    case 6: return x >= 0;
    default: bad++; return 0;
    }
}

static void run(const uint32_t *w, int nw)
{
    int pc = 0;
    memset(R, 0, sizeof R), memset(&H0, 0, sizeof H0), memset(&CC, 0, sizeof CC);
    killed = 0;
    while (pc + 4 <= nw) {
        const uint32_t w0 = w[pc], w1 = w[pc + 1];
        const int end = (int)(w0 & 1), dst = (int)(w0 >> 1 & 63), half = (int)(w0 >> 7 & 1), ccw = (int)(w0 >> 8 & 1);
        const unsigned mask = w0 >> 9 & 15u;
        const int input = (int)(w0 >> 13 & 15), unit = (int)(w0 >> 17 & 15), op = (int)(w0 >> 24 & 63);
        const int sat = (int)(w0 >> 31), none = (int)(w0 >> 30 & 1), cond = (int)(w1 >> 18 & 7);
        const uint32_t s0 = w1 & 0x3FFFFu, s1 = w[pc + 2] & 0x3FFFFu, s2 = w[pc + 3] & 0x3FFFFu;
        const int has_k = (s0 & 3) == 2 || (s1 & 3) == 2 || (s2 & 3) == 2;
        const uint32_t *k = has_k ? w + pc + 4 : NULL;
        vec a, b, c, r;
        float f;
        int i;
        if ((w1 >> 21 & 0xFFu) != 0xE4u) bad++;
        if (w[pc + 2] >> 28 & 7) bad++;         /* (no destination scale) */
        if (has_k && pc + 8 > nw) bad++;
        a = src(s0, input, k, (int)(w1 >> 29 & 1));
        b = src(s1, input, k, (int)(w1 >> 30 & 1));
        c = src(s2, input, k, (int)(w1 >> 31 & 1));
        if (nv40 && (op == 0x1F || op == 0x1B || op == 0x1E || op == 0x26)) bad++;
        if (!nv40 && op == 0x3C) bad++;
        memset(&r, 0, sizeof r);
        switch (op) {
        case 0x00: break;
        case 0x01: r = a; break;
        case 0x02: for (i = 0; i < 4; i++) r.v[i] = a.v[i] * b.v[i]; break;
        case 0x03: for (i = 0; i < 4; i++) r.v[i] = a.v[i] + b.v[i]; break;
        case 0x04: for (i = 0; i < 4; i++) r.v[i] = a.v[i] * b.v[i] + c.v[i]; break;
        case 0x05: f = a.v[0] * b.v[0] + a.v[1] * b.v[1] + a.v[2] * b.v[2]; for (i = 0; i < 4; i++) r.v[i] = f; break;
        case 0x06:
            f = a.v[0] * b.v[0] + a.v[1] * b.v[1] + a.v[2] * b.v[2] + a.v[3] * b.v[3];
            for (i = 0; i < 4; i++) r.v[i] = f;
            break;
        case 0x07: r.v[0] = 1, r.v[1] = a.v[1] * b.v[1], r.v[2] = a.v[2], r.v[3] = b.v[3]; break;
        case 0x08: for (i = 0; i < 4; i++) r.v[i] = a.v[i] < b.v[i] ? a.v[i] : b.v[i]; break;
        case 0x09: for (i = 0; i < 4; i++) r.v[i] = a.v[i] > b.v[i] ? a.v[i] : b.v[i]; break;
        case 0x0A: for (i = 0; i < 4; i++) r.v[i] = a.v[i] < b.v[i] ? 1.0f : 0.0f; break;
        case 0x0B: for (i = 0; i < 4; i++) r.v[i] = a.v[i] >= b.v[i] ? 1.0f : 0.0f; break;
        case 0x10: for (i = 0; i < 4; i++) r.v[i] = a.v[i] - floorf(a.v[i]); break;
        case 0x11: for (i = 0; i < 4; i++) r.v[i] = floorf(a.v[i]); break;
        case 0x12:                              /* KIL: any component's condition */
            for (i = 0; i < 4; i++)
                if (cond_true(cond, CC.v[i])) killed = 1;
            break;
        case 0x17: case 0x18: case 0x31: {
            float co[4];
            memcpy(co, a.v, sizeof co);
            if (op == 0x18 && a.v[3] != 0)     /* (q 0: undefined in GL; left as pir_run leaves it) */
                for (i = 0; i < 3; i++) co[i] /= a.v[3];
            if ((s0 & 3) == 1 && input < 4) bad++;  /* (texture coordinates from a set) */
            texel_at(unit, co, r.v);
            break;
        }
        case 0x1A: f = 1.0f / a.v[0]; for (i = 0; i < 4; i++) r.v[i] = f; break;
        case 0x1B: f = 1.0f / sqrtf(a.v[0]); for (i = 0; i < 4; i++) r.v[i] = f; break;
        case 0x1C: f = powf(2.0f, a.v[0]); for (i = 0; i < 4; i++) r.v[i] = f; break;
        case 0x1D: f = logf(a.v[0]) * 1.44269504088896341f; for (i = 0; i < 4; i++) r.v[i] = f; break;
        case 0x1F: for (i = 0; i < 4; i++) r.v[i] = a.v[i] * b.v[i] + (1.0f - a.v[i]) * c.v[i]; break;
        case 0x22: f = cosf(a.v[0]); for (i = 0; i < 4; i++) r.v[i] = f; break;
        case 0x23: f = sinf(a.v[0]); for (i = 0; i < 4; i++) r.v[i] = f; break;
        case 0x26: f = powf(a.v[0], b.v[0]); for (i = 0; i < 4; i++) r.v[i] = f; break;
        case 0x3C:
            r.v[0] = 1, r.v[1] = a.v[0], r.v[2] = a.v[0] > 0 ? powf(2.0f, a.v[2]) : 0.0f, r.v[3] = 1;
            break;
        default: bad++; break;
        }
        if (sat)
            for (i = 0; i < 4; i++) r.v[i] = r.v[i] < 0 ? 0 : r.v[i] > 1 ? 1 : r.v[i];
        if (ccw)
            for (i = 0; i < 4; i++)
                if (mask >> i & 1u) CC.v[i] = r.v[i];
        if (op != 0x12 && op != 0x00 && !none)
            for (i = 0; i < 4; i++)
                if ((mask >> i & 1u) && cond_true(cond, CC.v[i])) {
                    if (half) {
                        if (dst != 0) bad++;
                        H0.v[i] = r.v[i];
                    } else {
                        if (dst >= reg_limit) bad++;
                        R[dst].v[i] = r.v[i];
                    }
                }
        pc += has_k ? 8 : 4;
        if (end) {
            if (!(pc + 4 <= nw && w[pc] == 1)) bad++;
            return;
        }
    }
    bad++;                                      /* (no END) */
}

/* ---- Random fragment programs ------------------------------------------------------------------------------- */

static pir_src rsrc(int ntemps)
{
    static const int inputs[] = { PIR_FI_COL0, PIR_FI_COL1, PIR_FI_FOGC, PIR_FI_WPOS, PIR_FI_TEX0, PIR_FI_TEX0 + 1,
                                  PIR_FI_TEX0 + 2, PIR_FI_TEX0 + 3 };
    pir_src s;
    int c, w = (int)rnd(10);
    if (w < 4 && ntemps > 0) s = pir_s(PIR_TEMP, (int)rnd((unsigned)ntemps));
    else if (w < 7) s = pir_s(PIR_INPUT, inputs[rnd(8)]);
    else s = pir_s(PIR_CONST, (int)rnd(7));
    s.swz = 0;
    for (c = 0; c < 4; c++)
        s.swz |= (uint16_t)((rnd(20) == 0 ? PIR_ZERO + rnd(2) : rnd(4)) << (4 * c));
    s.neg = (uint8_t)(rnd(4) == 0 ? rnd(16) : rnd(2) ? 0 : 15);
    return s;
}

static int make(pir_prog *p)
{
    static const int ops[] = { PIR_ABS, PIR_ADD, PIR_CMP, PIR_COS, PIR_DP3, PIR_DP4, PIR_DPH, PIR_DST, PIR_EX2,
                               PIR_FLR, PIR_FRC, PIR_KIL, PIR_LG2, PIR_LRP, PIR_MAD, PIR_MAX, PIR_MIN, PIR_MOV,
                               PIR_MUL, PIR_POW, PIR_RCP, PIR_RSQ, PIR_SCS, PIR_SGE, PIR_SIN, PIR_SLT, PIR_SUB,
                               PIR_TEX, PIR_TXB, PIR_TXP, PIR_XPD };
    const int n = 3 + (int)rnd(14);
    int i, nt = 0;
    pir_init(p, PIR_FRAGMENT);
    for (i = 0; i < n; i++) {
        const int op = ops[rnd(sizeof ops / sizeof ops[0])];
        pir_src a = rsrc(nt), b = rsrc(nt), c = rsrc(nt);
        unsigned mask = 1u + rnd(15);
        int at, t = nt < 12 && (nt == 0 || rnd(2)) ? nt++ : (int)rnd((unsigned)nt);
        if (op == PIR_POW)
            a = pir_scalar(pir_s(PIR_CONST, 7), PIR_X);  /* (a positive base) */
        if (op == PIR_SCS)
            mask &= 3u, mask = mask ? mask : 1u;
        if (op == PIR_KIL)
            at = pir_emit(p, op, pir_d(PIR_NONE, 0, 0), a, pir_s(PIR_NONE, 0), pir_s(PIR_NONE, 0));
        else if (op == PIR_TEX || op == PIR_TXB || op == PIR_TXP) {
            a = pir_s(PIR_INPUT, PIR_FI_TEX0 + (int)rnd(4));
            if (rnd(3) == 0 && nt > 0) a = pir_s(PIR_TEMP, (int)rnd((unsigned)nt));     /* (dependent) */
            at = pir_emit(p, op, pir_d(PIR_TEMP, t, mask), a, pir_s(PIR_NONE, 0), pir_s(PIR_NONE, 0));
            if (at >= 0) p->ins[at].unit = (uint8_t)rnd(4), p->ins[at].target = PIR_TEX_2D;
        } else
            at = (rnd(5) == 0 ? pir_emit_sat : pir_emit)(p, op, pir_d(PIR_TEMP, t, mask), a, b, c);
        if (at < 0)
            return -1;
    }
    if (nt == 0)
        return -1;
    pir_emit(p, PIR_MOV, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 15u), pir_s(PIR_TEMP, nt - 1), pir_s(PIR_NONE, 0),
             pir_s(PIR_NONE, 0));
    if (rnd(4) == 0)
        pir_emit_sat(p, PIR_MOV, pir_d(PIR_OUTPUT, PIR_FO_DEPTH, 4u), pir_scalar(pir_s(PIR_TEMP, 0), PIR_Y),
                     pir_s(PIR_NONE, 0), pir_s(PIR_NONE, 0));
    p->ntemps = nt;
    for (i = 0; i < p->n; i++) {                /* (the inputs and outputs it reads and writes) */
        int s;
        for (s = 0; s < 3; s++)
            if (p->ins[i].s[s].file == PIR_INPUT) p->inputs |= 1u << p->ins[i].s[s].index;
        if (p->ins[i].d.file == PIR_OUTPUT) p->outputs |= 1u << p->ins[i].d.index;
    }
    return 0;
}

static int close_to(float a, float b)
{
    if (isnan(a) || isnan(b)) return isnan(a) && isnan(b);
    if (isinf(a) || isinf(b)) return a == b || (fabsf(a) > 1e6f && fabsf(b) > 1e6f && (a > 0) == (b > 0));
    return fabsf(a - b) <= 2e-3f * (1.0f + fabsf(a) + fabsf(b));
}

void unit_run(void)
{
    static pir_prog p;
    static tnt2_nvfp o;
    float k[8][4];
    int n, made = 0, compiled = 0, mism = 0, broke = 0, unfit = 0, j;
    for (n = 0; n < 3000; n++) {
        if (make(&p) != 0)
            continue;
        made++;
        for (j = 0; j < 8; j++) {
            int c;
            for (c = 0; c < 4; c++) k[j][c] = frnd(-2.0f, 2.0f);
        }
        k[7][0] = frnd(0.2f, 3.0f);
        for (nv40 = 0; nv40 < 2; nv40++) {
            int f;
            if (tnt2_nvfp_compile(&p, nv40, &o) != 0) {
                unfit++;
                continue;
            }
            compiled++;
            tnt2_nvfp_fill(&o, (const float (*)[4])k, 480.0f);
            reg_limit = o.regs;
            for (f = 0; f < 3; f++) {
                float gin[PIR_FI_COUNT][4], gout[PIR_FO_COUNT][4];
                pir_env e;
                int c, ok = 1;
                memset(gin, 0, sizeof gin);
                memset(gout, 0, sizeof gout);
                for (j = 0; j < PIR_FI_COUNT; j++)
                    for (c = 0; c < 4; c++) gin[j][c] = frnd(-1.5f, 1.5f);
                gin[PIR_FI_FOGC][1] = gin[PIR_FI_FOGC][2] = 0.0f, gin[PIR_FI_FOGC][3] = 1.0f;     /* (GL's) */
                gin[PIR_FI_WPOS][0] = frnd(0, 640), gin[PIR_FI_WPOS][1] = frnd(0, 480);
                memset(in, 0, sizeof in);
                memcpy(in[0].v, gin[PIR_FI_WPOS], sizeof in[0].v);
                in[0].v[1] = 480.0f - gin[PIR_FI_WPOS][1];                   /* (the chip's y runs down) */
                memcpy(in[1].v, gin[PIR_FI_COL0], sizeof in[1].v);
                memcpy(in[2].v, gin[PIR_FI_COL1], sizeof in[2].v);
                memcpy(in[3].v, gin[PIR_FI_FOGC], sizeof in[3].v);
                in[3].v[3] = 0.0f;                                         /* (the chip's fogcoord.w) */
                for (j = 0; j < 8; j++) memcpy(in[4 + j].v, gin[PIR_FI_TEX0 + j], sizeof in[0].v);
                memset(&e, 0, sizeof e);
                e.in = (const float (*)[4])gin, e.out = gout, e.k = (const float (*)[4])k, e.sample = ref_sample;
                if (pir_run(&p, &e) != 0) { ok = 0; break; }
                bad = 0;
                run(o.w, o.n);
                if (bad) {
                    if (broke < 5)
                        printf("nvfp: a chip rule broken (nv40 %d, %d instructions)\n", nv40, p.n);
                    broke++;
                    break;
                }
                if (e.killed != killed) ok = 0;
                else if (!killed) {
                    for (c = 0; c < 4; c++)
                        if (!close_to(gout[PIR_FO_COLOR][c], H0.v[c])) ok = 0;
                    if ((p.outputs >> PIR_FO_DEPTH & 1u) && !close_to(gout[PIR_FO_DEPTH][2], R[1].v[2])) ok = 0;
                }
                if (!ok) {
                    if (mism < 5) {
                        printf("nvfp: mismatch (nv40 %d): ref %g %g %g %g killed %d, chip %g %g %g %g killed %d; "
                               "depth %g %g (%s)\n", nv40, gout[0][0], gout[0][1], gout[0][2], gout[0][3], e.killed,
                               H0.v[0], H0.v[1], H0.v[2], H0.v[3], killed, gout[PIR_FO_DEPTH][2], R[1].v[2],
                               p.outputs >> PIR_FO_DEPTH & 1u ? "written" : "not");
                        for (j = 0; j < p.n; j++)
                            printf("   op %d\n", p.ins[j].op);
                    }
                    mism++;
                    break;
                }
            }
        }
    }
    CHECK(made > 2000);
    CHECK(compiled > 2 * made * 9 / 10);
    CHECK(broke == 0);
    CHECK(mism == 0);
    printf("nvfp: %d programs, %d compiled, %d too large, %d rule breaks, %d mismatches\n", made, compiled, unfit,
           broke, mism);
}
