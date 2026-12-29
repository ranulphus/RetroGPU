/* test_xmsring.c - hal/src/warp.c's DMA rings' setup (dma_setup) and give-back (warp_release, the XMS block's stop)
 * against models of the program's memory: conventional memory with room or without (sys_dos_alloc), GLOS's DRAW
 * CACHE given or refused (sys_cache_wc; for an XMS block by its error, and 2.45's write-through, sys_cache_type's type
 * 4, by GLOS's minor, sys_glos_minor), VDS's lock (contiguous or not), an XMS driver (sys_xms_alloc: none, room up to
 * a size, the mapping refused as in a GLOS machine), and the PC's AGP (none, or a 440BX's and a G400's capabilities).
 * Checked (docs/g400-warp.md, "Memory"): the order (DOS write-combining, XMS write-combining, DOS cached, XMS cached,
 * none), each switch (warp_dma_mem, DGL_DMA_MEM's hook), where the rings went (warp_ring_mem, warp_ring_mode 4 more in
 * XMS, their physical address and the 64 KB alignment of write-combining rings), that a program DOS has room for never
 * touches XMS, that every XMS block refused or released is given back, the stop's reset only while the chip may still
 * fetch, and an XMS block's write-through (bench A's Pentium II without the PAT under GLOS 2.45): asked only when
 * write-combining was refused for want of the PAT by GLOS 2.45 or later, fetched by AGP like write-combining when
 * given (warp_ring_mode 8 more, warp_wc_status 2), the cached rings by PCI when refused or not asked. */
#include "unit.h"
#include <stdlib.h>
#include <string.h>
#include "mga/sys.h"
#include "../../hal/src/warp.c"                 /* (its statics: dma_setup, the rings, xms_held) */

/* ---- the chip: STATUS, and what the HAL's other files would do -------------------------------------------------- */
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
static uint32_t status;                 /* STATUS: bit 17 endprdmasts */
static uint8_t regs[0x4000];            /* (mga_mmio: mapped) */
static int resets;
uint32_t mga_host_rd32(uint32_t off) { return off == MGAREG_STATUS ? status : 0; }
void mga_host_wr32(uint32_t off, uint32_t v) { (void)off, (void)v; }
uint8_t mga_host_rd8(uint32_t off) { (void)off; return 0; }
void mga_host_wr8(uint32_t off, uint8_t v) { (void)off, (void)v; }
void engine_reset(void) { resets++; }
void engine_reset_planned(void) { resets++; }
int engine_sync(uint32_t limit) { (void)limit; return 0; }
void engine_warp_order(void) { }
void fifo_reserve(int n) { (void)n; }
void fifo_reset(void) { }
uint32_t mga_dwgsync_next(void) { return 0; }
/* PCI configuration: nothing (no AGP), or with `agp` an Intel 440BX (0:0.0, its AGP capability at A0h) and the card at
 * 1:0.0 (its AGP capability at F0h), each with 1x, 2x and sideband addressing; writes kept, so agp_enable's read-back
 * holds */
static int agp;
static uint32_t bridge_cfg[64], card_cfg[64];
static uint32_t *cfg(int b, int d, int f)
{
    return !agp || d || f ? NULL : b == 0 ? bridge_cfg : b == 1 ? card_cfg : NULL;
}
uint32_t mga_pci_read32(int b, int d, int f, int reg)
{
    uint32_t *c = cfg(b, d, f);
    return c ? c[(reg & 0xFF) >> 2] : 0;
}
void mga_pci_write32(int b, int d, int f, int reg, uint32_t v)
{
    uint32_t *c = cfg(b, d, f);
    if (c)
        c[(reg & 0xFF) >> 2] = v;
}
void setup_forget_dwgctl(void) { }
uint32_t sys_time_us(void) { return 0; }

/* ---- conventional memory: one block of at most dos_room bytes at a time (segment 2100h) ------------------------- */
static uint8_t low[0x60000];
static uint32_t dos_room;
static int dos_held, dos_asks, vds_ok, vds_locks;
void *sys_dos_alloc(uint32_t bytes, uint16_t *seg)
{
    dos_asks++;
    if (dos_held || bytes > dos_room || bytes > sizeof low)
        return NULL;
    dos_held = 1;
    *seg = 0x2100;
    return low;
}
void sys_dos_free(void *p) { CHECK(p == low && dos_held); dos_held = 0; }
int vds_lock_life(uint32_t lin, uint32_t bytes, uint32_t *phys, void (*stop)(void))
{
    (void)bytes, (void)stop;
    if (!vds_ok)
        return -1;
    vds_locks++;
    *phys = lin;
    return 0;
}

