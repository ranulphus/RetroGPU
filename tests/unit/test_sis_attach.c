/* test_sis_attach.c - GLOS's sis module's attach (hal/src/rg/sis_attach.c; docs/sis.md, "The attach") with the
 * layer's 2D (engine2d.c, queue.c, cursor.c, recover.c) on the model of the 2D engine (sismodel.h) and a model of the
 * card's PCI configuration (00:0e.0, 1039:6326 rev 0b, BAR 0 df000000, BAR 1 dfff0000), its sequencer (the lock, the
 * register window's bits) and its graphics controller (GR06's graphics mode):
 *   - the PCI ids, the pitch rule and its smallest pitch;
 *   - every refusal, each with nothing left mapped, the sequencer as found and no PCI write;
 *   - the attach turning the register window on (SR0B D[6:5], SR27 D6) and the Turbo Queue off where found so, the
 *     detach putting those bits back, 8284 D31 left by 3D drawing cleared by one expansion in the staging area;
 *   - the drawing through the hooks alone at 8, 15, 16 and 24 bits, the screen at the memory's start and 192 KB in,
 *     against sw2d.c, with a window inside the screen at its pitch (copies between the two overlapping both ways);
 *   - targets the engine can't address skipped and counted, nothing drawn;
 *   - the cursor's image in the layer's area and its registers, hidden by the detach;
 *   - a stuck engine (2026-12-20): no hook, sync or detach writing an engine register, each call counted. */
#include "sismodel.h"
#include "sw2d.h"
#include "rg/device.h"
#include "rg/sis_dev.h"
#include <stdlib.h>

#define BAR0 0xDF000000u
#define BAR1 0xDFFF0000u
#define DEVNO 14
#define SW 640
#define SH 480

static uint8_t *shadow;
static uint32_t cf8, cfg[64];
static int maps, unmaps, pci_writes, refuse_top_map;
static uint8_t grx, gr[16];
static uint32_t measure = 8u << 20;

void sys_outl(uint16_t port, uint32_t v)
{
    if (port == 0xCF8)
        cf8 = v;
    else
        pci_writes++;
}

uint32_t sys_inl(uint16_t port)
{
    if (port != 0xCFC || !(cf8 & 0x80000000u) || ((cf8 >> 8) & 0xFFFFu) != (DEVNO << 3))
        return 0xFFFFFFFFu;
    return cfg[(cf8 & 0xFCu) / 4];
}

void sys_outb(uint16_t port, uint8_t v)
{
    if (port == 0x3CE)
        grx = v & 15;
    else if (port == 0x3CF)
        gr[grx] = v;
}

uint8_t sys_inb(uint16_t port) { return port == 0x3CE ? grx : port == 0x3CF ? gr[grx] : 0xFF; }
void sys_delay_us(uint32_t us) { now_us += us; }
uint32_t sis_vram_size(void) { return measure; }

volatile void *sys_map_phys(uint32_t phys, uint32_t size)
{
    if (phys == BAR1 && size == SIS6326_MMIO_BYTES) {
        maps++;
        return regs;
    }
    if (phys >= BAR0 && phys - BAR0 + size <= VRAM_BYTES && !(refuse_top_map && phys == BAR0 + SIS_STAGING_OFF)) {
        maps++;
        return vram + (phys - BAR0);
    }
    return NULL;
}

void sys_unmap_phys(volatile void *p, uint32_t size)
{
    (void)p, (void)size;
    unmaps++;
}

