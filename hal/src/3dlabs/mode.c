/* mode.c - the Permedia 2's modes, set by the layer itself (docs/3dlabs.md, PM1): bench E's BIOS offers VBE
 * only 640x400 and 640x480 at 8 bits, banked (PM0), so the video timing generator (VTG), the RAMDAC's pixel PLL
 * and colour mode, VideoControl and the hand-over from the VGA are written here, as X.Org's xf86-video-glint 1.2.9
 * does (pm2_dac.c: Permedia2Init's values, PM2DAC_CalculateMNPCForClock's search, Permedia2Save/Restore's
 * registers; MIT/X11), with VESA DMT's timings (hal/src/mode/timing.c). The units and fields are checked against
 * TI's TVP4020 references (its worked 640x480x16 and 800x600x32 values; facts only). Depths: 8, 15 (RGBA5551), 16,
 * 24 (packed 888: three bytes a pixel, the horizontal values in 64-bit units of 8/3 pixels) and 32, as X.Org's.
 *
 * The hand-over: X turns the SVGA subsystem off by ChipConfig (bits 1 and 5 cleared); TI's SR05 bit 3 gives the
 * screen to the GP's timing generator as well. Both are done, SR05 first (the VGA's ports work only while it is on),
 * and both put back. Everything a mode set changes is read first and written back at pm2_text_mode, with all of
 * video memory (the SVGA keeps its text and fonts there), then the BIOS's own mode number | 80h (memory kept). */
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"
#include "mga/sys.h"
#include <string.h>

/* (the widths, TI's table of partial products: width.c's pm2_width_pp) */

/* ---- The pixel PLL */
uint32_t pm2_pll_hz(uint8_t m, uint8_t n, uint8_t p)
{
    if (!n)
        return 0;
    return hal_div64((uint64_t)14318180u * m, n) >> (p & 3u);
}

/* X.Org's PM2DAC_CalculateMNPCForClock: its loops, its integer kHz and its "first of equals" kept; P to 3 */
int pm2_pll_compute(uint32_t khz, struct pm2_pll *out)
{
    uint32_t best = 0xFFFFFFFFu, f, clock, err, d;
    unsigned m, n, p;
    memset(out, 0, sizeof *out);
    if (khz < (PM2_VCO_MIN_KHZ >> 3) || khz > PM2_DCLK_MAX_KHZ)
        return -1;
    for (n = 2; n <= 14; n++)
        for (m = 2; m <= 255; m++) {
            f = PM2_REF_KHZ * m / n;
            if (f < PM2_VCO_MIN_KHZ || f > PM2_VCO_MAX_KHZ)
                continue;
            for (p = 0; p <= 3; p++) {
                clock = f >> p;
                err = clock > khz ? clock - khz : khz - clock;
                if (err < best) {
                    best = err;
                    out->m = (uint8_t)m, out->n = (uint8_t)n, out->p = (uint8_t)p;
                    out->vco_khz = f, out->khz = clock;
                }
            }
        }
    if (best == 0xFFFFFFFFu)
        return -1;
    out->hz = pm2_pll_hz(out->m, out->n, out->p);
    d = out->hz > khz * 1000u ? out->hz - khz * 1000u : khz * 1000u - out->hz;
    out->err_ppm = (int32_t)hal_div64((uint64_t)d * 1000000u, khz * 1000u);
    if (out->hz < khz * 1000u)
        out->err_ppm = -out->err_ppm;
    if ((uint32_t)(out->err_ppm < 0 ? -out->err_ppm : out->err_ppm) > PM2_PLL_MAX_PPM)
        return -1;
    return 0;
}

/* ---- A mode's registers (X's Permedia2Init) */
int pm2_mode_compute(const struct hal_timing *t, unsigned bpp, uint32_t vram_bytes, struct pm2_mode *out,
                     const char **why)
{
    const char *dummy;
    uint32_t ht, vt, blank, hss, hse;
    /* (bytes a pixel; a timing unit's bytes: 4 at 8 bits, 8 above with VideoControl's Data64) */
    const uint32_t bpb = bpp == 8 ? 1u : bpp <= 16 ? 2u : bpp == 24 ? 3u : 4u, ub = bpp > 8 ? 8u : 4u;
    if (!why)
        why = &dummy;
    *why = "";
    memset(out, 0, sizeof *out);
    if (bpp != 8 && bpp != 15 && bpp != 16 && bpp != 24 && bpp != 32)
        return *why = "bpp: 8, 15, 16, 24 or 32", -1;
    if (t->flags & (HAL_T_INTERLACE | HAL_T_DBLSCAN))
        return *why = "interlaced and double-scanned modes are not set", -1;
    if (!t->h_active || !t->v_active || t->h_active > 2048 || t->v_active > 2048)
        return *why = "the size: 1-2048 each way", -1;
    if (!t->v_front)
        return *why = "VsStart is the front porch less 1: a porch of a line at least", -1;
    out->width = t->h_active, out->height = t->v_active, out->bpp = bpp, out->t = *t;
    out->hz = (hal_timing_mhz(t) + 500u) / 1000u;
    /* (X's Shiftbpp to 32-bit units, then halved above 8 bits with VideoControl's Data64: 4 pixels a unit at 8, 15 and
       16 bits, 2 at 32; at 24, three bytes a pixel, 8/3 (X: value x 3 >> 2, halved), so every horizontal value a
       multiple of 8 pixels there - DMT's 640, 800 and 1024 timings are) */
    out->px_per_unit = bpp == 24 ? 0u : ub / bpb;   /* (24: not a whole number) */
#define UNITS(v) ((v) * bpb / ub)
#define WHOLE(v) ((v) * bpb % ub == 0)
    ht = hal_timing_htotal(t), vt = hal_timing_vtotal(t);
    blank = ht - t->h_active, hss = t->h_front, hse = (uint32_t)t->h_front + t->h_sync;
    if (!WHOLE(ht) || !WHOLE(blank) || !WHOLE(hss) || !WHOLE(hse))
        return *why = "the horizontal timing is not in whole units of the timing generator", -1;
    out->htotal = UNITS(ht) - 1u;
    out->hb_end = out->hg_end = UNITS(blank);   /* (X writes the blank's value to HgEnd too; TI's examples agree) */
    out->hs_start = UNITS(hss);
    out->hs_end = UNITS(hse);
#undef UNITS
#undef WHOLE
    out->vtotal = vt - 1u;
    out->vb_end = vt - t->v_active;
    out->vs_start = (uint32_t)t->v_front - 1u;
    out->vs_end = (uint32_t)t->v_front + t->v_sync - 1u;
    if (out->htotal > 0x7FFu || out->vtotal > 0x7FFu || out->hs_end >= out->hb_end || !out->hs_start)
        return *why = "a timing value outside its 11 bits, or the sync outside the blank", -1;
    out->pitch_px = pm2_width_pp(t->h_active, &out->pp);
    if (!out->pitch_px)
        return *why = "no width in TI's table", -1;
    out->pitch_bytes = out->pitch_px * bpb;
    out->screen_stride = out->pitch_bytes / 8u;
    out->fb_bytes = out->pitch_bytes * out->height;
    if (out->fb_bytes > vram_bytes)
        return *why = "the frame doesn't fit in video memory", -1;
    if (pm2_pll_compute(t->pclk_khz, &out->pll) < 0)
        return *why = "the pixel clock: outside 13.75-230 MHz, or the PLL can't come within 0.5%", -1;
    out->video_control = PM2_VC_ENABLE | PM2_VC_HSYNC_HIGH | PM2_VC_VSYNC_HIGH | (bpp > 8 ? PM2_VC_DATA64 : 0u);
    /* (X: both syncs active high in VideoControl, "the hw cursor needs /VSYNC", inverted by the RAMDAC as the mode
       asks; an 8-bit palette) */
    out->misc_control = (uint8_t)(PM2_MC_PALETTE_8BIT | ((t->flags & HAL_T_HPOS) ? 0 : PM2_MC_HSYNC_INVERT)
                                  | ((t->flags & HAL_T_VPOS) ? 0 : PM2_MC_VSYNC_INVERT));
    out->mode_control = 0;
    /* (X.Org's Permedia2Init: 5551 at depth 15, packed 888 at 24, TrueColor above 8 bits) */
    out->colour_mode = (uint8_t)(PM2_CM_RGB | PM2_CM_GUI | (bpp == 8 ? PM2_CM_CI8 : (bpp == 15 ? PM2_CM_RGBA5551
                                 : bpp == 16 ? PM2_CM_RGB565 : bpp == 24 ? PM2_CM_RGB888 : PM2_CM_RGBA8888)
                                 | PM2_CM_TRUECOLOR));
    return 0;
}

