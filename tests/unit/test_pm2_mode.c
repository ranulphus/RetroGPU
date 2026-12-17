/* The Permedia 2's mode setter (hal/src/3dlabs/mode.c; docs/3dlabs.md, PM1): TI's table of widths; the pixel PLL
 * (X.Org's search: 25.175 MHz to M 197 N 14 P 3, the nearest of every M, N and P in its ranges, the refusals); DMT's
 * 640x480, 800x600 and 1024x768 at 60 Hz in X.Org's units at 8, 16 and 32 bits; TI's worked 640x480x16 and
 * 800x600x32 75 Hz values (the vertical ones and the strides, the units' choice being X's); the limits; and the
 * mode set and its restore on a card of registers with bench E's quirks (FBWriteMask read only at 1140h, set by the
 * GP's FBHardwareWriteMask; the cursor control's bits 3-2 carried into by each 256 palette entries written; the
 * pixel clocks write-only, reading 0): the order (ScreenBase after HgEnd, the PLL's M N P, SR05 before ChipConfig
 * going in and after it coming back; coming back, video memory first, the clock and the RAMDAC before the timing,
 * the cursor control after the palette), the RAMDAC's output off from the restore's start until after the BIOS's
 * call and during a mode set until the screen is cleared, every register as found afterwards, the engine's state at
 * the restore, a PLL that never locks putting everything back; and the waits' clock (wait.c). */
#include "unit.h"
#include <stdint.h>
#include <stdlib.h>

#define PM2_IO
#include "3dlabs/pm2.h"
#include "mga/sys.h"

/* ---- A card of registers: region 0 as words, the RAMDAC's indexed registers and palette, the VGA's SR and GR */
static uint32_t r0[0x10000 / 4];
static uint8_t dac[256], pal[768], sr[256], gr[256], bda_mode = 3;
static uint32_t now_us, bios_ax;
static int engine_inits, pll_locks = 1;
/* the order: region 0 offsets written (bit 31 set: a RAMDAC index; bit 30: SR; bit 29: a step's position) */
static uint32_t order[512];
static int norder;
static const char *steps[64];
static int nsteps;

static void note(uint32_t v)
{
    if (norder < 512)
        order[norder++] = v;
}

static int restoring;                           /* 1 from the restore's start to the BIOS's return */
static int unblanked_writes;                    /* writes made then with the RAMDAC's output on */
static int bios_pos = -1, cleared_pos = -1;

static void blank_check(void)
{
    if (restoring && !(dac[PM2_DAC_MISC_CONTROL] & PM2_MC_DAC_POWER_DOWN))
        unblanked_writes++;
}

static uint32_t pm2_rd(uint32_t off) { return r0[(off & 0xFFFFu) >> 2]; }
static void pm2_wr(uint32_t off, uint32_t v)
{
    note(off);
    if (off < 0x8000u)                          /* (the GP's registers change nothing on the screen) */
        blank_check();
    if (off == PM2_R0_FB_WRITE_MASK)            /* (read only: TI's HRM 3.3.6) */
        return;
    if (off == PM2_FB_HARD_WRITE_MASK)          /* (the GP's: the memory controller's copy follows) */
        r0[PM2_R0_FB_WRITE_MASK >> 2] = v;
    if (off < 0x8000u)
        r0[(off & 0xFFFFu) >> 2] = v;
}

pm2_chip pm2;
int pm2_dead;
void (*pm2_trace)(const char *step, uint32_t a, uint32_t b);
static int pll_needs_output;                    /* (a PLL that DACPowerDown would stop) */
uint8_t pm2_dac_read(uint8_t index)
{
    if (index == PM2_DAC_PIXCLK_STATUS)
        return pll_locks && !(pll_needs_output && (dac[PM2_DAC_MISC_CONTROL] & PM2_MC_DAC_POWER_DOWN)) ? 0xF4 : 0xE4;
    if (index >= PM2_DAC_PIXCLK_A_M && index <= PM2_DAC_PIXCLK_A_M + 8)
        return 0;                               /* (write-only: bench E reads 00) */
    return dac[index];
}
void pm2_dac_write(uint8_t index, uint8_t value)
{
    note(0x80000000u | index);
    if (index != PM2_DAC_MISC_CONTROL)
        blank_check();
    dac[index] = value;
}
void pm2_palette_read(uint8_t rgb[768]) { memcpy(rgb, pal, 768); }
void pm2_palette_write(const uint8_t rgb[768])
{
    blank_check();
    memcpy(pal, rgb, 768);
    /* (256 entries: the shared write address wraps once, carrying into the cursor control's bits 3-2) */
    dac[PM2_DAC_CURSOR_CONTROL] = (uint8_t)((dac[PM2_DAC_CURSOR_CONTROL] & ~0x0Cu)
                                            | ((dac[PM2_DAC_CURSOR_CONTROL] + 4u) & 0x0Cu));
}
uint8_t pm2_sr_read(uint8_t index) { return sr[index]; }
void pm2_sr_write(uint8_t index, uint8_t value)
{
    note(0x40000000u | index);
    blank_check();
    sr[index] = value;
}
uint8_t pm2_gr_read(uint8_t index) { return gr[index]; }
static int ports_virtual;                       /* (a GLOS machine's virtual VGA: the mode set refuses) */
uint32_t pm2_chip_config(void) { return pm2_rd(PM2_R0_CHIP_CONFIG); }
int pm2_vga_on(void) { return (pm2_chip_config() & PM2_CC_VGA_ENABLE) != 0; }
int pm2_mclk_restore(void) { return 0; }
int pm2_ports_real(uint8_t *was, uint8_t *seen)
{
    if (was)
        *was = 0x40;
    if (seen)
        *seen = ports_virtual ? 0x40 : 0xE5;
    return !ports_virtual;
}
void pm2_gr_write(uint8_t index, uint8_t value) { gr[index] = value; }
static int syncs;
int pm2_sync(uint32_t timeout_us) { (void)timeout_us; syncs++; return pm2_dead ? -1 : 0; }
int pm2_fifo_wait(unsigned n) { (void)n; return pm2_dead ? -1 : 0; }
/* (mode.c's pm2_engine_init: engine2d.c's state, its target, the ErrorFlags read) */
void pm2_engine_state(uint32_t pp, int bpp) { (void)pp, (void)bpp; engine_inits++; }
int pm2_set_target(uint32_t off, int pitch_bytes, int bpp) { (void)off, (void)pitch_bytes, (void)bpp; return 0; }
uint32_t pm2_error_flags(int clear) { (void)clear; return 0; }
void pm2_set_clip(int x0, int y0, int x1, int y1) { (void)x0, (void)y0, (void)x1, (void)y1; }
static int clear_w, clear_h, clear_blank;
void pm2_fill(int x, int y, int w, int h, uint32_t value)
{
    (void)x, (void)y, (void)value;
    clear_w = w, clear_h = h, cleared_pos = norder;
    clear_blank = (dac[PM2_DAC_MISC_CONTROL] & PM2_MC_DAC_POWER_DOWN) != 0;
}
static uint32_t clock_reads, clock_jump;
uint32_t sys_time_us(void) { clock_reads++; now_us += 7 + clock_jump; clock_jump = 0; return now_us; }
void sys_delay_us(uint32_t us) { now_us += us; }
void *sys_real_ptr(uint16_t seg, uint16_t off) { (void)seg, (void)off; return &bda_mode; }
static int bios_writes_misc = -1;               /* (a BIOS that writes RAMDAC 1Eh in its mode set: the value) */
static int bios_saw_blank;
int sys_rm_int(uint8_t intno, sys_rmregs *r)
{
    if (intno == 0x10) {
        bios_ax = r->eax;
        bios_pos = norder;
        bios_saw_blank = (dac[PM2_DAC_MISC_CONTROL] & PM2_MC_DAC_POWER_DOWN) != 0;
        if (bios_writes_misc >= 0)
            dac[PM2_DAC_MISC_CONTROL] = (uint8_t)bios_writes_misc;
        restoring = 0;
    }
    return 0;
}
void *sys_alloc(uint32_t bytes) { return calloc(1, bytes); }
void sys_free(void *p) { free(p); }

