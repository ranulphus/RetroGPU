/* sistri0.c - SISTRI0: the SiS 6326's first triangles by register writes (docs/sis6326.md, SI2; STRI0's way,
 * tests/savage/stri0.c, whose name is the Savage4's). In a 640x480x16 mode with the 3D engine on (SR39 D2, the Turbo
 * Queue split for 3D), each step named before it runs:
 *
 *   gouraud     one Gouraud triangle (red, green, blue corners at sixteenths of a pixel) into the screen, no Z:
 *               coverage against pixel centres at halves and at wholes (which the chip samples: SISTRI's xyb=),
 *               the colours against the plane through the vertices
 *   depth       three overlapping triangles at z 0.5, 0.25 and 0.75 (LESS, written), the Z buffer at 1 MB: which
 *               won each pixel, and the Z16 the chip wrote for each z (the P3: z x 32768)
 *   z-wraps     the same with Z at 5 MB: the P3's chip wrote it at 1 MB instead (its twin): passes while it wraps
 *   zrange      squares at z from -1 to 4: the Z16 for each (SISTRI0-ZRANGE), whether 0.5 + 1/65536 is told apart
 *               from 0.5 and whether 1..2 reaches the upper half (16 bits by sis_3d_zmul 2)
 *   texture     one triangle textured (REPLACE, NEAREST) from a 64 x 64 RGB565 texture at 6 MB, its twin at 2 MB
 *               magenta: the texels against OpenGL's sampling, and whether any came from the twin (tex-high)
 *   dest-wraps  the Gouraud triangle drawn into a buffer at 7 MB: the P3's chip drew it at 3 MB (its twin)
 *   gouraud-15  (not with no15) in a 640x480x15 mode, the destination 555
 *   dest-8      (not with no8) in a 640x480x8 mode, the destination format 00 ("index or RGB 8bpp", no sub-codes):
 *               what the pixels hold (RGB332 counted), informational
 *
 *   SISTRI0 [xyb=F] [uvb=F] [prset] [notq] [nohigh] [no15] [no8]
 *
 *   xyb, uvb  sis_3d_xy_bias (-0.5 by default: the chip samples at whole pixels) and sis_3d_uv_bias (0)
 *   prset     TenPRSET (8A00 D11, "primitive set-up enable", which neither driver sets) on, for a run where
 *             nothing draws
 *   notq      the Turbo Queue off
 *   nohigh    Z and the texture in the low 4 MB (1 MB and 2 MB), no dest-high: the other steps without the upper
 *             4 MB's question
 *
 * Writes: the layer's (sis6326.h: SR05, SR0B, SR27, SR2C/SR3C, SR39 D2, the 4F02 mode sets) and its 3D registers
 * 8800-8AFF (vertices, TPRIMSET, TEND, the state); the 2D engine clears the screen; the CPU writes the Z buffer
 * (5 MB, 600 KB), the texture (6 MB, 8 KB), the sentinels (1, 2 and 3 MB) and reads them all back. Everything put
 * back at the end (test "restore"). Output: HX lines on COM1 and in <HX_OUT or C:\OUT>\SISTRI0.TXT; SISTRI0-STEP
 * lines before each step. */
#include "hx.h"
#include "sisrun.h"
#include "sisref.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define MB (1u << 20)

static uint32_t zoff = 1 * MB, toff = 6 * MB, doff = 7 * MB, zhigh = 5 * MB;
static int pitch, nohigh;

typedef struct { double x, y, z; uint32_t argb; } V;

static const V tris[3][3] = {
    { { 100.1875, 100.3125, 0.5, 0xFFFF0000u }, { 500.4375, 120.0625, 0.5, 0xFF00FF00u }, { 300.5625, 400.6875, 0.5, 0xFF0000FFu } },
    { { 200.3125, 150.1875, 0.25, 0xFFFFFFFFu }, { 450.0625, 160.5625, 0.25, 0xFFFFFFFFu }, { 320.6875, 350.4375, 0.25, 0xFFFFFFFFu } },
    { { 150.5625, 300.0625, 0.75, 0xFFFFFF00u }, { 250.1875, 50.4375, 0.75, 0xFFFFFF00u }, { 400.3125, 380.5625, 0.75, 0xFFFFFF00u } },
};

