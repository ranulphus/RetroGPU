/* test_r300fp.c - hal/src/radeon/r300fp.c's R300/R420 fragment programs, run by an interpreter of the chip's encoding
 * (Mesa's r300_reg.h and r300_fragprog_emit.c, as r300tri.c reads them) that refuses what the chip refuses: more
 * than 64 ALU or 32 texture instructions or four nodes, a temp past 31 or past US_PIXSIZE, a constant past the
 * program's, the presubtract selectors, the alpha half's DP without the RGB half's dot product, a texture instruction
 * reading another's result in its own node, a node after the first without texture instructions, results written
 * outside the node flagged RGBA_OUT (W_OUT for the depth). Random fragment programs (as test_nvfp.c's, without
 * fragment.position, which the R300 family's programs refuse) against pir_run, fragment by fragment: colours, depth
 * and whether the fragment was killed. SIN and COS are Mesa's parabola: the reference computes it too (ref_of), and
 * trig_sweep checks it against sinf; fragments where the chip met an infinity or a NaN aren't compared (GL leaves
 * them undefined, and the order of a lowering's operations decides between them).
 * SHADOW lookups (GL_ARB_fragment_program_shadow): a depth unit's texel to the chip is its depth in every channel
 * (r300_unit_z's with the compare on), and the reference compares as GL does (r over q held to 0..1, against the
 * depth, the result as the depth mode has it): every function, mode, form and target with r below, at and above the
 * depth (shadow_cases), Echoes' own programs, and the random programs again with lookups on a compared unit. */
#include "unit.h"
#include "radeon/r300fp.h"
#include "../../src/gl/progparse.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static unsigned rng = 0x13579BDu;
static unsigned rnd(unsigned n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }
static float frnd(float lo, float hi) { return lo + (hi - lo) * (float)rnd(10001) / 10000.0f; }

/* (SHADOW lookups) The depth units (bit u) and their compares as r300fp.c is given them (R300FP_CMP; off: the mode
 * alone, << 4); a depth unit's depth by s: 0, 0.25, 0.5 or 1 */
static unsigned dunits;
static uint8_t ucmp[16];
static const float dv[4] = { 0.0f, 0.25f, 0.5f, 1.0f };
static float depth_of(const float c[4]) { return dv[(int)floorf(fabsf(c[0]) * 4.0f) & 3]; }
static float clamp01(float x) { return x < 0 ? 0.0f : x > 1 ? 1.0f : x; }

static void mode_texel(int mode, float v, float out[4])     /* luminance, intensity, alpha */
{
    out[0] = out[1] = out[2] = mode == 2 ? 0.0f : v, out[3] = mode == 0 ? 1.0f : v;
}

static void texel_at(int unit, const float c[4], float out[4])
{
    int i;
    if (dunits >> unit & 1u) {
        const float d = depth_of(c);
        if (ucmp[unit] & R300FP_CMP_ON)
            out[0] = out[1] = out[2] = out[3] = d;
        else
            mode_texel(ucmp[unit] >> 4 & 3, d, out);
        return;
    }
    for (i = 0; i < 4; i++)
        out[i] = 0.25f + 0.5f * sinf(c[i & 1] * (1.0f + (float)unit) + (float)(i * 2 + unit));
}

/* GL's compare (ARB_shadow, EXT_shadow_funcs): r held to 0..1 against the depth */
static int passes(int f, float r, float d)
{
    r = clamp01(r);
    return f == 0 ? 0 : f == 1 ? r < d : f == 2 ? r == d : f == 3 ? r <= d : f == 4 ? r > d : f == 5 ? r != d
         : f == 6 ? r >= d : 1;
}

static void ref_sample(pir_env *e, int unit, int target, int op, const float coords[4], float out[4])
{
    (void)e, (void)op;
    if ((dunits >> unit & 1u) && target >= PIR_TEX_SHADOW1D && (ucmp[unit] & R300FP_CMP_ON)) {
        mode_texel(ucmp[unit] >> 4 & 3, passes(ucmp[unit] & 7, coords[2], depth_of(coords)) ? 1.0f : 0.0f, out);
        return;
    }
    texel_at(unit, coords, out);
}

/* ---- The chip's interpreter ------------------------------------------------------------------------------------ */

static float T[32][4], K[R300FP_CONSTS][4], H[4], Z;
static int bad, killed, nconst, pixsize, nonfinite;
static const char *why;

static void rule(const char *w)
{
    if (!bad)
        why = w;
    bad++;
}

static const float *reg(uint32_t a)
{
    a &= 63u;
    if (a & 32u) {
        if ((int)(a & 31u) >= nconst)
            rule("a constant past the program's");
        return K[a & 31u];
    }
    if ((int)a > pixsize)
        rule("a temp past US_PIXSIZE");
    return T[a];
}

static float mods(uint32_t s, float x)
{
    if (s >> 6 & 1u) x = fabsf(x);
    if (s >> 5 & 1u) x = -x;
    return x;
}

static void rgb_arg(uint32_t s, const float *rp[3], const float *ap[3], float v[3])
{
    const uint32_t k = s & 31u;
    int i;
    if (k < 12) {
        const float *r = rp[k / 4];
        const int t = (int)(k % 4);
        for (i = 0; i < 3; i++) v[i] = t == 0 ? r[i] : r[t - 1];
    } else if (k < 15) {
        for (i = 0; i < 3; i++) v[i] = ap[k - 12][3];
    } else if (k < 20) {
        rule("a presubtract selector");
        v[0] = v[1] = v[2] = 0;
    } else if (k < 23) {
        for (i = 0; i < 3; i++) v[i] = k == 20 ? 0.0f : k == 21 ? 1.0f : 0.5f;
    } else if (k < 26) {
        const float *r = rp[k - 23];
        v[0] = r[1], v[1] = r[2], v[2] = r[0];
    } else if (k < 29) {
        const float *r = rp[k - 26];
        v[0] = r[2], v[1] = r[0], v[2] = r[1];
    } else {
        v[0] = ap[k - 29][3], v[1] = rp[k - 29][2], v[2] = rp[k - 29][1];
    }
    for (i = 0; i < 3; i++) v[i] = mods(s, v[i]);
}

