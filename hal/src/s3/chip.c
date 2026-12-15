/* chip.c - the S3 ViRGE/DX: finding it on PCI, its registers and window,
 * and modes through its BIOS (docs/virge.md, V1). The BIOS may be VBE 1.2,
 * with no linear framebuffer: the mode is set by the BIOS, then the chip's
 * linear address window (CR58) and new MMIO (CR53) are opened here, at the
 * PCI BAR (data book sections 15.1.2 and 15.2.2). */
#include "virge/virge.h"
#include "virge/regs_virge.h"
#include "mga/sys.h"
#include <string.h>

virge_chip virge;
static int cr40_kept;                       /* the Trio3D's CR40 as found, to be put back at unmap */
static uint8_t cr40_was;

static uint32_t pci_read32(int bus, int dev, int reg)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (uint32_t)(reg & 0xFC));
    return sys_inl(0xCFC);
}

uint8_t virge_cr_read(uint8_t index)
{
    sys_outb(0x3D4, index);
    return sys_inb(0x3D5);
}

void virge_cr_write(uint8_t index, uint8_t value)
{
    sys_outb(0x3D4, index);
    sys_outb(0x3D5, value);
}

static void unlock(void)
{
    virge_cr_write(VIRGE_CR_LOCK1, 0x48);
    virge_cr_write(VIRGE_CR_LOCK2, 0xA5);
}

/* VBE through the BIOS: a DOS buffer for the info blocks. */
static uint8_t *vbuf;
static uint16_t vseg;

static int vbe(sys_rmregs *r)
{
    if (sys_rm_int(0x10, r) < 0)
        return -1;
    return (r->eax & 0xFFFF) == 0x004F ? 0 : -1;
}

static int vbe_info(void)
{
    sys_rmregs r;
    if (!vbuf && !(vbuf = (uint8_t *)sys_dos_alloc(1024, &vseg)))
        return -1;
    memset(vbuf, 0, 512);
    memcpy(vbuf, "VBE2", 4);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F00;
    r.es = vseg;
    r.edi = 0;
    if (vbe(&r) < 0 || memcmp(vbuf, "VESA", 4) != 0)
        return -1;
    return 0;
}

/* 0 when the chip found (virge.bus, virge.dev) is the primary VGA card, else -1 (DOS-GL's V4, the plan's review): the
 * layer reaches the chip's CRTC by the VGA's ports (3D4h, 3D5h), so a ViRGE or Trio3D beside a card the BIOS made the
 * display can't be driven, and DOS-GL would choose it before that card. Such a chip has its I/O decode off (it has no
 * I/O BARs: on, it would answer the VGA's ports beside the display), or sits behind a bridge on bus 0 that doesn't
 * forward the VGA's ranges (its bridge control's VGA Enable, bit 3). PCI configuration only: in a GLOS machine the
 * VGA's ports reach the card only once its memory is mapped (virge_map). Out of line and after the other code
 * (MGA_COLD): the code after this file keeps its places. */
static MGA_COLD int primary_check(void)
{
    int b;
    if (!(pci_read32(virge.bus, virge.dev, 0x04) & 1u))
        return -1;
    if (virge.bus == 0)
        return 0;
    for (b = 0; b < 32; b++) {
        if ((pci_read32(0, b, 0) & 0xFFFF) == 0xFFFF)
            continue;
        if (((pci_read32(0, b, 0x0C) >> 16) & 0x7F) != 1)      /* (header type 1: a bridge) */
            continue;
        if (((pci_read32(0, b, 0x18) >> 8) & 0xFF) == (uint32_t)virge.bus)
            return (pci_read32(0, b, 0x3C) >> 16) & 0x08 ? 0 : -1;
    }
    return -1;
}

int virge_find(void)
{
    int bus, dev;
    for (bus = 0; bus < 2; bus++)
        for (dev = 0; dev < 32; dev++) {
            uint32_t id = pci_read32(bus, dev, 0);
            if ((id & 0xFFFF) == VIRGE_PCI_VENDOR && ((id >> 16) == VIRGE_PCI_DX || (id >> 16) == VIRGE_PCI_TRIO3D)) {
                memset(&virge, 0, sizeof virge);
                virge.bus = bus;
                virge.dev = dev;
                virge.device_id = (uint16_t)(id >> 16);
                virge.revision = (uint8_t)pci_read32(bus, dev, 0x08);
                virge.bar0 = pci_read32(bus, dev, 0x10) & 0xFC000000u;   /* a 64 MB window */
                virge.vram_bytes = vbe_info() == 0 ? (uint32_t)(vbuf[0x12] | (vbuf[0x13] << 8)) << 16 : 0;
                if (!virge.vram_bytes)
                    virge.vram_bytes = 2u << 20;
                return primary_check();     /* (only the primary VGA card) */
            }
        }
    return -1;
}

/* The window over the whole of VRAM and the new MMIO: after every mode set,
 * which leaves them as the BIOS likes. CR58's size field: 2 for 2 MB, 3 for 4 MB. */
