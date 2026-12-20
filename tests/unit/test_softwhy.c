/* test_softwhy.c - why the software renderer draws (hal/src/rg/softwhy.c): the reason from the facts (DGL_DEVICE
 * asking, a GLOS machine, a GLOS window with no GL window on the card, no card; the display card named), and the
 * facts gathered against a fake GLOS, present or absent: GLOS asked nothing without its entry (an rg_glos_call with
 * no GLOS crashes plain DOS), its machine from SYS STAT SYSTEM (a GLOS before 2.22: unknown), the display card from
 * its PCI list (records of GLOS's own size, a list cut short), the line logged and on stderr once a run, DGL_QUIET=1
 * keeping it off stderr. GLOS's calls are this file's (softwhy.c built with RG_GLOS_FAKE and GLOS's header: GLOS in
 * config.mk; without it the gathering's GLOS part says SKIP). */
#include "unit.h"
#include "rg/glos.h"
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>

/* ---- The fake environment: DGL_DEVICE through device.c's alias (old names), GLOS ----------------------------- */
const char *rg_device_env(const char *var)
{
    const char *e = getenv(var);
    return e && !strcmp(e, "virge") ? "s3" : e;
}

static struct {
    int present;                        /* GLOS's entry found */
    int calls;                          /* rg_glos_call: how many */
    unsigned kinds;                     /* SYS STAT's kinds asked: bit per kind */
    int err;                            /* every answer's error */
    unsigned machine;                   /* STAT SYSTEM's machine */
    unsigned struct_size;               /* the structure's size GLOS gives (0: this header's) */
    unsigned pci_size;                  /* a PCI record's size (0: this header's) */
    int pci_n;                          /* the PCI functions it lists */
    int room_cut;                       /* answer GLOS_E_ROOM with the records that fit */
} G;

int rg_glos_present(void) { return G.present; }

#if defined(RG_GLOS_CALLS) && defined(GLOS_STAT_SYSTEM) && defined(GLOS_STAT_PCI)
static void *ds_tab[4];
unsigned rg_glos_ds(const void *p)
{
    ds_tab[0] = (void *)p;
    return 0x1000;
}

/* The PC's functions: a host bridge, an ISA bridge, a USB controller, the display card 1002:7187 (an X1650 Pro's
   function 0; its function 1, class 03h 80h, after it) */
static void pci_fn(struct glos_sys_pci *e, int i)
{
    static const unsigned short ids[][3] = { { 0x8086, 0x3340, 0x0600 }, { 0x8086, 0x24c3, 0x0601 },
                                             { 0x8086, 0x24c2, 0x0c03 }, { 0x1002, 0x7187, 0x0300 },
                                             { 0x1002, 0x71a7, 0x0380 } };
    memset(e, 0, sizeof *e);
    e->size = G.pci_size ? G.pci_size : (unsigned)sizeof *e;
    e->bus = (unsigned char)(i == 3 || i == 4), e->dev = (unsigned char)i, e->fn = (unsigned char)(i == 4);
    e->vendor = ids[i % 5][0], e->device = ids[i % 5][1];
    e->class_code = (unsigned char)(ids[i % 5][2] >> 8), e->subclass = (unsigned char)ids[i % 5][2];
}

