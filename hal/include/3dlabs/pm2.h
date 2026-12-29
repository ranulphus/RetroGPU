/* pm2.h - RetroGPU's 3Dlabs Permedia 2 register layer (docs/3dlabs.md; the SiS 6326 and Permedia 2 plan's PM1):
 * finding and mapping the chip (bench E's Creative CT6610, TI's TVP4020), the input FIFO and the Sync, modes the
 * layer sets itself (the BIOS's VBE has only 640x400 and 640x480 at 8 bits, banked: PM0), the display start, 2D
 * through the one pipeline's rectangle primitive, and the RAMDAC's cursor. Sequences from X.Org's xf86-video-glint
 * 1.2.9 (pm2_dac.c, pm2_accel.c, glint_driver.c; MIT/X11) and NetBSD's pm2fb (BSD), facts from TI's references
 * (private: facts only). Port-neutral: only mga/sys.h's platform calls.
 *
 * Hazards the layer keeps to: region 0's 0x2000-0x2FFF (the output FIFO) is read only in pm2_sync and only when
 * OutFIFOWords says a word is there; the graphics registers (0x8000 up) are read only after a Sync (pm2_gp_read);
 * every wait is bounded, and a wait that runs out marks the engine dead (pm2_dead): no more FIFO writes, while the
 * direct registers (the timing generator, the RAMDAC, the VGA's) are still put back at pm2_text_mode. */
#ifndef PM2_PM2_H
#define PM2_PM2_H
#include <stdint.h>
#include "mode/timing.h"
#include "3dlabs/regs_pm2.h"
#include "3dlabs/tri.h"

typedef struct {
    int bus, dev;
    uint16_t vendor, device_id;
    uint8_t revision;
    uint16_t pci_command;
    uint32_t r0_phys;               /* BAR0: region 0 (the registers) */
    uint32_t ap1_phys, fb_phys;     /* BAR1 and BAR2, the two 8 MB apertures; BAR2 the frame buffer (X.Org's) */
    uint32_t vram_bytes;            /* MemConfig's banks x 2 MB */
    uint32_t fifo_idle;             /* InFIFOSpace at pm2_map (the FIFO empty) */
    volatile uint32_t *r0;          /* region 0's first 64 KB */
    volatile uint8_t *fb;           /* vram_bytes of BAR2 */
} pm2_chip;

extern pm2_chip pm2;
/* 1 once a FIFO wait or a Sync ran out: from then on nothing goes into the FIFO */
extern int pm2_dead;
/* (a test's log of the layer's steps, each called before the step runs) */
extern void (*pm2_trace)(const char *step, uint32_t a, uint32_t b);

/* ---- chip.c */
int  pm2_find(void);                /* 0: a Permedia 2 (TI's 104C:3D07 or 3Dlabs' 3D3D:0007) on PCI buses 0-7 */
/* 0: region 0 and the frame buffer mapped (reads only: memory decoding as the BIOS left it, no reset under way,
   MemConfig's size) */
int  pm2_map(void);
/* Why pm2_map last failed (PM2_MAP_OK: it didn't). A map refused (PM2_MAP_REGS, PM2_MAP_FB) is what a GLOS machine
   gives a program while GLOS doesn't know the card as the PC's display (its DPMI 0800h takes only that card's BARs) */
enum { PM2_MAP_OK, PM2_MAP_DECODING, PM2_MAP_REGS, PM2_MAP_RESET, PM2_MAP_NO_CHIP, PM2_MAP_FB };
extern int pm2_map_fail;
const char *pm2_map_why(void);
void pm2_unmap(void);
uint32_t pm2_pci_read(int reg);
/* Whether the VGA's I/O ports are the card's: port 3C8h written (the DAC's write index) must show in region 0's copy
   of the same register (0x4000), then both put back as found. Under GLOS (API 2.22 on) an unmarked DOS program runs
   in an NDOS machine whose VGA ports are virtual until it goes full screen: there the write doesn't reach the card.
   1 real, 0 virtual; *was, *seen what region 0 read before and after the port's write of was ^ A5h. Done once, at the
   first mode set too (pm2_set_mode refuses virtual ports). */
