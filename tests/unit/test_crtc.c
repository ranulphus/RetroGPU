/* The Matrox mode setter's register values (hal/src/crtc.c; docs/matrox-modes.md; GLOS's display modes M3):
 * DMT's 640x480 at 60 Hz against VGA's own registers for it (mode 12h's CRTC7 3Eh, CRTC9 40h, CRTC10 EAh, the
 * vertical 525 lines, 800 pixels), CEA's 1920x1080 in Power Graphic mode's extensions at 32 bits, a 2x zoom (the
 * quarter mode 960x540 at the native timing), the specification's limits; the pixel PLL against the G400's 27 MHz
 * and 86Box's 14.318 MHz references (bench A's BIOS's 640x480: M=06 N=33h P=7, 25.07 MHz). */
#include "unit.h"
#include "mga/crtc.h"
#include "mga/hal.h"
#include "mga/sys.h"

mga_chip mga;
volatile uint8_t *mga_mmio, *mga_fb;
uint32_t sys_time_us(void) { return 0; }

/* A card of registers alone: the VGA window's indexed CRTC, CRTCEXT, SEQ, the DAC's indexed ones, MISC; the PLL
   locked at once; each write to set C noted with whether the pixel clock was stopped then. */
static uint8_t crtc[256], ext[256], seq[256], dac[256], misc, ci, ei, si, di;
static int pll_writes, pll_writes_stopped;

void mga_host_wr32(uint32_t off, uint32_t v) { (void)off, (void)v; }
uint32_t mga_host_rd32(uint32_t off) { (void)off; return 0; }

void mga_host_wr8(uint32_t off, uint8_t v)
{
    switch (off) {
    case 0x1FD4: ci = v; break;
    case 0x1FD5: crtc[ci] = v; break;
    case 0x1FDE: ei = v; break;
    case 0x1FDF: ext[ei] = v; break;
    case 0x1FC4: si = v; break;
    case 0x1FC5: seq[si] = v; break;
    case 0x1FC2: misc = v; break;
    case 0x3C00: di = v; break;
    case 0x3C0A:
        if (di >= 0x4C && di <= 0x4E) {
            pll_writes++;
            pll_writes_stopped += (dac[0x1A] & 4) != 0;
        }
        dac[di] = v;
        break;
    }
}

uint8_t mga_host_rd8(uint32_t off)
{
    switch (off) {
    case 0x1FD5: return crtc[ci];
    case 0x1FDF: return ext[ei];
    case 0x1FC5: return seq[si];
    case 0x1FCC: return misc;
    case 0x3C0A: return di == 0x4F ? 0x40 : dac[di];
    }
    return 0;
}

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
    struct mga_crtc_set s;
    CHECK_EQ(mga_crtc_compute(&t, 16, 640, 1, 0, &s), 0);
    CHECK_EQ(s.crtc[0x00], 0x5F);               /* 800 / 8 - 5 */
    CHECK_EQ(s.crtc[0x01], 0x4F);               /* 640 / 8 - 1 */
    CHECK_EQ(s.crtc[0x02], 0x4F);
    CHECK_EQ(s.crtc[0x03], 0x83);               /* the blank's end 99 & 1Fh, bit 7 */
    CHECK_EQ(s.crtc[0x04], 0x52);               /* 656 / 8 */
    CHECK_EQ(s.crtc[0x05], 0x9E);               /* 99 bit 5 at bit 7; 752 / 8 & 1Fh */
    CHECK_EQ(s.crtc[0x06], 0x0B);               /* 525 - 2 */
    CHECK_EQ(s.crtc[0x07], 0x3E);
    CHECK_EQ(s.crtc[0x09], 0x40);
    CHECK_EQ(s.crtc[0x10], 0xEA);               /* 490 */
    CHECK_EQ(s.crtc[0x11], 0x2C);               /* 492 & 0Fh, the interrupt off, unprotected */
    CHECK_EQ(s.crtc[0x12], 0xDF);
    CHECK_EQ(s.crtc[0x13], 80);                 /* 640 x 16 / 128 */
    CHECK_EQ(s.crtc[0x15], 0xDF);
    CHECK_EQ(s.crtc[0x16], 0x0C);               /* 524 & FFh */
    CHECK_EQ(s.crtc[0x17], 0xC3);
    CHECK_EQ(s.ext[0], 0);
    CHECK_EQ(s.ext[1], 0x40);                   /* (the blank's end, 99: its bit 6, which Power Graphic mode has) */
    CHECK_EQ(s.ext[3], 0x81);                   /* mgamode, /2 at 16 bpp */
    CHECK_EQ(s.misc, 0xEF);                     /* both syncs negative, set C */
    CHECK_EQ(s.mulctrl, 0x02);
    CHECK_EQ(s.zoomctrl, 0);
}

