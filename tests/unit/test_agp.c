/* test_agp.c - hal/src/agp.c (the host bridge's AGP for the Radeon's ring, docs/radeon.md's AGP part) against a model
 * of t42pro's PCI configuration: an Intel 855PM at 0:0.0 as its datasheet describes it (252613-001: APBASE's bits
 * 27:22 writable only where APSIZE's are set, the capability list from E4h to the AGP one at A0h, AGPM, AGPCTRL,
 * APSIZE, ATTBASE, TOM, ERRSTS/ERRCMD) and the Mobility 9600 at 1:0.0 (DPROBE's: 1002:4E50, 1014:0550, AGP status
 * 4F000217 at 5Ch); GLOS's ways of taking writes: the system VM's (all), a machine's (the bridge's AGP command alone),
 * and one not lent even that. Checked: the aperture's decoding, the table's entries, X.org's quirk (1x for t42pro's
 * pair), the mode chosen, the GART's sequence (the GTLB off before ATTBASE, the aperture 4 MB at its base, the GTLB
 * and the aperture enable on) and every register put back exactly, AGP's commands (the bridge first, the card's with
 * the request depth) and their refusals, and the direct way's checks. */
#include "unit.h"
#include <stdlib.h>
#include <string.h>
#include "mga/hal.h"
#include "mga/agp.h"
#include "../../hal/src/agp.c"

/* ---- the model ---------------------------------------------------------------------------------------------- */
enum { W_ALL, W_MACHINE, W_NONE };      /* (GLOS's ways: the system VM's, a full-screen machine's, not lent) */
static uint8_t host[256], card[256], br1[256];
static uint32_t apbase_latch;           /* (APBASE's bits as written: those APSIZE hard-wires read 0) */
static int ways, writes, log_n, sba_stuck;     /* (sba_stuck: the card's bit 9 read-only 1, as t42pro's) */
static struct { int bus, dev, reg; uint32_t v; } wlog[64];

static uint32_t get(const uint8_t *c, int r) { return (uint32_t)c[r] | (uint32_t)c[r + 1] << 8 | (uint32_t)c[r + 2] << 16 | (uint32_t)c[r + 3] << 24; }
static void put(uint8_t *c, int r, uint32_t v) { c[r] = (uint8_t)v, c[r + 1] = (uint8_t)(v >> 8), c[r + 2] = (uint8_t)(v >> 16), c[r + 3] = (uint8_t)(v >> 24); }

static uint8_t *dev_of(int bus, int dev, int fn)
{
    if (fn)
        return NULL;
    return bus == 0 && dev == 0 ? host : bus == 0 && dev == 1 ? br1 : bus == 1 && dev == 0 ? card : NULL;
}

uint32_t mga_pci_read32(int bus, int dev, int fn, int reg)
{
    uint8_t *c = dev_of(bus, dev, fn);
    CHECK(!(reg & 3));
    if (!c)
        return 0xFFFFFFFFu;
    if (c == host && reg == 0x10) {             /* (APBASE: bits 27:22 read 0 where APSIZE's are clear) */
        const uint32_t hard = (uint32_t)(~host[0xB4] & 0x3Fu) << 22;
        return (apbase_latch & 0xFFC00000u & ~hard) | 0x8u;
    }
    return get(c, reg);
}

