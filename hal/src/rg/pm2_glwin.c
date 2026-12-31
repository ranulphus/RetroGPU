/* pm2_glwin.c - the 3Dlabs Permedia 2's GLOS window, presented by the program itself (the windowed-GL plan, W5:
 * docs/glwin-w5.md; rg/glwin.h; GLOS's docs/v1/glwin-api.md): TI's TVP4020 (bench E's Creative CT6610, 104C:3D07) and
 * 3Dlabs' own Permedia 2 (3D3D:0007), 4 MB of SGRAM, PCI.
 *
 * rg/3dlabs.c's full-screen table can't be a window's (its probe scans PCI and maps the card, its open sets the
 * layer's own mode and the memory clock, its swap queues a flip), so the window has a table of its own,
 * rg_pm2_win_device, which rg_window_device hands out in its place (rg_pm2_win's window_dev, as radeon_glwin.c's), and
 * whose drawing back end is the full-screen table's (DOS-GL's context.c): the same layer on the same context (rg_pm2:
 * the back end reads its buffers' offsets and pitch from it), in blocks GLOS lends.
 * - The pre-flight (window_ok): a Permedia 2 in GLOS's own list of PCI functions (SYS STAT's GLOS_STAT_PCI: an app
 *   reaches no configuration port), so no other card's desktop is ever claimed by this device's DRAW_GPU; then
 *   glwin.c's (VERSION, CORE_INIT, DRAW_GPU asking for the present path); the chip from DRAW_GPU's answer: GLOS's card
 *   the one found, the engine the program's (GLOS_GPU_ENGINE_OWNED: GLOS's 3dlabs desktop module down for the claim's
 *   life, its desktop drawn by the CPU; else GLOS's 2D would share the units with the program's 3D state between
 *   frames), region 0's 64 KB mapped, 2 to 8 MB of memory, the screen 16 or 32 bits at one of TI's widths in pixels
 *   (pm2_width_pp: GLOS's own modes, pm2_own_set, always are), 8-byte aligned, within the rectangle's 12-bit fields.
 *   No register is touched: the layer's chip (pm2) is set from the answer, its PCI location one where no device
 *   answers, its memory clock GLOS's (never measured, set or put back here), no input DMA (the PCI bus is GLOS's).
 * - The buffers: front, back and the localbuffer (Z16; Z15 and the one-bit stencil when stencil is asked for) at the
 *   smallest of TI's widths that holds the window's width (DGL_PM2_WINPITCH=screen: the desktop's, for the copy's A/B:
 *   one rectangle a clip, packed, against a rectangle a row), each a block of its own; the texture heap a block of
 *   256 KB at least, as much as GLOS has at most (DGL_TEXHEAP_KB caps it), the back end evicting textures oldest first
 *   as full screen. 4 MB is short: where GLOS's memory holds the window's colour buffer once but not twice (beside its
 *   localbuffer and 256 KB of textures: 640x480 on an 800x600x32 desktop), the window is drawn and presented from one
 *   colour block (the context still double-buffered: GL_FRONT and GL_BACK the same pixels, which only the copy shows;
 *   a DGL-WARN line says so); where not even once, no window (the open says why). docs/glwin-w5.md has the table.
 * - The attach, under the lock: region 0 answering, no reset under way, both apertures the standard view (the CPU's
 *   texels are the engine's), the engine idle within 100 ms by the settle's look (no input DMA counted, the FIFO
 *   empty, the graphics processor not active), its FIFO's room as found then; the window's 2D state
 *   (pm2_engine_state: every unit 2D leaves alone off), the colour buffers black and the localbuffer at its farthest by
 *   block fills, a Sync.
 * - The present (glwin.c: the drain, BEGIN, the copies, the fence, END): the 2D state for the screen (GLOS's surface at
 *   BEGIN: its offset, pitch and format) sent once a present, then each visible rectangle the layer's copy from the
 *   finished buffer at its pitch to the screen at the desktop's (engine2d.c's copy_core: one rectangle when the two
 *   pitches match; else a rectangle a row, TI's rule for another width, packed at 16 bits; PM2TWOD's and PATTACH's
 *   copy-from on bench E), the 3D state put back (pm2_3d_begin: the copies' 2D state shares every unit), then a Sync
 *   (TI's: the Sync tag back through the output FIFO, read only while OutFIFOWords says a word is there), within
 *   RG_PRESENT_FENCE_US. The swap ends quiet only with nothing written since that Sync (pm2_quiet) or the engine read
 *   idle. No flip, no SuspendUntilFrameBlank, no ScreenBase, no retrace, no RAMDAC, cursor or clock.
 * - The lock moving (`lost`: GLOS took the engine for a session, a mode set, a machine, and settled it: drained, or
 *   rg/settle.c's soft reset; its blocks not copied, their contents undefined): the FIFO's room forgotten, the engine
 *   read idle (else stuck: pm2_dead, and the back end ends the program as at any stop), the window's 2D state and the
 *   3D state sent again, and the back end told (rg_pm2_glwin_blocks_lost, read by its device-sync hook) to drop every
 *   texture's copy and send its state again before the next frame (the texel LUT and textures went with the take);
 *   the frame drawn across the take isn't presented. A take inside a present's END (GLOS's safe point) is renewed as END
 *   returns, before the next frame's first write: that frame is whole and presented.
 * - The close: the engine idle (glwin.c's fence), the blocks, the window and the lock given back. No text mode, nothing
 *   of the display's.
 * The lock is looked at (RG_GPU_ENTER) by every entry of this table that touches the engine and by DOS-GL's drain and
 * yield; the back end's hot code has none (as the Radeon's): GLOS keeps region 0 unmapped while it has the engine, so a
 * write meanwhile waits in GLOS's fault for the lock.
 *
 * Cold (RG_COLD, its strings RG_COLD_STR, its tables MGA_COLD_DATA, its state MGA_COLD_BSS): adding it moved no
 * drawing code. */
