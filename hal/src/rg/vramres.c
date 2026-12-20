/* vramres.c - the video memory each family's layer keeps for itself, and the memory's size by the family's own means
 * (rg/vramres.h): for GLOS's VRAM manager on every card (the windowed DOS-GL plan, W0). Every number is the layer's
 * own, from its header (the device lists, the layout constants, the register names); the layers' .c files use the
 * same macros. No C library: GLOS's kernel builds this file. */
#include "rg/vramres.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include "nvidia/tnt2.h"
#include "radeon/radeon.h"
#include "radeon/regs_radeon.h"
#include "rage/r128.h"
#include "rage/regs_r128.h"
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "s3/virge.h"
#include "s3/regs_virge.h"
#include "rg/s3_dev.h"
#include "sis/regs_sis6326.h"
#include "rg/sis_dev.h"

#define VENDOR_MATROX 0x102Bu
#define VENDOR_NVIDIA 0x10DEu
#define VENDOR_ATI    0x1002u
#define VENDOR_S3     0x5333u
#define VENDOR_SIS    0x1039u
#define VENDOR_TI     0x104Cu
#define VENDOR_3DLABS 0x3D3Du

/* ---- What the layers know -------------------------------------------------------------------------------------- */

static int mga_family_of(uint16_t device)
{
#define CHIP_FAMILY(id, fam, name) if (device == (id)) return (fam);
    MGA_CHIP_LIST(CHIP_FAMILY)
#undef CHIP_FAMILY
    return MGA_FAMILY_NONE;
}

static int nv_arch(uint16_t device)        /* the TNT2 layer's family of a chip it drives, 0 for others */
{
#define CHIP_KNOWN(id, name) if (device == (id)) return TNT2_ARCH_OF(device);
    TNT2_CHIP_LIST(CHIP_KNOWN)
#undef CHIP_KNOWN
    return 0;
}

static int radeon_flags_of(uint16_t device, unsigned *flags)
{
#define CHIP_FLAGS(id, f, name) if (device == (id)) { *flags = (f); return 1; }
    RADEON_CHIP_LIST(CHIP_FLAGS)
#undef CHIP_FLAGS
    return 0;
}

/* ---- The reserved ranges --------------------------------------------------------------------------------------- */

static int add(rg_range *out, int max, int n, uint32_t off, uint32_t bytes, unsigned flags, const char *what)
{
    if (out && n < max) {
        out[n].off = off;
        out[n].bytes = bytes;
        out[n].flags = flags;
        out[n].what = what;
    }
    return n + 1;
}

