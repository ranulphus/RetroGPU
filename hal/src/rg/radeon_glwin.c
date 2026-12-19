/* radeon_glwin.c - the Radeon's GLOS window, presented by the program itself (the windowed-GL plan, W2:
 * docs/glwin-w2.md; rg/glwin.h; GLOS's docs/v1/glwin-api.md): the R300 to R500 families (t42pro's RV350, athlon64's X1650 Pro), the R100
 * and R200 families at W4.
 *
 * rg/radeon.c's full-screen table can't be a window's: its probe scans PCI and maps the card, its open sets a VBE mode,
 * its swap flips the CRTC. So the window has a table of its own, rg_radeon_win_device, which rg_window_device hands out
 * in the full-screen table's place (rg_radeon_win's window_dev) and whose drawing back end is the full-screen table's
 * (DOS-GL's context.c). Its drawing is the same layer's on the same context (rg_radeon: the back ends read their
 * offsets and pitch from it), in blocks GLOS lends:
 * - the pre-flight (window_ok): a Radeon the layer knows on PCI, before any claim, so that a Matrox's desktop is never
 *   claimed by this device's DRAW_GPU: found in GLOS's own list of PCI functions (SYS STAT's GLOS_STAT_PCI, which any
 *   program may ask, an app or not), not by the configuration ports, which an app can't reach (GLOS's
 *   kernel/app/dev.c: every IN and OUT of an app traps, and a port it doesn't model reads FFh). SDL's GLOS driver
 *   makes the program an app at its video start, before its dglInit, so radeon_find's port reads found no card there
 *   and every SDL program had the software window without a word (athlon64's W2 run, 2026-12-19: PrBoom 8.8 fps, FW1
 *   27, Echoes 8.5; GLQuake, made an app by glwin.c's own CORE_INIT after the scan, had the Radeon's). radeon_find
 *   only where GLOS gives no list (a program that isn't an app yet reaches the ports); a DGL-WARN line when neither
 *   finds a card while GLOS offers GPUWIN, and for DGL_GLWIN asking for the software window on a Radeon's desktop. The
 *   PCIe GART from the ID, not the capability list: of the R300-family chips the layer knows, all but the AGP RV350s
 *   are PCI Express (the R500s on AGP boards too: behind their bridge chip). Then glwin.c's (VERSION, CORE_INIT,
 *   DRAW_GPU asking for the present path); the chip from DRAW_GPU's answer: GLOS's card the one found, an R300-family
 *   chip, the engine the program's (GLOS_GPU_ENGINE_OWNED: GLOS's desktop driver, rgdesk, down for the claim's life;
 *   anything else would race the ring), 32 KB of registers mapped, the screen's pitch and offset the 2D engine's
 *   (64-byte units up to 16320, a whole pixel); the layer's chip set from it with no register touched, its PCI
 *   location one where no device answers (bus 255: cp.c's bus-master read on PCI Express reads all ones and writes
 *   nothing; the bit is GLOS's), its memory GLOS's measure (the R500's last 16 KB its cursor's, as chip.c keeps it, so
 *   the PCIe GART's table falls where rg_vram_reserved keeps it from the heap);
 * - the attach, under the lock: the command processor found off and the engine idle within 100 ms (else no window: a
 *   ring of another program's, or GLOS's settle missed), MC_FB_LOCATION read (the R500's through MC_IND), the context
 *   in the blocks, the 2D engine set up (radeon_engine_setup), the ring (below), every buffer cleared;
 * - the ring: as full screen (radeon_cp_init's embedded microcode, 64 KB in DOS memory, the vertex area for the
 *   engine's transform), with AGP off (the bridge is GLOS's: PCI fetches, as the Matrox's window's) and, on an AIC
 *   chip (the AGP RV350), only when the chip's address space has room for the GART's range above the frame buffer as
 *   the BIOS left it (cp.c's aic_range_above, asked here first: its fallback, mc_make_room, moves MC_FB_LOCATION with
 *   the display stopped, under GLOS's desktop); else register writes;
 * - the swap: the finished buffer presented (glwin.c: the drain, BEGIN, win_radeon.c's 2D copies into the screen, the
 *   fence, END), the buffers exchanged, quiet only with the ring empty and the engine idle (GLOS's take waits for it).
 *   No CRTC, flip or retrace;
 * - the lock moving (`lost`: GLOS took the engine for a session, a mode set, a machine, and settled it: the ring
 *   drained or reset, its command processor stopped either way): the old ring stopped (cplost's test first: no
 *   recovery for a ring GLOS quieted), MC_FB_LOCATION read again, the 2D engine set up, a new ring; the drawing layer
 *   told by cplost's flags with radeon_cp_renewed ("the ring is new: keep it"), its next check sending its 3D state and
 *   textures again (texture levels the card drew, a framebuffer object's, given up: GLOS's take copies none of the
 *   blocks, so their contents are undefined from it); the next swap presents nothing (the frame drawn across the take
 *   is dropped, the next one shown);
 * - the close: the ring stopped (its GART's registers as found, its DOS memory freed) while the lock is the program's,
 *   then glwin.c's close (the blocks, the window, the lock). No text mode.
 * The lock is looked at (RG_GPU_ENTER) by every entry of this table that touches the engine, and by DOS-GL's drain and
 * yield: the back ends' hot code has none (docs/glwin-w2.md, "Rejected"). Between those looks GLOS keeps the registers
 * and the blocks unmapped while it has the engine, so a touch waits in GLOS's fault for the lock.
 *
 * Cold (RG_COLD, its strings RG_COLD_STR, its tables MGA_COLD_DATA, its state MGA_COLD_BSS): adding it moved no
 * drawing code. */
