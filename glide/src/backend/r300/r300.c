/* r300.c - Glide's back end on the ATI Radeon's R300 family (RX6 of docs/radeon.md: bench F's X550): Glide 2 through
 * the Radeon device (hal/src/rg/radeon.c: the mode, the buffers, the command processor) and the layer's R300 3D
 * engine (hal/src/radeon/r300tri.c). Made from the R100 family's back end (backend/radeon), whose window, clears,
 * flips and texture uploads it keeps.
 *
 * - The window: the BIOS's 16-bit mode at a 1024-pixel pitch (the Voodoo's 2048-byte stride Glide games assume),
 *   double buffered, a Z16 aux buffer.
 * - The combines on the fragment program (r300_fprog_glide): every one of Glide's colour and alpha functions as the
 *   Voodoo computes it, differences signed until the end, over the iterated colour, the constant colour and the
 *   texel, textured or not (the R100's units needed approximations and the CPU for untextured ones).
 * - Triangles: the Voodoo's level per triangle and table fog's factor per vertex (share.c's split); the vertices
 *   homogeneous with the texture's w when textured, so the chip interpolates the texture's coordinates with
 *   perspective (w 1 untextured: the iterated colours linear in the screen, as the Voodoo's); depth as the Matrox
 *   cards keep it (Z: ooz; W: a linear 1/w, compares reversed), the alpha test, blending, fog by the fragment
 *   program's mix with the fog colour. Chroma key by the core's keyed texture variants and the alpha test. One texture
 *   level a triangle. Triangles go to the chip in batches, sent when the state changes and before anything that
 *   must see them drawn (a clear, a swap, a texture written, a sync). */
#include "glide/mg.h"
#include "backend/backend.h"
#include "backend/share.h"
#include "combine/eval.h"
#include "tex/texmgr.h"
#include "tex/texconv.h"
#include "rg/device.h"
#include "rg/radeon_dev.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs_r300.h"
#include "dll/config.h"
#include "mga/sys.h"
#include "mga/fp.h"
#include <string.h>

static int warned[16];

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        mg_log(MG_LOG_WARN, "r300: %s", what);
    }
}

static void log_line(const char *line) { mg_line("%s", line); }

/* ---- The card --------------------------------------------------------------------------------------------- */

static unsigned sync_timeouts;
static unsigned long vs_waits, vs_fails, flips_queued;
static uint32_t flip_seq;               /* the last flip queued in the command stream (radeon_flip_queue) */
static int line_flips;                  /* (swaps without the vertical sync: a start taken at the next scan line) */
static float bias_x, bias_y;            /* (MGAGLIDE radeon_bias=X,Y, in 256ths: a test aid) */

/* The batch: whole triangles of the current layout's floats, sent by flush. */
#define BATCH_VERTS 384
#define MAX_FLOATS 16
static float batch[BATCH_VERTS * MAX_FLOATS];
static int nbatch, vfloats = 8;

/* A stuck engine (the ring fetched nothing for half a second, or a wait ran out): said once with the layer's last
 * calls, the ring's queue off and no more engine writes (radeon_dead: drawing dropped, the game left to finish). No
 * reset: a hung R300 3D engine stayed hung through one and the next writes froze bench F (docs/radeon.md, RX2). */
static void trace_say(const char *line) { mg_line("%s", line); }
static MGA_COLD void lost_resync(void);

static void stuck_check(void)
{
    if (!(radeon_cp_stuck || radeon_stalled) || radeon_dead)
        return;
    if (radeon_cp_lost) {                       /* (not stuck: the ring turned off under the program, the engine idle) */
        lost_resync();
        return;
    }
    mg_line("MGL-E r300: the engine stopped (%s; RBBM_STATUS %08lx, CP_RB_RPTR %08lx, CP_RB_WPTR %08lx): drawing "
            "stops, the engine not reset; switch the PC off and on to clear the card",
            radeon_cp_stuck ? "the ring not fetched for half a second" : "a wait for it ran out",
            (unsigned long)radeon_rd(RADEON_RBBM_STATUS), (unsigned long)radeon_rd(RADEON_CP_RB_RPTR),
            (unsigned long)radeon_rd(RADEON_CP_RB_WPTR));
    r300_trace_dump(trace_say);
    radeon_wr(RADEON_CP_CSQ_CNTL, RADEON_CSQ_PRIDIS_INDDIS);
    radeon_cp_forget();
    radeon_dead = 1;
}

static void flush(void)
{
    if (nbatch) {
        r300_draw(batch, nbatch);
        nbatch = 0;
    }
    stuck_check();
}

static void sync_said(const char *where)
{
    flush();
    if (radeon_dead)
        return;
    if (radeon_sync(500000) != 0 && ++sync_timeouts <= 8)
        mg_line("MGL-W r300 sync timed out (%s, frame %u): RBBM_STATUS=%08lx CP_RB_RPTR=%08lx", where, mg.frame,
                (unsigned long)radeon_rd(RADEON_RBBM_STATUS), (unsigned long)radeon_rd(RADEON_CP_RB_RPTR));
}

