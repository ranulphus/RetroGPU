/* sis.c - the SiS 6326 device (rg/device.h; docs/sis.md SI3): the SiS layer (hal/src/sis, libsis's
 * calls) behind the device table, on the ViRGE/DX device's model (hal/src/rg/s3.c): a PCI card, modes by the
 * BIOS, flips by the display start.
 *
 * Modes are the BIOS's (VBE with the linear window; the layer opens its windows again after each set) at 8, 15 and
 * 16 bits a pixel: the 2D engine draws all three, the 3D engine 15 and 16 (SISTRI0: no 8-bit 3D), so 8-bit modes
 * offer no depth buffer. A pitch can be asked for (Glide's 1024 pixels): rows of a multiple of 8 bytes under the 2D
 * engine's 4096.
 *
 * Video memory: the display, the 2D engine and the 3D engine's colour and Z writes reach only the low 4 MB, the
 * layer's staging area, Turbo Queue and cursor at its top (from SIS_STAGING_OFF). So colour buffer A at 0, B after
 * it, the depth buffer (Z16 at the colour buffers' pitch, 15 bits used: told as 15) after that, each 4 KB
 * aligned, all under SIS_STAGING_OFF; the texture heap is the upper 4 MB on an 8 MB card whose 8 MB window opens (the 3D engine reads
 * textures there, the CPU writes them through the window), else what is left of the low 4 MB. Opened, both colour
 * buffers are black and the depth buffer at its farthest (SIS_3D_Z_FAR). A swap shows the hidden buffer by the
 * display start (CR0C/0D and SR27[3:0]). With a third colour buffer (rg_open's triple, DOS-GL's unless DGL_TRIPLE=0,
 * after the depth buffer where the low 4 MB has room) a swap without vsync doesn't wait for the retrace: rg/tribuf.h
 * tells from the CRTC's vertical counter (CR1C/CR1D, latched by a read of CR20) which buffer is neither shown nor
 * waiting to be. Without one, a swap waits for the retrace whether or not vsync was asked, so the next frame isn't
 * drawn into the one still on screen (the ViRGE/DX's rule).
 * The hardware cursor's image sits at the layer's own place (SIS_CURSOR_OFF: the chip takes it nowhere else), not
 * at the caller's offset. Its GLOS window is a table of its own (win's window_dev, sis_glwin.c: the windowed-GL
 * plan's W5, docs/glwin-w5.md), so this table's window_ok stays 0. */
#include "rg/device.h"
#include "rg/sis_dev.h"
#include "rg/tribuf.h"
#include "sis/sis6326.h"
#include "sis/regs_sis6326.h"
#include "mga/sys.h"
#include "mga/prof.h"
#include <string.h>

#define ALIGN4K(x) (((x) + 4095u) & ~4095u)
#define MAX_MODES 40
#define LOW_END SIS_STAGING_OFF             /* the buffers' limit: the layer's staging, queue and cursor above */
#define LOW_TEXTURES (256u * 1024u)         /* kept for textures when judging fit, when they must go low */

rg_sis6326_ctx rg_sis6326;
#define st rg_sis6326
static sis_mode cur_mode;
static rg_open hooks;
static int found;                           /* 0 not yet, 1 found, -1 none */
static int mapped, graphics;
static rg_info info;
static rg_mode modes[MAX_MODES];
static sis_mode smodes[MAX_MODES];
static int nmodes;
static uint32_t retrace_us;

static int bytes_of(int bpp) { return bpp == 8 ? 1 : 2; }

/* ---- Finding and modes --------------------------------------------------- */

