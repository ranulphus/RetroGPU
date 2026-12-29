/* settle.c - a card's engine brought to rest for GLOS's kernel (rg/settle.h; the windowed DOS-GL plan, W0): drained
 * within a bounded wait, else reset as the family's layer resets it, its command processor or queue stopped. Each
 * family's sequence is its layer's own (named below), on the registers GLOS mapped instead of the layer's mapping;
 * register names from the layers' headers. No C library: GLOS's kernel builds this file. */
#include "rg/settle.h"
#include "mga/hal.h"
#include "mga/mmio.h"
#include "mga/regs_mga.h"
#include "mga/sys.h"
#include "nvidia/tnt2.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#define RADEON_GA_RESET_BODY                /* (the R300 to R500 families' reset; the R500's shared with engine2d.c) */
#include "radeon/r500reset.h"
#include "rage/r128.h"
#include "rage/regs_r128.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "3dlabs/regs_pm2.h"
#include "s3/virge.h"
#include "s3/regs_virge.h"
#include "sis/regs_sis6326.h"

#define DRAIN_US    100000u             /* the wait for work already queued to finish */
#define DRAIN_POLLS 400000u             /* ... bounded by reads too (each a bus cycle, ~0.3-1 us), whatever the clock */

typedef int (*idle_fn)(const volatile uint32_t *r, int arg);

/* Polls until idle(r, arg), at most us microseconds by the clock and DRAIN_POLLS reads: 1 idle, 0 not. */
static int wait_idle(const volatile uint32_t *r, int arg, idle_fn idle, uint32_t us)
{
    const uint32_t t0 = sys_time_us();
    uint32_t polls;
    for (polls = 0; polls < DRAIN_POLLS; polls++) {
        if (idle(r, arg))
            return 1;
        if ((polls & 63u) == 63u && sys_time_us() - t0 > us)
            break;
    }
    return idle(r, arg);
}

#define R(o) r[(o) / 4]

/* ---- The Matrox cards: the HAL's own (GLOS's desktop maps it) -------------------------------------------------- */

#define MGA_ST_ENDPRDMA (1u << 17)          /* STATUS's endprdmasts: the primary and secondary DMA channels both done */
#define MGA_DMA_NONE  0                     /* mga_idle's arg: no DMA test (the G100) */
#define MGA_DMA_RING  1                     /* ... the primary ring at the end the program last handed over */
#define MGA_DMA_ENDED 2                     /* ... the channels stopped (after a reset, whose stop leaves the ring's
                                               ends where they were) */

/* engine_sync's test (the bus FIFO empty, the drawing engine not busy); on the WARP families (the G200 and the G400
   family) after their DMA's: endprdmasts with PRIMADDRESS at PRIMEND (warp.c's dma_wait: endprdmasts alone can still
   read set just after a kick that moved PRIMEND on), so the WARPs have had every vertex and the engine has drawn what
   they set up: the WARP path's own sync, dma_wait then engine_sync's test. */
static int mga_idle(const volatile uint32_t *r, int dma)
{
    if (dma != MGA_DMA_NONE &&
        (!(R(MGAREG_STATUS) & MGA_ST_ENDPRDMA) ||
         (dma == MGA_DMA_RING && ((R(MGAREG_PRIMADDRESS) ^ R(MGAREG_PRIMEND)) & ~3u))))
        return 0;
    return (R(MGAREG_FIFOSTATUS) & (1u << 9)) && !(R(MGAREG_STATUS) & STATUS_DWGENGSTS);    /* (engine_sync's) */
}

/* The WARPs suspended, bypassing the FIFO (warp.c's fail and warp_abort): once their work is done, or before a reset
   (a reset with the WARPs still fetching code hung bench-g400's PC; suspended first, it never did). */
static void mga_warps_off(volatile uint32_t *r, int fam)
{
    R(fam == MGA_FAMILY_G400 ? MGAREG_WIADDRNB2 : MGAREG_WIADDRNB) = WMODE_SUSPEND;
}

/* Nothing more is fed: the program is stopped (at a safe point, or killed) before GLOS settles, and nothing here moves
   PRIMEND. A bounded wait for its ring to end and the engine to finish what it was given (mga_idle), then the WARPs
   suspended. Else the reset: the WARPs suspended first; the HAL's engine_reset (MGAREG_RST pulsed, which stops the DMA
   and the WARPs; a G450's memory set up again by mga_memory_reinit; the HAL's FIFO count and target written again;
   GLOS's watchdog uses it too, kernel/gfx/mga.c); and the WARPs' code fetch from memory off (WMISC 0), so the
   program's next start loads its code: never a start from memory straight after a reset (a G400 takes no vertices
   then, and hung the PC once; warp.c's own reset hook forgets its pipes so). */
static int mga_settle(volatile uint32_t *r, int fam)
{
    const int warp = fam == MGA_FAMILY_G200 || fam == MGA_FAMILY_G400;
    const int dma = warp ? MGA_DMA_RING : MGA_DMA_NONE, idle = mga_idle(r, dma);
    if (idle || wait_idle(r, dma, mga_idle, DRAIN_US)) {
        if (warp)
            mga_warps_off(r, fam);
        return idle ? RG_SETTLE_IDLE : RG_SETTLE_DRAINED;
    }
    if (warp)
        mga_warps_off(r, fam);
    engine_reset();
    if (warp)
        R(MGAREG_WMISC) = 0;
    return wait_idle(r, warp ? MGA_DMA_ENDED : MGA_DMA_NONE, mga_idle, DRAIN_US) ? RG_SETTLE_RESET : RG_SETTLE_DEAD;
}

/* ---- NV (the TNT2 layer's chips, NV4 to NV4x) ------------------------------------------------------------------- */

/* (W3) Everything given done: the ring fetched to its PUT with no group open (the pusher's METHOD_COUNT 0: a PUT
   inside a group, the layer's wrap corner, docs/glwin-w3.md "The ring", is not idle), the cache empty (every method
   fetched handed to PGRAPH) and PGRAPH idle, by PFIFO's own registers (tnt2.h's TNT2_PFIFO_CACHE1_*: the layer's one
   channel is always the cache's), not the user area at 8 MB: reads in BAR0's first 4 MB + 4 KB alone. A channel never
   set up (the BIOS's PFIFO, no DMA mode) reads equal pairs and no group too. */
static int nv_graph_idle(const volatile uint32_t *r, int arch)
{
    return TNT2_PGRAPH_BUSY(R(TNT2_PGRAPH_STATUS), arch) == 0;
}

