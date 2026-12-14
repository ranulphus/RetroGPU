/* t84: GL 1.2's packed pixel types (GL_EXT_packed_pixels): NFS II SE's Glide on OpenGL (NFSIISE) uploads its
 * textures as GL_RGB 5_6_5, GL_BGRA 1_5_5_5_REV and GL_BGRA 4_4_4_4_REV. Every pair GL takes: the twelve types, the
 * three-component ones with GL_RGB, the four-component ones with GL_RGBA and with GL_BGRA (20 textures).
 * t84_0: each a 16 x 16 texture of random texels (GL_RGB or GL_RGBA inside), a 6 x 6 sub-image of others at (5, 5),
 *        drawn GL_NEAREST and GL_REPLACE, blended by its alpha over grey, in a grid.
 * The test's own checks: glGetTexImage of each in its own format and type gives back the texels as uploaded (the
 * 10-bit components to within 2 of theirs: kept in 8 bits); glReadPixels of a drawn quad in each type is the same as
 * its GL_RGBA bytes packed here; a type with a format it doesn't go with is GL_INVALID_OPERATION (glTexImage2D,
 * glTexSubImage2D, glReadPixels); the extension in GL_EXTENSIONS. Rows padded to GL_UNPACK_ALIGNMENT's 4 bytes. */
#define GL_GLEXT_PROTOTYPES 1
#include "ct.h"
#include <GL/glext.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define N 16                                    /* the textures' size */
#define SUB 6                                   /* the sub-image's */

typedef struct { GLenum type, format; const char *name; int bytes, n, hi[4], lo[4]; } pair;

/* (each component's bits, in the format's order: the first in the most significant bits, or with _REV the least) */
static const pair pairs[20] = {
    { GL_UNSIGNED_BYTE_3_3_2, GL_RGB, "332", 1, 3, { 7, 4, 1, 0 }, { 5, 2, 0, 0 } },
    { GL_UNSIGNED_BYTE_2_3_3_REV, GL_RGB, "233r", 1, 3, { 2, 5, 7, 0 }, { 0, 3, 6, 0 } },
    { GL_UNSIGNED_SHORT_5_6_5, GL_RGB, "565", 2, 3, { 15, 10, 4, 0 }, { 11, 5, 0, 0 } },
    { GL_UNSIGNED_SHORT_5_6_5_REV, GL_RGB, "565r", 2, 3, { 4, 10, 15, 0 }, { 0, 5, 11, 0 } },
    { GL_UNSIGNED_SHORT_4_4_4_4, GL_RGBA, "4444", 2, 4, { 15, 11, 7, 3 }, { 12, 8, 4, 0 } },
    { GL_UNSIGNED_SHORT_4_4_4_4, GL_BGRA, "4444-bgra", 2, 4, { 15, 11, 7, 3 }, { 12, 8, 4, 0 } },
    { GL_UNSIGNED_SHORT_4_4_4_4_REV, GL_RGBA, "4444r", 2, 4, { 3, 7, 11, 15 }, { 0, 4, 8, 12 } },
    { GL_UNSIGNED_SHORT_4_4_4_4_REV, GL_BGRA, "4444r-bgra", 2, 4, { 3, 7, 11, 15 }, { 0, 4, 8, 12 } },
    { GL_UNSIGNED_SHORT_5_5_5_1, GL_RGBA, "5551", 2, 4, { 15, 10, 5, 0 }, { 11, 6, 1, 0 } },
    { GL_UNSIGNED_SHORT_5_5_5_1, GL_BGRA, "5551-bgra", 2, 4, { 15, 10, 5, 0 }, { 11, 6, 1, 0 } },
    { GL_UNSIGNED_SHORT_1_5_5_5_REV, GL_RGBA, "1555r", 2, 4, { 4, 9, 14, 15 }, { 0, 5, 10, 15 } },
    { GL_UNSIGNED_SHORT_1_5_5_5_REV, GL_BGRA, "1555r-bgra", 2, 4, { 4, 9, 14, 15 }, { 0, 5, 10, 15 } },
    { GL_UNSIGNED_INT_8_8_8_8, GL_RGBA, "8888", 4, 4, { 31, 23, 15, 7 }, { 24, 16, 8, 0 } },
    { GL_UNSIGNED_INT_8_8_8_8, GL_BGRA, "8888-bgra", 4, 4, { 31, 23, 15, 7 }, { 24, 16, 8, 0 } },
    { GL_UNSIGNED_INT_8_8_8_8_REV, GL_RGBA, "8888r", 4, 4, { 7, 15, 23, 31 }, { 0, 8, 16, 24 } },
    { GL_UNSIGNED_INT_8_8_8_8_REV, GL_BGRA, "8888r-bgra", 4, 4, { 7, 15, 23, 31 }, { 0, 8, 16, 24 } },
    { GL_UNSIGNED_INT_10_10_10_2, GL_RGBA, "1010102", 4, 4, { 31, 21, 11, 1 }, { 22, 12, 2, 0 } },
    { GL_UNSIGNED_INT_10_10_10_2, GL_BGRA, "1010102-bgra", 4, 4, { 31, 21, 11, 1 }, { 22, 12, 2, 0 } },
    { GL_UNSIGNED_INT_2_10_10_10_REV, GL_RGBA, "2101010r", 4, 4, { 9, 19, 29, 31 }, { 0, 10, 20, 30 } },
    { GL_UNSIGNED_INT_2_10_10_10_REV, GL_BGRA, "2101010r-bgra", 4, 4, { 9, 19, 29, 31 }, { 0, 10, 20, 30 } },
};

