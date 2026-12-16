/* The NV mode setter's register values (hal/src/nvidia/mode.c; GLOS's display modes M8): DMT's 640x480 at 60 Hz in
 * X.Org's nv conventions (the syncs' and blanks' ends a character and a line early; MISC E3h and CR07 3Eh as VGA's
 * own), 1600x1200 at 16 bits (the bits past 8 and 10: CR2D, CR25, CR19), 1280x1024's quarter (half the clock
 * across, double scan, the monitor's line rate), the NV34's 12-bit vertical values (CR41), a centred mode's long
 * blank, the limits; the VPLL against a brute-force search of every M, N, P; the FIFO's arbitration against a port of
 * nv4CalcArbitration (scratch Python, C's integer division: the marks 48 and 63, 350 MHz refused); the writes to a
 * card of registers (the order, the bits kept). */
#include "unit.h"

#define TNT2_MODE_IO
#include <stdint.h>

/* A card of registers: the CRTC and the sequencer indexed, MISC, and 32-bit registers by offset. */
static uint8_t cr[256], sr[256], misc, ci, si;
static uint32_t r32_off[32], r32_val[32];
static int nr32, crtc_writes, pll_order_ok, cr11_last;
static uint32_t last_off;

static uint32_t *r32(uint32_t off)
{
    int i;
    for (i = 0; i < nr32; i++)
        if (r32_off[i] == off)
            return &r32_val[i];
    r32_off[nr32] = off, r32_val[nr32] = 0;
    return &r32_val[nr32++];
}

static uint8_t rd8(volatile uint8_t *r, uint32_t off)
{
    (void)r;
    switch (off) {
    case 0x6013D5: return cr[ci];
    case 0x0C03C5: return sr[si];
    case 0x0C03CC: return misc;
    }
    return 0;
}

static void wr8(volatile uint8_t *r, uint32_t off, uint8_t v)
{
    (void)r;
    switch (off) {
    case 0x6013D4: ci = v; break;
    case 0x6013D5:
        if (ci <= 7 && (cr[0x11] & 0x80))
            break;                              /* (CR0-7 protected) */
        cr[ci] = v;
        crtc_writes++;
        cr11_last = ci == 0x11;
        break;
    case 0x0C03C4: si = v; break;
    case 0x0C03C5: sr[si] = v; break;
    case 0x0C03C2: misc = v; break;
    }
}

static uint32_t rd32(volatile uint8_t *r, uint32_t off)
{
    (void)r;
    return *r32(off);
}

static void wr32(volatile uint8_t *r, uint32_t off, uint32_t v)
{
    (void)r;
    if (off == 0x680508)
        pll_order_ok = last_off == 0x68050C;
    last_off = off;
    *r32(off) = v;
}

#include "../../hal/src/nvidia/mode.c"

static struct hal_timing T(uint32_t khz, int ha, int hf, int hs, int hb, int va, int vf, int vs, int vb, int fl)
{
    struct hal_timing t;
    memset(&t, 0, sizeof t);
    t.pclk_khz = khz;
    t.h_active = (uint16_t)ha, t.h_front = (uint16_t)hf, t.h_sync = (uint16_t)hs, t.h_back = (uint16_t)hb;
    t.v_active = (uint16_t)va, t.v_front = (uint16_t)vf, t.v_sync = (uint16_t)vs, t.v_back = (uint16_t)vb;
    t.flags = (uint8_t)fl;
    return t;
}

