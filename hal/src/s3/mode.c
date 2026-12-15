/* S3 ViRGE modes GLOS sets itself (virge/mode.h; GLOS's docs/v1/display-modes.md, M8). VGA's CRTC registers as the
 * standard has them; S3's overflows and clock as X.Org's MIT-licensed s3virge driver and 86Box's ViRGE/DX model
 * read them (behaviour reference: the code here is this file's own). */
#include <string.h>

#include "virge/mode.h"
#include "mga/sys.h"

int virge_crtc_compute(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom,
                       struct virge_crtc_set *out)
{
    /* Character clocks of 8 DCLKs (each boundary rounded to one), the vertical ones the monitor's lines: the
       display's end - 1, the syncs' starts and ends, the blank from the display's end to the total's, as VGA's own
       registers have them. k / zoom: DCLKs a pixel of t's (16 bits: 2; a quarter's half clock: half). */
    unsigned k = bpp == 16 ? 2u : 1u, z = zoom ? zoom : 1u;
    unsigned ha = t->h_active * k / z, hsa = (t->h_active + t->h_front) * k / z, hse = hsa + t->h_sync * k / z;
    unsigned htot = hal_timing_htotal(t) * k / z;
    unsigned hd = (ha + 4) / 8 - 1, hs = (hsa + 4) / 8, he = (hse + 4) / 8, ht = (htot + 4) / 8 - 1;
    unsigned vd = t->v_active - 1u, vs = t->v_active + t->v_front;
    unsigned ve = t->v_active + t->v_front + t->v_sync, vt = hal_timing_vtotal(t) - 2u;
    unsigned offset, lc = 0x7FF, fetch;
    memset(out, 0, sizeof *out);
    if ((bpp != 8 && bpp != 16) || (z != 1 && z != 2) || (t->flags & (HAL_T_INTERLACE | HAL_T_DBLSCAN))
        || !t->h_active || !t->v_active || !htot)
        return -1;
    if (ht < 5 || ht - 4 > 0x1FF || hd > 0x1FF || hs > 0x1FF || vt > 0x7FF || vd > 0x7FF || vs > 0x7FF)
        return -1;
    if (he <= hs || hs <= hd + 2 || ht <= hd || ht < he)   /* (the sync after the display; the blank's end past it) */
        return -1;
    if (he - hs >= 64)                          /* (CR05's 5 bits and CR5D's 32 more: 63 characters at most) */
        return -1;
    /* The row: CR13 with CR51 <5:4> above it, in 8 bytes. */
    if (!pitch_px || (pitch_px * (bpp / 8u)) % 8)
        return -1;
    offset = pitch_px * (bpp / 8u) / 8;
    if (offset > 0x3FF)
        return -1;
    /* (between the total - 5 and the sync's start, as BIOSes put it; at least 4 past the sync's start where that is
       within the total - 5 (CR00), else CR00 + 1: X.org's s3virge, DOS-GL's review) */
    fetch = ((ht - 4) + hs) / 2;
    if (fetch < hs + 4)
        fetch = hs + 4 <= ht - 4 ? hs + 4 : ht - 4 + 1;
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
    out->crtc[0x09] = (uint8_t)((z == 2 ? 0x80 : 0) | ((vd & 0x200) >> 4) | ((lc & 0x200) >> 3));
    out->crtc[0x0A] = 0x20;                     /* (the text cursor off) */
    out->crtc[0x10] = (uint8_t)vs;
    out->crtc[0x11] = (uint8_t)((ve & 0x0F) | 0x20);    /* (the vertical interrupt off; CR0-7 writable) */
    out->crtc[0x12] = (uint8_t)vd;
    out->crtc[0x13] = (uint8_t)offset;
    out->crtc[0x15] = (uint8_t)vd;
    out->crtc[0x16] = (uint8_t)(vt + 1);
    out->crtc[0x18] = (uint8_t)lc;
    /* (bit 5: 32 more characters of sync, past CR05's 5-bit end: a sync of 32 or more, X.org's rule) */
    out->cr5d = (uint8_t)((((ht - 4) & 0x100) >> 8) | ((hd & 0x100) >> 7) | ((hd & 0x100) >> 6) | ((ht & 0x40) >> 3)
                          | ((hs & 0x100) >> 4) | (he - hs >= 32 ? 0x20 : 0) | ((fetch & 0x100) >> 2));
    out->cr5e = (uint8_t)(((vt & 0x400) >> 10) | ((vd & 0x400) >> 9) | ((vd & 0x400) >> 8) | ((vs & 0x400) >> 6)
                          | ((lc & 0x400) >> 4));
    out->cr51 = (uint8_t)((offset & 0x300) >> 4);
    out->cr3b = (uint8_t)fetch;
    out->misc = (uint8_t)(0x2F | ((t->flags & HAL_T_HPOS) ? 0 : 0x40) | ((t->flags & HAL_T_VPOS) ? 0 : 0x80));
    /* (t's line rate kept: the character clocks a line, as rounded, over t's pixels a line. At 16 bits the CRTC
       counts two a pixel and the DCLK is the pixel clock, as the BIOS's 16-bit modes have it in 86Box's model,
       where a line lasts its characters x 8 over twice the DCLK: to confirm on bench C) */
    out->dclk_khz = hal_div64((uint64_t)t->pclk_khz * (ht + 1) * 8, hal_timing_htotal(t) * k);
    return 0;
}

