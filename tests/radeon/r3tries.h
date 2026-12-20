/* r3tries.h - R3STUCK's recovery tries for an R300/R400 geometry assembler left busy (docs/radeon.md, "The R300 and
 * R400 families' reset": on t42pro's RV350 a torn draw leaves RBBM_STATUS 84000140 that radeon/r500reset.h's GA reset
 * doesn't clear). Test code only (R3STUCK and its host test, test_r3tries): nothing here is in settle.c. Each try
 * logs RBBM_STATUS after every sub-step (an R3STUCK-TRY line) and returns 1 when the engine is idle at its end.
 *
 *   gasoft  - R300_GA_SOFT_RESET (4 29Ch; Mesa 20.3.5's r300_reg.h, MIT: "Specifies number of cycles to assert reset,
 *             and also causes RB3D soft reset to assert"), written once by MMIO with a cycle count, only with the
 *             FIFO's 64 slots free (the clean 84000140 state: a write behind a stuck FIFO would only join the queue),
 *             then up to 100 ms for the engine.
 *   linux   - Linux 6.6's r300_asic_reset as it is (r300.c, MIT; r100.c's helpers): r100_mc_stop (the CP off, the VGA
 *             aperture off, the cursors locked, both displays off with their requests, the overlay off, the cursors
 *             unlocked), the CP's ring's indices 0, the PCI command register saved, r100_bm_disable (BUS_CNTL with
 *             MASTER_DIS and bit 2, 1 ms, with bit 1, 1 ms, MASTER_DIS alone, read back, 1 ms; the PCI command's bus
 *             master off, 1 ms), RBBM_SOFT_RESET = VAP | GA alone, read back, 500 ms, 0, 1 ms; the CP's alone the same
 *             way; the PCI command register back, r100_enable_bm (BUS_CNTL's MASTER_DIS cleared), r100_mc_resume.
 *             Not as Linux: GENMO read at 3CCh (VGA's read port; Linux reads 3C2h), the display bases put back as
 *             read (Linux writes its own vram_start there), BUS_CNTL left alone on PCI Express (30h is PCIE_INDEX).
 *   clocks  - every engine clock forced as Linux's radeon_legacy_set_clock_gating(rdev, 0) forces them on the RV350
 *             and later (radeon_clocks.c, MIT): SCLK_CNTL's DISP2 CP HDP DISP1 TOP E2 VAP IDCT VIP SR PX TX US TV_SCLK
 *             SU OV0 (bits 15-31 but 24), SCLK_CNTL2's TCL GA CBA, SCLK_MORE_CNTL's FORCEON; and MCLK_CNTL's MCLKA
 *             MCLKB YCLKA YCLKB MC AIC as the DRM's radeon_do_engine_reset forces them (radeon_cp.c, MIT); 15 ms; then
 *             radeon_ga_reset held (500 ms each, 200 ms) with bus mastering off (the PCI command register, BUS_CNTL's
 *             MASTER_DIS where it is BUS_CNTL); the clocks and the PLL index as found; bus mastering back if idle.
 *   finish  - the GA given vertices to finish its primitive instead of a reset: register-path triangle lists of 3
 *             vertices (VAP_VF_MAX_VTX_INDX 2, MIN 0, VTX_SIZE 8, SE_VF_CNTL, then 24 floats to SE_PORT_DATA0),
 *             every float -16384.0 (window coordinates far off the screen, whatever the alignment: nothing drawn), each
 *             triangle only with 32 of the FIFO's slots free (else up to 10 ms for them, then stopped: a FIFO that
 *             doesn't drain is never filled), the engine read after each, until idle or cap vertices.
 *   feed    - the same floats to SE_PORT_DATA0 alone, 8 at a time (the torn draw continued, if the VAP still takes its
 *             data), until idle or cap vertices.
 * Every register below 1000h but GA_SOFT_RESET and finish's and feed's VAP registers and data (behind the FIFO: each
 * write only with room for it). The includer includes radeon/r500reset.h with RADEON_GA_RESET_BODY first (radeon_ga_reset,
 * r5_pll_rd and r5_pll_wr). */
#ifndef R3TRIES_H
#define R3TRIES_H
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include "mga/sys.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs_r300.h"

