/* pm2util.h - what the Permedia 2 probes (PM1: PM2MODE, PM2TWOD, PM2FLIP, PM2CURS) share: every line through the
 * shim (COM1; the screen while the BIOS's mode is a text mode; HX_LOGFILE) and into <out>\<NAME>.TXT (out is C:\OUT
 * unless HX_OUT says otherwise), as PM2PROBE does; the layer's steps announced as <NAME>-STEP lines before each
 * runs; and the exit, Ctrl-Break and fault hooks that put the card back (pm2_text_mode) if a probe ends early. */
#ifndef PM2_PM2UTIL_H
#define PM2_PM2UTIL_H
#include "hx.h"
#include "3dlabs/pm2.h"
#include "mga/sys.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifndef HX_BUILD_ID
#  define HX_BUILD_ID "unknown"
#endif

/* GLOS's window mark ("GLOS-GLW", NUL, version 1 in .data, as DOS-GL's programs carry it: gl/src/dgl/glos.c). GLOS
   (API 2.22 on) runs an unmarked DOS program in an NDOS machine whose VGA ports are virtual until it goes full screen;
   a marked one runs in the system VM with the card's own ports, which every Permedia 2 probe needs. `make glw-check`
   checks the probes carry it. */
__attribute__((used)) char __pm2_glwin_mark[16] = { 'G', 'L', 'O', 'S', '-', 'G', 'L', 'W', 0, 1 };

static FILE *pm2u_txt;
static const char *pm2u_name = "PM2";
static int pm2u_no_bios;                /* the card's VGA found off: no line through the BIOS's screen either */

/* The shim echoes a line to the screen only while the BIOS's video mode (40:49h) is a text mode. While one of the
   layer's modes is up the BIOS still says 3, and the SVGA is off: the byte reads 13h for the shim's call alone, so
   nothing goes through INT 10h then (it would reach nothing), and is put back at once. */
static void pm2u_line(const char *s, int test, int pass)
{
    volatile uint8_t *bda = (volatile uint8_t *)sys_real_ptr(0x40, 0x49);
    const uint8_t was = *bda;
    if (pm2_in_mode() || pm2u_no_bios)
        *bda = 0x13;
    if (test)
        hx_test(s, pass, "%s", s + strlen(s) + 1);
    else
        hx_log("%s", s);
    *bda = was;
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
    char buf[288];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    pm2u_line(buf, 0, 0);
    if (pm2u_txt) {
        fputs(buf, pm2u_txt);
        fputc('\n', pm2u_txt);
        fflush(pm2u_txt);
    }
}

static void check(const char *name, int pass, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void check(const char *name, int pass, const char *fmt, ...)
{
    char both[288], *buf;
    const size_t k = strlen(name) < 60 ? strlen(name) : 60;
    va_list ap;
    memcpy(both, name, k);
    both[k] = 0;
    buf = both + k + 1;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof both - k - 1, fmt, ap);
    va_end(ap);
    pm2u_line(both, 1, pass);
    if (pm2u_txt) {
        fprintf(pm2u_txt, "HX-TEST %s %s %s\n", name, pass ? "PASS" : "FAIL", buf);
        fflush(pm2u_txt);
    }
}

static void finish(int code)
{
    if (code == 0 && hx_failures())
        code = HX_FAIL;
    if (pm2u_txt) {
        fprintf(pm2u_txt, "HX-DONE %d\n", code);
        fclose(pm2u_txt);
        pm2u_txt = NULL;
    }
    hx_done(code);
}

static void on_step(const char *step, uint32_t a, uint32_t b)
{
    say("%s-STEP %s %lx %lx", pm2u_name, step, (unsigned long)a, (unsigned long)b);
}

static void on_exit_hook(void)
{
    if (pm2_in_mode()) {
        say("%s-EXIT the card put back before the exit", pm2u_name);
        pm2_text_mode();
    }
}

static void on_fault(int exc, uint32_t err, uint32_t eip)
{
    pm2_text_mode();
    say("%s-FAULT exc=%d err=%lx eip=%08lx (the card put back)", pm2u_name, exc, (unsigned long)err,
        (unsigned long)eip);
}

