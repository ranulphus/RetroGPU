/* t83: GL_EXT_fog_coord: fog from a coordinate each vertex carries, not its depth (NFSIISE's Glide fog table: NFS II
 * SE through Glide on OpenGL). The coordinate as given, its sign too (the extension's c; Mesa draws it so).
 * t83_0: NFSIISE's way exactly: the entry point from GetProcAddress, glFogi(GL_FOG_COORDINATE_SOURCE,
 *        GL_FOG_COORDINATE) by GL 1.4's names, GL_LINEAR from 0 to 1 set by glFogf, GL_FOG_HINT GL_FASTEST, a glOrtho
 *        with rows going down, triangles in immediate mode with a colour, a coordinate, glTexCoord4f and glVertex3f
 *        (x, y, 1/w) a vertex: a textured road whose coordinates grow with its distance from a fog table; untextured
 *        fans; a triangle past 1 everywhere (all fog), one of negative coordinates (no fog: the factor past 1, from
 *        the corner of -0.6 to the edge of -0.1); GL_LINEAR from 0.25 to 0.75. (glTexCoord4f's q 1: NFSIISE's q is
 *        the vertex's 1/w, divided per pixel by Mesa, at the vertices by DOS-GL, gl_state.h's tex_proj.)
 * t83_1: a floor in perspective whose coordinates run against its depth (fogged near, clear far): GL_EXP by immediate
 *        mode, GL_EXP2 by glDrawArrays from an array of floats, GL_LINEAR by glDrawElements from an array of doubles
 *        with a stride, GL_EXP by glArrayElement, GL_EXP2 from a buffer object's array.
 * t83_2: display lists, compiled while the source is the depth and played with it the coordinate: one of immediate
 *        mode, one of glDrawElements over a few of a hundred vertices, both after the current coordinate and the
 *        arrays changed; GL_FOG_BIT pushed, the source, mode and enable changed and popped (a list played again: the
 *        mode and enable as they were; the source the test's own check, as Mesa's glPopAttrib leaves it out); two
 *        strips whose coordinates a vertex program reads as vertex.fogcoord (immediate mode, then arrays), where
 *        GL_ARB_vertex_program is offered (else drawn by the fixed function: the same frame); the source back to
 *        GL_FRAGMENT_DEPTH_EXT: t10's floor fogged by depth, with coordinates given that must not count.
 * The test's own checks: the queries (source, current coordinate, the array's state and pointer, the enable), the
 * push and pop, no GL errors. Skipped without the extension. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct_tex.h"
#include <GL/glext.h>
#include <math.h>
#include <string.h>

static void (*fogcoordf)(GLfloat);
static void (*fogcoordpointer)(GLenum, GLsizei, const GLvoid *);

static const GLfloat fogcol[4] = { 0.5f, 0.6f, 0.7f, 1 };

/* ---- t83_0: NFSIISE's Glide triangles -------------------------------------------------------------------------- */

static unsigned char fog_table[64];     /* (Glide's: a coordinate by w, 0..255) */

/* A vertex as NFSIISE's grDrawTriangle sends it: colour, fog coordinate from the table by w, glTexCoord4f, x, y, 1/w */
static void glide_vertex(float x, float y, float oow, float s, float t, float r, float g, float b)
{
    glColor4f(r, g, b, 1.0f);
    fogcoordf(fog_table[(unsigned)(1.0f / oow) & 63] / 255.0f);
    glTexCoord4f(s, t, 0.0f, 1.0f);
    glVertex3f(x, y, oow);
}

