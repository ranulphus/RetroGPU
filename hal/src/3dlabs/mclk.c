/* mclk.c - the Permedia 2's system clock (MClk: the graphics core's and the SGRAM's), measured and set (docs/
 * 3dlabs.md, "The clock"). TI's HRM: MClk from the RAMDAC's memory clock PLL (indices 30h M, 31h N, 32h P, write
 * only; 33h bit 4 locked: 3.6.28-31), MClk = 14.31818 MHz x M / N / 2^P (5.9.2), its power-on default 50.11 MHz
 * (1Ch, 02h, 02h); MClk's cycle 12 ns at least: 83 MHz the chip's most (8.3.1). Count (region 0 1180h) runs on MClk
 * (3.3.7). The SGRAM's timings are MemConfig's (3.3.4; written, the memory reboots with BootAddress as its mode
 * register: "load the boot address, then change this register to match"), TI's tables for 50 and 66 MHz (4.2).
 *
 * Creative's CT6610: "Permedia2 graphics processor with 83MHZ clock", "4MB 100MHz SGRAM" (Creative's page, AnandTech:
 * the research notes). Its BIOS leaves MClk at the power-on default (PM2PROBE read Count at 50.137 MHz, MemConfig
 * a6002021h: TI's 50 MHz table), Creative's Windows driver raising it; X.Org sets it only on Alpha (80 MHz, Gloria
 * Synergy: X pm2_dac.c). So pm2_mclk_set raises it when a caller asks (DOS-GL's device: 75 MHz by default on the
 * CT6610 it's proven on, 83 when asked: pm2_mclk_choose), to 83 MHz at most, with the SGRAM's timings for 100 MHz
 * parts at that clock set first (and CAS latency 3 above 66 MHz, as TI's -12 table at 66), and puts the power-on
 * clock and the BIOS's timings back (pm2_mclk_restore: the clock first, then the timings) - which is why it refuses
 * unless the clock found is the power-on default: a value it can put back exactly. A clock found raised by a program
 * that never put it back is put back first where the board is known (pm2_mclk_power_on). */
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "mga/sys.h"
#include <string.h>

#define MCLK_MAX_KHZ     83000u
#define DEFAULT_M        0x1Cu
#define DEFAULT_N        0x02u
#define DEFAULT_P        0x02u

/* (PM2FILL's overrides for A/B runs: the row-active time in ns, and the PLL's N; 0 = the defaults below) */
unsigned pm2_mclk_tras_ns, pm2_mclk_n;
uint32_t pm2_mclk_restored_khz;                 /* (the last restore: Count's rate after it, 0 none or not measured) */

static int raised;                              /* the clock and timings changed: put back at the restore */
const char *pm2_mclk_trouble;                   /* (the last change's read-back that failed, for a log line; NULL fine) */

/* The display's fetches stopped around a change of the memory clock and the memory's reboot (VideoControl's enable
   off; the GP synced before): t15 (bench E, 2026-12-14) put 83 MHz back to 50 after 120 s with the display reading
   the memory meanwhile, and the memory controller's registers answered with text cells (07xxh) until a power cycle.
   Nothing reads the SGRAM while its clock and its mode register change. A few milliseconds without the picture. */
static uint32_t video_off(void)
{
    const uint32_t v = pm2_rd(PM2_R0_VIDEO_CONTROL);
    if (v & 1u) {
        pm2_wr(PM2_R0_VIDEO_CONTROL, v & ~1u);
        sys_delay_us(100u);
    }
    return v;
}

static void video_on(uint32_t v)
{
    if (v & 1u)
        pm2_wr(PM2_R0_VIDEO_CONTROL, v);
}

/* The change read back: MemConfig and BootAddress as written, Count's rate within 3% of khz (10 ms). 0, or -1 with
   pm2_mclk_trouble saying which */