void mga_pci_write32(int bus, int dev, int fn, int reg, uint32_t v)
{
    uint8_t *c = dev_of(bus, dev, fn);
    uint32_t mask = 0, old;
    writes++;
    if (log_n < 64)
        wlog[log_n].bus = bus, wlog[log_n].dev = dev, wlog[log_n].reg = reg, wlog[log_n].v = v, log_n++;
    if (!c || (ways == W_NONE && c == host))
        return;
    if (ways == W_MACHINE && c == host && reg != 0xA8)
        return;                                 /* (GLOS: a machine may write the bridge's AGP command alone) */
    if (c == host) {
        switch (reg) {
        case 0x10: apbase_latch = v & 0xFFC00000u; return;
        case 0x50: mask = 0x0200u; break;       /* (AGPM 51h: APEN, bit 1) */
        case 0xA8: mask = 0x0000031Fu; break;   /* (AGPCMD: rate, FW, AGPEN, SBAEN; RQ reserved) */
        case 0xB0: mask = 0x80u; break;         /* (AGPCTRL: the GTLB) */
        case 0xB4: mask = 0x3Fu; break;         /* (APSIZE) */
        case 0xB8: mask = 0xFFFFF000u; break;   /* (ATTBASE) */
        case 0xC8:                              /* (ERRSTS: write 1 to clear; ERRCMD above it, R/W) */
            old = get(c, reg);
            put(c, reg, ((old & 0xFFFFu) & ~(v & 0xFFFFu)) | (v & 0xFFFF0000u));
            return;
        default: CHECK(!"a write to another of the bridge's registers"); return;
        }
    } else if (c == card) {
        if (reg != 0x60) {
            CHECK(!"a write to another of the card's registers");
            return;
        }
        mask = sba_stuck ? 0xFF00011Fu : 0xFF00031Fu;
    } else {
        CHECK(!"a write to the AGP bridge");
        return;
    }
    old = get(c, reg);
    put(c, reg, (old & ~mask) | (v & mask));
}

/* t42pro as found (DPROBE and the datasheet's defaults; the BIOS's aperture 64 MB at D0000000, AGP off) */
static void reset(int w)
{
    memset(host, 0, sizeof host), memset(card, 0, sizeof card), memset(br1, 0, sizeof br1);
    put(host, 0x00, 0x33408086u);
    put(host, 0x04, 0x00900006u);               /* (PCICMD 0006h; PCISTS 0090h: a capability list) */
    put(host, 0x08, 0x06000003u);
    host[0x34] = 0xE4;
    put(host, 0xE4, 0x0000A009u);               /* (the vendor's capability, then A0h) */
    put(host, 0xA0, 0x00200002u);
    put(host, 0xA4, 0x1F000217u);
    put(host, 0xA8, 0x00000000u);
    host[0xB4] = 0x30;                          /* (64 MB) */
    put(host, 0xC4, 0x00018000u);               /* (TOM 8000h: 2 GB; MCHCFG 0001h) */
    apbase_latch = 0xD0000000u;
    put(br1, 0x00, 0x33418086u);
    put(card, 0x00, 0x4E501002u);
    put(card, 0x04, 0x02B00007u);
    put(card, 0x08, 0x03000000u);
    put(card, 0x2C, 0x05501014u);
    card[0x34] = 0x58;
    put(card, 0x58, 0x00200002u);
    put(card, 0x5C, 0x4F000217u);
    put(card, 0x60, 0x00000200u);
    ways = w, writes = 0, log_n = 0, sba_stuck = 0;
}

static int same_as(const uint8_t *h, uint32_t latch, const uint8_t *c)
{
    return !memcmp(h, host, sizeof host) && latch == apbase_latch && !memcmp(c, card, sizeof card);
}

/* ---- the checks --------------------------------------------------------------------------------------------- */
static void decoding(void)
{
    static const uint8_t ok[7] = { 0x3F, 0x3E, 0x3C, 0x38, 0x30, 0x20, 0x00 };
    int i;
    for (i = 0; i < 7; i++)
        CHECK_EQ(agp_aperture_bytes(ok[i]), (4u << 20) << i);
    CHECK_EQ(agp_aperture_bytes(0x01), 0);
    CHECK_EQ(agp_aperture_bytes(0x3D), 0);
    CHECK_EQ(agp_aperture_bytes(0x2F), 0);
    CHECK_EQ(agp_aperture_bytes(0x10), 0);
    CHECK_EQ(agp_gatt_entry(0x12345678u), 0x12345017u);
    CHECK_EQ(agp_gatt_entry(0x00020000u), 0x00020017u);
    CHECK_EQ(agp_quirk_rate(0x33408086u, 0x4E501002u, 0x05501014u), 1);         /* (t42pro's: lp #195051) */
    CHECK_EQ(agp_quirk_rate(0x33408086u, 0x4C571002u, 0x05301014u), 4);         /* (the T42's M7) */
    CHECK_EQ(agp_quirk_rate(0x33408086u, 0x4E501002u, 0x12345678u), 0);
    CHECK_EQ(agp_quirk_rate(0x33408086u, 0x5C611002u, 0x8195104Du), 0);         /* (8x: AGP 3.0's, ignored) */
}

