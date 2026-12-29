/* chip.c - the SiS 6326: finding it on PCI, its two windows, the extension registers open for the session, modes
 * through the BIOS's VBE with the layer's registers after them, the display start and pitch, the 8 MB window
 * (docs/sis.md, SI1). Facts from xf86-video-sis 0.12.0 (sis_vga.c's SISInit for the old series: SR0B, SR20/21,
 * SR27; sis_setup.c's memory size; sis_driver.c's AdjustFrame and the lock's restore), MIT; register meanings from
 * SiS's data sheet (a private reference); see ~/bench-archive/sis6326-src/notes/sis6326.md §2, §3 and §11. */
#include "sis/sis6326.h"
#include "sis/regs_sis6326.h"
#include "mga/sys.h"
#include <stdarg.h>
#include <string.h>

sis_chip sis;
int sis_tq_wanted = 1;
int sis_modes_24;
sis_engine_state sis_stuck_state;
int sis_found_3d_on;
uint8_t sis_mode_sr21;
uint8_t sis_found_sr[64];
int sis_restore_by_glos;
int sis_restore_ok;
char sis_restore_why[160];

static int kept;                    /* the found registers read (sis_map), to be put back (sis_unmap) */
static int sr07_before_text = -1;   /* SR07 as read back just before the text mode's set (sis_text_mode), or -1 */
static int fast_on;                 /* SR2F D4 set by sis_set_start_fast */

/* The registers the layer may change, put back at sis_unmap in this order (the queue and the engine first, SR32
 * after SR30/31 since it latches them) */
static const uint8_t restore_list[] = {
    0x07,                                   /* (SR07 D2: the DAC's palette for direct colour, sis_gamma_ramp) */
    SIS_SR_ENGINE, SIS_SR_TQ_BASE, SIS_SR_TQ_SPLIT, SIS_SR_TQ_SIZE, SIS_SR_TQ_THRESH, SIS_SR_MISC1, SIS_SR_LFB_BASE, SIS_SR_LFB_CTRL,
    SIS_SR_GFX_MODE, SIS_SR_CRT_OVERFLOW, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F,
    SIS_SR_MISC7, SIS_SR_FB_SIZE, SIS_SR_FLIP_LO, SIS_SR_FLIP_MID, SIS_SR_FLIP_HI, SIS_SR_3D
};

uint8_t sis_sr_read(uint8_t index) { sys_outb(0x3C4, index); return sys_inb(0x3C5); }
void sis_sr_write(uint8_t index, uint8_t value) { sys_outb(0x3C4, index); sys_outb(0x3C5, value); }
uint8_t sis_cr_read(uint8_t index) { sys_outb(0x3D4, index); return sys_inb(0x3D5); }
void sis_cr_write(uint8_t index, uint8_t value) { sys_outb(0x3D4, index); sys_outb(0x3D5, value); }

uint32_t sis_pci_read32(int bus, int dev, int fn, int reg)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | ((uint32_t)fn << 8) |
                    (uint32_t)(reg & 0xFC));
    return sys_inl(0xCFC);
}

void sis_pci_write32(int bus, int dev, int fn, int reg, uint32_t v)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | ((uint32_t)fn << 8) |
                    (uint32_t)(reg & 0xFC));
    sys_outl(0xCFC, v);
}

/* SR05 = 86h opens the extension registers (A1h read back); the BIOS's mode sets may close them again */
static void unlock(void) { sis_sr_write(SIS_SR_LOCK, 0x86); }

/* The few messages the layer writes, without the C library's formatter (Glide's Open Watcom runtime links none):
 * %d, %s, and %0Nx / %0NX / %0Nlx (lower or upper case hex in N digits) */
static void say(char *out, int size, const char *f, ...)
{
    va_list ap;
    char *o = out, *const end = out + size - 1;
    if (size <= 0)
        return;
    va_start(ap, f);
    while (*f && o < end) {
        int width = 0, upper = 0;
        if (*f != '%') {
            *o++ = *f++;
            continue;
        }
        f++;
        while (*f >= '0' && *f <= '9')
            width = width * 10 + (*f++ - '0');
        if (*f == 'l')
            f++;
        if (*f == 's') {
            const char *t = va_arg(ap, const char *);
            while (*t && o < end)
                *o++ = *t++;
        } else if (*f == 'd') {
            int v = va_arg(ap, int);
            char d[12];
            int n = 0;
            unsigned u = v < 0 ? 0u - (unsigned)v : (unsigned)v;
            do d[n++] = (char)('0' + u % 10u); while ((u /= 10u) != 0 && n < 11);
            if (v < 0 && o < end)
                *o++ = '-';
            while (n && o < end)
                *o++ = d[--n];
        } else if (*f == 'x' || *f == 'X') {
            unsigned long v = va_arg(ap, unsigned long);
            int n = 8;
            upper = *f == 'X';
            while (n > 1 && !((v >> (4 * (n - 1))) & 15u) && n > width)
                n--;
            while (n && o < end) {
                const unsigned dgt = (unsigned)(v >> (4 * --n)) & 15u;
                *o++ = (char)(dgt < 10 ? '0' + dgt : (upper ? 'A' : 'a') + dgt - 10);
            }
        }
        if (*f)
            f++;
    }
    *o = 0;
    va_end(ap);
}

