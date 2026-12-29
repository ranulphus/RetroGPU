/* 3dlabs.c - the 3Dlabs Permedia 2 device (rg/device.h; docs/3dlabs.md PM3): the Permedia 2 layer (hal/src/3dlabs,
 * lib3dlabs's calls) behind the device table, on the SiS 6326 device's model (hal/src/rg/sis.c on its branch): a
 * PCI card, flips by the display start.
 *
 * Modes are the layer's own (its VGA BIOS has only 8-bit banked modes: PM0): the timing generator, the pixel PLL and
 * the RAMDAC, VESA DMT's 60 Hz timings, 640x480 and 800x600 at 8, 16 and 32 bits where they fit the 4 MB (1024x768 the
 * layer can set, but no run has shown it yet). 8-bit modes offer no depth buffer: the layer's 3D draws 16 and 32. A
 * pitch can be asked for (Glide's 1024 pixels) when it is one of TI's widths.
 *
 * Video memory: colour buffer A at 0, B after it, the localbuffer (Z16, or Z15 and a one-bit stencil when stencil is
 * asked for) after that at the same pitch in pixels, each 4 KB aligned; with the async swap a 4 KB page for its fence;
 * the texture heap is the rest of the 4 MB. Opened, both colour buffers are black and the localbuffer at its farthest.
 *
 * A swap queues the flip in the command stream (SuspendUntilFrameBlank with ScreenBase's value: the chip finishes the
 * frame, waits for the blank, shows the buffer, and holds later frame-buffer writes until then), so the host never
 * waits for the blank and two buffers are enough: nothing is drawn into the one on screen. Whether or not vsync was
 * asked (no third buffer). With the input DMA on, the swap is async (async_swap; DGL_PM2_ASYNC=0 off): one-pixel
 * fills write the swap's serials into the fence page (pm2_3d_fence) - "drawn" after the frame's last write, "shown"
 * after its flip - and the host reads them there (never the output FIFO, and at the card's pace: the shown slot
 * only around each blank, by LineCount) for frames_done (frames drawn: texture reuse; frames_wait when texture memory
 * is short) and for one frame of lag (a swap waits until the frame before it is shown), so the front end doesn't
 * drain the card each frame. Vsync off (as GL asks; with the DMA): no flip in the stream, the host writes ScreenBase
 * once the frame is drawn, and the chip never waits for a blank (the next frame may show half drawn until the blank,
 * as vsync off does). DGL_PM2_SWAP=host: the host's flip after a Sync (no async).
 *
 * The memory clock: 75 MHz by default on the CT6610 it's proven on, 83 when asked (DGL_PM2_MCLK; 0 or 50 keeps the
 * power-on 50.11 MHz), put back at every close; a clock found raised by a program that never put it back is put back
 * first (DGL_PM2_MCLK_FIX=0: refused instead, as before). The cursor is the RAMDAC's own (its image in the RAMDAC,
 * not at the caller's offset). Its GLOS window is pm2_glwin.c's table (rg_pm2_win's window_dev, W5). The close checks
 * the engine (pm2_close) and puts everything back as the probes do (pm2_text_mode), saying what didn't come back. */
#include "rg/device.h"
#include "rg/3dlabs_dev.h"
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "mga/sys.h"
#if !defined(__WATCOMC__)
#include "rg/glos.h"                        /* (rg_glos_present: rg_pm2_glos_screen) */
#include <stdio.h>
#include <stdlib.h>
#endif
#include <string.h>

#define ALIGN4K(x) (((x) + 4095u) & ~4095u)
#define MAX_MODES 8
#define TEXTURE_RESERVE (256u * 1024u)      /* kept for textures when judging fit */

rg_pm2_ctx rg_pm2;
int rg_pm2_mclk_mhz = -1;
#define st rg_pm2
static struct pm2_mode cur;
static rg_open hooks;
static int found;                           /* 0 not yet, 1 found, -1 none, RG_PROBE_STOP its VGA off */
static int first_frame, host_flip;          /* (the output off until the first frame's flip; DGL_PM2_SWAP=host) */
static int mapped, graphics;
static rg_info info;
static rg_mode modes[MAX_MODES];
static int nmodes;
static uint32_t retrace_us;
/* The async swap's fences (swap, async_swap, frames_done, frames_wait): a page in video memory (0 none) with two
   slots, each its own serials - shown (+0: after a frame's flip, held by the chip until the blank) and drawn (+8: after
   the frame's last write, before its flip); whether the first frame's check read them back (fence_ok); the async
   swaps' fences by their count (the front end counts async swaps only); the frame before's, for the lag, and with
   vsync off its flip still to make (the host's ScreenBase write once it is drawn). drawn_on: DGL_PM2_DRAWN (1: the
   drawn fence every frame, texture reuse by frames drawn); poll_tight: DGL_PM2_FENCE_POLL=tight (4f1f034's loop). */
#define SLOT_SHOWN 0
#define SLOT_DRAWN 1
static pm2_fences fences[2];
static uint32_t fence_off, async_n, async_ser[4], fence_timeouts, lag_waits, fence_reads, frame_waits, host_flips;
static uint8_t async_slot[4];
static int fence_on, fence_ok, async_armed, drawn_on, poll_tight;
static struct {
    uint32_t shown, drawn, show_off;
    int flip_due;
} prev;

static int bytes_of(int bpp) { return bpp / 8; }

/* ---- Finding and modes --------------------------------------------------- */