static void test_640(void)
{
    struct hal_timing t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    struct tnt2_crtc_set s;
    CHECK_EQ(tnt2_crtc_compute(&t, 8, 640, 1, 4, &s), 0);
    CHECK_EQ(s.crtc[0x00], 0x5F);               /* (100 characters - 5: VGA's own) */
    CHECK_EQ(s.crtc[0x01], 0x4F);
    CHECK_EQ(s.crtc[0x02], 0x4F);
    CHECK_EQ(s.crtc[0x03], 0x83);               /* (the blank's end 99: 03h, the compatibility bit) */
    CHECK_EQ(s.crtc[0x04], 0x53);               /* (the sync at 656: character 82, + 1, as the FX 5200's BIOS: 53h) */
    CHECK_EQ(s.crtc[0x05], 0x9F);               /* (the blank's end's bit 5; the sync's end 95 & 1Fh: the BIOS's 9Fh) */
    CHECK_EQ(s.crtc[0x06], 0x0B);               /* (525 - 2 = 20Bh) */
    CHECK_EQ(s.crtc[0x07], 0x3E);
    CHECK_EQ(s.crtc[0x09], 0x40);
    CHECK_EQ(s.crtc[0x10], 0xEA);               /* (line 490: the BIOS's EAh) */
    CHECK_EQ(s.crtc[0x11], 0x2C);               /* (the sync's end 492 & 0Fh, the vertical interrupt off) */
    CHECK_EQ(s.crtc[0x12], 0xDF);
    CHECK_EQ(s.crtc[0x13], 0x50);
    CHECK_EQ(s.crtc[0x15], 0xDF);
    CHECK_EQ(s.crtc[0x16], 0x0C);               /* (524 & FFh) */
    CHECK_EQ(s.crtc[0x18], 0xFF);
    CHECK_EQ(s.cr19, 0x00);
    CHECK_EQ(s.cr1a, 0x04);                     /* (below 1280 across) */
    CHECK_EQ(s.cr25, 0x10);                     /* (the blank's end 63h: bit 6) */
    CHECK_EQ(s.cr2d, 0x00);
    CHECK_EQ(s.misc, 0xE3);                     /* (both syncs negative, as mode 12h) */
    CHECK_EQ(s.dblscan, 0);
    CHECK_EQ(s.vclk_khz, 25175u);
    CHECK_EQ(s.pitch_bytes, 640u);
}

static void test_1600_16(void)
{
    struct hal_timing t = T(162000, 1600, 64, 192, 304, 1200, 1, 3, 46, HAL_T_HPOS | HAL_T_VPOS);
    struct tnt2_crtc_set s;
    CHECK_EQ(tnt2_crtc_compute(&t, 16, 1600, 1, 4, &s), 0);
    CHECK_EQ(s.crtc[0x00], 0x09);               /* (270 - 5 = 109h: bit 8 in CR2D) */
    CHECK_EQ(s.crtc[0x01], 0xC7);
    CHECK_EQ(s.crtc[0x03], 0x8D);               /* (the blank's end 269 = 10Dh) */
    CHECK_EQ(s.crtc[0x04], 0xD1);
    CHECK_EQ(s.crtc[0x05], 0x09);               /* (the sync's end 233) */
    CHECK_EQ(s.crtc[0x06], 0xE0);               /* (1250 - 2 = 4E0h: bit 10 in CR25) */
    CHECK_EQ(s.crtc[0x07], 0x10);
    CHECK_EQ(s.crtc[0x13], 0x90);               /* (3200 bytes: 400 = 190h, bit 8 in CR19 <5>) */
    CHECK_EQ(s.cr19, 0x20);
    CHECK_EQ(s.cr1a, 0x00);
    CHECK_EQ(s.cr25, 0x0F);
    CHECK_EQ(s.cr2d, 0x01);
    CHECK_EQ(s.misc, 0x23);
    CHECK_EQ(s.vclk_khz, 162000u);
}

static void test_quarter(void)
{
    struct hal_timing t = T(108000, 1280, 48, 112, 248, 1024, 1, 3, 38, HAL_T_HPOS | HAL_T_VPOS);
    struct tnt2_crtc_set s;
    CHECK_EQ(tnt2_crtc_compute(&t, 16, 640, 2, 4, &s), 0);
    CHECK_EQ(s.crtc[0x01], 0x4F);               /* (640 across) */
    CHECK_EQ(s.crtc[0x00], 0x65);               /* (844 pixels: 106 characters as rounded, - 5) */
    CHECK_EQ(s.crtc[0x09] & 0x80, 0x80);        /* (double scan) */
    CHECK_EQ(s.crtc[0x12], 0xFF);               /* (1024 lines on the screen: the counters count lines) */
    CHECK_EQ(s.dblscan, 1);
    CHECK_EQ(s.vclk_khz, 54255u);               /* (108 MHz x 848 / 1688: the line rate kept) */
    CHECK_EQ(s.pitch_bytes, 1280u);
}

