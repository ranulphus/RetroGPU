/* pm2.c - the 3Dlabs Permedia 2's Glide back end (PM5 of docs/permedia2.md; the SiS 6326 and Permedia 2 plan's
 * Design 5): Glide 2 through the Permedia 2 device (hal/src/rg/3dlabs.c: the mode, the buffers, the memory clock) and
 * its layer (hal/src/3dlabs: the Delta's float vertex stores, the 3D state, the display start). DOS-GL's back end on the
 * same chip (gl/src/backend/3dlabs) measured what this one relies on.
 *
 * - The window: the layer's own 16-bit (565) mode, double buffered, a Z16 aux buffer holding the Voodoo's 16-bit
 *   depth as it is. Without an aux buffer at the Voodoo's stride (1024 is one of TI's widths, as are 640 and 800):
 *   LFB locks straight into video memory, 2.2 MB of textures at 640x480 (t35: a read lock through the shadow reads
 *   the whole buffer out, ~1,000 cycles a read: Screamer Rally's each frame took it to 2.8 fps). With one, the mode's
 *   pitch (640 at 640x480: three buffers in 1.8 MB, 2.2 MB of textures as the Voodoo's 2 MB; 1024 would leave 1.1 MB)
 *   with every LFB lock through the core's converting shadow. pm2_pitch=0 (the mode's) or 1024 chooses.
 * - The memory clock: DOS-GL's default and rules (75 MHz on the proven CT6610, 83 when asked: pm2_mclk=MHz, 0 or 50
 *   the power-on clock), put back at the close.
 * - Clears by the layer's block fills under the 3D state; flips queued in the stream (SuspendUntilFrameBlank: the
 *   chip shows the buffer at the blank and holds later drawing), swap interval 0 by the host's ScreenBase write
 *   after a sync (taken at the blank, no wait).
 * - Triangles clipped to Glide's clip window on the CPU where they reach past it (the chip walks scissored pixels at
 *   its fill rate: DOS-GL's guard band), the scissor the clip window as well; the vertices 3/64 of a pixel left and
 *   2/64 up (pm2_bias=X,Y: t33's sweep), the texture taken back by as much. The Voodoo's level per triangle
 *   (share.c: one level bound, pieces where the level or table fog changes: the chip has no mipmaps), one filter a
 *   piece, the chip's own clamp.
 * - The combines on the texture environment MODULATE (the texel's colour and alpha times the vertex's: DECAL's
 *   texel by a white vertex), the vertices carrying what the core's combine units work out there. The chip's alpha is
 *   flat across a triangle: where a blend or test reads the vertices' alpha and it varies, the triangle is cut into
 *   slices 8 levels apart along it (DOS-GL's way), each drawn with its middle's.
 * - Blending: the chip's 84 (SRC_ALPHA, ONE_MINUS_SRC_ALPHA), 81 (ONE, ONE_MINUS_SRC_ALPHA) and 16 (ZERO, ONE), and
 *   DOS-GL's recipes on them: ONE, ONE through 81 with the source's alpha 0; SRC_ALPHA, ONE likewise, the vertices'
 *   colours premultiplied by their alpha; ZERO, ONE_MINUS_SRC_ALPHA through 84 with a black source; ZERO, SRC_ALPHA
 *   and ONE_MINUS_SRC_ALPHA, SRC_ALPHA through 84 with the vertices' alpha inverted; ZERO, ZERO black. Every other
 *   pair (the colour modulates DST_COLOR, ZERO and ZERO, SRC_COLOR among them) a 50% blend, said once
 *   (g100_additive=1 skips them instead).
 * - No alpha test unit: a textured triangle's test is the chroma test on the texel's alpha (DOS-GL's: bounds on A, the
 *   fragment dropped, depth unwritten; the reference divided by the vertices' alpha the texel's is multiplied by); an
 *   untextured one is decided whole by its alpha. The chroma key: keyed texture variants (the key's texels alpha 0)
 *   and the chroma test passing alpha 1 and up; untextured triangles decided whole.
 * - Fog per vertex (the Delta's F, TI's direction: 1 none). Gamma by the RAMDAC's palette.
 * - A stopped engine: the device's recovery (the clock put back, the soft reset, the mode again), three times; then
 *   nothing more is drawn (said). */
#include "glide/mg.h"
#include "backend/backend.h"
#include "backend/share.h"
#include "backend/3dlabs/rules.h"
#include "combine/eval.h"
#include "tex/texmgr.h"
#include "tex/texconv.h"
#include "dll/config.h"
#include "rg/device.h"
#include "rg/3dlabs_dev.h"
#include "3dlabs/pm2.h"
#include "3dlabs/tri.h"
#include "mga/sys.h"
#include "mga/fp.h"
#include <string.h>

static int warned[32];

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        mg_log(MG_LOG_WARN, "pm2: %s", what);
    }
}

static void log_line(const char *line) { mg_line("%s", line); }

/* ---- The card --------------------------------------------------------------------------------------------- */

static unsigned sync_timeouts, recoveries;
static int dead_said;
static int clip_empty;                  /* Glide's clip window holds no pixel: nothing drawn */
static int have_state;                  /* the state below sent since the window opened (or the engine came back) */
static int ramp_loaded;                 /* a ramp other than the identity in the RAMDAC's palette */
/* The vertices' shift (pm2_bias=X,Y in 64ths of a pixel): t31's t04 and t08 had their edges a pixel right and down
 * where an edge passes close to a centre (each differing pixel the Voodoo's left or upper neighbour's). t33's sweep on
 * bench E (t04's share of pixels off; 0.05% passes): 0,0 .08%; -1,-1 .07%; -2,-2 .05%; -1,-2 .07%; -2,-3 .06%; -2,-1
 * .04%; -3,-3 .04%; -4,-4 .04%; -3,-2 .03%, the least, t08 passing from -2,-2 on. So 3/64 left and 2/64 up. */
