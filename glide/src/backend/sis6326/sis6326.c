/* sis6326.c - the SiS 6326's Glide back end (SI5 of docs/sis6326.md; the plan of 2026-12-11, Design 5): Glide 2
 * through the SiS 6326 device (hal/src/rg/sis6326.c: the mode, the buffers in the low 4 MB, the texture heap above)
 * and its layer (hal/src/sis6326: 2D, the display start, the 3D engine's triangles with the host's sort).
 *
 * - The window: the BIOS's 16-bit (565) mode at the Voodoo's 2048-byte pitch where it fits, so LFB locks go
 *   straight into video memory; else the mode's own pitch with every lock through the core's shadow. Double
 *   buffered. Gamma by the DAC's 24-bit palette for direct colour. The aux buffer is Z16, of which the chip keeps 15 bits: the Voodoo's 16-bit depth is stored halved,
 *   and the LFB's depth access sees it doubled (lfb_access, put back before the next drawing or at lfb_done).
 * - Clears by the 2D engine (a 3D-set 8284 D31 cleared first: sis_ece_flush), flips by the display start, then the
 *   retrace.
 * - Triangles: Glide's clip window is the chip's scissor; only vertices beyond a guard band are clipped on the CPU
 *   (DOS-GL's guard, proven on the P3). The Voodoo's level per triangle (share.c: one level bound, pieces where the
 *   level or table fog changes), one filter a piece, the clamp the chip's own.
 * - The combines on the chip's texture environment: its colour is the texel, the vertex's colour, their product, or
 *   DECAL's blend by the texel's alpha; its alpha the texel's, the vertex's or their product. The vertices carry
 *   what the core's combine units work out there, and the specular add is Glide's "+ local". What can't be
 *   expressed is drawn as the nearest form and said once.
 * - Every blend factor (PREFOG_COLOR drawn as SRC_COLOR, said once), the alpha test, fog by a factor per vertex.
 * - Chroma key: keyed texture variants (the key's texels alpha 0) and the alpha test greater than 0.
 * - A stopped engine: the layer's recovery steps; if none works, nothing more is drawn (said once). */
#include "glide/mg.h"
#include "backend/backend.h"
#include "backend/share.h"
#include "combine/eval.h"
#include "tex/texmgr.h"
#include "tex/texconv.h"
#include "dll/config.h"
#include "rg/device.h"
#include "rg/sis6326_dev.h"
#include "sis6326/sis6326.h"
#include "mga/sys.h"
#include "mga/fp.h"
#include <string.h>

static int warned[32];

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        mg_log(MG_LOG_WARN, "sis6326: %s", what);
    }
}

static void log_line(const char *line) { mg_line("%s", line); }

/* ---- The card --------------------------------------------------------------------------------------------- */

static int pitch_bytes;                 /* the colour buffers' and the depth buffer's */
static unsigned sync_timeouts, recoveries;
static unsigned long vs_waits, vs_fails;
static int dead_said;
static int clip_empty;                  /* Glide's clip window holds no pixel: nothing drawn */
static int have_state;                  /* the 3D state below was sent since the window opened (or the engine came
                                           back) */
static int z_doubled;                   /* the depth buffer holds the Voodoo's 16-bit values for the LFB */
/* The vertices' shift beyond the layer's half pixel (sis_3d_xy_bias: the chip samples at whole pixels, the Voodoo at
 * their centres), the texture moved back along its gradients by it (the Savage4's way). A sample exactly on an edge
 * is the chip's on right and bottom edges, the Voodoo's on top and left: 3/64 up and left turns the ties the Voodoo's
 * way (the P3, 6316c8c: t04's pixels out 556 at 0, 209 at 1/64, 158 at 2, 133 at 3, 139 at 4, 282 at 6; t08's 160 at
 * 0, none from 1). The option sis_bias=X,Y in 64ths tries others. */
#define SIS_BIAS_DEFAULT (-3)
static float bias_x, bias_y;
static int ramp_loaded;                 /* a ramp other than the identity is in the DAC's palette */

static void z_restore(void);

/* The Voodoo's 16-bit depth value in the chip's 15 bits: halved, Z downward; W (a linear 1/w, small far away)
 * upward, so a far fragment's value stays above a cleared 0 as in the Voodoo's 16 bits (t07's far tips) */
static int w_mode(void)
{
    return mg.st.depth_mode == GR_DEPTHBUFFER_WBUFFER || mg.st.depth_mode == GR_DEPTHBUFFER_WBUFFER_COMPARE_TO_BIAS;
}
static unsigned halve(unsigned v, int w) { return w ? (v + 1u) >> 1 : v >> 1; }

