/* t82: buffer objects rebuilt while they are drawn, far beyond the NV30 and R300 back ends' kept copies' block
 * (gl/src/backend/mga/kcache.h): 32 GL_STATIC_DRAW buffers of 8192 vertices, each drawn as a quad of four triangles
 * from its first three vertices and two near its end (its reach: 2048, 4096 or 8192 vertices, the top corners' colours
 * telling which), so the cards keep a copy of 32 to 128 KB of each while the CPU's paths transform five vertices.
 * 48 frames, glFinish after each (the card's progress, as a swap gives it) but frames 24 to 31. Each frame rebuilds
 * eight buffers by glBufferSubData (their quads move and change colour); a buffer is drawn with 2048 of its vertices
 * in the frame it was rebuilt, 4096 in the next, 8192 after (copies made again, bigger). DGL_TNL_VBO_MB=4 gives the
 * cache its smallest block (4 MB, 256 slots): about 80 MB of copies go round it, freed and their room reused; in
 * frames 24 to 31 what the card has finished isn't enough and the CPU waits for it. A stale or overwritten copy shows
 * as a quad moved or miscoloured. Frames t82_0 (after frame 31), t82_1 (after frame 47). */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdlib.h>
#include <string.h>

#define CHUNKS 32
#define NV 8192
#define FRAMES 48

typedef struct {
    float pos[3];
    unsigned char col[4];
} vtx;

static const int reaches[3] = { 2048, 4096, 8192 };

static void put(vtx *v, float x, float y, int r, int g, int b)
{
    v->pos[0] = x, v->pos[1] = y, v->pos[2] = 0.0f;
    v->col[0] = (unsigned char)r, v->col[1] = (unsigned char)g, v->col[2] = (unsigned char)b, v->col[3] = 255;
}

/* Chunk c's vertices at its generation g: 0, 1 the bottom corners, 2 the centre, each reach's last two the top
 * corners (coloured by the reach) */
static void chunk(vtx *v, int c, int g)
{
    const float x0 = 80.0f * (float)(c % 8) + 4.0f + (float)(g * 3 % 16), y0 = 120.0f * (float)(c / 8) + 4.0f +
                     (float)(g * 5 % 24), w = 56.0f, h = 80.0f;
    int i;
    put(&v[0], x0, y0, c * 8, g * 40 % 256, 255 - c * 8);
    put(&v[1], x0 + w, y0, 255 - c * 4, c * 6, g * 70 % 256);
    put(&v[2], x0 + w / 2, y0 + h / 2, g * 90 % 256, 128, c * 7);
    for (i = 0; i < 3; i++) {
        put(&v[reaches[i] - 2], x0 + w, y0 + h, i == 0 ? 255 : 30, i == 1 ? 255 : g * 20 % 256, i == 2 ? 255 : 60);
        put(&v[reaches[i] - 1], x0, y0 + h, i == 0 ? 200 : c * 5, i == 1 ? 200 : 90, i == 2 ? 200 : g * 30 % 256);
    }
}

void ct_run(void)
{
    static vtx v[NV];
    static char vbo_mb[] = "DGL_TNL_VBO_MB=4";
    GLuint buf[CHUNKS];
    int g[CHUNKS], age[CHUNKS], c, f, j, i;
    putenv(vbo_mb);                             /* (before the first copy: the block is taken then) */
    glViewport(0, 0, CT_W, CT_H);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glShadeModel(GL_SMOOTH);
    glClearColor(0.1f, 0.1f, 0.15f, 1);
    glGenBuffersARB(CHUNKS, buf);
    memset(v, 0, sizeof v);
    for (c = 0; c < CHUNKS; c++) {
        g[c] = 0, age[c] = -1;
        chunk(v, c, 0);
        glBindBufferARB(GL_ARRAY_BUFFER_ARB, buf[c]);
        glBufferDataARB(GL_ARRAY_BUFFER_ARB, sizeof v, v, GL_STATIC_DRAW_ARB);
    }
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_COLOR_ARRAY);
    for (f = 0; f < FRAMES; f++) {
        for (c = 0; c < CHUNKS; c++)
            age[c]++;
        for (j = 0; j < 8; j++) {               /* (eight rebuilt: their used vertices given again) */
            c = (f * 8 + j) % CHUNKS;
            chunk(v, c, ++g[c]);
            glBindBufferARB(GL_ARRAY_BUFFER_ARB, buf[c]);
            glBufferSubDataARB(GL_ARRAY_BUFFER_ARB, 0, 3 * sizeof *v, v);
            for (i = 0; i < 3; i++)
                glBufferSubDataARB(GL_ARRAY_BUFFER_ARB, (ptrdiff_t)(reaches[i] - 2) * (ptrdiff_t)sizeof *v,
                                   2 * sizeof *v, &v[reaches[i] - 2]);
            age[c] = 0;
        }
        glClear(GL_COLOR_BUFFER_BIT);
        for (c = 0; c < CHUNKS; c++) {
            const GLushort r = (GLushort)reaches[age[c] < 2 ? age[c] : 2];
            const GLushort idx[12] = { 2, 0, 1, 2, 1, (GLushort)(r - 2), 2, (GLushort)(r - 2), (GLushort)(r - 1),
                                       2, (GLushort)(r - 1), 0 };
            glBindBufferARB(GL_ARRAY_BUFFER_ARB, buf[c]);
            glVertexPointer(3, GL_FLOAT, sizeof(vtx), (const void *)0);
            glColorPointer(4, GL_UNSIGNED_BYTE, sizeof(vtx), (const void *)12);
            glDrawElements(GL_TRIANGLES, 12, GL_UNSIGNED_SHORT, idx);
        }
        if (f < 24 || f >= 32)
            glFinish();
        if (f == 31)
            ct_frame("t82_0");
        if (f == FRAMES - 1)
            ct_frame("t82_1");
    }
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_VERTEX_ARRAY);
    glBindBufferARB(GL_ARRAY_BUFFER_ARB, 0);
}
