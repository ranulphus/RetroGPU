/* t56: GL_ARB_fragment_program (D8). Five panels in one frame (t56_0):
 * 1. GL_MODULATE as a program: a checker texel times the interpolated colour;
 * 2. KIL: the checker's dark squares killed, the rest a constant;
 * 3. a dependent read: texture 1 (mipmapped, a gradient) read at coordinates made from texture 0's texel, with the
 *    derivatives of those computed coordinates choosing its level;
 * 4. result.depth: a quad at depth 0.5, then a program writing depth from s across it under GL_LESS (the left part
 *    in front);
 * 5. arithmetic (SCS, CMP, LRP, MAD with _SAT) under OPTION ARB_fog_linear, the fog coordinate the fixed function's.
 * Units 0 and 1 only. Skipped without the extension. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct_tex.h"
#include <GL/glext.h>
#include <string.h>

static GLuint load(const char *s)
{
    GLuint p;
    glGenProgramsARB(1, &p);
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p);
    glProgramStringARB(GL_FRAGMENT_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(s), s);
    if (glGetError() != GL_NO_ERROR) {
        GLint pos;
        glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &pos);
        ct_log("program error at %d: %s", (int)pos, (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
    }
    return p;
}

static const char fp_mod[] =
    "!!ARBfp1.0\n"
    "TEMP t;\n"
    "TEX t, fragment.texcoord[0], texture[0], 2D;\n"
    "MUL result.color, t, fragment.color;\n"
    "END\n";

static const char fp_kil[] =
    "!!ARBfp1.0\n"
    "TEMP t;\n"
    "TEX t, fragment.texcoord[0], texture[0], 2D;\n"
    "SUB t.x, t.x, 0.5;\n"
    "KIL t.x;\n"
    "MOV result.color, {0, 0.8, 0.2, 1};\n"
    "END\n";

static const char fp_dep[] =
    "!!ARBfp1.0\n"
    "TEMP a, b;\n"
    "TEX a, fragment.texcoord[0], texture[0], 2D;\n"
    "MAD a, a, fragment.texcoord[0], fragment.texcoord[0];\n"
    "TEX b, a, texture[1], 2D;\n"
    "MOV result.color, b;\n"
    "END\n";

static const char fp_depth[] =
    "!!ARBfp1.0\n"
    "MOV result.color, {1, 0, 1, 1};\n"
    "MOV result.depth.z, fragment.texcoord[0].x;\n"
    "END\n";

static const char fp_math[] =
    "!!ARBfp1.0\n"
    "OPTION ARB_fog_linear;\n"
    "TEMP c, s;\n"
    "SCS s.xy, fragment.texcoord[0].x;\n"
    "MAD_SAT c.x, s.x, 0.5, 0.5;\n"
    "CMP c.y, -fragment.texcoord[0].y, 1.0, 0.25;\n"
    "LRP c.z, fragment.texcoord[0].y, s.y, 0.0;\n"
    "MOV c.w, 1.0;\n"
    "MOV result.color, c;\n"
    "END\n";

void ct_run(void)
{
    GLuint t0, t1, p[5];
    int i;
    if (!ct_has("GL_ARB_fragment_program")) {
        ct_log("CT-SKIP no GL_ARB_fragment_program");
        return;
    }
    glClearColor(0.1f, 0.1f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    t0 = ct_texture(64, 64, 8, 0, GL_NEAREST, GL_REPEAT);
    glActiveTextureARB(GL_TEXTURE1_ARB);
    {   /* (texture 1: a gradient whose levels differ: red falls with the level) */
        static unsigned char lv[64 * 64 * 4];
        int lev, w, x, y;
        glGenTextures(1, &t1);
        glBindTexture(GL_TEXTURE_2D, t1);
        for (lev = 0, w = 64; w >= 1; lev++, w /= 2) {
            for (y = 0; y < w; y++)
                for (x = 0; x < w; x++) {
                    unsigned char *q = lv + (y * w + x) * 4;
                    q[0] = (unsigned char)(255 - lev * 36), q[1] = (unsigned char)(x * 255 / (w > 1 ? w - 1 : 1));
                    q[2] = (unsigned char)(y * 255 / (w > 1 ? w - 1 : 1)), q[3] = 255;
                }
            glTexImage2D(GL_TEXTURE_2D, lev, GL_RGBA, w, w, 0, GL_RGBA, GL_UNSIGNED_BYTE, lv);
        }
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    glActiveTextureARB(GL_TEXTURE0_ARB);
    glBindTexture(GL_TEXTURE_2D, t0);
    p[0] = load(fp_mod), p[1] = load(fp_kil), p[2] = load(fp_dep), p[3] = load(fp_depth), p[4] = load(fp_math);
    glEnable(GL_FRAGMENT_PROGRAM_ARB);

    /* 1. modulate */
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p[0]);
    glBegin(GL_QUADS);
    glColor3f(1, 0, 0); glTexCoord2f(0, 0); glVertex2f(20, 260);
    glColor3f(0, 1, 0); glTexCoord2f(2, 0); glVertex2f(200, 260);
    glColor3f(0, 0, 1); glTexCoord2f(2, 2); glVertex2f(200, 450);
    glColor3f(1, 1, 1); glTexCoord2f(0, 2); glVertex2f(20, 450);
    glEnd();

    /* 2. KIL */
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p[1]);
    ct_quad2d(220, 260, 400, 450, 0, 0, 1.5f, 1.5f);

    /* 3. a dependent, mipmapped read: the quad small enough for level 1 and 2 to show */
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p[2]);
    ct_quad2d(420, 330, 470, 380, 0, 0, 1, 1);
    ct_quad2d(490, 300, 610, 420, 0, 0, 1, 1);

    /* 4. result.depth against a fixed-function quad at 0.5 */
    glDisable(GL_FRAGMENT_PROGRAM_ARB);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glColor3f(0.2f, 0.6f, 0.9f);
    glBegin(GL_QUADS);
    glVertex3f(20, 20, 0); glVertex3f(300, 20, 0); glVertex3f(300, 220, 0); glVertex3f(20, 220, 0);
    glEnd();
    glEnable(GL_FRAGMENT_PROGRAM_ARB);
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p[3]);
    ct_quad2d(40, 40, 280, 200, 0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);

    /* 5. arithmetic and the fog option, in perspective */
    glViewport(320, 0, 320, 240);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -0.75, 0.75, 1, 20);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    {
        static const GLfloat fc[4] = { 0.5f, 0.5f, 0.6f, 1 };
        glFogi(GL_FOG_MODE, GL_LINEAR);
        glFogf(GL_FOG_START, 2.0f);
        glFogf(GL_FOG_END, 14.0f);
        glFogfv(GL_FOG_COLOR, fc);
        glEnable(GL_FOG);
    }
    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, p[4]);
    glBegin(GL_QUADS);
    glTexCoord2f(-3, -1); glVertex3f(-3, -1, -2);
    glTexCoord2f(3, -1); glVertex3f(3, -1, -2);
    glTexCoord2f(3, 1); glVertex3f(3, -1, -16);
    glTexCoord2f(-3, 1); glVertex3f(-3, -1, -16);
    glEnd();
    glDisable(GL_FOG);
    glDisable(GL_FRAGMENT_PROGRAM_ARB);
    glViewport(0, 0, CT_W, CT_H);
    ct_frame("t56_0");
    for (i = 0; i < 5; i++)
        glDeleteProgramsARB(1, &p[i]);
}
