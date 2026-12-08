/* test_progparse.c - the ARB program parser (gl/src/gl/progparse.c, D7 and D8): programs parsed, their parameters'
 * sources checked, then run by pir's interpreter on chosen inputs and constants; errors with their positions; and a
 * fuzz: valid programs mutated or cut must parse or fail cleanly, the position inside the text. */
#include "unit.h"
#include "../../src/gl/progparse.h"
#include <stdlib.h>
#include <string.h>

static dgl_arbprog ap;

static int parse(int kind, const char *s) { return dgl_arb_parse(kind, s, (int)strlen(s), 1, &ap); }

static float in_[PIR_VI_COUNT][4], out_[PIR_VO_COUNT][4];

static void sample(pir_env *e, int unit, int target, int op, const float c[4], float out[4])
{
    (void)e, (void)target, (void)op;
    out[0] = c[0] + (float)unit, out[1] = c[1], out[2] = 0.25f, out[3] = 0.5f;   /* (a recognisable texel) */
}

static int run(void)
{
    pir_env e;
    memset(&e, 0, sizeof e);
    memset(out_, 0, sizeof out_);
    e.in = (const float (*)[4])in_, e.out = out_, e.k = (const float (*)[4])ap.tab.v, e.sample = sample;
    if (pir_run(&ap.prog, &e) != 0)
        return -1;
    return e.killed;
}

static int near(float a, float b) { return a - b < 1e-4f && b - a < 1e-4f; }
static int vec(const float *v, float x, float y, float z, float w)
{
    return near(v[0], x) && near(v[1], y) && near(v[2], z) && near(v[3], w);
}

static void set_k(int i, float x, float y, float z, float w)
{
    ap.tab.v[i][0] = x, ap.tab.v[i][1] = y, ap.tab.v[i][2] = z, ap.tab.v[i][3] = w;
}

static const char *const vp1 =
    "!!ARBvp1.0\n"
    "# a comment\n"
    "ATTRIB pos = vertex.position;\n"
    "PARAM mvp[4] = { state.matrix.mvp };\n"
    "PARAM scale = {2, 3, 4};\n"
    "TEMP r0, r1;\n"
    "OUTPUT oc = result.color.back.secondary;\n"
    "DP4 result.position.x, mvp[0], pos;\n"
    "DP4 result.position.y, mvp[1], pos;\n"
    "DP4 result.position.z, mvp[2], pos;\n"
    "DP4 result.position.w, mvp[3], pos;\n"
    "MUL r0, pos, scale;\n"
    "MOV result.texcoord[1], r0.zyxw;\n"
    "MAD r1, -pos.x, 2.0, {1, 1, 1, 1};\n"
    "MOV oc, r1;\n"
    "MOV result.color, vertex.color;\n"
    "END\n";

static const char *const vp_arl =
    "!!ARBvp1.0\n"
    "PARAM arr[] = { {1,0,0,0}, {0,2,0,0}, {0,0,3,0} };\n"
    "ADDRESS a0;\n"
    "ARL a0.x, vertex.attrib[1].x;\n"
    "MOV result.position, arr[a0.x + 1];\n"
    "MOV result.texcoord, arr[a0.x - 1];\n"
    "SWZ result.color, vertex.attrib[2], -x, 0, 1, w;\n"
    "END";

static const char *const fp1 =
    "!!ARBfp1.0\n"
    "OPTION ARB_fog_linear;\n"
    "PARAM half = 0.5;\n"
    "TEMP t, u;\n"
    "TEX t, fragment.texcoord[0], texture[2], 2D;\n"
    "MUL_SAT u, t, fragment.color;\n"
    "KIL t.x;\n"
    "ADD u.w, u.w, half;\n"
    "MOV result.color, u;\n"
    "END\n";

static const char *const vp_inv =
    "!!ARBvp1.0 OPTION ARB_position_invariant;\n"
    "PARAM l = state.light[2].diffuse; PARAM env[2] = { program.env[3..4] };\n"
    "MUL result.color, l, env[1];\n"
    "MOV result.pointsize, state.point.size;\n"
    "END";