static int nv_idle(const volatile uint32_t *r, int arch)
{
    return R(TNT2_PFIFO_CACHE1_DMA_GET) == R(TNT2_PFIFO_CACHE1_DMA_PUT) &&
           !(R(TNT2_PFIFO_CACHE1_DMA_STATE) & TNT2_DMA_STATE_MCOUNT) &&
           R(TNT2_PFIFO_CACHE1_GET) == R(TNT2_PFIFO_CACHE1_PUT) && nv_graph_idle(r, arch);
}

/* Reads first: idle, or idle within the bounded wait (a program's ring holds whole method groups up to its PUT: the
   layer gives PUT only at a group's end, docs/glwin-w3.md). Not drained: the channel stopped (PFIFO's caches, the
   channel's push and pull off: nothing more read from the ring or handed to PGRAPH), then PFIFO and PGRAPH reset as
   tnt2_accel_init starts (PMC_ENABLE's bits 8-15 off and on; the display's units untouched), then PGRAPH idle within
   the wait; the next program's open sets them up again. These writes are to PFIFO's and PMC's own registers, never
   behind the command FIFO (the user area's PUT is never written here): an NV card's MMIO reaches its units directly,
   as nouveau's PFIFO pause and engine reset write them under a stuck PGRAPH. */
static int nv_settle(volatile uint32_t *r, int arch)
{
    if (nv_idle(r, arch))
        return RG_SETTLE_IDLE;
    if (wait_idle(r, arch, nv_idle, DRAIN_US))
        return RG_SETTLE_DRAINED;
    R(TNT2_PFIFO_CACHES) = 0;
    R(TNT2_PFIFO_CACHE1_PUSH0) = 0;
    R(TNT2_PFIFO_CACHE1_PULL0) = 0;
    R(TNT2_PMC_ENABLE) = TNT2_PMC_ENABLE_RESET;
    (void)R(TNT2_PMC_ENABLE);
    sys_delay_us(20);
    R(TNT2_PMC_ENABLE) = TNT2_PMC_ENABLE_ALL;
    (void)R(TNT2_PMC_ENABLE);
    sys_delay_us(20);
    return wait_idle(r, arch, nv_graph_idle, DRAIN_US) ? RG_SETTLE_RESET : RG_SETTLE_DEAD;
}

/* ---- The Radeons (R100 to R500) --------------------------------------------------------------------------------- */

static int radeon_room(uint32_t st) { return (st & RADEON_RBBM_FIFOCNT_MASK) >= 64; }
/* radeon_idle's test, and with the command processor on its ring fetched to the write index (cp.c's idle wait's: the
   engine reads idle between packets while dwords already given wait in the ring, and a ring stopped then is a live
   one stopped: athlon64's X1650 Pro, whose GA a take stuck past any reset twice, 2026-12-19). The ring's size from
   CP_RB_CNTL's RB_BUFSZ (2 << n dwords), the indices compared within it. */
static int radeon_idle_regs(const volatile uint32_t *r, int arg)
{
    const uint32_t st = R(RADEON_RBBM_STATUS);
    (void)arg;
    if (!radeon_room(st) || (st & RADEON_RBBM_ACTIVE))
        return 0;
    if (R(RADEON_CP_CSQ_CNTL) & RADEON_CSQ_MODE_MASK)
        return ((R(RADEON_CP_RB_RPTR) ^ R(RADEON_CP_RB_WPTR)) & ((2u << (R(RADEON_CP_RB_CNTL) & 0x3Fu)) - 1u)) == 0;
    return 1;
}

/* The command processor off and nothing written back to the host's memory (GLOS's radeon_quiet_regs; cp.c sets the
   same at its start): registers below 1000h, which no full FIFO holds. */
static void radeon_quiet(volatile uint32_t *r)
{
    R(RADEON_CP_CSQ_CNTL) = RADEON_CSQ_PRIDIS_INDDIS;
    R(RADEON_SCRATCH_UMSK) = 0;
    R(RADEON_CP_RB_CNTL) = R(RADEON_CP_RB_CNTL) | RADEON_RB_NO_UPDATE;
}

/* radeon_engine_reset's sequence (engine2d.c, after X.org's RADEONEngineReset), its R300 branch too; the caches'
   flush only with the FIFO's room back (their registers are behind it). The R100 and R200 families' first reset; the
   R300 to R500 families' only once radeon_settle_ga has the engine idle. */
static void radeon_reset(volatile uint32_t *r, unsigned flags)
{
    const uint32_t eng = RADEON_SOFT_RESET_CP | RADEON_SOFT_RESET_SE | RADEON_SOFT_RESET_RE | RADEON_SOFT_RESET_PP |
                         RADEON_SOFT_RESET_E2 | RADEON_SOFT_RESET_RB;
    uint32_t rbbm, host, k;
    rbbm = R(RADEON_RBBM_SOFT_RESET);
    R(RADEON_RBBM_SOFT_RESET) = rbbm | eng | RADEON_SOFT_RESET_HI;
    (void)R(RADEON_RBBM_SOFT_RESET);
    R(RADEON_RBBM_SOFT_RESET) = rbbm & ~(eng | RADEON_SOFT_RESET_HI);
    (void)R(RADEON_RBBM_SOFT_RESET);
    R(RADEON_RBBM_SOFT_RESET) = rbbm;
    (void)R(RADEON_RBBM_SOFT_RESET);
    if (radeon_room(R(RADEON_RBBM_STATUS))) {
        if (flags & RADEON_R300) {
            R(RADEON_DSTCACHE_CTLSTAT) = R(RADEON_DSTCACHE_CTLSTAT) | R300_DC_FLUSH_ALL_2D;
            for (k = 0; (R(RADEON_DSTCACHE_CTLSTAT) & R300_DC_BUSY) && k < 100000u; k++)
                ;
        } else {
            R(RADEON_RB2D_DSTCACHE_CTLSTAT) = R(RADEON_RB2D_DSTCACHE_CTLSTAT) | RADEON_RB2D_DC_FLUSH_ALL;
            for (k = 0; (R(RADEON_RB2D_DSTCACHE_CTLSTAT) & RADEON_RB2D_DC_BUSY) && k < 100000u; k++)
                ;
            R(RADEON_RB3D_DSTCACHE_CTLSTAT) = R(RADEON_RB3D_DSTCACHE_CTLSTAT) | RADEON_RB3D_DC_FLUSH_ALL;
            for (k = 0; (R(RADEON_RB3D_DSTCACHE_CTLSTAT) & RADEON_RB3D_DC_BUSY) && k < 100000u; k++)
                ;
        }
    }
    if (flags & RADEON_R300) {
        rbbm = R(RADEON_RBBM_SOFT_RESET);
        R(RADEON_RBBM_SOFT_RESET) = rbbm | RADEON_SOFT_RESET_CP | RADEON_SOFT_RESET_HI | RADEON_SOFT_RESET_E2;
        (void)R(RADEON_RBBM_SOFT_RESET);
        R(RADEON_RBBM_SOFT_RESET) = 0;
        if (radeon_room(R(RADEON_RBBM_STATUS)))
            R(RADEON_RB3D_DSTCACHE_MODE) = R(RADEON_RB3D_DSTCACHE_MODE) | (1u << 17);
        return;
    }
    host = R(RADEON_HOST_PATH_CNTL);
    rbbm = R(RADEON_RBBM_SOFT_RESET);
    R(RADEON_RBBM_SOFT_RESET) = rbbm | eng;
    (void)R(RADEON_RBBM_SOFT_RESET);
    R(RADEON_RBBM_SOFT_RESET) = rbbm & ~eng;
    (void)R(RADEON_RBBM_SOFT_RESET);
    R(RADEON_HOST_PATH_CNTL) = host | RADEON_HDP_SOFT_RESET;
    (void)R(RADEON_HOST_PATH_CNTL);
    R(RADEON_HOST_PATH_CNTL) = host;
    R(RADEON_RBBM_SOFT_RESET) = rbbm;
}

