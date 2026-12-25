/* refresh.c - REFRESH: a Matrox card's refresh as its vertical retrace bit (INSTS1 bit 3, the VGA's 3DAh bit 3) and its
 * line counter (VCOUNT) show it, with the registers that make it, in Glide's 640x480 16-bit mode as the BIOS sets it
 * and as grSstWinOpen leaves it (DOS-Ports' Car & Driver, 2026-12-24: the bit rose every 33.6 ms in Glide's mode 111h
 * on bench A's G400 and on 86Box's, twice a 59.7 Hz frame, so grBufferSwap(1) ran at half the refresh).
 *
 *   REFRESH [--glide=PATH] [--quick]
 *
 * Each step is timed by the BIOS tick (0040:006C, 54925.4 us) alone: 18 ticks of polls, the bit's rises, VCOUNT's wraps
 * and its highest value counted; the TSC, measured over the same ticks, times the rises one by one (period, the bit's
 * high time, VCOUNT where it rose). Then engine_vsync_wait's own waits, and Glide's swaps, counted over 18 ticks.
 *   HX-STAT refresh STEP index: the sequencer's, graphics controller's, CRTC's and CRTCEXT's index registers as found
 *   HX-STAT refresh STEP crtc/seq/ext: CRTC 00-18, SEQ 0-4, CRTCEXT 0-5, MISC, the DAC's depth/clock/zoom, the PLL set
 *   HX-STAT refresh STEP model: htotal (pixels) x vtotal (lines) at the PLL's clock (27 MHz and 14.318 MHz references)
 *   HX-STAT refresh STEP SRC: rises=R (Hz) wraps=W (Hz) vmax=V polls=P period_us=min/mean/max high_us=H rise_vcount=..
 *   HX-STAT refresh STEP vsync_wait: N waits in T us (us each)
 *   HX-STAT refresh STEP swap(I): N swaps in T us (us each)
 * Steps: bios (4F02h 111h|4000h), bios-keep (|8000h, as vga_keep=1 sets it), bios-pitch (4F06h 1024 after), glide
 * (grSstWinOpen 640x480, two buffers and a depth buffer, after its first swaps), glide-closed (text mode again);
 * mode13, modex (Mode X), bios-from13, bios-fromx, glide-from13, glide-fromx (a game's VGA mode first, as a port's);
 * glide-game, Car & Driver's order: Mode X with the sequencer's index left at 2 (the map mask), grSstWinOpen, then a
 * write to 3C5h alone (0Fh: all four planes). The G400's 4F02h leaves the sequencer's index at 1 (the clocking mode):
 * if the window's open leaves it there, that write sets SEQ1's dot clock divide and doubles every line (29.8 Hz).
 * --quick: bios and glide-game alone. Then swap-index: the index registers after one swap and after a second's swaps.
 *   HX-TEST seq-index    the sequencer's index after grSstWinOpen is the game's (2)
 *   HX-TEST refresh      glide-game's retraces in 18 ticks within one of bios's
 *   HX-TEST swap         grBufferSwap(1)s in glide-game's 18 ticks at least bios's retraces less two */
#include "hx.h"
#include "glbind.h"
#include "mga/hal.h"
#include "mga/mmio.h"
#include "mga/regs_mga.h"
#include "mga/sys.h"
#include <conio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TICKS 18u
#define TICK_US 54925.4
#define MAXR 160

unsigned __int64 rdtsc(void);
#pragma aux rdtsc = 0x0F 0x31 __value [__edx __eax];

