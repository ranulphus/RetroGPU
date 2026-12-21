/* cp.c - the Radeon's command processor (docs/radeon.md, RD3): the microcode loaded, a ring in system memory the
 * chip fetches through its own PCI GART, packets out, the idle wait, and the stop. The sequences are Linux 2.6.29's
 * DRM radeon driver's (radeon_cp.c: radeon_cp_load_microcode, radeon_set_pcigart, radeon_cp_init_ring_buffer,
 * radeon_do_cp_start, radeon_do_cp_idle, radeon_do_cp_stop) and, for the memory map, X.org's
 * RADEONRestoreMemMapRegisters; both MIT. Lessons kept from the Rage 128 (docs/rage.md): the ring in
 * conventional memory (linear = physical), never in video memory; a first fetch checked, with everything put back
 * on failure (plain register writes then); no set-up register changed while the ring runs; idle is the ring
 * fetched, the FIFO empty and the engine not active. The chip writes nothing to system memory: the read index and
 * the scratch registers stay in the chip (RB_NO_UPDATE, SCRATCH_UMSK 0) and are read by register.
 *
 * The R300 family (RX4; bench F's RV370, PCIe): its own microcode (radeon_cp_microcode_r300); no AIC but the PCIe
 * GART, its registers by index, its table in video memory (Linux 2.6.29 refuses PCIe with the table elsewhere), each
 * entry a page's physical address >> 8 with readable and writable (0xC: that DRM's ati_pcigart, as Linux's later
 * rv370_pcie_gart_set_page); the GART's range right after the frame buffer's in the chip's address space, with
 * MC_FB_LOCATION left as it is (the DRM's "new memory map") and the AGP aperture moved out of the way (the DRM's
 * radeon_set_pciegart writes MC_AGP_LOCATION 0xffffffc0); enabled as Linux's later rv370_pcie_gart_enable does
 * (unmapped accesses discarded, the TLB invalidated twice). Bus mastering by the PCI command register (the DRM
 * leaves BUS_CNTL alone on PCIe); the caches purged in the stream by the R300's registers.
 *
 * AGP (docs/radeon.md's AGP part; t42pro's RV350 on an 855PM, asked for by radeon_cp_agp_want, never by default): the
 * same block and range, fetched by AGP instead of the AIC's PCI cycles. The block write-combining (GLOS's DRAW CACHE,
 * whole 64 KB units: AGP reads don't snoop), the AIC's translation off, AGP_BASE and MC_AGP_LOCATION as the DRM's
 * radeon_cp_init_ring_buffer sets them for AGP, and the host bridge's part by mga/agp.h: through its GART (the table
 * page its translation table, the aperture made 4 MB), or direct (AGP cycles to the block's own addresses, no GART).
 * Any refusal, or a first fetch that doesn't come, puts everything back and starts the AIC's way, said. The code is
 * cold (MGA_COLD, its strings and state too); the write index's drain is radeon_wr's (chip.c). */
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs_r300.h"
#include "radeon/regs_r500.h"
#include "mga/sys.h"
#include "mga/vds.h"
#include "mga/agp.h"
#include "mga/hal.h"
#include <stddef.h>

#define GART_BYTES  (4u << 20)          /* the GART's range: one page of table entries */
/* (X.org's radeon_reg.h; not in regs_radeon.h: where the AGP aperture's chip addresses go on the bus) */
#define RADEON_AGP_BASE 0x0170

/* (AGP, docs/radeon.md's AGP part: the ring and the vertex area fetched by AGP, through the host bridge's GART or
 * straight to their own addresses, mga/agp.h) What was asked, what runs, and what to put back; cold state, so the
 * drawing paths' statics keep their places. */
int radeon_cp_agp_want MGA_COLD_BSS;
int radeon_cp_agp_rate MGA_COLD_BSS;
int radeon_cp_agp_sba MGA_COLD_BSS;
int radeon_cp_agp MGA_COLD_BSS;
int radeon_cp_agp_rate_on MGA_COLD_BSS;
static agp_state agp_st MGA_COLD_BSS;
static agp_mode agp_md MGA_COLD_BSS;
static uint32_t agp_base0 MGA_COLD_BSS, agp_base2_0 MGA_COLD_BSS, agp_bus_base MGA_COLD_BSS, agp_range MGA_COLD_BSS;
static uint32_t wc_lin MGA_COLD_BSS, wc_bytes MGA_COLD_BSS;  /* (the block's write-combining range, while it is) */

/* The CPU's write-combining buffers drained (the DRM's DRM_MEMORYBARRIER in COMMIT_RING; warp.c's wc_drain): AGP reads
 * don't snoop, so the ring's words must be in memory before the write index tells the chip */
#if defined(__GNUC__) && defined(__i386__)
static inline void cp_wc_drain(void) { __asm__ __volatile__("lock; orl $0, (%%esp)" ::: "memory"); }
#elif defined(__WATCOMC__) && defined(__386__)
static void cp_wc_drain(void);
#pragma aux cp_wc_drain = "lock or dword ptr [esp], 0" modify exact [];
#else
static void cp_wc_drain(void) { }
#endif
#define COMMIT_DW   256u                /* the write index given to the chip at least this often */
#if defined(__GNUC__)                   /* (cold code nothing in this file calls: compiled for size, its callers alike) */
#define CP_SMALL __attribute__((cold))
#else
#define CP_SMALL
#endif
/* Whole packets only (2026-12-19). The chip is given a write index only where a packet ends, and wptr is that mark: it
 * moves past a packet only once all of it is in the ring (radeon_cp_advance after the caller has filled a reservation
 * holding whole packets; radeon_cp_out after copying whole packets, no wait or register access inside the copy), so
 * the flush, room's wait and the COMMIT_DW commit, which give the chip wptr, never stop inside a packet. Each writer
 * reserves room for its whole packet before writing any of it: room's wait then holds no part of a packet (all it
 * commits is whole), and the room it waits for (at most half the ring) always comes once the chip fetches what it was
 * given. No caller splits a packet across calls: one written as two (engine2d.c's host-data upload until 2026-12-19)
 * could go to the chip half written, and a program frozen there (GLOS's late take stops it at its next register
 * access) or killed left the command processor waiting inside the packet for dwords that never came, RPTR == WPTR,
 * the engine stuck through every reset (athlon64's X1650 Pro; docs/radeon.md, "Whole packets"). The same holds for a
 * port fed over several packets after its index register: whole units only (radeon_out_unit). */

static int running;
static volatile uint32_t *ring;
static uint32_t ring_dw, ring_mask, wptr, wptr_given, rptr_seen;

/* (the R200 plan's R2-2) The ring's word at a position (masked), for a stuck engine's dump; 0 with no ring */
uint32_t radeon_cp_word(uint32_t at) { return ring ? ring[at & ring_mask] : 0u; }
static void *block;
static uint32_t saved_aic, saved_bus, saved_agp_loc, saved_pcie_cntl;
static int r300;                        /* (the R300 family: its microcode and caches) */
static int pcie_gart;                   /* (the PCIe GART: an R300-family chip on PCI Express; an AGP one (the
                                           RV350) takes the AIC's, as the R100s: Linux's r300_startup, D6) */
static uint32_t saved_agp_loc_aic;      /* (MC_AGP_LOCATION as found, an AGP R300 on the AIC's GART) */
static int aic_r300;
#if defined(RADEON_FREEZE_PROBE)
static volatile uint32_t *probe_tbl;            /* (the freeze probe's: the GART's table as cp_start wrote it, its
                                                   entries for the ring and the vertex area) */
static int probe_ring_pages, probe_va_pages;
static uint32_t unit_state;                     /* (radeon_out_unit's, defined below) */
static void probe_totals(void);
#endif
#define R300_GART_TABLE_BYTES RADEON_GART_TABLE_BYTES     /* (radeon.h) */

static uint32_t pcie_rd(uint32_t i)
{
    radeon_wr(RADEON_PCIE_INDEX, i);
    return radeon_rd(RADEON_PCIE_DATA);
}

static void pcie_wr(uint32_t i, uint32_t v)
{
    radeon_wr(RADEON_PCIE_INDEX, i);
    radeon_wr(RADEON_PCIE_DATA, v);
}

static void pcie_tlb_flush(void)
{
    int i;
    for (i = 0; i < 2; i++) {
        uint32_t c = pcie_rd(RADEON_PCIE_TX_GART_CNTL);
        pcie_wr(RADEON_PCIE_TX_GART_CNTL, c | RADEON_PCIE_TX_GART_INVALIDATE_TLB);
        (void)pcie_rd(RADEON_PCIE_TX_GART_CNTL);
        pcie_wr(RADEON_PCIE_TX_GART_CNTL, c);
    }
}
uint32_t radeon_cp_gart_start;          /* where the GART's range begins in the chip's address space (0: none) */
uint32_t radeon_cp_varea_want;          /* bytes of vertex area to ask for at the next radeon_cp_init (0: none) */
uint8_t *radeon_cp_varea;               /* the vertex area as the CPU writes it (NULL: none) */
uint32_t radeon_cp_varea_gart, radeon_cp_varea_bytes;  /* ... where the chip reads it, and its size */
static uint32_t fence_seq;
void (*radeon_cp_trace)(const char *stage, uint32_t a, uint32_t b);    /* (a test's log of each step, before it) */
#define TRACE(s, a, b) do { if (radeon_cp_trace) radeon_cp_trace(s, a, b); } while (0)

int radeon_cp_running(void) { return running; }

/* The R200's clocks while its command processor runs: the CP's, VIP's and both displays' forced on, as Linux's
 * r100_clock_startup does for the RV280 from the start ("We need to force on some of the block"; X.org: "Some ASICs
 * have bugs with dynamic-on feature"). The RV280's CP stalled now and then at a WAIT_UNTIL with its BIOS's clocks:
 * DTWOD at 32 bits, the R200 plan's R2-2. SCLK_CNTL as it was put back at the stop. */
static uint32_t sclk_was;
static int sclk_forced;

static void clocks_on(void)
{
    if (!(radeon.flags & (RADEON_R200 | RADEON_FORCE_VAP)) || sclk_forced)
        return;
    sclk_was = radeon_pll_rd(RADEON_PLL_SCLK_CNTL);
    if (radeon.flags & RADEON_FORCE_VAP)        /* (the RV350 and RV380: Linux's r300_clock_startup, D6) */
        radeon_pll_wr(RADEON_PLL_SCLK_CNTL, sclk_was | RADEON_SCLK_FORCE_CP | RADEON_SCLK_FORCE_VIP | (1u << 21));
    else
        radeon_pll_wr(RADEON_PLL_SCLK_CNTL, sclk_was | RADEON_SCLK_FORCE_CP | RADEON_SCLK_FORCE_VIP |
                                            RADEON_SCLK_FORCE_DISP1 | RADEON_SCLK_FORCE_DISP2);
    sclk_forced = 1;
    sys_delay_us(15000u);               /* (Linux's mdelay(15) after its clock changes) */
    TRACE("clocks forced on: SCLK_CNTL was, now", sclk_was, radeon_pll_rd(RADEON_PLL_SCLK_CNTL));
}