/* radeon_engine_recover's (after Linux's r100_asic_reset): bus mastering off (BUS_CNTL on the R100 and R200, never
   PCI Express parts; the PCI command register by bus_master on any), the engines' soft reset held half a second, then
   the command processor's; then, with the FIFO's room back, bus mastering on and the brief reset. (The R100 and R200
   families' alone since branch r300reset: the R300 to R500 take radeon_settle_ga.) */
static void radeon_recover(volatile uint32_t *r, unsigned flags, void (*bus_master)(int on))
{
    const uint32_t eng = RADEON_SOFT_RESET_HI | RADEON_SOFT_RESET_SE | RADEON_SOFT_RESET_RE | RADEON_SOFT_RESET_PP |
                         RADEON_SOFT_RESET_E2 | RADEON_SOFT_RESET_RB;
    const int bus_cntl = !(flags & RADEON_R300);
    uint32_t bus = 0, rbbm;
    if (bus_cntl) {
        bus = R(RADEON_BUS_CNTL);
        R(RADEON_BUS_CNTL) = bus | RADEON_BUS_MASTER_DIS;
    }
    if (bus_master)
        bus_master(0);
    sys_delay_us(1000u);
    rbbm = R(RADEON_RBBM_SOFT_RESET);
    R(RADEON_RBBM_SOFT_RESET) = rbbm | eng;
    (void)R(RADEON_RBBM_SOFT_RESET);
    sys_delay_us(500000u);
    R(RADEON_RBBM_SOFT_RESET) = rbbm & ~eng;
    sys_delay_us(1000u);
    R(RADEON_RBBM_SOFT_RESET) = rbbm | RADEON_SOFT_RESET_CP;
    (void)R(RADEON_RBBM_SOFT_RESET);
    sys_delay_us(500000u);
    R(RADEON_RBBM_SOFT_RESET) = rbbm & ~RADEON_SOFT_RESET_CP;
    if (!radeon_room(R(RADEON_RBBM_STATUS)))
        return;                             /* (stuck: bus mastering left off, as the layer leaves it) */
    if (bus_cntl)
        R(RADEON_BUS_CNTL) = bus & ~RADEON_BUS_MASTER_DIS;
    if (bus_master)
        bus_master(1);
    radeon_reset(r, flags);
}

/* The R300, R400 and R500 families' (radeon/r500reset.h: the units' reset with the GA's and the VAP's bits, which the
   sequences above never set, the CP's after it, their clocks forced on meanwhile; t42pro's RV350 stayed at RBBM_STATUS
   8400413f, its GA busy, through them after GLOS's kill of a windowed GLQuake, 2026-12-20): first its brief form with
   100 ms for the engine to be idle; then, bus mastering off, held half a second each with 200 ms. Bus mastering off:
   the PCI command register by bus_master, and on the AGP RV350s BUS_CNTL's MASTER_DIS too (Linux's r100_bm_disable
   for these families sets both; on the PCI Express parts BUS_CNTL's address is PCIE_INDEX: never there). Idle after
   either: the brief reset above (the 2D cache's flush and RB3D_DSTCACHE_MODE, registers behind the FIFO, written only
   now), BUS_CNTL as found and bus mastering on. Else DEAD, bus mastering left off (the next program's ring start turns
   it on again: cp.c). What RBBM_STATUS read at each step of the last reset is kept for the caller's log (rg/settle.h). */
uint32_t rg_settle_r500_status[4];

static int radeon_settle_ga(volatile uint32_t *r, unsigned flags, void (*bus_master)(int on))
{
    const int bus_cntl = (flags & RADEON_RV350) != 0;
    radeon_r500_reset_log log;
    uint32_t bus = 0;
    unsigned i;
    int idle = radeon_ga_reset(r, flags, 0, DRAIN_US / 1000u, &log);
    for (i = 0; i < 4u; i++)
        rg_settle_r500_status[i] = log.status[i];
    if (idle) {
        radeon_reset(r, flags);
        if (wait_idle(r, 0, radeon_idle_regs, DRAIN_US))
            return RG_SETTLE_RESET;
    }
    if (bus_cntl) {
        bus = R(RADEON_BUS_CNTL);
        R(RADEON_BUS_CNTL) = bus | RADEON_BUS_MASTER_DIS;
    }
    if (bus_master)
        bus_master(0);
    sys_delay_us(1000u);
    idle = radeon_ga_reset(r, flags, 500000u, 2u * DRAIN_US / 1000u, &log);
    for (i = 0; i < 4u; i++)
        rg_settle_r500_status[i] = log.status[i];
    if (!idle)
        return RG_SETTLE_DEAD;
    if (bus_cntl)
        R(RADEON_BUS_CNTL) = bus;
    if (bus_master)
        bus_master(1);
    radeon_reset(r, flags);
    return wait_idle(r, 0, radeon_idle_regs, DRAIN_US) ? RG_SETTLE_RESET : RG_SETTLE_DEAD;
}

static int radeon_settle_engine(volatile uint32_t *r, unsigned flags, void (*bus_master)(int on))
{
    if (radeon_idle_regs(r, 0)) {
        radeon_quiet(r);
        return RG_SETTLE_IDLE;
    }
    if (wait_idle(r, 0, radeon_idle_regs, DRAIN_US)) {
        radeon_quiet(r);
        return RG_SETTLE_DRAINED;
    }
    radeon_quiet(r);
    if (flags & RADEON_R300)
        return radeon_settle_ga(r, flags, bus_master);
    radeon_reset(r, flags);
    if (wait_idle(r, 0, radeon_idle_regs, DRAIN_US))
        return RG_SETTLE_RESET;
    radeon_recover(r, flags, bus_master);
    return wait_idle(r, 0, radeon_idle_regs, 2u * DRAIN_US) ? RG_SETTLE_RESET : RG_SETTLE_DEAD;
}

