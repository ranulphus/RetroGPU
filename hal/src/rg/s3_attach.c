/* s3_attach.c - the ViRGE's 2D on a screen someone else set (rg/s3_dev.h's rg_s3_attach; docs/s3.md, "The attach"):
 * GLOS's desktop through its loadable s3 module (GLOS's docs/v1/desktop-2d-plan.md), the windowed-GL plan's attached
 * open's 2D part.
 *
 * No BIOS, no mode set, no PCI configuration written. The card is the ViRGE/DX, /GX or Trio3D whose PCI window (BAR 0,
 * 64 MB) holds the screen, found by configuration reads alone; its memory the caller's figure, else CR36's (X.Org's
 * s3virge table, MIT); its new MMIO (the window + 16 MB) mapped through the port and turned on as X.Org's
 * S3VEnableMmio does (CR53 bit 3; the Trio3D's CR40 bit 0; the window's position CR59/CR5A the BAR's), the engine
 * checked idle and its mono pattern made solid (X.Org's engine reset). The device it gives draws with the ViRGE layer's
 * 2D (engine2d.c, as VTWOD proves it), its surfaces' offsets counted from the screen's first pixel (rg_attach): the
 * screen's place in the card's memory is added here.
 *
 * The hardware cursor is the layer's (cursor.c, VTWOD's cursor cases), its image at RG_S3_CURSOR_OFF (rg/s3_dev.h: the
 * card's memory's last kilobyte, of its first 4 MB) whatever offset the caller gives, that one page of the card's
 * memory mapped by the attach (it maps no other: the image is written by the CPU); its colours the layer's conversion
 * to the mode's pixels, written to the colour stacks as X.Org's s3virge writes them. Detach waits for the engine, hides
 * the cursor if the device showed it, puts CR53 and CR40 back as found and unmaps.
 *
 * A stuck engine (radeon_attach.c's rule since 2026-12-20, after athlon64's X1650 Pro hung at GLOS's detach of a
 * device whose engine a killed program left busy; a write into the ViRGE's full S3d FIFO holds the PCI bus, and the
 * layer's FIFO wait writes on after its 200 ms): no hook writes the engine until SUBSYS_STAT has said, by reads alone,
 * bounded by the clock and by a count of reads, that it takes writes: idle with its 16 slots free within GUARD_US when
 * the device gave it nothing since its last sync (someone else's work, or stuck), or, with the device's own work still
 * going, slots for a hook's first writes (one read). Not so: the hook writes nothing and the device writes the engine
 * no more (the layer has no such stop: the attach's own), each such call counted (rg_s3_attach_stuck), the sync -1,
 * until the next attach. The attach's look, the sync and the detach only read the engine, bounded by reads too (the
 * layer's virge_sync by the clock alone, which stands still in GLOS's kernel with interrupts off); the cursor's and
 * CR53's registers are the CRTC's, through the VGA's ports.
 *
 * A file of its own that nothing DOS-GL or Glide builds links (their ViRGE device is s3.c, unchanged), so their code
 * keeps its places. FPU-free, and with no C library but mem*: `make kmod-s3` builds it, the layer's chip.c, cursor.c and
 * engine2d.c with GLOS's kernel flags into one relocatable object, GLOS's module's. */
#include "rg/device.h"
#include "rg/s3_dev.h"
#include "s3/virge.h"
#include "s3/regs_virge.h"
#include "mga/sys.h"
#include <string.h>

#define WINDOW_BYTES   0x4000000u       /* BAR 0: the framebuffer at its start, new MMIO at +16 MB */
#define MAX_PITCH      4088             /* the engine's strides: 12 bits, multiples of 8 */
#define MAX_COORD      2048             /* its coordinates: 11 bits */
#define IDLE_US        100000u          /* the engine idle at the attach within this, or no attach */
#define SYNC_US        500000u
#define GUARD_US       100000u          /* a hook's wait for an engine it gave nothing since its sync (stuck after) */
#define ROOM_OP        8u               /* S3d FIFO slots a drawing hook's first writes want (a blit's 7) */
#define CURSOR_PAGE    4096u            /* the cursor's image mapped by its page */

