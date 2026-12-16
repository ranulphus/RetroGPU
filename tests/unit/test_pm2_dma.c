/* test_pm2_dma.c - the Permedia 2's input DMA (hal/src/3dlabs/dma.c, with fifo.c's waits and Sync) on a model of the
 * chip's DMA controller: DMAAddress then DMACount start a transfer, which the model's "chip" works through a few words
 * at a step (slower than the host writes), DMACount counting down; the words it fetches (as they were at the kick)
 * decoded by TI's hold and increment formats. Checked: what arrives is what was written, in order, across both halves
 * many times, packed or as pairs; no word changed after its kick (a run's header is closed by it); no transfer
 * started while one runs; a Sync waits for the buffer's words and reads its tag back; refused where VDS is present
 * unless forced; stopped cleanly; a buffer of 256 KB. */
#include "unit.h"
#include <stdlib.h>
#include <string.h>
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "mga/sys.h"
#include "mga/vds.h"

pm2_chip pm2;
int pm2_dead;
void (*pm2_trace)(const char *step, uint32_t a, uint32_t b);
uint32_t pm2_bios_mem_config, pm2_bios_boot;
int pm2_bios_mem_known;
unsigned pm2_sync_extra;
static uint32_t regs[0x4000];               /* (region 0: the graphics registers to 0xFFFF too) */
static uint32_t dos_mem[(256u * 1024u + 64u) / 4u + 16u];
static int vds_on;

/* the chip: the transfer under way (its words as they were at the kick: a word the host changes afterwards is
   counted), what it has fetched, decoded by TI PRM 3.2.4's formats - hold (mode 0: count + 1 words to the tag) and
   increment (mode 1: to the tag, the tag + 1, ...); a header's words may run across transfers */
#define MAX_FETCH 60000u
static uint32_t cur_addr, cur_left, busy, fetched[MAX_FETCH][2], nfetched, kicks_busy, speed = 3;
static uint32_t snap[(256u * 1024u) / 4u], snap_at, changed_after_kick, headers;
static uint32_t dec_tag, dec_mode, dec_left;

static void chip_step(unsigned words)
{
    if (!busy && regs[PM2_R0_DMA_COUNT >> 2]) {
        busy = 1, cur_addr = regs[PM2_R0_DMA_ADDRESS >> 2], cur_left = regs[PM2_R0_DMA_COUNT >> 2];
        snap_at = cur_addr;
        memcpy(snap, &dos_mem[(cur_addr - 0x10000u) / 4u], cur_left * 4u);
    } else if (busy && regs[PM2_R0_DMA_COUNT >> 2] != cur_left)
        kicks_busy++;                           /* (DMACount written while a transfer ran) */
    while (busy && words--) {
        const uint32_t w = snap[(cur_addr - snap_at) / 4u];
        changed_after_kick += dos_mem[(cur_addr - 0x10000u) / 4u] != w;
        cur_addr += 4u, cur_left--;
        if (!dec_left) {
            dec_tag = w & 0x7FFu, dec_mode = (w >> 14) & 3u, dec_left = (w >> 16) + 1u, headers++;
            CHECK(dec_mode <= 1u && !(w & 0x3800u));
        } else {
            if (nfetched < MAX_FETCH)
                fetched[nfetched][0] = 0x8000u + dec_tag * 8u, fetched[nfetched][1] = w, nfetched++;
            if (0x8000u + dec_tag * 8u == PM2_SYNC)
                regs[PM2_R0_OUT_FIFO_WORDS >> 2] = 1, regs[PM2_R0_OUT_FIFO >> 2] = PM2_SYNC_TAG;
            if (dec_mode == 1u)
                dec_tag++;
            dec_left--;
        }
        if (!cur_left)
            busy = 0;
        regs[PM2_R0_DMA_COUNT >> 2] = cur_left;
    }
}

