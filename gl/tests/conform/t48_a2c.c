/* t48: GL_ARB_multisample's alpha to coverage (D3, gl/docs/dx9.md). Frame t48_0: rectangles on whole pixels (compared
 * with Mesa as any frame). Then, where the context has samples: a white quad over black whose alpha rises from 0 at
 * its left to 1 at its right, drawn without blending under GL_SAMPLE_ALPHA_TO_COVERAGE: once resolved, each pixel is
 * as bright as the samples its alpha covers, so the quad's bands of 40 columns go from black to white in steps,
 * never darker to the right. Without alpha to coverage the same quad is white throughout. Judged by the test itself
 * (OSMesa draws no samples). */
#include "ct.h"
#include <GL/glext.h>

#define BANDS 14

/* (glRect is one of DOS-GL's stubs: quads instead) */
static void rect(int x0, int y0, int x1, int y1)
{
    glBegin(GL_QUADS);
    glVertex2i(x0, y0);
    glVertex2i(x1, y0);
    glVertex2i(x1, y1);
    glVertex2i(x0, y1);
    glEnd();
}

static void flat(void)
{
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_BLEND);
}

static void ramp(void)
{
    glBegin(GL_QUADS);
    glColor4f(1, 1, 1, 0);
    glVertex2f(40, 100);
    glColor4f(1, 1, 1, 1);
    glVertex2f(600, 100);
    glVertex2f(600, 380);
    glColor4f(1, 1, 1, 0);
    glVertex2f(40, 380);
    glEnd();
}

/* Each band's mean red over rows 200-279: 0-255. */
static void bands(int *mean)
{
    static unsigned char row[CT_W * 4];
    int b, x, y;
    for (b = 0; b < BANDS; b++)
        mean[b] = 0;
    for (y = 200; y < 280; y++) {
        glReadPixels(0, y, CT_W, 1, GL_RGBA, GL_UNSIGNED_BYTE, row);
        for (b = 0; b < BANDS; b++)
            for (x = 40 + b * 40; x < 80 + b * 40; x++)
                mean[b] += row[x * 4];
    }
    for (b = 0; b < BANDS; b++)
        mean[b] /= 40 * 80;
}

void ct_run(void)
{
    GLint samples = 0;
    int m[BANDS], b, rising = 1, steps = 0, all_white = 1;
    flat();
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(0.9f, 0.6f, 0.1f);
    rect(60, 60, 580, 420);
    ct_frame("t48_0");

    if (!ct_has("GL_ARB_multisample")) {
        ct_check("a2c", 1, "GL_ARB_multisample not offered: nothing to measure");
        return;
    }
    glGetIntegerv(GL_SAMPLES_ARB, &samples);
    if (samples < 2) {
        ct_check("a2c", 1, "GL_SAMPLES %d: no samples in this context", samples);
        return;
    }
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SAMPLE_ALPHA_TO_COVERAGE_ARB);
    ramp();
    glDisable(GL_SAMPLE_ALPHA_TO_COVERAGE_ARB);
    bands(m);
    for (b = 1; b < BANDS; b++) {
        if (m[b] + 8 < m[b - 1])
            rising = 0;
        if (m[b] > m[b - 1] + 16)
            steps++;
    }
    ct_check("a2c-ends", m[0] < 48 && m[BANDS - 1] > 207, "the first band %d, the last %d (0-255)", m[0],
             m[BANDS - 1]);
    ct_check("a2c-rising", rising && steps >= 2, "%d steps up, %s; bands %d %d %d %d %d %d %d %d %d %d %d %d %d %d",
             steps, rising ? "never down" : "down somewhere", m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8],
             m[9], m[10], m[11], m[12], m[13]);
    glClear(GL_COLOR_BUFFER_BIT);
    ramp();
    bands(m);
    for (b = 0; b < BANDS; b++)
        if (m[b] < 250)
            all_white = 0;
    ct_check("a2c-off", all_white, "without alpha to coverage: the first band %d, the last %d", m[0], m[BANDS - 1]);
}
