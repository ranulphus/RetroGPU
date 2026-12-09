/* test_cpurate.c: CPURATE's arithmetic and line (the clock faked: every reading 5 ms on, so each window is a fixed
 * number of repeats and the rates follow from the work alone), and once on the host's real clock. */
#include "unit.h"
#include "../../src/dgl/cpurate.h"
#include <string.h>
#include <time.h>

static uint32_t fake;
static uint32_t fake_us(void) { return fake += 5000u; }
static uint32_t real_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)((uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u);
}

void unit_run(void)
{
    dgl_cpurate_t a, b, h;
    char line[160];
    CHECK(dgl_cpurate(&a, fake_us) > 0);
    CHECK(dgl_cpurate(&b, fake_us) == a.rating);        /* (the same work, the same fake clock: the same numbers) */
    CHECK(a.front == b.front && a.pixel == b.pixel && a.mem == b.mem);
    CHECK(a.front > 0 && a.pixel > 0 && a.mem > 0);
    CHECK(dgl_cpurate_line(&a, line, sizeof line) > 0);
    CHECK(strncmp(line, "CPURATE ", 8) == 0 && strstr(line, " ms=") && strstr(line, " ref="));
    CHECK(dgl_cpurate(&h, real_us) > 0);
    dgl_cpurate_line(&h, line, sizeof line);
    printf("cpurate: this host %s\n", line);
    CHECK(h.ms > 300 && h.ms < 2000);
}
