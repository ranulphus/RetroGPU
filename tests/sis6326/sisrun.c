/* sisrun.c - what the SiS 6326 probes share (sisrun.h). */
#include "hx.h"
#include "sisrun.h"
#include "sis6326/regs_sis6326.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* GLOS's window mark (N6g.5; gl/src/dgl/glos.c's for DOS-GL's programs): "GLOS-GLW", NUL, version 1, in .data (not
 * const: DJGPP puts read-only data in .text), kept by `used`. Under GLOS (API 2.22) an unmarked DOS program runs in
 * an NDOS machine whose VGA ports (3C4/3C5...) are virtual until it goes full-screen (the P3: SISTRI read SR0C as 0
 * there and sized the card at 1 MB); a marked one runs in the system VM with the card's own. */
#ifndef SISRUN_NO_GLW                   /* (SISWCM: SISWC in a machine, for GLOS's write-combining there) */
__attribute__((used)) char __sis_glw_mark[16] = { 'G', 'L', 'O', 'S', '-', 'G', 'L', 'W', 0, 1 };
#endif

const char *sisrun_prog = "SIS";
static int nstep;

void sisrun_init(char **argv, const char *prog, const char *file)
{
    static char logenv[160];
    char path[128];
    int how = 0;
    sisrun_prog = prog;
    if (!getenv("HX_LOGFILE") || !*getenv("HX_LOGFILE")) {
        const char *out = getenv("HX_OUT") && *getenv("HX_OUT") ? getenv("HX_OUT") : "C:\\OUT";
        FILE *f;
        snprintf(path, sizeof path, "%s\\%s", out, file);
        if ((f = fopen(path, "a")) != NULL) {
            fclose(f);
            snprintf(logenv, sizeof logenv, "HX_LOGFILE=%s", path);
            putenv(logenv);
            how = 1;
        }
    } else {
        snprintf(path, sizeof path, "%s", getenv("HX_LOGFILE"));
        how = 2;
    }
    {
        static char lower[16];
        size_t i;
        for (i = 0; prog[i] && i < sizeof lower - 1; i++)
            lower[i] = (char)(prog[i] >= 'A' && prog[i] <= 'Z' ? prog[i] + 32 : prog[i]);
        lower[i] = 0;
        hx_init(1, argv, lower);                /* (the shim's names are lower case: "stwod", "sisprobe") */
    }
    hx_log(how == 1 ? "%s-FILE lines appended to %s" : how == 2 ? "%s-FILE HX_LOGFILE=%s (the caller's)"
                    : "%s-FILE cannot open %s: COM1 only", prog, path);
}