int rg_glos_call(unsigned fn, void *s)
{
    struct glos_sys_stat *q = s;
    G.calls++;
    if (fn != GLOS_SYS_STAT)
        return GLOS_E_FUNCTION;
    G.kinds |= 1u << q->kind;
    if (G.err)
        return G.err;
    if (q->buffer != 0x1000)
        return GLOS_E_ARGUMENT;
    if (q->kind == GLOS_STAT_SYSTEM) {
        struct glos_sys_system sys;
        unsigned size = G.struct_size ? G.struct_size : (unsigned)sizeof sys;
        if (q->room < size)
            return GLOS_E_ROOM;
        memset(&sys, 0, sizeof sys);
        sys.size = size;
        sys.machine = G.machine;
        memcpy(ds_tab[0], &sys, size < sizeof sys ? size : sizeof sys);
        q->length = size;
        q->count = 1;
        return 0;
    }
    if (q->kind == GLOS_STAT_PCI) {
        unsigned char *p = ds_tab[0];
        unsigned each = G.pci_size ? G.pci_size : (unsigned)sizeof(struct glos_sys_pci), n = 0;
        int i;
        for (i = 0; i < G.pci_n && (n + 1) * each <= q->room && !(G.room_cut && i == 3); i++, n++) {
            struct glos_sys_pci e;
            pci_fn(&e, i);
            memset(p + n * each, 0xEE, each);   /* (a bigger record's later fields: not this structure's) */
            memcpy(p + n * each, &e, sizeof e < each ? sizeof e : each);
        }
        q->length = (unsigned)G.pci_n * each;
        q->count = n;
        return (int)n < G.pci_n ? GLOS_E_ROOM : 0;
    }
    return GLOS_E_ARGUMENT;
}
#define FAKE_GLOS 1
#endif

/* ---- The log and stderr ---------------------------------------------------------------------------------------- */
static char logged[256];
static int nlogged;
static void log_line(const char *line)
{
    nlogged++;
    snprintf(logged, sizeof logged, "%s", line);
}

static char err[512];
static int saved_fd = -1;
static FILE *err_tmp;
static void capture(void)
{
    fflush(stderr);
    saved_fd = dup(2);
    err_tmp = tmpfile();
    dup2(fileno(err_tmp), 2);
}
static void release(void)
{
    size_t n;
    fflush(stderr);
    dup2(saved_fd, 2);
    close(saved_fd);
    rewind(err_tmp);
    n = fread(err, 1, sizeof err - 1, err_tmp);
    err[n] = 0;
    fclose(err_tmp);
}

/* One run's say (said again first): the line logged, stderr's text in err */
static void say(int where)
{
    logged[0] = 0, nlogged = 0;
    G.calls = 0, G.kinds = 0;
    rg_soft_reset();
    capture();
    rg_soft_say(where);
    release();
}

static const char *const MACHINE_LINE = "DGL-WARN in a GLOS machine, no 3D card: GLOS gives the card only full screen "
                                        "(screen = full in the program's profile, or Alt+Enter first); software renderer";
static const char *const NOCARD_LINE = "DGL-WARN no supported 3D card found; software renderer";
static const char *const NOCARD_X1650 = "DGL-WARN no supported 3D card found (display card 1002:7187); software renderer";
static const char *const NOWINDOW_LINE = "DGL-WARN in a GLOS window: GLOS gives no GL window on the card here; software "
                                         "renderer";
static const char *const NOWINDOW_X1650 = "DGL-WARN in a GLOS window: GLOS gives no GL window on the card here (display "
                                          "card 1002:7187); software renderer";

static int reason(int where, const char *asked, int glos, unsigned machine, unsigned display, char *buf)
{
    rg_soft_facts f;
    memset(&f, 0, sizeof f);
    f.where = where, f.asked = asked, f.glos = glos, f.machine = machine, f.display = display;
    buf[0] = 0;
    return rg_soft_reason(&f, buf, 200);
}

