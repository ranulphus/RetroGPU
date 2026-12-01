/* A monitor's EDID, parsed (mode/edid.h; GLOS's docs/v1/display-modes.md, M1). From VESA E-EDID 1.4's layout
 * (and 1.3's, which it extends) and CEA-861's extension block; no C library beyond memset and memcpy, as GLOS's
 * kernel links it. */
#include <string.h>

#include "mode/edid.h"

int edid_block_ok(const uint8_t *block)
{
    unsigned i, sum = 0;
    for (i = 0; i < EDID_BLOCK; i++)
        sum += block[i];
    return (sum & 0xFF) == 0;
}

void edid_block_fix(uint8_t *block)
{
    unsigned i, sum = 0;
    for (i = 0; i < EDID_BLOCK - 1; i++)
        sum += block[i];
    block[EDID_BLOCK - 1] = (uint8_t)(0x100 - (sum & 0xFF));
}

/* ---- the tables */

/* Established timings I and II: byte 35 bit 7 first, then byte 36, then byte 37 bit 7. */
static const struct { uint16_t w, h; uint8_t hz, interlace; } est12[17] = {
    { 720, 400, 70, 0 }, { 720, 400, 88, 0 }, { 640, 480, 60, 0 }, { 640, 480, 67, 0 },
    { 640, 480, 72, 0 }, { 640, 480, 75, 0 }, { 800, 600, 56, 0 }, { 800, 600, 60, 0 },
    { 800, 600, 72, 0 }, { 800, 600, 75, 0 }, { 832, 624, 75, 0 }, { 1024, 768, 87, 1 },
    { 1024, 768, 60, 0 }, { 1024, 768, 70, 0 }, { 1024, 768, 75, 0 }, { 1280, 1024, 75, 0 },
    { 1152, 870, 75, 0 } };

/* Established timings III (descriptor F7h): byte 6 bit 7 first, 44 of them. */
static const struct { uint16_t w, h; uint8_t hz, rb; } est3[44] = {
    { 640, 350, 85, 0 }, { 640, 400, 85, 0 }, { 720, 400, 85, 0 }, { 640, 480, 85, 0 },
    { 848, 480, 60, 0 }, { 800, 600, 85, 0 }, { 1024, 768, 85, 0 }, { 1152, 864, 75, 0 },
    { 1280, 768, 60, 1 }, { 1280, 768, 60, 0 }, { 1280, 768, 75, 0 }, { 1280, 768, 85, 0 },
    { 1280, 960, 60, 0 }, { 1280, 960, 85, 0 }, { 1280, 1024, 60, 0 }, { 1280, 1024, 85, 0 },
    { 1360, 768, 60, 0 }, { 1440, 900, 60, 1 }, { 1440, 900, 60, 0 }, { 1440, 900, 75, 0 },
    { 1440, 900, 85, 0 }, { 1400, 1050, 60, 1 }, { 1400, 1050, 60, 0 }, { 1400, 1050, 75, 0 },
    { 1400, 1050, 85, 0 }, { 1680, 1050, 60, 1 }, { 1680, 1050, 60, 0 }, { 1680, 1050, 75, 0 },
    { 1680, 1050, 85, 0 }, { 1600, 1200, 60, 0 }, { 1600, 1200, 65, 0 }, { 1600, 1200, 70, 0 },
    { 1600, 1200, 75, 0 }, { 1600, 1200, 85, 0 }, { 1792, 1344, 60, 0 }, { 1792, 1344, 75, 0 },
    { 1856, 1392, 60, 0 }, { 1856, 1392, 75, 0 }, { 1920, 1200, 60, 1 }, { 1920, 1200, 60, 0 },
    { 1920, 1200, 75, 0 }, { 1920, 1200, 85, 0 }, { 1920, 1440, 60, 0 }, { 1920, 1440, 75, 0 } };

/* CEA-861's VICs GLOS knows the timings of (the formats a PC's card can send a TV): the 60 Hz member of a
   59.94/60 pair. */
