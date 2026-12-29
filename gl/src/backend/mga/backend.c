/* backend.c - GL's Matrox drawing back end: its table (backend.h; docs/b1.md),
 * on the Matrox device (hal/src/rg/mga.c). */
#include "mga_be.h"
#include "mga/setup.h"
#include "mga/warp.h"
#include <stdlib.h>
#include <string.h>

const dgl_backend *dgl_be = &dgl_mga_backend;

/* What glGet and the extensions report: the chip's record (zeros before a
 * card is found, as GL reports before dglInit). */
static void caps(dgl_caps *c)
{
    memset(c, 0, sizeof *c);
    c->renderer = mga.name ? mga.name : "Matrox";
    c->texture_units = mga.has_dual_tex ? 2 : 1;
    c->max_texture_size = mga.max_tex_size ? mga.max_tex_size : 1024;
    c->fog_coord = 1;                           /* (GL_EXT_fog_coord: a factor a vertex from eye_d) */
    c->q_rhw = 1;                               /* (texq.c: q in the setup's q and the WARP's 1/w, emit.c's project_q) */
}

static void stats(dgl_be_stats *s)
{
    /* (zeroed as the other back ends' are: the T&L counters were the caller's stack, printed as DGL-STAT's tnl/s and
     * a DGL-TNLSTAT line on a G450, bench C 2026-11-27) */
    memset(s, 0, sizeof *s);
    s->tris = setup_stats.tris;
    s->tris_offloaded = warp_tris;
    s->mem_used = dgl_vram_used();
}

#ifdef MGA_PROF
/* DGL-MICRO, at start with DGL_STATS=3 in PROF=1 builds: what single
 * operations cost (in 86Box the emulated cycles, which are not the
 * hardware's: an MMIO access there costs almost nothing). */
#include "mga/fp.h"
#include "mga/mmio.h"
#include "mga/regs_mga.h"
#include "mga/x87math.h"
#include <math.h>
static volatile double micro_in = 123.456;
static volatile int32_t micro_out;
static __attribute__((noinline)) int32_t micro_cast(double v) { return (int32_t)v; }
static __attribute__((noinline)) int32_t micro_floor(double v) { return mga_ifloor(v); }
static __attribute__((noinline)) int32_t micro_lrint(double v) { return (int32_t)mga_lrintf((float)v); }
static __attribute__((noinline)) double micro_div(double v) { return 1.0 / v; }

static void prof_micro(void)
{
    uint64_t t0, wr = 0, rd, cast, flo, lr, dv;
    int i, r;
    for (r = 0; r < 50; r++) {
        engine_sync(500000);
        t0 = prof_rdtsc();
        for (i = 0; i < 16; i++)
            MGA_WR32(MGAREG_PLNWT, 0xFFFFFFFFu);
        wr += prof_rdtsc() - t0;
    }
    engine_sync(500000);
#define LOOP(var, expr) t0 = prof_rdtsc(); for (i = 0; i < 1000; i++) expr; var = (prof_rdtsc() - t0) / 1000
    LOOP(rd, micro_out = MGA_RD8(MGAREG_FIFOSTATUS));
    LOOP(cast, micro_out = micro_cast(micro_in));
    LOOP(flo, micro_out = micro_floor(micro_in));
    LOOP(lr, micro_out = micro_lrint(micro_in));
    LOOP(dv, micro_out = (int32_t)micro_div(micro_in));
#undef LOOP
    DGL_ERR("DGL-MICRO write=%lu read=%lu cast=%lu ifloor=%lu lrint=%lu div=%lu (cycles each, calls included)",
            (unsigned long)(wr / 800), (unsigned long)rd, (unsigned long)cast, (unsigned long)flo,
            (unsigned long)lr, (unsigned long)dv);
}

#endif

/* GL's copies of plain RGB levels as the card draws them (texstore.c): RGB565, rounded as dgl_pack_texel rounds
 * (TW16); three bytes where they are drawn TW32 (32-bit screens: dgl_mga_tw32). */
static int tex_store(int ifc, GLint ifmt)
{
    (void)ifc;
    return dgl_mga_tw32(ifmt) ? DGL_ST_RGB8 : DGL_ST_RGB565R;
}

