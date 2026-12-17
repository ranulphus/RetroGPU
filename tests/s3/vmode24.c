/* vmode24.c - VMODE24: GLOS's own 24-bit packed mode on the ViRGE/DX (s3/mode.h's virge_mode_set24; the owner's
 * choice, 2026-12-17: true colour drawn by the 2D engine, whose formats are 8, 16 and 24 bits), set without the BIOS
 * over a BIOS mode of another depth (the BIOS has no 24-bit mode), the screen drawn by the engine at 24 bits.
 *
 *   VMODE24 [base=32|16|8] [size=640|800] [hold=SECS] [ruler=1]
 *
 * For 640x480 and 800x600 at 60 Hz (VESA DMT; size= one of them): the BIOS's mode of that size at base bits (32 by
 * default: the DAC's path the 24-bit mode's), the 24-bit mode over it (virge_crtc_compute, virge_pll_compute,
 * virge_stream24_compute, virge_mode_set24), then the engine's picture: a white border a pixel wide, a grey centre
 * cross, eight colour bars over the top two thirds (white, yellow, cyan, green, magenta, red, blue, black, left to
 * right), four ramps below (red, green, blue, grey: dark at the left to full at the right), the ramps' first lines
 * an image from the CPU, the rest copied down by the engine. The card's memory is read back against tests/hal/sw2d.c's
 * model of the same drawing, byte for byte; in Loop A the emulated monitor's picture is read (86Box's unit tester)
 * and compared with the model pixel for pixel, and saved (V24-<W>A.PPM). Then a second picture in the memory after the
 * screen (the bars in the other order, a yellow border, the ramps right to left) is shown by the stream's display
 * start (virge_stream24_start), checked and saved the same (V24-<W>B.PPM), and the first shown again. hold= keeps each
 * picture on the screen that long first, for someone watching a real card; ruler=1 adds frames a pixel wide inside
 * the border (inset 2 red, 4 green, 8 blue, 16 magenta, 32 cyan: the first seen at an edge tells how much of the
 * picture a monitor hides there). The streams off (virge_streams_off) after each size and its registers checked as
 * the BIOS's modes have them, text mode at the end.
 *
 * HX-TEST lines: map, base-W, mode-W, draw-W (the memory), screen-W, start-W, back-W (the monitor; Loop A only),
 * off-W. VMODE24-REG and VMODE24-CRTC: the registers after the BIOS's mode and after the 24-bit set (CRTC: every
 * timing register, CR00-18h, and S3's beside them); VMODE24-SET: the timing and the clock; VMODE24-TIME: the ms since
 * the start at each step (the BIOS's set, the 24-bit set, drawn, read back); VMODE24-SEE: what the screen should
 * show. */
#include "hx.h"
#include "sw2d.h"
#include "s3/virge.h"
#include "s3/regs_virge.h"
#include "s3/mode.h"
#include "mga/sys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int base_bpp = 32, hold_s;
static uint8_t *shadow[2];              /* the two pictures as they should be in the card's memory */

static uint8_t cr_r(uint8_t i) { return virge_cr_read(i); }

static uint8_t sr_r(uint8_t i)
{
    sys_outb(0x3C4, i);
    return sys_inb(0x3C5);
}

static uint32_t mm_r(uint32_t off) { return *(volatile uint32_t *)(virge.mmio + off); }

