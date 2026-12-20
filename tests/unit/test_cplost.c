/* test_cplost.c - hal/src/radeon/cp.c's waits telling a command processor turned off under the program (GLOS's settle
 * at a machine's switch away: CP_CSQ_CNTL's mode 0, SCRATCH_UMSK 0, RB_NO_UPDATE; t42pro, 2026-12-18) from a stuck
 * engine (docs/radeon.md, "A ring turned off under DOS-GL"), on a model of t42pro's RV350: its registers, a command
 * processor that fetches the whole ring at once while its mode is cp.c's own (CSQ_PRIBM_INDBM) and nothing otherwise,
 * an engine idle or busy as the case wants, and a clock that moves a millisecond a reading. Checked: a ring turned off
 * with the engine idle is said once (the DGL-WARN line), held (nothing more queued, by the ring or by register writes,
 * no waits), then stopped as at a close with no recovery (radeon_engine_recover never runs, radeon_dead stays 0), at
 * the close, mid-run in room's wait, at a fence, in radeon_cp_abandon, and for any mode not its own; with the engine
 * busy, or with the mode its own (stuck), the recovery as before. And the AIC's GART translation off at a stop,
 * found on or off (release(): its table is the freed block's). */
#include "unit.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "../../hal/src/radeon/cp.c"

/* ---- the model ---------------------------------------------------------------------------------------------- */
static uint32_t regs[0x10000 / 4];
static uint32_t now_us;
static int busy;                        /* the engine busy (RBBM_STATUS active) */
static int stuck;                       /* the command processor in its own mode yet fetching nothing */
static int recover_works = 1;           /* radeon_engine_recover brings the engine back */
static int recovers, resets, frees, csq_writes;
static char logbuf[16384];
static int warn_lines, lost_lines, busy_lines;

radeon_chip radeon;
int radeon_dead, radeon_stalled;
radeon_log_fn *radeon_log;
const uint32_t radeon_cp_microcode[256 * 2], radeon_cp_microcode_r200[256 * 2], radeon_cp_microcode_r300[256 * 2],
               radeon_cp_microcode_r420[256 * 2], radeon_cp_microcode_r520[256 * 2];
int sys_cache_wc_err;

static void say(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (strlen(logbuf) + strlen(line) + 2 < sizeof logbuf)
        strcat(strcat(logbuf, line), "\n");
    if (strstr(line, "DGL-WARN DGL-RADEON the command processor was turned off under DOS-GL (by GLOS's settle or another "
                     "program): its ring lost"))
        warn_lines++;
    if (strstr(line, "DGL-RADEON ring lost: CP_CSQ_CNTL"))
        lost_lines++;
    if (strstr(line, "the engine busy"))
        busy_lines++;
}

static int fetching(void)
{
    return (regs[RADEON_CP_CSQ_CNTL / 4] & RADEON_CSQ_MODE_MASK) == RADEON_CSQ_PRIBM_INDBM && !stuck;
}

uint32_t radeon_rd(uint32_t off)
{
    if (off == RADEON_CP_RB_RPTR && fetching()) {
        regs[RADEON_CP_RB_RPTR / 4] = regs[RADEON_CP_RB_WPTR / 4];     /* (the whole ring fetched at once) */
        regs[RADEON_GUI_SCRATCH_REG1 / 4] = fence_seq;                 /* (and every fence in it passed) */
    }
    if (off == RADEON_GUI_SCRATCH_REG1 && fetching())
        regs[off / 4] = fence_seq;
    if (off == RADEON_RBBM_STATUS)
        return busy ? 0x80010100u : 0x00000140u;
    return regs[off / 4];
}

void radeon_wr(uint32_t off, uint32_t v)
{
    if (off == RADEON_CP_CSQ_CNTL)
        csq_writes++;
    regs[off / 4] = v;
}

int radeon_idle(void) { return !radeon_dead && !busy; }
int radeon_engine_reset(void) { resets++; return busy ? -1 : 0; }
int radeon_engine_recover(void)
{
    recovers++;
    if (!recover_works) {
        radeon_dead = 1;
        return -1;
    }
    busy = 0;
    return 0;
}
uint32_t radeon_pll_rd(int index) { (void)index; return 0x7FFAu; }
void radeon_pll_wr(int index, uint32_t v) { (void)index, (void)v; }
uint32_t radeon_mc_rd(uint32_t reg) { (void)reg; return 0; }
int radeon_vsync_wait(uint32_t timeout_us) { (void)timeout_us; return 0; }
uint32_t radeon_pci_bus_master(void) { return 7; }
uint32_t sys_time_us(void) { return now_us += 1000u; }
void sys_delay_us(uint32_t us) { now_us += us; }

