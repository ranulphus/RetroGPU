/* pm2mode.c - PM2MODE: one mode on the 3Dlabs Permedia 2, set by the layer itself (docs/3dlabs.md, PM1; bench E's
 * BIOS has no linear modes), for the owner to watch: colour bars and a 1-pixel white border drawn by the CPU through
 * the frame buffer aperture, held for a few seconds, then everything put back and the text mode restored.
 *
 *   PM2MODE WxHxBPP[@HZ] [dry] [secs=N] [nobios]
 *
 *   WxHxBPP  640x480, 800x600 or 1024x768 at 8, 16 or 32 bits (any VESA DMT size the memory holds); @HZ the DMT
 *            rate (60 unless given: the one to watch first)
 *   dry      read the card and print everything, write nothing (the RAMDAC's index, put back, as PM2PROBE)
 *   secs=N   how long the bars stay (5)
 *   nobios   no INT 10h after the restore (the registers alone bring the text mode back, or not)
 *
 * Before any write it prints: the state found (PM2MODE-READ: what the restore puts back, the pixel clocks as read
 * back), the mode's DMT timing, the PLL's M, N and P with the VCO, the clock and its error, and the range checks
 * (PM2MODE-TIMING, -PLL), the timing generator's values (-VTG), the RAMDAC's (-DAC), then every write of the mode
 * set in order (-WRITE) and of the restore (-RESTORE): the layer runs those same lists. Each step is announced as it
 * starts (-STEP). After the set: the PLL's lock, LineCount over 100 ms against the mode's frame (-LINE), the bars,
 * a read-back of some of their pixels. After the restore: the registers read back against those found.
 *
 * Tests: map, args, plan; set, vtg, engine, readback, restore (not in a dry run). Lines also in <out>\PM2MODE.TXT. */
#include "pm2util.h"
#include <stdlib.h>

static void print_state(const struct pm2_state *s)
{
    static const char *const vn[12] = { "screen_base", "stride", "htotal", "hg_end", "hb_end", "hs_start", "hs_end",
                                        "vtotal", "vb_end", "vs_start", "vs_end", "video_control" };
    char line[288];
    uint8_t clk[3];
    int i, len, as_read;
    say("PM2MODE-READ chip_config=%08lx vclk_ctl=%08lx aperture_one=%08lx aperture_two=%08lx bypass_mask=%08lx "
        "fb_write_mask=%08lx fifo_discon=%08lx", (unsigned long)s->chip_config, (unsigned long)s->vclk_ctl,
        (unsigned long)s->aperture_one, (unsigned long)s->aperture_two, (unsigned long)s->bypass_mask,
        (unsigned long)s->fb_write_mask, (unsigned long)s->fifo_discon);
    len = snprintf(line, sizeof line, "PM2MODE-READ vtg");
    for (i = 0; i < 12; i++)
        len += snprintf(line + len, sizeof line - (size_t)len, " %s=%lx", vn[i], (unsigned long)s->vtg[i]);
    say("%s", line);
    say("PM2MODE-READ dac write_addr=%02x read_addr=%02x pixel_mask=%02x cursor_control=%02x colour_mode=%02x "
        "mode_control=%02x misc_control=%02x cursor_pos=%02x%02x,%02x%02x pixclk_status=%02x", s->dac_write_addr,
        s->dac_read_addr, s->dac_pixel_mask, s->cursor_control, s->colour_mode, s->mode_control, s->misc_control,
        s->cursor_pos[1], s->cursor_pos[0], s->cursor_pos[3], s->cursor_pos[2], s->pixclk_status);
    for (i = 0; i < 3; i++) {
        const uint8_t *c = s->clk + 3 * i;
        const uint32_t hz = pm2_pll_hz(c[0], c[1], c[2]);
        say("PM2MODE-READ pixel clock %c read back: M=%02x N=%02x P=%02x (enable %u) = %lu.%03lu MHz if the reads are "
            "the registers (TI: write-only; X.Org reads them)", 'A' + i, c[0], c[1], c[2], (c[2] >> 3) & 1u,
            (unsigned long)(hz / 1000000u), (unsigned long)(hz / 1000u % 1000u));
    }
    as_read = pm2_restore_clock(s, clk);
    say("PM2MODE-READ vga sr05=%02x gr09=%02x bios_mode=%02x; the restore writes clock A %02x %02x %02x (%s)", s->sr05,
        s->gr09, s->bios_mode, clk[0], clk[1], clk[2], as_read ? "as read back" : "TI's power-on values: the "
        "read-back doesn't look like a running PLL");
    say("PM2MODE-READ palette 0: %02x %02x %02x, 7: %02x %02x %02x, 15: %02x %02x %02x (6-bit as the VGA has it)",
        s->palette[0], s->palette[1], s->palette[2], s->palette[21], s->palette[22], s->palette[23], s->palette[45],
        s->palette[46], s->palette[47]);
}

