/* The Rage 128 mode setter (hal/src/r128/mode.c; GLOS's display modes M8): CRTC 1 for DMT's 640x480 at 8 and 32
 * bits (the sync fudge by depth), a quarter, the limits; the PPLL against a search of its seven post dividers; the
 * RAM table by MEM_CNTL and chip; the DDA against a port of R128InitDDARegisters (scratch Python: 640x480 to
 * 2048x1536-class clocks, one beyond the memory); the writes to a card whose PLL sits behind its index. */
#include "unit.h"

#define R128_MODE_IO
#include <stdint.h>

static uint32_t mm[0x1000], pll[64], idx;
static int update_reads;

static uint32_t rd32(volatile uint8_t *r, uint32_t off)
{
    (void)r;
    if (off == 0x08)
        return idx;
    if (off == 0x0C) {
        uint32_t i = idx & 0x3F, v = pll[i];
        if (i == 0x03 && update_reads && !--update_reads)
            pll[3] &= ~(1u << 15);
        return v;
    }
    return mm[off / 4];
}

static void wr32(volatile uint8_t *r, uint32_t off, uint32_t v)
{
    (void)r;
    if (off == 0x08) {
        idx = v;
        return;
    }
    if (off == 0x0C) {
        uint32_t i = idx & 0x3F;
        if (!(idx & 0x80))
            return;
        if (i == 0x03 && (v & (1u << 15)) && !(pll[3] & (1u << 15)))
            update_reads = 2;
        pll[i] = v;
        return;
    }
    mm[off / 4] = v;
}

static void wr8(volatile uint8_t *r, uint32_t off, uint8_t v)
{
    (void)r;
    if (off == 0x08)
        idx = (idx & ~0xFFu) | v;
}

static uint32_t waited;
static void delay(uint32_t us) { waited += us; }

#include "../../hal/src/r128/mode.c"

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

static void test_crtc(void)
{
    struct r128_crtc_set s;
    struct hal_timing t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    CHECK_EQ(r128_crtc_compute(&t, 8, 640, 1, &s), 0);
    CHECK_EQ(s.h_total_disp, 0x004F0063u);
    CHECK_EQ(s.h_sync_strt_wid, 0x008C029Au);  /* (656 - 8 + 12h at 8 bits; 12 characters; negative) */
    CHECK_EQ(s.v_total_disp, 0x01DF020Cu);
    CHECK_EQ(s.v_sync_strt_wid, 0x008201E9u);
    CHECK_EQ(s.pitch, 80u);
    CHECK_EQ(s.pclk_khz, 25175u);
    CHECK_EQ(r128_crtc_compute(&t, 32, 640, 1, &s), 0);
    CHECK_EQ(s.h_sync_strt_wid & 0xFFF, 648u + 5u);
    CHECK_EQ(r128_crtc_compute(&t, 16, 640, 1, &s), 0);
    CHECK_EQ(s.h_sync_strt_wid & 0xFFF, 648u + 9u);
    /* (a total of 1798: 225 characters as rounded, the clock made 1800/1798 of t's) */
    t = T(85500, 1360, 64, 112, 262, 768, 3, 6, 24, HAL_T_HPOS | HAL_T_VPOS);
    CHECK_EQ(r128_crtc_compute(&t, 16, 1360, 1, &s), 0);
    CHECK_EQ(s.h_total_disp, 0x00A900E0u);
    CHECK_EQ(s.pclk_khz, 85595u);
    /* (1280x1024's quarter) */
    t = T(108000, 1280, 48, 112, 248, 1024, 1, 3, 38, HAL_T_HPOS | HAL_T_VPOS);
    CHECK_EQ(r128_crtc_compute(&t, 16, 640, 2, &s), 0);
    CHECK_EQ(s.h_total_disp, 0x004F0069u);      /* (844: 106 characters as rounded) */
    CHECK_EQ(s.dblscan, 1);
    CHECK_EQ(s.pclk_khz, 54255u);
    CHECK_EQ(s.v_total_disp, 0x03FF0429u);
}

static void test_limits(void)
{
    struct r128_crtc_set s;
    struct hal_timing t = T(85500, 1366, 70, 143, 213, 768, 3, 3, 24, 0);
    CHECK_EQ(r128_crtc_compute(&t, 16, 1376, 1, &s), 0);      /* (1366 shown as 1368) */
    CHECK_EQ(s.h_total_disp >> 16, 1368u / 8 - 1);
    t = T(25175, 640, 16, 512, 48, 480, 10, 2, 33, 0);
    CHECK_EQ(r128_crtc_compute(&t, 8, 640, 1, &s), -1);
    t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, HAL_T_INTERLACE);
    CHECK_EQ(r128_crtc_compute(&t, 8, 640, 1, &s), -1);
    t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    CHECK_EQ(r128_crtc_compute(&t, 8, 644, 1, &s), -1);
    CHECK_EQ(r128_crtc_compute(&t, 24, 640, 1, &s), -1);
}

