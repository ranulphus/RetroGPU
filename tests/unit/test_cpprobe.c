/* test_cpprobe.c - the Radeon's freeze probe (hal/src/radeon/cp.c built with -DRADEON_FREEZE_PROBE, gl/Makefile's
 * PROBE=1; docs/radeon.md, "The freeze probe"), with the real cp.c on a model of t42pro's RV350 whose command processor
 * fetches everything it is given at a read of CP_RB_RPTR, and whose engine can be made to wait: a type-0 write of
 * 0x4254 (GA_US_VECTOR_DATA) with the value 0xDEAD0000 given leaves it busy (RBBM_STATUS 94000140, GA_BUSY) until more
 * dwords are given after it, as a geometry assembler waiting for more would; or for good. Checked:
 *   - every Kth given index probed (DGL_RADEON_FREEZE unset: every one; 7: every seventh; 0: none), 30 ms each, and
 *     nothing written to the chip in those 30 ms (only the three reads after them);
 *   - a hit (fetched to the index, the engine busy) said with its status (GA_BUSY), who gave the index (the caller's
 *     file and line: here this file's), the 48 dwords before it, the packets that start in them (the waiting write
 *     last), the dwords written and not given, the GART's entries and registers, the frame buffer's write-combining,
 *     the last vertex pointers (where each one's last vertex falls: the vertex area, video memory, nowhere mapped) and
 *     draw;
 *   - after a hit, the engine found idle at a later flush (more written) and said so; or still busy a second on;
 *   - said once a call site and frame, counted every time; the frame counter moved by radeon_cp_probe_frame;
 *   - the ring not fetched to the index after 30 ms counted as still fetching, nothing said;
 *   - the totals and each call site's hits at the ring's stop. */
#include "unit.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "../../hal/src/radeon/cp.c"

/* ---- the model ---------------------------------------------------------------------------------------------- */
static uint32_t regs[0x10000 / 4];
static uint32_t now_us;
static int ga_wait;                     /* the engine waiting (RBBM_STATUS 94000140) */
static int ga_forever;                  /* ... and more dwords don't end it */
static int no_fetch;                    /* the command processor fetching nothing */
static uint32_t wait_at;                /* (where the waiting write's packet ends: more given after it ends the wait) */
static int watching, writes_in_wait;    /* a write between a given index and the probe's first read */
static char logbuf[65536];
static int lines;

radeon_chip radeon;
int radeon_dead, radeon_stalled;
radeon_log_fn *radeon_log;
const uint32_t radeon_cp_microcode[256 * 2], radeon_cp_microcode_r200[256 * 2], radeon_cp_microcode_r300[256 * 2],
               radeon_cp_microcode_r420[256 * 2], radeon_cp_microcode_r520[256 * 2];
int sys_cache_wc_err;
int sys_wc_state = -13;

static void say(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    CHECK(strlen(line) < 256);          /* (GLOS's log takes 256 bytes a line) */
    if (strlen(logbuf) + strlen(line) + 2 < sizeof logbuf)
        strcat(strcat(logbuf, line), "\n");
    lines++;
}

static int count_of(const char *what)
{
    int n = 0;
    const char *p = logbuf;
    while ((p = strstr(p, what)) != NULL)
        n++, p++;
    return n;
}

/* The ring given up to wp: a waiting write in it starts the wait; anything given after the wait's write ends it */
static void given(uint32_t wp)
{
    uint32_t at = regs[RADEON_CP_RB_WPTR / 4] & ring_mask, h, n;
    wp &= ring_mask;
    if (ga_wait && !ga_forever && wp != wait_at)
        ga_wait = 0;
    while (ring && at != wp) {
        h = ring[at];
        n = (h >> 30) == 2u ? 1u : ((h >> 16) & 0x3FFFu) + 2u;
        if ((h >> 30) == 0u && (h & 0x7FFFu) << 2 == 0x4254u && ring[(at + 1u) & ring_mask] == 0xDEAD0000u)
            ga_wait = 1, wait_at = (at + n) & ring_mask;
        at = (at + n) & ring_mask;
    }
}

