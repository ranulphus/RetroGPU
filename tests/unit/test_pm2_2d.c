/* The Permedia 2 layer's 2D (hal/src/3dlabs/engine2d.c; docs/3dlabs.md, PM1) against tests/hal/sw2d.c, on a model of
 * the rectangle primitive as the layer reads TI's and X.Org's descriptions: FBWindowBase + y x W + x in pixels (W
 * from FBReadMode's PP fields), FBSourceOffset the source's distance, a packed copy's rectangle in 32-bit words
 * clipped by PackedDataLimits to pixels, its source the destination's pixel + FBSourceOffset - the relative offset,
 * the scan's direction by IncreaseX/IncreaseY, block fills from FBBlockColor, flat ones from ConstantColor, a mask
 * word a scanline (bit 0 leftmost) against ConstantColor, host data a pixel a word. It checks the layer's own sums
 * (the clip's trimming, the offsets, the words, the counts) at 8, 16, 24 and 32 bits in every way it has; whether the
 * chip reads its registers so is the card's to say (PM2TWOD, PATTACH). At 24 bits (FBReadPixel 4, three bytes a
 * pixel) the model refuses what TI says the chip can't: a block fill of a colour whose three bytes differ, a packed
 * copy. */
#include "unit.h"
#include <stdint.h>
#include <stdlib.h>

#define PM2_IO
#include "3dlabs/pm2.h"
#include "mga/sys.h"
#include "sw2d.h"

#include "pm2model.h"

/* ---- What the layer calls besides */
pm2_chip pm2;
int pm2_dead;
void (*pm2_trace)(const char *step, uint32_t a, uint32_t b);
uint8_t pm2_dac_read(uint8_t index) { (void)index; return 0x10; }
void pm2_dac_write(uint8_t index, uint8_t value) { (void)index, (void)value; }
void pm2_palette_read(uint8_t rgb[768]) { memset(rgb, 0, 768); }
void pm2_palette_write(const uint8_t rgb[768]) { (void)rgb; }
uint8_t pm2_sr_read(uint8_t index) { (void)index; return 0; }
void pm2_sr_write(uint8_t index, uint8_t value) { (void)index, (void)value; }
uint8_t pm2_gr_read(uint8_t index) { (void)index; return 0; }
void pm2_gr_write(uint8_t index, uint8_t value) { (void)index, (void)value; }
int pm2_mclk_restore(void) { return 0; }
int pm2_ports_real(uint8_t *was, uint8_t *seen) { (void)was, (void)seen; return 1; }
uint32_t pm2_chip_config(void) { return PM2_CC_VGA_ENABLE; }
int pm2_vga_on(void) { return 1; }
int pm2_sync(uint32_t timeout_us) { (void)timeout_us; return 0; }
int pm2_fifo_wait(unsigned n) { (void)n; return 0; }
uint32_t pm2_error_flags(int clear) { (void)clear; return 0; }
static uint32_t now_us;
uint32_t sys_time_us(void) { return now_us += 7; }
void sys_delay_us(uint32_t us) { now_us += us; }
static uint8_t bda;
void *sys_real_ptr(uint16_t seg, uint16_t off) { (void)seg, (void)off; return &bda; }
int sys_rm_int(uint8_t intno, sys_rmregs *r) { (void)intno, (void)r; return 0; }
void *sys_alloc(uint32_t bytes) { return calloc(1, bytes); }
void sys_free(void *p) { free(p); }

/* (no DMA here: dma.c's face, idle) */
int pm2_dma_on;
uint32_t *pm2_dma_buf, pm2_dma_wp, pm2_dma_kicks, pm2_dma_waits;
uint16_t pm2_dma_pci_read_at_start, pm2_dma_pci_written_at_start, pm2_dma_pci_read_at_stop, pm2_dma_pci_written_at_stop;
int pm2_dma_room(uint32_t words) { (void)words; return 0; }
int pm2_dma_flush(int wait) { (void)wait; return 0; }
int pm2_dma_pending(void) { return 0; }
void pm2_dma_poke(void) {}
void pm2_dma_stop(void) {}
void pm2_dma_reset(void) {}
uint32_t pm2_bios_mem_config, pm2_bios_boot;
int pm2_bios_mem_known;
#include "../../hal/src/3dlabs/mode.c"
#include "../../hal/src/3dlabs/engine2d.c"

