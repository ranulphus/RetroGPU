/* The timing formulas (hal/src/mode/timing.c; GLOS's docs/v1/display-modes.md, M2): CVT, CVT-RB and CVT-RB2
 * against VESA's published modes (X.Org's cvt tool gives the same: "cvt 1920 1080 60" is 173.00 MHz, 2576x1120)
 * and against DMT's table where DMT took CVT's timings; GTF against the values GLOS's own GTF was tested with
 * (XFree86's gtf); DMT's table read; the refresh and line rates worked out from each; limits refused. */
#include "unit.h"
#include "mode/timing.h"

static int same(const struct hal_timing *a, const struct hal_timing *b)
{
    return a->pclk_khz == b->pclk_khz && a->h_active == b->h_active && a->h_front == b->h_front
        && a->h_sync == b->h_sync && a->h_back == b->h_back && a->v_active == b->v_active && a->v_front == b->v_front
        && a->v_sync == b->v_sync && a->v_back == b->v_back && a->flags == b->flags;
}

static void cvt_is(unsigned w, unsigned h, unsigned hz, int kind, uint32_t khz, unsigned hf, unsigned hs, unsigned hb,
                   unsigned vf, unsigned vs, unsigned vb)
{
    struct hal_timing t;
    CHECK_EQ(hal_timing_cvt(w, h, hz, kind, &t), 0);
    CHECK_EQ(t.pclk_khz, khz);
    CHECK_EQ(t.h_front, hf);
    CHECK_EQ(t.h_sync, hs);
    CHECK_EQ(t.h_back, hb);
    CHECK_EQ(t.v_front, vf);
    CHECK_EQ(t.v_sync, vs);
    CHECK_EQ(t.v_back, vb);
}

static void test_cvt(void)
{
    struct hal_timing t;
    /* cvt 1920 1080 60: 173.00 1920 2048 2248 2576 1080 1083 1088 1120 -hsync +vsync */
    cvt_is(1920, 1080, 60, HAL_CVT, 173000, 128, 200, 328, 3, 5, 32);
    CHECK_EQ(hal_timing_cvt(1920, 1080, 60, HAL_CVT, &t), 0);
    CHECK_EQ(t.flags, HAL_T_VPOS);
    /* cvt -r 1920 1080 60: 138.50 1920 1968 2000 2080 1080 1083 1088 1111 +hsync -vsync */
    cvt_is(1920, 1080, 60, HAL_CVT_RB, 138500, 48, 32, 80, 3, 5, 23);
    CHECK_EQ(hal_timing_cvt(1920, 1080, 60, HAL_CVT_RB, &t), 0);
    CHECK_EQ(t.flags, HAL_T_HPOS);
    /* cvt 1024 768 60: 63.50 1024 1072 1176 1328 768 771 775 798 -hsync +vsync */
    cvt_is(1024, 768, 60, HAL_CVT, 63500, 48, 104, 152, 3, 4, 23);
    /* cvt 640 480 60: 23.75 640 656 720 800 480 483 487 500 (the sync's end mid-blank, 8% of 800) */
    cvt_is(640, 480, 60, HAL_CVT, 23750, 16, 64, 80, 3, 4, 13);
    /* 1366x768 is 1360 in cells of 8 (16:9: a 5-line sync) */
    CHECK_EQ(hal_timing_cvt(1366, 768, 60, HAL_CVT, &t), 0);
    CHECK_EQ(t.h_active, 1360);
    CHECK_EQ(t.v_sync, 5);
    /* RB2: the 80-pixel blank, an 8-line sync, the back porch 6, a 1 kHz clock */
    CHECK_EQ(hal_timing_cvt(1920, 1080, 60, HAL_CVT_RB2, &t), 0);
    CHECK(t.h_front == 8 && t.h_sync == 32 && t.h_back == 40 && t.v_sync == 8 && t.v_back == 6);
    CHECK_EQ(hal_timing_htotal(&t), 2000);
    CHECK(t.v_front >= 1);
    CHECK(hal_timing_mhz(&t) > 59950 && hal_timing_mhz(&t) < 60050);
    /* (refused) */
    CHECK_EQ(hal_timing_cvt(100, 100, 60, HAL_CVT, &t), -1);
    CHECK_EQ(hal_timing_cvt(1920, 1080, 500, HAL_CVT, &t), -1);
    /* (slow and narrow: the duty cycle's floor, no overflow) */
    CHECK_EQ(hal_timing_cvt(320, 200, 24, HAL_CVT, &t), 0);
    CHECK(t.pclk_khz > 0 && hal_timing_htotal(&t) >= 320 + 64);
}