#define PM2_BIAS_DEFAULT_X (-3)
#define PM2_BIAS_DEFAULT_Y (-2)
static float bias_x, bias_y;

static void state_again(void);

/* A stopped engine (a wait ran out: pm2_dead): the device's recovery, three times a window, said; then nothing */
static void engine_check(const char *where)
{
    if (!pm2_dead || dead_said)
        return;
    if (recoveries < 3 && rg_pm2_recover() == 0) {
        recoveries++;
        mg_line("MGL-W pm2 the engine stopped (%s) and was reset (recovery %u): going on at the power-on clock", where,
                recoveries);
        state_again();
        return;
    }
    dead_said = 1;
    mg_log(MG_LOG_ERROR, "pm2: the engine stopped (%s) and the reset didn't bring it back: nothing more is drawn",
           where);
}

static void sync_said(const char *where)
{
    if (!pm2_dead && pm2_sync(500000u) != 0 && ++sync_timeouts <= 8)
        mg_line("MGL-W pm2 sync timed out (%s, frame %u)", where, mg.frame);
    engine_check(where);
}

static int probe(void)
{
    static int said;
    rg_info i;
    rg_set_format(mg_vsnprintf);
    rg_set_log(log_line);
    if (rg_pm2_device.probe() != 0)
        return -1;
    if (!said) {
        said = 1;
        rg_pm2_device.info(&i);
        mg_line("MGL-CARD %s id=%04x rev=%02x family=pm2 emulated=0 fb=%08lx mmio=%08lx vram=%lu", i.chip_name,
                i.device_id, i.revision, (unsigned long)i.fb_phys, (unsigned long)i.mmio_phys,
                (unsigned long)i.vram_bytes);
    }
    if (pm2.fb)
        mg_vram = pm2.fb;
    return 0;
}

/* The target, the localbuffer and the 3D state again (after the open or a recovery: the layer's state, then ours) */
static void state_again(void)
{
    (void)pm2_3d_target(mg_buffer_offset(mg.render_buffer), mg.pitch_px, 16, mg.rw, mg.rh);
    if (mg.has_aux)
        (void)pm2_3d_zbuf(mg.aux_off, mg.pitch_px, 0);
    (void)pm2_3d_begin();
    have_state = 0;
    mg.dirty |= MG_DIRTY_TARGET | MG_DIRTY_CLIP;
}

static FxBool win_open(int w, int h, GrColorFormat_t color_format, GrOriginLocation_t origin_location,
                       int nColBuffers, int nAuxBuffers)
{
    rg_open o;
    rg_opened op;
    int tries, voodoo_pitch;
    /* The pitch: the Voodoo's 1024 where the window has no depth buffer (two buffers at 640x480 leave 2.2 MB of
       textures), so LFB locks go straight into video memory: a read lock through the shadow reads the whole buffer
       out (t35: Screamer Rally's each frame, 2.8 fps, 17.4 at 1024). With a depth buffer, the mode's own (1024 would
       leave 1.1 MB of textures). pm2_pitch=0 or 1024 chooses. */
    voodoo_pitch = w <= 1024 && (mg_config.pm2_pitch == 1024 || (mg_config.pm2_pitch < 0 && nAuxBuffers <= 0));
    bias_x = (float)(mg_config.pm2_bias_set ? mg_config.pm2_bias[0] : PM2_BIAS_DEFAULT_X) / 64.0f;
    bias_y = (float)(mg_config.pm2_bias_set ? mg_config.pm2_bias[1] : PM2_BIAS_DEFAULT_Y) / 64.0f;
    if (mg_config.pm2_bias_set)
        mg_line("MGL-PM2 vertices moved %d,%d 64ths of a pixel (pm2_bias)", mg_config.pm2_bias[0],
                mg_config.pm2_bias[1]);
    rg_pm2_mclk_mhz = mg_config.pm2_mclk;
    for (tries = voodoo_pitch ? 0 : 1; tries < 2; tries++) {
        memset(&o, 0, sizeof o);
        o.width = w, o.height = h, o.color_bits = 16, o.depth_bits = nAuxBuffers > 0 ? 16 : 0, o.double_buffer = 1;
        o.pitch_px = tries == 0 ? 1024 : 0;
        if (rg_pm2_device.open(&o, &op) == 0)
            break;
        mg_log(tries == 0 ? MG_LOG_WARN : MG_LOG_ERROR, "pm2: %dx%d%s: %s", w, h, tries == 0 ? " at the pitch 1024" : "",
               rg_error());
        rg_pm2_device.close();
    }
    if (tries == 2)
        return FXFALSE;
    mg_vram = pm2.fb;
    mg.bpp = 16;
    mg.screen555 = 0;
    mg.scaled = 0, mg.sx = mg.sy = 1.0;
    mg.present_scaled = 0;
    mg.width = w, mg.height = h, mg.rw = w, mg.rh = h;
    mg.pitch_px = rg_pm2.pitch_px;
    mg.lfb_shadow = mg.pitch_px != 1024;
    if (nColBuffers > 2)
        warn_once(0, "triple buffering drawn as double");
    mg.nbuffers = 2;
    mg.has_aux = nAuxBuffers > 0 && op.depth_bits > 0;
    mg.zbits = 16;
    mg.color_format = color_format;
    mg.st.origin = origin_location == GR_ORIGIN_LOWER_LEFT ? GR_ORIGIN_LOWER_LEFT : GR_ORIGIN_UPPER_LEFT;
    mg.buf_off[0] = rg_pm2.front_off;
    mg.buf_off[1] = rg_pm2.back_off;
    mg.aux_off = mg.has_aux ? rg_pm2.z_off : 0;
    mg.heap_off = op.mem_start;
    mg.heap_end = op.mem_end;
    tex_heap_init(mg.heap_off, mg.heap_end);
    tex_reset();
    mg.front = 0, mg.back = 1;
    mg.render_buffer = GR_BUFFER_BACKBUFFER;
    mg.open = 1;
    mg.st.clip_x0 = 0; mg.st.clip_y0 = 0; mg.st.clip_x1 = w; mg.st.clip_y1 = h;
    dead_said = 0, recoveries = 0, sync_timeouts = 0;
    pm2_3d_xy_bias = 0.0f;              /* (coverage at the pixels' centres, as the Voodoo's: DOS-GL's runs) */
    state_again();
    mg_validate();
    if (mg.has_aux)
        pm2_3d_clear_rect(0, 0, mg.rw, mg.rh, 0, 0, 0, 1, 0, 0xFFFFu);  /* (as the Matrox cards: depth 0) */
    sync_said("open");
    (void)pm2_set_start(mg.buf_off[mg.front]);
    pm2_blank(0);                       /* (the device kept the output off until a frame: both buffers are black) */
    ramp_loaded = 0;
    mg_gamma_apply();
    mg.fogcol_valid = 0;
    mg_hooks_install();
    mg_line("MGL-WINOPEN %dx%d mode=pm2 bpp=16 pitch=%d buffers=%d aux=%d z16 vram=%lu heap=%lu lfb=%s", w, h,
            mg.pitch_px, mg.nbuffers, mg.has_aux, (unsigned long)op.vram_bytes,
            (unsigned long)(mg.heap_end - mg.heap_off), mg.lfb_shadow ? "shadow" : "direct");
    return FXTRUE;
}

