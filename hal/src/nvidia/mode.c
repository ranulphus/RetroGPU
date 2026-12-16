/* NVIDIA modes GLOS sets itself (nvidia/mode.h; GLOS's docs/v1/display-modes.md, M8). VGA's CRTC registers as the
 * standard has them, with NV's conventions (the blank's end one character and line early; the horizontal sync a
 * character late, as NV's own BIOS sets it); NV's
 * extended registers, the VPLL and the FIFO's arbitration as X.Org's MIT-licensed nv driver 2.1.23 has them, the
 * PLL's select as nouveau keeps it (behaviour references: the code here is this file's own). */
#include <string.h>

#include "nvidia/mode.h"

/* Characters of 8 pixels, a boundary rounded to the nearest. */
static unsigned chars(unsigned px)
{
    return (px + 4u) / 8u;
}

int tnt2_crtc_compute(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom, int arch,
                      struct tnt2_crtc_set *out)
{
    unsigned z = zoom ? zoom : 1u, htot_px = hal_timing_htotal(t);
    unsigned HD = chars(t->h_active / z), HSS = chars((t->h_active + t->h_front) / z);
    unsigned HSE = chars((t->h_active + t->h_front + t->h_sync) / z), HT = chars(htot_px / z);
    unsigned va = t->v_active, vsa = va + t->v_front, vse = vsa + t->v_sync, vtot = hal_timing_vtotal(t);
    unsigned hd, hs, he, ht, hbs, hbe, vd, vs, ve, vt, vbs, vbe, offset, vmax = arch == 30 ? 0xFFFu : 0x7FFu;
    memset(out, 0, sizeof *out);
    if ((arch != 4 && arch != 30) || (bpp != 8 && bpp != 16 && bpp != 32) || (z != 1 && z != 2)
        || (t->flags & (HAL_T_INTERLACE | HAL_T_DBLSCAN)) || !t->h_active || !va || !htot_px || !vtot)
        return -1;
    if (HD < 2 || HT < 6 || HSS <= HD || HSE <= HSS || HT < HSE)
        return -1;
    /* (NVDACInit's display end, blank and total: each - 1, the total - 5. The syncs as the card's own BIOS sets them,
       not as NVDACInit: the horizontal one's start and end a character late, the vertical one's at its lines. The
       FX 5200's BIOS (bench G, 2026-12-03) at DMT's 640x480, 800x600 and 1024x768 alike; NVDACInit's - 1 put GLOS's
       1440x900 two characters early on the VW195, its right 20 pixels cut, and moved two late it was whole.) */
    hd = HD - 1, hs = HSS + 1, he = HSE + 1, ht = HT - 5, hbs = HD - 1, hbe = HT - 1;
    vd = va - 1, vs = vsa, ve = vse, vt = vtot - 2, vbs = va - 1, vbe = vtot - 1;
    if (ht > 0x1FF || hd > 0x1FF || hs > 0x1FF || vt > vmax || vd > vmax || vs > vmax)
        return -1;
    /* The sync's end is CR05's 5 bits, the vertical sync's end CR11's 4: matched against the counter's low bits, so
       a sync must be shorter than they count. The blank's ends (7 bits: CR03, CR05 <7>, CR25 <4>; CR16's 8) the
       same: a longer blank (a narrow mode centred in a wide timing, M9) ends that many characters or lines after it
       begins, the rest of the porch the border's colour (black), the sync still within it. */
    if (HSE - HSS >= 32 || vse - vsa >= 16 || !t->v_sync || vsa <= va || vse > vtot)
        return -1;
    if (hbe - hbs > 127)
        hbe = hbs + 127;
    if (vbe - vbs > 255)
        vbe = vbs + 255;
    if (he > hbe || ve > vbe)
        return -1;
    if (!pitch_px || (pitch_px * (bpp / 8u)) % 8u)
        return -1;
    offset = pitch_px * (bpp / 8u) / 8u;
    if (offset > 0x7FF)
        return -1;
    out->crtc[0x00] = (uint8_t)ht;
    out->crtc[0x01] = (uint8_t)hd;
    out->crtc[0x02] = (uint8_t)hbs;
    out->crtc[0x03] = (uint8_t)((hbe & 0x1F) | 0x80);
    out->crtc[0x04] = (uint8_t)hs;
    out->crtc[0x05] = (uint8_t)(((hbe & 0x20) << 2) | (he & 0x1F));
    out->crtc[0x06] = (uint8_t)vt;
    /* (the line compare at 3FFh: CR18, CR07 <4>, CR09 <6>) */
    out->crtc[0x07] = (uint8_t)(((vt & 0x100) >> 8) | ((vd & 0x100) >> 7) | ((vs & 0x100) >> 6) | ((vbs & 0x100) >> 5)
                                | 0x10 | ((vt & 0x200) >> 4) | ((vd & 0x200) >> 3) | ((vs & 0x200) >> 2));
    out->crtc[0x08] = 0;
    out->crtc[0x09] = (uint8_t)((z == 2 ? 0x80 : 0) | 0x40 | ((vbs & 0x200) >> 4));
    out->crtc[0x10] = (uint8_t)vs;
    out->crtc[0x11] = (uint8_t)((ve & 0x0F) | 0x20);    /* (the vertical interrupt off; CR0-7 writable) */
    out->crtc[0x12] = (uint8_t)vd;
    out->crtc[0x13] = (uint8_t)offset;
    out->crtc[0x15] = (uint8_t)vbs;
    out->crtc[0x16] = (uint8_t)vbe;
    out->crtc[0x18] = 0xFF;
    out->cr19 = (uint8_t)((offset & 0x700) >> 3);
    out->cr1a = (uint8_t)(HD * 8u < 1280u ? 0x04 : 0x00);
    out->cr25 = (uint8_t)(((hbe & 0x40) >> 2) | ((vbs & 0x400) >> 7) | ((vs & 0x400) >> 8) | ((vd & 0x400) >> 9)
                          | ((vt & 0x400) >> 10));
    out->cr2d = (uint8_t)(((ht & 0x100) >> 8) | ((hd & 0x100) >> 7) | ((hbs & 0x100) >> 6) | ((hs & 0x100) >> 5));
    out->cr41 = (uint8_t)(((vt & 0x800) >> 11) | ((vd & 0x800) >> 9) | ((vs & 0x800) >> 7) | ((vbs & 0x800) >> 5));
    /* (MISC 23h as nouveau has it: the clock is the VPLL's by PLL_COEFF_SELECT, whatever MISC's select says) */
    out->misc = (uint8_t)(0x23 | ((t->flags & HAL_T_HPOS) ? 0 : 0x40) | ((t->flags & HAL_T_VPOS) ? 0 : 0x80));
    out->dblscan = (uint8_t)(z == 2);
    out->v_display = (uint16_t)va;
    out->pitch_bytes = pitch_px * (bpp / 8u);
    /* (t's line rate kept: the CRTC's pixels a line, as rounded to characters, over t's pixels a line) */
    out->vclk_khz = hal_div64((uint64_t)t->pclk_khz * HT * 8u, htot_px);
    return 0;
}

