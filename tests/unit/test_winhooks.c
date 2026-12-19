/* test_winhooks.c - each family's window hooks (hal/src/rg/win_*.c; rg/device.h's rg_win_hooks; the windowed-GL
 * plan, W0) against fake layers that log every call: present_copy refuses another format, the offsets and pitches its
 * engine can't take and coordinates past its reach, before any call; else it trims the rectangle and makes the
 * layer's 2D calls with the screen as the target and the rectangle as the clip; present_fence is the layer's bounded
 * sync; resync sets the engine up again in the order its open does. Nothing here touches a card. */
#include "unit.h"
#include "rg/device.h"
#include "rg/mga_dev.h"
#include "rg/nvidia_dev.h"
#include "rg/radeon_dev.h"
#include "rg/rage_dev.h"
#include "rg/savage_dev.h"
#include "mga/hal.h"
#include "nvidia/tnt2.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "rage/r128.h"
#include "rage/regs_r128.h"
#include "savage/savage.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>

/* ---- The log --------------------------------------------------------------------------------------------- */

static char log_[4096];
static void say(const char *fmt, ...)
{
    size_t n = strlen(log_);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(log_ + n, sizeof log_ - n, fmt, ap);
    va_end(ap);
}
#define CLEAR() (log_[0] = 0)

/* ---- The fakes ------------------------------------------------------------------------------------------- */

rg_gpu_lock rg_lock;
static int sync_rc;

rg_mga_state rg_mga;
mga_chip mga;
volatile uint8_t *mga_mmio;
void engine_resync(void) { say("resync;"); }
void engine_save(mga_engine_state *s) { memset(s, 0, sizeof *s); say("save;"); }
void engine_restore(const mga_engine_state *s) { (void)s; say("restore;"); }
void engine_set_target(const mga_target *t) { say("target %x %d %d %d;", (unsigned)t->color_off, t->pitch_px, t->bpp, t->zbits); }
void engine_set_clip(int x0, int y0, int x1, int y1) { say("clip %d %d %d %d;", x0, y0, x1, y1); }
void engine_copy_from(uint32_t s, int sp, int sx, int sy, int dx, int dy, int w, int h)
{ say("copy %x %d %d %d %d %d %d %d;", (unsigned)s, sp, sx, sy, dx, dy, w, h); }
int engine_sync(uint32_t us) { say("sync %u;", (unsigned)us); return sync_rc; }

rg_tnt2_ctx rg_tnt2;
tnt2_chip tnt2;
volatile uint32_t *tnt2_regs;
static int accel_rc;
int tnt2_accel_init(void) { say("accel;"); return accel_rc; }
int tnt2_3d_init(void) { say("3d;"); return 0; }
void tnt2_set_target(uint32_t off, int p, int bpp) { say("target %x %d %d;", (unsigned)off, p, bpp); }
void tnt2_set_clip(int x0, int y0, int x1, int y1) { say("clip %d %d %d %d;", x0, y0, x1, y1); }
void tnt2_copy_from(uint32_t s, int sp, int sx, int sy, int dx, int dy, int w, int h)
{ say("copy %x %d %d %d %d %d %d %d;", (unsigned)s, sp, sx, sy, dx, dy, w, h); }
int tnt2_sync(uint32_t us) { say("sync %u;", (unsigned)us); return sync_rc; }

