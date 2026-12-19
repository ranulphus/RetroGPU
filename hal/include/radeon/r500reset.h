/* r500reset.h - the R500 family's engine reset (athlon64's X1650 Pro, an RV530; docs/radeon.md, "The R500's reset"),
 * one sequence for both of its users: GLOS's kernel (rg/settle.c, at a killed program's end) and DOS-GL
 * (radeon/engine2d.c's radeon_engine_recover, at a hang or an open that finds the engine stuck). A header, its body
 * static in each file that defines RADEON_R500_RESET_BODY before including it, so that GLOS's kernel builds it with
 * settle.c (no file added to GLOS's own list of the HAL's files) and the layer with engine2d.c.
 *
 * Why the R500 has its own: after DOS-Ports' `glos kill` of Need for Speed II mid-race (2026-12-18, its ring running)
 * GLOS's settle returned DEAD, and the next program found RBBM_STATUS 94000140: GUI_ACTIVE (31), GA_BUSY (26), the
 * FIFO's 64 slots all free (RBBM_HIBUSY and HIRQ_ON_RBB, 28 and 8, are the status read itself: an idle X1650 reads
 * 10000140) - the geometry assembler busy, no other unit (the VAP,
 * the rasteriser, the texture units, the render backends, the 2D engine, the command stream all idle). The layer's
 * resets are X.org's RADEONEngineReset (its R300 and AVIVO branch too), which pulses RBBM_SOFT_RESET's bits 0-6 by the
 * R100's names (CP, HI, SE, RE, PP, E2, RB); on the R300 family bit 2 is the VAP's and the GA's is bit 13, which no
 * reset here ever set. Linux's own (6.6: r300_asic_reset for the R300 and R400 families, rs600_asic_reset for the RS600,
 * RV515 and R520 families, the RV530 among them; rv515d.h's bits; read for the facts only) holds VAP | GA for half a
 * second, then the CP alone, and calls the reset good when GA_BUSY and VAP_BUSY are clear. The X700's 84000140 after a
 * killed run (2026-12-01, an R420) was the same state.
 *
 * The sequence (radeon_r500_reset), every register it touches below 1000h (RBBM, the CP's ring registers, the PLL's
 * index and data): never one behind the command FIFO, whose writes hold the bus when it is full, and no read of a 3D
 * unit's register while one may be stuck (a host read a stuck unit doesn't answer could stay outstanding).
 * On athlon64 (2026-12-19, R5STUCK: a draw packet torn mid-ring, the CP then off as the settle's quiet leaves it) the
 * old sequence left 94000140 every time, and this one brought it back every time (d4110140 or 94000140 to 10000140)
 * in its brief form, 103 ms: the units' reset cleared the VAP and the GA, the CP's its command stream.
 *   1. The command processor off (CP_CSQ_CNTL 0) and its ring's read and write indices both 0 (CP_RB_CNTL's
 *      RB_RPTR_WR_ENA, CP_RB_RPTR_WR, CP_RB_WPTR: Linux's asic resets' first step), so nothing is pending in a ring
 *      when the CP comes out of its reset.
 *   2. The CP's, the 2D engine's and IDCT's clocks forced on (PLL CP_DYN_CNTL, E2_DYN_CNTL, IDCT_DYN_CNTL bit 0, as
 *      Linux's rv515_clock_startup forces them before its reset and for the driver's life; the BIOS leaves them
 *      dynamic): a unit whose clock is gated takes no reset. The rest of the engine's clocks are the BIOS's ATOM
 *      tables', which nothing here runs.
 *   3. The engine's units' soft reset: HI, VAP, RE, PP, E2, RB and GA, held hold_us (Linux: 500 ms), then 0; never the
 *      memory controller's (bit 8: Linux resets it only between rv515_mc_stop and _resume, the display stopped), the
 *      host data path's (7: "unexpected behaviour on some machines", X.org), AIC's, VIP's, the display's or the clock
 *      generator's.
 *   4. The command processor's soft reset alone, held as long, then 0 (Linux's order: after the units').
 *   5. The ring's indices 0 again (as the CP's reset left them, written so).
 *   6. Up to wait_ms milliseconds, a read and a millisecond's delay at a time (bounded by the count, whatever the
 *      clock), for the FIFO's 64 slots and GUI_ACTIVE clear.
 *   7. The three clocks and the PLL's index as found.
 * Bus mastering is the caller's (off before a held reset, back on only once idle: a stuck engine fetches nothing
 * more), as are the caches' flush and the layer's brief reset afterwards (registers behind the FIFO: only once idle). */