static float a_arg(uint32_t s, const float *rp[3], const float *ap[3])
{
    const uint32_t k = s & 31u;
    float x;
    if (k < 9) x = rp[k / 3][k % 3];
    else if (k < 12) x = ap[k - 9][3];
    else if (k < 16) { rule("a presubtract selector"); x = 0; }
    else if (k < 19) x = k == 16 ? 0.0f : k == 17 ? 1.0f : 0.5f;
    else { rule("an alpha selector past 18"); x = 0; }
    return mods(s, x);
}

/* One ALU instruction; out_ok/w_ok: whether this node may write results */
static void alu(const uint32_t w[4], int out_ok, int w_ok)
{
    const float *rp[3], *ap[3];
    float a[3][3], aa[3], rr[3], ar, dot = 0;
    const uint32_t rop = w[1] >> 23 & 15u, aop = w[3] >> 23 & 15u;
    int i, j;
    for (i = 0; i < 3; i++)
        rp[i] = reg(w[0] >> (6 * i)), ap[i] = reg(w[2] >> (6 * i));
    for (i = 0; i < 3; i++) {
        rgb_arg(w[1] >> (7 * i), rp, ap, a[i]);
        aa[i] = a_arg(w[3] >> (7 * i), rp, ap);
    }
    if ((w[1] >> 27 & 7u) || (w[3] >> 27 & 7u))
        rule("an output modifier");
    if (rop == 1 || rop == 2) {
        dot = a[0][0] * a[1][0] + a[0][1] * a[1][1] + a[0][2] * a[1][2];
        if (rop == 2)
            dot += aa[0] * aa[1];
    }
    /* the alpha half first (REPL_ALPHA copies it) */
    switch (aop) {
    case 0: ar = aa[0] * aa[1] + aa[2]; break;
    case 1: if (rop != 1 && rop != 2) rule("the alpha DP without the RGB half's"); ar = dot; break;
    case 2: ar = aa[0] < aa[1] ? aa[0] : aa[1]; break;
    case 3: ar = aa[0] > aa[1] ? aa[0] : aa[1]; break;
    case 6: ar = aa[2] >= 0 ? aa[0] : aa[1]; break;
    case 7: ar = aa[0] - floorf(aa[0]); break;
    case 8: ar = exp2f(aa[0]); break;
    case 9: ar = log2f(aa[0]); break;
    case 10: ar = 1.0f / aa[0]; break;
    case 11: ar = 1.0f / sqrtf(aa[0]); break;
    default: rule("an alpha opcode r300fp.c doesn't use"); ar = 0; break;
    }
    if (aop >= 8 && aop <= 11 && !(fabsf(ar) < 1e5f))
        nonfinite = 1;                          /* (near a pole: the last bit of the operand decides) */
    for (i = 0; i < 3; i++) {
        switch (rop) {
        case 0: rr[i] = a[0][i] * a[1][i] + a[2][i]; break;
        case 1: case 2: rr[i] = dot; break;
        case 4: rr[i] = a[0][i] < a[1][i] ? a[0][i] : a[1][i]; break;
        case 5: rr[i] = a[0][i] > a[1][i] ? a[0][i] : a[1][i]; break;
        case 8: rr[i] = a[2][i] >= 0 ? a[0][i] : a[1][i]; break;
        case 9: rr[i] = a[0][i] - floorf(a[0][i]); break;
        case 10:
            if (aop < 8 || aop > 11) rule("REPL_ALPHA with an alpha op not a transcendental's");
            rr[i] = ar;
            break;
        default: rule("an RGB opcode r300fp.c doesn't use"); rr[i] = 0; break;
        }
        if (w[1] >> 30 & 1u) rr[i] = clamp01(rr[i]);
    }
    if (w[3] >> 30 & 1u) ar = clamp01(ar);
    for (i = 0; i < 3; i++)
        if (!isfinite(rr[i]) && (w[0] >> (23 + i) & 1u)) nonfinite = 1;
    if (!isfinite(ar) && (w[2] >> 23 & 1u)) nonfinite = 1;
    /* writes after every read */
    {
        const int rd = (int)(w[0] >> 18 & 31u), ad = (int)(w[2] >> 18 & 31u);
        const unsigned rwm = w[0] >> 23 & 7u, row = w[0] >> 26 & 7u;
        if (rwm && rd > pixsize) rule("an RGB destination past US_PIXSIZE");
        if ((w[2] >> 23 & 1u) && ad > pixsize) rule("an alpha destination past US_PIXSIZE");
        for (j = 0; j < 3; j++)
            if (rwm >> j & 1u) T[rd][j] = rr[j];
        if (w[2] >> 23 & 1u) T[ad][3] = ar;
        if (row) {
            if (!out_ok) rule("a result outside the RGBA_OUT node");
            for (j = 0; j < 3; j++)
                if (row >> j & 1u) H[j] = rr[j];
        }
        if (w[2] >> 24 & 1u) {
            if (!out_ok) rule("a result outside the RGBA_OUT node");
            H[3] = ar;
        }
        if (w[2] >> 27 & 1u) {
            if (!w_ok) rule("a depth outside the W_OUT node");
            Z = ar;
        }
    }
}

