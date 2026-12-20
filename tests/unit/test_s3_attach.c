/* test_s3_attach.c - GLOS's s3 module's attach (hal/src/rg/s3_attach.c; docs/s3.md, "The attach") with the layer's
 * engine2d.c against a stuck engine (2026-12-20, after athlon64's X1650 Pro hung at GLOS's detach of a device whose
 * engine a killed program left busy): a model of the card's PCI configuration (00:0d.0, 5333:8A01, BAR 0 e0000000),
 * its CRTC's registers and its new MMIO (an array: SUBSYS_STAT the test's, every other register a plain word, the
 * image port its first). A healthy engine draws (the blit's registers written) and syncs; an engine busy for good
 * after the device's last sync takes no write from any drawing hook, the sync or the detach (the MMIO unchanged), each
 * call counted (rg_s3_attach_stuck), the sync -1, the wait the attach's GUARD_US when the device had nothing going;
 * the cursor's hooks still answer; the next attach afresh; the device's own work going into a FIFO whose slots never
 * free, refused after the wait; its own work going on a busy engine with slots, drawn at once; the detach with its
 * own work going on a stuck engine, by reads alone; the waits bounded by their reads with the clock standing still;
 * and the attach refusing a busy engine, the clock running or still, nothing written and nothing left mapped.
 * Whether the chip does what the model says is VATTACH's to say, in Loop A and on the benches. */
#include "unit.h"
#include <stdint.h>
#include <stdlib.h>

#include "s3/virge.h"
#include "s3/regs_virge.h"
#include "rg/device.h"
#include "rg/s3_dev.h"
#include "mga/sys.h"

#define BAR0      0xE0000000u
#define DEVNO     13
#define GUARD     100000u               /* (the attach's GUARD_US and SYNC_US) */
#define SYNC      500000u
#define SLOTS(n)  ((uint32_t)(n) << VIRGE_STAT_FIFO_SHIFT)
#define STAT_IDLE ((uint32_t)VIRGE_STAT_IDLE | SLOTS(VIRGE_FIFO_SLOTS))

static uint32_t mmio[VIRGE_MMIO_SIZE / 4], snap[VIRGE_MMIO_SIZE / 4];
static uint8_t cursor_page[4096];
static uint8_t cr[256], crx;
static uint32_t cfg[64], cf8;
static int maps, unmaps, pci_writes, cursor_moves;
static uint32_t now_us;
static int clock_still;                         /* (GLOS's ticks with interrupts off: the clock standing still) */

/* ---- The port */
void sys_outl(uint16_t port, uint32_t v)
{
    if (port == 0xCF8)
        cf8 = v;
    else
        pci_writes++;
}
uint32_t sys_inl(uint16_t port)
{
    if (port != 0xCFC || !(cf8 & 0x80000000u) || ((cf8 >> 8) & 0xFFFFu) != (DEVNO << 3))
        return 0xFFFFFFFFu;
    return cfg[(cf8 & 0xFCu) / 4];
}
void sys_outb(uint16_t port, uint8_t v)
{
    if (port == 0x3D4)
        crx = v;
    else if (port == 0x3D5)
        cr[crx] = v;
}
uint8_t sys_inb(uint16_t port) { return port == 0x3D4 ? crx : port == 0x3D5 ? cr[crx] : 0xFF; }
uint32_t sys_time_us(void) { return clock_still ? now_us : (now_us += 7); }
void sys_delay_us(uint32_t us) { now_us += us; }
volatile void *sys_map_phys(uint32_t phys, uint32_t size)
{
    if (phys == BAR0 + VIRGE_MMIO_OFFSET && size == VIRGE_MMIO_SIZE) {
        maps++;
        return mmio;
    }
    if (size == sizeof cursor_page && phys >= BAR0 && phys < BAR0 + (4u << 20)) {
        maps++;
        return cursor_page;
    }
    return NULL;
}
void sys_unmap_phys(volatile void *p, uint32_t size)
{
    (void)p, (void)size;
    unmaps++;
}

/* ---- What the attach calls of the layer's chip.c and cursor.c */
virge_chip virge;
int virge_mode_bpp;
uint8_t virge_cr_read(uint8_t index) { return cr[index]; }
void virge_cr_write(uint8_t index, uint8_t value) { cr[index] = value; }
int virge_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    (void)off, (void)and_mask, (void)xor_mask;
    return 0;
}
void virge_cursor_show(int on) { (void)on; }
void virge_cursor_move(int x, int y)
{
    (void)x, (void)y;
    cursor_moves++;
}

/* ---- The cases */
static void card(void)
{
    memset(cfg, 0, sizeof cfg);
    cfg[0] = 0x8A015333u;
    cfg[1] = 0x02000003u;                       /* (I/O and memory decoding) */
    cfg[2] = 0x03000006u;
    cfg[4] = BAR0;
    memset(cr, 0, sizeof cr);
    memset(mmio, 0, sizeof mmio);
    mmio[VIRGE_SUBSYS_STAT / 4] = STAT_IDLE;
}

static void stat(uint32_t v) { mmio[VIRGE_SUBSYS_STAT / 4] = v; }
static void mmio_snap(void) { memcpy(snap, mmio, sizeof mmio); }
static int mmio_same(void) { return !memcmp(snap, mmio, sizeof mmio); }

static rg_attach screen(void)
{
    rg_attach a;
    memset(&a, 0, sizeof a);
    a.size = sizeof a, a.phys = BAR0, a.pitch_bytes = 1280, a.width = 640, a.height = 480, a.bpp = 16;
    a.vram_bytes = 4u << 20;
    return a;
}