static void test_nv34_tall(void)
{
    /* (a 2048-line timing: beyond arch 4's 11 bits, the NV34's CR41) */
    struct hal_timing t = T(268000, 1536, 48, 32, 80, 2048, 3, 6, 47, HAL_T_HPOS);
    struct tnt2_crtc_set s;
    CHECK_EQ(tnt2_crtc_compute(&t, 32, 1536, 1, 4, &s), -1);
    CHECK_EQ(tnt2_crtc_compute(&t, 32, 1536, 1, 30, &s), 0);
    CHECK_EQ(s.crtc[0x06], 0x36);               /* (2104 - 2 = 836h) */
    CHECK_EQ(s.cr41, 0x11);                     /* (bit 11: the total's 836h <0>, the sync's 802h <4>) */
}

static void test_centred(void)
{
    /* (1024x768 in 1920x1080's timing, M9: a blank of 147 characters ends after 127, the sync within it) */
    struct hal_timing t = T(148500, 1024, 536, 44, 596, 768, 160, 5, 192, HAL_T_HPOS | HAL_T_VPOS);
    struct tnt2_crtc_set s;
    CHECK_EQ(tnt2_crtc_compute(&t, 16, 1024, 1, 4, &s), 0);
    CHECK_EQ(s.crtc[0x02], 0x7F);               /* (the blank from 127) */
    CHECK_EQ(s.crtc[0x03] & 0x1F, (127 + 127) & 0x1F);
    CHECK_EQ(s.vclk_khz, 148500u);
    /* (a sync past the clamped blank's end: refused) */
    t = T(148500, 1024, 1000, 44, 132, 768, 160, 5, 192, 0);
    CHECK_EQ(tnt2_crtc_compute(&t, 16, 1024, 1, 4, &s), -1);
}

static void test_limits(void)
{
    struct tnt2_crtc_set s;
    struct hal_timing t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    CHECK_EQ(tnt2_crtc_compute(&t, 8, 640, 1, 10, &s), -1);    /* (the NV11: refused) */
    CHECK_EQ(tnt2_crtc_compute(&t, 24, 640, 1, 4, &s), -1);
    CHECK_EQ(tnt2_crtc_compute(&t, 8, 642, 1, 4, &s), -1);     /* (the row not in 8 bytes) */
    CHECK_EQ(tnt2_crtc_compute(&t, 32, 4096, 1, 4, &s), -1);   /* (16384 bytes: past CR19's 11 bits) */
    CHECK_EQ(tnt2_crtc_compute(&t, 8, 640, 3, 4, &s), -1);
    t.flags = HAL_T_INTERLACE;
    CHECK_EQ(tnt2_crtc_compute(&t, 8, 640, 1, 4, &s), -1);
    t = T(25175, 640, 16, 256, 48, 480, 10, 2, 33, 0);          /* (a sync of 32 characters) */
    CHECK_EQ(tnt2_crtc_compute(&t, 8, 640, 1, 4, &s), -1);
    t = T(25175, 640, 16, 96, 48, 480, 10, 16, 33, 0);          /* (a vertical sync of 16 lines) */
    CHECK_EQ(tnt2_crtc_compute(&t, 8, 640, 1, 4, &s), -1);
    t = T(25175, 640, 0, 96, 48, 480, 10, 2, 33, 0);            /* (the sync at the display's end) */
    CHECK_EQ(tnt2_crtc_compute(&t, 8, 640, 1, 4, &s), -1);
}

/* (the best error of every M, N, P: scratch Python, CalcVClock's ranges) */
static void pll_case(uint32_t khz, uint32_t ref, int ok, uint32_t best_err)
{
    struct tnt2_pll p;
    uint32_t lo = ref == 13500 ? 7 : 8, err;
    memset(&p, 0, sizeof p);
    CHECK_EQ(tnt2_vpll_compute(khz, ref, &p), ok ? 0 : -1);
    if (!ok)
        return;
    CHECK(p.m >= lo && p.m <= lo + 6);
    CHECK(p.p <= 4);
    CHECK(((uint32_t)khz << p.p) >= 128000u && ((uint32_t)khz << p.p) <= 350000u);
    CHECK_EQ(p.khz, (ref * p.n / p.m) >> p.p);
    CHECK_EQ(tnt2_pll_khz((uint32_t)p.p << 16 | (uint32_t)p.n << 8 | p.m, ref), p.khz);
    err = p.khz > khz ? p.khz - khz : khz - p.khz;
    CHECK_EQ(err, best_err);
}

