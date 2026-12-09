/* cpurate.h - CPURATE: a short measure of the CPU for DOS-GL's own kind of work (the rating plan, 2026-12-09).
 *
 * Three parts, each run for fixed windows of wall time (best of three): the front end's per-vertex arithmetic (the
 * fast path's transform, clip codes, projection and the card's vertex form: gl/tools/perf/vfloor.c's batch), a
 * software span fill (texels fetched, modulated, written as RGB565: pixel work), and a 1 MB memory copy (texture
 * conversion and uploads). The rating is 100 times the geometric mean of the three rates over the reference
 * machine's: the owner's Ryzen 9 once measured (until then provisional constants, said by the result). About 0.4 s;
 * run it with nothing else busy. No video mode, no card: GLOS runs CPURATE.EXE at its first start. */
#ifndef DGL_CPURATE_H
#define DGL_CPURATE_H
#include <stdint.h>

typedef struct {
    int      rating;            /* 100 = the reference machine; more is faster */
    uint32_t front;             /* vertices a second through the front end's arithmetic */
    uint32_t pixel;             /* texels a second through the span fill */
    uint32_t mem;               /* kilobytes a second copied */
    uint32_t ms;                /* the measure's wall time */
    int      provisional;       /* 1: the reference is an estimate, not yet the owner's Ryzen 9 */
} dgl_cpurate_t;

/* Measures and fills *out; returns the rating. now_us: a microsecond clock (DOS-GL's sys_time_us, uclock in
 * CPURATE.EXE; wrapping at 32 bits is fine). */
int dgl_cpurate(dgl_cpurate_t *out, uint32_t (*now_us)(void));

/* The line CPURATE.EXE prints (and GLOS keeps): "CPURATE 37 front=1234567 pixel=... mem=... ms=402 ref=provisional" */
int dgl_cpurate_line(const dgl_cpurate_t *r, char *buf, int size);

#endif