/* The attach refusing an engine busy for good (the clock running, or still): nothing written to the engine (the mono
   pattern's registers among them), nothing left mapped, CR53 as found */
static void attach_busy(int still)
{
    const rg_attach a = screen();
    uint32_t t0;
    card();
    cr[VIRGE_CR_MMIO] = 0x01;
    stat(SLOTS(VIRGE_FIFO_SLOTS));
    mmio_snap();
    clock_still = still;
    t0 = now_us;
    CHECK(rg_s3_attach(&a) == NULL);
    clock_still = 0;
    CHECK(!still || now_us == t0);
    CHECK(strstr(rg_s3_attach_why(), "busy") != NULL);
    CHECK(mmio_same());
    CHECK_EQ(maps, unmaps);
    CHECK_EQ(cr[VIRGE_CR_MMIO], 0x01);
}

static const rg_device *attach(rg_surface *s)
{
    const rg_attach a = screen();
    const rg_device *d;
    card();
    d = rg_s3_attach(&a);
    CHECK(d != NULL);
    if (!d) {
        fprintf(stderr, "  refused: %s\n", rg_s3_attach_why());
        return NULL;
    }
    CHECK_EQ(rg_s3_attach_stuck(), 0u);
    CHECK_EQ(d->surface(RG_SURF_FRONT, s), 0);
    d->target(s);
    return d;
}

int unit_main(void)
{
    static uint8_t bits[2 * 16], px[16 * 16 * 2];
    const rg_device *d;
    rg_surface s;
    uint32_t t0;
    memset(bits, 0xA5, sizeof bits), memset(px, 0x5A, sizeof px);

    /* A healthy engine: drawn and synced */
    if (!(d = attach(&s)))
        return 1;
    mmio_snap();
    d->fill(0, 0, 10, 10, 0x1234u);
    CHECK(!mmio_same());
    CHECK_EQ(d->sync(), 0);
    CHECK(d->idle());

    /* Busy for good after the device's last sync (its slots free: an engine that never finishes) */
    stat(SLOTS(VIRGE_FIFO_SLOTS));
    mmio_snap();
    t0 = now_us;
    CHECK_EQ(d->sync(), -1);
    CHECK(now_us - t0 >= GUARD && now_us - t0 < GUARD + 1000u);
    d->fill(0, 0, 10, 10, 0x4321u);
    d->copy(0, 0, 20, 20, 10, 10);
    d->copy_from(&s, 0, 0, 40, 40, 10, 10);
    d->image(100, 100, 16, 16, px, 32);
    d->mono(0, 50, 16, 16, bits, 2, 0xFFFFu, 0u, 0);
    CHECK_EQ(d->sync(), -1);
    CHECK(!d->idle());
    CHECK(mmio_same());
    CHECK_EQ(rg_s3_attach_stuck(), 7u);
    CHECK_EQ(d->cursor_load(0, bits, bits), 0);  /* (the CRTC's registers and the CPU's image: not the engine's) */
    d->cursor_move(5, 6);
    CHECK_EQ(cursor_moves, 1);
    rg_s3_detach();
    CHECK(mmio_same());
    CHECK_EQ(maps, unmaps);
    CHECK_EQ(rg_s3_attach_stuck(), 7u);         /* (kept until the next attach) */

    /* The next attach afresh, then its own work going into a FIFO whose slots never free */
    if (!(d = attach(&s)))
        return 1;
    d->fill(0, 0, 10, 10, 0x1111u);
    stat(0);
    mmio_snap();
    t0 = now_us;
    d->copy(0, 0, 20, 20, 10, 10);
    CHECK(now_us - t0 >= GUARD && now_us - t0 < GUARD + 1000u);
    CHECK(mmio_same());
    CHECK_EQ(rg_s3_attach_stuck(), 1u);
    CHECK_EQ(d->sync(), -1);
    rg_s3_detach();
    CHECK(mmio_same());

    /* Its own work going on a busy engine with slots for the call: drawn at once, nothing counted */
    if (!(d = attach(&s)))
        return 1;
    d->fill(0, 0, 10, 10, 0x2222u);
    stat(SLOTS(8));
    mmio_snap();
    t0 = now_us;
    d->fill(20, 20, 10, 10, 0x3333u);
    CHECK(!mmio_same());
    CHECK(now_us - t0 < 1000u);
    CHECK_EQ(rg_s3_attach_stuck(), 0u);
    stat(STAT_IDLE);
    CHECK_EQ(d->sync(), 0);

    /* The detach with its own work going on a stuck engine: SYNC_US by reads, nothing written */
    d->fill(0, 0, 10, 10, 0x4444u);
    stat(SLOTS(VIRGE_FIFO_SLOTS));
    mmio_snap();
    t0 = now_us;
    rg_s3_detach();
    CHECK(now_us - t0 >= SYNC && now_us - t0 < SYNC + 1000u);
    CHECK(mmio_same());
    CHECK_EQ(rg_s3_attach_stuck(), 1u);

    /* The clock standing still: the waits end by their reads */
    if (!(d = attach(&s)))
        return 1;
    stat(SLOTS(VIRGE_FIFO_SLOTS));
    mmio_snap();
    clock_still = 1;
    CHECK_EQ(d->sync(), -1);
    d->fill(0, 0, 10, 10, 0x5555u);
    rg_s3_detach();
    clock_still = 0;
    CHECK(mmio_same());
    CHECK_EQ(rg_s3_attach_stuck(), 2u);
    CHECK_EQ(maps, unmaps);

    /* The attach on an engine busy for good: refused, the clock running or still */
    attach_busy(0);
    attach_busy(1);
    CHECK_EQ(pci_writes, 0);
    return 0;
}
