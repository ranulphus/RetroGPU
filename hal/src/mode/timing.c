/* A mode's timing by VESA's formulas and tables (mode/timing.h; GLOS's docs/v1/display-modes.md, M2): CVT 1.2
 * (standard, reduced blanking v1 and v2), GTF 1.1, DMT's table. Integers only, a 64-bit product divided by a
 * 32-bit number here (GLOS's kernel links no libgcc and has no FPU state of its own). */
#include <string.h>

#include "mode/timing.h"

uint32_t hal_div64(uint64_t n, uint32_t d)
{
    uint64_t q = 0, r = 0;
    int i;
    if (!d)
        return 0;
    for (i = 63; i >= 0; i--) {
        r = r << 1 | ((n >> i) & 1);
        if (r >= d) {
            r -= d;
            q |= 1ull << i;
        }
    }
    return q > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)q;
}

static void set(struct hal_timing *t, uint32_t khz, unsigned w, unsigned hf, unsigned hs, unsigned hb, unsigned h,
                unsigned vf, unsigned vs, unsigned vb, uint8_t flags)
{
    memset(t, 0, sizeof *t);
    t->pclk_khz = khz;
    t->h_active = (uint16_t)w, t->h_front = (uint16_t)hf, t->h_sync = (uint16_t)hs, t->h_back = (uint16_t)hb;
    t->v_active = (uint16_t)h, t->v_front = (uint16_t)vf, t->v_sync = (uint16_t)vs, t->v_back = (uint16_t)vb;
    t->flags = flags;
}

/* CVT's vertical sync by the aspect ratio the size has (the width in cells of 8, as CVT works it out): 4:3 4 lines,
   16:9 5, 16:10 6, 5:4 and 15:9 7, any other 10. */
static unsigned cvt_vsync(unsigned w, unsigned h)
{
    static const uint8_t num[5] = { 4, 16, 16, 5, 15 }, den[5] = { 3, 9, 10, 4, 9 }, lines[5] = { 4, 5, 6, 7, 7 };
    unsigned i;
    for (i = 0; i < 5; i++)
        if ((h * num[i] / den[i]) / 8 * 8 == w)
            return lines[i];
    return 10;
}

int hal_timing_cvt(unsigned w, unsigned h, unsigned hz, int kind, struct hal_timing *t)
{
    uint32_t frame_ns, hp_ps, vs, total_v, total_px, khz;
    if (w < 320 || w > 8192 || h < 200 || h > 8192 || hz < 24 || hz > 240)
        return -1;
    w = w / 8 * 8;
    vs = kind == HAL_CVT_RB2 ? 8 : cvt_vsync(w, h);
    frame_ns = 1000000000u / hz;
    if (kind == HAL_CVT) {                      /* (CRT blanking: 550 us of sync and back porch, a 3-line front) */
        uint32_t vsbp, duty, blank, hsync;
        if (frame_ns <= 550000u)
            return -1;
        hp_ps = hal_div64((uint64_t)(frame_ns - 550000u) * 1000u, h + 3);
        if (!hp_ps)
            return -1;
        vsbp = 550000000u / hp_ps + 1;
        if (vsbp < vs + 6)
            vsbp = vs + 6;
        total_v = h + vsbp + 3;
        /* The ideal duty cycle C' - M' x the line's period: 30% - 300 x the period in us / 1000, in millionths of a
           percent 30,000,000 - 3 x the period in ps / 10; 20% at least (a line of 33.3 us or more is at that floor). */
        duty = hp_ps >= 33333333u ? 20000000u : 30000000u - hp_ps / 10u * 3u;
        if (duty < 20000000u)
            duty = 20000000u;
        blank = hal_div64((uint64_t)w * duty, 100000000u - duty) / 16 * 16;
        total_px = w + blank;
        khz = hal_div64((uint64_t)total_px * 1000000000u, hp_ps) / 250 * 250;
        hsync = total_px / 100 * 8;             /* (8% of the line, in cells: floor) */
        set(t, khz, w, blank - hsync - blank / 2, hsync, blank / 2, h, 3, vs, vsbp - vs, HAL_T_VPOS);
        return 0;
    }
    if (frame_ns <= 460000u)                    /* (reduced blanking: 460 us of vertical blank at least) */
        return -1;
    hp_ps = hal_div64((uint64_t)(frame_ns - 460000u) * 1000u, h);
    if (!hp_ps)
        return -1;
    total_v = 460000000u / hp_ps + 1;           /* (the vertical blank, in lines) */
    if (kind == HAL_CVT_RB) {
        if (total_v < 3 + vs + 6)
            total_v = 3 + vs + 6;
        total_px = w + 160;
        khz = hal_div64((uint64_t)hz * (h + total_v) * total_px, 1000u) / 250 * 250;
        set(t, khz, w, 48, 32, 80, h, 3, vs, total_v - 3 - vs, HAL_T_HPOS);
        return 0;
    }
    if (total_v < 1 + 8 + 6)                    /* (v2: the back porch 6, the front porch what is left) */
        total_v = 1 + 8 + 6;
    total_px = w + 80;
    khz = hal_div64((uint64_t)hz * (h + total_v) * total_px, 1000u);
    set(t, khz, w, 8, 32, 40, h, total_v - 8 - 6, 8, 6, HAL_T_HPOS);
    return 0;
}

