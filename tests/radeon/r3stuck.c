/* r3stuck.c - R3STUCK: an R300- or R400-family Radeon's engine stopped mid-frame on purpose, as GLOS's kill of a
 * windowed GLQuake left t42pro's Mobility 9600 on 2026-12-20 (RBBM_STATUS 8400413f: GUI_ACTIVE, GA_BUSY, a write held
 * in the FIFO; the AIC's translation still on with its table in the dead program's memory; docs/radeon.md, "The R300
 * and R400 families' reset"), then the settle GLOS runs at a program's end, old or new, on it - or GLOS's own, by a
 * kill - and DOS-GL's recovery. R5STUCK's way (tests/radeon/r5stuck.c) for the RV350, RV370, RV380 and RV410; the
 * R500 is R5STUCK's.
 *
 *   R3STUCK status [dump] [ring=HEX] [pll=0]
 *     Reads only: RV3STAT's (written for t42pro's stuck RV350 on 2026-12-20 and run there, folded in here): the PCI
 *     configuration (any ATI display device), then registers below 1000h only (those behind the FIFO aren't safe to
 *     read on a stuck engine: RBBM_STATUS decoded, RBBM_SOFT_RESET, the CP's and its ring's registers, the AIC's, BUS_CNTL,
 *     MC_FB_LOCATION, MC_AGP_LOCATION), then the CP's ring read where it lies in conventional memory (a GLOS window's
 *     ring: DOS memory the AIC GART maps, linear = physical in GLOS's system VM): the GART's table entries through
 *     AIC_PT_BASE, the ring found through them (or at ring=HEX, its physical base as DOS-GL's log said it, where the table
 *     can no longer say), its dwords before and after the write index, the packets decoded from the read index; dump:
 *     the whole ring. Then (pll=0: not) the engine's clock controls through the PLL's index, put back: SCLK_CNTL (FORCE_CP
 *     16, FORCE_VAP 21, FORCE_VIP 23), SCLK_CNTL2 (FORCE_GA 15) and MCLK_CNTL. No libradeon: its own PCI scan and BAR 2
 *     mapping, no other write, no BIOS call, no mode set.
 *   R3STUCK [tear=torn|vtx|cpoff|pvs|none] [settle=old|new|both|none] [try=LIST] [recover=1] [leave=1] [wait=S]
 *           [force=1] [agp=1] [gaclk=1] [gacycles=HEX] [cap=N]
 *     tear (torn): with the ring running (640x480x32, a 64 KB ring through the AIC's GART as a GLOS window's, or agp=1:
 *       AGP direct with sideband, as DOS-GL full screen on t42pro by default; a first triangle drawn and checked):
 *       torn  - a 3D_DRAW_IMMD_2 for 300 vertices given to the chip with only its first 3.5 vertices (the write index
 *               moved mid-packet), the rest never: the CP waits inside it, the VAP and the GA mid-primitive (the vertex
 *               shader's pass-through program running: the engine's own transform path);
 *       vtx   - VAP_VTX_SIZE 12 for a packet of 8-float vertices, the packet whole (the VAP waits for words that never
 *               come);
 *       cpoff - 12 draw packets of screen-sized triangles back to back, then the CP turned off at once (CP_CSQ_CNTL 0),
 *               mid-stream, no drain;
 *       pvs   - a vertex program upload torn: PVS_VECTOR_INDX_REG, then a type-0 packet of 32 dwords to
 *               VAP_PVS_UPLOAD_DATA given 16 (the CP waits inside it, the VAP's upload port half fed);
 *       none  - nothing torn (the engine as found: the second program after a stuck one).
 *     wait=S: after the tear, R3STUCK-WAITING and S seconds for `glos kill` (GLOS's own settle then: the kernel's copy
 *       of settle.c); settle and recover come only after the wait, if no kill came.
 *     settle: rg_engine_settle as GLOS calls it (0x1002, the device, the register window, a bus-master callback on the
 *       PCI command register): old - main 37e55dd's settle.c (GLOS main 0016dbb2's: the R100's resets, no GA bit, and
 *       its brief reset's cache flush written behind the FIFO with the engine stuck: the 12-20 state), built in beside
 *       as rg_engine_settle_old; new - this tree's (radeon/r500reset.h's GA reset); both - old, then new, on the same
 *       engine.
 *     gaclk=1: the new settle with SCLK_CNTL2's FORCE_GA set around it (the GA's clock forced on; the sequence itself
 *       leaves it), put back after.
 *     try=LIST [gacycles=HEX] [cap=N]: then the recovery tries of tests/radeon/r3tries.h, in the order given (a comma
 *       list of gasoft, linux, clocks, finish, feed), each only while the engine is still busy, RBBM_STATUS said after
 *       every sub-step (R3STUCK-TRY lines): gasoft - R300_GA_SOFT_RESET written once with gacycles (default ff), only
 *       with the FIFO empty; linux - Linux's r300_asic_reset as it is (r100_mc_stop, VAP | GA alone, BUS_CNTL's pulses,
 *       the CP's, r100_mc_resume); clocks - every engine clock forced as Linux's all-on path and the DRM's MCLK_CNTL,
 *       then the GA reset held; finish - register-path triangles of off-screen vertices until the GA goes idle, cap
 *       vertices at most (default 1200); feed - the same floats alone (the torn draw continued). With settle=none the
 *       CP is first turned off (CP_CSQ_CNTL 0, as the settle's quiet) and 100 ms given, so the tries meet the state a
 *       kill and a settle leave (84000140 after tear=torn), in the job that tore it: GLOS's own end settle runs only
 *       after the program has ended (its kernel's old code writes behind a stuck FIFO: 84000140 to 8400413f), so a try
 *       on the clean state belongs in the tear's job.
 *     recover=1: then DOS-GL's own (radeon_cp_abandon: the ring off, radeon_engine_recover; this tree's, whose R300 and
 *       R400 families' recovery is still the R100's: no GA bit).
 *     leave=1: an engine still stuck at the end is left so, its CP off (as the settle's quiet), for the next program;
 *       without it the same, said as a FAIL.
 *     force=1: write even if the engine is busy at the start (tear=none with settle or recover: the stuck card's
 *       recovery).
 *   After each settle: R3STUCK-SETTLE (the result, the reset's four statuses) and R3STUCK-AFTER-SETTLE (AIC_CNTL, which
 *   the new settle turns the translation off in, BUS_CNTL, the PCI command register, SCLK_CNTL). An engine idle at the
 *   end: the ring stopped as DOS-GL stops it, a check triangle drawn by a fresh ring (R3STUCK-AFTER), text mode. Stuck:
 *   no BIOS mode set and no card-dead marker (the BIOS's writes go behind the FIFO; the marker would have GLOS refuse
 *   the card until a restart), nothing more written; the PC wants `glos reboot` unless the next program recovers it.
 *   Registers reading FFFFFFFF (the card off the bus): said, nothing written, the owner's power cycle.
 *
 * Lines: R3STUCK-PCI, -REG, -RING, -TAIL, -AFTER, -PK, -DUMP, -PLL (status); R3STUCK-STATUS (each step: RBBM_STATUS
 * and its busy units), -TEAR, -SETTLE which=old|new, -AFTER-SETTLE, -RECOVER, -AFTER. HX-TEST healthy, tear,
 * settle-old, settle-new, recover, after. Carries GLOS's window mark: GLOS's system VM, the card's own ports and the
 * real conventional memory. */
