/* test_warpstall.c - hal/src/warp.c's DMA waits on a stream that stops, and the pipe switch's drain, on a model of the
 * G400's channels (docs/g400-warp.md, "The stream stops after pipe switches"): a clock that moves a microsecond at
 * each register read and each look at it, PRIMADDRESS, SECADDRESS and PRIMEND, STATUS's busy and ended bits, the
 * WARPs' start and suspend. Checked: a stream stopped with the engine busy is given up as a stall (warp_stalls) once
 * it has made no progress for warp_stall_ms (100 by default, 250, 1000: the 1 s limit alone, as before), at each of
 * the three waits (a kick's for room, a flush's, vertex room: fail()'s sites 1-3, by the WARPDIAG record, which this
 * test builds with); a stream stopped with the engine idle, and one that crawls (PRIMADDRESS or SECADDRESS on every
 * 60 ms), are not stalls (the 1 s limit, or none); the recovery is fail()'s (a soft reset, the stream closed) and the
 * next vertices start the pipe the loaded way (a planned reset, WIADDR2 at 0); warp_switch_drain (DGL_WARPDRAIN=1)
 * waits for the engine before each switch in the stream, either way, the queued vertices sent first, and a wait that
 * resets makes no switch. */
#include "unit.h"
#include <stdlib.h>
#include <string.h>
#include "mga/sys.h"
#define MGA_WARP_DIAG 1                         /* (warp_fail_diag: the failed wait's site and length) */
#include "../../hal/src/warp.c"

/* ---- what the HAL's other files would do ------------------------------------------------------------------------ */
volatile uint8_t *mga_mmio;
mga_chip mga;
int mga_cmd_open;
int (*mga_cmd_route)(uint32_t off, uint32_t v);
void (*mga_dma_flush)(void);
void (*mga_dma_kick)(void);
void (*mga_reset_hook)(void);
int mga_dma_pending, mga_fifo_free, mga_warp_pending;
uint32_t mga_opmode, engine_regs_epoch;
int setup_stale, setup_wrote_texsize;
static uint8_t regs[0x4000];
void fifo_reserve(int n) { (void)n; }
void fifo_reset(void) { }
void setup_forget_dwgctl(void) { }
void engine_warp_order(void) { }
uint32_t mga_dwgsync_next(void) { return 0; }
uint32_t mga_pci_read32(int b, int d, int f, int reg) { (void)b, (void)d, (void)f, (void)reg; return 0; }
void mga_pci_write32(int b, int d, int f, int reg, uint32_t v) { (void)b, (void)d, (void)f, (void)reg, (void)v; }

/* ---- the clock ---------------------------------------------------------------------------------------------------- */
static uint32_t now_us;
uint32_t sys_time_us(void) { return ++now_us; }

/* ---- the chip ------------------------------------------------------------------------------------------------------
 * FETCHES: everything kicked fetched at once, the engine idle. STALLS: the channels stopped where they were, the
 * engine busy (bench A's 000d0004). STOPS_IDLE: stopped with the engine idle. CRAWLS: busy, PRIMADDRESS on 4 bytes each
 * crawl_us to the end, or with crawl_sa SECADDRESS on 32 bytes each crawl_us for crawl_sa steps, then the rest at once. */
enum { FETCHES, STALLS, STOPS_IDLE, CRAWLS };
static int chip, wbusy, crawl_sa;
static uint32_t c_pa, c_sa, c_end, crawl_us, crawl_next;
static int resets, planned, syncs, sync_fail, in_planned;
static uint32_t reset_at;                       /* the clock at the first reset not planned */
static uint32_t wiaddr2;                        /* the last start written (WIADDR2 | WMODE_START) */
static char ev[64];                             /* S engine_sync, u the WARPs suspended, g started */
static int nev;
static void event(char c)
{
    if (nev < (int)sizeof ev - 1)
        ev[nev++] = c, ev[nev] = 0;
}

static void step(void)
{
    if (chip == FETCHES)
        c_pa = c_end;
    else if (chip == CRAWLS && c_pa != c_end && (int32_t)(now_us - crawl_next) >= 0) {
        crawl_next = now_us + crawl_us;
        if (crawl_sa > 0)
            c_sa += 32u, c_pa = --crawl_sa ? c_pa : c_end;     /* (the run's last vertices: the list's rest fetched) */
        else
            c_pa += 4u;
    }
}

