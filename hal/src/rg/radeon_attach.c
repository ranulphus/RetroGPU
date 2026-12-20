/* radeon_attach.c - the Radeon's 2D on a screen someone else set (rg/radeon_dev.h's rg_radeon_attach; docs/radeon.md,
 * "The attach"): GLOS's desktop through its loadable radeon module (GLOS's docs/v1/desktop-2d-plan.md), as
 * s3_attach.c is the ViRGE's and 3dlabs_attach.c the Permedia 2's. Every family the layer drives: R100 (RV100, RV200,
 * M7), R200 (RV280), R300 (RV350, RV370, RV380), R400 (RV410), R500 (RV530).
 *
 * No BIOS, no mode set, no PCI configuration written, no PLL touched (the RV100 wants 5 ms after every PLL access), no
 * reset (GLOS's settle, rg/settle.h, owns those: a write into a full FIFO holds the PCI bus). The card is the Radeon
 * whose BAR 0 window holds the screen, inside the CPU's aperture onto its memory (CONFIG_APER_SIZE), found by PCI
 * configuration reads alone; its registers (BAR 2's first 32 KB: the whole of the RV350's, and every register used
 * here lies below it) mapped through the port. Reads first: the registers answering, the memory (the caller's figure,
 * else CONFIG_MEMSIZE), no command processor on (CP_CSQ_CNTL's mode 0: a program's ring would race the register
 * writes), the engine idle (RBBM_STATUS: its FIFO's 64 entries free, not active) within 100 ms. Then the 2D engine's
 * state for the screen, as radeon_set_mode's second half leaves it (chip.c's engine_init: X.org's RADEONEngineInit
 * and -Restore) without its soft reset: the R300 family's tiling, pipes and 2D cache mode, the default
 * pitch-and-offset, host data little-endian, the widest scissors, the colours, every plane written. The device it gives draws with the
 * layer's engine2d.c by register writes, as DTWOD proves it on every family; its surfaces' offsets count from the
 * screen's first pixel (rg_attach), and the attach adds the screen's place in the card's memory. The engine addresses
 * memory in the chip's own space: a surface's card offset plus MC_FB_LOCATION's start (the R500's through MC_IND)
 * goes into its pitch-and-offset word (engine2d.c's pitch_offset), the part below 1 KB as whole pixels of x.
 *
 * The rule for every surface (the pitch-and-offset word; the widest scissors, DEFAULT_SC_*_MAX 8191): its pitch a
 * multiple of 64 bytes, at most 16320; its first pixel a whole pixel from the card's memory's start, inside it; x
 * (with the pixels the offset's part below 1 KB adds) and y below 8191; 8, 16 or 32 bits. The hooks can't refuse, so
 * a target that breaks it turns the drawing hooks off until the next good one, each call counted
 * (rg_radeon_attach_skips); a caller keeping to the rule (rg_radeon_pitch_ok; GLOS's rgdesk with the module's limits:
 * align 1024, pitch_mult 64, pitch_max 16320, coord_max 8191) has none.
 *
 * Images are the CPU's, as the layer's radeon_image (the engine idle, the rows written, the write-combining buffers
 * out, the last dword read back, the engine's destination cache flushed: radeon_vram_written), through the caller's
 * mapping of the screen (rg_attach.fb, its pitch x height bytes): the attach maps none of the card's memory itself
 * (GLOS's kernel has 40 MB of device mappings for everything). An image into any other surface draws nothing and is
 * counted: RG_DEV_IMAGE_SCREEN_ONLY. The engine is waited for only when it was given work since the last wait, and the
 * flush after the CPU's writes waits for the next engine work or sync (GLOS's gfx_image sends a row of 256 pixels at
 * a time).
 *
 * A stuck engine (2026-12-20, athlon64's X1650 Pro: a windowed DOS-GL program killed mid-frame left its GA busy,
 * RBBM_STATUS 84000140, and GLOS's detach of this device ran its sync; a register write behind a stuck FIFO can hold
 * the PCI bus, and the PC hung): no hook and no detach writes the engine's registers (from 1000h up, behind its FIFO)
 * until RBBM_STATUS has said, by reads alone, bounded by the clock and by a count of reads, that it takes them: idle
 * (its FIFO's 64 entries free, not active: settle.c's test) within GUARD_US when the device gave it nothing since its
 * last sync (someone else's work, or stuck), or, with the device's own work still going, room for a hook's first
 * writes (one read; the layer's fifo_wait bounds the rest). Not so: the hook writes nothing and the layer writes the
 * engine no more (radeon_dead, the display's registers below 1000h and the R500's D1 cursor still answered), said once
 * through the layer's logger where one is set, each such call counted (rg_radeon_attach_stuck), the sync -1, until the
 * next attach. The cursor's hooks write only display registers and never wait for the engine. One read a drawing call
 * on a healthy engine; the sync and the detach write what they always wrote once the engine reads idle.
 *
 * The cursor (64x64, 2 bits a pixel): the CRTC's own on R100 to R400 (cursor.c's sequences: the AND and XOR masks
 * interleaved 8 bytes each a row, CUR_OFFSET the image's card offset, CUR_CLR0/1, CRTC_GEN_CNTL's CUR_EN), its 1 KB
 * image at the caller's offset; AVIVO's D1 cursor on the R500 (a 64x64 ARGB image at the top of the CPU's window,
 * 16 KB, which GLOS's vramres keeps off its lending: cursor.c's place; the caller's offset unused). The image's page is
 * mapped by the attach (4 KB, or the R500's 16 KB) and kept until the next load elsewhere or the detach.
 *
 * A file of its own that nothing DOS-GL or Glide builds links (their Radeon device is radeon.c), FPU-free: `make
 * kmod-radeon` builds it with the layer's chip.c and engine2d.c and nocp.c (the command processor never running, no 3D:
 * cp.c and tri.c stay out) with GLOS's kernel flags into one relocatable object, GLOS's module's. */