int pm2_mode_plan(unsigned w, unsigned h, unsigned bpp, unsigned hz, uint32_t vram_bytes, struct pm2_mode *out,
                  const char **why)
{
    struct hal_timing t;
    if (hal_timing_dmt(w, h, hz, 0, &t) < 0) {
        memset(out, 0, sizeof *out);
        if (why)
            *why = "no VESA DMT timing for that size and rate";
        return -1;
    }
    return pm2_mode_compute(&t, bpp, vram_bytes, out, why);
}

void pm2_mode_palette(unsigned bpp, uint8_t rgb[768])
{
    unsigned i;
    for (i = 0; i < 256; i++) {
        uint8_t *e = rgb + i * 3;
        if (bpp == 8)
            e[0] = (uint8_t)((i >> 5) * 255u / 7u), e[1] = (uint8_t)(((i >> 2) & 7u) * 255u / 7u),
            e[2] = (uint8_t)((i & 3u) * 255u / 3u);
        else if (bpp == 16)
            e[0] = e[2] = (uint8_t)((i >> 3) * 255u / 31u), e[1] = (uint8_t)((i >> 2) * 255u / 63u);
        else if (bpp == 15)
            e[0] = e[1] = e[2] = (uint8_t)((i >> 3) * 255u / 31u);
        else
            e[0] = e[1] = e[2] = (uint8_t)i;
    }
}

/* ---- The card's state */
void pm2_state_read(struct pm2_state *s)
{
    int i;
    memset(s, 0, sizeof *s);
    s->aperture_one = pm2_rd(PM2_R0_APERTURE_ONE);
    s->aperture_two = pm2_rd(PM2_R0_APERTURE_TWO);
    s->bypass_mask = pm2_rd(PM2_R0_BYPASS_MASK);
    s->fb_write_mask = pm2_rd(PM2_R0_FB_WRITE_MASK);
    s->chip_config = pm2_rd(PM2_R0_CHIP_CONFIG);
    s->vclk_ctl = pm2_rd(PM2_R0_VCLK_CTL);
    s->fifo_discon = pm2_rd(PM2_R0_FIFO_DISCON);
    for (i = 0; i < 12; i++)
        s->vtg[i] = pm2_rd(PM2_R0_SCREEN_BASE + 8u * (uint32_t)i);
    s->dac_write_addr = (uint8_t)pm2_rd(PM2_R0_DAC_WRITE_ADDR);
    s->dac_read_addr = (uint8_t)pm2_rd(PM2_R0_DAC_READ_ADDR);
    s->dac_pixel_mask = (uint8_t)pm2_rd(PM2_R0_DAC_PIXEL_MASK);
    s->cursor_pos[0] = (uint8_t)pm2_rd(PM2_R0_DAC_CURSOR_XL);
    s->cursor_pos[1] = (uint8_t)pm2_rd(PM2_R0_DAC_CURSOR_XH);
    s->cursor_pos[2] = (uint8_t)pm2_rd(PM2_R0_DAC_CURSOR_YL);
    s->cursor_pos[3] = (uint8_t)pm2_rd(PM2_R0_DAC_CURSOR_YH);
    s->cursor_control = pm2_dac_read(PM2_DAC_CURSOR_CONTROL);
    s->colour_mode = pm2_dac_read(PM2_DAC_COLOR_MODE);
    s->mode_control = pm2_dac_read(PM2_DAC_MODE_CONTROL);
    s->misc_control = pm2_dac_read(PM2_DAC_MISC_CONTROL);
    for (i = 0; i < 9; i++)
        s->clk[i] = pm2_dac_read((uint8_t)(PM2_DAC_PIXCLK_A_M + i));
    s->pixclk_status = pm2_dac_read(PM2_DAC_PIXCLK_STATUS);
    pm2_palette_read(s->palette);
    pm2_wr(PM2_R0_DAC_WRITE_ADDR, s->dac_write_addr);   /* (the index as found: the VGA's DAC write index) */
    s->sr05 = pm2_sr_read(PM2_SR_VGA_CONTROL);
    s->gr09 = pm2_gr_read(PM2_GR_MODE640);
    s->bios_mode = *(volatile uint8_t *)sys_real_ptr(0x40, 0x49);
}

