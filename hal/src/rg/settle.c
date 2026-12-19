/* settle.c - a card's engine brought to rest for GLOS's kernel (rg/settle.h; the windowed DOS-GL plan, W0): drained
 * within a bounded wait, else reset as the family's layer resets it, its command processor or queue stopped. Each
 * family's sequence is its layer's own (named below), on the registers GLOS mapped instead of the layer's mapping;
 * register names from the layers' headers. No C library: GLOS's kernel builds this file.
 *
 * Not here yet: the SiS 6326 (its recovery code, sis/recover.c, the reference: no engine reset exists in its data
 * sheet or in X.Org's driver; its steps, safest first: a longer wait, 8284 written back, a staging-area fill, an
 * enhanced colour expansion, the 3D engine off and on (SR39 D2), the engine's registers off and on (SR27 D6), the
 * Turbo Queue off and on (SR27 D7), the sequencer's synchronous reset (SR00 D1)). */
#include "rg/settle.h"
#include "mga/hal.h"
#include "mga/mmio.h"
#include "mga/regs_mga.h"
#include "mga/sys.h"
#include "nvidia/tnt2.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#define RADEON_R500_RESET_BODY              /* (the R500's reset, shared with radeon/engine2d.c) */
#include "radeon/r500reset.h"
#include "rage/r128.h"
#include "rage/regs_r128.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "3dlabs/regs_pm2.h"
#include "s3/virge.h"
#include "s3/regs_virge.h"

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

static int nv_idle(const volatile uint32_t *r, int arch)
{
    return R(TNT2_FIFO_GET) == R(TNT2_FIFO_PUT) && TNT2_PGRAPH_BUSY(R(TNT2_PGRAPH_STATUS), arch) == 0;
}

/* tnt2_sync's test (the ring read to its end, PGRAPH idle). Not drained: the channel stopped (PFIFO's caches, the
   channel's push and pull off: nothing more read from the ring or handed to PGRAPH), then PFIFO and PGRAPH reset as
   tnt2_accel_init starts (PMC_ENABLE's bits 8-15 off and on; the display's units untouched); the next program's open
   sets them up again. */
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
    return TNT2_PGRAPH_BUSY(R(TNT2_PGRAPH_STATUS), arch) == 0 ? RG_SETTLE_RESET : RG_SETTLE_DEAD;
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
   flush only with the FIFO's room back (their registers are behind it). */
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
   the command processor's; then, with the FIFO's room back, bus mastering on and the brief reset. */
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

/* The R500 family's (radeon/r500reset.h: the units' reset with the GA's and the VAP's bits, which the sequence above
   never sets, the CP's after it, their clocks forced on meanwhile): first its brief form with 100 ms for the engine to
   be idle; then, bus mastering off, held half a second each with 200 ms. Idle after either: the brief reset above (the
   2D cache's flush and RB3D_DSTCACHE_MODE, registers behind the FIFO, written only now) and bus mastering as found.
   Else DEAD, bus mastering left off (the next program's ring start turns it on again: cp.c). What RBBM_STATUS read at
   each step of the last reset is kept for the caller's log (rg/settle.h). */
uint32_t rg_settle_r500_status[4];

static int radeon_settle_r500(volatile uint32_t *r, unsigned flags, void (*bus_master)(int on))
{
    radeon_r500_reset_log log;
    unsigned i;
    int idle = radeon_r500_reset(r, 0, DRAIN_US / 1000u, &log);
    for (i = 0; i < 4u; i++)
        rg_settle_r500_status[i] = log.status[i];
    if (idle) {
        radeon_reset(r, flags);
        if (wait_idle(r, 0, radeon_idle_regs, DRAIN_US))
            return RG_SETTLE_RESET;
    }
    if (bus_master)
        bus_master(0);
    sys_delay_us(1000u);
    idle = radeon_r500_reset(r, 500000u, 2u * DRAIN_US / 1000u, &log);
    for (i = 0; i < 4u; i++)
        rg_settle_r500_status[i] = log.status[i];
    if (!idle)
        return RG_SETTLE_DEAD;
    if (bus_master)
        bus_master(1);
    radeon_reset(r, flags);
    return wait_idle(r, 0, radeon_idle_regs, DRAIN_US) ? RG_SETTLE_RESET : RG_SETTLE_DEAD;
}

static int radeon_settle(volatile uint32_t *r, unsigned flags, void (*bus_master)(int on))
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
    if (flags & RADEON_R500)
        return radeon_settle_r500(r, flags, bus_master);
    radeon_reset(r, flags);
    if (wait_idle(r, 0, radeon_idle_regs, DRAIN_US))
        return RG_SETTLE_RESET;
    radeon_recover(r, flags, bus_master);
    return wait_idle(r, 0, radeon_idle_regs, 2u * DRAIN_US) ? RG_SETTLE_RESET : RG_SETTLE_DEAD;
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

static int pm2_settle(volatile uint32_t *r, void (*bus_master)(int on))
{
    pm2_display d;
    if (pm2_idle_regs(r, 0))
        return RG_SETTLE_IDLE;
    if (wait_idle(r, 0, pm2_idle_regs, DRAIN_US))
        return RG_SETTLE_DRAINED;
    pm2_display_read(r, &d);
    pm2_settle_reset(r, &d);
    if (wait_idle(r, 0, pm2_idle_regs, DRAIN_US))
        return RG_SETTLE_RESET;
    if (bus_master)
        bus_master(0);
    pm2_settle_reset(r, &d);
    if (wait_idle(r, 0, pm2_idle_regs, DRAIN_US)) {
        if (bus_master)
            bus_master(1);
        return RG_SETTLE_RESET;
    }
    return RG_SETTLE_DEAD;                  /* (bus mastering left off) */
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

/* ---- The entry --------------------------------------------------------------------------------------------------- */

/* The Rage 128's queue finished: the engine idle with its FIFO's room back (r128_idle_regs) and the CCE neither
   fetching nor feeding it (PM4_STAT's busy bits; a CCE that's off reads idle there too). */
static int r128_drained_regs(const volatile uint32_t *r, int arg)
{
    return r128_idle_regs(r, arg) && !(R(R128_PM4_STAT) & (R128_PM4_BUSY | R128_PM4_GUI_ACTIVE));
}

/* A Radeon's or a Rage 128's queued work waited for (bounded), nothing written: its command processor kept for a
   machine that comes back (GLOS's switch away). Other vendors: UNKNOWN. */
int rg_engine_drain(uint16_t vendor, uint16_t device, volatile void *mmio)
{
    volatile uint32_t *r = (volatile uint32_t *)mmio;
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
    default:
        return RG_SETTLE_UNKNOWN;
    }
}
