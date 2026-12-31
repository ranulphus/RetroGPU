/* test_sis_glwin.c - the SiS 6326's GLOS window (hal/src/rg/sis_glwin.c; the windowed-GL plan's W5,
 * docs/glwin-w5.md) against a fake GLOS and the model of the 2D engine (sismodel.h), with the real glwin.c, sis.c and
 * the layer's 2D (engine2d.c, queue.c, recover.c), so the presents' pixels are checked in the card's memory:
 * - the pre-flight: the 6326 found in GLOS's list of PCI functions, never by the ports; a desktop without one never sees
 *   this device's DRAW_GPU; a 32-bit desktop gets the software window with no claim (said once, the 16-bit reason);
 *   DGL_GLWIN asking for the software window; each refusal of DRAW_GPU's answer (another card, the engine not owned,
 *   too few registers mapped, too little memory, a screen the 2D engine can't reach) gives the card back; the layer's
 *   chip from DRAW_GPU, no register touched;
 * - the open: the colour and depth blocks asked for with GLOS_VRAM_OP_SCREEN (below 4 MB), the texture heap with op 0
 *   (above 4 MB on GLOS's 8 MB measure), rows of 16 pixels, both colour buffers black and Z at its farthest, the first
 *   present; a GLOS before 2.44 (op 2 refused as an argument) asked again with op 0, and a colour block it puts past
 *   3E0000h refused (the software window, everything given back); a register window reading ffff refused;
 * - a swap: the drain, BEGIN, the 2D engine's copies of the finished buffer into the screen through each visible
 *   rectangle and nowhere else, the fence, END naming the presented block, the buffers exchanged, quiet; BEGIN refused
 *   and OBSCURED copy nothing and still END;
 * - GLOS's take inside END (its safe point): resynchronised as END returns, DOS-GL's renew hook called once, the next
 *   frame presented; a take elsewhere: the next swap presents nothing (the blocks undefined), the one after does; a
 *   stop the settle cleared forgotten;
 * - every entry that touches the engine takes the lock first; no sequencer register written (an app reaches no port);
 * - the close: the blocks, the window and the lock given back, the layer's chip emptied. */
#include "sismodel.h"
#include "rg/glwin.h"
#include "rg/sis_dev.h"
#include <stdarg.h>
#include <stdlib.h>

#if !defined(RG_GLOS_CALLS) || !defined(GLOS_DRAW_PRESENT_BEGIN) || !defined(GLOS_STAT_PCI)

int unit_main(void)
{
    printf("test_sis_glwin: SKIP (no GLOS header with API 2.33's PCI list and 2.28's present: GLOS's checkout)\n");
    return 0;
}

#else

#include "../../hal/src/rg/sis_glwin.c"

/* ---- What sis.c links that the model doesn't give (chip.c's and the BIOS's: never called by a window) ---------- */
uint8_t sis_found_sr[64];
sis_engine_state sis_stuck_state;
char sis_found_fixed[128], sis_virtual_why[128], sis_restore_why[160];
int sis_restore_ok = 1;
static int chip_calls;
int sis_find(void) { chip_calls++; return -1; }
int sis_take(void) { chip_calls++; return -1; }
void sis_release(void) { chip_calls++; }
int sis_regs_real(void) { chip_calls++; return 0; }
uint32_t sis_vram_size(void) { chip_calls++; return 0; }
int sis_list_modes(sis_mode *out, int max) { (void)out, (void)max; chip_calls++; return 0; }
int sis_map(void) { chip_calls++; return -1; }
void sis_unmap(void) { chip_calls++; }
int sis_set_mode(const sis_mode *m) { (void)m; chip_calls++; return -1; }
int sis_set_pitch(int p) { (void)p; chip_calls++; return -1; }
int sis_open_upper(void) { chip_calls++; return 0; }
int sis_set_start(uint32_t off) { (void)off; chip_calls++; return -1; }
int sis_vsync_wait(uint32_t us) { (void)us; chip_calls++; return -1; }
uint8_t sis_cr_read(uint8_t i) { (void)i; chip_calls++; return 0; }
void sys_delay_us(uint32_t us) { now_us += us; }
uint32_t sys_time_backs, sys_time_held;         /* (tribuf.c's clock counters, the port's) */
void sis_wr8(uint32_t off, uint8_t v) { regs[off] = v; }    /* (tri.c's: the model has no byte writes) */

