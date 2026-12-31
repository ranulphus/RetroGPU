/* nv_glwin.c - the NVIDIA GLOS window, presented by the program itself (the windowed-GL plan, W3: docs/glwin-w3.md;
 * rg/glwin.h; GLOS's docs/v1/glwin-api.md): the NV30 family (bench G's FX 5200, NV34) and the NV40 family (the
 * GeForce 6200, NV43; p4cuda's 7600 GT, G73), the TNT2 layer's arch 30 and 40. The TNT2 and the NV1x wait for W6.
 *
 * rg/nvidia.c's full-screen table can't be a window's (its probe scans PCI and maps the card, its open sets a VBE mode,
 * its swap moves the display start), so the window has a table of its own, rg_nv_win_device, which rg_window_device
 * hands out in its place (rg_tnt2_win's window_dev), drawn by the full-screen table's back end (DOS-GL's nv30) on the
 * same context (rg_tnt2: the back end reads its offsets and pitch there):
 * - the pre-flight (window_ok): an NV30 or NV40 chip the layer knows in GLOS's own list of PCI functions
 *   (rg_glwin_pci_find: an app reaches no port), so no other card's desktop is claimed by this device's DRAW_GPU; then
 *   glwin.c's (VERSION, CORE_INIT, DRAW_GPU asking for the present path); the chip from DRAW_GPU's answer: the card
 *   found, the engine the program's (GLOS_GPU_ENGINE_OWNED: GLOS draws its desktop by the CPU and never drives PFIFO
 *   or PGRAPH while the claim holds), BAR0 mapped to the FIFO's user area (8 MB + 4 KB at least: PRAMIN's window at
 *   7 MB, PUT at 800040h), 16 MB of memory at least, a 565 or x888 screen at a 64-byte offset with rows of a multiple
 *   of 64 bytes (the 2D surfaces' rule); the layer's chip set from it with no register touched (its PCI location one
 *   where nothing answers: no PCI cycle; tnt2_fb GLOS's view of the card's memory, tnt2_regs GLOS's BAR0);
 * - the blocks (glwin.c): rows of 32 pixels (Rankine's and the 2D surfaces' multiple of 64 bytes), front, back and
 *   depth (Z16 at 16 bits, Z24S8 at 32: the chip pairs them) at that pitch, the texture heap 4 MB at least (the back
 *   end's areas in it: the fragment programs' slots and ring, the transform's streaming area, the index and buffer
 *   caches, the queries' reports, the multisample buffers, the textures), as much as GLOS has at most (DGL_TEXHEAP_KB
 *   caps it). Every other thing the layer keeps in video memory lies in the reserved top (rg_vram_reserved:
 *   TNT2_TOP_RESERVED, the ring at fb_usable, the images' scratch; PRAMIN's RAMHT, objects and context images), which
 *   GLOS never lends;
 * - the attach, under the lock: PFB's size GLOS's measure (the ring and the instance memory are placed from the top),
 *   the engine found idle within 100 ms (PFIFO's ring fetched with no group open and its cache empty, PGRAPH idle: else
 *   another program's ring, or no settle), then the layer's own bring-up as full screen (tnt2_accel_init: PFIFO and
 *   PGRAPH reset and set up, the tables and objects, the ring from its start), the buffers cleared by the 2D engine;
 *   no mode set, CRTC, cursor, VBE or display start. The back end's install then starts its 3D class (Rankine; Curie
 *   and the NV40's context), as full screen;
 * - the swap: the frame drawn, the finished buffer presented (glwin.c: BEGIN, the 2D engine's blits of it into the
 *   screen through the visible rectangles, the fence, END), the buffers exchanged, the lock looked at as END returns
 *   (GLOS's take there renewed before the next frame's first method), quiet only with the ring and PGRAPH idle. The
 *   layer gives PUT only at a method group's end but in its wrap's corner (docs/glwin-w3.md, "The ring"), which the
 *   idle test here and the settle's see as not idle;
 * - the lock moving (`lost`: GLOS took the engine and settled it - drained, or PFIFO and PGRAPH reset -, and a session
 *   may have run its own ring and objects there, or a mode set cleared the memory): the layer's bring-up again (the
 *   ring, RAMHT, the objects), then the back end told at once through its sync hook (rg_nv_glwin_renewed: its 3D class
 *   started again, its state and its copies forgotten, GLOS copying none of the blocks); the frame drawn across the
 *   take isn't presented;
 * - the close: the engine idle, glwin.c's close (the blocks, the window, the lock), GLOS's mappings forgotten.
 * The lock is looked at (RG_GPU_ENTER) by every entry of this table that touches the engine and by DOS-GL's drain;
 * the back end's hot code has none (docs/glwin-w2.md, "Rejected"): GLOS takes an NVIDIA claimant's engine only in its
 * present (BEGIN or END), at its end, kill or release.
 *
 * Cold (RG_COLD, its strings RG_COLD_STR, its tables MGA_COLD_DATA, its state one pointer at .data's end; built for
 * size): adding it moved no drawing code. */