int pm2_restore_clock(const struct pm2_state *s, uint8_t mnp[3])
{
    const uint8_t m = s->clk[0], n = s->clk[1], p = s->clk[2];
    const uint32_t hz = pm2_pll_hz(m, n, p);
    if ((p & PM2_PLL_ENABLE) && m && n && hz >= 10000000u && hz <= 150000000u) {
        mnp[0] = m, mnp[1] = n, mnp[2] = p;
        return 1;
    }
    mnp[0] = 0x1C, mnp[1] = 0x02, mnp[2] = 0x0B;            /* (TI: register A's power-on values, 25.06 MHz) */
    return 0;
}

/* ---- The lists */
/* (counted past max too: the list's builder then says -1) */
static void add(struct pm2_write *w, int *n, int max, uint8_t kind, uint16_t reg, uint32_t value, const char *name)
{
    if (*n < max)
        w[*n].kind = kind, w[*n].reg = reg, w[*n].value = value, w[*n].name = name;
    (*n)++;
}

#define ADD(k, r, v, nm) add(w, &n, max, (k), (uint16_t)(r), (v), (nm))
static const char *const vtg_names[12] = { "ScreenBase", "ScreenStride", "HTotal", "HgEnd", "HbEnd", "HsStart",
                                           "HsEnd", "VTotal", "VbEnd", "VsStart", "VsEnd", "VideoControl" };

int pm2_mode_writes(const struct pm2_mode *m, const struct pm2_state *s, struct pm2_write *w, int max)
{
    int n = 0;
    ADD(PM2_W_STEP, 0, 0, "blank");
    ADD(PM2_W_DAC_MASK, PM2_DAC_MISC_CONTROL, PM2_MC_DAC_POWER_DOWN << 8 | PM2_MC_DAC_POWER_DOWN,
        "RAMDAC 1Eh DACPowerDown set: the output off until the screen is cleared");
    ADD(PM2_W_STEP, 0, 0, "memory");
    ADD(PM2_W_R0, PM2_R0_APERTURE_ONE, 0, "ApertureOne (standard)");
    ADD(PM2_W_R0, PM2_R0_APERTURE_TWO, 0, "ApertureTwo (standard: the frame buffer's)");
    ADD(PM2_W_R0, PM2_R0_BYPASS_MASK, 0xFFFFFFFFu, "BypassWriteMask (the CPU's writes all through)");
    ADD(PM2_W_STEP, 0, 0, "timing");
    ADD(PM2_W_R0, PM2_R0_VIDEO_CONTROL, 0, "VideoControl (the GP's video off meanwhile)");
    ADD(PM2_W_R0, PM2_R0_HG_END, m->hg_end, "HgEnd");
    ADD(PM2_W_R0, PM2_R0_SCREEN_BASE, 0, "ScreenBase (after HgEnd: TI)");
    ADD(PM2_W_R0, PM2_R0_SCREEN_STRIDE, m->screen_stride, "ScreenStride");
    ADD(PM2_W_R0, PM2_R0_HTOTAL, m->htotal, "HTotal");
    ADD(PM2_W_R0, PM2_R0_HB_END, m->hb_end, "HbEnd");
    ADD(PM2_W_R0, PM2_R0_HS_START, m->hs_start, "HsStart");
    ADD(PM2_W_R0, PM2_R0_HS_END, m->hs_end, "HsEnd");
    ADD(PM2_W_R0, PM2_R0_VTOTAL, m->vtotal, "VTotal");
    ADD(PM2_W_R0, PM2_R0_VB_END, m->vb_end, "VbEnd");
    ADD(PM2_W_R0, PM2_R0_VS_START, m->vs_start, "VsStart");
    ADD(PM2_W_R0, PM2_R0_VS_END, m->vs_end, "VsEnd");
    ADD(PM2_W_STEP, 0, 0, "clock");
    ADD(PM2_W_R0, PM2_R0_VCLK_CTL, s->vclk_ctl & ~3u, "VClkCtl (clock A; the RAMDAC recovery kept)");
    ADD(PM2_W_DAC, PM2_DAC_PIXCLK_A_M, m->pll.m, "RAMDAC 20h pixel clock A: M");
    ADD(PM2_W_DAC, PM2_DAC_PIXCLK_A_N, m->pll.n, "RAMDAC 21h pixel clock A: N");
    ADD(PM2_W_DAC, PM2_DAC_PIXCLK_A_P, (uint32_t)m->pll.p | PM2_PLL_ENABLE, "RAMDAC 22h pixel clock A: P | enable");
    ADD(PM2_W_LOCK, PM2_DAC_PIXCLK_STATUS, 100000u, "RAMDAC 29h: the PLL locked within 100 ms, else all put back");
    ADD(PM2_W_STEP, 0, 0, "ramdac");
    ADD(PM2_W_DAC, PM2_DAC_CURSOR_CONTROL, 0, "RAMDAC 06h cursor control (off)");
    ADD(PM2_W_DAC, PM2_DAC_MISC_CONTROL, (uint32_t)m->misc_control | PM2_MC_DAC_POWER_DOWN,
        "RAMDAC 1Eh misc control (8-bit palette, sync polarities; still blank)");
    ADD(PM2_W_DAC, PM2_DAC_MODE_CONTROL, m->mode_control, "RAMDAC 19h mode control (front buffer)");
    ADD(PM2_W_DAC, PM2_DAC_COLOR_MODE, m->colour_mode, "RAMDAC 18h colour mode");
    ADD(PM2_W_R0, PM2_R0_DAC_PIXEL_MASK, 0xFF, "RAMDAC pixel mask");
    ADD(PM2_W_STEP, 0, 0, "palette");
    ADD(PM2_W_PALETTE, 0, m->bpp, "the palette (768 bytes from index 0)");
    /* (black before it's shown: DACPowerDown doesn't blank this board (the owner, 2026-12-13: stale frames at every
       switch), so what the GP will show is cleared first, by the CPU (the bypass's mask all ones above); the VGA's text
       goes black meanwhile, its memory being the same) */
    ADD(PM2_W_STEP, 0, 0, "clear");
    ADD(PM2_W_CLEAR, 0, m->fb_bytes, "the screen's memory black before the GP shows it");
    ADD(PM2_W_STEP, 0, 0, "switch");
    ADD(PM2_W_R0, PM2_R0_VIDEO_CONTROL, m->video_control, "VideoControl (on, syncs active high, Data64 above 8 bits)");
    ADD(PM2_W_SR, PM2_SR_VGA_CONTROL, (uint32_t)((s->sr05 & ~PM2_SR05_VGA_DISPLAY) | PM2_SR05_VTG),
        "SR05 (the GP's display, its VTG on)");
    ADD(PM2_W_R0, PM2_R0_CHIP_CONFIG, s->chip_config & ~(PM2_CC_VGA_ENABLE | PM2_CC_RETRY_DISABLE),
        "ChipConfig (the SVGA off, PCI retry on: X's)");
    return n <= max ? n : -1;
}