static void run(const r300_fp *o)
{
    const int nodes = (int)(o->config & 3u) + 1;
    int k;
    if (o->nalu > 64 || o->ntex > 32) rule("past the R300's 64 ALU or 32 texture instructions");
    if (o->pixsize > 31) rule("US_PIXSIZE past 31");
    if ((int)(o->code_offset >> 6 & 63u) != o->nalu - 1) rule("CODE_OFFSET's ALU end");
    for (k = 4 - nodes; k < 4 && !killed; k++) {
        const uint32_t ca = o->code_addr[k];
        const int a0 = (int)(ca & 63u), an = (int)(ca >> 6 & 63u) + 1;
        const int t0 = (int)(ca >> 12 & 31u), tn = (int)(ca >> 17 & 31u) + 1;
        const int has_tex = k > 4 - nodes || (o->config >> 3 & 1u);
        uint32_t tex_wr = 0;
        int i;
        if (!has_tex && k > 4 - nodes) rule("a node after the first without texture instructions");
        if (has_tex)
            for (i = t0; i < t0 + tn && !killed; i++) {
                const uint32_t tw = i < o->ntex ? o->tex[i] : 0;
                const int src = (int)(tw & 31u), dst = (int)(tw >> 6 & 31u), unit = (int)(tw >> 11 & 15u);
                const int op = (int)(tw >> 15 & 7u);
                float c[4];
                if (i >= o->ntex) { rule("a texture instruction past the program's"); break; }
                if (tex_wr >> src & 1u) rule("a texture read of a texture result in its node");
                if (src > pixsize || dst > pixsize) rule("a texture temp past US_PIXSIZE");
                memcpy(c, T[src], sizeof c);
                if (op == 2) {
                    if (c[0] < 0 || c[1] < 0 || c[2] < 0 || c[3] < 0)
                        killed = 1;
                    continue;
                }
                if (!isfinite(c[0]) || !isfinite(c[1]) || !isfinite(c[2]) || !isfinite(c[3]))
                    nonfinite = 1;
                if (op == 3 && c[3] != 0)
                    c[0] /= c[3], c[1] /= c[3], c[2] /= c[3];
                if (op < 1 || op > 4) rule("a texture opcode");
                texel_at(unit, c, T[dst]);
                tex_wr |= 1u << dst;
            }
        for (i = a0; i < a0 + an && !killed; i++) {
            if (i >= o->nalu) { rule("an ALU instruction past the program's"); break; }
            alu(o->alu[i], (int)(ca >> 22 & 1u), (int)(ca >> 23 & 1u));
        }
    }
    if (!(o->code_addr[3] >> 22 & 1u)) rule("the last node not RGBA_OUT");
}

static void dump(const pir_prog *p, const r300_fp *o)
{
    int i, j;
    for (i = 0; i < p->n; i++) {
        const pir_inst *in = &p->ins[i];
        printf("   %s d%d.%d[%x] sat %d", pir_op_name(in->op), in->d.file, in->d.index, in->d.mask, in->sat);
        for (j = 0; j < pir_op_srcs(in->op); j++)
            printf(" s%d.%d swz %04x neg %x", in->s[j].file, in->s[j].index, in->s[j].swz, in->s[j].neg);
        printf("\n");
    }
    printf("   inputs:");
    for (i = 0; i < PIR_FI_COUNT; i++)
        if (o->in_temp[i] >= 0) printf(" %d->t%d", i, o->in_temp[i]);
    printf("  consts:");
    for (i = 0; i < o->nconst; i++) printf(" %d", o->kidx[i]);
    printf("\n   config %x offset %x addr %x %x %x %x pixsize %d\n", o->config, o->code_offset, o->code_addr[0],
           o->code_addr[1], o->code_addr[2], o->code_addr[3], o->pixsize);
    for (i = 0; i < o->ntex; i++)
        printf("   tex %d: src t%u dst t%u unit %u op %u\n", i, o->tex[i] & 31u, o->tex[i] >> 6 & 31u,
               o->tex[i] >> 11 & 15u, o->tex[i] >> 15 & 7u);
    for (i = 0; i < o->nalu; i++) {
        const uint32_t *w = o->alu[i];
        printf("   alu %d: ports r %02x %02x %02x a %02x %02x %02x | rgb op %u args %02x %02x %02x -> t%u.%x out %x cl %u"
               " | a op %u args %02x %02x %02x -> t%u.%u out %u z %u cl %u\n", i, w[0] & 63u, w[0] >> 6 & 63u,
               w[0] >> 12 & 63u, w[2] & 63u, w[2] >> 6 & 63u, w[2] >> 12 & 63u, w[1] >> 23 & 15u, w[1] & 127u,
               w[1] >> 7 & 127u, w[1] >> 14 & 127u, w[0] >> 18 & 31u, w[0] >> 23 & 7u, w[0] >> 26 & 7u, w[1] >> 30 & 1u,
               w[3] >> 23 & 15u, w[3] & 127u, w[3] >> 7 & 127u, w[3] >> 14 & 127u, w[2] >> 18 & 31u, w[2] >> 23 & 1u,
               w[2] >> 24 & 1u, w[2] >> 27 & 1u, w[3] >> 30 & 1u);
    }
}

/* ---- Random fragment programs ------------------------------------------------------------------------------- */

static pir_src rsrc(int ntemps)
{
    static const int inputs[] = { PIR_FI_COL0, PIR_FI_COL1, PIR_FI_FOGC, PIR_FI_TEX0, PIR_FI_TEX0 + 1,
                                  PIR_FI_TEX0 + 2, PIR_FI_TEX0 + 3 };
    pir_src s;
    int c, w = (int)rnd(10);
    if (w < 4 && ntemps > 0) s = pir_s(PIR_TEMP, (int)rnd((unsigned)ntemps));
    else if (w < 7) s = pir_s(PIR_INPUT, inputs[rnd(7)]);
    else s = pir_s(PIR_CONST, (int)rnd(7));
    s.swz = 0;
    if (rnd(3) == 0)
        s.swz = PIR_SWZ_XYZW;                   /* (the chip's own swizzles often) */
    else
        for (c = 0; c < 4; c++)
            s.swz |= (uint16_t)((rnd(20) == 0 ? PIR_ZERO + rnd(2) : rnd(4)) << (4 * c));
    s.neg = (uint8_t)(rnd(4) == 0 ? rnd(16) : rnd(2) ? 0 : 15);
    return s;
}