/* The card as found after GLOS's VBE mode set: the window's bits off, the lock locked, a graphics mode */
static void card_fresh(void)
{
    memset(cfg, 0, sizeof cfg);
    cfg[0] = 0x63261039u;
    cfg[1] = 0x02000003u;                       /* (I/O and memory decoding) */
    cfg[2] = 0x0300000Bu;                       /* (VGA, rev 0b) */
    cfg[4] = BAR0 | 8u;
    cfg[5] = BAR1;
    memset(sr, 0, sizeof sr);
    sr[0x05] = 0x21, sr[0x0B] = 0x04, sr[0x27] = 0x02;   /* (SR27's display start bits kept) */
    sr[0x06] = 0x80, sr[0x38] = 0x05;
    gr[6] = 0x05;
    busy_reads = 0, written_since_cmd = 0;
    model_window_rule = 1, model_window_dead = 0, refuse_top_map = 0;
    measure = 8u << 20;
    memset(regs, 0, sizeof regs);
}

static int sr_as_found(void) { return sr[0x05] == 0x21 && sr[0x0B] == 0x04 && sr[0x27] == 0x02; }

static void ids_and_pitches(void)
{
    CHECK(rg_sis_pci_match(0x1039, 0x6326));
    CHECK(!rg_sis_pci_match(0x1039, 0x6306) && !rg_sis_pci_match(0x1039, 0x0200) && !rg_sis_pci_match(0x5333, 0x6326));
    CHECK(rg_sis_pitch_ok(1280, 16) && rg_sis_pitch_ok(1920, 24) && rg_sis_pitch_ok(640, 8) && rg_sis_pitch_ok(4088, 15));
    CHECK(!rg_sis_pitch_ok(1284, 16) && !rg_sis_pitch_ok(4096, 16) && !rg_sis_pitch_ok(0, 8));
    CHECK(!rg_sis_pitch_ok(2560, 32) && !rg_sis_pitch_ok(1280, 12));
    CHECK_EQ(rg_sis_pitch_bytes(640, 16), 1280);
    CHECK_EQ(rg_sis_pitch_bytes(799, 24), 2400);
    CHECK_EQ(rg_sis_pitch_bytes(801, 8), 808);
    CHECK_EQ(rg_sis_pitch_bytes(1400, 24), 0);  /* (4200 bytes: past the 12 bits) */
    CHECK_EQ(rg_sis_pitch_bytes(640, 32), 0);
}

static rg_attach screen_at(uint32_t off, uint32_t pitch, uint32_t w, uint32_t h, uint32_t bpp)
{
    rg_attach a;
    memset(&a, 0, sizeof a);
    a.size = sizeof a;
    a.phys = BAR0 + off;
    a.fb = vram + off;
    a.pitch_bytes = pitch, a.width = w, a.height = h, a.bpp = bpp;
    return a;
}