#include "rg/glwin.h"
#include "rg/radeon_dev.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "mga/sys.h"
#include <stdlib.h>
#include <string.h>

#define st rg_radeon

static const char name_[] MGA_COLD_DATA = "radeon";    /* (a literal would be in DJGPP's .text) */

#if defined(RG_GLOS_CALLS) && defined(GLOS_DRAW_PRESENT_BEGIN) && !defined(__WATCOMC__)

#define RING_BYTES  0x10000u            /* (the full-screen device's ring) */
#define IDLE_US     100000u             /* the engine idle at the attach within this, or no window */
#define SYNC_US     500000u
#define GART_RANGE  (4u << 20)          /* (cp.c's GART_BYTES: the AIC GART's range) */
#define PITCH_MAX   (255u * 64u)        /* the pitch-and-offset word's (win_radeon.c's rule) */
#define COORD_MAX   8191u

static struct {
    int found;                          /* found() at the first window_ok: 1 a Radeon the layer knows, -1 none */
    radeon_chip chip;                   /* ... its PCI fields (its flags with RADEON_PCIE: found()'s rule) */
    int list_err;                       /* (found -1) GLOS's PCI list refused with this error (0: it had no Radeon) */
    int presenting;                     /* a window open */
    int said;                           /* the software window's DGL-WARN line given */
    int ring;                           /* the window's ring wanted (the attach's rule) */
    int skip;                           /* a renew since the last swap: the next swap presents nothing (GLOS's take
                                           copies no block: their contents undefined from the take) */
    unsigned skipped;                   /* swaps that presented nothing for it */
    int lost;                           /* a renew since rg_radeon_glwin_blocks_lost last said so */
    unsigned renews;
    uint32_t timeouts;
    rg_open hooks;
} w MGA_COLD_BSS;

static RG_COLD int wanted(void)         /* (DGL_GLWIN unset or "present": the present path; else the software window) */
{
    const char *e = getenv(RG_COLD_STR("DGL_GLWIN"));
    return !e || !*e || !strcmp(e, RG_COLD_STR("present"));
}

static RG_COLD int bytes_of(int bpp) { return bpp == 32 ? 4 : 2; }

#if defined(GLOS_STAT_PCI)
#define LIST_ROOM 64u                   /* PCI functions taken from GLOS's list (athlon64 has 30) */

/* The chips the layer drives (radeon.h's list, chip.c's table), their names in the table itself: a table in the cold
   data and a loop, not a chain of tests (GCC made it a switch whose jump table went into DJGPP's .text). The flags in
   16 bits (every RADEON_* chip flag is below 1 << 16: checked here), 44 bytes an entry */
static const struct {
    uint16_t id;
    uint16_t flags;
    char name[40];
} chips_[] MGA_COLD_DATA = {
#define CHIP_ENTRY(i, f, n) { i, f, n },
    RADEON_CHIP_LIST(CHIP_ENTRY)
#undef CHIP_ENTRY
};
#define CHIP_FLAGS_FIT(i, f, n) && (f) <= 0xFFFFu
typedef char chip_flags_fit[(1 RADEON_CHIP_LIST(CHIP_FLAGS_FIT)) ? 1 : -1];
#undef CHIP_FLAGS_FIT

/* A chip the layer drives, by its ID: its name and flags; NULL for another ID */
static RG_COLD const char *chip_by_id(unsigned id, unsigned *flags)
{
    unsigned k;
    for (k = 0; k < sizeof chips_ / sizeof chips_[0]; k++)
        if (chips_[k].id == id) {
            *flags = chips_[k].flags;
            return chips_[k].name;
        }
    return NULL;
}

/* The first Radeon the layer drives (a display controller, class 0300h, as radeon_find takes it) in GLOS's list of
   PCI functions: SYS STAT's GLOS_STAT_PCI, for any program, an app or not, no port touched; its records one after
   another, each its own size first, read as far as the fields this knows (API 2.33's rule). 0 with *c filled (its
   flags with RADEON_PCIE for every R300-family chip but the AGP RV350s), 1 when the list has none, -1 when GLOS
   refused the list (*err its error). */
static RG_COLD int from_glos_list(radeon_chip *c, int *err)
{
    struct glos_sys_pci list[LIST_ROOM];
    struct glos_sys_stat q;
    const unsigned char *p = (const unsigned char *)list;
    uint32_t at = 0, size;
    unsigned i, flags;
    const char *name;
    int r;
    memset(list, 0, sizeof list);
    memset(&q, 0, sizeof q);
    q.size = sizeof q;
    q.kind = GLOS_STAT_PCI;
    q.buffer = RG_GLOS_DS(list);
    q.room = sizeof list;
    if ((r = rg_glos_call(GLOS_SYS_STAT, &q)) != 0 && r != GLOS_E_ROOM) {
        *err = r;                       /* (GLOS_E_ROOM: the whole records that fitted, read below) */
        return -1;
    }
    for (i = 0; i < q.count && at + sizeof size <= q.length && at + sizeof size <= sizeof list; i++, at += size) {
        struct glos_sys_pci e;
        memcpy(&size, p + at, sizeof size);
        if (size < sizeof e || at + size > q.length || at + size > sizeof list)
            break;
        memcpy(&e, p + at, sizeof e);
        if (e.vendor != RADEON_PCI_VENDOR || e.class_code != 3 || e.subclass != 0 || !(name = chip_by_id(e.device, &flags)))
            continue;
        memset(c, 0, sizeof *c);
        c->bus = e.bus, c->dev = e.dev;
        c->device_id = e.device;
        c->flags = flags | ((flags & RADEON_R300) && !(flags & RADEON_RV350) ? RADEON_PCIE : 0u);
        c->name = name;
        return 0;
    }
    return 1;
}
#endif

