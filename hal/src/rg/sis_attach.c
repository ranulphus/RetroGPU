/* sis_attach.c - the SiS 6326's 2D on a screen someone else set (rg/sis_dev.h's rg_sis_attach; docs/sis.md, "The
 * attach"): GLOS's desktop through its loadable sis module (GLOS's docs/v1/desktop-2d-plan.md), as s3_attach.c is the
 * ViRGE's, 3dlabs_attach.c the Permedia 2's and radeon_attach.c the Radeons'.
 *
 * No BIOS, no mode set, no PCI configuration written, no standard VGA register written. The card is the 6326 whose
 * BAR 0 holds the screen in its low 4 MB (what its display, 2D engine and cursor reach: they wrap at 22 bits), found
 * by configuration reads alone. Its registers (BAR 1, 64 KB) and the layer's own area of its memory (the low 4 MB's
 * last 128 KB, from 3E0000h: the staging for images and pictures, the Turbo Queue's place, the cursor's image) are
 * mapped through the port; nothing more of its memory. The register window decodes only in a graphics mode, with
 * SR0B D[6:5] = 11 (the window at BAR 1) and SR27 D6 (the engine's registers): GLOS's mode set (the BIOS's) needn't
 * leave them so, so the attach turns them on where they aren't, SR05's lock opened around the writes and put back as
 * found, and the detach puts those bits back as found (as the s3 attach does CR53). Reads first: a graphics mode
 * (GR06 bit 0), the 3D engine off (SR39 D2: a program's 3D session not settled is GLOS's settle's), the window
 * answering (82AA not ffff), the engine idle (82AB D6 clear) within 100 ms; then the Turbo Queue off if it was on
 * (SR27 D7: with it the engine loses work, docs/sis.md "The queue"), 8284 D31 left set by 3D drawing cleared by one
 * expansion in the staging area (the layer's sis_ece_flush, as DOS-GL's device does at its open). The device it gives
 * draws with the layer's 2D (engine2d.c, queue.c, as SISTWOD proves it): the engine idle before each command, no
 * Turbo Queue, mono rows padded to 8 bytes in the staging area. The engine takes its depth from the mode, so every
 * target has the mode's bytes a pixel (15 and 16 alike). Its memory is the low 4 MB whatever SR0C says (8 MB on the
 * P3's card: VBE says 4096 KB, and the engine can't address more), and every surface must lie below 3E0000h
 * (RG_SIS_SURFACE_END), the layer's area above it.
 *
 * The rule for a surface: its pitch a multiple of 8 bytes up to 4088 (rg_sis_pitch_ok), its depth's bytes the mode's,
 * all of it below RG_SIS_SURFACE_END, at most 4096 x 4096 (the width and height registers' 12 bits; the layer splits
 * wider rows), at 24 bits its first byte and pitch multiples of 3 bytes from the card's memory's start (the layer's
 * 24-bit expansion, three bits a pixel, as SATTACH proved it). Its first byte may otherwise be anywhere: the engine's
 * addresses are bytes. The hooks can't refuse, so a target
 * that breaks the rule turns the drawing hooks off until the next good one, each call skipped and counted
 * (rg_sis_attach_skips), as the Permedia 2's and the Radeon's attaches do; a copy from another surface of the
 * target's pitch whose pixels overlap the target's (two surfaces of one screen: GLOS's windows) goes through one frame
 * holding both, so the layer's copy within a surface orders it.
 *
 * Waits: the attach's, the sync's and the detach's are bounded by the clock and, apart, by a count of register reads
 * (GLOS's clock is the timer's ticks, which stand still with interrupts off: a mode set from a trap), and end at once
 * if the register window reads ffff (GLOS's guard turned it off: nothing to wait for); the drawing hooks' are the
 * layer's (queue.c: the clock and the reads together, and in GLOS's kernel a cap on the reads alone).
 *
 * A stuck engine (radeon_attach.c's rule since 2026-12-20, after athlon64's X1650 Pro hung at GLOS's detach of a
 * device whose engine a killed program left busy): the layer already writes a command only into an engine read idle
 * (queue.c, before each command: 500 ms, then sis_dead and nothing written); a drawing hook given an engine the device
 * gave nothing since its last sync (someone else's work, or stuck) reads it idle first itself within GUARD_US (the
 * layer's look twice, a few reads, when it is), and the sync and the detach only read. Not idle: nothing written, the layer stopped (sis_dead,
 * its sis_dead_why the hook's), each such call counted (rg_sis_attach_stuck), the sync -1, until the next attach. The
 * cursor's and the window's registers are the sequencer's, not the engine's.
 *
 * A file of its own that nothing DOS-GL or Glide builds links (their SiS device is sis.c), FPU-free: `make kmod-sis`
 * builds it with the layer's chip.c, queue.c, engine2d.c, cursor.c and recover.c (not tri.c and tex.c: the 3D, FPU
 * code) with GLOS's kernel flags into one relocatable object, GLOS's module's. */
