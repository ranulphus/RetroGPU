/* agp.h - the host bridge's AGP for a card's command fetches (docs/radeon.md's AGP part: t42pro's Mobility 9600 on an
 * Intel 855PM, 2026-12-17): the bridge found and read, the AGP command on both ends, and the bridge's own GART (its
 * graphics aperture and translation table), each change kept and put back exactly. Port-neutral: PCI configuration
 * by mga_pci_read32 and mga_pci_write32 (mga/hal.h) alone, so a host test runs it on a model of the bridge and GLOS's
 * kernel could build it (its AGP API, if GLOS takes the bridge's part: docs/radeon.md).
 *
 * The facts, each from its source:
 * - Intel's 855PM MCH datasheet (252613-001, March 2003), device 0: DID 3340h; APBASE 10h (a prefetchable BAR, bits
 *   27:22 hard-wired to 0 as APSIZE says); CAPPTR 34h = E4h (a vendor capability first, then the AGP one at A0h:
 *   ACAPID A0h, AGPSTAT A4h = 1F000217h: 32 requests, sideband, fast writes, 1x/2x/4x; AGPCMD A8h: rate bits 2:0, one
 *   set, AGPEN bit 8, SBAEN bit 9, FWEN bit 4, the rest reserved); AGPM 51h bit 1 APEN, the aperture's global enable
 *   (0 at reset, set once the table is in memory); AGPCTRL B0h bit 7, the GTLB's enable, clearing it flushes the GTLB;
 *   APSIZE B4h bits 5:0 (111111b 4 MB, 111110b 8 MB, 111100b 16, 111000b 32, 110000b 64, 100000b 128, 000000b 256);
 *   ATTBASE B8h bits 31:12, the table's base, "modified only when the GTLB is disabled"; TOM C4h bits 15:4 = address
 *   bits 31:20; ERRSTS C8h (OOGF bit 4: an AGP access outside the aperture; IAAF bit 3; ITTEF bit 2: an invalid table
 *   entry), ERRCMD CAh (the same bits enable an SERR for each, PCICMD bit 8 for all of device 0). "AGP semantic cycles
 *   to DRAM are not snooped on the host bus" (1.6); AGP PIPE#/SBA cycles may target main memory outside the aperture,
 *   untranslated and unsnooped, OOGF set (4.5.2); translated addresses must not be A0000h-FFFFFh (4.3.2).
 * - FreeBSD's agp_intel.c and agp.c (BSD-2-Clause, stable/14): 0x33408086 among the 845-class bridges whose aperture
 *   is enabled by AGPM bit 1; the table's entries a page's physical address | 0x17 (agp_intel_bind_page); the TLB
 *   flushed by clearing AGPCTRL bit 7 and writing the value back (agp_intel_flush_tlb); the GTLB enabled by
 *   AGPCTRL | 0x80 on these bridges; the aperture halved when its table can't be had (agp_intel_attach); the same
 *   command to the bridge and the card, its RQ the least of both (agp_v2_enable). Read for facts only, no code copied.
 * - X.org's xf86-video-ati 6.14.6 radeon_dri.c (MIT): the AGP mode quirks by host bridge, chip and subsystem (the
 *   855PM with t42pro's own Mobility 9600, 1014:0550: "Needs AGPMode 1", Launchpad 195051); fast writes off unless
 *   asked ("will probably hard lock your machine").
 */
#ifndef MGA_AGP_H
#define MGA_AGP_H
#include "mga/types.h"

/* The AGP command's and status's bits (the PCI AGP capability: status at +4, command at +8) */
#define AGP_RATE_MASK   0x7u            /* (AGP 2.0: bit 0 1x, bit 1 2x, bit 2 4x) */
#define AGP_STAT_AGP3   0x8u            /* (AGP 3.0 mode: the rates then mean 4x and 8x; not handled here) */
#define AGP_FW          0x10u
#define AGP_ENABLE      0x100u
#define AGP_SBA         0x200u
#define AGP_RQ_SHIFT    24

/* The bridge's GART kinds this file knows */
enum { AGP_GART_NONE, AGP_GART_I8XX };  /* (I8XX: the Intel 845-class: APSIZE B4h, ATTBASE B8h, AGPCTRL B0h, AGPM 51h) */

#define AGP_GATT_BYTES     4096u        /* the table for the 4 MB aperture this file sets: 1024 entries */
#define AGP_APERTURE_BYTES (4u << 20)