/* The Radeon this device may claim (w.found and w.chip; looked for once): in GLOS's list where GLOS gives one, else by
   the configuration ports (radeon_find: its flags with the capability list's RADEON_PCIE), which reach the card only
   from a program GLOS hasn't made an app yet. A list without a Radeon: none (a Matrox's desktop), no port read. */
static RG_COLD int found(void)
{
    int r = -1;
    if (w.found)
        return w.found;
    w.found = -1;
#if defined(GLOS_STAT_PCI)
    if (rg_glos_caps() && (r = from_glos_list(&w.chip, &w.list_err)) == 0)    /* (no GLOS, no call: its gate unset) */
        w.found = 1;
#endif
    if (r < 0 && radeon_find() == 0) {
        w.chip = radeon;
        w.found = 1;
        w.list_err = 0;
    }
    return w.found;
}

/* The engine idle within us microseconds and within twice as many register reads (radeon_attach.c's rule) */
static RG_COLD int idle_within(uint32_t us)
{
    uint32_t t0 = sys_time_us(), n = 0, s;
    for (;;) {
        s = radeon_rd(RADEON_RBBM_STATUS);
        if ((s & RADEON_RBBM_FIFOCNT_MASK) >= 64u && !(s & RADEON_RBBM_ACTIVE))
            return 1;
        if (sys_time_us() - t0 >= us || ++n >= 2u * us)
            return 0;
    }
}

/* The frame buffer's place in the chip's own address space (chip.c's radeon_map: the R500's through MC_IND) */
static RG_COLD uint32_t fb_location(void)
{
    return (radeon.flags & RADEON_R500) ? (radeon_mc_rd(0x04) & 0xFFFFu) << 16
                                        : (radeon_rd(RADEON_MC_FB_LOCATION) & 0xFFFFu) << 16;
}

/* cp.c's aic_range_above, asked before radeon_cp_init: room for the AIC GART's range above the frame buffer (and above
   an AGP range right above it) in the chip's address space as the BIOS left it. 0 sends cp.c to mc_make_room, which
   stops the display: never in a window. */
static RG_COLD int aic_room(void)
{
    const uint32_t fbl = radeon_rd(RADEON_MC_FB_LOCATION), agl = radeon_rd(RADEON_MC_AGP_LOCATION);
    uint32_t top = (fbl & 0xFFFF0000u) | 0xFFFFu, at;
    const uint32_t ab = (agl & 0xFFFFu) << 16, atop = (agl & 0xFFFF0000u) | 0xFFFFu;
    if ((fbl & 0xFFFF0000u) == 0xFFFF0000u)
        return 0;
    if (ab <= atop && atop > top && ab <= top + 1u + GART_RANGE + (4u << 20))
        top = atop;
    at = (top + 1u + 0x3FFFFFu) & ~0x3FFFFFu;
    if (at < top || at > 0xFFFFFFFFu - GART_RANGE)
        return 0;
    if (ab <= atop && at <= atop && at + GART_RANGE - 1u >= ab)
        return 0;
    return 1;
}

/* The vertex area rg/radeon.c's open asks for (D6): the engine's transform on (the R400s and R500s, the R300s with
   DGL_TNL=1), 256 KB beside the ring; DGL_RADEON_VAREA=n kilobytes whatever (0 none); DGL_TNL=0 none. (Full screen
   leaves it out where the frame buffer is written write-combining; GLOS maps a program's blocks uncached.) */
static RG_COLD uint32_t varea_bytes(void)
{
    const char *t = getenv(RG_COLD_STR("DGL_TNL")), *e = getenv(RG_COLD_STR("DGL_RADEON_VAREA"));
    long kb;
    if (!(radeon.flags & (RADEON_HAS_TCL | RADEON_R300)) || (t && *t == '0'))
        return 0;
    if (e && *e) {
        kb = strtol(e, NULL, 10);
        return kb > 0 && kb <= 1024 ? (uint32_t)kb * 1024u : 0u;
    }
    if ((radeon.flags & RADEON_R300) && !(radeon.flags & (RADEON_R420 | RADEON_R500)) && !(t && *t == '1'))
        return 0;
    return (radeon.flags & RADEON_R200) ? 0u : 256u * 1024u;
}

/* The ring as the attach decided (w.ring), with the window's rules: AGP off, the vertex area as full screen */
static RG_COLD void ring_start(void)
{
    radeon_cp_agp_want = RADEON_AGP_OFF;
    radeon_cp_varea_want = varea_bytes();
    if (w.ring && radeon_cp_init(NULL, RING_BYTES) == 0)
        return;
    if (w.ring)
        RG_WARN(RG_COLD_STR("DGL-RADEON no command processor in the window: drawing by plain register writes"));
    w.ring = 0;                                 /* (not tried again in this window) */
}

/* The screen's pitch and offset as win_radeon.c's present_copy takes them */
static RG_COLD int screen_ok(const rg_screen *s)
{
    const uint32_t b = s->bpp / 8u;
    return b && s->pitch_bytes > 0 && !(s->pitch_bytes & 63) && (uint32_t)s->pitch_bytes <= PITCH_MAX &&
           !((s->off & 1023u) % b) && (uint32_t)s->width + (s->off & 1023u) / b <= COORD_MAX &&
           (uint32_t)s->height <= COORD_MAX;
}