#include "rg/device.h"
#include "rg/sis_dev.h"
#include "sis/sis6326.h"
#include "sis/regs_sis6326.h"
#include "mga/sys.h"
#include <string.h>

#define PITCH_MAX   4088u               /* the pitch registers' 12 bits, a multiple of 8 */
#define COORD_MAX   4096                /* the width (bytes) and height registers' 12 bits; the layer's clip */
#define IDLE_US     100000u             /* the engine idle at the attach within this, or no attach */
#define SYNC_US     500000u
#define GUARD_US    100000u             /* a hook's wait for an engine it gave nothing since its sync (stuck after) */
#define SURF_END    RG_SIS_SURFACE_END

/* 24 bits (packed): offered (docs/sis.md, "The attach": the BIOS's 24-bit modes, and SISTWOD 24 and SATTACH 24
   byte-exact on the P3's card) */
#define OFFER_24    1

static struct {
    int on;
    uint32_t bar0;                      /* BAR 0: the card's memory from its start */
    uint32_t base;                      /* the screen's first byte in the card's memory (phys - BAR 0) */
    rg_surface screen;                  /* (offset 0: the screen) */
    int bytes;                          /* the mode's bytes a pixel: every target's */
    /* the target */
    int target_ok;
    uint32_t toff;                      /* its first byte's card offset */
    int tpitch, tbpp, tw, th;
    int cx0, cy0, cx1, cy1;             /* the clip, within it */
    int cursor_shown;
    uint8_t sr0b, sr27;                 /* as found at the attach */
    int regs_set;                       /* SR0B's window bits or SR27's engine bits turned on (or SR27's queue off) */
    int work;                           /* commands given since the last sync read the engine idle */
    uint32_t skipped, refused;          /* drawing calls skipped, targets refused (rg_sis_attach_skips) */
    uint32_t stuck;                     /* hook calls refused, the engine stuck (rg_sis_attach_stuck) */
} at;
static const char *why = "never attached";

static uint32_t cfg_read(int bus, int dev, int reg)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (uint32_t)(reg & 0xFC));
    return sys_inl(0xCFC);
}

int rg_sis_pci_match(unsigned vendor, unsigned device)
{
    return vendor == SIS6326_PCI_VENDOR && device == SIS6326_PCI_DEVICE;
}

const char *rg_sis_attach_why(void) { return why; }

void rg_sis_attach_skips(uint32_t *calls, uint32_t *targets)
{
    if (calls)
        *calls = at.skipped;
    if (targets)
        *targets = at.refused;
}

uint32_t rg_sis_attach_stuck(void) { return at.stuck; }

static uint32_t bytes_of(uint32_t bpp)
{
    return bpp == 8 ? 1u : bpp == 15 || bpp == 16 ? 2u : bpp == 24 && OFFER_24 ? 3u : 0u;
}