rg_radeon_ctx rg_radeon;
const rg_device rg_radeon_win_device = { .name = "radeon" };   /* (radeon_glwin.c's: rg_radeon_win's window_dev, W2) */
int radeon_dead;
static int cp_running, cp_init_rc;
int radeon_cp_running(void) { return cp_running; }
uint32_t radeon_flip_seen(void) { return 41; }
int radeon_cp_abandon(void) { say("abandon;"); cp_running = 0; return 0; }
void radeon_engine_setup(int bpp, int pitch) { say("setup %d %d;", bpp, pitch); }
int radeon_cp_init(const uint32_t *pairs, uint32_t bytes) { say("cp %p %x;", (const void *)pairs, (unsigned)bytes); cp_running = !cp_init_rc; return cp_init_rc; }
void radeon_cp_reg(uint32_t reg, uint32_t v) { say("reg %x %u;", (unsigned)reg, (unsigned)v); }
void radeon_set_target(uint32_t off, int p, int bpp) { say("target %x %d %d;", (unsigned)off, p, bpp); }
void radeon_set_clip(int x0, int y0, int x1, int y1) { say("clip %d %d %d %d;", x0, y0, x1, y1); }
void radeon_copy_from(uint32_t s, int sp, int sx, int sy, int dx, int dy, int w, int h)
{ say("copy %x %d %d %d %d %d %d %d;", (unsigned)s, sp, sx, sy, dx, dy, w, h); }
int radeon_sync(uint32_t us) { say("sync %u;", (unsigned)us); return sync_rc; }

rg_r128_ctx rg_r128;
int r128_3d_stale;
static int cce_ring, cce_running, ring_rc;
int r128_cce_ring(void) { return cce_ring; }
int r128_cce_running(void) { return cce_running; }
uint32_t r128_flip_seen(void) { return 17; }
void r128_cce_stop(void) { say("stop;"); cce_ring = cce_running = 0; }
void r128_engine_setup(int bpp, int pitch) { say("setup %d %d;", bpp, pitch); }
int r128_cce_init_ring(const uint32_t *pairs, uint32_t bytes) { say("ring %p %x;", (const void *)pairs, (unsigned)bytes); cce_running = cce_ring = !ring_rc; return ring_rc; }
int r128_cce_init(const uint32_t *pairs) { say("pio %p;", (const void *)pairs); cce_running = 1; return 0; }
void r128_cce_reg(uint32_t reg, uint32_t v) { say("cce %x %u;", (unsigned)reg, (unsigned)v); }
void r128_wr(uint32_t reg, uint32_t v) { say("wr %x %u;", (unsigned)reg, (unsigned)v); }
void r128_set_target(uint32_t off, int p, int bpp) { say("target %x %d %d;", (unsigned)off, p, bpp); }
void r128_set_clip(int x0, int y0, int x1, int y1) { say("clip %d %d %d %d;", x0, y0, x1, y1); }
void r128_copy_from(uint32_t s, int sp, int sx, int sy, int dx, int dy, int w, int h)
{ say("copy %x %d %d %d %d %d %d %d;", (unsigned)s, sp, sx, sy, dx, dy, w, h); }
int r128_sync(uint32_t us) { say("sync %u;", (unsigned)us); return sync_rc; }

rg_savage_ctx rg_savage;
int savage_dead;
static int dma_on;
int savage_bci_dma_on(void) { return dma_on; }
void savage_bci_stop(void) { say("stop;"); dma_on = 0; }
int savage_engine_reset(void) { say("reset;"); return 0; }
int savage_bci_init(int cob) { say("bci %d;", cob); return 0; }
int savage_bci_dma(int on) { say("dma %d;", on); return 0; }
int savage_bci_gbd(uint32_t off, int stride, int bpp, uint32_t tile) { say("gbd %x %d %d %x;", (unsigned)off, stride, bpp, (unsigned)tile); return 0; }
void savage_3d_forget(void) { say("forget;"); }
void savage_set_target(uint32_t off, int p, int bpp) { say("target %x %d %d;", (unsigned)off, p, bpp); }
void savage_set_clip(int x0, int y0, int x1, int y1) { say("clip %d %d %d %d;", x0, y0, x1, y1); }
void savage_copy_from(uint32_t s, int sp, int sx, int sy, int dx, int dy, int w, int h)
{ say("copy %x %d %d %d %d %d %d %d;", (unsigned)s, sp, sx, sy, dx, dy, w, h); }
void savage_copy_from_tiled(uint32_t s, int sp, int sx, int sy, int dx, int dy, int w, int h)
{ say("tiled %x %d %d %d %d %d %d %d;", (unsigned)s, sp, sx, sy, dx, dy, w, h); }
int savage_sync(uint32_t us) { say("sync %u;", (unsigned)us); return sync_rc; }