static int probe(void)
{
    static int said;
    rg_info i;
    rg_set_format(mg_vsnprintf);
    rg_set_log(log_line);
    if (mg_config.radeon_bias_set)
        bias_x = (float)mg_config.radeon_bias[0] / 256.0f, bias_y = (float)mg_config.radeon_bias[1] / 256.0f;
    if (mg_config.radeon_vram[1] > mg_config.radeon_vram[0])
        rg_radeon_vram_mb[0] = mg_config.radeon_vram[0], rg_radeon_vram_mb[1] = mg_config.radeon_vram[1];
    if (rg_radeon_device.probe() != 0 || !(radeon.flags & RADEON_R300))
        return -1;
    if (!said) {
        said = 1;
        rg_radeon_device.info(&i);
        mg_line("MGL-CARD %s id=%04x rev=%02x family=r300 emulated=0 fb=%08lx mmio=%08lx vram=%lu", i.chip_name,
                i.device_id, i.revision, (unsigned long)i.fb_phys, (unsigned long)i.mmio_phys,
                (unsigned long)i.vram_bytes);
    }
    mg_vram = radeon.fb;
    return 0;
}

/* A 16-bit surface of the window (a colour buffer, or the aux buffer as one) as the 2D engine's target. */
static void fill16(uint32_t off, int x, int y, int w, int h, uint32_t v)
{
    if (w <= 0 || h <= 0)
        return;
    radeon_set_target(off, mg.pitch_px * 2, 16);
    radeon_set_clip(0, 0, mg.rw, mg.rh);
    radeon_fill(x, y, w, h, v);
}

/* ---- The chip's state, as last sent ---------------------------------------------------------------------- */

typedef struct {
    int known;
    uint32_t target;                    /* the colour buffer's offset */
    int sc[4];                          /* the scissor: x0, y0, x1, y1 (exclusive) */
    int textured, fog;                  /* the layout */
    uint32_t prog[24];                  /* the combine's key (r300_fprog_glide's arguments) */
    uint32_t kcol;                      /* the constant colour (sent: kcol_ok) */
    uint32_t fogcol;                    /* (sent: fogcol_ok) */
    int kcol_ok, fogcol_ok;
    uint32_t tex[8];                    /* the texture's words */
    int blend[3], atest[3], depth[2], cmask;
} hwstate;
static hwstate hs;

static void set_target(uint32_t off, int x0, int y0, int x1, int y1)
{
    if (hs.known && hs.target == off && hs.sc[0] == x0 && hs.sc[1] == y0 && hs.sc[2] == x1 && hs.sc[3] == y1)
        return;
    flush();
    r300_target(off, mg.pitch_px * 2, 16, x0, y0, x1, y1);
    hs.target = off, hs.sc[0] = x0, hs.sc[1] = y0, hs.sc[2] = x1, hs.sc[3] = y1;
}

static void hs_reset(void)
{
    memset(&hs, 0xFF, sizeof hs);
    hs.known = hs.kcol_ok = hs.fogcol_ok = 0;
}

/* The command processor turned off under the program (radeon_cp_lost: GLOS's settle or another program's; the engine
 * idle, so not stuck: cp.c, docs/radeon.md "A ring turned off under DOS-GL"): the ring stopped as at a close (no
 * recovery, no card-dead marker), the 3D state sent again by register writes from here, as the open sets it. Textures
 * downloaded since it went off went into the lost ring, and Glide keeps no copy to send again: said. */
static MGA_COLD void lost_resync(void)
{
    radeon_cp_lost_stop();                      /* (radeon_cp_lost, _stuck and radeon_stalled cleared) */
    nbatch = 0;
    mg_line("MGL-W r300: the ring lost (turned off under Glide, the engine idle): register writes from here; textures "
            "downloaded since may be missing");
    hs_reset();
    r300_3d_init();
    r300_perspective(1);
    r300_fog(0, 0, 0, 0);
    mg.dirty = ~0u;
    mg.fogcol_valid = 0;
}

