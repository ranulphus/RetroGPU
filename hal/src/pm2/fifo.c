/* fifo.c - the Permedia 2's input FIFO and the Sync (docs/permedia2.md, PM1). Every graphics register write is a
 * tag/data entry in a FIFO of 256 (InFIFOSpace counts the room); a write to a full FIFO is lost (ErrorFlags bit 0)
 * unless the input disconnect is on, which this layer leaves off as the BIOS does: the waits here come first, so
 * no write needs it, and a stuck engine then costs lost writes, never a held PCI bus. The Sync is TI's (and X.Org's
 * Permedia2Sync, NetBSD's pm2fb_flush_engine): FilterMode passing the Sync tag, Sync, the output FIFO read until the
 * tag comes back, every read only when OutFIFOWords says a word is there (a read of the empty output FIFO is the
 * hazard PM0 kept away from). Every wait bounded (wait.c's clock: polls first, the clock seldom, both must say
 * the time is over); one that runs out marks the engine dead. */
#include "pm2/pm2.h"
#include "pm2/regs_pm2.h"
#include "mga/sys.h"

int pm2_dead;
unsigned pm2_sync_extra;

#define FIFO_TIMEOUT_US 1000000u

static void stuck(const char *what, uint32_t a)
{
    pm2_dead = 1;
    if (pm2_trace)
        pm2_trace(what, a, pm2.r0 ? pm2_rd(PM2_R0_IN_FIFO_SPACE) : 0);
}

int pm2_fifo_wait(unsigned n)
{
    pm2_wait w = { 0, 0, 0 };
    if (pm2_dead || !pm2.r0)
        return -1;
    while (pm2_rd(PM2_R0_IN_FIFO_SPACE) < n)
        if (pm2_wait_over(&w, FIFO_TIMEOUT_US, PM2_POLLS_PER_US * FIFO_TIMEOUT_US)) {
            stuck("fifo-stuck", n);
            return -1;
        }
    return 0;
}

int pm2_sync(uint32_t timeout_us)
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
    return 0;
}

/* (a look, no Sync: no DMA, the FIFO as empty as at pm2_map, FIFODiscon's GP-active bit clear) */
int pm2_idle(void)
{
    if (pm2_dead || !pm2.r0)
        return 0;
    return !(pm2_rd(PM2_R0_DMA_COUNT) & 0xFFFFu) && pm2_rd(PM2_R0_IN_FIFO_SPACE) >= pm2.fifo_idle
           && !(pm2_rd(PM2_R0_FIFO_DISCON) & 0x80000000u);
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
