/* test_glwin.c - the present path every device shares (hal/src/rg/glwin.c; the windowed-GL plan, W0-W1; GLOS's
 * docs/v1/glwin-api.md) against a fake GLOS and a fake device: the pre-flight and the open (the blocks in the screen's
 * format), a swap's order (the drain before BEGIN, nothing but the device's copies and fence between BEGIN and END,
 * END naming the block just presented), OBSCURED, PRESENT_SAME, GLOS_E_ROOM's retry, END outside a present after any
 * refused BEGIN (GLOS's CPU fills the window from the front: every card's fallback; GLOS_E_NO_GPU after a depth change),
 * `lost` and the device's resync, the lock moving inside BEGIN, the close giving everything back, and each refusal
 * that sends the program to the software window. GLOS's calls are this file's (glos.c built with RG_GLOS_FAKE keeps
 * only the lock's slow path, rg_gpu_slow, which is under test too). */
#include "unit.h"
#include "rg/glwin.h"
#include <stdint.h>
#include <stdlib.h>

#if !defined(RG_GLOS_CALLS) || !defined(GLOS_DRAW_PRESENT_BEGIN)

int unit_main(void)
{
    printf("test_glwin: SKIP (no GLOS header with API 2.28's present: GLOS's checkout in config.mk)\n");
    return 0;
}

#else

/* ---- The event log: GLOS's calls and the device's work, in order ---------- */
static char ev[4096];
static void note(const char *s)
{
    if (strlen(ev) + strlen(s) + 2 < sizeof ev) {
        if (ev[0])
            strcat(ev, " ");
        strcat(ev, s);
    }
}

/* ---- The fake GLOS -------------------------------------------------------- */
#define WINDOW 77u
static struct glos_gpu_share share;
static uint8_t regs[64], vram_view[16];
static struct {
    unsigned machine;
    int listed;                         /* VERSION lists DRAW 12 and 13 */
    int init_err, init_why, gpu_err, gpuwin, win_err;
    unsigned vendor;
    struct glos_format fmt;
    unsigned surf_off, surf_pitch;
    int surf_w, surf_h;
    unsigned vram_blocks;               /* how many blocks it will lend */
    unsigned next_off, live[8], nlive;
    int window_open, shows, locks, unlocks, winvrams, releases;
    int gpu_held;                       /* DRAW_GPU's hold: from its yes until GLOS_GPU_RELEASE */
    unsigned gpuwin_in;                 /* what the last DRAW_GPU asked: 1 the present path, 0 the engine alone */
    unsigned size_in;                   /* ... at what size */
    unsigned engine;                    /* (W1b) its answer's engine: 1 GLOS_GPU_ENGINE_OWNED */
    int old_kernel;                     /* a GLOS before the engine field: its 2.28 size answered, no more */
    int claims;                         /* DRAW_GPUs granted the present path */
    /* BEGIN's answers */
    unsigned gen, flags;
    int origin_x, origin_y;
    struct glos_rect_xywh rects[300];
    unsigned cap;                       /* GLOS's most rectangles (256; 0: none) */
    unsigned n_rects;
    int begin_err, room_always, take_lock_in_begin;
    unsigned gen_in, room_in;           /* what the last BEGIN was given */
    int presenting;                     /* a present open (BEGIN without OBSCURED or ROOM, until END) */
    int calls_in_present;               /* GLOS calls other than END while it was */
    unsigned end_gen, end_front, end_pitch, ends, ends_outside;
    unsigned winvram_off;
    /* (W5) SYS STAT's PCI list: its records (each `stride` bytes: GLOS's own size, a later GLOS's larger), the room it
       fills before GLOS_E_ROOM, an error instead, the calls */
    struct { unsigned char bus, dev, fn, cls, sub; unsigned short vendor, device; } pci[8];
    unsigned npci, pci_stride;
    int pci_err, pci_calls;
} G;

/* The clock (sys_time_us): 10 us a reading, so every timed step of a present takes some */
static uint32_t clk;
uint32_t sys_time_us(void) { return clk += 10u; }

/* DS offsets: tokens for the pointers glwin.c gives (a 64-bit host's pointers don't fit GLOS's 32-bit fields) */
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
    return linear == 0x1000 ? (void *)regs : linear == 0x2000 ? (void *)vram_view : linear == 0x3000 ? (void *)&share
         : NULL;
}
int rg_glos_full(unsigned glos_flags, int w, int h) { (void)glos_flags, (void)w, (void)h; return 0; }

