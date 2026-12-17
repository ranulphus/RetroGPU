/* t86: GL_DGL_texture_env_exact. Eleven texture environments, each drawn in a frame of its own over a background it
 * blends with (so the fragment's alpha shows too):
 *    0 MODULATE                         6 COMBINE MODULATE(TEXTURE, PRIMARY_COLOR's alpha)
 *    1 REPLACE of an RGB texture        7 unit 1 COMBINE INTERPOLATE(TEXTURE, PREVIOUS, PRIMARY_COLOR's alpha)
 *    2 REPLACE of an ALPHA texture        (GLOS Bench's boats)
 *    3 BLEND with a colour              8 COMBINE MODULATE(TEXTURE, CONSTANT)
 *    4 BLEND with black                 9 unit 1 COMBINE ADD_SIGNED(PREVIOUS, TEXTURE) x2
 *    5 ADD of an ALPHA texture         10 COMBINE SUBTRACT(TEXTURE, PRIMARY_COLOR)
 * (5 to 10 where there are two units and the combine.) Under DOS-GL the active unit's answer is asked once all is set:
 * where it is 1 the frame is drawn and compared with Mesa's like any other, so what DOS-GL says it draws exactly is
 * checked to be drawn so; where it is 0 the frame is left out (CT-SKIP-FRAME), the card's approximation not judged
 * here. The answers are logged, glGetTexEnvfv's checked against glGetTexEnviv's, a name of DOS-GL's own block that
 * isn't one still GL_INVALID_ENUM, and two renderers' answers checked as known: the software renderer's all 1, the
 * G400 family's 0 for INTERPOLATE, CONSTANT and BLEND with a colour (combine.c) and REPLACE of an RGB or alpha texture
 * alone (TEXCTL's replace: the texel's alpha, an alpha texture's white), 1 for MODULATE by PRIMARY_COLOR's alpha,
 * ADD_SIGNED x2 and SUBTRACT. Mesa (the reference) has no such extension: it draws every frame. */
#include "ct_mtex.h"
#include <string.h>

#ifndef GL_COMBINE_ARB
#define GL_COMBINE_ARB        0x8570
#define GL_COMBINE_RGB_ARB    0x8571
#define GL_COMBINE_ALPHA_ARB  0x8572
#define GL_RGB_SCALE_ARB      0x8573
#define GL_ADD_SIGNED_ARB     0x8574
#define GL_INTERPOLATE_ARB    0x8575
#define GL_CONSTANT_ARB       0x8576
#define GL_PRIMARY_COLOR_ARB  0x8577
#define GL_PREVIOUS_ARB       0x8578
#define GL_SUBTRACT_ARB       0x84E7
#define GL_SOURCE0_RGB_ARB    0x8580
#define GL_SOURCE1_RGB_ARB    0x8581
#define GL_SOURCE2_RGB_ARB    0x8582
#define GL_SOURCE0_ALPHA_ARB  0x8588
#define GL_SOURCE1_ALPHA_ARB  0x8589
#define GL_OPERAND0_RGB_ARB   0x8590
#define GL_OPERAND1_RGB_ARB   0x8591
#define GL_OPERAND2_RGB_ARB   0x8592
#define GL_OPERAND0_ALPHA_ARB 0x8598
#endif
#ifndef GL_ADD
#define GL_ADD 0x0104
#endif
#ifndef GL_DGL_TEXTURE_ENV_EXACT
#define GL_DGL_TEXTURE_ENV_EXACT 0x1DD00
#endif

enum { C_MOD, C_REPL_RGB, C_REPL_A, C_BLEND_K, C_BLEND_0, C_ADD_A, C_MOD_PA, C_INTERP_PA, C_CONST, C_SIGNED2, C_SUB,
       C_N };
/* (Frame names within DOS's 8.3: a frame is saved as NAME.PPM on the PC, so a longer name came back cut short,
 * t86_blend_k and t86_blend_0 both as T86_BLEN.PPM, and the check found its frame missing: Loop A, 2026-12-17.) */
static const char *const names[C_N] = { "t86_mod", "t86_rrgb", "t86_ra", "t86_bk", "t86_b0", "t86_adda", "t86_mpa",
                                        "t86_ipa", "t86_k", "t86_sg2", "t86_sub" };

static GLuint tex_rgba, tex_rgb, tex_a, tex_lm;
static int answers[C_N];                /* -1: not asked (Mesa, or no combine) */

static GLuint texture(GLint ifmt, GLenum fmt, int w, const unsigned char *px)
{
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, w, 0, fmt, GL_UNSIGNED_BYTE, px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    return t;
}

