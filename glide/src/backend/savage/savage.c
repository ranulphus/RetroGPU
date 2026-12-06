/* savage.c - the S3 Savage4's Glide back end (the Savage4 plan's S4-6, RetroGPU's docs/savage.md): Glide 2 through the
 * Savage4 device (hal/src/rg/savage.c: the mode, two linear screens, a tiled back buffer and a tiled depth buffer) and
 * its layer (hal/src/savage: the BCI, 2D, the 3D engine's state and DRAW_PRIM, tiled textures).
 *
 * - The buffers: the 3D engine draws only into tiled buffers (S4-3), so each of Glide's two colour buffers is a
 *   tiled buffer (the device's back, and one more from the heap) with a linear screen beside it that the display
 *   shows (mg.buf_off: the BIOS's mode at the Voodoo's 2048-byte pitch, which the device sets). A swap blits the
 *   tiled back into its screen and shows that. The depth buffer is tiled; a linear copy of it (mg.aux_off) serves the
 *   LFB. A lock gets a pointer straight into a linear copy where the core can give one (565 or ZA16, upper-left
 *   origin, no pixel pipeline), else the core's shadow; either way the core asks this back end to bring a buffer's
 *   linear copy up to date first (lfb_access, an engine blit) and to take writes back into the tiled one after
 *   (lfb_done). (S4-6 sent every lock through the shadow: a read lock read the whole buffer out of VRAM, 6.7 MB/s on
 *   this card, 210 ms; Screamer Rally does one a frame.) Drawing into the front buffer is blitted to the screen at
 *   each sync.
 * - Triangles: Glide's snapped window coordinates as the chip's vertices, half a pixel up and left (the chip
 *   samples at whole pixels, the Voodoo at their centres; bias_x, bias_y); depth as the Matrox and TNT2 back ends keep it (Z: ooz;
 *   W: a linear 1/w, compares reversed) in Z16; the Voodoo's level per triangle (one level bound, triangles split
 *   where the level or table fog changes: share.c); fog per vertex in the specular's fog byte.
 * - The combines on the chip's two stages (docs/savage.md, SCOMB): a stage is arg1 x (arg2, an alpha, 1 or unit 0's
 *   texel) plus or minus arg2, or a lerp of the two by an alpha; the same texture level is bound to both units, so
 *   either stage reads the texel. What can't be expressed is drawn as the nearest form and said once.
 * - Chroma key by the keyed texture variants (alpha 0) and the alpha test: the chip's colour key does nothing
 *   (SBLEND). No gamma ramp yet. */
#include "glide/mg.h"
#include "backend/backend.h"
#include "backend/share.h"
#include "combine/eval.h"
#include "tex/texmgr.h"
#include "tex/texconv.h"
#include "rg/device.h"
#include "rg/savage_dev.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "dll/config.h"
#include "mga/sys.h"
#include "mga/fp.h"
#include <string.h>

static int warned[24];

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        mg_log(MG_LOG_WARN, "savage: %s", what);
    }
}

static void log_line(const char *line) { mg_line("%s", line); }

/* ---- The card --------------------------------------------------------------------------------------------- */

static unsigned sync_timeouts;
static unsigned long vs_waits, vs_fails;
static uint32_t tiled[2];               /* the tiled colour buffers beside mg.buf_off[0] and [1] */
static uint32_t tile_pitch;             /* their rows' bytes */
static int front_drawn;                 /* drawing went into the front buffer's tiled copy since its last blit */
/* The vertices' shift: the Voodoo samples at pixel centres (x + 0.5, y + 0.5), the Savage4 at whole pixels (S4-3),
 * so half a pixel up and left; x a further 3/64 left made conformance t04's fill rule exact on bench E (2026-12-05:
 * -32/64 left 198 pixels of its edges different, -33 132, -34 64, -35 none, -36 58; y -31 to -33 worse than -32).
 * MGL_SAVAGE_BIAS=x,y in 64ths tries others. */
static float bias_x = -35.0f / 64.0f, bias_y = -0.5f;

static void sync_said(const char *where)
{
    if (savage_sync(500000) != 0 && ++sync_timeouts <= 8)
        mg_line("MGL-W savage sync timed out (%s, frame %u)", where, mg.frame);
}

static int probe(void)
{
    static int said;
    rg_info i;
    rg_set_format(mg_vsnprintf);
    rg_set_log(log_line);
    if (rg_savage_device.probe() != 0)
        return -1;
    if (!said) {
        said = 1;
        rg_savage_device.info(&i);
        mg_line("MGL-CARD %s id=%04x rev=%02x family=savage emulated=0 fb=%08lx mmio=%08lx", i.chip_name,
                i.device_id, i.revision, (unsigned long)i.fb_phys, (unsigned long)i.mmio_phys);
    }
    return 0;
}

static int index_of(GrBuffer_t b) { return b == GR_BUFFER_FRONTBUFFER ? mg.front : mg.back; }

/* A tiled buffer (colour, or the depth buffer) blitted to its linear copy (to_linear), or back */
static void blit(GrBuffer_t b, int to_linear)
{
    uint32_t t, l;
    int pitch = mg.pitch_px * 2;
    if (b == GR_BUFFER_AUXBUFFER) {
        if (!mg.has_aux)
            return;
        t = rg_savage.z_off, l = mg.aux_off;
    } else
        t = tiled[index_of(b)], l = mg.buf_off[index_of(b)];
    savage_3d_wait_engines();
    if (to_linear) {
        savage_set_target(l, pitch, 16);
        savage_copy_from_tiled(t, (int)tile_pitch, 0, 0, 0, 0, mg.rw, mg.rh);
    } else {
        savage_set_target_tiled(t, (int)tile_pitch, 16, 1);
        savage_copy_from(l, pitch, 0, 0, 0, 0, mg.rw, mg.rh);
    }
    savage_3d_wait_engines();
}

