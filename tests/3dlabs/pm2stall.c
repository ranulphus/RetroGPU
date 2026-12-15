/* pm2stall.c - PM2STALL: the Permedia 2's engine stalled on purpose, so that GLOS's settle (rg_engine_settle,
 * hal/src/rg/settle.c, at a killed program's end) finds it stuck and takes its RESET path. An input DMA transfer whose
 * first word is SuspendUntilFrameBlank, started while the timing generator is off (VideoControl bit 0 clear): no frame
 * blank comes, so the graphics processor waits, the input FIFO fills and the transfer stops with words left (DMACount
 * not 0). The rest of the transfer is one register, FBBlockColor, written with 0 again and again (TI's hold format):
 * what the settle's reset lets through after it draws nothing - the reset processor, its header gone, reads those
 * zeros as pairs of tag 0 (StartXDom) and 0.
 *
 *   PM2STALL [stall=text|640] [words=N] [hold=S]
 *     text (the default): in the BIOS's text mode, where VideoControl is 0 already (the VGA displays; the GP's timing
 *       generator is off): the display's registers stay GLOS's snapshot, so after a RESET that keeps them GLOS puts
 *       back only MemConfig, and the screen stays as it is.
 *     640: the layer's 640x480x16, then VideoControl's enable cleared (the screen dark until GLOS's put-back): its
 *       ChipConfig, VClkCtl and VideoControl then differ from the reset's own values (26h, 0, 0), so GLOS's
 *       "settled: found" line shows whether the reset kept them.
 *     words: the transfer's length (4096; 512 to 7000). hold: seconds it waits for the kill (120).
 *
 * In GLOS's system VM (glos run: the layer refuses the DMA where VDS is present), then `glos kill` once it says
 * PM2STALL-WAITING. If no kill comes within hold seconds it ends the stall itself: the layer's soft reset (the
 * transfer drained into the reset processor; MemConfig and BootAddress the BIOS's again), the DMA stopped, the mode put
 * back.
 *
 * Lines: PM2STALL-BEFORE (as found: the display's registers, MemConfig, BootAddress, Count over 2 ms; the RAMDAC's 06h,
 * 18h, 19h, 1Eh and its clock registers 20h-22h, 29h, 30h-33h - 20h-22h and 30h-32h are write-only and read 0),
 * PM2STALL-LEFT (the display's registers as it leaves them, just before the transfer), PM2STALL-STALLED (DMACount the
 * same and not 0 for 500 ms), PM2STALL-WAITING, PM2STALL-HELD each second, PM2STALL-NOSTALL (the transfer ran through),
 * PM2STALL-UNSTALLED. Tests "stall" and, without a kill, "unstall". */
#include "pm2util.h"
#include <stdlib.h>

static uint32_t dma_count(void) { return pm2_rd(PM2_R0_DMA_COUNT) & 0xFFFFu; }

static void regs_line(const char *what, uint32_t t_ms)
{
    say("PM2STALL-%s t_ms=%lu vclk_ctl=%08lx chip_config=%08lx video_control=%08lx dma_count=%lu in_fifo_space=%lu "
        "fifo_discon=%08lx mem_config=%08lx", what, (unsigned long)t_ms, (unsigned long)pm2_rd(PM2_R0_VCLK_CTL),
        (unsigned long)pm2_rd(PM2_R0_CHIP_CONFIG), (unsigned long)pm2_rd(PM2_R0_VIDEO_CONTROL),
        (unsigned long)dma_count(), (unsigned long)pm2_rd(PM2_R0_IN_FIFO_SPACE),
        (unsigned long)pm2_rd(PM2_R0_FIFO_DISCON), (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG));
}

static void stall_end(int in_mode, int code)
{
    pm2_dma_stop();                             /* (idle by now: the buffer freed, bus mastering as found) */
    pm2u_end(in_mode);
    finish(code);
}

