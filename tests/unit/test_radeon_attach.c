/* GLOS's radeon module's attach (hal/src/rg/radeon_attach.c; docs/radeon.md, "The attach") on the host, with the
 * layer's engine2d.c and nocp.c as the module has them: the card found by its PCI configuration (a model of t42pro's:
 * 1002:4E50 at 01:00.0, BAR0 E0000000, BAR2 C0100000; reads only, a write to CFCh a failure), its registers an array
 * whose 2D drawing registers drive a small model of the engine (fills, copies in the direction DP_CNTL says, mono host
 * data MONO_FG_LA, the pitch-and-offset words read back to the card's offsets through MC_FB_LOCATION) in a model of
 * its memory, the caller's mapping of the screen that memory itself. It checks the PCI ids, the pitch rule, every
 * refusal and that each leaves nothing mapped, the chip's address space (MC_FB_LOCATION's start, the R500's through
 * MC_IND) in the pitch-and-offset words, the drawing through the hooks alone at 8, 16 and 32 bits with the screen at
 * the memory's start and 192 KB + 256 bytes in, against tests/hal/sw2d.c (surfaces' offsets counted from the screen,
 * one of them a window inside it for overlapping copies), targets the engine can't address and images off the
 * screen (skipped, counted), a picture wider than 2048, the cursor's hooks, and the detach; and a stuck engine
 * (athlon64's X1650 Pro, 2026-12-20): no hook, sync or detach writing a register behind the FIFO, the waits bounded with
 * the clock standing still too. Whether the chip does what the model says is RATTACH's to say, on t42pro. */
#include "unit.h"
#include <stdint.h>
#include <stdlib.h>

#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "rg/device.h"
#include "rg/radeon_dev.h"
#include "mga/sys.h"
#include "sw2d.h"

#define VRAM (4u << 20)
#define BAR0 0xE0000000u
#define BAR2 0xC0100000u
static uint8_t *vram, *shadow;
static uint32_t regs[0x8000 / 4];               /* the registers the attach maps (32 KB) */

/* ---- PCI: one card at 01:00.0 (bus 1, device 0), function 0; an AGP capability */
static uint32_t cfg[64], cf8;
static int pci_writes;
static uint32_t card_id = 0x4E501002u;

static void card_reset(uint32_t id, uint32_t mc_fb)
{
    card_id = id;
    memset(cfg, 0, sizeof cfg);
    cfg[0] = card_id;
    cfg[1] = 0x02B00007u;                       /* (I/O, memory, bus mastering; a capability list) */
    cfg[2] = 0x03000000u;                       /* (class 030000, revision 00) */
    cfg[4] = BAR0 | 8u, cfg[5] = 0x3001u, cfg[6] = BAR2;
    cfg[0x34 / 4] = 0x58u;
    cfg[0x58 / 4] = 0x00305002u;                /* (AGP, then the power management capability at 50h) */
    cfg[0x50 / 4] = 0x00020001u;
    memset(regs, 0, sizeof regs);
    regs[RADEON_RBBM_STATUS / 4] = 0x40u;       /* (the FIFO's 64 entries free, not active) */
    regs[RADEON_CONFIG_MEMSIZE / 4] = VRAM;
    regs[RADEON_CONFIG_APER_SIZE / 4] = VRAM;
    regs[RADEON_MC_FB_LOCATION / 4] = mc_fb;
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
    if (((cf8 >> 16) & 0xFF) != 1 || ((cf8 >> 11) & 31) != 0 || ((cf8 >> 8) & 7))
        return 0xFFFFFFFFu;
    return cfg[(cf8 & 0xFC) >> 2];
}

/* ---- The port's mapping: the registers, and pages of the card's memory (the cursor's) */
static int maps, unmaps, map_refuse;
volatile void *sys_map_phys(uint32_t phys, uint32_t size)
{
    if (map_refuse)
        return NULL;
    if (phys == BAR2 && size == 0x8000u) {
        maps++;
        return regs;
    }
    if (phys >= BAR0 && phys - BAR0 < VRAM && size <= VRAM - (phys - BAR0) && size <= 0x4000u) {
        maps++;
        return vram + (phys - BAR0);
    }
    return NULL;
}
void sys_unmap_phys(volatile void *p, uint32_t size)
{
    (void)size;
    if (p)
        unmaps++;
}
static uint32_t now_us;
static int clock_still;                         /* (GLOS's ticks with interrupts off: the clock standing still) */
uint32_t sys_time_us(void) { return clock_still ? now_us : (now_us += 7); }
void sys_delay_us(uint32_t us) { now_us += us; }

/* ---- The engine's model: the 2D registers as the layer drives them */
static uint32_t fb_location, mc_ind_fb;
static struct {
    int on;                                     /* a host-data rectangle open */
    uint32_t off, pitch, x, y, w, h, i;         /* ... where, and the next bit's place */
    int bytes;
    uint32_t fg;
} hd;
static int bad_words;                           /* (an address outside the model's memory, a datatype not known) */

static int dt_bytes(uint32_t gmc)
{
    const uint32_t dt = (gmc >> 8) & 15u;
    return dt == RADEON_DT_CI8 ? 1 : dt == RADEON_DT_RGB565 || dt == RADEON_DT_ARGB1555 ? 2
         : dt == RADEON_DT_ARGB8888 ? 4 : 0;
}

/* The card offset a pitch-and-offset word names (its offset in the chip's space, less MC_FB_LOCATION's start) */
static uint32_t po_off(uint32_t po) { return ((po & 0x3FFFFFu) << 10) - fb_location; }
static uint32_t po_pitch(uint32_t po) { return ((po >> 22) & 0xFFu) * 64u; }