static void test_pll(void)
{
    pll_case(25175, 14318, 1, 9);
    pll_case(25175, 13500, 1, 4);
    pll_case(162000, 27000, 1, 0);
    pll_case(108000, 14318, 1, 19);
    pll_case(53744, 14318, 1, 52);
    pll_case(8000, 14318, 1, 11);
    pll_case(300000, 14318, 1, 516);
    pll_case(148500, 27000, 1, 0);
    pll_case(7000, 14318, 0, 0);                /* (no VCO in range: 7 MHz x 16 is 112) */
    /* (bench G's NV34: NVPLL 00012502 from its 27 MHz crystal, its core's 250 MHz) */
    CHECK_EQ(tnt2_pll_khz(0x00012502u, 27000), 249750u);
    CHECK_EQ(tnt2_pll_khz(0, 27000), 0u);
}

static void arb_case(uint32_t pclk, uint32_t mclk, uint32_t nvclk, unsigned width, unsigned cas, unsigned miss,
                     unsigned bpp, int ok, unsigned lwm)
{
    struct tnt2_mem m;
    struct tnt2_arb a;
    memset(&m, 0, sizeof m);
    m.ref_khz = 14318, m.mclk_khz = mclk, m.nvclk_khz = nvclk, m.width = width, m.cas = cas, m.page_miss = miss;
    CHECK_EQ(tnt2_arb_compute(4, pclk, bpp, &m, &a), ok ? 0 : -1);
    if (ok) {
        CHECK_EQ(a.burst, 3);
        CHECK_EQ(a.lwm, lwm);
    }
}

static void test_arb(void)
{
    struct tnt2_arb a;
    arb_case(25175, 150000, 125000, 128, 3, 3, 8, 1, 48);
    arb_case(162000, 150000, 125000, 128, 3, 3, 16, 1, 48);
    arb_case(229500, 150000, 125000, 128, 3, 3, 32, 1, 48);
    arb_case(300000, 100000, 90000, 64, 3, 4, 32, 1, 63);
    arb_case(330000, 100000, 90000, 64, 3, 4, 32, 0, 0);
    arb_case(350000, 100000, 90000, 64, 3, 4, 32, 0, 0);
    CHECK_EQ(tnt2_arb_compute(30, 350000, 32, NULL, &a), 0);
    CHECK_EQ(a.burst, 4);
    CHECK_EQ(a.lwm, 0xC0);
    CHECK_EQ(a.lwm_hi, 0);
    CHECK_EQ(tnt2_arb_compute(10, 100000, 16, NULL, &a), -1);
    CHECK_EQ(tnt2_vclk_max(4, 0x0020), 250000u);
    CHECK_EQ(tnt2_vclk_max(4, 0x0028), 300000u);
    CHECK_EQ(tnt2_vclk_max(30, 0x0322), 350000u);
    CHECK_EQ(tnt2_vclk_max(10, 0x0113), 0u);
}

static void test_mem_read(void)
{
    struct tnt2_mem m;
    nr32 = 0;
    *r32(0x101000) = 0x00400050;                /* (14.318 MHz, 128 bits; <22>: arch 30's 27 MHz) */
    *r32(0x100204) = 0x80000043;                /* (CAS 3, a page miss 4 + 1) */
    *r32(0x680504) = 0x00012502;
    *r32(0x680500) = 0x00000f01;
    CHECK_EQ(tnt2_mem_read(NULL, 4, &m), 0);
    CHECK_EQ(m.ref_khz, 14318u);
    CHECK_EQ(m.width, 128u);
    CHECK_EQ(m.cas, 3u);
    CHECK_EQ(m.page_miss, 5u);
    CHECK_EQ(m.mclk_khz, (14318u * 37u / 2u) >> 1);
    CHECK_EQ(tnt2_mem_read(NULL, 30, &m), 0);
    CHECK_EQ(m.ref_khz, 27000u);
    CHECK_EQ(m.nvclk_khz, 405000u);
    CHECK_EQ(tnt2_mem_read(NULL, 10, &m), -1);
}

