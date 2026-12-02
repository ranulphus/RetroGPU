/* ATI Rage 128 modes GLOS sets itself (r128/mode.h; GLOS's docs/v1/display-modes.md, M8). CRTC 1, the PPLL and
 * the DDA as xf86-video-ati's r128 driver (xf86-video-r128 6.12.1, MIT-licensed) programs them; the code here is
 * this file's own. */
#include <string.h>

#include "r128/mode.h"

static uint32_t div_round(uint32_t n, uint32_t d) { return d ? (n + d / 2) / d : 0; }

int r128_crtc_compute(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom,
                      struct r128_crtc_set *out)
{
    /* (the sync's start pushed later by depth on a CRT: R128InitCrtcRegisters' hsync_fudge_default by format) */
    unsigned fudge = bpp == 8 ? 0x12 : bpp == 32 ? 0x05 : 0x09;
    unsigned z = zoom ? zoom : 1u, ha, hss, hse, htot, HT, wid, va, vss, vse, vtot;
    memset(out, 0, sizeof *out);
    if ((bpp != 8 && bpp != 15 && bpp != 16 && bpp != 32) || (z != 1 && z != 2)
        || (t->flags & (HAL_T_INTERLACE | HAL_T_DBLSCAN)) || !t->h_active || !t->v_active)
        return -1;
    if (t->h_active % z || t->h_front % z || t->h_sync % z || t->h_back % z)
        return -1;
    /* (the display across rounded out to 8 pixels: 1366 shows as 1368, the pitch's padding beyond it) */
    ha = (t->h_active / z + 7) & ~7u, hss = (t->h_active + t->h_front) / z, hse = hss + t->h_sync / z;
    htot = hal_timing_htotal(t) / z;
    HT = (htot + 4) / 8;
    va = t->v_active, vss = va + t->v_front, vse = vss + t->v_sync, vtot = hal_timing_vtotal(t);
    if (ha / 8 - 1 > 0x1FF || HT - 1 > 0x3FF || hss < 8 || hss <= ha || hse > htot)
        return -1;
    wid = (hse - hss) / 8;
    if (!wid)
        wid = 1;
    if (wid > 0x3F || vtot - 1 > 0x7FF || vss <= va || vse > vtot || vse - vss > 0x1F)
        return -1;
    if (!pitch_px || pitch_px % 8 || pitch_px / 8 > 0x3FF)
        return -1;
    out->h_total_disp = ((HT - 1) & 0xFFFF) | (ha / 8 - 1) << 16;
    out->h_sync_strt_wid = ((hss - 8 + fudge) & 0xFFF) | wid << 16 | ((t->flags & HAL_T_HPOS) ? 0 : 1u << 23);
    out->v_total_disp = ((vtot - 1) & 0xFFFF) | (va - 1) << 16;
    out->v_sync_strt_wid = ((vss - 1) & 0xFFF) | ((vse - vss ? vse - vss : 1) & 0x1F) << 16
                           | ((t->flags & HAL_T_VPOS) ? 0 : 1u << 23);
    out->pitch = pitch_px / 8;
    out->dblscan = (uint8_t)(z == 2);
    /* (t's line rate kept: the total as rounded to 8 pixels over t's own, HTOTAL_CNTL being 0 here as X.org's) */
    out->pclk_khz = hal_div64((uint64_t)t->pclk_khz * HT * 8u, hal_timing_htotal(t));
    return 0;
}

int r128_ppll_compute(uint32_t khz, const struct radeon_pll_info *pi, struct r128_ppll *out)
{
    static const uint8_t div[8] = { 1, 2, 4, 8, 3, 0, 6, 12 };
    uint32_t ref = pi->ref_10khz * 10u, rd = pi->ref_div & 0x3FF, lo = pi->out_min * 10u, hi = pi->out_max * 10u;
    uint32_t best = 0xFFFFFFFFu, i;
    if (!khz || !ref || !rd)
        return -1;
    for (i = 0; i < 8; i++) {
        uint32_t vco, fb, got, err;
        if (!div[i])
            continue;
        vco = khz * div[i];
        if (vco < lo || vco > hi)
            continue;
        fb = (rd * vco + ref / 2) / ref;
        if (fb < 4 || fb > 0x7FF)
            continue;
        got = ref * fb / (rd * div[i]);
        err = got > khz ? got - khz : khz - got;
        if (err < best) {
            best = err;
            out->ref_div = (uint16_t)rd, out->fb_div = (uint16_t)fb;
            out->post_div = div[i], out->post_code = (uint8_t)i;
            out->khz = got;
        }
    }
    return best == 0xFFFFFFFFu || best * 100u > khz ? -1 : 0;
}

int r128_ram_of(uint32_t mem_cntl, uint16_t device, struct r128_ram *out)
{
    static const struct r128_ram ram[4] = {
        { 4, 4, 3, 3, 1, 3, 1, 16 },            /* (128-bit SDR SGRAM 1:1) */
        { 4, 8, 3, 3, 1, 3, 1, 17 },            /* (64-bit SDR SGRAM 1:1) */
        { 4, 4, 1, 2, 1, 2, 1, 16 },            /* (64-bit SDR SGRAM 2:1) */
        { 4, 4, 3, 3, 2, 3, 1, 16 },            /* (64-bit DDR SGRAM) */
    };
    unsigned i = 1;
    switch (mem_cntl & 3) {
    case 0:
        /* (X.org's 128-bit chips: TF TL TR, LE LF, MF ML, RE RF RG) */
        switch (device) {
        case 0x5446: case 0x544C: case 0x5452: case 0x4C45: case 0x4C46: case 0x4D46: case 0x4D4C:
        case 0x5245: case 0x5246: case 0x5247:
            i = 0;
            break;
        }
        break;
    case 1: i = 2; break;
    case 2: i = 3; break;
    }
    *out = ram[i];
    return 0;
}