int sis_find(void)
{
    int bus, dev;
    for (bus = 0; bus < 8; bus++)
        for (dev = 0; dev < 32; dev++)
            if (sis_pci_read32(bus, dev, 0, 0x00) == (SIS6326_PCI_VENDOR | SIS6326_PCI_DEVICE << 16)) {
                memset(&sis, 0, sizeof sis);
                sis.bus = bus, sis.dev = dev;
                sis.device_id = SIS6326_PCI_DEVICE;
                sis.revision = (uint8_t)sis_pci_read32(bus, dev, 0, 0x08);
                sis.fb_phys = sis_pci_read32(bus, dev, 0, 0x10) & 0xFFFFFFF0u;
                sis.mmio_phys = sis_pci_read32(bus, dev, 0, 0x14) & 0xFFFFFFF0u;
                return 0;
            }
    return -1;
}

/* X.Org's table (sis_setup.c's sisOldSetup): code D4 << 2 | D[2:1] of SR0C gives {1, 2, 4, -, -, 2, 4, 8} MB */
static uint32_t vram_bytes(uint8_t sr0c)
{
    static const uint8_t mb[8] = { 1, 2, 4, 0, 0, 2, 4, 8 };
    const unsigned code = ((sr0c & 0x10u) >> 2) | ((sr0c & 0x06u) >> 1);
    return mb[code] ? (uint32_t)mb[code] << 20 : 4u << 20;
}

/* The card taken before any of its registers is read: BAR1 (the MMIO window, all 64 KB) and BAR0's first 64 KB
 * mapped. Under GLOS a program in a machine gets the card's own VGA ports with its first mapping of the card; until
 * then 3C4/3C5 are a virtual VGA's (the P3's GLQuake on 39eb33a: its probe read the sequencer before anything was
 * mapped, saw the virtual one, and DOS-GL drew in software). Kept until sis_unmap has put the registers back. */
#define TAKE_FB_BYTES 0x10000u
static volatile void *take_fb, *take_mmio;

int sis_take(void)
{
    if (take_fb && take_mmio)
        return 0;
    if (!sis.fb_phys || !sis.mmio_phys)
        return -1;
    if (!take_mmio)
        take_mmio = sys_map_phys(sis.mmio_phys, SIS6326_MMIO_BYTES);
    if (!take_fb)
        take_fb = sys_map_phys(sis.fb_phys, TAKE_FB_BYTES);
    if (!take_fb || !take_mmio) {
        sis_release();
        return -1;
    }
    return 0;
}

void sis_release(void)
{
    if (take_fb)
        sys_unmap_phys(take_fb, TAKE_FB_BYTES);
    if (take_mmio)
        sys_unmap_phys(take_mmio, SIS6326_MMIO_BYTES);
    take_fb = take_mmio = NULL;
}

/* Whether 3C4/3C5 reach the card's own sequencer: SR05 reads A1h after the unlock (86h) on the 6326, and SR0C (the
 * memory size and more; 56h on the P3's 8 MB card) isn't 0. A virtual VGA's give neither (GLOS API 2.22: an unmarked
 * DOS program runs in an NDOS machine whose VGA ports are virtual until it goes full-screen; the P3's SISTRI read
 * SR0C as 0 there, sized the card at 1 MB and "restored" the fakes). sis_virtual_why says what was read. */
char sis_virtual_why[128];

int sis_regs_real(void)
{
    const uint8_t lock = sis_sr_read(SIS_SR_LOCK);
    uint8_t open, sr0c;
    unlock();
    open = sis_sr_read(SIS_SR_LOCK);
    sr0c = sis_sr_read(SIS_SR_MISC2);
    if (!kept)
        sis_sr_write(SIS_SR_LOCK, lock == 0xA1 ? 0x86 : 0x00);
    if (open == 0xA1 && sr0c != 0) {
        sis_virtual_why[0] = 0;
        return 1;
    }
    say(sis_virtual_why, (int)sizeof sis_virtual_why, "SR05 %02x after the unlock (card: A1), SR0C %02x (card: not 0): "
        "a virtual VGA's, as in GLOS's machine for an unmarked program", (unsigned long)open, (unsigned long)sr0c);
    return 0;
}

/* The DAC's 24-bit palette for direct colour: on while SR07 D2 is clear (the data sheet; the P3's BIOS leaves it
 * clear, SR07 60h in text mode), its data then 8 bits through 3C8h/3C9h. A 5-bit component takes eight entries and a
 * 6-bit one four, each the ramp at the component widened to 8 bits by repeating its top bits: X.Org's loader's
 * layout for 15- and 16-bit modes (sis_dac.c, MIT), which holds whichever way the DAC widens a component. SR07 is
 * put back as found at sis_unmap. */