static int make(pir_prog *p, int nmax)
{
    static const int ops[] = { PIR_ABS, PIR_ADD, PIR_CMP, PIR_COS, PIR_DP3, PIR_DP4, PIR_DPH, PIR_DST, PIR_EX2,
                               PIR_FLR, PIR_FRC, PIR_KIL, PIR_LG2, PIR_LRP, PIR_MAD, PIR_MAX, PIR_MIN, PIR_MOV,
                               PIR_MUL, PIR_POW, PIR_RCP, PIR_RSQ, PIR_SCS, PIR_SGE, PIR_SIN, PIR_SLT, PIR_SUB,
                               PIR_TEX, PIR_TXB, PIR_TXP, PIR_XPD };
    const int n = 2 + (int)rnd((unsigned)nmax);
    int i, nt = 0;
    pir_init(p, PIR_FRAGMENT);
    for (i = 0; i < n; i++) {
        const int op = ops[rnd(sizeof ops / sizeof ops[0])];
        pir_src a = rsrc(nt), b = rsrc(nt), c = rsrc(nt);
        unsigned mask = rnd(3) == 0 ? 15u : 1u + rnd(15);
        int at, t = nt < 10 && (nt == 0 || rnd(2)) ? nt++ : (int)rnd((unsigned)nt);
        if (op == PIR_POW)
            a = pir_scalar(pir_s(PIR_CONST, 7), PIR_X);  /* (a positive base) */
        if (op == PIR_SIN || op == PIR_COS || op == PIR_SCS)
            a.neg = 0;                                  /* (any angle: the reduction is tested by the constants) */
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
    for (i = 0; i < p->n; i++) {
        int s;
        for (s = 0; s < 3; s++)
            if (p->ins[i].s[s].file == PIR_INPUT) p->inputs |= 1u << p->ins[i].s[s].index;
        if (p->ins[i].d.file == PIR_OUTPUT) p->outputs |= 1u << p->ins[i].d.index;
    }
    return 0;
}

/* The reference's SIN, COS and SCS as r300fp.c computes them (Mesa's parabola), in IR instructions on fresh temps
 * and constants 8 (4/pi, -4/pi^2, pi, 0.225) and 9 (0.75, 0.5, 1/2pi, 2pi), so the comparison stays tight; the
 * parabola itself is checked against sinf by trig_sweep */
static void emit_trig(pir_prog *r, int cosine, pir_dst d, int sat, pir_src a, int nt)
{
    const pir_src n = pir_s(PIR_NONE, 0), k8 = pir_s(PIR_CONST, 8), k9 = pir_s(PIR_CONST, 9);
    const int t = nt, u = nt + 1, v = nt + 2, w = nt + 3;
    const pir_src tw = pir_scalar(pir_s(PIR_TEMP, t), PIR_W), uw = pir_scalar(pir_s(PIR_TEMP, u), PIR_W);
    const pir_src vw = pir_scalar(pir_s(PIR_TEMP, v), PIR_W), ww = pir_scalar(pir_s(PIR_TEMP, w), PIR_W);
    pir_emit(r, PIR_MAD, pir_d(PIR_TEMP, t, 8u), pir_scalar(a, PIR_X), pir_scalar(k9, PIR_Z),
             pir_scalar(k9, cosine ? PIR_X : PIR_Y));
    pir_emit(r, PIR_FRC, pir_d(PIR_TEMP, t, 8u), tw, n, n);
    pir_emit(r, PIR_MAD, pir_d(PIR_TEMP, t, 8u), tw, pir_scalar(k9, PIR_W), pir_neg(pir_scalar(k8, PIR_Z)));
    pir_emit(r, PIR_ABS, pir_d(PIR_TEMP, w, 8u), tw, n, n);
    pir_emit(r, PIR_MUL, pir_d(PIR_TEMP, u, 8u), ww, pir_scalar(k8, PIR_Y), n);
    pir_emit(r, PIR_MUL, pir_d(PIR_TEMP, v, 8u), tw, pir_scalar(k8, PIR_X), n);
    pir_emit(r, PIR_MAD, pir_d(PIR_TEMP, u, 8u), uw, tw, vw);
    pir_emit(r, PIR_ABS, pir_d(PIR_TEMP, w, 8u), uw, n, n);
    pir_emit(r, PIR_MAD, pir_d(PIR_TEMP, v, 8u), uw, ww, pir_neg(uw));
    (sat ? pir_emit_sat : pir_emit)(r, PIR_MAD, d, vw, pir_scalar(k8, PIR_W), uw);
}

static void ref_of(const pir_prog *p, pir_prog *r)
{
    const int nt = p->ntemps;
    int i;
    pir_init(r, PIR_FRAGMENT);
    for (i = 0; i < p->n; i++) {
        const pir_inst *in = &p->ins[i];
        if (in->op == PIR_SIN || in->op == PIR_COS)
            emit_trig(r, in->op == PIR_COS, in->d, in->sat, in->s[0], nt);
        else if (in->op == PIR_SCS) {
            const pir_src a = pir_s(PIR_TEMP, nt + 4);
            pir_emit(r, PIR_MOV, pir_d(PIR_TEMP, nt + 4, 15u), in->s[0], pir_s(PIR_NONE, 0), pir_s(PIR_NONE, 0));
            if (in->d.mask & 1u) emit_trig(r, 1, pir_d(in->d.file, in->d.index, 1u), in->sat, a, nt);
            if (in->d.mask & 2u) emit_trig(r, 0, pir_d(in->d.file, in->d.index, 2u), in->sat, a, nt);
        } else
            r->ins[r->n++] = *in;
    }
    r->ntemps = nt + 5, r->inputs = p->inputs, r->outputs = p->outputs;
}

/* Mesa's parabola against sinf and cosf over -20..20: one program each */
static void trig_sweep(void)
{
    static pir_prog p;
    static r300_fp o;
    float k[8][4], worst = 0;
    int cosine, i;
    memset(k, 0, sizeof k);
    for (cosine = 0; cosine < 2; cosine++) {
        pir_init(&p, PIR_FRAGMENT);
        pir_emit(&p, cosine ? PIR_COS : PIR_SIN, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 15u), pir_s(PIR_CONST, 0),
                 pir_s(PIR_NONE, 0), pir_s(PIR_NONE, 0));
        p.outputs = 1u;
        CHECK(r300_fp_compile(&p, &o) == 0);
        nconst = o.nconst, pixsize = o.pixsize;
        for (i = 0; i <= 4000; i++) {
            const float x = -20.0f + 40.0f * (float)i / 4000.0f, want = cosine ? cosf(x) : sinf(x);
            int c;
            k[0][0] = x;
            r300_fp_consts(&o, (const float (*)[4])k, K);
            memset(T, 0, sizeof T);
            bad = killed = 0;
            run(&o);
            CHECK(bad == 0);
            for (c = 0; c < 4; c++)
                if (fabsf(H[c] - want) > worst) worst = fabsf(H[c] - want);
        }
    }
    CHECK(worst < 2e-3f);
    printf("r300fp: SIN/COS within %g of sinf/cosf over -20..20\n", worst);
}