static void textures(void)
{
    static unsigned char rgb[32 * 32 * 3], a[32 * 32], lm[16 * 16 * 3];
    int i;
    tex_rgba = ct_texture(64, 64, 8, 2, GL_LINEAR, GL_REPEAT);         /* (alpha rising left to right) */
    for (i = 0; i < 32 * 32; i++) {
        int x = i % 32, y = i / 32;
        rgb[i * 3] = (unsigned char)(60 + x * 6);
        rgb[i * 3 + 1] = (unsigned char)(((x / 4 + y / 4) & 1) ? 210 : 70);
        rgb[i * 3 + 2] = (unsigned char)(50 + y * 6);
        a[i] = (unsigned char)(((x / 8 + y / 8) & 1) ? 230 : 40 + y * 4);
    }
    for (i = 0; i < 16 * 16; i++) {     /* (t25's lightmap: soft bands, dark to bright) */
        int x = i % 16, y = i / 16;
        lm[i * 3] = (unsigned char)(40 + x * 12);
        lm[i * 3 + 1] = (unsigned char)(60 + y * 10);
        lm[i * 3 + 2] = (unsigned char)(((x + y) / 4) & 1 ? 200 : 90);
    }
    tex_rgb = texture(GL_RGB, GL_RGB, 32, rgb);
    tex_a = texture(GL_ALPHA, GL_ALPHA, 32, a);
    tex_lm = texture(GL_RGB, GL_RGB, 16, lm);
}

/* The background: a gradient (untextured, unblended) the case's quad blends over */
static void background(void)
{
    glClearColor(0.1f, 0.1f, 0.12f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_BLEND);
    glBegin(GL_QUADS);
    glColor3f(0.1f, 0.2f, 0.6f); glVertex2f(0, 0);
    glColor3f(0.7f, 0.2f, 0.1f); glVertex2f(CT_W, 0);
    glColor3f(0.2f, 0.7f, 0.2f); glVertex2f(CT_W, CT_H);
    glColor3f(0.6f, 0.6f, 0.1f); glVertex2f(0, CT_H);
    glEnd();
}

static void combine(GLenum fn, GLenum s0, GLenum o0, GLenum s1, GLenum o1, GLenum s2, GLenum o2, float scale)
{
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE_ARB);
    glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB_ARB, (GLint)fn);
    glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_RGB_ARB, (GLint)s0);
    glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_RGB_ARB, (GLint)o0);
    glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE1_RGB_ARB, (GLint)s1);
    glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND1_RGB_ARB, (GLint)o1);
    glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE2_RGB_ARB, (GLint)s2);
    glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND2_RGB_ARB, (GLint)o2);
    glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, scale);
}

/* A quad over most of the frame, its vertices' colours (and alphas) apart, both units' coordinates */
static void quad(int two)
{
    static const float c[4][4] = { { 0.9f, 0.8f, 0.7f, 0.15f }, { 0.6f, 0.9f, 0.5f, 0.85f },
                                   { 0.8f, 0.5f, 0.9f, 0.55f }, { 1.0f, 1.0f, 0.6f, 1.0f } };
    static const float p[4][2] = { { 80, 60 }, { 560, 60 }, { 560, 420 }, { 80, 420 } };
    static const float t[4][2] = { { 0, 0 }, { 2, 0 }, { 2, 2 }, { 0, 2 } };
    int i;
    glBegin(GL_QUADS);
    for (i = 0; i < 4; i++) {
        glColor4fv(c[i]);
        if (two) {
            glMultiTexCoord2fARB(GL_TEXTURE0_ARB, t[i][0], t[i][1]);
            glMultiTexCoord2fARB(GL_TEXTURE1_ARB, 0.1f + t[i][0] * 0.5f, 0.1f + t[i][1] * 0.5f);
        } else
            glTexCoord2f(t[i][0], t[i][1]);
        glVertex2f(p[i][0], p[i][1]);
    }
    glEnd();
}

/* Case k's state: unit 0 (and 1) bound, enabled and set, blending on; the unit the case is about active */
static int setup(int k, int comb)
{
    static const GLfloat colour[4] = { 0.2f, 0.6f, 0.9f, 1.0f }, black[4] = { 0, 0, 0, 1 };
    int two = k == C_INTERP_PA || k == C_SIGNED2;
    if (k >= C_ADD_A && !comb)
        return -1;
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (comb)
        glActiveTextureARB(GL_TEXTURE0_ARB);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, k == C_REPL_RGB || k == C_BLEND_K || k == C_BLEND_0 ? tex_rgb
                                 : k == C_REPL_A || k == C_ADD_A ? tex_a : tex_rgba);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    switch (k) {
    case C_REPL_RGB: case C_REPL_A:
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
        break;
    case C_BLEND_K: case C_BLEND_0:
        glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, k == C_BLEND_K ? colour : black);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_BLEND);
        break;
    case C_ADD_A:
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_ADD);
        break;
    case C_MOD_PA:
        combine(GL_MODULATE, GL_TEXTURE, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB, GL_SRC_ALPHA, GL_CONSTANT_ARB,
                GL_SRC_ALPHA, 1);
        break;
    case C_CONST:
        glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, colour);
        combine(GL_MODULATE, GL_TEXTURE, GL_SRC_COLOR, GL_CONSTANT_ARB, GL_SRC_COLOR, GL_CONSTANT_ARB, GL_SRC_ALPHA, 1);
        break;
    case C_SUB:
        combine(GL_SUBTRACT_ARB, GL_TEXTURE, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB, GL_SRC_COLOR, GL_CONSTANT_ARB,
                GL_SRC_ALPHA, 1);
        break;
    default:
        break;
    }
    if (two) {
        glActiveTextureARB(GL_TEXTURE1_ARB);
        glEnable(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, tex_lm);
        if (k == C_INTERP_PA)
            combine(GL_INTERPOLATE_ARB, GL_TEXTURE, GL_SRC_COLOR, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_PRIMARY_COLOR_ARB,
                    GL_SRC_ALPHA, 1);
        else
            combine(GL_ADD_SIGNED_ARB, GL_PREVIOUS_ARB, GL_SRC_COLOR, GL_TEXTURE, GL_SRC_COLOR, GL_CONSTANT_ARB,
                    GL_SRC_ALPHA, 2);
        glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_ALPHA_ARB, GL_REPLACE);
        glTexEnvi(GL_TEXTURE_ENV, GL_SOURCE0_ALPHA_ARB, GL_PREVIOUS_ARB);
        glTexEnvi(GL_TEXTURE_ENV, GL_OPERAND0_ALPHA_ARB, GL_SRC_ALPHA);
    }
    return two;
}

