/* rkfprog.c - GL's texture environments as an NV30 fragment program (FX4; RetroGPU's docs/nv30.md): the words only, no
 * chip (rankine.c writes them to video memory and makes them the active program; tests/host's test_rkfprog runs them
 * through an interpreter against GL's formulas). */
#include "tnt2/tnt2.h"
#include <string.h>

static uint32_t f2u(float f) { union { float f; uint32_t u; } c; c.f = f; return c.u; }

/* The NV30's encoding (Mesa's nvfx_shader.h, nvfx_fragprog.c): four words an instruction; word 0 the end bit, the
 * destination register (bits 1-6; the half output H0 is register 0 with bit 7), the write mask (9-12), the one input
 * read (13-16: COL0 1, TEX n 4 + n), the texture unit (17-20), the opcode (24-29), saturate (31); words 1-3 the
 * sources (type 0 temp, 1 input, 2 constant; the temp's index at 2; the swizzle at 9, two bits a component; negate
 * 17), word 1 also the condition (always: 0x1C9C0000), word 2 the destination's scale (28-30: 1 x2, 2 x4). At most one
 * input and one constant an instruction; a constant's four words right after its instruction.
 * Temps: R1 and R2 the units' texels, R3 the colour as it goes (fp32: no rounding between the stages), R4 the primary
 * colour (GL_COMBINE_ARB's PRIMARY_COLOR), R5-R7 an argument's 1 - x or a difference, R8 fog's factor, R9 ones, R10
 * halves; H0 written at the end. */
