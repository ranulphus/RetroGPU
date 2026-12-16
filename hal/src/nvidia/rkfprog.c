/* rkfprog.c - GL's texture environments as an NV30 fragment program (FX4; RetroGPU's docs/nv30.md): the words only, no
 * chip (rankine.c writes them to video memory and makes them the active program; tests/host's test_rkfprog runs them
 * through an interpreter against GL's formulas). */
#include "nvidia/tnt2.h"
#include <string.h>

static uint32_t f2u(float f) { union { float f; uint32_t u; } c; c.f = f; return c.u; }

/* The NV30's encoding (Mesa's nvfx_shader.h, nvfx_fragprog.c): four words an instruction; word 0 the end bit, the
 * destination register (bits 1-6; the half output H0 is register 0 with bit 7), the write mask (9-12), the one input
 * read (13-16: COL0 1, TEX n 4 + n), the texture unit (17-20), the opcode (24-29), saturate (31); words 1-3 the
 * sources (type 0 temp, 1 input, 2 constant; the temp's index at 2; the swizzle at 9, two bits a component; negate
 * 17), word 1 also the condition (always: 0x1C9C0000), word 2 the destination's scale (28-30: 1 x2, 2 x4). At most one
 * input and one constant an instruction; a constant's four words right after its instruction.
 * Temps (fp32: no rounding between the stages), packed low: the NV3x's fragment rate falls with the registers a
 * program declares (FP_CONTROL's used registers, from the highest written or read, as Mesa counts them; the first
 * GLQuake run declared 12 for every program and ran at 27 fps). R1 the colour as it goes, R2 and R3 the units'
 * texels, then (GL_COMBINE_ARB's only) the primary colour, ones, halves, an argument's 1 - x (three), DOT3's two
 * differences, ADD_SIGNED's sum and a result before its scale; fog's factor in R2 once the texels are done with; H0
 * written at the end. No destination scale (word 2's bits 28-30): the NV30 ignores it. */
/* (D4) GL's texels fetched by TXP (divided by q per pixel: the card's transform keeps q) rather than TEX */
int tnt2_rk_fp_txp;

enum { OP_MOV = 0x01, OP_MUL = 0x02, OP_ADD = 0x03, OP_MAD = 0x04, OP_DP3 = 0x05, OP_TEX = 0x17, OP_TXP = 0x18, OP_EX2 = 0x1C,
       OP_LRP = 0x1F };
#define SWZ_XYZW 0xE4u
#define SWZ_XXXX 0x00u
#define SWZ_YYYY 0x55u
#define SWZ_WWWW 0xFFu
#define M_RGB 0x7u
#define M_A   0x8u
#define M_ALL 0xFu

typedef struct { int type, idx; unsigned swz; int neg; } fs;        /* type 0 temp, 1 input, 2 constant, 3 unused */

static uint32_t *fpw;
static int nfw, maxreg;                                 /* (the highest temp written or read) */

static fs T(int i, unsigned swz) { fs s; s.type = 0, s.idx = i, s.swz = swz, s.neg = 0; return s; }
static fs IN(unsigned swz) { fs s; s.type = 1, s.idx = 0, s.swz = swz, s.neg = 0; return s; }
static fs K(unsigned swz) { fs s; s.type = 2, s.idx = 0, s.swz = swz, s.neg = 0; return s; }
static fs NONE(void) { fs s; s.type = 3, s.idx = 0, s.swz = SWZ_XYZW, s.neg = 0; return s; }
static fs NEG(fs s) { s.neg ^= 1; return s; }

static uint32_t src_word(fs s)
{
    uint32_t w = (uint32_t)(s.type == 3 ? 1 : s.type) | (s.swz & 0xFFu) << 9 | (s.neg ? 1u << 17 : 0u);
    if (s.type == 0)
        w |= (uint32_t)s.idx << 2;
    return w;
}