static void to_vertices(const V *t, sis_vertex *sv, sr_vertex *rv, double u_scale)
{
    int i;
    for (i = 0; i < 3; i++) {
        memset(&sv[i], 0, sizeof sv[i]);
        memset(&rv[i], 0, sizeof rv[i]);
        sv[i].x = (float)t[i].x, sv[i].y = (float)t[i].y, sv[i].z = (float)t[i].z, sv[i].w = 1.0f;
        sv[i].argb = t[i].argb, sv[i].fs = 0xFF000000u;
        sv[i].u = (float)(t[i].x * u_scale), sv[i].v = (float)(t[i].y * u_scale);
        rv[i].x = t[i].x, rv[i].y = t[i].y, rv[i].z = t[i].z, rv[i].w = 1;
        rv[i].r = (t[i].argb >> 16) & 255, rv[i].g = (t[i].argb >> 8) & 255, rv[i].b = t[i].argb & 255;
        rv[i].a = t[i].argb >> 24, rv[i].f = 255, rv[i].u = sv[i].u, rv[i].v = sv[i].v;
    }
}

static int synced(const char *what)
{
    if (sis_3d_sync(2000000) < 0) {
        hx_test(what, 0, "the engine stuck: %s (%04x); TSTATUS %08lx", sis_dead_why, sis_dead_status,
                (unsigned long)sis_3d_status());
        return 0;
    }
    return 1;
}

static void fill_words(uint32_t off, uint32_t bytes, uint16_t v)
{
    volatile uint16_t *p = (volatile uint16_t *)(sis.fb + off);
    uint32_t i;
    for (i = 0; i < bytes / 2; i++)
        p[i] = v;
}

static uint32_t changed_words(uint32_t off, uint32_t bytes, uint16_t v)
{
    volatile uint16_t *p = (volatile uint16_t *)(sis.fb + off);
    uint32_t i, n = 0;
    for (i = 0; i < bytes / 2; i++)
        n += p[i] != v;
    return n;
}

static void clear_screen(void)
{
    sis_set_target(0, pitch, sis.mode_bpp);
    sis_set_clip(0, 0, W, H);
    sis_fill(0, 0, W, H, 0);
    (void)sis_sync(2000000);
}

/* Coverage against centres at halves and at wholes; the better one kept in sr.centre */
static void centres(const sis_vertex *sv, const sr_vertex *rv, long *halves, long *wholes, uint32_t at)
{
    sr_result r;
    sr.centre = 0.5;
    sr_clear(0, 0xFFFF);
    sr_tri(&rv[0], &rv[1], &rv[2]);
    sr_compare(sis.fb + at, pitch, 255, &r);
    *halves = r.cover;
    sr.centre = 0;
    sr_clear(0, 0xFFFF);
    sr_tri(&rv[0], &rv[1], &rv[2]);
    sr_compare(sis.fb + at, pitch, 255, &r);
    *wholes = r.cover;
    sr.centre = *wholes < *halves ? 0 : 0.5;
    (void)sv;
}

