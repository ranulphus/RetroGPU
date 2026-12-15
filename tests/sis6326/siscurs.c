/* siscurs.c - SISCURS: the SiS 6326's hardware cursor, for someone watching (docs/sis6326.md, SI1; SCURSOR's way,
 * tests/savage/scursor.c): a 640x480 16-bit mode with sixteen grey bars drawn by the CPU, a 64x64 cursor (a white
 * arrow with a black outline, a see-through background, and an inverted square at its tail) moved in a circle for
 * secs seconds (10), the colours swapped to a red outline and green fill half way, then held 3 seconds partly off
 * the top left corner (the presets SR1C/SR1F). If the cursor draws as the layer reads the sources, the arrow goes
 * round smoothly over the bars, its background clear, the square inverting what is under it (code 11: if the square
 * shows a solid colour or nothing instead, code 11 means that), and in the corner the arrow's tip is cut off.
 *
 *   SISCURS [secs=N]
 *
 * Writes: the layer's (SR05, SR0B, SR27, the 4F02 mode set); the image's 1 KB at SIS_CURSOR_OFF (3FFC00), SR38[7:4]
 * and SR1E[7:4] (its place: X.Org's, bits 21:18 = F and pattern F), SR14-19 (colours), SR1A-1F (position, presets),
 * SR06 D6 (on); the CPU writes the screen. All put back (test "restore").
 * Lines: SISCURS-LOAD (where the image went), SISCURS-WATCH (what to look for), HX-TEST shown. */
#include "hx.h"
#include "sisrun.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W 640
#define H 480

/* The image as AND and XOR masks, 64 x 64, one bit a pixel, leftmost in bit 7: AND 1 XOR 0 see-through, AND 0
 * XOR 0 colour 0, AND 0 XOR 1 colour 1, AND 1 XOR 1 the screen inverted. */
static void put(uint8_t *a, uint8_t *x, int px, int py, int an, int xo)
{
    int i = py * 8 + px / 8, b = 0x80 >> (px & 7);
    if (an) a[i] |= (uint8_t)b; else a[i] &= (uint8_t)~b;
    if (xo) x[i] |= (uint8_t)b; else x[i] &= (uint8_t)~b;
}

int main(int argc, char **argv)
{
    static uint8_t am[512], xm[512];
    sis_mode m;
    int i, x, y, secs = 10, n = 0;
    uint32_t t0;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "secs=", 5)) secs = atoi(argv[i] + 5);
    sisrun_init(argv, "SISCURS", "SISCURS.TXT");
    sis_tq_wanted = 0;                          /* (no engine here: the CPU draws) */
    if (sisrun_open() < 0)
        return 1;
    if (sisrun_mode(W, H, 16, &m) < 0) {
        sisrun_close();
        return 1;
    }
    sisrun_step("sixteen grey bars by the CPU");
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const uint32_t k = (uint32_t)(x / 40);
            ((volatile uint16_t *)(sis.fb + (uint32_t)y * m.pitch_bytes))[x] =
                (uint16_t)((k * 2u) << 11 | (k * 4u) << 5 | (k * 2u));
        }
    memset(am, 0xFF, sizeof am);                /* (all see-through) */
    memset(xm, 0, sizeof xm);
    for (y = 0; y < 40; y++)                    /* an arrow: a black outline round white */
        for (x = 0; x <= y / 2 && x < 24; x++) {
            int edge = x == 0 || x == y / 2 || y == 39;
            put(am, xm, x, y, 0, edge ? 0 : 1);
        }
    for (y = 44; y < 60; y++)                   /* the inverted square */
        for (x = 4; x < 20; x++)
            put(am, xm, x, y, 1, 1);
    sisrun_step("the image to %06lx (SR38[7:4] = %lx, SR1E pattern %lx), colours black and white",
                (unsigned long)SIS_CURSOR_OFF, (unsigned long)((SIS_CURSOR_OFF >> 18) & 15),
                (unsigned long)((SIS_CURSOR_OFF >> 10) & 15));
    if (sis_cursor_load(SIS_CURSOR_OFF, am, xm) != 0) {
        hx_test("shown", 0, "the cursor didn't load");
        sisrun_close();
        return 1;
    }
    sis_cursor_colours(0x000000u, 0xFFFFFFu);
    hx_log("SISCURS-LOAD the image at %06lx: sr38=%02x sr1e=%02x", (unsigned long)SIS_CURSOR_OFF,
           sis_sr_read(SIS_SR_MISC7), sis_sr_read(SIS_SR_CURSOR_YHI));
    hx_log("SISCURS-WATCH an arrow (white, black outline, clear background) circling for %d s, an inverted square at "
           "its tail; half way a red outline and green fill; then 3 s cut off at the top left corner", secs);
    sisrun_step("the cursor on (SR06 D6) and moved in a circle for %d s", secs);
    sis_cursor_move(320, 240);
    sis_cursor_show(1);
    t0 = sys_time_us();
    while (sys_time_us() - t0 < (uint32_t)secs * 1000000u) {
        double a = (double)(sys_time_us() - t0) / 1e6 * 2.0;
        sis_cursor_move(320 + (int)(200.0 * cos(a)), 240 + (int)(160.0 * sin(a)));
        if (n == 0 && sys_time_us() - t0 > (uint32_t)secs * 500000u) {
            sisrun_step("half way: colours red (0) and green (1)");
            sis_cursor_colours(0xFF0000u, 0x00FF00u);
            n = 1;
        }
        sis_vsync_wait(50000);
    }
    sisrun_step("the cursor at -10,-20 (presets SR1C = 10, SR1F = 20) for 3 s");
    sis_cursor_move(-10, -20);
    t0 = sys_time_us();
    while (sys_time_us() - t0 < 3000000u)
        ;
    sis_cursor_show(0);
    hx_test("shown", 1, "moved for %d s, then cut at the corner (the watcher says whether it drew)", secs);
    sisrun_close();
    return 0;
}
