/* sdepth.c - SDEPTH: the S3 Savage4's depth buffer, stencil, culling and edge rule (the Savage4 plan's S4-3,
 * docs/savage.md; DTRI32's twin). A tiled colour buffer and a tiled depth buffer (Z16 at 16 bits, Z24 with an 8-bit
 * stencil at 32), the depth buffer read raw by the CPU in the colour tiles' layout (STILE's), the colour through the
 * blit to the screen.
 *
 *   zvalues   quads at z = k/8 written with ALWAYS: the raw values against z (2^n - 1); again with 1/w = 1/4, and
 *             again with ZBufCtrl's wToZEn (bit 31, which Mesa always sets) off; and, wToZEn off, z 0.5 with 1/w from
 *             1 to 256 (a W buffer stores w)
 *   funcs     a strip at z 0.5, then quads at 0.25, 0.5 and 0.75 under each of the eight compare functions (Mesa's
 *             CF_ order), Z writes off: which pass
 *   floatz    floatZEn with Mesa's zExpOffset (16, or 32 for Z24): the raw values against Mesa's encoding
 *             (savagespan.h: savageEncodeFloat16/24)
 *   cull      cullMode 1, 2, 3 (Mesa's BCM_None, BCM_CW, BCM_CCW) on a triangle clockwise on the screen (y down)
 *             and one anticlockwise: which are drawn
 *   stencil   (32 bits) each of the eight ops (Mesa's STENCIL_ order) on stencil 0x30, 0xFF and 0x00; the eight
 *             compare functions with reference 0x20, 0x30, 0x40 against 0x30
 *   edges     (32 bits) a fan of 16 triangles and a grid of 32 with integer vertices (edges through pixel centres),
 *             stencil incremented by each triangle: no pixel twice, none missed inside, and the outline against the
 *             four tie rules (top-left is Direct3D's) with whole-pixel centres
 *
 *   SDEPTH [bpp=16|32]
 *
 * Lines: SDEPTH-Z, SDEPTH-FUNC, SDEPTH-FLOAT, SDEPTH-CULL, SDEPTH-STENCIL, SDEPTH-EDGE. */
#include "hx.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define BACK (4u << 20)
#define ZOFF (6u << 20)

static int bpp = 16, zbits = 16;
static savage_mode m;

static uint32_t zaddr(int x, int y)             /* (the tiled depth buffer: STILE's layout) */
{
    const int bpb = zbits == 16 ? 2 : 4, tw = zbits == 16 ? 64 : 32;
    const uint32_t t = (uint32_t)(y / 16) * (uint32_t)(W / tw) + (uint32_t)(x / tw);
    const uint32_t sub = (uint32_t)((y % 16) / 8) * (uint32_t)(tw / 4) + (uint32_t)((x % tw) / 4);
    return ZOFF + t * 2048u + sub * 32u * (uint32_t)bpb + (uint32_t)(y % 8) * 4u * (uint32_t)bpb +
           (uint32_t)(x % 4) * (uint32_t)bpb;
}

static uint32_t zread(int x, int y)
{
    return zbits == 16 ? *(volatile uint16_t *)(savage.fb + zaddr(x, y)) : *(volatile uint32_t *)(savage.fb + zaddr(x, y));
}

static void zwrite(int x, int y, uint32_t v)
{
    if (zbits == 16)
        *(volatile uint16_t *)(savage.fb + zaddr(x, y)) = (uint16_t)v;
    else
        *(volatile uint32_t *)(savage.fb + zaddr(x, y)) = v;
}

static void zfill(uint32_t v)                   /* (every word of the depth buffer: 30 rows of tiles) */
{
    const uint32_t n = (zbits == 16 ? 10u : 20u) * 30u * 2048u;
    uint32_t i;
    savage_bci_idle_wait(500000u);
    for (i = 0; i < n; i += 4)
        *(volatile uint32_t *)(savage.fb + ZOFF + i) = zbits == 16 ? (v & 0xFFFFu) * 0x10001u : v;
}

static void clear_back(void)
{
    savage_bci_idle_wait(500000u);
    memset((void *)(savage.fb + BACK), 0, 1300u * 1024u);
}