int virge_pll_compute(uint32_t khz, uint32_t ref_khz, uint32_t vco_max_khz, unsigned r_max, struct virge_pll *out)
{
    uint32_t best_err = 0xFFFFFFFFu, r, n;
    if (!khz || !ref_khz)
        return -1;
    for (r = 0; r <= r_max; r++) {
        uint32_t vco = khz << r;
        if (vco < 135000u || vco > vco_max_khz)
            continue;
        for (n = 1; n <= 31; n++) {
            uint32_t m2 = hal_div64((uint64_t)vco * (n + 2) + ref_khz / 2, ref_khz), got, err;
            if (m2 < 3 || m2 > 129)
                continue;                       /* (M 1-127) */
            got = hal_div64((uint64_t)ref_khz * m2, n + 2) >> r;
            err = got > khz ? got - khz : khz - got;
            if (err < best_err) {
                best_err = err;
                out->m = (uint8_t)(m2 - 2), out->n = (uint8_t)n, out->r = (uint8_t)r;
                out->khz = got;
            }
        }
    }
    return best_err == 0xFFFFFFFFu || best_err * 200u > khz ? -1 : 0;    /* (within 0.5%) */
}

uint32_t virge_pll_khz(uint8_t m, uint8_t n, uint8_t r, uint32_t ref_khz)
{
    return hal_div64((uint64_t)ref_khz * ((m & 0x7Fu) + 2), (n & 0x1Fu) + 2) >> (r & 7u);
}

/* ---- on the card: the VGA ports */

static void cr_w(uint8_t i, uint8_t v)
{
    sys_outb(0x3D4, i);
    sys_outb(0x3D5, v);
}

static uint8_t cr_r(uint8_t i)
{
    sys_outb(0x3D4, i);
    return sys_inb(0x3D5);
}

static void sr_w(uint8_t i, uint8_t v)
{
    sys_outb(0x3C4, i);
    sys_outb(0x3C5, v);
}

static uint8_t sr_r(uint8_t i)
{
    sys_outb(0x3C4, i);
    return sys_inb(0x3C5);
}

int virge_mode_set(const struct virge_crtc_set *s, const struct virge_pll *p)
{
    static const uint8_t vga[] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x10, 0x12, 0x13,
                                   0x15, 0x16, 0x18, 0x11 };   /* (CR14 and CR17 the BIOS's mode's: its addressing) */
    uint8_t sr1, sr15;
    unsigned i;
    cr_w(0x38, 0x48);                           /* (S3's registers unlocked: CR2D-3F, CR40 and up, SR9-SRFF) */
    cr_w(0x39, 0xA5);
    sr_w(0x08, 0x06);
    sr1 = sr_r(0x01);
    sr_w(0x01, (uint8_t)(sr1 | 0x20));          /* (the screen off meanwhile) */
    /* The DCLK: N and R, M, then loaded (SR15 <1>, its <5> pulsed: as BIOSes and X.Org's driver load it). */
    sr_w(0x12, (uint8_t)(p->n | p->r << 5));
    sr_w(0x13, p->m);
    sr15 = (uint8_t)(sr_r(0x15) & ~0x21);
    sr_w(0x15, (uint8_t)(sr15 | 0x02));
    sr_w(0x15, (uint8_t)(sr15 | 0x22));
    sr_w(0x15, (uint8_t)(sr15 | 0x02));
    sr_w(0x15, sr15);
    sys_outb(0x3C2, s->misc);                   /* (clock select 3: the DCLK; the syncs' polarities) */
    cr_w(0x11, (uint8_t)(cr_r(0x11) & 0x7F));   /* (CR0-7 unprotected) */
    for (i = 0; i < sizeof vga; i++)
        cr_w(vga[i], s->crtc[vga[i]]);
    cr_w(0x0C, 0), cr_w(0x0D, 0);               /* (the display's start: the framebuffer's first byte) */
    cr_w(0x69, 0);
    cr_w(0x5D, s->cr5d);
    cr_w(0x5E, (uint8_t)((cr_r(0x5E) & 0x80) | s->cr5e));
    cr_w(0x51, (uint8_t)((cr_r(0x51) & ~0x30) | s->cr51));
    cr_w(0x3B, s->cr3b);
    sr_w(0x01, sr1);
    return 0;
}
