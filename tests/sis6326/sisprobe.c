/* sisprobe.c - SISPROBE: the SiS 6326's first step (SI0, docs/sis6326.md; the research notes' §9 "S0" list and §11's
 * 8 MB reads): find the chip on PCI and read, as the BIOS (or the program before) left them,
 *   - PCI configuration 00h-3Fh (no BAR sizing), the revision, subsystem, BARs, interrupt pin and capability list;
 *   - the video BIOS's name and the VBE mode in force (4F03);
 *   - SR05 and CR80 raw, then, unlocked, SR00-SR3F, CR00-CR26, CR80-CRBF, MISC (3CC), the input status registers
 *     (3C2, 3DA), the scanline counter sampled 16 times (CR20 latches CR1B-CR1D), and whether BAR2 is the relocated
 *     VGA I/O (the sequencer through BAR2 + 44h/45h against 3C4/3C5); then the locks put back as they were;
 *   - the fields the notes name decoded from those readings: memory size (SR0C, X.Org's table), DRAM type, clocks,
 *     the windows (SR06, SR0B, SR20/21), the queue (SR27, SR2C, SR3C, SR3D-3F), SR39's 3D enable, the straps (SR0D,
 *     SR0E), the cursor (SR38), the display's pitch and start;
 *   - VBE 4F00 (version, TotalMemory, OEM strings) and 4F01 for every listed mode (no mode set);
 *   - last, only when the BIOS left the MMIO window at BAR1 (SR0B D[6:5] = 11): the 2D engine's registers 8280h-832Bh
 *     and the 3D registers the data sheet documents in 8800h-8B7Fh, TSTATUS (89FCh) first.
 *
 *   SISPROBE [no3d]
 *
 * no3d: no read of 8800h-8B7Fh at all (TSTATUS included). Those reads come last and are announced first, so a hang
 * there names itself; the data sheet lists every 3D register as readable, and Utah-GLX's driver read 8800h-8B7Ch at
 * start-up, but the reserved stretches 8860h-89F7h and 8AD4h-8AFFh (TEND, a dummy byte register, at 8AFFh) are left
 * out.
 *
 * Writes: the VGA index ports (3C4, the CRTC's 3D4 or 3B4, and BAR2 + 44h/54h when BAR2 is probed) and the extension
 * unlocks SR05 = 86h and CR80 = 86h, each only when it reads locked, put back afterwards as X.Org's
 * sisRestoreExtRegisterLock does (00h unless it read A1h) and read back; both index ports end as found. Nothing is
 * written to the MMIO window, the frame buffer, PCI configuration or any other register. The MMIO window is not
 * switched on here.
 *
 * Output: HX lines on COM1, on the screen in a text mode, and appended to <HX_OUT or C:\OUT>\SISPROBE.TXT (unless
 * the caller set HX_LOGFILE). Lines: SISPROBE-FILE, -PCI, -CFG, -CAP, -BIOS, -NOW, -VGA, -SR, -CR, -CRX, -SCAN,
 * -BAR2, -ID, -MEM, -CLK, -WIN, -LFB, -QUEUE, -3DEN, -STRAP, -CURSOR, -DISP, -VBE, -VBEOEM, -MODE, -8MB, -MMIO, -2D,
 * -3D; tests "pci", "unlock", "restore", "scanline", "vbe".
 *
 * Sources (MIT; ~/bench-archive/sis6326-src, notes/sis6326.md): xf86-video-sis 0.12.0 (sis_driver.c's unlock and
 * relock and its revision table, sis_setup.c's sisOldSetup for the size and DRAM type, sis_dac.c's SiSMclk, sis_vga.c,
 * sis_regs.h's relocated port offsets), Utah-GLX's sis6326 driver (its start-up register dump); register meanings
 * from SiS's data sheet, a private reference. */
#include "hx.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* GLOS's window mark (N6g.5; gl/src/dgl/glos.c's for DOS-GL's programs): "GLOS-GLW", NUL, version 1, in .data (not
 * const: DJGPP puts read-only data in .text), kept by `used`. Under GLOS (API 2.22) an unmarked DOS program runs in
 * an NDOS machine whose VGA ports (3C4/3C5...) are virtual until it goes full-screen (the P3: SISTRI read SR0C as 0
 * there and sized the card at 1 MB); a marked one runs in the system VM with the card's own. */
__attribute__((used)) char __sisprobe_glw_mark[16] = { 'G', 'L', 'O', 'S', '-', 'G', 'L', 'W', 0, 1 };

#define SIS_VENDOR 0x1039
#define SIS_6326   0x6326
#define MMIO_BYTES 0x10000u
#define TAKE_FB_BYTES 0x10000u

/* The card taken before any register is read: BAR1 and BAR0's first 64 KB mapped, kept to the end. Under GLOS a
 * program in a machine gets the card's own VGA ports with its first mapping of the card. */
static volatile void *take_fb, *take_mm;

static void take(uint32_t bar0, uint32_t bar1)
{
    const uint32_t b0 = bar0 & 0xFFFFFFF0u, b1 = bar1 & 0xFFFFFFF0u;
    take_fb = !(bar0 & 1) && b0 ? sys_map_phys(b0, TAKE_FB_BYTES) : NULL;
    take_mm = !(bar1 & 1) && b1 ? sys_map_phys(b1, MMIO_BYTES) : NULL;
    hx_log("SISPROBE-TAKE BAR0 %08lx %s, BAR1 %08lx %s (mapped before any register is read: under GLOS a machine's "
           "program gets the card's own ports so)", (unsigned long)b0, take_fb ? "mapped" : "NOT mapped",
           (unsigned long)b1, take_mm ? "mapped" : "NOT mapped");
}

static void release(void)
{
    if (take_fb)
        sys_unmap_phys(take_fb, TAKE_FB_BYTES);
    if (take_mm)
        sys_unmap_phys(take_mm, MMIO_BYTES);
    take_fb = take_mm = NULL;
}