static void tri(float x0, float y0, float x1, float y1, float x2, float y2, float z, float rhw, uint32_t argb)
{
    savage_vertex v[3];
    memset(v, 0, sizeof v);
    v[0].x = x0, v[0].y = y0, v[1].x = x1, v[1].y = y1, v[2].x = x2, v[2].y = y2;
    v[0].z = v[1].z = v[2].z = z, v[0].rhw = v[1].rhw = v[2].rhw = rhw;
    v[0].argb = v[1].argb = v[2].argb = argb;
    savage_prim(SAVAGE_PRIM_LIST, v, 3);
}

static void quad(int x, int y, int w, int h, float z, float rhw, uint32_t argb)
{
    tri((float)x, (float)y, (float)(x + w), (float)y, (float)(x + w), (float)(y + h), z, rhw, argb);
    tri((float)x, (float)y, (float)(x + w), (float)(y + h), (float)x, (float)(y + h), z, rhw, argb);
}

static void present(void)                       /* (the tiled back to the linear screen, then idle) */
{
    uint32_t b[10];
    const uint32_t bd = SAVAGE_BD_BPP(bpp) | SAVAGE_BD_BW_DISABLE;
    savage_bci_idle_wait(2000000u);
    b[0] = SAVAGE_BCI_SET_REG(0xE4, 2), b[1] = BACK;
    b[2] = bd | (bpp == 16 ? SAVAGE_BD_TILE_16 : SAVAGE_BD_TILE_32) | SAVAGE_BD_STRIDE(W);
    b[3] = SAVAGE_BCI_SET_REG(0xE2, 2), b[4] = 0, b[5] = bd | SAVAGE_BD_STRIDE(m.pitch_bytes / (bpp / 8));
    b[6] = SAVAGE_BCI_RECT | 0x01000000u | 0x02000000u | 0x00000800u | 0x00000100u | (0xCCu << 16);
    b[7] = 0, b[8] = 0, b[9] = (uint32_t)H << 16 | (uint32_t)W;
    (void)savage_bci_out(b, 10);
    (void)savage_bci_idle_wait(500000u);
}

static int drawn(int x, int y)                  /* (a pixel of the screen not black) */
{
    const volatile uint8_t *q = savage.fb + (uint32_t)y * m.pitch_bytes + (uint32_t)x * (uint32_t)(bpp / 8);
    return bpp == 16 ? *(const volatile uint16_t *)q != 0 : (*(const volatile uint32_t *)q & 0xFFFFFFu) != 0;
}

static uint32_t enc_float(double x)             /* (Mesa's savageEncodeFloat16 / 24) */
{
    if (zbits == 16) {
        long r = (long)(x * 0x10000000);
        int e = 0;
        if (r < 0x1000)
            return 0;
        while (r - 0x1000 > 0x0FFF)
            r >>= 1, e++;
        return e > 15 ? 0xFFFFu : (uint32_t)(r - 0x1000) | (uint32_t)e << 12;
    } else {
        long long r = (long long)(x * (double)(1LL << 51));
        int e = 0;
        if (r < 0x80000)
            return 0;
        while (r - 0x80000 > 0x7FFFF)
            r >>= 1, e++;
        return e > 31 ? 0xFFFFFFu : (uint32_t)(r - 0x80000) | (uint32_t)e << 19;
    }
}

/* The edge model: is pixel centre (px, py) covered by the triangle under tie rule r (0 top-left, 1 top-right,
 * 2 bottom-left, 3 bottom-right)? Integer vertices, y down. */
static int covers(const int *t, int px, int py, int r)
{
    int ax = t[0], ay = t[1], bx = t[2], by = t[3], cx = t[4], cy = t[5], i;
    long area = (long)(bx - ax) * (cy - ay) - (long)(by - ay) * (cx - ax);
    if (area == 0)
        return 0;
    if (area < 0) {                             /* (made clockwise on the screen: area > 0 with y down) */
        int tx = bx, ty = by;
        bx = cx, by = cy, cx = tx, cy = ty;
    }
    for (i = 0; i < 3; i++) {
        const int x0 = i == 0 ? ax : i == 1 ? bx : cx, y0 = i == 0 ? ay : i == 1 ? by : cy;
        const int x1 = i == 0 ? bx : i == 1 ? cx : ax, y1 = i == 0 ? by : i == 1 ? cy : ay;
        const long e = (long)(x1 - x0) * (py - y0) - (long)(y1 - y0) * (px - x0);
        if (e < 0)
            return 0;
        if (e == 0) {
            const int dx = x1 - x0, dy = y1 - y0;
            const int top = dy == 0 && dx > 0, bottom = dy == 0 && dx < 0, left = dy < 0, right = dy > 0;
            const int ok = r == 0 ? top || left : r == 1 ? top || right : r == 2 ? bottom || left : bottom || right;
            if (!ok)
                return 0;
        }
    }
    return 1;
}

