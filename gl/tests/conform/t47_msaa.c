/* t47: GL_ARB_multisample's edges (D3, gl/docs/dx9.md). Frame t47_0: rectangles on whole pixels, the same with
 * samples or without (compared with Mesa as any frame). Then, where the context has samples (GL_SAMPLES 2 or more,
 * asked for by CT_SAMPLES): a white triangle over black whose lower edge rises 60 rows over 620 columns, read back.
 * The pixels the edge crosses take values between black and white (in at least half the columns, and at least two
 * such values, one at 2 samples, which have a single value between: a pixel is mixed only while the edge passes
 * between its lowest and highest sample, 8/12 of a row for the R500's 4x pattern, the X1650 Pro 61% of columns, the
 * 7600 GT's 2x 55%; without samples none),
 * the rows well inside are white and well outside black. Then depth and stencil cleared in a scissor's box, drawn
 * through to the pixel. Judged by the test itself: OSMesa draws no samples, and
 * a card without them (or at 16 bits on the X1650 Pro) says so and measures nothing. */
#include "ct.h"
#include <GL/glext.h>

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

void ct_run(void)
{
    static unsigned char px[560 * 90 * 4];      /* (columns 40-599, rows 90-179: the edge's band, read once) */
    GLint samples = 0, buffers = 0;
    int x, y, cols = 0, mixed = 0, bad_in = 0, bad_out = 0, seen[256] = { 0 }, levels = 0, v;
    flat();
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(0.9f, 0.2f, 0.2f);
    rect(40, 40, 300, 200);
    glColor3f(0.2f, 0.8f, 0.3f);
    rect(340, 40, 600, 200);
    glColor3f(0.3f, 0.3f, 0.9f);
    rect(40, 240, 600, 440);
    ct_frame("t47_0");

    if (!ct_has("GL_ARB_multisample")) {
        ct_check("msaa", 1, "GL_ARB_multisample not offered: nothing to measure");
        return;
    }
    glGetIntegerv(GL_SAMPLES_ARB, &samples);
    glGetIntegerv(GL_SAMPLE_BUFFERS_ARB, &buffers);
    if (samples < 2) {
        ct_check("msaa", buffers == 0, "GL_SAMPLES %d, GL_SAMPLE_BUFFERS %d: no samples in this context", samples,
                 buffers);
        return;
    }
    ct_check("msaa", buffers == 1, "GL_SAMPLES %d, GL_SAMPLE_BUFFERS %d", samples, buffers);
    glClear(GL_COLOR_BUFFER_BIT);
    glColor3f(1, 1, 1);
    glBegin(GL_TRIANGLES);
    glVertex2f(10.0f, 100.0f);
    glVertex2f(630.0f, 160.0f);
    glVertex2f(10.0f, 470.0f);
    glEnd();
    glReadPixels(40, 90, 560, 90, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (x = 40; x < 600; x++) {
        const float edge = 100.0f + (float)(x + 0.5f - 10.0f) * 60.0f / 620.0f;  /* (the edge's row at the column's
                                                                                       centre, GL's from the bottom) */
        int got_mixed = 0;
        for (y = (int)edge - 6; y <= (int)edge + 6; y++) {
            v = px[((y - 90) * 560 + (x - 40)) * 4];
            if (y + 0.5f < edge - 2.0f && v > 8)
                bad_out++;
            else if (y + 0.5f > edge + 2.0f && v < 247)
                bad_in++;
            else if (v > 8 && v < 247) {
                got_mixed = 1;
                if (!seen[v >> 4]++)
                    levels++;
            }
        }
        cols++;
        mixed += got_mixed;
    }
    ct_check("edge-mixed", mixed * 2 >= cols, "%d of %d columns with a pixel between black and white on the edge",
             mixed, cols);
    ct_check("edge-levels", levels >= (samples > 2 ? 2 : 1), "%d levels between (in sixteenths), %d samples", levels,
             samples);
    ct_check("inside-outside", bad_in == 0 && bad_out == 0, "%d pixels not white inside, %d not black outside",
             bad_in, bad_out);

    /* Scissored clears while multisampling (every sample of the box's pixels): depth 0 and stencil 1 in a box, then
     * a green quad at depth 0.5 (GL_LESS: around the box only) and, where the context has a stencil, a blue one where
     * the stencil is 1 (the box only); read back exactly, the box's edges included. */
    {
        static unsigned char sq[160 * 120 * 4];
        GLint sbits = 0;
        int bad_box = 0, bad_ring = 0;
        glGetIntegerv(GL_STENCIL_BITS, &sbits);
        glClearColor(0, 0, 0, 1);
        glClearDepth(1.0);
        glClearStencil(0);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | (sbits ? GL_STENCIL_BUFFER_BIT : 0));
        glEnable(GL_SCISSOR_TEST);
        glScissor(240, 180, 120, 80);
        glClearDepth(0.0);
        glClearStencil(1);
        glClear(GL_DEPTH_BUFFER_BIT | (sbits ? GL_STENCIL_BUFFER_BIT : 0));
        glDisable(GL_SCISSOR_TEST);
        glClearDepth(1.0);
        glClearStencil(0);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glColor3f(0, 1, 0);
        rect(0, 0, CT_W, CT_H);
        glDisable(GL_DEPTH_TEST);
        if (sbits) {
            glEnable(GL_STENCIL_TEST);
            glStencilFunc(GL_EQUAL, 1, 0xFF);
            glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
            glColor3f(0, 0, 1);
            rect(0, 0, CT_W, CT_H);
            glDisable(GL_STENCIL_TEST);
        }
        glReadPixels(220, 160, 160, 120, GL_RGBA, GL_UNSIGNED_BYTE, sq);
        for (y = 0; y < 120; y++)
            for (x = 0; x < 160; x++) {
                const unsigned char *p = sq + ((size_t)y * 160 + (size_t)x) * 4;
                const int gx = 220 + x, gy = 160 + y, in = gx >= 240 && gx < 360 && gy >= 180 && gy < 260;
                if (in && !(p[0] < 16 && p[1] < 16 && (sbits ? p[2] > 239 : p[2] < 16)))
                    bad_box++;
                else if (!in && !(p[0] < 16 && p[1] > 239 && p[2] < 16))
                    bad_ring++;
            }
        ct_check("scissored-clears", bad_box == 0 && bad_ring == 0,
                 "depth%s cleared in a box: %d pixels wrong in it, %d around it", sbits ? " and stencil" : "", bad_box,
                 bad_ring);
    }
}
