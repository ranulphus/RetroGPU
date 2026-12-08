/* test_r500vs.c - the R500 vertex shader compiler (hal/src/radeon/r500vs.c, D2): its PVS words run by an interpreter
 * of the encoding (Mesa's r300_reg.h fields: each opcode reading the operands Mesa gives it, VE_ADD the first two,
 * POWER_FUNC the first and third, LIGHT_COEFF Mesa's arrangement of x, y and w; the DX math ops of |x| themselves)
 * that refuses what the hardware can't do (two different input registers or two different or relative constants in
 * one instruction, a plain MAD of three different temps, a temp's component read before it is written, SIN and COS
 * past [-pi, pi], an alternate temp, a destination out of range), against pir's interpreter: the fixed-function
 * programs of random GL states (ffstate.h) and random programs (randprog.h). Both families: the R500's, and the R300
 * and R400 families' (D6), where the interpreter also refuses a saturate or abs bit, the R500's own opcodes, SIN and
 * COS and more than 256 instructions; a program the compiler refuses there (too long, SIN or COS) is counted, not
 * failed: the back end's CPU draws it. */
#include "unit.h"
#include "../../src/gl/gl_prog.h"
#include "radeon/r500vs.h"
#include "../../src/gl/progparse.h"
#include "ffstate.h"
#include "randprog.h"
#include <string.h>

static float R[32][4], O[16][4], C[256][4], IN[16][4];
static unsigned Rdef[32];
static int A0, A0def, bad, fam = R500VS_FAMILY_R5XX;

static void complain(const char *why, int pc)
{
    if (bad++ < 5)
        fprintf(stderr, "pvs interpreter: %s at instruction %d\n", why, pc);
}

/* An operand's value; need: the components the result depends on (a component read only for one the mask drops
 * may be anything: the hardware computes it and throws it away) */
static void operand(uint32_t s, float v[4], int pc, unsigned need)
{
    const int type = (int)(s & 3u), abs = (int)(s >> 3 & 1u), rel = (int)(s >> 4 & 1u);
    int off = (int)(s >> 5 & 0xFFu), c;
    const float *reg = C[0];
    if (type == 0) {
        if (off >= 32)
            complain("a temp out of range", pc), off = 0;
        reg = R[off];
    } else if (type == 1) {
        if (off >= 16)
            complain("an input out of range", pc), off = 0;
        reg = IN[off];
    } else if (type == 2) {
        if (rel) {
            if (!A0def)
                complain("a relative constant before ARL", pc);
            off += A0;
        }
        if (off < 0 || off > 255)
            complain("a constant out of range", pc), off = 0;
        reg = C[off];
    } else
        complain("an alternate temp", pc);
    for (c = 0; c < 4; c++) {
        const int sel = (int)(s >> (13 + 3 * c) & 7u);
        float x;
        if (sel <= 3) {
            if (type == 0 && (need >> c & 1u) && !(Rdef[off] >> sel & 1u))
                complain("a temp's component read before it is written", pc);
            x = reg[sel];
        } else if (sel == 4)
            x = 0;
        else if (sel == 5)
            x = 1;
        else {
            complain("a selector past 1", pc);
            x = 0;
        }
        if (abs)
            x = fabsf(x);
        v[c] = (s >> (25 + c) & 1u) ? -x : x;
    }
}