int  pm2_ports_real(uint8_t *was, uint8_t *seen);
/* ChipConfig as read now (0 unmapped), and whether its VGA bit (the SVGA subsystem, 02h) is on. Off at open, the
   card was left in one of the layer's modes by a program that was killed (a mode set turns it off, as X does, and
   the restore turns it on before anything else of the VGA's): the BIOS can't reach the card then (the bench E hang
   of 2026-12-11: its VBE call spun with interrupts off), and what the layer would save as "found" is the killed
   program's mode. The device and the probes refuse to open (pm2_set_mode too), and nothing calls INT 10h. */
uint32_t pm2_chip_config(void);
int  pm2_vga_on(void);
/* (a capture of the graphics registers' writes, pairs of offset and value, while pm2_cap points somewhere: the
   device's DGL_PM2_CAPTURE, a frame's for PM2FILL's replay) */
extern uint32_t *pm2_cap;
extern uint32_t pm2_cap_n, pm2_cap_max;
/* (dma.c: while pm2_dma_on a graphics register's write goes into the DMA buffer, the room pm2_fifo_wait reserved;
   the chip fetches it. As a tag/data pair (TI's hold format with a count of one); with pm2_dma_pack (the default)
   a write whose tag follows the open header's last joins it - TI PRM 3.2.4's increment format, the count in bits
   16-31, mode 1 in bits 14-15: a vertex store's slots, a run of state - and a write to the same tag again joins it
   in the hold format (an image's or the LUT's data). The header stays open only until its words are handed to the
   chip (a kick: pm2_dma_hdr PM2_DMA_NO_HDR), so the chip never reads a count that grows afterwards.) */
extern int pm2_dma_on, pm2_dma_pack;
extern uint32_t *pm2_dma_buf, pm2_dma_wp, pm2_dma_hdr, pm2_dma_last;
#define PM2_DMA_NO_HDR      0xFFFFFFFFu
#define PM2_DMA_DEFAULT_KB  256u            /* (each half 32 K words: a transfer is under DMACount's 64 K) */
#define PM2_DMA_MAX_KB      256u
static inline void pm2_dma_put(uint32_t tag, uint32_t v)
{
    uint32_t *const b = pm2_dma_buf;
    const uint32_t hi = pm2_dma_hdr;
    if (hi != PM2_DMA_NO_HDR) {
        const uint32_t h = b[hi];
        if (tag == pm2_dma_last + 1u && ((h & 0xC000u) == 0x4000u || h < 0x4000u)) {
            b[hi] = (h | 0x4000u) + 0x10000u, pm2_dma_last = tag, b[pm2_dma_wp++] = v;     /* (increment) */
            return;
        }
        if (tag == pm2_dma_last && !(h & 0xC000u)) {
            b[hi] = h + 0x10000u, b[pm2_dma_wp++] = v;                                     /* (hold) */
            return;
        }
    }
    if (pm2_dma_pack)
        pm2_dma_hdr = pm2_dma_wp, pm2_dma_last = tag;
    b[pm2_dma_wp] = tag, b[pm2_dma_wp + 1u] = v, pm2_dma_wp += 2u;
}
#ifndef PM2_IO
/* Region 0's direct registers. A read of the output FIFO (0x2000-0x2FFF) or of a graphics register (0x8000 up)
   is refused here (0xDEADDEAD): see pm2_sync and pm2_gp_read. */
static inline uint32_t pm2_rd(uint32_t off)
{
    if ((off >= 0x2000u && off < 0x3000u) || off >= 0x8000u)
        return 0xDEADDEADu;
    return pm2.r0[off >> 2];
}
static inline void pm2_wr(uint32_t off, uint32_t v)
{
    if (pm2_dma_on && off >= 0x8000u)
        pm2_dma_put((off - 0x8000u) >> 3, v);
    else
        pm2.r0[off >> 2] = v;
    if (pm2_cap && off >= 0x8000u && pm2_cap_n + 2u <= pm2_cap_max)
        pm2_cap[pm2_cap_n] = off, pm2_cap[pm2_cap_n + 1u] = v, pm2_cap_n += 2u;
}
#endif
/* The RAMDAC's indexed registers (the index through the write address, the data at 0x4050; X's delay before a
   read), the palette (768 bytes, R G B), the VGA's sequencer and graphics controller (their index ports put
   back as found) */