static void test_1080(void)
{
    struct hal_timing t = T(148500, 1920, 88, 44, 148, 1080, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS);
    struct mga_crtc_set s;
    unsigned ht, hd, hs, vt, vd, vs, off;
    CHECK_EQ(mga_crtc_compute(&t, 32, 1920, 1, 0, &s), 0);
    ht = (s.crtc[0x00] | (s.ext[1] & 1) << 8) + 5;              /* characters */
    hd = s.crtc[0x01] + 1;
    hs = s.crtc[0x04] | (s.ext[1] & 4) << 6;
    CHECK_EQ(ht, 275);                          /* 2200 / 8 */
    CHECK_EQ(hd, 240);
    CHECK_EQ(hs, 251);                          /* (1920 + 88 + 4) / 8 */
    vt = s.crtc[0x06] | (s.crtc[0x07] & 1) << 8 | (s.crtc[0x07] & 0x20) << 4 | (s.ext[2] & 3) << 10;
    vd = s.crtc[0x12] | (s.crtc[0x07] & 2) << 7 | (s.crtc[0x07] & 0x40) << 3 | (s.ext[2] & 4) << 8;
    vs = s.crtc[0x10] | (s.crtc[0x07] & 4) << 6 | (s.crtc[0x07] & 0x80) << 2 | (s.ext[2] & 0x60) << 5;
    CHECK_EQ(vt + 2, 1125);
    CHECK_EQ(vd + 1, 1080);
    CHECK_EQ(vs, 1084);
    off = s.crtc[0x13] | (s.ext[0] & 0x30) << 4;
    CHECK_EQ(off, 480);                         /* 1920 x 32 / 128 */
    CHECK_EQ(s.ext[3], 0x83);
    CHECK_EQ(s.misc & 0xC0, 0);                 /* both positive */
    CHECK_EQ(s.mulctrl, 0x07);
    /* (the priority: 166 MHz memory, 148.5 MHz pixels at 4 a 128 bits: level 3, at most 1 high request) */
    CHECK_EQ(mga_crtc_compute(&t, 32, 1920, 1, 166000, &s), 0);
    CHECK_EQ(s.ext[6], 0x13);
}

static void test_quarter(void)
{
    struct hal_timing t = T(148500, 1920, 88, 44, 148, 1080, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS);
    struct mga_crtc_set s;
    CHECK_EQ(mga_crtc_compute(&t, 16, 960, 2, 0, &s), 0);       /* 960x540 shown at 1920x1080's timing */
    CHECK_EQ(s.zoomctrl, 1);
    CHECK_EQ(s.crtc[0x09] & 0x1F, 1);           /* each line twice */
    CHECK_EQ(s.crtc[0x13] | (s.ext[0] & 0x30) << 4, 120);       /* the 960-pixel line: 960 x 16 / 128 */
    CHECK_EQ(s.crtc[0x01], 239);                /* the CRTC still counts the monitor's 1920 */
    CHECK_EQ(mga_crtc_compute(&t, 16, 960, 3, 0, &s), -1);
}

static void test_limits(void)
{
    struct hal_timing t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    struct hal_timing wide = T(268500, 2560, 48, 32, 80, 1600, 3, 6, 37, 0);
    struct mga_crtc_set s;
    CHECK_EQ(mga_crtc_compute(&wide, 16, 2560, 1, 0, &s), -1);  /* (CRTC1 has 8 bits: 2048 wide at most) */
    t.flags = HAL_T_DBLSCAN;
    CHECK_EQ(mga_crtc_compute(&t, 16, 640, 1, 0, &s), -1);      /* (double scan: refused, not set single) */
    t.flags = 0;
    CHECK_EQ(mga_crtc_compute(&t, 24, 640, 1, 0, &s), -1);      /* (24 bpp: not offered) */
    CHECK_EQ(mga_crtc_compute(&t, 16, 636, 1, 0, &s), -1);      /* (a pitch not in 128 bits) */
    t.h_front = 8, t.h_sync = 8;                /* (the sync too close to the display's end) */
    CHECK_EQ(mga_crtc_compute(&t, 16, 640, 1, 0, &s), -1);
    t = T(25175, 640, 16, 96, 56, 480, 10, 2, 33, 0);           /* (808 pixels: 101 characters, 101 mod 8 is 5) */
    CHECK_EQ(mga_crtc_compute(&t, 16, 640, 1, 0, &s), 0);
    t = T(25175, 640, 16, 96, 64, 480, 10, 2, 33, 0);           /* (816: 102, mod 16 at 2x is 6: fine) */
    CHECK_EQ(mga_crtc_compute(&t, 16, 320, 2, 0, &s), 0);
    t = T(25175, 640, 16, 96, 72, 480, 10, 2, 33, 0);           /* (824: 103, mod 8 is 7: refused at 1x) */
    CHECK_EQ(mga_crtc_compute(&t, 16, 640, 1, 0, &s), -1);
    t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, HAL_T_INTERLACE);
    CHECK_EQ(mga_crtc_compute(&t, 16, 640, 1, 0, &s), -1);
}

/* The VCO in 50-310 MHz, P one of 0, 1, 3, 7, and S the loop filter's for that VCO (spec 3-400). */
static int vco_ok(const struct mga_pll *p)
{
    uint32_t vco = p->khz * ((p->ps & 7u) + 1u), s = p->ps >> 3;
    unsigned pp = p->ps & 7u;
    return (pp == 0 || pp == 1 || pp == 3 || pp == 7) && vco >= 50000 && vco <= 310000
        && s == (vco < 110000 ? 0u : vco < 170000 ? 1u : vco < 240000 ? 2u : 3u);
}

