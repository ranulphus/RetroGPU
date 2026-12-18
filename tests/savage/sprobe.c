/* sprobe.c - SPROBE: the S3 Savage4's first step (the Savage4 plan's S4-0, docs/savage.md): find the chip on PCI,
 * read its configuration, the S3 extended CRTC and sequencer registers, its memory size, and, if the BIOS left the
 * register window (BAR0) on, the BCI status, bitmap descriptor and stream registers there; then the video BIOS's
 * name and every VBE mode. Reads only, but for the S3 unlock keys (CR38, CR39, SR08), written to read the extended
 * registers and put back as they were. The register window is not switched on here (CR40 bit 0 read only).
 * Sources (MIT; ~/bench-archive/savage4-src, notes/savage4.md): xf86-video-savage 2.3.9 (savage_driver.c's PreInit,
 * savage_regs.h, savage_pciids.h), Linux 6.2's savage DRM (savage_drv.h).
 *
 *   SPROBE
 *
 * Lines: SPROBE-PCI, SPROBE-AGP, SPROBE-CR, SPROBE-SR, SPROBE-CLK, SPROBE-CLK-REG, SPROBE-MEM, SPROBE-MMIO,
 * SPROBE-BIOS, SPROBE-VBE, SPROBE-MODE; tests "pci", "unlock", "vbe".
 *
 * SPROBE-CLK (the fleet session's clock reader, savage/clk.h): the memory clock (SR10, SR11; X.Org reads no other)
 * and the pixel clock (SR12, SR13, SR29) in MHz by X.Org's savage formulas, with MISC's clock select. */
#include "hx.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include "savage/clk.h"
#include <stdio.h>
#include <string.h>

#define S3_VENDOR 0x5333

/* The Savage family's PCI IDs (X savage_pciids.h, X savage_driver.c's names) */
static const char *savage_name(uint16_t id)
{
    switch (id) {
    case 0x8A20: return "Savage3D";
    case 0x8A21: return "Savage3D-MV";
    case 0x8A22: return "Savage4";
    case 0x8A25: return "ProSavage PM133";
    case 0x8A26: return "ProSavage KM133";
    case 0x8C10: return "Savage/MX-MV";
    case 0x8C11: return "Savage/MX";
    case 0x8C12: return "Savage/IX-MV";
    case 0x8C13: return "Savage/IX";
    case 0x8C22: return "SuperSavage/MX 128";
    case 0x8C24: return "SuperSavage/MX 64";
    case 0x8C26: return "SuperSavage/MX 64C";
    case 0x8C2A: case 0x8C2B: case 0x8C2C: case 0x8C2D: case 0x8C2E: case 0x8C2F: return "SuperSavage/IX";
    case 0x8D01: return "Twister PN133";
    case 0x8D02: return "Twister KN133";
    case 0x8D03: return "ProSavage DDR";
    case 0x8D04: return "ProSavage DDR-K";
    case 0x9102: return "Savage2000";
    default:     return NULL;
    }
}

static uint8_t cr_read(uint8_t i) { sys_outb(0x3D4, i); return sys_inb(0x3D5); }
static void cr_write(uint8_t i, uint8_t v) { sys_outb(0x3D4, i); sys_outb(0x3D5, v); }
static uint8_t sr_read(uint8_t i) { sys_outb(0x3C4, i); return sys_inb(0x3C5); }
static void sr_write(uint8_t i, uint8_t v) { sys_outb(0x3C4, i); sys_outb(0x3C5, v); }

/* VBE through the BIOS: a DOS buffer for the info blocks */
static uint8_t *vbuf;
static uint16_t vseg;

static int vbe(sys_rmregs *r)
{
    if (sys_rm_int(0x10, r) < 0)
        return -1;
    return (r->eax & 0xFFFF) == 0x004F ? 0 : -1;
}

static const char *far_str(const uint8_t *p, char *out, int n)
{
    uint16_t off = (uint16_t)(p[0] | (p[1] << 8)), seg = (uint16_t)(p[2] | (p[3] << 8));
    const char *s = (seg || off) ? (const char *)sys_real_ptr(seg, off) : NULL;
    int i = 0;
    if (s)
        for (; i < n - 1 && s[i] && s[i] >= 32 && s[i] < 127; i++)
            out[i] = s[i];
    out[i] = 0;
    return out;
}