static int probe(void)
{
    uint8_t was, seen;
    if (found) {
        if (found < 0)
            rg_set_error("no usable Permedia 2");  /* (asked again: the same reason) */
        if (found == RG_PROBE_STOP)
            rg_set_error("the Permedia 2's VGA is off (ChipConfig): nothing is opened");
        return found == RG_PROBE_STOP ? RG_PROBE_STOP : found > 0 ? 0 : -1;
    }
    found = -1;
    if (pm2_find() != 0) {
        rg_set_error("no Permedia 2 found");
        return -1;
    }
    /* (the two reasons below within rg_error's 160 bytes, 149 and 141 characters at most, each literal padded to the
       size it had: mga/types.h's MGA_NUL10) */
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-contains-nul"
#endif
    if (pm2_map() != 0) {
        rg_set_error("cannot map the Permedia 2 at %02x:%02x.0 (regs %08lx, FB %08lx, cmd %04x): %s" MGA_NUL10 MGA_NUL10
                     "\0\0", pm2.bus, pm2.dev, (unsigned long)pm2.r0_phys, (unsigned long)pm2.fb_phys,
                     pm2.pci_command, pm2_map_why());
        RG_ERR("DGL-PM2 %s", rg_error());
        return -1;
    }
    if (!pm2_vga_on()) {                    /* (left in a mode by a killed program: no BIOS call can reach it) */
        rg_set_error("the Permedia 2's VGA is off (ChipConfig %08lx), as a killed program leaves it: no BIOS call "
                     "made (it would hang); switch the PC off and on" MGA_NUL10 MGA_NUL10 MGA_NUL10 MGA_NUL10 MGA_NUL10
                     "\0\0\0\0\0\0\0\0\0", (unsigned long)pm2_chip_config());
        RG_ERR("DGL-ERR pm2: %s", rg_error());
        pm2_unmap();
        found = RG_PROBE_STOP;
        return RG_PROBE_STOP;
    }
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
    if (!pm2_ports_real(&was, &seen)) {     /* (a virtual VGA: GLOS's NDOS machine for an unmarked program) */
        rg_set_error("Permedia 2 registers not reachable: the VGA's ports are virtual (port 3C8h's write didn't "
                     "reach the RAMDAC: %02x read %02x)", was ^ 0xA5u, seen);
        RG_ERR("DGL-PM2 %s", rg_error());
        pm2_unmap();
        return -1;
    }
    mapped = 1;
    memset(&info, 0, sizeof info);
    info.chip_name = pm2.vendor == PM2_PCI_VENDOR_TI ? "Permedia 2 (TI TVP4020)" : "Permedia 2";
    info.device_id = pm2.device_id;
    info.revision = pm2.revision;
    info.vram_bytes = pm2.vram_bytes;
    info.fb_phys = pm2.fb_phys;
    info.mmio_phys = pm2.r0_phys;
    info.fifo_depth = 256;
    found = 1;
    RG_INFO("DGL-DEVICE %s id=%04x rev=%02x vram=%lu", info.chip_name, info.device_id, info.revision,
            (unsigned long)info.vram_bytes);
    return 0;
}

#if !defined(__WATCOMC__)
/* (W5 step 8, docs/glwin-w5.md) The probe's stop (its VGA off) under GLOS, for a full-screen open (DOS-GL's
 * dgl_glos_screen: dglInit's and dglEnumModes' full-screen paths, never a window's, and once: it asks the chooser).
 * GLOS draws its desktop in its own modes with the card's VGA off, and a program started full screen from it
 * (DGL_FULLSCREEN=1, its window mark: a glw=1 session) has no take and no text mode yet. So INT 10h 0003h, which
 * GLOS's display_quiet takes: the session full screen (the take), GLOS's text mode with the Permedia 2's own text
 * return (the VGA on), the PCI command put back, then the BIOS's mode 3. The VGA read again: on, `found` forgotten
 * and 1 (the caller forgets the choice's stop and chooses again: the probe finds the card as on plain DOS); still off,
 * the refusal's reason set and said and -1 (the caller stops the choice for good with it); 0, nothing asked, without
 * GLOS (plain DOS, where that INT 10h is the hang: never made) or without that stop. A card that no longer maps is
 * the probe's to say. No call of the chooser's here: Glide's host replay builds this file without device.c. Cold,
 * its strings in the cold data, no state of its own: no other code or data moves. */
RG_COLD_ONCE int rg_pm2_glos_screen(void)
{
    sys_rmregs r;
    uint32_t cc;
    if (found != RG_PROBE_STOP || !rg_glos_present())
        return 0;
    RG_WARN(MGA_COLD_STR("DGL-PM2 VGA off under GLOS: asked GLOS for full screen (INT 10h 0003h)"));
    memset(&r, 0, sizeof r);
    r.eax = 0x0003;
    sys_rm_int(0x10, &r);
    if (pm2_find() == 0 && pm2_map() == 0) {
        cc = pm2_chip_config();
        pm2_unmap();
        if (!(cc & PM2_CC_VGA_ENABLE)) {
            rg_set_error(MGA_COLD_STR("the Permedia 2's VGA is still off after INT 10h 0003h (ChipConfig %08lx): "
                                      "GLOS didn't switch to full screen (its text mode); nothing opened"),
                         (unsigned long)cc);            /* (142 characters: rg_error's 160) */
            RG_ERR(MGA_COLD_STR("DGL-ERR pm2: %s"), rg_error());
            return -1;
        }
    }
    found = 0;
    return 1;
}
#endif

static void caps(rg_caps *c)
{
    memset(c, 0, sizeof *c);
    c->vram_bytes = info.vram_bytes;
    c->max_color_bits = 32;
    c->cursor = 1;
}

static uint32_t colour_bytes(const rg_mode *d)
{
    return ALIGN4K((uint32_t)d->pitch_px * (uint32_t)bytes_of(d->color_bits) * (uint32_t)d->height);
}

static uint32_t lb_bytes(int pitch_px, int height) { return ALIGN4K((uint32_t)pitch_px * 2u * (uint32_t)height); }

/* Whether double buffering and a localbuffer fit the 4 MB with room for textures; no depth at 8 bits */
static void judge(rg_mode *d)
{
    const uint32_t colour = colour_bytes(d), z = lb_bytes(d->pitch_px, d->height), room = info.vram_bytes;
    d->can_double_buffer = 2u * colour + TEXTURE_RESERVE <= room;
    d->max_depth_bits = d->color_bits != 8 && (d->can_double_buffer ? 2u : 1u) * colour + z + TEXTURE_RESERVE <= room
                        ? 16 : 0;
}

static int list_modes(rg_mode *out, int max)
{
    static const int sizes[2][2] = { { 640, 480 }, { 800, 600 } }, depths[3] = { 8, 16, 32 };
    int i, j;
    if (probe() != 0)
        return 0;
    if (!nmodes)
        for (i = 0; i < 2; i++)
            for (j = 0; j < 3 && nmodes < MAX_MODES; j++) {
                struct pm2_mode m;
                rg_mode d;
                if (pm2_mode_plan((unsigned)sizes[i][0], (unsigned)sizes[i][1], (unsigned)depths[j], 60,
                                  info.vram_bytes, &m, NULL) != 0)
                    continue;
                memset(&d, 0, sizeof d);
                d.width = d.display_width = sizes[i][0];
                d.height = d.display_height = sizes[i][1];
                d.color_bits = depths[j];
                d.pitch_px = (int)m.pitch_px;
                judge(&d);
                if (colour_bytes(&d) + TEXTURE_RESERVE > info.vram_bytes)
                    continue;
                modes[nmodes++] = d;
            }
    for (i = 0; i < nmodes && i < max && out; i++)
        out[i] = modes[i];
    return nmodes;
}

/* ---- Buffers and showing ------------------------------------------------- */

uint32_t rg_pm2_color_off(int front)
{
    if (!st.double_buffer)
        return st.front_off;
    return st.front_is_a == !!front ? st.front_off : st.back_off;
}
#define color_off rg_pm2_color_off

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
static int idle(void) { return !mapped || pm2_dead || pm2_idle(); }

/* (a slot of the fence page: the serial the chip wrote last, 16 or 32 bits as the mode) */
static uint32_t fence_read(int slot)
{
    const volatile uint8_t *p = pm2.fb + fence_off + 8u * (uint32_t)slot;
    fence_reads++;
    return st.bpp == 16 ? *(const volatile uint16_t *)p : *(const volatile uint32_t *)p;
}