static void on_step(const char *step, uint32_t a, uint32_t b)
{
    (void)a, (void)b;
    if (nsteps < 64)
        steps[nsteps++] = step;
    note(0x20000000u | (uint32_t)nsteps);
}

/* (no DMA here: dma.c's face, idle) */
int pm2_dma_on;
uint32_t *pm2_dma_buf, pm2_dma_wp, pm2_dma_kicks, pm2_dma_waits;
uint16_t pm2_dma_pci_read_at_start, pm2_dma_pci_written_at_start, pm2_dma_pci_read_at_stop, pm2_dma_pci_written_at_stop;
int pm2_dma_room(uint32_t words) { (void)words; return 0; }
int pm2_dma_flush(int wait) { (void)wait; return 0; }
int pm2_dma_pending(void) { return 0; }
void pm2_dma_poke(void) {}
void pm2_dma_stop(void) {}
void pm2_dma_reset(void) {}
uint32_t pm2_bios_mem_config, pm2_bios_boot;
int pm2_bios_mem_known;
#include "../../hal/src/3dlabs/width.c"          /* (its table checked here) */
#include "../../hal/src/3dlabs/mode.c"

static int pos(uint32_t v)                      /* the first place v was written, or -1 */
{
    int i;
    for (i = 0; i < norder; i++)
        if (order[i] == v)
            return i;
    return -1;
}

static int last_pos(uint32_t v)
{
    int i;
    for (i = norder - 1; i >= 0; i--)
        if (order[i] == v)
            return i;
    return -1;
}

static int step_pos(const char *name)
{
    int i;
    for (i = 0; i < nsteps; i++)
        if (!strcmp(steps[i], name))
            return pos(0x20000000u | (uint32_t)(i + 1));
    return -1;
}

static void test_widths(void)
{
    uint32_t pp = 0;
    unsigned i;
    for (i = 0; i < sizeof widths / sizeof widths[0]; i++) {
        const unsigned sum = (widths[i].pp0 ? 16u << widths[i].pp0 : 0u) + (widths[i].pp1 ? 16u << widths[i].pp1 : 0u)
                             + (widths[i].pp2 ? 16u << widths[i].pp2 : 0u);
        CHECK_EQ(sum, widths[i].w);
    }
    CHECK_EQ(pm2_width_pp(640, &pp), 640);
    CHECK_EQ(pp, 0x0E4);                        /* (PP0 4, PP1 4, PP2 3: NetBSD's PARTPROD(3,4,4)) */
    CHECK_EQ(pm2_width_pp(800, &pp), 800);
    CHECK_EQ(pp, 0x065);
    CHECK_EQ(pm2_width_pp(1024, &pp), 1024);
    CHECK_EQ(pp, 0x125);
    CHECK_EQ(pm2_width_pp(100, &pp), 128);
    CHECK_EQ(pm2_width_pp(1, NULL), 32);
    CHECK_EQ(pm2_width_pp(480, NULL), 512);     /* (no 480 in TI's table) */
    CHECK_EQ(pm2_width_pp(2049, NULL), 0);
}

/* The nearest X's integer arithmetic can reach, every M, N, P in the ranges */
static uint32_t best_err(uint32_t khz)
{
    uint32_t best = 0xFFFFFFFFu, f, c, e;
    unsigned m, n, p;
    for (n = 2; n <= 14; n++)
        for (m = 2; m <= 255; m++) {
            f = PM2_REF_KHZ * m / n;
            if (f < PM2_VCO_MIN_KHZ || f > PM2_VCO_MAX_KHZ)
                continue;
            for (p = 0; p <= 3; p++) {
                c = f >> p;
                e = c > khz ? c - khz : khz - c;
                if (e < best)
                    best = e;
            }
        }
    return best;
}