/* ---- Surfaces ---------------------------------------------------------------------------------------------- */

static rg_screen scr(unsigned bpp, uint32_t off, int pitch, int w, int h)
{
    rg_screen s;
    memset(&s, 0, sizeof s);
    s.off = off, s.pitch_bytes = pitch, s.width = w, s.height = h, s.bpp = bpp;
    if (bpp == 16)
        s.rpos = 11, s.rsize = 5, s.gpos = 5, s.gsize = 6, s.bsize = 5;
    else
        s.rpos = 16, s.rsize = 8, s.gpos = 8, s.gsize = 8, s.bsize = 8;
    return s;
}
static rg_surface sf(uint32_t off, int pitch, int bpp, int w, int h)
{
    rg_surface s;
    s.off = off, s.pitch_bytes = pitch, s.bpp = bpp, s.width = w, s.height = h;
    return s;
}

/* ---- Each family ------------------------------------------------------------------------------------------- */

static void test_mga(void)
{
    const rg_win_hooks *k = &rg_mga_win;
    rg_surface b = sf(0x200000, 1280, 16, 640, 480);
    rg_screen d = scr(16, 0, 2048, 1024, 768);
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 640, 480, 100, 50), RG_PRESENT_ESTATE);
    rg_mga.active = 1, mga_mmio = (volatile uint8_t *)&b, mga.has_dstorg = 1;
    CLEAR();
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 640, 480, 600, 500), 0);    /* (trimmed by the screen: 424 x 268) */
    CHECK_STR(log_, "save;target 0 1024 16 0;clip 600 500 1024 768;copy 200000 640 0 0 600 500 424 268;restore;");
    d = scr(32, 0, 4096, 1024, 768);
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EFORMAT);
    d = scr(16, 32, 2048, 1024, 768);                                   /* (DSTORG on 64 bytes) */
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EALIGN);
    d = scr(16, 0, 1600 + 2, 801, 600);                                 /* (a pitch not of whole 32 pixels) */
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EALIGN);
    mga.has_dstorg = 0;                                                 /* (the G100: whole pixels) */
    d = scr(16, 32, 2048, 1024, 768);
    CLEAR();
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), 0);
    CHECK_STR(log_, "save;target 20 1024 16 0;clip 0 0 8 8;copy 200000 640 0 0 0 0 8 8;restore;");
    CLEAR();
    CHECK_EQ(k->present_fence(), 0);
    sync_rc = -1;
    CHECK_EQ(k->present_fence(), -1);
    sync_rc = 0;
    CHECK_STR(log_, "sync 50000;sync 50000;");
    CLEAR();
    k->resync();
    CHECK_STR(log_, "resync;");
    rg_mga.active = 0, mga_mmio = NULL;
}

static void test_tnt2(void)
{
    const rg_win_hooks *k = &rg_tnt2_win;
    rg_surface b = sf(0x300000, 2048, 32, 640, 480);
    rg_screen d = scr(32, 0x1000, 4096, 1024, 768);
    rg_tnt2.active = 1, rg_tnt2.bpp = 32;
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_ESTATE);   /* (not mapped) */
    tnt2_regs = (volatile uint32_t *)&b;
    CLEAR();
    CHECK_EQ(k->present_copy(&b, &d, -10, 5, 100, 50, 0, 0), 0);
    CHECK_STR(log_, "target 1000 4096 32;clip 10 0 100 50;copy 300000 2048 0 5 10 0 90 50;");
    d = scr(32, 0x1020, 4096, 1024, 768);                               /* (an offset not on 64 bytes) */
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EALIGN);
    d = scr(32, 0, 3200 + 32, 808, 600);                                /* (a pitch not of 64 bytes) */
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EALIGN);
    d = scr(16, 0, 2048, 1024, 768);
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EFORMAT);
    CLEAR();
    CHECK_EQ(k->present_fence(), 0);
    CHECK_STR(log_, "sync 50000;");
    tnt2.arch = 10;
    CLEAR();
    k->resync();
    CHECK_STR(log_, "accel;3d;");
    tnt2.arch = 40;                                                     /* (Curie: its back end's to start) */
    CLEAR();
    k->resync();
    CHECK_STR(log_, "accel;");
    accel_rc = -1, tnt2.arch = 4;
    CLEAR();
    k->resync();
    CHECK_STR(log_, "accel;");
    accel_rc = 0;
    rg_tnt2.active = 0, tnt2_regs = NULL;
}