static int has_trig(const pir_prog *p)
{
    int i;
    for (i = 0; i < p->n; i++)
        if (p->ins[i].op == PIR_SIN || p->ins[i].op == PIR_COS || p->ins[i].op == PIR_SCS)
            return 1;
    return 0;
}

static int close_to(float a, float b, float tol)
{
    if (!isfinite(a) || !isfinite(b))           /* (GL leaves them undefined; the chip isn't IEEE there) */
        return !isfinite(a) && !isfinite(b) ? 1 : fabsf(isfinite(a) ? a : b) > 1e6f;
    return fabsf(a - b) <= tol * (1.0f + fabsf(a) + fabsf(b));
}

/* ---- The conformance tests' fragment programs (t56's), parsed by DOS-GL's own parser ---------------------------- */

static const char *const conf_fp[] = {
    "!!ARBfp1.0\nTEMP t;\nTEX t, fragment.texcoord[0], texture[0], 2D;\nMUL result.color, t, fragment.color;\nEND\n",
    "!!ARBfp1.0\nTEMP t;\nTEX t, fragment.texcoord[0], texture[0], 2D;\nSUB t.x, t.x, 0.5;\nKIL t.x;\n"
    "MOV result.color, {0, 0.8, 0.2, 1};\nEND\n",
    "!!ARBfp1.0\nTEMP a, b;\nTEX a, fragment.texcoord[0], texture[0], 2D;\n"
    "MAD a, a, fragment.texcoord[0], fragment.texcoord[0];\nTEX b, a, texture[1], 2D;\nMOV result.color, b;\nEND\n",
    "!!ARBfp1.0\nMOV result.color, {1, 0, 1, 1};\nMOV result.depth.z, fragment.texcoord[0].x;\nEND\n",
    "!!ARBfp1.0\nOPTION ARB_fog_linear;\nTEMP c, s;\nSCS s.xy, fragment.texcoord[0].x;\n"
    "MAD_SAT c.x, s.x, 0.5, 0.5;\nCMP c.y, -fragment.texcoord[0].y, 1.0, 0.25;\n"
    "LRP c.z, fragment.texcoord[0].y, s.y, 0.0;\nMOV c.w, 1.0;\nMOV result.color, c;\nEND\n",
};

/* (D10b) a rectangle lookup: the coordinates scaled by a slot the back end fills (R300FP_KRECT(unit)), not shared with
 * a literal of the same default value; a cube map's lookup as a 2D one's */
static void rect_cube(void)
{
    static const char *const rp = "!!ARBfp1.0\nTEMP t;\nTEX t, fragment.texcoord[0], texture[1], RECT;\n"
                                  "MAD result.color, t, {1, 1, 1, 1}, {0.5, 1, 1, 1};\nEND\n";
    static const char *const cp = "!!ARBfp1.0\nTEMP t;\nTEX t, fragment.texcoord[0], texture[2], CUBE;\n"
                                  "MOV result.color, t;\nEND\n";
    static dgl_arbprog ap;
    static r300_fp o;
    int i, nrect = 0;
    CHECK(dgl_arb_parse(PIR_FRAGMENT, rp, (int)strlen(rp), 2, &ap) == 0);
    CHECK(r300_fp_compile(&ap.prog, &o) == 0);
    for (i = 0; i < o.nconst; i++)
        nrect += o.kidx[i] == R300FP_KRECT(1);
    CHECK(nrect == 1);
    CHECK(o.tex_units == 2u);
    CHECK(dgl_arb_parse(PIR_FRAGMENT, cp, (int)strlen(cp), 2, &ap) == 0);
    CHECK(r300_fp_compile(&ap.prog, &o) == 0);
    for (i = 0; i < o.nconst; i++)
        CHECK(o.kidx[i] > R300FP_KRECT(0));
    CHECK(o.tex_units == 4u);
}

static void conf_programs(void)
{
    static dgl_arbprog ap;
    static r300_fp o;
    int i, f, j, c, bad_n = 0;
    for (i = 0; i < (int)(sizeof conf_fp / sizeof conf_fp[0]); i++) {
        float gin[PIR_FI_COUNT][4], gout[PIR_FO_COUNT][4];
        static float k[256][4];
        if (dgl_arb_parse(PIR_FRAGMENT, conf_fp[i], (int)strlen(conf_fp[i]), 0, &ap) != 0) {
            printf("r300fp: conformance program %d didn't parse: %s\n", i, ap.error);
            bad_n++;
            continue;
        }
        if (r300_fp_compile(&ap.prog, &o) != 0) {
            printf("r300fp: conformance program %d didn't compile: %s\n", i, o.error);
            bad_n++;
            continue;
        }
        printf("r300fp: conformance program %d: %d ALU, %d texture instructions, %d nodes, %d temps, %d constants\n",
               i, o.nalu, o.ntex, o.nodes, o.pixsize + 1, o.nconst);
        if (getenv("R300FP_DUMP") && atoi(getenv("R300FP_DUMP")) == i)
            dump(&ap.prog, &o);
        nconst = o.nconst, pixsize = o.pixsize;
        for (f = 0; f < 20; f++) {
            pir_env e;
            int ok = 1;
            memcpy(k, ap.tab.v, sizeof(float) * 4 * (size_t)ap.tab.n);
            for (j = 0; j < ap.tab.n; j++)      /* (the state bindings: random; the literals as they are) */
                if (ap.tab.src[j].kind != DGL_PK_LITERAL)
                    for (c = 0; c < 4; c++) k[j][c] = frnd(0.0f, 1.0f);
            if (ap.fog)                          /* (fog's params: a range that leaves the factor inside 0..1) */
                for (j = 0; j < ap.tab.n; j++)
                    if (ap.tab.src[j].kind != DGL_PK_LITERAL)
                        k[j][0] = frnd(0.0f, 0.1f), k[j][1] = frnd(0.0f, 1.0f), k[j][2] = frnd(-0.2f, 0.0f),
                        k[j][3] = frnd(0.0f, 0.1f);
            r300_fp_consts(&o, (const float (*)[4])k, K);
            for (j = 0; j < PIR_FI_COUNT; j++)
                for (c = 0; c < 4; c++) gin[j][c] = frnd(-3.0f, 3.0f);
            memset(T, 0, sizeof T);
            for (j = 0; j < PIR_FI_COUNT; j++)
                if (o.in_temp[j] >= 0)
                    memcpy(T[o.in_temp[j]], gin[j], sizeof T[0]);
            memset(H, 0, sizeof H), Z = 0, killed = 0, bad = nonfinite = 0;
            memset(&e, 0, sizeof e);
            memset(gout, 0, sizeof gout);
            e.in = (const float (*)[4])gin, e.out = gout, e.k = (const float (*)[4])k, e.sample = ref_sample;
            pir_run(&ap.prog, &e);
            run(&o);
            if (bad) {
                printf("r300fp: conformance program %d breaks a chip rule: %s\n", i, why);
                ok = 0;
            } else if (e.killed != killed)
                ok = 0;
            else if (!killed) {
                for (c = 0; c < 4; c++)         /* (SIN and COS: the parabola's error, about 0.0011) */
                    if (!close_to(gout[PIR_FO_COLOR][c], H[c], 2e-3f) && fabsf(gout[PIR_FO_COLOR][c] - H[c]) > 3e-3f)
                        ok = 0;
                if ((ap.prog.outputs >> PIR_FO_DEPTH & 1u) && !close_to(gout[PIR_FO_DEPTH][2], Z, 2e-3f))
                    ok = 0;
            }
            if (!ok) {
                printf("r300fp: conformance program %d: ref %g %g %g %g, chip %g %g %g %g\n", i, gout[0][0],
                       gout[0][1], gout[0][2], gout[0][3], H[0], H[1], H[2], H[3]);
                dump(&ap.prog, &o);
                bad_n++;
                break;
            }
        }
    }
    CHECK(bad_n == 0);
}

