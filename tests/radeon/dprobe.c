/* dprobe.c - the ATI Radeon 7000 / VE's first step (RD0, docs/radeon.md): find the chip on PCI, read its windows
 * and its AGP capability, its configuration, memory, CRTC, engine and command processor registers through the
 * register window (BAR2, 64 KB), a few PLLs through the clock index, the video BIOS's signature and name, and list
 * every VBE mode its BIOS offers (DPROBE-MODE lines, unfiltered). RPROBE (tests/rage/rprobe.c), from which it is
 * made.
 *
 *   DPROBE [nopll | pll]
 *   DPROBE marker              the card-dead marker's 16 bytes alone (DPROBE-MARKER), nothing else read or written
 *
 * marker: the four words DOS-GL's radeon_mark_dead writes for GLOS when it gives up on a stuck engine (chip.c: BAR 0 +
 * CONFIG_MEMSIZE - 16: "DGLD", "RADE", the reason, zlib's CRC-32 of the first 12 bytes), read through a mapping of the
 * memory's last page; whether they are a marker, and its CRC. Test "marker" passes when there is none.
 *
 * Reads only, with one exception: the PLL registers are read through CLOCK_CNTL_INDEX (an index write selects one,
 * with the write-enable bit clear), and the index the BIOS left there is put back at the end. After every PLL
 * access 5 ms pass: on the RV100, RS100 and RS200 "the chip could hang on a subsequent access" otherwise (X.org's
 * RADEONPllErrataAfterData, CHIP_ERRATA_PLL_DELAY). nopll: no PLL reads at all. A chip of a later family (the
 * R300's: bench F's X550, RX0 of the X550 plan) has its PLLs read only when asked (pll): its errata aren't the
 * R100's, and the probe then writes nothing at all.
 *
 * Lines: DPROBE-PCI, DPROBE-AGP, DPROBE-REG, DPROBE-MEM, DPROBE-CRTC, DPROBE-CP, DPROBE-PLL, DPROBE-BIOS,
 * DPROBE-CLK, DPROBE-CLK-REG, DPROBE-VBE, DPROBE-MODE; tests "pci", "regs", "bios", "vbe". Register offsets are
 * X.org's xf86-video-ati driver's (MIT: radeon_reg.h), printed raw beside each reading for RD0 to confirm.
 * DPROBE-CLK (the fleet session's clock reader, radeon/clk.h): the engine's, the memory's and the pixel clock in MHz
 * from the PLLs DPROBE-PLL read, at the BIOS PLL table's references, beside the clocks that table gives; only where
 * the PLLs were read (the R100 family and the RV280 by default; an AVIVO chip, the R500's, has none of these). */
#include "hx.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include "radeon/clk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ATI_VENDOR 0x1002

/* The register window's offsets (radeon_reg.h). */
#define RADEON_CLOCK_CNTL_INDEX   0x0008
#define RADEON_CLOCK_CNTL_DATA    0x000C
#define RADEON_BIOS_0_SCRATCH     0x0010
#define RADEON_BUS_CNTL           0x0030
#define RADEON_GEN_INT_CNTL       0x0040
#define RADEON_GEN_INT_STATUS     0x0044
#define RADEON_CRTC_GEN_CNTL      0x0050
#define RADEON_CRTC_EXT_CNTL      0x0054
#define RADEON_DAC_CNTL           0x0058
#define RADEON_CONFIG_CNTL        0x00E0
#define RADEON_CONFIG_XSTRAP      0x00E4
#define RADEON_CONFIG_BONDS       0x00E8
#define RADEON_RBBM_SOFT_RESET    0x00F0
#define RADEON_SURFACE_CNTL       0x0B00     /* (and SURFACEn_INFO, LOWER, UPPER at 0x0B0C, 0x0B04, 0x0B08 + 16n) */
#define RADEON_SURFACE0_LOWER_BOUND 0x0B04
#define RADEON_SURFACE0_UPPER_BOUND 0x0B08
#define RADEON_SURFACE0_INFO      0x0B0C
#define RADEON_CONFIG_MEMSIZE     0x00F8
#define RADEON_CONFIG_APER_0_BASE 0x0100
#define RADEON_CONFIG_APER_1_BASE 0x0104
#define RADEON_CONFIG_APER_SIZE   0x0108
#define RADEON_CONFIG_REG_1_BASE  0x010C
#define RADEON_CONFIG_REG_APER_SIZE 0x0110
#define RADEON_HOST_PATH_CNTL     0x0130
#define RADEON_MEM_CNTL           0x0140
#define RADEON_MC_FB_LOCATION     0x0148
#define RADEON_MC_AGP_LOCATION    0x014C
#define RADEON_MEM_SDRAM_MODE_REG 0x0158
#define RADEON_AGP_BASE           0x0170
#define RADEON_AGP_CNTL           0x0174
#define RADEON_AIC_CNTL           0x01D0
#define RADEON_CRTC_H_TOTAL_DISP  0x0200
#define RADEON_CRTC_V_TOTAL_DISP  0x0208
#define RADEON_CRTC_OFFSET        0x0224
#define RADEON_CRTC_OFFSET_CNTL   0x0228
#define RADEON_CRTC_PITCH         0x022C
#define RADEON_DISPLAY_BASE_ADDR  0x023C
#define RADEON_CP_RB_CNTL         0x0704
#define RADEON_CP_CSQ_CNTL        0x0740
#define RADEON_CP_CSQ_STAT        0x07F8
#define RADEON_RBBM_STATUS        0x0E40
#define RADEON_SE_CNTL_STATUS     0x2140
#define RADEON_RB3D_DSTCACHE_CTLSTAT 0x325C
#define RADEON_MMIO_BYTES         0x10000u