void sis_gamma_ramp(int bpp, const uint8_t ramp[256])
{
    int e;
    sis_sr_write(0x07, (uint8_t)(sis_sr_read(0x07) & ~0x04u));
    sys_outb(0x3C8, 0);
    for (e = 0; e < 256; e++) {
        const unsigned c5 = (unsigned)e >> 3, c6 = (unsigned)e >> 2;
        const uint8_t rb = ramp[(c5 << 3) | (c5 >> 2)];
        const uint8_t g = bpp == 16 ? ramp[(c6 << 2) | (c6 >> 4)] : rb;
        sys_outb(0x3C9, rb);
        sys_outb(0x3C9, g);
        sys_outb(0x3C9, rb);
    }
}

uint32_t sis_vram_size(void)
{
    uint8_t lock, sr0c;
    if (kept)
        return vram_bytes(sis_found_sr[SIS_SR_MISC2]);
    lock = sis_sr_read(SIS_SR_LOCK);
    unlock();
    sr0c = sis_sr_read(SIS_SR_MISC2);
    sis_sr_write(SIS_SR_LOCK, lock == 0xA1 ? 0x86 : 0x00);      /* (the lock as found, X.Org's way) */
    return vram_bytes(sr0c);
}

static int overlaps(uint32_t base, uint32_t limit, uint32_t lo, uint32_t hi)    /* [base, limit] and [lo, hi) */
{
    return base <= limit && base < hi && limit >= lo;
}

int sis_range_claimed(uint32_t lo, uint32_t hi, char *who, int who_bytes)
{
    int bus, dev, fn, i;
    for (bus = 0; bus < 8; bus++)
        for (dev = 0; dev < 32; dev++)
            for (fn = 0; fn < 8; fn++) {
                const uint32_t id = sis_pci_read32(bus, dev, fn, 0x00);
                uint32_t hdr, v;
                int type, nbar;
                if ((id & 0xFFFF) == 0xFFFF) {
                    if (fn == 0)
                        break;
                    continue;
                }
                hdr = sis_pci_read32(bus, dev, fn, 0x0C) >> 16;
                if (!(bus == sis.bus && dev == sis.dev)) {
                    type = (int)(hdr & 0x7F);
                    nbar = type == 0 ? 6 : type == 1 ? 2 : 0;
                    for (i = 0; i < nbar; i++) {
                        v = sis_pci_read32(bus, dev, fn, 0x10 + 4 * i);
                        if (v & 1)
                            continue;                           /* (I/O) */
                        if (((v >> 1) & 3) == 2) {              /* (64 bits: the upper half must be 0) */
                            const uint32_t up = sis_pci_read32(bus, dev, fn, 0x14 + 4 * i);
                            i++;
                            if (up)
                                continue;
                        }
                        v &= 0xFFFFFFF0u;
                        if (v && v >= lo && v < hi) {
                            say(who, who_bytes, "%d:%d.%d BAR%d %08lx", bus, dev, fn, i, (unsigned long)v);
                            return 1;
                        }
                    }
                    v = sis_pci_read32(bus, dev, fn, type == 1 ? 0x38 : 0x30);
                    if (type <= 1 && (v & 1) && (v & 0xFFFFF800u) >= lo && (v & 0xFFFFF800u) < hi) {
                        say(who, who_bytes, "%d:%d.%d ROM %08lx", bus, dev, fn, (unsigned long)v);
                        return 1;
                    }
                    if (type == 1) {                            /* a bridge's two memory windows */
                        for (i = 0; i < 2; i++) {
                            v = sis_pci_read32(bus, dev, fn, 0x20 + 4 * i);
                            if (overlaps((v & 0xFFF0u) << 16, (v & 0xFFF00000u) | 0xFFFFFu, lo, hi)) {
                                say(who, who_bytes, "%d:%d.%d bridge window %08lx", bus, dev, fn,
                                         (unsigned long)v);
                                return 1;
                            }
                        }
                    } else if (type == 2) {                     /* a CardBus bridge's */
                        for (i = 0; i < 2; i++) {
                            const uint32_t b = sis_pci_read32(bus, dev, fn, 0x1C + 8 * i),
                                           l = sis_pci_read32(bus, dev, fn, 0x20 + 8 * i) | 0xFFFu;
                            if (b && overlaps(b, l, lo, hi)) {
                                say(who, who_bytes, "%d:%d.%d CardBus window %08lx", bus, dev, fn,
                                         (unsigned long)b);
                                return 1;
                            }
                        }
                    }
                }
                if (fn == 0 && !(hdr & 0x80))
                    break;                                      /* (one function) */
            }
    return 0;
}

/* The MMIO window at BAR1 (X.Org: SR0B |= 60h) and the engine's registers (SR27 D6) with the logical width for a
 * pitch (SR27 D[5:4]: 1024, 2048 or 4096 bytes, else "invalid": X.Org's choice; clipping and lines need it, the
 * layer's blits don't) */
static void engine_regs_on(int pitch_bytes)
{
    const uint8_t lw = pitch_bytes == 1024 ? 0x00 : pitch_bytes == 2048 ? 0x10 : pitch_bytes == 4096 ? 0x20 : 0x30;
    sis_sr_write(SIS_SR_MISC1, (uint8_t)(sis_sr_read(SIS_SR_MISC1) | 0x60));
    sis_sr_write(SIS_SR_ENGINE, (uint8_t)((sis_sr_read(SIS_SR_ENGINE) & ~0x30) | 0x40 | lw));
}

