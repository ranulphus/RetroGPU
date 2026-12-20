/* 3dlabs_attach.c - the Permedia 2's 2D on a screen someone else set (rg/3dlabs_dev.h's rg_3dlabs_attach; docs/3dlabs.md,
 * "The attach"): GLOS's desktop through its loadable 3dlabs module (GLOS's docs/v1/desktop-2d-plan.md), as s3_attach.c
 * is the ViRGE's.
 *
 * No BIOS, no mode set, no PCI configuration written, no VGA register touched; the RAMDAC only through the cursor's
 * hooks. The card is the Permedia 2 whose frame buffer aperture (BAR2, X.Org's, or BAR1: two 8 MB windows onto the same
 * memory) holds the screen, found by configuration reads alone; region 0 (BAR0, its first 64 KB) mapped through the
 * port; its memory the caller's figure, else MemConfig's (banks of 2 MB: X.Org's). The aperture must be the standard
 * view (no byte swap, packed 16-bit, SVGA or ROM access), so that the CPU's pixels are the engine's. The engine must be
 * idle (no input DMA counted, the graphics processor not active, the input FIFO empty: the settle's look, settle.c)
 * within 100 ms, by reads alone (bounded by the clock or by a count of reads, whichever ends first: GLOS's clock
 * stands still with interrupts off), and then answer a Sync; else no attach. Then the 2D state for the screen
 * (pm2_engine_init_at: X.Org's Permedia2InitializeEngine at the screen's width and depth), the screen the target. The
 * device it gives draws with the layer's 2D (engine2d.c, as PM2TWOD and PATTACH prove it), its surfaces' offsets
 * counted from the screen's first pixel (rg_attach): the screen's place in the card's memory is added here.
 *
 * The engine addresses every buffer as base + y x W + x pixels, W from TI's table of partial products: a surface whose
 * pitch isn't such a width in pixels, or whose first pixel isn't 8-byte aligned and a whole pixel from the memory's
 * start (24 bits: a multiple of 3), can't be its target. The hooks can't refuse, so such a target turns the drawing
 * hooks off until the next good one, the calls counted (rg_3dlabs_attach_skips); a caller that keeps to the rule
 * (rg_3dlabs_pitch_ok; every surface inside the screen, as GLOS's rgdesk.c gives them, does) has none.
 *
 * A stuck engine (radeon_attach.c's rule since 2026-12-20, after athlon64's X1650 Pro hung at GLOS's detach of a
 * device whose engine a killed program left busy): no hook and no detach writes a graphics register (the input FIFO's)
 * until region 0 has said, by reads alone, bounded by the clock and by a count of reads, that the engine takes them:
 * idle (no input DMA counted, the FIFO empty, the graphics processor not active: the settle's look) within GUARD_US
 * when the device gave it nothing since its last Sync (someone else's work, or stuck), or, with the device's own work
 * still going, room in the FIFO for a hook's first writes (one read; the layer's pm2_fifo_wait bounds the rest). Not
 * so: the hook writes nothing and the layer writes the engine no more (pm2_dead), said once through pm2_trace where
 * one is set, each such call counted (rg_3dlabs_attach_stuck), the sync -1, until the next attach. The sync's own
 * Sync (two FIFO writes) goes only to an engine read idle. The RAMDAC's registers (the cursor's) aren't the FIFO's.
 *
 * A file of its own that nothing DOS-GL or Glide builds links (their Permedia 2 device is 3dlabs.c), FPU-free: `make
 * kmod-3dlabs` builds it with the layer's chip.c, wait.c, fifo.c, dma.c, width.c, engine2d.c and cursor.c (not mode.c,
 * mclk.c, tri.c or tex.c) with GLOS's kernel flags into one relocatable object, GLOS's module's. */
#include "rg/device.h"
#include "rg/3dlabs_dev.h"
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "mga/sys.h"
#include <string.h>