/* Coverage of pixel centre (px, py) by a triangle with vertices in sixteenths (v16), the vertices first snapped to
 * 1/q of a pixel (q 16: as given; 4, 8: rounded to nearest), the top-left rule */
static int covers_q(const int *v16, int px, int py, int q)
{
    long ax, ay, bx, by, cx, cy, area;
    int i, k = 16 / q;
    long v[6];
    for (i = 0; i < 6; i++)
        v[i] = ((long)v16[i] + (v16[i] >= 0 ? k / 2 : -(k / 2))) / k * k;   /* (sixteenths, snapped) */
    ax = v[0], ay = v[1], bx = v[2], by = v[3], cx = v[4], cy = v[5];
    area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    if (area == 0)
        return 0;
    if (area < 0) {
        long tx = bx, ty = by;
        bx = cx, by = cy, cx = tx, cy = ty;
    }
    for (i = 0; i < 3; i++) {
        const long x0 = i == 0 ? ax : i == 1 ? bx : cx, y0 = i == 0 ? ay : i == 1 ? by : cy;
        const long x1 = i == 0 ? bx : i == 1 ? cx : ax, y1 = i == 0 ? by : i == 1 ? cy : ay;
        const long e = (x1 - x0) * ((long)py * 16 - y0) - (y1 - y0) * ((long)px * 16 - x0);
        if (e < 0)
            return 0;
        if (e == 0) {
            const long dx = x1 - x0, dy = y1 - y0;
            if (!((dy == 0 && dx > 0) || dy < 0))
                return 0;
        }
    }
    return 1;
}