static struct {
    int on;
    uint32_t base;                      /* the screen's first pixel in the card's memory (phys - BAR 0) */
    rg_surface screen;                  /* (offset 0: the screen) */
    uint8_t cr53;                       /* as found */
    uint8_t cr40;
    int cr40_set;                       /* the Trio3D's CR40 bit 0 set here, to be cleared at detach */
    /* the cursor */
    uint32_t cur_off;                   /* its image's place in the card's memory (RG_S3_CURSOR_OFF) */
    volatile uint8_t *cur_map;          /* its page mapped (from cur_off's page start); 0: no cursor */
    int cur_loaded, cur_shown;          /* an image loaded since the attach; shown by the device */
    int work;                           /* engine work given since the last sync read it idle */
    int dead;                           /* the engine found stuck: no more writes to it until the next attach */
    uint32_t stuck;                     /* hook calls refused, the engine stuck (rg_s3_attach_stuck) */
} at;
static const char *why = "never attached";

static uint32_t cfg_read(int bus, int dev, int reg)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (uint32_t)(reg & 0xFC));
    return sys_inl(0xCFC);
}

int rg_s3_pci_match(unsigned vendor, unsigned device)
{
    return vendor == VIRGE_PCI_VENDOR && (device == VIRGE_PCI_DX || device == VIRGE_PCI_TRIO3D);
}

const char *rg_s3_attach_why(void) { return why; }

uint32_t rg_s3_attach_stuck(void) { return at.stuck; }

/* The card whose window holds phys: 0 with c's PCI fields filled (the rest 0), or -1. (Buses 0-7, function 0: a
   display card is function 0; the Trio3D is AGP, on bus 1.) */
static int find(uint32_t phys, virge_chip *c)
{
    int bus, dev;
    for (bus = 0; bus < 8; bus++)
        for (dev = 0; dev < 32; dev++) {
            uint32_t id = cfg_read(bus, dev, 0), bar;
            if ((id & 0xFFFF) == 0xFFFF || !rg_s3_pci_match(id & 0xFFFF, id >> 16))
                continue;
            bar = cfg_read(bus, dev, 0x10);
            if ((bar & 1) || phys < (bar & 0xFC000000u) || phys - (bar & 0xFC000000u) >= VIRGE_MMIO_OFFSET)
                continue;                       /* (an I/O BAR, or the screen on another card) */
            memset(c, 0, sizeof *c);
            c->bus = bus;
            c->dev = dev;
            c->device_id = (uint16_t)(id >> 16);
            c->revision = (uint8_t)cfg_read(bus, dev, 0x08);
            c->bar0 = bar & 0xFC000000u;
            return 0;
        }
    return -1;
}

/* The card's memory by CR36 (rg/s3_dev.h's RG_S3_CR36_BYTES: X.Org's s3virge table), else 0. */
static uint32_t cr36_bytes(unsigned device_id)
{
    return RG_S3_CR36_BYTES(device_id, virge_cr_read(0x36));
}

/* ---- The engine's state ------------------------------------------------------------------------------------------ */

/* The engine takes writes: idle with its FIFO's 16 slots free (settle.c's test); or, own (the device's work still
   going), slots for a hook's first writes */
static int engine_ready(uint32_t st, int own)
{
    const uint32_t slots = (st >> VIRGE_STAT_FIFO_SHIFT) & VIRGE_STAT_FIFO_MASK;
    return ((st & VIRGE_STAT_IDLE) && slots >= VIRGE_FIFO_SLOTS) || (own && slots >= ROOM_OP);
}

static uint32_t stat_now(void) { return *(volatile uint32_t *)(virge.mmio + VIRGE_SUBSYS_STAT); }

/* The engine ready (above) within us microseconds, and within twice as many register reads: GLOS's clock is the
   timer's ticks, which stand still with interrupts off; the clock read only once the first look found it busy. 1, or
   0. */
