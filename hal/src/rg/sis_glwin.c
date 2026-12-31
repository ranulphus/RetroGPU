/* sis_glwin.c - the SiS 6326's GLOS window, presented by the program itself (the windowed-GL plan, W5:
 * docs/glwin-w5.md; rg/glwin.h; GLOS's docs/v1/glwin-api.md), on radeon_glwin.c's model (W2) and the Matrox window's
 * register writes under GLOS's lock (no command ring on this card).
 *
 * rg/sis.c's full-screen table can't be a window's (its probe maps the card, its open sets a VBE mode, its swap moves
 * the display start), so the window has a table of its own, rg_sis_win_device, which rg_window_device hands out in the
 * full-screen table's place (rg_sis_win's window_dev). Its drawing is the same layer's on the same context
 * (rg_sis6326: the back end reads its offsets and pitch from it), in blocks GLOS lends:
 * - the pre-flight (window_ok): a 6326 in GLOS's own list of PCI functions (SYS STAT's GLOS_STAT_PCI: an app reaches
 *   no port), before any claim, so another card's desktop is never claimed by this device's DRAW_GPU; the desktop 16
 *   bits (GLOS_DRAW_SCREEN, any program may ask: the 3D engine draws 16-bit pixels only, so a 32-bit desktop gets the
 *   software window, said in a DGL-WARN line, no claim made); then glwin.c's (VERSION, CORE_INIT, DRAW_GPU asking for
 *   the present path); the chip from DRAW_GPU's answer: the 6326 found, 565, the engine the program's (OWNED: GLOS's
 *   sis module down for the claim's life; its attach refuses the 3D engine on), BAR 1's 64 KB of registers, 4 MB of
 *   memory at least, the screen's pitch a multiple of 8 bytes up to 4088 and all of it below 3E0000h (the layer's
 *   area above); the layer's chip set from it with no register touched (its PCI location one where nothing answers:
 *   no PCI cycle in a window), its memory GLOS's measure (8 MB on the P3's card: SR0C, rg/vramres.c);
 * - the blocks (glwin.c): rows of 16 pixels (32 bytes: the 2D engine's 8-byte rule, the full-screen 1600-byte rows'
 *   granularity), front, back and Z16 (15 bits) at that pitch below 3E0000h (rg_glwin_layout's screen_end: GLOS's
 *   GLOS_VRAM_OP_SCREEN, API 2.44; the display, the 2D engine and the 3D engine's colour and Z writes wrap at 4 MB),
 *   the texture heap anywhere (op 0: the 3D engine's texture reads reach all 8 MB, the CPU writes them through GLOS's
 *   view);
 * - the attach, under the lock: the register window decoding (82AA/82A8 not ffff: GLOS turns SR0B D[6:5] and SR27 D6
 *   on for the claim, as the sis module's attach does: an app reaches no sequencer port), the engine idle within
 *   100 ms, 8284 D31 cleared (sis_ece_flush, as sis.c's open), the buffers cleared (colour black, Z at its farthest);
 *   no mode set, display start, cursor or DAC. The back end's install starts the 3D engine's state (sis_3d_begin: its
 *   SR39 write is an app's port write, dropped by GLOS, which turns the 3D engine on for the claim itself);
 * - the swap: the engine drained and 8284 D31 cleared, the finished buffer presented (glwin.c: BEGIN, the 2D engine's
 *   copies into the screen through the visible rectangles, the fence, END), the buffers exchanged, quiet only with
 *   both engines idle. No flip, no retrace;
 * - the lock moving (`lost`: GLOS took the engine at the present for a session, a mode set, a machine, and settled
 *   it): nothing of the engine's to start again (no ring; every 2D command writes all its registers; the 3D state is
 *   sent again when DOS-GL's on_lost marks it), a stop the settle cleared forgotten, 8284 D31 cleared; the blocks'
 *   contents undefined (GLOS copies none), so the next swap presents nothing and DOS-GL's window back end
 *   (dgl_sis_win_backend) has its textures loaded again (rg_sis_glwin_on_renew's hook);
 * - the close: the engine idle, glwin.c's close (the blocks, the window, the lock), the layer's chip emptied. No text
 *   mode.
 * The lock is looked at (RG_GPU_ENTER) by every entry of this table that touches the engine, and by DOS-GL's drain;
 * the back end's hot code has none (docs/glwin-w2.md, "Rejected"): GLOS takes a SiS claimant's engine only in its
 * present (docs/glwin-w5.md).
 *
 * Cold (RG_COLD, its strings RG_COLD_STR, its tables MGA_COLD_DATA, its state one pointer at .data's end; built for size):
 * adding it moved no drawing code. */
