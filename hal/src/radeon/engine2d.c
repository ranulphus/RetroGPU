/* engine2d.c - the Radeon's 2D engine by register writes (docs/radeon.md, RD1): fills, copies within and between
 * surfaces, colour expansion from the CPU, images from the CPU. The Rage 128 layer's engine2d.c, from which it is
 * made: the drawing registers are the Rage 128's at the same offsets; the status, the reset, the cache's flush and
 * the pitch-and-offset word are the Radeon's (X.org's xf86-video-ati: radeon_accel.c's RADEONWaitForFifoFunction,
 * RADEONEngineFlush and RADEONEngineReset, radeon_exa_funcs.c's solid and copy; MIT). Every operation is trimmed to
 * the clip here, in software, so the engine's scissors stay at their widest. */
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#define RADEON_R500_RESET_BODY              /* (the R500's reset, shared with GLOS's settle: rg/settle.c) */
#include "radeon/r500reset.h"
#include "mga/sys.h"
#include <string.h>

/* A drawing-engine register (by the command processor's packets once it runs: RD3). */
static void eng_wr(uint32_t reg, uint32_t v)
{
    if (radeon_cp_running())
        radeon_cp_reg(reg, v);
    else
        radeon_wr(reg, v);
}

static uint32_t t_off, t_dt;
uint32_t radeon_recover_status;
int radeon_recover_waited;          /* (0: idle with bus mastering off, 1: only once it was back on) */
unsigned radeon_recovers;
static int t_pitch, t_bpp, t_bytes;
static int c_x0, c_y0, c_x1 = 0x7FFF, c_y1 = 0x7FFF;

/* Room for n register writes in the 64-entry FIFO, bounded: an engine that frees none in 200 ms is stuck, and the
 * layer stops writing to it (radeon_dead) rather than hold the PCI bus at the next write. */
static void fifo_wait(int n)
{
    uint32_t t0;
    if (radeon_cp_running() || radeon_dead)     /* (the ring has its own room) */
        return;
    t0 = sys_time_us();
    while ((int)(radeon_rd(RADEON_RBBM_STATUS) & RADEON_RBBM_FIFOCNT_MASK) < n)
        if (sys_time_us() - t0 >= 200000u) {
            radeon_dead = 1;
            return;
        }
}

int radeon_idle(void)
{
    uint32_t st;
    if (!radeon.mmio || radeon_dead)
        return 0;
    st = radeon_rd(RADEON_RBBM_STATUS);
    return (st & RADEON_RBBM_FIFOCNT_MASK) >= 64 && !(st & RADEON_RBBM_ACTIVE);
}

/* The destination caches out to memory, bounded: the 3D one (RADEONEngineFlush) and the 2D engine's own. */
static int cache_flush(uint32_t t0, uint32_t timeout_us)
{
    if (radeon.flags & RADEON_R300) {   /* (the R300's: DSTCACHE_CTLSTAT, RADEONEngineFlush's R300 branch) */
        radeon_wr(RADEON_DSTCACHE_CTLSTAT, radeon_rd(RADEON_DSTCACHE_CTLSTAT) | R300_DC_FLUSH_ALL_2D);
        while (radeon_rd(RADEON_DSTCACHE_CTLSTAT) & R300_DC_BUSY)
            if (sys_time_us() - t0 >= timeout_us)
                return -1;
        return 0;
    }
    radeon_wr(RADEON_RB2D_DSTCACHE_CTLSTAT, radeon_rd(RADEON_RB2D_DSTCACHE_CTLSTAT) | RADEON_RB2D_DC_FLUSH_ALL);
    while (radeon_rd(RADEON_RB2D_DSTCACHE_CTLSTAT) & RADEON_RB2D_DC_BUSY)
        if (sys_time_us() - t0 >= timeout_us)
            return -1;
    radeon_wr(RADEON_RB3D_DSTCACHE_CTLSTAT, radeon_rd(RADEON_RB3D_DSTCACHE_CTLSTAT) | RADEON_RB3D_DC_FLUSH_ALL);
    while (radeon_rd(RADEON_RB3D_DSTCACHE_CTLSTAT) & RADEON_RB3D_DC_BUSY)
        if (sys_time_us() - t0 >= timeout_us)
            return -1;
    return 0;
}