int rg_vram_reserved(uint16_t vendor, uint16_t device, uint32_t vram, rg_range *out, int max)
{
    unsigned flags;
    int n = 0, arch;
    switch (vendor) {
    case VENDOR_MATROX:
        /* The Matrox cards: nothing of the HAL's in video memory while a program draws in a window (no WARP, no DMA
         * ring there: mga_glos.c); what GLOS keeps itself (the cursor, its own blocks) stays GLOS's. */
        return mga_family_of(device) != MGA_FAMILY_NONE ? 0 : -1;
    case VENDOR_NVIDIA:
        /* NV: the top TNT2_TOP_RESERVED (tnt2.h, tnt2_map): the command ring (32 KB at fb_usable, read through its DMA
         * object), the images' scratch (64 KB), the white texel and the NV34's cursor (fb_usable + 112 KB); from the
         * NV1x on also the instance memory over the top 512 KB (the objects, RAMHT, the NV30/NV40 context images). */
        if (!(arch = nv_arch(device)) || vram <= TNT2_TOP_RESERVED(arch))
            return -1;
        return add(out, max, n, vram - TNT2_TOP_RESERVED(arch), TNT2_TOP_RESERVED(arch), RG_VRES_LAYER,
                   arch >= 10 ? "the TNT2 layer's ring, scratch and texel; the instance memory (PRAMIN)"
                              : "the TNT2 layer's ring, scratch and texel");
    case VENDOR_ATI:
        /* The Rage 128: its CCE's ring and PCI GART table are in DOS memory (cce.c: a ring in video memory never
         * fetched on the P3), its cursor the caller's: nothing. */
        if (R128_IS_CHIP(device))
            return 0;
        if (!radeon_flags_of(device, &flags) || vram < (2u << 20))
            return -1;
        /* The Radeons (R100 to R500): the command processor's ring and the vertex area in DOS memory (cp.c), so in
         * video memory only: */
        if (flags & RADEON_R420)                /* the R400 family's first megabyte (rg/radeon.c's probe: a back
                                                   buffer there drew each 16x16 tile wrong, the cause unknown) */
            n = add(out, max, n, 0, 1u << 20, RG_VRES_NO_TARGET, "the R400 family's first megabyte (drawn wrong)");
        if (flags & RADEON_R300) {              /* the PCIe GART's table, 64 KB below the end of radeon.vram_bytes,
                                                   which is below the R500's cursor (cp.c; reserved on the AGP RV350
                                                   too, which keeps its table in DOS memory: one page) */
            const uint32_t top = (flags & RADEON_R500) ? RADEON_R500_CURSOR_OFF(vram) : vram;
            n = add(out, max, n, RADEON_GART_TABLE_OFF(top), RADEON_GART_TABLE_BYTES, RG_VRES_LAYER,
                    "the Radeon layer's PCIe GART table");
        }
        if (flags & RADEON_R500)                /* the AVIVO cursor's image at the top (cursor.c), over the card-dead
                                                   marker's 16 bytes too */
            return add(out, max, n, RADEON_R500_CURSOR_OFF(vram), vram - RADEON_R500_CURSOR_OFF(vram), RG_VRES_LAYER,
                       "the R500's cursor image; the card-dead marker");
        if (vram <= RADEON_DEAD_MARKER_MAX)     /* the card-dead marker's page (radeon_dead_marker_off: CONFIG_MEMSIZE's
                                                   last 16 bytes, GLOS's radeondead); a window smaller than the memory
                                                   leaves it unreachable, and this page spare */
            n = add(out, max, n, (vram - RADEON_DEAD_MARKER_BYTES) & ~4095u, 4096u, RG_VRES_LAYER,
                    "the card-dead marker (GLOS's radeondead)");
        return n;
    case VENDOR_S3:
        /* The ViRGE/DX, /GX and Trio3D: the s3 attach's cursor image (GLOS's desktop: s3_attach.c), the memory's last
         * kilobyte, of its first 4 MB (rg/s3_dev.h's RG_S3_CURSOR_OFF, the attach's own place whatever offset its
         * caller gives). DOS-GL's ViRGE back end keeps nothing of its own while GLOS's desktop has the card (its
         * programs are full screen: no window of their own on this card). */
        if (device == VIRGE_PCI_DX || device == VIRGE_PCI_TRIO3D) {
            if (vram < (1u << 20))
                return -1;
            return add(out, max, n, RG_S3_CURSOR_OFF(vram), RG_S3_CURSOR_BYTES, RG_VRES_LAYER,
                       "the s3 attach's cursor image");
        }
        /* The Savage4: the cursor's 4 KB (the shadow status, which the chip writes, in its last 32 bytes) and the COB
         * above it to the end (savage.h's SAVAGE_CURSOR_OFF: bci.c's layout). */
        if (device != SAVAGE_PCI_SAVAGE4 || vram <= SAVAGE_COB_BYTES + 4096u)
            return -1;
        return add(out, max, n, SAVAGE_CURSOR_OFF(vram), vram - SAVAGE_CURSOR_OFF(vram), RG_VRES_LAYER,
                   "the Savage4 layer's cursor, shadow status and COB");
    case VENDOR_SIS:
        /* The SiS 6326 (sis_attach.c, GLOS's desktop; sis/sis6326.h's layout): the layer's area at the top of the low
         * 4 MB, [RG_SIS_SURFACE_END, SIS6326_LOW_BYTES) = 3E0000h-400000h: its staging for images and pictures (64 KB),
         * the Turbo Queue's place (32 KB at 3F0000h) and the cursor's image (1 KB at 3FFC00h). Less than 4 MB: none
         * (the attach refuses such a card). Above 4 MB (an 8 MB card) only the 3D engine's texture reads reach: the
         * display, the 2D engine and the 3D engine's writes wrap at 4 MB. rg_vram_measure leaves the SiS to VBE's
         * figure, which is that low 4 MB (4096 KB on the P3's 8 MB card), so GLOS's manager has nothing above it. */
        if (device != SIS6326_PCI_DEVICE || vram < SIS6326_LOW_BYTES)
            return -1;
        return add(out, max, n, RG_SIS_SURFACE_END, SIS6326_LOW_BYTES - RG_SIS_SURFACE_END, RG_VRES_LAYER,
                   "the SiS layer's staging, Turbo Queue and cursor image");
    case VENDOR_TI:
    case VENDOR_3DLABS:
        /* TODO (the Permedia 2, TI 104C:3D07 or 3Dlabs 3D3D:0007, branch pm2, not on main): nothing of the layer's in
         * video memory (its cursor is the RAMDAC's); but every surface it draws or copies to has one of TI's widths
         * for its pitch (pm2_width_pp: 32 to 2048 pixels) and an 8-byte aligned start, which a lent block's pitch
         * must follow; add when it merges. */
        return -1;
    default:
        return -1;
    }
}