/* (the model's sequencer, sr[]: an app reaches no port, so none written; sr_untouched) */
static uint8_t sr_before[64];

/* ---- The event log ---------------------------------------------------------------------------------------------- */
static char ev[4096];
static void note(const char *fmt, ...)
{
    char s[96];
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

static char logbuf[4096];
static void logline(const char *line)
{
    if (strlen(logbuf) + strlen(line) + 2 < sizeof logbuf) {
        strcat(logbuf, line);
        strcat(logbuf, "\n");
    }
}
static int log_count(const char *what)
{
    int n = 0;
    const char *p;
    for (p = logbuf; (p = strstr(p, what)) != NULL; p += strlen(what))
        n++;
    return n;
}

/* ---- The fake GLOS ---------------------------------------------------------------------------------------------- */
#define WINDOW 77u
#define MB (1u << 20)
static uint8_t view[VRAM_BYTES] __attribute__((aligned(4096)));    /* (the card's memory: GLOS's view and the model's) */
static struct glos_gpu_share share;
static struct {
    unsigned machine;
    unsigned vendor, device, regs_bytes, engine, vram;
    int gpuwin, desk_bpp, screen_err;
    struct glos_format fmt;
    unsigned surf_off, surf_pitch;
    int surf_w, surf_h;
    int list_sis, list_radeon;          /* in GLOS's PCI list */
    int old_vram;                       /* before 2.44: op 2 refused as an argument */
    unsigned low_next, high_next;       /* op 2's place (bottom up from after the screen); op 0's (top down) */
    unsigned live[8], nlive, ops[8], nops;
    int gpu_calls, claims, releases, locks, unlocks, frees, window_open, presenting, calls_in_present, ends, begins;
    unsigned gen, end_front;
    int origin_x, origin_y, nrects;
    struct glos_rect_xywh rect[4];
    int begin_err, obscured;
    int take_in_end, end_takes;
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
    return linear == 0x100000 ? (void *)regs : linear == 0x200000 ? (void *)view : linear == 0x300000 ? (void *)&share
         : NULL;
}
int rg_glos_full(unsigned glos_flags, int w_, int h) { (void)glos_flags, (void)w_, (void)h; return 0; }
int rg_glos_fits(int w_, int h) { return w_ <= 1024 && h <= 768; }

static int pci_list(struct glos_sys_stat *q)
{
    struct glos_sys_pci *out = ds_ptr(q->buffer), e;
    unsigned n = 0, i;
    if (q->kind != GLOS_STAT_PCI || !out)
        return GLOS_E_ARGUMENT;
    for (i = 0; i < 3; i++) {
        memset(&e, 0, sizeof e);
        e.size = sizeof e;
        e.irq = 0xFF;
        if (i == 0)                             /* (the P3's ALi host bridge) */
            e.vendor = 0x10B9, e.device = 0x1541, e.class_code = 6;
        else if (i == 1 && G.list_sis)
            e.bus = 1, e.vendor = 0x1039, e.device = 0x6326, e.class_code = 3;
        else if (i == 2 && G.list_radeon)
            e.bus = 2, e.vendor = 0x1002, e.device = 0x5964, e.class_code = 3;
        else
            continue;
        out[n++] = e;
    }
    q->length = n * (unsigned)sizeof e;
    q->count = n;
    return 0;
}

static void glos_take(void);

int rg_glos_call(unsigned fn, void *s)
{
    unsigned i;
    if (G.presenting && fn != GLOS_DRAW_PRESENT_END) {
        G.calls_in_present++;
        return GLOS_E_REFUSED;
    }
    if (fn == GLOS_CORE_VERSION) {
        struct glos_version *v = s;
        v->major = GLOS_MAJOR, v->minor = 44, v->machine = G.machine;
        v->functions[GLOS_AREA_DRAW][0] |= 1u << 12 | 1u << 13;
        return 0;
    }
    if (fn == GLOS_CORE_INIT)
        return 0;
    if (fn == GLOS_SYS_STAT)
        return pci_list(s);
    if (fn == GLOS_DRAW_SCREEN) {
        struct glos_screen *q = s;
        if (G.screen_err)
            return G.screen_err;
        q->w = G.surf_w, q->h = G.surf_h;
        q->format = G.fmt;
        q->format.bpp = (unsigned)G.desk_bpp;
        return 0;
    }
    if (fn == GLOS_DRAW_GPU) {
        struct glos_gpu *g = s;
        note("GPU");
        G.gpu_calls++;
        g->vendor = G.vendor, g->device = G.device, g->revision = 0x0B, g->vram = G.vram;
        g->regs = 0x100000, g->base = 0x200000, g->share = 0x300000;
        g->regs_bytes = G.regs_bytes, g->fb_phys = 0xDF000000u, g->regs_phys = 0xDFFF0000u;
        g->surf_offset = G.surf_off, g->surf_pitch = G.surf_pitch, g->surf_w = G.surf_w, g->surf_h = G.surf_h;
        g->surf_format = G.fmt;
        g->gpuwin = g->gpuwin == 1 && G.gpuwin;
        G.claims += (int)g->gpuwin;
        if (g->size >= 104)
            memcpy((unsigned char *)g + 100, &G.engine, 4);
        share.held = 0;
        return 0;
    }
    if (fn == GLOS_WIN_CREATE) {
        ((struct glos_win_create *)s)->handle = WINDOW;
        G.window_open = 1;
        return 0;
    }
    if (fn == GLOS_WIN_SHOW)
        return 0;
    if (fn == GLOS_CORE_CLOSE) {
        if (((struct glos_close *)s)->handle == WINDOW)
            G.window_open = 0;
        return 0;
    }
    if (fn == GLOS_DRAW_VRAM) {
        struct glos_vram *v = s;
        unsigned bytes;
        if (v->op == 1) {
            G.frees++;
            for (i = 0; i < G.nlive; i++)
                if (G.live[i] == v->offset) {
                    G.live[i] = G.live[--G.nlive];
                    return 0;
                }
            return GLOS_E_ARGUMENT;
        }
        if (v->op > 2 || (v->op == 2 && G.old_vram))
            return GLOS_E_ARGUMENT;
        if (G.nlive == 8 || v->align < 4096)
            return GLOS_E_MEMORY;
        if (G.nops < 8)
            G.ops[G.nops++] = v->op;
        {                                       /* (most where there is room, else what there is, least at least) */
            unsigned top = v->op == 2 ? 0x3E0000u : G.high_next, bottom = v->op == 2 ? G.low_next : 0x96000u;
            if (v->op == 0 && top > 0x3E0000u && top <= 0x400000u)
                top = 0x3E0000u;                /* (never over the layer's area) */
            bytes = (v->most ? v->most : v->least + 4095u) & ~4095u;
            if (top < bottom + ((v->least + 4095u) & ~4095u))
                return GLOS_E_MEMORY;
            if (bytes > top - bottom)
                bytes = top - bottom;
            if (v->op == 2)                     /* (below 4 MB, after the screen, bottom up) */
                v->offset = G.low_next, G.low_next += bytes;
            else                                /* (op 0: top down from the measure's end) */
                v->offset = G.high_next = top - bytes;
        }
        v->bytes = bytes;
        G.live[G.nlive++] = v->offset;
        note("VRAM%u %x", v->op, v->offset);
        return 0;
    }
    if (fn == GLOS_DRAW_GPU_LOCK) {
        note("LOCK");
        G.locks++;
        share.held = 1;
        return 0;
    }
    if (fn == GLOS_DRAW_GPU_UNLOCK) {
        if (s == (void *)(uintptr_t)1) {
            note("RELEASE");
            G.releases++;
        } else
            G.unlocks++;
        share.held = 0;
        return 0;
    }
    if (fn == GLOS_DRAW_PRESENT_BEGIN) {
        struct glos_present_begin *b = s;
        note("BEGIN");
        G.begins++;
        if (G.begin_err)
            return G.begin_err;
        b->flags = G.obscured ? GLOS_PRESENT_OBSCURED : 0;
        b->origin_x = G.origin_x, b->origin_y = G.origin_y;
        b->surf_offset = G.surf_off, b->surf_pitch = G.surf_pitch, b->surf_w = G.surf_w, b->surf_h = G.surf_h;
        b->surf_format = G.fmt;
        b->n_rects = G.obscured ? 0 : (unsigned)G.nrects;
        if (!G.obscured)
            memcpy(ds_ptr(b->rects), G.rect, sizeof G.rect[0] * (size_t)G.nrects);
        b->gen = ++G.gen;
        G.presenting = 1;
        return 0;
    }
    if (fn == GLOS_DRAW_PRESENT_END) {
        struct glos_present_end *e = s;
        note("END %x", e->front_offset);
        G.presenting = 0;
        G.ends++;
        G.end_front = e->front_offset;
        if (G.take_in_end) {                    /* (GLOS's safe point: the engine taken and given back in the call) */
            G.take_in_end--;
            G.end_takes++;
            note("TAKE");
            glos_take();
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

/* GLOS taking the engine for a session and giving it back: the program's blocks not copied (their contents undefined:
   scribbled here), lost moved */
static void glos_take(void)
{
    unsigned i;
    share.held = 0;
    share.lost++;
    for (i = 0; i < G.nlive; i++)
        memset(view + G.live[i], 0xA5, 4096);
}

static int renewed;
static void on_renew(void) { renewed++; note("RENEW"); }

/* ---- The cases ------------------------------------------------------------------------------------------------ */
static const struct glos_format fmt565 = { 16, 11, 5, 5, 6, 0, 5, { 0, 0 } };

/* As at a program's start: the P3's SiS 6326 (8 MB, GLOS's SR0C measure) under GLOS with GPUWIN, owned, a 640x480x16
   desktop at the memory's start, the window's origin (100, 50) and two visible rectangles */
static void fresh(void)
{
    rg_glwin_close(1);
    rg_sis_win_device.close();
    if (w_)
        memset(w_, 0, sizeof *w_);              /* (the device's state as at a program's start) */
    memset(&G, 0, sizeof G);
    memset(&share, 0, sizeof share);
    memset(&rg_lock, 0, sizeof rg_lock);
    memset(&rg_sis6326, 0, sizeof rg_sis6326);
    memset(&sis, 0, sizeof sis);
    memset(ds_tab, 0, sizeof ds_tab);
    memset(regs, 0, sizeof regs);
    memset(view, 0x11, sizeof view);
    memset(sr, 0, sizeof sr);
    sr[0x05] = 0x21, sr[0x0B] = 0x6C, sr[0x27] = 0x40, sr[0x39] = 0x04;    /* (as GLOS leaves them for a claim) */
    memcpy(sr_before, sr, sizeof sr);
    vram = view;
    bb = 2;
    busy_reads = written_since_cmd = bad_writes = scratch_writes = 0;
    model_window_rule = model_window_dead = 0;
    sis_dead = 0;
    chip_calls = 0;
    renewed = 0;
    logbuf[0] = 0;
    G.machine = GLOS_MACHINE_GPUWIN | GLOS_MACHINE_DESKTOP;
    G.vendor = 0x1039, G.device = 0x6326, G.regs_bytes = 0x10000, G.engine = GLOS_GPU_ENGINE_OWNED, G.vram = 8 * MB;
    G.gpuwin = 1, G.desk_bpp = 16;
    G.fmt = fmt565, G.surf_off = 0, G.surf_pitch = 1280, G.surf_w = 640, G.surf_h = 480;
    G.list_sis = 1;
    G.low_next = 0x96000u;                      /* (after the 640x480x16 screen) */
    G.high_next = G.vram;
    G.origin_x = 100, G.origin_y = 50;
    G.nrects = 2;
    G.rect[0].x = 100, G.rect[0].y = 50, G.rect[0].w = 120, G.rect[0].h = 40;     /* (the window's top) */
    G.rect[1].x = 100, G.rect[1].y = 140, G.rect[1].w = 60, G.rect[1].h = 30;     /* (part of its lower half) */
    unsetenv("DGL_GLWIN");
    CLEAR();
}

static rg_open opts(int w_, int h, int depth)
{
    rg_open o;
    memset(&o, 0, sizeof o);
    o.width = w_, o.height = h, o.color_bits = 16, o.depth_bits = depth, o.double_buffer = 1;
    return o;
}

static int sr_untouched(void) { return !memcmp(sr, sr_before, sizeof sr); }

static void test_preflight(void)
{
    const rg_device *d = &rg_sis_win_device;

    /* The full-screen table's window hooks name this table */
    CHECK(rg_sis6326_device.win == &rg_sis_win);
    CHECK(rg_sis6326_device.win && rg_sis6326_device.win->window_dev == &rg_sis_win_device);

    /* No 6326 in GLOS's list (a Radeon's desktop): no DRAW_GPU, no port */
    fresh();
    G.list_sis = 0, G.list_radeon = 1;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    CHECK_EQ(chip_calls, 0);
    CHECK_EQ(log_count("DGL-WARN"), 0);

    /* A 32-bit desktop: no claim, the reason said once */
    fresh();
    G.desk_bpp = 32;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    CHECK_EQ(log_count("16 bits only, the desktop is 32"), 1);

    /* DGL_GLWIN=soft: nothing asked */
    fresh();
    setenv("DGL_GLWIN", "soft", 1);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    unsetenv("DGL_GLWIN");

    /* No GPUWIN: glwin.c's refusal, no DRAW_GPU */
    fresh();
    G.machine = GLOS_MACHINE_DESKTOP;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);

    /* The 6326: yes, the claim asked for; the layer's chip from DRAW_GPU, no register touched */
    fresh();
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(G.claims, 1);
    CHECK_EQ(G.releases, 0);
    CHECK_EQ(sis.device_id, 0x6326);
    CHECK_EQ(sis.bus, 0xFF);
    CHECK(sis.fb == view);
    CHECK(sis.mmio == regs);
    CHECK_EQ(sis.fb_bytes, 8 * MB);
    CHECK_EQ(sis.mode_bpp, 16);
    CHECK_EQ(sis.mode_pitch, 1280);
    CHECK_EQ(G.locks, 0);
    CHECK_EQ(written_since_cmd, 0);
    CHECK_EQ(chip_calls, 0);
    CHECK_EQ(d->window_ok(), 1);                /* (asked again: the same answer, no second DRAW_GPU) */
    CHECK_EQ(G.gpu_calls, 1);
    {                                           /* (the sizes GLOS fits, 16 bits, rows of 16 pixels, Z 15 bits) */
        rg_mode m[16];
        CHECK_EQ(d->window_modes(m, 16), 8);
        CHECK(m[2].width == 400 && m[2].pitch_px == 400 && m[2].color_bits == 16 && m[2].max_depth_bits == 15);
        CHECK_EQ(G.gpu_calls, 1);
    }

    /* Each refusal of DRAW_GPU's answer: the software window, the card given back */
    fresh();
    G.list_radeon = 1, G.vendor = 0x1002, G.device = 0x5964;    /* (a 6326 on PCI, GLOS's desktop on a Radeon) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.releases, 1);
    CHECK(strstr(rg_glwin_why(), "1002:5964") != NULL);
    CHECK_EQ(log_count("DGL-WARN GLWIN no present path"), 1);
    fresh();
    G.engine = 0;                               /* (GLOS's sis module keeps the engine) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.releases, 1);
    CHECK(strstr(rg_glwin_why(), "owned 0") != NULL);
    fresh();
    G.regs_bytes = 0x4000;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.releases, 1);
    fresh();
    G.vram = 2 * MB;                            /* (a 2 MB card: the layer's area isn't there) */
    CHECK_EQ(d->window_ok(), 0);
    fresh();
    G.surf_pitch = 1282;                        /* (not a multiple of 8 bytes) */
    CHECK_EQ(d->window_ok(), 0);
    fresh();
    G.surf_w = 1600, G.surf_h = 1200, G.surf_pitch = 3200, G.surf_off = 0x40000u;   /* (past 3E0000h) */
    CHECK_EQ(d->window_ok(), 0);
    fresh();
    G.desk_bpp = 16, G.fmt.bpp = 32;            /* (DRAW_SCREEN says 16, DRAW_GPU 32: chip's own check) */
    G.fmt.rpos = 16, G.fmt.rsize = 8, G.fmt.gpos = 8, G.fmt.gsize = 8, G.fmt.bpos = 0, G.fmt.bsize = 8;
    G.surf_pitch = 2560;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.releases, 1);
    CHECK(sr_untouched());
}

static const rg_device *open_window(int w_, int h, int depth)
{
    rg_open o = opts(w_, h, depth);
    rg_opened out;
    const rg_device *d = &rg_sis_win_device;
    if (!d->window_ok())
        return NULL;
    rg_set_error("%s", "");
    if (d->open_glos(&o, &out) != 0)
        return NULL;
    CHECK_EQ(out.width, w_);
    CHECK_EQ(out.color_bits, 16);
    CHECK_EQ(out.depth_bits, depth ? 15 : 0);
    CHECK_EQ(out.mem_start, rg_sis6326.heap_off);
    CHECK_EQ(out.mem_end, rg_sis6326.heap_end);
    rg_sis_glwin_on_renew(on_renew);
    return d;
}

static uint16_t px(uint32_t off) { uint16_t v; memcpy(&v, view + off, 2); return v; }

static void test_open(void)
{
    const rg_device *d;
    int y, ok;
    fresh();
    d = open_window(600, 400, 16);
    CHECK(d != NULL);
    if (!d)
        return;
    /* rows of 608 pixels; front, back, Z by op 2 below 3E0000h, the heap by op 0 above 4 MB */
    CHECK_EQ(rg_sis6326.pitch_bytes, 608 * 2);
    CHECK_EQ(G.nops, 4u);
    CHECK(G.ops[0] == 2 && G.ops[1] == 2 && G.ops[2] == 2 && G.ops[3] == 0);
    CHECK(rg_sis6326.front_off >= 0x96000u && rg_sis6326.back_off > rg_sis6326.front_off);
    CHECK(rg_sis6326.z_off > rg_sis6326.back_off && rg_sis6326.z_off + 608u * 2u * 400u <= 0x3E0000u);
    CHECK(rg_sis6326.heap_off >= 4 * MB && rg_sis6326.heap_end <= 8 * MB);
    CHECK(rg_sis6326.upper);
    CHECK_EQ(rg_sis6326.depth_bits, 15);
    CHECK(rg_sis6326.active);
    /* cleared: the colour buffers black, Z at its farthest (each row's first and last pixel) */
    for (y = 0, ok = 1; y < 400; y++) {
        const uint32_t r = (uint32_t)y * 1216u;
        ok &= px(rg_sis6326.front_off + r) == 0 && px(rg_sis6326.front_off + r + 599u * 2u) == 0;
        ok &= px(rg_sis6326.back_off + r) == 0 && px(rg_sis6326.back_off + r + 599u * 2u) == 0;
        ok &= px(rg_sis6326.z_off + r) == 0x7FFF && px(rg_sis6326.z_off + r + 599u * 2u) == 0x7FFF;
    }
    CHECK(ok);
    /* the first present: the cleared front copied in, END naming it; quiet; nothing between BEGIN and END */
    CHECK_EQ(G.ends, 1);
    CHECK_EQ(G.end_front, rg_sis6326.front_off);
    CHECK_EQ(px(50u * 1280u + 100u * 2u), 0);
    CHECK(rg_lock.on);
    CHECK_EQ(*rg_lock.quiet, 1u);
    CHECK_EQ(G.calls_in_present, 0);
    CHECK_EQ(bad_writes, 0);
    CHECK(sr_untouched());
    CHECK_EQ(chip_calls, 0);
    d->close();
    CHECK_EQ(G.nlive, 0u);
    CHECK_EQ(G.window_open, 0);
    CHECK(G.unlocks >= 1 && !rg_lock.on);       /* (the lock given back; the claim GLOS's to end with the app) */
    CHECK(sis.mmio == NULL && sis.fb == NULL);
}

static void test_old_glos(void)
{
    const rg_device *d;
    rg_open o = opts(320, 240, 16);
    rg_opened out;
    /* Before 2.44: op 2 refused as an argument, asked again with op 0; GLOS's top-down blocks above 4 MB: refused */
    fresh();
    G.old_vram = 1;
    d = &rg_sis_win_device;
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(d->open_glos(&o, &out), -1);
    CHECK(strstr(rg_error(), "past 3e0000") != NULL);
    CHECK_EQ(log_count("DGL-WARN GLWIN no present path"), 1);
    CHECK_EQ(G.nlive, 0u);
    CHECK_EQ(G.releases, 1);
    CHECK(G.nops >= 1 && G.ops[0] == 0);
    /* ... and with a GLOS whose op 0 places low (a 4 MB measure): the window */
    fresh();
    G.old_vram = 1, G.vram = 4 * MB, G.high_next = 0x3E0000u;
    d = open_window(320, 240, 16);
    CHECK(d != NULL);
    if (d) {
        CHECK(rg_sis6326.front_off + 320u * 2u * 240u <= 0x3E0000u);
        CHECK(!rg_sis6326.upper);
        d->close();
    }
    /* The register window reading ffff (GLOS left SR0B/SR27's bits off): refused, nothing kept */
    fresh();
    d = &rg_sis_win_device;
    CHECK_EQ(d->window_ok(), 1);
    model_window_dead = 1;
    CHECK_EQ(d->open_glos(&o, &out), -1);
    CHECK(strstr(rg_glwin_why(), "not ready") != NULL);
    CHECK_EQ(G.nlive, 0u);
    CHECK_EQ(G.releases, 1);
    model_window_dead = 0;
}

/* The back buffer filled with a pattern by the CPU, a swap: the screen inside each visible rectangle the back
   buffer's, outside them as it was */
static void test_swap(void)
{
    const rg_device *d;
    uint32_t back, front, x, y;
    int inside_ok = 1, outside_ok = 1;
    fresh();
    d = open_window(256, 160, 16);
    CHECK(d != NULL);
    if (!d)
        return;
    back = rg_sis6326_color_off(0), front = rg_sis6326_color_off(1);
    for (y = 0; y < 160; y++)
        for (x = 0; x < 256; x++) {
            const uint16_t v = (uint16_t)(x * 31u + y * 7u + 1u);
            memcpy(view + back + y * 512u + x * 2u, &v, 2);
        }
    memset(view, 0x33, 1280u * 480u);           /* (the screen: GLOS's desktop) */
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK(strstr(ev, "BEGIN") != NULL && strstr(ev, "END") != NULL);
    CHECK_EQ(G.end_front, back);
    for (y = 0; y < 480; y++)
        for (x = 0; x < 640; x++) {
            uint16_t s = px(y * 1280u + x * 2u), want;
            const int in = (x >= 100 && x < 220 && y >= 50 && y < 90) || (x >= 100 && x < 160 && y >= 140 && y < 170);
            if (in) {
                want = (uint16_t)((x - 100u) * 31u + (y - 50u) * 7u + 1u);
                inside_ok &= s == want;
            } else
                outside_ok &= s == 0x3333;
        }
    CHECK(inside_ok);
    CHECK(outside_ok);
    CHECK_EQ(rg_sis6326_color_off(1), back);    /* (exchanged) */
    CHECK_EQ(rg_sis6326_color_off(0), front);
    CHECK_EQ(*rg_lock.quiet, 1u);
    CHECK_EQ(G.calls_in_present, 0);
    CHECK_EQ(bad_writes, 0);
    CHECK(sr_untouched());
    /* BEGIN refused, then OBSCURED: no copy, no exchange, END naming the last frame presented (GLOS's fill source,
       never drawn into while it isn't presented) */
    memset(view, 0x33, 1280u * 480u);
    G.begin_err = GLOS_E_REFUSED;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(G.end_front, back);
    CHECK_EQ(rg_sis6326_color_off(0), front);    /* (not exchanged: the same back block drawn) */
    G.begin_err = 0, G.obscured = 1;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(G.end_front, back);
    CHECK_EQ(rg_sis6326_color_off(0), front);
    CHECK_EQ(px(60u * 1280u + 110u * 2u), 0x3333);
    CHECK_EQ(G.ends, 4);
    d->close();
}

static void test_takes(void)
{
    const rg_device *d;
    int begins;
    fresh();
    d = open_window(320, 200, 16);
    CHECK(d != NULL);
    if (!d)
        return;
    /* GLOS's take inside END: resynchronised as END returns (the hook once), the next frame presented */
    G.take_in_end = 1;
    CLEAR();
    d->swap(1);
    CHECK_EQ(G.end_takes, 1);
    CHECK_EQ(renewed, 1);
    CHECK(strstr(ev, "END") && strstr(ev, "TAKE") && strstr(ev, "RENEW"));   /* (held again in END: no LOCK) */
    begins = G.begins;
    d->swap(1);
    CHECK_EQ(G.begins, begins + 1);
    CHECK_EQ(renewed, 1);
    /* A take between frames (the fallback): the next swap presents nothing, the one after does */
    glos_take();
    begins = G.begins;
    sis_dead = 1;                               /* (a stop the settle cleared: drawing again after the renew) */
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(G.begins, begins);
    CHECK_EQ(renewed, 2);
    CHECK_EQ(sis_dead, 0);
    CHECK(strstr(ev, "LOCK") != NULL);
    d->swap(1);
    CHECK_EQ(G.begins, begins + 1);
    /* Every entry that touches the engine takes the lock back first */
    share.held = 0;
    G.locks = 0;
    (void)d->sync();
    CHECK_EQ(G.locks, 1);
    share.held = 0;
    (void)d->idle();
    CHECK_EQ(G.locks, 2);
    share.held = 0;
    {
        uint8_t rgba[16];
        CHECK_EQ(d->read(1, 0, 0, 4, 1, rgba, 16), 0);
        CHECK(rgba[3] == 255);
    }
    CHECK_EQ(G.locks, 3);
    CHECK(sr_untouched());
    d->close();
    CHECK_EQ(G.nlive, 0u);
}

int unit_main(void)
{
    rg_set_log(logline);
    rg_set_error("%s", "");
    test_preflight();
    test_open();
    test_old_glos();
    test_swap();
    test_takes();
    return 0;
}

#endif
