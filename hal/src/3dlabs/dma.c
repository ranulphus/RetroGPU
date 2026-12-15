/* dma.c - the Permedia 2's input DMA: the graphics registers' writes collected in a buffer in the PC's memory and
 * fetched by the chip (TI PRM 3.2.4: DMAAddress, then DMACount starts a transfer of under 64 K words into the FIFO, the
 * FIFO's room waited for by the chip itself; one transfer at a time, DMACount 0 when it is done). docs/permedia2.md,
 * "DMA".
 *
 * Why: with the 256-word FIFO the host and the chip overlap by a few triangles, so a frame took their times added
 * (GLQuake 89.6 ms for ~66 of the chip's and ~18 of the host's, 2026-12-13). Through a buffer the host runs ahead by
 * up to half of it.
 *
 * The buffer: DOS memory (sys_dos_alloc; physical = segment x 16 without VDS: plain DOS, GLOS's system VM), 256 KB by
 * default (2026-12-14: about a frame's writes, so the host can run a frame ahead with the device's async swap), in two
 * halves. Each write is a tag/data pair (the PRM's hold format with a count of one: the tag word alone, then its
 * value), or with pm2_dma_pack joins the open header's run (pm2.h's pm2_dma_put: the increment and hold formats,
 * TI PRM 3.2.4), which a kick closes. While a half fills, a transfer of what's waiting starts whenever the chip's DMA is idle; when the half is
 * full, the last of it goes once the transfer before it is done, and the other half (all of whose transfers were done
 * before that one started) is written on. pm2_sync sends what waits and waits for the transfer before its Sync.
 *
 * Where VDS is present (EMM386, a GLOS native machine) the buffer's frames can be lent and taken back: refused there
 * unless forced, until GLOS's guard can stop a killed program's transfers (the coordinator's "DMA in the system VM
 * only"). A transfer only reads the PC's memory. */
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "mga/sys.h"
#include "mga/vds.h"
#include "mga/prof.h"
#include <string.h>

int pm2_dma_on, pm2_dma_pack = 1;
uint32_t pm2_dma_hdr = PM2_DMA_NO_HDR, pm2_dma_last;
unsigned pm2_dma_poll_us;                       /* (a pause between reads of DMACount while waiting: each read is a PCI
                                                   transaction beside the chip's own fetches - A/B, 0 none) */
uint32_t *pm2_dma_buf;
uint32_t pm2_dma_wp;
uint32_t pm2_dma_kicks, pm2_dma_waits;

static void *dma_alloc;
static vds_lock_t dma_lock;
static uint32_t dma_phys, half_words, kp, last_check;
static int half;
static int bm_set;                              /* (bus mastering turned on by pm2_dma_start: only then turned off) */
uint16_t pm2_dma_pci_read_at_start, pm2_dma_pci_written_at_start, pm2_dma_pci_read_at_stop, pm2_dma_pci_written_at_stop;

#define KICK_WORDS 256u                         /* (a transfer started once this much waits and the DMA is idle) */
#define CHECK_WORDS 256u                        /* (the DMA's state read once this much is written: a PCI read) */
#define SPARE_WORDS 64u                         /* (a half's end kept clear: a caller writing past its reservation
                                                   writes into the spare, not the other half's words in flight) */

static uint32_t half_start(int h) { return (uint32_t)h * half_words; }

static void pci_command(uint16_t v)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)pm2.bus << 16) | ((uint32_t)pm2.dev << 11) | 4u);
    sys_outl(0xCFC, v);
}

static int dma_idle(void) { return (pm2_rd(PM2_R0_DMA_COUNT) & 0xFFFFu) == 0; }

/* (the transfer before done: bounded at a second, the engine dead after) */
static int wait_idle(void)
{
    pm2_wait w = { 0, 0, 0 };
    int o;
    if (dma_idle())
        return 0;
    pm2_dma_waits++;
    o = PROF_SWITCH(PROF_FIFO);
    while (!dma_idle()) {
        if (pm2_wait_over(&w, 1000000u, PM2_POLLS_PER_US * 1000000u)) {
            pm2_dead = 1;
            PROF_BACK(o);
            return -1;
        }
        if (pm2_dma_poll_us)
            sys_delay_us(pm2_dma_poll_us);
    }
    PROF_BACK(o);
    return 0;
}

static void kick(void)
{
    pm2_dma_hdr = PM2_DMA_NO_HDR;               /* (its count final: the chip may read it from now on) */
    pm2.r0[PM2_R0_DMA_ADDRESS >> 2] = dma_phys + kp * 4u;
    pm2.r0[PM2_R0_DMA_COUNT >> 2] = pm2_dma_wp - kp;
    kp = pm2_dma_wp, last_check = pm2_dma_wp;
    pm2_dma_kicks++;
}

int pm2_dma_flush(int wait)
{
    if (!pm2_dma_on || pm2_dead)
        return pm2_dead ? -1 : 0;
    if (pm2_dma_wp != kp) {
        if (wait_idle() < 0)
            return -1;
        kick();
    }
    return wait ? wait_idle() : 0;
}