/* A stopped engine (a wait ran out: sis_dead): the layer's recovery steps, said; none working, said once */
static void engine_check(const char *where)
{
    int n;
    if (!sis_dead || dead_said)
        return;                         /* (none of the steps worked once: not tried at every triangle) */
    n = sis_recover(NULL);
    if (n > 0) {
        if (++recoveries <= 8)
            mg_line("MGL-W sis6326 the engine stopped (%s: %s) and came back by %s (%u so far)", where, sis_dead_why,
                    sis_recover_steps[n], recoveries);
        have_state = 0;
        mg.dirty |= MG_DIRTY_TARGET | MG_DIRTY_CLIP;
        return;
    }
    if (!dead_said) {
        dead_said = 1;
        mg_log(MG_LOG_ERROR, "sis6326: the engine stopped (%s: %s) and none of the recovery steps brought it back: "
               "nothing more is drawn (SISRESET.EXE may clear it, else the PC needs a power cycle)", where,
               sis_dead_why);
    }
}

static void sync_said(const char *where)
{
    if (sis_sync(SIS_WAIT_US) != 0 && ++sync_timeouts <= 8)
        mg_line("MGL-W sis6326 sync timed out (%s, frame %u)", where, mg.frame);
    engine_check(where);
}

static int probe(void)
{
    static int said;
    rg_info i;
    rg_set_format(mg_vsnprintf);
    rg_set_log(log_line);
    if (rg_sis6326_device.probe() != 0)
        return -1;
    if (!said) {
        said = 1;
        rg_sis6326_device.info(&i);
        mg_line("MGL-CARD %s id=%04x rev=%02x family=sis6326 emulated=0 fb=%08lx mmio=%08lx vram=%lu", i.chip_name,
                i.device_id, i.revision, (unsigned long)i.fb_phys, (unsigned long)i.mmio_phys,
                (unsigned long)i.vram_bytes);
    }
    if (sis.fb)
        mg_vram = sis.fb;
    return 0;
}

/* A 16-bit surface (a colour buffer, or the depth buffer as one) filled by the 2D engine */
static void fill16(uint32_t off, int x, int y, int w, int h, uint32_t v)
{
    if (w <= 0 || h <= 0)
        return;
    sis_set_target(off, pitch_bytes, 16);
    sis_set_clip(0, 0, mg.rw, mg.rh);
    sis_fill(x, y, w, h, v);
}

static FxBool win_open(int w, int h, GrColorFormat_t color_format, GrOriginLocation_t origin_location,
                       int nColBuffers, int nAuxBuffers)
{
    rg_open o;
    rg_opened op;
    int tries;
    bias_x = (float)(mg_config.sis_bias_set ? mg_config.sis_bias[0] : SIS_BIAS_DEFAULT) / 64.0f;
    bias_y = (float)(mg_config.sis_bias_set ? mg_config.sis_bias[1] : SIS_BIAS_DEFAULT) / 64.0f;
    if (mg_config.sis_bias_set)
        mg_line("MGL-SIS6326 vertices moved %d,%d 64ths of a pixel (sis_bias)", mg_config.sis_bias[0],
                mg_config.sis_bias[1]);
    /* The Voodoo's LFB stride first (locks straight into video memory), the mode's own if that doesn't fit */
    for (tries = 0; tries < 2; tries++) {
        memset(&o, 0, sizeof o);
        o.width = w, o.height = h, o.color_bits = 16, o.depth_bits = nAuxBuffers > 0 ? 16 : 0, o.double_buffer = 1;
        o.pitch_px = tries == 0 && w <= 1024 ? 1024 : 0;
        if (rg_sis6326_device.open(&o, &op) == 0)
            break;
        rg_sis6326_device.close();
    }
    if (tries == 2) {
        mg_log(MG_LOG_ERROR, "sis6326: %dx%d: %s", w, h, rg_error());
        return FXFALSE;
    }
    if (!sis.d3 && sis_3d_begin() != 0) {
        mg_log(MG_LOG_ERROR, "sis6326: %dx%d: the 3D engine didn't start", w, h);
        rg_sis6326_device.close();
        return FXFALSE;
    }
    pitch_bytes = rg_sis6326.pitch_bytes;
    mg_vram = sis.fb;
    mg.bpp = 16;
    mg.screen555 = 0;
    mg.scaled = 0, mg.sx = mg.sy = 1.0;
    mg.present_scaled = 0;
    mg.width = w, mg.height = h, mg.rw = w, mg.rh = h;
    mg.pitch_px = pitch_bytes / 2;
    mg.lfb_shadow = mg.pitch_px != 1024;
    if (nColBuffers > 2)
        warn_once(0, "triple buffering drawn as double");
    mg.nbuffers = 2;
    mg.has_aux = nAuxBuffers > 0 && op.depth_bits > 0;
    mg.zbits = 16;
    mg.color_format = color_format;
    mg.st.origin = origin_location == GR_ORIGIN_LOWER_LEFT ? GR_ORIGIN_LOWER_LEFT : GR_ORIGIN_UPPER_LEFT;
    mg.buf_off[0] = rg_sis6326.front_off;
    mg.buf_off[1] = rg_sis6326.back_off;
    mg.aux_off = mg.has_aux ? rg_sis6326.z_off : 0;
    mg.heap_off = op.mem_start;
    mg.heap_end = op.mem_end;
    tex_heap_init(mg.heap_off, mg.heap_end);
    tex_reset();
    mg.front = 0, mg.back = 1;
    mg.render_buffer = GR_BUFFER_BACKBUFFER;
    mg.open = 1;
    mg.dirty = ~0u;
    mg.st.clip_x0 = 0; mg.st.clip_y0 = 0; mg.st.clip_x1 = w; mg.st.clip_y1 = h;
    have_state = 0, z_doubled = 0, dead_said = 0;
    mg_validate();
    (void)sis_ece_flush();
    if (mg.has_aux)
        fill16(mg.aux_off, 0, 0, mg.rw, mg.rh, 0);         /* (as the Matrox cards: depth 0) */
    mg.dirty = ~0u;
    sync_said("open");
    (void)sis_set_start(mg.buf_off[mg.front]);
    mg_gamma_apply();
    mg.fogcol_valid = 0;
    mg_hooks_install();
    mg_line("MGL-WINOPEN %dx%d mode=sis6326 bpp=16 pitch=%d buffers=%d aux=%d z15 vram=%lu heap=%lu lfb=%s", w, h,
            mg.pitch_px, mg.nbuffers, mg.has_aux, (unsigned long)op.vram_bytes,
            (unsigned long)(mg.heap_end - mg.heap_off), mg.lfb_shadow ? "shadow" : "direct");
    return FXTRUE;
}