static int verify(uint32_t cfg, uint32_t boot, uint32_t khz)
{
    static char why[96];
    const uint32_t mc = pm2_rd(PM2_R0_MEM_CONFIG), ba = pm2_rd(PM2_R0_BOOT_ADDRESS), got = pm2_mclk_measure_khz(10000u);
    if (pm2_trace)
        pm2_trace("mclk-verify", mc, got);
    if (mc == cfg && ba == boot && got + khz / 33u >= khz && got <= khz + khz / 33u)
        return 0;
    {
        static const char hex[] = "0123456789abcdef";
        char *o = why;
        const char *t = "MemConfig ";
        int k;
        while (*t)
            *o++ = *t++;
        for (k = 28; k >= 0; k -= 4)
            *o++ = hex[(mc >> k) & 15u];
        t = mc == cfg ? " (as written)" : " (not as written)";
        while (*t)
            *o++ = *t++;
        t = ba == boot ? ", BootAddress as written" : ", BootAddress not as written";
        while (*t)
            *o++ = *t++;
        t = got + khz / 33u >= khz && got <= khz + khz / 33u ? ", Count's rate right" : ", Count's rate wrong";
        while (*t)
            *o++ = *t++;
        *o = 0;
    }
    pm2_mclk_trouble = why;
    return -1;
}
static uint32_t found_mem_config, found_boot;

/* (each Count read between two reads of the host's clock, timed at their middle: a GLOS machine paused between a
   clock read and a Count read would otherwise skew it; and each just after the clock moved on: a clock in coarse steps
   - the Open Watcom port's, the BIOS's 54.9 ms tick: Glide's runtime read 49.887 MHz, t31 - is then read at its
   edges, its steps whole in the time measured. A clock in microseconds moves at once.) */
/* MClk against the chip's own video timing (a layer's mode set, the timing generator running): Count over whole
   frames, each htotal x vtotal pixels of the pixel PLL this layer set (from 14.31818 MHz exactly). Nothing of the
   host's: in a GLOS machine Glide's runtime's clock, the BIOS's tick, read 8% fast (54.3 MHz for 50.1, the live
   Screamer Rally, 2026-12-14), and DJGPP's uclock can leap there. A frame starts where LineCount drops by more than
   half the frame (0 at the blank). 0: not measurable so (no mode, the display off, LineCount not moving) */
static uint32_t by_frames(uint32_t us)
{
    const struct pm2_mode *m = pm2_in_mode() ? pm2_current() : NULL;
    uint32_t ht, vt, frame_us, frames, c0, c1, n, k;
    unsigned prev, v;
    if (!m || !m->pll.hz || !(pm2_rd(PM2_R0_VIDEO_CONTROL) & 1u))
        return 0;
    ht = hal_timing_htotal(&m->t), vt = hal_timing_vtotal(&m->t);
    if (!ht || !vt || ht * vt > 4000000u)
        return 0;
    frame_us = (uint32_t)hal_div64((uint64_t)ht * vt * 1000000u, m->pll.hz);
    frames = frame_us ? (us + frame_us - 1u) / frame_us : 0;
    if (!frames)
        frames = 1;
    if ((uint64_t)ht * vt * frames * 1000u > 0xFFFFFFFFu)
        frames = 0xFFFFFFFFu / (ht * vt * 1000u);   /* (32 bits: ht x vt is 4,000,000 at most; no libgcc division
                                                   in GLOS's kernel) */
    if (!frames)
        return 0;
    prev = pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu;
    for (n = 0;; prev = v) {                    /* (to a frame's start) */
        v = pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu;
        if (v < prev && prev - v > vt / 2u)
            break;
        if (++n > 400000u)
            return 0;                           /* (LineCount not running) */
    }
    c0 = pm2_rd(PM2_R0_COUNT);
    for (k = 0, n = 0, prev = v; k < frames; prev = v) {
        v = pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu;
        if (v < prev && prev - v > vt / 2u)
            k++;
        if (++n > 400000u * frames)
            return 0;
    }
    c1 = pm2_rd(PM2_R0_COUNT);
    return (uint32_t)hal_div64((uint64_t)(c1 - c0) * m->pll.hz, ht * vt * frames * 1000u);
}