static RG_COLD int chip(const rg_glwin_gpu *g, int bpp)
{
    if (g->vendor != RADEON_PCI_VENDOR) {
        rg_set_error(RG_COLD_STR("not an ATI card (vendor %04x)"), g->vendor);
        return -1;
    }
    if (w.found <= 0 || g->device != w.chip.device_id) {
        rg_set_error(RG_COLD_STR("GLOS's card %04x isn't the Radeon found on PCI (%04x)"), g->device,
                     w.found > 0 ? w.chip.device_id : 0u);
        return -1;
    }
    if (!(w.chip.flags & RADEON_R300)) {
        rg_set_error(RG_COLD_STR("the %s: windows on the R100 and R200 families come with W4 (docs/glwin-w2.md)"),
                     w.chip.name);
        return -1;
    }
    if (!g->owned) {
        rg_set_error(RG_COLD_STR("GLOS doesn't leave the engine the program's (DRAW_GPU's engine not OWNED): its "
                                 "desktop's 2D driver would draw beside the ring"));
        return -1;
    }
    if (g->regs_bytes < 0x8000u || !g->regs) {
        rg_set_error(RG_COLD_STR("%lu bytes of registers mapped: the layer needs 32 KB"), (unsigned long)g->regs_bytes);
        return -1;
    }
    if (g->vram < (2u << 20)) {
        rg_set_error(RG_COLD_STR("%lu bytes of video memory"), (unsigned long)g->vram);
        return -1;
    }
    if ((bpp != 16 && bpp != 32) || !screen_ok(&g->scr)) {
        rg_set_error(RG_COLD_STR("the desktop's screen (%d bits, pitch %d bytes, offset %lx) isn't the 2D engine's: "
                                 "rows of 64-byte units up to 16320, a whole pixel"), bpp, g->scr.pitch_bytes,
                     (unsigned long)g->scr.off);
        return -1;
    }
    memset(&radeon, 0, sizeof radeon);
    radeon.bus = 0xFF, radeon.dev = 31;         /* (no device there: the bus is GLOS's) */
    radeon.device_id = w.chip.device_id;
    radeon.revision = (uint8_t)g->revision;
    radeon.flags = w.chip.flags;
    radeon.name = w.chip.name;
    radeon.fb_phys = g->fb_phys;
    radeon.mmio_phys = g->regs_phys;
    radeon.vram_bytes = g->vram;
    if (radeon.flags & RADEON_R500) {           /* (the AVIVO cursor's 16 KB at the top: chip.c's radeon_map) */
        radeon.cursor_reserved = RADEON_R500_CURSOR_OFF(g->vram);
        radeon.vram_bytes = radeon.cursor_reserved;
    }
    radeon.fb = g->base;
    radeon.mmio = g->regs;
    radeon_dead = radeon_stalled = 0;
#if RG_LOG_LEVEL >= 1
    radeon_log = rg_logf;                       /* (the layer's lines, as rg/radeon.c's probe sets them: the ring's DMA,
                                                   a ring lost, the close's steps) */
#endif
    return 0;
}

/* Rows of 32 pixels (64 bytes at either depth, the pitch-and-offset word's unit; the depth buffer's at its own size) */
static RG_COLD int layout(const rg_open *o, int bpp, rg_glwin_layout *l)
{
    const int px = (o->width + 31) & ~31;
    const uint32_t kb = o->heap_kb ? o->heap_kb : 16384u;
    if ((uint32_t)px * (uint32_t)bytes_of(bpp) > PITCH_MAX || o->height > (int)COORD_MAX) {
        rg_set_error(RG_COLD_STR("no %dx%d window on the Radeon's engine"), o->width, o->height);
        return -1;
    }
    l->pitch_px = px;
    l->depth_bytes = o->depth_bits ? bytes_of(bpp) : 0;
    l->heap_least = 1024u * 1024u < kb * 1024u ? 1024u * 1024u : kb * 1024u;
    l->heap_most = kb * 1024u;
    return 0;
}

/* [a, a + n) over [b, b + m) */
static RG_COLD int over(uint32_t a, uint32_t n, uint32_t b, uint32_t m) { return n && m && a < b + m && b < a + n; }

/* A block over what the layer keeps (rg/vramres.h's ranges, from the same macros): the PCIe GART's table, the R500's
   cursor; for drawing targets the R400 family's first megabyte. GLOS lends none of them (G2); a check, not a rule. */
static RG_COLD const char *reserved_hit(const rg_glwin_blocks *b, uint32_t colour, uint32_t depth)
{
    const uint32_t heap = b->heap_end - b->heap_off;
    if ((radeon.flags & RADEON_PCIE) && (radeon.flags & RADEON_R300)) {
        const uint32_t t = RADEON_GART_TABLE_OFF(radeon.vram_bytes);
        const uint32_t n = RADEON_GART_TABLE_BYTES;
        if (over(b->front_off, colour, t, n) || over(b->back_off, colour, t, n) || over(b->z_off, depth, t, n)
            || over(b->heap_off, heap, t, n))
            return RG_COLD_STR("the PCIe GART's table");
    }
    if (radeon.cursor_reserved && (b->front_off + colour > radeon.cursor_reserved
                                   || b->back_off + colour > radeon.cursor_reserved
                                   || b->z_off + depth > radeon.cursor_reserved
                                   || b->heap_end > radeon.cursor_reserved))
        return RG_COLD_STR("the R500's cursor");
    if ((radeon.flags & RADEON_R420) && (b->front_off < (1u << 20) || b->back_off < (1u << 20)
                                         || (depth && b->z_off < (1u << 20))))
        return RG_COLD_STR("the R400 family's first megabyte (drawn wrong)");
    return NULL;
}