#include "rg/device.h"
#include "rg/radeon_dev.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "mga/sys.h"
#include <string.h>

#define MMIO_BYTES      0x8000u         /* the registers mapped: every one used here lies below 32 KB */
#define PITCH_MAX       (255u * 64u)    /* the pitch-and-offset word's 8-bit pitch, in 64-byte units */
#define COORD_MAX       8191            /* DEFAULT_SC_RIGHT_MAX, _BOTTOM_MAX: x + w and y + h at most this */
#define MONO_MAX        2048            /* engine2d.c's radeon_mono: a picture's width at most */
#define IDLE_US         100000u         /* the engine idle at the attach within this, or no attach */
#define SYNC_US         500000u
#define GUARD_US        100000u         /* a hook's wait for an engine it gave nothing since its sync (stuck after) */
#define ROOM_OP         16u             /* FIFO entries a drawing hook's first writes want (settle's 2, a blit's 7) */
#define AV_CUR_CONTROL  0x6400u         /* (the R500's D1 cursor: cursor.c's registers) */
#define AV_CUR_SURFACE  0x6408u
#define AV_CUR_SIZE     0x6410u
#define AV_CUR_POSITION 0x6414u
#define AV_CUR_HOT_SPOT 0x6418u
#define AV_CUR_UPDATE   0x6424u

static const struct {
    uint16_t id;
    unsigned flags;
    const char *name;
} chips[] = {
#define CHIP_ENTRY(id, flags, name) { id, flags, name },
    RADEON_CHIP_LIST(CHIP_ENTRY)                /* (radeon.h) */
#undef CHIP_ENTRY
};
#define NCHIPS ((int)(sizeof chips / sizeof chips[0]))

static struct {
    int on;
    uint32_t bar0;                      /* BAR 0: the CPU's window onto the card's memory, from its start */
    uint32_t aper;                      /* ... its size (CONFIG_APER_SIZE, at most the memory's) */
    uint32_t base;                      /* the screen's first pixel in the card's memory (phys - BAR 0) */
    volatile uint8_t *fb;               /* the caller's mapping of the screen ... */
    uint32_t fb_bytes;                  /* ... its pitch x height bytes */
    rg_surface screen;                  /* (offset 0: the screen) */
    /* the target */
    int target_ok;
    uint32_t toff;                      /* its first pixel's card offset */
    int tpitch, tbpp, tbytes, tw, th, txadd;
    int cx0, cy0, cx1, cy1;             /* the clip, within it */
    int engine_busy;                    /* engine work given since the last wait */
    int cpu_wrote;                      /* the CPU wrote the screen since: ... */
    uint32_t cpu_last;                  /* ... its last dword's card offset (the flush owed) */
    /* the cursor */
    volatile uint8_t *cmap;             /* the image's pages, mapped */
    uint32_t cmap_card, cmap_bytes;     /* ... their card offset and size */
    uint32_t cur_card;                  /* the image's card offset (legacy: CUR_OFFSET's, before the cut-off rows) */
    int cur_yo;                         /* (rows cut off the top: CUR_OFFSET moved down by 16 bytes each) */
    int cursor_shown;
    uint8_t av_and[512], av_xor[512];   /* (the R500's image is made from the masks and the colours) */
    uint32_t av_c0, av_c1;
    uint32_t skipped, refused;          /* drawing calls skipped, targets refused (rg_radeon_attach_skips) */
    uint32_t stuck;                     /* hook calls refused, the engine stuck (rg_radeon_attach_stuck) */
} at;
static const char *why = "never attached";

static uint32_t cfg_read(int bus, int dev, int reg)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (uint32_t)(reg & 0xFC));
    return sys_inl(0xCFC);
}

static int chip_index(unsigned vendor, unsigned device)
{
    int k;
    if (vendor != RADEON_PCI_VENDOR)
        return -1;
    for (k = 0; k < NCHIPS; k++)
        if (chips[k].id == device)
            return k;
    return -1;
}

int rg_radeon_pci_match(unsigned vendor, unsigned device) { return chip_index(vendor, device) >= 0; }

const char *rg_radeon_attach_why(void) { return why; }

void rg_radeon_attach_skips(uint32_t *calls, uint32_t *targets)
{
    if (calls)
        *calls = at.skipped;
    if (targets)
        *targets = at.refused;
}

uint32_t rg_radeon_attach_stuck(void) { return at.stuck; }

static uint32_t bytes_of(uint32_t bpp) { return bpp == 8 ? 1u : bpp == 16 ? 2u : bpp == 32 ? 4u : 0u; }

int rg_radeon_pitch_ok(uint32_t pitch_bytes, uint32_t bpp)
{
    return bytes_of(bpp) && pitch_bytes && !(pitch_bytes & 63u) && pitch_bytes <= PITCH_MAX;
}

uint32_t rg_radeon_pitch_bytes(uint32_t width, uint32_t bpp)
{
    const uint32_t b = bytes_of(bpp);
    uint32_t p;
    if (!b || !width || width > PITCH_MAX)
        return 0;
    p = (width * b + 63u) & ~63u;
    return p <= PITCH_MAX ? p : 0u;
}

/* The Radeon whose BAR 0 holds phys, nearest below it of the cards the layer knows (class 0300, function 0, buses
   0-7): 0 with c's PCI fields filled (the rest 0); -1 no Radeon at all; -2 one or more, none below phys. (BAR 0's size
   isn't known without writing it: the aperture's register says, once the registers are mapped.) */
