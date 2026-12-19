/* r5stuck.c - R5STUCK: the R500's engine stopped mid-frame on purpose, as GLOS's kill of Need for Speed II left
 * athlon64's X1650 Pro on 2026-12-18 (RBBM_STATUS 94000140, the geometry assembler busy; docs/radeon.md, "The R500's
 * reset"), then the settle GLOS runs at a session's end, old or new, on it - or GLOS's own, by a kill - and DOS-GL's
 * recovery. An R300-family Radeon only (DTRI3's paths: never DTRI0's, which took the X1650 off the bus).
 *
 *   R5STUCK status
 *     Reads only (but the PLL's and the memory controller's index registers, put back): RBBM_STATUS decoded,
 *     RBBM_SOFT_RESET, the CP's registers, the PCI command register, the CP's, E2's and IDCT's clock controls, the
 *     memory controller's status. Safe on a stuck engine: every register below 1000h.
 *   R5STUCK [tear=torn|vtx|cpoff|none] [settle=old|new|both|none] [recover=1] [leave=1] [wait=S] [force=1]
 *     tear (torn): with the ring running (640x480x32, a 64 KB ring, a first triangle drawn and checked):
 *       torn  - a 3D_DRAW_IMMD_2 for 300 vertices given to the chip with only its first 3.5 vertices (the write index
 *               moved mid-packet, as radeon_cp_out's commit can leave it), the rest never: the CP waits inside it;
 *       vtx   - VAP_VTX_SIZE 12 for a packet of 8-float vertices, the packet whole (RX2's hang on the X550: the VAP
 *               waits for words that never come);
 *       cpoff - 12 draw packets of screen-sized triangles back to back, then the CP turned off at once
 *               (CP_CSQ_CNTL 0), mid-stream, no drain;
 *       none  - nothing torn (the engine as found: the second program after a stuck one).
 *     wait=S: after the tear, R5STUCK-WAITING and S seconds for `glos kill` (GLOS's own settle then: the kernel's
 *       copy of settle.c); settle and recover come only after the wait, if no kill came.
 *     settle: rg_engine_settle as GLOS calls it (0x1002, the device, the register window, a bus-master callback on the
 *       PCI command register): old - main 324ae49's settle.c (GLOS main f8346a28's), built in beside as
 *       rg_engine_settle_old; new - this tree's (radeon/r500reset.h); both - old, then new, on the same engine.
 *     recover=1: then DOS-GL's own (radeon_cp_abandon: the ring off, radeon_engine_recover; this tree's).
 *     leave=1: an engine still stuck at the end is left so, its CP off (as the settle's quiet), for the next program
 *       (DOS-GL's start-up recovery in rg/radeon.c); without it the same, said as a FAIL.
 *     force=1: write even if the engine is busy at the start (tear=none with settle or recover: the stuck card's
 *       recovery).
 *   An engine idle at the end: the ring stopped as DOS-GL stops it, a check triangle drawn by a fresh ring
 *   (R5STUCK-AFTER), text mode. Stuck: no BIOS mode set and no card-dead marker (the BIOS's writes go behind the FIFO;
 *   the marker would have GLOS refuse the card until a restart), nothing more written; the PC wants `glos reboot`
 *   (a warm restart brought the X1650 back from 94000140 on 2026-12-19) unless the next program recovers it. Registers
 *   reading FFFFFFFF (the card off the bus): said, nothing written, the owner's power cycle.
 *
 * Lines: R5STUCK-STATUS (each step: RBBM_STATUS and its busy units), R5STUCK-TEAR, R5STUCK-SETTLE which=old|new
 * result=... (new: the R500 reset's four statuses), R5STUCK-RECOVER, R5STUCK-AFTER. HX-TEST healthy, tear, settle-old,
 * settle-new, recover, after. Carries GLOS's window mark: GLOS's system VM, the card's own ports. */
#include "hx.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs_r300.h"
#include "radeon/r500reset.h"
#include "rg/settle.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* GLOS's window mark ("GLOS-GLW", NUL, version 1, in .data: tests/rg/rgdev.c's): GLOS's system VM, the real ports */
__attribute__((used)) char __r5stuck_glw_mark[16] = { 'G', 'L', 'O', 'S', '-', 'G', 'L', 'W', 0, 1 };