/* Video memory by CR36 bits 7:5 on the Savage4 (X savage_driver.c:1819-1852): {2, 4, 8, 12, 16, 32, 64, 32} MB,
 * but index 1 is 8 MB when CR68 bits 7:6 are 01 ("the BIOS says 4MB when it really means 8MB") */
static unsigned mem_mb(uint8_t cr36, uint8_t cr68)
{
    static const unsigned mb[8] = { 2, 4, 8, 12, 16, 32, 64, 32 };
    const unsigned k = cr36 >> 5;
    if (k == 1 && (cr68 & 0xC0) == 0x40)
        return 8;
    return mb[k];
}

static void mmio_lines(uint32_t bar0)
{
    static const struct { uint32_t off; const char *name; } regs[] = {
        { 0x48C00, "status0" }, { 0x48C04, "status1_tag" }, { 0x48C0C, "shadow_addr" }, { 0x48C10, "shadow_thresh" },
        { 0x48C14, "cob" }, { 0x48C18, "bci_cntl" }, { 0x48C40, "tiled0" }, { 0x48C44, "tiled1" },
        { 0x48C60, "alt_status0" }, { 0x8168, "gbd_lo" }, { 0x816C, "gbd_hi" }, { 0x8170, "pbd_lo" },
        { 0x8174, "pbd_hi" }, { 0x8178, "sbd_lo" }, { 0x817C, "sbd_hi" }, { 0x81C0, "ps_addr0" }, { 0x81C4, "ps_addr1" },
        { 0x81C8, "ps_stride" }, { 0x81CC, "ps_dbl" }, { 0x8200, "fifo_cntl" }, { 0x8204, "miu_cntl" },
        { 0x8504, "subsys_stat" }, { 0x850C, "adv_func" },
    };
    volatile uint8_t *mm = (volatile uint8_t *)sys_map_phys(bar0 & 0xFFFFFFF0u, 512u << 10);
    char line[600];
    int i, len = 0;
    if (!mm) {
        hx_log("SPROBE-MMIO not mapped (BAR0 %08lx)", (unsigned long)bar0);
        return;
    }
    len = sprintf(line, "SPROBE-MMIO");
    for (i = 0; i < (int)(sizeof regs / sizeof regs[0]); i++) {
        len += sprintf(line + len, " %s=%08lx", regs[i].name, (unsigned long)*(volatile uint32_t *)(mm + regs[i].off));
        if (len > 480) {
            hx_log("%s", line);
            len = sprintf(line, "SPROBE-MMIO");
        }
    }
    hx_log("%s", line);
    /* (the CRTC's index through the window's VGA mirror against the I/O port: CR36 both ways; an index write) */
    mm[0x83D4] = 0x36;
    hx_log("SPROBE-MMIO cr36 by mmio=%02x by io=%02x", mm[0x83D5], cr_read(0x36));
    sys_unmap_phys(mm, 512u << 10);
}