static RG_COLD void clear_buffers(void)
{
    int i;
    for (i = 0; i < (st.double_buffer ? 2 : 1); i++) {
        radeon_set_target(i ? st.back_off : st.front_off, st.pitch_bytes, st.bpp);
        radeon_set_clip(0, 0, st.width, st.height);
        radeon_fill(0, 0, st.width, st.height, 0);
    }
    if (st.depth_bits) {                        /* (all ones: Z24S8's stencil too) */
        const int zb = st.depth_bits == 16 ? 2 : 4;
        radeon_set_target(st.z_off, st.z_pitch_bytes, zb * 8);
        radeon_set_clip(0, 0, st.z_pitch_bytes / zb, st.z_rows);
        radeon_fill(0, 0, st.z_pitch_bytes / zb, st.z_rows, 0xFFFFFFFFu);
    }
}

static RG_COLD int attach(const rg_glwin_blocks *b, const rg_open *o, rg_opened *out)
{
    const int bytes = bytes_of(b->bpp);
    const uint32_t colour = (uint32_t)b->pitch_px * (uint32_t)bytes * (uint32_t)b->height;
    const uint32_t depth = o->depth_bits ? colour : 0u;
    const char *hit = reserved_hit(b, colour, depth);
    const char *e;
    uint32_t s0;
    if (hit) {
        rg_set_error(RG_COLD_STR("GLOS lent a block over %s"), hit);
        return -1;
    }
    RG_GPU_ENTER();
    if ((s0 = radeon_rd(RADEON_RBBM_STATUS)) == 0xFFFFFFFFu) {
        rg_set_error(RG_COLD_STR("the Radeon's registers read all ones"));
        return -1;
    }
    if (radeon_rd(RADEON_CP_CSQ_CNTL) & RADEON_CSQ_MODE_MASK) {
        rg_set_error(RG_COLD_STR("a command processor runs (CP_CSQ_CNTL %08lx: another program's ring, or no "
                                 "settle): no window"), (unsigned long)radeon_rd(RADEON_CP_CSQ_CNTL));
        return -1;
    }
    if (!idle_within(IDLE_US)) {
        rg_set_error(RG_COLD_STR("the engine busy for 100 ms (RBBM_STATUS %08lx)"), (unsigned long)s0);
        return -1;
    }
    radeon.fb_location = fb_location();
    radeon_mode_bpp = b->bpp;
    memset(&st, 0, sizeof st);
    st.width = b->width;
    st.height = b->height;
    st.bpp = b->bpp;
    st.pitch_bytes = b->pitch_px * bytes;
    st.double_buffer = o->double_buffer != 0;
    st.depth_bits = o->depth_bits ? (b->bpp == 32 ? 24 : 16) : 0;
    st.z_pitch_bytes = b->pitch_px * (st.depth_bits == 16 ? 2 : 4);     /* (no tiled depth on the R300 family) */
    st.z_rows = b->height;
    st.front_off = b->front_off;
    st.back_off = b->back_off;
    st.z_off = st.depth_bits ? b->z_off : 0;
    st.heap_off = b->heap_off;
    st.heap_end = b->heap_end;
    st.front_is_a = 1;
    w.hooks = *o;
    w.skip = 0;
    radeon_engine_setup(st.bpp, st.pitch_bytes);
    e = getenv(RG_COLD_STR("DGL_RADEON_RING"));
    w.ring = !(e && *e == '0') && ((radeon.flags & RADEON_PCIE) || aic_room());
    if (!w.ring && !(e && *e == '0'))
        RG_WARN(RG_COLD_STR("DGL-RADEON no room for the GART's range above the frame buffer (MC_FB_LOCATION %08lx): "
                            "register writes in the window"), (unsigned long)radeon_rd(RADEON_MC_FB_LOCATION));
    ring_start();
    if (radeon_cp_running()) {
        RG_WARN(RG_COLD_STR("DGL-RADEON the command processor from a 64 KB ring in system memory (a GLOS window)"));
        radeon_cp_say_dma();                    /* (what the card reads in system memory, as full screen says it) */
    }
    st.active = 1;
    clear_buffers();
    if (radeon_sync(SYNC_US) != 0) {
        radeon_cp_stop();                       /* (the ring given back before the open fails: glwin.c's close follows) */
        st.active = 0;
        rg_set_error(RG_COLD_STR("the engine not idle after the window's clear"));
        return -1;
    }
    out->width = st.width;
    out->height = st.height;
    out->pitch_px = b->pitch_px;
    out->double_buffer = st.double_buffer;
    out->depth_bits = st.depth_bits;
    out->stencil_bits = st.depth_bits == 24 ? 8 : 0;
    out->color_bits = st.bpp;
    out->vsync = 0;                             /* (shown by copies, not by the display) */
    out->mem_start = st.heap_off;
    out->mem_end = st.heap_end;
    out->vram_bytes = radeon.vram_bytes;
    return 0;
}