/* The output file, the step lines and the hooks; then the chip found and mapped (reads only), said in a line */
static int pm2u_start(const char *name)
{
    char path[200];
    pm2u_name = name;
    snprintf(path, sizeof path, "%s\\%s.TXT", hx_args.out, name);
    pm2u_txt = fopen(path, "w");
    if (!pm2u_txt) {
        mkdir(hx_args.out, 0777);
        pm2u_txt = fopen(path, "w");
    }
    if (pm2u_txt)
        fprintf(pm2u_txt, "%s build %s\n", name, HX_BUILD_ID);
    say("%s-OUT %s %s", name, path, pm2u_txt ? "open" : "could not be opened: COM1 and the screen only");
    pm2_trace = on_step;
    (void)sys_hook_faults(on_fault);
    (void)sys_hook_exit(on_exit_hook);
    if (pm2_find() < 0) {
        check("map", 0, "no Permedia 2 (104C:3D07 or 3D3D:0007) on PCI buses 0-7");
        return -1;
    }
    if (pm2_map() < 0) {
        check("map", 0, "%04x:%04x at %02x:%02x.0: region 0 %08lx or the frame buffer %08lx not mapped (PCI command "
              "%04x): %s", pm2.vendor, pm2.device_id, pm2.bus, pm2.dev, (unsigned long)pm2.r0_phys,
              (unsigned long)pm2.fb_phys, pm2.pci_command, pm2_map_why());
        return -1;
    }
    if (!pm2_vga_on()) {                /* (left in a mode by a killed program: the BIOS can't reach the card) */
        pm2u_no_bios = 1;
        check("vga-on", 0, "ChipConfig %08lx: the VGA (bit 1) is off, as a program killed in one of the layer's modes "
              "leaves it. Nothing opened, no BIOS call (it would hang the PC): switch it off and on",
              (unsigned long)pm2_chip_config());
        pm2_unmap();
        return -1;
    }
    check("map", 1, "%04x:%04x rev %02x at %02x:%02x.0: region 0 %08lx, frame buffer (BAR2) %08lx, BAR1 %08lx, %lu KB, "
          "FIFO room %lu", pm2.vendor, pm2.device_id, pm2.revision, pm2.bus, pm2.dev, (unsigned long)pm2.r0_phys,
          (unsigned long)pm2.fb_phys, (unsigned long)pm2.ap1_phys, (unsigned long)(pm2.vram_bytes >> 10),
          (unsigned long)pm2.fifo_idle);
    {
        uint8_t was, seen;
        const int real = pm2_ports_real(&was, &seen);
        check("ports", real, "%s (port 3C8h written %02x: region 0's DAC write index read %02x, was %02x; put back)",
              real ? "the VGA's ports are the card's" : "the VGA's ports aren't the card's: a GLOS machine's virtual "
              "VGA? Stopped before any write; run it in GLOS's system VM (this program carries GLOS's window mark) "
              "or plain DOS", was ^ 0xA5, seen, was);
        if (!real) {
            pm2_unmap();
            return -1;
        }
    }
    return 0;
}

/* The restore and its check, then the chip let go */
static void pm2u_end(int bios)
{
    char why[200];
    int n;
    if (pm2_in_mode()) {
        say("%s-STEP restore (blank: the engine checked, video memory, the clock and RAMDAC, the timing, the VGA, "
            "then %s; unblank)", pm2u_name, !bios ? "no BIOS call" : pm2_vram_saved ? "the BIOS's own mode number | 80h"
            : "the BIOS's own mode number (no copy of video memory kept: cleared, the fonts loaded)");
        pm2_text_mode_ex(bios);
        n = pm2_restore_mismatches(why, sizeof why);
        check("engine-idle", pm2_close.idle, "at the restore: %s; InFIFOSpace %lu (idle %lu), FIFODiscon %08lx, "
              "DMACount %08lx, ErrorFlags %08lx", pm2_close.dead ? "the engine already dead" : pm2_close.synced ?
              "the Sync came back" : "the Sync failed", (unsigned long)pm2_close.in_fifo_space,
              (unsigned long)pm2.fifo_idle, (unsigned long)pm2_close.fifo_discon,
              (unsigned long)pm2_close.dma_count, (unsigned long)pm2_close.error_flags);
        check("restore", n == 0, "%d read back other than found (the BIOS left RAMDAC 1Eh %02x)%s%s", n,
              pm2_bios_misc, n ? ": " : "", n ? why : "");
        say("%s-WAITS %lu polls, %lu clock reads", pm2u_name, (unsigned long)pm2_wait_polls,
            (unsigned long)pm2_wait_clocks);
    }
    pm2_unmap();
}

/* (a busy wait, nothing printed meanwhile) */
static __attribute__((unused)) void pm2u_wait_us(uint32_t us)
{
    const uint32_t t0 = sys_time_us();
    while (sys_time_us() - t0 < us)
        ;
}

#endif