/* (xf86-video-ati's chip list: the R100 family's device IDs) */
static const char *radeon_name(uint16_t id)
{
    switch (id) {
    case 0x5159: return "Radeon RV100 QY (7000/VE)";
    case 0x515A: return "Radeon RV100 QZ (7000/VE)";
    case 0x5144: case 0x5145: case 0x5146: case 0x5147: return "Radeon R100 (QD-QG)";
    case 0x5157: return "Radeon RV200 QW (7500)";
    case 0x5158: return "Radeon RV200 QX (7500)";
    case 0x4C59: case 0x4C5A: return "Radeon Mobility M6";
    case 0x4C57: case 0x4C58: return "Radeon Mobility M7";
    case 0x4136: case 0x4336: return "Radeon IGP 320 (RS100)";
    case 0x4137: case 0x4337: case 0x4237: case 0x4437: return "Radeon IGP 330/340/350 (RS200)";
    /* (the R200 family's RV280, Mesa 7.11's r200_pci_ids.h: the P3's 9200 since 2026-12-04; the R200 plan's R2-0) */
    case 0x5960: return "Radeon RV280 (9250)";
    case 0x5961: case 0x5962: return "Radeon RV280 (9200)";
    case 0x5964: return "Radeon RV280 (9200 SE)";
    case 0x5965: case 0x4C6E: return "FireMV 2200 (RV280)";
    case 0x5C61: case 0x5C63: return "Radeon Mobility 9200 (M9+, RV280)";
    /* (the R300 family's AGP RV350, as hal/src/radeon/chip.c since D6-0: the 9600s and the mobility parts; the
     * nc6000's is a 4E50, 32 MB, 2026-12-07) */
    case 0x4150: case 0x4151: case 0x4152: case 0x4155: return "Radeon RV350 (9600)";
    case 0x4153: return "Radeon RV350 (9550)";
    case 0x4154: case 0x4156: return "FireGL T2 (RV350)";
    case 0x4E50: case 0x4E51: case 0x4E53: return "Radeon Mobility 9600 (M10, RV350)";
    case 0x4E52: case 0x4E56: return "Radeon Mobility 9500/9600 (M11, RV350)";
    case 0x4E54: return "FireGL Mobility T2 (M10, RV350)";
    /* (the R300 family's PCIe RV370 and RV380, by xf86-video-ati's list: X300, X550, X600, X1050) */
    case 0x5B60: case 0x5B62: case 0x5B63: case 0x5B64: case 0x5B65: return "Radeon RV370 (X300/X550/X1050)";
    case 0x3E50: case 0x3E54: return "Radeon RV380 (X600)";
    /* (the R400 family's PCIe RV410, by xf86-video-ati's list: X700, FireGL V5000; bench H's X700 Pro) */
    case 0x5E48: case 0x5E4A: case 0x5E4B: case 0x5E4C: case 0x5E4D: case 0x5E4F: return "Radeon RV410 (X700)";
    case 0x71C0: case 0x71C2: case 0x71C3: case 0x71C4: case 0x71C5: case 0x71C6: case 0x71C7: case 0x71CD:
    case 0x71CE: case 0x71D2: case 0x71D4: case 0x71D5: case 0x71D6: case 0x71DA: case 0x71DE:
        return "Radeon RV530 (X1600/X1650)";    /* (xf86-video-ati's ati_pciids_gen.h; the R500 plan's R5-0) */
    default: return "not a Radeon known here";
    }
}

static uint8_t *vbuf;
static uint16_t vseg;

static int vbe(sys_rmregs *r)
{
    if (sys_rm_int(0x10, r) < 0)
        return -1;
    return (r->eax & 0xFFFF) == 0x004F ? 0 : -1;
}

static const char *far_str(const uint8_t *p, char *out, int n)
{
    uint16_t off = (uint16_t)(p[0] | (p[1] << 8)), seg = (uint16_t)(p[2] | (p[3] << 8));
    const char *s = (seg || off) ? (const char *)sys_real_ptr(seg, off) : NULL;
    int i = 0;
    if (s)
        for (; i < n - 1 && s[i] && s[i] >= 32 && s[i] < 127; i++)
            out[i] = s[i];
    out[i] = 0;
    return out;
}

static volatile uint32_t *mmio;
static uint32_t rd(uint32_t off) { return mmio[off / 4]; }

/* A PLL register through the clock index (radeon_driver.c's INPLL: the index's low 6 bits, PLL_WR_EN clear), with
 * both chips' errata: the RV200's two dummy reads after the index (RADEONPllErrataAfterIndex: else the read can
 * return garbage), the RV100's 5 ms after the data (RADEONPllErrataAfterData). Both kept for every chip: a probe
 * doesn't yet know which it has, and neither hurts the other. */
static uint32_t rd_pll(int idx)
{
    uint32_t v;
    ((volatile uint8_t *)mmio)[RADEON_CLOCK_CNTL_INDEX] = (uint8_t)(idx & 0x3F);
    (void)rd(RADEON_CLOCK_CNTL_DATA);
    (void)rd(0x0050);                   /* (CRTC_GEN_CNTL) */
    v = rd(RADEON_CLOCK_CNTL_DATA);
    sys_delay_us(5000);
    return v;
}