static void win_close(void)
{
    sync_said("close");
    rg_pm2_device.close();              /* (the palette, the clock and the text mode put back) */
    mg.open = 0;
    ramp_loaded = 0;
    sys_unhook_faults();
    sys_unhook_exit();
    mg_line("MGL-WINCLOSE frames=%u sync_timeouts=%u recoveries=%u", mg.frame, sync_timeouts, recoveries);
}

static void fault(void) { rg_pm2_device.close(); }
static void exit_restore(void) { if (!pm2_dead) (void)pm2_sync(500000u); rg_pm2_device.close(); }
static void sync(void) { sync_said("sync"); }
static int busy(void) { return !pm2_dead && !pm2_idle(); }

static int in_vblank(void)
{
    const struct pm2_mode *m = pm2_current();
    return m && m->vb_end && (pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu) < m->vb_end;
}

static unsigned vcount(void)
{
    const struct pm2_mode *m = pm2_current();
    const unsigned l = (unsigned)(pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu);
    return m && l >= m->vb_end ? l - m->vb_end : 0;     /* (LineCount 0 at the blank's start: the picture after it) */
}

/* Glide's ramp through the RAMDAC's palette, which the 16-bit mode reads a component at a time (each 5- or 6-bit
 * value spread to 8: pm2_mode_palette); the identity left as the mode set it until another was loaded */
static void set_ramp(const uint8_t ramp[256])
{
    uint8_t pal[768];
    int i, identity = 1;
    for (i = 0; i < 256; i++)
        identity &= ramp[i] == i;
    if (!mg.open || (identity && !ramp_loaded))
        return;
    pm2_mode_palette(16, pal);
    for (i = 0; i < 768; i++)
        pal[i] = ramp[pal[i]];
    pm2_palette_write(pal);
    ramp_loaded = !identity;
}

/* ---- State ------------------------------------------------------------------------------------------------ */

static void validate(void)
{
    if (mg.dirty & MG_DIRTY_TARGET)
        (void)pm2_3d_target(mg_buffer_offset(mg.render_buffer), mg.pitch_px, 16, mg.rw, mg.rh);
    if (mg.dirty & (MG_DIRTY_TARGET | MG_DIRTY_CLIP)) {
        int y0 = mg.st.clip_y0, y1 = mg.st.clip_y1, x0 = mg.st.clip_x0, x1 = mg.st.clip_x1;
        if (mg.st.origin == GR_ORIGIN_LOWER_LEFT) {
            y0 = mg.height - mg.st.clip_y1;
            y1 = mg.height - mg.st.clip_y0;
        }
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > mg.rw) x1 = mg.rw;
        if (y1 > mg.rh) y1 = mg.rh;
        clip_empty = x1 <= x0 || y1 <= y0;
        if (!clip_empty)
            pm2_3d_clip(x0, y0, x1, y1);
    }
    mg.dirty = 0;
}

static void clear(int x0, int y0, int x1, int y1, GrColor_t color, FxU16 depth)
{
    const int colour = mg.st.color_mask_rgb != 0;
    const int z = mg.has_aux && mg.st.depth_mask && mg.st.depth_mode != GR_DEPTHBUFFER_DISABLE;
    engine_check("clear");
    if (pm2_dead || (!colour && !z))
        return;
    /* (block fills under the 3D state: the scissor their rectangle meanwhile, then Glide's clip window again) */
    pm2_3d_clear_rect(x0, y0, x1, y1, colour, mg_argb_to_565(mg_color_to_argb(color)), 0xFFFFu, z,
                      mg_depth_clear_value(depth), 0xFFFFu);
    mg.dirty |= MG_DIRTY_CLIP;
}

