/* DOS-GL's clock is measured at init, never inside GLOS's GPU lock (src/dgl/clock.c, glos.c; RetroGPU's
 * hal/port/djgpp.c). The DJGPP port measured the TSC's rate at the clock's first reading (110 ms to 2.4 s); a saver's
 * preview whose first reading was its window's first engine wait, inside the lock, was killed by GLOS's GPU watchdog
 * after 500 ms (2026-12-14). Now it measures only at sys_clock_start. Here, with the HAL's clock and window device
 * stubbed:
 * - dglEnumModes' and dglInit's first step (dgl_glos_want) starts the clock before it asks for a window device, and
 *   gives the port DOS-GL's busy test (sys_clock_busy) first;
 * - the busy test says busy exactly while the program has GLOS's engine and isn't quiet (rg_lock). */
#include "unit.h"
#include "../../src/dgl/dgl.h"
#include "mga/sys.h"
#include <stdarg.h>

rg_gpu_lock rg_lock;                    /* (the HAL's, rg/glos.c) */
dgl_context dgl_ctx;                    /* (context.c's: glos.c's dglGetGlosWindow reads it) */
int (*sys_clock_busy)(void);            /* (the port's) */
void (*sys_clock_changed)(void);        /* (the port's) */
static int starts, starts_busy, starts_hooked, starts_before_window = -1;

void sys_clock_start(void)
{
    starts++;
    if (sys_clock_busy)
        starts_hooked++;
    if (sys_clock_busy && sys_clock_busy())
        starts_busy++;
}

uint64_t sys_time_ns(void) { return 1000u; }
uint32_t sys_time_us(void) { return 1u; }

const char *sys_clock_name(uint32_t *khz)
{
    *khz = 349994u;
    return "tsc";
}

void dgl_logf(const char *fmt, ...)
{
    (void)fmt;
}

const rg_device *rg_window_device(void)
{
    if (starts_before_window < 0)
        starts_before_window = starts;
    return NULL;                        /* (no GLOS here: the screen, as on DOS) */
}

void dgl_mode_out(DGLMode *d, const rg_mode *m)
{
    (void)d;
    (void)m;
}

/* (glos.c's dgl_glos_screen, the full-screen choice under GLOS, calls these: test_glosscreen's) */
const rg_device *dgl_pick_device(void) { return NULL; }
int rg_pm2_glos_screen(void) { return 0; }
int rg_choose_final(void) { return 0; }
void rg_choose_stop(void) { }
void rg_choose_reset(void) { }

static void test_first_read_at_init(void)
{
    CHECK(sys_clock_busy == NULL);
    CHECK((dgl_glos_want()) == (0));       /* (dglEnumModes' and dglInit's first step) */
    CHECK((starts_before_window) == (1));  /* the clock started, once, before the window device was asked for */
    CHECK((starts_hooked) == (1));         /* with the port told first when it may not measure */
    CHECK((starts_busy) == (0));
    CHECK(sys_clock_busy != NULL);
}

static void test_busy(void)
{
    volatile unsigned held = 1, lost = 0, quiet = 1;
    rg_lock.on = 0;
    CHECK((sys_clock_busy()) == (0));      /* no window: never busy */
    rg_lock.held = &held, rg_lock.lost = &lost, rg_lock.quiet = &quiet;
    rg_lock.on = 1;
    CHECK((sys_clock_busy()) == (0));      /* a window, quiet: GLOS may take the engine without waiting */
    quiet = 0;                          /* RG_GPU_ENTER: the program's engine work, GLOS waits for it */
    CHECK((sys_clock_busy()) == (1));
    starts_before_window = -1;
    (void)dgl_glos_want();              /* (a second dglInit while busy: a start the port won't measure in) */
    CHECK((starts_busy) == (1));
    quiet = 1;                          /* RG_GPU_QUIET */
    CHECK((sys_clock_busy()) == (0));
    rg_lock.on = 0;
}

void unit_run(void)
{
    test_first_read_at_init();
    test_busy();
}