int rg_sis_pitch_ok(uint32_t pitch_bytes, uint32_t bpp)
{
    return bytes_of(bpp) && pitch_bytes && !(pitch_bytes & 7u) && pitch_bytes <= PITCH_MAX;
}

uint32_t rg_sis_pitch_bytes(uint32_t width, uint32_t bpp)
{
    const uint32_t b = bytes_of(bpp);
    uint32_t p;
    if (!b || !width || width > PITCH_MAX)
        return 0;
    p = (width * b + 7u) & ~7u;
    return p <= PITCH_MAX ? p : 0u;
}

/* The 6326 whose BAR 0 holds phys in its low 4 MB (class 03, function 0, buses 0-7): 0 with c's PCI fields filled (the
   rest 0); -1 no 6326 at all; -2 one or more, none holding phys there */
static int find(uint32_t phys, sis_chip *c)
{
    int bus, dev, seen = 0;
    for (bus = 0; bus < 8; bus++)
        for (dev = 0; dev < 32; dev++) {
            const uint32_t id = cfg_read(bus, dev, 0);
            uint32_t bar, base;
            if ((id & 0xFFFFu) == 0xFFFFu || !rg_sis_pci_match(id & 0xFFFFu, id >> 16)
                || (cfg_read(bus, dev, 0x08) >> 24) != 0x03u)
                continue;
            seen = 1;
            bar = cfg_read(bus, dev, 0x10);
            base = bar & 0xFFFFFFF0u;
            if ((bar & 1u) || !base || phys < base || phys - base >= SIS6326_LOW_BYTES)
                continue;                       /* (an I/O BAR, unset, or the screen elsewhere) */
            memset(c, 0, sizeof *c);
            c->bus = bus, c->dev = dev;
            c->device_id = (uint16_t)(id >> 16);
            c->revision = (uint8_t)cfg_read(bus, dev, 0x08);
            c->fb_phys = base;
            c->mmio_phys = cfg_read(bus, dev, 0x14) & 0xFFFFFFF0u;
            return 0;
        }
    return seen ? -2 : -1;
}

/* SR05's lock opened (86h; A1h reads back while open) for the extension registers; put back as found by sr_close
   (X.Org's way: left open if it was, else locked) */
static uint8_t sr_open(void)
{
    const uint8_t lock = sis_sr_read(SIS_SR_LOCK);
    if (lock != 0xA1)
        sis_sr_write(SIS_SR_LOCK, 0x86);
    return lock;
}

static void sr_close(uint8_t lock)
{
    if (lock != 0xA1)
        sis_sr_write(SIS_SR_LOCK, 0x00);
}

/* A graphics mode (GR06 bit 0), the graphics controller's index put back */
static int graphics_mode(void)
{
    const uint8_t idx = sys_inb(0x3CE);
    uint8_t v;
    sys_outb(0x3CE, 0x06);
    v = sys_inb(0x3CF);
    sys_outb(0x3CE, idx);
    return v & 1u;
}

/* The register window reading all ones: turned off since the attach (GLOS's guard puts SR0B and SR27 back as its
   text-mode snapshot at a session's end) or never decoding */
static int window_off(void) { return sis_rd16(SIS_2D_CMD) == 0xFFFF && sis_rd16(SIS_2D_QSTATUS) == 0xFFFF; }

/* The engine idle (queue.c's rule: 82AB D6; 8284 D31 only while an expansion of ours is out) twice running within us
   microseconds by the clock, and within twice as many register reads, whichever ends first; a window turned off
   counts as idle (nothing of the device's left to wait for there: what the engine was given it finishes whatever the
   window). 1, or 0. */
static int idle_within(uint32_t us)
{
    const uint32_t t0 = sys_time_us();
    uint32_t n = 0;
    for (;;) {
        if (!sis_busy_now() && !sis_busy_now())
            return 1;
        if (window_off())
            return 1;
        if (++n >= 2u * us || ((n & 63u) == 0 && sys_time_us() - t0 >= us))
            return 0;
    }
}