static uint32_t tick(void) { return *(volatile uint32_t *)0x46C; }
static uint8_t crtc(int i) { MGA_WR8(MGAREG_CRTC_INDEX, i); return MGA_RD8(MGAREG_CRTC_DATA); }
static uint8_t ext(int i) { MGA_WR8(MGAREG_CRTCEXT_INDEX, i); return MGA_RD8(MGAREG_CRTCEXT_DATA); }
static uint8_t dac(int i) { MGA_WR8(MGAREG_PALWTADD, i); return MGA_RD8(MGAREG_X_DATAREG); }
static uint8_t seq(int i) { MGA_WR8(MGAREG_SEQ_INDEX, i); return MGA_RD8(MGAREG_SEQ_DATA); }
static uint8_t gc(int i) { MGA_WR8(MGAREG_GCTL_INDEX, i); return MGA_RD8(MGAREG_GCTL_INDEX + 1); }
static uint8_t atc(int i)
{
    uint8_t v;
    (void)inp(0x3DA);
    outp(0x3C0, i | 0x20);
    v = (uint8_t)inp(0x3C1);
    (void)inp(0x3DA);
    return v;
}

/* The video BIOS's mode AL (INT 10h AH 0). */
static void bios_mode(int al)
{
    sys_rmregs r;
    memset(&r, 0, sizeof r);
    r.eax = (uint32_t)al;
    sys_rm_int(0x10, &r);
}

/* Mode 13h unchained as Mode X programs do (the sequencer's chain 4 off, the CRTC's byte mode). */
static void mode_x(void)
{
    bios_mode(0x13);
    outpw(0x3C4, 0x0604);
    outpw(0x3D4, 0x0014);
    outpw(0x3D4, 0xE317);
}

static double tsc_mhz;

static uint32_t wait_edge(void)
{
    uint32_t t0 = tick(), t;
    while ((t = tick()) == t0)
        ;
    return t;
}

static void regs(const char *step)
{
    char b[400];
    int i, n = 0;
    uint8_t c[0x19], e[6], misc = MGA_RD8(0x1FCC), set, m, nn, p;
    uint32_t ht, vt, vde, vss;
    double k27, k14;
    hx_log("HX-STAT refresh %s index: seq=%02x gc=%02x crtc=%02x crtcext=%02x", step, MGA_RD8(MGAREG_SEQ_INDEX),
           MGA_RD8(MGAREG_GCTL_INDEX), MGA_RD8(MGAREG_CRTC_INDEX), MGA_RD8(MGAREG_CRTCEXT_INDEX));
    for (i = 0; i < 0x19; i++)
        c[i] = crtc(i);
    for (i = 0; i < 6; i++)
        e[i] = ext(i);
    for (i = 0; i < 0x19; i++)
        n += sprintf(b + n, "%s%02x", i ? " " : "", c[i]);
    hx_log("HX-STAT refresh %s crtc: %s", step, b);
    hx_log("HX-STAT refresh %s seq: %02x %02x %02x %02x %02x gc5=%02x gc6=%02x atc10=%02x", step, seq(0), seq(1),
           seq(2), seq(3), seq(4), gc(5), gc(6), atc(0x10));
    set = (misc >> 2) & 3;
    set = set >= 2 ? 2 : set;
    m = dac(0x44 + 4 * set), nn = dac(0x45 + 4 * set), p = dac(0x46 + 4 * set);
    hx_log("HX-STAT refresh %s ext: %02x %02x %02x %02x %02x %02x misc=%02x xmulctrl=%02x xpixclkctrl=%02x "
           "xzoomctrl=%02x xmiscctrl=%02x pll%c m=%02x n=%02x p=%02x (A %02x %02x %02x B %02x %02x %02x "
           "C %02x %02x %02x)", step, e[0], e[1], e[2], e[3], e[4], e[5], misc, dac(0x19), dac(0x1A), dac(0x38),
           dac(0x1E), "ABC"[set], m, nn, p, dac(0x44), dac(0x45), dac(0x46), dac(0x48), dac(0x49), dac(0x4A), dac(0x4C),
           dac(0x4D), dac(0x4E));
    ht = ((c[0] | (uint32_t)(e[1] & 1) << 8) + 5) * 8;
    vt = (c[6] | (uint32_t)(c[7] & 1) << 8 | (uint32_t)(c[7] & 0x20) << 4 | (uint32_t)(e[2] & 3) << 10) + 2;
    vde = (c[0x12] | (uint32_t)(c[7] & 2) << 7 | (uint32_t)(c[7] & 0x40) << 3 | (uint32_t)(e[2] & 4) << 8) + 1;
    vss = c[0x10] | (uint32_t)(c[7] & 4) << 6 | (uint32_t)(c[7] & 0x80) << 2 | (uint32_t)(e[2] & 0x60) << 5;
    k27 = 27000.0 * ((nn & 0x7F) + 1) / ((m & 0x1F) + 1) / ((p & 7) + 1);
    k14 = 14318.18 * ((nn & 0x7F) + 1) / ((m & 0x1F) + 1) / ((p & 7) + 1);
    hx_log("HX-STAT refresh %s model: htotal=%lu px vtotal=%lu vdispend=%lu vsyncstr=%lu vsyncend=%u maxscan=%u "
           "conv2t4=%u hsyncsel(CRTC17.2)=%u interlace=%u mgamode=%u scale=%u; clock %.0f kHz (27 MHz ref): %.1f us "
           "a frame; %.0f kHz (14.318 MHz ref): %.1f us",
           step, (unsigned long)ht, (unsigned long)vt, (unsigned long)vde, (unsigned long)vss, c[0x11] & 15,
           c[9] & 31, c[9] >> 7, (c[0x17] >> 2) & 1, e[0] >> 7, e[3] >> 7, e[3] & 7, k27,
           ht * (double)vt / k27 * 1000.0, k14, ht * (double)vt / k14 * 1000.0);
}