/* The engine at rest (above), then the AIC's GART translation off on the chips that use it - the R100 and R200
   families and the AGP R300s (the RV350s; cp.c's ring over PCI, a GLOS window's always) - as cp.c's own stop leaves
   it: its page table lies in the program's DOS memory, which DOS frees after the settle (GLOS's gpu_app_ending) and
   later programs overwrite (t42pro, 2026-12-20: AIC_CNTL 1, AIC_PT_BASE 5000 left by a killed windowed GLQuake, its
   entries x86 code by then), so any later fetch through it - the next attach's, the next program's before it sets up
   its own, a later settle's - would read garbage for addresses. Its CP is stopped in every outcome (quieted, or reset
   with the ring's indices 0), and a DEAD from the GA reset leaves bus mastering off: nothing is fetching through the
   table. AIC_CNTL is below 1000h (answered whatever the engine does); its other
   bits, AIC_PT_BASE and the range stay as they are. The PCI Express parts' GART (its table in VRAM, PCIE_TX_GART_CNTL
   by PCIE_INDEX) is left alone. */
static int radeon_settle(volatile uint32_t *r, unsigned flags, void (*bus_master)(int on))
{
    const int s = radeon_settle_engine(r, flags, bus_master);
    if (!(flags & RADEON_R300) || (flags & RADEON_RV350)) {
        const uint32_t aic = R(RADEON_AIC_CNTL);
        if (aic & RADEON_PCIGART_TRANSLATE_EN)
            R(RADEON_AIC_CNTL) = aic & ~RADEON_PCIGART_TRANSLATE_EN;
    }
    return s;
}

/* ---- The Rage 128 ------------------------------------------------------------------------------------------------ */

static int r128_idle_regs(const volatile uint32_t *r, int arg)
{
    const uint32_t st = R(R128_GUI_STAT);
    (void)arg;
    return (st & R128_GUI_FIFOCNT_MASK) >= 64 && !(st & R128_GUI_ACTIVE);  /* (r128_idle's without the CCE) */
}

static uint32_t pll_rd(volatile uint32_t *r, int index)
{
    ((volatile uint8_t *)r)[R128_CLOCK_CNTL_INDEX] = (uint8_t)(index & 0x3F);
    return R(R128_CLOCK_CNTL_DATA);
}

static void pll_wr(volatile uint32_t *r, int index, uint32_t v)
{
    ((volatile uint8_t *)r)[R128_CLOCK_CNTL_INDEX] = (uint8_t)((index & 0x3F) | R128_PLL_WR_EN);
    R(R128_CLOCK_CNTL_DATA) = v;
}

/* The CCE stopped as r128_cce_stop stops it (its microcode engine off, the buffer not PM4, no read pointer written
   back), then, if still busy, r128_engine_reset's sequence (X.org's R128EngineReset): the pixel cache flushed, the
   engine's clocks forced on, GEN_RESET_CNTL's GUI reset pulsed, the clocks and the index as they were; bus mastering
   off around it (the CCE fetched through the chip's PCI GART from the program's DOS memory). */
static int r128_settle(volatile uint32_t *r, void (*bus_master)(int on))
{
    uint32_t index, mclk, gen, k;
    int drained = 0;
    if (r128_idle_regs(r, 0) || (drained = wait_idle(r, 0, r128_idle_regs, DRAIN_US)) != 0) {
        R(R128_PM4_MICRO_CNTL) = 0;
        R(R128_PM4_BUFFER_CNTL) = R128_PM4_NONPM4 | R128_PM4_BUFFER_CNTL_NOUPDATE;
        return drained ? RG_SETTLE_DRAINED : RG_SETTLE_IDLE;
    }
    R(R128_PM4_MICRO_CNTL) = 0;
    R(R128_PM4_BUFFER_CNTL) = R128_PM4_NONPM4 | R128_PM4_BUFFER_CNTL_NOUPDATE;
    if (bus_master)
        bus_master(0);
    R(R128_PC_NGUI_CTLSTAT) = R(R128_PC_NGUI_CTLSTAT) | R128_PC_FLUSH_ALL;
    for (k = 0; (R(R128_PC_NGUI_CTLSTAT) & R128_PC_BUSY) && k < 100000u; k++)
        ;
    index = R(R128_CLOCK_CNTL_INDEX);
    mclk = pll_rd(r, R128_MCLK_CNTL);
    pll_wr(r, R128_MCLK_CNTL, mclk | R128_FORCE_GCP | R128_FORCE_PIPE3D_CP);
    gen = R(R128_GEN_RESET_CNTL);
    R(R128_GEN_RESET_CNTL) = gen | R128_SOFT_RESET_GUI;
    (void)R(R128_GEN_RESET_CNTL);
    R(R128_GEN_RESET_CNTL) = gen & ~R128_SOFT_RESET_GUI;
    (void)R(R128_GEN_RESET_CNTL);
    pll_wr(r, R128_MCLK_CNTL, mclk);
    R(R128_CLOCK_CNTL_INDEX) = index;
    R(R128_GEN_RESET_CNTL) = gen;
    if (bus_master)
        bus_master(1);
    return wait_idle(r, 0, r128_idle_regs, DRAIN_US) ? RG_SETTLE_RESET : RG_SETTLE_DEAD;
}

/* ---- The Savage4 ----------------------------------------------------------------------------------------------- */

static void savage_cr(uint8_t i, uint8_t v) { sys_outb(0x3D4, i); sys_outb(0x3D5, v); }
static uint8_t savage_cr_get(uint8_t i) { sys_outb(0x3D4, i); return sys_inb(0x3D5); }

/* Never drained: the status register isn't read in a loop (X's man page: under load that read can hold the bus; the
   layer waits on the shadow status in video memory, which this has no mapping of). The BCI, its COB and the shadow
   status off, then savage_engine_reset's sequence (X's SavageGEReset): CR66 bit 1 pulsed (10 ms each way), the
   registers it clears put back, the queue and the engine checked by one read each time, up to nine times; bus
   mastering off around it, then as found (left off, the next program's shadow status never came: GLOS on bench E,
   2026-12-06). As GLOS's savage_settle (display.c), the S3 keys opened (the card is the VGA). */