static void check_valid(void)
{
    int i, k;
    /* vp1: the matrix's rows contiguous, the literal, the swizzles and negation, the outputs */
    CHECK(parse(PIR_VERTEX, vp1) == 0);
    if (ap.error_pos >= 0)
        printf("vp1: %s at %d\n", ap.error, ap.error_pos);
    for (i = 0; i < 4; i++)
        CHECK(ap.tab.src[i].kind == DGL_PK_MATRIX && ap.tab.src[i].a == DGL_PM_MVP && ap.tab.src[i].c == i);
    CHECK(ap.n_temps == 2 && ap.n_attribs == 2);
    CHECK(ap.prog.outputs == ((1u << PIR_VO_HPOS) | (1u << (PIR_VO_TEX0 + 1)) | (1u << PIR_VO_BCOL1) |
                              (1u << PIR_VO_COL0)));
    for (i = 0; i < 4; i++)                                     /* (the identity for the MVP) */
        for (k = 0; k < 4; k++)
            ap.tab.v[i][k] = i == k ? 1.0f : 0.0f;
    in_[PIR_VI_POS][0] = 1, in_[PIR_VI_POS][1] = 2, in_[PIR_VI_POS][2] = 3, in_[PIR_VI_POS][3] = 1;
    in_[PIR_VI_COL0][0] = 0.1f, in_[PIR_VI_COL0][1] = 0.2f, in_[PIR_VI_COL0][2] = 0.3f, in_[PIR_VI_COL0][3] = 0.4f;
    CHECK(run() == 0);
    CHECK(vec(out_[PIR_VO_HPOS], 1, 2, 3, 1));
    CHECK(vec(out_[PIR_VO_TEX0 + 1], 12, 6, 2, 1));             /* (pos * (2,3,4,1), .zyxw) */
    CHECK(vec(out_[PIR_VO_BCOL1], -1, -1, -1, -1));             /* (-1 * 2 + 1) */
    CHECK(vec(out_[PIR_VO_COL0], 0.1f, 0.2f, 0.3f, 0.4f));

    /* relative addressing; generic attributes; SWZ */
    CHECK(parse(PIR_VERTEX, vp_arl) == 0);
    if (ap.error_pos >= 0)
        printf("vp_arl: %s at %d\n", ap.error, ap.error_pos);
    CHECK(ap.prog.uses_addr && ap.n_addr == 1 && ap.tab.n == 3);
    in_[PIR_VI_GENERIC0 + 1][0] = 1.7f;                         /* (ARL floors: 1) */
    in_[PIR_VI_GENERIC0 + 2][0] = 5, in_[PIR_VI_GENERIC0 + 2][3] = 7;
    CHECK(run() == 0);
    CHECK(vec(out_[PIR_VO_HPOS], 0, 0, 3, 0));
    CHECK(vec(out_[PIR_VO_TEX0], 1, 0, 0, 0));
    CHECK(vec(out_[PIR_VO_COL0], -5, 0, 1, 7));

    /* a fragment program: TEX's unit, _SAT, KIL, the fog option's blend */
    CHECK(parse(PIR_FRAGMENT, fp1) == 0);
    if (ap.error_pos >= 0)
        printf("fp1: %s at %d\n", ap.error, ap.error_pos);
    CHECK(ap.fog == 0x2601 && ap.units_used == 4u && ap.n_tex == 1 && ap.n_indirections == 1);
    for (i = 0; i < ap.tab.n; i++) {
        if (ap.tab.src[i].kind == DGL_PK_FOG && ap.tab.src[i].a == 1)
            set_k(i, 0, 10, 20, 0.1f);                          /* (start 10, end 20, 1/(end-start)) */
        if (ap.tab.src[i].kind == DGL_PK_FOG && ap.tab.src[i].a == 0)
            set_k(i, 1, 1, 1, 1);                               /* (white fog) */
    }
    in_[PIR_FI_TEX0][0] = -1.5f, in_[PIR_FI_TEX0][1] = 0.5f;    /* (the texel's x: -1.5 + unit 2 = 0.5) */
    in_[PIR_FI_COL0][0] = in_[PIR_FI_COL0][1] = in_[PIR_FI_COL0][2] = in_[PIR_FI_COL0][3] = 1;
    in_[PIR_FI_FOGC][0] = 15;                                   /* (halfway: f = 0.5) */
    CHECK(run() == 0);
    CHECK(vec(out_[PIR_FO_COLOR], 0.75f, 0.75f, 0.625f, 1.0f)); /* (0.5 t + 0.5 white; alpha 0.5 + 0.5) */
    in_[PIR_FI_TEX0][0] = -3.0f;                                /* (the texel's x -1: killed) */
    CHECK(run() == 1);

    /* position-invariant: the MVP appended; state and program.env bindings */
    CHECK(parse(PIR_VERTEX, vp_inv) == 0);
    if (ap.error_pos >= 0)
        printf("vp_inv: %s at %d\n", ap.error, ap.error_pos);
    CHECK(ap.position_invariant && (ap.prog.outputs >> PIR_VO_HPOS & 1u) && (ap.prog.outputs >> PIR_VO_PSIZ & 1u));
    for (i = k = 0; i < ap.tab.n; i++) {
        if (ap.tab.src[i].kind == DGL_PK_PROG_ENV && ap.tab.src[i].a == 0 && ap.tab.src[i].b == 4) {
            k++;
            CHECK(i > 0 && ap.tab.src[i - 1].kind == DGL_PK_PROG_ENV && ap.tab.src[i - 1].b == 3);
        }
        if (ap.tab.src[i].kind == DGL_PK_LIGHT) {
            k++;
            CHECK(ap.tab.src[i].a == 2 && ap.tab.src[i].b == 1);
        }
        if (ap.tab.src[i].kind == DGL_PK_POINT)
            k++;
    }
    CHECK(k == 3);
}