static void test_radeon(void)
{
    const rg_win_hooks *k = &rg_radeon_win;
    rg_surface b = sf(0x400000, 1280, 16, 640, 480);
    rg_screen d = scr(16, 0, 2048, 1024, 768);
    rg_radeon.active = 1, rg_radeon.bpp = 16, rg_radeon.pitch_bytes = 1280;
    CLEAR();
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 640, 480, 384, 0), 0);
    CHECK_STR(log_, "target 0 2048 16;clip 384 0 1024 480;copy 400000 1280 0 0 384 0 640 480;");
    d = scr(16, 0x203, 2048, 1024, 768);                                /* (an offset of half a pixel) */
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EALIGN);
    d = scr(16, 0x200, 1600, 800, 600);                                 /* (the pitch: 64-byte units) */
    CLEAR();
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), 0);
    CHECK_STR(log_, "target 200 1600 16;clip 0 0 8 8;copy 400000 1280 0 0 0 0 8 8;");
    d = scr(16, 0, 1600 + 2, 801, 600);
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EALIGN);
    d = scr(16, 0, 16384, 8192, 64);                                    /* (a pitch past 255 x 64 bytes) */
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EALIGN);
    d = scr(16, 0x3FE, 16320, 8160, 64);                                /* (511 pixels of the offset in x: past */
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 7700, 0), RG_PRESENT_ERANGE);  /* the scissors' 8191) */
    radeon_dead = 1;
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_ESTATE);
    radeon_dead = 0;
    /* (W2) 32 bits: copied as pairs of 16-bit pixels (the same bytes: x and the width doubled, the pitches kept) */
    b = sf(0x400000, 2560, 32, 640, 480);
    d = scr(32, 0, 3200, 800, 600);
    CLEAR();
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 640, 480, 120, 80), 0);
    CHECK_STR(log_, "target 0 3200 16;clip 240 80 1520 560;copy 400000 2560 0 0 240 80 1280 480;");
    CLEAR();
    CHECK_EQ(k->present_copy(&b, &d, 10, 20, 30, 40, 130, 100), 0);   /* (a rectangle of it) */
    CHECK_STR(log_, "target 0 3200 16;clip 260 100 320 140;copy 400000 2560 20 20 260 100 60 40;");
    d = scr(32, 0x3FC, 16320, 4080, 64);                                /* (doubled, past the scissors' 8191: */
    CLEAR();                                                            /* the 32-bit copy) */
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 4000, 0), 0);
    CHECK_STR(log_, "target 3fc 16320 32;clip 4000 0 4008 8;copy 400000 2560 0 0 4000 0 8 8;");
    setenv("DGL_RADEON_COPY32", "1", 1);                                /* (the A/B: the 32-bit copy) */
    d = scr(32, 0, 3200, 800, 600);
    CLEAR();
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 640, 480, 120, 80), 0);
    CHECK_STR(log_, "target 0 3200 32;clip 120 80 760 560;copy 400000 2560 0 0 120 80 640 480;");
    unsetenv("DGL_RADEON_COPY32");
    b = sf(0x400000, 1280, 16, 640, 480);
    /* resync: the CP abandoned, the 2D engine set up, the CP from a new ring, the flips' count given back */
    cp_running = 1;
    CLEAR();
    k->resync();
    CHECK_STR(log_, "abandon;setup 16 1280;cp (nil) 10000;reg 15e0 41;");
    cp_running = 0;                                                     /* (no ring at the open: registers) */
    CLEAR();
    k->resync();
    CHECK_STR(log_, "setup 16 1280;");
    CLEAR();
    CHECK_EQ(k->present_fence(), 0);
    CHECK_STR(log_, "sync 50000;");
    CHECK(k->window_dev == &rg_radeon_win_device);                      /* (W2: the window's own table) */
    rg_radeon.active = 0;
}