static FxBool win_open(int w, int h, GrColorFormat_t color_format, GrOriginLocation_t origin_location,
                       int nColBuffers, int nAuxBuffers)
{
    rg_open o;
    rg_opened op;
    memset(&o, 0, sizeof o);
    o.width = w, o.height = h, o.color_bits = 16, o.depth_bits = nAuxBuffers > 0 ? 16 : 0, o.double_buffer = 1;
    o.pitch_px = w <= 1024 ? 1024 : 0;
    if (rg_radeon_device.open(&o, &op) != 0) {
        mg_log(MG_LOG_ERROR, "r300: %dx%d: %s", w, h, rg_error());
        rg_radeon_device.close();
        return FXFALSE;
    }
    mg_vram = radeon.fb;
    mg.bpp = 16;
    mg.scaled = 0, mg.sx = mg.sy = 1.0;
    mg.present_scaled = 0;
    mg.width = w, mg.height = h, mg.rw = w, mg.rh = h;
    mg.pitch_px = op.pitch_px;
    if (nColBuffers > 2)
        warn_once(0, "triple buffering drawn as double");
    mg.nbuffers = 2;
    mg.has_aux = nAuxBuffers > 0 && op.depth_bits > 0;
    mg.zbits = 16;
    mg.color_format = color_format;
    mg.st.origin = origin_location == GR_ORIGIN_LOWER_LEFT ? GR_ORIGIN_LOWER_LEFT : GR_ORIGIN_UPPER_LEFT;
    mg.buf_off[0] = rg_radeon.front_off;
    mg.buf_off[1] = rg_radeon.back_off;
    mg.aux_off = mg.has_aux ? rg_radeon.z_off : 0;
    mg.heap_off = op.mem_start;
    mg.heap_end = op.mem_end;
    tex_heap_init(mg.heap_off, mg.heap_end);
    tex_reset();
    nbatch = 0;
    hs_reset();
    r300_3d_init();
    r300_perspective(1);
    r300_fog(0, 0, 0, 0);                               /* (fog's factor given per vertex) */
    mg.front = 0, mg.back = 1;
    mg.render_buffer = GR_BUFFER_BACKBUFFER;
    mg.open = 1;
    mg.dirty = ~0u;
    mg.st.clip_x0 = 0; mg.st.clip_y0 = 0; mg.st.clip_x1 = w; mg.st.clip_y1 = h;
    mg_validate();
    if (mg.has_aux)                                     /* (as the Matrox cards: depth 0) */
        fill16(mg.aux_off, 0, 0, mg.rw, mg.rh, 0);
    mg.dirty = ~0u;
    sync_said("open");
    radeon_set_start(mg.buf_off[mg.front]);
    flip_seq = radeon_cp_running() ? radeon_flip_seen() : 0, flips_queued = 0, line_flips = 0;
    mg_gamma_apply();
    mg.fogcol_valid = 0;
    mg_hooks_install();
    mg_line("MGL-WINOPEN %dx%d mode=r300 bpp=16 pitch=%d buffers=%d aux=%d z16 vram=%lu heap=%lu cp=%d", w, h,
            mg.pitch_px, mg.nbuffers, mg.has_aux, (unsigned long)op.vram_bytes,
            (unsigned long)(mg.heap_end - mg.heap_off), radeon_cp_running());
    return FXTRUE;
}

static void win_close(void)
{
    sync_said("close");
    radeon_ramp_off();
    rg_radeon_device.close();
    mg.open = 0;
    sys_unhook_faults();
    sys_unhook_exit();
    mg_line("MGL-WINCLOSE frames=%u sync_timeouts=%u vsync_waits=%lu failed=%lu flips_queued=%lu", mg.frame,
            sync_timeouts, vs_waits, vs_fails, flips_queued);
}

static void fault(void) { nbatch = 0; radeon_ramp_off(); rg_radeon_device.close(); }
static void exit_restore(void) { flush(); radeon_sync(500000); radeon_ramp_off(); rg_radeon_device.close(); }
static void sync(void) { sync_said("sync"); }
static int busy(void)                   /* (with the ring, the purge queued: radeon_cp_idle_poll) */
{
    flush();
    return !(radeon_cp_running() ? radeon_cp_idle_poll() : radeon_idle());
}
static int in_vblank(void) { return (sys_inb(0x3DA) & 0x08) != 0; }
static unsigned vcount(void) { return 0; }

static void set_ramp(const uint8_t ramp[256]) { radeon_set_ramp(ramp); }

/* ---- State ------------------------------------------------------------------------------------------------ */

static void validate(void)
{
    /* (called before every triangle: the target and the scissor, sent only when changed) */
    if (mg.dirty & (MG_DIRTY_TARGET | MG_DIRTY_CLIP)) {
        int y0 = mg.st.clip_y0, y1 = mg.st.clip_y1, x0 = mg.st.clip_x0, x1 = mg.st.clip_x1;
        if (mg.st.origin == GR_ORIGIN_LOWER_LEFT) {
            y0 = mg.height - mg.st.clip_y1;
            y1 = mg.height - mg.st.clip_y0;
        }
        set_target(mg_buffer_offset(mg.render_buffer), x0, y0, x1, y1);
        hs.known = 1;
    }
    mg.dirty = 0;
}

static void clear(int x0, int y0, int x1, int y1, GrColor_t color, FxU16 depth)
{
    flush();
    if (mg.st.color_mask_rgb)
        fill16(mg_buffer_offset(mg.render_buffer), x0, y0, x1 - x0, y1 - y0, mg_argb_to_565(mg_color_to_argb(color)));
    if (mg.has_aux && mg.st.depth_mask && mg.st.depth_mode != GR_DEPTHBUFFER_DISABLE)
        fill16(mg.aux_off, x0, y0, x1 - x0, y1 - y0, mg_depth_clear_value(depth));
    radeon_cp_flush();
}

