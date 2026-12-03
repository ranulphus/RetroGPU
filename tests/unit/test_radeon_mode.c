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

/* (m7-lvds) The T42's Mobility M7 (4C57): its video BIOS's LCD table and mode entries as `glos display regs` read
   them (2026-12-03, ~/bench-t42/m7-regs-text-20261203.txt): the header at 0110h, the table at F032h, "1024x768". */
static const uint8_t t42_lcd[96] = {
        0x04, 0x31, 0x30, 0x32, 0x34, 0x78, 0x37, 0x36, 0x38, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20,
        0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x00, 0x04, 0x00, 0x03, 0x05, 0x00, 0x06,
        0x06, 0x06, 0x00, 0x2c, 0x0a, 0x01, 0x23, 0xf4, 0x00, 0x00, 0x00, 0x00, 0xe8, 0x03, 0x06, 0x00,
        0x02, 0x3a, 0x00, 0x81, 0x22, 0x00, 0xff, 0xff, 0xa1, 0x00, 0x02, 0x00, 0x00, 0x21, 0x05, 0x00,
        0x92, 0xf0, 0xd1, 0xf0, 0x10, 0xf1, 0x4f, 0xf1, 0x8e, 0xf1, 0xcd, 0xf1, 0x0c, 0xf2, 0x4b, 0xf2,
        0x8a, 0xf2, 0xc9, 0xf2, 0x08, 0xf3, 0x47, 0xf3, 0x86, 0xf3, 0xc5, 0xf3, 0x04, 0xf4, 0x00, 0x00,
};
static const struct { uint16_t at; uint8_t b[32]; } t42_modes[] = {
    { 0xf092, {
        0x40, 0x01, 0x5e, 0x01, 0x01, 0xb1, 0xf0, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0x53, 0x30, 0x27, 0x30, 0x40, 0x00, 0x08, 0x25, 0x8b, 0x5d, 0x89, 0x31, 0x32, 0x66, 0x64,
    } },
    { 0xf0d1, {
        0x40, 0x01, 0x90, 0x01, 0x01, 0xf0, 0xf0, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0x53, 0x30, 0x27, 0x30, 0x40, 0x00, 0x08, 0x25, 0xc3, 0x8f, 0xc1, 0x4a, 0x32, 0x55, 0x64,
    } },
    { 0xf110, {
        0x40, 0x01, 0x90, 0x01, 0x02, 0x2f, 0xf1, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0xb0, 0x27, 0xb0, 0x56, 0x00, 0x11, 0x25, 0xc3, 0x8f, 0xc1, 0x49, 0x32, 0x55, 0x64,
    } },
    { 0xf14f, {
        0x40, 0x01, 0xe0, 0x01, 0x02, 0x6e, 0xf1, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0xb0, 0x27, 0xb0, 0x56, 0x00, 0x11, 0x25, 0x83, 0xdf, 0x81, 0x71, 0x32, 0x44, 0x64,
    } },
    { 0xf18e, {
        0x90, 0x01, 0x58, 0x02, 0x02, 0xad, 0xf1, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x9c, 0x31, 0x9c, 0x5b, 0x00, 0x11, 0x25, 0xa3, 0x57, 0xa2, 0xad, 0x32, 0x22, 0x64,
    } },
    { 0xf1cd, {
        0x00, 0x02, 0x80, 0x01, 0x02, 0xec, 0xf1, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x80, 0x3f, 0x80, 0x62, 0x00, 0x11, 0x25, 0x03, 0x7f, 0x01, 0x41, 0x32, 0x66, 0x64,
    } },
    { 0xf20c, {
        0x80, 0x02, 0x5e, 0x01, 0x03, 0x2b, 0xf2, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x60, 0x4f, 0x60, 0x6a, 0x00, 0x11, 0x25, 0x8b, 0x5d, 0x89, 0x30, 0x32, 0x66, 0x64,
    } },
    { 0xf24b, {
        0x80, 0x02, 0x90, 0x01, 0x03, 0x6a, 0xf2, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x60, 0x4f, 0x60, 0x6a, 0x00, 0x11, 0x25, 0xc3, 0x8f, 0xc1, 0x49, 0x32, 0x55, 0x64,
    } },
    { 0xf28a, {
        0x80, 0x02, 0xdb, 0x01, 0x01, 0xa9, 0xf2, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x60, 0x4f, 0x60, 0x6a, 0x00, 0x11, 0x25, 0x93, 0xda, 0x99, 0x6e, 0x32, 0x44, 0x64,
    } },
    { 0xf2c9, {
        0x80, 0x02, 0xe0, 0x01, 0x03, 0xe8, 0xf2, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x60, 0x4f, 0x60, 0x6a, 0x00, 0x11, 0x25, 0x83, 0xdf, 0x81, 0x71, 0x32, 0x44, 0x64,
    } },
    { 0xf308, {
        0xd0, 0x02, 0xe0, 0x01, 0x02, 0x27, 0xf3, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x4c, 0x59, 0x4c, 0x6f, 0x00, 0x11, 0x25, 0x83, 0xdf, 0x81, 0x71, 0x32, 0x44, 0x64,
    } },
    { 0xf347, {
        0xd0, 0x02, 0x40, 0x02, 0x02, 0x66, 0xf3, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x4c, 0x59, 0x4c, 0x6f, 0x00, 0x11, 0x25, 0x03, 0x3f, 0x02, 0xa1, 0x32, 0x33, 0x64,
    } },
    { 0xf386, {
        0x20, 0x03, 0x58, 0x02, 0x02, 0xa5, 0xf3, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x38, 0x63, 0x38, 0x74, 0x00, 0x11, 0x25, 0xa3, 0x57, 0xa2, 0xad, 0x32, 0x22, 0x64,
    } },
    { 0xf3c5, {
        0x50, 0x03, 0xe0, 0x01, 0x02, 0xe4, 0xf3, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x2c, 0x69, 0x2c, 0x77, 0x00, 0x11, 0x25, 0x83, 0xdf, 0x81, 0x71, 0x32, 0x44, 0x64,
    } },
    { 0xf404, {
        0x00, 0x04, 0x00, 0x03, 0x02, 0x00, 0x00, 0x00, 0x00, 0x64, 0x19, 0x64, 0x19, 0x00, 0x00, 0x00,
        0x00, 0xa7, 0x00, 0x7f, 0x00, 0x82, 0x00, 0x11, 0x25, 0x03, 0xff, 0x02, 0x01, 0x33, 0x00, 0x01,
    } },
};

