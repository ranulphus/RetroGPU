/* card.c - the Matrox back end's card: finding it, the window (mode, buffers, heap), clears, swaps, the scaled
 * present, gamma, the raster state and the fog colour register. Moved from glide/src/glide/{sst,buffer,state,fog}.c
 * behind backend.h without changing a register write (glide/tools/conform/regcrc.py). */
#include "glide/mg.h"
#include "backend/backend.h"
#include "mga/warp.h"
#include "mga/sys.h"
#include "mga/mmio.h"
#include "mga/regs_mga.h"
#include "tex/texmgr.h"
#include <string.h>

uint32_t mga_probe_vram(void);
void mga_be_tri(const GrVertex *a, const GrVertex *b, const GrVertex *c);   /* (draw.c) */

static int probe(void)
{
    if (mga.family != MGA_FAMILY_NONE) {
        mg_vram = mga_fb;
        return 0;
    }
    if (mga_find(&mga) < 0) {
        mg_log(MG_LOG_ERROR, "no supported Matrox card found");
        return -1;
    }
    mga.emulated = mga_detect_emulator();
    mg_line("MGL-CARD %s id=%04x rev=%02x family=%s emulated=%d fb=%08x mmio=%08x",
            mga.name, mga.device_id, mga.revision, mga_family_name(mga.family), mga.emulated,
            mga.fb_phys, mga.mmio_phys);
    if (mga.family == MGA_FAMILY_G200E) {
        mg_log(MG_LOG_ERROR, "server G200e variants are not supported");
        return -1;
    }
    if (mga_map(&mga) < 0) {
        mg_log(MG_LOG_ERROR, "cannot map apertures");
        return -1;
    }
    mg_vram = mga_fb;
    return 0;
}

/* vga_keep=1 (MGAGLIDE.CFG, docs/config.md): the layout starts here instead of at 0, past the VGA's memory. A
 * real-mode game behind a port's host (DOS-Ports' Car & Driver: Mode X pages, its font kept off the screen) still
 * writes through A0000 while Glide has the card, and those writes land in the first 256 KB of video memory: the four
 * 64 KB planes in VGA mode, CRTCEXT4's 64 KB page (0) in the native mode, where 86Box's model takes the window
 * linearly. Every later offset stays on 4 KB as before, so every alignment the layout keeps holds: DSTORG and the
 * textures on 64 bytes, ZORG on 512, the G100's YDSTORG in whole pixels, the display start in the CRTC's 8-byte units
 * on every family from the G100 (startadd 8000h for 256 KB; 4F07 writes it, from line and pixel). The mode set then
 * leaves video memory as it is (4F02 D15) and the size probe puts back the two words it writes there. The window's
 * page (CRTCEXT4) is set to 0 after the mode set, whatever the BIOS or another program left there, so the game's
 * writes stay in the 256 KB; nothing of Glide's writes it after (in 86Box a page set with the window open stays
 * through clears, LFB writes and the swaps' 4F07; its four BIOSes' 4F02 leave 0 already: VGAKEEP). */
#define VGA_KEEP_BYTES (256u << 10)

/* The VGA window's page (CRTCEXT4). */
static void vga_page_set(uint8_t page)
{
    MGA_WR8(MGAREG_CRTCEXT_INDEX, CRTCEXT4);
    MGA_WR8(MGAREG_CRTCEXT_DATA, page);
}

/* The VGA's index registers (the sequencer's, the graphics controller's, the CRTC's), read before the window's mode
 * set and put back at the end of its open. A game on a Voodoo has the VGA to itself, and one that sets an index once
 * and then writes only the data port (Mode X's map mask: 3C4h = 2, then 3C5h at each plane's write) finds it where it
 * left it. The BIOS's 4F02h leaves its own: on the G400 the sequencer's at 1, the clocking mode, and DOS-Ports' Car &
 * Driver's next 3C5h write, 0Fh for all four planes, set SEQ1's dot clock divide (bit 3): every line twice as long,
 * the refresh 59.7 Hz -> 29.8 and grBufferSwap(1) with it, on bench A's G400 and 86Box's alike (2026-12-25; REFRESH,
 * glide/tests/vsync/refresh.c). The swaps' 4F07h is left alone: it moves the CRTC's index alone (to the start
 * address, which a game's own flip writes with its index), not the sequencer's or the graphics controller's. */