/* The road: rows from the bottom (w 1, no fog) to the top (w 12, nearly all), narrowing, two triangles a cell */
static void road(void)
{
    enum { ROWS = 8, COLS = 6 };
    int r, c;
    glBegin(GL_TRIANGLES);
    for (r = 0; r < ROWS; r++) {
        const float w0 = 1.0f + 11.0f * r / ROWS, w1 = 1.0f + 11.0f * (r + 1) / ROWS;
        const float y0 = 460.0f - 400.0f * r / ROWS, y1 = 460.0f - 400.0f * (r + 1) / ROWS;
        const float h0 = 170.0f - 120.0f * r / ROWS, h1 = 170.0f - 120.0f * (r + 1) / ROWS;
        for (c = 0; c < COLS; c++) {
            const float a = (float)c / COLS, b = (float)(c + 1) / COLS;
            const float xa0 = 180 - h0 + 2 * h0 * a, xb0 = 180 - h0 + 2 * h0 * b;
            const float xa1 = 180 - h1 + 2 * h1 * a, xb1 = 180 - h1 + 2 * h1 * b;
            const float s0 = a * 2, s1 = b * 2, t0 = r * 0.5f, t1 = (r + 1) * 0.5f;
            glide_vertex(xa0, y0, 1 / w0, s0, t0, 1.0f, 0.9f, 0.8f);
            glide_vertex(xb0, y0, 1 / w0, s1, t0, 0.9f, 1.0f, 0.8f);
            glide_vertex(xb1, y1, 1 / w1, s1, t1, 0.8f, 0.9f, 1.0f);
            glide_vertex(xa0, y0, 1 / w0, s0, t0, 1.0f, 0.9f, 0.8f);
            glide_vertex(xb1, y1, 1 / w1, s1, t1, 0.8f, 0.9f, 1.0f);
            glide_vertex(xa1, y1, 1 / w1, s0, t1, 1.0f, 1.0f, 1.0f);
        }
    }
    glEnd();
}

/* An untextured triangle with its three coordinates */
static void tri(float x0, float y0, float f0, float x1, float y1, float f1, float x2, float y2, float f2)
{
    glBegin(GL_TRIANGLES);
    glColor3f(0.9f, 0.3f, 0.2f); fogcoordf(f0); glVertex3f(x0, y0, 0.5f);
    glColor3f(0.2f, 0.9f, 0.3f); fogcoordf(f1); glVertex3f(x1, y1, 0.5f);
    glColor3f(0.2f, 0.3f, 0.9f); fogcoordf(f2); glVertex3f(x2, y2, 0.5f);
    glEnd();
}

static void frame0(void)
{
    GLuint tex;
    GLint src = 0;
    GLfloat cur = -1;
    int i;
    for (i = 0; i < 64; i++)
        fog_table[i] = (unsigned char)(255.0 * (1.0 - exp(-(i - 1) * 0.3)) + 0.5);
    fog_table[0] = 0;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, CT_H, 0, -1, 1);           /* (grClipWindow's: rows going down, z the vertices' 1/w) */
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.1f, 0.1f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glFogfv(GL_FOG_COLOR, fogcol);
    glEnable(GL_FOG);                           /* (grFogMode's GR_FOG_WITH_TABLE) */
    glFogi(GL_FOG_COORDINATE_SOURCE, GL_FOG_COORDINATE);
    glHint(GL_FOG_HINT, GL_FASTEST);
    glFogf(GL_FOG_MODE, GL_LINEAR);
    glFogf(GL_FOG_START, 0.0f);
    glFogf(GL_FOG_END, 1.0f);
    glGetIntegerv(GL_FOG_COORDINATE_SOURCE_EXT, &src);
    ct_check("source", src == GL_FOG_COORDINATE_EXT, "GL_FOG_COORDINATE_SOURCE_EXT %#x", (unsigned)src);
    tex = ct_texture(64, 64, 8, 0, GL_LINEAR, GL_REPEAT);
    glEnable(GL_TEXTURE_2D);
    road();
    glDisable(GL_TEXTURE_2D);
    /* untextured: a fan of coordinates 0 to 1 around a clear centre, a triangle past 1 (all fog), negative ones */
    glBegin(GL_TRIANGLE_FAN);
    glColor3f(1.0f, 0.8f, 0.2f); fogcoordf(0.0f); glVertex3f(470, 120, 1);
    for (i = 0; i <= 8; i++) {
        const float a = (float)i * 6.2831853f / 8;
        glColor3f(0.2f + 0.1f * i, 0.5f, 1.0f - 0.1f * i);
        fogcoordf((float)(i % 4) / 3.0f);
        glVertex3f(470 + 90 * cosf(a), 120 + 90 * sinf(a), 1);
    }
    glEnd();
    glGetFloatv(GL_CURRENT_FOG_COORDINATE_EXT, &cur);
    ct_check("current", cur == 0.0f, "GL_CURRENT_FOG_COORDINATE_EXT %g after the last vertex's 0", (double)cur);
    tri(380, 250, 1.0f, 470, 250, 1.5f, 425, 330, 3.0f);
    tri(490, 250, -0.6f, 580, 250, -0.1f, 535, 330, -0.35f);
    /* GL_LINEAR from 0.25 to 0.75: coordinates within it */
    glFogf(GL_FOG_START, 0.25f);
    glFogf(GL_FOG_END, 0.75f);
    tri(380, 360, 0.25f, 600, 360, 0.75f, 490, 460, 0.5f);
    glDeleteTextures(1, &tex);
    ct_frame("t83_0");
}

