/* sbci.c - SBCI: the S3 Savage4's command interface (the Savage4 plan's S4-1, docs/savage.md): a 640x480 mode by the
 * BIOS and X's settings after it, colour bars through the frame buffer, then the BCI on (the COB at the top of VRAM,
 * the status the chip writes into VRAM), the GBD, event tags round-tripped, queue floods of NOPs, and, with secs=N,
 * a soak of both for N seconds (the plan's exit: no bus lock in ten minutes). Then text mode.
 *
 *   SBCI [bpp=16|32] [nocob] [secs=N] [reset]
 *
 * reset: X's engine reset once, before the BCI. Lines: SBCI-CHIP, SBCI-STEP (the layer's set-up), SBCI-EVENTS,
 * SBCI-FLOOD, SBCI-SOAK; tests "find", "mode", "bci", "events", "flood", "soak". */
#include "hx.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void step(const char *stage, uint32_t a, uint32_t b)
{
    hx_log("SBCI-STEP %s: %08lx %08lx", stage, (unsigned long)a, (unsigned long)b);
}

static void bars(const savage_mode *m)
{
    static const uint32_t rgb[8] = { 0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000 };
    int x, y;
    for (y = 0; y < m->height; y++) {
        volatile uint8_t *row = savage.fb + (uint32_t)y * m->pitch_bytes;
        for (x = 0; x < m->width; x++) {
            const uint32_t c = rgb[x * 8 / m->width];
            if (m->bpp == 32)
                ((volatile uint32_t *)row)[x] = c;
            else
                ((volatile uint16_t *)row)[x] = (uint16_t)(((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x1F));
        }
    }
}

/* n NOPs then an event, waited for; 0 when the chip passed it */
static int flood(int n)
{
    static uint32_t nops[2560];
    int i;
    for (i = 0; i < n; i++)
        nops[i] = SAVAGE_BCI_NOP;
    if (savage_bci_out(nops, n) != 0)
        return -1;
    return savage_bci_event_wait(savage_bci_event(), 500000u);
}

int main(int argc, char **argv)
{
    int i, bpp = 16, cob = 1, secs = 0, reset = 0, ok;
    savage_mode m;
    uint32_t t0;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "bpp=", 4)) bpp = atoi(argv[i] + 4);
        else if (!strcmp(argv[i], "nocob")) cob = 0;
        else if (!strncmp(argv[i], "secs=", 5)) secs = atoi(argv[i] + 5);
        else if (!strcmp(argv[i], "reset")) reset = 1;
    hx_init(1, argv, "sbci");
    if (savage_find() != 0 || savage_map() != 0) {
        hx_test("find", 0, "no Savage4 mapped");
        hx_done(1);
    }
    hx_test("find", 1, "Savage4 rev %02x, %lu MB, registers %08lx, frame buffer %08lx", savage.revision,
            (unsigned long)(savage.vram_bytes >> 20), (unsigned long)savage.mmio_phys, (unsigned long)savage.fb_phys);
    hx_log("SBCI-CHIP cr40=%02x cr53=%02x cr58=%02x cr66=%02x cr69=%02x bci_cntl=%08lx shadow=%08lx cob=%08lx",
           savage_cr_read(0x40), savage_cr_read(0x53), savage_cr_read(0x58), savage_cr_read(0x66), savage_cr_read(0x69),
           (unsigned long)savage_rd(SAVAGE_BCI_CNTL), (unsigned long)savage_rd(SAVAGE_SHADOW_ADDR),
           (unsigned long)savage_rd(SAVAGE_COB_CNTL));
    if (savage_find_mode(640, 480, bpp, &m) != 0 || savage_set_mode(&m) != 0) {
        hx_test("mode", 0, "no 640x480x%d mode", bpp);
        savage_unmap();
        hx_done(1);
    }
    bars(&m);
    hx_test("mode", 1, "mode %03x, pitch %u: colour bars drawn", m.mode, m.pitch_bytes);
    if (reset)
        hx_log("SBCI-STEP engine reset: %s (alt_status %08lx)", savage_engine_reset() == 0 ? "idle" : "STILL BUSY",
               (unsigned long)savage_rd(SAVAGE_ALT_STATUS_WORD0));
    savage_trace = step;
    ok = savage_bci_init(cob) == 0;
    hx_test("bci", ok, ok ? "running%s; shadow status at VRAM %08lx" : "the first event never came back%s",
            cob ? " with the COB" : " without the COB", (unsigned long)(savage_bci_vram_top() + 4096u - 32u));
    if (!ok) {
        savage_text_mode();
        savage_unmap();
        hx_done(1);
    }
    savage_bci_gbd(0, m.pitch_bytes / (bpp / 8), bpp, SAVAGE_BD_TILE_NONE);
    t0 = sys_time_us();
    for (i = 0, ok = 1; i < 1000 && ok; i++)
        ok = savage_bci_event_wait(savage_bci_event(), 100000u) == 0;
    hx_log("SBCI-EVENTS %d round trips in %lu us; shadow 0 %08lx 1 %08lx", i, (unsigned long)(sys_time_us() - t0),
           (unsigned long)savage_shadow_word(0), (unsigned long)savage_shadow_word(1));
    hx_test("events", ok, "%d event tags round-tripped", i);
    t0 = sys_time_us();
    for (i = 0, ok = 1; i < 100 && ok; i++)
        ok = flood(2000) == 0;
    hx_log("SBCI-FLOOD %d x 2000 NOPs in %lu us", i, (unsigned long)(sys_time_us() - t0));
    hx_test("flood", ok, "%d floods of 2000 NOPs, each followed by an event", i);
    if (ok && secs > 0) {
        unsigned long rounds = 0;
        t0 = sys_time_us();
        while (ok && sys_time_us() - t0 < (uint32_t)secs * 1000000u) {
            ok = flood(1 + (int)(rounds * 37u % 2500u)) == 0;
            rounds++;
            if ((rounds & 1023u) == 0)
                hx_log("SBCI-SOAK %lu rounds, %lu s", rounds, (unsigned long)((sys_time_us() - t0) / 1000000u));
        }
        hx_test("soak", ok, "%lu rounds in %d s", rounds, secs);
    }
    savage_text_mode();
    savage_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
