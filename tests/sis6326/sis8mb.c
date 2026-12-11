/* sis8mb.c - SIS8MB: the SiS 6326's upper 4 MB (docs/sis6326.md, SI1; the research notes' §11 "S1, with writes").
 * The data sheet knows 1-4 MB, SR0C says 8 MB on the P3's card, VBE reports 4 MB; X.Org writes SR21 = 80h | base
 * for an 8 MB window (D7 reserved in the data sheet) and keeps the 2D engine, the display, the cursor and the queue
 * in the low 4 MB. This probe asks, in order, each step named before it runs:
 *
 *   bar0-size  (barsize only) BAR0 sized the standard way (memory decoding off, FFFFFFFF written, read, the base
 *              written back, decoding back), in text mode and again with SR21 D7 set: does the BAR claim 8 MB?
 *   before     in a 640x480x16 mode with SR21 set to a 4 MB window (base | 60h: the P3's BIOS sets D7 itself, 9Bh):
 *              what the CPU reads 4 MB above a written block (FFFFFFFF: nothing answers; the block: the window wraps)
 *   window-low SR21 D7 set (X.Org's value): the low 4 MB still written and read back at 0, 1, 2, 3 MB and 4 MB - 64 KB
 *   alias      a block at 2 MB, then another at 6 MB: does the second land on the first?
 *   line       an address pattern across the 4 MB line (4 MB - 32 KB .. 4 MB + 32 KB) read back, and [0, 32 KB)
 *              checked unchanged
 *   upper      the whole upper 4 MB written with an address pattern and read back (mismatches by MB)
 *   engine-*   (the upper 4 MB distinct) the 2D engine given addresses at and above 4 MB: a fill at 7 MB (bit 22 of
 *              its 22-bit register: where does it land?), a copy from 7 MB to 3 MB, a fill crossing the 4 MB line
 *   display    (the upper 4 MB distinct; not with nodisplay) the display start 240 rows under 4 MB: the top half
 *              shows blue (under the line); the bottom half GREEN if the CRTC reads on above 4 MB, RED if it wraps
 *              to 0. The watcher says which, for secs seconds.
 *
 *   SIS8MB [barsize] [nodisplay] [secs=N]     (10 s of display by default)
 *
 * Writes: the layer's (SR05, SR0B, SR27, the 4F02 mode set; the Turbo Queue stays off: its area is written here),
 * SR21 D7, CR0C/0D and SR27[3:0] (the display test); BAR0 and the PCI command register for barsize, each put back
 * at once and read back; the CPU writes the frame buffer's blocks named above, the whole upper 4 MB, and the
 * engine draws at the addresses named. Everything put back (test "restore"; bar0 test "bar0-back").
 * Output: HX lines on COM1 and in <HX_OUT or C:\OUT>\SIS8MB.TXT; SIS8MB-STEP lines before each step. */
#include "hx.h"
#include "sisrun.h"
#include "sis6326/regs_sis6326.h"
#include "mga/sys.h"
#include <dpmi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MB (1u << 20)
#define LOW (4u * MB)

static uint32_t pat(uint32_t a, uint32_t salt) { return (a * 0x9E3779B1u) ^ salt; }

static void wr_pat(uint32_t off, uint32_t bytes, uint32_t salt)
{
    volatile uint32_t *p = (volatile uint32_t *)(sis.fb + off);
    uint32_t i;
    for (i = 0; i < bytes / 4; i++)
        p[i] = pat(off + 4 * i, salt);
}

/* Mismatches in [off, off + bytes) against the pattern; the first one's address and value */
static uint32_t rd_pat(uint32_t off, uint32_t bytes, uint32_t salt, uint32_t *bad_at, uint32_t *bad_got)
{
    volatile uint32_t *p = (volatile uint32_t *)(sis.fb + off);
    uint32_t i, n = 0;
    for (i = 0; i < bytes / 4; i++) {
        const uint32_t v = p[i];
        if (v != pat(off + 4 * i, salt)) {
            if (!n)
                *bad_at = off + 4 * i, *bad_got = v;
            n++;
        }
    }
    return n;
}