static unsigned rom16(const uint8_t *rom, unsigned off) { return (unsigned)(rom[off] | (rom[off + 1] << 8)); }

static uint32_t plls[0x40];                    /* (DPROBE-PLL's readings, for DPROBE-CLK) */
static int plls_read;

static unsigned long mhz_i(uint32_t khz) { return (unsigned long)(khz / 1000u); }
static unsigned long mhz_f(uint32_t khz) { return (unsigned long)(khz % 1000u); }

/* DPROBE-CLK: SCLK (M_SPLL_REF_FB_DIV 0x0A, SCLK_CNTL 0x0D), MCLK (0x0A, MCLK_CNTL 0x12) and the pixel clock
 * (PPLL_REF_DIV 0x03, the PPLL_DIV the clock index selected: its bits 9:8) at the BIOS's references (27 MHz where
 * its PLL table can't be read: every R100 and R200 card seen so far), beside the BIOS's own SCLK and MCLK. r300: the
 * R300 family's PPLL_REF_DIV layout. */
static void clk_line(const uint8_t *rom, uint32_t len, uint32_t idx, int r300)
{
    struct radeon_clk_bios b;
    const int have = radeon_clk_bios(rom, len, &b) == 0;
    const uint32_t sref = have && b.spll_ref_10khz ? b.spll_ref_10khz : 2700u;
    const uint32_t mref = have && b.mpll_ref_10khz ? b.mpll_ref_10khz : 2700u;
    const uint32_t pref = have && b.ppll_ref_10khz ? b.ppll_ref_10khz : 2700u, sel = (idx >> 8) & 3u;
    const uint32_t sclk = radeon_clk_sclk_khz(plls[0x0A], plls[0x0D], sref);
    const uint32_t mclk = radeon_clk_mclk_khz(plls[0x0A], plls[0x12], mref);
    const uint32_t pclk = radeon_clk_pclk_khz(plls[0x03], plls[0x04 + sel], pref, r300);
    hx_log("DPROBE-CLK sclk_mhz=%lu.%03lu mclk_mhz=%lu.%03lu pclk_mhz=%lu.%03lu bios_sclk_mhz=%lu.%03lu "
           "bios_mclk_mhz=%lu.%03lu ref_mhz=%lu.%02lu ref_from=%s", mhz_i(sclk), mhz_f(sclk), mhz_i(mclk), mhz_f(mclk),
           mhz_i(pclk), mhz_f(pclk), mhz_i(have ? b.sclk_10khz * 10u : 0u), mhz_f(have ? b.sclk_10khz * 10u : 0u),
           mhz_i(have ? b.mclk_10khz * 10u : 0u), mhz_f(have ? b.mclk_10khz * 10u : 0u), (unsigned long)(mref / 100u),
           (unsigned long)(mref % 100u), have ? "bios" : "default");
    hx_log("DPROBE-CLK-REG m_spll_ref_fb_div=%08lx ref_div=%lu mpll_fb=%lu spll_fb=%lu sclk_cntl=%08lx sclk_div=%u "
           "mclk_cntl=%08lx mclk_div=%u ppll_ref_div=%08lx ppll_div_sel=%lu ppll_div=%08lx vclk_ecp_cntl=%08lx",
           (unsigned long)plls[0x0A], (unsigned long)(plls[0x0A] & 0xFFu), (unsigned long)((plls[0x0A] >> 8) & 0xFFu),
           (unsigned long)((plls[0x0A] >> 16) & 0xFFu), (unsigned long)plls[0x0D], radeon_clk_src_div(plls[0x0D]),
           (unsigned long)plls[0x12], radeon_clk_src_div(plls[0x12]), (unsigned long)plls[0x03], (unsigned long)sel,
           (unsigned long)plls[0x04 + sel], (unsigned long)plls[0x08]);
}

/* The CPU's brand string (CPUID 0x80000002-4) and family/model/stepping: the bench's machine name (the owner names the
 * PCs by machine, 2026-12-01) */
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
    hx_log("DPROBE-CPU signature=%08lx family=%lu model=%lu stepping=%lu brand=\"%s\"", (unsigned long)sig,
           (unsigned long)(((sig >> 8) & 15u) + ((sig >> 20) & 255u)), (unsigned long)(((sig >> 4) & 15u) | ((sig >> 12) & 0xF0u)),
           (unsigned long)(sig & 15u), (const char *)brand);
}

/* The R500 family (the X1650 Pro's RV530: ~/bench-archive/radeon-src/notes/r500.md; Linux's rv515/r520, X.org's AVIVO
 * code, MIT): the BARs raw, the memory's size, the memory controller's registers through MC_IND (index 0x70: the one
 * kind of write here, 0x7F0000 | the register, then 0 again, as Linux and X.org read them), the pipes, the PLLs 0x0D
 * and 0x0F, the CP's state, and both AVIVO display controllers (D1 at 0x6000, D2 at 0x6800); with "modeset", again after
 * a VBE 640x480x16 mode set, with D1CRTC_STATUS's vertical blank (0x609C bit 0) and port 3DA's bit 3 counted for 100 ms,
 * then text mode. */
