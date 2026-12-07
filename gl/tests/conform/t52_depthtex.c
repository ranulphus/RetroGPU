/* t52: GL_ARB_depth_texture, GL_ARB_shadow, GL_EXT_shadow_funcs and GL_ARB_texture_border_clamp (D10). A 16x16
 * DEPTH_COMPONENT24 texture uploaded as floats, its depth (x + 0.5) / 16 across and a notch along the top rows (so a
 * mirrored or flipped texture shows), sampled NEAREST:
 *   - compare off, read as luminance, intensity (blended over red) and alpha (blended over green);
 *   - the eight compare functions with r = 0.5 (glTexCoord3f), white where the function passes;
 *   - GL_BLEND with the compare (Fifth Wheel's shadow pass: vertex grey 0.6, the environment's colour white);
 *   - border clamp with the compare: the border's depth 0.25 beyond the texture's edges; and a colour texture with
 *     a red border, both clamped to the border and coordinates from -0.5 to 1.5.
 * Frame t52_0. Then LINEAR on the compare (a card may filter the comparisons, 2x2, or the depths: per-card tolerance):
 * frame t52_1. Then a depth ramp drawn into the window's depth buffer (colour writes off), 64x64 of it copied into
 * a depth texture (glCopyTexImage2D) and shown as luminance, magnified: frame t52_2. Checks: GL_TEXTURE_DEPTH_SIZE
 * and the parameters read back; the uploaded depths read back (glGetTexImage, GL_FLOAT) within 2^-23; the copied
 * texture's depths against glReadPixels(GL_DEPTH_COMPONENT) of the same rectangle (z 0.9 near: depth 0.05). Skipped without the extensions. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <string.h>

#define D 16
static float depth[D * D];

static void quad(float x, float y, float w, float h, float s0, float t0, float s1, float t1, float r)
{
    glBegin(GL_QUADS);
    glTexCoord3f(s0, t0, r); glVertex2f(x, y);
    glTexCoord3f(s1, t0, r); glVertex2f(x + w, y);
    glTexCoord3f(s1, t1, r); glVertex2f(x + w, y + h);
    glTexCoord3f(s0, t1, r); glVertex2f(x, y + h);
    glEnd();
}

void ct_run(void)
{
    static const GLenum funcs[8] = { GL_NEVER, GL_LESS, GL_EQUAL, GL_LEQUAL, GL_GREATER, GL_NOTEQUAL, GL_GEQUAL,
                                     GL_ALWAYS };
    static const GLfloat white[4] = { 1, 1, 1, 1 }, quarter[4] = { 0.25f, 0.25f, 0.25f, 0.25f },
                         red[4] = { 1, 0, 0, 1 };
    static unsigned char col[D * D * 4];
    GLuint t, tc, tz;
    static float back[D * D], rd[64 * 64], gd[64 * 64];
    float worst = 0, worst2 = 0;
    GLint bits = -1, mode = -1, func = -1, cmp = -1;
    int x, y, i;
    if (!ct_has("GL_ARB_depth_texture") || !ct_has("GL_ARB_shadow") || !ct_has("GL_EXT_shadow_funcs") ||
        !ct_has("GL_ARB_texture_border_clamp")) {
        ct_log("CT-SKIP no GL_ARB_depth_texture, GL_ARB_shadow, GL_EXT_shadow_funcs or GL_ARB_texture_border_clamp");
        return;
    }
    for (y = 0; y < D; y++)
        for (x = 0; x < D; x++)
            depth[y * D + x] = y >= D - 3 && x < D / 4 ? 0.95f : (x + 0.5f) / D;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.2f, 0.2f, 0.4f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, D, D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depth);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glEnable(GL_TEXTURE_2D);

    /* Compare off: the depths as luminance (replace), intensity (blended over red), alpha (blended over green). */
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glColor3f(1, 1, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_LUMINANCE);
    quad(10, 380, 128, 90, 0, 0, 1, 1, 0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_TEXTURE_2D);
    glColor3f(1, 0, 0);
    quad(150, 380, 128, 90, 0, 0, 1, 1, 0);
    glColor3f(0, 1, 0);
    quad(290, 380, 128, 90, 0, 0, 1, 1, 0);
    glEnable(GL_TEXTURE_2D);
    glColor3f(1, 1, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_INTENSITY);
    quad(150, 380, 128, 90, 0, 0, 1, 1, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_ALPHA);
    glColor3f(1, 1, 1);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    quad(290, 380, 128, 90, 0, 0, 1, 1, 0);
    glDisable(GL_BLEND);

    /* The eight functions, r = 0.5: modulated with white, luminance. */
    glTexParameteri(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, GL_LUMINANCE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE_ARB, GL_COMPARE_R_TO_TEXTURE_ARB);
    for (i = 0; i < 8; i++) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC_ARB, (GLint)funcs[i]);
        quad(10 + (i % 4) * 155.0f, 270 - (i / 4) * 100.0f, 140, 90, 0, 0, 1, 1, 0.5f);
    }

    /* GL_BLEND with the compare: Fifth Wheel's shadow pass, grey 0.6 in shadow, white lit. */
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC_ARB, GL_LEQUAL);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_BLEND);
    glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, white);
    glColor3f(0.6f, 0.6f, 0.6f);
    quad(10, 60, 140, 90, 0, 0, 1, 1, 0.3f);

    /* Border clamp: the depth's border 0.25 (r 0.5 fails LEQUAL there), coordinates past the edges. */
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glColor3f(1, 1, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_ARB);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER_ARB);
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, quarter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC_ARB, GL_GEQUAL);
    quad(165, 60, 140, 90, -0.5f, -0.5f, 1.5f, 1.5f, 0.5f);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_DEPTH_TEXTURE_MODE_ARB, &mode);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC_ARB, &func);
    glGetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE_ARB, &cmp);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_DEPTH_SIZE_ARB, &bits);

    /* A colour texture with a red border. */
    for (i = 0; i < D * D; i++)
        col[i * 4] = (unsigned char)(i * 7), col[i * 4 + 1] = (unsigned char)(255 - i), col[i * 4 + 2] = 200,
        col[i * 4 + 3] = 255;
    glGenTextures(1, &tc);
    glBindTexture(GL_TEXTURE_2D, tc);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, D, D, 0, GL_RGBA, GL_UNSIGNED_BYTE, col);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_BORDER_ARB);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_BORDER_ARB);
    glTexParameterfv(GL_TEXTURE_2D, GL_TEXTURE_BORDER_COLOR, red);
    quad(320, 60, 140, 90, -0.5f, -0.5f, 1.5f, 1.5f, 0);
    glDisable(GL_TEXTURE_2D);
    ct_frame("t52_0");

    /* LINEAR on the compare. */
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC_ARB, GL_LEQUAL);
    quad(20, 100, 600, 280, 0, 0, 1, 1, 0.5f);
    glDisable(GL_TEXTURE_2D);
    ct_frame("t52_1");

    /* The uploaded depths read back. */
    glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, back);
    for (i = 0; i < D * D; i++) {
        float e = back[i] > depth[i] ? back[i] - depth[i] : depth[i] - back[i];
        if (e > worst)
            worst = e;
    }

    /* A depth ramp in the window's depth buffer, copied into a depth texture. */
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glBegin(GL_QUADS);
    glVertex3f(100, 100, 0.9f); glVertex3f(164, 100, -0.9f); glVertex3f(164, 164, -0.3f); glVertex3f(100, 164, 0.5f);
    glEnd();
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthFunc(GL_LESS);
    glDisable(GL_DEPTH_TEST);
    glReadPixels(100, 100, 64, 64, GL_DEPTH_COMPONENT, GL_FLOAT, rd);
    glGenTextures(1, &tz);
    glBindTexture(GL_TEXTURE_2D, tz);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, 100, 100, 64, 64, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, gd);
    for (i = 0; i < 64 * 64; i++) {
        float e = gd[i] > rd[i] ? gd[i] - rd[i] : rd[i] - gd[i];
        if (e > worst2)
            worst2 = e;
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    quad(200, 100, 256, 256, 0, 0, 1, 1, 0);
    glDisable(GL_TEXTURE_2D);
    ct_frame("t52_2");
    ct_check("depth-reads", worst < 1.0f / (1 << 23) && worst2 < 1.0f / (1 << 15) && rd[0] > 0.0f && rd[0] < 0.1f &&
                            rd[63] > 0.9f,
             "uploaded depths back within %.3g; copied ones against glReadPixels within %.3g; corners %.4f %.4f",
             worst, worst2, rd[0], rd[63]);
    ct_check("depth-state", bits >= 16 && mode == GL_LUMINANCE && func == GL_GEQUAL &&
                            cmp == GL_COMPARE_R_TO_TEXTURE_ARB,
             "depth size %d, mode 0x%x, function 0x%x, compare 0x%x", bits, (unsigned)mode, (unsigned)func,
             (unsigned)cmp);
}