/* The flip queued in the stream (the chip finishes the frame, waits for the blank, shows the buffer, and holds later
 * drawing until then: the host goes on); interval 0, the Voodoo's no wait: the frame finished, ScreenBase written by
 * the host (taken at the next blank; the next frame may show in the old buffer until then) */
static void swap(int swap_interval)
{
    int i;
    engine_check("swap");
    if (pm2_dead)
        return;
    pm2_3d_forget();
    PROF_BACK(PROF_G_VSYNC);
    if (swap_interval <= 0) {
        sync_said("swap");
        (void)pm2_set_start(mg.buf_off[mg.back]);
    } else
        for (i = 0; i < swap_interval && i < 4; i++)
            if (pm2_queue_start(mg.buf_off[mg.back]) != 0)
                break;
    PROF_BACK(PROF_G_SWAP);
}

static void present_front(void) { }             /* (no scaled fits) */

/* The 3D state as the layer's setters take it, sent only when it changed */
typedef struct {
    int textured;
    pm2_texture tex;
    int blend;
    uint32_t op;
    int ztest, zfunc, zwrite;
    int chroma;
    uint32_t clo, chi;
    int fog;
    uint32_t fogc;
    int dither;
    uint32_t wmask;
} gstate;

static gstate cur;

static void apply(const gstate *n)
{
    const int all = !have_state;
    if (all || n->textured != cur.textured || (n->textured && memcmp(&n->tex, &cur.tex, sizeof n->tex)))
        pm2_3d_texture(n->textured ? &n->tex : NULL);
    if (all || n->blend != cur.blend || n->op != cur.op)
        pm2_3d_blend(n->blend, n->op);
    if (all || n->ztest != cur.ztest || n->zfunc != cur.zfunc || n->zwrite != cur.zwrite)
        pm2_3d_depth(n->ztest, n->zfunc, n->zwrite);
    if (all || n->chroma != cur.chroma || n->clo != cur.clo || n->chi != cur.chi)
        pm2_3d_chroma(n->chroma, n->clo, n->chi, 0);
    if (all || n->fog != cur.fog || n->fogc != cur.fogc)
        pm2_3d_fog(n->fog, n->fogc);
    if (all || n->dither != cur.dither)
        pm2_3d_dither(n->dither);
    if (all || n->wmask != cur.wmask)
        pm2_3d_write_mask(n->wmask);
    if (all)
        pm2_3d_smooth(1);
    cur = *n;
    have_state = 1;
}

/* ---- The combines ------------------------------------------------------------------------------------------
 * The environment is MODULATE: the texel's colour and alpha times the vertex's. The vertex's colour cf: 'c' the
 * core's whole colour combine at the vertex (no texel in it), 'f' the combine's factor (texel x factor), 'w' white
 * (the texel alone), 'l' the local (the texel's term dropped). Its alpha af: 'a' the core's alpha combine (no texel
 * in it: an opaque texel times it), 'f' its factor (texel's alpha x factor), '1' 255 (the texel's alpha alone). */
typedef struct { char cf, af; } eplan;

static int fbase(int f) { return f & 7; }
static int fone(int f) { return f == (GR_COMBINE_FACTOR_ZERO | 8); }
static int fzero(int f) { return f == GR_COMBINE_FACTOR_ZERO; }
static int ftex(int f, int tex_other)
{
    return fbase(f) == GR_COMBINE_FACTOR_TEXTURE_ALPHA || fbase(f) == GR_COMBINE_FACTOR_TEXTURE_RGB ||
           (fbase(f) == GR_COMBINE_FACTOR_OTHER_ALPHA && tex_other);
}

static int uses_other(int func)
{
    return func != GR_COMBINE_FUNCTION_ZERO && func != GR_COMBINE_FUNCTION_LOCAL &&
           func != GR_COMBINE_FUNCTION_LOCAL_ALPHA && func != GR_COMBINE_FUNCTION_SCALE_MINUS_LOCAL_ADD_LOCAL &&
           func != GR_COMBINE_FUNCTION_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA;
}

static eplan plan_of(int textured)
{
    const mg_state *s = &mg.st;
    eplan p;
    int func = (int)s->cc_func, f = (int)s->cc_factor, tex_other = s->cc_other == GR_COMBINE_OTHER_TEXTURE;
    p.cf = 'c', p.af = 'a';
    if (!textured)
        return p;
    if (tex_other && uses_other(func) && !fzero(f)) {
        if (s->cc_invert)
            warn_once(2, "an inverted colour combine with the texel: drawn without the inversion");
        switch (func) {
        case GR_COMBINE_FUNCTION_SCALE_OTHER:
            p.cf = fone(f) ? 'w' : ftex(f, tex_other) ? 'w' : 'f';
            if (ftex(f, tex_other))
                warn_once(3, "the texel scaled by a texel factor: drawn as the texel");
            break;
        case GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL:
            p.cf = fone(f) ? 'w' : 'f';
            if (!fone(f))
                warn_once(4, "a blend of the texel and the local: drawn as the texel times the factor");
            break;
        default:
            p.cf = fone(f) || ftex(f, tex_other) ? 'w' : 'f';
            warn_once(5, "a combine adding or subtracting the local: drawn as the texel times the factor");
            break;
        }
    } else if (ftex(f, tex_other)) {
        p.cf = 'l';
        warn_once(6, "a texel factor on the local colour: drawn as the local alone");
    }
    func = (int)s->ac_func, f = (int)s->ac_factor, tex_other = s->ac_other == GR_COMBINE_OTHER_TEXTURE;
    if (tex_other && uses_other(func) && !fzero(f)) {
        if (s->ac_invert)
            warn_once(7, "an inverted alpha combine with the texel: drawn without the inversion");
        if ((func == GR_COMBINE_FUNCTION_SCALE_OTHER || func == GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL)
            && fone(f))
            p.af = '1';
        else if (func == GR_COMBINE_FUNCTION_SCALE_OTHER && !ftex(f, tex_other))
            p.af = 'f';
        else {
            p.af = ftex(f, tex_other) ? '1' : 'f';
            warn_once(8, "an alpha combine of the texel's and the vertex's MODULATE hasn't: their product");
        }
    }
    return p;
}