static void fill_tiled(uint32_t off, int x, int y, int w, int h, uint32_t v)
{
    if (w <= 0 || h <= 0)
        return;
    savage_set_target_tiled(off, (int)tile_pitch, 16, 1);
    savage_set_clip(0, 0, mg.rw, mg.rh);
    savage_fill(x, y, w, h, v);
}

static FxBool win_open(int w, int h, GrColorFormat_t color_format, GrOriginLocation_t origin_location,
                       int nColBuffers, int nAuxBuffers)
{
    rg_open o;
    rg_opened op;
    uint32_t tb, at;
    memset(&o, 0, sizeof o);
    o.width = w, o.height = h, o.color_bits = 16, o.depth_bits = nAuxBuffers > 0 ? 16 : 0, o.double_buffer = 1;
    o.pitch_px = w <= 1024 ? 1024 : 0;          /* (the Voodoo's LFB stride: locks without the shadow) */
    if (rg_savage_device.open(&o, &op) != 0) {
        mg_log(MG_LOG_ERROR, "savage: %dx%d: %s", w, h, rg_error());
        rg_savage_device.close();
        return FXFALSE;
    }
    mg_vram = savage.fb;
    savage_bci_dma_kick((uint32_t)(mg_config.savage_kick > 0 ? mg_config.savage_kick : 0));
    /* (the BCI window unless savage_dma=1: Glide's replays measured no faster by DMA, GTA 2% slower, docs/savage.md
     * S4-7, its engine waits before each LFB access longer) */
    if (!mg_config.savage_dma && savage_bci_dma_on())
        savage_bci_dma(0);
    mg_line("MGL-SAVAGE commands %s", savage_bci_dma_on() ? "by DMA from DOS memory" : "through the BCI window");
    {
        const char *e = mg_getenv("MGL_SAVAGE_BIAS");
        if (e && *e) {
            int bx = 0, by = 0, neg = 0;
            const char *q = e;
            if (*q == '-') neg = 1, q++;
            while (*q >= '0' && *q <= '9') bx = bx * 10 + (*q++ - '0');
            if (neg) bx = -bx;
            if (*q == ',') {
                q++, neg = 0;
                if (*q == '-') neg = 1, q++;
                while (*q >= '0' && *q <= '9') by = by * 10 + (*q++ - '0');
                if (neg) by = -by;
            }
            bias_x = (float)bx / 64.0f, bias_y = (float)by / 64.0f;
        }
    }
    mg.bpp = 16;
    mg.scaled = 0, mg.sx = mg.sy = 1.0;
    mg.present_scaled = 0;
    mg.width = w, mg.height = h, mg.rw = w, mg.rh = h;
    mg.pitch_px = op.pitch_px;
    mg.lfb_shadow = op.pitch_px != 1024;        /* (the shadow for every lock only without the 2048-byte pitch) */
    if (nColBuffers > 2)
        warn_once(0, "triple buffering drawn as double");
    mg.nbuffers = 2;
    mg.has_aux = nAuxBuffers > 0 && op.depth_bits > 0;
    mg.zbits = 16;
    mg.color_format = color_format;
    mg.st.origin = origin_location == GR_ORIGIN_LOWER_LEFT ? GR_ORIGIN_LOWER_LEFT : GR_ORIGIN_UPPER_LEFT;
    mg.buf_off[0] = rg_savage.screen_off[0];
    mg.buf_off[1] = rg_savage.screen_off[1];
    tile_pitch = (uint32_t)rg_savage.tile_pitch_bytes;
    /* (the second tiled colour buffer and the depth buffer's linear copy from the heap's start) */
    tb = tile_pitch * (uint32_t)((h + 15) & ~15);
    tiled[1] = rg_savage.back_off;
    tiled[0] = (op.mem_start + 4095u) & ~4095u;
    at = (tiled[0] + tb + 4095u) & ~4095u;
    mg.aux_off = mg.has_aux ? at : 0;
    mg.heap_off = (at + (mg.has_aux ? (uint32_t)mg.pitch_px * 2u * (uint32_t)h : 0u) + 4095u) & ~4095u;
    mg.heap_end = op.mem_end;
    if (mg.heap_off + 512u * 1024u > mg.heap_end) {
        mg_log(MG_LOG_ERROR, "savage: %dx%d: no room for the second tiled buffer and textures", w, h);
        rg_savage_device.close();
        return FXFALSE;
    }
    tex_heap_init(mg.heap_off, mg.heap_end);
    tex_reset();
    savage_3d_init(tiled[1], w, h, 16, mg.has_aux ? rg_savage.z_off : 0, mg.has_aux ? 16 : 0);
    mg.front = 0, mg.back = 1;
    mg.render_buffer = GR_BUFFER_BACKBUFFER;
    mg.open = 1;
    mg.dirty = ~0u;
    mg.st.clip_x0 = 0; mg.st.clip_y0 = 0; mg.st.clip_x1 = w; mg.st.clip_y1 = h;
    mg_validate();
    fill_tiled(tiled[0], 0, 0, w, h, 0);
    if (mg.has_aux)                                     /* (as the Matrox cards: depth 0) */
        fill_tiled(rg_savage.z_off, 0, 0, w, h, 0);
    mg.dirty = ~0u;
    front_drawn = 0;
    sync_said("open");
    savage_set_start(mg.buf_off[mg.front]);
    mg_gamma_apply();
    mg.fogcol_valid = 0;
    mg_hooks_install();
    mg_line("MGL-WINOPEN %dx%d mode=savage bpp=16 pitch=%d buffers=%d aux=%d z16 vram=%lu heap=%lu", w, h,
            mg.pitch_px, mg.nbuffers, mg.has_aux, (unsigned long)op.vram_bytes,
            (unsigned long)(mg.heap_end - mg.heap_off));
    return FXTRUE;
}

