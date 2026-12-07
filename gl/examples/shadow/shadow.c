/* shadow - D10's shadow map as a program draws one each frame (gl/docs/dx9.md): a depth-only framebuffer object
 * (a DEPTH_COMPONENT24 texture, --map N texels a side, 1024 by default) drawn from a sun turning about the scene; the
 * scene from the camera; the ground again with GL_LEQUAL, eye-linear S/T/R/Q through the texture matrix, the
 * compare read as luminance through GL_BLEND, multiplied onto the frame (Fifth Wheel's ULTRA pass). The scene: a
 * ground of 16x16 quads and 24 boxes in rows. --frames N, --bench (vsync off, the frames a second as HX-STAT lines:
 * with the shadow, then the same frames without the map's two passes), --noshadow. */
#define GL_GLEXT_PROTOTYPES 1
#include "hx.h"
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/dosgl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int map_size = 1024;
static GLuint map_tex, fbo;

static void look_at(float m[16], const float e[3], const float c[3])
{
    float f[3] = { c[0] - e[0], c[1] - e[1], c[2] - e[2] }, up[3] = { 0, 1, 0 }, s[3], u[3], n;
    int i;
    n = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (i = 0; i < 3; i++)
        f[i] /= n;
    s[0] = f[1] * up[2] - f[2] * up[1], s[1] = f[2] * up[0] - f[0] * up[2], s[2] = f[0] * up[1] - f[1] * up[0];
    n = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (i = 0; i < 3; i++)
        s[i] /= n;
    u[0] = s[1] * f[2] - s[2] * f[1], u[1] = s[2] * f[0] - s[0] * f[2], u[2] = s[0] * f[1] - s[1] * f[0];
    memset(m, 0, 16 * sizeof *m);
    m[0] = s[0], m[4] = s[1], m[8] = s[2], m[1] = u[0], m[5] = u[1], m[9] = u[2];
    m[2] = -f[0], m[6] = -f[1], m[10] = -f[2];
    m[12] = -(s[0] * e[0] + s[1] * e[1] + s[2] * e[2]);
    m[13] = -(u[0] * e[0] + u[1] * e[1] + u[2] * e[2]);
    m[14] = f[0] * e[0] + f[1] * e[1] + f[2] * e[2];
    m[15] = 1;
}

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

static void box(float x, float z, float hx, float hy, float hz, int colour, int k)
{
    static const float v[8][3] = { { -1, 0, -1 }, { 1, 0, -1 }, { 1, 0, 1 }, { -1, 0, 1 },
                                   { -1, 2, -1 }, { 1, 2, -1 }, { 1, 2, 1 }, { -1, 2, 1 } };
    static const int f[6][4] = { { 0, 1, 2, 3 }, { 4, 7, 6, 5 }, { 0, 4, 5, 1 }, { 1, 5, 6, 2 }, { 2, 6, 7, 3 },
                                 { 3, 7, 4, 0 } };
    int i, j;
    glPushMatrix();
    glTranslatef(x, 0, z);
    glScalef(hx, hy, hz);
    glBegin(GL_QUADS);
    for (i = 0; i < 6; i++) {
        if (colour)
            glColor3f(0.9f - 0.08f * i, 0.35f + 0.05f * ((k + i) % 5), 0.25f + 0.1f * (k % 3));
        for (j = 0; j < 4; j++)
            glVertex3fv(v[f[i][j]]);
    }
    glEnd();
    glPopMatrix();
}

static void boxes(int colour)
{
    int i;
    for (i = 0; i < 24; i++)
        box(-9 + (i % 6) * 3.6f, -7 + (i / 6) * 4.5f, 0.6f + 0.2f * (i % 3), 0.5f + 0.25f * (i % 4), 0.9f, colour, i);
}

static void ground(int colour)
{
    int i, j;
    glBegin(GL_QUADS);
    for (j = 0; j < 16; j++)
        for (i = 0; i < 16; i++) {
            float x0 = -12 + i * 1.5f, z0 = -12 + j * 1.5f;
            if (colour)
                glColor3f(0.32f + 0.05f * ((i + j) & 1), 0.62f, 0.3f);
            glVertex3f(x0, 0, z0); glVertex3f(x0, 0, z0 + 1.5f); glVertex3f(x0 + 1.5f, 0, z0 + 1.5f);
            glVertex3f(x0 + 1.5f, 0, z0);
        }
    glEnd();
}