uint8_t pm2_dac_read(uint8_t index);
void    pm2_dac_write(uint8_t index, uint8_t value);
void    pm2_palette_read(uint8_t rgb[768]);
void    pm2_palette_write(const uint8_t rgb[768]);
uint8_t pm2_sr_read(uint8_t index);
void    pm2_sr_write(uint8_t index, uint8_t value);
uint8_t pm2_gr_read(uint8_t index);
void    pm2_gr_write(uint8_t index, uint8_t value);

/* ---- wait.c: the bounded waits' clock (the SiS 6326 lane's lesson, docs/sis.md, 2026-12-11). Under GLOS each
   sys_time_us (DJGPP's uclock: PIT port reads between cli and sti, each trapped) costs tens of microseconds, and its
   time can leap when the timer ticks GLOS held back during a BIOS call arrive at once. So a wait polls 256 times
   before it reads the clock, then reads it every 64 polls, and gives up only when the clock says the time is over
   AND min_polls polls have run (each poll a PCI read or more: enough of them that the time really passed). Use:
   pm2_wait w = { 0, 0, 0 }; while (!done()) if (pm2_wait_over(&w, timeout_us, n)) give up. */
typedef struct { uint32_t polls, t0, elapsed; } pm2_wait;
int  pm2_wait_over(pm2_wait *w, uint32_t timeout_us, uint32_t min_polls);
#define PM2_POLLS_PER_US    4u      /* min_polls a microsecond of the bound: a poll of one register */
#define PM2_DAC_POLLS_PER_US 1u     /* ... of a RAMDAC indexed register (a write and six reads) */
extern uint32_t pm2_wait_polls, pm2_wait_clocks;
extern uint32_t pm2_fifo_reads;     /* InFIFOSpace reads by pm2_fifo_wait (it remembers the room: pm2_fifo_forget) */
void pm2_fifo_forget(void);
extern unsigned pm2_fifo_backoff_us, pm2_fifo_burst;   /* (PM2FILL's variants; 0 by default) */    /* counted since the start (the probes print them) */

/* ---- fifo.c: the input FIFO, the Sync */
int  pm2_fifo_wait(unsigned n);     /* room for n words (n <= 256), waited for up to 1 s: 0, or -1 (dead) */
/* DMACount 0, FilterMode passing Sync, Sync, then the output FIFO read (only while it holds words) until the Sync
   tag comes back: everything before it done. 0, or -1 (dead) */
int  pm2_sync(uint32_t timeout_us);
int  pm2_idle(void);                /* 1: no DMA, the FIFO empty, the GP not active (a look: no Sync) */
/* Words in the output FIFO that no Sync waits for, read out (a killed program's Sync tag, which would end every later
   pm2_sync one Sync early): with the engine idle within us microseconds (0: idle now), at most 4096, each read while
   OutFIFOWords says a word is there. The words read, or -1 with the engine busy (nothing read). Cold: opens, attaches */
int  pm2_out_fifo_drop(uint32_t us);
extern unsigned pm2_sync_extra;     /* words other than the Sync tag the last pm2_sync drained */
extern int pm2_quiet;               /* nothing written to the FIFO since the last pm2_sync came back (the engine idle) */
uint32_t pm2_error_flags(int clear);/* ErrorFlags (bit 0: a write to a full FIFO), cleared if asked */
uint32_t pm2_gp_read(uint32_t reg); /* a graphics register after a Sync; 0xDEADDEAD if the Sync failed */
/* Frame fences (the device's async swap: docs/3dlabs.md, "The async swap"). Each swap's serial goes into the stream
   after its queued flip (pm2_3d_fence), and the host reads the slot in video memory, never the output FIFO. issue:
   the next serial, its swap's time kept. extend: the slot's raw read (16 or 32 bits) to the serial it means; one ahead
   of the issued or behind the seen is junk (the done kept). advance: done moved on to d (forward only, the issued at
   most), each serial passed timed from its swap (lag: as the host saw it; the last four kept). */
typedef struct {
    uint32_t issued, done;
    uint32_t t_us[4];
    uint32_t lag_us, lag_max_us, lag_n;
} pm2_fences;
/* The pace a fence is read at while waited for: pace_look says, at each poll, whether to read the slot now. shown
   (the slot after a flip, which changes only at a blank): 64 polls after the poll that finds the vertical blank begun
   (in_blank: LineCount below VbEnd), and at the poll that finds it ended; else every 128 polls; tight: every poll.
   Zero the struct before a wait. */