/* Dwords at off that hold the pattern written at as */
static uint32_t matches(uint32_t off, uint32_t as, uint32_t bytes, uint32_t salt)
{
    volatile uint32_t *p = (volatile uint32_t *)(sis.fb + off);
    uint32_t i, n = 0;
    for (i = 0; i < bytes / 4; i++)
        n += p[i] == pat(as + 4 * i, salt);
    return n;
}

static void fill16(uint32_t off, uint32_t bytes, uint16_t v)
{
    volatile uint16_t *p = (volatile uint16_t *)(sis.fb + off);
    uint32_t i;
    for (i = 0; i < bytes / 2; i++)
        p[i] = v;
}

static uint32_t count16(uint32_t off, uint32_t bytes, uint16_t v)
{
    volatile uint16_t *p = (volatile uint16_t *)(sis.fb + off);
    uint32_t i, n = 0;
    for (i = 0; i < bytes / 2; i++)
        n += p[i] == v;
    return n;
}

/* BAR0 sized: interrupts off (DPMI's virtual interrupt flag), memory decoding off, all ones written and read, the base and the command put back */
static void bar_size(const char *when)
{
    const uint32_t cmd = sis_pci_read32(sis.bus, sis.dev, 0, 0x04) & 0xFFFFu;
    const uint32_t bar = sis_pci_read32(sis.bus, sis.dev, 0, 0x10);
    uint32_t mask, back, cmd_back;
    int was;
    sisrun_step("bar0-size %s: interrupts off, PCI command %04lx without memory decoding, BAR0 = ffffffff, read, BAR0 "
                "= %08lx, command back", when, (unsigned long)cmd, (unsigned long)bar);
    was = __dpmi_get_and_disable_virtual_interrupt_state();
    sis_pci_write32(sis.bus, sis.dev, 0, 0x04, cmd & ~2u);
    sis_pci_write32(sis.bus, sis.dev, 0, 0x10, 0xFFFFFFFFu);
    mask = sis_pci_read32(sis.bus, sis.dev, 0, 0x10);
    sis_pci_write32(sis.bus, sis.dev, 0, 0x10, bar);
    sis_pci_write32(sis.bus, sis.dev, 0, 0x04, cmd);
    __dpmi_get_and_set_virtual_interrupt_state(was);
    back = sis_pci_read32(sis.bus, sis.dev, 0, 0x10);
    cmd_back = sis_pci_read32(sis.bus, sis.dev, 0, 0x04) & 0xFFFFu;
    hx_log("SIS8MB-BAR0 %s: mask %08lx = %lu KB (sr21=%02x)", when, (unsigned long)mask,
           (unsigned long)((~(mask & 0xFFFFFFF0u) + 1u) >> 10), sis_sr_read(SIS_SR_LFB_CTRL));
    hx_test("bar0-back", back == bar && cmd_back == cmd, "BAR0 %08lx (was %08lx), command %04lx (was %04lx)",
            (unsigned long)back, (unsigned long)bar, (unsigned long)cmd_back, (unsigned long)cmd);
}

/* One 2D command at raw addresses (16 bits a pixel, a 1 KB pitch), waited for */
static int engine(uint32_t src, uint32_t dst, int wbytes, int h, uint16_t colour, int copy)
{
    sis_2d_regs r;
    memset(&r, 0, sizeof r);
    r.src = src, r.dst = dst, r.spitch = r.dpitch = 1024;
    r.wbytes = (uint16_t)wbytes, r.h = (uint16_t)h;
    r.fg = r.bg = colour, r.fgrop = r.bgrop = SIS_ROP_S;
    r.cmd = (uint16_t)((copy ? SIS_CMD_SRC_VIDEO : SIS_CMD_SRC_BG) | SIS_CMD_XINC | SIS_CMD_YINC);
    if (sis_2d_issue(&r) < 0 || sis_sync(1000000) < 0) {
        hx_log("SIS8MB-ENGINE stuck: %s (82AA %04x)", sis_dead_why, sis_dead_status);
        return -1;
    }
    return 0;
}