/* the system's: time passes (a wait's poll moves the chip on), DOS memory at 1000:0000, no VDS unless vds_on */
static uint32_t now;
uint32_t sys_time_us(void) { return now += 3; }
void sys_delay_us(uint32_t us) { now += us; chip_step(us); }
static uint32_t pci_cmd = 0x0007, pci_writes;  /* (the PCI command register: bus mastering on as the BIOS left it) */
void sys_outl(uint16_t port, uint32_t v) { if (port == 0xCFC) pci_cmd = v & 0xFFFFu, pci_writes++; }
void *sys_dos_alloc(uint32_t bytes, uint16_t *seg) { (void)bytes; *seg = 0x1000; return dos_mem; }
void sys_dos_free(void *p) { (void)p; }
int vds_present(void) { return vds_on; }
int vds_lock(uint32_t lin, uint32_t bytes, vds_lock_t *l) { l->lin = lin, l->bytes = bytes, l->phys = lin; return 0; }
void vds_unlock(vds_lock_t *l) { (void)l; }
uint32_t pm2_pci_read(int reg) { (void)reg; return pci_cmd; }
int pm2_wait_over(pm2_wait *w, uint32_t timeout_us, uint32_t min_polls)
{
    (void)min_polls;
    chip_step(8);
    if (!w->polls++)
        w->t0 = sys_time_us();
    return sys_time_us() - w->t0 >= timeout_us;
}
uint8_t pm2_dac_read(uint8_t index) { (void)index; return 0; }

#include "../../hal/src/3dlabs/fifo.c"
#include "../../hal/src/3dlabs/dma.c"

/* Packed against pairs: a stream like the layer's (vertex stores' runs, an image's data to one tag, scattered state,
   a kick in the middle of a run now and then) arrives the same, nothing changed after its kick. The headers the chip
   read. */
static uint32_t stream_tag(uint32_t i)
{
    const uint32_t k = i % 40u;
    if (k < 11u)
        return 0x230u + (k < 3u ? k : k + 2u);  /* (s, t, q, then r..z: two runs) */
    if (k < 14u)
        return 0x24Au + (k - 11u);              /* (x, y, z of the next store) */
    if (k == 14u)
        return 0x261u;                          /* (DrawTriangle) */
    if (k < 30u)
        return 0x18Du;                          /* (one tag again: hold) */
    return 0x100u + (i * 7u) % 0x60u;           /* (scattered state) */
}

static uint32_t packed_run(int pack, uint32_t writes)
{
    const char *why;
    uint32_t i, bad = 0, h0;
    pm2_dma_pack = pack;
    CHECK(pm2_dma_start(64, 0, &why) > 0);
    nfetched = 0, changed_after_kick = 0, kicks_busy = 0, speed = 5;
    h0 = headers;
    for (i = 0; i < writes && !pm2_dead; i++) {
        CHECK(pm2_fifo_wait(1) == 0);
        pm2_wr(PM2_TAG(stream_tag(i)), i ^ 0x5A5A0000u);
        if (i % speed == 0)
            chip_step(3);
        if (i % 97u == 0)
            pm2_dma_poke();                     /* (a kick in the middle of a run: the run ends there) */
    }
    CHECK(pm2_dma_flush(1) == 0);
    for (i = 0; i < writes && i < nfetched; i++)
        bad += fetched[i][0] != PM2_TAG(stream_tag(i)) || fetched[i][1] != (i ^ 0x5A5A0000u);
    CHECK_EQ(nfetched, writes);
    CHECK_EQ(bad, 0);
    CHECK_EQ(changed_after_kick, 0);
    CHECK_EQ(kicks_busy, 0);
    pm2_dma_stop();
    pm2_dma_pack = 1;
    return headers - h0;
}

