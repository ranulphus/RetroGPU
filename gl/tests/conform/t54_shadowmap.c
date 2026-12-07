/* t54: a shadow map, the way GL 1.x programs make one (D10; Fifth Wheel's ULTRA and Echoes' Ultra): a 256x256
 * DEPTH_COMPONENT24 texture as a framebuffer object's only attachment (glDrawBuffer/glReadBuffer GL_NONE), drawn
 * from the sun (an orthographic view from above and to one side) with polygon offset; then the scene from the camera
 * in perspective, coloured; then the same geometry again with GL_EQUAL, the depth mask off, multiplied onto the frame
 * (glBlendFunc(GL_ZERO, GL_SRC_COLOR)): eye-linear texgen on S, T, R and Q (planes given under the identity), the
 * texture matrix a bias times the sun's projection and view times the camera's view inverted, the compare LEQUAL
 * read as luminance, GL_BLEND with the environment's colour white and the vertices grey 0.6 (in shadow 0.6, lit 1),
 * the border white (lit) beyond the map. The scene: a ground of 8x8 quads, a box on it, and a box floating beside it.
 * Frame t54_0. Then the map itself, compare off, as luminance: frame t54_1. Skipped without the extensions. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <math.h>

#define M 256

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

/* A rotation and translation's inverse (column-major). */
static void rigid_inverse(const float m[16], float o[16])
{
    int r, c;
    for (r = 0; r < 3; r++)
        for (c = 0; c < 3; c++)
            o[c * 4 + r] = m[r * 4 + c];
    for (r = 0; r < 3; r++)
        o[12 + r] = -(o[r] * m[12] + o[4 + r] * m[13] + o[8 + r] * m[14]);
    o[3] = o[7] = o[11] = 0, o[15] = 1;
}