static int probe(void)
{
    if (found) {
        if (found < 0)
            rg_set_error("no SiS 6326 found");     /* (asked again: the same reason) */
        return found > 0 ? 0 : -1;
    }
    found = -1;
    if (sis_find() != 0) {
        rg_set_error("no SiS 6326 found");
        return -1;
    }
    /* The card taken before its registers or the BIOS's modes are read (GLOS gives a machine's program the card's
       own ports with its first mapping of it), kept for the modes and the open; then the registers judged */
    if (sis_take() != 0) {
        rg_set_error("cannot map the SiS 6326's frame buffer (%08lx) and registers (%08lx)",
                     (unsigned long)sis.fb_phys, (unsigned long)sis.mmio_phys);
        return -1;
    }
    if (!sis_regs_real()) {                 /* (a virtual VGA's still) */
        sis_release();
        rg_set_error("SiS 6326 registers not reachable: %s", sis_virtual_why);
        return -1;
    }
    sis.vram_bytes = sis_vram_size();
    memset(&info, 0, sizeof info);
    info.chip_name = "SiS 6326";
    info.device_id = sis.device_id;
    info.revision = sis.revision;
    info.vram_bytes = sis.vram_bytes;
    info.fb_phys = sis.fb_phys;
    info.mmio_phys = sis.mmio_phys;
    found = 1;
    RG_INFO("DGL-DEVICE %s id=%04x rev=%02x vram=%lu", info.chip_name, info.device_id, info.revision,
            (unsigned long)info.vram_bytes);
    return 0;
}

static void caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = info.vram_bytes;
    c->max_color_bits = 16;
    c->cursor = 1;
}

/* The low 4 MB's room for the buffers (a smaller card's all of it, less the layer's areas) */
static uint32_t low_room(void)
{
    const uint32_t low = info.vram_bytes < SIS6326_LOW_BYTES ? info.vram_bytes : SIS6326_LOW_BYTES;
    return low > SIS6326_LOW_BYTES - LOW_END ? low - (SIS6326_LOW_BYTES - LOW_END) : 0;
}

/* Whether double buffering and a depth buffer fit the low 4 MB (with room for textures there when the card has no
 * upper 4 MB); no depth at 8 bits (the 3D engine doesn't draw them) */
static void judge(rg_mode *d)
{
    const uint32_t colour = ALIGN4K((uint32_t)d->pitch_px * (uint32_t)bytes_of(d->color_bits) * (uint32_t)d->height);
    const uint32_t room = low_room(), keep = info.vram_bytes > SIS6326_LOW_BYTES ? 0u : LOW_TEXTURES;
    d->can_double_buffer = 2u * colour + keep <= room;
    d->max_depth_bits = d->color_bits != 8 && (d->can_double_buffer ? 3u : 2u) * colour + keep <= room ? SIS_3D_DEPTH_BITS
                                                                                                    : 0;
}

static int list_modes(rg_mode *out, int max)
{
    sis_mode all[64];
    int n, i;
    if (probe() != 0)
        return 0;
    if (!nmodes) {
        n = sis_list_modes(all, 64);
        for (i = 0; i < n && i < 64 && nmodes < MAX_MODES; i++) {
            rg_mode d;
            if (all[i].bpp != 8 && all[i].bpp != 15 && all[i].bpp != 16)
                continue;
            if ((uint32_t)all[i].pitch_bytes * all[i].height > low_room() || all[i].pitch_bytes >= 4096)
                continue;                   /* (one buffer must fit the low 4 MB; the 2D engine's pitch) */
            memset(&d, 0, sizeof d);
            d.width = d.display_width = all[i].width;
            d.height = d.display_height = all[i].height;
            d.color_bits = all[i].bpp;
            d.bios_mode = all[i].mode;
            d.pitch_px = all[i].pitch_bytes / bytes_of(all[i].bpp);
            judge(&d);
            smodes[nmodes] = all[i];
            modes[nmodes++] = d;
        }
    }
    for (i = 0; i < nmodes && i < max && out; i++)
        out[i] = modes[i];
    return nmodes;
}

/* ---- Buffers and showing ------------------------------------------------- */

/* Triple buffering (rg/tribuf.h): the third buffer's place (0: none), and the raster line it reads */
static rg_tribuf tri;
static uint32_t third_off;
static void tri_set(uint32_t off) { (void)sis_set_start(off); }

static uint32_t raster_line(void)
{
    uint32_t lo, hi;
    (void)sis_cr_read(0x20);                /* (latches the counters: the data sheet's CR20) */
    lo = sis_cr_read(0x1C);
    hi = sis_cr_read(0x1D) & 7u;
    return hi << 8 | lo;
}