/* ---- PM2TWOD's cases on the model */
typedef struct {
    uint32_t off;
    int w, h, pitch_px;
    sw_surf s;
} surface;

static uint8_t *shadow;
static int bpp, bpp_b;
static surface su[4];
static unsigned seed = 7;

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}
static int rint_(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }
static uint32_t rpix(void)
{
    uint32_t v = (rnd(65536) << 16) ^ rnd(65536);
    if (bpp == 24 && rnd(4) == 0)               /* (a grey: the block fill's case at 24 bits) */
        return (v & 0xFFu) * 0x010101u;
    return bpp == 8 ? v & 0xFF : bpp == 16 ? v & 0xFFFF : bpp == 24 ? v & 0xFFFFFF : v;
}

static void target(surface *t)
{
    int x0, y0;
    CHECK_EQ(pm2_set_target(t->off, t->pitch_px * bpp_b, bpp), 0);
    if (rnd(3) == 0)
        x0 = 0, y0 = 0, t->s.cx1 = t->w, t->s.cy1 = t->h;
    else
        x0 = rint_(0, t->w - 2), y0 = rint_(0, t->h - 2), t->s.cx1 = rint_(x0 + 1, t->w),
        t->s.cy1 = rint_(y0 + 1, t->h);
    t->s.cx0 = x0, t->s.cy0 = y0;
    pm2_set_clip(t->s.cx0, t->s.cy0, t->s.cx1, t->s.cy1);
}

static void op(int k)
{
    static uint8_t bits[8192], px[150 * 60 * 4];
    surface *t = &su[rnd(4)], *f = &su[rnd(4)];
    int x, y, w, h, sx, sy, i, stride;
    target(t);
    switch (k) {
    case 0:
        x = rint_(-20, t->w), y = rint_(-20, t->h), w = rint_(1, 200), h = rint_(1, 150);
        i = (int)rpix();
        pm2_fill(x, y, w, h, (uint32_t)i);
        sw_fill(&t->s, x, y, w, h, (uint32_t)i);
        break;
    case 1:
        w = rint_(1, t->w / 2), h = rint_(1, t->h / 2), sx = rint_(0, t->w - w), sy = rint_(0, t->h - h);
        if (rnd(2))
            x = sx + rint_(-w / 2, w / 2), y = sy + rint_(-h / 2, h / 2);
        else
            x = rint_(-10, t->w - 1), y = rint_(-10, t->h - 1);
        pm2_copy(sx, sy, x, y, w, h);
        sw_copy(&t->s, x, y, &t->s, sx, sy, w, h);
        break;
    case 2:
        if (f == t)
            break;
        w = rint_(1, f->w), h = rint_(1, f->h), sx = rint_(0, f->w - w), sy = rint_(0, f->h - h);
        x = rint_(-10, t->w - 1), y = rint_(-10, t->h - 1);
        CHECK_EQ(pm2_copy_from(f->off, f->pitch_px * bpp_b, sx, sy, x, y, w, h), 0);
        sw_copy(&t->s, x, y, &f->s, sx, sy, w, h);
        break;
    case 3: {
        static const int ws[] = { 1, 7, 8, 9, 31, 32, 33, 64, 65, 100 };
        const unsigned fl = rnd(2) ? PM2_MONO_TRANSPARENT : 0;
        const uint32_t fg = rpix(), bg = rpix();
        w = ws[rnd(10)], h = rint_(1, 40), stride = (w + 7) / 8 + (int)rnd(3);
        for (i = 0; i < stride * h; i++)
            bits[i] = (uint8_t)rnd(256);
        x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
        pm2_mono(x, y, w, h, bits, stride, fg, bg, fl);
        sw_mono(&t->s, x, y, w, h, bits, stride, fg, bg, fl & PM2_MONO_TRANSPARENT);
        break;
    }
    default:
        w = rint_(1, 150), h = rint_(1, 60);
        for (i = 0; i < w * h * bpp_b; i++)
            px[i] = (uint8_t)rnd(256);
        x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
        pm2_image(x, y, w, h, px, w * bpp_b);
        sw_image(&t->s, x, y, w, h, px, w * bpp_b);
        break;
    }
}

static void place(surface *t, uint32_t off, int w, int h, int pitch_px)
{
    t->off = off, t->w = w, t->h = h, t->pitch_px = pitch_px;
    t->s.mem = shadow + off, t->s.pitch_px = pitch_px, t->s.bpp = bpp;
}