static void clocks_back(void)
{
    if (!sclk_forced)
        return;
    radeon_pll_wr(RADEON_PLL_SCLK_CNTL, sclk_was);  /* (a PLL register, below 1000h: safe with the engine stuck) */
    sclk_forced = 0;
    sys_delay_us(15000u);
}

static int engine_idle_wait(uint32_t timeout_us)
{
    uint32_t t0 = sys_time_us();
    while (!radeon_idle())
        if (sys_time_us() - t0 > timeout_us)
            return -1;
    return 0;
}

/* The AIC GART's range in the chip's address space as the BIOS left its memory map: above the frame buffer's
 * (MC_FB_LOCATION's top) and above an AGP range the BIOS set (MC_AGP_LOCATION, where its base isn't past its top),
 * on a 4 MB boundary, so no memory controller register is written. The RV280's BIOS leaves 1fff0000 and an AGP range
 * at 20000000-27ffffff, cold or warm: the range at 28000000. Moving MC_FB_LOCATION's top while the display ran (X.org's
 * way, mc_make_room) failed after a cold start on the P3 and then froze it (2026-12-10); the DRM's "new memory map"
 * leaves it as it is, as the PCIe path here does. 0: no room (the frame buffer claims every address). */
static uint32_t aic_range_above(void)
{
    const uint32_t fbl = radeon_rd(RADEON_MC_FB_LOCATION), agl = radeon_rd(RADEON_MC_AGP_LOCATION);
    uint32_t top = (fbl & 0xFFFF0000u) | 0xFFFFu, at;
    const uint32_t ab = (agl & 0xFFFFu) << 16, atop = (agl & 0xFFFF0000u) | 0xFFFFu;
    if ((fbl & 0xFFFF0000u) == 0xFFFF0000u)
        return 0;
    if (ab <= atop && atop > top && ab <= top + 1u + GART_BYTES + (4u << 20))
        top = atop;                             /* (an AGP range right above it: the GART's above that) */
    at = (top + 1u + 0x3FFFFFu) & ~0x3FFFFFu;
    if (at < top || at > 0xFFFFFFFFu - GART_BYTES)
        return 0;
    if (ab <= atop && at <= atop && at + GART_BYTES - 1u >= ab)
        return 0;                               /* (it would overlap the AGP range: the old way) */
    TRACE("gart: above the BIOS's map, MC_FB_LOCATION, MC_AGP_LOCATION", fbl, agl);
    return at;
}

/* Room in the chip's address space above the frame buffer for the GART's range: the BIOS leaves MC_FB_LOCATION
 * ffff0000, the frame buffer claiming every address. Its top is lowered to the megabyte below gart_start, X.org's
 * way: only when it must change, with the engine idle, the display's memory requests stopped and the memory
 * controller idle, then the engine reset; the display's registers put back. 0, or -1 with nothing written. */
static int mc_make_room(uint32_t gart_start)
{
    uint32_t have = radeon_rd(RADEON_MC_FB_LOCATION), want, ext, gen, t0;
    if (((have >> 16) << 16 | 0xFFFFu) < gart_start)
        return 0;                               /* (the frame buffer already ends below it) */
    want = ((gart_start - 1u) & 0xFFFF0000u) | (radeon.fb_location >> 16);
    TRACE("mc: MC_FB_LOCATION have, want", have, want);
    if (engine_idle_wait(500000u) != 0)
        return -1;
    ext = radeon_rd(RADEON_CRTC_EXT_CNTL);
    gen = radeon_rd(RADEON_CRTC_GEN_CNTL);
    radeon_wr(RADEON_CRTC_EXT_CNTL, ext | RADEON_CRTC_DISPLAY_DIS);
    radeon_vsync_wait(50000u);
    radeon_wr(RADEON_CRTC_GEN_CNTL, (gen & ~(RADEON_CRTC_CUR_EN | RADEON_CRTC_ICON_EN)) | RADEON_CRTC_DISP_REQ_EN_B |
                                    RADEON_CRTC_EXT_DISP_EN);
    sys_delay_us(100000u);
    t0 = sys_time_us();
    while (!(radeon_rd(RADEON_MC_STATUS) & RADEON_MC_IDLE))
        if (sys_time_us() - t0 > 1000000u) {
            radeon_wr(RADEON_CRTC_GEN_CNTL, gen);
            radeon_wr(RADEON_CRTC_EXT_CNTL, ext);
            return -1;
        }
    TRACE("mc: display requests off, MC_STATUS", radeon_rd(RADEON_MC_STATUS), 0);
    radeon_wr(RADEON_MC_FB_LOCATION, want);
    (void)radeon_rd(RADEON_MC_FB_LOCATION);
    TRACE("mc: written, reads", radeon_rd(RADEON_MC_FB_LOCATION), 0);
    radeon_engine_reset();
    radeon_wr(RADEON_CRTC_GEN_CNTL, gen);
    radeon_wr(RADEON_CRTC_EXT_CNTL, ext);
    return 0;
}

/* (VDS: the block locked where VDS is present, each page's physical address for the GART and the table: a GLOS native
 * machine's frames or EMM386's pages aren't where their linear addresses say. In as few locks as VDS allows
 * (vds_lock_map: at once, by scatter/gather, by runs, a page each), as a GLOS machine has 32 in all: a lock a page took
 * 82 for the 64 KB ring and the 256 KB vertex area, and the ring was refused there (t42pro's RV350, 2026-12-16).
 * Without VDS the linear address itself. Unlocked at the release, after the chip has stopped fetching: mga/vds.h) */
#define CP_LOCKS ((GART_BYTES / 4096u) + 8u)
static vds_lock_t blk_lock[CP_LOCKS];
static uint32_t blk_phys[CP_LOCKS], blk_base;
static int blk_locks, blk_how, blk_pages;     /* (VDS's locks held, vds_lock_map's way; the block's pages) */
static uint32_t varea_asked;            /* (the vertex area radeon_cp_init was asked for, for radeon_cp_say_dma) */

static uint32_t phys_of(uint32_t lin) { return blk_phys[(lin - blk_base) >> 12] + ((lin - blk_base) & 4095u); }

/* ---- AGP (cold: none of it on a drawing path) ------------------------------------------------------------------ */

static MGA_COLD_ONCE const char *agp_name(int agp) { return agp == RADEON_AGP_DIRECT ? MGA_COLD_STR("direct") : MGA_COLD_STR("gart"); }

/* Refused: why, said once as a DGL-WARN line (the caller then starts the ring the AIC's way) */
static MGA_COLD_ONCE int agp_fail(int agp, const char *why)
{
    RADEON_SAY(MGA_COLD_STR("DGL-WARN DGL-RADEON agp (%s) not used: %s; the AIC's GART over PCI instead"), agp_name(agp),
               why);
    return -1;
}

/* The block's bytes: as before (a page to align the table on), or for AGP whole 64 KB units from a 64 KB boundary, so
 * that GLOS's DRAW CACHE can make it write-combining (fixed MTRR units in the system VM, the PAT in a machine) without
 * sharing a unit with anything else */
static uint32_t block_bytes(uint32_t bytes, uint32_t vbytes, int agp)
{
    const uint32_t need = 4096u + bytes + 4096u + vbytes;
    return agp ? ((need + 0xFFFFu) & ~0xFFFFu) + 0x10000u : need + 4096u;
}

/* The block write-combining, whole units from tbl (AGP reads don't snoop the CPU's caches: the 855PM's datasheet, 1.6).
 * Before VDS locks it (GLOS's order: its fixed-range way may swap the frames). 0, or -1 said. */
static MGA_COLD_ONCE int wc_on(int agp, uint32_t tbl, uint32_t bytes)
{
    const uint32_t span = (bytes + 0xFFFFu) & ~0xFFFFu;
    if (sys_cache_wc(tbl, span) != 0) {
        RADEON_SAY(MGA_COLD_STR("DGL-WARN DGL-RADEON agp (%s) not used: the block not write-combining (GLOS's DRAW CACHE: "
                                "%d, -1 no GLOS): AGP reads don't snoop the CPU's caches; the AIC's GART over PCI "
                                "instead"), agp_name(agp), sys_cache_wc_err);
        return -1;
    }
    wc_lin = tbl, wc_bytes = span;
    TRACE(MGA_COLD_STR("agp: the block write-combining from, bytes"), tbl, span);
    return 0;
}

static MGA_COLD_ONCE void wc_back(void)       /* (after VDS's locks are given back; then DOS frees it) */
{
    if (!wc_bytes)
        return;
    if (sys_cache_type(wc_lin, wc_bytes, 6u) != 0)
        RADEON_SAY(MGA_COLD_STR("DGL-WARN DGL-RADEON agp: the block's write-combining not given back (GLOS %d)"),
                   sys_cache_wc_err);
    wc_lin = wc_bytes = 0;
}

/* The bridge's part and the chip's AGP registers: the mode both ends have (agp_choose), then the GART (its aperture
 * 4 MB, the table the block's first page, already in memory) or the direct check (the pages from the ring on one run,
 * below the bridge's top of memory), AGP on (the bridge, then the card), and the chip's AGP range at gart in its own
 * address space: AGP_BASE the aperture's bus address (GART), or the ring's own 4 MB boundary (direct, an 8 MB range);
 * the AIC's translation off. *rb_chip and *va_chip where the chip then sees the ring and the vertex area. The AIC's
 * registers and MC_AGP_LOCATION are saved by the caller and put back by release(). 0, or -1 said with the bridge
 * as found. */