uint32_t rg_sis6326_color_off(int front)
{
    if (!st.double_buffer)
        return st.front_off;
    if (tri.on)
        return front ? rg_tri_front(&tri) : rg_tri_draw(&tri);
    return st.front_is_a == !!front ? st.front_off : st.back_off;
}
#define color_off rg_sis6326_color_off

static int surface(int which, rg_surface *s)
{
    if (!st.active)
        return -1;
    s->off = color_off(which == RG_SURF_FRONT);
    s->pitch_bytes = st.pitch_bytes;
    s->bpp = st.bpp;
    s->width = st.width;
    s->height = st.height;
    return 0;
}

static void draw_buffer(int front) { st.draw_front = front; }

/* (stopped: nothing will finish, so nothing to wait for; the drawing back end brings it back or ends the program) */
static int idle(void) { return !mapped || sis_dead || sis_idle(); }

static int sync(void)
{
    if (!mapped)
        return 0;
    if (sis_sync(500000) != 0)
        return -1;
    if (hooks.on_sync)
        hooks.on_sync();
    return 0;
}

static int swap(int vsync)
{
    uint32_t show, t0;
    if (!st.active || !st.double_buffer)
        return 0;
    if (tri.on && !vsync) {                 /* (the start written by tribuf, the retrace not waited for) */
        const int o = PROF_SWITCH(PROF_FLIP);
        t0 = sys_time_us();
        (void)rg_tri_flip(&tri);
        retrace_us += sys_time_us() - t0;   /* (its waits for the visible area: tribuf.c's visible, settle) */
        PROF_BACK(o);
        return RG_SWAP_TARGET;
    }
    /* (two buffers: the retrace waited for whether or not vsync was asked; the file's head) */
    show = tri.on ? rg_tri_flip_wait(&tri) : st.front_is_a ? st.back_off : st.front_off;
    t0 = sys_time_us();
    if (hooks.wait)
        hooks.wait();
    {
        const int o = PROF_SWITCH(PROF_FLIP);
        (void)sis_set_start(show);          /* (the start first, then the retrace: the ViRGE/DX's order) */
        (void)PROF_SWITCH(PROF_VSYNC);
        (void)sis_vsync_wait(100000);
        PROF_BACK(o);
    }
    retrace_us += sys_time_us() - t0;
    st.front_is_a = !st.front_is_a;
    return RG_SWAP_TARGET;
}

static int present_front(void) { return 0; }   /* (no scaled modes) */

/* ---- 2D and the cursor (the SiS layer's) --------------------------------- */

static void target(const rg_surface *s)
{
    sis_set_target(s->off, s->pitch_bytes, s->bpp);
    sis_set_clip(0, 0, s->width, s->height);
}

static void copy_from(const rg_surface *src, int sx, int sy, int dx, int dy, int w, int h)
{
    sis_copy_from(src->off, src->pitch_bytes, sx, sy, dx, dy, w, h);
}

static void mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, int flags)
{
    sis_mono(x, y, w, h, bits, stride, fg, bg, (flags & RG_MONO_TRANSPARENT) ? SIS_MONO_TRANSPARENT : 0u);
}

static int cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    (void)off;                              /* (the chip's place for it: the file's head) */
    return sis_cursor_load(SIS_CURSOR_OFF, and_mask, xor_mask);
}

/* ---- Opening and closing ------------------------------------------------- */

/* Why the engine stopped, with what its registers read and how long the wait ran (polls; the clock's time) */
static void dead_error(void)
{
    rg_set_error("the SiS 6326's engine: %s (82AA %04x, 8284 %08lx, TSTATUS %08lx; %lu polls, %lu us)", sis_dead_why,
                 (unsigned)sis_dead_status, (unsigned long)sis_dead_dst, (unsigned long)sis_dead_tstatus,
                 (unsigned long)sis_dead_polls, (unsigned long)sis_dead_us);
}

