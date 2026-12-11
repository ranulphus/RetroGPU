/* chip.c - the S3 Savage4: finding it on PCI, its two windows, modes through its BIOS with X's settings after them,
 * the display start, the engine reset (docs/savage.md, the Savage4 plan's S4-1). Facts from xf86-video-savage 2.3.9
 * (savage_driver.c: PreInit's memory size, SavageModeInit's VBE path, SavageGEReset; savage_regs.h), MIT; see
 * ~/bench-archive/savage4-src/notes/savage4.md. */
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <string.h>

savage_chip savage;
int savage_dead;
static int keys_kept;                       /* the S3 keys and CR40 as found, put back at unmap */
static uint8_t cr38_was, cr39_was, sr08_was, cr40_was;

static uint32_t pci_read32(int bus, int dev, int reg)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (uint32_t)(reg & 0xFC));
    return sys_inl(0xCFC);
}

/* The PCI command register (bus mastering for command DMA: bci.c); the status half written as 0s, which clears no
 * status bit */
uint16_t savage_pci_command(void)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)savage.bus << 16) | ((uint32_t)savage.dev << 11) | 4u);
    return (uint16_t)sys_inl(0xCFC);
}

void savage_pci_set_command(uint16_t v)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)savage.bus << 16) | ((uint32_t)savage.dev << 11) | 4u);
    sys_outl(0xCFC, v);
}

uint8_t savage_cr_read(uint8_t index) { sys_outb(0x3D4, index); return sys_inb(0x3D5); }
void savage_cr_write(uint8_t index, uint8_t value) { sys_outb(0x3D4, index); sys_outb(0x3D5, value); }
uint8_t savage_sr_read(uint8_t index) { sys_outb(0x3C4, index); return sys_inb(0x3C5); }
void savage_sr_write(uint8_t index, uint8_t value) { sys_outb(0x3C4, index); sys_outb(0x3C5, value); }

/* The S3 keys (X savage_regs.h:218-242; CR38 is write-only: it doesn't read back) */
static void unlock(void)
{
    savage_cr_write(SAVAGE_CR_LOCK1, 0x48);
    savage_cr_write(SAVAGE_CR_LOCK2, 0xA0);
    savage_sr_write(SAVAGE_SR_LOCK, 0x06);
}

int savage_find(void)
{
    int bus, dev;
    for (bus = 0; bus < 8; bus++)               /* (an AGP card sits behind the AGP bridge: bus 1 on bench E) */
        for (dev = 0; dev < 32; dev++) {
            uint32_t id = pci_read32(bus, dev, 0x00);
            if (id == (SAVAGE_PCI_VENDOR | (uint32_t)SAVAGE_PCI_SAVAGE4 << 16)) {
                memset(&savage, 0, sizeof savage);
                savage.bus = bus, savage.dev = dev;
                savage.device_id = SAVAGE_PCI_SAVAGE4;
                savage.revision = (uint8_t)pci_read32(bus, dev, 0x08);
                savage.mmio_phys = pci_read32(bus, dev, 0x10) & 0xFFFFFFF0u;
                savage.fb_phys = pci_read32(bus, dev, 0x14) & 0xFFFFFFF0u;
                return 0;
            }
        }
    return -1;
}

/* Video memory: CR36 bits 7:5 index {2, 4, 8, 12, 16, 32, 64, 32} MB, but index 1 is 8 MB when CR68 bits 7:6 are 01
 * ("the BIOS says 4MB when it really means 8MB") (X savage_driver.c:1819-1852) */
static uint32_t vram_bytes(void)
{
    static const uint8_t mb[8] = { 2, 4, 8, 12, 16, 32, 64, 32 };
    const unsigned k = savage_cr_read(SAVAGE_CR_CONFIG) >> 5;
    if (k == 1 && (savage_cr_read(SAVAGE_CR_MEMCFG2) & 0xC0) == 0x40)
        return 8u << 20;
    return (uint32_t)mb[k] << 20;
}