static const uint16_t vga_index_reg[3] = { MGAREG_SEQ_INDEX, MGAREG_GCTL_INDEX, MGAREG_CRTC_INDEX };

static void vga_index_save(uint8_t *idx)
{
    int i;
    for (i = 0; i < 3; i++)
        idx[i] = MGA_RD8(vga_index_reg[i]);
}

static void vga_index_restore(const uint8_t *idx)
{
    int i;
    for (i = 0; i < 3; i++)
        MGA_WR8(vga_index_reg[i], idx[i]);
}

static unsigned vga_page(void)
{
    MGA_WR8(MGAREG_CRTCEXT_INDEX, CRTCEXT4);
    return MGA_RD8(MGAREG_CRTCEXT_DATA);
}

/* Clear the rw x rh drawable area of a buffer at pitch (and, for the
 * display buffers, the whole mode). */
static void clear_buffer(uint32_t off, int pitch, int w, int h)
{
    mga_target t;
    t.color_off = off; t.z_off = mg.aux_off; t.pitch_px = pitch; t.bpp = mg.bpp; t.zbits = mg.zbits;
    engine_set_target(&t);
    engine_set_clip(0, 0, w, h);
    engine_fill(0, 0, w, h, 0);
}

static FxBool win_open(int w, int h, GrColorFormat_t color_format, GrOriginLocation_t origin_location,
                       int nColBuffers, int nAuxBuffers)
{
    int pitch = 0, want, i, direct, bpp_bytes;
    unsigned flags;
    uint32_t off, bytes, zbytes32, base = mg_config.vga_keep ? VGA_KEEP_BYTES : 0;
    uint8_t vga_index[3];
    mg.bpp = mg_config.bpp == 32 ? 32 : 16;
    /* How the game's size is shown (hal.h, vbe_plan_mode): natively,
     * zoomed, scaled by the engine into a BIOS mode, or top-left. */
    flags = (mg_config.zoom ? MGA_PLAN_ZOOM : 0) | (mg_config.scale == 0 ? MGA_PLAN_TOPLEFT : 0) |
            (mg_config.scale == 2 ? MGA_PLAN_FORCE : 0);
    {
        /* Resolution override: the game keeps its size, the card renders
         * at res_w x res_h and everything in between is scaled. */
        int hw = w, hh = h, ok;
        mg.scaled = 0;
        mg.sx = mg.sy = 1.0;
        if (mg_config.res_w > 0 && mg_config.res_h > 0 && (mg_config.res_w != w || mg_config.res_h != h)) {
            hw = mg_config.res_w;
            hh = mg_config.res_h;
        }
        ok = vbe_plan_mode(hw, hh, mg.bpp, flags, &mg.plan) == 0;
        if (mg.bpp == 32 && (!ok || (mg.plan.fit != MGA_FIT_NATIVE && mg.plan.fit != MGA_FIT_ZOOM &&
                                     mg.plan.fit != MGA_FIT_TOPLEFT))) {
            /* The engine scales 16-bit pictures only. */
            mg_log(MG_LOG_WARN, "no 32-bit mode shows %dx%d unscaled: using 16-bit", hw, hh);
            mg.bpp = 16;
            ok = vbe_plan_mode(hw, hh, 16, flags, &mg.plan) == 0;
        }
        if (!ok) {
            mg_log(MG_LOG_ERROR, "no VBE mode can show %dx%d", hw, hh);
            return FXFALSE;
        }
        if (hw != w || hh != h) {
            mg.scaled = 1;
            mg.sx = (double)hw / w;
            mg.sy = (double)hh / h;
        }
    }
    mg.mode = mg.plan.disp;
    direct = mg.plan.fit == MGA_FIT_NATIVE || mg.plan.fit == MGA_FIT_ZOOM || mg.plan.fit == MGA_FIT_TOPLEFT;
    mg.present_scaled = !direct;
    /* Display pitch 1024 while the mode fits it (the Voodoo's 2048-byte LFB
     * stride), else the width rounded up to 32 pixels. */
    want = mg.mode.width <= 1024 ? 1024 : (mg.mode.width + 31) & ~31;
    vga_index_save(vga_index);
    if ((base ? vbe_set_mode_keep(&mg.mode, want, &pitch) : vbe_set_mode(&mg.mode, want, &pitch)) < 0 ||
        pitch < mg.mode.width || (pitch & 31)) {
        mg_log(MG_LOG_ERROR, "VBE mode %03x failed (pitch %d)", mg.mode.mode, pitch);
        return FXFALSE;
    }
    vbe_set_zoom(mg.plan.zoom);
    if (base)
        vga_page_set(0);                /* (A0000 into the 256 KB kept) */
    if (!mga.vram_bytes) {
        volatile uint32_t *first = (volatile uint32_t *)mga_fb;
        uint32_t keep0 = base ? first[0] : 0, keep1 = base ? first[1] : 0;
        mga.vram_bytes = mga_probe_vram();
        if (base) {                     /* (the probe's two words in the VGA's memory: put back) */
            first[1] = keep1;
            first[0] = keep0;
        }
    }
    mg.width = w;
    mg.height = h;
    mg.nbuffers = nColBuffers < 2 ? 2 : (nColBuffers > MG_MAX_BUFFERS ? MG_MAX_BUFFERS : nColBuffers);
    mg.has_aux = nAuxBuffers > 0;
    mg.color_format = color_format;
    mg.st.origin = origin_location == GR_ORIGIN_LOWER_LEFT ? GR_ORIGIN_LOWER_LEFT : GR_ORIGIN_UPPER_LEFT;
    bpp_bytes = mg.bpp / 8;
    off = base;
    if (direct) {
        /* The game draws into the display buffers: whole screens of the
         * mode so page flips land on line boundaries (a zoomed mode shows
         * half as many rows, doubled). */
        mg.pitch_px = pitch;
        mg.rw = mg.plan.fit == MGA_FIT_ZOOM ? mg.plan.w : mg.mode.width;
        mg.rh = mg.plan.fit == MGA_FIT_ZOOM ? mg.plan.h : mg.mode.height;
    } else {
        /* Two display buffers, then render buffers at a power-of-two pitch
         * (at least 1024, the Voodoo's stride) that engine_present samples. */
        bytes = (uint32_t)pitch * (uint32_t)bpp_bytes * mg.mode.height;
        mg.disp_pitch_px = pitch;
        mg.disp_off[0] = base;
        mg.disp_off[1] = (base + bytes + 0xFFF) & ~0xFFFu;
        off = (mg.disp_off[1] + bytes + 0xFFF) & ~0xFFFu;
        mg.pitch_px = mga_pow2_pitch(mg.plan.w) < 1024 ? 1024 : mga_pow2_pitch(mg.plan.w);
        mg.rw = mg.plan.w;
        mg.rh = mg.plan.h;
    }
    mg.disp_front = 0;
    bytes = (uint32_t)mg.pitch_px * (uint32_t)bpp_bytes * (uint32_t)mg.rh;
    for (i = 0; i < mg.nbuffers; i++) {
        mg.buf_off[i] = off;
        off = (off + bytes + 0xFFF) & ~0xFFFu;
    }
    /* 32-bit depth keeps W-buffering precise; use it whenever the buffers,
     * a 32-bit aux buffer and a 2 MB texture heap fit (after vga_keep's
     * 256 KB too: off counts from them). */
    zbytes32 = (uint32_t)mg.pitch_px * 4u * (uint32_t)mg.rh;
    if (mg_config.force_z32 >= 0)
        mg.zbits = mg_config.force_z32 ? 32 : 16;
    else
        mg.zbits = mga.vram_bytes >= off + zbytes32 + (2u << 20) ? 32 : 16;
    if (mg.has_aux) {
        mg.aux_off = off;
        off = (off + (uint32_t)mg.pitch_px * (mg.zbits / 8u) * (uint32_t)mg.rh + 0xFFF) & ~0xFFFu;
    }
    mg.heap_off = off;
    mg.heap_end = mga.vram_bytes;
    if (mg.heap_off >= mg.heap_end) {
        if (base && mg.heap_off - base < mg.heap_end)
            mg_log(MG_LOG_ERROR, "not enough VRAM for %d buffers at %dx%d after the 256 KB vga_keep=1 keeps for the "
                   "VGA: they end at %lu KB of %lu, no texture memory left (it fits with vga_keep=0)", mg.nbuffers, w,
                   h, (unsigned long)(mg.heap_off >> 10), (unsigned long)(mga.vram_bytes >> 10));
        else
            mg_log(MG_LOG_ERROR, "not enough VRAM for %d buffers at %dx%d", mg.nbuffers, w, h);
        return FXFALSE;
    }
    tex_heap_init(mg.heap_off, mg.heap_end);
    tex_reset();
    mg.front = 0;
    mg.back = 1;
    mg.render_buffer = GR_BUFFER_BACKBUFFER;
    engine_init(mg.pitch_px, mg.bpp);
    mg.open = 1;
    mg.dirty = ~0u;
    mg.st.clip_x0 = 0; mg.st.clip_y0 = 0; mg.st.clip_x1 = w; mg.st.clip_y1 = h;
    mg_validate();
    if (mg.present_scaled)
        for (i = 0; i < 2; i++)
            clear_buffer(mg.disp_off[i], mg.disp_pitch_px, mg.mode.width, mg.mode.height);
    for (i = 0; i < mg.nbuffers; i++)
        clear_buffer(mg.buf_off[i], mg.pitch_px, mg.rw, mg.rh);
    if (mg.has_aux)
        engine_fill_depth(0, 0, mg.rw, mg.rh, 0);
    mg.dirty = ~0u;
    engine_sync(200000);
    if (mg.present_scaled)
        vbe_set_display_start(mg.disp_off[0], mg.disp_pitch_px * bpp_bytes, mg.bpp);
    else
        vbe_set_display_start(mg.buf_off[mg.front], mg.pitch_px * bpp_bytes, mg.bpp);
    mg_gamma_apply();
    vga_index_restore(vga_index);
    mg.fogcol_valid = 0;
    mg_hooks_install();
    if (base)
        mg_line("MGL-VGAKEEP %lu KB kept for the VGA: display %06lx, buffers %06lx, heap %06lx-%06lx, page=%u",
                (unsigned long)(base >> 10), (unsigned long)(mg.present_scaled ? mg.disp_off[0] : mg.buf_off[mg.front]),
                (unsigned long)mg.buf_off[0], (unsigned long)mg.heap_off, (unsigned long)mg.heap_end, vga_page());
    mg_line("MGL-WINOPEN %dx%d mode=%03x bpp=%d scale=%dx%d pitch=%d buffers=%d aux=%d z%d vram=%u heap=%u "
            "display=%dx%d fit=%s dpitch=%d filter=%s",
            w, h, mg.mode.mode, mg.bpp, mg_hx(w), mg_hy(h), mg.pitch_px, mg.nbuffers, mg.has_aux, mg.zbits,
            mga.vram_bytes, mg.heap_end - mg.heap_off, mg.mode.width, mg.mode.height, mga_fit_name(mg.plan.fit),
            mg.present_scaled ? mg.disp_pitch_px : pitch, mg_config.scale_filter ? "bilinear" : "nearest");
    return FXTRUE;
}

