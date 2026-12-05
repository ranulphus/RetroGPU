/* scomb.c - SCOMB: the S3 Savage4's texture combiner, measured (the Savage4 plan's S4-4, docs/savage.md). No source
 * says what TexBlendCtrl's selectors mean (Mesa has only its fixed constants), so this draws a small quad for each of
 * a few hundred combiner words with distinct inputs and logs the result; tools/savage/scomb.py fits the meanings.
 *
 * Inputs (ARGB): the diffuse colour D (every vertex), the specular S (its top byte the fog factor), unit 0's texel
 * T0 (a 4 x 4 ARGB8888 texture of one colour), unit 1's texel T1, the constant K (TexBlendColor). 32 bits (the
 * colour buffer keeps alpha), no blending (source One, destination Zero).
 *
 *   sweep 0  unit 0: colour and alpha arg1Sel x arg2Sel x mod2Sel (4 x 8 x 4), the rest 0
 *   sweep 1  unit 0: arg1 1, arg2 4, each mod2Sel; every other TexBlendCtrl field alone at each of its values
 *   sweep 2  unit 0: arg1 1, arg2 4, doBlend 0/1, mod2Sel 0/2; each of TexCtrl's combiner fields alone
 *   sweep 3  unit 1 (unit 0 Copy, T0 through): arg1Sel x arg2Sel x mod2Sel as sweep 0
 *   sweep 5  the scale (LeftShiftVal) on unit 1 after unit 0's Copy, and on unit 0 with unit 1 after it
 *   sweep 7  arg2's copy-alpha with a real texel alpha; D x T0 by mod2 3 with an add
 *   sweep 6  the lerp by each alpha select, with and without TexBlendCtrl's invAlpha
 *   sweep 4  unit 0, arg1 3 (zero on unit 0) and mod2 2, so the product is 0: what addSel 0-3 adds for each arg2,
 *            alone and with doBlend under clrBlendAlphaSel 0-2; then 2sCompl and addBias with addSel 1; premodSel
 *            and mod1Sel against mod2 and doBlend
 *
 *   SCOMB [only=N] [xpr=1]      (xpr: TexCtrl's texXprEn on both units, which Mesa always sets; without it the
 *                                texel's alpha reads as FF)
 *
 * Lines: SCOMB-IN (the inputs), SCOMB <sweep> <tbc> <texctrl> -> <argb read>. */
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
#define TEX0 (8u << 20)
#define TEX1 ((8u << 20) + 0x10000u)
#define BPP 32

#define D_ARGB 0xA0284888u
#define S_ARGB 0xFF102030u
#define T0_ARGB 0x60C81850u
#define T1_ARGB 0xD0306898u
#define K_ARGB 0x3858B828u

typedef struct { int sweep; uint32_t tbc0, tbc1, ctrl0, ctrl1; } config;
static config cfg[600];
static int ncfg;

static void add(int sweep, uint32_t tbc0, uint32_t tbc1, uint32_t ctrl0, uint32_t ctrl1)
{
    if (ncfg < 600) {
        cfg[ncfg].sweep = sweep, cfg[ncfg].tbc0 = tbc0, cfg[ncfg].tbc1 = tbc1;
        cfg[ncfg].ctrl0 = ctrl0, cfg[ncfg].ctrl1 = ctrl1;
        ncfg++;
    }
}

/* (TexBlendCtrl: colour arg1 1:0, arg2 4:2, mod2 10:9; alpha arg1 17:16, arg2 20:18, mod2 23:22 - Mesa's fields) */
static uint32_t args(unsigned a1, unsigned a2, unsigned m2)
{
    return a1 | a2 << 2 | m2 << 9 | a1 << 16 | a2 << 18 | m2 << 22;
}