/* The host bridge (0:0.0) as read, nothing written */
typedef struct {
    uint32_t id;                        /* vendor | device << 16 (0xFFFFFFFF: none answers) */
    const char *name;                   /* the table's ("Intel 855PM"), NULL: not one known */
    int gart;                           /* AGP_GART_* (NONE for an unknown bridge) */
    int direct;                         /* its datasheet lets AGP cycles reach memory outside the aperture */
    uint8_t cap;                        /* its AGP capability (0: none) */
    uint32_t status, command;           /* the capability's status and command */
    uint32_t apbase;                    /* APBASE (10h) as read */
    uint8_t apsize;                     /* APSIZE's bits 5:0 */
    uint32_t aperture, aperture_bytes;  /* the aperture's bus address and size, decoded (0: not placed, or a size
                                           APSIZE doesn't allow) */
    uint32_t attbase, agpctrl;
    uint8_t agpm;
    uint16_t pcicmd, errsts, errcmd;
    uint32_t tom;                       /* the top of low memory (TOM's bits 15:4 << 16), 0 unknown */
} agp_bridge;

/* 0:0.0 read (agp_bridge's fields; the GART's registers only for a bridge whose kind is known). Reads only. 0, or -1:
 * nothing answers there. */
int agp_bridge_read(agp_bridge *b);
/* A device's AGP capability (the list's ID 2), 0 for none. Reads only. */
uint8_t agp_find_cap(int bus, int dev, int fn);
/* APSIZE's six bits as the aperture's bytes: 0 for a combination the 845 class doesn't allow */
uint32_t agp_aperture_bytes(uint8_t apsize);
/* A table entry: the page's physical address, valid (FreeBSD's | 0x17 on every 8xx bridge) */
uint32_t agp_gatt_entry(uint32_t phys);
/* The AGP mode quirk for this card on this bridge (X.org's list): its rate, or 0 none */
int agp_quirk_rate(uint32_t bridge_id, uint32_t card_id, uint32_t card_subsys);

/* The mode chosen for a card on the bridge: the rate both have (the quirk's, or want's at most; 0 for the fastest),
 * sideband only when asked and both have it, never fast writes. why NULL when it can be had. */
typedef struct {
    int rate;                           /* 1, 2 or 4 */
    int sba;
    int quirk;                          /* the quirk's rate (0: none) */
    uint32_t bridge_cmd, card_cmd;      /* the commands to write (the card's with the request depth) */
    const char *why;
} agp_mode;
void agp_choose(const agp_bridge *b, uint32_t card_status, uint32_t card_id, uint32_t card_subsys, int want_rate,
                int want_sba, agp_mode *out);

/* What one user (a card's command processor) turned on, to put back exactly. */
typedef struct {
    agp_bridge b;
    int cbus, cdev, cfn;                /* the card */
    uint8_t ccap;                       /* its AGP capability */
    uint32_t bridge_cmd0, card_cmd0;    /* the commands as found */
    uint32_t bridge_cmd_read, card_cmd_read;    /* ... and as read back after agp_on's writes (a refusal's why) */
    int direct;                         /* (the caller's) AGP cycles outside the aperture: agp_off clears the OOGF they
                                           set (ERRSTS bit 4, write 1), if it was clear when AGP came on */
    uint16_t errsts0;                   /* ERRSTS when AGP came on (the 845 class's) */
    int agp_on;
    uint32_t apbase0, attbase0, agpctrl0, apsize_dw0, agpm_dw0;     /* the GART's registers as found (the dwords
                                                                       holding APSIZE and AGPM) */
    int gart_on;
    uint32_t aperture;                  /* the 4 MB aperture's bus address while gart_on */
} agp_state;

/* The bridge read and the card's capability found: 0, or -1 with *why (nothing written). */
int agp_begin(agp_state *s, int cbus, int cdev, int cfn, const char **why);
/* The bridge's GART on: the aperture 4 MB (its table one page, at gatt_phys, its entries already in memory), the
 * table's base, the GTLB on, the aperture enabled. Each write read back; refused anywhere (a GLOS machine's DOS
 * programs may write the AGP command alone), everything put back and -1 with *why. */
int agp_gart_on(agp_state *s, uint32_t gatt_phys, const char **why);
void agp_gart_flush(agp_state *s);      /* the GTLB flushed (the table's entries changed) */
void agp_gart_off(agp_state *s);        /* every GART register as it was */
/* AGP on at the mode: the bridge first, then the card, each read back (GLOS refuses the bridge's to any program but
 * the full-screen machine with the card or the system VM's, and while another has it): -1 with *why, both as found. */
int agp_on(agp_state *s, const agp_mode *m, const char **why);
void agp_off(agp_state *s);             /* the card's command, then the bridge's, as found (the card quiet first: the
                                           caller's); then, for the direct way, the OOGF it set cleared (a machine's
                                           write is refused: GLOS logs it, the bit stays) */
/* Direct fetches (no GART: AGP cycles to the pages' own addresses, datasheet 4.5.2) allowed for these pages: one run,
 * below the top of memory and outside A0000h-FFFFFh, and no SERR enabled for an access outside the aperture. 0, or
 * -1 with *why. */
int agp_direct_ok(const agp_bridge *b, const uint32_t *phys, int pages, const char **why);

#endif