static int ready_within(uint32_t us, int own)
{
    uint32_t t0, n = 0;
    if (engine_ready(stat_now(), own))
        return 1;
    t0 = sys_time_us();
    while (!engine_ready(stat_now(), own))
        if (sys_time_us() - t0 >= us || ++n >= 2u * us)
            return 0;
    return 1;
}

/* The engine stuck at a hook: no more writes to it from the device, the call counted. 0. */
static int stuck(void)
{
    at.dead = 1;
    at.stuck++;
    return 0;
}

/* Before a drawing hook's first engine write: the engine takes writes (one read when it does); 1. Else nothing
   written: 0, stuck (above). */
static int engine_ok(void)
{
    if (at.dead || !virge.mmio) {
        at.stuck++;
        return 0;
    }
    if (!ready_within(GUARD_US, at.work))
        return stuck();
    at.work = 1;
    return 1;
}

/* ---- The device's hooks: the layer's 2D, each drawing call after the look above ---------------------------------- */

static void a_target(const rg_surface *s)
{
    virge_set_target(at.base + s->off, s->pitch_bytes, s->bpp == 15 ? 16 : s->bpp);
    virge_set_clip(0, 0, s->width, s->height);
}

static void a_fill(int x, int y, int w, int h, uint32_t pixel)
{
    if (engine_ok())
        virge_fill(x, y, w, h, pixel);
}

static void a_copy(int sx, int sy, int dx, int dy, int w, int h)
{
    if (engine_ok())
        virge_copy(sx, sy, dx, dy, w, h);
}

static void a_copy_from(const rg_surface *src, int sx, int sy, int dx, int dy, int w, int h)
{
    if (engine_ok())
        virge_copy_from(at.base + src->off, src->pitch_bytes, sx, sy, dx, dy, w, h);
}

static void a_image(int x, int y, int w, int h, const void *px, int stride)
{
    if (engine_ok())
        virge_image(x, y, w, h, px, stride);
}

static void a_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, int flags)
{
    if (engine_ok())
        virge_mono(x, y, w, h, bits, stride, fg, bg, (flags & RG_MONO_TRANSPARENT) ? VIRGE_MONO_TRANSPARENT : 0u);
}

/* ---- The cursor -------------------------------------------------------------------------------------------------
 * Its registers are the CRTC's (CR45-CR4F, CR55), through the VGA's ports as the layer writes them; each hook puts the
 * CRTC's index back as it found it, so a hook called between someone else's index and data (GLOS's pointer moved at
 * an interrupt) leaves theirs alone. The image isn't kept across a detach: a caller loads it again after each attach
 * (a full-screen program may have had the card's memory meanwhile), and until then the cursor isn't shown. */

/* The layer's virge_cursor_load writes the image through virge.fb, the card's memory from its start, which the attach
   doesn't map: for the call virge.fb is the cursor's page's mapping moved back by that page's place, so the layer's
   own address for the image lands in the page (the load writes [cur_off, cur_off + 1 KB) alone), and NULL again
   after it. The offset given is unused. */
static int a_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    const uint32_t page = at.cur_off & ~(CURSOR_PAGE - 1u);
    uint8_t crx;
    int r;
    (void)off;
    if (!at.on || !at.cur_map)
        return -1;
    crx = sys_inb(0x3D4);
    virge.fb = (volatile uint8_t *)((uintptr_t)at.cur_map - page);
    r = virge_cursor_load(at.cur_off, and_mask, xor_mask);
    virge.fb = 0;
    sys_outb(0x3D4, crx);
    if (r == 0)
        at.cur_loaded = 1;
    return r;
}

/* 0xRRGGBB as the mode's pixel, the layer's conversion (cursor.c's pixel_of, which is its own): 8 bits a palette
   index (the colour's low byte), 15 and 16 bits 555 and 565, 24 the colour */
static uint32_t cursor_pixel(uint32_t rgb)
{
    const uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    switch (virge_mode_bpp) {
    case 15: return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
    case 16: return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    case 8:  return rgb & 0xFF;
    default: return rgb & 0xFFFFFF;
    }
}

