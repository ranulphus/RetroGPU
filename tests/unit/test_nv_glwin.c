/* test_nv_glwin.c - the NV30 and NV40 GLOS window (hal/src/rg/nv_glwin.c; the windowed-GL plan's W3, docs/glwin-w3.md)
 * against a fake GLOS and a model of the card, with the real glwin.c, nvidia.c and the TNT2 layer (tnt2.c's ring, its
 * set-up and 2D; rankine.c's 3D set-up and contexts), settle.c and vramres.c:
 * - the model: BAR0 as a register file whose channel 0 is read as the chip's DMA pusher reads it (every PUT the program
 *   gives, at each clock read: the layer's waits all read the clock), its groups' methods to the 2D surfaces, the image
 *   blit and the GDI rectangles (fills and copies into the card's memory, 16 and 32 bits), the NV40's context taken at
 *   the first method; the pusher's state kept across PUTs, so a PUT inside a group is seen (and counted) as the chip
 *   would see it; every write of the chip's checked against the blocks GLOS lent, the layer's reserved top and,
 *   inside a present only, the screen;
 * - the card's memory twice (one memfd): the chip's whole, and GLOS's view for the program, which holds only what GLOS
 *   maps (each block lent, the layer's reserved top, the first page read-only: the layer's kick reads byte 0), so a CPU
 *   access of the window's anywhere else ends the test (SIGSEGV, said);
 * - the pre-flight: the chip found in GLOS's PCI list (never the ports), an NV11's or a Radeon's desktop never sees
 *   this device's DRAW_GPU, DGL_GLWIN, no GPUWIN; the layer's chip from DRAW_GPU with nothing written; each refusal (another
 *   card, the engine not owned, BAR0 short of the user area, too little memory, a pitch or an offset off the 64-byte
 *   rule, a 24-bit desktop) gives the card back;
 * - the open on the 7600 GT, the 6200 and the FX 5200 at 16 and 32 bits: the blocks top down in GLOS's window, rows of
 *   a multiple of 64 bytes, the context in them, the layer's ring and objects in the reserved top (its DMA object's
 *   base fb_usable), both colour buffers black and depth at its farthest, the first present; nothing of the display's
 *   written (the G73's PRAMDAC 680608h bit 20 alone, X.org's G7x set-up: or'd); the 3D class's start (the back end's
 *   install) after it, the NV40's context loaded;
 * - a swap at 16 and 32 bits: the drain, BEGIN, the blits of the finished buffer into the screen through each visible
 *   rectangle and nowhere else, the fence, END naming it, the buffers exchanged, quiet; BEGIN refused and OBSCURED;
 * - takes: inside END (renewed as END returns: the bring-up again, the back end told at once through its sync hook,
 *   the next frame presented), between frames (that swap presents nothing, the next does), one leaving the pusher
 *   stuck (no presents, no hang); at every take the ring at a group's end (the pusher's METHOD_COUNT 0, GET at PUT);
 * - the ring rule: groups across several laps of the ring, every PUT at a group's end; the wrap's corner (a lap written
 *   with no kick while the chip waits at its start: PUT after the lap's first header for a moment) seen as not idle by
 *   the settle's and the window's test; a kill with groups written past PUT: the settle drains whole groups only;
 * - the settle and drain (rg/settle.c) on the model with BAR0 past 4 MB + 4 KB unmapped: idle, drained, reset, dead;
 * - every entry that touches the engine takes the lock first; the close gives everything back. */
#define _GNU_SOURCE
#include "unit.h"
#include "rg/glwin.h"
#include "rg/nvidia_dev.h"
#include "rg/settle.h"
#include "rg/vramres.h"
#include "nvidia/tnt2.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

#if !defined(RG_GLOS_CALLS) || !defined(GLOS_DRAW_PRESENT_BEGIN) || !defined(GLOS_STAT_PCI)

int unit_main(void)
{
    printf("test_nv_glwin: SKIP (no GLOS header with API 2.33's PCI list and 2.28's present: GLOS's checkout)\n");
    return 0;
}

#else

#include "../../hal/src/rg/nv_glwin.c"

#define MB (1u << 20)
#define BAR0_BYTES (16u * MB)
#define VRAM_MAX (256u * MB)
#define WIN_END (32u * MB)                      /* GLOS's kernel window: its heap's end (radeon_gpu.c's RG_WIN_MAX) */

/* ---- What nvidia.c and the layer link that a window never calls ------------------------------------------------- */
static int pci_calls, map_calls, vbe_calls;
uint32_t mga_pci_read32(int bus, int dev, int fn, int off)
{
    (void)bus, (void)dev, (void)fn, (void)off;
    pci_calls++;
    return ~0u;
}
volatile void *sys_map_phys(uint32_t phys, uint32_t size) { (void)phys, (void)size; map_calls++; return NULL; }
void sys_unmap_phys(volatile void *p, uint32_t size) { (void)p, (void)size; map_calls++; }
int sys_wc_fb(uint32_t phys, uint32_t bytes, unsigned vendor, unsigned device)
{
    (void)phys, (void)bytes, (void)vendor, (void)device;
    map_calls++;
    return 0;
}
int vbe_enumerate(void (*fn)(const mga_vbe_mode *m, void *ctx), void *ctx) { (void)fn, (void)ctx; return vbe_calls++; }
int vbe_set_mode_keep(const mga_vbe_mode *m, int pitch_px, int *pitch_out)
{
    (void)m, (void)pitch_px, (void)pitch_out;
    vbe_calls++;
    return -1;
}
void vbe_set_text_mode(void) { vbe_calls++; }
uint32_t sys_time_backs, sys_time_held;
/* (settle.c's and vramres.c's other families: never reached for 10DE; their Matrox halves, settle_mga.c and
   vramres_mga.c, not linked: no Matrox HAL wanted) */
uint8_t sys_inb(uint16_t port) { (void)port; return 0xFF; }
void sys_outb(uint16_t port, uint8_t v) { (void)port, (void)v; }
void *sys_alloc(uint32_t bytes) { return malloc(bytes); }      /* (the layer's texture loads: unused) */
void sys_free(void *p) { free(p); }

