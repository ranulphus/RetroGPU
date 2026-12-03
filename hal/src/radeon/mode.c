/* ATI Radeon (R100 family) modes GLOS sets itself (radeon/mode.h; GLOS's docs/v1/display-modes.md, M8). The CRTC
 * and the PPLL as xf86-video-ati's legacy_crtc.c programs them, the BIOS's PLL table as Linux's radeon_combios.c
 * reads it, the display FIFO's levels as Linux's r100_bandwidth_update works them out (its R100 path, its 20.12
 * fixed point); all MIT-licensed behaviour references, the code here this file's own. */
#include <string.h>

#include "radeon/mode.h"

int radeon_crtc_compute(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom,
                        struct radeon_crtc_set *out)
{
    unsigned z = zoom ? zoom : 1u, ha, hss, hse, htot, wid, va, vss, vse, vtot;
    memset(out, 0, sizeof *out);
    if ((bpp != 8 && bpp != 15 && bpp != 16 && bpp != 32) || (z != 1 && z != 2)
        || (t->flags & (HAL_T_INTERLACE | HAL_T_DBLSCAN)) || !t->h_active || !t->v_active)
        return -1;
    if (t->h_active % z || t->h_front % z || t->h_sync % z || t->h_back % z)
        return -1;
    /* (the display across rounded out to 8 pixels: 1366 shows as 1368, the pitch's padding beyond it) */
    ha = (t->h_active / z + 7) & ~7u, hss = (t->h_active + t->h_front) / z, hse = hss + t->h_sync / z;
    htot = hal_timing_htotal(t) / z;
    va = t->v_active, vss = va + t->v_front, vse = vss + t->v_sync, vtot = hal_timing_vtotal(t);
    /* (the display across in 8s; the total's 8s - 1 in 10 bits, its last pixels in HTOTAL_CNTL; the sync's start
       - 8 in pixels, its width in 8s, 6 bits; the vertical values - 1 in 11 bits, the sync's width 5) */
    if (ha / 8 - 1 > 0x1FF || htot / 8 - 1 > 0x3FF || hss < 8 || hss <= ha || hse > htot)
        return -1;
    wid = (hse - hss) / 8;
    if (!wid)
        wid = 1;
    if (wid > 0x3F || vtot - 1 > 0x7FF || vss <= va || vse > vtot || vse - vss > 0x1F)
        return -1;
    if (!pitch_px || pitch_px % 8 || pitch_px / 8 > 0x7FF)
        return -1;
    out->h_total_disp = ((htot / 8 - 1) & 0x3FF) | ((ha / 8 - 1) & 0x1FF) << 16;
    out->h_sync_strt_wid = ((hss - 8) & 0x1FFF) | (wid & 0x3F) << 16 | ((t->flags & HAL_T_HPOS) ? 0 : 1u << 23);
    out->v_total_disp = ((vtot - 1) & 0xFFFF) | (va - 1) << 16;
    out->v_sync_strt_wid = ((vss - 1) & 0xFFF) | ((vse - vss ? vse - vss : 1) & 0x1F) << 16
                           | ((t->flags & HAL_T_VPOS) ? 0 : 1u << 23);
    out->pitch = pitch_px / 8 | (pitch_px / 8) << 16;
    out->dblscan = (uint8_t)(z == 2);
    out->htotal_cntl = (uint8_t)(htot & 7);
    out->h_display = (uint16_t)ha;
    out->v_display = (uint16_t)va;
    out->pclk_khz = t->pclk_khz / z;
    return 0;
}

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32le(const uint8_t *p) { return rd16(p) | rd16(p + 2) << 16; }