uint32_t mga_host_rd32(uint32_t off)
{
    now_us++;
    step();
    switch (off) {
    case MGAREG_STATUS:
        return (c_pa == c_end ? 1u << 17 : 0) | (wbusy ? STATUS_WBUSY | STATUS_WBUSY1 : 0) |
               ((chip == STALLS || chip == CRAWLS) && c_pa != c_end ? STATUS_DWGENGSTS | 4u : 0);
    case MGAREG_PRIMADDRESS: return c_pa;
    case MGAREG_PRIMEND: return c_end;
    case MGAREG_SECADDRESS: return c_sa;
    case MGAREG_WMISC: return 3;                /* (the microcode cache: on) */
    default: return 0;
    }
}
void mga_host_wr32(uint32_t off, uint32_t v)
{
    if (off == MGAREG_PRIMADDRESS)
        c_pa = v & ~3u;
    else if (off == MGAREG_PRIMEND)
        c_end = v & ~3u, step();
    else if (off == MGAREG_WIADDR2 || off == MGAREG_WIADDRNB2) {
        wbusy = (v & 3u) == WMODE_START;
        event(wbusy ? 'g' : 'u');
        if (wbusy)
            wiaddr2 = v;
    }
}
uint8_t mga_host_rd8(uint32_t off) { (void)off; return 0x7F; }
void mga_host_wr8(uint32_t off, uint8_t v) { (void)off, (void)v; }

/* A soft reset: the channels and the WARPs stopped, nothing known of the registers, warp.c told (on_reset). */
void engine_reset(void)
{
    resets++;
    if (!in_planned && !reset_at)
        reset_at = now_us;
    chip = FETCHES;
    c_pa = c_end;
    wbusy = 0;
    mga_opmode = MGA_OPMODE_UNKNOWN;
    mga_warp_pending = 0;
    if (mga_reset_hook)
        mga_reset_hook();
}
void engine_reset_planned(void)
{
    planned++;
    in_planned = 1;
    engine_reset();
    in_planned = 0;
}
/* engine_sync: what is queued sent and fetched (warp.c's dma_flush), then idle; sync_fail: the wait timed out, reset */
int engine_sync(uint32_t limit)
{
    (void)limit;
    syncs++;
    event('S');
    if (mga_dma_pending && mga_dma_flush)
        mga_dma_flush();
    if (sync_fail) {
        engine_reset();
        return -1;
    }
    mga_warp_pending = 0;
    return 0;
}

/* ---- memory: the rings' block and the pipes' code, conventional memory (physical = linear) ------------------------- */
static uint8_t low_rings[0x50000], low_code[0x8000];
static int held_rings, held_code;
void *sys_dos_alloc(uint32_t bytes, uint16_t *seg)
{
    if (!held_rings && bytes <= sizeof low_rings) {
        held_rings = 1;
        *seg = 0x2000;
        return low_rings;
    }
    if (!held_code && bytes <= sizeof low_code) {
        held_code = 1;
        *seg = 0x7000;
        return low_code;
    }
    return NULL;
}
void sys_dos_free(void *p)
{
    if (p == low_rings)
        held_rings = 0;
    else if (p == low_code)
        held_code = 0;
}
int vds_lock_life(uint32_t lin, uint32_t bytes, uint32_t *phys, void (*stop)(void))
{
    (void)bytes, (void)stop;
    *phys = lin;
    return 0;
}
int sys_cache_wc_err;
int sys_cache_wc(uint32_t lin, uint32_t bytes) { (void)lin, (void)bytes; return sys_cache_wc_err = -1; }
int sys_cache_type(uint32_t lin, uint32_t bytes, unsigned type) { (void)lin, (void)bytes, (void)type; return -1; }
int sys_glos_minor(void) { return -1; }
uint32_t sys_linear(const volatile void *p) { return (uint32_t)(uintptr_t)p; }
uint32_t sys_xms_err;
void *sys_xms_alloc(uint32_t bytes, uint32_t *phys, void (*stop)(void))
{
    (void)bytes, (void)phys, (void)stop;
    sys_xms_err = SYS_XMS_ERR(SYS_XMS_NONE, 0);
    return NULL;
}
void sys_xms_free(void) { }
int sys_dma_mem_env(void) { return -1; }

/* ---- a program: the rings (cached, by PCI), the first start the loaded way, vertices -------------------------------- */
#define PIPE7  (WARP_S | WARP_A | WARP_F)
#define PIPE15 (WARP_S | WARP_A | WARP_F | WARP_T2)

static void fresh(void)
{
    dma_state = 0, ring_wc = 0, lring = vring = NULL, warp_ring_mode = 0, warp_wc_status = 0;
    warp_use_dma = 1, warp_use_agp = 0, warp_ring_bytes = 262144, warp_list_div = 8, warp_kick_bytes = 6144;
    warp_dma_mem = WARP_MEM_AUTO, warp_ucode_cache = 1, warp_stall_ms = 0, warp_switch_drain = 0;
    warp_stalls = warp_failures = warp_uc_switches = warp_dma_kicks = 0;
    memset(warp_fail_diag, 0, sizeof warp_fail_diag);
    memset(&mga, 0, sizeof mga);
    mga.family = MGA_FAMILY_G400, mga.fifo_mask = 0x7F;
    mga_mmio = regs, mga_cmd_open = 0, mga_dma_pending = 0, mga_warp_pending = 0, mga_opmode = 0;
    held_rings = held_code = 0, uc_state = 0, uc_active = uc_primed = 0, running = 0, cur_pipe = sel_pipe = -1;
    ring_reset();
    chip = FETCHES, c_pa = c_sa = c_end = 0, wbusy = 0, crawl_sa = 0;
    resets = planned = syncs = sync_fail = in_planned = 0, reset_at = 0, wiaddr2 = 0, nev = 0, ev[0] = 0;
    now_us = 1000;
}