/* Each refused with its reason, nothing left mapped or changed */
static void refusals(void)
{
    static const struct { uint32_t off, pitch, w, h, bpp; int what; const char *name; } bad[] = {
        { 0, 2560, 640, 480, 32, 0, "32 bits" },
        { 0, 1280, 640, 480, 12, 0, "12 bits" },
        { 0, 1284, 642, 480, 16, 0, "a pitch not of 8 bytes" },
        { 0, 4096, 2048, 480, 16, 0, "a pitch past 4088" },
        { 0, 1280, 641, 480, 16, 0, "a pitch short of the width" },
        { 0, 1280, 640, 5000, 16, 0, "a screen past 4096 rows" },
        { 0x3D0000u, 1280, 640, 480, 16, 0, "a screen over the layer's area" },
        { 0x400000u, 1280, 640, 480, 16, 0, "a screen past the low 4 MB" },
        { 8, 1920, 640, 480, 24, 0, "a 24-bit screen not a multiple of 3 bytes in" },
        { 0, 1928, 640, 480, 24, 0, "a 24-bit pitch not a multiple of 3 bytes" },
        { 0, 1280, 640, 480, 16, 1, "an address in no 6326's BAR 0" },
        { 0, 1280, 640, 480, 16, 2, "memory decoding off" },
        { 0, 1280, 640, 480, 16, 3, "a text mode" },
        { 0, 1280, 640, 480, 16, 4, "a 2 MB card" },
        { 0, 1280, 640, 480, 16, 5, "the 3D engine on" },
        { 0, 1280, 640, 480, 16, 6, "a window that never decodes" },
        { 0, 1280, 640, 480, 16, 7, "the engine busy" },
        { 0, 1280, 640, 480, 16, 8, "the layer's area not mapped" },
    };
    unsigned i;
    for (i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        rg_attach a = screen_at(bad[i].off, bad[i].pitch, bad[i].w, bad[i].h, bad[i].bpp);
        const rg_device *d;
        card_fresh();
        maps = unmaps = pci_writes = 0;
        switch (bad[i].what) {
        case 1: a.phys = BAR1; break;
        case 2: cfg[1] = 0x02000001u; break;
        case 3: gr[6] = 0x0E; break;
        case 4: measure = 2u << 20; break;
        case 5: sr[0x39] = 0x04; break;
        case 6: model_window_dead = 1; break;
        case 7: busy_reads = 1 << 30; break;
        case 8: refuse_top_map = 1; break;
        }
        d = rg_sis_attach(&a);
        CHECK(d == NULL);
        if (d) {
            fprintf(stderr, "%s attached\n", bad[i].name);
            rg_sis_detach();
        }
        CHECK(maps == unmaps && pci_writes == 0 && sis.mmio == NULL);
        CHECK(bad[i].what == 5 ? sr[0x05] == 0x21 && sr[0x0B] == 0x04 && sr[0x27] == 0x02 && sr[0x39] == 0x04
                               : sr_as_found());
        CHECK(strcmp(rg_sis_attach_why(), "attached") != 0);
        busy_reads = 0;
    }
    card_fresh();
    CHECK(rg_sis_attach(NULL) == NULL);
}

/* ---- the drawing, as SISTWOD's cases, through the hooks alone */

typedef struct {
    uint32_t off;                       /* in the card's memory */
    int w, h, pitch_b;
    sw_surf s;
} surface;

static const rg_device *dev;
static uint32_t base, used;
static int bits_px;
static surface scr, s1, s2, win;
static unsigned seed = 1;

static unsigned rnd(unsigned n)
{
    seed = seed * 1103515245u + 12345u;
    return n ? (seed >> 8) % n : 0;
}
static int rint_(int lo, int hi) { return lo + (int)rnd((unsigned)(hi - lo + 1)); }
static uint32_t rpix(void)
{
    const uint32_t v = (rnd(65536) << 16) ^ rnd(65536);
    return bits_px == 8 ? v & 0xFF : bits_px == 15 ? v & 0x7FFF : bits_px == 16 ? v & 0xFFFF : v & 0xFFFFFF;
}

static rg_surface rg_of(const surface *t)
{
    rg_surface r;
    r.off = t->off - base;
    r.pitch_bytes = t->pitch_b;
    r.bpp = bits_px;
    r.width = t->w, r.height = t->h;
    return r;
}

static void target(surface *t, int cx0, int cy0, int cx1, int cy1)
{
    rg_surface r = rg_of(t);
    dev->target(&r);
    dev->clip(cx0, cy0, cx1, cy1);
    t->s.cx0 = cx0, t->s.cy0 = cy0, t->s.cx1 = cx1, t->s.cy1 = cy1;
}

static void random_clip(surface *t)
{
    if (rnd(3) == 0)
        target(t, 0, 0, t->w, t->h);
    else {
        int x0 = rint_(0, t->w - 2), y0 = rint_(0, t->h - 2);
        target(t, x0, y0, rint_(x0 + 1, t->w), rint_(y0 + 1, t->h));
    }
}

static void place(surface *t, uint32_t off, int w, int h, int pitch_px)
{
    t->off = off, t->w = w, t->h = h, t->pitch_b = pitch_px * bb;
    t->s.mem = shadow + off, t->s.pitch_px = pitch_px, t->s.bpp = bb * 8;
}

