/* mga_glwin.c - the Matrox's opt-in present path (DGL_GLWIN=present; the windowed-GL plan's W1): its GLOS window
 * presented by the program through glwin.c, as every card's will be, in place of the compositor's (mga_glos.c:
 * DRAW_WINVRAM, GLOS's compositor copying each frame), which stays the default, and the fallback where GLOS says no to
 * the present path on a desktop it composes (GLOS_MACHINE_GLWIN: 16 bits); elsewhere (a 32-bit desktop) the fallback
 * is the software window (the memory device's, which DOS-GL's rg_window_device() picks when window_ok says no).
 *
 * The window entries mga.c calls are this file's (mga_glos.c's renamed rg_mga_winvram_*, its code unchanged): its
 * table's window_ok, window_modes and open_glos, and in a window its swap's "show the finished buffer" and its close's
 * window part. Without DGL_GLWIN=present each is mga_glos.c's at once. With it:
 * - window_ok runs glwin.c's pre-flight (VERSION, CORE_INIT, DRAW_GPU), so a "no" is known before DOS-GL picks the
 *   window's device;
 * - open is glwin.c's: the blocks at the desktop's depth, then mga_glos.c's open's steps (here: the chip from
 *   DRAW_GPU's answer, the device's state, engine_init, the clear). No WARP and no DMA ring, as in the compositor's
 *   window (the back end sets triangles up with the CPU: rg_mga_cpu_setup), unless GLOS leaves the engine the
 *   program's (DRAW_GPU's engine OWNED, W1b) on a G200 or a G400 (not a G450 or G550, whose memory a WARP load's
 *   soft reset loses: reset_loses_memory): then the WARP and its DMA ring as full screen, drained before each
 *   present (glwin.c's drain is mga.c's sync: the fence after the rings), and the lock's resync forgetting the WARPs'
 *   pipes and rings as a reset does (GLOS's settle may have reset the engine: rg/settle.h);
 * - the swap's show is glwin.c's present of the finished buffer (BEGIN, win_mga.c's engine copies into the screen,
 *   its sync, END), after which mga.c's swap exchanges the buffers as in the compositor's window;
 * - the close gives glwin.c's blocks and window back before mga_glos.c's close gives the lock back.
 * A 32-bit desktop gets a 32-bit window (24-bit Z with stencil on the G400 family, a 32-bit Z on the G200, as full
 * screen); a G100 there gets the software window.
 *
 * A file of its own, cold, its strings cold data and its statics in sections of their own: mga.c's and mga_glos.c's
 * code is byte for byte as it was, at the same addresses. (mga_glos.c's open isn't split to share its steps: that
 * would move every function after it.) */
#include "rg/glwin.h"
#include "rg/mga_dev.h"
#include "mga/mmio.h"
#include <stdlib.h>
#include <string.h>

void rg_mga_graphics(void);             /* mga.c */
void rg_mga_clear_all(void);
int  rg_mga_winvram_ok(void);           /* mga_glos.c: the compositor's window */
int  rg_mga_winvram_modes(rg_mode *out, int max);
int  rg_mga_winvram_open(const rg_open *o, rg_opened *out);
void rg_mga_winvram_show(uint32_t off);
void rg_mga_winvram_close(void);
/* The names mga.c calls (its declarations are its own) */
int  rg_mga_window_ok(void);
int  rg_mga_window_modes(rg_mode *out, int max);
int  rg_mga_glos_open(const rg_open *o, rg_opened *out);
void rg_mga_glos_show(uint32_t off);
void rg_mga_glos_close(void);

int rg_mga_cpu_setup;                   /* (rg/mga_dev.h) */

#if defined(__DJGPP__) && !defined(DGL_RIG) && defined(GLOS_DRAW_PRESENT_BEGIN)

static int presenting;                  /* a present window is open */
static int said;                        /* the software window's DGL-WARN line given */

static RG_COLD int wanted(void)
{
    const char *e = getenv(RG_COLD_STR("DGL_GLWIN"));
    return e && !strcmp(e, RG_COLD_STR("present"));
}