/* ---- GLOS's DRAW CACHE: given or refused; the last range made write-combining, the last made write-through, and the
 *      last put back. An XMS block's write-combining refused by xms_wc_err (GLOS_E_FUNCTION 1: a CPU without the PAT,
 *      GLOS_E_ARGUMENT 3: a GLOS before 2.44), its write-through (type 4) by xms_wt_err; GLOS's minor glos_minor */
static int glos, glos_minor, xms_wc_err, xms_wt_err, minor_asks, wt_asks;
static uint32_t wc_lin, wc_bytes, wt_lin, wt_bytes, back_lin, back_bytes, back_type;
static uint8_t ext[0x80000 + 0x10000];          /* (the XMS block's memory: below) */
static int in_xms(uint32_t lin)
{
    return lin >= (uint32_t)(uintptr_t)ext && lin < (uint32_t)(uintptr_t)ext + sizeof ext;
}
int sys_cache_wc_err;
int sys_cache_wc(uint32_t lin, uint32_t bytes)
{
    if (!glos)
        return sys_cache_wc_err = -1;
    if (in_xms(lin) && xms_wc_err)
        return sys_cache_wc_err = xms_wc_err, -1;
    wc_lin = lin, wc_bytes = bytes;
    return sys_cache_wc_err = 0;
}
int sys_cache_type(uint32_t lin, uint32_t bytes, unsigned type)
{
    if (type == 4u) {
        CHECK(in_xms(lin));                     /* (never conventional memory's: GLOS refuses type 4 there) */
        wt_asks++;
        if (!glos)
            return sys_cache_wc_err = -1;
        if (xms_wt_err)
            return sys_cache_wc_err = xms_wt_err, -1;
        wt_lin = lin, wt_bytes = bytes;
        return sys_cache_wc_err = 0;
    }
    back_lin = lin, back_bytes = bytes, back_type = type;
    return glos ? 0 : -1;
}
int sys_glos_minor(void)
{
    minor_asks++;
    return glos ? glos_minor : -1;
}
uint32_t sys_linear(const volatile void *p) { return (uint32_t)(uintptr_t)p; }

/* ---- the XMS driver: none, or blocks up to xms_room bytes at XMS_PHYS (not 64 KB aligned); mapping refused like a
 *      GLOS machine's (8021h) ---------------------------------------------------------------------------------- */
#define XMS_PHYS 0x00523400u
static int xms_driver, xms_map_ok, xms_held_m, xms_allocs, xms_frees;
static uint32_t xms_room, xms_bytes;
static void (*xms_stopfn)(void);
uint32_t sys_xms_err;
void *sys_xms_alloc(uint32_t bytes, uint32_t *phys, void (*stop)(void))
{
    if (xms_held_m)
        return sys_xms_err = SYS_XMS_ERR(SYS_XMS_HELD, 0), NULL;
    if (!xms_driver)
        return sys_xms_err = SYS_XMS_ERR(SYS_XMS_NONE, 0), NULL;
    xms_allocs++;
    if (bytes > xms_room || bytes > sizeof ext)
        return sys_xms_err = SYS_XMS_ERR(SYS_XMS_ALLOC, 0xA0), NULL;
    if (!xms_map_ok)
        return sys_xms_err = SYS_XMS_ERR(SYS_XMS_MAP, 0x8021), NULL;
    xms_held_m = 1, xms_bytes = bytes, xms_stopfn = stop;
    *phys = XMS_PHYS;
    sys_xms_err = 0;
    return ext;
}
void sys_xms_free(void) { CHECK(xms_held_m); xms_held_m = 0, xms_frees++; }
void sys_xms_exit(void)
{
    if (xms_held_m) {
        xms_stopfn();
        sys_xms_free();
    }
}
static int env_mem = -1;
int sys_dma_mem_env(void) { return env_mem; }