static void test_pll(void)
{
    struct pm2_pll p;
    uint32_t khz;
    CHECK_EQ(pm2_pll_compute(25175, &p), 0);
    CHECK_EQ(p.m, 197);
    CHECK_EQ(p.n, 14);
    CHECK_EQ(p.p, 3);
    CHECK_EQ(p.vco_khz, 201474);
    CHECK_EQ(p.khz, 25184);
    CHECK_EQ(p.hz, 25184655);
    CHECK_EQ(p.err_ppm, 383);
    CHECK_EQ(pm2_pll_compute(40000, &p), 0);
    CHECK_EQ(p.m, 123);
    CHECK_EQ(p.n, 11);
    CHECK_EQ(p.p, 2);
    CHECK_EQ(pm2_pll_compute(65000, &p), 0);
    CHECK_EQ(p.m, 118);
    CHECK_EQ(p.n, 13);
    CHECK_EQ(p.p, 1);
    CHECK_EQ(p.vco_khz, 129963);                /* (in X's range; NetBSD's 150-300 MHz would refuse it) */
    /* TI's power-on clock A: 1C 02 0B, "25.06 MHz" */
    CHECK_EQ(pm2_pll_hz(0x1C, 0x02, 0x0B), 25056815);
    for (khz = 13750; khz <= 230000; khz += 997) {
        if (pm2_pll_compute(khz, &p) < 0) {
            CHECK(0);
            continue;
        }
        CHECK(p.n >= 2 && p.n <= 14 && p.m >= 2 && p.p <= 3);
        CHECK(p.vco_khz >= PM2_VCO_MIN_KHZ && p.vco_khz <= PM2_VCO_MAX_KHZ);
        CHECK_EQ(p.khz > khz ? p.khz - khz : khz - p.khz, best_err(khz));
        CHECK(p.err_ppm <= (int32_t)PM2_PLL_MAX_PPM && p.err_ppm >= -(int32_t)PM2_PLL_MAX_PPM);
    }
    CHECK_EQ(pm2_pll_compute(13000, &p), -1);   /* (below the VCO's 110 MHz / 8) */
    CHECK_EQ(pm2_pll_compute(231000, &p), -1);  /* (above the RAMDAC's 230 MHz) */
    CHECK_EQ(pm2_pll_compute(0, &p), -1);
}