int savage_map(void)
{
    if (!savage.mmio_phys || !savage.fb_phys)
        return -1;
    /* The register window first: in a GLOS machine the VGA ports (3C4/3D4) reach the card only once the machine
     * holds the screen, which a map of one of the card's memory BARs gives it; before that they read a virtual
     * VGA's 0s (CR36's memory size read as 2 MB, and the "as found" keys put back as 0s at the unmap). */
    savage.mmio = (volatile uint8_t *)sys_map_phys(savage.mmio_phys, SAVAGE_MMIO_BYTES);
    if (!savage.mmio)
        return -1;
    if (!keys_kept) {
        cr38_was = savage_cr_read(SAVAGE_CR_LOCK1), cr39_was = savage_cr_read(SAVAGE_CR_LOCK2);
        sr08_was = savage_sr_read(SAVAGE_SR_LOCK);
    }
    unlock();
    if (!keys_kept)
        cr40_was = savage_cr_read(SAVAGE_CR_SYS_CONFIG), keys_kept = 1;
    /* (the register window on: X's EnableMMIO, CR40 bit 0 on the Savage4; the BIOS leaves it off in text mode) */
    savage_cr_write(SAVAGE_CR_SYS_CONFIG, (uint8_t)(savage_cr_read(SAVAGE_CR_SYS_CONFIG) | 0x01));
    savage.vram_bytes = vram_bytes();
    savage.fb = (volatile uint8_t *)sys_map_phys(savage.fb_phys, savage.vram_bytes);
    if (!savage.mmio || !savage.fb) {
        savage_unmap();
        return -1;
    }
    sys_wc_fb(savage.fb_phys, savage.vram_bytes, 0x5333, savage.device_id);    /* (at ring 0 only; any card not known bad: mtrr_card_known_bad) */
    savage_dead = 0;
    return 0;
}

void savage_unmap(void)
{
    if (savage.mmio)
        savage_bci_stop();
    if (savage.fb)
        sys_unmap_phys(savage.fb, savage.vram_bytes);
    if (savage.mmio)
        sys_unmap_phys(savage.mmio, SAVAGE_MMIO_BYTES);
    savage.fb = savage.mmio = NULL;
    if (keys_kept) {
        savage_cr_write(SAVAGE_CR_SYS_CONFIG, cr40_was);
        savage_sr_write(SAVAGE_SR_LOCK, sr08_was);
        savage_cr_write(SAVAGE_CR_LOCK2, cr39_was);
        savage_cr_write(SAVAGE_CR_LOCK1, cr38_was);
        keys_kept = 0;
    }
}

/* ---- Modes through the BIOS ------------------------------------------------------------------------------- */

static uint8_t *vbuf;
static uint16_t vseg;

static int vbe(sys_rmregs *r)
{
    if (sys_rm_int(0x10, r) < 0)
        return -1;
    return (r->eax & 0xFFFF) == 0x004F ? 0 : -1;
}

int savage_list_modes(savage_mode *out, int max)
{
    sys_rmregs r;
    uint16_t list[200];
    const uint16_t *ml;
    int n = 0, i, k = 0;
    if (!vbuf && !(vbuf = (uint8_t *)sys_dos_alloc(1024, &vseg)))
        return 0;
    memset(vbuf, 0, 512);
    memcpy(vbuf, "VBE2", 4);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F00, r.es = vseg, r.edi = 0;
    if (vbe(&r) < 0 || memcmp(vbuf, "VESA", 4) != 0)
        return 0;
    ml = (const uint16_t *)sys_real_ptr((uint16_t)(vbuf[16] | (vbuf[17] << 8)), (uint16_t)(vbuf[14] | (vbuf[15] << 8)));
    for (i = 0; ml && i < 200 && ml[i] != 0xFFFF; i++)
        list[n++] = ml[i];
    for (i = 0; i < n && k < max; i++) {
        uint8_t *mi = vbuf + 512;
        memset(mi, 0, 256);
        memset(&r, 0, sizeof r);
        r.eax = 0x4F01, r.ecx = list[i], r.es = vseg, r.edi = 512;
        /* (graphics, linear frame buffer, packed (4) or direct colour (6), 8/16/32 bits; X skips numbers >= 0x200) */
        if (list[i] >= 0x200 || vbe(&r) < 0 || !(mi[0] & 0x80) || !(mi[0] & 0x10) || (mi[27] != 4 && mi[27] != 6))
            continue;
        if (mi[25] != 8 && mi[25] != 16 && mi[25] != 32)
            continue;
        out[k].mode = list[i];
        out[k].width = (uint16_t)(mi[18] | (mi[19] << 8));
        out[k].height = (uint16_t)(mi[20] | (mi[21] << 8));
        out[k].bpp = mi[25];
        out[k].pitch_bytes = (uint16_t)(mi[16] | (mi[17] << 8));
        k++;
    }
    return k;
}