#include "rg/glwin.h"
#include "rg/3dlabs_dev.h"
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "3dlabs/tri.h"
#include "mga/sys.h"
#include <stdlib.h>
#include <string.h>

#define st rg_pm2

static const char name_[] MGA_COLD_DATA = "3dlabs";

#if defined(RG_GLOS_CALLS) && defined(GLOS_DRAW_PRESENT_BEGIN) && !defined(__WATCOMC__)

#define IDLE_US         100000u         /* the engine idle at the attach (and after a take) within this, or none */
#define SYNC_US         500000u
#define HEAP_LEAST      (256u * 1024u)  /* the texture heap's block at least (3dlabs.c's TEXTURE_RESERVE) */
#define COORD_MAX       2047            /* the rectangle's 12-bit fields as engine2d.c clips them */
#define AP_NOT_STANDARD 0x3FBu          /* ApertureOne/Two: byte swap, packed 16-bit, SVGA, ROM (3dlabs_attach.c's) */
#define GP_ACTIVE       0x80000000u     /* FIFODiscon bit 31 */

static struct {
    int found;                          /* found() at the first window_ok: 1 a Permedia 2 in GLOS's list, -1 none */
    int list_err;                       /* (found -1) GLOS's PCI list refused with this error */
    unsigned vendor, device;            /* ... the one found */
    int presenting;                     /* a window open */
    int said;                           /* the software window's DGL-WARN line given */
    int one;                            /* a double-buffered window drawn and presented from one colour block */
    int twod;                           /* a present's 2D state on the engine: the 3D state's to put back */
    int skip;                           /* a take since the last swap: the next swap presents nothing */
    int lost;                           /* a take since rg_pm2_glwin_blocks_lost last said so */
    unsigned renews, skipped, timeouts;
    int scr_px;                         /* the screen's pitch in pixels (DRAW_GPU's) */
    void (*on_sync)(void), (*yield)(void);
} w MGA_COLD_BSS;

/* The lock looked at (RG_GPU_ENTER, out of line: once here, not at each of the table's entries) */
static RG_COLD void enter(void) { RG_GPU_ENTER(); }

static RG_COLD int wanted(void)         /* (DGL_GLWIN unset or "present": the present path; else the software window) */
{
    const char *e = getenv(RG_COLD_STR("DGL_GLWIN"));
    return !e || !*e || !strcmp(e, RG_COLD_STR("present"));
}