static void fence_write(int slot, uint32_t v)  /* (by the CPU: the engine idle) */
{
    volatile uint8_t *p = (volatile uint8_t *)pm2.fb + fence_off + 8u * (uint32_t)slot;
    if (st.bpp == 16)
        *(volatile uint16_t *)p = (uint16_t)v;
    else
        *(volatile uint32_t *)p = v;
}

/* One look at a slot (read only while one of its fences is outstanding): its serial done */
static uint32_t fence_look(int slot)
{
    pm2_fences *f = &fences[slot];
    uint32_t d;
    if (!fence_on || f->done == f->issued)
        return f->done;
    d = pm2_fence_extend(f, fence_read(slot), st.bpp == 16 ? 16 : 32);
    if (d != f->done)
        pm2_fence_advance(f, d, sys_time_us());
    return f->done;
}

static int passed(int slot, uint32_t serial) { return (int32_t)(fences[slot].done - serial) >= 0; }

static void fences_all_done(void)
{
    const uint32_t now = sys_time_us();
    pm2_fence_advance(&fences[SLOT_SHOWN], fences[SLOT_SHOWN].issued, now);
    pm2_fence_advance(&fences[SLOT_DRAWN], fences[SLOT_DRAWN].issued, now);
}

/* Until a slot's serial has passed, at the card's pace: the shown slot read once 64 polls after each blank starts and
   again as the blank ends (it changes only there: LineCount, a register, polled meanwhile), the drawn slot every 128
   polls of a register - the chip's memory not read in a tight loop while it draws (t28/t29: frames of three periods
   for a chip's 31 ms). The DMA's waiting words sent meanwhile, an idle engine taken as all done, the wait hook about
   once a millisecond; timeout_us without it, a Sync settles it. 1 waited, 0 passed already. DGL_PM2_FENCE_POLL=tight:
   the slot read every poll (4f1f034). */
static int fence_wait(int slot, uint32_t serial, uint32_t timeout_us)
{
    pm2_wait w = { 0, 0, 0 };
    pm2_fence_pace pace = { 0, 0, 0 };
    const uint32_t vb = cur.vb_end, idle_every = poll_tight ? 63u : 4095u;
    const int shown = slot == SLOT_SHOWN && vb;
    if (!fence_on || passed(slot, serial) || (int32_t)(fence_look(slot) - serial) >= 0)
        return 0;
    pace.was_blank = shown && (pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu) < vb;
    for (;;) {
        const int blank = shown && !poll_tight && (pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu) < vb;
        pm2_dma_poke();
        if (pm2_fence_pace_look(&pace, shown, blank, poll_tight) && (int32_t)(fence_look(slot) - serial) >= 0)
            return 1;
        if ((pace.n & idle_every) == 0 && pm2_idle()) {
            fences_all_done();
            return 1;
        }
        if (hooks.wait && (pace.n & 511u) == 0)
            hooks.wait();
        if (pm2_wait_over(&w, timeout_us, PM2_POLLS_PER_US * (timeout_us / 5u))) {
            fence_timeouts++;
            if (pm2_sync(500000u) == 0)
                fences_all_done();
            return 1;
        }
    }
}

static int sync(void)
{
    if (!mapped)
        return 0;
    if (pm2_sync(500000u) != 0)
        return -1;
    fences_all_done();
    if (hooks.on_sync)
        hooks.on_sync();
    return 0;
}

/* Swaps that don't wait for the card (front end: fe.md's swapasync): while the input DMA is on (with the FIFO alone
   the drain costs nothing), the fence read back at the first frame, the 3D layer on (the fence is its fill) */
static int async_swap(int vsync)
{
    (void)vsync;                            /* (the flip waits for the blank in the chip either way) */
    return async_armed = fence_on && fence_ok && st.active && st.double_buffer && pm2_dma_on && !host_flip
                         && pm2_3d_is_on();
}

/* How many async swaps the chip has finished: drawn (their drawn fence; DGL_PM2_DRAWN=0: shown) - the front end's
   texture blocks retired in those frames go back to the heap. Once a swap: a look at each slot outstanding. */
static uint32_t frames_done(void)
{
    uint32_t k = async_n, i;
    pm2_dma_poke();
    (void)fence_look(SLOT_DRAWN);
    (void)fence_look(SLOT_SHOWN);
    for (i = 0; i < 3u && k && !passed(async_slot[k & 3u], async_ser[k & 3u]); i++)
        k--;
    return k;
}

/* Texture memory short (the front end's dgl_reap_wait): until async swap n is finished, at the card's pace */
static uint32_t frames_wait(uint32_t n, uint32_t timeout_us)
{
    if ((int32_t)(n - async_n) <= 0 && async_n - n < 4u && !passed(async_slot[n & 3u], async_ser[n & 3u])) {
        frame_waits++;
        (void)fence_wait(async_slot[n & 3u], async_ser[n & 3u], timeout_us);
    }
    return frames_done();
}

/* The swap: SuspendUntilFrameBlank through the FIFO (PM2FLIP's red phase on the card: 240 frames, its data in
   ScreenBase's 8-byte units). The chip finishes the frame's writes, waits for the blank, shows the buffer, and holds
   later frame buffer writes until then, while the host goes on. The swap until 2026-12-13 wrote ScreenBase from the
   host at the blank, with the frame's last triangles maybe still queued: an unfinished frame shown (TI 4.4.2: "it is
   possible for the host to update it, and for the buffer swap to happen, before PERMEDIA has completed rendering
   the last frame"). DGL_PM2_SWAP=host: the host's flip, after a Sync. The first swap after an open waits for its
   flip to be taken, then turns the output on: nothing stale or half-drawn is shown. */
static unsigned recoveries;

int rg_pm2_recover(void)
{
    if (!mapped || !graphics)
        return -1;
    (void)pm2_mclk_restore();               /* (the clock and the timings first: the stop was at a raised clock?) */
    if (pm2_soft_reset() != 0)
        return -1;
    pm2_mclk_forget();
    pm2_keep_blank = 1;
    if (pm2_set_mode_ex(&cur, NULL) != 0)
        return -1;
    first_frame = 1;
    st.front_is_a = 1;                      /* (the mode set shows buffer A again) */
    if (fence_on) {                         /* (what was queued is gone: every fence done, the page as the last) */
        fence_write(SLOT_SHOWN, fences[SLOT_SHOWN].issued);
        fence_write(SLOT_DRAWN, fences[SLOT_DRAWN].issued);
        fences_all_done();
    }
    memset(&prev, 0, sizeof prev);
    recoveries++;
    RG_ERR("DGL-PM2 the engine stopped and was reset (recovery %u): going on at the power-on clock, MemConfig %08lx",
           recoveries, (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG));
    return 0;
}