static int open_screen(const rg_open *o, rg_opened *out)
{
    int bpp = o->color_bits ? o->color_bits : 16, i;
    uint32_t colour, end;
    rg_surface s;
    if (probe() != 0)
        return -1;
    list_modes(NULL, 0);
    for (i = 0; i < nmodes; i++)
        if (modes[i].width == o->width && modes[i].height == o->height && modes[i].color_bits == bpp)
            break;
    if (i == nmodes) {
        rg_set_error("no usable %dx%dx%d mode on this card (8, 15 and 16 bits only)", o->width, o->height, bpp);
        return -1;
    }
    memset(&st, 0, sizeof st);
    hooks = *o;
    cur_mode = smodes[i];
    st.width = o->width;
    st.height = o->height;
    st.bpp = bpp;
    st.pitch_bytes = smodes[i].pitch_bytes;
    if (o->pitch_px > 0 && o->pitch_px * bytes_of(bpp) != st.pitch_bytes) {
        /* (a pitch asked for, Glide's 1024 pixels: CR13 and SR0A[7:4] after the BIOS's set) */
        const int want = o->pitch_px * bytes_of(bpp);
        if (o->pitch_px < st.width || (want & 7) || want >= 4096) {
            rg_set_error("a pitch of %d pixels at %dx%dx%d: rows are multiples of 8 bytes, at least the width, under "
                         "4096 bytes", o->pitch_px, o->width, o->height, bpp);
            return -1;
        }
        st.pitch_bytes = want;
        RG_INFO("DGL-SIS6326 pitch %d px: the BIOS's %d", o->pitch_px, smodes[i].pitch_bytes / bytes_of(bpp));
    }
    st.double_buffer = o->double_buffer != 0;
    st.depth_bits = o->depth_bits && bpp != 8 ? SIS_3D_DEPTH_BITS : 0;     /* (Z16 holding 15 bits: SISTRI0) */
    tri.on = 0, third_off = 0;
    colour = ALIGN4K((uint32_t)st.pitch_bytes * (uint32_t)st.height);
    st.front_off = 0;
    st.back_off = st.double_buffer ? colour : 0;
    st.z_off = st.depth_bits ? (st.double_buffer ? 2u : 1u) * colour : 0;
    end = (st.double_buffer ? 2u : 1u) * colour + (st.depth_bits ? colour : 0u);
    if (end > low_room()) {
        rg_set_error("%dx%dx%d with these buffers needs %lu bytes of the low 4 MB; %lu are free", st.width, st.height,
                     bpp, (unsigned long)end, (unsigned long)low_room());
        return -1;
    }
    if (!mapped) {
        const int m = sis_map();
        if (m != 0) {
            if (m == -2)
                rg_set_error("SiS 6326 registers not reachable: %s", sis_virtual_why);
            else
                rg_set_error("cannot map the SiS 6326's frame buffer and registers");
            return -1;
        }
        mapped = 1;
    }
    graphics = 1;                           /* (about to leave text mode) */
    if (sis_set_mode(&cur_mode) != 0) {
        rg_set_error("VBE mode %03x failed", cur_mode.mode);
        return -1;                          /* (the caller closes: the screen goes back) */
    }
    if (sis_found_fixed[0])
        RG_WARN("DGL-SIS6326 registers an earlier program left (killed mid-run?) set as the BIOS's text mode has them: "
                "%s", sis_found_fixed);
    if (sis_found_stuck == 2)               /* (an earlier program's leaving, brought back: recover.c) */
        RG_WARN("DGL-SIS6326 the 2D engine was stuck before this program used it (82AA %04x, 8284 %08lx): it came "
                "back by %s", (unsigned)sis_stuck_state.cmd, (unsigned long)sis_stuck_state.dst, sis_recovered_by);
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-contains-nul"
#endif
    if (sis_dead) {
        if (sis_found_stuck == 1)
            rg_set_error("the SiS 6326's 2D engine was stuck before this program (82AA %04x, 8284 %08lx); no recovery "
                         "step worked: SISRESET.EXE, else a power cycle" MGA_NUL10 MGA_NUL10 MGA_NUL10 MGA_NUL10
                         MGA_NUL10 MGA_NUL10 MGA_NUL10 MGA_NUL10 MGA_NUL10 "\0\0\0\0\0",
                         (unsigned)sis_stuck_state.cmd, (unsigned long)sis_stuck_state.dst);
                                            /* (140 characters: rg_error's 160; padded to the size it had, mga/types.h) */
        else
            dead_error();
        return -1;
    }
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    if (st.pitch_bytes != cur_mode.pitch_bytes && sis_set_pitch(st.pitch_bytes) != 0) {
        rg_set_error("the pitch of %d bytes was refused", st.pitch_bytes);
        return -1;
    }
    /* The texture heap: the upper 4 MB through the 8 MB window, else the low 4 MB's rest */
    st.upper = sis.fb_bytes >= SIS6326_LOW_BYTES * 2u && sis_open_upper();
    /* A third colour buffer after the depth buffer, for swaps without the retrace (rg/tribuf.h), where the low 4 MB
       has room for it: with the upper 4 MB for textures, any room; without, where half the low 4 MB's textures stay
       (the TNT2's rule). Only if the CRTC's line moves (tribuf measures a frame by it first: up to ~0.3 s). */
    if (st.double_buffer && o->triple && bpp != 8) {
        const uint32_t c = ALIGN4K(end), end3 = c + colour;
        if (end3 <= low_room() && (st.upper || 2u * (low_room() - end3) >= low_room() - c)) {
            if (rg_tri_init(&tri, st.front_off, st.back_off, c, st.height, raster_line, tri_set) == 0)
                third_off = c, end = end3;
            else
                RG_ERR("DGL-TRIPLE off (the CRTC's line didn't move as a frame's should)");
        }
        tri.on = third_off != 0;
    }
    if (st.upper) {
        st.heap_off = SIS6326_LOW_BYTES;
        st.heap_end = sis.fb_bytes;
    } else {
        st.heap_off = ALIGN4K(end);
        st.heap_end = low_room();
    }
    if (o->heap_kb && st.heap_off + o->heap_kb * 1024u < st.heap_end)
        st.heap_end = st.heap_off + o->heap_kb * 1024u;
    /* ... and beside the upper 4 MB the low 4 MB's rest (2 MB at 640x480x16 with two buffers and Z: GLBENCH's Toy
       Town on 39eb33a needed more than the upper 4 MB, evicting and writing its textures again every frame) */
    st.low_heap_off = st.low_heap_end = 0;
    if (st.upper && !o->heap_kb && ALIGN4K(end) + 0x10000u <= low_room())
        st.low_heap_off = ALIGN4K(end), st.low_heap_end = low_room();
    st.active = 1;
    /* Everything clear: both colour buffers black, depth at its farthest; then the first buffer shown (8284 D31 an
       earlier program's 3D drawing left cleared first: recover.c) */
    (void)sis_ece_flush();
    st.front_is_a = 1;
    for (i = 0; i < (third_off ? 3 : st.double_buffer ? 2 : 1); i++) {
        s.off = i == 2 ? third_off : i ? st.back_off : st.front_off;
        s.pitch_bytes = st.pitch_bytes, s.bpp = st.bpp, s.width = st.width, s.height = st.height;
        target(&s);
        sis_fill(0, 0, st.width, st.height, 0);
    }
    if (st.depth_bits) {
        s.off = st.z_off, s.pitch_bytes = st.pitch_bytes, s.bpp = st.bpp, s.width = st.width, s.height = st.height;
        target(&s);
        sis_fill(0, 0, st.width, st.height, SIS_3D_Z_FAR);
    }
    if (sis_sync(500000) != 0) {
        dead_error();
        return -1;
    }
    (void)sis_set_start(st.front_off);
    RG_INFO("DGL-SIS6326 %dx%dx%d pitch %d: A %06lx B %06lx Z %06lx C %06lx, textures %06lx..%06lx (%s) and "
            "%06lx..%06lx", st.width, st.height, st.bpp, st.pitch_bytes, (unsigned long)st.front_off,
            (unsigned long)st.back_off, (unsigned long)st.z_off, (unsigned long)third_off,
            (unsigned long)st.heap_off, (unsigned long)st.heap_end,
            st.upper ? "the upper 4 MB" : "the low 4 MB", (unsigned long)st.low_heap_off,
            (unsigned long)st.low_heap_end);
    memset(out, 0, sizeof *out);
    out->width = st.width;
    out->height = st.height;
    out->pitch_px = st.pitch_bytes / bytes_of(bpp);
    out->double_buffer = st.double_buffer;
    out->depth_bits = st.depth_bits;
    out->color_bits = st.bpp;
    out->vsync = o->vsync != 0;
    out->mem_start = st.heap_off;
    out->mem_end = st.heap_end;
    out->vram_bytes = sis.vram_bytes;
    out->display_width = st.width;
    out->display_height = st.height;
    out->fit = "native";
    return 0;
}