int hal_timing_gtf(unsigned w, unsigned h, unsigned hz, struct hal_timing *t)
{
    uint32_t frame_ns, est_ns, vsync_bp, total_v, duty, blank, total_h, hsync;
    uint64_t pclk;
    if (w < 320 || w > 4096 || h < 200 || h > 4096 || hz < 50 || hz > 200)
        return -1;
    w = (w + 4) / 8 * 8;                        /* (cells of eight) */
    frame_ns = 1000000000u / hz;
    if (frame_ns <= 550000u)
        return -1;
    est_ns = (frame_ns - 550000u) / (h + 1);    /* the line's period, first guess (one line of front porch) */
    if (!est_ns)
        return -1;
    vsync_bp = (550000u + est_ns / 2) / est_ns; /* the sync and the back porch: 550 us at least, in lines */
    total_v = h + vsync_bp + 1;
    duty = 30000u - 300000000u / (hz * total_v);        /* (thousandths of a percent: 30 - 0.3 x the line's us) */
    if ((int32_t)duty <= 0 || duty >= 100000u)
        return -1;
    blank = (w * duty + (100000u - duty) * 8u) / ((100000u - duty) * 16u) * 16u;
    total_h = w + blank;
    hsync = (total_h + 50) / 100 * 8;           /* (8% of the line, in cells) */
    pclk = (uint64_t)total_h * total_v * hz;
    if (pclk > 0xFFFFFFFFull)
        return -1;
    set(t, (uint32_t)(pclk + 500) / 1000u, w, blank / 2 - hsync, hsync, blank - blank / 2, h, 1, 3, vsync_bp - 3,
        HAL_T_VPOS);
    return 0;
}

/* ---- DMT (VESA Display Monitor Timing 1.0 r13): the standard modes' own timings. Its widescreen ones are CVT's
   (the tests check them against hal_timing_cvt); 1366x768's odd width is DMT's own. */