static void gouraud_case(const char *name, uint32_t at)
{
    sis_vertex sv[3];
    sr_vertex rv[3];
    sr_result r;
    long halves, wholes;
    to_vertices(tris[0], sv, rv, 0);
    sis_3d_texture(NULL);
    sis_3d_depth(0, SIS_Z_ALWAYS, 0);
    if (sis_tri(&sv[0], &sv[1], &sv[2]) < 0 || !synced(name))
        return;
    hx_log("SISTRI0-PRIM %s TPRIMSET %08lx; TSTATUS %08lx", name, (unsigned long)sis_3d_last_primset,
           (unsigned long)sis_3d_status());
    centres(sv, rv, &halves, &wholes, at);
    hx_log("SISTRI0-CENTRE %s pixels differing: %ld with centres at halves (OpenGL's), %ld at wholes", name, halves,
           wholes);
    sr_clear(0, 0xFFFF);
    sr_tri(&rv[0], &rv[1], &rv[2]);
    sr_compare(sis.fb + at, pitch, 1, &r);
    hx_test(name, r.drawn > 1000 && r.cover < 200 && r.colour * 100 < r.drawn,
            "%ld drawn; coverage %ld off (centres at %s), colour %ld beyond a step (steps 1/2/3+: %ld/%ld/%ld)%s%s",
            r.drawn, r.cover, sr.centre ? "halves" : "wholes", r.colour, r.hist[1], r.hist[2], r.hist[3],
            r.first[0] ? "; first: " : "", r.first);
}

/* depth at Z low (zat = zoff) or, for z-wraps, at 5 MB with its twin at 1 MB a sentinel */
static void depth_case(uint32_t zat, const char *name)
{
    sis_vertex sv[3];
    sr_vertex rv[3];
    sr_result r;
    uint32_t twin_changed;
    int k;
    const int high = zat >= SIS6326_LOW_BYTES;
    sisrun_step("%s: the screen cleared, Z at %06lx = ffff by the CPU%s, three triangles at z 0.5, 0.25, 0.75, LESS "
                "and written", name, (unsigned long)zat, high ? " (its twin 4 MB down a sentinel)" : "");
    clear_screen();
    fill_words(zat, (uint32_t)pitch * H, 0xFFFF);
    if (high)
        fill_words(zat - 4 * MB, (uint32_t)pitch * H, 0x5A5A);
    sis_3d_zbuf(zat, pitch);
    sis_3d_depth(1, SIS_Z_LESS, 1);
    sr_clear(0, 0xFFFF);
    sr.ztest = 1, sr.zfunc = SIS_Z_LESS, sr.zwrite = 1;
    for (k = 0; k < 3; k++) {
        to_vertices(tris[k], sv, rv, 0);
        if (sis_tri(&sv[0], &sv[1], &sv[2]) < 0)
            break;
        sr_tri(&rv[0], &rv[1], &rv[2]);
    }
    if (!synced(name))
        return;
    sr_compare(sis.fb, pitch, 1, &r);
    if (!high)
        hx_test(name, r.drawn > 1000 && r.cover < 300 && r.colour * 100 < r.drawn,
                "%ld drawn; coverage %ld off, colour %ld beyond a step%s%s", r.drawn, r.cover, r.colour,
                r.first[0] ? "; first: " : "", r.first);
    {   /* the Z16 written for each z, at a pixel inside each triangle's own area (the reference's winner) */
        static const int px[3][2] = { { 300, 130 }, { 320, 200 }, { 250, 80 } };    /* (each its triangle's alone, or
                                                                                         the nearest there) */
        int good = 0;
        for (k = 0; k < 3; k++) {
            const uint16_t zz = *(volatile uint16_t *)(sis.fb + zat + (uint32_t)px[k][1] * pitch + (uint32_t)px[k][0] * 2);
            const double z = tris[k][0].z;
            hx_log("SISTRI0-Z z=%.3f at %d,%d: Z16 %04x (x 65535 = %04x, x 65536 = %04x)", z, px[k][0], px[k][1], zz,
                   (unsigned)(z * 65535), (unsigned)(z * 65536 > 65535 ? 65535 : z * 65536));
            good += zz != 0xFFFF && (abs(zz - (int)(z * 32768)) <= 2 || abs(zz - (int)(z * 65535)) <= 2 ||
                                     abs(zz - (int)(z * 65536)) <= 2);
        }
        twin_changed = high ? changed_words(zat - 4 * MB, (uint32_t)pitch * H, 0x5A5A) : 0;
        /* (the P3, 2026-12-11: Z at 5 MB lands at 1 MB: a wrap is what's expected now, and a change is news) */
        if (high)
            hx_test("z-wraps", good == 0 && twin_changed > 0, "%d of 3 Z values found at %06lx; %lu words of the twin "
                    "at %06lx changed (%s)", good, (unsigned long)zat, (unsigned long)twin_changed,
                    (unsigned long)(zat - 4 * MB), twin_changed && !good ? "Z wraps to the low 4 MB, as found before"
                    : good == 3 && !twin_changed ? "the 3D engine now reads and writes Z above 4 MB" : "neither");
    }
    sis_3d_depth(0, SIS_Z_ALWAYS, 0);
    sr.ztest = sr.zwrite = 0;
}

