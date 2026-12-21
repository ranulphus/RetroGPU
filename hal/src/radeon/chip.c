/* chip.c - the ATI Radeon (R100 family): finding it on PCI, its registers and framebuffer, modes through its VBE 2.0
 * BIOS with the linear window, the display start and pitch, and the 2D engine's set-up after a mode set
 * (docs/radeon.md, RD1; the sequences after X.org's xf86-video-ati, radeon_accel.c's RADEONEngineRestore, MIT). The
 * Rage 128's chip.c, from which it is made. */
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "radeon/regs_r500.h"
#include "mga/sys.h"
#include <string.h>

#define MMIO_BYTES 0x10000u
/* (X.org's radeon_reg.h; not in regs_radeon.h: the interrupt sources' status, for the close's log) */
#define RADEON_GEN_INT_STATUS 0x0044

radeon_chip radeon;
int radeon_mode_bpp;
radeon_log_fn *radeon_log;

static uint32_t pci_read32(int bus, int dev, int reg)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (uint32_t)(reg & 0xFC));
    return sys_inl(0xCFC);
}

uint32_t radeon_pci_bus_master(void)
{
    uint32_t cmd = pci_read32(radeon.bus, radeon.dev, 0x04);
    if (!(cmd & 4u)) {
        sys_outl(0xCF8, 0x80000000u | ((uint32_t)radeon.bus << 16) | ((uint32_t)radeon.dev << 11) | 0x04u);
        sys_outl(0xCFC, (cmd & 0xFFFFu) | 4u);              /* (the status half left: its bits clear on a write of 1) */
    }
    return cmd;
}

/* (cold: the R500's recovery, engine2d.c) The bus master bit set (on) or cleared, the register as it was returned */
MGA_COLD uint32_t radeon_pci_bus_master_set(int on)
{
    const uint32_t cmd = pci_read32(radeon.bus, radeon.dev, 0x04);
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)radeon.bus << 16) | ((uint32_t)radeon.dev << 11) | 0x04u);
    sys_outl(0xCFC, (cmd & 0xFFFFu & ~4u) | (on ? 4u : 0u));
    return cmd;
}

int radeon_dead;
int radeon_stalled;

uint32_t radeon_rd(uint32_t off)
{
    if (radeon_dead && off >= 0x1000u)
        return 0;
    return *(volatile uint32_t *)(radeon.mmio + off);
}

#if defined(__GNUC__) && defined(__i386__)
static void wc_lock(void) { __asm__ __volatile__("lock; orl $0, (%%esp)" ::: "memory"); }
#elif defined(__WATCOMC__) && defined(__386__)
static void wc_lock(void);
#pragma aux wc_lock = "lock or dword ptr [esp], 0" modify exact [];
#else
static void wc_lock(void) { }
#endif

/* (A write of the ring's write index while AGP fetches the ring, cp.c's radeon_cp_agp: the CPU's write-combining
 * buffers drained first, so the ring's words are in memory before the chip is told (AGP reads don't snoop; the DRM's
 * DRM_MEMORYBARRIER in COMMIT_RING). Here rather than in cp.c's radeon_cp_flush, so that the drawing paths' hot code
 * keeps its size and GCC's choices: the hot block moves as one.) */
void radeon_wr(uint32_t off, uint32_t v)
{
    if (radeon_dead && off >= 0x1000u)
        return;
    if (MGA_UNLIKELY(off == RADEON_CP_RB_WPTR) && radeon_cp_agp)
        wc_lock();
    *(volatile uint32_t *)(radeon.mmio + off) = v;
}

/* A PLL register through the clock index (radeon_driver.c's INPLL: the index's low 6 bits, PLL_WR_EN clear), with
 * the chips' errata: the RV200's two dummy reads after the index (RADEONPllErrataAfterIndex), the RV100's 5 ms
 * after the data (RADEONPllErrataAfterData; kept for a chip the table doesn't know either). */
uint32_t radeon_pll_rd(int index)
{
    uint32_t v;
    radeon.mmio[RADEON_CLOCK_CNTL_INDEX] = (uint8_t)(index & 0x3F);
    if (radeon.flags & RADEON_PLL_DUMMYREADS) {
        (void)radeon_rd(RADEON_CLOCK_CNTL_DATA);
        (void)radeon_rd(RADEON_CRTC_GEN_CNTL);
    }
    v = radeon_rd(RADEON_CLOCK_CNTL_DATA);
    if (radeon.flags & RADEON_PLL_DELAY)
        sys_delay_us(5000);
    return v;
}

/* A PLL register written (RADEONOUTPLL: the index with PLL_WR_EN, the same errata). Registers below 1000h: written
 * even with the engine stuck. */
void radeon_pll_wr(int index, uint32_t v)
{
    radeon.mmio[RADEON_CLOCK_CNTL_INDEX] = (uint8_t)((index & 0x3F) | RADEON_PLL_WR_EN);
    if (radeon.flags & RADEON_PLL_DUMMYREADS) {
        (void)radeon_rd(RADEON_CLOCK_CNTL_DATA);
        (void)radeon_rd(RADEON_CRTC_GEN_CNTL);
    }
    radeon_wr(RADEON_CLOCK_CNTL_DATA, v);
    if (radeon.flags & RADEON_PLL_DELAY)
        sys_delay_us(5000);
}