static void win_close(void)
{
    z_restore();
    if (ramp_loaded) {                  /* (the identity back before the text mode, for whatever sets a mode next) */
        uint8_t id[256];
        int i;
        for (i = 0; i < 256; i++)
            id[i] = (uint8_t)i;
        sis_gamma_ramp(16, id);
        ramp_loaded = 0;
    }
    sync_said("close");
    rg_sis6326_device.close();
    mg.open = 0;
    sys_unhook_faults();
    sys_unhook_exit();
    mg_line("MGL-WINCLOSE frames=%u sync_timeouts=%u recoveries=%u vsync_waits=%lu failed=%lu", mg.frame,
            sync_timeouts, recoveries, vs_waits, vs_fails);
}

static void fault(void) { rg_sis6326_device.close(); }
static void exit_restore(void) { (void)sis_sync(SIS_WAIT_US); rg_sis6326_device.close(); }
static void sync(void) { sync_said("sync"); }
static int busy(void) { return !sis_dead && !sis_idle(); }
static int in_vblank(void) { return (sys_inb(0x3DA) & 0x08) != 0; }
static unsigned vcount(void) { return 0; }

/* Glide's ramp into the DAC's 24-bit palette for direct colour (the layer's sis_gamma_ramp); the identity left as
 * the BIOS's mode set made it until another was loaded */
static void set_ramp(const uint8_t ramp[256])
{
    int i, identity = 1;
    for (i = 0; i < 256; i++)
        identity &= ramp[i] == i;
    if (!mg.open || (identity && !ramp_loaded))
        return;
    sis_gamma_ramp(16, ramp);
    ramp_loaded = !identity;
}

/* ---- The LFB's depth: the chip keeps the Voodoo's 16-bit depth halved (15 bits). Before the core reads or writes
 * the depth buffer it is doubled in place; halved back at lfb_done (writes) or before the next drawing, clear or
 * swap (reads have no lfb_done). The low bit a write sets is lost. ---- */

static void z_scale(int up)
{
    const int w = w_mode();
    int x, y;
    for (y = 0; y < mg.rh; y++) {
        volatile uint16_t *z = (volatile uint16_t *)(sis.fb + mg.aux_off) + (uint32_t)y * (uint32_t)mg.pitch_px;
        for (x = 0; x < mg.rw; x++)
            z[x] = (uint16_t)(up ? (unsigned)z[x] << 1 : halve(z[x], w));
    }
}

static void z_restore(void)
{
    if (z_doubled) {
        z_doubled = 0;
        z_scale(0);
    }
}

static void lfb_access(GrBuffer_t b, int flags)
{
    if (!mg.open || !mg.has_aux || sis_dead || (b != GR_BUFFER_AUXBUFFER && !(flags & MG_LFB_DEPTH)) || z_doubled)
        return;
    sync_said("lfb");
    z_scale(1);
    z_doubled = 1;
}

static void lfb_done(GrBuffer_t b, int flags)
{
    MGA_UNUSED(b);
    MGA_UNUSED(flags);
    z_restore();
}

/* ---- State ------------------------------------------------------------------------------------------------ */

static void validate(void)
{
    if (mg.dirty & MG_DIRTY_TARGET) {
        sis_3d_target(mg_buffer_offset(mg.render_buffer), pitch_bytes, 16, mg.rw, mg.rh);
        if (mg.has_aux)
            sis_3d_zbuf(mg.aux_off, pitch_bytes);
    }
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
            sis_3d_clip(x0, y0, x1, y1);
    }
    mg.dirty = 0;
}