#ifndef R3_RD
#define R3_RD(r, o)      ((r)[(o) / 4u])
#define R3_WR(r, o, v)   ((r)[(o) / 4u] = (v))
#define R3_RD8(r, o)     (((volatile uint8_t *)(r))[(o)])
#define R3_WR8(r, o, v)  (((volatile uint8_t *)(r))[(o)] = (uint8_t)(v))
#endif

#define R3T_GA_SOFT_RESET       0x429Cu     /* (Mesa 20.3.5's r300_reg.h: R300_GA_SOFT_RESET) */
#define R3T_GA_SOFT_CYCLES      0x000000FFu /* (gasoft's default count: the field's width is in no source) */
/* r100_mc_stop's registers (Linux 6.6's radeon_reg.h and r100d.h, MIT) */
#define R3T_GENMO_WT            0x03C2u     /* (VGA's miscellaneous output, written here) */
#define R3T_GENMO_RD            0x03CCu     /* (... and read here) */
#define R3T_VGA_RAM_EN          (1u << 1)
#define R3T_CRTC_GEN_CNTL       0x0050u
#define R3T_CRTC_CUR_EN         (1u << 16)
#define R3T_CRTC_DISP_REQ_EN_B  (1u << 26)
#define R3T_CRTC_EXT_CNTL       0x0054u
#define R3T_CRTC_DISPLAY_DIS    (1u << 10)
#define R3T_DISPLAY_BASE_ADDR   0x023Cu
#define R3T_CUR_OFFSET          0x0260u
#define R3T_CUR_LOCK            (1u << 31)
#define R3T_CRTC2_DISPLAY_BASE  0x033Cu
#define R3T_CUR2_OFFSET         0x0360u
#define R3T_CRTC2_GEN_CNTL      0x03F8u
#define R3T_CRTC2_CUR_EN        (1u << 16)
#define R3T_CRTC2_DISP_DIS      (1u << 23)
#define R3T_CRTC2_DISP_REQ_EN_B (1u << 26)
#define R3T_OV0_SCALE_CNTL      0x0420u
#define R3T_OV0_OVERLAY_EN      (1u << 30)
/* The clocks forced (Linux 6.6's radeon_reg.h; radeon_clocks.c's RV350 list; the DRM's MCLK_CNTL bits) */
#define R3T_SCLK_ALL            0xFEFF8000u /* (15-23, 25-31) */
#define R3T_SCLK2_ALL           ((1u << 13) | (1u << 14) | (1u << 15))      /* (TCL, CBA, GA) */
#define R3T_SCLK_MORE_FORCEON   0x00000700u
#define R3T_MCLK_FORCE          (0x3Fu << 16)                               /* (MCLKA MCLKB YCLKA YCLKB MC AIC) */
#define R3T_BUS_FLUSH_BITS1     0x44u       /* (r100_bm_disable's three writes) */
#define R3T_BUS_FLUSH_BITS2     0x42u
#define R3T_BUS_FLUSH_BITS3     0x40u

typedef struct {
    volatile uint32_t *r;                   /* the register BAR */
    unsigned flags;                         /* the layer's (RADEON_PCIE: no BUS_CNTL) */
    uint32_t (*pci_cmd)(void);              /* the PCI command register, read (NULL: none) */
    uint32_t (*pci_bm)(int on);             /* its bus master bit set or cleared: the register before (NULL: none) */
    void (*say)(const char *line);          /* each R3STUCK-TRY line */
} r3_try_ctx;

static void r3_say(const r3_try_ctx *c, const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (c->say)
        c->say(line);
}

static int r3_idle(uint32_t st) { return (st & RADEON_RBBM_FIFOCNT_MASK) >= 64u && !(st & RADEON_RBBM_ACTIVE); }

/* RBBM_STATUS said after a sub-step: returns it */
static uint32_t r3_status(const r3_try_ctx *c, const char *try_, const char *step)
{
    const uint32_t st = R3_RD(c->r, RADEON_RBBM_STATUS);
    r3_say(c, "R3STUCK-TRY %s %s rbbm=%08lx fifo_free=%lu%s%s", try_, step, (unsigned long)st,
           (unsigned long)(st & RADEON_RBBM_FIFOCNT_MASK), (st & (1u << 26)) ? " GA" : "",
           r3_idle(st) ? " IDLE" : "");
    return st;
}

