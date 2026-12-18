/* agpprobe.c - AGPPROBE: what AGP for the Radeon's ring would find (docs/radeon.md's AGP part, t42pro's Mobility 9600
 * on an Intel 855PM): the host bridge (0:0.0) by its ID, its AGP capability's status and command, its graphics
 * aperture (APBASE, APSIZE) and GART (ATTBASE, AGPCTRL's GTLB, AGPM's aperture enable), its top of memory and error
 * registers (an AGP access outside the aperture raises SERR only where ERRCMD and PCICMD both say so); the AGP bridge
 * (0:1.0) and its windows; the card's AGP status and command (configuration and the register mirror at 0F5Ch/0F60h)
 * and its AGP registers (AGP_BASE, AGP_BASE_2, AGP_CNTL, MC_FB_LOCATION, MC_AGP_LOCATION, AIC_CNTL, BUS_CNTL); where
 * the program runs (GLOS's API, its SYS STAT machine number, VDS), and what DGL_RADEON_AGP=1 and =direct would do
 * (hal/src/agp.c's own decoding and choice, nothing applied).
 *
 *   AGPPROBE
 *
 * Reads only: PCI configuration reads, the card's registers below 1000h read through its mapped window, GLOS's SYS
 * STAT and VDS's version call. Nothing is written to the bridge or the card. Lines AGPPROBE-CPU, -PLACE, -HOST,
 * -GART, -ERR, -BRIDGE1, -CARD, -CARDREG, -PLAN; tests "bridge", "caps", "known". */
#include "hx.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include "mga/vds.h"
#include "mga/agp.h"
#include "mga/tscclock.h"
#include <dpmi.h>
#include <stdio.h>
#include <string.h>

static volatile uint32_t *mmio;
static uint32_t rd(uint32_t off) { return mmio[off / 4]; }

static void cpu_line(void)
{
    uint32_t r[4], brand[13], max, sig;
    int i;
    __asm__ __volatile__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(1u));
    sig = r[0];
    __asm__ __volatile__("cpuid" : "=a"(max), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(0x80000000u));
    memset(brand, 0, sizeof brand);
    if (max >= 0x80000004u)
        for (i = 0; i < 3; i++)
            __asm__ __volatile__("cpuid" : "=a"(brand[4 * i]), "=b"(brand[4 * i + 1]), "=c"(brand[4 * i + 2]),
                                 "=d"(brand[4 * i + 3]) : "a"(0x80000002u + (uint32_t)i));
    hx_log("AGPPROBE-CPU signature=%08lx brand=\"%s\"", (unsigned long)sig, (const char *)brand);
}

/* GLOS's machine (SYS STAT, STAT SYSTEM: the DJGPP port's glos_machine): -1 no GLOS, 0 the system VM, else its number */
static long glos_machine(void)
{
    struct { unsigned long off; unsigned short sel; } __attribute__((packed)) entry;
    struct { unsigned size, kind, buffer, room, length, count; } q;
    static unsigned char buf[1024];
    unsigned char failed;
    unsigned a = TSC_GLOS_SYS_STAT, b = (unsigned)&q, c = 0, d = 0;
    __dpmi_paddr p;
    if (__dpmi_get_vendor_specific_api_entry_point("GLOS", &p) != 0)
        return -1;
    entry.off = p.offset32;
    entry.sel = p.selector;
    memset(buf, 0, sizeof buf);
    q.size = sizeof q, q.kind = TSC_GLOS_STAT_SYSTEM, q.buffer = (unsigned)buf, q.room = sizeof buf;
    q.length = q.count = 0;
    __asm__ __volatile__("lcall *%[e]\n\tsetc %[f]"
                         : "+a"(a), "+b"(b), "+c"(c), "+d"(d), [f] "=m"(failed)
                         : [e] "m"(entry)
                         : "esi", "edi", "cc", "memory");
    return failed ? 0 : (long)tsc_glos_machine(buf, q.length);
}

static const char *rates(uint32_t st)
{
    static char s[4][16];
    static int k;
    char *o = s[k++ & 3];
    sprintf(o, "%s%s%s%s", (st & 1u) ? "1x " : "", (st & 2u) ? "2x " : "", (st & 4u) ? "4x" : "",
            (st & AGP_STAT_AGP3) ? " (AGP3)" : "");
    return o;
}

