/* test_rgpresent.c - what the windowed-GL plan's present gives every device (rg/device.h; W0): the screen's format
 * against the source's, the copy's rectangle trimmed to both, the memory device's present_copy (its CPU copy, the one
 * that runs on the host) into a screen in memory, and the device-neutral GPU lock (rg_gpu_attach, rg_gpu_slow,
 * RG_GPU_ENTER and QUIET on a fake shared page). */
#include "unit.h"
#include "rg/device.h"
#include "rg/softbuf.h"
#include <stdint.h>
#include <stdlib.h>

static rg_screen screen(unsigned bpp, int w, int h, int pitch, volatile uint8_t *base)
{
    rg_screen s;
    memset(&s, 0, sizeof s);
    s.width = w, s.height = h, s.pitch_bytes = pitch, s.bpp = bpp, s.base = base;
    if (bpp == 16)
        s.rpos = 11, s.rsize = 5, s.gpos = 5, s.gsize = 6, s.bpos = 0, s.bsize = 5;
    else
        s.rpos = 16, s.rsize = 8, s.gpos = 8, s.gsize = 8, s.bpos = 0, s.bsize = 8;
    return s;
}

static rg_surface surf(int bpp, int w, int h)
{
    rg_surface s;
    s.off = 0, s.pitch_bytes = w * bpp / 8, s.bpp = bpp, s.width = w, s.height = h;
    return s;
}

static void test_format(void)
{
    rg_surface s16 = surf(16, 64, 48), s32 = surf(32, 64, 48), s15 = surf(15, 64, 48), s8 = surf(8, 64, 48);
    rg_screen d16 = screen(16, 640, 480, 1280, NULL), d32 = screen(32, 640, 480, 2560, NULL), d;
    CHECK_EQ(rg_present_format(&s16, &d16), 0);
    CHECK_EQ(rg_present_format(&s32, &d32), 0);
    CHECK_EQ(rg_present_format(&s16, &d32), RG_PRESENT_EFORMAT);
    CHECK_EQ(rg_present_format(&s32, &d16), RG_PRESENT_EFORMAT);
    CHECK_EQ(rg_present_format(&s15, &d16), RG_PRESENT_EFORMAT);
    CHECK_EQ(rg_present_format(&s8, &d16), RG_PRESENT_EFORMAT);
    d = d16, d.gsize = 5, d.rpos = 10;                  /* a 555 desktop */
    CHECK_EQ(rg_present_format(&s16, &d), RG_PRESENT_EFORMAT);
    d = d32, d.rpos = 0, d.bpos = 16;                   /* BGR */
    CHECK_EQ(rg_present_format(&s32, &d), RG_PRESENT_EFORMAT);
    d = d32, d.bpp = 24;                                /* packed 24 */
    CHECK_EQ(rg_present_format(&s32, &d), RG_PRESENT_EFORMAT);
}

static void test_trim(void)
{
    rg_surface s = surf(16, 64, 48);
    rg_screen d = screen(16, 100, 80, 200, NULL);
    int x, y, w, h, dx, dy;
    /* inside: as given */
    x = 4, y = 5, w = 10, h = 11, dx = 20, dy = 30;
    CHECK(rg_present_trim(&s, &d, &x, &y, &w, &h, &dx, &dy));
    CHECK(x == 4 && y == 5 && w == 10 && h == 11 && dx == 20 && dy == 30);
    /* the window off the screen's left and top: source and destination move together */
    x = 0, y = 0, w = 64, h = 48, dx = -10, dy = -5;
    CHECK(rg_present_trim(&s, &d, &x, &y, &w, &h, &dx, &dy));
    CHECK(x == 10 && y == 5 && w == 54 && h == 43 && dx == 0 && dy == 0);
    /* off its right and bottom */
    x = 0, y = 0, w = 64, h = 48, dx = 90, dy = 70;
    CHECK(rg_present_trim(&s, &d, &x, &y, &w, &h, &dx, &dy));
    CHECK(x == 0 && y == 0 && w == 10 && h == 10 && dx == 90 && dy == 70);
    /* a rectangle larger than the source */
    x = -3, y = 40, w = 100, h = 100, dx = 0, dy = 0;
    CHECK(rg_present_trim(&s, &d, &x, &y, &w, &h, &dx, &dy));
    CHECK(x == 0 && y == 40 && w == 64 && h == 8 && dx == 3 && dy == 0);
    /* nothing left */
    x = 0, y = 0, w = 10, h = 10, dx = 100, dy = 0;
    CHECK(!rg_present_trim(&s, &d, &x, &y, &w, &h, &dx, &dy));
    x = 0, y = 0, w = 10, h = 10, dx = -10, dy = 0;
    CHECK(!rg_present_trim(&s, &d, &x, &y, &w, &h, &dx, &dy));
    x = 64, y = 0, w = 10, h = 10, dx = 0, dy = 0;
    CHECK(!rg_present_trim(&s, &d, &x, &y, &w, &h, &dx, &dy));
}

