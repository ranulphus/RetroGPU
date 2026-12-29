/* test_pm2_glwin.c - the Permedia 2's GLOS window (hal/src/rg/pm2_glwin.c; the windowed-GL plan's W5,
 * docs/glwin-w5.md) against a fake GLOS and a model of the card, with the real glwin.c (the present path and its
 * helpers) and the layer's fifo.c, engine2d.c, tri.c and tex.c on test_pm2_2d's model of the rectangle primitive
 * (pm2model.h: FBWindowBase, the PP widths, the packed and plain copies, block fills, all drawn into a 4 MB VRAM):
 * - the pre-flight: the Permedia 2 found in GLOS's PCI list (an app reaches no port), a desktop without one never
 *   claimed; each refusal (GLOS's card not the one found, the engine not owned, region 0 short, a screen pitch not of
 *   TI's widths, an 8-bit desktop, DGL_GLWIN=soft) sends the program to the software window, the card given back
 *   where DRAW_GPU said yes;
 * - the open: the blocks at the smallest of TI's widths (DGL_PM2_WINPITCH=screen: the desktop's), the localbuffer's
 *   16 bits at either depth, every buffer cleared by the engine, nothing of the display's written (the timing
 *   generator, the RAMDAC, MemConfig, the clocks, ChipConfig, the apertures), the first present made;
 * - a swap at 16 and 32 bits, with two pitches (a row a rectangle) and with one (one rectangle): the drain, BEGIN, the
 *   copies of the finished buffer into the screen through two visible rectangles and nothing outside them, the 2D
 *   state on (no dither, blend, depth, stencil, scissor, texture, fog or write mask in a copy), the 3D state put back,
 *   the Sync, END naming the presented block by GLOS's rules (offset and pitch 64-byte aligned, the pitch the width's
 *   at least, the window inside one of the app's blocks), quiet;
 * - BEGIN refused and OBSCURED: no copy, END outside a present;
 * - GLOS's take inside END (its safe point) and between frames: the state sent again, the back end told once through
 *   the sync hook (blocks lost), the frame drawn across a take between frames not presented; a take that leaves the
 *   engine stuck: nothing more written;
 * - VRAM pressure at 4 MB: a double-buffered window drawn from one colour block where GLOS's memory holds it once,
 *   no window where not even once (the card given back);
 * - every entry that touches the engine takes the lock first; the close gives the blocks, the window and the lock
 *   back, the engine idle. */
#include "unit.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#define PM2_IO
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "rg/glwin.h"
#include "rg/3dlabs_dev.h"
#include "mga/sys.h"

#if !defined(RG_GLOS_CALLS) || !defined(GLOS_DRAW_PRESENT_BEGIN)

int unit_main(void)
{
    printf("test_pm2_glwin: SKIP (no GLOS header with API 2.28's present: GLOS's checkout in config.mk)\n");
    return 0;
}

#else

/* ---- The event log -------------------------------------------------------------------------------------------- */
static char ev[8192];
static void note(const char *fmt, ...)
{
    char s[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s, sizeof s, fmt, ap);
    va_end(ap);
    if (strlen(ev) + strlen(s) + 2 < sizeof ev) {
        if (ev[0])
            strcat(ev, " ");
        strcat(ev, s);
    }
}
#define CLEAR() (ev[0] = 0)

/* ---- The card: region 0, the model of the rectangle primitive, the graphics registers as last written ----------- */
static uint32_t r0mem[0x10000 / 4];
#define PM2MODEL_R0 r0mem
#define pm2_rd model_rd
#define pm2_wr model_wr
#include "pm2model.h"
#undef pm2_rd
#undef pm2_wr

static uint32_t gr[0x1000];                     /* (the graphics registers by tag: (offset - 8000h) / 8) */
#define GR(reg) gr[((reg) - 0x8000u) >> 3]
static int busy;                                /* the graphics processor active (FIFODiscon bit 31), the FIFO full */
/* The output FIFO: a Sync's tag, there once the Sync is written, and words no Sync of this program's waits for (a
   killed program's tag). Its word reads are region 0's memory here, so a count read that finds words takes one out:
   the layer follows each with one read of the FIFO (pm2_sync's, pm2_out_fifo_drop's) */
static unsigned sync_due, stale_words, stale_reads;
static int presenting;                          /* (the fake GLOS's: a present open) */
static uint32_t screen_base;                    /* the screen's first pixel, in pixels of its depth */
static int display_writes, copies_in, copies_out, bad_state, syncs;
static unsigned long gwrites;
static char badbuf[512];

static void bad(const char *what, uint32_t off, uint32_t v)
{
    char s[64];
    snprintf(s, sizeof s, "%s %04x=%08x;", what, (unsigned)off, (unsigned)v);
    if (strlen(badbuf) + strlen(s) < sizeof badbuf)
        strcat(badbuf, s);
}

static uint32_t pm2_rd(uint32_t off)
{
    switch (off) {
    case PM2_R0_IN_FIFO_SPACE: return busy ? 0u : 258u;
    case PM2_R0_OUT_FIFO_WORDS:
        if (busy)
            return 0;
        if (sync_due) {
            sync_due = 0;                       /* (pm2_sync reads its word next) */
            return 1;
        }
        if (stale_words) {
            stale_reads++;                      /* (pm2_out_fifo_drop reads one next) */
            return stale_words--;
        }
        return 0;
    case PM2_R0_DMA_COUNT: return 0;
    case PM2_R0_FIFO_DISCON: return busy ? 0x80000000u : 0u;
    default: return r0mem[(off & 0xFFFFu) >> 2];
    }
}

/* A copy into the screen: the 2D state's (every unit 2D leaves alone off), inside a present */
static void check_copy(void)
{
    const int ok = !GR(PM2_DITHER_MODE) && !GR(PM2_ALPHA_BLEND_MODE) && !GR(PM2_DEPTH_MODE) && !GR(PM2_STENCIL_MODE)
                   && !GR(PM2_TEXTURE_ADDR_MODE) && !GR(PM2_TEXTURE_COLOR_MODE) && !GR(PM2_SCISSOR_MODE)
                   && GR(PM2_FB_HARD_WRITE_MASK) == 0xFFFFFFFFu && !GR(PM2_LOGICAL_OP_MODE) && !GR(PM2_FOG_MODE)
                   && !GR(PM2_COLOR_DDA_MODE) && !GR(PM2_YUV_MODE) && !GR(PM2_LB_WRITE_MODE);
    if (!ok) {
        bad_state++;
        bad("state", PM2_DITHER_MODE, GR(PM2_DEPTH_MODE));
    }
    if (presenting)
        copies_in++;
    else
        copies_out++;
}