static void print_plan(const struct pm2_mode *m)
{
    const struct hal_timing *t = &m->t;
    const uint32_t mhz = hal_timing_mhz(t), line = hal_timing_hz_line(t);
    say("PM2MODE-TIMING %ux%u@%u VESA DMT: %lu kHz; h %u + %u front + %u sync + %u back = %lu (%chsync); v %u + %u + %u "
        "+ %u = %lu (%cvsync); %lu.%03lu Hz, line %lu Hz", m->width, m->height, m->hz, (unsigned long)t->pclk_khz,
        t->h_active, t->h_front, t->h_sync, t->h_back, (unsigned long)hal_timing_htotal(t),
        (t->flags & HAL_T_HPOS) ? '+' : '-', t->v_active, t->v_front, t->v_sync, t->v_back,
        (unsigned long)hal_timing_vtotal(t), (t->flags & HAL_T_VPOS) ? '+' : '-', (unsigned long)(mhz / 1000u),
        (unsigned long)(mhz % 1000u), (unsigned long)line);
    say("PM2MODE-PLL want %lu kHz: M=%u N=%u P=%u, registers 20h=%02x 21h=%02x 22h=%02x; VCO %lu kHz (X's range "
        "%u-%u), clock %lu kHz (X's integer), %lu Hz from 14.31818 MHz, %+ld ppm", (unsigned long)t->pclk_khz,
        m->pll.m, m->pll.n, m->pll.p, m->pll.m, m->pll.n, m->pll.p | PM2_PLL_ENABLE, (unsigned long)m->pll.vco_khz,
        PM2_VCO_MIN_KHZ, PM2_VCO_MAX_KHZ, (unsigned long)m->pll.khz, (unsigned long)m->pll.hz, (long)m->pll.err_ppm);
    say("PM2MODE-PLL checks: clock %lu kHz within %u-%u; N %u in 2-14; M %u in 2-255; P %u in 0-3; VCO within "
        "%u-%u kHz; error %ld ppm within %u", (unsigned long)t->pclk_khz, PM2_VCO_MIN_KHZ >> 3, PM2_DCLK_MAX_KHZ,
        m->pll.n, m->pll.m, m->pll.p, PM2_VCO_MIN_KHZ, PM2_VCO_MAX_KHZ, (long)m->pll.err_ppm, PM2_PLL_MAX_PPM);
    say("PM2MODE-VTG units of %s pixels (%s): HTotal=%lu HgEnd=%lu HbEnd=%lu HsStart=%lu HsEnd=%lu VTotal=%lu "
        "VbEnd=%lu VsStart=%lu VsEnd=%lu ScreenStride=%lu (8-byte units) ScreenBase=0 VideoControl=%08lx",
        m->px_per_unit == 4 ? "4" : m->px_per_unit == 2 ? "2" : "8/3", m->bpp == 8 ? "32-bit" : "64-bit, Data64",
        (unsigned long)m->htotal,
        (unsigned long)m->hg_end, (unsigned long)m->hb_end, (unsigned long)m->hs_start, (unsigned long)m->hs_end,
        (unsigned long)m->vtotal, (unsigned long)m->vb_end, (unsigned long)m->vs_start, (unsigned long)m->vs_end,
        (unsigned long)m->screen_stride, (unsigned long)m->video_control);
    say("PM2MODE-DAC colour_mode=%02x misc_control=%02x mode_control=%02x; the line %u pixels (%u bytes, PP %03lx), "
        "the frame %lu bytes; palette: %s", m->colour_mode, m->misc_control, m->mode_control, m->pitch_px,
        m->pitch_bytes, (unsigned long)m->pp, (unsigned long)m->fb_bytes,
        m->bpp == 8 ? "RGB 3:3:2" : m->bpp == 16 ? "5 and 6 bits spread to 8" : m->bpp == 15 ? "5 bits spread to 8"
        : "even (a ramp)");
}

