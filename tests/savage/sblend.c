/* sblend.c - SBLEND: the S3 Savage4's per-pixel stages after the combiner (the Savage4 plan's S4-4, docs/savage.md),
 * each against GL's arithmetic: frame-buffer blending, the alpha test, the specular add, fog and the texture colour
 * key. 32 bits (the colour buffer keeps alpha), a tiled back buffer filled first with the destination colour Cd.
 *
 *   blend     every source factor x every destination factor (DrawLocalCtrl's srcAlphaMode 6:4, dstAlphaMode 2:0,
 *             Mesa's SAM_/DAM_ orders), the source colour Cs from the vertices; then dstMinusSrc (bit 3); then the
 *             modes 8-15 the two high bits give (9: source, 8: destination), each against the other's Zero
 *   atest     the vertex alpha 7F, 80, 81 against reference 80 under the eight functions (DrawCtrl1 31: on, 30:28:
 *             the function; DrawCtrl0 31:24 the reference)
 *   spec      DrawLocalCtrl's specShadeEn (bit 29): the specular's colour added
 *   fog       FogCtrl fogEn (28) with fogMode 1 (29, Mesa's "cheap fog": the specular's top byte f per vertex):
 *             f = 00, 40, 80, C0, FF; then fogMode 0 (the table at 0x28-0x2F, a ramp) at z = 0 .. 1
 *   key       an RGB565 texture whose odd texels are the key colour, texXprEn on: what a keyed texel draws (with
 *             blending by source alpha off and on, and with the alpha test)
 *
 *   SBLEND
 *
 * Lines: SBLEND-BLEND, SBLEND-ATEST, SBLEND-SPEC, SBLEND-FOG, SBLEND-KEY. */
#include "hx.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480
#define BACK (4u << 20)
#define TEX (8u << 20)

#define CS 0x60C85030u
#define CD 0xA03090E0u
#define SPEC 0x00102030u
#define FOGC 0x00F08010u

static savage_mode m;
static uint32_t dlc0;

static void quad(int x, int y, int w, int h, uint32_t argb, uint32_t spec, float z)
{
    static const int corner[6] = { 0, 1, 2, 0, 2, 3 };
    savage_vertex v[6];
    int i;
    memset(v, 0, sizeof v);
    for (i = 0; i < 6; i++) {
        const int c = corner[i], right = c == 1 || c == 2, bottom = c >= 2;
        v[i].x = (float)(x + (right ? w : 0)), v[i].y = (float)(y + (bottom ? h : 0)), v[i].z = z, v[i].rhw = 1.0f;
        v[i].argb = argb, v[i].spec = spec;
        v[i].u0 = right ? 1.0f : 0.0f, v[i].v0 = bottom ? 1.0f : 0.0f;
    }
    savage_prim(SAVAGE_PRIM_LIST, v, 6);
}

static void present(void)
{
    uint32_t b[10];
    const uint32_t bd = SAVAGE_BD_BPP(32) | SAVAGE_BD_BW_DISABLE;
    savage_bci_idle_wait(2000000u);
    b[0] = SAVAGE_BCI_SET_REG(0xE4, 2), b[1] = BACK;
    b[2] = bd | SAVAGE_BD_TILE_32 | SAVAGE_BD_STRIDE(W);
    b[3] = SAVAGE_BCI_SET_REG(0xE2, 2), b[4] = 0, b[5] = bd | SAVAGE_BD_STRIDE(m.pitch_bytes / 4);
    b[6] = SAVAGE_BCI_RECT | 0x01000000u | 0x02000000u | 0x00000800u | 0x00000100u | (0xCCu << 16);
    b[7] = 0, b[8] = 0, b[9] = (uint32_t)H << 16 | (uint32_t)W;
    (void)savage_bci_out(b, 10);
    (void)savage_bci_idle_wait(500000u);
}

static uint32_t px(int x, int y) { return *(volatile uint32_t *)(savage.fb + (uint32_t)y * m.pitch_bytes + (uint32_t)x * 4u); }

