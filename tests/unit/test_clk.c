/* test_clk.c - the fleet session's clock readers' arithmetic (hal/src/{s3,savage,rage,radeon}/clk.c), each against
 * its source's own formula written out here as the source has it (X.Org's s3virge, savage and r128 drivers, Linux's
 * radeon DRM; MIT), against a double's, and against the readings the cards gave (bench E's Radeon 9000 through
 * DHALF, 2026-11-27: 200.25 MHz memory; the P3's Radeon 7000, docs/radeon.md RD0: 014a4a0c / 0a350012). The
 * registers' packing round-trips as each driver packs them for a mode set. */
#include "unit.h"
#include <math.h>
#include <stdlib.h>
#include "s3/clk.h"
#include "savage/clk.h"
#include "rage/clk.h"
#include "radeon/clk.h"

/* X.Org's s3v_driver.c and savage_driver.c, the MCLK lines: ((1431818 * (m+2)) / (n1+2) / (1 << n2) + 50) / 100 */
static long xorg_s3(long m, long n1, long n2) { return ((1431818L * (m + 2)) / (n1 + 2) / (1L << n2) + 50) / 100; }
static double exact_khz(double m, double n, double r) { return 14318.18 * (m + 2) / ((n + 2) * pow(2, r)); }

static void s3(void)
{
    struct s3_pll p;
    unsigned sr10, sr11, n2, n1, worst = 0;
    for (sr10 = 0; sr10 < 256; sr10++)
        for (sr11 = 0; sr11 < 256; sr11++) {
            s3_clk_mclk((uint8_t)sr10, (uint8_t)sr11, &p);
            if (p.khz != (uint32_t)xorg_s3(sr11 & 0x7F, sr10 & 0x1F, (sr10 >> 5) & 3)) {
                CHECK_EQ(p.khz, xorg_s3(sr11 & 0x7F, sr10 & 0x1F, (sr10 >> 5) & 3));
                return;
            }
            if (fabs(p.khz - exact_khz(p.m, p.n, p.r)) > worst)
                worst = (unsigned)fabs(p.khz - exact_khz(p.m, p.n, p.r));
        }
    CHECK(worst <= 1);                          /* (rounded to the kHz from 10 Hz steps) */
    /* 124.773 MHz: M 120, N 5, R 1 (SR10 25h, SR11 78h) */
    s3_clk_mclk(0x25, 0x78, &p);
    CHECK_EQ(p.m, 120);
    CHECK_EQ(p.n, 5);
    CHECK_EQ(p.r, 1);
    CHECK_EQ(p.khz, 124773);
    /* SR11's bit 7 and SR10's bit 7 aren't the PLL's */
    s3_clk_mclk(0xA5, 0xF8, &p);
    CHECK_EQ(p.khz, 124773);
    /* The DCLK: each layout's packing as X.Org writes it (the DX: SR12 = R << 5 | N; the GX2: SR12 = N | R[1:0] << 6,
       SR29 = R >> 2), decoded back, for every N and R the chips take */
    for (n2 = 0; n2 <= 4; n2++)
        for (n1 = 0; n1 < 32; n1++) {
            const unsigned ndiv = n2 << 5 | n1;
            s3_clk_dclk((uint8_t)ndiv, 0x3E, 0, S3_CLK_R3, &p);
            if (p.n != n1 || p.r != n2 || p.m != 0x3E) {
                CHECK(0);
                return;
            }
            s3_clk_dclk((uint8_t)((ndiv & 0x1F) | ((ndiv & 0x60) << 1)), 0x3E, (uint8_t)(ndiv >> 7), S3_CLK_GX2, &p);
            if (p.n != n1 || p.r != n2) {
                CHECK(0);
                return;
            }
            if (n2 <= 3) {
                s3_clk_dclk((uint8_t)(ndiv | 0x80), 0x3E, 0, S3_CLK_R2, &p);     /* (bit 7 not the ViRGE's R) */
                if (p.n != n1 || p.r != n2) {
                    CHECK(0);
                    return;
                }
            }
        }
    /* 86Box's decoding of the same (RetroGPU's test_virge_mode: M 3Eh, N 0Dh, R 0: 14.318 x 64 / 15) */
    s3_clk_dclk(0x0D, 0x3E, 0, S3_CLK_R3, &p);
    CHECK_EQ(p.khz, xorg_s3(0x3E, 0x0D, 0));
    CHECK(fabs(p.khz - 14318.18 * 64 / 15) < 1.0);
    CHECK_EQ(s3_clk_layout_of(0x8A01), S3_CLK_R3);   /* ViRGE/DX */
    CHECK_EQ(s3_clk_layout_of(0x8904), S3_CLK_R3);   /* Trio3D */
    CHECK_EQ(s3_clk_layout_of(0x5631), S3_CLK_R2);   /* ViRGE */
    CHECK_EQ(s3_clk_layout_of(0x8A13), S3_CLK_GX2);  /* Trio3D/2X */
    CHECK_STR(s3_clk_layout_name(S3_CLK_GX2), "gx2");
}