int tnt2_vpll_compute(uint32_t khz, uint32_t ref_khz, struct tnt2_pll *out)
{
    uint32_t best = 0xFFFFFFFFu, lo = ref_khz == 13500 ? 7u : 8u, p, m;
    if (!khz || !ref_khz)
        return -1;
    for (p = 0; p <= 4; p++) {
        uint32_t vco = khz << p;
        if (vco < 128000u || vco > 350000u)
            continue;
        for (m = lo; m <= lo + 6u; m++) {
            /* (CalcVClock's N rounds down; the next N up as well: the nearer of the two) */
            uint32_t n0 = vco * m / ref_khz, n;
            for (n = n0; n <= n0 + 1u; n++) {
                uint32_t got, err;
                if (n < 1 || n > 255)
                    continue;
                got = (ref_khz * n / m) >> p;
                err = got > khz ? got - khz : khz - got;
                if (err < best) {
                    best = err;
                    out->m = (uint8_t)m, out->n = (uint8_t)n, out->p = (uint8_t)p;
                    out->khz = got;
                }
            }
        }
    }
    return best == 0xFFFFFFFFu || best * 200u > khz ? -1 : 0;     /* (within 0.5%) */
}

uint32_t tnt2_pll_khz(uint32_t reg, uint32_t ref_khz)
{
    uint32_t m = reg & 0xFFu, n = (reg >> 8) & 0xFFu, p = (reg >> 16) & 0x0Fu;
    return m ? (ref_khz * n / m) >> p : 0;
}

