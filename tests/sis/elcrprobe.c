/* elcrprobe.c - ELCRPROB: whether the video BIOS's mode sets rewrite the chipset's ELCR (ports 4D0h/4D1h, one bit an
 * IRQ line: 1 level-triggered, PCI's way, 0 edge-triggered, ISA's), for the P3's network death at GLOS's desktop
 * start (2026-12-15 and 2026-12-17, docs/sis.md "GLOS's desktop and IRQ 9"): the SiS 6326's 4F02h set mode 111h,
 * the CMI8738 then started on IRQ 9, the line the Rhine shares, and within 130 ms both stopped interrupting with the
 * PIC showing no request (irr=0000) while the Rhine's frames went unanswered. GLOS reads the ELCR once, at its start
 * ("GLOS-DEV elcr level=0600": IRQ 9 and 10 level). If the BIOS turns IRQ 9 to edge, two PCI devices holding the
 * shared line up together never give the PIC another edge.
 *
 *   ELCRPROB [mode=HHH] [readonly]
 *
 * The steps, the ELCR read after each:
 *   1. as found;
 *   2. 4F01h for the mode (111h, 640x480x16, unless mode= says another): its pitch and linear frame buffer, as GLOS's
 *      describe() asks just before its set;
 *   3. 4F02h with BX = mode | 4000h, the linear frame buffer's bit, as GLOS's desktop mode_set() asks (vbe()); nothing
 *      is drawn;
 *   4. INT 10h AX = 0003h, text mode, as a session's end puts it back (vm/session.c remode_to);
 *   5. only if it differs from step 1: the value of step 1 written back to 4D0h and 4D1h (what GLOS's fix does), and
 *      read once more.
 * readonly: step 1 alone.
 *
 * Writes: the BIOS's two mode sets, and 4D0h/4D1h only to put back what this program read at its start. Run it in
 * GLOS's system VM (the window mark below; run.py --direct), where V86 code reaches the chipset's ports 4D0h/4D1h
 * (GLOS traps only the PICs, the keyboard controller, the RTC, 92h, CF8h-CFFh and its own devices' ports: kernel
 * vm/v86.c trapped_ports, vdev_hide); in a machine every port is virtual and the answer would mean nothing.
 *
 * Output: HX lines on COM1 (the PC's own UART under --direct), on the screen in text mode, and appended to
 * <HX_OUT or C:\OUT>\ELCRPROB.TXT (unless the caller set HX_LOGFILE). Lines: ELCRPROB-FILE, -STEP, -MODE; tests
 * "elcr-4f01", "elcr-4f02", "elcr-mode3", "elcr-restored". */
#include "hx.h"
#include <dpmi.h>
#include <go32.h>
#include <pc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/movedata.h>

/* GLOS's window mark (tests/sis/sisprobe.c's): the system VM with the PC's own ports, not an NDOS machine. */
__attribute__((used)) char __elcrprobe_glw_mark[16] = { 'G', 'L', 'O', 'S', '-', 'G', 'L', 'W', 0, 1 };

static unsigned elcr(void) { return inportb(0x4D0) | (unsigned)inportb(0x4D1) << 8; }

/* The level lines named: "9 10" for 0600h. */
static const char *lines(unsigned v, char *b, size_t n)
{
    size_t k = 0;
    int i;
    b[0] = 0;
    for (i = 0; i < 16 && k + 4 < n; i++)
        if (v >> i & 1)
            k += (size_t)snprintf(b + k, n - k, "%s%d", k ? " " : "", i);
    if (!k)
        snprintf(b, n, "none");
    return b;
}

static void step(int n, const char *what, unsigned v, unsigned was)
{
    char b[64];
    hx_log("ELCRPROB-STEP %d %s elcr=%04x (4d0=%02x 4d1=%02x) level=%s irq9=%s%s", n, what, v, v & 0xFF, v >> 8,
           lines(v, b, sizeof b), v >> 9 & 1 ? "level" : "edge", v == was ? "" : " CHANGED");
}