static void test_lvds(void)
{
    static uint8_t rom[0x10000];
    struct hal_timing n, t;
    struct radeon_crtc_set s;
    uint32_t hs, vs, i;
    memset(rom, 0, sizeof rom);
    rom[0] = 0x55, rom[1] = 0xAA;
    rom[0x48] = 0x10, rom[0x49] = 0x01;
    rom[0x150] = 0x32, rom[0x151] = 0xF0;      /* (the header's +40h: the LCD table) */
    memcpy(rom + 0xF032, t42_lcd, sizeof t42_lcd);
    for (i = 0; i < sizeof t42_modes / sizeof t42_modes[0]; i++)
        memcpy(rom + t42_modes[i].at, t42_modes[i].b, 32);
    CHECK_EQ(radeon_bios_lcd(rom, sizeof rom, &n), 0);
    /* (VESA's 1024x768 at 60 but for the porches: 65 MHz, 1344x806, front 16 and 2, syncs 136 and 6) */
    CHECK_EQ(n.h_active, 1024);
    CHECK_EQ(n.v_active, 768);
    CHECK_EQ(n.pclk_khz, 65000u);
    CHECK_EQ(n.h_front, 16);
    CHECK_EQ(n.h_sync, 136);
    CHECK_EQ(n.h_back, 168);
    CHECK_EQ(n.v_front, 2);
    CHECK_EQ(n.v_sync, 6);
    CHECK_EQ(n.v_back, 30);
    CHECK_EQ(hal_timing_htotal(&n), 1344u);
    CHECK_EQ(hal_timing_vtotal(&n), 806u);
    rom[0x150] = 0, rom[0x151] = 0;            /* (no table: refused) */
    CHECK_EQ(radeon_bios_lcd(rom, sizeof rom, &t), -1);
    rom[0x150] = 0x32, rom[0x151] = 0xF0;
    rom[0xF032 + 0x19] = 0x00, rom[0xF032 + 0x1A] = 0x05;      /* (a panel of 1280 across: no entry of its size) */
    CHECK_EQ(radeon_bios_lcd(rom, sizeof rom, &t), -1);
    rom[0xF032 + 0x19] = 0x00, rom[0xF032 + 0x1A] = 0x04;

    /* A scaled mode: the picture's size within the panel's blanking and clock; none larger, none not in 8s. */
    CHECK_EQ(radeon_lvds_timing(&n, 640, 480, &t), 0);
    CHECK_EQ(t.h_active, 640);
    CHECK_EQ(t.v_active, 480);
    CHECK_EQ(t.pclk_khz, 65000u);
    CHECK_EQ(hal_timing_htotal(&t), 640u + 320u);
    CHECK_EQ(hal_timing_vtotal(&t), 480u + 38u);
    CHECK_EQ(radeon_lvds_timing(&n, 1032, 768, &t), -1);
    CHECK_EQ(radeon_lvds_timing(&n, 1024, 776, &t), -1);
    CHECK_EQ(radeon_lvds_timing(&n, 644, 480, &t), -1);
    CHECK_EQ(radeon_lvds_timing(&n, 1024, 768, &t), 0);
    CHECK_EQ(hal_timing_htotal(&t), 1344u);

    /* The stretch: the BIOS's 640x400 text (067F09FEh, 0E2FF855h as it left them) by X.org's ratios (2561, 2134);
       the panel's own size unstretched; the auto-ratio increment kept and counted. */
    radeon_lvds_stretch(&n, 640, 400, 0x067F09FEu, 0x0E2FF855u, &hs, &vs);
    CHECK_EQ(hs, 0x067F0A01u);
    CHECK_EQ(vs, 0x062FF856u);
    radeon_lvds_stretch(&n, 1024, 768, 0x067F09FEu, 0x0E2FF855u, &hs, &vs);
    CHECK_EQ(hs, 0x007F0000u);
    CHECK_EQ(vs, 0x002FF000u);
    radeon_lvds_stretch(&n, 800, 600, 0x80000000u, 0x80000000u, &hs, &vs);
    CHECK_EQ(hs, 0x867F0000u | ((801u * 4096u / 1024u + 1u) & 0xFFFFu));
    CHECK_EQ(vs, 0x862FF000u | (601u * 4096u / 768u + 1u));

    /* On the card: the panel the BIOS lit (LVDS_GEN_CNTL as the T42's) gets the stretch and the copies of CRTC 1's
       timing; LVDS_GEN_CNTL itself untouched; a card with no panel on, nothing written. */
    CHECK_EQ(radeon_lvds_timing(&n, 800, 600, &t), 0);
    CHECK_EQ(radeon_crtc_compute(&t, 16, 800, 1, &s), 0);
    memset(mm, 0, sizeof mm);
    mm[0x2D0 / 4] = 0x000DFFA1u, mm[0x28C / 4] = 0x067F09FEu, mm[0x290 / 4] = 0x0E2FF855u, mm[0x27C / 4] = 5;
    CHECK_EQ(radeon_lvds_write((volatile uint8_t *)mm, &n, &s), 1);
    CHECK_EQ(mm[0x2D0 / 4], 0x000DFFA1u);
    CHECK_EQ(mm[0x28C / 4], 0x067F0000u | (800u * 4096u / 1024u + 1u));
    CHECK_EQ(mm[0x290 / 4], 0x062FF000u | (600u * 4096u / 768u + 1u));
    CHECK_EQ(mm[0x250 / 4], s.h_total_disp);
    CHECK_EQ(mm[0x254 / 4], s.v_total_disp);
    CHECK_EQ(mm[0x2C4 / 4], s.h_sync_strt_wid);
    CHECK_EQ(mm[0x2C8 / 4], s.v_sync_strt_wid);
    CHECK_EQ(mm[0x27C / 4], 0u);
    CHECK_EQ(mm[0x278 / 4], 0u);
    CHECK_EQ(s.h_total_disp, (uint32_t)((1120u / 8u - 1u) | (800u / 8u - 1u) << 16));
    memset(mm, 0, sizeof mm);
    mm[0x28C / 4] = 0x067F09FEu;
    CHECK_EQ(radeon_lvds_write((volatile uint8_t *)mm, &n, &s), 0);
    CHECK_EQ(mm[0x28C / 4], 0x067F09FEu);

    /* The CRTC set with no PPLL: the PLL's registers as they were (the T42 BIOS's 65.25 MHz: 27 / 6 * 58 / 4). */
    memset(mm, 0, sizeof mm);
    memset(pll, 0, sizeof pll);
    pll[2] = 0xBC00u, pll[3] = 6, pll[7] = 0x0002003Au, pll[9] = 0x55u;
    CHECK_EQ(radeon_mode_write((volatile uint8_t *)mm, 8, &s, 0, 0x20065C5Cu, 0), 0);
    CHECK_EQ(mm[0x200 / 4], s.h_total_disp);
    CHECK_EQ(mm[0x2F0 / 4], 0x20065C5Cu);
    CHECK_EQ(pll[2], 0xBC00u);
    CHECK_EQ(pll[3], 6u);
    CHECK_EQ(pll[7], 0x0002003Au);
    CHECK_EQ(pll[9], 0x55u);
}

int unit_main(void)
{
    test_crtc();
    test_limits();
    test_bios();
    test_pll();
    test_bw();
    test_write();
    test_lvds();
    return 0;
}
