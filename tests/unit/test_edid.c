/* The EDID parser (hal/src/mode/edid.c; GLOS's docs/v1/display-modes.md, M1) on monitors made up here: a 24-inch
 * 1920x1080 one with an HDMI-like CEA-861 block (its established, standard, CVT 3-byte and VIC modes), 1920x1200
 * and 1680x1050 ones (reduced blanking and CVT detailed timings, EDID 1.3), a 2880x1800 one; the detailed timing
 * writer read back; damage (checksums, header, a broken extension block, a full list). */
#include "unit.h"
#include "mode/edid.h"

#include <stdlib.h>

static void maker(uint8_t *b, const char *m)
{
    unsigned w = (unsigned)(m[0] - '@') << 10 | (unsigned)(m[1] - '@') << 5 | (unsigned)(m[2] - '@');
    b[8] = (uint8_t)(w >> 8), b[9] = (uint8_t)w;
}

static void text_desc(uint8_t *p, uint8_t tag, const char *s)
{
    int i = 0;
    memset(p, 0, 18);
    p[3] = tag;
    for (; s[i] && i < 13; i++)
        p[5 + i] = (uint8_t)s[i];
    if (i < 13)
        p[5 + i++] = 0x0A;
    for (; i < 13; i++)
        p[5 + i] = ' ';
}