static void reading(void)
{
    agp_bridge b;
    reset(W_ALL);
    CHECK_EQ(agp_bridge_read(&b), 0);
    CHECK(b.name && !strcmp(b.name, "Intel 855PM"));
    CHECK_EQ(b.gart, AGP_GART_I8XX);
    CHECK_EQ(b.direct, 1);
    CHECK_EQ(b.cap, 0xA0);                      /* (past the vendor's at E4h) */
    CHECK_EQ(b.status, 0x1F000217u);
    CHECK_EQ(b.apsize, 0x30);
    CHECK_EQ(b.aperture, 0xD0000000u);
    CHECK_EQ(b.aperture_bytes, 64u << 20);
    CHECK_EQ(b.tom, 0x80000000u);
    CHECK_EQ(writes, 0);
    CHECK_EQ(agp_find_cap(1, 0, 0), 0x58);
    CHECK_EQ(agp_find_cap(0, 1, 0), 0);         /* (no capability list) */
    put(host, 0x00, 0x71908086u);               /* (a 440BX: read, not one known: its GART's registers not read) */
    CHECK_EQ(agp_bridge_read(&b), 0);
    CHECK(b.name == NULL);
    CHECK_EQ(b.gart, AGP_GART_NONE);
    CHECK_EQ(b.aperture_bytes, 0);
}

static void choosing(void)
{
    agp_bridge b;
    agp_mode m;
    reset(W_ALL);
    agp_bridge_read(&b);
    agp_choose(&b, 0x4F000217u, 0x4E501002u, 0x05501014u, 0, 0, &m);
    CHECK(m.why == NULL);
    CHECK_EQ(m.rate, 1);                        /* (X.org's quirk: "Needs AGPMode 1") */
    CHECK_EQ(m.quirk, 1);
    CHECK_EQ(m.sba, 0);
    CHECK_EQ(m.bridge_cmd, 0x00000101u);
    CHECK_EQ(m.card_cmd, 0x1F000101u);          /* (the request depth the least of both: the 855PM's 32) */
    agp_choose(&b, 0x4F000217u, 0x4E501002u, 0x05501014u, 4, 1, &m);
    CHECK_EQ(m.rate, 4);
    CHECK_EQ(m.sba, 1);
    CHECK_EQ(m.bridge_cmd, 0x00000304u);
    agp_choose(&b, 0x4F000217u, 0x4E501002u, 0x05501014u, 2, 0, &m);
    CHECK_EQ(m.rate, 2);
    agp_choose(&b, 0x4F000217u, 0x4E501002u, 0x00000000u, 0, 0, &m);
    CHECK_EQ(m.rate, 4);                        /* (no quirk: the fastest both have) */
    agp_choose(&b, 0x4F000203u, 0x4E501002u, 0x00000000u, 0, 1, &m);
    CHECK_EQ(m.rate, 2);                        /* (a card with 1x and 2x and sideband) */
    CHECK_EQ(m.sba, 1);
    agp_choose(&b, 0x4F00020Au, 0x4E501002u, 0x00000000u, 0, 0, &m);
    CHECK(m.why != NULL);                       /* (AGP 3.0 mode) */
    agp_choose(&b, 0x4F000000u, 0x4E501002u, 0x00000000u, 0, 0, &m);
    CHECK(m.why != NULL);                       /* (no rate in common) */
    b.cap = 0;
    agp_choose(&b, 0x4F000217u, 0x4E501002u, 0x05501014u, 0, 0, &m);
    CHECK(m.why != NULL);
}