int rg_glos_call(unsigned fn, void *s)
{
    unsigned i;
    if (G.presenting && fn != GLOS_DRAW_PRESENT_END) {
        G.calls_in_present++;
        return GLOS_E_REFUSED;
    }
    if (fn == GLOS_CORE_VERSION) {
        struct glos_version *v = s;
        v->major = GLOS_MAJOR, v->minor = 24, v->machine = G.machine;
        if (G.listed) {
            v->functions[GLOS_AREA_DRAW][0] |= 1u << 12;
            v->functions[GLOS_AREA_DRAW][0] |= 1u << 13;
        }
        note("VERSION");
        return 0;
    }
    if (fn == GLOS_SYS_STAT) {                  /* (W5: the PCI list, records of pci_stride bytes) */
        struct glos_sys_stat *q = s;
        unsigned char *out = ds_ptr(q->buffer);
        const unsigned st = G.pci_stride ? G.pci_stride : (unsigned)sizeof(struct glos_sys_pci);
        unsigned n = 0;
        G.pci_calls++;
        note("STAT");
        if (G.pci_err)
            return G.pci_err;
        if (q->kind != GLOS_STAT_PCI || !out)
            return GLOS_E_ARGUMENT;
        for (i = 0; i < G.npci; i++) {
            struct glos_sys_pci e;
            if ((n + 1) * st > q->room) {
                q->length = G.npci * st;
                q->count = n;
                return GLOS_E_ROOM;
            }
            memset(out + n * st, 0xEE, st);
            memset(&e, 0, sizeof e);
            e.size = st;
            e.bus = G.pci[i].bus, e.dev = G.pci[i].dev, e.fn = G.pci[i].fn, e.irq = 0xFF;
            e.class_code = G.pci[i].cls, e.subclass = G.pci[i].sub;
            e.vendor = G.pci[i].vendor, e.device = G.pci[i].device;
            memcpy(out + n * st, &e, sizeof e);
            n++;
        }
        q->length = n * st;
        q->count = n;
        return 0;
    }
    if (fn == GLOS_CORE_INIT) {
        ((struct glos_init *)s)->why = (unsigned)G.init_why;
        note("INIT");
        return G.init_err;
    }
    if (fn == GLOS_DRAW_GPU) {
        struct glos_gpu *g = s;
        unsigned ask;
        note("GPU");
        if (g->size < 100)
            return GLOS_E_ARGUMENT;
        G.size_in = g->size;
        ask = g->gpuwin;
        G.gpuwin_in = ask;
        if (G.gpu_err)
            return G.gpu_err;
        g->device = 0x0525, g->revision = 3, g->vram = 32u << 20;
        g->regs = 0x1000, g->base = 0x2000, g->share = 0x3000;
        g->vendor = G.vendor, g->regs_bytes = 16384;
        g->surf_offset = G.surf_off, g->surf_pitch = G.surf_pitch, g->surf_w = G.surf_w, g->surf_h = G.surf_h;
        g->surf_format = G.fmt;
        g->gpuwin = ask == 1 && G.gpuwin;      /* (the claim is explicit: asked with gpuwin 1, else the engine alone) */
        G.claims += (int)g->gpuwin;
        G.gpu_held = 1;
        if (g->size >= 104 && !G.old_kernel)
            memcpy((unsigned char *)g + 100, &G.engine, 4);     /* (W1b's engine, at the 2.28 structure's end) */
        return 0;
    }
    if (fn == GLOS_WIN_CREATE) {
        note("WIN");
        if (G.win_err)
            return G.win_err;
        ((struct glos_win_create *)s)->handle = WINDOW;
        G.window_open = 1;
        return 0;
    }
    if (fn == GLOS_WIN_SHOW) {
        G.shows++;
        return 0;
    }
    if (fn == GLOS_CORE_CLOSE) {
        note("CLOSE");
        if (((struct glos_close *)s)->handle == WINDOW)
            G.window_open = 0;
        return 0;
    }
    if (fn == GLOS_DRAW_VRAM) {
        struct glos_vram *v = s;
        if (v->op == 1) {
            note("FREE");
            for (i = 0; i < G.nlive; i++)
                if (G.live[i] == v->offset) {
                    G.live[i] = G.live[--G.nlive];
                    return 0;
                }
            return GLOS_E_ARGUMENT;
        }
        note("VRAM");
        if (!G.vram_blocks || G.nlive == 8 || v->align < 4096)
            return GLOS_E_MEMORY;
        G.vram_blocks--;
        v->offset = G.next_off;
        v->bytes = v->most ? v->most : v->least;
        G.next_off = (G.next_off + v->bytes + 4095u) & ~4095u;
        G.live[G.nlive++] = v->offset;
        return 0;
    }
    if (fn == GLOS_DRAW_GPU_LOCK) {
        note("LOCK");
        G.locks++;
        share.held = 1;
        return 0;
    }
    if (fn == GLOS_DRAW_GPU_UNLOCK) {
        if (s == (void *)(uintptr_t)1) {        /* (EBX 1, GLOS_GPU_RELEASE: the DRAW_GPU hold given back) */
            note("RELEASE");
            G.releases++;
            G.gpu_held = 0;
        } else {
            note("UNLOCK");
            G.unlocks++;
        }
        share.held = 0;
        return 0;
    }
    if (fn == GLOS_DRAW_WINVRAM) {
        note("WINVRAM");
        G.winvrams++;
        G.winvram_off = ((struct glos_winvram *)s)->offset;
        return 0;
    }
    if (fn == GLOS_DRAW_PRESENT_BEGIN) {
        struct glos_present_begin *b = s;
        note("BEGIN");
        G.gen_in = b->gen, G.room_in = b->room;
        if (G.begin_err)
            return G.begin_err;
        b->flags = G.flags;
        b->origin_x = G.origin_x, b->origin_y = G.origin_y;
        b->surf_offset = G.surf_off, b->surf_pitch = G.surf_pitch, b->surf_w = G.surf_w, b->surf_h = G.surf_h;
        b->surf_format = G.fmt;
        if (G.flags & GLOS_PRESENT_OBSCURED) {
            b->gen = G.gen, b->n_rects = 0;
            return 0;
        }
        if (G.room_always || G.n_rects > b->room || (G.cap && G.n_rects > G.cap)) {
            b->n_rects = G.room_always ? b->room + 1 : G.n_rects;
            return GLOS_E_ROOM;
        }
        if (b->gen == G.gen && b->gen)
            b->flags |= GLOS_PRESENT_SAME;      /* (the rectangles not written again) */
        else
            memcpy(ds_ptr(b->rects), G.rects, G.n_rects * sizeof G.rects[0]);
        b->gen = G.gen;
        b->n_rects = G.n_rects;
        G.presenting = 1;
        if (G.take_lock_in_begin)
            share.held = 0, share.lost++;       /* (a GLOS that broke the rule: the lock moved inside BEGIN) */
        return 0;
    }
    if (fn == GLOS_DRAW_PRESENT_END) {
        struct glos_present_end *e = s;
        note("END");
        if (!G.presenting)
            G.ends_outside++;                   /* (naming the front: GLOS fills the window from it) */
        G.presenting = 0;
        G.ends++;
        G.end_gen = e->gen, G.end_front = e->front_offset, G.end_pitch = e->front_pitch;
        return 0;
    }
    note("?");
    return GLOS_E_FUNCTION;
}

int rg_glos_win_create(void *w, unsigned glos_flags, int *full)
{
    (void)glos_flags, (void)full;
    return rg_glos_call(GLOS_WIN_CREATE, w);
}

/* ---- The fake device ------------------------------------------------------ */
static struct {
    int chip_ret, probe_ret, copy_ret, sync_ret;
    int in_flight;                      /* drawing queued and not finished */
    int resyncs, closes, copies, probes, bad_copies;
    rg_glwin_blocks b;
    int front_is_a, attached;
    struct { int x, y, w, h, dx, dy; uint32_t src; } copy[64];
} D;