/* ---- The memory's size ----------------------------------------------------------------------------------------- */

#define MGA_PROBE_MAX_MB 64u            /* (the largest aperture the HAL maps: the G400's and G550's 32 MB) */

static uint32_t mga_measure(volatile void *fbp)
{
    uint32_t saved[MGA_PROBE_MAX_MB + 1], n, mb, r;
    volatile uint8_t *fb = mga_fb;
    if (!fb || (fbp && fbp != (volatile void *)fb) || mga.fb_size < (1u << 20))
        return 0;
    n = mga.fb_size >> 20;
    if (n > MGA_PROBE_MAX_MB)
        return 0;
    /* (the words mga_probe_vram writes: each megabyte's first, and the first megabyte's second) */
    for (mb = 0; mb < n; mb++)
        saved[mb] = *(volatile uint32_t *)(fb + (mb << 20));
    saved[n] = *(volatile uint32_t *)(fb + 4);
    r = mga_probe_vram();
    /* (back from the top: a megabyte that mirrors the first (an aperture larger than the memory) gives the first's
     * word back before the first's own is written last) */
    for (mb = n; mb-- > 1;)
        *(volatile uint32_t *)(fb + (mb << 20)) = saved[mb];
    *(volatile uint32_t *)(fb + 4) = saved[n];
    *(volatile uint32_t *)fb = saved[0];
    return r;
}