static RG_COLD int pm2_id(unsigned vendor, unsigned device)
{
    return (vendor == PM2_PCI_VENDOR_TI && device == PM2_PCI_TVP4020)
           || (vendor == PM2_PCI_VENDOR_3DLABS && device == PM2_PCI_PERMEDIA2);
}

/* A Permedia 2 (its ids) in GLOS's list of PCI functions (glwin.c's rg_glwin_pci_find) */
static RG_COLD int pm2_match(const rg_glwin_pci *p) { return pm2_id(p->vendor, p->device); }

/* The Permedia 2 this device may claim (w.found, w.vendor, w.device; looked for once): in GLOS's list (an app reaches
   no configuration port). No list (no GLOS, or GLOS refused it): none. */
static RG_COLD int found(void)
{
    rg_glwin_pci p;
    if (!w.found) {
        w.found = -1;
        if (rg_glwin_pci_find(pm2_match, &p, &w.list_err) == 0)
            w.vendor = p.vendor, w.device = p.device, w.found = 1;
    }
    return w.found;
}

/* A surface the engine can address as a target (TI's widths, 8-byte aligned, a whole pixel; within the rectangle's
   fields): the screen's rule at the pre-flight, and present_copy's */
static RG_COLD int screen_ok(const rg_screen *s, int b)
{
    const int px = b && s->pitch_bytes > 0 && !(s->pitch_bytes % b) ? s->pitch_bytes / b : 0;
    return px && (int)pm2_width_pp((unsigned)px, NULL) == px && !(s->off & 7u) && !(s->off % (uint32_t)b) &&
           s->width > 0 && s->width <= px && s->width <= COORD_MAX && s->height > 0 && s->height <= COORD_MAX;
}

/* The engine idle by the settle's look (settle.c's pm2_idle_regs: reads alone) */
static RG_COLD int idle_regs(void)
{
    return !(pm2_rd(PM2_R0_DMA_COUNT) & 0xFFFFu) && pm2_rd(PM2_R0_IN_FIFO_SPACE) >= 256u &&
           !(pm2_rd(PM2_R0_FIFO_DISCON) & GP_ACTIVE);
}

/* ... within us microseconds and within twice as many looks, whichever ends first (3dlabs_attach.c's rule: GLOS's
   clock stands still with interrupts off) */
static RG_COLD int idle_within(uint32_t us)
{
    uint32_t t0, n = 0;
    if (idle_regs())
        return 1;
    t0 = sys_time_us();
    while (!idle_regs())
        if (sys_time_us() - t0 >= us || ++n >= 2u * us)
            return 0;
    return 1;
}

/* (the engine idle) Words in the output FIFO no Sync of ours waits for, read out and said: a program killed between
   its Sync and the tag's read left one, and every Sync after it would come back one early (fifo.c's
   pm2_out_fifo_drop; bench E, 2026-12-24) */
static RG_COLD void out_words(const char *when)
{
    const int n = pm2_out_fifo_drop(0);
    if (n > 0)
        RG_ERR(RG_COLD_STR("DGL-PM2 window: %d words left in the output FIFO read out at %s (a killed program's "
                           "Sync tag)"), n, when);
}

static RG_COLD int chip(const rg_glwin_gpu *g, int bpp)
{
    if (w.found <= 0 || g->vendor != w.vendor || g->device != w.device) {
        rg_set_error(RG_COLD_STR("GLOS's card %04x:%04x: not the Permedia 2 found"), g->vendor, g->device);
        return -1;
    }
    if (!g->owned) {
        rg_set_error(RG_COLD_STR("DRAW_GPU's engine not OWNED"));
        return -1;
    }
    if (!g->regs || g->regs_bytes < PM2_R0_MAP_BYTES || g->vram < (2u << 20) || g->vram > (8u << 20)) {
        rg_set_error(RG_COLD_STR("registers %lu, memory %lu bytes"), (unsigned long)g->regs_bytes,
                     (unsigned long)g->vram);
        return -1;
    }
    if ((bpp != 16 && bpp != 32) || !screen_ok(&g->scr, bpp / 8)) {
        rg_set_error(RG_COLD_STR("a screen of %d bits, pitch %d, offset %lx: not the engine's"), bpp,
                     g->scr.pitch_bytes, (unsigned long)g->scr.off);
        return -1;
    }
    memset(&pm2, 0, sizeof pm2);
    pm2.bus = 0xFF, pm2.dev = 31;       /* (no device there: the bus is GLOS's) */
    pm2.vendor = (uint16_t)g->vendor, pm2.device_id = (uint16_t)g->device, pm2.revision = (uint8_t)g->revision;
    pm2.r0_phys = g->regs_phys, pm2.fb_phys = g->fb_phys;
    pm2.vram_bytes = g->vram;
    pm2.r0 = (volatile uint32_t *)g->regs;
    pm2.fb = g->base;
    pm2_dead = 0;
    pm2_fifo_forget();
    w.scr_px = g->scr.pitch_bytes / (bpp / 8);
    return 0;
}