/* The restore, blanked from its start to the BIOS's return. Its order (2026-12-11, the owner's report of a moment
   of garbage at every restore): the Sync and the GP's own register first (FBWriteMask is the memory controller's
   copy of FBHardwareWriteMask: TI's HRM 3.3.6, "can only be modified through the framebuffer write unit"; a write
   at 1140h is lost); the RAMDAC's output off; video memory back while the mode's BypassWriteMask (all ones) is still
   on (the found mask, 69ADF30Eh, would drop bits); then the clock and the RAMDAC, the palette, the cursor control
   after the palette (its bits 3-2 are the cursor RAM's address bits 9-8, carried into by the shared write address:
   a palette of 256 entries moves them by one, PM2MODE's 00 -> 04 and 08 -> 0C); then the timing; the VGA last;
   the BIOS's mode; the output on. */
static struct pm2_mode cur;                     /* (the mode up, its buffers cleared at the restore) */

int pm2_restore_writes(const struct pm2_state *s, int bios, struct pm2_write *w, int max)
{
    uint8_t clk[3];
    int n = 0, i;
    (void)pm2_restore_clock(s, clk);
    ADD(PM2_W_STEP, 0, 0, "sync");
    ADD(PM2_W_SYNC, 0, 100000u, "Sync (skipped if the engine is dead)");
    ADD(PM2_W_GP, PM2_FB_HARD_WRITE_MASK, 0xFFFFFFFFu,
        "FBHardwareWriteMask through the FIFO: every bit written (FBWriteMask, 1140h, reads the memory's data path "
        "on the CT6610, not the mask: not put back as read)");
    ADD(PM2_W_SYNC, 0, 100000u, "Sync: the mask taken");
    ADD(PM2_W_STEP, 0, 0, "blank");
    ADD(PM2_W_DAC_MASK, PM2_DAC_MISC_CONTROL, PM2_MC_DAC_POWER_DOWN << 8 | PM2_MC_DAC_POWER_DOWN,
        "RAMDAC 1Eh DACPowerDown set: the output off until the BIOS's mode set has returned");
    ADD(PM2_W_DAC, PM2_DAC_CURSOR_CONTROL, 0, "RAMDAC 06h cursor control (off meanwhile)");
    /* (DACPowerDown doesn't blank this board: what the GP shows, and the first two buffers (ScreenBase goes back to
       its found 0 in the timing step), black by the CPU, so the GP shows black until the VGA's display takes over) */
    ADD(PM2_W_STEP, 0, 0, "clear");
    ADD(PM2_W_CLEAR, PM2_CLEAR_SHOWN, cur.fb_bytes, "what the GP shows, black");
    ADD(PM2_W_CLEAR, 0, 2u * ((cur.fb_bytes + 4095u) & ~4095u), "the first two buffers (the device's A and B), black");
    ADD(PM2_W_STEP, 0, 0, "clock");
    ADD(PM2_W_R0, PM2_R0_VCLK_CTL, s->vclk_ctl, "VClkCtl");
    ADD(PM2_W_DAC, PM2_DAC_PIXCLK_A_M, clk[0], "RAMDAC 20h pixel clock A: M");
    ADD(PM2_W_DAC, PM2_DAC_PIXCLK_A_N, clk[1], "RAMDAC 21h pixel clock A: N");
    ADD(PM2_W_DAC, PM2_DAC_PIXCLK_A_P, clk[2], "RAMDAC 22h pixel clock A: P");
    ADD(PM2_W_LOCK, PM2_DAC_PIXCLK_STATUS, 100000u, "RAMDAC 29h: the PLL's lock (checked: the clock is write-only)");
    ADD(PM2_W_STEP, 0, 0, "ramdac");
    ADD(PM2_W_DAC, PM2_DAC_MISC_CONTROL, (uint32_t)s->misc_control | PM2_MC_DAC_POWER_DOWN,
        "RAMDAC 1Eh misc control (as found, still blank)");
    ADD(PM2_W_DAC, PM2_DAC_MODE_CONTROL, s->mode_control, "RAMDAC 19h mode control");
    ADD(PM2_W_DAC, PM2_DAC_COLOR_MODE, s->colour_mode, "RAMDAC 18h colour mode");
    ADD(PM2_W_R0, PM2_R0_DAC_CURSOR_XL, s->cursor_pos[0], "RAMDAC cursor X low");
    ADD(PM2_W_R0, PM2_R0_DAC_CURSOR_XH, s->cursor_pos[1], "RAMDAC cursor X high");
    ADD(PM2_W_R0, PM2_R0_DAC_CURSOR_YL, s->cursor_pos[2], "RAMDAC cursor Y low");
    ADD(PM2_W_R0, PM2_R0_DAC_CURSOR_YH, s->cursor_pos[3], "RAMDAC cursor Y high");
    ADD(PM2_W_R0, PM2_R0_DAC_PIXEL_MASK, s->dac_pixel_mask, "RAMDAC pixel mask");
    ADD(PM2_W_STEP, 0, 0, "palette");
    ADD(PM2_W_PALETTE, 0, 0, "the palette found (768 bytes, 6-bit as read)");
    ADD(PM2_W_DAC, PM2_DAC_CURSOR_CONTROL, s->cursor_control,
        "RAMDAC 06h cursor control (after the palette, whose 256 entries carry into its bits 3-2)");
    ADD(PM2_W_STEP, 0, 0, "timing");
    ADD(PM2_W_R0, PM2_R0_VIDEO_CONTROL, s->vtg[11], "VideoControl");
    ADD(PM2_W_R0, PM2_R0_HG_END, s->vtg[3], "HgEnd");
    for (i = 0; i < 11; i++)
        if (i != 3)
            ADD(PM2_W_R0, PM2_R0_SCREEN_BASE + 8u * (uint32_t)i, s->vtg[i], vtg_names[i]);
    ADD(PM2_W_STEP, 0, 0, "vga");
    ADD(PM2_W_R0, PM2_R0_CHIP_CONFIG, s->chip_config, "ChipConfig (the SVGA on again)");
    ADD(PM2_W_SR, PM2_SR_VGA_CONTROL, s->sr05, "SR05 (the VGA's display)");
    ADD(PM2_W_GR, PM2_GR_MODE640, s->gr09, "GR09");
    /* (video memory back now the VGA shows (its text black meanwhile: its memory was cleared with the GP's), while
       the mode's BypassWriteMask (all ones) and apertures are still on) */
    ADD(PM2_W_STEP, 0, 0, "vram");
    ADD(PM2_W_VRAM, 0, 1, "video memory written back (the VGA showing; the mode's masks and apertures still on)");
    ADD(PM2_W_STEP, 0, 0, "memory");
    ADD(PM2_W_R0, PM2_R0_APERTURE_ONE, s->aperture_one, "ApertureOne");
    ADD(PM2_W_R0, PM2_R0_APERTURE_TWO, s->aperture_two, "ApertureTwo");
    ADD(PM2_W_R0, PM2_R0_BYPASS_MASK, 0xFFFFFFFFu,
        "BypassWriteMask: every bit writable by the CPU (TI's reset value is undefined; it reads the memory's data path "
        "on the CT6610, 07xxh text cells, so not put back as read)");
    ADD(PM2_W_R0, PM2_R0_DAC_WRITE_ADDR, s->dac_write_addr, "RAMDAC write address (the VGA DAC's index)");
    if (bios) {                                 /* (memory kept only when it was saved: else the BIOS clears it and loads
                                                   the text mode's fonts again, which the mode's pixels overwrote) */
        ADD(PM2_W_STEP, 0, 0, "bios");
        ADD(PM2_W_BIOS, 0, (pm2_vram_saved ? 0x0080u : 0u) | s->bios_mode, pm2_vram_saved ?
            "INT 10h AH=00h, the BIOS's mode | 80h (memory kept)" : "INT 10h AH=00h, the BIOS's mode (no copy of "
            "video memory: cleared, the fonts loaded)");
    }
    ADD(PM2_W_STEP, 0, 0, "unblank");
    ADD(PM2_W_DAC_MASK, PM2_DAC_MISC_CONTROL, PM2_MC_DAC_POWER_DOWN << 8 | (s->misc_control & PM2_MC_DAC_POWER_DOWN),
        "RAMDAC 1Eh DACPowerDown as found: the output on (the BIOS's other bits kept)");
    return n <= max ? n : -1;
}
#undef ADD