static void clear(int x0, int y0, int x1, int y1, GrColor_t color, FxU16 depth)
{
    z_restore();
    engine_check("clear");
    if (sis_dead)
        return;
    (void)sis_ece_flush();              /* (8284 D31 left by 3D drawing cleared first) */
    if (mg.st.color_mask_rgb)
        fill16(mg_buffer_offset(mg.render_buffer), x0, y0, x1 - x0, y1 - y0, mg_argb_to_565(mg_color_to_argb(color)));
    if (mg.has_aux && mg.st.depth_mask && mg.st.depth_mode != GR_DEPTHBUFFER_DISABLE)
        fill16(mg.aux_off, x0, y0, x1 - x0, y1 - y0, halve(mg_depth_clear_value(depth), w_mode()));
    sync_said("clear");                 /* (the fills done before the 3D engine draws over them) */
}

/* The engine idle, the start written, then the retrace (the device's order) */
static void swap(int swap_interval)
{
    int i;
    z_restore();
    sync_said("swap");
    (void)sis_set_start(mg.buf_off[mg.back]);
    PROF_BACK(PROF_G_VSYNC);
    for (i = 0; i < swap_interval; i++) {
        if (sis_vsync_wait(50000) != 0)
            vs_fails++;
        vs_waits++;
    }
    PROF_BACK(PROF_G_SWAP);
}

static void present_front(void) { }             /* (no scaled fits) */

/* The 3D state as the layer's setters take it, sent only when it changed (each setter sends every state register
 * again before the next triangle) */
typedef struct {
    int textured;
    sis_texture tex;
    int rop, blend, bsrc, bdst;
    int ztest, zfunc, zwrite;
    int atest, afunc, aref;
    int fog;
    uint32_t fogc;
    int spec, dither;
} gstate;

static gstate cur;

static void apply(const gstate *n)
{
    const int all = !have_state;
    if (all || n->textured != cur.textured || (n->textured && memcmp(&n->tex, &cur.tex, sizeof n->tex)))
        sis_3d_texture(n->textured ? &n->tex : NULL);
    if (all || n->rop != cur.rop)
        sis_3d_rop(n->rop);
    if (all || n->blend != cur.blend || n->bsrc != cur.bsrc || n->bdst != cur.bdst)
        sis_3d_blend(n->blend, n->bsrc, n->bdst);
    if (all || n->ztest != cur.ztest || n->zfunc != cur.zfunc || n->zwrite != cur.zwrite)
        sis_3d_depth(n->ztest, n->zfunc, n->zwrite);
    if (all || n->atest != cur.atest || n->afunc != cur.afunc || n->aref != cur.aref)
        sis_3d_alpha_test(n->atest, n->afunc, n->aref);
    if (all || n->fog != cur.fog || n->fogc != cur.fogc)
        sis_3d_fog(n->fog, n->fogc);
    if (all || n->spec != cur.spec)
        sis_3d_specular(n->spec);
    if (all || n->dither != cur.dither)
        sis_3d_dither(n->dither);
    if (all)
        sis_3d_flat(0);
    cur = *n;
    have_state = 1;
}

/* ---- The combines on the texture environment ----------------------------------------------------------------
 * The environment's colour (TTXBLCMD): 0 the texel, 1 the vertex's, 2 their product, 4 DECAL, (1 - At) Cf + At Ct;
 * its alpha (TTXBLAMD): 0 the texel's, 1 the vertex's, 2 their product (layer: SIS_ENV_RAW). The vertex's colour
 * cf: 'c' the core's whole colour combine at the vertex (the texture's term nothing there), 'f' the combine's factor
 * alone, 'l' its local, 'a' its local's alpha as grey, '0' black. The specular added (spec): 0 none, 'l' the local,
 * 'a' the local's alpha, 'm' (1 - f) x local. The vertex's alpha af: 'a' the core's whole alpha combine, 'f' its
 * factor alone. */
enum { E_T = 0, E_F = 1, E_TF = 2, E_DECAL = 4 };
enum { A_T = 0, A_F = 1, A_TF = 2 };
typedef struct { int cmd, amd; char cf, spec, af; } eplan;

static int fbase(int f) { return f & 7; }
static int finv(int f) { return (f & 8) != 0; }

/* A factor that reads the texel: its alpha (or the other's alpha where the other is the texel), or its colour */
static int ftex_alpha(int f, int tex_other)
{
    return fbase(f) == GR_COMBINE_FACTOR_TEXTURE_ALPHA || (fbase(f) == GR_COMBINE_FACTOR_OTHER_ALPHA && tex_other);
}
static int ftex(int f, int tex_other) { return ftex_alpha(f, tex_other) || fbase(f) == GR_COMBINE_FACTOR_TEXTURE_RGB; }
static int fone(int f) { return f == (GR_COMBINE_FACTOR_ZERO | 8); }
static int fzero(int f) { return f == GR_COMBINE_FACTOR_ZERO; }

/* Whether a combine function takes the other (the texel when it is the other) */
static int uses_other(int func)
{
    return func != GR_COMBINE_FUNCTION_ZERO && func != GR_COMBINE_FUNCTION_LOCAL &&
           func != GR_COMBINE_FUNCTION_LOCAL_ALPHA && func != GR_COMBINE_FUNCTION_SCALE_MINUS_LOCAL_ADD_LOCAL &&
           func != GR_COMBINE_FUNCTION_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA;
}

static void approx(int k, const char *what) { warn_once(k, what); }