/* (as full screen: 24-bit Z with an 8-bit stencil on the G400 family at 32 bits, a 32-bit one on the G200) */
static RG_COLD int zbits_for(int bpp) { return bpp == 32 ? (mga.family == MGA_FAMILY_G400 ? 24 : 32) : 16; }

/* The chip as GLOS describes it, in the HAL's terms (mga_glos.c's open's steps); the HAL's pointers at what GLOS
   mapped (the registers while the lock is held, the program's blocks at their offsets). No register is touched. */
static RG_COLD int chip(const rg_glwin_gpu *g, int bpp)
{
    if (g->vendor && g->vendor != 0x102Bu) {
        rg_set_error(RG_COLD_STR("not a Matrox card (vendor %04x)"), g->vendor);
        return -1;
    }
    memset(&mga, 0, sizeof mga);
    mga.device_id = (uint16_t)g->device;
    mga.revision = (uint8_t)g->revision;
    mga.family = g->device == 0x0525 || g->device == 0x2527 ? MGA_FAMILY_G400
               : g->device == 0x0520 || g->device == 0x0521 ? MGA_FAMILY_G200 : MGA_FAMILY_G100;
    mga.name = g->device == 0x2527 ? RG_COLD_STR("MGA-G550")
             : mga.family == MGA_FAMILY_G400 ? (g->revision >= 0x80 ? RG_COLD_STR("MGA-G450")
                                                                    : RG_COLD_STR("MGA-G400/G450"))
             : mga.family == MGA_FAMILY_G200 ? RG_COLD_STR("MGA-G200") : RG_COLD_STR("MGA-G100");
    if (bpp == 32 && mga.family == MGA_FAMILY_G100) {
        rg_set_error(RG_COLD_STR("a 32-bit desktop: the %s draws 16 bits only"), mga.name);
        return -1;
    }
    mga.fb_phys = g->fb_phys;
    mga.mmio_phys = g->regs_phys;
    mga.option = g->option;
    mga.subsys = g->subsys;
    mga.vram_bytes = g->vram;
    /* (No PCI location: GLOS's DRAW_GPU gives none, and the bus is GLOS's. One where no device answers, so the WARP
       path's config cycles (warp.c: the bus-master bit, AGP's) read all ones and write nothing, never 0:0.0's, the
       host bridge's, a memset chip's address: AGP stays off and the bus-master bit is GLOS's to set.) */
    mga.bus = 0xFF, mga.dev = 31, mga.fn = 7;
    mga_chip_caps(&mga);
    mga_mmio = g->regs;
    mga_fb = g->base;
    return 0;
}

static RG_COLD int layout(const rg_open *o, int bpp, rg_glwin_layout *l)
{
    int pitch_px = rg_mga_pitch_for(o->width);
    uint32_t kb = o->heap_kb ? o->heap_kb : 4096u;
    if (!pitch_px || o->height > 2048) {
        rg_set_error(RG_COLD_STR("no %dx%d window on the Matrox engine"), o->width, o->height);
        return -1;
    }
    l->pitch_px = pitch_px;
    l->depth_bytes = o->depth_bits ? (zbits_for(bpp) >= 24 ? 4 : 2) : 0;
    l->heap_least = 256u * 1024u < kb * 1024u ? 256u * 1024u : kb * 1024u;
    l->heap_most = kb * 1024u;
    return 0;
}

/* The G450 and G550: the WARP path soft-resets the engine before it loads its pipes (the G400 family's reload fault),
   and their DDR then needs its set-up again (pci.c's mga_memory_reinit: OPTION and OPTION3 config cycles, the BIOS's
   PInS values), which a window's program can't make: the PCI bus is GLOS's. Unset up, their memory decays within
   seconds (bench F; 86Box patch 0129 models it): textures turned to noise in PrBoom's owned window (GLOS's joint W1b
   run, 2026-12-14). So no WARP in their windows: the CPU's set-up, as W1, until GLOS resets the engine for the
   program with the set-up. The G400's SGRAM and the G200's keep their contents through a reset. */
