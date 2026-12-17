/* The ViRGE mode setter's register values (hal/src/s3/mode.c; GLOS's display modes M8): DMT's 640x480 at 60 Hz
 * against VGA's own registers for it (mode 12h's CR0 5Fh, CR7 3Eh, CR9 40h, CR10 EAh), the same at 16 bits (the
 * CRTC's two clocks a pixel: the horizontal counts twice, the DCLK the pixel clock), 1280x1024's quarter (half the clock across, double
 * scan, the monitor's line rate), the limits; the DCLK PLL against 86Box's decoding of SR12/SR13; the writes to a
 * card of registers. 24 bits (packed, the streams processor's): DMT's 640x480 and 800x600 at 60 Hz worked by hand
 * (800x600's CRTC VGA's usual 7F 63 63 83 69 19 72 F0, CR09 60h, CR10 59h), the stream's registers, and the 24-bit
 * set's writes to a card of registers with its new MMIO (CR33 bit 5 among them), and what the streams' going off puts
 * back (CR33, CR90/CR91); the 8 and 16-bit paths' writes, a CRC of them over 2,768 cases, as they were before 24 bits
 * came. */
#include "unit.h"
#include "s3/mode.h"
#include "s3/regs_virge.h"
#include "mga/sys.h"

/* A card of VGA ports alone: the CRTC's and the sequencer's indexed registers, MISC. Every port write also goes
   into a CRC while crc_on (test_8_16_unchanged); CR67's writes are kept in order (cr67_log). */
static uint8_t cr[256], sr[256], misc, ci, si;
static int sr15_writes, dclk_loaded;
static int crc_on;
static uint32_t crc = 0xFFFFFFFFu;
static unsigned port_writes;
static uint8_t cr67_log[16], cr66_log[16];
static unsigned n67, n66;
static uint32_t mm_at_dc;                       /* the primary stream's control when CR67 DCh was written */
static int cr33_at_dc = -1;                     /* CR33 then */
static uint32_t mm[0x10000 / 4];                /* the new MMIO window */