static int savage_settle(volatile uint32_t *r, void (*bus_master)(int on))
{
    uint32_t fifo, miu, st, misc;
    uint8_t cr66;
    int k, ok = 0;
    savage_cr(SAVAGE_CR_LOCK1, SAVAGE_KEY_CR38);
    savage_cr(SAVAGE_CR_LOCK2, SAVAGE_KEY_CR39);
    sys_outb(0x3C4, SAVAGE_SR_LOCK), sys_outb(0x3C5, SAVAGE_KEY_SR08);
    R(SAVAGE_BCI_CNTL) = R(SAVAGE_BCI_CNTL) & 0x3FF0u;     /* (savage_bci_stop's) */
    R(SAVAGE_SHADOW_ADDR) = 0;
    if (bus_master)
        bus_master(0);
    cr66 = savage_cr_get(SAVAGE_CR_RESET);
    fifo = R(SAVAGE_FIFO_CONTROL), miu = R(SAVAGE_MIU_CONTROL);
    st = R(SAVAGE_STREAMS_TIMEOUT), misc = R(SAVAGE_MISC_TIMEOUT);
    sys_delay_us(10000u);
    for (k = 1; k < 10 && !ok; k++) {
        savage_cr(SAVAGE_CR_RESET, (uint8_t)(cr66 | 0x02));
        sys_delay_us(10000u);
        savage_cr(SAVAGE_CR_RESET, (uint8_t)(cr66 & ~0x02));
        sys_delay_us(20000u);
        ok = (R(SAVAGE_ALT_STATUS_WORD0) & 0x0081FFFFu) == 0x00800000u;
    }
    R(SAVAGE_FIFO_CONTROL) = fifo, R(SAVAGE_MIU_CONTROL) = miu;
    R(SAVAGE_STREAMS_TIMEOUT) = st, R(SAVAGE_MISC_TIMEOUT) = misc;
    R(SAVAGE_SRC_BASE) = 0, R(SAVAGE_DEST_BASE) = 0;
    R(SAVAGE_MONO_PAT_0) = ~0u, R(SAVAGE_MONO_PAT_1) = ~0u;
    if (bus_master)
        bus_master(1);
    return ok ? RG_SETTLE_RESET : RG_SETTLE_DEAD;
}

/* ---- The Permedia 2 (TI TVP4020 104C:3D07, 3Dlabs' 3D3D:0007; the Permedia 2v 3D3D:0009) -------------------------
   Region 0 (3dlabs/regs_pm2.h; TI TVP4020 HRM 3.2): ResetStatus (written: the graphics processor's soft reset, "the same
   as a hardware reset" but for the PCI interface; bit 31 while it runs), InFIFOSpace (the input FIFO's free words: 258
   idle on the CT6610), DMACount (bits 0-15: the input DMA's words left; "undefined action if written when not zero":
   never written here), FIFODiscon (bit 31: the graphics processor active).

   A program killed with DOS-GL's input DMA on (pm2's dma.c, DGL_PM2_DMA=1) may leave a transfer reading its DOS memory.
   Idle: no words left to fetch, the FIFO empty, the processor not active. Drained: so within the wait (the transfer
   finishes into the FIFO, the processor works through it). Else stuck (the processor stopped: at a raised clock, heat):
   the soft reset with bus mastering left on, so a transfer held by the full FIFO finishes into the processor afresh
   (its words run once more: what they draw, GLOS draws over); idle after it: RESET. Still not: bus mastering off (no
   more reads of the PC's memory), the soft reset again; idle: bus mastering back as found, RESET; else DEAD, bus
   mastering left off - a transfer still counted, fetched from nowhere - and the next program mustn't turn bus
   mastering on while DMACount isn't 0 (pm2's dma.c refuses then).

   The soft reset puts the display's registers to the chip's own values too (bench E, 2026-12-14, the layer's reset in
   Glide's live Screamer Rally: VClkCtl 0, the pixel clock off; ChipConfig 26h, the SVGA on): kept here as the layer's
   pm2_soft_reset keeps them (fifo.c, c09f697) - VClkCtl, ChipConfig, FIFODiscon (its control bits: bit 31 is the
   processor's state), the apertures and the timing generator, VideoControl last; BypassWriteMask all ones, as the mode
   set and GLOS's guard write it (undefined after a reset). So after a RESET the display is what the program left, as
   after a kill without one, and GLOS's guard puts back its snapshot as it always has.
   MemConfig and BootAddress are not kept: the reset leaves the chip's own values (259fffff on the CT6610: its slowest
   timings, CAS 3, refresh every ~700 clocks - safe at any clock up to the chip's 83 MHz; BootAddress 31h), and the
   settle can't know the BIOS's or the memory clock they go with, so the caller writes them back right after (GLOS's
   pm2_settle: its guard's snapshot from the session's start, the PLL first). Nothing here touches the clock or the
   RAMDAC. Only the mapping passed in is used (region 0's first 0x4000 bytes), no DOS-GL state. */
#define PM2_DISCON_GP_ACTIVE 0x80000000u
#define PM2_VTG_REGS         12u            /* the timing generator: ScreenBase (0x3000) to VideoControl (0x3058) */
#define PM2_PCI_PERMEDIA2V   0x0009u        /* (3Dlabs' Permedia 2v: region 0's control registers as the Permedia 2's;
                                               the layer doesn't drive it) */
_Static_assert(PM2_R0_SCREEN_BASE + 8u * (PM2_VTG_REGS - 1u) == PM2_R0_VIDEO_CONTROL, "the timing generator's last");

static int pm2_idle_regs(const volatile uint32_t *r, int arg)
{
    (void)arg;
    return !(R(PM2_R0_DMA_COUNT) & 0xFFFFu) && R(PM2_R0_IN_FIFO_SPACE) >= 256u
           && !(R(PM2_R0_FIFO_DISCON) & PM2_DISCON_GP_ACTIVE);
}

static int pm2_reset_done(const volatile uint32_t *r, int arg)
{
    (void)arg;
    return !(R(PM2_R0_RESET_STATUS) & 0x80000000u);
}

/* The display's registers the soft reset puts to the chip's own values (above), read once before the first reset. */
typedef struct {
    uint32_t vclk, cc, discon, ap1, ap2, vtg[PM2_VTG_REGS];
} pm2_display;

static void pm2_display_read(const volatile uint32_t *r, pm2_display *d)
{
    unsigned i;
    d->vclk = R(PM2_R0_VCLK_CTL), d->cc = R(PM2_R0_CHIP_CONFIG), d->discon = R(PM2_R0_FIFO_DISCON);
    d->ap1 = R(PM2_R0_APERTURE_ONE), d->ap2 = R(PM2_R0_APERTURE_TWO);
    for (i = 0; i < PM2_VTG_REGS; i++)
        d->vtg[i] = R(PM2_R0_SCREEN_BASE + 8u * i);
}

/* The soft reset, then the display's registers as read (the layer's order); a reset that never ends writes nothing
   back. */
