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
 * GLWIN line says why); else no card DOS-GL draws on. GLOS is asked only where its DPMI entry was found
 * (rg_glos_present): a call through an entry that isn't there crashes plain DOS.
 *
 * Cold and small: DOS-GL's libGL.a builds it apart and for size (gl/Makefile's DGL_APART: its code after all other
 * code, its data in sections of their own), so it moved no other code; its buffer is on the stack, so no program's
 * .bss moved. vbe_soft.c's and mem.c's calls are cold wrappers in their tables. */
#include "rg/glos.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int said;

void rg_soft_reset(void) { said = 0; }

int rg_soft_reason(const rg_soft_facts *f, char *buf, size_t n)
{
    const char *s = "DGL-WARN no supported 3D card found: software renderer";
    int r = RG_SOFT_NOCARD;
    if (f->asked) {
        snprintf(buf, n, "DGL-WARN software renderer: DGL_DEVICE=%s asked for it%s", f->asked,
                 f->where == RG_SOFT_MEMORY ? " (nothing shown)" : "");
        return RG_SOFT_ASKED;
    }
    if (f->glos && f->machine)
        s = "DGL-WARN in a GLOS machine, no 3D card: GLOS gives the card only full screen (screen = full in the "
            "program's profile, or Alt+Enter first); software renderer", r = RG_SOFT_MACHINE;
    else if (f->where == RG_SOFT_WINDOW)
        s = "DGL-WARN software renderer in a GLOS window: no GL window on the card here", r = RG_SOFT_NOWINDOW;
    snprintf(buf, n, "%s", s);
    return r;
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
    rg_soft_reason(&f, line, sizeof line);
    rg_log_line(line);                  /* (RG_WARN's line, as it is) */
    quiet = getenv("DGL_QUIET");
    if (!quiet || !*quiet || *quiet == '0') {
        fputs(line, stderr);
        fputc('\n', stderr);
    }
}
