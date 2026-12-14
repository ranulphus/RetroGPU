/* t79: more textures than the card's VRAM holds, where the BIOS reports more VRAM than the card has. Loop A's G450
 * carries 16 MB and the BIOS it boots (bench F's, from a 32 MB card) reports 32: DOS-GL believed the BIOS, so its
 * texture heap ran to 32 MB, and every texture placed past 16 MB was written over the frame buffers and the first
 * textures (the chip's memory wraps), its texels then overwritten by drawing (Return to Castle Wolfenstein's models
 * in stripes at 16 bits, HUD icons on its walls at 32; 2026-12-11). 32 textures of 512x512 (16 MB at 16 bits, 32 at
 * 32) are drawn in one frame, then everything again after a clear of the colour and depth buffers, each texture
 * showing its own 64x96 texels at 1:1 in its cell. Each texture differs (cell size, colours and the part shown), so
 * one whose texels were overwritten, or another's shown in its place, comes out wrong. A card with less VRAM evicts
 * (t16's path) and draws every texture right. */
#include "ct_tex.h"

#define N 32
#define TS 512

static unsigned char buf[TS * TS * 4];

static void pattern(int i)
{
    static const unsigned char on[8][3] = { { 255, 220, 40 }, { 40, 220, 255 }, { 255, 40, 200 }, { 60, 255, 60 },
                                            { 255, 128, 0 }, { 128, 0, 255 }, { 255, 255, 255 }, { 0, 160, 160 } };
    const int c = 4 + (i % 7) * 3;
    int x, y;
    for (y = 0; y < TS; y++)
        for (x = 0; x < TS; x++) {
            unsigned char *t = buf + ((size_t)y * TS + (size_t)x) * 4;
            if (((x / c) + (y / c)) & 1) {
                t[0] = on[i & 7][0];
                t[1] = on[i & 7][1];
                t[2] = on[i & 7][2];
            } else {
                t[0] = (unsigned char)(20 + (x * 200) / TS);
                t[1] = (unsigned char)(20 + (y * 200) / TS);
                t[2] = (unsigned char)(i * 8);
            }
            t[3] = 255;
        }
}

static GLuint make(int i)
{
    GLuint t;
    pattern(i);
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, TS, TS, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

/* Texture i in cell i (8 x 4 cells of 80x120): 64x96 of its texels at 1:1, from a place of its own. */
static void grid(const GLuint *tex)
{
    int i;
    for (i = 0; i < N; i++) {
        const float x = 8.0f + (float)(i % 8) * 80.0f, y = 12.0f + (float)(i / 8) * 120.0f;
        const int sx = (i * 53) % (TS - 64), sy = (i * 97) % (TS - 96);
        glBindTexture(GL_TEXTURE_2D, tex[i]);
        ct_quad2d(x, y, x + 64.0f, y + 96.0f, (float)sx / TS, (float)sy / TS, (float)(sx + 64) / TS,
                  (float)(sy + 96) / TS);
    }
}

void ct_run(void)
{
    GLuint tex[N];
    int i;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glEnable(GL_TEXTURE_2D);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    for (i = 0; i < N; i++)
        tex[i] = make(i);
    glClearColor(0.1f, 0.1f, 0.3f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    grid(tex);                                   /* uploads (evicting within the frame where VRAM runs out) */
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    grid(tex);                                   /* everything again: textures in VRAM, or back from the copies */
    ct_frame("t79_0");
}