static void test_640(void)
{
    struct pm2_mode m;
    const char *why = NULL;
    CHECK_EQ(pm2_mode_plan(640, 480, 8, 60, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.px_per_unit, 4);
    CHECK_EQ(m.htotal, 199);                    /* (800 / 4 - 1) */
    CHECK_EQ(m.hg_end, 40);
    CHECK_EQ(m.hb_end, 40);                     /* (160 / 4) */
    CHECK_EQ(m.hs_start, 4);                    /* (16 / 4) */
    CHECK_EQ(m.hs_end, 28);                     /* (112 / 4) */
    CHECK_EQ(m.vtotal, 524);
    CHECK_EQ(m.vb_end, 45);
    CHECK_EQ(m.vs_start, 9);
    CHECK_EQ(m.vs_end, 11);
    CHECK_EQ(m.screen_stride, 80);
    CHECK_EQ(m.video_control, 0x29);
    CHECK_EQ(m.colour_mode, 0x30);
    CHECK_EQ(m.misc_control, 0x0E);             /* (8-bit palette; both syncs negative: inverted) */
    CHECK_EQ(m.pp, 0x0E4);
    CHECK_EQ(m.pitch_bytes, 640);
    CHECK_EQ(m.hz, 60);
    CHECK_EQ(m.pll.m, 197);
    CHECK_EQ(pm2_mode_plan(640, 480, 16, 60, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.htotal, 199);                    /* (Data64: 4 pixels of 16 bits a unit) */
    CHECK_EQ(m.hb_end, 40);
    CHECK_EQ(m.hs_start, 4);
    CHECK_EQ(m.hs_end, 28);
    CHECK_EQ(m.screen_stride, 160);
    CHECK_EQ(m.video_control, 0x10029);
    CHECK_EQ(m.colour_mode, 0xB6);
    CHECK_EQ(pm2_mode_plan(640, 480, 32, 60, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.px_per_unit, 2);
    CHECK_EQ(m.htotal, 399);
    CHECK_EQ(m.hb_end, 80);
    CHECK_EQ(m.hs_start, 8);
    CHECK_EQ(m.hs_end, 56);
    CHECK_EQ(m.screen_stride, 320);
    CHECK_EQ(m.video_control, 0x10029);
    CHECK_EQ(m.colour_mode, 0xB8);
    CHECK_EQ(m.fb_bytes, 1228800);
}

static void test_others(void)
{
    struct pm2_mode m;
    const char *why = NULL;
    CHECK_EQ(pm2_mode_plan(800, 600, 16, 60, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.htotal, 263);                    /* (1056 / 4 - 1) */
    CHECK_EQ(m.hb_end, 64);
    CHECK_EQ(m.hs_start, 10);
    CHECK_EQ(m.hs_end, 42);
    CHECK_EQ(m.vtotal, 627);
    CHECK_EQ(m.vb_end, 28);
    CHECK_EQ(m.vs_start, 0);
    CHECK_EQ(m.vs_end, 4);
    CHECK_EQ(m.misc_control, 0x02);             /* (both syncs positive) */
    CHECK_EQ(m.pll.m, 123);
    CHECK_EQ(m.pp, 0x065);
    CHECK_EQ(pm2_mode_plan(1024, 768, 32, 60, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.htotal, 671);
    CHECK_EQ(m.hb_end, 160);
    CHECK_EQ(m.hs_start, 12);
    CHECK_EQ(m.hs_end, 80);
    CHECK_EQ(m.vtotal, 805);
    CHECK_EQ(m.vb_end, 38);
    CHECK_EQ(m.vs_start, 2);
    CHECK_EQ(m.vs_end, 8);
    CHECK_EQ(m.screen_stride, 512);
    CHECK_EQ(m.fb_bytes, 3u << 20);
    CHECK_EQ(m.misc_control, 0x0E);
    CHECK_EQ(pm2_mode_plan(1024, 768, 8, 60, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.htotal, 335);
    CHECK_EQ(m.hs_start, 6);
    CHECK_EQ(m.hs_end, 40);
    CHECK_EQ(m.hb_end, 80);
    /* TI's worked values (75 Hz, DMT): 640x480x16 VTotal 499, VsStart 0, VsEnd 3, VbEnd 20, ScreenStride 160 (its
       horizontal ones in 32-bit units: X's Data64 halves them); 800x600x32 VTotal 624, VsEnd 3, VbEnd 25, 400 */
    CHECK_EQ(pm2_mode_plan(640, 480, 16, 75, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.vtotal, 499);
    CHECK_EQ(m.vs_start, 0);
    CHECK_EQ(m.vs_end, 3);
    CHECK_EQ(m.vb_end, 20);
    CHECK_EQ(m.screen_stride, 160);
    CHECK_EQ((m.htotal + 1) * 2 - 1, 419);      /* (TI's HTotal in 32-bit units) */
    CHECK_EQ(m.hs_start * 2, 8);
    CHECK_EQ(m.hs_end * 2, 40);
    CHECK_EQ(m.hb_end * 2, 100);
    CHECK_EQ(pm2_mode_plan(800, 600, 32, 75, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.vtotal, 624);
    CHECK_EQ(m.vs_start, 0);
    CHECK_EQ(m.vs_end, 3);
    CHECK_EQ(m.vb_end, 25);
    CHECK_EQ(m.screen_stride, 400);
    CHECK_EQ((m.htotal + 1) * 2 - 1, 1055);
    CHECK_EQ(m.hb_end * 2, 256);
}

/* 15 bits (X.Org's depth 15: RGBA5551, the 16-bit timing) and 24 packed (RGB888; X.Org's Shiftbpp: a value's pixels
   x 3 / 4, halved with Data64: x 3 / 8; ScreenStride the line's bytes / 8) */
static void test_15_24(void)
{
    struct pm2_mode m;
    const char *why = NULL;
    CHECK_EQ(pm2_mode_plan(640, 480, 15, 60, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.px_per_unit, 4);
    CHECK_EQ(m.htotal, 199);
    CHECK_EQ(m.hb_end, 40);
    CHECK_EQ(m.hs_start, 4);
    CHECK_EQ(m.hs_end, 28);
    CHECK_EQ(m.pitch_bytes, 1280);
    CHECK_EQ(m.screen_stride, 160);
    CHECK_EQ(m.video_control, 0x10029);
    CHECK_EQ(m.colour_mode, 0xB4);              /* (TrueColor, RGB, GUI, 5551) */
    CHECK_EQ(pm2_mode_plan(640, 480, 24, 60, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.px_per_unit, 0);
    CHECK_EQ(m.htotal, 299);                    /* (800 x 3 / 8 - 1) */
    CHECK_EQ(m.hg_end, 60);
    CHECK_EQ(m.hb_end, 60);                     /* (160 x 3 / 8) */
    CHECK_EQ(m.hs_start, 6);                    /* (16 x 3 / 8) */
    CHECK_EQ(m.hs_end, 42);                     /* (112 x 3 / 8) */
    CHECK_EQ(m.vtotal, 524);
    CHECK_EQ(m.vb_end, 45);
    CHECK_EQ(m.pitch_px, 640);
    CHECK_EQ(m.pitch_bytes, 1920);
    CHECK_EQ(m.screen_stride, 240);
    CHECK_EQ(m.fb_bytes, 921600);
    CHECK_EQ(m.video_control, 0x10029);
    CHECK_EQ(m.colour_mode, 0xB9);              /* (TrueColor, RGB, GUI, packed 888) */
    CHECK_EQ(m.pll.m, 197);                     /* (the same clock as at 8 bits) */
    CHECK_EQ(pm2_mode_plan(800, 600, 24, 60, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.htotal, 395);                    /* (1056 x 3 / 8 - 1) */
    CHECK_EQ(m.hb_end, 96);
    CHECK_EQ(m.hs_start, 15);
    CHECK_EQ(m.hs_end, 63);
    CHECK_EQ(m.pitch_bytes, 2400);
    CHECK_EQ(m.screen_stride, 300);
    CHECK_EQ(pm2_mode_plan(1024, 768, 24, 60, 4u << 20, &m, &why), 0);
    CHECK_EQ(m.htotal, 503);                    /* (1344 x 3 / 8 - 1) */
    CHECK_EQ(m.hb_end, 120);
    CHECK_EQ(m.hs_start, 9);
    CHECK_EQ(m.hs_end, 60);
    CHECK_EQ(m.pitch_bytes, 3072);
    CHECK_EQ(m.screen_stride, 384);
    CHECK_EQ(m.fb_bytes, 2359296u);
    CHECK_EQ(pm2_mode_plan(1280, 1024, 24, 60, 4u << 20, &m, &why), 0);    /* (3.75 MB: true colour that 32 bits has
                                                                              no room for) */
    CHECK_EQ(m.htotal, 632);                    /* (1688 x 3 / 8 - 1) */
    CHECK_EQ(m.fb_bytes, 3932160u);
}

static void test_limits(void)
{
    struct pm2_mode m;
    struct hal_timing t;
    const char *why = NULL;
    CHECK_EQ(pm2_mode_plan(1280, 1024, 32, 60, 4u << 20, &m, &why), -1);   /* (5 MB) */
    CHECK(why && *why);
    CHECK_EQ(pm2_mode_plan(1280, 1024, 16, 60, 4u << 20, &m, &why), 0);    /* (2.5 MB; 108 MHz) */
    CHECK_EQ(pm2_mode_plan(640, 480, 12, 60, 4u << 20, &m, &why), -1);
    CHECK_EQ(pm2_mode_plan(1600, 1200, 24, 60, 8u << 20, &m, &why), 0);    /* (162 MHz, 5.5 MB: past 4 MB, in 8) */
    CHECK_EQ(pm2_mode_plan(1600, 1200, 24, 60, 4u << 20, &m, &why), -1);
    CHECK_EQ(pm2_mode_plan(640, 480, 8, 61, 4u << 20, &m, &why), -1);      /* (no such DMT mode) */
    CHECK_EQ(hal_timing_dmt(640, 480, 60, 0, &t), 0);
    t.h_front = 18, t.h_back = 46;                                         /* (not whole units) */
    CHECK_EQ(pm2_mode_compute(&t, 8, 4u << 20, &m, &why), -1);
    /* (24 bits: three bytes a pixel in 8-byte units, so every horizontal value a multiple of 8 pixels) */
    CHECK_EQ(hal_timing_dmt(640, 480, 60, 0, &t), 0);
    t.h_front = 20, t.h_back = 44;                                         /* (whole at 16 bits, not at 24) */
    CHECK_EQ(pm2_mode_compute(&t, 16, 4u << 20, &m, &why), 0);
    CHECK_EQ(pm2_mode_compute(&t, 24, 4u << 20, &m, &why), -1);
    CHECK_EQ(hal_timing_dmt(640, 480, 60, 0, &t), 0);
    t.flags |= HAL_T_INTERLACE;
    CHECK_EQ(pm2_mode_compute(&t, 8, 4u << 20, &m, &why), -1);
    CHECK_EQ(hal_timing_dmt(640, 480, 60, 0, &t), 0);
    t.pclk_khz = 300000;
    CHECK_EQ(pm2_mode_compute(&t, 8, 4u << 20, &m, &why), -1);
}

/* bench E's text mode as PM2PROBE read it */
static void card(void)
{
    int i;
    memset(r0, 0, sizeof r0), memset(dac, 0, sizeof dac), memset(sr, 0, sizeof sr), memset(gr, 0, sizeof gr);
    r0[PM2_R0_CHIP_CONFIG >> 2] = 0x26;
    r0[PM2_R0_VCLK_CTL >> 2] = 0x40;
    r0[PM2_R0_BYPASS_MASK >> 2] = 0x69adf30e;
    r0[PM2_R0_FB_WRITE_MASK >> 2] = 0x7fff33fd;
    r0[PM2_R0_SCREEN_BASE >> 2] = 0xfffff;
    r0[PM2_R0_SCREEN_STRIDE >> 2] = 0xffddf;
    r0[PM2_R0_HTOTAL >> 2] = 1599;
    r0[PM2_R0_HG_END >> 2] = 2047;
    r0[PM2_R0_HB_END >> 2] = 1654;
    r0[PM2_R0_VTOTAL >> 2] = 1401;
    r0[PM2_R0_DAC_WRITE_ADDR >> 2] = 0x40;
    r0[PM2_R0_DAC_READ_ADDR >> 2] = 0x40;
    r0[PM2_R0_DAC_PIXEL_MASK >> 2] = 0xFF;
    r0[PM2_R0_DAC_CURSOR_XL >> 2] = 0xD3;
    r0[PM2_R0_DAC_CURSOR_XH >> 2] = 0x04;
    dac[PM2_DAC_PIXCLK_A_M] = 0x1C, dac[PM2_DAC_PIXCLK_A_N] = 0x02, dac[PM2_DAC_PIXCLK_A_P] = 0x0B;
    dac[PM2_DAC_CURSOR_CONTROL] = 0x08;         /* (pm2mode-1's: the RAM address bits 3-2 at 2) */
    r0[PM2_R0_IN_FIFO_SPACE >> 2] = 258;        /* (bench E's room at idle) */
    pm2.fifo_idle = 258;
    sr[PM2_SR_VGA_CONTROL] = 0x4B;
    for (i = 0; i < 768; i++)
        pal[i] = (uint8_t)((i * 7) & 0x3F);
    pm2.vram_bytes = 4u << 20;
    pm2.r0 = r0;
    if (!pm2.fb)
        pm2.fb = (volatile uint8_t *)malloc(pm2.vram_bytes);
    for (i = 0; i < (int)pm2.vram_bytes; i++)
        ((uint8_t *)pm2.fb)[i] = (uint8_t)(i * 13 + (i >> 11));
    norder = nsteps = 0;
    pm2_dead = 0;
    pm2_trace = on_step;
    restoring = unblanked_writes = 0;
    bios_pos = cleared_pos = -1;
    bios_writes_misc = -1;
    clear_w = clear_h = 0;
}

static int fb_intact(void)
{
    int i;
    for (i = 0; i < (int)pm2.vram_bytes; i++)
        if (((uint8_t *)pm2.fb)[i] != (uint8_t)(i * 13 + (i >> 11)))
            return 0;
    return 1;
}

static void test_set_restore(void)
{
    static uint32_t before[0x10000 / 4];
    static uint8_t pal_before[768];
    char why[200];
    int i, vram, masks, unblank;
    card();
    memcpy(before, r0, sizeof before);
    memcpy(pal_before, pal, sizeof pal);
    CHECK_EQ(pm2_set_mode(640, 480, 16), 0);
    CHECK_EQ(pm2_in_mode(), 1);
    CHECK_EQ(engine_inits, 1);
    CHECK_EQ(pm2_vram_saved, 4u << 20);
    {
        /* (the screen's memory black before the GP showed it: the CPU's clear, in the list before the switch) */
        int black = 1;
        for (i = 0; i < 640 * 480 * 2 && black; i++)
            black = ((uint8_t *)pm2.fb)[i] == 0;
        CHECK(black);
        CHECK(step_pos("clear") >= 0 && step_pos("clear") < step_pos("switch"));
    }
    CHECK_EQ(r0[PM2_R0_CHIP_CONFIG >> 2], 0x04);    /* (the SVGA off, PCI retry on) */
    CHECK_EQ(sr[PM2_SR_VGA_CONTROL], 0x43);
    CHECK_EQ(r0[PM2_R0_VIDEO_CONTROL >> 2], 0x10029);
    CHECK_EQ(r0[PM2_R0_VCLK_CTL >> 2], 0x40);
    CHECK_EQ(r0[PM2_R0_BYPASS_MASK >> 2], 0xFFFFFFFFu);
    CHECK_EQ(pos(PM2_R0_FB_WRITE_MASK), -1);    /* (read only: never written directly) */
    CHECK_EQ(r0[PM2_R0_HTOTAL >> 2], 199);
    CHECK_EQ(r0[PM2_R0_SCREEN_STRIDE >> 2], 160);
    CHECK_EQ(r0[PM2_R0_SCREEN_BASE >> 2], 0);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_M], 0xC5);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_N], 0x0E);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_P], 0x0B);
    CHECK_EQ(dac[PM2_DAC_COLOR_MODE], 0xB6);
    CHECK_EQ(dac[PM2_DAC_MISC_CONTROL], 0x0E);  /* (the output on again) */
    CHECK_EQ(pal[3 * 255 + 1], 255);            /* (the 16-bit palette: green 63 << 2 | 3 spread to 255) */
    CHECK(pos(PM2_R0_SCREEN_BASE) > pos(PM2_R0_HG_END));
    CHECK(pos(0x80000000u | PM2_DAC_PIXCLK_A_M) < pos(0x80000000u | PM2_DAC_PIXCLK_A_N));
    CHECK(pos(0x80000000u | PM2_DAC_PIXCLK_A_N) < pos(0x80000000u | PM2_DAC_PIXCLK_A_P));
    CHECK(pos(0x40000000u | PM2_SR_VGA_CONTROL) < pos(PM2_R0_CHIP_CONFIG));
    CHECK(pos(PM2_R0_CHIP_CONFIG) > last_pos(PM2_R0_VIDEO_CONTROL));
    /* blank from the first write (before any timing) until the screen is cleared, on after it */
    CHECK(step_pos("blank") >= 0 && step_pos("blank") < pos(PM2_R0_APERTURE_ONE));
    CHECK(pos(0x80000000u | PM2_DAC_MISC_CONTROL) < pos(PM2_R0_VIDEO_CONTROL));
    CHECK_EQ(clear_w, 640);
    CHECK_EQ(clear_h, 480);
    CHECK_EQ(clear_blank, 1);
    CHECK(last_pos(0x80000000u | PM2_DAC_MISC_CONTROL) > cleared_pos);
    CHECK(step_pos("unblank") > pos(PM2_R0_CHIP_CONFIG));
    /* the restore */
    memset((void *)pm2.fb, 0x5A, 640 * 480 * 2);
    r0[PM2_R0_FB_WRITE_MASK >> 2] = 0xFFFFFFFFu;    /* (what pm2_engine_init's FBHardwareWriteMask left) */
    norder = nsteps = 0;
    restoring = 1;
    pm2_text_mode();
    restoring = 0;
    CHECK_EQ(pm2_in_mode(), 0);
    CHECK_EQ(pm2_restore_mismatches(why, sizeof why), 0);
    CHECK_EQ(pm2_close.checked, 1);
    CHECK_EQ(pm2_close.idle, 1);
    CHECK(step_pos("engine-idle") >= 0);
    for (i = 0; i < (int)(sizeof before / 4); i++)
        if (i != (PM2_R0_DAC_READ_ADDR >> 2)        /* (moved by the palette's reads) */
            && i != (PM2_R0_BYPASS_MASK >> 2) && i != (PM2_R0_FB_WRITE_MASK >> 2))   /* (the masks: all ones) */
            CHECK_EQ(r0[i], before[i]);
    /* the masks every bit written, not put back as read (the CT6610 reads them through the memory's data path) */
    CHECK_EQ(r0[PM2_R0_FB_WRITE_MASK >> 2], 0xFFFFFFFFu);  /* (through the GP's FBHardwareWriteMask) */
    CHECK_EQ(r0[PM2_R0_BYPASS_MASK >> 2], 0xFFFFFFFFu);
    CHECK_EQ(memcmp(pal, pal_before, sizeof pal), 0);
    CHECK_EQ(sr[PM2_SR_VGA_CONTROL], 0x4B);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_M], 0x1C);    /* (TI's power-on clock: the clocks read 0, write-only) */
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_N], 0x02);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_P], 0x0B);
    CHECK_EQ(dac[PM2_DAC_COLOR_MODE], 0x00);
    CHECK_EQ(dac[PM2_DAC_MISC_CONTROL], 0x00);  /* (the output on again) */
    CHECK_EQ(dac[PM2_DAC_CURSOR_CONTROL], 0x08);    /* (as found, though the palette's writes carried into it) */
    CHECK(fb_intact());
    CHECK_EQ(bios_ax, 0x0083);
    /* blank from the restore's first write to the BIOS's return, the output on after it */
    CHECK_EQ(unblanked_writes, 0);
    CHECK_EQ(bios_saw_blank, 1);
    unblank = last_pos(0x80000000u | PM2_DAC_MISC_CONTROL);
    CHECK(bios_pos >= 0 && unblank > bios_pos);
    CHECK(step_pos("blank") >= 0 && step_pos("blank") < step_pos("vram"));
    vram = step_pos("vram"), masks = last_pos(PM2_R0_BYPASS_MASK);
    CHECK(vram >= 0 && masks > vram);           /* (video memory back while the CPU's writes were all through) */
    /* the clock and the RAMDAC before the timing, the VGA after */
    CHECK(pos(0x80000000u | PM2_DAC_PIXCLK_A_M) < pos(PM2_R0_VIDEO_CONTROL));
    CHECK(pos(0x80000000u | PM2_DAC_COLOR_MODE) < pos(PM2_R0_VIDEO_CONTROL));
    CHECK(pos(PM2_R0_VIDEO_CONTROL) < pos(PM2_R0_CHIP_CONFIG));
    CHECK(pos(PM2_R0_CHIP_CONFIG) < pos(0x40000000u | PM2_SR_VGA_CONTROL));
    /* (DACPowerDown doesn't blank the board: what the GP shows cleared black before the clock, video memory back only
       once the VGA's display is on again) */
    CHECK(step_pos("clear") >= 0 && step_pos("clear") < step_pos("clock"));
    CHECK(step_pos("vram") > pos(0x40000000u | PM2_SR_VGA_CONTROL));
    CHECK(last_pos(0x80000000u | PM2_DAC_CURSOR_CONTROL) > step_pos("palette"));
    CHECK(pos(PM2_FB_HARD_WRITE_MASK) >= 0 && pos(PM2_FB_HARD_WRITE_MASK) < step_pos("blank"));
    CHECK(step_pos("bios") > masks);
    CHECK(pos(PM2_R0_SCREEN_BASE) > pos(PM2_R0_HG_END));
    pm2_text_mode();                            /* (twice: nothing) */
    CHECK_EQ(pm2_in_mode(), 0);

    /* a BIOS that writes RAMDAC 1Eh itself: its value kept, bit 0 as found */
    card();
    CHECK_EQ(pm2_set_mode(640, 480, 8), 0);
    bios_writes_misc = 0x01;                    /* (still powered down by the BIOS) */
    restoring = 1;
    pm2_text_mode();
    CHECK_EQ(pm2_bios_misc, 0x01);
    CHECK_EQ(dac[PM2_DAC_MISC_CONTROL], 0x00);
    CHECK_EQ(pm2_restore_mismatches(why, sizeof why), 0);

    /* no BIOS call: still blank through the restore, on at its end */
    card();
    CHECK_EQ(pm2_set_mode(640, 480, 8), 0);
    norder = nsteps = 0;
    bios_ax = 0;
    restoring = 1;
    pm2_text_mode_ex(0);
    CHECK_EQ(bios_ax, 0);
    CHECK_EQ(unblanked_writes, 0);
    CHECK_EQ(dac[PM2_DAC_MISC_CONTROL], 0x00);
    CHECK_EQ(pm2_restore_mismatches(why, sizeof why), 0);
    restoring = 0;

    /* the restore's PLL doesn't lock: said, not compared as a value */
    card();
    CHECK_EQ(pm2_set_mode(640, 480, 16), 0);
    pll_locks = 0;
    pm2_text_mode();
    pll_locks = 1;
    CHECK_EQ(pm2_restore_mismatches(why, sizeof why), 1);
    CHECK(strstr(why, "ClockA-unlocked") != NULL);

    /* the engine busy at the restore: said */
    card();
    CHECK_EQ(pm2_set_mode(640, 480, 16), 0);
    r0[PM2_R0_FIFO_DISCON >> 2] = 0x80000000u;  /* (the GP active) */
    pm2_text_mode();
    CHECK_EQ(pm2_close.idle, 0);
    CHECK(step_pos("engine-not-idle") >= 0);

    /* the engine dead: said; FBWriteMask not compared (the CT6610 reads it as text cells even when healthy) */
    card();
    CHECK_EQ(pm2_set_mode(640, 480, 16), 0);
    r0[PM2_R0_FB_WRITE_MASK >> 2] = 0xFFFFFFFFu;
    pm2_dead = 1;
    pm2_text_mode();
    CHECK_EQ(pm2_close.dead, 1);
    CHECK_EQ(pm2_restore_mismatches(why, sizeof why), 0);
    pm2_dead = 0;

    /* a PLL that locks only with the RAMDAC's output on: the mode set goes on, and says so */
    card();
    pll_needs_output = 1;
    CHECK_EQ(pm2_set_mode(640, 480, 16), 0);
    CHECK(step_pos("pll-locked-only-unblanked") >= 0);
    pll_needs_output = 0;
    pm2_text_mode();

    /* the VGA's ports virtual (an NDOS machine): refused before any write */
    card();
    memcpy(before, r0, sizeof before);
    ports_virtual = 1;
    CHECK_EQ(pm2_set_mode(640, 480, 16), -1);
    ports_virtual = 0;
    CHECK_EQ(pm2_in_mode(), 0);
    CHECK_EQ(norder, 1);                        /* (only the step's own note: nothing written) */
    CHECK(step_pos("ports-virtual: port 3C8h's write didn't reach the RAMDAC (region 0 before, after)") >= 0);
    CHECK_EQ(memcmp(before, r0, sizeof before), 0);

    /* the device's open: the mode set leaves the output off (pm2_keep_blank) until its first frame; pm2_blank */
    card();
    pm2_keep_blank = 1;
    CHECK_EQ(pm2_set_mode(640, 480, 16), 0);
    CHECK(dac[PM2_DAC_MISC_CONTROL] & PM2_MC_DAC_POWER_DOWN);
    CHECK(step_pos("still-blank") >= 0);
    pm2_blank(0);
    CHECK(!(dac[PM2_DAC_MISC_CONTROL] & PM2_MC_DAC_POWER_DOWN));
    pm2_blank(1);
    CHECK(dac[PM2_DAC_MISC_CONTROL] & PM2_MC_DAC_POWER_DOWN);
    pm2_keep_blank = 0;
    pm2_text_mode();
    CHECK(!(dac[PM2_DAC_MISC_CONTROL] & PM2_MC_DAC_POWER_DOWN));    /* (the restore's unblank after the BIOS) */

    /* ChipConfig's VGA bit clear at the first mode set (a program killed in a mode left it so): refused before any
       write, no BIOS call */
    card();
    r0[PM2_R0_CHIP_CONFIG >> 2] = 0x04;
    memcpy(before, r0, sizeof before);
    bios_ax = 0;
    CHECK_EQ(pm2_set_mode(640, 480, 16), -1);
    CHECK_EQ(pm2_in_mode(), 0);
    CHECK_EQ(norder, 1);
    CHECK(step_pos("vga-off: ChipConfig's VGA bit clear at the first mode set (a program killed in a mode?)") >= 0);
    CHECK_EQ(memcmp(before, r0, sizeof before), 0);
    CHECK_EQ(bios_ax, 0);
    pm2_text_mode();                            /* (not in a mode: nothing) */
    CHECK_EQ(bios_ax, 0);

    /* the restore's BIOS call skipped while ChipConfig's VGA bit reads clear after its own write (a found state
       whose VGA was off): the BIOS can't reach the card */
    card();
    {
        struct pm2_state f;
        struct pm2_mode m;
        pm2_state_read(&f);
        f.chip_config &= ~PM2_CC_VGA_ENABLE;
        CHECK_EQ(pm2_mode_plan(640, 480, 16, 60, pm2.vram_bytes, &m, NULL), 0);
        CHECK_EQ(pm2_set_mode_ex(&m, &f), 0);
        bios_ax = 0;
        pm2_text_mode();
        CHECK_EQ(bios_ax, 0);
        CHECK(step_pos("bios-skipped: ChipConfig's VGA bit clear") >= 0);
    }

    /* a PLL that never locks: stopped, everything put back */
    card();
    memcpy(before, r0, sizeof before);
    bios_ax = 0;
    pll_locks = 0;
    engine_inits = 0;
    CHECK_EQ(pm2_set_mode(800, 600, 8), -1);
    pll_locks = 1;
    CHECK_EQ(pm2_in_mode(), 0);
    CHECK_EQ(engine_inits, 0);
    CHECK_EQ(r0[PM2_R0_CHIP_CONFIG >> 2], 0x26);
    CHECK_EQ(sr[PM2_SR_VGA_CONTROL], 0x4B);
    CHECK_EQ(r0[PM2_R0_BYPASS_MASK >> 2], 0xFFFFFFFFu);    /* (every bit writable, not the junk read at start) */
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_M], 0x1C);
    CHECK_EQ(dac[PM2_DAC_MISC_CONTROL], 0x00);  /* (on again after the BIOS's call) */
    CHECK_EQ(bios_ax, 0x0083);
    CHECK(step_pos("pll-unlocked") >= 0);
    CHECK(step_pos("switch") < 0);              /* (stopped before the hand-over) */
}

