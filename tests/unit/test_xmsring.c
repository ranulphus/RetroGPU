/* test_xmsring.c - hal/src/warp.c's DMA rings' setup (dma_setup) and give-back (warp_release, the XMS block's stop)
 * against models of the program's memory: conventional memory with room or without (sys_dos_alloc), GLOS's DRAW
 * CACHE given or refused (sys_cache_wc), VDS's lock (contiguous or not), and an XMS driver (sys_xms_alloc: none, room
 * up to a size, the mapping refused as in a GLOS machine). Checked (docs/g400-warp.md, "Memory"): the order (DOS
 * write-combining, XMS write-combining, DOS cached, XMS cached, none), each switch (warp_dma_mem, DGL_DMA_MEM's hook),
 * where the rings went (warp_ring_mem, warp_ring_mode 4 more in XMS, their physical address and the 64 KB alignment of
 * write-combining rings), that a program DOS has room for never touches XMS, that every XMS block refused or released is
 * given back, and the stop's reset only while the chip may still fetch. */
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
void fifo_reserve(int n) { (void)n; }
void fifo_reset(void) { }
uint32_t mga_dwgsync_next(void) { return 0; }
uint32_t mga_pci_read32(int b, int d, int f, int reg) { (void)b, (void)d, (void)f, (void)reg; return 0; }
void mga_pci_write32(int b, int d, int f, int reg, uint32_t v) { (void)b, (void)d, (void)f, (void)reg, (void)v; }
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

/* ---- GLOS's DRAW CACHE: given or refused; the last range made write-combining and the last put back ------------- */
static int glos;
static uint32_t wc_lin, wc_bytes, back_lin, back_bytes, back_type;
int sys_cache_wc_err;
int sys_cache_wc(uint32_t lin, uint32_t bytes)
{
    if (!glos)
        return sys_cache_wc_err = -1;
    wc_lin = lin, wc_bytes = bytes;
    return 0;
}
int sys_cache_type(uint32_t lin, uint32_t bytes, unsigned type)
{
    back_lin = lin, back_bytes = bytes, back_type = type;
    return glos ? 0 : -1;
}
uint32_t sys_linear(const volatile void *p) { return (uint32_t)(uintptr_t)p; }

/* ---- the XMS driver: none, or blocks up to xms_room bytes at XMS_PHYS (not 64 KB aligned); mapping refused like a
 *      GLOS machine's (8021h) ---------------------------------------------------------------------------------- */
#define XMS_PHYS 0x00523400u
static uint8_t ext[0x80000 + 0x10000];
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

int unit_main(void)
{
    test_dos_first();
    test_xms_wc();
    test_xms_plain();
    test_none();
    test_switches();
    test_stop();
    return 0;
}