static void base(uint8_t *b, uint8_t rev)
{
    static const uint8_t head[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    memset(b, 0, 128);
    memcpy(b, head, 8);
    maker(b, "GLS");
    b[10] = 0x34, b[11] = 0x12;                 /* product 1234h */
    b[12] = 4, b[13] = 3, b[14] = 2, b[15] = 1; /* serial 01020304h */
    b[18] = 1, b[19] = rev;
    b[20] = 0x80;
    b[21] = 53, b[22] = 30;
    for (int i = 0; i < 8; i++)
        b[38 + 2 * i] = 1, b[39 + 2 * i] = 1;  /* (standard timings unused) */
}

static struct hal_timing T(uint32_t khz, int ha, int hf, int hs, int hb, int va, int vf, int vs, int vb, int fl)
{
    struct hal_timing t;
    memset(&t, 0, sizeof t);
    t.pclk_khz = khz;
    t.h_active = (uint16_t)ha, t.h_front = (uint16_t)hf, t.h_sync = (uint16_t)hs, t.h_back = (uint16_t)hb;
    t.v_active = (uint16_t)va, t.v_front = (uint16_t)vf, t.v_sync = (uint16_t)vs, t.v_back = (uint16_t)vb;
    t.flags = (uint8_t)fl;
    return t;
}

static const struct edid_mode *find(const struct edid_info *e, int w, int h, unsigned hz, int interlace)
{
    for (unsigned i = 0; i < e->nmodes; i++) {
        const struct edid_mode *m = &e->modes[i];
        if (m->w == w && m->h == h && (m->mhz + 500) / 1000 == hz && !!(m->flags & EDID_M_INTERLACE) == interlace)
            return m;
    }
    return NULL;
}

static int count(const struct edid_info *e, int w, int h)
{
    int n = 0;
    for (unsigned i = 0; i < e->nmodes; i++)
        n += e->modes[i].w == w && e->modes[i].h == h;
    return n;
}

static const struct hal_timing T1080 = { 148500, 1920, 88, 44, 148, 1080, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS };

/* The 24-inch: 1920x1080 preferred; 640x480, 800x600, 1024x768 established; 1280x1024, 1440x900, 1680x1050 and
   1280x720 standard; 1360x768 by a CVT code; a CEA block with VICs 16 (native), 4, 31, 2, 5 and 720p's detailed
   timing. */
static void monitor_1080(uint8_t *b)
{
    struct hal_timing t720 = T(74250, 1280, 110, 40, 220, 720, 5, 5, 20, HAL_T_HPOS | HAL_T_VPOS);
    uint8_t *c = b + 128;
    base(b, 4);
    b[35] = 0x21, b[36] = 0x08;                 /* 640x480@60, 800x600@60; 1024x768@60 */
    b[38] = 129, b[39] = 0x80;                  /* 1280x1024 (5:4) @60 */
    b[40] = 149, b[41] = 0x00;                  /* 1440x900 (16:10) @60 */
    b[42] = 179, b[43] = 0x00;                  /* 1680x1050 @60 */
    b[44] = 129, b[45] = 0xC0;                  /* 1280x720 (16:9) @60 */
    CHECK_EQ(edid_dtd_write(b + 54, &T1080), 0);
    memset(b + 72, 0, 18);                      /* range limits: 56-76 Hz, 30-83 kHz, 170 MHz */
    b[72 + 3] = 0xFD, b[72 + 5] = 56, b[72 + 6] = 76, b[72 + 7] = 30, b[72 + 8] = 83, b[72 + 9] = 17;
    b[72 + 10] = 0x0A;
    text_desc(b + 90, 0xFC, "GLOS TEST 24");
    memset(b + 108, 0, 18);                     /* CVT 3-byte codes: 1360x768 (16:9, 768 lines) at 60 */
    b[108 + 3] = 0xF8, b[108 + 5] = 1;
    b[108 + 6] = 0x7F, b[108 + 7] = 0x14, b[108 + 8] = 0x28;
    b[126] = 1;
    edid_block_fix(b);
    memset(c, 0, 128);
    c[0] = 2, c[1] = 3, c[2] = 4 + 1 + 5;
    c[4] = 2 << 5 | 5;                          /* a video data block: VIC 16 native, 4, 31, 2, 5 */
    c[5] = 0x90, c[6] = 4, c[7] = 31, c[8] = 2, c[9] = 5;
    CHECK_EQ(edid_dtd_write(c + 10, &t720), 0);
    edid_block_fix(c);
}

static void test_1080(void)
{
    uint8_t b[256];
    struct edid_info *e = malloc(sizeof *e);
    const struct edid_mode *m;
    monitor_1080(b);
    CHECK_EQ(edid_parse(b, sizeof b, e), 0);
    CHECK_STR(e->maker, "GLS");
    CHECK_EQ(e->product, 0x1234);
    CHECK_EQ(e->serial, 0x01020304);
    CHECK_STR(e->name, "GLOS TEST 24");
    CHECK_EQ(e->version, 1);
    CHECK_EQ(e->revision, 4);
    CHECK_EQ(e->digital, 1);
    CHECK_EQ(e->width_cm, 53);
    CHECK(e->has_limits && e->vmin == 56 && e->vmax == 76 && e->hmin == 30 && e->hmax == 83);
    CHECK_EQ(e->max_pclk_khz, 170000);
    CHECK_EQ(e->blocks, 1);
    CHECK_EQ(e->cea_blocks, 1);
    CHECK(e->preferred >= 0);
    m = &e->modes[e->preferred];                /* the native mode: the detailed timing, merged with VIC 16 */
    CHECK(m->w == 1920 && m->h == 1080 && m->mhz == 60000);
    CHECK(m->flags & EDID_M_PREFERRED);
    CHECK(m->flags & EDID_M_NATIVE);
    CHECK(m->flags & EDID_M_TIMED);
    CHECK_EQ(m->source, EDID_SRC_DTD);
    CHECK_EQ(hal_timing_htotal(&m->t), 2200);
    CHECK_EQ(hal_timing_vtotal(&m->t), 1125);
    CHECK_EQ(m->t.flags, HAL_T_HPOS | HAL_T_VPOS);
    CHECK_EQ(hal_timing_hz_line(&m->t), 67500);
    CHECK_EQ(count(e, 1920, 1080), 3);          /* 60 (once), 50 (VIC 31), 1080i (VIC 5) */
    CHECK(find(e, 640, 480, 60, 0) && find(e, 800, 600, 60, 0) && find(e, 1024, 768, 60, 0));
    CHECK(find(e, 1280, 1024, 60, 0) && find(e, 1440, 900, 60, 0) && find(e, 1680, 1050, 60, 0));
    m = find(e, 1280, 720, 60, 0);              /* standard timing, VIC 4 and a CEA detailed timing: one */
    CHECK(m && m->source == EDID_SRC_CEA_DTD && (m->flags & EDID_M_TIMED));
    CHECK_EQ(count(e, 1280, 720), 1);
    m = find(e, 1360, 768, 60, 0);
    CHECK(m && m->source == EDID_SRC_CVT3);
    m = find(e, 1920, 1080, 50, 0);
    CHECK(m && m->source == EDID_SRC_CEA_VIC && m->vic == 31 && (m->flags & EDID_M_TIMED));
    m = find(e, 720, 480, 60, 0);
    CHECK(m && m->vic == 2 && m->mhz == 59940);
    m = find(e, 1920, 1080, 60, 1);
    CHECK(m && m->vic == 5 && m->t.v_active == 540);
    CHECK_EQ(e->dropped, 0);
    free(e);
}

/* 1920x1200 with CVT reduced blanking (154 MHz, 59.95 Hz), EDID 1.3; 1680x1050 by CVT (146.25 MHz); 2880x1800 by
   reduced blanking (337.75 MHz, 59.99 Hz). */
static void test_others(void)
{
    static const struct { struct hal_timing t; int w, h; uint32_t mhz; } mon[3] = {
        { { 154000, 1920, 48, 32, 80, 1200, 3, 6, 26, HAL_T_HPOS }, 1920, 1200, 59950 },
        { { 146250, 1680, 104, 176, 280, 1050, 3, 6, 30, HAL_T_VPOS }, 1680, 1050, 59954 },
        { { 337750, 2880, 48, 32, 80, 1800, 3, 6, 43, HAL_T_HPOS }, 2880, 1800, 59990 } };
    struct edid_info *e = malloc(sizeof *e);
    uint8_t b[128];
    for (int i = 0; i < 3; i++) {
        base(b, 3);
        b[38] = 129, b[39] = 0x00;              /* 1280x800 (16:10 in 1.3) */
        CHECK_EQ(edid_dtd_write(b + 54, &mon[i].t), 0);
        text_desc(b + 72, 0xFF, "SN123");
        edid_block_fix(b);
        CHECK_EQ(edid_parse(b, sizeof b, e), 0);
        CHECK(e->preferred >= 0);
        CHECK_EQ(e->modes[e->preferred].w, mon[i].w);
        CHECK_EQ(e->modes[e->preferred].h, mon[i].h);
        CHECK_EQ(e->modes[e->preferred].mhz, mon[i].mhz);
        CHECK(memcmp(&e->modes[e->preferred].t, &mon[i].t, sizeof mon[i].t) == 0);   /* (written, read back) */
        CHECK(find(e, 1280, 800, 60, 0) != NULL);
        CHECK_STR(e->serial_text, "SN123");
        CHECK_EQ(e->has_limits, 0);
    }
    base(b, 2);                                 /* (EDID 1.2: aspect 00 is 1:1) */
    b[38] = 129, b[39] = 0x00;
    edid_block_fix(b);
    CHECK_EQ(edid_parse(b, sizeof b, e), 0);
    CHECK(find(e, 1280, 1280, 60, 0) != NULL);
    CHECK_EQ(e->preferred, -1);
    free(e);
}

static void test_damage(void)
{
    struct edid_info *e = malloc(sizeof *e);
    uint8_t b[256], t[18];
    struct hal_timing big = T1080;
    monitor_1080(b);
    b[200] ^= 1;                                /* (the extension's checksum wrong: skipped) */
    CHECK_EQ(edid_parse(b, sizeof b, e), 0);
    CHECK_EQ(e->cea_blocks, 0);
    CHECK(find(e, 1920, 1080, 50, 0) == NULL);
    CHECK_EQ(edid_parse(b, 128, e), 0);         /* (the extension not read) */
    b[0] = 1;
    CHECK_EQ(edid_parse(b, sizeof b, e), -1);   /* (no header) */
    monitor_1080(b);
    b[60] ^= 1;
    CHECK_EQ(edid_parse(b, sizeof b, e), -1);   /* (the base block's checksum) */
    CHECK(!edid_block_ok(b));
    edid_block_fix(b);
    CHECK(edid_block_ok(b));
    big.pclk_khz = 700000;
    CHECK_EQ(edid_dtd_write(t, &big), -1);      /* (over 655.35 MHz) */
    big = T1080, big.v_front = 64;
    CHECK_EQ(edid_dtd_write(t, &big), -1);
    monitor_1080(b);                            /* (1.4's range offsets: vmax and hmax 255 more) */
    b[72 + 4] = 0x0A;
    edid_block_fix(b);
    CHECK_EQ(edid_parse(b, sizeof b, e), 0);
    CHECK(e->vmax == 76 + 255 && e->vmin == 56 && e->hmax == 83 + 255 && e->hmin == 30);
    free(e);
}

static void test_vics(void)
{
    struct edid_mode m;
    CHECK_EQ(edid_vic(16, &m), 0);
    CHECK(m.w == 1920 && m.h == 1080 && m.mhz == 60000);
    CHECK_EQ(edid_vic(97, &m), 0);
    CHECK(m.w == 3840 && m.h == 2160 && m.mhz == 60000);
    CHECK_EQ(edid_vic(17, &m), 0);
    CHECK(m.w == 720 && m.h == 576 && m.mhz == 50000);
    CHECK_EQ(edid_vic(200, &m), -1);
}

/* ---- editing (M5) */

static void test_edit_roundtrip(void)
{
    struct edid_edit *ed = malloc(sizeof *ed);
    uint8_t b[256], out[512];
    int why = -1;
    monitor_1080(b);
    CHECK_EQ(edid_edit_load(ed, b, sizeof b), 0);
    CHECK_EQ(ed->ndetailed, 1);
    CHECK(memcmp(&ed->detailed[0], &T1080, sizeof T1080) == 0);
    CHECK_EQ(ed->nstandard, 4);
    CHECK(ed->standard[0].w == 1280 && ed->standard[0].h == 1024 && ed->standard[0].hz == 60);
    CHECK(ed->standard[3].w == 1280 && ed->standard[3].h == 720);
    CHECK(ed->has_limits && ed->vmin == 56 && ed->vmax == 76 && ed->hmin == 30 && ed->hmax == 83);
    CHECK_EQ(ed->max_pclk_mhz, 170);
    CHECK_STR(ed->name, "GLOS TEST 24");
    CHECK_EQ(ed->nother, 1);                    /* (the CVT codes) */
    CHECK_EQ(ed->next, 1);
    CHECK_EQ(ed->ext[0].tag, 2);
    CHECK_EQ(ed->ext[0].nvics, 5);
    CHECK_EQ(ed->ext[0].vics[0], 0x90);
    CHECK_EQ(ed->ext[0].ndetailed, 1);
    CHECK_EQ(edid_edit_save(ed, out, sizeof out, &why), 256);   /* unchanged: the same bytes */
    CHECK_EQ(why, EDID_ED_OK);
    CHECK(memcmp(out, b, 256) == 0);
    CHECK_EQ(edid_edit_save(ed, out, 200, &why), -1);
    CHECK_EQ(why, EDID_ED_E_SPACE);
    b[200] ^= 1;                                /* (a broken CEA block: kept as its bytes, checksum mended) */
    CHECK_EQ(edid_edit_load(ed, b, sizeof b), 0);
    CHECK_EQ(ed->ext[0].tag, 0xFF);
    CHECK_EQ(edid_edit_save(ed, out, sizeof out, &why), 256);
    CHECK(memcmp(out + 128, b + 128, 127) == 0 && edid_block_ok(out + 128));
    b[0] = 1;
    CHECK_EQ(edid_edit_load(ed, b, sizeof b), -1);
    free(ed);
}

static void test_edit_add_remove(void)
{
    struct edid_edit *ed = malloc(sizeof *ed);
    struct edid_info *e = malloc(sizeof *e);
    struct hal_timing q = T(241500, 2560, 48, 32, 80, 1440, 3, 5, 33, HAL_T_HPOS);
    uint8_t b[256], out[512];
    int why, n, i;
    monitor_1080(b);
    CHECK_EQ(edid_edit_load(ed, b, sizeof b), 0);
    CHECK_EQ(edid_edit_add(ed, &q), 0);         /* (the base block full: the CEA block's) */
    CHECK_EQ(ed->ndetailed, 1);
    CHECK_EQ(ed->ext[0].ndetailed, 2);
    n = edid_edit_save(ed, out, sizeof out, &why);
    CHECK_EQ(n, 256);
    CHECK_EQ(edid_parse(out, (unsigned)n, e), 0);
    CHECK(find(e, 2560, 1440, 60, 0) && find(e, 2560, 1440, 60, 0)->source == EDID_SRC_CEA_DTD);
    CHECK(find(e, 1920, 1080, 50, 0) != NULL);  /* (the rest as it was) */
    for (i = 0; i < 5; i++) {                   /* four more fill the CEA block (10 + 6 x 18), then a new one */
        q.v_back = (uint16_t)(34 + i);
        CHECK_EQ(edid_edit_add(ed, &q), 0);
    }
    CHECK_EQ(ed->ext[0].ndetailed, 6);
    CHECK_EQ(ed->next, 2);
    CHECK_EQ(ed->ext[1].ndetailed, 1);
    n = edid_edit_save(ed, out, sizeof out, &why);
    CHECK_EQ(n, 384);
    CHECK_EQ(out[126], 2);
    CHECK_EQ(edid_parse(out, (unsigned)n, e), 0);
    CHECK_EQ(e->cea_blocks, 2);
    CHECK_EQ(count(e, 2560, 1440), 1);          /* (six timings within half a hertz: the parser lists one) */
    /* Taking out: a standard resolution, a VIC, an established timing, a CVT code, the added timings. */
    CHECK_EQ(edid_edit_remove(ed, 1440, 900, 60000), 1);
    CHECK_EQ(edid_edit_remove(ed, 1920, 1080, 50000), 1);
    CHECK_EQ(edid_edit_remove(ed, 640, 480, 0), 1);     /* (the established 60 Hz one) */
    CHECK_EQ(edid_edit_remove(ed, 1360, 768, 0), 1);
    CHECK_EQ(edid_edit_remove(ed, 2560, 1440, 0), 6);
    n = edid_edit_save(ed, out, sizeof out, &why);
    CHECK_EQ(edid_parse(out, (unsigned)n, e), 0);
    CHECK(!find(e, 1440, 900, 60, 0) && !find(e, 1920, 1080, 50, 0) && !find(e, 640, 480, 60, 0));
    CHECK(!find(e, 1360, 768, 60, 0) && !count(e, 2560, 1440));
    CHECK(find(e, 1920, 1080, 60, 0) && find(e, 1280, 720, 60, 0) && find(e, 800, 600, 60, 0));
    free(ed);
    free(e);
}

static void test_edit_rules(void)
{
    struct edid_edit *ed = malloc(sizeof *ed);
    struct edid_info *e = malloc(sizeof *e);
    struct edid_std s;
    uint8_t c[2], out[512], b[256];
    int why, n;
    s.w = 1920, s.h = 1080, s.hz = 60;
    CHECK_EQ(edid_std_code(&s, c), 0);
    CHECK(c[0] == 209 && c[1] == 0xC0);
    s.w = 1280, s.h = 1024, s.hz = 75;
    CHECK_EQ(edid_std_code(&s, c), 0);
    CHECK(c[0] == 129 && c[1] == (0x80 | 15));
    s.w = 1366, s.h = 768;
    CHECK_EQ(edid_std_code(&s, c), -1);         /* (not a multiple of 8) */
    s.w = 1280, s.h = 1000;
    CHECK_EQ(edid_std_code(&s, c), -1);         /* (no such shape) */
    s.w = 1280, s.h = 720, s.hz = 50;
    CHECK_EQ(edid_std_code(&s, c), -1);         /* (under 60 Hz) */
    /* A monitor that says nothing: made from nothing. */
    edid_edit_new(ed, "GLS", 0x1080, 1);
    n = edid_edit_save(ed, out, sizeof out, &why);
    CHECK_EQ(n, 128);
    CHECK_EQ(edid_parse(out, 128, e), 0);
    CHECK_EQ(e->nmodes, 0);
    CHECK_EQ(edid_edit_add(ed, &T1080), 0);
    ed->has_limits = 1, ed->vmin = 50, ed->vmax = 300, ed->hmin = 30, ed->hmax = 140, ed->max_pclk_mhz = 165;
    strcpy(ed->name, "GLOS MADE");
    ed->standard[ed->nstandard].w = 1600, ed->standard[ed->nstandard].h = 900, ed->standard[ed->nstandard++].hz = 60;
    n = edid_edit_save(ed, out, sizeof out, &why);
    CHECK_EQ(n, 128);
    CHECK_EQ(edid_parse(out, 128, e), 0);
    CHECK_STR(e->maker, "GLS");
    CHECK_EQ(e->product, 0x1080);
    CHECK_STR(e->name, "GLOS MADE");
    CHECK(e->preferred >= 0 && e->modes[e->preferred].w == 1920 && e->modes[e->preferred].h == 1080);
    CHECK(e->has_limits && e->vmax == 300 && e->vmin == 50 && e->hmax == 140 && e->max_pclk_khz == 170000);
    CHECK(find(e, 1600, 900, 60, 0) != NULL);
    CHECK_EQ(out[54 + 18 * 3 + 3], 0x10);       /* (the fourth slot a dummy) */
    ed->vmax = 520;
    CHECK_EQ(edid_edit_save(ed, out, sizeof out, &why), -1);
    CHECK_EQ(why, EDID_ED_E_LIMITS);
    ed->vmax = 300, ed->base[19] = 3;           /* (1.3: no offsets) */
    CHECK_EQ(edid_edit_save(ed, out, sizeof out, &why), -1);
    CHECK_EQ(why, EDID_ED_E_LIMITS);
    ed->vmax = 75;
    strcpy(ed->serial_text, "S1");
    CHECK_EQ(edid_edit_add(ed, &T1080), 0);     /* (the base block full: a new CEA-861 block's) */
    CHECK_EQ(ed->ndetailed, 1);
    CHECK_EQ(ed->next, 1);
    CHECK_EQ(edid_edit_save(ed, out, sizeof out, &why), 256);
    CHECK(edid_parse(out, 256, e) == 0 && e->cea_blocks == 1);
    ed->detailed[ed->ndetailed++] = T1080;      /* (five: too many) */
    CHECK_EQ(edid_edit_save(ed, out, sizeof out, &why), -1);
    CHECK_EQ(why, EDID_ED_E_BASE_ROOM);
    CHECK(strlen(edid_edit_why(why)) > 10);
    ed->serial_text[0] = 0, ed->detailed[1].pclk_khz = 700000;
    CHECK_EQ(edid_edit_save(ed, out, sizeof out, &why), -1);
    CHECK_EQ(why, EDID_ED_E_TIMING);
    /* Empty (all-zero) slots, as some EDIDs leave them: free for timings, written back as dummies. */
    base(b, 3);
    CHECK_EQ(edid_dtd_write(b + 54, &T1080), 0);
    text_desc(b + 72, 0xFF, "SN123");
    edid_block_fix(b);
    CHECK_EQ(edid_edit_load(ed, b, 128), 0);
    CHECK_EQ(ed->nother, 0);
    CHECK_STR(ed->serial_text, "SN123");
    CHECK_EQ(edid_edit_add(ed, &T1080), 0);
    CHECK_EQ(edid_edit_add(ed, &T1080), 0);
    CHECK_EQ(ed->ndetailed, 3);
    CHECK_EQ(ed->next, 0);
    free(ed);
    free(e);
}

int unit_main(void)
{
    test_1080();
    test_others();
    test_damage();
    test_vics();
    test_edit_roundtrip();
    test_edit_add_remove();
    test_edit_rules();
    return 0;
}