#include "rg/glwin.h"
#include "rg/nvidia_dev.h"
#include "nvidia/tnt2.h"
#include "mga/sys.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#define st rg_tnt2

/* (the attach copies the five offsets as one run: the same order in both) */
_Static_assert(offsetof(rg_tnt2_ctx, heap_end) - offsetof(rg_tnt2_ctx, front_off) == 16 &&
               offsetof(rg_glwin_blocks, heap_end) - offsetof(rg_glwin_blocks, front_off) == 16, "the offsets' order");

static const char name_[] MGA_COLD_DATA = "nvidia";     /* (a literal would be in DJGPP's .text) */

#if defined(RG_GLOS_CALLS) && defined(GLOS_DRAW_PRESENT_BEGIN) && defined(GLOS_STAT_PCI) && !defined(__WATCOMC__)

#define IDLE_US    100000u              /* the engine idle at the attach within this, or no window */
#define SYNC_US    500000u              /* (the full-screen device's) */
#define PITCH_MAX  0xFFC0u              /* SURFACE_PITCH's 16-bit halves (rows a multiple of 64 bytes) */
#define COORD_MAX  0x7FFF               /* the blit's points and size, 16 bits each */
#define REGS_LEAST 0x801000u            /* BAR0 to the FIFO's user area (PUT at 800040h) */
#define VRAM_LEAST (16u << 20)
#define HEAP_LEAST (4u << 20)           /* the back end's areas in the heap (streams 2 MB, index cache 1 MB, ...) */
#define R(o)       tnt2_regs[(o) / 4u]

/* The window's state, allocated at the first window_ok; its one pointer at .data's very end under DJGPP (its
   *(.gnu.linkonce.d*), after the EH frame: rg/softwhy.c's way), where it moves no other object's data */
struct nw {
    int found;                          /* at the first window_ok: 1 an NV30/NV40 chip in GLOS's list, -1 none */
    unsigned device;                    /* ... its PCI ID */
    int presenting, said, skip, dead;   /* a window open; the software window's line given; a renew since the last
                                           swap (the next presents nothing); the bring-up failed after a take */
    unsigned skipped, renews, timeouts;
    int renewed;                        /* a renew DOS-GL's back end hasn't answered yet (rg_nv_glwin_renewed) */
    void (*on_sync)(void), (*yield)(void);      /* rg_open's (DOS-GL's: its back end's synced hook) */
};
#if defined(__DJGPP__) && !defined(DGL_RIG)
static struct nw *w_ __attribute__((section(".gnu.linkonce.d.rg_nv_glwin")));
#else
static struct nw *w_;
#endif
#define W (*w_)

static const char soft_[] MGA_COLD_DATA = "the software window";
static const char env_[] MGA_COLD_DATA = "DGL_GLWIN";

static RG_COLD void enter(void) { RG_GPU_ENTER(); }

/* An NV30 or NV40 chip the layer drives (a VGA controller in TNT2_CHIP_LIST) in GLOS's list of PCI functions */
static RG_COLD int nv_match(const rg_glwin_pci *p)
{
    return p->vendor == 0x10DE && !p->subclass && TNT2_ARCH_OF(p->device) >= 30 && tnt2_chip_name((uint16_t)p->device);
}