/* zrange: what Z16 the chip writes for z across and past 0..1, and the step between neighbours: whether 1..2
 * reaches the upper half (16 bits by sis_3d_zmul 2) and how fine the steps are. Squares of 12 x 12 at each z
 * (ALWAYS, written), Z at zoff, each read back at its centre. */
static void zrange_case(void)
{
    static const double zs[] = { 0, 1.0 / 65536, 1.0 / 32768, 3.0 / 65536, 0.25, 0.5, 0.5 + 1.0 / 65536,
                                 0.5 + 1.0 / 32768, 0.75, 0.999, 1.0, 1.0 + 1.0 / 65536, 1.0 + 1.0 / 32768, 1.25, 1.5,
                                 1.75, 1.99997, 2.0, 2.5, 4.0, -0.25, -1.0 };
    const int n = (int)(sizeof zs / sizeof zs[0]);
    char line[400];
    int k, len, fine = 0, upper = 0;
    sisrun_step("zrange: %d squares at z from -1 to 4 (ALWAYS, written), Z at %06lx, each read back", n,
                (unsigned long)zoff);
    clear_screen();
    fill_words(zoff, (uint32_t)pitch * H, 0xAAAA);
    sis_3d_zbuf(zoff, pitch);
    sis_3d_depth(1, SIS_Z_ALWAYS, 1);
    for (k = 0; k < n; k++) {
        const float x0 = (float)(20 + (k % 11) * 50), y0 = (float)(40 + (k / 11) * 50);
        sis_vertex v[4];
        int i;
        for (i = 0; i < 4; i++) {
            memset(&v[i], 0, sizeof v[i]);
            v[i].x = x0 + (i & 1 ? 12 : 0), v[i].y = y0 + (i & 2 ? 12 : 0), v[i].z = (float)zs[k], v[i].w = 1;
            v[i].argb = 0xFF808080u, v[i].fs = 0xFF000000u;
        }
        (void)sis_tri(&v[0], &v[1], &v[2]);
        (void)sis_tri(&v[1], &v[3], &v[2]);
    }
    if (!synced("zrange"))
        return;
    len = snprintf(line, sizeof line, "SISTRI0-ZRANGE");
    for (k = 0; k < n; k++) {
        const int x = 20 + (k % 11) * 50 + 6, y = 40 + (k / 11) * 50 + 6;
        const uint16_t zz = *(volatile uint16_t *)(sis.fb + zoff + (uint32_t)y * pitch + (uint32_t)x * 2);
        len += snprintf(line + len, sizeof line - (size_t)len, " %.6g:%04x", zs[k], zz);
        if (k == 5)
            fine = zz;                      /* (0.5) */
        if (k == 6)
            fine = zz != fine ? 2 : 1;      /* (0.5 + 1/65536 told apart from 0.5: 16 bits there) */
        if (k == 14)
            upper = zz;                     /* (1.5) */
    }
    hx_log("%s", line);
    hx_test("zrange", 1, "z 0.5 + 1/65536 %s 0.5; z 1.5 wrote %04x (%s)", fine == 2 ? "told apart from" :
            "the same as", upper, upper >= 0xBF00 && upper <= 0xC100 ? "1..2 reaches the upper half: 16 bits by zmul 2"
            : "1..2 doesn't extend the range");
    sis_3d_depth(0, SIS_Z_ALWAYS, 0);
}