enum { OP_MOV = 0x01, OP_MUL = 0x02, OP_ADD = 0x03, OP_MAD = 0x04, OP_DP3 = 0x05, OP_TEX = 0x17, OP_EX2 = 0x1C,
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
static int nfw;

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

/* GL_COMBINE_ARB's half (0 colour, 1 alpha) of stage u into R3 */
static void combine_half(int alpha, const tnt2_stage *s, const float *env)
{
    fs arg[3];
    const unsigned mask = alpha ? M_A : M_RGB;
    const int fn = s->fn[alpha], sc = s->scale[alpha] >= 4 ? 2 : s->scale[alpha] >= 2 ? 1 : 0;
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
        if (a->src == TNT2_CSRC_PREVIOUS) x = T(3, swz);
        else if (a->src == TNT2_CSRC_PRIMARY) x = T(4, swz);
        else if (a->src == TNT2_CSRC_CONSTANT) x = K(swz);
        else x = T(1 + a->src, swz);
        if (minus) {                                    /* R5 + i = 1 - x */
            emit(OP_ADD, 5 + i, M_ALL, 0, 0, -1, 0, T(9, SWZ_XYZW), NEG(x), NONE(), x.type == 2 ? env : NULL);
            x = T(5 + i, SWZ_XYZW);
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
        emit(OP_MOV, 3, mask, 1, sc, -1, 0, arg[0], NONE(), NONE(), k);
        break;
    case TNT2_CMB_ADD:
        emit(OP_ADD, 3, mask, 1, sc, -1, 0, arg[0], arg[1], NONE(), k);
        break;
    case TNT2_CMB_SUBTRACT:
        emit(OP_ADD, 3, mask, 1, sc, -1, 0, arg[0], NEG(arg[1]), NONE(), k);
        break;
    case TNT2_CMB_ADD_SIGNED:                           /* a0 + a1 - 0.5 */
        emit(OP_ADD, 8, mask, 0, 0, -1, 0, arg[0], arg[1], NONE(), k);
        emit(OP_ADD, 3, mask, 1, sc, -1, 0, T(8, SWZ_XYZW), NEG(T(10, SWZ_XYZW)), NONE(), NULL);
        break;
    case TNT2_CMB_INTERPOLATE:                          /* a0 a2 + a1 (1 - a2): LRP a2, a0, a1 */
        emit(OP_LRP, 3, mask, 1, sc, -1, 0, arg[2], arg[0], arg[1], k);
        break;
    case TNT2_CMB_DOT3_RGB:
    case TNT2_CMB_DOT3_RGBA:                            /* 4 ((a0 - 0.5) . (a1 - 0.5)) */
        emit(OP_ADD, 6, M_ALL, 0, 0, -1, 0, arg[0], NEG(T(10, SWZ_XYZW)), NONE(), arg[0].type == 2 ? env : NULL);
        emit(OP_ADD, 7, M_ALL, 0, 0, -1, 0, arg[1], NEG(T(10, SWZ_XYZW)), NONE(), arg[1].type == 2 ? env : NULL);
        /* (DOT3's own 4 times the stage's scale: x4 and x8 in the DP3; x16 by a second x4) */
        if (sc < 2)
            emit(OP_DP3, 3, fn == TNT2_CMB_DOT3_RGBA ? M_ALL : M_RGB, 1, sc + 2, -1, 0, T(6, SWZ_XYZW),
                 T(7, SWZ_XYZW), NONE(), NULL);
        else {
            emit(OP_DP3, 8, M_ALL, 0, 2, -1, 0, T(6, SWZ_XYZW), T(7, SWZ_XYZW), NONE(), NULL);
            emit(OP_MOV, 3, fn == TNT2_CMB_DOT3_RGBA ? M_ALL : M_RGB, 1, 2, -1, 0, T(8, SWZ_XYZW), NONE(), NONE(),
                 NULL);
        }
        break;
    default:                                            /* MODULATE */
        emit(OP_MUL, 3, mask, 1, sc, -1, 0, arg[0], arg[1], NONE(), k);
        break;
    }
}

int tnt2_rankine_fprog_build(uint32_t *out, unsigned *tex_units, int n, const tnt2_stage *st, const float env[2][4],
                             int fog, float fa, float fb, const float *fogc)
{
    static const float ones[4] = { 1, 1, 1, 1 }, halves[4] = { 0.5f, 0.5f, 0.5f, 0.5f };
    int u, combines = 0;
    unsigned tex = 0;
    fpw = out, nfw = 0;
    mov(3, M_ALL, 0, IN(SWZ_XYZW), 1, NULL);            /* R3 = f[COL0] */
    for (u = 0; u < n; u++)
        combines |= st[u].env == TNT2_ENV_COMBINE;
    if (combines) {                                     /* (GL_COMBINE_ARB's PRIMARY_COLOR; its constants) */
        mov(4, M_ALL, 0, T(3, SWZ_XYZW), -1, NULL);
        mov(9, M_ALL, 0, K(SWZ_XYZW), -1, ones);
        mov(10, M_ALL, 0, K(SWZ_XYZW), -1, halves);
    }
    for (u = 0; u < n; u++) {                           /* TEX R1 + u, f[TEX u], unit u */
        emit(OP_TEX, 1 + u, M_ALL, 0, 0, 4 + u, u, IN(SWZ_XYZW), NONE(), NONE(), NULL);
        tex |= 1u << u;
    }
    for (u = 0; u < n; u++) {
        const fs t = T(1 + u, SWZ_XYZW), cur = T(3, SWZ_XYZW);
        int r, a;
        if (st[u].env == TNT2_ENV_COMBINE) {
            combine_half(0, &st[u], env[u]);
            combine_half(1, &st[u], env[u]);
            continue;
        }
        stage_ops(st[u].env, st[u].family, &r, &a);
        switch (r) {
        case R_TEX: emit(OP_MOV, 3, M_RGB, 1, 0, -1, 0, t, NONE(), NONE(), NULL); break;
        case R_MOD: emit(OP_MUL, 3, M_RGB, 1, 0, -1, 0, cur, t, NONE(), NULL); break;
        case R_ADD: emit(OP_ADD, 3, M_RGB, 1, 0, -1, 0, cur, t, NONE(), NULL); break;
        case R_DECAL: emit(OP_LRP, 3, M_RGB, 1, 0, -1, 0, T(1 + u, SWZ_WWWW), t, cur, NULL); break;
        case R_BLEND: emit(OP_LRP, 3, M_RGB, 1, 0, -1, 0, t, K(SWZ_XYZW), cur, env[u]); break;
        default: break;
        }
        switch (a) {
        case A_TEX: emit(OP_MOV, 3, M_A, 1, 0, -1, 0, t, NONE(), NONE(), NULL); break;
        case A_MOD: emit(OP_MUL, 3, M_A, 1, 0, -1, 0, cur, t, NONE(), NULL); break;
        case A_ADD: emit(OP_ADD, 3, M_A, 1, 0, -1, 0, cur, t, NONE(), NULL); break;
        case A_BLEND: emit(OP_LRP, 3, M_A, 1, 0, -1, 0, t, K(SWZ_XYZW), cur, env[u]); break;
        default: break;
        }
    }
    if (fog) {
        /* the factor into R8.w from the fog set's first component d (f[TEX n]), then R3.rgb = f R3 + (1 - f) fogc */
        float c[4];
        const int in = 4 + n;
        c[0] = fa, c[1] = fb, c[2] = 0, c[3] = 0;
        tex |= 1u << n;
        if (fog == 1)
            emit(OP_MAD, 8, M_A, 1, 0, in, 0, IN(SWZ_XXXX), K(SWZ_XXXX), K(SWZ_YYYY), c);
        else if (fog == 2) {
            emit(OP_MUL, 8, M_A, 0, 0, in, 0, IN(SWZ_XXXX), K(SWZ_XXXX), NONE(), c);
            emit(OP_EX2, 8, M_A, 1, 0, -1, 0, T(8, SWZ_WWWW), NONE(), NONE(), NULL);
        } else if (fog == 3) {
            emit(OP_MUL, 8, M_A, 0, 0, in, 0, IN(SWZ_XXXX), IN(SWZ_XXXX), NONE(), NULL);
            emit(OP_MUL, 8, M_A, 0, 0, -1, 0, T(8, SWZ_WWWW), K(SWZ_XXXX), NONE(), c);
            emit(OP_EX2, 8, M_A, 1, 0, -1, 0, T(8, SWZ_WWWW), NONE(), NONE(), NULL);
        } else
            emit(OP_MOV, 8, M_A, 1, 0, in, 0, IN(SWZ_XXXX), NONE(), NONE(), NULL);
        {
            float fc[4];
            fc[0] = fogc[0], fc[1] = fogc[1], fc[2] = fogc[2], fc[3] = 0;
            emit(OP_LRP, 3, M_RGB, 1, 0, -1, 0, T(8, SWZ_WWWW), T(3, SWZ_XYZW), K(SWZ_XYZW), fc);
        }
    }
    emit(OP_MOV, -1, M_ALL, 0, 0, -1, 0, T(3, SWZ_XYZW), NONE(), NONE(), NULL);   /* H0 = R3 */
    {
        /* the end bit on the last instruction (its words before any constant), then Mesa's closing one */
        int last = nfw - 4;
        fpw[last] |= 1u;
        fpw[nfw] = 1, fpw[nfw + 1] = 0, fpw[nfw + 2] = 0, fpw[nfw + 3] = 0;
        nfw += 4;
    }
    *tex_units = tex;
    return nfw;
}