static void check_error(int kind, const char *s, const char *at)
{
    const char *p = at[0] ? strstr(s, at) : s + strlen(s);     /* ("": at the end) */
    CHECK(parse(kind, s) == -1);
    CHECK(p && ap.error_pos == (int)(p - s));
    if (!p || ap.error_pos != (int)(p - s))
        printf("  expected the error at \"%s\": got %d (%s)\n", at, ap.error_pos, ap.error);
}

static void check_errors(void)
{
    check_error(PIR_VERTEX, "!!ARBfp1.0\nEND", "!!ARBfp1.0");
    check_error(PIR_VERTEX, "!!ARBvp1.0\nFOO r0, r1;\nEND", "FOO");
    check_error(PIR_VERTEX, "!!ARBvp1.0\nMOV result.position, r9;\nEND", "r9");
    check_error(PIR_VERTEX, "!!ARBvp1.0\nTEMP r0;\nRCP r0, r0;\nEND", ";\nEND");
    check_error(PIR_VERTEX, "!!ARBvp1.0 OPTION ARB_position_invariant;\nMOV result.position, vertex.position;\nEND",
                ", vertex.position");
    check_error(PIR_VERTEX, "!!ARBvp1.0\nMOV result.texcoord[9], vertex.position;\nEND", "9]");
    check_error(PIR_VERTEX, "!!ARBvp1.0\nTEMP r0;\nMOV r0.yx, vertex.position;\nEND", "yx");
    check_error(PIR_FRAGMENT, "!!ARBfp1.0\nKIL fragment.color;\nTEX result.color, fragment.texcoord, texture, 4D;\nEND",
                "4D");
    check_error(PIR_FRAGMENT, "!!ARBfp1.0\nARL a0.x, fragment.color.x;\nEND", "ARL");
    check_error(PIR_VERTEX, "!!ARBvp1.0\nMOV result.position, vertex.position;\n", "");
    check_error(PIR_VERTEX, "!!ARBvp1.0\nPARAM p[2] = { 1, 2, 3 };\nEND", ";\nEND");
}

/* Mutations of valid programs: parse or fail, never crash; a failure's position within the text */
static void fuzz(void)
{
    static const char *const base[] = { NULL, NULL, NULL, NULL };
    static char buf[2048];
    const char *b[4];
    int i, n, kinds[4] = { PIR_VERTEX, PIR_VERTEX, PIR_FRAGMENT, PIR_VERTEX };
    (void)base;
    b[0] = vp1, b[1] = vp_arl, b[2] = fp1, b[3] = vp_inv;
    srand(11);
    for (i = 0; i < 20000; i++) {
        const int w = rand() % 4, len = (int)strlen(b[w]), m = 1 + rand() % 4;
        int k, r;
        memcpy(buf, b[w], (size_t)len);
        n = len;
        for (k = 0; k < m; k++) {
            const int at = rand() % n;
            switch (rand() % 3) {
            case 0: buf[at] = (char)(32 + rand() % 95); break;                          /* (a character changed) */
            case 1: n = at; break;                                                      /* (cut short) */
            default: memmove(buf + at, buf + at + 1, (size_t)(n - at - 1)); n--; break; /* (one taken out) */
            }
            if (n < 1)
                n = 1;
        }
        r = dgl_arb_parse(kinds[w], buf, n, 1, &ap);
        CHECK(r == 0 || (r == -1 && ap.error_pos >= 0 && ap.error_pos <= n && ap.error[0]));
    }
}

void unit_run(void)
{
    check_valid();
    check_errors();
    fuzz();
}