/* Before an operation's registers change the 2D state (radeon_accelfuncs.c, at every set-up): the 2D destination
 * cache flushed in the queue, and the queue held until the 2D engine is idle and clean. Without it a few pixels of
 * the operation before, still in the cache, came out wrong when the surface or the data type changed under them
 * (DTWOD on the P3: 2 to 9 stray pixels a case, the same ones each run). */
static void settle(void)
{
    radeon_2d_begin();                  /* (after 3D drawing: that engine idle and clean first) */
    fifo_wait(2);
    /* (X.org's set-up for every chip, by registers or through the ring (radeon_accelfuncs.c). The RV280's CP sat in
     * this WAIT_UNTIL now and then, only its command stream busy (RBBM_STATUS 80010140); without the wait, run 7 of
     * DTWOD wedged the P3 (2026-12-04). The R200's CP now runs with its clock forced on, as Linux's: cp.c.) */
    eng_wr(RADEON_DSTCACHE_CTLSTAT, RADEON_RB2D_DC_FLUSH_ALL);
    eng_wr(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_DMA_GUI_IDLE);
}

/* The FIFO drained, the engine idle, then its cache flushed to memory (RADEONWaitForIdleMMIO). */
int radeon_sync(uint32_t timeout_us)
{
    uint32_t t0 = sys_time_us();
    if (!radeon.mmio)
        return 0;
    if (radeon_dead)
        return -1;
    if (radeon_cp_running())            /* (the caches purged in the stream, the ring fetched, the engine idle) */
        return radeon_cp_idle_wait(timeout_us);
    while (!radeon_idle())
        if (sys_time_us() - t0 >= timeout_us) {
            if (timeout_us >= 500000u)
                radeon_stalled = 1;
            return -1;
        }
    return cache_flush(t0, timeout_us);
}

/* RADEONEngineReset for an R100-family chip, without its reads and writes of the PLL's MCLK_CNTL (it writes back
 * what it read: nothing changes, and every PLL access wants the RV100's 5 ms): the engines' soft reset bits set and
 * cleared (the host interface's among them the first time), the cache flushed, the engines' again and the host data
 * path's by HOST_PATH_CNTL ("soft resetting HDP through RBBM_SOFT_RESET can cause some unexpected behaviour on
 * some machines"). Nothing of the memory controller's. The cache's flush only once the first reset has emptied the
 * FIFO: its registers are behind it, and a write to a full FIFO holds the bus. -1 when the engine is still busy at
 * the end (radeon_engine_recover's to deal with). */
int radeon_engine_reset(void)
{
    const uint32_t eng = RADEON_SOFT_RESET_CP | RADEON_SOFT_RESET_SE | RADEON_SOFT_RESET_RE | RADEON_SOFT_RESET_PP |
                         RADEON_SOFT_RESET_E2 | RADEON_SOFT_RESET_RB;
    uint32_t rbbm, host;
    rbbm = radeon_rd(RADEON_RBBM_SOFT_RESET);
    radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm | eng | RADEON_SOFT_RESET_HI);
    (void)radeon_rd(RADEON_RBBM_SOFT_RESET);
    radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm & ~(eng | RADEON_SOFT_RESET_HI));
    (void)radeon_rd(RADEON_RBBM_SOFT_RESET);
    radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm);
    (void)radeon_rd(RADEON_RBBM_SOFT_RESET);
    if ((radeon_rd(RADEON_RBBM_STATUS) & RADEON_RBBM_FIFOCNT_MASK) >= 64)
        cache_flush(sys_time_us(), 100000u);
    if (radeon.flags & RADEON_R300) {
        /* RADEONEngineReset's R300 branch (after the same first part, "to un-wedge an R300 after the command
         * processor got stuck"): the CP, the host interface and the 2D engine reset, then nothing held; the 3D
         * cache's mode bit 17 as X.org sets it ("FIXME" there); no host path reset */
        rbbm = radeon_rd(RADEON_RBBM_SOFT_RESET);
        radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm | RADEON_SOFT_RESET_CP | RADEON_SOFT_RESET_HI | RADEON_SOFT_RESET_E2);
        (void)radeon_rd(RADEON_RBBM_SOFT_RESET);
        radeon_wr(RADEON_RBBM_SOFT_RESET, 0);
        radeon_wr(RADEON_RB3D_DSTCACHE_MODE, radeon_rd(RADEON_RB3D_DSTCACHE_MODE) | (1u << 17));
        return radeon_idle() ? 0 : -1;
    }
    host = radeon_rd(RADEON_HOST_PATH_CNTL);
    rbbm = radeon_rd(RADEON_RBBM_SOFT_RESET);
    radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm | eng);
    (void)radeon_rd(RADEON_RBBM_SOFT_RESET);
    radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm & ~eng);
    (void)radeon_rd(RADEON_RBBM_SOFT_RESET);
    radeon_wr(RADEON_HOST_PATH_CNTL, host | RADEON_HDP_SOFT_RESET);
    (void)radeon_rd(RADEON_HOST_PATH_CNTL);
    radeon_wr(RADEON_HOST_PATH_CNTL, host);
    radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm);
    return radeon_idle() ? 0 : -1;
}