int main(int argc, char **argv)
{
    static const uint8_t dac_idx[] = { 0x06, 0x18, 0x19, 0x1E, 0x20, 0x21, 0x22, 0x29, 0x30, 0x31, 0x32, 0x33 };
    const char *how = "text", *why;
    char dac[128];
    int words = 4096, hold = 120, mode640, i, n;
    uint32_t c0, c1, sb, t0, d0, d1;
    for (i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "stall=", 6)) how = argv[i] + 6;
        else if (!strncmp(argv[i], "words=", 6)) words = atoi(argv[i] + 6);
        else if (!strncmp(argv[i], "hold=", 5)) hold = atoi(argv[i] + 5);
    }
    words = words < 512 ? 512 : words > 7000 ? 7000 : words;
    mode640 = !strcmp(how, "640");
    hx_init(1, argv, "pm2stall");
    if (pm2u_start("PM2STALL") < 0)
        finish(1);
    c0 = pm2_rd(PM2_R0_COUNT);
    pm2u_wait_us(2000u);
    c1 = pm2_rd(PM2_R0_COUNT);
    for (i = 0, n = 0; i < (int)sizeof dac_idx; i++)
        n += snprintf(dac + n, sizeof dac - (size_t)n, " %02x=%02x", dac_idx[i], pm2_dac_read(dac_idx[i]));
    say("PM2STALL-BEFORE vclk_ctl=%08lx chip_config=%08lx video_control=%08lx mem_config=%08lx boot_address=%08lx "
        "count_2ms=%lu dac%s", (unsigned long)pm2_rd(PM2_R0_VCLK_CTL), (unsigned long)pm2_rd(PM2_R0_CHIP_CONFIG),
        (unsigned long)pm2_rd(PM2_R0_VIDEO_CONTROL), (unsigned long)pm2_rd(PM2_R0_MEM_CONFIG),
        (unsigned long)pm2_rd(PM2_R0_BOOT_ADDRESS), (unsigned long)(c1 - c0), dac);
    if (mode640) {
        if (pm2_set_mode(640, 480, 16) != 0) {
            check("stall", 0, "no 640x480x16 mode");
            stall_end(1, 1);
        }
        pm2_wr(PM2_R0_VIDEO_CONTROL, pm2_rd(PM2_R0_VIDEO_CONTROL) & ~PM2_VC_ENABLE);
    } else if (pm2_rd(PM2_R0_VIDEO_CONTROL) & PM2_VC_ENABLE) {
        check("stall", 0, "the timing generator is on in text mode (VideoControl %08lx): not stalled",
              (unsigned long)pm2_rd(PM2_R0_VIDEO_CONTROL));
        stall_end(0, 1);
    }
    if (pm2_dma_start(64u, 0, &why) <= 0 || pm2_dead) {
        check("stall", 0, "the input DMA %s", pm2_dead ? "not started: the engine didn't answer its Sync" : why);
        stall_end(mode640, 1);
    }
    sb = pm2_rd(PM2_R0_SCREEN_BASE);            /* (taken as ScreenBase should a blank come: the start as it is) */
    regs_line("LEFT", 0);
    /* the transfer, written whole before it starts (well inside one half of the 64 KB buffer: no kick meanwhile) */
    pm2_wr(PM2_SUSPEND_UNTIL_FRAME_BLANK, sb);
    for (i = 0; i < words; i++)
        pm2_wr(PM2_FB_BLOCK_COLOR, 0);
    (void)pm2_dma_flush(0);
    t0 = sys_time_us();
    pm2u_wait_us(50000u);
    d0 = dma_count();
    pm2u_wait_us(500000u);
    d1 = dma_count();
    if (!d1 || d1 != d0) {
        regs_line("NOSTALL", (sys_time_us() - t0) / 1000u);
        check("stall", 0, "the transfer ran on (DMACount %lu after 50 ms, %lu after 550): no stall without a frame "
              "blank", (unsigned long)d0, (unsigned long)d1);
        stall_end(mode640, 1);
    }
    regs_line("STALLED", (sys_time_us() - t0) / 1000u);
    check("stall", 1, "DMACount %lu of %d words held for 500 ms (InFIFOSpace %lu, FIFODiscon %08lx)", (unsigned long)d1,
          words + 3, (unsigned long)pm2_rd(PM2_R0_IN_FIFO_SPACE), (unsigned long)pm2_rd(PM2_R0_FIFO_DISCON));
    say("PM2STALL-WAITING for the kill (glos kill), %d s at most", hold);
    for (i = 1; i <= hold; i++) {
        pm2u_wait_us(1000000u);
        regs_line("HELD", (sys_time_us() - t0) / 1000u);
    }
    /* no kill: the layer's soft reset ends it (bus mastering on: the transfer drains into the reset processor) */
    i = pm2_soft_reset();
    pm2u_wait_us(100000u);
    regs_line("UNSTALLED", (sys_time_us() - t0) / 1000u);
    check("unstall", i == 0 && !dma_count(), "not killed in %d s: the soft reset %s, DMACount %lu", hold,
          i == 0 ? "ended" : "never ended", (unsigned long)dma_count());
    stall_end(mode640, i == 0 && !dma_count() ? 0 : 1);
    return 0;
}
