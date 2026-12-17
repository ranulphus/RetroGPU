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
 * screen's place in the card's memory is added here. Detach waits for the engine, puts CR53 and CR40 back as found
 * and unmaps.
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

static struct {
    int on;
    uint32_t base;                      /* the screen's first pixel in the card's memory (phys - BAR 0) */
    rg_surface screen;                  /* (offset 0: the screen) */
    uint8_t cr53;                       /* as found */
    uint8_t cr40;
    int cr40_set;                       /* the Trio3D's CR40 bit 0 set here, to be cleared at detach */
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

/* The card's memory by CR36 <7:5> (X.Org's s3virge: the ViRGE/DX and /GX 0 4 MB, 4 2 MB, 6 1 MB; the Trio3D 0 and 2
   4 MB, 4 2 MB), else 0. */
static uint32_t cr36_bytes(unsigned device_id)
{
    unsigned m = (unsigned)(virge_cr_read(0x36) >> 5);
    if (m == 0 || (m == 2 && device_id == VIRGE_PCI_TRIO3D))
        return 4u << 20;
    if (m == 4)
        return 2u << 20;
    if (m == 6 && device_id == VIRGE_PCI_DX)
        return 1u << 20;
    return 0;
}

static void a_target(const rg_surface *s)
{
    virge_set_target(at.base + s->off, s->pitch_bytes, s->bpp == 15 ? 16 : s->bpp);
    virge_set_clip(0, 0, s->width, s->height);
}

static void a_copy_from(const rg_surface *src, int sx, int sy, int dx, int dy, int w, int h)
{
    virge_copy_from(at.base + src->off, src->pitch_bytes, sx, sy, dx, dy, w, h);
}

static void a_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, int flags)
{
    virge_mono(x, y, w, h, bits, stride, fg, bg, (flags & RG_MONO_TRANSPARENT) ? VIRGE_MONO_TRANSPARENT : 0u);
}

static int a_surface(int which, rg_surface *s)
{
    if (!at.on || which != RG_SURF_FRONT)
        return -1;
    *s = at.screen;
    return 0;
}

static int a_idle(void) { return !virge.mmio || virge_idle(); }
static int a_sync(void) { return virge_sync(500000); }

static void a_caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = virge.vram_bytes;
    c->max_color_bits = 24;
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
    .fill = virge_fill,
    .copy = virge_copy,
    .copy_from = a_copy_from,
    .image = virge_image,
    .mono = a_mono,
    .idle = a_idle,
    .sync = a_sync,
    .info = a_info,
};

/* CR53 and CR40 back as found, the mapping gone. */
static void undo(void)
{
    virge_cr_write(VIRGE_CR_LOCK1, 0x48);
    virge_cr_write(VIRGE_CR_LOCK2, 0xA5);
    virge_cr_write(VIRGE_CR_MMIO, at.cr53);
    if (at.cr40_set)
        virge_cr_write(VIRGE_CR_SYS_CONFIG, at.cr40);
    at.cr40_set = 0;
    if (virge.mmio)
        sys_unmap_phys(virge.mmio, VIRGE_MMIO_SIZE);
    virge.mmio = 0;
}

const rg_device *rg_s3_attach(const rg_attach *a)
{
    uint32_t bytes, end;
    virge_chip c;
    rg_s3_detach();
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
    if (virge_sync(IDLE_US) != 0) {
        why = "the engine busy (not idle within 100 ms)";
        undo();
        return 0;
    }
    /* The mono pattern solid, as X.Org's engine reset leaves it (the layer's fills take PAT_FG through it) */
    *(volatile uint32_t *)(virge.mmio + VIRGE_BLT_MONO_PAT0) = 0xFFFFFFFFu;
    *(volatile uint32_t *)(virge.mmio + VIRGE_BLT_MONO_PAT1) = 0xFFFFFFFFu;
    virge_mode_bpp = (int)a->bpp;               /* (the cursor's colours' format, when the cursor comes) */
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
    virge_sync(500000);
    undo();
    at.on = 0;
    why = "detached";
}