/* The lock came back after someone else had the engine (the window's resync, rg_gpu_slow's): above. */
static RG_COLD void renew(void)
{
    if (!st.active)
        return;
    if (radeon_cp_running()) {
        if ((radeon_rd(RADEON_CP_CSQ_CNTL) & RADEON_CSQ_MODE_MASK) == RADEON_CSQ_PRIBM_INDBM && idle_within(IDLE_US))
            radeon_cp_stop();                   /* (still ours and idle: an ordinary stop) */
        else
            (void)radeon_cp_abandon();          /* (quieted under the program: cplost's stop; else the recovery) */
    }
    w.renews++;
    w.skip = 1;
    w.lost = 1;
    if (radeon_dead)
        return;
    radeon.fb_location = fb_location();
    radeon_engine_setup(st.bpp, st.pitch_bytes);
    ring_start();
    radeon_cp_lost = radeon_stalled = 1;        /* (the drawing layer's next check: its state and textures again ...) */
    radeon_cp_renewed = radeon_cp_running();    /* (... the ring kept; none: a lost ring's state, register writes) */
    radeon_cp_stuck = !radeon_cp_renewed;
    RG_INFO(RG_COLD_STR("DGL-RADEON the GPU lock came back: the ring made new (%u)"), w.renews);
}

RG_COLD int rg_radeon_glwin_renew(void)
{
    const unsigned r = w.renews;
    if (!w.presenting || !st.active)
        return -1;
    RG_GPU_ENTER();                             /* (its resync may renew already) */
    if (w.renews == r)
        renew();
    radeon_cp_renewed = 0;
    radeon_cp_lost = radeon_cp_stuck = radeon_stalled = 0;      /* (the caller sends its state and textures again) */
    return radeon_cp_running() ? 0 : -1;
}

RG_COLD int rg_radeon_glwin_blocks_lost(void)
{
    const int r = w.presenting && w.lost;
    w.lost = 0;
    return r;
}

static const rg_glwin_dev radeon_glwin MGA_COLD_DATA = {
    .dev = &rg_radeon_win_device,
    .chip = chip,
    .layout = layout,
    .attach = attach,
    .resync_owned = renew,
};

/* ---- The window's table ------------------------------------------------------------------------------------- */

static RG_COLD int w_window_ok(void)
{
    int bpp, r;
    if (w.presenting)
        return 1;
    if (found() < 0) {                          /* (no Radeon here: silent; no way to tell while GPUWIN is offered: said) */
        if (w.list_err && !w.said && (rg_glos_caps() & GLOS_MACHINE_GPUWIN)) {
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN no Radeon looked for: GLOS's PCI list refused (error %d) and the PCI "
                                "ports read nothing (a GLOS app reaches none): the next device's window"), w.list_err);
            w.said = 1;
        }
        return 0;
    }
    if (!wanted()) {                            /* (DGL_GLWIN asking for another window: said once) */
        if (!w.said && (rg_glos_caps() & GLOS_MACHINE_DESKTOP))
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN DGL_GLWIN=%s on the %s: the software window"),
                    getenv(RG_COLD_STR("DGL_GLWIN")), w.chip.name);
        w.said = 1;
        return 0;
    }
    r = rg_glwin_preflight(&radeon_glwin, &bpp);
    if (r == 0)
        return 1;
    if (r == RG_GLWIN_SOFT && !w.said && (rg_glos_caps() & GLOS_MACHINE_DESKTOP))
        rg_glwin_refused(RG_COLD_STR("the software window"));
    w.said = 1;
    return 0;
}

static RG_COLD int w_window_modes(rg_mode *out, int max)
{
    static const short sizes[][2] MGA_COLD_DATA = { { 320, 200 }, { 320, 240 }, { 400, 300 }, { 512, 384 },
                                                    { 640, 400 }, { 640, 480 }, { 800, 600 }, { 1024, 768 },
                                                    { 1280, 1024 } };
    unsigned i;
    int n = 0, bpp;
    if (!w_window_ok() || rg_glwin_preflight(&radeon_glwin, &bpp) != 0)
        return 0;
    for (i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        rg_mode d;
        if (!rg_glos_fits(sizes[i][0], sizes[i][1]))
            continue;
        memset(&d, 0, sizeof d);
        d.width = d.display_width = sizes[i][0];
        d.height = d.display_height = sizes[i][1];
        d.color_bits = bpp;
        d.pitch_px = (sizes[i][0] + 31) & ~31;
        d.can_double_buffer = 1;
        d.max_depth_bits = bpp == 32 ? 24 : 16;
        if (out && n < max)
            out[n] = d;
        n++;
    }
    return n;
}

static RG_COLD void after_end(void);
static RG_COLD void quiet_if_idle(void);

static RG_COLD int w_open_glos(const rg_open *o, rg_opened *out)
{
    const int r = rg_glwin_open(&radeon_glwin, o, out);
    if (r == 0) {
        w.presenting = 1;
        after_end();                            /* (the open's first present's END: a take there resynchronised before
                                                   the drawing layer's state goes into the ring) */
        quiet_if_idle();
        return 0;
    }
    if (r != RG_GLWIN_SOFT)
        return r;
    /* (a refusal only the open finds, the blocks' VRAM or the engine's state: DOS-GL picked this device's window
       before it; the next dglInit gets the software window, as the Matrox's opt-in path does) */
    rg_glwin_refused(RG_COLD_STR("none (the next open takes the software window)"));
    rg_set_error(RG_COLD_STR("the Radeon's GLOS window: %s"), rg_glwin_why());
    return -1;
}