/* What a program killed mid-run leaves in text mode (the P3, 380ea39: SR05 open, SR27 70h, SR2C 7Eh, SR39 D2;
 * the BIOS's 4F01 then called all 44 modes "not graphics + LFB", and every program after failed): in text mode
 * (the BIOS data area's mode 0-7) these are taken as the BIOS's own text mode has them, written so before any BIOS
 * call, and put back so at sis_unmap; sis_found_fixed says what changed. SR20/21 stay as found: the BIOS's own
 * VBE set leaves E0h/9Bh there and text mode works with them. */
char sis_found_fixed[128];

static void leftovers(void)
{
    static const struct { uint8_t reg, mask, want; } text[] = {
        { SIS_SR_ENGINE, 0xFF, 0x00 },      /* queue off, engine registers off, logical width 0, start 0 */
        { SIS_SR_TQ_BASE, 0xFF, 0x00 },
        { SIS_SR_TQ_SPLIT, 0x03, 0x00 },
        { SIS_SR_3D, 0x04, 0x00 },
        { SIS_SR_FB_SIZE, 0x10, 0x00 },     /* (the fast page flip) */
        { SIS_SR_MISC1, 0x61, 0x00 },       /* the MMIO window off, CPU-driven BitBlt off */
        { SIS_SR_GFX_MODE, 0xC0, 0x00 } };  /* the linear window and the hardware cursor off */
    const volatile uint8_t *bda = (const volatile uint8_t *)sys_real_ptr(0x40, 0x49);
    char *o = sis_found_fixed;
    unsigned i;
    *o = 0;
    if (!bda || *bda > 7)
        return;                             /* (a graphics mode: the state is someone's own) */
    if (sis_found_sr[SIS_SR_LOCK] == 0xA1) {
        say(o, (int)(sizeof sis_found_fixed - (size_t)(o - sis_found_fixed)), "SR05 open ");
        while (*o) o++;
        sis_found_sr[SIS_SR_LOCK] = 0x21;   /* (locked again at sis_unmap) */
    }
    for (i = 0; i < sizeof text / sizeof text[0]; i++) {
        const uint8_t r = text[i].reg, was = sis_found_sr[r], want = (uint8_t)((was & ~text[i].mask) | text[i].want);
        if (was == want)
            continue;
        say(o, (int)(sizeof sis_found_fixed - (size_t)(o - sis_found_fixed)), "SR%02X %02x->%02x ", (unsigned long)r,
            (unsigned long)was, (unsigned long)want);
        while (*o) o++;
        sis_found_sr[r] = want;
        sis_sr_write(r, want);
    }
    if (sis_found_3d_on && o - sis_found_fixed < (int)sizeof sis_found_fixed - 12) {
        say(o, (int)(sizeof sis_found_fixed - (size_t)(o - sis_found_fixed)), "SR39 D2 off ");
        sis_sr_write(SIS_SR_3D, sis_found_sr[SIS_SR_3D]);
    }
}

int sis_map(void)
{
    char who[64];
    int i;
    if (!sis.fb_phys || !sis.mmio_phys || sis_take() != 0)
        return -1;
    if (!kept && !sis_regs_real()) {
        sis_release();
        return -2;                          /* (not the card's registers: sis_virtual_why) */
    }
    if (!kept) {
        sis_found_sr[SIS_SR_LOCK] = sis_sr_read(SIS_SR_LOCK);
        unlock();
        for (i = 0; i < 64; i++)
            if (i != SIS_SR_LOCK)
                sis_found_sr[i] = sis_sr_read((uint8_t)i);
        /* (3D on as found: only a program that ended without turning it off leaves it so; put back off, so one
           such program's state doesn't pass from each program to the next) */
        sis_found_3d_on = (sis_found_sr[SIS_SR_3D] & 0x04) != 0;
        sis_found_sr[SIS_SR_3D] &= (uint8_t)~0x04;
        leftovers();
        kept = 1;
    } else
        unlock();
    sis.vram_bytes = vram_bytes(sis_found_sr[SIS_SR_MISC2]);
    sis.fb_bytes = sis.vram_bytes < SIS6326_LOW_BYTES ? sis.vram_bytes : SIS6326_LOW_BYTES;
    if (sis.vram_bytes > SIS6326_LOW_BYTES
        && !sis_range_claimed(sis.fb_phys + SIS6326_LOW_BYTES, sis.fb_phys + sis.vram_bytes, who, sizeof who))
        sis.fb_bytes = sis.vram_bytes;
    engine_regs_on(0);
    sis.mmio = (volatile uint8_t *)sys_map_phys(sis.mmio_phys, SIS6326_MMIO_BYTES);
    sis.fb = (volatile uint8_t *)sys_map_phys(sis.fb_phys, sis.fb_bytes);
    if (!sis.fb && sis.fb_bytes > SIS6326_LOW_BYTES) {          /* (a host that won't map 8 MB: the low 4 MB) */
        sis.fb_bytes = SIS6326_LOW_BYTES;
        sis.fb = (volatile uint8_t *)sys_map_phys(sis.fb_phys, sis.fb_bytes);
    }
    if (!sis.mmio || !sis.fb) {
        sis_unmap();
        return -1;
    }
    /* (the frame buffer write-combining where this program may set it, ring 0: plain DOS's CWSDPR0 or DOS/4GW; under
       GLOS, GLOS's own setting. SI6 checked the card with it: docs/sis.md, hal/src/mtrr.c's list) */
    sys_wc_fb(sis.fb_phys, sis.vram_bytes, 0x1039, 0x6326);
    sis_dead = 0;
    sis.tq = 0, sis.upper = 0, sis.mode_bpp = 0, sis.d3 = 0;
    return 0;
}

