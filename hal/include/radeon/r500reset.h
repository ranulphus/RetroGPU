/* r500reset.h - the R300, R400 and R500 families' engine reset with the geometry assembler's bit (docs/radeon.md, "The
 * R500's reset" and "The R300 and R400 families' reset"), one sequence for its users: GLOS's kernel (rg/settle.c, at a
 * killed program's end: the three families) and DOS-GL (radeon/engine2d.c's radeon_engine_recover, at a hang or an
 * open that finds the engine stuck: the R500 only). A header, its body static in each file that defines
 * RADEON_R500_RESET_BODY before including it, so that GLOS's kernel builds it with settle.c (no file added to GLOS's
 * own list of the HAL's files) and the layer with engine2d.c.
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
 * The sequence (radeon_ga_reset; radeon_r500_reset is the R500's), every register it touches below 1000h (RBBM, the
 * CP's ring registers, the PLL's index and data): never one behind the command FIFO, whose writes hold the bus when it
 * is full, and no read of a 3D unit's register while one may be stuck (a host read a stuck unit doesn't answer could
 * stay outstanding).
 * On athlon64 (2026-12-19, R5STUCK: a draw packet torn mid-ring, the CP then off as the settle's quiet leaves it) the
 * old sequence left 94000140 every time, and this one brought it back every time (d4110140 or 94000140 to 10000140)
 * in its brief form, 103 ms: the units' reset cleared the VAP and the GA, the CP's its command stream.
 *   1. The command processor off (CP_CSQ_CNTL 0) and its ring's read and write indices both 0 (CP_RB_CNTL's
 *      RB_RPTR_WR_ENA, CP_RB_RPTR_WR, CP_RB_WPTR: Linux's asic resets' first step), so nothing is pending in a ring
 *      when the CP comes out of its reset.
 *   2. Clocks forced on, by family: a unit whose clock is gated takes no reset. The rest of the engine's clocks stay as
 *      the BIOS left them.
 *      - The R500: the CP's, the 2D engine's and IDCT's (PLL CP_DYN_CNTL, E2_DYN_CNTL, IDCT_DYN_CNTL bit 0, as Linux's
 *        rv515_clock_startup forces them before its reset and for the driver's life; the BIOS leaves them dynamic).
 *      - The R300 and R400 families: SCLK_CNTL (PLL 0Dh)'s FORCE_CP and FORCE_VIP, and FORCE_VAP on the RV350 and RV380
 *        (RADEON_FORCE_VAP), as Linux's r300_clock_startup and r420_clock_resume force them for the driver's life (the
 *        same bits cp.c forces while its ring runs). The R500's three are no clock controls there (PLL 13h is
 *        PLL_TEST_CNTL on those chips, 0Fh and 11h named by no source): never written. SCLK_CNTL2 (PLL 1Eh)'s FORCE_GA
 *        (R300_SCLK_FORCE_GA, the RV350 on: radeon_legacy_set_clock_gating's all-on path) is left alone, as Linux's
 *        start-up and reset leave it: a busy unit's dynamic clock runs (R3STUCK's gaclk=1 tries it on the card).
 *   3. The engine's units' soft reset: HI, VAP, RE, PP, E2, RB and GA, held hold_us (Linux: 500 ms), then 0; never the
 *      memory controller's (bit 8: Linux resets it only between rv515_mc_stop and _resume, the display stopped), the
 *      host data path's (7: "unexpected behaviour on some machines", X.org), AIC's, VIP's, the display's or the clock
 *      generator's. RBBM_SOFT_RESET's bits 0-14 are the same on the R300, R400 and R500 families (Linux 6.6's r300d.h,
 *      rv515d.h). Linux's r300_asic_reset holds VAP | GA alone; the R500's proven set (VAP and GA among the R100-order
 *      bits every older reset here held on these chips) serves all three.
 *   4. The command processor's soft reset alone, held as long, then 0 (Linux's order: after the units').
 *   5. The ring's indices 0 again (as the CP's reset left them, written so).
 *   6. Up to wait_ms milliseconds, a read and a millisecond's delay at a time (bounded by the count, whatever the
 *      clock), for the FIFO's 64 slots and GUI_ACTIVE clear.
 *   7. The clocks and the PLL's index as found.
 * Bus mastering is the caller's (off before a held reset, back on only once idle: a stuck engine fetches nothing
 * more), as are the caches' flush and the layer's brief reset afterwards (registers behind the FIFO: only once idle).
 * Not taken from Linux's r300_asic_reset: r100_mc_stop (the display off around it: the memory controller isn't reset
 * here), nor the DRM's radeon_do_engine_reset's MCLK_CNTL forced on around its pulse (KMS dropped it, X.org's is
 * disabled). */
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
/* The R300 and R400 families' engine clock control, SCLK_CNTL (PLL 0Dh, regs_radeon.h's RADEON_PLL_SCLK_CNTL), its
 * FORCE bits (Linux 6.6's radeon_reg.h, MIT): FORCE_CP 16 and FORCE_VIP 23 as the R100's, bit 21 the VAP's (the R100's
 * FORCE_SE); SCLK_CNTL2 (PLL 1Eh, the RV350 on) with the GA's (for R3STUCK's gaclk=1; the sequence leaves it) */
#define R300_SCLK_FORCE_VAP         (1u << 21)
#define R300_PLL_SCLK_CNTL2         0x1E
#define R300_SCLK_FORCE_GA          (1u << 15)

