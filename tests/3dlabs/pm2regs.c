/* pm2regs.c - PM2REGS: the Permedia 2's engine state as the next program finds it, by reads alone (bench E's slower
 * windowed presents after a glos kill, 2026-12-24: docs/3dlabs.md, "A killed program's Sync tag").
 *
 *   PM2REGS [label]
 *
 * Reads, and nothing else: PCI configuration 00h-18h of the first Permedia 2 (CF8h/CFCh, as PM2PROBE); region 0
 * (BAR0's first 64 KB): the control registers (ResetStatus, IntEnable, IntFlags, InFIFOSpace, OutFIFOWords sampled
 * five times over 40 ms, DMAAddress, DMACount, ErrorFlags, FIFODiscon, ChipConfig), MemConfig, VideoControl and
 * LineCount; then, only while the engine reads idle before and after (no input DMA counted, the input FIFO empty, the
 * graphics processor not active), the graphics registers the layer's state sets (FilterMode, StatisticMode and the
 * units' modes). Never: the output FIFO itself (region 0 + 0x2000: each read takes a word out), any write to the card,
 * any BIOS call (a card whose VGA is off hangs in one: GLOS's own modes leave it off). GLOS's window mark, so GLOS runs
 * it in its system VM (the card's own registers).
 *
 * Lines: PM2REGS-CTL, PM2REGS-OUT, PM2REGS-GP (or why the graphics registers weren't read). */
#include "hx.h"
#include "mga/sys.h"
#include "3dlabs/regs_pm2.h"
#include <stdio.h>
#include <string.h>

#ifndef HX_BUILD_ID
#  define HX_BUILD_ID "unknown"
#endif

__attribute__((used)) char __pm2_glwin_mark[16] = { 'G', 'L', 'O', 'S', '-', 'G', 'L', 'W', 0, 1 };

static volatile uint32_t *r0;

static uint32_t pci_read32(int bus, int dev, int reg)
{
    sys_outl(0xCF8, 0x80000000u | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (uint32_t)(reg & 0xFC));
    return sys_inl(0xCFC);
}

static uint32_t rd(uint32_t off)
{
    if (off >= 0x2000u && off < 0x3000u)       /* (the output FIFO: never) */
        return 0xDEADDEADu;
    return r0[off >> 2];
}

static int idle(void)
{
    return !(rd(PM2_R0_DMA_COUNT) & 0xFFFFu) && rd(PM2_R0_IN_FIFO_SPACE) >= 256u &&
           !(rd(PM2_R0_FIFO_DISCON) & 0x80000000u);
}