/* The memory device's present: its hidden buffer into a screen in memory, nothing outside the rectangle written. */
static void test_mem_present(void)
{
    const rg_device *dev = &rg_mem_device;
    rg_open o;
    rg_opened out;
    rg_surface s;
    rg_screen d;
    uint16_t *scr, *buf;
    int i, j, bad = 0;
    CHECK(dev->win == &rg_mem_win);
    CHECK(dev->win->resync == NULL && dev->win->present_copy && dev->win->present_fence);
    memset(&o, 0, sizeof o);
    o.width = 64, o.height = 48, o.color_bits = 16, o.double_buffer = 1;
    CHECK_EQ(dev->open(&o, &out), 0);
    buf = (uint16_t *)rg_sb_color(0);
    for (j = 0; j < 48; j++)
        for (i = 0; i < 64; i++)
            buf[j * (rg_sb.pitch / 2) + i] = (uint16_t)(j << 8 | i);
    scr = calloc(200 * 120, 2);
    for (i = 0; i < 200 * 120; i++)
        scr[i] = 0xDEAD;
    s = surf(16, 64, 48);
    s.pitch_bytes = rg_sb.pitch;
    d = screen(16, 200, 120, 400, (volatile uint8_t *)scr);
    /* two visible rectangles of a window at (150, 100): its top left 20 x 10, and a strip clipped by the screen */
    CHECK_EQ(dev->win->present_copy(&s, &d, 0, 0, 20, 10, 150, 100), 0);
    CHECK_EQ(dev->win->present_copy(&s, &d, 30, 15, 34, 33, 180, 115), 0);
    CHECK_EQ(dev->win->present_fence(), 0);
    for (j = 0; j < 120; j++)
        for (i = 0; i < 200; i++) {
            uint16_t want = 0xDEAD;
            if (i >= 150 && i < 170 && j >= 100 && j < 110)
                want = (uint16_t)((j - 100) << 8 | (i - 150));
            if (i >= 180 && i < 200 && j >= 115 && j < 120)
                want = (uint16_t)((j - 100) << 8 | (i - 150));
            bad += scr[j * 200 + i] != want;
        }
    CHECK_EQ(bad, 0);
    /* refused: another format, no CPU view, a closed device */
    d = screen(32, 200, 120, 800, (volatile uint8_t *)scr);
    CHECK_EQ(dev->win->present_copy(&s, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EFORMAT);
    d = screen(16, 200, 120, 400, NULL);
    CHECK_EQ(dev->win->present_copy(&s, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_ESTATE);
    dev->close();
    d = screen(16, 200, 120, 400, (volatile uint8_t *)scr);
    CHECK_EQ(dev->win->present_copy(&s, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_ESTATE);
    free(scr);
}

/* The lock for any device: GLOS's page as rg_gpu_attach takes it, the device's resync and the user's on_lost run once
   each time `lost` moves (the first ENTER after the attach too), never otherwise. */
static int resyncs, losts, order_ok;
static void dev_resync(void) { resyncs++; }
static void user_lost(void) { losts++; order_ok += losts == resyncs; }

static void test_lock(void)
{
    struct { unsigned size, held, lost, want, quiet; } page = { sizeof page, 1, 7, 0, 1 };
    memset(&rg_lock, 0, sizeof rg_lock);
    RG_GPU_ENTER();                                     /* (off: nothing) */
    rg_gpu_attach(&page.held, &page.lost, &page.quiet, &page, dev_resync);
    rg_lock.on_lost = user_lost;
    CHECK(rg_lock.slow == rg_gpu_slow && rg_lock.resync == dev_resync && rg_lock.share == (volatile void *)&page);
    RG_GPU_ENTER();
    CHECK_EQ(resyncs, 0);                               /* (not on yet) */
    rg_lock.on = 1;
    RG_GPU_ENTER();
    CHECK(resyncs == 1 && losts == 1 && page.quiet == 0 && rg_lock.seen == 7 && rg_lock.resyncs == 1);
    RG_GPU_ENTER();
    RG_GPU_ENTER();
    CHECK(resyncs == 1 && losts == 1);
    RG_GPU_QUIET();
    CHECK_EQ(page.quiet, 1);
    page.lost = 8;                                      /* (someone else had the engine) */
    RG_GPU_ENTER();
    CHECK(resyncs == 2 && losts == 2 && page.quiet == 0 && rg_lock.seen == 8);
    page.held = 0;                                      /* (the host's take does nothing: still held 0, lost the same) */
    RG_GPU_ENTER();
    CHECK(resyncs == 2 && losts == 2);
    page.held = 1;
    rg_lock.resync = NULL;                              /* (a device with nothing to set up) */
    page.lost = 9;
    RG_GPU_ENTER();
    CHECK(resyncs == 2 && losts == 3);
    CHECK_EQ(order_ok, 2);                              /* (the device's resync before the user's on_lost) */
    memset(&rg_lock, 0, sizeof rg_lock);
}

int unit_main(void)
{
    test_format();
    test_trim();
    test_mem_present();
    test_lock();
    return 0;
}
