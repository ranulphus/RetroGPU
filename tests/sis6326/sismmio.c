/* sismmio.c - SISMMIO: where the SiS 6326's 2D registers answer (docs/sis6326.md, SI1). The P3's first SISTWOD
 * (2026-12-11) read ffff at BAR1 + 82AA/82A8 with SR0B = 64h and SR27 = 70h in text mode. This reads the 2D
 * engine's registers 8280h-82ACh (twelve dwords) through each MMIO window SR0B D[6:5] can select, with SR27 D6 (the
 * engine's registers) off and on, each setting put back before the next, and reads nothing else of the engine. No
 * register of the engine is written.
 *
 *   SISMMIO [nolegacy] [gfx]
 *
 * The settings, in text mode as GLOS's session has it:
 *   found       SR0B and SR27 as found: BAR1
 *   bar1-d6off  SR0B D[6:5] = 11 (BAR1), SR27 D6 = 0: BAR1
 *   bar1-d6on   SR0B D[6:5] = 11, SR27 D6 = 1: BAR1
 *   a000-d6off, a000-d6on   SR0B D[6:5] = 01: A000:8280 (and BAR1)
 *   b000-d6off, b000-d6on   SR0B D[6:5] = 10: B000:8280, inside the colour text buffer (and BAR1)
 * nolegacy leaves out the A000 and B000 ones. Under GLOS, A0000-BFFFF is what the session's machine maps there:
 * the card only while the session owns the screen; text bytes (attribute 07h and the like) mean GLOS's buffer.
 * While MMIO sits at B0000 the text buffer's 8280h-832Bh are the engine's registers: the probe prints nothing
 * between a setting and its putting back (a write of text there would write them), and each setting lasts only
 * its reads (DPMI's virtual interrupt flag off meanwhile). GLOS's own writes to the text buffer, if it makes any
 * then, are not under the probe's control.
 *
 * gfx: then VBE mode 101h (640x480x8, the linear frame buffer) set by the BIOS with SR05, SR0B and SR27 as found,
 * the registers the BIOS left logged (SR06, SR0B, SR20, SR21, SR27), the BAR1 settings again (as the BIOS left
 * them, D6 off, D6 on), then SR27's upper nibble 7 (engine registers, logical width "invalid"), C (the Turbo Queue
 * and the engine registers) and F (both: what SISTWOD has when its window decodes), SR2C = 7Eh (4 MB - 64 KB) set
 * first for the two with the queue and put back after, then mode 3 by the BIOS. This tells whether the window decodes only in a graphics mode
 * (with the linear window on).
 *
 * Each line also gives BAR0's first dword, through a 64 KB mapping of it (whether the frame buffer answers then).
 *
 * Writes: SR05 (86h, then as found), SR0B D[6:5] and SR27 D6 (each put back as found after its reads, read back);
 * with gfx, the BIOS's 4F02 and mode 3 (INT 10h), and SR27 D[7:4] with SR2C in the three last settings (put back). Nothing to PCI configuration, the frame buffer or the engine.
 * Output: HX lines on COM1 and in <HX_OUT or C:\OUT>\SISMMIO.TXT; SISMMIO-STEP lines before each step; tests
 * "map", "restore". */
#include "hx.h"
#include "sisrun.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include <dpmi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NREG 12                                 /* 8280h, 8284h, ... 82ACh */

static volatile uint8_t *bar1, *bar0;
static uint8_t f05, f0b, f27, f06;
static int restore_bad;

static void reads(volatile const uint8_t *base, uint32_t *v)
{
    int i;
    for (i = 0; i < NREG; i++)
        v[i] = base ? *(volatile const uint32_t *)(base + 0x8280 + 4 * i) : 0xDEADDEADu;
}

static void line_of(const char *name, const char *where, const uint32_t *v)
{
    char buf[200];
    int i, n = snprintf(buf, sizeof buf, "SISMMIO-READ %s %s:", name, where);
    for (i = 0; i < NREG; i++)
        n += snprintf(buf + n, sizeof buf - (size_t)n, " %08lx", (unsigned long)v[i]);
    hx_log("%s", buf);
}

/* One setting: SR0B D[6:5] = win (-1: as it is), SR27 D6 = d6 (-1: as it is); BAR1's twelve dwords and the legacy
 * window's (legacy: its real-mode segment, or 0), BAR0's first dword; then SR0B and SR27 as they were before it */
static void setting_x(const char *name, int win, int d6, uint16_t legacy, int s27, int s2c);
static void setting(const char *name, int win, int d6, uint16_t legacy) { setting_x(name, win, d6, legacy, -1, -1); }