/* Glide's compare (OpenGL's order: the chip's) reversed for W buffering's linear 1/w (nearer larger) */
static int cmp_of(GrCmpFnc_t f, int reversed)
{
    if (reversed)
        switch (f) {
        case GR_CMP_LESS: f = GR_CMP_GREATER; break;
        case GR_CMP_GREATER: f = GR_CMP_LESS; break;
        case GR_CMP_LEQUAL: f = GR_CMP_GEQUAL; break;
        case GR_CMP_GEQUAL: f = GR_CMP_LEQUAL; break;
        default: break;
        }
    return (unsigned)f < 8 ? (int)f : PM2_Z_ALWAYS;
}

static float clamp255(float f) { return f < 0 ? 0 : f > 255.0f ? 255.0f : f; }

static uint32_t byte_of(float f)
{
    int32_t i = f <= 0.0f ? 0 : f >= 255.0f ? 255 : mga_irint(f);
    return (uint32_t)i;
}

/* ---- Triangles -------------------------------------------------------------------------------------------- */

static void tri_one(const GrVertex *a, const GrVertex *b, const GrVertex *c, GrLOD_t lod);

void pm2_be_tri(const GrVertex *a, const GrVertex *b, const GrVertex *c)
{
    GrVertex poly[16];
    int depth = mg.st.depth_mode != GR_DEPTHBUFFER_DISABLE && mg.has_aux, n, i, fogged, mip, inside;
    int32_t ax, ay, bx, by, cx, cy;
    float x0, y0, x1, y1;
    if (!mg.open)
        return;
    mg_stats.tri_processed++;
    if (pm2_dead) {
        engine_check("draw");
        if (pm2_dead)
            return;
    }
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
    if (clip_empty)
        return;
    fogged = mg_fog_source() == GR_FOG_WITH_TABLE;
    mip = mg_uses_texture() && tmu0.has_source && tmu0.mipmap != GR_MIPMAP_DISABLE && tmu0.small > tmu0.large;
    if (!mg_uses_texture())
        mip |= MG_SPLIT_COMBINE;
    /* Clipped to the clip window on the CPU where it reaches past it: the chip's scissor would drop those pixels,
     * but only after walking them at its fill rate (DOS-GL's guard band: GLQuake 6.1 to 13.2 fps) */
    x0 = (float)mg.st.clip_x0, y0 = (float)mg.st.clip_y0, x1 = (float)mg.st.clip_x1, y1 = (float)mg.st.clip_y1;
    inside = a->x >= x0 && b->x >= x0 && c->x >= x0 && a->x <= x1 && b->x <= x1 && c->x <= x1 &&
             a->y >= y0 && b->y >= y0 && c->y >= y0 && a->y <= y1 && b->y <= y1 && c->y <= y1;
    if (inside) {
        mg_split(a, b, c, fogged, mip, tri_one);
        return;
    }
    poly[0] = *a, poly[1] = *b, poly[2] = *c;
    n = mg_clip_to_window(poly, 3);
    for (i = 2; i < n; i++)
        mg_split(&poly[0], &poly[i - 1], &poly[i], fogged, mip, tri_one);
}

static void tri_draw(const GrVertex *a, const GrVertex *b, const GrVertex *c, GrLOD_t lod, float flat);
static void tri_one(const GrVertex *a, const GrVertex *b, const GrVertex *c, GrLOD_t lod)
{
    tri_draw(a, b, c, lod, -1.0f);
}

/* ---- The chip's alpha is flat across a triangle (the Delta takes one vertex's). Where the blend or the alpha test
 * reads the vertices' alpha and it varies, the triangle is cut along it into slices at most 8 levels (1/32) apart,
 * each drawn with its middle's: DOS-GL's way (t14's ramp, t13's alpha cells). Every value of a GrVertex is linear in
 * screen space (the colours, s/w, t/w, 1/w, z), so a cut's vertices are interpolated exactly. ---- */
typedef struct { GrVertex v; float a; } avert;

static void lerpv(GrVertex *o, const GrVertex *a, const GrVertex *b, float k)
{
    const float *fa = (const float *)a, *fb = (const float *)b;
    float *fo = (float *)o;
    unsigned i;
    for (i = 0; i < sizeof(GrVertex) / sizeof(float); i++)
        fo[i] = fa[i] + (fb[i] - fa[i]) * k;
}

/* The part of a polygon where alpha is at least (keep_ge) or at most bound */
static int cut_alpha(avert *out, const avert *in, int n, float bound, int keep_ge)
{
    int i, m = 0;
    for (i = 0; i < n && m < 15; i++) {
        const avert *p = &in[i], *q = &in[(i + 1) % n];
        const int pin = keep_ge ? p->a >= bound : p->a <= bound, qin = keep_ge ? q->a >= bound : q->a <= bound;
        if (pin)
            out[m++] = *p;
        if (pin != qin && m < 15) {
            const float k = (bound - p->a) / (q->a - p->a);
            lerpv(&out[m].v, &p->v, &q->v, k);
            out[m].a = bound;
            m++;
        }
    }
    return m;
}