/* The buffers' width in pixels for a window width wide: TI's smallest that holds it, or the screen's (above) */
static RG_COLD int pitch_for(int width)
{
    const char *e = getenv(RG_COLD_STR("DGL_PM2_WINPITCH"));
    const int px = (int)pm2_width_pp((unsigned)width, NULL);
    return px && e && !strcmp(e, RG_COLD_STR("screen")) && w.scr_px >= px ? w.scr_px : px;
}

static RG_COLD int layout(const rg_open *o, int bpp, rg_glwin_layout *l)
{
    const uint32_t kb = o->heap_kb ? o->heap_kb : 8192u;
    (void)bpp;
    if (o->width > COORD_MAX || o->height > COORD_MAX || !(l->pitch_px = pitch_for(o->width))) {
        rg_set_error(RG_COLD_STR("no %dx%d window (2047 at most)"), o->width, o->height);
        return -1;
    }
    l->depth_bytes = o->depth_bits ? 2 : 0;     /* (the localbuffer's 16 bits at either depth) */
    l->heap_least = HEAP_LEAST < kb * 1024u ? HEAP_LEAST : kb * 1024u;
    l->heap_most = kb * 1024u;
    return 0;
}

/* Whether GLOS's memory holds the window's buffers double-buffered (front, back, the localbuffer, the texture heap's
   least, as glwin.c asks for them): blocks taken and given back at once. 1 also where layout() refuses (the open
   says why). */
static RG_COLD int double_fits(const rg_open *o, int bpp)
{
    rg_glwin_layout l;
    struct glos_vram v;
    uint32_t need[4], got[4];
    int n = 0, k, ok = 1;
    memset(&l, 0, sizeof l);
    if (layout(o, bpp, &l) != 0)
        return 1;
    need[0] = need[1] = (uint32_t)l.pitch_px * (uint32_t)o->height * (uint32_t)(bpp / 8);
    need[2] = (uint32_t)l.pitch_px * (uint32_t)o->height * (uint32_t)l.depth_bytes;
    need[3] = l.heap_least;
    for (k = 0; k < 4 && ok; k++) {
        if (!need[k])
            continue;
        memset(&v, 0, sizeof v);
        v.size = sizeof v;
        v.least = need[k], v.align = 4096;
        if ((ok = rg_glos_call(GLOS_DRAW_VRAM, &v) == 0) != 0)
            got[n++] = v.offset;
    }
    while (n) {
        memset(&v, 0, sizeof v);
        v.size = sizeof v;
        v.op = 1;
        v.offset = got[--n];
        rg_glos_call(GLOS_DRAW_VRAM, &v);
    }
    return ok;
}

/* The window's 2D state (pm2_engine_state: every unit 2D leaves alone off), its back buffer the target */
static RG_COLD int window_2d(void)
{
    uint32_t pp;
    (void)pm2_width_pp((unsigned)st.pitch_px, &pp);
    pm2_engine_state(pp, st.bpp);
    return pm2_set_target(rg_pm2_color_off(0), st.pitch_bytes, st.bpp);
}