static MGA_COLD_ONCE int agp_start(int agp, uint32_t gart, uint32_t bytes, uint32_t tbl_phys, uint32_t *rb_chip,
                              uint32_t *va_chip)
{
    const char *why = NULL;
    uint32_t cstat, cid, csub;
    if (agp_begin(&agp_st, radeon.bus, radeon.dev, 0, &why) != 0)
        return agp_fail(agp, why);
    cstat = mga_pci_read32(radeon.bus, radeon.dev, 0, agp_st.ccap + 4);
    cid = mga_pci_read32(radeon.bus, radeon.dev, 0, 0);
    csub = mga_pci_read32(radeon.bus, radeon.dev, 0, 0x2C);
    agp_choose(&agp_st.b, cstat, cid, csub, radeon_cp_agp_rate, radeon_cp_agp_sba, &agp_md);
    TRACE(MGA_COLD_STR("agp: the bridge's id, status"), agp_st.b.id, agp_st.b.status);
    TRACE(MGA_COLD_STR("agp: the card's status, the rate (the quirk's << 8)"), cstat, (uint32_t)agp_md.rate | (uint32_t)agp_md.quirk << 8);
    if (agp_md.why)
        return agp_fail(agp, agp_md.why);
    agp_range = agp == RADEON_AGP_DIRECT ? 2u * AGP_APERTURE_BYTES : AGP_APERTURE_BYTES;
    if (gart > 0xFFFFFFFFu - agp_range + 1u)
        return agp_fail(agp, MGA_COLD_STR("no room for the AGP range in the chip's address space"));
    if (agp == RADEON_AGP_GART) {
        if (agp_gart_on(&agp_st, tbl_phys, &why) != 0)
            return agp_fail(agp, why);
        agp_bus_base = agp_st.aperture;
        *rb_chip = gart, *va_chip = gart + bytes;       /* (the table: the ring's pages, then the area's) */
    } else {
        if (agp_direct_ok(&agp_st.b, blk_phys + 1, blk_pages - 1, &why) != 0)
            return agp_fail(agp, why);
        agp_st.direct = 1;                              /* (agp_off clears the OOGF its cycles set) */
        agp_bus_base = blk_phys[1] & ~(AGP_APERTURE_BYTES - 1u);
        *rb_chip = gart + (blk_phys[1] - agp_bus_base);
        *va_chip = *rb_chip + bytes + 4096u;            /* (past the spare page, as the block lies) */
    }
    TRACE(MGA_COLD_STR("agp: the bus base, the table (physical)"), agp_bus_base, tbl_phys);
    if (agp_on(&agp_st, &agp_md, &why) != 0) {
        agp_gart_off(&agp_st);
        RADEON_SAY(MGA_COLD_STR("DGL-RADEON agp commands: written %08lx/%08lx, read back %08lx/%08lx, found %08lx/%08lx "
                                "(the bridge's, the card's)"), (unsigned long)agp_md.bridge_cmd,
                   (unsigned long)agp_md.card_cmd, (unsigned long)agp_st.bridge_cmd_read,
                   (unsigned long)agp_st.card_cmd_read, (unsigned long)agp_st.bridge_cmd0, (unsigned long)agp_st.card_cmd0);
        return agp_fail(agp, why);
    }
    agp_gart_flush(&agp_st);
    TRACE(MGA_COLD_STR("agp: on, the bridge's command, the card's"), agp_md.bridge_cmd, agp_md.card_cmd);
    agp_base0 = radeon_rd(RADEON_AGP_BASE);
    agp_base2_0 = radeon_rd(RADEON_AGP_BASE_2);
    radeon_wr(RADEON_AIC_CNTL, saved_aic & ~RADEON_PCIGART_TRANSLATE_EN);
    radeon_wr(RADEON_AGP_BASE, agp_bus_base);
    radeon_wr(RADEON_AGP_BASE_2, 0);
    radeon_wr(RADEON_MC_AGP_LOCATION, ((gart + agp_range - 1u) & 0xFFFF0000u) | (gart >> 16));
    TRACE(MGA_COLD_STR("agp: MC_AGP_LOCATION, AGP_BASE"), radeon_rd(RADEON_MC_AGP_LOCATION), radeon_rd(RADEON_AGP_BASE));
    radeon_cp_agp = agp;
    radeon_cp_agp_rate_on = agp_md.rate;
    return 0;
}

/* The chip's AGP registers as found, then the card's AGP command and the bridge's, then the bridge's GART: the chip
 * stopped first (release()'s callers) */
static MGA_COLD_ONCE void agp_stop(void)
{
    if (!radeon_cp_agp)
        return;
    radeon_wr(RADEON_AGP_BASE, agp_base0);
    radeon_wr(RADEON_AGP_BASE_2, agp_base2_0);
    agp_off(&agp_st);
    agp_gart_off(&agp_st);
    radeon_cp_agp = 0;
}

/* Said with the open's DMA lines (radeon_cp_say_dma): the way, the rate, the bridge, the aperture or the bus base */
static MGA_COLD_ONCE void agp_say(void)
{
    RADEON_SAY(MGA_COLD_STR("DGL-RADEON agp %s %dx%s bridge %04lx:%04lx (%s) aperture 0x%08lx-0x%08lx (found %lu KB at "
                            "0x%08lx) bus base 0x%08lx commands %08lx/%08lx quirk %dx"),
               agp_name(radeon_cp_agp), radeon_cp_agp_rate_on, agp_md.sba ? MGA_COLD_STR(" sideband") : MGA_COLD_STR(""),
               (unsigned long)(agp_st.b.id & 0xFFFFu), (unsigned long)(agp_st.b.id >> 16),
               agp_st.b.name ? agp_st.b.name : MGA_COLD_STR("unknown"), (unsigned long)agp_st.aperture,
               (unsigned long)(agp_st.aperture ? agp_st.aperture + AGP_APERTURE_BYTES - 1u : 0u),
               (unsigned long)(agp_st.b.aperture_bytes / 1024u), (unsigned long)agp_st.b.aperture,
               (unsigned long)agp_bus_base, (unsigned long)agp_md.bridge_cmd, (unsigned long)agp_md.card_cmd,
               agp_md.quirk);
}

/* A first fetch by AGP that never came: said with the bridge's error status (OOGF, IAAF, ITTEF: mga/agp.h) */
static MGA_COLD_ONCE void agp_first_fetch_failed(void)
{
    uint32_t e = agp_st.b.gart == AGP_GART_I8XX ? mga_pci_read32(0, 0, 0, 0xC8) & 0xFFFFu : 0u;
    if (radeon_log)
        radeon_log(MGA_COLD_STR("DGL-WARN DGL-RADEON agp (%s) not used: the first fetch didn't arrive in 50 ms at %dx "
                                "(CP_RB_RPTR %08lx, RBBM_STATUS %08lx, the bridge's ERRSTS %04lx); the AIC's GART over "
                                "PCI instead"), agp_name(radeon_cp_agp), radeon_cp_agp_rate_on,
                   (unsigned long)radeon_rd(RADEON_CP_RB_RPTR), (unsigned long)radeon_rd(RADEON_RBBM_STATUS),
                   (unsigned long)e);
}

/* A stuck engine's abandon (radeon_cp_abandon): the block kept, so AGP and the GART are left as they are (a fetch in
 * flight with AGP off may hang the bus); GLOS puts the AGP command back at the session's end */
static MGA_COLD_ONCE void agp_left(void)
{
    RADEON_SAY(MGA_COLD_STR("DGL-WARN DGL-RADEON agp left on: the engine stayed stuck (the block, its GART entries and "
                            "its write-combining kept)"));
    radeon_cp_agp = 0;
    wc_lin = wc_bytes = 0;
}

static void release(void)
{
    if (!block)
        return;
    if (pcie_gart) {
        pcie_wr(RADEON_PCIE_TX_GART_CNTL, saved_pcie_cntl & ~RADEON_PCIE_TX_GART_EN);
        if (!(radeon.flags & RADEON_R500))
            radeon_wr(RADEON_MC_AGP_LOCATION, saved_agp_loc);
    } else {
        radeon_wr(RADEON_AIC_CNTL, saved_aic & ~RADEON_PCIGART_TRANSLATE_EN);  /* (off, as the PCIe GART's above:
                                                   its table is the block's, freed below; found on, it was a dead
                                                   program's, whose AIC_PT_BASE this ring's replaced) */
        radeon_wr(RADEON_BUS_CNTL, saved_bus);
        if (aic_r300)
            radeon_wr(RADEON_MC_AGP_LOCATION, saved_agp_loc_aic);
    }
    if (radeon_cp_agp)
        agp_stop();                             /* (AGP off and the bridge's GART as found: docs/radeon.md) */
    vds_unlock_pages(blk_lock, blk_locks);     /* (the chip's fetching over: the GART off above) */
    blk_locks = 0;
    if (wc_bytes)
        wc_back();
    sys_dos_free(block);
    block = NULL;
    radeon_cp_varea = NULL;
    radeon_cp_varea_gart = radeon_cp_varea_bytes = 0;
}

static void stop_now(void)
{
    radeon_wr(RADEON_CP_CSQ_CNTL, RADEON_CSQ_PRIDIS_INDDIS);
    running = 0;
    ring = NULL;
    radeon_engine_reset();
    clocks_back();
    release();
}

/* ---- A ring turned off under DOS-GL (cold: only where a wait has already run out) ---------------------------------
 * GLOS's first radeonhal kernel (t42pro's RV350, 2026-12-18) settled the card at a machine's switch away, and its
 * settle quiets an idle engine's command processor (rg/settle.c's radeon_quiet: CP_CSQ_CNTL's mode 0, SCRATCH_UMSK 0,
 * RB_NO_UPDATE). Back in the machine DOS-GL's close waited a second for a read index that never moved, took the engine
 * for stuck, recovered it into "dead" and wrote the card-dead marker: GLOS then refused the card, sound as it was, until
 * a restart. So a wait for the ring that runs out first reads CP_CSQ_CNTL (below 1000h: it answers whatever the engine
 * does). Its mode is DOS-GL's own CSQ_PRIBM_INDBM while its ring runs (t42pro reads 40000000); any other mode means
 * nothing fetches the ring: lost, not stuck. Then: said once; the write index put back to the read index (nothing
 * pending in a queue nobody fetches); the engine judged by RBBM_STATUS alone (radeon_idle), 100 ms given to what its
 * FIFO holds. Busy: 0, the caller's recovery as before (a stuck engine keeps the marker). Idle: the ring held (room
 * refuses: nothing more queued, nothing by register writes either, which with state that the lost ring held would
 * draw wrong or hang the 3D engine) and radeon_cp_lost, radeon_cp_stuck and radeon_stalled set for the drawing layer,
 * whose next check of those calls radeon_cp_lost_stop and sends its state and textures again by register writes. */
int radeon_cp_lost MGA_COLD_BSS;
int radeon_cp_renewed MGA_COLD_BSS;     /* (radeon.h: a GLOS window's ring made new; radeon_glwin.c sets it) */
static int lost_said MGA_COLD_BSS, lost_busy MGA_COLD_BSS;

static MGA_COLD int cp_lost(void)
{
    uint32_t csq, rp, st, t0;
    if (!running || radeon_cp_lost || lost_busy)
        return radeon_cp_lost;
    csq = radeon_rd(RADEON_CP_CSQ_CNTL);
    if ((csq & RADEON_CSQ_MODE_MASK) == RADEON_CSQ_PRIBM_INDBM)
        return 0;                               /* (its own mode: the engine stuck, as before) */
    rp = radeon_rd(RADEON_CP_RB_RPTR) & ring_mask;
    st = radeon_rd(RADEON_RBBM_STATUS);
    if (!lost_said++)
        RADEON_SAY(MGA_COLD_STR("DGL-WARN DGL-RADEON the command processor was turned off under DOS-GL (by GLOS's settle "
                                "or another program): its ring lost"));
    RADEON_SAY(MGA_COLD_STR("DGL-RADEON ring lost: CP_CSQ_CNTL %08lx CP_RB_RPTR %08lx write index %08lx (%lu dwords "
                            "never fetched) RBBM_STATUS %08lx"), (unsigned long)csq, (unsigned long)rp,
               (unsigned long)wptr, (unsigned long)((wptr - rp) & ring_mask), (unsigned long)st);
    radeon_wr(RADEON_CP_RB_WPTR, rp);
    wptr = wptr_given = rptr_seen = rp;
    t0 = sys_time_us();
    while (!radeon_idle() && sys_time_us() - t0 < 100000u)
        ;
    st = radeon_rd(RADEON_RBBM_STATUS);
    if (!radeon_idle()) {
        lost_busy = 1;
        RADEON_SAY(MGA_COLD_STR("DGL-RADEON ring lost and the engine busy (RBBM_STATUS %08lx): stuck, the recovery as "
                                "before"), (unsigned long)st);
        return 0;
    }
    radeon_cp_lost = radeon_cp_stuck = radeon_stalled = 1;
    RADEON_SAY(MGA_COLD_STR("DGL-RADEON ring lost, the engine idle (RBBM_STATUS %08lx): no recovery, nothing marked; "
                            "register writes from the drawing layer's next check"), (unsigned long)st);
    return 1;
}