uint32_t radeon_rd(uint32_t off)
{
    watching = 0;
    if (off == RADEON_CP_RB_RPTR && !no_fetch &&
        (regs[RADEON_CP_CSQ_CNTL / 4] & RADEON_CSQ_MODE_MASK) == RADEON_CSQ_PRIBM_INDBM)
        regs[off / 4] = regs[RADEON_CP_RB_WPTR / 4];
    if (off == RADEON_GUI_SCRATCH_REG1)
        regs[off / 4] = fence_seq;
    if (off == RADEON_RBBM_STATUS)
        return ga_wait ? 0x94000140u : 0x00000140u;
    return regs[off / 4];
}

void radeon_wr(uint32_t off, uint32_t v)
{
    writes_in_wait += watching;
    if (off == RADEON_CP_RB_WPTR) {
        given(v);
        watching = 1;
    }
    regs[off / 4] = v;
}

int radeon_idle(void) { return !ga_wait; }
int radeon_engine_reset(void) { return 0; }
int radeon_engine_recover(void) { return 0; }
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
    *rm_segment = 0x1000;
    return dos_mem;
}
void sys_dos_free(void *p) { (void)p; }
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

/* The ring started (its own flushes before the probe's first look: not counted here), the probe's state as new */
static void start(const char *k)
{
    memset(regs, 0, sizeof regs);
    regs[RADEON_MC_FB_LOCATION / 4] = 0x1FFF0000u;
    regs[RADEON_MC_AGP_LOCATION / 4] = 0x27FF2000u;
    ga_wait = ga_forever = no_fetch = 0;
    radeon_dead = radeon_stalled = 0;
    if (k)
        setenv("DGL_RADEON_FREEZE", k, 1);
    else
        unsetenv("DGL_RADEON_FREEZE");
    probe_k = -1;
    probe_flushes = probe_taken = probe_busy = probe_ga = probe_fetching = probe_said = probe_frames = 0;
    probe_back_idle = probe_back_busy = probe_back = 0;
    probe_sites = 0;
    memset(probe_site, 0, sizeof probe_site);
    memset(&probe_vb, 0, sizeof probe_vb);
    logbuf[0] = 0, lines = 0, writes_in_wait = 0;
    CHECK_EQ(radeon_cp_init(NULL, 65536u), 0);
    probe_flushes = probe_taken = probe_busy = 0;       /* (the start's own flush not counted here) */
    writes_in_wait = 0;
}

/* Two call sites of the flush, their lines known */
static const int site_a = __LINE__ + 1;
static void flush_a(void) { radeon_cp_flush(); }
static void flush_b(void) { radeon_cp_flush(); }

static void some(int n)
{
    int i;
    for (i = 0; i < n; i++)
        radeon_cp_reg(RADEON_GUI_SCRATCH_REG0, (uint32_t)i);
}