/* A colour stack (CR4A foreground, CR4B background) as X.Org's s3virge writes it on the ViRGE/DX, /GX and Trio3D
   (S3VSetCursorColors): reading CR45 first resets both; at 8 bits the index twice, at 15 and 16 the pixel's two bytes
   twice ("needed for 2nd pixel in double-clock modes"), at 24 its three bytes. (The layer's virge_cursor_colours
   writes three bytes at every depth, at 8 and 16 bits the pixel's then zeros: in a mode that sends two pixels a clock
   every second cursor pixel would take the zeros' colour. Loop A's ViRGE reads only the first one or two.) */
static void colour_stack(uint8_t index, uint32_t px)
{
    (void)virge_cr_read(0x45);
    virge_cr_write(index, (uint8_t)px);
    if (virge_mode_bpp == 8) {
        virge_cr_write(index, (uint8_t)px);
        return;
    }
    virge_cr_write(index, (uint8_t)(px >> 8));
    if (virge_mode_bpp == 24) {
        virge_cr_write(index, (uint8_t)(px >> 16));
        return;
    }
    virge_cr_write(index, (uint8_t)px);
    virge_cr_write(index, (uint8_t)(px >> 8));
}

static void a_cursor_colours(uint32_t c0, uint32_t c1)
{
    uint8_t crx;
    if (!at.on || !at.cur_map)
        return;
    crx = sys_inb(0x3D4);
    virge_cr_write(VIRGE_CR_LOCK2, 0xA5);
    colour_stack(0x4B, cursor_pixel(c0));      /* (colour 0, the background: AND 0, XOR 0) */
    colour_stack(0x4A, cursor_pixel(c1));      /* (colour 1, the foreground: AND 0, XOR 1) */
    sys_outb(0x3D4, crx);
}

static void a_cursor_show(int on)
{
    uint8_t crx;
    if (!at.on || (on && !at.cur_loaded))      /* (no image since the attach: nothing to show) */
        return;
    crx = sys_inb(0x3D4);
    virge_cursor_show(on);
    sys_outb(0x3D4, crx);
    at.cur_shown = on != 0;
}

/* (the image's top left corner; off the left or the top by up to 63 pixels, CR4E/CR4F: the layer's) */
static void a_cursor_move(int x, int y)
{
    uint8_t crx;
    if (!at.on || !at.cur_map)
        return;
    crx = sys_inb(0x3D4);
    virge_cursor_move(x, y);
    sys_outb(0x3D4, crx);
}

/* ---- The rest of the table --------------------------------------------------------------------------------------- */

static int a_surface(int which, rg_surface *s)
{
    if (!at.on || which != RG_SURF_FRONT)
        return -1;
    *s = at.screen;
    return 0;
}

static int a_idle(void) { return !virge.mmio || (!at.dead && virge_idle()); }

/* Everything drawn: 0; -1 the engine stuck (by reads: within SYNC_US with the device's work still going, else
   GUARD_US) */
static int a_sync(void)
{
    if (!virge.mmio)
        return 0;
    if (at.dead) {
        at.stuck++;
        return -1;
    }
    if (!ready_within(at.work ? SYNC_US : GUARD_US, 0)) {
        stuck();
        return -1;
    }
    at.work = 0;
    return 0;
}

static void a_caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = virge.vram_bytes;
    c->max_color_bits = 24;
    c->cursor = at.cur_map != 0;
}

static void a_info(rg_info *i)
{
    memset(i, 0, sizeof *i);
    i->chip_name = virge.device_id == VIRGE_PCI_TRIO3D ? "S3 Trio3D" : "S3 ViRGE/DX";
    i->device_id = virge.device_id;
    i->revision = virge.revision;
    i->vram_bytes = virge.vram_bytes;
    i->fb_phys = virge.bar0;
    i->mmio_phys = virge.bar0 + VIRGE_MMIO_OFFSET;
    i->display_width = i->picture_width = at.on ? at.screen.width : 0;
    i->display_height = i->picture_height = at.on ? at.screen.height : 0;
    i->fit = at.on ? "native" : 0;
}