static RG_COLD int attach(const rg_glwin_blocks *b, const rg_open *o, rg_opened *out)
{
    int i;
    enter();
    if (pm2_rd(PM2_R0_MEM_CONFIG) == 0xFFFFFFFFu || (pm2_rd(PM2_R0_RESET_STATUS) & 0x80000000u)) {
        rg_set_error(RG_COLD_STR("region 0 not answering, or a reset under way"));
        return -1;
    }
    if ((pm2_rd(PM2_R0_APERTURE_ONE) | pm2_rd(PM2_R0_APERTURE_TWO)) & AP_NOT_STANDARD) {
        rg_set_error(RG_COLD_STR("an aperture not the standard view"));
        return -1;
    }
    if (!idle_within(IDLE_US)) {
        rg_set_error(RG_COLD_STR("the engine busy for 100 ms"));
        return -1;
    }
    out_words(RG_COLD_STR("the attach"));
    pm2.fifo_idle = pm2_rd(PM2_R0_IN_FIFO_SPACE);
    pm2_dead = 0;
    pm2_fifo_forget();
    memset(&st, 0, sizeof st);
    st.width = b->width;
    st.height = b->height;
    st.bpp = b->bpp;
    st.pitch_px = b->pitch_px;
    st.pitch_bytes = b->pitch_px * (b->bpp / 8);
    st.double_buffer = o->double_buffer || w.one;   /* (one block: back_off is front_off, glwin.c's) */
    st.depth_bits = o->depth_bits ? (o->stencil_bits ? 15 : 16) : 0;
    st.stencil_bits = st.depth_bits == 15;
    st.front_off = b->front_off;
    st.back_off = b->back_off;
    st.z_off = st.depth_bits ? b->z_off : 0;
    st.heap_off = b->heap_off;
    st.heap_end = b->heap_end;
    st.front_is_a = 1;
    w.on_sync = o->on_sync, w.yield = o->yield;
    w.skip = w.lost = w.twod = 0;
    /* Everything clear: the colour buffers black, the localbuffer at its farthest (3dlabs.c's open), block fills */
    for (i = 0; i < 3; i++) {
        const uint32_t off = i == 0 ? st.front_off : i == 1 ? st.back_off : st.z_off;
        if ((i == 1 && off == st.front_off) || (i == 2 && !st.depth_bits))
            continue;
        if (pm2_set_target(off, i == 2 ? st.pitch_px * 2 : st.pitch_bytes, i == 2 ? 16 : st.bpp) < 0)
            break;
        pm2_set_clip(0, 0, st.width, st.height);
        pm2_fill(0, 0, st.width, st.height, i < 2 ? 0u : st.stencil_bits ? 0x7FFFu : 0xFFFFu);
    }
    if (window_2d() < 0 || pm2_sync(SYNC_US) != 0) {
        rg_set_error(RG_COLD_STR("the engine not idle after the clear"));
        return -1;
    }
    (void)pm2_error_flags(1);
    st.active = 1;
    out->width = st.width;
    out->height = st.height;
    out->pitch_px = st.pitch_px;
    out->double_buffer = st.double_buffer;
    out->depth_bits = st.depth_bits;
    out->stencil_bits = st.stencil_bits;
    out->color_bits = st.bpp;
    out->vsync = 0;                             /* (shown by copies, not by the display) */
    out->mem_start = st.heap_off;
    out->mem_end = st.heap_end;
    out->vram_bytes = pm2.vram_bytes;
    return 0;
}

/* The lock came back after someone else had the engine (the lock's resync, rg_gpu_slow's): above */
static RG_COLD void renew(void)
{
    if (!st.active)
        return;
    w.renews++;
    w.skip = w.lost = 1;
    w.twod = 0;
    pm2_fifo_forget();
    if (!idle_within(IDLE_US)) {                /* (GLOS's settle left it stuck: no more writes, the back end's stop) */
        pm2_dead = 1;
        RG_ERR(RG_COLD_STR("DGL-PM2 the GPU lock back, the engine busy"));
        return;
    }
    pm2_dead = 0;
    out_words(RG_COLD_STR("the GPU lock's return"));
    pm2.fifo_idle = pm2_rd(PM2_R0_IN_FIFO_SPACE);
    (void)window_2d();
    if (pm2_3d_is_on())
        (void)pm2_3d_begin();                   /* (tri.c's state whole: the back end's own again at its sync hook) */
    RG_INFO(RG_COLD_STR("DGL-PM2 the GPU lock back: the state again (%u)"), w.renews);
}

RG_COLD int rg_pm2_glwin_blocks_lost(void)
{
    const int r = w.presenting && w.lost;
    w.lost = 0;
    return r;
}

/* ---- The window hooks ----------------------------------------------------------------------------------------- */