/* 18 ticks of polls of the retrace bit through MMIO (port 0) or port 3DAh (port 1), VCOUNT read alongside. */
static uint32_t poll(const char *step, int port)
{
    static unsigned __int64 rise[MAXR];
    static uint16_t rise_vc[MAXR];
    unsigned __int64 t0, t1, fall_sum = 0;
    uint32_t start, rises = 0, wraps = 0, polls = 0, vmax = 0, vprev = 0, falls = 0, vc;
    int s, prev, i;
    double dmin = 1e9, dmax = 0, dsum = 0, secs;
    char b[200];
    int n = 0;
    start = wait_edge();
    t0 = rdtsc();
    prev = port ? (inp(0x3DA) & 8) : (MGA_RD8(MGAREG_INSTS1) & 8);
    while (tick() - start < TICKS) {
        s = port ? (inp(0x3DA) & 8) : (MGA_RD8(MGAREG_INSTS1) & 8);
        vc = engine_vcount();
        polls++;
        if (s && !prev) {
            if (rises < MAXR) {
                rise[rises] = rdtsc();
                rise_vc[rises] = (uint16_t)vc;
            }
            rises++;
        } else if (!s && prev && rises && rises <= MAXR) {
            fall_sum += rdtsc() - rise[rises - 1];
            falls++;
        }
        prev = s;
        if (vc < vprev)
            wraps++;
        if (vc > vmax)
            vmax = vc;
        vprev = vc;
    }
    t1 = rdtsc();
    secs = TICKS * TICK_US / 1e6;
    if (!port)
        tsc_mhz = (double)(t1 - t0) / (TICKS * TICK_US);
    for (i = 1; i < (int)rises && i < MAXR; i++) {
        double d = (double)(rise[i] - rise[i - 1]) / tsc_mhz;
        dsum += d;
        if (d < dmin)
            dmin = d;
        if (d > dmax)
            dmax = d;
    }
    for (i = 0; i < 8 && i < (int)rises; i++)
        n += sprintf(b + n, " %u", rise_vc[i]);
    hx_log("HX-STAT refresh %s %s: rises=%lu (%.2f Hz) wraps=%lu (%.2f Hz) vmax=%lu polls=%lu (%.2f us each) "
           "period_us=%.1f/%.1f/%.1f high_us=%.1f tsc=%.2f MHz rise_vcount:%s",
           step, port ? "port3da" : "insts1", (unsigned long)rises, rises / secs, (unsigned long)wraps, wraps / secs,
           (unsigned long)vmax, (unsigned long)polls, secs * 1e6 / polls, rises > 1 ? dmin : 0.0,
           rises > 1 ? dsum / (double)((rises < MAXR ? rises : MAXR) - 1) : 0.0, dmax,
           falls ? (double)fall_sum / falls / tsc_mhz : 0.0, tsc_mhz, b);
    return rises;
}