static unsigned min_bits(uint32_t v)
{
    unsigned bits;
    if (!v)
        return 1;
    for (bits = 0; v; v >>= 1, bits++)
        ;
    return bits;
}

int r128_dda_compute(uint32_t xclk_10khz, uint32_t vclk_10khz, unsigned bpp, const struct r128_ram *ram,
                     uint32_t *dda_config, uint32_t *dda_on_off)
{
    /* (R128InitDDARegisters: a FIFO 128 bits wide, 32 deep; the XCLKs a transfer of it takes at the pixels' rate) */
    uint32_t bits = (bpp == 15 ? 16u : bpp), xpt, up, xptp, roff, ron;
    if (!xclk_10khz || !vclk_10khz || (bits != 8 && bits != 16 && bits != 32))
        return -1;
    xpt = div_round(xclk_10khz * 128u, vclk_10khz * bits);
    up = min_bits(xpt) + 1;
    if (up > 11)
        return -1;
    xptp = div_round((xclk_10khz * 128u) << (11 - up), vclk_10khz * bits);
    roff = xptp * (32 - 4);
    ron = (4 * ram->mb + 3 * (ram->trcd > 2 ? ram->trcd - 2 : 0) + 2 * ram->trp + ram->twr + ram->cl + ram->tr2w + xpt)
          << (11 - up);
    if (ron + ram->rloop >= roff)
        return -1;
    *dda_config = xptp | up << 16 | ram->rloop << 20;
    *dda_on_off = ron << 16 | roff;
    return 0;
}

/* ---- on the card. A host test defines R128_MODE_IO and its own three first. */
#ifndef R128_MODE_IO
static void wr8(volatile uint8_t *r, uint32_t off, uint8_t v) { r[off] = v; }
static uint32_t rd32(volatile uint8_t *r, uint32_t off) { return *(volatile uint32_t *)(r + off); }
static void wr32(volatile uint8_t *r, uint32_t off, uint32_t v) { *(volatile uint32_t *)(r + off) = v; }
#endif

static uint32_t pll_rd(volatile uint8_t *r, uint8_t i)
{
    wr8(r, 0x08, (uint8_t)(i & 0x3F));
    return rd32(r, 0x0C);
}

static void pll_wr(volatile uint8_t *r, uint8_t i, uint32_t v)
{
    wr8(r, 0x08, (uint8_t)((i & 0x3F) | 0x80));
    wr32(r, 0x0C, v);
}

static void pll_mask(volatile uint8_t *r, uint8_t i, uint32_t v, uint32_t keep)
{
    pll_wr(r, i, (pll_rd(r, i) & keep) | (v & ~keep));
}

int r128_mode_write(volatile uint8_t *mmio, const struct r128_crtc_set *s, const struct r128_ppll *p,
                    uint32_t dda_config, uint32_t dda_on_off, void (*delay_us)(uint32_t us))
{
    uint32_t gen = rd32(mmio, 0x50), i;
    int ok = 0;
    /* The DDA, then CRTC 1 (its memory requests off meanwhile), then the PPLL: R128's mode set's order. */
    wr32(mmio, 0x2E0, dda_config);
    wr32(mmio, 0x2E4, dda_on_off);
    wr32(mmio, 0x50, gen | (1u << 26));
    wr32(mmio, 0x200, s->h_total_disp);
    wr32(mmio, 0x204, s->h_sync_strt_wid);
    wr32(mmio, 0x208, s->v_total_disp);
    wr32(mmio, 0x20C, s->v_sync_strt_wid);
    wr32(mmio, 0x224, 0);
    wr32(mmio, 0x22C, s->pitch);
    wr32(mmio, 0x50, (gen & ~((1u << 26) | 1u | 2u)) | (s->dblscan ? 1u : 0));
    pll_mask(mmio, 0x08, 0, ~3u);               /* (VCLK_ECP_CNTL: the CPU's clock meanwhile) */
    pll_mask(mmio, 0x02, 1u | (1u << 16) | (1u << 17), ~(1u | (1u << 16) | (1u << 17)));
    wr32(mmio, 0x08, rd32(mmio, 0x08) | (3u << 8));     /* (PLL_DIV_SEL: PPLL_DIV_3) */
    pll_mask(mmio, 0x03, p->ref_div, ~0x3FFu);
    pll_mask(mmio, 0x07, p->fb_div, ~0x7FFu);
    pll_mask(mmio, 0x07, (uint32_t)p->post_code << 16, ~(7u << 16));
    for (i = 0; i < 10000 && (pll_rd(mmio, 0x03) & (1u << 15)); i++)
        ;
    pll_mask(mmio, 0x03, 1u << 15, ~(1u << 15));
    for (i = 0; i < 10000; i++)
        if (!(pll_rd(mmio, 0x03) & (1u << 15))) {
            ok = 1;
            break;
        }
    pll_wr(mmio, 0x09, 0);                      /* (HTOTAL_CNTL) */
    pll_mask(mmio, 0x02, 0, ~(1u | 2u | (1u << 16) | (1u << 17)));
    if (delay_us)
        delay_us(5000);
    pll_mask(mmio, 0x08, 3u, ~3u);              /* (the PPLL's clock for the pixels) */
    return ok ? 0 : -1;
}
