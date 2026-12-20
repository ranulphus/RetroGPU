/* softwhy.c - why DOS-GL draws with the software renderer (rg/device.h; gl/docs/backends.md, "Why software"), said
 * once a run: as the VBE device opens (before its mode set), the memory device opens full screen, or its GLOS window
 * has opened (vbe_soft.c's and mem.c's tables call it). Software is the designed fallback for a PC with no card
 * DOS-GL draws on, and it still is; but it is much slower than a card, and its choice said nothing: a program in a
 * windowed GLOS machine (which GLOS gives no card: its PCI functions hidden until it is full screen) drew in its
 * software window at a crawl, its DGL- lines on the machine's own COM1, and on a slow PC it looked like a hang
 * (2026-12-20). So the reason goes to the log (a DGL-WARN line) and the same line to stderr, the DOS console, before
 * anything is drawn; DGL_QUIET=1 keeps it off the console (a program's own text screen, a batch file's output).
 *
 * The reasons, the first that holds: DGL_DEVICE asked for it (vbe, or mem); GLOS runs the program in a machine (SYS
 * STAT SYSTEM's `machine`, API 2.22: VERSION has no bit for it, and a machine's GLOS_MACHINE_GPUWIN is always off);
 * a GLOS window with no GL window on the card (the desktop's card has none, or GLOS refused it: glwin.c's DGL-WARN
 * GLWIN line says why); else no card DOS-GL draws on. The last two name the first display controller seen (GLOS's
 * own PCI list under GLOS, the configuration ports otherwise). GLOS is asked only where its DPMI entry was found
 * (rg_glos_present): a call through an entry that isn't there crashes plain DOS.
 *
 * Cold: DOS-GL's libGL.a builds it apart (gl/Makefile's DGL_APART: its code after all other code, its state in
 * sections of their own), so it moved no other code, its buffers on the stack. The bytes it and its wrappers add to
 * the cold code's end are agp.c's, built for size since (it runs once, at an open): the cold code ends where it did,
 * and no program's .data or .bss moved. vbe_soft.c's and mem.c's calls are cold wrappers in their tables. */
#include "rg/glos.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__DJGPP__) && !defined(DGL_RIG)
#include "mga/hal.h"                    /* (mga_pci_read32) */
#endif

/* Said this run. Its word at .data's very end under DJGPP: DJGPP's linker script puts *(.gnu.linkonce.d*) after the
   EH frame, last before edata, where the .bss.* sections' order (the cold state's and the ViRGE back end's) would have
   moved every one after it by 4 bytes. */
#if defined(__DJGPP__) && !defined(DGL_RIG)
static int said __attribute__((section(".gnu.linkonce.d.rg_softwhy")));
#else
static int said;
#endif

void rg_soft_reset(void) { said = 0; }

int rg_soft_reason(const rg_soft_facts *f, char *buf, size_t n)
{
    const char *s = "no supported 3D card found";
    char card[32] = "";
    int r = RG_SOFT_NOCARD;
    if (f->display)
        snprintf(card, sizeof card, " (display card %04x:%04x)", f->display >> 16, f->display & 0xFFFFu);
    if (f->asked) {
        snprintf(buf, n, "DGL-WARN software renderer: DGL_DEVICE=%s asked for it%s", f->asked,
                 f->where == RG_SOFT_MEMORY ? " (in memory: nothing shown)" : "");
        return RG_SOFT_ASKED;
    }
    if (f->glos && f->machine)
        s = "in a GLOS machine, no 3D card: GLOS gives the card only full screen (screen = full in the program's "
            "profile, or Alt+Enter first)", r = RG_SOFT_MACHINE, card[0] = 0;
    else if (f->where == RG_SOFT_WINDOW)
        s = "in a GLOS window: GLOS gives no GL window on the card here", r = RG_SOFT_NOWINDOW;
    snprintf(buf, n, "DGL-WARN %s%s; software renderer", s, card);
    return r;
}

/* The first display controller (class 03h) on the PCI bus by the configuration ports, vendor << 16 | device; 0 none
   (no port read but in DJGPP's DOS build). Without GLOS only: an app's port reads trap there. */