/* ... or with SR27's upper nibble given whole (s27: D[7:4], the start's D[3:0] kept) and SR2C (s2c), each put back */
static void setting_x(const char *name, int win, int d6, uint16_t legacy, int s27, int s2c)
{
    const uint8_t b0b = sis_sr_read(SIS_SR_MISC1), b27 = sis_sr_read(SIS_SR_ENGINE), b2c = sis_sr_read(SIS_SR_TQ_BASE);
    uint32_t vb[NREG], vl[NREG], fb0;
    uint8_t s0b, n27, a0b, a27, a2c;
    int was;
    char where[40];
    if (s27 >= 0)
        sisrun_step("%s: SR0B D[6:5] = %s, SR27 D[7:4] = %x%s; read BAR1 + 8280-82AC, BAR0's first dword; put back",
                    name, win == 3 ? "11 (BAR1)" : "as found", (unsigned)(s27 >> 4),
                    s2c >= 0 ? ", SR2C = 7Eh first (the queue's place under 4 MB)" : "");
    else
        sisrun_step("%s: SR0B D[6:5] = %s, SR27 D6 = %s; read BAR1 + 8280-82AC%s, BAR0's first dword; put back", name,
                    win < 0 ? "as found" : win == 3 ? "11 (BAR1)" : win == 1 ? "01 (A0000)" : "10 (B0000)",
                    d6 < 0 ? "as found" : d6 ? "1" : "0", legacy == 0xA000 ? " and A000:8280-82AC"
                    : legacy == 0xB000 ? " and B000:8280-82AC" : "");
    was = __dpmi_get_and_disable_virtual_interrupt_state();
    if (s2c >= 0)
        sis_sr_write(SIS_SR_TQ_BASE, (uint8_t)s2c);
    if (win >= 0)
        sis_sr_write(SIS_SR_MISC1, (uint8_t)((b0b & ~0x60) | (win << 5)));
    if (s27 >= 0)
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)((b27 & 0x0F) | (s27 & 0xF0)));
    else if (d6 >= 0)
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)((b27 & ~0x40) | (d6 << 6)));
    s0b = sis_sr_read(SIS_SR_MISC1), n27 = sis_sr_read(SIS_SR_ENGINE);
    reads(bar1, vb);
    if (legacy)
        reads((volatile const uint8_t *)sys_real_ptr(legacy, 0), vl);
    fb0 = bar0 ? *(volatile const uint32_t *)bar0 : 0xDEADDEADu;
    sis_sr_write(SIS_SR_ENGINE, b27);
    sis_sr_write(SIS_SR_MISC1, b0b);
    if (s2c >= 0)
        sis_sr_write(SIS_SR_TQ_BASE, b2c);
    a0b = sis_sr_read(SIS_SR_MISC1), a27 = sis_sr_read(SIS_SR_ENGINE), a2c = sis_sr_read(SIS_SR_TQ_BASE);
    __dpmi_get_and_set_virtual_interrupt_state(was);
    hx_log("SISMMIO-SET %s sr0b=%02x sr27=%02x (put back: %02x %02x%s) BAR0[0]=%08lx", name, s0b, n27, a0b, a27,
           a0b == b0b && a27 == b27 && a2c == b2c ? "" : " NOT as before", (unsigned long)fb0);
    if (a0b != b0b || a27 != b27 || a2c != b2c)
        restore_bad = 1;
    line_of(name, "BAR1", vb);
    if (legacy) {
        snprintf(where, sizeof where, "%04X:8280", legacy);
        line_of(name, where, vl);
    }
}

static void found_line(const char *when)
{
    hx_log("SISMMIO-REGS %s: sr05=%02x sr06=%02x sr0b=%02x sr20=%02x sr21=%02x sr27=%02x sr38=%02x; PCI command %04lx",
           when, sis_sr_read(SIS_SR_LOCK), sis_sr_read(SIS_SR_GFX_MODE), sis_sr_read(SIS_SR_MISC1),
           sis_sr_read(SIS_SR_LFB_BASE), sis_sr_read(SIS_SR_LFB_CTRL), sis_sr_read(SIS_SR_ENGINE),
           sis_sr_read(SIS_SR_MISC7), (unsigned long)(sis_pci_read32(sis.bus, sis.dev, 0, 0x04) & 0xFFFF));
}