static void slices(const GrVertex *const g[3], const float al[3], GrLOD_t lod)
{
    avert tri[3], mid[16], piece[16];
    float lo = al[0], hi = al[0], b0, b1;
    int n, i, k, m, j;
    for (i = 0; i < 3; i++) {
        tri[i].v = *g[i], tri[i].a = al[i];
        if (al[i] < lo) lo = al[i];
        if (al[i] > hi) hi = al[i];
    }
    n = (int)((hi - lo) / 8.0f) + 1;
    if (n > 32)
        n = 32;
    for (k = 0; k < n; k++) {
        b0 = lo + (hi - lo) * (float)k / (float)n;
        b1 = k + 1 == n ? hi : lo + (hi - lo) * (float)(k + 1) / (float)n;
        m = k ? cut_alpha(mid, tri, 3, b0, 1) : (memcpy(mid, tri, sizeof tri), 3);
        m = k + 1 < n ? cut_alpha(piece, mid, m, b1, 0) : (memcpy(piece, mid, sizeof mid[0] * (size_t)m), m);
        for (j = 2; j < m; j++)
            tri_draw(&piece[0].v, &piece[j - 1].v, &piece[j].v, lod, (b0 + b1) * 0.5f);
    }
}

static void tri_draw(const GrVertex *a, const GrVertex *b, const GrVertex *c, GrLOD_t lod, float flat)
{
    const mg_state *s = &mg.st;
    const GrVertex *g[3];
    pm2_vertex v[3];
    tex_level_hw hw;
    tex_variant var;
    gstate ns;
    eplan p;
    int wmode = s->depth_mode == GR_DEPTHBUFFER_WBUFFER || s->depth_mode == GR_DEPTHBUFFER_WBUFFER_COMPARE_TO_BIAS;
    int depth = s->depth_mode != GR_DEPTHBUFFER_DISABLE && mg.has_aux;
    int textured, fog, mult2, keyed, atest, recipe, n, mode, lo, hi;
    uint32_t rgb8[3], al8[3];
    float al[3], af = 255.0f, alpha_avg, q[3];
    double ks = 0, kt = 0, st[3][2];
    g[0] = a, g[1] = b, g[2] = c;
    textured = mg_uses_texture() && tmu0.has_source;
    fog = mg_fog_source() != GR_FOG_DISABLE;
    mult2 = fog && (s->fog_mode & GR_FOG_MULT2);
    keyed = textured && s->chroma_mode == GR_CHROMAKEY_ENABLE;
    memset(&var, 0, sizeof var);
    if (keyed) {
        var.kind = TV_CHROMA;
        var.chroma = mg_color_to_argb(s->chroma_value) & 0xFFFFFFu;
    }
    if (textured)
        textured = tex_bind_level(lod, &var, &hw) == 0;
    keyed &= textured;
    p = plan_of(textured);
    if (textured && p.cf == 'c')
        warn_once(17, "a texel the colour combine doesn't read (its alpha or the key does): MODULATE multiplies its "
                      "colour in");
    memset(&ns, 0, sizeof ns);

    /* The texture: the bound level alone (the Voodoo's level for this piece), one filter for the piece */
    ns.textured = textured;
    if (textured) {
        int minified = lod > tmu0.large;
        if (!minified && tmu0.minf != tmu0.magf) {
            mg_lod_planes L;
            mg_lod_setup(&L, a, b, c);
            minified = mg_minified_at(&L, (a->x + b->x + c->x) / 3.0, (a->y + b->y + c->y) / 3.0);
        }
        ns.tex.base = hw.org;
        ns.tex.fmt = hw.hwfmt == HW_TW15 ? PM2_TF_5551 : hw.hwfmt == HW_TW12 ? PM2_TF_4444 : PM2_TF_565;
        /* (the texel's alpha read as 1 - TextureDataFormat's NoAlphaBuffer - where the alpha combine doesn't take it:
           MODULATE's alpha is then the vertices' alone, as the Voodoo's alpha source; t13 frame 1's cells 0, 1, 6 and
           7, t32. Not with the key: its texels' alpha 0 is what the chroma test drops) */
        ns.tex.no_alpha = hw.hwfmt == HW_TW16 || (p.af == 'a' && !keyed);
        ns.tex.lw = hw.w_log2, ns.tex.lh = hw.h_log2;
        ns.tex.linear = (minified ? tmu0.minf : tmu0.magf) == GR_TEXTUREFILTER_BILINEAR;
        ns.tex.wrap_s = tmu0.clamp_s == GR_TEXTURECLAMP_CLAMP ? PM2_WRAP_CLAMP : PM2_WRAP_REPEAT;
        ns.tex.wrap_t = tmu0.clamp_t == GR_TEXTURECLAMP_CLAMP ? PM2_WRAP_CLAMP : PM2_WRAP_REPEAT;
        ns.tex.env = PM2_ENV_MODULATE;
        if (tmu0.combine_set) {
            ks = (double)hw.logical_maxdim / (256.0 * (double)(1 << hw.w_log2));
            kt = (double)hw.logical_maxdim / (256.0 * (double)(1 << hw.h_log2));
        }
        if (tmu0.combine_set && (tmu0.rgb_func != GR_COMBINE_FUNCTION_LOCAL || tmu0.alpha_func != GR_COMBINE_FUNCTION_LOCAL ||
                                 tmu0.rgb_invert || tmu0.alpha_invert))
            warn_once(10, "a texture combine other than the texel: drawn as the texel");
    }

    /* The vertices' colour and alpha as the plan has them */
    for (n = 0; n < 3; n++) {
        float rgb[3];
        switch (mult2 ? '0' : p.cf) {
        case 'f': mg_cc_vertex(g[n], 1, rgb); break;
        case 'l': mg_cc_local_vertex(g[n], 0, rgb); break;
        case 'w': rgb[0] = rgb[1] = rgb[2] = 255.0f; break;
        case '0': rgb[0] = rgb[1] = rgb[2] = 0; break;
        default: mg_cc_vertex(g[n], 0, rgb); break;
        }
        rgb8[n] = byte_of(rgb[0]) << 16 | byte_of(rgb[1]) << 8 | byte_of(rgb[2]);
        al[n] = p.af == '1' ? 255.0f : clamp255(mg_ac_vertex(g[n], p.af == 'f'));
    }
    /* (the chip's alpha is flat across a triangle: sliced where the blend or the test reads the vertices' and it
       varies by more than 8 levels; a slice's own given as flat; else their average) */
    alpha_avg = flat >= 0 ? flat : (al[0] + al[1] + al[2]) / 3.0f;
    recipe = s->color_mask_rgb ? pm2g_recipe(s->blend_src, s->blend_dst) : PM2G_R_OFF;
    if (flat < 0 && p.af != '1') {
        const float lo = al[0] < al[1] ? (al[0] < al[2] ? al[0] : al[2]) : (al[1] < al[2] ? al[1] : al[2]);
        const float hi = al[0] > al[1] ? (al[0] > al[2] ? al[0] : al[2]) : (al[1] > al[2] ? al[1] : al[2]);
        const int reads = s->alpha_test_func != GR_CMP_ALWAYS || recipe == PM2G_R_84 || recipe == PM2G_R_81 ||
                          recipe == PM2G_R_DARKEN || recipe == PM2G_R_DARKEN_INV || recipe == PM2G_R_84_INV;
        if (reads && hi - lo > 8.0f) {
            slices(g, al, lod);
            return;
        }
    }
    if (textured)
        af = alpha_avg;

    /* Blending, by recipe */
    ns.wmask = s->color_mask_rgb ? 0xFFFFFFFFu : 0;
    for (n = 0; n < 3; n++)
        al8[n] = byte_of(alpha_avg);
    switch (recipe) {
    case PM2G_R_84: ns.blend = 1, ns.op = PM2_BLEND_TI_BLEND; break;
    case PM2G_R_81: ns.blend = 1, ns.op = PM2_BLEND_TI_PREMULT; break;
    case PM2G_R_16: ns.blend = 1, ns.op = PM2_BLEND_TI_FORMAT; break;
    case PM2G_R_BLACK:
        for (n = 0; n < 3; n++)
            rgb8[n] = 0;
        break;
    case PM2G_R_ADD:
        ns.blend = 1, ns.op = PM2_BLEND_TI_PREMULT;
        al8[0] = al8[1] = al8[2] = 0;   /* (ONE, ONE_MINUS_SRC_ALPHA with the source's alpha 0) */
        break;
    case PM2G_R_ADD_PM:
        ns.blend = 1, ns.op = PM2_BLEND_TI_PREMULT;
        if (textured && p.af != 'a')
            warn_once(12, "SRC_ALPHA, ONE by the texel's alpha: drawn as ONE, ONE");
        else
            for (n = 0; n < 3; n++) {   /* (the colour times its alpha, at each vertex) */
                const uint32_t k = byte_of(al[n]);
                rgb8[n] = ((rgb8[n] >> 16 & 0xFFu) * k / 255u) << 16 | ((rgb8[n] >> 8 & 0xFFu) * k / 255u) << 8
                          | (rgb8[n] & 0xFFu) * k / 255u;
            }
        al8[0] = al8[1] = al8[2] = 0;
        break;
    case PM2G_R_DARKEN:
        ns.blend = 1, ns.op = PM2_BLEND_TI_BLEND;
        for (n = 0; n < 3; n++)
            rgb8[n] = 0;
        break;
    case PM2G_R_DARKEN_INV:
    case PM2G_R_84_INV:
        if (textured && p.af != 'a') {
            warn_once(13, "a blend by one minus the texel's alpha: drawn as a 50% blend");
            ns.blend = 1, ns.op = PM2_BLEND_TI_BLEND, al8[0] = al8[1] = al8[2] = 128u;
            break;
        }
        ns.blend = 1, ns.op = PM2_BLEND_TI_BLEND;
        for (n = 0; n < 3; n++) {
            al8[n] = 255u - al8[n];
            if (recipe == PM2G_R_DARKEN_INV)
                rgb8[n] = 0;
        }
        break;
    case PM2G_R_HALF:
        if (mg_config.g100_additive == 1) {
            warn_once(14, "a blend the Permedia 2 has not: skipped (g100_additive=1)");
            return;
        }
        warn_once(15, "a blend the Permedia 2 has not (the colour modulates and others): drawn as a 50% blend");
        ns.blend = 1, ns.op = PM2_BLEND_TI_BLEND, al8[0] = al8[1] = al8[2] = 128u;
        break;
    default:
        break;
    }

    /* The alpha test and the chroma key: the chroma test on the texel's alpha; untextured, decided here */
    atest = s->alpha_test_func != GR_CMP_ALWAYS;
    if (textured && p.af != 'a' && (atest || keyed)) {
        int approx;
        if (pm2g_bounds(atest, s->alpha_test_func, (float)s->alpha_test_ref, p.af == '1' ? 255.0f : af, keyed,
                        &mode, &lo, &hi, &approx) != 0)
            return;
        if (approx)
            warn_once(9, "the chroma key with an alpha test NOTEQUAL: the key alone");
        ns.chroma = mode, ns.clo = (uint32_t)lo << 24, ns.chi = (uint32_t)hi << 24 | 0xFFFFFFu;
    } else {
        if (atest && !pm2g_cmp_pass(s->alpha_test_func, alpha_avg, (float)s->alpha_test_ref))
            return;                     /* (the vertices' alpha, flat: the triangle kept or dropped whole) */
        if (keyed) {
            int m, l, hh, ap;
            (void)pm2g_bounds(0, GR_CMP_ALWAYS, 0, 255.0f, 1, &m, &l, &hh, &ap);
            ns.chroma = m, ns.clo = (uint32_t)l << 24, ns.chi = (uint32_t)hh << 24 | 0xFFFFFFu;
        }
    }
    ns.ztest = depth;
    ns.zfunc = depth ? cmp_of(s->depth_func, wmode) : PM2_Z_ALWAYS;
    ns.zwrite = depth && s->depth_mask;
    ns.fog = fog;
    ns.fogc = (s->fog_mode & GR_FOG_ADD2) ? 0u : (mg_color_to_argb(s->fog_color) & 0xFFFFFFu);
    ns.dither = s->dither != GR_DITHER_DISABLE;
    apply(&ns);

    /* The vertices: moved by the bias (pm2_bias: the chip's samples on an edge fall the Voodoo's way), the texture
       taken back along its gradients by as much (s/w, t/w and 1/w, as the SiS 6326 back end does) */
    for (n = 0; n < 3; n++) {
        const GrVertex *gv = g[n];
        int32_t sx = mg_snap16(gv->x), sy = mg_snap16(gv->y);
        double z;
        if (s->origin == GR_ORIGIN_LOWER_LEFT)
            sy = mg.height * 16 - sy;
        v[n].x = (float)sx * (1.0f / 16.0f) + bias_x;
        v[n].y = (float)sy * (1.0f / 16.0f) + bias_y;
        if (wmode)
            z = mg_wdepth_from_oow(gv->oow, 16);
        else {
            z = gv->ooz + s->depth_bias;
            if (z < 0) z = 0;
            if (z > 65535.0) z = 65535.0;
            z = (double)mga_ifloor(z + 0.5);  /* (the integer the Voodoo keeps, as the TNT2 and Savage4 store it) */
        }
        v[n].z = (float)(z * (1.0 / 65536.0));
        v[n].argb = al8[n] << 24 | rgb8[n];
        v[n].f = fog ? (float)(1.0 - mg_fog_vertex(gv) / 255.0) : 1.0f;
        q[n] = (s->stw_hint & GR_STWHINT_W_DIFF_TMU0) ? gv->tmuvtx[0].oow : gv->oow;
        if (!(q[n] > 0))
            q[n] = 1e-6f;
        st[n][0] = st[n][1] = 0;
        if (textured)
            mg_st_of(gv, &st[n][0], &st[n][1]);
    }
    if (textured && (bias_x != 0 || bias_y != 0)) {
        double X[3], Y[3], S[3], T[3], Q[3], area, dx = -bias_x, dy = -bias_y;
        for (n = 0; n < 3; n++) {
            X[n] = g[n]->x, Y[n] = g[n]->y;
            Q[n] = q[n];
            S[n] = st[n][0] * Q[n], T[n] = st[n][1] * Q[n];
        }
        if (s->origin == GR_ORIGIN_LOWER_LEFT)
            dy = -dy;
        area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
        if (area != 0) {
#define GX(A) (((A[1] - A[0]) * (Y[2] - Y[0]) - (A[2] - A[0]) * (Y[1] - Y[0])) / area)
#define GY(A) (((X[1] - X[0]) * (A[2] - A[0]) - (X[2] - X[0]) * (A[1] - A[0])) / area)
            const double sgx = GX(S), sgy = GY(S), tgx = GX(T), tgy = GY(T), qgx = GX(Q), qgy = GY(Q);
#undef GX
#undef GY
            for (n = 0; n < 3; n++) {
                const double q2 = Q[n] + qgx * dx + qgy * dy;
                if (q2 > 0) {
                    st[n][0] = (S[n] + sgx * dx + sgy * dy) / q2;
                    st[n][1] = (T[n] + tgx * dx + tgy * dy) / q2;
                    q[n] = (float)q2;
                }
            }
        }
    }
    for (n = 0; n < 3; n++) {
        v[n].q = textured ? q[n] : 1.0f;
        v[n].u = textured ? (float)(st[n][0] * ks) : 0.0f;
        v[n].v = textured ? (float)(st[n][1] * kt) : 0.0f;
    }
    if (pm2_tri(&v[0], &v[1], &v[2]) < 0) {
        engine_check("draw");
        return;
    }
    mg_stats.tris++;
    mg_stats.tri_drawn++;
}

/* A level the texture manager converted (565, 1555 or 4444, hw_w x hw_h, rows hw_w apart: hw_w at least 32, one of
 * TI's widths) into place by the CPU (the core synced first) */
static void tex_write(uint32_t org, const uint16_t *texels, int hw_w, int hw_h)
{
    pm2_texture t;
    memset(&t, 0, sizeof t);
    while ((1 << t.lw) < hw_w)
        t.lw++;
    while ((1 << t.lh) < hw_h)
        t.lh++;
    t.base = org, t.fmt = PM2_TF_565;   /* (two bytes a texel whatever the format) */
    if (pm2_tex_load_ex(&t, texels, 0) != 0)
        warn_once(16, "a texture level outside video memory: not written");
}

const mg_backend mg_pm2_backend = {
    "3dlabs", probe, win_open, win_close, fault, exit_restore, sync, busy, in_vblank, vcount, set_ramp, validate,
    clear, swap, present_front, pm2_be_tri, tex_write, 64, 0, 0, 0, 32, NULL, NULL
};
