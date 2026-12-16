/* test_rkfprog.c - the NV30 fragment programs DOS-GL's nv30 back end makes (hal/src/nvidia/rkfprog.c), run through an
 * interpreter of the chip's encoding (Mesa's nvfx_shader.h, as docs/nv30.md gives it) against GL's own formulas: GL
 * 1.1's texture environments for every base format, GL_COMBINE_ARB's functions, operands and scales, two stages,
 * fog's three modes. The texels are those Rankine's swizzle words hand the program for each format (DRK1: L as
 * (L, L, L, 1), I as (I, I, I, I), A as (0, 0, 0, A)). */
#include "unit.h"
#include "nvidia/tnt2.h"
#include <string.h>

/* ---- The interpreter ------------------------------------------------------------------------------------------ */

typedef struct { float v[4]; } vec;

static vec R[64], H0;
static vec in[16];                      /* COL0 1, TEX n 4 + n */
static vec texel[16];                   /* what unit u samples (one texel: the test's textures are flat) */
static int tex_reads[16];               /* the input each unit's TEX read */
static int bad;                         /* a rule broken (one input per instruction, an unknown opcode...) */
static int reg_limit = 64;              /* the registers the program declares: none at or past it touched */

static float u2f(uint32_t u) { union { float f; uint32_t u; } c; c.u = u; return c.f; }
static float clampf(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

static vec src(uint32_t s, int input, const uint32_t *k)
{
    vec r, v;
    int c;
    const int type = (int)(s & 3), idx = (int)(s >> 2 & 63), neg = (int)(s >> 17 & 1);
    const unsigned swz = s >> 9 & 0xFFu;
    switch (type) {
    case 0:
        if (idx >= reg_limit)
            bad++;
        v = R[idx];
        break;
    case 1:
        if (input < 0) { bad++; memset(&v, 0, sizeof v); break; }
        v = in[input];
        break;
    case 2:
        for (c = 0; c < 4; c++)
            v.v[c] = u2f(k[c]);
        break;
    default: bad++; memset(&v, 0, sizeof v); break;
    }
    for (c = 0; c < 4; c++)
        r.v[c] = (neg ? -1.0f : 1.0f) * v.v[swz >> (2 * c) & 3];
    return r;
}

/* Runs the words; returns the instructions run (0: no END) */
/* The NV40's mode (docs/nv40.md, C5): the generator without LRP, and the interpreter refusing the NV30-only
 * opcodes (LRP 0x1F, RSQ 0x1B, LIT 0x1E, POW 0x26, RFL 0x36: Mesa's nvfx_shader.h). */
static int nv40;

static int run(const uint32_t *w, int nw)
{
    int pc = 0, ran = 0;
    memset(R, 0, sizeof R);
    memset(&H0, 0, sizeof H0);
    memset(tex_reads, -1, sizeof tex_reads);
    while (pc + 4 <= nw) {
        const uint32_t w0 = w[pc];
        const int end = (int)(w0 & 1), dst = (int)(w0 >> 1 & 63), half = (int)(w0 >> 7 & 1);
        const unsigned mask = w0 >> 9 & 0xFu;
        const int input = (int)(w0 >> 13 & 0xF), unit = (int)(w0 >> 17 & 0xF), op = (int)(w0 >> 24 & 0x3F);
        const int sat = (int)(w0 >> 31), scale = (int)(w[pc + 2] >> 28 & 7);
        const uint32_t s0 = w[pc + 1] & 0x3FFFFu, s1 = w[pc + 2] & 0x3FFFFu, s2 = w[pc + 3] & 0x3FFFFu;
        const int has_k = (s0 & 3) == 2 || (s1 & 3) == 2 || (s2 & 3) == 2;
        const uint32_t *k = has_k ? w + pc + 4 : NULL;
        const int reads_input = (s0 & 3) == 1 || (s1 & 3) == 1 || (s2 & 3) == 1 || op == 0x17 || op == 0x18;
        vec a, b, c, r;
        float f;
        int i;
        if ((w[pc + 1] & ~0x3FFFFu) != 0x1C9C0000u)
            bad++;                                      /* (the condition: always) */
        if (has_k && pc + 8 > nw)
            bad++;
        a = src(s0, reads_input ? input : -1, k);
        b = src(s1, reads_input ? input : -1, k);
        c = src(s2, reads_input ? input : -1, k);
        if (nv40 && (op == 0x1F || op == 0x1B || op == 0x1E || op == 0x26 || op == 0x36))
            bad++;
        switch (op) {
        case 0x00: memset(&r, 0, sizeof r); break;      /* (the closing NOP) */
        case 0x01: r = a; break;
        case 0x02: for (i = 0; i < 4; i++) r.v[i] = a.v[i] * b.v[i]; break;
        case 0x03: for (i = 0; i < 4; i++) r.v[i] = a.v[i] + b.v[i]; break;
        case 0x04: for (i = 0; i < 4; i++) r.v[i] = a.v[i] * b.v[i] + c.v[i]; break;
        case 0x05:
            f = a.v[0] * b.v[0] + a.v[1] * b.v[1] + a.v[2] * b.v[2];
            for (i = 0; i < 4; i++) r.v[i] = f;
            break;
        case 0x17:
        case 0x18:                                      /* (TXP: the test's texels are flat, q changes nothing) */
            if (input < 4) bad++;
            tex_reads[unit] = input;
            r = texel[unit];
            break;
        case 0x1C:
            f = exp2f(a.v[0]);
            for (i = 0; i < 4; i++) r.v[i] = f;
            break;
        case 0x1F: for (i = 0; i < 4; i++) r.v[i] = a.v[i] * b.v[i] + (1.0f - a.v[i]) * c.v[i]; break;
        default: bad++; memset(&r, 0, sizeof r); break;
        }
        if (scale != 0)
            bad++;                                      /* (the NV30 has no destination scale: t25, t38) */
        f = 1.0f;
        for (i = 0; i < 4; i++) {
            r.v[i] *= f;
            if (sat)
                r.v[i] = clampf(r.v[i]);
        }
        if (op != 0x00)
            for (i = 0; i < 4; i++)
                if (mask >> i & 1) {
                    if (half) {
                        if (dst != 0) bad++;
                        H0.v[i] = r.v[i];
                    } else {
                        if (dst >= reg_limit)
                            bad++;
                        R[dst].v[i] = r.v[i];
                    }
                }
        ran++;
        pc += has_k ? 8 : 4;
        if (end)
            return pc + 4 <= nw && w[pc] == 1 ? ran : (bad++, ran);  /* (Mesa's closing instruction follows) */
    }
    return 0;
}

/* ---- GL's formulas ----------------------------------------------------------------------------------------------- */

static vec V(float r, float g, float b, float a) { vec v; v.v[0] = r, v.v[1] = g, v.v[2] = b, v.v[3] = a; return v; }

/* What the chip samples for a family from a texture whose texels are t (GL's components of the format) */
static vec chip_texel(int fam, vec t)
{
    switch (fam) {
    case TNT2_FAM_RGB: return V(t.v[0], t.v[1], t.v[2], 1);
    case TNT2_FAM_ALPHA: return V(0, 0, 0, t.v[3]);
    case TNT2_FAM_LUM: return V(t.v[0], t.v[0], t.v[0], 1);
    case TNT2_FAM_LA: return V(t.v[0], t.v[0], t.v[0], t.v[3]);
    case TNT2_FAM_INT: return V(t.v[0], t.v[0], t.v[0], t.v[0]);
    default: return t;
    }
}

/* GL 1.3's table 3.22 (the texture environment functions) */
static vec gl_env(int env, int fam, vec f, vec t, vec cc)
{
    vec r = f;
    int i;
    const float L = t.v[0], A = t.v[3];
    float C[3];
    for (i = 0; i < 3; i++)
        C[i] = fam == TNT2_FAM_LUM || fam == TNT2_FAM_LA || fam == TNT2_FAM_INT ? L : t.v[i];
    switch (env) {
    case TNT2_ENV_REPLACE:
        if (fam != TNT2_FAM_ALPHA) for (i = 0; i < 3; i++) r.v[i] = C[i];
        if (fam == TNT2_FAM_ALPHA || fam == TNT2_FAM_LA || fam == TNT2_FAM_RGBA) r.v[3] = A;
        if (fam == TNT2_FAM_INT) r.v[3] = L;
        break;
    case TNT2_ENV_MODULATE:
        if (fam != TNT2_FAM_ALPHA) for (i = 0; i < 3; i++) r.v[i] = f.v[i] * C[i];
        if (fam == TNT2_FAM_ALPHA || fam == TNT2_FAM_LA || fam == TNT2_FAM_RGBA) r.v[3] = f.v[3] * A;
        if (fam == TNT2_FAM_INT) r.v[3] = f.v[3] * L;
        break;
    case TNT2_ENV_DECAL:
        if (fam == TNT2_FAM_RGB) for (i = 0; i < 3; i++) r.v[i] = C[i];
        if (fam == TNT2_FAM_RGBA) for (i = 0; i < 3; i++) r.v[i] = f.v[i] * (1 - A) + C[i] * A;
        break;
    case TNT2_ENV_BLEND:
        if (fam != TNT2_FAM_ALPHA) for (i = 0; i < 3; i++) r.v[i] = f.v[i] * (1 - C[i]) + cc.v[i] * C[i];
        if (fam == TNT2_FAM_ALPHA || fam == TNT2_FAM_LA || fam == TNT2_FAM_RGBA) r.v[3] = f.v[3] * A;
        if (fam == TNT2_FAM_INT) r.v[3] = f.v[3] * (1 - L) + cc.v[3] * L;
        break;
    case TNT2_ENV_ADD:
        if (fam != TNT2_FAM_ALPHA) for (i = 0; i < 3; i++) r.v[i] = clampf(f.v[i] + C[i]);
        if (fam == TNT2_FAM_ALPHA || fam == TNT2_FAM_LA || fam == TNT2_FAM_RGBA) r.v[3] = f.v[3] * A;
        if (fam == TNT2_FAM_INT) r.v[3] = clampf(f.v[3] + L);
        break;
    }
    return r;
}

/* GL_COMBINE_ARB's half h of a stage: prev, primary, its texel tex (the chip's), the other unit's oth, constant cc */
static float comb_arg(const tnt2_arg *a, int h, int c, vec prev, vec prim, vec cc, const vec *texels)
{
    const vec x = a->src == TNT2_CSRC_PREVIOUS ? prev : a->src == TNT2_CSRC_PRIMARY ? prim
                : a->src == TNT2_CSRC_CONSTANT ? cc : texels[a->src];
    const int alpha = h || a->op == TNT2_COP_ALPHA || a->op == TNT2_COP_ONE_MINUS_ALPHA;
    const float v = alpha ? x.v[3] : x.v[c];
    return a->op == TNT2_COP_ONE_MINUS_COLOR || a->op == TNT2_COP_ONE_MINUS_ALPHA ? 1 - v : v;
}

static vec gl_combine(const tnt2_stage *s, vec prev, vec prim, vec cc, const vec *texels)
{
    vec r = prev;
    int h, c;
    for (h = 0; h < 2; h++) {
        const int fn = s->fn[h];
        for (c = h ? 3 : 0; c < (h ? 4 : 3); c++) {
            const float a0 = comb_arg(&s->arg[h][0], h, c, prev, prim, cc, texels);
            const float a1 = comb_arg(&s->arg[h][1], h, c, prev, prim, cc, texels);
            const float a2 = comb_arg(&s->arg[h][2], h, c, prev, prim, cc, texels);
            float v;
            if (h && s->fn[0] == TNT2_CMB_DOT3_RGBA)
                break;
            switch (fn) {
            case TNT2_CMB_REPLACE: v = a0; break;
            case TNT2_CMB_ADD: v = a0 + a1; break;
            case TNT2_CMB_ADD_SIGNED: v = a0 + a1 - 0.5f; break;
            case TNT2_CMB_INTERPOLATE: v = a0 * a2 + a1 * (1 - a2); break;
            case TNT2_CMB_SUBTRACT: v = a0 - a1; break;
            case TNT2_CMB_DOT3_RGB: case TNT2_CMB_DOT3_RGBA: {
                int i;
                v = 0;
                for (i = 0; i < 3; i++)
                    v += (comb_arg(&s->arg[0][0], 0, i, prev, prim, cc, texels) - 0.5f) *
                         (comb_arg(&s->arg[0][1], 0, i, prev, prim, cc, texels) - 0.5f);
                v *= 4;
                if (fn == TNT2_CMB_DOT3_RGBA)
                    r.v[3] = clampf(v * (float)s->scale[0]);
                break;
            }
            default: v = a0 * a1; break;
            }
            r.v[c] = clampf(v * (float)(s->scale[h] ? s->scale[h] : 1));
        }
    }
    return r;
}

/* ---- The cases ------------------------------------------------------------------------------------------------- */

static int cases;

static int close4(vec a, vec b, float eps)
{
    int i;
    for (i = 0; i < 4; i++)
        if (fabsf(a.v[i] - b.v[i]) > eps)
            return 0;
    return 1;
}

/* One program: n stages, fog; the chip's answer against want */
static void check_prog(const char *what, int n, const tnt2_stage *st, const float env[2][4], int fog, float fa, float fb,
                       const float *fogc, vec want)
{
    uint32_t w[TNT2_FPROG_WORDS];
    unsigned tex;
    int nw, ran, u, regs;
    memset(w, 0, sizeof w);
    nw = tnt2_rankine_fprog_build(w, &tex, &regs, n, st, env, fog, fa, fb, fogc);
    bad = 0;
    reg_limit = regs;
    if (n <= 2 && (n == 0 || st[0].env != TNT2_ENV_COMBINE) && (n < 2 || st[1].env != TNT2_ENV_COMBINE))
        CHECK(regs <= 2 + n);                           /* (GL 1.1's: the colour and the texels, fog in a texel's) */
    CHECK(nw > 0 && nw <= TNT2_FPROG_WORDS);
    ran = run(w, nw);
    cases++;
    CHECK(ran > 0);
    CHECK(bad == 0);
    for (u = 0; u < n; u++)
        CHECK(tex_reads[u] == 4 + u);                   /* (each unit samples its own set) */
    CHECK(tex == ((1u << (n + (fog ? 1 : 0))) - 1u));
    if (!close4(H0, want, 1e-4f) || bad || !ran) {
        unit_failures++;
        fprintf(stderr, "%s: got %.4f %.4f %.4f %.4f, want %.4f %.4f %.4f %.4f (bad %d, %d words)\n", what,
                H0.v[0], H0.v[1], H0.v[2], H0.v[3], want.v[0], want.v[1], want.v[2], want.v[3], bad, nw);
    }
    {   /* (D4) built again fetching by TXP (the card's transform keeps q): the same words but the fetches' opcode,
         * the same answer */
        uint32_t w2[TNT2_FPROG_WORDS];
        unsigned tex2;
        int regs2, nw2, i, diff = 0, fetches = 0;
        memset(w2, 0, sizeof w2);
        tnt2_rk_fp_txp = 1;
        nw2 = tnt2_rankine_fprog_build(w2, &tex2, &regs2, n, st, env, fog, fa, fb, fogc);
        tnt2_rk_fp_txp = 0;
        CHECK(nw2 == nw && tex2 == tex && regs2 == regs);
        for (i = 0; i < nw && i < nw2; i++)
            if (w2[i] != w[i]) {
                if ((w[i] >> 24 & 0x3Fu) == 0x17u && (w2[i] ^ w[i]) == (0x17u ^ 0x18u) << 24)
                    fetches++;
                else
                    diff++;
            }
        CHECK(diff == 0 && fetches == n);
        bad = 0;
        ran = run(w2, nw2);
        CHECK(ran > 0 && bad == 0 && close4(H0, want, 1e-4f));
    }
}

static const vec prim0 = { { 0.8f, 0.6f, 0.3f, 0.7f } };
static const vec tex0 = { { 0.25f, 0.5f, 0.9f, 0.4f } }, tex1 = { { 0.6f, 0.1f, 0.35f, 0.55f } };
static const float envc[2][4] = { { 0.2f, 0.7f, 0.45f, 0.65f }, { 0.9f, 0.3f, 0.15f, 0.25f } };

static void setup(int fam0, int fam1)
{
    memset(in, 0, sizeof in);
    in[1] = prim0;
    texel[0] = chip_texel(fam0, tex0);
    texel[1] = chip_texel(fam1, tex1);
}

static void test_untextured(void)
{
    setup(0, 0);
    check_prog("no texture", 0, NULL, envc, 0, 0, 1, NULL, prim0);
}

static void test_env(void)
{
    static const char *const en[] = { "REPLACE", "MODULATE", "DECAL", "ADD", "BLEND" };
    static const char *const fn[] = { "RGBA", "RGB", "ALPHA", "LUM", "LA", "INT" };
    int e, f, e2, f2;
    char what[96];
    for (e = 0; e < 5; e++)
        for (f = 0; f < 6; f++) {
            tnt2_stage st[2];
            memset(st, 0, sizeof st);
            st[0].env = e, st[0].family = f;
            setup(f, 0);
            snprintf(what, sizeof what, "%s on %s", en[e], fn[f]);
            check_prog(what, 1, st, envc, 0, 0, 1, NULL, gl_env(e, f, prim0, tex0, *(const vec *)envc[0]));
        }
    /* two stages: every pair of environments on a few families */
    for (e = 0; e < 5; e++)
        for (e2 = 0; e2 < 5; e2++)
            for (f = 0; f < 6; f += 3)
                for (f2 = 1; f2 < 6; f2 += 2) {
                    tnt2_stage st[2];
                    vec mid;
                    memset(st, 0, sizeof st);
                    st[0].env = e, st[0].family = f, st[1].env = e2, st[1].family = f2;
                    setup(f, f2);
                    mid = gl_env(e, f, prim0, tex0, *(const vec *)envc[0]);
                    snprintf(what, sizeof what, "%s on %s, then %s on %s", en[e], fn[f], en[e2], fn[f2]);
                    check_prog(what, 2, st, envc, 0, 0, 1, NULL, gl_env(e2, f2, mid, tex1, *(const vec *)envc[1]));
                }
}

static tnt2_arg A(int src, int op) { tnt2_arg a; a.src = src, a.op = op; return a; }

static void combine_case(const char *what, int fn_rgb, int fn_a, int scale_rgb, int scale_a, const tnt2_arg rgb[3],
                         const tnt2_arg alpha[3], int second)
{
    tnt2_stage st[2];
    vec texels[2], want;
    int i, n = second ? 2 : 1;
    memset(st, 0, sizeof st);
    setup(TNT2_FAM_RGBA, TNT2_FAM_RGBA);
    texels[0] = texel[0], texels[1] = texel[1];
    if (second) {
        st[0].env = TNT2_ENV_MODULATE, st[0].family = TNT2_FAM_RGBA;
    }
    st[n - 1].env = TNT2_ENV_COMBINE, st[n - 1].family = TNT2_FAM_RGBA;
    st[n - 1].fn[0] = fn_rgb, st[n - 1].fn[1] = fn_a, st[n - 1].scale[0] = scale_rgb, st[n - 1].scale[1] = scale_a;
    for (i = 0; i < 3; i++)
        st[n - 1].arg[0][i] = rgb[i], st[n - 1].arg[1][i] = alpha[i];
    if (second) {
        const vec mid = gl_env(TNT2_ENV_MODULATE, TNT2_FAM_RGBA, prim0, tex0, *(const vec *)envc[0]);
        want = gl_combine(&st[1], mid, prim0, *(const vec *)envc[1], texels);
    } else
        want = gl_combine(&st[0], prim0, prim0, *(const vec *)envc[0], texels);
    check_prog(what, n, st, envc, 0, 0, 1, NULL, want);
}

static void test_combine(void)
{
    const int P = TNT2_CSRC_PREVIOUS, Q = TNT2_CSRC_PRIMARY, K = TNT2_CSRC_CONSTANT;
    const int C = TNT2_COP_COLOR, MC = TNT2_COP_ONE_MINUS_COLOR, AL = TNT2_COP_ALPHA, MA = TNT2_COP_ONE_MINUS_ALPHA;
    int second, fn, sc;
    char what[96];
    for (second = 0; second < 2; second++) {
        const int self = second;
        tnt2_arg r1[3], a1[3];
        for (fn = TNT2_CMB_REPLACE; fn <= TNT2_CMB_SUBTRACT; fn++)
            for (sc = 1; sc <= 4; sc *= 2) {
                r1[0] = A(self, C), r1[1] = A(P, C), r1[2] = A(K, AL);
                a1[0] = A(self, AL), a1[1] = A(Q, AL), a1[2] = A(K, MA);
                snprintf(what, sizeof what, "combine %d x%d (stage %d)", fn, sc, second);
                combine_case(what, fn, fn, sc, sc == 4 ? 1 : sc, r1, a1, second);
                r1[0] = A(K, MC), r1[1] = A(self, MA), r1[2] = A(Q, MC);
                a1[0] = A(P, MA), a1[1] = A(K, AL), a1[2] = A(self, AL);
                snprintf(what, sizeof what, "combine %d x%d, one minus (stage %d)", fn, sc, second);
                combine_case(what, fn, fn, sc, 1, r1, a1, second);
            }
        /* DOT3 with its scales; the other unit's texel as an argument (stage 1: TEXTURE0) */
        for (sc = 1; sc <= 4; sc *= 2) {
            r1[0] = A(self, C), r1[1] = A(second ? 0 : Q, C), r1[2] = A(P, C);
            a1[0] = A(P, AL), a1[1] = A(K, AL), a1[2] = A(P, AL);
            snprintf(what, sizeof what, "DOT3_RGB x%d (stage %d)", sc, second);
            combine_case(what, TNT2_CMB_DOT3_RGB, TNT2_CMB_MODULATE, sc, 1, r1, a1, second);
            snprintf(what, sizeof what, "DOT3_RGBA x%d (stage %d)", sc, second);
            combine_case(what, TNT2_CMB_DOT3_RGBA, TNT2_CMB_MODULATE, sc, 1, r1, a1, second);
        }
    }
}

/* fog: the back end's coefficients (gl/src/backend/nv30/backend.c's validate) */
static void test_fog(void)
{
    static const float fogc[3] = { 0.5f, 0.55f, 0.6f };
    const float start = 2.0f, end = 50.0f, density = 0.035f;
    int mode, k;
    for (mode = 1; mode <= 3; mode++)
        for (k = 0; k < 6; k++) {
            const float d = k * 13.0f;
            float fa, fb = 0, f;
            tnt2_stage st[2];
            vec want;
            char what[64];
            int i;
            memset(st, 0, sizeof st);
            st[0].env = TNT2_ENV_MODULATE, st[0].family = TNT2_FAM_RGB;
            if (mode == 1)
                fa = -1.0f / (end - start), fb = end / (end - start), f = (end - d) / (end - start);
            else if (mode == 2)
                fa = -density * 1.44269504f, f = expf(-density * d);
            else
                fa = -density * density * 1.44269504f, f = expf(-(density * d) * (density * d));
            f = clampf(f);
            setup(TNT2_FAM_RGB, 0);
            in[5] = V(d, 0, 0, 1);                      /* (the fog set after the one unit's) */
            want = gl_env(TNT2_ENV_MODULATE, TNT2_FAM_RGB, prim0, tex0, *(const vec *)envc[0]);
            for (i = 0; i < 3; i++)
                want.v[i] = f * want.v[i] + (1 - f) * fogc[i];
            snprintf(what, sizeof what, "fog mode %d at %g", mode, d);
            check_prog(what, 1, st, envc, mode, fa, fb, fogc, want);
        }
}

/* ---- Glide's combines (FX5) ----------------------------------------------------------------------------------- */

static vec g_iter, g_const, g_tex;

static float gval(const tnt2_gsrc *s, int half, int c, int force_alpha)
{
    const vec x = s->src == TNT2_GS_ITER ? g_iter : s->src == TNT2_GS_CONST ? g_const : g_tex;
    if (s->src == TNT2_GS_ZERO) return 0;
    if (s->src == TNT2_GS_ONE) return 1;
    return half || s->alpha || force_alpha ? x.v[3] : x.v[c];
}

/* The Voodoo's combine unit (the Glide 2.4 reference's grColorCombine table) */
static float voodoo_half(const tnt2_ghalf *g, int half, int c)
{
    const float L = gval(&g->local, half, c, 0), O = gval(&g->other, half, c, 0), AL = gval(&g->alocal, half, c, 1);
    float f = gval(&g->factor, half, c, 0), r;
    if (g->factor_inv)
        f = 1 - f;
    switch (g->func) {
    case TNT2_GF_ZERO: r = 0; break;
    case TNT2_GF_LOCAL: r = L; break;
    case TNT2_GF_LOCAL_ALPHA: r = AL; break;
    case TNT2_GF_SCALE_OTHER: r = f * O; break;
    case TNT2_GF_SCALE_OTHER_ADD_LOCAL: r = f * O + L; break;
    case TNT2_GF_SCALE_OTHER_ADD_LOCAL_ALPHA: r = f * O + AL; break;
    case TNT2_GF_SCALE_OTHER_MINUS_LOCAL: r = f * (O - L); break;
    case TNT2_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL: r = f * (O - L) + L; break;
    case TNT2_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA: r = f * (O - L) + AL; break;
    case TNT2_GF_SCALE_MINUS_LOCAL_ADD_LOCAL: r = -f * L + L; break;
    case TNT2_GF_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA: r = -f * L + AL; break;
    default: r = 0; break;
    }
    r = clampf(r);
    return g->invert ? 1 - r : r;
}

static void check_glide(const char *what, int textured, const tnt2_ghalf *c, const tnt2_ghalf *a, int att, int fog)
{
    static const float fogc[3] = { 0.3f, 0.35f, 0.9f };
    uint32_t w[TNT2_FPROG_WORDS];
    unsigned tex;
    const int kset = textured ? 1 : 0;
    const float ff = 0.375f;
    vec want;
    int nw, ran, i, regs;
    memset(in, 0, sizeof in);
    in[1] = g_iter;
    in[4 + kset] = g_const;
    in[5 + kset] = V(ff, 0, 0, 1);
    texel[0] = g_tex;
    nw = tnt2_rankine_fprog_glide_build(w, &tex, &regs, textured, c, a, att, fog, fogc);
    bad = 0;
    reg_limit = regs;
    CHECK(regs <= 8);
    ran = run(w, nw);
    cases++;
    for (i = 0; i < 3; i++)
        want.v[i] = voodoo_half(c, 0, i);
    want.v[3] = voodoo_half(a, 1, 3);
    if (att && textured)
        want.v[3] *= g_tex.v[3];
    if (fog)
        for (i = 0; i < 3; i++)
            want.v[i] = ff * want.v[i] + (1 - ff) * fogc[i];
    CHECK(tex == (1u << (kset + 1 + (fog ? 1 : 0))) - 1u);
    CHECK(!textured || tex_reads[0] == 4);
    if (!close4(H0, want, 1e-4f) || bad || !ran) {
        unit_failures++;
        fprintf(stderr, "%s: got %.4f %.4f %.4f %.4f, want %.4f %.4f %.4f %.4f (bad %d, %d words)\n", what,
                H0.v[0], H0.v[1], H0.v[2], H0.v[3], want.v[0], want.v[1], want.v[2], want.v[3], bad, nw);
    }
}

static tnt2_gsrc GS(int src, int alpha) { tnt2_gsrc g; g.src = src, g.alpha = alpha; return g; }

static void test_glide(void)
{
    static const int funcs[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0x10 };
    const int srcs[4][4] = {                    /* local, other, local alpha, factor */
        { TNT2_GS_ITER, TNT2_GS_TEX, TNT2_GS_CONST, TNT2_GS_TEX },
        { TNT2_GS_CONST, TNT2_GS_ITER, TNT2_GS_ITER, TNT2_GS_CONST },
        { TNT2_GS_ITER, TNT2_GS_CONST, TNT2_GS_TEX, TNT2_GS_ONE },
        { TNT2_GS_TEX, TNT2_GS_ITER, TNT2_GS_ITER, TNT2_GS_ZERO },
    };
    int fi, si, var, textured;
    char what[96];
    g_iter = V(0.8f, 0.45f, 0.2f, 0.6f);
    g_const = V(0.3f, 0.9f, 0.55f, 0.35f);
    g_tex = V(0.65f, 0.25f, 0.95f, 0.7f);
    for (textured = 0; textured < 2; textured++)
        for (fi = 0; fi < 11; fi++)
            for (si = 0; si < 4; si++)
                for (var = 0; var < 8; var++) {
                    tnt2_ghalf c, a;
                    const int *sr = srcs[si];
                    if (!textured && (sr[0] == TNT2_GS_TEX || sr[1] == TNT2_GS_TEX || sr[2] == TNT2_GS_TEX ||
                                      sr[3] == TNT2_GS_TEX))
                        continue;
                    memset(&c, 0, sizeof c);
                    c.func = funcs[fi];
                    c.local = GS(sr[0], 0), c.other = GS(sr[1], 0), c.alocal = GS(sr[2], 1);
                    c.factor = GS(sr[3], (var & 4) != 0);        /* (the factor: a colour or an alpha) */
                    c.factor_inv = var & 1, c.invert = (var & 2) != 0;
                    a = c;
                    a.func = funcs[(fi + 3) % 11], a.factor_inv = !(var & 1), a.invert = (var & 4) != 0;
                    snprintf(what, sizeof what, "glide func %d/%d sources %d variant %d%s", c.func, a.func, si, var,
                             textured ? " textured" : "");
                    check_glide(what, textured, &c, &a, var == 5, var == 6 || var == 7);
                }
}

void unit_run(void)
{
    for (nv40 = 0; nv40 < 2; nv40++) {          /* (the NV30's programs, then the NV40's) */
        tnt2_rkfprog_nv40(nv40);
        test_untextured();
        test_env();
        test_combine();
        test_fog();
        test_glide();
    }
    CHECK(cases > 1000);
}
