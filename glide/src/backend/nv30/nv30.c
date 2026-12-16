/* nv30.c - Glide's back end on the NV30 family (FX5 of docs/nv30.md: bench G's GeForce FX 5200, NV34): Glide 2 through
 * the TNT2 device (hal/src/rg/nvidia.c, arch 30: the mode, the buffers, the ring) and Rankine, the NV34's 3D class
 * (hal/src/nvidia/rankine.c). The window, flips and texture writes are the TNT2 back end's (backend/riva: the same
 * device and layout); the combines, the vertices and the state are the R300's (backend/r300), Rankine being fragment
 * programs too.
 *
 * - The window: the BIOS's 16-bit mode at a 1024-pixel pitch (the Voodoo's 2048-byte stride Glide games assume),
 *   double buffered, a Z16 aux buffer (R5G6B5 with Z16: Rankine's colour and depth match in size).
 * - The combines as fragment programs (tnt2_rankine_fprog_glide): every one of Glide's colour and alpha functions as
 *   the Voodoo computes it, over the iterated colour, the constant colour and the texel. The constant colour comes
 *   in a set of its own at every vertex, so a new constant colour needs no new program; programs kept in slots of
 *   video memory by what made them.
 * - Triangles: the Voodoo's level per triangle and table fog's factor per vertex (share.c's split); window vertices
 *   with the texture's w (the chip interpolates with perspective: DRK2), w 1 untextured; depth as the Matrox cards
 *   keep it (Z: ooz; W: a linear 1/w, compares reversed); the alpha test, blending, fog by the program's mix with the
 *   fog colour. Chroma key by the core's keyed texture variants and the alpha test. One texture level a triangle.
 * - Clears by Rankine's clear inside the clip window (the colour mask is Glide's all or nothing); flips by the display
 *   start, written before the retrace wait (the TNT2's order). */
#include "glide/mg.h"
#include "backend/backend.h"
#include "backend/share.h"
#include "combine/eval.h"
#include "tex/texmgr.h"
#include "tex/texconv.h"
#include "rg/device.h"
#include "rg/nvidia_dev.h"
#include "nvidia/tnt2.h"
#include "mga/sys.h"
#include "mga/fp.h"
#include <string.h>

#define GL_NEVER                 0x0200
#define GL_ZERO                  0
#define GL_ONE                   1
#define GL_SRC_COLOR             0x0300
#define GL_ONE_MINUS_SRC_COLOR   0x0301
#define GL_SRC_ALPHA             0x0302
#define GL_ONE_MINUS_SRC_ALPHA   0x0303
#define GL_DST_COLOR             0x0306
#define GL_ONE_MINUS_DST_COLOR   0x0307
#define GL_SRC_ALPHA_SATURATE    0x0308

static int warned[16];

static void warn_once(int k, const char *what)
{
    if (!warned[k]) {
        warned[k] = 1;
        mg_log(MG_LOG_WARN, "nv30: %s", what);
    }
}

static void log_line(const char *line) { mg_line("%s", line); }

/* ---- The card --------------------------------------------------------------------------------------------- */

static unsigned sync_timeouts;
static unsigned long vs_waits, vs_fails;

/* The batch: whole triangles of the layout's floats (position, colour, the texture's set, the constant colour's
 * set, the fog set: four each), sent by flush. */
#define BATCH_VERTS 384
#define MAX_FLOATS 20
static float batch[BATCH_VERTS * MAX_FLOATS];
static int nbatch, vfloats = 12;

static void flush(void)
{
    if (nbatch) {
        tnt2_rankine_tris(batch, nbatch, vfloats);
        nbatch = 0;
    }
}

static void sync_said(const char *where)
{
    flush();
    if (tnt2_sync(500000) != 0) {
        uint32_t addr, data, intr = tnt2_3d_trap(&addr, &data);
        if (++sync_timeouts <= 8)
            mg_line("MGL-W nv30 sync timed out (%s, frame %u): intr=%08lx trapped=%08lx data=%08lx nsource=%08lx "
                    "nstatus=%08lx", where, mg.frame, (unsigned long)intr, (unsigned long)addr, (unsigned long)data,
                    (unsigned long)tnt2_regs[0x400108 / 4], (unsigned long)tnt2_regs[0x400104 / 4]);
    }
}