/* ---- Running them */
static struct pm2_state found;
static int in_mode, have_found;
static struct pm2_mode cur;
static uint8_t *vram_copy;
uint32_t pm2_vram_saved;
const char *pm2_set_why = "";
static int own_set;                             /* (pm2_own_set's: no video memory kept, no BIOS call) */
uint32_t pm2_lock_us = 0xFFFFFFFFu;
struct pm2_close_state pm2_close;
uint8_t pm2_bios_misc;
static int mismatches, last_locked;
static char mismatch_text[200];

static void trace(const char *step, uint32_t a, uint32_t b)
{
    if (pm2_trace)
        pm2_trace(step, a, b);
}

static int lock_wait(uint32_t timeout_us)
{
    pm2_wait w = { 0, 0, 0 };
    const uint32_t t0 = sys_time_us();
    sys_delay_us(1000u);                        /* (the old lock's state first gone) */
    while (!(pm2_dac_read(PM2_DAC_PIXCLK_STATUS) & PM2_PLL_LOCKED))
        if (pm2_wait_over(&w, timeout_us, PM2_DAC_POLLS_PER_US * timeout_us)) {
            pm2_lock_us = 0xFFFFFFFFu;
            return -1;
        }
    pm2_lock_us = sys_time_us() - t0;
    return 0;
}

/* The list from `from` to `to`; with stop_unlocked, -1 at a PLL that doesn't lock */
static int run(const struct pm2_write *w, int from, int to, int stop_unlocked)
{
    static uint8_t pal[768];
    sys_rmregs r;
    uint8_t was;
    int i;
    for (i = from; i < to; i++)
        switch (w[i].kind) {
        case PM2_W_STEP:
            trace(w[i].name, 0, 0);
            break;
        case PM2_W_R0:
            pm2_wr(w[i].reg, w[i].value);
            break;
        case PM2_W_DAC:
            pm2_dac_write((uint8_t)w[i].reg, (uint8_t)w[i].value);
            break;
        case PM2_W_DAC_MASK:
            was = pm2_dac_read((uint8_t)w[i].reg);
            pm2_dac_write((uint8_t)w[i].reg, (uint8_t)((was & ~(w[i].value >> 8)) | (w[i].value & (w[i].value >> 8))));
            trace("dac-mask", was, pm2_dac_read((uint8_t)w[i].reg));
            break;
        case PM2_W_SR:
            pm2_sr_write((uint8_t)w[i].reg, (uint8_t)w[i].value);
            break;
        case PM2_W_GR:
            pm2_gr_write((uint8_t)w[i].reg, (uint8_t)w[i].value);
            break;
        case PM2_W_GP:
            if (!pm2_dead && pm2_fifo_wait(1) == 0)
                pm2_wr(w[i].reg, w[i].value);
            else
                trace("gp-skipped (the engine is dead)", w[i].reg, w[i].value);
            break;
        case PM2_W_PALETTE:
            if (w[i].value)
                pm2_mode_palette(w[i].value, pal);
            else
                memcpy(pal, found.palette, sizeof pal);
            pm2_palette_write(pal);
            break;
        case PM2_W_LOCK:
            last_locked = lock_wait(w[i].value) == 0;
            was = pm2_dac_read(PM2_DAC_MISC_CONTROL);
            if (!last_locked && stop_unlocked && (was & PM2_MC_DAC_POWER_DOWN)) {
                /* (in case DACPowerDown stops the PLL too: the mode set's lock tried again with the output on) */
                pm2_dac_write(PM2_DAC_MISC_CONTROL, (uint8_t)(was & ~PM2_MC_DAC_POWER_DOWN));
                last_locked = lock_wait(w[i].value) == 0;
                trace(last_locked ? "pll-locked-only-unblanked" : "pll-unlocked-unblanked", pm2_lock_us, was);
            }
            if (!last_locked) {
                trace("pll-unlocked", w[i].value, pm2_dac_read(PM2_DAC_PIXCLK_STATUS));
                if (stop_unlocked)
                    return -1;
            } else
                trace("pll-locked", pm2_lock_us, 0);
            break;
        case PM2_W_VRAM:
            if (vram_copy && pm2.fb)
                memcpy((void *)pm2.fb, vram_copy, pm2_vram_saved);
            break;
        case PM2_W_CLEAR:
            if (pm2.fb) {
                uint32_t off = w[i].reg == PM2_CLEAR_SHOWN ? pm2_rd(PM2_R0_SCREEN_BASE) << 3 : (uint32_t)w[i].reg << 12;
                uint32_t len = w[i].value, k;
                off &= ~3u;
                if (off < pm2.vram_bytes) {
                    if (len > pm2.vram_bytes - off)
                        len = pm2.vram_bytes - off;
                    for (k = 0; k + 4 <= len; k += 4)
                        *(volatile uint32_t *)(pm2.fb + off + k) = 0;
                    trace("cleared", off, len);
                }
            }
            break;
        case PM2_W_SYNC:
            if (!pm2_dead && pm2_sync(w[i].value) < 0)
                trace("sync-failed", 0, 0);
            break;
        case PM2_W_BIOS:
            if (!(pm2_rd(PM2_R0_CHIP_CONFIG) & PM2_CC_VGA_ENABLE)) {
                /* (the VGA still off after the ChipConfig write before it: the BIOS can't reach the card) */
                trace("bios-skipped: ChipConfig's VGA bit clear", pm2_rd(PM2_R0_CHIP_CONFIG), 0);
                break;
            }
            memset(&r, 0, sizeof r);
            r.eax = w[i].value;
            (void)sys_rm_int(0x10, &r);
            pm2_bios_misc = pm2_dac_read(PM2_DAC_MISC_CONTROL);
            trace("bios-returned: RAMDAC 1Eh", pm2_bios_misc, 0);
            break;
        }
    return 0;
}