static void feed(const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n--) {
        int k;
        crc ^= *b++;
        for (k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
}

static uint32_t mmr(uint32_t off) { return mm[off / 4]; }

void sys_delay_us(uint32_t us) { (void)us; }

static uint32_t now;
uint32_t sys_time_us(void) { return now += 1000; }

void sys_outb(uint16_t port, uint8_t v)
{
    if (crc_on) {
        uint8_t rec[3] = { (uint8_t)port, (uint8_t)(port >> 8), v };
        feed(rec, 3);
        port_writes++;
    }
    if (port == 0x3D5 && ci == 0x67) {
        if (n67 < sizeof cr67_log)
            cr67_log[n67++] = v;
        if (v == 0xDC)
            mm_at_dc = mmr(VIRGE_PS_CTRL), cr33_at_dc = cr[0x33];
    }
    if (port == 0x3D5 && ci == 0x66 && n66 < sizeof cr66_log)
        cr66_log[n66++] = v;
    switch (port) {
    case 0x3D4: ci = v; break;
    case 0x3D5:
        if (ci <= 7 && (cr[0x11] & 0x80))
            break;                              /* (CR0-7 protected) */
        cr[ci] = v;
        break;
    case 0x3C4: si = v; break;
    case 0x3C5:
        if (si == 0x15) {
            sr15_writes++;
            if ((v & 0x02) && (v & 0x20))
                dclk_loaded = 1;
        }
        sr[si] = v;
        break;
    case 0x3C2: misc = v; break;
    }
}

uint8_t sys_inb(uint16_t port)
{
    switch (port) {
    case 0x3D5: return cr[ci];
    case 0x3C5: return sr[si];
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
    struct virge_crtc_set s;
    CHECK_EQ(virge_crtc_compute(&t, 8, 640, 1, &s), 0);
    CHECK_EQ(s.crtc[0x00], 0x5F);               /* 800 / 8 - 5 */
    CHECK_EQ(s.crtc[0x01], 0x4F);
    CHECK_EQ(s.crtc[0x02], 0x4F);
    CHECK_EQ(s.crtc[0x03], 0x83);
    CHECK_EQ(s.crtc[0x04], 0x52);               /* 656 / 8 */
    CHECK_EQ(s.crtc[0x05], 0x9E);
    CHECK_EQ(s.crtc[0x06], 0x0B);
    CHECK_EQ(s.crtc[0x07], 0x3E);
    CHECK_EQ(s.crtc[0x09], 0x40);
    CHECK_EQ(s.crtc[0x10], 0xEA);
    CHECK_EQ(s.crtc[0x11], 0x2C);
    CHECK_EQ(s.crtc[0x12], 0xDF);
    CHECK_EQ(s.crtc[0x13], 80);                 /* 640 bytes / 8 */
    CHECK_EQ(s.crtc[0x15], 0xDF);
    CHECK_EQ(s.crtc[0x16], 0x0C);
    CHECK_EQ(s.cr5d, 0x08);                     /* (the blank's end, 99: its bit 6) */
    CHECK_EQ(s.cr5e, 0x40);                     /* (the line compare's bit 10) */
    CHECK_EQ(s.cr51, 0);
    CHECK_EQ(s.misc, 0xEF);
    CHECK_EQ(s.dclk_khz, 25175);
}

static void test_640_16(void)
{
    struct hal_timing t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    struct virge_crtc_set s;
    unsigned off;
    CHECK_EQ(virge_crtc_compute(&t, 16, 640, 1, &s), 0);
    CHECK_EQ(s.crtc[0x00], 195);                /* 1600 / 8 - 5 */
    CHECK_EQ(s.crtc[0x01], 159);                /* 1280 / 8 - 1 */
    CHECK_EQ(s.crtc[0x04], 164);                /* 1312 / 8 */
    off = s.crtc[0x13] | (unsigned)(s.cr51 & 0x30) << 4;
    CHECK_EQ(off, 160);                         /* 1280 bytes / 8 */
    CHECK_EQ(s.dclk_khz, 25175);                /* (the pixel clock: the CRTC's two a pixel, the BIOS's way) */
    CHECK_EQ(s.crtc[0x06], 0x0B);               /* (the vertical as at 8 bits) */
}

static void test_quarter(void)
{
    struct hal_timing t = T(108000, 1280, 48, 112, 248, 1024, 1, 3, 38, HAL_T_HPOS | HAL_T_VPOS);
    struct virge_crtc_set s;
    unsigned ht, vt, vd;
    CHECK_EQ(virge_crtc_compute(&t, 8, 640, 2, &s), 0);         /* 640x512 at 1280x1024's line and frame rates */
    ht = (s.crtc[0x00] | (unsigned)(s.cr5d & 1) << 8) + 5;
    CHECK_EQ(ht, 106);                          /* 844 / 8, rounded */
    CHECK_EQ(s.crtc[0x01], 79);                 /* 640 / 8 - 1 */
    CHECK_EQ(s.crtc[0x09] & 0x80, 0x80);        /* double scan */
    vt = s.crtc[0x06] | (unsigned)(s.crtc[0x07] & 1) << 8 | (unsigned)(s.crtc[0x07] & 0x20) << 4
        | (unsigned)(s.cr5e & 1) << 10;
    vd = s.crtc[0x12] | (unsigned)(s.crtc[0x07] & 2) << 7 | (unsigned)(s.crtc[0x07] & 0x40) << 3
        | (unsigned)(s.cr5e & 2) << 9;
    CHECK_EQ(vt + 2, 1066);                     /* the monitor's lines */
    CHECK_EQ(vd + 1, 1024);
    CHECK_EQ(s.dclk_khz, 54255);                /* 108 MHz x 848 / 1688: the line rate 1280x1024's */
    CHECK_EQ(s.misc & 0xC0, 0);
}

static void test_wide_sync(void)
{
    /* DMT 1024x768 at 60 Hz at 16 bits: its 136-pixel sync is 272 DCLKs, 34 characters: CR5D bit 5, CR05's end the
       low 5 bits (the 5-bit match at 2, then 32 more). */
    struct hal_timing t = T(65000, 1024, 24, 136, 160, 768, 3, 6, 29, 0);
    struct virge_crtc_set s;
    unsigned hs, he;
    CHECK_EQ(virge_crtc_compute(&t, 16, 1024, 1, &s), 0);
    hs = s.crtc[0x04] | (unsigned)(s.cr5d & 0x10) << 4;
    he = hs + 34;
    CHECK_EQ(s.cr5d & 0x20, 0x20);
    CHECK_EQ(s.crtc[0x05] & 0x1F, he & 0x1F);
    CHECK_EQ(virge_crtc_compute(&t, 8, 1024, 1, &s), 0);
    CHECK_EQ(s.cr5d & 0x20, 0);                 /* (17 characters at 8 bits) */
    t.h_sync = 520;                             /* (65 characters: past 63) */
    t.h_back = 24;
    CHECK_EQ(virge_crtc_compute(&t, 8, 1024, 1, &s), -1);
}

static void test_fetch(void)
{
    /* Narrow blanking (80 pixels in all, 1280 wide: the sync 2 characters after the display): the midpoint would
       be 1 past the sync's start; at least 4 past it, else the total - 4 (X.org's rule). */
    struct hal_timing t = T(68250, 1280, 16, 32, 32, 768, 3, 7, 12, 0);
    struct virge_crtc_set s;
    unsigned hs, cr00;
    CHECK_EQ(virge_crtc_compute(&t, 8, 1280, 1, &s), 0);
    hs = s.crtc[0x04] | (unsigned)(s.cr5d & 0x10) << 4;
    cr00 = s.crtc[0x00] | (unsigned)(s.cr5d & 1) << 8;
    CHECK((s.cr3b | (unsigned)(s.cr5d & 0x40) << 2) >= hs + 4 || (s.cr3b | (unsigned)(s.cr5d & 0x40) << 2) == cr00 + 1);
}

static void test_limits(void)
{
    struct hal_timing t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    struct hal_timing big = T(148500, 1920, 88, 44, 148, 1080, 4, 5, 36, 0);
    struct virge_crtc_set s;
    CHECK_EQ(virge_crtc_compute(&t, 32, 640, 1, &s), -1);       /* (8, 16 and 24 bits only) */
    CHECK_EQ(virge_crtc_compute(&t, 24, 640, 2, &s), -1);       /* (no quarter at 24: no double scan with streams) */
    CHECK_EQ(virge_crtc_compute(&t, 24, 644, 1, &s), -1);       /* (1932 bytes: not a whole 8) */
    CHECK_EQ(virge_crtc_compute(&t, 24, 648, 1, &s), 0);
    CHECK_EQ(virge_crtc_compute(&t, 8, 640, 4, &s), -1);
    CHECK_EQ(virge_crtc_compute(&t, 8, 0, 1, &s), -1);
    CHECK_EQ(virge_crtc_compute(&big, 16, 1920, 1, &s), -1);    /* (4400 DCLKs a line: past the CRTC's 9 bits) */
    CHECK_EQ(virge_crtc_compute(&big, 8, 1920, 1, &s), 0);      /* (2200: within; the clock is the caller's) */
    t.flags = HAL_T_INTERLACE;
    CHECK_EQ(virge_crtc_compute(&t, 8, 640, 1, &s), -1);
}

static void test_pll(void)
{
    struct virge_pll p;
    CHECK_EQ(virge_pll_compute(25175, 14318, 270000, 3, &p), 0);
    CHECK(p.khz >= 25050 && p.khz <= 25300);
    CHECK_EQ(virge_pll_khz(p.m, p.n, p.r, 14318), p.khz);
    CHECK(p.m >= 1 && p.m <= 127 && p.n >= 1 && p.n <= 31 && p.r <= 3);
    CHECK_EQ(virge_pll_compute(54255, 14318, 270000, 3, &p), 0);
    CHECK(p.khz >= 53985 && p.khz <= 54527);
    CHECK_EQ(virge_pll_compute(135000, 14318, 270000, 3, &p), 0);
    CHECK_EQ(p.r, 0);
    CHECK_EQ(virge_pll_compute(300000, 14318, 270000, 3, &p), -1);  /* (past the VCO) */
    CHECK_EQ(virge_pll_compute(12000, 14318, 270000, 3, &p), -1);   /* (needs R 4: the ViRGE's 2 bits stop at 3) */
    CHECK_EQ(virge_pll_compute(12000, 14318, 270000, 7, &p), 0);    /* (the ViRGE/DX's 3) */
    CHECK_EQ(virge_pll_khz(0x3E, 0x0D, 0, 14318), 14318 * 64 / 15); /* (86Box: (M+2) / ((N+2) 2^R) x 14.318) */
}

static void test_set(void)
{
    struct hal_timing t = T(108000, 1280, 48, 112, 248, 1024, 1, 3, 38, HAL_T_HPOS | HAL_T_VPOS);
    struct virge_crtc_set s;
    struct virge_pll p;
    unsigned i, same = 1;
    CHECK_EQ(virge_crtc_compute(&t, 8, 640, 2, &s), 0);
    CHECK_EQ(virge_pll_compute(s.dclk_khz, 14318, 270000, 7, &p), 0);
    memset(cr, 0, sizeof cr), memset(sr, 0, sizeof sr);
    cr[0x11] = 0x80;                            /* (as a BIOS leaves it: CR0-7 protected) */
    cr[0x14] = 0x40, cr[0x17] = 0xE3;           /* (the BIOS's addressing) */
    cr[0x51] = 0x81, cr[0x5E] = 0x80;
    CHECK_EQ(virge_mode_set(&s, &p), 0);
    for (i = 0; i < 0x19; i++)
        if (i != 0x0B && i != 0x0E && i != 0x0F && i != 0x0C && i != 0x0D && i != 0x14 && i != 0x17
            && cr[i] != s.crtc[i])
            same = 0;
    CHECK(same);
    CHECK_EQ(cr[0x14], 0x40);                   /* (the BIOS's, kept) */
    CHECK_EQ(cr[0x17], 0xE3);
    CHECK_EQ(cr[0x5D], s.cr5d);
    CHECK_EQ(cr[0x5E], 0x80 | s.cr5e);          /* (its bit 7 kept) */
    CHECK_EQ(cr[0x51], (0x81 & ~0x30) | s.cr51);
    CHECK_EQ(cr[0x3B], s.cr3b);
    CHECK_EQ(cr[0x38], 0x48);
    CHECK_EQ(cr[0x39], 0xA5);
    CHECK_EQ(sr[0x12], p.n | p.r << 5);
    CHECK_EQ(sr[0x13], p.m);
    CHECK(dclk_loaded);
    CHECK_EQ(sr[0x15] & 0x22, 0);               /* (the load's bits down again) */
    CHECK_EQ(misc, s.misc);
    CHECK_EQ(sr[0x01] & 0x20, 0);               /* (the screen on) */
}

/* 640x480 at 24 bits: VGA's CRTC as at 8 bits (one DCLK a pixel), the row 1920 bytes (CR13 240), the DCLK the
   pixel clock; the stream 1920 bytes a line, its window 640 x 480, the DX's fetch 240 qwords. */
static void test_640_24(void)
{
    struct hal_timing t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    struct virge_crtc_set s, s8;
    struct virge_stream24 st;
    unsigned i, same = 1;
    CHECK_EQ(virge_crtc_compute(&t, 24, 640, 1, &s), 0);
    CHECK_EQ(virge_crtc_compute(&t, 8, 640, 1, &s8), 0);
    for (i = 0; i < 0x19; i++)
        if (i != 0x13 && s.crtc[i] != s8.crtc[i])
            same = 0;
    CHECK(same);
    CHECK_EQ(s.crtc[0x00], 0x5F);
    CHECK_EQ(s.crtc[0x07], 0x3E);
    CHECK_EQ(s.crtc[0x13], 240);                /* 1920 bytes / 8 */
    CHECK_EQ(s.cr51, 0);
    CHECK_EQ(s.cr5d, s8.cr5d);
    CHECK_EQ(s.cr5e, s8.cr5e);
    CHECK_EQ(s.cr3b, s8.cr3b);
    CHECK_EQ(s.misc, 0xEF);
    CHECK_EQ(s.dclk_khz, 25175);
    CHECK_EQ(virge_stream24_compute(&t, 0, 640, &st), 0);
    CHECK_EQ(st.fb_off, 0);
    CHECK_EQ(st.stride, 1920);
    CHECK_EQ(st.size, 0x027F01E0);              /* 639 << 16 | 480 */
    CHECK_EQ(st.cr91, 0xF0);
    CHECK_EQ(st.cr90, 0x80);
}

/* DMT 800x600 at 60 Hz (40 MHz; 800 840 968 1056, 600 601 605 628, both syncs positive) at 24 bits, worked by hand:
   characters of 8 pixels, the display's end 99, the sync 105-121, the total 132 (CR00 127); VGA's usual 800x600
   registers. The row 2400 bytes: 300 (CR13 2Ch, CR51 10h); the fetch (127 + 105) / 2 = 116 (X.Org's). */
static void test_800_24(void)
{
    struct hal_timing t = T(40000, 800, 40, 128, 88, 600, 1, 4, 23, HAL_T_HPOS | HAL_T_VPOS);
    static const uint8_t want[0x19] = { 0x7F, 0x63, 0x63, 0x83, 0x69, 0x19, 0x72, 0xF0, 0x00, 0x60, 0x20, 0, 0, 0, 0,
                                        0, 0x59, 0x2D, 0x57, 0x2C, 0, 0x57, 0x73, 0, 0xFF };
    struct virge_crtc_set s;
    struct virge_stream24 st;
    unsigned i;
    CHECK_EQ(virge_crtc_compute(&t, 24, 800, 1, &s), 0);
    for (i = 0; i < 0x19; i++)
        if (i != 0x0B && i != 0x0C && i != 0x0D && i != 0x0E && i != 0x0F && i != 0x14 && i != 0x17)
            CHECK_EQ(s.crtc[i], want[i]);
    CHECK_EQ(s.cr51, 0x10);                     /* (300's bit 8) */
    CHECK_EQ(s.cr3b, 116);
    CHECK_EQ(s.cr5d, 0);
    CHECK_EQ(s.cr5e, 0x40);
    CHECK_EQ(s.misc, 0x2F);
    CHECK_EQ(s.dclk_khz, 40000);
    CHECK_EQ(virge_stream24_compute(&t, 0x1000, 800, &st), 0);
    CHECK_EQ(st.fb_off, 0x1000);
    CHECK_EQ(st.stride, 2400);
    CHECK_EQ(st.size, 0x031F0258);              /* 799 << 16 | 600 */
    CHECK_EQ(st.cr91, 0x2C);                    /* 300 */
    CHECK_EQ(st.cr90, 0x81);
    /* the stream's limits */
    CHECK_EQ(virge_stream24_compute(&t, 4, 800, &st), -1);          /* (not a whole 8) */
    CHECK_EQ(virge_stream24_compute(&t, 0, 792, &st), -1);          /* (narrower than the screen) */
    CHECK_EQ(virge_stream24_compute(&t, 0, 804, &st), -1);          /* (2412 bytes) */
    CHECK_EQ(virge_stream24_compute(&t, 0, 1360, &st), 0);          /* (4080 bytes) */
    CHECK_EQ(virge_stream24_compute(&t, 0, 1368, &st), -1);         /* (4104: past the 2D engine's strides) */
}

/* The 24-bit set on a card of registers: over a 32-bit BIOS mode (CR67 D0h, the engine on, a stray pixel
   multiplexing), then again over itself (the streams on: off first); the DX's line fetch, the first ViRGE's none;
   CR33 bit 5 set (its other bits kept) before the streams go on. The chip ID (CR2D/CR2E) device_id's. */
static void set24_on(unsigned device_id, uint8_t cr67_before)
{
    struct hal_timing t = T(25175, 640, 16, 96, 48, 480, 10, 2, 33, 0);
    struct virge_crtc_set s;
    struct virge_pll p;
    struct virge_stream24 st;
    unsigned i, same = 1;
    CHECK_EQ(virge_crtc_compute(&t, 24, 640, 1, &s), 0);
    CHECK_EQ(virge_pll_compute(s.dclk_khz, 14318, 270000, 7, &p), 0);
    CHECK_EQ(virge_stream24_compute(&t, 0x2000, 640, &st), 0);
    memset(cr, 0, sizeof cr), memset(sr, 0, sizeof sr), memset(mm, 0, sizeof mm);
    cr[0x11] = 0x80, cr[0x14] = 0x40, cr[0x17] = 0xE3, cr[0x51] = 0x81, cr[0x5E] = 0x80;
    cr[0x67] = cr67_before, cr[0x66] = 0x09, cr[0x3A] = 0x15, cr[0x53] = 0x00, cr[0x43] = 0x84, cr[0x65] = 0xC7;
    cr[0x90] = 0x55, cr[0x91] = 0x66, cr[0x33] = 0x02;
    cr[0x2D] = (uint8_t)(device_id >> 8), cr[0x2E] = (uint8_t)device_id;
    sr[0x01] = 0x01, sr[0x15] = 0x93, sr[0x18] = 0x80;
    mm[VIRGE_SUBSYS_STAT / 4] = 0x3000;        /* (the engine idle, its FIFO empty) */
    n67 = n66 = 0;
    mm_at_dc = 0xFFFFFFFFu, cr33_at_dc = -1;
    CHECK_EQ(virge_mode_set24(&s, &p, &st, (volatile uint8_t *)mm, device_id), 0);
    /* CR67: (streams off first, if on), 50h, D0h (no streams) before the timing, then 50h, DCh */
    i = (cr67_before & 0x0C) == 0x0C;
    CHECK_EQ(n67, 4 + i);
    if (i)
        CHECK_EQ(cr67_log[0], cr67_before & ~0x0C);
    CHECK_EQ(cr67_log[i], 0x50 | (cr67_before & 0x03));
    CHECK_EQ(cr67_log[i + 1], 0xD0);
    CHECK_EQ(cr67_log[i + 2], 0x50);
    CHECK_EQ(cr67_log[i + 3], 0xDC);
    CHECK_EQ(cr[0x67], 0xDC);
    CHECK_EQ(mm_at_dc, 0);                      /* (the streams' registers after CR67 DCh) */
    /* the CRTC as virge_mode_set writes it */
    for (i = 0; i < 0x19; i++)
        if (i != 0x0B && i != 0x0E && i != 0x0F && i != 0x0C && i != 0x0D && i != 0x14 && i != 0x17
            && cr[i] != s.crtc[i])
            same = 0;
    CHECK(same);
    CHECK_EQ(cr[0x13], 240);
    CHECK_EQ(cr[0x51], (0x81 & ~0x30) | s.cr51);
    CHECK_EQ(cr[0x3B], s.cr3b);
    CHECK_EQ(sr[0x12], p.n | p.r << 5);
    CHECK_EQ(sr[0x13], p.m);
    CHECK_EQ(misc, s.misc);
    /* the 24-bit set's own */
    CHECK_EQ(cr[0x53] & 0x08, 0x08);            /* (new MMIO) */
    CHECK_EQ(cr[0x43], 0);
    CHECK_EQ(cr[0x65], 0xE7);                   /* (C7h's blank delay, bits 5-3, 4) */
    CHECK_EQ(cr[0x90], device_id == 0x5631 ? 0x55 : 0x80);
    CHECK_EQ(cr[0x91], device_id == 0x5631 ? 0x66 : 0xF0);
    CHECK_EQ(cr[0x33], 0x22);                   /* (bit 5: BLANK the whole display-inactive time; bit 1 kept) */
    CHECK_EQ(cr33_at_dc, 0x22);                 /* (before the streams went on) */
    CHECK_EQ(sr[0x18] & 0x80, 0);
    CHECK_EQ(sr[0x15] & 0x30, 0);               /* (no DCLK / 2; the clock's load pulse down again) */
    CHECK_EQ(sr[0x15] & 0x80, 0x80);            /* (the BIOS's own bits kept) */
    CHECK_EQ(cr[0x66], 0x09);                   /* (as it was: bit 7 set only meanwhile) */
    CHECK_EQ(cr[0x3A], 0x15);
    CHECK_EQ(sr[0x01] & 0x20, 0);               /* (the screen on) */
    /* the engine reset: CR66 bit 7 set, then bit 1 pulsed, then CR66 back */
    CHECK(n66 >= 4);
    CHECK_EQ(cr66_log[0], 0x89);
    CHECK_EQ(cr66_log[1], 0x8B);
    CHECK_EQ(cr66_log[2], 0x89);
    CHECK_EQ(cr66_log[n66 - 1], 0x09);
    /* the streams (X.Org's S3VInitSTREAMS at 24 bits), the MIU's */
    CHECK_EQ(mmr(VIRGE_PS_CTRL), 0x06000000);
    CHECK_EQ(mmr(VIRGE_PS_FBADDR0), 0x2000);
    CHECK_EQ(mmr(VIRGE_PS_FBADDR1), 0);
    CHECK_EQ(mmr(VIRGE_PS_STRIDE), 1920);
    CHECK_EQ(mmr(VIRGE_DBUF_CTRL), 0);
    CHECK_EQ(mmr(VIRGE_PS_START), 0x00010001);
    CHECK_EQ(mmr(VIRGE_PS_SIZE), 0x027F01E0);
    CHECK_EQ(mmr(VIRGE_BLEND_CTRL), 0x01000000);
    CHECK_EQ(mmr(VIRGE_SS_CTRL), 0x03000000);
    CHECK_EQ(mmr(VIRGE_SS_START), 0x07FF07FF);
    CHECK_EQ(mmr(VIRGE_SS_SIZE), 0x00010001);
    CHECK_EQ(mmr(VIRGE_SS_STRIDE), 1);
    CHECK_EQ(mmr(VIRGE_OPAQUE_CTRL), 0x40000000);
    CHECK_EQ(mmr(VIRGE_FIFO_CTRL), 0xC000);
    CHECK_EQ(mmr(VIRGE_MIU_CTRL), 0);
    CHECK_EQ(mmr(VIRGE_STREAMS_TMO), 0x0808);
    CHECK_EQ(mmr(VIRGE_MISC_TMO), 0x08080810);
    CHECK_EQ(mmr(VIRGE_BLT_MONO_PAT0), 0xFFFFFFFF);  /* (the engine's mono pattern solid after its reset) */
    CHECK_EQ(mmr(VIRGE_BLT_MONO_PAT1), 0xFFFFFFFF);
    CHECK_EQ(mmr(VIRGE_BLT_STRIDE), 1920u << 16 | 1920u);
}

/* The streams off after a 24-bit set: the FIFO C000h, CR67's streams bits clear, CR33 bit 5 clear again (its other
   bits kept), CR90/CR91 00h on the DX (the BIOS's: its mode sets don't write them) and untouched on the first ViRGE. */
static void off_after(unsigned device_id)
{
    mm[VIRGE_FIFO_CTRL / 4] = 0;
    virge_streams_off((volatile uint8_t *)mm);
    CHECK_EQ(virge_streams_on(), 0);
    CHECK_EQ(cr[0x67], 0xD0);
    CHECK_EQ(mmr(VIRGE_FIFO_CTRL), 0xC000);
    CHECK_EQ(cr[0x33], 0x02);
    CHECK_EQ(cr[0x90], device_id == 0x5631 ? 0x55 : 0x00);
    CHECK_EQ(cr[0x91], device_id == 0x5631 ? 0x66 : 0x00);
}

static void test_set24(void)
{
    unsigned before;
    set24_on(0x8A01, 0xD0);                     /* (over a 32-bit BIOS mode) */
    set24_on(0x8A01, 0x50);                     /* (over a 16-bit one) */
    set24_on(0x8A01, 0xDC);                     /* (over one with streams on: off first) */
    off_after(0x8A01);
    set24_on(0x5631, 0xD0);                     /* (the first ViRGE: no CR90/CR91) */
    CHECK_EQ(virge_streams_on(), 1);
    virge_stream24_start((volatile uint8_t *)mm, 0x12345);
    CHECK_EQ(mmr(VIRGE_PS_FBADDR0), 0x12340);   /* (8-byte aligned) */
    off_after(0x5631);
    mm[VIRGE_FIFO_CTRL / 4] = 0;
    cr[0x33] = 0x20, cr[0x90] = 0x80, cr[0x91] = 0xF0, cr[0x2E] = 0x01;
    virge_streams_off((volatile uint8_t *)mm);  /* (off already: nothing) */
    CHECK_EQ(mmr(VIRGE_FIFO_CTRL), 0);
    CHECK_EQ(cr[0x33], 0x20);
    CHECK_EQ(cr[0x90], 0x80);
    CHECK_EQ(cr[0x91], 0xF0);
    crc_on = 1, before = port_writes;
    CHECK_EQ(virge_mode_set24(NULL, NULL, NULL, NULL, 0x8A01), -1);
    CHECK_EQ(port_writes, before);              /* (no MMIO: nothing written) */
    crc_on = 0;
}

/* The 8 and 16-bit paths as they were before 24 bits (main e0c5a11): virge_crtc_compute's results and
   virge_mode_set's port writes and the registers they leave, for DMT's (else CVT's) timings of 8 sizes at 60-85 Hz,
   with and without reduced blanking, zoom 1 and 2, three pitches each, and 1,000 pitches at 640x480, as one CRC.
   Changes to those paths change it: only on purpose. */
static void test_8_16_unchanged(void)
{
    static const unsigned hz[] = { 60, 72, 75, 85 };
    static const unsigned sizes[][2] = { { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 1152, 864 }, { 1280, 1024 },
                                         { 640, 400 }, { 720, 400 }, { 1280, 960 } };
    unsigned bi, si_, hi, z, rb, n = 0;
    crc = 0xFFFFFFFFu, port_writes = 0, crc_on = 1;
    for (bi = 0; bi < 2; bi++)
        for (si_ = 0; si_ < sizeof sizes / sizeof sizes[0]; si_++)
            for (hi = 0; hi < 4; hi++)
                for (rb = 0; rb < 2; rb++)
                    for (z = 1; z <= 2; z++) {
                        struct hal_timing t;
                        struct virge_crtc_set s;
                        struct virge_pll p;
                        unsigned bpp = bi ? 16 : 8, w = sizes[si_][0] / z, pitch;
                        int r;
                        if (hal_timing_dmt(sizes[si_][0], sizes[si_][1], hz[hi], (int)rb, &t) != 0
                            && hal_timing_cvt(sizes[si_][0], sizes[si_][1], hz[hi], rb ? 1 : 0, &t) != 0)
                            continue;
                        for (pitch = w; pitch <= w + 16; pitch += 8) {
                            memset(&s, 0xA5, sizeof s);
                            r = virge_crtc_compute(&t, bpp, pitch, z, &s);
                            feed(&r, sizeof r);
                            feed(&s, sizeof s);
                            n++;
                            if (r == 0 && virge_pll_compute(s.dclk_khz, 14318, 270000, 7, &p) == 0) {
                                memset(cr, 0, sizeof cr), memset(sr, 0, sizeof sr);
                                cr[0x11] = 0x80, cr[0x14] = 0x40, cr[0x17] = 0xE3, cr[0x51] = 0x81, cr[0x5E] = 0x80;
                                sr[0x01] = 0x01, sr[0x15] = 0x83, sr[0x18] = 0x00;
                                r = virge_mode_set(&s, &p);
                                feed(&r, sizeof r);
                                feed(cr, sizeof cr);
                                feed(sr, sizeof sr);
                            }
                        }
                    }
    for (bi = 0; bi < 2; bi++) {
        struct hal_timing t;
        struct virge_crtc_set s;
        unsigned pitch;
        hal_timing_dmt(640, 480, 60, 0, &t);
        for (pitch = 0; pitch < 3000; pitch += 3) {
            int r = virge_crtc_compute(&t, bi ? 16 : 8, pitch, 1, &s);
            feed(&r, sizeof r);
            if (r == 0)
                feed(&s, sizeof s);
            n++;
        }
    }
    crc_on = 0;
    CHECK_EQ(n, 2768);
    CHECK_EQ(port_writes, 59520);
    CHECK_EQ(~crc, 0xF59E122Fu);
}

int unit_main(void)
{
    test_640();
    test_640_16();
    test_quarter();
    test_limits();
    test_wide_sync();
    test_fetch();
    test_pll();
    test_set();
    test_640_24();
    test_800_24();
    test_set24();
    test_8_16_unchanged();
    return 0;
}