static void swap(int swap_interval)
{
    int i;
    flush();
    if (line_flips != (swap_interval == 0)) {
        sync_said("swap mode");
        line_flips = swap_interval == 0;
        radeon_flip_at_line(line_flips);
    }
    /* (the R100's: the flip in the command stream, one in flight; else the start, then the retrace) */
    if (swap_interval <= 1 && radeon_cp_running()) {
        uint32_t t0 = sys_time_us();
        PROF_BACK(PROF_G_VSYNC);
        while ((int32_t)(flip_seq - radeon_flip_seen()) > 0)
            if (sys_time_us() - t0 > 500000u) {
                sync_said("flip");
                break;
            }
        if (radeon_flip_queue(mg.buf_off[mg.back], flip_seq + 1u, swap_interval == 1) == 0) {
            flip_seq++, flips_queued++, vs_waits++;
            PROF_BACK(PROF_G_SWAP);
            return;
        }
    }
    sync_said("swap");
    if (!(radeon.flags & RADEON_R420))                  /* (the R400 family has no pending start: the retraces first,
                                                         * the start in the blank; radeon_flip_queue refuses a
                                                         * waiting flip there) */
        radeon_set_start(mg.buf_off[mg.back]);
    PROF_BACK(PROF_G_VSYNC);
    for (i = 0; i < swap_interval; i++) {
        if (radeon_vsync_wait(50000) != 0)
            vs_fails++;
        vs_waits++;
    }
    if (radeon.flags & RADEON_R420)
        radeon_set_start(mg.buf_off[mg.back]);
    PROF_BACK(PROF_G_SWAP);
}

static void present_front(void) { }             /* (no scaled fits) */

/* ---- The combines ------------------------------------------------------------------------------------------ */

static r300_gsrc gs(int src, int alpha) { r300_gsrc s; s.src = src, s.alpha = alpha; return s; }

/* Glide's colour and alpha combines as r300_fprog_glide's halves (textured: the texel is a source; else the
 * combines that read it see the iterated colour's results worked out at the vertices: cpu). */
static void plan(int textured, int black, r300_ghalf *c, r300_ghalf *a)
{
    const mg_state *s = &mg.st;
    r300_gsrc cl, co, al, ao, f, af;
    memset(c, 0, sizeof *c), memset(a, 0, sizeof *a);
    cl = gs(s->cc_local == GR_COMBINE_LOCAL_CONSTANT ? R300_GS_CONST : R300_GS_ITER, 0);
    co = gs(s->cc_other == GR_COMBINE_OTHER_TEXTURE ? R300_GS_TEX : s->cc_other == GR_COMBINE_OTHER_CONSTANT ? R300_GS_CONST
                                                                                                         : R300_GS_ITER, 0);
    al = gs(s->ac_local == GR_COMBINE_LOCAL_CONSTANT ? R300_GS_CONST : R300_GS_ITER, 1);
    ao = gs(s->ac_other == GR_COMBINE_OTHER_TEXTURE ? R300_GS_TEX : s->ac_other == GR_COMBINE_OTHER_CONSTANT ? R300_GS_CONST
                                                                                                         : R300_GS_ITER, 1);
    if (s->ac_local == GR_COMBINE_LOCAL_DEPTH)
        warn_once(5, "the depth as the alpha combine's local: the iterated alpha used");
    switch (s->cc_factor & 7) {
    case GR_COMBINE_FACTOR_LOCAL: f = cl; break;
    case GR_COMBINE_FACTOR_OTHER_ALPHA: f = ao; break;
    case GR_COMBINE_FACTOR_LOCAL_ALPHA: f = al; break;
    case GR_COMBINE_FACTOR_TEXTURE_ALPHA: f = gs(R300_GS_TEX, 1); break;
    case GR_COMBINE_FACTOR_TEXTURE_RGB: f = gs(R300_GS_TEX, 0); break;
    default: f = gs(R300_GS_ZERO, 0); break;
    }
    switch (s->ac_factor & 7) {
    case GR_COMBINE_FACTOR_LOCAL: case GR_COMBINE_FACTOR_LOCAL_ALPHA: af = al; break;
    case GR_COMBINE_FACTOR_OTHER_ALPHA: af = ao; break;
    case GR_COMBINE_FACTOR_TEXTURE_ALPHA: case GR_COMBINE_FACTOR_TEXTURE_RGB: af = gs(R300_GS_TEX, 1); break;
    default: af = gs(R300_GS_ZERO, 1); break;
    }
    c->func = (int)s->cc_func, c->local = cl, c->other = co, c->alocal = al, c->factor = f;
    c->factor_inv = (s->cc_factor & 8) != 0, c->invert = s->cc_invert;
    a->func = (int)s->ac_func, a->local = al, a->other = ao, a->alocal = al, a->factor = af;
    a->factor_inv = (s->ac_factor & 8) != 0, a->invert = s->ac_invert;
    if (!textured) {                    /* (the texel wanted but none bound: the vertices carry the combines' results) */
        if (mg_uses_texture()) {
            memset(c, 0, sizeof *c), memset(a, 0, sizeof *a);
            c->func = a->func = R300_GF_LOCAL;
            c->local = gs(R300_GS_ITER, 0), a->local = a->alocal = gs(R300_GS_ITER, 1);
        }
    }
    if (black) {                        /* (fog's MULT2: the colour black, the fog colour blended over it) */
        c->func = R300_GF_ZERO, c->invert = 0;
    }
}