static void pm2_wr(uint32_t off, uint32_t v)
{
    if (off < 0x8000u) {
        if (off != PM2_R0_ERROR_FLAGS) {        /* (the one direct register the window may write: its flags cleared) */
            display_writes++;
            bad("direct", off, v);
        }
        r0mem[off >> 2] = v;
        return;
    }
    if (busy)
        bad("busy", off, v);
    gwrites++;
    gr[(off - 0x8000u) >> 3] = v;
    if (off == PM2_SYNC)
        syncs++, sync_due = 1, note("sync");
    if (off == PM2_RENDER && (g.rmode & PM2_FBRM_READ_SOURCE) && g.wbase == screen_base)
        check_copy();
    model_wr(off, v);
}

/* ---- What the layer links to beside (its mode code's, its DMA's, the clock) -------------------------------------- */
pm2_chip pm2;
void (*pm2_trace)(const char *step, uint32_t a, uint32_t b);
uint8_t pm2_dac_read(uint8_t index) { (void)index; return 0x10; }
uint32_t pm2_bios_mem_config, pm2_bios_boot;
int pm2_bios_mem_known;
int pm2_dma_on;
uint32_t *pm2_dma_buf, pm2_dma_wp, pm2_dma_hdr, pm2_dma_last;
int pm2_dma_room(uint32_t words) { (void)words; return 0; }
int pm2_dma_flush(int wait) { (void)wait; return 0; }
int pm2_dma_pending(void) { return 0; }
void pm2_dma_reset(void) {}
void pm2_engine_init(void) { note("engine_init"); }    /* (mode.c's: the mode's 2D state, never the window's) */
static uint32_t now_us;
uint32_t sys_time_us(void) { return now_us += 7; }
void sys_delay_us(uint32_t us) { now_us += us; }
void *sys_alloc(uint32_t bytes) { return calloc(1, bytes); }
void sys_free(void *p) { free(p); }
#include "../../hal/src/3dlabs/fifo.c"
#include "../../hal/src/3dlabs/engine2d.c"
#include "../../hal/src/3dlabs/tri.c"
#include "../../hal/src/3dlabs/tex.c"

/* rg/3dlabs.c's context and buffer choice (the window's drawing context) */
rg_pm2_ctx rg_pm2;
uint32_t rg_pm2_color_off(int front)
{
    if (!rg_pm2.double_buffer)
        return rg_pm2.front_off;
    return rg_pm2.front_is_a == !!front ? rg_pm2.front_off : rg_pm2.back_off;
}

#include "../../hal/src/rg/pm2_glwin.c"

/* ---- The fake GLOS -------------------------------------------------------------------------------------------- */
#define WINDOW 77u
#define REGS_AT 0x100000u
#define VIEW_AT 0x200000u
#define SHARE_AT 0x300000u
static struct glos_gpu_share share;
static struct {
    unsigned machine;
    unsigned vendor, device, regs_bytes, engine, vram;
    int gpuwin, listed_pm2;
    struct glos_format fmt;
    unsigned surf_off, surf_pitch;
    int surf_w, surf_h;
    struct { unsigned off, bytes; } live[8];
    unsigned nlive, heap_lo;
    int window_open, gpu_calls, claims, releases, locks, unlocks, frees, stat_calls;
    int calls_in_present, ends, ends_outside, end_errors;
    unsigned gen, flags, n_rects, end_front, end_pitch, end_gen;
    struct glos_rect_xywh rects[4];
    int origin_x, origin_y, win_w, win_h;
    int inits, app;
    int begin_err;
    int take_in_end, take_stuck, takes;
} G;

static const void *ds_tab[16];
unsigned rg_glos_ds(const void *p)
{
    unsigned i;
    for (i = 0; i < 16 && ds_tab[i] && ds_tab[i] != p; i++)
        ;
    if (i == 16)
        return 0;
    ds_tab[i] = p;
    return (i + 1) << 12;
}
static void *ds_ptr(unsigned off) { return off >> 12 && off >> 12 <= 16 ? (void *)ds_tab[(off >> 12) - 1] : NULL; }

unsigned rg_glos_caps(void) { return G.machine; }
void *rg_glos_ptr(unsigned linear)
{
    return linear == REGS_AT ? (void *)r0mem : linear == VIEW_AT ? (void *)vram : linear == SHARE_AT ? (void *)&share
         : NULL;
}
int rg_glos_full(unsigned glos_flags, int w_, int h) { (void)glos_flags, (void)w_, (void)h; return 0; }
int rg_glos_fits(int w_, int h) { return w_ <= G.surf_w - 8 && h <= G.surf_h - 30; }

/* GLOS's VRAM manager: first fit from the screen's end up, each block 4 KB aligned */
static int vram_take(struct glos_vram *v)
{
    unsigned at = G.heap_lo, i, want = v->most ? v->most : v->least, room, next;
    if (G.nlive == 8 || v->align < 4096 || !v->least)
        return GLOS_E_ARGUMENT;
    for (;;) {
        next = G.vram;
        for (i = 0; i < G.nlive; i++)           /* (the first block at or after at) */
            if (G.live[i].off + G.live[i].bytes > at && G.live[i].off < next)
                next = G.live[i].off;
        if (next <= at) {                       /* (at is inside a block: past it) */
            for (i = 0; i < G.nlive; i++)
                if (G.live[i].off <= at && G.live[i].off + G.live[i].bytes > at)
                    at = (G.live[i].off + G.live[i].bytes + 4095u) & ~4095u;
            continue;
        }
        room = next - at;
        if (room >= v->least)
            break;
        if (next >= G.vram)
            return GLOS_E_MEMORY;
        at = next;
    }
    v->offset = at;
    v->bytes = ((want < room ? want : room) + 4095u) & ~4095u;
    if (v->bytes > room)
        v->bytes = room;
    G.live[G.nlive].off = at, G.live[G.nlive].bytes = v->bytes;
    G.nlive++;
    return 0;
}

/* END's rules (GLOS's glwin-api §4.4, the coordinator's note for W5): the front 64-byte aligned, its pitch too and the
   window's width at least, the window's rectangle inside one of the app's blocks */