static int find(uint32_t phys, radeon_chip *c)
{
    int bus, dev, seen = 0, got = -1;
    for (bus = 0; bus < 8; bus++)
        for (dev = 0; dev < 32; dev++) {
            const uint32_t id = cfg_read(bus, dev, 0);
            uint32_t bar, base;
            int k;
            if ((id & 0xFFFFu) == 0xFFFFu || (k = chip_index(id & 0xFFFFu, id >> 16)) < 0
                || (cfg_read(bus, dev, 0x08) >> 16) != 0x0300u)
                continue;
            seen = 1;
            bar = cfg_read(bus, dev, 0x10);
            base = bar & 0xFFFFFFF0u;
            if ((bar & 1u) || !base || phys < base || (((bar >> 1) & 3u) == 2u && cfg_read(bus, dev, 0x14)))
                continue;                       /* (an I/O BAR, unset, above the screen, or above 4 GB) */
            if (got == 0 && base <= c->fb_phys)
                continue;                       /* (a nearer one already) */
            memset(c, 0, sizeof *c);
            c->bus = bus, c->dev = dev;
            c->device_id = (uint16_t)(id >> 16);
            c->revision = (uint8_t)cfg_read(bus, dev, 0x08);
            c->flags = chips[k].flags;
            c->name = chips[k].name;
            c->fb_phys = base;
            c->mmio_phys = cfg_read(bus, dev, 0x18) & 0xFFFFFFF0u;
            if (cfg_read(bus, dev, 0x04) & 0x00100000u) {   /* (a capability list: PCI Express's, 10h; chip.c's) */
                uint32_t cp = cfg_read(bus, dev, 0x34) & 0xFCu;
                int guard = 0;
                while (cp && guard++ < 48) {
                    const uint32_t w = cfg_read(bus, dev, (int)cp);
                    if ((w & 0xFFu) == 0x10u)
                        c->flags |= RADEON_PCIE;
                    cp = (w >> 8) & 0xFCu;
                }
            }
            got = 0;
        }
    return got == 0 ? 0 : seen ? -2 : -1;
}

static int engine_idle(uint32_t st)
{
    return (st & RADEON_RBBM_FIFOCNT_MASK) >= 64u && !(st & RADEON_RBBM_ACTIVE);
}

/* The engine takes writes: idle; or, own (the device's work still going), room for a hook's first writes */
static int engine_ready(uint32_t st, int own)
{
    return engine_idle(st) || (own && (st & RADEON_RBBM_FIFOCNT_MASK) >= ROOM_OP);
}

/* The engine ready (above) within us microseconds, and within twice as many register reads: GLOS's clock is the
   timer's ticks, which stand still with interrupts off (a mode set from a trap), so these waits are bounded as
   settle.c's are; the clock read only once the first look found it busy. 1, or 0. (The layer's own waits inside a
   drawing call are engine2d.c's, bounded by the clock alone.) */
static int ready_within(uint32_t us, int own)
{
    uint32_t t0, n = 0;
    if (engine_ready(radeon_rd(RADEON_RBBM_STATUS), own))
        return 1;
    t0 = sys_time_us();
    while (!engine_ready(radeon_rd(RADEON_RBBM_STATUS), own))
        if (sys_time_us() - t0 >= us || ++n >= 2u * us)
            return 0;
    return 1;
}

static int idle_within(uint32_t us) { return ready_within(us, 0); }

/* The engine stuck at a hook: no more writes to it (radeon_dead: the layer drops every write from 1000h up, and its
   waits fail at once), said once, the call counted. 0. */
static int stuck(const char *where)
{
    if (!radeon_dead)
        RADEON_SAY("DGL-RADEON attach: the engine stuck at the %s (RBBM_STATUS %08lx): no engine writes until the "
                   "next attach", where, (unsigned long)radeon_rd(RADEON_RBBM_STATUS));
    radeon_dead = 1;
    at.stuck++;
    return 0;
}

/* What the CPU wrote is in the card's memory and the engine's caches don't hide it: the write-combining buffers out
   (a locked instruction), the last dword read back, the destination cache flushed (radeon_vram_written, whose own
   read back needs radeon.fb: the attach's is NULL). Before engine work and at a sync. */
static void cpu_done(void)
{
    if (!at.cpu_wrote)
        return;
    __sync_synchronize();
    (void)*(volatile uint32_t *)(at.fb + (at.cpu_last - at.base));
    radeon_vram_written(at.cpu_last);
    at.cpu_wrote = 0;
}

/* Before a drawing hook's first engine write: the engine takes writes (one read when it does), the CPU's last image
   flushed; 1. Else nothing written: 0, the engine stuck (above). */
static int engine_work(const char *where)
{
    if (radeon_dead) {
        at.stuck++;
        return 0;
    }
    if (!ready_within(GUARD_US, at.engine_busy))
        return stuck(where);
    cpu_done();
    at.engine_busy = 1;
    return 1;
}

/* ---- The device's hooks ------------------------------------------------------------------------------------------ */

/* The surface the engine's target if it can address it (the rule above, and inside the card's memory); else the
   drawing hooks skip until the next target. The clip: the whole surface. */
static void a_target(const rg_surface *s)
{
    const uint32_t b = bytes_of((uint32_t)s->bpp), off = at.base + s->off;   /* (a surface before the screen: its
                                                                                 offset wraps, as rg_attach has it) */
    at.target_ok = 0;
    if (!at.on)
        return;
    if (!b || s->width <= 0 || s->height <= 0 || s->height > COORD_MAX || s->pitch_bytes < s->width * (int)b
        || !rg_radeon_pitch_ok((uint32_t)s->pitch_bytes, (uint32_t)s->bpp) || off % b
        || (int)((off & 1023u) / b) + s->width > COORD_MAX || off >= radeon.vram_bytes
        || (uint32_t)s->pitch_bytes * (uint32_t)(s->height - 1) + (uint32_t)s->width * b > radeon.vram_bytes - off) {
        at.refused++;
        return;
    }
    at.toff = off, at.tpitch = s->pitch_bytes, at.tbpp = s->bpp, at.tbytes = (int)b;
    at.tw = s->width, at.th = s->height, at.txadd = (int)((off & 1023u) / b);
    at.cx0 = at.cy0 = 0, at.cx1 = s->width, at.cy1 = s->height;
    radeon_set_target(off, s->pitch_bytes, s->bpp);
    radeon_set_clip(0, 0, s->width, s->height);
    at.target_ok = 1;
}

