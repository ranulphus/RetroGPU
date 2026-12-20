/* GLOS's 3dlabs module's attach (hal/src/rg/3dlabs_attach.c; docs/3dlabs.md, "The attach") on the host: the card found
 * by its PCI configuration (a model of bench E's: 104C:3D07 at 02:04.0, BARs e6000000, e5800000, e5000000; reads only,
 * a write to CFCh counted as a failure), region 0 an array (MemConfig a6002021: 4 MB; the FIFO's room 258), the 2D's
 * graphics registers into test_pm2_2d.c's model of the rectangle primitive (pm2model.h). It checks the PCI ids, the
 * pitch rule (TI's table), every refusal and that each leaves nothing mapped, the drawing through the device's hooks
 * alone at 8, 15, 16, 24 and 32 bits with the screen at the memory's start and 192 KB in, through BAR2 and BAR1,
 * against tests/hal/sw2d.c (surfaces' offsets counted from the screen), a target the engine can't address (skipped,
 * counted, nothing drawn), the cursor's hooks, and the detach (the mapping gone, the cursor hidden, safe twice); and a
 * stuck engine (2026-12-20): no hook, sync or detach writing the FIFO, the waits bounded with the clock standing still
 * too. Whether the chip does what the model says is PATTACH's to say, on bench E. */
#include "unit.h"
#include <stdint.h>
#include <stdlib.h>

#define PM2_IO
#include "3dlabs/pm2.h"
#include "rg/device.h"
#include "rg/3dlabs_dev.h"
#include "mga/sys.h"
#include "sw2d.h"

static uint32_t r0mem[0x10000 / 4];             /* region 0's first 64 KB */
#define PM2MODEL_R0 r0mem
#include "pm2model.h"

/* ---- PCI: one card at 02:04.0 (bus 2, device 4), function 0 */
#define BAR0 0xE6000000u
#define BAR1 0xE5800000u
#define BAR2 0xE5000000u
static uint32_t cfg[64], cf8;
static int pci_writes;
static uint32_t card_id = 0x3D07104Cu;

static void card_reset(void)
{
    memset(cfg, 0, sizeof cfg);
    cfg[0] = card_id;
    cfg[1] = 0x02000007u;                       /* (I/O, memory, bus mastering as the BIOS left them) */
    cfg[2] = 0x03000001u;                       /* (class 030000, revision 01) */
    cfg[4] = BAR0, cfg[5] = BAR1, cfg[6] = BAR2;
    memset(r0mem, 0, sizeof r0mem);
    r0mem[PM2_R0_IN_FIFO_SPACE >> 2] = 258;
    r0mem[PM2_R0_MEM_CONFIG >> 2] = 0xA6002021u;
    r0mem[PM2_R0_CHIP_CONFIG >> 2] = 0x24;      /* (the SVGA off: a mode of the layer's or GLOS's) */
}

void sys_outl(uint16_t port, uint32_t v)
{
    if (port == 0xCF8)
        cf8 = v;
    else
        pci_writes++;
}
uint32_t sys_inl(uint16_t port)
{
    if (port != 0xCFC || !(cf8 & 0x80000000u))
        return 0xFFFFFFFFu;
    if (((cf8 >> 16) & 0xFF) != 2 || ((cf8 >> 11) & 31) != 4 || ((cf8 >> 8) & 7))
        return 0xFFFFFFFFu;
    return cfg[(cf8 & 0xFC) >> 2];
}

/* ---- The port's mapping: region 0 only (the attach never maps the frame buffer) */
static int maps, unmaps, map_refuse, fb_maps;
volatile void *sys_map_phys(uint32_t phys, uint32_t size)
{
    if (phys == BAR0 && size == PM2_R0_MAP_BYTES && !map_refuse) {
        maps++;
        return r0mem;
    }
    if (phys == BAR1 || phys == BAR2)
        fb_maps++;
    return NULL;
}
void sys_unmap_phys(volatile void *p, uint32_t size)
{
    (void)size;
    if (p == r0mem)
        unmaps++;
}
static uint32_t now_us;
static int clock_still;                         /* (GLOS's ticks with interrupts off: the clock standing still) */
uint32_t sys_time_us(void) { return clock_still ? now_us : (now_us += 7); }
void sys_delay_us(uint32_t us) { now_us += us; }
void *sys_alloc(uint32_t bytes) { return calloc(1, bytes); }
void sys_free(void *p) { free(p); }