static int probe(void)
{
    static int said;
    rg_info i;
    rg_set_format(mg_vsnprintf);
    rg_set_log(log_line);
    if (rg_tnt2_device.probe() != 0 || (tnt2.arch != 30 && tnt2.arch != 40))    /* (the NV34; the NV43: docs/nv40.md C6) */
        return -1;
    if (!said) {
        said = 1;
        rg_tnt2_device.info(&i);
        mg_line("MGL-CARD %s id=%04x rev=%02x family=nv30 emulated=0 fb=%08lx mmio=%08lx", i.chip_name,
                i.device_id, i.revision, (unsigned long)i.fb_phys, (unsigned long)i.mmio_phys);
    }
    mg_vram = tnt2_fb;
    return 0;
}

/* ---- The chip's state, as last sent ---------------------------------------------------------------------- */

#define SLOTS 32
#define SLOT_BYTES (TNT2_FPROG_WORDS * 4u)

typedef struct {
    uint32_t target;                    /* the colour buffer's offset */
    int sc[4];                          /* the scissor: x0, y0, x1, y1 (exclusive) */
    int textured, fog;                  /* the layout */
    int slot;                           /* the program's slot */
    uint32_t tex[8];                    /* the texture's words */
    int blend[3], atest[3], depth[2], cmask;
} hwstate;
static hwstate hs;

typedef struct { uint32_t k[16]; } progkey;
static progkey slot_key[SLOTS];
static int slot_ok[SLOTS], slot_next;
static unsigned slot_tex[SLOTS];
static uint32_t fp_area;

static void hs_reset(void)
{
    memset(&hs, 0xFF, sizeof hs);
    hs.slot = -1;
}

static void set_target(uint32_t off, int x0, int y0, int x1, int y1)
{
    if (hs.target != off) {
        flush();
        tnt2_rankine_target(off, mg.has_aux ? mg.aux_off : 0, mg.pitch_px * 2, mg.rw, mg.rh, 16);
        hs.target = off;
    }
    if (hs.sc[0] != x0 || hs.sc[1] != y0 || hs.sc[2] != x1 || hs.sc[3] != y1) {
        flush();
        tnt2_rankine_scissor(x0, y0, x1, y1);
        hs.sc[0] = x0, hs.sc[1] = y0, hs.sc[2] = x1, hs.sc[3] = y1;
    }
}

static FxBool win_open(int w, int h, GrColorFormat_t color_format, GrOriginLocation_t origin_location,
                       int nColBuffers, int nAuxBuffers)
{
    rg_open o;
    rg_opened op;
    const char *why = "";
    int i;
    memset(&o, 0, sizeof o);
    o.width = w, o.height = h, o.color_bits = 16, o.depth_bits = nAuxBuffers > 0 ? 16 : 0, o.double_buffer = 1;
    o.pitch_px = w <= 1024 ? 1024 : 0;
    if (rg_tnt2_device.open(&o, &op) != 0) {
        mg_log(MG_LOG_ERROR, "nv30: %dx%d: %s", w, h, rg_error());
        rg_tnt2_device.close();
        return FXFALSE;
    }
    mg_vram = tnt2_fb;
    tnt2_set_diag(log_line);
    if (tnt2_rankine_init(&why) != 0) {
        mg_log(MG_LOG_ERROR, "nv30: Rankine didn't start: %s", why);
        rg_tnt2_device.close();
        return FXFALSE;
    }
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
    mg.buf_off[0] = rg_tnt2.front_off;
    mg.buf_off[1] = rg_tnt2.back_off;
    mg.aux_off = mg.has_aux ? rg_tnt2.z_off : 0;
    /* (the fragment programs' slots first, then the textures' heap) */
    fp_area = (op.mem_start + 255u) & ~255u;
    for (i = 0; i < SLOTS; i++)
        slot_ok[i] = 0;
    slot_next = 0;
    mg.heap_off = fp_area + SLOTS * SLOT_BYTES;
    mg.heap_end = op.mem_end;
    tex_heap_init(mg.heap_off, mg.heap_end);
    tex_reset();
    nbatch = 0;
    hs_reset();
    mg.front = 0, mg.back = 1;
    mg.render_buffer = GR_BUFFER_BACKBUFFER;
    mg.open = 1;
    mg.dirty = ~0u;
    mg.st.clip_x0 = 0; mg.st.clip_y0 = 0; mg.st.clip_x1 = w; mg.st.clip_y1 = h;
    mg_validate();
    if (mg.has_aux)                                     /* (as the Matrox cards: depth 0) */
        tnt2_rankine_clear(0, 0, 1u);
    mg.dirty = ~0u;
    sync_said("open");
    tnt2_set_start(mg.buf_off[mg.front]);
    mg_gamma_apply();
    mg.fogcol_valid = 0;
    mg_hooks_install();
    mg_line("MGL-WINOPEN %dx%d mode=nv30 bpp=16 pitch=%d buffers=%d aux=%d z16 3d=rankine vram=%lu heap=%lu", w, h,
            mg.pitch_px, mg.nbuffers, mg.has_aux, (unsigned long)op.vram_bytes,
            (unsigned long)(mg.heap_end - mg.heap_off));
    return FXTRUE;
}