static uint8_t dos_mem[600 * 1024] __attribute__((aligned(4096)));
void *sys_dos_alloc(uint32_t bytes, uint16_t *rm_segment)
{
    if (bytes > sizeof dos_mem)
        return NULL;
    *rm_segment = 0x1000;               /* (linear 0x10000: page aligned, as the model's block is) */
    return dos_mem;
}
void sys_dos_free(void *p) { CHECK(p == dos_mem); frees++; }
int sys_cache_wc(uint32_t lin, uint32_t bytes) { (void)lin, (void)bytes; return -1; }
int sys_cache_type(uint32_t lin, uint32_t bytes, unsigned type) { (void)lin, (void)bytes, (void)type; return 0; }

int vds_lock_map(uint32_t lin, uint32_t bytes, vds_lock_t *locks, uint32_t *phys, int max, int *how)
{
    uint32_t i;
    (void)locks;
    for (i = 0; i < (bytes + 4095u) / 4096u && (int)i < max; i++)
        phys[i] = lin + i * 4096u;
    if (how)
        *how = VDS_MAP_NONE;
    return 0;
}
void vds_unlock_pages(vds_lock_t *locks, int n) { (void)locks, (void)n; }
const char *vds_map_name(int how) { (void)how; return "none"; }

uint32_t mga_pci_read32(int bus, int dev, int fn, int reg) { (void)bus, (void)dev, (void)fn, (void)reg; return 0; }
int agp_begin(agp_state *s, int cbus, int cdev, int cfn, const char **why)
{
    (void)s, (void)cbus, (void)cdev, (void)cfn;
    *why = "not in this model";
    return -1;
}
void agp_choose(const agp_bridge *b, uint32_t card_status, uint32_t card_id, uint32_t card_subsys, int want_rate,
                int want_sba, agp_mode *m)
{
    (void)b, (void)card_status, (void)card_id, (void)card_subsys, (void)want_rate, (void)want_sba, (void)m;
}
int agp_gart_on(agp_state *s, uint32_t gatt_phys, const char **why) { (void)s, (void)gatt_phys, (void)why; return -1; }
void agp_gart_flush(agp_state *s) { (void)s; }
void agp_gart_off(agp_state *s) { (void)s; }
int agp_on(agp_state *s, const agp_mode *m, const char **why) { (void)s, (void)m, (void)why; return -1; }
void agp_off(agp_state *s) { (void)s; }
uint32_t agp_gatt_entry(uint32_t phys) { return phys; }
int agp_direct_ok(const agp_bridge *b, const uint32_t *phys, int pages, const char **why)
{
    (void)b, (void)phys, (void)pages, (void)why;
    return -1;
}

/* ---- the cases ---------------------------------------------------------------------------------------------- */

/* The card as t42pro's BIOS leaves it, the program's ring started (AIC_CNTL as aic_found: a dead program's
   translation left on, case 9) */
static uint32_t aic_found;
static void start(void)
{
    memset(regs, 0, sizeof regs);
    regs[RADEON_AIC_CNTL / 4] = aic_found;
    regs[RADEON_MC_FB_LOCATION / 4] = 0x1FFF0000u;
    regs[RADEON_MC_AGP_LOCATION / 4] = 0x27FF2000u;
    busy = stuck = 0;
    recover_works = 1;
    radeon_dead = radeon_stalled = 0;
    recovers = resets = frees = 0;
    CHECK_EQ(radeon_cp_init(NULL, 65536u), 0);
    CHECK(radeon_cp_running());
    CHECK_EQ(radeon_cp_gart_start, 0x28000000u);
    CHECK_EQ(regs[RADEON_CP_CSQ_CNTL / 4], RADEON_CSQ_PRIBM_INDBM);
    resets = 0;
}

/* GLOS's settle as its first radeonhal kernel did it at a switch away (rg/settle.c's radeon_quiet) */
static void settle_quiet(void)
{
    regs[RADEON_CP_CSQ_CNTL / 4] = RADEON_CSQ_PRIDIS_INDDIS;
    regs[RADEON_SCRATCH_UMSK / 4] = 0;
    regs[RADEON_CP_RB_CNTL / 4] |= RADEON_RB_NO_UPDATE;
}

static void some_packets(int n)
{
    int i;
    for (i = 0; i < n; i++)
        radeon_cp_reg(RADEON_GUI_SCRATCH_REG0 + 8u, (uint32_t)i);
    radeon_cp_flush();
}