/* Everything given done, by PFIFO's own registers (tnt2.h; rg/settle.c's test): the ring fetched to its PUT with no
   group open, the cache empty, PGRAPH idle after it (the layer's tnt2_idle and tnt2_sync look at the user area's GET
   and PGRAPH alone) */
static RG_COLD int fifo_done(void)
{
    return R(TNT2_PFIFO_CACHE1_DMA_GET) == R(TNT2_PFIFO_CACHE1_DMA_PUT) &&
           !(R(TNT2_PFIFO_CACHE1_DMA_STATE) & TNT2_DMA_STATE_MCOUNT) &&
           R(TNT2_PFIFO_CACHE1_GET) == R(TNT2_PFIFO_CACHE1_PUT) && !TNT2_PGRAPH_BUSY(R(TNT2_PGRAPH_STATUS), tnt2.arch);
}

/* fifo_done within us microseconds by the clock and within twice as many register reads (the attaches' rule); after
   the layer's own ring (ours), its sync first: it kicks what is written, and acknowledges a trapped method */
static RG_COLD int done_within(uint32_t us, int ours)
{
    const uint32_t t0 = sys_time_us();
    uint32_t n = 0;
    if (ours && tnt2_sync(us) != 0)
        return 0;
    while (!fifo_done())
        if (++n >= 2u * us || sys_time_us() - t0 >= us)
            return 0;
    return 1;
}

/* A surface the 2D engine takes: a 64-byte offset, rows of a multiple of 64 bytes, within the blit's 16-bit fields */
static RG_COLD int surf_ok(uint32_t off, int pitch, int w, int h)
{
    return !(off & 63u) && pitch > 0 && !(pitch & 63) && pitch <= (int)PITCH_MAX && w <= COORD_MAX && h <= COORD_MAX;
}

/* DRAW_GPU's answer the window's: the chip found, the engine the program's, BAR0 to the user area, 16 MB, a screen the
   2D engine takes; the layer's chip from it, no register touched (no PCI cycle: its location one where nothing
   answers) */
static RG_COLD int chip(const rg_glwin_gpu *g, int bpp)
{
    if (g->vendor != 0x10DE || g->device != W.device || !g->owned || g->regs_bytes < REGS_LEAST ||
        g->vram < VRAM_LEAST || (g->vram & 0xFFFFFu) || g->scr.pitch_bytes < g->scr.width * (bpp / 8) ||
        !surf_ok(g->scr.off, g->scr.pitch_bytes, g->scr.width, g->scr.height)) {
        rg_set_error(RG_COLD_STR("DRAW_GPU's %04x (owned %d, rows of %d): no NVIDIA window"), g->device, g->owned,
                     g->scr.pitch_bytes);
        return -1;
    }
    memset(&tnt2, 0, sizeof tnt2);
    tnt2.bus = 0xFF, tnt2.dev = 31;
    tnt2.device = (uint16_t)g->device;
    tnt2.revision = (uint8_t)g->revision;
    tnt2.bar0 = g->regs_phys, tnt2.bar1 = g->fb_phys;
    tnt2.arch = TNT2_ARCH_OF(g->device);
    tnt2.name = tnt2_chip_name(tnt2.device);
    tnt2.fb_size = g->vram;
    tnt2.fb_usable = g->vram - TNT2_TOP_RESERVED(tnt2.arch);
    tnt2_regs = (volatile uint32_t *)(volatile void *)g->regs;
    tnt2_fb = g->base;
    return 0;
}

/* Rows of 32 pixels (64 or 128 bytes: the 2D surfaces' and Rankine's multiple of 64), the depth buffer at the
   colour's size and pitch, a heap of 4 MB at least and as much as GLOS has at most (DGL_TEXHEAP_KB: heap_kb caps it) */
static RG_COLD int layout(const rg_open *o, int bpp, rg_glwin_layout *l)
{
    const uint32_t most = o->heap_kb ? o->heap_kb << 10 : 0x7FFFF000u;
    l->pitch_px = (o->width + 31) & ~31;
    l->depth_bytes = o->depth_bits ? bpp / 8 : 0;
    l->heap_most = most;
    l->heap_least = most < HEAP_LEAST ? most : HEAP_LEAST;
    return 0;
}