static void gart(void)
{
    uint8_t h0[256], c0[256];
    uint32_t l0;
    agp_state s;
    const char *why = NULL;
    int i, at_off = -1, at_base = -1;

    /* The system VM's way: the whole sequence, then every register as found */
    reset(W_ALL);
    memcpy(h0, host, sizeof h0), memcpy(c0, card, sizeof c0), l0 = apbase_latch;
    CHECK_EQ(agp_begin(&s, 1, 0, 0, &why), 0);
    CHECK_EQ(s.ccap, 0x58);
    CHECK_EQ(agp_gart_on(&s, 0x00030000u, &why), 0);
    for (i = 0; i < log_n; i++) {
        if (wlog[i].reg == 0xB0 && !(wlog[i].v & 0x80u) && at_off < 0)
            at_off = i;
        if (wlog[i].reg == 0xB8 && at_base < 0)
            at_base = i;
    }
    CHECK(at_off >= 0 && at_base > at_off);     /* (the GTLB off before ATTBASE changes: the datasheet's rule) */
    CHECK_EQ(get(host, 0xB8), 0x00030000u);
    CHECK_EQ(host[0xB4], 0x3F);                 /* (4 MB) */
    CHECK_EQ(mga_pci_read32(0, 0, 0, 0x10), 0xD0000008u);      /* (at its base) */
    CHECK_EQ(s.aperture, 0xD0000000u);
    CHECK(get(host, 0xB0) & 0x80u);             /* (the GTLB on) */
    CHECK(host[0x51] & 2u);                     /* (the aperture enabled) */
    log_n = 0;
    agp_gart_flush(&s);
    CHECK_EQ(log_n, 2);
    CHECK_EQ(wlog[0].reg, 0xB0); CHECK(!(wlog[0].v & 0x80u));
    CHECK_EQ(wlog[1].reg, 0xB0); CHECK(wlog[1].v & 0x80u);
    agp_gart_off(&s);
    CHECK(same_as(h0, l0, c0));
    CHECK_EQ(s.gart_on, 0);
    agp_gart_off(&s);                           /* (again: nothing) */
    CHECK(same_as(h0, l0, c0));

    /* A GLOS machine: the GART's registers refused, nothing changed, the way out named */
    reset(W_MACHINE);
    memcpy(h0, host, sizeof h0), memcpy(c0, card, sizeof c0), l0 = apbase_latch;
    CHECK_EQ(agp_begin(&s, 1, 0, 0, &why), 0);
    why = NULL;
    CHECK_EQ(agp_gart_on(&s, 0x00030000u, &why), -1);
    CHECK(why && strstr(why, "refused"));
    CHECK(same_as(h0, l0, c0));

    /* An aperture whose base would move as it shrinks (bits 27:22 latched non-zero): refused, put back */
    reset(W_ALL);
    host[0xB4] = 0x00, apbase_latch = 0xD3C00000u;                /* (256 MB at D0000000, the latch's 27:22 set) */
    memcpy(h0, host, sizeof h0), memcpy(c0, card, sizeof c0), l0 = apbase_latch;
    CHECK_EQ(mga_pci_read32(0, 0, 0, 0x10), 0xD0000008u);
    CHECK_EQ(agp_begin(&s, 1, 0, 0, &why), 0);
    why = NULL;
    CHECK_EQ(agp_gart_on(&s, 0x00030000u, &why), -1);
    CHECK(why && strstr(why, "moved"));
    CHECK(!memcmp(h0, host, sizeof host) && !memcmp(c0, card, sizeof card));
    CHECK_EQ(mga_pci_read32(0, 0, 0, 0x10), 0xD0000008u);

    /* A BIOS's aperture of 4 MB already: APSIZE not written */
    reset(W_ALL);
    host[0xB4] = 0x3F;
    CHECK_EQ(agp_begin(&s, 1, 0, 0, &why), 0);
    CHECK_EQ(agp_gart_on(&s, 0x00030000u, &why), 0);
    for (i = 0; i < log_n; i++)
        CHECK(wlog[i].reg != 0xB4);
    agp_gart_off(&s);

    /* Refusals before any write: a table off a page, an unplaced aperture, a bridge not known */
    reset(W_ALL);
    CHECK_EQ(agp_begin(&s, 1, 0, 0, &why), 0);
    CHECK_EQ(agp_gart_on(&s, 0x00030800u, &why), -1);
    CHECK_EQ(writes, 0);
    reset(W_ALL);
    apbase_latch = 0;
    CHECK_EQ(agp_begin(&s, 1, 0, 0, &why), 0);
    CHECK_EQ(agp_gart_on(&s, 0x00030000u, &why), -1);
    CHECK_EQ(writes, 0);
    reset(W_ALL);
    put(host, 0x00, 0x25708086u);               /* (an 865: of the class, not yet in the list) */
    CHECK_EQ(agp_begin(&s, 1, 0, 0, &why), 0);
    why = NULL;
    CHECK_EQ(agp_gart_on(&s, 0x00030000u, &why), -1);
    CHECK(why && strstr(why, "855PM"));
    CHECK_EQ(writes, 0);

    /* A card without AGP */
    reset(W_ALL);
    card[0x34] = 0;
    why = NULL;
    CHECK_EQ(agp_begin(&s, 1, 0, 0, &why), -1);
    CHECK(why != NULL);
}

