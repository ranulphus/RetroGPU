/* glos.c - GLOS's API 2.0 for RetroGPU's devices (rg/glos.h; gl/docs/b1.md):
 * finding GLOS, what the machine can do, its calls, and GLOS's GPU lock
 * (rg_lock). Moved from DOS-GL's src/dgl/glos.c in B1; a device's window
 * (the Matrox one's: mga_glos.c) is built on these.
 *
 * GLOS's own numbers and structures come from its checkout (GLOS in DOS-GL's
 * config.mk); the calls are made here, not through libglos. */
#include "rg/glos.h"
#include <string.h>

rg_gpu_lock rg_lock;

#if defined(__DJGPP__) && !defined(DGL_RIG)
#include <dpmi.h>
#include <sys/nearptr.h>

static struct {
    unsigned long off;
    unsigned short sel;
} entry;
static int found;                       /* 1 GLOS, -1 none */

/* An API 2.0 call: the function in EAX, its structure (its size first) in EBX; the carry flag says it failed,
   with GLOS's error in EAX. 0, or the GLOS_E_ code. */
int rg_glos_call(unsigned fn, void *s)
{
    unsigned a = fn, b = (unsigned)s, c = 0, d = 0;
    unsigned char failed;
    __asm__ __volatile__("lcall *%[e]\n\tsetc %[f]"
                         : "+a"(a), "+b"(b), "+c"(c), "+d"(d), [f] "=m"(failed)
                         : [e] "m"(entry)
                         : "esi", "edi", "cc", "memory");
    return failed ? (int)a : 0;
}

/* What the machine can do (GLOS_MACHINE_), 0 without a GLOS that speaks 2.0. */
unsigned rg_glos_caps(void)
{
    static struct glos_version v;
    __dpmi_paddr p;
    if (!found) {
        found = -1;
        if (__dpmi_get_vendor_specific_api_entry_point("GLOS", &p) == 0) {
            entry.off = p.offset32;
            entry.sel = p.selector;
            found = 1;
        }
    }
    memset(&v, 0, sizeof v);
    v.size = sizeof v;
    if (found < 0 || rg_glos_call(GLOS_CORE_VERSION, &v) != 0 || v.major != GLOS_MAJOR)
        return 0;
    return v.machine;
}

/* GLOS's API minor (its GLOS_CORE_VERSION), -1 without a GLOS that speaks 2.0. */
int rg_glos_minor(void)
{
    struct glos_version v;
    if (rg_glos_caps(), found <= 0)
        return -1;
    memset(&v, 0, sizeof v);
    v.size = sizeof v;
    if (rg_glos_call(GLOS_CORE_VERSION, &v) != 0 || v.major != GLOS_MAJOR)
        return -1;
    return (int)v.minor;
}

/* Whether GLOS runs the program (a GLOS that speaks 2.0). */
int rg_glos_present(void)
{
    rg_glos_caps();
    return found > 0;
}

int rg_glos_fits(int w, int h)
{
    struct glos_screen scr;
    memset(&scr, 0, sizeof scr);
    scr.size = sizeof scr;
    if (rg_glos_caps() == 0 || rg_glos_call(GLOS_DRAW_SCREEN, &scr) != 0)
        return 0;
    if (w <= scr.work_w - 8 && h <= scr.work_h - 28)
        return 1;
    return w <= scr.w && h <= scr.h ? 2 : 0;
}

/* (Asked for, a context smaller than the screen keeps its size with GLOS 2.8's GLOS_WF_OWN_MODE; built against an
   older GLOS it stays framed: a GLOS window shown full screen without it takes the screen's size, so a smaller block
   of VRAM in it showed nothing, GLOS c0a5d0e, Loop A, 2026-11-19.) */
int rg_glos_full(unsigned glos_flags, int w, int h)
{
    struct glos_screen scr;
    if (rg_glos_fits(w, h) == 2)
        return 1;
    if (!(glos_flags & RG_GLOS_FULL))
        return 0;
    memset(&scr, 0, sizeof scr);
    scr.size = sizeof scr;
    if (rg_glos_call(GLOS_DRAW_SCREEN, &scr) != 0)
        return 0;
    if (w == scr.w && h == scr.h)
        return 1;
#ifdef GLOS_WF_OWN_MODE
    if (w <= scr.w && h <= scr.h)
        return 2;
#endif
    return 0;
}