static RG_COLD void w_close(void)
{
    if (st.active) {
        /* (said always, once: the CPU's waits for the chip inside the frames, the room in the ring and the vertex
           area's fences, beside glwin.c's present times; under GLOS's 160-character split) */
        RG_ERR(RG_COLD_STR("DGL-RADEON window: ring waits %lu for %lu ms, %u renews (%u frames dropped), %lu sync "
                           "timeouts"), (unsigned long)radeon_cp_waits, (unsigned long)(radeon_cp_wait_us / 1000u),
               w.renews, w.skipped, (unsigned long)w.timeouts);
        if (rg_lock.on && *rg_lock.held && *rg_lock.lost == rg_lock.seen) {
            RG_GPU_ENTER();
            radeon_cp_stop();                   /* (drained, the GART's registers as found, the DOS memory freed) */
        } else
            radeon_cp_forget();                 /* (the engine GLOS's: its settle stops the ring at the claim's end) */
        st.active = 0;
    }
    w.presenting = 0;
    rg_glwin_close(1);
}

static RG_COLD int w_surface(int which, rg_surface *s)
{
    if (!st.active)
        return -1;
    s->off = rg_radeon_color_off(which == RG_SURF_FRONT);
    s->pitch_bytes = st.pitch_bytes;
    s->bpp = st.bpp;
    s->width = st.width;
    s->height = st.height;
    return 0;
}

/* Quiet (GLOS's share->quiet: GLOS may take the engine without waiting) only with the ring fetched to its last dword
   given, nothing given that wasn't (wptr is what the chip was told), and the engine idle; else left 0, and GLOS's
   cooperative take waits (W2, 2026-12-19: a take that stopped a live ring left the RV530's GA stuck past any reset). */
static RG_COLD void quiet_if_idle(void)
{
    const int empty = radeon_cp_running() ? (radeon_rd(RADEON_CP_RB_RPTR) & (RING_BYTES / 4u - 1u)) == radeon_cp_wptr()
                                          : 1;
    if (empty && radeon_idle())
        RG_GPU_QUIET();
}

/* After a present's END, which comes after the fence each frame whatever BEGIN said: GLOS's safe point, where it takes a
   Radeon claimant's engine when it wants it (proposed to GLOS 2026-12-19), giving it back before END returns, `lost`
   moved. The lock looked at at once, so such a take is resynchronised (the ring made new, blocks_lost set) before the
   next frame's first draw, which the r300 back end makes without a look of its own. Nothing was drawn across a take
   there: the next frame is whole, and presented (no swap skipped for it). */
static RG_COLD void after_end(void)
{
    const unsigned r = w.renews;
    RG_GPU_ENTER();
    if (w.renews != r)
        w.skip = 0;
}

/* The finished buffer presented (the back one; single-buffered the front), then the two exchanged, then quiet (above).
   After a renew nothing presented: GLOS's take copied none of the blocks (W2, agreed with GLOS 2026-12-19), so the
   front's and the back's contents are undefined from the take; the frame drawn across it is dropped and the next one
   presented, the buffers kept (the front shown again would be the undefined block). */
static RG_COLD int w_swap(int vsync)
{
    rg_surface s;
    int back;
    (void)vsync;
#if defined(RADEON_FREEZE_PROBE)
    radeon_cp_probe_frame();
#endif
    if (!st.active)
        return 0;
    RG_GPU_ENTER();                             /* (a renew here is this swap's: before anything is presented) */
    if (w.skip) {
        w.skip = 0;
        w.skipped++;
        quiet_if_idle();
        return RG_SWAP_TARGET;
    }
    back = st.double_buffer;
    if (w_surface(back ? RG_SURF_BACK : RG_SURF_FRONT, &s) != 0)
        return 0;
    rg_glwin_present(&s);
    if (back)
        st.front_is_a = !st.front_is_a;
    after_end();
    quiet_if_idle();                            /* (the present's fence: the copies done, the ring empty) */
    return RG_SWAP_TARGET;
}

static RG_COLD int w_present_front(void) { return 0; }
static RG_COLD void w_draw_buffer(int front) { st.draw_front = front; }

static RG_COLD int w_idle(void)
{
    RG_GPU_ENTER();
    return radeon_cp_running() ? radeon_cp_idle_poll() : radeon_idle();
}

static RG_COLD int w_sync(void)
{
    RG_GPU_ENTER();
    if (radeon_sync(SYNC_US) != 0) {
        w.timeouts++;
        return -1;
    }
    if (w.hooks.on_sync)
        w.hooks.on_sync();
    return 0;
}

static RG_COLD void w_target(const rg_surface *s)
{
    RG_GPU_ENTER();
    radeon_set_target(s->off, s->pitch_bytes, s->bpp);
    radeon_set_clip(0, 0, s->width, s->height);
}
static RG_COLD void w_fill(int x, int y, int ww, int h, uint32_t pixel)
{
    RG_GPU_ENTER();
    radeon_fill(x, y, ww, h, pixel);
}
static RG_COLD void w_copy(int sx, int sy, int dx, int dy, int ww, int h)
{
    RG_GPU_ENTER();
    radeon_copy(sx, sy, dx, dy, ww, h);
}
static RG_COLD void w_copy_from(const rg_surface *src, int sx, int sy, int dx, int dy, int ww, int h)
{
    RG_GPU_ENTER();
    radeon_copy_from(src->off, src->pitch_bytes, sx, sy, dx, dy, ww, h);
}
static RG_COLD void w_image(int x, int y, int ww, int h, const void *px, int stride)
{
    RG_GPU_ENTER();
    radeon_image(x, y, ww, h, px, stride);
}
static RG_COLD void w_mono(int x, int y, int ww, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg,
                           int flags)
{
    RG_GPU_ENTER();
    radeon_mono(x, y, ww, h, bits, stride, fg, bg, (flags & RG_MONO_TRANSPARENT) ? RADEON_MONO_TRANSPARENT : 0u);
}

