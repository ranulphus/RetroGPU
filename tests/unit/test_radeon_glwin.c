/* test_radeon_glwin.c - the Radeon's GLOS window (hal/src/rg/radeon_glwin.c; the windowed-GL plan's W2,
 * docs/glwin-w2.md) against a fake GLOS and a model of the card, with the real glwin.c, win_radeon.c and cp.c (the
 * ring's start, stop and lost tests: included here, as test_cplost does) and vramres.c (the ranges GLOS keeps):
 * - the pre-flight: the Radeon found in GLOS's list of PCI functions (SYS STAT), never by the ports, which an app can't
 *   reach: SDL's order, the program an app before dglInit (the W2 run's SDL games got the software window, silently),
 *   gets the window; the ports only where GLOS gives no list, and a word said when neither finds the card; a desktop
 *   without a Radeon on PCI never sees this device's DRAW_GPU (a Matrox's desktop is never claimed by it); each refusal (GLOS's card not the Radeon found, an R100 or R200, the engine not the program's, too
 *   few registers mapped, a screen pitch the 2D engine can't take, DGL_GLWIN=soft) sends the program to the software
 *   window, with the card given back where DRAW_GPU had said yes; another device's refusal of the chip (the Matrox's
 *   opt-in path on a Radeon's desktop) doesn't cost the Radeon its window;
 * - the open on the X1650 Pro (RV530, PCI Express): the layer's chip from DRAW_GPU (no PCI device at its location, the
 *   memory GLOS's measure less the R500's cursor), the blocks in the desktop's format with rows of 32 pixels, the ring
 *   started with AGP off, the PCIe GART's table written through GLOS's view where rg_vram_reserved keeps it, nothing of
 *   the display's or the memory map's written (CRTC, D1, cursor, MC_FB_LOCATION), no PCI cycle but cp.c's bus-master
 *   read at bus 255, every buffer cleared;
 * - on the RV350 (AGP, the AIC's GART): the ring where the BIOS left room above the frame buffer, register writes
 *   where it didn't (never cp.c's mc_make_room, which stops the display);
 * - a swap: the drain, BEGIN, the 2D copy of the finished buffer into the screen at the window's origin, the fence,
 *   END naming the presented block, the buffers exchanged, quiet;
 * - `lost` (GLOS took the engine and settled it: the CP quieted): the old ring stopped with no recovery, a new one,
 *   the drawing layer told (radeon_cp_renewed with cplost's flags), the swap presenting the front again; a CP left
 *   running and idle stopped the ordinary way; rg_radeon_glwin_renew for a ring cp.c found lost;
 * - every entry that touches the engine takes the lock first;
 * - the close: the ring stopped (the GART's registers as found, the DOS memory freed), the blocks, the window and the
 *   lock given back, no display register written. */
#include "unit.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "rg/glwin.h"

#if !defined(RG_GLOS_CALLS) || !defined(GLOS_DRAW_PRESENT_BEGIN)

int unit_main(void)
{
    printf("test_radeon_glwin: SKIP (no GLOS header with API 2.28's present: GLOS's checkout in config.mk)\n");
    return 0;
}

#else

#include "../../hal/src/radeon/cp.c"
#include "../../hal/src/rg/radeon_glwin.c"
#include "rg/vramres.h"
#include "mga/hal.h"

/* ---- The event log ------------------------------------------------------------------------------------------ */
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

/* ---- The card ------------------------------------------------------------------------------------------------ */
static uint32_t regs[0x10000 / 4], pcie[256];
static uint8_t view[8u << 20] __attribute__((aligned(4096)));  /* (GLOS's view of the card's memory: 8 MB here) */
static uint32_t now_us;
static int busy, bad_writes, mcind_writes, pci_reads, recovers, resets, frees, setups;
static int bus_at_pci = -1;
static char badbuf[512];

radeon_chip radeon;
int radeon_dead, radeon_stalled, radeon_mode_bpp;
radeon_log_fn *radeon_log;
rg_radeon_ctx rg_radeon;
const uint32_t radeon_cp_microcode[256 * 2], radeon_cp_microcode_r200[256 * 2], radeon_cp_microcode_r300[256 * 2],
               radeon_cp_microcode_r420[256 * 2], radeon_cp_microcode_r520[256 * 2];
int sys_cache_wc_err;
mga_chip mga;                                   /* (vramres.c's Matrox measure: unused here) */
volatile uint8_t *mga_fb;
uint32_t mga_probe_vram(void) { return 0; }
uint8_t sys_inb(uint16_t port) { (void)port; return 0xFF; }
void sys_outb(uint16_t port, uint8_t v) { (void)port, (void)v; }

static void say(const char *fmt, ...)
{
    (void)fmt;
}

static int fetching(void) { return (regs[RADEON_CP_CSQ_CNTL / 4] & RADEON_CSQ_MODE_MASK) == RADEON_CSQ_PRIBM_INDBM; }

static int pcie_card(void) { return (radeon.flags & RADEON_PCIE) != 0; }

uint32_t radeon_rd(uint32_t off)
{
    if (off == RADEON_CP_RB_RPTR && fetching()) {
        regs[RADEON_CP_RB_RPTR / 4] = regs[RADEON_CP_RB_WPTR / 4];     /* (the whole ring fetched at once) */
        regs[RADEON_GUI_SCRATCH_REG1 / 4] = fence_seq;
    }
    if (off == RADEON_GUI_SCRATCH_REG1 && fetching())
        regs[off / 4] = fence_seq;
    if (off == RADEON_RBBM_STATUS)
        return busy ? 0x80010100u : 0x00000140u;
    if (off == RADEON_PCIE_DATA && pcie_card())
        return pcie[regs[RADEON_PCIE_INDEX / 4] & 0xFFu];
    return regs[off / 4];
}

static void bad(const char *what, uint32_t off, uint32_t v)
{
    char s[64];
    bad_writes++;
    snprintf(s, sizeof s, "%s %04x=%08x;", what, (unsigned)off, (unsigned)v);
    if (strlen(badbuf) + strlen(s) < sizeof badbuf)
        strcat(badbuf, s);
}

void radeon_wr(uint32_t off, uint32_t v)
{
    if (off == RADEON_MC_FB_LOCATION || off == RADEON_CRTC_GEN_CNTL || off == RADEON_CRTC_EXT_CNTL ||
        (off >= RADEON_CRTC_OFFSET && off <= RADEON_CRTC_PITCH) || (off >= RADEON_CUR_OFFSET && off < 0x0270) ||
        (off >= 0x6100 && off < 0x6500))
        bad("display", off, v);
    if (off == 0x70 && (v & 0x800000u))
        mcind_writes++;                         /* (MC_IND's write bit) */
    if (off == RADEON_PCIE_DATA && pcie_card()) {
        pcie[regs[RADEON_PCIE_INDEX / 4] & 0xFFu] = v;
        return;
    }
    regs[off / 4] = v;
}

