/* The Radeon mode setter (hal/src/radeon/mode.c; GLOS's display modes M8): CRTC 1's registers for DMT's 640x480,
 * a total not in 8s (HTOTAL_CNTL), 1280x1024's quarter (half across, double scan), the limits; a video BIOS's PLL
 * table; the PPLL against a search of every post divider (scratch Python); GRPH_BUFFER_CNTL against a port of
 * Linux's r100_bandwidth_update with drm_fixed.h's arithmetic (scratch Python: an RV200 at 8, 16 and 32 bits, an
 * RV100, an R100); the writes to a card of registers (the PLL behind its index, its atomic update). */
#include "unit.h"

#define RADEON_MODE_IO
#include <stdint.h>

/* A card: 64 KB of registers, the PLL's 64 behind CLOCK_CNTL_INDEX/_DATA, PPLL_REF_DIV's update bit clearing itself
   two reads after it is written. */
static uint32_t mm[0x4000], pll[64], idx;
static int update_reads, div3_written_safely, div3_writes;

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
            return;                             /* (PLL_WR_EN clear: no write) */
        if (i == 0x07) {
            div3_writes++;
            div3_written_safely = (pll[2] & 1u) && (pll[8] & 3u) == 0 && (idx & 0x300) == 0x300;
        }
        if (i == 0x03 && (v & (1u << 15)) && !(pll[3] & (1u << 15)))
            update_reads = 2;
        pll[i] = v;
        return;
    }
    mm[off / 4] = v;
}


static void wr8(volatile uint8_t *r, uint32_t off, uint8_t v)
{
    if (off == 0x08)
        idx = (idx & ~0xFFu) | v;
    else
        wr32(r, off & ~3u, (rd32(r, off & ~3u) & ~(0xFFu << (off & 3) * 8)) | (uint32_t)v << (off & 3) * 8);
}

static uint32_t waited;
static void delay(uint32_t us) { waited += us; }

#include "../../hal/src/radeon/mode.c"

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
    struct radeon_crtc_set s;
    struct hal_timing t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    CHECK_EQ(radeon_crtc_compute(&t, 8, 640, 1, &s), 0);
    CHECK_EQ(s.h_total_disp, 0x004F0063u);     /* (100 - 1; 80 - 1) */
    CHECK_EQ(s.h_sync_strt_wid, 0x008C0288u);  /* (656 - 8, 12 characters, negative) */
    CHECK_EQ(s.v_total_disp, 0x01DF020Cu);
    CHECK_EQ(s.v_sync_strt_wid, 0x008201E9u);  /* (490 - 1, 2 lines, negative) */
    CHECK_EQ(s.pitch, 0x00500050u);
    CHECK_EQ(s.htotal_cntl, 0);
    CHECK_EQ(s.dblscan, 0);
    CHECK_EQ(s.pclk_khz, 25175u);
    CHECK_EQ(s.h_display, 640);
    /* (a total of 1798: 224 characters and 6 pixels) */
    t = T(85500, 1360, 64, 112, 262, 768, 3, 6, 24, HAL_T_HPOS | HAL_T_VPOS);
    CHECK_EQ(radeon_crtc_compute(&t, 16, 1360, 1, &s), 0);
    CHECK_EQ(s.h_total_disp, 0x00A900DFu);
    CHECK_EQ(s.htotal_cntl, 6);
    CHECK_EQ(s.h_sync_strt_wid, 0x000E0588u);
    CHECK_EQ(s.v_total_disp, 0x02FF0320u);
    CHECK_EQ(s.v_sync_strt_wid, 0x00060302u);
    /* (1280x1024's quarter: 640 across of 844 at half the clock, its lines twice) */
    t = T(108000, 1280, 48, 112, 248, 1024, 1, 3, 38, HAL_T_HPOS | HAL_T_VPOS);
    CHECK_EQ(radeon_crtc_compute(&t, 32, 640, 2, &s), 0);
    CHECK_EQ(s.h_total_disp, 0x004F0068u);
    CHECK_EQ(s.htotal_cntl, 4);
    CHECK_EQ(s.h_sync_strt_wid, 0x00070290u);
    CHECK_EQ(s.v_total_disp, 0x03FF0429u);
    CHECK_EQ(s.v_sync_strt_wid, 0x00030400u);
    CHECK_EQ(s.pclk_khz, 54000u);
    CHECK_EQ(s.dblscan, 1);
    CHECK_EQ(s.pitch, 0x00500050u);
}