uint32_t pm2_mclk_measure_khz(uint32_t us)
{
    uint32_t c0, c1, t0a, t0b, t1a, t1b, dt, e, n = 0;
    if (!pm2.r0)
        return 0;
    if ((dt = by_frames(us)) != 0)
        return dt;
    e = sys_time_us();
    while ((t0a = sys_time_us()) == e && ++n < 100000000u)    /* (bounded: a clock that never moves) */
        ;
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
static int pll_unknown;                         /* (pm2_mclk_power_on: what the PLL holds isn't known) */

static void write_pll(uint8_t m, uint8_t n, uint8_t p)
{
    static const uint8_t orders[6][3] = { { 0, 1, 2 }, { 0, 2, 1 }, { 1, 0, 2 }, { 1, 2, 0 }, { 2, 0, 1 }, { 2, 1, 0 } };
    static const uint8_t index[3] = { PM2_DAC_MEMCLK_M, PM2_DAC_MEMCLK_N, PM2_DAC_MEMCLK_P };
    uint8_t to[3];
    uint32_t best = 0xFFFFFFFFu;
    unsigned o, k, pick = 1;                    /* (unknown: GLOS's guard's order, M, P, N, proven on the card) */
    to[0] = m, to[1] = n, to[2] = (uint8_t)(p & 3u);
    for (o = 0; o < 6 && !pll_unknown; o++) {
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
    pll_unknown = 0;
}

static uint32_t ceil_ns(uint32_t ns, uint32_t khz)           /* clocks covering ns at khz */
{
    return (uint32_t)hal_div64((uint64_t)ns * khz + 999999u, 1000000u);
}

/* MemConfig for the CT6610's SGRAM at khz, from the BIOS's (banks, burst, bank delay, row charge, block write kept).
   The owner read NEC 10 ns parts: the uPD481850 (8 Mbit, 128K x 32 x 2 banks), whose -A10 grade needs tCK 10 ns at
   CAS latency 3 and 15 ns at 2 (so CAS 3 above 66.7 MHz), tRCD 30, tRP 30, tRAS 70, tRC 100 ns, 1,024 refreshes in
   16 ms (NEC M12052EJ4V0DS00, 1997: Synchronous and Asynchronous Characteristics). The -A12 grade's tRCD and tRP
   36, tRAS 84, tRC 120 ns are used, so either grade is within its sheet (at 83 MHz one clock more of tRAS than the
   -A10 needs; 28b843e's 60 ns tRAS was under both). Each rounded up to clocks (HRM 4.1: the fields hold tRCD - 2,
   tRP - 1, tRC - 2, tRAS - 3); a read-to-write dead cycle (TI's tables at 66 MHz); the refresh period the BIOS's in
   time (its count scaled by the clock, rounded down), no longer than 15.6 us counted in 32 clocks: TI's HRM gives
   the count's unit as 32 clocks (3.3.4) and as 16 (4.1.8, and TI's own tables, 48 at 50 MHz and 65 at 66, are
   15.4 us in 16s), so the period is 15.1 us or 7.5 us at 83 MHz, both within the part's 15.6 us */
uint32_t pm2_mclk_mem_config(uint32_t bios, uint32_t khz, int *cas3)
{
    uint32_t rcd = ceil_ns(36, khz), rp = ceil_ns(36, khz), rc = ceil_ns(120, khz);
    uint32_t ras = ceil_ns(pm2_mclk_tras_ns ? pm2_mclk_tras_ns : 84u, khz);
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

/* (the PLL's values at khz or just below it, never above: the smallest N within 1% below, as TI's power-on N 2 (the
   reference divided by less: a faster phase detector), else the nearest; pm2_mclk_n: that N only. 0, or -1: nothing
   within 2.5%) */
static int search(uint32_t khz, struct pm2_pll *pll)
{
    uint32_t best = 0xFFFFFFFFu;
    unsigned m, n, p;
    memset(pll, 0, sizeof *pll);
    for (n = pm2_mclk_n ? pm2_mclk_n : 2; n <= (pm2_mclk_n ? pm2_mclk_n : 14u) && best > khz / 100u; n++)
        for (m = 2; m <= 255; m++) {
            const uint32_t f = PM2_REF_KHZ * m / n;
            if (f < PM2_VCO_MIN_KHZ || f > PM2_VCO_MAX_KHZ)
                continue;
            for (p = 0; p <= 3; p++)
                if ((f >> p) <= khz && khz - (f >> p) < best)
                    best = khz - (f >> p), pll->m = (uint8_t)m, pll->n = (uint8_t)n, pll->p = (uint8_t)p,
                    pll->khz = f >> p, pll->vco_khz = f;
        }
    if (best == 0xFFFFFFFFu || best > khz / 40u)
        return -1;
    pll->hz = pm2_pll_hz(pll->m, pll->n, pll->p);
    return 0;
}

int pm2_mclk_set(uint32_t khz, struct pm2_pll *got)
{
    struct pm2_pll pll;
    uint32_t found_khz, cfg, boot, vc;
    int cas3;
    if (!pm2.r0 || pm2_dead || khz > MCLK_MAX_KHZ || khz < 40000u)
        return -1;
    if (!raised) {
        found_khz = pm2_mclk_measure_khz(100000u);
        if (found_khz < 49100u || found_khz > 51100u)       /* (not the power-on 50.11 MHz: can't be put back) */
            return -2;
        /* (the BIOS's, as the first map took them: never read again here, after a soft reset they're the chip's
           reset values) */
        found_mem_config = pm2_bios_mem_known ? pm2_bios_mem_config : pm2_rd(PM2_R0_MEM_CONFIG);
        found_boot = pm2_bios_mem_known ? pm2_bios_boot : pm2_rd(PM2_R0_BOOT_ADDRESS);
        pll_now[0] = DEFAULT_M, pll_now[1] = DEFAULT_N, pll_now[2] = DEFAULT_P;
    }
    if (search(khz, &pll) != 0)
        return -1;
    if (pm2_sync(500000u) < 0)
        return -1;
    pm2_mclk_trouble = NULL;
    vc = video_off();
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
        video_on(vc);
        (void)pm2_mclk_restore();
        return -1;
    }
    sys_delay_us(1000u);
    video_on(vc);                               /* (the display on again before the read-back: the clock is measured
                                                   against its timing) */
    if (verify(cfg, boot, pll.khz) < 0) {      /* (the memory controller not answering as written: back at once) */
        (void)pm2_mclk_restore();
        return -3;
    }
    if (got)
        *got = pll;
    if (pm2_trace)
        pm2_trace("mclk-set", pll.khz, cfg);
    return 0;
}

int pm2_mclk_raised(void) { return raised; }

void pm2_mclk_forget(void) { raised = 0; }

/* (the power-on clock, then the BIOS's timings, the display's fetches stopped meanwhile; read back. Failing that: the
   graphics processor's soft reset - "the same as a hardware reset" but for PCI: the memory controller too - the BIOS's
   timings written after it (pm2_soft_reset), the clock written again, read back again. -1 both ways: a power cycle) */
static int put_back(void)
{
    int ok;
    write_pll(DEFAULT_M, DEFAULT_N, DEFAULT_P);                 /* (the clock first, then the timings) */
    ok = lock_wait(100000u);
    pm2_wr(PM2_R0_BOOT_ADDRESS, found_boot);
    pm2_wr(PM2_R0_MEM_CONFIG, found_mem_config);
    sys_delay_us(1000u);
    return ok;
}

int pm2_mclk_restore(void)
{
    int ok, again = 0;
    uint32_t vc;
    pm2_mclk_restored_khz = 0;
    if (!raised || !pm2.r0)
        return 0;
    if (!pm2_dead)
        (void)pm2_sync(500000u);
    pm2_mclk_trouble = NULL;
    vc = video_off();
    ok = put_back();
    video_on(vc);                               /* (every way out with the display on: VideoControl as found) */
    if (verify(found_mem_config, found_boot, 50114u) < 0) {
        const char *first = pm2_mclk_trouble;
        again = 1;
        if (pm2_trace)
            pm2_trace("mclk-put-back-failed: soft reset", 0, 0);
        vc = video_off();
        (void)pm2_soft_reset();                 /* (it keeps VClkCtl, ChipConfig and the timing generator) */
        ok = put_back();
        video_on(vc);
        if (verify(found_mem_config, found_boot, 50114u) == 0)
            pm2_mclk_trouble = first;           /* (said, and recovered: the caller's line) */
        else
            ok = -1;
    }
    raised = 0;
    pm2_mclk_restored_khz = pm2_mclk_measure_khz(20000u);
    if (pm2_trace)
        pm2_trace(again ? "mclk-restored-after-reset" : "mclk-restored", ok == 0, pm2_rd(PM2_R0_MEM_CONFIG));
    return ok == 0 ? (again ? 2 : 1) : -1;
}

/* The board 75 MHz is proven on (bench E, 2026-12-14: heat runs, GLQuake, the put-backs): Creative's CT6610 (PCI
   subsystem 1102:100F) as its BIOS leaves it for NEC's uPD481850 SGRAM at the power-on clock (MemConfig a6002021h,
   BootAddress 20h, taken at the first map). Another board's SGRAM grade, geometry and cooling are unknown: it keeps
   the power-on clock unless asked. */
int pm2_mclk_proven(uint32_t subsystem)
{
    return subsystem == PM2_CT6610_SUBSYSTEM && pm2_bios_mem_known && pm2_bios_mem_config == PM2_CT6610_MEM_CONFIG
           && pm2_bios_boot == PM2_CT6610_BOOT;
}

/* DGL_PM2_MCLK's word to the clock asked for (MHz; 0 the power-on clock kept): unset or empty, 75 on the proven board
   (*dflt 1) and the power-on clock elsewhere; 0 or 50 the power-on clock; 40-83 that; anything else refused
   (*refused 1: the power-on clock) */
unsigned pm2_mclk_choose(const char *env, int proven, int *dflt, int *refused)
{
    unsigned mhz;
    *dflt = 0, *refused = 0;
    if (!env || !*env) {
        *dflt = proven;
        return proven ? PM2_MCLK_DEFAULT_MHZ : 0u;
    }
    for (mhz = 0; *env >= '0' && *env <= '9' && mhz < 10000u; env++)    /* (no atoi: Glide's runtime) */
        mhz = mhz * 10u + (unsigned)(*env - '0');
    if (mhz == 0 || mhz == 50)
        return 0;
    if (mhz < 40 || mhz * 1000u > MCLK_MAX_KHZ) {
        *refused = 1;
        return 0;
    }
    return mhz;
}

/* A clock found other than the power-on one that this program didn't raise: what a program left that never put it
   back (a hang, then a warm boot that kept the RAMDAC's PLL while the BIOS wrote its own MemConfig: the memory at
   the raised clock with the 50 MHz timings). GLOS's guard's sequence: the PLL's power-on values, its lock, then the
   BIOS's BootAddress and MemConfig; read back (MemConfig, BootAddress, Count at 50.11 MHz within 3%). 0 done, -1 not
   (pm2_mclk_trouble says why; nothing else tried). */
int pm2_mclk_power_on(void)
{
    uint32_t vc;
    int ok;
    pm2_mclk_trouble = NULL;
    if (!pm2.r0 || pm2_dead || raised || !pm2_bios_mem_known)
        return -1;
    if (pm2_sync(500000u) < 0)
        return -1;
    found_mem_config = pm2_bios_mem_config, found_boot = pm2_bios_boot;
    /* (what the PLL holds, for the order of the three writes that keeps the clocks between lowest: a raise of this
       layer's to the whole MHz above the clock found (or that MHz), as pm2_mclk_set would have chosen it, within 0.3%
       of the clock found; else unknown) */
    {
        const uint32_t found_khz = pm2_mclk_measure_khz(20000u);
        struct pm2_pll g;
        unsigned mhz;
        pll_unknown = 1;
        for (mhz = found_khz / 1000u + 1u; mhz + 1u >= found_khz / 1000u + 1u && mhz && pll_unknown; mhz--)
            if (mhz * 1000u <= MCLK_MAX_KHZ && search(mhz * 1000u, &g) == 0 && g.khz + found_khz / 300u >= found_khz
                && g.khz <= found_khz + found_khz / 300u)
                pll_now[0] = g.m, pll_now[1] = g.n, pll_now[2] = g.p, pll_unknown = 0;
    }
    vc = video_off();
    ok = put_back();
    video_on(vc);
    if (verify(found_mem_config, found_boot, 50114u) < 0)
        ok = -1;
    if (pm2_trace)
        pm2_trace("mclk-power-on", ok == 0, pm2_rd(PM2_R0_MEM_CONFIG));
    return ok == 0 ? 0 : -1;
}