static RG_COLD int reset_loses_memory(void)
{
    return mga.family == MGA_FAMILY_G400 && (mga.revision >= 0x80 || mga.device_id == 0x2527);
}

/* The device in the blocks (mga_glos.c's open from its blocks on, at the screen's depth). */
static RG_COLD int attach(const rg_glwin_blocks *b, const rg_open *o, rg_opened *out)
{
    memset(&rg_mga, 0, sizeof rg_mga);
    rg_mga.hooks = *o;
    rg_mga.width = b->width;
    rg_mga.height = b->height;
    rg_mga.pitch_px = rg_mga.disp_pitch_px = b->pitch_px;
    rg_mga.double_buffer = o->double_buffer != 0;
    rg_mga.bpp = b->bpp;
    rg_mga.zbits = o->depth_bits ? zbits_for(b->bpp) : 0;
    rg_mga.depth_bits = o->depth_bits ? (b->bpp == 32 ? 24 : 16) : 0;
    rg_mga.vsync = 0;                           /* (the window is shown by copies, not by the display) */
    rg_mga.front_off = b->front_off;
    rg_mga.back_off = b->back_off;
    rg_mga.z_off = o->depth_bits ? b->z_off : 0;
    rg_mga.heap_off = b->heap_off;
    rg_mga.heap_end = b->heap_end;
    rg_mga.vram_bytes = b->vram;
    rg_mga.plan.disp.width = (uint16_t)b->width;
    rg_mga.plan.disp.height = (uint16_t)b->height;
    rg_mga.plan.dw = b->width;
    rg_mga.plan.dh = b->height;
    rg_mga_cpu_setup = !b->owned || reset_loses_memory();   /* (the WARP and its ring only with the engine the
                                                               program's, and a reset its memory survives) */
    rg_mga_graphics();
    RG_GPU_ENTER();
    engine_init(rg_mga.pitch_px, rg_mga.bpp);
    rg_mga.front_is_a = 1;
    rg_mga.active = 1;
    rg_mga_clear_all();                         /* (and the engine idle) */
    out->width = rg_mga.width;
    out->height = rg_mga.height;
    out->pitch_px = rg_mga.pitch_px;
    out->double_buffer = rg_mga.double_buffer;
    out->depth_bits = rg_mga.depth_bits;
    out->stencil_bits = rg_mga.zbits == 24 ? 8 : 0;
    out->color_bits = rg_mga.bpp;
    out->vsync = 0;
    out->mem_start = rg_mga.heap_off;
    out->mem_end = rg_mga.heap_end;
    out->vram_bytes = rg_mga.vram_bytes;
    return 0;
}

/* The lock's resync with the engine the program's (W1b): warp.c's reset hook first (its pipes, rings and stream
   forgotten, the next start the loaded way: GLOS's settle may have reset the engine, and a start from memory straight
   after a reset takes no vertices on a G400), then engine_resync (win_mga.c's resync). */
static RG_COLD void resync_owned(void)
{
    if (mga_reset_hook)
        mga_reset_hook();
    engine_resync();
}

static const rg_glwin_dev mga_glwin MGA_COLD_DATA = {
    .dev = &rg_mga_device,
    .chip = chip,
    .layout = layout,
    .attach = attach,
    .resync_owned = resync_owned,
};

RG_COLD int rg_mga_window_ok(void)
{
    int bpp, r;
    if (!wanted())
        return rg_mga_winvram_ok();             /* (the compositor's, as before) */
    if (presenting)
        return 1;
    r = rg_glwin_preflight(&mga_glwin, &bpp);
    if (r == 0)
        return 1;
    if (r == RG_GLWIN_SOFT && !rg_mga_winvram_ok()) {
        if (!said && (rg_glos_caps() & GLOS_MACHINE_DESKTOP))
            rg_glwin_refused(RG_COLD_STR("the software window"));
        said = 1;
        return 0;                               /* (DOS-GL takes the memory device's window) */
    }
    return rg_mga_winvram_ok();                 /* (the compositor's: the open says why) */
}