static void colour_plan(eplan *p)
{
    const mg_state *s = &mg.st;
    const int func = (int)s->cc_func, f = (int)s->cc_factor, tex_other = s->cc_other == GR_COMBINE_OTHER_TEXTURE;
    const int other_in = tex_other && uses_other(func) && !fzero(f);
    p->cmd = E_F, p->cf = 'c', p->spec = 0;
    if (!other_in && !ftex(f, tex_other))
        return;                         /* (no texel in it: the core's combine at the vertices, exact) */
    if (s->cc_invert)
        approx(2, "an inverted colour combine with the texel: drawn without the inversion");
    if (!other_in) {                    /* (the texel only in a factor scaling the local) */
        approx(3, "a texel factor on the local colour: drawn as the local alone");
        p->cf = 'l';
        return;
    }
    switch (func) {
    case GR_COMBINE_FUNCTION_SCALE_OTHER:                               /* f x T */
    case GR_COMBINE_FUNCTION_SCALE_OTHER_ADD_LOCAL:                     /* f x T + L */
    case GR_COMBINE_FUNCTION_SCALE_OTHER_ADD_LOCAL_ALPHA:               /* f x T + aL */
        if (fone(f))
            p->cmd = E_T;
        else if (!ftex(f, tex_other))
            p->cmd = E_TF, p->cf = 'f';
        else {
            p->cmd = E_T;
            approx(4, "the texel scaled by a texel factor: drawn as the texel");
        }
        if (func == GR_COMBINE_FUNCTION_SCALE_OTHER_ADD_LOCAL)
            p->spec = 'l';
        else if (func == GR_COMBINE_FUNCTION_SCALE_OTHER_ADD_LOCAL_ALPHA)
            p->spec = 'a';
        break;
    case GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL:         /* f x T + (1 - f) x L */
        if (fone(f))
            p->cmd = E_T;
        else if (ftex_alpha(f, tex_other) && !finv(f))
            p->cmd = E_DECAL, p->cf = 'l';                              /* (DECAL: the blend by the texel's alpha) */
        else if (!ftex(f, tex_other))
            p->cmd = E_TF, p->cf = 'f', p->spec = 'm';
        else {
            p->cmd = E_DECAL, p->cf = 'l';
            approx(5, "a blend of the texel and the local by another texel factor: DECAL's, by the texel's alpha");
        }
        break;
    default:            /* (f x (T - L), f x (T - L) + aL: a subtraction the environment hasn't) */
        p->cmd = fone(f) ? E_T : ftex(f, tex_other) ? E_T : E_TF;
        p->cf = p->cmd == E_TF ? 'f' : 'c';
        if (func == GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA)
            p->spec = 'a';
        approx(6, "a combine subtracting the local from the texel: drawn without the subtraction");
        break;
    }
}

static void alpha_plan(eplan *p)
{
    const mg_state *s = &mg.st;
    const int func = (int)s->ac_func, f = (int)s->ac_factor, tex_other = s->ac_other == GR_COMBINE_OTHER_TEXTURE;
    const int other_in = tex_other && uses_other(func) && !fzero(f);
    p->amd = A_F, p->af = 'a';
    if (!other_in && !ftex(f, tex_other))
        return;
    if (s->ac_invert)
        approx(7, "an inverted alpha combine with the texel: drawn without the inversion");
    if (!other_in) {
        approx(8, "a texel factor on the local alpha: drawn as the local alone");
        return;
    }
    if (func == GR_COMBINE_FUNCTION_SCALE_OTHER && fone(f))
        p->amd = A_T;
    else if (func == GR_COMBINE_FUNCTION_SCALE_OTHER && !ftex(f, tex_other))
        p->amd = A_TF, p->af = 'f';
    else if (func == GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL && fone(f))
        p->amd = A_T;
    else {
        p->amd = !fone(f) && !ftex(f, tex_other) ? A_TF : A_T;
        p->af = 'f';
        approx(9, "an alpha combine of the texel's and the vertex's the environment hasn't: their product");
    }
}

/* The plan again while the combines haven't changed */
static const eplan *plan_of(int textured, int black)
{
    static int key[2][2][10], known[2][2];
    static eplan last[2][2];
    const mg_state *s = &mg.st;
    int k[10], i, same = known[textured][black];
    k[0] = (int)s->cc_func, k[1] = (int)s->cc_factor, k[2] = (int)s->cc_local, k[3] = (int)s->cc_other, k[4] = s->cc_invert;
    k[5] = (int)s->ac_func, k[6] = (int)s->ac_factor, k[7] = (int)s->ac_local, k[8] = (int)s->ac_other, k[9] = s->ac_invert;
    for (i = 0; i < 10 && same; i++)
        same = k[i] == key[textured][black][i];
    if (!same) {
        eplan *p = &last[textured][black];
        if (!textured)
            p->cmd = E_F, p->cf = 'c', p->spec = 0, p->amd = A_F, p->af = 'a';
        else {
            colour_plan(p);
            alpha_plan(p);
        }
        if (black)                      /* (fog's MULT2: the colour black, the fog colour blended over it) */
            p->cmd = E_F, p->cf = '0', p->spec = 0;
        for (i = 0; i < 10; i++)
            key[textured][black][i] = k[i];
        known[textured][black] = 1;
    }
    return &last[textured][black];
}