/* GLOS's own modes (pm2_own_set): pm2_set_mode's writes from a hal_timing, the pitch TI's width or refused, no copy of
   video memory, no BIOS call when the PLL doesn't lock; a second set straight after keeps the state found; the VGA
   showing again (GLOS's guard and BIOS) makes the next set read it afresh; the layer's restore after an own set calls
   the BIOS's mode without 80h (no copy: memory cleared, the fonts loaded) */
static void test_own(void)
{
    struct hal_timing t;
    uint32_t khz = 0;
    const char *why = NULL;
    card();
    CHECK_EQ(pm2_in_mode(), 0);
    CHECK_EQ(hal_timing_dmt(640, 480, 60, 0, &t), 0);
    CHECK_EQ(pm2_own_check(&t, 24, 600, &why), -1);       /* (the checks alone agree with the set, and write nothing) */
    CHECK(why && strstr(why, "TI's table") != NULL);
    CHECK_EQ(pm2_own_check(&t, 24, 640, &why), 0);
    CHECK_EQ(pm2_own_check(&t, 7, 640, &why), -1);
    CHECK_EQ(pm2_in_mode(), 0);
    CHECK_EQ(pm2_own_set(&t, 24, 600, &khz, &why), -1);   /* (600: not TI's width for 640) */
    CHECK(why && strstr(why, "TI's table") != NULL);
    CHECK_EQ(pm2_in_mode(), 0);
    engine_inits = 0;
    CHECK_EQ(pm2_own_set(&t, 24, 640, &khz, &why), 0);
    CHECK_EQ(pm2_in_mode(), 1);
    CHECK_EQ(khz, 25184u);                      /* (X's integer kHz for M 197 N 14 P 3) */
    CHECK_EQ(pm2_vram_saved, 0u);
    CHECK_EQ(engine_inits, 1);
    CHECK_EQ(dac[PM2_DAC_COLOR_MODE], 0xB9);
    CHECK_EQ(r0[PM2_R0_HTOTAL >> 2], 299u);
    CHECK_EQ(r0[PM2_R0_SCREEN_STRIDE >> 2], 240u);
    CHECK_EQ(r0[PM2_R0_CHIP_CONFIG >> 2], 0x04);
    CHECK_EQ(pm2_current()->pitch_bytes, 1920u);
    CHECK_EQ(hal_timing_dmt(800, 600, 60, 0, &t), 0);  /* (another own mode straight after: no text between) */
    CHECK_EQ(pm2_own_set(&t, 16, 800, &khz, &why), 0);
    CHECK_EQ(r0[PM2_R0_SCREEN_STRIDE >> 2], 200u);
    bios_ax = 0;
    pm2_text_mode_ex(1);
    CHECK_EQ(bios_ax, 0x0003);                  /* (no 80h: nothing kept to write back) */
    CHECK_EQ(pm2_in_mode(), 0);
    CHECK_EQ(r0[PM2_R0_CHIP_CONFIG >> 2], 0x26);
    CHECK_EQ(sr[PM2_SR_VGA_CONTROL], 0x4B);
    /* GLOS's own way back (its guard, then its BIOS: not the layer's restore), then another own mode */
    CHECK_EQ(pm2_own_set(&t, 16, 800, &khz, &why), 0);
    r0[PM2_R0_CHIP_CONFIG >> 2] = 0x26, sr[PM2_SR_VGA_CONTROL] = 0x4B;
    CHECK_EQ(pm2_own_set(&t, 8, 800, &khz, &why), 0);
    CHECK_EQ(r0[PM2_R0_CHIP_CONFIG >> 2], 0x04);
    bios_ax = 0;
    pm2_text_mode_ex(0);
    CHECK_EQ(bios_ax, 0u);
    CHECK_EQ(r0[PM2_R0_CHIP_CONFIG >> 2], 0x26);
    /* a PLL that never locks: everything put back, no BIOS call */
    card();
    bios_ax = 0;
    pll_locks = 0;
    CHECK_EQ(pm2_own_set(&t, 16, 800, &khz, &why), -1);
    pll_locks = 1;
    CHECK(why && strstr(why, "PLL") != NULL);
    CHECK_EQ(bios_ax, 0u);
    CHECK_EQ(pm2_in_mode(), 0);
    CHECK_EQ(r0[PM2_R0_CHIP_CONFIG >> 2], 0x26);
    CHECK_EQ(sr[PM2_SR_VGA_CONTROL], 0x4B);
}