static void end_check(unsigned off, unsigned pitch)
{
    const unsigned b = G.fmt.bpp / 8u, last = off + pitch * (unsigned)(G.win_h - 1) + (unsigned)G.win_w * b;
    unsigned i;
    int in = 0;
    for (i = 0; i < G.nlive; i++)
        if (off >= G.live[i].off && last <= G.live[i].off + G.live[i].bytes)
            in = 1;
    if ((off & 63u) || (pitch & 63u) || pitch < (unsigned)G.win_w * b || !in)
        G.end_errors++;
}

static void glos_take(int stuck)
{
    share.held = 0;
    share.lost++;
    G.takes++;
    note("TAKE");
    memset(vram + G.heap_lo, 0xA5, G.vram - G.heap_lo);     /* (no block copied: their contents undefined) */
    memset(gr, 0, sizeof gr);                   /* (settle.c's soft reset: the graphics registers the chip's own) */
    busy = stuck;
}

int rg_glos_call(unsigned fn, void *s)
{
    unsigned i;
    if (presenting && fn != GLOS_DRAW_PRESENT_END) {
        G.calls_in_present++;
        return GLOS_E_REFUSED;
    }
    if (fn == GLOS_CORE_VERSION) {
        struct glos_version *v = s;
        v->major = GLOS_MAJOR, v->minor = 44, v->machine = G.machine;
        v->functions[GLOS_AREA_DRAW][0] |= 1u << 12 | 1u << 13;
        return 0;
    }
    if (fn == GLOS_CORE_INIT) {
        G.inits++;
        if (G.app) {
            ((struct glos_init *)s)->why = GLOS_WHY_ALREADY;
            return GLOS_E_INIT;
        }
        G.app = 1;
        return 0;
    }
    if (fn == GLOS_SYS_STAT) {                  /* (the PCI list: a host bridge, the AGP bridge, the card if it's there) */
        struct glos_sys_stat *q = s;
        struct glos_sys_pci *out = ds_ptr(q->buffer), e;
        unsigned n = 0;
        G.stat_calls++;
        for (i = 0; i < 3; i++) {
            if (i == 2 && !G.listed_pm2)
                break;
            memset(&e, 0, sizeof e);
            e.size = sizeof e;
            e.irq = 0xFF;
            e.bus = i == 2 ? 1 : 0, e.dev = (unsigned char)(i == 2 ? 0 : i);
            e.class_code = i == 2 ? 3 : 6, e.subclass = i == 1 ? 4 : 0;
            e.vendor = i == 2 ? 0x104C : 0x8086, e.device = i == 2 ? 0x3D07 : (unsigned short)(0x7190 + i);
            out[n++] = e;
        }
        q->length = n * (unsigned)sizeof e;
        q->count = n;
        return 0;
    }
    if (fn == GLOS_DRAW_GPU) {
        struct glos_gpu *gp = s;
        note("GPU");
        G.gpu_calls++;
        gp->vendor = G.vendor, gp->device = G.device, gp->revision = 1, gp->vram = G.vram;
        gp->regs = REGS_AT, gp->base = VIEW_AT, gp->share = SHARE_AT;
        gp->regs_bytes = G.regs_bytes, gp->fb_phys = 0xE5000000u, gp->regs_phys = 0xE6000000u;
        gp->surf_offset = G.surf_off, gp->surf_pitch = G.surf_pitch, gp->surf_w = G.surf_w, gp->surf_h = G.surf_h;
        gp->surf_format = G.fmt;
        gp->gpuwin = gp->gpuwin == 1 && G.gpuwin;
        G.claims += (int)gp->gpuwin;
        if (gp->size >= 104)
            memcpy((unsigned char *)gp + 100, &G.engine, 4);
        share.held = 0;
        return 0;
    }
    if (fn == GLOS_WIN_CREATE) {
        struct glos_win_create *w_ = s;
        note("WIN");
        w_->handle = WINDOW;
        G.win_w = w_->w, G.win_h = w_->h;
        G.window_open = 1;
        return 0;
    }
    if (fn == GLOS_WIN_SHOW)
        return 0;
    if (fn == GLOS_CORE_CLOSE) {
        if (((struct glos_close *)s)->handle == WINDOW)
            G.window_open = 0, note("CLOSE");
        return 0;
    }
    if (fn == GLOS_DRAW_VRAM) {
        struct glos_vram *v = s;
        if (v->op == 1) {
            G.frees++;
            for (i = 0; i < G.nlive; i++)
                if (G.live[i].off == v->offset) {
                    G.live[i] = G.live[--G.nlive];
                    return 0;
                }
            return GLOS_E_ARGUMENT;
        }
        return vram_take(v);
    }
    if (fn == GLOS_DRAW_GPU_LOCK) {
        note("LOCK");
        G.locks++;
        share.held = 1;
        return 0;
    }
    if (fn == GLOS_DRAW_GPU_UNLOCK) {
        if (s == (void *)(uintptr_t)1)
            note("RELEASE"), G.releases++;
        else
            note("UNLOCK"), G.unlocks++;
        share.held = 0;
        return 0;
    }
    if (fn == GLOS_DRAW_PRESENT_BEGIN) {
        struct glos_present_begin *b = s;
        note("BEGIN");
        if (G.begin_err)
            return G.begin_err;
        b->flags = G.flags;
        b->origin_x = G.origin_x, b->origin_y = G.origin_y;
        b->surf_offset = G.surf_off, b->surf_pitch = G.surf_pitch, b->surf_w = G.surf_w, b->surf_h = G.surf_h;
        b->surf_format = G.fmt;
        b->n_rects = G.flags & GLOS_PRESENT_OBSCURED ? 0 : G.n_rects;
        memcpy(ds_ptr(b->rects), G.rects, b->n_rects * sizeof G.rects[0]);
        b->gen = G.gen;
        presenting = !(G.flags & GLOS_PRESENT_OBSCURED);
        return 0;
    }
    if (fn == GLOS_DRAW_PRESENT_END) {
        struct glos_present_end *e = s;
        note("END %x", e->front_offset);
        if (!presenting)
            G.ends_outside++;
        presenting = 0;
        G.ends++;
        G.end_front = e->front_offset, G.end_pitch = e->front_pitch, G.end_gen = e->gen;
        end_check(e->front_offset, e->front_pitch);
        if (G.take_in_end) {                    /* (GLOS's safe point: the engine taken and given back in the call) */
            G.take_in_end--;
            glos_take(G.take_stuck);
            share.held = 1;
        }
        return 0;
    }
    note("?%x", fn);
    return GLOS_E_FUNCTION;
}