static void texture_case(void)
{
    static uint16_t tex[64 * 64];
    static uint32_t tex32[64 * 64];
    sis_texture t;
    sis_vertex sv[3];
    sr_vertex rv[3];
    sr_result r;
    long magenta = 0;
    int i, j;
    sisrun_step("texture: a 64 x 64 RGB565 texture at %06lx (the twin at %06lx magenta), one triangle REPLACE "
                "NEAREST, about 0.6 texels a pixel", (unsigned long)toff, (unsigned long)(toff - 4 * MB));
    clear_screen();
    for (j = 0; j < 64; j++)
        for (i = 0; i < 64; i++) {
            const unsigned rr = 32 + i * 3, gg = 32 + j * 3, bb = ((i ^ j) & 8) ? 224 : 96;
            tex[j * 64 + i] = (uint16_t)((rr >> 3) << 11 | (gg >> 2) << 5 | bb >> 3);
            tex32[j * 64 + i] = 0xFF000000u | (uint32_t)((rr >> 3) << 3 | rr >> 5) << 16 |
                                (uint32_t)((gg >> 2) << 2 | gg >> 6) << 8 | ((bb >> 3) << 3 | bb >> 5);
        }
    if (!nohigh)
        fill_words(toff - 4 * MB, 64 * 64 * 2, 0xF81F);
    memset(&t, 0, sizeof t);
    t.base = toff, t.fmt = SIS_TEX_RGB565, t.lw = t.lh = 6, t.levels = 1, t.env = SIS_ENV_REPLACE;
    t.min_filter = SIS_MIN_NEAREST, t.wrap_u = t.wrap_v = SIS_WRAP_REPEAT;
    if (sis_tex_load(&t, 0, tex) < 0) {
        hx_test("texture", 0, "the texture couldn't be written at %06lx", (unsigned long)toff);
        return;
    }
    sis_3d_texture(&t);
    sr_reset(16);
    sr.tex = 1, sr.env = 0, sr.lw = sr.lh = 6, sr.levels = 1, sr.texel[0] = tex32, sr.has_alpha = 0;
    to_vertices(tris[0], sv, rv, 0);
    for (i = 0; i < 3; i++)                 /* (0.6 texels a pixel, from a corner of the texture) */
        sv[i].u = (float)((tris[0][i].x - 100) * 0.6 / 64), sv[i].v = (float)((tris[0][i].y - 100) * 0.6 / 64),
        rv[i].u = sv[i].u, rv[i].v = sv[i].v;
    if (sis_tri(&sv[0], &sv[1], &sv[2]) < 0 || !synced("texture"))
        return;
    sr_clear(0, 0xFFFF);
    sr_tri(&rv[0], &rv[1], &rv[2]);
    sr_compare(sis.fb, pitch, 1, &r);
    for (j = 0; j < H; j++)
        for (i = 0; i < W; i++)
            magenta += *(volatile uint16_t *)(sis.fb + (uint32_t)j * pitch + (uint32_t)i * 2) == 0xF81F;
    hx_test("texture", r.drawn > 1000 && r.cover < 200 && r.colour * 20 < r.drawn,
            "%ld drawn; coverage %ld off, texels %ld beyond a step (steps 1/2/3+: %ld/%ld/%ld)%s%s", r.drawn, r.cover,
            r.colour, r.hist[1], r.hist[2], r.hist[3], r.first[0] ? "; first: " : "", r.first);
    if (!nohigh)
        hx_test("tex-high", magenta == 0 && r.colour * 20 < r.drawn, "%ld magenta pixels (the twin's texels at "
                "%06lx)%s", magenta, (unsigned long)(toff - 4 * MB), magenta ? ": texture reads wrap to the low 4 MB"
                : r.colour * 20 < r.drawn ? ": the 3D engine reads textures above 4 MB" : "");
    sis_3d_texture(NULL);
    sr.tex = 0;
}