/* The drawing layer's answer to radeon_cp_lost (its check of radeon_stalled or radeon_cp_stuck found it): the ring
 * stopped as at a close (stop_now: the brief reset every stop has, the GART, bus mastering and AGP as found, the block
 * freed), no recovery, the three flags cleared. Drawing goes by register writes from here; the layer sends its state
 * and its textures again (what the lost ring held never reached the chip). Nothing when no ring was lost. */
MGA_COLD void radeon_cp_lost_stop(void)
{
    if (!radeon_cp_lost)
        return;
    if (running)
        stop_now();
    radeon_cp_lost = radeon_cp_stuck = radeon_stalled = 0;
}

static int cp_start(const uint32_t *pairs, uint32_t bytes, int agp);

/* AGP when asked (radeon_cp_agp_want; any refusal said, everything put back), else (and then) the chip's own GART. */
int radeon_cp_init(const uint32_t *pairs, uint32_t bytes)
{
    if (radeon_cp_agp_want && cp_start(pairs, bytes, radeon_cp_agp_want) == 0)
        return 0;
    return cp_start(pairs, bytes, RADEON_AGP_OFF);
}

/* The block in conventional memory: a page of table (4 KB aligned), the ring, a spare page (given as the read
 * index's address, though the chip is told not to write it). agp (RADEON_AGP_*): the ring fetched by AGP, the block
 * write-combining from a 64 KB boundary, the table the host bridge's GART's (RADEON_AGP_GART). */
static int cp_start(const uint32_t *pairs, uint32_t bytes, int agp)
{
    int i, l2qw = 0, pages, tries;
    uint16_t seg;
    uint32_t lin, tbl, rb, spare, t0, gart, rp, va, vbytes = radeon_cp_varea_want & ~4095u, rb_chip, va_chip;
    volatile uint32_t *t;
    uint8_t *blk;
    uint32_t tbl_off = 0;
    radeon_cp_stuck = 0;
    lost_busy = 0;
    if (!radeon.mmio || (bytes & (bytes - 1)) || bytes < 4096u || bytes > (1u << 18))
        return -1;
    if (running)
        radeon_cp_stop();
    r300 = (radeon.flags & RADEON_R300) != 0;
    pcie_gart = r300 && (radeon.flags & RADEON_PCIE);
    aic_r300 = r300 && !pcie_gart;
    if (agp && !aic_r300)
        return agp_fail(agp, MGA_COLD_STR("AGP is the R300 family's AGP chips' (the RV350s) only"));
    if (pcie_gart) {
        /* (the GART's range at the frame buffer's range's end, on a 4 MB boundary: bench F's 0x20000000) */
        /* (the R500's through MC_IND, index 4: the legacy 0x148 reads 0 there; R5-2) */
        uint32_t fbl = (radeon.flags & RADEON_R500) ? radeon_mc_rd(0x04) : radeon_rd(RADEON_MC_FB_LOCATION);
        gart = (((fbl & 0xFFFF0000u) + 0x10000u) + 0x3FFFFFu) & ~0x3FFFFFu;
        tbl_off = RADEON_GART_TABLE_OFF(radeon.vram_bytes);     /* (the table near the aperture's top: radeon.h) */
        if (!gart || !radeon.fb || radeon.vram_bytes < (1u << 20))
            return -1;
    } else {
        gart = aic_range_above();
        if (!gart && agp)
            return agp_fail(agp, MGA_COLD_STR("no room above the frame buffer in the chip's address space"));
        if (!gart) {                            /* (the frame buffer claims every address, the 7000's BIOS: X.org's
                                                 * live move of its top, the old way, as the one way left) */
            gart = radeon.fb_location + radeon_rd(RADEON_CONFIG_APER_SIZE);
            if (!gart || (gart & 0xFFFFu))
                return -1;
            if (mc_make_room(gart) != 0)
                return -1;
        }
    }
    radeon_engine_reset();
    if (engine_idle_wait(500000u) != 0)
        return -1;
    if (vbytes > (1u << 20) || bytes + vbytes > GART_BYTES)
        vbytes = 0;
    varea_asked = vbytes;
    for (tries = 0;; tries++) {
        /* (the vertex area after the spare page; without it when DOS hasn't the room) */
        blk = (uint8_t *)sys_dos_alloc(block_bytes(bytes, vbytes, agp), &seg);
        while (!blk && vbytes > 65536u) {       /* (less, while DOS hasn't the room: down to 64 KB) */
            vbytes = (vbytes / 2u) & ~4095u;
            blk = (uint8_t *)sys_dos_alloc(block_bytes(bytes, vbytes, agp), &seg);
        }
        if (!blk && vbytes) {
            vbytes = 0;
            blk = (uint8_t *)sys_dos_alloc(block_bytes(bytes, 0, agp), &seg);
        }
        if (!blk)
            return agp ? agp_fail(agp, MGA_COLD_STR("DOS hasn't the room for the block in whole 64 KB units")) : -1;
        lin = (uint32_t)seg << 4;
        tbl = agp ? (lin + 0xFFFFu) & ~0xFFFFu : (lin + 4095u) & ~4095u;
        rb = tbl + 4096u;
        spare = rb + bytes;
        va = spare + 4096u;
        blk_base = tbl;
        blk_pages = (int)((va + vbytes - tbl) / 4096u);
        if (agp && wc_on(agp, tbl, va + vbytes - tbl) != 0) {
            sys_dos_free(blk);
            return -1;
        }
        blk_locks = vds_lock_map(tbl, va + vbytes - tbl, blk_lock, blk_phys, (int)CP_LOCKS, &blk_how);
        if (blk_locks >= 0)
            break;
        blk_locks = 0;
        if (wc_bytes)
            wc_back();
        sys_dos_free(blk);
        TRACE("VDS refused the ring's pages", tbl, va + vbytes - tbl);
        if (!vbytes)
            return -1;                          /* (register writes, as without a ring) */
        vbytes = tries ? 0u : (vbytes / 2u) & ~4095u;  /* (the vertex area halved, then none: the ring before it) */
    }
    block = blk;
    TRACE("VDS: the block's locks, the way (0 no VDS, 1 at once, 2 scatter/gather, 3 runs, 4 pages)", (uint32_t)blk_locks,
          (uint32_t)blk_how);
    t = pcie_gart ? (volatile uint32_t *)(radeon.fb + tbl_off) : (volatile uint32_t *)(blk + (tbl - lin));
#if defined(RADEON_FREEZE_PROBE)
    probe_tbl = t, probe_ring_pages = (int)(bytes / 4096u), probe_va_pages = (int)(vbytes / 4096u);
#endif
    pages = (int)(bytes / 4096u);
    for (i = 0; i < 1024; i++) {                /* (the ring, the vertex area after it; entries past both: the ring's
                                                 * first page, never anything else's) */
        uint32_t pg = i < pages ? rb + (uint32_t)i * 4096u
                    : i < pages + (int)(vbytes / 4096u) ? va + (uint32_t)(i - pages) * 4096u : rb;
        pg = phys_of(pg);
        t[i] = pcie_gart ? (pg >> 8) | 0xCu : agp == RADEON_AGP_GART ? agp_gatt_entry(pg) : pg;
    }
    rb_chip = gart, va_chip = gart + bytes;     /* (the ring at the range's start: the table's entry 0) */
    if (!pairs)
        pairs = (radeon.flags & RADEON_R500) ? radeon_cp_microcode_r520
              : (radeon.flags & RADEON_R420) ? radeon_cp_microcode_r420 : r300 ? radeon_cp_microcode_r300
              : (radeon.flags & RADEON_R200) ? radeon_cp_microcode_r200 : radeon_cp_microcode;
    clocks_on();
    TRACE("microcode: table, ring (physical)", phys_of(tbl), phys_of(rb));
    radeon_wr(RADEON_CP_ME_RAM_ADDR, 0);
    for (i = 0; i < 256; i++) {
        radeon_wr(RADEON_CP_ME_RAM_DATAH, pairs[i * 2 + 1]);
        radeon_wr(RADEON_CP_ME_RAM_DATAL, pairs[i * 2]);
    }
    while ((8u << l2qw) < bytes)
        l2qw++;
    ring = (volatile uint32_t *)(blk + (rb - lin));
    ring_dw = bytes / 4u, ring_mask = ring_dw - 1u;
    for (i = 0; i < (int)ring_dw; i++)
        ring[i] = RADEON_CP_PACKET2;
    if (pcie_gart) {
        uint32_t cmd = radeon_pci_bus_master();
        /* (the R500: MC_AGP_LOCATION is MC_IND's index 5, left as the BIOS set it (athlon64: 0, the range at 0-64 KB,
           clear of the frame buffer's at C0000000 and the GART's after it): Linux and X.org change it only with the
           display stopped. The R300s' own register as before.) */
        saved_agp_loc = (radeon.flags & RADEON_R500) ? radeon_mc_rd(0x05) : radeon_rd(RADEON_MC_AGP_LOCATION);
        saved_pcie_cntl = pcie_rd(RADEON_PCIE_TX_GART_CNTL);
        TRACE("gart: PCI command, PCIE_TX_GART_CNTL", cmd, saved_pcie_cntl);
        TRACE("gart: MC_FB_LOCATION, MC_AGP_LOCATION", radeon_rd(RADEON_MC_FB_LOCATION), saved_agp_loc);
        TRACE("gart: range start, table (chip address)", gart, radeon.fb_location + tbl_off);
        if (!(radeon.flags & RADEON_R500))
            radeon_wr(RADEON_MC_AGP_LOCATION, 0xFFFFFFC0u);
        pcie_wr(RADEON_PCIE_TX_GART_CNTL, RADEON_PCIE_TX_GART_UNMAPPED_ACCESS_DISCARD);
        pcie_wr(RADEON_PCIE_TX_GART_START_LO, gart);
        pcie_wr(RADEON_PCIE_TX_GART_END_LO, (gart + GART_BYTES - 1u) & ~4095u);
        pcie_wr(RADEON_PCIE_TX_GART_START_HI, 0);
        pcie_wr(RADEON_PCIE_TX_GART_END_HI, 0);
        pcie_wr(RADEON_PCIE_TX_GART_BASE, radeon.fb_location + tbl_off);
        pcie_wr(RADEON_PCIE_TX_DISCARD_RD_ADDR_LO, radeon.fb_location);
        pcie_wr(RADEON_PCIE_TX_DISCARD_RD_ADDR_HI, 0);
        pcie_wr(RADEON_PCIE_TX_GART_ERROR, 0);
        pcie_wr(RADEON_PCIE_TX_GART_CNTL, pcie_rd(RADEON_PCIE_TX_GART_CNTL) | RADEON_PCIE_TX_GART_EN |
                                              RADEON_PCIE_TX_GART_UNMAPPED_ACCESS_DISCARD);
        pcie_tlb_flush();
        TRACE("gart: on, PCIE_TX_GART_CNTL, GART_ERROR", pcie_rd(RADEON_PCIE_TX_GART_CNTL),
              pcie_rd(RADEON_PCIE_TX_GART_ERROR));
    } else if (agp) {                   /* (AGP: the AIC's translation off, AGP_BASE and the chip's AGP range: agp_start) */
        saved_aic = radeon_rd(RADEON_AIC_CNTL);
        saved_bus = radeon_rd(RADEON_BUS_CNTL);
        saved_agp_loc_aic = radeon_rd(RADEON_MC_AGP_LOCATION);
        cp_wc_drain();                  /* (the table and the ring's no-ops in memory before the bridge reads either) */
        if (agp_start(agp, gart, bytes, phys_of(tbl), &rb_chip, &va_chip) != 0) {
            ring = NULL;
            clocks_back();
            release();                  /* (the AIC's registers and MC_AGP_LOCATION as found; the block given back) */
            return -1;
        }
    } else {
        saved_aic = radeon_rd(RADEON_AIC_CNTL);
        saved_bus = radeon_rd(RADEON_BUS_CNTL);
        TRACE("gart: AIC_CNTL, range start", saved_aic, gart);
        if (aic_r300) {                 /* (the DRM's for an AGP R300 in PCI mode: the AGP aperture off, radeon_cp.c) */
            saved_agp_loc_aic = radeon_rd(RADEON_MC_AGP_LOCATION);
            TRACE("gart: an AGP R300's MC_AGP_LOCATION was", saved_agp_loc_aic, 0);
            radeon_wr(RADEON_MC_AGP_LOCATION, 0xFFFFFFC0u);
        }
        radeon_wr(RADEON_AIC_PT_BASE, phys_of(tbl));
        radeon_wr(RADEON_AIC_LO_ADDR, gart);
        radeon_wr(RADEON_AIC_HI_ADDR, gart + GART_BYTES - 1u);
        radeon_wr(RADEON_AIC_CNTL, saved_aic | RADEON_PCIGART_TRANSLATE_EN);
    }
    TRACE("ring: CP_RB_RPTR, CP_RB_CNTL before", radeon_rd(RADEON_CP_RB_RPTR), radeon_rd(RADEON_CP_RB_CNTL));
    radeon_wr(RADEON_CP_RB_BASE, rb_chip);
    radeon_wr(RADEON_CP_RB_WPTR_DELAY, 0);
    rp = radeon_rd(RADEON_CP_RB_RPTR) & ring_mask;
    radeon_wr(RADEON_CP_RB_WPTR, rp);
    wptr = wptr_given = rptr_seen = rp;
    /* (never written, RB_NO_UPDATE and SCRATCH_UMSK 0; on the R300 given as GART addresses, inside its range) */
    radeon_wr(RADEON_CP_RB_RPTR_ADDR, pcie_gart ? gart + bytes : phys_of(spare));
    radeon_wr(RADEON_CP_RB_CNTL, RADEON_RB_NO_UPDATE | 1u << 18 | 9u << 8 | (uint32_t)l2qw);
    radeon_wr(RADEON_SCRATCH_ADDR, pcie_gart ? gart + bytes + 32u : phys_of(spare) + 32u);
    radeon_wr(RADEON_SCRATCH_UMSK, 0);
    radeon_wr(RADEON_GUI_SCRATCH_REG1, 0);      /* (the fences count from 0) */
    fence_seq = 0;
    if (!pcie_gart)
        radeon_wr(RADEON_BUS_CNTL, saved_bus & ~RADEON_BUS_MASTER_DIS);
    if (engine_idle_wait(500000u) != 0) {
        ring = NULL;
        release();
        return -1;
    }
    radeon_wr(RADEON_ISYNC_CNTL, RADEON_ISYNC_ANY2D_IDLE3D | RADEON_ISYNC_ANY3D_IDLE2D | RADEON_ISYNC_WAIT_IDLEGUI |
                                 RADEON_ISYNC_CPSCRATCH_IDLEGUI);
    TRACE("start: RBBM_STATUS, CP_CSQ_STAT", radeon_rd(RADEON_RBBM_STATUS), radeon_rd(RADEON_CP_CSQ_STAT));
    cp_wc_drain();
    radeon_wr(RADEON_CP_CSQ_CNTL, RADEON_CSQ_PRIBM_INDBM);
    running = 1;
    radeon_cp_gart_start = gart;
    radeon_cp_varea = vbytes ? blk + (va - lin) : NULL;
    radeon_cp_varea_gart = vbytes ? va_chip : 0;  /* (the table's entry for its first page: pages) */
    radeon_cp_varea_bytes = vbytes;
    /* The first fetch: sixteen no-ops, the read index past them within 50 ms. */
    wptr = (wptr + 16u) & ring_mask;
    radeon_wr(RADEON_CP_RB_WPTR, wptr);
    (void)radeon_rd(RADEON_CP_RB_RPTR);
    wptr_given = wptr;
    t0 = sys_time_us();
    while ((radeon_rd(RADEON_CP_RB_RPTR) & ring_mask) != wptr)
        if (sys_time_us() - t0 > 50000u) {
            TRACE("first fetch FAILED: CP_RB_RPTR, RBBM_STATUS", radeon_rd(RADEON_CP_RB_RPTR), radeon_rd(RADEON_RBBM_STATUS));
            TRACE("first fetch FAILED: AIC_STAT, CP_CSQ_STAT", pcie_gart ? pcie_rd(RADEON_PCIE_TX_GART_ERROR)
                                                                   : radeon_rd(RADEON_AIC_STAT), radeon_rd(RADEON_CP_CSQ_STAT));
            if (radeon_cp_agp)
                agp_first_fetch_failed();
            stop_now();
            return -1;
        }
    rptr_seen = wptr;
    TRACE("first fetch done: CP_RB_RPTR, RBBM_STATUS", radeon_rd(RADEON_CP_RB_RPTR), radeon_rd(RADEON_RBBM_STATUS));
    /* (the DRM's radeon_do_cp_start: the caches purged and the engines idle before anything else) */
    radeon_cp_reg(RADEON_ISYNC_CNTL, RADEON_ISYNC_ANY2D_IDLE3D | RADEON_ISYNC_ANY3D_IDLE2D | RADEON_ISYNC_WAIT_IDLEGUI |
                                     RADEON_ISYNC_CPSCRATCH_IDLEGUI);
    return radeon_cp_idle_wait(500000u);
}