static const struct {
    uint16_t id;
    unsigned flags;
    const char *name;
} chips[] = {
#define CHIP_ENTRY(id, flags, name) { id, flags, name },
    RADEON_CHIP_LIST(CHIP_ENTRY)            /* (radeon.h) */
#undef CHIP_ENTRY
};

#if !defined(__WATCOMC__)
/* (radeon.h) Cold: run once a GLOS window is asked for; not in Glide's Open Watcom build, which has no window */
MGA_COLD const char *radeon_chip_by_id(unsigned id, unsigned *flags)
{
    unsigned k;
    for (k = 0; k < sizeof chips / sizeof chips[0]; k++)
        if (chips[k].id == id) {
            *flags = chips[k].flags;
            return chips[k].name;
        }
    return NULL;
}
#endif

int radeon_find(void)
{
    int bus, dev;
    for (bus = 0; bus < 8; bus++)               /* (an AGP card behind the AGP bridge, bus 1; a PCIe one behind its
                                                   root port, wherever the BIOS numbered it: bench F's, bus 1) */
        for (dev = 0; dev < 32; dev++) {
            uint32_t id = pci_read32(bus, dev, 0), cls = pci_read32(bus, dev, 0x08) >> 16;
            unsigned k;
            for (k = 0; k < sizeof chips / sizeof chips[0]; k++)
                if (chips[k].id == (uint16_t)(id >> 16))
                    break;
            if ((id & 0xFFFF) == RADEON_PCI_VENDOR && cls == 0x0300 && k < sizeof chips / sizeof chips[0]) {
                memset(&radeon, 0, sizeof radeon);
                radeon.bus = bus;
                radeon.dev = dev;
                radeon.device_id = (uint16_t)(id >> 16);
                radeon.flags = chips[k].flags;
                radeon.name = chips[k].name;
                radeon.revision = (uint8_t)pci_read32(bus, dev, 0x08);
                radeon.fb_phys = pci_read32(bus, dev, 0x10) & 0xFFFFFFF0u;
                radeon.mmio_phys = pci_read32(bus, dev, 0x18) & 0xFFFFFFF0u;
                if (pci_read32(bus, dev, 0x04) & 0x00100000u) {     /* (a capability list: look for PCIe's, 0x10) */
                    uint32_t c = pci_read32(bus, dev, 0x34) & 0xFCu;
                    int guard = 0;
                    while (c && guard++ < 48) {
                        const uint32_t w = pci_read32(bus, dev, (int)c);
                        if ((w & 0xFFu) == 0x10u)
                            radeon.flags |= RADEON_PCIE;
                        c = (w >> 8) & 0xFCu;
                    }
                }
                return 0;
            }
        }
    return -1;
}

static uint32_t fb_mapped;                      /* (the frame buffer's mapped bytes) */

int radeon_map(void)
{
    if (!radeon.mmio_phys || !radeon.fb_phys)
        return -1;
    radeon.mmio = (volatile uint8_t *)sys_map_phys(radeon.mmio_phys, MMIO_BYTES);
    if (!radeon.mmio)
        return -1;
    radeon.vram_bytes = radeon_rd(RADEON_CONFIG_MEMSIZE);
    if (!RADEON_VRAM_SANE(radeon.vram_bytes))
        radeon.vram_bytes = RADEON_VRAM_GUESS;
    {
        /* The CPU's window onto the memory (CONFIG_APER_SIZE): as large as the memory on the P3's 7000 VE (64 MB),
         * half of it on bench F's X550 (128 MB, a 64 MB window; the second aperture at +64 MB shows the same memory
         * again). What the layer uses is what the CPU can reach. */
        uint32_t aper = radeon_rd(RADEON_CONFIG_APER_SIZE);
        if (aper >= (1u << 20) && radeon.vram_bytes > aper)
            radeon.vram_bytes = aper;
    }
    /* (the engines' offsets count from the frame buffer's place in the chip's own address space: 0 as the P3's
     * BIOS leaves MC_FB_LOCATION) */
    radeon.fb_location = (radeon_rd(RADEON_MC_FB_LOCATION) & 0xFFFFu) << 16;
    if (radeon.flags & RADEON_R500)             /* (the R500's: MC_FB_LOCATION through MC_IND, index 4 on the
                                                   R520-like RV530; athlon64: cfffc000, at C0000000; the legacy 0x148
                                                   reads 0 there) */
        radeon.fb_location = (radeon_mc_rd(0x04) & 0xFFFFu) << 16;
    radeon.fb = (volatile uint8_t *)sys_map_phys(radeon.fb_phys, radeon.vram_bytes);
    if (!radeon.fb) {
        radeon_unmap();
        return -1;
    }
    /* (at ring 0 only; any card not known bad (mtrr_card_known_bad, D6-G): the 7000, 7500, X550, 9200, X1650, X700 and
     * t42pro's RV350 (DWC 52 -> 176 MB/s, its read-back and the engine's view clean, 2026-12-16) checked with it, the
     * M7 not yet) */
    sys_wc_fb(radeon.fb_phys, radeon.vram_bytes, 0x1002, radeon.device_id);
    fb_mapped = radeon.vram_bytes;
    if (radeon.flags & RADEON_R500) {           /* (the AVIVO cursor's image: the window's last 16 KB, off the device's
                                                   memory: cursor.c) */
        radeon.cursor_reserved = RADEON_R500_CURSOR_OFF(radeon.vram_bytes);
        radeon.vram_bytes = radeon.cursor_reserved;
    }
    return 0;
}