static void d_resync(void) { D.resyncs++; note("RESYNC"); }
static void d_resync_owned(void) { D.resyncs++; note("RESYNC-OWNED"); }
static int d_present_copy(const rg_surface *src, const rg_screen *dst, int x, int y, int w, int h, int dx, int dy)
{
    int r = rg_present_format(src, dst);
    if (!w && !h) {
        D.probes++;
        return r ? r : D.probe_ret;
    }
    if (!G.presenting || D.in_flight)
        D.bad_copies++;                 /* (outside a present, or drawing still in flight) */
    note("COPY");
    if (D.copies < 64) {
        D.copy[D.copies].x = x, D.copy[D.copies].y = y, D.copy[D.copies].w = w, D.copy[D.copies].h = h;
        D.copy[D.copies].dx = dx, D.copy[D.copies].dy = dy, D.copy[D.copies].src = src->off;
    }
    D.copies++;
    return r ? r : D.copy_ret;
}
static int d_present_fence(void) { note("FENCE"); return 0; }
static const rg_win_hooks d_win = { d_resync, d_present_copy, d_present_fence, NULL };

static int d_surface(int which, rg_surface *s)
{
    if (!D.attached)
        return -1;
    s->off = (which == RG_SURF_FRONT) == D.front_is_a ? D.b.front_off : D.b.back_off;
    s->pitch_bytes = D.b.pitch_px * D.b.bpp / 8;
    s->bpp = D.b.bpp;
    s->width = D.b.width;
    s->height = D.b.height;
    return 0;
}
static int d_sync(void) { note("SYNC"); D.in_flight = 0; return D.sync_ret; }
static void d_close(void)
{
    D.closes++;
    D.attached = 0;
    rg_glwin_close(1);
}
static const rg_device d_dev = { .name = "fake", .surface = d_surface, .sync = d_sync, .close = d_close,
                                 .win = &d_win };

static int d_chip(const rg_glwin_gpu *g, int bpp)
{
    (void)bpp;
    if (D.chip_ret)
        rg_set_error("not this chip (%04x)", g->device);
    return D.chip_ret;
}
static int d_layout(const rg_open *o, int bpp, rg_glwin_layout *l)
{
    l->pitch_px = (o->width + 31) & ~31;
    l->depth_bytes = o->depth_bits ? (bpp == 32 ? 4 : 2) : 0;
    l->heap_least = 256u << 10, l->heap_most = 1u << 20;
    return 0;
}
static int d_attach(const rg_glwin_blocks *b, const rg_open *o, rg_opened *out)
{
    D.b = *b;
    D.front_is_a = 1;
    D.attached = 1;
    RG_GPU_ENTER();                     /* (as a device's engine_init: the lock taken) */
    out->width = o->width, out->height = o->height, out->color_bits = b->bpp;
    return 0;
}
static const rg_glwin_dev dev = { &d_dev, d_chip, d_layout, d_attach, d_resync_owned };

/* The device's swap: the finished frame presented, then front and back exchanged only if it was presented (not
   presented: the same back block drawn again, END having named the last frame presented: GLOS's fill source). */
static int last_shown;
static void swap(void)
{
    rg_surface s;
    d_surface(RG_SURF_BACK, &s);
    if ((last_shown = rg_glwin_present(&s)) != 0) {
        note("FLIP");
        D.front_is_a = !D.front_is_a;
    }
    RG_GPU_QUIET();
}

/* ---- Set-up --------------------------------------------------------------- */
static int lost_calls, warns;
static void on_lost(void) { lost_calls++; }
static void logger(const char *line) { if (!strncmp(line, "DGL-WARN", 8)) warns++; }

static void reset(int bpp)
{
    rg_glwin_close(1);
    memset(&G, 0, sizeof G);
    memset(&D, 0, sizeof D);
    memset(&share, 0, sizeof share);
    memset(&rg_lock, 0, sizeof rg_lock);
    rg_lock.on_lost = on_lost;
    lost_calls = warns = 0;
    G.machine = GLOS_MACHINE_GPUWIN | GLOS_MACHINE_DESKTOP;
    G.listed = 1;
    G.gpuwin = 1;
    G.vendor = 0x102B;
    G.vram_blocks = 8;
    G.next_off = 0x400000;
    G.surf_off = 0, G.surf_w = 1024, G.surf_h = 768;
    G.fmt.bpp = (unsigned)bpp;
    if (bpp == 32) {
        G.surf_pitch = 4096;
        G.fmt.rpos = 16, G.fmt.rsize = 8, G.fmt.gpos = 8, G.fmt.gsize = 8, G.fmt.bpos = 0, G.fmt.bsize = 8;
    } else {
        G.surf_pitch = 2048;
        G.fmt.rpos = 11, G.fmt.rsize = 5, G.fmt.gpos = 5, G.fmt.gsize = 6, G.fmt.bpos = 0, G.fmt.bsize = 5;
    }
    G.gen = 5;
    G.cap = 256;
    G.origin_x = 90, G.origin_y = 40;
    G.rects[0].x = 90, G.rects[0].y = 40, G.rects[0].w = 640, G.rects[0].h = 200;   /* (the window's top) */
    G.rects[1].x = 300, G.rects[1].y = 240, G.rects[1].w = 430, G.rects[1].h = 280; /* (right of a window over it) */
    G.n_rects = 2;
    ev[0] = 0;
}

static rg_open args(void)
{
    rg_open o;
    memset(&o, 0, sizeof o);
    o.width = 640, o.height = 480, o.double_buffer = 1, o.depth_bits = 16, o.color_bits = 16;
    return o;
}

static int open_ok(void)
{
    rg_open o = args();
    rg_opened out;
    return rg_glwin_open(&dev, &o, &out);
}

/* ---- The tests ------------------------------------------------------------ */