int rg_glos_win_create(void *w_, unsigned glos_flags, int *full)
{
    (void)glos_flags, (void)full;
    return rg_glos_call(GLOS_WIN_CREATE, w_);
}

/* ---- The log, the back end's sync hook ------------------------------------------------------------------------ */
static char logbuf[8192];
static void logline(const char *line)
{
    if (strlen(logbuf) + strlen(line) + 2 < sizeof logbuf) {
        strcat(logbuf, line);
        strcat(logbuf, "\n");
    }
}
static int on_syncs, lost_told;
static void on_sync(void)                       /* (DOS-GL's back end's synced_win: the take's word read once) */
{
    on_syncs++;
    if (rg_pm2_glwin_blocks_lost()) {
        lost_told++;
        note("LOST");
    }
}

/* ---- The cases ------------------------------------------------------------------------------------------------ */
static struct glos_format fmt565 = { 16, 11, 5, 5, 6, 0, 5, { 0, 0 } };
static struct glos_format fmt8888 = { 32, 16, 8, 8, 8, 0, 8, { 0, 0 } };
static const rg_device *const d = &rg_pm2_win_device;

/* Everything as at a program's start: bench E's CT6610 (4 MB) under GLOS with GPUWIN, owned, a w x h x bpp desktop */
static void fresh(int sw, int sh, int bpp)
{
    rg_glwin_close(1);
    memset(&w, 0, sizeof w);
    memset(&G, 0, sizeof G);
    memset(&share, 0, sizeof share);
    memset(&rg_lock, 0, sizeof rg_lock);
    memset(&rg_pm2, 0, sizeof rg_pm2);
    memset(r0mem, 0, sizeof r0mem);
    memset(gr, 0, sizeof gr);
    memset(ds_tab, 0, sizeof ds_tab);
    memset(&g, 0, sizeof g);
    memset(vram, 0x5A, VRAM);                   /* (the screen and everything else: a sentinel) */
    r0mem[PM2_R0_MEM_CONFIG >> 2] = 0xA6002021u;
    r0mem[PM2_R0_OUT_FIFO >> 2] = PM2_SYNC_TAG;
    busy = presenting = display_writes = copies_in = copies_out = bad_state = syncs = 0;
    sync_due = stale_words = stale_reads = 0;
    on_syncs = lost_told = 0;
    gwrites = 0;
    badbuf[0] = logbuf[0] = 0;
    pm2_dead = 0;
    pm2_fifo_forget();
    G.machine = GLOS_MACHINE_GPUWIN | GLOS_MACHINE_DESKTOP;
    G.vendor = 0x104C, G.device = 0x3D07, G.regs_bytes = 0x10000, G.engine = GLOS_GPU_ENGINE_OWNED, G.vram = VRAM;
    G.gpuwin = 1, G.listed_pm2 = 1;
    G.fmt = bpp == 32 ? fmt8888 : fmt565;
    G.surf_off = 0, G.surf_pitch = (unsigned)(pm2_width_pp((unsigned)sw, NULL) * (unsigned)(bpp / 8));
    G.surf_w = sw, G.surf_h = sh;
    G.heap_lo = (G.surf_pitch * (unsigned)sh + 4095u) & ~4095u;
    screen_base = 0;
    G.gen = 5, G.origin_x = 100, G.origin_y = 50;
    unsetenv("DGL_GLWIN");
    unsetenv("DGL_PM2_WINPITCH");
    CLEAR();
}

static rg_open opts(int w_, int h, int bpp, int depth)
{
    rg_open o;
    memset(&o, 0, sizeof o);
    o.width = w_, o.height = h, o.color_bits = bpp, o.depth_bits = depth, o.double_buffer = 1;
    o.on_sync = on_sync;
    return o;
}

/* The two rectangles of the window that show (another window over its lower left) */
static void two_rects(int ww, int wh)
{
    G.rects[0].x = G.origin_x, G.rects[0].y = G.origin_y, G.rects[0].w = ww, G.rects[0].h = wh / 2;
    G.rects[1].x = G.origin_x + ww / 3, G.rects[1].y = G.origin_y + wh / 2, G.rects[1].w = ww - ww / 3;
    G.rects[1].h = wh - wh / 2;
    G.n_rects = 2;
}

static const rg_device *open_win(int sw, int sh, int bpp, int ww, int wh, int depth, rg_opened *out)
{
    rg_open o = opts(ww, wh, bpp, depth);
    rg_opened tmp;
    fresh(sw, sh, bpp);
    two_rects(ww, wh);
    if (!out)
        out = &tmp;
    if (!d->window_ok())
        return NULL;
    return d->open_glos(&o, out) == 0 ? d : NULL;
}