/* DGL_PM2_CAPTURE=N: the graphics registers' writes from swap N to swap N + 1 (one frame, its own swap last) kept and
   written to DGL_PM2_CAPFILE (PM2CAP.BIN) for PM2FILL's replay, which times the chip's work alone. The file:
   "PM2CAP01", then u32 pairs, the frame's host time (us), width, height, the buffers' offsets (front, back), the
   localbuffer's; then pairs of offset and value. */
static unsigned cap_at, cap_swaps;
static uint32_t cap_t0;

static void capture_step(void)
{
#if defined(__WATCOMC__)
    (void)cap_t0, (void)cap_swaps;      /* (Glide's runtime: no capture, no C library's files or memory) */
#else
    if (!cap_at)
        return;
    cap_swaps++;
    if (cap_swaps == cap_at) {
        pm2_cap_n = 0, pm2_cap_max = 1u << 20;
        if ((pm2_cap = (uint32_t *)malloc(pm2_cap_max * sizeof(uint32_t))) == NULL)
            cap_at = 0, RG_ERR("DGL-PM2 capture: no memory for 4 MB");
        cap_t0 = sys_time_us();
    } else if (cap_swaps == cap_at + 1u && pm2_cap) {
        const char *path = getenv("DGL_PM2_CAPFILE") ? getenv("DGL_PM2_CAPFILE") : "PM2CAP.BIN";
        uint32_t *buf = pm2_cap, head[8];
        FILE *f;
        pm2_cap = NULL;
        head[0] = pm2_cap_n / 2u, head[1] = sys_time_us() - cap_t0, head[2] = (uint32_t)st.width;
        head[3] = (uint32_t)st.height, head[4] = st.front_off, head[5] = st.back_off, head[6] = st.z_off, head[7] = 0;
        if ((f = fopen(path, "wb")) != NULL) {
            (void)fwrite("PM2CAP01", 1, 8, f);
            (void)fwrite(head, sizeof head, 1, f);
            (void)fwrite(buf, sizeof(uint32_t), pm2_cap_n, f);
            fclose(f);
        }
        RG_ERR("DGL-PM2 captured frame %u: %lu writes in %lu us (%s), %s%s", cap_at, (unsigned long)head[0],
               (unsigned long)head[1], path, f ? "written" : "NOT written (the file couldn't be opened)",
               pm2_cap_n >= pm2_cap_max ? "; the buffer full: cut short" : "");
        free(buf);
        cap_at = 0;
    }
#endif
}

static int swap(int vsync)
{
    uint32_t show, t0, drawn = 0, shown = 0;
    const int armed = async_armed;
    int stream;
    pm2_wait w = { 0, 0, 0 };
    async_armed = 0;
    if (!st.active || !st.double_buffer)
        return 0;
    show = st.front_is_a ? st.back_off : st.front_off;
    t0 = sys_time_us();
    pm2_3d_forget();                        /* (each frame's first triangle sends its stores whole: a frame's stream
                                               stands alone, for a capture and its replay) */
    /* The frame drawn: its fence after its last write (texture reuse; with vsync off, the host's flip) */
    if (fence_on && !host_flip && (drawn_on || !vsync)
        && pm2_3d_fence(fence_off + 8u, fences[SLOT_DRAWN].issued + 1u) == 0)
        drawn = pm2_fence_issue(&fences[SLOT_DRAWN], t0);
    /* vsync off (DGL_VSYNC=0, dglSetVSync(0)): no flip in the stream - the chip never waits for a blank - but the
       host's ScreenBase write (taken at the next blank) once the frame is drawn: at the next swap, or now when the
       front end drained the card. The first frame, and a frame without its drawn fence, flip in the stream. */
    stream = vsync || first_frame || !drawn;
    if (!host_flip && (!stream || pm2_queue_start(show) == 0)) {
        if (stream && fence_on && pm2_3d_fence(fence_off, fences[SLOT_SHOWN].issued + 1u) == 0)
            shown = pm2_fence_issue(&fences[SLOT_SHOWN], t0);
        if (armed) {
            async_n++;
            async_ser[async_n & 3u] = drawn ? drawn : shown;
            async_slot[async_n & 3u] = drawn ? SLOT_DRAWN : SLOT_SHOWN;
        }
        pm2_dma_poke();                     /* (DMA: the frame's tail on its way while the next is written) */
        if (first_frame) {
            if (hooks.wait)
                hooks.wait();
            (void)pm2_sync(500000u);        /* (the suspension reached: then its flip waited out) */
            while (pm2_queued_pending() && !pm2_wait_over(&w, 60000u, PM2_POLLS_PER_US * 60000u))
                ;
            if (fence_on && !fence_ok) {    /* (the fences read back after the Sync: the async swap from now on) */
                const int bits = st.bpp == 16 ? 16 : 32;
                const uint32_t raw = fence_read(SLOT_SHOWN), rawd = fence_read(SLOT_DRAWN);
                fence_ok = shown && pm2_fence_extend(&fences[SLOT_SHOWN], raw, bits) == shown
                           && (!drawn || pm2_fence_extend(&fences[SLOT_DRAWN], rawd, bits) == drawn);
                if (fence_ok)
                    RG_ERR("DGL-PM2 async swap on: the fences at %06lx read back (shown %lu, drawn %lu), one frame of "
                           "lag, the fence polled %s, texture reuse by frames %s", (unsigned long)fence_off,
                           (unsigned long)shown, (unsigned long)drawn, poll_tight ? "tight" : "at the card's pace",
                           drawn_on ? "drawn" : "shown");
                else {
                    fence_on = 0;
                    if (shown)
                        RG_ERR("DGL-PM2 async swap off: the fences at %06lx read %08lx %08lx after a Sync, not %lu %lu",
                               (unsigned long)fence_off, (unsigned long)raw, (unsigned long)rawd,
                               (unsigned long)shown, (unsigned long)drawn);
                    else
                        RG_ERR("DGL-PM2 async swap off: no fence at the first swap (3D off, or the engine stopped)");
                }
            }
            fences_all_done();
        } else {
            /* The frame before: its flip made (vsync off: once it is drawn), or waited for (one frame of lag) */
            if (prev.flip_due) {
                if (armed && fence_wait(SLOT_DRAWN, prev.drawn, 500000u))
                    lag_waits++;
                (void)pm2_set_start(prev.show_off);
                host_flips++;
            } else if (armed && prev.shown && fence_wait(SLOT_SHOWN, prev.shown, 500000u))
                lag_waits++;
        }
        prev.shown = shown, prev.drawn = drawn, prev.show_off = show, prev.flip_due = !stream;
        if (prev.flip_due && !armed) {      /* (the front end drained: the frame is done, shown at the next blank) */
            (void)pm2_set_start(show);
            host_flips++;
            prev.flip_due = 0;
        }
    } else {
        if (hooks.wait)
            hooks.wait();
        (void)pm2_sync(500000u);            /* (the frame finished before it is shown) */
        (void)pm2_vsync_wait(100000u);      /* (the blank's start, then ScreenBase: taken within 31 us) */
        (void)pm2_set_start(show);
        while (pm2_start_pending() && !pm2_wait_over(&w, 50000u, PM2_POLLS_PER_US * 50000u))
            ;
        fences_all_done();
        memset(&prev, 0, sizeof prev);
    }
    retrace_us += sys_time_us() - t0;
    st.front_is_a = !st.front_is_a;
    if (first_frame) {
        pm2_blank(0);                       /* (the first frame shown: the output on) */
        first_frame = 0;
    }
    capture_step();
    return RG_SWAP_TARGET;
}

