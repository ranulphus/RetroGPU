/* agp.c - the host bridge's AGP for a card's command fetches: mga/agp.h (its sources there). One bridge known so far,
 * the Intel 855PM (t42pro's), of the 845 class; others are read and refused by name. Every write is read back, every
 * register put back as it was found. Cold: DOS-GL links it apart from the drawing paths (gl/Makefile's DGL_APART). */
#include "mga/agp.h"
#include "mga/hal.h"
#include <string.h>

#define BR 0, 0, 0                      /* (the host bridge: bus 0, device 0, function 0) */
#define I8XX_AGPM_DW    0x50            /* (AGPM is byte 51h: the dword at 50h, bits 15:8) */
#define I8XX_AGPCTRL    0xB0
#define I8XX_APSIZE_DW  0xB4            /* (APSIZE is byte B4h, bits 5:0; B5h-B7h reserved) */
#define I8XX_ATTBASE    0xB8
#define I8XX_TOM_DW     0xC4            /* (TOM C4h-C5h, MCHCFG C6h-C7h) */
#define I8XX_ERR_DW     0xC8            /* (ERRSTS C8h-C9h, ERRCMD CAh-CBh) */
#define I8XX_APEN       0x200u          /* (AGPM's APEN, bit 1 of byte 51h, in its dword) */
#define I8XX_GTLB       0x80u
#define I8XX_APSIZE_4MB 0x3Fu

static const struct {
    uint32_t id;
    const char *name;
    int gart, direct;
} known[] = {
    { 0x33408086u, "Intel 855PM", AGP_GART_I8XX, 1 },   /* (the datasheet, 252613-001) */
};

/* X.org's xf86-video-ati 6.14.6 radeon_agpmode_quirk_list (radeon_dri.c, MIT): host bridge, chip, subsystem, the
 * AGP mode that works there. As data; a rate above 4 (AGP 3.0's 8x) is not this file's and is ignored. */
static const struct { uint16_t hv, hd, cv, cd, sv, sd; uint8_t rate; } quirks[] = {
    { 0x8086, 0x2550, 0x1002, 0x4152, 0x1458, 0x4038, 4 }, { 0x8086, 0x2570, 0x1002, 0x4a4e, 0x1028, 0x5106, 4 },
    { 0x8086, 0x2570, 0x1002, 0x5964, 0x148c, 0x2073, 4 }, { 0x8086, 0x3340, 0x1002, 0x4c57, 0x1014, 0x0530, 4 },
    { 0x8086, 0x3340, 0x1002, 0x4c59, 0x1014, 0x052f, 1 },
    { 0x8086, 0x3340, 0x1002, 0x4e50, 0x1014, 0x0550, 1 },     /* (t42pro's: "Needs AGPMode 1", lp #195051) */
    { 0x8086, 0x3340, 0x1002, 0x4e54, 0x1014, 0x054f, 2 }, { 0x8086, 0x3340, 0x1002, 0x5c61, 0x104d, 0x816b, 2 },
    { 0x8086, 0x3340, 0x1002, 0x5c61, 0x104d, 0x8195, 8 }, { 0x8086, 0x3575, 0x1002, 0x4c59, 0x1028, 0x00e3, 2 },
    { 0x8086, 0x3580, 0x1002, 0x4c66, 0x1028, 0x0149, 1 }, { 0x8086, 0x3580, 0x1002, 0x4e50, 0x1025, 0x0061, 1 },
    { 0x8086, 0x3580, 0x1002, 0x4e50, 0x1025, 0x0064, 1 }, { 0x8086, 0x3580, 0x1002, 0x4e50, 0x1043, 0x1942, 1 },
    { 0x8086, 0x3580, 0x1002, 0x4e50, 0x10cf, 0x127f, 1 }, { 0x8086, 0x7190, 0x1002, 0x5961, 0x174b, 0x7c13, 1 },
    { 0x10b9, 0x1671, 0x1002, 0x4c59, 0x103c, 0x0027, 1 }, { 0x1039, 0x0655, 0x1002, 0x4a4b, 0x1002, 0x4422, 4 },
    { 0x1039, 0x0741, 0x1002, 0x5964, 0x148c, 0x2073, 4 }, { 0x1849, 0x3189, 0x1002, 0x5960, 0x1787, 0x5960, 4 },
    { 0x1106, 0x0204, 0x1002, 0x5960, 0x17af, 0x2020, 4 }, { 0x1106, 0x0269, 0x1002, 0x4153, 0x1043, 0x003c, 4 },
    { 0x1106, 0x0305, 0x1002, 0x514c, 0x1002, 0x013a, 2 }, { 0x1106, 0x0691, 0x1002, 0x5960, 0x1043, 0x004c, 2 },
    { 0x1106, 0x0691, 0x1002, 0x5960, 0x1043, 0x0054, 2 }, { 0x1106, 0x3189, 0x1002, 0x514d, 0x174b, 0x7149, 4 },
    { 0x1106, 0x3189, 0x1002, 0x5960, 0x1462, 0x0380, 4 }, { 0x1106, 0x3189, 0x1002, 0x5964, 0x148c, 0x2073, 4 },
    { 0x1106, 0x3189, 0x1002, 0x5964, 0x1043, 0xc008, 4 }, { 0x1106, 0x3189, 0x1002, 0x5960, 0x1043, 0x004c, 4 },
    { 0x1002, 0xcbb2, 0x1002, 0x5c61, 0x104d, 0x8175, 1 }, { 0x103c, 0x122e, 0x1002, 0x4e47, 0x1002, 0x0152, 2 },
    { 0x10de, 0x00e1, 0x1002, 0x4a49, 0x1002, 0x0002, 4 },
};