typedef struct {
    uint32_t n, due;
    int was_blank;
} pm2_fence_pace;
int pm2_fence_pace_look(pm2_fence_pace *p, int shown, int in_blank, int tight);
uint32_t pm2_fence_issue(pm2_fences *f, uint32_t now_us);
uint32_t pm2_fence_extend(const pm2_fences *f, uint32_t raw, int bits);
void     pm2_fence_advance(pm2_fences *f, uint32_t d, uint32_t now_us);

/* ---- mode.c: modes through the timing generator, the pixel PLL and the RAMDAC */

/* The widths every buffer is addressed at (TI's table of partial products, PP0-PP2 summing 16 << PPn; width.c): the
   smallest at least px, its PP0-PP2 field (FBReadMode, LBReadMode, TextureMapFormat) in *pp; 0 above 2048 */
unsigned pm2_width_pp(unsigned px, uint32_t *pp);

/* The pixel PLL (A, B and C alike): DClk = ref x M / N / 2^P, ref 14.318 MHz; X.Org's search (pm2_dac.c:
   N 2..14, M 2..255, the VCO ref x M / N within 110-250 MHz, P from 0 up, the nearest in its integer kHz, the
   first of equals kept) with P to 3 (TI's field is two bits; X tries 4, never the nearest at 13.75 MHz and up) */
#define PM2_REF_KHZ         14318u
#define PM2_VCO_MIN_KHZ     110000u
#define PM2_VCO_MAX_KHZ     250000u
#define PM2_DCLK_MAX_KHZ    230000u     /* the RAMDAC's (TI: DClk cycle 4.3 ns at least) */
#define PM2_PLL_MAX_PPM     5000u       /* refused further than 0.5% from the clock asked for (VESA's tolerance) */
struct pm2_pll {
    uint8_t m, n, p;                /* the registers get M, N and P | 8 (the enable) */
    uint32_t vco_khz, khz;          /* X's integer arithmetic */
    uint32_t hz;                    /* from 14.31818 MHz exactly */
    int32_t err_ppm;                /* hz against the clock asked for */
};
/* 0, or -1: khz outside 13.75-230 MHz, or nothing within 0.5% */
int  pm2_pll_compute(uint32_t khz, struct pm2_pll *out);
/* The system clock (MClk: the core's and the SGRAM's; mclk.c). measure: Count's rate against the host's clock over us
   (kHz). set: to khz (83 MHz at most; the PLL's value at or just below it, the smallest N within 1%), the SGRAM's
   timings (NEC uPD481850's sheet) for that clock set first; -2 when the clock found isn't the power-on 50.11 MHz (it
   couldn't be put back), -1 refused or no lock (put back). restore: the power-on clock, then the BIOS's timings
   (pm2_text_mode does it first); 1 put back and locked, -1 put back without a lock, 0 nothing to put back;
   pm2_mclk_restored_khz then Count's rate (20 ms). mem_config: the MemConfig set would write. tras_ns, n: PM2FILL's
   A/B overrides (0: 84 ns; the smallest N). */
extern unsigned pm2_mclk_tras_ns, pm2_mclk_n;
/* The last change's failed read-back (MemConfig, BootAddress, Count's rate), or NULL. set returns -3 then (put back);
   restore returns 2 (recovered by the soft reset) or -1 (not: a power cycle). */
extern const char *pm2_mclk_trouble;
extern uint32_t pm2_mclk_restored_khz;
uint32_t pm2_mclk_measure_khz(uint32_t us);
int  pm2_mclk_set(uint32_t khz, struct pm2_pll *got);
/* The default (the owner, 2026-12-14): 75 MHz (74.45: M 52 N 5 P 1, MemConfig a8c380ba) on the board it's proven on,
   83 only when asked. proven: Creative's CT6610 (PCI subsystem 1102:100F, read at config 2Ch) with the BIOS's
   settings taken at the first map (MemConfig a6002021h, BootAddress 20h). choose: DGL_PM2_MCLK's word (NULL or empty:
   the default) to the MHz asked for, 0 = the power-on clock kept (0 and 50 say so; above 83 or below 40 refused).
   power_on: a clock found other than the power-on one that this program didn't raise (left by a program that never
   put it back, a warm boot keeping the PLL) put back first, GLOS's guard's sequence, read back: 0, or -1. */
