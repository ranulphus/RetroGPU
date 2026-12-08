/* t55: GL_ARB_vertex_program (D7). Four panels in one frame (t55_0):
 * 1. a grid from arrays through a program: the MVP's rows, a shift from program.env[2], the colour a generic
 *    attribute (unsigned bytes, normalised) times program.local[1];
 * 2. quads in immediate mode, each vertex's palette index a generic attribute (glVertexAttrib1fARB), the colour read
 *    by relative addressing (ARL) from a parameter array;
 * 3. a fixed-function quad, then the same quad again under ARB_position_invariant with GL_EQUAL: the program's
 *    colour (the program matrix 0 applied to the vertex colour, plus state.lightprod[0].front.ambient) must cover
 *    every pixel the first pass drew (multipass);
 * 4. a perspective quad whose texture coordinates come from the program (vertex.texcoord scaled by a literal),
 *    textured by the fixed function, with the fog coordinate the program's (result.fogcoord) under linear fog.
 * Skipped without the extension. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct_tex.h"
#include <GL/glext.h>
#include <string.h>

static GLuint load(const char *s)
{
    GLuint p;
    glGenProgramsARB(1, &p);
    glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p);
    glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(s), s);
    if (glGetError() != GL_NO_ERROR) {
        GLint pos;
        glGetIntegerv(GL_PROGRAM_ERROR_POSITION_ARB, &pos);
        ct_log("program error at %d: %s", (int)pos, (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
    }
    return p;
}

static const char vp_grid[] =
    "!!ARBvp1.0\n"
    "ATTRIB pos = vertex.position;\n"
    "ATTRIB col = vertex.attrib[3];\n"
    "PARAM mvp[4] = { state.matrix.mvp };\n"
    "PARAM tint = program.local[1];\n"
    "PARAM shift = program.env[2];\n"
    "TEMP p;\n"
    "ADD p, pos, shift;\n"
    "DP4 result.position.x, mvp[0], p;\n"
    "DP4 result.position.y, mvp[1], p;\n"
    "DP4 result.position.z, mvp[2], p;\n"
    "DP4 result.position.w, mvp[3], p;\n"
    "MUL result.color, col, tint;\n"
    "END\n";

static const char vp_palette[] =
    "!!ARBvp1.0\n"
    "PARAM pal[4] = { {1,0,0,1}, {0,1,0,1}, {0,0,1,1}, {1,1,0,1} };\n"
    "ADDRESS a;\n"
    "ARL a.x, vertex.attrib[5].x;\n"
    "MOV result.color, pal[a.x];\n"
    "DP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\n"
    "DP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n"
    "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\n"
    "DP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\n"
    "END\n";

static const char vp_inv[] =
    "!!ARBvp1.0\n"
    "OPTION ARB_position_invariant;\n"
    "PARAM m[4] = { state.matrix.program[0] };\n"
    "PARAM amb = state.lightprod[0].front.ambient;\n"
    "TEMP c;\n"
    "DP4 c.x, m[0], vertex.color;\n"
    "DP4 c.y, m[1], vertex.color;\n"
    "DP4 c.z, m[2], vertex.color;\n"
    "ADD result.color.xyz, c, amb;\n"
    "MOV result.color.w, 1.0;\n"
    "END\n";

static const char vp_tex[] =
    "!!ARBvp1.0\n"
    "DP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\n"
    "DP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n"
    "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\n"
    "DP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\n"
    "MUL result.texcoord[0], vertex.texcoord[0], {3, 2, 1, 1};\n"
    "MOV result.color, vertex.color;\n"
    "TEMP f;\n"
    "DP4 f.x, state.matrix.modelview.row[2], vertex.position;\n"
    "MUL result.fogcoord.x, f.x, -1;\n"
    "END\n";

void ct_run(void)
{
    static GLfloat pos[11 * 11 * 3];
    static GLubyte col[11 * 11 * 4];
    static GLushort idx[10 * 10 * 6];
    GLuint p1, p2, p3, p4;
    int i, j, n;
    if (!ct_has("GL_ARB_vertex_program")) {
        ct_log("CT-SKIP no GL_ARB_vertex_program");
        return;
    }
    glClearColor(0.1f, 0.1f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -10, 10);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    /* 1. The grid: arrays, a generic attribute's bytes, env and local parameters */
    for (j = 0; j <= 10; j++)
        for (i = 0; i <= 10; i++) {
            n = j * 11 + i;
            pos[n * 3] = 20 + i * 26.0f, pos[n * 3 + 1] = 250 + j * 20.0f + (i & 1) * 3.0f, pos[n * 3 + 2] = 0;
            col[n * 4] = (GLubyte)(i * 25), col[n * 4 + 1] = (GLubyte)(j * 25), col[n * 4 + 2] = (GLubyte)(255 - i * 20);
            col[n * 4 + 3] = 255;
        }
    for (j = n = 0; j < 10; j++)
        for (i = 0; i < 10; i++) {
            const GLushort a = (GLushort)(j * 11 + i);
            idx[n++] = a, idx[n++] = (GLushort)(a + 1), idx[n++] = (GLushort)(a + 12);
            idx[n++] = a, idx[n++] = (GLushort)(a + 12), idx[n++] = (GLushort)(a + 11);
        }
    p1 = load(vp_grid);
    glProgramLocalParameter4fARB(GL_VERTEX_PROGRAM_ARB, 1, 1.0f, 0.8f, 0.9f, 1.0f);
    glProgramEnvParameter4fARB(GL_VERTEX_PROGRAM_ARB, 2, 5.0f, -10.0f, 0.0f, 0.0f);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(3, GL_FLOAT, 0, pos);
    glVertexAttribPointerARB(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, 0, col);
    glEnableVertexAttribArrayARB(3);
    glDrawElements(GL_TRIANGLES, n, GL_UNSIGNED_SHORT, idx);
    glDisableVertexAttribArrayARB(3);
    glDisableClientState(GL_VERTEX_ARRAY);

    /* 2. Immediate mode: the palette index per vertex, ARL */
    p2 = load(vp_palette);
    glBegin(GL_QUADS);
    for (i = 0; i < 4; i++) {
        const float x = 340 + i * 70.0f;
        glVertexAttrib1fARB(5, (float)i + 0.3f);
        glVertex2f(x, 260);
        glVertex2f(x + 60, 260);
        glVertexAttrib1fARB(5, (float)(3 - i) + 0.9f);
        glVertex2f(x + 60, 450);
        glVertex2f(x, 450);
    }
    glEnd();
    glDisable(GL_VERTEX_PROGRAM_ARB);

    /* 3. Multipass: the fixed function's quad, then ARB_position_invariant's with GL_EQUAL */
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glColor3f(0.5f, 0.5f, 0.5f);
    glBegin(GL_TRIANGLES);
    glVertex3f(30, 20, 0.3f); glVertex3f(290, 40, -0.6f); glVertex3f(250, 220, 0.9f);
    glVertex3f(30, 20, 0.3f); glVertex3f(250, 220, 0.9f); glVertex3f(40, 200, -0.2f);
    glEnd();
    {
        static const GLfloat swap_rb[16] = { 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1 };   /* (r <-> b) */
        static const GLfloat amb[4] = { 0.2f, 0.1f, 0.0f, 1.0f }, mat[4] = { 1, 1, 1, 1 };
        glMatrixMode(GL_MATRIX0_ARB);
        glLoadMatrixf(swap_rb);
        glMatrixMode(GL_MODELVIEW);
        glLightfv(GL_LIGHT0, GL_AMBIENT, amb);
        glMaterialfv(GL_FRONT, GL_AMBIENT, mat);
    }
    p3 = load(vp_inv);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glDepthFunc(GL_EQUAL);
    glColor3f(0.7f, 0.2f, 0.1f);
    glBegin(GL_TRIANGLES);
    glVertex3f(30, 20, 0.3f); glVertex3f(290, 40, -0.6f); glVertex3f(250, 220, 0.9f);
    glVertex3f(30, 20, 0.3f); glVertex3f(250, 220, 0.9f); glVertex3f(40, 200, -0.2f);
    glEnd();
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);

    /* 4. Perspective: the program's texture coordinates and fog coordinate, the fixed function's fragments */
    glViewport(320, 0, 320, 240);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -0.75, 0.75, 1, 20);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    ct_texture(64, 64, 8, 0, GL_LINEAR, GL_REPEAT);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    {
        static const GLfloat fc[4] = { 0.3f, 0.3f, 0.4f, 1 };
        glFogi(GL_FOG_MODE, GL_LINEAR);
        glFogf(GL_FOG_START, 2.0f);
        glFogf(GL_FOG_END, 12.0f);
        glFogfv(GL_FOG_COLOR, fc);
        glEnable(GL_FOG);
    }
    p4 = load(vp_tex);
    glEnable(GL_VERTEX_PROGRAM_ARB);
    glColor3f(1, 1, 1);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex3f(-3, -1, -2);
    glTexCoord2f(1, 0); glVertex3f(3, -1, -2);
    glTexCoord2f(1, 1); glVertex3f(3, -1, -16);
    glTexCoord2f(0, 1); glVertex3f(-3, -1, -16);
    glEnd();
    glDisable(GL_VERTEX_PROGRAM_ARB);
    glDisable(GL_FOG);
    glDisable(GL_TEXTURE_2D);
    glViewport(0, 0, CT_W, CT_H);
    ct_frame("t55_0");
    glDeleteProgramsARB(1, &p1), glDeleteProgramsARB(1, &p2), glDeleteProgramsARB(1, &p3), glDeleteProgramsARB(1, &p4);
}