/* ---- t83_1: a floor in perspective, its coordinates against its depth ------------------------------------------ */

#define FN 4                                    /* the floor's rows (and columns) of quads */
static GLfloat fpos[(FN + 1) * (FN + 1)][3];
static GLfloat ffc[(FN + 1) * (FN + 1)];
static GLdouble fdc[(FN + 1) * (FN + 1)][2];    /* (a double, then a spare: a stride of 16) */
static GLubyte fcol[(FN + 1) * (FN + 1)][4];
static GLushort fidx[FN * FN * 6];

/* The floor from x0 to x1, 1.5 to 20 deep; its coordinate fmax at the near edge, 0 at the far one */
static void floor_make(float x0, float x1, float fmax)
{
    int i, j, k = 0;
    for (j = 0; j <= FN; j++)
        for (i = 0; i <= FN; i++) {
            const int v = j * (FN + 1) + i;
            fpos[v][0] = x0 + (x1 - x0) * i / FN, fpos[v][1] = -1, fpos[v][2] = -(1.5f + 18.5f * j / FN);
            ffc[v] = fmax * (float)(FN - j) / FN;
            fdc[v][0] = ffc[v], fdc[v][1] = -99.0;
            fcol[v][0] = 230, fcol[v][1] = (GLubyte)(120 + 25 * i), fcol[v][2] = 51, fcol[v][3] = 255;
        }
    for (j = 0; j < FN; j++)
        for (i = 0; i < FN; i++) {
            const GLushort a = (GLushort)(j * (FN + 1) + i), b = (GLushort)(a + 1), c = (GLushort)(a + FN + 2),
                           d = (GLushort)(a + FN + 1);
            fidx[k++] = a, fidx[k++] = b, fidx[k++] = c, fidx[k++] = a, fidx[k++] = c, fidx[k++] = d;
        }
}