static int present_front(void) { return 0; }   /* (no scaled modes) */

/* ---- 2D and the cursor (the Permedia 2 layer's) ---------------------------- */

static void target(const rg_surface *s)
{
    (void)pm2_set_target(s->off, s->pitch_bytes, s->bpp);
    pm2_set_clip(0, 0, s->width, s->height);
}

static void copy_from(const rg_surface *src, int sx, int sy, int dx, int dy, int w, int h)
{
    (void)pm2_copy_from(src->off, src->pitch_bytes, sx, sy, dx, dy, w, h);
}

static void mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, int flags)
{
    pm2_mono(x, y, w, h, bits, stride, fg, bg, (flags & RG_MONO_TRANSPARENT) ? PM2_MONO_TRANSPARENT : 0u);
}

static int cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    (void)off;                              /* (the RAMDAC holds the image: the file's head) */
    pm2_cursor_load(and_mask, xor_mask);
    return 0;
}

/* ---- Opening and closing ------------------------------------------------- */

static void dead_error(void)
{
    char why[400];
    pm2_stop_why(why, sizeof why);
    RG_ERR("DGL-PM2 at the stop: %s", why);
    rg_set_error("the Permedia 2's engine stopped (a bounded wait ran out): InFIFOSpace %lu, FIFODiscon %08lx, "
                 "DMACount %08lx, ErrorFlags %08lx", (unsigned long)pm2_rd(PM2_R0_IN_FIFO_SPACE),
                 (unsigned long)pm2_rd(PM2_R0_FIFO_DISCON), (unsigned long)pm2_rd(PM2_R0_DMA_COUNT),
                 (unsigned long)pm2_rd(PM2_R0_ERROR_FLAGS));
}