int rg_engine_settle_old(uint16_t vendor, uint16_t device, volatile void *mmio, void (*bus_master)(int on));

#define W 640
#define H 480
#define RBBM_OFF_BUS 0xFFFFFFFFu

static const char *settle_name(int s)
{
    return s == RG_SETTLE_IDLE ? "IDLE" : s == RG_SETTLE_DRAINED ? "DRAINED" : s == RG_SETTLE_RESET ? "RESET"
         : s == RG_SETTLE_DEAD ? "DEAD" : "UNKNOWN";
}

static uint32_t rbbm(void) { return *(volatile uint32_t *)(radeon.mmio + RADEON_RBBM_STATUS); }
static uint32_t reg_lo(uint32_t off) { return *(volatile uint32_t *)(radeon.mmio + off); }    /* (below 1000h) */
static int idle_of(uint32_t st) { return (st & RADEON_RBBM_FIFOCNT_MASK) >= 64u && !(st & RADEON_RBBM_ACTIVE); }

/* RBBM_STATUS's busy units by name (the R300 family's bits: Linux 6.6's rv515d.h) */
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
    hx_log("R5STUCK-STATUS %s rbbm=%08lx fifo_free=%lu%s%s", what, (unsigned long)st,
           (unsigned long)(st & RADEON_RBBM_FIFOCNT_MASK), b, st == RBBM_OFF_BUS ? " (OFF THE BUS)" : "");
}

/* (status) Reads only; the PLL's index and MC_IND's put back */
static void status_dump(void)
{
    static const uint8_t dyn[3] = { R500_PLL_CP_DYN_CNTL, R500_PLL_E2_DYN_CNTL, R500_PLL_IDCT_DYN_CNTL };
    uint32_t d[3], index, mci, mc;
    int i;
    status_line("now");
    if (rbbm() == RBBM_OFF_BUS)
        return;
    index = reg_lo(RADEON_CLOCK_CNTL_INDEX);
    for (i = 0; i < 3; i++) {
        radeon.mmio[RADEON_CLOCK_CNTL_INDEX] = (uint8_t)dyn[i];
        d[i] = reg_lo(RADEON_CLOCK_CNTL_DATA);
    }
    *(volatile uint32_t *)(radeon.mmio + RADEON_CLOCK_CNTL_INDEX) = index;
    mci = reg_lo(0x0070);
    mc = (radeon.flags & RADEON_R500) ? radeon_mc_rd(0x00) : reg_lo(RADEON_MC_STATUS);
    *(volatile uint32_t *)(radeon.mmio + 0x0070) = mci;
    hx_log("R5STUCK-REGS soft_reset=%08lx csq_cntl=%08lx csq_stat=%08lx rb_cntl=%08lx rptr=%08lx wptr=%08lx "
           "pci_cmd=%08lx cp_dyn=%08lx e2_dyn=%08lx idct_dyn=%08lx mc_status=%08lx", (unsigned long)reg_lo(RADEON_RBBM_SOFT_RESET),
           (unsigned long)reg_lo(RADEON_CP_CSQ_CNTL), (unsigned long)reg_lo(RADEON_CP_CSQ_STAT),
           (unsigned long)reg_lo(RADEON_CP_RB_CNTL), (unsigned long)reg_lo(RADEON_CP_RB_RPTR),
           (unsigned long)reg_lo(RADEON_CP_RB_WPTR), (unsigned long)mga_pci_read32(radeon.bus, radeon.dev, 0, 0x04),
           (unsigned long)d[0], (unsigned long)d[1], (unsigned long)d[2], (unsigned long)mc);
}