/* ---- SHADOW lookups ------------------------------------------------------------------------------------------ */

/* One fragment of a compiled program on the chip's interpreter against pir_run; 1 when they agree (or the chip met
 * an infinity), 0 on a difference, -1 on a broken rule */
static int fragment(const pir_prog *p, const r300_fp *o, const float (*k)[4], const float gin[PIR_FI_COUNT][4],
                    float tol, int *skipped)
{
    float gout[PIR_FO_COUNT][4];
    pir_env e;
    int j, c;
    memset(gout, 0, sizeof gout);
    memset(T, 0, sizeof T);
    for (j = 0; j < PIR_FI_COUNT; j++)
        if (o->in_temp[j] >= 0)
            memcpy(T[o->in_temp[j]], gin[j], sizeof T[0]);
    memset(H, 0, sizeof H), Z = 0, killed = 0, bad = nonfinite = 0;
    memset(&e, 0, sizeof e);
    e.in = gin, e.out = gout, e.k = k, e.sample = ref_sample;
    if (pir_run(p, &e) != 0)
        return 0;
    r300_fp_consts(o, k, K);
    nconst = o->nconst, pixsize = o->pixsize;
    run(o);
    if (bad)
        return -1;
    if (nonfinite) {
        if (skipped) (*skipped)++;
        return 1;
    }
    if (e.killed != killed)
        return 0;
    if (killed)
        return 1;
    for (c = 0; c < 4; c++)
        if (!close_to(gout[PIR_FO_COLOR][c], H[c], tol))
            return 0;
    return !(p->outputs >> PIR_FO_DEPTH & 1u) || close_to(gout[PIR_FO_DEPTH][2], Z, tol);
}

/* Every function and mode (and the compare off), five forms (a whole temp, a part, the colour result, the temp holding
 * its own coordinates, swizzled coordinates under _SAT), TEX, TXP and TXB, SHADOW2D, SHADOW1D and SHADOWRECT: depth
 * 0, 0.25, 0.5 or 1 against r below, at and above it, past 1 and below 0 (q 1, 2 and 0.5 for TXP). And the compare's
 * cost: the ALU instructions it adds over the same program's 2D lookup. */