static void test_preflight(void)
{
    /* No Permedia 2 in GLOS's list (another card's desktop): no DRAW_GPU at all */
    fresh(800, 600, 16);
    G.listed_pm2 = 0;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    CHECK_EQ(G.stat_calls, 1);
    /* No GLOS: nothing asked */
    fresh(800, 600, 16);
    G.machine = 0;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.stat_calls, 0);
    CHECK_EQ(G.gpu_calls, 0);
    /* DGL_GLWIN=soft: the software window, nothing claimed */
    fresh(800, 600, 16);
    setenv("DGL_GLWIN", "soft", 1);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    unsetenv("DGL_GLWIN");
    /* The CT6610 on an 800x600x16 desktop: yes, the claim; the layer's chip from DRAW_GPU, no register touched */
    fresh(800, 600, 16);
    G.app = 1;                                  /* (SDL's order: an app already) */
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(G.claims, 1);
    CHECK_EQ(pm2.device_id, 0x3D07);
    CHECK_EQ(pm2.bus, 0xFF);
    CHECK(pm2.r0 == r0mem && pm2.fb == vram);
    CHECK_EQ(pm2.vram_bytes, VRAM);
    CHECK_EQ(G.locks, 0);
    CHECK_EQ(gwrites, 0);
    CHECK_EQ(display_writes, 0);
    CHECK_EQ(d->window_ok(), 1);                /* (asked again: the same answer, no second DRAW_GPU) */
    CHECK_EQ(G.gpu_calls, 1);
    /* Each refusal: the software window, the card given back */
    fresh(800, 600, 16);
    G.vendor = 0x1002, G.device = 0x5960;       /* (a Permedia 2 on PCI, GLOS's desktop on another card) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.releases, 1);
    CHECK(strstr(rg_glwin_why(), "not the Permedia 2") != NULL);
    fresh(800, 600, 16);
    G.engine = 0;
    CHECK_EQ(d->window_ok(), 0);
    CHECK(strstr(rg_glwin_why(), "OWNED") != NULL);
    CHECK_EQ(G.releases, 1);
    fresh(800, 600, 16);
    G.regs_bytes = 0x4000;
    CHECK_EQ(d->window_ok(), 0);
    CHECK(strstr(rg_glwin_why(), "registers") != NULL);
    fresh(1400, 1050, 16);
    G.surf_pitch = 2800;                        /* (1400 pixels: not one of TI's widths) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK(strstr(rg_glwin_why(), "not the engine's") != NULL);
    fresh(800, 600, 16);
    G.fmt.bpp = 8, G.surf_pitch = 800;
    CHECK_EQ(d->window_ok(), 0);                /* (glwin.c's: 565 or x888) */
    CHECK_EQ(G.releases, 1);
    fresh(800, 600, 16);
    G.machine = GLOS_MACHINE_DESKTOP;           /* (no GPUWIN) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
}

/* The screen's pixel at (x, y), and the window's back buffer's */
static uint32_t px_at(uint32_t off, int pitch, int bpp, int x, int y)
{
    const uint8_t *p = vram + off + (uint32_t)y * (uint32_t)pitch + (uint32_t)x * (uint32_t)(bpp / 8);
    return bpp == 32 ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24
                     : (uint32_t)p[0] | (uint32_t)p[1] << 8;
}
static uint32_t pattern(int x, int y, int bpp)
{
    const uint32_t v = (uint32_t)x * 2654435761u ^ (uint32_t)y * 40503u ^ 0x1234567u;
    return bpp == 32 ? v : v & 0xFFFFu;
}

/* The back buffer filled by the CPU; then: inside the two rectangles the screen holds it, outside the sentinel */
static void fill_back(uint32_t off, int pitch, int bpp, int ww, int wh)
{
    int x, y, k;
    for (y = 0; y < wh; y++)
        for (x = 0; x < ww; x++) {
            const uint32_t v = pattern(x, y, bpp);
            for (k = 0; k < bpp / 8; k++)
                vram[off + (uint32_t)y * (uint32_t)pitch + (uint32_t)x * (uint32_t)(bpp / 8) + (uint32_t)k] =
                    (uint8_t)(v >> (8 * k));
        }
}
static int screen_right(uint32_t pitch, int bpp)
{
    int x, y, n, wrong = 0;
    for (y = 0; y < G.surf_h; y++)
        for (x = 0; x < G.surf_w; x++) {
            int in = 0;
            for (n = 0; n < (int)G.n_rects; n++)
                if (x >= G.rects[n].x && x < G.rects[n].x + G.rects[n].w && y >= G.rects[n].y &&
                    y < G.rects[n].y + G.rects[n].h)
                    in = 1;
            if (in ? px_at(0, (int)pitch, bpp, x, y) != pattern(x - G.origin_x, y - G.origin_y, bpp)
                   : px_at(0, (int)pitch, bpp, x, y) != (bpp == 32 ? 0x5A5A5A5Au : 0x5A5Au))
                wrong++;
        }
    return wrong;
}

static void test_open(void)
{
    rg_opened out;
    uint32_t colour;
    if (!open_win(800, 600, 16, 640, 480, 16, &out)) {
        CHECK(0);
        return;
    }
    /* the blocks: front, back, the localbuffer, the heap, at 640 pixels (TI's width), 16 bits */
    CHECK_EQ(rg_pm2.pitch_px, 640);
    CHECK_EQ(rg_pm2.pitch_bytes, 1280);
    colour = 640u * 480u * 2u;
    CHECK_EQ(rg_pm2.front_off, G.heap_lo);
    CHECK_EQ(rg_pm2.back_off, rg_pm2.front_off + colour);
    CHECK_EQ(rg_pm2.z_off, rg_pm2.back_off + colour);
    CHECK_EQ(rg_pm2.heap_off, rg_pm2.z_off + 640u * 480u * 2u);
    CHECK_EQ(rg_pm2.heap_end, VRAM);            /* (the rest of the 4 MB: 1.32 MB of textures) */
    CHECK_EQ(rg_pm2.depth_bits, 16);
    CHECK_EQ(rg_pm2.double_buffer, 1);
    CHECK(rg_pm2.active);
    CHECK_EQ(out.width, 640);
    CHECK_EQ(out.pitch_px, 640);
    CHECK_EQ(out.double_buffer, 1);
    CHECK_EQ(out.depth_bits, 16);
    CHECK_EQ(out.color_bits, 16);
    CHECK_EQ(out.mem_start, rg_pm2.heap_off);
    CHECK_EQ(out.mem_end, VRAM);
    CHECK_EQ(out.window, WINDOW);
    /* cleared by the engine: both colour buffers black, the localbuffer at its farthest */
    CHECK_EQ(px_at(rg_pm2.front_off, 1280, 16, 639, 479), 0);
    CHECK_EQ(px_at(rg_pm2.back_off, 1280, 16, 0, 0), 0);
    CHECK_EQ(px_at(rg_pm2.z_off, 1280, 16, 320, 240), 0xFFFF);
    CHECK_EQ(px_at(rg_pm2.z_off, 1280, 16, 639, 479), 0xFFFF);
    CHECK_EQ(pm2.fifo_idle, 258);
    CHECK_EQ(stale_reads, 0u);                  /* (the output FIFO empty: nothing read out, nothing said) */
    CHECK(strstr(logbuf, "output FIFO") == NULL);
    /* the first present: the cleared front in the two rectangles; END by GLOS's rules; quiet */
    CHECK_EQ(G.ends, 1);
    CHECK_EQ(G.end_front, rg_pm2.front_off);
    CHECK_EQ(G.end_pitch, 1280);
    CHECK_EQ(G.end_errors, 0);
    CHECK_EQ(copies_in, 2 * 240);               /* (two rectangles, a row each: another width than the screen's) */
    CHECK_EQ(copies_out, 0);
    CHECK_EQ(bad_state, 0);
    CHECK_EQ(px_at(0, 1600, 16, 100, 50), 0);
    CHECK_EQ(px_at(0, 1600, 16, 99, 50), 0x5A5A);
    CHECK_EQ(G.calls_in_present, 0);
    CHECK_EQ(display_writes, 0);
    if (display_writes)
        printf("  writes: %s\n", badbuf);
    CHECK(rg_lock.on);
    CHECK_EQ(*rg_lock.quiet, 1u);
    CHECK(strstr(logbuf, "DGL-GLWIN 640x480x16") != NULL);
    d->close();
    CHECK_EQ(G.nlive, 0);
    CHECK_EQ(G.window_open, 0);
    CHECK(!rg_lock.on);
    /* stencil asked for: Z15 and the stencil's bit, the localbuffer 7FFFh */
    {
        rg_open o = opts(320, 240, 16, 16);
        o.stencil_bits = 8;
        fresh(800, 600, 16);
        CHECK_EQ(d->window_ok(), 1);
        CHECK_EQ(d->open_glos(&o, &out), 0);
        CHECK_EQ(out.depth_bits, 15);
        CHECK_EQ(out.stencil_bits, 1);
        CHECK_EQ(px_at(rg_pm2.z_off, 640, 16, 5, 5), 0x7FFF);
        d->close();
    }
}