static void a_clip(int x0, int y0, int x1, int y1)
{
    if (!at.target_ok)
        return;
    at.cx0 = x0 < 0 ? 0 : x0, at.cy0 = y0 < 0 ? 0 : y0;
    at.cx1 = x1 > at.tw ? at.tw : x1, at.cy1 = y1 > at.th ? at.th : y1;
    radeon_set_clip(at.cx0, at.cy0, at.cx1, at.cy1);
}

static void a_fill(int x, int y, int w, int h, uint32_t pixel)
{
    if (!at.target_ok) {
        at.skipped++;
        return;
    }
    if (engine_work("fill"))
        radeon_fill(x, y, w, h, pixel);
}

/* A source rectangle the engine reaches: (sx, sy), w x h (both above 0) of a surface at card offset off, pitch bytes
   a row (of the rule), the target's depth: x (with the pixels off's part below 1 KB adds) and y inside the scissors,
   every byte inside the card's memory */
static int src_ok(uint32_t off, int pitch, int sx, int sy, int w, int h)
{
    const uint32_t b = (uint32_t)at.tbytes;
    return sx >= 0 && sy >= 0 && sx + w + (int)((off & 1023u) / b) <= COORD_MAX && sy + h <= COORD_MAX
           && off < radeon.vram_bytes
           && (uint32_t)(sy + h - 1) * (uint32_t)pitch + (uint32_t)(sx + w) * b <= radeon.vram_bytes - off;
}

static void a_copy(int sx, int sy, int dx, int dy, int w, int h)
{
    if (!at.target_ok || (w > 0 && h > 0 && !src_ok(at.toff, at.tpitch, sx, sy, w, h))) {
        at.skipped++;
        return;
    }
    if (w <= 0 || h <= 0)
        return;
    if (engine_work("copy"))
        radeon_copy(sx, sy, dx, dy, w, h);
}

/* A copy from another surface whose pixels may overlap the target's (two surfaces of one screen, as GLOS's windows
   are): the two put in one frame of their pitch whose rows hold each rectangle's rows whole (their own rows start at
   the one rectangle's first column or the other's), so the layer's copy within a surface chooses its direction. The
   destination trimmed to the clip first. 1 when done so (or nothing was left); 0 when the two don't overlap (an
   ordinary copy then); -1 when they do but no frame holds both (rows interleaved: not two rectangles of one screen) or
   the frame is out of the engine's reach. */
static int copy_overlapping(uint32_t soff, int sx, int sy, int dx, int dy, int w, int h)
{
    const uint32_t p = (uint32_t)at.tpitch, b = (uint32_t)at.tbytes;
    uint32_t s0, d0, lo, f, c, phase, sr, dr, back;
    int x0 = dx, y0 = dy, x1 = dx + w, y1 = dy + h, fsx, fsy, fdx, fdy, fx;
    if (x0 < at.cx0) x0 = at.cx0;
    if (y0 < at.cy0) y0 = at.cy0;
    if (x1 > at.cx1) x1 = at.cx1;
    if (y1 > at.cy1) y1 = at.cy1;
    if (x1 <= x0 || y1 <= y0)
        return 1;                               /* (nothing left to draw) */
    sx += x0 - dx, sy += y0 - dy, w = x1 - x0, h = y1 - y0, dx = x0, dy = y0;
    s0 = soff + (uint32_t)sy * p + (uint32_t)sx * b;       /* the rectangles' first bytes */
    d0 = at.toff + (uint32_t)dy * p + (uint32_t)dx * b;
    if (s0 + (uint32_t)(h - 1) * p + (uint32_t)w * b <= d0 || d0 + (uint32_t)(h - 1) * p + (uint32_t)w * b <= s0)
        return 0;                               /* (apart: no overlap) */
    /* (rows from the source's first column, or from the destination's: one whose frame holds the other's rows whole and
       whose row before the lower rectangle isn't before the memory's start) */
    c = (d0 % p + p - s0 % p) % p;              /* (the destination's columns after the source's, in bytes, mod p) */
    lo = s0 < d0 ? s0 : d0;
    phase = s0 % p, back = (lo % p + p - phase) % p;
    if (c + (uint32_t)w * b > p || back > lo) {
        phase = d0 % p, back = (lo % p + p - phase) % p;
        if ((p - c) % p + (uint32_t)w * b > p || back > lo)
            return -1;
    }
    f = lo - back;
    sr = s0 - f, dr = d0 - f;
    fx = (int)((f & 1023u) / b);
    fsx = (int)(sr % p / b), fsy = (int)(sr / p), fdx = (int)(dr % p / b), fdy = (int)(dr / p);
    if (fsx + w + fx > COORD_MAX || fdx + w + fx > COORD_MAX || fsy + h > COORD_MAX || fdy + h > COORD_MAX)
        return -1;
    radeon_set_target(f, at.tpitch, at.tbpp);
    radeon_set_clip(fdx, fdy, fdx + w, fdy + h);
    radeon_copy(fsx, fsy, fdx, fdy, w, h);
    radeon_set_target(at.toff, at.tpitch, at.tbpp);     /* (the caller's target and clip again) */
    radeon_set_clip(at.cx0, at.cy0, at.cx1, at.cy1);
    return 1;
}

