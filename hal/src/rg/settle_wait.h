/* settle_wait.h - the settle's bounded wait, static in each file that includes it: settle.c (GLOS's kernel) and
 * settle_mga.c (GLOS's Matrox module, which then needs nothing of the kernel's settle.c but its hook). Bounded both by
 * mga/sys.h's clock and by a count of register reads (rg/settle.h). No C library. */
#ifndef RG_SETTLE_WAIT_H
#define RG_SETTLE_WAIT_H
#include <stdint.h>
#include "mga/sys.h"

#define DRAIN_US    100000u             /* the wait for work already queued to finish */
#define DRAIN_POLLS 400000u             /* ... bounded by reads too (each a bus cycle, ~0.3-1 us), whatever the clock */

typedef int (*idle_fn)(const volatile uint32_t *r, int arg);

/* Polls until idle(r, arg), at most us microseconds by the clock and DRAIN_POLLS reads: 1 idle, 0 not. */
static int wait_idle(const volatile uint32_t *r, int arg, idle_fn idle, uint32_t us)
{
    const uint32_t t0 = sys_time_us();
    uint32_t polls;
    for (polls = 0; polls < DRAIN_POLLS; polls++) {
        if (idle(r, arg))
            return 1;
        if ((polls & 63u) == 63u && sys_time_us() - t0 > us)
            break;
    }
    return idle(r, arg);
}

#define R(o) r[(o) / 4]

#endif