/* (flags 0: no RG_DEV_NO_MONO_TRANSPARENT. X.org's s3virge marks transparent colour expansion broken on every ViRGE
   ("which aren't broken ?"), but VTWOD has drawn random transparent and opaque mono since V1, the layer trimming in
   software with the engine's clip off (X.org's used the clip for its left edge), byte-exact on bench C's ViRGE/DX and
   bench A's Trio3D at 8 and 16 bits, and in Loop A at 24; VATTACH counts the transparent ones.) */
static const rg_device attached = {
    .name = "s3",
    .caps = a_caps,
    .surface = a_surface,
    .target = a_target,
    .clip = virge_set_clip,
    .fill = a_fill,
    .copy = a_copy,
    .copy_from = a_copy_from,
    .image = a_image,
    .mono = a_mono,
    .cursor_load = a_cursor_load,
    .cursor_colours = a_cursor_colours,
    .cursor_show = a_cursor_show,
    .cursor_move = a_cursor_move,
    .idle = a_idle,
    .sync = a_sync,
    .info = a_info,
};

/* CR53 and CR40 back as found, the mappings gone (the cursor's page first: GLOS's kernel takes back only the last
   device mapping, and it was mapped after the registers). */
static void undo(void)
{
    virge_cr_write(VIRGE_CR_LOCK1, 0x48);
    virge_cr_write(VIRGE_CR_LOCK2, 0xA5);
    virge_cr_write(VIRGE_CR_MMIO, at.cr53);
    if (at.cr40_set)
        virge_cr_write(VIRGE_CR_SYS_CONFIG, at.cr40);
    at.cr40_set = 0;
    if (at.cur_map)
        sys_unmap_phys(at.cur_map, CURSOR_PAGE);
    at.cur_map = 0;
    at.cur_loaded = at.cur_shown = 0;
    if (virge.mmio)
        sys_unmap_phys(virge.mmio, VIRGE_MMIO_SIZE);
    virge.mmio = 0;
}