/* For a program whose memory was found changed (a NaN in a game's static array with the P3's RV280, 2026-12-10): what
 * the chip reads, or could write, in system memory. The block's parts at their linear and physical (bus) addresses
 * (each page's own from VDS: "pages" says whether they are the linear ones, one run elsewhere, or scattered) and where
 * the chip sees them; the GART's range, whose entries past the ring and the vertex area are all the ring's first page;
 * the read index's and the scratch registers' write-back addresses as the chip has them, the write-back itself off
 * (RB_NO_UPDATE, SCRATCH_UMSK 0); the memory map, the AGP aperture being the chip's one other way to memory. Three
 * lines, each within the log's 256 bytes; the registers below 1000h, read with the ring running. */
void radeon_cp_say_dma(void)
{
    uint32_t rb, va, lo, hi, fbl, agp;
    const char *pages;
    int i;
    if (!radeon_log)
        return;
    if (!running || !block) {
        radeon_log("DGL-RADEON dma none: no command processor, no system memory the card fetches");
        return;
    }
    rb = blk_base + 4096u;                      /* (radeon_cp_init's layout: the table's page, the ring, the spare page,
                                                   the vertex area) */
    va = rb + ring_dw * 4u + 4096u;
    for (i = 1; i < blk_pages && blk_phys[i] == blk_phys[0] + (uint32_t)i * 4096u; i++)
        ;
    pages = i < blk_pages ? "scattered" : blk_phys[0] == blk_base ? "lin=phys" : "one run";
    if (pcie_gart)
        radeon_log("DGL-RADEON dma 1/3 ring=lin 0x%08lx-0x%08lx phys 0x%08lx gart 0x%08lx table=vram+0x%08lx pages %s",
                   (unsigned long)rb, (unsigned long)(rb + ring_dw * 4u - 1u), (unsigned long)phys_of(rb),
                   (unsigned long)radeon_rd(RADEON_CP_RB_BASE),
                   (unsigned long)(pcie_rd(RADEON_PCIE_TX_GART_BASE) - radeon.fb_location), pages);
    else
        radeon_log("DGL-RADEON dma 1/3 ring=lin 0x%08lx-0x%08lx phys 0x%08lx gart 0x%08lx table=lin 0x%08lx phys "
                   "0x%08lx wb=lin 0x%08lx phys 0x%08lx pages %s", (unsigned long)rb,
                   (unsigned long)(rb + ring_dw * 4u - 1u), (unsigned long)phys_of(rb),
                   (unsigned long)radeon_rd(RADEON_CP_RB_BASE), (unsigned long)blk_base,
                   (unsigned long)radeon_rd(RADEON_AIC_PT_BASE), (unsigned long)(va - 4096u),
                   (unsigned long)phys_of(va - 4096u), pages);
    /* (vds: how VDS locked the block, vds_lock_map's way ("none" without VDS), in how many of its locks, first (GLOS's
     * log cuts a long line: 1/3's end and 3/3's go on t42pro); asked: the vertex area radeon_cp_init was asked for,
     * in KB, less obtained where DOS hadn't the room or VDS refused the whole: halved, then none) */
    if (radeon_cp_varea)
        radeon_log("DGL-RADEON dma 2/3 vds %s/%d varea=lin 0x%08lx-0x%08lx phys 0x%08lx gart 0x%08lx-0x%08lx asked %lu KB",
                   vds_map_name(blk_how), blk_locks, (unsigned long)va, (unsigned long)(va + radeon_cp_varea_bytes - 1u),
                   (unsigned long)phys_of(va), (unsigned long)radeon_cp_varea_gart,
                   (unsigned long)(radeon_cp_varea_gart + radeon_cp_varea_bytes - 1u), (unsigned long)(varea_asked / 1024u));
    else
        radeon_log("DGL-RADEON dma 2/3 vds %s/%d varea=none asked %lu KB", vds_map_name(blk_how), blk_locks,
                   (unsigned long)(varea_asked / 1024u));
    lo = pcie_gart ? pcie_rd(RADEON_PCIE_TX_GART_START_LO) : radeon_rd(RADEON_AIC_LO_ADDR);
    hi = pcie_gart ? pcie_rd(RADEON_PCIE_TX_GART_END_LO) | 4095u : radeon_rd(RADEON_AIC_HI_ADDR);
    fbl = (radeon.flags & RADEON_R500) ? radeon_mc_rd(0x04) : radeon_rd(RADEON_MC_FB_LOCATION);
    agp = (radeon.flags & RADEON_R500) ? radeon_mc_rd(0x05) : radeon_rd(RADEON_MC_AGP_LOCATION);
    radeon_log("DGL-RADEON dma 3/3 gart=0x%08lx-0x%08lx RB_CNTL=%08lx RPTR_ADDR=%08lx SCRATCH_ADDR=%08lx "
               "SCRATCH_UMSK=%02lx MC_FB_LOCATION=%08lx MC_AGP_LOCATION=%08lx AGP_BASE=%08lx", (unsigned long)lo,
               (unsigned long)hi, (unsigned long)radeon_rd(RADEON_CP_RB_CNTL),
               (unsigned long)radeon_rd(RADEON_CP_RB_RPTR_ADDR), (unsigned long)radeon_rd(RADEON_SCRATCH_ADDR),
               (unsigned long)radeon_rd(RADEON_SCRATCH_UMSK), (unsigned long)fbl, (unsigned long)agp,
               (unsigned long)radeon_rd(RADEON_AGP_BASE));
    if (radeon_cp_agp)
        agp_say();
}

