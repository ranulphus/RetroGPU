/* test_progfff.c - the fixed function's fragments as programs (progfff.c): random keys (two units, every mode, base
 * format and combine, scales, fog) build, fit the R300's 64 ALU and 32 texture instructions, and run to colours in
 * 0..1 for random texels and colours. That they draw as GL's fixed function does is the conformance suite's
 * DGL_FFF=1 run against Mesa (the soft renderer drawing through these programs). */
#include "unit.h"
#include "../../src/gl/gl_prog.h"
#include "../../src/gl/gl_tex.h"
#include "tnt2/nvfp.h"
#include "radeon/r300fp.h"
#include <stdlib.h>
#include <string.h>

/* (progfff.c's key from GL's state reads these; the tests make keys themselves) */
int dgl_texture_units(void) { return 2; }
const dgl_texenv *dgl_tex_env(int unit) { static dgl_texenv e; (void)unit; return &e; }
dgl_texture *dgl_unit_texture(int unit) { (void)unit; return NULL; }
dgl_texture *dgl_unit_cube(int unit) { (void)unit; return NULL; }
dgl_texture *dgl_unit_rect(int unit) { (void)unit; return NULL; }   /* (D10b) */

static unsigned rng = 12345;
static unsigned rnd(unsigned n) { rng = rng * 1103515245u + 12345u; return (rng >> 16) % n; }

static float texel[2][4];
static void sample(pir_quad *q, int unit, int target, int op, const float c[4][4], float out[4][4])
{
    int p;
    (void)q, (void)target, (void)op, (void)c;
    for (p = 0; p < 4; p++)
        memcpy(out[p], texel[unit & 1], sizeof out[p]);
}

void unit_run(void)
{
    static const GLenum modes[] = { GL_MODULATE, GL_REPLACE, GL_DECAL, GL_BLEND, GL_ADD, GL_COMBINE_ARB };
    static const int ifcs[] = { DGL_IF_RGBA, DGL_IF_RGB, DGL_IF_LUMINANCE, DGL_IF_LUMINANCE_ALPHA, DGL_IF_ALPHA,
                                DGL_IF_INTENSITY };
    static const GLenum funcs[] = { GL_REPLACE, GL_MODULATE, GL_ADD, GL_ADD_SIGNED_ARB, GL_INTERPOLATE_ARB,
                                    GL_SUBTRACT_ARB, GL_DOT3_RGB_ARB, GL_DOT3_RGBA_ARB };
    static const GLenum srcs[] = { GL_TEXTURE, GL_CONSTANT_ARB, GL_PRIMARY_COLOR_ARB, GL_PREVIOUS_ARB };
    static const GLenum ops_c[] = { GL_SRC_COLOR, GL_ONE_MINUS_SRC_COLOR, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA };
    static const GLenum ops_a[] = { GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA };
    static pir_prog p;
    static dgl_ptable t;
    static tnt2_nvfp nf;
    static r300_fp rf;
    int n, bad_build = 0, bad_size = 0, bad_range = 0, most = 0, bad_nv = 0, r3_try = 0, r3_unfit = 0, r3_most = 0;
    for (n = 0; n < 4000; n++) {
        dgl_fff_key k;
        float in[4][PIR_FI_COUNT][4], out[4][PIR_FO_COUNT][4];
        pir_quad q;
        int u, i, c, alu = 0, tex = 0;
        memset(&k, 0, sizeof k);
        for (u = 0; u < 2; u++) {
            k.target[u] = (uint8_t)rnd(4);
            k.ifc[u] = (uint8_t)ifcs[rnd(6)];
            k.mode[u] = (uint16_t)modes[rnd(6)];
            k.combine_rgb[u] = (uint16_t)funcs[rnd(8)];
            k.combine_alpha[u] = (uint16_t)funcs[rnd(6)];     /* (no dot3 for the alpha) */
            for (i = 0; i < 3; i++) {
                k.src_rgb[u][i] = (uint16_t)srcs[rnd(4)], k.src_alpha[u][i] = (uint16_t)srcs[rnd(4)];
                k.op_rgb[u][i] = (uint16_t)ops_c[rnd(4)], k.op_alpha[u][i] = (uint16_t)ops_a[rnd(2)];
            }
            k.rgb_scale[u] = (uint8_t)(1u << rnd(3)), k.alpha_scale[u] = (uint8_t)(1u << rnd(3));
            for (c = 0; c < 4; c++)
                texel[u][c] = (float)rnd(256) / 255.0f;
        }
        k.fog = (uint8_t)rnd(4);
        if (dgl_fff_build(&k, &p, &t) != 0) {
            bad_build++;
            continue;
        }
        for (i = 0; i < p.n; i++)
            if (p.ins[i].op == PIR_TEX || p.ins[i].op == PIR_TXP || p.ins[i].op == PIR_TXB)
                tex++;
            else
                alu++;
        if (alu > 64 || tex > 32 || p.ntemps > 32)
            bad_size++;
        if (alu > most)
            most = alu;
        if (tnt2_nvfp_compile(&p, 0, &nf) != 0 || tnt2_nvfp_compile(&p, 1, &nf) != 0)
            bad_nv++;                           /* (the FX 5200's and the GeForce 6/7's compiler takes every one) */
        if (k.target[0] != 3 && k.target[1] != 3) {     /* (the R300 family's compare: r300_fprog's, not the IR's) */
            r3_try++;
            if (r300_fp_compile(&p, &rf) != 0) {
                if (r3_unfit < 3)
                    printf("progfff: r300fp: %s\n", rf.error);
                r3_unfit++;
            } else if (rf.nalu > r3_most)
                r3_most = rf.nalu;
        }
        /* run it: random colours, the table's constants as random values, fog coordinate in range */
        for (i = 0; i < t.n; i++)
            for (c = 0; c < 4; c++)
                t.v[i][c] = (float)rnd(256) / 255.0f;
        memset(&q, 0, sizeof q);
        memset(in, 0, sizeof in);
        for (i = 0; i < 4; i++) {
            for (c = 0; c < 4; c++)
                in[i][PIR_FI_COL0][c] = (float)rnd(256) / 255.0f;
            in[i][PIR_FI_FOGC][0] = (float)rnd(100) / 10.0f;
            q.in[i] = (const float (*)[4])in[i], q.out[i] = out[i];
        }
        q.k = (const float (*)[4])t.v, q.sample = sample;
        if (pir_run_quad(&p, &q) != 0) {
            bad_build++;
            continue;
        }
        for (i = 0; i < 4; i++)
            for (c = 0; c < 4; c++) {
                const float v = out[i][PIR_FO_COLOR][c];
                /* (each unit clamps; fog's blend of two values in 0..1 stays inside, give or take rounding; the
                 * linear factor is clamped and EX2 of a non-positive power is at most 1) */
                if (!(v >= -1e-5f && v <= 1.0f + 1e-5f))
                    bad_range++;
            }
    }
    CHECK(bad_build == 0);
    CHECK(bad_size == 0);
    CHECK(bad_range == 0);
    CHECK(bad_nv == 0);
    CHECK(r3_unfit == 0);                       /* (two units' environments fit the R300's 64 and four nodes) */
    printf("progfff: two units on the R300 family: %d states, %d past its limits, at most %d ALU instructions\n",
           r3_try, r3_unfit, r3_most);
    if (bad_build || bad_size || bad_range)
        printf("progfff: %d failed to build or run, %d too large, %d out of range (most ALU %d)\n", bad_build,
               bad_size, bad_range, most);
}