int main(int argc, char **argv)
{
    int i, legacy = 1, gfx = 0;
    uint8_t r05, r0b, r27, r06;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "nolegacy")) legacy = 0;
        else if (!strcmp(argv[i], "gfx")) gfx = 1;
    }
    sisrun_init(argv, "SISMMIO", "SISMMIO.TXT");
    sisrun_step("find the 6326 on PCI; map BAR1 (64 KB) and BAR0's first 64 KB");
    if (sis_find() < 0) {
        hx_test("map", 0, "no SiS 6326 (1039:6326) on PCI");
        hx_done(1);
        return 1;
    }
    bar1 = (volatile uint8_t *)sys_map_phys(sis.mmio_phys, SIS6326_MMIO_BYTES);
    bar0 = (volatile uint8_t *)sys_map_phys(sis.fb_phys, 0x10000u);
    hx_test("map", bar1 != NULL, "6326 rev %02x at %d:%d, BAR1 %08lx %s, BAR0 %08lx %s", sis.revision, sis.bus, sis.dev,
            (unsigned long)sis.mmio_phys, bar1 ? "mapped" : "NOT mapped", (unsigned long)sis.fb_phys,
            bar0 ? "mapped" : "NOT mapped");
    if (!bar1) {
        hx_done(1);
        return 1;
    }
    sisrun_step("open SR05 (86h), read SR06, SR0B, SR20, SR21, SR27 as found");
    f05 = sis_sr_read(SIS_SR_LOCK);
    sis_sr_write(SIS_SR_LOCK, 0x86);
    f0b = sis_sr_read(SIS_SR_MISC1), f27 = sis_sr_read(SIS_SR_ENGINE), f06 = sis_sr_read(SIS_SR_GFX_MODE);
    hx_log("SISMMIO-FOUND sr05=%02x (then %02x)", f05, sis_sr_read(SIS_SR_LOCK));
    found_line("text mode, as found");

    setting("found", -1, -1, 0);
    setting("bar1-d6off", 3, 0, 0);
    setting("bar1-d6on", 3, 1, 0);
    if (legacy) {
        setting("a000-d6off", 1, 0, 0xA000);
        setting("a000-d6on", 1, 1, 0xA000);
        setting("b000-d6off", 2, 0, 0xB000);
        setting("b000-d6on", 2, 1, 0xB000);
    }

    if (gfx) {
        sys_rmregs r;
        sisrun_step("gfx: VBE 4F02 mode 101h | 4000h (640x480x8, LFB) by the BIOS, SR05 as found (%02x)", f05);
        sis_sr_write(SIS_SR_LOCK, f05 == 0xA1 ? 0x86 : 0x00);
        memset(&r, 0, sizeof r);
        r.eax = 0x4F02, r.ebx = 0x4101;
        if (sys_rm_int(0x10, &r) < 0 || (r.eax & 0xFFFF) != 0x004F) {
            sis_sr_write(SIS_SR_LOCK, 0x86);
            hx_log("SISMMIO-GFX 4F02 101h failed: AX=%04lx", (unsigned long)(r.eax & 0xFFFF));
        } else {
            sis_sr_write(SIS_SR_LOCK, 0x86);
            found_line("mode 101h, as the BIOS left them");
            setting("gfx-as-left", -1, -1, 0);
            setting("gfx-bar1-d6off", 3, 0, 0);
            setting("gfx-bar1-d6on", 3, 1, 0);
            /* (SISTWOD's window decodes with SR27 = F0h after its mode set: which of its upper bits matters) */
            setting_x("gfx-bar1-27=70", 3, -1, 0, 0x70, -1);
            setting_x("gfx-bar1-27=c0", 3, -1, 0, 0xC0, 0x7E);
            setting_x("gfx-bar1-27=f0", 3, -1, 0, 0xF0, 0x7E);
        }
        sisrun_step("gfx: mode 3 by the BIOS, SR05 as found");
        sis_sr_write(SIS_SR_LOCK, f05 == 0xA1 ? 0x86 : 0x00);
        memset(&r, 0, sizeof r);
        r.eax = 0x0003;
        sys_rm_int(0x10, &r);
        sis_sr_write(SIS_SR_LOCK, 0x86);
        found_line("text mode again");
    }

    sisrun_step("put back: SR0B, SR27 and SR06 as found (read back), SR05 as found");
    r0b = sis_sr_read(SIS_SR_MISC1), r27 = sis_sr_read(SIS_SR_ENGINE), r06 = sis_sr_read(SIS_SR_GFX_MODE);
    if (r0b != f0b)
        sis_sr_write(SIS_SR_MISC1, f0b);
    if (r27 != f27)
        sis_sr_write(SIS_SR_ENGINE, f27);
    if (r06 != f06)
        sis_sr_write(SIS_SR_GFX_MODE, f06);
    r0b = sis_sr_read(SIS_SR_MISC1), r27 = sis_sr_read(SIS_SR_ENGINE), r06 = sis_sr_read(SIS_SR_GFX_MODE);
    sis_sr_write(SIS_SR_LOCK, f05 == 0xA1 ? 0x86 : 0x00);
    r05 = sis_sr_read(SIS_SR_LOCK);
    sys_unmap_phys(bar1, SIS6326_MMIO_BYTES);
    if (bar0)
        sys_unmap_phys(bar0, 0x10000u);
    hx_test("restore", !restore_bad && r0b == f0b && r27 == f27 && r06 == f06 && r05 == f05,
            "sr0b=%02x sr27=%02x sr06=%02x sr05=%02x, found %02x %02x %02x %02x%s", r0b, r27, r06, r05, f0b, f27, f06,
            f05, restore_bad ? "; a setting wasn't put back at once (SISMMIO-SET)" : "");
    hx_done(hx_failures() ? 1 : 0);
    return 0;
}