static void test_r128(void)
{
    const rg_win_hooks *k = &rg_r128_win;
    rg_surface b = sf(0x100000, 1280, 16, 640, 480);
    rg_screen d = scr(16, 0, 1280, 640, 480);
    rg_r128.active = 1, rg_r128.bpp = 16, rg_r128.pitch_bytes = 1280;
    CLEAR();
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 640, 480, 0, 0), 0);
    CHECK_STR(log_, "target 0 1280 16;clip 0 0 640 480;copy 100000 1280 0 0 0 0 640 480;");
    d = scr(16, 0, 1288, 644, 480);                                     /* (a pitch not of 8 pixels) */
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EALIGN);
    d = scr(16, 1, 1280, 640, 480);
    CHECK_EQ(k->present_copy(&b, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EALIGN);
    /* resync: from a ring as at the open; PIO when the ring won't start; the flips' count given back */
    cce_ring = cce_running = 1;
    CLEAR();
    k->resync();
    CHECK_STR(log_, "stop;setup 16 1280;ring (nil) 10000;cce 15e0 17;");
    CHECK_EQ(r128_3d_stale, 1);
    cce_ring = cce_running = 1, ring_rc = -1;
    CLEAR();
    k->resync();
    CHECK_STR(log_, "stop;setup 16 1280;ring (nil) 10000;pio (nil);cce 15e0 17;");
    ring_rc = 0, cce_ring = 0, cce_running = 1;                         /* (PIO at the open) */
    CLEAR();
    k->resync();
    CHECK_STR(log_, "stop;setup 16 1280;pio (nil);cce 15e0 17;");
    rg_r128.active = 0;
}

static void test_savage(void)
{
    const rg_win_hooks *k = &rg_savage_win;
    rg_surface back = sf(0x400000, 1280, 16, 640, 480), other = sf(0x500000, 1280, 16, 640, 480);
    rg_screen d = scr(16, 0x8, 2048, 1024, 768);
    rg_savage.active = 1, rg_savage.bpp = 16, rg_savage.pitch_bytes = 2048, rg_savage.back_off = 0x400000;
    CLEAR();
    CHECK_EQ(k->present_copy(&back, &d, 0, 0, 640, 480, 10, 20), 0);   /* (the tiled back) */
    CHECK_EQ(k->present_copy(&other, &d, 0, 0, 16, 16, 0, 0), 0);      /* (a linear surface) */
    CHECK_STR(log_, "target 8 2048 16;clip 10 20 650 500;tiled 400000 1280 0 0 10 20 640 480;"
                    "target 8 2048 16;clip 0 0 16 16;copy 500000 1280 0 0 0 0 16 16;");
    d = scr(16, 0x4, 2048, 1024, 768);                                  /* (the target on 8 bytes) */
    CHECK_EQ(k->present_copy(&back, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_EALIGN);
    d = scr(16, 0, 16384, 8192, 5000);                                  /* (12-bit coordinates) */
    CHECK_EQ(k->present_copy(&back, &d, 0, 0, 8, 8, 4090, 0), RG_PRESENT_ERANGE);
    savage_dead = 1;
    CHECK_EQ(k->present_copy(&back, &d, 0, 0, 8, 8, 0, 0), RG_PRESENT_ESTATE);
    savage_dead = 0;
    dma_on = 1;
    CLEAR();
    k->resync();
    CHECK_STR(log_, "stop;reset;bci 1;dma 1;gbd 0 1024 16 0;forget;");
    CLEAR();
    k->resync();                                                        /* (the window, no DMA) */
    CHECK_STR(log_, "stop;reset;bci 1;gbd 0 1024 16 0;forget;");
    rg_savage.active = 0;
}

int unit_main(void)
{
    test_mga();
    test_tnt2();
    test_radeon();
    test_r128();
    test_savage();
    return 0;
}
