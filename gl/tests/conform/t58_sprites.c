/* t58: GL_ARB_point_sprite and GL_ARB_point_parameters (D9). Three panels in one frame (t58_0):
 * 1. sprites with GL_COORD_REPLACE_ARB on unit 0: a checker modulated by each point's colour, at two sizes (the
 *    texture's (s, t) running across each square, t from its top: the upper-left origin);
 * 2. sizes by distance in perspective (distance attenuation, clamped by GL_POINT_SIZE_MIN/MAX_ARB): a receding row of
 *    sprites without a texture, plain squares of the derived sizes;
 * 3. a vertex program's result.pointsize (GL_VERTEX_PROGRAM_POINT_SIZE_ARB) from a generic attribute, sprites
 *    textured, where GL_ARB_vertex_program is offered too.
 * Point centres sit a quarter pixel off the pixel grid so no square's edge lands on a pixel centre. The state's
 * round trips are the test's own checks. Skipped without the extensions. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct_tex.h"
#include <GL/glext.h>
#include <string.h>

static void (*point_f)(GLenum, GLfloat);
static void (*point_fv)(GLenum, const GLfloat *);

static const char vp_size[] =
    "!!ARBvp1.0\n"
    "DP4 result.position.x, state.matrix.mvp.row[0], vertex.position;\n"
    "DP4 result.position.y, state.matrix.mvp.row[1], vertex.position;\n"
    "DP4 result.position.z, state.matrix.mvp.row[2], vertex.position;\n"
    "DP4 result.position.w, state.matrix.mvp.row[3], vertex.position;\n"
    "MOV result.color, vertex.color;\n"
    "MOV result.pointsize.x, vertex.attrib[6].x;\n"
    "END\n";

void ct_run(void)
{
    GLfloat f[4];
    int i;
    if (!ct_has("GL_ARB_point_sprite") || !ct_has("GL_ARB_point_parameters")) {
        ct_log("CT-SKIP no GL_ARB_point_sprite or GL_ARB_point_parameters");
        return;
    }
    point_f = (void (*)(GLenum, GLfloat))ct_proc("glPointParameterfARB");
    point_fv = (void (*)(GLenum, const GLfloat *))ct_proc("glPointParameterfvARB");
    if (!point_f || !point_fv) {
        ct_log("CT-SKIP no glPointParameterfARB");
        return;
    }
    glClearColor(0.1f, 0.1f, 0.15f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    /* 1. Textured sprites */
    ct_texture(32, 32, 8, 0, GL_NEAREST, GL_REPEAT);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnable(GL_POINT_SPRITE_ARB);
    glTexEnvi(GL_POINT_SPRITE_ARB, GL_COORD_REPLACE_ARB, GL_TRUE);
    glPointSize(32);
    glBegin(GL_POINTS);
    for (i = 0; i < 5; i++) {
        glColor3f(i & 1 ? 1.0f : 0.4f, i & 2 ? 1.0f : 0.5f, i & 4 ? 0.3f : 1.0f);
        glVertex2f(40.25f + i * 50, 420.25f);
    }
    glEnd();
    glPointSize(13);
    glBegin(GL_POINTS);
    for (i = 0; i < 8; i++) {
        glColor3f(1, 1 - i * 0.1f, i * 0.12f);
        glVertex2f(30.25f + i * 30, 360.25f);
    }
    glEnd();
    glTexEnvi(GL_POINT_SPRITE_ARB, GL_COORD_REPLACE_ARB, GL_FALSE);
    glDisable(GL_TEXTURE_2D);

    /* 2. Sizes by distance: 60 / d from c = 0.01 (d the eye distance), clamped to 3..18 */
    glViewport(320, 240, 320, 240);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-1, 1, -0.75, 0.75, 1, 40);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    {
        static const GLfloat att[3] = { 0.0f, 0.0f, 0.01f };
        point_fv(GL_POINT_DISTANCE_ATTENUATION_ARB, att);
        point_f(GL_POINT_SIZE_MIN_ARB, 3.0f);
        point_f(GL_POINT_SIZE_MAX_ARB, 18.0f);
    }
    glPointSize(6);
    glBegin(GL_POINTS);
    for (i = 0; i < 12; i++) {
        const float z = -2.5f - i * 2.0f;
        glColor3f(0.2f + i * 0.06f, 0.9f - i * 0.05f, 0.3f);
        glVertex3f(-1.4f + i * 0.02f, -0.6f, z);
        glVertex3f(1.0f - i * 0.3f, 0.5f + i * 0.2f, z);
    }
    glEnd();
    glGetFloatv(GL_POINT_DISTANCE_ATTENUATION_ARB, f);
    ct_check("attenuation", f[0] == 0.0f && f[1] == 0.0f && f[2] == 0.01f, "the attenuation read back (%g %g %g)",
             (double)f[0], (double)f[1], (double)f[2]);
    glGetFloatv(GL_POINT_SIZE_MIN_ARB, f);
    ct_check("min", f[0] == 3.0f, "the minimum read back (%g)", (double)f[0]);
    glGetFloatv(GL_POINT_SIZE_MAX_ARB, f);
    ct_check("max", f[0] == 18.0f, "the maximum read back (%g)", (double)f[0]);
    {
        static const GLfloat one[3] = { 1.0f, 0.0f, 0.0f };
        point_fv(GL_POINT_DISTANCE_ATTENUATION_ARB, one);
        point_f(GL_POINT_SIZE_MIN_ARB, 0.0f);
        point_f(GL_POINT_SIZE_MAX_ARB, 64.0f);
    }
    glViewport(0, 0, CT_W, CT_H);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    /* 3. A vertex program's sizes */
    if (ct_has("GL_ARB_vertex_program")) {
        GLuint p;
        glGenProgramsARB(1, &p);
        glBindProgramARB(GL_VERTEX_PROGRAM_ARB, p);
        glProgramStringARB(GL_VERTEX_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(vp_size), vp_size);
        glEnable(GL_VERTEX_PROGRAM_ARB);
        glEnable(GL_VERTEX_PROGRAM_POINT_SIZE_ARB);
        glEnable(GL_TEXTURE_2D);
        glTexEnvi(GL_POINT_SPRITE_ARB, GL_COORD_REPLACE_ARB, GL_TRUE);
        glBegin(GL_POINTS);
        for (i = 0; i < 6; i++) {
            glColor3f(0.5f + i * 0.1f, 0.3f, 1.0f - i * 0.12f);
            glVertexAttrib1fARB(6, 6.0f + i * 7.0f);
            glVertex2f(40.25f + i * 48, 120.25f + i * 12);
        }
        glEnd();
        glTexEnvi(GL_POINT_SPRITE_ARB, GL_COORD_REPLACE_ARB, GL_FALSE);
        glDisable(GL_TEXTURE_2D);
        glDisable(GL_VERTEX_PROGRAM_POINT_SIZE_ARB);
        glDisable(GL_VERTEX_PROGRAM_ARB);
        glDeleteProgramsARB(1, &p);
    }
    glDisable(GL_POINT_SPRITE_ARB);
    ct_frame("t58_0");
}