/* ---- What the layer calls besides (fifo.c, chip.c, dma.c's faces) */
pm2_chip pm2;
int pm2_dead;
void (*pm2_trace)(const char *step, uint32_t a, uint32_t b);
static uint8_t dac[256];
uint8_t pm2_dac_read(uint8_t index) { return dac[index]; }
void pm2_dac_write(uint8_t index, uint8_t value) { dac[index] = value; }
static int sync_fails, syncs, forgets;
int pm2_sync(uint32_t timeout_us)
{
    (void)timeout_us;
    syncs++;
    if (sync_fails)
        pm2_dead = 1;
    return pm2_dead ? -1 : 0;
}
int pm2_fifo_wait(unsigned n) { (void)n; return pm2_dead ? -1 : 0; }
void pm2_fifo_forget(void) { forgets++; }
uint32_t pm2_error_flags(int clear) { (void)clear; return 0; }
int pm2_idle(void) { return !pm2_dead && g.mode == 0; }
int pm2_dma_on;
uint32_t *pm2_dma_buf, pm2_dma_wp, pm2_dma_hdr, pm2_dma_last;
#include "../../hal/src/3dlabs/engine2d.c"
#include "../../hal/src/3dlabs/cursor.c"
#include "../../hal/src/rg/3dlabs_attach.c"

/* ---- The cases */
static uint8_t *shadow;
static int bpp, bpp_b, bits_px;
static uint32_t dev_base;
static unsigned seed = 11;

typedef struct {
    uint32_t off;
    int w, h, pitch_px;
    sw_surf s;
} surface;
static surface su[4];

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}
static int rint_(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }
static uint32_t rpix(void)
{
    uint32_t v = (rnd(65536) << 16) ^ rnd(65536);
    if (bits_px == 24 && rnd(4) == 0)
        return (v & 0xFFu) * 0x010101u;
    return bits_px == 8 ? v & 0xFF : bits_px == 15 ? v & 0x7FFF : bits_px == 16 ? v & 0xFFFF
                        : bits_px == 24 ? v & 0xFFFFFF : v;
}

static rg_surface rg_of(const surface *t)
{
    rg_surface r;
    r.off = t->off - dev_base, r.pitch_bytes = t->pitch_px * bpp_b, r.bpp = bits_px, r.width = t->w, r.height = t->h;
    return r;
}

static rg_attach screen_at(uint32_t aperture, uint32_t off, uint32_t pitch, uint32_t w, uint32_t h, uint32_t b)
{
    rg_attach a;
    memset(&a, 0, sizeof a);
    a.size = sizeof a, a.phys = aperture + off, a.fb = vram + off;
    a.pitch_bytes = pitch, a.width = w, a.height = h, a.bpp = b;
    return a;
}

static void aim(const rg_device *d, surface *t)
{
    const rg_surface r = rg_of(t);
    int x0, y0;
    d->target(&r);
    if (rnd(3) == 0)
        x0 = 0, y0 = 0, t->s.cx1 = t->w, t->s.cy1 = t->h;
    else
        x0 = rint_(0, t->w - 2), y0 = rint_(0, t->h - 2), t->s.cx1 = rint_(x0 + 1, t->w),
        t->s.cy1 = rint_(y0 + 1, t->h);
    t->s.cx0 = x0, t->s.cy0 = y0;
    d->clip(t->s.cx0, t->s.cy0, t->s.cx1, t->s.cy1);
}