/* ---- Triangles -------------------------------------------------------------------------------------------- */

/* Glide's blend factors as the chip's (GR_BLEND_SRC_COLOR's value is DST_COLOR's as a source, ONE_MINUS_SRC_COLOR's
 * ONE_MINUS_DST_COLOR's). The layer sends DST_ALPHA as ONE, ONE_MINUS_DST_ALPHA and SRC_ALPHA_SATURATE as ZERO: a
 * 565 buffer has no alpha, which the Voodoo without an alpha buffer reads as 1 too. */
static int sfactor(GrAlphaBlendFnc_t f)
{
    switch (f) {
    case GR_BLEND_ZERO: return SIS_BF_ZERO;
    case GR_BLEND_SRC_ALPHA: return SIS_BF_SRC_ALPHA;
    case GR_BLEND_DST_COLOR: return SIS_BF_DST_COLOR;
    case GR_BLEND_DST_ALPHA: return SIS_BF_DST_ALPHA;
    case GR_BLEND_ONE: return SIS_BF_ONE;
    case GR_BLEND_ONE_MINUS_SRC_ALPHA: return SIS_BF_INV_SRC_ALPHA;
    case GR_BLEND_ONE_MINUS_DST_COLOR: return SIS_BF_INV_DST_COLOR;
    case GR_BLEND_ONE_MINUS_DST_ALPHA: return SIS_BF_INV_DST_ALPHA;
    case GR_BLEND_ALPHA_SATURATE: return SIS_BF_SRC_ALPHA_SAT;
    default: return SIS_BF_ONE;
    }
}

static int dfactor(GrAlphaBlendFnc_t f)
{
    switch (f) {
    case GR_BLEND_ZERO: return SIS_BF_ZERO;
    case GR_BLEND_SRC_ALPHA: return SIS_BF_SRC_ALPHA;
    case GR_BLEND_SRC_COLOR: return SIS_BF_SRC_COLOR;
    case GR_BLEND_DST_ALPHA: return SIS_BF_DST_ALPHA;
    case GR_BLEND_ONE: return SIS_BF_ONE;
    case GR_BLEND_ONE_MINUS_SRC_ALPHA: return SIS_BF_INV_SRC_ALPHA;
    case GR_BLEND_ONE_MINUS_SRC_COLOR: return SIS_BF_INV_SRC_COLOR;
    case GR_BLEND_ONE_MINUS_DST_ALPHA: return SIS_BF_INV_DST_ALPHA;
    case GR_BLEND_PREFOG_COLOR:
        warn_once(10, "GR_BLEND_PREFOG_COLOR drawn as the source's colour (the SiS 6326 has none)");
        return SIS_BF_SRC_COLOR;
    default: return SIS_BF_ZERO;
    }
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
    return (unsigned)f < 8 ? (int)f : SIS_Z_ALWAYS;
}

static uint32_t byte_of(float f)
{
    int32_t i = f <= 0.0f ? 0 : f >= 255.0f ? 255 : mga_irint(f);
    return (uint32_t)i;
}

static uint32_t rgb_of(const float c[3]) { return byte_of(c[0]) << 16 | byte_of(c[1]) << 8 | byte_of(c[2]); }

static void tri_one(const GrVertex *a, const GrVertex *b, const GrVertex *c, GrLOD_t lod);