/* A program's start: nothing set up, the chip idle; then the PC's memory as the case has it. */
static void fresh(uint32_t dos, int g, int vds, int drv, uint32_t xroom, int map)
{
    dma_state = 0, ring_wc = 0, xms_held = 0, xms_wc_bytes = 0, lring = vring = NULL;
    warp_wc_status = 0, warp_ring_mode = 0, warp_ring_kb = 0, warp_ring_mem = 0, warp_agp_xfer = 0;
    warp_dma_mem = WARP_MEM_AUTO, env_mem = -1;
    warp_use_dma = 1, warp_use_agp = 1, warp_ring_bytes = 262144, warp_list_div = 8;
    mga.family = MGA_FAMILY_G400;
    dos_room = dos, dos_held = 0, dos_asks = 0, vds_ok = vds, vds_locks = 0;
    glos = g, wc_lin = wc_bytes = back_lin = back_bytes = back_type = 0;
    glos_minor = 45, xms_wc_err = xms_wt_err = 0, minor_asks = wt_asks = 0, wt_lin = wt_bytes = 0, sys_cache_wc_err = 0;
    agp = 0, agp_hcap = 0, agp_on = 0, warp_agp_rate_on = 0, mga.bus = 1;
    memset(bridge_cfg, 0, sizeof bridge_cfg), memset(card_cfg, 0, sizeof card_cfg);
    bridge_cfg[0x00 >> 2] = 0x71908086u;        /* (an Intel 440BX: 1x at most) */
    bridge_cfg[0x34 >> 2] = 0xA0u;
    bridge_cfg[0xA0 >> 2] = 0x00100002u;        /* (AGP 1.0, the last capability) */
    bridge_cfg[0xA4 >> 2] = 0x1F000203u;        /* (31 requests, sideband, 2x and 1x) */
    card_cfg[0xF0 >> 2] = 0x00200002u;
    card_cfg[0xF4 >> 2] = 0x1F000203u;
    xms_driver = drv, xms_room = xroom, xms_map_ok = map, xms_held_m = 0, xms_allocs = xms_frees = 0;
    mga_mmio = regs;
    sys_xms_err = 0, status = 1u << 17, resets = 0, running = 0, mga_cmd_open = 0, kq_head = kq_tail = 0;
}

#define WC_DOS (262144u + 0x10000u - 16u)

static void test_dos_first(void)
{
    /* DOS has room for the write-combining rings and GLOS gives them: as before, no XMS asked */
    fresh(0x60000, 1, 1, 1, 0x80000, 1);
    dma_setup();
    CHECK_EQ(dma_state, 1);
    CHECK_EQ(warp_ring_mem, WARP_MEM_DOS);
    CHECK_EQ(warp_ring_mode, 2);
    CHECK_EQ(warp_wc_status, 1);
    CHECK_EQ(lphys, 0x30000u);                  /* (segment 2100h, aligned up to 64 KB) */
    CHECK((uint8_t *)lring == low + 0xF000);
    CHECK_EQ(xms_allocs, 0);
    CHECK_EQ(warp_ring_kb, 256);
    /* ... and without GLOS: the cached rings in DOS memory, as before, XMS never asked */
    fresh(0x60000, 0, 1, 1, 0x80000, 1);
    dma_setup();
    CHECK_EQ(warp_ring_mem, WARP_MEM_DOS);
    CHECK_EQ(warp_ring_mode, 1);
    CHECK_EQ(warp_wc_status, -2);
    CHECK_EQ(lphys, 0x21000u);
    CHECK_EQ(xms_allocs, 0);
    /* DOS has 256 KB but not the write-combining block, no GLOS: XMS's write-combining tried, refused and given back,
     * then DOS's cached rings, as before */
    fresh(WC_DOS - 16, 0, 1, 1, 0x80000, 1);
    dma_setup();
    CHECK_EQ(warp_ring_mem, WARP_MEM_DOS);
    CHECK_EQ(warp_ring_mode, 1);
    CHECK_EQ(warp_ring_kb, 256);
    CHECK_EQ(warp_wc_status, -2);
    CHECK_EQ(xms_allocs, 1);
    CHECK_EQ(xms_frees, 1);
    CHECK(!xms_held_m && !xms_held);
}