static unsigned ch(uint32_t c, int i) { return (c >> (8 * i)) & 0xFFu; }

/* GL's factor (0..255 per channel i: 0 B, 1 G, 2 R, 3 A) for Mesa's source mode s / destination mode d */
static unsigned sfac(int s, int i)
{
    switch (s) {
    case 0: return 0;
    case 1: return 255;
    case 2: return ch(CD, i);
    case 3: return 255 - ch(CD, i);
    case 4: return ch(CS, 3);
    case 5: return 255 - ch(CS, 3);
    case 6: return ch(CD, 3);
    default: return 255 - ch(CD, 3);
    }
}

static unsigned dfac(int d, int i)
{
    switch (d) {
    case 0: return 0;
    case 1: return 255;
    case 2: return ch(CS, i);
    case 3: return 255 - ch(CS, i);
    case 4: return ch(CS, 3);
    case 5: return 255 - ch(CS, 3);
    case 6: return ch(CD, 3);
    default: return 255 - ch(CD, 3);
    }
}

static int err(uint32_t a, uint32_t b, int with_alpha)
{
    int i, e = 0;
    for (i = 0; i < (with_alpha ? 4 : 3); i++) {
        int d = (int)ch(a, i) - (int)ch(b, i);
        if (d < 0) d = -d;
        if (d > e) e = d;
    }
    return e;
}

