/* mclk.c - the Permedia 2's system clock (MClk: the graphics core's and the SGRAM's), measured and set (docs/
 * permedia2.md, "The clock"). TI's HRM: MClk from the RAMDAC's memory clock PLL (indices 30h M, 31h N, 32h P, write
 * only; 33h bit 4 locked: 3.6.28-31), MClk = 14.31818 MHz x M / N / 2^P (5.9.2), its power-on default 50.11 MHz
 * (1Ch, 02h, 02h); MClk's cycle 12 ns at least: 83 MHz the chip's most (8.3.1). Count (region 0 1180h) runs on MClk
 * (3.3.7). The SGRAM's timings are MemConfig's (3.3.4; written, the memory reboots with BootAddress as its mode
 * register: "load the boot address, then change this register to match"), TI's tables for 50 and 66 MHz (4.2).
 *
 * Creative's CT6610: "Permedia2 graphics processor with 83MHZ clock", "4MB 100MHz SGRAM" (Creative's page, AnandTech:
 * the research notes). Its BIOS leaves MClk at the power-on default (PM2PROBE read Count at 50.137 MHz, MemConfig
 * a6002021h: TI's 50 MHz table), Creative's Windows driver raising it; X.Org sets it only on Alpha (80 MHz, Gloria
 * Synergy: X pm2_dac.c). So pm2_mclk_set raises it on request only, to 83 MHz at most, with the SGRAM's timings for
 * 100 MHz parts at that clock set first (and CAS latency 3 above 66 MHz, as TI's -12 table at 66), and puts the
 * power-on clock and the BIOS's timings back (pm2_mclk_restore: the clock first, then the timings) - which is why it
 * refuses unless the clock found is the power-on default: a value it can put back exactly. */
#include "pm2/pm2.h"
#include "pm2/regs_pm2.h"
#include "mga/sys.h"
#include <string.h>

#define MCLK_MAX_KHZ     83000u
#define DEFAULT_M        0x1Cu
#define DEFAULT_N        0x02u
#define DEFAULT_P        0x02u

static int raised;                              /* the clock and timings changed: put back at the restore */
static uint32_t found_mem_config, found_boot;

/* (each Count read between two reads of the host's clock, timed at their middle: a GLOS machine paused between a
   clock read and a Count read would otherwise skew it) */
uint32_t pm2_mclk_measure_khz(uint32_t us)
{
    uint32_t c0, c1, t0a, t0b, t1a, t1b, dt;
    if (!pm2.r0)
        return 0;
    t0a = sys_time_us();
    c0 = pm2_rd(PM2_R0_COUNT);
    t0b = sys_time_us();
    do
        t1a = sys_time_us();
    while (t1a - t0a < us);
    c1 = pm2_rd(PM2_R0_COUNT);
    t1b = sys_time_us();
    dt = (t1a - t0a) + ((t1b - t1a) >> 1) - ((t0b - t0a) >> 1);
    return dt ? (uint32_t)hal_div64((uint64_t)(c1 - c0) * 1000u, dt) : 0;
}

static int lock_wait(uint32_t timeout_us)
{
    pm2_wait w = { 0, 0, 0 };
    sys_delay_us(1000u);
    while (!(pm2_dac_read(PM2_DAC_MEMCLK_STATUS) & PM2_PLL_LOCKED))
        if (pm2_wait_over(&w, timeout_us, PM2_DAC_POLLS_PER_US * timeout_us))
            return -1;
    return 0;
}

static uint8_t pll_now[3] = { DEFAULT_M, DEFAULT_N, DEFAULT_P };     /* (M, N, P as last written: write only) */

static uint32_t pll_khz(const uint8_t v[3])
{
    return v[1] ? (PM2_REF_KHZ * v[0] / v[1]) >> (v[2] & 3u) : 0;
}

/* M, N and P go one at a time, in the order whose in-between clocks stay lowest (raising 50 -> 83 MHz: N, M, P, none
   above 83; lowering: M, P, N, none above 50). P with bit 3 set as X.Org writes it (0x09 for its 80 MHz; TI's HRM
   calls bits 2-7 reserved, the pixel clocks' P has its enable there) */
static void write_pll(uint8_t m, uint8_t n, uint8_t p)
{
    static const uint8_t orders[6][3] = { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 } };
    static const uint8_t index[3] = { PM2_DAC_MEMCLK_M, PM2_DAC_MEMCLK_N, PM2_DAC_MEMCLK_P };
    const uint8_t to[3] = { m, n, (uint8_t)(p & 3u) };
    uint32_t best = 0xFFFFFFFFu;
    unsigned o, k, pick = 0;
    for (o = 0; o < 6; o++) {
        uint8_t v[3];
        uint32_t most = 0;
        memcpy(v, pll_now, 3);
        for (k = 0; k < 3; k++) {
            v[orders[o][k]] = to[orders[o][k]];
            if (pll_khz(v) > most)
                most = pll_khz(v);
        }
        if (most < best)
            best = most, pick = o;
    }
    for (k = 0; k < 3; k++) {
        const unsigned i = orders[pick][k];
        pm2_dac_write(index[i], (uint8_t)(i == 2 ? to[i] | 0x08u : to[i]));
        pll_now[i] = to[i];
    }
}

static uint32_t ceil_ns(uint32_t ns, uint32_t khz)           /* clocks covering ns at khz */
{
    return (uint32_t)hal_div64((uint64_t)ns * khz + 999999u, 1000000u);
}