static int run_pvs(const r500_vs *v)
{
    int pc, i, j;
    memset(Rdef, 0, sizeof Rdef), A0def = 0;
    if (fam == R500VS_FAMILY_R3XX && v->n > R300VS_MAX_INST)
        complain("more than 256 instructions on the R300 family", 0);
    for (pc = 0; pc < v->n; pc++) {
        const uint32_t *w = v->w + 4 * pc;
        const int op = (int)(w[0] & 0x3Fu), math = (int)(w[0] >> 6 & 1u), macro = (int)(w[0] >> 7 & 1u);
        const int dtype = (int)(w[0] >> 8 & 15u), doff = (int)(w[0] >> 13 & 0x7Fu);
        const unsigned mask = w[0] >> 20 & 15u;
        const int sat = (int)(math ? w[0] >> 25 & 1u : w[0] >> 24 & 1u);
        float a[4], b[4], c[4], r[4] = { 0, 0, 0, 0 };
        float *d;
        if (fam == R500VS_FAMILY_R3XX) {        /* (the R300 and R400 families' PVS: Mesa's r3xx_vertprog.c) */
            if (w[0] >> 24 & 3u)
                complain("a saturate bit on the R300 family", pc);
            if ((w[1] | w[2] | w[3]) >> 3 & 1u)
                complain("an abs bit on the R300 family", pc);
            if ((!math && op > 14) || (math && op > 17) || (math && (op == R500VS_ME_SIN || op == R500VS_ME_COS)))
                complain("an opcode the R300 family hasn't", pc);
        }
        /* the source rules: no two different inputs, no two different constants (a relative one and another, or
         * two relative ones at different places; the same relative constant twice is one: Mesa's unused operands
         * copy source 0's register with its relative bit, and the X700 draws t55's ARL program so, 2026-12-08) */
        for (i = 1; i < 4; i++)
            for (j = i + 1; j < 4; j++) {
                const uint32_t x = w[i], y = w[j];
                if ((x & 3u) == (y & 3u) && ((x & 3u) == 1 || (x & 3u) == 2) &&
                    ((x >> 5 & 0xFFu) != (y >> 5 & 0xFFu) || (x >> 4 & 1u) != (y >> 4 & 1u)))
                    complain("two different inputs or constants", pc);
            }
        {
            /* (what each operand's components feed: a componentwise result's own component; a dot product every one;
             * DST's y from both, z from the first, w from the second; the math unit's x (LIGHT_COEFF: x, y and w;
             * POWER_FUNC: the first's x and the third's)) */
            unsigned n1 = mask, n2 = mask, n3 = mask;
            if (macro || (!math && op == R500VS_VE_MULTIPLY_ADD))
                ;
            else if (!math && op == R500VS_VE_DOT_PRODUCT)
                n1 = n2 = 15u, n3 = 0;
            else if (!math && op == R500VS_VE_DISTANCE_VECTOR)
                n1 = mask & 6u, n2 = mask & 10u, n3 = 0;
            else if (!math && op == R500VS_VE_FLT2FIX_DX)
                n1 = 1u, n2 = n3 = 0;
            else if (!math && (op == R500VS_VE_FRACTION))
                n2 = n3 = 0;
            else if (!math)
                n3 = 0;
            else if (op == R500VS_ME_LIGHT_COEFF_DX)
                n1 = 11u, n2 = n3 = 0;
            else if (op == R500VS_ME_POWER_FUNC_FF)
                n1 = 1u, n2 = 0, n3 = 1u;
            else
                n1 = 1u, n2 = n3 = 0;
            operand(w[1], a, pc, n1), operand(w[2], b, pc, n2), operand(w[3], c, pc, n3);
        }
        if (macro) {
            if (math || op != 0)
                complain("a macro other than 2CLK_MADD", pc);
            pir_eval(PIR_MAD, a, b, c, r);
        } else if (!math) {
            switch (op) {
            case R500VS_VE_ADD: pir_eval(PIR_ADD, a, b, b, r); break;
            case R500VS_VE_MULTIPLY: pir_eval(PIR_MUL, a, b, b, r); break;
            case R500VS_VE_MULTIPLY_ADD:
                if ((w[1] & 3u) == 0 && (w[2] & 3u) == 0 && (w[3] & 3u) == 0 &&
                    (w[1] >> 5 & 0xFFu) != (w[2] >> 5 & 0xFFu) && (w[1] >> 5 & 0xFFu) != (w[3] >> 5 & 0xFFu) &&
                    (w[2] >> 5 & 0xFFu) != (w[3] >> 5 & 0xFFu))
                    complain("a plain MAD of three different temps", pc);
                pir_eval(PIR_MAD, a, b, c, r);
                break;
            case R500VS_VE_DOT_PRODUCT: pir_eval(PIR_DP4, a, b, b, r); break;
            case R500VS_VE_DISTANCE_VECTOR: pir_eval(PIR_DST, a, b, b, r); break;
            case R500VS_VE_FRACTION: pir_eval(PIR_FRC, a, a, a, r); break;
            case R500VS_VE_MAXIMUM: pir_eval(PIR_MAX, a, b, b, r); break;
            case R500VS_VE_MINIMUM: pir_eval(PIR_MIN, a, b, b, r); break;
            case R500VS_VE_SET_GREATER_THAN_EQUAL: pir_eval(PIR_SGE, a, b, b, r); break;
            case R500VS_VE_SET_LESS_THAN: pir_eval(PIR_SLT, a, b, b, r); break;
            case R500VS_VE_FLT2FIX_DX:
                if (dtype != 1)
                    complain("FLT2FIX not to A0", pc);
                A0 = (int)floorf(a[0]), A0def = 1;
                continue;
            default: complain("an unknown vector opcode", pc); continue;
            }
        } else {
            const float x = a[0];
            float l[4];
            switch (op) {
            case R500VS_ME_RECIP_DX: r[0] = 1.0f / x; break;
            case R500VS_ME_RECIP_SQRT_DX: r[0] = 1.0f / sqrtf(fabsf(x)); break;
            case R500VS_ME_EXP_BASE2_FULL_DX: r[0] = powf(2.0f, x); break;
            case R500VS_ME_LOG_BASE2_FULL_DX: r[0] = logf(fabsf(x)) * 1.44269504088896341f; break;
            case R500VS_ME_EXP_BASE2_DX: pir_eval(PIR_EXP, a, a, a, r); break;
            case R500VS_ME_LOG_BASE2_DX: pir_eval(PIR_LOG, a, a, a, r); break;
            case R500VS_ME_POWER_FUNC_FF: r[0] = powf(2.0f, c[0] * logf(x) * 1.44269504088896341f); break;
            case R500VS_ME_LIGHT_COEFF_DX:   /* (Mesa's operand 1: x, the exponent, 0, y) */
                l[0] = a[0], l[1] = a[3], l[2] = 0, l[3] = a[1];
                pir_eval(PIR_LIT, l, l, l, r);
                break;
            case R500VS_ME_SIN: case R500VS_ME_COS:
                if (fabsf(x) > 3.14159265f * 1.0001f)
                    complain("SIN or COS past [-pi, pi]", pc);
                r[0] = op == R500VS_ME_SIN ? sinf(x) : cosf(x);
                break;
            default: complain("an unknown math opcode", pc); continue;
            }
            if (op != R500VS_ME_EXP_BASE2_DX && op != R500VS_ME_LOG_BASE2_DX && op != R500VS_ME_LIGHT_COEFF_DX)
                r[1] = r[2] = r[3] = r[0];
        }
        if (sat)
            for (i = 0; i < 4; i++)
                r[i] = r[i] < 0 ? 0.0f : r[i] > 1 ? 1.0f : r[i];
        if (dtype == 0) {
            if (doff >= 32) {
                complain("a temp out of range", pc);
                continue;
            }
            d = R[doff], Rdef[doff] |= mask;
        } else if (dtype == 2) {
            if (doff >= 16) {
                complain("an output out of range", pc);
                continue;
            }
            d = O[doff];
        } else {
            complain("a destination of another kind", pc);
            continue;
        }
        for (i = 0; i < 4; i++)
            if (mask >> i & 1u)
                d[i] = r[i];
    }
    return bad == 0;
}

