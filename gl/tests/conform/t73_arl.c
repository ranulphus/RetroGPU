/* t73: ARB_vertex_program's address register (ARL) and relative constants (D10b, gap 1: on the NV cards' own transform
 * where nv40vp.c's probe proves it, else on the CPU). A 64-entry palette of program-local colours, read as
 * c[A0.x + k]; eight rows of quads:
 * 1. A0 from a literal by ARL (2.7 floors to 2), offsets 0, 5 and 40;
 * 2. A0 from generic attribute 6, a different index at every vertex (0 .. 60, fractional), offset 1;
 * 3. A0 from a temp computed in the program (the vertex's x scaled), offset -3 (a negative offset, A0 large enough);
 * 4. ARL of negative values (-0.5 floors to -1) with offset +9.
 * Frame t73_0. Skipped without GL_ARB_vertex_program. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdio.h>
#include <string.h>

static GLuint vprog(const char *s)
{
    GLuint p;
    glGenProgramsARB(1, &p);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p);
    glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(s), s);
    if (glGetError() != GL_NO_ERROR)
        ct_log("program error: %s", (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
    return p;
}

#define HEAD "!!ARBvp1.0\nPARAM pal[64] = { program.local[0..63] };\nADDRESS a;\nTEMP t;\n" \
             "DP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\n" \
             "DP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n" \
             "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\n" \
             "DP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\n"

static void quad(float x, float y, float w, float h, float a0, float a1, float a2, float a3)
{
    glBegin(GL_TRIANGLES);
    glVertexAttrib1fARB(6, a0); glVertex2f(x, y);
    glVertexAttrib1fARB(6, a1); glVertex2f(x + w, y);
    glVertexAttrib1fARB(6, a2); glVertex2f(x + w, y + h);
    glVertexAttrib1fARB(6, a0); glVertex2f(x, y);
    glVertexAttrib1fARB(6, a2); glVertex2f(x + w, y + h);
    glVertexAttrib1fARB(6, a3); glVertex2f(x, y + h);
    glEnd();
}

void ct_run(void)
{
    static const char *const vp[6] = {
        HEAD "ARL a.x, {2.7, 0, 0, 0}.x;\nMOV result.color, pal[a.x];\nEND\n",
        HEAD "ARL a.x, {2.7, 0, 0, 0}.x;\nMOV result.color, pal[a.x + 5];\nEND\n",
        HEAD "ARL a.x, {2.7, 0, 0, 0}.x;\nMOV result.color, pal[a.x + 40];\nEND\n",
        HEAD "ARL a.x, vertex.attrib[6].x;\nMOV result.color, pal[a.x + 1];\nEND\n",
        HEAD "MUL t.x, vertex.position.x, {0.08, 0, 0, 0}.x;\nARL a.x, t.x;\nMOV result.color, pal[a.x - 3];\nEND\n",
        HEAD "ARL a.x, {-0.5, 0, 0, 0}.x;\nMOV result.color, pal[a.x + 9];\nEND\n",
    };
    GLuint p[6];
    int i, k;
    if (!ct_has("GL_ARB_vertex_program")) {
        ct_log("CT-SKIP no GL_ARB_vertex_program");
        return;
    }
    glClearColor(0.1f, 0.1f, 0.1f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    for (i = 0; i < 6; i++)
        p[i] = vprog(vp[i]);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    for (i = 0; i < 6; i++) {                   /* (each its own locals: the same palette) */
        glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p[i]);
        for (k = 0; k < 64; k++)
            glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, (GLuint)k, (k * 37 % 64) / 63.0f, (k * 11 % 64) / 63.0f,
                                         (63 - k) / 63.0f, 1);
    }
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p[0]);      /* 1 */
    quad(20, 360, 180, 100, 0, 0, 0, 0);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p[1]);
    quad(230, 360, 180, 100, 0, 0, 0, 0);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p[2]);
    quad(440, 360, 180, 100, 0, 0, 0, 0);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p[3]);      /* 2: per vertex */
    for (k = 0; k < 6; k++)
        quad(20 + 100.0f * k, 240, 90, 100, 10.0f * k, 10.0f * k + 3.6f, 10.0f * k + 7.2f, 10.0f * k + 9.9f);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p[4]);      /* 3: from the position */
    for (k = 0; k < 6; k++)
        quad(60 + 100.0f * k, 120, 30, 100, 0, 0, 0, 0);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p[5]);      /* 4 */
    quad(20, 10, 600, 90, 0, 0, 0, 0);
    glDisable(GL_VERTEX_PROGRAM_ARB);
    ct_frame("t73_0");
}