/* Every way out: 3D off, the cursor hidden, then the layer's own way back (the engine idled, the BIOS's text mode,
 * every register it changed as found) */
/* recover.c's steps, each said */
static void recover_line(int n, const sis_engine_state *b, const sis_engine_state *a, int idle)
{
    RG_WARN("DGL-SIS6326 recovery step %d, %s: 8284 %08lx -> %08lx, 82AA %04x -> %04x: %s", n, sis_recover_steps[n],
            (unsigned long)b->dst, (unsigned long)a->dst, (unsigned)b->cmd, (unsigned)a->cmd,
            idle ? "idle" : "still busy");
}

static void close_dev(void)
{
    if (!graphics)
        return;
    graphics = 0;
    st.active = 0;
    if (third_off)                          /* (always said: RG_INFO is compiled out of release builds) */
        RG_ERR("DGL-TRIPLE on frame_us=%lu lines=%d top_waits=%u overtaken=%u late=%u", (unsigned long)tri.frame_us,
               tri.lines, tri.waits, tri.overtaken, tri.late);
    tri.on = 0, third_off = 0;
    if (mapped && sis.mode_bpp && (sis_dead || !sis_engine_settled(200000))) {
        /* (never leave the next program a stuck engine without trying: recover.c; said either way) */
        sis_engine_state s;
        int n;
        sis_engine_read(&s);
        RG_WARN("DGL-SIS6326 the engine is stuck at close (%s; 82AA %04x, 8280 %08lx, 8284 %08lx, TSTATUS %08lx): "
                "trying the recovery steps", sis_dead ? sis_dead_why : "busy", (unsigned)s.cmd, (unsigned long)s.src,
                (unsigned long)s.dst, (unsigned long)s.tstatus);
        n = sis_recover(recover_line);
        if (n >= 0)
            RG_WARN("DGL-SIS6326 the engine came back by %s", sis_recover_steps[n]);
        else
            RG_WARN("DGL-SIS6326 the engine stays stuck: the next program will find it so (SISRESET, or a power "
                    "cycle)");
    }
    if (mapped) {
        sis_3d_end();
        if (!sis_dead)
            sis_cursor_show(0);
        sis_unmap();
        mapped = 0;
        if (!sis_restore_ok)
            RG_WARN("DGL-SIS6326 not every register read back as found: %s", sis_restore_why);
    }
}