static uint8_t *px_at(uint32_t off, uint32_t pitch, uint32_t x, uint32_t y, int b)
{
    const uint64_t a = (uint64_t)off + (uint64_t)y * pitch + (uint64_t)x * (uint32_t)b;
    if (a + (uint32_t)b > VRAM) {
        bad_words++;
        return NULL;
    }
    return vram + a;
}

static void put(uint8_t *p, int b, uint32_t v)
{
    const uint32_t mask = regs[RADEON_DP_WRITE_MASK / 4];
    int k;
    for (k = 0; k < b; k++, v >>= 8)
        p[k] = (uint8_t)((p[k] & ~(mask >> (8 * k))) | (v & (mask >> (8 * k))));
}

/* (the default scissor: x and y at most DEFAULT_SC_BOTTOM_RIGHT's) */
static int in_sc(uint32_t x, uint32_t y)
{
    const uint32_t sc = regs[RADEON_DEFAULT_SC_BOTTOM_RIGHT / 4];
    return x <= (sc & 0x3FFFu) && y <= (sc >> 16 & 0x3FFFu);
}

static void model_fill(uint32_t wh)
{
    const uint32_t gmc = regs[RADEON_DP_GUI_MASTER_CNTL / 4], po = regs[RADEON_DST_PITCH_OFFSET / 4];
    const uint32_t yx = regs[RADEON_DST_Y_X / 4], w = wh >> 16, h = wh & 0xFFFFu;
    const int b = dt_bytes(gmc);
    uint32_t i, j;
    if (!b || (gmc & (15u << 4)) != RADEON_GMC_BRUSH_SOLID_COLOR) {
        bad_words++;
        return;
    }
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++) {
            uint8_t *p;
            if (in_sc((yx & 0xFFFFu) + i, (yx >> 16) + j)
                && (p = px_at(po_off(po), po_pitch(po), (yx & 0xFFFFu) + i, (yx >> 16) + j, b)))
                put(p, b, regs[RADEON_DP_BRUSH_FRGD_CLR / 4]);
        }
}

/* A copy in the engine's order: right to left or bottom to top from the far corner, as DP_CNTL says */
static void model_copy(uint32_t hw)
{
    const uint32_t gmc = regs[RADEON_DP_GUI_MASTER_CNTL / 4], dpo = regs[RADEON_DST_PITCH_OFFSET / 4];
    const uint32_t spo = regs[RADEON_SRC_PITCH_OFFSET / 4], cntl = regs[RADEON_DP_CNTL / 4];
    const uint32_t d = regs[RADEON_DST_Y_X / 4], s = regs[RADEON_SRC_Y_X / 4], h = hw >> 16, w = hw & 0xFFFFu;
    const int b = dt_bytes(gmc), lr = (cntl & RADEON_DST_X_LEFT_TO_RIGHT) != 0;
    const int tb = (cntl & RADEON_DST_Y_TOP_TO_BOTTOM) != 0;
    uint32_t i, j;
    for (j = 0; j < h; j++)
        for (i = 0; i < w; i++) {
            const uint32_t dx = lr ? (d & 0xFFFFu) + i : (d & 0xFFFFu) - i, dy = tb ? (d >> 16) + j : (d >> 16) - j;
            const uint32_t sx = lr ? (s & 0xFFFFu) + i : (s & 0xFFFFu) - i, sy = tb ? (s >> 16) + j : (s >> 16) - j;
            uint8_t *q = px_at(po_off(spo), po_pitch(spo), sx, sy, b), *p;
            uint32_t v = 0;
            int k;
            if (!q || !in_sc(dx, dy) || !(p = px_at(po_off(dpo), po_pitch(dpo), dx, dy, b)))
                continue;
            for (k = b - 1; k >= 0; k--)
                v = v << 8 | q[k];
            put(p, b, v);
        }
}

static void model_host_start(uint32_t hw)
{
    const uint32_t gmc = regs[RADEON_DP_GUI_MASTER_CNTL / 4], po = regs[RADEON_DST_PITCH_OFFSET / 4];
    if ((gmc & (3u << 12)) != RADEON_GMC_SRC_DATATYPE_MONO_FG_LA
        || (regs[RADEON_DP_DATATYPE / 4] & RADEON_HOST_BIG_ENDIAN_EN)) {
        bad_words++;
        return;
    }
    hd.on = 1, hd.off = po_off(po), hd.pitch = po_pitch(po), hd.bytes = dt_bytes(gmc);
    hd.x = regs[RADEON_DST_Y_X / 4] & 0xFFFFu, hd.y = regs[RADEON_DST_Y_X / 4] >> 16;
    hd.h = hw >> 16, hd.w = hw & 0xFFFFu, hd.i = 0, hd.fg = regs[RADEON_DP_SRC_FRGD_CLR / 4];
}

static void model_host_data(uint32_t v)
{
    int k;
    if (!hd.on) {
        bad_words++;
        return;
    }
    for (k = 0; k < 32 && hd.i < hd.w * hd.h; k++, hd.i++) {
        const int byte = k / 8, bit = 7 - k % 8;
        const uint32_t x = hd.x + hd.i % hd.w, y = hd.y + hd.i / hd.w;
        uint8_t *p;
        if (((v >> (8 * byte)) >> bit) & 1u)
            if (in_sc(x, y) && (p = px_at(hd.off, hd.pitch, x, y, hd.bytes)))
                put(p, hd.bytes, hd.fg);
    }
}

static int wrote_po;                            /* (DST_PITCH_OFFSET writes: the screen's word looked for) */
static uint32_t po_seen[4096];
static uint32_t eng_writes, status_reads;       /* (writes from 1000h up, behind the FIFO; RBBM_STATUS's reads) */