/* (diagnostics: the ring's read and write indexes, its dwords) */
void radeon_cp_peek(uint32_t *rp, uint32_t *wp, const volatile uint32_t **base, uint32_t *dwords)
{
    *rp = ring ? radeon_rd(RADEON_CP_RB_RPTR) : 0;
    *wp = wptr;
    *base = ring;
    *dwords = ring_dw;
}

uint32_t radeon_cp_wptr(void) { return wptr; }

/* The ring's new dwords to the chip only once at least n are waiting (the CPU's path leaves it to the ring's own
 * refills, its waits and the swap; one uncached write a draw cost the engine's path in GLQuake) */
void radeon_cp_flush_some(uint32_t n)
{
    if (running && ((wptr - wptr_given) & ring_mask) >= n)
        radeon_cp_flush();
}

/* The ring's new dwords to the chip (the ring is ordinary memory: x86 keeps these stores before the uncached write
 * of the index; the read after it posts the write, as the DRM's COMMIT_RING). */
MGA_HOT void (radeon_cp_flush)(void)          /* (in parentheses: the freeze probe's build makes the name a macro) */
{
    if (!running || wptr == wptr_given)
        return;
    radeon_wr(RADEON_CP_RB_WPTR, wptr);         /* (AGP's ring write-combining: radeon_wr drains it first) */
    wptr_given = wptr;
    /* (no read after it: a posted write reaches the chip by itself, and every wait reads a register first; the
     * read the DRM's COMMIT_RING does cost ~1 us every 256 dwords, ~100 cycles a triangle on the P3) */
}

#if defined(RADEON_FREEZE_PROBE)
/* The freeze probe (a test build only: -DRADEON_FREEZE_PROBE, gl/Makefile's PROBE=1; docs/radeon.md, "The freeze
 * probe"). After every Kth write of the write index (DGL_RADEON_FREEZE=K, 1 when unset, 0 off), nothing more is written
 * for 30 ms; then RBBM_STATUS, CP_RB_RPTR and CP_CSQ_STAT are read. The ring fetched to the index given and the engine
 * still busy (GA_BUSY above all: a program paused by GLOS left the X1650 at 94000140) is a hit, said once a call site
 * and frame (at most 64 times): the status, who gave the index (radeon_cp_flush's caller, file and line), the last 48
 * dwords given with the packets in them, the dwords written and not given, the GART's entries and PCIe GART
 * registers, the frame buffer's write-combining, the last vertex pointers and draw. Then the program goes on, and the
 * first flush after it to find the engine idle says how long that took (or that it was still busy a second on). Totals
 * at the ring's stop. */
#include <stdio.h>
#include <stdlib.h>
#define PROBE_SITES 32
#define PROBE_LOGS  64
static struct { const char *file; int line; unsigned long hits, frame_said; } probe_site[PROBE_SITES];
static int probe_sites;
static long probe_k = -1;
static unsigned long probe_flushes, probe_taken, probe_busy, probe_ga, probe_fetching, probe_said, probe_frames;
static unsigned long probe_back_idle, probe_back_busy, probe_back_hit;
static int probe_back;                          /* (a hit said: waiting to see the engine idle) */
static uint32_t probe_back_t0, probe_last_given[8];
static unsigned probe_ngiven;
static struct { int n, have_draw; uint32_t esize[6], stride[6], addr[6], prim, count, vmax, maxidx; } probe_vb;

void radeon_cp_probe_frame(void) { probe_frames++; }

void radeon_probe_vbpntr(int n, const uint32_t esize[6], const uint32_t stride[6], const uint32_t addr[6])
{
    int i;
    probe_vb.n = n > 6 ? 6 : n;
    for (i = 0; i < probe_vb.n; i++)
        probe_vb.esize[i] = esize[i], probe_vb.stride[i] = stride[i], probe_vb.addr[i] = addr[i];
}

void radeon_probe_draw(uint32_t prim, uint32_t count, uint32_t vmax, uint32_t maxidx)
{
    probe_vb.have_draw = 1, probe_vb.prim = prim, probe_vb.count = count, probe_vb.vmax = vmax, probe_vb.maxidx = maxidx;
}

static const char *probe_base(const char *f)
{
    const char *b = f;
    for (; *f; f++)
        if (*f == '/' || *f == '\\')
            b = f + 1;
    return b;
}

/* (where a chip address falls: the ring or the vertex area through the GART, the rest of the GART's range (the ring's
 * first page), video memory, or nowhere mapped (UNMAPPED_ACCESS_DISCARD)) */
static const char *probe_where(uint32_t a)
{
    if (radeon_cp_gart_start && a - radeon_cp_gart_start < ring_dw * 4u)
        return "ring";
    if (radeon_cp_varea_bytes && a - radeon_cp_varea_gart < radeon_cp_varea_bytes)
        return "varea";
    if (radeon_cp_gart_start && a - radeon_cp_gart_start < GART_BYTES)
        return "gart-other";
    if (a - radeon.fb_location < radeon.vram_bytes)
        return "vram";
    return "UNMAPPED";
}

/* The packets given from the last given index at or before 48 dwords back (every given index is a packet's end) up to
 * the index given: the last ones that start in the last 48 and fit a line, in order (TORN where one runs past it) */
static void probe_packets(uint32_t given)
{
    char line[200];
    uint32_t at = given, n, h, back, pk_at[48], pk_h[48];
    unsigned i, np = 0, first;
    size_t k = 0;
    int torn = 0;
    for (i = 0; i < 8 && i < probe_ngiven; i++) {   /* (the newest given index 48 or more back, else the oldest kept) */
        at = probe_last_given[(probe_ngiven - 1u - i) & 7u];
        if (((given - at) & ring_mask) >= 48u)
            break;
    }
    while (at != given) {
        h = ring[at];
        n = (h >> 30) == 2u ? 1u : (h >> 30) == 1u ? 3u : ((h >> 16) & 0x3FFFu) + 2u;
        back = (given - at) & ring_mask;
        if (back <= 48u && np < 48u)
            pk_at[np] = back, pk_h[np] = h, np++;
        if (n > back) {
            torn = 1;
            break;
        }
        at = (at + n) & ring_mask;
    }
    first = np > 10u ? np - 10u : 0u;               /* (the last ten: 18 characters each at most) */
    line[0] = 0;
    for (i = first; i < np; i++) {
        h = pk_h[i];
        if ((h >> 30) == 0u)
            k += (size_t)snprintf(line + k, sizeof line - k, " -%lu:p0 %04lx+%lu%s", (unsigned long)pk_at[i],
                                  (unsigned long)((h & 0x7FFFu) << 2), (unsigned long)((h >> 16) & 0x3FFFu) + 1ul,
                                  (h & RADEON_CP_ONE_REG_WR) ? "1r" : "");
        else if ((h >> 30) == 3u)
            k += (size_t)snprintf(line + k, sizeof line - k, " -%lu:p3 %02lx+%lu", (unsigned long)pk_at[i],
                                  (unsigned long)((h >> 8) & 0xFFu), (unsigned long)((h >> 16) & 0x3FFFu) + 1ul);
        else
            k += (size_t)snprintf(line + k, sizeof line - k, " -%lu:p%lu", (unsigned long)pk_at[i],
                                  (unsigned long)(h >> 30));
    }
    RADEON_SAY("DGL-RADEON freeze packets (%u start in the last 48, the last %u):%s%s", np, np - first, line,
               torn ? " TORN" : "");
}