static void test_open(int bpp)
{
    rg_open o;
    rg_opened out;
    uint32_t colour = 640u * 480u * (unsigned)(bpp / 8), depth = 640u * 480u * (bpp == 32 ? 4u : 2u);
    reset(bpp);
    o = args();
    CHECK_EQ(rg_glwin_open(&dev, &o, &out), 0);
    CHECK(rg_glwin_on());
    /* the pre-flight, the window, the four blocks (front, back, depth, heap), the lock, the first present */
    CHECK_STR(ev, "VERSION INIT GPU WIN VRAM VRAM VRAM VRAM LOCK RESYNC FENCE BEGIN COPY COPY FENCE END");
    CHECK_EQ(G.nlive, 4);
    CHECK_EQ(D.b.bpp, bpp);                     /* the blocks in the screen's own format */
    CHECK_EQ(D.b.pitch_px, 640);
    CHECK_EQ(D.b.front_off, 0x400000);
    CHECK_EQ(D.b.back_off, (0x400000 + colour + 4095u) & ~4095u);
    CHECK_EQ(D.b.z_off, (D.b.back_off + colour + 4095u) & ~4095u);
    CHECK_EQ(D.b.heap_off, (D.b.z_off + depth + 4095u) & ~4095u);
    CHECK_EQ(D.b.heap_end, D.b.heap_off + (1u << 20));
    CHECK_EQ(out.window, WINDOW);
    CHECK_EQ(out.color_bits, bpp);
    CHECK_STR(out.fit, "window");
    CHECK(rg_lock.on && rg_lock.held == &share.held && rg_lock.resync == d_resync);
    CHECK_EQ(G.locks, 1);
    CHECK_EQ(D.resyncs, 1);                     /* (the first RG_GPU_ENTER resynchronises) */
    CHECK_EQ(D.probes, 1);                      /* (the copy's format and alignment checked on this screen) */
    CHECK_EQ(G.shows, 1);
    CHECK_EQ(G.end_front, D.b.front_off);       /* (the cleared front: GLOS's source for exposes from the start) */
    CHECK_EQ(G.room_in, 256);
    CHECK_EQ(G.gpuwin_in, 1);                   /* (DRAW_GPU asked for the present path) */
    CHECK_EQ(G.claims, 1);
    CHECK_EQ(G.end_pitch, 640u * (unsigned)(bpp / 8));
    CHECK_EQ(share.quiet, 1);
    CHECK_EQ(D.bad_copies, 0);
    CHECK_EQ(G.calls_in_present, 0);
}

static void test_swap_order(void)
{
    rg_glwin_stats st;
    uint32_t back;
    reset(16);
    CHECK_EQ(open_ok(), 0);
    back = D.b.back_off;
    ev[0] = 0;
    D.copies = 0;
    D.in_flight = 1;                            /* (the frame drawn, not finished) */
    swap();
    /* the drain before BEGIN; between BEGIN and END the copies and the fence alone; the flip after END */
    CHECK_STR(ev, "SYNC BEGIN COPY COPY FENCE END FLIP");
    CHECK_EQ(G.calls_in_present, 0);
    CHECK_EQ(D.bad_copies, 0);
    CHECK_EQ(G.gen_in, 5);                      /* (the generation the open's present saw) */
    CHECK_EQ(G.end_gen, 5);
    CHECK_EQ(G.end_front, back);                /* END names the block just presented */
    CHECK_EQ(G.end_pitch, 1280);
    /* each rectangle from the back block at (rect - origin) to the screen at the rectangle */
    CHECK(D.copy[0].src == back && D.copy[0].x == 0 && D.copy[0].y == 0 && D.copy[0].w == 640 && D.copy[0].h == 200);
    CHECK(D.copy[0].dx == 90 && D.copy[0].dy == 40);
    CHECK(D.copy[1].x == 210 && D.copy[1].y == 200 && D.copy[1].w == 430 && D.copy[1].h == 280);
    CHECK(D.copy[1].dx == 300 && D.copy[1].dy == 240);
    CHECK_EQ(share.quiet, 1);
    /* the next swap presents the other block */
    ev[0] = 0;
    swap();
    CHECK_EQ(G.end_front, D.b.front_off);
    rg_glwin_get_stats(&st);
    CHECK_EQ(st.presents, 3);
    CHECK_EQ(st.same, 2);                       /* (the generation unchanged: GLOS didn't write the rectangles again) */
    CHECK_EQ(st.rects, 6);
    /* each present timed (the open's too): the drain, BEGIN, the copies, the fence and END, their sum the whole */
    CHECK_EQ(st.timed, 3);
    CHECK(st.us_drain > 0 && st.us_begin > 0 && st.us_copy > 0 && st.us_fence > 0 && st.us_end > 0);
    CHECK_EQ(st.us_drain + st.us_begin + st.us_copy + st.us_fence + st.us_end, st.us_total);
    CHECK(st.us_max > 0 && st.us_max <= st.us_total);
}

static void test_same_and_gen(void)
{
    reset(16);
    CHECK_EQ(open_ok(), 0);
    /* GLOS's generation moves (a window moved over it): new rectangles, written, used */
    G.gen = 6;
    G.rects[0].x = 90, G.rects[0].y = 40, G.rects[0].w = 100, G.rects[0].h = 100;
    G.n_rects = 1;
    D.copies = 0;
    swap();
    CHECK_EQ(G.gen_in, 5);
    CHECK_EQ(D.copies, 1);
    CHECK_EQ(D.copy[0].w, 100);
    /* the same generation: GLOS says SAME and writes nothing; the rectangles held are used */
    G.rects[0].w = 999;                         /* (what GLOS would write, if it did) */
    D.copies = 0;
    swap();
    CHECK_EQ(G.gen_in, 6);
    CHECK_EQ(D.copies, 1);
    CHECK_EQ(D.copy[0].w, 100);
}

static void test_obscured(void)
{
    rg_glwin_stats st;
    reset(16);
    CHECK_EQ(open_ok(), 0);
    G.flags = GLOS_PRESENT_OBSCURED;
    ev[0] = 0;
    swap();
    CHECK_STR(ev, "SYNC BEGIN END");            /* no copies, no fence, no flip; END names the front shown */
    CHECK_EQ(G.end_front, D.b.front_off);       /* (the open's cleared frame: the last presented) */
    CHECK_EQ(last_shown, 0);
    rg_glwin_get_stats(&st);
    CHECK_EQ(st.obscured, 1);
    CHECK_EQ(st.timed, 2);                      /* (timed whatever BEGIN said; copies and fence the open's alone) */
    CHECK_EQ(st.us_drain + st.us_begin + st.us_copy + st.us_fence + st.us_end, st.us_total);
    /* shown again with PRESENT_AGAIN: the whole frame, as every present */
    G.flags = GLOS_PRESENT_AGAIN;
    G.gen = 7;
    D.copies = 0;
    swap();
    CHECK_EQ(D.copies, 2);
    rg_glwin_get_stats(&st);
    CHECK_EQ(st.again, 1);
}