/* radeon_engine_recover on the R500 family (radeon/r500reset.h, the sequence GLOS's settle runs too: the units' soft
 * reset with the GA's and the VAP's bits, the CP's after it, each held half a second, their clocks forced on
 * meanwhile; athlon64's X1650 Pro stayed at RBBM_STATUS 94000140, its geometry assembler busy, through the R100
 * family's sequence below): bus mastering off at the PCI command register first (BUS_CNTL is PCIE_INDEX there), 2 s
 * for the engine to be idle after it; idle: bus mastering as found, then the usual brief reset; else radeon_dead, bus
 * mastering left off (the next ring start turns it on: cp.c). Its statuses said (DGL-RADEON r500 reset). */
static MGA_COLD_ONCE int r500_recover(void)
{
    radeon_r500_reset_log log;
    const uint32_t cmd = radeon_pci_bus_master_set(0);
    int idle;
    sys_delay_us(1000u);
    idle = radeon_r500_reset((volatile uint32_t *)radeon.mmio, 500000u, 2000u, &log);
    radeon_recover_status = log.status[3];
    radeon_recover_waited = 0;
    RADEON_SAY(MGA_COLD_STR("DGL-RADEON r500 reset: RBBM_STATUS %08lx, %08lx after the units' reset, %08lx after the "
                            "CP's, %08lx after %lu ms more (%s); RBBM_SOFT_RESET was %08lx, CP/E2/IDCT_DYN_CNTL %08lx "
                            "%08lx %08lx"), (unsigned long)log.status[0], (unsigned long)log.status[1],
               (unsigned long)log.status[2], (unsigned long)log.status[3], (unsigned long)log.waited_ms,
               idle ? MGA_COLD_STR("idle") : MGA_COLD_STR("STILL BUSY"), (unsigned long)log.soft_reset,
               (unsigned long)log.dyn[0], (unsigned long)log.dyn[1], (unsigned long)log.dyn[2]);
    if (!idle) {
        radeon_dead = 1;                /* (bus mastering left off) */
        return -1;
    }
    (void)radeon_pci_bus_master_set((cmd & 4u) != 0);
    if (radeon_engine_reset() != 0) {
        (void)radeon_pci_bus_master_set(0);
        radeon_dead = 1;
        return -1;
    }
    return 0;
}

/* After a hang (a fence or a sync not reached in a second): the order of Linux's r100_asic_reset (the radeon KMS
 * driver, MIT): the command processor's queue off, the chip's bus mastering off, the engines' soft reset held half a
 * second, then the command processor's, then the check that the setup, raster, texture and pixel engines are idle.
 * (The brief reset above left the P3's 7500 stuck: setup engine busy, the FIFO full.) Then, the engine idle with an
 * empty FIFO, bus mastering back and the usual reset; else radeon_dead, bus mastering left off (a stuck engine
 * fetches nothing more from memory the program may free). The R100 to the R400 families' (radeon_engine_recover's,
 * below, for them: this function where it always was among the drawing code, so that no function after it moves). */