static void probe_hit(const char *file, int line, uint32_t given, uint32_t st, uint32_t csq)
{
    int i, s;
    for (s = 0; s < probe_sites; s++)
        if (probe_site[s].file == file && probe_site[s].line == line)
            break;
    if (s == probe_sites && probe_sites < PROBE_SITES)
        probe_site[probe_sites].file = file, probe_site[probe_sites].line = line, probe_sites++;
    if (s < probe_sites) {
        probe_site[s].hits++;
        if (probe_site[s].frame_said == probe_frames + 1u)
            return;                             /* (said already this frame from here) */
        probe_site[s].frame_said = probe_frames + 1u;
    }
    if (probe_said >= PROBE_LOGS)
        return;
    probe_said++;
    RADEON_SAY("DGL-RADEON freeze hit %lu at %s:%d after 30 ms (probe %lu, frame %lu): RBBM_STATUS %08lx%s CP_RB_RPTR = "
               "WPTR %lx CP_CSQ_STAT %08lx; written, not given %lu (a port's unit open: %lu)", probe_busy,
               probe_base(file), line, probe_taken, probe_frames, (unsigned long)st, (st & (1u << 26)) ? " GA_BUSY" : "",
               (unsigned long)given, (unsigned long)csq, (unsigned long)((wptr - wptr_given) & ring_mask),
               (unsigned long)((unit_state >> 8) == 0xFFFFFFu ? 0u : unit_state & 15u));
    for (i = 48; i > 0; i -= 8)
        RADEON_SAY("DGL-RADEON freeze tail -%d: %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx", i,
                   (unsigned long)ring[(given - (uint32_t)i) & ring_mask],
                   (unsigned long)ring[(given - (uint32_t)i + 1u) & ring_mask],
                   (unsigned long)ring[(given - (uint32_t)i + 2u) & ring_mask],
                   (unsigned long)ring[(given - (uint32_t)i + 3u) & ring_mask],
                   (unsigned long)ring[(given - (uint32_t)i + 4u) & ring_mask],
                   (unsigned long)ring[(given - (uint32_t)i + 5u) & ring_mask],
                   (unsigned long)ring[(given - (uint32_t)i + 6u) & ring_mask],
                   (unsigned long)ring[(given - (uint32_t)i + 7u) & ring_mask]);
    probe_packets(given);
    if (probe_tbl) {
        const int rp = (int)((given * 4u) / 4096u);
        RADEON_SAY("DGL-RADEON freeze gart: entry %d (the ring's line) %08lx, varea first %08lx last %08lx, past both "
                   "%08lx; PCIE_TX_GART_CNTL %08lx GART_ERROR %08lx; range %08lx-%08lx varea %08lx+%lx vram %08lx+%lx; "
                   "fb write-combining %d", rp, (unsigned long)probe_tbl[rp],
                   (unsigned long)(probe_va_pages ? probe_tbl[probe_ring_pages] : 0u),
                   (unsigned long)(probe_va_pages ? probe_tbl[probe_ring_pages + probe_va_pages - 1] : 0u),
                   (unsigned long)probe_tbl[(probe_ring_pages + probe_va_pages) & 1023],
                   (unsigned long)(pcie_gart ? pcie_rd(RADEON_PCIE_TX_GART_CNTL) : 0u),
                   (unsigned long)(pcie_gart ? pcie_rd(RADEON_PCIE_TX_GART_ERROR) : 0u),
                   (unsigned long)radeon_cp_gart_start, (unsigned long)(radeon_cp_gart_start + GART_BYTES - 1u),
                   (unsigned long)radeon_cp_varea_gart, (unsigned long)radeon_cp_varea_bytes,
                   (unsigned long)radeon.fb_location, (unsigned long)radeon.vram_bytes, sys_wc_state);
    }
    for (i = 0; i < probe_vb.n; i++) {
        const uint32_t top = probe_vb.vmax > probe_vb.maxidx ? probe_vb.vmax : probe_vb.maxidx;
        const uint32_t end = probe_vb.addr[i] + probe_vb.stride[i] * top + probe_vb.esize[i] - 1u;
        RADEON_SAY("DGL-RADEON freeze vbpntr %d/%d: %08lx (%s) stride %lu size %lu, vertex %lu's last byte %08lx (%s)",
                   i, probe_vb.n, (unsigned long)probe_vb.addr[i], probe_where(probe_vb.addr[i]),
                   (unsigned long)probe_vb.stride[i], (unsigned long)probe_vb.esize[i], (unsigned long)top,
                   (unsigned long)end, probe_where(end));
    }
    if (probe_vb.have_draw)
        RADEON_SAY("DGL-RADEON freeze draw: prim %lx count %lu VF_MAX_VTX_INDX %lu largest index %lu",
                   (unsigned long)probe_vb.prim, (unsigned long)probe_vb.count, (unsigned long)probe_vb.vmax,
                   (unsigned long)probe_vb.maxidx);
    probe_back = 1, probe_back_t0 = sys_time_us(), probe_back_hit = probe_busy;
}

/* (after a hit: the engine idle again, and how soon; or a second gone, still busy) */
static void probe_back_check(void)
{
    const uint32_t st = radeon_rd(RADEON_RBBM_STATUS), dt = sys_time_us() - probe_back_t0;
    if (!(st & RADEON_RBBM_ACTIVE)) {
        probe_back = 0, probe_back_idle++;
        RADEON_SAY("DGL-RADEON freeze hit %lu: the engine idle %lu ms after going on", probe_back_hit,
                   (unsigned long)(dt / 1000u));
    } else if (dt > 1000000u) {
        probe_back = 0, probe_back_busy++;
        RADEON_SAY("DGL-RADEON freeze hit %lu: the engine still busy a second after going on (RBBM_STATUS %08lx)",
                   probe_back_hit, (unsigned long)st);
    }
}

void radeon_cp_flush_at(const char *file, int line)
{
    uint32_t given, t0, st, rp, csq;
    if (probe_back && running)
        probe_back_check();
    if (!running || wptr == wptr_given)
        return;
    (radeon_cp_flush)();
    given = wptr_given;
    probe_last_given[probe_ngiven++ & 7u] = given;
    if (probe_k < 0) {
        const char *e = getenv("DGL_RADEON_FREEZE");
        probe_k = e && *e ? atol(e) : 1;
        if (probe_k < 0)
            probe_k = 0;
        RADEON_SAY("DGL-RADEON freeze probe: every %ld given write index (DGL_RADEON_FREEZE), 30 ms each", probe_k);
    }
    if (!probe_k || ++probe_flushes % (unsigned long)probe_k)
        return;
    probe_taken++;
    t0 = sys_time_us();
    while (sys_time_us() - t0 < 30000u)
        ;                                       /* (nothing written: the chip left with what it was given) */
    st = radeon_rd(RADEON_RBBM_STATUS);
    rp = radeon_rd(RADEON_CP_RB_RPTR) & ring_mask;
    csq = radeon_rd(RADEON_CP_CSQ_STAT);
    if (rp != given) {
        probe_fetching++;                       /* (still fetching after 30 ms: the totals say how often) */
        return;
    }
    rptr_seen = rp;
    if (probe_back)
        probe_back_check();                     /* (a hit before: idle now, or a second gone) */
    if (!(st & RADEON_RBBM_ACTIVE))
        return;
    probe_busy++;
    if (st & (1u << 26))
        probe_ga++;
    if (!probe_back)
        probe_hit(file, line, given, st, csq);
}

static void probe_totals(void)
{
    int s;
    if (probe_back)
        probe_back_check();
    RADEON_SAY("DGL-RADEON freeze probe totals: every %ld, %lu write indexes given, %lu probes, %lu busy after 30 ms "
               "(%lu GA_BUSY), %lu still fetching; %lu said; after them the engine idle %lu times, busy a second on %lu",
               probe_k, probe_flushes, probe_taken, probe_busy, probe_ga, probe_fetching, probe_said, probe_back_idle,
               probe_back_busy);
    for (s = 0; s < probe_sites; s++)
        RADEON_SAY("DGL-RADEON freeze probe site %s:%d: %lu hits", probe_base(probe_site[s].file), probe_site[s].line,
                   probe_site[s].hits);
}
#endif

/* Room for n dwords (and the one that keeps the write index off the read index); given up only when the read index
 * stops moving for half a second (the engine stuck: the next sync's time-out reports it). */
/* Room for n dwords: 0, or -1 when the command processor fetched nothing for half a second. Then the ring is stuck
 * (radeon_cp_stuck, radeon_stalled): nothing more is queued (writing over commands it hasn't fetched, as before,
 * left a program crawling half a second a packet: bench F's X550, 2026-11-30) and no wait again. */
int radeon_cp_stuck;
uint32_t radeon_cp_waits, radeon_cp_wait_us;

/* (the ring as last read full: its read index read again, waited for while the chip hasn't fetched enough; the time
 * counted where it did wait, DGL_STATS's measure) */
static MGA_NOINLINE int room_wait(int n)
{
    uint32_t t0 = 0, last = rptr_seen, w0 = 0;
    int spins = 0;
    while ((int)((rptr_seen - wptr - 1u) & ring_mask) < n) {
        radeon_cp_flush();
        rptr_seen = radeon_rd(RADEON_CP_RB_RPTR) & ring_mask;
        if ((int)((rptr_seen - wptr - 1u) & ring_mask) >= n)
            break;
        if (!w0) {
            w0 = sys_time_us() | 1u;
            radeon_cp_waits++;
        }
        if (rptr_seen != last) {
            last = rptr_seen, t0 = 0, spins = 0;
            continue;
        }
        if ((++spins & 255) == 0) {
            if (!t0)
                t0 = sys_time_us();
            else if (sys_time_us() - t0 > 500000u) {
                (void)cp_lost();                /* (turned off under DOS-GL, the engine idle: held, radeon_cp_lost) */
                radeon_cp_stuck = radeon_stalled = 1;
                return -1;
            }
        }
    }
    if (w0)
        radeon_cp_wait_us += sys_time_us() - w0;
    return 0;
}

static int room(int n)
{
    if (radeon_cp_stuck)
        return -1;
    if ((int)((rptr_seen - wptr - 1u) & ring_mask) >= n)
        return 0;
    return room_wait(n);
}

/* n dwords of whole packets (one or more: never part of one, cp.c's rule above). (More than half the ring is cut to
 * half, which would give the chip part of a packet: no caller comes near it, the largest being engine2d.c's R200
 * colour expansion at 4,106 dwords against the 64 KB ring's 8,192; left so to keep the drawing paths' layout.) */
void radeon_cp_out(const uint32_t *d, int n)
{
    if (!running)
        return;
    if (n > (int)ring_dw / 2)
        n = (int)ring_dw / 2;
    if (room(n) != 0)
        return;
    while (n-- > 0) {
        ring[wptr] = *d++;
        wptr = (wptr + 1u) & ring_mask;
    }
    if (((wptr - wptr_given) & ring_mask) >= COMMIT_DW)
        radeon_cp_flush();
}

/* One packet whose head (nh dwords) and data (nd) lie apart, written whole: room for all of it reserved first, then
 * the head and the data, given to the ring only once all of it is in (engine2d.c's host-data upload, whose head and
 * data went as two radeon_cp_out calls until 2026-12-19). Dropped whole when the ring can't take it (stuck). Cold:
 * once a packet, out of the drawing paths' layout. */
MGA_COLD CP_SMALL void radeon_cp_out_parts(const uint32_t *head, int nh, const uint32_t *data, int nd)
{
    uint32_t *p = radeon_cp_reserve(nh + nd);
    int i;
    if (!p)
        return;
    for (i = 0; i < nh; i++)
        p[i] = head[i];
    for (i = 0; i < nd; i++)
        p[nh + i] = data[i];
    radeon_cp_advance(nh + nd);
}

/* n contiguous dwords at the write index, for a caller to fill and then radeon_cp_advance(n): the end of the ring
 * padded with no-ops first when they wouldn't fit before it. NULL when the command processor isn't running. */
MGA_HOT MGA_NOINLINE uint32_t *radeon_cp_reserve(int n)
{
    if (!running || n <= 0 || n > (int)ring_dw / 2)
        return NULL;
    if (ring_dw - wptr < (uint32_t)n) {
        int pad = (int)(ring_dw - wptr);
        if (room(pad) != 0)
            return NULL;
        while (pad-- > 0) {
            ring[wptr] = RADEON_CP_PACKET2;
            wptr = (wptr + 1u) & ring_mask;
        }
    }
    if (room(n) != 0)
        return NULL;
    return (uint32_t *)&ring[wptr];
}

