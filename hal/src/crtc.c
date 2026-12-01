/* Matrox modes GLOS sets itself (mga/crtc.h; docs/matrox-modes.md, its facts from the G400 specification's §4.6 and
 * §4.7.8.5, X.Org's MIT-licensed mga driver's MGAGInit as the behaviour reference for the fixed fields). */
#include <string.h>

#include "mga/crtc.h"
#include "mga/hal.h"
#include "mga/mmio.h"
#include "mga/regs_mga.h"
#include "mga/sys.h"

#define MGAREG_MISC_W   0x1FC2              /* VGA 3C2h (MISC's write), in the MMIO's VGA window */
#define MGAREG_MISC_R   0x1FCC              /* ... 3CCh (its read) */
#define XMULCTRL        0x19
#define XPIXCLKCTRL     0x1A
#define XZOOMCTRL       0x38
#define XPIXPLLCM       0x4C
#define XPIXPLLCN       0x4D
#define XPIXPLLCP       0x4E
#define XPIXPLLSTAT     0x4F

int mga_crtc_compute(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom, uint32_t mclk_khz,
                     struct mga_crtc_set *out)
{
    /* Character clocks (8 pixels, each boundary rounded to one), the vertical ones in lines; as the specification
       has them (4-70, 4-71) and VGA's own registers: the display's end - 1, the syncs' starts and ends as they are
       (640x480's CRTC7 3Eh, CRTC9 40h, CRTC10 EAh), the blank from the display's end to the total's. hd, ht: the
       last character of the display, of the line. */
    unsigned hd = (t->h_active + 4) / 8 - 1, hs = (t->h_active + t->h_front + 4) / 8;
    unsigned he = (t->h_active + t->h_front + t->h_sync + 4) / 8, ht = (hal_timing_htotal(t) + 4) / 8 - 1;
    unsigned vd = t->v_active - 1u, vs = t->v_active + t->v_front;
    unsigned ve = t->v_active + t->v_front + t->v_sync, vt = hal_timing_vtotal(t) - 2u;
    unsigned offset, lc = 0x7FF, depth = bpp / 8;
    memset(out, 0, sizeof *out);
    if ((bpp != 8 && bpp != 16 && bpp != 32) || (zoom != 1 && zoom != 2 && zoom != 4)
        || (t->flags & (HAL_T_INTERLACE | HAL_T_DBLSCAN)) || !t->h_active || !t->v_active)
        return -1;                              /* (a double-scan timing would be set single-scanned: refused) */
    /* (hdispend, CRTC1, has no bit 8: CRTCEXT1's bit 1 is the blank start's, which hd fills too, as X.org's does) */
    if (ht - 4 > 0x1FF || hs > 0x1FF || hd > 0xFF || vt > 0xFFF || vd > 0x7FF || vs > 0xFFF)
        return -1;
    if (he <= hs || hs <= hd + 2 || ht <= hd || ht < he)   /* (hsyncstr > hdispend + 2; the blank's end past the sync) */
        return -1;
    if ((zoom == 1 && (ht + 1) % 8 == 7) || (zoom == 2 && (ht + 1) % 16 == 15) || (zoom == 4 && (ht + 1) % 32 == 31))
        return -1;                              /* (the horizontal total, by zoom: spec 4-76) */
    /* The offset: the pitch in 128 bits (spec 4-74): a multiple of 16 pixels at 8 bpp, 8 at 16, 4 at 32. */
    if (!pitch_px || (pitch_px * bpp) % 128)
        return -1;
    offset = pitch_px * bpp / 128;
    if (offset > 0x3FF)
        return -1;
    out->crtc[0x00] = (uint8_t)(ht - 4);
    out->crtc[0x01] = (uint8_t)hd;
    out->crtc[0x02] = (uint8_t)hd;              /* (no overscan: the blank begins where the display ends) */
    out->crtc[0x03] = (uint8_t)((ht & 0x1F) | 0x80);
    out->crtc[0x04] = (uint8_t)hs;
    out->crtc[0x05] = (uint8_t)(((ht & 0x20) << 2) | (he & 0x1F));
    out->crtc[0x06] = (uint8_t)vt;
    out->crtc[0x07] = (uint8_t)(((vt & 0x100) >> 8) | ((vd & 0x100) >> 7) | ((vs & 0x100) >> 6) | ((vd & 0x100) >> 5)
                                | ((lc & 0x100) >> 4) | ((vt & 0x200) >> 4) | ((vd & 0x200) >> 3) | ((vs & 0x200) >> 2));
    out->crtc[0x08] = 0;
    out->crtc[0x09] = (uint8_t)(((vd & 0x200) >> 4) | ((lc & 0x200) >> 3) | (zoom - 1));    /* (maxscan: lines again) */
    out->crtc[0x0A] = 0x20;                     /* (the text cursor off) */
    out->crtc[0x10] = (uint8_t)vs;
    out->crtc[0x11] = (uint8_t)((ve & 0x0F) | 0x20);    /* (the vertical interrupt off; CRTC0-7 writable) */
    out->crtc[0x12] = (uint8_t)vd;
    out->crtc[0x13] = (uint8_t)offset;
    out->crtc[0x14] = 0;
    out->crtc[0x15] = (uint8_t)vd;
    out->crtc[0x16] = (uint8_t)(vt + 1);
    out->crtc[0x17] = 0xC3;                     /* (byte mode, selrowscan, cms, the syncs enabled: spec 4-75) */
    out->crtc[0x18] = (uint8_t)lc;
    out->ext[0] = (uint8_t)((offset & 0x300) >> 4);
    out->ext[1] = (uint8_t)((((ht - 4) & 0x100) >> 8) | ((hd & 0x100) >> 7) | ((hs & 0x100) >> 6) | (ht & 0x40));
    out->ext[2] = (uint8_t)(((vt & 0xC00) >> 10) | ((vd & 0x400) >> 8) | ((vd & 0xC00) >> 7) | ((vs & 0xC00) >> 5)
                            | ((lc & 0x400) >> 3));
    out->ext[3] = (uint8_t)(0x80 | (depth - 1));        /* (mgamode; the scale /1, /2, /4 at 8, 16, 32 bpp) */
    out->ext[4] = 0;
    out->ext[5] = 0;
    out->ext[6] = 0;
    if (mclk_khz && t->pclk_khz) {             /* (the CRTC's memory priority: spec 4-77) */
        /* hiprilvl = (64 Tmclk + (1 - 46 c) Tpix) / (-8 c Tpix - 9 Tmclk), c = pixels in 128 bits; in picoseconds.
           Both sides negative for real modes: the level is (46 c - 1) Tpix - 64 Tmclk over 8 c Tpix + 9 Tmclk. */
        int32_t c = 16 / (int32_t)depth, tm = (int32_t)(1000000000u / mclk_khz), tp;
        int32_t num, den, lvl;
        tp = (int32_t)(1000000000u / (t->pclk_khz / zoom ? t->pclk_khz / zoom : 1));   /* (picoseconds) */
        num = (46 * c - 1) * tp - 64 * tm;
        den = 8 * c * tp + 9 * tm;
        lvl = den > 0 ? num / den : 0;
        if (lvl < 0)
            return -1;                          /* (too much for the memory clock: the CRTC would starve) */
        if (lvl > 7)
            lvl = 7;
        out->ext[6] = (uint8_t)(lvl | ((lvl >= 4 ? 2 : lvl >= 1 ? 1 : 0) << 4));
    }
    out->misc = (uint8_t)(0x2F | ((t->flags & HAL_T_HPOS) ? 0 : 0x40) | ((t->flags & HAL_T_VPOS) ? 0 : 0x80));
    out->mulctrl = bpp == 8 ? 0x00 : bpp == 16 ? 0x02 : 0x07;
    out->zoomctrl = zoom == 1 ? 0 : zoom == 2 ? 1 : 3;
    return 0;
}

