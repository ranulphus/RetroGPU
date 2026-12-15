/* wait.c - the Permedia 2 layer's bounded waits' clock (pm2.h; docs/permedia2.md, "The waits"). The SiS 6326 lane
 * found (docs/sis6326.md, 2026-12-11) that a wait reading the clock after every poll is slow under GLOS (each
 * DJGPP uclock() traps on its PIT port reads, cli and sti: tens of microseconds) and can be fooled when the clock
 * leaps (the timer ticks GLOS held back while a BIOS call kept interrupts off arrive at once). So: 256 polls before
 * the clock is read at all, then a read every 64 polls; over only when the clock says so AND min_polls polls have
 * run. */
#include "3dlabs/pm2.h"
#include "mga/sys.h"

#define FREE_POLLS      256u
#define POLLS_PER_CLOCK 64u
uint32_t pm2_wait_polls, pm2_wait_clocks;

int pm2_wait_over(pm2_wait *w, uint32_t timeout_us, uint32_t min_polls)
{
    const uint32_t n = ++w->polls;
    pm2_wait_polls++;
    if (n < FREE_POLLS)
        return 0;
    if (n == FREE_POLLS) {
        w->t0 = sys_time_us();
        pm2_wait_clocks++;
        return 0;
    }
    if (n % POLLS_PER_CLOCK)
        return 0;
    pm2_wait_clocks++;
    w->elapsed = sys_time_us() - w->t0;
    return w->elapsed >= timeout_us && n >= min_polls;
}