/* One instruction: op into temp dst (dst < 0: H0, the output) masked; input: the input it reads (-1 none); unit the
 * texture unit (TEX); k: its constant (NULL none) */
static void emit(int op, int dst, unsigned mask, int sat, int scale, int input, int unit, fs a, fs b, fs c,
                 const float *k)
{
    uint32_t *w = fpw + nfw;
    if (nfw + 8 > TNT2_FPROG_WORDS - 4)
        return;
    if (dst > maxreg) maxreg = dst;
    if (a.type == 0 && a.idx > maxreg) maxreg = a.idx;
    if (b.type == 0 && b.idx > maxreg) maxreg = b.idx;
    if (c.type == 0 && c.idx > maxreg) maxreg = c.idx;
    w[0] = (uint32_t)op << 24 | (dst < 0 ? 0x80u : (uint32_t)dst << 1) | (mask & 0xFu) << 9 |
           (input >= 0 ? (uint32_t)input << 13 : 0u) | (uint32_t)unit << 17 | (sat ? 0x80000000u : 0u);
    w[1] = 0x1C9C0000u | src_word(a);
    w[2] = (uint32_t)scale << 28 | src_word(b);
    w[3] = src_word(c);
    nfw += 4;
    if (k) {
        int i;
        for (i = 0; i < 4; i++)
            fpw[nfw + i] = f2u(k[i]);
        nfw += 4;
    }
}

static void mov(int dst, unsigned mask, int sat, fs a, int input, const float *k)
{
    emit(OP_MOV, dst, mask, sat, 0, input, 0, a, NONE(), NONE(), k);
}

/* The NV40's programs (docs/nv40.md, C5): it has no LRP (nor RSQ, LIT, POW: Mesa's nvfx_shader.h), so a blend
 * dst = a b + (1 - a) c goes as Mesa's nvfx_fragprog.c makes it, MAD tmp, -a, c, c then MAD dst, a, b, tmp
 * (saturated on the second): tmp a register neither a nor b is, under the same mask; the constant follows each
 * instruction that reads it. */
static int rk_nv40;

void tnt2_rkfprog_nv40(int on) { rk_nv40 = on; }

static void lrp(int dst, unsigned mask, int sat, fs a, fs b, fs c, const float *k, int tmp)
{
    if (!rk_nv40) {
        emit(OP_LRP, dst, mask, sat, 0, -1, 0, a, b, c, k);
        return;
    }
    emit(OP_MAD, tmp, mask, 0, 0, -1, 0, NEG(a), c, c, a.type == 2 || c.type == 2 ? k : NULL);
    emit(OP_MAD, dst, mask, sat, 0, -1, 0, a, b, T(tmp, SWZ_XYZW), a.type == 2 || b.type == 2 ? k : NULL);
}

/* GL's registers (above): the colour, the texels, the combines' extras from X0 */
#define G_C 1
#define G_T(u) (2 + (u))
#define G_FOG 2
static int X0;
#define X_PRIM   (X0)
#define X_ONES   (X0 + 1)
#define X_HALF   (X0 + 2)
#define X_MINUS  (X0 + 3)               /* (three) */
#define X_D0     (X0 + 6)
#define X_D1     (X0 + 7)
#define X_SUM    (X0 + 8)
#define X_SCALED (X0 + 9)

/* GL 1.1's environments by family (as the R300's stage_ops) */
enum { R_CUR, R_TEX, R_MOD, R_ADD, R_DECAL, R_BLEND };
enum { A_CUR, A_TEX, A_MOD, A_ADD, A_BLEND };