static void win_close(void)
{
    sync_said("close");
    tnt2_ramp_off();
    rg_tnt2_device.close();
    mg.open = 0;
    sys_unhook_faults();
    sys_unhook_exit();
    mg_line("MGL-WINCLOSE frames=%u sync_timeouts=%u traps=%u vsync_waits=%lu failed=%lu", mg.frame, sync_timeouts,
            tnt2_traps(), vs_waits, vs_fails);
}

static void fault(void) { nbatch = 0; tnt2_ramp_off(); rg_tnt2_device.close(); }
static void exit_restore(void) { flush(); tnt2_sync(500000); tnt2_ramp_off(); rg_tnt2_device.close(); }
static void sync(void) { sync_said("sync"); }
static int busy(void) { flush(); return !tnt2_idle(); }
static int in_vblank(void) { return (sys_inb(0x3DA) & 0x08) != 0; }
static unsigned vcount(void) { return 0; }

static void set_ramp(const uint8_t ramp[256]) { tnt2_set_ramp(ramp); }

/* ---- State ------------------------------------------------------------------------------------------------ */

static void clip_rect(int *x0, int *y0, int *x1, int *y1)
{
    *x0 = mg.st.clip_x0, *x1 = mg.st.clip_x1, *y0 = mg.st.clip_y0, *y1 = mg.st.clip_y1;
    if (mg.st.origin == GR_ORIGIN_LOWER_LEFT) {
        *y0 = mg.height - mg.st.clip_y1;
        *y1 = mg.height - mg.st.clip_y0;
    }
}

static void validate(void)
{
    /* (called before every triangle: the target and the scissor, sent only when changed) */
    if (mg.dirty & (MG_DIRTY_TARGET | MG_DIRTY_CLIP)) {
        int x0, y0, x1, y1;
        clip_rect(&x0, &y0, &x1, &y1);
        set_target(mg_buffer_offset(mg.render_buffer), x0, y0, x1, y1);
    }
    mg.dirty = 0;
}

/* (card pixels, validated: the target is the render buffer) */
static void clear(int x0, int y0, int x1, int y1, GrColor_t color, FxU16 depth)
{
    unsigned bits = 0;
    flush();
    if (mg.st.color_mask_rgb)
        bits |= 0xF0u;
    if (mg.has_aux && mg.st.depth_mask && mg.st.depth_mode != GR_DEPTHBUFFER_DISABLE)
        bits |= 1u;
    if (!bits || x1 <= x0 || y1 <= y0)
        return;
    tnt2_rankine_scissor(x0, y0, x1, y1);
    hs.sc[0] = -1;                                      /* (the clip window's again at the next triangle) */
    mg.dirty |= MG_DIRTY_CLIP;
    tnt2_rankine_clear(mg_argb_to_565(mg_color_to_argb(color)), mg_depth_clear_value(depth), bits);
}