static unsigned pci_display(void)
{
#if defined(__DJGPP__) && !defined(DGL_RIG)
    int bus, dev, fn;
    for (bus = 0; bus < 256; bus++)
        for (dev = 0; dev < 32; dev++)
            for (fn = 0; fn < 8; fn++) {
                uint32_t id = mga_pci_read32(bus, dev, fn, 0);
                if ((id & 0xFFFFu) == 0xFFFFu) {
                    if (fn == 0)
                        break;
                    continue;
                }
                if ((mga_pci_read32(bus, dev, fn, 8) >> 24) == 3)
                    return (id & 0xFFFFu) << 16 | id >> 16;
                if (fn == 0 && !(mga_pci_read32(bus, dev, 0, 0x0C) & 0x00800000u))
                    break;              /* (a single-function device) */
            }
#endif
    return 0;
}

void rg_soft_say(int where)
{
    rg_soft_facts f;
    char line[200];
    const char *quiet;
    if (said)
        return;
    said = 1;
    memset(&f, 0, sizeof f);
    f.where = where;
    f.asked = rg_device_env("DGL_DEVICE");
    if (f.asked && strcmp(f.asked, "vbe") && strcmp(f.asked, "mem"))
        f.asked = NULL;
    f.glos = rg_glos_present();
#if defined(RG_GLOS_CALLS) && defined(GLOS_STAT_SYSTEM)
    /* Where the program runs: SYS STAT SYSTEM's machine (2.22), 0 for the system VM; any program may ask, a machine's
       too (GLOS's api2_call answers it before any app check), and only where GLOS's entry was found. Its structure's
       size first: a GLOS before 2.22 ends it before the field. Room for it as it grows (fields only join its end, and
       a record that doesn't fit isn't given). */
    if (f.glos) {
        uint32_t buf[128];
        struct glos_sys_stat q;
        const size_t m = offsetof(struct glos_sys_system, machine);
        memset(buf, 0, sizeof buf);
        memset(&q, 0, sizeof q);
        q.size = sizeof q;
        q.kind = GLOS_STAT_SYSTEM;
        q.buffer = RG_GLOS_DS(buf);
        q.room = sizeof buf;
        if (rg_glos_call(GLOS_SYS_STAT, &q) == 0 && buf[0] >= m + 4 && q.length >= m + 4 && q.length <= sizeof buf)
            memcpy(&f.machine, (const char *)buf + m, sizeof f.machine);
    }
#endif
#if defined(RG_GLOS_CALLS) && defined(GLOS_STAT_PCI)
    /* The first display controller (class 03h) in GLOS's own list of the PC's PCI functions (an app's port reads
       trap and read FFh), records one after another, each its own size first (API 2.33's rule) */
    if (f.glos) {
        struct glos_sys_pci list[64];   /* (athlon64 has 30 functions) */
        struct glos_sys_stat q;
        const unsigned char *p = (const unsigned char *)list;
        uint32_t at = 0, size, i;
        int r;
        memset(&q, 0, sizeof q);
        q.size = sizeof q;
        q.kind = GLOS_STAT_PCI;
        q.buffer = RG_GLOS_DS(list);
        q.room = sizeof list;
        if ((r = rg_glos_call(GLOS_SYS_STAT, &q)) != 0 && r != GLOS_E_ROOM)
            q.count = 0;                /* (GLOS_E_ROOM: `count` the whole records that fitted) */
        for (i = 0; i < q.count && at + sizeof size <= sizeof list; i++, at += size) {
            struct glos_sys_pci e;
            memcpy(&size, p + at, sizeof size);
            if (size < sizeof e || at + size > sizeof list)
                break;
            memcpy(&e, p + at, sizeof e);
            if (e.class_code == 3) {
                f.display = (unsigned)e.vendor << 16 | e.device;
                break;
            }
        }
    }
#endif
    if (!f.glos)
        f.display = pci_display();
    rg_soft_reason(&f, line, sizeof line);
    rg_log_line(line);                  /* (RG_WARN's line, as it is) */
    quiet = getenv("DGL_QUIET");
    if (!quiet || !*quiet || *quiet == '0') {
        fputs(line, stderr);
        fputc('\n', stderr);
    }
}
