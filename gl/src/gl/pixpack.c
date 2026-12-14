/* pixpack.c - the packed pixel types (GL 1.2's and GL_EXT_packed_pixels'): GL_UNSIGNED_BYTE_3_3_2 and 2_3_3_REV,
 * GL_UNSIGNED_SHORT_5_6_5 and 5_6_5_REV, 4_4_4_4 and 4_4_4_4_REV, 5_5_5_1 and 1_5_5_5_REV, GL_UNSIGNED_INT_8_8_8_8 and
 * 8_8_8_8_REV, 10_10_10_2 and 2_10_10_10_REV. NFS II SE's Glide on OpenGL (NFSIISE) uploads every texture so.
 *
 * A packed type goes with GL_RGB (the three-component ones) or GL_RGBA and GL_BGRA (the four-component ones), as GL
 * 1.2 pairs them: any other format is GL_INVALID_OPERATION. Its components are the format's, in the format's order:
 * the first in the most significant bits, or with _REV in the least.
 *
 * Unpacked (glTexImage2D, glTexSubImage2D) into RGBA8, texture.c's shadow copy: a component c of n bits becomes
 * round(255 c / (2^n - 1)), its value c / (2^n - 1) to within half a level. That comes back exactly to c wherever a
 * back end keeps n bits or more: the Matrox's q() rounds, the NV layer truncates, both give c again (texstore.c's
 * RGB565 forms too), so a 565, 1555 or 4444 texture is stored as given on a card that keeps it in that format. Packed
 * (glReadPixels, glGetTexImage) from RGBA8 as round(c8 (2^n - 1) / 255): never a tie, as 2^n - 1 is odd.
 *
 * Cold: none of it runs unless a program asks for a packed type. DJGPP builds put its code after all other code
 * (gl/Makefile: -ffunction-sections, -fno-jump-tables); its tables are made at the first use. */
#include "gl_state.h"
#include "gl_tex.h"
#include "../dgl/dgl.h"
#include <stdlib.h>
#include <string.h>

/* A type's layout: bytes a pixel, components (3 or 4), and each component's shift and width in the format's order */
typedef struct { unsigned char bytes, n, shift[4], bits[4]; } px_layout;

/* (constant tables in a section of their own, after all code as the functions are: COFF keeps .rodata in .text) */
#define PX_RODATA __attribute__((section(".rodata.dgl_px")))

static int layout(GLenum type, px_layout *L)
{
    static const struct { GLenum type; px_layout l; } t[] PX_RODATA = {
        { GL_UNSIGNED_BYTE_3_3_2,           { 1, 3, { 5, 2, 0, 0 },    { 3, 3, 2, 0 } } },
        { GL_UNSIGNED_BYTE_2_3_3_REV,       { 1, 3, { 0, 3, 6, 0 },    { 3, 3, 2, 0 } } },
        { GL_UNSIGNED_SHORT_5_6_5,          { 2, 3, { 11, 5, 0, 0 },   { 5, 6, 5, 0 } } },
        { GL_UNSIGNED_SHORT_5_6_5_REV,      { 2, 3, { 0, 5, 11, 0 },   { 5, 6, 5, 0 } } },
        { GL_UNSIGNED_SHORT_4_4_4_4,        { 2, 4, { 12, 8, 4, 0 },   { 4, 4, 4, 4 } } },
        { GL_UNSIGNED_SHORT_4_4_4_4_REV,    { 2, 4, { 0, 4, 8, 12 },   { 4, 4, 4, 4 } } },
        { GL_UNSIGNED_SHORT_5_5_5_1,        { 2, 4, { 11, 6, 1, 0 },   { 5, 5, 5, 1 } } },
        { GL_UNSIGNED_SHORT_1_5_5_5_REV,    { 2, 4, { 0, 5, 10, 15 },  { 5, 5, 5, 1 } } },
        { GL_UNSIGNED_INT_8_8_8_8,          { 4, 4, { 24, 16, 8, 0 },  { 8, 8, 8, 8 } } },
        { GL_UNSIGNED_INT_8_8_8_8_REV,      { 4, 4, { 0, 8, 16, 24 },  { 8, 8, 8, 8 } } },
        { GL_UNSIGNED_INT_10_10_10_2,       { 4, 4, { 22, 12, 2, 0 },  { 10, 10, 10, 2 } } },
        { GL_UNSIGNED_INT_2_10_10_10_REV,   { 4, 4, { 0, 10, 20, 30 }, { 10, 10, 10, 2 } } },
    };
    size_t i;
    for (i = 0; i < sizeof t / sizeof t[0]; i++)
        if (t[i].type == type) {
            *L = t[i].l;
            return 1;
        }
    return 0;
}

