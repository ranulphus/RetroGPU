/* test_pm2_mclk.c - the Permedia 2's system clock (hal/src/3dlabs/mclk.c) on a model: Count running at the PLL's
 * frequency against a host clock, the RAMDAC's memory clock registers, MemConfig and BootAddress. The timings for
 * 100 MHz SGRAM at 83 MHz; refused above 83 MHz, or when the clock found isn't the power-on 50.11 MHz; the timings
 * written before the clock is raised, the clock put back before the timings; a PLL that doesn't lock put back. */
#include "unit.h"
#include <math.h>
#include <string.h>
#define PM2_IO
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "mga/sys.h"
#define CHECK_NEAR(a, b, eps) CHECK(fabs((double)(a) - (double)(b)) <= (eps))

pm2_chip pm2;
int pm2_dead;
uint32_t pm2_bios_mem_config, pm2_bios_boot;
int pm2_bios_mem_known;
void (*pm2_trace)(const char *step, uint32_t a, uint32_t b);
static uint32_t r0[0x4000 / 4];
static int wedged, reset_cures, soft_resets, mem_writes_lost;   /* (t15's state: the memory controller's registers read 07xxh, writes lost) */
static uint8_t dac[256];
static uint64_t now_us;
static double count;
static int locks = 1;
static int order[64], norder;                   /* (writes: 1 the timings, 2 the PLL) */
static double most_mhz;                         /* (the highest clock the PLL's registers asked for) */

static double mclk_mhz(void)
{
    return 14.31818 * dac[PM2_DAC_MEMCLK_M] / dac[PM2_DAC_MEMCLK_N] / (double)(1u << (dac[PM2_DAC_MEMCLK_P] & 3u));
}

static int coarse;                              /* (the clock in the BIOS's 54.9 ms ticks: the Open Watcom port's) */
static double host_skew = 1.0;                  /* (the host's clock fast by this) */
uint32_t sys_time_us(void)
{
    uint64_t t;
    now_us += 7;
    count += 7 * mclk_mhz();
    t = (uint64_t)((double)now_us * host_skew);
    return (uint32_t)(coarse ? t - t % 54925u : t);
}
void sys_delay_us(uint32_t us) { now_us += us; count += us * mclk_mhz(); }
uint32_t pm2_pll_hz(uint8_t m, uint8_t n, uint8_t p) { return (uint32_t)(14318180ull * m / n) >> (p & 3u); }
int pm2_wait_over(pm2_wait *w, uint32_t timeout_us, uint32_t min_polls)
{
    (void)min_polls;
    if (!w->polls++)
        w->t0 = sys_time_us();
    return sys_time_us() - w->t0 >= timeout_us;
}
int pm2_sync(uint32_t timeout_us) { (void)timeout_us; return 0; }
uint8_t pm2_dac_read(uint8_t index)
{
    if (index == PM2_DAC_MEMCLK_STATUS)
        return locks ? PM2_PLL_LOCKED : 0;
    return dac[index];
}
void pm2_dac_write(uint8_t index, uint8_t value)
{
    dac[index] = value;
    if (index >= PM2_DAC_MEMCLK_M && index <= PM2_DAC_MEMCLK_P && norder < 64)
        order[norder++] = 2;
    if (index >= PM2_DAC_MEMCLK_M && index <= PM2_DAC_MEMCLK_P && mclk_mhz() > most_mhz)
        most_mhz = mclk_mhz();
}
/* (a mode set, its timing generator running: LineCount from the time, each read a microsecond; the host's clock
   wrong by host_skew, as GLOS's machine gave Glide's runtime) */