int rg_glos_win_create(void *wp, unsigned glos_flags, int *full)
{
    struct glos_win_create *w = (struct glos_win_create *)wp;
    int r;
    w->flags = GLOS_WF_FIXED | GLOS_WF_ANYWHERE | ((glos_flags & RG_GLOS_BARE) || *full ? GLOS_WF_BARE : 0);
#ifdef GLOS_WF_OWN_MODE
    if (*full == 2)
        w->flags |= GLOS_WF_OWN_MODE;
#endif
    r = rg_glos_call(GLOS_WIN_CREATE, w);
#ifdef GLOS_WF_OWN_MODE
    if (r == GLOS_E_ARGUMENT && *full == 2) {
        *full = 0;                      /* (a GLOS before 2.8: framed, as then) */
        w->flags = GLOS_WF_FIXED | GLOS_WF_ANYWHERE | ((glos_flags & RG_GLOS_BARE) ? GLOS_WF_BARE : 0);
        r = rg_glos_call(GLOS_WIN_CREATE, w);
    }
#endif
    return r;
}

void *rg_glos_ptr(unsigned linear)      /* a linear address GLOS gave, as a near pointer */
{
    if (!__djgpp_nearptr_enable())
        return NULL;
    return (void *)(linear + __djgpp_conventional_base);
}

static RG_COLD void gpu_take(void) { rg_glos_call(GLOS_DRAW_GPU_LOCK, 0); }

#elif defined(RG_GLOS_CALLS)    /* a host test's fake GLOS (rg/glos.h): GLOS's calls are the test's */

static RG_COLD void gpu_take(void) { rg_glos_call(GLOS_DRAW_GPU_LOCK, 0); }

#else   /* the rig and the host: no GLOS */

static RG_COLD void gpu_take(void) { }  /* (the host's tests hold the page's `held` themselves) */
int rg_glos_call(unsigned fn, void *s) { (void)fn; (void)s; return -1; }
unsigned rg_glos_caps(void) { return 0; }
int rg_glos_present(void) { return 0; }
int rg_glos_minor(void) { return -1; }
int rg_glos_fits(int w, int h) { (void)w; (void)h; return 0; }
int rg_glos_full(unsigned glos_flags, int w, int h) { (void)glos_flags; (void)w; (void)h; return 0; }
int rg_glos_win_create(void *w, unsigned glos_flags, int *full) { (void)w; (void)glos_flags; (void)full; return -1; }
void *rg_glos_ptr(unsigned linear) { (void)linear; return NULL; }

#endif

/* The lock for any device (rg/device.h; the windowed-GL plan, W0): the steps of the Matrox window's slow path
 * (mga_glos.c's rg_mga_glos_slow, which stays as it is), with the device's own resync in engine_resync's place. Cold:
 * RG_GPU_ENTER inlines the fast test. */
RG_COLD_ONCE void rg_gpu_attach(volatile unsigned *held, volatile unsigned *lost, volatile unsigned *quiet,
                           volatile void *share, void (*resync)(void))
{
    rg_lock.share = share;
    rg_lock.held = held;
    rg_lock.lost = lost;
    rg_lock.quiet = quiet;
    rg_lock.seen = *lost - 1u;                  /* (resynchronised before the first use) */
    rg_lock.slow = rg_gpu_slow;
    rg_lock.resync = resync;
}

RG_COLD void rg_gpu_slow(void)
{
    if (!*rg_lock.held)
        gpu_take();
    if (*rg_lock.lost != rg_lock.seen) {
        rg_lock.seen = *rg_lock.lost;
        rg_lock.resyncs++;
        if (rg_lock.resync)
            rg_lock.resync();                   /* nothing the device knew of the registers holds */
        if (rg_lock.on_lost)
            rg_lock.on_lost();
    }
}