static void win_close(void)
{
    sync_said("close");
    rg_savage_device.close();
    mg.open = 0;
    sys_unhook_faults();
    sys_unhook_exit();
    mg_line("MGL-WINCLOSE frames=%u sync_timeouts=%u vsync_waits=%lu failed=%lu", mg.frame, sync_timeouts, vs_waits,
            vs_fails);
}

static void fault(void) { rg_savage_device.close(); }
static void exit_restore(void) { savage_sync(500000); rg_savage_device.close(); }

/* Everything queued drawn; drawing into the front buffer then blitted to the screen */
static void sync(void)
{
    sync_said("sync");
    if (front_drawn) {
        front_drawn = 0;
        blit(GR_BUFFER_FRONTBUFFER, 1);
        sync_said("front");
    }
}

static int busy(void) { return !savage_idle(); }
static int in_vblank(void) { return (sys_inb(0x3DA) & 0x08) != 0; }
static unsigned vcount(void) { return 0; }

static void set_ramp(const uint8_t ramp[256])
{
    int i;
    for (i = 0; i < 256; i++)
        if (ramp[i] != i) {
            warn_once(1, "no gamma ramp on the Savage4 yet: drawn without");
            return;
        }
}

/* The LFB's buffer brought up to date before the core reads or writes its linear copy (the depth buffer's too where a
 * colour lock writes depth), and the writes taken back */
static void lfb_access(GrBuffer_t b, int flags)
{
    sync_said("lfb");
    if (b == GR_BUFFER_FRONTBUFFER)
        front_drawn = 0;
    blit(b, 1);
    if (flags & MG_LFB_DEPTH)
        blit(GR_BUFFER_AUXBUFFER, 1);
    sync_said("lfb");
}

static void lfb_done(GrBuffer_t b, int flags)
{
    blit(b, 0);
    if (flags & MG_LFB_DEPTH)
        blit(GR_BUFFER_AUXBUFFER, 0);
}

/* ---- State ------------------------------------------------------------------------------------------------ */

static void validate(void)
{
    if (mg.dirty & MG_DIRTY_TARGET) {
        const uint32_t off = tiled[index_of(mg.render_buffer)];
        SAVAGE_3D(SAVAGE_R_DESTCTRL) = (SAVAGE_3D(SAVAGE_R_DESTCTRL) & ~(0x3FFFu << 8)) | (off >> 11) << 8;
    }
    if (mg.dirty & (MG_DIRTY_TARGET | MG_DIRTY_CLIP)) {
        int y0 = mg.st.clip_y0, y1 = mg.st.clip_y1, x0 = mg.st.clip_x0, x1 = mg.st.clip_x1;
        if (mg.st.origin == GR_ORIGIN_LOWER_LEFT) {
            y0 = mg.height - mg.st.clip_y1;
            y1 = mg.height - mg.st.clip_y0;
        }
        if (x1 <= x0 || y1 <= y0)
            x0 = y0 = 2047, x1 = y1 = 2047;     /* (nothing: a pixel off the screen) */
        else
            x1--, y1--;                         /* (the scissor's bottom right inclusive) */
        SAVAGE_3D(SAVAGE_R_DRAWCTRL0) = (SAVAGE_3D(SAVAGE_R_DRAWCTRL0) & 0xFF000000u) | (uint32_t)x0 | 1u << 11 |
                                        (uint32_t)y0 << 12;
        SAVAGE_3D(SAVAGE_R_DRAWCTRL1) = (SAVAGE_3D(SAVAGE_R_DRAWCTRL1) & 0xFF000800u) | (uint32_t)x1 |
                                        (uint32_t)y1 << 12;
    }
    mg.dirty = 0;
}

static void clear(int x0, int y0, int x1, int y1, GrColor_t color, FxU16 depth)
{
    savage_3d_wait_engines();
    if (mg.st.color_mask_rgb) {
        fill_tiled(tiled[index_of(mg.render_buffer)], x0, y0, x1 - x0, y1 - y0, mg_argb_to_565(mg_color_to_argb(color)));
        if (mg.render_buffer == GR_BUFFER_FRONTBUFFER)
            front_drawn = 1;
    }
    if (mg.has_aux && mg.st.depth_mask && mg.st.depth_mode != GR_DEPTHBUFFER_DISABLE)
        fill_tiled(rg_savage.z_off, x0, y0, x1 - x0, y1 - y0, mg_depth_clear_value(depth));
    savage_3d_wait_engines();
}

/* The tiled back into its screen, the engine idle, the start written, then the retrace (the device's order) */
static void swap(int swap_interval)
{
    int i;
    sync_said("swap");
    blit(GR_BUFFER_BACKBUFFER, 1);
    sync_said("swap blit");
    savage_set_start(mg.buf_off[mg.back]);
    PROF_BACK(PROF_G_VSYNC);
    for (i = 0; i < swap_interval; i++) {
        if (savage_vsync_wait(50000) != 0)
            vs_fails++;
        vs_waits++;
    }
    PROF_BACK(PROF_G_SWAP);
}

static void present_front(void) { }             /* (no scaled fits) */

/* ---- The Voodoo's combines on the chip's two stages -------------------------------------------------------
 * An operand: a source (nothing, one, the texel, the iterated colour and alpha, the constant, the stage before), as
 * its colour or its alpha, or the complement of either. */
enum { Z_ = 0, ONE_, T_, D_, K_, P_ };
typedef struct { uint8_t src, alpha, inv; } so;
static const so S_Z = { Z_, 0, 0 }, S_1 = { ONE_, 0, 0 }, S_P = { P_, 0, 0 };
static so sa(so o) { o.alpha = 1; return o; }
static so sinv(so o)
{
    if (o.src == Z_) o.src = ONE_;
    else if (o.src == ONE_) o.src = Z_;
    else o.inv ^= 1;
    return o;
}

