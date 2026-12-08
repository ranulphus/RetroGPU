/* t61: ARB programs' limits and errors (D7, D8). Programs that must fail to load: a syntax error, a missing END, KIL
 * in a vertex program, a vertex program reading fragment.color, one TEMP more than GL_MAX_PROGRAM_TEMPORARIES_ARB, a
 * fragment program reading the texture unit at GL_MAX_TEXTURE_IMAGE_UNITS_ARB. Each must give GL_INVALID_OPERATION, an
 * error position within the text and an error string; a good program gives position -1. A failed load leaves the
 * object's program as it was (its counts read back); a red vertex program and a green fragment program draw frame
 * t61_0. The counts and limits read back (instructions, temporaries, parameters, native limits) are the
 * test's own checks. The failures go into second objects holding the same programs: Mesa draws with the fixed function
 * after a vertex program object's failed load, which the spec doesn't ask for (it says only that a good load replaces
 * the string, and that Begin fails with an invalid program). Skipped without GL_ARB_vertex_program. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int load(GLenum target, const char *s)
{
    GLenum e;
    while (glGetError() != GL_NO_ERROR)
        ;
    glProgramStringARB(target, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(s), s);
    e = glGetError();
    return e == GL_NO_ERROR ? 0 : e == GL_INVALID_OPERATION ? 1 : -1;
}

/* A program that must fail: INVALID_OPERATION, a position inside the text, a message */
static void must_fail(const char *name, GLenum target, const char *s)
{
    GLint pos = -2;
    const char *msg;
    const int r = load(target, s);
    glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &pos);
    msg = (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB);
    ct_check(name, r == 1 && pos >= 0 && pos <= (GLint)strlen(s) && msg && msg[0],
             "%s: error %d at %d of %d (%s)", name, r, (int)pos, (int)strlen(s), msg ? msg : "(null)");
}

static const char vp_red[] =
    "!!ARBvp1.0\n"
    "DP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\n"
    "DP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n"
    "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\n"
    "DP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\n"
    "MOV result.color, {1, 0, 0, 1};\n"
    "END\n";

static const char fp_green[] =
    "!!ARBfp1.0\n"
    "MOV result.color, {0, 1, 0, 1};\n"
    "END\n";

static void quad(float x0, float y0, float x1, float y1)
{
    glBegin(GL_QUADS);
    glVertex2f(x0, y0); glVertex2f(x1, y0); glVertex2f(x1, y1); glVertex2f(x0, y1);
    glEnd();
}