static int open_screen(const rg_open *o, rg_opened *out)
{
    const int bpp = o->color_bits ? o->color_bits : 16;
    const char *why = "";
    uint32_t colour, end, pp;
    rg_surface s;
    int i;
    if (probe() != 0)
        return -1;
    list_modes(NULL, 0);
    for (i = 0; i < nmodes; i++)
        if (modes[i].width == o->width && modes[i].height == o->height && modes[i].color_bits == bpp)
            break;
    if (i == nmodes) {
        rg_set_error("no %dx%dx%d mode on this card (640x480 and 800x600 at 8, 16 and 32 bits where they fit)",
                     o->width, o->height, bpp);
        return -1;
    }
    if (pm2_mode_plan((unsigned)o->width, (unsigned)o->height, (unsigned)bpp, 60, info.vram_bytes, &cur, &why) != 0) {
        rg_set_error("%dx%dx%d: %s", o->width, o->height, bpp, why);
        return -1;
    }
    memset(&st, 0, sizeof st);
    memset(fences, 0, sizeof fences);
    memset(&prev, 0, sizeof prev);
    fence_on = fence_ok = async_armed = 0, fence_off = 0, async_n = 0, fence_timeouts = lag_waits = 0;
    fence_reads = frame_waits = host_flips = 0;
    hooks = *o;
    if (o->pitch_px > 0 && o->pitch_px != (int)cur.pitch_px) {
        /* (a pitch asked for, Glide's 1024 pixels: one of TI's widths, at least the width) */
        if (o->pitch_px < o->width || (int)pm2_width_pp((unsigned)o->pitch_px, &pp) != o->pitch_px) {
            rg_set_error("a pitch of %d pixels at %dx%dx%d: rows are one of TI's widths (32 .. 2048), at least the "
                         "width", o->pitch_px, o->width, o->height, bpp);
            return -1;
        }
        RG_INFO("DGL-PM2 pitch %d px: the mode's %u", o->pitch_px, cur.pitch_px);
        cur.pitch_px = (unsigned)o->pitch_px, cur.pp = pp;
        cur.pitch_bytes = cur.pitch_px * (unsigned)bytes_of(bpp);
        cur.screen_stride = cur.pitch_bytes / 8u;
        cur.fb_bytes = cur.pitch_bytes * cur.height;
    }
    st.width = o->width;
    st.height = o->height;
    st.bpp = bpp;
    st.pitch_px = (int)cur.pitch_px;
    st.pitch_bytes = (int)cur.pitch_bytes;
    st.double_buffer = o->double_buffer != 0;
    st.depth_bits = o->depth_bits && bpp != 8 ? (o->stencil_bits ? 15 : 16) : 0;
    st.stencil_bits = st.depth_bits && o->stencil_bits ? 1 : 0;
    colour = ALIGN4K((uint32_t)st.pitch_bytes * (uint32_t)st.height);
    st.front_off = 0;
    st.back_off = st.double_buffer ? colour : 0;
    st.z_off = st.depth_bits ? (st.double_buffer ? 2u : 1u) * colour : 0;
    end = (st.double_buffer ? 2u : 1u) * colour + (st.depth_bits ? lb_bytes(st.pitch_px, st.height) : 0u);
    if (end > info.vram_bytes) {
        rg_set_error("%dx%dx%d with these buffers needs %lu bytes; the card has %lu", st.width, st.height, bpp,
                     (unsigned long)end, (unsigned long)info.vram_bytes);
        return -1;
    }
    if (!mapped && pm2_map() != 0) {
        rg_set_error("cannot map the Permedia 2's registers and frame buffer");
        return -1;
    }
    mapped = 1;
    graphics = 1;                           /* (about to leave text mode) */
    pm2_keep_blank = 1;                     /* (blank until the first frame is drawn and shown: swap) */
    if (pm2_set_mode_ex(&cur, NULL) != 0) {
        if (pm2_dead)
            dead_error();
        else
            rg_set_error("the %dx%dx%d mode set failed (the PLL's lock %lu us, 4294967295 never; or the VGA's "
                         "ports virtual)", st.width, st.height, bpp, (unsigned long)pm2_lock_us);
        return -1;                          /* (the caller closes: the screen goes back) */
    }
    {
        /* (the switches from the environment; Glide's runtime has none of the C library's getenv: its back end sets
           rg_pm2_mclk_mhz from MGAGLIDE.CFG, the rest are the defaults) */
        const char *e = NULL, *sw = NULL, *as = NULL, *ru = NULL, *fp = NULL, *dr = NULL, *fix = NULL;
        char mhz_word[8];
#if !defined(__WATCOMC__)
        const char *cap = getenv("DGL_PM2_CAPTURE"), *dma = getenv("DGL_PM2_DMA");
        e = getenv("DGL_PM2_MCLK"), sw = getenv("DGL_PM2_SWAP"), as = getenv("DGL_PM2_ASYNC");
        ru = getenv("DGL_PM2_REUSE"), fp = getenv("DGL_PM2_FENCE_POLL"), dr = getenv("DGL_PM2_DRAWN");
        fix = getenv("DGL_PM2_MCLK_FIX");
#endif
        if (rg_pm2_mclk_mhz >= 0) {         /* (a caller's word for the clock: as DGL_PM2_MCLK's) */
            unsigned v = (unsigned)rg_pm2_mclk_mhz, n = 0, k;
            char t[8];
            do
                t[n++] = (char)('0' + v % 10u), v /= 10u;
            while (v && n < 6u);
            for (k = 0; k < n; k++)
                mhz_word[k] = t[n - 1u - k];
            mhz_word[n] = 0;
            e = mhz_word;
        }
        host_flip = sw && !strcmp(sw, "host");
        /* DGL_PM2_REUSE=0: every slot of every vertex sent each triangle, as before (3dlabs/tri.h: the stores reused) */
        pm2_3d_reuse = !(ru && *ru == '0');
#if !defined(__WATCOMC__)
        if (dma && (*dma == '1' || !strcmp(dma, "force"))) {
            /* DGL_PM2_DMA=1: the graphics registers' writes through a buffer the chip fetches (docs/3dlabs.md "DMA";
               refused where VDS is present: =force overrides); DGL_PM2_DMA_KB its size (16-256, 256: halved until DOS
               memory has it); DGL_PM2_PACK=0 the writes as tag/data pairs, as before (default: TI's increment and
               hold formats, pm2.h) */
            const char *why, *k = getenv("DGL_PM2_DMA_KB"), *pu = getenv("DGL_PM2_DMA_POLL_US"),
                       *pk = getenv("DGL_PM2_PACK");
            pm2_dma_poll_us = pu ? (unsigned)atoi(pu) : 0u;
            pm2_dma_pack = !(pk && *pk == '0');
            const int got = pm2_dma_start(k ? (unsigned)atoi(k) : PM2_DMA_DEFAULT_KB, !strcmp(dma, "force"), &why);
            if (got > 0)
                RG_ERR("DGL-PM2 dma on: a buffer of %d KB, %s, the chip fetching the registers' writes; PCI command "
                       "read %04x, written %04x%s", got, pm2_dma_pack ? "packed" : "tag/data pairs",
                       pm2_dma_pci_read_at_start, pm2_dma_pci_written_at_start,
                       pm2_dma_pci_written_at_start ? "" : " (none: bus mastering already on)");
            else
                RG_ERR("DGL-PM2 dma refused: %s", why);
        }
        cap_at = cap && atoi(cap) > 0 ? (unsigned)atoi(cap) : 0u, cap_swaps = 0;
#endif
        /* DGL_PM2_ASYNC=0: the front end drains the card at every swap, as before (the async swap needs the DMA).
           DGL_PM2_FENCE_POLL=tight: a fence waited for read in a tight loop (4f1f034). DGL_PM2_DRAWN=0: no drawn fence
           with vsync on, texture reuse by frames shown, texture memory's Syncs as before (the back end's switch too) */
        fence_on = pm2_dma_on && st.double_buffer && (st.bpp == 16 || st.bpp == 32) && !host_flip
                   && !(as && *as == '0');
        poll_tight = fp && !strcmp(fp, "tight");
        drawn_on = !(dr && *dr == '0');
        {
            /* The memory clock (pm2.h): 75 MHz unless DGL_PM2_MCLK says otherwise, on the proven CT6610 only; a clock
               found raised there by a program that never put it back put back first (DGL_PM2_MCLK_FIX=0: not) */
            const uint32_t subsys = pm2_pci_read(0x2C), resets0 = pm2_soft_resets;
            const int proven = pm2_mclk_proven(subsys);
            int dflt, refused;
            const unsigned mhz = pm2_mclk_choose(e, proven, &dflt, &refused);
            uint32_t was = pm2_mclk_measure_khz(50000u);
            if (proven && !pm2_mclk_raised() && (was < 49100u || was > 51100u) && !(fix && *fix == '0')) {
                const int r = pm2_mclk_power_on();
                const uint32_t now_khz = pm2_mclk_measure_khz(50000u);
                RG_ERR("DGL-PM2 mclk found at %lu kHz, not the power-on 50.11 MHz (left raised by a program that never "
                       "put it back?): the power-on clock and the BIOS's timings %s, measured %lu kHz, MemConfig "
                       "%08lx BootAddress %08lx%s%s", (unsigned long)was, r == 0 ? "put back" : "NOT put back",
                       (unsigned long)now_khz, (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG),
                       (unsigned long)pm2_rd(PM2_R0_BOOT_ADDRESS), pm2_mclk_trouble ? ": " : "",
                       pm2_mclk_trouble ? pm2_mclk_trouble : "");
                was = now_khz;
            }
            if (refused)
                RG_ERR("DGL-PM2 mclk %s refused (40-83 MHz; 0 or 50 keeps the power-on clock): the clock stays at %lu "
                       "kHz", e, (unsigned long)was);
            else if (mhz) {
                struct pm2_pll pll;
                const int r = pm2_mclk_set(mhz * 1000u, &pll);
                if (r == 0)
                    RG_ERR("DGL-PM2 mclk %lu kHz%s (was %lu): M %u N %u P %u, MemConfig %08lx BootAddress %08lx, "
                           "measured %lu kHz", (unsigned long)pll.khz,
                           dflt ? " (default: DGL_PM2_MCLK=50 keeps the power-on clock, =83 asks for 83)" : "",
                           (unsigned long)was, pll.m, pll.n, pll.p, (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG),
                           (unsigned long)pm2_rd(PM2_R0_BOOT_ADDRESS), (unsigned long)pm2_mclk_measure_khz(50000u));
                else
                    RG_ERR("DGL-PM2 mclk %u MHz%s refused (%s%s; the clock stays at %lu kHz)", mhz,
                           dflt ? " (default)" : "",
                           r == -2 ? "the clock found isn't the power-on 50.11 MHz"
                                   : r == -3 ? "the change didn't read back, put back: " : "the PLL didn't lock",
                           r == -3 && pm2_mclk_trouble ? pm2_mclk_trouble : "", (unsigned long)was);
            } else if (!proven && (!e || !*e))
                RG_INFO("DGL-PM2 mclk: the power-on clock kept (75 MHz is the default only on the CT6610 it's proven "
                        "on: subsystem %08lx, the BIOS's MemConfig %08lx BootAddress %08lx)", (unsigned long)subsys,
                        (unsigned long)pm2_bios_mem_config, (unsigned long)pm2_bios_boot);
            if (pm2_soft_resets != resets0) {
                /* (a put-back that took a soft reset: the mode set again, as the recovery does - the reset keeps the
                   display's registers, but not the rest of the chip's) */
                RG_ERR("DGL-PM2 a clock put-back reset the engine: the mode set again");
                if (pm2_set_mode_ex(&cur, NULL) != 0) {
                    rg_set_error("the %dx%dx%d mode set again after the engine's reset failed", st.width, st.height,
                                 bpp);
                    return -1;
                }
            }
        }
    }
    if (fence_on) {                         /* (the fence's page, before the heap) */
        fence_off = ALIGN4K(end);
        end = fence_off + 4096u;
    }
    st.heap_off = ALIGN4K(end);
    st.heap_end = info.vram_bytes;
    if (o->heap_kb && st.heap_off + o->heap_kb * 1024u < st.heap_end)
        st.heap_end = st.heap_off + o->heap_kb * 1024u;
    st.active = 1;
    st.front_is_a = 1;
    /* Everything clear (the mode set cleared the screen: A): B black, the localbuffer at its farthest */
    if (st.double_buffer) {
        s.off = st.back_off, s.pitch_bytes = st.pitch_bytes, s.bpp = st.bpp, s.width = st.width, s.height = st.height;
        target(&s);
        pm2_fill(0, 0, st.width, st.height, 0);
    }
    if (st.depth_bits) {
        s.off = st.z_off, s.pitch_bytes = st.pitch_px * 2, s.bpp = 16, s.width = st.width, s.height = st.height;
        target(&s);
        pm2_fill(0, 0, st.width, st.height, st.stencil_bits ? 0x7FFFu : 0xFFFFu);
    }
    if (pm2_sync(500000u) != 0) {
        dead_error();
        return -1;
    }
    if (fence_on) {                         /* (the engine idle: serial 0, none yet) */
        fence_write(SLOT_SHOWN, 0);
        fence_write(SLOT_DRAWN, 0);
    }
    (void)pm2_set_start(st.front_off);
    first_frame = 1;
    if (!st.double_buffer) {                /* (no swap to wait for: the cleared screen shown now) */
        pm2_blank(0);
        first_frame = 0;
    }
    RG_INFO("DGL-PM2 %dx%dx%d pitch %d: A %06lx B %06lx Z %06lx (%s), fence %06lx, textures %06lx..%06lx", st.width,
            st.height, st.bpp, st.pitch_px, (unsigned long)st.front_off, (unsigned long)st.back_off,
            (unsigned long)st.z_off, st.stencil_bits ? "Z15 + S1" : "Z16", (unsigned long)fence_off,
            (unsigned long)st.heap_off, (unsigned long)st.heap_end);
    memset(out, 0, sizeof *out);
    out->width = st.width;
    out->height = st.height;
    out->pitch_px = st.pitch_px;
    out->double_buffer = st.double_buffer;
    out->depth_bits = st.depth_bits;
    out->stencil_bits = st.stencil_bits;
    out->color_bits = st.bpp;
    out->vsync = o->vsync != 0;
    out->mem_start = st.heap_off;
    out->mem_end = st.heap_end;
    out->vram_bytes = info.vram_bytes;
    out->display_width = st.width;
    out->display_height = st.height;
    out->fit = "native";
    return 0;
}