static void pm2_settle_reset(volatile uint32_t *r, const pm2_display *d)
{
    unsigned i;
    R(PM2_R0_RESET_STATUS) = 0;
    sys_delay_us(100u);
    if (!wait_idle(r, 0, pm2_reset_done, DRAIN_US))
        return;
    R(PM2_R0_CHIP_CONFIG) = d->cc;
    R(PM2_R0_FIFO_DISCON) = d->discon & ~PM2_DISCON_GP_ACTIVE;
    R(PM2_R0_APERTURE_ONE) = d->ap1;
    R(PM2_R0_APERTURE_TWO) = d->ap2;
    R(PM2_R0_BYPASS_MASK) = 0xFFFFFFFFu;
    R(PM2_R0_VCLK_CTL) = d->vclk;
    for (i = 0; i < PM2_VTG_REGS; i++)      /* (VideoControl last) */
        R(PM2_R0_SCREEN_BASE + 8u * i) = d->vtg[i];
}

/* (bench E, 2026-12-24/29) The output FIFO read out, the engine idle: every Sync - DOS-GL's pm2_sync, GLOS's 3dlabs
   module's - takes its own tag back out, so a word still there is a program's that was killed between its Sync and
   the tag's read, and every later Sync would take that word and come back one early (the next window's drain waiting
   out its frame inside the present, its fence back before the copies are drawn, quiet said too early). Each word read
   only while OutFIFOWords (0x0020) says one is there (a read of the empty FIFO sets ErrorFlags bit 1), at most 4096;
   the count in rg_settle_pm2_out. A live claimant has no Sync waiting at a take here: GLOS ends its turn at its
   PRESENT_BEGIN or END (its drain's or fence's Sync done) or at a GLOS or DOS call; the second's fallback (TOOK_LATE)
   could find it inside one, whose tag this would take (its pm2_sync then waits out its bound, and its device stops). */
uint32_t rg_settle_pm2_out;

static int pm2_out_drop(volatile uint32_t *r, int how)
{
    uint32_t n;
    for (n = 0; n < 4096u && R(PM2_R0_OUT_FIFO_WORDS); n++)
        (void)R(PM2_R0_OUT_FIFO);
    rg_settle_pm2_out = n;
    return how;
}

static int pm2_settle(volatile uint32_t *r, void (*bus_master)(int on))
{
    pm2_display d;
    rg_settle_pm2_out = 0;
    if (pm2_idle_regs(r, 0))
        return pm2_out_drop(r, RG_SETTLE_IDLE);
    if (wait_idle(r, 0, pm2_idle_regs, DRAIN_US))
        return pm2_out_drop(r, RG_SETTLE_DRAINED);
    pm2_display_read(r, &d);
    pm2_settle_reset(r, &d);
    if (wait_idle(r, 0, pm2_idle_regs, DRAIN_US))
        return pm2_out_drop(r, RG_SETTLE_RESET);
    if (bus_master)
        bus_master(0);
    pm2_settle_reset(r, &d);
    if (wait_idle(r, 0, pm2_idle_regs, DRAIN_US)) {
        if (bus_master)
            bus_master(1);
        return pm2_out_drop(r, RG_SETTLE_RESET);
    }
    return RG_SETTLE_DEAD;                  /* (bus mastering left off; the output FIFO not read: a dead engine) */
}

/* ---- The ViRGE/DX and /GX, the Trio3D (5333:8A01, 8904): the S3d engine ------------------------------------------- */

/* virge_sync's test: the S3d engine idle and its FIFO empty (SUBSYS_STAT bit 13, bits 12-8 all 16 slots free) */
static int virge_idle_regs(const volatile uint32_t *r, int arg)
{
    uint32_t st = R(VIRGE_SUBSYS_STAT);
    (void)arg;
    return (st & VIRGE_STAT_IDLE) && ((st >> VIRGE_STAT_FIFO_SHIFT) & VIRGE_STAT_FIFO_MASK) >= VIRGE_FIFO_SLOTS;
}

/* s3/mode.c's engine_reset (X.Org's S3VGEReset): CR66 bit 1 pulsed, 10 ms each side, up to three times until idle
   and empty; then the bases 0 and the mono pattern solid, as the layer's 2D expects them (engine2d.c's fills draw
   through it). The S3 keys opened first (CR38 48h, CR39 A5h; the card is the VGA, as savage_settle's). The ViRGE has
   no command processor or DMA of its own here: nothing queued outlives its FIFO. */
static int virge_settle(volatile uint32_t *r)
{
    uint8_t cr66;
    int k, ok = 0;
    if (virge_idle_regs(r, 0))
        return RG_SETTLE_IDLE;
    if (wait_idle(r, 0, virge_idle_regs, DRAIN_US))
        return RG_SETTLE_DRAINED;
    savage_cr(0x38, 0x48);
    savage_cr(0x39, 0xA5);
    cr66 = savage_cr_get(0x66);
    for (k = 0; k < 3 && !ok; k++) {
        sys_delay_us(10000u);
        savage_cr(0x66, (uint8_t)(cr66 | 0x02));
        sys_delay_us(10000u);
        savage_cr(0x66, (uint8_t)(cr66 & ~0x02));
        sys_delay_us(10000u);
        ok = wait_idle(r, 0, virge_idle_regs, 10000u);
    }
    if (!ok)
        return RG_SETTLE_DEAD;
    R(VIRGE_BLT_SRC_BASE) = 0, R(VIRGE_BLT_DEST_BASE) = 0;
    R(VIRGE_BLT_MONO_PAT0) = ~0u, R(VIRGE_BLT_MONO_PAT1) = ~0u;
    return RG_SETTLE_RESET;
}

/* ---- The SiS 6326 (1039:6326) ------------------------------------------------------------------------------------
   mmio: BAR 1 (64 KB) as GLOS mapped it; the register window decodes only in a graphics mode with SR0B D[6:5] = 11
   and SR27 D6, as a killed program leaves them (the layer's sis_map; one that ended put its engine to rest and the
   bits back itself): a window reading ffff has nothing to read, and the answer is UNKNOWN (GLOS's guard's registers).
   The engine has no reset in its data sheet or in X.Org's driver: recover.c's steps (the layer's, sis_recover, which
   SISRESET proved on the P3) are tried in its order, safest first, each until the engine reads idle:
     2 8284 written back with its own address (a register write, no command);
     3 a one-row fill of 8 bytes in the layer's staging area (3EFF00h, off any screen the 4 MB holds below it);
     4 an enhanced colour expansion there (its bits from 3EFE00h, whatever they are: the one thing seen to clear 8284
       D31, which 3D drawing leaves set);
     5 the 3D engine on and off (SR39 D2), as found after;
     6 the engine's registers off and on (SR27 D6);
     7 the Turbo Queue on and off (SR2C, SR27 D7), as found after;
     8 the sequencer's synchronous reset (SR00 D1 low a moment).
   Steps 3 and 4 are commands: sent only while the hardware queue reads empty (82AB D7), never into a full queue (it
   holds the PCI bus). Idle: 82AB D6 clear (the engine and its queue), 8284 D31 clear (an enhanced colour expansion
   done: X.Org waits on it after one; set alone it is 3D drawing's leftover, which step 4 clears), and with the 3D engine
   on (SR39 D2) TSTATUS's idle-and-empty bit; twice running. SR05's lock is opened to read SR39 and for the steps'
   sequencer writes, and put back as found. */