uint32_t radeon_rd(uint32_t off)
{
    if (off == RADEON_RBBM_STATUS)
        status_reads++;
    return regs[off / 4];
}
void radeon_wr(uint32_t off, uint32_t v)
{
    if (off >= 0x1000u)
        eng_writes++;
    regs[off / 4] = v;
    if (off == RADEON_DST_PITCH_OFFSET && wrote_po < 4096)
        po_seen[wrote_po++] = v;
    if (off == RADEON_DST_WIDTH_HEIGHT)
        model_fill(v);
    else if (off == RADEON_DST_HEIGHT_WIDTH) {
        if ((regs[RADEON_DP_GUI_MASTER_CNTL / 4] & (3u << 24)) == RADEON_DP_SRC_SOURCE_MEMORY)
            model_copy(v);
        else
            model_host_start(v);
    } else if (off >= RADEON_HOST_DATA0 && off <= RADEON_HOST_DATA_LAST) {
        model_host_data(v);
        if (off == RADEON_HOST_DATA_LAST)
            hd.on = 0;
    }
}

/* ---- What the attach and engine2d.c call of chip.c */
radeon_chip radeon;
int radeon_dead, radeon_stalled, radeon_mode_bpp;
static int vram_written;
void radeon_vram_written(uint32_t last) { (void)last; vram_written++; }
uint32_t radeon_mc_rd(uint32_t reg) { return reg == 0x04 ? mc_ind_fb : 0u; }
uint32_t radeon_r300_tile_config(void) { return 0x11u; }
uint32_t radeon_pci_bus_master_set(int on) { (void)on; return 7u; }     /* (the R500's recovery: test_r500reset's) */
radeon_log_fn *radeon_log;

#include "../../hal/src/radeon/engine2d.c"
#include "../../hal/src/radeon/nocp.c"
#include "../../hal/src/rg/radeon_attach.c"

/* ---- The cases */
static int bpp, bpp_b;
static uint32_t base;                           /* the screen's card offset */
static unsigned seed = 5;

typedef struct {
    uint32_t off;                               /* card offset */
    int w, h, pitch_px;
    sw_surf s;
} surface;
static surface su[4];                           /* the screen, two off it, a window in it */

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}
static int rint_(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }
static uint32_t rpix(void)
{
    uint32_t v = (rnd(65536) << 16) ^ rnd(65536);
    return bpp == 8 ? v & 0xFF : bpp == 16 ? v & 0xFFFF : v;
}

static rg_surface rg_of(const surface *t)
{
    rg_surface r;
    r.off = t->off - base, r.pitch_bytes = t->pitch_px * bpp_b, r.bpp = bpp, r.width = t->w, r.height = t->h;
    return r;
}

static rg_attach screen_at(uint32_t off, uint32_t pitch, uint32_t w, uint32_t h, uint32_t b)
{
    rg_attach a;
    memset(&a, 0, sizeof a);
    a.size = sizeof a, a.phys = BAR0 + off, a.fb = vram + off;
    a.pitch_bytes = pitch, a.width = w, a.height = h, a.bpp = b;
    return a;
}

static void place(surface *t, uint32_t off, int w, int h, int pitch_px)
{
    t->off = off, t->w = w, t->h = h, t->pitch_px = pitch_px;
    t->s.mem = shadow + off, t->s.pitch_px = pitch_px, t->s.bpp = bpp;
    t->s.cx0 = t->s.cy0 = 0, t->s.cx1 = w, t->s.cy1 = h;
}

static void aim(const rg_device *d, surface *t)
{
    const rg_surface r = rg_of(t);
    d->target(&r);
    if (rnd(3) == 0)
        t->s.cx0 = 0, t->s.cy0 = 0, t->s.cx1 = t->w, t->s.cy1 = t->h;
    else {
        t->s.cx0 = rint_(0, t->w - 2), t->s.cy0 = rint_(0, t->h - 2);
        t->s.cx1 = rint_(t->s.cx0 + 1, t->w), t->s.cy1 = rint_(t->s.cy0 + 1, t->h);
    }
    d->clip(t->s.cx0, t->s.cy0, t->s.cx1, t->s.cy1);
}

static int in_screen(const surface *t)
{
    return t->off >= su[0].off && t->off + (uint32_t)(t->pitch_px * bpp_b) * (uint32_t)(t->h - 1)
                                  + (uint32_t)(t->w * bpp_b) <= su[0].off + (uint32_t)(su[0].pitch_px * bpp_b) * 480u;
}

static int clipped_any(const surface *t, int x, int y, int w, int h)
{
    int x0 = x > t->s.cx0 ? x : t->s.cx0, y0 = y > t->s.cy0 ? y : t->s.cy0;
    int x1 = x + w < t->s.cx1 ? x + w : t->s.cx1, y1 = y + h < t->s.cy1 ? y + h : t->s.cy1;
    return x1 > x0 && y1 > y0;
}

static uint32_t owed;                           /* images off the screen: the device's to skip */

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
        w = rint_(1, f->w), h = rint_(1, f->h), sx = rint_(0, f->w - w), sy = rint_(0, f->h - h);
        if (rnd(2) && (f == &su[0] || f == &su[3]) && (t == &su[0] || t == &su[3])) {
            const int dist = (int)f->off - (int)t->off, p = t->pitch_px * bpp_b;     /* (overlapping) */
            x = rint_(-10, 10) + dist % p / bpp_b + sx, y = rint_(-10, 10) + dist / p + sy;
        } else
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
        if (in_screen(t))
            sw_image(&t->s, x, y, w, h, px, w * bpp_b);
        else
            owed += (uint32_t)clipped_any(t, x, y, w, h);
        break;
    }
}