int pm2_in_mode(void) { return in_mode; }
const struct pm2_mode *pm2_current(void) { return in_mode ? &cur : NULL; }

/* The 2D engine's state for the mode up (engine2d.c's, X.Org's Permedia2InitializeEngine), its screen the target, a
   Sync; with no mode, the state at 8 bits and width PP 0, no target */
void pm2_engine_init(void)
{
    const struct pm2_mode *m = pm2_current();
    const int bpp = m ? (m->bpp == 15 ? 16 : (int)m->bpp) : 8;      /* (15 bits: the engine's 16-bit pixels) */
    pm2_engine_state(m ? m->pp : 0u, bpp);
    if (m)
        (void)pm2_set_target(0, (int)m->pitch_bytes, bpp);
    (void)pm2_sync(1000000u);
    (void)pm2_error_flags(1);
}
const struct pm2_state *pm2_found(void) { return have_found ? &found : NULL; }

/* (a copy each time a mode is set from the state found; the buffer kept for the next) */
static void keep_vram(void)
{
    static uint32_t have;
    if (!vram_copy) {
        have = pm2.vram_bytes;
        vram_copy = (uint8_t *)sys_alloc(have);
        if (!vram_copy) {                       /* (the SVGA's own memory at least: its 4 planes of 64 KB, twice) */
            have = 512u << 10;
            vram_copy = (uint8_t *)sys_alloc(have);
        }
        if (!vram_copy)
            have = 0;
    }
    pm2_vram_saved = have < pm2.vram_bytes ? have : pm2.vram_bytes;
    trace("vram-save", pm2_vram_saved, pm2.vram_bytes);
    if (vram_copy)
        memcpy(vram_copy, (const void *)pm2.fb, pm2_vram_saved);
}

int pm2_set_mode_ex(const struct pm2_mode *m, const struct pm2_state *f)
{
    struct pm2_write w[PM2_MAX_WRITES];
    int n;
    pm2_set_why = "";
    if (!pm2.r0 || !pm2.fb || !m || !m->bpp)
        return pm2_set_why = "the card not mapped (pm2_find, pm2_map) or no mode", -1;
    if (!in_mode) {
        uint8_t was, seen;
        if (!pm2_vga_on()) {                    /* (left in a mode by a killed program: "found" would be its mode) */
            trace("vga-off: ChipConfig's VGA bit clear at the first mode set (a program killed in a mode?)",
                  pm2_chip_config(), 0);
            return pm2_set_why = "ChipConfig's VGA bit clear at the first set: the card left in a mode", -1;
        }
        if (!pm2_ports_real(&was, &seen)) {     /* (a GLOS machine's virtual VGA: SR05 would go to a fake) */
            trace("ports-virtual: port 3C8h's write didn't reach the RAMDAC (region 0 before, after)", was, seen);
            return pm2_set_why = "the VGA's ports aren't the card's (a GLOS machine's virtual VGA)", -1;
        }
        if (f)
            found = *f;
        else
            pm2_state_read(&found);
        have_found = 1;
        if (found.aperture_two) {               /* (the save sees memory as it is: the standard view) */
            trace("aperture-two-standard", found.aperture_two, 0);
            pm2_wr(PM2_R0_APERTURE_TWO, 0);
        }
        if (own_set)
            pm2_vram_saved = 0;
        else
            keep_vram();
    }
    n = pm2_mode_writes(m, &found, w, PM2_MAX_WRITES);
    if (n < 0)
        return pm2_set_why = "the list of writes too long", -1;
    in_mode = 1;                                /* (from the first write on, pm2_text_mode puts things back) */
    cur = *m;
    if (run(w, 0, n, 1) < 0) {
        pm2_text_mode_ex(!own_set);
        return pm2_set_why = "the pixel PLL didn't lock within 100 ms: everything put back", -1;
    }
    trace("engine", 0, 0);
    pm2_engine_init();
    if (!pm2_dead) {                            /* (the screen black before it is shown: block fills) */
        trace("clear", m->pitch_px, m->height);
        pm2_set_clip(0, 0, (int)m->width, (int)m->height);
        pm2_fill(0, 0, (int)m->width, (int)m->height, 0);
        (void)pm2_sync(1000000u);
    }
    if (pm2_keep_blank) {                       /* (the device's: the output on with its first frame) */
        trace("still-blank", 0, 0);
        pm2_dac_write(PM2_DAC_MISC_CONTROL, (uint8_t)(m->misc_control | PM2_MC_DAC_POWER_DOWN));
    } else {
        trace("unblank", 0, 0);
        pm2_dac_write(PM2_DAC_MISC_CONTROL, m->misc_control);
    }
    if (pm2_dead)
        pm2_set_why = "the engine stopped (a Sync ran out) after the mode was set";
    return pm2_dead ? -1 : 0;
}