void sis_unmap(void)
{
    char *w = sis_restore_why;
    size_t i;
    if (sis.mode_bpp)
        sis_text_mode();
    else if (sis.tq)
        (void)sis_tq(0);
    if (sis.fb)
        sys_unmap_phys(sis.fb, sis.fb_bytes);
    if (sis.mmio)
        sys_unmap_phys(sis.mmio, SIS6326_MMIO_BYTES);
    sis.fb = sis.mmio = NULL;
    sis.tq = 0, sis.upper = 0;
    if (!kept) {
        sis_release();
        return;
    }
    /* Every register the layer may have changed, as found, read back while still open; then the lock as found
       (X.Org's sisRestoreExtRegisterLock: 86h if it read A1h, else 00h). In a GLOS machine the VGA ports stop being
       the card's once the program's text mode is set (GLOS, 2026-12-14: a windowed text machine again, its 3C4h/3C5h
       reading 0, writes going nowhere): SR05 then reads 00 however it is unlocked, and GLOS's guard puts the card's
       registers back at the session's end (sis_restore_by_glos) */
    unlock();
    sis_restore_by_glos = sis_sr_read(SIS_SR_LOCK) == 0x00;
    if (sis_restore_by_glos) {
        sis_restore_ok = 1;
        say(w, (int)sizeof sis_restore_why, "the VGA ports were the GLOS machine's after the text mode: GLOS puts the "
            "card's registers back");
        kept = 0;
        sr07_before_text = -1;
        sis_release();
        return;
    }
    for (i = 0; i < sizeof restore_list; i++)
        sis_sr_write(restore_list[i], sis_found_sr[restore_list[i]]);
    sis_restore_ok = 1;
    *w = 0;
    for (i = 0; i < sizeof restore_list; i++) {
        const uint8_t r = restore_list[i];
        const uint8_t v = r == 0x07 && sr07_before_text >= 0 ? (uint8_t)sr07_before_text : sis_sr_read(r);
        if (v != sis_found_sr[r]) {
            if (sis_restore_ok)
                say(w, (int)sizeof sis_restore_why, "SR%02X %02x, found %02x", (unsigned long)r, (unsigned long)v,
                    (unsigned long)sis_found_sr[r]);
            sis_restore_ok = 0;
        }
    }
    sis_sr_write(SIS_SR_LOCK, sis_found_sr[SIS_SR_LOCK] == 0xA1 ? 0x86 : 0x00);
    if (sis_sr_read(SIS_SR_LOCK) != sis_found_sr[SIS_SR_LOCK]) {
        if (sis_restore_ok)
            say(w, (int)sizeof sis_restore_why, "SR05 %02x, found %02x", (unsigned long)sis_sr_read(SIS_SR_LOCK),
                (unsigned long)sis_found_sr[SIS_SR_LOCK]);
        sis_restore_ok = 0;
    }
    kept = 0;
    sr07_before_text = -1;
    sis_release();                          /* (last: the registers were put back through the card's own ports) */
}

/* ---- Modes through the BIOS ------------------------------------------------------------------------------- */

static uint8_t *vbuf;
static uint16_t vseg;
sis_vbe_diag_t sis_vbe_diag;

/* INT 10h with the BIOS's own state: while the layer has the chip, the engine idled, then SR05's lock, SR0B's MMIO
 * window and SR27's queue, engine and logical-width bits (D[7:4]; the start's D[3:0] kept) as found for the call, and the layer's put back after it (the P3's first
 * SISTWOD, 2026-12-11: with SR05 open, SR0B = 64h and SR27 = 70h no mode came back, where SISPROBE, its VBE calls
 * made as the BIOS left the chip, listed 44). -1 when the DPMI host's call itself fails. */
static int bios_int10(sys_rmregs *r)
{
    const int own = kept;
    uint8_t s0b = 0, s27 = 0;
    int rc;
    if (own) {
        if (sis.mmio && sis.mode_bpp && !sis_dead)
            (void)sis_sync(SIS_WAIT_US);
        s0b = sis_sr_read(SIS_SR_MISC1), s27 = sis_sr_read(SIS_SR_ENGINE);
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)((s27 & 0x0F) | (sis_found_sr[SIS_SR_ENGINE] & 0xF0)));
        sis_sr_write(SIS_SR_MISC1, (uint8_t)((s0b & ~0x60) | (sis_found_sr[SIS_SR_MISC1] & 0x60)));
        sis_sr_write(SIS_SR_LOCK, sis_found_sr[SIS_SR_LOCK] == 0xA1 ? 0x86 : 0x00);
    }
    rc = sys_rm_int(0x10, r);
    if (own) {
        unlock();
        sis_sr_write(SIS_SR_MISC1, (uint8_t)((sis_sr_read(SIS_SR_MISC1) & ~0x60) | (s0b & 0x60)));
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)((sis_sr_read(SIS_SR_ENGINE) & 0x0F) | (s27 & 0xF0)));
    }
    return rc;
}