static uint32_t savage_measure(void)
{
    static const uint8_t mb[8] = SAVAGE_VRAM_MB;
    uint8_t crx, srx, cr38, cr39, sr08, cr36, cr68;
    unsigned k;
    crx = sys_inb(0x3D4), srx = sys_inb(0x3C4);
    sys_outb(0x3D4, SAVAGE_CR_LOCK1), cr38 = sys_inb(0x3D5);
    sys_outb(0x3D4, SAVAGE_CR_LOCK2), cr39 = sys_inb(0x3D5);
    sys_outb(0x3C4, SAVAGE_SR_LOCK), sr08 = sys_inb(0x3C5);
    sys_outb(0x3D4, SAVAGE_CR_LOCK1), sys_outb(0x3D5, SAVAGE_KEY_CR38);
    sys_outb(0x3D4, SAVAGE_CR_LOCK2), sys_outb(0x3D5, SAVAGE_KEY_CR39);
    sys_outb(0x3C4, SAVAGE_SR_LOCK), sys_outb(0x3C5, SAVAGE_KEY_SR08);
    sys_outb(0x3D4, SAVAGE_CR_CONFIG), cr36 = sys_inb(0x3D5);
    sys_outb(0x3D4, SAVAGE_CR_MEMCFG2), cr68 = sys_inb(0x3D5);
    sys_outb(0x3C4, SAVAGE_SR_LOCK), sys_outb(0x3C5, sr08);     /* (the keys as found: savage_unmap's order) */
    sys_outb(0x3D4, SAVAGE_CR_LOCK2), sys_outb(0x3D5, cr39);
    sys_outb(0x3D4, SAVAGE_CR_LOCK1), sys_outb(0x3D5, cr38);
    sys_outb(0x3C4, srx), sys_outb(0x3D4, crx);
    k = (unsigned)cr36 >> 5;
    if (SAVAGE_VRAM_8MB_QUIRK(k, cr68))
        return 8u << 20;
    return (uint32_t)mb[k] << 20;
}

/* The ViRGE/DX, /GX and Trio3D: CR36 by X.Org's table (RG_S3_CR36_BYTES, the s3 attach's own measure), through the
   VGA's ports (the card the VGA's) with S3's key for CR2D-CR3F (CR38) opened, it and the index put back as found */
static uint32_t virge_measure(uint16_t device)
{
    uint8_t crx, cr38, cr36;
    crx = sys_inb(0x3D4);
    sys_outb(0x3D4, VIRGE_CR_LOCK1), cr38 = sys_inb(0x3D5);
    sys_outb(0x3D5, 0x48);
    sys_outb(0x3D4, 0x36), cr36 = sys_inb(0x3D5);
    sys_outb(0x3D4, VIRGE_CR_LOCK1), sys_outb(0x3D5, cr38);
    sys_outb(0x3D4, crx);
    return RG_S3_CR36_BYTES(device, cr36);
}

uint32_t rg_vram_measure(uint16_t vendor, uint16_t device, volatile void *mmio, volatile void *fb, uint32_t fb_bytes)
{
    const volatile uint32_t *r = (const volatile uint32_t *)mmio;
    unsigned flags;
    uint32_t v, aper;
    int arch;
    (void)fb_bytes;
    switch (vendor) {
    case VENDOR_MATROX:
        return mga_family_of(device) != MGA_FAMILY_NONE ? mga_measure(fb) : 0;
    case VENDOR_NVIDIA:
        if (!(arch = nv_arch(device)) || !r)
            return 0;
        if (arch >= 10)
            return TNT2_NV10_VRAM(r[TNT2_PFB_SIZE / 4]);
        v = r[TNT2_PFB_BOOT0 / 4];
        if (v & 0x100)
            return TNT2_NV4_VRAM_STRAP(v);
        {
            static const uint32_t mb[4] = TNT2_NV4_VRAM_MB;
            return mb[v & 3] << 20;
        }
    case VENDOR_ATI:
        if (!r)
            return 0;
        if (R128_IS_CHIP(device)) {
            v = r[R128_CONFIG_MEMSIZE / 4];
            return R128_VRAM_SANE(v) ? v : R128_VRAM_GUESS;
        }
        if (!radeon_flags_of(device, &flags))
            return 0;
        v = r[RADEON_CONFIG_MEMSIZE / 4];
        if (!RADEON_VRAM_SANE(v))
            v = RADEON_VRAM_GUESS;
        aper = r[RADEON_CONFIG_APER_SIZE / 4];
        if (aper >= (1u << 20) && v > aper)
            v = aper;
        return v;
    case VENDOR_S3:
        if (device == VIRGE_PCI_DX || device == VIRGE_PCI_TRIO3D)
            return virge_measure(device);
        return device == SAVAGE_PCI_SAVAGE4 ? savage_measure() : 0;
    default:
        return 0;
    }
}