MGA_HOT MGA_NOINLINE void radeon_cp_advance(int n)
{
    wptr = (wptr + (uint32_t)n) & ring_mask;
    if (((wptr - wptr_given) & ring_mask) >= COMMIT_DW)
        radeon_cp_flush();
}

MGA_HOT void radeon_cp_reg(uint32_t reg, uint32_t v)
{
    uint32_t p[2];
    p[0] = RADEON_CP_PACKET0(reg, 0), p[1] = v;
    radeon_cp_out(p, 2);
}

/* A drawing-engine register: a packet while the command processor runs, else the register itself with room in
 * the FIFO first. */
MGA_HOT MGA_NOINLINE void radeon_out(uint32_t reg, uint32_t v)
{
    if (running) {
        radeon_cp_reg(reg, v);
        return;
    }
    if (!radeon_dead) {
        uint32_t t0 = sys_time_us();
        while ((radeon_rd(RADEON_RBBM_STATUS) & RADEON_RBBM_FIFOCNT_MASK) < 1u)
            if (sys_time_us() - t0 >= 200000u) {
                radeon_dead = 1;        /* (stuck: engine2d.c's fifo_wait) */
                break;
            }
    }
    radeon_wr(reg, v);
}

/* The R300 family's upload ports, fed after their index registers (r300tri.c's writes of them come here): the GA's
 * GA_US_VECTOR_DATA (the R500's fragment program, 6 dwords an instruction, and its constants, 4 dwords) and the VAP's
 * PVS_UPLOAD_DATA (vertex program instructions and constants, 4 dwords each). Each port's unit goes to the ring whole:
 * room for all of it reserved at its first dword, each dword written there as its own type-0 packet (as before), and
 * the write index moved past them only at its last, so the chip is never given part of one (cp.c's rule, for
 * operations as for packets). One packet a dword, a unit could reach the chip in part (a commit once 256 dwords waited,
 * or a wait for room), and a program frozen there (GLOS's late take) or killed left the port waiting for the rest, the
 * engine stuck: GA_BUSY, RBBM_STATUS 94000140 on athlon64's X1650 Pro with TEXCUBE frozen mid-frame (2026-12-19). Any
 * other register as radeon_out; the ring stopped, everything as radeon_out (register writes). Cold: state uploads, not
 * the drawing paths' writes. Its one word of state, initialised so it sits in .data's room (no .bss moved): the open
 * port's data register (bits 8 up; all ones: none), its unit in dwords (4-7), the dwords of it written (0-3). The
 * ring stuck at a unit's start (no room in half a second): the port forgotten, the unit's dwords then dropped one by
 * one as every write to a stuck ring is. */
static uint32_t unit_state = 0xFFFFFFFFu;

MGA_COLD CP_SMALL void radeon_out_unit(uint32_t reg, uint32_t v)
{
    const uint32_t st = unit_state, n = st & 15u, len = st >> 4 & 15u;
    if (running && reg == st >> 8) {
        if (!n && !radeon_cp_reserve(2 * (int)len)) {
            unit_state = 0xFFFFFFFFu;           /* (the ring stuck: the rest dropped as every write now is) */
            return;
        }
        ring[wptr + 2u * n] = RADEON_CP_PACKET0(reg, 0), ring[wptr + 2u * n + 1u] = v;
        if (n + 1u < len) {
            unit_state = st + 1u;
            return;
        }
        unit_state = st & ~15u;
        radeon_cp_advance(2 * (int)len);
        return;
    }
    if (reg == R500_GA_US_VECTOR_INDEX)
        unit_state = (uint32_t)R500_GA_US_VECTOR_DATA << 8 | ((v & R500_GA_US_VECTOR_INDEX_TYPE_CONST) ? 4u : 6u) << 4;
    else if (reg == R300_VAP_PVS_VECTOR_INDX_REG)
        unit_state = (uint32_t)R300_VAP_PVS_UPLOAD_DATA << 8 | 4u << 4;
    radeon_out(reg, v);
}

/* The caches purged and the engines waited for in the stream (the DRM's radeon_do_cp_idle) */
static void queue_purge(void)
{
    uint32_t p[6];
    if (r300) {         /* (the DRM's RADEON_PURGE_CACHE and RADEON_PURGE_ZCACHE for the R300 family) */
        p[0] = RADEON_CP_PACKET0(0x4E4Cu, 0), p[1] = 0xAu;          /* R300_RB3D_DSTCACHE_CTLSTAT: flush, free */
        p[2] = RADEON_CP_PACKET0(0x4F18u, 0), p[3] = 0x3u;          /* R300_ZB_ZCACHE_CTLSTAT: flush, free */
    } else {
        p[0] = RADEON_CP_PACKET0(RADEON_RB3D_DSTCACHE_CTLSTAT, 0), p[1] = RADEON_RB3D_DC_FLUSH | RADEON_RB3D_DC_FREE;
        p[2] = RADEON_CP_PACKET0(RADEON_RB3D_ZCACHE_CTLSTAT, 0), p[3] = RADEON_RB3D_ZC_FLUSH | RADEON_RB3D_ZC_FREE;
    }
    p[4] = RADEON_CP_PACKET0(RADEON_WAIT_UNTIL, 0);
    p[5] = RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_3D_IDLECLEAN | RADEON_WAIT_HOST_IDLECLEAN;
    radeon_cp_out(p, 6);
    radeon_cp_flush();
}

/* Everything sent fetched and drawn: the purge queued, then the ring fetched to the write index, the FIFO empty and
 * the engine not active. */
int radeon_cp_idle_wait(uint32_t timeout_us)
{
    uint32_t t0;
    if (!running)
        return 0;
    if (radeon_dead)
        return -1;
    queue_purge();
    t0 = sys_time_us();
    for (;;) {
        if ((radeon_rd(RADEON_CP_RB_RPTR) & ring_mask) == wptr && radeon_idle()) {
            rptr_seen = wptr;
            return 0;
        }
        if (sys_time_us() - t0 > timeout_us) {
            if (cp_lost())
                return 0;                       /* (the ring lost, the engine idle: nothing of it to wait for) */
            if (timeout_us >= 500000u)
                radeon_stalled = 1;
            return -1;
        }
    }
}

/* The same without waiting (for whoever polls, DOS-GL's wait hook before a swap): the purge queued once after the
 * last thing sent, then 1 when the ring is fetched and the engine idle. Without the purge the engine stays active
 * while its caches hold drawing (athlon64's X700, XR3: Fifth Wheel waited out the poll's 200 ms every frame, 4.9 fps;
 * bench F's X550 read 84000140 the same way in FW1) */
static uint32_t purge_at = 0xFFFFFFFFu, purge_t;

int radeon_cp_idle_poll(void)
{
    if (!running)
        return radeon_idle();
    if (radeon_dead)
        return 0;
    if (purge_at != wptr || (r300 && sys_time_us() - purge_t > 2000u)) {
        /* (the R300 family: again every 2 ms the engine still reads busy: the X1650 Pro's FW1 waited out the poll's
         * 200 ms some frames while the blocking wait's own purge found it idle at once, R5-5; the R100s as they were,
         * no 7500 on a bench to prove it on) */
        queue_purge();
        purge_at = wptr, purge_t = sys_time_us();
    }
    if ((radeon_rd(RADEON_CP_RB_RPTR) & ring_mask) == wptr && radeon_idle()) {
        rptr_seen = wptr;
        return 1;
    }
    return 0;
}

/* The command processor stopped after what was sent is drawn (bounded), the engine reset, the GART and the bus
 * master bit as they were, the block freed. MC_FB_LOCATION stays as lowered: every driver leaves it so. */
void radeon_cp_stop(void)
{
    if (!running)
        return;
#if defined(RADEON_FREEZE_PROBE)
    probe_totals();
#endif
    /* (a ring that never drains: the hard recovery, not the brief reset, which can leave a stuck engine stuck with
     * bus mastering on and its ring freed under it; DTWOD's run 7 on the RV280 wedged the P3's session past the kill
     * hotkey that way or another, 2026-12-04) */
    if (radeon_cp_stuck || radeon_cp_idle_wait(1000000u) != 0) {
        (void)radeon_cp_abandon();
        return;
    }
    if (radeon_cp_lost)
        radeon_cp_lost_stop();                  /* (the wait found it turned off under DOS-GL, the engine idle) */
    else
        stop_now();
}

/* After a hang (a fence or a sync not reached): the command processor's queue off at once (no wait for a ring it
 * isn't fetching), then radeon_engine_recover. The block is freed only when the engine came back: a stuck one keeps
 * bus mastering off and the block stays allocated, unused. 0 when the engine came back. */
int radeon_cp_abandon(void)
{
    int r;
    if (radeon_cp_lost || cp_lost()) {          /* (turned off under DOS-GL, the engine idle: no recovery) */
        radeon_cp_lost_stop();
        return 0;
    }
    if (running)
        radeon_wr(RADEON_CP_CSQ_CNTL, RADEON_CSQ_PRIDIS_INDDIS);
    running = 0;
    ring = NULL;
    r = radeon_engine_recover();
    clocks_back();
    if (r == 0)
        release();
    else {
        if (radeon_cp_agp)
            agp_left();
        block = NULL;
        radeon_cp_varea = NULL;
        radeon_cp_varea_gart = radeon_cp_varea_bytes = 0;
    }
    return r;
}

/* (after a fault: the layer's own state only) */
void radeon_cp_forget(void)
{
    running = 0;
    ring = NULL;
    radeon_cp_varea = NULL;
    radeon_cp_varea_gart = radeon_cp_varea_bytes = 0;
}

/* A fence: the command processor writes its number into a scratch register when it reaches it, so everything queued
 * before (a draw's vertices fetched from the vertex area: the DRM ages its vertex buffers the same way) is done
 * with once the register shows it. */
uint32_t radeon_cp_fence(void)
{
    if (!running)
        return 0;
    radeon_cp_reg(RADEON_GUI_SCRATCH_REG1, ++fence_seq);
    return fence_seq;
}

int radeon_cp_fence_wait(uint32_t f, uint32_t timeout_us)
{
    uint32_t t0 = sys_time_us();
    if (!running || !f)
        return 0;
    if (radeon_dead || radeon_cp_lost)
        return -1;                              /* (a lost ring passes no more fences) */
    radeon_cp_flush();
    if ((int32_t)(radeon_rd(RADEON_GUI_SCRATCH_REG1) - f) >= 0)
        return 0;
    radeon_cp_waits++;                          /* (DGL_STATS: the waits for the chip, room's and these) */
    while ((int32_t)(radeon_rd(RADEON_GUI_SCRATCH_REG1) - f) < 0)
        if (sys_time_us() - t0 > timeout_us) {
            (void)cp_lost();                    /* (turned off under DOS-GL: held, radeon_cp_lost; -1 either way) */
            if (timeout_us >= 500000u)
                radeon_stalled = 1;
            return -1;
        }
    radeon_cp_wait_us += sys_time_us() - t0;
    return 0;
}