static void stage_ops(int env, int fam, int *r, int *a)
{
    const int rgbless = fam == TNT2_FAM_ALPHA, alphaless = fam == TNT2_FAM_RGB || fam == TNT2_FAM_LUM;
    switch (env) {
    case TNT2_ENV_REPLACE:
        *r = rgbless ? R_CUR : R_TEX, *a = alphaless ? A_CUR : A_TEX;
        break;
    case TNT2_ENV_DECAL:
        *r = fam == TNT2_FAM_RGBA ? R_DECAL : fam == TNT2_FAM_RGB ? R_TEX : R_CUR, *a = A_CUR;
        break;
    case TNT2_ENV_BLEND:
        *r = rgbless ? R_CUR : R_BLEND, *a = alphaless ? A_CUR : fam == TNT2_FAM_INT ? A_BLEND : A_MOD;
        break;
    case TNT2_ENV_ADD:
        *r = rgbless ? R_CUR : R_ADD, *a = alphaless ? A_CUR : fam == TNT2_FAM_INT ? A_ADD : A_MOD;
        break;
    default:
        *r = rgbless ? R_CUR : R_MOD, *a = alphaless ? A_CUR : A_MOD;
        break;
    }
}

/* op into the colour's masked components, saturated, times scale: the NV30 has no destination scale (Mesa sets the
 * field on the NV40 only; t25 and t38 on bench G drew unscaled with it), so the result unsaturated first, then a
 * multiply */
static void scaled(int op, unsigned mask, int scale, fs a, fs b, fs c, const float *k)
{
    float s4[4];
    if (scale <= 1) {
        if (op == OP_LRP)
            lrp(G_C, mask, 1, a, b, c, k, X_SUM);       /* (X_SUM: ADD_SIGNED's only, never an argument) */
        else
            emit(op, G_C, mask, 1, 0, -1, 0, a, b, c, k);
        return;
    }
    if (op == OP_LRP)
        lrp(X_SCALED, mask, 0, a, b, c, k, X_SUM);
    else
        emit(op, X_SCALED, mask, 0, 0, -1, 0, a, b, c, k);
    s4[0] = s4[1] = s4[2] = s4[3] = (float)scale;
    emit(OP_MUL, G_C, mask, 1, 0, -1, 0, T(X_SCALED, SWZ_XYZW), K(SWZ_XYZW), NONE(), s4);
}