#define PM2_MCLK_DEFAULT_MHZ    75u
#define PM2_CT6610_SUBSYSTEM    0x100F1102u
#define PM2_CT6610_MEM_CONFIG   0xa6002021u
#define PM2_CT6610_BOOT         0x20u
int  pm2_mclk_proven(uint32_t subsystem);
unsigned pm2_mclk_choose(const char *env, int proven, int *dflt, int *refused);
int  pm2_mclk_power_on(void);
int  pm2_mclk_restore(void);
int  pm2_mclk_raised(void);
uint32_t pm2_mclk_mem_config(uint32_t bios, uint32_t khz, int *cas3);
/* After a bounded wait ran out (pm2_dead): what the chip was doing, in words for a log line - which wait, VideoControl
   (a queued flip pending: the GP held for a frame blank), LineCount twice 2 ms apart (the video's timing running),
   Count twice (MClk running, its rate), the memory clock PLL's lock (RAMDAC 33h), MemConfig (fifo.c) */
void pm2_stop_why(char *buf, unsigned len);
/* The graphics processor's software reset (TI HRM 3.2.1: ResetStatus written; "the same as a hardware reset" but for
   the PCI interface): bit 31 waited out (100 ms), the FIFO's room forgotten, pm2_dead cleared. The caller sets its
   mode and 3D state again (pm2_set_mode, pm2_3d_begin) and writes its textures again. 0, or -1 (still resetting).
   (fifo.c) */
int  pm2_soft_reset(void);
/* (soft resets so far; the reset keeps the display's registers - VClkCtl, ChipConfig, FIFODiscon, the apertures and
   the timing generator, VideoControl last - and writes BypassWriteMask all ones, as the mode set) */
extern uint32_t pm2_soft_resets;
/* The input DMA (dma.c; docs/3dlabs.md "DMA"): start - a buffer of kb KB (16-256, halved until DOS memory has it)
   locked, bus mastering on; the size in KB, or -1 and *why (VDS present unless force: a GLOS machine's frames can be
   taken back). From then on the graphics registers' writes go through it. stop - what waits sent and done, the
   buffer given back, bus mastering as found (pm2_text_mode does it first). flush - what waits sent (wait: and done).
   room - pm2_fifo_wait's in DMA (words). pending - something not yet through. reset - after a soft reset. */
int  pm2_dma_start(unsigned kb, int force, const char **why);
void pm2_dma_stop(void);
int  pm2_dma_flush(int wait);
int  pm2_dma_room(uint32_t words);
int  pm2_dma_pending(void);
void pm2_dma_poke(void);            /* what waits sent if the DMA is idle (no wait): at a frame's end */
void pm2_dma_reset(void);
extern uint32_t pm2_dma_kicks, pm2_dma_waits;
extern unsigned pm2_dma_poll_us;    /* a pause between DMACount's reads in a wait (DGL_PM2_DMA_POLL_US; 0: none) */
/* (the PCI command register as dma.c read and wrote it: written 0 = not written; for the device's log lines) */
extern uint16_t pm2_dma_pci_read_at_start, pm2_dma_pci_written_at_start, pm2_dma_pci_read_at_stop,
                pm2_dma_pci_written_at_stop;
/* The BIOS's MemConfig and BootAddress, taken once a program at its first pm2_map (chip.c) and never again: what
   pm2_mclk_restore and pm2_soft_reset put back (a soft reset leaves the chip's own reset values, MemConfig
   259fffff, which a02ba39's put-back took for the BIOS's: bench E 2026-12-14) */
extern uint32_t pm2_bios_mem_config, pm2_bios_boot;
extern int pm2_bios_mem_known;
/* (mclk.c) the clock taken as the power-on one again without a write (after a reset) */
void pm2_mclk_forget(void);
uint32_t pm2_pll_hz(uint8_t m, uint8_t n, uint8_t p);