/* The fragment program for the state, sent when its key changed. */
static void program(int textured, int chroma_alpha, const r300_ghalf *c, const r300_ghalf *a)
{
    uint32_t k[24];
    const r300_ghalf *h[2];
    int i, j = 0;
    h[0] = c, h[1] = a;
    memset(k, 0, sizeof k);
    k[j++] = (uint32_t)textured, k[j++] = (uint32_t)chroma_alpha, k[j++] = (uint32_t)hs.fog;
    for (i = 0; i < 2; i++) {
        k[j++] = (uint32_t)h[i]->func;
        k[j++] = (uint32_t)(h[i]->local.src | h[i]->local.alpha << 4 | h[i]->other.src << 8 | h[i]->other.alpha << 12 |
                            h[i]->alocal.src << 16 | h[i]->alocal.alpha << 20 | h[i]->factor.src << 24 |
                            h[i]->factor.alpha << 28);
        k[j++] = (uint32_t)(h[i]->factor_inv | h[i]->invert << 1);
    }
    if (memcmp(k, hs.prog, sizeof k) == 0)
        return;
    flush();
    r300_fprog_glide(textured, c, a, chroma_alpha);
    memcpy(hs.prog, k, sizeof k);
}

static void layout(int textured, int fog)
{
    if (hs.textured == textured && hs.fog == fog)
        return;
    flush();
    r300_layout_fog(textured, fog);
    hs.textured = textured, hs.fog = fog;
    vfloats = 4 * (2 + textured + fog);
    memset(hs.prog, 0xFF, sizeof hs.prog);              /* (the program's temps follow the layout) */
}

static void rgba_of(uint32_t argb, float *v)
{
    v[0] = (float)((argb >> 16) & 255u) * (1.0f / 255.0f);
    v[1] = (float)((argb >> 8) & 255u) * (1.0f / 255.0f);
    v[2] = (float)(argb & 255u) * (1.0f / 255.0f);
    v[3] = (float)(argb >> 24) * (1.0f / 255.0f);
}

/* ---- Triangles -------------------------------------------------------------------------------------------- */

/* A blend factor's code (GL's numbering from 32: zero, one, the source's colour and its complement, the
 * destination's, the source's alpha and its complement, 42 saturate). */
static int bfactor(GrAlphaBlendFnc_t f, int dst)
{
    switch (f) {
    case GR_BLEND_ZERO: return 32;
    case GR_BLEND_SRC_ALPHA: return 38;
    case GR_BLEND_SRC_COLOR: return dst ? 34 : 36;             /* (DST_COLOR as a source) */
    case GR_BLEND_DST_ALPHA: return 33;                        /* (no destination alpha in 565: reads as 1) */
    case GR_BLEND_ONE: return 33;
    case GR_BLEND_ONE_MINUS_SRC_ALPHA: return 39;
    case GR_BLEND_ONE_MINUS_SRC_COLOR: return dst ? 35 : 37;
    case GR_BLEND_ONE_MINUS_DST_ALPHA: return 32;
    case GR_BLEND_ALPHA_SATURATE: return dst ? 32 : 42;
    default: return dst ? 32 : 33;
    }
}

/* Glide's compare (OpenGL's order) as the depth's (R300_ZS_*); W buffering's compares reversed. */
static int zfunc_of(GrCmpFnc_t f, int reversed)
{
    static const uint8_t m[8] = { R300_ZS_NEVER, R300_ZS_LESS, R300_ZS_EQUAL, R300_ZS_LEQUAL, R300_ZS_GREATER,
                                  R300_ZS_NOTEQUAL, R300_ZS_GEQUAL, R300_ZS_ALWAYS };
    if (reversed)
        switch (f) {
        case GR_CMP_LESS: f = GR_CMP_GREATER; break;
        case GR_CMP_GREATER: f = GR_CMP_LESS; break;
        case GR_CMP_LEQUAL: f = GR_CMP_GEQUAL; break;
        case GR_CMP_GEQUAL: f = GR_CMP_LEQUAL; break;
        default: break;
        }
    return (unsigned)f < 8 ? m[f] : R300_ZS_ALWAYS;
}

static uint32_t byte_of(float f)
{
    int32_t i = f <= 0.0f ? 0 : f >= 255.0f ? 255 : mga_irint(f);
    return (uint32_t)i;
}

static float clamp255(float f) { return f < 0 ? 0 : f > 255.0f ? 255.0f : f; }

static void tri_one(const GrVertex *a, const GrVertex *b, const GrVertex *c, GrLOD_t lod);

