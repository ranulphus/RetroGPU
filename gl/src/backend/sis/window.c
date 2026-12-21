/* window.c - DOS-GL's back end for the SiS 6326's GLOS window (RetroGPU's docs/glwin-w5.md; its device: the HAL's
 * hal/src/rg/sis_glwin.c, rg_sis_win_device): the full-screen back end's (backend.c) through its table, with one thing
 * more. When GLOS takes the engine from the window (at its present, for a session or a mode set) it copies none of the
 * blocks (W2's rule, docs/glwin-w2.md 7.3), so their contents are undefined from then: the device's resync calls this
 * file's hook (rg_sis_glwin_on_renew, set at the install), which gives up every texture's copy (the back end's
 * tex_reset over the window's heap: GL's own copies stand, each made again at its next use) before the next frame
 * draws; DOS-GL's on_lost follows, the 3D state sent again. The frame drawn across the take is the device's to drop.
 * Cold (DGL_COLD, its table and name cold data, no state; built for size): no drawing code moved, backend.c as it
 * was. */
#include "../backend.h"
#include "rg/sis_dev.h"

#define B dgl_sis6326_backend

static const char name_[] MGA_COLD_DATA = "sis";        /* (a literal would be in DJGPP's .text) */

static DGL_COLD void w_renewed(void) { B.tex_reset(rg_sis6326.heap_off, rg_sis6326.heap_end); }

static DGL_COLD void w_install(void)
{
    B.install();
    rg_sis_glwin_on_renew(w_renewed);
}

static DGL_COLD int w_env_exact(int unit) { return B.env_exact(unit); }
static DGL_COLD void w_caps(dgl_caps *c) { B.caps(c); }
static DGL_COLD void w_clear(GLbitfield mask) { B.clear(mask); }
static DGL_COLD void w_synced(void) { B.synced(); }
static DGL_COLD int w_tex_sub(dgl_texture *t, int l, int x, int y, int w, int h) { return B.tex_sub(t, l, x, y, w, h); }
static DGL_COLD void w_tex_free(dgl_texture *t) { B.tex_free(t); }
static DGL_COLD int w_tex_info(const dgl_texture *t, int rgba[4]) { return B.tex_info(t, rgba); }
static DGL_COLD void w_tex_reset(uint32_t start, uint32_t end) { B.tex_reset(start, end); }
static DGL_COLD int w_tex_store(int ifc, GLint ifmt) { return B.tex_store(ifc, ifmt); }
static DGL_COLD void w_stats(dgl_be_stats *s) { B.stats(s); }
static DGL_COLD void w_read_depth(int x, int y, int w, int h, float *out) { B.read_depth(x, y, w, h, out); }
#ifdef MGA_PROF
static DGL_COLD void w_prof_micro(void) { B.prof_micro(); }
#endif

/* (backend.c's table, field for field, but the device and these forwarders) */
const dgl_backend dgl_sis_win_backend MGA_COLD_DATA = {
    .name = name_,
    .env_exact = w_env_exact,
    .dev = &rg_sis_win_device,
    .caps = w_caps,
    .install = w_install,
    .clear = w_clear,
    .synced = w_synced,
    .tex_sub = w_tex_sub,
    .tex_free = w_tex_free,
    .tex_info = w_tex_info,
    .tex_reset = w_tex_reset,
    .tex_store = w_tex_store,
    .tex_change = NULL,
    .stats = w_stats,
    .read_depth = w_read_depth,
#ifdef MGA_PROF
    .prof_micro = w_prof_micro,
#endif
};