/* The R500's memory controller (docs/radeon.md's R500 part; Linux's rv515.c, X.org's radeon_driver.c, MIT): the index
 * (0x70) with bits 16-22 set to read, 16-23 to write, the data at 0x74, the index cleared after. */
uint32_t radeon_mc_rd(uint32_t reg)
{
    uint32_t v;
    radeon_wr(0x70, 0x7F0000u | reg);
    (void)radeon_rd(0x70);
    v = radeon_rd(0x74);
    radeon_wr(0x70, 0);
    return v;
}

void radeon_mc_wr(uint32_t reg, uint32_t v)
{
    radeon_wr(0x70, 0xFF0000u | reg);
    radeon_wr(0x74, v);
    radeon_wr(0x70, 0);
}

void radeon_unmap(void)
{
    if (radeon.fb)
        sys_unmap_phys((void *)radeon.fb, fb_mapped ? fb_mapped : radeon.vram_bytes);
    if (radeon.mmio)
        sys_unmap_phys((void *)radeon.mmio, MMIO_BYTES);
    radeon.fb = radeon.mmio = 0;
}

/* ---- VBE through the BIOS ---------------------------------------------------------------------------------- */

static uint8_t *vbuf;
static uint16_t vseg;

static int vbe(sys_rmregs *r)
{
    if (sys_rm_int(0x10, r) < 0)
        return -1;
    return (r->eax & 0xFFFF) == 0x004F ? 0 : -1;
}

static int vbe_info(void)
{
    sys_rmregs r;
    if (!vbuf && !(vbuf = (uint8_t *)sys_dos_alloc(1024, &vseg)))
        return -1;
    memset(vbuf, 0, 512);
    memcpy(vbuf, "VBE2", 4);
    memset(&r, 0, sizeof r);
    r.eax = 0x4F00;
    r.es = vseg;
    r.edi = 0;
    if (vbe(&r) < 0 || memcmp(vbuf, "VESA", 4) != 0)
        return -1;
    return 0;
}

int radeon_list_modes(radeon_mode *out, int max)
{
    const uint16_t *p;
    uint16_t list[128];
    int n = 0, i, got = 0;
    if (vbe_info() < 0)
        return 0;
    p = (const uint16_t *)sys_real_ptr((uint16_t)(vbuf[0x10] | (vbuf[0x11] << 8)),
                                       (uint16_t)(vbuf[0x0E] | (vbuf[0x0F] << 8)));
    while (p && *p != 0xFFFF && n < 128)
        list[n++] = *p++;
    for (i = 0; i < n; i++) {
        sys_rmregs r;
        uint8_t *b = vbuf + 512;
        int mbpp, model;
        memset(b, 0, 256);
        memset(&r, 0, sizeof r);
        r.eax = 0x4F01;
        r.ecx = list[i];
        r.es = vseg;
        r.edi = 512;
        if (vbe(&r) < 0 || (b[0] & 0x91) != 0x91)      /* supported, graphics, a linear window */
            continue;
        mbpp = b[0x19];
        model = b[0x1B];
        if (mbpp == 16 && model == 6 && b[0x21] == 5)   /* 5 green bits: 15-bit colour */
            mbpp = 15;
        if (!((mbpp == 8 && model == 4) || ((mbpp == 15 || mbpp == 16 || mbpp == 24 || mbpp == 32) && model == 6)))
            continue;
        if (out && got < max) {
            out[got].mode = list[i];
            out[got].width = (uint16_t)(b[0x12] | (b[0x13] << 8));
            out[got].height = (uint16_t)(b[0x14] | (b[0x15] << 8));
            out[got].bpp = (uint16_t)mbpp;
            /* (VBE 3.0's LinBytesPerScanLine when given, else BytesPerScanLine) */
            out[got].pitch_bytes = (uint16_t)((b[0x32] | (b[0x33] << 8)) ? (b[0x32] | (b[0x33] << 8))
                                                                         : (b[0x10] | (b[0x11] << 8)));
        }
        got++;
    }
    return got;
}

int radeon_find_mode(int w, int h, int bpp, radeon_mode *out)
{
    radeon_mode m[64];
    int n = radeon_list_modes(m, 64), i;
    for (i = 0; i < n && i < 64; i++)
        if (m[i].width == w && m[i].height == h && m[i].bpp == bpp) {
            *out = m[i];
            return 0;
        }
    return -1;
}