static void test_room(void)
{
    rg_glwin_stats st;
    unsigned i;
    reset(16);
    CHECK_EQ(open_ok(), 0);
    /* 200 rectangles: room for 256 from the start, no retry */
    G.gen = 8;
    G.n_rects = 200;
    for (i = 0; i < 300; i++)
        G.rects[i].x = 90, G.rects[i].y = 40 + (int)(i % 48) * 10, G.rects[i].w = 640, G.rects[i].h = 10;
    ev[0] = 0;
    D.copies = 0;
    swap();
    CHECK(!strncmp(ev, "SYNC BEGIN COPY", 15));
    CHECK_EQ(G.room_in, 256);
    CHECK_EQ(D.copies, 200);
    /* more than GLOS's 256 (GLOS_E_ROOM whatever the room): grown once, BEGIN again, then END outside a present
       names the front and GLOS fills the window from it */
    G.gen = 9;
    G.n_rects = 300;
    G.ends_outside = 0;
    ev[0] = 0;
    warns = 0;
    D.copies = 0;
    swap();
    CHECK_STR(ev, "SYNC BEGIN BEGIN END FLIP"); /* (ROOM: GLOS's fill the picture: named and exchanged, as before) */
    CHECK(G.room_in >= 300);
    CHECK_EQ(G.gen_in, 0);                      /* (the second BEGIN holds no generation's rectangles) */
    CHECK_EQ(D.copies, 0);
    CHECK_EQ(G.ends_outside, 1);
    CHECK_EQ(G.end_front, D.b.front_off);       /* (the block just finished: the flip came after) */
    CHECK_EQ(G.end_gen, 0);                     /* (BEGIN's: none written with ROOM) */
    CHECK_EQ(G.winvrams, 0);
    CHECK_EQ(warns, 1);
    CHECK_EQ(G.calls_in_present, 0);
    rg_glwin_get_stats(&st);
    CHECK_EQ(st.room_grown, 1);
    CHECK_EQ(st.room_end, 1);
    /* the retry as a safety net (a GLOS answering more than 256 when there is room): all copied */
    G.cap = 0;
    G.gen = 10;
    ev[0] = 0;
    D.copies = 0;
    swap();
    CHECK(!strncmp(ev, "SYNC BEGIN COPY", 15));     /* (the grown buffer kept) */
    CHECK_EQ(D.copies, 300);
    CHECK_EQ(G.calls_in_present, 0);
}

/* BEGIN never waits: GLOS_E_REFUSED (the desktop mid-turn, GLOS on the screen, another present open) is as OBSCURED,
   END outside a present names the front (gen 0), counted, no line; BEGIN again next frame, the rectangles held still
   the generation's. */
static void test_refused(void)
{
    rg_glwin_stats st;
    reset(16);
    CHECK_EQ(open_ok(), 0);
    G.begin_err = GLOS_E_REFUSED;
    G.ends_outside = 0;
    warns = 0;
    ev[0] = 0;
    swap();
    swap();
    CHECK_STR(ev, "SYNC BEGIN END SYNC BEGIN END");     /* (no flip: the same back block drawn again) */
    CHECK_EQ(G.ends_outside, 2);
    CHECK_EQ(G.end_gen, 0);
    CHECK_EQ(G.end_front, D.b.front_off);       /* (the open's cleared frame, the last presented, both times) */
    CHECK_EQ(warns, 0);
    CHECK_EQ(share.quiet, 1);                   /* (quiet between frames: the device's swap's end) */
    rg_glwin_get_stats(&st);
    CHECK_EQ(st.refused, 2);
    CHECK_EQ(st.begin_errors, 0);
    G.begin_err = 0;
    D.copies = 0;
    ev[0] = 0;
    swap();
    CHECK_STR(ev, "SYNC BEGIN COPY COPY FENCE END FLIP");
    CHECK_EQ(G.gen_in, 5);                      /* (the generation held: GLOS may say SAME) */
    rg_glwin_get_stats(&st);
    CHECK_EQ(st.same, 1);
}

/* While BEGIN is refused (GLOS's desk filling the window from the front with the CPU: a move, an expose), the block
   END names is never drawn into: no exchange, the same back block each frame, END naming the last frame presented;
   the next present then shows the newest frame and exchanges. (p4cuda's 7600 GT, 2026-12-31: exchanging after every
   frame had the program drawing into the block GLOS read, its windows repainted with torn copies of it.) */
static void test_front_stable(void)
{
    rg_surface s;
    uint32_t shown, drawn;
    int i;
    reset(16);
    CHECK_EQ(open_ok(), 0);
    swap();                                     /* (one presented: the back block shown, exchanged) */
    CHECK_EQ(last_shown, 1);
    shown = G.end_front;
    d_surface(RG_SURF_BACK, &s);
    drawn = s.off;
    CHECK(drawn != shown);
    G.begin_err = GLOS_E_REFUSED;
    for (i = 0; i < 5; i++) {
        swap();
        CHECK_EQ(last_shown, 0);
        CHECK_EQ(G.end_front, shown);           /* END names the frame GLOS is filling from... */
        d_surface(RG_SURF_BACK, &s);
        CHECK_EQ(s.off, drawn);                 /* ...and the program keeps drawing elsewhere */
    }
    G.flags = GLOS_PRESENT_OBSCURED;            /* (OBSCURED the same) */
    G.begin_err = 0;
    swap();
    CHECK_EQ(last_shown, 0);
    CHECK_EQ(G.end_front, shown);
    G.flags = 0;
    D.copies = 0;
    swap();                                     /* accepted: the newest frame presented, named, exchanged */
    CHECK_EQ(last_shown, 1);
    CHECK(D.copies > 0);
    CHECK_EQ(G.end_front, drawn);
    d_surface(RG_SURF_BACK, &s);
    CHECK_EQ(s.off, shown);
}