static void op(const rg_device *d, int k)
{
    static uint8_t bits[8192], px[150 * 60 * 4];
    surface *t = &su[rnd(4)], *f = &su[rnd(4)];
    int x, y, w, h, sx, sy, i, stride;
    aim(d, t);
    switch (k) {
    case 0:
        x = rint_(-20, t->w), y = rint_(-20, t->h), w = rint_(1, 200), h = rint_(1, 150);
        i = (int)rpix();
        d->fill(x, y, w, h, (uint32_t)i);
        sw_fill(&t->s, x, y, w, h, (uint32_t)i);
        break;
    case 1:
        w = rint_(1, t->w / 2), h = rint_(1, t->h / 2), sx = rint_(0, t->w - w), sy = rint_(0, t->h - h);
        if (rnd(2))
            x = sx + rint_(-w / 2, w / 2), y = sy + rint_(-h / 2, h / 2);
        else
            x = rint_(-10, t->w - 1), y = rint_(-10, t->h - 1);
        d->copy(sx, sy, x, y, w, h);
        sw_copy(&t->s, x, y, &t->s, sx, sy, w, h);
        break;
    case 2: {
        rg_surface r = rg_of(f);
        if (f == t)
            break;
        w = rint_(1, f->w), h = rint_(1, f->h), sx = rint_(0, f->w - w), sy = rint_(0, f->h - h);
        x = rint_(-10, t->w - 1), y = rint_(-10, t->h - 1);
        d->copy_from(&r, sx, sy, x, y, w, h);
        sw_copy(&t->s, x, y, &f->s, sx, sy, w, h);
        break;
    }
    case 3: {
        static const int ws[] = { 1, 7, 8, 9, 31, 32, 33, 64, 65, 100 };
        const int tr = (int)rnd(2);
        const uint32_t fg = rpix(), bg = rpix();
        w = ws[rnd(10)], h = rint_(1, 40), stride = (w + 7) / 8 + (int)rnd(3);
        for (i = 0; i < stride * h; i++)
            bits[i] = (uint8_t)rnd(256);
        x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
        d->mono(x, y, w, h, bits, stride, fg, bg, tr ? RG_MONO_TRANSPARENT : 0);
        sw_mono(&t->s, x, y, w, h, bits, stride, fg, bg, tr);
        break;
    }
    default:
        w = rint_(1, 150), h = rint_(1, 60);
        for (i = 0; i < w * h * bpp_b; i++)
            px[i] = (uint8_t)rnd(256);
        x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
        d->image(x, y, w, h, px, w * bpp_b);
        sw_image(&t->s, x, y, w, h, px, w * bpp_b);
        break;
    }
}

static void place(surface *t, uint32_t off, int w, int h, int pitch_px)
{
    t->off = off, t->w = w, t->h = h, t->pitch_px = pitch_px;
    t->s.mem = shadow + off, t->s.pitch_px = pitch_px, t->s.bpp = bpp;
}

static int same(const char *what)
{
    uint32_t a;
    if (!memcmp(vram, shadow, VRAM))
        return 1;
    for (a = 0; a < VRAM && vram[a] == shadow[a]; a++)
        ;
    fprintf(stderr, "  %s at %d bits: byte %lx is %02x, want %02x\n", what, bits_px, (unsigned long)a, vram[a],
            shadow[a]);
    return 0;
}