static int bytes_of(int bpp) { return bpp == 8 ? 1 : bpp == 24 ? 3 : bpp == 32 ? 4 : 2; }

/* The quad pipes: one on an RV3xx; the R400 and R500 families' counted from GB_PIPE_SELECT (Linux's r420_pipes_init,
 * which serves the R500 too: the X1650 Pro reads one) */
int radeon_r300_pipes(void)
{
    if (radeon.flags & (RADEON_R420 | RADEON_R500))
        return (int)((radeon_rd(R400_GB_PIPE_SELECT) >> 12) & 3u) + 1;
    return 1;
}

/* (D10b) The RV530's Z pipes (Linux's rv515.c: RV530_GB_PIPE_SELECT2's low bits 3 for two), read once */
int radeon_rv530_zpipes(void)
{
    static int n;
    if (!n)
        n = (radeon_rd(RV530_GB_PIPE_SELECT2) & 3u) == 3u ? 2 : 1;
    return n;
}

uint32_t radeon_r300_tile_config(void)
{
    static const uint32_t field[4] = { R300_PIPE_COUNT_RV350, R300_PIPE_COUNT_R300, R300_PIPE_COUNT_R420_3P,
                                       R300_PIPE_COUNT_R420 };
    return R300_ENABLE_TILING | R300_TILE_SIZE_16 | field[radeon_r300_pipes() - 1];
}

/* The 2D engine for the mode (radeon_accel.c's RADEONEngineInit and RADEONEngineRestore): a soft reset, the
 * surface, the widest scissors, the master control's defaults, the colour registers, every plane written, host
 * data little-endian. */
static
#if defined(__GNUC__)
__attribute__((always_inline)) inline   /* (radeon_engine_setup's copy, below) */
#endif
void engine_init(int bpp, int pitch_bytes)
{
    uint32_t dt = bpp == 8 ? RADEON_DT_CI8 : bpp == 15 ? RADEON_DT_ARGB1555 : bpp == 16 ? RADEON_DT_RGB565
                : bpp == 24 ? RADEON_DT_RGB888 : RADEON_DT_ARGB8888;     /* (24 packed: GMC's code 5, t42pro RV1) */
    uint32_t po = ((uint32_t)(pitch_bytes / 64) << 22) | (radeon.fb_location >> 10);
    if (radeon.flags & RADEON_R300) {
        /* RADEONEngineInit's R300 part: tiling of 16 and the pipes (one on an RV3xx; the R400 family's counted), the
         * queue held until both engines are idle, the 2D cache flushing itself */
        radeon_wr(R300_GB_TILE_CONFIG, radeon_r300_tile_config());
        radeon_wr(RADEON_WAIT_UNTIL, RADEON_WAIT_2D_IDLECLEAN | RADEON_WAIT_3D_IDLECLEAN);
        if (radeon.flags & (RADEON_R420 | RADEON_R500))  /* (the DRM's radeon_init_pipes, after the tile set-up) */
            radeon_wr(R300_DST_PIPE_CONFIG, radeon_rd(R300_DST_PIPE_CONFIG) | R300_PIPE_AUTO_CONFIG);
        radeon_wr(R300_RB2D_DSTCACHE_MODE, radeon_rd(R300_RB2D_DSTCACHE_MODE) | R300_DC_AUTOFLUSH_ENABLE |
                                           R300_DC_DC_DISABLE_IGNORE_PE);
    }
    radeon_engine_reset();
    radeon_sync(100000);
    radeon_wr(RADEON_DST_PITCH_OFFSET, po);
    radeon_wr(RADEON_SRC_PITCH_OFFSET, po);
    radeon_wr(RADEON_DP_DATATYPE, radeon_rd(RADEON_DP_DATATYPE) & ~RADEON_HOST_BIG_ENDIAN_EN);
    radeon_wr(RADEON_DEFAULT_SC_BOTTOM_RIGHT, RADEON_DEFAULT_SC_RIGHT_MAX | RADEON_DEFAULT_SC_BOTTOM_MAX);
    radeon_wr(RADEON_SC_TOP_LEFT, 0);
    radeon_wr(RADEON_SC_BOTTOM_RIGHT, RADEON_DEFAULT_SC_RIGHT_MAX | RADEON_DEFAULT_SC_BOTTOM_MAX);
    radeon_wr(RADEON_DP_GUI_MASTER_CNTL, RADEON_GMC_DST_PITCH_OFFSET_CNTL | dt << RADEON_GMC_DST_DATATYPE_SHIFT |
                                         RADEON_GMC_CLR_CMP_CNTL_DIS | RADEON_GMC_BRUSH_SOLID_COLOR |
                                         RADEON_GMC_SRC_DATATYPE_COLOR);
    radeon_wr(RADEON_DP_BRUSH_FRGD_CLR, 0xFFFFFFFFu);
    radeon_wr(RADEON_DP_BRUSH_BKGD_CLR, 0);
    radeon_wr(RADEON_DP_SRC_FRGD_CLR, 0xFFFFFFFFu);
    radeon_wr(RADEON_DP_SRC_BKGD_CLR, 0);
    radeon_wr(RADEON_DP_WRITE_MASK, 0xFFFFFFFFu);
    radeon_sync(100000);
}