static void dest_high_case(void)
{
    uint32_t twin;
    sisrun_step("dest-wraps: %06lx (600 KB) = 0 and its twin at %06lx = 5a5a by the CPU, the Gouraud triangle "
                "drawn into %06lx, both read back", (unsigned long)doff, (unsigned long)(doff - 4 * MB),
                (unsigned long)doff);
    fill_words(doff, (uint32_t)pitch * H, 0);
    fill_words(doff - 4 * MB, (uint32_t)pitch * H, 0x5A5A);
    sis_3d_target(doff, pitch, 16, W, H);
    {
        sis_vertex sv[3];
        sr_vertex rv[3];
        to_vertices(tris[0], sv, rv, 0);
        sis_3d_texture(NULL);
        sis_3d_depth(0, SIS_Z_ALWAYS, 0);
        if (sis_tri(&sv[0], &sv[1], &sv[2]) < 0 || !synced("dest-wraps"))
            return;
    }
    twin = changed_words(doff - 4 * MB, (uint32_t)pitch * H, 0x5A5A);
    hx_test("dest-wraps", twin > 50000 && changed_words(doff, (uint32_t)pitch * H, 0) == 0, "%lu words of the twin at "
            "%06lx changed, %lu at %06lx (%s)", (unsigned long)twin, (unsigned long)(doff - 4 * MB),
            (unsigned long)changed_words(doff, (uint32_t)pitch * H, 0), (unsigned long)doff,
            twin ? "the destination wraps to the low 4 MB, as found before" : "news: not wrapped");
    sis_3d_target(0, pitch, 16, W, H);
}

static void dest8_case(void)
{
    sis_vertex sv[3];
    sr_vertex rv[3];
    long inside = 0, nonzero = 0, rgb332 = 0;
    int x, y;
    sis_mode m;
    sisrun_step("dest-8: a 640x480x8 mode, the destination format 00, the Gouraud triangle");
    if (sisrun_mode(W, H, 8, &m) < 0)
        return;
    pitch = m.pitch_bytes;
    clear_screen();
    sis_3d_target(0, pitch, 8, W, H);
    to_vertices(tris[0], sv, rv, 0);
    if (sis_tri(&sv[0], &sv[1], &sv[2]) < 0 || !synced("dest-8"))
        return;
    sr_reset(16);
    sr_clear(0, 0xFFFF);
    sr_tri(&rv[0], &rv[1], &rv[2]);
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const uint8_t p = sis.fb[(uint32_t)y * pitch + (uint32_t)x];
            const uint16_t want = sr_col[y * W + x];
            if (sr_mask[y * W + x] != 1)
                continue;
            inside++;
            nonzero += p != 0;
            {   /* (565 back to 8 bits a channel, then RGB332) */
                const int r = (want >> 11) << 3, g = ((want >> 5) & 63) << 2, b = (want & 31) << 3;
                const int q = (r >> 5) << 5 | (g >> 5) << 2 | b >> 6;
                rgb332 += abs(((p >> 5) & 7) - (q >> 5)) <= 1 && abs(((p >> 2) & 7) - ((q >> 2) & 7)) <= 1 &&
                          abs((p & 3) - (q & 3)) <= 1;
            }
        }
    hx_log("SISTRI0-DEST8 at 300,200: %02x; at 150,110: %02x; at 480,121: %02x; at 300,390: %02x",
           sis.fb[200u * pitch + 300], sis.fb[110u * pitch + 150], sis.fb[121u * pitch + 480], sis.fb[390u * pitch + 300]);
    hx_test("dest-8", 1, "%ld pixels inside, %ld not 0, %ld within a step of RGB332 (informational)", inside, nonzero,
            rgb332);
}