/* One depth: attached at base through the aperture, the cases through the hooks, the bad target, the detach */
static void depth(int b, uint32_t base, uint32_t aperture)
{
    const rg_device *d;
    rg_caps c;
    rg_info inf;
    rg_surface s, bad;
    uint32_t off, pitch, sk, rf;
    int i, k, maps0;
    bits_px = b, bpp = b == 15 ? 16 : b, bpp_b = bpp / 8;
    memset(vram, 0, VRAM), memset(shadow, 0, VRAM), memset(&g, 0, sizeof g);
    card_reset();
    pitch = rg_3dlabs_pitch_bytes(640, (uint32_t)b);
    CHECK_EQ(pitch, 640u * (uint32_t)bpp_b);
    maps0 = maps;
    {
        const rg_attach a = screen_at(aperture, base, pitch, 640, 480, (uint32_t)b);
        d = rg_3dlabs_attach(&a);
    }
    CHECK(d != NULL);
    if (!d) {
        fprintf(stderr, "  %d bits at %lx: %s\n", b, (unsigned long)base, rg_3dlabs_attach_why());
        return;
    }
    CHECK_EQ(maps, maps0 + 1);
    CHECK_EQ(fb_maps, 0);
    CHECK_EQ(pci_writes, 0);
    CHECK_EQ(strcmp(rg_3dlabs_attach_why(), "attached"), 0);
    CHECK_EQ(strcmp(d->name, "3dlabs"), 0);
    CHECK_EQ(d->flags, 0u);
    CHECK(d->target && d->clip && d->fill && d->copy && d->copy_from && d->image && d->mono && d->sync && d->idle
          && d->caps && d->info && d->surface && d->cursor_load && d->cursor_colours && d->cursor_show
          && d->cursor_move);
    CHECK(!d->open && !d->close && !d->modes && !d->swap && !d->probe && !d->read);
    d->caps(&c), d->info(&inf);
    CHECK_EQ(c.vram_bytes, 4u << 20);           /* (MemConfig's 2 banks) */
    CHECK_EQ(c.cursor, 1);
    CHECK_EQ(inf.device_id, 0x3D07u);
    CHECK_EQ(inf.fb_phys, aperture);
    CHECK_EQ(inf.mmio_phys, BAR0);
    CHECK_EQ(inf.display_width, 640);
    CHECK_EQ(d->surface(RG_SURF_FRONT, &s), 0);
    CHECK_EQ(s.off, 0u);
    CHECK_EQ(s.pitch_bytes, (int)pitch);
    CHECK_EQ(s.bpp, b);
    CHECK_EQ(d->surface(RG_SURF_BACK, &s), -1);
    CHECK_EQ(g.rpixel, bpp == 8 ? 0u : bpp == 16 ? 1u : bpp == 24 ? 4u : 2u);
    CHECK_EQ(g.wbase, base / (uint32_t)bpp_b);
    /* the screen at base, three surfaces after it (two widths of the table: 320, 512) */
    dev_base = base;
    place(&su[0], base, 640, 480, 640);
    off = base + pitch * 480u;
    place(&su[1], off, 300, 200, 320);
    off += 320u * 200u * (uint32_t)bpp_b;
    place(&su[2], off, 500, 120, 512);
    off += 512u * 120u * (uint32_t)bpp_b;
    place(&su[3], off, 200, 100, 320);
    for (k = 0; k < 5; k++)
        for (i = 0; i < 40; i++)
            op(d, k);
    for (i = 0; i < 200; i++)
        op(d, (int)rnd(5));
    CHECK_EQ(d->sync(), 0);
    CHECK_EQ(g.mode, 0);
    CHECK_EQ(bad_writes, 0);
    CHECK(same("the cases"));
    rg_3dlabs_attach_skips(&sk, &rf);
    CHECK_EQ(sk, 0u);
    CHECK_EQ(rf, 0u);
    /* targets the engine can't address: drawing skipped and counted, nothing drawn; a good one draws again */
    bad = rg_of(&su[2]);
    bad.pitch_bytes = 600 * bpp_b;              /* (no 600 in TI's table) */
    d->target(&bad);
    d->fill(0, 0, 100, 10, rpix());
    d->copy(0, 0, 5, 5, 10, 10);
    bad = rg_of(&su[2]);
    bad.off += 4;                               /* (not 8-byte aligned) */
    d->target(&bad);
    d->fill(0, 0, 100, 10, rpix());
    bad = rg_of(&su[2]);
    bad.off = (VRAM - dev_base) - 1024u;        /* (past the card's memory) */
    d->target(&bad);
    d->image(0, 0, 1, 1, vram, 4);
    bad = rg_of(&su[0]);
    bad.off = 0u - dev_base - 8u;               /* (before the card's memory: wraps) */
    d->target(&bad);
    d->mono(0, 0, 8, 1, vram, 1, 1, 0, 0);
    rg_3dlabs_attach_skips(&sk, &rf);
    CHECK_EQ(sk, 5u);
    CHECK_EQ(rf, 4u);
    CHECK(same("the bad targets"));
    aim(d, &su[1]);
    op(d, 0);
    {                                           /* (a source of another depth: skipped) */
        rg_surface other = rg_of(&su[2]);
        other.bpp = bpp == 8 ? 16 : 8;
        d->copy_from(&other, 0, 0, 0, 0, 10, 10);
    }
    rg_3dlabs_attach_skips(&sk, &rf);
    CHECK_EQ(sk, 6u);
    CHECK(same("a good target after the bad"));
    /* the cursor: shown by the hooks, hidden by the detach */
    CHECK_EQ(d->cursor_load(0, vram, vram + 512), 0);
    d->cursor_colours(0xFF0000u, 0x0000FFu);
    d->cursor_move(-10, 20);
    d->cursor_show(1);
    CHECK_EQ(dac[PM2_DAC_CURSOR_CONTROL] & 0x43, 0x42);
    CHECK_EQ(r0mem[PM2_R0_DAC_CURSOR_XL >> 2], 54u);
    CHECK_EQ(r0mem[PM2_R0_DAC_CURSOR_YL >> 2], 84u);
    CHECK_EQ(d->idle(), 1);
    rg_3dlabs_detach();
    CHECK_EQ(unmaps, maps);
    CHECK_EQ(dac[PM2_DAC_CURSOR_CONTROL] & 3, 0);
    CHECK_EQ(strcmp(rg_3dlabs_attach_why(), "detached"), 0);
    CHECK(pm2.r0 == NULL);
    rg_3dlabs_detach();                         /* (safe twice) */
    CHECK_EQ(unmaps, maps);
    d->fill(0, 0, 10, 10, 1);                   /* (after the detach: nothing, no fault) */
    CHECK(same("after the detach"));
    CHECK_EQ(pci_writes, 0);
}