static int put_tri(void)
{
    mga_wvtx v[3];
    memset(v, 0, sizeof v);
    return warp_vertices(v, 3);
}

/* A program's start: pipe 7 the loaded way (its planned reset), the stream open. */
static void program(void)
{
    fresh();
    CHECK_EQ(warp_select(PIPE7), 0);
    CHECK_EQ(dma_state, 1);
    CHECK_EQ(running, 1);
    CHECK_EQ(mga_cmd_open, 1);
    CHECK_EQ(planned, 1);
    CHECK_EQ(uc_primed, 1);
    CHECK_EQ(wiaddr2, WMODE_START);             /* (loaded: from instruction address 0) */
}

/* The wait's verdict: failed once at site, as a stall or not, lo..hi us after the wait began (stall_t0, the WARPDIAG
 * build's), the diagnosis saying as much in ms; then recovered as fail() recovers. */
static void failed(int site, int stall, uint32_t lo, uint32_t hi)
{
    const uint32_t waited = reset_at - stall_t0;
    CHECK_EQ(warp_failures, 1);
    CHECK_EQ(warp_stalls, (uint32_t)stall);
    CHECK_EQ(warp_fail_diag[0], 1);
    CHECK_EQ(warp_fail_diag[1], (uint32_t)site);
    CHECK(reset_at != 0);
    if (waited < lo || waited > hi)
        fprintf(stderr, "test_warpstall: site %d: %lu us from the wait's start to the reset, not %lu..%lu\n", site,
                (unsigned long)waited, (unsigned long)lo, (unsigned long)hi);
    CHECK(waited >= lo && waited <= hi);
    CHECK(warp_fail_diag[16] >= lo / 1000u && warp_fail_diag[16] <= hi / 1000u);
    CHECK_EQ(resets, 2);                        /* (the start's planned one, and fail()'s) */
    CHECK_EQ(mga_cmd_open, 0);
    CHECK_EQ(running, 0);
    CHECK_EQ(uc_primed, 0);                     /* (the next start the loaded way) */
}

/* After a failure the next vertices start the pipe again, loaded (a planned reset, WIADDR2 at 0), and go on. */
static void recovers(void)
{
    wiaddr2 = 0xFFFFFFFFu;
    CHECK_EQ(put_tri(), 0);
    CHECK_EQ(planned, 2);
    CHECK_EQ(wiaddr2, WMODE_START);
    CHECK_EQ(running, 1);
    CHECK_EQ(mga_cmd_open, 1);
    CHECK_EQ(warp_failures, 1);
}

/* The flush's wait (site 2) on a stream stopped with the engine busy. */
static void flush_stall(int ms, int stall, uint32_t lo, uint32_t hi)
{
    program();
    warp_stall_ms = ms;
    CHECK_EQ(put_tri(), 0);
    chip = STALLS;
    dma_flush();
    failed(2, stall, lo, hi);
    recovers();
}

static void test_flush(void)
{
    /* the default, 100 ms: a stall 0.1 s after the wait's first look (every 1,024 polls: about 1 ms in) */
    flush_stall(0, 1, 100000, 102999);
    flush_stall(-3, 1, 100000, 102999);         /* (nothing sensible: the default) */
    flush_stall(250, 1, 250000, 252999);
    /* 1000 (or more): the 1 s limit alone, no stall counted: as before */
    flush_stall(1000, 0, 1000000, 1001999);
    flush_stall(5000, 0, 1000000, 1001999);
}