static uint16_t crtc = 0x3D4;                   /* the CRTC's index port: 3D4, or 3B4 when MISC bit 0 is clear */

static uint8_t sr_read(uint8_t i) { sys_outb(0x3C4, i); return sys_inb(0x3C5); }
static void sr_write(uint8_t i, uint8_t v) { sys_outb(0x3C4, i); sys_outb(0x3C5, v); }
static uint8_t cr_read(uint8_t i) { sys_outb(crtc, i); return sys_inb((uint16_t)(crtc + 1)); }
static void cr_write(uint8_t i, uint8_t v) { sys_outb(crtc, i); sys_outb((uint16_t)(crtc + 1), v); }

/* The readings */
static uint8_t sr[64], cr[0x27], crx[64];
static uint8_t misc, is0, is1;

/* VBE through the BIOS: a DOS buffer for the info blocks */
static uint8_t *vbuf;
static uint16_t vseg;

static int vbe(sys_rmregs *r)
{
    if (sys_rm_int(0x10, r) < 0)
        return -1;
    return (r->eax & 0xFFFF) == 0x004F ? 0 : -1;
}

static int vbe_mode_info(uint16_t mode, uint8_t *mi)
{
    sys_rmregs r;
    memset(mi, 0, 256);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F01;
    r.ecx = mode;
    r.es = vseg;
    r.edi = (uint32_t)(mi - vbuf);
    return vbe(&r);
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

static unsigned w16(const uint8_t *p) { return (unsigned)(p[0] | (p[1] << 8)); }
static uint32_t w32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* X.Org's names for the revisions (sis_driver.c: "6326 AGP" G0/H0 without TV-out or MPEG-2, "DVD" D2 and Cx with) */
static const char *rev_name(uint8_t rev)
{
    if (rev == 0xAF) return "Ax";
    if (rev == 0x0A) return "AGP G0";
    if (rev == 0x0B) return "AGP H0";
    switch (rev & 0xF0) {
    case 0xD0: return "DVD Dx/H0";
    case 0x90: return "9x";
    case 0xC0: return "Cx";
    default:   return "not in X.Org's table";
    }
}

static void dump8(const char *tag, unsigned first, const uint8_t *v, unsigned n)
{
    char line[200];
    unsigned i;
    int len = sprintf(line, "SISPROBE-%s %02x-%02x:", tag, first, first + n - 1);
    for (i = 0; i < n; i++)
        len += sprintf(line + len, " %02x", v[i]);
    hx_log("%s", line);
}

/* The first run of 12+ printable bytes in rom[0, to) (holding `needle`, if given), at most n - 1 of them */
static int rom_run(const uint8_t *rom, unsigned to, const char *needle, char *out, unsigned n)
{
    unsigned i = 0;
    while (i < to) {
        unsigned j = i;
        while (j < to && rom[j] >= 32 && rom[j] < 127)
            j++;
        if (j - i >= 12) {
            const unsigned k = j - i < n - 1 ? j - i : n - 1;
            memcpy(out, rom + i, k);
            out[k] = 0;
            if (!needle || strstr(out, needle))
                return 1;
        }
        i = j + 1;
    }
    out[0] = 0;
    return 0;
}

static void bios_line(void)
{
    const uint8_t *rom = (const uint8_t *)sys_real_ptr(0xC000, 0);
    char first[96], name[96];
    unsigned size;
    if (!rom || rom[0] != 0x55 || rom[1] != 0xAA) {
        hx_log("SISPROBE-BIOS no signature at C000:0");
        return;
    }
    size = rom[2] * 512u;
    if (size > 0x10000u || size == 0)
        size = 0x8000u;
    rom_run(rom, size < 0x400u ? size : 0x400u, NULL, first, 80);
    if (!rom_run(rom, size, "6326", name, 80))
        rom_run(rom, size, "SiS", name, 80);
    hx_log("SISPROBE-BIOS size=%u KB first=\"%s\" named=\"%s\"", size / 1024u, first, name);
}

/* Another PCI function's I/O BAR, or a bridge's I/O window on the chip's bus, inside [lo, hi): the relocated VGA ports
 * at BAR2 + 40h-5Fh are probed only when nothing else on PCI claims them (BAR2's size can't be read without writes). */
static int io_claimed(int sb, int sd, uint32_t lo, uint32_t hi, char *who, size_t whon)
{
    int bus, dev, fn;
    for (bus = 0; bus < 8; bus++)
        for (dev = 0; dev < 32; dev++)
            for (fn = 0; fn < 8; fn++) {
                const uint32_t id = mga_pci_read32(bus, dev, fn, 0);
                uint32_t hdr;
                int k, nbar;
                if ((id & 0xFFFF) == 0xFFFF || (id & 0xFFFF) == 0) {
                    if (fn == 0)
                        break;
                    continue;
                }
                hdr = (mga_pci_read32(bus, dev, fn, 0x0C) >> 16) & 0xFF;
                nbar = (hdr & 0x7F) == 0 ? 6 : (hdr & 0x7F) == 1 ? 2 : 0;
                for (k = 0; k < nbar && !(bus == sb && dev == sd && fn == 0); k++) {
                    const uint32_t b = mga_pci_read32(bus, dev, fn, 0x10 + 4 * k);
                    if ((b & 1) && (b & 0xFFFCu) >= lo && (b & 0xFFFCu) < hi) {
                        snprintf(who, whon, "%d:%d.%d %04lx:%04lx BAR%d %04lx", bus, dev, fn,
                                 (unsigned long)(id & 0xFFFF), (unsigned long)(id >> 16), k,
                                 (unsigned long)(b & 0xFFFC));
                        return 1;
                    }
                }
                if ((hdr & 0x7F) == 1 && bus == sb) {   /* (a PCI-to-PCI bridge's I/O window, 4 KB units) */
                    const uint32_t w = mga_pci_read32(bus, dev, fn, 0x1C);
                    const uint32_t base = (w & 0xF0u) << 8, limit = ((w & 0xF000u) | 0xFFFu);
                    if (base <= limit && base < hi && limit >= lo) {
                        snprintf(who, whon, "%d:%d.%d bridge I/O window %04lx-%04lx", bus, dev, fn,
                                 (unsigned long)base, (unsigned long)limit);
                        return 1;
                    }
                }
                if (fn == 0 && !(hdr & 0x80))
                    break;                              /* (not multi-function) */
            }
    return 0;
}

/* BAR2: X.Org's relocated VGA ports (sis_regs.h: SR at +44h, CR at +54h, input status 1 at +5Ah, MISC read at +4Ch),
 * which the data sheet gives as 16 bytes for the VMI port. Called while the extended registers are unlocked. */
static void bar2_lines(int bx, int dx, uint32_t cmd, uint32_t bar2)
{
    const uint16_t io = (uint16_t)(bar2 & 0xFFFCu);
    char who[96];
    uint8_t a, b;
    unsigned i, bad = 0, crbad = 0;
    char diffs[160];
    int dlen = 0;
    diffs[0] = 0;
    if (!(bar2 & 1) || !io) {
        hx_log("SISPROBE-BAR2 %08lx: not an I/O BAR; not probed", (unsigned long)bar2);
        return;
    }
    if (!(cmd & 1)) {
        hx_log("SISPROBE-BAR2 io %04x: I/O decoding off (PCI command %04lx); not probed", io,
               (unsigned long)(cmd & 0xFFFF));
        return;
    }
    if (sr[0x33] & 0x20) {
        hx_log("SISPROBE-BAR2 io %04x: SR33 D5 = 1 (relocated VGA I/O decoding off); not probed", io);
        return;
    }
    if (io_claimed(bx, dx, io, (uint32_t)io + 0x80u, who, sizeof who)) {
        hx_log("SISPROBE-BAR2 io %04x: %s lies within io+00h-7Fh; not probed", io, who);
        return;
    }
    sys_outb((uint16_t)(io + 0x44), 0x05);
    a = sys_inb((uint16_t)(io + 0x45));
    b = sr_read(0x05);
    if (a != b) {
        hx_log("SISPROBE-BAR2 io %04x: SR05 by io+44h/45h = %02x, by 3C4/3C5 = %02x: not the sequencer; stopped", io,
               a, b);
        return;
    }
    for (i = 0; i < 64; i++) {
        sys_outb((uint16_t)(io + 0x44), (uint8_t)i);
        a = sys_inb((uint16_t)(io + 0x45));
        b = sr_read((uint8_t)i);
        if (a != b) {
            bad++;
            if (dlen < 120)
                dlen += sprintf(diffs + dlen, " SR%02x=%02x/%02x", i, a, b);
        }
    }
    for (i = 0; i < 0x27; i++) {               /* (the CRTC through io+54h/55h against the CRTC's own ports) */
        sys_outb((uint16_t)(io + 0x54), (uint8_t)i);
        a = sys_inb((uint16_t)(io + 0x55));
        b = cr_read((uint8_t)i);
        if (a != b && i != 0x1B && i != 0x1C && i != 0x1D) {   /* (the counters move between the two reads) */
            crbad++;
            if (dlen < 120)
                dlen += sprintf(diffs + dlen, " CR%02x=%02x/%02x", i, a, b);
        }
    }
    sys_outb((uint16_t)(io + 0x54), 0x80);
    a = sys_inb((uint16_t)(io + 0x55));
    hx_log("SISPROBE-BAR2 io %04x: SR05 there; SR00-3F by io+44h/45h: %u differ from 3C4/3C5; CR00-26 by io+54h/55h: "
           "%u differ (counters 1B-1D not compared); CR80 there %02x", io, bad, crbad, a);
    hx_log("SISPROBE-BAR2 MISC by io+4Ch %02x (3CC %02x); status by io+5Ah %02x (by %03x %02x); differences:%s",
           sys_inb((uint16_t)(io + 0x4C)), sys_inb(0x3CC), sys_inb((uint16_t)(io + 0x5A)), crtc + 6,
           sys_inb((uint16_t)(crtc + 6)), dlen ? diffs : " none");
}

/* X.Org's clock formula for the old chips (sis_dac.c's SiSMclk; sis_vga.c's VCLK the same way): 14.318 MHz x (num + 1)
 * x (D7 ? 2 : 1) / (den + 1) / post, post = D[6:5] + 1, or 6 and 8 for D[6:5] = 2, 3 when the SR13 bit is set. */
static unsigned long clock_khz(uint8_t num, uint8_t den, int big_post)
{
    const unsigned p = (den >> 5) & 3;
    unsigned long k = 14318ul * ((num & 0x7Fu) + 1u) * ((num & 0x80) ? 2u : 1u) / ((den & 0x1Fu) + 1u);
    if (!big_post)
        return k / (p + 1u);
    return p == 2 ? k / 6u : p == 3 ? k / 8u : 0;   /* (0: a reserved code) */
}

static void decode_lines(uint8_t rev, uint32_t bar0, uint32_t pin_line)
{
    static const unsigned ram_mb[8] = { 1, 2, 4, 0, 0, 2, 4, 8 }, bus_bits[8] = { 32, 64, 64, 0, 0, 32, 32, 64 };
    static const char *const ds_cfg[4] = { "1 MB, 1 bank", "2 MB, 2 banks", "4 MB, 2 or 4 banks", "1 MB, 2 banks" };
    static const char *const x_dram[4] = { "SGRAM", "fast page", "2-cycle EDO", "SDRAM/SGRAM" };
    static const char *const lwidth[4] = { "1024 B", "2048 B", "4096 B", "invalid" };
    static const char *const mmio_at[4] = { "off", "A0000", "B0000", "BAR1" };
    static const unsigned split2d[4] = { 32, 16, 8, 4 };
    const unsigned cfg = ((sr[0x0C] & 0x10u) >> 2) | ((sr[0x0C] & 0x06u) >> 1);
    const uint32_t lfb = ((uint32_t)(sr[0x21] & 0x1F) << 27) | ((uint32_t)sr[0x20] << 19);
    const unsigned pitch8 = cr[0x13] | ((unsigned)(sr[0x0A] >> 4) << 8);
    const unsigned long start = cr[0x0D] | ((unsigned long)cr[0x0C] << 8) | ((unsigned long)(sr[0x27] & 0x0F) << 16);
    char lsize[24];

    hx_log("SISPROBE-ID rev=%02x (%s) X.Org: TV-out %s, A6326REVAB %s", rev, rev_name(rev),
           (rev == 0x0A || rev == 0x0B) ? "no" : "yes", ((rev & 0x0F) == 0x0A || (rev & 0x0F) == 0x0B) ? "yes" : "no");
    hx_log("SISPROBE-MEM sr0c=%02x X's size %u MB on %u bits (code %u = D4<<2 | D[2:1]); data sheet D[2:1]=%u (%s), "
           "D4=%u (reserved there); 32-bit gfx access=%u read-ahead=%u", sr[0x0C], ram_mb[cfg], bus_bits[cfg], cfg,
           (sr[0x0C] >> 1) & 3, ds_cfg[(sr[0x0C] >> 1) & 3], (sr[0x0C] >> 4) & 1, sr[0x0C] >> 7, (sr[0x0C] >> 5) & 1);
    hx_log("SISPROBE-MEM sr0e=%02x X's DRAM type %s (D[1:0]), speed code %u (D[7:5]); sr23=%02x EDO=%u; sr33=%02x "
           "SGRAM timing=%u SGRAM latency %u, 1-cycle EDO=%u; sr2d=%02x page size code %u", sr[0x0E],
           x_dram[sr[0x0E] & 3], sr[0x0E] >> 5, sr[0x23], (sr[0x23] >> 5) & 1, sr[0x33], sr[0x33] & 1,
           (sr[0x33] & 4) ? 2u : 3u, (sr[0x33] >> 3) & 1, sr[0x2D], sr[0x2D] & 0x0F);
    hx_log("SISPROBE-CLK mclk %lu kHz (sr28=%02x sr29=%02x, SR13 D7=%u as X.Org); vclk registers bank %u (SR38[1:0]: "
           "0 internal, 1 25 MHz, 2 28 MHz) %lu kHz (sr2a=%02x sr2b=%02x, SR13 D6=%u); sr13=%02x MISC[3:2]=%u "
           "(0 25 MHz, 1 28 MHz, 3 internal); sr07=%02x high-speed DAC=%u",
           clock_khz(sr[0x28], sr[0x29], sr[0x13] >> 7), sr[0x28], sr[0x29], sr[0x13] >> 7, sr[0x38] & 3,
           clock_khz(sr[0x2A], sr[0x2B], (sr[0x13] >> 6) & 1), sr[0x2A], sr[0x2B], (sr[0x13] >> 6) & 1, sr[0x13],
           (misc >> 2) & 3, sr[0x07], (sr[0x07] >> 1) & 1);
    hx_log("SISPROBE-WIN sr06=%02x linear=%u cursor=%u interlace=%u 24bit=%u 16bit=%u 15bit=%u enhanced gfx=%u "
           "text=%u; sr0b=%02x mmio=%s bgr=%u dual-segment=%u io-gating=%u cpu-blt=%u; sr33 D5 relocated-io-off=%u "
           "D4 vga-io-off=%u", sr[0x06], sr[0x06] >> 7, (sr[0x06] >> 6) & 1, (sr[0x06] >> 5) & 1, (sr[0x06] >> 4) & 1,
           (sr[0x06] >> 3) & 1, (sr[0x06] >> 2) & 1, (sr[0x06] >> 1) & 1, sr[0x06] & 1, sr[0x0B],
           mmio_at[(sr[0x0B] >> 5) & 3], sr[0x0B] >> 7, (sr[0x0B] >> 3) & 1, (sr[0x0B] >> 2) & 1, sr[0x0B] & 1,
           (sr[0x33] >> 5) & 1, (sr[0x33] >> 4) & 1);
    if (sr[0x21] & 0x80)
        sprintf(lsize, "8 MB (D7, X.Org's)");
    else
        sprintf(lsize, "%u KB", 512u << ((sr[0x21] >> 5) & 3));
    hx_log("SISPROBE-LFB sr20=%02x sr21=%02x base %08lx size %s D[6:5]=%u D7=%u; BAR0 %08lx: %s", sr[0x20], sr[0x21],
           (unsigned long)lfb, lsize, (sr[0x21] >> 5) & 3, sr[0x21] >> 7, (unsigned long)bar0,
           lfb == (bar0 & 0xFFFFFFF0u) ? "the same" : "different");
    hx_log("SISPROBE-QUEUE sr27=%02x turbo queue=%u engine registers=%u logical width %s start[19:16]=%x; sr2c=%02x "
           "base %lu KB (D[6:0] x 32 KB) D7=%u", sr[0x27], sr[0x27] >> 7, (sr[0x27] >> 6) & 1,
           lwidth[(sr[0x27] >> 4) & 3], sr[0x27] & 0x0F, sr[0x2C], (unsigned long)(sr[0x2C] & 0x7F) * 32ul,
           sr[0x2C] >> 7);
    hx_log("SISPROBE-QUEUE sr3c=%02x split 2D %u KB / 3D %u KB, PCI-66=%u; sr34=%02x low threshold=%u; sr3a=%02x "
           "(MPEG queue); sr3d=%02x (D7=%u: X.Org clears it, \"queue is 30K\") sr3e=%02x (D1=%u: X.Org's Windows copy) "
           "sr3f=%02x", sr[0x3C], split2d[sr[0x3C] & 3], 32u - split2d[sr[0x3C] & 3], (sr[0x3C] >> 2) & 1, sr[0x34],
           sr[0x34] & 1, sr[0x3A], sr[0x3D], sr[0x3D] >> 7, sr[0x3E], (sr[0x3E] >> 1) & 1, sr[0x3F]);
    hx_log("SISPROBE-3DEN sr39=%02x 3D enable (D2)=%u MPEG-2 (D0)=%u IDCT software (D1)=%u", sr[0x39],
           (sr[0x39] >> 2) & 1, sr[0x39] & 1, (sr[0x39] >> 1) & 1);
    hx_log("SISPROBE-STRAP sr0d=%02x rom64k=%u extclk=%u agp2x=%u agp=%u pal=%u vga-off=%u port46e8=%u; sr0e=%02x "
           "vmi-off=%u inta=%u rom-decode-off=%u; PCI interrupt pin %lu line %lu", sr[0x0D], sr[0x0D] >> 7,
           (sr[0x0D] >> 6) & 1, (sr[0x0D] >> 5) & 1, (sr[0x0D] >> 4) & 1, (sr[0x0D] >> 2) & 1, (sr[0x0D] >> 1) & 1,
           sr[0x0D] & 1, sr[0x0E], (sr[0x0E] >> 4) & 1, (sr[0x0E] >> 3) & 1, (sr[0x0E] >> 2) & 1,
           (unsigned long)((pin_line >> 8) & 0xFF), (unsigned long)(pin_line & 0xFF));
    hx_log("SISPROBE-CURSOR on (SR06 D6)=%u sr38=%02x address bits 21:18 = %x (%06lx) line compare off=%u; sr1e=%02x "
           "pattern %x; x %u y %u; colour 0 %02x %02x %02x colour 1 %02x %02x %02x", (sr[0x06] >> 6) & 1, sr[0x38],
           sr[0x38] >> 4, (unsigned long)(sr[0x38] >> 4) << 18, (sr[0x38] >> 2) & 1, sr[0x1E], sr[0x1E] >> 4,
           sr[0x1A] | ((sr[0x1B] & 7u) << 8), sr[0x1D] | ((sr[0x1E] & 7u) << 8), sr[0x14], sr[0x15], sr[0x16], sr[0x17],
           sr[0x18], sr[0x19]);
    hx_log("SISPROBE-DISP pitch cr13=%02x SR0A[7:4]=%x: %u x 8 = %u bytes; start cr0c=%02x cr0d=%02x SR27[3:0]=%x: %lu "
           "dwords = %lu bytes; fast flip SR2F D4=%u sr30-32=%02x %02x %02x", cr[0x13], sr[0x0A] >> 4, pitch8,
           pitch8 * 8u, cr[0x0C], cr[0x0D], sr[0x27] & 0x0F, start, start * 4ul, (sr[0x2F] >> 4) & 1, sr[0x30],
           sr[0x31], sr[0x32]);
}

/* The MMIO window at BAR1, as the BIOS left it: reads only. */
static void mmio_lines(uint32_t bar1, int no3d)
{
    static const struct { uint32_t from, to; const char *what; } r3d[] = {
        { 0x8800, 0x8860, "vertices a, b, c (FS Z X Y ARGB U V W)" },
        { 0x89F8, 0x89FC, "TPRIMSET" },
        { 0x8A00, 0x8AD4, "state 8A00-8A90, palette 8A94-8AD3" },
        { 0x8B00, 0x8B80, "stipple" },
    };
    const unsigned sel = (sr[0x0B] >> 5) & 3;
    volatile uint8_t *mm;
    char line[200];
    uint32_t off, t;
    unsigned i;
    int len;
    if (sel != 3) {
        hx_log("SISPROBE-MMIO not at BAR1: SR0B D[6:5] = %u (0 off, 1 A0000, 2 B0000, 3 BAR1) as found; not switched "
               "on here, no MMIO read", sel);
        return;
    }
    if ((bar1 & 1) || !(bar1 & 0xFFFFFFF0u)) {
        hx_log("SISPROBE-MMIO BAR1 %08lx: not a memory BAR; no MMIO read", (unsigned long)bar1);
        return;
    }
    mm = (volatile uint8_t *)sys_map_phys(bar1 & 0xFFFFFFF0u, MMIO_BYTES);
    if (!mm) {
        hx_log("SISPROBE-MMIO BAR1 %08lx not mapped", (unsigned long)bar1);
        return;
    }
    hx_log("SISPROBE-MMIO BAR1 %08lx mapped (SR27 D6 engine registers=%u, SR39 D2 3D=%u); 2D 8280-832B next",
           (unsigned long)bar1, (sr[0x27] >> 6) & 1, (sr[0x39] >> 2) & 1);
    for (off = 0x8280; off < 0x832C; off += 32) {
        len = sprintf(line, "SISPROBE-2D %04lx:", (unsigned long)off);
        for (i = 0; i < 8 && off + 4 * i < 0x832C; i++)
            len += sprintf(line + len, " %08lx", (unsigned long)*(volatile uint32_t *)(mm + off + 4 * i));
        hx_log("%s", line);
    }
    {
        /* (X.Org's reads: the queue status word at 82A8, the command word at 82AA: command 1's D7 = bit 15 the
         * hardware queue empty, D6 = bit 14 busy) */
        const unsigned q = *(volatile uint16_t *)(mm + 0x82A8), c = *(volatile uint16_t *)(mm + 0x82AA);
        hx_log("SISPROBE-2D queue status (82A8) %04x command (82AA) %04x: busy=%u queue empty=%u", q, c, (c >> 14) & 1,
               (c >> 15) & 1);
    }
    if (no3d) {
        hx_log("SISPROBE-MMIO no3d: the 3D registers (8800-8B7F) not read");
        sys_unmap_phys(mm, MMIO_BYTES);
        return;
    }
    hx_log("SISPROBE-MMIO 3D next: TSTATUS (89FC), then 8800-885F, 89F8, 8A00-8AD3, 8B00-8B7F (reserved stretches "
           "8860-89F7 and 8AD4-8AFF not read)");
    t = *(volatile uint32_t *)(mm + 0x89FC);
    hx_log("SISPROBE-3D tstatus=%08lx free queue %lu x 8 bytes, idle and queue empty (D1)=%lu, idle (D0)=%lu, "
           "D[31:28]=%lx", (unsigned long)t, (unsigned long)((t >> 16) & 0xFFF), (unsigned long)((t >> 1) & 1),
           (unsigned long)(t & 1), (unsigned long)(t >> 28));
    for (i = 0; i < sizeof r3d / sizeof r3d[0]; i++) {
        for (off = r3d[i].from; off < r3d[i].to; off += 32) {
            unsigned k;
            len = sprintf(line, "SISPROBE-3D %04lx:", (unsigned long)off);
            for (k = 0; k < 8 && off + 4 * k < r3d[i].to; k++)
                len += sprintf(line + len, " %08lx", (unsigned long)*(volatile uint32_t *)(mm + off + 4 * k));
            if (off == r3d[i].from)
                sprintf(line + len, " (%s)", r3d[i].what);
            hx_log("%s", line);
        }
    }
    sys_unmap_phys(mm, MMIO_BYTES);
}

int main(int argc, char **argv)
{
    static char logenv[160];
    int bus, dev, found = 0, bx = 0, dx = 0, i, n = 0, no3d = 0, file = 0, moved = 0, wrapped = 0, nlfb = 0, real;
    uint16_t list[200], vbe_now = 0xFFFF;
    uint32_t cfg[16], cmd, bar0, bar1, bar2, lfbs[8], vbe_total_kb = 0;
    uint8_t rev, sr05_raw, cr80_raw, cr80_pre, sr05_on, cr80_on, sr05_back, cr80_back, cr80_post, idx_sr, idx_cr;
    unsigned now_bpl = 0, scan_v[16], scan_h[16], scan_r[16];
    uint32_t scan_t[16], t0;
    sys_rmregs r;
    char path[128], oem[64], vend[64], prod[64], prev[64];

    for (i = 1; i < argc; i++)
        if (!strcmp(argv[i], "no3d"))
            no3d = 1;
    /* The text file: the shim's HX_LOGFILE, unless the caller set one */
    if (!getenv("HX_LOGFILE") || !*getenv("HX_LOGFILE")) {
        const char *out = getenv("HX_OUT") && *getenv("HX_OUT") ? getenv("HX_OUT") : "C:\\OUT";
        FILE *f;
        snprintf(path, sizeof path, "%s\\SISPROBE.TXT", out);
        f = fopen(path, "a");
        if (f) {
            fclose(f);
            snprintf(logenv, sizeof logenv, "HX_LOGFILE=%s", path);
            putenv(logenv);
            file = 1;
        }
    } else {
        snprintf(path, sizeof path, "%s", getenv("HX_LOGFILE"));
        file = 2;
    }
    hx_init(1, argv, "sisprobe");               /* (its own arguments only) */
    hx_log(file == 1 ? "SISPROBE-FILE lines appended to %s" : file == 2 ? "SISPROBE-FILE HX_LOGFILE=%s (the caller's)"
                     : "SISPROBE-FILE cannot open %s: COM1 and the screen only", path);

    /* PCI: the 1039:6326, its configuration 00h-3Fh as read (nothing written) */
    for (bus = 0; bus < 8 && !found; bus++)       /* (an AGP card sits behind the AGP bridge, bus 1) */
        for (dev = 0; dev < 32 && !found; dev++)
            if (mga_pci_read32(bus, dev, 0, 0) == ((uint32_t)SIS_6326 << 16 | SIS_VENDOR))
                found = 1, bx = bus, dx = dev;
    hx_test("pci", found, found ? "SiS 6326 (1039:6326) at %d:%d" : "no SiS 6326 on PCI", bx, dx);
    if (!found)
        hx_done(1);
    for (i = 0; i < 16; i++)
        cfg[i] = mga_pci_read32(bx, dx, 0, 4 * i);
    cmd = cfg[1], bar0 = cfg[4], bar1 = cfg[5], bar2 = cfg[6];
    rev = (uint8_t)(cfg[2] & 0xFF);
    hx_log("SISPROBE-PCI bus=%d dev=%d id=1039:6326 rev=%02x (%s) class=%06lx cmd=%04lx status=%04lx bar0=%08lx "
           "bar1=%08lx bar2=%08lx subsys=%08lx rom=%08lx pin=%lu line=%lu", bx, dx, rev, rev_name(rev),
           (unsigned long)(cfg[2] >> 8), (unsigned long)(cmd & 0xFFFF), (unsigned long)(cmd >> 16), (unsigned long)bar0,
           (unsigned long)bar1, (unsigned long)bar2, (unsigned long)cfg[11], (unsigned long)cfg[12],
           (unsigned long)((cfg[15] >> 8) & 0xFF), (unsigned long)(cfg[15] & 0xFF));
    for (i = 0; i < 16; i += 8)
        hx_log("SISPROBE-CFG %02x: %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx", 4 * i, (unsigned long)cfg[i],
               (unsigned long)cfg[i + 1], (unsigned long)cfg[i + 2], (unsigned long)cfg[i + 3],
               (unsigned long)cfg[i + 4], (unsigned long)cfg[i + 5], (unsigned long)cfg[i + 6],
               (unsigned long)cfg[i + 7]);
    if (cmd & (1u << 20)) {                     /* (a capability list: AGP's, on an AGP part) */
        uint32_t p = cfg[13] & 0xFC;
        int guard = 0;
        while (p && guard++ < 16) {
            const uint32_t h = mga_pci_read32(bx, dx, 0, (int)p);
            if ((h & 0xFF) == 0x02)
                hx_log("SISPROBE-CAP %02lx AGP %lu.%lu status=%08lx command=%08lx", (unsigned long)p,
                       (unsigned long)((h >> 20) & 0xF), (unsigned long)((h >> 16) & 0xF),
                       (unsigned long)mga_pci_read32(bx, dx, 0, (int)p + 4),
                       (unsigned long)mga_pci_read32(bx, dx, 0, (int)p + 8));
            else
                hx_log("SISPROBE-CAP %02lx id=%02lx", (unsigned long)p, (unsigned long)(h & 0xFF));
            p = (h >> 8) & 0xFC;
        }
    } else
        hx_log("SISPROBE-CAP none (status bit 4 clear; config 34h = %08lx)", (unsigned long)cfg[13]);
    {
        const uint32_t b = bar0 & 0xFFFFFFF0u;
        hx_log("SISPROBE-PCI bar0 %08lx aligned to %lu KB (a BAR's size is at most its alignment; not sized here)",
               (unsigned long)b, b ? (unsigned long)((b & (0u - b)) >> 10) : 0ul);
    }
    bios_line();
    take(bar0, bar1);

    /* The mode in force (the BIOS data area's mode byte, VBE 4F03) and, for a VBE mode, its bytes per line */
    vbuf = (uint8_t *)sys_dos_alloc(1024, &vseg);
    if (!vbuf)
        hx_done(1);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F03;
    if (vbe(&r) == 0)
        vbe_now = (uint16_t)(r.ebx & 0xFFFF);
    if (vbe_now != 0xFFFF && (vbe_now & 0x3FFF) >= 0x100
        && vbe_mode_info((uint16_t)(vbe_now & 0x3FFF), vbuf + 512) == 0)
        now_bpl = w16(vbuf + 512 + 0x10);
    hx_log("SISPROBE-NOW bios mode %02x, VBE mode %04x%s, bytes per line %u",
           *(volatile uint8_t *)sys_real_ptr(0x40, 0x49), vbe_now, vbe_now == 0xFFFF ? " (4F03 failed)" : "", now_bpl);

    /* The registers: the CRTC's ports by MISC bit 0; both index ports kept; the locks raw, then unlocked */
    misc = sys_inb(0x3CC);
    crtc = (misc & 1) ? 0x3D4 : 0x3B4;
    idx_sr = sys_inb(0x3C4);
    idx_cr = sys_inb(crtc);
    cr80_pre = cr_read(0x80);                   /* (CR80 with SR05 as found: X.Org reads it only after SR05's unlock) */
    sr05_raw = sr_read(0x05);
    if (sr05_raw != 0xA1)
        sr_write(0x05, 0x86);
    sr05_on = sr_read(0x05);
    cr80_raw = cr_read(0x80);
    if (cr80_raw != 0xA1)
        cr_write(0x80, 0x86);
    cr80_on = cr_read(0x80);
    hx_test("unlock", sr05_on == 0xA1 && cr80_on == 0xA1,
            "SR05 %02x -> %02x, CR80 %02x -> %02x (A1 unlocked, 21 locked; CR80 before SR05's unlock %02x)", sr05_raw,
            sr05_on, cr80_raw, cr80_on, cr80_pre);
    for (i = 0; i < 64; i++)
        sr[i] = sr_read((uint8_t)i);
    for (i = 0; i < 0x27; i++)
        cr[i] = cr_read((uint8_t)i);
    for (i = 0; i < 64; i++)
        crx[i] = cr_read((uint8_t)(0x80 + i));
    is0 = sys_inb(0x3C2);
    is1 = sys_inb((uint16_t)(crtc + 6));
    hx_log("SISPROBE-VGA misc (3CC)=%02x input status 0 (3C2)=%02x input status 1 (%03x)=%02x crtc=%03x index as "
           "found: 3C4=%02x %03x=%02x", misc, is0, crtc + 6, is1, crtc, idx_sr, crtc, idx_cr);
    dump8("SR", 0x00, sr, 32);
    dump8("SR", 0x20, sr + 32, 32);
    dump8("CR", 0x00, cr, 0x27);
    dump8("CRX", 0x80, crx, 32);
    dump8("CRX", 0xA0, crx + 32, 32);
    /* A virtual VGA's registers (GLOS's NDOS machine for an unmarked program: SR05 doesn't open, SR0C reads 0) say
     * nothing of the card: said plainly, the locks put back, no decoding */
    real = sr05_on == 0xA1 && sr[0x0C] != 0;
    hx_test("regs", real, real ? "the card's own registers (SR05 %02x after the unlock, SR0C %02x)"
            : "SR05 %02x after the unlock (A1 on the card) and SR0C %02x: a virtual VGA's registers, not the card's "
              "(under GLOS a program without its window mark runs in a machine whose VGA ports are virtual)",
            sr05_on, sr[0x0C]);

    /* The scanline counter: CR20's read latches it, then CR1B (horizontal 7:0), CR1C (vertical 7:0), CR1D (D4
     * horizontal bit 8, D[2:0] vertical 10:8); 16 samples ~1.3 ms apart, with 3DA's retrace bit */
    t0 = sys_time_us();
    for (i = 0; real && i < 16; i++) {
        uint8_t d;
        (void)cr_read(0x20);
        scan_h[i] = cr_read(0x1B);
        scan_v[i] = cr_read(0x1C);
        d = cr_read(0x1D);
        scan_h[i] |= (unsigned)(d & 0x10) << 4;
        scan_v[i] |= (unsigned)(d & 7) << 8;
        scan_r[i] = (sys_inb((uint16_t)(crtc + 6)) >> 3) & 1;
        scan_t[i] = sys_time_us() - t0;
        if (i && scan_v[i] != scan_v[0])
            moved = 1;
        if (i && scan_v[i] < scan_v[i - 1])
            wrapped = 1;
        sys_delay_us(1300);
    }
    for (i = 0; real && i < 16; i += 8) {
        char line[260];
        int k, len = sprintf(line, "SISPROBE-SCAN v/h/retrace@us:");
        for (k = i; k < i + 8; k++)
            len += sprintf(line + len, " %u/%u/%u@%lu", scan_v[k], scan_h[k], scan_r[k], (unsigned long)scan_t[k]);
        hx_log("%s", line);
    }
    if (real) {
        hx_test("scanline", moved, "vertical counter %s, %s", moved ? "moving" : "not moving",
                wrapped ? "wrapped" : "no wrap seen");
        bar2_lines(bx, dx, cmd, bar2);
    }

    /* The locks put back (X.Org's sisRestoreExtRegisterLock: 86h if it read A1h, else 00h; a write only where this
     * program unlocked), CR80 first while SR05 is still open, each read back; then both index ports */
    if (cr80_raw != 0xA1)
        cr_write(0x80, 0x00);
    cr80_back = cr_read(0x80);
    if (sr05_raw != 0xA1)
        sr_write(0x05, 0x00);
    sr05_back = sr_read(0x05);
    cr80_post = cr_read(0x80);
    sys_outb(0x3C4, idx_sr);
    sys_outb(crtc, idx_cr);
    hx_test("restore", sr05_back == sr05_raw && cr80_back == cr80_raw && cr80_post == cr80_pre,
            "SR05 %02x CR80 %02x (%02x with SR05 closed) as found %02x %02x (%02x); index ports back to %02x %02x",
            sr05_back, cr80_back, cr80_post, sr05_raw, cr80_raw, cr80_pre, idx_sr, idx_cr);
    if (!real) {
        release();
        hx_done(1);
    }

    decode_lines(rev, bar0, cfg[15]);
    if (now_bpl)
        hx_log("SISPROBE-DISP VBE mode %03x's bytes per line %u: CR13|SR0A x 8 = %u (%s)", vbe_now & 0x3FFF, now_bpl,
               (cr[0x13] | ((unsigned)(sr[0x0A] >> 4) << 8)) * 8u,
               (cr[0x13] | ((unsigned)(sr[0x0A] >> 4) << 8)) * 8u == now_bpl ? "the same" : "different");

    /* VBE: the controller's information, then every mode */
    memset(vbuf, 0, 512);
    memcpy(vbuf, "VBE2", 4);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F00, r.es = vseg, r.edi = 0;
    if (vbe(&r) < 0 || memcmp(vbuf, "VESA", 4) != 0) {
        hx_test("vbe", 0, "no VBE BIOS (AX=%04lx)", (unsigned long)(r.eax & 0xFFFF));
    } else {
        const unsigned ver = w16(vbuf + 4);
        const uint16_t *ml = (const uint16_t *)sys_real_ptr((uint16_t)w16(vbuf + 16), (uint16_t)w16(vbuf + 14));
        for (n = 0; ml && n < 200 && ml[n] != 0xFFFF; n++)
            list[n] = ml[n];
        vbe_total_kb = w16(vbuf + 18) * 64u;
        hx_log("SISPROBE-VBE ver=%x.%x total=%lu KB caps=%08lx modes=%d oem software rev %x.%x", ver >> 8, ver & 0xFF,
               (unsigned long)vbe_total_kb, (unsigned long)w32(vbuf + 10), n, vbuf[21], vbuf[20]);
        hx_log("SISPROBE-VBEOEM oem=\"%s\" vendor=\"%s\"", far_str(vbuf + 6, oem, sizeof oem),
               ver >= 0x200 ? far_str(vbuf + 22, vend, sizeof vend) : "");
        hx_log("SISPROBE-VBEOEM product=\"%s\" revision=\"%s\"",
               ver >= 0x200 ? far_str(vbuf + 26, prod, sizeof prod) : "",
               ver >= 0x200 ? far_str(vbuf + 30, prev, sizeof prev) : "");
        hx_test("vbe", 1, "VBE %x.%x, %lu KB, %d modes", ver >> 8, ver & 0xFF, (unsigned long)vbe_total_kb, n);
    }
    for (i = 0; i < n; i++) {
        uint8_t *mi = vbuf + 512;
        uint32_t lfb;
        int k;
        if (vbe_mode_info(list[i], mi) < 0) {
            hx_log("SISPROBE-MODE m=%03x 4F01 failed", list[i]);
            continue;
        }
        lfb = w32(mi + 0x28);
        hx_log("SISPROBE-MODE m=%03x %ux%ux%u model=%u attr=%04x pitch=%u lfb=%08lx rgb=%u:%u:%u@%u/%u/%u rsvd=%u@%u "
               "pages=%u", list[i], w16(mi + 0x12), w16(mi + 0x14), mi[0x19], mi[0x1B], w16(mi), w16(mi + 0x10),
               (unsigned long)lfb, mi[0x1F], mi[0x21], mi[0x23], mi[0x20], mi[0x22], mi[0x24], mi[0x25], mi[0x26],
               mi[0x1D]);
        for (k = 0; k < nlfb && lfbs[k] != lfb; k++)
            ;
        if (k == nlfb && nlfb < 8 && lfb)
            lfbs[nlfb++] = lfb;
    }

    /* §11's 8 MB questions in one line */
    {
        char lf[100];
        int k, len = 0;
        lf[0] = 0;
        for (k = 0; k < nlfb; k++)
            len += sprintf(lf + len, "%s%08lx", k ? "," : "", (unsigned long)lfbs[k]);
        hx_log("SISPROBE-8MB rev=%02x sr0c=%02x (X.Org's 8 MB, & 16h = 16h: %s) sr21=%02x (D7 %u) sr2c=%02x sr38=%02x "
               "sr3d-3f=%02x %02x %02x; VBE %lu KB; bar0 %08lx; PhysBasePtr %s", rev, sr[0x0C],
               (sr[0x0C] & 0x16) == 0x16 ? "yes" : "no", sr[0x21], sr[0x21] >> 7, sr[0x2C], sr[0x38], sr[0x3D],
               sr[0x3E], sr[0x3F], (unsigned long)vbe_total_kb, (unsigned long)(bar0 & 0xFFFFFFF0u),
               nlfb ? lf : "none");
    }

    /* Last: the MMIO window, read only, if the BIOS left it at BAR1 */
    mmio_lines(bar1, no3d);
    release();
    hx_done(0);
}