static void test_xms_wc(void)
{
    uint32_t want;
    /* DOS without room for the write-combining block, GLOS gives XMS's: rings in XMS, 64 KB aligned */
    fresh(0x30000, 1, 1, 1, 0x80000, 1);
    dma_setup();
    CHECK_EQ(dma_state, 1);
    CHECK_EQ(warp_ring_mem, WARP_MEM_XMS);
    CHECK_EQ(warp_ring_mode, 6);
    CHECK_EQ(warp_wc_status, 1);
    CHECK_EQ(xms_bytes, 262144u + 0x10000u);
    want = (XMS_PHYS + 0xFFFFu) & ~0xFFFFu;
    CHECK_EQ(lphys, want);
    CHECK((uint8_t *)lring == ext + (want - XMS_PHYS));
    CHECK_EQ(wc_lin, sys_linear(ext + (want - XMS_PHYS)));
    CHECK_EQ(wc_bytes, 262144u);
    CHECK_EQ(vphys, lphys + lcap * 4u);
    CHECK(!dos_held);                           /* (only the WC block was asked of DOS, and refused) */
    CHECK_EQ(dos_asks, 1);
    /* the window's close: the block given back, its pages write-back again, the rings set up at the next select */
    warp_release();
    CHECK_EQ(xms_frees, 1);
    CHECK_EQ(dma_state, 0);
    CHECK_EQ(back_type, 6);
    CHECK_EQ(back_lin, wc_lin);
    CHECK_EQ(back_bytes, 262144u);
    CHECK_EQ(resets, 0);                        /* (idle: no reset) */
    CHECK_EQ(warp_ring_mode, 6);                /* (kept for the close's line) */
    warp_release();                             /* (twice: nothing) */
    CHECK_EQ(xms_frees, 1);
    dma_setup();
    CHECK_EQ(warp_ring_mem, WARP_MEM_XMS);
    CHECK_EQ(xms_allocs, 2);
}

static void test_xms_plain(void)
{
    /* no DOS memory at all, no GLOS: XMS's write-combining refused and given back, then XMS's cached rings */
    fresh(0, 0, 1, 1, 0x80000, 1);
    dma_setup();
    CHECK_EQ(dma_state, 1);
    CHECK_EQ(warp_ring_mem, WARP_MEM_XMS);
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(warp_wc_status, -2);
    CHECK_EQ(warp_ring_kb, 256);
    CHECK_EQ(lphys, XMS_PHYS);
    CHECK_EQ(xms_allocs, 2);
    CHECK_EQ(xms_frees, 1);
    /* XMS with 64 KB free: halved to it */
    fresh(0, 0, 1, 1, 0x10000, 1);
    dma_setup();
    CHECK_EQ(warp_ring_mem, WARP_MEM_XMS);
    CHECK_EQ(warp_ring_kb, 64);
    CHECK_EQ(warp_wc_status, -1);               /* (no room for the WC block, in DOS or XMS) */
    /* DOS memory VDS can't lock contiguous (EMM386's pages): XMS's cached rings */
    fresh(0x60000, 0, 0, 1, 0x80000, 1);
    dma_setup();
    CHECK_EQ(warp_ring_mem, WARP_MEM_XMS);
    CHECK_EQ(warp_ring_mode, 5);
    CHECK(!dos_held);
    /* the G200 (no write-combining rings without warp_agp_rate) with no DOS memory: XMS's cached rings, one block */
    fresh(0, 1, 1, 1, 0x80000, 1);
    mga.family = MGA_FAMILY_G200;
    dma_setup();
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(xms_allocs, 1);
    CHECK_EQ(warp_wc_status, 0);
}

static void test_none(void)
{
    /* no DOS memory, no XMS driver: no rings (the CPU feeds the WARP) */
    fresh(0, 1, 1, 0, 0, 1);
    dma_setup();
    CHECK_EQ(dma_state, -1);
    CHECK_EQ(warp_ring_mem, 0);
    CHECK_EQ(warp_ring_mode, 0);
    CHECK_EQ(sys_xms_err >> 16, SYS_XMS_NONE);
    /* a GLOS machine: the mapping refused (8021h): no rings, one try a step, nothing held */
    fresh(0, 1, 1, 1, 0x80000, 0);
    dma_setup();
    CHECK_EQ(dma_state, -1);
    CHECK_EQ(xms_allocs, 2);                    /* (write-combining, then cached: not halved) */
    CHECK_EQ(sys_xms_err, SYS_XMS_ERR(SYS_XMS_MAP, 0x8021));
    CHECK(!xms_held_m && !xms_held);
    /* warp_use_dma 0: nothing asked */
    fresh(0x60000, 1, 1, 1, 0x80000, 1);
    warp_use_dma = 0;
    dma_setup();
    CHECK_EQ(dma_state, -1);
    CHECK_EQ(dos_asks + xms_allocs, 0);
}