int radeon_idle(void) { return !radeon_dead && !busy; }
int radeon_engine_reset(void) { resets++; return busy ? -1 : 0; }
int radeon_engine_recover(void) { recovers++; busy = 0; return 0; }
uint32_t radeon_pll_rd(int index) { (void)index; return 0x7FFAu; }
void radeon_pll_wr(int index, uint32_t v) { (void)index, (void)v; }
/* (MC_IND's index 4, athlon64's: the frame buffer at C0000000) */
uint32_t radeon_mc_rd(uint32_t reg) { return reg == 4 ? 0xCFFFC000u : 0u; }
int radeon_vsync_wait(uint32_t timeout_us) { (void)timeout_us; bad("vsync", 0, 0); return 0; }
uint32_t radeon_pci_bus_master(void) { bus_at_pci = radeon.bus; pci_reads++; return 0xFFFFFFFFu; }
uint32_t radeon_flip_seen(void) { return regs[RADEON_GUI_SCRATCH_REG0 / 4]; }
uint32_t sys_time_us(void) { return now_us += 1000u; }
void sys_delay_us(uint32_t us) { now_us += us; }

static uint8_t dos_mem[600 * 1024] __attribute__((aligned(4096)));
static int dos_live;
void *sys_dos_alloc(uint32_t bytes, uint16_t *rm_segment)
{
    if (bytes > sizeof dos_mem || dos_live)
        return NULL;
    dos_live = 1;
    *rm_segment = 0x1000;
    return dos_mem;
}
void sys_dos_free(void *p) { CHECK(p == dos_mem); dos_live = 0; frees++; }
int sys_cache_wc(uint32_t lin, uint32_t bytes) { (void)lin, (void)bytes; return -1; }
int sys_cache_type(uint32_t lin, uint32_t bytes, unsigned type) { (void)lin, (void)bytes, (void)type; return 0; }
int vds_lock_map(uint32_t lin, uint32_t bytes, vds_lock_t *locks, uint32_t *phys, int max, int *how)
{
    uint32_t i;
    (void)locks;
    for (i = 0; i < (bytes + 4095u) / 4096u && (int)i < max; i++)
        phys[i] = lin + i * 4096u;
    if (how)
        *how = VDS_MAP_NONE;
    return 0;
}
void vds_unlock_pages(vds_lock_t *locks, int n) { (void)locks, (void)n; }
const char *vds_map_name(int how) { (void)how; return "none"; }
uint32_t mga_pci_read32(int bus, int dev, int fn, int reg) { (void)bus, (void)dev, (void)fn, (void)reg; return 0; }
int agp_begin(agp_state *s, int cbus, int cdev, int cfn, const char **why)
{
    (void)s, (void)cbus, (void)cdev, (void)cfn;
    *why = "not in this model";
    return -1;
}
void agp_choose(const agp_bridge *b, uint32_t card_status, uint32_t card_id, uint32_t card_subsys, int want_rate,
                int want_sba, agp_mode *m)
{
    (void)b, (void)card_status, (void)card_id, (void)card_subsys, (void)want_rate, (void)want_sba, (void)m;
}
int agp_gart_on(agp_state *s, uint32_t gatt_phys, const char **why) { (void)s, (void)gatt_phys, (void)why; return -1; }
void agp_gart_flush(agp_state *s) { (void)s; }
void agp_gart_off(agp_state *s) { (void)s; }
int agp_on(agp_state *s, const agp_mode *m, const char **why) { (void)s, (void)m, (void)why; return -1; }
void agp_off(agp_state *s) { (void)s; }
uint32_t agp_gatt_entry(uint32_t phys) { return phys; }
int agp_direct_ok(const agp_bridge *b, const uint32_t *phys, int pages, const char **why)
{
    (void)b, (void)phys, (void)pages, (void)why;
    return -1;
}

/* ---- The layer's 2D and set-up (engine2d.c's and chip.c's), as events ----------------------------------------- */
static struct { uint32_t pci_id; unsigned flags; const char *name; int present; } pci;
static int glos_app;                    /* the program a GLOS app (the fake GLOS's CORE_INIT said yes) */

/* chip.c's scan by the configuration ports (CF8h, CFCh): an app reaches no port, GLOS answering FFh for each (its
   kernel/app/dev.c), so a scan after the program became an app finds nothing */
int radeon_find(void)
{
    if (!pci.present || glos_app)
        return -1;
    memset(&radeon, 0, sizeof radeon);
    radeon.bus = 1, radeon.dev = 0;
    radeon.device_id = (uint16_t)pci.pci_id;
    radeon.flags = pci.flags;
    radeon.name = pci.name;
    pci_reads++;
    return 0;
}
/* chip.c's radeon_chip_by_id on radeon.h's list (W5: the window's pre-flight reads chip.c's table, its own copy gone;
   test_radeon_chipid checks chip.c's against the list) */
const char *radeon_chip_by_id(unsigned id, unsigned *flags)
{
    static const struct { uint16_t id; unsigned flags; const char *name; } t[] = {
#define CHIP_ENTRY(i, f, n) { i, f, n },
        RADEON_CHIP_LIST(CHIP_ENTRY)
#undef CHIP_ENTRY
    };
    unsigned k;
    for (k = 0; k < sizeof t / sizeof t[0]; k++)
        if (t[k].id == id) {
            *flags = t[k].flags;
            return t[k].name;
        }
    return NULL;
}
void radeon_engine_setup(int bpp, int pitch_bytes) { setups++; note("setup %d %d", bpp, pitch_bytes); }
void radeon_set_target(uint32_t off, int pitch_bytes, int bpp)
{
    note("target %x %d %d", (unsigned)off, pitch_bytes, bpp);
}
void radeon_set_clip(int x0, int y0, int x1, int y1) { note("clip %d %d %d %d", x0, y0, x1, y1); }
void radeon_fill(int x, int y, int w_, int h, uint32_t v) { note("fill %d %d %d %d %x", x, y, w_, h, (unsigned)v); }
void radeon_copy(int sx, int sy, int dx, int dy, int w_, int h)
{
    note("copy %d %d %d %d %d %d", sx, sy, dx, dy, w_, h);
}
void radeon_copy_from(uint32_t src, int sp, int sx, int sy, int dx, int dy, int w_, int h)
{
    note("copyfrom %x %d %d %d %d %d %d %d", (unsigned)src, sp, sx, sy, dx, dy, w_, h);
}
void radeon_image(int x, int y, int w_, int h, const void *px, int stride)
{
    (void)px, (void)stride;
    note("image %d %d %d %d", x, y, w_, h);
}
void radeon_mono(int x, int y, int w_, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, unsigned f)
{
    (void)bits, (void)stride, (void)fg, (void)bg, (void)f;
    note("mono %d %d %d %d", x, y, w_, h);
}
static int sync_fail;                   /* (radeon_sync times out) */
int radeon_sync(uint32_t timeout_us)
{
    note("sync");
    if (sync_fail)
        return -1;
    if (radeon_cp_running())
        return radeon_cp_idle_wait(timeout_us);
    return busy ? -1 : 0;
}
uint32_t rg_radeon_color_off(int front)
{
    if (!rg_radeon.double_buffer)
        return rg_radeon.front_off;
    return rg_radeon.front_is_a == !!front ? rg_radeon.front_off : rg_radeon.back_off;
}