static void print_writes(const char *tag, const struct pm2_write *w, int n)
{
    /* (one name a PM2_W_ kind, in pm2.h's order; a kind past the table printed by number: 28b843e's PM2_W_CLEAR
       read past the old table's end and faulted here on bench E, 2026-12-13) */
    static const char *const kind[] = { "step", "r0", "dac", "sr", "gr", "palette", "lock", "vram", "sync", "bios",
                                        "dacmask", "gp", "clear" };
    static const char one_name_a_kind[sizeof kind / sizeof kind[0] == PM2_W_KINDS ? 1 : -1] = { 0 };  /* (a new kind:
                                                                                                 name it) */
    int i;
    (void)one_name_a_kind;
    for (i = 0; i < n; i++)
        if (w[i].kind == PM2_W_STEP)
            say("%s %2d step %s", tag, i, w[i].name);
        else if (w[i].kind < sizeof kind / sizeof kind[0])
            say("%s %2d %-7s %04x = %08lx  %s", tag, i, kind[w[i].kind], w[i].reg, (unsigned long)w[i].value,
                w[i].name);
        else
            say("%s %2d kind%-3u %04x = %08lx  %s", tag, i, (unsigned)w[i].kind, w[i].reg, (unsigned long)w[i].value,
                w[i].name);
}

/* ---- The bars: eight vertical bars (white, yellow, cyan, green, magenta, red, blue, black), a grey ramp across the
   bottom quarter, a 1-pixel white border; by the CPU, a row at a time */