static void savage(void)
{
    struct savage_pll p;
    unsigned m, n, r, bad = 0;
    savage_clk_mclk(0x25, 0x78, &p);           /* (the ViRGE's layout: the same 124.773 MHz) */
    CHECK_EQ(p.khz, 124773);
    CHECK_EQ(p.khz, xorg_s3(0x78, 5, 1));
    /* SavageModeInit's packing: SR12 = (r << 6) | (n & 0x3f); SR13 = m & 0xff; SR29 = (r & 4) | (m & 0x100) >> 5 |
       (n & 0x40) >> 2 -- every M, N and R its SavageCalcClock can give, decoded back */
    for (m = 0; m < 512; m++)
        for (n = 0; n < 128; n++)
            for (r = 0; r < 8; r++) {
                const uint8_t sr12 = (uint8_t)((r << 6) | (n & 0x3F)), sr13 = (uint8_t)(m & 0xFF);
                const uint8_t sr29 = (uint8_t)((r & 4) | (m & 0x100) >> 5 | (n & 0x40) >> 2);
                savage_clk_dclk(sr12, sr13, sr29, &p);
                bad += p.m != m || p.n != n || p.r != r;
            }
    CHECK_EQ(bad, 0);
    /* a DCLK of 25.175 MHz's neighbourhood: M 0x1A5, N 0x45, R 5 = 14.318 x 423 / (71 x 32) */
    savage_clk_dclk(0x45, 0xA5, 0x1C, &p);
    CHECK_EQ(p.m, 0x1A5);
    CHECK_EQ(p.n, 0x45);
    CHECK_EQ(p.r, 5);
    CHECK(fabs(p.khz - exact_khz(0x1A5, 0x45, 5)) <= 1.0);
    CHECK_EQ(p.khz, (1431818L * 423 / 71 / 32 + 50) / 100);
}

/* X.Org's R128Div and its PPC XCLK: R128Div(2 * Nx * ref, M * PostDivSet[xclk_cntl]), in 10 kHz */
static long r128div(long n, long d) { return (n + d / 2) / d; }