#define APERTURE_BYTES  0x800000u       /* BAR1 and BAR2: 8 MB windows onto the card's memory */
#define MAX_COORD       2048            /* the rectangle's 12-bit fields; the layer clips to 2047 */
#define IDLE_US         100000u         /* the engine idle at the attach within this, or no attach */
#define SYNC_US         500000u
#define GUARD_US        100000u         /* a hook's wait for an engine it gave nothing since its Sync (stuck after) */
#define ROOM_OP         16u             /* FIFO entries a drawing hook's first writes want (a fill's 7, a target's 3) */
#define AP_NOT_STANDARD 0x3FBu          /* ApertureOne/Two: byte control, packed 16-bit, SVGA and ROM access (TI HRM
                                           3.2.11-12; bit 2 reserved) */
#define GP_ACTIVE       0x80000000u     /* FIFODiscon bit 31 */

static struct {
    int on;
    uint32_t base;                      /* the screen's first byte in the card's memory (phys - the aperture's) */
    uint32_t aperture;                  /* the aperture's physical address (BAR2's, or BAR1's) */
    rg_surface screen;                  /* (offset 0: the screen) */
    int target_ok, target_bpp;          /* the last target the engine's (its depth as the engine draws it) */
    int cursor_shown;
    int work;                           /* graphics registers written since the last Sync came back */
    uint32_t skipped, refused;          /* drawing calls skipped, targets refused (rg_3dlabs_attach_skips) */
    uint32_t stuck;                     /* hook calls refused, the engine stuck (rg_3dlabs_attach_stuck) */
} att;
static const char *why = "never attached";

static uint32_t cfg_read(int bus, int dev, int reg)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (uint32_t)(reg & 0xFC));
    return sys_inl(0xCFC);
}

int rg_3dlabs_pci_match(unsigned vendor, unsigned device)
{
    return (vendor == PM2_PCI_VENDOR_TI && device == PM2_PCI_TVP4020)
           || (vendor == PM2_PCI_VENDOR_3DLABS && device == PM2_PCI_PERMEDIA2);
}

const char *rg_3dlabs_attach_why(void) { return why; }

void rg_3dlabs_attach_skips(uint32_t *calls, uint32_t *targets)
{
    if (calls)
        *calls = att.skipped;
    if (targets)
        *targets = att.refused;
}

uint32_t rg_3dlabs_attach_stuck(void) { return att.stuck; }

static uint32_t engine_bpp(uint32_t bpp) { return bpp == 15 ? 16u : bpp; }

int rg_3dlabs_pitch_ok(uint32_t pitch_bytes, uint32_t bpp)
{
    const uint32_t b = engine_bpp(bpp), bpb = b / 8u;
    if ((b != 8 && b != 16 && b != 24 && b != 32) || !pitch_bytes || pitch_bytes % bpb)
        return 0;
    return pm2_width_pp(pitch_bytes / bpb, NULL) == pitch_bytes / bpb;
}

uint32_t rg_3dlabs_pitch_bytes(uint32_t width, uint32_t bpp)
{
    const uint32_t b = engine_bpp(bpp);
    if ((b != 8 && b != 16 && b != 24 && b != 32) || !width)
        return 0;
    return pm2_width_pp(width, NULL) * (b / 8u);
}

/* The Permedia 2 whose BAR2 or BAR1 aperture holds phys: 0 with c's PCI fields filled (the rest 0) and *ap the
   aperture's address; -1 no Permedia 2 at all; -2 one or more, none holding phys. (Buses 0-7, function 0, as the
   layer's pm2_find.) */