static int vbe(sys_rmregs *r)
{
    if (bios_int10(r) < 0)
        return -1;
    return (r->eax & 0xFFFF) == 0x004F ? 0 : -1;
}

int sis_list_modes(sis_mode *out, int max)
{
    sis_vbe_diag_t *d = &sis_vbe_diag;
    sys_rmregs r;
    uint16_t list[200];
    const uint16_t *ml;
    int n = 0, i, k = 0, rc;
    memset(d, 0, sizeof *d);
    d->bios_state = kept;
    if (!vbuf && !(vbuf = (uint8_t *)sys_dos_alloc(1024, &vseg))) {
        d->why = "no DOS memory for the VBE blocks";
        return 0;
    }
    memset(vbuf, 0, 512);
    memcpy(vbuf, "VBE2", 4);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F00, r.es = vseg, r.edi = 0;
    rc = bios_int10(&r);
    d->ax_4f00 = (uint16_t)r.eax;
    memcpy(d->sig, vbuf, 4);
    d->version = (uint16_t)(vbuf[4] | (vbuf[5] << 8));
    d->list_seg = (uint16_t)(vbuf[16] | (vbuf[17] << 8)), d->list_off = (uint16_t)(vbuf[14] | (vbuf[15] << 8));
    if (rc < 0) {
        d->why = "the DPMI host's INT 10h call failed";
        return 0;
    }
    if (d->ax_4f00 != 0x004F || memcmp(vbuf, "VESA", 4) != 0) {
        d->why = d->ax_4f00 != 0x004F ? "4F00 didn't return 004F" : "4F00's block isn't signed VESA";
        return 0;
    }
    ml = (const uint16_t *)sys_real_ptr(d->list_seg, d->list_off);
    for (i = 0; ml && i < 200 && ml[i] != 0xFFFF; i++)
        list[n++] = ml[i];
    d->listed = n;
    if (!n)
        d->why = "4F00's mode list is empty";
    for (i = 0; i < n && k < max; i++) {
        uint8_t *mi = vbuf + 512;
        int bpp;
        memset(mi, 0, 256);
        memset(&r, 0, sizeof r);
        r.eax = 0x4F01, r.ecx = list[i], r.es = vseg, r.edi = 512;
        if (vbe(&r) < 0) {
            if (!d->info_failed++)
                d->first_fail_mode = list[i], d->first_fail_ax = (uint16_t)r.eax;
            continue;
        }
        /* (supported, graphics, a linear frame buffer; packed 8 bits, or direct colour 15/16 bits: 15 when a 16-bit
           mode has 5 green bits; the engine has no 32-bit 2D, and 24-bit packed only some of it: those modes only
           when asked for, sis_modes_24) */
        if ((mi[0] & 0x91) != 0x91) {
            d->not_lfb++;
            continue;
        }
        bpp = mi[25];
        if (bpp == 16 && mi[27] == 6 && mi[0x21] == 5)
            bpp = 15;
        if (!((bpp == 8 && mi[27] == 4) || ((bpp == 15 || bpp == 16) && mi[27] == 6)
              || (sis_modes_24 && bpp == 24 && mi[27] == 6))) {
            d->other_depth++;
            continue;
        }
        out[k].mode = list[i];
        out[k].width = (uint16_t)(mi[18] | (mi[19] << 8));
        out[k].height = (uint16_t)(mi[20] | (mi[21] << 8));
        out[k].bpp = (uint16_t)bpp;
        out[k].pitch_bytes = (uint16_t)(mi[16] | (mi[17] << 8));
        k++;
    }
    d->usable = k;
    if (n && !k)
        d->why = "no listed mode is a usable one";
    return k;
}

int sis_find_mode(int w, int h, int bpp, sis_mode *out)
{
    sis_mode m[64];
    int n = sis_list_modes(m, 64), i;
    for (i = 0; i < n; i++)
        if (m[i].width == w && m[i].height == h && m[i].bpp == bpp) {
            *out = m[i];
            return 0;
        }
    return -1;
}

/* The linear window as X.Org programs it without VBE (SR06 D7, SR20 = base bits 26:19, SR21 = bits 31:27 | 4 MB),
 * written only where the BIOS's mode set left it otherwise */
static void window_check(void)
{
    const uint8_t s20 = (uint8_t)((sis.fb_phys & 0x07F80000u) >> 19), s21 = (uint8_t)(sis.fb_phys >> 27);
    if (sis_sr_read(SIS_SR_LFB_BASE) != s20 || (sis_sr_read(SIS_SR_LFB_CTRL) & 0x1F) != s21
        || !(sis_sr_read(SIS_SR_LFB_CTRL) & 0xE0)) {
        sis_sr_write(SIS_SR_LFB_BASE, s20);
        sis_sr_write(SIS_SR_LFB_CTRL, (uint8_t)(s21 | 0x60));
    }
    if (!(sis_sr_read(SIS_SR_GFX_MODE) & 0x80))
        sis_sr_write(SIS_SR_GFX_MODE, (uint8_t)(sis_sr_read(SIS_SR_GFX_MODE) | 0x80));
}