#include "rg/glwin.h"
#include "rg/sis_dev.h"
#include "sis/sis6326.h"
#include "sis/regs_sis6326.h"
#include "mga/sys.h"
#include <stdlib.h>
#include <string.h>

#define st rg_sis6326

static const char name_[] MGA_COLD_DATA = "sis";        /* (a literal would be in DJGPP's .text) */

#if defined(RG_GLOS_CALLS) && defined(GLOS_DRAW_PRESENT_BEGIN) && defined(GLOS_STAT_PCI) && !defined(__WATCOMC__)

#define IDLE_US   100000u               /* the engine idle at the attach within this, or no window */
#define SYNC_US   500000u               /* (the full-screen device's) */
#define PITCH_MAX 4088u                 /* the 2D engine's pitch registers: 12 bits, a multiple of 8 */
#define COORD_MAX 4096u
#define ROW_PX    16u
#define SURF_END  RG_SIS_SURFACE_END    /* 3E0000h: the layer's staging, the Turbo Queue's place, the cursor above */

/* The window's state, allocated at the first window_ok; its one pointer at .data's very end under DJGPP (its
   *(.gnu.linkonce.d*), after the EH frame: rg/softwhy.c's way), where it moves no other object's data */
struct sw {
    int found;                          /* found() at the first window_ok: 1 a 6326 in GLOS's list, -1 none */
    int presenting;                     /* a window open */
    int said;                           /* the software window's DGL-WARN line given */
    int skip;                           /* a renew since the last swap: the next swap presents nothing */
    unsigned skipped, renews, timeouts;
    void (*on_sync)(void), (*yield)(void);      /* rg_open's (DOS-GL's: retired texture blocks back to the heap; its
                                                   wait hook in long CPU work) */
    void (*on_renew)(void);             /* DOS-GL's (rg_sis_glwin_on_renew): its textures loaded again */
};
#if defined(__DJGPP__) && !defined(DGL_RIG)
static struct sw *w_ __attribute__((section(".gnu.linkonce.d.rg_sis_glwin")));
#else
static struct sw *w_;
#endif
#define W (*w_)

static const char soft_[] MGA_COLD_DATA = "the software window";

/* The lock taken back if someone else had the engine (RG_GPU_ENTER, out of line: the device's every look) */
static RG_COLD void enter(void) { RG_GPU_ENTER(); }

static RG_COLD int wanted(void)         /* (DGL_GLWIN unset or "present": the present path; else the software window) */
{
    const char *e = getenv(RG_COLD_STR("DGL_GLWIN"));
    return !e || !*e || !strcmp(e, RG_COLD_STR("present"));
}

/* A 6326 (a VGA controller) in GLOS's list of PCI functions (glwin.c's rg_glwin_pci_find: no port touched, an app
   reaching none): 1, or -1 (none, or no list: softwhy.c's line names the card then). Looked for once. */
static RG_COLD int sis_match(const rg_glwin_pci *p)
{
    return p->vendor == SIS6326_PCI_VENDOR && p->device == SIS6326_PCI_DEVICE && !p->subclass;
}

static RG_COLD int found(void)
{
    rg_glwin_pci p;
    int err;
    if (!W.found)
        W.found = rg_glwin_pci_find(sis_match, &p, &err) == 0 ? 1 : -1;
    return W.found;
}

/* The engine idle twice running within us microseconds by the clock and within twice as many register reads (the
   attaches' rule); 1, or 0. Never sis_dead: a fence or a look, not the layer's wait. */
static RG_COLD int idle_within(uint32_t us)
{
    const uint32_t t0 = sys_time_us();
    uint32_t n = 0;
    for (;;) {
        if (!sis_busy_now() && !sis_busy_now())
            return 1;
        if (++n >= 2u * us || (!(n & 63u) && sys_time_us() - t0 >= us))
            return 0;
    }
}

/* The screen as the 2D engine reaches it: rows of a multiple of 8 bytes up to 4088, within 4096 x 4096, every byte
   below 3E0000h */
static RG_COLD int screen_ok(const rg_screen *s)
{
    return !(s->pitch_bytes & 7) && (uint32_t)s->pitch_bytes <= PITCH_MAX && s->pitch_bytes >= 2 * s->width &&
           (uint32_t)s->height <= COORD_MAX && s->off < SURF_END &&
           (uint32_t)s->pitch_bytes * (uint32_t)s->height <= SURF_END - s->off;
}