void sis6326_be_tri(const GrVertex *a, const GrVertex *b, const GrVertex *c)
{
    GrVertex poly[16];
    int depth = mg.st.depth_mode != GR_DEPTHBUFFER_DISABLE && mg.has_aux, n, i, fogged, mip;
    int32_t ax, ay, bx, by, cx, cy;
    float gx0, gy0, gx1, gy1;
    if (!mg.open)
        return;
    mg_stats.tri_processed++;
    if (sis_dead) {
        engine_check("draw");
        if (sis_dead)
            return;
    }
    z_restore();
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
            k[m] = rgb_of(rgb);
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
    /* The chip's scissor is the clip window; vertices beyond DOS-GL's guard band (4 NDC units: 1.5 screens either
     * side, which conformance proved) are clipped on the CPU first */
    gx0 = -1.5f * (float)mg.rw, gx1 = 2.5f * (float)mg.rw, gy0 = -1.5f * (float)mg.rh, gy1 = 2.5f * (float)mg.rh;
    if (a->x < gx0 || b->x < gx0 || c->x < gx0 || a->x > gx1 || b->x > gx1 || c->x > gx1 ||
        a->y < gy0 || b->y < gy0 || c->y < gy0 || a->y > gy1 || b->y > gy1 || c->y > gy1) {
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
    sis_vertex v[3];
    tex_level_hw hw;
    tex_variant var;
    gstate ns;
    eplan p;
    int wmode = s->depth_mode == GR_DEPTHBUFFER_WBUFFER || s->depth_mode == GR_DEPTHBUFFER_WBUFFER_COMPARE_TO_BIAS;
    int depth = s->depth_mode != GR_DEPTHBUFFER_DISABLE && mg.has_aux;
    int textured, fog, mult2, chroma, n;
    double st[3][2], ks = 0, kt = 0, ms = 0, mt = 0;
    float q[3], qmax = 0;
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
    p = *plan_of(textured, mult2);
    if (chroma && textured && p.amd == A_F)
        p.amd = A_TF;                   /* (the key's texels' alpha 0 into an alpha that doesn't take the texel's, for
                                           the alpha test that drops them: exact for opaque textures) */
    memset(&ns, 0, sizeof ns);

    /* The texture: the bound level alone (the Voodoo's level for this piece), one filter for the piece */
    ns.textured = textured;
    if (textured) {
        int minified = lod > tmu0.large, linear;
        if (!minified && tmu0.minf != tmu0.magf) {
            mg_lod_planes L;
            mg_lod_setup(&L, a, b, c);
            minified = mg_minified_at(&L, (a->x + b->x + c->x) / 3.0, (a->y + b->y + c->y) / 3.0);
        }
        linear = (minified ? tmu0.minf : tmu0.magf) == GR_TEXTUREFILTER_BILINEAR;
        ns.tex.base = hw.org;
        ns.tex.fmt = hw.hwfmt == HW_TW15 ? SIS_TEX_ARGB1555 : hw.hwfmt == HW_TW12 ? SIS_TEX_ARGB4444 : SIS_TEX_RGB565;
        ns.tex.lw = hw.w_log2, ns.tex.lh = hw.h_log2, ns.tex.levels = 1;
        ns.tex.mag_linear = linear;
        ns.tex.min_filter = linear ? SIS_MIN_LINEAR : SIS_MIN_NEAREST;
        ns.tex.wrap_u = tmu0.clamp_s == GR_TEXTURECLAMP_CLAMP ? SIS_WRAP_CLAMP : SIS_WRAP_REPEAT;
        ns.tex.wrap_v = tmu0.clamp_t == GR_TEXTURECLAMP_CLAMP ? SIS_WRAP_CLAMP : SIS_WRAP_REPEAT;
        ns.tex.env = SIS_ENV_RAW(p.cmd, p.amd);
        ns.tex.persp = 1;
        if (tmu0.combine_set) {
            ks = (double)hw.logical_maxdim / (256.0 * (double)(1 << hw.w_log2));
            kt = (double)hw.logical_maxdim / (256.0 * (double)(1 << hw.h_log2));
        }
        if (tmu0.combine_set && (tmu0.rgb_func != GR_COMBINE_FUNCTION_LOCAL || tmu0.alpha_func != GR_COMBINE_FUNCTION_LOCAL ||
                                 tmu0.rgb_invert || tmu0.alpha_invert))
            warn_once(11, "a texture combine other than the texel: drawn as the texel");
    }

    /* Blending, the tests, fog */
    if (!s->color_mask_rgb)
        ns.rop = SIS_ROP_NOP;           /* (no colour written; depth as asked) */
    else {
        ns.rop = SIS_ROP_COPY;
        if (!(s->blend_src == GR_BLEND_ONE && s->blend_dst == GR_BLEND_ZERO))
            ns.blend = 1, ns.bsrc = sfactor(s->blend_src), ns.bdst = dfactor(s->blend_dst);
    }
    ns.ztest = depth;
    ns.zfunc = depth ? cmp_of(s->depth_func, wmode) : SIS_Z_ALWAYS;
    ns.zwrite = depth && s->depth_mask;
    if (s->alpha_test_func != GR_CMP_ALWAYS)
        ns.atest = 1, ns.afunc = cmp_of(s->alpha_test_func, 0), ns.aref = (int)s->alpha_test_ref & 255;
    else if (chroma && textured)
        ns.atest = 1, ns.afunc = SIS_Z_GREATER, ns.aref = 0;                /* (keyed texels away: alpha above 0) */
    ns.fog = fog;
    ns.fogc = (s->fog_mode & GR_FOG_ADD2) ? 0u : (mg_color_to_argb(s->fog_color) & 0xFFFFFFu);
    ns.spec = p.spec != 0;
    ns.dither = s->dither != GR_DITHER_DISABLE;
    apply(&ns);

    /* The vertices */
    for (n = 0; n < 3; n++) {
        const GrVertex *gv = g[n];
        int32_t sx = mg_snap16(gv->x), sy = mg_snap16(gv->y);
        float rgb[3], sp[3], al;
        double z;
        if (s->origin == GR_ORIGIN_LOWER_LEFT)
            sy = mg.height * 16 - sy;
        v[n].x = (float)sx * (1.0f / 16.0f) + bias_x;
        v[n].y = (float)sy * (1.0f / 16.0f) + bias_y;
        if (wmode) {                    /* (1/w as the TNT2's, halved upward: see halve) */
            z = -mga_floor(-mg_wdepth_from_oow(gv->oow, 16) * 0.5);
            v[n].z = (float)((z > 32767.0 ? 32767.0 : z) * (1.0 / 32768.0));
        } else {
            z = gv->ooz + s->depth_bias;
            if (z < 0) z = 0;
            if (z > 65535.0) z = 65535.0;
            /* (the integer the Voodoo keeps, floor(z + 0.5) as the TNT2 and Savage4 back ends store it, halved: the
             * chip's Z16 is floor(z x 32768), 15 bits) */
            v[n].z = (float)((double)mga_ifloor(z + 0.5) * (1.0 / 65536.0));
        }
        switch (p.cf) {
        case 'f': mg_cc_vertex(gv, 1, rgb); break;
        case 'l': mg_cc_local_vertex(gv, 0, rgb); break;
        case 'a': mg_cc_local_vertex(gv, 1, rgb); break;
        case '0': rgb[0] = rgb[1] = rgb[2] = 0; break;
        default: mg_cc_vertex(gv, 0, rgb); break;
        }
        sp[0] = sp[1] = sp[2] = 0;
        if (p.spec == 'l' || p.spec == 'm')
            mg_cc_local_vertex(gv, 0, sp);
        else if (p.spec == 'a')
            mg_cc_local_vertex(gv, 1, sp);
        if (p.spec == 'm') {            /* ((1 - f) x local: f the factor at the vertex) */
            float f3[3];
            int k;
            mg_cc_vertex(gv, 1, f3);
            for (k = 0; k < 3; k++)
                sp[k] *= 1.0f - (f3[k] < 0 ? 0 : f3[k] > 255.0f ? 1.0f : f3[k] / 255.0f);
        }
        al = p.af == 'f' ? mg_ac_vertex(gv, 1) : mg_ac_vertex(gv, 0);
        v[n].argb = byte_of(al) << 24 | rgb_of(rgb);
        v[n].fs = (fog ? byte_of((float)(255.0 - mg_fog_vertex(gv))) : 255u) << 24 | rgb_of(sp);
        q[n] = (s->stw_hint & GR_STWHINT_W_DIFF_TMU0) ? gv->tmuvtx[0].oow : gv->oow;
        if (!(q[n] > 0))
            q[n] = 1e-6f;
        if (q[n] > qmax)
            qmax = q[n];
        if (textured)
            mg_st_of(gv, &st[n][0], &st[n][1]);
    }
    if (textured && (bias_x != 0 || bias_y != 0)) {
        /* (the shift beyond the layer's half pixel moves the chip's samples along the texture too: s/w, t/w and 1/w
         * taken back by it along their gradients, so each pixel takes the texel the Voodoo takes at its centre) */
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
            const double sx = GX(S), sy = GY(S), tx = GX(T), ty = GY(T), qx = GX(Q), qy = GY(Q);
#undef GX
#undef GY
            qmax = 0;
            for (n = 0; n < 3; n++) {
                const double q2 = Q[n] + qx * dx + qy * dy;
                if (q2 > 0) {
                    st[n][0] = (S[n] + sx * dx + sy * dy) / q2;
                    st[n][1] = (T[n] + tx * dx + ty * dy) / q2;
                    q[n] = (float)q2;
                }
                if (q[n] > qmax)
                    qmax = q[n];
            }
        }
    }
    for (n = 0; n < 3; n++) {
        v[n].w = textured ? q[n] / qmax : 1.0f;     /* (the chip's 1/w at most 1: the divide unchanged by the scale) */
        v[n].u = v[n].v = 0;
    }
    if (textured) {
        /* (wrapping axes by whole periods so the smallest coordinate is in [0, 1): a float's interpolation loses
         * huge coordinates' fractions) */
        for (n = 0; n < 3; n++)
            st[n][0] *= ks, st[n][1] *= kt;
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
        for (n = 0; n < 3; n++)
            v[n].u = (float)(st[n][0] - ms), v[n].v = (float)(st[n][1] - mt);
    }
    if (sis_tri(&v[0], &v[1], &v[2]) < 0) {
        engine_check("draw");
        return;
    }
    mg_stats.tris++;
    mg_stats.tri_drawn++;
}

/* A level the texture manager converted (565, 1555 or 4444, hw_w x hw_h, rows hw_w apart) into place: the chip's
 * rows at their pitch (the layer waits for the engine first and has the texture cache cleared) */
static void tex_write(uint32_t org, const uint16_t *texels, int hw_w, int hw_h)
{
    sis_texture t;
    memset(&t, 0, sizeof t);
    while ((1 << t.lw) < hw_w)
        t.lw++;
    while ((1 << t.lh) < hw_h)
        t.lh++;
    t.base = org, t.fmt = SIS_TEX_RGB565, t.levels = 1;      /* (two bytes a texel whatever the format) */
    z_restore();
    if (sis_tex_load(&t, 0, texels) != 0)
        warn_once(12, "a texture level outside video memory: not written");
}

const mg_backend mg_sis6326_backend = {
    "sis6326", probe, win_open, win_close, fault, exit_restore, sync, busy, in_vblank, vcount, set_ramp, validate,
    clear, swap, present_front, sis6326_be_tri, tex_write, 64, 0, 0, 1, 0, lfb_access, lfb_done
};