#include "hx.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs_r300.h"
#define RADEON_GA_RESET_BODY                /* (radeon_ga_reset and the PLL's helpers, for r3tries.h's clocks) */
#include "radeon/r500reset.h"
#include "r3tries.h"
#include "rg/settle.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* GLOS's window mark ("GLOS-GLW", NUL, version 1, in .data: tests/rg/rgdev.c's): GLOS's system VM, the real ports */
__attribute__((used)) char __r3stuck_glw_mark[16] = { 'G', 'L', 'O', 'S', '-', 'G', 'L', 'W', 0, 1 };

int rg_engine_settle_old(uint16_t vendor, uint16_t device, volatile void *mmio, void (*bus_master)(int on));

#define W 640
#define H 480
#define RBBM_OFF_BUS 0xFFFFFFFFu
#define ATI_VENDOR 0x1002u

/* ---- status: RV3STAT's reads ------------------------------------------------------------------------------------ */

static volatile uint32_t *st_mmio;
static uint32_t st_rd(uint32_t off) { return st_mmio[off / 4]; }

/* A dword of conventional memory (linear = physical below 1 MB in GLOS's system VM and under plain DOS) */
static uint32_t low_rd(uint32_t phys)
{
    const volatile uint32_t *p = (const volatile uint32_t *)sys_real_ptr((uint16_t)(phys >> 4), (uint16_t)(phys & 15u));
    return p ? *p : 0xDEADBEEFu;
}

static uint32_t pk_len(uint32_t h)
{
    return (h >> 30) == 2u ? 1u : (h >> 30) == 1u ? 3u : ((h >> 16) & 0x3FFFu) + 2u;
}

/* A PLL register through the clock index (put back by the caller): the R300 and R400 families want no delay or dummy
 * reads (radeon/r500reset.h) */
static uint32_t st_pll(uint32_t index)
{
    *((volatile uint8_t *)st_mmio + RADEON_CLOCK_CNTL_INDEX) = (uint8_t)(index & 0x3Fu);
    return st_rd(RADEON_CLOCK_CNTL_DATA);
}

