/* settle_mga.c - rg_engine_settle's Matrox branch (rg/settle.h), apart from settle.c because it names the Matrox HAL
 * (engine_reset, mga_mmio): GLOS's kernel builds settle.c, and its Matrox HAL - and this file with it - is a loadable
 * module, which calls rg_settle_mga_install at its load. Until an install settle.c answers UNKNOWN for every Matrox
 * card and writes nothing. No C library: GLOS builds this file with its kernel's flags. */
#include "rg/settle.h"
#include "mga/hal.h"
#include "mga/mmio.h"
#include "mga/regs_mga.h"
#include "mga/sys.h"
#include "settle_wait.h"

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

int rg_settle_mga(volatile void *mmio, int family)
{
    if (!mmio || mmio != (volatile void *)mga_mmio)
        return RG_SETTLE_UNKNOWN;           /* (the HAL's own registers only: engine_reset writes through them) */
    return mga_settle((volatile uint32_t *)mmio, family);
}

void rg_settle_mga_install(void)
{
    rg_settle_mga_hook = rg_settle_mga;
}