#ifndef RADEON_R500RESET_H
#define RADEON_R500RESET_H
#include <stdint.h>

/* RBBM_SOFT_RESET on the R300 family (Linux 6.6's rv515d.h, r300d.h): bit 2 is the VAP's (the R100's SE), 13 the GA's */
#define R300_SOFT_RESET_VAP         (1u << 2)
#define R300_SOFT_RESET_GA          (1u << 13)
#define R500_RESET_UNITS            (RADEON_SOFT_RESET_HI | R300_SOFT_RESET_VAP | RADEON_SOFT_RESET_RE | \
                                     RADEON_SOFT_RESET_PP | RADEON_SOFT_RESET_E2 | RADEON_SOFT_RESET_RB | \
                                     R300_SOFT_RESET_GA)
/* RBBM_STATUS on the R300 family (rv515d.h), for the logs: bits 0-6 the FIFO's free slots, 31 GUI_ACTIVE */
#define R300_RBBM_HIRQ_ON_RBB       (1u << 8)   /* a host's register request on the register bus (the read itself) */
#define R300_RBBM_CP_CMDSTRM_BUSY   (1u << 16)
#define R300_RBBM_VAP_BUSY          (1u << 20)
#define R300_RBBM_GA_BUSY           (1u << 26)
#define R300_RBBM_HIBUSY            (1u << 28)
#define R300_RBBM_VAP_VF_BUSY       (1u << 30)
/* The ring's read index written by the host (Linux's radeon_reg.h, MIT; the R100 to the R500) */
#define RADEON_RB_RPTR_WR_ENA       (1u << 31)  /* (CP_RB_CNTL's) */
#define RADEON_CP_RB_RPTR_WR        0x071C
/* The R500's dynamic clocks, PLL registers (X.org 6.14.6's radeon_reg.h, AVIVO_*_DYN_CNTL): bit 0 the block's clock
 * forced on */
#define R500_PLL_CP_DYN_CNTL        0x0F
#define R500_PLL_E2_DYN_CNTL        0x11
#define R500_PLL_IDCT_DYN_CNTL      0x13
#define R500_DYN_FORCEON            (1u << 0)

/* What a reset saw, for its caller's log line */
typedef struct {
    uint32_t status[4];         /* RBBM_STATUS: before, after the units' reset, after the CP's, at the wait's end */
    uint32_t soft_reset;        /* RBBM_SOFT_RESET as found */
    uint32_t dyn[3];            /* CP_DYN_CNTL, E2_DYN_CNTL, IDCT_DYN_CNTL as found (and as left) */
    uint32_t waited_ms;         /* the wait's milliseconds (wait_ms: never idle) */
} radeon_r500_reset_log;

#endif

#if defined(RADEON_R500_RESET_BODY) && !defined(RADEON_R500_RESET_BODY_DONE)
#define RADEON_R500_RESET_BODY_DONE
#include "mga/sys.h"
#include "mga/types.h"
#include "radeon/regs_radeon.h"

/* The register accesses (a host test defines its own, to log them) */
#ifndef R5_RD
#define R5_RD(r, o)      ((r)[(o) / 4u])
#define R5_WR(r, o, v)   ((r)[(o) / 4u] = (v))
#define R5_WR8(r, o, v)  (((volatile uint8_t *)(r))[(o)] = (uint8_t)(v))
#endif

/* A PLL register through the clock index, as the layer's radeon_pll_rd and _wr (the R500 wants neither the RV100's
 * delay nor the RV200's dummy reads) */
static uint32_t r5_pll_rd(volatile uint32_t *r, unsigned index)
{
    R5_WR8(r, RADEON_CLOCK_CNTL_INDEX, index & 0x3Fu);
    return R5_RD(r, RADEON_CLOCK_CNTL_DATA);
}