static int find(uint32_t phys, pm2_chip *c, uint32_t *ap)
{
    int bus, dev, seen = 0, k;
    for (bus = 0; bus < 8; bus++)
        for (dev = 0; dev < 32; dev++) {
            const uint32_t id = cfg_read(bus, dev, 0);
            if ((id & 0xFFFFu) == 0xFFFFu || !rg_3dlabs_pci_match(id & 0xFFFFu, id >> 16))
                continue;
            seen = 1;
            for (k = 0; k < 2; k++) {           /* (BAR2 first: the frame buffer X.Org and the layer use) */
                const uint32_t bar = cfg_read(bus, dev, k ? 0x14 : 0x18), base = bar & 0xFFFFFFF0u;
                if ((bar & 1u) || !base || phys < base || phys - base >= APERTURE_BYTES)
                    continue;
                memset(c, 0, sizeof *c);
                c->bus = bus, c->dev = dev;
                c->vendor = (uint16_t)id, c->device_id = (uint16_t)(id >> 16);
                c->revision = (uint8_t)cfg_read(bus, dev, 0x08);
                c->pci_command = (uint16_t)cfg_read(bus, dev, 0x04);
                c->r0_phys = cfg_read(bus, dev, 0x10) & 0xFFFFFFF0u;
                c->ap1_phys = cfg_read(bus, dev, 0x14) & 0xFFFFFFF0u;
                c->fb_phys = cfg_read(bus, dev, 0x18) & 0xFFFFFFF0u;
                *ap = base;
                return 0;
            }
        }
    return seen ? -2 : -1;
}

/* The settle's idle (settle.c's pm2_idle_regs), by reads: no input DMA left, the FIFO empty, the processor not active */
static int idle_regs(const volatile uint32_t *r)
{
    return !(r[PM2_R0_DMA_COUNT >> 2] & 0xFFFFu) && r[PM2_R0_IN_FIFO_SPACE >> 2] >= 256u
           && !(r[PM2_R0_FIFO_DISCON >> 2] & GP_ACTIVE);
}

/* The engine takes writes: idle; or, own (the device's work still going), room for a hook's first writes (one read) */
static int ready_regs(const volatile uint32_t *r, int own)
{
    return (own && r[PM2_R0_IN_FIFO_SPACE >> 2] >= ROOM_OP) || idle_regs(r);
}

/* The engine ready (above) through region 0 at r within us microseconds, or within twice as many looks, whichever
   ends first: GLOS's clock is the timer's ticks, which stand still with interrupts off, and the layer's waits
   (pm2_wait_over) end only once the clock says so; the clock read only once the first look found it busy. 1, or 0.
   The attach's wait (its own mapping, before the layer's chip is set) and the hooks' (the layer's). */
static int regs_ready_within(const volatile uint32_t *r, uint32_t us, int own)
{
    uint32_t t0, n = 0;
    if (ready_regs(r, own))
        return 1;
    t0 = sys_time_us();
    while (!ready_regs(r, own))
        if (sys_time_us() - t0 >= us || ++n >= 2u * us)
            return 0;
    return 1;
}

static int ready_within(uint32_t us, int own) { return regs_ready_within(pm2.r0, us, own); }

/* The engine stuck at a hook: no more writes to it (pm2_dead: the layer's waits fail at once, nothing written), said
   once, the call counted. 0. */
static int stuck(const char *step)
{
    if (!pm2_dead && pm2_trace)
        pm2_trace(step, pm2.r0[PM2_R0_IN_FIFO_SPACE >> 2], pm2.r0[PM2_R0_FIFO_DISCON >> 2]);
    pm2_dead = 1;
    att.stuck++;
    return 0;
}

/* Before a hook's first graphics register write: the engine takes writes (one read while the device's work is
   going); 1. Else nothing written: 0, the engine stuck (above). */
static int engine_ok(const char *step)
{
    if (pm2_dead || !pm2.r0) {
        att.stuck++;
        return 0;
    }
    if (!ready_within(GUARD_US, att.work))
        return stuck(step);
    att.work = 1;
    return 1;
}

/* A drawing call: the target the engine's and the engine taking writes, 1; else 0, counted (no target: the rule's
   skip, or the engine's when it was stopped at the target) */
static int draw_ok(const char *step)
{
    if (!att.target_ok) {
        if (pm2_dead)
            att.stuck++;
        else
            att.skipped++;
        return 0;
    }
    return engine_ok(step);
}

/* ---- The device's hooks ------------------------------------------------------------------------------------------ */

/* The surface the engine's target if it can address it (the rule above, and inside the card's memory); else the
   drawing hooks skip until the next target */