/* (2026-12-20) A stuck engine: the graphics processor active for good (FIFODiscon bit 31) after the device's last Sync,
   as a killed program can leave it. The sync, the target, every drawing hook and the detach: nothing written to the
   FIFO and no Sync sent, each call counted (rg_3dlabs_attach_stuck), the sync -1, pm2_dead set, the wait GUARD_US when
   the device had nothing going; the cursor's RAMDAC still written; the next attach afresh. The device's own work going
   into a FIFO with no room that never drains: refused after the wait. The clock standing still: the waits end by
   their reads. */
static void stuck_engine(void)
{
    const rg_device *d;
    rg_attach a;
    rg_surface s;
    unsigned long w0;
    uint32_t t0;
    int y0;
    static uint8_t bits[2 * 16], px[16 * 16 * 2];
    bits_px = bpp = 16, bpp_b = 2;
    memset(vram, 0, VRAM), memset(&g, 0, sizeof g);
    card_reset();
    a = screen_at(BAR2, 0, 1280, 640, 480, 16);
    d = rg_3dlabs_attach(&a);
    CHECK(d != NULL);
    if (!d)
        return;
    CHECK_EQ(d->surface(RG_SURF_FRONT, &s), 0);
    d->target(&s);
    d->fill(0, 0, 10, 10, 0x1234u);
    CHECK_EQ(d->sync(), 0);
    CHECK_EQ(rg_3dlabs_attach_stuck(), 0u);

    r0mem[PM2_R0_FIFO_DISCON >> 2] |= 0x80000000u;
    w0 = pm2model_gwrites, y0 = syncs, t0 = now_us;
    CHECK_EQ(d->sync(), -1);
    CHECK(now_us - t0 >= GUARD_US && now_us - t0 < GUARD_US + 1000u);
    CHECK_EQ(pm2_dead, 1);
    d->target(&s);
    d->fill(0, 0, 10, 10, 0x4321u);
    d->copy(0, 0, 20, 20, 10, 10);
    d->copy_from(&s, 0, 0, 40, 40, 10, 10);
    d->image(100, 100, 16, 16, px, 32);
    d->mono(0, 50, 16, 16, bits, 2, 0xFFFFu, 0u, 0);
    CHECK_EQ(d->sync(), -1);
    CHECK_EQ(pm2model_gwrites, w0);
    CHECK_EQ(syncs, y0);
    CHECK_EQ(rg_3dlabs_attach_stuck(), 8u);
    d->cursor_move(5, 6);                       /* (the RAMDAC's registers: not the FIFO's) */
    CHECK_EQ(r0mem[PM2_R0_DAC_CURSOR_XL >> 2], 69u);
    rg_3dlabs_detach();
    CHECK_EQ(pm2model_gwrites, w0);
    CHECK_EQ(syncs, y0);
    CHECK_EQ(unmaps, maps);

    /* The next attach afresh, then its own work going into a FIFO with no room that never drains */
    card_reset();
    d = rg_3dlabs_attach(&a);
    CHECK(d != NULL);
    if (!d)
        return;
    CHECK_EQ(pm2_dead, 0);
    CHECK_EQ(rg_3dlabs_attach_stuck(), 0u);
    d->target(&s);
    w0 = pm2model_gwrites;
    d->fill(0, 0, 10, 10, 0x1111u);
    CHECK(pm2model_gwrites > w0);
    r0mem[PM2_R0_IN_FIFO_SPACE >> 2] = 0;
    w0 = pm2model_gwrites, y0 = syncs, t0 = now_us;
    d->copy(0, 0, 20, 20, 10, 10);
    CHECK(now_us - t0 >= GUARD_US && now_us - t0 < GUARD_US + 1000u);
    CHECK_EQ(rg_3dlabs_attach_stuck(), 1u);
    CHECK_EQ(d->sync(), -1);
    rg_3dlabs_detach();
    CHECK_EQ(pm2model_gwrites, w0);
    CHECK_EQ(syncs, y0);

    /* The detach with its own work going on a stuck engine: SYNC_US by reads, no Sync */
    card_reset();
    d = rg_3dlabs_attach(&a);
    CHECK(d != NULL);
    if (!d)
        return;
    d->target(&s);
    d->fill(0, 0, 10, 10, 0x2222u);
    r0mem[PM2_R0_FIFO_DISCON >> 2] |= 0x80000000u;
    w0 = pm2model_gwrites, y0 = syncs, t0 = now_us;
    rg_3dlabs_detach();
    CHECK(now_us - t0 >= SYNC_US && now_us - t0 < SYNC_US + 1000u);
    CHECK_EQ(pm2model_gwrites, w0);
    CHECK_EQ(syncs, y0);
    CHECK_EQ(rg_3dlabs_attach_stuck(), 1u);

    /* The clock standing still: the sync's wait ends by its looks (twice GUARD_US of them at most) */
    card_reset();
    d = rg_3dlabs_attach(&a);
    CHECK(d != NULL);
    if (!d)
        return;
    r0mem[PM2_R0_FIFO_DISCON >> 2] |= 0x80000000u;
    clock_still = 1;
    y0 = syncs;
    CHECK_EQ(d->sync(), -1);
    CHECK_EQ(syncs, y0);
    rg_3dlabs_detach();
    clock_still = 0;
    CHECK_EQ(syncs, y0);
    CHECK_EQ(unmaps, maps);
    CHECK_EQ(pci_writes, 0);
}