int main(int argc, char **argv)
{
    agp_bridge b;
    agp_mode m;
    int bus, dev, found = 0, cb = 0, cd = 0;
    uint8_t ccap = 0;
    uint32_t cid = 0, csub = 0, cstat = 0, ccmd = 0, bar2 = 0;
    long mach;
    hx_init(1, argv, "agpprobe");
    (void)argc;
    cpu_line();
    mach = glos_machine();
    hx_log("AGPPROBE-PLACE glos=%s machine=%ld vds=%d (a GLOS machine: VDS present, the bridge's AGP command lent to the "
           "full-screen one with the card, its GART registers not)", mach < 0 ? "no" : "yes", mach < 0 ? 0L : mach,
           vds_present());

    if (agp_bridge_read(&b) != 0) {
        hx_test("bridge", 0, "nothing answers at 0:0.0");
        hx_done(1);
    }
    hx_test("bridge", 1, "0:0.0 %04lx:%04lx %s", (unsigned long)(b.id & 0xFFFFu), (unsigned long)(b.id >> 16),
            b.name ? b.name : "(not one this layer knows)");
    hx_log("AGPPROBE-HOST id=%04lx:%04lx rev=%02lx subsys=%08lx pcicmd=%04x pcists=%04lx capptr=%02lx agpcap=%02x "
           "capid=%08lx status=%08lx (%s, rq %lu%s%s) command=%08lx (%s)", (unsigned long)(b.id & 0xFFFFu),
           (unsigned long)(b.id >> 16), (unsigned long)(mga_pci_read32(0, 0, 0, 8) & 0xFFu),
           (unsigned long)mga_pci_read32(0, 0, 0, 0x2C), b.pcicmd, (unsigned long)(mga_pci_read32(0, 0, 0, 4) >> 16),
           (unsigned long)(mga_pci_read32(0, 0, 0, 0x34) & 0xFFu), b.cap,
           (unsigned long)(b.cap ? mga_pci_read32(0, 0, 0, b.cap) : 0u), (unsigned long)b.status, rates(b.status),
           (unsigned long)((b.status >> 24) + 1u), (b.status & AGP_SBA) ? ", sideband" : "",
           (b.status & AGP_FW) ? ", fast writes" : "", (unsigned long)b.command,
           (b.command & AGP_ENABLE) ? "AGP on" : "AGP off");
    {   /* (the capability list, every entry: the 855PM's starts with a vendor's at E4h) */
        char line[200];
        int len = sprintf(line, "AGPPROBE-HOST caps"), k;
        uint32_t cap = (mga_pci_read32(0, 0, 0, 4) >> 16) & 0x10u ? mga_pci_read32(0, 0, 0, 0x34) & 0xFCu : 0u;
        for (k = 0; k < 12 && cap >= 0x40u; k++) {
            uint32_t v = mga_pci_read32(0, 0, 0, (int)cap);
            len += sprintf(line + len, " %02lx:id%02lx", (unsigned long)cap, (unsigned long)(v & 0xFFu));
            cap = (v >> 8) & 0xFCu;
        }
        hx_log("%s", line);
    }
    if (b.gart == AGP_GART_I8XX) {
        hx_log("AGPPROBE-GART apbase=%08lx apsize=%02x (%lu MB) aperture=%08lx-%08lx attbase=%08lx agpctrl=%08lx (gtlb %s) "
               "agpm=%02x (aperture %s) amtt=%02lx lptt=%02lx", (unsigned long)b.apbase, b.apsize,
               (unsigned long)(b.aperture_bytes >> 20), (unsigned long)b.aperture,
               (unsigned long)(b.aperture_bytes ? b.aperture + b.aperture_bytes - 1u : 0u), (unsigned long)b.attbase,
               (unsigned long)b.agpctrl, (b.agpctrl & 0x80u) ? "on" : "off", b.agpm, (b.agpm & 2u) ? "enabled" : "off",
               (unsigned long)(mga_pci_read32(0, 0, 0, 0xBC) & 0xFFu),
               (unsigned long)((mga_pci_read32(0, 0, 0, 0xBC) >> 8) & 0xFFu));
        hx_log("AGPPROBE-ERR tom=%04lx (%lu MB) mchcfg=%04lx errsts=%04x (oogf %d iaaf %d ittef %d) errcmd=%04x "
               "(serr: outside %d, invalid %d, entry %d) serr-enable=%d",
               (unsigned long)(mga_pci_read32(0, 0, 0, 0xC4) & 0xFFFFu), (unsigned long)(b.tom >> 20),
               (unsigned long)(mga_pci_read32(0, 0, 0, 0xC4) >> 16), b.errsts, (b.errsts >> 4) & 1, (b.errsts >> 3) & 1,
               (b.errsts >> 2) & 1, b.errcmd, (b.errcmd >> 4) & 1, (b.errcmd >> 3) & 1, (b.errcmd >> 2) & 1,
               (b.pcicmd >> 8) & 1);
    } else
        hx_log("AGPPROBE-GART apbase=%08lx: the GART's registers not read (a bridge this layer doesn't know)",
               (unsigned long)b.apbase);
    {   /* the AGP bridge (0:1.0: the 855PM's virtual PCI-to-PCI bridge, 8086:3341): its buses and windows */
        const uint32_t id1 = mga_pci_read32(0, 1, 0, 0);
        if (id1 != 0xFFFFFFFFu && id1)
            hx_log("AGPPROBE-BRIDGE1 id=%04lx:%04lx cmd=%04lx buses=%06lx mem=%08lx pmem=%08lx bctrl=%04lx",
                   (unsigned long)(id1 & 0xFFFFu), (unsigned long)(id1 >> 16),
                   (unsigned long)(mga_pci_read32(0, 1, 0, 4) & 0xFFFFu),
                   (unsigned long)(mga_pci_read32(0, 1, 0, 0x18) & 0xFFFFFFu), (unsigned long)mga_pci_read32(0, 1, 0, 0x20),
                   (unsigned long)mga_pci_read32(0, 1, 0, 0x24), (unsigned long)(mga_pci_read32(0, 1, 0, 0x3C) >> 16));
        else
            hx_log("AGPPROBE-BRIDGE1 none at 0:1.0");
    }

    for (bus = 0; bus < 8 && !found; bus++)       /* (the AGP card behind the AGP bridge: bus 1 on t42pro) */
        for (dev = 0; dev < 32 && !found; dev++) {
            const uint32_t id = mga_pci_read32(bus, dev, 0, 0);
            if ((id & 0xFFFFu) == 0x1002u && (mga_pci_read32(bus, dev, 0, 8) >> 16) == 0x0300u)
                found = 1, cb = bus, cd = dev, cid = id;
        }
    if (found) {
        ccap = agp_find_cap(cb, cd, 0);
        csub = mga_pci_read32(cb, cd, 0, 0x2C);
        cstat = ccap ? mga_pci_read32(cb, cd, 0, ccap + 4) : 0u;
        ccmd = ccap ? mga_pci_read32(cb, cd, 0, ccap + 8) : 0u;
        bar2 = mga_pci_read32(cb, cd, 0, 0x18);
        hx_log("AGPPROBE-CARD at %d:%d id=%04lx:%04lx subsys=%04lx:%04lx pcicmd=%04lx agpcap=%02x status=%08lx (%s, rq %lu%s%s) "
               "command=%08lx (%s) bar2=%08lx", cb, cd, (unsigned long)(cid & 0xFFFFu), (unsigned long)(cid >> 16),
               (unsigned long)(csub & 0xFFFFu), (unsigned long)(csub >> 16),
               (unsigned long)(mga_pci_read32(cb, cd, 0, 4) & 0xFFFFu), ccap, (unsigned long)cstat, rates(cstat),
               (unsigned long)((cstat >> 24) + 1u), (cstat & AGP_SBA) ? ", sideband" : "", (cstat & AGP_FW) ? ", fast writes" : "",
               (unsigned long)ccmd, (ccmd & AGP_ENABLE) ? "AGP on" : "AGP off", (unsigned long)bar2);
        if ((mmio = (volatile uint32_t *)sys_map_phys(bar2 & ~0xFu, 0x8000u)) != NULL) {
            hx_log("AGPPROBE-CARDREG agp_base=%08lx agp_base_2=%08lx agp_cntl=%08lx mc_fb_location=%08lx "
                   "mc_agp_location=%08lx aic_cntl=%08lx bus_cntl=%08lx agp_status_mirror=%08lx agp_command_mirror=%08lx "
                   "config_aper_size=%08lx rbbm_status=%08lx", (unsigned long)rd(0x170), (unsigned long)rd(0x15C),
                   (unsigned long)rd(0x174), (unsigned long)rd(0x148), (unsigned long)rd(0x14C), (unsigned long)rd(0x1D0),
                   (unsigned long)rd(0x30), (unsigned long)rd(0xF5C), (unsigned long)rd(0xF60), (unsigned long)rd(0x108),
                   (unsigned long)rd(0xE40));
            sys_unmap_phys((void *)mmio, 0x8000u);
        } else
            hx_log("AGPPROBE-CARDREG the registers (BAR2 %08lx) not mapped", (unsigned long)bar2);
    } else
        hx_log("AGPPROBE-CARD no ATI display device on buses 0-7");
    hx_test("caps", b.cap && ccap, "AGP capability: bridge %02x, card %02x", b.cap, ccap);
    hx_test("known", b.name != NULL, "the bridge %s", b.name ? b.name : "unknown to hal/src/agp.c");

    /* What DGL_RADEON_AGP would do, decided as radeon_cp_init would (agp_choose), nothing applied */
    agp_choose(&b, cstat, cid, csub, 0, 0, &m);
    if (m.why)
        hx_log("AGPPROBE-PLAN refused: %s", m.why);
    else
        hx_log("AGPPROBE-PLAN rate %dx (quirk %dx; both %s) sideband %s bridge_cmd=%08lx card_cmd=%08lx; gart: %s; "
               "direct: %s%s", m.rate, m.quirk, rates(b.status & cstat), (b.status & cstat & AGP_SBA) ? "possible" : "no",
               (unsigned long)m.bridge_cmd, (unsigned long)m.card_cmd,
               b.gart != AGP_GART_I8XX ? "no (bridge unknown)" : !b.aperture ? "no (aperture unplaced)"
               : mach > 0 ? "refused in a machine today (GLOS lends the AGP command alone)" : "the aperture made 4 MB at its base",
               !b.direct ? "no (bridge unknown)" : ((b.pcicmd & 0x100u) && (b.errcmd & 0x18u)) ? "no (SERR on an access "
               "outside the aperture)" : "possible (a contiguous block)",
               (b.command & AGP_ENABLE) ? "; AGP is ON at the bridge already: both refused" : "");
    hx_done(0);
}