/* (the source: any surface of the engine's rule at the target's depth) */
static void a_copy_from(const rg_surface *src, int sx, int sy, int dx, int dy, int w, int h)
{
    const uint32_t off = at.base + src->off;
    int r;
    if (!at.target_ok || src->bpp != at.tbpp || !rg_radeon_pitch_ok((uint32_t)src->pitch_bytes, (uint32_t)src->bpp)
        || off % (uint32_t)at.tbytes || (w > 0 && h > 0 && !src_ok(off, src->pitch_bytes, sx, sy, w, h))) {
        at.skipped++;
        return;
    }
    if (w <= 0 || h <= 0 || !engine_work("copy_from"))
        return;
    if (src->pitch_bytes == at.tpitch && (r = copy_overlapping(off, sx, sy, dx, dy, w, h)) != 0) {
        if (r < 0)
            at.skipped++;
        return;
    }
    radeon_copy_from(off, src->pitch_bytes, sx, sy, dx, dy, w, h);
}

/* Pixels from the CPU through the caller's mapping of the screen (the layer's radeon_image's way: the engine idle
   first); a rectangle outside it draws nothing (RG_DEV_IMAGE_SCREEN_ONLY) */
static void a_image(int x, int y, int w, int h, const void *px, int stride)
{
    const uint8_t *p = (const uint8_t *)px;
    const uint32_t b = (uint32_t)at.tbytes, pitch = (uint32_t)at.tpitch;
    uint32_t rel, row, last;
    int x0 = x, y0 = y, x1 = x + w, y1 = y + h, j;
    if (!at.target_ok) {
        at.skipped++;
        return;
    }
    if (x0 < at.cx0) x0 = at.cx0;
    if (y0 < at.cy0) y0 = at.cy0;
    if (x1 > at.cx1) x1 = at.cx1;
    if (y1 > at.cy1) y1 = at.cy1;
    if (w <= 0 || h <= 0 || x1 <= x0 || y1 <= y0)
        return;
    rel = at.toff - at.base;                    /* (the target's place in the caller's mapping; before it: wraps) */
    if (rel >= at.fb_bytes || (uint32_t)(y1 - 1) * pitch + (uint32_t)x1 * b > at.fb_bytes - rel) {
        at.skipped++;
        return;
    }
    if (at.engine_busy) {                       /* (its work done first, read idle before the cache's flush is
                                                   written: else stuck, and its writes could still land over these) */
        if (radeon_dead || !idle_within(SYNC_US)) {
            if (radeon_dead)
                at.stuck++;
            else
                stuck("image");
            return;
        }
        if (radeon_sync(SYNC_US) != 0) {
            at.skipped++;
            return;
        }
        at.engine_busy = 0;
    }
    p += (long)(y0 - y) * stride + (long)(x0 - x) * (long)b;
    for (j = y0; j < y1; j++, p += stride)
        memcpy((void *)(at.fb + rel + (uint32_t)j * pitch + (uint32_t)x0 * b), p, (size_t)(x1 - x0) * b);
    row = rel + (uint32_t)(y1 - 1) * pitch;
    last = (row + (uint32_t)x1 * b - 1u) & ~3u;
    at.cpu_last = at.base + last;
    at.cpu_wrote = 1;
}

/* Colour expansion: engine2d.c's radeon_mono (at most 2048 wide) in strips of 2048, each strip's bits whole bytes on */
static void a_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, int flags)
{
    const unsigned f = (flags & RG_MONO_TRANSPARENT) ? RADEON_MONO_TRANSPARENT : 0u;
    int k;
    if (!at.target_ok) {
        at.skipped++;
        return;
    }
    if (w <= 0 || h <= 0 || !engine_work("mono"))
        return;
    for (k = 0; k < w; k += MONO_MAX)
        radeon_mono(x + k, y, w - k < MONO_MAX ? w - k : MONO_MAX, h, bits + k / 8, stride, fg, bg, f);
}

/* Everything drawn: 0; -1 the engine stuck (nothing written: read idle first, within SYNC_US with the device's work
   still going, else GUARD_US), or its cache's flush not done */
static int a_sync(void)
{
    int rc;
    if (!at.on)
        return 0;
    if (radeon_dead) {
        at.stuck++;
        return -1;
    }
    if (!idle_within(at.engine_busy ? SYNC_US : GUARD_US)) {
        stuck("sync");
        return -1;
    }
    cpu_done();
    rc = radeon_sync(SYNC_US);
    if (rc == 0)
        at.engine_busy = 0;
    return rc == 0 ? 0 : -1;
}

static int a_idle(void)
{
    if (!radeon.mmio)
        return 1;
    if (!radeon_idle())                         /* (a look: 0 too once radeon_dead) */
        return 0;
    cpu_done();                                 /* (the CPU's last image out, the engine idle) */
    return radeon_idle();
}

/* ---- The cursor -------------------------------------------------------------------------------------------------- */

/* The image's place [card, card + bytes) mapped (4 KB pages, from BAR 0), the last one let go: 0, or -1 */
static int cursor_map(uint32_t card, uint32_t bytes)
{
    const uint32_t first = card & ~4095u, n = ((card + bytes + 4095u) & ~4095u) - first;
    if (at.cmap && at.cmap_card == first && at.cmap_bytes == n)
        return 0;
    if (at.cmap)
        sys_unmap_phys(at.cmap, at.cmap_bytes);
    at.cmap = (volatile uint8_t *)sys_map_phys(at.bar0 + first, n);
    at.cmap_card = first, at.cmap_bytes = at.cmap ? n : 0u;
    return at.cmap ? 0 : -1;
}

/* (the R500's display registers written directly: radeon_wr drops every write from 1000h up once the engine is dead,
   for the R100's FIFO, but D1's aren't behind it, and a detach hides the cursor whatever the engine's state) */