static void rage(void)
{
    static uint8_t rom[0x8000];
    struct r128_clk_bios b;
    static const unsigned post[8] = { 0, 1, 2, 4, 8, 3, 6, 12 };
    unsigned code, nx, m, worst = 0;
    CHECK_EQ(r128_clk_bios(rom, sizeof rom, &b), -1);          /* (no signature) */
    /* the owner's Rage 128 Pro's BIOS (docs/rage.md R0): header 0110, PLL block 0620, 29.50 MHz, ref_div 65, XCLK
       120 MHz, the PLL 125-400 MHz */
    rom[0] = 0x55, rom[1] = 0xAA, rom[2] = 0x40;
    rom[0x48] = 0x10, rom[0x49] = 0x01;
    rom[0x140] = 0x20, rom[0x141] = 0x06;
    rom[0x628] = 12000 & 0xFF, rom[0x629] = 12000 >> 8;
    rom[0x62E] = 2950 & 0xFF, rom[0x62F] = 2950 >> 8;
    rom[0x630] = 65;
    rom[0x632] = 12500 & 0xFF, rom[0x633] = 12500 >> 8;
    rom[0x636] = 40000 & 0xFF, rom[0x637] = 40000 >> 8;
    CHECK_EQ(r128_clk_bios(rom, sizeof rom, &b), 0);
    CHECK_EQ(b.header, 0x110);
    CHECK_EQ(b.block, 0x620);
    CHECK_EQ(b.ref_10khz, 2950);
    CHECK_EQ(b.ref_div, 65);
    CHECK_EQ(b.xclk_10khz, 12000);
    CHECK_EQ(b.min_10khz, 12500);
    CHECK_EQ(b.max_10khz, 40000);
    CHECK_EQ(r128_clk_bios(rom, 0x600, &b), -1);              /* (the block past the bytes given) */
    /* XCLK against X.Org's arithmetic: within one 10 kHz step of it (here in kHz, rounded the same way) */
    for (code = 1; code < 8; code++)
        for (nx = 1; nx < 256; nx += 3)
            for (m = 1; m < 256; m += 5) {
                const long x = r128div(2L * nx * 2950, (long)m * post[code]);
                const long k = (long)r128_clk_xclk_khz(nx << 8 | m, code, 2950);
                if (labs(k - 10 * x) > (long)worst)
                    worst = (unsigned)labs(k - 10 * x);
            }
    CHECK(worst <= 5);
    CHECK_EQ(r128_clk_xclk_khz(0x5114, 2, 2950), 119475);      /* (Nx 81, M 20, /2: 2 x 81 x 29.5 / 40) */
    CHECK_EQ(r128_clk_xclk_khz(0x5114, 0, 2950), 0);           /* (code 0: no divider) */
    CHECK_EQ(r128_clk_xclk_post(0x00000005), 3);
    /* the pixel clock: ref_div 65, fb 0x2C1 (705), post code 2 (/4): 29.5 x 705 / 260 = 79.99 MHz */
    CHECK_EQ(r128_clk_pclk_khz(65, 2u << 16 | 705, 2950), (2950u * 10u * 705u + 130u) / 260u);
    CHECK_EQ(r128_clk_pclk_khz(65, 5u << 16 | 705, 2950), 0);  /* (code 5 reserved) */
}

/* Linux's radeon_legacy_get_*_clock, in 10 kHz: fb <<= 1; fb *= ref; clk = fb / ref_div; then >> 1, 2 or 3 */
static long linux_clk(uint32_t reg, int shift, uint32_t cntl, long ref)
{
    long fb = (long)((reg >> shift) & 0xFF) * 2 * ref, rd = reg & 0xFF, clk;
    if (!rd)
        return 0;
    clk = fb / rd;
    switch (cntl & 7) {
    case 2: return clk >> 1;
    case 3: return clk >> 2;
    case 4: return clk >> 3;
    default: return clk;
    }
}

