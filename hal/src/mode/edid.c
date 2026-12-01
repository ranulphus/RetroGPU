/* A monitor's EDID, parsed (mode/edid.h; GLOS's docs/v1/display-modes.md, M1), and edited (M5). From VESA
 * E-EDID 1.4's layout (and 1.3's, which it extends) and CEA-861's extension block; no C library beyond memset,
 * memcpy, memcmp and memmove, as GLOS's kernel links it. */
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

int edid_dtd_read(const uint8_t *p, struct hal_timing *t)
{
    struct edid_mode m;
    if ((!p[0] && !p[1]) || dtd(p, EDID_SRC_DTD, &m) != 0)
        return -1;
    *t = m.t;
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


/* ---- editing (display modes M5: mode/edid.h's edid_edit, as CRU edits an EDID) */

static const char *const why_text[] = {
    "ok",
    "the base block has room for four descriptors (detailed resolutions, the range limits, the name, the serial "
    "number and others together)",
    "an extension block has no room left (its data blocks and detailed resolutions share 123 bytes)",
    "a timing a detailed resolution can't hold (pixel clock to 655.35 MHz, active and blanking to 4095, front "
    "porch and sync to 1023 pixels and 63 lines)",
    "a standard resolution must be 256-2288 wide in steps of 8, 16:10, 4:3, 5:4 or 16:9, at 60-123 Hz",
    "range limits over 255 need EDID 1.4 (and stop at 510)",
    "no room for the bytes"
};

const char *edid_edit_why(int why)
{
    return why >= 0 && why < (int)(sizeof why_text / sizeof why_text[0]) ? why_text[why] : "?";
}

static void std_decode(uint8_t version, uint8_t revision, uint8_t a, uint8_t b, struct edid_std *s)
{
    unsigned w = (a + 31u) * 8u, h;
    switch (b >> 6) {
    case 0: h = version == 1 && revision < 3 ? w : w * 10 / 16; break;
    case 1: h = w * 3 / 4; break;
    case 2: h = w * 4 / 5; break;
    default: h = w * 9 / 16; break;
    }
    s->w = (uint16_t)w, s->h = (uint16_t)h, s->hz = (uint8_t)((b & 0x3Fu) + 60u);
}

int edid_std_code(const struct edid_std *s, uint8_t out[2])
{
    static const uint8_t num[4] = { 10, 3, 4, 9 }, den[4] = { 16, 4, 5, 16 };  /* (h = w x num / den) */
    unsigned a;
    if (s->w < 256 || s->w > 2288 || s->w % 8 || s->hz < 60 || s->hz > 123)
        return -1;
    for (a = 0; a < 4; a++)
        if ((unsigned)s->w * num[a] / den[a] == s->h)
            break;
    if (a == 4)
        return -1;
    out[0] = (uint8_t)(s->w / 8 - 31);
    out[1] = (uint8_t)(a << 6 | (s->hz - 60u));
    return 0;
}

static void ed_text(const uint8_t *p, char *out)        /* (a descriptor's text, as the parser reads it) */
{
    text(p + 5, out);
}

static void put_text(uint8_t *p, uint8_t tag, const char *s)
{
    unsigned i = 0;
    memset(p, 0, 18);
    p[3] = tag;
    for (; s[i] && i < 13; i++)
        p[5 + i] = (uint8_t)s[i];
    if (i < 13)
        p[5 + i++] = 0x0A;
    for (; i < 13; i++)
        p[5 + i] = ' ';
}

static void cea_load(struct edid_ext *x)
{
    const uint8_t *b = x->raw;
    unsigned d = b[2], i, j;
    x->revision = b[1];
    x->flags = (uint8_t)(b[3] & 0xF0), x->native = (uint8_t)(b[3] & 0x0F);
    if (d >= 4 && d <= 127)
        for (i = 4; i < d; i += 1 + (b[i] & 31)) {
            unsigned len = b[i] & 31;
            if (i + len >= d)
                break;
            if (b[i] >> 5 == 2) {
                for (j = 1; j <= len && x->nvics < EDID_ED_VICS; j++)
                    x->vics[x->nvics++] = b[i + j];
            } else if (x->other_len + 1 + len <= sizeof x->other) {
                memcpy(x->other + x->other_len, b + i, 1 + len);
                x->other_len = (uint8_t)(x->other_len + 1 + len);
            }
        }
    for (i = d; d >= 4 && i + 18 <= 127 && x->ndetailed < EDID_ED_EXT_DETAILED; i += 18)
        if (edid_dtd_read(b + i, &x->detailed[x->ndetailed]) == 0)
            x->ndetailed++;
        else if (!b[i] && !b[i + 1])
            break;
}

int edid_edit_load(struct edid_edit *ed, const uint8_t *data, unsigned len)
{
    static const uint8_t head[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    unsigned i, norder = 0;
    memset(ed, 0, sizeof *ed);
    if (len < EDID_BLOCK || memcmp(data, head, 8) != 0 || !edid_block_ok(data))
        return -1;
    memcpy(ed->base, data, EDID_BLOCK);
    memcpy(ed->established, data + 35, 3);
    for (i = 0; i < 8; i++) {
        uint8_t a = data[38 + 2 * i], b = data[39 + 2 * i];
        if (a == 0 || (a == 1 && b == 1))
            continue;
        std_decode(data[18], data[19], a, b, &ed->standard[ed->nstandard++]);
    }
    for (i = 0; i < 4; i++) {
        const uint8_t *p = data + 54 + 18 * i;
        if (p[0] || p[1]) {
            if (edid_dtd_read(p, &ed->detailed[ed->ndetailed]) == 0)
                ed->ndetailed++;
            continue;                           /* (a timing that makes no sense: dropped) */
        }
        switch (p[3]) {
        case 0xFC: ed_text(p, ed->name); ed->order[norder++] = 2; break;
        case 0xFF: ed_text(p, ed->serial_text); ed->order[norder++] = 3; break;
        case 0xFD: {
            unsigned off = data[19] >= 4 ? p[4] : 0;
            ed->has_limits = 1;
            ed->vmin = (uint16_t)(p[5] + ((off & 3) == 3 ? 255 : 0));
            ed->vmax = (uint16_t)(p[6] + ((off & 2) ? 255 : 0));
            ed->hmin = (uint16_t)(p[7] + ((off & 0xC) == 0xC ? 255 : 0));
            ed->hmax = (uint16_t)(p[8] + ((off & 8) ? 255 : 0));
            ed->max_pclk_mhz = (uint16_t)(p[9] * 10u);
            memcpy(ed->limits_tail, p + 10, 8);
            ed->order[norder++] = 1;
            break;
        }
        case 0x10:                              /* (a dummy: written again as padding) */
            break;
        case 0x00:                              /* (all 18 bytes zero, as some EDIDs leave a slot: empty) */
            if (!p[2] && !p[4] && !p[5] && !memcmp(p + 5, p + 6, 12))
                break;
            /* fall through */
        default:
            memcpy(ed->other[ed->nother], p, 18);
            ed->order[norder++] = (uint8_t)(4 + ed->nother++);
            break;
        }
    }
    ed->next = data[126] < EDID_ED_EXT ? data[126] : EDID_ED_EXT;
    for (i = 0; i < ed->next; i++) {
        struct edid_ext *x = &ed->ext[i];
        if ((i + 2) * EDID_BLOCK > len) {
            ed->next = (uint8_t)i;              /* (fewer read than the base block says) */
            break;
        }
        memcpy(x->raw, data + (i + 1) * EDID_BLOCK, EDID_BLOCK);
        x->tag = x->raw[0];
        if (x->tag == 0x02 && edid_block_ok(x->raw))
            cea_load(x);
        else if (x->tag == 0x02)
            x->tag = 0xFF;                      /* (a broken CEA block: kept as bytes, not edited) */
    }
    return 0;
}

void edid_edit_new(struct edid_edit *ed, const char *maker, uint16_t product, int digital)
{
    static const uint8_t head[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
    unsigned w = (unsigned)(maker[0] - '@') << 10 | (unsigned)(maker[1] - '@') << 5 | (unsigned)(maker[2] - '@');
    memset(ed, 0, sizeof *ed);
    memcpy(ed->base, head, 8);
    ed->base[8] = (uint8_t)(w >> 8), ed->base[9] = (uint8_t)w;
    ed->base[10] = (uint8_t)product, ed->base[11] = (uint8_t)(product >> 8);
    ed->base[16] = 1, ed->base[17] = 36;        /* (week 1 of 2026) */
    ed->base[18] = 1, ed->base[19] = 4;
    ed->base[20] = digital ? 0x80 : 0x08;       /* (digital, its depth not given; analogue, separate syncs) */
    ed->base[24] = 0x02;                        /* (the preferred timing is the native one) */
}

static int limits_write(const struct edid_edit *ed, uint8_t *p)
{
    static const uint8_t tail14[8] = { 0x01, 0x0A, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20 };
    static const uint8_t tail13[8] = { 0x00, 0x0A, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20 };
    unsigned off = 0, vmin = ed->vmin, vmax = ed->vmax, hmin = ed->hmin, hmax = ed->hmax, i, blank = 1;
    int v14 = ed->base[18] == 1 && ed->base[19] >= 4;
    if (vmax > 510 || hmax > 510 || ((vmax > 255 || hmax > 255) && !v14))
        return -1;
    if (vmax > 255)
        off |= 2, vmax -= 255;
    if (vmin > 255) {
        if (!(off & 2))
            return -1;
        off |= 1, vmin -= 255;
    }
    if (hmax > 255)
        off |= 8, hmax -= 255;
    if (hmin > 255) {
        if (!(off & 8))
            return -1;
        off |= 4, hmin -= 255;
    }
    memset(p, 0, 18);
    p[3] = 0xFD, p[4] = (uint8_t)off;
    p[5] = (uint8_t)vmin, p[6] = (uint8_t)vmax, p[7] = (uint8_t)hmin, p[8] = (uint8_t)hmax;
    p[9] = (uint8_t)((ed->max_pclk_mhz + 9u) / 10u);
    for (i = 0; i < 8; i++)
        blank &= ed->limits_tail[i] == 0;
    memcpy(p + 10, blank ? (v14 ? tail14 : tail13) : ed->limits_tail, 8);
    return 0;
}

static int cea_save(const struct edid_ext *x, uint8_t *b)
{
    unsigned n = 4, i;
    memset(b, 0, EDID_BLOCK);
    b[0] = 0x02, b[1] = x->revision ? x->revision : 3;
    if (x->nvics) {
        b[n++] = (uint8_t)(0x40 | x->nvics);
        memcpy(b + n, x->vics, x->nvics);
        n += x->nvics;
    }
    if (n + x->other_len > 127)
        return -1;
    memcpy(b + n, x->other, x->other_len);
    n += x->other_len;
    if (n + 18u * x->ndetailed > 127)
        return -1;
    b[2] = (uint8_t)n;
    b[3] = (uint8_t)(x->flags | (x->native < x->ndetailed ? x->native : x->ndetailed));
    for (i = 0; i < x->ndetailed; i++)
        if (edid_dtd_write(b + n + 18 * i, &x->detailed[i]) != 0)
            return -2;
    edid_block_fix(b);
    return 0;
}

int edid_edit_save(const struct edid_edit *ed, uint8_t *out, unsigned room, int *why)
{
    unsigned i, k, slot = 0, used = ed->ndetailed + ed->has_limits + (ed->name[0] != 0) + (ed->serial_text[0] != 0)
                                    + ed->nother;
    uint8_t done[8] = { 0 }, *b = out;
    int r;
    *why = EDID_ED_E_SPACE;
    if (room < (1u + ed->next) * EDID_BLOCK)
        return -1;
    *why = EDID_ED_E_BASE_ROOM;
    if (used > 4)
        return -1;
    memcpy(b, ed->base, EDID_BLOCK);
    memcpy(b + 35, ed->established, 3);
    for (i = 0; i < 8; i++) {
        b[38 + 2 * i] = 1, b[39 + 2 * i] = 1;
        if (i < ed->nstandard && edid_std_code(&ed->standard[i], b + 38 + 2 * i) != 0) {
            *why = EDID_ED_E_STANDARD;
            return -1;
        }
    }
    for (i = 0; i < ed->ndetailed; i++)
        if (edid_dtd_write(b + 54 + 18 * slot++, &ed->detailed[i]) != 0) {
            *why = EDID_ED_E_TIMING;
            return -1;
        }
    /* The display descriptors in the order read, then any new ones (the limits, the name, the serial number). */
    for (k = 0; k < EDID_ED_DETAILED + 3; k++) {
        unsigned what = k < EDID_ED_DETAILED ? ed->order[k] : k - EDID_ED_DETAILED + 1;
        uint8_t *p = b + 54 + 18 * slot;
        if (!what || done[what < 8 ? what : 0] || what >= 4u + ed->nother)
            continue;
        if (what == 1 && ed->has_limits) {
            if (limits_write(ed, p) != 0) {
                *why = EDID_ED_E_LIMITS;
                return -1;
            }
        } else if (what == 2 && ed->name[0]) {
            put_text(p, 0xFC, ed->name);
        } else if (what == 3 && ed->serial_text[0]) {
            put_text(p, 0xFF, ed->serial_text);
        } else if (what >= 4) {
            memcpy(p, ed->other[what - 4], 18);
        } else {
            continue;
        }
        done[what] = 1;
        slot++;
    }
    for (i = 0; i < ed->nother; i++)            /* (others an edit added past the order's end) */
        if (!done[4 + i]) {
            memcpy(b + 54 + 18 * slot++, ed->other[i], 18);
            done[4 + i] = 1;
        }
    for (; slot < 4; slot++) {                  /* the rest: dummy descriptors */
        memset(b + 54 + 18 * slot, 0, 18);
        b[54 + 18 * slot + 3] = 0x10;
    }
    b[126] = ed->next;
    edid_block_fix(b);
    for (i = 0; i < ed->next; i++) {
        const struct edid_ext *x = &ed->ext[i];
        uint8_t *e = out + (i + 1) * EDID_BLOCK;
        if (x->tag != 0x02) {
            memcpy(e, x->raw, EDID_BLOCK);
            edid_block_fix(e);
            continue;
        }
        if ((r = cea_save(x, e)) != 0) {
            *why = r == -2 ? EDID_ED_E_TIMING : EDID_ED_E_EXT_ROOM;
            return -1;
        }
    }
    *why = EDID_ED_OK;
    return (int)((1u + ed->next) * EDID_BLOCK);
}

static int cea_room(const struct edid_ext *x)   /* (1 if one more detailed timing fits) */
{
    unsigned n = 4 + (x->nvics ? 1u + x->nvics : 0u) + x->other_len;
    return x->tag == 0x02 && x->ndetailed < EDID_ED_EXT_DETAILED && n + 18u * (x->ndetailed + 1u) <= 127;
}

int edid_edit_add(struct edid_edit *ed, const struct hal_timing *t)
{
    uint8_t tmp[18];
    unsigned used = ed->ndetailed + ed->has_limits + (ed->name[0] != 0) + (ed->serial_text[0] != 0) + ed->nother, i;
    if (edid_dtd_write(tmp, t) != 0)
        return -1;
    if (used < 4 && ed->ndetailed < EDID_ED_DETAILED) {
        ed->detailed[ed->ndetailed++] = *t;
        return 0;
    }
    for (i = 0; i < ed->next; i++)
        if (cea_room(&ed->ext[i])) {
            ed->ext[i].detailed[ed->ext[i].ndetailed++] = *t;
            return 0;
        }
    if (ed->next >= EDID_ED_EXT)
        return -1;
    memset(&ed->ext[ed->next], 0, sizeof ed->ext[0]);
    ed->ext[ed->next].tag = 0x02;
    ed->ext[ed->next].revision = 3;
    ed->ext[ed->next].detailed[0] = *t;
    ed->ext[ed->next].ndetailed = 1;
    ed->next++;
    return 0;
}

static int same_mode(const struct hal_timing *t, unsigned w, unsigned h, uint32_t mhz)
{
    unsigned th = (t->flags & HAL_T_INTERLACE) ? t->v_active * 2u : t->v_active;
    int32_t d = (int32_t)(hal_timing_mhz(t) - mhz);
    return t->h_active == w && th == h && (!mhz || (d > -500 && d < 500));
}

static int same_size(unsigned a, unsigned b, unsigned hz, unsigned w, unsigned h, uint32_t mhz)
{
    int32_t d = (int32_t)(hz * 1000u - mhz);
    return a == w && b == h && (!mhz || (d > -500 && d < 500));
}

int edid_edit_remove(struct edid_edit *ed, unsigned w, unsigned h, uint32_t mhz)
{
    unsigned i, j, k;
    int n = 0;
    for (i = 0; i < ed->ndetailed;)
        if (same_mode(&ed->detailed[i], w, h, mhz)) {
            memmove(&ed->detailed[i], &ed->detailed[i + 1], (ed->ndetailed - i - 1) * sizeof ed->detailed[0]);
            ed->ndetailed--, n++;
        } else {
            i++;
        }
    for (i = 0; i < ed->nstandard;)
        if (same_size(ed->standard[i].w, ed->standard[i].h, ed->standard[i].hz, w, h, mhz)) {
            memmove(&ed->standard[i], &ed->standard[i + 1], (ed->nstandard - i - 1) * sizeof ed->standard[0]);
            ed->nstandard--, n++;
        } else {
            i++;
        }
    for (i = 0; i < 17; i++)
        if ((ed->established[i / 8] & (0x80u >> (i % 8)))
            && same_size(est12[i].w, est12[i].h, est12[i].hz, w, h, mhz)) {
            ed->established[i / 8] &= (uint8_t)~(0x80u >> (i % 8));
            n++;
        }
    for (k = 0; k < ed->nother; k++) {          /* established III, CVT codes, more standard timings */
        uint8_t *p = ed->other[k];
        if (p[3] == 0xF7) {
            for (i = 0; i < 44; i++)
                if ((p[6 + i / 8] & (0x80u >> (i % 8))) && same_size(est3[i].w, est3[i].h, est3[i].hz, w, h, mhz)) {
                    p[6 + i / 8] &= (uint8_t)~(0x80u >> (i % 8));
                    n++;
                }
        } else if (p[3] == 0xFA) {
            for (i = 0; i < 6; i++) {
                struct edid_std s;
                uint8_t a = p[5 + 2 * i], b = p[6 + 2 * i];
                if (a == 0 || (a == 1 && b == 1))
                    continue;
                std_decode(ed->base[18], ed->base[19], a, b, &s);
                if (same_size(s.w, s.h, s.hz, w, h, mhz))
                    p[5 + 2 * i] = 1, p[6 + 2 * i] = 1, n++;
            }
        } else if (p[3] == 0xF8) {
            static const uint8_t num[4] = { 4, 16, 16, 15 }, den[4] = { 3, 9, 10, 9 };
            static const uint8_t hz[5] = { 60, 85, 75, 60, 50 };
            for (i = 0; i < 4; i++) {
                uint8_t *c = p + 6 + 3 * i;
                unsigned lines = ((((unsigned)(c[1] & 0xF0) << 4) | c[0]) + 1) * 2;
                unsigned cw = 8 * ((lines * num[(c[1] >> 2) & 3] / den[(c[1] >> 2) & 3]) / 8);
                if (!c[0] && !c[1] && !c[2])
                    continue;
                for (j = 0; j < 5; j++)
                    if ((c[2] & (1u << j)) && same_size(cw, lines, hz[j], w, h, mhz)) {
                        c[2] &= (uint8_t)~(1u << j);
                        n++;
                    }
                if (!(c[2] & 0x1F))
                    c[0] = c[1] = c[2] = 0;
            }
        }
    }
    for (k = 0; k < ed->next; k++) {
        struct edid_ext *x = &ed->ext[k];
        if (x->tag != 0x02)
            continue;
        for (i = 0; i < x->ndetailed;)
            if (same_mode(&x->detailed[i], w, h, mhz)) {
                memmove(&x->detailed[i], &x->detailed[i + 1], (x->ndetailed - i - 1) * sizeof x->detailed[0]);
                x->ndetailed--, n++;
            } else {
                i++;
            }
        for (i = 0; i < x->nvics;) {
            struct edid_mode m;
            unsigned s = x->vics[i], vic = s >= 129 && s <= 192 ? s - 128 : s;
            if (edid_vic(vic, &m) == 0 && same_mode(&m.t, w, h, mhz)) {
                memmove(&x->vics[i], &x->vics[i + 1], x->nvics - i - 1u);
                x->nvics--, n++;
            } else {
                i++;
            }
        }
    }
    return n;
}