static void av_wr(uint32_t reg, uint32_t v) { *(volatile uint32_t *)(radeon.mmio + reg) = v; }
static void av_lock(int on) { av_wr(AV_CUR_UPDATE, on ? 0x00010000u : 0u); }

/* The R500's ARGB image from the masks (cursor.c's av_build): transparent 0, the colours opaque, an inverting pixel
   in colour 1 */
static void av_build(void)
{
    volatile uint32_t *d = (volatile uint32_t *)(at.cmap + (radeon.cursor_reserved - at.cmap_card));
    int y, x;
    for (y = 0; y < 64; y++)
        for (x = 0; x < 64; x++) {
            const int k = y * 8 + (x >> 3), s = 7 - (x & 7);
            const int a = (at.av_and[k] >> s) & 1, xo = (at.av_xor[k] >> s) & 1;
            d[y * 64 + x] = !a ? (xo ? at.av_c1 : at.av_c0) : xo ? at.av_c1 : 0u;
        }
}

static int a_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    const uint32_t card = at.base + off;
    uint32_t gen;
    volatile uint8_t *d;
    int y, i;
    if (!at.on)
        return -1;
    if (radeon.flags & RADEON_R500) {
        if (!radeon.cursor_reserved || cursor_map(radeon.cursor_reserved, RADEON_R500_CURSOR_BYTES) != 0)
            return -1;
        memcpy(at.av_and, and_mask, 512);
        memcpy(at.av_xor, xor_mask, 512);
        av_build();
        av_lock(1);
        av_wr(AV_CUR_SURFACE, radeon.fb_location + radeon.cursor_reserved);
        av_wr(AV_CUR_SIZE, (63u << 16) | 63u);
        /* (ARGB, shown as it was) */
        av_wr(AV_CUR_CONTROL, (*(volatile uint32_t *)(radeon.mmio + AV_CUR_CONTROL) & 1u) | (2u << 8));
        av_lock(0);
        return 0;
    }
    if ((card & 1023u) || card >= at.aper || at.aper - card < RADEON_CURSOR_BYTES
        || cursor_map(card, RADEON_CURSOR_BYTES) != 0)      /* (1 KB aligned, inside the CPU's window) */
        return -1;
    at.cur_card = card;
    gen = radeon_rd(RADEON_CRTC_GEN_CNTL);
    radeon_wr(RADEON_CRTC_GEN_CNTL, gen & ~RADEON_CRTC_CUR_EN);      /* (hidden while its image changes) */
    d = at.cmap + (card - at.cmap_card);
    for (y = 0; y < 64; y++)
        for (i = 0; i < 8; i++) {
            d[y * 16 + i] = and_mask[y * 8 + i];
            d[y * 16 + 8 + i] = xor_mask[y * 8 + i];
        }
    __sync_synchronize();
    (void)d[1023];                              /* (the image in the card's memory before the display reads it) */
    radeon_wr(RADEON_CUR_OFFSET, card + (uint32_t)at.cur_yo * 16u);
    radeon_wr(RADEON_CRTC_GEN_CNTL, gen);
    return 0;
}

static void a_cursor_colours(uint32_t c0, uint32_t c1)
{
    if (!at.on)
        return;
    if (radeon.flags & RADEON_R500) {
        at.av_c0 = 0xFF000000u | (c0 & 0xFFFFFFu), at.av_c1 = 0xFF000000u | (c1 & 0xFFFFFFu);
        if (at.cmap)
            av_build();
        return;
    }
    radeon_wr(RADEON_CUR_CLR0, c0 & 0xFFFFFFu);
    radeon_wr(RADEON_CUR_CLR1, c1 & 0xFFFFFFu);
}

static void cursor_show(int on)
{
    uint32_t gen;
    if (radeon.flags & RADEON_R500) {
        av_lock(1);
        av_wr(AV_CUR_CONTROL, (2u << 8) | (on ? 1u : 0u));
        av_lock(0);
        return;
    }
    gen = radeon_rd(RADEON_CRTC_GEN_CNTL);
    radeon_wr(RADEON_CRTC_GEN_CNTL, on ? gen | RADEON_CRTC_CUR_EN : gen & ~RADEON_CRTC_CUR_EN);
}

static void a_cursor_show(int on)
{
    if (!at.on || (on && !at.cmap))             /* (no image loaded: nothing to show) */
        return;
    cursor_show(on);
    at.cursor_shown = on;
}

/* (cursor.c's radeon_cursor_move: off the left or the top, the origin moves into the image; the legacy cursor's
   start moves down a row of 16 bytes for each line cut) */
static void a_cursor_move(int x, int y)
{
    int xo = 0, yo = 0;
    if (!at.on)
        return;
    if (x < 0) xo = -x + 1;
    if (y < 0) yo = -y + 1;
    if (xo > 63) xo = 63;
    if (yo > 63) yo = 63;
    if (radeon.flags & RADEON_R500) {
        av_lock(1);
        av_wr(AV_CUR_POSITION, ((uint32_t)(xo ? 0 : x) << 16) | (uint32_t)(yo ? 0 : y));
        av_wr(AV_CUR_HOT_SPOT, ((uint32_t)xo << 16) | (uint32_t)yo);
        av_lock(0);
        return;
    }
    at.cur_yo = yo;
    radeon_wr(RADEON_CUR_HORZ_VERT_OFF, RADEON_CUR_LOCK | ((uint32_t)xo << 16) | (uint32_t)yo);
    radeon_wr(RADEON_CUR_HORZ_VERT_POSN, RADEON_CUR_LOCK | ((uint32_t)(xo ? 0 : x) << 16) | (uint32_t)(yo ? 0 : y));
    if (at.cmap)
        radeon_wr(RADEON_CUR_OFFSET, at.cur_card + (uint32_t)yo * 16u);
}