static int video_model;
static struct pm2_mode vmode;
int pm2_in_mode(void) { return video_model; }
const struct pm2_mode *pm2_current(void) { return video_model ? &vmode : NULL; }
static uint32_t pm2_rd(uint32_t off)
{
    if (wedged && off >= 0x1000u && off < 0x1200u)
        return 0x0720u + (off & 0x3Fu);
    if (off == PM2_R0_LINE_COUNT && video_model) {
        const double lines = (double)now_us * 1e-6 * (double)vmode.pll.hz / 800.0;
        now_us += 1;
        count += mclk_mhz();
        return (uint32_t)((uint64_t)lines % 525u);
    }
    return off == PM2_R0_COUNT ? (uint32_t)(uint64_t)count : r0[off >> 2];
}
static void pm2_wr(uint32_t off, uint32_t v)
{
    if ((wedged && off >= 0x1000u && off < 0x1200u) || (mem_writes_lost && off == PM2_R0_MEM_CONFIG))
        return;
    r0[off >> 2] = v;
    if ((off == PM2_R0_MEM_CONFIG || off == PM2_R0_BOOT_ADDRESS) && norder < 64)
        order[norder++] = 1;
}

int pm2_soft_reset(void)
{
    soft_resets++;
    if (reset_cures)
        wedged = 0;
    r0[PM2_R0_MEM_CONFIG >> 2] = pm2_bios_mem_config, r0[PM2_R0_BOOT_ADDRESS >> 2] = pm2_bios_boot;
    return 0;
}

#include "../../hal/src/3dlabs/mclk.c"

static void card(void)
{
    memset(r0, 0, sizeof r0);
    dac[PM2_DAC_MEMCLK_M] = 0x1C, dac[PM2_DAC_MEMCLK_N] = 0x02, dac[PM2_DAC_MEMCLK_P] = 0x02;
    r0[PM2_R0_MEM_CONFIG >> 2] = 0xa6002021u, r0[PM2_R0_BOOT_ADDRESS >> 2] = 0x20;
    pm2.r0 = (volatile uint32_t *)r0;
    pm2_dead = 0, locks = 1, norder = 0, most_mhz = 0;
}

static int first(int kind)
{
    int i;
    for (i = 0; i < norder; i++)
        if (order[i] == kind)
            return i;
    return -1;
}