static void test_lost(void)
{
    reset(16);
    CHECK_EQ(open_ok(), 0);
    /* someone else had the engine since (a session, GLOS's settle): resynchronised before BEGIN */
    share.held = 0;
    share.lost++;
    D.resyncs = 0;
    lost_calls = 0;
    ev[0] = 0;
    swap();
    CHECK(!strncmp(ev, "LOCK RESYNC SYNC BEGIN", 22));
    CHECK_EQ(D.resyncs, 1);
    CHECK_EQ(lost_calls, 1);                    /* (GL's state written again) */
    CHECK_EQ(rg_lock.resyncs, 2);
    /* the lock moving inside BEGIN (a GLOS breaking the rule): no copies, no GLOS call before END */
    G.take_lock_in_begin = 1;
    ev[0] = 0;
    D.copies = 0;
    swap();
    CHECK_STR(ev, "SYNC BEGIN END");            /* (not presented: no flip, END naming the last presented) */
    CHECK_EQ(D.copies, 0);
    CHECK_EQ(G.calls_in_present, 0);
    G.take_lock_in_begin = 0;
    ev[0] = 0;
    swap();                                     /* (the next swap: the lock taken again, resynchronised) */
    CHECK(!strncmp(ev, "LOCK RESYNC SYNC BEGIN COPY", 27));
    CHECK_EQ(G.gen_in, 0);                      /* (and the rectangles asked for again) */
}

static void test_begin_error(void)
{
    rg_glwin_stats st;
    reset(16);
    CHECK_EQ(open_ok(), 0);
    G.begin_err = GLOS_E_ARGUMENT;
    G.end_gen = 99;
    ev[0] = 0;
    swap();
    CHECK_STR(ev, "SYNC BEGIN END FLIP");       /* no present open: END outside it, gen 0, naming the front */
    CHECK_EQ(G.end_gen, 0);
    CHECK_EQ(G.end_front, D.b.back_off);        /* (the frame just finished) */
    CHECK_EQ(G.ends_outside, 1);
    rg_glwin_get_stats(&st);
    CHECK_EQ(st.begin_errors, 1);
}

/* The desktop's depth changed after the open: BEGIN says GLOS_E_NO_GPU (gpuwin 0); rendering goes on, each swap's END
   outside a present names the new front (in the old format: GLOS converts as it fills), said once; presents come back
   with GLOS's. */
static void test_depth_change(void)
{
    rg_glwin_stats st;
    reset(16);
    CHECK_EQ(open_ok(), 0);
    G.begin_err = GLOS_E_NO_GPU;
    G.ends_outside = 0;
    warns = 0;
    ev[0] = 0;
    swap();
    CHECK_STR(ev, "SYNC BEGIN END FLIP");
    CHECK_EQ(G.end_front, D.b.back_off);
    swap();
    CHECK_EQ(G.end_front, D.b.front_off);
    CHECK_EQ(G.ends_outside, 2);
    CHECK_EQ(warns, 1);
    CHECK(rg_glwin_on());
    CHECK_EQ(G.releases, 0);                    /* (not fatal: the card kept) */
    rg_glwin_get_stats(&st);
    CHECK_EQ(st.no_gpu, 2);
    CHECK_EQ(st.begin_errors, 0);
    G.begin_err = 0;
    D.copies = 0;
    ev[0] = 0;
    swap();
    CHECK_STR(ev, "SYNC BEGIN COPY COPY FENCE END FLIP");
    CHECK_EQ(G.gen_in, 0);                      /* (the rectangles asked for again) */
}

static void test_close(void)
{
    reset(16);
    CHECK_EQ(open_ok(), 0);
    ev[0] = 0;
    rg_glwin_close(1);
    /* the engine idle, then the blocks, the window and the lock given back */
    CHECK_STR(ev, "FENCE FREE FREE FREE FREE CLOSE UNLOCK");
    CHECK_EQ(G.nlive, 0);
    CHECK(!G.window_open);
    CHECK(!rg_lock.on);
    CHECK(!rg_glwin_on());
    rg_glwin_close(1);                          /* (twice: nothing) */
    CHECK_EQ(G.unlocks, 1);
    /* single-buffered: three blocks, the one colour buffer presented */
    reset(16);
    {
        rg_open o = args();
        rg_opened out;
        o.double_buffer = 0;
        CHECK_EQ(rg_glwin_open(&dev, &o, &out), 0);
        CHECK_EQ(G.nlive, 3);
        CHECK_EQ(D.b.back_off, D.b.front_off);
        swap();
        CHECK_EQ(G.end_front, D.b.front_off);
    }
}

/* Each refusal: RG_GLWIN_SOFT, nothing left open (no blocks, no window, no lock), the reason kept, asked again the
   same answer without asking GLOS again. */
static void refused(const char *what, const char *why_has)
{
    rg_open o = args();
    rg_opened out;
    int r = rg_glwin_open(&dev, &o, &out), bpp;
    if (r != RG_GLWIN_SOFT)
        fprintf(stderr, "refusal %s: %d\n", what, r);
    CHECK_EQ(r, RG_GLWIN_SOFT);
    CHECK_EQ(G.nlive, 0);
    CHECK(!G.window_open);
    CHECK(!rg_glwin_on());
    CHECK(!rg_lock.on);
    CHECK_EQ(G.locks, G.unlocks);
    CHECK(!G.gpu_held);                         /* (a hold DRAW_GPU gave, released: GLOS_GPU_RELEASE) */
    if (!strstr(rg_glwin_why(), why_has))
        fprintf(stderr, "refusal %s: why \"%s\"\n", what, rg_glwin_why());
    CHECK(strstr(rg_glwin_why(), why_has) != NULL);
    ev[0] = 0;
    CHECK_EQ(rg_glwin_preflight(&dev, &bpp), RG_GLWIN_SOFT);
    CHECK_STR(ev, "");
    warns = 0;
    rg_glwin_refused("the software window");
    CHECK_EQ(warns, 1);                         /* (one DGL-WARN line) */
}