static void test_not_stalls(void)
{
    /* stopped with the engine idle: not a stall, the 1 s limit */
    program();
    CHECK_EQ(put_tri(), 0);
    chip = STOPS_IDLE;
    dma_flush();
    failed(2, 0, 1000000, 1001999);
    /* crawling, PRIMADDRESS on 4 bytes every 60 ms (the list's 40 bytes in 0.6 s): fetched, no failure */
    program();
    CHECK_EQ(put_tri(), 0);
    chip = CRAWLS, crawl_us = 60000, crawl_next = now_us + crawl_us;
    dma_flush();
    CHECK_EQ(warp_failures, 0);
    CHECK_EQ(warp_stalls, 0);
    CHECK_EQ(resets, 1);
    CHECK_EQ(mga_cmd_open, 1);
    CHECK_EQ(lused, 0);                         /* (the flush done: the list from its start) */
    CHECK(now_us - 1000 > 550000);
    /* SECADDRESS alone on (32 bytes every 60 ms for 0.48 s), PRIMADDRESS held at the run: no failure */
    program();
    CHECK_EQ(put_tri(), 0);
    chip = CRAWLS, crawl_us = 60000, crawl_next = now_us + crawl_us, crawl_sa = 8;
    dma_flush();
    CHECK_EQ(warp_failures, 0);
    CHECK_EQ(warp_stalls, 0);
    CHECK_EQ(lused, 0);
    /* crawling too slowly (a step every 150 ms): a stall at 100 ms without progress */
    program();
    CHECK_EQ(put_tri(), 0);
    chip = CRAWLS, crawl_us = 150000, crawl_next = now_us + crawl_us;
    dma_flush();
    failed(2, 1, 100000, 102999);
}

static void test_vertex_room(void)
{
    /* the vertex ring full (6 KB kicks, none fetched), the engine busy: vert_room gives up as a stall (site 3) */
    int i, r = 0;
    program();
    chip = STALLS;
    for (i = 0; i < 4000 && (r = put_tri()) == 0; i++)
        ;
    CHECK_EQ(r, -1);
    CHECK(i > 2000);                            /* (the ring's 224 KB at 96 bytes a triangle) */
    failed(3, 1, 100000, 100999);               /* (a look every 64 polls) */
    recovers();
}

static void test_kick_room(void)
{
    /* 64 kicks out, none fetched (512-byte kicks, the ring far from full): the next kick's wait for room (site 1) */
    int i;
    program();
    warp_kick_bytes = 512;
    chip = STALLS;
    for (i = 0; i < 1000 && !warp_failures; i++)
        CHECK_EQ(put_tri(), 0);                 /* (the kick that fails returns as if sent) */
    CHECK(i > 300 && i < 400);                  /* (64 kicks of 6 triangles, then the 65th) */
    failed(1, 1, 100000, 102999);
    recovers();
}

/* A switch in the stream: pipe 7 loaded, pipe 15 from memory (direct), then 15 -> 7 and 7 -> 15 in the stream. */
static void two_pipes(int drain)
{
    program();
    CHECK_EQ(warp_select(PIPE15), 0);
    CHECK_EQ(uc_active, 1);
    CHECK_EQ(cur_pipe, PIPE15);
    CHECK_EQ(put_tri(), 0);
    warp_switch_drain = drain;
}

static void test_drain(void)
{
    uint32_t end0;
    /* off (the default): no wait, the switch straight into the stream */
    two_pipes(0);
    nev = 0, syncs = 0;
    CHECK_EQ(warp_select(PIPE7), 0);
    CHECK_EQ(warp_uc_switches, 1);
    CHECK_EQ(syncs, 0);
    CHECK_STR(ev, "ug");
    CHECK_EQ(wiaddr2, uc_phys[PIPE7] | WMODE_START);
    /* on: the engine idle first (the vertices queued sent and fetched), then the switch; either way */
    two_pipes(1);
    nev = 0, syncs = 0, end0 = c_end;
    CHECK(mga_dma_pending);
    CHECK_EQ(warp_select(PIPE7), 0);
    CHECK_EQ(warp_uc_switches, 1);
    CHECK_EQ(syncs, 1);
    CHECK_STR(ev, "Sug");
    CHECK(c_end != end0);                       /* (the triangle's run kicked by the drain's flush) */
    CHECK_EQ(put_tri(), 0);
    nev = 0;
    CHECK_EQ(warp_select(PIPE15), 0);
    CHECK_EQ(warp_uc_switches, 2);
    CHECK_STR(ev, "Sug");
    CHECK_EQ(wiaddr2, uc_phys[PIPE15] | WMODE_START);
    CHECK_EQ(warp_failures, 0);
    /* on, the wait timed out (engine_sync's reset): no switch; the next vertices start pipe 7 the loaded way */
    two_pipes(1);
    nev = 0, sync_fail = 1;
    CHECK_EQ(warp_select(PIPE7), 0);
    CHECK_EQ(warp_uc_switches, 0);
    CHECK_STR(ev, "S");
    CHECK_EQ(running, 0);
    CHECK_EQ(mga_cmd_open, 0);
    sync_fail = 0;
    wiaddr2 = 0xFFFFFFFFu;
    CHECK_EQ(put_tri(), 0);
    CHECK_EQ(cur_pipe, PIPE7);
    CHECK_EQ(wiaddr2, WMODE_START);
    CHECK_EQ(planned, 2);
}

int unit_main(void)
{
    test_flush();
    test_not_stalls();
    test_vertex_room();
    test_kick_room();
    test_drain();
    return 0;
}