/* wait.c: no clock read in the first 256 polls, then one every 64; a jump forward (IRQ 0's ticks caught up) doesn't
   end a wait before its polls are done; a real time-out does end it */
static void test_wait_clock(void)
{
    pm2_wait w = { 0, 0, 0 };
    uint32_t i, reads0 = clock_reads;
    for (i = 0; i < 255; i++)
        CHECK_EQ(pm2_wait_over(&w, 1000, 4000), 0);
    CHECK_EQ(clock_reads, reads0);
    CHECK_EQ(pm2_wait_over(&w, 1000, 4000), 0);            /* (the 256th: the clock started) */
    CHECK_EQ(clock_reads, reads0 + 1);
    clock_jump = 600000;                                    /* (600 ms at once) */
    for (i = 0; i < 1000; i++)
        CHECK_EQ(pm2_wait_over(&w, 1000, 4000), 0);         /* (the time over, but only 1256 polls) */
    CHECK(clock_reads - reads0 <= 1 + 1000 / 64 + 1);
    for (i = 0; i < 2743; i++)
        CHECK_EQ(pm2_wait_over(&w, 1000, 4000), 0);
    for (i = 0; i < 64 && !pm2_wait_over(&w, 1000, 4000); i++)
        ;
    CHECK(i < 64);                                          /* (4000 polls and the time over: done) */
    CHECK(w.polls >= 4000 && w.elapsed >= 1000);
}