/* Every way out: 3D's state off (a Sync), the cursor hidden, then the layer's way back (the engine checked, the
   blanked restore, the BIOS's text mode), each thing that didn't come back said */
static void close_dev(void)
{
    char why[200];
    int n;
    if (!graphics)
        return;
    graphics = 0;
    st.active = 0;
    if (pm2_dma_on) {                       /* (the input DMA stopped first, its PCI command read and written said) */
        pm2_dma_stop();
        RG_ERR("DGL-PM2 dma off: PCI command read %04x, written %04x%s", pm2_dma_pci_read_at_stop,
               pm2_dma_pci_written_at_stop, pm2_dma_pci_written_at_stop ? "" : " (none: bus mastering left as it was)");
    }
#if !defined(__WATCOMC__)
    if (pm2_cap) {                          /* (a capture cut short by the close) */
        free(pm2_cap);
        pm2_cap = NULL;
    }
#endif
    cap_at = 0;
    if (!mapped)
        return;
    pm2_blank(1);                           /* (off at once: nothing of the program's or stale shown meanwhile; the
                                               restore turns it on after the BIOS's mode 3) */
    if (pm2_dead) {
        /* (a stopped engine: the clock put back, then the soft reset, so the restore's engine steps run and the card
           is usable after the exit without a power cycle) */
        (void)pm2_mclk_restore();
        if (pm2_soft_reset() == 0) {
            pm2_mclk_forget();
            RG_WARN("DGL-PM2 the engine had stopped: reset at the close (MemConfig %08lx), put back as usual",
                    (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG));
        } else
            RG_WARN("DGL-PM2 the engine had stopped and the reset at the close didn't bring it back");
    }
    pm2_3d_end();
    pm2_cursor_show(0);
    {
        const int raised = pm2_mclk_raised();
        pm2_text_mode();                    /* (its first step: the clock and the memory's timings put back) */
        if (raised)
            RG_WARN("DGL-PM2 mclk put back: %s, measured %lu kHz, MemConfig %08lx BootAddress %08lx",
                    pm2_mclk_raised() ? "NOT done" : pm2_mclk_restored_khz ? "the power-on clock" : "written",
                    (unsigned long)pm2_mclk_restored_khz, (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG),
                    (unsigned long)pm2_rd(PM2_R0_BOOT_ADDRESS));
    }
    if (pm2_close.checked && !pm2_close.idle)
        RG_WARN("DGL-PM2 the engine was not idle at close (%s; InFIFOSpace %lu of %lu, FIFODiscon %08lx, DMACount "
                "%08lx, ErrorFlags %08lx): put back by its direct registers", pm2_close.dead ? "stopped earlier" :
                pm2_close.synced ? "busy after a Sync" : "the Sync failed", (unsigned long)pm2_close.in_fifo_space,
                (unsigned long)pm2.fifo_idle, (unsigned long)pm2_close.fifo_discon,
                (unsigned long)pm2_close.dma_count, (unsigned long)pm2_close.error_flags);
    n = pm2_restore_mismatches(why, (int)sizeof why);
    if (n)
        RG_WARN("DGL-PM2 %d registers read back other than found: %s", n, why);
    pm2_unmap();
    mapped = 0;
    found = 0;                              /* (mapped again at the next probe) */
}