static void pll_case(uint32_t khz, int ok, uint32_t fb, unsigned post, unsigned code, uint32_t got)
{
    struct radeon_pll_info pi = { 2950, 65, 12500, 25000, 0, 10300 };
    struct r128_ppll p;
    memset(&p, 0, sizeof p);
    CHECK_EQ(r128_ppll_compute(khz, &pi, &p), ok ? 0 : -1);
    if (!ok)
        return;
    CHECK_EQ(p.fb_div, fb);
    CHECK_EQ(p.post_div, post);
    CHECK_EQ(p.post_code, code);
    CHECK_EQ(p.khz, got);
}

static void test_pll(void)
{
    pll_case(25175, 1, 444, 8, 3, 25188);
    pll_case(65000, 1, 430, 3, 4, 65051);
    pll_case(108000, 1, 476, 2, 1, 108015);
    pll_case(162000, 1, 357, 1, 0, 162023);
    pll_case(10000, 0, 0, 0, 0, 0);             /* (no /16 on the Rage 128: 10 MHz has no VCO in range) */
}

static void dda_case(uint32_t xclk, uint32_t vclk, unsigned bpp, unsigned ram_i, int ok, uint32_t cfg, uint32_t onoff)
{
    static const uint32_t mc[4] = { 0, 0, 1, 2 };
    struct r128_ram ram;
    uint32_t a = 0, b = 0;
    r128_ram_of(mc[ram_i], ram_i == 0 ? 0x5446 : 0x5046, &ram);
    CHECK_EQ(r128_dda_compute(xclk, vclk, bpp, &ram, &a, &b), ok ? 0 : -1);
    if (ok) {
        CHECK_EQ(a, cfg);
        CHECK_EQ(b, onoff);
    }
}

static void test_dda(void)
{
    struct r128_ram r;
    dda_case(10300, 2518, 8, 1, 1, 0x0118020Cu, 0x03783950u);
    dda_case(10300, 6500, 16, 1, 1, 0x0115032Bu, 0x0EC058B4u);
    dda_case(10300, 10800, 32, 1, 1, 0x011401E8u, 0x19003560u);
    dda_case(14300, 15750, 32, 3, 1, 0x010401D1u, 0x118032DCu);
    dda_case(10300, 20250, 32, 1, 1, 0x01130209u, 0x300038FCu);
    dda_case(12500, 13500, 16, 0, 1, 0x010403B4u, 0x128067B0u);
    dda_case(10300, 25000, 32, 1, 0, 0, 0);     /* (beyond the memory) */
    r128_ram_of(0, 0x5046, &r);                 /* (the Pro PF: 64-bit SDR 1:1 by X.org's table) */
    CHECK_EQ(r.mb, 8u);
    CHECK_EQ(r.rloop, 17u);
    r128_ram_of(2, 0x5046, &r);
    CHECK_EQ(r.cl, 3u);
    CHECK_EQ(r.twr, 2u);
}

static void test_write(void)
{
    struct hal_timing t = T(108000, 1280, 48, 112, 248, 1024, 1, 3, 38, HAL_T_HPOS | HAL_T_VPOS);
    struct radeon_pll_info pi = { 2950, 65, 12500, 25000, 0, 10300 };
    struct r128_crtc_set s;
    struct r128_ppll p;
    memset(mm, 0, sizeof mm), memset(pll, 0, sizeof pll), idx = 0;
    mm[0x50 / 4] = 0x03000402u;
    mm[0x224 / 4] = 0x2000;
    pll[2] = 0x8000u;
    pll[7] = 0x0007FFFFu;
    pll[8] = 0x00000003u;
    pll[9] = 3;
    CHECK_EQ(r128_crtc_compute(&t, 16, 640, 2, &s), 0);
    CHECK_EQ(r128_ppll_compute(s.pclk_khz, &pi, &p), 0);
    waited = 0;
    CHECK_EQ(r128_mode_write(NULL, &s, &p, 0x0115032Bu, 0x0EC058B4u, delay), 0);
    CHECK_EQ(mm[0x2E0 / 4], 0x0115032Bu);
    CHECK_EQ(mm[0x2E4 / 4], 0x0EC058B4u);
    CHECK_EQ(mm[0x200 / 4], s.h_total_disp);
    CHECK_EQ(mm[0x204 / 4], s.h_sync_strt_wid);
    CHECK_EQ(mm[0x208 / 4], s.v_total_disp);
    CHECK_EQ(mm[0x20C / 4], s.v_sync_strt_wid);
    CHECK_EQ(mm[0x224 / 4], 0u);
    CHECK_EQ(mm[0x22C / 4], s.pitch);
    CHECK_EQ(mm[0x50 / 4], 0x03000401u);        /* (double scan on, interlace off, requests on) */
    CHECK_EQ(pll[3] & 0x83FFu, 65u);
    CHECK_EQ(pll[7], (0x0007FFFFu & ~0x707FFu) | (uint32_t)p.post_code << 16 | p.fb_div);
    CHECK_EQ(pll[9], 0u);
    CHECK_EQ(pll[2], 0x8000u);                  /* (out of reset; its other bit kept) */
    CHECK_EQ(pll[8], 3u);
    CHECK_EQ(idx & 0x300u, 0x300u);
    CHECK(waited >= 5000u);
}

int unit_main(void)
{
    test_crtc();
    test_limits();
    test_pll();
    test_dda();
    test_write();
    return 0;
}