static void teardown(int comb)
{
    if (comb) {
        glActiveTextureARB(GL_TEXTURE1_ARB);
        glDisable(GL_TEXTURE_2D);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 1);
        glActiveTextureARB(GL_TEXTURE0_ARB);
        glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 1);
    }
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_BLEND);
}

/* The active unit's answer: glGetTexEnviv's, checked against glGetTexEnvfv's, no error raised */
static int ask(int k)
{
    GLint v = -1;
    GLfloat f = -1;
    while (glGetError() != GL_NO_ERROR)
        ;
    glGetTexEnviv(GL_TEXTURE_ENV, GL_DGL_TEXTURE_ENV_EXACT, &v);
    glGetTexEnvfv(GL_TEXTURE_ENV, GL_DGL_TEXTURE_ENV_EXACT, &f);
    ct_check("envx_fv", (v == 0 || v == 1) && f == (GLfloat)v && glGetError() == GL_NO_ERROR, "%s iv=%d fv=%g",
             names[k], (int)v, (double)f);
    return v;
}

void ct_run(void)
{
    const char *ext = (const char *)glGetString(GL_EXTENSIONS), *rend = (const char *)glGetString(GL_RENDERER);
    const int dgl = ct_has("GL_DGL_texture_env_exact");
    const int comb = ct_units() >= 2 && ext && strstr(ext, "GL_ARB_texture_env_combine ");
    int k, two;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    textures();
    for (k = 0; k < C_N; k++) {
        answers[k] = -1;
        background();
        two = setup(k, comb);
        if (two < 0) {
            ct_log("CT-SKIP-FRAME %s one texture unit (no combine)", names[k]);
            continue;
        }
        if (dgl) {
            answers[k] = ask(k);
            ct_log("envx %s exact=%d", names[k], answers[k]);
        }
        if (answers[k] == 0) {
            ct_log("CT-SKIP-FRAME %s drawn approximately here (GL_DGL_TEXTURE_ENV_EXACT 0)", names[k]);
            teardown(comb);
            continue;
        }
        quad(two);
        teardown(comb);
        ct_frame(names[k]);
    }
    if (dgl) {
        GLint v = 7;
        while (glGetError() != GL_NO_ERROR)
            ;
        glGetTexEnviv(GL_TEXTURE_ENV, GL_DGL_TEXTURE_ENV_EXACT + 1, &v);
        ct_check("envx_enum", glGetError() == GL_INVALID_ENUM && v == 7, "a name of the block that isn't one");
        if (rend && strstr(rend, "Software")) {
            int all = 1;
            for (k = 0; k < C_N; k++)
                all &= answers[k] == 1;
            ct_check("envx_soft", all, "the software renderer: every environment exact");
        } else if (rend && (strstr(rend, "G400") || strstr(rend, "G450") || strstr(rend, "G550")) && comb) {
            ct_check("envx_g400", answers[C_INTERP_PA] == 0 && answers[C_CONST] == 0 && answers[C_BLEND_K] == 0 &&
                     answers[C_REPL_RGB] == 0 && answers[C_REPL_A] == 0 && answers[C_MOD_PA] == 1 &&
                     answers[C_BLEND_0] == 1 && answers[C_SIGNED2] == 1 && answers[C_SUB] == 1 &&
                     answers[C_MOD] == 1 && answers[C_ADD_A] == 1,
                     "the G400 family: INTERPOLATE, CONSTANT, BLEND with a colour and one texture's REPLACE of RGB or "
                     "alpha approximated, the rest exact");
        }
    }
    ct_log("envx dgl=%d combine=%s", dgl, comb ? "yes" : "no");
}