static const struct dmt {
    uint16_t w, h;
    uint8_t hz, rb;
    uint32_t khz;
    uint16_t hf, hs, hb, vf, vs, vb;
    uint8_t flags;
} dmt[] = {
    { 640, 350, 85, 0, 31500, 32, 64, 96, 32, 3, 60, HAL_T_HPOS },
    { 640, 400, 85, 0, 31500, 32, 64, 96, 1, 3, 41, HAL_T_VPOS },
    { 720, 400, 85, 0, 35500, 36, 72, 108, 1, 3, 42, HAL_T_VPOS },
    { 640, 480, 60, 0, 25175, 16, 96, 48, 10, 2, 33, 0 },
    { 640, 480, 72, 0, 31500, 24, 40, 128, 9, 3, 28, 0 },
    { 640, 480, 75, 0, 31500, 16, 64, 120, 1, 3, 16, 0 },
    { 640, 480, 85, 0, 36000, 56, 56, 80, 1, 3, 25, 0 },
    { 800, 600, 56, 0, 36000, 24, 72, 128, 1, 2, 22, HAL_T_HPOS | HAL_T_VPOS },
    { 800, 600, 60, 0, 40000, 40, 128, 88, 1, 4, 23, HAL_T_HPOS | HAL_T_VPOS },
    { 800, 600, 72, 0, 50000, 56, 120, 64, 37, 6, 23, HAL_T_HPOS | HAL_T_VPOS },
    { 800, 600, 75, 0, 49500, 16, 80, 160, 1, 3, 21, HAL_T_HPOS | HAL_T_VPOS },
    { 800, 600, 85, 0, 56250, 32, 64, 152, 1, 3, 27, HAL_T_HPOS | HAL_T_VPOS },
    { 848, 480, 60, 0, 33750, 16, 112, 112, 6, 8, 23, HAL_T_HPOS | HAL_T_VPOS },
    { 1024, 768, 60, 0, 65000, 24, 136, 160, 3, 6, 29, 0 },
    { 1024, 768, 70, 0, 75000, 24, 136, 144, 3, 6, 29, 0 },
    { 1024, 768, 75, 0, 78750, 16, 96, 176, 1, 3, 28, HAL_T_HPOS | HAL_T_VPOS },
    { 1024, 768, 85, 0, 94500, 48, 96, 208, 1, 3, 36, HAL_T_HPOS | HAL_T_VPOS },
    { 1152, 864, 75, 0, 108000, 64, 128, 256, 1, 3, 32, HAL_T_HPOS | HAL_T_VPOS },
    { 1280, 720, 60, 0, 74250, 110, 40, 220, 5, 5, 20, HAL_T_HPOS | HAL_T_VPOS },
    { 1280, 768, 60, 1, 68250, 48, 32, 80, 3, 7, 12, HAL_T_HPOS },
    { 1280, 768, 60, 0, 79500, 64, 128, 192, 3, 7, 20, HAL_T_VPOS },
    { 1280, 800, 60, 1, 71000, 48, 32, 80, 3, 6, 14, HAL_T_HPOS },
    { 1280, 800, 60, 0, 83500, 72, 128, 200, 3, 6, 22, HAL_T_VPOS },
    { 1280, 960, 60, 0, 108000, 96, 112, 312, 1, 3, 36, HAL_T_HPOS | HAL_T_VPOS },
    { 1280, 960, 85, 0, 148500, 64, 160, 224, 1, 3, 47, HAL_T_HPOS | HAL_T_VPOS },
    { 1280, 1024, 60, 0, 108000, 48, 112, 248, 1, 3, 38, HAL_T_HPOS | HAL_T_VPOS },
    { 1280, 1024, 75, 0, 135000, 16, 144, 248, 1, 3, 38, HAL_T_HPOS | HAL_T_VPOS },
    { 1280, 1024, 85, 0, 157500, 64, 160, 224, 1, 3, 44, HAL_T_HPOS | HAL_T_VPOS },
    { 1360, 768, 60, 0, 85500, 64, 112, 256, 3, 6, 18, HAL_T_HPOS | HAL_T_VPOS },
    { 1366, 768, 60, 0, 85500, 70, 143, 213, 3, 3, 24, HAL_T_HPOS | HAL_T_VPOS },
    { 1400, 1050, 60, 1, 101000, 48, 32, 80, 3, 4, 23, HAL_T_HPOS },
    { 1400, 1050, 60, 0, 121750, 88, 144, 232, 3, 4, 32, HAL_T_VPOS },
    { 1440, 900, 60, 1, 88750, 48, 32, 80, 3, 6, 17, HAL_T_HPOS },
    { 1440, 900, 60, 0, 106500, 80, 152, 232, 3, 6, 25, HAL_T_VPOS },
    { 1600, 900, 60, 1, 108000, 24, 80, 96, 1, 3, 96, HAL_T_HPOS | HAL_T_VPOS },
    { 1600, 1200, 60, 0, 162000, 64, 192, 304, 1, 3, 46, HAL_T_HPOS | HAL_T_VPOS },
    { 1600, 1200, 75, 0, 202500, 64, 192, 304, 1, 3, 46, HAL_T_HPOS | HAL_T_VPOS },
    { 1680, 1050, 60, 1, 119000, 48, 32, 80, 3, 6, 21, HAL_T_HPOS },
    { 1680, 1050, 60, 0, 146250, 104, 176, 280, 3, 6, 30, HAL_T_VPOS },
    { 1920, 1080, 60, 0, 148500, 88, 44, 148, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS },
    { 1920, 1200, 60, 1, 154000, 48, 32, 80, 3, 6, 26, HAL_T_HPOS },
    { 1920, 1200, 60, 0, 193250, 136, 200, 336, 3, 6, 36, HAL_T_VPOS },
    { 2560, 1600, 60, 1, 268500, 48, 32, 80, 3, 6, 37, HAL_T_HPOS } };

int hal_timing_dmt(unsigned w, unsigned h, unsigned hz, int rb, struct hal_timing *t)
{
    unsigned i;
    for (i = 0; i < sizeof dmt / sizeof dmt[0]; i++)
        if (dmt[i].w == w && dmt[i].h == h && dmt[i].hz == hz && dmt[i].rb == !!rb) {
            set(t, dmt[i].khz, w, dmt[i].hf, dmt[i].hs, dmt[i].hb, h, dmt[i].vf, dmt[i].vs, dmt[i].vb, dmt[i].flags);
            return 0;
        }
    return -1;
}

int hal_timing_native(unsigned w, unsigned h, unsigned hz, const struct hal_timing *native, struct hal_timing *t)
{
    uint32_t ht, vt, mhz = hz ? hz * 1000u : hal_timing_mhz(native), khz;
    if (!w || !h || !mhz || (native->flags & (HAL_T_INTERLACE | HAL_T_DBLSCAN)))
        return -1;
    *t = *native;
    t->h_active = (uint16_t)w, t->v_active = (uint16_t)h;
    ht = hal_timing_htotal(t), vt = hal_timing_vtotal(t);
    if (w > 4095 || h > 4095 || ht > 8190 || vt > 8190)
        return -1;
    khz = hal_div64((uint64_t)ht * vt * mhz + 500000u, 1000000u);
    if (!khz || khz > 655350)
        return -1;
    t->pclk_khz = khz;
    return 0;
}