/* GL_COMBINE_ARB's half (0 colour, 1 alpha) of a stage into the colour */
static void combine_half(int alpha, const tnt2_stage *s, const float *env)
{
    fs arg[3];
    const unsigned mask = alpha ? M_A : M_RGB;
    const int fn = s->fn[alpha], scale = s->scale[alpha] >= 4 ? 4 : s->scale[alpha] >= 2 ? 2 : 1;
    const int nargs = fn == TNT2_CMB_REPLACE ? 1 : fn == TNT2_CMB_INTERPOLATE ? 3 : 2;
    const float *k;
    int i;
    if (alpha && s->fn[0] == TNT2_CMB_DOT3_RGBA)
        return;
    for (i = 0; i < nargs; i++) {
        const tnt2_arg *a = &s->arg[alpha][i];
        const int use_alpha = alpha || a->op == TNT2_COP_ALPHA || a->op == TNT2_COP_ONE_MINUS_ALPHA;
        const int minus = a->op == TNT2_COP_ONE_MINUS_COLOR || a->op == TNT2_COP_ONE_MINUS_ALPHA;
        const unsigned swz = use_alpha ? SWZ_WWWW : SWZ_XYZW;
        fs x;
        if (a->src == TNT2_CSRC_PREVIOUS) x = T(G_C, swz);
        else if (a->src == TNT2_CSRC_PRIMARY) x = T(X_PRIM, swz);
        else if (a->src == TNT2_CSRC_CONSTANT) x = K(swz);
        else x = T(G_T(a->src), swz);
        if (minus) {                                    /* 1 - x */
            emit(OP_ADD, X_MINUS + i, M_ALL, 0, 0, -1, 0, T(X_ONES, SWZ_XYZW), NEG(x), NONE(), x.type == 2 ? env : NULL);
            x = T(X_MINUS + i, SWZ_XYZW);
        }
        arg[i] = x;
    }
    for (i = nargs; i < 3; i++)
        arg[i] = NONE();
    /* (one constant an instruction: every CONSTANT argument is the stage's one; its words follow only an instruction
     * that reads it, or the chip takes them for the next instruction) */
    k = arg[0].type == 2 || arg[1].type == 2 || arg[2].type == 2 ? env : NULL;
    switch (fn) {
    case TNT2_CMB_REPLACE:
        scaled(OP_MOV, mask, scale, arg[0], NONE(), NONE(), k);
        break;
    case TNT2_CMB_ADD:
        scaled(OP_ADD, mask, scale, arg[0], arg[1], NONE(), k);
        break;
    case TNT2_CMB_SUBTRACT:
        scaled(OP_ADD, mask, scale, arg[0], NEG(arg[1]), NONE(), k);
        break;
    case TNT2_CMB_ADD_SIGNED:                           /* a0 + a1 - 0.5 */
        emit(OP_ADD, X_SUM, mask, 0, 0, -1, 0, arg[0], arg[1], NONE(), k);
        scaled(OP_ADD, mask, scale, T(X_SUM, SWZ_XYZW), NEG(T(X_HALF, SWZ_XYZW)), NONE(), NULL);
        break;
    case TNT2_CMB_INTERPOLATE:                          /* a0 a2 + a1 (1 - a2): LRP a2, a0, a1 */
        scaled(OP_LRP, mask, scale, arg[2], arg[0], arg[1], k);
        break;
    case TNT2_CMB_DOT3_RGB:
    case TNT2_CMB_DOT3_RGBA:                            /* 4 ((a0 - 0.5) . (a1 - 0.5)) times the scale */
        emit(OP_ADD, X_D0, M_ALL, 0, 0, -1, 0, arg[0], NEG(T(X_HALF, SWZ_XYZW)), NONE(), arg[0].type == 2 ? env : NULL);
        emit(OP_ADD, X_D1, M_ALL, 0, 0, -1, 0, arg[1], NEG(T(X_HALF, SWZ_XYZW)), NONE(), arg[1].type == 2 ? env : NULL);
        scaled(OP_DP3, fn == TNT2_CMB_DOT3_RGBA ? M_ALL : M_RGB, 4 * scale, T(X_D0, SWZ_XYZW), T(X_D1, SWZ_XYZW),
               NONE(), NULL);
        break;
    default:                                            /* MODULATE */
        scaled(OP_MUL, mask, scale, arg[0], arg[1], NONE(), k);
        break;
    }
}

