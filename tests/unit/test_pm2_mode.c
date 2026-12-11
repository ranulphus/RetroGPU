/* The Permedia 2's mode setter (hal/src/pm2/mode.c; docs/permedia2.md, PM1): TI's table of widths; the pixel PLL
 * (X.Org's search: 25.175 MHz to M 197 N 14 P 3, the nearest of every M, N and P in its ranges, the refusals); DMT's
 * 640x480, 800x600 and 1024x768 at 60 Hz in X.Org's units at 8, 16 and 32 bits; TI's worked 640x480x16 and
 * 800x600x32 75 Hz values (the vertical ones and the strides, the units' choice being X's); the limits; and the
 * mode set and its restore on a card of registers: the order (ScreenBase after HgEnd, the PLL's M N P, SR05 before
 * ChipConfig going in and after it coming back, video memory back before the masks), every register as found
 * afterwards, the BIOS's call last, and a PLL that never locks putting everything back. */
#include "unit.h"
#include <stdint.h>
#include <stdlib.h>

#define PM2_IO
#include "pm2/pm2.h"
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

static uint32_t pm2_rd(uint32_t off) { return r0[(off & 0xFFFFu) >> 2]; }
static void pm2_wr(uint32_t off, uint32_t v)
{
    note(off);
    r0[(off & 0xFFFFu) >> 2] = v;
}