uint8_t agp_find_cap(int bus, int dev, int fn)
{
    uint32_t cap, v;
    int k;
    if (!((mga_pci_read32(bus, dev, fn, 0x04) >> 16) & 0x10))
        return 0;                               /* (no capabilities list) */
    cap = mga_pci_read32(bus, dev, fn, 0x34) & 0xFCu;
    for (k = 0; k < 16 && cap >= 0x40u; k++) { /* (the 855PM's list: E4h, a vendor's, then A0h) */
        v = mga_pci_read32(bus, dev, fn, (int)cap);
        if ((v & 0xFFu) == 2u)
            return (uint8_t)cap;
        cap = (v >> 8) & 0xFCu;
    }
    return 0;
}

uint32_t agp_aperture_bytes(uint8_t apsize)
{
    const uint32_t s = apsize & 0x3Fu;
    uint32_t zeros = 0;
    while (zeros < 6u && !(s & (1u << zeros)))
        zeros++;
    if (s != ((0x3Fu << zeros) & 0x3Fu))        /* (only a run of ones from bit 5 down: the datasheet's seven) */
        return 0;
    return (4u << 20) << zeros;
}

uint32_t agp_gatt_entry(uint32_t phys) { return (phys & ~4095u) | 0x17u; }

int agp_quirk_rate(uint32_t bridge_id, uint32_t card_id, uint32_t card_subsys)
{
    unsigned i;
    for (i = 0; i < sizeof quirks / sizeof quirks[0]; i++)
        if (bridge_id == ((uint32_t)quirks[i].hd << 16 | quirks[i].hv) &&
            card_id == ((uint32_t)quirks[i].cd << 16 | quirks[i].cv) &&
            card_subsys == ((uint32_t)quirks[i].sd << 16 | quirks[i].sv))
            return quirks[i].rate <= 4 ? quirks[i].rate : 0;
    return 0;
}

int agp_bridge_read(agp_bridge *b)
{
    unsigned i;
    uint32_t v;
    memset(b, 0, sizeof *b);
    b->id = mga_pci_read32(BR, 0);
    if (b->id == 0xFFFFFFFFu || !b->id)
        return -1;
    for (i = 0; i < sizeof known / sizeof known[0]; i++)
        if (known[i].id == b->id)
            b->name = known[i].name, b->gart = known[i].gart, b->direct = known[i].direct;
    b->pcicmd = (uint16_t)mga_pci_read32(BR, 0x04);
    b->apbase = mga_pci_read32(BR, 0x10);
    if ((b->cap = agp_find_cap(BR)) != 0) {
        b->status = mga_pci_read32(BR, b->cap + 4);
        b->command = mga_pci_read32(BR, b->cap + 8);
    }
    if (b->gart != AGP_GART_I8XX)
        return 0;                               /* (another's registers aren't these: nothing more read) */
    b->agpm = (uint8_t)(mga_pci_read32(BR, I8XX_AGPM_DW) >> 8);
    b->agpctrl = mga_pci_read32(BR, I8XX_AGPCTRL);
    b->apsize = (uint8_t)(mga_pci_read32(BR, I8XX_APSIZE_DW) & 0x3Fu);
    b->attbase = mga_pci_read32(BR, I8XX_ATTBASE);
    b->tom = (mga_pci_read32(BR, I8XX_TOM_DW) & 0xFFF0u) << 16;
    v = mga_pci_read32(BR, I8XX_ERR_DW);
    b->errsts = (uint16_t)v, b->errcmd = (uint16_t)(v >> 16);
    b->aperture_bytes = agp_aperture_bytes(b->apsize);
    b->aperture = b->aperture_bytes ? b->apbase & ~(b->aperture_bytes - 1u) & 0xFFFFFFF0u : 0;
    return 0;
}