#define SIS_SR_RESET 0x00u                  /* (SR00 D1: the sequencer's synchronous reset, low; D0 the asynchronous) */
#define SIS_STEP_US  50000u                 /* each step's wait for idle */

static uint8_t sis_sr_get(uint8_t i) { sys_outb(0x3C4, i); return sys_inb(0x3C5); }
static void sis_sr_set(uint8_t i, uint8_t v) { sys_outb(0x3C4, i); sys_outb(0x3C5, v); }
static uint8_t sis_lock_open(void)
{
    const uint8_t lock = sis_sr_get(SIS_SR_LOCK);
    if (lock != 0xA1)
        sis_sr_set(SIS_SR_LOCK, 0x86);
    return lock;
}
static void sis_lock_back(uint8_t lock)
{
    if (lock != 0xA1)
        sis_sr_set(SIS_SR_LOCK, 0x00);
}

static uint16_t sis_cmd_reg(const volatile uint32_t *r)
{
    return *(const volatile uint16_t *)((const volatile uint8_t *)r + SIS_2D_CMD);
}

/* arg: the 3D engine on (SR39 D2) */
static int sis_idle_once(const volatile uint32_t *r, int d3)
{
    return !(sis_cmd_reg(r) & SIS_CMD_BUSY) && !(R(SIS_2D_DST) & SIS_2D_ECE_BUSY)
           && (!d3 || (R(SIS_3D_STATUS) & SIS_3D_STATUS_IDLEQE));
}
static int sis_idle_regs(const volatile uint32_t *r, int d3) { return sis_idle_once(r, d3) && sis_idle_once(r, d3); }

/* One command's general registers as the layer writes them (queue.c's order, the command word last as 16 bits, then
   the dummy read), widths and heights as counts */
static void sis_command(volatile uint32_t *r, uint32_t src, uint32_t dst, uint16_t spitch, uint16_t dpitch,
                        uint16_t wbytes, uint16_t cmd)
{
    R(SIS_2D_SRC) = src;
    R(SIS_2D_DST) = dst;
    R(SIS_2D_PITCH) = (uint32_t)dpitch << 16 | spitch;
    R(SIS_2D_WH) = (uint32_t)(wbytes - 1u);                 /* (one row) */
    R(SIS_2D_FG) = (uint32_t)SIS_ROP_S << 24;
    R(SIS_2D_BG) = (uint32_t)SIS_ROP_S << 24;
    *(volatile uint16_t *)((volatile uint8_t *)r + SIS_2D_CMD) = cmd;
    (void)R(SIS_2D_QSTATUS);
}

/* recover.c's step n (2-8) on GLOS's mapping */
static void sis_step(volatile uint32_t *r, int n)
{
    const uint32_t scratch = 0x3E0000u + 0xFF00u;   /* (sis/sis6326.h's SIS_STAGING_OFF + FF00h: recover.c's place) */
    uint8_t v, base;
    switch (n) {
    case 2:
        R(SIS_2D_DST) = R(SIS_2D_DST) & 0x003FFFFFu;
        break;
    case 3:
    case 4:
        if (!(sis_cmd_reg(r) & SIS_CMD_QEMPTY))
            break;                          /* (a queue not empty: no command into it) */
        if (n == 3)
            sis_command(r, 0, scratch, 8, 8, 8, SIS_CMD_BLT | SIS_CMD_SRC_BG | SIS_CMD_XINC | SIS_CMD_YINC);
        else                                /* (24 bytes: 8 pixels at 24 bits, more at the other depths) */
            sis_command(r, scratch - 0x100u, scratch, 8, 24, 24, SIS_CMD_COLEXP | SIS_CMD_ECE | SIS_CMD_SRC_FG |
                        SIS_CMD_PAT_BG | SIS_CMD_XINC | SIS_CMD_YINC);
        break;
    case 5:
        v = sis_sr_get(SIS_SR_3D);
        sis_sr_set(SIS_SR_3D, (uint8_t)(v | 0x04));
        sys_delay_us(2000);
        sis_sr_set(SIS_SR_3D, v);
        break;
    case 6:
        v = sis_sr_get(SIS_SR_ENGINE);
        sis_sr_set(SIS_SR_ENGINE, (uint8_t)(v & ~0x40));
        sys_delay_us(2000);
        sis_sr_set(SIS_SR_ENGINE, (uint8_t)(v | 0x40));
        break;
    case 7:
        v = sis_sr_get(SIS_SR_ENGINE), base = sis_sr_get(SIS_SR_TQ_BASE);
        sis_sr_set(SIS_SR_TQ_BASE, (uint8_t)(0x3F0000u >> 15));     /* (SIS_TQ_OFF) */
        sis_sr_set(SIS_SR_ENGINE, (uint8_t)(v | 0x80));
        sys_delay_us(2000);
        sis_sr_set(SIS_SR_ENGINE, v);
        sis_sr_set(SIS_SR_TQ_BASE, base);
        break;
    default:
        v = sis_sr_get(SIS_SR_RESET);
        sis_sr_set(SIS_SR_RESET, (uint8_t)(v & ~0x02));
        sys_delay_us(1000);
        sis_sr_set(SIS_SR_RESET, (uint8_t)(v | 0x03));
        break;
    }
    sys_delay_us(10);                       /* (a moment for the engine before it is read) */
}

/* The 3D engine's state (SR39 D2), SR05's lock opened for the read and left open for the steps: *lock as found */
static int sis_3d_on(uint8_t *lock)
{
    *lock = sis_lock_open();
    return (sis_sr_get(SIS_SR_3D) & 0x04) != 0;
}

static int sis_window_off(const volatile uint32_t *r)
{
    return sis_cmd_reg(r) == 0xFFFF && (R(SIS_2D_QSTATUS) & 0xFFFFu) == 0xFFFFu;
}

static int sis_settle(volatile uint32_t *r)
{
    uint8_t lock;
    int d3, n, how = RG_SETTLE_DEAD;
    if (sis_window_off(r))
        return RG_SETTLE_UNKNOWN;
    d3 = sis_3d_on(&lock);
    if (sis_idle_regs(r, d3))
        how = RG_SETTLE_IDLE;
    else if (wait_idle(r, d3, sis_idle_regs, DRAIN_US))
        how = RG_SETTLE_DRAINED;
    else
        for (n = 2; n <= 8; n++) {
            sis_step(r, n);
            d3 = (sis_sr_get(SIS_SR_3D) & 0x04) != 0;
            if (wait_idle(r, d3, sis_idle_regs, SIS_STEP_US)) {
                how = RG_SETTLE_RESET;
                break;
            }
        }
    sis_lock_back(lock);
    return how;
}