static const struct {
    uint8_t vic;
    uint16_t w, h;
    uint32_t pclk_khz;
    uint16_t hf, hs, hb, vf, vs, vb;            /* (an interlaced one's: a field's) */
    uint8_t flags;
} vics[] = {
    { 1, 640, 480, 25175, 16, 96, 48, 10, 2, 33, 0 },
    { 2, 720, 480, 27000, 16, 62, 60, 9, 6, 30, 0 },
    { 3, 720, 480, 27000, 16, 62, 60, 9, 6, 30, 0 },
    { 4, 1280, 720, 74250, 110, 40, 220, 5, 5, 20, HAL_T_HPOS | HAL_T_VPOS },
    { 5, 1920, 540, 74250, 88, 44, 148, 2, 5, 15, HAL_T_HPOS | HAL_T_VPOS | HAL_T_INTERLACE },
    { 16, 1920, 1080, 148500, 88, 44, 148, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS },
    { 17, 720, 576, 27000, 12, 64, 68, 5, 5, 39, 0 },
    { 18, 720, 576, 27000, 12, 64, 68, 5, 5, 39, 0 },
    { 19, 1280, 720, 74250, 440, 40, 220, 5, 5, 20, HAL_T_HPOS | HAL_T_VPOS },
    { 20, 1920, 540, 74250, 528, 44, 148, 2, 5, 15, HAL_T_HPOS | HAL_T_VPOS | HAL_T_INTERLACE },
    { 31, 1920, 1080, 148500, 528, 44, 148, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS },
    { 32, 1920, 1080, 74250, 638, 44, 148, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS },
    { 33, 1920, 1080, 74250, 528, 44, 148, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS },
    { 34, 1920, 1080, 74250, 88, 44, 148, 4, 5, 36, HAL_T_HPOS | HAL_T_VPOS },
    { 93, 3840, 2160, 297000, 1276, 88, 296, 8, 10, 72, HAL_T_HPOS | HAL_T_VPOS },
    { 94, 3840, 2160, 297000, 1056, 88, 296, 8, 10, 72, HAL_T_HPOS | HAL_T_VPOS },
    { 95, 3840, 2160, 297000, 176, 88, 296, 8, 10, 72, HAL_T_HPOS | HAL_T_VPOS },
    { 96, 3840, 2160, 594000, 1056, 88, 296, 8, 10, 72, HAL_T_HPOS | HAL_T_VPOS },
    { 97, 3840, 2160, 594000, 176, 88, 296, 8, 10, 72, HAL_T_HPOS | HAL_T_VPOS } };

int edid_vic(unsigned vic, struct edid_mode *out)
{
    unsigned i;
    for (i = 0; i < sizeof vics / sizeof vics[0]; i++)
        if (vics[i].vic == vic) {
            memset(out, 0, sizeof *out);
            out->t.pclk_khz = vics[i].pclk_khz;
            out->t.h_active = vics[i].w, out->t.h_front = vics[i].hf, out->t.h_sync = vics[i].hs;
            out->t.h_back = vics[i].hb;
            out->t.v_active = vics[i].h, out->t.v_front = vics[i].vf, out->t.v_sync = vics[i].vs;
            out->t.v_back = vics[i].vb;
            out->t.flags = vics[i].flags;
            out->w = vics[i].w;
            out->h = (uint16_t)((vics[i].flags & HAL_T_INTERLACE) ? vics[i].h * 2 : vics[i].h);
            out->mhz = hal_timing_mhz(&out->t);
            out->source = EDID_SRC_CEA_VIC;
            out->vic = (uint16_t)vic;
            out->flags = EDID_M_TIMED | ((vics[i].flags & HAL_T_INTERLACE) ? EDID_M_INTERLACE : 0);
            return 0;
        }
    return -1;
}

/* ---- the list */

static int rank(const struct edid_mode *m)      /* (the same mode listed twice: the most exact kept) */
{
    if (m->source == EDID_SRC_DTD || m->source == EDID_SRC_CEA_DTD)
        return 3;
    return (m->flags & EDID_M_TIMED) ? 2 : 1;
}