/* The table's open: open_screen, then, the engine idle, the words a killed program's Sync left in the output FIFO read
   out (fifo.c's pm2_out_fifo_drop; bench E, 2026-12-24) - else every Sync of this program's would come back one early,
   the open's own taking that word. Cold, open_screen called through a pointer GCC can't see into: its address still
   taken, never inlined here, it is built as before (no function in the drawing code moved). */
static RG_COLD_ONCE int open_dev(const rg_open *o, rg_opened *out)
{
    int (*open_hot)(const rg_open *, rg_opened *) = open_screen;
    int r, n;
#if defined(__GNUC__)
    __asm__("" : "+r"(open_hot));
#endif
    r = open_hot(o, out);
    if (r == 0 && (n = pm2_out_fifo_drop(100000u)) > 0)
        RG_ERR(MGA_COLD_STR("DGL-PM2 %d words left in the output FIFO read out after the open (a killed program's "
                            "Sync tag)"), n);
    return r;
}

static int window_ok(void) { return 0; }
static int window_modes(rg_mode *out, int max) { (void)out; (void)max; return 0; }
static int open_glos(const rg_open *o, rg_opened *out) { (void)o; (void)out; return 1; }

/* ---- Reading and diagnostics -------------------------------------------- */

/* The buffer's pixels as RGBA8 (bit replication to 8 bits; 8 bits through the mode's RGB 3:3:2 palette), rows top
 * down from (x, y); outside the buffer black. */
static int read_px(int front, int x, int y, int w, int h, uint8_t *rgba, int stride)
{
    static uint8_t pal[768];
    const volatile uint8_t *fb;
    int i, j, bpb = bytes_of(st.bpp);
    if (!st.active)
        return -1;
    if (st.bpp == 8)
        pm2_mode_palette(8, pal);
    fb = pm2.fb + color_off(front);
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
                    r = pal[q[0] * 3], g = pal[q[0] * 3 + 1], b = pal[q[0] * 3 + 2];
                } else if (st.bpp == 16) {
                    const unsigned c = q[0] | (unsigned)q[1] << 8;
                    r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
                    r = (r << 3) | (r >> 2), g = (g << 2) | (g >> 4), b = (b << 3) | (b >> 2);
                } else
                    b = q[0], g = q[1], r = q[2];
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

/* (DOS-GL's DGL-STAT asks once a second: the layer's counters since then beside it, a DGL-PM2 line) */
static void get_stats(rg_stats *s)
{
    static uint32_t t_last, tris0, words0, polls0, clocks0, retrace0, reads0, kicks0, dwaits0, reused0, lagw0, fw0,
                    fr0, hf0;
    const uint32_t now = sys_time_us();
    memset(s, 0, sizeof *s);
    s->retrace_us = retrace_us;
    s->timeouts = pm2_dead ? 1u : 0u;
    {                                       /* (present_lag: the shown fences', or with vsync off the drawn ones') */
        const pm2_fences *f = fences[SLOT_SHOWN].lag_n ? &fences[SLOT_SHOWN] : &fences[SLOT_DRAWN];
        s->lag_us = f->lag_us, s->lag_max_us = f->lag_max_us, s->lag_n = f->lag_n;
    }
    if (st.active && now - t_last >= 900000u) {
        /* (words: the layer's register writes; reused: vertex slots the stores already held, not sent; async: the
           swaps' fences on, lag_waits the swaps that waited for the frame before, frame_waits texture memory's waits
           for a frame, fence_reads the slots' reads, host_flips vsync off's ScreenBase writes, fence_timeouts the
           waits a Sync ended) */
        RG_ERR("DGL-PM2 tris=%lu words=%lu reused=%lu polls=%lu fifo_reads=%lu clock_reads=%lu retrace_ms=%lu dma=%d "
               "pack=%d dma_kicks=%lu dma_waits=%lu async=%d lag_waits=%lu frame_waits=%lu fence_reads=%lu "
               "host_flips=%lu fence_timeouts=%lu (since the last)",
               (unsigned long)(pm2_3d_triangles - tris0), (unsigned long)(pm2_3d_words - words0),
               (unsigned long)(pm2_3d_reused - reused0), (unsigned long)(pm2_wait_polls - polls0),
               (unsigned long)(pm2_fifo_reads - reads0), (unsigned long)(pm2_wait_clocks - clocks0),
               (unsigned long)((retrace_us - retrace0) / 1000), pm2_dma_on, pm2_dma_on && pm2_dma_pack,
               (unsigned long)(pm2_dma_kicks - kicks0), (unsigned long)(pm2_dma_waits - dwaits0), fence_on && fence_ok,
               (unsigned long)(lag_waits - lagw0), (unsigned long)(frame_waits - fw0),
               (unsigned long)(fence_reads - fr0), (unsigned long)(host_flips - hf0), (unsigned long)fence_timeouts);
        t_last = now, tris0 = pm2_3d_triangles, words0 = pm2_3d_words, polls0 = pm2_wait_polls;
        clocks0 = pm2_wait_clocks, retrace0 = retrace_us, reads0 = pm2_fifo_reads;
        kicks0 = pm2_dma_kicks, dwaits0 = pm2_dma_waits, reused0 = pm2_3d_reused, lagw0 = lag_waits;
        fw0 = frame_waits, fr0 = fence_reads, hf0 = host_flips;
    }
}

static void crash_lines(void)
{
    if (pm2_dead && mapped) {
        dead_error();
        RG_ERR("DGL-PM2 %s", rg_error());
    }
}

/* (the device's name in the cold data, mga/types.h: "3dlabs" in .text, longer than the name it had, would have
 * moved the code after it) */
static const char labs3d_name[] MGA_COLD_DATA = "3dlabs";

const rg_device rg_pm2_device = {
    .name = labs3d_name,
    .probe = probe,
    .caps = caps,
    .modes = list_modes,
    .open = open_dev,
    .window_ok = window_ok,
    .window_modes = window_modes,
    .open_glos = open_glos,
    .close = close_dev,
    .swap = swap,
    .present_front = present_front,
    .async_swap = async_swap,
    .frames_done = frames_done,
    .frames_wait = frames_wait,
    .draw_buffer = draw_buffer,
    .surface = surface,
    .target = target,
    .clip = pm2_set_clip,
    .fill = pm2_fill,
    .copy = pm2_copy,
    .copy_from = copy_from,
    .image = pm2_image,
    .mono = mono,
    .cursor_load = cursor_load,
    .cursor_colours = pm2_cursor_colours,       /* (0xRRGGBB, the RAMDAC's 8 bits a gun) */
    .cursor_show = pm2_cursor_show,
    .cursor_move = pm2_cursor_move,
    .idle = idle,
    .sync = sync,
    .read = read_px,
    .info = get_info,
    .stats = get_stats,
    .crash = crash_lines,
#if !defined(__WATCOMC__)
    .win = &rg_pm2_win,                         /* (its GLOS window's table: pm2_glwin.c, W5) */
#endif
};