static void test_switches(void)
{
    /* dma_mem=xms with room everywhere: DOS never asked */
    fresh(0x60000, 1, 1, 1, 0x80000, 1);
    warp_dma_mem = WARP_MEM_XMS;
    dma_setup();
    CHECK_EQ(warp_ring_mem, WARP_MEM_XMS);
    CHECK_EQ(warp_ring_mode, 6);
    CHECK_EQ(dos_asks, 0);
    /* ... the same by DGL_DMA_MEM's hook, without GLOS: XMS's cached rings */
    fresh(0x60000, 0, 1, 1, 0x80000, 1);
    env_mem = WARP_MEM_XMS;
    dma_setup();
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(dos_asks, 0);
    /* dma_mem=dos with no DOS memory: no rings, XMS never asked */
    fresh(0, 1, 1, 1, 0x80000, 1);
    warp_dma_mem = WARP_MEM_DOS;
    dma_setup();
    CHECK_EQ(dma_state, -1);
    CHECK_EQ(xms_allocs, 0);
    /* the program's setting wins over the hook's */
    fresh(0, 1, 1, 1, 0x80000, 1);
    warp_dma_mem = WARP_MEM_DOS;
    env_mem = WARP_MEM_XMS;
    dma_setup();
    CHECK_EQ(xms_allocs, 0);
    /* DGL_DMA_MEM=auto: as unset */
    fresh(0x60000, 1, 1, 1, 0x80000, 1);
    env_mem = WARP_MEM_AUTO;
    dma_setup();
    CHECK_EQ(warp_ring_mem, WARP_MEM_DOS);
    CHECK_EQ(xms_allocs, 0);
}

static void test_stop(void)
{
    /* the port's give-back at exit or a fault (sys_xms_exit: the stop, then the free), the chip still fetching: reset */
    fresh(0, 1, 1, 1, 0x80000, 1);
    dma_setup();
    CHECK_EQ(warp_ring_mem, WARP_MEM_XMS);
    mga_cmd_open = 1, running = 1, kq_tail = 3;
    status = 0;                                 /* (endprdmasts clear) */
    sys_xms_exit();
    CHECK_EQ(resets, 1);
    CHECK_EQ(mga_cmd_open, 0);
    CHECK_EQ(running, 0);
    CHECK_EQ(dma_state, 0);
    CHECK_EQ(xms_frees, 1);
    CHECK(!xms_held);
    warp_release();                             /* (the close after: nothing more) */
    CHECK_EQ(xms_frees, 1);
    /* the same with the channel ended: no reset */
    fresh(0, 1, 1, 1, 0x80000, 1);
    dma_setup();
    running = 1, kq_tail = 2;
    sys_xms_exit();
    CHECK_EQ(resets, 0);
    CHECK_EQ(xms_frees, 1);
    /* a fault's stop with a stream that never kicked: no reset either */
    fresh(0, 1, 1, 1, 0x80000, 1);
    dma_setup();
    status = 0;
    sys_xms_exit();
    CHECK_EQ(resets, 0);
    /* DOS memory's rings: warp_release leaves them */
    fresh(0x60000, 1, 1, 1, 0x80000, 1);
    dma_setup();
    warp_release();
    CHECK_EQ(dma_state, 1);
    CHECK(dos_held);
}

/* An XMS block's rings under GLOS with the PC's AGP (a 440BX and a G400, as bench A): 16 KB of DOS memory (a game
 * that needs nearly all of it, Car & Driver), so the XMS block is asked for (path 2), and refused, the cached rings
 * in XMS (path 4); GLOS's answers as the case has them. */