/* The engine stuck at a hook: the layer stopped (sis_dead, why: the hook's; nothing more written to the engine), the
   call counted. 0. */
static int stuck(const char *where)
{
    if (!sis_dead) {
        sis_dead = 1;
        sis_dead_why = where;
        sis_dead_status = sis_rd16(SIS_2D_CMD);
        sis_dead_dst = sis_rd32(SIS_2D_DST);
    }
    at.stuck++;
    return 0;
}

/* Before a drawing hook's first command: with the device's own commands going, the layer's wait before each command
   (nothing more read here); else the engine read idle within GUARD_US; 1. Else nothing written: 0, stuck (above). */
static int engine_ok(const char *where)
{
    if (sis_dead) {
        at.stuck++;
        return 0;
    }
    if (!at.work && !idle_within(GUARD_US))
        return stuck(where);
    at.work = 1;
    return 1;
}

/* ---- The device's hooks ------------------------------------------------------------------------------------------ */

/* A rectangle of a surface at card offset off, pitch bytes a row, of the target's depth, inside the surfaces' area;
   at 24 bits its first byte and pitch multiples of 3 bytes from the card's memory's start (the enhanced colour
   expansion picks each byte's colour byte by its place: SATTACH proved the engine so, docs/sis.md "The attach") */
static int rect_ok(uint32_t off, int pitch, int x, int y, int w, int h)
{
    const uint32_t b = (uint32_t)at.bytes;
    return x >= 0 && y >= 0 && w > 0 && h > 0 && x + w <= COORD_MAX && y + h <= COORD_MAX && off < SURF_END
           && (b != 3 || (!(off % 3u) && !((uint32_t)pitch % 3u)))
           && (uint32_t)(y + h - 1) * (uint32_t)pitch + (uint32_t)(x + w) * b <= SURF_END - off;
}

/* The surface the engine's target if it can address it (the rule above); else the drawing hooks skip until the next
   target. The clip: the whole surface. */
static void a_target(const rg_surface *s)
{
    const uint32_t b = bytes_of((uint32_t)s->bpp), off = at.base + s->off;   /* (a surface before the screen: its
                                                                                 offset wraps, as rg_attach has it) */
    at.target_ok = 0;
    if (!at.on)
        return;
    if (b != (uint32_t)at.bytes || s->width <= 0 || s->height <= 0 || s->pitch_bytes < s->width * (int)b
        || !rg_sis_pitch_ok((uint32_t)s->pitch_bytes, (uint32_t)s->bpp)
        || !rect_ok(off, s->pitch_bytes, 0, 0, s->width, s->height)) {
        at.refused++;
        return;
    }
    at.toff = off, at.tpitch = s->pitch_bytes, at.tbpp = s->bpp, at.tw = s->width, at.th = s->height;
    at.cx0 = at.cy0 = 0, at.cx1 = s->width, at.cy1 = s->height;
    sis_set_target(off, s->pitch_bytes, s->bpp);
    sis_set_clip(0, 0, s->width, s->height);
    at.target_ok = 1;
}

static void a_clip(int x0, int y0, int x1, int y1)
{
    if (!at.target_ok)
        return;
    at.cx0 = x0 < 0 ? 0 : x0, at.cy0 = y0 < 0 ? 0 : y0;
    at.cx1 = x1 > at.tw ? at.tw : x1, at.cy1 = y1 > at.th ? at.th : y1;
    sis_set_clip(at.cx0, at.cy0, at.cx1, at.cy1);
}

static void a_fill(int x, int y, int w, int h, uint32_t pixel)
{
    if (!at.target_ok) {
        at.skipped++;
        return;
    }
    if (engine_ok("the attach's fill"))
        sis_fill(x, y, w, h, pixel);
}

static void a_copy(int sx, int sy, int dx, int dy, int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    if (!at.target_ok || !rect_ok(at.toff, at.tpitch, sx, sy, w, h)) {
        at.skipped++;
        return;
    }
    if (engine_ok("the attach's copy"))
        sis_copy(sx, sy, dx, dy, w, h);
}