void r300_be_tri(const GrVertex *a, const GrVertex *b, const GrVertex *c)
{
    GrVertex poly[16];
    int depth = mg.st.depth_mode != GR_DEPTHBUFFER_DISABLE && mg.has_aux, n, i, fogged, mip;
    int32_t ax, ay, bx, by, cx, cy;
    if (!mg.open)
        return;
    mg_stats.tri_processed++;
    if (depth && mg.st.depth_func == GR_CMP_NEVER)
        return;
    if (mg.st.alpha_test_func == GR_CMP_NEVER)
        return;
    ax = mg_snap16(a->x); ay = mg_snap16(a->y);
    bx = mg_snap16(b->x); by = mg_snap16(b->y);
    cx = mg_snap16(c->x); cy = mg_snap16(c->y);
    if (mg.st.cull != GR_CULL_DISABLE) {
        int64_t area = ((int64_t)bx - ax) * ((int64_t)cy - ay) - ((int64_t)cx - ax) * ((int64_t)by - ay);
        int sgn = (area > 0) - (area < 0);
        if (sgn == 0)
            return;
        if (mg.st.cull == GR_CULL_NEGATIVE && sgn < 0)
            return;
        if (mg.st.cull == GR_CULL_POSITIVE && sgn > 0)
            return;
    }
    if (!mg.st.color_mask_rgb && !(depth && mg.st.depth_mask))
        return;
    if (mg.st.delta0) {
        static GrVertex d[3];
        uint32_t k = mg.st.delta0_argb;
        int m;
        d[0] = *a; d[1] = *b; d[2] = *c;
        for (m = 0; m < 3; m++) {
            d[m].r = (float)((k >> 16) & 0xFF); d[m].g = (float)((k >> 8) & 0xFF); d[m].b = (float)(k & 0xFF);
        }
        a = &d[0]; b = &d[1]; c = &d[2];
    }
    if (mg.st.chroma_mode == GR_CHROMAKEY_ENABLE && !mg_uses_texture()) {
        /* (untextured: dropped when every vertex's colour is the key, as the Matrox back end's) */
        uint32_t key = mg_color_to_argb(mg.st.chroma_value) & 0xFFFFFFu, k[3];
        const GrVertex *p[3];
        float rgb[3];
        int m;
        p[0] = a, p[1] = b, p[2] = c;
        for (m = 0; m < 3; m++) {
            mg_cc_vertex(p[m], 0, rgb);
            k[m] = byte_of(rgb[0]) << 16 | byte_of(rgb[1]) << 8 | byte_of(rgb[2]);
        }
        if (k[0] == key && k[1] == key && k[2] == key)
            return;
    }
    mg_validate();
    fogged = mg_fog_source() == GR_FOG_WITH_TABLE;
    mip = mg_uses_texture() && tmu0.has_source && tmu0.mipmap != GR_MIPMAP_DISABLE && tmu0.small > tmu0.large;
    if (mg_uses_texture() && !tmu0.has_source)
        mip |= MG_SPLIT_COMBINE;        /* (combines worked out at the vertices: products of iterated values cut finer) */
    /* (vertices far outside: clipped to the clip window first) */
    if (a->x < -1024.0f || b->x < -1024.0f || c->x < -1024.0f || a->x > 2047.0f || b->x > 2047.0f || c->x > 2047.0f ||
        a->y < -1024.0f || b->y < -1024.0f || c->y < -1024.0f || a->y > 2047.0f || b->y > 2047.0f || c->y > 2047.0f) {
        poly[0] = *a, poly[1] = *b, poly[2] = *c;
        n = mg_clip_to_window(poly, 3);
        for (i = 2; i < n; i++)
            mg_split(&poly[0], &poly[i - 1], &poly[i], fogged, mip, tri_one);
        return;
    }
    mg_split(a, b, c, fogged, mip, tri_one);
}