/* DRAW_GPU's answer the window's: the 6326 found, 16 bits, the engine the program's (OWNED: GLOS's sis module down for
   the claim; its attach refuses the 3D engine on), BAR 1's 64 KB, 4 MB at least, a screen the 2D engine reaches; the
   layer's chip from it, no register touched (its PCI location one where nothing answers: no PCI cycle in a window) */
static RG_COLD int chip(const rg_glwin_gpu *g, int bpp)
{
    if (g->vendor != SIS6326_PCI_VENDOR || g->device != SIS6326_PCI_DEVICE || W.found <= 0 || bpp != 16 || !g->owned ||
        !g->regs || g->regs_bytes < SIS6326_MMIO_BYTES || g->vram < SIS6326_LOW_BYTES || !screen_ok(&g->scr)) {
        rg_set_error(RG_COLD_STR("DRAW_GPU's %04x:%04x, %d bits, owned %d, rows of %d: not the SiS 6326's window "
                                 "(sis_glwin.c's chip)"), g->vendor, g->device, bpp, g->owned, g->scr.pitch_bytes);
        return -1;
    }
    memset(&sis, 0, sizeof sis);
    sis.bus = 0xFF, sis.dev = 31;
    sis.device_id = (uint16_t)g->device;
    sis.revision = (uint8_t)g->revision;
    sis.fb_phys = g->fb_phys;
    sis.mmio_phys = g->regs_phys;
    sis.vram_bytes = sis.fb_bytes = g->vram;    /* (GLOS's view: the program's blocks at their offsets from base) */
    sis.fb = g->base;
    sis.mmio = g->regs;
    sis.mode_bpp = 16;                          /* (GLOS's mode: the 2D engine takes its depth from it) */
    sis.mode_pitch = g->scr.pitch_bytes;
    sis_dead = sis_ece_pending = 0;
    sis_2d_quirks = 0, sis_mono_pad = 8;        /* (the layer's defaults: a probe may have changed them) */
    return 0;
}

/* Rows of 16 pixels (32 bytes), Z16 at that pitch, a texture heap of 512 KB at least, 4 MB at most (DGL_TEXHEAP_KB:
   heap_kb), the colour and depth blocks below 3E0000h */
static RG_COLD int layout(const rg_open *o, int bpp, rg_glwin_layout *l)
{
    const uint32_t px = ((uint32_t)o->width + ROW_PX - 1u) & ~(ROW_PX - 1u), kb = o->heap_kb ? o->heap_kb : 4096u;
    (void)bpp;
    if (2u * px > PITCH_MAX || (uint32_t)o->height > COORD_MAX) {
        rg_set_error(RG_COLD_STR("no %dx%d window on the SiS 6326"), o->width, o->height);
        return -1;
    }
    l->pitch_px = (int)px;
    l->depth_bytes = o->depth_bits ? 2 : 0;
    l->heap_most = kb * 1024u;
    l->heap_least = l->heap_most < (512u << 10) ? l->heap_most : 512u << 10;
    l->screen_end = SURF_END;
    return 0;
}

/* Under the lock: the register window decoding (GLOS turns SR0B D[6:5] and SR27 D6 on for the claim) and the engine
   idle within 100 ms; 8284 D31 cleared; the context in the blocks; colour black, Z at its farthest */