int pm2_keep_blank;

void pm2_blank(int on)
{
    uint8_t v;
    if (!pm2.r0)
        return;
    v = pm2_dac_read(PM2_DAC_MISC_CONTROL);
    pm2_dac_write(PM2_DAC_MISC_CONTROL, (uint8_t)(on ? v | PM2_MC_DAC_POWER_DOWN : v & ~PM2_MC_DAC_POWER_DOWN));
    trace(on ? "blank" : "unblank", v, pm2_dac_read(PM2_DAC_MISC_CONTROL));
}

/* GLOS's own modes (its own.c: the Tualatin's BIOS has no linear mode, VBELIST 2026-12-17). The writes are
   pm2_set_mode_ex's (proven by PM2MODE, PM2TWOD, PATTACH and DOS-GL's device on bench E), without what a DOS program's
   return to text needs: no copy of video memory, no BIOS call (a PLL that doesn't lock: everything put back but the
   BIOS's mode, GLOS's to set). The state found is read again at a set that finds the VGA showing (a text mode set
   since, by GLOS's guard and its BIOS). */
/* pm2_own_set's checks alone, no register touched (GLOS's own_list: a mode offered long before any is set): 0, or -1
   and *why. Needs only the card found and mapped (its memory size). */
int pm2_own_check(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, const char **why)
{
    struct pm2_mode m;
    const char *dummy;
    if (!why)
        why = &dummy;
    *why = "";
    if (!pm2.vram_bytes)
        return *why = "the card's memory not known (pm2_find, pm2_map)", -1;
    if (pm2_mode_compute(t, bpp, pm2.vram_bytes, &m, why) < 0)
        return -1;
    if (pitch_px != m.pitch_px)
        return *why = "the pitch not the width of TI's table for the mode's width (pm2_width_pp)", -1;
    return 0;
}

int pm2_own_set(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, uint32_t *pclk_khz, const char **why)
{
    static struct pm2_mode m;
    const char *dummy;
    int r;
    if (!why)
        why = &dummy;
    *why = "";
    if (!pm2.r0 || !pm2.fb)
        return *why = "the card not mapped (pm2_find, pm2_map)", -1;
    if (pm2_mode_compute(t, bpp, pm2.vram_bytes, &m, why) < 0)
        return -1;
    if (pitch_px != m.pitch_px)
        return *why = "the pitch not the width of TI's table for the mode's width (pm2_width_pp)", -1;
    if (in_mode && pm2_vga_on())
        in_mode = 0;
    own_set = 1;
    r = pm2_set_mode_ex(&m, NULL);
    own_set = 0;
    if (r < 0)
        *why = pm2_set_why;
    else if (pclk_khz)
        *pclk_khz = m.pll.khz;
    return r;
}

int pm2_set_mode(unsigned w, unsigned h, unsigned bpp)
{
    struct pm2_mode m;
    if (pm2_mode_plan(w, h, bpp, 60, pm2.vram_bytes, &m, NULL) < 0)
        return -1;
    return pm2_set_mode_ex(&m, NULL);
}

static void differ(const char *name, uint32_t was, uint32_t now)
{
    size_t len = strlen(mismatch_text);
    mismatches++;
    if (len + 40 < sizeof mismatch_text) {
        static const char hex[] = "0123456789abcdef";
        char *o = mismatch_text + len;
        int k;
        if (len)
            *o++ = ' ';
        while (*name && o < mismatch_text + sizeof mismatch_text - 24)
            *o++ = *name++;
        *o++ = '=';
        for (k = 28; k >= 0; k -= 4)
            *o++ = hex[(was >> k) & 15u];
        *o++ = '/';
        for (k = 28; k >= 0; k -= 4)
            *o++ = hex[(now >> k) & 15u];
        *o = 0;
    }
}

/* What the restore wrote, read back (before the BIOS's call, which may change things of its own). Left out, each
   for its reason: pixel clock A, write-only (TI's HRM 3.6.18-20: "Write"; bench E reads 00 whatever was written),
   its lock checked instead (RAMDAC 29h bit 4 within 100 ms); misc control's bit 0, still set (blank) until the
   unblank, which is checked after it. */
static void compare(void)
{
    static struct pm2_state now;
    int i;
    mismatches = 0;
    mismatch_text[0] = 0;
    pm2_state_read(&now);
#define SAME(f, nm) do { if (now.f != found.f) differ(nm, found.f, now.f); } while (0)
    SAME(aperture_one, "ApertureOne");
    SAME(aperture_two, "ApertureTwo");
    /* (BypassWriteMask and FBWriteMask not compared: on the CT6610 they read text cells, 07xxh, even when the card is
       healthy - bench E 2026-12-14 - so a difference there says nothing) */
    SAME(chip_config, "ChipConfig");
    SAME(vclk_ctl, "VClkCtl");
    for (i = 0; i < 11; i++)
        if (now.vtg[i] != found.vtg[i])
            differ(vtg_names[i], found.vtg[i], now.vtg[i]);
    if ((now.vtg[11] ^ found.vtg[11]) & ~0xE180u)  /* (VideoControl's pending and right-frame bits read only) */
        differ("VideoControl", found.vtg[11], now.vtg[11]);
    SAME(dac_pixel_mask, "PixelMask");
    SAME(cursor_control, "DAC06");
    SAME(colour_mode, "DAC18");
    SAME(mode_control, "DAC19");
    if ((now.misc_control ^ found.misc_control) & ~PM2_MC_DAC_POWER_DOWN)
        differ("DAC1E", found.misc_control, now.misc_control);
    SAME(sr05, "SR05");
    SAME(gr09, "GR09");
    if (pm2_bios_mem_known) {                   /* (the memory controller's registers answering, as the BIOS left them:
                                                   t15 read text cells, 07xxh, from them after a clock's put-back) */
        const uint32_t mc = pm2_rd(PM2_R0_MEM_CONFIG), ba = pm2_rd(PM2_R0_BOOT_ADDRESS);
        if (mc != pm2_bios_mem_config)
            differ("MemConfig", pm2_bios_mem_config, mc);
        if (ba != pm2_bios_boot)
            differ("BootAddress", pm2_bios_boot, ba);
    }
    for (i = 0; i < 4; i++)
        if (now.cursor_pos[i] != found.cursor_pos[i])
            differ("CursorPos", found.cursor_pos[i], now.cursor_pos[i]);
    if (!last_locked)
        differ("ClockA-unlocked", PM2_PLL_LOCKED, now.pixclk_status);
    if (memcmp(now.palette, found.palette, sizeof now.palette) != 0)
        differ("Palette", 0, 0);
#undef SAME
}