/* Each must refuse, say why and leave nothing mapped */
static void refused(const char *what, const rg_attach *a)
{
    const rg_device *d = rg_3dlabs_attach(a);
    CHECK(d == NULL);
    CHECK(rg_3dlabs_attach_why() && *rg_3dlabs_attach_why() && strcmp(rg_3dlabs_attach_why(), "attached"));
    CHECK_EQ(unmaps, maps);
    if (d) {
        fprintf(stderr, "  %s: attached\n", what);
        rg_3dlabs_detach();
    }
}

static void refusals(void)
{
    rg_attach a;
    card_reset();
    refused("no screen", NULL);
    a = screen_at(BAR2, 0, 1280, 640, 480, 16);
    a.size = 8;
    refused("an older rg_attach", &a);
    a = screen_at(BAR2, 0, 1280, 640, 480, 12);
    refused("12 bits", &a);
    a = screen_at(BAR2, 0, 4096, 2100, 480, 16);
    refused("2100 wide", &a);
    a = screen_at(BAR2, 0, 1278, 639, 480, 16);
    refused("half pixels", &a);
    a = screen_at(BAR2, 0, 1280, 641, 480, 16);
    refused("short of the width", &a);
    a = screen_at(BAR2, 0, 1200, 600, 480, 16);
    refused("a pitch not in TI's table", &a);
    CHECK(strstr(rg_3dlabs_attach_why(), "TI's table") != NULL);
    a = screen_at(BAR2, 4, 1280, 640, 480, 16);
    refused("not 8-byte aligned", &a);
    a = screen_at(BAR2, 8, 1920, 640, 480, 24);
    refused("24 bits, not a whole pixel in", &a);
    a = screen_at(BAR0, 0, 1280, 640, 480, 16);
    refused("region 0's address", &a);
    a = screen_at(BAR2, 0x380000u, 1280, 640, 480, 16);
    refused("past the 4 MB", &a);
    a = screen_at(BAR2, 0, 1280, 640, 480, 16);
    a.vram_bytes = 512u << 10;                  /* (the caller's figure, smaller than the screen) */
    refused("past the caller's memory", &a);
    a = screen_at(BAR2, 0, 1280, 640, 480, 16);
    card_id = 0x00093D3Du;                      /* (the Permedia 2v: not the attach's) */
    card_reset();
    refused("a Permedia 2v", &a);
    CHECK(strstr(rg_3dlabs_attach_why(), "no Permedia 2 (") != NULL);
    card_id = 0x3D07104Cu;
    card_reset();
    cfg[1] = 0x02000005u;                       /* (memory decoding off) */
    refused("memory decoding off", &a);
    card_reset();
    map_refuse = 1;
    refused("region 0's map refused", &a);
    map_refuse = 0;
    r0mem[PM2_R0_MEM_CONFIG >> 2] = 0xFFFFFFFFu;
    refused("region 0 all ones", &a);
    card_reset();
    r0mem[PM2_R0_RESET_STATUS >> 2] = 0x80000000u;
    refused("a reset under way", &a);
    card_reset();
    r0mem[PM2_R0_APERTURE_TWO >> 2] = 1;        /* (byte swapped) */
    refused("BAR2's aperture swapped", &a);
    card_reset();
    r0mem[PM2_R0_DMA_COUNT >> 2] = 5;
    refused("a DMA transfer counted", &a);
    CHECK(strstr(rg_3dlabs_attach_why(), "busy") != NULL);
    card_reset();
    r0mem[PM2_R0_FIFO_DISCON >> 2] = 0x80000000u;
    refused("the processor active", &a);
    {                                           /* (2026-12-20: the clock standing still, GLOS's ticks with interrupts
                                                   off: the wait ends by its looks, nothing written) */
        const unsigned long w0 = pm2model_gwrites;
        clock_still = 1;
        refused("the processor active, the clock still", &a);
        clock_still = 0;
        CHECK(strstr(rg_3dlabs_attach_why(), "busy") != NULL);
        CHECK_EQ(pm2model_gwrites, w0);
    }
    card_reset();
    r0mem[PM2_R0_IN_FIFO_SPACE >> 2] = 100;
    refused("the FIFO not empty", &a);
    card_reset();
    sync_fails = 1;
    refused("no Sync", &a);
    sync_fails = 0;
    CHECK_EQ(pm2_dead, 0);                      /* (the next attach starts afresh) */
    CHECK_EQ(pci_writes, 0);
    CHECK_EQ(fb_maps, 0);
}