static void waits(const char *step)
{
    uint32_t start = wait_edge(), n = 0, t;
    while ((t = tick()) - start < TICKS) {
        engine_vsync_wait(100000);
        n++;
    }
    hx_log("HX-STAT refresh %s vsync_wait: %lu waits in %lu ticks (%.1f us each, %.2f a second)", step,
           (unsigned long)n, (unsigned long)(t - start), (t - start) * TICK_US / n, n / ((t - start) * TICK_US / 1e6));
}

/* The step's registers and times; the retrace bit's rises through MMIO in its 18 ticks. */
static uint32_t measure(const char *step)
{
    uint32_t rises;
    regs(step);
    rises = poll(step, 0);
    poll(step, 1);
    waits(step);
    return rises;
}

static const char *swap_step = "glide";

static uint32_t swaps(int interval)
{
    uint32_t start, n = 0, t;
    char step[24];
    gl.grBufferClear(0x00203040, 0, 0);
    gl.grBufferSwap(interval);
    start = wait_edge();
    while ((t = tick()) - start < TICKS) {
        gl.grBufferClear(n & 1 ? 0x00203040 : 0x00402030, 0, 0);
        gl.grBufferSwap(interval);
        n++;
    }
    sprintf(step, "swap(%d)", interval);
    hx_log("HX-STAT refresh %s %s: %lu swaps in %lu ticks (%.1f us each, %.2f a second)", swap_step, step,
           (unsigned long)n, (unsigned long)(t - start), (t - start) * TICK_US / n, n / ((t - start) * TICK_US / 1e6));
    return n;
}

static int open_window(void)
{
    return gl.grSstWinOpen(0, GR_RESOLUTION_640x480, GR_REFRESH_60Hz, GR_COLORFORMAT_ARGB, GR_ORIGIN_UPPER_LEFT, 2, 1);
}

static void index_line(const char *what)
{
    hx_log("HX-STAT refresh swap-index %s: seq=%02x gc=%02x crtc=%02x", what, MGA_RD8(MGAREG_SEQ_INDEX),
           MGA_RD8(MGAREG_GCTL_INDEX), MGA_RD8(MGAREG_CRTC_INDEX));
}