/* ---- The card ------------------------------------------------------------------------------------------------- */
static volatile uint32_t *bar;                  /* BAR0 */
#define BAR(o) bar[(o) / 4u]
static uint8_t *gpu;                            /* the card's memory as the chip has it */
static uint8_t *view;                           /* ... and as GLOS maps it for the program */
static uint32_t vram;                           /* the model's size (PFB 0x10020C) */
static int vfd = -1;                            /* (the memfd of the card's memory) */
static int model_off, model_stuck;              /* (the settle's cases: BAR0 past 4 MB unmapped; the pusher stuck) */
static uint64_t now_us, busy_until;             /* the clock; PGRAPH busy until then */
static unsigned half_seen;                      /* model runs that ended with a group open (a PUT inside a group) */
static unsigned bad_writes, blits, fills, methods3d, groups;
static int presenting;                          /* the fake GLOS's present open: the screen the chip's to write */

static struct {                                 /* the pusher's state, kept across PUTs as the chip's */
    uint32_t get, mthd, count;
    unsigned subc, ni;
} pu;
static uint32_t obj[8];                         /* the handles bound to the subchannels */
static uint32_t s_fmt, s_pitch, s_src, s_dst, b_in, b_out, g_colour, g_point;

/* ---- The fake GLOS's state (read by the model's write check) ---------------------------------------------------- */
#define WINDOW 77u
static struct glos_gpu_share share;
static struct {
    unsigned machine, vendor, device, regs_bytes, engine, vram;
    int gpuwin, list_nv, list_radeon, list_dev;
    struct glos_format fmt;
    unsigned surf_off, surf_pitch;
    int surf_w, surf_h;
    unsigned next;                              /* DRAW_VRAM's next top (top down from WIN_END) */
    unsigned live[8], live_bytes[8], nlive;
    int gpu_calls, claims, releases, locks, unlocks, frees, window_open, calls_in_present, ends, begins;
    unsigned gen, end_front;
    int origin_x, origin_y, nrects;
    struct glos_rect_xywh rect[4];
    int begin_err, obscured, take_in_end, end_takes, settle, end_queued;
    unsigned take_mcount, take_behind;          /* at the takes: the pusher's open group, GET short of PUT */
} G;

static int in_block(uint32_t a, uint32_t n)
{
    unsigned i;
    for (i = 0; i < G.nlive; i++)
        if (a >= G.live[i] && a + n <= G.live[i] + G.live_bytes[i])
            return 1;
    return 0;
}
static uint32_t reserved_off(void) { return vram - TNT2_TOP_RESERVED(TNT2_ARCH_OF(G.device)); }

/* the chip writes n bytes at a: a block, the layer's top, or (in a present) the screen */
static void chip_write(uint32_t a, const void *src, uint32_t n)
{
    const uint32_t scr_end = G.surf_off + G.surf_pitch * (uint32_t)G.surf_h;
    if (a + n > vram ||
        !(in_block(a, n) || a >= reserved_off() || (presenting && a >= G.surf_off && a + n <= scr_end))) {
        bad_writes++;
        return;
    }
    memcpy(gpu + a, src, n);
}

static unsigned fmt_bytes(uint32_t f) { return f == 0x0B ? 4u : f == 4 ? 2u : f == 1 ? 1u : 4u; }

static void blit(uint32_t size)
{
    const unsigned b = fmt_bytes(s_fmt), sp = s_pitch & 0xFFFFu, dp = s_pitch >> 16;
    const unsigned sx = b_in & 0xFFFFu, sy = b_in >> 16, dx = b_out & 0xFFFFu, dy = b_out >> 16;
    const unsigned w = size & 0xFFFFu, h = size >> 16;
    unsigned y;
    blits++;
    for (y = 0; y < h; y++)
        chip_write(s_dst + (dy + y) * dp + dx * b, gpu + s_src + (sy + y) * sp + sx * b, w * b);
}

static void fill(uint32_t size)
{
    const unsigned b = fmt_bytes(s_fmt), dp = s_pitch >> 16, x = g_point >> 16, y0 = g_point & 0xFFFFu;
    const unsigned w = size >> 16, h = size & 0xFFFFu;
    uint8_t row[4 * 4096];
    unsigned i, y;
    fills++;
    for (i = 0; i < w && i < 4096u; i++)
        memcpy(row + i * b, &g_colour, b);
    for (y = 0; y < h; y++)
        chip_write(s_dst + (y0 + y) * dp + x * b, row, w * b);
}

static void method(unsigned subc, uint32_t m, uint32_t v)
{
    if (!m) {
        obj[subc] = v;
        return;
    }
    if (BAR(0x400000u + 0x32Cu) == 0 && BAR(0x0032E0u) && TNT2_ARCH_OF(G.device) == 40)
        BAR(0x400000u + 0x32Cu) = 0x01000000u | BAR(0x0032E0u);    /* (the context program loads the image) */
    switch (obj[subc]) {
    case 0x80000010u:                           /* the 2D surfaces */
        if (m == 0x300) s_fmt = v;
        else if (m == 0x304) s_pitch = v;
        else if (m == 0x308) s_src = v;
        else if (m == 0x30C) s_dst = v;
        break;
    case 0x80000015u:                           /* the image blit */
        if (m == 0x300) b_in = v;
        else if (m == 0x304) b_out = v;
        else if (m == 0x308) blit(v);
        break;
    case 0x80000016u:                           /* the GDI rectangles: colour, then (point, size) pairs */
        if (m == 0x3FC) g_colour = v;
        else if (m >= 0x400 && m < 0x480 && !(m & 4)) g_point = v;
        else if (m >= 0x400 && m < 0x480) fill(v);
        break;
    default:
        if (subc == 7)
            methods3d++;
        break;
    }
}