int savage_find_mode(int w, int h, int bpp, savage_mode *out)
{
    savage_mode m[64];
    int n = savage_list_modes(m, 64), i;
    for (i = 0; i < n; i++)
        if (m[i].width == w && m[i].height == h && m[i].bpp == bpp) {
            *out = m[i];
            return 0;
        }
    return -1;
}

/* The BIOS's set (linear, the screen cleared), then X's settings after a VBE set (savage_driver.c:2490-2656) */
int savage_set_mode(const savage_mode *m)
{
    sys_rmregs r;
    int pitch8;
    if (savage_bci_running())
        savage_bci_stop();
    memset(&r, 0, sizeof r);
    r.eax = 0x4F02;
    r.ebx = (uint32_t)m->mode | 0x4000u;
    if (vbe(&r) < 0)
        return -1;
    unlock();
    savage_cr_write(SAVAGE_CR_LAW_CNTL, 0x13);                          /* the linear window */
    savage_cr_write(SAVAGE_CR_EXT_MEM, (uint8_t)(savage_cr_read(SAVAGE_CR_EXT_MEM) & ~0x10));   /* old MMIO off */
    savage_cr_write(SAVAGE_CR_CURSOR_MODE, 0);                          /* the hardware cursor off */
    savage_cr_write(SAVAGE_CR_FIFO_DELAY, (uint8_t)((savage_cr_read(SAVAGE_CR_FIFO_DELAY) & 0xF8) | 0x03));
    savage_cr_write(0x79, 0x04);                /* (X's "magical" FIFO value below 1024 pixels wide, desktop parts) */
    savage_cr_write(SAVAGE_CR_MEMCFG, 0x0C);    /* "16-bit memory access" */
    savage_cr_write(SAVAGE_CR_SYS_CONFIG, 0x01);                        /* the engine and the register window on */
    savage_cr_write(SAVAGE_CR_GE_CONFIG, (uint8_t)(savage_cr_read(SAVAGE_CR_GE_CONFIG) | 0xC1));   /* use the GBD */
    pitch8 = m->pitch_bytes >> 3;
    savage_cr_write(0x13, (uint8_t)pitch8);
    savage_cr_write(SAVAGE_CR_EXT_OFFSET, (uint8_t)((pitch8 & 0x300) >> 4));
    if (!(savage_cr_read(SAVAGE_CR_MEMCFG2) & 0x80))                    /* not SGRAM: no block write */
        savage_cr_write(SAVAGE_CR_BLOCK_WRITE, (uint8_t)(savage_cr_read(SAVAGE_CR_BLOCK_WRITE) | 0x10));
    sys_outb(0x3C2, (uint8_t)(sys_inb(0x3CC) | 0x0C));                 /* "the correct clock for some BIOSes" */
    if (m->bpp < 24 && !(savage_cr_read(SAVAGE_CR_EXT_MISC) & 0x10)) { /* (clock doubling some BIOSes leave on) */
        savage_sr_write(0x15, (uint8_t)(savage_sr_read(0x15) & ~0x10));
        savage_sr_write(0x18, (uint8_t)(savage_sr_read(0x18) & ~0x80));
    }
    return 0;
}

void savage_text_mode(void)
{
    sys_rmregs r;
    if (savage.mmio)
        savage_bci_stop();
    if (savage.mmio && !savage_dead)            /* (back to the CRTC's own start for the BIOS's text mode) */
        savage_cr_write(SAVAGE_CR_START_HI, (uint8_t)(savage_cr_read(SAVAGE_CR_START_HI) & ~0x80));
    memset(&r, 0, sizeof r);
    r.eax = 0x0003;
    sys_rm_int(0x10, &r);
    if (savage.mmio)
        unlock();                               /* (the BIOS's set locks them again) */
}