static void depth(int b, int flat, int packed, int src)
{
    uint32_t off;
    int i, k;
    bpp = b, bpp_b = b / 8;
    memset(vram, 0, VRAM), memset(shadow, 0, VRAM), memset(&g, 0, sizeof g);
    pm2_fill_flat(flat), pm2_copy_packed(packed), pm2_image_source_data(src);
    place(&su[0], 0, 640, 480, 640);
    off = 640u * 480u * (uint32_t)bpp_b;
    place(&su[1], off, 300, 200, 320);
    off += 320u * 200u * (uint32_t)bpp_b;
    place(&su[2], off, 500, 120, 512);
    off += 512u * 120u * (uint32_t)bpp_b;
    place(&su[3], off, 200, 100, 320);
    for (k = 0; k < 5; k++)
        for (i = 0; i < 40; i++)
            op(k);
    for (i = 0; i < 200; i++)
        op((int)rnd(5));
    /* the whole screen moved by a pixel or two each way (every packed alignment) */
    su[0].s.cx0 = su[0].s.cy0 = 0, su[0].s.cx1 = 640, su[0].s.cy1 = 480;
    CHECK_EQ(pm2_set_target(0, 640 * bpp_b, bpp), 0);
    pm2_set_clip(0, 0, 640, 480);
    pm2_copy(1, 0, 0, 0, 639, 480), sw_copy(&su[0].s, 0, 0, &su[0].s, 1, 0, 639, 480);
    pm2_copy(0, 0, 1, 0, 639, 480), sw_copy(&su[0].s, 1, 0, &su[0].s, 0, 0, 639, 480);
    pm2_copy(3, 2, 0, 0, 637, 478), sw_copy(&su[0].s, 0, 0, &su[0].s, 3, 2, 637, 478);
    pm2_copy(0, 0, 2, 1, 638, 479), sw_copy(&su[0].s, 2, 1, &su[0].s, 0, 0, 638, 479);
    CHECK_EQ(g.mode, 0);
    CHECK_EQ(bad_writes, 0);
    CHECK_EQ(memcmp(vram, shadow, VRAM), 0);
    if (memcmp(vram, shadow, VRAM)) {
        uint32_t a;
        for (a = 0; a < VRAM && vram[a] == shadow[a]; a++)
            ;
        fprintf(stderr, "  %d bits flat %d packed %d src %d: byte %lu is %02x, want %02x\n", b, flat, packed, src,
                (unsigned long)a, vram[a], shadow[a]);
    }
}

int unit_main(void)
{
    static const int depths[4] = { 8, 16, 24, 32 };
    int d, v;
    vram = calloc(1, VRAM), shadow = calloc(1, VRAM);
    pm2.r0 = (volatile uint32_t *)vram;
    for (d = 0; d < 4; d++)
        for (v = 0; v < 4; v++)                 /* (the defaults; flat fills; plain copies; FBSourceData) */
            depth(depths[d], v == 1, v != 2, v == 3);
    /* the refusals */
    CHECK_EQ(pm2_set_target(4, 1280, 16), -1);  /* (not a multiple of 8) */
    CHECK_EQ(pm2_set_target(0, 1200, 16), -1);  /* (600: no such width) */
    CHECK_EQ(pm2_set_target(0, 640, 24), -1);   /* (not whole pixels) */
    CHECK_EQ(pm2_set_target(8, 1920, 24), -1);  /* (not a whole pixel from the memory's start) */
    CHECK_EQ(pm2_set_target(24, 1920, 24), 0);
    CHECK_EQ(pm2_set_target(0, 1280, 15), -1);  /* (the engine's 15 is 16: the caller's to say) */
    CHECK_EQ(pm2_copy_from(4, 640, 0, 0, 0, 0, 1, 1), -1);
    CHECK_EQ(pm2_copy_from(8, 960, 0, 0, 0, 0, 1, 1), -1);
    CHECK_EQ(pm2_engine_init_at(0, 1920, 24), 0);
    CHECK_EQ(g.rpixel, 4);
    CHECK_EQ(g.wbase, 0);
    CHECK_EQ(pm2_engine_init_at(0x30000, 1600, 16), 0);
    CHECK_EQ(g.rpixel, 1);
    CHECK_EQ(g.wbase, 0x18000);
    CHECK_EQ(g.rmode, 0x065);                   /* (800: PP 5 4 1) */
    CHECK_EQ(pm2_engine_init_at(0, 1200, 16), -1);
    return 0;
}