/* (the combiner's fields: docs/savage.md's table) */
#define TB_A1(s)      ((uint32_t)(s))
#define TB_A2(s)      ((uint32_t)(s) << 2)
#define TB_INVALPHA   (1u << 5)
#define TB_INVA2      (1u << 6)
#define TB_MOD1_ZERO  (1u << 8)
#define TB_MOD2(m)    ((uint32_t)(m) << 9)
#define TB_ADD_A2     (1u << 11)
#define TB_BLEND      (1u << 13)
#define TB_SUB        (1u << 14)
#define TB_AA1(s)     ((uint32_t)(s) << 16)
#define TB_AA2(s)     ((uint32_t)(s) << 18)
#define TB_AMOD1_ZERO (1u << 21)
#define TB_AMOD2(m)   ((uint32_t)(m) << 22)
#define TB_AADD_A2    (1u << 24)
#define TB_ABLEND     (1u << 25)
#define TB_ASUB       (1u << 26)
#define TC_CBLENDSEL(s) ((uint32_t)(s) << 22)
#define TC_A1COPY     (1u << 24)
#define TC_A2COPY     (1u << 25)
#define TC_A1INV      (1u << 26)
#define TC_ABLENDSEL(s) ((uint32_t)(s) << 28)
#define TC_AA1INV     (1u << 30)
#define TC_AA2INV     (1u << 31)

typedef struct { uint32_t tb, tc; } stage;

static int code1(so o) { return o.src == T_ ? 0 : o.src == D_ ? 1 : o.src == K_ ? 2 : 3; }
static int code2(so o) { return o.src == T_ ? 4 : o.src == D_ ? 1 : o.src == K_ ? 2 : 0; }
static int sel(so o) { return o.src == T_ ? 0 : o.src == D_ ? 1 : o.src == K_ ? 2 : 3; }
static int real(so o) { return o.src != Z_ && o.src != ONE_; }
static int same(so a, so b) { return a.src == b.src && a.alpha == b.alpha && a.inv == b.inv; }

static void arg1(stage *s, int col, so o)
{
    if (col) {
        s->tb |= TB_A1(code1(o));
        s->tc |= (o.alpha ? TC_A1COPY : 0u) | (o.inv ? TC_A1INV : 0u);
    } else {
        s->tb |= TB_AA1(code1(o));
        s->tc |= o.inv ? TC_AA1INV : 0u;
    }
}

static void arg2(stage *s, int col, so o)
{
    if (col) {
        s->tb |= TB_A2(code2(o)) | (o.inv ? TB_INVA2 : 0u);
        s->tc |= o.alpha ? TC_A2COPY : 0u;
    } else {
        s->tb |= TB_AA2(code2(o));
        s->tc |= o.inv ? TC_AA2INV : 0u;
    }
}

static int approx_said;
static void approx(const char *what)
{
    if (!approx_said) {
        approx_said = 1;
        mg_log(MG_LOG_WARN, "savage: combine approximated (%s)", what);
    }
}

/* R = x * f (+ y, or - y with sub; y: nothing when its source is Z_) in one stage; 0 when it can't be exact (drawn
 * as the nearest) */
static int mul(stage *s, int col, so x, so f, so y, int sub)
{
    int ok = 1;
    const int add = real(y);
    if (!real(x) || f.src == Z_) {             /* (the product nothing: y alone, or nothing) */
        s->tb |= col ? TB_MOD1_ZERO : TB_AMOD1_ZERO;
        if (x.src == ONE_ && f.src == ONE_)
            ok = 0;                             /* (one: not a source) */
    } else {
        arg1(s, col, x);
        if (f.src == ONE_)
            s->tb |= col ? TB_MOD2(2) : TB_AMOD2(2);
        else if ((f.alpha || !col) && !f.inv) {                 /* (an alpha: the stage's alpha select) */
            s->tb |= col ? TB_MOD2(1) : TB_AMOD2(1);
            s->tc |= col ? TC_CBLENDSEL(sel(f)) : TC_ABLENDSEL(sel(f));
        } else if (col && f.alpha && f.inv) {
            s->tb |= TB_MOD2(1) | TB_INVALPHA;
            s->tc |= TC_CBLENDSEL(sel(f));
        } else if (!add || same(f, y)) {        /* (the factor as arg2: the add, if any, is the same operand; mod2 3
                                                 * isn't used: its multiplier varied with state, SCOMB sweep 7) */
            s->tb |= col ? TB_MOD2(0) : TB_AMOD2(0);
            arg2(s, col, f);
        } else {
            ok = 0;                             /* (a factor and an add both arg2: the factor dropped) */
            s->tb |= col ? TB_MOD2(2) : TB_AMOD2(2);
        }
    }
    if (add) {
        if (!(s->tb & (col ? TB_A2(7) : TB_AA2(7))) || same(f, y))
            arg2(s, col, y);
        s->tb |= col ? TB_ADD_A2 : TB_AADD_A2;
        if (sub)
            s->tb |= col ? TB_SUB : TB_ASUB;
    }
    return ok;
}

/* R = x * f +/- y in st[0], or, where one stage can't hold it (the factor and the added term both wanting arg2), in
 * two: x * f, then the stage before +/- y. How many stages; *ok 0 when even that isn't exact. */
static int mul2(stage *st, int col, so x, so f, so y, int sub, int *ok)
{
    stage t;
    memset(&t, 0, sizeof t);
    if (mul(&t, col, x, f, y, sub)) {
        st[0].tb |= t.tb, st[0].tc |= t.tc;
        return 1;
    }
    *ok &= mul(&st[0], col, x, f, S_Z, 0) & mul(&st[1], col, S_P, S_1, y, sub);
    return 2;
}

