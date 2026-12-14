/* pm2probe.c - PM2PROBE: the 3Dlabs Permedia 2's first step (PM0 of the SiS 6326 and Permedia 2 plan,
 * docs/permedia2.md). The card: bench E's Creative CT6610 (TI's TVP4020, PCI 104C:3D07, 4 MB SGRAM).
 *
 *   PM2PROBE [--out DIR]
 *
 * Reads, in this order (the research notes' S0 list, ~/bench-archive/ct6610-src/notes/ct6610.md section 8):
 *   1. PCI configuration space 00h-F8h, with no BAR sizing. FCh is NOT read: it is the indirect data port, and a read
 *      fetches whatever region and offset F8h names, which could be the output FIFO.
 *   PM2PROBE [nobios=1] [fbread=1]   (nobios: no INT 10h at all; fbread: one read each of the frame buffer - by
 *   hand; "nobios" and "fbread" alone too)
 *   2. Region 0 through BAR0 (sys_map_phys; only when the BIOS left memory decoding on): the control registers, the
 *      memory control registers (MemConfig's banks, SGRAM, timings; the free-running Count over 20 ms as a clock
 *      estimate), the video timing registers 0x3000-0x3080, and LineCount sampled for 60 ms beside port 3DAh's
 *      retrace bit.
 *   3. The RAMDAC's indexed registers that read back (cursor control, colour mode, mode control, palette page, misc
 *      control, both clock status registers, colour key), its direct pixel mask, read address and cursor position.
 *      The PLL registers are write-only and not touched.
 *   4. SR05 and GR09 (the Permedia 2's VGA extensions), the misc output register and the BIOS's video mode.
 *   5. VBE: 4F00, 4F03, 4F01 for every listed mode, 4F07's get display start (and on VBE 3 its scheduled-flip
 *      status), 4F0A's protected-mode table: queries only, no mode set, no display start set.
 *   6. The video BIOS's shadow at C000:0: size byte, checksum, readable strings, the PCI data structure, the last
 *      bytes (where the flash keeps the subsystem IDs); the flash itself through the ROM BAR only if the BIOS left
 *      that BAR decoding.
 *
 * Writes: the RAMDAC's index (region 0 + 0x4000, the palette write address) to select the indexed registers, put
 * back as found; the VGA sequencer and graphics index ports (3C4h, 3CEh) to read SR05 and GR09, put back. Nothing
 * else on the card is written: no BAR sizing, no config F8h, no aperture or ROM enable, no mode, no display start.
 * Never read: region 0's 0x2000-0x2FFF (each read takes a word out of the output FIFO) and 0x8000 up (the graphics
 * registers, which read back right only after a Sync): rd0() refuses both. Nor the RAMDAC's auto-incrementing data
 * ports (palette data 0x4008, cursor colour data 0x4028, cursor RAM data 0x4058): a read moves their address on.
 *
 * Register offsets as NetBSD's pm2reg.h (BSD) and X.Org's xf86-video-glint 1.2.9 (MIT/X11) use them; bit fields
 * from TI's TVP4020 Hardware Reference (a fact source only). Every line also goes to <out>\PM2PROBE.TXT (out is
 * C:\OUT unless HX_OUT or --out says otherwise).
 *
 * Lines: PM2PROBE-PCI, -BAR, -CFG, -CAP, -CTL, -CHIP, -APER, -FLAGS, -MEM, -MEMCFG, -MCLK, -VTG, -VCTL, -LINE,
 * -DAC, -VGA, -VBE, -MODE, -VBEFN, -BIOS, -PCIR, -STR, -ROM, -SUM; tests "pci", "regs", "dac", "vga", "vbe",
 * "bios". */
#include "hx.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#ifndef HX_BUILD_ID
#  define HX_BUILD_ID "unknown"
#endif

/* Region 0 (BAR0: 128 KB, the second 64 KB the same registers byte-swapped for big-endian hosts). */
#define R0_RESET_STATUS    0x0000u
#define R0_INT_ENABLE      0x0008u
#define R0_INT_FLAGS       0x0010u
#define R0_IN_FIFO_SPACE   0x0018u
#define R0_OUT_FIFO_WORDS  0x0020u      /* (the count only; the FIFO itself is at 0x2000 and never read) */
#define R0_DMA_COUNT       0x0030u
#define R0_ERROR_FLAGS     0x0038u
#define R0_VCLK_CTL        0x0040u
#define R0_APERTURE_ONE    0x0050u
#define R0_APERTURE_TWO    0x0058u
#define R0_DMA_CONTROL     0x0060u
#define R0_FIFO_DISCON     0x0068u
#define R0_CHIP_CONFIG     0x0070u
#define R0_MEM_CONTROL     0x1040u
#define R0_BOOT_ADDRESS    0x1080u
#define R0_MEM_CONFIG      0x10C0u      /* (a write reboots the memory: read only, here and anywhere before PM1) */
#define R0_BYPASS_MASK     0x1100u
#define R0_FB_WRITE_MASK   0x1140u
#define R0_COUNT           0x1180u      /* (free-running, MClk) */
#define R0_SCREEN_BASE     0x3000u
#define R0_SCREEN_STRIDE   0x3008u
#define R0_HTOTAL          0x3010u
#define R0_HG_END          0x3018u
#define R0_HB_END          0x3020u
#define R0_HS_START        0x3028u
#define R0_HS_END          0x3030u
#define R0_VTOTAL          0x3038u
#define R0_VB_END          0x3040u
#define R0_VS_START        0x3048u
#define R0_VS_END          0x3050u
#define R0_VIDEO_CONTROL   0x3058u
#define R0_INTERRUPT_LINE  0x3060u
#define R0_DISPLAY_DATA    0x3068u
#define R0_LINE_COUNT      0x3070u
#define R0_FIFO_CONTROL    0x3078u
#define R0_SCREEN_BASE_R   0x3080u
#define R0_DAC_WRITE_ADDR  0x4000u      /* (also the index of the indexed registers) */
#define R0_DAC_PIXEL_MASK  0x4010u
#define R0_DAC_READ_ADDR   0x4018u
#define R0_DAC_CURCOL_ADDR 0x4020u
#define R0_DAC_INDEX_DATA  0x4050u
#define R0_DAC_CURSOR_XL   0x4060u
#define R0_DAC_CURSOR_XH   0x4068u
#define R0_DAC_CURSOR_YL   0x4070u
#define R0_DAC_CURSOR_YH   0x4078u
#define R0_MAP_BYTES       0x8000u      /* control, memory, FIFO, video, RAMDAC, streams, VGA: not the graphics regs */

/* The RAMDAC's indexed registers that read back (the clock programs 20h-28h and 30h-32h are write-only). */
#define DAC_CURSOR_CONTROL 0x06
#define DAC_COLOR_MODE     0x18
#define DAC_MODE_CONTROL   0x19
#define DAC_PALETTE_PAGE   0x1C
#define DAC_MISC_CONTROL   0x1E
#define DAC_PIXCLK_STATUS  0x29
#define DAC_MEMCLK_STATUS  0x33
#define DAC_KEY_CONTROL    0x40
#define DAC_KEY_OVERLAY    0x41
#define DAC_KEY_RED        0x42
#define DAC_KEY_GREEN      0x43
#define DAC_KEY_BLUE       0x44

/* ---- Output: every line through the shim (COM1, the screen, HX_LOGFILE) and into <out>\PM2PROBE.TXT ---- */
static FILE *txt;
static int no_bios;                     /* no INT 10h: the ports aren't the card's, or its VGA is off, or its memory
                                           controller doesn't answer (or "nobios" asked) */
