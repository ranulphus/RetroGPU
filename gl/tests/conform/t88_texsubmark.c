/* t88: a texture changed while draws that read it are still queued, though it is on no unit any more: GLQuake's
 * lightmap pages from one frame to the next (a page bound and drawn with, left for another texture, then changed and
 * drawn with again). DOS-GL's nv30 waits there only for the stream's place after the last draw that read the page,
 * not for the engine to go idle, and writes one- and two-byte texels in whole 64-byte lines (2026-12-18). The engine
 * is kept busy first (large quads over the top strip), the draws that read the page go sixteen times over (but the
 * blended one), and after the page leaves its unit many small triangles move the stream on past them. The draws before each change show the old texels, those after it the
 * new ones. Luminance, luminance-alpha (blended) and RGBA pages, rectangles at odd places and sizes, twice each; a
 * page changed before it was ever drawn with. Frame t88_1: the page on the second unit, the busy texture on the
 * first (left out where there is one unit). Every texture is drawn at whole pixels a texel (texel edges on pixel
 * edges) and the pages vary smoothly but at the patches' edges, so that 8 bits' dithered 4x4 boxes compare too. */
#include "ct_mtex.h"

static unsigned char page[128 * 128 * 4], patch[128 * 128 * 4];
#define OVER 16                         /* the opaque draws before a change, each that many times over: still drawing
                                           when the stream has moved on */

/* Fill-heavy: n opaque quads over the strip at the top (64 texels across 640 pixels, 6 down 60). */
static void busy(GLuint b, int n)
{
    int i;
    glBindTexture(GL_TEXTURE_2D, b);
    for (i = 0; i < n; i++)
        ct_quad2d(0, 420, 640, 480, 0, 0, 1, 0.09375f);
}

/* Many small triangles in draws of eight (the stream moves on), in the band at y, all of one texel. */
static void chaff(int y, int n)
{
    int i, j;
    for (i = 0; i < n; i += 8) {
        glBegin(GL_TRIANGLES);
        for (j = i; j < i + 8 && j < n; j++) {
            const float x = (float)(j % 160) * 4.0f, yy = (float)y + (float)(j / 160) * 4.0f;
            glTexCoord2f(0.06f, 0.06f); glVertex2f(x, yy);
            glTexCoord2f(0.06f, 0.06f); glVertex2f(x + 4.0f, yy);
            glTexCoord2f(0.06f, 0.06f); glVertex2f(x, yy + 4.0f);
        }
        glEnd();
    }
}

/* A page of w x w texels with `comps` components a texel (1 luminance, 2 luminance-alpha, 4 RGBA), in gentle ramps. */
static void page_fill(int w, int comps)
{
    int x, y, c;
    for (y = 0; y < w; y++)
        for (x = 0; x < w; x++)
            for (c = 0; c < comps; c++) {
                const int ramp = c == 0 ? x / 2 + y / 2 : c == 1 ? (comps == 2 ? 100 + x : y) : 64 - x / 2;
                page[(y * w + x) * comps + c] = (unsigned char)(comps == 4 && c == 3 ? 255 : 20 + ramp);
            }
}

/* A patch of pw x ph texels: bright (in one colour of an RGBA one, the k-th), a gentle ramp along its rows. */
static void patch_fill(int pw, int ph, int comps, int k)
{
    int i, c;
    for (i = 0; i < pw * ph; i++)
        for (c = 0; c < comps; c++) {
            const int x = i % pw;
            unsigned char v;
            if (comps == 2 && c == 1)
                v = (unsigned char)(250 - x / 2);                   /* (luminance-alpha's alpha) */
            else if (comps == 4 && c == 3)
                v = 255;
            else if (comps == 4 && c != k % 3)
                v = 30;
            else
                v = (unsigned char)(190 + x / 2);
            patch[i * comps + c] = v;
        }
}

static GLuint make_page(int w, GLenum fmt, int comps)
{
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    page_fill(w, comps);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)fmt, w, w, 0, fmt, GL_UNSIGNED_BYTE, page);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