static void frame1(void)
{
    GLint type = 0, stride = -1;
    GLvoid *ptr = NULL;
    GLuint buf;
    int i, j;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -0.75, 0.75, 1, 30);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClear(GL_COLOR_BUFFER_BIT);
    /* GL_EXP, immediate mode: quads */
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);
    glFogi(GL_FOG_MODE, GL_EXP);
    glFogf(GL_FOG_DENSITY, 0.7f);
    floor_make(-3.0f, -1.9f, 2.0f);
    glBegin(GL_QUADS);
    for (j = 0; j < FN; j++)
        for (i = 0; i < FN; i++) {
            const int v[4] = { j * (FN + 1) + i, j * (FN + 1) + i + 1, (j + 1) * (FN + 1) + i + 1,
                               (j + 1) * (FN + 1) + i };
            int k;
            for (k = 0; k < 4; k++) {
                glColor4ubv(fcol[v[k]]);
                fogcoordf(ffc[v[k]]);
                glVertex3fv(fpos[v[k]]);
            }
        }
    glEnd();
    /* GL_EXP2, glDrawArrays from an array of floats */
    glFogi(GL_FOG_MODE, GL_EXP2);
    glFogf(GL_FOG_DENSITY, 0.55f);
    floor_make(-1.8f, -0.7f, 2.0f);
    glVertexPointer(3, GL_FLOAT, 0, fpos);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, fcol);
    fogcoordpointer(GL_FLOAT, 0, ffc);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    ct_check("array-enabled", glIsEnabled(GL_FOG_COORDINATE_ARRAY_EXT) == GL_TRUE, "glIsEnabled");
    {
        static GLfloat tp[FN * FN * 6][3];
        static GLubyte tc[FN * FN * 6][4];
        static GLfloat tf[FN * FN * 6];
        for (i = 0; i < FN * FN * 6; i++) {
            memcpy(tp[i], fpos[fidx[i]], sizeof tp[i]);
            memcpy(tc[i], fcol[fidx[i]], sizeof tc[i]);
            tf[i] = ffc[fidx[i]];
        }
        glVertexPointer(3, GL_FLOAT, 0, tp);
        glColorPointer(4, GL_UNSIGNED_BYTE, 0, tc);
        fogcoordpointer(GL_FLOAT, 0, tf);
        glDrawArrays(GL_TRIANGLES, 0, FN * FN * 6);
    }
    /* GL_LINEAR, glDrawElements from an array of doubles with a stride */
    glFogi(GL_FOG_MODE, GL_LINEAR);
    glFogf(GL_FOG_START, 0.0f);
    glFogf(GL_FOG_END, 3.0f);
    floor_make(-0.6f, 0.5f, 2.0f);
    glVertexPointer(3, GL_FLOAT, 0, fpos);
    glColorPointer(4, GL_UNSIGNED_BYTE, 0, fcol);
    fogcoordpointer(GL_DOUBLE, (GLsizei)sizeof fdc[0], fdc);
    glGetIntegerv(GL_FOG_COORDINATE_ARRAY_TYPE_EXT, &type);
    glGetIntegerv(GL_FOG_COORDINATE_ARRAY_STRIDE_EXT, &stride);
    glGetPointerv(GL_FOG_COORDINATE_ARRAY_POINTER_EXT, &ptr);
    ct_check("array-state", type == GL_DOUBLE && stride == (GLint)sizeof fdc[0] && ptr == (GLvoid *)fdc,
             "type %#x stride %d pointer %s", (unsigned)type, (int)stride, ptr == (GLvoid *)fdc ? "as given" : "wrong");
    glDrawElements(GL_TRIANGLES, FN * FN * 6, GL_UNSIGNED_SHORT, fidx);
    /* GL_EXP, glArrayElement (the array of floats again) */
    glFogi(GL_FOG_MODE, GL_EXP);
    glFogf(GL_FOG_DENSITY, 0.7f);
    floor_make(0.6f, 1.7f, 2.0f);
    fogcoordpointer(GL_FLOAT, 0, ffc);
    glBegin(GL_TRIANGLES);
    for (i = 0; i < FN * FN * 6; i++)
        glArrayElement(fidx[i]);
    glEnd();
    /* GL_EXP2 from a buffer object's array (the positions and colours from memory) */
    glFogi(GL_FOG_MODE, GL_EXP2);
    glFogf(GL_FOG_DENSITY, 0.55f);
    floor_make(1.8f, 3.0f, 2.0f);
    glGenBuffersARB(1, &buf);
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, buf);
    glBufferDataARB(GL_ARRAY_BUFFER_ARB, (GLsizeiptrARB)sizeof ffc, ffc, GL_STATIC_DRAW_ARB);
    fogcoordpointer(GL_FLOAT, 0, (const GLvoid *)0);
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
    {
        GLint bound = 0;
        glGetIntegerv(GL_FOG_COORDINATE_ARRAY_BUFFER_BINDING_ARB, &bound);
        ct_check("array-buffer", bound == (GLint)buf, "GL_FOG_COORDINATE_ARRAY_BUFFER_BINDING_ARB %d", (int)bound);
    }
    glDrawElements(GL_TRIANGLES, FN * FN * 6, GL_UNSIGNED_SHORT, fidx);
    glDisableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDeleteBuffersARB(1, &buf);
    ct_check("array-disabled", glIsEnabled(GL_FOG_COORDINATE_ARRAY_EXT) == GL_FALSE, "glIsEnabled");
    ct_frame("t83_1");
}

/* ---- t83_2: display lists, GL_FOG_BIT, the depth again ---------------------------------------------------------- */

static GLfloat lpos[100][3], lfc[100], lcol[100][3];

/* GL_ARB_vertex_program's vertex.fogcoord to result.fogcoord (the source then doesn't count: set to the depth), where
 * offered; else the same strips by the fixed function from the coordinate: the frame alike either way. Two strips,
 * coordinates 0 to 1 along them: immediate mode, then glDrawArrays. */