static void test_limits(void)
{
    struct radeon_crtc_set s;
    struct hal_timing t = T(85500, 1366, 70, 143, 213, 768, 3, 3, 24, 0);
    CHECK_EQ(radeon_crtc_compute(&t, 16, 1376, 1, &s), 0);    /* (1366 across: shown as 1368, bench B 2026-12-02) */
    CHECK_EQ(s.h_total_disp >> 16, 1368u / 8 - 1);
    CHECK_EQ(s.h_display, 1368);
    t = T(108000, 1280, 49, 112, 247, 1024, 1, 3, 38, 0);
    CHECK_EQ(radeon_crtc_compute(&t, 16, 640, 2, &s), -1);    /* (a porch the half clock can't halve) */
    t = T(25175, 640, 16, 512, 48, 480, 10, 2, 33, 0);
    CHECK_EQ(radeon_crtc_compute(&t, 8, 640, 1, &s), -1);     /* (a sync of 64 characters) */
    t = T(25175, 640, 16, 96, 48, 480, 10, 32, 33, 0);
    CHECK_EQ(radeon_crtc_compute(&t, 8, 640, 1, &s), -1);     /* (a vertical sync of 32 lines) */
    t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, HAL_T_INTERLACE);
    CHECK_EQ(radeon_crtc_compute(&t, 8, 640, 1, &s), -1);
    t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    CHECK_EQ(radeon_crtc_compute(&t, 8, 644, 1, &s), -1);     /* (a pitch not in 8 pixels) */
    CHECK_EQ(radeon_crtc_compute(&t, 24, 640, 1, &s), -1);
    CHECK_EQ(radeon_crtc_compute(&t, 8, 640, 3, &s), -1);
}

static void test_bios(void)
{
    static uint8_t rom[0x400];
    struct radeon_pll_info pi;
    memset(rom, 0, sizeof rom);
    rom[0] = 0x55, rom[1] = 0xAA;
    rom[0x48] = 0x00, rom[0x49] = 0x01;         /* (the header at 100h) */
    rom[0x130] = 0x00, rom[0x131] = 0x02;       /* (its PLL table at 200h) */
    rom[0x208] = 0xD8, rom[0x209] = 0x59;       /* (memory 230 MHz: 59D8h = 23000) */
    rom[0x20A] = 0x78, rom[0x20B] = 0x69;       /* (engine 270 MHz) */
    rom[0x20E] = 0x8C, rom[0x20F] = 0x0A;       /* (27 MHz: 0A8Ch = 2700) */
    rom[0x210] = 12;
    rom[0x212] = 0xE0, rom[0x213] = 0x2E;       /* (120 MHz) */
    rom[0x216] = 0xB8, rom[0x217] = 0x88;       /* (350 MHz) */
    CHECK_EQ(radeon_bios_pll(rom, sizeof rom, &pi), 0);
    CHECK_EQ(pi.ref_10khz, 2700u);
    CHECK_EQ(pi.ref_div, 12u);
    CHECK_EQ(pi.out_min, 12000u);
    CHECK_EQ(pi.out_max, 35000u);
    CHECK_EQ(pi.sclk, 27000u);
    CHECK_EQ(pi.mclk, 23000u);
    rom[0x208] = rom[0x209] = 0;                /* (no memory clock said: 200 MHz) */
    CHECK_EQ(radeon_bios_pll(rom, sizeof rom, &pi), 0);
    CHECK_EQ(pi.mclk, 20000u);
    rom[1] = 0;
    CHECK_EQ(radeon_bios_pll(rom, sizeof rom, &pi), -1);
}