static int same(const char *what)
{
    uint32_t a;
    if (!memcmp(vram, shadow, VRAM))
        return 1;
    for (a = 0; a < VRAM && vram[a] == shadow[a]; a++)
        ;
    fprintf(stderr, "  %s at %d bits (screen at %lx): byte %lx is %02x, want %02x\n", what, bpp, (unsigned long)base,
            (unsigned long)a, vram[a], shadow[a]);
    return 0;
}

/* One depth: attached at base, the cases through the hooks, the bad targets, a wide picture, the detach */
static void depth(int b, uint32_t at_off, uint32_t id, uint32_t mc_fb, uint32_t mc_ind)
{
    const rg_device *d;
    rg_caps c;
    rg_info inf;
    rg_surface bad;
    uint32_t pitch, sk, rf, sk0;
    int i, k, maps0 = maps, unmaps0 = unmaps, pw0 = pci_writes;
    static uint8_t wide[264 * 24];
    bpp = b, bpp_b = b / 8, base = at_off;
    memset(vram, 0, VRAM), memset(shadow, 0, VRAM);
    card_reset(id, mc_fb);
    mc_ind_fb = mc_ind;
    fb_location = (id & 0xFFFF0000u) == 0x71C60000u ? (mc_ind & 0xFFFFu) << 16 : (mc_fb & 0xFFFFu) << 16;
    pitch = rg_radeon_pitch_bytes(640, (uint32_t)b);
    CHECK_EQ(pitch, 640u * (uint32_t)bpp_b);
    regs[RADEON_DP_WRITE_MASK / 4] = 0x00FF00FFu;           /* (a program's state, which the attach must set) */
    regs[RADEON_DEFAULT_SC_BOTTOM_RIGHT / 4] = (50u << 16) | 50u;
    regs[RADEON_DP_DATATYPE / 4] = RADEON_HOST_BIG_ENDIAN_EN;
    {
        const rg_attach a = screen_at(base, pitch, 640, 480, (uint32_t)b);
        d = rg_radeon_attach(&a);
    }
    CHECK(d != NULL);
    if (!d) {
        fprintf(stderr, "  refused: %s\n", rg_radeon_attach_why());
        return;
    }
    CHECK_EQ(maps, maps0 + 1);
    CHECK_EQ(radeon.fb_location, fb_location);
    CHECK_EQ(d->flags, RG_DEV_IMAGE_SCREEN_ONLY);
    CHECK(d->target && d->clip && d->fill && d->copy && d->copy_from && d->image && d->mono && d->sync && d->idle);
    CHECK(d->cursor_load && d->cursor_colours && d->cursor_show && d->cursor_move);
    CHECK_EQ(regs[RADEON_DP_WRITE_MASK / 4], 0xFFFFFFFFu);
    CHECK_EQ(regs[RADEON_DEFAULT_SC_BOTTOM_RIGHT / 4], RADEON_DEFAULT_SC_RIGHT_MAX | RADEON_DEFAULT_SC_BOTTOM_MAX);
    CHECK_EQ(regs[RADEON_DP_DATATYPE / 4] & RADEON_HOST_BIG_ENDIAN_EN, 0);
    d->caps(&c);
    d->info(&inf);
    CHECK_EQ(c.vram_bytes, VRAM);
    CHECK(c.cursor == 1);
    CHECK_EQ(inf.fb_phys, BAR0);
    CHECK_EQ(inf.display_width, 640);
    place(&su[0], base, 640, 480, (int)pitch / bpp_b);
    place(&su[1], base + pitch * 480u, 300, 200, 384);
    place(&su[2], ((su[1].off + 384u * (uint32_t)bpp_b * 200u + 1023u) & ~1023u) + 64u, 500, 120, 576);
    place(&su[3], base + 30u * pitch + 40u * (uint32_t)bpp_b, 300, 200, (int)pitch / bpp_b);

    /* The MC translation: a fill on the screen's pitch-and-offset word (the chip's address of its kilobyte, the rest
       in x) */
    {
        const rg_surface r = rg_of(&su[0]);
        wrote_po = 0;
        d->target(&r);
        d->fill(10, 20, 3, 4, 1u);
        sw_fill(&su[0].s, 10, 20, 3, 4, 1u);
        CHECK(wrote_po > 0);
        CHECK_EQ(po_seen[wrote_po - 1], ((pitch / 64u) << 22) | ((fb_location + (base & ~1023u)) >> 10));
        CHECK_EQ(regs[RADEON_DST_Y_X / 4], (20u << 16) | (10u + (base & 1023u) / (uint32_t)bpp_b));
    }
    owed = 0;
    rg_radeon_attach_skips(&sk0, NULL);
    for (i = 0; i < 600; i++) {
        const int kk = (int)rnd(5);
        op(d, kk);
        if (getenv("RA_EACH") && memcmp(vram, shadow, VRAM)) {  /* (RA_EACH=1: the first operation that differs) */
            fprintf(stderr, "op %d kind %d\n", i, kk);
            same("each");
            break;
        }
    }
    for (k = 0; k < 4; k++) {                   /* the window and the screen, overlapping, each way */
        rg_surface s3 = rg_of(&su[3]), s0 = rg_of(&su[0]);
        static const int mv[4][2] = { { 7, 5 }, { -9, -3 }, { 3, -6 }, { -4, 8 } };
        if (k & 1) {
            d->target(&s3);
            su[3].s.cx0 = su[3].s.cy0 = 0, su[3].s.cx1 = su[3].w, su[3].s.cy1 = su[3].h;
            d->copy_from(&s0, 40 + mv[k][0], 30 + mv[k][1], 0, 0, 300, 200);
            sw_copy(&su[3].s, 0, 0, &su[0].s, 40 + mv[k][0], 30 + mv[k][1], 300, 200);
        } else {
            d->target(&s0);
            su[0].s.cx0 = su[0].s.cy0 = 0, su[0].s.cx1 = 640, su[0].s.cy1 = 480;
            d->copy_from(&s3, 0, 0, 40 + mv[k][0], 30 + mv[k][1], 300, 200);
            sw_copy(&su[0].s, 40 + mv[k][0], 30 + mv[k][1], &su[3].s, 0, 0, 300, 200);
        }
    }
    {   /* the screen onto itself, the destination in the screen's first row and the source right of it (t42pro's
           RATTACH seed=7: at the memory's start the frame must start at the destination's column), then each corner
           of the screen to near it, at random */
        const rg_surface r = rg_of(&su[0]);
        d->target(&r);
        su[0].s.cx0 = su[0].s.cy0 = 0, su[0].s.cx1 = 640, su[0].s.cy1 = 480;
        d->copy_from(&r, 556, 66, 470, -7, 82, 104);
        sw_copy(&su[0].s, 470, -7, &su[0].s, 556, 66, 82, 104);
        for (i = 0; i < 200; i++) {
            const int w = rint_(1, 200), h = rint_(1, 120), sx = rnd(2) ? 0 : 640 - w, sy = rnd(2) ? 0 : 480 - h;
            const int dx = sx + rint_(-w, w), dy = sy + rint_(-h, h);
            d->copy_from(&r, sx, sy, dx, dy, w, h);
            sw_copy(&su[0].s, dx, dy, &su[0].s, sx, sy, w, h);
        }
    }
    {   /* a picture wider than 2048: two strips */
        const rg_surface r = rg_of(&su[0]);
        d->target(&r);
        su[0].s.cx0 = su[0].s.cy0 = 0, su[0].s.cx1 = 640, su[0].s.cy1 = 480;
        for (i = 0; i < (int)sizeof wide; i++)
            wide[i] = (uint8_t)rnd(256);
        d->mono(640 - 2048 - 30, 100, 2100, 24, wide, 264, 0x55u, 0xAAu, 0);
        sw_mono(&su[0].s, 640 - 2048 - 30, 100, 2100, 24, wide, 264, 0x55u, 0xAAu, 0);
    }
    CHECK_EQ(d->sync(), 0);
    CHECK(same("the hooks against sw2d"));
    rg_radeon_attach_skips(&sk, &rf);
    CHECK_EQ(sk - sk0, owed);
    CHECK_EQ(rf, 0);
    CHECK_EQ(bad_words, 0);

    /* Targets the engine can't address: skipped, counted, nothing drawn */
    bad = rg_of(&su[2]);
    bad.pitch_bytes = 600 * bpp_b;
    d->target(&bad);
    d->fill(0, 0, 10, 10, 1u);
    bad = rg_of(&su[1]);
    bad.off += 1u;                              /* (not a whole pixel at 16 and 32 bits; at 8, a pitch past 16320) */
    if (b == 8)
        bad.pitch_bytes = 16384;
    d->target(&bad);
    d->fill(0, 0, 10, 10, 1u);
    bad = rg_of(&su[1]);
    bad.off = VRAM - base - 100u * 384u * (uint32_t)bpp_b;   /* (past the memory's end) */
    d->target(&bad);
    d->fill(0, 0, 10, 10, 1u);
    {
        rg_surface s1 = rg_of(&su[1]);
        uint8_t px[16 * 4];
        memset(px, 0x77, sizeof px);
        d->target(&s1);
        d->image(0, 0, 4, 4, px, 4 * bpp_b);    /* (off the screen: RG_DEV_IMAGE_SCREEN_ONLY) */
        bad = rg_of(&su[2]);                    /* (a source of another depth) */
        bad.bpp = b == 32 ? 16 : 32;
        d->copy_from(&bad, 0, 0, 0, 0, 10, 10);
        d->copy(-1, 0, 5, 5, 10, 10);           /* (a source left of the surface) */
    }
    {
        uint32_t sk2, rf2;
        rg_radeon_attach_skips(&sk2, &rf2);
        CHECK_EQ(sk2 - sk, 6);
        CHECK_EQ(rf2 - rf, 3);
    }
    CHECK_EQ(d->sync(), 0);
    CHECK(same("after the bad targets"));

    /* The cursor (the CRTC's, R100 to R400; the R500's AVIVO): loaded past the surfaces, shown, moved; the detach hides
       it */
    {
        static uint8_t am[512], xm[512];
        const uint32_t card = (su[2].off + 576u * (uint32_t)bpp_b * 120u + 4095u) & ~4095u;
        for (i = 0; i < 512; i++)
            am[i] = (uint8_t)(i * 7), xm[i] = (uint8_t)(i * 13 + 1);
        if ((id >> 16) == 0x71C6u) {
            const uint32_t at_ = RADEON_R500_CURSOR_OFF(VRAM);
            CHECK_EQ(d->cursor_load(card - base, am, xm), 0);
            CHECK_EQ(regs[AV_CUR_SURFACE / 4], fb_location + at_);
            d->cursor_colours(0x123456u, 0xABCDEFu);
            d->cursor_move(-10, 20);
            d->cursor_show(1);
            CHECK_EQ(regs[AV_CUR_CONTROL / 4], (2u << 8) | 1u);
            CHECK_EQ(regs[AV_CUR_POSITION / 4], 20u);
            CHECK_EQ(regs[AV_CUR_HOT_SPOT / 4], 11u << 16);
            /* (pixel 0,0: AND bit 7 of am[0] = 0, XOR bit 7 of xm[0] = 0: colour 0) */
            CHECK_EQ(*(uint32_t *)(vram + at_), 0xFF123456u);
        } else {
            CHECK_EQ(d->cursor_load(card - base + 16u, am, xm), -1);         /* (not 1 KB aligned) */
            CHECK_EQ(d->cursor_load(card - base, am, xm), 0);
            CHECK_EQ(regs[RADEON_CUR_OFFSET / 4], card);
            CHECK(!memcmp(vram + card, am, 8) && !memcmp(vram + card + 8, xm, 8));
            CHECK(!memcmp(vram + card + 63u * 16u, am + 63 * 8, 8));
            CHECK(!memcmp(vram + card + 63u * 16u + 8u, xm + 63 * 8, 8));
            d->cursor_colours(0x123456u, 0xABCDEFu);
            CHECK_EQ(regs[RADEON_CUR_CLR0 / 4], 0x123456u);
            CHECK_EQ(regs[RADEON_CUR_CLR1 / 4], 0xABCDEFu);
            d->cursor_move(100, -20);
            d->cursor_show(1);
            CHECK(regs[RADEON_CRTC_GEN_CNTL / 4] & RADEON_CRTC_CUR_EN);
            CHECK_EQ(regs[RADEON_CUR_OFFSET / 4], card + 21u * 16u);
            CHECK_EQ(regs[RADEON_CUR_HORZ_VERT_POSN / 4], RADEON_CUR_LOCK | (100u << 16));
            CHECK_EQ(regs[RADEON_CUR_HORZ_VERT_OFF / 4], RADEON_CUR_LOCK | 21u);
        }
        memcpy(shadow + card, vram + card, 16384u);     /* (the cursor's image: not the 2D's) */
        if ((id >> 16) == 0x71C6u)
            memcpy(shadow + RADEON_R500_CURSOR_OFF(VRAM), vram + RADEON_R500_CURSOR_OFF(VRAM), 16384u);
    }
    CHECK(d->idle());
    rg_radeon_detach();
    rg_radeon_detach();
    CHECK_STR(rg_radeon_attach_why(), "detached");
    CHECK(radeon.mmio == NULL);
    CHECK_EQ(maps - maps0, unmaps - unmaps0);   /* (the registers' and the cursor's mappings gone) */
    if ((id >> 16) == 0x71C6u)
        CHECK_EQ(regs[AV_CUR_CONTROL / 4], 2u << 8);
    else
        CHECK(!(regs[RADEON_CRTC_GEN_CNTL / 4] & RADEON_CRTC_CUR_EN));
    CHECK_EQ(pci_writes, pw0);
    CHECK(same("after the detach"));
}