/* R = x f + y (1 - f) by the stage's lerp, f an alpha (or an alpha combine's operand); 0 when f is a colour */
static int lerp(stage *s, int col, so x, so y, so f)
{
    if (f.src == ONE_)
        return mul(s, col, x, S_1, S_Z, 0);
    if (f.src == Z_)
        return mul(s, col, y, S_1, S_Z, 0);
    if (f.inv && !col) {                        /* (the alpha's has no inverted select: the two swapped) */
        so t = x;
        x = y, y = t, f.inv = 0;
    }
    arg1(s, col, x);
    arg2(s, col, y);
    s->tb |= col ? TB_BLEND | TB_ADD_A2 | (f.inv ? TB_INVALPHA : 0u) : TB_ABLEND | TB_AADD_A2;
    s->tc |= col ? TC_CBLENDSEL(sel(f)) : TC_ABLENDSEL(sel(f));
    return !col || f.alpha;
}

/* One of Glide's combines (the colour's, or the alpha's) as up to two stages: how many */
static int plan(int col, int func, int invert, so L, so O, so aL, so f, stage *st)
{
    int n = 1, ok = 1;
    memset(st, 0, 3 * sizeof *st);
    switch (func) {
    case GR_COMBINE_FUNCTION_ZERO:
        ok = mul(&st[0], col, S_Z, S_Z, S_Z, 0);
        break;
    case GR_COMBINE_FUNCTION_LOCAL:
        ok = mul(&st[0], col, L, S_1, S_Z, 0);
        break;
    case GR_COMBINE_FUNCTION_LOCAL_ALPHA:
        ok = mul(&st[0], col, sa(aL), S_1, S_Z, 0);
        break;
    case GR_COMBINE_FUNCTION_SCALE_OTHER:                               /* f x other */
        ok = mul(&st[0], col, O, f, S_Z, 0);
        break;
    case GR_COMBINE_FUNCTION_SCALE_OTHER_ADD_LOCAL:                     /* f x other + local */
        n = mul2(st, col, O, f, L, 0, &ok);
        break;
    case GR_COMBINE_FUNCTION_SCALE_OTHER_ADD_LOCAL_ALPHA:
        n = mul2(st, col, O, f, sa(aL), 0, &ok);
        break;
    case GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL:                   /* f x (other - local), nothing below 0 */
        ok = mul(&st[0], col, O, S_1, L, 1) & mul(&st[1], col, S_P, f, S_Z, 0);
        n = 2;
        break;
    case GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL:         /* f x other + (1 - f) x local */
        ok = lerp(&st[0], col, O, L, f);
        break;
    case GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA:   /* f x (other - local) + local's alpha */
        ok = mul(&st[0], col, O, S_1, L, 1) & mul(&st[1], col, S_P, f, sa(aL), 0);
        n = 2;
        break;
    case GR_COMBINE_FUNCTION_SCALE_MINUS_LOCAL_ADD_LOCAL:               /* (1 - f) x local */
        ok = mul(&st[0], col, L, sinv(f), S_Z, 0);
        break;
    case GR_COMBINE_FUNCTION_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA:         /* local's alpha - f x local */
        ok = mul(&st[0], col, L, f, S_Z, 0) & mul(&st[1], col, sa(aL), S_1, S_P, 1);
        n = 2;
        break;
    default:
        ok = mul(&st[0], col, O, f, S_Z, 0);
        warn_once(4, "an unknown combine function: drawn as f x other");
        break;
    }
    if (invert) {
        if (n < 2)
            ok &= mul(&st[n++], col, sinv(S_P), S_1, S_Z, 0);
        else
            ok = 0;
    }
    if (!ok)
        approx(col ? "the colour combine" : "the alpha combine");
    return n;
}

/* The stages for the state: n (1 or 2), each a colour and an alpha part. cpu: no texture, the combines worked out
 * at the vertices and passed through. */
typedef struct { int n, cpu; stage s[2]; } splan;