/* Everything a mode set writes, worked out apart from the card (host-tested): X.Org's Permedia2Init. */
struct pm2_mode {
    unsigned width, height, bpp, hz;
    struct hal_timing t;            /* VESA DMT's */
    unsigned pitch_px, pitch_bytes; /* the line's width: TI's table's, at least the width */
    uint32_t pp;                    /* its PP0-PP2 */
    uint32_t fb_bytes;              /* pitch_bytes x height */
    unsigned px_per_unit;           /* pixels a timing unit: 4 (8 bits, 32-bit units; 15 and 16 bits, 64-bit), 2 (32
                                       bits); 0 at 24 (8/3: three bytes a pixel in 64-bit units) */
    struct pm2_pll pll;
    uint32_t screen_stride, htotal, hg_end, hb_end, hs_start, hs_end, vtotal, vb_end, vs_start, vs_end;
    uint32_t video_control;
    uint8_t colour_mode, misc_control, mode_control;
};
/* 0, or -1 with *why: bpp 8, 15 (RGBA5551), 16 (565), 24 (packed 888) or 32; no interlace or double scan; the
   horizontal timing in whole units (at 24 bits multiples of 8 pixels); every value within its 11 bits; the frame
   within the memory; the PLL's ranges */
int  pm2_mode_compute(const struct hal_timing *t, unsigned bpp, uint32_t vram_bytes, struct pm2_mode *out,
                      const char **why);
/* DMT's timing for w x h at hz (60 the one watched first), then pm2_mode_compute */
int  pm2_mode_plan(unsigned w, unsigned h, unsigned bpp, unsigned hz, uint32_t vram_bytes, struct pm2_mode *out,
                   const char **why);
/* The palette a mode loads: 8 bits RGB 3:3:2, 16 bits the 5- and 6-bit components spread to 8, 15 bits the 5-bit
   ones, 24 and 32 bits even */
void pm2_mode_palette(unsigned bpp, uint8_t rgb[768]);

/* What the card holds before a mode set, all of it put back at pm2_text_mode */
struct pm2_state {
    uint32_t aperture_one, aperture_two, bypass_mask, fb_write_mask, chip_config, vclk_ctl, fifo_discon;
    uint32_t vtg[12];               /* 0x3000-0x3058: ScreenBase .. VsEnd, VideoControl */
    uint8_t dac_write_addr, dac_read_addr, dac_pixel_mask;
    uint8_t cursor_control, colour_mode, mode_control, misc_control;
    uint8_t clk[9];                 /* A, B, C: M, N, P as read back (TI's manual: write-only; X.Org reads them) */
    uint8_t pixclk_status;
    uint8_t cursor_pos[4];          /* X low, X high, Y low, Y high */
    uint8_t palette[768];
    uint8_t sr05, gr09, bios_mode;
};
void pm2_state_read(struct pm2_state *s);   /* reads only (the RAMDAC's index and read address put back) */
/* The clock A the restore writes: as read back if it reads as a running PLL (the enable set, M and N at least 1,
   10-150 MHz), else TI's power-on values (1C 02 0B: 25.06 MHz). Returns 1 if as read back. */
int  pm2_restore_clock(const struct pm2_state *s, uint8_t mnp[3]);

/* A mode set and its restore as lists of writes, built first and then run as built: what a probe prints is what
   the layer writes. */
enum { PM2_W_STEP, PM2_W_R0, PM2_W_DAC, PM2_W_SR, PM2_W_GR, PM2_W_PALETTE, PM2_W_LOCK, PM2_W_VRAM, PM2_W_SYNC,
       PM2_W_BIOS, PM2_W_DAC_MASK, PM2_W_GP,
       PM2_W_CLEAR, PM2_W_KINDS };   /* (video memory black by the CPU, value bytes from reg's 4 KB pages; reg PM2_CLEAR_SHOWN: from
                           what ScreenBase shows now) */
#define PM2_CLEAR_SHOWN 0xFFFFu
struct pm2_write {
    uint8_t kind;                   /* PM2_W_ */
    uint16_t reg;                   /* region 0's offset, the RAMDAC's or the VGA's index, a graphics register's */
    uint32_t value;                 /* the value; PALETTE: 8/16/32 the mode's, 0 the one found; LOCK: the time
                                       allowed (us); BIOS: INT 10h's AX; DAC_MASK: mask << 8 | bits, the register
                                       read and only the mask's bits changed; GP: through the FIFO (skipped when
                                       the engine is dead) */
    const char *name;
};
#define PM2_MAX_WRITES 72
/* The RAMDAC's DACPowerDown (misc control bit 0, TI's HRM 3.6.17): its outputs off, the syncs still running. Both
   display paths (the SVGA's and the GP's timing generator) go through the RAMDAC, so it blanks the screen across a
   hand-over: the mode set from its first write until the screen is cleared, the restore from its start until the
   BIOS's mode set has returned (the owner saw garbage for a moment at each restore before, 2026-12-11). */