int dgl_px_error(GLenum format, GLenum type)
{
    px_layout L;
    if (!layout(type, &L))
        return GL_INVALID_ENUM;
    if (L.n == 3 ? format != GL_RGB : format != GL_RGBA && format != GL_BGRA_EXT)
        return GL_INVALID_OPERATION;
    return 0;
}

int dgl_px_bytes(GLenum type)
{
    px_layout L;
    return layout(type, &L) ? L.bytes : 0;
}

/* The tables, made at the first use (one pointer of state: no other static data): by width n (1-6, 8 and 10 bits),
 * c -> its byte (ex) and a byte -> c (in) */
static struct px_tables {
    const unsigned char *ex[11];
    const uint16_t *in[11];
    unsigned char e[2 + 4 + 8 + 16 + 32 + 64 + 256 + 1024];
    uint16_t q[8 * 256];
} *T;

static int tables(void)
{
    static const int widths[] PX_RODATA = { 1, 2, 3, 4, 5, 6, 8, 10 };
    struct px_tables *t;
    unsigned char *e;
    uint16_t *q;
    unsigned c, max;
    size_t k;
    if (T)
        return 0;
    if (!(t = (struct px_tables *)malloc(sizeof *t)))
        return -1;
    e = t->e, q = t->q;
    for (k = 0; k < sizeof widths / sizeof widths[0]; k++) {
        const int n = widths[k];
        max = (1u << n) - 1;
        t->ex[n] = e, t->in[n] = q;
        for (c = 0; c <= max; c++)
            e[c] = (unsigned char)((c * 255u * 2u + max) / (max * 2u));     /* round(255 c / max) */
        for (c = 0; c < 256; c++)
            q[c] = (uint16_t)((c * max + 127u) / 255u);                        /* round(c max / 255) */
        e += max + 1, q += 256;
    }
    T = t;
    return 0;
}

/* The format's components in RGBA order: where R, G, B and A come from (the component's index; 4: none) */
static void order(GLenum format, int rgba_of[4])
{
    if (format == GL_BGRA_EXT)
        rgba_of[0] = 2, rgba_of[1] = 1, rgba_of[2] = 0, rgba_of[3] = 3;
    else
        rgba_of[0] = 0, rgba_of[1] = 1, rgba_of[2] = 2, rgba_of[3] = format == GL_RGB ? 4 : 3;
}