/* The chip's pusher: from GET to PUT, a dword at a time, as dma-pusher.rst describes it */
static uint32_t last_get;
static int open_before;
static void model_run(void)
{
    uint32_t put, base, inst, n;
    volatile uint32_t *ring;
    if (model_off || !bar)
        return;
    BAR(0x400700u) = now_us < busy_until ? 1u : 0u;
    put = BAR(TNT2_FIFO_PUT);
    BAR(TNT2_PFIFO_CACHE1_DMA_PUT) = put;
    if (BAR(TNT2_PFIFO_CACHE1_DMA_GET) != last_get) {      /* (the CPU set GET: tnt2_accel_init's channel start) */
        memset(&pu, 0, sizeof pu);
        pu.get = BAR(TNT2_PFIFO_CACHE1_DMA_GET);
    }
    if (model_stuck || !(BAR(0x2500u) & 1u) || !(BAR(0x3200u) & 1u) || !(BAR(0x3220u) & 1u))
        goto out;
    inst = BAR(0x322Cu);                        /* the ring's DMA object: its base in its third word */
    base = bar[(0x700000u + inst * 16u) / 4u + 2u] & ~3u;
    if (base >= vram)
        goto out;
    ring = (volatile uint32_t *)(void *)(gpu + base);
    for (n = 0; pu.get != put && n < 8u; n++) {     /* (8 dwords a clock read: the chip takes its time) */
        const uint32_t w = ring[(pu.get & 0x7FFFu) / 4u];
        pu.get = (pu.get + 4u) & 0x7FFFu;
        if (pu.count) {
            method(pu.subc, pu.mthd, w);
            if (!pu.ni)
                pu.mthd += 4;
            pu.count--;
        } else if ((w & 0xE0000003u) == 0x20000000u)
            pu.get = w & 0x7FFCu;               /* (a jump) */
        else if (w) {
            pu.mthd = w & 0x1FFCu, pu.subc = (w >> 13) & 7u, pu.count = (w >> 18) & 0x7FFu, pu.ni = (w >> 30) & 1u;
            groups++;
        }
    }
    if (pu.get != put)
        goto out;                               /* (more next time) */
    if (pu.count && !open_before)
        half_seen++;                            /* (a PUT given inside a group: counted once, as it is met) */
    open_before = pu.count != 0;
out:
    BAR(0x400100u) = 0;                         /* (PGRAPH's interrupts: none; the layer's writes of ones clear them) */
    BAR(TNT2_PFIFO_CACHE1_DMA_GET) = last_get = pu.get;
    BAR(TNT2_FIFO_GET) = pu.get;
    BAR(TNT2_PFIFO_CACHE1_DMA_STATE) = pu.count << 18;
}

uint32_t sys_time_us(void)
{
    model_run();
    return (uint32_t)(now_us += 7);
}
void sys_delay_us(uint32_t us)
{
    now_us += us;
    if (!model_off)
        model_run();
    else if (BAR(TNT2_PMC_ENABLE) == TNT2_PMC_ENABLE_RESET && busy_until != ~0ull)
        busy_until = 0, BAR(0x400700u) = 0;    /* (the settle's reset: PGRAPH idle after it, unless stuck for good) */
}

/* A CPU access of GLOS's view outside what GLOS mapped: the window touched memory it wasn't lent */
static void on_segv(int sig, siginfo_t *si, void *ctx)
{
    char line[96];
    const uint8_t *a = si->si_addr;
    (void)sig, (void)ctx;
    if (a >= view && a < view + VRAM_MAX)
        snprintf(line, sizeof line, "test_nv_glwin: the program touched video memory at %lx, not lent to it\n",
                 (unsigned long)(a - view));
    else if (a >= (const uint8_t *)bar && a < (const uint8_t *)bar + BAR0_BYTES)
        snprintf(line, sizeof line, "test_nv_glwin: BAR0 %lx touched (the settle's 4 MB + 4 KB)\n",
                 (unsigned long)(a - (const uint8_t *)bar));
    else
        snprintf(line, sizeof line, "test_nv_glwin: SIGSEGV at %p\n", (const void *)a);
    if (write(2, line, strlen(line)) < 0) { }
    _exit(3);
}

static void view_map(uint32_t off, uint32_t n, int prot) { mprotect(view + off, n, prot); }

/* ---- The event and log lines -------------------------------------------------------------------------------- */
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