/* ---- The fake GLOS -------------------------------------------------------------------------------------------- */
#define WINDOW 77u
static struct glos_gpu_share share;
static struct {
    unsigned machine;
    unsigned vendor, device, regs_bytes, engine, vram;
    int gpuwin;
    struct glos_format fmt;
    unsigned surf_off, surf_pitch;
    int surf_w, surf_h;
    unsigned next_off, live[8], nlive;
    int window_open, gpu_calls, gpu_held, claims, releases, locks, unlocks, frees;
    int presenting, calls_in_present, ends;
    unsigned gen, end_front, end_pitch;
    int origin_x, origin_y;
    int inits, already;                 /* CORE_INITs asked; answered GLOS_E_INIT, GLOS_WHY_ALREADY */
    int stat_calls, stat_err;           /* SYS STAT's PCI list asked; refused with this error (0: given) */
    int begin_err;                      /* BEGIN's answer when set (GLOS_E_REFUSED: END outside a present) */
    int take_in_end, end_takes;         /* takes GLOS will make inside END (its safe point); made */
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

/* GLOS's list of PCI functions (SYS STAT, GLOS_STAT_PCI): athlon64's bridges and HDA, and the Radeon on PCI */
static int pci_list(struct glos_sys_stat *q)
{
    static const struct { unsigned char bus, dev, fn, cls, sub; unsigned short vendor, device; } fixed[] = {
        { 0, 0, 0, 6, 0, 0x1106, 0x0204 }, { 0, 2, 0, 6, 4, 0x1106, 0xA238 }, { 4, 1, 0, 4, 3, 0x1106, 0x3288 } };
    struct glos_sys_pci *out = ds_ptr(q->buffer), e;
    unsigned i, n = 0;
    G.stat_calls++;
    if (G.stat_err)
        return G.stat_err;
    if (q->kind != GLOS_STAT_PCI || !out)
        return GLOS_E_ARGUMENT;
    for (i = 0; i < 5; i++) {
        memset(&e, 0, sizeof e);
        e.size = sizeof e;
        e.irq = 0xFF;
        if (i < 3) {
            e.bus = fixed[i].bus, e.dev = fixed[i].dev, e.fn = fixed[i].fn;
            e.class_code = fixed[i].cls, e.subclass = fixed[i].sub;
            e.vendor = fixed[i].vendor, e.device = fixed[i].device;
        } else if (pci.present) {               /* (the Radeon, then its second function: a display, not VGA) */
            e.bus = 2, e.dev = 0, e.fn = (unsigned char)(i - 3);
            e.class_code = 3, e.subclass = i == 3 ? 0 : 0x80;
            e.vendor = 0x1002, e.device = (unsigned short)(i == 3 ? pci.pci_id : 0x71E6);
        } else
            continue;
        if ((n + 1) * sizeof e > q->room) {
            q->length = (n + 1) * (unsigned)sizeof e;
            q->count = n;
            return GLOS_E_ROOM;
        }
        out[n++] = e;
    }
    q->length = n * (unsigned)sizeof e;
    q->count = n;
    return 0;
}

static void glos_take(int quiet);

int rg_glos_call(unsigned fn, void *s)
{
    unsigned i;
    if (G.presenting && fn != GLOS_DRAW_PRESENT_END) {
        G.calls_in_present++;
        return GLOS_E_REFUSED;
    }
    if (fn == GLOS_CORE_VERSION) {
        struct glos_version *v = s;
        v->major = GLOS_MAJOR, v->minor = 41, v->machine = G.machine;
        v->functions[GLOS_AREA_DRAW][0] |= 1u << 12 | 1u << 13;
        return 0;
    }
    if (fn == GLOS_CORE_INIT) {                 /* (an app from the first; again: "already", as GLOS's init()) */
        G.inits++;
        if (glos_app) {
            ((struct glos_init *)s)->why = GLOS_WHY_ALREADY;
            G.already++;
            return GLOS_E_INIT;
        }
        glos_app = 1;
        return 0;
    }
    if (fn == GLOS_SYS_STAT)
        return pci_list(s);
    if (fn == GLOS_DRAW_GPU) {
        struct glos_gpu *g = s;
        note("GPU");
        G.gpu_calls++;
        g->vendor = G.vendor, g->device = G.device, g->revision = 0, g->vram = G.vram;
        g->regs = 0x100000, g->base = 0x200000, g->share = 0x300000;
        g->regs_bytes = G.regs_bytes, g->fb_phys = 0xD0000000u, g->regs_phys = 0xFDEF0000u;
        g->surf_offset = G.surf_off, g->surf_pitch = G.surf_pitch, g->surf_w = G.surf_w, g->surf_h = G.surf_h;
        g->surf_format = G.fmt;
        g->gpuwin = g->gpuwin == 1 && G.gpuwin;
        G.claims += (int)g->gpuwin;
        G.gpu_held = 1;
        if (g->size >= 104)
            memcpy((unsigned char *)g + 100, &G.engine, 4);
        share.held = 0;
        return 0;
    }
    if (fn == GLOS_WIN_CREATE) {
        note("WIN");
        ((struct glos_win_create *)s)->handle = WINDOW;
        G.window_open = 1;
        return 0;
    }
    if (fn == GLOS_WIN_SHOW)
        return 0;
    if (fn == GLOS_CORE_CLOSE) {
        note("CLOSE");
        if (((struct glos_close *)s)->handle == WINDOW)
            G.window_open = 0;
        return 0;
    }
    if (fn == GLOS_DRAW_VRAM) {
        struct glos_vram *v = s;
        if (v->op == 1) {
            G.frees++;
            for (i = 0; i < G.nlive; i++)
                if (G.live[i] == v->offset) {
                    G.live[i] = G.live[--G.nlive];
                    return 0;
                }
            return GLOS_E_ARGUMENT;
        }
        if (G.nlive == 8 || v->align < 4096)
            return GLOS_E_MEMORY;
        v->offset = G.next_off;
        v->bytes = v->most ? v->most : v->least;
        if (v->offset + v->bytes > 6u << 20)        /* (the heap: 1-6 MB of the 8, below the GART's table) */
            v->bytes = (6u << 20) - v->offset;
        if (v->bytes < v->least)
            return GLOS_E_MEMORY;
        G.next_off = (G.next_off + v->bytes + 4095u) & ~4095u;
        G.live[G.nlive++] = v->offset;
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
            G.gpu_held = 0;
        } else {
            note("UNLOCK");
            G.unlocks++;
        }
        share.held = 0;
        return 0;
    }
    if (fn == GLOS_DRAW_PRESENT_BEGIN) {
        struct glos_present_begin *b = s;
        struct glos_rect_xywh r;
        note("BEGIN");
        if (G.begin_err)
            return G.begin_err;
        b->flags = 0;
        b->origin_x = G.origin_x, b->origin_y = G.origin_y;
        b->surf_offset = G.surf_off, b->surf_pitch = G.surf_pitch, b->surf_w = G.surf_w, b->surf_h = G.surf_h;
        b->surf_format = G.fmt;
        r.x = G.origin_x, r.y = G.origin_y, r.w = 64, r.h = 48;
        if (b->gen == G.gen && b->gen)
            b->flags |= GLOS_PRESENT_SAME;
        else
            memcpy(ds_ptr(b->rects), &r, sizeof r);
        b->gen = G.gen;
        b->n_rects = 1;
        G.presenting = 1;
        return 0;
    }
    if (fn == GLOS_DRAW_PRESENT_END) {
        struct glos_present_end *e = s;
        note("END %x", e->front_offset);
        G.presenting = 0;
        G.ends++;
        G.end_front = e->front_offset, G.end_pitch = e->front_pitch;
        if (G.take_in_end) {                    /* (GLOS's safe point: the engine taken and given back in the call) */
            G.take_in_end--;
            G.end_takes++;
            note("TAKE");
            glos_take(1);                       /* (held cleared, lost moved, the CP quieted, the blocks scribbled) */
            share.held = 1;                     /* (the engine the program's again before END returns) */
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

/* GLOS taking the engine for a session and giving it back (rg/settle.c's settle: the ring drained, its CP quieted) */
static void glos_take(int quiet)
{
    share.held = 0;
    share.lost++;
    memset(view + (1u << 20), 0xA5, 5u << 20);  /* (no block copied out and back: their contents undefined, W2 2026-12-19;
                                                   the GART's table, a range GLOS keeps, as it was) */
    if (quiet) {
        regs[RADEON_CP_CSQ_CNTL / 4] = RADEON_CSQ_PRIDIS_INDDIS;
        regs[RADEON_SCRATCH_UMSK / 4] = 0;
        regs[RADEON_CP_RB_CNTL / 4] |= RADEON_RB_NO_UPDATE;
    }
}

/* ---- The log (rg_logf's lines: the DGL-WARN ones the program's log has) ------------------------------------------ */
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

/* ---- The cases ------------------------------------------------------------------------------------------------ */
static struct glos_format fmt565 = { 16, 11, 5, 5, 6, 0, 5, { 0, 0 } };
static struct glos_format fmt8888 = { 32, 16, 8, 8, 8, 0, 8, { 0, 0 } };

/* Everything as at a program's start: the X1650 Pro (RV530, PCIe) under GLOS with GPUWIN, owned, a 1024x768x16
   desktop */
static void fresh(void)
{
    rg_glwin_close(1);                          /* (glwin.c's state given back: its pre-flight's answer too) */
    memset(&w, 0, sizeof w);
    memset(&G, 0, sizeof G);
    memset(&share, 0, sizeof share);
    memset(&rg_lock, 0, sizeof rg_lock);
    memset(&rg_radeon, 0, sizeof rg_radeon);
    memset(regs, 0, sizeof regs);
    memset(pcie, 0, sizeof pcie);
    memset(ds_tab, 0, sizeof ds_tab);
    glos_app = 0;
    logbuf[0] = 0;
    radeon_cp_forget();
    radeon_cp_lost = radeon_cp_stuck = radeon_stalled = radeon_cp_renewed = radeon_dead = 0;
    regs[RADEON_MC_FB_LOCATION / 4] = 0x1FFF0000u;
    regs[RADEON_MC_AGP_LOCATION / 4] = 0x27FF2000u;
    busy = bad_writes = mcind_writes = pci_reads = recovers = resets = frees = setups = dos_live = 0;
    bus_at_pci = -1;
    badbuf[0] = 0;
    pci.present = 1, pci.pci_id = 0x71C6, pci.flags = RADEON_R300 | RADEON_R500 | RADEON_RV530 | RADEON_PCIE;
    pci.name = "Radeon X1650 Pro (RV530)";
    G.machine = GLOS_MACHINE_GPUWIN | GLOS_MACHINE_DESKTOP;
    G.vendor = 0x1002, G.device = 0x71C6, G.regs_bytes = 0x10000, G.engine = GLOS_GPU_ENGINE_OWNED, G.vram = 8u << 20;
    G.gpuwin = 1;
    G.fmt = fmt565, G.surf_off = 0, G.surf_pitch = 2048, G.surf_w = 1024, G.surf_h = 768;
    G.next_off = 1u << 20;
    G.gen = 5, G.origin_x = 100, G.origin_y = 50;
    unsetenv("DGL_GLWIN");
    unsetenv("DGL_RADEON_RING");
    CLEAR();
}

static rg_open opts(int w_, int h, int depth)
{
    rg_open o;
    memset(&o, 0, sizeof o);
    o.width = w_, o.height = h, o.color_bits = 16, o.depth_bits = depth, o.double_buffer = 1;
    o.heap_kb = 1024;
    return o;
}

static void test_preflight(void)
{
    const rg_device *d = &rg_radeon_win_device;

    /* No Radeon on PCI (a Matrox's desktop): no DRAW_GPU at all, no window */
    fresh();
    pci.present = 0;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    CHECK_EQ(G.claims, 0);

    /* DGL_GLWIN=soft: the software window, nothing asked */
    fresh();
    setenv("DGL_GLWIN", "soft", 1);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    CHECK_EQ(pci_reads, 0);

    /* The X1650 Pro: yes; the claim asked for (gpuwin 1); the chip set from DRAW_GPU, no register touched */
    fresh();
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(G.claims, 1);
    CHECK_EQ(G.releases, 0);
    CHECK_EQ(radeon.bus, 0xFF);
    CHECK_EQ(radeon.dev, 31);
    CHECK_EQ(radeon.device_id, 0x71C6);
    CHECK((radeon.flags & RADEON_PCIE) && (radeon.flags & RADEON_R500));
    CHECK_EQ(radeon.cursor_reserved, RADEON_R500_CURSOR_OFF(8u << 20));
    CHECK_EQ(radeon.vram_bytes, radeon.cursor_reserved);
    CHECK(radeon.fb == view);
    CHECK(radeon.mmio == (volatile uint8_t *)regs);
    CHECK_EQ(G.locks, 0);
    CHECK_EQ(d->window_ok(), 1);                /* (asked again: the same answer, no second DRAW_GPU) */
    CHECK_EQ(G.gpu_calls, 1);

    /* Each refusal: the software window, the card given back */
    fresh();
    G.vendor = 0x102B, G.device = 0x0525;       /* (a Radeon on PCI, GLOS's desktop on a Matrox) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.releases, 1);
    CHECK(strstr(rg_glwin_why(), "not an ATI card") != NULL);
    fresh();
    G.device = 0x71C2;                          /* (another Radeon than the one found) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK(strstr(rg_glwin_why(), "isn't the Radeon found") != NULL);
    fresh();
    pci.pci_id = G.device = 0x4C57, pci.flags = RADEON_HAS_TCL | RADEON_TILED_Z, pci.name = "Radeon Mobility 7500 (M7)";
    CHECK_EQ(d->window_ok(), 0);
    CHECK(strstr(rg_glwin_why(), "W4") != NULL);
    CHECK_EQ(G.releases, 1);
    fresh();
    G.engine = 0;                               /* (GLOS's desktop driver keeps the engine) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK(strstr(rg_glwin_why(), "OWNED") != NULL);
    fresh();
    G.regs_bytes = 0x4000;
    CHECK_EQ(d->window_ok(), 0);
    CHECK(strstr(rg_glwin_why(), "32 KB") != NULL);
    fresh();
    G.surf_pitch = 2800, G.surf_w = 1400, G.surf_h = 1050;      /* (t42pro's VBE 1400x1050x16) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK(strstr(rg_glwin_why(), "64-byte") != NULL);
    fresh();
    G.surf_pitch = 2816;                        /* (GLOS's 4F06 pitch: taken) */
    G.surf_w = 1400, G.surf_h = 1050;
    CHECK_EQ(d->window_ok(), 1);
    fresh();
    G.fmt.bpp = 8;
    CHECK_EQ(d->window_ok(), 0);                /* (glwin.c's: 565 or x888) */
    CHECK_EQ(G.releases, 1);
    fresh();
    G.machine = GLOS_MACHINE_DESKTOP;           /* (no GPUWIN) */
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
}

/* Another device's pre-flight refusing the chip (the Matrox's opt-in path, DGL_GLWIN=present, on a Radeon's desktop) */
static int other_chip(const rg_glwin_gpu *g, int bpp)
{
    (void)bpp;
    rg_set_error("not a Matrox card (vendor %04x)", g->vendor);
    return -1;
}
static const rg_device other_dev = { .name = "mga" };
static const rg_glwin_dev other = { &other_dev, other_chip, NULL, NULL, NULL };

static void test_two_devices(void)
{
    int bpp;
    fresh();
    setenv("DGL_GLWIN", "present", 1);
    CHECK_EQ(rg_glwin_preflight(&other, &bpp), RG_GLWIN_SOFT);
    CHECK_EQ(rg_glwin_preflight(&other, &bpp), RG_GLWIN_SOFT);  /* (that device's answer kept) */
    CHECK_EQ(G.gpu_calls, 1);
    CHECK_EQ(G.releases, 1);
    CHECK_EQ(rg_radeon_win_device.window_ok(), 1);             /* (the Radeon's own pre-flight, from the start) */
    CHECK_EQ(G.gpu_calls, 2);
    CHECK_EQ(rg_glwin_preflight(&other, &bpp), RG_GLWIN_SOFT); /* (the present path the Radeon's now) */
    CHECK_EQ(G.gpu_calls, 2);
    unsetenv("DGL_GLWIN");
}

static const rg_device *open_x1650(int w_, int h, int depth, int fmt32)
{
    const rg_device *d;
    rg_open o = opts(w_, h, depth);
    rg_opened out;
    fresh();
    if (fmt32) {
        G.fmt = fmt8888, G.surf_pitch = 4096;
        o.color_bits = 32;
    }
    rg_set_error("%s", "");
    d = rg_radeon_win_device.window_ok() ? &rg_radeon_win_device : NULL;
    CHECK(d != NULL);
    if (!d)
        return NULL;
    CHECK_EQ(d->open_glos(&o, &out), 0);
    CHECK_EQ(out.width, w_);
    CHECK_EQ(out.color_bits, fmt32 ? 32 : 16);
    return d;
}

static void test_open_pcie(void)
{
    const rg_device *d = open_x1650(600, 400, 16, 0);
    uint32_t tbl;
    rg_range rr[8];
    int n, i, hit = 0;
    if (!d)
        return;
    if (getenv("UNIT_VERBOSE"))
        printf("  open: %s\n", ev);
    /* the blocks: front, back, depth, heap, rows of 608 pixels (32-pixel units), at 16 bits */
    CHECK_EQ(rg_radeon.pitch_bytes, 608 * 2);
    CHECK_EQ(rg_radeon.z_pitch_bytes, 608 * 2);
    CHECK_EQ(rg_radeon.front_off, 1u << 20);
    CHECK(rg_radeon.back_off > rg_radeon.front_off && rg_radeon.z_off > rg_radeon.back_off);
    CHECK(rg_radeon.heap_off > rg_radeon.z_off && rg_radeon.heap_end > rg_radeon.heap_off);
    CHECK_EQ(rg_radeon.depth_bits, 16);
    CHECK(rg_radeon.active);
    CHECK_EQ(radeon.fb_location, 0xC0000000u);
    /* the ring: running, AGP off, the PCIe GART's table where vramres keeps it, written through GLOS's view */
    CHECK(radeon_cp_running());
    CHECK_EQ(radeon_cp_agp_want, RADEON_AGP_OFF);
    CHECK_EQ(regs[RADEON_CP_CSQ_CNTL / 4], RADEON_CSQ_PRIBM_INDBM);
    tbl = RADEON_GART_TABLE_OFF(radeon.vram_bytes);
    CHECK_EQ(pcie[RADEON_PCIE_TX_GART_BASE], 0xC0000000u + tbl);
    CHECK(pcie[RADEON_PCIE_TX_GART_CNTL] & RADEON_PCIE_TX_GART_EN);
    CHECK((*(uint32_t *)(view + tbl) & 0xFu) == 0xCu && (*(uint32_t *)(view + tbl) >> 8) != 0);
    n = rg_vram_reserved(0x1002, 0x71C6, 8u << 20, rr, 8);
    CHECK(n > 0);
    for (i = 0; i < n && i < 8; i++)
        if (rr[i].off == tbl && rr[i].bytes == RADEON_GART_TABLE_BYTES && (rr[i].flags & RG_VRES_LAYER))
            hit = 1;
    CHECK(hit);                                 /* (the table where GLOS lends nothing) */
    CHECK(radeon_cp_varea != NULL);             /* (the R500's transform: the vertex area beside the ring) */
    /* no PCI cycle but cp.c's bus-master read, aimed where no device answers; nothing of the display's written */
    CHECK_EQ(bus_at_pci, 0xFF);
    CHECK_EQ(bad_writes, 0);
    if (bad_writes)
        printf("  display writes: %s\n", badbuf);
    CHECK_EQ(mcind_writes, 0);
    CHECK_EQ(setups, 1);
    /* the clears: both colour buffers black, depth all ones */
    CHECK(strstr(ev, "target 100000 1216 16 clip 0 0 600 400 fill 0 0 600 400 0") != NULL);
    CHECK(strstr(ev, "fill 0 0 608 400 ffffffff") != NULL);
    /* the first present happened (glwin.c's: the cleared frame) */
    CHECK_EQ(G.ends, 1);
    CHECK_EQ(G.end_front, rg_radeon.front_off);
    CHECK(rg_lock.on);
    CHECK_EQ(*rg_lock.quiet, 1u);
    CHECK_EQ(G.calls_in_present, 0);
    d->close();
}

static void test_swap(void)
{
    const rg_device *d = open_x1650(640, 480, 16, 0);
    uint32_t front, back;
    char want[160];
    if (!d)
        return;
    front = rg_radeon_color_off(1), back = rg_radeon_color_off(0);
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    /* drained before BEGIN, the copy of the finished (back) buffer into the screen at the origin, then END */
    snprintf(want, sizeof want, "sync BEGIN target 0 2048 16 clip 100 50 164 98 copyfrom %x 1280 0 0 100 50 64 48 "
             "sync END %x", (unsigned)back, (unsigned)back);
    CHECK_STR(ev, want);
    if (strcmp(ev, want))
        printf("  got: %s\n", ev);
    CHECK_EQ(rg_radeon_color_off(1), back);     /* (exchanged) */
    CHECK_EQ(rg_radeon_color_off(0), front);
    CHECK_EQ(*rg_lock.quiet, 1u);
    CHECK_EQ(G.calls_in_present, 0);
    CHECK_EQ(bad_writes, 0);
    /* a 32-bit window on a 32-bit desktop */
    d->close();
    d = open_x1650(320, 240, 24, 1);
    if (!d)
        return;
    CHECK_EQ(rg_radeon.pitch_bytes, 320 * 4);
    CHECK_EQ(rg_radeon.depth_bits, 24);
    CHECK_EQ(rg_radeon.z_pitch_bytes, 320 * 4);
    /* its present: the 32-bit frame copied as pairs of 16-bit pixels (win_radeon.c: the same bytes) */
    back = rg_radeon_color_off(0);
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    snprintf(want, sizeof want, "sync BEGIN target 0 4096 16 clip 200 50 328 98 copyfrom %x 1280 0 0 200 50 128 48 "
             "sync END %x", (unsigned)back, (unsigned)back);
    CHECK_STR(ev, want);
    if (strcmp(ev, want))
        printf("  got: %s\n", ev);
    d->close();
}

static void test_lost(void)
{
    const rg_device *d = open_x1650(640, 480, 16, 0);
    uint32_t front, back;
    unsigned locks;
    int ends;
    if (!d)
        return;
    front = rg_radeon_color_off(1), back = rg_radeon_color_off(0);
    /* GLOS took the engine for a session at the program's quiet, quieted the CP (its settle) and gave it back, copying
       none of the blocks (their contents undefined): the next swap's look renews, and that swap presents nothing */
    CHECK_EQ(rg_radeon_glwin_blocks_lost(), 0);  /* (no take yet) */
    glos_take(1);
    frees = 0;
    locks = (unsigned)G.locks;
    ends = G.ends;
    share.quiet = 0;
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    if (getenv("UNIT_VERBOSE"))
        printf("  renew: %s\n", ev);
    CHECK_EQ((unsigned)G.locks, locks + 1);
    CHECK_EQ(recovers, 0);                      /* (cplost's stop: no recovery for a quieted ring) */
    CHECK_EQ(frees, 1);                         /* (the old ring's DOS memory) */
    CHECK(radeon_cp_running());                 /* (a new one) */
    CHECK_EQ(regs[RADEON_CP_CSQ_CNTL / 4], RADEON_CSQ_PRIBM_INDBM);
    CHECK_EQ(w.renews, 1u);
    CHECK(radeon_cp_renewed && radeon_cp_lost && radeon_stalled && !radeon_cp_stuck);
    CHECK_EQ(G.ends, ends);                     /* (no present: not the front, undefined since the take, nor the frame
                                                   drawn across it) */
    CHECK(strstr(ev, "BEGIN") == NULL && strstr(ev, "copyfrom") == NULL && strstr(ev, "END") == NULL);
    CHECK_EQ(w.skipped, 1u);
    CHECK_EQ(rg_radeon_glwin_blocks_lost(), 1); /* (the drawing layer told, once: the r300 back end's cp_lost_resync gives
                                                   up what only the card held, a framebuffer object's levels) */
    CHECK_EQ(rg_radeon_glwin_blocks_lost(), 0);
    CHECK_EQ(rg_radeon_color_off(1), front);    /* (the buffers kept) */
    CHECK_EQ(share.quiet, 1u);                  /* (the new ring empty, the engine idle) */
    CHECK(strstr(ev, "setup 16 1280") != NULL);
    CHECK_EQ(bad_writes, 0);
    /* the drawing layer's answer (the r300 back end's cp_lost_resync): flags cleared, the ring kept */
    radeon_cp_renewed = 0, radeon_cp_lost = radeon_cp_stuck = radeon_stalled = 0;
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);       /* (the next swap: the frame drawn after the renew, the back buffer) */
    CHECK_EQ(G.ends, ends + 1);
    CHECK_EQ(G.end_front, back);
    CHECK_EQ(rg_radeon_color_off(1), back);     /* (exchanged) */
    /* quiet only with the engine idle and the ring empty: a swap that leaves the engine busy leaves it 0 */
    w.skip = 1;
    busy = 1;
    share.quiet = 0;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(share.quiet, 0u);
    busy = 0;
    w.skip = 1;
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(share.quiet, 1u);
    CHECK_EQ(w.skipped, 3u);

    /* the lock moved with the CP left running and idle (GLOS's turn without a settle): an ordinary stop */
    glos_take(0);
    frees = 0, recovers = 0;
    CHECK_EQ(d->sync(), 0);
    CHECK_EQ(w.renews, 2u);
    CHECK_EQ(recovers, 0);
    CHECK_EQ(frees, 1);
    CHECK(radeon_cp_running());
    radeon_cp_renewed = 0, radeon_cp_lost = radeon_cp_stuck = radeon_stalled = 0;

    /* cp.c's own waits found the ring lost (the program touched the card before its look): rg_radeon_glwin_renew after
       radeon_cp_lost_stop */
    regs[RADEON_CP_CSQ_CNTL / 4] = RADEON_CSQ_PRIDIS_INDDIS;
    CHECK_EQ(radeon_cp_idle_wait(1000000u), 0);                 /* (cplost: lost, held) */
    CHECK(radeon_cp_lost);
    radeon_cp_lost_stop();
    CHECK(!radeon_cp_running());
    CHECK_EQ(rg_radeon_glwin_renew(), 0);
    CHECK(radeon_cp_running());
    CHECK(!radeon_cp_lost && !radeon_cp_renewed && !radeon_stalled && !radeon_cp_stuck);
    CHECK_EQ(w.renews, 3u);

    /* the close: the ring stopped (the GART's registers as found), the blocks, the window and the lock given back */
    frees = 0;
    CLEAR();
    d->close();
    CHECK(!radeon_cp_running());
    CHECK(!(pcie[RADEON_PCIE_TX_GART_CNTL] & RADEON_PCIE_TX_GART_EN));
    CHECK_EQ(frees, 1);
    CHECK_EQ(G.nlive, 0u);
    CHECK_EQ(G.window_open, 0);
    CHECK_EQ(G.unlocks, 1);
    CHECK(!rg_lock.on);
    CHECK(!rg_radeon.active);
    CHECK_EQ(bad_writes, 0);
    CHECK_EQ(rg_radeon_glwin_renew(), -1);      /* (no window) */
    CHECK_EQ(rg_radeon_glwin_blocks_lost(), 0);
}

/* GLOS's take at its safe point, inside PRESENT_END (which comes after the fence every frame, whatever BEGIN said): the
   swap looks at the lock as END returns, so the take is resynchronised (a new ring, blocks_lost) before the next
   frame's first ring write; no swap skipped (nothing was drawn across the take), the old front never presented */
static void test_take_in_end(void)
{
    const rg_device *d;
    rg_open o = opts(640, 480, 16);
    rg_opened out;
    uint32_t back, f;
    int ends;
    const char *t, *u;
    d = open_x1650(640, 480, 16, 0);
    if (!d)
        return;
    back = rg_radeon_color_off(0);
    G.take_in_end = 1;
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    if (getenv("UNIT_VERBOSE"))
        printf("  take in END: %s\n", ev);
    CHECK_EQ(G.end_takes, 1);
    CHECK_EQ(G.end_front, back);                /* (this frame presented before the take: copies fenced, then END) */
    t = strstr(ev, "TAKE"), u = strstr(ev, "setup 16 1280");
    CHECK(t != NULL && u != NULL && t < u);     /* (the resync in the swap, after END: the ring made new) */
    CHECK_EQ(w.renews, 1u);
    CHECK_EQ(w.skip, 0);                        /* (nothing drawn across the take: the next frame presented) */
    CHECK(radeon_cp_running() && regs[RADEON_CP_CSQ_CNTL / 4] == RADEON_CSQ_PRIBM_INDBM);
    CHECK(radeon_cp_renewed && radeon_cp_lost);  /* (the drawing layer's next check: state and textures again) */
    CHECK_EQ(rg_radeon_glwin_blocks_lost(), 1);
    CHECK_EQ(*rg_lock.lost, rg_lock.seen);
    /* the next frame's first ring write goes to the new ring, fetched */
    radeon_cp_renewed = 0, radeon_cp_lost = radeon_cp_stuck = radeon_stalled = 0;
    radeon_cp_reg(RADEON_GUI_SCRATCH_REG0, 0x1234u);
    CHECK_EQ(radeon_cp_idle_wait(100000u), 0);
    CHECK(!radeon_cp_lost && !radeon_cp_stuck);
    /* ... and that frame presented from the back buffer, then the buffers exchanged */
    ends = G.ends;
    f = rg_radeon_color_off(0);
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(G.ends, ends + 1);
    CHECK(strstr(ev, "copyfrom") != NULL);
    CHECK_EQ(G.end_front, f);
    CHECK_EQ(rg_radeon_color_off(1), f);
    /* BEGIN refused (GLOS on the screen): END outside the present still comes, and its take is resynchronised too */
    G.begin_err = GLOS_E_REFUSED;
    G.take_in_end = 1;
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK(strstr(ev, "copyfrom") == NULL);
    CHECK_EQ(G.end_takes, 2);
    CHECK_EQ(w.renews, 2u);
    CHECK_EQ(w.skip, 0);
    CHECK_EQ(*rg_lock.lost, rg_lock.seen);
    CHECK(radeon_cp_running() && regs[RADEON_CP_CSQ_CNTL / 4] == RADEON_CSQ_PRIBM_INDBM);
    G.begin_err = 0;
    radeon_cp_renewed = 0, radeon_cp_lost = radeon_cp_stuck = radeon_stalled = 0;
    ends = G.ends;
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);       /* (the next frame presented) */
    CHECK_EQ(G.ends, ends + 1);
    CHECK(strstr(ev, "copyfrom") != NULL);
    d->close();
    CHECK_EQ(bad_writes, 0);

    /* the open's first present: a take in its END resynchronised before open_glos returns (before the drawing layer's
       state goes into the ring), the first frame presented */
    fresh();
    d = &rg_radeon_win_device;
    CHECK_EQ(d->window_ok(), 1);
    G.take_in_end = 1;
    CHECK_EQ(d->open_glos(&o, &out), 0);
    CHECK_EQ(G.end_takes, 1);
    CHECK_EQ(w.renews, 1u);
    CHECK_EQ(w.skip, 0);
    CHECK_EQ(*rg_lock.lost, rg_lock.seen);
    CHECK(radeon_cp_running() && regs[RADEON_CP_CSQ_CNTL / 4] == RADEON_CSQ_PRIBM_INDBM);
    CHECK_EQ(share.quiet, 1u);                  /* (the new ring empty, the engine idle) */
    radeon_cp_renewed = 0, radeon_cp_lost = radeon_cp_stuck = radeon_stalled = 0;
    ends = G.ends;
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK_EQ(G.ends, ends + 1);
    CHECK(strstr(ev, "copyfrom") != NULL);
    d->close();
    CHECK_EQ(bad_writes, 0);
}

static void test_enter(void)
{
    const rg_device *d = open_x1650(320, 200, 0, 0);
    rg_surface s;
    uint8_t px[4 * 16];
    unsigned locks;
    if (!d)
        return;
    /* GLOS has the engine (a session, not yet back): each entry takes the lock before the engine */
    share.held = 0;
    locks = (unsigned)G.locks;
    CLEAR();
    d->fill(0, 0, 8, 8, 1);
    CHECK_EQ((unsigned)G.locks, locks + 1);
    CHECK(strncmp(ev, "LOCK fill", 9) == 0);
    share.held = 0;
    CLEAR();
    CHECK_EQ(d->surface(RG_SURF_BACK, &s), 0);
    d->target(&s);
    CHECK(strncmp(ev, "LOCK target", 11) == 0);
    share.held = 0;
    CLEAR();
    d->copy(0, 0, 8, 8, 4, 4);
    CHECK(strncmp(ev, "LOCK copy", 9) == 0);
    share.held = 0;
    CLEAR();
    (void)d->idle();
    CHECK(strncmp(ev, "LOCK", 4) == 0);
    share.held = 0;
    CLEAR();
    CHECK_EQ(d->read(1, 0, 0, 4, 4, px, 16), 0);
    CHECK(strncmp(ev, "LOCK sync", 9) == 0);
    CHECK_EQ(*rg_lock.quiet, 0u);               /* (read back by the CPU, not quiet: a take now would leave the
                                                   blocks undefined, GLOS copying none) */
    /* no full-screen open, no mode list but the window's, no cursor */
    CHECK_EQ(d->open(&(rg_open){ .width = 640, .height = 480 }, &(rg_opened){ 0 }), -1);
    CHECK(d->cursor_load == NULL && d->flip_poll == NULL && d->async_swap == NULL);
    CHECK(d->window_modes(NULL, 0) > 0);
    CHECK_EQ(d->probe(), 0);
    d->close();
    CHECK_EQ(d->probe(), -1);
}

static void test_aic(void)
{
    const rg_device *d;
    rg_open o = opts(640, 480, 16);
    rg_opened out;
    /* t42pro's RV350 (AGP, run as PCI: the AIC's GART), its BIOS's map: room above the frame buffer */
    fresh();
    pci.pci_id = G.device = 0x4E50, pci.flags = RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350;
    pci.name = "Radeon Mobility 9600 (M10, RV350)";
    G.regs_bytes = 0x8000, G.vram = 8u << 20;
    d = &rg_radeon_win_device;
    CHECK_EQ(d->window_ok(), 1);
    CHECK(!(radeon.flags & RADEON_PCIE));
    CHECK_EQ(radeon.cursor_reserved, 0u);
    CHECK_EQ(radeon.vram_bytes, 8u << 20);
    CHECK_EQ(d->open_glos(&o, &out), 0);
    CHECK(radeon_cp_running());
    CHECK_EQ(radeon_cp_gart_start, 0x28000000u);
    CHECK(regs[RADEON_AIC_CNTL / 4] & RADEON_PCIGART_TRANSLATE_EN);
    CHECK_EQ(radeon.fb_location, 0u);           /* (MC_FB_LOCATION's start, 1fff0000's low half: 0) */
    CHECK(radeon_cp_varea == NULL);             /* (the RV350's transform off by default: no vertex area) */
    CHECK_EQ(bad_writes, 0);
    CHECK_EQ(pci_reads, 0);                     /* (found in GLOS's list; no bus-master read on AGP: no PCI cycle) */
    d->close();
    CHECK_EQ(regs[RADEON_MC_AGP_LOCATION / 4], 0x27FF2000u);   /* (as found) */
    CHECK(!(regs[RADEON_AIC_CNTL / 4] & RADEON_PCIGART_TRANSLATE_EN));

    /* the AIC's translation found on (a killed program's, 2026-12-20, before GLOS's settle turned it off): the window's
       ring sets its own table up, and its close leaves the translation off (cp.c's release: its table is freed) */
    fresh();
    pci.pci_id = G.device = 0x4E50, pci.flags = RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350;
    pci.name = "Radeon Mobility 9600 (M10, RV350)";
    G.regs_bytes = 0x8000, G.vram = 8u << 20;
    regs[RADEON_AIC_CNTL / 4] = 1u, regs[RADEON_AIC_PT_BASE / 4] = 0x5000u;
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(d->open_glos(&o, &out), 0);
    CHECK(radeon_cp_running());
    CHECK(regs[RADEON_AIC_PT_BASE / 4] != 0x5000u);
    d->close();
    CHECK_EQ(regs[RADEON_AIC_CNTL / 4], 0);

    /* the frame buffer claiming every address (the 7000's BIOS): no ring, never mc_make_room */
    fresh();
    pci.pci_id = G.device = 0x4E50, pci.flags = RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350;
    regs[RADEON_MC_FB_LOCATION / 4] = 0xFFFF0000u;
    G.regs_bytes = 0x8000;
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(d->open_glos(&o, &out), 0);
    CHECK(!radeon_cp_running());
    CHECK_EQ(bad_writes, 0);                    /* (MC_FB_LOCATION not written) */
    CHECK_EQ(regs[RADEON_MC_FB_LOCATION / 4], 0xFFFF0000u);
    CHECK(strstr(ev, "fill 0 0 640 480 0") != NULL);           /* (cleared by register writes) */
    d->close();
}

/* SDL's GLOS video driver's order (gl/tools/sdl/patches/0008, 0012): the program made an app at SDL's video start
   (GLOS_BecomeApp's CORE_INIT), then dglSetWaitHook and dglInit, whose dgl_glos_want and window pick each ask
   rg_window_device (window_ok twice), then the open and the swaps. An app reaches no port, so chip.c's scan finds
   nothing there (the W2 run's PrBoom, FW1 and Echoes: the software window, no line said): the Radeon is GLOS's list's. */
static void test_sdl_order(void)
{
    const rg_device *d = &rg_radeon_win_device;
    struct glos_init in;
    rg_open o = opts(640, 480, 16);
    rg_opened out;

    fresh();
    memset(&in, 0, sizeof in);
    in.size = sizeof in, in.major = GLOS_MAJOR;
    CHECK_EQ(rg_glos_call(GLOS_CORE_INIT, &in), 0);    /* (SDL's GLOS_BecomeApp) */
    CHECK_EQ(radeon_find(), -1);                        /* (what the pre-flight's scan saw from here: nothing) */
    pci_reads = 0;
    CHECK_EQ(d->window_ok(), 1);                        /* (dgl_glos_want's rg_window_device) */
    CHECK_EQ(d->window_ok(), 1);                        /* (dglInit's) */
    CHECK_EQ(G.gpu_calls, 1);
    CHECK_EQ(G.claims, 1);
    CHECK_EQ(G.already, 1);                             /* (glwin.c's CORE_INIT: "already an app", taken) */
    CHECK_EQ(G.stat_calls, 1);                          /* (GLOS's list asked once) */
    CHECK_EQ(pci_reads, 0);                             /* (no port touched) */
    CHECK_EQ(radeon.device_id, 0x71C6);
    CHECK((radeon.flags & RADEON_PCIE) && (radeon.flags & RADEON_R500));       /* (PCIe from the ID) */
    CHECK_EQ(log_count("DGL-WARN GLWIN"), 0);
    CHECK_EQ(d->open_glos(&o, &out), 0);
    CHECK(radeon_cp_running());
    CLEAR();
    CHECK_EQ(d->swap(1), RG_SWAP_TARGET);
    CHECK(strstr(ev, "BEGIN") != NULL && strstr(ev, "copyfrom") != NULL && strstr(ev, "END") != NULL);
    CHECK_EQ(log_count("DGL-WARN GLWIN"), 0);
    d->close();

    /* t42pro's RV350, AGP: found the same way, no PCIe GART from its ID */
    fresh();
    glos_app = 1;
    pci.pci_id = G.device = 0x4E50, G.regs_bytes = 0x8000;
    CHECK_EQ(d->window_ok(), 1);
    CHECK(!(radeon.flags & RADEON_PCIE) && (radeon.flags & RADEON_RV350));
    CHECK_EQ(pci_reads, 0);

    /* No Radeon in GLOS's list (a Matrox's desktop): not looked for by the ports, nothing said */
    fresh();
    glos_app = 1;
    pci.present = 0;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    CHECK_EQ(log_count("DGL-WARN"), 0);

    /* GLOS refusing its list: an app has no way to find the card; said once, the next device's window */
    fresh();
    glos_app = 1;
    G.stat_err = GLOS_E_FUNCTION;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    CHECK_EQ(log_count("DGL-WARN GLWIN no Radeon looked for"), 1);
    /* ... and a program not yet an app (GLQuake's order: glwin.c's CORE_INIT is the first) by the ports */
    fresh();
    G.stat_err = GLOS_E_FUNCTION;
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(pci_reads, 1);
    CHECK_EQ(G.claims, 1);
    CHECK_EQ(log_count("DGL-WARN"), 0);

    /* Every fall-back to the software window on a Radeon's desktop said once: DGL_GLWIN asking for it, a refusal after
       DRAW_GPU */
    fresh();
    setenv("DGL_GLWIN", "soft", 1);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(G.gpu_calls, 0);
    CHECK_EQ(log_count("DGL-WARN GLWIN DGL_GLWIN=soft"), 1);
    unsetenv("DGL_GLWIN");
    fresh();
    glos_app = 1;
    G.engine = 0;
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(d->window_ok(), 0);
    CHECK_EQ(log_count("DGL-WARN GLWIN no present path"), 1);
    CHECK(strstr(logbuf, "OWNED") != NULL);
    CHECK_EQ(G.releases, 1);
}

static void test_refused_open(void)
{
    const rg_device *d;
    rg_open o = opts(640, 480, 16);
    rg_opened out;
    /* a command processor already on (another program's ring, no settle): no window, the card given back */
    fresh();
    regs[RADEON_CP_CSQ_CNTL / 4] = RADEON_CSQ_PRIBM_INDBM;
    d = &rg_radeon_win_device;
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(d->open_glos(&o, &out), -1);
    CHECK(strstr(rg_error(), "a command processor runs") != NULL);
    CHECK_EQ(G.releases, 1);
    CHECK_EQ(G.nlive, 0u);
    CHECK_EQ(G.window_open, 0);
    CHECK_EQ(d->window_ok(), 0);                /* (the next dglInit: the software window) */
    /* the engine busy */
    fresh();
    busy = 1;
    CHECK_EQ(d->window_ok(), 1);
    CHECK_EQ(d->open_glos(&o, &out), -1);
    CHECK(strstr(rg_error(), "busy") != NULL);
    busy = 0;
    /* the engine not idle after the clear, the ring started: the ring stopped and given back before the open fails */
    fresh();
    CHECK_EQ(d->window_ok(), 1);
    sync_fail = 1;
    CHECK_EQ(d->open_glos(&o, &out), -1);
    sync_fail = 0;
    CHECK(strstr(rg_error(), "not idle after") != NULL);
    CHECK(!radeon_cp_running());
    CHECK_EQ(dos_live, 0);
    CHECK_EQ(G.releases, 1);
    CHECK_EQ(G.nlive, 0u);
}

/* Plain DOS, no GLOS (Loop A's conformance on a Matrox, 12-19): the pre-flight asks GLOS nothing (rg_glos_call's gate
   is unset there: a call would jump through nothing), the card found by the configuration ports or not at all. */
static void test_no_glos(void)
{
    fresh();
    G.machine = 0;
    (void)rg_radeon_win_device.window_ok();
    CHECK_EQ(G.stat_calls, 0);
    fresh();
    G.machine = 0;
    pci.present = 0;
    CHECK_EQ(rg_radeon_win_device.window_ok(), 0);
    CHECK_EQ(G.stat_calls, 0);
}

int unit_main(void)
{
    radeon_log = say;
    rg_set_log(logline);
    rg_set_error("%s", "");
    test_no_glos();
    test_preflight();
    test_two_devices();
    test_sdl_order();
    test_open_pcie();
    test_swap();
    test_lost();
    test_take_in_end();
    test_enter();
    test_aic();
    test_refused_open();
    return 0;
}

#endif