int mga_pll_compute(uint32_t khz, uint32_t ref_khz, uint32_t vco_max_khz, int g400, struct mga_pll *out)
{
    static const uint8_t ps[4] = { 0, 1, 3, 7 };
    /* (M: 1-31 on the G400, 1-6 on the G100 and G200; N from 7 on every G chip: X.org's MGAGCalcClock. The VCO's
       S bands: the G400 specification's, X.org's for the others: DOS-GL's review, 2026-12-01) */
    uint32_t best_err = 0xFFFFFFFFu, m, n, i, m_max = g400 ? 31 : 6;
    uint32_t b1 = g400 ? 110000u : 100000u, b2 = g400 ? 170000u : 140000u, b3 = g400 ? 240000u : 180000u;
    if (!khz || !ref_khz)
        return -1;
    for (i = 0; i < 4; i++) {
        uint32_t vco = khz * (ps[i] + 1u);
        if (vco < 50000u || vco > vco_max_khz)
            continue;
        for (m = 1; m <= m_max; m++) {
            uint32_t got, err;
            n = hal_div64((uint64_t)vco * (m + 1) + ref_khz / 2, ref_khz);  /* (no libgcc: GLOS's kernel) */
            if (n < 8 || n > 128)
                continue;
            n -= 1;                             /* (Fvco = Fref (n + 1) / (m + 1)) */
            got = hal_div64((uint64_t)ref_khz * (n + 1), m + 1) / (ps[i] + 1u);
            err = got > khz ? got - khz : khz - got;
            if (err < best_err) {
                uint32_t f = got * (ps[i] + 1u);
                best_err = err;
                out->m = (uint8_t)m, out->n = (uint8_t)n;
                out->ps = (uint8_t)(ps[i] | ((f < b1 ? 0 : f < b2 ? 1 : f < b3 ? 2 : 3) << 3));
                out->khz = got;
            }
        }
    }
    return best_err == 0xFFFFFFFFu || best_err * 200u > khz ? -1 : 0;    /* (within 0.5%) */
}

