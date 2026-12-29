/* fifo.c - the Permedia 2's input FIFO and the Sync (docs/3dlabs.md, PM1). Every graphics register write is a
 * tag/data entry in a FIFO of 256 (InFIFOSpace counts the room); a write to a full FIFO is lost (ErrorFlags bit 0)
 * unless the input disconnect is on, which this layer leaves off as the BIOS does: the waits here come first, so
 * no write needs it, and a stuck engine then costs lost writes, never a held PCI bus. The Sync is TI's (and X.Org's
 * Permedia2Sync, NetBSD's pm2fb_flush_engine): FilterMode passing the Sync tag, Sync, the output FIFO read until the
 * tag comes back, every read only when OutFIFOWords says a word is there (a read of the empty output FIFO is the
 * hazard PM0 kept away from). Every wait bounded (wait.c's clock: polls first, the clock seldom, both must say
 * the time is over); one that runs out marks the engine dead. */
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "mga/sys.h"
#include "mga/prof.h"
#if defined(MGA_OW)
#include "rg/device.h"                          /* (Glide's runtime has no C library's printf: rg/log.c's formatter) */
#define snprintf rg_snprintf
#else
#include <stdio.h>
#endif

int pm2_dead;
unsigned pm2_sync_extra;

#define FIFO_TIMEOUT_US 1000000u

static const char *stuck_what;                  /* (the wait that ran out, and its argument: pm2_stop_why) */
static uint32_t stuck_arg;

static void stuck(const char *what, uint32_t a)
{
    pm2_dead = 1;
    stuck_what = what, stuck_arg = a;
    if (pm2_trace)
        pm2_trace(what, a, pm2.r0 ? pm2_rd(PM2_R0_IN_FIFO_SPACE) : 0);
}

/* The room last read, less what callers have reserved since: the room can only have grown, so a reservation within
   it needs no read across the bus (each InFIFOSpace read is a PCI read, ~0.5-1 us, and they were one a triangle).
   Callers write no more than they reserve, as before. pm2_fifo_forget: unknown again (a map, a reset). */
static unsigned room_known;
uint32_t pm2_fifo_reads;
/* (PM2FILL's variants: a pause between polls of a full FIFO (us), and waiting for this much room once it was short,
   so writes go in bursts. 0: neither, as before) */
unsigned pm2_fifo_backoff_us, pm2_fifo_burst;

/* (1: nothing written to the FIFO since a Sync came back, so the engine is idle and a texture write needs no Sync:
   GLQuake's uploads synced once a level, with nothing drawn between the levels) */
int pm2_quiet;
uint32_t *pm2_cap;
uint32_t pm2_cap_n, pm2_cap_max;

void pm2_fifo_forget(void) { room_known = 0, pm2_quiet = 0; }

int pm2_fifo_wait(unsigned n)
{
    pm2_wait w = { 0, 0, 0 };
    uint32_t room;
    if (pm2_dead || !pm2.r0)
        return -1;
    pm2_quiet = 0;
    if (pm2_dma_on)
        return pm2_dma_room(2u * n);
    if (room_known >= n) {
        room_known -= n;
        return 0;
    }
    {
        /* (PROF=1: the host waiting for the chip's room, "fifo") */
        const unsigned want = pm2_fifo_burst > n ? (pm2_fifo_burst < 256u ? pm2_fifo_burst : 256u) : n;
        const int o = PROF_SWITCH(PROF_FIFO);
        while ((room = pm2_rd(PM2_R0_IN_FIFO_SPACE), pm2_fifo_reads++, room) < want) {
            if (pm2_wait_over(&w, FIFO_TIMEOUT_US, PM2_POLLS_PER_US * FIFO_TIMEOUT_US)) {
                stuck("fifo-stuck", n);
                room_known = 0;
                PROF_BACK(o);
                return -1;
            }
            if (pm2_fifo_backoff_us)
                sys_delay_us(pm2_fifo_backoff_us);
        }
        PROF_BACK(o);
    }
    room_known = room > 256u ? 256u - n : room - n;
    return 0;
}

/* (PROF=1: a Sync's whole wait, "sync" - the HAL's splane stage, which the Permedia 2 has no use for) */
static int sync_body(uint32_t timeout_us);

int pm2_sync(uint32_t timeout_us)
{
    const int o = PROF_SWITCH(PROF_SPLANE);
    const int r = sync_body(timeout_us);
    PROF_BACK(o);
    return r;
}