int unit_main(void)
{
    const char *why;
    uint32_t i, sent = 0, bad = 0, kb;
    pm2.r0 = regs;
    regs[PM2_R0_IN_FIFO_SPACE >> 2] = 256;
    regs[PM2_R0_OUT_FIFO_WORDS >> 2] = 1, regs[PM2_R0_OUT_FIFO >> 2] = PM2_SYNC_TAG;   /* (the Sync before DMA) */
    /* refused while a transfer is still counted (another program's) */
    regs[PM2_R0_DMA_COUNT >> 2] = 12;
    CHECK(pm2_dma_start(16, 1, &why) < 0);
    CHECK(!pm2_dma_on && strstr(why, "DMACount") != NULL);
    regs[PM2_R0_DMA_COUNT >> 2] = 0;
    /* refused where VDS is present, unless forced */
    vds_on = 1;
    CHECK(pm2_dma_start(16, 0, &why) < 0);
    CHECK(!pm2_dma_on && strstr(why, "VDS") != NULL);
    vds_on = 0;
    /* 16 KB: two halves of 2,048 words; 6,000 writes with the chip a third as fast as the host */
    kb = (uint32_t)pm2_dma_start(16, 0, &why);
    CHECK(kb == 16 && pm2_dma_on);
    for (i = 0; i < 6000u && !pm2_dead; i++) {
        CHECK(pm2_fifo_wait(1) == 0);
        pm2_wr(PM2_TAG(0x230 + (i % 13u)), i * 2654435761u);
        sent++;
        if (i % speed == 0)
            chip_step(2);
    }
    CHECK(pm2_sync(1000000u) == 0);             /* (the buffer's words fetched, the Sync's tag read back) */
    CHECK(!pm2_dead);
    CHECK(kicks_busy == 0);
    /* what arrived: the 6,000 in order, then FilterMode and Sync */
    CHECK(nfetched == sent + 2u);
    for (i = 0; i < sent && i < nfetched; i++)
        bad += fetched[i][0] != PM2_TAG(0x230 + (i % 13u)) || fetched[i][1] != i * 2654435761u;
    CHECK(bad == 0);
    CHECK(nfetched >= 2 && fetched[nfetched - 2][0] == PM2_FILTER_MODE && fetched[nfetched - 1][0] == PM2_SYNC);
    CHECK(pm2_dma_kicks > 2);                   /* (transfers started while the halves filled, not only at the end) */
    CHECK(!pm2_dma_pending());
    /* a second burst with a slow chip: the host waits for transfers, nothing lost */
    nfetched = 0, speed = 9;
    for (i = 0; i < 3000u; i++) {
        CHECK(pm2_fifo_wait(1) == 0);
        pm2_wr(PM2_TAG(0x231), i);
        if (i % speed == 0)
            chip_step(1);
    }
    CHECK(pm2_dma_flush(1) == 0);
    bad = 0;
    for (i = 0; i < 3000u && i < nfetched; i++)
        bad += fetched[i][1] != i;
    CHECK(nfetched == 3000u && bad == 0);
    CHECK(kicks_busy == 0);
    /* stopped: off, the buffer given back; bus mastering was on already: the PCI command never written */
    pm2_dma_stop();
    CHECK(!pm2_dma_on);
    CHECK(pci_writes == 0 && pci_cmd == 0x0007);
    /* bus mastering off at the start: bit 2 set alone; at the stop bit 2 cleared alone of what reads then (here I/O
       decode turned off meanwhile by someone else: left so, not put back from a saved word) */
    pci_cmd = 0x0003, pci_writes = 0;
    CHECK(pm2_dma_start(16, 0, &why) > 0);
    CHECK(pci_cmd == 0x0007 && pci_writes == 1);
    pci_cmd = 0x0006;
    pm2_dma_stop();
    CHECK(pci_cmd == 0x0002 && pci_writes == 2);
    regs[PM2_R0_IN_FIFO_SPACE >> 2] = 256;
    CHECK(pm2_fifo_wait(1) == 0);               /* (the FIFO's own room again) */
    /* packed: the same writes arrive, in under half the headers (a third of these writes are scattered state);
       unpacked: a header a write. 256 KB taken whole. */
    pci_cmd = 0x0007;
    {
        const uint32_t hp = packed_run(1, 20000u), hu = packed_run(0, 20000u);
        CHECK_EQ(hu, 20000u);
        CHECK(hp * 2u < hu);
        printf("test_pm2_dma: 20000 writes in %lu headers packed, %lu as pairs\n", (unsigned long)hp,
               (unsigned long)hu);
    }
    CHECK_EQ(pm2_dma_start(512, 0, &why), 256);
    pm2_dma_stop();
    return 0;
}