static uint32_t rd_mc(uint32_t reg)
{
    uint32_t v;
    mmio[0x70 / 4] = 0x7F0000u | reg;
    (void)rd(0x70);
    v = rd(0x74);
    mmio[0x70 / 4] = 0;
    return v;
}

static void avivo_lines(const char *when)
{
    int c;
    for (c = 0; c < 2; c++) {
        const uint32_t o = c ? 0x800u : 0u;
        hx_log("DPROBE-AVIVO %s d%d crtc_control=%08lx grph_enable=%08lx grph_control=%08lx primary=%08lx pitch=%08lx "
               "update=%08lx flip_control=%08lx master_update_mode=%08lx cur_control=%08lx crtc_status=%08lx "
               "viewport_start=%08lx desktop_height=%08lx", when, c + 1, (unsigned long)rd(0x6080 + o),
               (unsigned long)rd(0x6100 + o), (unsigned long)rd(0x6104 + o), (unsigned long)rd(0x6110 + o),
               (unsigned long)rd(0x6120 + o), (unsigned long)rd(0x6144 + o), (unsigned long)rd(0x6148 + o),
               (unsigned long)rd(0x60E4 + o), (unsigned long)rd(0x6400 + o), (unsigned long)rd(0x609C + o),
               (unsigned long)rd(0x6580 + o), (unsigned long)rd(0x652C + o));
    }
    hx_log("DPROBE-AVIVO %s vga_control d1=%08lx d2=%08lx vga_render_control=%08lx legacy_148=%08lx legacy_14c=%08lx",
           when, (unsigned long)rd(0x330), (unsigned long)rd(0x338), (unsigned long)rd(0x300), (unsigned long)rd(0x148),
           (unsigned long)rd(0x14C));
}

static void r500_lines(int bx, int dx, int modeset)
{
    hx_log("DPROBE-R500 bars 10=%08lx 14=%08lx 18=%08lx 1c=%08lx 20=%08lx 24=%08lx",
           (unsigned long)mga_pci_read32(bx, dx, 0, 0x10), (unsigned long)mga_pci_read32(bx, dx, 0, 0x14), (unsigned long)mga_pci_read32(bx, dx, 0, 0x18),
           (unsigned long)mga_pci_read32(bx, dx, 0, 0x1C), (unsigned long)mga_pci_read32(bx, dx, 0, 0x20),
           (unsigned long)mga_pci_read32(bx, dx, 0, 0x24));
    hx_log("DPROBE-R500 memsize=%08lx aper_size=%08lx host_path_cntl=%08lx hdp_fb_location=%08lx mc_status=%08lx "
           "mc_fb_location=%08lx mc_agp_location=%08lx mc_cntl0=%08lx", (unsigned long)rd(0xF8),
           (unsigned long)rd(0x108), (unsigned long)rd(0x130), (unsigned long)rd(0x134), (unsigned long)rd_mc(0x00),
           (unsigned long)rd_mc(0x04), (unsigned long)rd_mc(0x05), (unsigned long)rd_mc(0x08));
    hx_log("DPROBE-R500 gb_pipe_select=%08lx gb_tile_config=%08lx dst_pipe_config=%08lx rbbm_status=%08lx "
           "cp_csq_cntl=%08lx pll_0d=%08lx pll_0f=%08lx", (unsigned long)rd(0x402C), (unsigned long)rd(0x4018),
           (unsigned long)rd(0x170C), (unsigned long)rd(RADEON_RBBM_STATUS), (unsigned long)rd(RADEON_CP_CSQ_CNTL),
           (unsigned long)rd_pll(0x0D), (unsigned long)rd_pll(0x0F));
    avivo_lines("before");
    if (modeset) {
        mga_vbe_mode m;
        int pitch_px = 0, vb = -1, rt = -1, nvb = 0, nrt = 0, both = 0;
        uint32_t t0;
        if (vbe_find_mode(640, 480, 16, &m) != 0 || vbe_set_mode(&m, 0, &pitch_px) != 0) {
            hx_log("DPROBE-R500 no 640x480x16 mode");
            return;
        }
        avivo_lines("after-4f02");
        t0 = sys_time_us();
        while ((uint32_t)(sys_time_us() - t0) < 100000u) {
            const int v = (int)(rd(0x609C) & 1u), r = (sys_inb(0x3DA) & 8) != 0;
            if (vb >= 0 && v != vb) nvb++;
            if (rt >= 0 && r != rt) nrt++;
            both += v && r;
            vb = v, rt = r;
        }
        vbe_set_text_mode();
        hx_log("DPROBE-R500 mode %03x pitch_px=%d: 100 ms, D1CRTC_STATUS vblank changes %d, 3DA retrace changes %d, "
               "samples with both %d", m.mode, pitch_px, nvb, nrt, both);
    }
}