void ct_run(void)
{
    GLuint vp, vp2, fp, fp2;
    GLint v = 0, pos = 0, maxt = 0;
    char *big;
    int i, n;
    if (!ct_has("GL_ARB_vertex_program")) {
        ct_log("CT-SKIP no GL_ARB_vertex_program");
        return;
    }
    glClearColor(0.1f, 0.1f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    /* A good vertex program: position -1, the counts */
    glGenProgramsARB(1, &vp);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, vp);
    ct_check("vp-load", load(GL_VERTEX_PROGRAM_ARB, vp_red) == 0, "the red vertex program loads");
    glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &pos);
    ct_check("vp-pos", pos == -1, "position %d after a good load", (int)pos);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_INSTRUCTIONS_ARB, &v);
    ct_check("vp-instr", v == 5, "%d instructions", (int)v);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB, &v);
    ct_check("vp-native", v == 1, "under the native limits: %d", (int)v);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_INSTRUCTIONS_ARB, &v);
    ct_check("vp-maxinstr", v >= 128, "at most %d instructions", (int)v);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_ENV_PARAMETERS_ARB, &v);
    ct_check("vp-maxenv", v >= 96, "%d env parameters", (int)v);
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_MAX_PROGRAM_TEMPORARIES_ARB, &maxt);
    ct_check("vp-maxtemp", maxt >= 12, "%d temporaries", (int)maxt);

    /* Vertex programs that must fail, into a second object holding the same program (Mesa falls back to the fixed
     * function for an object whose load failed; the spec only says a good load replaces the string: our own checks
     * read the count back, the frame draws with the first object) */
    glGenProgramsARB(1, &vp2);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, vp2);
    load(GL_VERTEX_PROGRAM_ARB, vp_red);
    must_fail("vp-syntax", GL_VERTEX_PROGRAM_ARB, "!!ARBvp1.0\nMOV result.position, vertex.position\nEND\n");
    must_fail("vp-noend", GL_VERTEX_PROGRAM_ARB, "!!ARBvp1.0\nMOV result.position, vertex.position;\n");
    must_fail("vp-kil", GL_VERTEX_PROGRAM_ARB, "!!ARBvp1.0\nTEMP t;\nKIL t;\nMOV result.position, vertex.position;\nEND\n");
    must_fail("vp-fragin", GL_VERTEX_PROGRAM_ARB, "!!ARBvp1.0\nMOV result.position, fragment.color;\nEND\n");
    if (maxt > 0 && maxt < 100000) {
        n = maxt + 1;
        big = (char *)malloc((size_t)n * 16 + 128);
        if (big) {
            char *p = big;
            p += sprintf(p, "!!ARBvp1.0\n");
            for (i = 0; i < n; i++)
                p += sprintf(p, "TEMP t%d;\n", i);
            sprintf(p, "MOV result.position, vertex.position;\nEND\n");
            must_fail("vp-temps", GL_VERTEX_PROGRAM_ARB, big);
            free(big);
        }
    }
    glGetProgramivARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_INSTRUCTIONS_ARB, &v);
    ct_check("vp-kept", v == 5, "the object keeps its program: %d instructions", (int)v);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, vp);

    /* Fragment programs: likewise, the failures into a second object */
    fp = 0;
    if (ct_has("GL_ARB_fragment_program")) {
        GLint units = 0;
        char s[256];
        glGenProgramsARB(1, &fp);
        glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, fp);
        ct_check("fp-load", load(GL_FRAGMENT_PROGRAM_ARB, fp_green) == 0, "the green fragment program loads");
        glGenProgramsARB(1, &fp2);
        glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, fp2);
        load(GL_FRAGMENT_PROGRAM_ARB, fp_green);
        glGetProgramivARB(GL_FRAGMENT_PROGRAM_ARB, GL_PROGRAM_ALU_INSTRUCTIONS_ARB, &v);
        ct_check("fp-alu", v == 1, "%d ALU instructions", (int)v);
        glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS_ARB, &units);
        ct_check("fp-units", units >= 2, "%d image units", (int)units);
        glGetIntegerv(GL_MAX_TEXTURE_COORDS_ARB, &v);
        ct_check("fp-coords", v >= 2, "%d coordinate sets", (int)v);
        must_fail("fp-vertin", GL_FRAGMENT_PROGRAM_ARB, "!!ARBfp1.0\nMOV result.color, vertex.color;\nEND\n");
        must_fail("fp-addr", GL_FRAGMENT_PROGRAM_ARB, "!!ARBfp1.0\nADDRESS a;\nMOV result.color, {1};\nEND\n");
        snprintf(s, sizeof s, "!!ARBfp1.0\nTEMP t;\nTEX t, fragment.texcoord[0], texture[%d], 2D;\n"
                              "MOV result.color, t;\nEND\n", (int)units);
        must_fail("fp-unit", GL_FRAGMENT_PROGRAM_ARB, s);
        glGetProgramivARB(GL_FRAGMENT_PROGRAM_ARB, GL_PROGRAM_ALU_INSTRUCTIONS_ARB, &v);
        ct_check("fp-kept", v == 1, "the object keeps its program: %d ALU instructions", (int)v);
        glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, fp);
        glDeleteProgramsARB(1, &fp2);
    }

    /* The frame: the kept programs draw */
    glEnable(GL_VERTEX_PROGRAM_ARB);
    quad(60, 140, 300, 340);
    glDisable(GL_VERTEX_PROGRAM_ARB);
    if (fp) {
        glEnable(GL_FRAGMENT_PROGRAM_ARB);
        quad(340, 140, 580, 340);
        glDisable(GL_FRAGMENT_PROGRAM_ARB);
        glDeleteProgramsARB(1, &fp);
    }
    glDeleteProgramsARB(1, &vp);
    glDeleteProgramsARB(1, &vp2);
    while (glGetError() != GL_NO_ERROR)
        ;
    ct_frame("t61_0");
}