#define PM2_MC_DAC_POWER_DOWN 0x01u
int  pm2_mode_writes(const struct pm2_mode *m, const struct pm2_state *found, struct pm2_write *w, int max);
int  pm2_restore_writes(const struct pm2_state *found, int bios, struct pm2_write *w, int max);

/* The mode set: the card's state read and kept (with all of video memory: the SVGA's fonts and text live in it) at
   the first set, the list run (blanked), the PLL's lock checked (none in 100 ms: everything put back, -1), then the
   2D engine's state (pm2_engine_init), the screen cleared black by the engine, and the RAMDAC's output back on.
   found: the state a caller read and printed (NULL: read now). 0, or -1. */
int  pm2_set_mode(unsigned w, unsigned h, unsigned bpp);
/* GLOS's own modes (its own.c; docs/3dlabs.md, "The attach"): t at bpp (8, 15, 16, 24, 32) with lines pitch_px wide,
   which must be TI's width for t's (pm2_width_pp(t->h_active)), set by pm2_set_mode_ex's writes on a card pm2_find and
   pm2_map found and mapped (reads only), without its copy of video memory or any BIOS call; a later set that finds the
   VGA showing again reads the state found afresh. The screen at offset 0 of the frame buffer (pm2.fb_phys, BAR2),
   pitch_px x its bytes a pixel apart (pm2_current()->pitch_bytes); the display start pm2_set_start. *pclk_khz the clock
   the PLL gives. 0, or -1 with *why. Back to text: GLOS's guard and BIOS, or pm2_text_mode_ex(0) and then its BIOS's
   mode set (memory cleared: its fonts) */
int  pm2_own_set(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, uint32_t *pclk_khz, const char **why);
int  pm2_own_check(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, const char **why);   /* (the checks alone: GLOS's own_list) */
extern const char *pm2_set_why;     /* (why pm2_set_mode_ex last refused) */
/* pm2_keep_blank 1: the mode set leaves the RAMDAC's output off (DACPowerDown) for the caller to turn on with its first
   frame (the device: nothing stale shown while a program opens, 2026-12-13); pm2_blank turns it off or on. */
extern int pm2_keep_blank;
void pm2_blank(int on);
int  pm2_set_mode_ex(const struct pm2_mode *m, const struct pm2_state *found);
/* Back to the state found: the engine checked (pm2_close), then the restore list, blanked throughout: video memory
   written back first (the mode's masks still on), the clock and the RAMDAC before the timing, the VGA last, the
   registers compared with what was found before the BIOS's mode number | 80h (memory kept; when bios is 1), the
   RAMDAC's output on again after that call returns. Nothing when no mode is set; safe from an exit or fault hook. */
void pm2_text_mode(void);
void pm2_text_mode_ex(int bios);
int  pm2_in_mode(void);
const struct pm2_mode *pm2_current(void);
const struct pm2_state *pm2_found(void);
/* After pm2_text_mode: how many restored registers read back other than found (the first few named in why). What
   can't be compared is left out, each for its reason (docs/3dlabs.md, "The restore's check"): pixel clock A
   (write-only: TI's HRM, and it reads 0 on bench E), its PLL's lock checked instead; the RAMDAC's misc control bit 0
   until the unblank, checked after it. */
int  pm2_restore_mismatches(char *why, int n);
extern uint32_t pm2_lock_us;        /* how long the last PLL lock took (0xFFFFFFFF: never) */
extern uint32_t pm2_vram_saved;     /* bytes of video memory kept at the first set */
/* The engine as the restore found it (a device's close must leave it idle: the SiS 6326 lane's lesson): dead (a
   wait had run out before), the Sync's result, idle (no DMA, the FIFO as empty as at pm2_map, the GP not active),
   and the registers that say so */
