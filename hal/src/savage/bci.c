/* bci.c - the S3 Savage4's Burst Command Interface (docs/savage.md, the Savage4 plan's S4-1): every command goes in
 * through a 128 KB write window in the register BAR (MMIO + 0x10000) to a 32-entry queue that overflows into a 128 KB
 * command overflow buffer (COB) at the top of VRAM. The layer never reads the engine's status register in a loop (X's
 * man page: reading it under load can lock the PCI bus on some Savages): the chip writes its status into VRAM
 * instead (shadow status, X's place without DRI: the last 32 bytes of the 4 KB above the cursor, under the COB),
 * word 0 the queue's count, word 1 the last event tag. Room is waited for against X's high threshold (a command at
 * most 2560 entries), idleness by an event tag after a wait for both engines (X's ShadowWait). Every wait is bounded:
 * a queue that never drains is a stuck engine (savage_dead), and nothing more is written into it.
 * Facts from xf86-video-savage 2.3.9 (savage_accel.c's SavageInitialize2DEngine for the Savage4, savage_driver.c's
 * COB sizing, ShadowWait, ShadowWaitQueue, SavageInitShadowStatus, savage_accel.c's SavageSetGBD_PM), MIT. */
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <string.h>

void (*savage_trace)(const char *stage, uint32_t a, uint32_t b);
#define TRACE(s, a, b) do { if (savage_trace) savage_trace(s, a, b); } while (0)

static int running;
static uint32_t cob_off, cob_size, shadow_off, cursor_off;
static uint32_t thresh_hi, thresh_lo;
static uint16_t tag;

int savage_bci_running(void) { return running; }
uint32_t savage_bci_vram_top(void) { return cursor_off; }

uint32_t savage_shadow_word(int k)
{
    return *(volatile uint32_t *)(savage.fb + shadow_off + 4u * (uint32_t)k);
}

/* Where the layer's own things go at the top of VRAM (X savage_driver.c:1905-1947, 3200-3205): the COB, 128 KB
 * aligned to 128 KB, at the very end ("must END at a 4MB boundary"); the cursor's 4 KB under it; the shadow status
 * in that 4 KB's last 32 bytes */
static void layout(int cob)
{
    cob_size = cob ? 0x20000u : 0u;
    cob_off = (savage.vram_bytes - 0x20000u) & ~0x1FFFFu;
    cursor_off = cob_off - 4096u;
    shadow_off = cursor_off + 4096u - 32u;
    if (cob) {
        thresh_hi = cob_size / 4u + 32u - 2560u;            /* ("max command size: 2560 entries") */
        thresh_lo = thresh_hi - 2560u;
    } else
        thresh_hi = 32u, thresh_lo = 0u;
}

int savage_bci_init(int cob)
{
    uint16_t t;
    if (!savage.mmio || savage_dead)
        return -1;
    layout(cob);
    savage_wr(SAVAGE_BCI_CNTL, savage_rd(SAVAGE_BCI_CNTL) & 0x3FF0u);                          /* BCI off */
    memset((void *)(savage.fb + shadow_off), 0, 32);
    if (cob)
        savage_wr(SAVAGE_COB_CNTL, (cob_off >> 11) | (2u << 29));      /* (index 2: 0x8000 << 2 = 128 KB) */
    savage_wr(SAVAGE_SHADOW_THRESH, ((thresh_lo & 0x1FFFE0u) << 11) | ((thresh_hi & 0x1FFFE0u) >> 5));
    savage_wr(SAVAGE_SHADOW_ADDR, (savage.fb_phys + shadow_off) | 1u);
    savage_wr(SAVAGE_BCI_CNTL, savage_rd(SAVAGE_BCI_CNTL) | SAVAGE_BCI_ENABLE | SAVAGE_SHADOW_UPDATE |
                               (cob ? SAVAGE_COB_ENABLE : 0u));
    TRACE("BCI on: BCI_CNTL, COB_CNTL", savage_rd(SAVAGE_BCI_CNTL), cob ? savage_rd(SAVAGE_COB_CNTL) : 0u);
    running = 1;
    tag = 0;
    /* (the first round trip: an event tag through the queue, its number in the shadow status within 50 ms) */
    t = savage_bci_event();
    if (savage_bci_event_wait(t, 50000u) != 0) {
        TRACE("first event FAILED: shadow 0, 1", savage_shadow_word(0), savage_shadow_word(1));
        savage_bci_stop();
        return -1;
    }
    TRACE("first event: shadow 0, 1", savage_shadow_word(0), savage_shadow_word(1));
    return 0;
}

void savage_bci_stop(void)
{
    if (!running)
        return;
    if (!savage_dead)
        (void)savage_bci_idle_wait(500000u);
    running = 0;
    savage_wr(SAVAGE_BCI_CNTL, savage_rd(SAVAGE_BCI_CNTL) & 0x3FF0u);
    savage_wr(SAVAGE_SHADOW_ADDR, 0);           /* (the chip writes no more status into VRAM) */
}

/* Room for n entries (X's ShadowWaitQueue): the queue's count below the high threshold, or, for a command too large
 * for that rule, the queue idle; bounded at half a second */