static void shadow_cases(void)
{
    static const char *const forms[] = {
        "TEMP t;\n%s t, fragment.texcoord[1], texture[2], %s;\nMOV result.color, t;\n",
        "TEMP t;\nMOV t, {0.1, 0.2, 0.3, 0.4};\n%s t.xw, fragment.texcoord[1], texture[2], %s;\nMOV result.color, t;\n",
        "%s result.color, fragment.texcoord[1], texture[2], %s;\n",
        "TEMP t;\nMOV t, fragment.texcoord[1];\n%s t, t, texture[2], %s;\nMOV result.color, t;\n",
        "TEMP t;\nMOV t, {0.1, 0.2, 0.3, 0.4};\n%s_SAT t.yz, fragment.texcoord[1].yxzw, texture[2], %s;\n"
        "MOV result.color, t;\n",
    };
    static const char *const ops[] = { "TEX", "TXP", "TXB" }, *const tg[] = { "SHADOW2D", "SHADOW1D", "SHADOWRECT" };
    static const float ss[4] = { 0.1f, 0.3f, 0.6f, 0.9f }, qs[3] = { 1.0f, 2.0f, 0.5f };
    static dgl_arbprog ap, bp;
    static r300_fp o, ob;
    char src[512], body[400], op2[16];
    int fm, op, t, st, progs = 0, frags = 0, wrong = 0, broke_n = 0, unfit_n = 0, cost[3][8], i;
    memset(cost, -1, sizeof cost);
    dunits = 1u << 2;
    for (fm = 0; fm < 5; fm++)
        for (op = 0; op < 3; op++)
            for (t = 0; t < 3; t++)
                for (st = 0; st < 27; st++) {
                    float gin[PIR_FI_COUNT][4];
                    const int f = st % 9 == 8 ? -1 : st % 9, mode = st / 9;
                    int si, ri, qi;
                    snprintf(op2, sizeof op2, "%s", ops[op]);
                    snprintf(body, sizeof body, forms[fm], op2, tg[t]);
                    snprintf(src, sizeof src, "!!ARBfp1.0\nOPTION ARB_fragment_program_shadow;\n%sEND\n", body);
                    ucmp[2] = (uint8_t)(f < 0 ? (unsigned)mode << 4 : R300FP_CMP(f, mode));
                    if (dgl_arb_parse(PIR_FRAGMENT, src, (int)strlen(src), 3, &ap) != 0) {
                        printf("r300fp shadow: didn't parse: %s\n%s", ap.error, src);
                        wrong++;
                        continue;
                    }
                    if (r300_fp_compile_cmp(&ap.prog, ucmp, &o) != 0) {
                        printf("r300fp shadow: didn't compile: %s\n%s", o.error, src);
                        unfit_n++;
                        continue;
                    }
                    CHECK(o.shadow_units == 1u << 2);
                    progs++;
                    if (fm == 0 && t == 0 && f >= 0 && mode == 0) {     /* (the cost over a 2D lookup) */
                        snprintf(body, sizeof body, forms[fm], op2, "2D");
                        snprintf(src, sizeof src, "!!ARBfp1.0\n%sEND\n", body);
                        CHECK(dgl_arb_parse(PIR_FRAGMENT, src, (int)strlen(src), 0, &bp) == 0);
                        CHECK(r300_fp_compile(&bp.prog, &ob) == 0);
                        cost[op][f] = o.nalu - ob.nalu;
                    }
                    memset(gin, 0, sizeof gin);
                    for (si = 0; si < 4; si++)
                        for (ri = 0; ri < 5; ri++)
                            for (qi = 0; qi < (op == 1 ? 3 : 1); qi++) {
                                const float d = dv[si], q = qs[qi];
                                const float r = ri < 3 ? d - 0.25f + 0.25f * (float)ri : ri == 3 ? 1.5f : -0.5f;
                                int res;
                                gin[PIR_FI_TEX0 + 1][0] = gin[PIR_FI_TEX0 + 1][1] = ss[si] * q;
                                gin[PIR_FI_TEX0 + 1][2] = r * q, gin[PIR_FI_TEX0 + 1][3] = q;
                                res = fragment(&ap.prog, &o, (const float (*)[4])ap.tab.v,
                                               (const float (*)[4])gin, 1e-6f, NULL);
                                frags++;
                                if (res < 0 && broke_n++ < 3)
                                    printf("r300fp shadow: a chip rule broken: %s\n%s", why, src);
                                if (res == 0 && wrong++ < 3) {
                                    printf("r300fp shadow: f %d mode %d d %g r %g q %g: ref ", f, mode, d, r, q);
                                    {
                                        float gout[PIR_FO_COUNT][4];
                                        pir_env e;
                                        memset(&e, 0, sizeof e), memset(gout, 0, sizeof gout);
                                        e.in = (const float (*)[4])gin, e.out = gout;
                                        e.k = (const float (*)[4])ap.tab.v, e.sample = ref_sample;
                                        pir_run(&ap.prog, &e);
                                        printf("%g %g %g %g, chip %g %g %g %g\n%s", gout[0][0], gout[0][1], gout[0][2],
                                               gout[0][3], H[0], H[1], H[2], H[3], src);
                                    }
                                    dump(&ap.prog, &o);
                                }
                            }
                }
    dunits = 0;
    CHECK(progs == 5 * 3 * 3 * 27 && unfit_n == 0);
    CHECK(broke_n == 0);
    CHECK(wrong == 0);
    printf("r300fp shadow: %d programs, %d fragments, %d rule breaks, %d mismatches\n", progs, frags, broke_n, wrong);
    for (op = 0; op < 3; op++) {
        printf("r300fp shadow: %s's compare costs (NEVER..ALWAYS):", ops[op]);
        for (i = 0; i < 8; i++)
            printf(" %+d", cost[op][i]);
        printf(" ALU instructions\n");
    }
}

/* Echoes of the Void's two shadow programs (render/shadowmap.c: four SHADOW2D taps into a.x .. a.w, the coordinates
 * made by ADDs into one temp between them: five nodes as the program runs, two renamed and placed early) */
static void echoes(void)
{
    static const char *const srcs[2] = {
        "!!ARBfp1.0\nOPTION ARB_fragment_program_shadow;\nPARAM o = program.local[0];\nPARAM k = program.local[1];\n"
        "TEMP t, a, s;\nADD t, fragment.texcoord[0], o.xxzz;\nTEX a.x, t, texture[0], SHADOW2D;\n"
        "ADD t, fragment.texcoord[0], o.yxzz;\nTEX a.y, t, texture[0], SHADOW2D;\nADD t, fragment.texcoord[0], o.xyzz;\n"
        "TEX a.z, t, texture[0], SHADOW2D;\nADD t, fragment.texcoord[0], o.yyzz;\nTEX a.w, t, texture[0], SHADOW2D;\n"
        "DP4 s.x, a, {0.25, 0.25, 0.25, 0.25};\nMAD result.color, s.xxxx, k.xxxx, k.yyyy;\nEND\n",
        "!!ARBfp1.0\nOPTION ARB_fragment_program_shadow;\nPARAM o = program.local[0];\nPARAM c = program.local[1];\n"
        "TEMP t, a, s;\nADD t, fragment.texcoord[0], o.xxzz;\nTEX a.x, t, texture[0], SHADOW2D;\n"
        "ADD t, fragment.texcoord[0], o.yxzz;\nTEX a.y, t, texture[0], SHADOW2D;\nADD t, fragment.texcoord[0], o.xyzz;\n"
        "TEX a.z, t, texture[0], SHADOW2D;\nADD t, fragment.texcoord[0], o.yyzz;\nTEX a.w, t, texture[0], SHADOW2D;\n"
        "DP4 s.x, a, {0.25, 0.25, 0.25, 0.25};\nMUL result.color, c, s.xxxx;\nEND\n",
    };
    static dgl_arbprog ap;
    static r300_fp o;
    static float k[256][4];
    int i, f, j, c, wrong = 0, f2;
    dunits = 1u;
    for (i = 0; i < 2; i++)
        for (f2 = 0; f2 < 8; f2++) {
            CHECK(dgl_arb_parse(PIR_FRAGMENT, srcs[i], (int)strlen(srcs[i]), 1, &ap) == 0);
            ucmp[0] = (uint8_t)R300FP_CMP(f2, f2 % 3);
            if (r300_fp_compile_cmp(&ap.prog, ucmp, &o) != 0) {
                printf("r300fp: Echoes' program %d didn't compile: %s\n", i, o.error);
                CHECK(0);
                continue;
            }
            if (f2 == 3) {
                printf("r300fp: Echoes' program %d (LEQUAL): %d ALU, %d texture instructions, %d nodes, %d temps\n", i,
                       o.nalu, o.ntex, o.nodes, o.pixsize + 1);
                if (getenv("R300FP_ECHOES"))
                    dump(&ap.prog, &o);
            }
            CHECK(o.nodes == (f2 == 0 || f2 == 7 ? 1 : 2));      /* (NEVER, ALWAYS: no lookup) */
            for (f = 0; f < 200; f++) {
                float gin[PIR_FI_COUNT][4];
                memcpy(k, ap.tab.v, sizeof(float) * 4 * (size_t)ap.tab.n);
                for (j = 0; j < ap.tab.n; j++)
                    if (ap.tab.src[j].kind == DGL_PK_PROG_LOCAL) {
                        if (ap.tab.src[j].a == 0)
                            k[j][0] = -0.05f, k[j][1] = 0.05f, k[j][2] = k[j][3] = 0;
                        else
                            for (c = 0; c < 4; c++) k[j][c] = frnd(0.0f, 1.0f);
                    }
                memset(gin, 0, sizeof gin);
                gin[PIR_FI_TEX0][0] = frnd(0.0f, 1.0f), gin[PIR_FI_TEX0][1] = frnd(0.0f, 1.0f);
                gin[PIR_FI_TEX0][2] = frnd(-0.1f, 1.1f), gin[PIR_FI_TEX0][3] = 1.0f;
                if (fragment(&ap.prog, &o, (const float (*)[4])k, (const float (*)[4])gin, 1e-5f, NULL) != 1 &&
                    wrong++ < 2) {
                    printf("r300fp: Echoes' program %d: ref differs from the chip (%g %g %g %g)\n", i, H[0], H[1],
                           H[2], H[3]);
                    dump(&ap.prog, &o);
                }
            }
        }
    dunits = 0;
    CHECK(wrong == 0);
}