static void swap(int swap_interval)
{
    int i;
    sync_said("swap");
    tnt2_set_start(mg.buf_off[mg.back]);                /* (the start first, then the retrace: the TNT2's order) */
    PROF_BACK(PROF_G_VSYNC);
    for (i = 0; i < swap_interval; i++) {
        if (tnt2_vsync_wait(50000) != 0)
            vs_fails++;
        vs_waits++;
    }
    PROF_BACK(PROF_G_SWAP);
}

static void present_front(void) { }             /* (no scaled fits) */

/* ---- The combines ------------------------------------------------------------------------------------------ */

static tnt2_gsrc gs(int src, int alpha) { tnt2_gsrc s; s.src = src, s.alpha = alpha; return s; }

/* Glide's colour and alpha combines as the program's halves (textured: the texel is a source; else the combines
 * that read it see the iterated colour's results worked out at the vertices) */
static void plan(int textured, int black, tnt2_ghalf *c, tnt2_ghalf *a)
{
    const mg_state *s = &mg.st;
    tnt2_gsrc cl, co, al, ao, f, af;
    memset(c, 0, sizeof *c), memset(a, 0, sizeof *a);
    cl = gs(s->cc_local == GR_COMBINE_LOCAL_CONSTANT ? TNT2_GS_CONST : TNT2_GS_ITER, 0);
    co = gs(s->cc_other == GR_COMBINE_OTHER_TEXTURE ? TNT2_GS_TEX : s->cc_other == GR_COMBINE_OTHER_CONSTANT ? TNT2_GS_CONST
                                                                                                         : TNT2_GS_ITER, 0);
    al = gs(s->ac_local == GR_COMBINE_LOCAL_CONSTANT ? TNT2_GS_CONST : TNT2_GS_ITER, 1);
    ao = gs(s->ac_other == GR_COMBINE_OTHER_TEXTURE ? TNT2_GS_TEX : s->ac_other == GR_COMBINE_OTHER_CONSTANT ? TNT2_GS_CONST
                                                                                                         : TNT2_GS_ITER, 1);
    if (s->ac_local == GR_COMBINE_LOCAL_DEPTH)
        warn_once(5, "the depth as the alpha combine's local: the iterated alpha used");
    switch (s->cc_factor & 7) {
    case GR_COMBINE_FACTOR_LOCAL: f = cl; break;
    case GR_COMBINE_FACTOR_OTHER_ALPHA: f = ao; break;
    case GR_COMBINE_FACTOR_LOCAL_ALPHA: f = al; break;
    case GR_COMBINE_FACTOR_TEXTURE_ALPHA: f = gs(TNT2_GS_TEX, 1); break;
    case GR_COMBINE_FACTOR_TEXTURE_RGB: f = gs(TNT2_GS_TEX, 0); break;
    default: f = gs(TNT2_GS_ZERO, 0); break;
    }
    switch (s->ac_factor & 7) {
    case GR_COMBINE_FACTOR_LOCAL: case GR_COMBINE_FACTOR_LOCAL_ALPHA: af = al; break;
    case GR_COMBINE_FACTOR_OTHER_ALPHA: af = ao; break;
    case GR_COMBINE_FACTOR_TEXTURE_ALPHA: case GR_COMBINE_FACTOR_TEXTURE_RGB: af = gs(TNT2_GS_TEX, 1); break;
    default: af = gs(TNT2_GS_ZERO, 1); break;
    }
    c->func = (int)s->cc_func, c->local = cl, c->other = co, c->alocal = al, c->factor = f;
    c->factor_inv = (s->cc_factor & 8) != 0, c->invert = s->cc_invert;
    a->func = (int)s->ac_func, a->local = al, a->other = ao, a->alocal = al, a->factor = af;
    a->factor_inv = (s->ac_factor & 8) != 0, a->invert = s->ac_invert;
    if (!textured && mg_uses_texture()) {   /* (the texel wanted but none bound: the vertices carry the results) */
        memset(c, 0, sizeof *c), memset(a, 0, sizeof *a);
        c->func = a->func = TNT2_GF_LOCAL;
        c->local = gs(TNT2_GS_ITER, 0), a->local = a->alocal = gs(TNT2_GS_ITER, 1);
    }
    if (black)                              /* (fog's MULT2: the colour black, the fog colour blended over it) */
        c->func = TNT2_GF_ZERO, c->invert = 0;
}

