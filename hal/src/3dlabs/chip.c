/* chip.c - the 3Dlabs Permedia 2: finding it on PCI, mapping region 0 and the frame buffer aperture, the RAMDAC's
 * indexed registers and palette, the VGA's extended registers (docs/3dlabs.md, PM1). Facts from X.Org's
 * xf86-video-glint 1.2.9 (glint_driver.c: the memory size, the frame buffer on region 2; pm2ramdac.c: the RAMDAC's
 * access), MIT/X11, and NetBSD's pm2fb (BSD); TI's TVP4020 references for the bits. Mapping reads only. */
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "mga/sys.h"
#include <string.h>

uint32_t pm2_bios_mem_config, pm2_bios_boot;
int pm2_bios_mem_known;

pm2_chip pm2;
void (*pm2_trace)(const char *step, uint32_t a, uint32_t b);

static uint32_t pci_read32(int bus, int dev, int reg)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (uint32_t)(reg & 0xFC));
    return sys_inl(0xCFC);
}

uint32_t pm2_pci_read(int reg) { return pci_read32(pm2.bus, pm2.dev, reg); }

int pm2_find(void)
{
    int bus, dev;
    for (bus = 0; bus < 8; bus++)
        for (dev = 0; dev < 32; dev++) {
            const uint32_t id = pci_read32(bus, dev, 0x00);
            if (id != (PM2_PCI_VENDOR_TI | PM2_PCI_TVP4020 << 16) && id != (PM2_PCI_VENDOR_3DLABS | PM2_PCI_PERMEDIA2 << 16))
                continue;
            memset(&pm2, 0, sizeof pm2);
            pm2.bus = bus, pm2.dev = dev;
            pm2.vendor = (uint16_t)id, pm2.device_id = (uint16_t)(id >> 16);
            pm2.revision = (uint8_t)pci_read32(bus, dev, 0x08);
            pm2.pci_command = (uint16_t)pci_read32(bus, dev, 0x04);
            pm2.r0_phys = pci_read32(bus, dev, 0x10) & 0xFFFFFFF0u;
            pm2.ap1_phys = pci_read32(bus, dev, 0x14) & 0xFFFFFFF0u;
            pm2.fb_phys = pci_read32(bus, dev, 0x18) & 0xFFFFFFF0u;
            return 0;
        }
    return -1;
}

int pm2_map_fail;

int pm2_map(void)
{
    pm2_wait w = { 0, 0, 0 };
    uint32_t mcf;
    pm2_map_fail = PM2_MAP_OK;
    if (!pm2.r0_phys || !pm2.fb_phys || !(pm2.pci_command & 0x0002))     /* (memory decoding as the BIOS left it) */
        return pm2_map_fail = PM2_MAP_DECODING, -1;
    /* (region 0 first, before any port of the VGA's is touched: in a GLOS machine the VGA's ports reach the card only
       once the machine holds the screen, which a map of one of the card's memory BARs gives it; RetroGPU 906943b) */
    pm2.r0 = (volatile uint32_t *)sys_map_phys(pm2.r0_phys, PM2_R0_MAP_BYTES);
    if (!pm2.r0)
        return pm2_map_fail = PM2_MAP_REGS, -1;
    while ((pm2_rd(PM2_R0_RESET_STATUS) & 0x80000000u)    /* (a software reset under way: not to be used yet) */
           && !pm2_wait_over(&w, 10000u, PM2_POLLS_PER_US * 10000u))
        ;
    mcf = pm2_rd(PM2_R0_MEM_CONFIG);
    if (!pm2_bios_mem_known && mcf != 0xFFFFFFFFu && !(pm2_rd(PM2_R0_RESET_STATUS) & 0x80000000u))
        pm2_bios_mem_config = mcf, pm2_bios_boot = pm2_rd(PM2_R0_BOOT_ADDRESS), pm2_bios_mem_known = 1;
    if ((pm2_rd(PM2_R0_RESET_STATUS) & 0x80000000u) || mcf == 0xFFFFFFFFu) {
        pm2_map_fail = mcf == 0xFFFFFFFFu ? PM2_MAP_NO_CHIP : PM2_MAP_RESET;
        pm2_unmap();
        return -1;
    }
    pm2.vram_bytes = (((mcf >> 29) & 3u) + 1u) << 21;     /* (X: banks of 2 MB) */
    pm2.fifo_idle = pm2_rd(PM2_R0_IN_FIFO_SPACE);
    pm2.fb = (volatile uint8_t *)sys_map_phys(pm2.fb_phys, pm2.vram_bytes);
    if (!pm2.fb) {
        pm2_map_fail = PM2_MAP_FB;
        pm2_unmap();
        return -1;
    }
    pm2_dead = 0;
    pm2_fifo_forget();
    return 0;
}

const char *pm2_map_why(void)
{
    switch (pm2_map_fail) {
    case PM2_MAP_DECODING: return "memory decoding off or no BARs (as the BIOS left the card)";
    case PM2_MAP_REGS: return "DPMI 0800h refused region 0 (GLOS machines map only GLOS's display card)" MGA_NUL10
                              MGA_NUL10 MGA_NUL10 "\0";      /* (rg/3dlabs.c's probe: rg_error's 160; mga/types.h) */
    case PM2_MAP_RESET: return "a software reset under way";
    case PM2_MAP_NO_CHIP: return "region 0 reads all ones";
    case PM2_MAP_FB: return "the frame buffer's map refused (DPMI 0800h)";
    default: return "mapped";
    }
}