/* The random programs on the chip's interpreter against pir_run (shadow: their lookups on unit 3, half the others
 * moved there, SHADOW2D, 1D or RECT, a random compare or none) */
static void random_programs(int shadow)
{
    static pir_prog p, ref;
    static r300_fp o;
    float k[10][4];
    int n, made = 0, compiled = 0, mism = 0, broke = 0, unfit = 0, trig = 0, skipped = 0, j, lookups = 0;
    for (n = 0; n < 4000; n++) {
        int f;
        if (make(&p, n & 1 ? 6 : 14) != 0)
            continue;
        if (shadow) {
            dunits = 1u << 3;
            ucmp[3] = (uint8_t)(rnd(9) == 0 ? rnd(3) << 4 : R300FP_CMP(rnd(8), rnd(3)));
            for (j = 0; j < p.n; j++)
                if (p.ins[j].op == PIR_TEX || p.ins[j].op == PIR_TXB || p.ins[j].op == PIR_TXP) {
                    if (rnd(2))
                        p.ins[j].unit = 3;
                    if (p.ins[j].unit == 3) {
                        const unsigned w = rnd(6);
                        p.ins[j].target = w == 0 ? PIR_TEX_SHADOW1D : w == 1 ? PIR_TEX_SHADOWRECT : PIR_TEX_SHADOW2D;
                        lookups++;
                    }
                }
        }
        made++;
        for (j = 0; j < 8; j++) {
            int c;
            for (c = 0; c < 4; c++) k[j][c] = frnd(-2.0f, 2.0f);
        }
        k[7][0] = frnd(0.2f, 3.0f);
        k[8][0] = 1.27323954f, k[8][1] = -0.405284735f, k[8][2] = 3.14159265f, k[8][3] = 0.225f;
        k[9][0] = 0.75f, k[9][1] = 0.5f, k[9][2] = 0.159154943f, k[9][3] = 6.28318531f;
        ref_of(&p, &ref);
        if (r300_fp_compile_cmp(&p, shadow ? ucmp : NULL, &o) != 0) {
            if (getenv("R300FP_WHY")) printf("unfit: %s\n", o.error);
            unfit++;
            continue;
        }
        compiled++;
        trig += has_trig(&p);
        for (f = 0; f < 3; f++) {
            float gin[PIR_FI_COUNT][4];
            int c, res;
            memset(gin, 0, sizeof gin);
            for (j = 0; j < PIR_FI_COUNT; j++)
                for (c = 0; c < 4; c++) gin[j][c] = frnd(-1.5f, 1.5f);
            gin[PIR_FI_FOGC][1] = gin[PIR_FI_FOGC][2] = 0.0f, gin[PIR_FI_FOGC][3] = 1.0f;
            res = fragment(&ref, &o, (const float (*)[4])k, (const float (*)[4])gin, 2e-3f, &skipped);
            if (res < 0) {
                if (broke < 5)
                    printf("r300fp: a chip rule broken: %s (%d instructions, %d ALU, %d tex, %d nodes)\n", why, p.n,
                           o.nalu, o.ntex, o.nodes);
                broke++;
                break;
            }
            if (res == 0) {
                if (mism < 5) {
                    printf("r300fp: mismatch: chip %g %g %g %g killed %d; depth %g\n", H[0], H[1], H[2], H[3], killed,
                           Z);
                    if (mism < 2)
                        dump(&p, &o);
                    else
                        for (j = 0; j < p.n; j++)
                            printf("   %s mask %x sat %d\n", pir_op_name(p.ins[j].op), p.ins[j].d.mask, p.ins[j].sat);
                }
                mism++;
                break;
            }
        }
    }
    dunits = 0;
    CHECK(made > 3000);
    CHECK(compiled > made / 2);
    CHECK(broke == 0);
    CHECK(mism == 0);
    CHECK(skipped < 3 * compiled / 10);         /* (fragments: three a program) */
    printf("r300fp: %d programs%s, %d compiled (%d with SIN/COS), %d past the R300's limits, %d rule breaks, "
           "%d mismatches, %d fragments past infinities skipped\n", made, shadow ? " with SHADOW lookups" : "",
           compiled, trig, unfit, broke, mism, skipped);
    if (shadow)
        printf("r300fp: %d SHADOW lookups among them\n", lookups);
}

void unit_run(void)
{
    trig_sweep();
    conf_programs();
    rect_cube();
    random_programs(0);
    shadow_cases();
    echoes();
    random_programs(1);
}