/* nv4CalcArbitration with the overlay off and no media port: the time the CRTC waits for memory (a page miss, the
   memory's, the core's and the pixel clock's latencies) at its drain rate gives the low-water mark; the setting is
   no good where the FIFO (512 bytes, bursts of 128) can't refill as fast as it drains, or the mark passes 519. The
   memory's extra cycles tried from 3 down to 0, as there. */
static int arb_nv4(uint32_t pclk, unsigned bpp, const struct tnt2_mem *mem, struct tnt2_arb *out)
{
    const int cbs = 128;
    int nvclks = 10, mclks = 13 + (int)mem->cas, extra, ok = 0;
    long clwm = 0;
    if (!pclk || !mem->mclk_khz || !mem->nvclk_khz || mem->width < 64)
        return -1;
    for (extra = 3; extra >= 0; extra--) {
        long us_m = (long)(mclks + extra) * 1000000L / (long)mem->mclk_khz;
        long us_n = (long)nvclks * 1000000L / (long)mem->nvclk_khz;
        long us_p = (long)nvclks * 1000000L / (long)pclk;
        long cpm_us = 3L * (long)mem->page_miss * 1000000L / (long)mem->mclk_khz;
        long us_crt = cpm_us + us_m + us_n + us_p, m1, p1;
        uint32_t drain = pclk * (bpp / 8u);
        clwm = (long)hal_div64((uint64_t)us_crt * drain, 1000000u) + 1;
        m1 = clwm + cbs - 512;
        p1 = m1 * (long)pclk / (long)mem->mclk_khz * (long)bpp / 8;
        if (!((p1 < m1 && m1 > 0) || clwm > 519)) {
            ok = 1;
            break;
        }
    }
    if (!ok)
        return -1;
    if (clwm < 384)
        clwm = 384;
    out->burst = 3;                             /* (128 bytes: log2(128 / 16)) */
    out->lwm = (uint8_t)(clwm >> 3);
    out->lwm_hi = 0;
    return 0;
}

int tnt2_arb_compute(int arch, uint32_t vclk_khz, unsigned bpp, const struct tnt2_mem *mem, struct tnt2_arb *out)
{
    memset(out, 0, sizeof *out);
    if (arch == 4)
        return arb_nv4(vclk_khz, bpp, mem, out);
    if (arch == 30) {
        /* (nv30UpdateArbitrationSettings: a FIFO of 2048 bytes, bursts of 512, the mark 2048 - 512, whatever the
           clock) */
        out->burst = 4;
        out->lwm = (uint8_t)((2048 - 512) >> 3);
        out->lwm_hi = (uint8_t)(((2048 - 512) >> 3) >> 8);
        return 0;
    }
    return -1;
}

uint32_t tnt2_vclk_max(int arch, uint16_t device)
{
    if (arch == 4)
        return device == 0x0020 ? 250000u : 300000u;
    return arch == 30 ? 350000u : 0;
}

/* ---- on the card: BAR0's PCIO (the CRTC), PRMVIO (the sequencer, MISC), PRAMDAC, PCRTC, PEXTDEV, PFB. A host test
   defines TNT2_MODE_IO and its own four first, to watch the writes. */
#ifndef TNT2_MODE_IO
static uint8_t rd8(volatile uint8_t *r, uint32_t off) { return r[off]; }
static void wr8(volatile uint8_t *r, uint32_t off, uint8_t v) { r[off] = v; }
static uint32_t rd32(volatile uint8_t *r, uint32_t off) { return *(volatile uint32_t *)(r + off); }
static void wr32(volatile uint8_t *r, uint32_t off, uint32_t v) { *(volatile uint32_t *)(r + off) = v; }
#endif

static void cr_w(volatile uint8_t *r, uint8_t i, uint8_t v)
{
    wr8(r, 0x6013D4, i);
    wr8(r, 0x6013D5, v);
}

static uint8_t cr_r(volatile uint8_t *r, uint8_t i)
{
    wr8(r, 0x6013D4, i);
    return rd8(r, 0x6013D5);
}

static void sr_w(volatile uint8_t *r, uint8_t i, uint8_t v)
{
    wr8(r, 0x0C03C4, i);
    wr8(r, 0x0C03C5, v);
}

static uint8_t sr_r(volatile uint8_t *r, uint8_t i)
{
    wr8(r, 0x0C03C4, i);
    return rd8(r, 0x0C03C5);
}