int radeon_engine_recover_r100(void)
{
    const uint32_t eng = RADEON_SOFT_RESET_HI | RADEON_SOFT_RESET_SE | RADEON_SOFT_RESET_RE | RADEON_SOFT_RESET_PP |
                         RADEON_SOFT_RESET_E2 | RADEON_SOFT_RESET_RB;
    const uint32_t busy = 1u << 20 | 1u << 21 | 1u << 22 | 1u << 24;    /* (SE, RE, TAM, PB) */
    uint32_t bus, rbbm, st;
    int k;
    if (!radeon.mmio)
        return -1;
    radeon_recovers++;
    radeon_dead = 0;                    /* (its registers below 1000h: these writes are all there) */
    radeon_wr(RADEON_CP_CSQ_CNTL, RADEON_CSQ_PRIDIS_INDDIS);
    /* (BUS_CNTL's address is PCIE_INDEX on PCI Express (Linux 2.6.29's radeon_drv.h; the DRM leaves it alone there):
       read and written only on AGP and PCI parts) */
    bus = (radeon.flags & RADEON_PCIE) ? 0u : radeon_rd(RADEON_BUS_CNTL);
    if (!(radeon.flags & RADEON_PCIE))
        radeon_wr(RADEON_BUS_CNTL, bus | RADEON_BUS_MASTER_DIS);
    sys_delay_us(1000u);
    rbbm = radeon_rd(RADEON_RBBM_SOFT_RESET);
    radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm | eng);
    (void)radeon_rd(RADEON_RBBM_SOFT_RESET);
    sys_delay_us(500000u);
    radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm & ~eng);
    sys_delay_us(1000u);
    radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm | RADEON_SOFT_RESET_CP);
    (void)radeon_rd(RADEON_RBBM_SOFT_RESET);
    sys_delay_us(500000u);
    radeon_wr(RADEON_RBBM_SOFT_RESET, rbbm & ~RADEON_SOFT_RESET_CP);
    /* (then the engine given 2 s, bus mastering still off: on the P3 it read busy just after the resets, yet was
     * once idle by the program's end. Turning bus mastering back on while it was stuck never brought it back, and
     * would let a stuck engine fetch from memory the program then frees: not done) */
    for (k = 0; k < 1; k++) {
        uint32_t t0 = sys_time_us();
        do {
            sys_delay_us(1000u);
            st = radeon_rd(RADEON_RBBM_STATUS);
        } while (((st & busy) || (st & RADEON_RBBM_FIFOCNT_MASK) < 64 || (st & RADEON_RBBM_ACTIVE)) &&
                 sys_time_us() - t0 < 2000000u);
        radeon_recover_status = st;
        if (!((st & busy) || (st & RADEON_RBBM_FIFOCNT_MASK) < 64 || (st & RADEON_RBBM_ACTIVE)))
            break;
    }
    if (k == 1) {
        radeon_dead = 1;                /* (bus mastering left off) */
        return -1;
    }
    radeon_recover_waited = k;
    if (!(radeon.flags & RADEON_PCIE))
        radeon_wr(RADEON_BUS_CNTL, bus & ~RADEON_BUS_MASTER_DIS);
    if (radeon_engine_reset() != 0) {
        if (!(radeon.flags & RADEON_PCIE))
            radeon_wr(RADEON_BUS_CNTL, bus | RADEON_BUS_MASTER_DIS);
        radeon_dead = 1;
        return -1;
    }
    return 0;
}

/* (cold) The recovery: the R500 family's own (r500_recover, after the same first steps as above: the count, the
 * card-dead flag cleared, the CP's queue off), the others' as before (radeon_engine_recover_r100) */
MGA_COLD_ONCE int radeon_engine_recover(void)
{
    if (!(radeon.flags & RADEON_R500) || !radeon.mmio)
        return radeon_engine_recover_r100();
    radeon_recovers++;
    radeon_dead = 0;
    radeon_wr(RADEON_CP_CSQ_CNTL, RADEON_CSQ_PRIDIS_INDDIS);
    return r500_recover();
}

void radeon_set_target(uint32_t off, int pitch_bytes, int bpp)
{
    t_off = off;
    t_pitch = pitch_bytes;
    t_bpp = bpp;
    t_bytes = bpp == 8 ? 1 : bpp == 24 ? 3 : bpp == 32 ? 4 : 2;
    t_dt = bpp == 8 ? RADEON_DT_CI8 : bpp == 15 ? RADEON_DT_ARGB1555 : bpp == 16 ? RADEON_DT_RGB565
         : bpp == 24 ? RADEON_DT_RGB888 : RADEON_DT_ARGB8888;
}

void radeon_set_clip(int x0, int y0, int x1, int y1)
{
    c_x0 = x0, c_y0 = y0, c_x1 = x1, c_y1 = y1;
}

/* The rectangle at (*x, *y), *w by *h, trimmed to the clip: 0 when nothing is left; *dx and *dy say how far its
 * corner moved. */