/* A copy from another surface of the target's pitch whose pixels may overlap the target's (two surfaces of one
   screen, as GLOS's windows are): the two put in one frame of their pitch whose rows hold each rectangle's rows whole
   (its rows starting at the one rectangle's first column or the other's), so the layer's copy within a surface
   chooses its direction. The destination trimmed to the clip first. 1 when done so (or nothing was left); 0 when the
   two don't overlap (an ordinary copy then); -1 when they do but no frame holds both. */
static int copy_overlapping(uint32_t soff, int sx, int sy, int dx, int dy, int w, int h)
{
    const uint32_t p = (uint32_t)at.tpitch, b = (uint32_t)at.bytes;
    uint32_t s0, d0, lo, c, phase, back, f, sr, dr, wb;
    int x0 = dx, y0 = dy, x1 = dx + w, y1 = dy + h, fsx, fsy, fdx, fdy;
    if (x0 < at.cx0) x0 = at.cx0;
    if (y0 < at.cy0) y0 = at.cy0;
    if (x1 > at.cx1) x1 = at.cx1;
    if (y1 > at.cy1) y1 = at.cy1;
    if (x1 <= x0 || y1 <= y0)
        return 1;                               /* (nothing left to draw) */
    sx += x0 - dx, sy += y0 - dy, w = x1 - x0, h = y1 - y0, dx = x0, dy = y0;
    wb = (uint32_t)w * b;
    s0 = soff + (uint32_t)sy * p + (uint32_t)sx * b;        /* the rectangles' first bytes */
    d0 = at.toff + (uint32_t)dy * p + (uint32_t)dx * b;
    if (s0 + (uint32_t)(h - 1) * p + wb <= d0 || d0 + (uint32_t)(h - 1) * p + wb <= s0)
        return 0;                               /* (apart: no overlap) */
    c = (d0 % p + p - s0 % p) % p;              /* (the destination's column after the source's, in bytes, mod p) */
    lo = s0 < d0 ? s0 : d0;
    phase = s0 % p, back = (lo % p + p - phase) % p;
    if (c + wb > p || back > lo) {
        phase = d0 % p, back = (lo % p + p - phase) % p;
        if ((p - c) % p + wb > p || back > lo)
            return -1;
    }
    f = lo - back;
    sr = s0 - f, dr = d0 - f;
    if (sr % p % b || dr % p % b)
        return -1;                              /* (columns not whole pixels in that frame) */
    fsx = (int)(sr % p / b), fsy = (int)(sr / p), fdx = (int)(dr % p / b), fdy = (int)(dr / p);
    if (fsy + h > COORD_MAX || fdy + h > COORD_MAX)
        return -1;
    sis_set_target(f, at.tpitch, at.tbpp);
    sis_set_clip(fdx, fdy, fdx + w, fdy + h);
    sis_copy(fsx, fsy, fdx, fdy, w, h);
    sis_set_target(at.toff, at.tpitch, at.tbpp);        /* (the caller's target and clip again) */
    sis_set_clip(at.cx0, at.cy0, at.cx1, at.cy1);
    return 1;
}

/* (the source: any surface of the rule at the target's depth) */
static void a_copy_from(const rg_surface *src, int sx, int sy, int dx, int dy, int w, int h)
{
    const uint32_t off = at.base + src->off;
    int r;
    if (w <= 0 || h <= 0)
        return;
    if (!at.target_ok || bytes_of((uint32_t)src->bpp) != (uint32_t)at.bytes
        || !rg_sis_pitch_ok((uint32_t)src->pitch_bytes, (uint32_t)src->bpp)
        || !rect_ok(off, src->pitch_bytes, sx, sy, w, h)) {
        at.skipped++;
        return;
    }
    if (!engine_ok("the attach's copy_from"))
        return;
    if (src->pitch_bytes == at.tpitch && (r = copy_overlapping(off, sx, sy, dx, dy, w, h)) != 0) {
        if (r < 0)
            at.skipped++;
        return;
    }
    sis_copy_from(off, src->pitch_bytes, sx, sy, dx, dy, w, h);
}