static RG_COLD int attach(const rg_glwin_blocks *b, const rg_open *o, rg_opened *out)
{
    uint32_t off;
    int i;
    enter();
    if ((sis_rd16(SIS_2D_CMD) == 0xFFFF && sis_rd16(SIS_2D_QSTATUS) == 0xFFFF) || !idle_within(IDLE_US))
        goto not_ready;
    memset(&st, 0, sizeof st);
    st.width = b->width;
    st.height = b->height;
    st.bpp = 16;
    st.pitch_bytes = b->pitch_px * 2;
    st.double_buffer = o->double_buffer != 0;
    st.depth_bits = o->depth_bits ? SIS_3D_DEPTH_BITS : 0;     /* (Z16 holding 15 bits, as full screen) */
    st.front_off = b->front_off;
    st.back_off = b->back_off;
    st.z_off = st.depth_bits ? b->z_off : 0;
    st.heap_off = b->heap_off;
    st.heap_end = b->heap_end;
    st.upper = b->heap_end > SIS6326_LOW_BYTES;
    st.front_is_a = 1;
    W.on_sync = o->on_sync, W.yield = o->yield;
    W.skip = 0;
    (void)sis_ece_flush();                      /* (8284 D31 an earlier program's 3D drawing left: sis.c's open) */
    for (i = 0; i < 3; i++) {
        if (!(off = i == 0 ? st.front_off : i == 1 ? (st.double_buffer ? st.back_off : 0u) : st.z_off) && i)
            continue;
        sis_set_target(off, st.pitch_bytes, 16);
        sis_set_clip(0, 0, st.width, st.height);
        sis_fill(0, 0, st.width, st.height, i == 2 ? SIS_3D_Z_FAR : 0u);
    }
    if (sis_sync(SYNC_US) != 0) {
not_ready:
        rg_set_error(RG_COLD_STR("the engine not ready (82AA %04x)"), (unsigned)sis_rd16(SIS_2D_CMD));
        return -1;
    }
    st.active = 1;
    out->width = st.width;
    out->height = st.height;
    out->pitch_px = b->pitch_px;
    out->double_buffer = st.double_buffer;
    out->depth_bits = st.depth_bits;
    out->color_bits = 16;
    out->mem_start = st.heap_off;
    out->mem_end = st.heap_end;
    out->vram_bytes = sis.vram_bytes;
    return 0;
}

/* The lock came back after GLOS had the engine (the window's resync, rg_gpu_slow's): the file's head. */
static RG_COLD void renew(void)
{
    if (!st.active)
        return;
    W.renews++;
    W.skip = 1;
    if (sis_dead && idle_within(IDLE_US))
        sis_dead = 0;                           /* (a stop GLOS's settle cleared: drawing again) */
    sis_ece_pending = 0;
    (void)sis_ece_flush();
    if (W.on_renew)
        W.on_renew();                           /* (DOS-GL's textures given up: the blocks undefined from the take) */
}

RG_COLD void rg_sis_glwin_on_renew(void (*fn)(void))
{
    if (w_)
        W.on_renew = fn;
}

/* src's (x, y, w, h) into the screen at (dx, dy) by the 2D engine (sis_copy_from: two surfaces, left to right and top
   down, each command after the engine reads idle), clipped to the rectangle: 565 to 565, a screen the engine reaches
   (src is the window's own buffer, which layout made so) */
static RG_COLD int present_copy(const rg_surface *src, const rg_screen *dst, int x, int y, int ww, int h, int dx,
                                int dy)
{
    if (!st.active || sis_dead)
        return RG_PRESENT_ESTATE;
    if (rg_present_format(src, dst) != 0)
        return RG_PRESENT_EFORMAT;
    if (!screen_ok(dst))
        return RG_PRESENT_EALIGN;
    if (!rg_present_trim(src, dst, &x, &y, &ww, &h, &dx, &dy))
        return 0;
    enter();
    sis_set_target(dst->off, dst->pitch_bytes, 16);
    sis_set_clip(dx, dy, dx + ww, dy + h);
    sis_copy_from(src->off, src->pitch_bytes, x, y, dx, dy, ww, h);
    return 0;
}

/* The copies done: both engines idle within RG_PRESENT_FENCE_US (a look, not the layer's wait: no stop) */
static RG_COLD int present_fence(void)
{
    enter();
    return !sis_dead && idle_within(RG_PRESENT_FENCE_US) ? 0 : -1;
}

const rg_win_hooks rg_sis_win MGA_COLD_DATA = {
    .resync = renew,
    .present_copy = present_copy,
    .present_fence = present_fence,
    .window_dev = &rg_sis_win_device,
};

static const rg_glwin_dev sis_glwin MGA_COLD_DATA = {
    .dev = &rg_sis_win_device,
    .chip = chip,
    .layout = layout,
    .attach = attach,
    .resync_owned = renew,
};

/* ---- The window's table ------------------------------------------------------------------------------------- */

/* The present path if GLOS gives it (glwin.c's pre-flight), after a 6326 found in GLOS's PCI list (no claim of another
   card's desktop), a 16-bit desktop (GLOS_DRAW_SCREEN, any program: no claim for a 32-bit one, said once) and DGL_GLWIN
   not asking for the software window */
