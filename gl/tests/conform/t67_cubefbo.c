/* t67: cube maps drawn into (each face a framebuffer object's colour attachment, D10b) and sampled. A 32x32 cube map,
 * each face cleared to its own colour with a triangle across it, then shown on two quads whose corners carry
 * direction vectors sweeping across the faces:
 * 1. the fixed function (GL_TEXTURE_CUBE_MAP_ARB enabled, glTexCoord3f directions);
 * 2. a fragment program's TEX ... CUBE (skipped without GL_ARB_fragment_program);
 * 3. a second cube map, uploaded, its levels generated (glGenerateMipmapEXT) and drawn small (a mipmap filter).
 * Frame t67_0. The test's own checks: each face's attachment complete, face +Y's texel read back. Skipped without
 * GL_EXT_framebuffer_object and GL_ARB_texture_cube_map. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdlib.h>
#include <string.h>

static const float fc[6][3] = { { 0.9f, 0.2f, 0.2f }, { 0.2f, 0.8f, 0.2f }, { 0.2f, 0.3f, 0.9f },
                                { 0.9f, 0.8f, 0.2f }, { 0.8f, 0.2f, 0.8f }, { 0.2f, 0.8f, 0.8f } };

static void ortho(int w, int h)
{
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, 0, h, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

/* A quad whose corners look along four directions round +Z, past every face's edge */
static void dirquad(float x, float y, float w, float h)
{
    static const float d[4][3] = { { -1.6f, -1.3f, 0.6f }, { 1.4f, -1.5f, -0.4f }, { 1.5f, 1.2f, 0.8f },
                                   { -1.2f, 1.6f, -0.9f } };
    static const int tri[6] = { 0, 1, 2, 0, 2, 3 };
    static const float c[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    int k;
    glBegin(GL_TRIANGLES);
    for (k = 0; k < 6; k++) {
        const int i = tri[k];
        glTexCoord3f(d[i][0], d[i][1], d[i][2]);
        glVertex2f(x + w * c[i][0], y + h * c[i][1]);
    }
    glEnd();
}

void ct_run(void)
{
    GLuint cube[2], fb;
    unsigned char *p, px[4];
    int f, ok = 1, i;
    if (!ct_has("GL_EXT_framebuffer_object") || !ct_has("GL_ARB_texture_cube_map")) {
        ct_log("CT-SKIP no GL_EXT_framebuffer_object/GL_ARB_texture_cube_map");
        return;
    }
    glGenTextures(2, cube);
    glGenFramebuffersEXT(1, &fb);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARB, cube[0]);
    for (f = 0; f < 6; f++)
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB + f, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARB, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARB, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARB, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARB, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, fb);
    for (f = 0; f < 6; f++) {
        glFramebufferTexture2DEXT(GL_FRAMEBUFFER_EXT, GL_COLOR_ATTACHMENT0_EXT, GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB + f,
                                  cube[0], 0);
        if (glCheckFramebufferStatusEXT(GL_FRAMEBUFFER_EXT) != GL_FRAMEBUFFER_COMPLETE_EXT) {
            ok = 0;
            continue;
        }
        ortho(32, 32);
        glClearColor(fc[f][0], fc[f][1], fc[f][2], 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glBegin(GL_TRIANGLES);
        glColor3f(1, 1, 1); glVertex2f(2, 2); glVertex2f(30, 8); glVertex2f(8, 30);
        glEnd();
    }
    glBindFramebufferEXT(GL_FRAMEBUFFER_EXT, 0);
    ct_check("complete", ok, "every face complete");
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARB, cube[0]);
    p = (unsigned char *)malloc(32 * 32 * 4);
    glGetTexImage(GL_TEXTURE_CUBE_MAP_POSITIVE_Y_ARB, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    memcpy(px, p + (31 * 32 + 31) * 4, 4);      /* (a corner the triangle misses) */
    ct_check("face+Y", px[0] < 70 && px[2] > 210, "face +Y texel %d %d %d", px[0], px[1], px[2]);

    glBindTexture(GL_TEXTURE_CUBE_MAP_ARB, cube[1]);   /* 3's: uploaded, generated */
    for (f = 0; f < 6; f++) {
        for (i = 0; i < 32 * 32; i++) {
            p[i * 4] = (unsigned char)(fc[f][0] * 255), p[i * 4 + 1] = (unsigned char)(((i ^ (i >> 5)) & 1) * 255);
            p[i * 4 + 2] = (unsigned char)(fc[f][2] * 255), p[i * 4 + 3] = 255;
        }
        glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X_ARB + f, 0, GL_RGBA, 32, 32, 0, GL_RGBA, GL_UNSIGNED_BYTE, p);
    }
    free(p);
    glGenerateMipmapEXT(GL_TEXTURE_CUBE_MAP_ARB);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARB, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    glTexParameteri(GL_TEXTURE_CUBE_MAP_ARB, GL_TEXTURE_MAG_FILTER, GL_NEAREST);

    ortho(CT_W, CT_H);
    glClearColor(0.12f, 0.12f, 0.12f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARB, cube[0]);
    glEnable(GL_TEXTURE_CUBE_MAP_ARB);
    dirquad(20, 240, 280, 220);                 /* 1 */
    glBindTexture(GL_TEXTURE_CUBE_MAP_ARB, cube[1]);
    dirquad(340, 20, 32, 24);                   /* 3: small, a level well down */
    dirquad(400, 20, 96, 72);
    glDisable(GL_TEXTURE_CUBE_MAP_ARB);
    if (ct_has("GL_ARB_fragment_program")) {    /* 2 */
        static const char fp[] = "!!ARBfp1.0\nTEX result.color, fragment.texcoord[0], texture[0], CUBE;\nEND\n";
        GLuint pr;
        glGenProgramsARB(1, &pr);
        glBindProgramARB(GL_FRAGMENT_PROGRAM_ARB, pr);
        glProgramStringARB(GL_FRAGMENT_PROGRAM_ARB, GL_PROGRAM_FORMAT_ASCII_ARB, (GLsizei)strlen(fp), fp);
        glBindTexture(GL_TEXTURE_CUBE_MAP_ARB, cube[0]);
        glEnable(GL_FRAGMENT_PROGRAM_ARB);
        dirquad(340, 240, 280, 220);
        glDisable(GL_FRAGMENT_PROGRAM_ARB);
    }
    ct_frame("t67_0");
}
