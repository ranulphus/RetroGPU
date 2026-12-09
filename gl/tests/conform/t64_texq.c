/* t64: texture coordinate sets 0 and 1 reach programs as given, q included (D10b, gap 4: they used to arrive with q
 * divided out and w 1 in immediate mode). Six panels, q 1 to 4 across each quad's corners:
 * 1. immediate mode, glTexCoord4f and glMultiTexCoord4fARB(1), a vertex program making colour of both sets' q and
 *    set 0's r;
 * 2. the same with only a fragment program on (the fixed function's vertex transform hands q on), colour from q and
 *    s / q;
 * 3. glArrayElement with size-4 coordinate arrays, the vertex program of 1;
 * 4. glDrawElements from the same arrays (unchanged: arrays always gave q);
 * 5. a display list compiled with no program on and played with the vertex program of 1;
 * 6. a display list compiled and played with it on, its coordinates changed after compiling.
 * Frame t64_0. The test's own checks: GL_CURRENT_TEXTURE_COORDS returns (s, t, r, q) as given on sets 0 and 1.
 * Skipped without both program extensions. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <string.h>

static GLuint prog(GLenum target, const char *s)
{
    GLuint p;
    glGenProgramsARB(1, &p);
    glBindProgramARB(target, p);
    glProgramStringARB(target, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(s), s);
    if (glGetError() != GL_NO_ERROR)
        ct_log("program error: %s", (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
    return p;
}

static const char vp_q[] =
    "!!ARBvp1.0\n"
    "PARAM k = { 0.25, 0.25, 0.25, 1 };\n"
    "TEMP c;\n"
    "DP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\n"
    "DP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n"
    "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\n"
    "DP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\n"
    "MUL c.x, vertex.texcoord[0].w, k.x;\n"
    "MUL c.y, vertex.texcoord[1].w, k.y;\n"
    "MUL c.z, vertex.texcoord[0].z, k.z;\n"
    "MOV c.w, k.w;\n"
    "MOV result.color, c;\n"
    "END\n";

static const char fp_q[] =
    "!!ARBfp1.0\n"
    "TEMP c, r;\n"
    "MUL c.x, fragment.texcoord[0].w, 0.25;\n"
    "RCP r.x, fragment.texcoord[0].w;\n"
    "MUL c.y, fragment.texcoord[0].x, r.x;\n"
    "MUL c.z, fragment.texcoord[1].w, 0.25;\n"
    "MOV c.w, 1;\n"
    "MOV_SAT result.color, c;\n"
    "END\n";

/* A quad's corners: position, set 0 (s, t, r, q), set 1 (q only differs) */
static const GLfloat corner[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
static const GLfloat q0[4] = { 1, 2, 4, 3 }, q1[4] = { 4, 1, 2, 3 }, r0[4] = { 0, 1, 2, 3 };

/* (two triangles, not GL_QUADS: OSMesa splits a listed quad along the other diagonal, so colours meet differently) */
static const GLushort tri[6] = { 0, 1, 2, 0, 2, 3 };

static void corners_imm(float x, float y)
{
    int k;
    for (k = 0; k < 6; k++) {
        const int i = tri[k];
        glTexCoord4f(corner[i][0] * q0[i], corner[i][1] * q0[i], r0[i], q0[i]);
        glMultiTexCoord4fARB(GL_TEXTURE1_ARB, 0.5f, 0.5f, 0, q1[i]);
        glVertex2f(x + 180 * corner[i][0], y + 180 * corner[i][1]);
    }
}

void ct_run(void)
{
    static GLfloat pos[4][2], tex0[4][4], tex1[4][4];
    GLuint vp, fp, l1, l2;
    GLfloat v[4];
    int i;
    if (!ct_has("GL_ARB_vertex_program") || !ct_has("GL_ARB_fragment_program")) {
        ct_log("CT-SKIP no GL_ARB_vertex_program/GL_ARB_fragment_program");
        return;
    }
    glClearColor(0.1f, 0.1f, 0.1f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glShadeModel(GL_SMOOTH);
    vp = prog(GL_VERTEX_PROGRAM_ARB, vp_q);
    fp = prog(GL_FRAGMENT_PROGRAM_ARB, fp_q);

    /* the test's own checks first (nothing drawn yet) */
    glTexCoord4f(1, 2, 3, 4);
    glGetFloatv(GL_CURRENT_TEXTURE_COORDS, v);
    ct_check("current0", v[0] == 1 && v[1] == 2 && v[2] == 3 && v[3] == 4, "set 0 %g %g %g %g", v[0], v[1], v[2], v[3]);
    glMultiTexCoord4fARB(GL_TEXTURE1_ARB, 5, 6, 7, 8);
    glActiveTextureARB(GL_TEXTURE1_ARB);
    glGetFloatv(GL_CURRENT_TEXTURE_COORDS, v);
    ct_check("current1", v[0] == 5 && v[1] == 6 && v[2] == 7 && v[3] == 8, "set 1 %g %g %g %g", v[0], v[1], v[2], v[3]);
    glActiveTextureARB(GL_TEXTURE0_ARB);
    glTexCoord2f(0.5f, 0.25f);
    glGetFloatv(GL_CURRENT_TEXTURE_COORDS, v);
    ct_check("current2", v[0] == 0.5f && v[1] == 0.25f && v[2] == 0 && v[3] == 1, "set 0 after glTexCoord2f %g %g %g %g",
             v[0], v[1], v[2], v[3]);

    /* 5's list, compiled with no program on */
    l1 = glGenLists(2);
    l2 = l1 + 1;
    glNewList(l1, GL_COMPILE);
    glBegin(GL_TRIANGLES);
    corners_imm(20, 20);
    glEnd();
    glEndList();

    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, vp);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glBegin(GL_TRIANGLES);                           /* 1 */
    corners_imm(20, 260);
    glEnd();
    glDisable(GL_VERTEX_PROGRAM_ARB);

    glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, fp);
    glEnable(GL_FRAGMENT_PROGRAM_ARB);
    glBegin(GL_TRIANGLES);                           /* 2 */
    corners_imm(230, 260);
    glEnd();
    glDisable(GL_FRAGMENT_PROGRAM_ARB);

    for (i = 0; i < 4; i++) {
        pos[i][0] = 440 + 180 * corner[i][0], pos[i][1] = 260 + 180 * corner[i][1];
        tex0[i][0] = corner[i][0] * q0[i], tex0[i][1] = corner[i][1] * q0[i], tex0[i][2] = r0[i], tex0[i][3] = q0[i];
        tex1[i][0] = tex1[i][1] = 0.5f, tex1[i][2] = 0, tex1[i][3] = q1[i];
    }
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(2, GL_FLOAT, 0, pos);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glTexCoordPointer(4, GL_FLOAT, 0, tex0);
    glClientActiveTextureARB(GL_TEXTURE1_ARB);
    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
    glTexCoordPointer(4, GL_FLOAT, 0, tex1);
    glClientActiveTextureARB(GL_TEXTURE0_ARB);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glBegin(GL_TRIANGLES);                           /* 3: glArrayElement */
    for (i = 0; i < 6; i++)
        glArrayElement(tri[i]);
    glEnd();
    glPushMatrix();
    glTranslatef(0, -240, 0);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, tri);   /* 4 */
    glPopMatrix();
    glClientActiveTextureARB(GL_TEXTURE1_ARB);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glClientActiveTextureARB(GL_TEXTURE0_ARB);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);

    glCallList(l1);                              /* 5: compiled with no program on */
    glNewList(l2, GL_COMPILE);                   /* 6: compiled with the vertex program on */
    glBegin(GL_TRIANGLES);
    corners_imm(230, 20);
    glEnd();
    glEndList();
    glTexCoord4f(0, 0, 0, 1);                    /* (the current coordinates changed: the list keeps its own) */
    glMultiTexCoord4fARB(GL_TEXTURE1_ARB, 0, 0, 0, 1);
    glCallList(l2);
    glDisable(GL_VERTEX_PROGRAM_ARB);
    ct_frame("t64_0");
}
