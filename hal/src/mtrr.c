/* Choosing a variable MTRR for a frame buffer: hal/include/mga/mtrr.h. Plain C on the ranges as read, for the DJGPP
 * port, WCSET.COM (16-bit Open Watcom: 64-bit arithmetic only through uint64_t) and the host's unit test. */
#include "mga/mtrr.h"

uint32_t mtrr_fb_span(uint32_t phys, uint32_t bytes)
{
    uint32_t n = 0x10000u;
    if (bytes < 0x10000u || (phys & 0xFFFFu))
        return 0;
    while (n < bytes && n < 0x80000000u)        /* (bytes rounded up to a power of two) */
        n <<= 1;
    while (n > 0x10000u && (phys & (n - 1)))    /* (then down to what phys is aligned to) */
        n >>= 1;
    return n;
}

/* The highest bit set, plus one: 0 for 0. */
static unsigned width_of(uint64_t v)
{
    unsigned w = 0;
    while (v) {
        w++;
        v >>= 1;
    }
    return w;
}

unsigned mtrr_width(const mtrr_state *s)
{
    unsigned i, w = 0;
    for (i = 0; i < s->count && i < MTRR_MAX_VAR; i++)
        if (s->mask[i] & MTRR_MASK_VALID) {
            unsigned k = width_of(s->mask[i] >> 12) + 12;
            if (k > w)
                w = k;
        }
    if (w > 32)                                 /* (a range below 4 GB has its mask's ones from the top: the width) */
        return w;
    return s->phys_bits >= 32 && s->phys_bits <= 52 ? s->phys_bits : 36;
}

/* A range as it is, against the address width: its base and size (a power of two). 0 if its mask has holes. */
static int range_of(uint64_t base, uint64_t mask, unsigned width, uint64_t *b, uint64_t *n)
{
    uint64_t top = (width >= 64 ? ~(uint64_t)0 : (((uint64_t)1 << width) - 1)) & ~(uint64_t)0xFFF;
    uint64_t m = mask & top, low = ~m & top;    /* (the mask's zeros below the width: all at the bottom if one run) */
    if (low & (low + 0x1000u))                  /* (low + one page must be a power of two: zeros only at the bottom) */
        return 0;
    *n = low + 0x1000u;
    *b = base & m;
    return 1;
}

int mtrr_plan_wc(const mtrr_state *s, uint32_t phys, uint32_t bytes, mtrr_plan *p)
{
    unsigned i, width = mtrr_width(s);
    int spare = -1;
    uint32_t span = mtrr_fb_span(phys, bytes);
    uint64_t lo = phys, hi, b, n;
    if (!(s->cap & MTRR_CAP_WC) || !(s->def_type & MTRR_DEF_E) || !s->count)
        return MTRR_E_NOWC;
    if (!span)
        return MTRR_E_RANGE;
    hi = lo + span;
    for (i = 0; i < s->count && i < MTRR_MAX_VAR; i++) {
        if (!(s->mask[i] & MTRR_MASK_VALID)) {
            if (spare < 0)
                spare = (int)i;
            continue;
        }
        if (!range_of(s->base[i], s->mask[i], width, &b, &n))
            return MTRR_E_OVERLAP;              /* (a range this can't read: left alone, and nothing risked) */
        if (b + n <= lo || hi <= b)
            continue;
        if ((s->base[i] & 0xFF) == MTRR_TYPE_WC && b <= lo && hi <= b + n) {
            p->reg = i, p->base = s->base[i], p->mask = s->mask[i];
            p->wc_base = phys, p->wc_bytes = span;
            return MTRR_PLAN_ALREADY;
        }
        return MTRR_E_OVERLAP;
    }
    if (spare < 0)
        return MTRR_E_NOSPARE;
    p->reg = (unsigned)spare;
    p->base = lo | MTRR_TYPE_WC;
    p->mask = ((width >= 64 ? ~(uint64_t)0 : (((uint64_t)1 << width) - 1)) & ~((uint64_t)span - 1)) | MTRR_MASK_VALID;
    p->wc_base = phys, p->wc_bytes = span;
    return MTRR_PLAN_SET;
}

/* (D6-G, the owner's revised D6, 2026-12-07: "is there ever any reason for us not to have write-combining on?")
 * Write-combining by default on every display card's frame buffer, except a card known not to take it. The range is
 * the frame buffer alone: the callers pass its size, never a register BAR (S3's registers at BAR 0 + 16 MB stay
 * out). None known yet: every card driven so far took it where checked (DWC's read-back and conformance, GLOS's
 * automatic list): the G100 to G550; the TNT, TNT2s, NV11, FX 5200, 6200 and 7600 GT; the Rage 128 Pro, Radeon 7000,
 * 7500, X550, 9200 and Mobility 9600 (RV350, 1002:4E50, t42pro, 2026-12-16: DWC's stores 52 -> 176 MB/s, its read-back
 * and the engine's view of the CPU's writes exact); the Trio3D and Savage4; under D6 the X1650 Pro (FW1 451.7 fps with it, 424.5 without) and
 * the X700; the SiS 6326 (1039:6326, the P3, SI6: SISWC's stores 9 -> 45 MB/s, its read-back and the 2D and 3D
 * engines' view of the CPU's writes exact; GTA's and Screamer Rally's replay frames the same, 13.0 -> 13.4 and
 * 10.4 -> 11.6 fps). A card that misbehaves joins here, by vendor and device. */
int mtrr_card_known_bad(unsigned vendor, unsigned device)
{
    (void)vendor, (void)device;
    return 0;
}

const char *mtrr_plan_text(int r)
{
    switch (r) {
    case MTRR_PLAN_SET:     return "set";
    case MTRR_PLAN_ALREADY: return "write-combining already";
    case MTRR_E_NOWC:       return "no write-combining MTRRs on this CPU, or MTRRs off";
    case MTRR_E_RANGE:      return "the frame buffer under 64 KB or not aligned";
    case MTRR_E_OVERLAP:    return "another range covers the frame buffer";
    case MTRR_E_NOSPARE:    return "no spare variable range";
    }
    return "?";
}