static void a_image(int x, int y, int w, int h, const void *px, int stride)
{
    if (!at.target_ok) {
        at.skipped++;
        return;
    }
    if (engine_ok("the attach's image"))
        sis_image(x, y, w, h, px, stride);
}

static void a_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, int flags)
{
    if (!at.target_ok) {
        at.skipped++;
        return;
    }
    if (engine_ok("the attach's mono"))
        sis_mono(x, y, w, h, bits, stride, fg, bg, (flags & RG_MONO_TRANSPARENT) ? SIS_MONO_TRANSPARENT : 0u);
}

/* The cursor: the layer's (cursor.c), 64 x 64 at 2 bits a pixel, its image at SIS_CURSOR_OFF in the layer's own area
   whatever off the caller gives (the chip takes only an image whose address bits 17:14 are all set); its registers
   are the sequencer's, SR05's lock opened around each hook */
static int a_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    uint8_t lock;
    int r;
    (void)off;
    if (!at.on)
        return -1;
    lock = sr_open();
    r = sis_cursor_load(SIS_CURSOR_OFF, and_mask, xor_mask);
    sr_close(lock);
    return r;
}

static void a_cursor_colours(uint32_t c0, uint32_t c1)
{
    uint8_t lock;
    if (!at.on)
        return;
    lock = sr_open();
    sis_cursor_colours(c0, c1);
    sr_close(lock);
}

static void a_cursor_show(int on)
{
    uint8_t lock;
    if (!at.on)
        return;
    lock = sr_open();
    sis_cursor_show(on);
    sr_close(lock);
    at.cursor_shown = on;
}

static void a_cursor_move(int x, int y)
{
    uint8_t lock;
    if (!at.on)
        return;
    lock = sr_open();
    sis_cursor_move(x, y);
    sr_close(lock);
}

static int a_surface(int which, rg_surface *s)
{
    if (!at.on || which != RG_SURF_FRONT)
        return -1;
    *s = at.screen;
    return 0;
}

static int a_idle(void) { return !sis.mmio || sis_idle(); }

/* Everything drawn: 0, or -1 (the engine stopped: the layer writes no more, sis_dead). Reads only: within SYNC_US
   with the device's commands going, else GUARD_US. */
static int a_sync(void)
{
    if (!at.on)
        return 0;
    if (sis_dead) {
        at.stuck++;
        return -1;
    }
    if (idle_within(at.work ? SYNC_US : GUARD_US)) {
        at.work = 0;
        return 0;
    }
    stuck("the attach's sync");
    return -1;
}

static void a_caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = SIS6326_LOW_BYTES;          /* (what the engine and the display reach) */
    c->max_color_bits = OFFER_24 ? 24 : 16;
    c->cursor = 1;
}

static void a_info(rg_info *i)
{
    memset(i, 0, sizeof *i);
    i->chip_name = "SiS 6326";
    i->device_id = sis.device_id;
    i->revision = sis.revision;
    i->vram_bytes = SIS6326_LOW_BYTES;
    i->fb_phys = at.bar0;
    i->mmio_phys = sis.mmio_phys;
    i->display_width = i->picture_width = at.on ? at.screen.width : 0;
    i->display_height = i->picture_height = at.on ? at.screen.height : 0;
    i->fit = at.on ? "native" : 0;
}

/* (flags 0: no known partial gap. Transparent mono is the enhanced colour expansion with the background's ROP leaving
   the destination (engine2d.c), byte-exact in SISTWOD since SI1 at 8, 15 and 16 bits, about half of each run's
   pictures transparent; SATTACH counts them.) */