static int trim(int *x, int *y, int *w, int *h, int *dx, int *dy)
{
    int x0 = *x, y0 = *y, x1 = *x + *w, y1 = *y + *h;
    if (x0 < c_x0) x0 = c_x0;
    if (y0 < c_y0) y0 = c_y0;
    if (x1 > c_x1) x1 = c_x1;
    if (y1 > c_y1) y1 = c_y1;
    if (x1 <= x0 || y1 <= y0)
        return 0;
    *dx = x0 - *x, *dy = y0 - *y;
    *x = x0, *y = y0, *w = x1 - x0, *h = y1 - y0;
    return 1;
}

/* A surface's pitch-and-offset word (radeon_exa.c's RADEONGetOffsetPitch: the pitch in 64-byte units at bit 22, the
 * offset, in the chip's own address space, in 1 KB units), the offset's part below 1 KB moved into x (*xadd). */
static uint32_t pitch_offset(uint32_t off, int pitch_bytes, int *xadd)
{
    *xadd = (int)((off & 1023u) / (uint32_t)t_bytes);
    return ((uint32_t)(pitch_bytes / 64) << 22) | ((radeon.fb_location + off) >> 10);
}

static uint32_t yx(int x, int y) { return ((uint32_t)y << 16) | ((uint32_t)x & 0xFFFFu); }

static uint32_t master(uint32_t extra)
{
    return RADEON_GMC_DST_PITCH_OFFSET_CNTL | t_dt << RADEON_GMC_DST_DATATYPE_SHIFT | RADEON_GMC_CLR_CMP_CNTL_DIS |
           extra;
}

static uint32_t pixel(uint32_t v) { return t_bpp == 8 ? v & 0xFFu : t_bpp == 32 ? v : t_bpp == 24 ? v & 0xFFFFFFu : v & 0xFFFFu; }

void radeon_fill(int x, int y, int w, int h, uint32_t value)
{
    int dx, dy, xa;
    uint32_t po;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    po = pitch_offset(t_off, t_pitch, &xa);
    settle();
    fifo_wait(6);
    eng_wr(RADEON_DP_GUI_MASTER_CNTL, master(RADEON_GMC_BRUSH_SOLID_COLOR | RADEON_GMC_SRC_DATATYPE_COLOR | RADEON_ROP3_P));
    eng_wr(RADEON_DP_BRUSH_FRGD_CLR, pixel(value));
    eng_wr(RADEON_DP_CNTL, RADEON_DST_X_LEFT_TO_RIGHT | RADEON_DST_Y_TOP_TO_BOTTOM);
    eng_wr(RADEON_DST_PITCH_OFFSET, po);
    eng_wr(RADEON_DST_Y_X, yx(x + xa, y));
    eng_wr(RADEON_DST_WIDTH_HEIGHT, ((uint32_t)w << 16) | (uint32_t)h);
}

/* A fill writing only mask's bits (DP_WRITE_MASK, all ones otherwise: chip.c): a Z24S8 buffer's depth or stencil
 * alone, a colour mask's channels (RX5). */
void radeon_fill_masked(int x, int y, int w, int h, uint32_t value, uint32_t mask)
{
    if (mask == 0xFFFFFFFFu) {
        radeon_fill(x, y, w, h, value);
        return;
    }
    settle();
    fifo_wait(1);
    eng_wr(RADEON_DP_WRITE_MASK, mask);
    radeon_fill(x, y, w, h, value);
    fifo_wait(1);
    eng_wr(RADEON_DP_WRITE_MASK, 0xFFFFFFFFu);
}

/* A copy from (sx, sy) of src to (x, y) of the target, already trimmed; the direction chosen so an overlap reads
 * before it writes (RADEONCopy: a right-to-left or bottom-to-top copy starts at its far corner). */