static uint32_t colour(unsigned bpp, unsigned r, unsigned g, unsigned b)
{
    if (bpp == 8)
        return (r & 0xE0u) | ((g & 0xE0u) >> 3) | (b >> 6);
    if (bpp == 15)
        return ((r & 0xF8u) << 7) | ((g & 0xF8u) << 2) | (b >> 3);
    if (bpp == 16)
        return ((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | (b >> 3);
    return r << 16 | g << 8 | b;                /* (24: the same three bytes, packed) */
}

static void put(uint8_t *row, unsigned bpp, unsigned x, uint32_t v)
{
    if (bpp == 8)
        row[x] = (uint8_t)v;
    else if (bpp == 15 || bpp == 16)
        row[2 * x] = (uint8_t)v, row[2 * x + 1] = (uint8_t)(v >> 8);
    else if (bpp == 24)
        row[3 * x] = (uint8_t)v, row[3 * x + 1] = (uint8_t)(v >> 8), row[3 * x + 2] = (uint8_t)(v >> 16);
    else
        memcpy(row + 4 * x, &v, 4);
}

static uint32_t pixel_at(const struct pm2_mode *m, unsigned x, unsigned y)
{
    static const uint8_t bars[8][3] = { { 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 0, 255, 0 },
                                        { 255, 0, 255 }, { 255, 0, 0 }, { 0, 0, 255 }, { 0, 0, 0 } };
    if (x == 0 || y == 0 || x == m->width - 1 || y == m->height - 1)
        return colour(m->bpp, 255, 255, 255);
    if (y >= m->height * 3 / 4) {
        const unsigned g = x * 255u / (m->width - 1);
        return colour(m->bpp, g, g, g);
    }
    {
        const uint8_t *c = bars[x * 8u / m->width];
        return colour(m->bpp, c[0], c[1], c[2]);
    }
}

static void draw_bars(const struct pm2_mode *m)
{
    uint8_t *row = malloc(m->pitch_bytes);
    unsigned x, y;
    if (!row)
        return;
    for (y = 0; y < m->height; y++) {
        memset(row, 0, m->pitch_bytes);
        for (x = 0; x < m->width; x++)
            put(row, m->bpp, x, pixel_at(m, x, y));
        memcpy((void *)(pm2.fb + (uint32_t)y * m->pitch_bytes), row, m->pitch_bytes);
    }
    free(row);
}

static int read_back(const struct pm2_mode *m, char *why, size_t n)
{
    static const unsigned px[][2] = { { 0, 0 }, { 1, 1 }, { 40, 100 }, { 120, 100 }, { 200, 200 }, { 300, 50 },
                                      { 400, 300 }, { 500, 200 }, { 600, 400 }, { 639, 479 }, { 320, 470 } };
    const unsigned b = (m->bpp + 7u) / 8u;
    unsigned i;
    for (i = 0; i < sizeof px / sizeof px[0]; i++) {
        const unsigned x = px[i][0] * m->width / 640u, y = px[i][1] * m->height / 480u;
        const volatile uint8_t *p = pm2.fb + y * m->pitch_bytes + x * b;
        const uint32_t got = b == 1 ? p[0] : b == 2 ? (uint32_t)(p[0] | p[1] << 8)
                             : b == 3 ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16
                                      : (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16
                                        | (uint32_t)p[3] << 24;
        const uint32_t want = pixel_at(m, x, y);
        if (got != want) {
            snprintf(why, n, "at %u,%u: %08lx, want %08lx", x, y, (unsigned long)got, (unsigned long)want);
            return 0;
        }
    }
    snprintf(why, n, "%u pixels as drawn", (unsigned)(sizeof px / sizeof px[0]));
    return 1;
}

int main(int argc, char **argv)
{
    static struct pm2_write wset[PM2_MAX_WRITES], wrest[PM2_MAX_WRITES];
    static struct pm2_state st;
    struct pm2_mode m;
    struct pm2_lines ln;
    unsigned w = 0, h = 0, bpp = 0, hz = 60;
    int i, dry = 0, secs = 5, bios = 1, nset, nrest, ok;
    const char *why = "";
    char text[200];

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "dry"))
            dry = 1;
        else if (!strcmp(argv[i], "nobios"))
            bios = 0;
        else if (!strncmp(argv[i], "secs=", 5))
            secs = atoi(argv[i] + 5);
        else if (sscanf(argv[i], "%ux%ux%u@%u", &w, &h, &bpp, &hz) >= 3)
            ;
        else
            w = 0, i = argc;
    }
    hx_init(1, argv, "pm2mode");               /* (its own arguments only) */
    if (pm2u_start("PM2MODE") < 0)
        finish(1);
    if (!w || !h || !bpp || secs < 0 || secs > 120) {
        check("args", 0, "PM2MODE WxHxBPP[@HZ] [dry] [secs=N] [nobios], e.g. PM2MODE 640x480x16 dry");
        pm2_unmap();
        finish(HX_BAD_ARGS);
    }
    check("args", 1, "%ux%ux%u@%u%s secs=%d %s", w, h, bpp, hz, dry ? " dry (nothing written)" : "", secs,
          bios ? "the BIOS's mode set after the restore" : "nobios");

    pm2_state_read(&st);
    print_state(&st);
    if (pm2_mode_plan(w, h, bpp, hz, pm2.vram_bytes, &m, &why) < 0) {
        check("plan", 0, "%ux%ux%u@%u refused: %s; nothing written", w, h, bpp, hz, why);
        pm2_unmap();
        finish(1);
    }
    print_plan(&m);
    nset = pm2_mode_writes(&m, &st, wset, PM2_MAX_WRITES);
    nrest = pm2_restore_writes(&st, bios, wrest, PM2_MAX_WRITES);
    if (nset < 0 || nrest < 0) {
        check("plan", 0, "the write lists didn't fit");
        pm2_unmap();
        finish(1);
    }
    say("PM2MODE-WRITE the mode set, in order (video memory, %lu KB, kept first):",
        (unsigned long)(pm2.vram_bytes >> 10));
    print_writes("PM2MODE-WRITE", wset, nset);
    say("PM2MODE-WRITE then the 2D engine's state through the FIFO (pm2_engine_init) and a Sync, the screen cleared "
        "black by the engine, and RAMDAC 1Eh = %02x (the output on)", m.misc_control);
    say("PM2MODE-RESTORE at the end, in order:");
    print_writes("PM2MODE-RESTORE", wrest, nrest);
    check("plan", 1, "%ux%ux%u@%u: PLL %02x %02x %02x, %lu Hz", w, h, bpp, m.hz, m.pll.m, m.pll.n,
          m.pll.p | PM2_PLL_ENABLE, (unsigned long)m.pll.hz);
    if (dry) {
        say("PM2MODE-DRY nothing written (the RAMDAC's index and read address put back as found)");
        pm2_unmap();
        finish(0);
    }

    say("PM2MODE-STEP set (%ux%ux%u@%u): the lists above, from here", w, h, bpp, m.hz);
    if (pm2_set_mode_ex(&m, &st) < 0) {
        check("set", 0, "the mode set stopped (lock %lu us, engine %s): the state found put back",
              (unsigned long)pm2_lock_us, pm2_dead ? "dead" : "alive");
        pm2u_end(bios);
        finish(1);
    }
    check("set", 1, "the PLL locked in %lu us; %lu KB of video memory kept", (unsigned long)pm2_lock_us,
          (unsigned long)(pm2_vram_saved >> 10));
    pm2_line_sample(100000u, &ln);
    {
        const uint32_t want = (uint32_t)((uint64_t)hal_timing_htotal(&m.t) * hal_timing_vtotal(&m.t) * 1000u
                                         / m.t.pclk_khz);
        ok = ln.wraps >= 2 && ln.frame_us + ln.frame_us / 20u >= want && ln.frame_us <= want + want / 20u;
        say("PM2MODE-LINE %u reads in 100 ms: LineCount %u-%u, %u changes, %u wraps, a frame %lu us (the mode's %lu us)",
            ln.reads, ln.min, ln.max, ln.changes, ln.wraps, (unsigned long)ln.frame_us, (unsigned long)want);
        check("vtg", ok, "LineCount %s: frame %lu us, the mode's %lu", ok ? "runs at the mode's rate" : "not as the mode",
              (unsigned long)ln.frame_us, (unsigned long)want);
    }
    check("engine", !pm2_dead, "the 2D engine's state written and a Sync back (%u other words drained), ErrorFlags "
          "%08lx", pm2_sync_extra, (unsigned long)pm2_error_flags(1));
    say("PM2MODE-STEP bars: eight vertical bars left to right (white, yellow, cyan, green, magenta, red, blue, black), "
        "a grey ramp along the bottom quarter, a 1-pixel white border on all four edges; %d s", secs);
    draw_bars(&m);
    ok = read_back(&m, text, sizeof text);
    check("readback", ok, "%s", text);
    pm2u_wait_us((uint32_t)secs * 1000000u);
    pm2u_end(bios);
    finish(0);
    return 0;
}