/* DMT's widescreen and newer modes are CVT's: the table and the formula agree. */
static void test_dmt_is_cvt(void)
{
    static const struct { uint16_t w, h; uint8_t rb; } m[] = {
        { 1280, 768, 0 }, { 1280, 768, 1 }, { 1280, 800, 0 }, { 1280, 800, 1 }, { 1400, 1050, 0 }, { 1400, 1050, 1 },
        { 1440, 900, 0 }, { 1440, 900, 1 }, { 1680, 1050, 0 }, { 1680, 1050, 1 }, { 1920, 1200, 0 }, { 1920, 1200, 1 },
        { 2560, 1600, 1 } };
    for (unsigned i = 0; i < sizeof m / sizeof m[0]; i++) {
        struct hal_timing a, b;
        CHECK_EQ(hal_timing_dmt(m[i].w, m[i].h, 60, m[i].rb, &a), 0);
        CHECK_EQ(hal_timing_cvt(m[i].w, m[i].h, 60, m[i].rb ? HAL_CVT_RB : HAL_CVT, &b), 0);
        if (!same(&a, &b))
            fprintf(stderr, "  DMT vs CVT %ux%u rb=%u: %u kHz %u/%u/%u %u/%u/%u vs %u kHz %u/%u/%u %u/%u/%u\n", m[i].w,
                    m[i].h, m[i].rb, a.pclk_khz, a.h_front, a.h_sync, a.h_back, a.v_front, a.v_sync, a.v_back,
                    b.pclk_khz, b.h_front, b.h_sync, b.h_back, b.v_front, b.v_sync, b.v_back);
        CHECK(same(&a, &b));
    }
}

static void test_dmt(void)
{
    struct hal_timing t;
    CHECK_EQ(hal_timing_dmt(640, 480, 60, 0, &t), 0);
    CHECK(hal_timing_htotal(&t) == 800 && hal_timing_vtotal(&t) == 525 && t.flags == 0);
    CHECK_EQ(hal_timing_mhz(&t), 59940);
    CHECK_EQ(hal_timing_dmt(1024, 768, 60, 0, &t), 0);
    CHECK(hal_timing_htotal(&t) == 1344 && hal_timing_vtotal(&t) == 806);
    CHECK_EQ(hal_timing_mhz(&t), 60004);
    CHECK_EQ(hal_timing_dmt(1280, 1024, 60, 0, &t), 0);
    CHECK_EQ(hal_timing_mhz(&t), 60020);
    CHECK_EQ(hal_timing_hz_line(&t), 63981);
    CHECK_EQ(hal_timing_dmt(1920, 1080, 60, 0, &t), 0);
    CHECK_EQ(hal_timing_mhz(&t), 60000);
    CHECK_EQ(hal_timing_dmt(1366, 768, 60, 0, &t), 0);
    CHECK(t.h_active == 1366 && hal_timing_htotal(&t) == 1792 && hal_timing_mhz(&t) == 59790);
    CHECK_EQ(hal_timing_dmt(1366, 768, 75, 0, &t), -1);
    CHECK_EQ(hal_timing_dmt(1920, 1080, 60, 1, &t), -1);
}

/* GLOS's GTF's cases (XFree86's gtf): 640x480 at 60 is 800x497 at 23.856 MHz, and so on. */
static void gtf_is(unsigned w, unsigned h, unsigned hz, uint32_t pclk_hz, unsigned hss, unsigned hse, unsigned ht,
                   unsigned vss, unsigned vse, unsigned vt)
{
    struct hal_timing t;
    CHECK_EQ(hal_timing_gtf(w, h, hz, &t), 0);
    CHECK_EQ(t.pclk_khz, (pclk_hz + 500) / 1000);
    CHECK_EQ(t.h_active + t.h_front, hss);
    CHECK_EQ(t.h_active + t.h_front + t.h_sync, hse);
    CHECK_EQ(hal_timing_htotal(&t), ht);
    CHECK_EQ(t.v_active + t.v_front, vss);
    CHECK_EQ(t.v_active + t.v_front + t.v_sync, vse);
    CHECK_EQ(hal_timing_vtotal(&t), vt);
    CHECK_EQ(t.flags, HAL_T_VPOS);
}

static void test_gtf(void)
{
    struct hal_timing t;
    gtf_is(640, 480, 60, 23856000, 656, 720, 800, 481, 484, 497);
    gtf_is(800, 600, 60, 38215680, 832, 912, 1024, 601, 604, 622);
    gtf_is(1024, 768, 75, 81804000, 1080, 1192, 1360, 769, 772, 802);
    gtf_is(1024, 768, 85, 94386720, 1088, 1200, 1376, 769, 772, 807);
    CHECK_EQ(hal_timing_gtf(1024, 768, 300, &t), -1);
}

static void test_native(void)
{
    static const struct hal_timing n = { 148500, 1920, 88, 44, 148, 1080, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS };
    struct hal_timing t;
    CHECK_EQ(hal_timing_native(1600, 900, 0, &n, &t), 0);      /* (native's 60 Hz: 1880 x 945 x 60) */
    CHECK(t.h_active == 1600 && t.h_front == 88 && t.h_sync == 44 && t.h_back == 148);
    CHECK(t.v_active == 900 && t.v_front == 4 && t.v_sync == 5 && t.v_back == 36);
    CHECK_EQ(t.flags, HAL_T_HPOS | HAL_T_VPOS);
    CHECK_EQ(t.pclk_khz, 106596);
    CHECK_EQ(hal_timing_mhz(&t), 60000);
    CHECK_EQ(hal_timing_native(1920, 1080, 75, &n, &t), 0);
    CHECK_EQ(t.pclk_khz, 185625);
    CHECK_EQ(hal_timing_native(4096, 1080, 60, &n, &t), -1);
    CHECK_EQ(hal_timing_native(3840, 2160, 120, &n, &t), -1);   /* (over 655.35 MHz) */
}

int unit_main(void)
{
    CHECK_EQ(hal_div64(5000000000ull, 7), 714285714);
    CHECK_EQ(hal_div64(1, 0), 0);
    test_cvt();
    test_dmt_is_cvt();
    test_dmt();
    test_gtf();
    test_native();
    return 0;
}