/* Idle but for 8284 D31 (3D drawing's leftover when it stays set with nothing else busy) */
static int sis_idle_but_d31(const volatile uint32_t *r, int d3)
{
    return !(sis_cmd_reg(r) & SIS_CMD_BUSY) && (!d3 || (R(SIS_3D_STATUS) & SIS_3D_STATUS_IDLEQE));
}

/* Left to finish, nothing written to the engine (SR05's lock opened to read SR39 and put back). 8284 D31 still set
   after the wait with everything else idle is 3D drawing's leftover, not work (an expansion is done in far less):
   DRAINED, its clearing left to the settle or the next program (the layer's sis_ece_flush). */
static int sis_drain(volatile uint32_t *r)
{
    uint8_t lock;
    int d3;
    if (sis_window_off(r))
        return RG_SETTLE_UNKNOWN;
    d3 = sis_3d_on(&lock);
    sis_lock_back(lock);
    if (sis_idle_regs(r, d3))
        return RG_SETTLE_IDLE;
    if (wait_idle(r, d3, sis_idle_regs, DRAIN_US))
        return RG_SETTLE_DRAINED;
    return sis_idle_but_d31(r, d3) && sis_idle_but_d31(r, d3) ? RG_SETTLE_DRAINED : RG_SETTLE_DEAD;
}

/* ---- The entry --------------------------------------------------------------------------------------------------- */

/* The Rage 128's queue finished: the engine idle with its FIFO's room back (r128_idle_regs) and the CCE neither
   fetching nor feeding it (PM4_STAT's busy bits; a CCE that's off reads idle there too). */
static int r128_drained_regs(const volatile uint32_t *r, int arg)
{
    return r128_idle_regs(r, arg) && !(R(R128_PM4_STAT) & (R128_PM4_BUSY | R128_PM4_GUI_ACTIVE));
}

/* A Radeon's or a Rage 128's queued work waited for (bounded), nothing written: its command processor kept for a
   machine that comes back (GLOS's switch away); a SiS 6326's engine likewise, and an NV card's ring (W3). Other
   vendors: UNKNOWN. */
int rg_engine_drain(uint16_t vendor, uint16_t device, volatile void *mmio)
{
    volatile uint32_t *r = (volatile uint32_t *)mmio;
    if (r && vendor == SIS6326_PCI_VENDOR)
        return device == SIS6326_PCI_DEVICE ? sis_drain(r) : RG_SETTLE_UNKNOWN;
    if (r && vendor == 0x10DEu) {           /* (W3: the TNT2 layer's chips, the settle's test, nothing written) */
        int arch = 0;
#define CHIP_KNOWN(id, name) if (device == (id)) arch = TNT2_ARCH_OF(device);
        TNT2_CHIP_LIST(CHIP_KNOWN)
#undef CHIP_KNOWN
        if (!arch)
            return RG_SETTLE_UNKNOWN;
        if (nv_idle(r, arch))
            return RG_SETTLE_IDLE;
        return wait_idle(r, arch, nv_idle, DRAIN_US) ? RG_SETTLE_DRAINED : RG_SETTLE_DEAD;
    }
    if (!r || vendor != 0x1002u)
        return RG_SETTLE_UNKNOWN;
    if (R128_IS_CHIP(device)) {
        if (r128_drained_regs(r, 0))
            return RG_SETTLE_IDLE;
        return wait_idle(r, 0, r128_drained_regs, DRAIN_US) ? RG_SETTLE_DRAINED : RG_SETTLE_DEAD;
    }
#define CHIP_KNOWN(id, f, name) if (device == (id)) goto radeon;
    RADEON_CHIP_LIST(CHIP_KNOWN)
#undef CHIP_KNOWN
    return RG_SETTLE_UNKNOWN;
radeon:
    if (radeon_idle_regs(r, 0))
        return RG_SETTLE_IDLE;
    return wait_idle(r, 0, radeon_idle_regs, DRAIN_US) ? RG_SETTLE_DRAINED : RG_SETTLE_DEAD;
}

int rg_engine_settle(uint16_t vendor, uint16_t device, volatile void *mmio, void (*bus_master)(int on))
{
    volatile uint32_t *r = (volatile uint32_t *)mmio;
    if (!r)
        return RG_SETTLE_UNKNOWN;
    switch (vendor) {
    case 0x102Bu: {
        int fam = MGA_FAMILY_NONE;
#define CHIP_FAMILY(id, f, name) if (device == (id)) fam = (f);
        MGA_CHIP_LIST(CHIP_FAMILY)
#undef CHIP_FAMILY
        if (fam == MGA_FAMILY_NONE || fam == MGA_FAMILY_G200E || mmio != (volatile void *)mga_mmio)
            return RG_SETTLE_UNKNOWN;       /* (the HAL's own registers only: engine_reset writes through them) */
        return mga_settle(r, fam);
    }
    case 0x10DEu: {
        int arch = 0;
#define CHIP_KNOWN(id, name) if (device == (id)) arch = TNT2_ARCH_OF(device);
        TNT2_CHIP_LIST(CHIP_KNOWN)
#undef CHIP_KNOWN
        return arch ? nv_settle(r, arch) : RG_SETTLE_UNKNOWN;
    }
    case 0x1002u:
        if (R128_IS_CHIP(device))
            return r128_settle(r, bus_master);
#define CHIP_FLAGS(id, f, name) if (device == (id)) return radeon_settle(r, (f), bus_master);
        RADEON_CHIP_LIST(CHIP_FLAGS)
#undef CHIP_FLAGS
        return RG_SETTLE_UNKNOWN;
    case 0x5333u:
        if (device == VIRGE_PCI_DX || device == VIRGE_PCI_TRIO3D)
            return virge_settle(r);
        return device == SAVAGE_PCI_SAVAGE4 ? savage_settle(r, bus_master) : RG_SETTLE_UNKNOWN;
    case PM2_PCI_VENDOR_TI:
        return device == PM2_PCI_TVP4020 ? pm2_settle(r, bus_master) : RG_SETTLE_UNKNOWN;
    case PM2_PCI_VENDOR_3DLABS:
        return device == PM2_PCI_PERMEDIA2 || device == PM2_PCI_PERMEDIA2V ? pm2_settle(r, bus_master)
                                                                            : RG_SETTLE_UNKNOWN;
    case SIS6326_PCI_VENDOR:
        return device == SIS6326_PCI_DEVICE ? sis_settle(r) : RG_SETTLE_UNKNOWN;
    default:
        return RG_SETTLE_UNKNOWN;
    }
}