static void blt(uint32_t src_off, int src_pitch, int sx, int sy, int x, int y, int w, int h)
{
    int same = src_off == t_off && src_pitch == t_pitch, xs, xd;
    uint32_t cntl = 0, spo = pitch_offset(src_off, src_pitch, &xs), dpo = pitch_offset(t_off, t_pitch, &xd);
    sx += xs, x += xd;
    if (!same || sx >= x)
        cntl |= RADEON_DST_X_LEFT_TO_RIGHT;
    else
        sx += w - 1, x += w - 1;
    if (!same || sy >= y)
        cntl |= RADEON_DST_Y_TOP_TO_BOTTOM;
    else
        sy += h - 1, y += h - 1;
    settle();
    fifo_wait(7);
    eng_wr(RADEON_DP_GUI_MASTER_CNTL, master(RADEON_GMC_SRC_PITCH_OFFSET_CNTL | RADEON_GMC_BRUSH_NONE |
                                            RADEON_GMC_SRC_DATATYPE_COLOR | RADEON_ROP3_S | RADEON_DP_SRC_SOURCE_MEMORY));
    eng_wr(RADEON_DP_CNTL, cntl);
    eng_wr(RADEON_DST_PITCH_OFFSET, dpo);
    eng_wr(RADEON_SRC_PITCH_OFFSET, spo);
    eng_wr(RADEON_SRC_Y_X, yx(sx, sy));
    eng_wr(RADEON_DST_Y_X, yx(x, y));
    eng_wr(RADEON_DST_HEIGHT_WIDTH, ((uint32_t)h << 16) | (uint32_t)w);
}

void radeon_copy(int sx, int sy, int dx, int dy, int w, int h)
{
    int mx, my;
    if (w <= 0 || h <= 0 || sx < 0 || sy < 0 || !trim(&dx, &dy, &w, &h, &mx, &my))
        return;
    blt(t_off, t_pitch, sx + mx, sy + my, dx, dy, w, h);
}

void radeon_copy_from(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h)
{
    int mx, my;
    if (w <= 0 || h <= 0 || sx < 0 || sy < 0 || !trim(&dx, &dy, &w, &h, &mx, &my))
        return;
    blt(src_off, src_pitch_bytes, sx + mx, sy + my, dx, dy, w, h);
}