static void status_read(int dump, uint32_t ring_at, int pll)
{
    int bus, dev, found = 0, bx = 0, dx = 0, i;
    uint32_t cmd, bar2, st, rbase, rcntl, rp, wp, ptb, lo, hi, dw, mask, page[16] = { 0 }, nonop = 0, at, n;
    char line[200];
    size_t k;
    for (bus = 0; bus < 8 && !found; bus++)
        for (dev = 0; dev < 32 && !found; dev++) {
            const uint32_t id = mga_pci_read32(bus, dev, 0, 0);
            if ((id & 0xFFFFu) == ATI_VENDOR && (mga_pci_read32(bus, dev, 0, 0x08) >> 16) == 0x0300u)
                found = 1, bx = bus, dx = dev;
        }
    hx_test("pci", found, "ATI display device on PCI");
    if (!found)
        hx_done(1);
    cmd = mga_pci_read32(bx, dx, 0, 0x04);
    bar2 = mga_pci_read32(bx, dx, 0, 0x18);
    hx_log("R3STUCK-PCI bus=%d dev=%d id=%08lx cmd=%04lx status=%04lx bar2=%08lx", bx, dx,
           (unsigned long)mga_pci_read32(bx, dx, 0, 0), (unsigned long)(cmd & 0xFFFFu), (unsigned long)(cmd >> 16),
           (unsigned long)bar2);
    if (bar2 == 0xFFFFFFFFu || (cmd & 0xFFFFu) == 0xFFFFu) {
        hx_test("regs", 0, "the card off the bus (configuration reads FFFFFFFF): nothing more read");
        hx_done(1);
    }
    st_mmio = (volatile uint32_t *)sys_map_phys(bar2 & ~0xFu, 0x10000u);
    if (!st_mmio) {
        hx_test("regs", 0, "BAR2 not mapped");
        hx_done(1);
    }
    st = st_rd(RADEON_RBBM_STATUS);
    if (st == RBBM_OFF_BUS) {
        hx_test("regs", 0, "RBBM_STATUS reads FFFFFFFF: nothing more read");
        hx_done(1);
    }
    rbase = st_rd(RADEON_CP_RB_BASE), rcntl = st_rd(RADEON_CP_RB_CNTL);
    rp = st_rd(RADEON_CP_RB_RPTR), wp = st_rd(RADEON_CP_RB_WPTR);
    ptb = st_rd(RADEON_AIC_PT_BASE), lo = st_rd(RADEON_AIC_LO_ADDR), hi = st_rd(RADEON_AIC_HI_ADDR);
    hx_log("R3STUCK-REG rbbm_status=%08lx (fifo free %lu%s%s%s) rbbm_soft_reset=%08lx cp_csq_cntl=%08lx cp_csq_stat=%08lx",
           (unsigned long)st, (unsigned long)(st & 0x7Fu), (st & (1u << 31)) ? " GUI_ACTIVE" : "",
           (st & (1u << 26)) ? " GA_BUSY" : "", (st & (1u << 16)) ? " CMDSTRM_BUSY" : "",
           (unsigned long)st_rd(RADEON_RBBM_SOFT_RESET), (unsigned long)st_rd(RADEON_CP_CSQ_CNTL),
           (unsigned long)st_rd(RADEON_CP_CSQ_STAT));
    hx_log("R3STUCK-REG cp_rb_base=%08lx cp_rb_cntl=%08lx cp_rb_rptr=%08lx cp_rb_wptr=%08lx cp_rb_rptr_addr=%08lx "
           "scratch_umsk=%08lx", (unsigned long)rbase, (unsigned long)rcntl, (unsigned long)rp, (unsigned long)wp,
           (unsigned long)st_rd(RADEON_CP_RB_RPTR_ADDR), (unsigned long)st_rd(RADEON_SCRATCH_UMSK));
    hx_log("R3STUCK-REG aic_cntl=%08lx aic_stat=%08lx aic_pt_base=%08lx aic_lo=%08lx aic_hi=%08lx bus_cntl=%08lx "
           "mc_fb_location=%08lx mc_agp_location=%08lx", (unsigned long)st_rd(RADEON_AIC_CNTL),
           (unsigned long)st_rd(RADEON_AIC_STAT), (unsigned long)ptb, (unsigned long)lo, (unsigned long)hi,
           (unsigned long)st_rd(RADEON_BUS_CNTL), (unsigned long)st_rd(RADEON_MC_FB_LOCATION),
           (unsigned long)st_rd(RADEON_MC_AGP_LOCATION));
    hx_test("regs", 1, "RBBM_STATUS %08lx", (unsigned long)st);
    if (pll) {
        const uint32_t index = st_rd(RADEON_CLOCK_CNTL_INDEX);
        const uint32_t sclk = st_pll(RADEON_PLL_SCLK_CNTL), sclk2 = st_pll(R300_PLL_SCLK_CNTL2), mclk = st_pll(0x12);
        st_mmio[RADEON_CLOCK_CNTL_INDEX / 4] = index;
        hx_log("R3STUCK-PLL sclk_cntl=%08lx (FORCE_CP %d FORCE_VAP %d FORCE_VIP %d) sclk_cntl2=%08lx (FORCE_GA %d) "
               "mclk_cntl=%08lx clock_cntl_index=%08lx", (unsigned long)sclk, (int)((sclk >> 16) & 1u),
               (int)((sclk >> 21) & 1u), (int)((sclk >> 23) & 1u), (unsigned long)sclk2, (int)((sclk2 >> 15) & 1u),
               (unsigned long)mclk, (unsigned long)index);
    }
    /* The ring: CP_RB_CNTL's low 6 bits its size as log2 of quadwords; its base a GART address in [lo, hi] */
    dw = (2u << (rcntl & 0x3Fu)), mask = dw - 1u;
    if (!ring_at && (!ptb || ptb >= 0xA0000u || rbase < lo || rbase > hi || dw > 65536u || dw < 1024u)) {
        hx_log("R3STUCK-RING not readable here: the table at %08lx (not conventional memory), base %08lx outside %08lx-"
               "%08lx, or %lu dwords", (unsigned long)ptb, (unsigned long)rbase, (unsigned long)lo, (unsigned long)hi,
               (unsigned long)dw);
        return;
    }
    if (dw > 65536u || dw < 1024u) {
        hx_log("R3STUCK-RING not readable: %lu dwords", (unsigned long)dw);
        return;
    }
    for (i = 0; i < (int)(dw * 4u / 4096u) && i < 16; i++)
        page[i] = ring_at ? ring_at + 4096u * (uint32_t)i : low_rd(ptb + 4u * ((rbase - lo) / 4096u + (uint32_t)i));
    hx_log("R3STUCK-RING %lu dwords; pages %08lx %08lx %08lx %08lx ... %08lx (%s)", (unsigned long)dw,
           (unsigned long)page[0], (unsigned long)page[1], (unsigned long)page[2], (unsigned long)page[3],
           (unsigned long)page[dw * 4u / 4096u - 1u], ring_at ? "ring= given" : "the GART's entries");
    for (i = 0; i < (int)(dw * 4u / 4096u) && i < 16; i++)
        if (page[i] >= 0xA0000u || (page[i] & 4095u)) {
            hx_log("R3STUCK-RING page %d at %08lx: not conventional memory, not read (the table overwritten: its "
                   "program's memory freed)", i, (unsigned long)page[i]);
            return;
        }
#define RING(x) low_rd(page[((x) & mask) / 1024u] + (((x) & mask) % 1024u) * 4u)
    for (at = 0; at < dw; at++)
        nonop += RING(at) != 0x80000000u;
    hx_log("R3STUCK-RING rptr %lu wptr %lu (%lu dwords between); %lu of the ring's dwords not a no-op",
           (unsigned long)rp, (unsigned long)wp, (unsigned long)((wp - rp) & mask), (unsigned long)nonop);
    for (i = 64; i > 0; i -= 8) {
        k = (size_t)snprintf(line, sizeof line, "R3STUCK-TAIL -%d:", i);
        for (n = 0; n < 8u; n++)
            k += (size_t)snprintf(line + k, sizeof line - k, " %08lx", (unsigned long)RING(wp - (uint32_t)i + n));
        hx_log("%s", line);
    }
    for (i = 0; i < 16; i += 8) {
        k = (size_t)snprintf(line, sizeof line, "R3STUCK-AFTER +%d:", i);
        for (n = 0; n < 8u; n++)
            k += (size_t)snprintf(line + k, sizeof line - k, " %08lx", (unsigned long)RING(wp + (uint32_t)i + n));
        hx_log("%s", line);
    }
    /* The packets from RPTR to WPTR (RPTR a packet's start when the CP stopped between packets), else the last ones
     * before WPTR from 256 dwords back */
    {
        uint32_t from = rp != wp ? rp : (wp - 256u) & mask, cnt = 0, h;
        at = from;
        k = 0, line[0] = 0;
        while (at != (wp & mask) && cnt < 4096u) {
            h = RING(at);
            n = pk_len(h);
            if (((wp - at) & mask) <= 64u && k < sizeof line - 40u)
                k += (size_t)snprintf(line + k, sizeof line - k, " -%lu:%08lx", (unsigned long)((wp - at) & mask),
                                      (unsigned long)h);
            if (n > ((wp - at) & mask)) {
                k += (size_t)snprintf(line + k, sizeof line - k, " TORN(%lu of %lu)",
                                      (unsigned long)((wp - at) & mask), (unsigned long)n);
                break;
            }
            at = (at + n) & mask, cnt++;
        }
        hx_log("R3STUCK-PK from %lu (%s):%s", (unsigned long)from,
               rp != wp ? "RPTR" : "256 back, a guess: maybe not a packet's start", line);
    }
    if (dump)
        for (at = 0; at < dw; at += 8) {
            k = (size_t)snprintf(line, sizeof line, "R3STUCK-DUMP %04lx:", (unsigned long)at);
            for (n = 0; n < 8u; n++)
                k += (size_t)snprintf(line + k, sizeof line - k, " %08lx", (unsigned long)RING(at + n));
            hx_log("%s", line);
        }
#undef RING
}