static void win_close(void)
{
    engine_sync(200000);
    mg_warp_stop();
    vbe_set_text_mode();
    mg.open = 0;
    sys_unhook_faults();
    sys_unhook_exit();
    /* engine_resets: the recoveries alone (a timed-out wait, a WARP failure, a fault); load_resets: the soft reset
     * before each load of the WARPs' instruction memories (engine_reset_planned): one at the first triangle of every
     * window that draws any, and one after each recovery (the WARPs start again the loaded way), all of them in
     * engine_resets until 2026-12-29 (every run with triangles showed engine_resets=1); ring= 14 or 15 and wc=2/0: an
     * XMS block's rings write-through (GLOS 2.45 on a CPU without the PAT), by PCI or AGP (docs/g400-warp.md) */
    mg_line("MGL-WINCLOSE frames=%u engine_resets=%lu timeouts=%u warp_tris=%lu warp_failures=%lu kicks=%lu ring=%d/%luK "
            "mem=%s xms=%lx wc=%d/%d fence_stuck=%lu load_resets=%lu", mg.frame,
            (unsigned long)(engine_resets - engine_resets_planned), engine_timeouts, (unsigned long)warp_tris,
            (unsigned long)warp_failures, (unsigned long)warp_dma_kicks, warp_ring_mode, (unsigned long)warp_ring_kb,
            warp_ring_mem == WARP_MEM_XMS ? "xms" : warp_ring_mem == WARP_MEM_DOS ? "dos" : "none",
            (unsigned long)sys_xms_err, warp_wc_status, sys_cache_wc_err, (unsigned long)engine_fence_stuck,
            (unsigned long)engine_resets_planned);
    warp_release();                 /* (rings in an XMS block given back: the next window's sets them up again) */
    if (engine_timeouts)
        mg_line("MGL-TIMEOUT status=%08lx fifo=%08lx dwgsync=%08lx tag=%08lx primaddress=%08lx primend=%08lx "
                "warp0=%08lx warp1=%08lx", (unsigned long)engine_timeout_diag[0], (unsigned long)engine_timeout_diag[1],
                (unsigned long)engine_timeout_diag[2], (unsigned long)engine_timeout_diag[3],
                (unsigned long)engine_timeout_diag[4], (unsigned long)engine_timeout_diag[5],
                (unsigned long)engine_timeout_diag[6], (unsigned long)engine_timeout_diag[7]);
}