static int sync_body(uint32_t timeout_us)
{
    pm2_wait w = { 0, 0, 0 };
    uint32_t v;
    unsigned extra = 0;
    if (pm2_dead || !pm2.r0)
        return -1;
    while (pm2_rd(PM2_R0_DMA_COUNT) & 0xFFFFu)
        if (pm2_wait_over(&w, timeout_us, PM2_POLLS_PER_US * timeout_us)) {
            stuck("sync-dma", pm2_rd(PM2_R0_DMA_COUNT));
            return -1;
        }
    if (pm2_fifo_wait(2) < 0)
        return -1;
    pm2_wr(PM2_FILTER_MODE, PM2_FILTER_PASS_SYNC);
    pm2_wr(PM2_SYNC, 0);
    if (pm2_dma_on && pm2_dma_flush(1) < 0) {   /* (the buffer's words up to the Sync fetched) */
        stuck("sync-dma-buffer", 0);
        return -1;
    }
    for (;;) {
        while (pm2_rd(PM2_R0_OUT_FIFO_WORDS) == 0)
            if (pm2_wait_over(&w, timeout_us, PM2_POLLS_PER_US * timeout_us)) {
                stuck("sync-timeout", extra);
                return -1;
            }
        v = pm2.r0[PM2_R0_OUT_FIFO >> 2];       /* (OutFIFOWords said a word is there) */
        if (v == PM2_SYNC_TAG)
            break;
        if (++extra > 4096u) {                  /* (a stream that isn't ours: give up) */
            stuck("sync-flood", extra);
            return -1;
        }
    }
    pm2_sync_extra = extra;
    pm2_quiet = 1;
    return 0;
}

/* (a look, no Sync: no DMA, the FIFO as empty as at pm2_map, FIFODiscon's GP-active bit clear) */
int pm2_idle(void)
{
    if (pm2_dead || !pm2.r0)
        return 0;
    return !pm2_dma_pending() && !(pm2_rd(PM2_R0_DMA_COUNT) & 0xFFFFu)
           && pm2_rd(PM2_R0_IN_FIFO_SPACE) >= pm2.fifo_idle
           && !(pm2_rd(PM2_R0_FIFO_DISCON) & 0x80000000u);
}

/* (bench E, 2026-12-24: docs/3dlabs.md, "A killed program's Sync tag") Every pm2_sync takes its own tag back out of
   the output FIFO, so with the engine idle any word there is someone else's: a program killed between its Sync and
   the tag's read leaves that tag, and every pm2_sync after it, this program's and GLOS's 2D module's alike, takes the
   word before its own and comes back one Sync early - a window's drain then waits out the frame inside the present,
   its fence comes back before the copies are drawn, pm2_quiet says idle while the engine draws. Read out here at an
   open or an attach, the engine idle. Cold, after all the drawing code: no function of this file moved. */
MGA_COLD_ONCE int pm2_out_fifo_drop(uint32_t us)
{
    pm2_wait w = { 0, 0, 0 };
    uint32_t n = 0;
    if (!pm2.r0)
        return 0;
    while ((pm2_rd(PM2_R0_DMA_COUNT) & 0xFFFFu) || pm2_rd(PM2_R0_IN_FIFO_SPACE) < 256u
           || (pm2_rd(PM2_R0_FIFO_DISCON) & 0x80000000u))
        if (!us || pm2_wait_over(&w, us, PM2_POLLS_PER_US * us))
            return -1;
    for (; n < 4096u && pm2_rd(PM2_R0_OUT_FIFO_WORDS); n++)
        (void)pm2.r0[PM2_R0_OUT_FIFO >> 2];     /* (OutFIFOWords said a word is there; pm2_rd refuses this one) */
    return (int)n;
}

uint32_t pm2_error_flags(int clear)
{
    uint32_t v;
    if (!pm2.r0)
        return 0;
    v = pm2_rd(PM2_R0_ERROR_FLAGS);
    if (clear && v)
        pm2_wr(PM2_R0_ERROR_FLAGS, v);
    return v;
}

uint32_t pm2_gp_read(uint32_t reg)
{
    if (reg < 0x8000u || reg >= 0x10000u || pm2_sync(100000u) < 0)
        return 0xDEADDEADu;
    return pm2.r0[reg >> 2];
}

uint32_t pm2_soft_resets;