/* Under the lock: the registers answering, PFB's size GLOS's, the engine idle within 100 ms; the layer's bring-up; the
   context in the blocks; colour black, depth at its farthest */
static RG_COLD int attach(const rg_glwin_blocks *b, const rg_open *o, rg_opened *out)
{
    int i;
    enter();
    if (TNT2_NV10_VRAM(R(TNT2_PFB_SIZE)) != tnt2.fb_size || !done_within(IDLE_US, 0))
        goto not_ready;                         /* (all ones: no size; another program's ring, or no settle) */
    tnt2.boot0 = R(0);                          /* (the NV40's chipset: its context program, rankine.c) */
    memset(&st, 0, sizeof st);
    st.width = b->width;
    st.height = b->height;
    st.bpp = b->bpp;
    st.pitch_bytes = b->pitch_px * (b->bpp / 8);
    st.double_buffer = o->double_buffer != 0;
    st.depth_bits = o->depth_bits ? (b->bpp == 32 ? 24 : 16) : 0;
    memcpy(&st.front_off, &b->front_off, 5 * sizeof st.front_off);     /* (front, back, z, heap_off, heap_end) */
    if (!st.depth_bits)
        st.z_off = 0;
    st.front_is_a = 1;
    W.on_sync = o->on_sync, W.yield = o->yield;
    W.skip = W.dead = W.renewed = 0;
    if (tnt2_accel_init() != 0)
        goto not_ready;
    for (i = 0; i < 3; i++) {
        const uint32_t off = i == 0 ? st.front_off : i == 1 ? st.back_off : st.z_off;
        if (i && (!off || (i == 1 && !st.double_buffer)))
            continue;
        tnt2_set_target(off, st.pitch_bytes, st.bpp);
        tnt2_set_clip(0, 0, st.width, st.height);
        tnt2_fill(0, 0, st.width, st.height, i == 2 ? 0xFFFFFFFFu : 0u);
    }
    if (!done_within(SYNC_US, 1)) {
not_ready:
        rg_set_error(RG_COLD_STR("the NVIDIA engine not ready (PGRAPH %08lx)"), (unsigned long)R(TNT2_PGRAPH_STATUS));
        return -1;
    }
    st.active = 1;
    out->width = st.width;
    out->height = st.height;
    out->pitch_px = b->pitch_px;
    out->double_buffer = st.double_buffer;
    out->depth_bits = st.depth_bits;
    out->stencil_bits = st.depth_bits == 24 ? 8 : 0;
    out->color_bits = st.bpp;
    out->mem_start = st.heap_off;
    out->mem_end = st.heap_end;
    out->vram_bytes = tnt2.fb_size;
    return 0;
}

/* The lock came back after GLOS had the engine (the window's resync, rg_gpu_slow's): the file's head. DOS-GL's back end
   is told at once, through its sync hook (rg_open's on_sync: the back end's synced, which asks rg_nv_glwin_renewed),
   before anything more goes into the ring: nothing is in flight after the bring-up. */
static RG_COLD void renew(void)
{
    if (!st.active)
        return;
    W.renews++;
    W.skip = 1;
    if ((W.dead = tnt2_accel_init() != 0) != 0)
        return;
    W.renewed = 1;
    if (W.on_sync)
        W.on_sync();
}

RG_COLD int rg_nv_glwin_renewed(void)
{
    const int r = w_ && W.renewed;
    if (r)
        W.renewed = 0;
    return r;
}

/* src's (x, y, w, h) into the screen at (dx, dy) by the 2D engine's blit (the layer's copy from another surface: the
   surfaces' pitches, the blit, the target's pitch again, then the ring told), clipped to the rectangle; 565 to 565 or
   x888 to x888 (Y32: every bit copied) */