static int fb_read;                     /* "fbread": one read each of the frame buffer through BAR2 and B800:0 (a
                                           memory controller that doesn't answer may hold the bus: last, by hand) */

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
    char buf[288];                      /* (the shim's own line is 300 with its prefix) */
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    {
        /* (with the card's VGA off, no echo through the BIOS's screen: the byte the shim reads says a graphics
           mode for the call alone) */
        volatile uint8_t *bda = (volatile uint8_t *)sys_real_ptr(0x40, 0x49);
        const uint8_t was = *bda;
        if (no_bios)
            *bda = 0x13;
        hx_log("%s", buf);
        *bda = was;
    }
    if (txt) {
        fputs(buf, txt);
        fputc('\n', txt);
        fflush(txt);
    }
}

static void check(const char *name, int pass, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void check(const char *name, int pass, const char *fmt, ...)
{
    char buf[200];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    {
        volatile uint8_t *bda = (volatile uint8_t *)sys_real_ptr(0x40, 0x49);
        const uint8_t was = *bda;
        if (no_bios)
            *bda = 0x13;
        hx_test(name, pass, "%s", buf);
        *bda = was;
    }
    if (txt) {
        fprintf(txt, "HX-TEST %s %s %s\n", name, pass ? "PASS" : "FAIL", buf);
        fflush(txt);
    }
}

static void finish(int code)
{
    if (code == 0 && hx_failures())
        code = HX_FAIL;
    if (txt) {
        fprintf(txt, "HX-DONE %d\n", code);
        fclose(txt);
        txt = NULL;
    }
    hx_done(code);
}

static void open_txt(void)
{
    char path[200];
    snprintf(path, sizeof path, "%s\\PM2PROBE.TXT", hx_args.out);
    txt = fopen(path, "w");
    if (!txt) {
        mkdir(hx_args.out, 0777);
        txt = fopen(path, "w");
    }
    if (txt)
        fprintf(txt, "PM2PROBE build %s\n", HX_BUILD_ID);
    say("PM2PROBE-OUT %s %s", path, txt ? "open" : "could not be opened: COM1 and the screen only");
}

/* ---- PCI ---- */
static const char *pm2_name(uint32_t id)
{
    switch (id) {
    case 0x3D07104Cu: return "TI TVP4020 Permedia 2";
    case 0x00073D3Du: return "3Dlabs Permedia 2";
    case 0x00093D3Du: return "3Dlabs Permedia 2v";      /* (another RAMDAC: its indexed registers aren't read here) */
    default:          return NULL;
    }
}

static const char *bar_kind(uint32_t b)
{
    if (b & 1u)
        return "io";
    if (((b >> 1) & 3u) == 2u)
        return (b & 8u) ? "mem64 pf" : "mem64";
    return (b & 8u) ? "mem pf" : "mem";
}

/* ---- Region 0 ---- */
/* GLOS's window mark (as DOS-GL's programs carry it, gl/src/dgl/glos.c): GLOS (API 2.22 on) runs an unmarked DOS
   program in an NDOS machine whose VGA ports are virtual until it goes full screen; marked, it runs in the system VM
   with the card's own ports. `make glw-check` checks it is here. */
__attribute__((used)) char __pm2_glwin_mark[16] = { 'G', 'L', 'O', 'S', '-', 'G', 'L', 'W', 0, 1 };

static volatile uint32_t *r0;
static uint32_t seen_mem_config;                /* (MemConfig as region 0 read it: looked for in the BIOS image) */
static int have_mem_config;
static int ports_real = -1;             /* -1 not known (region 0 not read), 0 virtual, 1 the card's */
static long chip_config = -1;           /* ChipConfig as region 0 read it (-1: not read) */

static uint32_t rd0(uint32_t off)
{
    if ((off >= 0x2000u && off < 0x3000u) || off >= R0_MAP_BYTES || (off & 3u))
        return 0xDEADDEADu;             /* (refused: the output FIFO, the graphics registers; see the top) */
    return r0[off >> 2];
}

/* The one register of the card's own written here: the RAMDAC's index. */
static void dac_index(uint8_t i) { r0[R0_DAC_WRITE_ADDR >> 2] = i; }

static uint8_t dac_read(uint8_t idx)
{
    int k;
    dac_index(idx);
    for (k = 0; k < 5; k++)             /* (bus reads between the index and the data, as X's DAC delay) */
        (void)rd0(R0_IN_FIFO_SPACE);
    return (uint8_t)(rd0(R0_DAC_INDEX_DATA) & 0xFFu);
}

static void flag_names(char *out, size_t n, uint32_t v, const char *const *names, int count)
{
    int i, len = 0;
    out[0] = 0;
    for (i = 0; i < count && len < (int)n - 1; i++)
        if ((v >> i) & 1u)
            len += snprintf(out + len, n - (size_t)len, "%s%s", len ? "," : "", names[i]);
    if (!len)
        snprintf(out, n, "none");
}

static void aperture_line(const char *name, uint32_t a)
{
    static const char *const swap[4] = { "standard", "byte-swapped", "halfword-swapped", "reserved" };
    say("PM2PROBE-APER %s=%08lx bytes=%s packed16=%lu read_b=%lu write_b=%lu double_write=%lu read_by_bit31=%lu "
        "svga=%lu rom=%lu", name, (unsigned long)a, swap[a & 3u], (unsigned long)((a >> 3) & 1u),
        (unsigned long)((a >> 4) & 1u), (unsigned long)((a >> 5) & 1u), (unsigned long)((a >> 6) & 1u),
        (unsigned long)((a >> 7) & 1u), (unsigned long)((a >> 8) & 1u), (unsigned long)((a >> 9) & 1u));
}

/* LineCount (0x3070) read back to back, then for 60 ms beside port 3DAh's vertical retrace bit (bit 3): does it move,
 * where does it wrap, how long is a frame. */
static void line_count(uint32_t vtotal)
{
    unsigned first[8], prev, v, lo = 0x7FFu, hi = 0;
    uint32_t t0, t, wrap_first = 0, wrap_last = 0;
    int i, n = 0, changes = 0, wraps = 0, rises = 0, rt, rt_prev;
    for (i = 0; i < 8; i++)
        first[i] = (unsigned)(rd0(R0_LINE_COUNT) & 0x7FFu);
    say("PM2PROBE-LINE back to back: %u %u %u %u %u %u %u %u", first[0], first[1], first[2], first[3], first[4],
        first[5], first[6], first[7]);
    prev = first[7];
    rt_prev = (sys_inb(0x3DA) & 8) != 0;
    t0 = sys_time_us();
    do {
        v = (unsigned)(rd0(R0_LINE_COUNT) & 0x7FFu);
        rt = (sys_inb(0x3DA) & 8) != 0;
        t = sys_time_us();
        n++;
        if (v != prev) {
            changes++;
            if (v < prev) {
                if (!wraps)
                    wrap_first = t;
                wrap_last = t;
                wraps++;
            }
        }
        if (rt && !rt_prev)
            rises++;
        if (v < lo)
            lo = v;
        if (v > hi)
            hi = v;
        prev = v;
        rt_prev = rt;
    } while ((uint32_t)(t - t0) < 60000u);
    say("PM2PROBE-LINE %d reads in %lu us: min=%u max=%u changes=%d wraps=%d frame=%lu us (VTotal %lu); 3DA retrace "
        "rises=%d", n, (unsigned long)(t - t0), lo, hi, changes, wraps,
        wraps > 1 ? (unsigned long)((wrap_last - wrap_first) / (uint32_t)(wraps - 1)) : 0ul, (unsigned long)vtotal,
        rises);
}

/* Region 0's registers; returns 1 if they read as a chip would (MemConfig and ChipConfig not all ones). */
static int region0(uint32_t bar0, int *mem_kb, int *sgram)
{
    static const char *const intf[13] = { "dma", "sync", "-", "error", "vretrace", "scanline", "texinvalid",
                                          "bypassdma", "vsb", "vsa", "vsserial", "ddc", "vsext" };
    static const char *const errf[13] = { "infifo", "outfifo", "message", "dma", "videofifo", "vsb_underflow",
                                          "vsa_overflow", "master", "outdma", "indma_overwrite", "outdma_overwrite",
                                          "vsa_interlace", "vsb_interlace" };
    static const char *const sclk[4] = { "PClk", "PClk/2", "MClk", "MClk/2" };
    static const char *const sync_ctl[4] = { "forced-high", "active-high", "forced-low", "active-low" };
    static const char *const swap_ctl[4] = { "sync-on-frame-blank", "free-running", "limit-to-frame-rate", "reserved" };
    uint32_t reset, cc, fd, vc, ap1, ap2, mc, mcf, boot, c0, c1, t0, t1, ie, ifl, ef;
    uint32_t vtg[17];
    char a[160], b[160];
    int i, ok;

    r0 = (volatile uint32_t *)sys_map_phys(bar0 & ~0xFu, R0_MAP_BYTES);
    if (!r0) {
        say("PM2PROBE-CTL BAR0 %08lx could not be mapped", (unsigned long)bar0);
        return 0;
    }
    reset = rd0(R0_RESET_STATUS);
    if (reset & 0x80000000u) {          /* (a software reset under way: the chip is not to be used) */
        t0 = sys_time_us();
        while ((rd0(R0_RESET_STATUS) & 0x80000000u) && (uint32_t)(sys_time_us() - t0) < 10000u)
            ;
        reset = rd0(R0_RESET_STATUS);
        if (reset & 0x80000000u) {
            say("PM2PROBE-CTL reset_status=%08lx: a reset in progress for 10 ms; region 0 left alone",
                (unsigned long)reset);
            sys_unmap_phys(r0, R0_MAP_BYTES);
            r0 = NULL;
            return 0;
        }
    }
    ie = rd0(R0_INT_ENABLE);
    ifl = rd0(R0_INT_FLAGS);
    ef = rd0(R0_ERROR_FLAGS);
    cc = rd0(R0_CHIP_CONFIG);
    chip_config = (long)cc;
    if (!(cc & 0x02u))                  /* (the VGA off: left in a mode by a killed program; the BIOS hangs) */
        no_bios = 1;
    fd = rd0(R0_FIFO_DISCON);
    ap1 = rd0(R0_APERTURE_ONE);
    ap2 = rd0(R0_APERTURE_TWO);
    say("PM2PROBE-CTL reset_status=%08lx int_enable=%08lx int_flags=%08lx in_fifo_space=%lu out_fifo_words=%lu "
        "dma_count=%lu error_flags=%08lx vclk_ctl=%08lx", (unsigned long)reset, (unsigned long)ie, (unsigned long)ifl,
        (unsigned long)rd0(R0_IN_FIFO_SPACE), (unsigned long)rd0(R0_OUT_FIFO_WORDS),
        (unsigned long)rd0(R0_DMA_COUNT), (unsigned long)ef, (unsigned long)rd0(R0_VCLK_CTL));
    say("PM2PROBE-CTL aperture_one=%08lx aperture_two=%08lx dma_control=%08lx fifo_discon=%08lx chip_config=%08lx",
        (unsigned long)ap1, (unsigned long)ap2, (unsigned long)rd0(R0_DMA_CONTROL), (unsigned long)fd,
        (unsigned long)cc);
    say("PM2PROBE-CHIP base_class_zero=%lu vga=%lu vga_fixed=%lu retry_disable=%lu short_reset=%lu sba=%lu agp=%lu "
        "sclk=%s subsystem_from_rom=%lu; in_disconnect=%lu out_disconnect=%lu gp_active=%lu; vclk=%c recovery=%lu",
        (unsigned long)(cc & 1u), (unsigned long)((cc >> 1) & 1u), (unsigned long)((cc >> 2) & 1u),
        (unsigned long)((cc >> 5) & 1u), (unsigned long)((cc >> 7) & 1u), (unsigned long)((cc >> 8) & 1u),
        (unsigned long)((cc >> 9) & 1u), sclk[(cc >> 10) & 3u], (unsigned long)((cc >> 12) & 1u),
        (unsigned long)(fd & 1u), (unsigned long)((fd >> 1) & 1u), (unsigned long)(fd >> 31),
        "ABC?"[rd0(R0_VCLK_CTL) & 3u], (unsigned long)((rd0(R0_VCLK_CTL) >> 2) & 0xFFu));
    aperture_line("one", ap1);
    aperture_line("two", ap2);
    flag_names(a, sizeof a, ie, intf, 13);
    flag_names(b, sizeof b, ifl, intf, 13);
    say("PM2PROBE-FLAGS enabled: %s; pending: %s%s", a, b, (ifl >> 31) ? " +svga" : "");
    flag_names(a, sizeof a, ef, errf, 13);
    say("PM2PROBE-FLAGS errors: %s", a);

    mc = rd0(R0_MEM_CONTROL);
    boot = rd0(R0_BOOT_ADDRESS);
    mcf = rd0(R0_MEM_CONFIG);
    seen_mem_config = mcf, have_mem_config = 1;
    *mem_kb = (int)((((mcf >> 29) & 3u) + 1u) * 2048u);
    *sgram = !((mc >> 4) & 1u);
    say("PM2PROBE-MEM mem_control=%08lx (%s) boot_address=%08lx (mode register: burst %lu, CAS %lu) mem_config=%08lx "
        "bypass_write_mask=%08lx fb_write_mask=%08lx", (unsigned long)mc, *sgram ? "SGRAM" : "SDRAM",
        (unsigned long)boot, (boot & 7u) < 4u ? 1ul << (boot & 7u) : 0ul, (unsigned long)((boot >> 4) & 7u),
        (unsigned long)mcf, (unsigned long)rd0(R0_BYPASS_MASK), (unsigned long)rd0(R0_FB_WRITE_MASK));
    say("PM2PROBE-MEMCFG banks=%lu (%d KB) trp=%lu trc=%lu trcd=%lu row_charge=%lu tras_min=%lu cas=%lu dead_cycle=%lu "
        "bank_delay=%lu block_write=%lu refresh=%lu burst1=%lu", (unsigned long)(((mcf >> 29) & 3u) + 1u), *mem_kb,
        (unsigned long)(mcf & 7u), (unsigned long)((mcf >> 3) & 15u), (unsigned long)((mcf >> 7) & 7u),
        (unsigned long)((mcf >> 10) & 1u), (unsigned long)((mcf >> 13) & 7u), ((mcf >> 16) & 1u) ? 3ul : 2ul,
        (unsigned long)((mcf >> 17) & 1u), (unsigned long)((mcf >> 18) & 7u), (unsigned long)((mcf >> 21) & 1u),
        (unsigned long)((mcf >> 22) & 0x7Fu), (unsigned long)(mcf >> 31));
    c0 = rd0(R0_COUNT);
    t0 = sys_time_us();
    sys_delay_us(20000);
    c1 = rd0(R0_COUNT);
    t1 = sys_time_us();
    {
        const uint32_t dt = t1 - t0, khz = dt ? (uint32_t)((uint64_t)(c1 - c0) * 1000u / dt) : 0u;
        say("PM2PROBE-MCLK count %08lx then %08lx over %lu us: %lu.%03lu MHz%s", (unsigned long)c0, (unsigned long)c1,
            (unsigned long)dt, (unsigned long)(khz / 1000u), (unsigned long)(khz % 1000u),
            c0 == c1 ? " (not moving)" : "");
        /* (the memory controller's block answering? 2026-12-14's t15/t16: its registers read text cells, 07xxh, and
           Count didn't count. Eight Counts back to back must rise by a few each; MemConfig's shape) */
        {
            uint32_t k[8], rises = 0, cells = 0;
            int j;
            for (j = 0; j < 8; j++)
                k[j] = rd0(R0_COUNT);
            for (j = 1; j < 8; j++)
                rises += k[j] > k[j - 1] && k[j] - k[j - 1] < 2000u;
            cells += (mcf & 0xFF00u) == 0x0700u;
            cells += (rd0(R0_BOOT_ADDRESS) & 0xFF00u) == 0x0700u;
            say("PM2PROBE-MEMCTL counts %08lx %08lx %08lx %08lx %08lx %08lx %08lx %08lx: %lu of 7 rises; MemConfig/"
                "BootAddress text-cell shaped (07xxh): %lu; the memory controller %s", (unsigned long)k[0],
                (unsigned long)k[1], (unsigned long)k[2], (unsigned long)k[3], (unsigned long)k[4], (unsigned long)k[5],
                (unsigned long)k[6], (unsigned long)k[7], (unsigned long)rises, (unsigned long)cells,
                rises >= 6 && khz > 40000u && khz < 90000u && !cells ? "answering" : "NOT ANSWERING");
            check("memctl", rises >= 6 && khz > 40000u && khz < 90000u && !cells,
                  "the memory controller's registers %s (Count %lu kHz, %lu of 7 rises)",
                  rises >= 6 && khz > 40000u && khz < 90000u && !cells ? "answer" : "don't answer: no BIOS call",
                  (unsigned long)khz, (unsigned long)rises);
            if (!(rises >= 6 && khz > 40000u && khz < 90000u && !cells))
                no_bios = 1;
        }
    }

    for (i = 0; i < 17; i++)
        vtg[i] = rd0(R0_SCREEN_BASE + 8u * (uint32_t)i);
    vc = vtg[11];
    say("PM2PROBE-VTG screen_base=%05lx stride=%05lx htotal=%lu hg_end=%lu hb_end=%lu hs_start=%lu hs_end=%lu "
        "vtotal=%lu vb_end=%lu vs_start=%lu vs_end=%lu", (unsigned long)vtg[0], (unsigned long)vtg[1],
        (unsigned long)vtg[2], (unsigned long)vtg[3], (unsigned long)vtg[4], (unsigned long)vtg[5],
        (unsigned long)vtg[6], (unsigned long)vtg[7], (unsigned long)vtg[8], (unsigned long)vtg[9],
        (unsigned long)vtg[10]);
    say("PM2PROBE-VTG video_control=%08lx interrupt_line=%lu display_data=%08lx line_count=%lu fifo_control=%08lx "
        "screen_base_right=%05lx", (unsigned long)vc, (unsigned long)vtg[12], (unsigned long)vtg[13],
        (unsigned long)vtg[14], (unsigned long)vtg[15], (unsigned long)vtg[16]);
    say("PM2PROBE-VCTL enable=%lu blank=%s line_double=%lu hsync=%s vsync=%s bypass_pending=%lu gp_pending=%lu swap=%s "
        "stereo=%lu data64=%lu", (unsigned long)(vc & 1u), (vc & 2u) ? "active-low" : "active-high",
        (unsigned long)((vc >> 2) & 1u), sync_ctl[(vc >> 3) & 3u], sync_ctl[(vc >> 5) & 3u],
        (unsigned long)((vc >> 7) & 1u), (unsigned long)((vc >> 8) & 1u), swap_ctl[(vc >> 9) & 3u],
        (unsigned long)((vc >> 11) & 1u), (unsigned long)((vc >> 16) & 1u));
    line_count(vtg[7]);
    ok = mcf != 0xFFFFFFFFu && cc != 0xFFFFFFFFu;
    check("regs", ok, "region 0 at %08lx: chip_config %08lx, mem_config %08lx (%d KB, %s)", (unsigned long)(bar0 & ~0xFu),
          (unsigned long)cc, (unsigned long)mcf, *mem_kb, *sgram ? "SGRAM" : "SDRAM");
    return ok;
}

/* The RAMDAC: the direct registers that don't move on when read, then the indexed ones through the write address,
 * which is put back as found. Returns 1 if the index was put back. */
static int ramdac(void)
{
    static const char *const fmt[16] = { "CI8", "RGB332", "RGB232off", "RGBA2321", "RGBA5551", "RGBA4444", "RGB565",
                                         "7?", "RGBA8888", "RGB888", "10?", "11?", "12?", "13?", "14?", "15?" };
    static const char *const curmode[4] = { "off", "3-colour", "XGA", "X11" };
    uint8_t was, io_was, cur, cm, mdc, pp, misc, pck, mck, kc, ko, kr, kg, kb, now;
    uint32_t t0;
    int room = 0;

    was = (uint8_t)(rd0(R0_DAC_WRITE_ADDR) & 0xFFu);
    io_was = sys_inb(0x3C8);
    say("PM2PROBE-DAC write_addr=%02x (port 3C8h %02x) pixel_mask=%02lx read_addr=%02lx cursor_colour_addr=%02lx "
        "cursor x=%lu y=%lu", was, io_was, (unsigned long)(rd0(R0_DAC_PIXEL_MASK) & 0xFFu),
        (unsigned long)(rd0(R0_DAC_READ_ADDR) & 0xFFu), (unsigned long)(rd0(R0_DAC_CURCOL_ADDR) & 0xFFu),
        (unsigned long)((rd0(R0_DAC_CURSOR_XL) & 0xFFu) | (rd0(R0_DAC_CURSOR_XH) & 0xFFu) << 8),
        (unsigned long)((rd0(R0_DAC_CURSOR_YL) & 0xFFu) | (rd0(R0_DAC_CURSOR_YH) & 0xFFu) << 8));
    /* (X and NetBSD wait for input FIFO room before a RAMDAC write: the same here, bounded) */
    t0 = sys_time_us();
    while (!(room = rd0(R0_IN_FIFO_SPACE) != 0) && (uint32_t)(sys_time_us() - t0) < 10000u)
        ;
    if (!room) {
        say("PM2PROBE-DAC no input FIFO room for 10 ms: the indexed registers not read");
        check("dac", 0, "no FIFO room; nothing written");
        return 0;
    }
    cur = dac_read(DAC_CURSOR_CONTROL);
    cm = dac_read(DAC_COLOR_MODE);
    mdc = dac_read(DAC_MODE_CONTROL);
    pp = dac_read(DAC_PALETTE_PAGE);
    misc = dac_read(DAC_MISC_CONTROL);
    pck = dac_read(DAC_PIXCLK_STATUS);
    mck = dac_read(DAC_MEMCLK_STATUS);
    kc = dac_read(DAC_KEY_CONTROL);
    ko = dac_read(DAC_KEY_OVERLAY);
    kr = dac_read(DAC_KEY_RED);
    kg = dac_read(DAC_KEY_GREEN);
    kb = dac_read(DAC_KEY_BLUE);
    dac_index(was);
    now = (uint8_t)(rd0(R0_DAC_WRITE_ADDR) & 0xFFu);
    say("PM2PROBE-DAC idx 06=%02x 18=%02x 19=%02x 1c=%02x 1e=%02x 29=%02x 33=%02x 40=%02x 41=%02x 42=%02x 43=%02x "
        "44=%02x", cur, cm, mdc, pp, misc, pck, mck, kc, ko, kr, kg, kb);
    say("PM2PROBE-DAC cursor=%s ram_addr=%u select=%u size=%s; colour_mode=%s gui=%u rgb=%u truecolor=%u; "
        "double_buffer static=%u dynamic=%u front=%u", curmode[cur & 3u], (cur >> 2) & 3u, (cur >> 4) & 3u,
        (cur & 0x40u) ? "64x64" : "32x32", fmt[cm & 15u], (cm >> 4) & 1u, (cm >> 5) & 1u, (cm >> 7) & 1u,
        (mdc >> 1) & 1u, (mdc >> 2) & 1u, !(mdc & 1u));
    say("PM2PROBE-DAC misc: powerdown=%u palette_bits=%u hsync_inv=%u vsync_inv=%u pedestal=%u sync_on_green=%u; "
        "pixel_pll_locked=%u mem_pll_locked=%u; key: overlay=%u r=%u g=%u b=%u polarity=%u values %02x %02x %02x %02x",
        misc & 1u, (misc & 2u) ? 8u : 6u, (misc >> 2) & 1u, (misc >> 3) & 1u, (misc >> 4) & 1u, (misc >> 5) & 1u,
        (pck >> 4) & 1u, (mck >> 4) & 1u, kc & 1u, (kc >> 1) & 1u, (kc >> 2) & 1u, (kc >> 3) & 1u, (kc >> 4) & 1u, ko,
        kr, kg, kb);
    check("dac", now == was, "write address %02x as found, %02x after (port 3C8h %02x after)", was, now,
          sys_inb(0x3C8));
    return now == was;
}

/* SR05 (the VGA control register: VGA display or the graphics processor's timing) and GR09 (Mode640), each index
 * port put back. */
static uint8_t vga_regs(void)
{
    const uint8_t sri = sys_inb(0x3C4), gri = sys_inb(0x3CE);
    uint8_t sr05, gr09, sri2, gri2;
    const uint8_t mode = *(volatile uint8_t *)sys_real_ptr(0x40, 0x49);
    sys_outb(0x3C4, 0x05);
    sr05 = sys_inb(0x3C5);
    sys_outb(0x3C4, sri);
    sys_outb(0x3CE, 0x09);
    gr09 = sys_inb(0x3CF);
    sys_outb(0x3CE, gri);
    sri2 = sys_inb(0x3C4);
    gri2 = sys_inb(0x3CE);
    say("PM2PROBE-VGA sr05=%02x host_memory=%u host_dac=%u svga_irq=%u vga_display=%u dac_addr2=%u dac_addr3=%u "
        "vtg=%u; gr09=%02x bank_a=%u bank_b=%u start_bit16=%u mode640=%u; misc=%02x bios_mode=%02x", sr05, sr05 & 1u,
        (sr05 >> 1) & 1u, (sr05 >> 2) & 1u, (sr05 >> 3) & 1u, (sr05 >> 4) & 1u, (sr05 >> 5) & 1u, (sr05 >> 6) & 1u,
        gr09, gr09 & 7u, (gr09 >> 3) & 7u, (gr09 >> 6) & 1u, (gr09 >> 7) & 1u, sys_inb(0x3CC), mode);
    check("vga", sri2 == sri && gri2 == gri, "indexes 3C4h %02x and 3CEh %02x as found (%02x, %02x after)", sri, gri,
          sri2, gri2);
    return sr05;
}

/* ---- VBE ---- */
static uint8_t *vbuf;
static uint16_t vseg;

static int vbe(sys_rmregs *r)
{
    if (sys_rm_int(0x10, r) < 0)
        return -1;
    return (r->eax & 0xFFFF) == 0x004F ? 0 : -1;
}

static const char *far_str(const uint8_t *p, char *out, int n)
{
    uint16_t off = (uint16_t)(p[0] | (p[1] << 8)), seg = (uint16_t)(p[2] | (p[3] << 8));
    const char *s = (seg || off) ? (const char *)sys_real_ptr(seg, off) : NULL;
    int i = 0;
    if (s)
        for (; i < n - 1 && s[i] && s[i] >= 32 && s[i] < 127; i++)
            out[i] = s[i];
    out[i] = 0;
    return out;
}

static unsigned le16(const uint8_t *p) { return (unsigned)(p[0] | (p[1] << 8)); }
static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* Every mode's 4F01; counts the linear windows by aperture. Returns the VBE version, 0 when there is none. */
static unsigned vbe_lines(uint32_t bar1, uint32_t bar2, int *vbe_kb, int *on1, int *on2, int *other)
{
    uint16_t list[200];
    unsigned ver;
    int i, n = 0;
    sys_rmregs r;
    char oem[40], vend[40], prod[40], prev[40];

    vbuf = (uint8_t *)sys_dos_alloc(1024, &vseg);
    if (!vbuf) {
        check("vbe", 0, "no DOS memory for the VBE buffers");
        return 0;
    }
    memset(vbuf, 0, 1024);
    memcpy(vbuf, "VBE2", 4);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F00, r.es = vseg, r.edi = 0;
    if (vbe(&r) < 0 || memcmp(vbuf, "VESA", 4) != 0) {
        check("vbe", 0, "4F00 failed (AX=%04lx)", (unsigned long)(r.eax & 0xFFFF));
        return 0;
    }
    ver = le16(vbuf + 4);
    {
        const uint16_t *ml = (const uint16_t *)sys_real_ptr((uint16_t)le16(vbuf + 16), (uint16_t)le16(vbuf + 14));
        for (n = 0; ml && n < 200 && ml[n] != 0xFFFF; n++)    /* (copied first: the list may sit in vbuf itself) */
            list[n] = ml[n];
    }
    *vbe_kb = (int)le16(vbuf + 18) * 64;
    say("PM2PROBE-VBE ver=%x.%x caps=%08lx mem=%d KB oem_rev=%04x modes=%d oem=\"%s\" vendor=\"%s\" product=\"%s\" "
        "rev=\"%s\"", ver >> 8, ver & 0xFF, (unsigned long)le32(vbuf + 10), *vbe_kb,
        ver >= 0x200 ? le16(vbuf + 20) : 0u, n, far_str(vbuf + 6, oem, sizeof oem),
        ver >= 0x200 ? far_str(vbuf + 22, vend, sizeof vend) : "", ver >= 0x200 ? far_str(vbuf + 26, prod, sizeof prod) : "",
        ver >= 0x200 ? far_str(vbuf + 30, prev, sizeof prev) : "");
    check("vbe", 1, "VBE %x.%x, %d modes, %d KB", ver >> 8, ver & 0xFF, n, *vbe_kb);

    memset(&r, 0, sizeof r);
    r.eax = 0x4F03;
    if (sys_rm_int(0x10, &r) < 0)
        say("PM2PROBE-VBEFN 4f03: the call failed");
    else
        say("PM2PROBE-VBEFN 4f03 ax=%04lx current_mode=%04lx", (unsigned long)(r.eax & 0xFFFF),
            (unsigned long)(r.ebx & 0xFFFF));

    for (i = 0; i < n; i++) {
        uint8_t *mi = vbuf + 512;
        unsigned w, h, bpp, pitch, attr;
        uint32_t lfb;
        const char *where;
        char extra[64];
        memset(mi, 0, 256);
        memset(&r, 0, sizeof r);
        r.eax = 0x4F01, r.ecx = list[i], r.es = vseg, r.edi = 512;
        if (vbe(&r) < 0) {
            say("PM2PROBE-MODE m=%03x 4f01 failed (AX=%04lx)", list[i], (unsigned long)(r.eax & 0xFFFF));
            continue;
        }
        attr = le16(mi), w = le16(mi + 0x12), h = le16(mi + 0x14), bpp = mi[0x19], pitch = le16(mi + 0x10);
        lfb = le32(mi + 0x28);
        where = !lfb ? "" : (lfb == (bar1 & ~0xFu) ? "=bar1" : (lfb == (bar2 & ~0xFu) ? "=bar2" : "=other"));
        if (lfb && (attr & 0x80u)) {
            if (lfb == (bar1 & ~0xFu))
                (*on1)++;
            else if (lfb == (bar2 & ~0xFu))
                (*on2)++;
            else
                (*other)++;
        }
        if (ver >= 0x300)
            snprintf(extra, sizeof extra, " lin_pitch=%u lin_pages=%u max_clock=%lu", le16(mi + 0x32), mi[0x35],
                     (unsigned long)le32(mi + 0x3E));
        else
            extra[0] = 0;
        say("PM2PROBE-MODE m=%03x %ux%ux%u model=%u attr=%04x pitch=%u ppl=%u lfb=%08lx%s pages=%u rgba=%u:%u:%u:%u "
            "@%u:%u:%u:%u win_a=%04x/%uK gran=%uK%s", list[i], w, h, bpp, mi[0x1B], attr, pitch,
            bpp >= 8 ? pitch * 8u / (bpp == 15 ? 16u : bpp) : 0u, (unsigned long)lfb, where, mi[0x1D], mi[0x1F],
            mi[0x21], mi[0x23], mi[0x25], mi[0x20], mi[0x22], mi[0x24], mi[0x26], le16(mi + 8), le16(mi + 6),
            le16(mi + 4), extra);
    }

    /* 4F07 BL=01, get display start: AL=4F says the function exists, AH its status in the current mode. */
    memset(&r, 0, sizeof r);
    r.eax = 0x4F07, r.ebx = 0x0001;
    if (sys_rm_int(0x10, &r) < 0)
        say("PM2PROBE-VBEFN 4f07 get: the call failed");
    else
        say("PM2PROBE-VBEFN 4f07 get ax=%04lx (%s, status %lu) first_pixel=%lu first_line=%lu",
            (unsigned long)(r.eax & 0xFFFF), (r.eax & 0xFF) == 0x4F ? "supported" : "not supported",
            (unsigned long)((r.eax >> 8) & 0xFF), (unsigned long)(r.ecx & 0xFFFF), (unsigned long)(r.edx & 0xFFFF));
    if (ver >= 0x300) {                 /* (VBE 3's BL=04: the scheduled flip's status; a query) */
        memset(&r, 0, sizeof r);
        r.eax = 0x4F07, r.ebx = 0x0004;
        if (sys_rm_int(0x10, &r) == 0)
            say("PM2PROBE-VBEFN 4f07 scheduled-status ax=%04lx cx=%04lx", (unsigned long)(r.eax & 0xFFFF),
                (unsigned long)(r.ecx & 0xFFFF));
    }
    /* 4F0A BL=00: the protected-mode table (offsets of SetWindow, SetDisplayStart, SetPalette, the ports list) */
    memset(&r, 0, sizeof r);
    r.eax = 0x4F0A;
    if (sys_rm_int(0x10, &r) == 0 && (r.eax & 0xFFFF) == 0x004F) {
        const uint8_t *t = (const uint8_t *)sys_real_ptr(r.es, (uint16_t)r.edi);
        char line[200];
        int len = snprintf(line, sizeof line, "PM2PROBE-VBEFN 4f0a table=%04x:%04lx len=%lu set_window=%04x "
                           "set_display_start=%04x set_palette=%04x ports:", r.es, (unsigned long)(r.edi & 0xFFFF),
                           (unsigned long)(r.ecx & 0xFFFF), le16(t), le16(t + 2), le16(t + 4));
        if (le16(t + 6)) {
            const uint8_t *p = t + le16(t + 6);
            int k;
            for (k = 0; k < 12 && le16(p) != 0xFFFF && len < 180; k++, p += 2)
                len += snprintf(line + len, sizeof line - (size_t)len, " %04x", le16(p));
            if (le16(p) == 0xFFFF && le16(p + 2) != 0xFFFF && len < 170)
                snprintf(line + len, sizeof line - (size_t)len, " memory %08lx/%u", (unsigned long)le32(p + 2),
                         le16(p + 6));
        }
        say("%s", line);
    } else
        say("PM2PROBE-VBEFN 4f0a ax=%04lx (no protected-mode table)", (unsigned long)(r.eax & 0xFFFF));
    return ver;
}

/* ---- The video BIOS ---- */
static int versionish(const uint8_t *s, int n)
{
    int i;
    for (i = 0; i + 2 < n; i++)
        if ((s[i] >= '0' && s[i] <= '9' && s[i + 1] == '.' && s[i + 2] >= '0' && s[i + 2] <= '9')
            || (i + 6 <= n && (!memcmp(s + i, "ersion", 6) || !memcmp(s + i, "ERSION", 6))))
            return 1;
    return 0;
}

static void bios_lines(uint32_t id, uint32_t subsys, uint32_t rom_bar)
{
    const uint8_t *rom = (const uint8_t *)sys_real_ptr(0xC000, 0);
    unsigned size, i, sum = 0, pcir;
    int shown = 0, later = 0, ok;
    if (!rom || rom[0] != 0x55 || rom[1] != 0xAA) {
        say("PM2PROBE-BIOS no 55AA at C000:0");
        check("bios", 0, "no video BIOS signature");
        return;
    }
    size = rom[2] * 512u;
    if (size > 0x10000u)
        size = 0x10000u;
    for (i = 0; i < size; i++)
        sum += rom[i];
    pcir = le16(rom + 0x18);
    say("PM2PROBE-BIOS size_byte=%02x (%u KB) checksum=%02x entry=%02x %02x %02x pcir_at=%04x", rom[2], size / 1024u,
        sum & 0xFFu, rom[3], rom[4], rom[5], pcir);
    ok = pcir && pcir + 0x18u <= size && !memcmp(rom + pcir, "PCIR", 4);
    if (ok) {
        const uint8_t *p = rom + pcir;
        say("PM2PROBE-PCIR vendor=%04x device=%04x length=%u revision=%u class=%02x%02x%02x image=%u KB code_rev=%04x "
            "code_type=%u last=%u", le16(p + 4), le16(p + 6), le16(p + 10), p[12], p[15], p[14], p[13],
            le16(p + 16) / 2u, le16(p + 18), p[20], (p[21] >> 7) & 1u);
        ok = le16(p + 4) == (id & 0xFFFFu) && le16(p + 6) == (id >> 16);
    } else
        say("PM2PROBE-PCIR no PCI data structure at %04x", pcir);
    check("bios", ok, "55AA, %u KB, PCI data structure %s", size / 1024u,
          ok ? "names this chip" : "missing or for another ID");

    /* The image kept (<out>\PM2ROM.BIN, for the host), and where it may set the memory clock or the memory's timings:
       the RAMDAC's indices 30h-32h (MClk's M, N, P) as immediates (B0 30 / B0 31 / B0 32: mov al, imm) within 64
       bytes of each other, and the MemConfig value read (as a dword) with the bytes around it */
    {
        char path[200];
        FILE *f;
        unsigned k, found = 0;
        snprintf(path, sizeof path, "%s\\PM2ROM.BIN", hx_args.out);
        if ((f = fopen(path, "wb")) != NULL) {
            for (k = 0; k < size; k++)
                fputc(rom[k], f);
            fclose(f);
            say("PM2PROBE-ROM image %u bytes in %s", size, path);
        }
        for (k = 0; k + 1 < size && found < 8; k++)
            if (rom[k] == 0xB0 && rom[k + 1] == 0x30) {
                unsigned j, n31 = 0, n32 = 0;
                for (j = k + 2; j + 1 < size && j < k + 64; j++)
                    n31 |= rom[j] == 0xB0 && rom[j + 1] == 0x31, n32 |= rom[j] == 0xB0 && rom[j + 1] == 0x32;
                if (n31 && n32) {
                    char line[160];
                    int len = snprintf(line, sizeof line, "PM2PROBE-ROMMCLK mov al,30h at %04x (31h, 32h follow):", k);
                    for (j = k; j < k + 24 && j < size && len < 150; j++)
                        len += snprintf(line + len, sizeof line - (size_t)len, " %02x", rom[j]);
                    say("%s", line);
                    found++;
                }
            }
        if (!found)
            say("PM2PROBE-ROMMCLK no mov al,30h/31h/32h group: the BIOS may not set MClk (it ran at the power-on 50.11 "
                "MHz)");
        if (have_mem_config) {
            const uint32_t mc = seen_mem_config;
            unsigned hits = 0;
            for (k = 0; k + 4 <= size && hits < 4; k++)
                if (rom[k] == (mc & 0xFFu) && rom[k + 1] == ((mc >> 8) & 0xFFu) && rom[k + 2] == ((mc >> 16) & 0xFFu)
                    && rom[k + 3] == mc >> 24) {
                    char line[200];
                    unsigned j;
                    int len = snprintf(line, sizeof line, "PM2PROBE-ROMMEMCFG %08lx at %04x:", (unsigned long)mc, k);
                    for (j = k >= 16 ? k - 16 : 0; j < k + 20 && j < size && len < 190; j++)
                        len += snprintf(line + len, sizeof line - (size_t)len, " %02x", rom[j]);
                    say("%s", line);
                    hits++;
                }
            if (!hits)
                say("PM2PROBE-ROMMEMCFG %08lx not in the image (the board's straps, or built at run time)",
                    (unsigned long)mc);
        }
    }

    /* The readable strings: the first eight of 10+ characters, then up to four later ones that look like versions */
    for (i = 0; i < size; ) {
        unsigned j = i;
        while (j < size && rom[j] >= 32 && rom[j] < 127)
            j++;
        if (j - i >= 10 && (shown < 8 || (later < 4 && versionish(rom + i, (int)(j - i))))) {
            char s[76];
            unsigned k = j - i < sizeof s - 1 ? j - i : (unsigned)sizeof s - 1;
            memcpy(s, rom + i, k);
            s[k] = 0;
            say("PM2PROBE-STR c000:%04x \"%s\"%s", i, s, j - i > k ? "..." : "");
            if (shown < 8)
                shown++;
            else
                later++;
        }
        i = j > i ? j : i + 1;
    }

    /* The flash keeps the subsystem IDs in its last four bytes (FFFCh vendor, FFFEh device). The shadow holds only
     * the image (size_byte x 512), so C000:FFFC is the flash's FFFC only when the image is 64 KB. */
    if (size >= 4u) {
        const uint8_t *e = rom + size - 4u, *f = (const uint8_t *)sys_real_ptr(0xC000, 0xFFFC);
        say("PM2PROBE-ROM image end c000:%04x %02x %02x %02x %02x; c000:fffc %02x %02x %02x %02x (as subsystem "
            "%04x:%04x; %s); config 2Ch %04lx:%04lx", size - 4u, e[0], e[1], e[2], e[3], f[0], f[1], f[2], f[3],
            le16(f), le16(f + 2), size >= 0x10000u ? "the image's own end" : "past the image",
            (unsigned long)(subsys & 0xFFFFu), (unsigned long)(subsys >> 16));
    }
    if ((rom_bar & 1u) && (rom_bar & 0xFFFFF800u)) {
        volatile uint8_t *fl = (volatile uint8_t *)sys_map_phys(rom_bar & 0xFFFFF800u, 0x10000u);
        if (fl) {
            say("PM2PROBE-ROM flash at %08lx: %02x %02x, size_byte %02x; fffc: %02x %02x %02x %02x",
                (unsigned long)(rom_bar & 0xFFFFF800u), fl[0], fl[1], fl[2], fl[0xFFFC], fl[0xFFFD], fl[0xFFFE],
                fl[0xFFFF]);
            sys_unmap_phys(fl, 0x10000u);
        } else
            say("PM2PROBE-ROM flash at %08lx could not be mapped", (unsigned long)(rom_bar & 0xFFFFF800u));
    } else
        say("PM2PROBE-ROM rom bar %08lx: not decoding; the flash's own FFFC-FFFF need it on (a config write), not "
            "done in PM0", (unsigned long)rom_bar);
}

int main(int argc, char **argv)
{
    int bus, dev, found = 0, bx = 0, dx = 0, i, row, mem_kb = 0, sgram = 0, vbe_kb = 0, on1 = 0, on2 = 0, other = 0;
    int regs_ok = 0;
    uint32_t cfg[64], id = 0, cmd, bar0, bar1, bar2, rom_bar, subsys;
    unsigned ver = 0;
    uint8_t sr05;
    const char *name = NULL;

    {
        /* (its own words taken out before hx sees them: hx_init refuses any it doesn't know, bench E 2026-12-14's
           "HX-ARGS unknown argument nobios") */
        char *hxv[32];
        int hxc = 0;
        hxv[hxc++] = argv[0];
        for (i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "nobios") || !strcmp(argv[i], "nobios=1"))
                no_bios = 1;
            else if (!strcmp(argv[i], "fbread") || !strcmp(argv[i], "fbread=1"))
                fb_read = 1;
            else if (strcmp(argv[i], "nobios=0") && strcmp(argv[i], "fbread=0") && hxc < 31)
                hxv[hxc++] = argv[i];
        }
        hxv[hxc] = NULL;
        hx_init(hxc, hxv, "pm2probe");
    }
    open_txt();
    for (bus = 0; bus < 16 && !found; bus++)    /* (bench E's card is at 02:04.0, behind a bridge) */
        for (dev = 0; dev < 32 && !found; dev++) {
            id = mga_pci_read32(bus, dev, 0, 0);
            if ((name = pm2_name(id)) != NULL)
                found = 1, bx = bus, dx = dev;
        }
    if (!found) {
        check("pci", 0, "no Permedia 2 (104C:3D07, 3D3D:0007, 3D3D:0009) on PCI buses 0-15");
        finish(1);
    }
    check("pci", 1, "%s (%04lx:%04lx) at %02x:%02x.0", name, (unsigned long)(id & 0xFFFFu), (unsigned long)(id >> 16),
          bx, dx);

    /* 1. Configuration space, 00h-F8h (FCh, the indirect data port, not read) */
    for (i = 0; i < 63; i++)
        cfg[i] = mga_pci_read32(bx, dx, 0, i * 4);
    cfg[63] = 0;
    for (row = 0; row < 4; row++) {
        char line[200];
        int k, len = snprintf(line, sizeof line, "PM2PROBE-CFG %02x:", row * 64);
        for (k = 0; k < 16; k++)
            len += row * 16 + k == 63 ? snprintf(line + len, sizeof line - (size_t)len, " --------")
                                      : snprintf(line + len, sizeof line - (size_t)len, " %08lx",
                                                 (unsigned long)cfg[row * 16 + k]);
        say("%s", line);
    }
    cmd = cfg[1];
    bar0 = cfg[4], bar1 = cfg[5], bar2 = cfg[6], rom_bar = cfg[12], subsys = cfg[11];
    say("PM2PROBE-PCI bus=%02x dev=%02x id=%04lx:%04lx (%s) rev=%02lx class=%06lx cmd=%04lx status=%04lx "
        "subsys=%04lx:%04lx irq=%lu pin=%lu latency=%lu min_gnt=%lu max_lat=%lu", bx, dx, (unsigned long)(id & 0xFFFFu),
        (unsigned long)(id >> 16), name, (unsigned long)(cfg[2] & 0xFFu), (unsigned long)(cfg[2] >> 8),
        (unsigned long)(cmd & 0xFFFFu), (unsigned long)(cmd >> 16), (unsigned long)(subsys & 0xFFFFu),
        (unsigned long)(subsys >> 16), (unsigned long)(cfg[15] & 0xFFu), (unsigned long)((cfg[15] >> 8) & 0xFFu),
        (unsigned long)((cfg[3] >> 8) & 0xFFu), (unsigned long)((cfg[15] >> 16) & 0xFFu),
        (unsigned long)(cfg[15] >> 24));
    say("PM2PROBE-BAR bar0=%08lx (%s) bar1=%08lx (%s, 8 MB-aligned %s) bar2=%08lx (%s, 8 MB-aligned %s) rom=%08lx "
        "(decoding %lu) cap_ptr=%02lx f8=%08lx", (unsigned long)bar0, bar_kind(bar0), (unsigned long)bar1,
        bar_kind(bar1), (bar1 & 0x7FFFF0u) ? "no" : "yes", (unsigned long)bar2, bar_kind(bar2),
        (bar2 & 0x7FFFF0u) ? "no" : "yes", (unsigned long)rom_bar, (unsigned long)(rom_bar & 1u),
        (unsigned long)(cfg[13] & 0xFFu), (unsigned long)cfg[62]);
    if ((cmd >> 16) & 0x10u) {          /* (a capability list: AGP's, when the AGPCapable strap is set) */
        uint32_t p = cfg[13] & 0xFCu;
        int guard = 0;
        while (p && p < 0xF8u && guard++ < 8) {
            const uint32_t h = cfg[p / 4];
            if ((h & 0xFFu) == 0x02u)
                say("PM2PROBE-CAP %02lx AGP %lu.%lu status=%08lx command=%08lx", (unsigned long)p,
                    (unsigned long)((h >> 20) & 15u), (unsigned long)((h >> 16) & 15u), (unsigned long)cfg[p / 4 + 1],
                    (unsigned long)cfg[p / 4 + 2]);
            else
                say("PM2PROBE-CAP %02lx id=%02lx", (unsigned long)p, (unsigned long)(h & 0xFFu));
            p = (h >> 8) & 0xFCu;
        }
    } else
        say("PM2PROBE-CAP none (status bit 4 clear; cap_ptr %02lx)", (unsigned long)(cfg[13] & 0xFFu));

    /* 2 and 3. Region 0 and the RAMDAC, only if the BIOS left memory decoding on (turning it on is a write) */
    if (!(cmd & 2u) || (bar0 & 1u) || !(bar0 & ~0xFu)) {
        say("PM2PROBE-CTL memory decoding off (cmd %04lx) or no BAR0 (%08lx): region 0 not read",
            (unsigned long)(cmd & 0xFFFFu), (unsigned long)bar0);
        check("regs", 0, "region 0 not reachable without a write");
    } else {
        regs_ok = region0(bar0, &mem_kb, &sgram);
        if (id == 0x00093D3Du)
            say("PM2PROBE-DAC a Permedia 2v: its RAMDAC's index is 16 bits wide elsewhere; not read");
        else if (regs_ok) {
            /* (the VGA's ports the card's? port 3C8h written must show in region 0's DAC write index; put back) */
            const uint8_t w = (uint8_t)(rd0(R0_DAC_WRITE_ADDR) & 0xFFu);
            uint8_t seen, back;
            sys_outb(0x3C8, (uint8_t)(w ^ 0xA5u));
            seen = (uint8_t)(rd0(R0_DAC_WRITE_ADDR) & 0xFFu);
            sys_outb(0x3C8, w);
            back = (uint8_t)(rd0(R0_DAC_WRITE_ADDR) & 0xFFu);
            dac_index(w);
            ports_real = seen == (uint8_t)(w ^ 0xA5u) && back == w;
            check("ports", ports_real, "%s (port 3C8h written %02x: region 0's DAC write index read %02x, was %02x; "
                  "put back)", ports_real ? "the VGA's ports are the card's" : "the VGA's ports aren't the card's: a "
                  "GLOS machine's virtual VGA? SR05 and GR09 not read; run it in GLOS's system VM (it carries its "
                  "window mark) or plain DOS", w ^ 0xA5u, seen, w);
            ramdac();
        } else
            say("PM2PROBE-DAC not read: region 0 did not read as a chip");
        if (r0) {
            sys_unmap_phys(r0, R0_MAP_BYTES);
            r0 = NULL;
        }
    }

    /* 3b. fbread: one read each of the frame buffer (BAR2 at 0, 1 MB, 3 MB) and of the VGA's text window (B800:0) -
       whether the memory's data path answers at all. Asked only: with the memory controller not answering a read
       may hold the bus (a power cycle) */
    if (fb_read && (bar2 & ~0xFu)) {
        volatile uint32_t *fb = (volatile uint32_t *)sys_map_phys(bar2 & ~0xFu, 0x400000u);
        const volatile uint16_t *txt = (const volatile uint16_t *)sys_real_ptr(0xB800, 0);
        if (fb) {
            const uint32_t a = fb[0], b = fb[0x100000u / 4u], c = fb[0x300000u / 4u];
            say("PM2PROBE-FBREAD bar2 %08lx: [0] %08lx [1 MB] %08lx [3 MB] %08lx; B800:0 %04x %04x", (unsigned long)(bar2 & ~0xFu),
                (unsigned long)a, (unsigned long)b, (unsigned long)c, txt ? txt[0] : 0, txt ? txt[1] : 0);
            sys_unmap_phys(fb, 0x400000u);
        }
    }

    /* 4. SR05 and GR09 */
    if (ports_real == 0) {
        say("PM2PROBE-VGA not read: the ports are virtual (the ports test)");
        sr05 = 0;
    } else
        sr05 = vga_regs();

    /* 5. VBE: not when the BIOS can't reach the card (bench E 2026-12-11: after a killed program, ChipConfig 04 and
       the ports dead, the VBE call hung the PC with interrupts off) */
    if (ports_real == 0 || (chip_config >= 0 && !(chip_config & 0x02)))
        no_bios = 1;
    if (no_bios) {
        say("PM2PROBE-VBE skipped, and every INT 10h call: %s%s%s", ports_real == 0 ? "the VGA's ports aren't the "
            "card's" : "", ports_real == 0 && chip_config >= 0 && !(chip_config & 0x02) ? "; " : "",
            chip_config >= 0 && !(chip_config & 0x02) ? "ChipConfig's VGA bit (1) is clear, as a program killed in "
            "one of the layer's modes leaves it: switch the PC off and on" : "");
        check("vbe", 0, "not asked: the BIOS can't reach the card (ChipConfig %08lx, ports %s)",
              (unsigned long)(chip_config < 0 ? 0 : chip_config), ports_real == 0 ? "not the card's" :
              ports_real > 0 ? "the card's" : "not checked");
    } else
        ver = vbe_lines(bar1, bar2, &vbe_kb, &on1, &on2, &other);

    /* 6. The video BIOS */
    bios_lines(id, subsys, rom_bar);

    say("PM2PROBE-SUM %04lx:%04lx rev %02lx subsys %04lx:%04lx; memory %d KB by MemConfig (%s), %d KB by VBE %x.%x; "
        "linear windows on bar1 %d, bar2 %d, elsewhere %d; display by %s", (unsigned long)(id & 0xFFFFu),
        (unsigned long)(id >> 16), (unsigned long)(cfg[2] & 0xFFu), (unsigned long)(subsys & 0xFFFFu),
        (unsigned long)(subsys >> 16), mem_kb, regs_ok ? (sgram ? "SGRAM" : "SDRAM") : "not read", vbe_kb, ver >> 8,
        ver & 0xFF, on1, on2, other, (sr05 & 8u) ? "the VGA (SR05 bit 3)" : "the graphics processor's timing");
    finish(0);
    return 0;
}