static int same(const char *what)
{
    uint32_t i;
    CHECK_EQ(dev->sync(), 0);
    for (i = 0; i < used; i++)
        if (vram[i] != shadow[i]) {
            fprintf(stderr, "%s at %d bits: byte %lx is %02x, want %02x\n", what, bits_px, (unsigned long)i, vram[i],
                    shadow[i]);
            memcpy(shadow, vram, used);
            return 0;
        }
    return 1;
}

static void do_fill(surface *t)
{
    int x = rint_(-20, t->w), y = rint_(-20, t->h), w = rint_(1, 200), h = rint_(1, 150);
    uint32_t v = rpix();
    dev->fill(x, y, w, h, v);
    sw_fill(&t->s, x, y, w, h, v);
}

static void do_copy(surface *t)
{
    int w = rint_(1, t->w / 2), h = rint_(1, t->h / 2), sx = rint_(0, t->w - w), sy = rint_(0, t->h - h), dx, dy;
    if (rnd(2))
        dx = sx + rint_(-w / 2, w / 2), dy = sy + rint_(-h / 2, h / 2);
    else
        dx = rint_(-10, t->w - 1), dy = rint_(-10, t->h - 1);
    dev->copy(sx, sy, dx, dy, w, h);
    sw_copy(&t->s, dx, dy, &t->s, sx, sy, w, h);
}

static void do_copy_from(surface *t, surface *f)
{
    int w = rint_(1, f->w), h = rint_(1, f->h), sx = rint_(0, f->w - w), sy = rint_(0, f->h - h);
    int dx = rint_(-10, t->w - 1), dy = rint_(-10, t->h - 1);
    rg_surface r = rg_of(f);
    if (t == f)
        return;
    dev->copy_from(&r, sx, sy, dx, dy, w, h);
    sw_copy(&t->s, dx, dy, &f->s, sx, sy, w, h);
}

static uint8_t bits[64 * 1024];

