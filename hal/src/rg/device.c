/* device.c - RetroGPU's devices and the choice of one (rg/device.h;
 * gl/docs/b1.md). Built with the HAL for DJGPP, the host and the rig, not
 * into Glide's Open Watcom build (which takes its device itself; the log and
 * the errors are log.c's). */
#include "rg/device.h"
#include "mga/hal.h"                    /* (vbe_wait_hook) */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


/* (the SiS 6326's and the Permedia 2's after the Savage4's) */
static const rg_device *const devices[] = { &rg_mga_device, &rg_virge_device, &rg_savage_device, &rg_sis6326_device,
                                            &rg_pm2_device,
                                            &rg_tnt2_device, &rg_r128_device, &rg_radeon_device, &rg_vbe_device,
                                            &rg_mem_device };   /* (DGL_DEVICE unset: in this order) */
#define NDEV ((int)(sizeof devices / sizeof devices[0]))


static int stopped;                     /* a probe returned RG_PROBE_STOP: its reason (2: for good, rg_choose_stop) */
static char stop_why[240];

void rg_choose_reset(void) { stopped = 0, stop_why[0] = 0; }

static void stop_here(void)
{
    stopped = 1;
    snprintf(stop_why, sizeof stop_why, "%s", rg_error());
}

/* (W5 step 8) stop_here's, from outside a probe and for good: the Permedia 2's refusal when GLOS didn't switch
   (rg_pm2_glos_screen's -1, DOS-GL's dgl_glos_screen), every later choice saying so, and no second chance
   (rg_choose_final: GLOS asked once). Cold, written out (a third caller of stop_here could change how GCC inlines it);
   `stopped` 2 holds it (no new state). */
RG_COLD_ONCE void rg_choose_stop(void)
{
    stopped = 2;
    snprintf(stop_why, sizeof stop_why, MGA_COLD_STR("%s"), rg_error());
}

/* (nonzero for 2 alone: `stopped` is 0, 1 or 2; the test as `& 2`, 4 bytes shorter than `== 2`, keeps every program's
   etext where it was: the cold region's sections are 4 and 16 bytes long by steps) */
RG_COLD_ONCE int rg_choose_final(void) { return stopped & 2; }

const rg_device *rg_choose_from(const rg_device *const *list, int n, const char *want)
{
    int i, r;
    if (stopped) {
        rg_set_error("%s", stop_why);
        return NULL;
    }
    if (want && *want) {
        for (i = 0; i < n; i++)
            if (!strcmp(list[i]->name, want)) {
                r = list[i]->probe();
                if (r == RG_PROBE_STOP)
                    stop_here();
                return r == 0 ? list[i] : NULL;   /* (probe set the reason) */
            }
        rg_set_error("DGL-DEVICE %s: not built", want);
        return NULL;
    }
    {
        char why[160] = "";
        for (i = 0; i < n; i++) {
            if (list[i]->flags & RG_DEV_BY_NAME)
                continue;
            const char *e;
            rg_set_error("%s", "");
            if ((r = list[i]->probe()) == 0)
                return list[i];
            if (r == RG_PROBE_STOP) {           /* (no later probe: the reason alone) */
                stop_here();
                return NULL;
            }
            e = rg_error();
            if (e[0] && strlen(why) + strlen(e) + 3 < sizeof why) {
                if (why[0])
                    strcat(why, "; ");
                strcat(why, e);                 /* (each probe's reason, in order) */
            }
        }
        rg_set_error("%s", why);
    }
    return NULL;
}


/* The devices' names before the families' rename (the owner's, 2026-12-15: docs/families.md), which DGL_DEVICE takes
   still. Cold, its names too (mga/types.h): the choice runs once, and adding them moved no other code. */
static const char old_names[][2][8] MGA_COLD_DATA = {
    { "virge", "s3" }, { "sis6326", "sis" }, { "pm2", "3dlabs" }, { "tnt2", "nvidia" }, { "r128", "rage" } };

RG_COLD_ONCE const char *rg_device_alias(const char *name)
{
    int i;
    for (i = 0; name && i < (int)(sizeof old_names / sizeof old_names[0]); i++)
        if (!strcmp(name, old_names[i][0]))
            return old_names[i][1];
    return name;
}

const rg_device *rg_choose(const char *want) { return rg_choose_from(devices, NDEV, rg_device_alias(want)); }

/* An environment variable naming a device (DGL_DEVICE), an old name as its name now: rg_window_device's, cold as the
   names are (in getenv's place, with its argument: that function's code kept its size) */
RG_COLD_ONCE const char *rg_device_env(const char *var) { return rg_device_alias(getenv(var)); }

/* (W2) A device offered for a GLOS window: its window hooks' window_dev where it has one (the Radeon's), else its own
   table, if that one's window_ok says so; else NULL. Cold: it runs once a window is asked for (rg_window_device keeps
   its size and place). */
static RG_COLD_ONCE const rg_device *window_offer(const rg_device *d)
{
    if (d->win && d->win->window_dev)
        d = d->win->window_dev;
    return d->window_ok && d->window_ok() ? d : NULL;
}

/* The device GLOS can give a window to (its window_ok), or NULL: the one
   DGL_DEVICE names if it can (DGL_DEVICE=mem: the software renderer's window
   on a desktop the Matrox device could draw in too), else the first that can
   (the Matrox device on a Matrox card's 16-bit desktop; the memory device,
   the software renderer, on any other: gl/docs/backends.md B3); a device's
   window table of its own where it has one (the Radeon's: window_offer). */
const rg_device *rg_window_device(void)
{
    const char *want = rg_device_env("DGL_DEVICE");
    const rg_device *d;
    int i;
    if (want && *want)
        for (i = 0; i < NDEV; i++)
            if (!strcmp(devices[i]->name, want) && (d = window_offer(devices[i])) != NULL)
                return d;
    for (i = 0; i < NDEV; i++)
        if ((d = window_offer(devices[i])) != NULL)
            return d;
    return NULL;
}

void rg_set_wait_hook(void (*fn)(void))
{
    vbe_wait_hook = fn;
}