static void tri_one(const GrVertex *a, const GrVertex *b, const GrVertex *c, GrLOD_t lod)
{
    const mg_state *s = &mg.st;
    const GrVertex *g[3];
    tex_level_hw hw;
    tex_variant var;
    r300_ghalf hc, ha;
    int wmode = s->depth_mode == GR_DEPTHBUFFER_WBUFFER || s->depth_mode == GR_DEPTHBUFFER_WBUFFER_COMPARE_TO_BIAS;
    int depth = s->depth_mode != GR_DEPTHBUFFER_DISABLE && mg.has_aux;
    int textured, fog, mult2, chroma, cpu, chroma_alpha, n, i;
    double st[3][2], ks = 0, kt = 0, ms = 0, mt = 0;
    uint32_t kcol;
    g[0] = a, g[1] = b, g[2] = c;
    textured = mg_uses_texture() && tmu0.has_source;
    fog = mg_fog_source() != GR_FOG_DISABLE;
    mult2 = fog && (s->fog_mode & GR_FOG_MULT2);
    chroma = textured && s->chroma_mode == GR_CHROMAKEY_ENABLE;
    memset(&var, 0, sizeof var);
    if (chroma) {
        var.kind = TV_CHROMA;
        var.chroma = mg_color_to_argb(s->chroma_value) & 0xFFFFFFu;
    }
    if (textured)
        textured = tex_bind_level(lod, &var, &hw) == 0;
    cpu = !textured && mg_uses_texture();
    plan(textured, mult2, &hc, &ha);
    /* (keyed texels' alpha 0 into an alpha that doesn't take the texel's: for the alpha test that drops them) */
    chroma_alpha = chroma && textured &&
                   (s->ac_other != GR_COMBINE_OTHER_TEXTURE || s->ac_func == GR_COMBINE_FUNCTION_ZERO ||
                    s->ac_func == GR_COMBINE_FUNCTION_LOCAL || s->ac_func == GR_COMBINE_FUNCTION_LOCAL_ALPHA);

    layout(textured, fog);
    program(textured, chroma_alpha, &hc, &ha);

    /* The texture: the bound level alone (the Voodoo's level for this piece), its filter and wrap. */
    if (textured) {
        uint32_t t[8];
        int minified = lod > tmu0.large, filt;
        if (!minified && tmu0.minf != tmu0.magf) {
            mg_lod_planes L;
            mg_lod_setup(&L, a, b, c);
            minified = mg_minified_at(&L, (a->x + b->x + c->x) / 3.0, (a->y + b->y + c->y) / 3.0);
        }
        filt = (minified ? tmu0.minf : tmu0.magf) == GR_TEXTUREFILTER_BILINEAR;
        t[0] = hw.org, t[1] = (uint32_t)hw.w_log2, t[2] = (uint32_t)hw.h_log2;
        t[3] = hw.hwfmt == HW_TW15 ? R300_TEXF_ARGB1555 : hw.hwfmt == HW_TW12 ? R300_TEXF_ARGB4444 : R300_TEXF_RGB565;
        t[4] = (uint32_t)filt;
        t[5] = tmu0.clamp_s == GR_TEXTURECLAMP_CLAMP ? R300_TX_CLAMP_CLAMP_LAST : R300_TX_CLAMP_WRAP;
        t[6] = tmu0.clamp_t == GR_TEXTURECLAMP_CLAMP ? R300_TX_CLAMP_CLAMP_LAST : R300_TX_CLAMP_WRAP;
        t[7] = 0;
        if (memcmp(t, hs.tex, sizeof t) != 0) {
            flush();
            r300_unit_tex(0, hw.org, 1 << hw.w_log2, 1 << hw.h_log2, 1, (int)t[4], 0, (int)t[4], (int)t[5], (int)t[6],
                          (int)t[3]);
            memcpy(hs.tex, t, sizeof t);
        }
        if (tmu0.combine_set) {         /* (before grTexCombine the Voodoo's coordinates don't step: texel 0, 0; t25) */
            ks = (double)hw.logical_maxdim / (256.0 * (double)(1 << hw.w_log2));
            kt = (double)hw.logical_maxdim / (256.0 * (double)(1 << hw.h_log2));
        }
        if (tmu0.combine_set && (tmu0.rgb_func != GR_COMBINE_FUNCTION_LOCAL || tmu0.alpha_func != GR_COMBINE_FUNCTION_LOCAL ||
                                 tmu0.rgb_invert || tmu0.alpha_invert))
            warn_once(13, "a texture combine other than the texel: drawn as the texel");
    }
    kcol = mg_color_to_argb(s->constant_color);
    if (!hs.kcol_ok || kcol != hs.kcol) {
        float k4[4];
        flush();
        rgba_of(kcol, k4);
        r300_env_color(0, k4);
        hs.kcol = kcol, hs.kcol_ok = 1;
    }
    if (fog) {
        uint32_t fc = (s->fog_mode & GR_FOG_ADD2) ? 0u : (mg_color_to_argb(s->fog_color) & 0xFFFFFFu);
        if (!hs.fogcol_ok || fc != hs.fogcol) {
            float f4[4];
            flush();
            rgba_of(fc, f4);
            r300_fog_color(f4);
            hs.fogcol = fc, hs.fogcol_ok = 1;
        }
    }

    /* The tests, the blend, the mask. */
    {
        int bl[3], at[3], dz[2], cm;
        bl[0] = s->color_mask_rgb && !(s->blend_src == GR_BLEND_ONE && s->blend_dst == GR_BLEND_ZERO);
        bl[1] = bl[0] ? bfactor(s->blend_src, 0) : 0, bl[2] = bl[0] ? bfactor(s->blend_dst, 1) : 0;
        if (s->alpha_test_func != GR_CMP_ALWAYS)
            at[0] = 1, at[1] = (int)s->alpha_test_func, at[2] = (int)(s->alpha_test_ref & 255u);
        else if (chroma)
            at[0] = 1, at[1] = GR_CMP_GREATER, at[2] = 0;   /* (keyed texels away: alpha above 0) */
        else
            at[0] = at[1] = at[2] = 0;
        dz[0] = depth ? zfunc_of(s->depth_func, wmode) : -1, dz[1] = depth && s->depth_mask;
        cm = s->color_mask_rgb ? 15 : 0;
        if (memcmp(bl, hs.blend, sizeof bl) != 0) {
            flush();
            r300_blend(bl[0], bl[1], bl[2]);
            memcpy(hs.blend, bl, sizeof bl);
        }
        if (memcmp(at, hs.atest, sizeof at) != 0) {
            flush();
            r300_alpha_test(at[0], at[1], at[2]);
            memcpy(hs.atest, at, sizeof at);
        }
        if (memcmp(dz, hs.depth, sizeof dz) != 0) {
            flush();
            if (dz[0] >= 0)
                r300_depth(mg.aux_off, (rg_radeon.z_pitch_bytes ? rg_radeon.z_pitch_bytes : mg.pitch_px * 2) / 2, 16,
                           dz[0], dz[1]);
            else
                r300_depth(0, 0, 16, -1, 0);
            memcpy(hs.depth, dz, sizeof dz);
        }
        if (cm != hs.cmask) {
            flush();
            r300_color_mask4((unsigned)cm);
            hs.cmask = cm;
        }
    }
    if (s->dither != GR_DITHER_DISABLE)
        warn_once(6, "dithering not drawn (the chip's 565 writes round)");

    /* The vertices: x, y, z and w (w 1 untextured, else the texture's w: the chip divides), the colour, the
     * texture's set, the fog set (1 - the factor: the fragment program's mix towards the fog colour). */
    if (textured) {
        for (n = 0; n < 3; n++)
            mg_st_of(g[n], &st[n][0], &st[n][1]), st[n][0] *= ks, st[n][1] *= kt;
        if (tmu0.clamp_s != GR_TEXTURECLAMP_CLAMP) {
            ms = st[0][0] < st[1][0] ? st[0][0] : st[1][0];
            ms = st[2][0] < ms ? st[2][0] : ms;
            ms = ms > -1e9 && ms < 1e9 ? mga_floor(ms) : 0;
        }
        if (tmu0.clamp_t != GR_TEXTURECLAMP_CLAMP) {
            mt = st[0][1] < st[1][1] ? st[0][1] : st[1][1];
            mt = st[2][1] < mt ? st[2][1] : mt;
            mt = mt > -1e9 && mt < 1e9 ? mga_floor(mt) : 0;
        }
    }
    if (nbatch + 3 > BATCH_VERTS)
        flush();
    for (n = 0; n < 3; n++) {
        const GrVertex *q = g[n];
        float *d = batch + (size_t)(nbatch + n) * (size_t)vfloats, w = 1.0f, rgb[3], al;
        int32_t sx = mg_snap16(q->x), sy = mg_snap16(q->y);
        double z;
        if (s->origin == GR_ORIGIN_LOWER_LEFT)
            sy = mg.height * 16 - sy;
        if (wmode)
            z = mg_wdepth_from_oow(q->oow, 16);
        else {
            z = q->ooz + s->depth_bias;
            if (z < 0) z = 0;
            if (z > 65535.0) z = 65535.0;
        }
        z = (z + 0.5) * (1.0 / 65535.0);
        if (textured) {
            float ow = (s->stw_hint & GR_STWHINT_W_DIFF_TMU0) ? q->tmuvtx[0].oow : q->oow;
            w = ow > 1e-6f ? 1.0f / ow : 1e6f;
        }
        d[0] = ((float)sx * (1.0f / 16.0f) + bias_x) * w;
        d[1] = ((float)sy * (1.0f / 16.0f) + bias_y) * w;
        d[2] = (float)(z > 1.0 ? 1.0 : z) * w;
        d[3] = w;
        if (cpu) {                      /* (the texel wanted, none bound: the combines' results at the vertex) */
            mg_cc_vertex(q, 0, rgb);
            al = mg_ac_vertex(q, 0);
        } else
            rgb[0] = clamp255(q->r), rgb[1] = clamp255(q->g), rgb[2] = clamp255(q->b), al = clamp255(q->a);
        for (i = 0; i < 3; i++)
            d[4 + i] = clamp255(rgb[i]) * (1.0f / 255.0f);
        d[7] = clamp255(al) * (1.0f / 255.0f);
        i = 8;
        if (textured)
            d[i] = (float)(st[n][0] - ms), d[i + 1] = (float)(st[n][1] - mt), d[i + 2] = 0.0f, d[i + 3] = 1.0f, i += 4;
        if (fog)
            d[i] = (float)(1.0 - mg_fog_vertex(q) * (1.0 / 255.0)), d[i + 1] = 0.0f, d[i + 2] = 0.0f, d[i + 3] = 1.0f;
    }
    nbatch += 3;
    mg_stats.tris++;
    mg_stats.tri_drawn++;
}