static void test_write(void)
{
    struct hal_timing t = T(108000, 1280, 48, 112, 248, 1024, 1, 3, 38, HAL_T_HPOS | HAL_T_VPOS);
    struct tnt2_crtc_set s;
    struct tnt2_pll p;
    struct tnt2_arb a = { 4, 0xC0, 0 };
    int i;
    memset(cr, 0, sizeof cr), memset(sr, 0, sizeof sr), nr32 = 0;
    cr[0x11] = 0x8E;                            /* (protected, as a BIOS leaves it) */
    cr[0x14] = 0x40, cr[0x17] = 0xE3;           /* (the BIOS's addressing: kept) */
    cr[0x1C] = 0x3C, cr[0x31] = 0x41;
    sr[0x01] = 0x01;
    misc = 0x2F;                                /* (the BIOS's clock select 3: kept) */
    *r32(0x68050C) = 0x20000800;                /* (the other head's VPLL selected: kept) */
    *r32(0x600810) = 0x02000100;
    *r32(0x600800) = 0x1000;
    CHECK_EQ(tnt2_crtc_compute(&t, 16, 640, 2, 30, &s), 0);
    CHECK_EQ(tnt2_vpll_compute(s.vclk_khz, 27000, &p), 0);
    crtc_writes = 0;
    CHECK_EQ(tnt2_mode_write(NULL, 30, &s, &p, &a), 0);
    for (i = 0; i <= 0x18; i++)
        if (i != 0x0A && i != 0x0B && i != 0x0C && i != 0x0D && i != 0x0E && i != 0x0F && i != 0x14 && i != 0x17)
            CHECK_EQ(cr[i], s.crtc[i]);
    CHECK_EQ(cr[0x14], 0x40);
    CHECK_EQ(cr[0x17], 0xE3);
    CHECK_EQ(cr[0x1F], 0x57);
    CHECK_EQ(cr[0x1B], 4);
    CHECK_EQ(cr[0x20], 0xC0);
    CHECK_EQ(cr[0x47], 0);
    CHECK_EQ(cr[0x1C], 0x1C);                   /* (<5> cleared, the rest kept) */
    CHECK_EQ(cr[0x19], s.cr19);
    CHECK_EQ(cr[0x1A], s.cr1a);
    CHECK_EQ(cr[0x25], s.cr25);
    CHECK_EQ(cr[0x2D], s.cr2d);
    CHECK_EQ(cr[0x41], s.cr41);
    CHECK_EQ(cr[0x39], 0xFF);
    CHECK_EQ(cr[0x31], 0x43);                   /* (the cursor's double scan) */
    CHECK_EQ(misc, 0x2F);                       /* (23h, both syncs positive, the BIOS's clock select) */
    CHECK_EQ(sr[0x01], 0x01);                   /* (the screen on again) */
    CHECK_EQ(*r32(0x68050C), 0x30000F00u);
    CHECK_EQ(*r32(0x680508), (uint32_t)p.p << 16 | (uint32_t)p.n << 8 | p.m);
    CHECK(pll_order_ok);
    CHECK_EQ(*r32(0x600810), 0x02000110u);
    CHECK_EQ(*r32(0x600830), 1021u);
    CHECK_EQ(*r32(0x600834), 1023u);
    CHECK_EQ(*r32(0x600820), 1280u);
    CHECK_EQ(*r32(0x602820), 1280u);
    CHECK_EQ(*r32(0x600800), 0u);
    /* (arch 4: no CR41, CR47 or PCRTC's arch-30 registers) */
    nr32 = 0, cr[0x41] = 0x99, cr[0x47] = 0x99;
    *r32(0x68050C) = 0;
    CHECK_EQ(tnt2_crtc_compute(&t, 16, 640, 1, 4, &s), 0);
    CHECK_EQ(tnt2_mode_write(NULL, 4, &s, &p, &a), 0);
    CHECK_EQ(cr[0x41], 0x99);
    CHECK_EQ(cr[0x47], 0x99);
    CHECK_EQ(*r32(0x68050C), 0x10000700u);
    CHECK_EQ(cr[0x31], 0x41);                   /* (no double scan) */
    CHECK_EQ(tnt2_mode_write(NULL, 10, &s, &p, &a), -1);
    (void)cr11_last;
}

int unit_main(void)
{
    test_640();
    test_1600_16();
    test_quarter();
    test_nv34_tall();
    test_centred();
    test_limits();
    test_pll();
    test_arb();
    test_mem_read();
    test_write();
    return 0;
}