static void add(struct edid_info *e, const struct edid_mode *m)
{
    unsigned i;
    if (!m->w || !m->h)
        return;
    for (i = 0; i < e->nmodes; i++) {
        struct edid_mode *o = &e->modes[i];
        int32_t d = (int32_t)(o->mhz - m->mhz);
        if (o->w == m->w && o->h == m->h && ((o->flags ^ m->flags) & EDID_M_INTERLACE) == 0 && d > -500 && d < 500
            && ((o->flags ^ m->flags) & EDID_M_RB) == 0) {
            uint8_t keep = (uint8_t)((o->flags | m->flags) & (EDID_M_PREFERRED | EDID_M_NATIVE));
            if (rank(m) > rank(o))
                *o = *m;
            o->flags |= keep;
            return;
        }
    }
    if (e->nmodes >= EDID_MODES_MAX) {
        e->dropped++;
        return;
    }
    e->modes[e->nmodes++] = *m;
}

static void add_size(struct edid_info *e, unsigned w, unsigned h, unsigned hz, uint8_t source, uint8_t flags)
{
    struct edid_mode m;
    memset(&m, 0, sizeof m);
    m.w = (uint16_t)w, m.h = (uint16_t)h, m.mhz = hz * 1000u, m.source = source, m.flags = flags;
    add(e, &m);
}

/* A detailed timing descriptor (18 bytes): 0, or -1 if it is none or makes no sense. */
static int dtd(const uint8_t *p, uint8_t source, struct edid_mode *m)
{
    unsigned pclk = p[0] | (unsigned)p[1] << 8;
    unsigned ha = p[2] | (unsigned)(p[4] & 0xF0) << 4, hbl = p[3] | (unsigned)(p[4] & 0x0F) << 8;
    unsigned va = p[5] | (unsigned)(p[7] & 0xF0) << 4, vbl = p[6] | (unsigned)(p[7] & 0x0F) << 8;
    unsigned hf = p[8] | (unsigned)(p[11] & 0xC0) << 2, hs = p[9] | (unsigned)(p[11] & 0x30) << 4;
    unsigned vf = (p[10] >> 4) | (unsigned)(p[11] & 0x0C) << 2, vs = (p[10] & 0x0F) | (unsigned)(p[11] & 0x03) << 4;
    unsigned sync = (p[17] >> 3) & 3;
    if (!pclk || !ha || !va || hbl < hf + hs || vbl < vf + vs)
        return -1;
    memset(m, 0, sizeof *m);
    m->t.pclk_khz = pclk * 10u;
    m->t.h_active = (uint16_t)ha, m->t.h_front = (uint16_t)hf, m->t.h_sync = (uint16_t)hs;
    m->t.h_back = (uint16_t)(hbl - hf - hs);
    m->t.v_active = (uint16_t)va, m->t.v_front = (uint16_t)vf, m->t.v_sync = (uint16_t)vs;
    m->t.v_back = (uint16_t)(vbl - vf - vs);
    if (sync == 3)                              /* (digital separate: each sync's own polarity bit) */
        m->t.flags |= (uint8_t)(((p[17] & 2) ? HAL_T_HPOS : 0) | ((p[17] & 4) ? HAL_T_VPOS : 0));
    else if (sync == 2 && (p[17] & 2))          /* (digital composite: the sync's polarity) */
        m->t.flags |= HAL_T_HPOS | HAL_T_VPOS;
    if (p[17] & 0x80)
        m->t.flags |= HAL_T_INTERLACE;
    m->w = (uint16_t)ha;
    m->h = (uint16_t)((p[17] & 0x80) ? va * 2 : va);
    m->mhz = hal_timing_mhz(&m->t);
    m->source = source;
    m->flags = EDID_M_TIMED | ((p[17] & 0x80) ? EDID_M_INTERLACE : 0);
    return 0;
}

static void text(const uint8_t *p, char *out)  /* a descriptor's 13 characters, to the line end, blanks gone */
{
    int i, n = 0;
    for (i = 0; i < 13 && p[i] != 0x0A; i++)
        out[n++] = p[i] >= 0x20 && p[i] < 0x7F ? (char)p[i] : '?';
    while (n && out[n - 1] == ' ')
        n--;
    out[n] = 0;
}