int unit_main(void)
{
    char line[200], want[256];
    int where;

    /* ---- The reason from the facts ---- */
    CHECK_EQ(reason(RG_SOFT_FULL, "vbe", 0, 0, 0x53338901u, line), RG_SOFT_ASKED);
    CHECK_STR(line, "DGL-WARN software renderer: DGL_DEVICE=vbe asked for it");
    CHECK_EQ(reason(RG_SOFT_MEMORY, "mem", 0, 0, 0, line), RG_SOFT_ASKED);
    CHECK_STR(line, "DGL-WARN software renderer: DGL_DEVICE=mem asked for it (in memory: nothing shown)");
    CHECK_EQ(reason(RG_SOFT_WINDOW, "mem", 1, 3, 0, line), RG_SOFT_ASKED);    /* (asked: before GLOS's machine) */
    CHECK_STR(line, "DGL-WARN software renderer: DGL_DEVICE=mem asked for it");
    for (where = RG_SOFT_FULL; where <= RG_SOFT_WINDOW; where += RG_SOFT_WINDOW) {
        CHECK_EQ(reason(where, NULL, 1, 3, 0x10027187u, line), RG_SOFT_MACHINE);   /* (a machine's window, its VBE;
                                                                                       the card not named there) */
        CHECK_STR(line, MACHINE_LINE);
    }
    CHECK_EQ(reason(RG_SOFT_WINDOW, NULL, 1, 0, 0, line), RG_SOFT_NOWINDOW);  /* (the system VM's window) */
    CHECK_STR(line, NOWINDOW_LINE);
    CHECK_EQ(reason(RG_SOFT_WINDOW, NULL, 1, 0, 0x10027187u, line), RG_SOFT_NOWINDOW);
    CHECK_STR(line, NOWINDOW_X1650);
    CHECK_EQ(reason(RG_SOFT_FULL, NULL, 1, 0, 0, line), RG_SOFT_NOCARD);      /* (a GLOS session full screen) */
    CHECK_STR(line, NOCARD_LINE);
    CHECK_EQ(reason(RG_SOFT_FULL, NULL, 0, 0, 0, line), RG_SOFT_NOCARD);      /* (plain DOS, no card seen) */
    CHECK_STR(line, NOCARD_LINE);
    CHECK_EQ(reason(RG_SOFT_FULL, NULL, 0, 0, 0x53338901u, line), RG_SOFT_NOCARD);
    CHECK_STR(line, "DGL-WARN no supported 3D card found (display card 5333:8901); software renderer");
    CHECK_EQ(reason(RG_SOFT_FULL, NULL, 0, 7, 0, line), RG_SOFT_NOCARD);      /* (a machine number without GLOS: none) */
    CHECK(strlen(MACHINE_LINE) < 160 && strlen(NOCARD_X1650) < 160 && strlen(NOWINDOW_X1650) < 160);
    {
        char small[24];                 /* (cut to the buffer, NUL-ended) */
        rg_soft_facts f;
        memset(&f, 0, sizeof f);
        f.glos = 1, f.machine = 3;
        CHECK_EQ(rg_soft_reason(&f, small, sizeof small), RG_SOFT_MACHINE);
        CHECK_EQ(strlen(small), sizeof small - 1);
    }

    /* ---- Gathered and said: no GLOS (the ports' scan is DJGPP's alone: no display card here) ---- */
    rg_set_log(log_line);
    unsetenv("DGL_DEVICE");
    unsetenv("DGL_QUIET");
    memset(&G, 0, sizeof G);
    say(RG_SOFT_FULL);
    CHECK_EQ(G.calls, 0);                        /* (no entry: GLOS never called) */
    CHECK_STR(logged, NOCARD_LINE);
    snprintf(want, sizeof want, "%s\n", NOCARD_LINE);
    CHECK_STR(err, want);
    /* once a run */
    logged[0] = 0, nlogged = 0;
    capture();
    rg_soft_say(RG_SOFT_FULL);
    release();
    CHECK_EQ(nlogged, 0);
    CHECK_STR(err, "");
    /* DGL_DEVICE: vbe and mem ask; another card's name, or an old one, doesn't */
    setenv("DGL_DEVICE", "vbe", 1);
    say(RG_SOFT_FULL);
    CHECK_STR(logged, "DGL-WARN software renderer: DGL_DEVICE=vbe asked for it");
    setenv("DGL_DEVICE", "mem", 1);
    say(RG_SOFT_MEMORY);
    CHECK_STR(logged, "DGL-WARN software renderer: DGL_DEVICE=mem asked for it (in memory: nothing shown)");
    setenv("DGL_DEVICE", "virge", 1);
    say(RG_SOFT_FULL);
    CHECK_STR(logged, NOCARD_LINE);
    unsetenv("DGL_DEVICE");
    /* DGL_QUIET=1: the log's line alone; 0 or empty: stderr's too */
    setenv("DGL_QUIET", "1", 1);
    say(RG_SOFT_FULL);
    CHECK_EQ(nlogged, 1);
    CHECK_STR(logged, NOCARD_LINE);
    CHECK_STR(err, "");
    setenv("DGL_QUIET", "0", 1);
    say(RG_SOFT_FULL);
    CHECK_STR(err, want);
    setenv("DGL_QUIET", "", 1);
    say(RG_SOFT_FULL);
    CHECK_STR(err, want);
    unsetenv("DGL_QUIET");

#if defined(FAKE_GLOS)
    /* ---- GLOS present ---- */
    memset(&G, 0, sizeof G);
    G.present = 1, G.machine = 3, G.pci_n = 5;  /* in machine 3: its window, or its VBE */
    say(RG_SOFT_WINDOW);
    CHECK_EQ(G.kinds, 1u << GLOS_STAT_SYSTEM | 1u << GLOS_STAT_PCI);
    CHECK_STR(logged, MACHINE_LINE);
    snprintf(want, sizeof want, "%s\n", MACHINE_LINE);
    CHECK_STR(err, want);
    say(RG_SOFT_FULL);
    CHECK_STR(logged, MACHINE_LINE);
    setenv("DGL_DEVICE", "mem", 1);             /* (asked, in a machine too) */
    say(RG_SOFT_WINDOW);
    CHECK_STR(logged, "DGL-WARN software renderer: DGL_DEVICE=mem asked for it");
    unsetenv("DGL_DEVICE");
    G.machine = 0;                              /* the system VM: no GL window on its desktop's card, named */
    say(RG_SOFT_WINDOW);
    CHECK_STR(logged, NOWINDOW_X1650);
    say(RG_SOFT_FULL);                          /* ... and a session full screen with no card DOS-GL draws on */
    CHECK_STR(logged, NOCARD_X1650);
    G.pci_size = sizeof(struct glos_sys_pci) + 8;   /* a later GLOS's bigger records: stepped over by their size */
    say(RG_SOFT_FULL);
    CHECK_STR(logged, NOCARD_X1650);
    G.pci_size = sizeof(struct glos_sys_pci) - 4;   /* records too small to be this structure: none read */
    say(RG_SOFT_FULL);
    CHECK_STR(logged, NOCARD_LINE);
    G.pci_size = 0;
    G.room_cut = 1;                             /* GLOS_E_ROOM before the card: the records given, no card */
    say(RG_SOFT_FULL);
    CHECK_STR(logged, NOCARD_LINE);
    G.room_cut = 0;
    G.pci_n = 3;                                /* no display controller listed */
    say(RG_SOFT_WINDOW);
    CHECK_STR(logged, NOWINDOW_LINE);
    G.pci_n = 5;
    G.machine = 3;                              /* a GLOS before 2.22: its structure ends before `machine` */
    G.struct_size = (unsigned)offsetof(struct glos_sys_system, machine);
    say(RG_SOFT_WINDOW);
    CHECK_STR(logged, NOWINDOW_X1650);
    G.struct_size = 0;
    G.err = GLOS_E_REFUSED;                     /* SYS STAT refused: no machine, no card known */
    say(RG_SOFT_WINDOW);
    CHECK_EQ(G.calls, 2);
    CHECK_STR(logged, NOWINDOW_LINE);
    G.err = 0;
    say(RG_SOFT_WINDOW);
    CHECK_STR(logged, MACHINE_LINE);
#else
    printf("test_softwhy: GLOS part SKIP (no GLOS header with SYS STAT: GLOS's checkout in config.mk)\n");
#endif
    rg_set_log(NULL);
    return 0;
}