#if !defined(__WATCOMC__)  /* (DOS-GL's: Glide's Open Watcom build has no GLOS windows) */
/* (engine_init alone, for the device's resync: inlined there and in radeon_set_mode, where it always was, so the mode
 * set's code is as it was; this copy is cold, after all other code) */
MGA_COLD void radeon_engine_setup(int bpp, int pitch_bytes)
{
    engine_init(bpp, pitch_bytes);
}
#endif

void radeon_vram_written(uint32_t last)
{
    wc_lock();
    if (radeon.fb && last + 4u <= radeon.vram_bytes)
        (void)*(volatile uint32_t *)(radeon.fb + (last & ~3u));   /* (the last write's own dword read back) */
    if (radeon.mmio && radeon_cp_running()) {
        radeon_cp_idle_wait(100000u);           /* (the caches purged in the stream) */
        return;
    }
    if (radeon.mmio && (radeon.flags & RADEON_R300)) {
        uint32_t t0 = sys_time_us();
        radeon_wr(RADEON_DSTCACHE_CTLSTAT, radeon_rd(RADEON_DSTCACHE_CTLSTAT) | R300_DC_FLUSH_ALL_2D);
        while ((radeon_rd(RADEON_DSTCACHE_CTLSTAT) & R300_DC_BUSY) && sys_time_us() - t0 < 100000u)
            ;
        return;
    }
    if (radeon.mmio) {
        uint32_t t0 = 0, spins = 0;
        radeon_wr(RADEON_RB2D_DSTCACHE_CTLSTAT, radeon_rd(RADEON_RB2D_DSTCACHE_CTLSTAT) | RADEON_RB2D_DC_FLUSH_ALL);
        radeon_wr(RADEON_RB3D_DSTCACHE_CTLSTAT, radeon_rd(RADEON_RB3D_DSTCACHE_CTLSTAT) | RADEON_RB3D_DC_FLUSH_ALL);
        while ((radeon_rd(RADEON_RB3D_DSTCACHE_CTLSTAT) & RADEON_RB3D_DC_BUSY) ||
               (radeon_rd(RADEON_RB2D_DSTCACHE_CTLSTAT) & RADEON_RB2D_DC_BUSY))
            if ((++spins & 63u) == 0) {
                if (!t0)
                    t0 = sys_time_us();
                else if (sys_time_us() - t0 > 100000u)
                    break;
            }
    }
}

int radeon_set_mode(const radeon_mode *m)
{
    sys_rmregs r;
    if (radeon.mmio) {
        radeon_cp_stop();               /* (the BIOS's mode set with the command processor off) */
        radeon_flip_at_line(0);
        if (radeon.flags & RADEON_TILED_Z)  /* (no surface left over a former depth buffer for the next user) */
            radeon_depth_surface_off();
        radeon_sync(100000);
    }
    memset(&r, 0, sizeof r);
    r.eax = 0x4F02;
    r.ebx = 0x4000u | m->mode;                      /* (the linear window) */
    if (vbe(&r) < 0)
        return -1;
    radeon_mode_bpp = m->bpp;
    engine_init(m->bpp, m->pitch_bytes);
    return 0;
}

/* (the registers below 1000h only, which answer with the engine stuck; BUS_CNTL's address is PCIE_INDEX on PCI
 * Express) */
void radeon_say_close(const char *who)
{
    if (!radeon_log || !radeon.mmio)
        return;
    if (radeon.flags & RADEON_PCIE)
        radeon_log("DGL-RADEON %s: before sync RBBM_STATUS=%08lx BUS_CNTL=pcie CP_CSQ_CNTL=%08lx GEN_INT_STATUS=%08lx",
                   who, (unsigned long)radeon_rd(RADEON_RBBM_STATUS), (unsigned long)radeon_rd(RADEON_CP_CSQ_CNTL),
                   (unsigned long)radeon_rd(RADEON_GEN_INT_STATUS));
    else
        radeon_log("DGL-RADEON %s: before sync RBBM_STATUS=%08lx BUS_CNTL=%08lx CP_CSQ_CNTL=%08lx GEN_INT_STATUS=%08lx",
                   who, (unsigned long)radeon_rd(RADEON_RBBM_STATUS), (unsigned long)radeon_rd(RADEON_BUS_CNTL),
                   (unsigned long)radeon_rd(RADEON_CP_CSQ_CNTL), (unsigned long)radeon_rd(RADEON_GEN_INT_STATUS));
}

/* (each step said before the next, "text:" lines, the BIOS's mode set between "mode 3" ones: the P3 froze around a
 * session's end with its RV280, 2026-12-10, and GLOS logs its own steps there to match) */