int main(int argc, char **argv)
{
    static const struct { const char *name; uint32_t reg; } gp[] = {
        { "FilterMode", PM2_FILTER_MODE }, { "StatisticMode", PM2_STATISTIC_MODE },
        { "RasterizerMode", PM2_RASTERIZER_MODE }, { "ScissorMode", PM2_SCISSOR_MODE },
        { "AreaStippleMode", PM2_AREA_STIPPLE_MODE }, { "TextureAddressMode", PM2_TEXTURE_ADDR_MODE },
        { "TextureReadMode", PM2_TEXTURE_READ_MODE }, { "TextureColorMode", PM2_TEXTURE_COLOR_MODE },
        { "FogMode", PM2_FOG_MODE }, { "ColorDDAMode", PM2_COLOR_DDA_MODE }, { "AlphaBlendMode", PM2_ALPHA_BLEND_MODE },
        { "DitherMode", PM2_DITHER_MODE }, { "LogicalOpMode", PM2_LOGICAL_OP_MODE },
        { "LBReadMode", PM2_LB_READ_MODE }, { "LBWriteMode", PM2_LB_WRITE_MODE }, { "Window", PM2_WINDOW },
        { "StencilMode", PM2_STENCIL_MODE }, { "DepthMode", PM2_DEPTH_MODE }, { "FBReadMode", PM2_FB_READ_MODE },
        { "FBWriteMode", PM2_FB_WRITE_MODE }, { "FBReadPixel", PM2_FB_READ_PIXEL },
        { "FBWindowBase", PM2_FB_WINDOW_BASE }, { "YUVMode", PM2_YUV_MODE },
    };
    char line[300], *hxv[8];
    const char *label = "-";
    int bus, dev, found = 0, i, j, k, hxc = 0, n;
    uint32_t id = 0, cmd = 0, bar0 = 0, out[5], v[sizeof gp / sizeof gp[0]];

    hxv[hxc++] = argv[0];
    for (i = 1; i < argc && hxc < 7; i++)
        if (argv[i][0] == '-')
            hxv[hxc++] = argv[i];               /* (hx's own switches) */
        else
            label = argv[i];
    hxv[hxc] = NULL;
    hx_init(hxc, hxv, "pm2regs");
    for (bus = 0; bus < 8 && !found; bus++)
        for (dev = 0; dev < 32 && !found; dev++) {
            id = pci_read32(bus, dev, 0x00);
            if (id == (PM2_PCI_VENDOR_TI | (uint32_t)PM2_PCI_TVP4020 << 16) ||
                id == (PM2_PCI_VENDOR_3DLABS | (uint32_t)PM2_PCI_PERMEDIA2 << 16)) {
                found = 1;
                cmd = pci_read32(bus, dev, 0x04);
                bar0 = pci_read32(bus, dev, 0x10) & 0xFFFFFFF0u;
                hx_log("PM2REGS-PCI %s %02x:%02x.0 id=%08lx cmd=%04lx bar0=%08lx", label, bus, dev,
                       (unsigned long)id, (unsigned long)(cmd & 0xFFFFu), (unsigned long)bar0);
            }
        }
    if (!found || !bar0 || !(cmd & 2u)) {
        hx_log("PM2REGS %s no Permedia 2 with memory decoding on", label);
        hx_done(1);
    }
    r0 = (volatile uint32_t *)sys_map_phys(bar0, PM2_R0_MAP_BYTES);
    if (!r0) {
        hx_log("PM2REGS %s region 0 at %08lx not mapped", label, (unsigned long)bar0);
        hx_done(1);
    }
    if (rd(PM2_R0_RESET_STATUS) & 0x80000000u) {
        hx_log("PM2REGS %s a reset under way: nothing more read", label);
        hx_done(1);
    }
    hx_log("PM2REGS-CTL %s reset=%08lx int_enable=%08lx int_flags=%08lx in_fifo_space=%lu out_fifo_words=%lu "
           "dma_address=%08lx dma_count=%08lx error_flags=%08lx", label, (unsigned long)rd(PM2_R0_RESET_STATUS),
           (unsigned long)rd(PM2_R0_INT_ENABLE), (unsigned long)rd(PM2_R0_INT_FLAGS),
           (unsigned long)rd(PM2_R0_IN_FIFO_SPACE), (unsigned long)rd(PM2_R0_OUT_FIFO_WORDS),
           (unsigned long)rd(PM2_R0_DMA_ADDRESS), (unsigned long)rd(PM2_R0_DMA_COUNT),
           (unsigned long)rd(PM2_R0_ERROR_FLAGS));
    hx_log("PM2REGS-CTL %s fifo_discon=%08lx chip_config=%08lx mem_config=%08lx video_control=%08lx line=%lu", label,
           (unsigned long)rd(PM2_R0_FIFO_DISCON), (unsigned long)rd(PM2_R0_CHIP_CONFIG),
           (unsigned long)rd(PM2_R0_MEM_CONFIG), (unsigned long)rd(PM2_R0_VIDEO_CONTROL),
           (unsigned long)(rd(PM2_R0_LINE_COUNT) & 0x7FFu));
    for (i = 0; i < 5; i++) {
        out[i] = rd(PM2_R0_OUT_FIFO_WORDS);
        if (i < 4)
            sys_delay_us(10000u);
    }
    hx_log("PM2REGS-OUT %s out_fifo_words %lu %lu %lu %lu %lu (10 ms apart)", label, (unsigned long)out[0],
           (unsigned long)out[1], (unsigned long)out[2], (unsigned long)out[3], (unsigned long)out[4]);
    if (!idle()) {
        hx_log("PM2REGS-GP %s not read: the engine busy (in_fifo_space=%lu dma_count=%08lx fifo_discon=%08lx)", label,
               (unsigned long)rd(PM2_R0_IN_FIFO_SPACE), (unsigned long)rd(PM2_R0_DMA_COUNT),
               (unsigned long)rd(PM2_R0_FIFO_DISCON));
        hx_done(0);
    }
    for (i = 0; i < (int)(sizeof gp / sizeof gp[0]); i++)
        v[i] = rd(gp[i].reg);
    k = idle();
    for (j = 0; j < (int)(sizeof gp / sizeof gp[0]); j += 8) {     /* (8 a line: hx's lines are 300 bytes) */
        n = snprintf(line, sizeof line, "PM2REGS-GP %s idle=%d", label, k);
        for (i = j; i < j + 8 && i < (int)(sizeof gp / sizeof gp[0]); i++)
            n += snprintf(line + n, sizeof line - (size_t)n, " %s=%08lx", gp[i].name, (unsigned long)v[i]);
        hx_log("%s", line);
    }
    sys_unmap_phys(r0, PM2_R0_MAP_BYTES);
    hx_done(0);
    return 0;
}