pm2_chip pm2;
int pm2_dead;
void (*pm2_trace)(const char *step, uint32_t a, uint32_t b);
uint8_t pm2_dac_read(uint8_t index)
{
    if (index == PM2_DAC_PIXCLK_STATUS)
        return pll_locks ? 0xF4 : 0xE4;
    return dac[index];
}
void pm2_dac_write(uint8_t index, uint8_t value)
{
    note(0x80000000u | index);
    dac[index] = value;
}
void pm2_palette_read(uint8_t rgb[768]) { memcpy(rgb, pal, 768); }
void pm2_palette_write(const uint8_t rgb[768]) { memcpy(pal, rgb, 768); }
uint8_t pm2_sr_read(uint8_t index) { return sr[index]; }
void pm2_sr_write(uint8_t index, uint8_t value)
{
    note(0x40000000u | index);
    sr[index] = value;
}
uint8_t pm2_gr_read(uint8_t index) { return gr[index]; }
void pm2_gr_write(uint8_t index, uint8_t value) { gr[index] = value; }
int pm2_sync(uint32_t timeout_us) { (void)timeout_us; return 0; }
int pm2_fifo_wait(unsigned n) { (void)n; return 0; }
void pm2_engine_init(void) { engine_inits++; }
uint32_t sys_time_us(void) { return now_us += 7; }
void sys_delay_us(uint32_t us) { now_us += us; }
void *sys_real_ptr(uint16_t seg, uint16_t off) { (void)seg, (void)off; return &bda_mode; }
int sys_rm_int(uint8_t intno, sys_rmregs *r)
{
    if (intno == 0x10)
        bios_ax = r->eax;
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

#include "../../hal/src/pm2/mode.c"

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

static void test_limits(void)
{
    struct pm2_mode m;
    struct hal_timing t;
    const char *why = NULL;
    CHECK_EQ(pm2_mode_plan(1280, 1024, 32, 60, 4u << 20, &m, &why), -1);   /* (5 MB) */
    CHECK(why && *why);
    CHECK_EQ(pm2_mode_plan(1280, 1024, 16, 60, 4u << 20, &m, &why), 0);    /* (2.5 MB; 108 MHz) */
    CHECK_EQ(pm2_mode_plan(640, 480, 24, 60, 4u << 20, &m, &why), -1);
    CHECK_EQ(pm2_mode_plan(640, 480, 8, 61, 4u << 20, &m, &why), -1);      /* (no such DMT mode) */
    CHECK_EQ(hal_timing_dmt(640, 480, 60, 0, &t), 0);
    t.h_front = 18, t.h_back = 46;                                         /* (not whole units) */
    CHECK_EQ(pm2_mode_compute(&t, 8, 4u << 20, &m, &why), -1);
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
    int i, vram, masks;
    card();
    memcpy(before, r0, sizeof before);
    memcpy(pal_before, pal, sizeof pal);
    CHECK_EQ(pm2_set_mode(640, 480, 16), 0);
    CHECK_EQ(pm2_in_mode(), 1);
    CHECK_EQ(engine_inits, 1);
    CHECK_EQ(pm2_vram_saved, 4u << 20);
    CHECK_EQ(r0[PM2_R0_CHIP_CONFIG >> 2], 0x04);    /* (the SVGA off, PCI retry on) */
    CHECK_EQ(sr[PM2_SR_VGA_CONTROL], 0x43);
    CHECK_EQ(r0[PM2_R0_VIDEO_CONTROL >> 2], 0x10029);
    CHECK_EQ(r0[PM2_R0_VCLK_CTL >> 2], 0x40);
    CHECK_EQ(r0[PM2_R0_BYPASS_MASK >> 2], 0xFFFFFFFFu);
    CHECK_EQ(r0[PM2_R0_FB_WRITE_MASK >> 2], 0xFFFFFFFFu);
    CHECK_EQ(r0[PM2_R0_HTOTAL >> 2], 199);
    CHECK_EQ(r0[PM2_R0_SCREEN_STRIDE >> 2], 160);
    CHECK_EQ(r0[PM2_R0_SCREEN_BASE >> 2], 0);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_M], 0xC5);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_N], 0x0E);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_P], 0x0B);
    CHECK_EQ(dac[PM2_DAC_COLOR_MODE], 0xB6);
    CHECK_EQ(dac[PM2_DAC_MISC_CONTROL], 0x0E);
    CHECK_EQ(pal[3 * 255 + 1], 255);            /* (the 16-bit palette: green 63 << 2 | 3 spread to 255) */
    CHECK(pos(PM2_R0_SCREEN_BASE) > pos(PM2_R0_HG_END));
    CHECK(pos(0x80000000u | PM2_DAC_PIXCLK_A_M) < pos(0x80000000u | PM2_DAC_PIXCLK_A_N));
    CHECK(pos(0x80000000u | PM2_DAC_PIXCLK_A_N) < pos(0x80000000u | PM2_DAC_PIXCLK_A_P));
    CHECK(pos(0x40000000u | PM2_SR_VGA_CONTROL) < pos(PM2_R0_CHIP_CONFIG));
    CHECK(pos(PM2_R0_CHIP_CONFIG) > last_pos(PM2_R0_VIDEO_CONTROL));
    /* the restore */
    memset((void *)pm2.fb, 0x5A, 640 * 480 * 2);
    norder = nsteps = 0;
    pm2_text_mode();
    CHECK_EQ(pm2_in_mode(), 0);
    CHECK_EQ(pm2_restore_mismatches(why, sizeof why), 0);
    for (i = 0; i < (int)(sizeof before / 4); i++)
        if (i != (PM2_R0_DAC_READ_ADDR >> 2))       /* (moved by the palette's reads) */
            CHECK_EQ(r0[i], before[i]);
    CHECK_EQ(memcmp(pal, pal_before, sizeof pal), 0);
    CHECK_EQ(sr[PM2_SR_VGA_CONTROL], 0x4B);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_M], 0x1C);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_N], 0x02);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_P], 0x0B);
    CHECK_EQ(dac[PM2_DAC_COLOR_MODE], 0x00);
    CHECK_EQ(dac[PM2_DAC_MISC_CONTROL], 0x00);
    CHECK(fb_intact());
    CHECK_EQ(bios_ax, 0x0083);
    vram = step_pos("vram"), masks = last_pos(PM2_R0_BYPASS_MASK);
    CHECK(vram >= 0 && masks > vram);           /* (video memory back while the CPU's writes were all through) */
    CHECK(pos(PM2_R0_CHIP_CONFIG) < pos(0x40000000u | PM2_SR_VGA_CONTROL));
    CHECK(step_pos("bios") > masks);
    CHECK(pos(PM2_R0_SCREEN_BASE) > pos(PM2_R0_HG_END));
    pm2_text_mode();                            /* (twice: nothing) */
    CHECK_EQ(pm2_in_mode(), 0);

    /* a PLL that never locks: stopped, everything put back */
    card();
    memcpy(before, r0, sizeof before);
    bios_ax = 0;
    pll_locks = 0;
    CHECK_EQ(pm2_set_mode(800, 600, 8), -1);
    pll_locks = 1;
    CHECK_EQ(pm2_in_mode(), 0);
    CHECK_EQ(engine_inits, 1);
    CHECK_EQ(r0[PM2_R0_CHIP_CONFIG >> 2], 0x26);
    CHECK_EQ(sr[PM2_SR_VGA_CONTROL], 0x4B);
    CHECK_EQ(r0[PM2_R0_BYPASS_MASK >> 2], 0x69adf30e);
    CHECK_EQ(dac[PM2_DAC_PIXCLK_A_M], 0x1C);
    CHECK_EQ(bios_ax, 0x0083);
    CHECK(step_pos("pll-unlocked") >= 0);
    CHECK(step_pos("switch") < 0);              /* (stopped before the hand-over) */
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
    test_limits();
    test_lists();
    test_set_restore();
    return 0;
}