static void test_refusals(void)
{
    int bpp;
    reset(16);
    G.machine = GLOS_MACHINE_DESKTOP | GLOS_MACHINE_GLWIN;
    refused("no GPUWIN", "GPUWIN");
    CHECK_EQ(G.releases, 0);                    /* (DRAW_GPU never said yes: nothing to give back) */
    CHECK(!strstr(ev, "INIT"));
    reset(16);
    G.listed = 0;                               /* (2.28's definitions, GLOS's calls not there yet) */
    refused("DRAW 12 not listed", "DRAW_PRESENT not listed");
    reset(16);
    G.gpu_err = GLOS_E_NO_GPU;
    refused("GLOS_E_NO_GPU", "GLOS_E_NO_GPU");
    reset(16);
    G.gpuwin = 0;
    refused("gpuwin 0", "gpuwin 0");
    reset(16);
    G.fmt.rpos = 10, G.fmt.gsize = 5;           /* (a 555 desktop) */
    refused("555", "565 or x888");
    reset(16);
    D.chip_ret = -1;
    refused("chip", "not this chip");
    CHECK_EQ(G.releases, 1);
    CHECK(strstr(ev, "RELEASE") == NULL);       /* (asked again: the kept answer, no second release) */
    reset(16);
    G.vram_blocks = 2;                          /* (front and back, then no more) */
    refused("VRAM", "no VRAM");
    CHECK(strstr(ev, "FREE FREE CLOSE") != NULL || G.nlive == 0);
    reset(16);
    D.probe_ret = RG_PRESENT_EALIGN;            /* (the device's engine can't reach this screen) */
    refused("probe", "can't take this screen");
    CHECK_EQ(D.closes, 1);
    /* not to be an app: 1, the screen as on DOS */
    reset(16);
    G.init_err = GLOS_E_INIT, G.init_why = GLOS_WHY_NESTED;
    CHECK_EQ(open_ok(), 1);
    CHECK_EQ(rg_glwin_preflight(&dev, &bpp), 1);
    /* an app already (dglInit after dglShutdown): fine */
    reset(16);
    G.init_err = GLOS_E_INIT, G.init_why = GLOS_WHY_ALREADY;
    CHECK_EQ(open_ok(), 0);
    /* no window of that size: an error, not a refusal */
    reset(16);
    {
        rg_open o = args();
        rg_opened out;
        o.width = 0;
        CHECK_EQ(rg_glwin_open(&dev, &o, &out), -1);
    }
    /* a refusal is kept until a window that presents closes: the pre-flight asks GLOS again after */
    reset(16);
    CHECK_EQ(rg_glwin_preflight(&dev, &bpp), 0);
    CHECK_EQ(bpp, 16);
    ev[0] = 0;
    CHECK_EQ(rg_glwin_preflight(&dev, &bpp), 0);
    CHECK_STR(ev, "");                          /* (kept for the open) */
    CHECK_EQ(open_ok(), 0);
    CHECK(!strncmp(ev, "WIN VRAM", 8));         /* (the open used the pre-flight's answer) */
}

/* The claim is explicit (GLOS 252b6cad): glwin.c's DRAW_GPU asks with gpuwin 1; a compositor window's (mga_glos.c's:
   the structure cleared, 2.28's size) asks with 0, gets the engine alone and claims nothing, so glwin.c's still can. */
/* (W1b) DRAW_GPU's engine: asked for at its size (104) whatever the header; OWNED gives the device the blocks marked
   owned and the lock its owned resync; 0, or a GLOS before the field (answering 100 bytes), W1's window. */
static void test_engine(void)
{
    reset(16);
    G.engine = 1;
    CHECK_EQ(open_ok(), 0);
    CHECK_EQ(G.size_in, 104);
    CHECK_EQ(G.gpuwin_in, 1);
    CHECK_EQ(D.b.owned, 1);
    CHECK(rg_lock.resync == d_resync_owned);
    CHECK(strstr(ev, "LOCK RESYNC-OWNED") != NULL);   /* (the attach's first ENTER resynchronises: owned's way) */
    /* a session: lost moved, the owned resync before the drain and BEGIN */
    share.held = 0;
    share.lost++;
    ev[0] = 0;
    swap();
    CHECK(!strncmp(ev, "LOCK RESYNC-OWNED SYNC BEGIN COPY COPY FENCE END", 47));
    /* the engine shared (0): W1 */
    reset(16);
    G.engine = 0;
    CHECK_EQ(open_ok(), 0);
    CHECK_EQ(D.b.owned, 0);
    CHECK(rg_lock.resync == d_resync);
    /* another value: not OWNED */
    reset(16);
    G.engine = 2;
    CHECK_EQ(open_ok(), 0);
    CHECK_EQ(D.b.owned, 0);
    /* a GLOS before the field: it answers its 100 bytes, the engine stays as cleared */
    reset(16);
    G.engine = 1, G.old_kernel = 1;
    CHECK_EQ(open_ok(), 0);
    CHECK_EQ(G.size_in, 104);
    CHECK_EQ(D.b.owned, 0);
    CHECK(rg_lock.resync == d_resync);
}

/* (W5) The shared helpers: GLOS's PCI list scanned for the card a device may claim (rg_glwin_pci_find), and a window
   buffer's read-back (rg_glwin_read) */
static unsigned match_vendor, match_calls;
static int match_any(const rg_glwin_pci *p)
{
    match_calls++;
    return p->vendor == match_vendor && p->subclass == 0;
}

static void pci_add(unsigned bus, unsigned dev, unsigned fn, unsigned cls, unsigned sub, unsigned vendor, unsigned device)
{
    G.pci[G.npci].bus = (unsigned char)bus, G.pci[G.npci].dev = (unsigned char)dev, G.pci[G.npci].fn = (unsigned char)fn;
    G.pci[G.npci].cls = (unsigned char)cls, G.pci[G.npci].sub = (unsigned char)sub;
    G.pci[G.npci].vendor = (unsigned short)vendor, G.pci[G.npci].device = (unsigned short)device;
    G.npci++;
}