void agp_choose(const agp_bridge *b, uint32_t card_status, uint32_t card_id, uint32_t card_subsys, int want_rate,
                int want_sba, agp_mode *out)
{
    const uint32_t both = b->status & card_status;
    uint32_t rq;
    int most;
    memset(out, 0, sizeof *out);
    if (!b->cap) {
        out->why = "the host bridge has no AGP capability";
        return;
    }
    if ((b->status | card_status) & AGP_STAT_AGP3) {
        out->why = "AGP 3.0 signalling (its rates are 4x and 8x): not handled";
        return;
    }
    out->quirk = agp_quirk_rate(b->id, card_id, card_subsys);
    most = want_rate > 0 ? want_rate : out->quirk ? out->quirk : 4;
    out->rate = most >= 4 && (both & 4u) ? 4 : most >= 2 && (both & 2u) ? 2 : (both & 1u) ? 1 : 0;
    if (!out->rate) {
        out->why = "no AGP rate both the bridge and the card have";
        return;
    }
    out->sba = want_sba && (both & AGP_SBA);
    rq = (b->status >> AGP_RQ_SHIFT) < (card_status >> AGP_RQ_SHIFT) ? b->status >> AGP_RQ_SHIFT
                                                                        : card_status >> AGP_RQ_SHIFT;
    out->bridge_cmd = (uint32_t)out->rate | AGP_ENABLE | (out->sba ? AGP_SBA : 0u);
    out->card_cmd = out->bridge_cmd | rq << AGP_RQ_SHIFT;
}

int agp_begin(agp_state *s, int cbus, int cdev, int cfn, const char **why)
{
    memset(s, 0, sizeof *s);
    s->cbus = cbus, s->cdev = cdev, s->cfn = cfn;
    if (agp_bridge_read(&s->b) != 0) {
        *why = "no host bridge answers at 0:0.0";
        return -1;
    }
    if (!s->b.cap) {
        *why = "the host bridge has no AGP capability";
        return -1;
    }
    if (!(s->ccap = agp_find_cap(cbus, cdev, cfn))) {
        *why = "the card has no AGP capability";
        return -1;
    }
    return 0;
}

/* (the dword holding a byte register written with that byte changed, its neighbours as read) */
static void wr_byte(int reg_dw, int shift, uint8_t v)
{
    uint32_t d = mga_pci_read32(BR, reg_dw);
    mga_pci_write32(BR, reg_dw, (d & ~(0xFFu << shift)) | (uint32_t)v << shift);
}

