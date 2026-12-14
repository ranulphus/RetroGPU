/* test_pixpack.c - the packed pixel types (gl/src/gl/pixpack.c): which formats each goes with and the errors
 * otherwise; every value of every 8- and 16-bit type unpacked to the bytes GL's arithmetic gives (round(255 c / max),
 * the components found by this file's own reading of the layouts) and packed back to itself; the 32-bit types on
 * random values (8_8_8_8 exactly, the 10-bit ones to within their quantisation); the bytes packed as round(c max /
 * 255); the Matrox back end's 16-bit formats (dgl_pack_row) and the NV layer's truncation giving a 565, 1555 or 4444
 * texel back exactly as uploaded; and glReadPixels and glGetTexImage's rows packed with GL_PACK_ALIGNMENT. */
#include "unit.h"
#include "../../src/gl/gl_state.h"
#include "../../src/gl/gl_tex.h"
#include "../../src/backend/mga/mga_be_fmt.h"
#include <stdlib.h>
#include <string.h>

/* pixpack.c's reads call the entry points; here they hand over known RGBA bytes (rows tight: pack alignment 1) */
static int fake_w = 5, fake_h = 3, seen_align;
static void fake_rgba(unsigned char *p, int w, int h)
{
    int i;
    for (i = 0; i < w * h * 4; i++)
        p[i] = (unsigned char)(i * 37 + 11);
}
void APIENTRY glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, GLvoid *pixels)
{
    (void)x, (void)y;
    seen_align = dgl_gl.pack_align;
    if (format == GL_RGBA && type == GL_UNSIGNED_BYTE)
        fake_rgba((unsigned char *)pixels, w, h);
}
void APIENTRY glGetTexImage(GLenum target, GLint level, GLenum format, GLenum type, GLvoid *pixels)
{
    (void)target, (void)level;
    seen_align = dgl_gl.pack_align;
    if (format == GL_RGBA && type == GL_UNSIGNED_BYTE)
        fake_rgba((unsigned char *)pixels, fake_w, fake_h);
}
void APIENTRY glGetTexLevelParameteriv(GLenum target, GLint level, GLenum pname, GLint *out)
{
    (void)target, (void)level;
    *out = pname == GL_TEXTURE_WIDTH ? fake_w : fake_h;
}

/* texture.c's and the device's, which these tests don't link */
void dgl_yield_maybe(int engine) { (void)engine; }
int dgl_tex_target_ok(GLenum target) { return target == GL_TEXTURE_2D; }

static const GLenum types[12] = {
    GL_UNSIGNED_BYTE_3_3_2, GL_UNSIGNED_BYTE_2_3_3_REV, GL_UNSIGNED_SHORT_5_6_5, GL_UNSIGNED_SHORT_5_6_5_REV,
    GL_UNSIGNED_SHORT_4_4_4_4, GL_UNSIGNED_SHORT_4_4_4_4_REV, GL_UNSIGNED_SHORT_5_5_5_1, GL_UNSIGNED_SHORT_1_5_5_5_REV,
    GL_UNSIGNED_INT_8_8_8_8, GL_UNSIGNED_INT_8_8_8_8_REV, GL_UNSIGNED_INT_10_10_10_2, GL_UNSIGNED_INT_2_10_10_10_REV
};

/* This file's own reading of a type: its components in the format's order (c[0] first), widths in w[] */
static int fields(GLenum type, uint32_t v, unsigned c[4], int w[4])
{
#define F(i, hi, lo) (c[i] = (v >> (lo)) & ((1u << ((hi) - (lo) + 1)) - 1u), w[i] = (hi) - (lo) + 1)
    switch (type) {
    case GL_UNSIGNED_BYTE_3_3_2: F(0, 7, 5); F(1, 4, 2); F(2, 1, 0); return 3;
    case GL_UNSIGNED_BYTE_2_3_3_REV: F(0, 2, 0); F(1, 5, 3); F(2, 7, 6); return 3;
    case GL_UNSIGNED_SHORT_5_6_5: F(0, 15, 11); F(1, 10, 5); F(2, 4, 0); return 3;
    case GL_UNSIGNED_SHORT_5_6_5_REV: F(0, 4, 0); F(1, 10, 5); F(2, 15, 11); return 3;
    case GL_UNSIGNED_SHORT_4_4_4_4: F(0, 15, 12); F(1, 11, 8); F(2, 7, 4); F(3, 3, 0); return 4;
    case GL_UNSIGNED_SHORT_4_4_4_4_REV: F(0, 3, 0); F(1, 7, 4); F(2, 11, 8); F(3, 15, 12); return 4;
    case GL_UNSIGNED_SHORT_5_5_5_1: F(0, 15, 11); F(1, 10, 6); F(2, 5, 1); F(3, 0, 0); return 4;
    case GL_UNSIGNED_SHORT_1_5_5_5_REV: F(0, 4, 0); F(1, 9, 5); F(2, 14, 10); F(3, 15, 15); return 4;
    case GL_UNSIGNED_INT_8_8_8_8: F(0, 31, 24); F(1, 23, 16); F(2, 15, 8); F(3, 7, 0); return 4;
    case GL_UNSIGNED_INT_8_8_8_8_REV: F(0, 7, 0); F(1, 15, 8); F(2, 23, 16); F(3, 31, 24); return 4;
    case GL_UNSIGNED_INT_10_10_10_2: F(0, 31, 22); F(1, 21, 12); F(2, 11, 2); F(3, 1, 0); return 4;
    default: F(0, 9, 0); F(1, 19, 10); F(2, 29, 20); F(3, 31, 30); return 4;   /* 2_10_10_10_REV */
    }
#undef F
}