int sis_set_mode(const sis_mode *m)
{
    sys_rmregs r;
    if (sis.mmio && sis.mode_bpp && !sis_dead)
        (void)sis_sync(SIS_WAIT_US);
    if (sis.tq)
        (void)sis_tq(0);
    if (fast_on)
        sis_fast_flip_off();
    memset(&r, 0, sizeof r);
    r.eax = 0x4F02;
    r.ebx = (uint32_t)m->mode | 0x4000u;
    if (vbe(&r) < 0)
        return -1;
    unlock();
    engine_regs_on(m->pitch_bytes);
    window_check();
    sis_mode_sr21 = sis_sr_read(SIS_SR_LFB_CTRL);
    if (sis.upper)
        sis_sr_write(SIS_SR_LFB_CTRL, (uint8_t)((sis_mode_sr21 & 0x1F) | 0x80));
    sis_sr_write(SIS_SR_GFX_MODE, (uint8_t)(sis_sr_read(SIS_SR_GFX_MODE) & ~0x40));     /* (the cursor off) */
    if (sis.d3)                                 /* (3D kept on across the BIOS's set) */
        sis_sr_write(SIS_SR_3D, (uint8_t)(sis_sr_read(SIS_SR_3D) | 0x04));
    sis.mode_bpp = m->bpp, sis.mode_pitch = m->pitch_bytes;
    /* (a window that doesn't decode reads all ones: nothing is sent into it, and the probes say so) */
    if (sis.mmio && !sis_dead && sis_rd16(SIS_2D_CMD) == 0xFFFF && sis_rd16(SIS_2D_QSTATUS) == 0xFFFF) {
        sis_dead = 1;
        sis_dead_why = "the MMIO window reads ffff after the mode set (not decoding)";
        sis_dead_status = 0xFFFF;
    }
    /* An engine busy before any command of ours: an earlier program left it so (the P3, df75fa1). Tried to bring
       back (recover.c), else stopped with a plain reason rather than the next wait's. */
    sis_found_stuck = 0, sis_recovered_by = NULL;
    if (sis.mmio && !sis_dead && !sis_engine_settled(100000)) {
        sis_engine_read(&sis_stuck_state);
        sis_found_stuck = 1;
        if (sis_auto_recover) {
            if (sis_recover(NULL) > 0)
                sis_found_stuck = 2;
            else {
                sis_dead = 1;
                sis_dead_why = "left stuck by an earlier program: SISRESET or a power cycle" MGA_NUL10 MGA_NUL10
                               MGA_NUL10 MGA_NUL10 "\0\0\0\0\0";   /* (rg/sis.c's dead_error: 142 characters
                                                with it, rg_error's 160; padded to the size it had, mga/types.h) */
                sis_dead_status = sis_stuck_state.cmd, sis_dead_dst = sis_stuck_state.dst;
                sis_dead_tstatus = sis_stuck_state.tstatus, sis_dead_polls = 0, sis_dead_us = 0;
            }
        }
    }
    if (sis_tq_wanted && sis.mmio && !sis_dead && sis_found_stuck != 1 && (!sis.d3 || sis_3d_tq))
        (void)sis_tq(1);                    /* (3D keeps it off: tri.c) */
    return 0;
}

void sis_text_mode(void)
{
    sys_rmregs r;
    if (sis.mmio && sis.mode_bpp && !sis_dead)
        (void)sis_sync(SIS_WAIT_US);
    if (sis.tq)
        (void)sis_tq(0);
    if (fast_on)
        sis_fast_flip_off();
    sis_sr_write(SIS_SR_GFX_MODE, (uint8_t)(sis_sr_read(SIS_SR_GFX_MODE) & ~0x40));
    if (sis.d3)
        sis_3d_end();
    if (sis.upper)
        sis_sr_write(SIS_SR_LFB_CTRL, sis_mode_sr21);
    sis.upper = 0;
    /* SR07 (whose D2 sis_gamma_ramp clears) put back and read back before the text mode is set: in a GLOS machine
       the VGA ports stop being the card's once its program's text mode is set (they read 0, writes go nowhere: GLOS,
       2026-12-14), so sis_unmap's read-back after it would see 00 */
    if (kept) {
        sis_sr_write(0x07, sis_found_sr[0x07]);
        sr07_before_text = sis_sr_read(0x07);
    }
    memset(&r, 0, sizeof r);
    r.eax = 0x0003;
    bios_int10(&r);
    unlock();                                   /* (the BIOS's set may close them) */
    engine_regs_on(0);                          /* (the MMIO window kept open while mapped: sis_unmap restores it) */
    sis.mode_bpp = 0, sis.mode_pitch = 0;
}

/* ---- The display ------------------------------------------------------------------------------------------ */