int pm2_dma_room(uint32_t words)
{
    if (pm2_dead)
        return -1;
    if (pm2_dma_wp + words + SPARE_WORDS > half_start(half) + half_words) {
        /* (this half full: its last part sent once the transfer before is done; then the other half, whose
           transfers all finished before that one started) */
        if (pm2_dma_flush(0) < 0)
            return -1;
        half ^= 1;
        pm2_dma_wp = kp = last_check = half_start(half);
        pm2_dma_hdr = PM2_DMA_NO_HDR;
        if (words + SPARE_WORDS > half_words)
            return -1;
        return 0;
    }
    if (pm2_dma_wp - last_check >= CHECK_WORDS) {
        last_check = pm2_dma_wp;
        if (pm2_dma_wp - kp >= KICK_WORDS && dma_idle())
            kick();
    }
    return 0;
}

void pm2_dma_poke(void)
{
    if (pm2_dma_on && !pm2_dead && pm2_dma_wp != kp && dma_idle())
        kick();
}

int pm2_dma_pending(void) { return pm2_dma_on && (pm2_dma_wp != kp || !dma_idle()); }

int pm2_dma_start(unsigned kb, int force, const char **why)
{
    uint16_t seg;
    uint32_t lin, bytes;
    *why = "";
    if (pm2_dma_on)
        return 0;
    if (!pm2.r0 || pm2_dead)
        return *why = "the chip not mapped or its engine stopped", -1;
    if (!dma_idle())                            /* (a transfer still counted - a killed program's, its settle DEAD -
                                                   would go on reading the PC's memory once bus mastering is on) */
        return *why = "DMACount isn't 0: a transfer left by another program (bus mastering not turned on)", -1;
    if (!force && vds_present())
        return *why = "VDS is present (EMM386, or a GLOS machine): the buffer's frames may be taken back while the chip "
                      "reads them (DGL_PM2_DMA=force overrides)", -1;
    if (kb < 16u)
        kb = 16u;
    if (kb > PM2_DMA_MAX_KB)
        kb = PM2_DMA_MAX_KB;
    for (; kb >= 16u; kb /= 2u) {
        bytes = kb * 1024u;
        if ((dma_alloc = sys_dos_alloc(bytes + 32u, &seg)) != NULL)
            break;
    }
    if (!dma_alloc)
        return *why = "no DOS memory for a buffer of 16 KB", -1;
    lin = (uint32_t)seg << 4;
    dma_phys = (lin + 31u) & ~31u;
    pm2_dma_buf = (uint32_t *)dma_alloc + (dma_phys - lin) / 4u;
    if (vds_lock(dma_phys, bytes, &dma_lock) != 0) {
        sys_dos_free(dma_alloc);
        dma_alloc = NULL, pm2_dma_buf = NULL;
        return *why = "VDS: the buffer isn't contiguous", -1;
    }
    dma_phys = dma_lock.phys;
    (void)pm2_sync(500000u);                    /* (the FIFO's writes before done: the order kept) */
    /* (bus mastering, PCI command bit 2: set only if it isn't, by reading the register as it is now and changing that
       bit alone; at the stop cleared only if set here, again bit 2 alone of what reads then. Never a saved whole word
       written back: bench E 2026-12-14 found 0006 - I/O decode off - after a DMA run, the saved word's bit 0 clear) */
    pm2_dma_pci_read_at_start = (uint16_t)pm2_pci_read(0x04);
    pm2_dma_pci_written_at_start = 0;
    bm_set = !(pm2_dma_pci_read_at_start & 4u);
    if (bm_set) {
        pm2_dma_pci_written_at_start = (uint16_t)(pm2_dma_pci_read_at_start | 4u);
        pci_command(pm2_dma_pci_written_at_start);
    }
    half_words = bytes / 8u, half = 0;
    pm2_dma_wp = kp = last_check = 0;
    pm2_dma_hdr = PM2_DMA_NO_HDR;
    pm2_dma_kicks = pm2_dma_waits = 0;
    pm2_dma_on = 1;
    return (int)kb;
}

void pm2_dma_stop(void)
{
    int idle;
    if (!pm2_dma_on)
        return;
    idle = pm2_dead ? dma_idle() : pm2_dma_flush(1) == 0;
    pm2_dma_on = 0;
    pm2_dma_hdr = PM2_DMA_NO_HDR;
    if (idle)
        vds_unlock(&dma_lock);                  /* (not idle: the lock kept, the chip may still read it) */
    if (idle) {
        sys_dos_free(dma_alloc);
        dma_alloc = NULL, pm2_dma_buf = NULL;
        pm2_dma_pci_read_at_stop = (uint16_t)pm2_pci_read(0x04);
        pm2_dma_pci_written_at_stop = 0;
        if (bm_set && (pm2_dma_pci_read_at_stop & 4u)) {
            pm2_dma_pci_written_at_stop = (uint16_t)(pm2_dma_pci_read_at_stop & ~4u);
            pci_command(pm2_dma_pci_written_at_stop);
        }
        bm_set = 0;
    }
}

/* After the engine's soft reset: what waited dropped, the transfer under way waited out (the FIFO takes words again) */
void pm2_dma_reset(void)
{
    pm2_wait w = { 0, 0, 0 };
    if (!pm2_dma_on)
        return;
    while (!dma_idle() && !pm2_wait_over(&w, 100000u, PM2_POLLS_PER_US * 100000u))
        ;
    half = 0;
    pm2_dma_wp = kp = last_check = 0;
    pm2_dma_hdr = PM2_DMA_NO_HDR;
}