/* ---- The tears, the settles and the check (R5STUCK's) ----------------------------------------------------------- */

static const char *settle_name(int s)
{
    return s == RG_SETTLE_IDLE ? "IDLE" : s == RG_SETTLE_DRAINED ? "DRAINED" : s == RG_SETTLE_RESET ? "RESET"
         : s == RG_SETTLE_DEAD ? "DEAD" : "UNKNOWN";
}

static uint32_t rbbm(void) { return *(volatile uint32_t *)(radeon.mmio + RADEON_RBBM_STATUS); }
static uint32_t reg_lo(uint32_t off) { return *(volatile uint32_t *)(radeon.mmio + off); }    /* (below 1000h) */
static int idle_of(uint32_t st) { return (st & RADEON_RBBM_FIFOCNT_MASK) >= 64u && !(st & RADEON_RBBM_ACTIVE); }

/* RBBM_STATUS's busy units by name (the R300 family's bits: Linux 6.6's r300d.h) */
static void status_line(const char *what)
{
    static const char *const name[32] = {
        [8] = "HIRQ_ON_RBB", [9] = "CPRQ_ON_RBB", [10] = "CFRQ_ON_RBB", [11] = "HIRQ_IN_RTBUF", [12] = "CPRQ_IN_RTBUF",
        [13] = "CFRQ_IN_RTBUF", [14] = "CF_PIPE", [15] = "ENG_EV", [16] = "CP_CMDSTRM", [17] = "E2", [18] = "RB2D",
        [19] = "RB3D", [20] = "VAP", [21] = "RE", [22] = "TAM", [23] = "TDM", [24] = "PB", [25] = "TIM", [26] = "GA",
        [27] = "CBA2D", [28] = "RBBM_HIBUSY", [29] = "SKID_CF", [30] = "VAP_VF", [31] = "GUI_ACTIVE" };
    char b[256];
    const uint32_t st = rbbm();
    int i, n = 0;
    b[0] = 0;
    for (i = 8; i < 32; i++)
        if (st & (1u << i))
            n += snprintf(b + n, sizeof b - (size_t)n, " %s", name[i]);
    hx_log("R3STUCK-STATUS %s rbbm=%08lx fifo_free=%lu%s%s", what, (unsigned long)st,
           (unsigned long)(st & RADEON_RBBM_FIFOCNT_MASK), b, st == RBBM_OFF_BUS ? " (OFF THE BUS)" : "");
}