static void fault(void)
{
    warp_abort();                   /* (no waiting for a chip that may be stuck) */
    engine_reset();
    warp_release();                 /* (an XMS block's rings given back: the chip stopped above) */
    vbe_set_text_mode();
}

static void exit_restore(void)
{
    engine_sync(200000);
    mg_warp_stop();
    warp_release();
    vbe_set_text_mode();
}

static void sync(void) { engine_sync(200000); }
static int busy(void) { return (MGA_RD32(0x1E14) & (1u << 16)) != 0; }
static int in_vblank(void) { return engine_in_vblank(); }
static unsigned vcount(void) { return engine_vcount(); }
static void set_ramp(const uint8_t ramp[256]) { dac_set_ramp(ramp); }

/* Another buffer than the registers hold (grRenderBuffer between draws: DOS-Ports' Car & Driver draws a menu into the
 * front buffer right after the frame's triangles into the back one): on the G400 family the WARPs may still be setting
 * triangles up, and the new DSTORG, and the clip barrier's zero-length draws at it (engine.c's warp_barrier), would
 * reach them. The DWGSYNC writes the HAL puts before its own draws first (engine_warp_order: none when no WARP
 * triangle is pending), as Linux's DRM does before a clear (86Box's MGA-HAZARD warp-inflight, conformance t03). */