static void r5_pll_wr(volatile uint32_t *r, unsigned index, uint32_t v)
{
    R5_WR8(r, RADEON_CLOCK_CNTL_INDEX, (index & 0x3Fu) | RADEON_PLL_WR_EN);
    R5_WR(r, RADEON_CLOCK_CNTL_DATA, v);
}

/* The ring's read and write indices both 0, the CP off */
static void r5_ring_rewind(volatile uint32_t *r)
{
    const uint32_t cntl = R5_RD(r, RADEON_CP_RB_CNTL);
    R5_WR(r, RADEON_CP_RB_CNTL, cntl | RADEON_RB_RPTR_WR_ENA);
    R5_WR(r, RADEON_CP_RB_RPTR_WR, 0);
    R5_WR(r, RADEON_CP_RB_WPTR, 0);
    R5_WR(r, RADEON_CP_RB_CNTL, cntl & ~RADEON_RB_RPTR_WR_ENA);
}

/* One soft reset of bits, held hold_us (none: written, read back, cleared), then a millisecond */
static void r5_soft_reset(volatile uint32_t *r, uint32_t bits, uint32_t hold_us)
{
    R5_WR(r, RADEON_RBBM_SOFT_RESET, bits);
    (void)R5_RD(r, RADEON_RBBM_SOFT_RESET);
    if (hold_us)
        sys_delay_us(hold_us);
    R5_WR(r, RADEON_RBBM_SOFT_RESET, 0);
    (void)R5_RD(r, RADEON_RBBM_SOFT_RESET);
    sys_delay_us(1000u);
}

/* The engine idle: the FIFO's 64 slots free, GUI_ACTIVE clear (the layer's radeon_idle) */
static int r5_idle(uint32_t st)
{
    return (st & RADEON_RBBM_FIFOCNT_MASK) >= 64u && !(st & RADEON_RBBM_ACTIVE);
}

/* The sequence above: 1 when the engine is idle at its end, 0 when not (log filled either way). hold_us 0 is the brief
 * form (each reset a pulse); wait_ms bounds step 6. */
static MGA_COLD int radeon_r500_reset(volatile uint32_t *r, uint32_t hold_us, uint32_t wait_ms,
                                      radeon_r500_reset_log *log)
{
    uint32_t index, st, ms;
    unsigned i;
    log->status[0] = R5_RD(r, RADEON_RBBM_STATUS);
    log->soft_reset = R5_RD(r, RADEON_RBBM_SOFT_RESET);
    R5_WR(r, RADEON_CP_CSQ_CNTL, RADEON_CSQ_PRIDIS_INDDIS);                 /* 1 */
    r5_ring_rewind(r);
    index = R5_RD(r, RADEON_CLOCK_CNTL_INDEX);                              /* 2 */
    for (i = 0; i < 3u; i++) {                  /* (CP_DYN_CNTL, E2_DYN_CNTL, IDCT_DYN_CNTL: 0Fh, 11h, 13h) */
        log->dyn[i] = r5_pll_rd(r, R500_PLL_CP_DYN_CNTL + 2u * i);
        r5_pll_wr(r, R500_PLL_CP_DYN_CNTL + 2u * i, log->dyn[i] | R500_DYN_FORCEON);
    }
    sys_delay_us(1000u);
    r5_soft_reset(r, R500_RESET_UNITS, hold_us);                            /* 3 */
    log->status[1] = R5_RD(r, RADEON_RBBM_STATUS);
    r5_soft_reset(r, RADEON_SOFT_RESET_CP, hold_us);                        /* 4 */
    log->status[2] = R5_RD(r, RADEON_RBBM_STATUS);
    r5_ring_rewind(r);                                                      /* 5 */
    for (ms = 0; !r5_idle(st = R5_RD(r, RADEON_RBBM_STATUS)) && ms < wait_ms; ms++)     /* 6 */
        sys_delay_us(1000u);
    log->status[3] = st;
    log->waited_ms = ms;
    for (i = 3u; i-- > 0;)                                                  /* 7 */
        r5_pll_wr(r, R500_PLL_CP_DYN_CNTL + 2u * i, log->dyn[i]);
    R5_WR(r, RADEON_CLOCK_CNTL_INDEX, index);
    return r5_idle(st);
}
#endif