static void radeon(void)
{
    static uint8_t rom[0x10000];
    struct radeon_clk_bios b;
    uint32_t reg, cntl;
    long worst = 0;
    /* bench E's Radeon 9000 (DHALF clk, 2026-11-27): PLL 0x0A 006f590c, MCLK_CNTL 553f1212, 27 MHz: memory 200.25,
       the engine 249.75 at SCLK_CNTL's /2 */
    CHECK_EQ(radeon_clk_mclk_khz(0x006f590c, 0x553f1212, 2700), 200250);
    CHECK_EQ(radeon_clk_sclk_khz(0x006f590c, 0x00007FFA, 2700), 249750);
    /* the P3's Radeon 7000 (RD0): 014a4a0c, MCLK_CNTL 0a350012: 166.5 MHz memory */
    CHECK_EQ(radeon_clk_mclk_khz(0x014a4a0c, 0x0a350012, 2700), 166500);
    CHECK_EQ(radeon_clk_src_div(0xFF3F1212), 2);
    CHECK_EQ(radeon_clk_src_div(0x00000003), 4);
    CHECK_EQ(radeon_clk_src_div(0x00000001), 1);
    CHECK_EQ(radeon_clk_mclk_khz(0x006f5900, 0x553f1212, 2700), 0);   /* (ref_div 0) */
    /* against Linux's arithmetic over many registers: within the two 10 kHz steps it truncates (once over ref_div,
       once at the source's divider; here rounded once) */
    for (reg = 0x00000101; reg < 0x01000000; reg += 0x00010F07)
        for (cntl = 0; cntl < 8; cntl++) {
            long d = labs((long)radeon_clk_mclk_khz(reg, cntl, 2700) - 10 * linux_clk(reg, 8, cntl, 2700));
            long e = labs((long)radeon_clk_sclk_khz(reg, cntl, 2700) - 10 * linux_clk(reg, 16, cntl, 2700));
            if ((reg & 0xFF) && (d > worst || e > worst))
                worst = d > e ? d : e;
        }
    CHECK(worst < 20);
    /* the pixel clock: the RD0 card's PPLL_DIV_3 000301f7 at ref_div 3c (60), 27 MHz: fb 503, post code 3 (/8) */
    CHECK_EQ(radeon_clk_pclk_khz(0x3c, 0x000301f7, 2700, 0), (2700u * 10u * 503u + 240u) / 480u);
    CHECK_EQ(radeon_clk_pclk_khz(0x3cu << 18, 0x000301f7, 2700, 1), (2700u * 10u * 503u + 240u) / 480u);
    CHECK_EQ(radeon_clk_pclk_khz(0x3cu << 18, 0x000301f7, 2700, 0), 0);  /* (an R300's layout read as an R100's) */
    /* the COMBIOS PLL table (radeon_combios_get_clock_info's offsets) */
    CHECK_EQ(radeon_clk_bios(rom, sizeof rom, &b), -1);
    rom[0] = 0x55, rom[1] = 0xAA, rom[2] = 0x80;
    rom[0x48] = 0x2E, rom[0x49] = 0x01;
    rom[0x15E] = 0x00, rom[0x15F] = 0x08;      /* (the table at 0800) */
    rom[0x800] = 9;
    rom[0x808] = 20000 & 0xFF, rom[0x809] = 20000 >> 8;
    rom[0x80A] = 25000 & 0xFF, rom[0x80B] = 25000 >> 8;
    rom[0x80E] = 2700 & 0xFF, rom[0x80F] = 2700 >> 8;
    rom[0x810] = 12;
    rom[0x81A] = 2700 & 0xFF, rom[0x81B] = 2700 >> 8;
    rom[0x81C] = 12;
    rom[0x826] = 2700 & 0xFF, rom[0x827] = 2700 >> 8;
    rom[0x828] = 12;
    CHECK_EQ(radeon_clk_bios(rom, sizeof rom, &b), 0);
    CHECK_EQ(b.header, 0x12E);
    CHECK_EQ(b.block, 0x800);
    CHECK_EQ(b.rev, 9);
    CHECK_EQ(b.mclk_10khz, 20000);
    CHECK_EQ(b.sclk_10khz, 25000);
    CHECK_EQ(b.ppll_ref_10khz, 2700);
    CHECK_EQ(b.ppll_ref_div, 12);
    CHECK_EQ(b.spll_ref_10khz, 2700);
    CHECK_EQ(b.spll_ref_div, 12);
    CHECK_EQ(b.mpll_ref_10khz, 2700);
    CHECK_EQ(b.mpll_ref_div, 12);
    CHECK_EQ(radeon_clk_bios(rom, 0x820, &b), -1);
}

int unit_main(void)
{
    s3();
    savage();
    rage();
    radeon();
    return 0;
}