int tnt2_mem_read(volatile uint8_t *regs, int arch, struct tnt2_mem *out)
{
    uint32_t strap = rd32(regs, 0x101000), cfg1 = rd32(regs, 0x100204);
    memset(out, 0, sizeof *out);
    if (arch != 4 && arch != 30)
        return -1;
    out->ref_khz = (strap & 0x40) ? 14318u : 13500u;
    if (arch == 30 && (strap & (1u << 22)))
        out->ref_khz = 27000u;                  /* (a two-headed chip's third crystal: nv_setup.c's) */
    out->mclk_khz = tnt2_pll_khz(rd32(regs, 0x680504), out->ref_khz);
    out->nvclk_khz = tnt2_pll_khz(rd32(regs, 0x680500), out->ref_khz);
    out->width = arch == 30 || (strap & 0x10) ? 128u : 64u;
    out->cas = cfg1 & 0x0F;
    out->page_miss = ((cfg1 >> 4) & 0x0F) + ((cfg1 >> 31) & 1);
    return out->mclk_khz && out->nvclk_khz ? 0 : -1;
}

int tnt2_mode_write(volatile uint8_t *regs, int arch, const struct tnt2_crtc_set *s, const struct tnt2_pll *p,
                    const struct tnt2_arb *a)
{
    /* (CR0C-0F the start and the text cursor, CR14 and CR17 the BIOS's mode's addressing: not written) */
    static const uint8_t vga[] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x10, 0x12, 0x13, 0x15,
                                   0x16, 0x18, 0x11 };
    uint8_t sr1;
    unsigned i;
    if (arch != 4 && arch != 30)
        return -1;
    cr_w(regs, 0x1F, 0x57);                     /* (NV's extended registers unlocked) */
    cr_w(regs, 0x11, (uint8_t)(cr_r(regs, 0x11) & 0x7F));
    sr1 = sr_r(regs, 0x01);
    sr_w(regs, 0x01, (uint8_t)(sr1 | 0x20));    /* (the screen off meanwhile) */
    cr_w(regs, 0x1B, a->burst);
    cr_w(regs, 0x20, a->lwm);
    if (arch == 30)
        cr_w(regs, 0x47, a->lwm_hi);
    cr_w(regs, 0x1C, (uint8_t)(cr_r(regs, 0x1C) & ~0x20));
    /* The VPLL: the select's VPLL, MPLL and NVPLL programmable and VCLK's ratio (the other head's and TV's bits
       kept, as nouveau does), then M, N, P. */
    wr32(regs, 0x68050C, (rd32(regs, 0x68050C) & 0x300F0A00u) | 0x10000700u);
    wr32(regs, 0x680508, (uint32_t)p->p << 16 | (uint32_t)p->n << 8 | p->m);
    /* (MISC's clock select as the BIOS's mode left it) */
    wr8(regs, 0x0C03C2, (uint8_t)(s->misc | (rd8(regs, 0x0C03CC) & 0x0C)));
    for (i = 0; i < sizeof vga; i++)
        cr_w(regs, vga[i], s->crtc[vga[i]]);
    cr_w(regs, 0x19, s->cr19);
    cr_w(regs, 0x1A, s->cr1a);
    cr_w(regs, 0x25, s->cr25);
    cr_w(regs, 0x2D, s->cr2d);
    cr_w(regs, 0x39, 0xFF);                     /* (not interlaced) */
    cr_w(regs, 0x31, (uint8_t)((cr_r(regs, 0x31) & ~0x02) | (s->dblscan ? 0x02 : 0)));
    if (arch == 30) {
        uint32_t cc = rd32(regs, 0x600810);
        cr_w(regs, 0x41, s->cr41);
        wr32(regs, 0x600810, (cc & ~0x10u) | (s->dblscan ? 0x10u : 0));
        wr32(regs, 0x600830, (uint32_t)s->v_display - 3u);
        wr32(regs, 0x600834, (uint32_t)s->v_display - 1u);
        /* (the scan-out pitch a VBE mode of the NV34 takes, as tnt2_set_pitch writes it: both heads, tied) */
        wr32(regs, 0x600820, s->pitch_bytes);
        wr32(regs, 0x602820, s->pitch_bytes);
    }
    wr32(regs, 0x600800, 0);                    /* (the display's start: the framebuffer's first byte) */
    sr_w(regs, 0x01, sr1);
    return 0;
}