int unit_main(void)
{
    struct pm2_pll pll;
    uint32_t cfg;
    int cas3, i;
    /* the timings for NEC's uPD481850 at 83 MHz from the BIOS's a6002021h (TI's 50 MHz table): the -A12 grade's,
       so either grade is within its sheet */
    cfg = pm2_mclk_mem_config(0xa6002021u, 83000u, &cas3);
    CHECK_EQ(cas3, 1);
    CHECK_EQ(cfg & 7u, 2u);                     /* tRP 36 ns: 3 clocks, less one */
    CHECK_EQ((cfg >> 3) & 15u, 8u);             /* tRC 120 ns: 10 clocks, less two */
    CHECK_EQ((cfg >> 7) & 7u, 1u);              /* tRCD 36 ns: 3 clocks, less two */
    CHECK_EQ((cfg >> 13) & 7u, 4u);             /* tRAS 84 ns: 7 clocks, less three (the -A10's 70 ns: 6) */
    CHECK_EQ((cfg >> 16) & 1u, 1u);             /* CAS 3 above 66 MHz */
    CHECK_EQ((cfg >> 17) & 1u, 1u);             /* the dead cycle */
    CHECK_EQ((cfg >> 22) & 127u, 39u);          /* the BIOS's period: 24 at 50.11 MHz, 39 at 83 */
    CHECK_EQ(cfg & 0xE0000000u, 0xA0000000u);   /* (the banks and burst-of-one kept) */
    CHECK_EQ(cfg, 0xa9c380c2u);
    pm2_mclk_tras_ns = 60;                      /* (28b843e's: 5 clocks) */
    cfg = pm2_mclk_mem_config(0xa6002021u, 83000u, &cas3);
    CHECK_EQ((cfg >> 13) & 7u, 2u);
    pm2_mclk_tras_ns = 0;
    cfg = pm2_mclk_mem_config(0xa6002021u, 66000u, &cas3);
    CHECK_EQ(cas3, 0);                          /* (the -A10's CAS 2 to 15 ns) */
    cfg = pm2_mclk_mem_config(0xa6002021u, 50114u, &cas3);
    CHECK_EQ((cfg >> 22) & 127u, 24u);          /* (the BIOS's refresh at its clock) */
    CHECK((cfg >> 13 & 7u) >= 1u);
    /* the power-on clock measured; by a clock in 54.9 ms ticks too (read at its edges: Glide's runtime, t31) */
    card();
    CHECK_NEAR(pm2_mclk_measure_khz(100000u), 50114, 60);
    coarse = 1;
    for (i = 0; i < 5; i++) {
        now_us += (uint64_t)(i * 17321u);       /* (from anywhere in a tick) */
        CHECK_NEAR(pm2_mclk_measure_khz(50000u), 50114, 60);
        CHECK_NEAR(pm2_mclk_measure_khz(100000u), 50114, 60);
    }
    coarse = 0;
    /* in a mode, by the chip's own frames (htotal x vtotal at the pixel PLL): right whatever the host's clock says
       (the live Screamer Rally's machine, 8% fast) */
    memset(&vmode, 0, sizeof vmode);
    vmode.t.h_active = 640, vmode.t.h_front = 16, vmode.t.h_sync = 96, vmode.t.h_back = 48;
    vmode.t.v_active = 480, vmode.t.v_front = 10, vmode.t.v_sync = 2, vmode.t.v_back = 33;
    vmode.pll.hz = 25184700u;
    r0[PM2_R0_VIDEO_CONTROL >> 2] = 1;
    video_model = 1, host_skew = 1.08;
    CHECK_NEAR(pm2_mclk_measure_khz(50000u), 50114, 60);
    CHECK_NEAR(pm2_mclk_measure_khz(10000u), 50114, 150);
    r0[PM2_R0_VIDEO_CONTROL >> 2] = 0;          /* (the display off: the host's clock, as wrong as it is) */
    CHECK(pm2_mclk_measure_khz(50000u) < 47000u);
    video_model = 0, host_skew = 1.0;
    /* refused above 83 MHz */
    CHECK_EQ(pm2_mclk_set(90000u, &pll), -1);
    CHECK_EQ(norder, 0);
    /* to 83 MHz: the timings first, then the PLL; at or below 83 MHz; Count's rate follows */
    CHECK_EQ(pm2_mclk_set(83000u, &pll), 0);
    CHECK(pll.khz <= 83000u && pll.khz > 82000u);
    CHECK_EQ(pll.n, 2);                         /* (the smallest N within 1%: M 23, N 2, P 1, 82.33 MHz) */
    CHECK_EQ(pll.m, 23);
    CHECK_EQ(pll.p, 1);
    CHECK(most_mhz <= 83.0);                    /* (no write in between asked for more) */
    CHECK_EQ(dac[PM2_DAC_MEMCLK_P] & 0x08u, 0x08u);
    CHECK(first(1) >= 0 && first(1) < first(2));
    CHECK_EQ(r0[PM2_R0_BOOT_ADDRESS >> 2], 0x30u);   /* (CAS 3 in the mode register) */
    CHECK_EQ((r0[PM2_R0_MEM_CONFIG >> 2] >> 16) & 1u, 1u);
    CHECK_NEAR(pm2_mclk_measure_khz(100000u), (double)pll.khz, 100);
    CHECK_EQ(pm2_mclk_raised(), 1);
    /* put back: the PLL first, then the timings; the power-on clock again */
    norder = 0, most_mhz = 0;
    CHECK_EQ(pm2_mclk_restore(), 1);
    CHECK(most_mhz <= 50.2);
    CHECK_NEAR(pm2_mclk_restored_khz, 50114, 100);
    CHECK(first(2) >= 0 && first(2) < first(1));
    CHECK_EQ(r0[PM2_R0_MEM_CONFIG >> 2], 0xa6002021u);
    CHECK_EQ(r0[PM2_R0_BOOT_ADDRESS >> 2], 0x20u);
    CHECK_EQ(dac[PM2_DAC_MEMCLK_M], 0x1C);
    CHECK_EQ(dac[PM2_DAC_MEMCLK_N], 0x02);
    CHECK_EQ(dac[PM2_DAC_MEMCLK_P], 0x0A);
    CHECK_EQ(pm2_mclk_raised(), 0);
    CHECK_EQ(pm2_mclk_restore(), 0);            /* (nothing to put back) */
    /* again: raised and put back twice in one run */
    norder = 0, most_mhz = 0;
    pm2_mclk_n = 12;                            /* (28b843e's PLL: M 139, N 12, P 1) */
    CHECK_EQ(pm2_mclk_set(83000u, &pll), 0);
    CHECK_EQ(pll.n, 12);
    CHECK_EQ(pll.m, 139);
    CHECK(most_mhz <= 83.0);
    CHECK_EQ(pm2_mclk_restore(), 1);
    pm2_mclk_n = 0;
    CHECK_NEAR(pm2_mclk_measure_khz(100000u), 50114, 60);
    /* 66 MHz: CAS 2 kept, BootAddress 20h */
    CHECK_EQ(pm2_mclk_set(66000u, &pll), 0);
    CHECK(pll.khz <= 66000u && pll.khz >= 65340u);
    CHECK_EQ(r0[PM2_R0_BOOT_ADDRESS >> 2], 0x20u);
    CHECK_EQ(pm2_mclk_restore(), 1);
    /* after a soft reset (MemConfig the chip's 259fffff, the clock power-on again): the BIOS's put back, as the first
       map took them - a02ba39 restored 259fffff (bench E, 2026-12-14) */
    card();
    pm2_bios_mem_config = 0xa6002021u, pm2_bios_boot = 0x20, pm2_bios_mem_known = 1;
    CHECK_EQ(pm2_mclk_set(83000u, &pll), 0);
    CHECK_EQ(pm2_mclk_restore(), 1);
    r0[PM2_R0_MEM_CONFIG >> 2] = 0x259fffffu, r0[PM2_R0_BOOT_ADDRESS >> 2] = 0x31u;    /* (the reset's) */
    pm2_mclk_forget();
    CHECK_EQ(pm2_mclk_set(75000u, &pll), 0);
    CHECK_EQ((r0[PM2_R0_MEM_CONFIG >> 2] >> 29) & 3u, 1u);  /* (the BIOS's two banks, not the reset's) */
    CHECK_EQ(pm2_mclk_restore(), 1);
    CHECK_EQ(r0[PM2_R0_MEM_CONFIG >> 2], 0xa6002021u);
    CHECK_EQ(r0[PM2_R0_BOOT_ADDRESS >> 2], 0x20u);
    /* the display's fetches stopped around a change, and on again after */
    card();
    pm2_bios_mem_config = 0xa6002021u, pm2_bios_boot = 0x20, pm2_bios_mem_known = 1;
    r0[PM2_R0_VIDEO_CONTROL >> 2] = 0x29;
    CHECK_EQ(pm2_mclk_set(83000u, &pll), 0);
    CHECK_EQ(r0[PM2_R0_VIDEO_CONTROL >> 2], 0x29u);
    /* a put-back whose writes don't take (t15): read back, the soft reset, written again: recovered (2) */
    wedged = 1, reset_cures = 1, soft_resets = 0;
    CHECK_EQ(pm2_mclk_restore(), 2);
    CHECK_EQ(soft_resets, 1);
    CHECK(pm2_mclk_trouble != NULL);
    CHECK_EQ(r0[PM2_R0_MEM_CONFIG >> 2], 0xa6002021u);
    /* the same where the reset doesn't cure it: -1 (a power cycle) */
    wedged = 0;
    CHECK_EQ(pm2_mclk_set(83000u, &pll), 0);
    wedged = 1, reset_cures = 0, soft_resets = 0;
    CHECK_EQ(pm2_mclk_restore(), -1);
    CHECK_EQ(soft_resets, 1);
    wedged = 0;
    /* a wedged controller found at a raise (Count unreadable): refused */
    card();
    wedged = 1;
    CHECK_EQ(pm2_mclk_set(83000u, &pll), -2);
    wedged = 0;
    /* a raise whose MemConfig write doesn't take: -3, put back */
    card();
    mem_writes_lost = 1;
    CHECK_EQ(pm2_mclk_set(83000u, &pll), -3);
    CHECK_EQ(pm2_mclk_raised(), 0);
    mem_writes_lost = 0;
    pm2_bios_mem_known = 0;
    /* a clock found other than the power-on one: refused (it couldn't be put back) */
    card();
    dac[PM2_DAC_MEMCLK_M] = 0x2E;               /* (~82 MHz, as a BIOS might leave it) */
    CHECK_EQ(pm2_mclk_set(83000u, &pll), -2);
    CHECK_EQ(norder, 0);
    /* a PLL that doesn't lock: everything put back */
    card();
    locks = 0;
    CHECK_EQ(pm2_mclk_set(83000u, &pll), -1);
    CHECK_EQ(r0[PM2_R0_MEM_CONFIG >> 2], 0xa6002021u);
    CHECK_EQ(dac[PM2_DAC_MEMCLK_M], 0x1C);
    CHECK_EQ(pm2_mclk_raised(), 0);
    locks = 1;
    /* the default (the owner, 2026-12-14): 75 MHz on the proven CT6610 only; 83 asked for; 0 or 50 keep the power-on
       clock; outside 40-83 refused */
    {
        int dflt, refused;
        CHECK_EQ(pm2_mclk_choose(NULL, 1, &dflt, &refused), 75u);
        CHECK(dflt == 1 && refused == 0);
        CHECK_EQ(pm2_mclk_choose("", 1, &dflt, &refused), 75u);
        CHECK_EQ(pm2_mclk_choose(NULL, 0, &dflt, &refused), 0u);
        CHECK(dflt == 0 && refused == 0);
        CHECK_EQ(pm2_mclk_choose("83", 0, &dflt, &refused), 83u);
        CHECK(dflt == 0 && refused == 0);
        CHECK_EQ(pm2_mclk_choose("83", 1, &dflt, &refused), 83u);
        CHECK_EQ(pm2_mclk_choose("50", 1, &dflt, &refused), 0u);
        CHECK(refused == 0);
        CHECK_EQ(pm2_mclk_choose("0", 1, &dflt, &refused), 0u);
        CHECK_EQ(pm2_mclk_choose("66", 1, &dflt, &refused), 66u);
        CHECK_EQ(pm2_mclk_choose("84", 1, &dflt, &refused), 0u);
        CHECK(refused == 1);
        CHECK_EQ(pm2_mclk_choose("39", 1, &dflt, &refused), 0u);
        CHECK(refused == 1);
        pm2_bios_mem_config = 0xa6002021u, pm2_bios_boot = 0x20, pm2_bios_mem_known = 1;
        CHECK_EQ(pm2_mclk_proven(0x100F1102u), 1);
        CHECK_EQ(pm2_mclk_proven(0x00011102u), 0);                  /* (another subsystem) */
        pm2_bios_mem_config = 0xa8c380bau;                          /* (the BIOS's MemConfig not the CT6610's) */
        CHECK_EQ(pm2_mclk_proven(0x100F1102u), 0);
        pm2_bios_mem_config = 0xa6002021u, pm2_bios_boot = 0x30;
        CHECK_EQ(pm2_mclk_proven(0x100F1102u), 0);
        pm2_bios_boot = 0x20, pm2_bios_mem_known = 0;
        CHECK_EQ(pm2_mclk_proven(0x100F1102u), 0);
        pm2_bios_mem_known = 1;
        CHECK_EQ(pm2_mclk_set(75000u, &pll), 0);                    /* (the default's PLL and timings) */
        CHECK(pll.m == 52 && pll.n == 5 && pll.p == 1);
        CHECK_EQ(r0[PM2_R0_MEM_CONFIG >> 2], 0xa8c380bau);
        CHECK_EQ(pm2_mclk_restore(), 1);
    }
    /* a clock left raised (a hang, a warm boot keeping the PLL; the BIOS wrote its own MemConfig): put back first by
       GLOS's guard's sequence, read back, then the raise works; the writes' order keeps the clock at or under where it
       was. From 74.45 and from 82.33 MHz (this layer's raises, the order known), and from a clock not this layer's
       (GLOS's order, M, P, N) */
    {
        static const uint8_t left[3][3] = { { 52, 5, 1 }, { 23, 2, 1 }, { 0x2E, 2, 2 } };
        static const double most[3] = { 74.5, 82.4, 999.0 };
        int k;
        for (k = 0; k < 3; k++) {
            card();
            pm2_bios_mem_config = 0xa6002021u, pm2_bios_boot = 0x20, pm2_bios_mem_known = 1;
            dac[PM2_DAC_MEMCLK_M] = left[k][0], dac[PM2_DAC_MEMCLK_N] = left[k][1];
            dac[PM2_DAC_MEMCLK_P] = (uint8_t)(left[k][2] | 8u);
            CHECK(pm2_mclk_measure_khz(100000u) > 60000u);
            CHECK_EQ(pm2_mclk_set(75000u, &pll), -2);               /* (as before: refused) */
            norder = 0, most_mhz = 0;
            CHECK_EQ(pm2_mclk_power_on(), 0);
            if (most_mhz > most[k])
                printf("from %u/%u/%u: %.2f MHz between\n", left[k][0], left[k][1], left[k][2], most_mhz);
            CHECK(most_mhz <= most[k]);
            CHECK(first(2) >= 0 && first(2) < first(1));            /* (the clock first, then the timings) */
            CHECK_EQ(dac[PM2_DAC_MEMCLK_M], 0x1C);
            CHECK_EQ(dac[PM2_DAC_MEMCLK_N], 0x02);
            CHECK_EQ(dac[PM2_DAC_MEMCLK_P], 0x0A);
            CHECK_EQ(r0[PM2_R0_MEM_CONFIG >> 2], 0xa6002021u);
            CHECK_EQ(r0[PM2_R0_BOOT_ADDRESS >> 2], 0x20u);
            CHECK_NEAR(pm2_mclk_measure_khz(100000u), 50114, 60);
            CHECK_EQ(pm2_mclk_raised(), 0);
            CHECK_EQ(pm2_mclk_set(75000u, &pll), 0);
            CHECK_EQ(pm2_mclk_power_on(), -1);                      /* (raised by this program: not touched) */
            CHECK_EQ(pm2_mclk_restore(), 1);
        }
        /* a PLL that won't lock: -1, said */
        card();
        dac[PM2_DAC_MEMCLK_M] = 52, dac[PM2_DAC_MEMCLK_N] = 5, dac[PM2_DAC_MEMCLK_P] = 9;
        locks = 0;
        CHECK_EQ(pm2_mclk_power_on(), -1);
        locks = 1;
        /* the BIOS's settings unknown: nothing done */
        card();
        pm2_bios_mem_known = 0;
        dac[PM2_DAC_MEMCLK_M] = 52, dac[PM2_DAC_MEMCLK_N] = 5, dac[PM2_DAC_MEMCLK_P] = 9;
        norder = 0;
        CHECK_EQ(pm2_mclk_power_on(), -1);
        CHECK_EQ(norder, 0);
    }
    return 0;
}