static void pll_case(uint32_t khz, int ok, uint32_t fb, unsigned post, unsigned code, uint32_t got)
{
    struct radeon_pll_info pi = { 2700, 12, 12000, 35000, 27000, 23000 };
    struct radeon_ppll p;
    memset(&p, 0, sizeof p);
    CHECK_EQ(radeon_ppll_compute(khz, &pi, &p), ok ? 0 : -1);
    if (!ok)
        return;
    CHECK_EQ(p.ref_div, 12);
    CHECK_EQ(p.fb_div, fb);
    CHECK_EQ(p.post_div, post);
    CHECK_EQ(p.post_code, code);
    CHECK_EQ(p.khz, got);
}

static void test_pll(void)
{
    pll_case(25175, 1, 67, 6, 6, 25125);
    pll_case(162000, 1, 72, 1, 0, 162000);
    pll_case(54000, 1, 96, 4, 2, 54000);
    pll_case(108000, 1, 96, 2, 1, 108000);
    pll_case(350000, 1, 156, 1, 0, 351000);
    pll_case(10000, 1, 71, 16, 5, 9984);
    pll_case(5000, 0, 0, 0, 0, 0);              /* (5 MHz: the VCO below 120 at every divider) */
}

static void bw_case(uint32_t sclk, uint32_t mclk, unsigned width, unsigned ddr, unsigned rv100, unsigned small,
                    uint32_t mtc, uint32_t sdram, uint32_t pclk, unsigned hd, unsigned pb, uint32_t old, int ok,
                    uint32_t want)
{
    struct radeon_mem m;
    uint32_t v = 0;
    memset(&m, 0, sizeof m);
    m.sclk = sclk, m.mclk = mclk, m.width = width, m.ddr = ddr, m.rv100 = rv100, m.small_fifo = small;
    m.timing_cntl = mtc, m.sdram_mode = sdram;
    CHECK_EQ(radeon_bw_compute(&m, pclk, hd, pb, old, &v), ok ? 0 : -1);
    if (ok)
        CHECK_EQ(v, want);
}

static void test_bw(void)
{
    bw_case(27000, 23000, 128, 1, 0, 1, 0x2222, 0x00300000, 25175, 640, 1, 0x20117C7C, 1, 0x20012828u);
    bw_case(27000, 23000, 128, 1, 0, 1, 0x2222, 0x00300000, 162000, 1600, 2, 0x20117C7C, 1, 0x20095C5Cu);
    bw_case(27000, 23000, 128, 1, 0, 1, 0x2222, 0x00300000, 229500, 1920, 4, 0x20117C7C, 1, 0x201B5C5Cu);
    bw_case(16600, 16600, 64, 0, 1, 1, 0x25, 0x00600000, 108000, 1280, 4, 0, 1, 0x20135C5Cu);
    bw_case(20000, 18300, 64, 1, 0, 0, 0x3121, 0x00200000, 135000, 1280, 2, 0x80000000u, 1, 0x20097C7Cu);
    bw_case(20000, 5000, 32, 0, 0, 0, 0x3121, 0, 350000, 2048, 4, 0, 0, 0);    /* (beyond the memory) */
}