/* Up to ms milliseconds, a read a millisecond, for the engine idle: 1 idle */
static int r3_wait_idle(const r3_try_ctx *c, uint32_t ms)
{
    uint32_t i;
    for (i = 0; i <= ms; i++) {
        if (r3_idle(R3_RD(c->r, RADEON_RBBM_STATUS)))
            return 1;
        if (i < ms)
            sys_delay_us(1000u);
    }
    return 0;
}

/* At least n of the FIFO's slots free, waiting up to 10 ms (a read and 100 us at a time): 1 when there are */
static int r3_room(const r3_try_ctx *c, uint32_t n)
{
    int i;
    for (i = 0; i <= 100; i++) {
        if ((R3_RD(c->r, RADEON_RBBM_STATUS) & RADEON_RBBM_FIFOCNT_MASK) >= n)
            return 1;
        sys_delay_us(100u);
    }
    return 0;
}

static uint32_t r3_f(float f)
{
    union { float f; uint32_t u; } v;
    v.f = f;
    return v.u;
}

/* ---- gasoft ---------------------------------------------------------------------------------------------------- */
static int r3_try_gasoft(const r3_try_ctx *c, uint32_t cycles)
{
    const uint32_t st = r3_status(c, "gasoft", "before");
    if (r3_idle(st))
        return 1;
    if ((st & RADEON_RBBM_FIFOCNT_MASK) < 64u) {
        r3_say(c, "R3STUCK-TRY gasoft skipped: the FIFO holds a write (%lu slots free): not the clean state",
               (unsigned long)(st & RADEON_RBBM_FIFOCNT_MASK));
        return 0;
    }
    R3_WR(c->r, R3T_GA_SOFT_RESET, cycles);
    r3_status(c, "gasoft", "written");
    (void)r3_wait_idle(c, 100u);
    return r3_idle(r3_status(c, "gasoft", "after 100 ms"));
}

/* ---- linux ----------------------------------------------------------------------------------------------------- */
typedef struct {
    uint8_t genmo;
    uint32_t crtc_ext, crtc_gen, cur, crtc2_gen, cur2, base, base2;
} r3_mc_save;

static void r3_mc_stop(const r3_try_ctx *c, r3_mc_save *s)
{
    R3_WR(c->r, RADEON_CP_CSQ_CNTL, 0);
    s->genmo = R3_RD8(c->r, R3T_GENMO_RD);
    s->crtc_ext = R3_RD(c->r, R3T_CRTC_EXT_CNTL);
    s->crtc_gen = R3_RD(c->r, R3T_CRTC_GEN_CNTL);
    s->cur = R3_RD(c->r, R3T_CUR_OFFSET);
    s->crtc2_gen = R3_RD(c->r, R3T_CRTC2_GEN_CNTL);
    s->cur2 = R3_RD(c->r, R3T_CUR2_OFFSET);
    s->base = R3_RD(c->r, R3T_DISPLAY_BASE_ADDR);
    s->base2 = R3_RD(c->r, R3T_CRTC2_DISPLAY_BASE);
    R3_WR8(c->r, R3T_GENMO_WT, s->genmo & ~R3T_VGA_RAM_EN);
    R3_WR(c->r, R3T_CUR_OFFSET, s->cur | R3T_CUR_LOCK);
    R3_WR(c->r, R3T_CRTC_EXT_CNTL, s->crtc_ext | R3T_CRTC_DISPLAY_DIS);
    R3_WR(c->r, R3T_CRTC_GEN_CNTL, (s->crtc_gen & ~R3T_CRTC_CUR_EN) | R3T_CRTC_DISP_REQ_EN_B);
    R3_WR(c->r, R3T_OV0_SCALE_CNTL, R3_RD(c->r, R3T_OV0_SCALE_CNTL) & ~R3T_OV0_OVERLAY_EN);
    R3_WR(c->r, R3T_CUR_OFFSET, s->cur & ~R3T_CUR_LOCK);
    R3_WR(c->r, R3T_CUR2_OFFSET, s->cur2 | R3T_CUR_LOCK);
    R3_WR(c->r, R3T_CRTC2_GEN_CNTL, (s->crtc2_gen & ~R3T_CRTC2_CUR_EN) | R3T_CRTC2_DISP_DIS | R3T_CRTC2_DISP_REQ_EN_B);
    R3_WR(c->r, R3T_CUR2_OFFSET, s->cur2 & ~R3T_CUR_LOCK);
}