/* A level the texture manager converted (565, 1555 or 4444, rows hw_w apart, at least 16 texels: 32 bytes, the
 * chip's shortest row) into place: through the command stream after the batch (radeon_upload: ordered with the
 * queued triangles; its R300 branch flushes the 2D cache and the texture cache's tags), else by the CPU after a
 * sync. */
static void tex_write(uint32_t org, const uint16_t *texels, int hw_w, int hw_h)
{
    uint32_t bytes = (uint32_t)hw_w * (uint32_t)hw_h * 2u;
    flush();
    if (radeon_upload(org, (const uint32_t *)texels, bytes) != 0) {
        volatile uint16_t *d = (volatile uint16_t *)(radeon.fb + org);
        long i, n = (long)hw_w * hw_h;
        sync_said("texture");
        for (i = 0; i < n; i++)
            d[i] = texels[i];
        radeon_vram_written(org + bytes - 2u);
    }
    memset(hs.tex, 0xFF, sizeof hs.tex);                /* (the texture's words again: its tags invalidated) */
}

const mg_backend mg_r300_backend = {
    "r300", probe, win_open, win_close, fault, exit_restore, sync, busy, in_vblank, vcount, set_ramp, validate,
    clear, swap, present_front, r300_be_tri, tex_write, 32, 0, 0, 1, 16, NULL, NULL
};
