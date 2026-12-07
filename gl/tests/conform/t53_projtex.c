/* t53: projective texture coordinates divided at each pixel (D10; GL 1.1 itself: the coordinates' q). A floor of two
 * triangles in perspective with a checker projected onto it from a projector above and to one side: object-linear
 * texgen on S, T, R and Q, the texture matrix a bias times the projector's frustum and view. Divided per vertex the
 * checker would bend along the triangles' shared edge; per pixel its lines stay straight. Then a quad of two
 * triangles with plain (s, t) coordinates through a projective texture matrix (q = 1 + 0.8 s: a keystone). Frame
 * t53_0. Only where the renderer divides by q at each pixel (the manifest's renderers). */
#include "ct_tex.h"
#include <math.h>

/* A view matrix (column-major, as GL's) looking from e at c, up y. */
static void look_at(float m[16], const float e[3], const float c[3])
{
    float f[3] = { c[0] - e[0], c[1] - e[1], c[2] - e[2] }, up[3] = { 0, 1, 0 }, s[3], u[3], n;
    int i;
    n = (float)sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (i = 0; i < 3; i++)
        f[i] /= n;
    s[0] = f[1] * up[2] - f[2] * up[1], s[1] = f[2] * up[0] - f[0] * up[2], s[2] = f[0] * up[1] - f[1] * up[0];
    n = (float)sqrt(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (i = 0; i < 3; i++)
        s[i] /= n;
    u[0] = s[1] * f[2] - s[2] * f[1], u[1] = s[2] * f[0] - s[0] * f[2], u[2] = s[0] * f[1] - s[1] * f[0];
    for (i = 0; i < 16; i++)
        m[i] = 0;
    m[0] = s[0], m[4] = s[1], m[8] = s[2];
    m[1] = u[0], m[5] = u[1], m[9] = u[2];
    m[2] = -f[0], m[6] = -f[1], m[10] = -f[2];
    m[12] = -(s[0] * e[0] + s[1] * e[1] + s[2] * e[2]);
    m[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]);
    m[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2];
    m[15] = 1;
}

void ct_run(void)
{
    static const GLfloat sp[4] = { 1, 0, 0, 0 }, tp[4] = { 0, 1, 0, 0 }, rp[4] = { 0, 0, 1, 0 }, qp[4] = { 0, 0, 0, 1 };
    static const float cam_e[3] = { 0, 4.5f, 7 }, cam_c[3] = { 0, 0, 0 }, prj_e[3] = { -3, 6, 2 }, prj_c[3] = { 0.5f, 0, -0.5f };
    float m[16];
    GLfloat km[16] = { 1, 0, 0, 0.8f, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    glClearColor(0.15f, 0.15f, 0.2f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    ct_texture(64, 64, 8, 0, GL_LINEAR, GL_CLAMP_TO_EDGE);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);

    /* The floor, the camera in perspective. */
    glViewport(0, 120, 640, 360);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.8, 0.8, -0.45, 0.45, 1, 30);
    glMatrixMode(GL_MODELVIEW);
    look_at(m, cam_e, cam_c);
    glLoadMatrixf(m);
    glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
    glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
    glTexGeni(GL_R, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
    glTexGeni(GL_Q, GL_TEXTURE_GEN_MODE, GL_OBJECT_LINEAR);
    glTexGenfv(GL_S, GL_OBJECT_PLANE, sp);
    glTexGenfv(GL_T, GL_OBJECT_PLANE, tp);
    glTexGenfv(GL_R, GL_OBJECT_PLANE, rp);
    glTexGenfv(GL_Q, GL_OBJECT_PLANE, qp);
    glEnable(GL_TEXTURE_GEN_S);
    glEnable(GL_TEXTURE_GEN_T);
    glEnable(GL_TEXTURE_GEN_R);
    glEnable(GL_TEXTURE_GEN_Q);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glTranslatef(0.5f, 0.5f, 0.5f);
    glScalef(0.5f, 0.5f, 0.5f);
    glFrustum(-0.6, 0.6, -0.6, 0.6, 1, 20);
    look_at(m, prj_e, prj_c);
    glMultMatrixf(m);
    glMatrixMode(GL_MODELVIEW);
    glColor3f(1, 1, 1);
    glBegin(GL_TRIANGLES);
    glVertex3f(-5, 0, -5); glVertex3f(-5, 0, 5); glVertex3f(5, 0, 5);
    glVertex3f(-5, 0, -5); glVertex3f(5, 0, 5); glVertex3f(5, 0, -5);
    glEnd();
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glDisable(GL_TEXTURE_GEN_R);
    glDisable(GL_TEXTURE_GEN_Q);

    /* A keystone: plain coordinates through a projective texture matrix. */
    glViewport(0, 0, 640, 120);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, 640, 0, 120, -1, 1);
    glMatrixMode(GL_TEXTURE);
    glLoadMatrixf(km);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glBegin(GL_TRIANGLES);
    glTexCoord2f(0, 0); glVertex2f(160, 10);
    glTexCoord2f(1, 0); glVertex2f(480, 10);
    glTexCoord2f(1, 1); glVertex2f(480, 110);
    glTexCoord2f(0, 0); glVertex2f(160, 10);
    glTexCoord2f(1, 1); glVertex2f(480, 110);
    glTexCoord2f(0, 1); glVertex2f(160, 110);
    glEnd();
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glDisable(GL_TEXTURE_2D);
    glViewport(0, 0, CT_W, CT_H);
    ct_frame("t53_0");
}