static void engine_cases(void)
{
    uint32_t lo, hi, n;
    /* a fill at 7 MB */
    sisrun_step("engine-dst-high: 300000 (8 KB) = 1111 and 700000 (8 KB) = 2222 by the CPU, then an engine fill of "
                "3333 at 700000, 256 bytes x 4 rows, pitch 1024");
    fill16(0x300000, 8192, 0x1111);
    fill16(0x700000, 8192, 0x2222);
    if (engine(0, 0x700000, 256, 4, 0x3333, 0) < 0)
        return;
    lo = count16(0x300000, 8192, 0x3333), hi = count16(0x700000, 8192, 0x3333);
    hx_log("SIS8MB-ENGINE fill at 700000: %lu words of 3333 at 300000, %lu at 700000 (512 = all)", (unsigned long)lo,
           (unsigned long)hi);
    hx_test("engine-dst-high", (lo == 512) != (hi == 512), "%s", lo == 512 && !hi ? "wraps: the destination's 22 bits"
            : hi == 512 && !lo ? "reaches 7 MB: bit 22 taken" : "neither or both (see SIS8MB-ENGINE)");

    /* a copy from 7 MB */
    sisrun_step("engine-src-high: 702000 = 4444, 302000 = 5555, 304000 = 0000 by the CPU, then an engine copy "
                "702000 -> 304000, 256 bytes x 4 rows");
    fill16(0x702000, 4096, 0x4444);
    fill16(0x302000, 4096, 0x5555);
    fill16(0x304000, 4096, 0x0000);
    if (engine(0x702000, 0x304000, 256, 4, 0, 1) < 0)
        return;
    hi = count16(0x304000, 4096, 0x4444), lo = count16(0x304000, 4096, 0x5555);
    hx_log("SIS8MB-ENGINE copy from 702000: at 304000 %lu words of 4444 (from 7 MB), %lu of 5555 (from 3 MB), 512 = "
           "all", (unsigned long)hi, (unsigned long)lo);
    hx_test("engine-src-high", (hi == 512) != (lo == 512), "%s", lo == 512 ? "wraps: the source's 22 bits"
            : hi == 512 ? "reads 7 MB: bit 22 taken" : "neither (see SIS8MB-ENGINE)");

    /* a fill across the line */
    sisrun_step("engine-line: 3ff000-3fffff, 400000-400fff and 000000-000fff = 0000 by the CPU, then an engine fill "
                "of 6666 at 3ff800, 64 bytes x 4 rows, pitch 1024 (rows 3 and 4 past 4 MB)");
    fill16(0x3FF000, 4096, 0);
    fill16(0x400000, 4096, 0);
    fill16(0x000000, 4096, 0);
    if (engine(0, 0x3FF800, 64, 4, 0x6666, 0) < 0)
        return;
    lo = count16(0x000000, 4096, 0x6666), hi = count16(0x400000, 4096, 0x6666), n = count16(0x3FF000, 4096, 0x6666);
    hx_log("SIS8MB-ENGINE fill across 4 MB: %lu words of 6666 under the line (64 = rows 1-2), %lu at 400000, %lu at "
           "000000 (64 = rows 3-4)", (unsigned long)n, (unsigned long)hi, (unsigned long)lo);
    hx_test("engine-line", n == 64 && (lo == 64) != (hi == 64), "%s", n != 64 ? "the rows under the line wrong"
            : lo == 64 ? "rows past 4 MB wrap to 0" : hi == 64 ? "rows past 4 MB land above it" : "rows past 4 MB lost");
}

static void display_case(int pitch, int secs)
{
    const uint32_t rows = 240, band = rows * (uint32_t)pitch, start = LOW - band;
    uint32_t t0;
    sisrun_step("display: by the CPU %06lx-3fffff blue, 400000-%06lx green, 000000-%06lx red; then the start at "
                "%06lx (CR0C/0D, SR27[3:0]) for %d s", (unsigned long)start, (unsigned long)(LOW + band - 1),
                (unsigned long)(band - 1), (unsigned long)start, secs);
    fill16(start, band, 0x001F);
    fill16(LOW, band, 0x07E0);
    fill16(0, band, 0xF800);
    hx_log("SIS8MB-WATCH the top half blue; the bottom half GREEN = the display reads on above 4 MB, RED = it wraps "
           "to 0, anything else = neither (say what)");
    sis_vsync_wait(100000);
    sis_set_start(start);
    t0 = sys_time_us();
    while (sys_time_us() - t0 < (uint32_t)secs * 1000000u)
        ;
    sis_vsync_wait(100000);
    sis_set_start(0);
    hx_test("display", 1, "shown for %d s from %06lx (the watcher says green, red or other)", secs, (unsigned long)start);
}