/* ---- The rest of the table --------------------------------------------------------------------------------------- */

static int a_surface(int which, rg_surface *s)
{
    if (!at.on || which != RG_SURF_FRONT)
        return -1;
    *s = at.screen;
    return 0;
}

static void a_caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = radeon.vram_bytes;
    c->max_color_bits = 32;
    c->cursor = 1;
}

static void a_info(rg_info *i)
{
    memset(i, 0, sizeof *i);
    i->chip_name = radeon.name;
    i->device_id = radeon.device_id;
    i->revision = radeon.revision;
    i->vram_bytes = radeon.vram_bytes;
    i->fb_phys = radeon.fb_phys;
    i->mmio_phys = radeon.mmio_phys;
    i->fifo_depth = 64;
    i->display_width = i->picture_width = at.on ? at.screen.width : 0;
    i->display_height = i->picture_height = at.on ? at.screen.height : 0;
    i->fit = at.on ? "native" : 0;
}

/* Flags: RG_DEV_IMAGE_SCREEN_ONLY (images by the CPU through the caller's mapping of the screen alone). Transparent
   mono is the engine's MONO_FG_LA (clear bits left alone), byte-exact in DTWOD on every family since RD1 (about half
   of each run's pictures transparent), so no RG_DEV_NO_MONO_TRANSPARENT. */