static int compared, programs, refused, refused_trig;
static int in_map[PIR_VI_COUNT], out_map[PIR_VO_COUNT];

static int close(float got, float want)
{
    /* (infinities and NaNs alike: a random program's RSQ of 0 met by FLR or a product by 0, whose results at
     * infinity are no card's promise; and anything against a NaN, which a clamp by MAX and MIN (the R300 family's
     * saturate) makes 0 where the saturate bit keeps it) */
    return got == want || fabsf(got - want) <= 2e-4f * (1.0f + fabsf(want)) || (!isfinite(got) && !isfinite(want)) ||
           isnan(want);
}

static int compare(const pir_prog *p, const float (*k)[4], const char *what)
{
    static r500_vs v;
    float in[PIR_VI_COUNT][4], out[PIR_VO_COUNT][4];
    pir_env e;
    int i, c, ok = 1, vtx, base = 5;
    if (r500_vs_compile_family(p, in_map, out_map, base, fam, &v) < 0) {
        if (fam == R500VS_FAMILY_R3XX && v.error &&
            (!strcmp(v.error, "too many instructions") || !strcmp(v.error, "SIN or COS on the R300 family"))) {
            refused++;                  /* (the CPU draws it) */
            refused_trig += v.error[0] == 'S';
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
        C[v.kconst][0] = 0.159154943f, C[v.kconst][1] = 0.5f, C[v.kconst][2] = 6.28318531f, C[v.kconst][3] = -3.14159265f;
    for (vtx = 0; vtx < 8; vtx++) {
        memset(in, 0, sizeof in), memset(out, 0, sizeof out), memset(O, 0, sizeof O);
        for (i = 0; i < 16; i++)
            for (c = 0; c < 4; c++)
                in[i][c] = IN[i][c] = rr(-2, 2);
        memset(&e, 0, sizeof e);
        e.in = (const float (*)[4])in, e.out = out, e.k = k;
        pir_run(p, &e);
        bad = 0;
        if (!run_pvs(&v))
            ok = 0;
        for (i = 0; i < PIR_VO_COUNT; i++) {
            if (!(p->outputs >> i & 1u) || out_map[i] < 0)
                continue;
            if (!(v.outputs >> out_map[i] & 1u))
                ok = 0, fprintf(stderr, "%s: output %d not written\n", what, i);
            for (c = 0; c < 4; c++)
                if (!close(O[out_map[i]][c], out[i][c])) {
                    if (ok)
                        fprintf(stderr, "%s: output %d.%d %g, want %g\n", what, i, c, O[out_map[i]][c], out[i][c]);
                    ok = 0;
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
                fprintf(stderr, ", %s%d.%04x/n%x", fn[q->s[j].file], q->s[j].index, q->s[j].swz, q->s[j].neg);
            fprintf(stderr, "\n");
        }
    }
    return ok;
}

/* t55's vertex programs (DOS-GL's parser), their inputs on streams in input order as the R300 back end's
 * tnl_prog_draw maps them, the outputs where the fixed function's fragments read them */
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
    "!!ARBvp1.0\nDP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\n"
    "DP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n"
    "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\n"
    "DP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\n"
    "MUL result.texcoord[0], vertex.texcoord[0], {3, 2, 1, 1};\nMOV result.color, vertex.color;\nTEMP f;\n"
    "DP4 f.x, state.matrix.modelview.row[2], vertex.position;\nMUL result.fogcoord.x, f.x, -1;\nEND\n",
};

static void conf_vps(void)
{
    static dgl_arbprog ap;
    static r500_vs v;
    int i, j, c, vtx, imap[PIR_VI_COUNT], omap[PIR_VO_COUNT], ni;
    for (i = 0; i < (int)(sizeof conf_vp / sizeof conf_vp[0]); i++) {
        float in[PIR_VI_COUNT][4], out[PIR_VO_COUNT][4];
        float k[64][4];
        pir_env e;
        int ok = 1;
        CHECK(dgl_arb_parse(PIR_VERTEX, conf_vp[i], (int)strlen(conf_vp[i]), 0, &ap) == 0);
        for (ni = 0, j = 0; j < PIR_VI_COUNT; j++)
            imap[j] = ap.prog.inputs >> j & 1u ? ni++ : -1;
        for (j = 0; j < PIR_VO_COUNT; j++)
            omap[j] = -1;
        omap[PIR_VO_HPOS] = 0, omap[PIR_VO_COL0] = 1, omap[PIR_VO_TEX0] = 2, omap[PIR_VO_FOGC] = 3;
        if (r500_vs_compile_family(&ap.prog, imap, omap, 0, R500VS_FAMILY_R3XX, &v) != 0) {
            fprintf(stderr, "t55 program %d: no compile: %s\n", i, v.error);
            unit_failures++;
            continue;
        }
        fam = R500VS_FAMILY_R3XX;
        for (j = 0; j < ap.tab.n && j < 64; j++)
            for (c = 0; c < 4; c++)
                k[j][c] = ap.tab.src[j].kind == DGL_PK_LITERAL ? ap.tab.v[j][c] : rr(-2, 2);
        for (j = 0; j < ap.tab.n && j < 64; j++)
            memcpy(C[j], k[j], sizeof k[j]);
        for (vtx = 0; vtx < 8; vtx++) {
            memset(in, 0, sizeof in), memset(out, 0, sizeof out), memset(O, 0, sizeof O), memset(IN, 0, sizeof IN);
            for (j = 0; j < PIR_VI_COUNT; j++)
                for (c = 0; c < 4; c++)
                    in[j][c] = rr(-2, 2);
            in[PIR_VI_GENERIC0 + 5][0] = (float)(vtx & 3) + 0.3f;     /* (the palette index: 0..3) */
            for (j = 0; j < PIR_VI_COUNT; j++)
                if (imap[j] >= 0)
                    memcpy(IN[imap[j]], in[j], sizeof IN[0]);
            memset(&e, 0, sizeof e);
            e.in = (const float (*)[4])in, e.out = out, e.k = (const float (*)[4])k;
            pir_run(&ap.prog, &e);
            bad = 0;
            if (!run_pvs(&v))
                ok = 0;
            for (j = 0; j < PIR_VO_COUNT; j++)
                if ((ap.prog.outputs >> j & 1u) && omap[j] >= 0)
                    for (c = 0; c < 4; c++)
                        if ((j != PIR_VO_FOGC || c == 0) && !close(O[omap[j]][c], out[j][c])) {
                            if (ok)
                                fprintf(stderr, "t55 program %d: output %d.%d %g, want %g\n", i, j, c, O[omap[j]][c],
                                        out[j][c]);
                            ok = 0;
                        }
        }
        fprintf(stderr, "t55 program %d: %d PVS instructions, %d inputs, %s\n", i, v.n, ni, ok ? "as pir_run" : "WRONG");
        if (!ok)
            unit_failures++;
    }
}

void unit_run(void)
{
    static pir_prog p;
    static dgl_ptable t;
    float k[16][4];
    int s, i, lo, hi, prog;
    char what[64];
    for (i = 0; i < PIR_VI_COUNT; i++)
        in_map[i] = i < 16 ? i : -1;
    for (i = 0; i < PIR_VO_COUNT; i++)          /* (the clip distances: the VAP's planes, not the program's) */
        out_map[i] = i < PIR_VO_CLIP0 ? i : -1;
    conf_vps();
    for (fam = R500VS_FAMILY_R5XX; fam >= R500VS_FAMILY_R3XX; fam--) {
        int ff_refused;
        programs = compared = refused = refused_trig = 0;
        rng = 999u;
        for (s = 0; s < 300; s++) {
            dgl_ffv_key key;
            rand_state();
            dgl_ffv_key_make(&key);
            CHECK(dgl_ffv_build(&key, &p, &t) == 0);
            dgl_ptable_update(&t, &lo, &hi);
            snprintf(what, sizeof what, "%s fixed-function state %d", fam ? "R500" : "R300", s);
            if (!compare(&p, (const float (*)[4])t.v, what))
                break;
        }
        ff_refused = refused;
        rng = 31337u;
        for (prog = 0; prog < 400; prog++) {
            rand_vprog(&p, k);
            snprintf(what, sizeof what, "%s random program %d", fam ? "R500" : "R300", prog);
            if (!compare(&p, (const float (*)[4])k, what))
                break;
        }
        fprintf(stderr, "%s: %d programs, %d vertices compared; refused %d fixed-function states, %d random programs "
                "(%d for SIN or COS)\n", fam ? "R500" : "R300/R400", programs, compared, ff_refused, refused - ff_refused,
                refused_trig);
        if (fam == R500VS_FAMILY_R5XX)
            CHECK(programs >= 700 && refused == 0);
        else
            CHECK(programs + refused == 700 && ff_refused <= 30);     /* (the long states only: 8 lights and more) */
    }
}