static splan plan_work(int textured, int chroma, int black)
{
    const mg_state *s = &mg.st;
    splan p;
    stage c[3], a[3];
    int nc, na, i;
    memset(&p, 0, sizeof p);
    if (!textured) {
        p.n = 1, p.cpu = 1;
        if (black)
            mul(&p.s[0], 1, S_Z, S_Z, S_Z, 0);
        else {
            so d = { D_, 0, 0 };
            mul(&p.s[0], 1, d, S_1, S_Z, 0);
        }
        {
            so d = { D_, 0, 0 };
            mul(&p.s[0], 0, d, S_1, S_Z, 0);
        }
        return p;
    }
    {
        so D = { D_, 0, 0 }, K = { K_, 0, 0 }, T = { T_, 0, 0 };
        so cl = s->cc_local == GR_COMBINE_LOCAL_CONSTANT ? K : D;
        so co = s->cc_other == GR_COMBINE_OTHER_TEXTURE ? T : s->cc_other == GR_COMBINE_OTHER_CONSTANT ? K : D;
        so al = s->ac_local == GR_COMBINE_LOCAL_CONSTANT ? K : D;
        so ao = s->ac_other == GR_COMBINE_OTHER_TEXTURE ? T : s->ac_other == GR_COMBINE_OTHER_CONSTANT ? K : D;
        so f, af;
        if (s->ac_local == GR_COMBINE_LOCAL_DEPTH)
            warn_once(5, "the depth as the alpha combine's local: the iterated alpha used");
        switch (s->cc_factor & 7) {
        case GR_COMBINE_FACTOR_LOCAL: f = cl; break;
        case GR_COMBINE_FACTOR_OTHER_ALPHA: f = sa(ao); break;
        case GR_COMBINE_FACTOR_LOCAL_ALPHA: f = sa(al); break;
        case GR_COMBINE_FACTOR_TEXTURE_ALPHA: f = sa(T); break;
        case GR_COMBINE_FACTOR_TEXTURE_RGB: f = T; break;
        default: f = S_Z; break;
        }
        if (s->cc_factor & 8)
            f = sinv(f);
        switch (s->ac_factor & 7) {
        case GR_COMBINE_FACTOR_LOCAL: case GR_COMBINE_FACTOR_LOCAL_ALPHA: af = al; break;
        case GR_COMBINE_FACTOR_OTHER_ALPHA: af = ao; break;
        case GR_COMBINE_FACTOR_TEXTURE_ALPHA: case GR_COMBINE_FACTOR_TEXTURE_RGB: af = T; break;
        default: af = S_Z; break;
        }
        if (s->ac_factor & 8)
            af = sinv(af);
        nc = plan(1, s->cc_func, s->cc_invert, cl, co, al, f, c);
        na = plan(0, s->ac_func, s->ac_invert, al, ao, al, af, a);
        if (black) {                    /* (fog's MULT2: the colour black, the fog colour blended over it) */
            memset(c, 0, sizeof c);
            nc = 1;
            mul(&c[0], 1, S_Z, S_Z, S_Z, 0);
        }
        /* (keyed texels' alpha 0 into an alpha that doesn't take the texel's: for the alpha test that drops them) */
        if (chroma && (s->ac_other != GR_COMBINE_OTHER_TEXTURE || s->ac_func == GR_COMBINE_FUNCTION_ZERO ||
                       s->ac_func == GR_COMBINE_FUNCTION_LOCAL || s->ac_func == GR_COMBINE_FUNCTION_LOCAL_ALPHA)) {
            if (na < 2) {
                memset(&a[na], 0, sizeof a[na]);
                mul(&a[na], 0, S_P, sa(T), S_Z, 0);
                na++;
            } else
                warn_once(6, "the chroma key with a two-stage alpha combine: not keyed");
        }
    }
    if (nc > 2 || na > 2) {
        approx("more than two stages");
        if (nc > 2) nc = 2;
        if (na > 2) na = 2;
    }
    p.n = nc > na ? nc : na;
    for (i = 0; i < p.n; i++)
        p.s[i].tb |= 1u << 27 | 1u << 28;       /* (each stage's colour and alpha clamped: Mesa's ADD words) */
    for (i = 0; i < p.n; i++) {
        stage pass;
        memset(&pass, 0, sizeof pass);
        if (i < nc)
            p.s[i].tb |= c[i].tb, p.s[i].tc |= c[i].tc;
        else {
            mul(&pass, 1, S_P, S_1, S_Z, 0);
            p.s[i].tb |= pass.tb, p.s[i].tc |= pass.tc;
        }
        memset(&pass, 0, sizeof pass);
        if (i < na)
            p.s[i].tb |= a[i].tb, p.s[i].tc |= a[i].tc;
        else {
            mul(&pass, 0, S_P, S_1, S_Z, 0);
            p.s[i].tb |= pass.tb, p.s[i].tc |= pass.tc;
        }
    }
    return p;
}

/* The plan again while the combines and the inputs that pick it haven't changed (the Radeon back end's cache) */
static const splan *plan_of(int textured, int chroma, int black)
{
    static int key[8][10], known[8];
    static splan last[8];
    const mg_state *s = &mg.st;
    int k[10], i, slot = (textured ? 4 : 0) | (chroma ? 2 : 0) | (black ? 1 : 0), same_ = known[slot];
    k[0] = (int)s->cc_func, k[1] = (int)s->cc_factor, k[2] = (int)s->cc_local, k[3] = (int)s->cc_other, k[4] = s->cc_invert;
    k[5] = (int)s->ac_func, k[6] = (int)s->ac_factor, k[7] = (int)s->ac_local, k[8] = (int)s->ac_other, k[9] = s->ac_invert;
    for (i = 0; i < 10 && same_; i++)
        same_ = k[i] == key[slot][i];
    if (!same_) {
        last[slot] = plan_work(textured, chroma, black);
        for (i = 0; i < 10; i++)
            key[slot][i] = k[i];
        known[slot] = 1;
    }
    return &last[slot];
}

/* ---- Triangles -------------------------------------------------------------------------------------------- */

/* A blend factor's code (Mesa's SAM_ and DAM_ orders: docs/savage.md, SBLEND) */
static uint32_t bfactor(GrAlphaBlendFnc_t f, int dst)
{
    switch (f) {
    case GR_BLEND_ZERO: return 0;
    case GR_BLEND_ONE: return 1;
    case GR_BLEND_SRC_COLOR: return 2;                         /* (DST_COLOR as a source) */
    case GR_BLEND_ONE_MINUS_SRC_COLOR: return 3;
    case GR_BLEND_SRC_ALPHA: return 4;
    case GR_BLEND_ONE_MINUS_SRC_ALPHA: return 5;
    case GR_BLEND_DST_ALPHA: return 1;                         /* (no destination alpha in 565: reads as 1) */
    case GR_BLEND_ONE_MINUS_DST_ALPHA: return 0;
    case GR_BLEND_ALPHA_SATURATE:
        if (!dst) {
            warn_once(7, "GR_BLEND_ALPHA_SATURATE drawn as the source's alpha (the Savage4 has none)");
            return 4;
        }
        return 0;
    default: return dst ? 0u : 1u;
    }
}

/* Glide's compare (OpenGL's order: the chip's) reversed for W buffering's linear 1/w (nearer larger) */
static uint32_t cmp_of(GrCmpFnc_t f, int reversed)
{
    if (reversed)
        switch (f) {
        case GR_CMP_LESS: f = GR_CMP_GREATER; break;
        case GR_CMP_GREATER: f = GR_CMP_LESS; break;
        case GR_CMP_LEQUAL: f = GR_CMP_GEQUAL; break;
        case GR_CMP_GEQUAL: f = GR_CMP_LEQUAL; break;
        default: break;
        }
    return (unsigned)f < 8 ? (uint32_t)f : 7u;
}

static uint32_t byte_of(float f)
{
    int32_t i = f <= 0.0f ? 0 : f >= 255.0f ? 255 : mga_irint(f);
    return (uint32_t)i;
}

static float clamp255(float f) { return f < 0 ? 0 : f > 255.0f ? 255.0f : f; }

static void tri_one(const GrVertex *a, const GrVertex *b, const GrVertex *c, GrLOD_t lod);