const rg_device *rg_s3_attach(const rg_attach *a)
{
    uint32_t bytes, end;
    virge_chip c;
    rg_s3_detach();
    at.work = at.dead = 0;
    at.stuck = 0;
    if (!a || a->size < sizeof *a) {
        why = "no screen, or an older rg_attach";
        return 0;
    }
    if (a->bpp != 8 && a->bpp != 15 && a->bpp != 16 && a->bpp != 24) {
        why = a->bpp == 32 ? "32 bits a pixel: the ViRGE's 2D engine has no such format" : "not 8, 15, 16 or 24 bits";
        return 0;
    }
    bytes = a->bpp == 24 ? 3 : a->bpp == 8 ? 1 : 2;
    if (!a->width || !a->height || a->width > MAX_COORD || a->height > MAX_COORD) {
        why = "a screen past the engine's 2048 x 2048";
        return 0;
    }
    if ((a->pitch_bytes & 7) || a->pitch_bytes > MAX_PITCH || a->pitch_bytes < a->width * bytes) {
        why = "a pitch the engine can't take (a multiple of 8 bytes, at most 4088, the width's at least)";
        return 0;
    }
    /* (the layer's chip, virge, is taken only once the screen is: until then c) */
    if (find(a->phys, &c) != 0) {
        why = "no ViRGE/DX, /GX or Trio3D whose window holds the screen";
        return 0;
    }
    at.base = a->phys - c.bar0;
    end = at.base + a->pitch_bytes * a->height;
    if (at.base & 7) {
        why = "the screen's first pixel not 8-byte aligned in the card's memory";
        return 0;
    }
    /* The maps first (as virge_map's), then S3's registers: unlocked, the window's position the BAR's where it isn't
       already, new MMIO on, the Trio3D's CR40 bit 0 with it. */
    c.mmio = (volatile uint8_t *)sys_map_phys(c.bar0 + VIRGE_MMIO_OFFSET, VIRGE_MMIO_SIZE);
    if (!c.mmio) {
        why = "the registers' mapping refused";
        return 0;
    }
    virge_cr_write(VIRGE_CR_LOCK1, 0x48);
    virge_cr_write(VIRGE_CR_LOCK2, 0xA5);
    c.vram_bytes = a->vram_bytes ? a->vram_bytes : cr36_bytes(c.device_id);
    if (!c.vram_bytes)                          /* (CR36 not one X.Org knows: at least what the screen takes) */
        c.vram_bytes = (end + 0xFFFFFu) & ~0xFFFFFu;
    if (end > c.vram_bytes || end > (4u << 20)) {
        why = "the screen past the card's memory";
        sys_unmap_phys(c.mmio, VIRGE_MMIO_SIZE);
        return 0;
    }
    virge = c;
    if (virge_cr_read(VIRGE_CR_LAW_HI) != (uint8_t)(virge.bar0 >> 24))
        virge_cr_write(VIRGE_CR_LAW_HI, (uint8_t)(virge.bar0 >> 24));
    if (virge_cr_read(VIRGE_CR_LAW_LO) != (uint8_t)(virge.bar0 >> 16))
        virge_cr_write(VIRGE_CR_LAW_LO, (uint8_t)(virge.bar0 >> 16));
    at.cr53 = virge_cr_read(VIRGE_CR_MMIO);
    virge_cr_write(VIRGE_CR_MMIO, (uint8_t)(at.cr53 | 0x08));
    if (virge.device_id == VIRGE_PCI_TRIO3D) {
        at.cr40 = virge_cr_read(VIRGE_CR_SYS_CONFIG);
        if (!(at.cr40 & 1)) {
            virge_cr_write(VIRGE_CR_SYS_CONFIG, (uint8_t)(at.cr40 | 1));
            at.cr40_set = 1;
        }
    }
    if (!ready_within(IDLE_US, 0)) {            /* (by its reads too: virge_sync's clock alone can stand still) */
        why = "the engine busy (not idle within 100 ms)";
        undo();
        return 0;
    }
    /* The mono pattern solid, as X.Org's engine reset leaves it (the layer's fills take PAT_FG through it) */
    *(volatile uint32_t *)(virge.mmio + VIRGE_BLT_MONO_PAT0) = 0xFFFFFFFFu;
    *(volatile uint32_t *)(virge.mmio + VIRGE_BLT_MONO_PAT1) = 0xFFFFFFFFu;
    virge_mode_bpp = (int)a->bpp;               /* (the cursor's colours' format) */
    /* The cursor's place, if the screen leaves it free: its page mapped now, the registers' just before it, so that
       the detach's unmaps give GLOS's kernel both back (undo). No page, no cursor: the 2D attaches all the same. */
    at.cur_off = RG_S3_CURSOR_OFF(virge.vram_bytes);
    if (virge.vram_bytes >= (64u << 10) && end <= at.cur_off)
        at.cur_map = (volatile uint8_t *)sys_map_phys(virge.bar0 + (at.cur_off & ~(CURSOR_PAGE - 1u)), CURSOR_PAGE);
    at.screen.off = 0;
    at.screen.pitch_bytes = (int)a->pitch_bytes;
    at.screen.bpp = (int)a->bpp;
    at.screen.width = (int)a->width;
    at.screen.height = (int)a->height;
    at.on = 1;
    a_target(&at.screen);
    why = "attached";
    return &attached;
}

void rg_s3_detach(void)
{
    if (!at.on)
        return;
    if (!at.dead && !ready_within(at.work ? SYNC_US : GUARD_US, 0))
        stuck();                                /* (everything drawn, by reads: else stuck, the settle's) */
    if (at.cur_shown) {
        const uint8_t crx = sys_inb(0x3D4);
        virge_cursor_show(0);
        sys_outb(0x3D4, crx);
    }
    undo();
    at.on = 0;
    why = "detached";
}