static const rg_device attached = {
    .name = "sis",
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

/* The sequencer's bits the attach changed put back as found (SR27 D[7:6], SR0B D[6:5]; the rest as it is now: SR27's
   display start is the mode's), the cursor hidden if the device showed it */
static void regs_back(void)
{
    uint8_t lock;
    if (!at.regs_set && !at.cursor_shown)
        return;
    lock = sr_open();
    if (at.cursor_shown)
        sis_sr_write(SIS_SR_GFX_MODE, (uint8_t)(sis_sr_read(SIS_SR_GFX_MODE) & ~0x40));
    if (at.regs_set) {
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)((sis_sr_read(SIS_SR_ENGINE) & 0x3F) | (at.sr27 & 0xC0)));
        sis_sr_write(SIS_SR_MISC1, (uint8_t)((sis_sr_read(SIS_SR_MISC1) & ~0x60) | (at.sr0b & 0x60)));
    }
    sr_close(lock);
    at.regs_set = at.cursor_shown = 0;
}

/* The mappings gone (the layer's area's first: GLOS's kernel takes back the last device mapping first), the layer's
   chip empty */
static void undo(void)
{
    if (sis.top)
        sys_unmap_phys(sis.top, SIS_TOP_BYTES);
    if (sis.mmio)
        sys_unmap_phys(sis.mmio, SIS6326_MMIO_BYTES);
    memset(&sis, 0, sizeof sis);
    at.on = at.target_ok = 0;
}

static const rg_device *refuse(const char *reason, int mapped)
{
    why = reason;
    if (mapped) {
        regs_back();
        undo();
    }
    return 0;
}