/* A swap of a w x h x bpp window on an sw x sh x bpp desktop: the 3D state on first (depth, dither, blend, a scissor,
   a write mask: none of it may touch the copies), the finished buffer's pattern into the screen through the two
   rectangles alone, the 3D state put back, the order of things, END's block */
static void swap_case(int sw, int sh, int bpp, int ww, int wh, int want_pitch_px, int rows_each)
{
    uint32_t back, front, depth_mode, dither_mode, blend_mode, dda;
    int r;
    char want[64];
    if (!open_win(sw, sh, bpp, ww, wh, 16, NULL)) {
        CHECK(0);
        return;
    }
    CHECK_EQ(rg_pm2.pitch_px, want_pitch_px);
    (void)pm2_3d_target(rg_pm2_color_off(0), rg_pm2.pitch_px, bpp, ww, wh);
    (void)pm2_3d_zbuf(rg_pm2.z_off, rg_pm2.pitch_px, 0);
    pm2_3d_depth(1, PM2_Z_LESS, 1);
    pm2_3d_dither(bpp == 16);
    pm2_3d_blend(1, PM2_BLEND_TI_BLEND);
    pm2_3d_write_mask(0x00FF00FFu);
    CHECK_EQ(pm2_3d_begin(), 0);
    pm2_3d_clip(10, 10, 20, 20);
    depth_mode = GR(PM2_DEPTH_MODE), dither_mode = GR(PM2_DITHER_MODE), blend_mode = GR(PM2_ALPHA_BLEND_MODE);
    dda = GR(PM2_COLOR_DDA_MODE);
    CHECK(depth_mode != 0 && blend_mode != 0 && dda != 0);
    back = rg_pm2_color_off(0), front = rg_pm2_color_off(1);
    fill_back(back, rg_pm2.pitch_bytes, bpp, ww, wh);
    copies_in = copies_out = 0;
    CLEAR();
    r = d->swap(1);
    CHECK_EQ(r, RG_SWAP_TARGET);
    /* drained before BEGIN; the copies; the Sync; END naming the presented block */
    snprintf(want, sizeof want, "sync END %x", (unsigned)back);
    CHECK(strncmp(ev, "sync BEGIN sync END", 19) == 0);
    CHECK(strstr(ev, want) != NULL);
    if (strncmp(ev, "sync BEGIN sync END", 19))
        printf("  got: %s\n", ev);
    CHECK_EQ(copies_in, rows_each ? (wh / 2) + (wh - wh / 2) : 2);
    CHECK_EQ(copies_out, 0);
    CHECK_EQ(bad_state, 0);
    if (bad_state)
        printf("  state: %s\n", badbuf);
    CHECK_EQ(screen_right(G.surf_pitch, bpp), 0);
    CHECK_EQ(G.end_front, back);
    CHECK_EQ(G.end_pitch, (unsigned)rg_pm2.pitch_bytes);
    CHECK_EQ(G.end_errors, 0);
    CHECK_EQ(G.calls_in_present, 0);
    /* the 3D state as it was (pm2_3d_begin after the copies), the buffers exchanged, quiet */
    CHECK_EQ(GR(PM2_DEPTH_MODE), depth_mode);
    CHECK_EQ(GR(PM2_DITHER_MODE), dither_mode);
    CHECK_EQ(GR(PM2_ALPHA_BLEND_MODE), blend_mode);
    CHECK_EQ(GR(PM2_COLOR_DDA_MODE), dda);
    CHECK_EQ(GR(PM2_SCISSOR_MODE), 1);
    CHECK_EQ(GR(PM2_FB_HARD_WRITE_MASK), 0x00FF00FFu);
    CHECK_EQ(rg_pm2_color_off(1), back);
    CHECK_EQ(rg_pm2_color_off(0), front);
    CHECK_EQ(*rg_lock.quiet, 1u);
    CHECK_EQ(display_writes, 0);
    CHECK_EQ(on_syncs, 1);                      /* (the drain's) */
    CHECK_EQ(lost_told, 0);
    d->close();
}

static void test_swaps(void)
{
    swap_case(800, 600, 16, 640, 480, 640, 1);  /* (640 against 800: a rectangle a row, packed) */
    swap_case(800, 600, 16, 400, 300, 416, 1);  /* (400: TI's 416) */
    swap_case(640, 480, 16, 512, 384, 512, 1);
    swap_case(1024, 768, 16, 640, 480, 640, 1);
    swap_case(800, 600, 32, 320, 240, 320, 1);  /* (32 bits: a pixel at a time) */
    swap_case(640, 480, 32, 400, 300, 416, 1);
}

/* DGL_PM2_WINPITCH=screen: the window's rows the desktop's, each rectangle one copy */
static void test_screen_pitch(void)
{
    rg_open o = opts(640, 480, 16, 16);
    rg_opened out;
    fresh(800, 600, 16);
    two_rects(640, 480);
    setenv("DGL_PM2_WINPITCH", "screen", 1);
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(d->open_glos(&o, &out), 0);
    CHECK_EQ(rg_pm2.pitch_px, 800);
    CHECK_EQ(out.pitch_px, 800);
    fill_back(rg_pm2_color_off(0), rg_pm2.pitch_bytes, 16, 640, 480);
    copies_in = 0;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(copies_in, 2);
    CHECK_EQ(screen_right(G.surf_pitch, 16), 0);
    CHECK_EQ(G.end_errors, 0);
    unsetenv("DGL_PM2_WINPITCH");
    d->close();
}