static void test_lists(void)
{
    struct pm2_write w[PM2_MAX_WRITES];
    struct pm2_state s;
    struct pm2_mode m;
    uint8_t clk[3];
    memset(&s, 0, sizeof s);
    CHECK_EQ(pm2_mode_plan(1024, 768, 32, 60, 4u << 20, &m, NULL), 0);
    CHECK(pm2_mode_writes(&m, &s, w, PM2_MAX_WRITES) > 0);
    CHECK(pm2_restore_writes(&s, 1, w, PM2_MAX_WRITES) > 0);
    CHECK_EQ(pm2_restore_writes(&s, 1, w, 10), -1);
    /* a read-back that isn't a running PLL: TI's power-on values instead */
    s.clk[0] = 0xFF, s.clk[1] = 0xFF, s.clk[2] = 0xFF;
    CHECK_EQ(pm2_restore_clock(&s, clk), 0);
    CHECK_EQ(clk[0], 0x1C);
    s.clk[0] = 0x1C, s.clk[1] = 0x02, s.clk[2] = 0x0B;
    CHECK_EQ(pm2_restore_clock(&s, clk), 1);
}

int unit_main(void)
{
    test_widths();
    test_pll();
    test_640();
    test_others();
    test_15_24();
    test_limits();
    test_lists();
    test_set_restore();
    test_own();
    test_wait_clock();
    return 0;
}