#define DOS_SHORT 0x4000u
static void wt_case(uint32_t minor, int wc_err, int wt_err)
{
    fresh(DOS_SHORT, 1, 1, 1, 0x80000, 1);
    agp = 1;
    glos_minor = (int)minor, xms_wc_err = wc_err, xms_wt_err = wt_err;
    dma_setup();
    CHECK_EQ(dma_state, 1);
}

static void test_xms_wt(void)
{
    const uint32_t want = (XMS_PHYS + 0xFFFFu) & ~0xFFFFu, lin = sys_linear(ext + (want - XMS_PHYS));
    /* 1. write-combining given (a CPU with the PAT): fetched by AGP (7), nothing more asked */
    wt_case(45, 0, 0);
    CHECK_EQ(warp_ring_mem, WARP_MEM_XMS);
    CHECK_EQ(warp_ring_mode, 7);
    CHECK_EQ(warp_wc_status, 1);
    CHECK_EQ(warp_agp_xfer, 1);
    CHECK_EQ(warp_agp_rate_on, 1);              /* (the 440BX: 1x) */
    CHECK_EQ(bridge_cfg[0xA8 >> 2] & 0x30Fu, 0x301u);   /* (the bridge's AGP on: 1x, sideband) */
    CHECK(ring_wc);
    CHECK_EQ(wc_lin, lin);
    CHECK_EQ(minor_asks + wt_asks, 0);
    /* ... the same without the PC's AGP: write-combining by PCI (6), as before */
    fresh(DOS_SHORT, 1, 1, 1, 0x80000, 1);
    dma_setup();
    CHECK_EQ(warp_ring_mode, 6);
    CHECK_EQ(warp_agp_xfer, 0);

    /* 2. write-combining refused for want of the PAT (GLOS_E_FUNCTION) by GLOS 2.45: write-through asked on the same
     * 64 KB-aligned rings and given, fetched by AGP like write-combining (15: 3 + 4 in XMS + 8 write-through) */
    wt_case(45, 1, 0);
    CHECK_EQ(warp_ring_mem, WARP_MEM_XMS);
    CHECK_EQ(warp_ring_mode, 15);
    CHECK_EQ(warp_wc_status, 2);
    CHECK_EQ(sys_cache_wc_err, 0);
    CHECK_EQ(warp_agp_xfer, 1);
    CHECK(ring_wc);                             /* (the kick's drain, AGP again after a warp_stop) */
    CHECK_EQ(minor_asks, 1);
    CHECK_EQ(wt_asks, 1);
    CHECK_EQ(wt_lin, lin);
    CHECK_EQ(wt_bytes, 262144u);
    CHECK_EQ(lphys, want);
    CHECK_EQ(wc_bytes, 0u);                     /* (write-combining never given) */
    CHECK_EQ(xms_frees, 0);
    /* the window's close: the pages write-back again, the block given back, write-through forgotten */
    warp_release();
    CHECK_EQ(back_type, 6);
    CHECK_EQ(back_lin, lin);
    CHECK_EQ(back_bytes, 262144u);
    CHECK_EQ(xms_frees, 1);
    CHECK(!ring_wc);
    CHECK_EQ(warp_ring_mode, 15);               /* (kept for the close's line) */
    dma_setup();                                /* (the next window's: the same again) */
    CHECK_EQ(warp_ring_mode, 15);
    CHECK_EQ(wt_asks, 2);
    /* ... and the next with agp=0 (no write-combining rings asked): cached in XMS (5), not write-through's 13 from the
     * status the last setup left */
    warp_release();
    warp_use_agp = 0;
    dma_setup();
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(wt_asks, 2);
    CHECK_EQ(warp_wc_status, 2);                /* (not asked again: as it was) */
    /* ... without the PC's AGP: write-through by PCI (14) */
    fresh(DOS_SHORT, 1, 1, 1, 0x80000, 1);
    xms_wc_err = 1;
    dma_setup();
    CHECK_EQ(warp_ring_mode, 14);
    CHECK_EQ(warp_wc_status, 2);
    CHECK_EQ(warp_agp_xfer, 0);
    /* ... and a later GLOS the same */
    wt_case(46, 1, 0);
    CHECK_EQ(warp_ring_mode, 15);

    /* 3. GLOS 2.44 (write-combining refused for the PAT, no write-through yet): not asked, the block given back, the
     * cached rings in XMS by PCI (5) as before 2.45 (Glide's wc=-2/1) */
    wt_case(44, 1, 0);
    CHECK_EQ(warp_ring_mem, WARP_MEM_XMS);
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(warp_wc_status, -2);
    CHECK_EQ(sys_cache_wc_err, 1);
    CHECK_EQ(warp_agp_xfer, 0);
    CHECK(!ring_wc);
    CHECK_EQ(minor_asks, 1);
    CHECK_EQ(wt_asks, 0);
    CHECK_EQ(xms_allocs, 2);                    /* (the aligned block, then the cached one) */
    CHECK_EQ(xms_frees, 1);
    /* ... write-combining refused with GLOS_E_ARGUMENT (a GLOS before 2.44, no XMS pages at all): write-through not
     * asked, nor the minor */
    wt_case(45, 3, 0);
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(warp_wc_status, -2);
    CHECK_EQ(sys_cache_wc_err, 3);
    CHECK_EQ(minor_asks + wt_asks, 0);
    /* ... a GLOS saying 2.45 that answers GLOS_E_ARGUMENT to type 4 anyway: cached by PCI */
    wt_case(45, 1, 3);
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(warp_wc_status, -2);
    CHECK_EQ(sys_cache_wc_err, 3);
    CHECK_EQ(wt_asks, 1);
    CHECK_EQ(warp_agp_xfer, 0);
    CHECK(!ring_wc);
    /* ... no GLOS: neither asked */
    fresh(DOS_SHORT, 0, 1, 1, 0x80000, 1);
    agp = 1;
    dma_setup();
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(minor_asks + wt_asks, 0);
    CHECK_EQ(warp_agp_xfer, 0);

    /* 4. write-through refused (GLOS_E_FUNCTION: a CPU with the PAT; GLOS_E_REFUSED): the block given back, cached by
     * PCI */
    wt_case(45, 1, 1);
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(warp_wc_status, -2);
    CHECK_EQ(sys_cache_wc_err, 1);
    CHECK_EQ(wt_asks, 1);
    CHECK_EQ(warp_agp_xfer, 0);
    CHECK_EQ(xms_frees, 1);
    CHECK(!ring_wc);
    wt_case(45, 1, 19);
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(sys_cache_wc_err, 19);
    /* ... with DOS room for the cached rings (not the aligned block): DOS's (1), as for any refusal */
    fresh(0x40000, 1, 1, 1, 0x80000, 1);
    agp = 1, xms_wc_err = 1, xms_wt_err = 1;
    dma_setup();
    CHECK_EQ(warp_ring_mem, WARP_MEM_DOS);
    CHECK_EQ(warp_ring_mode, 1);
    CHECK_EQ(warp_wc_status, -2);

    /* conventional memory's write-combining (the fixed MTRRs) given: AGP (3), the XMS path never reached */
    fresh(0x60000, 1, 1, 1, 0x80000, 1);
    agp = 1, xms_wc_err = 1;
    dma_setup();
    CHECK_EQ(warp_ring_mem, WARP_MEM_DOS);
    CHECK_EQ(warp_ring_mode, 3);
    CHECK_EQ(xms_allocs + minor_asks + wt_asks, 0);
    /* dma_mem=xms on bench A's PC under 2.45: write-through by AGP */
    fresh(0x60000, 1, 1, 1, 0x80000, 1);
    agp = 1, xms_wc_err = 1;
    warp_dma_mem = WARP_MEM_XMS;
    dma_setup();
    CHECK_EQ(warp_ring_mode, 15);
    CHECK_EQ(dos_asks, 0);
    /* the G200 (no write-combining rings): neither asked, as before */
    fresh(0, 1, 1, 1, 0x80000, 1);
    agp = 1, xms_wc_err = 1;
    mga.family = MGA_FAMILY_G200;
    dma_setup();
    CHECK_EQ(warp_ring_mode, 5);
    CHECK_EQ(minor_asks + wt_asks, 0);
}

int unit_main(void)
{
    test_dos_first();
    test_xms_wc();
    test_xms_plain();
    test_none();
    test_switches();
    test_stop();
    test_xms_wt();
    return 0;
}
