/* t81: GL_ARB_fragment_program_shadow: SHADOW2D lookups in fragment programs, the texture's compare applied (the R300
 * family's texture units have none: r300fp.c compares in the program). A 16x16 DEPTH_COMPONENT24 texture, its depth
 * (x + 0.5) / 16 across, a notch at 0.95 along the top rows' left quarter and 1.0 along the bottom row's right
 * quarter, sampled NEAREST; one frame (t81_0):
 *   - row 1: the eight compare functions through TEX result.color, r 0.5;
 *   - row 2: the three depth modes with LEQUAL (the program shows .xwzy: red the colour's r, green its alpha), TXP
 *     with q 2 (GEQUAL), TXB (GREATER), the lookup into the temp holding its own coordinates (LESS);
 *   - row 3: r 1.5 held to 1 (LEQUAL and EQUAL pass on the 1.0 texels alone, NOTEQUAL elsewhere), r -0.5 held to 0
 *     (LESS passes everywhere), Echoes' four-tap soft compare (its own program: partial writes a.x .. a.w, averaged),
 *     a compared unit beside a colour unit in one program;
 *   - row 4: the fixed function's compare under an ARB vertex program (the R300 family draws that through its
 *     fragment compiler too), LEQUAL and GL_ALPHA mode; skipped without GL_ARB_vertex_program.
 * Checks: every program loads, each under the native limits. Skipped without the extensions. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct_tex.h"
#include <GL/glext.h>
#include <string.h>

#define D 16
static float depth[D * D];
static int load_errors, over_limits;

static GLuint load(GLenum target, const char *s)
{
    GLuint p;
    GLint pos = -1, under = 1;
    glGenProgramsARB(1, &p);
    glBindProgramARB(target, p);
    glProgramStringARB(target, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(s), s);
    glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &pos);
    if (glGetError() != GL_NO_ERROR || pos != -1) {
        ct_log("program error at %d: %s", (int)pos, (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
        load_errors++;
    }
    glGetProgramivARB(target, GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB, &under);
    if (!under) {
        ct_log("program over the native limits: %.40s", s + 12);
        over_limits++;
    }
    return p;
}

#define HEAD "!!ARBfp1.0\nOPTION ARB_fragment_program_shadow;\n"
static const char fp_cmp[] = HEAD "TEX result.color, fragment.texcoord[0], texture[0], SHADOW2D;\nEND\n";
static const char fp_modes[] = HEAD "TEMP t;\nTEX t, fragment.texcoord[0], texture[0], SHADOW2D;\n"
                                    "MOV result.color, t.xwzy;\nEND\n";
static const char fp_txp[] = HEAD "TXP result.color, fragment.texcoord[0], texture[0], SHADOW2D;\nEND\n";
static const char fp_txb[] = HEAD "TXB result.color, fragment.texcoord[0], texture[0], SHADOW2D;\nEND\n";
static const char fp_alias[] = HEAD "TEMP t;\nMOV t, fragment.texcoord[0];\nTEX t, t, texture[0], SHADOW2D;\n"
                                    "MAD result.color, t, {0.8, 0.7, 0.6, 1}, {0.1, 0.2, 0.3, 0};\nEND\n";
/* (Echoes of the Void's receive pass, render/shadowmap.c's soft_src, as it is) */
static const char fp_soft[] = HEAD
    "PARAM o = program.local[0];\n"
    "PARAM k = program.local[1];\n"
    "TEMP t, a, s;\n"
    "ADD t, fragment.texcoord[0], o.xxzz;\n"
    "TEX a.x, t, texture[0], SHADOW2D;\n"
    "ADD t, fragment.texcoord[0], o.yxzz;\n"
    "TEX a.y, t, texture[0], SHADOW2D;\n"
    "ADD t, fragment.texcoord[0], o.xyzz;\n"
    "TEX a.z, t, texture[0], SHADOW2D;\n"
    "ADD t, fragment.texcoord[0], o.yyzz;\n"
    "TEX a.w, t, texture[0], SHADOW2D;\n"
    "DP4 s.x, a, {0.25, 0.25, 0.25, 0.25};\n"
    "MAD result.color, s.xxxx, k.xxxx, k.yyyy;\n"
    "END\n";
static const char fp_two[] = HEAD "TEMP a, b;\nTEX a, fragment.texcoord[0], texture[0], SHADOW2D;\n"
                                  "TEX b, fragment.texcoord[1], texture[1], 2D;\n"
                                  "MAD result.color, a, b, {0, 0, 0.25, 0};\nEND\n";
static const char vp_pass[] = "!!ARBvp1.0\nOPTION ARB_position_invariant;\n"
                              "MOV result.texcoord[0], vertex.texcoord[0];\nMOV result.color, vertex.color;\nEND\n";

/* A panel: x, y, w, h in the window; s, t 0..1 across it; r (and q: the coordinates times q, for TXP) */
static void quad(float x, float y, float w, float h, float r, float q)
{
    glBegin(GL_QUADS);
    glTexCoord4f(0, 0, r * q, q); glMultiTexCoord2fARB(GL_TEXTURE1_ARB, 0, 0); glVertex2f(x, y);
    glTexCoord4f(q, 0, r * q, q); glMultiTexCoord2fARB(GL_TEXTURE1_ARB, 2, 0); glVertex2f(x + w, y);
    glTexCoord4f(q, q, r * q, q); glMultiTexCoord2fARB(GL_TEXTURE1_ARB, 2, 2); glVertex2f(x + w, y + h);
    glTexCoord4f(0, q, r * q, q); glMultiTexCoord2fARB(GL_TEXTURE1_ARB, 0, 2); glVertex2f(x, y + h);
    glEnd();
}