static void commands(void)
{
    uint8_t h0[256], c0[256];
    uint32_t l0;
    agp_state s;
    agp_mode m;
    const char *why = NULL;

    /* On at 1x: the bridge's command first, then the card's with the depth; off: the card first, both as found */
    reset(W_ALL);
    memcpy(h0, host, sizeof h0), memcpy(c0, card, sizeof c0), l0 = apbase_latch;
    agp_begin(&s, 1, 0, 0, &why);
    agp_choose(&s.b, get(card, 0x5C), get(card, 0), get(card, 0x2C), 0, 0, &m);
    log_n = 0;
    CHECK_EQ(agp_on(&s, &m, &why), 0);
    CHECK_EQ(log_n, 2);
    CHECK_EQ(wlog[0].bus, 0); CHECK_EQ(wlog[0].reg, 0xA8); CHECK_EQ(wlog[0].v, 0x00000101u);
    CHECK_EQ(wlog[1].bus, 1); CHECK_EQ(wlog[1].reg, 0x60); CHECK_EQ(wlog[1].v, 0x1F000101u);
    CHECK_EQ(get(card, 0x60), 0x1F000101u);
    log_n = 0;
    agp_off(&s);
    CHECK_EQ(log_n, 2);
    CHECK_EQ(wlog[0].bus, 1); CHECK_EQ(wlog[1].bus, 0);
    CHECK(same_as(h0, l0, c0));

    /* A machine's: the bridge's command is lent, so AGP comes on (GLOS records and puts it back) */
    reset(W_MACHINE);
    agp_begin(&s, 1, 0, 0, &why);
    CHECK_EQ(agp_on(&s, &m, &why), 0);
    agp_off(&s);
    CHECK_EQ(get(host, 0xA8), 0);

    /* Not lent (not the full-screen machine, or another holds AGP): refused, nothing left changed */
    reset(W_NONE);
    memcpy(h0, host, sizeof h0), memcpy(c0, card, sizeof c0), l0 = apbase_latch;
    agp_begin(&s, 1, 0, 0, &why);
    why = NULL;
    CHECK_EQ(agp_on(&s, &m, &why), -1);
    CHECK(why && strstr(why, "refused"));
    CHECK(same_as(h0, l0, c0));
    CHECK_EQ(s.agp_on, 0);

    /* t42pro's card (2026-12-17): its sideband enable stays set whatever is written. Without sideband asked: refused,
     * naming it, both commands as found; with it asked, on (both ends sideband) */
    reset(W_ALL);
    sba_stuck = 1;
    memcpy(h0, host, sizeof h0), memcpy(c0, card, sizeof c0), l0 = apbase_latch;
    agp_begin(&s, 1, 0, 0, &why);
    agp_choose(&s.b, get(card, 0x5C), get(card, 0), get(card, 0x2C), 0, 0, &m);
    why = NULL;
    CHECK_EQ(agp_on(&s, &m, &why), -1);
    CHECK(why && strstr(why, "sideband"));
    CHECK_EQ(s.card_cmd_read, 0x1F000301u);
    CHECK(same_as(h0, l0, c0));
    agp_choose(&s.b, get(card, 0x5C), get(card, 0), get(card, 0x2C), 0, 1, &m);
    CHECK_EQ(agp_on(&s, &m, &why), 0);
    CHECK_EQ(get(host, 0xA8), 0x00000301u);
    agp_off(&s);
    CHECK(same_as(h0, l0, c0));
    sba_stuck = 0;

    /* On already at the bridge (the BIOS's, another program's): refused before any write */
    reset(W_ALL);
    put(host, 0xA8, 0x00000101u);
    agp_begin(&s, 1, 0, 0, &why);
    CHECK_EQ(agp_on(&s, &m, &why), -1);
    CHECK_EQ(writes, 0);
}

/* The direct way's OOGF (t42pro, 2026-12-17: ERRSTS 0010 after the direct runs): cleared at agp_off when it was clear
 * at agp_on, ERRCMD kept; left when it was set already; not touched for the GART's way; a machine's write refused */