int main(int argc, char **argv)
{
    int bus, dev, found = 0, bx = 0, dx = 0, i, n = 0;
    uint16_t did = 0, list[200];
    uint32_t cmd, bar0, bar1, bar2;
    uint8_t cr38, cr39, sr08, cr11;
    sys_rmregs r;
    char oem[64], vend[64], prod[64];
    (void)argc;
    hx_init(1, argv, "sprobe");
    for (bus = 0; bus < 8 && !found; bus++)       /* (an AGP card sits behind the AGP bridge, bus 1) */
        for (dev = 0; dev < 32 && !found; dev++) {
            uint32_t id = mga_pci_read32(bus, dev, 0, 0);
            if ((id & 0xFFFF) == S3_VENDOR && savage_name((uint16_t)(id >> 16))) {
                found = 1, bx = bus, dx = dev, did = (uint16_t)(id >> 16);
            }
        }
    hx_test("pci", found, found ? "S3 %s (5333:%04x) at %d:%d" : "no Savage on PCI", found ? savage_name(did) : "",
            (unsigned)did, bx, dx);
    if (!found)
        hx_done(1);
    cmd = mga_pci_read32(bx, dx, 0, 0x04);
    bar0 = mga_pci_read32(bx, dx, 0, 0x10);
    bar1 = mga_pci_read32(bx, dx, 0, 0x14);
    bar2 = mga_pci_read32(bx, dx, 0, 0x18);
    hx_log("SPROBE-PCI bus=%d dev=%d id=5333:%04x rev=%02x class=%06lx cmd=%04lx status=%04lx bar0=%08lx bar1=%08lx "
           "bar2=%08lx subsys=%08lx rom=%08lx irq=%lu", bx, dx, (unsigned)did,
           (unsigned)(mga_pci_read32(bx, dx, 0, 0x08) & 0xFF), (unsigned long)(mga_pci_read32(bx, dx, 0, 0x08) >> 8),
           (unsigned long)(cmd & 0xFFFF), (unsigned long)(cmd >> 16), (unsigned long)bar0, (unsigned long)bar1,
           (unsigned long)bar2, (unsigned long)mga_pci_read32(bx, dx, 0, 0x2C),
           (unsigned long)mga_pci_read32(bx, dx, 0, 0x30), (unsigned long)(mga_pci_read32(bx, dx, 0, 0x3C) & 0xFF));
    if (cmd & (1u << 20)) {                     /* (a capability list: the AGP one) */
        uint32_t p = mga_pci_read32(bx, dx, 0, 0x34) & 0xFC;
        int guard = 0;
        while (p && guard++ < 16) {
            uint32_t h = mga_pci_read32(bx, dx, 0, p);
            if ((h & 0xFF) == 0x02)
                hx_log("SPROBE-AGP cap=%02lx version=%lu.%lu status=%08lx command=%08lx", (unsigned long)p,
                       (unsigned long)((h >> 20) & 0xF), (unsigned long)((h >> 16) & 0xF),
                       (unsigned long)mga_pci_read32(bx, dx, 0, p + 4), (unsigned long)mga_pci_read32(bx, dx, 0, p + 8));
            else
                hx_log("SPROBE-AGP cap=%02lx id=%02lx", (unsigned long)p, (unsigned long)(h & 0xFF));
            p = (h >> 8) & 0xFC;
        }
    }

    /* The extended registers: the S3 keys written, the registers read, the keys put back (X savage_regs.h:218-242) */
    cr38 = cr_read(0x38), cr39 = cr_read(0x39), sr08 = sr_read(0x08), cr11 = cr_read(0x11);
    cr_write(0x38, 0x48);
    cr_write(0x39, 0xA0);
    sr_write(0x08, 0x06);
    /* (CR38 is a key: it doesn't read back. The unlock shows in the chip ID registers CR2D/CR2E reading the PCI ID) */
    hx_test("unlock", ((unsigned)cr_read(0x2D) << 8 | cr_read(0x2E)) == did,
            "CR2D/CR2E %02x%02x; CR38 %02x CR39 %02x SR08 %02x as found (CR11 %02x)", cr_read(0x2D), cr_read(0x2E), cr38,
            cr39, sr08, cr11);
    {
        static const uint8_t crs[] = { 0x13, 0x2D, 0x2E, 0x2F, 0x30, 0x31, 0x36, 0x37, 0x40, 0x45, 0x4C, 0x4D, 0x50, 0x51,
                                       0x53, 0x58, 0x59, 0x5A, 0x66, 0x67, 0x68, 0x69, 0x6F, 0x79, 0x85, 0x88, 0x90, 0x91 };
        static const uint8_t srs[] = { 0x08, 0x10, 0x11, 0x12, 0x13, 0x15, 0x18, 0x1B, 0x29, 0x30 };
        char line[400];
        int len = sprintf(line, "SPROBE-CR");
        for (i = 0; i < (int)sizeof crs; i++)
            len += sprintf(line + len, " %02x=%02x", crs[i], cr_read(crs[i]));
        hx_log("%s", line);
        len = sprintf(line, "SPROBE-SR");
        for (i = 0; i < (int)sizeof srs; i++)
            len += sprintf(line + len, " %02x=%02x", srs[i], sr_read(srs[i]));
        len += sprintf(line + len, " misc=%02x", sys_inb(0x3CC));
        hx_log("%s", line);
        {
            struct savage_pll mclk, dclk;
            const uint8_t misc = sys_inb(0x3CC);
            savage_clk_mclk(sr_read(0x10), sr_read(0x11), &mclk);
            savage_clk_dclk(sr_read(0x12), sr_read(0x13), sr_read(0x29), &dclk);
            hx_log("SPROBE-CLK mclk_mhz=%lu.%03lu dclk_mhz=%lu.%03lu ref_mhz=14.318 clock_select=%u",
                   (unsigned long)(mclk.khz / 1000u), (unsigned long)(mclk.khz % 1000u),
                   (unsigned long)(dclk.khz / 1000u), (unsigned long)(dclk.khz % 1000u), (unsigned)((misc >> 2) & 3u));
            hx_log("SPROBE-CLK-REG mclk_m=%u mclk_n=%u mclk_r=%u dclk_m=%u dclk_n=%u dclk_r=%u", mclk.m, mclk.n, mclk.r,
                   dclk.m, dclk.n, dclk.r);
        }
        hx_log("SPROBE-MEM %u MB (CR36 %02x CR68 %02x: %s)", mem_mb(cr_read(0x36), cr_read(0x68)), cr_read(0x36),
               cr_read(0x68), (cr_read(0x68) & 0x80) ? "SGRAM" : "SDRAM");
        if (cr_read(0x40) & 0x01)
            mmio_lines(bar0);
        else
            hx_log("SPROBE-MMIO off (CR40 bit 0 clear): the register window as the BIOS left it, not switched on here");
    }
    sr_write(0x08, sr08);
    cr_write(0x39, cr39);
    cr_write(0x38, cr38);

    /* The video BIOS's name (the shadow at C000:0) */
    {
        const uint8_t *rom = (const uint8_t *)sys_real_ptr(0xC000, 0);
        if (rom && rom[0] == 0x55 && rom[1] == 0xAA) {
            char name[96];
            int k = 0;
            for (i = 0; i < 0x200 && k == 0; i++)       /* (the first readable run of 12+ characters) */
                if (rom[i] >= 32 && rom[i] < 127) {
                    int j = i;
                    while (j < 0x400 && rom[j] >= 32 && rom[j] < 127 && j - i < 90)
                        j++;
                    if (j - i >= 12) {
                        memcpy(name, rom + i, (size_t)(j - i));
                        name[j - i] = 0;
                        k = 1;
                    } else
                        i = j;
                }
            hx_log("SPROBE-BIOS size=%u KB name=\"%s\"", rom[2] / 2u, k ? name : "");
        } else
            hx_log("SPROBE-BIOS no signature at C000:0");
    }

    /* VBE: the controller's information, then every mode */
    vbuf = (uint8_t *)sys_dos_alloc(1024, &vseg);
    if (!vbuf)
        hx_done(1);
    memset(vbuf, 0, 512);
    memcpy(vbuf, "VBE2", 4);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F00, r.es = vseg, r.edi = 0;
    if (vbe(&r) < 0) {
        hx_test("vbe", 0, "4F00 failed (AX=%04lx)", (unsigned long)(r.eax & 0xFFFF));
        hx_done(1);
    }
    {
        uint16_t ver = (uint16_t)(vbuf[4] | (vbuf[5] << 8)), off = (uint16_t)(vbuf[14] | (vbuf[15] << 8)),
                 seg = (uint16_t)(vbuf[16] | (vbuf[17] << 8)), mem64k = (uint16_t)(vbuf[18] | (vbuf[19] << 8));
        const uint16_t *ml = (const uint16_t *)sys_real_ptr(seg, off);
        hx_log("SPROBE-VBE ver=%u.%u mem=%u KB oem=\"%s\" vendor=\"%s\" product=\"%s\"", ver >> 8, ver & 0xFF,
               mem64k * 64u, far_str(vbuf + 6, oem, sizeof oem), far_str(vbuf + 22, vend, sizeof vend),
               far_str(vbuf + 26, prod, sizeof prod));
        for (i = 0; ml && i < 200 && ml[i] != 0xFFFF; i++)
            list[n++] = ml[i];
        hx_test("vbe", 1, "VBE %u.%u, %d modes", ver >> 8, ver & 0xFF, n);
    }
    for (i = 0; i < n; i++) {
        uint8_t *mi = vbuf + 512;
        memset(mi, 0, 256);
        memset(&r, 0, sizeof r);
        r.eax = 0x4F01, r.ecx = list[i], r.es = vseg, r.edi = 512;
        if (vbe(&r) < 0)
            continue;
        hx_log("SPROBE-MODE m=%03x %ux%ux%u model=%u attr=%02x pitch=%u lfb=%08lx", (unsigned)list[i],
               mi[18] | (mi[19] << 8), mi[20] | (mi[21] << 8), mi[25], mi[27], mi[0], mi[16] | (mi[17] << 8),
               (unsigned long)((uint32_t)mi[40] | (uint32_t)mi[41] << 8 | (uint32_t)mi[42] << 16 | (uint32_t)mi[43] << 24));
    }
    hx_done(0);
}