/* What a reset saw, for its caller's log line */
typedef struct {
    uint32_t status[4];         /* RBBM_STATUS: before, after the units' reset, after the CP's, at the wait's end */
    uint32_t soft_reset;        /* RBBM_SOFT_RESET as found */
    uint32_t dyn[3];            /* the R500: CP_DYN_CNTL, E2_DYN_CNTL, IDCT_DYN_CNTL as found (and as left); the R300
                                   and R400 families: SCLK_CNTL as found in dyn[0] (and as left), the others 0 */
    uint32_t waited_ms;         /* the wait's milliseconds (wait_ms: never idle) */
} radeon_r500_reset_log;

#endif

/* The body: RADEON_GA_RESET_BODY defined gives radeon_ga_reset (any of the three families, by flags: GLOS's settle),
 * RADEON_R500_RESET_BODY radeon_r500_reset (DOS-GL's recovery; main 37e55dd's settle.c, which R3STUCK builds beside),
 * each file only what it calls (an unused static is an error under every compiler's flags here) */
#if (defined(RADEON_R500_RESET_BODY) || defined(RADEON_GA_RESET_BODY)) && !defined(RADEON_R500_RESET_BODY_DONE)
#define RADEON_R500_RESET_BODY_DONE
#include "mga/sys.h"
#include "mga/types.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"

/* The register accesses (a host test defines its own, to log them) */
#ifndef R5_RD
#define R5_RD(r, o)      ((r)[(o) / 4u])
#define R5_WR(r, o, v)   ((r)[(o) / 4u] = (v))
#define R5_WR8(r, o, v)  (((volatile uint8_t *)(r))[(o)] = (uint8_t)(v))
#endif

/* A PLL register through the clock index, as the layer's radeon_pll_rd and _wr (neither the R500 nor the R300 and R400
 * families' RV350, RV370, RV380 and RV410 want the RV100's delay or the RV200's dummy reads: Linux 6.6's r300_errata
 * marks the first R300's A11 alone, its CG erratum) */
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

/* Step 2's clocks by family (RADEON_R500 in flags: the R500's three; else SCLK_CNTL alone): the PLL register of the
 * i-th, and the bits it gets forced on */
static unsigned r5_clk_index(int r500, unsigned i)
{
    return r500 ? R500_PLL_CP_DYN_CNTL + 2u * i : RADEON_PLL_SCLK_CNTL;    /* (0Fh, 11h, 13h; 0Dh) */
}

static uint32_t r5_clk_force(unsigned flags)
{
    if (flags & RADEON_R500)
        return R500_DYN_FORCEON;
    return RADEON_SCLK_FORCE_CP | RADEON_SCLK_FORCE_VIP | ((flags & RADEON_FORCE_VAP) ? R300_SCLK_FORCE_VAP : 0u);
}

/* The sequence above on an R300-, R400- or R500-family chip (flags: the layer's, radeon.h's RADEON_R500 and
 * RADEON_FORCE_VAP read): 1 when the engine is idle at its end, 0 when not (log filled either way). hold_us 0 is the
 * brief form (each reset a pulse); wait_ms bounds step 6. Inlined into the entries below: the R500's (its flags a
 * constant) is then the code it was before the R300 and R400 families shared it (DJGPP 12.2: engine2d.o's cold section
 * byte for byte main 37e55dd's). A copy the compiler leaves out of line goes with the cold code under DJGPP. */
#if defined(__GNUC__) && defined(MGA_DJGPP)
#define R5_COLD_TEXT __attribute__((section(".rodata.dgl_cold")))
#else
#define R5_COLD_TEXT
#endif
MGA_INLINE R5_COLD_TEXT int r5_ga_reset(volatile uint32_t *r, unsigned flags, uint32_t hold_us, uint32_t wait_ms,
                                        radeon_r500_reset_log *log)
{
    const int r500 = (flags & RADEON_R500) != 0;
    const unsigned nclk = r500 ? 3u : 1u;
    const uint32_t force = r5_clk_force(flags);
    uint32_t index, st, ms;
    unsigned i;
    log->status[0] = R5_RD(r, RADEON_RBBM_STATUS);
    log->soft_reset = R5_RD(r, RADEON_RBBM_SOFT_RESET);
    R5_WR(r, RADEON_CP_CSQ_CNTL, RADEON_CSQ_PRIDIS_INDDIS);                 /* 1 */
    r5_ring_rewind(r);
    index = R5_RD(r, RADEON_CLOCK_CNTL_INDEX);                              /* 2 */
    if (!r500)
        log->dyn[1] = log->dyn[2] = 0;
    for (i = 0; i < nclk; i++) {
        log->dyn[i] = r5_pll_rd(r, r5_clk_index(r500, i));
        r5_pll_wr(r, r5_clk_index(r500, i), log->dyn[i] | force);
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
    for (i = nclk; i-- > 0;)                                                /* 7 */
        r5_pll_wr(r, r5_clk_index(r500, i), log->dyn[i]);
    R5_WR(r, RADEON_CLOCK_CNTL_INDEX, index);
    return r5_idle(st);
}

/* The entries: any of the three families by its flags (GLOS's settle), and the R500's (DOS-GL's radeon_engine_recover:
 * the same accesses in the same order as before) */
#if defined(RADEON_GA_RESET_BODY)
static MGA_COLD int radeon_ga_reset(volatile uint32_t *r, unsigned flags, uint32_t hold_us, uint32_t wait_ms,
                                    radeon_r500_reset_log *log)
{
    return r5_ga_reset(r, flags, hold_us, wait_ms, log);
}
#endif

#if defined(RADEON_R500_RESET_BODY)
static MGA_COLD int radeon_r500_reset(volatile uint32_t *r, uint32_t hold_us, uint32_t wait_ms, radeon_r500_reset_log *log)
{
    return r5_ga_reset(r, RADEON_R500, hold_us, wait_ms, log);
}
#endif
#endif