static uint32_t gsrc_word(const tnt2_gsrc *g) { return (uint32_t)g->src | (uint32_t)g->alpha << 3; }

/* The fragment program for the state: its slot, made when no slot holds it (a slot written again after a sync) */
static void program(int textured, int chroma_alpha, const tnt2_ghalf *c, const tnt2_ghalf *a, int fog, uint32_t fogc)
{
    progkey k;
    const tnt2_ghalf *h[2];
    int i, j = 0;
    h[0] = c, h[1] = a;
    memset(&k, 0, sizeof k);
    k.k[j++] = (uint32_t)textured, k.k[j++] = (uint32_t)chroma_alpha, k.k[j++] = (uint32_t)fog;
    k.k[j++] = fog ? fogc : 0u;
    for (i = 0; i < 2; i++) {
        k.k[j++] = (uint32_t)h[i]->func;
        k.k[j++] = gsrc_word(&h[i]->local) | gsrc_word(&h[i]->other) << 4 | gsrc_word(&h[i]->alocal) << 8 |
                   gsrc_word(&h[i]->factor) << 12;
        k.k[j++] = (uint32_t)(h[i]->factor_inv | h[i]->invert << 1);
    }
    if (hs.slot >= 0 && !memcmp(&slot_key[hs.slot], &k, sizeof k))
        return;
    flush();
    for (i = 0; i < SLOTS; i++)
        if (slot_ok[i] && !memcmp(&slot_key[i], &k, sizeof k)) {
            tnt2_rankine_fprog_use(fp_area + (uint32_t)i * SLOT_BYTES, slot_tex[i]);
            hs.slot = i;
            return;
        }
    i = slot_next;
    slot_next = (slot_next + 1) % SLOTS;
    if (slot_ok[i])
        sync_said("program");                           /* (the engine may still read the slot's old program) */
    {
        float f4[4];
        f4[0] = (float)((fogc >> 16) & 255u) * (1.0f / 255.0f);
        f4[1] = (float)((fogc >> 8) & 255u) * (1.0f / 255.0f);
        f4[2] = (float)(fogc & 255u) * (1.0f / 255.0f);
        f4[3] = 0;
        slot_tex[i] = tnt2_rankine_fprog_glide(fp_area + (uint32_t)i * SLOT_BYTES, textured, c, a, chroma_alpha, fog,
                                               f4);
    }
    slot_key[i] = k;
    slot_ok[i] = 1;
    hs.slot = i;
}

static void layout(int textured, int fog)
{
    if (hs.textured == textured && hs.fog == fog)
        return;
    flush();
    tnt2_rankine_layout_gl(textured + 1, fog);
    hs.textured = textured, hs.fog = fog;
    vfloats = 4 * (3 + textured + fog);
}

static void rgba_of(uint32_t argb, float *v)
{
    v[0] = (float)((argb >> 16) & 255u) * (1.0f / 255.0f);
    v[1] = (float)((argb >> 8) & 255u) * (1.0f / 255.0f);
    v[2] = (float)(argb & 255u) * (1.0f / 255.0f);
    v[3] = (float)(argb >> 24) * (1.0f / 255.0f);
}

/* ---- Triangles -------------------------------------------------------------------------------------------- */

/* A blend factor as GL's (Rankine's methods take GL's enums): Glide's SRC_COLOR as a source is the destination's
 * colour; no destination alpha in 565 (reads as 1) */