static void func(GLenum f)
{
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC_ARB, (GLint)f);
}

void ct_run(void)
{
    static const GLenum funcs[8] = { GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL,
                                     GL_ALWAYS };
    static const GLenum modes[3] = { GL_LUMINANCE, GL_INTENSITY, GL_ALPHA };
    GLuint t, tc, p_cmp, p_modes, p_txp, p_txb, p_alias, p_soft, p_two, p_vp = 0;
    int x, y, i, vp;
    if (!ct_has("GL_ARB_fragment_program") || !ct_has("GL_ARB_fragment_program_shadow") ||
        !ct_has("GL_ARB_depth_texture") || !ct_has("GL_ARB_shadow") || !ct_has("GL_EXT_shadow_funcs")) {
        ct_log("CT-SKIP no GL_ARB_fragment_program_shadow (or its depth textures and compare)");
        return;
    }
    vp = ct_has("GL_ARB_vertex_program");
    for (y = 0; y < D; y++)
        for (x = 0; x < D; x++)
            depth[y * D + x] = y >= D - 3 && x < D / 4 ? 0.95f : y == 0 && x >= 3 * D / 4 ? 1.0f : (x + 0.5f) / D;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.2f, 0.2f, 0.4f, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    glActiveTextureARB(GL_TEXTURE1_ARB);        /* (unit 1: a colour checker, for the two-unit program) */
    tc = ct_texture(64, 64, 8, 0, GL_NEAREST, GL_REPEAT);
    glActiveTextureARB(GL_TEXTURE0_ARB);
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, D, D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_LUMINANCE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE_ARB, GL_COMPARE_R_TO_TEXTURE_ARB);

    p_cmp = load(GL_FRAGMENT_PROGRAM_ARB, fp_cmp), p_modes = load(GL_FRAGMENT_PROGRAM_ARB, fp_modes);
    p_txp = load(GL_FRAGMENT_PROGRAM_ARB, fp_txp), p_txb = load(GL_FRAGMENT_PROGRAM_ARB, fp_txb);
    p_alias = load(GL_FRAGMENT_PROGRAM_ARB, fp_alias), p_soft = load(GL_FRAGMENT_PROGRAM_ARB, fp_soft);
    p_two = load(GL_FRAGMENT_PROGRAM_ARB, fp_two);
    glEnable(GL_FRAGMENT_PROGRAM_ARB);

    /* Row 1: the eight functions, r 0.5 */
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p_cmp);
    for (i = 0; i < 8; i++) {
        func(funcs[i]);
        quad(8 + i * 79.0f, 380, 72, 90, 0.5f, 1);
    }

    /* Row 2: the modes (LEQUAL), TXP (GEQUAL), TXB (GREATER), the coordinates' own temp (LESS) */
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p_modes);
    func(GL_LEQUAL);
    for (i = 0; i < 3; i++) {
        glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, (GLint)modes[i]);
        quad(8 + i * 105.0f, 280, 96, 90, 0.5f, 1);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_LUMINANCE);
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p_txp);
    func(GL_GEQUAL);
    quad(323, 280, 96, 90, 0.5f, 2);
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p_txb);
    func(GL_GREATER);
    quad(428, 280, 96, 90, 0.5f, 1);
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p_alias);
    func(GL_LESS);
    quad(533, 280, 96, 90, 0.5f, 1);

    /* Row 3: r held to 0..1; Echoes' soft compare; a compared unit and a colour unit */
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p_cmp);
    func(GL_LEQUAL);
    quad(8, 180, 72, 90, 1.5f, 1);
    func(GL_EQUAL);
    quad(87, 180, 72, 90, 1.5f, 1);
    func(GL_NOTEQUAL);
    quad(166, 180, 72, 90, 1.5f, 1);
    func(GL_LESS);
    quad(245, 180, 72, 90, -0.5f, 1);
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p_soft);
    glProgramLocalParameter4fARB(GL_FRAGMENT_PROGRAM_ARB, 0, -0.75f / D, 0.75f / D, 0, 0);
    glProgramLocalParameter4fARB(GL_FRAGMENT_PROGRAM_ARB, 1, 0.8f, 0.1f, 0, 0);
    func(GL_LEQUAL);
    quad(324, 180, 150, 90, 0.5f, 1);
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p_two);
    func(GL_GEQUAL);
    glActiveTextureARB(GL_TEXTURE1_ARB);
    glBindTexture(GL_TEXTURE_2D, tc);
    glActiveTextureARB(GL_TEXTURE0_ARB);
    quad(482, 180, 150, 90, 0.5f, 1);
    glDisable(GL_FRAGMENT_PROGRAM_ARB);

    /* Row 4: the fixed function's compare under a vertex program (GL_MODULATE, a colour; then GL_ALPHA blended) */
    if (vp) {
        p_vp = load(GL_VERTEX_PROGRAM_ARB, vp_pass);
        glEnable(GL_VERTEX_PROGRAM_ARB);
        glEnable(GL_TEXTURE_2D);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        func(GL_LEQUAL);
        glColor3f(0.9f, 0.7f, 0.3f);
        quad(8, 60, 200, 100, 0.5f, 1);
        glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_ALPHA);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glColor3f(0.3f, 0.9f, 0.5f);
        quad(220, 60, 200, 100, 0.5f, 1);
        glDisable(GL_BLEND);
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_VERTEX_PROGRAM_ARB);
    }
    ct_frame("t81_0");
    ct_check("programs", load_errors == 0 && over_limits == 0, "%d load errors, %d over the native limits%s",
             load_errors, over_limits, vp ? "" : " (no vertex program)");
    (void)p_vp;
}