static void a_target(const rg_surface *s)
{
    const int b = (int)engine_bpp((uint32_t)s->bpp), bpb = b / 8;
    const uint32_t off = att.base + s->off;      /* (a surface before the screen: its offset wraps, as rg_attach has it) */
    att.target_ok = 0;
    if (!att.on)
        return;
    if ((b != 8 && b != 16 && b != 24 && b != 32) || s->width <= 0 || s->height <= 0 || s->width > MAX_COORD
        || s->height > MAX_COORD || s->pitch_bytes < s->width * bpb || !rg_3dlabs_pitch_ok((uint32_t)s->pitch_bytes,
        (uint32_t)b) || (off & 7u) || off % (uint32_t)bpb || off >= pm2.vram_bytes
        || (uint32_t)s->pitch_bytes * (uint32_t)(s->height - 1) + (uint32_t)(s->width * bpb) > pm2.vram_bytes - off) {
        att.refused++;
        return;
    }
    if (!engine_ok("attach-stuck-target") || pm2_set_target(off, s->pitch_bytes, b) < 0)
        return;                                         /* (the engine stopped: stuck, or its FIFO wait ran out) */
    pm2_set_clip(0, 0, s->width, s->height);
    att.target_ok = 1, att.target_bpp = b;
}

static void a_clip(int x0, int y0, int x1, int y1)
{
    if (att.target_ok)
        pm2_set_clip(x0, y0, x1, y1);
}

static void a_fill(int x, int y, int w, int h, uint32_t pixel)
{
    if (draw_ok("attach-stuck-fill"))
        pm2_fill(x, y, w, h, pixel);
}

static void a_copy(int sx, int sy, int dx, int dy, int w, int h)
{
    if (draw_ok("attach-stuck-copy"))
        pm2_copy(sx, sy, dx, dy, w, h);
}

/* (the source any pitch of whole pixels: another width goes a row at a time; its depth the target's) */
static void a_copy_from(const rg_surface *src, int sx, int sy, int dx, int dy, int w, int h)
{
    const uint32_t off = att.base + src->off;
    if (att.target_ok && ((int)engine_bpp((uint32_t)src->bpp) != att.target_bpp || off >= pm2.vram_bytes)) {
        att.skipped++;
        return;
    }
    if (draw_ok("attach-stuck-copy_from") && pm2_copy_from(off, src->pitch_bytes, sx, sy, dx, dy, w, h) < 0)
        att.skipped++;
}

static void a_image(int x, int y, int w, int h, const void *px, int stride)
{
    if (draw_ok("attach-stuck-image"))
        pm2_image(x, y, w, h, px, stride);
}

static void a_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, int flags)
{
    if (draw_ok("attach-stuck-mono"))
        pm2_mono(x, y, w, h, bits, stride, fg, bg, (flags & RG_MONO_TRANSPARENT) ? PM2_MONO_TRANSPARENT : 0u);
}

/* The cursor: the RAMDAC's own (cursor.c, PM2CURS's), its image in the RAMDAC, not at off */
static int a_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    (void)off;
    if (!att.on)
        return -1;
    pm2_cursor_load(and_mask, xor_mask);
    return 0;
}

static void a_cursor_colours(uint32_t c0, uint32_t c1)
{
    if (att.on)
        pm2_cursor_colours(c0, c1);
}

static void a_cursor_show(int on)
{
    if (!att.on)
        return;
    pm2_cursor_show(on);
    att.cursor_shown = on;
}

static void a_cursor_move(int x, int y)
{
    if (att.on)
        pm2_cursor_move(x, y);
}

static int a_surface(int which, rg_surface *s)
{
    if (!att.on || which != RG_SURF_FRONT)
        return -1;
    *s = att.screen;
    return 0;
}

static int a_idle(void) { return !pm2.r0 || pm2_idle(); }

/* Everything drawn: 0; -1 the engine stuck (nothing written: read idle first, within SYNC_US with the device's work
   still going, else GUARD_US; only then the layer's Sync), or not attached */
static int a_sync(void)
{
    if (!att.on || !pm2.r0)
        return -1;
    if (pm2_dead) {
        att.stuck++;
        return -1;
    }
    if (!ready_within(att.work ? SYNC_US : GUARD_US, 0)) {
        stuck("attach-stuck-sync");
        return -1;
    }
    if (pm2_sync(SYNC_US) < 0)
        return -1;
    att.work = 0;
    return 0;
}