void savage_be_tri(const GrVertex *a, const GrVertex *b, const GrVertex *c)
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
    if (!mg_uses_texture())
        mip |= MG_SPLIT_COMBINE;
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
    savage_vertex v[3];
    tex_level_hw hw;
    tex_variant var;
    const splan *p;
    int wmode = s->depth_mode == GR_DEPTHBUFFER_WBUFFER || s->depth_mode == GR_DEPTHBUFFER_WBUFFER_COMPARE_TO_BIAS;
    int depth = s->depth_mode != GR_DEPTHBUFFER_DISABLE && mg.has_aux;
    int textured, fog, mult2, chroma, n;
    double st[3][2], ks = 0, kt = 0, ms = 0, mt = 0;
    uint32_t dlc, zb, d1, desc;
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
    p = plan_of(textured, chroma && textured, mult2);

    /* The texture: the bound level alone (the Voodoo's level for this piece), in both units when both stages run */
    desc = 3u << 29;
    if (textured) {
        const unsigned tft = hw.hwfmt == HW_TW15 ? SAVAGE_TFT_ARGB1555 : hw.hwfmt == HW_TW12 ? SAVAGE_TFT_ARGB4444
                                                                                         : SAVAGE_TFT_RGB565;
        int minified = lod > tmu0.large;
        uint32_t ctrl;
        if (!minified && tmu0.minf != tmu0.magf) {
            mg_lod_planes L;
            mg_lod_setup(&L, a, b, c);
            minified = mg_minified_at(&L, (a->x + b->x + c->x) / 3.0, (a->y + b->y + c->y) / 3.0);
        }
        ctrl = ((minified ? tmu0.minf : tmu0.magf) == GR_TEXTUREFILTER_BILINEAR ? 1u : 0u) | 8u << 3 |
               (tmu0.clamp_s == GR_TEXTURECLAMP_CLAMP ? 1u : 0u) << 16 |
               (tmu0.clamp_t == GR_TEXTURECLAMP_CLAMP ? 1u : 0u) << 18 | 1u << 21;
        desc |= (uint32_t)hw.w_log2 | (uint32_t)hw.h_log2 << 4 | tft << 8 | 1u << 25;
        SAVAGE_3D(SAVAGE_R_TEXADDR0) = hw.org | 2u;
        SAVAGE_3D(SAVAGE_R_TEXCTRL0) = ctrl | p->s[0].tc;
        if (p->n > 1) {
            desc |= ((uint32_t)hw.w_log2 | (uint32_t)hw.h_log2 << 4 | tft << 8) << 12 | 1u << 26 | 1u << 24;
            SAVAGE_3D(SAVAGE_R_TEXADDR1) = hw.org | 2u;
            SAVAGE_3D(SAVAGE_R_TEXCTRL1) = ctrl | p->s[1].tc;
        } else
            SAVAGE_3D(SAVAGE_R_TEXCTRL1) = SAVAGE_TEXCTRL_OFF;
        if (tmu0.combine_set) {
            ks = (double)hw.logical_maxdim / (256.0 * (double)(1 << hw.w_log2));
            kt = (double)hw.logical_maxdim / (256.0 * (double)(1 << hw.h_log2));
        }
        if (tmu0.combine_set && (tmu0.rgb_func != GR_COMBINE_FUNCTION_LOCAL || tmu0.alpha_func != GR_COMBINE_FUNCTION_LOCAL ||
                                 tmu0.rgb_invert || tmu0.alpha_invert))
            warn_once(13, "a texture combine other than the texel: drawn as the texel");
    } else {
        SAVAGE_3D(SAVAGE_R_TEXCTRL0) = SAVAGE_TEXCTRL_OFF | p->s[0].tc;
        SAVAGE_3D(SAVAGE_R_TEXCTRL1) = SAVAGE_TEXCTRL_OFF;
    }
    SAVAGE_3D(SAVAGE_R_TEXDESCR) = desc;
    SAVAGE_3D(SAVAGE_R_TEXBLEND0) = p->s[0].tb;
    SAVAGE_3D(SAVAGE_R_TEXBLEND1) = p->n > 1 ? p->s[1].tb : SAVAGE_TBC_NOTEXMAP1;
    SAVAGE_3D(SAVAGE_R_TEXBLENDCOLOR) = mg_color_to_argb(s->constant_color);

    /* Blending, the tests, fog */
    dlc = SAVAGE_DLC_FLUSH_DEST | SAVAGE_DLC_FLUSH_Z;
    if (s->color_mask_rgb) {
        dlc |= SAVAGE_DLC_DRAW_UPDATE;
        if (s->blend_src == GR_BLEND_ONE && s->blend_dst == GR_BLEND_ZERO)
            dlc |= 1u << 4;
        else
            dlc |= bfactor(s->blend_src, 0) << 4 | bfactor(s->blend_dst, 1);
    } else
        dlc |= 1u << 4;
    zb = SAVAGE_ZB_W_TO_Z;
    if (depth) {
        zb |= SAVAGE_ZB_ENABLE | cmp_of(s->depth_func, wmode);
        if (s->depth_mask)
            dlc |= SAVAGE_DLC_Z_UPDATE;
    } else if (!s->color_mask_rgb)
        zb |= SAVAGE_ZB_ENABLE | SAVAGE_CF_ALWAYS;      /* (Mesa: drawing off wants the depth unit on) */
    else
        zb |= SAVAGE_CF_ALWAYS;
    d1 = SAVAGE_3D(SAVAGE_R_DRAWCTRL1) & 0x00FFFFFFu & ~(1u << 24);
    d1 |= SAVAGE_CULL_NONE;
    if (s->alpha_test_func != GR_CMP_ALWAYS) {
        d1 |= 1u << 31 | cmp_of(s->alpha_test_func, 0) << 28;
        SAVAGE_3D(SAVAGE_R_DRAWCTRL0) = (SAVAGE_3D(SAVAGE_R_DRAWCTRL0) & 0x00FFFFFFu) |
                                        ((uint32_t)s->alpha_test_ref & 255u) << 24;
        dlc |= 1u << 25;                /* (rejected fragments write no depth: no stencil in Glide) */
    } else if (chroma && textured) {
        d1 |= 1u << 31 | (uint32_t)SAVAGE_CF_GREATER << 28;    /* (keyed texels away: alpha above 0) */
        SAVAGE_3D(SAVAGE_R_DRAWCTRL0) &= 0x00FFFFFFu;
        dlc |= 1u << 25;
    }
    if (s->dither != GR_DITHER_DISABLE)
        d1 |= 1u << 24;
    SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = dlc;
    SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = zb;
    SAVAGE_3D(SAVAGE_R_DRAWCTRL1) = d1;
    SAVAGE_3D(SAVAGE_R_FOGCTRL) = fog ? 1u << 28 | 1u << 29 | ((s->fog_mode & GR_FOG_ADD2) ? 0u :
                                        (mg_color_to_argb(s->fog_color) & 0xFFFFFFu)) : 0u;
    savage_3d_skip((fog ? 0u : SAVAGE_SKIP_C1) | (textured ? 0u : SAVAGE_SKIP_ST0) |
                   (textured && p->n > 1 ? 0u : SAVAGE_SKIP_ST1));

    /* The vertices */
    for (n = 0; n < 3; n++) {
        const GrVertex *q = g[n];
        int32_t sx = mg_snap16(q->x), sy = mg_snap16(q->y);
        float rgb[3], al;
        double z;
        if (s->origin == GR_ORIGIN_LOWER_LEFT)
            sy = mg.height * 16 - sy;
        v[n].x = (float)sx * (1.0f / 16.0f) + bias_x;
        v[n].y = (float)sy * (1.0f / 16.0f) + bias_y;
        if (wmode)
            z = mg_wdepth_from_oow(q->oow, 16);
        else {
            z = q->ooz + s->depth_bias;
            if (z < 0) z = 0;
            if (z > 65535.0) z = 65535.0;
        }
        /* (the integer the Voodoo keeps: floor(z + 0.5), as the TNT2 and Radeon back ends store it; N / 65535 is
         * stored as N whether the chip rounds or truncates, SDEPTH) */
        z = (double)mga_ifloor(z + 0.5) * (1.0 / 65535.0);
        v[n].z = (float)(z > 1.0 ? 1.0 : z);
        {
            float w = (s->stw_hint & GR_STWHINT_W_DIFF_TMU0) ? q->tmuvtx[0].oow : q->oow;
            v[n].rhw = w > 0 ? w : 1e-6f;
        }
        if (p->cpu) {
            mg_cc_vertex(q, 0, rgb);
            al = mg_ac_vertex(q, 0);
        } else {
            rgb[0] = clamp255(q->r), rgb[1] = clamp255(q->g), rgb[2] = clamp255(q->b);
            al = clamp255(q->a);
        }
        v[n].argb = byte_of(al) << 24 | byte_of(rgb[0]) << 16 | byte_of(rgb[1]) << 8 | byte_of(rgb[2]);
        v[n].spec = (fog ? byte_of((float)(255.0 - mg_fog_vertex(q))) : 255u) << 24;
        v[n].u0 = v[n].v0 = v[n].u1 = v[n].v1 = 0;
        if (textured)
            mg_st_of(q, &st[n][0], &st[n][1]);
    }
    if (textured && (bias_x != -0.5f || bias_y != -0.5f)) {
        /* (the shift beyond half a pixel moves the chip's samples along the texture too: s/w, t/w and 1/w taken
         * back by it along their gradients, so each pixel takes the texel the Voodoo takes at its centre) */
        double X[3], Y[3], S[3], T[3], Q[3], area, dx = -(bias_x + 0.5), dy = -(bias_y + 0.5);
        for (n = 0; n < 3; n++) {
            const GrVertex *q = g[n];
            X[n] = q->x, Y[n] = q->y;
            Q[n] = (s->stw_hint & GR_STWHINT_W_DIFF_TMU0) ? q->tmuvtx[0].oow : q->oow;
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
            for (n = 0; n < 3; n++) {
                const double q2 = Q[n] + qx * dx + qy * dy;
                if (q2 > 0) {
                    st[n][0] = (S[n] + sx * dx + sy * dy) / q2;
                    st[n][1] = (T[n] + tx * dx + ty * dy) / q2;
                    v[n].rhw = (float)q2;
                }
            }
        }
    }
    if (textured) {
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
        for (n = 0; n < 3; n++) {
            v[n].u0 = v[n].u1 = (float)(st[n][0] - ms);
            v[n].v0 = v[n].v1 = (float)(st[n][1] - mt);
        }
    }
    savage_prim(SAVAGE_PRIM_LIST, v, 3);
    if (mg.render_buffer == GR_BUFFER_FRONTBUFFER)
        front_drawn = 1;
    mg_stats.tris++;
    mg_stats.tri_drawn++;
}

/* A level the texture manager converted (565, 1555 or 4444, hw_w x hw_h, at least 8 x 8) into the chip's tiles at
 * org (tex.c: Mesa's layout; the engine is done with the old texels: the caller synced); TexAddr sent again */
static void tex_write(uint32_t org, const uint16_t *texels, int hw_w, int hw_h)
{
    savage_tex_upload(savage.fb + org, SAVAGE_TEX_16, (unsigned)hw_w, (unsigned)hw_h, 0, texels);
    savage_3d_tex_written();
}

const mg_backend mg_savage_backend = {
    "savage", probe, win_open, win_close, fault, exit_restore, sync, busy, in_vblank, vcount, set_ramp, validate,
    clear, swap, present_front, savage_be_tri, tex_write, 0, 0, 0, 0, 0, lfb_access, lfb_done
};