static RG_COLD int w_window_ok(void)
{
    struct glos_screen s;
    int r, bpp;
    if (!w_ && !(w_ = calloc(1, sizeof *w_)))
        return 0;
    if (W.presenting)
        return 1;
    if (found() < 0)
        return 0;
    memset(&s, 0, sizeof s);
    s.size = sizeof s;
    if (rg_glos_call(GLOS_DRAW_SCREEN, &s) != 0)
        s.format.bpp = 16;                      /* (GLOS doesn't say: DRAW_GPU will) */
    r = RG_GLWIN_SOFT;
    if (wanted() && s.format.bpp == 16 && (r = rg_glwin_preflight(&sis_glwin, &bpp)) == 0)
        return 1;
    if (r == RG_GLWIN_SOFT && !W.said && (rg_glos_caps() & GLOS_MACHINE_DESKTOP)) {
        if (wanted() && s.format.bpp == 16)
            rg_glwin_refused(soft_);
        else                                    /* (DGL_GLWIN asking for another window; a 32-bit desktop) */
            RG_WARN(RG_COLD_STR("DGL-WARN GLWIN the SiS 6326 draws 3D at 16 bits only, the desktop is %u (DGL_GLWIN "
                                "%s): %s"), s.format.bpp, wanted() ? RG_COLD_STR("unset") : RG_COLD_STR("set"), soft_);
    }
    W.said = 1;
    return 0;
}

static RG_COLD int w_window_modes(rg_mode *out, int max)
{
    static const short sizes[][2] MGA_COLD_DATA = { { 320, 200 }, { 320, 240 }, { 400, 300 }, { 512, 384 },
                                                    { 640, 400 }, { 640, 480 }, { 800, 600 }, { 1024, 768 } };
    unsigned i;
    int n = 0;
    if (!w_window_ok())
        return 0;
    for (i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        rg_mode d;
        if (!rg_glos_fits(sizes[i][0], sizes[i][1]))
            continue;
        memset(&d, 0, sizeof d);
        d.width = d.display_width = sizes[i][0];
        d.height = d.display_height = sizes[i][1];
        d.color_bits = 16;
        d.pitch_px = (int)(((unsigned)sizes[i][0] + ROW_PX - 1u) & ~(ROW_PX - 1u));
        d.can_double_buffer = 1;
        d.max_depth_bits = SIS_3D_DEPTH_BITS;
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
    const int r = rg_glwin_open(&sis_glwin, o, out);
    if (r == 0) {
        W.presenting = 1;
        after_end();                            /* (the open's first present's END: a take there resynchronised first) */
        quiet_if_idle();
        return 0;
    }
    if (r != RG_GLWIN_SOFT)
        return r;                               /* (-1: the pre-flight's claim and chip kept for the next open) */
    memset(&sis, 0, sizeof sis);                /* (the card given back: nothing of GLOS's mappings kept) */
    /* (a refusal only the open finds, the blocks' VRAM or the engine's state: the next dglInit gets the software
       window, as the Radeon's) */
    rg_glwin_refused(soft_);
    return -1;
}

static RG_COLD void w_close(void)
{
    if (!w_)
        return;
    if (st.active) {
        RG_ERR(RG_COLD_STR("DGL-SIS6326 window: %u renews, %u frames dropped, %u timeouts"), W.renews, W.skipped,
               W.timeouts);
        if (rg_lock.on && *rg_lock.held && *rg_lock.lost == rg_lock.seen)
            (void)idle_within(SYNC_US);         /* (the engine done before its blocks go) */
        st.active = 0;
    }
    W.presenting = 0;
    rg_glwin_close(1);
    memset(&sis, 0, sizeof sis);                /* (GLOS's mappings gone: the layer touches nothing more) */
}

/* The full-screen table's own on the same context (sis.c's surface: rg_sis6326's buffers) */
static RG_COLD int w_surface(int which, rg_surface *s) { return rg_sis6326_device.surface(which, s); }

/* Quiet (GLOS's share->quiet) only with both engines idle; else left 0 */
static RG_COLD void quiet_if_idle(void)
{
    if (!sis_dead && !sis_busy_now() && !sis_busy_now())
        RG_GPU_QUIET();
}

/* After a present's END, GLOS's safe point (it takes a SiS claimant's engine there, giving it back before END
   returns): the lock looked at at once, so such a take is resynchronised before the next frame draws, and since
   nothing was drawn across it the next frame is presented */
static RG_COLD void after_end(void)
{
    const unsigned r = W.renews;
    enter();
    if (W.renews != r)
        W.skip = 0;
}

/* The finished buffer presented (the back one; single-buffered the front), then the two exchanged, then quiet. After a
   renew nothing presented: the frame drawn across the take is dropped (the blocks undefined from it), the next shown. */
static RG_COLD int w_swap(int vsync)
{
    rg_surface s;
    (void)vsync;
    if (w_surface(st.double_buffer ? RG_SURF_BACK : RG_SURF_FRONT, &s) != 0)
        return 0;
    enter();                                    /* (a renew here is this swap's: before anything is presented) */
    if (W.skip) {
        W.skip = 0;
        W.skipped++;
    } else {
        if (sis_sync(SYNC_US) == 0)             /* (the frame drawn; 8284 D31 its 3D drawing left cleared before the */
            (void)sis_ece_flush();              /* 2D copies, as the back end's clears do) */
        if (rg_glwin_present(&s) && st.double_buffer)  /* (not presented: the same back again, glwin.h) */
            st.front_is_a = !st.front_is_a;
        after_end();
    }
    quiet_if_idle();
    return RG_SWAP_TARGET;
}

static RG_COLD void w_draw_buffer(int front) { st.draw_front = front; }
static RG_COLD void w_nothing(void) { }

static RG_COLD int w_idle(void)
{
    enter();
    return sis_dead || sis_idle();
}

static RG_COLD int w_sync(void)
{
    enter();
    if (sis_sync(SYNC_US) != 0) {
        W.timeouts++;
        return -1;
    }
    if (W.on_sync)
        W.on_sync();
    return 0;
}

/* The buffer's pixels as RGBA8 through GLOS's view (glwin.c's rg_glwin_read) */
static RG_COLD int w_read(int front, int x, int y, int ww, int h, uint8_t *rgba, int stride)
{
    rg_surface s;
    if (w_surface(front ? RG_SURF_FRONT : RG_SURF_BACK, &s) != 0)
        return -1;
    (void)w_sync();                             /* (not quiet while the CPU reads the blocks) */
    rg_glwin_read(sis.fb, &s, x, y, ww, h, rgba, stride, W.yield);
    return 0;
}

static RG_COLD int w_probe(void) { return w_ && W.presenting ? 0 : -1; }

static RG_COLD void w_caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = sis.vram_bytes;
    c->max_color_bits = 16;
    c->windows = 1;
}

