/* t57: programs' coordinate sets and image units (D8). Up to 8 sets and 16 units (the renderer's own limits if fewer):
 * 1. a quad whose vertices carry all sets by glMultiTexCoord4fARB (q not 1 on some), a vertex program passing sets 2-7
 *    through their texture matrices (set 3 scaled, set 6 moved), a fragment program making colour from sets 2, 5 and
 *    7 (7 divided by its q);
 * 2. sixteen small quads, quad u its own 4x4 texture through unit u mod the renderer's units (bound again between
 *    quads where there are fewer than 16), drawn by a fragment program reading that unit: the same frame everywhere;
 * 3. set 5 from an array (glClientActiveTextureARB, four components), a vertex program making colour of it.
 * Frame t57_0. The test's own checks: the limits, a texture matrix read back on set 5, GL_INVALID_OPERATION for
 * GL_TEXTURE_2D enabled on a unit past the fixed function's. Skipped without both program extensions. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdio.h>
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

static const char vp_sets[] =
    "!!ARBvp1.0\n"
    "DP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\n"
    "DP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n"
    "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\n"
    "DP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\n"
    "MOV result.texcoord[2], vertex.texcoord[2];\n"
    "DP4 result.texcoord[3].x, state.matrix.texture[3].row[0], vertex.texcoord[3];\n"
    "DP4 result.texcoord[3].y, state.matrix.texture[3].row[1], vertex.texcoord[3];\n"
    "DP4 result.texcoord[3].z, state.matrix.texture[3].row[2], vertex.texcoord[3];\n"
    "DP4 result.texcoord[3].w, state.matrix.texture[3].row[3], vertex.texcoord[3];\n"
    "MOV result.texcoord[4], vertex.texcoord[4];\n"
    "MOV result.texcoord[5], vertex.texcoord[5];\n"
    "DP4 result.texcoord[6].x, state.matrix.texture[6].row[0], vertex.texcoord[6];\n"
    "DP4 result.texcoord[6].y, state.matrix.texture[6].row[1], vertex.texcoord[6];\n"
    "DP4 result.texcoord[6].z, state.matrix.texture[6].row[2], vertex.texcoord[6];\n"
    "DP4 result.texcoord[6].w, state.matrix.texture[6].row[3], vertex.texcoord[6];\n"
    "MOV result.texcoord[7], vertex.texcoord[7];\n"
    "MOV result.color, vertex.color;\n"
    "END\n";

static const char fp_sets[] =
    "!!ARBfp1.0\n"
    "TEMP c, q;\n"
    "MOV c.x, fragment.texcoord[2].x;\n"
    "ADD c.y, fragment.texcoord[5].y, fragment.texcoord[3].x;\n"
    "RCP q.x, fragment.texcoord[7].w;\n"
    "MUL c.z, fragment.texcoord[7].x, q.x;\n"
    "ADD c.z, c.z, fragment.texcoord[6].y;\n"
    "MOV c.w, 1;\n"
    "MOV_SAT result.color, c;\n"
    "END\n";

static const char vp_array[] =
    "!!ARBvp1.0\n"
    "DP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\n"
    "DP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n"
    "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\n"
    "DP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\n"
    "MOV result.color, vertex.texcoord[5];\n"
    "END\n";

void ct_run(void)
{
    GLint sets = 0, units = 0, ffu = 0;
    GLuint vp1, fp1, vp3, tex[16], fpu[16];
    int u, i;
    if (!ct_has("GL_ARB_vertex_program") || !ct_has("GL_ARB_fragment_program")) {
        ct_log("CT-SKIP no GL_ARB_vertex_program and GL_ARB_fragment_program");
        return;
    }
    glGetIntegerv(GL_MAX_TEXTURE_COORDS_ARB, &sets);
    glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS_ARB, &units);
    glGetIntegerv(GL_MAX_TEXTURE_UNITS_ARB, &ffu);
    ct_check("sets", sets >= 2, "%d coordinate sets", (int)sets);
    ct_check("units", units >= 2, "%d image units", (int)units);
    if (sets > 8) sets = 8;
    if (units > 16) units = 16;
    if (sets < 8) {
        ct_log("CT-SKIP %d coordinate sets (8 needed)", (int)sets);
        return;
    }
    glClearColor(0.1f, 0.1f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    /* The texture matrices of sets 3 and 6; set 5's read back */
    glActiveTextureARB(GL_TEXTURE3_ARB);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glScalef(0.5f, 0.5f, 1.0f);
    glActiveTextureARB(GL_TEXTURE6_ARB);
    glLoadIdentity();
    glTranslatef(0.0f, 0.25f, 0.0f);
    glActiveTextureARB(GL_TEXTURE5_ARB);
    glLoadIdentity();
    glTranslatef(1.0f, 2.0f, 3.0f);
    {
        GLfloat m[16];
        glGetFloatv(GL_TEXTURE_MATRIX, m);
        ct_check("matrix5", m[12] == 1.0f && m[13] == 2.0f && m[14] == 3.0f && m[0] == 1.0f,
                 "set 5's matrix read back (%g %g %g)", (double)m[12], (double)m[13], (double)m[14]);
        glLoadIdentity();
    }
    glMatrixMode(GL_MODELVIEW);
    if (ffu < units) {                          /* (a unit past the fixed function's: no GL_TEXTURE_2D there) */
        while (glGetError() != GL_NO_ERROR)
            ;
        glActiveTextureARB(GL_TEXTURE0_ARB + ffu);
        glEnable(GL_TEXTURE_2D);
        ct_check("ff-enable", glGetError() == GL_INVALID_OPERATION, "GL_TEXTURE_2D on unit %d refused", (int)ffu);
    }
    glActiveTextureARB(GL_TEXTURE0_ARB);

    /* 1. All sets from glMultiTexCoord4fARB */
    vp1 = prog(GL_VERTEX_PROGRAM_ARB, vp_sets);
    fp1 = prog(GL_FRAGMENT_PROGRAM_ARB, fp_sets);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glEnable(GL_FRAGMENT_PROGRAM_ARB);
    glBegin(GL_QUADS);
    for (i = 0; i < 4; i++) {
        static const float xy[4][2] = { { 20, 250 }, { 300, 250 }, { 300, 460 }, { 20, 460 } };
        const float s = (i == 1 || i == 2) ? 1.0f : 0.0f, t = i >= 2 ? 1.0f : 0.0f;
        int k;
        for (k = 0; k < 8; k++)
            glMultiTexCoord4fARB(GL_TEXTURE0_ARB + k, s * (k + 1) * 0.1f, t, 0.5f, 1.0f);
        glMultiTexCoord4fARB(GL_TEXTURE2_ARB, s, t, 0, 1);
        glMultiTexCoord4fARB(GL_TEXTURE3_ARB, t, s, 0, 1);
        glMultiTexCoord4fARB(GL_TEXTURE5_ARB, 0.2f, t * 0.6f, 0, 1);
        glMultiTexCoord4fARB(GL_TEXTURE7_ARB, s * 2.0f, 0, 0, 2.0f + t * 2.0f);    /* (divided by q in the program) */
        glVertex2f(xy[i][0], xy[i][1]);
    }
    glEnd();
    glDisable(GL_FRAGMENT_PROGRAM_ARB);
    glDisable(GL_VERTEX_PROGRAM_ARB);

    /* 2. One quad per image unit */
    glGenTextures(16, tex);
    for (u = 0; u < 16; u++) {
        unsigned char px[4 * 4 * 4];
        char s[200];
        for (i = 0; i < 16; i++) {
            px[i * 4 + 0] = (unsigned char)(u * 16 + ((i & 1) ? 15 : 0));
            px[i * 4 + 1] = (unsigned char)(255 - u * 15 - ((i >> 2) & 1) * 40);
            px[i * 4 + 2] = (unsigned char)(((u * 7) & 15) * 16 + (i & 3) * 10);
            px[i * 4 + 3] = 255;
        }
        glActiveTextureARB(GL_TEXTURE0_ARB + u % units);
        glBindTexture(GL_TEXTURE_2D, tex[u]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 4, 4, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        if (u < units) {
            snprintf(s, sizeof s, "!!ARBfp1.0\nTEX result.color, fragment.texcoord[0], texture[%d], 2D;\nEND\n", u);
            fpu[u] = prog(GL_FRAGMENT_PROGRAM_ARB, s);
        }
    }
    glActiveTextureARB(GL_TEXTURE0_ARB);
    glEnable(GL_FRAGMENT_PROGRAM_ARB);
    for (u = 0; u < 16; u++) {
        const float x = 340 + (u & 3) * 70.0f, y = 250 + (u >> 2) * 52.0f;
        if (units < 16) {                       /* (fewer units: texture u through unit u mod units, bound again) */
            glActiveTextureARB(GL_TEXTURE0_ARB + u % units);
            glBindTexture(GL_TEXTURE_2D, tex[u]);
            glActiveTextureARB(GL_TEXTURE0_ARB);
        }
        glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, fpu[u % units]);
        glBegin(GL_QUADS);
        glMultiTexCoord2fARB(GL_TEXTURE0_ARB, 0, 0); glVertex2f(x, y);
        glMultiTexCoord2fARB(GL_TEXTURE0_ARB, 1, 0); glVertex2f(x + 64, y);
        glMultiTexCoord2fARB(GL_TEXTURE0_ARB, 1, 1); glVertex2f(x + 64, y + 48);
        glMultiTexCoord2fARB(GL_TEXTURE0_ARB, 0, 1); glVertex2f(x, y + 48);
        glEnd();
    }
    glDisable(GL_FRAGMENT_PROGRAM_ARB);

    /* 3. Set 5 from an array */
    {
        static const GLfloat pos[4][2] = { { 20, 20 }, { 300, 20 }, { 300, 220 }, { 20, 220 } };
        static const GLfloat tc5[4][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 0, 0, 1, 1 }, { 1, 1, 0.5f, 1 } };
        vp3 = prog(GL_VERTEX_PROGRAM_ARB, vp_array);
        glEnable(GL_VERTEX_PROGRAM_ARB);
        glEnableClientState(GL_VERTEX_ARRAY);
        glVertexPointer(2, GL_FLOAT, 0, pos);
        glClientActiveTextureARB(GL_TEXTURE5_ARB);
        glTexCoordPointer(4, GL_FLOAT, 0, tc5);
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glDrawArrays(GL_QUADS, 0, 4);
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glClientActiveTextureARB(GL_TEXTURE0_ARB);
        glDisableClientState(GL_VERTEX_ARRAY);
        glDisable(GL_VERTEX_PROGRAM_ARB);
    }
    while (glGetError() != GL_NO_ERROR)
        ;
    ct_frame("t57_0");
    glDeleteProgramsARB(1, &vp1), glDeleteProgramsARB(1, &fp1), glDeleteProgramsARB(1, &vp3);
    glDeleteProgramsARB(units, fpu);
    glDeleteTextures(16, tex);
}