int main(int argc, char **argv)
{
    sis_mode m;
    int i, no15 = 0, no8 = 0, prset = 0;
    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "xyb=", 4)) sis_3d_xy_bias = (float)atof(argv[i] + 4);
        else if (!strncmp(argv[i], "uvb=", 4)) sis_3d_uv_bias = (float)atof(argv[i] + 4);
        else if (!strcmp(argv[i], "prset")) prset = 1;
        else if (!strcmp(argv[i], "notq")) sis_tq_wanted = 0;
        else if (!strcmp(argv[i], "nohigh")) nohigh = 1;
        else if (!strcmp(argv[i], "no15")) no15 = 1;
        else if (!strcmp(argv[i], "no8")) no8 = 1;
    }
    sisrun_init(argv, "SISTRI0", "SISTRI0.TXT");
    hx_log("SISTRI0-ARGS xyb=%.3f uvb=%.3f prset=%d queue %s, Z/texture %s", sis_3d_xy_bias, sis_3d_uv_bias, prset,
           sis_tq_wanted ? "on" : "off", nohigh ? "low (1 MB, 2 MB)" : "high (5 MB, 6 MB)");
    if (nohigh)
        toff = 2 * MB;
    if (sisrun_open() < 0)
        return 1;
    if (sr_init(W, H) < 0 || sisrun_mode(W, H, 16, &m) < 0) {
        sisrun_close();
        return 1;
    }
    pitch = m.pitch_bytes;
    if (!nohigh) {
        sisrun_step("the 8 MB window (SR21 D7) checked: the CPU reaches the upper 4 MB");
        if (!sis_open_upper()) {
            hx_log("SISTRI0-UPPER the upper 4 MB isn't reachable: Z and the texture in the low 4 MB");
            nohigh = 1, toff = 2 * MB;
        }
    }
    sisrun_step("3D on: SR39 D2, the queue split for 3D (SR3C = 3)%s", prset ? ", TenPRSET" : "");
    if (sis_3d_begin() < 0) {
        hx_test("3d-on", 0, "sis_3d_begin failed (%s)", sis_dead ? sis_dead_why : "no mode");
        sisrun_close();
        return 1;
    }
    hx_test("3d-on", 1, "sr39=%02x sr3c=%02x sr27=%02x; TSTATUS %08lx (room %lu x 8 bytes, idle %lu)",
            sis_sr_read(SIS_SR_3D), sis_sr_read(SIS_SR_TQ_SPLIT), sis_sr_read(SIS_SR_ENGINE),
            (unsigned long)sis_3d_status(), (unsigned long)SIS_3D_STATUS_FREE(sis_3d_status()),
            (unsigned long)(sis_3d_status() & 3));
    if (prset)
        sis_3d_extra_enables(SIS_EN_PRSET);
    sis_3d_target(0, pitch, 16, W, H);
    sisrun_step("gouraud: the screen cleared by the 2D engine, one Gouraud triangle by the 3D engine");
    clear_screen();
    gouraud_case("gouraud", 0);
    if (!sis_dead)
        depth_case(zoff, "depth");
    if (!sis_dead && !nohigh)
        depth_case(zhigh, "z-wraps");
    if (!sis_dead)
        zrange_case();
    if (!sis_dead)
        texture_case();
    if (!sis_dead && !nohigh)
        dest_high_case();
    if (!sis_dead && !no15) {
        sisrun_step("gouraud-15: a 640x480x15 mode, the destination 555, the Gouraud triangle");
        if (sisrun_mode(W, H, 15, &m) == 0) {
            pitch = m.pitch_bytes;
            sr.bpp = 15;
            sis_3d_target(0, pitch, 15, W, H);
            clear_screen();
            gouraud_case("gouraud-15", 0);
            sr.bpp = 16;
        }
    }
    if (!sis_dead && !no8)
        dest8_case();
    hx_log("SISTRI0-COUNT %lu triangles, %lu queue waits", (unsigned long)sis_3d_triangles,
           (unsigned long)sis_3d_queue_waits);
    sisrun_close();
    return 0;
}