int radeon_bios_pll(const uint8_t *rom, uint32_t len, struct radeon_pll_info *out)
{
    uint32_t hdr, tab;
    memset(out, 0, sizeof *out);
    if (len < 0x4A || rom[0] != 0x55 || rom[1] != 0xAA)
        return -1;
    hdr = rd16(rom + 0x48);
    if (hdr + 0x32 > len)
        return -1;
    tab = rd16(rom + hdr + 0x30);
    if (!tab || tab + 0x1A > len)
        return -1;
    out->mclk = rd16(rom + tab + 0x08);
    out->sclk = rd16(rom + tab + 0x0A);
    out->ref_10khz = rd16(rom + tab + 0x0E);
    out->ref_div = rd16(rom + tab + 0x10);
    out->out_min = rd32le(rom + tab + 0x12);
    out->out_max = rd32le(rom + tab + 0x16);
    if (!out->sclk)
        out->sclk = 20000;                      /* (200 MHz when the BIOS says none: radeon_combios.c's) */
    if (!out->mclk)
        out->mclk = 20000;
    return out->ref_10khz && out->ref_div && out->ref_div <= 0x3FF && out->out_max > out->out_min ? 0 : -1;
}

int radeon_ppll_compute(uint32_t khz, const struct radeon_pll_info *pi, struct radeon_ppll *out)
{
    /* (PPLL_DIV_3's post divider codes: legacy_crtc.c's table, from the Rage 128 manual) */
    static const uint8_t div[8] = { 1, 2, 4, 8, 3, 16, 6, 12 };
    uint32_t ref = pi->ref_10khz * 10u, rd = pi->ref_div & 0x3FF, lo = pi->out_min * 10u, hi = pi->out_max * 10u;
    uint32_t best = 0xFFFFFFFFu, i;
    if (!khz || !ref || !rd)
        return -1;
    for (i = 0; i < 8; i++) {
        uint32_t vco = khz * div[i], fb, got, err;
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
    return best == 0xFFFFFFFFu || best * 100u > khz ? -1 : 0;     /* (within 1%) */
}

/* ---- the FIFO's levels: 20.12 fixed point, as drm_fixed.h's (its division rounded) */

typedef uint32_t fx;
#define FX(a) ((fx)(a) << 12)
#define FX_HALF(a) (FX(a) + 2048u)

static fx fx_mul(fx a, fx b) { return (fx)(((uint64_t)a * b + 2048u) >> 12); }

static fx fx_div(fx a, fx b)
{
    return b ? (hal_div64((uint64_t)a << 13, b) + 1u) / 2u : 0;
}

int radeon_bw_compute(const struct radeon_mem *m, uint32_t pclk_khz, unsigned h_display, unsigned pixel_bytes,
                      uint32_t old, uint32_t *grph_buffer_cntl)
{
    /* (CAS latencies by MEM_SDRAM_MODE_REG <22:20>: the RV100's as X.org's MemTcas, half clocks at 5 and 6; the
       others' the field itself) */
    static const fx tcas_rv100[8] = { FX(0), FX(1), FX(2), FX(3), FX(0), FX_HALF(1), FX_HALF(2), FX(0) };
    fx sclk, mclk, mem_bw, pix, peak, trcd, trp, tras, tcas, sclk_eff, lat_sclk, lat_mclk, cur_mclk, cur_sclk;
    fx over, lat, drain, crit_ff, tmp;
    uint32_t mtc = m->timing_cntl, data, max_stop = m->small_fifo ? 0x5C : 0x7C, stop, crit, v;
    unsigned c, cur_size = 16;
    if (!m->sclk || !m->mclk || !pclk_khz || (pixel_bytes != 1 && pixel_bytes != 2 && pixel_bytes != 4))
        return -1;
    sclk = fx_div(FX(m->sclk), FX(100));        /* (MHz) */
    mclk = fx_div(FX(m->mclk), FX(100));
    mem_bw = fx_mul(mclk, FX((m->width / 8) * (m->ddr ? 2u : 1u)));
    pix = fx_div(FX(pclk_khz), FX(1000));
    peak = fx_mul(pix, FX(pixel_bytes));
    mem_bw = fx_mul(mem_bw, FX(0) + 3277u);     /* (0.8 of it) */
    if (peak >= mem_bw)
        return -1;                              /* (r100.c warns of flicker; a mode GLOS chooses can be another) */
    if (m->rv100) {
        trcd = FX(((mtc >> 2) & 3) + 1), trp = FX((mtc & 3) + 1), tras = FX(((mtc & 0x70) >> 4) + 1);
    } else {
        trcd = FX((mtc & 7) + 1), trp = FX(((mtc >> 8) & 7) + 1), tras = FX(((mtc >> 12) & 0xF) + 4);
    }
    data = (m->sdram_mode >> 20) & 7;
    tcas = m->rv100 ? tcas_rv100[data] : FX(data);
    sclk_eff = sclk;
    if (m->agp_mode)
        sclk_eff -= fx_mul(FX(m->agp_mode), FX(16) + 2731u);    /* (16.666 MHz a step of AGP's mode) */
    if (m->rv100)
        tmp = FX(m->ddr ? 41 : 33);
    else
        tmp = FX(m->width == 128 ? 57 : 41);
    lat_sclk = fx_div(tmp, sclk_eff);
    if (m->ddr && m->width != 32)
        c = 1, tmp = FX(20);
    else
        c = 3, tmp = FX(40);
    lat_mclk = fx_mul(trcd, FX(2)) + fx_mul(tcas, FX(c)) + fx_mul(tras, FX(4)) + fx_mul(trp, FX(4)) + tmp;
    lat_mclk = fx_div(lat_mclk, mclk) + fx_div(FX(4), sclk_eff);
    /* (the hardware cursor's fetch, at its worst: a full colour cursor) */
    tmp = FX(2 * (cur_size - (m->ddr ? 2u : 1u))) + trcd;
    if (tmp < tras)
        tmp = tras;
    cur_mclk = fx_div(tmp, mclk);
    cur_sclk = fx_div(FX(cur_size), sclk_eff);
    over = fx_div(FX(8), sclk);
    lat_mclk += over + cur_mclk;
    lat_sclk += over + cur_sclk;
    lat = lat_mclk > lat_sclk ? lat_mclk : lat_sclk;
    /* The stop level (the line's 16-byte units, at most the chip's), the drain rate, the critical point. */
    stop = h_display * pixel_bytes / 16;
    if (stop > max_stop)
        stop = max_stop;
    drain = fx_div(pix, FX(16 / pixel_bytes));
    crit_ff = fx_mul(drain, lat) + FX_HALF(0);
    crit = crit_ff >> 12;
    if (crit + 4 > max_stop)
        crit = 0;                               /* (0: high priority always) */
    v = (old & ~((0x7Fu << 8) | 0x7Fu)) | stop << 8 | stop | (1u << 29);
    v &= ~((1u << 28) | (1u << 30) | (1u << 31));
    *grph_buffer_cntl = (v & ~(0x7Fu << 16)) | (crit & 0x7F) << 16;
    return 0;
}

/* ---- on the card: the register window, the PLL's through CLOCK_CNTL_INDEX (08h) and _DATA (0Ch). A host test
   defines RADEON_MODE_IO and its own three first, to watch the writes. */
#ifndef RADEON_MODE_IO
static void wr8(volatile uint8_t *r, uint32_t off, uint8_t v) { r[off] = v; }
static uint32_t rd32(volatile uint8_t *r, uint32_t off) { return *(volatile uint32_t *)(r + off); }
static void wr32(volatile uint8_t *r, uint32_t off, uint32_t v) { *(volatile uint32_t *)(r + off) = v; }
#endif

#define R_CLOCK_CNTL_INDEX 0x0008u
#define R_CLOCK_CNTL_DATA 0x000Cu
#define R_CRTC_GEN_CNTL 0x0050u
#define R_MEM_CNTL 0x0140u
#define R_MEM_TIMING_CNTL 0x0144u
#define R_MEM_SDRAM_MODE_REG 0x0158u
#define R_CRTC_H_TOTAL_DISP 0x0200u
#define R_CRTC_H_SYNC_STRT_WID 0x0204u
#define R_CRTC_V_TOTAL_DISP 0x0208u
#define R_CRTC_V_SYNC_STRT_WID 0x020Cu
#define R_CRTC_OFFSET 0x0224u
#define R_CRTC_PITCH 0x022Cu
#define R_GRPH_BUFFER_CNTL 0x02F0u
#define P_PPLL_CNTL 0x02u
#define P_PPLL_REF_DIV 0x03u
#define P_PPLL_DIV_3 0x07u
#define P_VCLK_ECP_CNTL 0x08u
#define P_HTOTAL_CNTL 0x09u
/* (radeon.h's flags, repeated: this file stands alone) */
#define F_PLL_DELAY 4u
#define F_PLL_DUMMYREADS 8u

/* The chips' errata: the RV200's two reads after the index, the RV100's 5 ms after the data (X.org's
   RADEONPllErrataAfterIndex and -AfterData). */
static void pll_index(volatile uint8_t *r, unsigned flags, uint8_t i)
{
    wr8(r, R_CLOCK_CNTL_INDEX, i);
    if (flags & F_PLL_DUMMYREADS) {
        (void)rd32(r, R_CLOCK_CNTL_DATA);
        (void)rd32(r, R_CRTC_GEN_CNTL);
    }
}

static uint32_t pll_rd(volatile uint8_t *r, unsigned flags, uint8_t i, void (*delay_us)(uint32_t))
{
    uint32_t v;
    pll_index(r, flags, (uint8_t)(i & 0x3F));
    v = rd32(r, R_CLOCK_CNTL_DATA);
    if ((flags & F_PLL_DELAY) && delay_us)
        delay_us(5000);
    return v;
}

static void pll_wr(volatile uint8_t *r, unsigned flags, uint8_t i, uint32_t v, void (*delay_us)(uint32_t))
{
    pll_index(r, flags, (uint8_t)((i & 0x3F) | 0x80));  /* (PLL_WR_EN) */
    wr32(r, R_CLOCK_CNTL_DATA, v);
    if ((flags & F_PLL_DELAY) && delay_us)
        delay_us(5000);
}

/* (OUTPLLP: the bits of v where mask is clear, the rest kept) */
static void pll_mask(volatile uint8_t *r, unsigned flags, uint8_t i, uint32_t v, uint32_t keep,
                     void (*delay_us)(uint32_t))
{
    pll_wr(r, flags, i, (pll_rd(r, flags, i, delay_us) & keep) | (v & ~keep), delay_us);
}

void radeon_pll_write(volatile uint8_t *mmio, unsigned flags, uint8_t index, uint32_t v, void (*delay_us)(uint32_t us))
{
    pll_wr(mmio, flags, index, v, delay_us);
}

uint32_t radeon_pll_read(volatile uint8_t *mmio, unsigned flags, uint8_t index, void (*delay_us)(uint32_t us))
{
    return pll_rd(mmio, flags, index, delay_us);
}

int radeon_fp_write(volatile uint8_t *mmio, const struct radeon_crtc_set *s, uint32_t tmds_split_10khz)
{
    uint32_t gen = rd32(mmio, 0x284), hs, vs;
    if (!(gen & (1u | 4u)))
        return 0;
    /* (the stretch registers: the loop-stretch and auto-ratio bits kept, the vertical's reserved ones; the size
       through, unscaled) */
    hs = (rd32(mmio, 0x28C) & 0xF0000000u) | (uint32_t)(s->h_display / 8u - 1u) << 16;
    vs = (rd32(mmio, 0x290) & (0x71000000u | 0x80000000u)) | (uint32_t)(s->v_display - 1u) << 12;
    wr32(mmio, 0x28C, hs);
    wr32(mmio, 0x290, vs);
    wr32(mmio, 0x27C, 0);
    wr32(mmio, 0x278, 0);
    wr32(mmio, 0x2C4, s->h_sync_strt_wid);
    wr32(mmio, 0x2C8, s->v_sync_strt_wid);
    wr32(mmio, 0x250, s->h_total_disp);
    wr32(mmio, 0x254, s->v_total_disp);
    wr32(mmio, 0x2A8, s->pclk_khz / 10u < tmds_split_10khz ? 0xA1Bu : 0xA3Fu);
    return 1;
}

int radeon_mem_read(volatile uint8_t *mmio, const struct radeon_pll_info *pi, unsigned rv100, unsigned small_fifo,
                    struct radeon_mem *out)
{
    uint32_t mc = rd32(mmio, R_MEM_CNTL);
    memset(out, 0, sizeof *out);
    out->sclk = pi->sclk, out->mclk = pi->mclk;
    out->timing_cntl = rd32(mmio, R_MEM_TIMING_CNTL);
    out->sdram_mode = rd32(mmio, R_MEM_SDRAM_MODE_REG);
    out->ddr = (out->sdram_mode & (1u << 30)) != 0;
    out->rv100 = rv100, out->small_fifo = small_fifo;
    /* (r100_vram_get_type: the RV100's half mode, the others' channels) */
    if (rv100)
        out->width = (mc & (1u << 3)) ? 32u : 64u;
    else
        out->width = (mc & 1u) ? 128u : 64u;
    return 0;
}

int radeon_mode_write(volatile uint8_t *mmio, unsigned flags, const struct radeon_crtc_set *s,
                      const struct radeon_ppll *p, uint32_t grph_buffer_cntl, void (*delay_us)(uint32_t us))
{
    uint32_t gen = rd32(mmio, R_CRTC_GEN_CNTL), i;
    int ok = 0;
    /* CRTC 1: its memory requests off while it is set (DISP_REQ_EN_B), the timing, the start, the pitch; then its
       double scan as asked and the requests on (RADEONRestoreCrtcRegisters). */
    wr32(mmio, R_CRTC_GEN_CNTL, gen | (1u << 26));
    wr32(mmio, R_CRTC_H_TOTAL_DISP, s->h_total_disp);
    wr32(mmio, R_CRTC_H_SYNC_STRT_WID, s->h_sync_strt_wid);
    wr32(mmio, R_CRTC_V_TOTAL_DISP, s->v_total_disp);
    wr32(mmio, R_CRTC_V_SYNC_STRT_WID, s->v_sync_strt_wid);
    wr32(mmio, R_CRTC_OFFSET, 0);
    wr32(mmio, R_CRTC_PITCH, s->pitch);
    wr32(mmio, R_CRTC_GEN_CNTL, (gen & ~((1u << 26) | 1u | 2u)) | (s->dblscan ? 1u : 0));
    /* (no PPLL given: the clock left as it runs. A Mobility's panel: the BIOS keeps the panel's own clock on the
       PPLL in every mode it sets, and the T42's M7 lost its picture at 32 bits once GLOS's dividers replaced the
       BIOS's (the same 65.25 MHz with the VCO at 130.5 MHz, not 261), 2026-12-03) */
    if (!p) {
        wr32(mmio, R_GRPH_BUFFER_CNTL, grph_buffer_cntl);
        return 0;
    }
    /* The PPLL (RADEONRestorePLLRegisters): the CPU's clock for the pixels meanwhile; the PLL reset with atomic
       updates on and its gain for the VCO; PPLL_DIV_3 selected; the dividers; the update written, then waited for;
       HTOTAL_CNTL; out of reset; 50 ms to lock; the PPLL's clock again. */
    {
        uint32_t vco = p->khz * p->post_div / 10u;     /* (the VCO in 10 kHz: X.org's PLL gain by it) */
        uint32_t gain = vco >= 30000u ? 7u : vco >= 18000u ? 4u : 1u;
        pll_mask(mmio, flags, P_VCLK_ECP_CNTL, 0, ~3u, delay_us);
        pll_mask(mmio, flags, P_PPLL_CNTL, 1u | (1u << 16) | (1u << 17) | gain << 11,
                 ~(1u | (1u << 16) | (1u << 17) | (7u << 11)), delay_us);
    }
    wr32(mmio, R_CLOCK_CNTL_INDEX, rd32(mmio, R_CLOCK_CNTL_INDEX) | (3u << 8));
    if (flags & F_PLL_DUMMYREADS) {
        (void)rd32(mmio, R_CLOCK_CNTL_DATA);
        (void)rd32(mmio, R_CRTC_GEN_CNTL);
    }
    pll_mask(mmio, flags, P_PPLL_REF_DIV, p->ref_div, ~0x3FFu, delay_us);
    pll_mask(mmio, flags, P_PPLL_DIV_3, p->fb_div, ~0x7FFu, delay_us);
    pll_mask(mmio, flags, P_PPLL_DIV_3, (uint32_t)p->post_code << 16, ~(7u << 16), delay_us);
    for (i = 0; i < 10000 && (pll_rd(mmio, flags, P_PPLL_REF_DIV, delay_us) & (1u << 15)); i++)
        ;
    pll_mask(mmio, flags, P_PPLL_REF_DIV, 1u << 15, ~(1u << 15), delay_us);
    for (i = 0; i < 10000; i++)
        if (!(pll_rd(mmio, flags, P_PPLL_REF_DIV, delay_us) & (1u << 15))) {
            ok = 1;
            break;
        }
    pll_wr(mmio, flags, P_HTOTAL_CNTL, s->htotal_cntl, delay_us);
    pll_mask(mmio, flags, P_PPLL_CNTL, 0, ~(1u | 2u | (1u << 16) | (1u << 17)), delay_us);
    if (delay_us)
        delay_us(50000);
    pll_mask(mmio, flags, P_VCLK_ECP_CNTL, 3u, ~3u, delay_us);
    wr32(mmio, R_GRPH_BUFFER_CNTL, grph_buffer_cntl);
    return ok ? 0 : -1;
}

/* ---- the Mobility's LVDS panel */

int radeon_bios_lcd(const uint8_t *rom, uint32_t len, struct hal_timing *native)
{
    uint32_t hdr, lcd, w, h, i;
    memset(native, 0, sizeof *native);
    if (len < 0x4A || rom[0] != 0x55 || rom[1] != 0xAA)
        return -1;
    hdr = rd16(rom + 0x48);
    if (hdr + 0x42 > len)
        return -1;
    lcd = rd16(rom + hdr + 0x40);
    if (!lcd || lcd + 64 + 32 > len)
        return -1;
    w = rd16(rom + lcd + 0x19), h = rd16(rom + lcd + 0x1B);
    if (!w || !h)
        return -1;
    for (i = 0; i < 32; i++) {
        uint32_t m = rd16(rom + lcd + 64 + i * 2), hfp, hbl, hs, vfp, vbl, vs;
        if (!m || m + 30 > len)
            break;
        if (rd16(rom + m) != w || rd16(rom + m + 2) != h)
            continue;
        hbl = (rd16(rom + m + 17) - rd16(rom + m + 19)) * 8u;
        hfp = (rd16(rom + m + 21) - rd16(rom + m + 19) - 1u) * 8u;
        if (hfp > w)
            hfp = (10u - 1u) * 8u;                  /* (radeon_combios.c's for a nonsense front porch) */
        hs = rom[m + 23] * 8u;
        vbl = rd16(rom + m + 24) - rd16(rom + m + 26);
        vfp = (rd16(rom + m + 28) & 0x7FFu) - rd16(rom + m + 26);
        vs = (rd16(rom + m + 28) & 0xF800u) >> 11;
        if (hbl < hfp + hs || vbl < vfp + vs || !rd16(rom + m + 9))
            return -1;
        native->pclk_khz = rd16(rom + m + 9) * 10u;
        native->h_active = (uint16_t)w, native->h_front = (uint16_t)hfp, native->h_sync = (uint16_t)hs;
        native->h_back = (uint16_t)(hbl - hfp - hs);
        native->v_active = (uint16_t)h, native->v_front = (uint16_t)vfp, native->v_sync = (uint16_t)vs;
        native->v_back = (uint16_t)(vbl - vfp - vs);
        native->flags = 0;
        return 0;
    }
    return -1;
}

int radeon_lvds_timing(const struct hal_timing *native, unsigned w, unsigned h, struct hal_timing *out)
{
    if (!w || !h || w > native->h_active || h > native->v_active || (w & 7u))
        return -1;
    *out = *native;
    out->h_active = (uint16_t)w, out->v_active = (uint16_t)h;
    return 0;
}

/* (xf86-video-ati's FP_HORZ_STRETCH and FP_VERT_STRETCH fields) */
#define HS_RATIO_MASK   0xFFFFu
#define HS_ENABLE       (1u << 25)
#define HS_BLEND        (1u << 26)
#define HS_LOOP_STRETCH 0x70000000u
#define HS_AUTO_INC     0x80000000u
#define VS_RATIO_MASK   0xFFFu
#define VS_ENABLE       (1u << 25)
#define VS_BLEND        (1u << 26)
#define VS_RESERVED     0x71000000u
#define VS_AUTO_INC     0x80000000u
#define RATIO_MAX       4096u

void radeon_lvds_stretch(const struct hal_timing *native, unsigned w, unsigned h, uint32_t horz_was,
                         uint32_t vert_was, uint32_t *horz, uint32_t *vert)
{
    uint32_t hs = horz_was & (HS_LOOP_STRETCH | HS_AUTO_INC), vs = vert_was & (VS_RESERVED | VS_AUTO_INC);
    uint32_t pw = native->h_active, ph = native->v_active;
    if (w > pw)
        w = pw;
    if (h > ph)
        h = ph;
    if (w == pw)
        hs |= (w / 8u - 1u) << 16;
    else
        hs |= (((w + ((hs & HS_AUTO_INC) ? 1u : 0u)) * RATIO_MAX / pw + 1u) & HS_RATIO_MASK) | HS_BLEND | HS_ENABLE
              | (pw / 8u - 1u) << 16;
    if (h == ph)
        vs |= (h - 1u) << 12;
    else
        vs |= (((h + ((vs & VS_AUTO_INC) ? 1u : 0u)) * RATIO_MAX / ph + 1u) & VS_RATIO_MASK) | VS_ENABLE | VS_BLEND
              | (ph - 1u) << 12;
    *horz = hs, *vert = vs;
}

int radeon_lvds_write(volatile uint8_t *mmio, const struct hal_timing *native, const struct radeon_crtc_set *s)
{
    uint32_t hs, vs;
    if (!(rd32(mmio, 0x2D0) & 1u))              /* (LVDS_GEN_CNTL's LVDS_ON: the panel the BIOS lit) */
        return 0;
    radeon_lvds_stretch(native, s->h_display, s->v_display, rd32(mmio, 0x28C), rd32(mmio, 0x290), &hs, &vs);
    wr32(mmio, 0x28C, hs);
    wr32(mmio, 0x290, vs);
    wr32(mmio, 0x27C, 0);
    wr32(mmio, 0x278, 0);
    wr32(mmio, 0x2C4, s->h_sync_strt_wid);
    wr32(mmio, 0x2C8, s->v_sync_strt_wid);
    wr32(mmio, 0x250, s->h_total_disp);
    wr32(mmio, 0x254, s->v_total_disp);
    return 1;
}