static void regs(const char *when)
{
    sys_outb(0x3C4, 0x08), sys_outb(0x3C5, 0x06);  /* (S3's sequencer registers readable) */
    hx_log("VMODE24-REG %s cr67=%02x cr65=%02x cr43=%02x cr90=%02x cr91=%02x cr66=%02x cr3a=%02x cr53=%02x cr58=%02x "
           "cr13=%02x cr51=%02x cr01=%02x cr00=%02x cr5d=%02x sr15=%02x sr18=%02x sr12=%02x sr13=%02x", when,
           cr_r(0x67), cr_r(0x65), cr_r(0x43), cr_r(0x90), cr_r(0x91), cr_r(0x66), cr_r(0x3A), cr_r(0x53), cr_r(0x58),
           cr_r(0x13), cr_r(0x51), cr_r(0x01), cr_r(0x00), cr_r(0x5D), sr_r(0x15), sr_r(0x18), sr_r(0x12), sr_r(0x13));
    hx_log("VMODE24-REG %s ps_ctrl=%08lx ps_fb0=%08lx ps_stride=%08lx ps_start=%08lx ps_size=%08lx blend=%08lx "
           "fifo=%08lx miu=%08lx streams_tmo=%08lx misc_tmo=%08lx", when, (unsigned long)mm_r(VIRGE_PS_CTRL),
           (unsigned long)mm_r(VIRGE_PS_FBADDR0), (unsigned long)mm_r(VIRGE_PS_STRIDE),
           (unsigned long)mm_r(VIRGE_PS_START), (unsigned long)mm_r(VIRGE_PS_SIZE),
           (unsigned long)mm_r(VIRGE_BLEND_CTRL), (unsigned long)mm_r(VIRGE_FIFO_CTRL),
           (unsigned long)mm_r(VIRGE_MIU_CTRL), (unsigned long)mm_r(VIRGE_STREAMS_TMO),
           (unsigned long)mm_r(VIRGE_MISC_TMO));
    {   /* every timing register, the BIOS's mode against ours (bench C's black bars, 2026-12-17, were read here) */
        char line[400];
        int i, n = sprintf(line, "VMODE24-CRTC %s", when);
        for (i = 0; i <= 0x18; i++)
            n += sprintf(line + n, " %02x=%02x", i, cr_r((uint8_t)i));
        sprintf(line + n, " 33=%02x 34=%02x 3b=%02x 3c=%02x 42=%02x 5d=%02x 5e=%02x 65=%02x 6d=%02x 86=%02x misc=%02x",
                cr_r(0x33), cr_r(0x34), cr_r(0x3B), cr_r(0x3C), cr_r(0x42), cr_r(0x5D), cr_r(0x5E), cr_r(0x65),
                cr_r(0x6D), cr_r(0x86), sys_inb(0x3CC));
        hx_log("%s", line);
    }
}

static int ruler;                       /* ruler=1: frames inside the border, to measure what a monitor hides */
static uint32_t t_start;

static void stamp(const char *what)     /* where the time goes before a picture shows */
{
    hx_log("VMODE24-TIME %s %lu ms", what, (unsigned long)((sys_time_us() - t_start) / 1000u));
}

/* ---- the pictures: each operation through the engine and into the model */

static sw_surf model;
static int W, H, stride;
static uint32_t at;                     /* the picture's first byte in the card's memory */

static void fill(int x, int y, int w, int h, uint32_t rgb)
{
    virge_fill(x, y, w, h, rgb);
    sw_fill(&model, x, y, w, h, rgb);
}

static void ramp(int y0, int lines, unsigned channel_shift, int grey, int reverse)
{
    static uint8_t row[3 * 2048];
    int x, k;
    for (x = 0; x < W; x++) {
        unsigned v = (unsigned)((reverse ? W - 1 - x : x) * 255 / (W - 1));
        uint32_t px = grey ? v * 0x010101u : (uint32_t)v << channel_shift;
        row[3 * x] = (uint8_t)px, row[3 * x + 1] = (uint8_t)(px >> 8), row[3 * x + 2] = (uint8_t)(px >> 16);
    }
    virge_image(0, y0, W, 1, row, W * 3);
    sw_image(&model, 0, y0, W, 1, row, W * 3);
    for (k = 1; k < lines; k++) {
        virge_copy(0, y0, 0, y0 + k, W, 1);
        sw_copy(&model, 0, y0 + k, &model, 0, y0, W, 1);
    }
}