static void test_pci_find(void)
{
    rg_glwin_pci p;
    int err, k;
    for (k = 0; k < 2; k++) {                   /* (GLOS's records as this header has them, then a later GLOS's larger) */
        reset(16);
        G.pci_stride = k ? (unsigned)sizeof(struct glos_sys_pci) + 12u : 0u;
        pci_add(0, 0, 0, 6, 0, 0x8086, 0x7190);         /* (the host bridge) */
        pci_add(0, 9, 0, 4, 1, 0x104C, 0x3D07);         /* (a multimedia function with the Permedia 2's ids: not 03h) */
        pci_add(2, 4, 0, 3, 0, 0x104C, 0x3D07);         /* (bench E's CT6610) */
        pci_add(2, 5, 0, 3, 0, 0x104C, 0x3D07);
        match_vendor = 0x104C, match_calls = 0;
        err = 0;
        memset(&p, 0, sizeof p);
        CHECK_EQ(rg_glwin_pci_find(match_any, &p, &err), 0);
        CHECK_EQ(p.bus, 2);
        CHECK_EQ(p.dev, 4);
        CHECK_EQ(p.vendor, 0x104C);
        CHECK_EQ(p.device, 0x3D07);
        CHECK_EQ(p.class_code, 3);
        CHECK_EQ(match_calls, 1);               /* (only display controllers asked, the first taken) */
        CHECK_EQ(err, 0);
    }
    /* none there: 1, no error */
    reset(16);
    pci_add(0, 0, 0, 6, 0, 0x8086, 0x7190);
    pci_add(1, 0, 0, 3, 0, 0x102B, 0x0525);
    match_vendor = 0x104C;
    CHECK_EQ(rg_glwin_pci_find(match_any, &p, &err), 1);
    /* a second function of a display (subclass 80h) is the match's to refuse */
    reset(16);
    pci_add(1, 0, 1, 3, 0x80, 0x104C, 0x3D07);
    CHECK_EQ(rg_glwin_pci_find(match_any, &p, &err), 1);
    /* GLOS refuses the list: -1, its error */
    reset(16);
    G.pci_err = GLOS_E_FUNCTION;
    err = 0;
    CHECK_EQ(rg_glwin_pci_find(match_any, &p, &err), -1);
    CHECK_EQ(err, GLOS_E_FUNCTION);
    /* GLOS_E_ROOM: the whole records that fitted read (64 functions' room) */
    reset(16);
    for (k = 0; k < 8; k++)
        pci_add(0, (unsigned)k, 0, 6, 0, 0x8086, 0x1000u + (unsigned)k);
    G.pci_stride = 64u * (unsigned)sizeof(struct glos_sys_pci) / 6u;   /* (records so big six fit) */
    G.pci[5].cls = 3, G.pci[5].vendor = 0x104C;
    CHECK_EQ(rg_glwin_pci_find(match_any, &p, &err), 0);
    CHECK_EQ(p.device, 0x1005);
    G.pci[5].vendor = 0x8086, G.pci[6].cls = 3, G.pci[6].vendor = 0x104C;   /* (the seventh didn't fit) */
    CHECK_EQ(rg_glwin_pci_find(match_any, &p, &err), 1);
    /* no GLOS (its caps 0): nothing asked */
    reset(16);
    pci_add(2, 4, 0, 3, 0, 0x104C, 0x3D07);
    G.machine = 0;
    err = 77;
    CHECK_EQ(rg_glwin_pci_find(match_any, &p, &err), -1);
    CHECK_EQ(err, 77);
    CHECK_EQ(G.pci_calls, 0);
}

static int yields;
static void yield_count(void) { yields++; }

static void test_read(void)
{
    static uint8_t mem[64 * 1024];
    uint8_t px[40 * 4 * 20];
    rg_surface s;
    int i;
    memset(mem, 0, sizeof mem);
    /* 16 bits: 565 replicated to 8 bits a channel, black outside */
    s.off = 0x400, s.pitch_bytes = 64, s.bpp = 16, s.width = 30, s.height = 20;
    mem[0x400 + 3 * 64 + 2 * 2] = 0x1F, mem[0x400 + 3 * 64 + 2 * 2 + 1] = 0xF8;     /* (F81F: magenta) */
    mem[0x400 + 3 * 64 + 3 * 2] = 0xE0, mem[0x400 + 3 * 64 + 3 * 2 + 1] = 0x07;     /* (07E0: green) */
    yields = 0;
    rg_glwin_read(mem, &s, 1, 3, 40, 1, px, 40 * 4, yield_count);
    CHECK(px[4] == 255 && px[5] == 0 && px[6] == 255 && px[7] == 255);
    CHECK(px[8] == 0 && px[9] == 255 && px[10] == 0 && px[11] == 255);
    CHECK(px[0] == 0 && px[3] == 255);
    CHECK(px[30 * 4] == 0 && px[30 * 4 + 1] == 0 && px[30 * 4 + 3] == 255);        /* (x 31: outside, black) */
    /* 32 bits: x888, the top byte not the pixel's; rows stride apart, the yield every 16 rows */
    s.off = 0x1000, s.pitch_bytes = 128, s.bpp = 32, s.width = 32, s.height = 20;
    for (i = 0; i < 20; i++)
        mem[0x1000 + i * 128 + 4 * 5] = 0x11, mem[0x1000 + i * 128 + 4 * 5 + 1] = 0x22,
        mem[0x1000 + i * 128 + 4 * 5 + 2] = 0x33, mem[0x1000 + i * 128 + 4 * 5 + 3] = 0x99;
    yields = 0;
    rg_glwin_read(mem, &s, 5, -2, 1, 20, px, 4, yield_count);
    CHECK(px[0] == 0 && px[3] == 255);                                              /* (y -2: outside) */
    CHECK(px[2 * 4] == 0x33 && px[2 * 4 + 1] == 0x22 && px[2 * 4 + 2] == 0x11 && px[2 * 4 + 3] == 255);
    CHECK(px[19 * 4] == 0x33 && px[19 * 4 + 2] == 0x11);                             /* (y 17: inside) */
    CHECK_EQ(yields, 1);
}

static void test_claim(void)
{
    struct glos_gpu g;
    int bpp;
    reset(16);
    memset(&g, 0, sizeof g);                    /* (mga_glos.c's request, as it makes it) */
    g.size = sizeof g;
    CHECK_EQ(rg_glos_call(GLOS_DRAW_GPU, &g), 0);
    CHECK_EQ(G.gpuwin_in, 0);
    CHECK_EQ(g.gpuwin, 0);                      /* (the engine alone) */
    CHECK_EQ(G.claims, 0);
    CHECK_EQ(rg_glwin_preflight(&dev, &bpp), 0);
    CHECK_EQ(G.gpuwin_in, 1);
    CHECK_EQ(G.claims, 1);
}

int unit_main(void)
{
    rg_set_log(logger);
    test_open(16);
    test_open(32);
    test_swap_order();
    test_same_and_gen();
    test_obscured();
    test_room();
    test_lost();
    test_begin_error();
    test_refused();
    test_front_stable();
    test_depth_change();
    test_close();
    test_refusals();
    test_claim();
    test_engine();
    test_pci_find();
    test_read();
    reset(16);
    return 0;
}

#endif