/* src's (x, y, w, h) to the screen dst at (dx, dy): the screen's 2D state once a present (the units 2D leaves alone
   off: the 3D state's depth test, dither, blend, scissor and masks would touch the copy), then engine2d.c's copy. */
static RG_COLD int win_present_copy(const rg_surface *src, const rg_screen *dst, int x, int y, int ww, int h, int dx,
                                    int dy)
{
    const int b = src->bpp / 8;
    uint32_t pp;
    if (!st.active || pm2_dead)
        return RG_PRESENT_ESTATE;
    if (rg_present_format(src, dst) != 0)
        return RG_PRESENT_EFORMAT;
    if (!screen_ok(dst, b) || (src->off & 7u) || src->off % (uint32_t)b || src->pitch_bytes % b)
        return RG_PRESENT_EALIGN;
    if (!rg_present_trim(src, dst, &x, &y, &ww, &h, &dx, &dy))
        return 0;
    enter();
    if (!w.twod) {
        (void)pm2_width_pp((unsigned)(dst->pitch_bytes / b), &pp);
        pm2_engine_state(pp, (int)dst->bpp);
        w.twod = 1;
        if (pm2_set_target(dst->off, dst->pitch_bytes, (int)dst->bpp) < 0)
            return RG_PRESENT_ESTATE;
    }
    pm2_set_clip(dx, dy, dx + ww, dy + h);
    return pm2_copy_from(src->off, src->pitch_bytes, x, y, dx, dy, ww, h) == 0 ? 0 : RG_PRESENT_EALIGN;
}

/* The 3D state put back after the copies (or the window's 2D before the back end's first), then the Sync */
static RG_COLD int win_present_fence(void)
{
    enter();
    if (w.twod) {
        w.twod = 0;
        if (pm2_3d_is_on())
            (void)pm2_3d_begin();
        else
            (void)window_2d();
    }
    return pm2_sync(RG_PRESENT_FENCE_US) == 0 ? 0 : -1;
}

/* ---- The window's table --------------------------------------------------------------------------------------- */

const rg_win_hooks rg_pm2_win MGA_COLD_DATA = {
    .resync = renew,
    .present_copy = win_present_copy,
    .present_fence = win_present_fence,
    .window_dev = &rg_pm2_win_device,
};

static const rg_glwin_dev pm2_glwin MGA_COLD_DATA = {
    .dev = &rg_pm2_win_device,
    .chip = chip,
    .layout = layout,
    .attach = attach,
    .resync_owned = renew,
};

static RG_COLD int w_window_ok(void)
{
    int bpp, r;
    if (w.presenting)
        return 1;
    if (found() < 0) {                          /* (no Permedia 2: silent; no way to tell while GPUWIN is offered: said) */
        if (w.list_err && !w.said && (rg_glos_caps() & GLOS_MACHINE_GPUWIN))
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN GLOS's PCI list refused (%d): no Permedia 2 window"), w.list_err);
        w.said = 1;
        return 0;
    }
    if (!wanted()) {
        if (!w.said && (rg_glos_caps() & GLOS_MACHINE_DESKTOP))
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN DGL_GLWIN=%s: the software window"), getenv(RG_COLD_STR("DGL_GLWIN")));
        w.said = 1;
        return 0;
    }
    r = rg_glwin_preflight(&pm2_glwin, &bpp);
    if (r == 0)
        return 1;
    if (r == RG_GLWIN_SOFT && !w.said && (rg_glos_caps() & GLOS_MACHINE_DESKTOP))
        rg_glwin_refused(RG_COLD_STR("the software window"));
    w.said = 1;
    return 0;
}

/* The sizes that fit the desktop's work area (whether the card's memory holds them is the open's to say) */
static RG_COLD int w_window_modes(rg_mode *out, int max)
{
    static const short sizes[][2] MGA_COLD_DATA = { { 320, 200 }, { 320, 240 }, { 400, 300 }, { 512, 384 },
                                                    { 640, 400 }, { 640, 480 }, { 800, 600 }, { 1024, 768 } };
    unsigned i;
    int n = 0, bpp;
    if (!w_window_ok() || rg_glwin_preflight(&pm2_glwin, &bpp) != 0)
        return 0;
    for (i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        rg_mode d;
        if (!rg_glos_fits(sizes[i][0], sizes[i][1]))
            continue;
        memset(&d, 0, sizeof d);
        d.width = d.display_width = sizes[i][0];
        d.height = d.display_height = sizes[i][1];
        d.color_bits = bpp;
        d.pitch_px = pitch_for(sizes[i][0]);
        d.can_double_buffer = 1;
        d.max_depth_bits = 16;
        if (out && n < max)
            out[n] = d;
        n++;
    }
    return n;
}