static RG_COLD int w_open(const rg_open *o, rg_opened *out)
{
    (void)o, (void)out;
    return -1;                                  /* (windows only: rg_window_device's table, never rg_choose's) */
}
static RG_COLD int w_zero(void) { return 0; }   /* (present_front: no scaled modes) */

static RG_COLD void w_info(rg_info *i)
{
    memset(i, 0, sizeof *i);
    i->chip_name = RG_COLD_STR("SiS 6326");
    i->device_id = sis.device_id;
    i->vram_bytes = sis.vram_bytes;
    i->display_width = i->picture_width = st.width;
    i->display_height = i->picture_height = st.height;
    i->fit = RG_COLD_STR("window");
}

static RG_COLD void w_stats(rg_stats *s)
{
    rg_glwin_stats g;
    memset(s, 0, sizeof *s);
    s->timeouts = W.timeouts + (unsigned)sis_dead;
    rg_glwin_get_stats(&g);
    s->present_us = (uint32_t)g.us_total;      /* (the presents' time: DGL_STATS's present_ms) */
}

/* (no 2D hooks: DOS-GL draws through its back end and presents through win, nothing calls them on a window; no crash
   lines of its own: the back end says a stopped engine) */
const rg_device rg_sis_win_device MGA_COLD_DATA = {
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
    .present_front = w_zero,
    .draw_buffer = w_draw_buffer,
    .surface = w_surface,
    .idle = w_idle,
    .sync = w_sync,
    .read = w_read,
    .info = w_info,
    .stats = w_stats,
    .crash = w_nothing,
    .win = &rg_sis_win,
};

#else   /* no GLOS here (the rig, the host), GLOS's header before 2.33, or Glide's Open Watcom build */

static RG_COLD int w_window_ok(void) { return 0; }
static RG_COLD int w_window_modes(rg_mode *out, int max) { (void)out, (void)max; return 0; }
static RG_COLD int w_open_glos(const rg_open *o, rg_opened *out) { (void)o, (void)out; return 1; }
static RG_COLD void w_close(void) { }
RG_COLD void rg_sis_glwin_on_renew(void (*fn)(void)) { (void)fn; }

const rg_device rg_sis_win_device MGA_COLD_DATA = {
    .name = name_,
    .window_ok = w_window_ok,
    .window_modes = w_window_modes,
    .open_glos = w_open_glos,
    .close = w_close,
};
const rg_win_hooks rg_sis_win MGA_COLD_DATA = { .window_dev = &rg_sis_win_device };

#endif