int agp_gart_on(agp_state *s, uint32_t gatt_phys, const char **why)
{
    uint32_t v;
    if (s->b.gart != AGP_GART_I8XX) {
        *why = "the host bridge's GART isn't one this layer knows (known: Intel 855PM, 8086:3340)";
        return -1;
    }
    if (!s->b.aperture_bytes || !s->b.aperture) {
        *why = "the host bridge's aperture isn't placed (APBASE 0, or an APSIZE the 845 class doesn't allow)";
        return -1;
    }
    if (gatt_phys & 4095u) {
        *why = "the table isn't on a page";
        return -1;
    }
    s->apbase0 = mga_pci_read32(BR, 0x10);
    s->attbase0 = mga_pci_read32(BR, I8XX_ATTBASE);
    s->agpctrl0 = mga_pci_read32(BR, I8XX_AGPCTRL);
    s->apsize_dw0 = mga_pci_read32(BR, I8XX_APSIZE_DW);
    s->agpm_dw0 = mga_pci_read32(BR, I8XX_AGPM_DW);
    /* The GTLB off first (ATTBASE may change only then), then the table's base: a refusal shows there (GLOS lends a
     * machine the AGP command alone, its other writes to 0:0.0 dropped). */
    mga_pci_write32(BR, I8XX_AGPCTRL, s->agpctrl0 & ~I8XX_GTLB);
    mga_pci_write32(BR, I8XX_ATTBASE, (s->attbase0 & 4095u) | gatt_phys);
    if ((mga_pci_read32(BR, I8XX_ATTBASE) & ~4095u) != gatt_phys) {
        mga_pci_write32(BR, I8XX_AGPCTRL, s->agpctrl0);
        *why = "the host bridge's GART registers refused (in a GLOS machine only the AGP command is lent: "
               "DGL_RADEON_AGP=direct, or GLOS's AGP call)";
        return -1;
    }
    s->gart_on = 1;                             /* (from here agp_gart_off puts each back) */
    /* The aperture 4 MB, so its table is one page (FreeBSD shrinks it when the table can't be had); the base
     * mustn't move with it (APBASE's bits 27:22 become writable) */
    if ((s->apsize_dw0 & 0x3Fu) != I8XX_APSIZE_4MB) {
        mga_pci_write32(BR, I8XX_APSIZE_DW, (s->apsize_dw0 & ~0x3Fu) | I8XX_APSIZE_4MB);
        if ((mga_pci_read32(BR, I8XX_APSIZE_DW) & 0x3Fu) != I8XX_APSIZE_4MB) {
            agp_gart_off(s);
            *why = "the host bridge's APSIZE didn't take 4 MB";
            return -1;
        }
        if (((v = mga_pci_read32(BR, 0x10)) & 0xFFC00000u) != (s->apbase0 & 0xFFC00000u)) {
            agp_gart_off(s);
            *why = "the aperture's base moved when it was made 4 MB";
            return -1;
        }
    }
    s->aperture = mga_pci_read32(BR, 0x10) & 0xFFC00000u;
    mga_pci_write32(BR, I8XX_AGPCTRL, s->agpctrl0 | I8XX_GTLB);         /* (the GTLB on: FreeBSD's value | 0x80) */
    wr_byte(I8XX_AGPM_DW, 8, (uint8_t)((s->agpm_dw0 | I8XX_APEN) >> 8));   /* (the aperture enabled: APEN) */
    if (!(mga_pci_read32(BR, I8XX_AGPM_DW) & I8XX_APEN) || !(mga_pci_read32(BR, I8XX_AGPCTRL) & I8XX_GTLB)) {
        agp_gart_off(s);
        *why = "the host bridge's GTLB or aperture enable didn't stay on";
        return -1;
    }
    return 0;
}

void agp_gart_flush(agp_state *s)
{
    uint32_t v;
    if (!s->gart_on)
        return;
    v = mga_pci_read32(BR, I8XX_AGPCTRL);
    mga_pci_write32(BR, I8XX_AGPCTRL, v & ~I8XX_GTLB);
    mga_pci_write32(BR, I8XX_AGPCTRL, v);
}

void agp_gart_off(agp_state *s)
{
    if (!s->gart_on)
        return;
    wr_byte(I8XX_AGPM_DW, 8, (uint8_t)(s->agpm_dw0 >> 8));             /* (the aperture's enable as it was) */
    mga_pci_write32(BR, I8XX_AGPCTRL, s->agpctrl0 & ~I8XX_GTLB);        /* (the GTLB off and flushed, then the base) */
    mga_pci_write32(BR, I8XX_ATTBASE, s->attbase0);
    wr_byte(I8XX_APSIZE_DW, 0, (uint8_t)s->apsize_dw0);
    if (mga_pci_read32(BR, 0x10) != s->apbase0)  /* (bits 27:22 hard-wired again: the base as found) */
        mga_pci_write32(BR, 0x10, s->apbase0);
    mga_pci_write32(BR, I8XX_AGPCTRL, s->agpctrl0);
    s->gart_on = 0;
    s->aperture = 0;
}