int unit_main(void)
{
    uint32_t f;
    int w0, l0;
    radeon_log = say;
    radeon.mmio = (volatile uint8_t *)regs;
    radeon.flags = RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350;
    radeon.vram_bytes = 64u << 20;

    /* A sound ring: queued, fetched, the close's wait passes, nothing said */
    start();
    some_packets(100);
    CHECK_EQ(radeon_cp_idle_wait(1000000u), 0);
    radeon_cp_stop();
    CHECK(!radeon_cp_running());
    CHECK_EQ(recovers, 0); CHECK_EQ(frees, 1); CHECK_EQ(warn_lines, 0); CHECK_EQ(radeon_stalled, 0);

    /* (1) The incident: turned off with the engine idle, then the program's close. Said once, the write index put back
     * to the read index, stopped as at a close (the brief reset, the block freed), no recovery, nothing dead */
    start();
    some_packets(50);
    (void)radeon_cp_idle_wait(1000000u);
    settle_quiet();
    some_packets(200);                          /* (the drawing after the switch back: into a ring nobody fetches) */
    radeon_cp_stop();
    CHECK(!radeon_cp_running());
    CHECK_EQ(warn_lines, 1); CHECK_EQ(lost_lines, 1);
    CHECK_EQ(recovers, 0); CHECK_EQ(radeon_dead, 0); CHECK_EQ(frees, 1); CHECK_EQ(resets, 1);
    CHECK_EQ(regs[RADEON_CP_RB_WPTR / 4], regs[RADEON_CP_RB_RPTR / 4]);
    CHECK_EQ(radeon_cp_lost, 0); CHECK_EQ(radeon_cp_stuck, 0); CHECK_EQ(radeon_stalled, 0);
    CHECK_EQ(regs[RADEON_CP_CSQ_CNTL / 4], RADEON_CSQ_PRIDIS_INDDIS);

    /* (2) Mid-run: the ring fills, room's wait runs out. Held: the flags for the drawing layer, nothing more queued,
     * not even by register writes (state the lost ring held would be missing), no waits; then the layer's
     * radeon_cp_lost_stop, and register writes from there */
    start();
    settle_quiet();
    w0 = warn_lines, l0 = lost_lines;
    {
        uint32_t d[256];
        int i;
        memset(d, 0, sizeof d);
        for (i = 0; i < 200 && !radeon_cp_stuck; i++)     /* (64 KB: the ring full after 64 of these) */
            radeon_cp_out(d, 256);
    }
    CHECK_EQ(radeon_cp_lost, 1); CHECK_EQ(radeon_cp_stuck, 1); CHECK_EQ(radeon_stalled, 1);
    CHECK_EQ(warn_lines, w0);                   /* (said once a run) */
    CHECK_EQ(lost_lines, l0 + 1);
    CHECK(radeon_cp_running());                 /* (held until the drawing layer answers) */
    CHECK_EQ(recovers, 0); CHECK_EQ(radeon_dead, 0); CHECK_EQ(frees, 0);
    {
        const uint32_t wp = radeon_cp_wptr(), t0 = now_us;
        regs[RADEON_SRC_Y_X / 4] = 0x1234u;
        radeon_out(RADEON_SRC_Y_X, 0x5678u);
        CHECK_EQ(regs[RADEON_SRC_Y_X / 4], 0x1234u);    /* (not by register writes while held) */
        CHECK(radeon_cp_reserve(8) == NULL);
        CHECK_EQ(radeon_cp_wptr(), wp);
        CHECK_EQ(radeon_cp_idle_wait(1000000u), 0);
        CHECK_EQ(radeon_cp_idle_poll(), 1);
        f = radeon_cp_fence();
        CHECK_EQ(radeon_cp_fence_wait(f, 1000000u), -1);
        CHECK(now_us - t0 < 20000u);            /* (no waits on a lost ring) */
    }
    radeon_cp_lost_stop();
    CHECK(!radeon_cp_running());
    CHECK_EQ(radeon_cp_lost, 0); CHECK_EQ(radeon_cp_stuck, 0); CHECK_EQ(radeon_stalled, 0);
    CHECK_EQ(recovers, 0); CHECK_EQ(radeon_dead, 0); CHECK_EQ(frees, 1);
    radeon_out(RADEON_SRC_Y_X, 0x5678u);
    CHECK_EQ(regs[RADEON_SRC_Y_X / 4], 0x5678u);        /* (by register writes from here) */
    radeon_cp_stop();                           /* (the close after: nothing to do) */
    CHECK_EQ(recovers, 0); CHECK_EQ(frees, 1);

    /* (3) A fence's wait finds it */
    start();
    some_packets(10);
    settle_quiet();
    f = radeon_cp_fence();
    CHECK_EQ(radeon_cp_fence_wait(f, 1000000u), -1);
    CHECK_EQ(radeon_cp_lost, 1); CHECK_EQ(recovers, 0);
    radeon_cp_lost_stop();
    CHECK(!radeon_cp_running()); CHECK_EQ(radeon_stalled, 0);

    /* (4) A caller's recovery (a back end's hang path, a GLOS window's resync): radeon_cp_abandon finds it lost first */
    start();
    settle_quiet();
    some_packets(10);
    l0 = lost_lines;
    CHECK_EQ(radeon_cp_abandon(), 0);
    CHECK(!radeon_cp_running());
    CHECK_EQ(lost_lines, l0 + 1); CHECK_EQ(recovers, 0); CHECK_EQ(radeon_dead, 0); CHECK_EQ(frees, 1);
    CHECK_EQ(radeon_cp_lost, 0); CHECK_EQ(radeon_stalled, 0);

    /* (5) Another mode than its own (programmed I/O): lost too */
    start();
    regs[RADEON_CP_CSQ_CNTL / 4] = 1u << 28;
    some_packets(10);
    l0 = lost_lines;
    radeon_cp_stop();
    CHECK(!radeon_cp_running());
    CHECK_EQ(lost_lines, l0 + 1); CHECK_EQ(recovers, 0); CHECK_EQ(radeon_dead, 0);

    /* (6) Turned off with the engine busy: stuck after all, the recovery as before (and the marker's case when it
     * fails: radeon_dead) */
    start();
    settle_quiet();
    some_packets(10);
    busy = 1;
    recover_works = 0;
    l0 = lost_lines;
    radeon_cp_stop();
    CHECK(!radeon_cp_running());
    CHECK_EQ(lost_lines, l0 + 1); CHECK_EQ(busy_lines, 1);
    CHECK_EQ(recovers, 1); CHECK_EQ(radeon_dead, 1); CHECK_EQ(radeon_cp_lost, 0);
    CHECK_EQ(frees, 0);                         /* (the block kept: DOS frees it at the program's end; the AIC's
                                                   translation left for GLOS's settle, which runs before: test_vramres) */

    /* (7) Its own mode, the ring not fetched: stuck, not lost (no line), the recovery as before */
    start();
    stuck = 1;
    w0 = warn_lines, l0 = lost_lines;
    {
        uint32_t d[256];
        int i;
        memset(d, 0, sizeof d);
        for (i = 0; i < 200 && !radeon_cp_stuck; i++)
            radeon_cp_out(d, 256);
    }
    CHECK_EQ(radeon_cp_stuck, 1); CHECK_EQ(radeon_stalled, 1); CHECK_EQ(radeon_cp_lost, 0);
    radeon_cp_stop();
    CHECK(!radeon_cp_running());
    CHECK_EQ(recovers, 1); CHECK_EQ(radeon_dead, 0);
    CHECK_EQ(warn_lines, w0); CHECK_EQ(lost_lines, l0);

    /* (8) A stuck wait at the close, its own mode: the recovery as before, no line */
    start();
    some_packets(10);
    stuck = 1;
    some_packets(10);
    radeon_cp_stop();
    CHECK_EQ(recovers, 1); CHECK_EQ(lost_lines, l0);

    /* (9) The AIC's translation found on (a killed program's, left so before GLOS's settle turned it off): on for the
     * ring, off at the stop (release(), as the PCIe GART's: the table is the block's, freed), its other bits as found;
     * and at a sound ring's stop with it found off, off */
    aic_found = 0x80000001u;
    start();
    CHECK_EQ(regs[RADEON_AIC_CNTL / 4], 0x80000001u);
    some_packets(10);
    CHECK_EQ(radeon_cp_idle_wait(1000000u), 0);
    radeon_cp_stop();
    CHECK_EQ(frees, 1);
    CHECK_EQ(regs[RADEON_AIC_CNTL / 4], 0x80000000u);
    aic_found = 0;
    start();
    CHECK(regs[RADEON_AIC_CNTL / 4] & RADEON_PCIGART_TRANSLATE_EN);
    radeon_cp_stop();
    CHECK_EQ(regs[RADEON_AIC_CNTL / 4], 0);

    if (unit_failures)
        fputs(logbuf, stderr);
    return 0;
}