/* GLOS's bus-master callback (kernel/gfx/display.c's radeon_bm): the PCI command register's bit 2 */
static void bus_master(int on)
{
    (void)radeon_pci_bus_master_set(on);
    hx_log("R5STUCK-BM %s", on ? "on" : "off");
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
        hx_log("R5STUCK-TEAR torn: a 3D_DRAW_IMMD_2 of %d vertices (%d dwords), %d given; write index %08lx",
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
        hx_log("R5STUCK-TEAR vtx: VAP_VTX_SIZE 12, a packet of 3 vertices of 8 floats");
    } else if (!strcmp(how, "cpoff")) {
        /* 12 packets of 480 vertices back to back, no WAIT_UNTIL between (the CP streaming vertices the whole time,
           held back by the fill: each triangle covers the screen), the ring's room waited for as it fills */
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
        hx_log("R5STUCK-TEAR cpoff: 12 packets of %d screen-sized triangles given, the CP turned off at once "
               "(CSQ_CNTL %08lx, read index %08lx, write index %08lx)", k / 3, (unsigned long)reg_lo(RADEON_CP_CSQ_CNTL),
               (unsigned long)reg_lo(RADEON_CP_RB_RPTR), (unsigned long)reg_lo(RADEON_CP_RB_WPTR));
    } else
        return 0;
    sys_delay_us(50000u);
    status_line("after the tear");
    return !idle_of(rbbm());
}

static int settle_once(int old)
{
    uint32_t t0 = sys_time_us();
    int s = old ? rg_engine_settle_old(0x1002, radeon.device_id, radeon.mmio, bus_master)
                : rg_engine_settle(0x1002, radeon.device_id, radeon.mmio, bus_master);
    if (old)
        hx_log("R5STUCK-SETTLE which=old result=%s rbbm=%08lx in %lu ms", settle_name(s), (unsigned long)rbbm(),
               (unsigned long)((sys_time_us() - t0) / 1000u));
    else
        hx_log("R5STUCK-SETTLE which=new result=%s rbbm=%08lx in %lu ms; r500 reset: before %08lx, units %08lx, cp "
               "%08lx, end %08lx", settle_name(s), (unsigned long)rbbm(), (unsigned long)((sys_time_us() - t0) / 1000u),
               (unsigned long)rg_settle_r500_status[0], (unsigned long)rg_settle_r500_status[1],
               (unsigned long)rg_settle_r500_status[2], (unsigned long)rg_settle_r500_status[3]);
    status_line(old ? "after the old settle" : "after the new settle");
    hx_test(old ? "settle-old" : "settle-new", s != RG_SETTLE_DEAD, "%s", settle_name(s));
    return s;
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
    const char *how = "torn", *settle = "new";
    int i, recover = 0, leave = 0, force = 0, wait_s = 0, pitch, torn;
    radeon_mode m;
    hx_init(1, argv, "r5stuck");
    radeon_log = say;
    if (radeon_find() < 0 || !(radeon.flags & RADEON_R300) || radeon_map() < 0) {
        hx_test("map", 0, "no R300-family Radeon");
        hx_done(1);
    }
    hx_log("R5STUCK %s %04x, flags %04x", radeon.name, radeon.device_id, radeon.flags);
    if (argc > 1 && !strcmp(argv[1], "status")) {
        status_dump();
        hx_done(0);
    }
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "tear=", 5)) how = argv[i] + 5;
        else if (!strncmp(argv[i], "settle=", 7)) settle = argv[i] + 7;
        else if (!strcmp(argv[i], "recover=1")) recover = 1;
        else if (!strcmp(argv[i], "leave=1")) leave = 1;
        else if (!strcmp(argv[i], "force=1")) force = 1;
        else if (!strncmp(argv[i], "wait=", 5)) wait_s = atoi(argv[i] + 5);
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
        hx_log("R5STUCK-WAITING for the kill (glos kill), %d s at most", wait_s);
        for (i = 1; i <= wait_s; i++) {
            sys_delay_us(1000000u);
            if (i % 10 == 0)
                status_line("held");
        }
    }
    if (!strcmp(settle, "old") || !strcmp(settle, "both"))
        (void)settle_once(1);
    if (!strcmp(settle, "new") || !strcmp(settle, "both"))
        (void)settle_once(0);
    if (recover && !idle_of(rbbm())) {
        int r;
        if (!radeon_cp_running())
            r = radeon_engine_recover();
        else
            r = radeon_cp_abandon();
        hx_log("R5STUCK-RECOVER rc=%d dead=%d recover_status=%08lx", r, radeon_dead, (unsigned long)radeon_recover_status);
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
    hx_log("R5STUCK-AFTER %s", i ? "a triangle drawn by a fresh ring" : "NOT DRAWN");
    radeon_cp_stop();
    radeon_text_mode();
    hx_done(hx_failures() ? 1 : 0);
}