int tnt2_rankine_fprog_build(uint32_t *out, unsigned *tex_units, int *regs, int n, const tnt2_stage *st,
                             const float env[2][4], int fog, float fa, float fb, const float *fogc)
{
    static const float ones[4] = { 1, 1, 1, 1 }, halves[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
    int u, combines = 0;
    unsigned tex = 0;
    fpw = out, nfw = 0, maxreg = 1;
    X0 = G_T(n);
    mov(G_C, M_ALL, 0, IN(SWZ_XYZW), 1, NULL);          /* the colour = f[COL0] */
    for (u = 0; u < n; u++)
        combines |= st[u].env == TNT2_ENV_COMBINE;
    if (combines) {                                     /* (GL_COMBINE_ARB's PRIMARY_COLOR; its constants) */
        mov(X_PRIM, M_ALL, 0, T(G_C, SWZ_XYZW), -1, NULL);
        mov(X_ONES, M_ALL, 0, K(SWZ_XYZW), -1, ones);
        mov(X_HALF, M_ALL, 0, K(SWZ_XYZW), -1, halves);
    }
    for (u = 0; u < n; u++) {                           /* TEX unit u's texel, f[TEX u] */
        emit(tnt2_rk_fp_txp ? OP_TXP : OP_TEX, G_T(u), M_ALL, 0, 0, 4 + u, u, IN(SWZ_XYZW), NONE(), NONE(), NULL);
        tex |= 1u << u;
    }
    for (u = 0; u < n; u++) {
        const fs t = T(G_T(u), SWZ_XYZW), cur = T(G_C, SWZ_XYZW);
        int r, a;
        if (st[u].env == TNT2_ENV_COMBINE) {
            combine_half(0, &st[u], env[u]);
            combine_half(1, &st[u], env[u]);
            continue;
        }
        stage_ops(st[u].env, st[u].family, &r, &a);
        switch (r) {
        case R_TEX: emit(OP_MOV, G_C, M_RGB, 1, 0, -1, 0, t, NONE(), NONE(), NULL); break;
        case R_MOD: emit(OP_MUL, G_C, M_RGB, 1, 0, -1, 0, cur, t, NONE(), NULL); break;
        case R_ADD: emit(OP_ADD, G_C, M_RGB, 1, 0, -1, 0, cur, t, NONE(), NULL); break;
        case R_DECAL: lrp(G_C, M_RGB, 1, T(G_T(u), SWZ_WWWW), t, cur, NULL, G_C); break;
        case R_BLEND: lrp(G_C, M_RGB, 1, t, K(SWZ_XYZW), cur, env[u], G_C); break;
        default: break;
        }
        switch (a) {
        case A_TEX: emit(OP_MOV, G_C, M_A, 1, 0, -1, 0, t, NONE(), NONE(), NULL); break;
        case A_MOD: emit(OP_MUL, G_C, M_A, 1, 0, -1, 0, cur, t, NONE(), NULL); break;
        case A_ADD: emit(OP_ADD, G_C, M_A, 1, 0, -1, 0, cur, t, NONE(), NULL); break;
        case A_BLEND: lrp(G_C, M_A, 1, t, K(SWZ_XYZW), cur, env[u], G_C); break;
        default: break;
        }
    }
    if (fog) {
        /* the factor into R2.w (the texels done with) from the fog set's first component d (f[TEX n]), then the
         * colour's rgb = f colour + (1 - f) fogc */
        float c[4];
        const int in = 4 + n;
        c[0] = fa, c[1] = fb, c[2] = 0, c[3] = 0;
        tex |= 1u << n;
        if (fog == 1)
            emit(OP_MAD, G_FOG, M_A, 1, 0, in, 0, IN(SWZ_XXXX), K(SWZ_XXXX), K(SWZ_YYYY), c);
        else if (fog == 2) {
            emit(OP_MUL, G_FOG, M_A, 0, 0, in, 0, IN(SWZ_XXXX), K(SWZ_XXXX), NONE(), c);
            emit(OP_EX2, G_FOG, M_A, 1, 0, -1, 0, T(G_FOG, SWZ_WWWW), NONE(), NONE(), NULL);
        } else if (fog == 3) {
            emit(OP_MUL, G_FOG, M_A, 0, 0, in, 0, IN(SWZ_XXXX), IN(SWZ_XXXX), NONE(), NULL);
            emit(OP_MUL, G_FOG, M_A, 0, 0, -1, 0, T(G_FOG, SWZ_WWWW), K(SWZ_XXXX), NONE(), c);
            emit(OP_EX2, G_FOG, M_A, 1, 0, -1, 0, T(G_FOG, SWZ_WWWW), NONE(), NONE(), NULL);
        } else
            emit(OP_MOV, G_FOG, M_A, 1, 0, in, 0, IN(SWZ_XXXX), NONE(), NONE(), NULL);
        {
            float fc[4];
            fc[0] = fogc[0], fc[1] = fogc[1], fc[2] = fogc[2], fc[3] = 0;
            lrp(G_C, M_RGB, 1, T(G_FOG, SWZ_WWWW), T(G_C, SWZ_XYZW), K(SWZ_XYZW), fc, G_FOG);    /* (fog's xyz free) */
        }
    }
    emit(OP_MOV, -1, M_ALL, 0, 0, -1, 0, T(G_C, SWZ_XYZW), NONE(), NONE(), NULL);   /* H0 = the colour */
    {
        /* the end bit on the last instruction (its words before any constant), then Mesa's closing one */
        int last = nfw - 4;
        fpw[last] |= 1u;
        fpw[nfw] = 1, fpw[nfw + 1] = 0, fpw[nfw + 2] = 0, fpw[nfw + 3] = 0;
        nfw += 4;
    }
    *tex_units = tex;
    *regs = maxreg + 1;
    return nfw;
}

/* ---- FX5: Glide's combines ---------------------------------------------------------------------------------------
 * Registers packed low (above): the texel in R1 when textured; then, each only when a half reads it, the rasteriser's
 * colour and the constant colour (its set); then the result and, per half, 1 - f when the factor is complemented and
 * other - local for the forms that subtract (each half writes its own components). Zero and one from an inline
 * constant (0, 1, 0, 0): no register for them. Fog's factor in the complement's register, done with by then. */
static int g_iter, g_const, g_tr, g_tf, g_td;

static fs gsrc(const tnt2_gsrc *s, int half)
{
    const unsigned swz = half || s->alpha ? SWZ_WWWW : SWZ_XYZW;
    switch (s->src) {
    case TNT2_GS_ZERO: return K(SWZ_XXXX);
    case TNT2_GS_ONE: return K(SWZ_YYYY);
    case TNT2_GS_CONST: return T(g_const, swz);
    case TNT2_GS_TEX: return T(1, swz);
    default: return T(g_iter, swz);                     /* (ITER) */
    }
}

static void gmad(int half, fs a, fs b, fs c, int d, int sat)
{
    static const float zero_one[4] = { 0, 1, 0, 0 };
    emit(OP_MAD, d, half ? M_A : M_RGB, sat, 0, -1, 0, a, b, c,
         a.type == 2 || b.type == 2 || c.type == 2 ? zero_one : NULL);
}

static void glide_half(int half, const tnt2_ghalf *g)
{
    const fs zero = K(SWZ_XXXX), one = K(SWZ_YYYY);
    const unsigned sw = half ? SWZ_WWWW : SWZ_XYZW;
    fs L = gsrc(&g->local, half), O = gsrc(&g->other, half), AL, F = gsrc(&g->factor, half);
    {
        tnt2_gsrc la = g->alocal;
        la.alpha = 1;
        AL = gsrc(&la, half);
    }
    if (g->factor_inv) {
        if (g->factor.src == TNT2_GS_ZERO)
            F = one;
        else if (g->factor.src == TNT2_GS_ONE)
            F = zero;
        else {
            gmad(half, NEG(F), one, one, g_tf, 0);      /* 1 - f */
            F = T(g_tf, sw);
        }
    }
    switch (g->func) {
    case TNT2_GF_ZERO: gmad(half, zero, zero, zero, g_tr, 1); break;
    case TNT2_GF_LOCAL: gmad(half, L, one, zero, g_tr, 1); break;
    case TNT2_GF_LOCAL_ALPHA: gmad(half, AL, one, zero, g_tr, 1); break;
    case TNT2_GF_SCALE_OTHER: gmad(half, F, O, zero, g_tr, 1); break;
    case TNT2_GF_SCALE_OTHER_ADD_LOCAL: gmad(half, F, O, L, g_tr, 1); break;
    case TNT2_GF_SCALE_OTHER_ADD_LOCAL_ALPHA: gmad(half, F, O, AL, g_tr, 1); break;
    case TNT2_GF_SCALE_OTHER_MINUS_LOCAL:
    case TNT2_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL:
    case TNT2_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA:
        gmad(half, O, one, NEG(L), g_td, 0);            /* other - local */
        gmad(half, F, T(g_td, sw), g->func == TNT2_GF_SCALE_OTHER_MINUS_LOCAL ? zero
             : g->func == TNT2_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL ? L : AL, g_tr, 1);
        break;
    case TNT2_GF_SCALE_MINUS_LOCAL_ADD_LOCAL: gmad(half, F, NEG(L), L, g_tr, 1); break;
    case TNT2_GF_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA: gmad(half, F, NEG(L), AL, g_tr, 1); break;
    default: gmad(half, F, O, zero, g_tr, 1); break;
    }
    if (g->invert)
        gmad(half, NEG(T(g_tr, sw)), one, one, g_tr, 1);   /* 1 - it */
}

static int ghalf_reads(const tnt2_ghalf *g, int src)
{
    return g->local.src == src || g->other.src == src || g->alocal.src == src || g->factor.src == src;
}

int tnt2_rankine_fprog_glide_build(uint32_t *out, unsigned *tex_units, int *regs, int textured, const tnt2_ghalf *c,
                                   const tnt2_ghalf *a, int alpha_times_texel, int fog, const float *fogc)
{
    const int kset = textured ? 1 : 0;
    int next = textured ? 2 : 1;
    fpw = out, nfw = 0, maxreg = 1;
    g_iter = ghalf_reads(c, TNT2_GS_ITER) || ghalf_reads(a, TNT2_GS_ITER) ? next++ : 0;
    g_const = ghalf_reads(c, TNT2_GS_CONST) || ghalf_reads(a, TNT2_GS_CONST) ? next++ : 0;
    g_tr = next++;
    g_tf = fog || (c->factor_inv && c->factor.src != TNT2_GS_ZERO && c->factor.src != TNT2_GS_ONE) ||
           (a->factor_inv && a->factor.src != TNT2_GS_ZERO && a->factor.src != TNT2_GS_ONE) ? next++ : g_tr;
    g_td = (c->func >= TNT2_GF_SCALE_OTHER_MINUS_LOCAL && c->func <= TNT2_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA) ||
           (a->func >= TNT2_GF_SCALE_OTHER_MINUS_LOCAL && a->func <= TNT2_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA)
           ? next++ : g_tr;
    if (g_iter)
        mov(g_iter, M_ALL, 0, IN(SWZ_XYZW), 1, NULL);   /* f[COL0] */
    if (g_const)
        mov(g_const, M_ALL, 0, IN(SWZ_XYZW), 4 + kset, NULL);   /* the constant colour's set */
    if (textured)
        emit(OP_TEX, 1, M_ALL, 0, 0, 4, 0, IN(SWZ_XYZW), NONE(), NONE(), NULL);
    glide_half(0, c);
    glide_half(1, a);
    if (alpha_times_texel && textured)
        emit(OP_MUL, g_tr, M_A, 1, 0, -1, 0, T(g_tr, SWZ_WWWW), T(1, SWZ_WWWW), NONE(), NULL);
    if (fog) {
        float fc[4];
        emit(OP_MOV, g_tf, M_A, 1, 0, 4 + kset + 1, 0, IN(SWZ_XXXX), NONE(), NONE(), NULL);
        fc[0] = fogc[0], fc[1] = fogc[1], fc[2] = fogc[2], fc[3] = 0;
        lrp(g_tr, M_RGB, 1, T(g_tf, SWZ_WWWW), T(g_tr, SWZ_XYZW), K(SWZ_XYZW), fc, g_tf);   /* (g_tf's xyz free) */
    }
    emit(OP_MOV, -1, M_ALL, 0, 0, -1, 0, T(g_tr, SWZ_XYZW), NONE(), NONE(), NULL);   /* H0 */
    fpw[nfw - 4] |= 1u;
    fpw[nfw] = 1, fpw[nfw + 1] = 0, fpw[nfw + 2] = 0, fpw[nfw + 3] = 0;
    nfw += 4;
    *tex_units = (1u << (kset + 1 + (fog ? 1 : 0))) - 1u;
    *regs = maxreg + 1;
    return nfw;
}