static void test_refused_obscured(void)
{
    if (!open_win(800, 600, 16, 320, 240, 16, NULL)) {
        CHECK(0);
        return;
    }
    /* BEGIN refused (GLOS on the screen): no copy, END outside a present naming the front */
    G.begin_err = GLOS_E_REFUSED;
    copies_in = copies_out = 0;
    G.ends_outside = 0;
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(copies_in + copies_out, 0);
    CHECK_EQ(G.ends_outside, 1);
    CHECK_EQ(G.end_gen, 0);
    CHECK_EQ(G.end_errors, 0);
    CHECK_EQ(*rg_lock.quiet, 1u);
    /* OBSCURED: no copy, END */
    G.begin_err = 0;
    G.flags = GLOS_PRESENT_OBSCURED;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(copies_in + copies_out, 0);
    CHECK_EQ(G.ends_outside, 2);
    CHECK_EQ(G.end_gen, 5);
    CHECK_EQ(*rg_lock.quiet, 1u);
    /* shown again: copies */
    G.flags = 0;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(copies_in, 240);
    d->close();
}

static void test_takes(void)
{
    uint32_t depth_mode;
    unsigned long before;
    int skipped;
    if (!open_win(800, 600, 16, 320, 240, 16, NULL)) {
        CHECK(0);
        return;
    }
    (void)pm2_3d_zbuf(rg_pm2.z_off, rg_pm2.pitch_px, 0);
    pm2_3d_depth(1, PM2_Z_LEQUAL, 1);
    CHECK_EQ(pm2_3d_begin(), 0);
    depth_mode = GR(PM2_DEPTH_MODE);
    /* A take inside END (GLOS's safe point): renewed as END returns - the state sent again, the back end told once,
       this frame presented (nothing was drawn across the take), the next one too */
    G.take_in_end = 1;
    copies_in = 0;
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_ENGINE);
    CHECK_EQ(G.takes, 1);
    CHECK_EQ(w.renews, 1u);
    CHECK_EQ(lost_told, 1);
    CHECK_EQ(copies_in, 240);
    CHECK_EQ(GR(PM2_DEPTH_MODE), depth_mode);  /* (the soft reset zeroed it: sent again) */
    CHECK(strstr(ev, "TAKE") && strstr(ev, "LOST"));
    CHECK(strstr(ev, "TAKE") < strstr(ev, "LOST"));
    CHECK_EQ(rg_pm2_glwin_blocks_lost(), 0);    /* (said once) */
    CHECK_EQ(*rg_lock.quiet, 1u);
    copies_in = 0;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(copies_in, 240);
    CHECK_EQ(w.skipped, 0u);
    /* A take between frames (a session while the program drew): the swap presents nothing, the back end told */
    glos_take(0);
    share.held = 0;
    copies_in = 0;
    G.ends = 0;
    skipped = (int)w.skipped;
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_ENGINE);
    CHECK_EQ(copies_in, 0);
    CHECK_EQ(G.ends, 0);                        /* (no BEGIN, no END: nothing of this frame's) */
    CHECK_EQ((int)w.skipped, skipped + 1);
    CHECK_EQ(lost_told, 2);
    CHECK_EQ(GR(PM2_DEPTH_MODE), depth_mode);
    copies_in = 0;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);       /* (the next frame shown) */
    CHECK_EQ(copies_in, 240);
    /* A take found by the drain (the front end's sync, mid-frame): told at once, the frame not shown; the take left two
       words in the output FIFO (a program killed between its Sync and the tag's read): read out at the renew, said */
    glos_take(0);
    share.held = 0;
    stale_words = 2, stale_reads = 0;
    CHECK_EQ(d->sync(), 0);
    CHECK_EQ(lost_told, 3);
    CHECK_EQ(stale_words, 0u);
    CHECK_EQ(stale_reads, 2u);
    CHECK(strstr(logbuf, "DGL-PM2 window: 2 words left in the output FIFO read out at the GPU lock's return") != NULL);
    copies_in = 0;
    CHECK_EQ(d->swap(1), RG_SWAP_ENGINE);
    CHECK_EQ(copies_in, 0);
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(copies_in, 240);
    /* A take that leaves the engine stuck (GLOS's settle: DEAD): nothing more written, not quiet */
    glos_take(1);
    share.held = 0;
    before = gwrites;
    *rg_lock.quiet = 0;
    CHECK_EQ(d->swap(1), RG_SWAP_ENGINE);
    CHECK(pm2_dead);
    CHECK_EQ(gwrites, before);
    CHECK_EQ(d->sync(), -1);
    CHECK_EQ(d->swap(1), RG_SWAP_ENGINE);       /* (BEGIN, no copy: the device refuses it, END; the take's word not
                                                   delivered, no sync: the back end's stop ends the program) */
    CHECK_EQ(gwrites, before);
    CHECK_EQ(*rg_lock.quiet, 0u);
    CHECK_EQ(display_writes, 0);
    busy = 0;
    d->close();
    CHECK_EQ(G.nlive, 0);
    CHECK_EQ(G.calls_in_present, 0);
}

/* A program killed between its Sync and the tag's read (bench E, 2026-12-24: GLOS's glos kill of a windowed
   TEXCUBE): its tag left in the output FIFO, read out at the attach (the engine idle) before the clears' Sync, said
   once; every Sync after it then takes its own word (the drain and the fence each one) */
static void test_killed_tag(void)
{
    rg_open o = opts(320, 240, 16, 16);
    rg_opened out;
    unsigned before;
    fresh(800, 600, 16);
    two_rects(320, 240);
    stale_words = 1;
    CHECK(d->window_ok());
    CHECK_EQ(d->open_glos(&o, &out), 0);
    CHECK_EQ(stale_words, 0u);
    CHECK_EQ(stale_reads, 1u);
    CHECK(strstr(logbuf, "DGL-PM2 window: 1 words left in the output FIFO read out at the attach (a killed program's "
                         "Sync tag)") != NULL);
    before = syncs;
    CHECK_EQ(d->sync(), 0);                     /* (the drain: its own word, nothing more read out) */
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(syncs, before + 3u);               /* (the drain, the present's drain, the fence) */
    CHECK_EQ(stale_reads, 1u);
    /* the engine busy at a look: nothing read out (-1), the words left for an idle look */
    stale_words = 1, busy = 1;
    CHECK_EQ(pm2_out_fifo_drop(0), -1);
    CHECK_EQ(stale_words, 1u);
    busy = 0;
    CHECK_EQ(pm2_out_fifo_drop(0), 1);
    CHECK_EQ(pm2_out_fifo_drop(0), 0);
    d->close();
    CHECK_EQ(G.nlive, 0);
}