static void a_caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = pm2.vram_bytes;
    c->max_color_bits = 32;
    c->cursor = 1;
}

static void a_info(rg_info *i)
{
    memset(i, 0, sizeof *i);
    i->chip_name = pm2.vendor == PM2_PCI_VENDOR_TI ? "TI TVP4020 (3Dlabs Permedia 2)" : "3Dlabs Permedia 2";
    i->device_id = pm2.device_id;
    i->revision = pm2.revision;
    i->vram_bytes = pm2.vram_bytes;
    i->fb_phys = att.aperture;
    i->mmio_phys = pm2.r0_phys;
    i->fifo_depth = pm2.fifo_idle;
    i->display_width = i->picture_width = att.on ? att.screen.width : 0;
    i->display_height = i->picture_height = att.on ? att.screen.height : 0;
    i->fit = att.on ? "native" : 0;
}

/* (flags 0: no known partial gap. Transparent mono is the layer's one pass of the foreground through the mask, byte-exact
   on bench E since PM1 (PM2TWOD: about half of each run's pictures transparent); 24 bits draws everything (TI: every
   pixel operation but block fills, which the layer uses there for greys only).) */
static const rg_device attached = {
    .name = "3dlabs",
    .caps = a_caps,
    .surface = a_surface,
    .target = a_target,
    .clip = a_clip,
    .fill = a_fill,
    .copy = a_copy,
    .copy_from = a_copy_from,
    .image = a_image,
    .mono = a_mono,
    .cursor_load = a_cursor_load,
    .cursor_colours = a_cursor_colours,
    .cursor_show = a_cursor_show,
    .cursor_move = a_cursor_move,
    .idle = a_idle,
    .sync = a_sync,
    .info = a_info,
};

/* ---- Attach and detach ------------------------------------------------------------------------------------------- */

/* The mapping gone, the layer's chip empty (its FIFO's room unknown) */
static void undo(void)
{
    if (pm2.r0)
        sys_unmap_phys(pm2.r0, PM2_R0_MAP_BYTES);
    memset(&pm2, 0, sizeof pm2);
    pm2_fifo_forget();
    att.on = att.target_ok = att.cursor_shown = 0;
}