uint32_t mga_pll_khz(uint8_t m, uint8_t n, uint8_t ps, uint32_t ref_khz)
{
    return hal_div64((uint64_t)ref_khz * ((n & 0x7Fu) + 1), (m & 0x1Fu) + 1) / ((ps & 7u) + 1);
}

/* ---- on the card */

static void dac_w(uint8_t i, uint8_t v)
{
    MGA_WR8(MGAREG_PALWTADD, i);
    MGA_WR8(MGAREG_X_DATAREG, v);
}

static uint8_t dac_r(uint8_t i)
{
    MGA_WR8(MGAREG_PALWTADD, i);
    return MGA_RD8(MGAREG_X_DATAREG);
}

static void crtc_w(uint8_t i, uint8_t v)
{
    MGA_WR8(MGAREG_CRTC_INDEX, i);
    MGA_WR8(MGAREG_CRTC_DATA, v);
}

static uint8_t crtc_r(uint8_t i)
{
    MGA_WR8(MGAREG_CRTC_INDEX, i);
    return MGA_RD8(MGAREG_CRTC_DATA);
}

static void ext_w(uint8_t i, uint8_t v)
{
    MGA_WR8(MGAREG_CRTCEXT_INDEX, i);
    MGA_WR8(MGAREG_CRTCEXT_DATA, v);
}

static uint8_t ext_r(uint8_t i)
{
    MGA_WR8(MGAREG_CRTCEXT_INDEX, i);
    return MGA_RD8(MGAREG_CRTCEXT_DATA);
}

static void seq_screen(int on)                  /* SEQ1 bit 5: the screen off (the CRTC runs, the DAC shows black) */
{
    uint8_t v;
    MGA_WR8(MGAREG_SEQ_INDEX, 1);
    v = MGA_RD8(MGAREG_SEQ_DATA);
    MGA_WR8(MGAREG_SEQ_DATA, (uint8_t)(on ? v & ~0x20 : v | 0x20));
}

int mga_mode_set(const struct mga_crtc_set *s, const struct mga_pll *p)
{
    uint32_t t0;
    unsigned i;
    uint8_t clk;
    if (mga.family != MGA_FAMILY_G100 && mga.family != MGA_FAMILY_G200 && mga.family != MGA_FAMILY_G400)
        return -1;
    if (mga.device_id == 0x2527 || (mga.device_id == 0x0525 && mga.revision >= 0x80))
        return -1;                              /* (the G450 and G550: their PLL another, not yet measured) */
    seq_screen(0);
    /* The pixel clock (spec 4-93): stopped, set C written, its lock waited for, started again. */
    clk = dac_r(XPIXCLKCTRL);
    dac_w(XPIXCLKCTRL, (uint8_t)(clk | 0x04 | 0x08));  /* (stopped; the PLL powered, whatever the BIOS's mode left) */
    dac_w(XPIXPLLCM, p->m);
    dac_w(XPIXPLLCN, p->n);
    dac_w(XPIXPLLCP, p->ps);
    MGA_WR8(MGAREG_MISC_W, s->misc);            /* (clksel 11b: set C; the syncs' polarities) */
    t0 = sys_time_us();
    while (!(dac_r(XPIXPLLSTAT) & 0x40))
        if ((uint32_t)(sys_time_us() - t0) > 10000u)
            return -1;                          /* (the screen left off: the caller sets a BIOS mode again) */
    dac_w(XPIXCLKCTRL, (uint8_t)((clk & ~0x07) | 0x08 | 0x01));     /* (the PLL's, powered, running) */
    /* The CRTC: 0-7 unprotected first (CRTC11 bit 7), CRTCEXT after the VGA registers. */
    crtc_w(0x11, (uint8_t)(crtc_r(0x11) & 0x7F));
    for (i = 0; i < sizeof s->crtc; i++)
        if (i != 0x0B && i != 0x0E && i != 0x0F && i != 0x0C && i != 0x0D)  /* (the cursor's and the start's left be) */
            crtc_w((uint8_t)i, s->crtc[i]);
    crtc_w(0x0C, 0), crtc_w(0x0D, 0);
    for (i = 0; i < sizeof s->ext; i++)
        ext_w((uint8_t)i, s->ext[i]);           /* (CRTCEXT0 last of the start address: the start 0) */
    dac_w(XMULCTRL, s->mulctrl);
    dac_w(XZOOMCTRL, s->zoomctrl);
    seq_screen(1);
    return 0;
}

void mga_mode_read(struct mga_pll *p, uint32_t *htotal_px, uint32_t *vtotal_lines)
{
    uint8_t e1 = ext_r(1), e2 = ext_r(2), c7 = crtc_r(7);
    p->m = dac_r(XPIXPLLCM), p->n = dac_r(XPIXPLLCN), p->ps = dac_r(XPIXPLLCP), p->khz = 0;
    *htotal_px = ((crtc_r(0) | (uint32_t)(e1 & 1) << 8) + 5) * 8;
    *vtotal_lines = (crtc_r(6) | (uint32_t)(c7 & 1) << 8 | (uint32_t)(c7 & 0x20) << 4 | (uint32_t)(e2 & 3) << 10) + 2;
}