/* The page's window of 48 x 48 texels from 4 before its patch's corner (within the page), at 2 pixels a texel. */
static void window(int w, const int *r, float *s0, float *t0, float *s1, float *t1)
{
    int a = r[0] - 4 < w - 48 ? r[0] - 4 : w - 48, b = r[1] - 4 < w - 48 ? r[1] - 4 : w - 48;
    a = a < 0 ? 0 : a, b = b < 0 ? 0 : b;
    *s0 = (float)a / (float)w, *t0 = (float)b / (float)w;
    *s1 = (float)(a + 48) / (float)w, *t1 = (float)(b + 48) / (float)w;
}

static void show(float x, float y, int w, const int *r)
{
    float s0, t0, s1, t1;
    window(w, r, &s0, &t0, &s1, &t1);
    ct_quad2d(x, y, x + 96.0f, y + 96.0f, s0, t0, s1, t1);
}

void ct_run(void)
{
    static const struct { int w; GLenum fmt; int comps; int r[2][4]; } pg[3] = {
        { 128, GL_LUMINANCE, 1,       { { 13, 9, 37, 31 }, { 40, 30, 27, 41 } } },
        { 64,  GL_LUMINANCE_ALPHA, 2, { { 5, 3, 41, 29 }, { 22, 17, 31, 39 } } },
        { 128, GL_RGBA, 4,            { { 21, 17, 33, 25 }, { 70, 60, 35, 23 } } },
    };
    GLuint b, b2, p[3];
    int i, j, k;
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.1f, 0.1f, 0.3f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glEnable(GL_TEXTURE_2D);
    glColor3f(1, 1, 1);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    b = ct_texture(64, 64, 8, 0, GL_NEAREST, GL_REPEAT);
    b2 = ct_texture(32, 32, 4, 0, GL_NEAREST, GL_REPEAT);
    for (i = 0; i < 3; i++)
        p[i] = make_page(pg[i].w, pg[i].fmt, pg[i].comps);
    for (i = 0; i < 3; i++)
        for (k = 0; k < 2; k++) {
            const float x = 8.0f + (float)(i * 2 + k) * 105.0f;
            const int *r = pg[i].r[k];
            busy(b, 24);
            glBindTexture(GL_TEXTURE_2D, p[i]);
            if (pg[i].comps == 2)
                glEnable(GL_BLEND);
            for (j = 0; j < (pg[i].comps == 2 ? 1 : OVER); j++)
                show(x, 300, pg[i].w, r);               /* the page as it was */
            glDisable(GL_BLEND);
            glBindTexture(GL_TEXTURE_2D, b);            /* the page on no unit; the stream moves on */
            chaff(40 + k * 8, 320);
            glBindTexture(GL_TEXTURE_2D, p[i]);
            patch_fill(r[2], r[3], pg[i].comps, k);
            glTexSubImage2D(GL_TEXTURE_2D, 0, r[0], r[1], r[2], r[3], pg[i].fmt, GL_UNSIGNED_BYTE, patch);
            if (pg[i].comps == 2)
                glEnable(GL_BLEND);
            show(x, 180, pg[i].w, r);                   /* as changed */
            glDisable(GL_BLEND);
        }
    {
        /* a page changed before any draw read it */
        static const int r[4] = { 9, 7, 45, 33 };
        (void)make_page(64, GL_LUMINANCE, 1);
        patch_fill(r[2], r[3], 1, 0);
        glTexSubImage2D(GL_TEXTURE_2D, 0, r[0], r[1], r[2], r[3], GL_LUMINANCE, GL_UNSIGNED_BYTE, patch);
        show(8, 70, 64, r);
    }
    ct_frame("t88_0");

    /* t88_1: the page on unit 1 over the busy texture's neighbour (b2, 3 pixels a texel) on unit 0, MODULATE both;
     * left for b2 on unit 1 and changed */
    if (!ct_has("GL_ARB_multitexture") || ct_units() < 2) {
        ct_log("CT-SKIP-FRAME t88_1 one texture unit");
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glDisable(GL_TEXTURE_2D);
        return;
    }
    glClear(GL_COLOR_BUFFER_BIT);
    for (i = 0; i < 3; i++)                     /* (the pages afresh: frame 0's patches gone) */
        p[i] = make_page(pg[i].w, pg[i].fmt, pg[i].comps);
    for (i = 0; i < 3; i++)
        for (k = 0; k < 2; k++) {
            const float x = 8.0f + (float)(i * 2 + k) * 105.0f;
            const int *r = pg[i].r[k];
            float s0, t0, s1, t1;
            int pass;
            window(pg[i].w, r, &s0, &t0, &s1, &t1);
            glActiveTextureARB(GL_TEXTURE1_ARB);
            glDisable(GL_TEXTURE_2D);
            glActiveTextureARB(GL_TEXTURE0_ARB);
            busy(b, 24);
            glActiveTextureARB(GL_TEXTURE1_ARB);
            glEnable(GL_TEXTURE_2D);
            glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
            glBindTexture(GL_TEXTURE_2D, p[i]);
            glActiveTextureARB(GL_TEXTURE0_ARB);
            glBindTexture(GL_TEXTURE_2D, b2);
            for (pass = 0; pass < 2; pass++) {          /* (0: as it was; 1: as changed, below it) */
                const float y = pass ? 180.0f : 300.0f;
                if (pass) {
                    glActiveTextureARB(GL_TEXTURE1_ARB);
                    glBindTexture(GL_TEXTURE_2D, b2);   /* the page on no unit; the stream moves on */
                    glActiveTextureARB(GL_TEXTURE0_ARB);
                    glMultiTexCoord2fARB(GL_TEXTURE1_ARB, 0.06f, 0.06f);
                    chaff(40 + k * 8, 320);
                    glActiveTextureARB(GL_TEXTURE1_ARB);
                    glBindTexture(GL_TEXTURE_2D, p[i]);
                    patch_fill(r[2], r[3], pg[i].comps, k + 1);
                    glTexSubImage2D(GL_TEXTURE_2D, 0, r[0], r[1], r[2], r[3], pg[i].fmt, GL_UNSIGNED_BYTE, patch);
                    glActiveTextureARB(GL_TEXTURE0_ARB);
                }
                if (pg[i].comps == 2)
                    glEnable(GL_BLEND);
                for (j = 0; j < (pass || pg[i].comps == 2 ? 1 : OVER); j++) {
                    glBegin(GL_QUADS);
                    glMultiTexCoord2fARB(GL_TEXTURE0_ARB, 0, 0); glMultiTexCoord2fARB(GL_TEXTURE1_ARB, s0, t0);
                    glVertex2f(x, y);
                    glMultiTexCoord2fARB(GL_TEXTURE0_ARB, 1, 0); glMultiTexCoord2fARB(GL_TEXTURE1_ARB, s1, t0);
                    glVertex2f(x + 96.0f, y);
                    glMultiTexCoord2fARB(GL_TEXTURE0_ARB, 1, 1); glMultiTexCoord2fARB(GL_TEXTURE1_ARB, s1, t1);
                    glVertex2f(x + 96.0f, y + 96.0f);
                    glMultiTexCoord2fARB(GL_TEXTURE0_ARB, 0, 1); glMultiTexCoord2fARB(GL_TEXTURE1_ARB, s0, t1);
                    glVertex2f(x, y + 96.0f);
                    glEnd();
                }
                glDisable(GL_BLEND);
            }
        }
    glActiveTextureARB(GL_TEXTURE1_ARB);
    glDisable(GL_TEXTURE_2D);
    glActiveTextureARB(GL_TEXTURE0_ARB);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glDisable(GL_TEXTURE_2D);
    ct_frame("t88_1");
}