int agp_on(agp_state *s, const agp_mode *m, const char **why)
{
    s->errsts0 = s->b.gart == AGP_GART_I8XX ? (uint16_t)mga_pci_read32(BR, I8XX_ERR_DW) : 0u;
    s->bridge_cmd0 = mga_pci_read32(BR, s->b.cap + 8);
    s->card_cmd0 = mga_pci_read32(s->cbus, s->cdev, s->cfn, s->ccap + 8);
    if (s->bridge_cmd0 & AGP_ENABLE) {
        *why = "AGP is on at the bridge already (another program's, or the BIOS's)";
        return -1;
    }
    mga_pci_write32(BR, s->b.cap + 8, m->bridge_cmd);
    s->bridge_cmd_read = mga_pci_read32(BR, s->b.cap + 8);
    if ((s->bridge_cmd_read & 0x31Fu) != (m->bridge_cmd & 0x31Fu)) {
        mga_pci_write32(BR, s->b.cap + 8, s->bridge_cmd0);
        *why = "the bridge's AGP command refused (GLOS lends it to the full-screen machine with the card or the "
               "system VM's program, one at a time)";
        return -1;
    }
    mga_pci_write32(s->cbus, s->cdev, s->cfn, s->ccap + 8, m->card_cmd);
    s->card_cmd_read = mga_pci_read32(s->cbus, s->cdev, s->cfn, s->ccap + 8);
    if ((s->card_cmd_read & 0x31Fu) != (m->card_cmd & 0x31Fu)) {
        mga_pci_write32(s->cbus, s->cdev, s->cfn, s->ccap + 8, s->card_cmd0);
        mga_pci_write32(BR, s->b.cap + 8, s->bridge_cmd0);
        /* (t42pro's RV350, 2026-12-17: its sideband enable stays set whatever is written, 1f000101 read back as
         * 1f000301; the 855PM takes PIPE# or sideband, not both, so AGP there is sideband's or nothing) */
        *why = ((s->card_cmd_read ^ m->card_cmd) & 0x31Fu) == AGP_SBA && !m->sba
             ? "the card's sideband enable stays on (a bridge takes PIPE# or sideband, not both): AGP there only with "
               "sideband (DGL_RADEON_AGP_SBA=1)"
             : "the card's AGP command didn't take";
        return -1;
    }
    s->agp_on = 1;
    return 0;
}

void agp_off(agp_state *s)
{
    if (!s->agp_on)
        return;
    mga_pci_write32(s->cbus, s->cdev, s->cfn, s->ccap + 8, s->card_cmd0);
    mga_pci_write32(BR, s->b.cap + 8, s->bridge_cmd0);
    s->agp_on = 0;
    /* (the direct way's AGP cycles outside the aperture set OOGF, the datasheet's 4.5.2: a status bit, write 1 to
     * clear; cleared only when it was clear before, ERRCMD written back as read, the other flags 0 (no effect)) */
    if (s->direct && s->b.gart == AGP_GART_I8XX && !(s->errsts0 & 0x10u)) {
        const uint32_t v = mga_pci_read32(BR, I8XX_ERR_DW);
        if (v & 0x10u)
            mga_pci_write32(BR, I8XX_ERR_DW, (v & 0xFFFF0000u) | 0x10u);
    }
}

int agp_direct_ok(const agp_bridge *b, const uint32_t *phys, int pages, const char **why)
{
    uint32_t end;
    int i;
    if (!b->direct) {
        *why = "the host bridge isn't known to take AGP cycles outside its aperture";
        return -1;
    }
    if ((b->pcicmd & 0x100u) && (b->errcmd & 0x18u)) {
        *why = "the bridge raises SERR for an AGP access outside the aperture (ERRCMD bits 3-4, PCICMD's SERR enable)";
        return -1;
    }
    if (pages < 1) {
        *why = "no pages";
        return -1;
    }
    for (i = 1; i < pages; i++)
        if (phys[i] != phys[0] + (uint32_t)i * 4096u) {
            *why = "the block's pages aren't one run in memory";
            return -1;
        }
    end = phys[0] + (uint32_t)pages * 4096u;
    if (end < phys[0] || (phys[0] < 0x100000u && end > 0xA0000u) || (b->tom && end > b->tom)) {
        *why = "the block isn't in main memory the bridge serves (A0000h-FFFFFh, or above its TOM)";
        return -1;
    }
    return 0;
}