static void target_for(GrBuffer_t b)
{
    mga_target t;
    t.color_off = mg_buffer_offset(b);
    t.z_off = mg.aux_off;
    t.pitch_px = mg.pitch_px;
    t.bpp = mg.bpp;
    t.zbits = mg.zbits;
    if (t.color_off != engine_target->color_off || t.pitch_px != engine_target->pitch_px)
        engine_warp_order();
    engine_set_target(&t);
}

static void validate(void)
{
    if (mg.dirty & MG_DIRTY_TARGET)
        target_for(mg.render_buffer);
    if (mg.dirty & (MG_DIRTY_TARGET | MG_DIRTY_CLIP)) {
        int y0 = mg.st.clip_y0, y1 = mg.st.clip_y1;
        if (mg.st.origin == GR_ORIGIN_LOWER_LEFT) {
            y0 = mg.height - mg.st.clip_y1;
            y1 = mg.height - mg.st.clip_y0;
        }
        engine_set_clip(mg_hx(mg.st.clip_x0), mg_hy(y0), mg_hx(mg.st.clip_x1), mg_hy(y1));
    }
    engine_set_maccess_flags((mg.st.dither == GR_DITHER_DISABLE ? MACCESS_NODITHER : 0) |
                             (mg.fog_on ? MACCESS_FOGEN : 0));
    mg.dirty = 0;
}