static RG_COLD int present_copy(const rg_surface *src, const rg_screen *dst, int x, int y, int ww, int h, int dx,
                                int dy)
{
    if (!st.active || W.dead)
        return RG_PRESENT_ESTATE;
    if (rg_present_format(src, dst) != 0)
        return RG_PRESENT_EFORMAT;
    if (!surf_ok(dst->off, dst->pitch_bytes, dst->width, dst->height))     /* (src: the window's own, layout's) */
        return RG_PRESENT_EALIGN;
    if (!rg_present_trim(src, dst, &x, &y, &ww, &h, &dx, &dy))
        return 0;
    enter();
    tnt2_set_target(dst->off, dst->pitch_bytes, (int)dst->bpp);
    tnt2_set_clip(dx, dy, dx + ww, dy + h);
    tnt2_copy_from(src->off, src->pitch_bytes, x, y, dx, dy, ww, h);
    return 0;
}

/* The copies done and in memory within RG_PRESENT_FENCE_US */
static RG_COLD int present_fence(void)
{
    enter();
    return st.active && !W.dead && done_within(RG_PRESENT_FENCE_US, 1) ? 0 : -1;
}

const rg_win_hooks rg_tnt2_win MGA_COLD_DATA = {
    .resync = renew,
    .present_copy = present_copy,
    .present_fence = present_fence,
    .window_dev = &rg_nv_win_device,
};

static const rg_glwin_dev nv_glwin MGA_COLD_DATA = {
    .dev = &rg_nv_win_device,
    .chip = chip,
    .layout = layout,
    .attach = attach,
    .resync_owned = renew,
};

/* ---- The window's table ------------------------------------------------------------------------------------- */

/* The present path if GLOS gives it (glwin.c's pre-flight), after an NV30 or NV40 chip found in GLOS's PCI list (no
   claim of another card's desktop) and DGL_GLWIN not asking for the software window */
static RG_COLD int w_window_ok(void)
{
    const char *e = getenv(env_);
    const int want = !e || !*e || !strcmp(e, RG_COLD_STR("present"));
    int r = RG_GLWIN_SOFT, bpp;
    rg_glwin_pci p;
    if (!w_ && !(w_ = calloc(1, sizeof *w_)))
        return 0;
    if (W.presenting)
        return 1;
    if (!W.found) {
        W.found = rg_glwin_pci_find(nv_match, &p, &r) == 0 ? 1 : -1;
        W.device = p.device;
        r = RG_GLWIN_SOFT;
    }
    if (W.found < 0)
        return 0;
    if (want && (r = rg_glwin_preflight(&nv_glwin, &bpp)) == 0)
        return 1;
    if (r == RG_GLWIN_SOFT && !W.said && (rg_glos_caps() & GLOS_MACHINE_DESKTOP)) {
        if (!want)
            rg_set_error(env_);                 /* ("no present path (DGL_GLWIN): the software window") */
        rg_glwin_refused(soft_);
    }
    W.said = 1;
    return 0;
}

static RG_COLD int w_window_modes(rg_mode *out, int max)
{
    static const short sizes[][2] MGA_COLD_DATA = { { 320, 200 }, { 320, 240 }, { 400, 300 }, { 512, 384 },
                                                    { 640, 400 }, { 640, 480 }, { 800, 600 }, { 1024, 768 },
                                                    { 1280, 1024 } };
    unsigned i;
    int n = 0, bpp;
    if (!w_window_ok() || rg_glwin_preflight(&nv_glwin, &bpp) != 0)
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
    const int r = rg_glwin_open(&nv_glwin, o, out);
    if (r == 0) {
        W.presenting = 1;
        after_end();                            /* (the open's first present's END: a take there renewed first; the */
        W.renewed = 0;                          /* back end's install follows the open) */
        quiet_if_idle();
        return 0;
    }
    if (r != RG_GLWIN_SOFT)
        return r;                               /* (-1: the pre-flight's claim and chip kept for the next open) */
    tnt2_regs = NULL, tnt2_fb = NULL;           /* (the card given back: nothing of GLOS's mappings kept) */
    rg_glwin_refused(soft_);                    /* (a refusal only the open finds: the next dglInit's software one) */
    return -1;
}