int pm2_soft_reset(void)
{
    pm2_wait w = { 0, 0, 0 };
    /* (the display's registers the reset puts to its own values, kept: VClkCtl 0 stops the pixel clock and the
       ChipConfig the reset gives turns the SVGA on - no picture until a mode set, Glide's live Screamer Rally after a
       failed put-back, 2026-12-14; the timing generator likewise, VideoControl last) */
    uint32_t vclk, cc, discon, ap1, ap2, vtg[12];
    unsigned i;
    if (!pm2.r0)
        return -1;
    vclk = pm2_rd(PM2_R0_VCLK_CTL), cc = pm2_rd(PM2_R0_CHIP_CONFIG), discon = pm2_rd(PM2_R0_FIFO_DISCON);
    ap1 = pm2_rd(PM2_R0_APERTURE_ONE), ap2 = pm2_rd(PM2_R0_APERTURE_TWO);
    for (i = 0; i < 12u; i++)
        vtg[i] = pm2_rd(PM2_R0_SCREEN_BASE + 8u * i);
    pm2_soft_resets++;
    pm2_wr(PM2_R0_RESET_STATUS, 0);
    sys_delay_us(100u);
    while (pm2_rd(PM2_R0_RESET_STATUS) & 0x80000000u)
        if (pm2_wait_over(&w, 100000u, PM2_POLLS_PER_US * 100000u))
            return -1;
    room_known = 0, pm2_quiet = 0, stuck_what = NULL, stuck_arg = 0;
    pm2_dead = 0;
    pm2_dma_reset();
    if (pm2_bios_mem_known) {                   /* (the reset left MemConfig 259fffff: the BIOS's timings again) */
        pm2_wr(PM2_R0_BOOT_ADDRESS, pm2_bios_boot);
        pm2_wr(PM2_R0_MEM_CONFIG, pm2_bios_mem_config);
        sys_delay_us(1000u);
    }
    pm2_wr(PM2_R0_CHIP_CONFIG, cc);
    pm2_wr(PM2_R0_FIFO_DISCON, discon);
    pm2_wr(PM2_R0_APERTURE_ONE, ap1);
    pm2_wr(PM2_R0_APERTURE_TWO, ap2);
    pm2_wr(PM2_R0_BYPASS_MASK, 0xFFFFFFFFu);    /* (all ones, as the mode set writes it: it reads the memory's data) */
    pm2_wr(PM2_R0_VCLK_CTL, vclk);
    for (i = 0; i < 12u; i++)
        pm2_wr(PM2_R0_SCREEN_BASE + 8u * i, vtg[i]);
    return 0;
}

int pm2_fence_pace_look(pm2_fence_pace *p, int shown, int in_blank, int tight)
{
    int look;
    p->n++;
    if (tight)
        return 1;
    if (!shown)
        return (p->n & 127u) == 0;
    if (in_blank && !p->was_blank)
        p->due = p->n + 64u;                    /* (into the blank: the flip taken, the fill a few us later) */
    look = p->n == p->due || (p->was_blank && !in_blank);
    p->was_blank = in_blank;
    return look;
}

uint32_t pm2_fence_issue(pm2_fences *f, uint32_t now_us)
{
    const uint32_t s = ++f->issued;
    f->t_us[s & 3u] = now_us;
    return s;
}

uint32_t pm2_fence_extend(const pm2_fences *f, uint32_t raw, int bits)
{
    const uint32_t d = bits == 16 ? f->issued - ((f->issued - raw) & 0xFFFFu) : raw;
    if ((int32_t)(d - f->issued) > 0 || (int32_t)(d - f->done) < 0)
        return f->done;
    return d;
}

void pm2_fence_advance(pm2_fences *f, uint32_t d, uint32_t now_us)
{
    uint32_t s;
    if ((int32_t)(d - f->issued) > 0)
        d = f->issued;
    if ((int32_t)(d - f->done) <= 0)
        return;
    for (s = d - f->done > 4u ? d - 3u : f->done + 1u; (int32_t)(s - d) <= 0; s++) {
        const uint32_t lag = now_us - f->t_us[s & 3u];
        f->lag_us += lag, f->lag_n++;
        if (lag > f->lag_max_us)
            f->lag_max_us = lag;
    }
    f->done = d;
}

void pm2_stop_why(char *buf, unsigned len)
{
    uint32_t vc, l0, l1, c0, c1, t0, t1;
    uint8_t lock;
    if (!buf || !len)
        return;
    if (!pm2.r0) {
        snprintf(buf, len, "region 0 not mapped");
        return;
    }
    vc = pm2_rd(PM2_R0_VIDEO_CONTROL);
    t0 = sys_time_us();
    l0 = pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu, c0 = pm2_rd(PM2_R0_COUNT);
    sys_delay_us(2000u);
    l1 = pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu, c1 = pm2_rd(PM2_R0_COUNT);
    t1 = sys_time_us();
    lock = pm2_dac_read(PM2_DAC_MEMCLK_STATUS);
    snprintf(buf, len, "the wait: %s (%lu); VideoControl %08lx (%s); LineCount %lu then %lu (the video's timing %s); "
             "Count +%lu in %lu us (MClk %s, ~%lu kHz); the memory clock PLL %s (33h %02x); MemConfig %08lx",
             stuck_what ? stuck_what : "none", (unsigned long)stuck_arg, (unsigned long)vc,
             vc & PM2_VC_GP_PENDING ? "a queued flip pending: the GP held for a frame blank" : "no flip pending",
             (unsigned long)l0, (unsigned long)l1, l0 != l1 ? "running" : "STOPPED", (unsigned long)(c1 - c0),
             (unsigned long)(t1 - t0), c1 != c0 ? "running" : "STOPPED",
             (unsigned long)(t1 - t0 ? (uint32_t)hal_div64((uint64_t)(c1 - c0) * 1000u, t1 - t0) : 0),
             lock & PM2_PLL_LOCKED ? "locked" : "NOT LOCKED", lock, (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG));
}