void pm2_unmap(void)
{
    pm2_dma_stop();                             /* (before region 0 goes: the transfers done, the buffer given back) */
    if (pm2.fb)
        sys_unmap_phys(pm2.fb, pm2.vram_bytes);
    if (pm2.r0)
        sys_unmap_phys(pm2.r0, PM2_R0_MAP_BYTES);
    pm2.fb = NULL;
    pm2.r0 = NULL;
}

uint32_t pm2_chip_config(void) { return pm2.r0 ? pm2_rd(PM2_R0_CHIP_CONFIG) : 0; }
int pm2_vga_on(void) { return (pm2_chip_config() & PM2_CC_VGA_ENABLE) != 0; }

int pm2_ports_real(uint8_t *was, uint8_t *seen)
{
    const uint8_t w = (uint8_t)(pm2_rd(PM2_R0_DAC_WRITE_ADDR) & 0xFFu), probe = (uint8_t)(w ^ 0xA5u);
    uint8_t s, back;
    sys_outb(0x3C8, probe);
    s = (uint8_t)(pm2_rd(PM2_R0_DAC_WRITE_ADDR) & 0xFFu);
    sys_outb(0x3C8, w);
    back = (uint8_t)(pm2_rd(PM2_R0_DAC_WRITE_ADDR) & 0xFFu);
    pm2_wr(PM2_R0_DAC_WRITE_ADDR, w);           /* (as found, whatever the ports are) */
    if (was)
        *was = w;
    if (seen)
        *seen = s;
    return s == probe && back == w;
}

/* ---- The RAMDAC. X and NetBSD wait for room in the input FIFO before touching it (X's SLOW_WRITE); a short
   bounded wait here, none once the engine is dead (the RAMDAC's own registers don't go through the FIFO). */
static void dac_room(void)
{
    pm2_wait w = { 0, 0, 0 };
    if (pm2_dead)
        return;
    while (pm2_rd(PM2_R0_IN_FIFO_SPACE) == 0 && !pm2_wait_over(&w, 2000u, PM2_POLLS_PER_US * 2000u))
        ;
}

uint8_t pm2_dac_read(uint8_t index)
{
    int k;
    dac_room();
    pm2_wr(PM2_R0_DAC_WRITE_ADDR, index);
    for (k = 0; k < 5; k++)                     /* (X's GLINTDACDelay(5): bus reads between the index and the data) */
        (void)pm2_rd(PM2_R0_IN_FIFO_SPACE);
    return (uint8_t)pm2_rd(PM2_R0_DAC_INDEX_DATA);
}

void pm2_dac_write(uint8_t index, uint8_t value)
{
    dac_room();
    pm2_wr(PM2_R0_DAC_WRITE_ADDR, index);
    pm2_wr(PM2_R0_DAC_INDEX_DATA, value);
}

/* X's Permedia2ReadAddress/ReadData, an entry at a time */
void pm2_palette_read(uint8_t rgb[768])
{
    int i, c, k;
    for (i = 0; i < 256; i++) {
        dac_room();
        pm2_wr(PM2_R0_DAC_READ_ADDR, (uint32_t)i);
        for (c = 0; c < 3; c++) {
            for (k = 0; k < 5; k++)
                (void)pm2_rd(PM2_R0_IN_FIFO_SPACE);
            rgb[i * 3 + c] = (uint8_t)pm2_rd(PM2_R0_DAC_DATA);
        }
    }
}

void pm2_palette_write(const uint8_t rgb[768])
{
    int i;
    dac_room();
    pm2_wr(PM2_R0_DAC_WRITE_ADDR, 0);
    for (i = 0; i < 768; i++)
        pm2_wr(PM2_R0_DAC_DATA, rgb[i]);
}

/* ---- The VGA's indexed registers, each index port put back as found (PM2PROBE's way) */
uint8_t pm2_sr_read(uint8_t index)
{
    const uint8_t was = sys_inb(0x3C4);
    uint8_t v;
    sys_outb(0x3C4, index);
    v = sys_inb(0x3C5);
    sys_outb(0x3C4, was);
    return v;
}

void pm2_sr_write(uint8_t index, uint8_t value)
{
    const uint8_t was = sys_inb(0x3C4);
    sys_outb(0x3C4, index);
    sys_outb(0x3C5, value);
    sys_outb(0x3C4, was);
}

uint8_t pm2_gr_read(uint8_t index)
{
    const uint8_t was = sys_inb(0x3CE);
    uint8_t v;
    sys_outb(0x3CE, index);
    v = sys_inb(0x3CF);
    sys_outb(0x3CE, was);
    return v;
}

void pm2_gr_write(uint8_t index, uint8_t value)
{
    const uint8_t was = sys_inb(0x3CE);
    sys_outb(0x3CE, index);
    sys_outb(0x3CF, value);
    sys_outb(0x3CE, was);
}