static void std_timing(struct edid_info *e, uint8_t a, uint8_t b)
{
    unsigned w, h;
    if (a == 0 || (a == 1 && b == 1))
        return;                                 /* (unused) */
    w = (a + 31u) * 8u;
    switch (b >> 6) {
    case 0: h = e->version == 1 && e->revision < 3 ? w : w * 10 / 16; break;
    case 1: h = w * 3 / 4; break;
    case 2: h = w * 4 / 5; break;
    default: h = w * 9 / 16; break;
    }
    add_size(e, w, h, (b & 0x3Fu) + 60u, EDID_SRC_STD, 0);
}

static void cvt3(struct edid_info *e, const uint8_t *c)
{
    static const uint8_t num[4] = { 4, 16, 16, 15 }, den[4] = { 3, 9, 10, 9 };
    static const uint8_t hz[5] = { 60, 85, 75, 60, 50 };       /* bits 0 (reduced blanking) to 4 */
    unsigned lines, a, w, i;
    if (!c[0] && !c[1] && !c[2])
        return;
    lines = ((((unsigned)(c[1] & 0xF0) << 4) | c[0]) + 1) * 2;
    a = (c[1] >> 2) & 3;
    w = 8 * ((lines * num[a] / den[a]) / 8);
    for (i = 0; i < 5; i++)
        if (c[2] & (1u << i))
            add_size(e, w, lines, hz[i], EDID_SRC_CVT3, i == 0 ? EDID_M_RB : 0);
}

static void descriptor(struct edid_info *e, const uint8_t *p, int first)
{
    unsigned i, off;
    if (p[0] || p[1]) {                         /* (a detailed timing: the first slot's is the preferred one) */
        struct edid_mode m;
        if (dtd(p, EDID_SRC_DTD, &m) == 0) {
            if (first)
                m.flags |= EDID_M_PREFERRED;
            add(e, &m);
        }
        return;
    }
    switch (p[3]) {
    case 0xFF: text(p + 5, e->serial_text); break;
    case 0xFC: text(p + 5, e->name); break;
    case 0xFD:                                  /* range limits (1.4: offsets of 255 in byte 4) */
        off = e->revision >= 4 ? p[4] : 0;
        e->has_limits = 1;
        e->vmin = (uint16_t)(p[5] + ((off & 3) == 3 ? 255 : 0));
        e->vmax = (uint16_t)(p[6] + ((off & 2) ? 255 : 0));
        e->hmin = (uint16_t)(p[7] + ((off & 0xC) == 0xC ? 255 : 0));
        e->hmax = (uint16_t)(p[8] + ((off & 8) ? 255 : 0));
        e->max_pclk_khz = p[9] * 10000u;
        break;
    case 0xFA:                                  /* six more standard timings */
        for (i = 0; i < 6; i++)
            std_timing(e, p[5 + 2 * i], p[6 + 2 * i]);
        break;
    case 0xF8:                                  /* CVT 3-byte codes */
        for (i = 0; i < 4; i++)
            cvt3(e, p + 6 + 3 * i);
        break;
    case 0xF7:                                  /* established timings III */
        for (i = 0; i < 44; i++)
            if (p[6 + i / 8] & (0x80u >> (i % 8)))
                add_size(e, est3[i].w, est3[i].h, est3[i].hz, EDID_SRC_EST3, est3[i].rb ? EDID_M_RB : 0);
        break;
    }
}

static void cea(struct edid_info *e, const uint8_t *b)
{
    unsigned d = b[2], i, j;
    struct edid_mode m;
    if (d >= 4 && d <= 127)
        for (i = 4; i < d; i += 1 + (b[i] & 31)) {      /* the data block collection */
            unsigned tag = b[i] >> 5, len = b[i] & 31;
            if (i + len >= d)
                break;                                  /* (a block past the collection's end) */
            if (tag != 2)
                continue;
            for (j = 1; j <= len; j++) {                /* a video data block's short video descriptors */
                unsigned s = b[i + j], vic = s, native = 0;
                if (s >= 129 && s <= 192)
                    vic = s - 128, native = 1;
                if (!vic || vic == 128 || vic >= 254)
                    continue;
                if (edid_vic(vic, &m) == 0) {
                    if (native)
                        m.flags |= EDID_M_NATIVE;
                    add(e, &m);
                }
            }
        }
    for (i = d; d >= 4 && i + 18 <= 127; i += 18)       /* its detailed timings */
        if (dtd(b + i, EDID_SRC_CEA_DTD, &m) == 0)
            add(e, &m);
        else if (!b[i] && !b[i + 1])
            break;
}