/* The compositor's sizes (those that fit the desktop's work area, then up to the screen's), at the desktop's depth. */
RG_COLD int rg_mga_window_modes(rg_mode *out, int max)
{
    int n = rg_mga_winvram_modes(out, max), i, bpp;
    if (!wanted() || rg_glwin_preflight(&mga_glwin, &bpp) != 0 || bpp != 32)
        return n;
    for (i = 0; out && i < n && i < max; i++) {
        out[i].color_bits = 32;
        out[i].max_depth_bits = 24;
    }
    return n;
}

/* The compositor's window (the default, and the fallback), set up by the CPU. */
static RG_COLD int winvram_open(const rg_open *o, rg_opened *out)
{
    int r = rg_mga_winvram_open(o, out);
    rg_mga_cpu_setup = r == 0;
    return r;
}

RG_COLD int rg_mga_glos_open(const rg_open *o, rg_opened *out)
{
    int r;
    if (!wanted())
        return winvram_open(o, out);            /* (the compositor's window, as before) */
    r = rg_glwin_open(&mga_glwin, o, out);      /* (its attach sets rg_mga_cpu_setup) */
    if (r == 0)
        presenting = 1;
    else
        rg_mga_cpu_setup = 0;
    if (r != RG_GLWIN_SOFT)
        return r;
    if (rg_mga_winvram_ok()) {
        rg_glwin_refused(RG_COLD_STR("the compositor's window (DRAW_WINVRAM)"));
        return winvram_open(o, out);
    }
    /* (a refusal only the open could find, the blocks' VRAM or the copy's alignment, on a desktop the compositor
       doesn't draw: DOS-GL picked this device's window before it; the next dglInit gets the software window) */
    rg_glwin_refused(RG_COLD_STR("none (DGL_GLWIN=present; the next open takes the software window)"));
    rg_set_error(RG_COLD_STR("DGL_GLWIN=present: %s"), rg_glwin_why());
    return -1;
}

/* mga.c's swap in a window: the finished buffer at off shown (then it exchanges the buffers). */
RG_COLD void rg_mga_glos_show(uint32_t off)
{
    rg_surface s;
    if (!presenting) {
        rg_mga_winvram_show(off);
        return;
    }
    s.off = off;
    s.pitch_bytes = rg_mga.pitch_px * (rg_mga.bpp / 8);
    s.bpp = rg_mga.bpp;
    s.width = rg_mga.width;
    s.height = rg_mga.height;
    (void)rg_glwin_present(&s);                 /* (mga.c's own swap flips: the compositor's path) */
    if (!rg_mga.double_buffer)
        RG_GPU_QUIET();                         /* (mga.c's swap returns at once single-buffered: quiet between frames,
                                                   as its double-buffered end, so GLOS's desktop needn't wait) */
}

/* mga.c's close in a window (the engine synchronised if the program held it): glwin.c's part, then the lock. */
RG_COLD void rg_mga_glos_close(void)
{
    presenting = 0;
    rg_mga_cpu_setup = 0;
    if (rg_glwin_on())
        rg_glwin_close(0);
    rg_mga_winvram_close();
}

#else   /* the rig and the host, or GLOS's header before 2.28: the compositor's window alone */

RG_COLD int rg_mga_window_ok(void) { return rg_mga_winvram_ok(); }
RG_COLD int rg_mga_window_modes(rg_mode *out, int max) { return rg_mga_winvram_modes(out, max); }
RG_COLD int rg_mga_glos_open(const rg_open *o, rg_opened *out)
{
    int r = rg_mga_winvram_open(o, out);
    rg_mga_cpu_setup = r == 0;                  /* (the compositor's window: set up by the CPU) */
    return r;
}
RG_COLD void rg_mga_glos_show(uint32_t off) { rg_mga_winvram_show(off); }
RG_COLD void rg_mga_glos_close(void) { rg_mga_cpu_setup = 0; rg_mga_winvram_close(); }

#endif