/* The card-dead marker GLOS reads before its own mode sets (GLOS's radeondead, 2026-12-10; GLOS's display.c): when
 * DOS-GL gives up on a stuck engine and sets no mode, four little-endian words in the card's last 16 bytes (BAR 0 +
 * CONFIG_MEMSIZE - 16, CONFIG_MEMSIZE masked to 29 bits, 1-256 MB, within what is mapped): "DGLD", "RADE", the
 * reason, and the CRC-32 (zlib's) of the first 12 bytes. GLOS then sets no mode and writes nothing to the CP until the
 * PC restarts (a frozen screen, not a frozen PC), and zeroes the words; it clears a stale one at its start. The page
 * they sit in is kept off the device's heap (rg/radeon.c). 0: not reachable here. */
uint32_t radeon_dead_marker_off(void)
{
    uint32_t m;
    if (!radeon.mmio || !radeon.fb)
        return 0;
    m = radeon_rd(RADEON_CONFIG_MEMSIZE) & 0x1FFFFFFFu;
    if (m < (1u << 20) || m > RADEON_DEAD_MARKER_MAX || m > fb_mapped)
        return 0;
    return m - RADEON_DEAD_MARKER_BYTES;
}

static uint32_t crc32_zlib(const uint8_t *p, int n)
{
    uint32_t crc = 0xFFFFFFFFu;
    int i, k;
    for (i = 0; i < n; i++) {
        crc ^= p[i];
        for (k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xFFFFFFFFu;
}

void radeon_mark_dead(uint32_t reason)
{
    const uint32_t off = radeon_dead_marker_off();
    uint8_t b[12];
    uint32_t w[4];
    int i;
    if (!off)
        return;
    w[0] = 0x444C4744u, w[1] = 0x45444152u, w[2] = reason;
    for (i = 0; i < 12; i++)
        b[i] = (uint8_t)(w[i / 4] >> (8 * (i % 4)));
    w[3] = crc32_zlib(b, 12);
    for (i = 0; i < 4; i++)                     /* (the frame buffer through the CPU's window: never the FIFO) */
        *(volatile uint32_t *)(radeon.fb + off + 4u * (uint32_t)i) = w[i];
    wc_lock();
    (void)*(volatile uint32_t *)(radeon.fb + off + 12u);
    RADEON_SAY("DGL-RADEON the card marked dead for GLOS (reason %lu, at +0x%08lx)", (unsigned long)reason,
               (unsigned long)off);
}

/* (the R500's exit, cold) The BIOS's mode 3 timed: its ATOM tables run with interrupts off for over 50 ms (GLOS saw it,
 * and once took the program for one needing "direct" mode). The HAL's clock (DJGPP's uclock: 0x46C's ticks and the
 * PIT) loses a whole 54.9 ms tick for each wrap beyond the first while IRQ 0 is held off, so the TSC's count is said
 * beside it where the compiler reads it (cycles over the CPU's clock: the time whatever the interrupts did). */
static void mode3_timed(sys_rmregs *r)
{
    const uint32_t t0 = sys_time_us();
    /* (not in GLOS's kernel, MGA_GLOS: the TSC's 64-bit division is libgcc's __udivdi3, which its loadable modules
       can't have; the radeon module never sets a mode) */
#if defined(__GNUC__) && (defined(__i386__) || defined(__x86_64__)) && !defined(MGA_GLOS)
    uint32_t lo, hi, lo1, hi1;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    sys_rm_int(0x10, r);
    __asm__ __volatile__("rdtsc" : "=a"(lo1), "=d"(hi1));
    RADEON_SAY("DGL-RADEON mode 3 took %lu ms (%lu kcycles by the TSC)",
               (unsigned long)((sys_time_us() - t0 + 500u) / 1000u),
               (unsigned long)(((((uint64_t)hi1 << 32) | lo1) - (((uint64_t)hi << 32) | lo)) / 1000u));
#else
    sys_rm_int(0x10, r);
    RADEON_SAY("DGL-RADEON mode 3 took %lu ms", (unsigned long)((sys_time_us() - t0 + 500u) / 1000u));
#endif
}

void radeon_text_mode(void)
{
    sys_rmregs r;
    if (radeon.mmio) {
        const unsigned recovers = radeon_recovers;
        int rc = -1;                            /* (-1 too when no sync ran: the engine dead after the stop) */
        radeon_say_close("text");
        if (radeon_cp_running()) {
            radeon_cp_stop();
            RADEON_SAY("DGL-RADEON text: command processor stopped, recover=%d dead=%d", radeon_recovers != recovers,
                       radeon_dead);
        }
        if (!radeon_dead) {
            radeon_flip_at_line(0);
            if (radeon.flags & RADEON_TILED_Z)  /* (no surface left over a former depth buffer for the next user) */
                radeon_depth_surface_off();
            if ((rc = radeon_sync(1000000)) != 0)
                (void)radeon_engine_recover();
        }
        RADEON_SAY("DGL-RADEON text: sync rc=%d recover=%d", rc, radeon_recovers != recovers);
        /* (no BIOS mode set on an engine that stayed stuck: the BIOS writes its registers into a full FIFO, which holds
         * the PCI bus for good (the P3, 2026-11-25; GLOS skips its own mode set then too). The screen stays as it is.) */
        if (radeon_dead) {
            RADEON_SAY("DGL-RADEON text: the engine stuck, no BIOS mode set");
            radeon_mark_dead(1u);           /* (1: the engine stayed stuck through a full reset; no mode set) */
            return;
        }
    }
    memset(&r, 0, sizeof r);
    r.eax = 0x0003;
    RADEON_SAY("DGL-RADEON mode 3 by the BIOS next");
    if (radeon.flags & RADEON_R500)
        mode3_timed(&r);
    else
        sys_rm_int(0x10, &r);
    RADEON_SAY("DGL-RADEON mode 3 done");
}

/* ---- The depth buffer's surface (chips that tile depth) ---------------------------------------------------- */

int radeon_depth_surface(uint32_t off, uint32_t bytes, int pitch_bytes, int bits)
{
    if (!radeon.mmio || (off & 1023u) || (bytes & 1023u) || !bytes || (pitch_bytes & 15))
        return -1;
    radeon_sync(500000);                /* (the DRM's radeon_apply_surface_regs: the engine idle first) */
    radeon_wr(RADEON_SURFACE_CNTL, radeon_rd(RADEON_SURFACE_CNTL) & ~RADEON_SURF_TRANSLATION_DIS);
    radeon_wr(RADEON_SURFACE0_INFO, (uint32_t)(pitch_bytes / 16) |
                                    ((radeon.flags & RADEON_R200) ? (bits == 16 ? R200_SURF_TILE_DEPTH_16BPP
                                                                                : R200_SURF_TILE_DEPTH_32BPP)
                                     : (bits == 16 ? RADEON_SURF_TILE_DEPTH_16BPP : RADEON_SURF_TILE_DEPTH_32BPP)));
    radeon_wr(RADEON_SURFACE0_LOWER_BOUND, off);
    radeon_wr(RADEON_SURFACE0_UPPER_BOUND, off + bytes - 1u);
    return 0;
}

int radeon_depth_surface_off(void)
{
    int rc;
    if (!radeon.mmio)
        return 0;
    rc = radeon_sync(500000);
    radeon_wr(RADEON_SURFACE0_INFO, 0);
    radeon_wr(RADEON_SURFACE0_LOWER_BOUND, 0);
    radeon_wr(RADEON_SURFACE0_UPPER_BOUND, 0);
    return rc;
}

/* ---- The display ----------------------------------------------------------------------------------------- */

int radeon_set_start(uint32_t byte_off)
{
    if (byte_off & 7u || byte_off >= radeon.vram_bytes)
        return -1;
    if (radeon.flags & RADEON_R500) {
        /* (the AVIVO display, which the BIOS drives through D1: D1GRPH_PRIMARY/SECONDARY_SURFACE_ADDRESS, the frame
           buffer's GPU address plus the offset, taken in the vertical blank; Linux's rs600 page flip, R5-0) */
        radeon_wr(0x6110, radeon.fb_location + byte_off);
        radeon_wr(0x6118, radeon.fb_location + byte_off);
        return 0;
    }
    radeon_wr(RADEON_CRTC_OFFSET, byte_off);        /* (RADEONAdjustFrame's: bytes from DISPLAY_BASE_ADDR) */
    return 0;
}

/* When the display takes a new start (DFLIP's probe on the P3's RV100, 2026-11-24, by CRTC_OFFSET's pending bit 30):
 * with CRTC_OFFSET_CNTL's FLIP_CNTL clear, as the BIOS leaves it, once a frame, at the end of the vertical blank
 * (1.4 ms after it begins: a write 3, 8 or 13 ms into a frame stayed pending 15.1, 10.1 and 5.1 ms); with it set,
 * at the next scan line (pending 6 to 31 us): a flip without the vertical sync, tearing. The DRM sets the bit for
 * page flipping; on this chip that is the tearing kind. radeon_flip_at_line(1) sets it, (0) puts the register back.
 *
 * A flip in the command stream (the DRM's radeon_cp_dispatch_flip): after the 3D drawing before it, the new start;
 * then (wait) the stream held while the start is pending (WAIT_CRTC_PFLIP), so nothing after it draws into a
 * buffer still shown; then seq into a scratch register, which radeon_flip_seen reads.
 *
 * The R300 family (bench F's RV370, RX4): right after the start, the wait sometimes passed at once, the start not yet
 * pending where the wait looks (DFLIP's probe, 2026-11-30: 6 of 8 without anything between; with 4 register writes
 * between, 8 of 8 held until the start was taken; with 32, 8 of 8). Eight writes of a scratch register go between. */
static uint32_t flip_saved;
static int flip_line;

void radeon_flip_at_line(int on)
{
    if (!radeon.mmio || on == flip_line)
        return;
    if (radeon.flags & RADEON_R500) {
        /* (AVIVO: D1GRPH_FLIP_CONTROL's SURFACE_UPDATE_H_RETRACE_EN takes the next start at the next scan line, Linux's
         * async page flip; clear, at the start of the vertical blank: DFLIP on the X1650 Pro, watched 2026-12-03, a
         * start written inside the blank shown a frame late, the bottom 40% of the screen the new buffer) */
        radeon_wr(0x6148, on ? 1u : 0u);
        flip_line = on;
        return;
    }
    if (on) {
        flip_saved = radeon_rd(RADEON_CRTC_OFFSET_CNTL);
        radeon_wr(RADEON_CRTC_OFFSET_CNTL, flip_saved | RADEON_CRTC_OFFSET_FLIP_CNTL);
    } else
        radeon_wr(RADEON_CRTC_OFFSET_CNTL, flip_saved);
    flip_line = on;
}

int radeon_flip_queue(uint32_t byte_off, uint32_t seq, int wait)
{
    if (byte_off & 7u || byte_off >= radeon.vram_bytes || !radeon_cp_running())
        return -1;
    /* (the R400 family: athlon64's X700 never sets CRTC_OFFSET's pending bit 30 after a new start, by register or by
     * the ring (DFLIP, XR3), so WAIT_CRTC_PFLIP holds nothing: GLQuake ran 429 fps with the vertical sync asked for.
     * A flip with the wait refused: the caller's way, the start after a sync, then the CPU's retrace wait) */
    if ((wait && (radeon.flags & RADEON_R420)) || (radeon.flags & RADEON_R500))
        return -1;                  /* (the R500: no flips in the ring yet, the start by register: R5-1) */
    radeon_cp_reg(RADEON_WAIT_UNTIL, RADEON_WAIT_3D_IDLECLEAN | RADEON_WAIT_HOST_IDLECLEAN);
    radeon_cp_reg(RADEON_CRTC_OFFSET, byte_off);
    if (wait) {
        /* (writes between the start and the wait, or WAIT_CRTC_PFLIP may pass before the start is pending: the R300
           family's X550, and the T42's Mobility 7500, whose waited stream ran two flips a refresh (8,283 us), DFLIP's
           probe passing at once in 3 of 8 with none between; the desktop RV100 had held without them) */
        int k;
        for (k = 0; k < 8; k++)
            radeon_cp_reg(RADEON_GUI_SCRATCH_REG0 + 8u, (uint32_t)k);         /* (GUI_SCRATCH_REG2) */
        radeon_cp_reg(RADEON_WAIT_UNTIL, RADEON_WAIT_CRTC_PFLIP);
    }
    radeon_cp_reg(RADEON_GUI_SCRATCH_REG0, seq);
    radeon_cp_flush();
    return 0;
}

uint32_t radeon_flip_seen(void) { return radeon_rd(RADEON_GUI_SCRATCH_REG0); }

static uint32_t dac_saved;
static int dac_changed;

void radeon_set_ramp(const uint8_t ramp[256])
{
    int i;
    if (!radeon.mmio || (radeon.flags & RADEON_R500))
        return;                     /* (the R500's gamma is AVIVO's DC_LUT: not yet) */
    if (!dac_changed) {
        dac_saved = radeon_rd(RADEON_DAC_CNTL);
        dac_changed = 1;
    }
    radeon_wr(RADEON_DAC_CNTL, dac_saved | RADEON_DAC_8BIT_EN);
    radeon.mmio[RADEON_PALETTE_INDEX] = 0;
    for (i = 0; i < 256; i++)
        radeon_wr(RADEON_PALETTE_DATA, (uint32_t)ramp[i] * 0x010101u);
}

void radeon_ramp_off(void)
{
    int i;
    if (!radeon.mmio || !dac_changed)
        return;
    radeon.mmio[RADEON_PALETTE_INDEX] = 0;
    for (i = 0; i < 256; i++)
        radeon_wr(RADEON_PALETTE_DATA, (uint32_t)i * 0x010101u);
    radeon_wr(RADEON_DAC_CNTL, dac_saved);
    dac_changed = 0;
}

int radeon_set_pitch(int pitch_bytes)
{
    int px = pitch_bytes / bytes_of(radeon_mode_bpp ? radeon_mode_bpp : 16);
    if (px <= 0 || px % 8 || pitch_bytes % 64)
        return -1;
    if (radeon.flags & RADEON_R500) {
        radeon_wr(0x6120, (uint32_t)px);            /* (D1GRPH_PITCH, in pixels: R5-0) */
        return 0;
    }
    radeon_wr(RADEON_CRTC_PITCH, (uint32_t)(px / 8));       /* (the width / 8, as the Rage 128's) */
    return 0;
}

int radeon_vsync_wait(uint32_t timeout_us)
{
    uint32_t t0 = sys_time_us();
#if defined(MGA_OW)
    if (timeout_us < 110000u)
        timeout_us = 110000u;                       /* (Watcom's clock is the BIOS tick: 55 ms steps, two at least) */
#endif
    while (sys_inb(0x3DA) & 0x08)
        if (sys_time_us() - t0 >= timeout_us)
            return -1;
    while (!(sys_inb(0x3DA) & 0x08))
        if (sys_time_us() - t0 >= timeout_us)
            return -1;
    return 0;
}