static void do_mono(surface *t, int w, int h)
{
    static const int widths[] = { 1, 7, 8, 9, 16, 31, 32, 33, 63, 64, 65, 100, 200 };
    const int transparent = (int)rnd(2);
    uint32_t fg = rpix(), bg = rpix();
    int stride, x, y, i;
    if (!w)
        w = widths[rnd(sizeof widths / sizeof widths[0])], h = rint_(1, 40);
    stride = (w + 7) / 8 + (int)rnd(3);
    for (i = 0; i < stride * h; i++)
        bits[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    dev->mono(x, y, w, h, bits, stride, fg, bg, transparent ? RG_MONO_TRANSPARENT : 0);
    sw_mono(&t->s, x, y, w, h, bits, stride, fg, bg, transparent);
}

static void do_image(surface *t, int w, int h)
{
    uint8_t *px;
    int x, y, i;
    if (!w)
        w = rint_(1, 150), h = rint_(1, 60);
    px = malloc((size_t)(w * h * bb));
    for (i = 0; i < w * h * bb; i++)
        px[i] = (uint8_t)rnd(256);
    x = rint_(-20, t->w - 1), y = rint_(-20, t->h - 1);
    dev->image(x, y, w, h, px, w * bb);
    sw_image(&t->s, x, y, w, h, px, w * bb);
    free(px);
}

/* Targets it must refuse: skipped and counted, nothing drawn */
static void bad_targets(void)
{
    rg_surface r = rg_of(&s2);
    uint32_t sk0, rf0, sk1, rf1;
    rg_sis_attach_skips(&sk0, &rf0);
    r.pitch_bytes = 1284;                       /* (not of 8 bytes) */
    dev->target(&r);
    dev->fill(0, 0, 10, 10, rpix());
    r = rg_of(&s2);
    r.off = SIS_STAGING_OFF - 1000u - base;     /* (over the layer's area) */
    dev->target(&r);
    dev->fill(0, 0, 10, 10, rpix());
    r = rg_of(&s2);
    r.bpp = bits_px == 8 ? 16 : 8;              /* (another depth's bytes than the mode's) */
    dev->target(&r);
    dev->mono(0, 0, 8, 1, bits, 1, 1, 2, 0);
    rg_sis_attach_skips(&sk1, &rf1);
    CHECK_EQ(sk1 - sk0, 3);
    CHECK_EQ(rf1 - rf0, 3);
    target(&scr, 0, 0, SW, SH);
    r = rg_of(&s1);
    r.pitch_bytes = 1284;                       /* (a source off the rule: skipped) */
    dev->copy_from(&r, 0, 0, 0, 0, 10, 10);
    rg_sis_attach_skips(&sk0, &rf0);
    CHECK_EQ(sk0 - sk1, 1);
    CHECK(same("bad targets"));
}

static void depth(int b, uint32_t at_off, int tq_on)
{
    surface *ts[4] = { &scr, &s1, &s2, &win };
    rg_attach a;
    rg_caps caps;
    uint32_t off;
    int i, k;
    card_fresh();
    if (tq_on)
        sr[0x27] = 0xC2;
    bits_px = b, bb = b == 8 ? 1 : b == 24 ? 3 : 2;
    base = at_off;
    place(&scr, base, SW, SH, SW);
    off = base + (uint32_t)(SW * bb * SH);
    place(&s1, off, 300, 200, 328);
    place(&s2, (off + 328u * (uint32_t)bb * 200 + 7) & ~7u, 500, 120, 520);
    place(&win, base + 80u * (uint32_t)scr.pitch_b + 100u * (uint32_t)bb, 200, 150, SW);
    used = off + 400u * 1024u;
    memset(vram, 0, VRAM_BYTES);
    memset(shadow, 0, used);
    /* 8284 D31 as 3D drawing leaves it: cleared at the attach by one expansion in the staging area */
    memcpy(regs + SIS_2D_DST, &(uint32_t){ 0x8012C000u }, 4);
    maps = unmaps = pci_writes = scratch_writes = 0;
    a = screen_at(base, (uint32_t)scr.pitch_b, SW, SH, (uint32_t)b);
    a.vram_bytes = 4u << 20;
    dev = rg_sis_attach(&a);
    CHECK(dev != NULL);
    if (!dev) {
        fprintf(stderr, "%d bits refused: %s\n", b, rg_sis_attach_why());
        return;
    }
    CHECK_EQ(strcmp(rg_sis_attach_why(), "attached"), 0);
    CHECK((sr[0x0B] & 0x60) == 0x60 && (sr[0x27] & 0xC0) == 0x40 && (sr[0x27] & 0x0F) == 0x02 && sr[0x05] == 0x21);
    CHECK_EQ(scratch_writes, 8 * bb);
    CHECK(!(r32(SIS_2D_DST) & SIS_2D_ECE_BUSY) && maps == 2 && pci_writes == 0);
    CHECK(sis.fb == NULL && sis.top == vram + SIS_STAGING_OFF && sis.mode_bpp == b && !sis.tq);
    dev->caps(&caps);
    CHECK(caps.vram_bytes == (4u << 20) && caps.cursor && dev->flags == 0);
    scratch_writes = 0;

    for (i = 0; i < 60; i++) {
        random_clip(ts[i % 4]);
        do_fill(ts[i % 4]);
    }
    CHECK(same("fill"));
    for (i = 0; i < 60; i++) {
        random_clip(ts[i % 4]);
        do_copy(ts[i % 4]);
    }
    CHECK(same("copy"));
    for (i = 0; i < 60; i++) {
        surface *t = ts[i % 4];
        random_clip(t);
        do_copy_from(t, i % 2 ? (t == &win ? &scr : &win) : ts[(i + 1 + (int)rnd(3)) % 4]);
    }
    CHECK(same("copy-from (the window and the screen overlapping)"));
    for (i = 0; i < 60; i++) {
        random_clip(ts[i % 4]);
        do_mono(ts[i % 4], 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_mono(&scr, 600, 300);
    CHECK(same("mono"));
    for (i = 0; i < 40; i++) {
        random_clip(ts[i % 4]);
        do_image(ts[i % 4], 0, 0);
    }
    target(&scr, 0, 0, SW, SH);
    do_image(&scr, SW, 200);
    CHECK(same("image"));
    for (i = 0; i < 400; i++) {
        surface *t = ts[rnd(4)];
        random_clip(t);
        k = (int)rnd(5);
        if (k == 0) do_fill(t);
        else if (k == 1) do_copy(t);
        else if (k == 2) do_copy_from(t, ts[rnd(4)]);
        else if (k == 3) do_mono(t, 0, 0);
        else do_image(t, 0, 0);
    }
    CHECK(same("mixed"));
    {
        uint32_t sk, rf;
        rg_sis_attach_skips(&sk, &rf);
        CHECK(sk == 0 && rf == 0);
    }
    bad_targets();
    if (b == 24) {                              /* (24 bits: a target not a multiple of 3 bytes in, or across) */
        rg_surface r = rg_of(&s1);
        uint32_t sk0, rf0, sk1, rf1;
        rg_sis_attach_skips(&sk0, &rf0);
        r.off += 8u;
        dev->target(&r);
        dev->fill(0, 0, 10, 10, 1);
        r = rg_of(&s1);
        r.pitch_bytes = 1000;                   /* (of 8 bytes, not of 3) */
        dev->target(&r);
        dev->fill(0, 0, 10, 10, 1);
        rg_sis_attach_skips(&sk1, &rf1);
        CHECK(sk1 - sk0 == 2 && rf1 - rf0 == 2);
        target(&scr, 0, 0, SW, SH);
        CHECK(same("24-bit thirds"));
    }
    /* the window turned off under the device (GLOS's guard): the sync and the detach don't wait on it */
    model_window_dead = 1;
    {
        const uint32_t t0 = now_us;
        CHECK_EQ(dev->sync(), 0);
        CHECK(now_us - t0 < 1000u);
    }
    model_window_dead = 0;
    CHECK(bad_writes == 0 && scratch_writes == 0);
    if (b == 16) {                              /* the cursor: its image in the layer's area, its registers */
        uint8_t am[512], xm[512];
        memset(am, 0, sizeof am), memset(xm, 0, sizeof xm);
        am[0] = 0x80, xm[0] = 0x40;
        CHECK_EQ(dev->cursor_load(0x1000u, am, xm), 0);     /* (the caller's offset unused) */
        dev->cursor_colours(0xFF0000u, 0x00FF00u);
        dev->cursor_move(-5, 100);
        dev->cursor_show(1);
        CHECK_EQ(vram[SIS_CURSOR_OFF], 0x90);   /* (10 01 00 00: see-through, colour 1, then colour 0 twice) */
        CHECK(sr[0x38] == 0xF5 && (sr[0x1E] >> 4) == 0xF && (sr[0x06] & 0x40) && sr[0x14] == 0x3F && sr[0x18] == 0x3F);
        CHECK(sr[0x1C] == 5 && sr[0x1D] == 100 && sr[0x05] == 0x21);
    }
    CHECK(dev->idle());
    rg_sis_detach();
    rg_sis_detach();                            /* (safe twice) */
    CHECK_EQ(strcmp(rg_sis_attach_why(), "detached"), 0);
    CHECK(maps == unmaps && sis.mmio == NULL && sis.top == NULL && pci_writes == 0);
    CHECK(sr[0x05] == 0x21 && sr[0x0B] == 0x04 && sr[0x27] == (tq_on ? 0xC2 : 0x02) && !(sr[0x06] & 0x40));
}

/* (2026-12-20) A stuck engine: 82AB D6 busy for good after the device's last sync, as a killed program can leave it.
   The sync, the drawing hooks and the detach: no engine register written, each call counted (rg_sis_attach_stuck),
   the sync -1, sis_dead set naming the hook, the wait bounded; the cursor's sequencer registers still written, the
   detach's put back; the next attach afresh. The device's own commands going on an engine stuck after them: the
   layer's wait before the next command refuses it, nothing written, the calls after it counted. */
static void stuck_engine(void)
{
    static uint8_t snap[sizeof regs], px[16 * 16 * 2];
    rg_attach a;
    rg_surface r;
    uint32_t t0;
    card_fresh();
    maps = unmaps = pci_writes = 0;
    bits_px = 16, bb = 2, base = 0;
    place(&scr, 0, SW, SH, SW);
    memset(vram, 0, VRAM_BYTES);
    memset(bits, 0xA5, 64);
    a = screen_at(0, (uint32_t)scr.pitch_b, SW, SH, 16);
    a.vram_bytes = 4u << 20;
    dev = rg_sis_attach(&a);
    CHECK(dev != NULL);
    if (!dev)
        return;
    r = rg_of(&scr);
    dev->target(&r);
    dev->fill(0, 0, 10, 10, 0x1234u);
    CHECK_EQ(dev->sync(), 0);
    CHECK_EQ(rg_sis_attach_stuck(), 0u);

    busy_reads = 1 << 30;
    memcpy(snap, regs, sizeof regs);
    t0 = now_us;
    CHECK_EQ(dev->sync(), -1);
    CHECK(now_us - t0 <= 100000u + 1000u);       /* (the attach's GUARD_US at most) */
    CHECK(sis_dead && !strcmp(sis_dead_why, "the attach's sync"));
    dev->target(&r);
    dev->fill(0, 0, 10, 10, 0x4321u);
    dev->copy(0, 0, 20, 20, 10, 10);
    dev->copy_from(&r, 0, 0, 40, 40, 10, 10);
    dev->image(100, 100, 16, 16, px, 32);
    dev->mono(0, 50, 16, 16, bits, 2, 0xFFFFu, 0u, 0);
    CHECK_EQ(dev->sync(), -1);
    CHECK(!memcmp(snap, regs, sizeof regs));
    CHECK_EQ(rg_sis_attach_stuck(), 7u);
    dev->cursor_move(10, 20);                   /* (the sequencer's registers: not the engine's) */
    CHECK(sr[0x1D] == 20 && sr[0x05] == 0x21);
    rg_sis_detach();
    CHECK(!memcmp(snap, regs, sizeof regs));
    CHECK(sr_as_found() && maps == unmaps && pci_writes == 0);
    busy_reads = 0;

    /* The next attach afresh, then its own commands going on an engine stuck after them */
    card_fresh();
    dev = rg_sis_attach(&a);
    CHECK(dev != NULL);
    if (!dev)
        return;
    CHECK(!sis_dead && rg_sis_attach_stuck() == 0u);
    dev->target(&r);
    dev->fill(0, 0, 10, 10, 0x1111u);
    busy_reads = 1 << 30;
    memcpy(snap, regs, sizeof regs);
    dev->fill(0, 0, 10, 10, 0x2222u);
    CHECK(sis_dead && !strcmp(sis_dead_why, "before a command"));
    dev->copy(0, 0, 20, 20, 10, 10);
    CHECK_EQ(rg_sis_attach_stuck(), 1u);
    CHECK_EQ(dev->sync(), -1);
    rg_sis_detach();
    CHECK(!memcmp(snap, regs, sizeof regs));
    CHECK(sr_as_found() && maps == unmaps && pci_writes == 0);
    busy_reads = 0;
}

int unit_main(void)
{
    vram = calloc(1, VRAM_BYTES);
    shadow = calloc(1, 4u << 20);
    if (!vram || !shadow)
        return 1;
    ids_and_pitches();
    refusals();
    depth(8, 0, 0);
    depth(15, 0x30000u, 0);
    depth(16, 0, 1);                            /* (the Turbo Queue on as found: off while attached, back after) */
    depth(24, 0x30000u, 0);
    stuck_engine();
    free(vram);
    free(shadow);
    return 0;
}