static const char vp_fog[] =
    "!!ARBvp1.0\n"
    "PARAM mvp[4] = { state.matrix.mvp };\n"
    "DP4 result.position.x, mvp[0], vertex.position;\n"
    "DP4 result.position.y, mvp[1], vertex.position;\n"
    "DP4 result.position.z, mvp[2], vertex.position;\n"
    "DP4 result.position.w, mvp[3], vertex.position;\n"
    "MOV result.color, vertex.color;\n"
    "MOV result.fogcoord, vertex.fogcoord;\n"
    "END\n";

static void vp_strips(void)
{
    static GLfloat spos[18][3], sfc[18];
    GLuint prog = 0;
    int i, vp = ct_has("GL_ARB_vertex_program");
    if (vp) {
        glGenProgramsARB(1, &prog);
        glBindProgramARB(GL_VERTEX_PROGRAM_ARB, prog);
        glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(vp_fog), vp_fog);
        if (glGetError() != GL_NO_ERROR)
            ct_log("program error: %s", (const char *)glGetString(GL_PROGRAM_ERROR_STRING_ARB));
        glEnable(GL_VERTEX_PROGRAM_ARB);
        glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FRAGMENT_DEPTH_EXT);
    } else
        glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);
    glColor3f(0.2f, 0.8f, 0.9f);
    glBegin(GL_QUAD_STRIP);
    for (i = 0; i <= 8; i++) {
        fogcoordf((float)i / 8);
        glVertex3f(340.0f + 30 * i, 165, 0);
        glVertex3f(340.0f + 30 * i, 220, 0);
    }
    glEnd();
    for (i = 0; i <= 8; i++) {
        spos[2 * i][0] = spos[2 * i + 1][0] = 340.0f + 30 * i;
        spos[2 * i][1] = 235, spos[2 * i + 1][1] = 290, spos[2 * i][2] = spos[2 * i + 1][2] = 0;
        sfc[2 * i] = sfc[2 * i + 1] = 1.0f - (float)i / 8;
    }
    glColor3f(0.9f, 0.8f, 0.2f);
    glVertexPointer(3, GL_FLOAT, 0, spos);
    fogcoordpointer(GL_FLOAT, 0, sfc);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    glDrawArrays(GL_QUAD_STRIP, 0, 18);
    glDisableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    glDisableClientState(GL_VERTEX_ARRAY);
    if (vp) {
        glDisable(GL_VERTEX_PROGRAM_ARB);
        glDeleteProgramsARB(1, &prog);
    }
}