static void picture(int which)
{
    static const uint32_t bars[8] = { 0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000 };
    int i, top = H * 2 / 3, rh = (H - top) / 4;
    uint32_t edge = which ? 0xFFFF00 : 0xFFFFFF;
    model.mem = shadow[which];
    model.pitch_px = W, model.bpp = 24;
    model.cx0 = model.cy0 = 0, model.cx1 = W, model.cy1 = H;
    memset(shadow[which], 0x5A, (size_t)stride * H);
    memset((void *)(virge.fb + at), 0x5A, (size_t)stride * H);
    virge_set_target(at, stride, 24);
    virge_set_clip(0, 0, W, H);
    fill(0, 0, W, H, 0x000000);
    for (i = 0; i < 8; i++) {
        int x0 = i * W / 8, x1 = (i + 1) * W / 8;
        fill(x0, 0, x1 - x0, top, bars[which ? 7 - i : i]);
    }
    for (i = 0; i < 4; i++)
        ramp(top + i * rh, i == 3 ? H - top - 3 * rh : rh, i == 0 ? 16 : i == 1 ? 8 : 0, i == 3, which);
    fill(W / 2, 0, 1, H, 0x808080);             /* the centre cross */
    fill(0, H / 2, W, 1, 0x808080);
    fill(0, 0, W, 1, edge);                     /* the border */
    fill(0, H - 1, W, 1, edge);
    fill(0, 0, 1, H, edge);
    fill(W - 1, 0, 1, H, edge);
    if (ruler) {                                /* (frames a pixel wide, inset 2 red, 4 green, 8 blue, 16 magenta,
                                                   32 cyan: the first one seen at an edge tells what is hidden) */
        static const int inset[5] = { 2, 4, 8, 16, 32 };
        static const uint32_t rgb[5] = { 0xFF0000, 0x00FF00, 0x0000FF, 0xFF00FF, 0x00FFFF };
        for (i = 0; i < 5; i++) {
            int k = inset[i];
            fill(k, k, W - 2 * k, 1, rgb[i]);
            fill(k, H - 1 - k, W - 2 * k, 1, rgb[i]);
            fill(k, k, 1, H - 2 * k, rgb[i]);
            fill(W - 1 - k, k, 1, H - 2 * k, rgb[i]);
        }
    }
}

/* The card's memory against the model: 1, or 0 with the first difference said. */
static int memory_same(int which, char *why)
{
    int y, x;
    for (y = 0; y < H; y++) {
        const uint8_t *a = (const uint8_t *)virge.fb + at + (long)y * stride, *b = shadow[which] + (long)y * stride;
        if (memcmp(a, b, (size_t)W * 3) == 0)
            continue;
        for (x = 0; x < W && !memcmp(a + 3 * x, b + 3 * x, 3); x++)
            ;
        sprintf(why, "at %d,%d: %02x%02x%02x, want %02x%02x%02x", x, y, a[3 * x + 2], a[3 * x + 1], a[3 * x],
                b[3 * x + 2], b[3 * x + 1], b[3 * x]);
        return 0;
    }
    return 1;
}

static void hold(const char *what)
{
    uint32_t t0 = sys_time_us();
    if (hold_s <= 0)
        return;
    hx_log("VMODE24-HOLD %s %d s", what, hold_s);
    while (sys_time_us() - t0 < (uint32_t)hold_s * 1000000u)
        ;
}

/* The emulated monitor's picture against the model, every pixel, and saved as name.PPM (name "": not saved): 1 or
   0 (why said); -1 without the unit tester (a real card: nothing checked). */