static void r3_mc_resume(const r3_try_ctx *c, const r3_mc_save *s)
{
    R3_WR(c->r, R3T_DISPLAY_BASE_ADDR, s->base);
    R3_WR(c->r, R3T_CRTC2_DISPLAY_BASE, s->base2);
    R3_WR8(c->r, R3T_GENMO_WT, s->genmo);
    R3_WR(c->r, R3T_CRTC_EXT_CNTL, s->crtc_ext);
    R3_WR(c->r, R3T_CRTC_GEN_CNTL, s->crtc_gen);
    R3_WR(c->r, R3T_CRTC2_GEN_CNTL, s->crtc2_gen);
}

static void r3_ring_rewind(const r3_try_ctx *c)
{
    const uint32_t cntl = R3_RD(c->r, RADEON_CP_RB_CNTL);
    R3_WR(c->r, RADEON_CP_CSQ_CNTL, 0);
    R3_WR(c->r, RADEON_CP_RB_CNTL, cntl | RADEON_RB_RPTR_WR_ENA);
    R3_WR(c->r, RADEON_CP_RB_RPTR_WR, 0);
    R3_WR(c->r, RADEON_CP_RB_WPTR, 0);
    R3_WR(c->r, RADEON_CP_RB_CNTL, cntl);
}

/* One soft reset held 500 ms, as r300_asic_reset writes it */
static void r3_hold_reset(const r3_try_ctx *c, uint32_t bits)
{
    R3_WR(c->r, RADEON_RBBM_SOFT_RESET, bits);
    (void)R3_RD(c->r, RADEON_RBBM_SOFT_RESET);
    sys_delay_us(500000u);
    R3_WR(c->r, RADEON_RBBM_SOFT_RESET, 0);
    sys_delay_us(1000u);
}

static int r3_try_linux(const r3_try_ctx *c)
{
    const int bus_cntl = !(c->flags & RADEON_PCIE);
    r3_mc_save s;
    uint32_t pci = 0, bus;
    if (r3_idle(r3_status(c, "linux", "before")))
        return 1;
    r3_mc_stop(c, &s);
    r3_status(c, "linux", "mc_stop");
    r3_ring_rewind(c);
    if (c->pci_cmd)
        pci = c->pci_cmd() & 0xFFFFu;           /* (pci_save_state: the command register) */
    if (bus_cntl) {
        bus = R3_RD(c->r, RADEON_BUS_CNTL);
        R3_WR(c->r, RADEON_BUS_CNTL, bus | R3T_BUS_FLUSH_BITS1);
        sys_delay_us(1000u);
        R3_WR(c->r, RADEON_BUS_CNTL, bus | R3T_BUS_FLUSH_BITS2);
        sys_delay_us(1000u);
        R3_WR(c->r, RADEON_BUS_CNTL, bus | R3T_BUS_FLUSH_BITS3);
        (void)R3_RD(c->r, RADEON_BUS_CNTL);
        sys_delay_us(1000u);
    }
    if (c->pci_bm)
        (void)c->pci_bm(0);
    sys_delay_us(1000u);
    r3_status(c, "linux", "bm_disable");
    r3_hold_reset(c, R300_SOFT_RESET_VAP | R300_SOFT_RESET_GA);
    r3_status(c, "linux", "vap|ga");
    r3_hold_reset(c, RADEON_SOFT_RESET_CP);
    r3_status(c, "linux", "cp");
    if (c->pci_bm)                              /* (pci_restore_state, r100_enable_bm: whatever the outcome, as Linux) */
        (void)c->pci_bm((pci & 4u) != 0);
    if (bus_cntl)
        R3_WR(c->r, RADEON_BUS_CNTL, R3_RD(c->r, RADEON_BUS_CNTL) & ~RADEON_BUS_MASTER_DIS);
    r3_mc_resume(c, &s);
    return r3_idle(r3_status(c, "linux", "mc_resume"));
}