/* rg/radeon.c's read_px, through GLOS's view of the blocks */
static RG_COLD int w_read(int front, int x, int y, int ww, int h, uint8_t *rgba, int stride)
{
    const volatile uint8_t *fb;
    int i, j;
    if (!st.active)
        return -1;
    (void)w_sync();                             /* (not quiet while the CPU reads the blocks: a take now would leave
                                                   them undefined, GLOS copying none) */
    fb = radeon.fb + rg_radeon_color_off(front);
    for (j = 0; j < h; j++, rgba += stride) {
        const int sy = y + j;
        uint8_t *p = rgba;
        if ((j & 15) == 15 && w.hooks.yield)
            w.hooks.yield();
        for (i = 0; i < ww; i++, p += 4) {
            const int sx = x + i;
            unsigned r = 0, g = 0, b = 0;
            if (sx >= 0 && sx < st.width && sy >= 0 && sy < st.height) {
                const volatile uint8_t *q = fb + (uint32_t)sy * (uint32_t)st.pitch_bytes +
                                            (uint32_t)sx * (uint32_t)bytes_of(st.bpp);
                if (st.bpp == 32) {
                    b = q[0], g = q[1], r = q[2];
                } else {
                    const unsigned c = q[0] | (unsigned)q[1] << 8;
                    r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
                    r = (r << 3) | (r >> 2), g = (g << 2) | (g >> 4), b = (b << 3) | (b >> 2);
                }
            }
            p[0] = (uint8_t)r, p[1] = (uint8_t)g, p[2] = (uint8_t)b, p[3] = 255;
        }
    }
    return 0;
}

static RG_COLD int w_probe(void) { return w.presenting ? 0 : -1; }

static RG_COLD void w_caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = radeon.vram_bytes;
    c->max_color_bits = st.active ? st.bpp : 32;
    c->windows = 1;
}

static RG_COLD int w_open(const rg_open *o, rg_opened *out)
{
    (void)o, (void)out;
    rg_set_error(RG_COLD_STR("the Radeon's window table opens windows only"));
    return -1;
}

static RG_COLD void w_info(rg_info *i)
{
    memset(i, 0, sizeof *i);
    i->chip_name = radeon.name;
    i->device_id = radeon.device_id;
    i->revision = radeon.revision;
    i->vram_bytes = radeon.vram_bytes;
    i->fb_phys = radeon.fb_phys;
    i->mmio_phys = radeon.mmio_phys;
    i->fifo_depth = 64;
    i->display_width = i->picture_width = st.active ? st.width : 0;
    i->display_height = i->picture_height = st.active ? st.height : 0;
    i->fit = st.active ? RG_COLD_STR("window") : NULL;
}

static RG_COLD void w_stats(rg_stats *s)
{
    rg_glwin_stats g;
    memset(s, 0, sizeof *s);
    s->timeouts = w.timeouts;
    rg_glwin_get_stats(&g);
    s->present_us = (uint32_t)g.us_total;      /* (the presents' time: DGL_STATS's present_ms, a second's) */
}

static RG_COLD void w_crash(void)
{
    if (st.active && radeon.mmio)
        RG_ERR(RG_COLD_STR("DGL-RADEON RBBM_STATUS=%08lx CP_RB_RPTR=%08lx command processor %s (a GLOS window, %u "
                           "renews)"), (unsigned long)radeon_rd(RADEON_RBBM_STATUS),
               (unsigned long)radeon_rd(RADEON_CP_RB_RPTR),
               radeon_cp_running() ? RG_COLD_STR("running") : RG_COLD_STR("off"), w.renews);
}

const rg_device rg_radeon_win_device MGA_COLD_DATA = {
    .name = name_,
    .probe = w_probe,
    .caps = w_caps,
    .modes = w_window_modes,
    .open = w_open,
    .window_ok = w_window_ok,
    .window_modes = w_window_modes,
    .open_glos = w_open_glos,
    .close = w_close,
    .swap = w_swap,
    .present_front = w_present_front,
    .draw_buffer = w_draw_buffer,
    .surface = w_surface,
    .target = w_target,
    .clip = radeon_set_clip,                    /* (the clip's numbers alone: no engine touched) */
    .fill = w_fill,
    .copy = w_copy,
    .copy_from = w_copy_from,
    .image = w_image,
    .mono = w_mono,
    .idle = w_idle,
    .sync = w_sync,
    .read = w_read,
    .info = w_info,
    .stats = w_stats,
    .crash = w_crash,
    .win = &rg_radeon_win,
};

#else   /* no GLOS here (the rig, the host), GLOS's header before 2.28, or Glide's Open Watcom build */

static RG_COLD int w_window_ok(void) { return 0; }
static RG_COLD int w_window_modes(rg_mode *out, int max) { (void)out, (void)max; return 0; }
static RG_COLD int w_open_glos(const rg_open *o, rg_opened *out) { (void)o, (void)out; return 1; }
static RG_COLD void w_close(void) { }
RG_COLD int rg_radeon_glwin_renew(void) { return -1; }
RG_COLD int rg_radeon_glwin_blocks_lost(void) { return 0; }

const rg_device rg_radeon_win_device MGA_COLD_DATA = {
    .name = name_,
    .window_ok = w_window_ok,
    .window_modes = w_window_modes,
    .open_glos = w_open_glos,
    .close = w_close,
};

#endif