/* The window's depths, GL's rows up (glReadPixels of GL_DEPTH_COMPONENT, depth copies; Return to Castle Wolfenstein's
 * flares read one each, RB_TestFlare). The depth buffer is linear at rg_mga.z_off, rows top down at the colour's pitch
 * (pitch_px), each value read back as emit.c's zmax wrote it: Z16 over 65535; Z24 (the G400 family at 32 bits) the
 * word's top 24 bits over 2^24 - 1, the stencil in its low byte; Z32 (the G200 at 32 bits) over 2^32 - 1. Read
 * through the aperture after a sync (the WARPs' and the DMA rings' work drawn, the read cache flushed). DGL_COLD:
 * after all other code, so that no drawing function moves (GLQuake's speed on the G400 moves with layout alone); and
 * no floating-point constant, which GCC would put in this file's .text among the hot code: the scale is the
 * integer 2^bits - 1, converted where it is used. */
static DGL_COLD_ONCE void read_depth(int x, int y, int w, int h, float *out)
{
    const uint32_t zbytes = rg_mga.zbits >= 24 ? 4u : 2u;
    const int shift = rg_mga.zbits == 24 ? 8 : 0, bits = zbytes == 2 ? 16 : rg_mga.zbits == 24 ? 24 : 32;
    uint32_t zmax = 0xFFFFFFFFu >> (32 - bits);
    double scale;
    int r, c;
    __asm__("" : "+r"(zmax));                   /* (its three values unknown to GCC: no constants for them) */
    scale = (double)zmax;
    dgl_sync();                                 /* (the callers' too: cheap when idle) */
    DGL_GPU_QUIET();                            /* (the CPU's work from here) */
    for (r = 0; r < h; r++) {
        const int sy = rg_mga.height - 1 - (y + r);
        const volatile uint8_t *row = NULL;
        if ((r & 15) == 15)
            dgl_yield_maybe(0);                 /* (a whole window read back takes a while: the sound's turn) */
        if (rg_mga.z_off && sy >= 0 && sy < rg_mga.height)
            row = mga_fb + rg_mga.z_off + (uint32_t)sy * (uint32_t)rg_mga.pitch_px * zbytes;
        for (c = 0; c < w; c++) {
            const int sx = x + c;
            float v = 0;
            if (row && sx >= 0 && sx < rg_mga.width)
                v = (float)((zbytes == 2 ? ((const volatile uint16_t *)row)[sx]
                                         : ((const volatile uint32_t *)row)[sx] >> shift) / scale);
            out[(size_t)r * w + c] = v;
        }
    }
}

/* emit.c's dgl_emit_install reads DGL_WARPCACHE through this, in getenv's place with its argument, so that its code
 * kept its size and place (gl/docs/layout.md); the G400's two WARP settings that came later are read here, after all
 * other code: DGL_WARPDRAIN=1 (warp_switch_drain: the engine idle before every pipe switch in the stream, an experiment
 * for bench A's Duke stalls) and DGL_WARPSTALL_MS=n (warp_stall_ms: the DMA's waits give up on a stream stopped for n
 * ms with the engine busy; 100 by default, 1000 or more the 1 s limit alone). Both in mga/warp.h. */
DGL_COLD_ONCE const char *dgl_mga_warp_env(const char *name)
{
    const char *e = getenv(MGA_COLD_STR("DGL_WARPDRAIN"));
    warp_switch_drain = e && *e == '1';
    e = getenv(MGA_COLD_STR("DGL_WARPSTALL_MS"));
    warp_stall_ms = e && atoi(e) > 0 ? atoi(e) : 0;
    return getenv(name);
}

const dgl_backend dgl_mga_backend = {
    .name = "mga",
    .dev = &rg_mga_device,
    .caps = caps,
    .install = dgl_emit_install,
    .clear = dgl_mga_clear,
    .synced = dgl_mga_synced,
    .tex_sub = dgl_mga_tex_sub,
    .tex_free = dgl_mga_tex_free,
    .tex_info = dgl_mga_tex_info,
    .tex_reset = dgl_mga_tex_reset,
    .tex_store = tex_store,
    .stats = stats,
    .read_depth = read_depth,
    .env_exact = dgl_mga_env_exact,
#ifdef MGA_PROF
    .prof_micro = prof_micro,
#endif
};