static int screen_same(int which, const char *name, char *why)
{
    uint16_t cw = 0, ch = 0;
    uint8_t *px, *rgb;
    long i, n, bad = 0, first = -1;
    int k;
    if (!hx_ut_present())
        return -1;
    for (k = 0; k < 3; k++)                     /* (whole frames since the change) */
        virge_vsync_wait(200000);
    if (hx_ut_capture(&cw, &ch) < 0 || cw != W || ch != H) {
        sprintf(why, "the monitor shows %ux%u, want %dx%d", cw, ch, W, H);
        return 0;
    }
    n = (long)W * H;
    px = malloc((size_t)n * 4);
    rgb = malloc((size_t)n * 3);
    if (!px || !rgb || hx_ut_read(0, 0, W, H, px) < 0) {
        free(px), free(rgb);
        sprintf(why, "no capture");
        return 0;
    }
    for (i = 0; i < n; i++) {
        const uint8_t *m = shadow[which] + (i / W) * stride + (i % W) * 3;   /* (blue, green, red) */
        rgb[3 * i] = px[4 * i + 2], rgb[3 * i + 1] = px[4 * i + 1], rgb[3 * i + 2] = px[4 * i];
        if (px[4 * i] != m[0] || px[4 * i + 1] != m[1] || px[4 * i + 2] != m[2]) {
            if (first < 0)
                first = i;
            bad++;
        }
    }
    if (name[0])
        hx_save_ppm(name, W, H, rgb);
    if (bad) {
        const uint8_t *m = shadow[which] + (first / W) * stride + (first % W) * 3;
        sprintf(why, "%ld pixels differ, the first at %ld,%ld: %02x%02x%02x, want %02x%02x%02x", bad, first % W,
                first / W, px[4 * first + 2], px[4 * first + 1], px[4 * first], m[2], m[1], m[0]);
    } else
        sprintf(why, "%dx%d, every pixel the model's", W, H);
    free(px), free(rgb);
    return !bad;
}

static void size_case(int w, int h)
{
    struct hal_timing t;
    struct virge_crtc_set s;
    struct virge_pll p;
    struct virge_stream24 st;
    virge_mode m;
    char n[32], why[160], shot[16];
    uint32_t second;
    int r;
    W = w, H = h, stride = w * 3;
    sprintf(n, "base-%d", w);
    virge_streams_off(virge.mmio);              /* (before the BIOS's mode set, if a 24-bit mode is still on) */
    if (virge_find_mode(w, h, base_bpp, &m) < 0 || virge_set_mode(&m) < 0) {
        hx_test(n, 0, "no %dx%dx%d BIOS mode", w, h, base_bpp);
        return;
    }
    hx_test(n, 1, "BIOS mode %03x (%dx%dx%d, pitch %u)", m.mode, w, h, base_bpp, m.pitch_bytes);
    stamp("bios-set");
    regs("bios");
    sprintf(n, "mode-%d", w);
    r = hal_timing_dmt((unsigned)w, (unsigned)h, 60, 0, &t);
    if (r == 0)
        r = virge_crtc_compute(&t, 24, (unsigned)w, 1, &s);
    if (r == 0)
        r = virge_pll_compute(s.dclk_khz, 14318, 270000, virge.device_id == 0x5631 ? 3 : 7, &p);
    if (r == 0)
        r = virge_stream24_compute(&t, 0, (unsigned)w, &st);
    if (r != 0) {
        hx_test(n, 0, "no 24-bit registers for %dx%d", w, h);
        return;
    }
    hx_log("VMODE24-SET %dx%dx24 pclk=%lu dclk=%lu m=%u n=%u r=%u got=%lu stride=%lu size=%08lx cr90=%02x cr91=%02x",
           w, h, (unsigned long)t.pclk_khz, (unsigned long)s.dclk_khz, p.m, p.n, p.r, (unsigned long)p.khz,
           (unsigned long)st.stride, (unsigned long)st.size, st.cr90, st.cr91);
    stamp("set24-start");
    r = virge_mode_set24(&s, &p, &st, virge.mmio, virge.device_id);
    stamp("set24-done");
    virge_mode_bpp = 24;
    regs("own24");
    hx_test(n, r == 0 && virge_streams_on() && (cr_r(0x67) == 0xDC) && (cr_r(0x33) & 0x20)
                   && mm_r(VIRGE_PS_STRIDE) == (uint32_t)stride,
            "own %dx%dx24 over mode %03x: cr67=%02x cr33=%02x stride=%lu", w, h, m.mode, cr_r(0x67), cr_r(0x33),
            (unsigned long)mm_r(VIRGE_PS_STRIDE));

    at = 0;
    picture(0);
    stamp("drawn");
    sprintf(n, "draw-%d", w), why[0] = 0;
    if (virge_sync(2000000) < 0)
        hx_test(n, 0, "the engine never went idle");
    else
        hx_test(n, memory_same(0, why), "%s", why[0] ? why : "the card's memory the model's");
    stamp("read-back");
    hx_log("VMODE24-SEE %dx%d: a white border, a grey centre cross; bars white yellow cyan green magenta red blue "
           "black (left to right) over the top two thirds; ramps red, green, blue, grey below, dark at the left", w, h);
    hold("first");
    sprintf(n, "screen-%d", w), sprintf(shot, "V24-%dA", w), why[0] = 0;
    if ((r = screen_same(0, shot, why)) >= 0)
        hx_test(n, r, "%s", why);

    /* The second picture after the screen (a 4 KB boundary), shown by the stream's start. */
    second = ((uint32_t)stride * (uint32_t)h + 4095u) & ~4095u;
    at = second;
    picture(1);
    virge_sync(2000000);
    sprintf(n, "start-%d", w), why[0] = 0;
    if (!memory_same(1, why)) {
        hx_test(n, 0, "the second picture's memory %s", why);
        at = 0;
        return;
    }
    virge_vsync_wait(200000);
    virge_stream24_start(virge.mmio, second);
    hx_log("VMODE24-SEE %dx%d at %08lx: a yellow border, the bars the other way round (black at the left, white at "
           "the right), the ramps dark at the right", w, h, (unsigned long)second);
    hold("second");
    sprintf(shot, "V24-%dB", w);
    if ((r = screen_same(1, shot, why)) >= 0)
        hx_test(n, r, "start=%08lx: %s", (unsigned long)second, why);
    virge_vsync_wait(200000);
    virge_stream24_start(virge.mmio, 0);
    at = 0;
    hold("first again");
    sprintf(n, "back-%d", w), why[0] = 0;
    if ((r = screen_same(0, "", why)) >= 0)   /* (no shot: the first's) */
        hx_test(n, r, "start=0: %s", why);

    /* The streams off (as before a BIOS mode set): CR33 bit 5 clear again, the DX's line fetch 00h. */
    virge_streams_off(virge.mmio);
    sprintf(n, "off-%d", w);
    hx_test(n, !virge_streams_on() && !(cr_r(0x33) & 0x20)
                   && (virge.device_id == 0x5631 || (cr_r(0x90) == 0 && cr_r(0x91) == 0)),
            "streams off: cr67=%02x cr33=%02x cr90=%02x cr91=%02x", cr_r(0x67), cr_r(0x33), cr_r(0x90), cr_r(0x91));
}