static void test_pll(void)
{
    struct mga_pll p;
    CHECK_EQ(mga_pll_khz(0x06, 0x33, 0x1F, 27000), 25071);     /* bench A's BIOS: 27 x 52 / 7 / 8 */
    CHECK_EQ(mga_pll_khz(0x01, 0x1B, 0x17, 14318), 25056);     /* 86Box's G400 BIOS: 14.318 x 28 / 2 / 8 */
    CHECK_EQ(mga_pll_compute(25175, 27000, 310000, 1, &p), 0);
    CHECK(p.khz > 25050 && p.khz < 25300);
    CHECK(p.m >= 1 && p.m <= 31 && p.n >= 1 && p.n <= 127);
    CHECK_EQ(mga_pll_khz(p.m, p.n, p.ps, 27000), p.khz);
    CHECK(vco_ok(&p));
    CHECK_EQ(mga_pll_compute(148500, 27000, 310000, 1, &p), 0);
    CHECK(p.khz > 147800 && p.khz < 149200);
    CHECK(vco_ok(&p));
    CHECK_EQ(mga_pll_compute(148500, 14318, 310000, 1, &p), 0);
    CHECK(p.khz > 147800 && p.khz < 149200);
    CHECK_EQ(mga_pll_compute(400000, 27000, 310000, 1, &p), -1);  /* (beyond the VCO) */
    CHECK_EQ(mga_pll_compute(193250, 27000, 250000, 1, &p), 0);   /* (a lower VCO limit: P 0 within it) */
    CHECK(p.khz > 192300 && p.khz < 194200);
    /* The G100 and G200 (X.org's MGAGCalcClock): M 1-6, N from 7, the VCO's bands 100/140/180 MHz. */
    CHECK_EQ(mga_pll_compute(25175, 27000, 250000, 0, &p), 0);
    CHECK(p.khz > 25050 && p.khz < 25300);
    CHECK(p.m >= 1 && p.m <= 6 && p.n >= 7);
    CHECK_EQ(mga_pll_compute(108000, 14318, 250000, 0, &p), 0);
    CHECK(p.m <= 6 && p.n >= 7);
    {                                           /* (108 MHz: its VCO 108 x (P + 1); X.org's band for it) */
        uint32_t f = mga_pll_khz(p.m, p.n, p.ps & 7u, 14318) * ((p.ps & 7u) + 1u), s = (p.ps >> 3) & 3u;
        CHECK_EQ(s, f < 100000u ? 0u : f < 140000u ? 1u : f < 180000u ? 2u : 3u);
    }
}

/* On the fake card: what mode_set wrote is what compute made; the PLL written with the pixel clock stopped,
   started again on the PLL; the screen on at the end; mga_mode_read reads the totals back. */
static void test_set(void)
{
    struct hal_timing t = T(148500, 1920, 88, 44, 148, 1080, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS);
    struct mga_crtc_set s;
    struct mga_pll p, q;
    uint32_t h, v;
    unsigned i, same = 1;
    memset(&mga, 0, sizeof mga);
    mga.family = MGA_FAMILY_G400, mga.device_id = 0x0525, mga.revision = 3;
    CHECK_EQ(mga_crtc_compute(&t, 32, 1920, 1, 0, &s), 0);
    CHECK_EQ(mga_pll_compute(t.pclk_khz, 27000, 310000, 1, &p), 0);
    seq[1] = 0x01;
    CHECK_EQ(mga_mode_set(&s, &p), 0);
    for (i = 0; i < sizeof s.crtc; i++)
        if (i != 0x0B && i != 0x0E && i != 0x0F)
            same &= crtc[i] == s.crtc[i];
    for (i = 0; i < sizeof s.ext; i++)
        same &= ext[i] == s.ext[i];
    CHECK(same);
    CHECK_EQ(misc, s.misc);
    CHECK_EQ(dac[0x19], s.mulctrl);
    CHECK_EQ(dac[0x38], s.zoomctrl);
    CHECK(dac[0x4C] == p.m && dac[0x4D] == p.n && dac[0x4E] == p.ps);
    CHECK_EQ(pll_writes, 3);
    CHECK_EQ(pll_writes_stopped, 3);
    CHECK_EQ(dac[0x1A] & 0x0F, 0x09);           /* (the PLL's, powered, running) */
    CHECK_EQ(seq[1] & 0x20, 0);                 /* (the screen on) */
    mga_mode_read(&q, &h, &v);
    CHECK(h == 2200 && v == 1125 && q.m == p.m && q.n == p.n);
    mga.device_id = 0x2527;                     /* (the G550: refused until its PLL is measured) */
    CHECK_EQ(mga_mode_set(&s, &p), -1);
}

int unit_main(void)
{
    test_640();
    test_1080();
    test_quarter();
    test_limits();
    test_pll();
    test_set();
    return 0;
}
