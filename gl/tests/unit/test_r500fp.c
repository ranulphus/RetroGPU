/* test_r500fp.c - the R500 fragment unit's programs (R5-4): hal/src/radeon/r500fp.c's encoder against words worked out
 * by hand from Mesa 20.3.5's r300_reg.h (~/bench-archive/radeon-src/notes/r500.md's programs A-C, X.org's
 * single-texture TEX); then r300tri.c itself, built here with its register writes captured, making every program
 * DOS-GL's and Glide's back ends ask for on an R500 (GL 1.1's environments on every base format, one unit and two;
 * GL_COMBINE_ARB's functions, operands and scales; DOT3; fog's three modes; Glide's combines), each run through an
 * interpreter of the R500's encoding (Mesa's r300_reg.h fields; the read ports as Mesa's pair compiler has them: an RGB
 * argument's .a through the alpha address of its number, an alpha argument's .r/.g/.b through the RGB one) against GL's
 * and the Voodoo's formulas. And never an R300 fragment register written on an R500 (they are others there: R5-3's
 * hang). */
#include "unit.h"
#include "radeon/radeon.h"
#include "radeon/r500fp.h"
#include "radeon/regs_r500.h"
#include "radeon/r300fp.h"
#include <math.h>
#include <string.h>

/* ---- r300tri.c's surroundings: the chip, its register writes captured ---------------------------------------- */

radeon_chip radeon;
int radeon_cp_running(void) { return 0; }
uint32_t *radeon_cp_reserve(int n) { (void)n; return NULL; }
void radeon_cp_advance(int n) { (void)n; }
int radeon_r300_pipes(void) { return 1; }
int radeon_rv530_zpipes(void) { return 1; }      /* (D10b: r300tri.c's RV530 queries) */
uint32_t radeon_rd(uint32_t reg) { (void)reg; return 0; }
uint32_t radeon_r300_tile_config(void) { return 0; }

typedef struct { float v[4]; } vec;

static uint32_t imem[512 * 6];
static vec kmem[256];
static unsigned vidx, vsub, vconst, code_start, code_end, pixsize, forbidden, tx_enable;

static float u2f(uint32_t u) { union { float f; uint32_t u; } c; c.u = u; return c.f; }

void radeon_out(uint32_t reg, uint32_t v)
{
    if (reg == R500_GA_US_VECTOR_INDEX) {
        vidx = v & 0x1FFu, vsub = 0, vconst = (v >> 16) & 1u;
    } else if (reg == R500_GA_US_VECTOR_DATA) {
        if (vconst) {
            if (vidx < 256)
                kmem[vidx].v[vsub] = u2f(v);
            if (++vsub == 4)
                vsub = 0, vidx++;
        } else {
            if (vidx < 512)
                imem[vidx * 6 + vsub] = v;
            if (++vsub == 6)
                vsub = 0, vidx++;
        }
    } else if (reg == R500_US_CODE_ADDR)
        code_start = v & 0x1FFu, code_end = (v >> 16) & 0x1FFu;
    else if (reg == R500_US_PIXSIZE)
        pixsize = v;
    else if (reg == 0x4104)                             /* (R300_TX_ENABLE) */
        tx_enable = v;
    /* The R300's fragment registers, never to be written on an R500: US_CODE_OFFSET and CODE_ADDR_0-3, the TEX
     * instructions (0x4620-0x463C but the R500's FC_CTRL 0 and its code registers), the R400's bank, the ALU
     * instructions, the constants (the R500's integer constants there) */
    if ((reg >= 0x4608 && reg <= 0x461C) || reg == 0x4620 || reg == 0x4628 || reg == 0x462C || reg == 0x463C ||
        (reg == R500_US_FC_CTRL && v) || reg == 0x46B8 || reg == 0x46BC || (reg >= 0x46C0 && reg <= 0x49FC) ||
        (reg >= 0x4C00 && reg <= 0x4DFC))
        forbidden++;
}

/* (cp.c's radeon_out_unit: the upload ports' units whole in the ring; here every register is the model's at once) */
void radeon_out_unit(uint32_t reg, uint32_t v)
{
    radeon_out(reg, v);
}

/* ---- The interpreter ------------------------------------------------------------------------------------------ */

static vec T[128], H0;                  /* the temps; the output */
static int defined[128];                /* a temp the rasteriser or an instruction wrote */
static vec texel[8];                    /* what unit u samples (flat textures) */
static int tex_src[8], tex_proj[8];                  /* the temp each unit's load read its coordinates from */
static int bad, max_temp, outs;