int main(int argc, char **argv)
{
    mga_vbe_mode m;
    char err[128] = "";
    int missing, pitch = 0;
    const char *path;
    GrHwConfiguration hw;
    int i, quick = 0;
    uint32_t bios_rises, rises, n;
    for (i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--quick")) {
            quick = 1;
            memmove(&argv[i], &argv[i + 1], (size_t)(argc - i) * sizeof *argv);
            argc--, i--;
        }
    hx_init(argc, argv, "refresh");
    if (mga_find(&mga) != 0 || mga_map(&mga) != 0) {
        hx_test("find", 0, "no Matrox card");
        hx_done(HX_INIT_FAILED);
    }
    hx_log("HX-STAT refresh card=%04x family=%s MGAGLIDE=%s", mga.device_id, mga_family_name(mga.family),
           getenv("MGAGLIDE") ? getenv("MGAGLIDE") : "-");
    sys_clock_start();
    if (vbe_find_mode(640, 480, 16, &m) != 0) {
        hx_test("mode", 0, "no 640x480x16 mode");
        hx_done(HX_INIT_FAILED);
    }
    if (vbe_set_mode(&m, 0, &pitch) != 0) {
        hx_test("mode", 0, "4F02h %03x failed", m.mode);
        hx_done(HX_INIT_FAILED);
    }
    hx_log("HX-STAT refresh bios mode %03x pitch %d", m.mode, pitch);
    bios_rises = measure("bios");
    if (!quick) {
        vbe_set_mode_keep(&m, 0, &pitch);
        measure("bios-keep");
        vbe_set_mode(&m, 1024, &pitch);
        hx_log("HX-STAT refresh bios-pitch pitch %d", pitch);
        measure("bios-pitch");
    }
    vbe_set_text_mode();

    path = hx_args.glide ? hx_args.glide : "C:\\TEST\\GLIDE2X.OVL";
    if (!glbind_load(path, &missing, err, sizeof err)) {
        hx_test("load", 0, "%s: %s", path, err);
        hx_done(HX_INIT_FAILED);
    }
    gl.grGlideInit();
    if (!gl.grSstQueryHardware(&hw) || hw.num_sst < 1) {
        hx_test("open", 0, "no hardware");
        hx_done(HX_INIT_FAILED);
    }
    gl.grSstSelect(0);
    if (!quick) {
        if (!open_window()) {
            hx_test("open", 0, "grSstWinOpen 640x480 failed");
            hx_done(HX_INIT_FAILED);
        }
        gl.grBufferClear(0x00203040, 0, 0);
        gl.grBufferSwap(1);
        gl.grBufferSwap(1);
        measure("glide");
        swaps(1);
        swaps(2);
        swaps(0);
        measure("glide-after");
        gl.grSstWinClose();
        measure("glide-closed");

        /* The order a DOS game's port has: the game's own VGA mode first (13h, or Mode X), then Glide's window. */
        bios_mode(0x13);
        measure("mode13");
        vbe_set_mode(&m, 0, &pitch);
        measure("bios-from13");
        mode_x();
        measure("modex");
        vbe_set_mode(&m, 0, &pitch);
        measure("bios-fromx");
        vbe_set_text_mode();
        bios_mode(0x13);
        if (!open_window()) {
            hx_test("open13", 0, "grSstWinOpen 640x480 after mode 13h failed");
            hx_done(HX_FAIL);
        }
        gl.grBufferSwap(1);
        measure("glide-from13");
        swap_step = "glide-from13";
        swaps(1);
        gl.grSstWinClose();
        mode_x();
        if (!open_window()) {
            hx_test("openx", 0, "grSstWinOpen 640x480 after Mode X failed");
            hx_done(HX_FAIL);
        }
        gl.grBufferSwap(1);
        measure("glide-fromx");
        swap_step = "glide-fromx";
        swaps(1);
        gl.grSstWinClose();
    }

    /* As Car & Driver does: its Mode X mode set leaves the sequencer's index at 2 (the map mask), Glide's window
     * opens, and the game's next write to 3C5h alone (all four planes, 0Fh) is meant for the map mask. */
    mode_x();
    outp(0x3C4, 2);
    if (!open_window()) {
        hx_test("opengame", 0, "grSstWinOpen 640x480 after Mode X failed");
        hx_done(HX_FAIL);
    }
    {
        uint8_t si = (uint8_t)inp(0x3C4);
        outp(0x3C5, 0x0F);
        hx_test("seq-index", si == 2, "the sequencer's index %02x after grSstWinOpen, the game's 2", si);
    }
    rises = measure("glide-game");
    hx_test("refresh", rises + 1 >= bios_rises && rises <= bios_rises + 1,
            "%lu retraces in 18 ticks, the BIOS's mode %lu", (unsigned long)rises, (unsigned long)bios_rises);
    swap_step = "glide-game";
    n = swaps(1);
    hx_test("swap", n + 2 >= bios_rises, "%lu grBufferSwap(1)s in 18 ticks, %lu retraces", (unsigned long)n,
            (unsigned long)bios_rises);
    /* (the index registers after one swap, and after a second's swaps: the window's 4F07h each) */
    outp(0x3C4, 2);
    outp(0x3CE, 8);
    outp(0x3D4, 0x11);
    gl.grBufferSwap(0);
    index_line("one swap (2 8 11 before)");
    for (i = 0; i < 60; i++) {
        gl.grBufferClear(i & 1 ? 0x00203040 : 0x00402030, 0, 0);
        gl.grBufferSwap(1);
    }
    index_line("60 swaps more");
    gl.grSstWinClose();
    gl.grGlideShutdown();
    hx_test("ran", 1, "tsc %.2f MHz", tsc_mhz);
    hx_done(0);
    return 0;
}