static uint32_t bfactor(GrAlphaBlendFnc_t f, int dst)
{
    switch (f) {
    case GR_BLEND_ZERO: return GL_ZERO;
    case GR_BLEND_SRC_ALPHA: return GL_SRC_ALPHA;
    case GR_BLEND_SRC_COLOR: return dst ? GL_SRC_COLOR : GL_DST_COLOR;
    case GR_BLEND_DST_ALPHA: return GL_ONE;
    case GR_BLEND_ONE: return GL_ONE;
    case GR_BLEND_ONE_MINUS_SRC_ALPHA: return GL_ONE_MINUS_SRC_ALPHA;
    case GR_BLEND_ONE_MINUS_SRC_COLOR: return dst ? GL_ONE_MINUS_SRC_COLOR : GL_ONE_MINUS_DST_COLOR;
    case GR_BLEND_ONE_MINUS_DST_ALPHA: return GL_ZERO;
    case GR_BLEND_ALPHA_SATURATE: return dst ? GL_ZERO : GL_SRC_ALPHA_SATURATE;
    default: return dst ? GL_ZERO : GL_ONE;
    }
}

/* Glide's compare (OpenGL's order) as GL's; W buffering's compares reversed */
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
    return GL_NEVER + ((unsigned)f < 8 ? (uint32_t)f : 7u);
}

static uint32_t byte_of(float f)
{
    int32_t i = f <= 0.0f ? 0 : f >= 255.0f ? 255 : mga_irint(f);
    return (uint32_t)i;
}

static float clamp255(float f) { return f < 0 ? 0 : f > 255.0f ? 255.0f : f; }

static void tri_one(const GrVertex *a, const GrVertex *b, const GrVertex *c, GrLOD_t lod);