static RG_COLD int w_sync(void)
{
    enter();
    if (pm2_sync(SYNC_US) != 0) {
        w.timeouts++;
        return -1;
    }
    if (w.on_sync)
        w.on_sync();                            /* (DOS-GL's: the back end's hook, which reads blocks_lost) */
    return 0;
}

/* Quiet (GLOS may take the engine without waiting) only with nothing written since the last Sync came back, or the
   engine read idle */
static RG_COLD void quiet_if_idle(void)
{
    if (!pm2_dead && (pm2_quiet || pm2_idle()))
        RG_GPU_QUIET();
}

static RG_COLD int w_open_glos(const rg_open *o, rg_opened *out)
{
    rg_open o2 = *o;
    int r, bpp;
    w.one = 0;
    if (o->double_buffer && rg_glwin_preflight(&pm2_glwin, &bpp) == 0 && !double_fits(o, bpp))
        o2.double_buffer = 0, w.one = 1;
    r = rg_glwin_open(&pm2_glwin, &o2, out);
    if (r == 0) {
        w.presenting = 1;
        enter();                         /* (a take inside the first present's END: renewed before the back
                                                   end's state goes out; nothing of it to drop yet) */
        w.skip = w.lost = 0;
        if (w.one)
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN %dx%dx%d: memory short, one colour block (GL_FRONT is GL_BACK)"),
                    o->width, o->height, st.bpp);
        quiet_if_idle();
        return 0;
    }
    if (r != RG_GLWIN_SOFT)
        return r;
    /* (a refusal only the open finds, the blocks' memory or the engine's state: DOS-GL picked this device's window
       before it; the next dglInit gets the software window, as the Radeon's) */
    rg_glwin_refused(RG_COLD_STR("none (the next open takes the software window)"));
    rg_set_error(RG_COLD_STR("pm2 window: %s"), rg_glwin_why());
    return -1;
}

static RG_COLD void w_close(void)
{
    if (st.active) {
        RG_ERR(RG_COLD_STR("DGL-PM2 window: renews %u dropped %u timeouts %u blocks %d"), w.renews, w.skipped,
               w.timeouts, 2 - w.one);
        st.active = 0;                          /* (glwin.c's close: the engine idle by its fence, then the blocks) */
    }
    w.presenting = 0;
    rg_glwin_close(1);
}

static RG_COLD int w_surface(int which, rg_surface *s)
{
    if (!st.active)
        return -1;
    s->off = rg_pm2_color_off(which == RG_SURF_FRONT);
    s->pitch_bytes = st.pitch_bytes;
    s->bpp = st.bpp;
    s->width = st.width;
    s->height = st.height;
    return 0;
}

/* The finished buffer presented (the back one; single-buffered the front), the two exchanged, the lock looked at as
   END returns (a take inside END renewed before the next frame's first write: nothing was drawn across it), the back
   end told of any take before the next frame (the sync hook), then quiet. After a take since the frame began nothing
   is presented: its pixels are undefined (GLOS copies no block). */
static RG_COLD int w_swap(int vsync)
{
    rg_surface s;
    int r = RG_SWAP_TARGET;
    (void)vsync;
    if (!st.active)
        return 0;
    enter();
    if (w.skip) {
        w.skipped++;
        r = RG_SWAP_ENGINE;
    } else if (w_surface(st.double_buffer ? RG_SURF_BACK : RG_SURF_FRONT, &s) == 0) {
        if (rg_glwin_present(&s) && st.double_buffer)  /* (not presented: the same back again, glwin.h) */
            st.front_is_a = !st.front_is_a;
        enter();
    }
    w.skip = 0;
    if (w.lost) {
        (void)w_sync();                         /* (the back end's state and textures again, before the next frame) */
        (void)pm2_sync(SYNC_US);
        r = RG_SWAP_ENGINE;
    }
    quiet_if_idle();
    return r;
}