/* 4 MB: what fits beside the desktop's screen */
static void test_vram(void)
{
    rg_opened out;
    rg_open o;
    /* 640x480x16 on an 800x600x16 desktop: double-buffered, 1.32 MB of textures */
    if (open_win(800, 600, 16, 640, 480, 16, &out)) {
        CHECK_EQ(out.double_buffer, 1);
        CHECK(rg_pm2.back_off != rg_pm2.front_off);
        CHECK(out.mem_end - out.mem_start >= 1300u * 1024u);
        CHECK(strstr(logbuf, "one colour block") == NULL);
        d->close();
    } else
        CHECK(0);
    /* 640x480x32 on an 800x600x32 desktop (1.92 MB of screen): the colour buffer once, not twice beside the
       localbuffer and 256 KB of textures: drawn and presented from one block, the context double-buffered still */
    if (open_win(800, 600, 32, 640, 480, 16, &out)) {
        CHECK_EQ(out.double_buffer, 1);
        CHECK_EQ(rg_pm2.front_off, rg_pm2.back_off);
        CHECK_EQ(G.nlive, 3);                   /* (front, localbuffer, heap: the trial's blocks given back) */
        CHECK(out.mem_end - out.mem_start >= 256u * 1024u);
        CHECK(strstr(logbuf, "one colour block") != NULL);
        fill_back(rg_pm2_color_off(0), rg_pm2.pitch_bytes, 32, 640, 480);
        copies_in = 0;
        CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
        CHECK_EQ(copies_in, 480);
        CHECK_EQ(screen_right(G.surf_pitch, 32), 0);
        CHECK_EQ(G.end_front, rg_pm2.front_off);
        CHECK_EQ(G.end_errors, 0);
        d->close();
        CHECK_EQ(G.nlive, 0);
    } else
        CHECK(0);
    /* 640x480x32 on a 1024x768x32 desktop (3 MB of screen): not even once - no window, the card given back */
    fresh(1024, 768, 32);
    o = opts(640, 480, 32, 16);
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(d->open_glos(&o, &out), -1);
    CHECK(strstr(rg_error(), "no VRAM") != NULL);
    CHECK_EQ(G.releases, 1);
    CHECK_EQ(G.nlive, 0);
    CHECK_EQ(display_writes, 0);
    /* ... and 320x240x32 there: fits */
    if (open_win(1024, 768, 32, 320, 240, 16, &out)) {
        CHECK_EQ(out.double_buffer, 1);
        CHECK(rg_pm2.back_off != rg_pm2.front_off);
        d->close();
    } else
        CHECK(0);
}

/* The attach's refusals: a busy engine, an aperture not the standard view */
static void test_attach_refusals(void)
{
    rg_open o = opts(320, 240, 16, 16);
    rg_opened out;
    fresh(800, 600, 16);
    CHECK_EQ(d->window_ok(), 1);
    busy = 1;
    CHECK_EQ(d->open_glos(&o, &out), -1);
    CHECK(strstr(rg_error(), "busy") != NULL);
    CHECK_EQ(gwrites, 0);
    CHECK_EQ(G.releases, 1);
    CHECK_EQ(G.nlive, 0);
    busy = 0;
    fresh(800, 600, 16);
    CHECK_EQ(d->window_ok(), 1);
    r0mem[PM2_R0_APERTURE_ONE >> 2] = 0x2;      /* (packed 16-bit) */
    CHECK_EQ(d->open_glos(&o, &out), -1);
    CHECK(strstr(rg_error(), "aperture") != NULL);
    CHECK_EQ(gwrites, 2);                       /* (glwin.c's close: one Sync to the idle engine, nothing drawn) */
    CHECK_EQ(syncs, 1);
}

/* Every entry that touches the engine takes the lock first; the read-back through GLOS's view */
static void test_lock_and_read(void)
{
    uint8_t px[8 * 4];
    if (!open_win(800, 600, 16, 320, 240, 16, NULL)) {
        CHECK(0);
        return;
    }
    share.held = 0;
    CLEAR();
    CHECK_EQ(d->sync(), 0);
    CHECK(strncmp(ev, "LOCK", 4) == 0);
    share.held = 0;
    CLEAR();
    (void)d->idle();
    CHECK(strncmp(ev, "LOCK", 4) == 0);
    share.held = 0;
    CLEAR();
    (void)d->swap(1);
    CHECK(strncmp(ev, "LOCK", 4) == 0);
    vram[rg_pm2_color_off(1) + 2 * 640 + 3 * 2] = 0x1F;     /* (the front's (3, 2): blue) */
    vram[rg_pm2_color_off(1) + 2 * 640 + 3 * 2 + 1] = 0x00;
    share.held = 0;
    CLEAR();
    CHECK_EQ(d->read(1, 0, 2, 8, 1, px, 32), 0);
    CHECK(strncmp(ev, "LOCK", 4) == 0);
    CHECK(px[12] == 0 && px[13] == 0 && px[14] == 255 && px[15] == 255);
    d->close();
}

static void test_modes(void)
{
    rg_mode m[16];
    int n, i, k = 0;
    fresh(800, 600, 16);
    n = d->window_modes(m, 16);
    CHECK(n >= 5);
    for (i = 0; i < n && i < 16; i++) {
        CHECK((int)pm2_width_pp((unsigned)m[i].width, NULL) == m[i].pitch_px);
        CHECK(m[i].width <= 792 && m[i].height <= 570);
        CHECK_EQ(m[i].color_bits, 16);
        if (m[i].width == 400)
            k = m[i].pitch_px;
    }
    CHECK_EQ(k, 416);
    rg_glwin_close(1);
}

int unit_main(void)
{
    vram = (uint8_t *)calloc(1, VRAM);
    if (!vram)
        return 1;
    rg_set_log(logline);
    test_preflight();
    test_open();
    test_swaps();
    test_screen_pitch();
    test_refused_obscured();
    test_takes();
    test_killed_tag();
    test_vram();
    test_attach_refusals();
    test_lock_and_read();
    test_modes();
    rg_glwin_close(1);
    if (getenv("UNIT_VERBOSE"))
        printf("%s", logbuf);
    free(vram);
    return 0;
}

#endif