static void frame2(void)
{
    static const GLushort sparse[6] = { 0, 50, 99, 0, 99, 25 };
    GLuint lists;
    GLint src = 0, mode = 0;
    int i;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, CT_H, 0, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClear(GL_COLOR_BUFFER_BIT);
    glFogi(GL_FOG_MODE, GL_LINEAR);
    glFogf(GL_FOG_START, 0.0f);
    glFogf(GL_FOG_END, 1.0f);
    /* compiled while the source is the depth (and fog off): the coordinates kept all the same */
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FRAGMENT_DEPTH_EXT);
    glDisable(GL_FOG);
    lists = glGenLists(2);
    glNewList(lists, GL_COMPILE);
    glBegin(GL_TRIANGLE_STRIP);
    for (i = 0; i <= 8; i++) {
        glColor3f(1.0f, 0.4f + 0.05f * i, 0.2f);
        fogcoordf((float)i / 8);
        glVertex3f(40.0f + 30 * i, 40, 0);
        fogcoordf(1.0f - (float)i / 8);
        glVertex3f(40.0f + 30 * i, 140, 0);
    }
    glEnd();
    glEndList();
    for (i = 0; i < 100; i++) {                 /* (a hundred vertices, the list's draw using three of them) */
        lpos[i][0] = 340.0f + 2.8f * i, lpos[i][1] = 40.0f + (i == 25 ? 100.0f : i == 50 ? -30.0f : 50.0f);
        lpos[i][2] = 0;
        lfc[i] = i == 0 ? 0.0f : i == 25 ? 0.5f : i == 50 ? 0.9f : i == 99 ? 0.3f : 5.0f;
        lcol[i][0] = 0.3f, lcol[i][1] = 0.9f, lcol[i][2] = i == 50 ? 0.9f : 0.4f;
    }
    lpos[0][1] = 140, lpos[99][1] = 140;
    glVertexPointer(3, GL_FLOAT, 0, lpos);
    fogcoordpointer(GL_FLOAT, 0, lfc);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    glColorPointer(3, GL_FLOAT, 0, lcol);       /* (a colour array: a disabled one's colour is the current one when
                                                 * the list plays, by GL's rules, and when it was compiled in DOS-GL) */
    glEnableClientState(GL_COLOR_ARRAY);
    glNewList(lists + 1, GL_COMPILE);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, sparse);
    glEndList();
    glDisableClientState(GL_COLOR_ARRAY);
    /* the current coordinate and the arrays changed: the lists keep theirs */
    for (i = 0; i < 100; i++)
        lfc[i] = 0.0f;
    glDisableClientState(GL_FOG_COORDINATE_ARRAY_EXT);
    glDisableClientState(GL_VERTEX_ARRAY);
    fogcoordf(1.0f);
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);
    glEnable(GL_FOG);
    glCallList(lists);
    glCallList(lists + 1);
    /* GL_FOG_BIT: the source and mode changed and put back; the immediate list again, lower down */
    glPushAttrib(GL_FOG_BIT);
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FRAGMENT_DEPTH_EXT);
    glFogi(GL_FOG_MODE, GL_EXP2);
    glDisable(GL_FOG);
    glPopAttrib();
    glGetIntegerv(GL_FOG_COORDINATE_SOURCE_EXT, &src);
    glGetIntegerv(GL_FOG_MODE, &mode);
    ct_check("pop", src == GL_FOG_COORDINATE_EXT && mode == GL_LINEAR && glIsEnabled(GL_FOG),
             "after glPopAttrib: source %#x mode %#x fog %d", (unsigned)src, (unsigned)mode, (int)glIsEnabled(GL_FOG));
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FOG_COORDINATE_EXT);    /* (Mesa's pop leaves the source as it was) */
    glTranslatef(0, 150, 0);
    glCallList(lists);
    glLoadIdentity();
    glDeleteLists(lists, 2);
    vp_strips();
    /* the depth again: t10's linear floor, with coordinates given that don't count */
    glFogi(GL_FOG_COORDINATE_SOURCE_EXT, GL_FRAGMENT_DEPTH_EXT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -0.75, 0.75, 1, 30);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glFogf(GL_FOG_START, 2);
    glFogf(GL_FOG_END, 15);
    glBegin(GL_QUADS);
    glColor3f(0.9f, 0.6f, 0.2f);
    fogcoordf(0.0f); glVertex3f(-1.5f, -1, -1.5f);
    fogcoordf(9.0f); glVertex3f(1.5f, -1, -1.5f);
    fogcoordf(0.0f); glVertex3f(1.5f, -1, -20);
    fogcoordf(9.0f); glVertex3f(-1.5f, -1, -20);
    glEnd();
    glDisable(GL_FOG);
    ct_frame("t83_2");
}

void ct_run(void)
{
    GLenum e;
    if (!ct_has("GL_EXT_fog_coord")) {
        ct_log("CT-SKIP no GL_EXT_fog_coord");
        return;
    }
    fogcoordf = (void (*)(GLfloat))ct_proc("glFogCoordfEXT");     /* (as NFSIISE: SDL_GL_GetProcAddress) */
    fogcoordpointer = (void (*)(GLenum, GLsizei, const GLvoid *))ct_proc("glFogCoordPointerEXT");
    if (!fogcoordf || !fogcoordpointer) {
        ct_check("procs", 0, "glFogCoordfEXT %p, glFogCoordPointerEXT %p", (void *)fogcoordf, (void *)fogcoordpointer);
        return;
    }
    frame0();
    e = glGetError();
    ct_check("errors-0", e == GL_NO_ERROR, "glGetError %#x", (unsigned)e);
    frame1();
    e = glGetError();
    ct_check("errors-1", e == GL_NO_ERROR, "glGetError %#x", (unsigned)e);
    frame2();
    e = glGetError();
    ct_check("errors-2", e == GL_NO_ERROR, "glGetError %#x", (unsigned)e);
}