static float clampf(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static vec V(float r, float g, float b, float a) { vec v; v.v[0] = r, v.v[1] = g, v.v[2] = b, v.v[3] = a; return v; }

/* A source address's value: a constant, or a temp (one nothing wrote reads as -9, to show if it's used) */
static vec fetch(uint32_t a)
{
    const unsigned i = a & 0xFFu;
    if (a & R500_ADDR_CONST)
        return kmem[i];
    if (i >= 128) {
        bad++;
        return V(0, 0, 0, 0);
    }
    if ((int)i > max_temp)
        max_temp = (int)i;
    return defined[i] ? T[i] : V(-9, -9, -9, -9);
}

static float presub(int op, float s0, float s1)
{
    return op == 0 ? 1 - 2 * s0 : op == 1 ? s1 - s0 : op == 2 ? s1 + s0 : 1 - s0;
}

/* An argument's component: slot sel (3 the presubtract) and swizzle code c, from the instruction's sources */
static float arg(const vec *rs, const vec *as, const vec *sp, int sel, int c, int mod)
{
    float x;
    if (c == R500_SW_0) x = 0;
    else if (c == R500_SW_HALF) x = 0.5f;
    else if (c == R500_SW_1) x = 1;
    else if (c > R500_SW_1) { bad++; x = 0; }
    else if (sel == 3) x = sp->v[c];
    else x = c == R500_SW_A ? as[sel].v[3] : rs[sel].v[c];
    if (mod == 1) x = -x;
    else if (mod == 2) x = fabsf(x);
    else if (mod == 3) x = -fabsf(x);
    return x;
}

static float omod(float x, int m)
{
    static const float k[8] = { 1, 2, 4, 8, 0.5f, 0.25f, 0.125f, 1 };
    return x * k[m & 7];
}

static void wrote(int k)
{
    defined[k] = 1;
    if (k > max_temp)
        max_temp = k;
}

/* The program from code_start to code_end: 1 if it ran to its LAST */
static int run(void)
{
    unsigned pc;
    int saw_alu = 0, after_tex = 0;
    for (pc = code_start; pc <= code_end && pc < 512; pc++) {
        const uint32_t *w = imem + pc * 6;
        const int type = (int)(w[0] & 3u);
        if (type == 3) {                                /* TEX */
            const int unit = (int)(w[1] >> 16 & 15u), op = (int)(w[1] >> 22 & 7u);
            const int src = (int)(w[2] & 127u), dst = (int)(w[2] >> 16 & 127u);
            int c;
            if (saw_alu || (op != 1 && op != 3) || (w[2] >> 8 & 0xFFu) != 0xE4u || (w[2] >> 24) != 0xE4u ||
                unit >= 8 || !defined[src])
                bad++;
            tex_src[unit] = src;
            tex_proj[unit] = op == 3;                   /* (D10: PROJ, the coordinates over q) */
            for (c = 0; c < 4; c++)
                if ((c < 3 ? w[0] >> (11 + c) : w[0] >> 14) & 1u)
                    T[dst].v[c] = texel[unit].v[c];
            wrote(dst);
            after_tex = 1;
            /* (the block's last load acquires the semaphore, and waits for it) */
            if (pc + 1 <= code_end && (imem[(pc + 1) * 6] & 3u) != 3u &&
                (!(w[1] & R500_TEX_SEM_ACQUIRE) || !(w[0] & R500_INST_TEX_SEM_WAIT)))
                bad++;
        } else if (type == 0 || type == 1) {
            vec rs[3], as[3], sp, r;
            const uint32_t ri = w[3], ai = w[4], rgba = w[5];
            const int rop = (int)(rgba & 15u), aop = (int)(ai & 15u);
            float a[3][3], al[3], dot;
            int i, c, k;
            if (after_tex && !saw_alu && !(w[0] & R500_INST_TEX_SEM_WAIT))
                bad++;                                  /* (the first ALU after the loads waits for them) */
            saw_alu = 1;
            for (i = 0; i < 3; i++)
                rs[i] = fetch(w[1] >> (10 * i) & 0x3FFu), as[i] = fetch(w[2] >> (10 * i) & 0x3FFu);
            for (c = 0; c < 3; c++)
                sp.v[c] = presub((int)(w[1] >> 30), rs[0].v[c], rs[1].v[c]);
            sp.v[3] = presub((int)(w[2] >> 30), as[0].v[3], as[1].v[3]);
            /* RGB: A (inst3 0-12), B (inst3 13-25), C (inst5 12-24); alpha: A, B (inst4), C (inst5 25-31) */
            for (c = 0; c < 3; c++) {
                a[0][c] = arg(rs, as, &sp, (int)(ri & 3u), (int)(ri >> (2 + 3 * c) & 7u), (int)(ri >> 11 & 3u));
                a[1][c] = arg(rs, as, &sp, (int)(ri >> 13 & 3u), (int)(ri >> (15 + 3 * c) & 7u), (int)(ri >> 24 & 3u));
                a[2][c] = arg(rs, as, &sp, (int)(rgba >> 12 & 3u), (int)(rgba >> (14 + 3 * c) & 7u),
                              (int)(rgba >> 23 & 3u));
            }
            al[0] = arg(rs, as, &sp, (int)(ai >> 12 & 3u), (int)(ai >> 14 & 7u), (int)(ai >> 17 & 3u));
            al[1] = arg(rs, as, &sp, (int)(ai >> 19 & 3u), (int)(ai >> 21 & 7u), (int)(ai >> 24 & 3u));
            al[2] = arg(rs, as, &sp, (int)(rgba >> 25 & 3u), (int)(rgba >> 27 & 7u), (int)(rgba >> 30 & 3u));
            dot = a[0][0] * a[1][0] + a[0][1] * a[1][1] + a[0][2] * a[1][2];
            if (rop == R500_ALU_RGBA_OP_DP4)
                dot += al[0] * al[1];
            for (c = 0; c < 3; c++)
                r.v[c] = rop == R500_ALU_RGBA_OP_MAD ? a[0][c] * a[1][c] + a[2][c]
                       : rop == R500_ALU_RGBA_OP_DP3 || rop == R500_ALU_RGBA_OP_DP4 ? dot
                       : rop == R500_ALU_RGBA_OP_CMP ? (a[2][c] >= 0 ? a[0][c] : a[1][c]) : (bad++, 0.0f);
            r.v[3] = aop == R500_ALPHA_OP_MAD ? al[0] * al[1] + al[2]
                   : aop == R500_ALPHA_OP_DP ? (rop == R500_ALU_RGBA_OP_DP3 || rop == R500_ALU_RGBA_OP_DP4 ? dot
                                                                                                  : (bad++, 0.0f))
                   : aop == R500_ALPHA_OP_EX2 ? powf(2.0f, al[0])
                   : aop == R500_ALPHA_OP_CMP ? (al[2] >= 0 ? al[0] : al[1])  /* (D10: C >= 0 ? A : B) */
                   : aop == R500_ALPHA_OP_RCP ? 1.0f / al[0] : (bad++, 0.0f);
            for (c = 0; c < 3; c++) {
                r.v[c] = omod(r.v[c], (int)(ri >> 26 & 7u));
                if (w[0] & R500_INST_RGB_CLAMP)
                    r.v[c] = clampf(r.v[c]);
            }
            r.v[3] = omod(r.v[3], (int)(ai >> 26 & 7u));
            if (w[0] & R500_INST_ALPHA_CLAMP)
                r.v[3] = clampf(r.v[3]);
            /* the writes: the temps (each half its own destination), the output */
            k = (int)(rgba >> 4 & 127u);
            for (c = 0; c < 3; c++)
                if (w[0] >> (11 + c) & 1u)
                    T[k].v[c] = r.v[c], wrote(k);
            k = (int)(ai >> 4 & 127u);
            if (w[0] & R500_INST_ALPHA_WMASK)
                T[k].v[3] = r.v[3], wrote(k);
            for (c = 0; c < 3; c++)
                if (w[0] >> (15 + c) & 1u)
                    H0.v[c] = r.v[c], outs |= 1 << c;
            if (w[0] & R500_INST_ALPHA_OMASK)
                H0.v[3] = r.v[3], outs |= 8;
            if ((type == 1) != ((w[0] >> 15 & 15u) != 0))
                bad++;                                  /* (OUT exactly when it writes the output) */
        } else
            bad++;
        if (w[0] & R500_INST_LAST)
            return pc == code_end && (w[0] & R500_INST_TEX_SEM_WAIT) ? 1 : (bad++, 0);
    }
    bad++;
    return 0;
}

/* ---- GL's formulas (as test_rkfprog's) ------------------------------------------------------------------------ */

static vec chip_texel(int fam, vec t)
{
    switch (fam) {
    case R300_FAM_RGB: return V(t.v[0], t.v[1], t.v[2], 1);
    case R300_FAM_ALPHA: return V(0, 0, 0, t.v[3]);
    case R300_FAM_LUM: return V(t.v[0], t.v[0], t.v[0], 1);
    case R300_FAM_LA: return V(t.v[0], t.v[0], t.v[0], t.v[3]);
    case R300_FAM_INT: return V(t.v[0], t.v[0], t.v[0], t.v[0]);
    default: return t;
    }
}

/* GL 1.3's table 3.22 */
static vec gl_env(int env, int fam, vec f, vec t, vec cc)
{
    vec r = f;
    int i;
    const float L = t.v[0], A = t.v[3];
    float C[3];
    for (i = 0; i < 3; i++)
        C[i] = fam == R300_FAM_LUM || fam == R300_FAM_LA || fam == R300_FAM_INT ? L : t.v[i];
    switch (env) {
    case R300_ENV_REPLACE:
        if (fam != R300_FAM_ALPHA) for (i = 0; i < 3; i++) r.v[i] = C[i];
        if (fam == R300_FAM_ALPHA || fam == R300_FAM_LA || fam == R300_FAM_RGBA) r.v[3] = A;
        if (fam == R300_FAM_INT) r.v[3] = L;
        break;
    case R300_ENV_MODULATE:
        if (fam != R300_FAM_ALPHA) for (i = 0; i < 3; i++) r.v[i] = f.v[i] * C[i];
        if (fam == R300_FAM_ALPHA || fam == R300_FAM_LA || fam == R300_FAM_RGBA) r.v[3] = f.v[3] * A;
        if (fam == R300_FAM_INT) r.v[3] = f.v[3] * L;
        break;
    case R300_ENV_DECAL:
        if (fam == R300_FAM_RGB) for (i = 0; i < 3; i++) r.v[i] = C[i];
        if (fam == R300_FAM_RGBA) for (i = 0; i < 3; i++) r.v[i] = f.v[i] * (1 - A) + C[i] * A;
        break;
    case R300_ENV_BLEND:
        if (fam != R300_FAM_ALPHA) for (i = 0; i < 3; i++) r.v[i] = f.v[i] * (1 - C[i]) + cc.v[i] * C[i];
        if (fam == R300_FAM_ALPHA || fam == R300_FAM_LA || fam == R300_FAM_RGBA) r.v[3] = f.v[3] * A;
        if (fam == R300_FAM_INT) r.v[3] = f.v[3] * (1 - L) + cc.v[3] * L;
        break;
    case R300_ENV_ADD:
        if (fam != R300_FAM_ALPHA) for (i = 0; i < 3; i++) r.v[i] = clampf(f.v[i] + C[i]);
        if (fam == R300_FAM_ALPHA || fam == R300_FAM_LA || fam == R300_FAM_RGBA) r.v[3] = f.v[3] * A;
        if (fam == R300_FAM_INT) r.v[3] = clampf(f.v[3] + L);
        break;
    }
    return r;
}

static float comb_arg(const r300_arg *a, int h, int c, vec prev, vec prim, vec cc, const vec *texels)
{
    const vec x = a->src == R300_CSRC_PREVIOUS ? prev : a->src == R300_CSRC_PRIMARY ? prim
                : a->src == R300_CSRC_CONSTANT ? cc : texels[a->src];
    const int alpha = h || a->op == R300_COP_ALPHA || a->op == R300_COP_ONE_MINUS_ALPHA;
    const float v = alpha ? x.v[3] : x.v[c];
    return a->op == R300_COP_ONE_MINUS_COLOR || a->op == R300_COP_ONE_MINUS_ALPHA ? 1 - v : v;
}

static vec gl_combine(const r300_stage *s, vec prev, vec prim, vec cc, const vec *texels)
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
            if (h && s->fn[0] == R300_CMB_DOT3_RGBA)
                break;
            switch (fn) {
            case R300_CMB_REPLACE: v = a0; break;
            case R300_CMB_ADD: v = a0 + a1; break;
            case R300_CMB_ADD_SIGNED: v = a0 + a1 - 0.5f; break;
            case R300_CMB_INTERPOLATE: v = a0 * a2 + a1 * (1 - a2); break;
            case R300_CMB_SUBTRACT: v = a0 - a1; break;
            case R300_CMB_DOT3_RGB: case R300_CMB_DOT3_RGBA: {
                int i;
                v = 0;
                for (i = 0; i < 3; i++)
                    v += (comb_arg(&s->arg[0][0], 0, i, prev, prim, cc, texels) - 0.5f) *
                         (comb_arg(&s->arg[0][1], 0, i, prev, prim, cc, texels) - 0.5f);
                v *= 4;
                if (fn == R300_CMB_DOT3_RGBA)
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
static const vec prim0 = { { 0.8f, 0.6f, 0.3f, 0.7f } };
static const vec tex0 = { { 0.25f, 0.5f, 0.9f, 0.4f } }, tex1 = { { 0.6f, 0.1f, 0.35f, 0.55f } };
static const float envc[2][4] = { { 0.2f, 0.7f, 0.45f, 0.65f }, { 0.9f, 0.3f, 0.15f, 0.25f } };

static int close4(vec a, vec b, float eps)
{
    int i;
    for (i = 0; i < 4; i++)
        if (fabsf(a.v[i] - b.v[i]) > eps)
            return 0;
    return 1;
}

/* The rasteriser's temps for n units and fog: the colour in 0, unit u's coordinates in u + 1, the fog set in n + 1 */
static void rs_temps(int n, int fog, vec colour, float d)
{
    int u;
    memset(T, 0, sizeof T), memset(defined, 0, sizeof defined), memset(tex_src, -1, sizeof tex_src);
    T[0] = colour, defined[0] = 1;
    for (u = 0; u < n; u++)
        T[u + 1] = V(0.5f, 0.5f, 0, 1), defined[u + 1] = 1;
    if (fog)
        T[n + 1] = V(d, 0, 0, 1), defined[n + 1] = 1;
    H0 = V(-1, -1, -1, -1), outs = 0, bad = 0, max_temp = 0;
}

static void check(const char *what, int n, vec want)
{
    int ran, u;
    ran = run();
    cases++;
    CHECK(ran == 1);
    CHECK(outs == 15);
    CHECK(max_temp <= (int)pixsize);
    CHECK(forbidden == 0);
    CHECK(tx_enable == (1u << n) - 1u);
    for (u = 0; u < n; u++)
        CHECK(tex_src[u] == u + 1);                     /* (each unit samples its own set) */
    if (!close4(H0, want, 2e-4f) || bad || ran != 1) {
        unit_failures++;
        fprintf(stderr, "%s: got %.4f %.4f %.4f %.4f, want %.4f %.4f %.4f %.4f (bad %d, %u instructions)\n", what,
                H0.v[0], H0.v[1], H0.v[2], H0.v[3], want.v[0], want.v[1], want.v[2], want.v[3], bad,
                code_end - code_start + 1);
    }
}

/* One GL program: the layout, the constants, the program (r300_fprog), then run */
static void gl_case(const char *what, int n, const r300_stage *st, vec want, int fog, float d)
{
    int u;
    r300_layout_fog(n, fog);
    for (u = 0; u < 2; u++)
        r300_env_color(u, envc[u]);
    r300_fprog(n, st);
    rs_temps(n, fog, prim0, d);
    check(what, n, want);
}

static void test_env(void)
{
    static const char *const en[] = { "REPLACE", "MODULATE", "DECAL", "ADD", "BLEND" };
    static const char *const fn[] = { "RGBA", "RGB", "ALPHA", "LUM", "LA", "INT" };
    int e, f, e2, f2, n;
    char what[96];
    r300_layout_fog(0, 0);                              /* no texture */
    r300_fprog(0, NULL);
    rs_temps(0, 0, prim0, 0);
    check("no texture", 0, prim0);
    for (n = 1; n <= 2; n++)                            /* r300_fprog_env's own (GL 1.1's on RGBA textures) */
        for (e = 0; e < 5; e++)
            for (e2 = 0; e2 < (n == 2 ? 5 : 1); e2++) {
                int env[2];
                vec want;
                env[0] = e, env[1] = e2;
                r300_layout_fog(n, 0);
                for (f = 0; f < 2; f++)
                    r300_env_color(f, envc[f]);
                r300_fprog_env(n, env);
                rs_temps(n, 0, prim0, 0);
                texel[0] = tex0, texel[1] = tex1;
                want = gl_env(e, R300_FAM_RGBA, prim0, tex0, *(const vec *)envc[0]);
                if (n == 2)
                    want = gl_env(e2, R300_FAM_RGBA, want, tex1, *(const vec *)envc[1]);
                snprintf(what, sizeof what, "r300_fprog_env %s%s%s", en[e], n == 2 ? " then " : "", n == 2 ? en[e2] : "");
                check(what, n, want);
            }
    for (e = 0; e < 5; e++)
        for (f = 0; f < 6; f++) {
            r300_stage st[2];
            memset(st, 0, sizeof st);
            st[0].env = e, st[0].family = f;
            texel[0] = chip_texel(f, tex0);
            snprintf(what, sizeof what, "%s on %s", en[e], fn[f]);
            gl_case(what, 1, st, gl_env(e, f, prim0, tex0, *(const vec *)envc[0]), 0, 0);
        }
    for (e = 0; e < 5; e++)
        for (e2 = 0; e2 < 5; e2++)
            for (f = 0; f < 6; f += 3)
                for (f2 = 1; f2 < 6; f2 += 2) {
                    r300_stage st[2];
                    vec mid;
                    memset(st, 0, sizeof st);
                    st[0].env = e, st[0].family = f, st[1].env = e2, st[1].family = f2;
                    texel[0] = chip_texel(f, tex0), texel[1] = chip_texel(f2, tex1);
                    mid = gl_env(e, f, prim0, tex0, *(const vec *)envc[0]);
                    snprintf(what, sizeof what, "%s on %s, then %s on %s", en[e], fn[f], en[e2], fn[f2]);
                    gl_case(what, 2, st, gl_env(e2, f2, mid, tex1, *(const vec *)envc[1]), 0, 0);
                }
}

static r300_arg A(int src, int op) { r300_arg a; a.src = src, a.op = op; return a; }

static void combine_case(const char *what, int fn_rgb, int fn_a, int scale_rgb, int scale_a, const r300_arg rgb[3],
                         const r300_arg alpha[3], int second)
{
    r300_stage st[2];
    vec texels[2], want;
    int i, n = second ? 2 : 1;
    memset(st, 0, sizeof st);
    texel[0] = tex0, texel[1] = tex1, texels[0] = tex0, texels[1] = tex1;
    if (second)
        st[0].env = R300_ENV_MODULATE, st[0].family = R300_FAM_RGBA;
    st[n - 1].env = R300_ENV_COMBINE, st[n - 1].family = R300_FAM_RGBA;
    st[n - 1].fn[0] = fn_rgb, st[n - 1].fn[1] = fn_a, st[n - 1].scale[0] = scale_rgb, st[n - 1].scale[1] = scale_a;
    for (i = 0; i < 3; i++)
        st[n - 1].arg[0][i] = rgb[i], st[n - 1].arg[1][i] = alpha[i];
    if (second) {
        const vec mid = gl_env(R300_ENV_MODULATE, R300_FAM_RGBA, prim0, tex0, *(const vec *)envc[0]);
        want = gl_combine(&st[1], mid, prim0, *(const vec *)envc[1], texels);
    } else
        want = gl_combine(&st[0], prim0, prim0, *(const vec *)envc[0], texels);
    gl_case(what, n, st, want, 0, 0);
}

static void test_combine(void)
{
    const int P = R300_CSRC_PREVIOUS, Q = R300_CSRC_PRIMARY, K = R300_CSRC_CONSTANT;
    const int C = R300_COP_COLOR, MC = R300_COP_ONE_MINUS_COLOR, AL = R300_COP_ALPHA, MA = R300_COP_ONE_MINUS_ALPHA;
    int second, fn, sc;
    char what[96];
    for (second = 0; second < 2; second++) {
        const int self = second;
        r300_arg r1[3], a1[3];
        for (fn = R300_CMB_REPLACE; fn <= R300_CMB_SUBTRACT; fn++)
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
        for (sc = 1; sc <= 4; sc *= 2) {
            r1[0] = A(self, C), r1[1] = A(second ? 0 : Q, C), r1[2] = A(P, C);
            a1[0] = A(P, AL), a1[1] = A(K, AL), a1[2] = A(P, AL);
            snprintf(what, sizeof what, "DOT3_RGB x%d (stage %d)", sc, second);
            combine_case(what, R300_CMB_DOT3_RGB, R300_CMB_MODULATE, sc, 1, r1, a1, second);
            snprintf(what, sizeof what, "DOT3_RGBA x%d (stage %d)", sc, second);
            combine_case(what, R300_CMB_DOT3_RGBA, R300_CMB_MODULATE, sc, 1, r1, a1, second);
        }
    }
}

/* fog: r300_fog's coefficients and colour; the factor from the fog set's d */
static void test_fog(void)
{
    static const float fogc[3] = { 0.5f, 0.55f, 0.6f };
    const float start = 2.0f, end = 50.0f, density = 0.035f;
    int mode, k, two;
    for (two = 0; two < 2; two++)
        for (mode = 1; mode <= 3; mode++)
            for (k = 0; k < 6; k++) {
                const float d = k * 13.0f;
                float f;
                r300_stage st[2];
                vec want;
                char what[64];
                int i, n = two ? 2 : 1;
                memset(st, 0, sizeof st);
                st[0].env = R300_ENV_MODULATE, st[0].family = R300_FAM_RGB;
                st[1].env = R300_ENV_DECAL, st[1].family = R300_FAM_RGBA;
                if (mode == 1)
                    f = (end - d) / (end - start);
                else if (mode == 2)
                    f = expf(-density * d);
                else
                    f = expf(-(density * d) * (density * d));
                f = clampf(f);
                texel[0] = chip_texel(R300_FAM_RGB, tex0), texel[1] = tex1;
                want = gl_env(R300_ENV_MODULATE, R300_FAM_RGB, prim0, tex0, *(const vec *)envc[0]);
                if (two)
                    want = gl_env(R300_ENV_DECAL, R300_FAM_RGBA, want, tex1, *(const vec *)envc[1]);
                for (i = 0; i < 3; i++)
                    want.v[i] = f * want.v[i] + (1 - f) * fogc[i];
                r300_fog(mode, start, end, density);
                r300_fog_color(fogc);
                snprintf(what, sizeof what, "fog mode %d at %g (%d units)", mode, d, n);
                gl_case(what, n, st, want, 1, d);
            }
}

/* ---- Glide's combines ----------------------------------------------------------------------------------------- */

static vec g_iter, g_const, g_tex;

static float gval(const r300_gsrc *s, int half, int c, int force_alpha)
{
    const vec x = s->src == R300_GS_ITER ? g_iter : s->src == R300_GS_CONST ? g_const : g_tex;
    if (s->src == R300_GS_ZERO) return 0;
    if (s->src == R300_GS_ONE) return 1;
    return half || s->alpha || force_alpha ? x.v[3] : x.v[c];
}

static float voodoo_half(const r300_ghalf *g, int half, int c)
{
    const float L = gval(&g->local, half, c, 0), O = gval(&g->other, half, c, 0), AL = gval(&g->alocal, half, c, 1);
    float f = gval(&g->factor, half, c, 0), r;
    if (g->factor_inv)
        f = 1 - f;
    switch (g->func) {
    case R300_GF_ZERO: r = 0; break;
    case R300_GF_LOCAL: r = L; break;
    case R300_GF_LOCAL_ALPHA: r = AL; break;
    case R300_GF_SCALE_OTHER: r = f * O; break;
    case R300_GF_SCALE_OTHER_ADD_LOCAL: r = f * O + L; break;
    case R300_GF_SCALE_OTHER_ADD_LOCAL_ALPHA: r = f * O + AL; break;
    case R300_GF_SCALE_OTHER_MINUS_LOCAL: r = f * (O - L); break;
    case R300_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL: r = f * (O - L) + L; break;
    case R300_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA: r = f * (O - L) + AL; break;
    case R300_GF_SCALE_MINUS_LOCAL_ADD_LOCAL: r = -f * L + L; break;
    case R300_GF_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA: r = -f * L + AL; break;
    default: r = 0; break;
    }
    r = clampf(r);
    return g->invert ? 1 - r : r;
}

static void check_glide(const char *what, int textured, const r300_ghalf *c, const r300_ghalf *a, int att, int fog)
{
    static const float fogc[3] = { 0.3f, 0.35f, 0.9f };
    const float ff = 0.375f;
    float gc[4];
    vec want;
    int i;
    for (i = 0; i < 4; i++)
        gc[i] = g_const.v[i];
    r300_layout_fog(textured ? 1 : 0, fog);
    r300_env_color(0, gc);
    if (fog) {
        r300_fog(0, 0, 1, 0);
        r300_fog_color(fogc);
    }
    r300_fprog_glide(textured, c, a, att);
    rs_temps(textured ? 1 : 0, fog, g_iter, ff);
    texel[0] = g_tex;
    for (i = 0; i < 3; i++)
        want.v[i] = voodoo_half(c, 0, i);
    want.v[3] = voodoo_half(a, 1, 3);
    if (att && textured)
        want.v[3] *= g_tex.v[3];
    if (fog)
        for (i = 0; i < 3; i++)
            want.v[i] = ff * want.v[i] + (1 - ff) * fogc[i];
    check(what, textured ? 1 : 0, want);
}

static r300_gsrc GS(int src, int alpha) { r300_gsrc g; g.src = src, g.alpha = alpha; return g; }

static void test_glide(void)
{
    static const int funcs[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0x10 };
    const int srcs[4][4] = {
        { R300_GS_ITER, R300_GS_TEX, R300_GS_CONST, R300_GS_TEX },
        { R300_GS_CONST, R300_GS_ITER, R300_GS_ITER, R300_GS_CONST },
        { R300_GS_ITER, R300_GS_CONST, R300_GS_TEX, R300_GS_ONE },
        { R300_GS_TEX, R300_GS_ITER, R300_GS_ITER, R300_GS_ZERO },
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
                    r300_ghalf c, a;
                    const int *sr = srcs[si];
                    if (!textured && (sr[0] == R300_GS_TEX || sr[1] == R300_GS_TEX || sr[2] == R300_GS_TEX ||
                                      sr[3] == R300_GS_TEX))
                        continue;
                    memset(&c, 0, sizeof c);
                    c.func = funcs[fi];
                    c.local = GS(sr[0], 0), c.other = GS(sr[1], 0), c.alocal = GS(sr[2], 1);
                    c.factor = GS(sr[3], (var & 4) != 0);
                    c.factor_inv = var & 1, c.invert = (var & 2) != 0;
                    a = c;
                    a.func = funcs[(fi + 3) % 11], a.factor_inv = !(var & 1), a.invert = (var & 4) != 0;
                    snprintf(what, sizeof what, "glide func %d/%d sources %d variant %d%s", c.func, a.func, si, var,
                             textured ? " textured" : "");
                    check_glide(what, textured, &c, &a, var == 5, var == 6 || var == 7);
                }
}

/* ---- The worked programs -------------------------------------------------------------------------------------- */

static int same(const uint32_t *got, const uint32_t *want, int n, const char *what)
{
    int i, ok = 1;
    for (i = 0; i < n; i++)
        if (got[i] != want[i]) {
            fprintf(stderr, "%s word %d: %08x, want %08x\n", what, i, (unsigned)got[i], (unsigned)want[i]);
            ok = 0;
        }
    return ok;
}

static void test_words(void)
{
    static const uint32_t a[6] = { 0x001F8105u, 0, 0, 0x00DB0220u, 0x00C0C000u, 0x20490000u };
    /* TEX: X.org's single texture (TEX_SEM_WAIT, SEM_ACQUIRE, the temp's four components, clamped); then the sheet's
     * OUT words */
    static const uint32_t b[12] = { 0x00187807u, 0x06400000u, 0xE401E401u, 0, 0, 0,
                                    0x001F8105u, 0x00100401u, 0x00100401u, 0x00DB0220u, 0x00C0C000u, 0x20490000u };
    static const uint32_t c[12] = { 0x00187807u, 0x06400000u, 0xE401E401u, 0, 0, 0,
                                    0x001F8105u, 0x00000400u, 0x00000400u, 0x00442220u, 0x0068C000u, 0x20490000u };
    uint32_t w[12];
    CHECK(r500_prog_colour(w) == 1);
    CHECK(same(w, a, 6, "program A"));
    CHECK(r500_prog_texture(w, 1, 0) == 2);
    CHECK(same(w, b, 12, "program B"));
    CHECK(r500_prog_texture(w, 1, 1) == 2);
    CHECK(same(w, c, 12, "program C"));
}

/* (D10) A depth texture's compare (r300_stage.cmp): every function, every mode, plain and projective, r below, at
 * and above the texel's depth (and above 1, held to 1), the compare's result through REPLACE */
static void test_cmp(void)
{
    static const float rs[4] = { 0.25f, 0.5f, 0.75f, 1.5f };
    static const int fam_of_mode[3] = { R300_FAM_RGB, R300_FAM_INT, R300_FAM_ALPHA };
    const float d = 0.5f;
    int f, m, p, i;
    char what[96];
    for (f = 0; f < 8; f++)
        for (m = 0; m < 3; m++)
            for (p = 0; p < 2; p++)
                for (i = 0; i < 4; i++) {
                    r300_stage st[2];
                    const float q = p ? 2.0f : 1.0f, r0 = rs[i] * q;   /* (r as given: over q, rs[i]) */
                    float rr = rs[i] > 1 ? 1 : rs[i], v;
                    int pass, u;
                    vec texv;
                    pass = f == 0 ? 0 : f == 1 ? rr < d : f == 2 ? rr == d : f == 3 ? rr <= d : f == 4 ? rr > d
                         : f == 5 ? rr != d : f == 6 ? rr >= d : 1;
                    v = pass ? 1.0f : 0.0f;
                    texv = m == 0 ? V(v, v, v, 1) : m == 1 ? V(v, v, v, v) : V(1, 1, 1, v);
                    memset(st, 0, sizeof st);
                    st[0].env = R300_ENV_REPLACE, st[0].family = fam_of_mode[m];
                    st[0].cmp = 1 + f, st[0].dmode = m, st[0].proj = p;
                    r300_layout_fog(1, 0);
                    for (u = 0; u < 2; u++)
                        r300_env_color(u, envc[u]);
                    r300_fprog(1, st);
                    rs_temps(1, 0, prim0, 0);
                    T[1] = V(0.5f * q, 0.5f * q, r0, q);
                    texel[0] = V(d, d, d, d);       /* (the depth in every channel: r300_unit_z's swizzle) */
                    snprintf(what, sizeof what, "compare %d mode %d %s r %.2f", f, m, p ? "projective" : "plain", rs[i]);
                    check(what, 1, gl_env(R300_ENV_REPLACE, fam_of_mode[m], prim0, texv, *(const vec *)envc[0]));
                    CHECK(tex_proj[0] == p);
                }
}

/* ---- D8: ARB fragment programs on the R500 (r300fp.c's words translated by r300_fprog_load) ------------------- */

static vec PT[128], PH;
static float PZ;
static int pbad, pkilled, pnonfinite;
static const char *pwhy;

static void prule(const char *w) { if (!pbad) pwhy = w; pbad++; }

/* (SHADOW lookups) The depth units (bit u) and their compares as r300fp.c is given them (R300FP_CMP; off: the mode
 * alone, << 4): a depth unit's texel to the chip is its depth in every channel with the compare on (r300_unit_z's),
 * else as the mode has it; its depth by s: 0, 0.25, 0.5 or 1 */
static unsigned pdunits;
static uint8_t pucmp[16];
static const float pdv[4] = { 0.0f, 0.25f, 0.5f, 1.0f };
static float pdepth(const float c[4]) { return pdv[(int)floorf(fabsf(c[0]) * 4.0f) & 3]; }
static void pmode(int mode, float v, float out[4])
{
    out[0] = out[1] = out[2] = mode == 2 ? 0.0f : v, out[3] = mode == 0 ? 1.0f : v;
}

static void psample(int unit, const float c[4], float out[4])
{
    int i;
    if (pdunits >> unit & 1u) {
        if (pucmp[unit] & R300FP_CMP_ON)
            out[0] = out[1] = out[2] = out[3] = pdepth(c);
        else
            pmode(pucmp[unit] >> 4 & 3, pdepth(c), out);
        return;
    }
    for (i = 0; i < 4; i++)
        out[i] = 0.25f + 0.5f * sinf(c[i & 1] * (1.0f + (float)unit) + (float)(i * 2 + unit));
}

static vec pfetch(uint32_t a)
{
    const unsigned i = a & 0xFFu;
    if (a & R500_ADDR_CONST)
        return kmem[i];
    if (i >= 128) { prule("a temp past 127"); return V(0, 0, 0, 0); }
    return PT[i];
}

static float parg(const vec *rs, const vec *as, int sel, int c, int mod)
{
    float x;
    if (c == R500_SW_0) x = 0;
    else if (c == R500_SW_HALF) x = 0.5f;
    else if (c == R500_SW_1) x = 1;
    else if (c > R500_SW_1) { prule("a swizzle code past 1"); x = 0; }
    else if (sel == 3) { prule("a presubtract source"); x = 0; }
    else x = c == R500_SW_A ? as[sel].v[3] : rs[sel].v[c];
    if (mod == 1) x = -x;
    else if (mod == 2) x = fabsf(x);
    else if (mod == 3) x = -fabsf(x);
    return x;
}

/* The program in imem, from code_start to its LAST: texture loads (after ALU instructions too: a dependent read's
 * block), the semaphore's rules per block (its last load waits and acquires; the first ALU instruction after a block
 * waits), every operation r300fp.c's words translate to, KIL, PROJ, LODBIAS, the depth (ALPHA_W_OMASK) */
static void prun(void)
{
    unsigned pc;
    int after_tex = 0;
    for (pc = code_start; pc <= code_end && pc < 512 && !pkilled; pc++) {
        const uint32_t *w = imem + pc * 6;
        const int type = (int)(w[0] & 3u);
        if (type == 3) {
            const int unit = (int)(w[1] >> 16 & 15u), op = (int)(w[1] >> 22 & 7u);
            const int src = (int)(w[2] & 127u), dst = (int)(w[2] >> 16 & 127u);
            float c[4];
            int k;
            if ((w[2] >> 8 & 0xFFu) != 0xE4u || (w[2] >> 24) != 0xE4u)
                prule("a texture swizzle not xyzw");
            if (pc + 1 <= code_end && (imem[(pc + 1) * 6] & 3u) != 3u &&
                (!(w[1] & R500_TEX_SEM_ACQUIRE) || !(w[0] & R500_INST_TEX_SEM_WAIT)))
                prule("a block's last load without the semaphore");
            memcpy(c, PT[src].v, sizeof c);
            for (k = 0; k < 4; k++)
                if (!isfinite(c[k])) pnonfinite = 1;
            if (op == 2) {
                if (c[0] < 0 || c[1] < 0 || c[2] < 0 || c[3] < 0)
                    pkilled = 1;
                if ((w[0] >> 11 & 15u) != 15u || dst != 0)
                    prule("KIL not as Mesa's (the mask xyzw, temp 0: the R500 skips a load writing nothing)");
            } else if (op == 1 || op == 3 || op == 4) {
                vec t;
                if (op == 3 && c[3] != 0)
                    c[0] /= c[3], c[1] /= c[3], c[2] /= c[3];
                psample(unit, c, t.v);
                for (k = 0; k < 4; k++)
                    if ((k < 3 ? w[0] >> (11 + k) : w[0] >> 14) & 1u)
                        PT[dst].v[k] = t.v[k];
            } else
                prule("a texture operation");
            after_tex = 1;
        } else if (type == 0 || type == 1) {
            vec rs[3], as[3], r;
            const uint32_t ri = w[3], ai = w[4], rgba = w[5];
            const int rop = (int)(rgba & 15u), aop = (int)(ai & 15u);
            float a[3][3], al[3], dot = 0;
            int i, c, k;
            if (after_tex && !(w[0] & R500_INST_TEX_SEM_WAIT))
                prule("the ALU instruction after a block not waiting");
            after_tex = 0;
            for (i = 0; i < 3; i++)
                rs[i] = pfetch(w[1] >> (10 * i) & 0x3FFu), as[i] = pfetch(w[2] >> (10 * i) & 0x3FFu);
            for (c = 0; c < 3; c++) {
                a[0][c] = parg(rs, as, (int)(ri & 3u), (int)(ri >> (2 + 3 * c) & 7u), (int)(ri >> 11 & 3u));
                a[1][c] = parg(rs, as, (int)(ri >> 13 & 3u), (int)(ri >> (15 + 3 * c) & 7u), (int)(ri >> 24 & 3u));
                a[2][c] = parg(rs, as, (int)(rgba >> 12 & 3u), (int)(rgba >> (14 + 3 * c) & 7u), (int)(rgba >> 23 & 3u));
            }
            al[0] = parg(rs, as, (int)(ai >> 12 & 3u), (int)(ai >> 14 & 7u), (int)(ai >> 17 & 3u));
            al[1] = parg(rs, as, (int)(ai >> 19 & 3u), (int)(ai >> 21 & 7u), (int)(ai >> 24 & 3u));
            al[2] = parg(rs, as, (int)(rgba >> 25 & 3u), (int)(rgba >> 27 & 7u), (int)(rgba >> 30 & 3u));
            if (rop == R500_ALU_RGBA_OP_DP3 || rop == R500_ALU_RGBA_OP_DP4) {
                dot = a[0][0] * a[1][0] + a[0][1] * a[1][1] + a[0][2] * a[1][2];
                if (rop == R500_ALU_RGBA_OP_DP4)
                    dot += al[0] * al[1];
            }
            switch (aop) {
            case 0: r.v[3] = al[0] * al[1] + al[2]; break;
            case 1: if (rop != 1 && rop != 2) prule("the alpha DP without the RGB dot"); r.v[3] = dot; break;
            case 2: r.v[3] = al[0] < al[1] ? al[0] : al[1]; break;
            case 3: r.v[3] = al[0] > al[1] ? al[0] : al[1]; break;
            case 6: r.v[3] = al[2] >= 0 ? al[0] : al[1]; break;
            case 7: r.v[3] = al[0] - floorf(al[0]); break;
            case 8: r.v[3] = exp2f(al[0]); break;
            case 9: r.v[3] = log2f(al[0]); break;
            case 10: r.v[3] = 1.0f / al[0]; break;
            case 11: r.v[3] = 1.0f / sqrtf(al[0]); break;
            default: prule("an alpha op"); r.v[3] = 0; break;
            }
            if (aop >= 8 && aop <= 11 && !(fabsf(r.v[3]) < 1e5f))
                pnonfinite = 1;                         /* (near a pole: the last bit of the operand decides) */
            for (c = 0; c < 3; c++)
                switch (rop) {
                case 0: r.v[c] = a[0][c] * a[1][c] + a[2][c]; break;
                case 1: case 2: r.v[c] = dot; break;
                case 4: r.v[c] = a[0][c] < a[1][c] ? a[0][c] : a[1][c]; break;
                case 5: r.v[c] = a[0][c] > a[1][c] ? a[0][c] : a[1][c]; break;
                case 8: r.v[c] = a[2][c] >= 0 ? a[0][c] : a[1][c]; break;
                case 9: r.v[c] = a[0][c] - floorf(a[0][c]); break;
                case 10:                                /* (SOP: the alpha unit's transcendental, replicated) */
                    if (aop < 8 || aop > 11) prule("SOP of a non-transcendental");
                    r.v[c] = r.v[3];
                    break;
                default: prule("an RGB op"); r.v[c] = 0; break;
                }
            if ((ri >> 26 & 7u) || (ai >> 26 & 7u))
                prule("an output modifier");
            for (c = 0; c < 3; c++)
                if (w[0] & R500_INST_RGB_CLAMP)
                    r.v[c] = clampf(r.v[c]);
            if (w[0] & R500_INST_ALPHA_CLAMP)
                r.v[3] = clampf(r.v[3]);
            for (c = 0; c < 4; c++)
                if (!isfinite(r.v[c]) && ((c < 3 ? w[0] >> (11 + c) : w[0] >> 14) & 1u))
                    pnonfinite = 1;
            k = (int)(rgba >> 4 & 127u);
            for (c = 0; c < 3; c++)
                if (w[0] >> (11 + c) & 1u)
                    PT[k].v[c] = r.v[c];
            k = (int)(ai >> 4 & 127u);
            if (w[0] & R500_INST_ALPHA_WMASK)
                PT[k].v[3] = r.v[3];
            for (c = 0; c < 3; c++)
                if (w[0] >> (15 + c) & 1u)
                    PH.v[c] = r.v[c];
            if (w[0] & R500_INST_ALPHA_OMASK)
                PH.v[3] = r.v[3];
            if (ai >> 31)
                PZ = r.v[3];
            if ((type == 1) != (((w[0] >> 15 & 15u) != 0) || (ai >> 31)))
                prule("OUT exactly when it writes a result");
        } else
            prule("an instruction type");
        if (w[0] & R500_INST_LAST) {
            if (pc != code_end || !(w[0] & R500_INST_TEX_SEM_WAIT))
                prule("LAST not the last, or not waiting");
            return;
        }
    }
    if (!pkilled)
        prule("no LAST");
}

static unsigned prng = 0x5A5A5Au;
static unsigned prnd(unsigned n) { prng = prng * 1664525u + 1013904223u; return (prng >> 8) % n; }
static float pfrnd(float lo, float hi) { return lo + (hi - lo) * (float)prnd(10001) / 10000.0f; }

static pir_src psrc(int nt)
{
    static const int ins[] = { PIR_FI_COL0, PIR_FI_COL1, PIR_FI_FOGC, PIR_FI_TEX0, PIR_FI_TEX0 + 1 };
    pir_src s;
    int c, w = (int)prnd(10);
    if (w < 4 && nt > 0) s = pir_s(PIR_TEMP, (int)prnd((unsigned)nt));
    else if (w < 7) s = pir_s(PIR_INPUT, ins[prnd(5)]);
    else s = pir_s(PIR_CONST, (int)prnd(7));
    s.swz = 0;
    if (prnd(3) == 0) s.swz = PIR_SWZ_XYZW;
    else for (c = 0; c < 4; c++) s.swz |= (uint16_t)((prnd(20) == 0 ? PIR_ZERO + prnd(2) : prnd(4)) << (4 * c));
    s.neg = (uint8_t)(prnd(4) == 0 ? prnd(16) : prnd(2) ? 0 : 15);
    return s;
}

static int pmake(pir_prog *p)
{
    static const int ops[] = { PIR_ABS, PIR_ADD, PIR_CMP, PIR_DP3, PIR_DP4, PIR_DPH, PIR_DST, PIR_EX2, PIR_FLR, PIR_FRC,
                               PIR_KIL, PIR_LG2, PIR_LRP, PIR_MAD, PIR_MAX, PIR_MIN, PIR_MOV, PIR_MUL, PIR_POW, PIR_RCP,
                               PIR_RSQ, PIR_SGE, PIR_SLT, PIR_SUB, PIR_TEX, PIR_TXB, PIR_TXP, PIR_XPD };
    const int n = 2 + (int)prnd(10);
    int i, nt = 0;
    pir_init(p, PIR_FRAGMENT);
    for (i = 0; i < n; i++) {
        const int op = ops[prnd(sizeof ops / sizeof ops[0])];
        pir_src a = psrc(nt), b = psrc(nt), c = psrc(nt);
        const unsigned mask = prnd(3) == 0 ? 15u : 1u + prnd(15);
        const int t = nt < 8 && (nt == 0 || prnd(2)) ? nt++ : (int)prnd((unsigned)nt);
        int at;
        if (op == PIR_POW)
            a = pir_scalar(pir_s(PIR_CONST, 7), PIR_X);
        if (op == PIR_KIL)
            at = pir_emit(p, op, pir_d(PIR_NONE, 0, 0), a, pir_s(PIR_NONE, 0), pir_s(PIR_NONE, 0));
        else if (op == PIR_TEX || op == PIR_TXB || op == PIR_TXP) {
            a = pir_s(PIR_INPUT, PIR_FI_TEX0 + (int)prnd(2));
            if (prnd(3) == 0 && nt > 0) a = pir_s(PIR_TEMP, (int)prnd((unsigned)nt));
            at = pir_emit(p, op, pir_d(PIR_TEMP, t, mask), a, pir_s(PIR_NONE, 0), pir_s(PIR_NONE, 0));
            if (at >= 0) p->ins[at].unit = (uint8_t)prnd(4), p->ins[at].target = PIR_TEX_2D;
        } else
            at = (prnd(5) == 0 ? pir_emit_sat : pir_emit)(p, op, pir_d(PIR_TEMP, t, mask), a, b, c);
        if (at < 0) return -1;
    }
    if (!nt) return -1;
    pir_emit(p, PIR_MOV, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 15u), pir_s(PIR_TEMP, nt - 1), pir_s(PIR_NONE, 0),
             pir_s(PIR_NONE, 0));
    if (prnd(4) == 0)
        pir_emit_sat(p, PIR_MOV, pir_d(PIR_OUTPUT, PIR_FO_DEPTH, 4u), pir_scalar(pir_s(PIR_TEMP, 0), PIR_Y),
                     pir_s(PIR_NONE, 0), pir_s(PIR_NONE, 0));
    p->ntemps = nt;
    for (i = 0; i < p->n; i++) {
        int j;
        for (j = 0; j < 3; j++)
            if (p->ins[i].s[j].file == PIR_INPUT) p->inputs |= 1u << p->ins[i].s[j].index;
        if (p->ins[i].d.file == PIR_OUTPUT) p->outputs |= 1u << p->ins[i].d.index;
    }
    return 0;
}

static void ref_sample(pir_env *e, int unit, int target, int op, const float coords[4], float out[4])
{
    (void)e, (void)op;
    if ((pdunits >> unit & 1u) && target >= PIR_TEX_SHADOW1D && (pucmp[unit] & R300FP_CMP_ON)) {
        const int f = pucmp[unit] & 7;
        const float d = pdepth(coords), r = clampf(coords[2]);
        const int pass = f == 0 ? 0 : f == 1 ? r < d : f == 2 ? r == d : f == 3 ? r <= d : f == 4 ? r > d
                       : f == 5 ? r != d : f == 6 ? r >= d : 1;
        pmode(pucmp[unit] >> 4 & 3, pass ? 1.0f : 0.0f, out);
        return;
    }
    psample(unit, coords, out);
}

static int p_close(float a, float b)
{
    if (!isfinite(a) || !isfinite(b))
        return !isfinite(a) && !isfinite(b) ? 1 : fabsf(isfinite(a) ? a : b) > 1e6f;
    return fabsf(a - b) <= 2e-3f * (1.0f + fabsf(a) + fabsf(b));
}

static void test_programs(void)
{
    static pir_prog p;
    static r300_fp o;
    float k[8][4], kv[R300FP_CONSTS][4];
    int n, made = 0, compiled = 0, broke = 0, mism = 0, skipped = 0, j, c;
    for (n = 0; n < 2000; n++) {
        int f;
        if (pmake(&p) != 0)
            continue;
        made++;
        for (j = 0; j < 8; j++)
            for (c = 0; c < 4; c++) k[j][c] = pfrnd(-2.0f, 2.0f);
        k[7][0] = pfrnd(0.2f, 3.0f);
        if (r300_fp_compile(&p, &o) != 0)
            continue;
        compiled++;
        forbidden = 0;
        r300_fprog_load(&o);
        r300_fp_consts(&o, (const float (*)[4])k, kv);
        r300_fprog_consts((const float (*)[4])kv, o.nconst);
        CHECK(forbidden == 0);
        for (f = 0; f < 3; f++) {
            float gin[PIR_FI_COUNT][4], gout[PIR_FO_COUNT][4];
            pir_env e;
            int ok = 1;
            memset(gin, 0, sizeof gin), memset(gout, 0, sizeof gout);
            for (j = 0; j < PIR_FI_COUNT; j++)
                for (c = 0; c < 4; c++) gin[j][c] = pfrnd(-1.5f, 1.5f);
            gin[PIR_FI_FOGC][1] = gin[PIR_FI_FOGC][2] = 0.0f, gin[PIR_FI_FOGC][3] = 1.0f;
            memset(PT, 0, sizeof PT);
            for (j = 0; j < PIR_FI_COUNT; j++)
                if (o.in_temp[j] >= 0)
                    memcpy(PT[o.in_temp[j]].v, gin[j], sizeof gin[j]);
            memset(&PH, 0, sizeof PH), PZ = 0, pkilled = 0, pbad = 0, pnonfinite = 0;
            memset(&e, 0, sizeof e);
            e.in = (const float (*)[4])gin, e.out = gout, e.k = (const float (*)[4])k, e.sample = ref_sample;
            pir_run(&p, &e);
            prun();
            if (pbad) {
                if (broke < 5)
                    printf("r500 programs: a rule broken: %s (%d instructions, %d ALU, %d tex, %d nodes)\n", pwhy, p.n,
                           o.nalu, o.ntex, o.nodes);
                broke++;
                break;
            }
            if (pnonfinite) { skipped++; continue; }
            if (e.killed != pkilled) ok = 0;
            else if (!pkilled) {
                for (c = 0; c < 4; c++)
                    if (!p_close(gout[PIR_FO_COLOR][c], PH.v[c])) ok = 0;
                if ((p.outputs >> PIR_FO_DEPTH & 1u) && !p_close(gout[PIR_FO_DEPTH][2], PZ)) ok = 0;
            }
            if (!ok) {
                if (mism < 5)
                    printf("r500 programs: mismatch: ref %g %g %g %g (killed %d), chip %g %g %g %g (killed %d)\n",
                           gout[0][0], gout[0][1], gout[0][2], gout[0][3], e.killed, PH.v[0], PH.v[1], PH.v[2], PH.v[3],
                           pkilled);
                if (mism < 2) {
                    for (j = 0; j < p.n; j++) {
                        const pir_inst *q = &p.ins[j];
                        int m;
                        printf("   %s%s d%d.%d[%x]", pir_op_name(q->op), q->sat ? "_SAT" : "", q->d.file, q->d.index,
                               q->d.mask);
                        for (m = 0; m < pir_op_srcs(q->op); m++)
                            printf(" s%d.%d/%04x/%x", q->s[m].file, q->s[m].index, q->s[m].swz, q->s[m].neg);
                        printf("\n");
                    }
                    printf("   nodes %d alu %d tex %d inputs:", o.nodes, o.nalu, o.ntex);
                    for (j = 0; j < PIR_FI_COUNT; j++)
                        if (o.in_temp[j] >= 0) printf(" %d->t%d", j, o.in_temp[j]);
                    printf("\n");
                }
                mism++;
                break;
            }
        }
    }
    CHECK(made > 1500 && compiled > made * 8 / 10);
    CHECK(broke == 0);
    CHECK(mism == 0);
    printf("r500 programs: %d made, %d compiled, %d rule breaks, %d mismatches, %d fragments past infinities\n", made,
           compiled, broke, mism, skipped);
}

/* ---- SHADOW lookups on the R500 (r300fp.c's compare, its words translated) --------------------------------------- */

/* One fragment: the program loaded (r300_fprog_load, the constants), run by prun against pir_run; 1 agree (or past an
 * infinity), 0 differ, -1 a rule broken */
static int pfragment(const pir_prog *p, const r300_fp *o, const float (*k)[4], const float gin[PIR_FI_COUNT][4])
{
    float gout[PIR_FO_COUNT][4], kv[R300FP_CONSTS][4];
    pir_env e;
    int j, c;
    forbidden = 0;
    r300_fprog_load(o);
    r300_fp_consts(o, k, kv);
    r300_fprog_consts((const float (*)[4])kv, o->nconst);
    if (forbidden)
        return -1;
    memset(gout, 0, sizeof gout), memset(PT, 0, sizeof PT);
    for (j = 0; j < PIR_FI_COUNT; j++)
        if (o->in_temp[j] >= 0)
            memcpy(PT[o->in_temp[j]].v, gin[j], sizeof gin[j]);
    memset(&PH, 0, sizeof PH), PZ = 0, pkilled = 0, pbad = 0, pnonfinite = 0;
    memset(&e, 0, sizeof e);
    e.in = gin, e.out = gout, e.k = k, e.sample = ref_sample;
    pir_run(p, &e);
    prun();
    if (pbad)
        return -1;
    if (pnonfinite)
        return 1;
    if (e.killed != pkilled)
        return 0;
    if (pkilled)
        return 1;
    for (c = 0; c < 4; c++)
        if (!p_close(gout[PIR_FO_COLOR][c], PH.v[c]))
            return 0;
    return !(p->outputs >> PIR_FO_DEPTH & 1u) || p_close(gout[PIR_FO_DEPTH][2], PZ);
}

static void p_io(pir_prog *p)
{
    int i, j;
    p->inputs = p->outputs = 0;
    for (i = 0; i < p->n; i++) {
        for (j = 0; j < pir_op_srcs(p->ins[i].op); j++)
            if (p->ins[i].s[j].file == PIR_INPUT) p->inputs |= 1u << p->ins[i].s[j].index;
        if (p->ins[i].d.file == PIR_OUTPUT) p->outputs |= 1u << p->ins[i].d.index;
    }
}

/* Each function and mode and the compare off; TEX, TXP, TXB; SHADOW2D and SHADOWRECT; a whole temp, a part, the colour,
 * the coordinates' own temp: depth 0, 0.25, 0.5, 1 against r below, at, above, past 1 and below 0 (q 1, 2, 0.5 for TXP);
 * Echoes' four-tap program (in two nodes); the random programs again with lookups on a compared unit */
static void test_shadow(void)
{
    static pir_prog p;
    static r300_fp o;
    static const int ops[3] = { PIR_TEX, PIR_TXP, PIR_TXB };
    static const float ss[4] = { 0.1f, 0.3f, 0.6f, 0.9f }, qs[3] = { 1.0f, 2.0f, 0.5f };
    const pir_src none = pir_s(PIR_NONE, 0), tc = pir_s(PIR_INPUT, PIR_FI_TEX0 + 1);
    float k[8][4];
    int form, op, tg, st, progs = 0, frags = 0, wrong = 0, broke = 0, n, j, c;
    memset(k, 0, sizeof k);
    k[0][0] = 0.1f, k[0][1] = 0.2f, k[0][2] = 0.3f, k[0][3] = 0.4f;
    pdunits = 1u << 2;
    for (form = 0; form < 4; form++)
        for (op = 0; op < 3; op++)
            for (tg = 0; tg < 2; tg++)
                for (st = 0; st < 27; st++) {
                    const int f = st % 9 == 8 ? -1 : st % 9, mode = st / 9;
                    float gin[PIR_FI_COUNT][4];
                    int at = -1, si, ri, qi;
                    pucmp[2] = (uint8_t)(f < 0 ? (unsigned)mode << 4 : R300FP_CMP(f, mode));
                    pir_init(&p, PIR_FRAGMENT);
                    if (form == 0 || form == 1) {
                        if (form == 1)
                            pir_emit(&p, PIR_MOV, pir_d(PIR_TEMP, 0, 15u), pir_s(PIR_CONST, 0), none, none);
                        at = pir_emit(&p, ops[op], pir_d(PIR_TEMP, 0, form ? 9u : 15u), tc, none, none);
                        pir_emit(&p, PIR_MOV, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 15u), pir_s(PIR_TEMP, 0), none, none);
                    } else if (form == 2)
                        at = pir_emit(&p, ops[op], pir_d(PIR_OUTPUT, PIR_FO_COLOR, 15u), tc, none, none);
                    else {
                        pir_emit(&p, PIR_MOV, pir_d(PIR_TEMP, 0, 15u), tc, none, none);
                        at = pir_emit(&p, ops[op], pir_d(PIR_TEMP, 0, 15u), pir_s(PIR_TEMP, 0), none, none);
                        pir_emit(&p, PIR_MOV, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 15u), pir_s(PIR_TEMP, 0), none, none);
                    }
                    p.ins[at].unit = 2, p.ins[at].target = tg ? PIR_TEX_SHADOWRECT : PIR_TEX_SHADOW2D;
                    p.ntemps = form == 2 ? 0 : 1;
                    p_io(&p);
                    if (r300_fp_compile_cmp(&p, pucmp, &o) != 0) {
                        printf("r500 shadow: didn't compile: %s\n", o.error);
                        wrong++;
                        continue;
                    }
                    progs++;
                    memset(gin, 0, sizeof gin);
                    for (si = 0; si < 4; si++)
                        for (ri = 0; ri < 5; ri++)
                            for (qi = 0; qi < (op == 1 ? 3 : 1); qi++) {
                                const float d = pdv[si], q = qs[qi];
                                const float r = ri < 3 ? d - 0.25f + 0.25f * (float)ri : ri == 3 ? 1.5f : -0.5f;
                                int res;
                                gin[PIR_FI_TEX0 + 1][0] = gin[PIR_FI_TEX0 + 1][1] = ss[si] * q;
                                gin[PIR_FI_TEX0 + 1][2] = r * q, gin[PIR_FI_TEX0 + 1][3] = q;
                                res = pfragment(&p, &o, (const float (*)[4])k, (const float (*)[4])gin);
                                frags++;
                                if (res < 0 && broke++ < 3)
                                    printf("r500 shadow: a rule broken: %s (form %d op %d f %d mode %d)\n", pwhy, form,
                                           op, f, mode);
                                if (res == 0 && wrong++ < 3)
                                    printf("r500 shadow: form %d op %d f %d mode %d d %g r %g q %g: chip %g %g %g %g\n",
                                           form, op, f, mode, d, r, q, PH.v[0], PH.v[1], PH.v[2], PH.v[3]);
                            }
                }
    CHECK(progs == 4 * 3 * 2 * 27);
    {   /* Echoes' soft compare: t = tc0 + o.xxzz (and .yxzz, .xyzz, .yyzz); TEX a.x .. a.w; DP4; MAD */
        static const int sx[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
        const pir_src t0 = pir_s(PIR_INPUT, PIR_FI_TEX0);
        int f2;
        pdunits = 1u;
        for (f2 = 0; f2 < 8; f2++) {
            pucmp[0] = (uint8_t)R300FP_CMP(f2, f2 % 3);
            pir_init(&p, PIR_FRAGMENT);
            for (j = 0; j < 4; j++) {
                pir_emit(&p, PIR_ADD, pir_d(PIR_TEMP, 0, 15u), t0, pir_sw(pir_s(PIR_CONST, 1), sx[j][0], sx[j][1], 2, 2),
                         none);
                n = pir_emit(&p, PIR_TEX, pir_d(PIR_TEMP, 1, 1u << j), pir_s(PIR_TEMP, 0), none, none);
                p.ins[n].unit = 0, p.ins[n].target = PIR_TEX_SHADOW2D;
            }
            pir_emit(&p, PIR_DP4, pir_d(PIR_TEMP, 2, 1u), pir_s(PIR_TEMP, 1), pir_s(PIR_CONST, 3), none);
            pir_emit(&p, PIR_MAD, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 15u), pir_scalar(pir_s(PIR_TEMP, 2), PIR_X),
                     pir_scalar(pir_s(PIR_CONST, 2), PIR_X), pir_scalar(pir_s(PIR_CONST, 2), PIR_Y));
            p.ntemps = 3;
            p_io(&p);
            if (r300_fp_compile_cmp(&p, pucmp, &o) != 0) {
                printf("r500 shadow: Echoes' program didn't compile: %s\n", o.error);
                CHECK(0);
                continue;
            }
            CHECK(o.nodes == (f2 == 0 || f2 == 7 ? 1 : 2));      /* (NEVER, ALWAYS: no lookup) */
            for (n = 0; n < 100; n++) {
                float gin[PIR_FI_COUNT][4];
                int res;
                k[1][0] = -0.05f, k[1][1] = 0.05f, k[1][2] = k[1][3] = 0;
                k[2][0] = pfrnd(0.0f, 1.0f), k[2][1] = pfrnd(0.0f, 1.0f);
                k[3][0] = k[3][1] = k[3][2] = k[3][3] = 0.25f;
                memset(gin, 0, sizeof gin);
                gin[PIR_FI_TEX0][0] = pfrnd(0.0f, 1.0f), gin[PIR_FI_TEX0][1] = pfrnd(0.0f, 1.0f);
                gin[PIR_FI_TEX0][2] = pfrnd(-0.1f, 1.1f), gin[PIR_FI_TEX0][3] = 1.0f;
                res = pfragment(&p, &o, (const float (*)[4])k, (const float (*)[4])gin);
                frags++;
                if (res < 0 && broke++ < 3)
                    printf("r500 shadow: Echoes': a rule broken: %s\n", pwhy);
                if (res == 0 && wrong++ < 3)
                    printf("r500 shadow: Echoes' (f %d) differs: chip %g %g %g %g\n", f2, PH.v[0], PH.v[1], PH.v[2],
                           PH.v[3]);
            }
        }
    }
    {   /* the random programs, their lookups on unit 3 half the time, SHADOW2D there */
        int made = 0, compiled = 0;
        pdunits = 1u << 3;
        for (n = 0; n < 2000; n++) {
            int f;
            if (pmake(&p) != 0)
                continue;
            made++;
            pucmp[3] = (uint8_t)(prnd(9) == 0 ? prnd(3) << 4 : R300FP_CMP(prnd(8), prnd(3)));
            for (j = 0; j < p.n; j++)
                if (p.ins[j].op == PIR_TEX || p.ins[j].op == PIR_TXB || p.ins[j].op == PIR_TXP) {
                    if (prnd(2))
                        p.ins[j].unit = 3;
                    if (p.ins[j].unit == 3)
                        p.ins[j].target = prnd(4) ? PIR_TEX_SHADOW2D : PIR_TEX_SHADOWRECT;
                }
            for (j = 0; j < 8; j++)
                for (c = 0; c < 4; c++) k[j][c] = pfrnd(-2.0f, 2.0f);
            k[7][0] = pfrnd(0.2f, 3.0f);
            if (r300_fp_compile_cmp(&p, pucmp, &o) != 0)
                continue;
            compiled++;
            for (f = 0; f < 3; f++) {
                float gin[PIR_FI_COUNT][4];
                int res;
                for (j = 0; j < PIR_FI_COUNT; j++)
                    for (c = 0; c < 4; c++) gin[j][c] = pfrnd(-1.5f, 1.5f);
                gin[PIR_FI_FOGC][1] = gin[PIR_FI_FOGC][2] = 0.0f, gin[PIR_FI_FOGC][3] = 1.0f;
                res = pfragment(&p, &o, (const float (*)[4])k, (const float (*)[4])gin);
                frags++;
                if (res < 0) {
                    if (broke++ < 3)
                        printf("r500 shadow: random: a rule broken: %s\n", pwhy);
                    break;
                }
                if (res == 0) {
                    if (wrong++ < 3)
                        printf("r500 shadow: random: differs\n");
                    break;
                }
            }
        }
        CHECK(made > 1500 && compiled > made * 8 / 10);
        progs += compiled;
    }
    pdunits = 0;
    CHECK(broke == 0);
    CHECK(wrong == 0);
    printf("r500 shadow: %d programs, %d fragments, %d rule breaks, %d mismatches\n", progs, frags, broke, wrong);
}

void unit_run(void)
{
    test_words();
    radeon.flags = RADEON_R300 | RADEON_R500;
    test_env();
    test_combine();
    test_fog();
    test_glide();
    test_cmp();
    test_programs();
    test_shadow();
    CHECK(cases >= 771 + 192);                      /* (every case above ran; D10's compares) */
}