int sis_vsync_wait(uint32_t timeout_us)
{
    sis_wait w = { 0, 0, 0 };              /* (the clock read seldom: queue.c's sis_wait_over) */
    while (sys_inb(0x3DA) & 0x08)
        if (sis_wait_over(&w, timeout_us, timeout_us))
            return -1;
    while (!(sys_inb(0x3DA) & 0x08))
        if (sis_wait_over(&w, timeout_us, timeout_us))
            return -1;
    return 0;
}

/* X.Org's AdjustFrame for the old series: CR11's protect bit cleared around the writes, CR0D, CR0C, then SR27's
 * low nibble read-modify-written */
int sis_set_start(uint32_t byte_off)
{
    const uint32_t u = byte_off >> 2;
    uint8_t cr11;
    if ((byte_off & 3u) || byte_off >= SIS6326_LOW_BYTES)
        return -1;
    cr11 = sis_cr_read(0x11);
    sis_cr_write(0x11, (uint8_t)(cr11 & 0x7F));
    sis_cr_write(0x0D, (uint8_t)u);
    sis_cr_write(0x0C, (uint8_t)(u >> 8));
    sis_sr_write(SIS_SR_ENGINE, (uint8_t)((sis_sr_read(SIS_SR_ENGINE) & 0xF0) | ((u >> 16) & 0x0F)));
    sis_cr_write(0x11, (uint8_t)((sis_cr_read(0x11) & 0x7F) | (cr11 & 0x80)));
    return 0;
}

/* The fast page flip (the data sheet's SR2F D4, SR30-32: "tearing free double buffer swapping"); no driver uses
 * it, so its units (dwords here, as CR0C/0D's) and when it takes effect are SISFLIP's to show */
int sis_set_start_fast(uint32_t byte_off)
{
    const uint32_t u = byte_off >> 2;
    if ((byte_off & 3u) || byte_off >= SIS6326_LOW_BYTES)
        return -1;
    if (!fast_on) {
        sis_sr_write(SIS_SR_FB_SIZE, (uint8_t)(sis_sr_read(SIS_SR_FB_SIZE) | 0x10));
        fast_on = 1;
    }
    sis_sr_write(SIS_SR_FLIP_LO, (uint8_t)u);
    sis_sr_write(SIS_SR_FLIP_MID, (uint8_t)(u >> 8));
    sis_sr_write(SIS_SR_FLIP_HI, (uint8_t)((sis_sr_read(SIS_SR_FLIP_HI) & 0xF0) | ((u >> 16) & 0x0F)));
    return 0;
}

void sis_fast_flip_off(void)
{
    sis_sr_write(SIS_SR_FB_SIZE, (uint8_t)((sis_sr_read(SIS_SR_FB_SIZE) & ~0x10) | (sis_found_sr[SIS_SR_FB_SIZE] & 0x10)));
    fast_on = 0;
}

int sis_set_pitch(int pitch_bytes)
{
    const unsigned q = (unsigned)pitch_bytes >> 3;
    if (pitch_bytes <= 0 || (pitch_bytes & 7) || q > 0xFFF)
        return -1;
    sis_cr_write(0x13, (uint8_t)q);
    sis_sr_write(SIS_SR_CRT_OVERFLOW, (uint8_t)((sis_sr_read(SIS_SR_CRT_OVERFLOW) & 0x0F) | ((q >> 8) << 4)));
    engine_regs_on(pitch_bytes);
    sis.mode_pitch = pitch_bytes;
    return 0;
}

/* ---- The 8 MB window (§11: SR21 D7 is reserved in the data sheet; X.Org writes 80h | base for 8192 KB) ------ */

int sis_window_8mb(int on)
{
    if (on) {
        if (sis.fb_bytes < (8u << 20) || !sis.mode_bpp)
            return -1;
        sis_sr_write(SIS_SR_LFB_CTRL, (uint8_t)((sis_sr_read(SIS_SR_LFB_CTRL) & 0x1F) | 0x80));
        sis.upper = 1;
    } else {
        if (sis.mode_bpp)
            sis_sr_write(SIS_SR_LFB_CTRL, sis_mode_sr21);
        sis.upper = 0;
    }
    return 0;
}

int sis_upper_check(void)
{
    volatile uint32_t *lo, *hi;
    uint32_t keep, a, b;
    if (!sis.upper || sis.fb_bytes < (8u << 20))
        return -1;
    if (sis.mmio && !sis_dead)
        (void)sis_sync(SIS_WAIT_US);
    lo = (volatile uint32_t *)(sis.fb + SIS_STAGING_OFF);
    hi = (volatile uint32_t *)(sis.fb + SIS_STAGING_OFF + SIS6326_LOW_BYTES);
    keep = *hi;
    *lo = 0x6326A001u;
    *hi = 0x6326B002u;
    a = *lo, b = *hi;
    if (a == 0x6326B002u)
        return 0;                               /* (the upper twin is the lower dword) */
    if (a != 0x6326A001u || b != 0x6326B002u)
        return -1;
    *hi = 0x6326C003u;
    a = *lo, b = *hi;
    *hi = keep;
    return a == 0x6326A001u && b == 0x6326C003u ? 1 : -1;
}

int sis_open_upper(void)
{
    if (sis_window_8mb(1) < 0)
        return 0;
    if (sis_upper_check() == 1)
        return 1;
    sis_window_8mb(0);
    return 0;
}