/* Pixels from the CPU written into VRAM through the window, the engine idle first (as radeon_exa.c's upload). */
void radeon_image(int x, int y, int w, int h, const void *px, int stride)
{
    int dx, dy, j;
    const uint8_t *p = (const uint8_t *)px;
    if (w <= 0 || h <= 0 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    radeon_sync(1000000);
    p += (long)dy * stride + (long)dx * t_bytes;
    for (j = 0; j < h; j++, p += stride) {
        volatile uint8_t *d = radeon.fb + t_off + (uint32_t)(y + j) * (uint32_t)t_pitch + (uint32_t)x * (uint32_t)t_bytes;
        int i;
        for (i = 0; i < w * t_bytes; i++)
            d[i] = p[i];
    }
    radeon_vram_written(t_off + (uint32_t)(y + h - 1) * (uint32_t)t_pitch + (uint32_t)(x + w - 1) * (uint32_t)t_bytes);
}

static uint32_t rowbuf[2048 / 32 + 1];

/* Colour expansion from host data: each row's bits from bit dx, the leftmost pixel in bit 7 of the first byte
 * (BYTE_MSB_TO_LSB), padded with clear bits to whole dwords and drawn at the padded width with clear bits left
 * alone (MONO_FG_LA): the same pixels whether or not the engine pads rows itself. Opaque: the background filled
 * first. */
void radeon_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, unsigned flags)
{
    int dx, dy, j, i, dwords, xa, n = 0, total;
    uint32_t po;
    if (w <= 0 || h <= 0 || w > 2048 || !trim(&x, &y, &w, &h, &dx, &dy))
        return;
    if (!(flags & RADEON_MONO_TRANSPARENT))
        radeon_fill(x, y, w, h, bg);
    dwords = (w + 31) / 32;
    total = dwords * h;
    po = pitch_offset(t_off, t_pitch, &xa);
    settle();
#if !defined(MGA_GLOS)  /* (GLOS's kernel has no command processor, nocp.c: nor this path's 16 KB packet) */
    if ((radeon.flags & RADEON_R200) && radeon_cp_running()) {
        /* (the R200 plan's R2-2) The R200's microcode takes no HOST_DATA register writes in type-0 packets (DTWOD's
         * colour expansion through the ring stopped the engine): CNTL_HOSTDATA_BLT packets instead, the DRM's and
         * X.org's way, the destination clipped to the rows' real width; at most 4096 data dwords a packet. */
        static uint32_t pk[10 + 4096];
        const int per = 4096 / dwords;
        int r0, r;
        for (r0 = 0; r0 < h; r0 += per) {
            const int rows = h - r0 < per ? h - r0 : per;
            uint32_t *d = pk + 10;
            pk[0] = RADEON_CP_PACKET3(RADEON_CNTL_HOSTDATA_BLT, (uint32_t)(dwords * rows) + 8u);
            pk[1] = master(RADEON_GMC_DST_CLIPPING | RADEON_GMC_BRUSH_NONE | RADEON_GMC_SRC_DATATYPE_MONO_FG_LA |
                           RADEON_GMC_BYTE_MSB_TO_LSB | RADEON_ROP3_S | RADEON_DP_SRC_SOURCE_HOST_DATA |
                           RADEON_GMC_WR_MSK_DIS);
            pk[2] = po;
            pk[3] = yx(x + xa, y + r0);
            pk[4] = yx(x + xa + w, y + r0 + rows);
            pk[5] = pixel(fg), pk[6] = pixel(bg);
            pk[7] = yx(x + xa, y + r0);
            pk[8] = (uint32_t)rows << 16 | (uint32_t)(dwords * 32);
            pk[9] = (uint32_t)(dwords * rows);
            for (r = 0; r < rows; r++) {
                const uint8_t *src = bits + (long)(dy + r0 + r) * stride;
                uint8_t *o = (uint8_t *)d;
                memset(d, 0, (size_t)dwords * 4);
                if ((dx & 7) == 0)
                    memcpy(o, src + dx / 8, (size_t)((w + 7) / 8));
                else
                    for (i = 0; i < w; i++) {
                        int b = dx + i;
                        if (src[b >> 3] & (0x80 >> (b & 7)))
                            o[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
                    }
                if (w & 7)
                    o[(w - 1) >> 3] &= (uint8_t)(0xFF00 >> (w & 7));
                d += dwords;
            }
            radeon_cp_out(pk, 10 + dwords * rows);
        }
        (void)n, (void)total, (void)j;
        return;
    }
#endif
    fifo_wait(6);
    eng_wr(RADEON_DP_GUI_MASTER_CNTL, master(RADEON_GMC_BRUSH_NONE | RADEON_GMC_SRC_DATATYPE_MONO_FG_LA |
                                            RADEON_GMC_BYTE_MSB_TO_LSB | RADEON_ROP3_S | RADEON_DP_SRC_SOURCE_HOST_DATA));
    eng_wr(RADEON_DP_SRC_FRGD_CLR, pixel(fg));
    eng_wr(RADEON_DP_CNTL, RADEON_DST_X_LEFT_TO_RIGHT | RADEON_DST_Y_TOP_TO_BOTTOM);
    eng_wr(RADEON_DST_PITCH_OFFSET, po);
    eng_wr(RADEON_DST_Y_X, yx(x + xa, y));
    eng_wr(RADEON_DST_HEIGHT_WIDTH, ((uint32_t)h << 16) | (uint32_t)(dwords * 32));
    for (j = 0; j < h; j++) {
        const uint8_t *src = bits + (long)(dy + j) * stride;
        uint8_t *o = (uint8_t *)rowbuf;
        memset(rowbuf, 0, (size_t)dwords * 4);
        if ((dx & 7) == 0)
            memcpy(o, src + dx / 8, (size_t)((w + 7) / 8));
        else
            for (i = 0; i < w; i++) {
                int b = dx + i;
                if (src[b >> 3] & (0x80 >> (b & 7)))
                    o[i >> 3] |= (uint8_t)(0x80 >> (i & 7));
            }
        if (w & 7)                                  /* (bits past the row's end clear) */
            o[(w - 1) >> 3] &= (uint8_t)(0xFF00 >> (w & 7));
        for (i = 0; i < dwords; i++, n++) {
            if ((n & 7) == 0)
                fifo_wait(8);
            eng_wr(n == total - 1 ? RADEON_HOST_DATA_LAST : RADEON_HOST_DATA0 + (uint32_t)(n & 7) * 4u, rowbuf[i]);
        }
    }
}

/* Bytes into video memory through the engine, in the command stream (X.org's RADEONHostDataBlit, Mesa's
 * radeonUploadSubImage): no engine sync, ordered with the drawing before and after it. The destination is taken as
 * an 8-bit surface 64 bytes wide (the pitch's unit), so the bytes land as they are whatever the texels' format: a
 * half row first when off is 32 bytes into a row, whole rows, a half row last. off and bytes multiples of 32
 * (texture levels: 32-byte aligned, rows padded to 32 bytes); data bytes / 4 dwords. Each packet's surface starts
 * at the kilobyte below its first row, so rows never count high. 0, or -1 (the command processor not running:
 * the caller writes video memory itself, with the engine idle).
 * Each packet goes to the ring whole (radeon_cp_out_parts). Written as two radeon_cp_out calls, its head and then
 * its data, the head could go to the chip alone (the second call's wait for room, or the first's commit once 256
 * dwords waited): a program frozen there by GLOS's late take, or killed, left the command processor waiting inside
 * the packet for data that never came, the engine stuck through every reset (athlon64's X1650 Pro at a session
 * switch, 2026-12-19; GLQuake's lightmaps go this way since 12-18). */
static void upload_rows(uint32_t off, int x, int w, int rows, const uint32_t *data)
{
    uint32_t p[10], rem = off & 1023u, dwords = (uint32_t)(w / 4) * (uint32_t)rows;
    int y = (int)(rem / 64u);
    p[0] = RADEON_CP_PACKET3(RADEON_CNTL_HOSTDATA_BLT, dwords + 8u);
    p[1] = RADEON_GMC_DST_PITCH_OFFSET_CNTL | RADEON_GMC_DST_CLIPPING | RADEON_GMC_BRUSH_NONE |
           (uint32_t)RADEON_DT_CI8 << RADEON_GMC_DST_DATATYPE_SHIFT | RADEON_GMC_SRC_DATATYPE_COLOR | RADEON_ROP3_S |
           RADEON_DP_SRC_SOURCE_HOST_DATA | RADEON_GMC_CLR_CMP_CNTL_DIS | RADEON_GMC_WR_MSK_DIS;
    p[2] = 1u << 22 | (radeon.fb_location + (off - rem)) >> 10;
    p[3] = (uint32_t)y << 16 | (uint32_t)x;
    p[4] = (uint32_t)(y + rows) << 16 | (uint32_t)(x + w);
    p[5] = 0xFFFFFFFFu, p[6] = 0xFFFFFFFFu;
    p[7] = (uint32_t)y << 16 | (uint32_t)x;
    p[8] = (uint32_t)rows << 16 | (uint32_t)w;
    p[9] = dwords;
    radeon_cp_out_parts(p, 10, data, (int)dwords);
}

int radeon_upload(uint32_t off, const uint32_t *data, uint32_t bytes)
{
    if (!radeon_cp_running() || (off & 31u) || (bytes & 31u) || !bytes || off + bytes > radeon.vram_bytes)
        return -1;
    settle();
    if (off & 63u) {                            /* (the second half of a 64-byte row) */
        upload_rows(off - 32u, 32, 32, 1, data);
        off += 32u, data += 8, bytes -= 32u;
    }
    while (bytes >= 64u) {
        uint32_t rows = bytes / 64u, left = (1024u - (off & 1023u)) / 64u;
        if (rows > left)
            rows = left;                        /* (to the next kilobyte: the next packet starts a surface there) */
        if (rows > 120u)
            rows = 120u;
        upload_rows(off, 0, 64, (int)rows, data);
        off += rows * 64u, data += rows * 16u, bytes -= rows * 64u;
    }
    if (bytes)
        upload_rows(off, 0, 32, 1, data);
    /* The pixel cache flushed after the blit, then the engine waited for (the DRM's radeon_cp_dispatch_texture:
     * "this ensures the texture data is written out to memory before rendering continues"): without the flush a
     * small update stayed in the cache and the triangles after it sampled the old texels (DOS-GL's conformance t18
     * and t32 on the P3: a 16 x 16 lightmap's rectangles never showed; larger uploads push themselves out). */
    if (radeon.flags & RADEON_R300) {
        /* (the R300's: its 2D cache flushed by DSTCACHE_CTLSTAT, as RX1 found, then the engine waited for; and the
         * texture cache's tags invalidated, so the next draw samples the new texels: RX4) */
        radeon_cp_reg(RADEON_DSTCACHE_CTLSTAT, R300_DC_FLUSH_ALL_2D);
        radeon_cp_reg(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_HOST_IDLECLEAN);
        radeon_cp_reg(0x4100u, 0);                          /* R300_TX_INVALTAGS */
        return 0;
    }
    radeon_cp_reg(RADEON_RB3D_DSTCACHE_CTLSTAT, RADEON_RB3D_DC_FLUSH);
    radeon_cp_reg(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_HOST_IDLECLEAN);
    radeon_3d_tex_written();
    return 0;
}