/* (2026-12-20) A stuck engine, as athlon64's X1650 Pro was left by a windowed DOS-GL program killed mid-frame: its GA
   busy, RBBM_STATUS 84000140 (the FIFO's 64 entries free, the GUI active). GLOS's sync and detach at the claim's end,
   every drawing hook and the image after the device's own work: no register behind the FIFO written (from 1000h up,
   nor the cache's flush, radeon_vram_written), each call counted (rg_radeon_attach_stuck), the sync -1, radeon_dead set,
   the wait GUARD_US when the device had nothing going; the cursor's display registers still written; the next attach
   afresh. The device's own work going into a FIFO with no room that never drains (84000100): refused after the wait.
   The detach with its own work going on a stuck engine; the clock standing still (the waits end by their reads); and
   a healthy engine's drawing call reading RBBM_STATUS once more than the layer does. */
static void stuck_engine(uint32_t id, uint32_t mc_fb, uint32_t mc_ind)
{
    const int r500 = (id >> 16) == 0x71C6u;
    const uint32_t pitch = 1280;
    const rg_device *d;
    rg_surface scr;
    rg_attach a;
    uint32_t w0, t0, r0, r1, r2;
    static uint8_t bits[2 * 16], px[16 * 16 * 2];
    memset(vram, 0, VRAM);
    card_reset(id, mc_fb);
    mc_ind_fb = mc_ind;
    fb_location = r500 ? (mc_ind & 0xFFFFu) << 16 : (mc_fb & 0xFFFFu) << 16;
    a = screen_at(0, pitch, 640, 480, 16);
    scr.off = 0, scr.pitch_bytes = (int)pitch, scr.bpp = 16, scr.width = 640, scr.height = 480;
    memset(bits, 0xA5, sizeof bits);
    memset(px, 0x5A, sizeof px);
    d = rg_radeon_attach(&a);
    CHECK(d != NULL);
    if (!d)
        return;
    d->target(&scr);
    d->fill(0, 0, 10, 10, 0x1234u);
    CHECK_EQ(d->sync(), 0);
    CHECK_EQ(rg_radeon_attach_stuck(), 0u);

    /* The claim's end: GLOS's sync of a device that drew nothing since its last, then the hooks */
    regs[RADEON_RBBM_STATUS / 4] = 0x84000140u;
    w0 = eng_writes + (uint32_t)vram_written, t0 = now_us;
    CHECK_EQ(d->sync(), -1);
    CHECK(now_us - t0 >= GUARD_US && now_us - t0 < GUARD_US + 1000u);
    CHECK_EQ(radeon_dead, 1);
    CHECK_EQ(rg_radeon_attach_stuck(), 1u);
    d->target(&scr);
    d->fill(0, 0, 10, 10, 0x4321u);
    d->copy(0, 0, 20, 20, 10, 10);
    d->copy_from(&scr, 0, 0, 40, 40, 10, 10);
    d->mono(0, 50, 16, 16, bits, 2, 0xFFFFu, 0u, 0);
    d->mono(0, 70, 16, 16, bits, 2, 0xFFFFu, 0u, RG_MONO_TRANSPARENT);
    d->image(100, 100, 16, 16, px, 32);         /* (the CPU's: nothing of the device's going, nothing to wait for) */
    CHECK_EQ(vram[100u * pitch + 200u], 0x5A);
    CHECK_EQ(d->sync(), -1);                    /* (and no flush of the image owed: the engine's register) */
    CHECK(!d->idle());
    CHECK_EQ(eng_writes + (uint32_t)vram_written, w0);
    CHECK_EQ(rg_radeon_attach_stuck(), 7u);
    d->cursor_move(5, 6);                       /* (display registers: below 1000h, or the R500's D1) */
    if (r500)
        CHECK_EQ(regs[AV_CUR_POSITION / 4], (5u << 16) | 6u);
    else
        CHECK_EQ(regs[RADEON_CUR_HORZ_VERT_POSN / 4], RADEON_CUR_LOCK | (5u << 16) | 6u);
    rg_radeon_detach();
    CHECK_EQ(eng_writes + (uint32_t)vram_written, w0);
    CHECK(radeon.mmio == NULL);

    /* The next attach afresh, then its own work going into a FIFO with no room that never drains */
    regs[RADEON_RBBM_STATUS / 4] = 0x40u;
    d = rg_radeon_attach(&a);
    CHECK(d != NULL);
    if (!d)
        return;
    CHECK_EQ(radeon_dead, 0);
    CHECK_EQ(rg_radeon_attach_stuck(), 0u);
    d->target(&scr);
    w0 = eng_writes;
    d->fill(0, 0, 10, 10, 0x1111u);
    CHECK(eng_writes > w0);
    regs[RADEON_RBBM_STATUS / 4] = 0x84000100u;
    w0 = eng_writes + (uint32_t)vram_written, t0 = now_us;
    d->copy(0, 0, 20, 20, 10, 10);
    CHECK(now_us - t0 >= GUARD_US && now_us - t0 < GUARD_US + 1000u);
    CHECK_EQ(rg_radeon_attach_stuck(), 1u);
    CHECK_EQ(d->sync(), -1);
    rg_radeon_detach();
    CHECK_EQ(eng_writes + (uint32_t)vram_written, w0);

    /* The detach with its own work going on a stuck engine: SYNC_US by reads, nothing written */
    regs[RADEON_RBBM_STATUS / 4] = 0x40u;
    d = rg_radeon_attach(&a);
    CHECK(d != NULL);
    if (!d)
        return;
    d->target(&scr);
    d->fill(0, 0, 10, 10, 0x2222u);
    regs[RADEON_RBBM_STATUS / 4] = 0x84000140u;
    w0 = eng_writes + (uint32_t)vram_written, t0 = now_us;
    rg_radeon_detach();
    CHECK(now_us - t0 >= SYNC_US && now_us - t0 < SYNC_US + 1000u);
    CHECK_EQ(eng_writes + (uint32_t)vram_written, w0);
    CHECK_EQ(rg_radeon_attach_stuck(), 1u);

    /* The clock standing still: the sync's wait ends by its reads (twice GUARD_US of them at most) */
    regs[RADEON_RBBM_STATUS / 4] = 0x40u;
    d = rg_radeon_attach(&a);
    CHECK(d != NULL);
    if (!d)
        return;
    regs[RADEON_RBBM_STATUS / 4] = 0x84000140u;
    clock_still = 1;
    r0 = status_reads, w0 = eng_writes + (uint32_t)vram_written;
    CHECK_EQ(d->sync(), -1);
    CHECK(status_reads - r0 <= 2u * GUARD_US + 2u);
    CHECK_EQ(eng_writes + (uint32_t)vram_written, w0);
    rg_radeon_detach();
    clock_still = 0;
    CHECK_EQ(eng_writes + (uint32_t)vram_written, w0);

    /* A healthy engine, the device's own work going: one read of RBBM_STATUS more than the layer's own */
    regs[RADEON_RBBM_STATUS / 4] = 0x40u;
    d = rg_radeon_attach(&a);
    CHECK(d != NULL);
    if (!d)
        return;
    d->target(&scr);
    d->fill(0, 0, 10, 10, 0x4444u);
    regs[RADEON_RBBM_STATUS / 4] = 0x80000030u;         /* (the GUI active on its work, 48 entries free) */
    r0 = status_reads;
    radeon_fill(0, 0, 10, 10, 0x5555u);
    r1 = status_reads;
    d->fill(0, 0, 10, 10, 0x6666u);
    r2 = status_reads;
    CHECK_EQ((r2 - r1) - (r1 - r0), 1u);
    CHECK_EQ(rg_radeon_attach_stuck(), 0u);
    regs[RADEON_RBBM_STATUS / 4] = 0x40u;
    CHECK_EQ(d->sync(), 0);
    rg_radeon_detach();
    CHECK_EQ(pci_writes, 0);
}