static void open_window(void)
{
    unlock();
    virge_cr_write(VIRGE_CR_EXT_MISC, (uint8_t)(virge_cr_read(VIRGE_CR_EXT_MISC) | 0x01));
    virge_cr_write(VIRGE_CR_LAW_HI, (uint8_t)(virge.bar0 >> 24));
    virge_cr_write(VIRGE_CR_LAW_LO, (uint8_t)(virge.bar0 >> 16));
    virge_cr_write(VIRGE_CR_LAW_CTL, (uint8_t)((virge_cr_read(VIRGE_CR_LAW_CTL) & ~0x13) | 0x10 |
                                              (virge.vram_bytes > (2u << 20) ? 3 : 2)));
    virge_cr_write(VIRGE_CR_MMIO, (uint8_t)((virge_cr_read(VIRGE_CR_MMIO) & ~0x18) | 0x08));
    /* The Trio3D also wants CR40 bit 0 with new MMIO open, and it put back after (X.Org's S3VEnableMmio and
       S3VDisableMmio, its only Trio3D-only step there). Before this was here, ibm300pl froze at VTWOD's first
       engine access (2026-12-03). */
    if (virge.device_id == VIRGE_PCI_TRIO3D) {
        if (!cr40_kept)
            cr40_was = virge_cr_read(VIRGE_CR_SYS_CONFIG), cr40_kept = 1;
        virge_cr_write(VIRGE_CR_SYS_CONFIG, (uint8_t)(virge_cr_read(VIRGE_CR_SYS_CONFIG) | 0x01));
    }
}

int virge_map(void)
{
    if (!virge.bar0)
        return -1;
    /* The maps first: in a GLOS machine the CRTC ports reach the card only once a map of its memory has given the
     * machine the screen (before it, CR40's "as found" would be a virtual VGA's 0). */
    virge.fb = (volatile uint8_t *)sys_map_phys(virge.bar0, virge.vram_bytes);
    virge.mmio = (volatile uint8_t *)sys_map_phys(virge.bar0 + VIRGE_MMIO_OFFSET, VIRGE_MMIO_SIZE);
    if (!virge.fb || !virge.mmio) {
        virge_unmap();
        return -1;
    }
    open_window();
    /* (at ring 0 only: the card's memory alone, its registers at +16 MB outside the range; any card not known bad,
     * mtrr_card_known_bad (D6-G): the Trio3D checked with it on bench A, 2026-12-03, the ViRGE/DX not yet) */
    sys_wc_fb(virge.bar0, virge.vram_bytes, 0x5333, virge.device_id);
    return 0;
}

void virge_unmap(void)
{
    if (virge.fb)
        sys_unmap_phys(virge.fb, virge.vram_bytes);
    if (virge.mmio)
        sys_unmap_phys(virge.mmio, VIRGE_MMIO_SIZE);
    virge.fb = virge.mmio = 0;
    if (cr40_kept) {
        unlock();
        virge_cr_write(VIRGE_CR_SYS_CONFIG, cr40_was);
        cr40_kept = 0;
    }
}

/* The BIOS's graphics modes this layer can use: 8-bit palettized, or direct
 * colour at 15, 16, 24 or 32 bits (15 when a 16-bit mode has 5 green bits),
 * in its order. The count; up to max into out. */
int virge_list_modes(virge_mode *out, int max)
{
    const uint16_t *p;
    uint16_t list[128];
    int n = 0, i, got = 0;
    if (vbe_info() < 0)
        return 0;
    p = (const uint16_t *)sys_real_ptr((uint16_t)(vbuf[0x10] | (vbuf[0x11] << 8)),
                                       (uint16_t)(vbuf[0x0E] | (vbuf[0x0F] << 8)));
    while (p && *p != 0xFFFF && n < 128)
        list[n++] = *p++;
    for (i = 0; i < n; i++) {
        sys_rmregs r;
        uint8_t *b = vbuf + 512;
        int mbpp, model;
        memset(b, 0, 256);
        memset(&r, 0, sizeof r);
        r.eax = 0x4F01;
        r.ecx = list[i];
        r.es = vseg;
        r.edi = 512;
        if (vbe(&r) < 0 || (b[0] & 0x11) != 0x11)      /* supported, graphics */
            continue;
        mbpp = b[0x19];
        model = b[0x1B];
        if (mbpp == 16 && model == 6 && b[0x21] == 5)   /* 5 green bits: 15-bit colour */
            mbpp = 15;
        if (!((mbpp == 8 && model == 4) || (mbpp > 8 && model == 6)))
            continue;
        if (out && got < max) {
            out[got].mode = list[i];
            out[got].width = (uint16_t)(b[0x12] | (b[0x13] << 8));
            out[got].height = (uint16_t)(b[0x14] | (b[0x15] << 8));
            out[got].bpp = (uint16_t)mbpp;
            out[got].pitch_bytes = (uint16_t)(b[0x10] | (b[0x11] << 8));
        }
        got++;
    }
    return got;
}

int virge_find_mode(int w, int h, int bpp, virge_mode *out)
{
    virge_mode m[64];
    int n = virge_list_modes(m, 64), i;
    for (i = 0; i < n && i < 64; i++)
        if (m[i].width == w && m[i].height == h && m[i].bpp == bpp) {
            *out = m[i];
            return 0;
        }
    return -1;
}

int virge_set_mode(const virge_mode *m)
{
    sys_rmregs r;
    virge_sync(100000);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F02;
    r.ebx = m->mode;
    if (vbe(&r) < 0)
        return -1;
    open_window();
    virge_mode_bpp = m->bpp;
    return 0;
}

void virge_text_mode(void)
{
    sys_rmregs r;
    virge_sync(100000);
    memset(&r, 0, sizeof r);
    r.eax = 0x0003;
    sys_rm_int(0x10, &r);
}