int main(int argc, char **argv)
{
    static const char *cf[8] = { "never", "less", "equal", "lequal", "greater", "notequal", "gequal", "always" };
    int i, s, d, worst = 0, bad = 0, n = 0, ok;
    (void)argc;
    hx_init(1, argv, "sblend");
    if (savage_find() != 0 || savage_map() != 0 || savage_find_mode(W, H, 32, &m) != 0 || savage_set_mode(&m) != 0 ||
        savage_bci_init(1) != 0) {
        hx_test("find", 0, "no Savage4, no 640x480x32 mode, or no BCI");
        hx_done(1);
    }
    hx_test("find", 1, "Savage4 rev %02x, mode %03x", savage.revision, m.mode);
    savage_bci_gbd(0, m.pitch_bytes / 4, 32, SAVAGE_BD_TILE_NONE);
    memset((void *)(savage.fb + BACK), 0, 1300u * 1024u);
    savage_3d_init(BACK, W, H, 32, 0, 0);
    savage_3d_skip(SAVAGE_SKIP_ST0 | SAVAGE_SKIP_ST1);          /* (x, y, z, w, colour, specular) */
    dlc0 = SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) & ~0x3FFu;         /* (blend fields clear: source Zero, destination Zero) */
    /* the destination: Cd everywhere, unblended */
    SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0 | 1u << 4;
    quad(0, 0, W, 200, CD, 0, 0.5f);
    /* blend: 8 x 8 at (4 + 12 s, 4 + 12 d), then dstMinusSrc, then the high modes */
    for (s = 0; s < 8; s++)
        for (d = 0; d < 8; d++) {
            SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0 | (uint32_t)s << 4 | (uint32_t)d;
            quad(4 + 12 * s, 4 + 12 * d, 8, 8, CS, 0, 0.5f);
        }
    for (s = 0; s < 8; s++) {                   /* (dstMinusSrc: Cs One, Cd One / Cs SrcAlpha, Cd 1-SrcAlpha ...) */
        static const int ps[4][2] = { { 1, 1 }, { 4, 5 }, { 1, 4 }, { 4, 1 } };
        if (s >= 4) break;
        SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0 | (uint32_t)ps[s][0] << 4 | (uint32_t)ps[s][1] | 1u << 3;
        quad(112 + 12 * s, 4, 8, 8, CS, 0, 0.5f);
    }
    for (s = 0; s < 8; s++) {                   /* (the high modes: source 8-15 with destination Zero, and the reverse) */
        SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0 | (uint32_t)s << 4 | 1u << 9;
        quad(112 + 12 * s, 16, 8, 8, CS, 0, 0.5f);
        SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0 | (uint32_t)s | 1u << 8;
        quad(112 + 12 * s, 28, 8, 8, CS, 0, 0.5f);
    }
    /* atest: rows of the three alphas under each function, ref 0x80, blending off */
    SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0 | 1u << 4;
    for (s = 0; s < 8; s++) {
        SAVAGE_3D(SAVAGE_R_DRAWCTRL0) = (SAVAGE_3D(SAVAGE_R_DRAWCTRL0) & 0x00FFFFFFu) | 0x80u << 24;
        SAVAGE_3D(SAVAGE_R_DRAWCTRL1) = (SAVAGE_3D(SAVAGE_R_DRAWCTRL1) & 0x0FFFFFFFu) | 1u << 31 | (uint32_t)s << 28;
        for (i = 0; i < 3; i++)
            quad(220 + 12 * i, 4 + 12 * s, 8, 8, (0x7Fu + (uint32_t)i) << 24 | 0x00FFFFFFu, 0, 0.5f);
    }
    SAVAGE_3D(SAVAGE_R_DRAWCTRL1) &= 0x0FFFFFFFu;
    /* spec */
    SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0 | 1u << 4 | SAVAGE_DLC_SPECULAR;
    quad(280, 4, 8, 8, CS, SPEC | 0xFF000000u, 0.5f);
    SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0 | 1u << 4;
    quad(292, 4, 8, 8, CS, SPEC | 0xFF000000u, 0.5f);
    /* fog: vertex (fogMode 1), then the table (fogMode 0) */
    for (i = 0; i < 5; i++) {
        static const uint32_t f[5] = { 0x00, 0x40, 0x80, 0xC0, 0xFF };
        SAVAGE_3D(SAVAGE_R_FOGCTRL) = FOGC | 1u << 28 | 1u << 29;
        quad(280 + 12 * i, 16, 8, 8, CS, f[i] << 24, 0.5f);
    }
    for (i = 0; i < 8; i++)                     /* (a ramp: byte k = 255 - 8 k, 32 entries) */
        SAVAGE_3D(SAVAGE_R_FOGTABLE + i) = (uint32_t)(255 - 32 * i) | (uint32_t)(255 - 32 * i - 8) << 8 |
                                           (uint32_t)(255 - 32 * i - 16) << 16 | (uint32_t)(255 - 32 * i - 24) << 24;
    for (i = 0; i < 9; i++) {
        SAVAGE_3D(SAVAGE_R_FOGCTRL) = FOGC | 1u << 28;
        quad(280 + 12 * i, 28, 8, 8, CS, 0xFF000000u, (float)i / 8 * 0.999f);
    }
    for (i = 0; i < 9; i++) {                   /* (the table with wToZEn off: 1/w 8/k, w = k/8) */
        static const savage_vertex z0 = { 0 };
        static const int corner[6] = { 0, 1, 2, 0, 2, 3 };
        savage_vertex v[6];
        int c;
        SAVAGE_3D(SAVAGE_R_FOGCTRL) = FOGC | 1u << 28;
        SAVAGE_3D(SAVAGE_R_ZBUFCTRL) &= ~SAVAGE_ZB_W_TO_Z;
        for (c = 0; c < 6; c++) {
            const int k = corner[c], right = k == 1 || k == 2, bottom = k >= 2;
            v[c] = z0;
            v[c].x = (float)(280 + 12 * i + (right ? 8 : 0)), v[c].y = (float)(40 + (bottom ? 8 : 0)), v[c].z = 0.5f;
            v[c].rhw = i ? 8.0f / (float)i : 64.0f, v[c].argb = CS, v[c].spec = 0xFF000000u;
        }
        savage_prim(SAVAGE_PRIM_LIST, v, 6);
    }
    SAVAGE_3D(SAVAGE_R_ZBUFCTRL) |= SAVAGE_ZB_W_TO_Z;
    for (i = 0; i < 8; i++) {                   /* (expShift 26:24 and fogEndShift 31:30 at z 0.5) */
        SAVAGE_3D(SAVAGE_R_FOGCTRL) = FOGC | 1u << 28 | (i < 4 ? (uint32_t)i << 24 : (uint32_t)(i - 4) << 30);
        quad(280 + 12 * i, 52, 8, 8, CS, 0xFF000000u, 0.5f);
    }
    SAVAGE_3D(SAVAGE_R_FOGCTRL) = 0;
    /* key: a 4 x 4 RGB565 texture, texels alternately 0x07E0 (green) and the key 0xF81F (magenta), Copy, 4x */
    {
        static uint16_t t[16];
        for (i = 0; i < 16; i++)
            t[i] = (uint16_t)(i & 1 ? 0xF81Fu : 0x07E0u);
        savage_tex_upload(savage.fb + TEX, SAVAGE_TEX_16, 4, 4, 0, t);
        SAVAGE_3D(SAVAGE_R_TEXDESCR) = 2u | 2u << 4 | SAVAGE_TFT_RGB565 << 8 | 1u << 25 | 3u << 29;
        SAVAGE_3D(SAVAGE_R_TEXCTRL0) = 0u | 8u << 3 | 1u << 21;
        SAVAGE_3D(SAVAGE_R_TEXADDR0) = TEX | 2u;
        SAVAGE_3D(SAVAGE_R_TEXBLEND0) = SAVAGE_TBC_COPY;
        savage_3d_skip(SAVAGE_SKIP_ST1);
        for (i = 0; i < 6; i++) {               /* (0: no blending, 1: SrcAlpha / 1-SrcAlpha, 2: alpha test greater 0;
                                                 * 3-5: the same with the key byte-swapped and binaryFinalAlpha) */
            static const uint32_t keys[6] = { 0xF81FF81Fu, 0xF81FF81Fu, 0xF81FF81Fu, 0x1FF81FF8u, 0x0000F81Fu, 0xF81FF81Fu };
            SAVAGE_3D(SAVAGE_R_TEXXPRCLR) = keys[i];
            SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc0 | (i == 1 || i >= 3 ? 4u << 4 | 5u : 1u << 4) | (i == 5 ? 1u << 7 : 0u);
            SAVAGE_3D(SAVAGE_R_DRAWCTRL1) = (SAVAGE_3D(SAVAGE_R_DRAWCTRL1) & 0x0FFFFFFFu) |
                                            (i == 2 ? 1u << 31 | (uint32_t)SAVAGE_CF_GREATER << 28 : 0u);
            SAVAGE_3D(SAVAGE_R_DRAWCTRL0) &= 0x00FFFFFFu;
            quad(400 + 24 * i, 4, 16, 16, 0xFFFFFFFFu, 0, 0.5f);
        }
        SAVAGE_3D(SAVAGE_R_DRAWCTRL1) &= 0x0FFFFFFFu;
    }
    present();
    ok = 1;
    /* blend results */
    for (s = 0; s < 8; s++)
        for (d = 0; d < 8; d++) {
            const uint32_t got = px(8 + 12 * s, 8 + 12 * d);
            uint32_t want = 0;
            int e;
            for (i = 0; i < 4; i++) {
                unsigned v = (ch(CS, i) * sfac(s, i) + ch(CD, i) * dfac(d, i) + 127) / 255;
                want |= (v > 255 ? 255u : v) << (8 * i);
            }
            e = err(got, want, 1);
            n++;
            if (e > worst) worst = e;
            if (e > 4) {
                if (bad < 6)
                    hx_log("SBLEND-BLEND src %d dst %d: got %08lx want %08lx", s, d, (unsigned long)got, (unsigned long)want);
                bad++;
            }
        }
    hx_log("SBLEND-BLEND %d of %d factor pairs as GL's within 4 (worst %d)", n - bad, n, worst);
    hx_test("blend", bad == 0, "the 64 source x destination factor pairs as GL's (Mesa's orders)");
    for (s = 0; s < 4; s++)
        hx_log("SBLEND-BLEND dstMinusSrc %d: %08lx", s, (unsigned long)px(116 + 12 * s, 8));
    for (s = 0; s < 8; s++)
        hx_log("SBLEND-BLEND high mode %2d: as source (dst Zero) %08lx, as destination (src Zero) %08lx", 8 + s,
               (unsigned long)px(116 + 12 * s, 20), (unsigned long)px(116 + 12 * s, 32));
    hx_log("SBLEND-BLEND (Cs %08lx, Cd %08lx)", (unsigned long)CS, (unsigned long)CD);
    for (s = 0; s < 8; s++) {
        int got = 0, e = 0;
        for (i = 0; i < 3; i++) {
            const int a = 0x7F + i, r = 0x80;
            const int pass = s == 0 ? 0 : s == 1 ? a < r : s == 2 ? a == r : s == 3 ? a <= r : s == 4 ? a > r :
                             s == 5 ? a != r : s == 6 ? a >= r : 1;
            if ((px(224 + 12 * i, 8 + 12 * s) & 0xFFFFFFu) == 0xFFFFFFu)
                got |= 1 << i;
            if (pass)
                e |= 1 << i;
        }
        hx_log("SBLEND-ATEST %-8s: 7F %s, 80 %s, 81 %s%s", cf[s], got & 1 ? "drawn" : "-", got & 2 ? "drawn" : "-",
               got & 4 ? "drawn" : "-", got == e ? "" : "  (GL's would differ)");
        if (got != e)
            ok = 0;
    }
    hx_test("atest", ok, ok ? "the eight alpha-test functions as GL's" : "an alpha-test function differs");
    hx_log("SBLEND-SPEC on %08lx, off %08lx (Cs %08lx, specular %08lx)", (unsigned long)px(284, 8),
           (unsigned long)px(296, 8), (unsigned long)CS, (unsigned long)SPEC);
    hx_log("SBLEND-FOG vertex f 00 %08lx, 40 %08lx, 80 %08lx, C0 %08lx, FF %08lx (fog colour %06lx)",
           (unsigned long)px(284, 20), (unsigned long)px(296, 20), (unsigned long)px(308, 20),
           (unsigned long)px(320, 20), (unsigned long)px(332, 20), (unsigned long)FOGC);
    {
        char line[200];
        int len = sprintf(line, "SBLEND-FOG table z 0..1:");
        for (i = 0; i < 9; i++)
            len += sprintf(line + len, " %06lx", (unsigned long)(px(284 + 12 * i, 32) & 0xFFFFFFu));
        hx_log("%s", line);
        len = sprintf(line, "SBLEND-FOG table w 0..1, wToZEn off:");
        for (i = 0; i < 9; i++)
            len += sprintf(line + len, " %06lx", (unsigned long)(px(284 + 12 * i, 44) & 0xFFFFFFu));
        hx_log("%s", line);
        len = sprintf(line, "SBLEND-FOG table z .5, expShift 0-3, fogEndShift 0-3:");
        for (i = 0; i < 8; i++)
            len += sprintf(line + len, " %06lx", (unsigned long)(px(284 + 12 * i, 56) & 0xFFFFFFu));
        hx_log("%s", line);
    }
    for (i = 0; i < 6; i++) {
        static const char *kn[6] = { "unblended", "blended by alpha", "alpha test > 0", "key byte-swapped, blended",
                                     "key in unit 0's half only, blended", "binaryFinalAlpha, blended" };
        hx_log("SBLEND-KEY %-34s: texel 0 %08lx, texel 1 (key) %08lx", kn[i], (unsigned long)px(400 + 24 * i + 1, 5),
               (unsigned long)px(400 + 24 * i + 5, 5));
    }
    savage_text_mode();
    savage_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