static char logbuf[8192];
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
    return linear == 0x100000 ? (void *)bar : linear == 0x200000 ? (void *)view : linear == 0x300000 ? (void *)&share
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
        if (i == 0)                             /* (an ICH6's host bridge) */
            e.vendor = 0x8086, e.device = 0x2580, e.class_code = 6;
        else if (i == 1 && G.list_nv)
            e.bus = 1, e.vendor = 0x10DE, e.device = (unsigned)G.list_dev, e.class_code = 3;
        else if (i == 2 && G.list_radeon)
            e.bus = 2, e.vendor = 0x1002, e.device = 0x71C3, e.class_code = 3;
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
    if (G.begins > G.ends && fn != GLOS_DRAW_PRESENT_END) {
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
    if (fn == GLOS_DRAW_GPU) {
        struct glos_gpu *g = s;
        note("GPU");
        G.gpu_calls++;
        g->vendor = G.vendor, g->device = G.device, g->revision = 0xA1, g->vram = G.vram;
        g->regs = 0x100000, g->base = 0x200000, g->share = 0x300000;
        g->regs_bytes = G.regs_bytes, g->fb_phys = 0xD0000000u, g->regs_phys = 0xE8000000u;
        g->surf_offset = G.surf_off, g->surf_pitch = G.surf_pitch, g->surf_w = G.surf_w, g->surf_h = G.surf_h;
        g->surf_format = G.fmt;
        g->gpuwin = g->gpuwin == 1 && G.gpuwin;
        G.claims += (int)g->gpuwin;
        if (g->size >= 104)
            memcpy((unsigned char *)g + 100, &G.engine, 4);
        if (g->gpuwin) {                        /* (the claimant's view: the reserved top, the first page to read) */
            view_map(reserved_off(), vram - reserved_off(), PROT_READ | PROT_WRITE);
            view_map(0, 4096, PROT_READ);
        }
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
        unsigned bytes, bottom = (G.surf_off + G.surf_pitch * (unsigned)G.surf_h + 0xFFFFu) & ~0xFFFFu;
        if (v->op == 1) {
            G.frees++;
            for (i = 0; i < G.nlive; i++)
                if (G.live[i] == v->offset) {
                    view_map(G.live[i], G.live_bytes[i], PROT_NONE);
                    G.live[i] = G.live[G.nlive - 1], G.live_bytes[i] = G.live_bytes[G.nlive - 1];
                    G.nlive--;
                    return 0;
                }
            return GLOS_E_ARGUMENT;
        }
        if (v->op > 2 || G.nlive == 8 || v->align < 4096)
            return GLOS_E_ARGUMENT;
        bytes = (v->most ? v->most : v->least + 4095u) & ~4095u;
        if (G.next < bottom + ((v->least + 4095u) & ~4095u))
            return GLOS_E_MEMORY;
        if (bytes > G.next - bottom)
            bytes = G.next - bottom;            /* (what there is, least at least) */
        v->offset = G.next = G.next - bytes;
        v->bytes = bytes;
        G.live[G.nlive] = v->offset, G.live_bytes[G.nlive++] = bytes;
        view_map(v->offset, bytes, PROT_READ | PROT_WRITE);
        note("VRAM %x", v->offset);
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
        if (G.begin_err) {
            G.ends++;                           /* (no present open: END's call isn't inside one) */
            return G.begin_err;
        }
        b->flags = G.obscured ? GLOS_PRESENT_OBSCURED : 0;
        b->origin_x = G.origin_x, b->origin_y = G.origin_y;
        b->surf_offset = G.surf_off, b->surf_pitch = G.surf_pitch, b->surf_w = G.surf_w, b->surf_h = G.surf_h;
        b->surf_format = G.fmt;
        b->n_rects = G.obscured ? 0 : (unsigned)G.nrects;
        if (!G.obscured)
            memcpy(ds_ptr(b->rects), G.rect, sizeof G.rect[0] * (size_t)G.nrects);
        b->gen = ++G.gen;
        presenting = !G.obscured;
        return 0;
    }
    if (fn == GLOS_DRAW_PRESENT_END) {
        struct glos_present_end *e = s;
        note("END %x", e->front_offset);
        if (presenting && (pu.get != BAR(TNT2_FIFO_PUT) || pu.count))
            G.end_queued++;                     /* (the copies not all read by the chip when END came: no fence) */
        if (G.begins > G.ends)
            G.ends++;
        presenting = 0;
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

/* GLOS taking the engine (the proposed rule: in the present, at the claimant's end): the ring looked at as the chip has
   it, the settle as GLOS's take calls it (the drain, then rg_engine_settle), then a session's full-screen program on
   the card (its own PFIFO set-up, its ring over the layer's, RAMHT and the objects scribbled) and the blocks not kept;
   lost moved */
static void glos_take(void)
{
    unsigned i;
    model_run();
    G.take_mcount += pu.count;
    G.take_behind += pu.get != BAR(TNT2_FIFO_PUT);
    (void)rg_engine_drain(0x10DE, (uint16_t)G.device, bar);
    G.settle = rg_engine_settle(0x10DE, (uint16_t)G.device, bar, NULL);
    share.held = 0;
    share.lost++;
    memset(gpu + reserved_off(), 0x5A, 0x8000);  /* (the session's ring) */
    for (i = 0; i < 0x4000u; i++)
        bar[0x710000u / 4u + i] = 0xDEADBEEFu;  /* (its RAMHT and objects) */
    BAR(TNT2_FIFO_PUT) = 0x2468;                 /* (its PUT and GET where it left them) */
    BAR(TNT2_PFIFO_CACHE1_DMA_GET) = last_get = pu.get = 0x2468;
    for (i = 0; i < G.nlive; i++)
        memset(gpu + G.live[i], 0xA5, 4096);
}

/* The back end's sync hook (context.c's dev_synced: the back end's synced): the renew answered as its install would
   start its 3D class again */
static int synced_calls, renews_seen, rk_fail;
static const char *rk_why;
static void test_synced(void)
{
    synced_calls++;
    if (rg_nv_glwin_renewed()) {
        renews_seen++;
        note("RENEW");
        if (tnt2_rankine_init(&rk_why) != 0)
            rk_fail++;
    }
}

/* ---- The cases ------------------------------------------------------------------------------------------------ */
static const struct glos_format fmt565 = { 16, 11, 5, 5, 6, 0, 5, { 0, 0 } };
static const struct glos_format fmt888 = { 32, 16, 8, 8, 8, 0, 8, { 0, 0 } };
static uint32_t disp_before[0x100000u / 4u];   /* PCRTC to PRAMDAC (600000h-6FFFFFh) as found */

/* As at a program's start: p4cuda's 7600 GT (256 MB) under GLOS with GPUWIN, owned, an 800x600x16 desktop at the
   memory's start, the window's origin (100, 50), two visible rectangles; the card as the BIOS left it */
static void card(unsigned device, unsigned mb, int bpp)
{
    rg_glwin_close(1);
    rg_nv_win_device.close();
    if (w_)
        memset(w_, 0, sizeof *w_);              /* (the device's state as at a program's start) */
    memset(&G, 0, sizeof G);
    memset(&share, 0, sizeof share);
    memset(&rg_lock, 0, sizeof rg_lock);
    memset(&rg_tnt2, 0, sizeof rg_tnt2);
    memset(&tnt2, 0, sizeof tnt2);
    memset(ds_tab, 0, sizeof ds_tab);
    memset(&pu, 0, sizeof pu);
    memset(obj, 0, sizeof obj);
    tnt2_regs = NULL, tnt2_fb = NULL;
    model_off = model_stuck = 0;
    busy_until = 0;
    half_seen = bad_writes = blits = fills = methods3d = groups = 0;
    last_get = 0, open_before = 0;
    presenting = 0;
    pci_calls = map_calls = vbe_calls = 0;
    synced_calls = renews_seen = rk_fail = 0;
    logbuf[0] = 0;
    memset((void *)bar, 0, BAR0_BYTES);
    vram = mb * MB;
    if (ftruncate(vfd, 0) != 0 || ftruncate(vfd, VRAM_MAX) != 0)
        abort();                                /* (the card's memory zero again) */
    mprotect(view, VRAM_MAX, PROT_NONE);
    BAR(0) = device == 0x0391 ? 0x04B100B1u : device == 0x014F ? 0x043F00A2u : 0x034200A2u;     /* PMC_BOOT_0 */
    BAR(TNT2_PFB_SIZE) = vram;
    BAR(0x680608u) = 0x00000100u;               /* (a DAC word of the BIOS's, to see it kept) */
    BAR(0x600800u) = 0x00000000u, BAR(0x600820u) = 0x00000640u;     /* (the display start and pitch: GLOS's mode) */
    memcpy(disp_before, (const void *)(bar + 0x600000u / 4u), sizeof disp_before);
    G.machine = GLOS_MACHINE_GPUWIN | GLOS_MACHINE_DESKTOP;
    G.vendor = 0x10DE, G.device = device, G.regs_bytes = BAR0_BYTES, G.engine = GLOS_GPU_ENGINE_OWNED, G.vram = vram;
    G.gpuwin = 1;
    G.fmt = bpp == 32 ? fmt888 : fmt565, G.surf_off = 0, G.surf_w = 800, G.surf_h = 600;
    G.surf_pitch = 800u * (unsigned)bpp / 8u;
    G.list_nv = 1, G.list_dev = (int)device;
    G.next = WIN_END;
    G.origin_x = 100, G.origin_y = 50;
    G.nrects = 2;
    G.rect[0].x = 100, G.rect[0].y = 50, G.rect[0].w = 120, G.rect[0].h = 40;     /* (the window's top) */
    G.rect[1].x = 100, G.rect[1].y = 140, G.rect[1].w = 60, G.rect[1].h = 30;     /* (part of its lower half) */
    unsetenv("DGL_GLWIN");
    CLEAR();
}

/* the display's registers as found (the G73's PRAMDAC 680608h with X.org's bit 20 or'd in, at most) */
static int display_kept(void)
{
    uint32_t i;
    for (i = 0; i < 0x100000u / 4u; i++) {
        const uint32_t now = bar[0x600000u / 4u + i];
        if (now == disp_before[i])
            continue;
        if (G.device == 0x0391 && i == (0x680608u - 0x600000u) / 4u && now == (disp_before[i] | 0x00100000u))
            continue;
        fprintf(stderr, "display register %lx: %08lx, was %08lx\n", (unsigned long)(0x600000u + i * 4u),
                (unsigned long)now, (unsigned long)disp_before[i]);
        return 0;
    }
    return 1;
}

static rg_open opts(int w_, int h, int bpp, int depth)
{
    rg_open o;
    memset(&o, 0, sizeof o);
    o.width = w_, o.height = h, o.color_bits = bpp, o.depth_bits = depth, o.double_buffer = 1;
    o.on_sync = test_synced;
    return o;
}

static const rg_device *open_window(int w_, int h, int bpp, int depth)
{
    rg_open o = opts(w_, h, bpp, depth);
    rg_opened out;
    const rg_device *d = &rg_nv_win_device;
    if (!d->window_ok())
        return NULL;
    rg_set_error("%s", "");
    if (d->open_glos(&o, &out) != 0)
        return NULL;
    CHECK_EQ(out.width, w_);
    CHECK_EQ(out.color_bits, bpp);
    CHECK_EQ(out.depth_bits, depth ? (bpp == 32 ? 24 : 16) : 0);
    CHECK_EQ(out.stencil_bits, depth && bpp == 32 ? 8 : 0);
    CHECK_EQ(out.mem_start, rg_tnt2.heap_off);
    CHECK_EQ(out.mem_end, rg_tnt2.heap_end);
    CHECK(rg_tnt2.heap_end - rg_tnt2.heap_off >= 4 * MB);
    return d;
}

static void test_preflight(void)
{
    const rg_device *d = &rg_nv_win_device;
    uint32_t before[64];

    /* The full-screen table's window hooks name this table */
    CHECK(rg_tnt2_device.win == &rg_tnt2_win);
    CHECK(rg_tnt2_device.win && rg_tnt2_device.win->window_dev == &rg_nv_win_device);

    /* No NV chip in GLOS's list (a Radeon's desktop): no DRAW_GPU, no port */
    card(0x0391, 256, 16);
    G.list_nv = 0, G.list_radeon = 1;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    CHECK_EQ(log_count("DGL-WARN"), 0);
    /* An NV11 (the TNT2 and the NV1x wait for W6): the same */
    card(0x0113, 32, 16);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    /* DGL_GLWIN asking for the software window: nothing asked, said once */
    card(0x0391, 256, 16);
    setenv("DGL_GLWIN", "soft", 1);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    CHECK_EQ(log_count("no present path (DGL_GLWIN)"), 1);
    unsetenv("DGL_GLWIN");
    /* No GPUWIN: glwin.c's refusal, no DRAW_GPU */
    card(0x0391, 256, 16);
    G.machine = GLOS_MACHINE_DESKTOP;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);

    /* The 7600 GT: yes, the claim asked for; the layer's chip from DRAW_GPU, nothing written */
    card(0x0391, 256, 16);
    memcpy(before, (const void *)bar, sizeof before);
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(G.claims, 1);
    CHECK_EQ(G.releases, 0);
    CHECK_EQ(tnt2.device, 0x0391);
    CHECK_EQ(tnt2.bus, 0xFF);
    CHECK_EQ(tnt2.arch, 40);
    CHECK_EQ(tnt2.fb_size, 256 * MB);
    CHECK_EQ(tnt2.fb_usable, 256 * MB - 640u * 1024u);
    CHECK(tnt2.name && !strcmp(tnt2.name, "GeForce 7600 GT"));
    CHECK(tnt2_regs == bar && tnt2_fb == view);
    CHECK(!memcmp(before, (const void *)bar, sizeof before));
    CHECK_EQ(G.locks, 0);
    CHECK_EQ(pci_calls + map_calls + vbe_calls, 0);
    CHECK_EQ(d->window_ok(), 1);                /* (asked again: the same answer, no second DRAW_GPU) */
    CHECK_EQ(G.gpu_calls, 1);
    {                                           /* (the sizes GLOS fits, rows of 32 pixels, the depth the colour's) */
        rg_mode m[16];
        CHECK_EQ(d->window_modes(m, 16), 8);
        CHECK(m[2].width == 400 && m[2].pitch_px == 416 && m[2].color_bits == 16 && m[2].max_depth_bits == 16);
        CHECK_EQ(G.gpu_calls, 1);
    }
    /* the reserved top GLOS keeps (rg_vram_reserved): the layer's ring and PRAMIN, from the same macros */
    {
        rg_range r[4];
        CHECK_EQ(rg_vram_reserved(0x10DE, 0x0391, 256 * MB, r, 4), 1);
        CHECK(r[0].off == tnt2.fb_usable && r[0].bytes == 640u * 1024u && r[0].flags == RG_VRES_LAYER);
    }

    /* Each refusal of DRAW_GPU's answer: the software window, the card given back, nothing written */
    card(0x0391, 256, 16);
    G.list_radeon = 1, G.vendor = 0x1002, G.device = 0x71C3;    /* (an NV card on PCI, GLOS's desktop on a Radeon) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.releases, 1);
    CHECK(strstr(rg_glwin_why(), "71c3") != NULL);
    CHECK_EQ(log_count("DGL-WARN GLWIN no present path"), 1);
    card(0x0391, 256, 16);
    G.engine = 0;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.releases, 1);
    CHECK(strstr(rg_glwin_why(), "owned 0") != NULL);
    card(0x0391, 256, 16);
    G.regs_bytes = 4 * MB;                      /* (short of the FIFO's user area at 8 MB) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.releases, 1);
    card(0x014F, 8, 16);                        /* (8 MB) */
    CHECK_EQ(d->window_ok(), 0);
    card(0x0391, 256, 16);
    G.surf_w = 1400, G.surf_h = 1050, G.surf_pitch = 2800;     /* (not a multiple of 64 bytes) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK(strstr(rg_glwin_why(), "rows of 2800") != NULL);
    card(0x0391, 256, 16);
    G.surf_off = 0x20;                          /* (not a 64-byte offset) */
    CHECK_EQ(d->window_ok(), 0);
    card(0x0391, 256, 16);
    G.fmt.bpp = 24, G.surf_pitch = 2432;        /* (a 24-bit desktop: glwin.c's 565 or x888) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.releases, 1);
    CHECK_EQ(pci_calls, 0);
}

static uint16_t px16(uint32_t off) { uint16_t v; memcpy(&v, gpu + off, 2); return v; }
static uint32_t px32(uint32_t off) { uint32_t v; memcpy(&v, gpu + off, 4); return v; }

/* Open on one card at one depth: placement, the clears, the first present, nothing of the display's, the ring's place;
   then the 3D class's start as the back end's install makes it */
static void open_case(unsigned device, unsigned mb, int bpp)
{
    const rg_device *d;
    const int b = bpp / 8;
    int y, ok;
    uint32_t inst;
    card(device, mb, bpp);
    d = open_window(600, 400, bpp, 16);
    CHECK(d != NULL);
    if (!d)
        return;
    /* rows of 608 pixels (1216 or 2432 bytes: multiples of 64); every buffer in a block below GLOS's window's end */
    CHECK_EQ(rg_tnt2.pitch_bytes, 608 * b);
    CHECK_EQ(rg_tnt2.pitch_bytes % 64, 0);
    CHECK(in_block(rg_tnt2.front_off, 608u * (unsigned)b * 400u));
    CHECK(in_block(rg_tnt2.back_off, 608u * (unsigned)b * 400u));
    CHECK(in_block(rg_tnt2.z_off, 608u * (unsigned)b * 400u));
    CHECK(in_block(rg_tnt2.heap_off, rg_tnt2.heap_end - rg_tnt2.heap_off));
    CHECK(rg_tnt2.front_off + 608u * (unsigned)b * 400u <= WIN_END && rg_tnt2.heap_off >= 0x10000u);
    CHECK_EQ(rg_tnt2.depth_bits, bpp == 32 ? 24 : 16);
    CHECK(rg_tnt2.active);
    /* the layer's ring and objects in the reserved top: its DMA object's base fb_usable, RAMHT written */
    inst = BAR(0x322Cu);
    CHECK_EQ(bar[(0x700000u + inst * 16u) / 4u + 2u] & ~3u, vram - 640u * 1024u);
    CHECK(bar[0x710000u / 4u] != 0);
    /* cleared: the colour buffers black, depth at its farthest (each row's first and last pixel) */
    for (y = 0, ok = 1; y < 400; y++) {
        const uint32_t r = (uint32_t)y * 608u * (uint32_t)b, last = 599u * (uint32_t)b;
        if (bpp == 16) {
            ok &= px16(rg_tnt2.front_off + r) == 0 && px16(rg_tnt2.front_off + r + last) == 0;
            ok &= px16(rg_tnt2.back_off + r) == 0 && px16(rg_tnt2.back_off + r + last) == 0;
            ok &= px16(rg_tnt2.z_off + r) == 0xFFFF && px16(rg_tnt2.z_off + r + last) == 0xFFFF;
        } else {
            ok &= px32(rg_tnt2.front_off + r) == 0 && px32(rg_tnt2.back_off + r + last) == 0;
            ok &= px32(rg_tnt2.z_off + r) == 0xFFFFFFFFu && px32(rg_tnt2.z_off + r + last) == 0xFFFFFFFFu;
        }
    }
    CHECK(ok);
    /* the first present: the cleared front copied in, END naming it; quiet; nothing between BEGIN and END */
    CHECK_EQ(G.ends, 1);
    CHECK_EQ(G.end_front, rg_tnt2.front_off);
    CHECK(blits >= 2);
    CHECK(rg_lock.on);
    CHECK_EQ(*rg_lock.quiet, 1u);
    CHECK_EQ(G.calls_in_present, 0);
    CHECK_EQ(bad_writes, 0u);
    CHECK_EQ(half_seen, 0u);
    CHECK_EQ(renews_seen, 0);
    CHECK(display_kept());
    CHECK_EQ(pci_calls + map_calls + vbe_calls, 0);
    /* the back end's install: its 3D class (Rankine; Curie with the NV40's context, loaded at the first method) */
    RG_GPU_ENTER();
    CHECK_EQ(tnt2_rankine_init(&rk_why), 0);
    if (device != 0x0322)
        CHECK_EQ(BAR(0x40032Cu), 0x01004000u);
    CHECK(methods3d > 0);
    CHECK_EQ(bad_writes, 0u);
    CHECK(display_kept());
    d->close();
    CHECK_EQ(G.nlive, 0u);
    CHECK_EQ(G.window_open, 0);
    CHECK(G.unlocks >= 1 && !rg_lock.on);
    CHECK(tnt2_regs == NULL && tnt2_fb == NULL);
    CHECK_EQ(log_count("DGL-NV window: renews 0 dropped 0 timeouts 0 dead 0"), 1);
}

static void test_open(void)
{
    open_case(0x0391, 256, 16);                 /* (p4cuda's 7600 GT) */
    open_case(0x0391, 256, 32);
    open_case(0x014F, 128, 16);                 /* (the 6200) */
    open_case(0x0322, 128, 16);                 /* (bench G's FX 5200) */
    open_case(0x0322, 128, 32);
    /* The engine busy past 100 ms (another program's ring, or no settle): refused, everything given back */
    {
        rg_open o = opts(320, 240, 16, 16);
        rg_opened out;
        card(0x0391, 256, 16);
        CHECK_EQ(rg_nv_win_device.window_ok(), 1);
        busy_until = ~0ull;
        CHECK_EQ(rg_nv_win_device.open_glos(&o, &out), -1);
        CHECK(strstr(rg_glwin_why(), "not ready") != NULL);
        CHECK_EQ(G.nlive, 0u);
        CHECK_EQ(G.releases, 1);
        CHECK(tnt2_regs == NULL);
        /* PFB's size not GLOS's measure (the layer's top would be wrong): the same */
        card(0x0391, 256, 16);
        BAR(TNT2_PFB_SIZE) = 128 * MB;
        CHECK_EQ(rg_nv_win_device.window_ok(), 1);
        CHECK_EQ(rg_nv_win_device.open_glos(&o, &out), -1);
        CHECK_EQ(G.releases, 1);
    }
}

/* The back buffer filled with a pattern, a swap: the screen inside each visible rectangle the back buffer's, outside
   them as it was */
static void swap_case(int bpp)
{
    const rg_device *d;
    const unsigned b = (unsigned)bpp / 8u;
    uint32_t back, front, x, y;
    int inside_ok = 1, outside_ok = 1;
    card(0x0391, 256, bpp);
    d = open_window(256, 160, bpp, 16);
    CHECK(d != NULL);
    if (!d)
        return;
    back = rg_tnt2_color_off(0), front = rg_tnt2_color_off(1);
    for (y = 0; y < 160; y++)
        for (x = 0; x < 256; x++) {
            const uint32_t v = x * 31u + y * 7u + 1u + (bpp == 32 ? 0x00AB0000u : 0u);
            memcpy(gpu + back + y * 256u * b + x * b, &v, b);
        }
    memset(gpu, 0x33, G.surf_pitch * 600u);     /* (the screen: GLOS's desktop) */
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK(strstr(ev, "BEGIN") != NULL && strstr(ev, "END") != NULL);
    CHECK_EQ(G.end_front, back);
    for (y = 0; y < 600; y++)
        for (x = 0; x < 800; x++) {
            uint32_t s = 0, want;
            const int in = (x >= 100 && x < 220 && y >= 50 && y < 90) || (x >= 100 && x < 160 && y >= 140 && y < 170);
            memcpy(&s, gpu + y * G.surf_pitch + x * b, b);
            if (in) {
                want = (x - 100u) * 31u + (y - 50u) * 7u + 1u + (bpp == 32 ? 0x00AB0000u : 0u);
                inside_ok &= s == (bpp == 32 ? want : (want & 0xFFFFu));
            } else
                outside_ok &= s == (bpp == 32 ? 0x33333333u : 0x3333u);
        }
    CHECK(inside_ok);
    CHECK(outside_ok);
    CHECK_EQ(rg_tnt2_color_off(1), back);       /* (exchanged) */
    CHECK_EQ(rg_tnt2_color_off(0), front);
    CHECK_EQ(*rg_lock.quiet, 1u);
    CHECK_EQ(G.calls_in_present, 0);
    CHECK_EQ(G.end_queued, 0);
    CHECK_EQ(bad_writes, 0u);
    CHECK_EQ(half_seen, 0u);
    /* BEGIN refused, then OBSCURED: no copy, no exchange, END naming the last frame presented (GLOS's fill source,
       never drawn into while it isn't presented) */
    memset(gpu, 0x33, G.surf_pitch * 600u);
    blits = 0;
    G.begin_err = GLOS_E_REFUSED;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(G.end_front, back);
    CHECK_EQ(rg_tnt2_color_off(0), front);    /* (not exchanged: the same back block drawn) */
    G.begin_err = 0, G.obscured = 1;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(G.end_front, back);
    CHECK_EQ(rg_tnt2_color_off(0), front);
    CHECK_EQ(blits, 0u);
    CHECK_EQ(gpu[60u * G.surf_pitch + 110u * b], 0x33);
    CHECK_EQ(bad_writes, 0u);
    CHECK(display_kept());
    d->close();
}

static void test_swap(void)
{
    swap_case(16);
    swap_case(32);
}

static void test_takes(void)
{
    const rg_device *d;
    int begins, groups_before;
    card(0x0391, 256, 16);
    d = open_window(320, 200, 16, 16);
    CHECK(d != NULL);
    if (!d)
        return;
    RG_GPU_ENTER();
    CHECK_EQ(tnt2_rankine_init(&rk_why), 0);    /* (the back end's install) */
    /* GLOS's take inside END: the settle finds it idle (the fence before END), the ring at a group's end; renewed as
       END returns (the bring-up again, the back end told at once), the next frame presented */
    G.take_in_end = 1;
    CLEAR();
    d->swap(1);
    CHECK_EQ(G.end_takes, 1);
    CHECK_EQ(G.settle, RG_SETTLE_IDLE);
    CHECK_EQ(G.take_mcount, 0u);
    CHECK_EQ(G.take_behind, 0u);
    CHECK_EQ(renews_seen, 1);
    CHECK_EQ(rk_fail, 0);
    CHECK_EQ(BAR(0x40032Cu), 0x01004000u);      /* (the context loaded again) */
    CHECK(bar[0x710000u / 4u] != 0xDEADBEEFu);  /* (RAMHT the layer's again) */
    CHECK(strstr(ev, "END") && strstr(ev, "TAKE") && strstr(ev, "RENEW"));
    CHECK(strstr(ev, "LOCK") == NULL);          /* (held again in END) */
    begins = G.begins;
    d->swap(1);
    CHECK_EQ(G.begins, begins + 1);
    CHECK_EQ(renews_seen, 1);
    CHECK_EQ(bad_writes, 0u);
    /* A take between frames (a fallback): the next swap presents nothing, the one after does */
    glos_take();
    begins = G.begins;
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(G.begins, begins);
    CHECK_EQ(renews_seen, 2);
    CHECK(strstr(ev, "LOCK") != NULL);
    d->swap(1);
    CHECK_EQ(G.begins, begins + 1);
    CHECK_EQ(half_seen, 0u);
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
    /* A take that leaves the pusher stuck: the bring-up fails, no blits from then (BEGIN and END still: GLOS fills the
       window from the last front), the syncs fail at once, no hang; the close line says so */
    groups_before = (int)groups;
    model_stuck = 1;
    glos_take();
    begins = G.begins;
    blits = 0;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);       /* (the renew: dead; that swap presents nothing) */
    CHECK(W.dead);
    CHECK_EQ(G.begins, begins);
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(G.begins, begins + 1);
    CHECK_EQ(G.ends, G.begins);
    CHECK_EQ(blits, 0u);
    CHECK_EQ(d->sync(), -1);
    CHECK((int)groups == groups_before);
    CHECK(display_kept());
    d->close();
    CHECK_EQ(G.nlive, 0u);
    CHECK_EQ(log_count("dead 1"), 1);
}

/* The ring rule: PUT only at a group's end. Groups across several laps (the back end's vertex runs: no kick inside
   tnt2_methods_ni's runs), a kill with groups past PUT, and the wrap's corner */
static void test_ring(void)
{
    const rg_device *d;
    static uint32_t words[2000];
    int i;
    card(0x014F, 128, 16);
    d = open_window(320, 240, 16, 16);
    CHECK(d != NULL);
    if (!d)
        return;
    RG_GPU_ENTER();
    CHECK_EQ(tnt2_rankine_init(&rk_why), 0);
    for (i = 0; i < 2000; i++)
        words[i] = (uint32_t)i;
    /* four laps of the 32 KB ring in groups of 400 to 2000 words, the chip reading as it goes */
    for (i = 0; i < 20; i++) {
        tnt2_methods_ni(7, 0x1818, words, 400 + (i * 97) % 1600);
        if (i % 3 == 2)
            tnt2_kick();
    }
    CHECK_EQ(tnt2_sync(1000000), 0);
    CHECK_EQ(half_seen, 0u);
    CHECK_EQ(pu.count, 0u);
    /* a kill: groups written, the last ones past PUT; the settle drains what PUT covers, whole groups */
    tnt2_methods_ni(7, 0x1818, words, 300);
    tnt2_kick();
    tnt2_methods_ni(7, 0x1818, words, 300);    /* (not kicked: the program killed here) */
    rg_lock.on = 0;
    model_run();                                /* (the chip's copy of PUT as the user area's write left it) */
    CHECK(pu.get != BAR(TNT2_FIFO_PUT));        /* (still reading when the settle comes) */
    CHECK(rg_engine_settle(0x10DE, 0x014F, bar, NULL) <= RG_SETTLE_DRAINED);
    model_run();
    CHECK_EQ(pu.count, 0u);
    CHECK_EQ(half_seen, 0u);
    rg_lock.on = 1;
    /* the wrap's corner (nv_xaa.c's, the layer's ring_wait_for): a whole lap written with no kick while the chip waits
       at the ring's start gives PUT just past that lap's first header for a moment (then PUT back at the start, the lap
       whole); the pusher holds that group open meanwhile, which the window's and the settle's test say is not idle */
    CHECK_EQ(tnt2_sync(1000000), 0);
    {
        const unsigned seen = half_seen;
        uint32_t lap = 0;
        while (lap < 3u * 8192u) {              /* (past the next wrap, then a whole lap more, unkicked) */
            tnt2_methods_ni(7, 0x1818, words, 1000);
            lap += 1001u;
        }
        CHECK(half_seen > seen);                /* (met: each unkicked lap's wrap) */
    }
    tnt2_kick();
    CHECK_EQ(tnt2_sync(1000000), 0);
    model_run();
    CHECK_EQ(pu.count, 0u);
    /* the tests' own view of a group open: not idle, not quiet */
    pu.count = 5;
    BAR(TNT2_PFIFO_CACHE1_DMA_STATE) = 5u << 18;
    model_off = 1;
    CHECK(!fifo_done());
    CHECK_EQ(rg_engine_drain(0x10DE, 0x014F, bar), RG_SETTLE_DEAD);
    model_off = 0;
    pu.count = 0;
    model_run();
    CHECK(fifo_done());
    CHECK_EQ(bad_writes, 0u);
    d->close();
}

/* The settle and the drain with BAR0 past 4 MB + 4 KB unmapped (all GLOS's kernel maps for them) */
static void test_settle(void)
{
    card(0x0391, 256, 16);
    model_off = 1;
    mprotect((void *)(bar + 0x401000u / 4u), BAR0_BYTES - 0x401000u, PROT_NONE);
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0391, bar, NULL), RG_SETTLE_IDLE);
    CHECK_EQ(BAR(TNT2_PMC_ENABLE), 0u);         /* (nothing written) */
    CHECK_EQ(rg_engine_drain(0x10DE, 0x0391, bar), RG_SETTLE_IDLE);
    /* the ring short of PUT for good (a stuck pusher): the channel stopped, PFIFO and PGRAPH reset, idle after */
    BAR(TNT2_PFIFO_CACHE1_DMA_PUT) = 0x100;
    BAR(0x400700u) = 1, busy_until = 1;
    BAR(TNT2_PFIFO_CACHES) = BAR(TNT2_PFIFO_CACHE1_PUSH0) = BAR(TNT2_PFIFO_CACHE1_PULL0) = 1;
    CHECK_EQ(rg_engine_drain(0x10DE, 0x0391, bar), RG_SETTLE_DEAD);
    CHECK_EQ(BAR(TNT2_PFIFO_CACHES), 1u);
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0391, bar, NULL), RG_SETTLE_RESET);
    CHECK(BAR(TNT2_PFIFO_CACHES) == 0 && BAR(TNT2_PFIFO_CACHE1_PUSH0) == 0 && BAR(TNT2_PFIFO_CACHE1_PULL0) == 0);
    CHECK_EQ(BAR(TNT2_PMC_ENABLE), TNT2_PMC_ENABLE_ALL);
    /* PGRAPH busy for good: dead */
    BAR(0x400700u) = 1, busy_until = ~0ull;
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0391, bar, NULL), RG_SETTLE_DEAD);
    mprotect((void *)(bar + 0x401000u / 4u), BAR0_BYTES - 0x401000u, PROT_READ | PROT_WRITE);
    model_off = 0;
    busy_until = 0;
    CHECK(display_kept());
}

int unit_main(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_segv;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, NULL);
    bar = mmap(NULL, BAR0_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    vfd = memfd_create("nvvram", 0);
    if (bar == MAP_FAILED || vfd < 0 || ftruncate(vfd, VRAM_MAX) != 0) {
        printf("test_nv_glwin: SKIP (no memory for the model)\n");
        return 0;
    }
    gpu = mmap(NULL, VRAM_MAX, PROT_READ | PROT_WRITE, MAP_SHARED, vfd, 0);
    view = mmap(NULL, VRAM_MAX, PROT_NONE, MAP_SHARED, vfd, 0);
    if (gpu == MAP_FAILED || view == MAP_FAILED) {
        printf("test_nv_glwin: SKIP (no memory for the model)\n");
        return 0;
    }
    rg_set_log(logline);
    rg_set_error("%s", "");
    test_preflight();
    test_open();
    test_swap();
    test_takes();
    test_ring();
    test_settle();
    return 0;
}

#endif