void sisrun_step(const char *fmt, ...)
{
    char buf[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    hx_log("%s-STEP %d %s", sisrun_prog, ++nstep, buf);
}

/* What the last mode search found, and why (sis_vbe_diag) */
static void vbe_line(const char *when)
{
    const sis_vbe_diag_t *d = &sis_vbe_diag;
    hx_log("%s-VBE %s: %s; 4F00 AX=%04x sig=\"%.4s\" ver=%x.%x list at %04x:%04x, %d modes; 4F01 failed %d (first "
           "%03x AX=%04x), not graphics+LFB %d, other depths %d, usable %d%s%s", sisrun_prog, when,
           d->bios_state ? "the BIOS's own SR05/SR0B/SR27 D[7:4] for the calls" : "nothing changed yet", d->ax_4f00, d->sig,
           d->version >> 8, d->version & 0xFF, d->list_seg, d->list_off, d->listed, d->info_failed,
           d->first_fail_mode, d->first_fail_ax, d->not_lfb, d->other_depth, d->usable, d->why ? ": " : "",
           d->why ? d->why : "");
}

static void engine_line(const char *when)
{
    hx_log("%s-ENGINE %s: 82AA=%04x 82A8=%04x 8280=%08lx 8284=%08lx (sr06=%02x sr0b=%02x sr27=%02x)%s", sisrun_prog,
           when, sis_rd16(SIS_2D_CMD), sis_rd16(SIS_2D_QSTATUS), (unsigned long)sis_rd32(SIS_2D_SRC),
           (unsigned long)sis_rd32(SIS_2D_DST), sis_sr_read(SIS_SR_GFX_MODE), sis_sr_read(SIS_SR_MISC1),
           sis_sr_read(SIS_SR_ENGINE), sis_dead ? " -- the engine stopped: " : "", sis_dead ? sis_dead_why : "");
}

int sisrun_open(void)
{
    const uint8_t *s = sis_found_sr;
    sis_mode m[64];
    sisrun_step("find the 6326 on PCI");
    if (sis_find() < 0) {
        hx_test("map", 0, "no SiS 6326 (1039:6326) on PCI");
        hx_done(1);
        return -1;
    }
    sisrun_step("take the card: map BAR1 and BAR0's first 64 KB before any register is read (GLOS gives a "
                "machine's program the card's own ports so)");
    if (sis_take() != 0) {
        hx_test("map", 0, "6326 at %d:%d: BAR0 %08lx or BAR1 %08lx not mapped", sis.bus, sis.dev,
                (unsigned long)sis.fb_phys, (unsigned long)sis.mmio_phys);
        hx_done(1);
        return -1;
    }
    if (!sis_regs_real()) {                 /* (a virtual VGA's registers even so: nothing to test) */
        hx_test("map", 0, "6326 at %d:%d: %s", sis.bus, sis.dev, sis_virtual_why);
        sis_release();
        hx_done(1);
        return -1;
    }
    sisrun_step("list the VBE modes (4F00, 4F01 each) before anything is changed");
    (void)sis_list_modes(m, 64);
    vbe_line("before the layer opens the chip");
    sisrun_step("open SR05, the MMIO window on (SR0B D[6:5]=3, SR27 D6), map BAR0 and BAR1");
    {
        const int mr = sis_map();
        if (mr == -2) {                      /* (a virtual VGA's registers: nothing to test, nothing to put back) */
            hx_test("map", 0, "6326 at %d:%d: %s", sis.bus, sis.dev, sis_virtual_why);
            hx_done(1);
            return -1;
        }
        if (mr < 0) {
            hx_test("map", 0, "6326 at %d:%d: BAR0 %08lx or BAR1 %08lx not mapped", sis.bus, sis.dev,
                    (unsigned long)sis.fb_phys, (unsigned long)sis.mmio_phys);
            sis_unmap();
            hx_done(1);
            return -1;
        }
    }
    hx_test("map", 1, "6326 rev %02x at %d:%d, BAR0 %08lx (%lu KB mapped of %lu KB), BAR1 %08lx", sis.revision,
            sis.bus, sis.dev, (unsigned long)sis.fb_phys, (unsigned long)(sis.fb_bytes >> 10),
            (unsigned long)(sis.vram_bytes >> 10), (unsigned long)sis.mmio_phys);
    if (sis.vram_bytes > sis.fb_bytes) {
        char who[64] = "";
        sis_range_claimed(sis.fb_phys + SIS6326_LOW_BYTES, sis.fb_phys + sis.vram_bytes, who, sizeof who);
        hx_log("%s-MAP only the low %lu KB mapped: %s", sisrun_prog, (unsigned long)(sis.fb_bytes >> 10),
               *who ? who : "the card's size");
    }
    hx_log("%s-FOUND sr00=%02x sr05=%02x sr06=%02x sr0a=%02x sr0b=%02x sr0c=%02x sr20=%02x sr21=%02x sr27=%02x "
           "sr2c=%02x sr2f=%02x sr32=%02x sr38=%02x sr39=%02x%s sr3c=%02x sr3d=%02x", sisrun_prog, s[0x00], s[0x05],
           s[0x06], s[0x0A], s[0x0B], s[0x0C], s[0x20], s[0x21], s[0x27], s[0x2C], s[0x2F], s[0x32], s[0x38],
           s[0x39] | (sis_found_3d_on ? 4 : 0), sis_found_3d_on ? " (3D left on: put back off)" : "", s[0x3C],
           s[0x3D]);
    if (sis_found_fixed[0])
        hx_log("%s-LEFTOVERS an earlier program's registers set as the BIOS's text mode has them: %s", sisrun_prog,
               sis_found_fixed);
    engine_line("in text mode, the window on (the P3 read ffff here: it may decode only in a graphics mode)");
    return 0;
}

int sisrun_mode(int w, int h, int bpp, sis_mode *m)
{
    char n[24];
    snprintf(n, sizeof n, "mode-%d", bpp);
    sisrun_step("find a %dx%dx%d VBE mode and set it (4F02 with the LFB bit), the layer's registers after it%s", w, h,
                bpp, sis_tq_wanted ? ", the Turbo Queue on" : "");
    if (sis_find_mode(w, h, bpp, m) < 0) {
        vbe_line("the mode search");
        hx_test(n, 0, "no %dx%dx%d mode with a linear frame buffer", w, h, bpp);
        return -1;
    }
    vbe_line("the mode search");
    if (sis_set_mode(m) < 0) {
        hx_test(n, 0, "mode %03x: 4F02 failed", m->mode);
        return -1;
    }
    hx_test(n, 1, "mode %03x, pitch %u; sr06=%02x sr0b=%02x sr20=%02x sr21=%02x sr27=%02x sr2c=%02x sr3c=%02x "
            "queue %s", m->mode, m->pitch_bytes, sis_sr_read(SIS_SR_GFX_MODE), sis_sr_read(SIS_SR_MISC1),
            sis_sr_read(SIS_SR_LFB_BASE), sis_sr_read(SIS_SR_LFB_CTRL), sis_sr_read(SIS_SR_ENGINE),
            sis_sr_read(SIS_SR_TQ_BASE), sis_sr_read(SIS_SR_TQ_SPLIT), sis.tq ? "on" : "off");
    if (sis_found_stuck)                    /* (an earlier program's leaving: recover.c) */
        hx_log("%s-STUCK the engine was busy after the mode set, before any command (82AA=%04x 8280=%08lx 8284=%08lx "
               "TSTATUS=%08lx): %s", sisrun_prog, sis_stuck_state.cmd, (unsigned long)sis_stuck_state.src,
               (unsigned long)sis_stuck_state.dst, (unsigned long)sis_stuck_state.tstatus,
               sis_found_stuck == 2 ? sis_recovered_by : sis_auto_recover ? "no step brought it back" : "not tried");
    engine_line("after the mode set");
    return 0;
}

void sisrun_close(void)
{
    sisrun_step("put back: the engine idled, the queue off, text mode, every changed register as found, SR05");
    if (sis_dead)
        hx_test("engine", 0, "stuck: %s (82AA %04x) after %lu commands", sis_dead_why, sis_dead_status,
                (unsigned long)sis_2d_commands);
    else
        hx_test("engine", 1, "never stuck; %lu commands", (unsigned long)sis_2d_commands);
    sis_unmap();
    hx_test("restore", sis_restore_ok, "%s", sis_restore_by_glos || !sis_restore_ok ? sis_restore_why
                                                                         : "every register as found, SR05 as found");
    hx_done(hx_failures() ? 1 : 0);
}