const struct rg_device *rg_sis_attach(const rg_attach *a)
{
    sis_chip c;
    uint32_t b, end, mem;
    uint8_t lock, sr39;
    int r;
    rg_sis_detach();
    at.skipped = at.refused = at.stuck = 0;
    at.work = 0;
    at.regs_set = at.cursor_shown = 0;
    if (!a || a->size < sizeof *a)
        return refuse("no screen, or an older rg_attach", 0);
    if (a->bpp == 32)
        return refuse("32 bits: the 6326's 2D engine has no 32-bit pixels (its BIOS no 32-bit mode either)", 0);
    if (a->bpp == 24 && !OFFER_24)
        return refuse("24 bits: not offered", 0);
    if (!(b = bytes_of(a->bpp)))
        return refuse("not 8, 15, 16 or 24 bits", 0);
    if (!a->width || !a->height || a->width > COORD_MAX || a->height > COORD_MAX)
        return refuse("a screen past the engine's 4096 x 4096", 0);
    if (a->pitch_bytes < a->width * b)
        return refuse("a pitch short of the width", 0);
    if (!rg_sis_pitch_ok(a->pitch_bytes, a->bpp))
        return refuse("a pitch the engine can't take: not a multiple of 8 bytes, or past 4088 (rg_sis_pitch_bytes)", 0);
    if ((r = find(a->phys, &c)) != 0)
        return refuse(r == -1 ? "no SiS 6326 (1039:6326) on PCI buses 0-7"
                              : "no SiS 6326 whose BAR 0 holds the screen in its low 4 MB", 0);
    at.bar0 = c.fb_phys, at.base = a->phys - c.fb_phys;
    end = a->pitch_bytes * (a->height - 1u) + a->width * b;
    if (at.base >= SURF_END || end > SURF_END - at.base)
        return refuse("the screen past 3E0000h in the card's memory (the low 4 MB the display and the engine reach, "
                      "less the layer's staging, queue and cursor above it)", 0);
    if (b == 3 && (at.base % 3u || a->pitch_bytes % 3u))
        return refuse("a 24-bit screen whose first byte or pitch isn't a multiple of 3 bytes from the card's memory's "
                      "start (the 24-bit expansion as SATTACH proved it)", 0);
    if (!(cfg_read(c.bus, c.dev, 0x04) & 0x0002u) || !c.mmio_phys)
        return refuse("the card's memory decoding off, or no registers' BAR (BAR 1)", 0);
    if (!graphics_mode())
        return refuse("not a graphics mode (GR06 bit 0): the register window decodes only in one", 0);
    mem = a->vram_bytes ? a->vram_bytes : sis_vram_size();
    if (mem < SIS6326_LOW_BYTES)
        return refuse("less than 4 MB on the card: the layer's area (3E0000h-400000h) isn't there", 0);
    c.mmio = (volatile uint8_t *)sys_map_phys(c.mmio_phys, SIS6326_MMIO_BYTES);
    if (!c.mmio)
        return refuse("the registers' mapping refused", 0);
    /* The layer's chip is the attach's from here (undo() empties it): no frame buffer mapped, the mode's depth */
    c.vram_bytes = SIS6326_LOW_BYTES;
    c.mode_bpp = (int)a->bpp, c.mode_pitch = (int)a->pitch_bytes;
    sis = c;
    sis_dead = 0, sis_ece_pending = 0;
    sis_2d_quirks = 0, sis_mono_pad = 8;        /* (the layer's defaults: a probe may have changed them) */
    /* The sequencer: the 3D engine off; the register window and the engine's registers on where they aren't */
    lock = sr_open();
    sr39 = sis_sr_read(SIS_SR_3D);
    at.sr0b = sis_sr_read(SIS_SR_MISC1), at.sr27 = sis_sr_read(SIS_SR_ENGINE);
    if (!(sr39 & 0x04)) {
        if ((at.sr0b & 0x60) != 0x60)
            sis_sr_write(SIS_SR_MISC1, (uint8_t)(at.sr0b | 0x60)), at.regs_set = 1;
        if (!(at.sr27 & 0x40))
            sis_sr_write(SIS_SR_ENGINE, (uint8_t)(at.sr27 | 0x40)), at.regs_set = 1;
    }
    sr_close(lock);
    if (sr39 & 0x04)
        return refuse("the 3D engine on (SR39 D2): a program's 3D session not yet settled", 1);
    if (sis_rd16(SIS_2D_CMD) == 0xFFFF && sis_rd16(SIS_2D_QSTATUS) == 0xFFFF)
        return refuse("the register window reads ffff (not decoding)", 1);
    if (!idle_within(IDLE_US))
        return refuse("the engine busy (82AB D6) for 100 ms", 1);
    if (at.sr27 & 0x80) {                       /* (the Turbo Queue on as found: off, the engine idle) */
        lock = sr_open();
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)(sis_sr_read(SIS_SR_ENGINE) & 0x7F));
        sr_close(lock);
        at.regs_set = 1;
        if (!idle_within(IDLE_US))
            return refuse("the engine busy after the Turbo Queue went off", 1);
    }
    sis.top = (volatile uint8_t *)sys_map_phys(at.bar0 + SIS_STAGING_OFF, SIS_TOP_BYTES);
    if (!sis.top)
        return refuse("the layer's area (3E0000h, 128 KB) not mapped", 1);
    if (sis_ece_flush() < 0)                    /* (8284 D31 left by 3D drawing: one expansion clears it) */
        return refuse("the engine stopped clearing 8284 D31 (an expansion in the staging area)", 1);
    at.bytes = (int)b;
    at.screen.off = 0;
    at.screen.pitch_bytes = (int)a->pitch_bytes;
    at.screen.bpp = (int)a->bpp;
    at.screen.width = (int)a->width;
    at.screen.height = (int)a->height;
    at.on = 1;
    a_target(&at.screen);
    why = "attached";
    return &attached;
}

void rg_sis_detach(void)
{
    if (!at.on)
        return;
    if (!sis_dead && !idle_within(at.work ? SYNC_US : GUARD_US))   /* (everything drawn, by reads; a stuck */
        stuck("the attach's detach");                               /* engine is the settle's) */
    regs_back();
    undo();
    why = "detached";
}