int main(int argc, char **argv)
{
    static const char *cf[8] = { "never", "less", "equal", "lequal", "greater", "notequal", "gequal", "always" };
    static const char *sop[8] = { "keep", "zero", "replace", "incclamp", "decclamp", "invert", "inc", "dec" };
    const uint32_t dlc0 = SAVAGE_DLC_SRC_ONE | SAVAGE_DLC_DRAW_UPDATE | SAVAGE_DLC_Z_UPDATE | SAVAGE_DLC_FLUSH_DEST |
                          SAVAGE_DLC_FLUSH_Z;
    uint32_t zb0, zmax;
    int i, k, ok, zok = 1, fok = 1, sok = 1;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "bpp=", 4)) bpp = atoi(argv[i] + 4);
    zbits = bpp == 16 ? 16 : 24;
    zmax = zbits == 16 ? 0xFFFFu : 0xFFFFFFu;
    hx_init(1, argv, "sdepth");
    if (savage_find() != 0 || savage_map() != 0 || savage_find_mode(W, H, bpp, &m) != 0 || savage_set_mode(&m) != 0 ||
        savage_bci_init(1) != 0) {
        hx_test("find", 0, "no Savage4, no 640x480x%d mode, or no BCI", bpp);
        hx_done(1);
    }
    hx_test("find", 1, "Savage4 rev %02x, mode %03x, Z%d", savage.revision, m.mode, zbits);
    savage_bci_gbd(0, m.pitch_bytes / (bpp / 8), bpp, SAVAGE_BD_TILE_NONE);
    savage_3d_init(BACK, W, H, bpp, ZOFF, zbits);
    savage_3d_skip(SAVAGE_SKIP_C1 | SAVAGE_SKIP_ST0 | SAVAGE_SKIP_ST1);
    zb0 = SAVAGE_3D(SAVAGE_R_ZBUFCTRL) & ~7u;

    /* zvalues */
    clear_back();
    zfill(zmax);
    SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = zb0 | SAVAGE_CF_ALWAYS;
    for (k = 0; k <= 8; k++) {
        quad(8 + k * 24, 8, 16, 16, (float)k / 8, 1.0f, 0xFFFFFFFFu);
        quad(8 + k * 24, 32, 16, 16, (float)k / 8, 0.25f, 0xFFFFFFFFu);
    }
    savage_3d_emit();
    savage_bci_idle_wait(2000000u);
    SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = (zb0 & ~SAVAGE_ZB_W_TO_Z) | SAVAGE_CF_ALWAYS;
    for (k = 0; k <= 8; k++) {
        quad(8 + k * 24, 56, 16, 16, (float)k / 8, 0.25f, 0xFFFFFFFFu);
        quad(8 + k * 24, 80, 16, 16, 0.5f, (float)(1 << k), 0xFFFFFFFFu);     /* (1/w 1 to 256, z 0.5) */
    }
    ok = savage_bci_idle_wait(2000000u) == 0;
    hx_test("drawn", ok, ok ? "the engine went idle" : "the engine never went idle");
    for (i = 0; i < 4; i++) {
        char line[200];
        int len = sprintf(line, "SDEPTH-Z %-21s:", i == 0 ? "1/w 1, wToZEn" : i == 1 ? "1/w 1/4, wToZEn" :
                          i == 2 ? "1/w 1/4, wToZEn off" : "1/w 2^k, z .5, off");
        for (k = 0; k <= 8; k++) {
            const uint32_t raw = zread(16 + k * 24, 16 + i * 24) & zmax;
            const double want = (double)k / 8 * zmax;
            len += sprintf(line + len, zbits == 16 ? " %04lx" : " %06lx", (unsigned long)raw);
            if (i == 0 && fabs((double)raw - want) > 1.0)
                zok = 0;
        }
        hx_log("%s", line);
    }
    hx_test("zvalues", zok, zok ? "z written as z (2^%d - 1) within 1, read in the colour tiles' layout" :
            "z not written as z (2^%d - 1) (SDEPTH-Z lines)", zbits);

    /* funcs: rows of a strip at 0.5 (ALWAYS, written), then three quads at 0.25, 0.5, 0.75 under the function */
    clear_back();
    zfill(zmax);
    for (k = 0; k < 8; k++) {
        SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0;
        SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = zb0 | SAVAGE_CF_ALWAYS;
        quad(8, 8 + k * 24, 72, 16, 0.5f, 1.0f, 0xFF404040u);
        SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0 & ~SAVAGE_DLC_Z_UPDATE;
        SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = zb0 | (uint32_t)k;
        quad(8, 8 + k * 24, 16, 16, 0.25f, 1.0f, 0xFFFF0000u);
        quad(32, 8 + k * 24, 16, 16, 0.5f, 1.0f, 0xFFFF0000u);
        quad(56, 8 + k * 24, 16, 16, 0.75f, 1.0f, 0xFFFF0000u);
    }
    SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0;
    present();
    for (k = 0; k < 8; k++) {
        /* (bit 0: the quad at 0.25 drawn, 1: 0.5, 2: 0.75; GL's meaning of CF_ order k, incoming against the stored
         * 0.5, happens to be k itself: never 0, less 1, equal 2, lequal 3, greater 4, notequal 5, gequal 6, always 7) */
        int got = 0, j;
        for (j = 0; j < 3; j++) {
            const volatile uint8_t *q = savage.fb + (uint32_t)(16 + k * 24) * m.pitch_bytes +
                                        (uint32_t)(16 + j * 24) * (uint32_t)(bpp / 8);
            const uint32_t p = bpp == 16 ? *(const volatile uint16_t *)q : *(const volatile uint32_t *)q & 0xFFFFFFu;
            if (p == (bpp == 16 ? 0xF800u : 0xFF0000u))
                got |= 1 << j;
        }
        hx_log("SDEPTH-FUNC %-8s: 0.25 %s, 0.5 %s, 0.75 %s%s", cf[k], got & 1 ? "drawn" : "-", got & 2 ? "drawn" : "-",
               got & 4 ? "drawn" : "-", got == k ? "" : "  (GL's would differ)");
        if (got != k)
            fok = 0;
    }
    hx_test("funcs", fok, fok ? "the eight compare functions as GL's (incoming against stored)" :
            "a compare function differs (SDEPTH-FUNC lines)");

    /* floatz */
    clear_back();
    zfill(zmax);
    SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = zb0 | SAVAGE_CF_ALWAYS | 1u << 30 | (zbits == 16 ? 16u : 32u) << 7;
    {
        static const float zs[10] = { 0.0f, 0.001f, 0.01f, 0.125f, 0.25f, 0.5f, 0.75f, 0.9f, 0.999f, 1.0f };
        char line[260];
        int len = sprintf(line, "SDEPTH-FLOAT raw/Mesa's:");
        int fz = 1;
        for (k = 0; k < 10; k++)
            quad(8 + k * 24, 8, 16, 16, zs[k], 1.0f, 0xFFFFFFFFu);
        savage_bci_idle_wait(2000000u);
        for (k = 0; k < 10; k++) {
            const uint32_t raw = zread(16 + k * 24, 16) & zmax, want = enc_float(zs[k]);
            const long d = (long)raw - (long)want;
            len += sprintf(line + len, " %lx/%lx", (unsigned long)raw, (unsigned long)want);
            if (d > 8 || d < -8)                /* (Z24: the chip leaves the mantissa's low 3 bits 0) */
                fz = 0;
        }
        hx_log("%s", line);
        hx_log("SDEPTH-FLOAT %s", fz ? "as Mesa's encoding (within 8)" : "not Mesa's encoding");
    }
    SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = zb0 | SAVAGE_CF_LESS;

    /* cull */
    clear_back();
    zfill(zmax);
    SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = zb0 | SAVAGE_CF_ALWAYS;
    for (k = 1; k <= 3; k++) {
        const uint32_t d1 = SAVAGE_3D(SAVAGE_R_DRAWCTRL1) & ~(3u << 26);
        SAVAGE_3D(SAVAGE_R_DRAWCTRL1) = d1 | (uint32_t)k << 26;
        /* clockwise on the screen (y down): (x, y), (x + 20, y), (x, y + 20) runs right then down-left */
        tri((float)(8 + k * 60), 8.0f, (float)(28 + k * 60), 8.0f, (float)(8 + k * 60), 28.0f, 0.5f, 1.0f, 0xFFFFFFFFu);
        tri((float)(8 + k * 60), 40.0f, (float)(8 + k * 60), 60.0f, (float)(28 + k * 60), 40.0f, 0.5f, 1.0f, 0xFFFFFFFFu);
    }
    SAVAGE_3D(SAVAGE_R_DRAWCTRL1) = (SAVAGE_3D(SAVAGE_R_DRAWCTRL1) & ~(3u << 26)) | SAVAGE_CULL_NONE;
    present();
    for (k = 1; k <= 3; k++)
        hx_log("SDEPTH-CULL mode %d: clockwise %s, anticlockwise %s", k, drawn(12 + k * 60, 12) ? "drawn" : "culled",
               drawn(12 + k * 60, 44) ? "drawn" : "culled");

    if (zbits == 24) {
        /* stencil ops: 8 quads in each of three rows (stencil 0x30, 0xFF, 0x00 set by the CPU), ref 0x5A, ALWAYS */
        static const uint32_t start[3] = { 0x30, 0xFF, 0x00 };
        clear_back();
        zfill(zmax);
        for (i = 0; i < 3; i++)
            for (k = 0; k < 8; k++) {
                int x, y;
                for (y = 0; y < 16; y++)
                    for (x = 0; x < 16; x++)
                        zwrite(8 + k * 24 + x, 8 + i * 24 + y, start[i] << 24 | 0xFFFFFFu);
            }
        SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = (zb0 & ~(0xFFu << 16)) | SAVAGE_CF_ALWAYS | 0x5Au << 16;
        for (k = 0; k < 8; k++) {
            SAVAGE_3D(SAVAGE_R_STENCILCTRL) = SAVAGE_CF_ALWAYS | 1u << 3 | 0xFFu << 4 | 0xFFu << 12 | (uint32_t)k << 26;
            for (i = 0; i < 3; i++)
                quad(8 + k * 24, 8 + i * 24, 16, 16, 0.5f, 1.0f, 0xFFFFFFFFu);
        }
        savage_bci_idle_wait(2000000u);
        for (k = 0; k < 8; k++) {
            uint32_t got[3], want[3];
            for (i = 0; i < 3; i++) {
                const uint32_t s0 = start[i];
                got[i] = zread(16 + k * 24, 16 + i * 24) >> 24;
                want[i] = k == 0 ? s0 : k == 1 ? 0 : k == 2 ? 0x5A : k == 3 ? (s0 == 0xFF ? 0xFF : s0 + 1) :
                          k == 4 ? (s0 == 0 ? 0 : s0 - 1) : k == 5 ? (~s0 & 0xFFu) : k == 6 ? ((s0 + 1) & 0xFFu) :
                          ((s0 - 1) & 0xFFu);
                if (got[i] != want[i])
                    sok = 0;
            }
            hx_log("SDEPTH-STENCIL op %-8s: 30->%02lx ff->%02lx 00->%02lx%s", sop[k], (unsigned long)got[0],
                   (unsigned long)got[1], (unsigned long)got[2],
                   got[0] == want[0] && got[1] == want[1] && got[2] == want[2] ? "" : "  (GL's would differ)");
        }
        /* stencil functions: stored 0x30, references 0x20, 0x30, 0x40; the colour says which pass */
        clear_back();
        zfill(0x30u << 24 | 0xFFFFFFu);
        for (k = 0; k < 8; k++)
            for (i = 0; i < 3; i++) {
                SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = (zb0 & ~(0xFFu << 16)) | SAVAGE_CF_ALWAYS | (0x20u + 0x10u * (uint32_t)i) << 16;
                SAVAGE_3D(SAVAGE_R_STENCILCTRL) = (uint32_t)k | 1u << 3 | 0xFFu << 4 | 0xFFu << 12;
                quad(8 + i * 24, 8 + k * 24, 16, 16, 0.5f, 1.0f, 0xFFFFFFFFu);
            }
        SAVAGE_3D(SAVAGE_R_STENCILCTRL) = 7u | 0xFFu << 4 | 0xFFu << 12;
        present();
        for (k = 0; k < 8; k++) {
            int got = 0, e = 0;
            for (i = 0; i < 3; i++) {
                const int ref = 0x20 + 0x10 * i, st = 0x30;
                const int pass = k == 0 ? 0 : k == 1 ? ref < st : k == 2 ? ref == st : k == 3 ? ref <= st :
                                 k == 4 ? ref > st : k == 5 ? ref != st : k == 6 ? ref >= st : 1;
                if (drawn(16 + i * 24, 16 + k * 24))
                    got |= 1 << i;
                if (pass)
                    e |= 1 << i;
            }
            hx_log("SDEPTH-STENCIL func %-8s: ref 20 %s, 30 %s, 40 %s%s", cf[k], got & 1 ? "pass" : "-",
                   got & 2 ? "pass" : "-", got & 4 ? "pass" : "-", got == e ? "" : "  (GL's would differ)");
            if (got != e)
                sok = 0;
        }
        hx_test("stencil", sok, sok ? "the eight ops and eight functions as GL's (Mesa's encodings)" :
                "a stencil op or function differs (SDEPTH-STENCIL lines)");

        {   /* sfail: what runs the stencil's fail and depth-fail operations (t45_1's case): stencil 0 and depth far
             * (or near, 0, for the depth-fail cases), a 16-pixel quad at z 0.5, alpha FF (00 in the four "rejected"
             * ones, which the alpha test rejects), each case alone */
            static const struct { const char *what; int never, zfail, draw, atest, wrz; } cs[] = {
                { "never/fail-op, drawing", 1, 0, 1, 0, 0 }, { "never/fail-op, no drawing", 1, 0, 0, 0, 0 },
                { "never/fail-op, atest, wrZ", 1, 0, 0, 1, 1 }, { "never/fail-op, atest", 1, 0, 0, 1, 0 },
                { "never/fail-op, drawing, atest", 1, 0, 1, 1, 0 },
                { "zfail-op, drawing", 0, 1, 1, 0, 0 }, { "zfail-op, no drawing", 0, 1, 0, 0, 0 },
                { "zfail-op, atest, wrZ", 0, 1, 0, 1, 1 }, { "zfail-op, atest", 0, 1, 0, 1, 0 },
                { "z written, no drawing", 0, 0, 0, 0, 0 },
                /* (alpha 0, the alpha test rejecting: GL changes neither stencil nor depth) */
                { "rejected: zpass-op, z write", 0, 0, 1, 1, 0 }, { "rejected: zpass-op, z write, wrZ", 0, 0, 1, 1, 1 },
                { "rejected: never/fail-op", 1, 0, 1, 1, 0 }, { "rejected: zfail-op", 0, 1, 1, 1, 0 },
                { "passing: zpass-op, z write, wrZ", 0, 0, 1, 1, 1 },
            };
            const int n = (int)(sizeof cs / sizeof cs[0]);
            clear_back();
            zfill(0x00FFFFFFu);
            for (k = 0; k < n; k++) {
                int x, y;
                if (cs[k].zfail)
                    for (y = 0; y < 16; y++)
                        for (x = 0; x < 16; x++)
                            zwrite(8 + k * 24 + x, 300 + y, 0u);        /* (depth 0 there: z 0.5 fails LESS) */
            }
            for (k = 0; k < n; k++) {
                uint32_t dlc = dlc0 & ~(SAVAGE_DLC_DRAW_UPDATE | SAVAGE_DLC_Z_UPDATE | 1u << 25);
                if (cs[k].draw) dlc |= SAVAGE_DLC_DRAW_UPDATE;
                if (cs[k].wrz) dlc |= 1u << 25;
                if (k == 9 || (k >= 10 && !cs[k].never && !cs[k].zfail)) dlc |= SAVAGE_DLC_Z_UPDATE;
                SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc;
                SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = (zb0 & ~(0xFFu << 16)) | (cs[k].zfail || k >= 9 ? SAVAGE_CF_LESS :
                                               SAVAGE_CF_ALWAYS) | (3u + (uint32_t)cs[k].zfail) << 16;
                SAVAGE_3D(SAVAGE_R_STENCILCTRL) = (cs[k].never ? SAVAGE_CF_NEVER : SAVAGE_CF_ALWAYS) | 1u << 3 |
                                                  0xFFu << 4 | 0xFFu << 12 | (cs[k].never ? 2u << 20 : 0u) |
                                                  (cs[k].zfail ? 2u << 23 : 0u) |
                                                  (k >= 10 && !cs[k].never && !cs[k].zfail ? 2u << 26 : 0u);
                SAVAGE_3D(SAVAGE_R_DRAWCTRL1) = (SAVAGE_3D(SAVAGE_R_DRAWCTRL1) & 0x0FFFFFFFu) |
                                                (cs[k].atest ? 1u << 31 | (uint32_t)SAVAGE_CF_GREATER << 28 : 0u);
                SAVAGE_3D(SAVAGE_R_DRAWCTRL0) = (SAVAGE_3D(SAVAGE_R_DRAWCTRL0) & 0x00FFFFFFu) | 0x80u << 24;
                quad(8 + k * 24, 300, 16, 16, 0.5f, 1.0f, k >= 10 && k < 14 ? 0x00FFFFFFu : 0xFFFFFFFFu);
            }
            SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0;
            SAVAGE_3D(SAVAGE_R_DRAWCTRL1) &= 0x0FFFFFFFu;
            SAVAGE_3D(SAVAGE_R_STENCILCTRL) = 7u | 0xFFu << 4 | 0xFFu << 12;
            savage_bci_idle_wait(2000000u);
            for (k = 0; k < n; k++) {
                const uint32_t w = zread(16 + k * 24, 308);
                hx_log("SDEPTH-SFAIL %-30s: stencil %02lx depth %06lx", cs[k].what, (unsigned long)(w >> 24),
                       (unsigned long)(w & 0xFFFFFFu));
            }
        }
        {   /* subpix: 40 triangles, vertices at random sixteenths in (100..300, 220..420), each counted by the stencil
             * (increment), against the top-left rule with the vertices as given and snapped to 1/8 and 1/4 */
            static int tv[40][6];
            uint32_t r = 12345u;
            int nt = 40, x, y, q, wrong[3] = { 0, 0, 0 }, twice = 0;
            for (k = 0; k < nt; k++)
                for (i = 0; i < 6; i++) {
                    r = r * 1664525u + 1013904223u;
                    tv[k][i] = (int)((i & 1 ? 220u : 100u) * 16u + (r >> 8) % (200u * 16u));
                }
            clear_back();
            zfill(0x00FFFFFFu);
            SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = zb0 | SAVAGE_CF_ALWAYS;
            SAVAGE_3D(SAVAGE_R_STENCILCTRL) = SAVAGE_CF_ALWAYS | 1u << 3 | 0xFFu << 4 | 0xFFu << 12 | 3u << 26;
            for (k = 0; k < nt; k++)
                tri(tv[k][0] / 16.0f, tv[k][1] / 16.0f, tv[k][2] / 16.0f, tv[k][3] / 16.0f, tv[k][4] / 16.0f,
                    tv[k][5] / 16.0f, 0.5f, 1.0f, 0xFFFFFFFFu);
            SAVAGE_3D(SAVAGE_R_STENCILCTRL) = 7u | 0xFFu << 4 | 0xFFu << 12;
            savage_bci_idle_wait(2000000u);
            for (y = 215; y < 425; y++)
                for (x = 95; x < 305; x++) {
                    const int sv = (int)(zread(x, y) >> 24);
                    static const int qs[3] = { 16, 8, 4 };
                    for (q = 0; q < 3; q++) {
                        int cnt = 0;
                        for (k = 0; k < nt; k++)
                            cnt += covers_q(tv[k], x, y, qs[q]);
                        if (cnt != sv)
                            wrong[q]++;
                    }
                    (void)twice;
                }
            hx_log("SDEPTH-SUBPIX pixels differing from the top-left rule with vertices in 1/16: %d, snapped to 1/8: %d, "
                   "to 1/4: %d", wrong[0], wrong[1], wrong[2]);
        }
        {   /* edges: a fan of 16 around (200, 300) and a grid of 32 at (360, 220), integer vertices */
            static int tris[48][6];
            int nt = 0, x, y, r, twice = 0, missed = 0, wrong[4] = { 0, 0, 0, 0 };
            for (k = 0; k < 16; k++) {
                const double a0 = k * 6.2831853 / 16, a1 = (k + 1) * 6.2831853 / 16;
                tris[nt][0] = 200, tris[nt][1] = 300;
                tris[nt][2] = 200 + (int)floor(90 * cos(a0) + 0.5), tris[nt][3] = 300 + (int)floor(90 * sin(a0) + 0.5);
                tris[nt][4] = 200 + (int)floor(90 * cos(a1) + 0.5), tris[nt][5] = 300 + (int)floor(90 * sin(a1) + 0.5);
                nt++;
            }
            for (k = 0; k < 16; k++) {
                const int gx = 360 + (k % 4) * 37, gy = 220 + (k / 4) * 29;
                tris[nt][0] = gx, tris[nt][1] = gy, tris[nt][2] = gx + 37, tris[nt][3] = gy, tris[nt][4] = gx + 37,
                tris[nt][5] = gy + 29;
                nt++;
                tris[nt][0] = gx, tris[nt][1] = gy, tris[nt][2] = gx + 37, tris[nt][3] = gy + 29, tris[nt][4] = gx,
                tris[nt][5] = gy + 29;
                nt++;
            }
            clear_back();
            zfill(0xFFFFFFu);
            SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = zb0 | SAVAGE_CF_ALWAYS;
            SAVAGE_3D(SAVAGE_R_STENCILCTRL) = SAVAGE_CF_ALWAYS | 1u << 3 | 0xFFu << 4 | 0xFFu << 12 | 3u << 26;
            for (k = 0; k < nt; k++)
                tri((float)tris[k][0], (float)tris[k][1], (float)tris[k][2], (float)tris[k][3], (float)tris[k][4],
                    (float)tris[k][5], 0.5f, 1.0f, 0xFFFFFFFFu);
            SAVAGE_3D(SAVAGE_R_STENCILCTRL) = 7u | 0xFFu << 4 | 0xFFu << 12;
            savage_bci_idle_wait(2000000u);
            for (y = 200; y < 400; y++)
                for (x = 100; x < 520; x++) {
                    const int s = (int)(zread(x, y) >> 24);
                    if (s > 1)
                        twice++;
                    for (r = 0; r < 4; r++) {
                        int c = 0;
                        for (k = 0; k < nt; k++)
                            c += covers(tris[k], x, y, r);
                        if (c != s)
                            wrong[r]++;
                        if (r == 0 && c == 1 && s == 0)
                            missed++;
                    }
                }
            hx_log("SDEPTH-EDGE pixels drawn twice %d; pixels the top-left rule covers that were missed %d", twice,
                   missed);
            hx_log("SDEPTH-EDGE pixels differing from each tie rule: top-left %d, top-right %d, bottom-left %d, "
                   "bottom-right %d", wrong[0], wrong[1], wrong[2], wrong[3]);
            hx_test("edges", twice == 0 && wrong[0] == 0, "no pixel twice (%d), top-left rule exact (%d differ)", twice,
                    wrong[0]);
        }
    }
    savage_text_mode();
    savage_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