/* ---- clocks ---------------------------------------------------------------------------------------------------- */
static int r3_try_clocks(const r3_try_ctx *c)
{
    static const uint8_t pll[4] = { RADEON_PLL_SCLK_CNTL, R300_PLL_SCLK_CNTL2, RADEON_PLL_SCLK_MORE_CNTL,
                                    RADEON_PLL_MCLK_CNTL };
    static const uint32_t force[4] = { R3T_SCLK_ALL, R3T_SCLK2_ALL, R3T_SCLK_MORE_FORCEON, R3T_MCLK_FORCE };
    const int bus_cntl = !(c->flags & RADEON_PCIE);
    radeon_r500_reset_log lg;
    uint32_t was[4], index, bus = 0, pci = 0;
    int i, idle;
    if (r3_idle(r3_status(c, "clocks", "before")))
        return 1;
    index = R3_RD(c->r, RADEON_CLOCK_CNTL_INDEX);
    for (i = 0; i < 4; i++) {
        was[i] = r5_pll_rd(c->r, pll[i]);
        r5_pll_wr(c->r, pll[i], was[i] | force[i]);
    }
    sys_delay_us(15000u);
    r3_say(c, "R3STUCK-TRY clocks forced: SCLK_CNTL %08lx SCLK_CNTL2 %08lx SCLK_MORE_CNTL %08lx MCLK_CNTL %08lx (as found)",
           (unsigned long)was[0], (unsigned long)was[1], (unsigned long)was[2], (unsigned long)was[3]);
    r3_status(c, "clocks", "forced");
    if (bus_cntl) {
        bus = R3_RD(c->r, RADEON_BUS_CNTL);
        R3_WR(c->r, RADEON_BUS_CNTL, bus | RADEON_BUS_MASTER_DIS);
    }
    if (c->pci_bm)
        pci = c->pci_bm(0);
    sys_delay_us(1000u);
    idle = radeon_ga_reset(c->r, c->flags, 500000u, 200u, &lg);
    r3_say(c, "R3STUCK-TRY clocks ga reset held: before %08lx, units %08lx, cp %08lx, end %08lx (%s)",
           (unsigned long)lg.status[0], (unsigned long)lg.status[1], (unsigned long)lg.status[2],
           (unsigned long)lg.status[3], idle ? "idle" : "still busy");
    for (i = 4; i-- > 0;)
        r5_pll_wr(c->r, pll[i], was[i]);
    R3_WR(c->r, RADEON_CLOCK_CNTL_INDEX, index);
    if (idle) {                                 /* (bus mastering back only once idle, as the settle) */
        if (bus_cntl)
            R3_WR(c->r, RADEON_BUS_CNTL, bus);
        if (c->pci_bm && (pci & 4u))
            (void)c->pci_bm(1);
    }
    return r3_idle(r3_status(c, "clocks", "clocks back"));
}

/* ---- finish, feed ---------------------------------------------------------------------------------------------- */
static int r3_try_finish(const r3_try_ctx *c, int cap, int draws)
{
    const char *name = draws ? "finish" : "feed";
    const uint32_t off = r3_f(-16384.0f);
    uint32_t st = r3_status(c, name, "before");
    int v = 0, k;
    if (r3_idle(st))
        return 1;
    while (v < cap) {
        if (!r3_room(c, 32u)) {
            r3_say(c, "R3STUCK-TRY %s stopped: the FIFO not draining after %d vertices", name, v);
            break;
        }
        if (draws) {
            R3_WR(c->r, R300_VAP_VF_MAX_VTX_INDX, 2u);
            R3_WR(c->r, R300_VAP_VF_MIN_VTX_INDX, 0);
            R3_WR(c->r, R300_VAP_VTX_SIZE, 8u);
            R3_WR(c->r, RADEON_SE_VF_CNTL, RADEON_VF_PRIM_TYPE_TRIANGLE_LIST | RADEON_VF_PRIM_WALK_DATA |
                                          (3u << RADEON_VF_NUM_VERTICES_SHIFT));
            for (k = 0; k < 24; k++)
                R3_WR(c->r, RADEON_SE_PORT_DATA0, off);
            v += 3;
        } else {
            for (k = 0; k < 8; k++)
                R3_WR(c->r, RADEON_SE_PORT_DATA0, off);
            v += 1;
        }
        st = R3_RD(c->r, RADEON_RBBM_STATUS);
        if (r3_idle(st) || !(st & RADEON_RBBM_ACTIVE))
            break;
        if (v == 3 || v % 96 == 0)
            r3_say(c, "R3STUCK-TRY %s %d vertices rbbm=%08lx", name, v, (unsigned long)st);
    }
    r3_say(c, "R3STUCK-TRY %s gave %d vertices", name, v);
    (void)r3_wait_idle(c, 100u);
    return r3_idle(r3_status(c, name, "after"));
}
#endif