static void box(float x, float y, float z, float hx, float hy, float hz, int colour)
{
    static const float n[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    int f;
    glPushMatrix();
    glTranslatef(x, y, z);
    glScalef(hx, hy, hz);
    glBegin(GL_QUADS);
    for (f = 0; f < 6; f++) {
        float a[3], b[3], c[3];
        int k = f / 2, k1 = (k + 1) % 3, k2 = (k + 2) % 3, sgn = n[f][k] > 0 ? 1 : -1;
        if (colour)
            glColor3f(0.85f - 0.1f * f, 0.45f + 0.08f * f, 0.3f);
        a[k] = b[k] = c[k] = (float)sgn;
        a[k1] = -1, a[k2] = -1;
        b[k1] = 1, b[k2] = -1;
        c[k1] = 1, c[k2] = 1;
        if (sgn > 0) {
            glVertex3fv(a); glVertex3fv(b); glVertex3fv(c);
            a[k1] = -1, a[k2] = 1;
            glVertex3fv(a);
        } else {
            float d[3];
            d[k] = (float)sgn, d[k1] = -1, d[k2] = 1;
            glVertex3fv(d); glVertex3fv(c); glVertex3fv(b); glVertex3fv(a);
        }
    }
    glEnd();
    glPopMatrix();
}

static void scene(int colour)
{
    int i, j;
    glBegin(GL_QUADS);
    for (j = 0; j < 8; j++)
        for (i = 0; i < 8; i++) {
            float x0 = -4 + i, z0 = -4 + j;
            if (colour)
                glColor3f(0.3f + 0.04f * ((i + j) & 1), 0.7f, 0.35f);
            glVertex3f(x0, 0, z0); glVertex3f(x0, 0, z0 + 1); glVertex3f(x0 + 1, 0, z0 + 1); glVertex3f(x0 + 1, 0, z0);
        }
    glEnd();
    box(0.5f, 0.75f, -0.5f, 0.75f, 0.75f, 0.75f, colour);
    box(-1.8f, 1.6f, 1.2f, 0.5f, 0.3f, 0.7f, colour);
}

void ct_run(void)
{
    static const GLfloat white[4] = { 1, 1, 1, 1 };
    static const GLfloat sp[4] = { 1, 0, 0, 0 }, tp[4] = { 0, 1, 0, 0 }, rp[4] = { 0, 0, 1, 0 }, qp[4] = { 0, 0, 0, 1 };
    static const float sun_e[3] = { 4, 8, 3 }, sun_c[3] = { 0, 0, 0 }, cam_e[3] = { 1.5f, 5, 7.5f }, cam_c[3] = { 0, 0, 0 };
    float sun_v[16], cam_v[16], cam_i[16];
    GLuint map, fb;
    GLenum st;
    if (!ct_has("GL_EXT_framebuffer_object") || !ct_has("GL_ARB_depth_texture") || !ct_has("GL_ARB_shadow") ||
        !ct_has("GL_ARB_texture_border_clamp")) {
        ct_log("CT-SKIP no GL_EXT_framebuffer_object, GL_ARB_depth_texture, GL_ARB_shadow or border clamp");
        return;
    }
    look_at(sun_v, sun_e, sun_c);
    look_at(cam_v, cam_e, cam_c);
    rigid_inverse(cam_v, cam_i);

    /* The map. */
    glGenTextures(1, &map);
    glBindTexture(GL_TEXTURE_2D, map);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, M, M, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_ARB);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER_ARB);
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, white);
    glGenFramebuffersEXT(1, &fb);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
    glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_TEXTURE_2D, map, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    st = glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT);
    glViewport(0, 0, M, M);
    glClear(GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(-5, 5, -5, 5, 1, 20);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(sun_v);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(2, 4);
    scene(0);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);

    /* The camera's pass. */
    glViewport(0, 0, CT_W, CT_H);
    glClearColor(0.5f, 0.6f, 0.8f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.8, 0.8, -0.6, 0.6, 1.5, 30);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(cam_v);
    scene(1);

    /* The shadow's pass. */
    glLoadIdentity();
    glTexGenfv(GL_S, GL_EYE_PLANE, sp);
    glTexGenfv(GL_T, GL_EYE_PLANE, tp);
    glTexGenfv(GL_R, GL_EYE_PLANE, rp);
    glTexGenfv(GL_Q, GL_EYE_PLANE, qp);
    glTexGeni(GL_S, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
    glTexGeni(GL_T, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
    glTexGeni(GL_R, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
    glTexGeni(GL_Q, GL_TEXTURE_GEN_MODE, GL_EYE_LINEAR);
    glEnable(GL_TEXTURE_GEN_S);
    glEnable(GL_TEXTURE_GEN_T);
    glEnable(GL_TEXTURE_GEN_R);
    glEnable(GL_TEXTURE_GEN_Q);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glTranslatef(0.5f, 0.5f, 0.5f);
    glScalef(0.5f, 0.5f, 0.5f);
    glOrtho(-5, 5, -5, 5, 1, 20);
    glMultMatrixf(sun_v);
    glMultMatrixf(cam_i);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(cam_v);
    glBindTexture(GL_TEXTURE_2D, map);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE_ARB, GL_COMPARE_R_TO_TEXTURE_ARB);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC_ARB, GL_LEQUAL);
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_LUMINANCE);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_BLEND);
    glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, white);
    glEnable(GL_TEXTURE_2D);
    glDepthFunc(GL_EQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ZERO, GL_SRC_COLOR);
    glColor3f(0.6f, 0.6f, 0.6f);
    scene(0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glDepthFunc(GL_LESS);
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glDisable(GL_TEXTURE_GEN_R);
    glDisable(GL_TEXTURE_GEN_Q);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_DEPTH_TEST);
    ct_frame("t54_0");

    /* The map itself, as luminance. */
    glClearColor(0.2f, 0.2f, 0.2f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE_ARB, GL_NONE);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glEnable(GL_TEXTURE_2D);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex2f(40, 100);
    glTexCoord2f(1, 0); glVertex2f(40 + M, 100);
    glTexCoord2f(1, 1); glVertex2f(40 + M, 100 + M);
    glTexCoord2f(0, 1); glVertex2f(40, 100 + M);
    glEnd();
    glDisable(GL_TEXTURE_2D);
    ct_frame("t54_1");
    ct_check("shadow-fbo", st == GL_FRAMEBUFFER_COMPLETE_EXT, "the depth-only framebuffer's status 0x%x", (unsigned)st);
    glDeleteFramebuffersEXT(1, &fb);
}