/* Screens the attach refuses, each with its reason and nothing left mapped */
static void refused(const char *want, uint32_t phys_off, uint32_t pitch, uint32_t w, uint32_t h, uint32_t b)
{
    rg_attach a;
    const int maps0 = maps, unmaps0 = unmaps;
    memset(&a, 0, sizeof a);
    a.size = sizeof a, a.phys = BAR0 + phys_off, a.fb = vram;
    a.pitch_bytes = pitch, a.width = w, a.height = h, a.bpp = b;
    CHECK(rg_radeon_attach(&a) == NULL);
    if (!strstr(rg_radeon_attach_why(), want))
        fprintf(stderr, "  wanted \"%s\", got \"%s\"\n", want, rg_radeon_attach_why());
    CHECK(strstr(rg_radeon_attach_why(), want) != NULL);
    CHECK_EQ(maps - maps0, unmaps - unmaps0);
    CHECK(radeon.mmio == NULL);
}

int unit_main(void)
{
    static const uint16_t ids[] = {
#define ID_ENTRY(id, flags, name) id,
        RADEON_CHIP_LIST(ID_ENTRY)
#undef ID_ENTRY
    };
    unsigned i;
    vram = calloc(1, VRAM), shadow = calloc(1, VRAM);
    if (!vram || !shadow)
        return 1;
    if (getenv("RA_SEED"))                      /* (RA_SEED=N: another run of the random cases) */
        seed = (unsigned)atoi(getenv("RA_SEED"));

    /* The ids: every one of the layer's, nothing else */
    for (i = 0; i < sizeof ids / sizeof ids[0]; i++)
        CHECK(rg_radeon_pci_match(0x1002, ids[i]));
    CHECK(!rg_radeon_pci_match(0x1002, 0x4E70));        /* (the RV350's second function) */
    CHECK(!rg_radeon_pci_match(0x1002, 0x5046));        /* (a Rage 128 Pro) */
    CHECK(!rg_radeon_pci_match(0x10DE, 0x4E50));
    CHECK(rg_radeon_pci_match(0x1002, 0x4E50) && rg_radeon_pci_match(0x1002, 0x5159));
    CHECK(rg_radeon_pci_match(0x1002, 0x71C6) && rg_radeon_pci_match(0x1002, 0x5961));

    /* The pitch rule */
    CHECK(rg_radeon_pitch_ok(1280, 16) && rg_radeon_pitch_ok(64, 8) && rg_radeon_pitch_ok(16320, 32));
    CHECK(!rg_radeon_pitch_ok(2800, 16) && !rg_radeon_pitch_ok(5600, 32) && !rg_radeon_pitch_ok(16384, 32));
    CHECK(!rg_radeon_pitch_ok(0, 16) && !rg_radeon_pitch_ok(1280, 15) && !rg_radeon_pitch_ok(1920, 24));
    CHECK_EQ(rg_radeon_pitch_bytes(1400, 16), 2816);
    CHECK_EQ(rg_radeon_pitch_bytes(1400, 32), 5632);
    CHECK_EQ(rg_radeon_pitch_bytes(800, 8), 832);
    CHECK_EQ(rg_radeon_pitch_bytes(4080, 32), 16320);
    CHECK_EQ(rg_radeon_pitch_bytes(4081, 32), 0);
    CHECK_EQ(rg_radeon_pitch_bytes(640, 24), 0);

    /* Refusals */
    card_reset(0x4E501002u, 0x1FFF0000u);
    refused("24 bits", 0, 1920, 640, 480, 24);
    refused("15 bits", 0, 1280, 640, 480, 15);
    refused("not 8, 16 or 32", 0, 1280, 640, 480, 12);
    refused("multiple of 64", 0, 2800, 1400, 1050, 16);
    refused("multiple of 64", 0, 16384, 4096, 480, 32);
    refused("short of the width", 0, 1280, 641, 480, 16);
    refused("8191 x 8191", 0, 8192, 8192, 480, 8);
    refused("past x 8191", 1023u, 8128, 8000, 480, 8);
    refused("whole pixel", 2, 2560, 640, 480, 32);
    refused("past the CPU's window", VRAM - 4096u, 1280, 640, 480, 16);
    {
        rg_attach a;
        memset(&a, 0, sizeof a);
        a.size = sizeof a, a.phys = BAR2, a.pitch_bytes = 1280, a.width = 640, a.height = 480, a.bpp = 16;
        CHECK(rg_radeon_attach(&a) == NULL);
        CHECK(strstr(rg_radeon_attach_why(), "BAR 0 window") != NULL);
        a.phys = BAR0, a.vram_bytes = 512u * 1024u;
        CHECK(rg_radeon_attach(&a) == NULL);
        CHECK(strstr(rg_radeon_attach_why(), "past the card's memory") != NULL);
    }
    regs[RADEON_CP_CSQ_CNTL / 4] = RADEON_CSQ_PRIBM_INDBM;
    refused("command processor", 0, 1280, 640, 480, 16);
    regs[RADEON_CP_CSQ_CNTL / 4] = 0;
    regs[RADEON_RBBM_STATUS / 4] = 0x80000040u;
    refused("engine busy", 0, 1280, 640, 480, 16);
    regs[RADEON_RBBM_STATUS / 4] = 0x00000030u;         /* (16 FIFO entries in use) */
    refused("engine busy", 0, 1280, 640, 480, 16);
    regs[RADEON_RBBM_STATUS / 4] = 0xFFFFFFFFu;
    refused("all ones", 0, 1280, 640, 480, 16);
    card_reset(0x4E501002u, 0x1FFF0000u);
    cfg[1] &= ~2u;
    refused("decoding off", 0, 1280, 640, 480, 16);
    card_reset(0x50461002u, 0x1FFF0000u);
    refused("no Radeon the layer knows", 0, 1280, 640, 480, 16);
    card_reset(0x4E501002u, 0x1FFF0000u);
    map_refuse = 1;
    refused("mapping refused", 0, 1280, 640, 480, 16);
    map_refuse = 0;
    CHECK_EQ(pci_writes, 0);

    /* The drawing: the RV350 with its BIOS's memory map (MC_FB_LOCATION 1FFF0000: the engine's memory at 0) and one at
       20000000; the RV100's; the R500's through MC_IND */
    depth(8, 0, 0x4E501002u, 0x1FFF0000u, 0);
    depth(16, 0, 0x4E501002u, 0x1FFF0000u, 0);
    depth(32, 0x30100u, 0x4E501002u, 0x1FFF0000u, 0);
    depth(16, 0x30100u, 0x4E501002u, 0x3FFF2000u, 0);
    depth(32, 0, 0x51591002u, 0x03FF0000u, 0);
    depth(16, 0x30100u, 0x71C61002u, 0, 0xCFFFC000u);
    stuck_engine(0x4E501002u, 0x1FFF0000u, 0);
    stuck_engine(0x71C61002u, 0, 0xCFFFC000u);
    CHECK_EQ(pci_writes, 0);
    free(vram), free(shadow);
    return 0;
}