const struct rg_device *rg_3dlabs_attach(const rg_attach *a)
{
    uint32_t b, bpb, mcf, ap;
    int r;
    pm2_chip c;
    rg_3dlabs_detach();
    att.skipped = att.refused = att.stuck = 0;
    att.work = 0;
    if (!a || a->size < sizeof *a) {
        why = "no screen, or an older rg_attach";
        return 0;
    }
    b = engine_bpp(a->bpp);
    if (a->bpp != 8 && a->bpp != 15 && a->bpp != 16 && a->bpp != 24 && a->bpp != 32) {
        why = "not 8, 15, 16, 24 or 32 bits";
        return 0;
    }
    bpb = b / 8u;
    if (!a->width || !a->height || a->width > MAX_COORD || a->height > MAX_COORD) {
        why = "a screen past the engine's 2048 x 2048";
        return 0;
    }
    if (a->pitch_bytes % bpb || a->pitch_bytes < a->width * bpb) {
        why = "a pitch not of whole pixels, or short of the width";
        return 0;
    }
    if (!rg_3dlabs_pitch_ok(a->pitch_bytes, b)) {
        why = "a pitch the engine can't address: not a width of TI's table in pixels (sums of three of 32, 64, ..., "
              "1024: 640, 800, 1024, 1152, 1280, 1600 and 2048 among them; rg_3dlabs_pitch_bytes)";
        return 0;
    }
    if ((r = find(a->phys, &c, &ap)) != 0) {
        why = r == -1 ? "no Permedia 2 (104C:3D07, 3D3D:0007) on PCI buses 0-7"
                      : "no Permedia 2 whose aperture (BAR2 or BAR1, 8 MB) holds the screen";
        return 0;
    }
    att.base = a->phys - ap, att.aperture = ap;
    if ((att.base & 7u) || att.base % bpb) {
        why = "the screen's first pixel not 8-byte aligned, or not a whole pixel from the card's memory's start";
        return 0;
    }
    if (!(c.pci_command & 0x0002u) || !c.r0_phys) {
        why = "the card's memory decoding off, or no region 0 (BAR0)";
        return 0;
    }
    /* Region 0, read only until the engine is found idle */
    c.r0 = (volatile uint32_t *)sys_map_phys(c.r0_phys, PM2_R0_MAP_BYTES);
    if (!c.r0) {
        why = "the registers' mapping refused";
        return 0;
    }
    mcf = c.r0[PM2_R0_MEM_CONFIG >> 2];
    if (mcf == 0xFFFFFFFFu || (c.r0[PM2_R0_RESET_STATUS >> 2] & 0x80000000u)) {
        why = mcf == 0xFFFFFFFFu ? "region 0 reads all ones" : "a software reset under way";
        sys_unmap_phys(c.r0, PM2_R0_MAP_BYTES);
        return 0;
    }
    c.vram_bytes = a->vram_bytes ? a->vram_bytes : (((mcf >> 29) & 3u) + 1u) << 21;
    if (att.base >= c.vram_bytes || a->pitch_bytes * (a->height - 1u) + a->width * bpb > c.vram_bytes - att.base) {
        why = "the screen past the card's memory";
        sys_unmap_phys(c.r0, PM2_R0_MAP_BYTES);
        return 0;
    }
    if (c.r0[(ap == c.fb_phys ? PM2_R0_APERTURE_TWO : PM2_R0_APERTURE_ONE) >> 2] & AP_NOT_STANDARD) {
        why = "the aperture holding the screen isn't the standard view (byte swap, packed 16-bit, SVGA or ROM access): "
              "the CPU's pixels and the engine's would differ";
        sys_unmap_phys(c.r0, PM2_R0_MAP_BYTES);
        return 0;
    }
    if (!regs_ready_within(c.r0, IDLE_US, 0)) {    /* (by the clock or by its looks: neither alone can hold it) */
        why = "the engine busy: an input DMA transfer counted, the graphics processor active or its FIFO not empty "
              "for 100 ms";
        sys_unmap_phys(c.r0, PM2_R0_MAP_BYTES);
        return 0;
    }
    /* The layer's chip is the attach's from here (its FIFO's room, its engine's state): a Sync, then the 2D state */
    c.fifo_idle = c.r0[PM2_R0_IN_FIFO_SPACE >> 2];
    pm2 = c;
    pm2_dead = 0;
    pm2_fifo_forget();
    if (pm2_sync(IDLE_US) < 0) {
        why = "the engine didn't answer a Sync within 100 ms";
        undo();
        pm2_dead = 0;
        return 0;
    }
    if (pm2_engine_init_at(att.base, (int)a->pitch_bytes, (int)b) < 0) {
        why = "the engine's 2D state not taken (no Sync after it)";
        undo();
        pm2_dead = 0;
        return 0;
    }
    att.screen.off = 0;
    att.screen.pitch_bytes = (int)a->pitch_bytes;
    att.screen.bpp = (int)a->bpp;
    att.screen.width = (int)a->width;
    att.screen.height = (int)a->height;
    att.on = 1;
    att.cursor_shown = 0;
    att.target_ok = 1, att.target_bpp = (int)b;
    pm2_set_clip(0, 0, (int)a->width, (int)a->height);
    why = "attached";
    return &attached;
}

void rg_3dlabs_detach(void)
{
    if (!att.on)
        return;
    if (!pm2_dead) {                            /* (the engine idle: everything drawn; a Sync only to an engine read
                                                   idle: else stuck, the settle's, nothing written) */
        if (ready_within(att.work ? SYNC_US : GUARD_US, 0))
            (void)pm2_sync(SYNC_US);
        else
            stuck("attach-stuck-detach");
    }
    if (att.cursor_shown)
        pm2_cursor_show(0);
    undo();
    why = "detached";
}