struct pm2_close_state {
    int checked, dead, synced, idle;
    uint32_t in_fifo_space, fifo_discon, dma_count, error_flags;
};
extern struct pm2_close_state pm2_close;
/* The RAMDAC's misc control as the BIOS's mode set left it, read before the unblank (did the BIOS write it?) */
extern uint8_t pm2_bios_misc;

/* The display: the start by the CPU (ScreenBase, 8-byte units, taken at the end of vertical blank; pending
   meanwhile) or through the pipeline (SuspendUntilFrameBlank: the GP's frame-buffer work before it finished,
   then held until blank), the retrace from LineCount (VGA's 3DAh is off with the VGA) */
int  pm2_set_start(uint32_t byte_off);
int  pm2_start_pending(void);
int  pm2_queue_start(uint32_t byte_off);
int  pm2_queued_pending(void);
int  pm2_vsync_wait(uint32_t timeout_us);   /* the next vertical blank's start: 0, or -1 */
struct pm2_lines {
    unsigned reads, changes, wraps, min, max;
    uint32_t frame_us;              /* between wraps (0: fewer than two) */
};
void pm2_line_sample(uint32_t us, struct pm2_lines *out);

/* ---- engine2d.c: 2D through the rectangle primitive, with the ViRGE layer's meaning (s3/virge.h): a target in
   video memory, a clip (inclusive-exclusive) trimming everything drawn (here, before anything is sent: the chip
   gets no negative coordinates), colours pixel values of the target's format; mono rows stride bytes apart, the
   leftmost pixel in bit 7 of a row's first byte. Every buffer's width is one of TI's table's (pm2_width_pp). At 24
   bits (packed): fills by block writes only for greys (TI), else flat; copies never packed. */
/* The 2D state: every unit 2D leaves alone off, buffers of the width whose PP fields are pp, bpp 8, 16, 24 or 32 */
void pm2_engine_state(uint32_t pp, int bpp);
/* (mode.c) that state for the mode up, the screen the target, a Sync (pm2_set_mode does) */
void pm2_engine_init(void);
/* The same for a screen someone else set (rg_3dlabs_attach): the 2D state for buffers pitch_bytes / (bpp / 8) pixels
   wide, the target the one at off, then a Sync. 0, or -1 (not a width of TI's table, a target refused, the engine
   stopped) */
int  pm2_engine_init_at(uint32_t off, int pitch_bytes, int bpp);
/* off a multiple of 8 and of a pixel's bytes, pitch_bytes / (bpp / 8) one of the table's widths, bpp 8, 16, 24 or
   32: 0, or -1 */
int  pm2_set_target(uint32_t off, int pitch_bytes, int bpp);
void pm2_set_clip(int x0, int y0, int x1, int y1);
void pm2_fill(int x, int y, int w, int h, uint32_t value);
void pm2_copy(int sx, int sy, int dx, int dy, int w, int h);
/* From another surface of the target's depth (src_off a multiple of 8): one rectangle when its width is the
   target's, else a rectangle a row (TI: other widths only as scanlines, or through the texture unit). 0, or -1. */
int  pm2_copy_from(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h);
#define PM2_MONO_TRANSPARENT 1u
void pm2_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, unsigned flags);
void pm2_image(int x, int y, int w, int h, const void *px, int stride);
/* The ways each is done, for the probes to compare (the defaults first): fills by block writes (FBBlockColor and
   FastFill) or flat colour (ConstantColor); copies at 8 and 16 bits packed (32 bits a word, PackedDataLimits) or a
   pixel at a time; images through the Color register or FBSourceData (X.Org's) */
void pm2_fill_flat(int on);
void pm2_copy_packed(int on);
void pm2_image_source_data(int on);

/* ---- cursor.c: the RAMDAC's 64 x 64 cursor in its XGA mode: AND and XOR masks, rows of 8 bytes, the leftmost
   pixel in bit 7 (AND 0: colour 0 for XOR 0, colour 1 for XOR 1; AND 1: the screen, inverted for XOR 1); the
   colours 0xRRGGBB; the position the image's top left corner, off the top and left edges as far as -63 */
void pm2_cursor_load(const uint8_t and_mask[512], const uint8_t xor_mask[512]);
void pm2_cursor_colours(uint32_t c0, uint32_t c1);
void pm2_cursor_show(int on);
void pm2_cursor_move(int x, int y);

#endif