static unsigned rnd_state;
static unsigned rnd(void) { rnd_state = rnd_state * 1664525u + 1013904223u; return rnd_state >> 8 ^ rnd_state << 13; }

static int stride_of(int w, int bytes) { return (w * bytes + 3) / 4 * 4; }     /* (alignment 4) */

static uint32_t get(const unsigned char *p, int b)
{
    return b == 1 ? p[0] : b == 2 ? (uint32_t)p[0] | (uint32_t)p[1] << 8
         : (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put(unsigned char *p, int b, uint32_t v)
{
    p[0] = (unsigned char)v;
    if (b > 1) p[1] = (unsigned char)(v >> 8);
    if (b > 2) p[2] = (unsigned char)(v >> 16), p[3] = (unsigned char)(v >> 24);
}

static unsigned field(const pair *p, uint32_t v, int c)
{
    const int bits = p->hi[c] - p->lo[c] + 1;
    return (v >> p->lo[c]) & (bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1u);
}

/* The test's own packing of RGBA bytes (GL's: round(c max / 255)) in a pair's format and type */
static uint32_t pack(const pair *p, const unsigned char *rgba)
{
    const int src[4][4] = { { 0, 1, 2, 3 }, { 2, 1, 0, 3 } };     /* (the format's components from RGBA) */
    const int *o = src[p->format == GL_BGRA];
    uint32_t v = 0;
    int c;
    for (c = 0; c < p->n; c++) {
        const unsigned max = (1u << (p->hi[c] - p->lo[c] + 1)) - 1u;
        v |= ((rgba[o[c]] * max + 127u) / 255u) << p->lo[c];
    }
    return v;
}

static void fill(const pair *p, unsigned char *buf, int w, int h)
{
    int x, y;
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
            put(buf + y * stride_of(w, p->bytes) + x * p->bytes, p->bytes, p->bytes == 4 ? rnd() : rnd() & 0xFFFFu);
}

/* glGetTexImage's texels against what was uploaded: exact, or within 2 for a 10-bit component */
static int same(const pair *p, uint32_t a, uint32_t b)
{
    int c;
    for (c = 0; c < p->n; c++) {
        const int d = (int)field(p, a, c) - (int)field(p, b, c);
        const int tol = p->hi[c] - p->lo[c] + 1 == 10 ? 2 : 0;
        if (d > tol || d < -tol)
            return 0;
    }
    return 1;
}

static void quad(float x0, float y0, float x1, float y1)
{
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex2f(x0, y0);
    glTexCoord2f(1, 0); glVertex2f(x1, y0);
    glTexCoord2f(1, 1); glVertex2f(x1, y1);
    glTexCoord2f(0, 1); glVertex2f(x0, y1);
    glEnd();
}

void ct_run(void)
{
    static unsigned char img[N * N * 4 + 64], sub[SUB * SUB * 4 + 64], got[N * N * 4 + 64];
    static unsigned char rgba[8 * 4], rd[64];
    int i, x, y, errs_ok = 1;
    GLenum e;
    if (!ct_has("GL_EXT_packed_pixels")) {
        ct_log("CT-SKIP no GL_EXT_packed_pixels");
        return;
    }
    ct_check("extension", 1, "GL_EXT_packed_pixels offered");
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, CT_W, 0, CT_H, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glClearColor(0.45f, 0.45f, 0.5f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_TEXTURE_2D);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glEnable(GL_BLEND);
    for (i = 0; i < 20; i++) {
        const pair *p = &pairs[i];
        const int col = i % 5, row = i / 5;
        const float x0 = 26.0f + col * 122.0f, y0 = 480.0f - 19.0f - (row + 1) * 115.0f;
        GLuint t;
        int ok = 1;
        rnd_state = 0x9E3779B9u * (unsigned)(i + 1);
        fill(p, img, N, N);
        fill(p, sub, SUB, SUB);
        glGenTextures(1, &t);
        glBindTexture(GL_TEXTURE_2D, t);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, p->n == 3 ? GL_RGB : GL_RGBA, N, N, 0, p->format, p->type, img);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 5, 5, SUB, SUB, p->format, p->type, sub);
        quad(x0, y0, x0 + 96, y0 + 96);
        /* glGetTexImage: the texels as uploaded */
        memset(got, 0, sizeof got);
        glGetTexImage(GL_TEXTURE_2D, 0, p->format, p->type, got);
        for (y = 0; y < N; y++)
            for (x = 0; x < N; x++) {
                const int in_sub = x >= 5 && x < 5 + SUB && y >= 5 && y < 5 + SUB;
                const uint32_t want = in_sub ? get(sub + (y - 5) * stride_of(SUB, p->bytes) + (x - 5) * p->bytes, p->bytes)
                                             : get(img + y * stride_of(N, p->bytes) + x * p->bytes, p->bytes);
                const uint32_t have = get(got + y * stride_of(N, p->bytes) + x * p->bytes, p->bytes);
                if (!same(p, want, have)) {
                    if (ok)
                        ct_log("%s: texel %d,%d uploaded %08x read %08x", p->name, x, y, (unsigned)want, (unsigned)have);
                    ok = 0;
                }
            }
        ct_check(p->name, ok, "glGetTexImage gives back the %s texels", p->name);
        glDeleteTextures(1, &t);
    }
    glDisable(GL_BLEND);
    e = glGetError();
    ct_check("errors", e == GL_NO_ERROR, "glGetError %#x after the uploads and reads", (unsigned)e);
    /* glReadPixels in each type: a quad of one colour drawn, its bytes packed here against the packed read */
    glDisable(GL_TEXTURE_2D);
    glColor3f(0.8f, 0.3f, 0.55f);
    quad(620, 460, 640, 480);                   /* (the top right corner, beside the grid) */
    glReadPixels(624, 465, 8, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    for (i = 0; i < 20; i++) {
        const pair *p = &pairs[i];
        int ok = 1;
        char nm[32];
        memset(rd, 0, sizeof rd);
        glReadPixels(624, 465, 8, 1, p->format, p->type, rd);
        for (x = 0; x < 8; x++)
            ok &= get(rd + x * p->bytes, p->bytes) == pack(p, rgba + x * 4);
        if (!ok)
            ct_log("%s: glReadPixels %08x, packed here %08x", p->name, (unsigned)get(rd, p->bytes), (unsigned)pack(p, rgba));
        snprintf(nm, sizeof nm, "read-%s", p->name);
        ct_check(nm, ok, "glReadPixels in %s", p->name);
    }
    /* A type with a format it doesn't go with */
    glEnable(GL_TEXTURE_2D);
    glGetError();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, N, N, 0, GL_RGB, GL_UNSIGNED_SHORT_4_4_4_4, img);
    errs_ok &= glGetError() == GL_INVALID_OPERATION;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, N, N, 0, GL_RGBA, GL_UNSIGNED_SHORT_5_6_5, img);
    errs_ok &= glGetError() == GL_INVALID_OPERATION;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, N, N, 0, GL_BGR, GL_UNSIGNED_SHORT_5_6_5, img);
    errs_ok &= glGetError() == GL_INVALID_OPERATION;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, N, N, 0, GL_LUMINANCE, GL_UNSIGNED_BYTE_3_3_2, img);
    errs_ok &= glGetError() == GL_INVALID_OPERATION;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, N, N, 0, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, img);
    errs_ok &= glGetError() == GL_NO_ERROR;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 4, 4, GL_RGB, GL_UNSIGNED_SHORT_1_5_5_5_REV, img);
    errs_ok &= glGetError() == GL_INVALID_OPERATION;
    glReadPixels(0, 0, 4, 1, GL_LUMINANCE, GL_UNSIGNED_SHORT_5_6_5, rd);
    errs_ok &= glGetError() == GL_INVALID_OPERATION;
    ct_check("pairing", errs_ok, "mismatched formats and types GL_INVALID_OPERATION");
    glDisable(GL_TEXTURE_2D);
    ct_frame("t84_0");
}