static uint32_t word_at(const unsigned char *p, int bytes)
{
    if (bytes == 1)
        return p[0];
    if (bytes == 2)
        return (uint32_t)p[0] | (uint32_t)p[1] << 8;
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int dgl_px_unpack(GLenum format, GLenum type, const unsigned char *src, long n, unsigned char *dst)
{
    px_layout L;
    int o[4], k;
    long i;
    if (dgl_px_error(format, type) || !layout(type, &L) || tables() != 0)
        return -1;
    order(format, o);
    for (i = 0; i < n; i++, src += L.bytes, dst += 4) {
        const uint32_t w = word_at(src, L.bytes);
        for (k = 0; k < 4; k++) {
            const int c = o[k];
            dst[k] = c > 3 ? 255 : T->ex[L.bits[c]][(w >> L.shift[c]) & ((1u << L.bits[c]) - 1u)];
        }
    }
    return 0;
}

int dgl_px_pack(GLenum format, GLenum type, const unsigned char *rgba, long n, unsigned char *dst)
{
    px_layout L;
    int o[4], k;
    long i;
    if (dgl_px_error(format, type) || !layout(type, &L) || tables() != 0)
        return -1;
    order(format, o);
    for (i = 0; i < n; i++, rgba += 4, dst += L.bytes) {
        uint32_t w = 0;
        for (k = 0; k < 4; k++)
            if (o[k] <= 3)
                w |= (uint32_t)T->in[L.bits[o[k]]][rgba[k]] << L.shift[o[k]];
        dst[0] = (unsigned char)w;
        if (L.bytes > 1)
            dst[1] = (unsigned char)(w >> 8);
        if (L.bytes > 2)
            dst[2] = (unsigned char)(w >> 16), dst[3] = (unsigned char)(w >> 24);
    }
    return 0;
}

/* ---- Uploads: texture.c's check and rows -------------------------------------------------------------------------- */

/* A packed type with its format for an upload: 1, or 0 with the error recorded */
int dgl_px_upload_ok(GLenum format, GLenum type)
{
    const int e = dgl_px_error(format, type);
    if (e)
        dgl_gl_error(e);
    return !e;
}

/* Client rows of a packed type (with GL_UNPACK_ALIGNMENT) into RGBA8, then what the internal format's class keeps
 * (texture.c's unpack for bytes, as it does) */
void dgl_px_unpack_rows(GLenum format, GLenum type, const void *pixels, int w, int h, unsigned char *dst, int dst_stride,
                        int ifc)
{
    const int stride = (w * dgl_px_bytes(type) + dgl_gl.unpack_align - 1) / dgl_gl.unpack_align * dgl_gl.unpack_align;
    int y;
    for (y = 0; y < h; y++) {
        unsigned char *d = dst + (size_t)y * dst_stride;
        if ((y & 15) == 15)
            dgl_yield_maybe(0);
        dgl_px_unpack(format, type, (const unsigned char *)pixels + (size_t)y * stride, w, d);
        dgl_apply_ifmt(ifc, d, w);
    }
}

/* ---- Reads: glReadPixels and glGetTexImage of a packed type --------------------------------------------------------
 * The pixels read as GL_RGBA bytes (the entry point's own path, its rows packed tight: GL_PACK_ALIGNMENT 1 meanwhile),
 * then packed into the program's rows with its alignment. */
static int read_check(GLenum format, GLenum type)
{
    const int e = dgl_px_error(format, type);
    if (e) {
        dgl_gl_error(e);
        return 0;
    }
    return 1;
}

static void pack_rows(GLenum format, GLenum type, const unsigned char *rgba, int w, int h, void *pixels)
{
    const int b = dgl_px_bytes(type);
    const size_t stride = ((size_t)w * b + dgl_gl.pack_align - 1) / dgl_gl.pack_align * dgl_gl.pack_align;
    int y;
    for (y = 0; y < h; y++)
        dgl_px_pack(format, type, rgba + (size_t)y * w * 4, w, (unsigned char *)pixels + y * stride);
}

void dgl_px_read_pixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, GLvoid *pixels)
{
    unsigned char *tmp;
    GLint align = dgl_gl.pack_align;
    if (!read_check(format, type))
        return;
    if (w < 0 || h < 0) { dgl_gl_error(GL_INVALID_VALUE); return; }
    if (!w || !h)
        return;
    if (!(tmp = (unsigned char *)malloc((size_t)w * h * 4))) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    dgl_gl.pack_align = 1;
    glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    dgl_gl.pack_align = align;
    pack_rows(format, type, tmp, w, h, pixels);
    free(tmp);
}

void dgl_px_get_tex_image(GLenum target, GLint level, GLenum format, GLenum type, GLvoid *pixels)
{
    unsigned char *tmp;
    GLint align = dgl_gl.pack_align, w = 0, h = 0;
    if (!dgl_tex_target_ok(target)) { dgl_gl_error(GL_INVALID_ENUM); return; }   /* (gettex.c's own test, as it was) */
    if (!read_check(format, type))
        return;
    if (level < 0 || level >= DGL_MAX_LEVELS) { dgl_gl_error(GL_INVALID_VALUE); return; }
    glGetTexLevelParameteriv(target, level, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(target, level, GL_TEXTURE_HEIGHT, &h);
    if (w <= 0 || h <= 0)
        return;
    if (!(tmp = (unsigned char *)malloc((size_t)w * h * 4))) { dgl_gl_error(GL_OUT_OF_MEMORY); return; }
    memset(tmp, 0, (size_t)w * h * 4);
    dgl_gl.pack_align = 1;
    glGetTexImage(target, level, GL_RGBA, GL_UNSIGNED_BYTE, tmp);
    dgl_gl.pack_align = align;
    pack_rows(format, type, tmp, w, h, pixels);
    free(tmp);
}
