/* CPURATE.EXE - the CPU rating alone (src/dgl/cpurate.h; the rating plan, 2026-12-09): one line on stdout,
 *   CPURATE 37 front=... pixel=... mem=... ms=402 ref=provisional
 * and the same as an HX-STAT line on COM1 when HX_COM is set (bench jobs). Exit status 0, or 1 if the measure
 * couldn't get its memory. Run it with nothing else busy: GLOS runs it at its first start, before the desktop. */
#include "../../src/dgl/cpurate.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#ifdef __DJGPP__
static uint32_t now_us(void) { return (uint32_t)((unsigned long long)uclock() * 1000000ull / UCLOCKS_PER_SEC); }
#else
static uint32_t now_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u);
}
#endif

int main(void)
{
    dgl_cpurate_t r;
    char line[160];
    if (!dgl_cpurate(&r, now_us)) {
        puts("CPURATE 0 error=memory");
        return 1;
    }
    dgl_cpurate_line(&r, line, sizeof line);
    puts(line);
    return 0;
}