static RG_COLD void w_close(void)
{
    if (!w_)
        return;
    if (st.active) {
        RG_ERR(RG_COLD_STR("DGL-NV window: renews %u dropped %u timeouts %u dead %d"), W.renews, W.skipped,
               W.timeouts, W.dead);
        if (rg_lock.on && *rg_lock.held && *rg_lock.lost == rg_lock.seen && !W.dead)
            (void)done_within(SYNC_US, 1);      /* (the engine done before its blocks go) */
        st.active = 0;
    }
    W.presenting = 0;
    rg_glwin_close(1);
    tnt2_regs = NULL, tnt2_fb = NULL;           /* (GLOS's mappings gone: the layer touches nothing more) */
}

/* The full-screen table's own on the same context (nvidia.c's surface: rg_tnt2's buffers) */
static RG_COLD int w_surface(int which, rg_surface *s) { return rg_tnt2_device.surface(which, s); }

/* Quiet (GLOS's share->quiet) only with nothing written past PUT, the ring and the cache empty and PGRAPH idle */
static RG_COLD void quiet_if_idle(void)
{
    if (!W.dead && tnt2_idle() && fifo_done())
        RG_GPU_QUIET();
}

/* After a present's END, GLOS's safe point (it takes an NVIDIA claimant's engine there, giving it back before END
   returns): the lock looked at at once, so such a take is renewed before the next frame's first method, and since
   nothing was drawn across it the next frame is presented */
static RG_COLD void after_end(void)
{
    const unsigned r = W.renews;
    enter();
    if (W.renews != r)
        W.skip = 0;
}

/* The finished buffer presented (the back one; single-buffered the front), then the two exchanged, then quiet. After a
   renew nothing presented: the frame drawn across the take is dropped (the blocks undefined from it), the next
   shown. */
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
    return W.dead || (tnt2_idle() && fifo_done());
}

static RG_COLD int w_sync(void)
{
    enter();
    if (W.dead || !done_within(SYNC_US, 1)) {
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
    rg_glwin_read(tnt2_fb, &s, x, y, ww, h, rgba, stride, W.yield);
    return 0;
}

static RG_COLD int w_probe(void) { return w_ && W.presenting ? 0 : -1; }

static RG_COLD void w_caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = tnt2.fb_size;
    c->max_color_bits = st.active ? st.bpp : 32;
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
    i->chip_name = tnt2.name;
    i->device_id = tnt2.device;
    i->revision = tnt2.revision;
    i->vram_bytes = tnt2.fb_size;
    i->display_width = i->picture_width = st.width;
    i->display_height = i->picture_height = st.height;
}

static RG_COLD void w_stats(rg_stats *s)
{
    rg_glwin_stats g;
    memset(s, 0, sizeof *s);
    s->timeouts = W.timeouts;
    rg_glwin_get_stats(&g);
    s->present_us = (uint32_t)g.us_total;      /* (the presents' time: DGL_STATS's present_ms) */
}
/* (no 2D hooks: DOS-GL draws through its back end and presents through win, nothing calls them on a window; no cursor;
   no crash lines of its own: the layer reports a trapped method) */
const rg_device rg_nv_win_device MGA_COLD_DATA = {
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
    .win = &rg_tnt2_win,
};

#else   /* no GLOS here (the rig, the host), GLOS's header before 2.33, or Glide's Open Watcom build */

static RG_COLD int w_window_ok(void) { return 0; }
static RG_COLD int w_window_modes(rg_mode *out, int max) { (void)out, (void)max; return 0; }
static RG_COLD int w_open_glos(const rg_open *o, rg_opened *out) { (void)o, (void)out; return 1; }
static RG_COLD void w_close(void) { }
RG_COLD int rg_nv_glwin_renewed(void) { return 0; }

const rg_device rg_nv_win_device MGA_COLD_DATA = {
    .name = name_,
    .window_ok = w_window_ok,
    .window_modes = w_window_modes,
    .open_glos = w_open_glos,
    .close = w_close,
};
const rg_win_hooks rg_tnt2_win MGA_COLD_DATA = { .window_dev = &rg_nv_win_device };

#endif