/* The registers a settle leaves for the next program to find (all below 1000h; the PLL's index put back) */
static void after_settle(void)
{
    const uint32_t index = reg_lo(RADEON_CLOCK_CNTL_INDEX);
    uint32_t sclk;
    radeon.mmio[RADEON_CLOCK_CNTL_INDEX] = RADEON_PLL_SCLK_CNTL;
    sclk = reg_lo(RADEON_CLOCK_CNTL_DATA);
    *(volatile uint32_t *)(radeon.mmio + RADEON_CLOCK_CNTL_INDEX) = index;
    hx_log("R3STUCK-AFTER-SETTLE aic_cntl=%08lx aic_pt_base=%08lx bus_cntl=%08lx pci_cmd=%04lx sclk_cntl=%08lx "
           "csq_cntl=%08lx rptr=%08lx wptr=%08lx", (unsigned long)reg_lo(RADEON_AIC_CNTL),
           (unsigned long)reg_lo(RADEON_AIC_PT_BASE), (radeon.flags & RADEON_PCIE) ? 0ul : (unsigned long)reg_lo(RADEON_BUS_CNTL),
           (unsigned long)(mga_pci_read32(radeon.bus, radeon.dev, 0, 0x04) & 0xFFFFu), (unsigned long)sclk,
           (unsigned long)reg_lo(RADEON_CP_CSQ_CNTL), (unsigned long)reg_lo(RADEON_CP_RB_RPTR),
           (unsigned long)reg_lo(RADEON_CP_RB_WPTR));
}

/* GLOS's bus-master callback (kernel/gfx/display.c's radeon_bm): the PCI command register's bit 2 */
static void bus_master(int on)
{
    (void)radeon_pci_bus_master_set(on);
    hx_log("R3STUCK-BM %s", on ? "on" : "off");
}

static void tri(float *v, float x0, float y0, float x1, float y1, float x2, float y2, float r, float g, float b)
{
    const float x[3] = { x0, x1, x2 }, y[3] = { y0, y1, y2 };
    int i;
    for (i = 0; i < 3; i++) {
        v[i * 8 + 0] = x[i], v[i * 8 + 1] = y[i], v[i * 8 + 2] = 0.5f, v[i * 8 + 3] = 1.0f;
        v[i * 8 + 4] = r, v[i * 8 + 5] = g, v[i * 8 + 6] = b, v[i * 8 + 7] = 1.0f;
    }
}

/* The screen cleared by the 2D engine, then the ring started and one triangle drawn by it and checked (DTRI3's ring
 * path, in its order): 1 drawn, 0 not */
static int ring_triangle(int pitch, const char *test)
{
    float v[24];
    uint32_t px;
    radeon_set_target(0, pitch, 32);
    radeon_set_clip(0, 0, W, H);
    radeon_fill(0, 0, W, H, 0);
    if (radeon_sync(500000) != 0) {
        hx_test(test, 0, "the 2D clear never finished");
        return 0;
    }
    if (radeon_cp_init(NULL, 65536u) != 0) {
        hx_test(test, 0, "the command processor didn't start");
        return 0;
    }
    radeon_cp_say_dma();
    r300_immd = 1;
    r300_3d_init();
    r300_tri0_state(0, pitch, W, H);
    tri(v, 100, 80, 560, 120, 300, 420, 0.0f, 1.0f, 0.0f);
    r300_draw(v, 3);
    if (radeon_sync(1000000) != 0) {
        hx_test(test, 0, "the engine never went idle after the triangle");
        return 0;
    }
    px = *(volatile uint32_t *)(radeon.fb + 200u * (uint32_t)pitch + 320u * 4u) & 0xFFFFFFu;
    hx_test(test, px == 0x00FF00u, "a green triangle by the ring: centre %06lx", (unsigned long)px);
    return px == 0x00FF00u;
}