static unsigned int10(unsigned ax, unsigned bx, unsigned cx, unsigned es, unsigned di)
{
    __dpmi_regs r;
    memset(&r, 0, sizeof r);
    r.x.ax = (unsigned short)ax, r.x.bx = (unsigned short)bx, r.x.cx = (unsigned short)cx;
    r.x.es = (unsigned short)es, r.x.di = (unsigned short)di;
    __dpmi_int(0x10, &r);
    return r.x.ax;
}

int main(int argc, char **argv)
{
    static char logenv[160];
    unsigned e0, e1, e2, e3, e4, ax, mode = 0x111;
    unsigned char mi[256];
    char path[128];
    int i, readonly = 0, file = 0;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "readonly"))
            readonly = 1;
        else if (!strncmp(argv[i], "mode=", 5))
            mode = (unsigned)strtoul(argv[i] + 5, NULL, 16) & 0x1FF;
    }
    if (!getenv("HX_LOGFILE") || !*getenv("HX_LOGFILE")) {
        const char *out = getenv("HX_OUT") && *getenv("HX_OUT") ? getenv("HX_OUT") : "C:\\OUT";
        FILE *f;
        snprintf(path, sizeof path, "%s\\ELCRPROB.TXT", out);
        if ((f = fopen(path, "a")) != NULL) {
            fclose(f);
            snprintf(logenv, sizeof logenv, "HX_LOGFILE=%s", path);
            putenv(logenv);
            file = 1;
        }
    } else {
        snprintf(path, sizeof path, "%s", getenv("HX_LOGFILE"));
        file = 2;
    }
    hx_init(1, argv, "elcrprob");               /* (its own arguments only) */
    hx_log(file == 1 ? "ELCRPROB-FILE lines appended to %s" : file == 2 ? "ELCRPROB-FILE HX_LOGFILE=%s (the caller's)"
                     : "ELCRPROB-FILE cannot open %s: COM1 and the screen only", path);

    e0 = elcr();
    step(1, "as-found", e0, e0);
    if (readonly) {
        hx_test("elcr-read", 1, "elcr=%04x", e0);
        hx_done(0);
    }

    memset(mi, 0, sizeof mi);
    dosmemput(mi, sizeof mi, __tb);
    ax = int10(0x4F01, 0, mode, __tb >> 4, __tb & 15);
    dosmemget(__tb, sizeof mi, mi);
    e1 = elcr();
    hx_log("ELCRPROB-MODE %03x ax=%04x attr=%04x %ux%ux%u pitch=%u lfb=%08lx", mode, ax, mi[0] | mi[1] << 8,
           mi[0x12] | mi[0x13] << 8, mi[0x14] | mi[0x15] << 8, mi[0x19], mi[0x10] | mi[0x11] << 8,
           (unsigned long)(mi[0x28] | mi[0x29] << 8 | (unsigned long)mi[0x2A] << 16 | (unsigned long)mi[0x2B] << 24));
    step(2, "after-4f01", e1, e0);
    hx_test("elcr-4f01", e1 == e0, "elcr %04x -> %04x", e0, e1);

    ax = int10(0x4F02, mode | 0x4000u, 0, 0, 0);
    e2 = elcr();
    step(3, "after-4f02", e2, e0);
    hx_test("elcr-4f02", e2 == e0, "4f02 bx=%04x ax=%04x elcr %04x -> %04x", mode | 0x4000u, ax, e0, e2);

    int10(0x0003, 0, 0, 0, 0);
    e3 = elcr();
    step(4, "after-mode3", e3, e0);
    hx_test("elcr-mode3", e3 == e0, "elcr %04x -> %04x", e0, e3);

    if (e3 != e0) {                             /* (left so, IRQ 9's next shared assertion would be lost) */
        outportb(0x4D0, (unsigned char)(e0 & 0xFF));
        outportb(0x4D1, (unsigned char)(e0 >> 8));
        e4 = elcr();
        step(5, "put-back", e4, e0);
        hx_test("elcr-restored", e4 == e0, "elcr %04x written back, reads %04x", e0, e4);
    }
    hx_done(hx_failures() ? 1 : 0);
    return 0;
}