static int window_ok(void) { return 0; }
static int window_modes(rg_mode *out, int max) { (void)out; (void)max; return 0; }
static int open_glos(const rg_open *o, rg_opened *out) { (void)o; (void)out; return 1; }

/* ---- Reading and diagnostics -------------------------------------------- */

/* The buffer's pixels as RGBA8 (bit replication to 8 bits; 8 bits a pixel as grey, the palette unknown here), rows
 * top down from (x, y); outside the buffer black. */
static int read_px(int front, int x, int y, int w, int h, uint8_t *rgba, int stride)
{
    const volatile uint8_t *fb;
    int i, j, bpb = bytes_of(st.bpp);
    if (!st.active)
        return -1;
    fb = sis.fb + color_off(front);
    for (j = 0; j < h; j++, rgba += stride) {
        int sy = y + j;
        uint8_t *p = rgba;
        if ((j & 15) == 15 && hooks.yield)
            hooks.yield();
        for (i = 0; i < w; i++, p += 4) {
            int sx = x + i;
            unsigned r = 0, g = 0, b = 0;
            if (sx >= 0 && sx < st.width && sy >= 0 && sy < st.height) {
                const volatile uint8_t *q = fb + (uint32_t)sy * (uint32_t)st.pitch_bytes + (uint32_t)sx * (uint32_t)bpb;
                if (st.bpp == 8) {
                    r = g = b = q[0];
                } else {
                    unsigned c = q[0] | (unsigned)q[1] << 8;
                    if (st.bpp == 15) {
                        r = (c >> 10) & 31, g = (c >> 5) & 31, b = c & 31;
                        r = (r << 3) | (r >> 2), g = (g << 3) | (g >> 2), b = (b << 3) | (b >> 2);
                    } else {
                        r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
                        r = (r << 3) | (r >> 2), g = (g << 2) | (g >> 4), b = (b << 3) | (b >> 2);
                    }
                }
            }
            p[0] = (uint8_t)r, p[1] = (uint8_t)g, p[2] = (uint8_t)b, p[3] = 255;
        }
    }
    return 0;
}