static const rg_device attached = {
    .name = "radeon",
    .flags = RG_DEV_IMAGE_SCREEN_ONLY,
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

/* The mappings gone (the cursor's first: GLOS's kernel takes back only the last device mapping), the layer's chip
   empty */
static void undo(void)
{
    if (at.cmap)
        sys_unmap_phys(at.cmap, at.cmap_bytes);
    if (radeon.mmio)
        sys_unmap_phys(radeon.mmio, MMIO_BYTES);
    memset(&radeon, 0, sizeof radeon);
    at.cmap = 0, at.cmap_card = at.cmap_bytes = 0;
    at.on = at.target_ok = at.cursor_shown = at.engine_busy = at.cpu_wrote = 0;
    at.cur_yo = 0;
    at.fb = 0;
}

/* The 2D engine's state for a screen of bpp at its card offset and pitch (chip.c's engine_init, X.org's
   RADEONEngineInit and -Restore, without the soft reset): 16 register writes at most into a FIFO found empty */
static void engine_state(uint32_t off, uint32_t pitch, uint32_t bpp)
{
    const uint32_t dt = bpp == 8 ? RADEON_DT_CI8 : bpp == 16 ? RADEON_DT_RGB565 : RADEON_DT_ARGB8888;
    const uint32_t po = ((pitch / 64u) << 22) | ((radeon.fb_location + (off & ~1023u)) >> 10);
    if (radeon.flags & RADEON_R300) {
        radeon_wr(R300_GB_TILE_CONFIG, radeon_r300_tile_config());
        radeon_wr(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_3D_IDLECLEAN);
        if (radeon.flags & (RADEON_R420 | RADEON_R500))
            radeon_wr(R300_DST_PIPE_CONFIG, radeon_rd(R300_DST_PIPE_CONFIG) | R300_PIPE_AUTO_CONFIG);
        radeon_wr(R300_RB2D_DSTCACHE_MODE, radeon_rd(R300_RB2D_DSTCACHE_MODE) | R300_DC_AUTOFLUSH_ENABLE |
                                           R300_DC_DC_DISABLE_IGNORE_PE);
    }
    radeon_wr(RADEON_DST_PITCH_OFFSET, po);
    radeon_wr(RADEON_SRC_PITCH_OFFSET, po);
    radeon_wr(RADEON_DP_DATATYPE, radeon_rd(RADEON_DP_DATATYPE) & ~RADEON_HOST_BIG_ENDIAN_EN);
    radeon_wr(RADEON_DEFAULT_SC_BOTTOM_RIGHT, RADEON_DEFAULT_SC_RIGHT_MAX | RADEON_DEFAULT_SC_BOTTOM_MAX);
    radeon_wr(RADEON_SC_TOP_LEFT, 0);
    radeon_wr(RADEON_SC_BOTTOM_RIGHT, RADEON_DEFAULT_SC_RIGHT_MAX | RADEON_DEFAULT_SC_BOTTOM_MAX);
    radeon_wr(RADEON_DP_GUI_MASTER_CNTL, RADEON_GMC_DST_PITCH_OFFSET_CNTL | dt << RADEON_GMC_DST_DATATYPE_SHIFT |
                                         RADEON_GMC_CLR_CMP_CNTL_DIS | RADEON_GMC_BRUSH_SOLID_COLOR |
                                         RADEON_GMC_SRC_DATATYPE_COLOR);
    radeon_wr(RADEON_DP_BRUSH_FRGD_CLR, 0xFFFFFFFFu);
    radeon_wr(RADEON_DP_BRUSH_BKGD_CLR, 0);
    radeon_wr(RADEON_DP_SRC_FRGD_CLR, 0xFFFFFFFFu);
    radeon_wr(RADEON_DP_SRC_BKGD_CLR, 0);
    radeon_wr(RADEON_DP_WRITE_MASK, 0xFFFFFFFFu);
}

static const rg_device *refuse(const char *reason, int mapped)
{
    why = reason;
    if (mapped)
        undo();
    return 0;
}

const struct rg_device *rg_radeon_attach(const rg_attach *a)
{
    uint32_t b, st, mem, aper, end;
    int r;
    radeon_chip c;
    rg_radeon_detach();
    at.skipped = at.refused = at.stuck = 0;
    if (!a || a->size < sizeof *a)
        return refuse("no screen, or an older rg_attach", 0);
    if (a->bpp == 24)
        return refuse("24 bits (packed): the Radeon's 2D engine draws it wrong (fills partly unwritten, copies hang "
                      "the engine: t42pro's RV350, DTWOD 24); X.org offers no 24-bit 2D on a Radeon either", 0);
    if (a->bpp == 15)
        return refuse("15 bits: not offered (the engine's ARGB1555 hasn't been through DTWOD on a card)", 0);
    if (!(b = bytes_of(a->bpp)))
        return refuse("not 8, 16 or 32 bits", 0);
    if (!a->width || !a->height || a->height > COORD_MAX || a->width > COORD_MAX)
        return refuse("a screen past the engine's 8191 x 8191", 0);
    if (a->pitch_bytes < a->width * b)
        return refuse("a pitch short of the width", 0);
    if (!rg_radeon_pitch_ok(a->pitch_bytes, a->bpp))
        return refuse("a pitch the engine can't address: not a multiple of 64 bytes, or past 16320 (a mode's own pitch "
                      "may need setting, VBE 4F06: rg_radeon_pitch_bytes)", 0);
    if ((r = find(a->phys, &c)) != 0)
        return refuse(r == -1 ? "no Radeon the layer knows (1002, radeon.h's list) on PCI buses 0-7"
                              : "no Radeon whose BAR 0 window holds the screen", 0);
    at.base = a->phys - c.fb_phys, at.bar0 = c.fb_phys;
    if (at.base % b)
        return refuse("the screen's first pixel not a whole pixel from the card's memory's start", 0);
    if ((at.base & 1023u) / b + a->width > COORD_MAX)
        return refuse("a screen past x 8191 (its offset's part below 1 KB adds to x)", 0);
    if (!(cfg_read(c.bus, c.dev, 0x04) & 0x0002u) || !c.mmio_phys)
        return refuse("the card's memory decoding off, or no registers' BAR (BAR 2)", 0);
    /* The registers, read only until the engine is found idle */
    c.mmio = (volatile uint8_t *)sys_map_phys(c.mmio_phys, MMIO_BYTES);
    if (!c.mmio)
        return refuse("the registers' mapping refused", 0);
    radeon = c;                                 /* (the layer's chip is the attach's from here: undo() empties it) */
    radeon_dead = 0;
    st = radeon_rd(RADEON_RBBM_STATUS);
    if (st == 0xFFFFFFFFu)
        return refuse("the registers read all ones", 1);
    mem = radeon_rd(RADEON_CONFIG_MEMSIZE);
    if (!RADEON_VRAM_SANE(mem))
        mem = RADEON_VRAM_GUESS;
    aper = radeon_rd(RADEON_CONFIG_APER_SIZE);
    if (aper < (1u << 20) || aper > mem)
        aper = mem;                             /* (radeon_map's: what the CPU reaches) */
    at.aper = aper;
    radeon.vram_bytes = a->vram_bytes ? a->vram_bytes : mem;
    end = a->pitch_bytes * (a->height - 1u) + a->width * b;
    if (at.base >= aper || end > aper - at.base)
        return refuse("the screen past the CPU's window onto the card's memory (CONFIG_APER_SIZE)", 1);
    if (at.base >= radeon.vram_bytes || end > radeon.vram_bytes - at.base)
        return refuse("the screen past the card's memory", 1);
    if (radeon.flags & RADEON_R500)             /* (the AVIVO cursor's image: the window's last 16 KB, cursor.c's) */
        radeon.cursor_reserved = RADEON_R500_CURSOR_OFF(aper);
    if ((radeon_rd(RADEON_CP_CSQ_CNTL) >> 28) != 0)
        return refuse("the command processor is on (CP_CSQ_CNTL's mode not 0: a program's ring; GLOS's settle stops "
                      "it)", 1);
    if (!idle_within(IDLE_US))
        return refuse("the engine busy: its FIFO not empty or the GUI active for 100 ms (RBBM_STATUS)", 1);
    /* The engine in the chip's address space: MC_FB_LOCATION's start (the R500's through MC_IND, index 4 on the
       RV530s: chip.c's) */
    radeon.fb_location = (radeon.flags & RADEON_R500) ? (radeon_mc_rd(0x04) & 0xFFFFu) << 16
                                                       : (radeon_rd(RADEON_MC_FB_LOCATION) & 0xFFFFu) << 16;
    radeon_stalled = 0;
    radeon_mode_bpp = (int)a->bpp;
    engine_state(at.base, a->pitch_bytes, a->bpp);
    if (!idle_within(IDLE_US) || radeon_sync(IDLE_US) != 0)
        return refuse("the engine not idle after its 2D state was written", 1);
    at.fb = (volatile uint8_t *)a->fb;
    at.fb_bytes = at.fb ? a->pitch_bytes * a->height : 0u;
    at.screen.off = 0;
    at.screen.pitch_bytes = (int)a->pitch_bytes;
    at.screen.bpp = (int)a->bpp;
    at.screen.width = (int)a->width;
    at.screen.height = (int)a->height;
    at.av_c0 = 0xFF000000u, at.av_c1 = 0xFFFFFFFFu;
    at.cur_yo = 0;
    at.on = 1;
    a_target(&at.screen);
    why = "attached";
    return &attached;
}

void rg_radeon_detach(void)
{
    if (!at.on)
        return;
    if (!radeon_dead) {                         /* (everything drawn, the caches out, once read idle: else the engine
                                                   stuck, which is the settle's; nothing written to it, no wait of the
                                                   clock's alone) */
        if (idle_within(at.engine_busy ? SYNC_US : GUARD_US)) {
            cpu_done();
            (void)radeon_sync(SYNC_US);
        } else
            stuck("detach");
    }
    if (at.cursor_shown)
        cursor_show(0);                         /* (a display register, below 1000h: written even with it dead) */
    undo();
    why = "detached";
}