/* DPROBE marker: the card-dead marker's words (chip.c's radeon_dead_marker_off and radeon_mark_dead), read only */
static void marker_line(uint32_t bar0)
{
    const uint32_t m = rd(RADEON_CONFIG_MEMSIZE) & 0x1FFFFFFFu;
    volatile const uint32_t *pg;
    uint32_t w[4], crc = 0xFFFFFFFFu;
    int i, k, is;
    if (m < (1u << 20) || m > (256u << 20)) {
        hx_test("marker", 1, "CONFIG_MEMSIZE %08lx: no marker place (1-256 MB)", (unsigned long)m);
        return;
    }
    pg = (volatile const uint32_t *)sys_map_phys((bar0 & ~0xFu) + m - 4096u, 4096u);
    if (!pg) {
        hx_test("marker", 0, "the memory's last page at %08lx not mapped", (unsigned long)((bar0 & ~0xFu) + m - 4096u));
        return;
    }
    for (i = 0; i < 4; i++)
        w[i] = pg[(4096u - 16u) / 4u + (uint32_t)i];
    for (i = 0; i < 12; i++) {
        crc ^= (w[i / 4] >> (8 * (i % 4))) & 0xFFu;
        for (k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    crc ^= 0xFFFFFFFFu;
    is = w[0] == 0x444C4744u && w[1] == 0x45444152u;
    hx_log("DPROBE-MARKER at=+0x%08lx words=%08lx %08lx %08lx %08lx (\"%c%c%c%c%c%c%c%c\") %s reason=%lu crc %s",
           (unsigned long)(m - 16u), (unsigned long)w[0], (unsigned long)w[1], (unsigned long)w[2], (unsigned long)w[3],
           (int)(w[0] & 0x7F) >= 32 ? (int)(w[0] & 0x7F) : '.', (int)(w[0] >> 8 & 0x7F) >= 32 ? (int)(w[0] >> 8 & 0x7F) : '.',
           (int)(w[0] >> 16 & 0x7F) >= 32 ? (int)(w[0] >> 16 & 0x7F) : '.', (int)(w[0] >> 24 & 0x7F) >= 32 ? (int)(w[0] >> 24 & 0x7F) : '.',
           (int)(w[1] & 0x7F) >= 32 ? (int)(w[1] & 0x7F) : '.', (int)(w[1] >> 8 & 0x7F) >= 32 ? (int)(w[1] >> 8 & 0x7F) : '.',
           (int)(w[1] >> 16 & 0x7F) >= 32 ? (int)(w[1] >> 16 & 0x7F) : '.', (int)(w[1] >> 24 & 0x7F) >= 32 ? (int)(w[1] >> 24 & 0x7F) : '.',
           is ? "a DOS-GL card-dead marker" : "no marker", (unsigned long)w[2],
           crc == w[3] ? "matches" : "differs");
    hx_test("marker", !is, is ? "the card marked dead (reason %lu, crc %s)" : "no card-dead marker", (unsigned long)w[2],
            crc == w[3] ? "matches" : "differs");
}

int main(int argc, char **argv)
{
    int bus, dev, found = 0, bx = 0, dx = 0, i, n = 0, nopll = 0, modeset = 0, marker = 0;
    unsigned rom_at = 0;
    uint16_t did = 0, list[160];
    uint32_t bar0, bar1, bar2, cmd, idx_was = 0;
    sys_rmregs r;
    char oem[64], vend[64], prod[64];

    for (i = 1; i < argc; i++)
        if (!strcmp(argv[i], "marker"))
            marker = 1;
        else if (!strcmp(argv[i], "nopll"))
            nopll = 1;
        else if (!strcmp(argv[i], "pll"))
            nopll = -1;
        else if (!strcmp(argv[i], "modeset"))
            modeset = 1;                        /* (R500: a VBE mode set and the AVIVO registers after it) */
        else if (!strncmp(argv[i], "rom=", 4))  /* (rom=HEX: 256 bytes of the video BIOS's shadow from HEX - 64, for a
                                                 * place a program was stopped at: the R200 plan's R2-4) */
            rom_at = (unsigned)strtoul(argv[i] + 4, NULL, 16);
    hx_init(1, argv, "dprobe");                 /* (its own arguments only) */
    if (rom_at) {
        const uint8_t *rom = (const uint8_t *)sys_real_ptr(0xC000, 0);
        unsigned a, k, from = rom_at >= 64u ? rom_at - 64u : 0u;
        for (a = from; rom && a < from + 256u && a + 16u <= 0x10000u; a += 16u) {
            char line[80];
            int len = sprintf(line, "DPROBE-ROM c000:%04x", a);
            for (k = 0; k < 16u; k++)
                len += sprintf(line + len, " %02x", rom[a + k]);
            hx_log("%s", line);
        }
    }
    cpu_line();
    for (bus = 0; bus < 8 && !found; bus++)       /* (an AGP card sits behind the AGP bridge, bus 1; a PCIe one
                                                     behind its root port, wherever the BIOS numbered it) */
        for (dev = 0; dev < 32 && !found; dev++) {
            uint32_t id = mga_pci_read32(bus, dev, 0, 0);
            uint32_t cls = mga_pci_read32(bus, dev, 0, 0x08) >> 16;
            if ((id & 0xFFFF) == ATI_VENDOR && cls == 0x0300) {
                found = 1;
                bx = bus;
                dx = dev;
                did = (uint16_t)(id >> 16);
            }
        }
    hx_test("pci", found, "ATI display device on PCI");
    if (!found)
        hx_done(1);
    cmd = mga_pci_read32(bx, dx, 0, 0x04);
    bar0 = mga_pci_read32(bx, dx, 0, 0x10);
    bar1 = mga_pci_read32(bx, dx, 0, 0x14);
    bar2 = mga_pci_read32(bx, dx, 0, 0x18);
    hx_log("DPROBE-PCI bus=%d dev=%d id=1002:%04x (%s) rev=%02x cmd=%04x status=%04x bar0=%08x bar1=%08x bar2=%08x "
           "rom=%08x subsys=%08x irq=%u", bx, dx, did, radeon_name(did),
           (unsigned)(mga_pci_read32(bx, dx, 0, 0x08) & 0xFF), (unsigned)(cmd & 0xFFFF), (unsigned)(cmd >> 16),
           (unsigned)bar0, (unsigned)bar1, (unsigned)bar2, (unsigned)mga_pci_read32(bx, dx, 0, 0x30),
           (unsigned)mga_pci_read32(bx, dx, 0, 0x2C), (unsigned)(mga_pci_read32(bx, dx, 0, 0x3C) & 0xFF));
    {
        /* The capability list (status bit 4): AGP's (ID 2) status and command words. */
        uint32_t cap = (cmd >> 16) & 0x10 ? mga_pci_read32(bx, dx, 0, 0x34) & 0xFC : 0;
        int guard = 0;
        hx_log("DPROBE-AGP cap_ptr=%02x (config 0x34 = %08x)", (unsigned)cap, (unsigned)mga_pci_read32(bx, dx, 0, 0x34));
        while (cap && guard++ < 16) {
            uint32_t w = mga_pci_read32(bx, dx, 0, cap);
            if ((w & 0xFF) == 0x02)
                hx_log("DPROBE-AGP cap=%02x version=%u.%u status=%08x command=%08x", (unsigned)cap,
                       (unsigned)((w >> 20) & 0xF), (unsigned)((w >> 16) & 0xF),
                       (unsigned)mga_pci_read32(bx, dx, 0, cap + 4), (unsigned)mga_pci_read32(bx, dx, 0, cap + 8));
            else if ((w & 0xFF) == 0x10) {      /* PCI Express: the link's width and speed, as trained and as able */
                uint32_t lcap = mga_pci_read32(bx, dx, 0, cap + 0x0C), lst = mga_pci_read32(bx, dx, 0, cap + 0x10) >> 16;
                hx_log("DPROBE-PCIE cap=%02x version=%u type=%u link=x%u gen%u able=x%u gen%u devctl=%04x", (unsigned)cap,
                       (unsigned)((w >> 16) & 0xF), (unsigned)((w >> 20) & 0xF), (unsigned)((lst >> 4) & 0x3F),
                       (unsigned)(lst & 0xF), (unsigned)((lcap >> 4) & 0x3F), (unsigned)(lcap & 0xF),
                       (unsigned)(mga_pci_read32(bx, dx, 0, cap + 0x08) & 0xFFFF));
            } else
                hx_log("DPROBE-AGP cap=%02x id=%02x", (unsigned)cap, (unsigned)(w & 0xFF));
            cap = (w >> 8) & 0xFC;
        }
    }

    /* BAR2: the registers (64 KB). Reads only, but for the clock index (put back). */
    mmio = (volatile uint32_t *)sys_map_phys(bar2 & ~0xFu, RADEON_MMIO_BYTES);
    if (!mmio) {                                /* (the BIOS's name and the VBE modes are still worth having) */
        hx_test("regs", 0, "BAR2 not mapped");
        if (marker)
            hx_done(1);
        goto bios;
    }
    if (marker) {                               /* (the marker alone: no other register, no PLL, no BIOS call) */
        hx_log("DPROBE-CP rbbm_status=%08lx cp_csq_cntl=%08lx", (unsigned long)rd(RADEON_RBBM_STATUS),
               (unsigned long)rd(RADEON_CP_CSQ_CNTL));
        marker_line(bar0);
        hx_done(0);
    }
    hx_log("DPROBE-REG config_cntl=%08lx xstrap=%08lx bonds=%08lx memsize=%08lx aper0=%08lx aper1=%08lx aper_size=%08lx "
           "reg1=%08lx reg_aper_size=%08lx", (unsigned long)rd(RADEON_CONFIG_CNTL), (unsigned long)rd(RADEON_CONFIG_XSTRAP),
           (unsigned long)rd(RADEON_CONFIG_BONDS), (unsigned long)rd(RADEON_CONFIG_MEMSIZE),
           (unsigned long)rd(RADEON_CONFIG_APER_0_BASE), (unsigned long)rd(RADEON_CONFIG_APER_1_BASE),
           (unsigned long)rd(RADEON_CONFIG_APER_SIZE), (unsigned long)rd(RADEON_CONFIG_REG_1_BASE),
           (unsigned long)rd(RADEON_CONFIG_REG_APER_SIZE));
    {
        /* The eight surfaces (tiled Z on the RV200 and R100: what a program's close, or GLOS's kill, left set). Each
         * surface's registers are 16 bytes on from the one before. */
        int k;
        hx_log("DPROBE-SURF surface_cntl=%08lx", (unsigned long)rd(RADEON_SURFACE_CNTL));
        for (k = 0; k < 8; k++)
            hx_log("DPROBE-SURF %d info=%08lx lower=%08lx upper=%08lx", k,
                   (unsigned long)rd(RADEON_SURFACE0_INFO + 16u * k), (unsigned long)rd(RADEON_SURFACE0_LOWER_BOUND + 16u * k),
                   (unsigned long)rd(RADEON_SURFACE0_UPPER_BOUND + 16u * k));
    }
    hx_log("DPROBE-REG bus_cntl=%08lx gen_int_cntl=%08lx gen_int_status=%08lx bios0=%08lx host_path=%08lx "
           "agp_base=%08lx agp_cntl=%08lx aic_cntl=%08lx", (unsigned long)rd(RADEON_BUS_CNTL),
           (unsigned long)rd(RADEON_GEN_INT_CNTL), (unsigned long)rd(RADEON_GEN_INT_STATUS),
           (unsigned long)rd(RADEON_BIOS_0_SCRATCH), (unsigned long)rd(RADEON_HOST_PATH_CNTL),
           (unsigned long)rd(RADEON_AGP_BASE), (unsigned long)rd(RADEON_AGP_CNTL), (unsigned long)rd(RADEON_AIC_CNTL));
    hx_test("regs", rd(RADEON_CONFIG_MEMSIZE) != 0 && rd(RADEON_CONFIG_MEMSIZE) != 0xFFFFFFFFu, "CONFIG_MEMSIZE = %08lx",
            (unsigned long)rd(RADEON_CONFIG_MEMSIZE));
    hx_log("DPROBE-MEM size=%lu KB (memsize) mem_cntl=%08lx sdram_mode=%08lx mc_fb_location=%08lx mc_agp_location=%08lx "
           "display_base=%08lx", (unsigned long)(rd(RADEON_CONFIG_MEMSIZE) / 1024u), (unsigned long)rd(RADEON_MEM_CNTL),
           (unsigned long)rd(RADEON_MEM_SDRAM_MODE_REG), (unsigned long)rd(RADEON_MC_FB_LOCATION),
           (unsigned long)rd(RADEON_MC_AGP_LOCATION), (unsigned long)rd(RADEON_DISPLAY_BASE_ADDR));
    hx_log("DPROBE-CRTC gen_cntl=%08lx ext_cntl=%08lx dac_cntl=%08lx h_total_disp=%08lx v_total_disp=%08lx "
           "offset=%08lx offset_cntl=%08lx pitch=%08lx", (unsigned long)rd(RADEON_CRTC_GEN_CNTL),
           (unsigned long)rd(RADEON_CRTC_EXT_CNTL), (unsigned long)rd(RADEON_DAC_CNTL),
           (unsigned long)rd(RADEON_CRTC_H_TOTAL_DISP), (unsigned long)rd(RADEON_CRTC_V_TOTAL_DISP),
           (unsigned long)rd(RADEON_CRTC_OFFSET), (unsigned long)rd(RADEON_CRTC_OFFSET_CNTL),
           (unsigned long)rd(RADEON_CRTC_PITCH));
    hx_log("DPROBE-CP rbbm_status=%08lx rbbm_soft_reset=%08lx cp_csq_cntl=%08lx cp_csq_stat=%08lx cp_rb_cntl=%08lx "
           "se_cntl_status=%08lx dstcache_ctlstat=%08lx", (unsigned long)rd(RADEON_RBBM_STATUS),
           (unsigned long)rd(RADEON_RBBM_SOFT_RESET), (unsigned long)rd(RADEON_CP_CSQ_CNTL),
           (unsigned long)rd(RADEON_CP_CSQ_STAT), (unsigned long)rd(RADEON_CP_RB_CNTL),
           (unsigned long)rd(RADEON_SE_CNTL_STATUS), (unsigned long)rd(RADEON_RB3D_DSTCACHE_CTLSTAT));
    if (strstr(radeon_name(did), "RV410"))   /* (the R400 family: its quad pipes, bits 12-13 + 1; XR0) */
        hx_log("DPROBE-R400 gb_pipe_select=%08lx pipes=%lu gb_tile_config=%08lx dst_pipe_config=%08lx",
               (unsigned long)rd(0x402C), (unsigned long)(((rd(0x402C) >> 12) & 3u) + 1u), (unsigned long)rd(0x4018),
               (unsigned long)rd(0x170C));
    if (strstr(radeon_name(did), "RV530"))
        r500_lines(bx, dx, modeset);
    if (nopll == 0 && !strstr(radeon_name(did), "R100") && !strstr(radeon_name(did), "RV100")
        && !strstr(radeon_name(did), "RV200") && !strstr(radeon_name(did), "RS1") && !strstr(radeon_name(did), "RS2")
        && !strstr(radeon_name(did), "M6") && !strstr(radeon_name(did), "M7") && !strstr(radeon_name(did), "RV280")) {
        hx_log("DPROBE-PLL skipped: not an R100-family chip (DPROBE pll reads them)");
        nopll = 1;
    }
    if (nopll <= 0) {
        /* (CLK_PIN 01, PPLL_CNTL 02, PPLL_REF_DIV 03, PPLL_DIV_0-3 04-07, VCLK_ECP 08, HTOTAL 09, M_SPLL_REF_FB_DIV
         * 0A, AGP_PLL 0B, SPLL 0C, SCLK 0D, MPLL 0E, MCLK 12) */
        static const uint8_t which[] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D,
                                         0x0E, 0x12 };
        char line[400];
        int len;
        idx_was = rd(RADEON_CLOCK_CNTL_INDEX);
        len = sprintf(line, "DPROBE-PLL index_was=%08lx", (unsigned long)idx_was);
        for (i = 0; i < (int)sizeof which; i++)
            len += sprintf(line + len, " %02x=%08lx", which[i], (unsigned long)(plls[which[i]] = rd_pll(which[i])));
        plls_read = !strstr(radeon_name(did), "RV530");   /* (the R500's PLLs aren't at these indices) */
        if (strstr(radeon_name(did), "RV280"))  /* (the R200 family's clock gating: CLK_PWRMGT_CNTL 14, SCLK_MORE_CNTL 35) */
            len += sprintf(line + len, " 14=%08lx 35=%08lx", (unsigned long)rd_pll(0x14), (unsigned long)rd_pll(0x35));
        hx_log("%s", line);
        ((volatile uint8_t *)mmio)[RADEON_CLOCK_CNTL_INDEX] = (uint8_t)(idx_was & 0xFF);
        sys_delay_us(5000);
    }
    sys_unmap_phys((void *)mmio, RADEON_MMIO_BYTES);

    /* The video BIOS (the shadow at C000:0): the signature and its name. */
bios:
    {
        const uint8_t *rom = (const uint8_t *)sys_real_ptr(0xC000, 0);
        int sig = rom && rom[0] == 0x55 && rom[1] == 0xAA, ati = 0, at = -1;
        char name[80];
        int k = 0;
        unsigned hdr = sig ? rom16(rom, 0x48) : 0;
        for (i = 0x20; sig && i < 0x80 && at < 0; i++)     /* (ATI's "761295520", near 0x30) */
            if (!memcmp(rom + i, "761295520", 9))
                at = i, ati = 1;
        if (sig) {
            for (i = 0; i < 0x7F00 && !k; i++)
                if (!memcmp(rom + i, "RADEON", 6) || !memcmp(rom + i, "Radeon", 6) || !memcmp(rom + i, "RV100", 5)
                    || !memcmp(rom + i, "RV37", 4) || !memcmp(rom + i, "X550", 4) || !memcmp(rom + i, "X300", 4)) {
                    int j = i;
                    while (j > 0 && rom[j - 1] >= 32 && rom[j - 1] < 127 && i - j < 24)
                        j--;
                    for (; k < (int)sizeof name - 1 && rom[j + k] >= 32 && rom[j + k] < 127; k++)
                        name[k] = (char)rom[j + k];
                }
        }
        name[k] = 0;
        hx_log("DPROBE-BIOS sig=%d ati=%d at=%02x size=%u KB header=%04x name=\"%s\"", sig, ati,
               (unsigned)(at < 0 ? 0 : at), sig ? rom[2] * 512u / 1024u : 0u, hdr, name);
        hx_test("bios", ati, "ATI signature in the video BIOS");
        if (plls_read)
            clk_line(rom, sig ? rom[2] * 512u : 0u, idx_was,
                     strstr(radeon_name(did), "RV35") || strstr(radeon_name(did), "RV37") ||
                     strstr(radeon_name(did), "RV38") || strstr(radeon_name(did), "RV41"));
    }

    /* VBE: version, names, memory, and every mode the BIOS lists. */
    vbuf = (uint8_t *)sys_dos_alloc(1024, &vseg);
    if (!vbuf)
        hx_done(1);
    memset(vbuf, 0, 512);
    memcpy(vbuf, "VBE2", 4);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F00;
    r.es = vseg;
    r.edi = 0;
    if (vbe(&r) < 0 || memcmp(vbuf, "VESA", 4) != 0) {
        hx_test("vbe", 0, "no VBE BIOS");
        hx_done(1);
    }
    {
        uint16_t ver = (uint16_t)(vbuf[4] | (vbuf[5] << 8));
        const uint8_t *ml = vbuf + 14;
        uint16_t off = (uint16_t)(ml[0] | (ml[1] << 8)), seg = (uint16_t)(ml[2] | (ml[3] << 8));
        const uint16_t *modes = (const uint16_t *)sys_real_ptr(seg, off);
        for (n = 0; modes && n < 160 && modes[n] != 0xFFFF; n++)
            list[n] = modes[n];
        hx_log("DPROBE-VBE ver=%x.%x mem=%uKB modes=%d oem=\"%s\" vendor=\"%s\" product=\"%s\"", ver >> 8, ver & 0xFF,
               (unsigned)(vbuf[18] | (vbuf[19] << 8)) * 64u, n, far_str(vbuf + 6, oem, sizeof oem),
               ver >= 0x200 ? far_str(vbuf + 22, vend, sizeof vend) : "",
               ver >= 0x200 ? far_str(vbuf + 26, prod, sizeof prod) : "");
        hx_test("vbe", 1, "VBE %x.%x", ver >> 8, ver & 0xFF);
    }
    for (i = 0; i < n; i++) {
        uint8_t *b = vbuf + 512;
        memset(b, 0, 256);
        memset(&r, 0, sizeof r);
        r.eax = 0x4F01;
        r.ecx = list[i];
        r.es = vseg;
        r.edi = 512;
        if (vbe(&r) < 0)
            continue;
        hx_log("DPROBE-MODE m=%03x %ux%ux%u model=%u attr=%02x pitch=%u lfb=%08lx", list[i],
               (unsigned)(b[0x12] | (b[0x13] << 8)), (unsigned)(b[0x14] | (b[0x15] << 8)), b[0x19], b[0x1B], b[0],
               (unsigned)(b[0x10] | (b[0x11] << 8)),
               (unsigned long)((uint32_t)b[0x28] | ((uint32_t)b[0x29] << 8) | ((uint32_t)b[0x2A] << 16) |
                               ((uint32_t)b[0x2B] << 24)));
    }
    hx_done(0);
}