static unsigned expand(unsigned c, int bits)
{
    const double max = (double)((1u << bits) - 1);
    return (unsigned)(c * 255.0 / max + 0.5);
}

static int bytes_of(GLenum type)
{
    switch (type) {
    case GL_UNSIGNED_BYTE_3_3_2: case GL_UNSIGNED_BYTE_2_3_3_REV: return 1;
    case GL_UNSIGNED_INT_8_8_8_8: case GL_UNSIGNED_INT_8_8_8_8_REV: case GL_UNSIGNED_INT_10_10_10_2:
    case GL_UNSIGNED_INT_2_10_10_10_REV: return 4;
    default: return 2;
    }
}

static void put(uint32_t v, int b, unsigned char *p)
{
    p[0] = (unsigned char)v;
    if (b > 1) p[1] = (unsigned char)(v >> 8);
    if (b > 2) p[2] = (unsigned char)(v >> 16), p[3] = (unsigned char)(v >> 24);
}

static uint32_t get(const unsigned char *p, int b)
{
    return b == 1 ? p[0] : b == 2 ? (uint32_t)p[0] | (uint32_t)p[1] << 8
         : (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Which formats a type goes with, and the errors otherwise */
static void pairing(void)
{
    static const GLenum fmts[7] = { GL_RGB, GL_BGR_EXT, GL_RGBA, GL_BGRA_EXT, GL_LUMINANCE, GL_ALPHA, GL_COLOR_INDEX };
    int t, f;
    for (t = 0; t < 12; t++) {
        int w[4];
        unsigned cc[4];
        const int n = fields(types[t], 0, cc, w);
        CHECK(dgl_px_bytes(types[t]) == bytes_of(types[t]));
        for (f = 0; f < 7; f++) {
            const int ok = n == 3 ? fmts[f] == GL_RGB : fmts[f] == GL_RGBA || fmts[f] == GL_BGRA_EXT;
            CHECK(dgl_px_error(fmts[f], types[t]) == (ok ? 0 : GL_INVALID_OPERATION));
        }
    }
    CHECK(dgl_px_error(GL_RGB, GL_UNSIGNED_SHORT) == GL_INVALID_ENUM);
    CHECK(dgl_px_error(GL_RGBA, GL_FLOAT) == GL_INVALID_ENUM);
    CHECK(dgl_px_error(GL_RGBA, GL_UNSIGNED_BYTE) == GL_INVALID_ENUM);   /* (not packed: texture.c's own path) */
    CHECK(dgl_px_bytes(GL_UNSIGNED_SHORT) == 0);
}

/* One value of a type in a format: unpacked as GL's arithmetic gives, and packed back. 0 when both hold. */
static int one(GLenum format, GLenum type, uint32_t v, int exact_back)
{
    unsigned char src[4], rgba[4], back[4];
    unsigned c[4], want[4];
    int w[4], k, b = bytes_of(type);
    const int n = fields(type, v, c, w);
    put(v, b, src);
    if (dgl_px_unpack(format, type, src, 1, rgba) != 0)
        return 1;
    for (k = 0; k < 4; k++)
        want[k] = k < n ? expand(c[k], w[k]) : 255;
    if (format == GL_BGRA_EXT) {                        /* (the format's order: B, G, R, A) */
        unsigned s = want[0];
        want[0] = want[2], want[2] = s;
    }
    for (k = 0; k < 4; k++)
        if (rgba[k] != want[k])
            return 2;
    if (dgl_px_pack(format, type, rgba, 1, back) != 0)
        return 3;
    if (exact_back)
        return get(back, b) == v ? 0 : 4;
    {                                                   /* (10 bits through a byte: within its quantisation) */
        unsigned c2[4];
        int w2[4];
        fields(type, get(back, b), c2, w2);
        for (k = 0; k < n; k++) {
            const int d = (int)c2[k] - (int)c[k];
            if (d > 2 || d < -2)
                return 5;
        }
    }
    return 0;
}

static void values(void)
{
    int t, bad = 0, checked = 0;
    for (t = 0; t < 12; t++) {
        const GLenum type = types[t];
        unsigned cc[4];
        int w[4], f;
        const int n = fields(type, 0, cc, w);
        const GLenum fmts[2] = { n == 3 ? GL_RGB : GL_RGBA, GL_BGRA_EXT };
        for (f = 0; f < (n == 3 ? 1 : 2); f++) {
            const int b = bytes_of(type);
            if (b <= 2) {                               /* every value */
                uint32_t v;
                for (v = 0; v < (1u << (8 * b)); v++, checked++)
                    if (one(fmts[f], type, v, 1) && bad++ < 5)
                        fprintf(stderr, "  type %04x format %04x value %x\n", type, fmts[f], v);
            } else {                                    /* random values, and the extremes */
                uint32_t v = 0x12345678u;
                int i;
                for (i = 0; i < 100000; i++, checked++) {
                    v = v * 1664525u + 1013904223u;
                    if (one(fmts[f], type, i == 0 ? 0 : i == 1 ? 0xFFFFFFFFu : v, w[0] == 8) && bad++ < 5)
                        fprintf(stderr, "  type %04x format %04x value %x\n", type, fmts[f], v);
                }
            }
        }
    }
    CHECK(bad == 0);
    printf("pixpack: %d values unpacked and packed back, %d wrong\n", checked, bad);
}

/* Bytes packed as round(c max / 255), every byte, each width */
static void packing(void)
{
    unsigned char rgba[4], out[4];
    unsigned c;
    int bad = 0;
    for (c = 0; c < 256; c++) {
        rgba[0] = rgba[1] = rgba[2] = rgba[3] = (unsigned char)c;
        dgl_px_pack(GL_RGB, GL_UNSIGNED_SHORT_5_6_5, rgba, 1, out);
        bad += get(out, 2) != (((c * 31 + 127) / 255) << 11 | ((c * 63 + 127) / 255) << 5 | (c * 31 + 127) / 255);
        dgl_px_pack(GL_RGB, GL_UNSIGNED_BYTE_3_3_2, rgba, 1, out);
        bad += out[0] != (((c * 7 + 127) / 255) << 5 | ((c * 7 + 127) / 255) << 2 | (c * 3 + 127) / 255);
        dgl_px_pack(GL_BGRA_EXT, GL_UNSIGNED_SHORT_1_5_5_5_REV, rgba, 1, out);
        bad += get(out, 2) != ((c >= 128) << 15 | ((c * 31 + 127) / 255) * 0x421u);
        dgl_px_pack(GL_RGBA, GL_UNSIGNED_INT_10_10_10_2, rgba, 1, out);
        bad += get(out, 4) != (((c * 1023 + 127) / 255) * (1u << 22 | 1u << 12 | 1u << 2) | (c * 3 + 127) / 255);
    }
    CHECK(bad == 0);
}

/* A 565, 1555 or 4444 texel uploaded comes back exactly as the card stores it: the Matrox's formats (TW16, TW15,
 * TW12: its rounding), the NV layer's truncation */
static void stored(void)
{
    unsigned char src[2], rgba[4];
    uint16_t hw;
    uint32_t v;
    int bad16 = 0, bad15 = 0, bad12 = 0, badt = 0;
    for (v = 0; v < 65536; v++) {
        put(v, 2, src);
        dgl_px_unpack(GL_RGB, GL_UNSIGNED_SHORT_5_6_5, src, 1, rgba);
        dgl_pack_row(DGL_TW16, 0, rgba, 1, &hw);
        bad16 += hw != v;
        badt += (uint32_t)((rgba[0] >> 3) << 11 | (rgba[1] >> 2) << 5 | rgba[2] >> 3) != v;
        dgl_px_unpack(GL_BGRA_EXT, GL_UNSIGNED_SHORT_1_5_5_5_REV, src, 1, rgba);
        dgl_pack_row(DGL_TW15, 0, rgba, 1, &hw);
        bad15 += hw != v;
        dgl_px_unpack(GL_BGRA_EXT, GL_UNSIGNED_SHORT_4_4_4_4_REV, src, 1, rgba);
        dgl_pack_row(DGL_TW12, 0, rgba, 1, &hw);
        bad12 += hw != v;
    }
    CHECK(bad16 == 0 && bad15 == 0 && bad12 == 0 && badt == 0);
    printf("pixpack: the card's 16-bit forms of 65536 texels each: 565 %d, 1555 %d, 4444 %d, 565 truncated %d wrong\n",
           bad16, bad15, bad12, badt);
}

/* glReadPixels / glGetTexImage of a packed type: the bytes read tight, packed into rows with the program's alignment,
 * the padding left as it was; a mismatched pair GL_INVALID_OPERATION and nothing written */
static void reads(void)
{
    unsigned char rgba[5 * 3 * 4], out[64], want[2];
    int y, x, k, ok = 1;
    dgl_gl_reset();
    fake_rgba(rgba, 5, 3);
    dgl_gl.pack_align = 8;
    memset(out, 0xEE, sizeof out);
    dgl_px_read_pixels(0, 0, 5, 3, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, out);
    CHECK(seen_align == 1 && dgl_gl.pack_align == 8 && glGetError() == GL_NO_ERROR);
    for (y = 0; y < 3; y++) {
        for (x = 0; x < 5; x++) {
            dgl_px_pack(GL_RGB, GL_UNSIGNED_SHORT_5_6_5, rgba + (y * 5 + x) * 4, 1, want);
            ok &= out[y * 16 + x * 2] == want[0] && out[y * 16 + x * 2 + 1] == want[1];
        }
        for (k = 10; k < 16; k++)
            ok &= y == 2 || out[y * 16 + k] == 0xEE;        /* (the rows' padding to 8 bytes untouched) */
    }
    CHECK(ok);
    memset(out, 0xEE, sizeof out);
    dgl_px_read_pixels(0, 0, 5, 3, GL_RGBA, GL_UNSIGNED_SHORT_5_6_5, out);
    CHECK(glGetError() == GL_INVALID_OPERATION && out[0] == 0xEE);
    dgl_px_read_pixels(0, 0, 5, 3, GL_RGBA, GL_UNSIGNED_SHORT, out);
    CHECK(glGetError() == GL_INVALID_ENUM && out[0] == 0xEE);
    dgl_gl.pack_align = 2;
    memset(out, 0xEE, sizeof out);
    dgl_px_get_tex_image(GL_TEXTURE_2D, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE_3_3_2, out);
    CHECK(glGetError() == GL_INVALID_OPERATION);
    dgl_px_get_tex_image(GL_TEXTURE_2D, 0, GL_RGB, GL_UNSIGNED_BYTE_3_3_2, out);
    ok = glGetError() == GL_NO_ERROR && seen_align == 1;
    for (y = 0; y < 3; y++) {
        for (x = 0; x < 5; x++) {
            dgl_px_pack(GL_RGB, GL_UNSIGNED_BYTE_3_3_2, rgba + (y * 5 + x) * 4, 1, want);
            ok &= out[y * 6 + x] == want[0];
        }
        ok &= y == 2 || out[y * 6 + 5] == 0xEE;
    }
    CHECK(ok);
}

/* texture.c's rows: GL_UNPACK_ALIGNMENT's padding skipped, the internal format's class applied (RGB: alpha 1) */
static void rows(void)
{
    unsigned char src[2 * 8], rgba[3 * 3 * 4];
    int i, ok = 1;
    dgl_gl_reset();
    for (i = 0; i < 16; i++)
        src[i] = (unsigned char)(i * 29 + 3);
    dgl_px_unpack_rows(GL_BGRA_EXT, GL_UNSIGNED_SHORT_1_5_5_5_REV, src, 3, 2, rgba, 3 * 4, DGL_IF_RGB);   /* (rows of 8) */
    for (i = 0; i < 6; i++) {
        unsigned char want[4];
        dgl_px_unpack(GL_BGRA_EXT, GL_UNSIGNED_SHORT_1_5_5_5_REV, src + (i / 3) * 8 + (i % 3) * 2, 1, want);
        ok &= !memcmp(rgba + i * 4, want, 3) && rgba[i * 4 + 3] == 255;
    }
    CHECK(ok);
    dgl_gl.unpack_align = 1;
    dgl_px_unpack_rows(GL_RGB, GL_UNSIGNED_BYTE_3_3_2, src, 3, 3, rgba, 3 * 4, DGL_IF_LUMINANCE);    /* (tight) */
    for (i = 0, ok = 1; i < 9; i++) {
        unsigned char want[4];
        dgl_px_unpack(GL_RGB, GL_UNSIGNED_BYTE_3_3_2, src + i, 1, want);
        ok &= rgba[i * 4] == want[0] && rgba[i * 4 + 1] == want[0] && rgba[i * 4 + 2] == want[0];
    }
    CHECK(ok);
    CHECK(dgl_px_upload_ok(GL_RGB, GL_UNSIGNED_SHORT_5_6_5) && glGetError() == GL_NO_ERROR);
    CHECK(!dgl_px_upload_ok(GL_BGR_EXT, GL_UNSIGNED_SHORT_5_6_5) && glGetError() == GL_INVALID_OPERATION);
    CHECK(!dgl_px_upload_ok(GL_RGB, GL_SHORT) && glGetError() == GL_INVALID_ENUM);
}

void unit_run(void)
{
    rows();
    pairing();
    values();
    packing();
    stored();
    reads();
}