/* MemConfig for 100 MHz SGRAM at khz, from the BIOS's (banks, burst, bank delay, row charge, block write kept):
   tRCD 30 ns, tRP 30 ns, tRAS 60 ns (a -10 part's), tRC 120 ns (TI's tables' at 50 and 66 MHz), each rounded up to
   clocks (HRM 4.1: the fields hold tRCD - 2, tRP - 1, tRC - 2, tRAS - 3); a read-to-write dead cycle (TI's tables at
   66 MHz); CAS latency 3 above 66 MHz (TI's -12 table at 66: the -10 one keeps 2 there); the refresh period the
   BIOS's in time (its count scaled by the clock, rounded down: TI's HRM gives the count's unit as both 16 and 32
   clocks), and no longer than 15.6 us in 32-clock units */
uint32_t pm2_mclk_mem_config(uint32_t bios, uint32_t khz, int *cas3)
{
    uint32_t rcd = ceil_ns(30, khz), rp = ceil_ns(30, khz), rc = ceil_ns(120, khz), ras = ceil_ns(60, khz);
    uint32_t refresh = (uint32_t)hal_div64((uint64_t)15600u * khz, 1000000u * 32u), v;
    const uint32_t scaled = (uint32_t)hal_div64((uint64_t)((bios >> 22) & 0x7Fu) * khz, 50114u);
    if (scaled && scaled < refresh)
        refresh = scaled;
    *cas3 = khz > 66700u;
    rcd = rcd > 2 ? rcd - 2 : 0, rp = rp > 1 ? rp - 1 : 0, rc = rc > 2 ? rc - 2 : 0, ras = ras > 3 ? ras - 3 : 1;
    if (rcd > 7) rcd = 7;
    if (rp > 7) rp = 7;
    if (rc > 15) rc = 15;
    if (ras > 7) ras = 7;
    if (refresh > 127) refresh = 127;
    v = bios & ~(0x7u | 0xFu << 3 | 0x7u << 7 | 0x7u << 13 | 1u << 16 | 1u << 17 | 0x7Fu << 22);
    v |= rp | rc << 3 | rcd << 7 | ras << 13 | (*cas3 ? 1u << 16 : 0u) | 1u << 17 | refresh << 22;
    return v;
}

int pm2_mclk_set(uint32_t khz, struct pm2_pll *got)
{
    struct pm2_pll pll;
    uint32_t found_khz, cfg, boot, best = 0xFFFFFFFFu;
    unsigned m, n, p;
    int cas3;
    if (!pm2.r0 || pm2_dead || khz > MCLK_MAX_KHZ || khz < 40000u)
        return -1;
    if (!raised) {
        found_khz = pm2_mclk_measure_khz(100000u);
        if (found_khz < 49100u || found_khz > 51100u)       /* (not the power-on 50.11 MHz: can't be put back) */
            return -2;
        found_mem_config = pm2_rd(PM2_R0_MEM_CONFIG), found_boot = pm2_rd(PM2_R0_BOOT_ADDRESS);
        pll_now[0] = DEFAULT_M, pll_now[1] = DEFAULT_N, pll_now[2] = DEFAULT_P;
    }
    /* (the PLL's values at khz or just below it, never above) */
    memset(&pll, 0, sizeof pll);
    for (n = 2; n <= 14; n++)
        for (m = 2; m <= 255; m++) {
            const uint32_t f = PM2_REF_KHZ * m / n;
            if (f < PM2_VCO_MIN_KHZ || f > PM2_VCO_MAX_KHZ)
                continue;
            for (p = 0; p <= 3; p++)
                if ((f >> p) <= khz && khz - (f >> p) < best)
                    best = khz - (f >> p), pll.m = (uint8_t)m, pll.n = (uint8_t)n, pll.p = (uint8_t)p,
                    pll.khz = f >> p, pll.vco_khz = f;
        }
    if (best == 0xFFFFFFFFu || best > 1000u)
        return -1;
    pll.hz = pm2_pll_hz(pll.m, pll.n, pll.p);
    if (pm2_sync(500000u) < 0)
        return -1;
    /* the timings for the new clock first (conservative at the old one), then the clock */
    cfg = pm2_mclk_mem_config(found_mem_config, pll.khz, &cas3);
    boot = (found_boot & ~0x70u) | (cas3 ? 0x30u : 0x20u);     /* (the mode register's CAS latency, bits 6-4) */
    if (cfg != pm2_rd(PM2_R0_MEM_CONFIG) || boot != pm2_rd(PM2_R0_BOOT_ADDRESS)) {
        pm2_wr(PM2_R0_BOOT_ADDRESS, boot);
        pm2_wr(PM2_R0_MEM_CONFIG, cfg);
        sys_delay_us(1000u);
    }
    raised = 1;
    write_pll(pll.m, pll.n, pll.p);
    if (lock_wait(100000u) < 0) {
        (void)pm2_mclk_restore();
        return -1;
    }
    if (got)
        *got = pll;
    if (pm2_trace)
        pm2_trace("mclk-set", pll.khz, cfg);
    return 0;
}

int pm2_mclk_raised(void) { return raised; }

int pm2_mclk_restore(void)
{
    int ok;
    if (!raised || !pm2.r0)
        return 0;
    if (!pm2_dead)
        (void)pm2_sync(500000u);
    write_pll(DEFAULT_M, DEFAULT_N, DEFAULT_P);                 /* (the clock first, then the timings) */
    ok = lock_wait(100000u);
    pm2_wr(PM2_R0_BOOT_ADDRESS, found_boot);
    pm2_wr(PM2_R0_MEM_CONFIG, found_mem_config);
    sys_delay_us(1000u);
    raised = 0;
    if (pm2_trace)
        pm2_trace("mclk-restored", ok == 0, found_mem_config);
    return ok;
}