static void get_info(rg_info *i)
{
    *i = info;
    i->display_width = st.active ? st.width : 0;
    i->display_height = st.active ? st.height : 0;
    i->picture_width = st.active ? st.width : 0;
    i->picture_height = st.active ? st.height : 0;
    i->fit = st.active ? "native" : NULL;
}

/* (DOS-GL's DGL-STAT asks once a second: the layer's counters since then beside it, a DGL-SIS6326 line) */
static void get_stats(rg_stats *s)
{
    static uint32_t t_last, tris0, waits0, polls0, clocks0, retrace0, stray0, flush0;
    const uint32_t now = sys_time_us();
    memset(s, 0, sizeof *s);
    s->retrace_us = retrace_us;
    s->timeouts = sis_dead ? 1u : 0u;
    if (st.active && now - t_last >= 900000u) {
        RG_ERR("DGL-SIS6326 tris=%lu queue_waits=%lu polls=%lu clock_reads=%lu retrace_ms=%lu stray_d31=%lu "
               "d31_flushes=%lu (since the last)", (unsigned long)(sis_3d_triangles - tris0),
               (unsigned long)(sis_3d_queue_waits - waits0), (unsigned long)(sis_wait_polls - polls0),
               (unsigned long)(sis_wait_clocks - clocks0), (unsigned long)((retrace_us - retrace0) / 1000),
               (unsigned long)(sis_ece_stray - stray0), (unsigned long)(sis_ece_flushes - flush0));
        stray0 = sis_ece_stray, flush0 = sis_ece_flushes;
        t_last = now, tris0 = sis_3d_triangles, waits0 = sis_3d_queue_waits, polls0 = sis_wait_polls;
        clocks0 = sis_wait_clocks, retrace0 = retrace_us;
    }
}

static void crash_lines(void)
{
    if (sis_dead) {
        dead_error();
        RG_ERR("DGL-SIS6326 the engine stopped: %s", rg_error());
    }
}

const rg_device rg_sis6326_device = {
    .name = "sis",
    .probe = probe,
    .caps = caps,
    .modes = list_modes,
    .open = open_screen,
    .window_ok = window_ok,
    .window_modes = window_modes,
    .open_glos = open_glos,
    .close = close_dev,
    .swap = swap,
    .present_front = present_front,
    .draw_buffer = draw_buffer,
    .surface = surface,
    .target = target,
    .clip = sis_set_clip,
    .fill = sis_fill,
    .copy = sis_copy,
    .copy_from = copy_from,
    .image = sis_image,
    .mono = mono,
    .cursor_load = cursor_load,
    .cursor_colours = sis_cursor_colours,       /* (0xRRGGBB: 6 bits a gun at any depth) */
    .cursor_show = sis_cursor_show,
    .cursor_move = sis_cursor_move,
    .idle = idle,
    .sync = sync,
    .read = read_px,
    .info = get_info,
    .stats = get_stats,
    .crash = crash_lines,
#if !defined(__WATCOMC__)
    .win = &rg_sis_win,
#endif
};