static int room(int n)
{
    uint32_t t0, slots = SAVAGE_MAXFIFO - (uint32_t)n;
    if (slots < thresh_hi)
        return savage_bci_idle_wait(500000u);
    slots = thresh_hi;
    t0 = sys_time_us();
    while ((savage_shadow_word(0) & SAVAGE_QUEUE_MASK) >= slots)
        if (sys_time_us() - t0 >= 500000u) {
            savage_dead = 1;
            return -1;
        }
    return 0;
}

int savage_bci_out(const uint32_t *d, int n)
{
    volatile uint32_t *w = (volatile uint32_t *)(savage.mmio + SAVAGE_BCI_PORT);
    int i, at = 0;
    if (!running || savage_dead || n <= 0 || n > 2560)
        return -1;
    if (!cob_size) {
        /* (no COB: the chip's 32-entry queue alone. More than it holds would stall the bus on PCI retries, so 16
         * entries at a time, each after the queue is idle: slow, the fallback for X's DisableCOB) */
        for (i = 0; i < n; i += 16) {
            const int k = n - i < 16 ? n - i : 16;
            int j;
            if (savage_bci_idle_wait(500000u) != 0)
                return -1;
            for (j = 0; j < k; j++)
                w[j] = d[i + j];
        }
        return 0;
    }
    if (room(n) != 0)
        return -1;
    /* (each command from the window's start, as X's BCI_GET_PTR; on through it, back to the start after 120 KB) */
    for (i = 0; i < n; i++) {
        w[at++] = d[i];
        if (at >= (int)(SAVAGE_BCI_WRAP / 4u))
            at = 0;
    }
    return 0;
}

uint16_t savage_bci_event(void)
{
    uint32_t p[2];
    tag = (uint16_t)(tag + 1u);
    if (!tag)
        tag = 1;                                /* (0 is the BIOS's: it clears the tag at mode sets) */
    p[0] = SAVAGE_BCI_WAIT | SAVAGE_BCI_WAIT_2D | SAVAGE_BCI_WAIT_3D;
    p[1] = SAVAGE_BCI_EVENT_TAG | tag;
    (void)savage_bci_out(p, 2);
    return tag;
}

int savage_bci_event_wait(uint16_t t, uint32_t timeout_us)
{
    const uint32_t t0 = sys_time_us();
    if (!running || savage_dead)
        return -1;
    while ((savage_shadow_word(1) & 0xFFFFu) != t)
        if (sys_time_us() - t0 >= timeout_us) {
            if (timeout_us >= 500000u)
                savage_dead = 1;
            return -1;
        }
    return 0;
}

int savage_bci_idle_wait(uint32_t timeout_us)
{
    uint32_t p[2];
    const uint32_t t0 = sys_time_us();
    volatile uint32_t *w = (volatile uint32_t *)(savage.mmio + SAVAGE_BCI_PORT);
    if (!running || savage_dead)
        return -1;
    /* (an event straight into the window, not through savage_bci_out: room() calls this) */
    tag = (uint16_t)(tag + 1u);
    if (!tag)
        tag = 1;
    p[0] = SAVAGE_BCI_WAIT | SAVAGE_BCI_WAIT_2D | SAVAGE_BCI_WAIT_3D;
    p[1] = SAVAGE_BCI_EVENT_TAG | tag;
    w[0] = p[0], w[1] = p[1];
    while ((savage_shadow_word(1) & 0xFFFFu) != tag)
        if (sys_time_us() - t0 >= timeout_us) {
            if (timeout_us >= 500000u)
                savage_dead = 1;
            return -1;
        }
    return 0;
}

/* The global bitmap descriptor by its registers, after the mode set (X's SavageSetGBD_PM for the Savage4: the stride
 * in pixels ("HW uses width"), the bpp, the tiling, block write off; BCI enable and BD64 ORed into the high dword;
 * CR31 bit 0 (the A0000 view of 8 MB) off; the primary and secondary descriptors the same) */
int savage_bci_gbd(uint32_t off, int stride_px, int bpp, uint32_t tile)
{
    const uint32_t hi = SAVAGE_BD_STRIDE(stride_px) | SAVAGE_BD_BPP(bpp) | tile | SAVAGE_BD_BW_DISABLE;
    if (!savage.mmio || savage_dead)
        return -1;
    if (running && savage_bci_idle_wait(500000u) != 0)
        return -1;
    savage_cr_write(SAVAGE_CR_BLOCK_WRITE, (uint8_t)(savage_cr_read(SAVAGE_CR_BLOCK_WRITE) | 0x10));
    savage_cr_write(SAVAGE_CR_MEMCFG, (uint8_t)(savage_cr_read(SAVAGE_CR_MEMCFG) & ~0x01));
    savage_sr_write(0x01, (uint8_t)(savage_sr_read(0x01) & ~0x20));     /* (the screen on) */
    savage_wr(SAVAGE_GBD_LO, off);
    savage_wr(SAVAGE_GBD_HI, hi | SAVAGE_GBD_BCI_ENABLE | 1u);          /* (BD64) */
    savage_wr(SAVAGE_PBD_LO, off);
    savage_wr(SAVAGE_PBD_HI, hi);
    savage_wr(SAVAGE_SBD_LO, off);
    savage_wr(SAVAGE_SBD_HI, hi);
    return 0;
}