/* The tears (above). 0 when the engine is idle after it anyway (nothing torn). */
static int tear(const char *how)
{
    float v[24 * 40];
    uint32_t *p;
    int i;
    if (!strcmp(how, "torn")) {
        const int k = 300, dw = k * 8, given = 2 + 28;      /* (the header, VF_CNTL, then 3.5 vertices) */
        tri(v, 100, 100, 500, 120, 300, 400, 1.0f, 0.0f, 0.0f);
        tri(v + 24, 120, 140, 400, 160, 200, 380, 0.0f, 0.0f, 1.0f);
        radeon_cp_reg(R300_VAP_VF_MAX_VTX_INDX, (uint32_t)(k - 1));
        radeon_cp_reg(R300_VAP_VF_MIN_VTX_INDX, 0);
        radeon_cp_reg(R300_VAP_VTX_SIZE, 8);
        if (!(p = radeon_cp_reserve(given)))
            return 0;
        p[0] = 0xC0003500u | ((uint32_t)dw << 16);
        p[1] = RADEON_VF_PRIM_TYPE_TRIANGLE_LIST | RADEON_VF_PRIM_WALK_DATA | ((uint32_t)k << RADEON_VF_NUM_VERTICES_SHIFT);
        memcpy(p + 2, v, 28u * 4u);
        radeon_cp_advance(given);
        radeon_cp_flush();
        hx_log("R3STUCK-TEAR torn: a 3D_DRAW_IMMD_2 of %d vertices (%d dwords), %d given; write index %08lx",
               k, dw + 2, given, (unsigned long)radeon_cp_wptr());
    } else if (!strcmp(how, "vtx")) {
        tri(v, 100, 100, 500, 120, 300, 400, 1.0f, 0.0f, 0.0f);
        radeon_cp_reg(R300_VAP_VF_MAX_VTX_INDX, 2);
        radeon_cp_reg(R300_VAP_VF_MIN_VTX_INDX, 0);
        radeon_cp_reg(R300_VAP_VTX_SIZE, 12);               /* (the VAP waits for 36 floats; 24 come) */
        if (!(p = radeon_cp_reserve(26)))
            return 0;
        p[0] = 0xC0003500u | (24u << 16);
        p[1] = RADEON_VF_PRIM_TYPE_TRIANGLE_LIST | RADEON_VF_PRIM_WALK_DATA | (3u << RADEON_VF_NUM_VERTICES_SHIFT);
        memcpy(p + 2, v, 24u * 4u);
        radeon_cp_advance(26);
        radeon_cp_reg(R300_RB3D_DSTCACHE_CTLSTAT, R300_DC_FLUSH_3D | R300_DC_FREE_3D);
        radeon_cp_reg(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN);
        radeon_cp_flush();
        hx_log("R3STUCK-TEAR vtx: VAP_VTX_SIZE 12, a packet of 3 vertices of 8 floats");
    } else if (!strcmp(how, "cpoff")) {
        const int k = 480, dw = k * 8;
        int j;
        for (i = 0; i < 40; i++)
            tri(v + i * 24, 0, 0, 2 * W, 0, 0, 2 * H, (float)(i & 1), 0.5f, (float)((i >> 1) & 1));
        radeon_cp_reg(R300_VAP_VF_MAX_VTX_INDX, (uint32_t)(k - 1));
        radeon_cp_reg(R300_VAP_VF_MIN_VTX_INDX, 0);
        radeon_cp_reg(R300_VAP_VTX_SIZE, 8);
        for (j = 0; j < 12; j++) {
            if (!(p = radeon_cp_reserve(2 + dw)))
                return 0;
            p[0] = 0xC0003500u | ((uint32_t)dw << 16);
            p[1] = RADEON_VF_PRIM_TYPE_TRIANGLE_LIST | RADEON_VF_PRIM_WALK_DATA |
                   ((uint32_t)k << RADEON_VF_NUM_VERTICES_SHIFT);
            for (i = 0; i < k / 120; i++)
                memcpy(p + 2 + i * 960, v, 960u * 4u);
            radeon_cp_advance(2 + dw);
        }
        radeon_cp_flush();
        *(volatile uint32_t *)(radeon.mmio + RADEON_CP_CSQ_CNTL) = RADEON_CSQ_PRIDIS_INDDIS;
        hx_log("R3STUCK-TEAR cpoff: 12 packets of %d screen-sized triangles given, the CP turned off at once "
               "(CSQ_CNTL %08lx, read index %08lx, write index %08lx)", k / 3, (unsigned long)reg_lo(RADEON_CP_CSQ_CNTL),
               (unsigned long)reg_lo(RADEON_CP_RB_RPTR), (unsigned long)reg_lo(RADEON_CP_RB_WPTR));
    } else if (!strcmp(how, "pvs")) {
        const int given = 2 + 1 + 16;                       /* (the index's packet, the upload's header, 16 dwords) */
        if (!(p = radeon_cp_reserve(given)))
            return 0;
        p[0] = RADEON_CP_PACKET0(R300_VAP_PVS_VECTOR_INDX_REG, 0);
        p[1] = 0;
        p[2] = RADEON_CP_PACKET0(R300_VAP_PVS_UPLOAD_DATA, 31) | RADEON_CP_ONE_REG_WR;     /* (32 dwords) */
        for (i = 0; i < 16; i++)
            p[3 + i] = 0;
        radeon_cp_advance(given);
        radeon_cp_flush();
        hx_log("R3STUCK-TEAR pvs: a type-0 packet of 32 dwords to VAP_PVS_UPLOAD_DATA, 16 given; write index %08lx",
               (unsigned long)radeon_cp_wptr());
    } else
        return 0;
    sys_delay_us(50000u);
    status_line("after the tear");
    return !idle_of(rbbm());
}