static void test_write(void)
{
    struct hal_timing t = T(108000, 1280, 48, 112, 248, 1024, 1, 3, 38, HAL_T_HPOS | HAL_T_VPOS);
    struct radeon_pll_info pi = { 2700, 12, 12000, 35000, 27000, 23000 };
    struct radeon_crtc_set s;
    struct radeon_ppll p;
    memset(mm, 0, sizeof mm), memset(pll, 0, sizeof pll), idx = 0;
    mm[0x50 / 4] = 0x03000200u | 2u;            /* (the BIOS's: EXT_DISP_EN, EN, 8 bits; interlace to go) */
    mm[0x224 / 4] = 0x1000;
    pll[2] = 0x0000B8C0u;                       /* (PPLL_CNTL: gain 7, bits of its own beside those set here) */
    pll[3] = 0x00000005u;
    pll[7] = 0x0003FFFFu;
    pll[8] = 0x0000C003u;
    CHECK_EQ(radeon_crtc_compute(&t, 32, 640, 2, &s), 0);
    CHECK_EQ(radeon_ppll_compute(s.pclk_khz, &pi, &p), 0);
    waited = 0;
    CHECK_EQ(radeon_mode_write(NULL, F_PLL_DUMMYREADS, &s, &p, 0x20135C5Cu, delay), 0);
    CHECK_EQ(mm[0x200 / 4], s.h_total_disp);
    CHECK_EQ(mm[0x204 / 4], s.h_sync_strt_wid);
    CHECK_EQ(mm[0x208 / 4], s.v_total_disp);
    CHECK_EQ(mm[0x20C / 4], s.v_sync_strt_wid);
    CHECK_EQ(mm[0x224 / 4], 0u);
    CHECK_EQ(mm[0x22C / 4], s.pitch);
    CHECK_EQ(mm[0x50 / 4], 0x03000201u);        /* (double scan on, interlace off, requests on) */
    CHECK_EQ(mm[0x2F0 / 4], 0x20135C5Cu);
    CHECK_EQ(pll[3] & 0x83FFu, 12u);            /* (the reference divider; the update taken) */
    CHECK_EQ(pll[7], (0x0003FFFFu & ~0x707FFu) | (uint32_t)p.post_code << 16 | p.fb_div);
    CHECK_EQ(pll[9], s.htotal_cntl);
    CHECK_EQ(pll[2] & 0x30003u, 0u);            /* (out of reset and sleep, no atomic updates) */
    CHECK_EQ(pll[2] & (7u << 11), 4u << 11);    /* (the gain for a VCO of 180-300 MHz: 54 MHz x 4) */
    CHECK_EQ(pll[2] & 0x80C0u, 0x80C0u);        /* (its other bits kept) */
    CHECK_EQ(pll[8], 0x0000C003u);              /* (the PPLL's clock for the pixels again) */
    CHECK_EQ(idx & 0x300u, 0x300u);             /* (PPLL_DIV_3 selected) */
    CHECK_EQ(div3_writes, 2);
    CHECK(div3_written_safely);                 /* (the CPU's clock and the reset while the dividers changed) */
    CHECK(waited >= 50000u);
    radeon_pll_write(NULL, F_PLL_DUMMYREADS, 0x09, 0, delay);
    CHECK_EQ(pll[9], 0u);
    CHECK_EQ(radeon_pll_read(NULL, F_PLL_DUMMYREADS, 0x07, delay), pll[7]);
    /* (the DVI's side: nothing with the flat panel off; with it on, its copies of the timing, no scaling, the
       TMDS PLL's low setting below the RV200's 150 MHz) */
    mm[0x284 / 4] = 0, mm[0x250 / 4] = 0x1234;
    CHECK_EQ(radeon_fp_write(NULL, &s, 15000), 0);
    CHECK_EQ(mm[0x250 / 4], 0x1234u);
    mm[0x284 / 4] = 0x5, mm[0x28C / 4] = 0x8123FFFFu, mm[0x290 / 4] = 0xF1FFFFFFu;
    CHECK_EQ(radeon_fp_write(NULL, &s, 15000), 1);
    CHECK_EQ(mm[0x250 / 4], s.h_total_disp);
    CHECK_EQ(mm[0x254 / 4], s.v_total_disp);
    CHECK_EQ(mm[0x2C4 / 4], s.h_sync_strt_wid);
    CHECK_EQ(mm[0x2C8 / 4], s.v_sync_strt_wid);
    CHECK_EQ(mm[0x28C / 4], 0x80000000u | (640u / 8 - 1) << 16);
    CHECK_EQ(mm[0x290 / 4], 0xF1000000u | (1024u - 1) << 12);
    CHECK_EQ(mm[0x2A8 / 4], 0xA1Bu);
    /* (an update never taken: -1, the rest written all the same) */
    update_reads = 0;
    pll[3] = 1u << 15;
    CHECK_EQ(radeon_mode_write(NULL, 0, &s, &p, 0, delay), -1);
}

int unit_main(void)
{
    test_crtc();
    test_limits();
    test_bios();
    test_pll();
    test_bw();
    test_write();
    return 0;
}