static void clear(int x0, int y0, int x1, int y1, GrColor_t color, FxU16 depth)
{
    if (mg.st.color_mask_rgb)
        engine_fill(x0, y0, x1 - x0, y1 - y0, mg.bpp == 32 ? (mg_color_to_argb(color) & 0xFFFFFFu)
                                                           : mg_argb_to_565(mg_color_to_argb(color)));
    if (mg.has_aux && mg.st.depth_mask && mg.st.depth_mode != GR_DEPTHBUFFER_DISABLE)
        engine_fill_depth(x0, y0, x1 - x0, y1 - y0, mg_depth_clear_value(depth));
}

/* Scaled fits: draw render buffer src onto a display buffer (the hidden
 * one, or with to_front the one on screen). The engine's texture and blend
 * registers are overwritten; every draw sets them again. */
static void present(uint32_t src, int to_front)
{
    mga_surface rs, ds;
    rs.off = src; rs.w = mg.rw; rs.h = mg.rh; rs.pitch_px = mg.pitch_px;
    ds.off = mg.disp_off[to_front ? mg.disp_front : 1 - mg.disp_front];
    ds.w = mg.mode.width; ds.h = mg.mode.height; ds.pitch_px = mg.disp_pitch_px;
    FPU_ENTER();
    engine_present(&rs, &ds, mg.plan.dx, mg.plan.dy, mg.plan.dw, mg.plan.dh,
                   mg_config.scale_filter ? MGA_PRESENT_BILINEAR : MGA_PRESENT_NEAREST);
    FPU_LEAVE();
    mg_state_forget();
    mg.dirty |= MG_DIRTY_TARGET | MG_DIRTY_CLIP | MG_DIRTY_RASTER;
}

/* Show what the game drew into the front buffer (scaled fits only: there
 * the front buffer is a render buffer, not the one on screen). */
static void present_front(void)
{
    if (!mg.present_scaled)
        return;
    engine_sync(200000);
    present(mg.buf_off[mg.front], 1);
}

static void swap(int swap_interval)
{
    int i;
    engine_sync(200000);
    PROF_BACK(PROF_G_SWAP);
    if (mg.present_scaled) {
        /* Scale the finished frame into the hidden display buffer; flip
         * that once the engine is done with it. */
        present(mg.buf_off[mg.back], 0);
        PROF_BACK(PROF_G_DRAIN);
        engine_sync(200000);
        PROF_BACK(PROF_G_VSYNC);
        for (i = 0; i < swap_interval; i++)
            engine_vsync_wait(100000);
        PROF_BACK(PROF_G_SWAP);
        mg.disp_front ^= 1;
        vbe_set_display_start(mg.disp_off[mg.disp_front], mg.disp_pitch_px * (mg.bpp / 8), mg.bpp);
    } else {
        PROF_BACK(PROF_G_VSYNC);
        for (i = 0; i < swap_interval; i++)
            engine_vsync_wait(100000);
        PROF_BACK(PROF_G_SWAP);
        vbe_set_display_start(mg.buf_off[mg.back], mg.pitch_px * (mg.bpp / 8), mg.bpp);
    }
}

/* FOGCOL for the current mode: ADD2 drops the fog colour term. */
void mg_fog_emit_color(void)
{
    uint32_t c = (mg.st.fog_mode & GR_FOG_ADD2) ? 0 : (mg_color_to_argb(mg.st.fog_color) & 0xFFFFFF);
    if (mg.fogcol_valid && c == mg.fogcol_hw)
        return;
    fifo_reserve(1);
    MGA_WR32(MGAREG_FOGCOL, c);
    mg.fogcol_hw = c;
    mg.fogcol_valid = 1;
}

/* (texmgr.c's copy, moved: the rows as they are) */
static void tex_write(uint32_t org, const uint16_t *texels, int hw_w, int hw_h)
{
    int y;
    for (y = 0; y < hw_h; y++)
        memcpy((void *)(mg_vram + org + (uint32_t)(y * hw_w * 2)), texels + y * hw_w, (size_t)hw_w * 2);
}

const mg_backend mg_mga_backend = {
    "mga", probe, win_open, win_close, fault, exit_restore, sync, busy, in_vblank, vcount, set_ramp, validate,
    clear, swap, present_front, mga_be_tri, tex_write, 0, 0, 0, 0, 0, NULL, NULL
};