int main(int argc, char **argv)
{
    static uint32_t tex[16];
    /* (TexCtrl for a unit: point, no mipmaps, Mesa's bias 8, wrap, the transparency key off) */
    uint32_t ctrl = 0u | 8u << 3;
    savage_mode m;
    int i, only = -1;
    unsigned a1, a2, m2, v;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "only=", 5)) only = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "xpr=", 4) && atoi(argv[i] + 4)) ctrl |= 1u << 21;
    hx_init(1, argv, "scomb");
    if (savage_find() != 0 || savage_map() != 0 || savage_find_mode(W, H, BPP, &m) != 0 || savage_set_mode(&m) != 0 ||
        savage_bci_init(1) != 0) {
        hx_test("find", 0, "no Savage4, no 640x480x32 mode, or no BCI");
        hx_done(1);
    }
    hx_test("find", 1, "Savage4 rev %02x, mode %03x", savage.revision, m.mode);
    hx_log("SCOMB-IN D %08lx S %08lx T0 %08lx T1 %08lx K %08lx", (unsigned long)D_ARGB, (unsigned long)S_ARGB,
           (unsigned long)T0_ARGB, (unsigned long)T1_ARGB, (unsigned long)K_ARGB);
    /* the configurations */
    for (a1 = 0; a1 < 4; a1++)
        for (a2 = 0; a2 < 8; a2++)
            for (m2 = 0; m2 < 4; m2++)
                add(0, args(a1, a2, m2), SAVAGE_TBC_NOTEXMAP1, ctrl, SAVAGE_TEXCTRL_OFF);
    for (m2 = 0; m2 < 4; m2++) {
        const uint32_t base = args(1, 4, m2);
        static const struct { int shift, bits; } f[] = {
            { 5, 1 }, { 6, 1 }, { 7, 1 }, { 8, 1 }, { 11, 2 }, { 13, 1 }, { 14, 1 }, { 15, 1 },     /* colour */
            { 21, 1 }, { 24, 1 }, { 25, 1 }, { 26, 1 }, { 27, 1 }, { 28, 1 }, { 29, 1 }, { 30, 2 }, /* alpha, ... */
        };
        add(1, base, SAVAGE_TBC_NOTEXMAP1, ctrl, SAVAGE_TEXCTRL_OFF);
        for (i = 0; i < (int)(sizeof f / sizeof f[0]); i++)
            for (v = 1; v < 1u << f[i].bits; v++)
                add(1, base | v << f[i].shift, SAVAGE_TBC_NOTEXMAP1, ctrl, SAVAGE_TEXCTRL_OFF);
    }
    for (v = 0; v < 4; v++) {
        const uint32_t base = args(1, 4, v & 1 ? 2u : 0u) | (v & 2 ? 1u << 13 | 1u << 25 : 0u);
        static const struct { int shift, bits; } f[] = {
            { 22, 2 }, { 24, 1 }, { 25, 1 }, { 26, 1 }, { 27, 1 }, { 28, 2 }, { 30, 1 }, { 31, 1 },
        };
        unsigned k;
        add(2, base, SAVAGE_TBC_NOTEXMAP1, ctrl, SAVAGE_TEXCTRL_OFF);
        for (i = 0; i < (int)(sizeof f / sizeof f[0]); i++)
            for (k = 1; k < 1u << f[i].bits; k++)
                add(2, base, SAVAGE_TBC_NOTEXMAP1, ctrl | k << f[i].shift, SAVAGE_TEXCTRL_OFF);
    }
    for (a1 = 0; a1 < 4; a1++)
        for (a2 = 0; a2 < 8; a2++)
            for (m2 = 0; m2 < 4; m2++)
                add(3, SAVAGE_TBC_COPY, args(a1, a2, m2), ctrl, ctrl);
    {   /* sweep 4 */
        unsigned ad, a2v, bl;
        static const unsigned a2s[4] = { 1, 2, 3, 4 };
        for (ad = 0; ad < 4; ad++)
            for (a2v = 0; a2v < 4; a2v++)
                for (bl = 0; bl < 4; bl++)      /* (bl 0: no doBlend; 1-3: doBlend, clrBlendAlphaSel bl - 1) */
                    add(4, args(3, a2s[a2v], 2) | ad << 11 | (bl ? 1u << 13 | 1u << 25 : 0u) | (ad ? 1u << 24 : 0u),
                        SAVAGE_TBC_NOTEXMAP1, ctrl | (bl ? (bl - 1) << 22 | (bl - 1) << 28 : 0u), SAVAGE_TEXCTRL_OFF);
        for (v = 0; v < 16; v++) {              /* (2sCompl, addBias with addSel 1: arg1 D or K, arg2 K/T0 or D) */
            const unsigned a1 = v & 8 ? 2u : 1u, a2 = v & 8 ? 1u : (v & 4 ? 4u : 2u);
            add(4, args(a1, a2, 2) | 1u << 11 | (v & 1 ? 1u << 14 | 1u << 26 : 0u) | (v & 2 ? 1u << 15 : 0u) | 1u << 24,
                SAVAGE_TBC_NOTEXMAP1, ctrl, SAVAGE_TEXCTRL_OFF);
        }
        for (v = 0; v < 16; v++)                /* (premodSel, mod1Sel against mod2 0/1 and doBlend) */
            add(4, args(1, 4, v & 4 ? 1u : 0u) | (v & 1 ? 1u << 7 : 0u) | (v & 2 ? 1u << 8 | 1u << 21 : 0u) |
                       (v & 8 ? 1u << 13 | 1u << 25 : 0u),
                SAVAGE_TBC_NOTEXMAP1, ctrl, SAVAGE_TEXCTRL_OFF);
    }
    {   /* sweep 5: the scale on unit 1 (unit 0 Copy): unit 1 prev x T1 with LeftShiftVal 0-3, with the stage clamps,
         * with colorDoDiffMul; then the shift on unit 0 with unit 1 passing (NoTexMap1) or multiplying */
        unsigned k;
        for (k = 0; k < 4; k++) {
            add(5, SAVAGE_TBC_COPY, args(3, 4, 0) | k << 30, ctrl, ctrl);
            add(5, SAVAGE_TBC_COPY, args(3, 4, 0) | k << 30 | 1u << 27 | 1u << 28, ctrl, ctrl);
            add(5, SAVAGE_TBC_COPY | k << 30, SAVAGE_TBC_NOTEXMAP1, ctrl, ctrl);
            add(5, SAVAGE_TBC_COPY | k << 30, args(3, 4, 0), ctrl, ctrl);
            add(5, SAVAGE_TBC_COPY | k << 30, args(3, 4, 0) | k << 30, ctrl, ctrl);
        }
    }
    {   /* sweep 6: the lerp (doBlend, addSel 1: arg1 D, arg2 T0) by each alpha select, with and without invAlpha */
        unsigned k;
        for (k = 0; k < 3; k++) {
            add(6, args(1, 4, 2) | 1u << 11 | 1u << 13 | 1u << 24 | 1u << 25, SAVAGE_TBC_NOTEXMAP1,
                ctrl | k << 22 | k << 28, SAVAGE_TEXCTRL_OFF);
            add(6, args(1, 4, 2) | 1u << 11 | 1u << 13 | 1u << 24 | 1u << 25 | 1u << 5, SAVAGE_TBC_NOTEXMAP1,
                ctrl | k << 22 | k << 28, SAVAGE_TEXCTRL_OFF);
        }
    }
    {   /* sweep 7: arg2's copy-alpha (TexCtrl 25) with a real texel alpha, and D x T0 (mod2 3) + arg2 */
        add(7, args(1, 4, 0), SAVAGE_TBC_NOTEXMAP1, ctrl, SAVAGE_TEXCTRL_OFF);                    /* D x T0 */
        add(7, args(1, 4, 0), SAVAGE_TBC_NOTEXMAP1, ctrl | 1u << 25, SAVAGE_TEXCTRL_OFF);         /* D x T0.aaa */
        add(7, args(1, 1, 2) | 1u << 11, SAVAGE_TBC_NOTEXMAP1, ctrl | 1u << 25, SAVAGE_TEXCTRL_OFF); /* D + D.aaa */
        add(7, args(1, 1, 3), SAVAGE_TBC_NOTEXMAP1, ctrl, SAVAGE_TEXCTRL_OFF);                    /* D x T0 (m2 3) */
        add(7, args(1, 1, 3) | 1u << 11, SAVAGE_TBC_NOTEXMAP1, ctrl, SAVAGE_TEXCTRL_OFF);         /* + D */
        add(7, args(1, 1, 3) | 1u << 11, SAVAGE_TBC_NOTEXMAP1, ctrl | 1u << 25, SAVAGE_TEXCTRL_OFF); /* + D.aaa */
        add(7, args(1, 2, 3) | 1u << 11, SAVAGE_TBC_NOTEXMAP1, ctrl, SAVAGE_TEXCTRL_OFF);         /* D x T0 + K */
    }
    /* the textures: one colour each */
    for (i = 0; i < 16; i++)
        tex[i] = T0_ARGB;
    savage_tex_upload(savage.fb + TEX0, SAVAGE_TEX_32, 4, 4, 0, tex);
    for (i = 0; i < 16; i++)
        tex[i] = T1_ARGB;
    savage_tex_upload(savage.fb + TEX1, SAVAGE_TEX_32, 4, 4, 0, tex);
    savage_bci_gbd(0, m.pitch_bytes / 4, BPP, SAVAGE_BD_TILE_NONE);
    memset((void *)(savage.fb + BACK), 0, 1300u * 1024u);
    savage_3d_init(BACK, W, H, BPP, 0, 0);
    SAVAGE_3D(SAVAGE_R_TEXADDR0) = TEX0 | 2u;
    SAVAGE_3D(SAVAGE_R_TEXADDR1) = TEX1 | 2u;
    SAVAGE_3D(SAVAGE_R_TEXBLENDCOLOR) = K_ARGB;
    SAVAGE_3D(SAVAGE_R_TEXXPRCLR) = 0x0821u | 0x0821u << 16;
    savage_3d_skip(0);                          /* (every field: x, y, z, w, D, S, u0 v0, u1 v1) */
    for (i = 0; i < ncfg; i++) {
        const int x = 4 + (i % 50) * 12, y = 4 + (i / 50) * 12;
        static const int corner[6] = { 0, 1, 2, 0, 2, 3 };
        savage_vertex vx[6];
        int c;
        if (only >= 0 && cfg[i].sweep != only)
            continue;
        SAVAGE_3D(SAVAGE_R_TEXDESCR) = 2u | 2u << 4 | SAVAGE_TFT_ARGB8888 << 8 |
                                       (cfg[i].sweep >= 3 ? 2u | 2u << 4 | SAVAGE_TFT_ARGB8888 << 8 : 0u) << 12 |
                                       1u << 25 | (cfg[i].sweep >= 3 ? 1u << 26 | 1u << 24 : 0u) | 3u << 29;
        SAVAGE_3D(SAVAGE_R_TEXCTRL0) = cfg[i].ctrl0;
        SAVAGE_3D(SAVAGE_R_TEXCTRL1) = cfg[i].ctrl1;
        SAVAGE_3D(SAVAGE_R_TEXBLEND0) = cfg[i].tbc0;
        SAVAGE_3D(SAVAGE_R_TEXBLEND1) = cfg[i].tbc1;
        memset(vx, 0, sizeof vx);
        for (c = 0; c < 6; c++) {
            const int k = corner[c], right = k == 1 || k == 2, bottom = k >= 2;
            vx[c].x = (float)(x + (right ? 8 : 0)), vx[c].y = (float)(y + (bottom ? 8 : 0)), vx[c].z = 0.5f;
            vx[c].rhw = 1.0f, vx[c].argb = D_ARGB, vx[c].spec = S_ARGB;
            vx[c].u0 = vx[c].u1 = right ? 1.0f : 0.0f, vx[c].v0 = vx[c].v1 = bottom ? 1.0f : 0.0f;
        }
        savage_prim(SAVAGE_PRIM_LIST, vx, 6);
    }
    i = savage_bci_idle_wait(2000000u) == 0;
    hx_test("drawn", i, i ? "the engine went idle (%d combiner words)" : "the engine never went idle", ncfg);
    {   /* the tiled back to the linear screen */
        uint32_t b[10];
        const uint32_t bd = SAVAGE_BD_BPP(BPP) | SAVAGE_BD_BW_DISABLE;
        b[0] = SAVAGE_BCI_SET_REG(0xE4, 2), b[1] = BACK;
        b[2] = bd | SAVAGE_BD_TILE_32 | SAVAGE_BD_STRIDE(W);
        b[3] = SAVAGE_BCI_SET_REG(0xE2, 2), b[4] = 0, b[5] = bd | SAVAGE_BD_STRIDE(m.pitch_bytes / 4);
        b[6] = SAVAGE_BCI_RECT | 0x01000000u | 0x02000000u | 0x00000800u | 0x00000100u | (0xCCu << 16);
        b[7] = 0, b[8] = 0, b[9] = (uint32_t)H << 16 | (uint32_t)W;
        (void)savage_bci_out(b, 10);
        (void)savage_bci_idle_wait(500000u);
    }
    for (i = 0; i < ncfg; i++) {
        const int x = 4 + (i % 50) * 12 + 4, y = 4 + (i / 50) * 12 + 4;
        if (only >= 0 && cfg[i].sweep != only)
            continue;
        hx_log("SCOMB %d %08lx %08lx %08lx %08lx -> %08lx", cfg[i].sweep, (unsigned long)cfg[i].tbc0,
               (unsigned long)cfg[i].tbc1, (unsigned long)cfg[i].ctrl0, (unsigned long)cfg[i].ctrl1,
               (unsigned long)*(volatile uint32_t *)(savage.fb + (uint32_t)y * m.pitch_bytes + (uint32_t)x * 4u));
    }
    savage_text_mode();
    savage_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