int unit_main(void)
{
    static const uint32_t esz[6] = { 16, 16 }, str[6] = { 32, 32 };
    uint32_t addr[6];
    unsigned long taken0;
    int i;
    radeon_log = say;
    radeon.mmio = (volatile uint8_t *)regs;
    radeon.flags = RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350;
    radeon.vram_bytes = 64u << 20;

    /* Every given index probed (DGL_RADEON_FREEZE unset), 30 ms each, nothing written meanwhile; an idle engine no hit */
    start(NULL);
    taken0 = probe_taken;
    for (i = 0; i < 5; i++) {
        some(10);
        radeon_cp_flush();
    }
    CHECK_EQ(probe_taken - taken0, 5);
    CHECK_EQ(probe_busy, 0);
    CHECK_EQ(writes_in_wait, 0);
    CHECK_EQ(count_of("DGL-RADEON freeze probe: every 1 "), 1);
    CHECK_EQ(count_of("freeze hit"), 0);

    /* A hit: the waiting write given last, the engine busy after 30 ms; said with who gave the index (site a) */
    addr[0] = radeon_cp_varea_gart ? radeon_cp_varea_gart : radeon_cp_gart_start + 65536u;
    addr[1] = 0xF0000000u;                              /* (nowhere mapped) */
    radeon_probe_vbpntr(2, esz, str, addr);
    radeon_probe_draw(4, 30, 29, 29);
    some(30);
    radeon_cp_reg(0x4254u, 0xDEAD0000u);
    flush_a();
    CHECK_EQ(probe_busy, 1);
    CHECK_EQ(probe_ga, 1);
    CHECK_EQ(writes_in_wait, 0);
    {
        char want[96];
        snprintf(want, sizeof want, "freeze hit 1 at test_cpprobe.c:%d after 30 ms", site_a);
        CHECK_EQ(count_of(want), 1);
    }
    CHECK_EQ(count_of("RBBM_STATUS 94000140 GA_BUSY"), 1);
    CHECK_EQ(count_of("written, not given 0 (a port's unit open: 0)"), 1);
    CHECK_EQ(count_of("DGL-RADEON freeze tail -"), 6);   /* (48 dwords, 8 a line) */
    CHECK_EQ(count_of("dead0000\n"), 1);                /* (the waiting write's value, the tail's last dword) */
    CHECK_EQ(count_of("-2:p0 4254+1\n"), 1);            /* (its packet the last that starts in the tail) */
    CHECK_EQ(count_of("-4:p0 15e0+1 -2:p0 4254+1\n"), 1);  /* (the filler's packets before it) */
    CHECK_EQ(count_of("freeze packets (24 start in the last 48, the last 10):"), 1);
    CHECK_EQ(count_of("DGL-RADEON freeze gart: entry "), 1);
    CHECK_EQ(count_of("fb write-combining -13"), 1);
    CHECK_EQ(count_of("vbpntr 1/2: f0000000 (UNMAPPED)"), 1);
    CHECK_EQ(count_of("vertex 29's last byte"), 2);
    CHECK_EQ(count_of("DGL-RADEON freeze draw: prim 4 count 30 VF_MAX_VTX_INDX 29 largest index 29"), 1);
    CHECK_EQ(count_of("still fetching"), 0);
    if (getenv("CPPROBE_SHOW"))
        fputs(logbuf, stdout);

    /* More written and given: the probe after it finds the engine idle and says so */
    some(5);
    flush_b();
    CHECK_EQ(count_of("freeze hit 1: the engine idle "), 1);
    CHECK_EQ(probe_back_idle, 1);
    /* The same site in the same frame: counted, not said again; in the next frame, said */
    radeon_cp_reg(0x4254u, 0xDEAD0000u);
    flush_a();
    CHECK_EQ(probe_busy, 2);
    CHECK_EQ(count_of("freeze hit 2 at"), 0);
    some(5);
    flush_b();
    radeon_cp_probe_frame();
    radeon_cp_reg(0x4254u, 0xDEAD0000u);
    flush_a();
    CHECK_EQ(count_of("freeze hit 3 at test_cpprobe.c:"), 1);
    CHECK_EQ(count_of("frame 1)"), 1);
    CHECK_EQ(probe_site[0].hits, 3);

    /* Busy for good: still busy a second after going on, said once */
    ga_forever = 1;
    for (i = 0; i < 40; i++) {
        some(5);
        radeon_cp_flush();
    }
    CHECK_EQ(count_of("still busy a second after going on (RBBM_STATUS 94000140)"), 1);
    CHECK_EQ(probe_back_busy, 1);
    ga_forever = 0, ga_wait = 0;

    /* Not fetched to the index after 30 ms: counted, nothing said */
    no_fetch = 1;
    some(5);
    radeon_cp_flush();
    CHECK_EQ(probe_fetching, 1);
    no_fetch = 0;
    regs[RADEON_CP_RB_RPTR / 4] = regs[RADEON_CP_RB_WPTR / 4];

    /* The totals and the sites at the stop */
    radeon_cp_stop();
    CHECK_EQ(count_of("DGL-RADEON freeze probe totals: every 1, "), 1);
    CHECK(count_of("GA_BUSY), 1 still fetching") == 1);
    CHECK(count_of("DGL-RADEON freeze probe site test_cpprobe.c:") >= 2);
    {
        char want[96];
        snprintf(want, sizeof want, "DGL-RADEON freeze probe site test_cpprobe.c:%d: 3 hits", site_a);
        CHECK_EQ(count_of(want), 1);
    }

    /* Every seventh (DGL_RADEON_FREEZE=7); none (0) */
    start("7");
    for (i = 0; i < 21; i++) {
        some(3);
        radeon_cp_flush();
    }
    CHECK_EQ(probe_taken, 3);
    CHECK_EQ(count_of("DGL-RADEON freeze probe: every 7 "), 1);
    radeon_cp_stop();
    start("0");
    for (i = 0; i < 10; i++) {
        some(3);
        radeon_cp_reg(0x4254u, 0xDEAD0000u);
        radeon_cp_flush();
    }
    CHECK_EQ(probe_taken, 0);
    CHECK_EQ(count_of("freeze hit"), 0);
    radeon_cp_stop();
    return 0;
}