static void frame(int f, int shadows)
{
    static const GLfloat white[4] = { 1, 1, 1, 1 }, sp[4] = { 1, 0, 0, 0 }, tp[4] = { 0, 1, 0, 0 },
                         rp[4] = { 0, 0, 1, 0 }, qp[4] = { 0, 0, 0, 1 };
    float a = f * 0.02f, sun_e[3] = { 14 * cosf(a), 18, 14 * sinf(a) }, cen[3] = { 0, 0, 0 },
          cam_e[3] = { 4, 14, 20 }, sun_v[16], cam_v[16], cam_i[16];
    look_at(sun_v, sun_e, cen);
    look_at(cam_v, cam_e, cen);
    rigid_inverse(cam_v, cam_i);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    if (shadows) {                              /* the map: the casters from the sun */
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fbo);
        glViewport(0, 0, map_size, map_size);
        glClear(GL_DEPTH_BUFFER_BIT);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity();
        glOrtho(-15, 15, -15, 15, 2, 50);
        glMatrixMode(GL_MODELVIEW);
        glLoadMatrixf(sun_v);
        boxes(0);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    }
    glViewport(0, 0, 640, 480);
    glClearColor(0.55f, 0.7f, 0.9f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glFrustum(-0.8, 0.8, -0.6, 0.6, 1.5, 80);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(cam_v);
    ground(1);
    boxes(1);
    if (!shadows)
        return;
    glLoadIdentity();                           /* (the eye planes under the identity) */
    glTexGenfv(GL_S, GL_EYE_PLANE, sp);
    glTexGenfv(GL_T, GL_EYE_PLANE, tp);
    glTexGenfv(GL_R, GL_EYE_PLANE, rp);
    glTexGenfv(GL_Q, GL_EYE_PLANE, qp);
    glEnable(GL_TEXTURE_GEN_S);
    glEnable(GL_TEXTURE_GEN_T);
    glEnable(GL_TEXTURE_GEN_R);
    glEnable(GL_TEXTURE_GEN_Q);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glTranslatef(0.5f, 0.5f, 0.5f);
    glScalef(0.5f, 0.5f, 0.5f);
    glOrtho(-15, 15, -15, 15, 2, 50);
    glMultMatrixf(sun_v);
    glMultMatrixf(cam_i);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(cam_v);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, map_tex);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_BLEND);
    glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, white);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ZERO, GL_SRC_COLOR);
    glColor3f(0.6f, 0.6f, 0.6f);
    ground(0);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_TEXTURE_GEN_S);
    glDisable(GL_TEXTURE_GEN_T);
    glDisable(GL_TEXTURE_GEN_R);
    glDisable(GL_TEXTURE_GEN_Q);
    glMatrixMode(GL_TEXTURE);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
}

int main(int argc, char **argv)
{
    int f, i, bench = 0, shadows = 1, k;
    static const GLfloat white[4] = { 1, 1, 1, 1 };
    for (i = 1; i < argc; i++) {
        int drop = 1;
        if (!strcmp(argv[i], "--bench"))
            bench = 1;
        else if (!strcmp(argv[i], "--noshadow"))
            shadows = 0;
        else if (!strcmp(argv[i], "--map") && i + 1 < argc)
            map_size = atoi(argv[i + 1]), drop = 2;
        else
            drop = 0;
        if (drop) {
            memmove(&argv[i], &argv[i + drop], (size_t)(argc - i - drop + 1) * sizeof *argv);
            argc -= drop, i--;
        }
    }
    hx_init(argc, argv, "shadow");
    if (dglInit(NULL) != 0) {
        hx_test("init", 0, "%s", dglGetErrorString());
        hx_done(HX_INIT_FAILED);
    }
    if (bench)
        dglSetVSync(0);
    if (shadows) {
        const char *ext = (const char *)glGetString(GL_EXTENSIONS);
        if (!strstr(ext, "GL_EXT_framebuffer_object ") || !strstr(ext, "GL_ARB_shadow ") ||
            !strstr(ext, "GL_ARB_texture_border_clamp ")) {
            hx_log("SHADOW no framebuffer objects, ARB_shadow or border clamp here: drawn without the map");
            shadows = 0;
        }
    }
    if (shadows) {
        glGenTextures(1, &map_tex);
        glBindTexture(GL_TEXTURE_2D, map_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, map_size, map_size, 0, GL_DEPTH_COMPONENT,
                     GL_UNSIGNED_INT, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_ARB);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER_ARB);
        glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, white);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE_ARB, GL_COMPARE_R_TO_TEXTURE_ARB);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC_ARB, GL_LEQUAL);
        glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_LUMINANCE);
        glGenFramebuffersEXT(1, &fbo);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fbo);
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_DEPTH_ATTACHMENT_EXT, GL_TEXTURE_2D, map_tex, 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        hx_test("fbo", glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) == GL_FRAMEBUFFER_COMPLETE_EXT, "map %dx%d",
                map_size, map_size);
        glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    }
    for (k = 0; k < (bench && shadows ? 2 : 1); k++) {
        uclock_t t0 = uclock();
        int sh = k == 0 ? shadows : 0;
        for (f = 0; f < hx_args.frames; f++) {
            frame(f, sh);
            if (f < hx_args.frames - 1 || k + 1 < (bench && shadows ? 2 : 1))
                dglSwapBuffers();
        }
        if (bench) {
            double s = (double)(uclock() - t0) / UCLOCKS_PER_SEC;
            hx_stat("bench %s frames=%d seconds=%.2f fps=%.1f", sh ? "shadow" : "noshadow", f, s, f / (s > 0 ? s : 1));
        }
    }
    hx_test("gl-errors", glGetError() == GL_NO_ERROR, "");
    dglSwapBuffers();
    hx_snap_screen("shadow");
    dglShutdown();
    hx_done(0);
    return 0;
}