int unit_main(void)
{
    vram = calloc(1, VRAM), shadow = calloc(1, VRAM);
    /* the ids and the pitch rule */
    CHECK_EQ(rg_3dlabs_pci_match(0x104C, 0x3D07), 1);
    CHECK_EQ(rg_3dlabs_pci_match(0x3D3D, 0x0007), 1);
    CHECK_EQ(rg_3dlabs_pci_match(0x3D3D, 0x0009), 0);
    CHECK_EQ(rg_3dlabs_pci_match(0x5333, 0x8A01), 0);
    CHECK_EQ(rg_3dlabs_pitch_ok(640, 8), 1);
    CHECK_EQ(rg_3dlabs_pitch_ok(600, 8), 0);
    CHECK_EQ(rg_3dlabs_pitch_ok(1280, 15), 1);
    CHECK_EQ(rg_3dlabs_pitch_ok(1600, 16), 1);  /* (800) */
    CHECK_EQ(rg_3dlabs_pitch_ok(2304, 16), 1);  /* (1152) */
    CHECK_EQ(rg_3dlabs_pitch_ok(2400, 16), 0);  /* (1200: not in the table) */
    CHECK_EQ(rg_3dlabs_pitch_ok(1920, 24), 1);
    CHECK_EQ(rg_3dlabs_pitch_ok(1918, 24), 0);
    CHECK_EQ(rg_3dlabs_pitch_ok(3072, 24), 1);  /* (1024) */
    CHECK_EQ(rg_3dlabs_pitch_ok(4096, 32), 1);
    CHECK_EQ(rg_3dlabs_pitch_ok(8192, 32), 1);  /* (2048) */
    CHECK_EQ(rg_3dlabs_pitch_ok(1280, 12), 0);
    CHECK_EQ(rg_3dlabs_pitch_ok(0, 16), 0);
    CHECK_EQ(rg_3dlabs_pitch_bytes(640, 24), 1920u);
    CHECK_EQ(rg_3dlabs_pitch_bytes(600, 16), 1280u);
    CHECK_EQ(rg_3dlabs_pitch_bytes(1000, 32), 4096u);
    CHECK_EQ(rg_3dlabs_pitch_bytes(800, 15), 1600u);
    CHECK_EQ(rg_3dlabs_pitch_bytes(1280, 24), 3840u);
    CHECK_EQ(rg_3dlabs_pitch_bytes(2049, 8), 0u);
    CHECK_EQ(strcmp(rg_3dlabs_attach_why(), "never attached"), 0);
    refusals();
    /* every depth, the screen at the start and 192 KB in, both apertures */
    depth(8, 0, BAR2);
    depth(15, 0x30000u, BAR2);
    depth(16, 0, BAR2);
    depth(16, 0x30000u, BAR1);
    depth(24, 0, BAR2);
    depth(24, 0x30000u, BAR2);
    depth(32, 0x30000u, BAR1);
    depth(32, 0, BAR2);
    stuck_engine();
    /* attached again: the first detached */
    {
        rg_attach a;
        int m0;
        card_reset();
        a = screen_at(BAR2, 0, 1280, 640, 480, 16);
        CHECK(rg_3dlabs_attach(&a) != NULL);
        m0 = maps;
        a = screen_at(BAR2, 0, 2048, 1024, 768, 16);
        CHECK(rg_3dlabs_attach(&a) != NULL);
        CHECK_EQ(maps, m0 + 1);
        CHECK_EQ(unmaps, maps - 1);
        rg_3dlabs_detach();
        CHECK_EQ(unmaps, maps);
    }
    CHECK_EQ(pci_writes, 0);
    return 0;
}