/* ---- The display ------------------------------------------------------------------------------------------ */

int savage_vsync_wait(uint32_t timeout_us)
{
    uint32_t t0 = sys_time_us();
    while (sys_inb(0x3DA) & 0x08)
        if (sys_time_us() - t0 >= timeout_us)
            return -1;
    while (!(sys_inb(0x3DA) & 0x08))
        if (sys_time_us() - t0 >= timeout_us)
            return -1;
    return 0;
}

/* The CRTC's start: CR0D (low), CR0C, CR69's low seven bits, in 4-byte units (the ViRGE's three; the Savage4's CR69
 * width is S4-1's to measure), with CR69 bit 7 clear */
int savage_set_start(uint32_t byte_off)
{
    const uint32_t u = byte_off >> 2;
    if ((byte_off & 3u) || byte_off >= savage.vram_bytes)
        return -1;
    savage_cr_write(0x0D, (uint8_t)u);
    savage_cr_write(0x0C, (uint8_t)(u >> 8));
    savage_cr_write(SAVAGE_CR_START_HI, (uint8_t)((u >> 16) & 0x7F));
    return 0;
}

/* The primary stream's start (X savage_accel.c:349-386): CR69 bit 7, both frame buffer addresses (multiples of 8:
 * X's MX branch masks with ~3; its Savage4 line ORs, likely a typo) and the stride in bytes, linear */
int savage_set_start_ps(uint32_t byte_off, int pitch_bytes)
{
    const uint32_t ld = (uint32_t)pitch_bytes;
    if ((byte_off & 7u) || byte_off >= savage.vram_bytes || !savage.mmio)
        return -1;
    savage_wr(SAVAGE_PS_STRIDE, (((ld * 2u) << 16) & 0x3FFFE000u) | (ld & 0x1FFFu));  /* (linear: X's, untiled) */
    savage_wr(SAVAGE_PS_ADDR0, byte_off);
    savage_wr(SAVAGE_PS_ADDR1, byte_off);
    savage_cr_write(SAVAGE_CR_START_HI, (uint8_t)(savage_cr_read(SAVAGE_CR_START_HI) | 0x80));
    return 0;
}

uint32_t savage_cursor_off(void)
{
    return ((savage.vram_bytes - 0x20000u) & ~0x1FFFFu) - 4096u;
}

/* ---- The engine reset (X's SavageGEReset, not from a time-out's path) -------------------------------------- */

int savage_engine_reset(void)
{
    const uint8_t cr66 = savage_cr_read(SAVAGE_CR_RESET);
    const uint32_t fifo = savage_rd(SAVAGE_FIFO_CONTROL), miu = savage_rd(SAVAGE_MIU_CONTROL),
                   st = savage_rd(SAVAGE_STREAMS_TIMEOUT), misc = savage_rd(SAVAGE_MISC_TIMEOUT);
    int k, ok = 0;
    if (!savage.mmio)
        return -1;
    sys_delay_us(10000u);
    for (k = 1; k < 10 && !ok; k++) {
        savage_cr_write(SAVAGE_CR_RESET, (uint8_t)(cr66 | 0x02));
        sys_delay_us(10000u);
        savage_cr_write(SAVAGE_CR_RESET, (uint8_t)(cr66 & ~0x02));
        sys_delay_us(10000u);
        sys_delay_us(10000u);
        /* (queue empty and the engine idle: X's test for the Savage4; one read, the engine quiet) */
        ok = (savage_rd(SAVAGE_ALT_STATUS_WORD0) & 0x0081FFFFu) == 0x00800000u;
    }
    savage_wr(SAVAGE_FIFO_CONTROL, fifo);
    savage_wr(SAVAGE_MIU_CONTROL, miu);
    savage_wr(SAVAGE_STREAMS_TIMEOUT, st);
    savage_wr(SAVAGE_MISC_TIMEOUT, misc);
    savage_wr(SAVAGE_SRC_BASE, 0);
    savage_wr(SAVAGE_DEST_BASE, 0);
    savage_wr(SAVAGE_MONO_PAT_0, ~0u);
    savage_wr(SAVAGE_MONO_PAT_1, ~0u);
    savage_dead = !ok;
    return ok ? 0 : -1;
}