static int settle_once(int old, int gaclk)
{
    uint32_t t0, sclk2 = 0;
    int s;
    if (!old && gaclk) {
        sclk2 = radeon_pll_rd(R300_PLL_SCLK_CNTL2);
        radeon_pll_wr(R300_PLL_SCLK_CNTL2, sclk2 | R300_SCLK_FORCE_GA);
        hx_log("R3STUCK-GACLK SCLK_CNTL2 %08lx -> %08lx (FORCE_GA) for the settle", (unsigned long)sclk2,
               (unsigned long)radeon_pll_rd(R300_PLL_SCLK_CNTL2));
    }
    t0 = sys_time_us();
    s = old ? rg_engine_settle_old(0x1002, radeon.device_id, radeon.mmio, bus_master)
            : rg_engine_settle(0x1002, radeon.device_id, radeon.mmio, bus_master);
    if (!old && gaclk)
        radeon_pll_wr(R300_PLL_SCLK_CNTL2, sclk2);
    if (old)
        hx_log("R3STUCK-SETTLE which=old result=%s rbbm=%08lx in %lu ms", settle_name(s), (unsigned long)rbbm(),
               (unsigned long)((sys_time_us() - t0) / 1000u));
    else
        hx_log("R3STUCK-SETTLE which=new%s result=%s rbbm=%08lx in %lu ms; ga reset: before %08lx, units %08lx, cp "
               "%08lx, end %08lx", gaclk ? " gaclk=1" : "", settle_name(s), (unsigned long)rbbm(),
               (unsigned long)((sys_time_us() - t0) / 1000u), (unsigned long)rg_settle_r500_status[0],
               (unsigned long)rg_settle_r500_status[1], (unsigned long)rg_settle_r500_status[2],
               (unsigned long)rg_settle_r500_status[3]);
    status_line(old ? "after the old settle" : "after the new settle");
    after_settle();
    hx_test(old ? "settle-old" : "settle-new", s != RG_SETTLE_DEAD, "%s", settle_name(s));
    return s;
}

/* ---- The recovery tries (r3tries.h) ---------------------------------------------------------------------------- */

static void try_say(const char *line) { hx_log("%s", line); }
static uint32_t try_pci_cmd(void) { return mga_pci_read32(radeon.bus, radeon.dev, 0, 0x04); }
static uint32_t try_pci_bm(int on)
{
    const uint32_t was = radeon_pci_bus_master_set(on);
    hx_log("R3STUCK-BM %s", on ? "on" : "off");
    return was;
}

/* Each try in the list, in order, while the engine is busy: 1 when one left it idle */
static int tries(const char *list, uint32_t gacycles, int cap)
{
    const r3_try_ctx c = { (volatile uint32_t *)radeon.mmio, radeon.flags, try_pci_cmd, try_pci_bm, try_say };
    char name[16];
    int idle = 0;
    while (*list && !idle) {
        size_t n = strcspn(list, ",");
        const uint32_t t0 = sys_time_us();
        if (n >= sizeof name)
            n = sizeof name - 1u;
        memcpy(name, list, n);
        name[n] = 0;
        list += n + (list[n] == ',');
        if (!strcmp(name, "gasoft"))
            idle = r3_try_gasoft(&c, gacycles);
        else if (!strcmp(name, "linux"))
            idle = r3_try_linux(&c);
        else if (!strcmp(name, "clocks"))
            idle = r3_try_clocks(&c);
        else if (!strcmp(name, "finish"))
            idle = r3_try_finish(&c, cap, 1);
        else if (!strcmp(name, "feed"))
            idle = r3_try_finish(&c, cap, 0);
        else {
            hx_log("R3STUCK-TRY %s: no such try", name);
            continue;
        }
        hx_log("R3STUCK-TRY %s done: %s in %lu ms", name, idle ? "IDLE" : "still busy",
               (unsigned long)((sys_time_us() - t0) / 1000u));
        status_line(idle ? "after the try (idle)" : "after the try");
        after_settle();
        hx_test("try", idle, "%s %s", name, idle ? "brought the engine back" : "left it busy");
    }
    return idle;
}

static void say(const char *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    hx_log("%s", line);
}