int main(int argc, char **argv)
{
    int i, size = 0;
    hx_init(1, argv, "vmode24");                /* (its own arguments only) */
    t_start = sys_time_us();
    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "base=", 5))
            base_bpp = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "size=", 5))
            size = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "hold=", 5))
            hold_s = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "ruler=", 6))
            ruler = atoi(argv[i] + 6);
    }
    if (ruler)
        hx_log("VMODE24-SEE ruler: frames a pixel wide inset 2 red, 4 green, 8 blue, 16 magenta, 32 cyan inside the "
               "border (inset 0); at each edge say the first one seen");
    if (base_bpp != 8 && base_bpp != 16 && base_bpp != 32)
        base_bpp = 32;
    if (virge_find() < 0 || virge_map() < 0) {
        hx_test("map", 0, "no ViRGE/DX mapped");
        hx_done(1);
    }
    hx_test("map", 1, "ViRGE %04x rev %02x at %08x, %u KB", virge.device_id, virge.revision, (unsigned)virge.bar0,
            (unsigned)(virge.vram_bytes >> 10));
    shadow[0] = malloc(800u * 600u * 3u);
    shadow[1] = malloc(800u * 600u * 3u);
    if (!shadow[0] || !shadow[1])
        hx_done(1);
    if (!size || size == 640)
        size_case(640, 480);
    if (!size || size == 800)
        size_case(800, 600);
    virge_streams_off(virge.mmio);
    virge_text_mode();
    virge_unmap();
    hx_done(hx_failures() ? 1 : 0);
}
