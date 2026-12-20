/* test_softwhy.c - why the software renderer draws (hal/src/rg/softwhy.c): the reason from the facts (DGL_DEVICE
 * asking, a GLOS machine, a GLOS window with no GL window on the card, no card), and the facts gathered against a fake
 * GLOS, present or absent: GLOS asked nothing without its entry (an rg_glos_call with no GLOS crashes plain DOS), its
 * machine from SYS STAT SYSTEM (a GLOS before 2.22: unknown), the line logged and on stderr once a run, DGL_QUIET=1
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
    unsigned fn, kind;                  /* ... the last one's */
    int err;                            /* its answer */
    unsigned machine;                   /* STAT SYSTEM's machine */
    unsigned struct_size;               /* the structure's size GLOS gives (0: this header's) */
} G;

int rg_glos_present(void) { return G.present; }

#if defined(RG_GLOS_CALLS) && defined(GLOS_STAT_SYSTEM)
static void *ds_tab[4];
unsigned rg_glos_ds(const void *p)
{
    ds_tab[0] = (void *)p;
    return 0x1000;
}

int rg_glos_call(unsigned fn, void *s)
{
    G.calls++;
    G.fn = fn;
    if (fn == GLOS_SYS_STAT) {
        struct glos_sys_stat *q = s;
        struct glos_sys_system sys;
        unsigned size = G.struct_size ? G.struct_size : (unsigned)sizeof sys;
        G.kind = q->kind;
        if (G.err)
            return G.err;
        if (q->buffer != 0x1000 || q->kind != GLOS_STAT_SYSTEM || q->room < size)
            return GLOS_E_ARGUMENT;
        memset(&sys, 0, sizeof sys);
        sys.size = size;
        sys.machine = G.machine;
        memcpy(ds_tab[0], &sys, size);
        q->length = size;
        q->count = 1;
        return 0;
    }
    return GLOS_E_FUNCTION;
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
    G.calls = 0, G.fn = G.kind = 0;
    rg_soft_reset();
    capture();
    rg_soft_say(where);
    release();
}

static const char *const MACHINE_LINE = "DGL-WARN in a GLOS machine, no 3D card: GLOS gives the card only full screen "
                                        "(screen = full in the program's profile, or Alt+Enter first); software renderer";
static const char *const NOCARD_LINE = "DGL-WARN no supported 3D card found: software renderer";
static const char *const NOWINDOW_LINE = "DGL-WARN software renderer in a GLOS window: no GL window on the card here";

static int reason(int where, const char *asked, int glos, unsigned machine, char *buf)
{
    rg_soft_facts f;
    memset(&f, 0, sizeof f);
    f.where = where, f.asked = asked, f.glos = glos, f.machine = machine;
    buf[0] = 0;
    return rg_soft_reason(&f, buf, 200);
}

int unit_main(void)
{
    char line[200], want[256];
    int where;

    /* ---- The reason from the facts ---- */
    CHECK_EQ(reason(RG_SOFT_FULL, "vbe", 0, 0, line), RG_SOFT_ASKED);
    CHECK_STR(line, "DGL-WARN software renderer: DGL_DEVICE=vbe asked for it");
    CHECK_EQ(reason(RG_SOFT_MEMORY, "mem", 0, 0, line), RG_SOFT_ASKED);
    CHECK_STR(line, "DGL-WARN software renderer: DGL_DEVICE=mem asked for it (nothing shown)");
    CHECK_EQ(reason(RG_SOFT_WINDOW, "mem", 1, 3, line), RG_SOFT_ASKED);    /* (asked: before GLOS's machine) */
    CHECK_STR(line, "DGL-WARN software renderer: DGL_DEVICE=mem asked for it");
    for (where = RG_SOFT_FULL; where <= RG_SOFT_WINDOW; where += RG_SOFT_WINDOW) {
        CHECK_EQ(reason(where, NULL, 1, 3, line), RG_SOFT_MACHINE);         /* (a machine's window, or its VBE) */
        CHECK_STR(line, MACHINE_LINE);
    }
    CHECK_EQ(reason(RG_SOFT_WINDOW, NULL, 1, 0, line), RG_SOFT_NOWINDOW);  /* (the system VM's window) */
    CHECK_STR(line, NOWINDOW_LINE);
    CHECK_EQ(reason(RG_SOFT_FULL, NULL, 1, 0, line), RG_SOFT_NOCARD);      /* (a GLOS session full screen) */
    CHECK_STR(line, NOCARD_LINE);
    CHECK_EQ(reason(RG_SOFT_FULL, NULL, 0, 0, line), RG_SOFT_NOCARD);      /* (plain DOS) */
    CHECK_STR(line, NOCARD_LINE);
    CHECK_EQ(reason(RG_SOFT_FULL, NULL, 0, 7, line), RG_SOFT_NOCARD);      /* (a machine number without GLOS: none) */
    CHECK(strlen(MACHINE_LINE) < 160 && strlen(NOCARD_LINE) < 160 && strlen(NOWINDOW_LINE) < 160);
    CHECK_EQ(reason(RG_SOFT_FULL, NULL, 1, 3, line), RG_SOFT_MACHINE);
    {
        char small[24];                 /* (cut to the buffer, NUL-ended) */
        rg_soft_facts f;
        memset(&f, 0, sizeof f);
        f.glos = 1, f.machine = 3;
        CHECK_EQ(rg_soft_reason(&f, small, sizeof small), RG_SOFT_MACHINE);
        CHECK_EQ(strlen(small), sizeof small - 1);
    }

    /* ---- Gathered and said: no GLOS ---- */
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
    G.present = 1, G.machine = 3;               /* in machine 3: its window, or its VBE */
    say(RG_SOFT_WINDOW);
    CHECK_EQ(G.calls, 1);
    CHECK_EQ(G.fn, GLOS_SYS_STAT);
    CHECK_EQ(G.kind, GLOS_STAT_SYSTEM);
    CHECK_STR(logged, MACHINE_LINE);
    snprintf(want, sizeof want, "%s\n", MACHINE_LINE);
    CHECK_STR(err, want);
    say(RG_SOFT_FULL);
    CHECK_STR(logged, MACHINE_LINE);
    setenv("DGL_DEVICE", "mem", 1);             /* (asked, in a machine too) */
    say(RG_SOFT_WINDOW);
    CHECK_STR(logged, "DGL-WARN software renderer: DGL_DEVICE=mem asked for it");
    unsetenv("DGL_DEVICE");
    G.machine = 0;                              /* the system VM: no GL window on its desktop's card */
    say(RG_SOFT_WINDOW);
    CHECK_STR(logged, NOWINDOW_LINE);
    say(RG_SOFT_FULL);                          /* ... and a session full screen with no card DOS-GL draws on */
    CHECK_STR(logged, NOCARD_LINE);
    G.machine = 3;                              /* a GLOS before 2.22: its structure ends before `machine` */
    G.struct_size = (unsigned)offsetof(struct glos_sys_system, machine);
    say(RG_SOFT_WINDOW);
    CHECK_EQ(G.calls, 1);
    CHECK_STR(logged, NOWINDOW_LINE);
    G.struct_size = 0;
    G.err = GLOS_E_REFUSED;                     /* SYS STAT refused: the machine unknown */
    say(RG_SOFT_WINDOW);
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