int main(int argc, char **argv)
{
    const char *how = "torn", *settle = "new", *try_list = NULL;
    int i, recover = 0, leave = 0, force = 0, wait_s = 0, agp = 0, gaclk = 0, pitch, torn, cap = 1200;
    uint32_t gacycles = R3T_GA_SOFT_CYCLES;
    radeon_mode m;
    hx_init(1, argv, "r3stuck");
    if (argc > 1 && !strcmp(argv[1], "status")) {
        int dump = 0, pll = 1;
        uint32_t ring_at = 0;
        for (i = 2; i < argc; i++)
            if (!strcmp(argv[i], "dump")) dump = 1;
            else if (!strncmp(argv[i], "ring=", 5)) ring_at = (uint32_t)strtoul(argv[i] + 5, NULL, 16);
            else if (!strcmp(argv[i], "pll=0")) pll = 0;
        status_read(dump, ring_at, pll);
        hx_done(0);
    }
    radeon_log = say;
    if (radeon_find() < 0 || !(radeon.flags & RADEON_R300) || (radeon.flags & RADEON_R500) || radeon_map() < 0) {
        hx_test("map", 0, "no R300- or R400-family Radeon (the R500: R5STUCK)");
        hx_done(1);
    }
    hx_log("R3STUCK %s %04x, flags %04x", radeon.name, radeon.device_id, radeon.flags);
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "tear=", 5)) how = argv[i] + 5;
        else if (!strncmp(argv[i], "settle=", 7)) settle = argv[i] + 7;
        else if (!strcmp(argv[i], "recover=1")) recover = 1;
        else if (!strcmp(argv[i], "leave=1")) leave = 1;
        else if (!strcmp(argv[i], "force=1")) force = 1;
        else if (!strcmp(argv[i], "agp=1")) agp = 1;
        else if (!strcmp(argv[i], "gaclk=1")) gaclk = 1;
        else if (!strncmp(argv[i], "wait=", 5)) wait_s = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "try=", 4)) try_list = argv[i] + 4;
        else if (!strncmp(argv[i], "gacycles=", 9)) gacycles = (uint32_t)strtoul(argv[i] + 9, NULL, 16);
        else if (!strncmp(argv[i], "cap=", 4)) cap = atoi(argv[i] + 4);
    if (agp) {
        radeon_cp_agp_want = RADEON_AGP_DIRECT;             /* (DOS-GL's default on t42pro: direct, sideband) */
        radeon_cp_agp_sba = 1;
    }
    status_line("at the start");
    if (rbbm() == RBBM_OFF_BUS) {
        hx_test("map", 0, "the card reads FFFFFFFF: off the bus (a power cycle: the owner's)");
        hx_done(1);
    }
    if (!idle_of(rbbm()) && !force) {
        hx_test("idle-before", 0, "the engine is busy at the start: nothing written (force=1 for its recovery)");
        hx_done(1);
    }
    torn = !idle_of(rbbm());
    if (!torn) {
        if (radeon_find_mode(W, H, 32, &m) < 0 || radeon_set_mode(&m) < 0) {
            hx_test("mode", 0, "no %dx%dx32 mode", W, H);
            hx_done(1);
        }
        pitch = m.pitch_bytes;
        if (!ring_triangle(pitch, "healthy")) {
            radeon_cp_stop();
            radeon_text_mode();
            hx_done(1);
        }
        torn = tear(how);
        if (strcmp(how, "none"))
            hx_test("tear", torn, torn ? "the engine stuck after the tear" : "still idle: nothing torn");
    }
    if (torn && wait_s > 0) {
        hx_log("R3STUCK-WAITING for the kill (glos kill), %d s at most", wait_s);
        for (i = 1; i <= wait_s; i++) {
            sys_delay_us(1000000u);
            if (i % 10 == 0)
                status_line("held");
        }
    }
    if (!strcmp(settle, "old") || !strcmp(settle, "both"))
        (void)settle_once(1, 0);
    if (!strcmp(settle, "new") || !strcmp(settle, "both"))
        (void)settle_once(0, gaclk);
    if (try_list && !idle_of(rbbm())) {
        if (!strcmp(settle, "none")) {          /* (the CP off as a settle's quiet leaves it, then 100 ms) */
            *(volatile uint32_t *)(radeon.mmio + RADEON_CP_CSQ_CNTL) = RADEON_CSQ_PRIDIS_INDDIS;
            sys_delay_us(100000u);
            status_line("the CP off, 100 ms after");
        }
        (void)tries(try_list, gacycles, cap);
    }
    if (recover && !idle_of(rbbm())) {
        int r;
        if (!radeon_cp_running())
            r = radeon_engine_recover();
        else
            r = radeon_cp_abandon();
        hx_log("R3STUCK-RECOVER rc=%d dead=%d recover_status=%08lx", r, radeon_dead, (unsigned long)radeon_recover_status);
        status_line("after DOS-GL's recovery");
        hx_test("recover", r == 0 && idle_of(rbbm()), "radeon_engine_recover %s", r == 0 ? "brought it back" : "failed");
    }
    if (!idle_of(rbbm())) {
        /* (stuck: no BIOS mode set, no marker, nothing behind the FIFO; the CP off as the settle's quiet leaves it) */
        *(volatile uint32_t *)(radeon.mmio + RADEON_CP_CSQ_CNTL) = RADEON_CSQ_PRIDIS_INDDIS;
        status_line("left stuck");
        hx_test("after", leave, "the engine left stuck: `glos reboot` or the next program's recovery");
        hx_done(leave ? 0 : 1);
    }
    radeon_dead = 0;
    if (radeon_cp_running())
        (void)radeon_cp_abandon();              /* (the ring found off and idle: stopped as at a close, no recovery) */
    if (radeon_find_mode(W, H, 32, &m) < 0 || radeon_set_mode(&m) < 0) {
        hx_test("after", 0, "no %dx%dx32 mode after the recovery", W, H);
        hx_done(1);
    }
    i = ring_triangle(m.pitch_bytes, "after");
    hx_log("R3STUCK-AFTER %s", i ? "a triangle drawn by a fresh ring" : "NOT DRAWN");
    radeon_cp_stop();
    radeon_text_mode();
    hx_done(hx_failures() ? 1 : 0);
}
