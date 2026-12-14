/* pm2curs.c - PM2CURS: the 3Dlabs Permedia 2's hardware cursor (the TVP4020 RAMDAC's), for someone watching
 * (docs/permedia2.md, PM1; SCURSOR's way, tests/savage/scursor.c): a 640x480 mode with sixteen grey bars, a 64x64
 * cursor (a white arrow with a black outline, a see-through background, and an inverted square at its tail) moved
 * in a circle for secs seconds, its colours made red (outline) and green (fill) half way, then held still for two
 * seconds partly off the top left corner (at -10,-20: the arrow's tip cut off). If the cursor draws, the arrow goes
 * round smoothly over the bars, its background clear, the square inverting what is under it; blue where red is
 * expected means the RAMDAC's colour bytes go blue first (as X.Org writes them), not TI's red first.
 *
 *   PM2CURS [secs=N] [bpp=8|16|32]      (10 s at 16 bits by default)
 *
 * Lines: PM2CURS-LOAD, -STEP; HX-TEST shown. */
#include "pm2util.h"
#include <math.h>
#include <stdlib.h>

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

static void bars(const struct pm2_mode *m)
{
    int x, y;
    for (y = 0; y < H; y++)
        for (x = 0; x < W; x++) {
            const uint32_t k = (uint32_t)(x / 40);              /* (0..15) */
            volatile uint8_t *p = pm2.fb + (uint32_t)y * m->pitch_bytes;
            if (m->bpp == 8)                    /* (the mode's RGB 3:3:2 palette: greys as near as it has) */
                p[x] = (uint8_t)((k >> 1) << 5 | (k >> 1) << 2 | (k >> 2));
            else if (m->bpp == 16)
                ((volatile uint16_t *)p)[x] = (uint16_t)((k * 2u) << 11 | (k * 4u) << 5 | (k * 2u));
            else
                ((volatile uint32_t *)p)[x] = (k * 17u) * 0x010101u;
        }
}

int main(int argc, char **argv)
{
    static uint8_t am[512], xm[512];
    const struct pm2_mode *m;
    int i, x, y, secs = 10, bpp = 16, n = 0;
    uint32_t t0;
    for (i = 1; i < argc; i++)
        if (!strncmp(argv[i], "secs=", 5)) secs = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "bpp=", 4)) bpp = atoi(argv[i] + 4);
    hx_init(1, argv, "pm2curs");
    if (pm2u_start("PM2CURS") < 0)
        finish(1);
    say("PM2CURS-STEP mode 640x480x%d", bpp);
    if ((bpp != 8 && bpp != 16 && bpp != 32) || pm2_set_mode(W, H, (unsigned)bpp) != 0 || !(m = pm2_current())) {
        check("init", 0, "no 640x480x%d mode", bpp);
        pm2u_end(1);
        finish(1);
    }
    say("PM2CURS-STEP bars");
    bars(m);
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
    say("PM2CURS-STEP load (1 KB into the RAMDAC: plane 0 the XOR mask, plane 1 the AND), colours black and white");
    pm2_cursor_load(am, xm);
    pm2_cursor_colours(0x000000u, 0xFFFFFFu);
    say("PM2CURS-LOAD XGA mode, 64x64; the circle for %d s, red and green from half way", secs);
    pm2_cursor_move(320, 240);
    pm2_cursor_show(1);
    t0 = sys_time_us();
    while (sys_time_us() - t0 < (uint32_t)secs * 1000000u) {
        double a = (double)(sys_time_us() - t0) / 1e6 * 2.0;
        (void)pm2_vsync_wait(50000u);
        pm2_cursor_move(320 + (int)(200.0 * cos(a)) - 32, 240 + (int)(160.0 * sin(a)) - 32);
        if (n == 0 && sys_time_us() - t0 > (uint32_t)secs * 500000u) {
            pm2_cursor_colours(0xFF0000u, 0x00FF00u);    /* (half way: red outline, green fill) */
            say("PM2CURS-STEP colours red (outline) and green (fill)");
            n = 1;
        }
    }
    say("PM2CURS-STEP at -10,-20 for 2 s (partly off the top left)");
    (void)pm2_vsync_wait(50000u);
    pm2_cursor_move(-10, -20);
    pm2u_wait_us(2000000u);
    pm2_cursor_show(0);
    check("shown", 1, "moved for %d s (the watcher says whether it drew, and its colours)", secs);
    pm2u_end(1);
    finish(0);
    return 0;
}