int main(int argc, char **argv)
{
    static const uint32_t lows[] = { 0x000000, 0x100000, 0x200000, 0x300000, 0x3F0000 };
    static const uint32_t kept[] = { 0x100000, 0x300000, 0x3F0000 };
    sis_mode m;
    int i, barsize = 0, nodisplay = 0, secs = 10, distinct = 0;
    uint32_t at = 0, got = 0, n, sum, k;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "barsize")) barsize = 1;
        else if (!strcmp(argv[i], "nodisplay")) nodisplay = 1;
        else if (!strncmp(argv[i], "secs=", 5)) secs = atoi(argv[i] + 5);
    }
    sisrun_init(argv, "SIS8MB", "SIS8MB.TXT");
    sis_tq_wanted = 0;                          /* (the queue's area is written here) */
    if (sisrun_open() < 0)
        return 1;
    if (sis.vram_bytes < 8 * MB || sis.fb_bytes < 8 * MB) {
        hx_test("mapped", 0, "%s", sis.vram_bytes < 8 * MB ? "SR0C doesn't say 8 MB" : "BAR0 + 4..8 MB claimed on PCI");
        sisrun_close();
        return 1;
    }
    hx_test("mapped", 1, "8 MB of BAR0 mapped at %08lx (nothing else on PCI claims %08lx-%08lx)",
            (unsigned long)sis.fb_phys, (unsigned long)(sis.fb_phys + LOW), (unsigned long)(sis.fb_phys + 8 * MB - 1));
    if (barsize)
        bar_size("text mode, SR21 as found");
    if (sisrun_mode(640, 480, 16, &m) < 0) {
        sisrun_close();
        return 1;
    }
    hx_log("SIS8MB-WINDOW after the mode set: sr06=%02x sr20=%02x sr21=%02x (D7 %u, D[6:5] %u)",
           sis_sr_read(SIS_SR_GFX_MODE), sis_sr_read(SIS_SR_LFB_BASE), sis_sr_read(SIS_SR_LFB_CTRL),
           sis_sr_read(SIS_SR_LFB_CTRL) >> 7, (sis_sr_read(SIS_SR_LFB_CTRL) >> 5) & 3);

    /* before D7 (the P3's BIOS sets D7 itself, SR21 = 9Bh: this step sets the 4 MB value, base | 60h) */
    sisrun_step("before: SR21 = (SR21 & 1F) | 60h (a 4 MB window), 100000 (4 KB) written with a pattern, then 500000 "
                "(4 KB) read");
    sis_sr_write(SIS_SR_LFB_CTRL, (uint8_t)((sis_sr_read(SIS_SR_LFB_CTRL) & 0x1F) | 0x60));
    hx_log("SIS8MB-WINDOW sr21 now %02x (the mode set left %02x)", sis_sr_read(SIS_SR_LFB_CTRL), sis_mode_sr21);
    wr_pat(0x100000, 4096, 0x11);
    n = matches(0x500000, 0x100000, 4096, 0x11);
    {
        volatile uint32_t *p = (volatile uint32_t *)(sis.fb + 0x500000);
        uint32_t ones = 0;
        for (k = 0; k < 1024; k++)
            ones += p[k] == 0xFFFFFFFFu;
        hx_log("SIS8MB-BEFORE 500000 reads: %lu of 1024 dwords the pattern at 100000, %lu ffffffff, the first %08lx",
               (unsigned long)n, (unsigned long)ones, (unsigned long)p[0]);
        hx_test("before", 1, "%s", n == 1024 ? "the window wraps at 4 MB" : ones == 1024 ? "nothing answers above 4 MB"
                : "other (see SIS8MB-BEFORE)");
    }

    /* D7 */
    sisrun_step("window-8mb: SR21 = (SR21 & 1F) | 80 (X.Org's 8192 KB value)");
    sis_window_8mb(1);
    hx_log("SIS8MB-WINDOW sr21 now %02x", sis_sr_read(SIS_SR_LFB_CTRL));
    if (barsize)
        bar_size("with SR21 D7");

    sisrun_step("window-low: 4 KB patterns at 000000, 100000, 200000, 300000, 3f0000 written, then read back");
    for (k = 0; k < 5; k++)
        wr_pat(lows[k], 4096, 0x22);
    for (k = 0, sum = 0; k < 5; k++) {
        n = rd_pat(lows[k], 4096, 0x22, &at, &got);
        if (n)
            hx_log("SIS8MB-LOW %06lx: %lu of 1024 dwords wrong, the first at %06lx: %08lx, want %08lx",
                   (unsigned long)lows[k], (unsigned long)n, (unsigned long)at, (unsigned long)got,
                   (unsigned long)pat(at, 0x22));
        sum += n;
    }
    hx_test("window-low", sum == 0, "%lu dwords wrong in the low 4 MB with D7 set", (unsigned long)sum);

    sisrun_step("alias: 200000 (4 KB) = pattern A, then 600000 (4 KB) = pattern B, both read back");
    wr_pat(0x200000, 4096, 0xA5);
    wr_pat(0x600000, 4096, 0x5A);
    n = rd_pat(0x200000, 4096, 0xA5, &at, &got);
    k = rd_pat(0x600000, 4096, 0x5A, &at, &got);
    {
        const uint32_t became_b = matches(0x200000, 0x600000, 4096, 0x5A);
        distinct = n == 0 && k == 0;
        hx_log("SIS8MB-ALIAS 200000: %lu of 1024 dwords changed (%lu to 600000's pattern); 600000: %lu wrong",
               (unsigned long)n, (unsigned long)became_b, (unsigned long)k);
        hx_test("alias", distinct, "%s", distinct ? "6 MB is its own memory" : became_b == 1024 ?
                "6 MB aliases 2 MB" : "other (see SIS8MB-ALIAS)");
    }

    sisrun_step("line: 000000-007fff = pattern C, then 3f8000-407fff = an address pattern, all read back");
    wr_pat(0x000000, 0x8000, 0xC3);
    wr_pat(0x3F8000, 0x10000, 0x77);
    n = rd_pat(0x3F8000, 0x8000, 0x77, &at, &got);
    k = rd_pat(0x400000, 0x8000, 0x77, &at, &got);
    sum = rd_pat(0x000000, 0x8000, 0xC3, &at, &got);
    hx_log("SIS8MB-LINE under 4 MB %lu wrong, over %lu wrong, 000000-007fff %lu changed", (unsigned long)n,
           (unsigned long)k, (unsigned long)sum);
    hx_test("line", n == 0 && k == 0 && sum == 0, "across 4 MB: %lu + %lu wrong, %lu changed at 0", (unsigned long)n,
            (unsigned long)k, (unsigned long)sum);

    sisrun_step("upper: 400000-7fffff written with an address pattern by the CPU, then read back by MB");
    for (k = 0; k < 4; k++)
        wr_pat(LOW + k * MB, MB, 0x99);
    for (k = 0, sum = 0; k < 4; k++) {
        n = rd_pat(LOW + k * MB, MB, 0x99, &at, &got);
        hx_log("SIS8MB-UPPER %06lx-%06lx: %lu of 262144 dwords wrong%s", (unsigned long)(LOW + k * MB),
               (unsigned long)(LOW + (k + 1) * MB - 1), (unsigned long)n, n ? "" : " (all right)");
        if (n)
            hx_log("SIS8MB-UPPER first wrong at %06lx: %08lx, want %08lx", (unsigned long)at, (unsigned long)got,
                   (unsigned long)pat(at, 0x99));
        sum += n;
    }
    n = 0;
    for (k = 0; k < 3; k++)                     /* (window-low's blocks the later steps didn't write) */
        n += rd_pat(kept[k], 4096, 0x22, &at, &got);
    hx_test("upper-4mb", sum == 0 && n == 0, "%lu dwords wrong above 4 MB; %lu changed below", (unsigned long)sum,
            (unsigned long)n);
    distinct = distinct && sum == 0 && n == 0;

    if (!distinct)
        hx_log("SIS8MB-SKIP the engine and display steps: the upper 4 MB isn't distinct memory through the window");
    else {
        engine_cases();
        if (!nodisplay && !sis_dead)
            display_case(m.pitch_bytes, secs);
    }
    sisrun_step("window-8mb off: SR21 as the mode set left it (%02x)", sis_mode_sr21);
    sis_window_8mb(0);
    sisrun_close();
    return 0;
}