static void nv30_be_tri(const GrVertex *a, const GrVertex *b, const GrVertex *c)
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
    tnt2_ghalf hc, ha;
    int wmode = s->depth_mode == GR_DEPTHBUFFER_WBUFFER || s->depth_mode == GR_DEPTHBUFFER_WBUFFER_COMPARE_TO_BIAS;
    int depth = s->depth_mode != GR_DEPTHBUFFER_DISABLE && mg.has_aux;
    int textured, fog, mult2, chroma, cpu, chroma_alpha, n, i;
    double st[3][2], ks = 0, kt = 0, ms = 0, mt = 0;
    uint32_t fogc = 0;
    float kcol[4];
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
    if (fog)
        fogc = (s->fog_mode & GR_FOG_ADD2) ? 0u : (mg_color_to_argb(s->fog_color) & 0xFFFFFFu);

    layout(textured, fog);
    program(textured, chroma_alpha, &hc, &ha, fog, fogc);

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
        t[3] = hw.hwfmt == HW_TW15 ? TNT2_RK_1555 : hw.hwfmt == HW_TW12 ? TNT2_RK_4444 : TNT2_RK_565;
        t[4] = (uint32_t)filt;
        t[5] = tmu0.clamp_s == GR_TEXTURECLAMP_CLAMP ? 3u : 1u;
        t[6] = tmu0.clamp_t == GR_TEXTURECLAMP_CLAMP ? 3u : 1u;
        t[7] = 0;
        if (memcmp(t, hs.tex, sizeof t) != 0) {
            flush();
            tnt2_rankine_unit(0, hw.org, (int)t[3], hw.w_log2, hw.h_log2, 1, filt, 0, filt, (int)t[5], (int)t[6]);
            memcpy(hs.tex, t, sizeof t);
        }
        if (tmu0.combine_set) {         /* (before grTexCombine the Voodoo's coordinates don't step: texel 0, 0; t25) */
            ks = (double)hw.logical_maxdim / (256.0 * (double)(1 << hw.w_log2));
            kt = (double)hw.logical_maxdim / (256.0 * (double)(1 << hw.h_log2));
        }
        if (tmu0.combine_set && (tmu0.rgb_func != GR_COMBINE_FUNCTION_LOCAL || tmu0.alpha_func != GR_COMBINE_FUNCTION_LOCAL ||
                                 tmu0.rgb_invert || tmu0.alpha_invert))
            warn_once(13, "a texture combine other than the texel: drawn as the texel");
    } else if (hs.tex[0] != ~0u) {
        flush();
        tnt2_rankine_unit_off(0);
        memset(hs.tex, 0xFF, sizeof hs.tex);
    }
    rgba_of(mg_color_to_argb(s->constant_color), kcol);

    /* The tests, the blend, the mask (GL's enums: Rankine's methods take them). */
    {
        int bl[3], at[3], dz[2], cm;
        bl[0] = s->color_mask_rgb && !(s->blend_src == GR_BLEND_ONE && s->blend_dst == GR_BLEND_ZERO);
        bl[1] = bl[0] ? (int)bfactor(s->blend_src, 0) : 0, bl[2] = bl[0] ? (int)bfactor(s->blend_dst, 1) : 0;
        if (s->alpha_test_func != GR_CMP_ALWAYS)
            at[0] = 1, at[1] = (int)s->alpha_test_func, at[2] = (int)(s->alpha_test_ref & 255u);
        else if (chroma)
            at[0] = 1, at[1] = GR_CMP_GREATER, at[2] = 0;   /* (keyed texels away: alpha above 0) */
        else
            at[0] = at[1] = at[2] = 0;
        dz[0] = depth ? (int)cmp_of(s->depth_func, wmode) : -1, dz[1] = depth && s->depth_mask;
        cm = s->color_mask_rgb ? 15 : 0;
        if (memcmp(bl, hs.blend, sizeof bl) != 0) {
            flush();
            tnt2_rankine_blend(bl[0], (uint32_t)(bl[0] ? bl[1] : GL_ONE), (uint32_t)(bl[0] ? bl[2] : GL_ZERO));
            memcpy(hs.blend, bl, sizeof bl);
        }
        if (memcmp(at, hs.atest, sizeof at) != 0) {
            flush();
            tnt2_rankine_alpha_test(at[0], at[0] ? cmp_of((GrCmpFnc_t)at[1], 0) : GL_NEVER + 7u, at[2]);
            memcpy(hs.atest, at, sizeof at);
        }
        if (memcmp(dz, hs.depth, sizeof dz) != 0) {
            flush();
            if (dz[0] >= 0)
                tnt2_rankine_depth(1, (uint32_t)dz[0], dz[1]);
            else
                tnt2_rankine_depth(0, GL_NEVER + 7u, 0);
            memcpy(hs.depth, dz, sizeof dz);
        }
        if (cm != hs.cmask) {
            flush();
            tnt2_rankine_color_mask((unsigned)cm);
            hs.cmask = cm;
        }
    }
    if (s->dither != GR_DITHER_DISABLE)
        warn_once(6, "dithering not drawn (the chip's 565 writes round)");

    /* The vertices: window x, y, z and w (1 untextured, else the texture's w: the chip interpolates with it), the
     * colour, the texture's set, the constant colour, the fog set (1 - the factor: the program's mix towards the fog
     * colour). */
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
        d[0] = (float)sx * (1.0f / 16.0f);
        d[1] = (float)sy * (1.0f / 16.0f);
        d[2] = (float)(z > 1.0 ? 1.0 : z);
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
        d[i] = kcol[0], d[i + 1] = kcol[1], d[i + 2] = kcol[2], d[i + 3] = kcol[3], i += 4;
        if (fog)
            d[i] = (float)(1.0 - mg_fog_vertex(q) * (1.0 / 255.0)), d[i + 1] = 0.0f, d[i + 2] = 0.0f, d[i + 3] = 1.0f;
    }
    nbatch += 3;
    mg_stats.tris++;
    mg_stats.tri_drawn++;
}

static int log2i(int v) { int l = 0; while ((1 << l) < v) l++; return l; }

/* A level the texture manager converted (565, 1555 or 4444): swizzled into place, as the TNT2's (DRK1: the same
 * layout); the unit set again before its next triangle. */
static void tex_write(uint32_t org, const uint16_t *texels, int hw_w, int hw_h)
{
    const void *lv[1];
    lv[0] = texels;
    if (nbatch)
        sync_said("texture");
    tnt2_tex_load(org, 2, log2i(hw_w), log2i(hw_h), 1, lv);
    memset(hs.tex, 0xFF, sizeof hs.tex);
}

const mg_backend mg_nv30_backend = {
    "nv30", probe, win_open, win_close, fault, exit_restore, sync, busy, in_vblank, vcount, set_ramp, validate,
    clear, swap, present_front, nv30_be_tri, tex_write, 256, 0, 0, 0, 0, NULL, NULL
};