int edid_parse(const uint8_t *data, unsigned len, struct edid_info *out)
{
    static const uint8_t head[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    unsigned i, w;
    memset(out, 0, sizeof *out);
    out->preferred = -1;
    if (len < EDID_BLOCK || memcmp(data, head, 8) != 0 || !edid_block_ok(data))
        return -1;
    w = (unsigned)data[8] << 8 | data[9];
    out->maker[0] = (char)('@' + ((w >> 10) & 31));
    out->maker[1] = (char)('@' + ((w >> 5) & 31));
    out->maker[2] = (char)('@' + (w & 31));
    out->product = (uint16_t)(data[10] | data[11] << 8);
    out->serial = data[12] | (uint32_t)data[13] << 8 | (uint32_t)data[14] << 16 | (uint32_t)data[15] << 24;
    out->version = data[18], out->revision = data[19];
    out->digital = (data[20] & 0x80) != 0;
    out->width_cm = data[21], out->height_cm = data[22];
    out->blocks = data[126];
    for (i = 0; i < 4; i++)                     /* (the detailed timings first: the preferred one is the first) */
        descriptor(out, data + 54 + 18 * i, i == 0);
    for (i = 0; i < 17; i++)
        if (data[35 + i / 8] & (0x80u >> (i % 8)))
            add_size(out, est12[i].w, est12[i].h, est12[i].hz, EDID_SRC_EST,
                     est12[i].interlace ? EDID_M_INTERLACE : 0);
    for (i = 0; i < 8; i++)
        std_timing(out, data[38 + 2 * i], data[39 + 2 * i]);
    for (i = 1; i <= out->blocks && (i + 1) * EDID_BLOCK <= len; i++) {
        const uint8_t *b = data + i * EDID_BLOCK;
        if (b[0] == 0x02 && edid_block_ok(b)) {
            out->cea_blocks++;
            cea(out, b);
        }
    }
    for (i = 0; i < out->nmodes; i++)
        if (out->modes[i].flags & EDID_M_PREFERRED) {
            out->preferred = (int16_t)i;
            break;
        }
    return 0;
}

int edid_dtd_write(uint8_t *p, const struct hal_timing *t)
{
    unsigned pclk = (t->pclk_khz + 5) / 10, hbl = (unsigned)t->h_front + t->h_sync + t->h_back;
    unsigned vbl = (unsigned)t->v_front + t->v_sync + t->v_back;
    if (!pclk || pclk > 0xFFFF || !t->h_active || t->h_active > 4095 || hbl > 4095 || !t->v_active
        || t->v_active > 4095 || vbl > 4095 || t->h_front > 1023 || t->h_sync > 1023 || t->v_front > 63
        || t->v_sync > 63)
        return -1;
    memset(p, 0, 18);
    p[0] = (uint8_t)pclk, p[1] = (uint8_t)(pclk >> 8);
    p[2] = (uint8_t)t->h_active, p[3] = (uint8_t)hbl;
    p[4] = (uint8_t)(((t->h_active >> 8) & 0xF) << 4 | ((hbl >> 8) & 0xF));
    p[5] = (uint8_t)t->v_active, p[6] = (uint8_t)vbl;
    p[7] = (uint8_t)(((t->v_active >> 8) & 0xF) << 4 | ((vbl >> 8) & 0xF));
    p[8] = (uint8_t)t->h_front, p[9] = (uint8_t)t->h_sync;
    p[10] = (uint8_t)((t->v_front & 0xF) << 4 | (t->v_sync & 0xF));
    p[11] = (uint8_t)(((t->h_front >> 8) & 3) << 6 | ((t->h_sync >> 8) & 3) << 4 | ((t->v_front >> 4) & 3) << 2
                      | ((t->v_sync >> 4) & 3));
    p[17] = (uint8_t)(0x18 | ((t->flags & HAL_T_VPOS) ? 4 : 0) | ((t->flags & HAL_T_HPOS) ? 2 : 0)
                      | ((t->flags & HAL_T_INTERLACE) ? 0x80 : 0));   /* (digital separate syncs) */
    return 0;
}