/* The engine as the restore finds it: a Sync, then a look (the SiS 6326 lane's lesson: a close must leave the
   engine idle, and say so if it can't) */
static void close_check(void)
{
    memset(&pm2_close, 0, sizeof pm2_close);
    pm2_close.checked = 1;
    pm2_close.dead = pm2_dead;
    if (!pm2_dead)
        pm2_close.synced = pm2_sync(100000u) == 0;
    pm2_close.in_fifo_space = pm2_rd(PM2_R0_IN_FIFO_SPACE);
    pm2_close.fifo_discon = pm2_rd(PM2_R0_FIFO_DISCON);
    pm2_close.dma_count = pm2_rd(PM2_R0_DMA_COUNT);
    pm2_close.error_flags = pm2_rd(PM2_R0_ERROR_FLAGS);
    pm2_close.idle = !pm2_dead && pm2_close.synced && !(pm2_close.dma_count & 0xFFFFu)
                     && pm2_close.in_fifo_space >= pm2.fifo_idle && !(pm2_close.fifo_discon & 0x80000000u);
    trace(pm2_close.idle ? "engine-idle" : "engine-not-idle", pm2_close.in_fifo_space, pm2_close.fifo_discon);
}

void pm2_text_mode_ex(int bios)
{
    struct pm2_write w[PM2_MAX_WRITES];
    uint8_t misc;
    int n, b;
    if (!in_mode || !pm2.r0)
        return;
    in_mode = 0;                                /* (once: the exit and fault hooks may call it again) */
    pm2_dma_stop();                             /* (the buffer's words sent and done, the buffer given back) */
    close_check();
    (void)pm2_mclk_restore();                   /* (the power-on clock and the BIOS's timings, before anything else) */
    n = pm2_restore_writes(&found, bios, w, PM2_MAX_WRITES);
    if (n < 0)
        return;
    for (b = 0; b < n && w[b].kind != PM2_W_BIOS; b++)
        ;
    if (b == n)                                 /* (no BIOS call: compare before the unblank) */
        for (b = 0; b < n && !(w[b].kind == PM2_W_STEP && !strcmp(w[b].name, "unblank")); b++)
            ;
    while (b > 0 && w[b - 1].kind == PM2_W_STEP)    /* (the step announced with its call) */
        b--;
    last_locked = 1;
    run(w, 0, b, 0);
    compare();
    /* (the compare read the palette back: if reads carry into the cursor control's bits 3-2 as writes do, TI's
       HRM 5.7 "the same procedure", it is put back once more) */
    pm2_dac_write(PM2_DAC_CURSOR_CONTROL, found.cursor_control);
    run(w, b, n, 0);
    misc = pm2_dac_read(PM2_DAC_MISC_CONTROL);
    if ((misc ^ found.misc_control) & PM2_MC_DAC_POWER_DOWN)
        differ("DAC1E-unblank", found.misc_control, misc);
}

void pm2_text_mode(void) { pm2_text_mode_ex(1); }

int pm2_restore_mismatches(char *why, int n)
{
    if (why && n > 0) {
        strncpy(why, mismatch_text, (size_t)n - 1);
        why[n - 1] = 0;
    }
    return mismatches;
}

/* ---- The display */
int pm2_set_start(uint32_t byte_off)
{
    if (!in_mode || (byte_off & 7u) || byte_off >= pm2.vram_bytes)
        return -1;
    pm2_wr(PM2_R0_SCREEN_BASE, byte_off >> 3);
    return 0;
}

int pm2_start_pending(void) { return (pm2_rd(PM2_R0_VIDEO_CONTROL) & PM2_VC_BYPASS_PENDING) != 0; }

/* (SuspendUntilFrameBlank's data taken to be ScreenBase's 8-byte units: PM2FLIP shows it) */
int pm2_queue_start(uint32_t byte_off)
{
    if (!in_mode || (byte_off & 7u) || byte_off >= pm2.vram_bytes || pm2_fifo_wait(1) < 0)
        return -1;
    pm2_wr(PM2_SUSPEND_UNTIL_FRAME_BLANK, byte_off >> 3);
    return 0;
}

int pm2_queued_pending(void) { return (pm2_rd(PM2_R0_VIDEO_CONTROL) & PM2_VC_GP_PENDING) != 0; }

int pm2_vsync_wait(uint32_t timeout_us)
{
    pm2_wait w = { 0, 0, 0 };
    const uint32_t vb = cur.vb_end;
    if (!in_mode || !vb)
        return -1;
    while ((pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu) < vb)  /* (out of this blank first) */
        if (pm2_wait_over(&w, timeout_us, PM2_POLLS_PER_US * timeout_us))
            return -1;
    while ((pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu) >= vb)
        if (pm2_wait_over(&w, timeout_us, PM2_POLLS_PER_US * timeout_us))
            return -1;
    return 0;
}

void pm2_line_sample(uint32_t us, struct pm2_lines *out)
{
    uint32_t t0 = sys_time_us(), t = t0, first = 0, last = 0;
    unsigned v, prev = pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu;
    memset(out, 0, sizeof *out);
    out->min = out->max = prev;
    while (t - t0 < us) {
        v = pm2_rd(PM2_R0_LINE_COUNT) & 0x7FFu;
        t = sys_time_us();
        out->reads++;
        if (v != prev) {
            out->changes++;
            if (v < prev) {
                if (!out->wraps)
                    first = t;
                last = t;
                out->wraps++;
            }
        }
        if (v < out->min)
            out->min = v;
        if (v > out->max)
            out->max = v;
        prev = v;
    }
    out->frame_us = out->wraps > 1 ? (last - first) / (out->wraps - 1u) : 0;
}