static void oogf(void)
{
    agp_state s;
    agp_mode m;
    const char *why = NULL;
    int i, wrote;
    reset(W_ALL);
    put(host, 0xC8, 0x00040000u);               /* (ERRCMD 0004: as a BIOS might) */
    agp_begin(&s, 1, 0, 0, &why);
    agp_choose(&s.b, get(card, 0x5C), get(card, 0), get(card, 0x2C), 0, 0, &m);
    s.direct = 1;
    CHECK_EQ(agp_on(&s, &m, &why), 0);
    put(host, 0xC8, get(host, 0xC8) | 0x10u);  /* (the fetches outside the aperture) */
    agp_off(&s);
    CHECK_EQ(get(host, 0xC8), 0x00040000u);    /* (OOGF clear, ERRCMD as it was) */

    reset(W_ALL);
    put(host, 0xC8, 0x00000010u);               /* (set before: today's sticky bit) */
    agp_begin(&s, 1, 0, 0, &why);
    s.direct = 1;
    CHECK_EQ(agp_on(&s, &m, &why), 0);
    log_n = 0;
    agp_off(&s);
    for (i = 0, wrote = 0; i < log_n; i++)
        wrote |= wlog[i].reg == 0xC8;
    CHECK(!wrote);
    CHECK_EQ(get(host, 0xC8), 0x00000010u);

    reset(W_ALL);                               /* (the GART's way: not its business) */
    agp_begin(&s, 1, 0, 0, &why);
    CHECK_EQ(agp_on(&s, &m, &why), 0);
    put(host, 0xC8, 0x00000010u);
    agp_off(&s);
    CHECK_EQ(get(host, 0xC8), 0x00000010u);

    reset(W_MACHINE);                           /* (a machine: the write dropped, the bit stays) */
    agp_begin(&s, 1, 0, 0, &why);
    s.direct = 1;
    CHECK_EQ(agp_on(&s, &m, &why), 0);
    put(host, 0xC8, 0x00000010u);
    agp_off(&s);
    CHECK_EQ(get(host, 0xC8), 0x00000010u);
    CHECK_EQ(get(host, 0xA8), 0x00000000u);
}

static void direct(void)
{
    agp_bridge b;
    uint32_t phys[20];
    const char *why = NULL;
    int i;
    reset(W_ALL);
    agp_bridge_read(&b);
    for (i = 0; i < 20; i++)
        phys[i] = 0x00021000u + (uint32_t)i * 4096u;
    CHECK_EQ(agp_direct_ok(&b, phys, 20, &why), 0);
    phys[7] += 0x100000u;                       /* (one page elsewhere) */
    CHECK_EQ(agp_direct_ok(&b, phys, 20, &why), -1);
    for (i = 0; i < 20; i++)
        phys[i] = 0x00090000u + (uint32_t)i * 4096u;        /* (into A0000h) */
    CHECK_EQ(agp_direct_ok(&b, phys, 20, &why), -1);
    for (i = 0; i < 20; i++)
        phys[i] = 0x7FFF0000u + (uint32_t)i * 4096u;        /* (past the top of memory) */
    CHECK_EQ(agp_direct_ok(&b, phys, 20, &why), -1);
    for (i = 0; i < 20; i++)
        phys[i] = 0x01200000u + (uint32_t)i * 4096u;        /* (a machine's frames in one run) */
    CHECK_EQ(agp_direct_ok(&b, phys, 20, &why), 0);
    b.pcicmd |= 0x100u, b.errcmd = 0x10u;      /* (SERR on an access outside the aperture) */
    why = NULL;
    CHECK_EQ(agp_direct_ok(&b, phys, 20, &why), -1);
    CHECK(why && strstr(why, "SERR"));
    b.errcmd = 0x04u;                           /* (only on an invalid entry: not the direct way's) */
    CHECK_EQ(agp_direct_ok(&b, phys, 20, &why), 0);
    b.direct = 0;
    CHECK_EQ(agp_direct_ok(&b, phys, 20, &why), -1);
}

int unit_main(void)
{
    decoding();
    reading();
    choosing();
    gart();
    commands();
    oogf();
    direct();
    return 0;
}