static RG_COLD int w_present_front(void) { return 0; }
static RG_COLD void w_draw_buffer(int front) { st.draw_front = front; }

static RG_COLD int w_idle(void)
{
    enter();
    return pm2_dead || pm2_idle();
}

/* 3dlabs.c's read_px at 16 and 32 bits, through GLOS's view of the blocks (glwin.c's rg_glwin_read) */
static RG_COLD int w_read(int front, int x, int y, int ww, int h, uint8_t *rgba, int stride)
{
    rg_surface s;
    if (w_surface(front ? RG_SURF_FRONT : RG_SURF_BACK, &s) != 0)
        return -1;
    (void)w_sync();                             /* (not quiet while the CPU reads the blocks) */
    rg_glwin_read(pm2.fb, &s, x, y, ww, h, rgba, stride, w.yield);
    return 0;
}

static RG_COLD int w_probe(void) { return w.presenting ? 0 : -1; }

static RG_COLD void w_caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = pm2.vram_bytes;
    c->max_color_bits = st.active ? st.bpp : 32;
    c->windows = 1;
}

static RG_COLD int w_open(const rg_open *o, rg_opened *out)
{
    (void)o, (void)out;
    rg_set_error(RG_COLD_STR("windows only"));
    return -1;
}

static RG_COLD void w_info(rg_info *i)
{
    memset(i, 0, sizeof *i);
    i->chip_name = RG_COLD_STR("Permedia 2");
    i->device_id = pm2.device_id;
    i->revision = pm2.revision;
    i->vram_bytes = pm2.vram_bytes;
    i->fb_phys = pm2.fb_phys;
    i->mmio_phys = pm2.r0_phys;
    i->fifo_depth = 256;
    i->display_width = i->picture_width = st.active ? st.width : 0;
    i->display_height = i->picture_height = st.active ? st.height : 0;
    i->fit = st.active ? RG_COLD_STR("window") : NULL;
}

static RG_COLD void w_stats(rg_stats *s)
{
    rg_glwin_stats g;
    memset(s, 0, sizeof *s);
    s->timeouts = w.timeouts + (pm2_dead ? 1u : 0u);
    rg_glwin_get_stats(&g);
    s->present_us = (uint32_t)g.us_total;      /* (the presents' time: DGL_STATS's present_ms) */
}

static RG_COLD void w_crash(void)
{
    if (st.active && pm2.r0)
        RG_ERR(RG_COLD_STR("DGL-PM2 window: InFIFOSpace %lu FIFODiscon %08lx DMACount %08lx dead %d"),
               (unsigned long)pm2_rd(PM2_R0_IN_FIFO_SPACE), (unsigned long)pm2_rd(PM2_R0_FIFO_DISCON),
               (unsigned long)pm2_rd(PM2_R0_DMA_COUNT), pm2_dead);
}

const rg_device rg_pm2_win_device MGA_COLD_DATA = {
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
    .clip = pm2_set_clip,                       /* (the clip's numbers alone: no engine touched) */
    .idle = w_idle,
    .sync = w_sync,
    .read = w_read,
    .info = w_info,
    .stats = w_stats,
    .crash = w_crash,
    .win = &rg_pm2_win,
};

#else   /* no GLOS here (the rig, the host, Glide's host replay), GLOS's header before 2.28, or Open Watcom */

static RG_COLD int w_window_ok(void) { return 0; }
static RG_COLD int w_window_modes(rg_mode *out, int max) { (void)out, (void)max; return 0; }
static RG_COLD int w_open_glos(const rg_open *o, rg_opened *out) { (void)o, (void)out; return 1; }
static RG_COLD void w_close(void) { }
RG_COLD int rg_pm2_glwin_blocks_lost(void) { return 0; }

const rg_device rg_pm2_win_device MGA_COLD_DATA = {
    .name = name_,
    .window_ok = w_window_ok,
    .window_modes = w_window_modes,
    .open_glos = w_open_glos,
    .close = w_close,
};

const rg_win_hooks rg_pm2_win MGA_COLD_DATA = { .window_dev = &rg_pm2_win_device };

#endif
