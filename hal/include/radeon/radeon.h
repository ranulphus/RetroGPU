/* radeon.h - RetroGPU's ATI Radeon (R100 family) register layer (docs/radeon.md, step RD1): finding and mapping the
 * chip, modes through its VBE 2.0 BIOS with the linear window, the display start and pitch, the cursor, and the 2D
 * engine by register writes. The Rage 128's layer (rage/r128.h), from which it is made: the same calls, so the
 * device level (rg_device) puts either behind one interface. Port-neutral: only mga/sys.h's platform calls. */
#ifndef RADEON_RADEON_H
#define RADEON_RADEON_H
#include <stdint.h>

typedef struct {
    int      bus, dev;
    uint16_t device_id;
    uint8_t  revision;
    uint32_t fb_phys;                   /* the frame buffer's window (BAR0) */
    uint32_t mmio_phys;                 /* the registers (BAR2, 64 KB) */
    uint32_t vram_bytes;                /* CONFIG_MEMSIZE (64 MB on the P3's) */
    uint32_t fb_location;               /* where the chip's engines see the frame buffer (MC_FB_LOCATION's start) */
    uint32_t cursor_reserved;           /* the R500's: the AVIVO cursor's 64x64 ARGB image (16 KB, 4 KB aligned), kept
                                           above vram_bytes, the end of the CPU's window (0 on the others) */
    unsigned flags;                     /* RADEON_HAS_* and RADEON_PLL_* below: what this chip of the family is */
    const char *name;
    volatile uint8_t *fb;               /* the linear framebuffer, vram_bytes */
    volatile uint8_t *mmio;             /* the registers */
} radeon_chip;
extern radeon_chip radeon;              /* the one Radeon this layer drives */
/* 1 once the engine stayed stuck through radeon_engine_recover or a FIFO wait ran out: from then on the layer neither
 * writes nor reads the engine's registers (offsets 1000h up, behind the command FIFO), and its waits fail at once. A
 * write to a full FIFO holds the PCI bus until the engine takes it, which never comes: the PC froze that way twice
 * (the P3, 2026-11-25). The display's registers below 1000h stay usable. */
extern int radeon_dead;
/* 1 once a wait of half a second or more for the engine ran out (radeon_sync, radeon_cp_idle_wait, a fence): the
 * engine is stuck, though its registers still answer. The layer's user deals with it (DOS-GL: the recovery reset at
 * its next clear) and clears it. A program that only waited, its frames crawling, left the card stuck once. */
extern int radeon_stalled;
extern int radeon_cp_stuck;         /* (the ring fetched nothing for half a second: nothing more queued) */
/* 1 when such a wait found the command processor turned off under the program (CP_CSQ_CNTL's mode not cp.c's own:
 * GLOS's settle, another program) and the engine idle by RBBM_STATUS alone: the ring lost, not stuck. radeon_cp_stuck
 * and radeon_stalled are set with it (nothing more queued, by the ring or by register writes); the drawing layer,
 * finding them, calls radeon_cp_lost_stop (the ring stopped as at a close: no recovery, no card-dead marker) and sends
 * its state and textures again by register writes. cp.c; docs/radeon.md, "A ring turned off under DOS-GL". */
extern int radeon_cp_lost;
void radeon_cp_lost_stop(void);
/* (W2, docs/glwin-w2.md) With radeon_cp_lost: the ring was made new under the drawing layer (a GLOS window's lock came
 * back after GLOS had the engine: hal/src/rg/radeon_glwin.c). The layer sends its state and textures again as for a
 * lost ring, but clears the three flags and this one itself and keeps the new ring (no radeon_cp_lost_stop). */
extern int radeon_cp_renewed;
extern uint32_t radeon_cp_waits, radeon_cp_wait_us;    /* (the CPU's waits for the chip so far, for room in the ring
                                                       * and for fences, and their time: DGL_STATS's measure) */

/* The R100 family's chips differ in these (Mesa's radeon_screen.c, the DRM's radeon_cp.c, X.org's radeon_driver.c):
 *   - the first Radeon (R100, the 7200: 5144-5147) and the RV200 (the 7500: 5157, 5158) have a transform and
 *     lighting engine and a hierarchical Z buffer; the RV100 (the 7000 / VE: 5159, 515A) has neither;
 *   - after a PLL register's data access the RV100 needs 5 ms (or can hang); after a PLL index write the RV200 needs
 *     two dummy reads (or PLL reads return garbage);
 *   - the R100's stencil operations have a fault (Mesa falls back for some).
 * One microcode (R100_cp_microcode) and one register set serve them all. Only the RV100 has been on a bench. */
#define RADEON_HAS_TCL          1u      /* (SE_CNTL_STATUS without TCL_BYPASS; a primitive asks for it in SE_VF_CNTL) */
#define RADEON_HAS_HIERZ        2u
#define RADEON_PLL_DELAY        4u
#define RADEON_PLL_DUMMYREADS   8u
#define RADEON_BROKEN_STENCIL   16u
#define RADEON_TILED_Z          32u     /* the 3D engine's depth buffer is always tiled (the chips with a transform
                                         * engine: Mesa's radeon_screen.c, X.org's RADEONChangeSurfaces; the RV100's is
                                         * linear): the CPU sees it through a surface, partial clears by the 3D engine */
#define RADEON_R300             64u     /* the R300 family (bench F's X550, an RV370: docs/radeon.md's R300 part): the
                                         * 2D engine's drawing registers are the R100's; its set-up, its caches' flush
                                         * and its reset are the R300's (xf86-video-ati's RADEONEngineInit, -Flush,
                                         * -Reset); no 3D engine of the R100's: radeon_3d_* and the CP are not for it
                                         * yet (RX2 onwards) */
#define RADEON_R420             128u    /* with RADEON_R300: the R400 family (bench H's X700 Pro, an RV410: docs/radeon.md's
                                         * R400 part): the R300's engine, programs and GART; its own CP microcode
                                         * (R420_cp_microcode), its pipes counted in R400_GB_PIPE_SELECT */
#define RADEON_R500             256u    /* with RADEON_R300 (not R420): the R500 family (athlon64's X1650 Pro, an RV530:
                                         * docs/radeon.md's R500 part): the memory controller by index (MC_IND), the
                                         * AVIVO display (D1), its own fragment unit and CP microcode (R520's) */
#define RADEON_PCIE             512u    /* on PCI Express (a PCIe capability on PCI): BUS_CNTL's address is PCIE_INDEX */
#define RADEON_R200             1024u   /* the R200 family (the P3's Radeon 9200, an RV280 since 2026-12-04: the R200 plan;
                                         * ~/bench-archive/radeon-src/notes/r200.md): the R100's 2D engine, display,
                                         * cursor, memory controller, CP ring, GART and reset; its own CP microcode
                                         * (R200_cp_microcode), surface tile codes and 3D engine (not tri.c's: R2-3) */
#define RADEON_FORCE_VAP        2048u   /* the RV350 and RV380 families (the nc6000's Mobility 9600, the X550): the VAP's
                                         * clock forced on with the CP's when the CP starts (Linux's r300_clock_startup,
                                         * r300.c:1357-1366); D6 */
#define RADEON_RV530            4096u   /* (D10b) with RADEON_R500: the RV530s (the X1650 Pro), whose occlusion counts come
                                         * from their Z pipes by FG_ZBREG_DEST (Mesa's rv530_emit_query_end_*_z) */
#define RADEON_RV350            8192u   /* with RADEON_R300: the AGP RV350s (t42pro's Mobility 9600, a 4E50, 2026-12-16):
                                         * what was proved there and not on the PCIe RV370/RV380 (the X550 died before
                                         * D1-D10), so those keep the R300 family's older choices (docs/radeon.md) */

/* The chips the layer drives (vendor 1002): X(device ID, RADEON_* flags, name) each, for chip.c's table and for code
 * without the layer (GLOS's kernel: rg/vramres.h). */
#define RADEON_CHIP_LIST(X) \
    X(0x5144, RADEON_HAS_TCL | RADEON_HAS_HIERZ | RADEON_BROKEN_STENCIL | RADEON_TILED_Z, "Radeon (R100)") \
    X(0x5145, RADEON_HAS_TCL | RADEON_HAS_HIERZ | RADEON_BROKEN_STENCIL | RADEON_TILED_Z, "Radeon (R100)") \
    X(0x5146, RADEON_HAS_TCL | RADEON_HAS_HIERZ | RADEON_BROKEN_STENCIL | RADEON_TILED_Z, "Radeon (R100)") \
    X(0x5147, RADEON_HAS_TCL | RADEON_HAS_HIERZ | RADEON_BROKEN_STENCIL | RADEON_TILED_Z, "Radeon (R100)") \
    X(0x5157, RADEON_HAS_TCL | RADEON_HAS_HIERZ | RADEON_PLL_DUMMYREADS | RADEON_TILED_Z, "Radeon 7500 (RV200)") \
    X(0x5158, RADEON_HAS_TCL | RADEON_HAS_HIERZ | RADEON_PLL_DUMMYREADS | RADEON_TILED_Z, "Radeon 7500 (RV200)") \
    /* (the M7: the RV200 as a laptop's, family RV200 with the mobility flag in xf86-video-ati's chipinfo; the T42's \
       is a 4C57) */ \
    X(0x4C57, RADEON_HAS_TCL | RADEON_HAS_HIERZ | RADEON_PLL_DUMMYREADS | RADEON_TILED_Z, "Radeon Mobility 7500 (M7)") \
    X(0x4C58, RADEON_HAS_TCL | RADEON_HAS_HIERZ | RADEON_PLL_DUMMYREADS | RADEON_TILED_Z, "FireGL Mobility (M7)") \
    X(0x5159, RADEON_PLL_DELAY, "Radeon 7000 / VE (RV100)") \
    X(0x515A, RADEON_PLL_DELAY, "Radeon 7000 / VE (RV100)") \
    /* (the R200 family's RV280, Mesa 7.11's r200_pci_ids.h; the P3's is a 5961 (2026-12-04): tiled Z, no HiZ, no PLL \
       errata (the R200 plan). Its transform engine is r200tcl.c's behind tcl.c (the R200 T&L plan: DOS-GL's \
       conformance 50/50 through it at 16 and 32 bits, default and forced, the P3, 2026-12-06)) */ \
    X(0x5960, RADEON_R200 | RADEON_HAS_TCL | RADEON_TILED_Z, "Radeon 9250 (RV280)") \
    X(0x5961, RADEON_R200 | RADEON_HAS_TCL | RADEON_TILED_Z, "Radeon 9200 (RV280)") \
    X(0x5962, RADEON_R200 | RADEON_HAS_TCL | RADEON_TILED_Z, "Radeon 9200 (RV280)") \
    X(0x5964, RADEON_R200 | RADEON_HAS_TCL | RADEON_TILED_Z, "Radeon 9200 SE (RV280)") \
    X(0x5965, RADEON_R200 | RADEON_HAS_TCL | RADEON_TILED_Z, "FireMV 2200 (RV280)") \
    X(0x4C6E, RADEON_R200 | RADEON_HAS_TCL | RADEON_TILED_Z, "FireMV 2200 (RV280)") \
    X(0x5C61, RADEON_R200 | RADEON_HAS_TCL | RADEON_TILED_Z, "Radeon Mobility 9200 (RV280)") \
    X(0x5C63, RADEON_R200 | RADEON_HAS_TCL | RADEON_TILED_Z, "Radeon Mobility 9200 (RV280)") \
    /* (the R300 family's RV350, AGP, xf86-video-ati's radeon_chipinfo_gen.h: the 9600s, and the mobility parts (M10, \
       M11) of which the nc6000's is a 4E50: its own PCI GART (AIC), not PCIe's, cp.c; D6) */ \
    X(0x4150, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "Radeon 9600 (RV350)") \
    X(0x4151, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "Radeon 9600 (RV350)") \
    X(0x4152, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "Radeon 9600 (RV350)") \
    X(0x4153, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "Radeon 9550 (RV350)") \
    X(0x4154, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "FireGL T2 (RV350)") \
    X(0x4155, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "Radeon 9600 (RV350)") \
    X(0x4156, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "FireGL T2 (RV350)") \
    X(0x4E50, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "Radeon Mobility 9600 (M10, RV350)") \
    X(0x4E51, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "Radeon Mobility 9600 (M10, RV350)") \
    X(0x4E52, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "Radeon Mobility 9500/9600 (M11, RV350)") \
    X(0x4E53, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "Radeon Mobility 9600 (M10, RV350)") \
    X(0x4E54, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "FireGL Mobility T2 (M10, RV350)") \
    X(0x4E56, RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350, "Radeon Mobility 9600 (M11, RV350)") \
    /* (the R300 family's PCIe RV370 and RV380, xf86-video-ati's list: bench F's X550 is a 5B63; Linux's RV380 family, \
       hence FORCE_VAP) */ \
    X(0x5B60, RADEON_R300 | RADEON_FORCE_VAP, "Radeon X300 / X550 (RV370)") \
    X(0x5B62, RADEON_R300 | RADEON_FORCE_VAP, "Radeon X600 (RV370)") \
    X(0x5B63, RADEON_R300 | RADEON_FORCE_VAP, "Radeon X300 / X550 / X1050 (RV370)") \
    X(0x5B64, RADEON_R300 | RADEON_FORCE_VAP, "FireGL V3100 (RV370)") \
    X(0x5B65, RADEON_R300 | RADEON_FORCE_VAP, "FireMV 2200 (RV370)") \
    X(0x3E50, RADEON_R300 | RADEON_FORCE_VAP, "Radeon X600 (RV380)") \
    X(0x3E54, RADEON_R300 | RADEON_FORCE_VAP, "FireGL V3200 (RV380)") \
    /* (the R400 family's PCIe RV410, xf86-video-ati's list: bench H's X700 Pro, its own ID confirmed by DPROBE) */ \
    X(0x5E48, RADEON_R300 | RADEON_R420, "FireGL V5000 (RV410)") \
    X(0x5E4A, RADEON_R300 | RADEON_R420, "Radeon X700 XT (RV410)") \
    X(0x5E4B, RADEON_R300 | RADEON_R420, "Radeon X700 Pro (RV410)") \
    X(0x5E4C, RADEON_R300 | RADEON_R420, "Radeon X700 SE (RV410)") \
    X(0x5E4D, RADEON_R300 | RADEON_R420, "Radeon X700 (RV410)") \
    X(0x5E4F, RADEON_R300 | RADEON_R420, "Radeon X700 SE (RV410)") \
    /* (the RV530s: xf86-video-ati's ati_pciids_gen.h; athlon64's is a 71C6, docs/radeon.md's R500 part) */ \
    X(0x71C0, RADEON_R300 | RADEON_R500 | RADEON_RV530, "Radeon X1600 (RV530)") \
    X(0x71C2, RADEON_R300 | RADEON_R500 | RADEON_RV530, "Radeon X1600 (RV530)") \
    X(0x71C4, RADEON_R300 | RADEON_R500 | RADEON_RV530, "FireGL V5200 (RV530)") \
    X(0x71C5, RADEON_R300 | RADEON_R500 | RADEON_RV530, "Radeon X1600 (RV530)") \
    X(0x71C6, RADEON_R300 | RADEON_R500 | RADEON_RV530, "Radeon X1650 Pro (RV530)") \
    X(0x71CE, RADEON_R300 | RADEON_R500 | RADEON_RV530, "Radeon X1600 Pro / X1300 XT (RV530)") \
    X(0x71D2, RADEON_R300 | RADEON_R500 | RADEON_RV530, "FireGL V3400 (RV530)") \
    X(0x71D6, RADEON_R300 | RADEON_R500 | RADEON_RV530, "Radeon X1700 (RV530)")

/* The memory's size (radeon_map's): CONFIG_MEMSIZE when it is sane, else a guess, then at most the CPU's window onto
 * it (CONFIG_APER_SIZE) */
#define RADEON_VRAM_SANE(v)  ((v) >= (1u << 20) && (v) <= (512u << 20))
#define RADEON_VRAM_GUESS    (32u << 20)
/* What the layer puts at the top of that memory, kept off its heap and out of GLOS's lending (rg_vram_reserved): the
 * R500's AVIVO cursor image, the window's last 16 KB on a 4 KB boundary (cursor.c: radeon.vram_bytes ends below it);
 * the PCIe GART's table, one page 64 KB below the end of radeon.vram_bytes (cp.c, the R300 family on PCI Express:
 * Linux 2.6.29 refuses PCIe with the table elsewhere); the card-dead marker, CONFIG_MEMSIZE's last 16 bytes when that
 * is 1-256 MB (radeon_dead_marker_off: its page kept off the device's heap). */
#define RADEON_R500_CURSOR_BYTES 16384u
#define RADEON_R500_CURSOR_OFF(vram) (((vram) - RADEON_R500_CURSOR_BYTES) & ~4095u)
#define RADEON_GART_TABLE_BYTES  4096u      /* (1024 entries: the GART's 4 MB of pages) */
#define RADEON_GART_TABLE_OFF(vram_bytes) (((vram_bytes) - 65536u) & ~4095u)
#define RADEON_DEAD_MARKER_BYTES 16u
#define RADEON_DEAD_MARKER_MAX   (256u << 20)

/* chip.c */
int  radeon_find(void);                 /* 0: a Radeon the table knows on PCI (bus 0-7); fills radeon's PCI fields */
/* (W5) The table's chip of PCI device ID id: its name, and its flags in *flags; NULL for an ID it hasn't (radeon_glwin.c's
   pre-flight, from GLOS's list of PCI functions: one table for both, not a copy of it in the window's cold data) */
const char *radeon_chip_by_id(unsigned id, unsigned *flags);
int  radeon_map(void);                  /* 0: registers and framebuffer mapped, the memory size read */
uint32_t radeon_mc_rd(uint32_t reg);    /* the R500's memory controller through MC_IND (0x70/0x74), as Linux's rv515 */
void radeon_mc_wr(uint32_t reg, uint32_t v);
void radeon_unmap(void);
uint32_t radeon_rd(uint32_t off);
void     radeon_wr(uint32_t off, uint32_t v);
/* After the CPU wrote video memory the chip will read: the CPU's write-combining buffers out (a locked instruction),
 * the last dword written (at offset last) read back, and the chip's destination cache flushed (the Rage 128 kept
 * the host's last written lines in its cache: docs/rage.md, bench A). */
void     radeon_vram_written(uint32_t last);
/* A PLL register read through the clock index, then the 5 ms the RV100 needs after every PLL access (X.org's
 * CHIP_ERRATA_PLL_DELAY: "the chip could hang on a subsequent access"). The layer's one PLL write: the R200's
 * SCLK_CNTL while its command processor runs (cp.c), put back at the stop. */
uint32_t radeon_pll_rd(int index);
void     radeon_pll_wr(int index, uint32_t v);

typedef struct {
    uint16_t mode, width, height, bpp, pitch_bytes;
} radeon_mode;
/* The BIOS's linear graphics modes at 8 (palettized), 15, 16 or 32 bits (15 when a 16-bit mode has 5 green bits):
 * their count, up to max into out; one of exactly w x h x bpp: 0, or -1. */
int  radeon_list_modes(radeon_mode *out, int max);
int  radeon_find_mode(int w, int h, int bpp, radeon_mode *out);
/* The mode set by the BIOS with its linear window, then the 2D engine reset and set up for it: 0, or -1. */
int  radeon_set_mode(const radeon_mode *m);
/* ... its second half alone (radeon_accel.c's RADEONEngineInit and -Restore: a soft reset, the default surface at
 * pitch_bytes, the widest scissors, the master control's defaults, every plane written): an engine that was someone
 * else's set up again without a mode set (the device's resync, GLOS's lock). Cold. */
void radeon_engine_setup(int bpp, int pitch_bytes);
void radeon_text_mode(void);             /* (none with the engine dead: radeon_dead set, the screen as it is) */
uint32_t radeon_dead_marker_off(void);   /* (the card-dead marker's offset in the frame buffer for GLOS; 0 none) */
void radeon_mark_dead(uint32_t reason);  /* (the marker written: DOS-GL gave up on the card and set no mode) */
/* The layer's few log lines (the open's DMA lines, the close's steps): the device level's logger (rg/radeon.c sets
 * rg_logf), none in the layer's own tests. Each line goes out before the next step: DOS-GL's serial log is polled. */
#if defined(__GNUC__)
typedef void radeon_log_fn(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#else
typedef void radeon_log_fn(const char *fmt, ...);
#endif
extern radeon_log_fn *radeon_log;
#define RADEON_SAY(...) do { if (radeon_log) radeon_log(__VA_ARGS__); } while (0)
/* The engine's state before a close's waits, said ("DGL-RADEON <who>: before sync ..."): how far a close got on a PC
 * that froze there (the P3's RV280, 2026-12-10). */
void radeon_say_close(const char *who);
extern int radeon_mode_bpp;             /* the mode's bits a pixel: 8, 15, 16 or 32 */

/* The display: the first byte shown (a multiple of 8, from the next frame), the rows' length in bytes (a multiple
 * of 8 pixels), and the wait for the start of the next vertical retrace (0, or -1 on time-out). */
int  radeon_set_start(uint32_t byte_off);
int  radeon_set_pitch(int pitch_bytes);
/* A new start is taken once a frame, at the end of the vertical blank (the BIOS's setting); radeon_flip_at_line(1)
 * has it taken at the next scan line instead (no vertical sync: tearing), (0) puts that back.
 * Flips in the command stream (the command processor running): each queued after the drawing before it; wait
 * holds the stream until the display has taken the start; seq comes back from radeon_flip_seen once the chip has
 * passed the flip. */
void radeon_flip_at_line(int on);
int  radeon_flip_queue(uint32_t byte_off, uint32_t seq, int wait);
uint32_t radeon_flip_seen(void);
int  radeon_vsync_wait(uint32_t timeout_us);
/* Gamma: in 16- and 32-bit modes the DAC looks each component up in its 256-entry palette (as the Rage 128's); one
 * ramp for the three, 8-bit entries (DAC_8BIT_EN). radeon_ramp_off: the DAC as it was before the first ramp. */
void radeon_set_ramp(const uint8_t ramp[256]);
void radeon_ramp_off(void);

/* engine2d.c: the 2D engine. Coordinates are pixels of the target, any value; the clip (inclusive-exclusive,
 * within the target) trims everything drawn, in software. Colours are pixel values in the target's format. */
int  radeon_sync(uint32_t timeout_us);  /* 0 when the engine is idle and its cache flushed, -1 on time-out */
int  radeon_idle(void);                 /* 1: the engine is idle now */
int  radeon_engine_reset(void);         /* (X.org's RADEONEngineReset, without its PLL accesses); -1: still busy */
int  radeon_engine_recover(void);       /* after a hang: 0 when the engine came back, else radeon_dead is set */
int  radeon_engine_recover_r100(void);  /* (its R100 to R400 families' part; the R500's: radeon/r500reset.h) */
extern uint32_t radeon_recover_status;  /* (RBBM_STATUS after the recovery's resets, for the log) */
extern int radeon_recover_waited;       /* (how the engine came back: 0 bus mastering off, 1 on) */
extern unsigned radeon_recovers;        /* (radeon_engine_recover's runs: the close's log says whether one ran) */
/* The target: its first pixel at off in VRAM, pitch_bytes apart (a multiple of 64 bytes: the engine's unit), bpp 8,
 * 15, 16 or 32. The engine places a surface in 1 KB steps: the rest of off goes into x. */
void radeon_set_target(uint32_t off, int pitch_bytes, int bpp);
void radeon_set_clip(int x0, int y0, int x1, int y1);
void radeon_fill(int x, int y, int w, int h, uint32_t value);
void radeon_copy(int sx, int sy, int dx, int dy, int w, int h);  /* within the target; the two may overlap */
/* From another surface in VRAM of the target's depth (its pitch a multiple of 64 bytes). */
void radeon_copy_from(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h);
/* One-bit pixels from the CPU: rows stride bytes apart, the leftmost pixel in bit 7 of a row's first byte; a set
 * bit draws fg, a clear one bg, or leaves the pixel with RADEON_MONO_TRANSPARENT. */
#define RADEON_MONO_TRANSPARENT 1u
void radeon_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, unsigned flags);
/* Pixels from the CPU in the target's format, rows stride bytes apart, written through the frame buffer window
 * with the engine idle. */
void radeon_image(int x, int y, int w, int h, const void *px, int stride);

/* tri.c: the 3D engine by plain register writes (RD2): the state's registers, then each triangle as SE_VF_CNTL and
 * its vertices' words to SE_PORT_DATA0. radeon_3d holds the state as the registers take it (regs3d_radeon.h's
 * fields); a caller changes its words and sets radeon_3d_dirty, and the next triangle writes the registers that
 * differ from what the chip has. 2D drawing between leaves the 3D registers alone, but the engines take turns:
 * the layer waits for the other to be idle and clean when the kind of drawing changes. */
typedef struct {
    uint32_t pp_misc, pp_fog_color, re_solid_color, rb3d_blendcntl, rb3d_depthoffset, rb3d_depthpitch,
             rb3d_zstencilcntl, pp_cntl, rb3d_cntl, rb3d_coloroffset, re_width_height, rb3d_colorpitch, se_cntl,
             se_coord_fmt, re_top_left, rb3d_stencilrefmask, rb3d_ropcntl, rb3d_planemask, se_cntl_status;
    struct {
        uint32_t txfilter, txformat, txoffset, txcblend, txablend, tfactor, border_color;
        uint32_t cubic_faces, cubic_off[5];     /* a cube map's faces 1-4 sizes, 0-4 offsets (TXOFFSET: face 5) */
    } tex[3];
    /* (the R200 only, r200tri.c: units whose colour combine is DOT3_RGBA, its product replicated into the alpha. The
     * R100's own bit for that, DOT_ALPHA_DONT_REPLICATE, sits inside its alpha word's C argument, so it can't be read
     * back from the word; never written to an R100) */
    uint32_t dot_rgba;
} radeon_ctx3d;
extern radeon_ctx3d radeon_3d;
extern int radeon_3d_dirty;             /* (set by a caller that changed radeon_3d's words) */
typedef struct {
    float x, y, z, rhw;                 /* window coordinates (pixel centres at halves), z 0..1, 1/w */
    uint32_t argb, spec;                /* (the specular's top byte: the fog factor) */
    float s, t, s2, t2, s3, t3;         /* (the three units' coordinates) */
    float q, q2, q3;                    /* a cube map unit's third coordinate (r, sent in q's place: Mesa's swtcl) */
} radeon_vertex;
/* The state for a colour buffer at color_off (pitch_bytes a row, 16 or 32 bits) and a depth buffer at z_off (16
 * bits, or 24 with stencil; z_off 0 and zbits 0: none): Mesa's defaults, vertices in window coordinates. */
void radeon_3d_init(uint32_t color_off, int pitch_bytes, int bpp, uint32_t z_off, int z_pitch_bytes, int zbits,
                    int width, int height);
void radeon_3d_emit(void);
void radeon_3d_tex_written(void);       /* texels written under a unit's texture: its registers out again */
/* A rectangle of the depth buffer (and the stencil's byte with Z24S8) set by the 3D engine: a quad with the colour
 * writes off and the depth test always passing, the state put back after (the DRM's R100 depth clears). z: the
 * depth's own value (16 or 24 bits); stencil < 0: the stencil left. Wanted where depth is tiled (RADEON_TILED_Z):
 * the 2D engine writes it as if linear. */
void radeon_3d_depth_clear(int x, int y, int w, int h, uint32_t z, int write_z, int stencil);
/* What a vertex carries after x, y, z: RADEON_VTX_* below, in this order: rhw, the colour, the specular and fog,
 * s and t (and q), s2 and t2 (and q2), s3 and t3 (and q3). */
#define RADEON_VTX_RHW   1
#define RADEON_VTX_ARGB  2
#define RADEON_VTX_SPEC  4
#define RADEON_VTX_ST    8
#define RADEON_VTX_ST2   16
#define RADEON_VTX_ST3   32
#define RADEON_VTX_Q     64                 /* (each unit's q after its s and t: a cube map's r) */
#define RADEON_VTX_Q2    128
#define RADEON_VTX_Q3    256
void radeon_3d_format(int what);
void radeon_tri(const radeon_vertex *a, const radeon_vertex *b, const radeon_vertex *c);
void radeon_poly(const radeon_vertex *v, int n);     /* a convex polygon of 3 to 16 vertices as one triangle fan */
void radeon_2d_begin(void);             /* (engine2d.c calls it: 2D after 3D waits for the 3D engine) */
/* r200tri.c: tri.c on the R200 family (RADEON_R200): radeon_3d's R100 words as the R200's registers (units 0-2 and
 * stages 0-2), the vertices homogeneous in 3D_DRAW_IMMD_2 packets. tri.c calls these; the R100's TCL (tcl.c) is not
 * the R200's and isn't used there. */
void r200_3d_forget(void);
void r200_3d_emit(const radeon_ctx3d *c, int all);
void r200_prim(uint32_t type, const radeon_vertex *const *v, int nv, int what);
void r200_vtx_regs(uint32_t f0, uint32_t f1, uint32_t vte, uint32_t vap);
extern void (*r200_trace)(uint32_t reg, uint32_t v);   /* (tests: r200tri.c's register writes) */
/* r200tcl.c: the R200's transform engine behind tcl.c's API (tcl.c branches here on RADEON_R200) */
void r200_tcl_forget(void);
void r200_tcl_emit(void);
void r200_tcl_vectors(unsigned start, unsigned stride, const float *v, int n);
void r200_tcl_scalars(unsigned start, unsigned stride, const float *v, int n);
void r200_tcl_material(const float m[17]);
void r200_tcl_light(int i, const float vec[24], const float scl[6]);
void r200_tcl_guard_band(void);
void r200_tcl_draw(uint32_t prim, uint32_t vfmt, uint32_t addr, int dwords, int n);
void r200_tcl_draw_indexed_s(uint32_t prim, uint32_t vfmt, uint32_t addr, int dwords, int stride, const uint16_t *idx,
                             int n);
extern int r200_tcl_index_mode;         /* (indexed draws: 0 INDX_2 from r200_tcl_index_mem, 1 DRAW_INDX inline, 2
                                         * RNDR_GEN_INDX_PRIM inline; DTCL2 settles which) */
extern uint32_t r200_tcl_index_mem, r200_tcl_index_bytes;     /* (r200tri.c: shared with r200tcl.c) */
extern volatile uint8_t *r200_tcl_index_sys;   /* (D6: the index ring in system memory: r200tcl.c) */
extern uint32_t r200_tcl_index_sys_chip;
/* Where the index ring is ("DGL-RADEON dma+ idx=..." through radeon_log; nothing without one): its user places it
 * after the open's DMA lines (DOS-GL at its first engine draw), so it says so then; the device's close says it too. */
void r200_tcl_say_index(void);

/* tcl.c: the transform engine (RADEON_HAS_TCL chips; gl/docs/dx7.md X3), through the command processor only.
 * radeon_tcl's words are SE_TCL_OUTPUT_VTX_FMT's and the consecutive registers after it, written at radeon_tcl_emit
 * (the draws call it) where they changed. radeon_tcl_on: radeon_3d for vertices the engine transforms (the viewport
 * transform on, w as clip w) or, off, the window-space ones radeon_3d_init set up. The matrices: GL's column-major
 * into a slot (MODEL_PROJ 0, MODEL 1, MODEL_IT 2, TEXMAT_0..2 3..5: radeon_tcl_defaults' selects); vectors and
 * scalars into the engine's memories at a start and stride. A draw: an array of dwords-sized vertices at addr (in
 * the chip's space: radeon.fb_location + a video memory offset), as vfmt (RADEON_CP_VC_FRMT_*) says, n of them; or
 * n 16-bit indices into it (lists in pieces; a strip or fan at most RADEON_TCL_PIECE). */
typedef struct {
    uint32_t output_vtx_fmt, output_vtx_sel, matrix_select_0, matrix_select_1, ucp_vert_blend_ctl, texture_proc_ctl,
             light_model_ctl, per_light_ctl[4];
} radeon_tcl_regs;
extern radeon_tcl_regs radeon_tcl;
/* (300, as Mesa's radeon_tcl.c's GET_MAX_HW_ELTS: "testing shows a maximum around here". DOS-GL's first 4,092 hung
 * the P3's 7500 in Echoes' ECHB fly scene, 2026-11-25: a fence never reached, the PC down till a power cycle.
 * A multiple of 6, so a list's piece ends at a triangle's end.) */
#define RADEON_TCL_PIECE 300
void radeon_tcl_defaults(void);
void radeon_tcl_on(int yes);
uint32_t radeon_tcl_window_cntl(void);  /* SE_CNTL as the window-space draws have it (the engine's start from it) */
int  radeon_tcl_is_on(void);
extern int radeon_tcl_live;             /* (the same, for a test without a call) */
void radeon_tcl_forget(void);           /* (a new 3D state: everything written again) */
void radeon_tcl_emit(void);
void radeon_tcl_viewport(const float v[6]);     /* x scale, offset, y scale, offset, z scale, offset */
void radeon_tcl_vectors(unsigned start, unsigned stride, const float *v, int n);
void radeon_tcl_scalars(unsigned start, unsigned stride, const float *v, int n);
void radeon_tcl_matrix(int slot, const float m[16]);
void radeon_tcl_matrix_t(int slot, const float m[16]);  /* (as it is: an inverse's, for MODEL_IT) */
void radeon_tcl_guard_band(void);
void radeon_tcl_material(const float m[17]);    /* (X3b: emission, ambient, diffuse, specular RGBA, shininess) */
void radeon_tcl_light(int i, const float vec[24], const float scl[6]);     /* (X3b: light i's vectors, scalars) */
/* (X3b) the engine's vector memory: 122 the light model's ambient, 124 the eye vector (x, y, z, the normals' rescale) */
#define RADEON_TCL_VEC_GLOBAL_AMBIENT 122u
#define RADEON_TCL_VEC_EYE            124u
void radeon_tcl_draw(uint32_t prim, uint32_t vfmt, uint32_t addr, int dwords, int n);
void radeon_tcl_draw_indexed(uint32_t prim, uint32_t vfmt, uint32_t addr, int dwords, const uint16_t *idx, int n);
void radeon_tcl_draw_indexed_s(uint32_t prim, uint32_t vfmt, uint32_t addr, int dwords, int stride, const uint16_t *idx,
                               int n);         /* (vertices stride dwords apart: LOAD_VBPNTR's stride field) */
extern int radeon_tcl_sync;            /* 6 (default): the 3D engine idle between pieces, before new state; 0 none */
extern int radeon_tcl_piece;            /* the indices a list's packet takes (RADEON_TCL_PIECE; tests only) */
extern int radeon_tcl_pending;          /* (sync 6: an engine draw sent, no wait since) */
extern int radeon_tcl_adjacent;         /* (sync 6: an engine draw sent, no wait and no matrix since) */
extern int radeon_test_stick;           /* (tests: the next CPU-path draw sticks the engine for good) */
void radeon_tcl_settle(void);           /* (sync 6: the 3D engine waited for if an engine draw is pending) */
extern int radeon_tcl_old_packets;      /* 1 (default): 3D_RNDR_GEN_INDX_PRIM, Mesa 7's; 0: LOAD_VBPNTR + DRAW_INDX */

/* chip.c: a surface over the depth buffer at off (1 KB aligned), bytes long (a multiple of 1 KB), pitch_bytes a row,
 * 16 or 32 bits (24-bit Z with its stencil): the CPU's reads and writes there translated to the chip's tiling, so
 * the CPU sees the buffer linear. 0, or -1 (not aligned). radeon_depth_surface_off: none (before text mode), after an
 * engine sync: that sync's result (for the close's log). */
int  radeon_depth_surface(uint32_t off, uint32_t bytes, int pitch_bytes, int bits);
int  radeon_depth_surface_off(void);

/* cp.c: the command processor (RD3). radeon_cp_init loads the microcode (pairs: 256 x low, high words; NULL: the
 * embedded R100 table) and starts the chip fetching a ring of bytes (a power of two, 4 KB to 256 KB) in
 * conventional memory through its PCI GART: 0, or -1 with everything put back (drawing then stays on plain
 * register writes). While it runs, every drawing-engine register goes as a packet (radeon_out), and radeon_sync
 * waits for the ring. */
extern const uint32_t radeon_cp_microcode[256 * 2];
extern const uint32_t radeon_cp_microcode_r200[256 * 2];   /* (the R200 family's) */
extern const uint32_t radeon_cp_microcode_r300[256 * 2];   /* (the R300 family's: radeon_cp_init's default there) */
extern const uint32_t radeon_cp_microcode_r420[256 * 2];   /* (the R400 family's) */
extern const uint32_t radeon_cp_microcode_r520[256 * 2];   /* (the R500 family's: R5-2) */
/* GB_TILE_CONFIG for the chip (16-pixel tiles; the pipe count: one on the RV3xx, the R400 family's from
 * R400_GB_PIPE_SELECT, the DRM's radeon_init_pipes) */
int radeon_r300_pipes(void);
int radeon_rv530_zpipes(void);              /* (D10b) the RV530's Z pipes: 1 or 2 (RV530_GB_PIPE_SELECT2) */
uint32_t radeon_r300_tile_config(void);
/* The card's PCI command register: its bus master bit set (where it wasn't), the register as it was returned. */
uint32_t radeon_pci_bus_master(void);
uint32_t radeon_pci_bus_master_set(int on);  /* (its bit set or cleared, the register as it was returned) */
void radeon_fill_masked(int x, int y, int w, int h, uint32_t value, uint32_t mask);    /* (only mask's bits written) */
extern uint32_t radeon_cp_gart_start;
int  radeon_cp_init(const uint32_t *pairs, uint32_t bytes);
int  radeon_cp_running(void);
/* The chip is given whole packets only (cp.c): a call of radeon_cp_out, or a radeon_cp_reserve and its
 * radeon_cp_advance, holds whole packets, never part of one (half the ring at most) */
void radeon_cp_out(const uint32_t *d, int n);
/* (one packet whose head and data lie apart, nh + nd dwords: written whole, then given to the ring) */
void radeon_cp_out_parts(const uint32_t *head, int nh, const uint32_t *data, int nd);
/* (a register write as radeon_out, the R300 family's upload ports, GA_US_VECTOR_DATA and PVS_UPLOAD_DATA after their
 * index registers, given to the chip a whole instruction or constant at a time) */
void radeon_out_unit(uint32_t reg, uint32_t v);
uint32_t radeon_cp_word(uint32_t at);       /* the ring's word at a position, for a stuck engine's dump */
void radeon_cp_reg(uint32_t reg, uint32_t v);
uint32_t *radeon_cp_reserve(int n);     /* n contiguous dwords at the write index to fill (NULL: not running) */
void radeon_cp_advance(int n);          /* ... and given to the ring */
void radeon_cp_flush(void);
#if defined(RADEON_FREEZE_PROBE)
/* (the freeze probe's build: every flush through the probe, its caller's file and line with it; cp.c) */
void radeon_cp_flush_at(const char *file, int line);
#define radeon_cp_flush() radeon_cp_flush_at(__FILE__, __LINE__)
void radeon_cp_probe_frame(void);
void radeon_probe_vbpntr(int n, const uint32_t esize[6], const uint32_t stride[6], const uint32_t addr[6]);
void radeon_probe_draw(uint32_t prim, uint32_t count, uint32_t vmax, uint32_t maxidx);
#endif
int  radeon_cp_idle_wait(uint32_t timeout_us);
int  radeon_cp_idle_poll(void);         /* (not waiting: the purge queued once, then 1 when fetched and idle) */
void radeon_cp_stop(void);
int  radeon_cp_abandon(void);           /* after a hang: the CP off at once, radeon_engine_recover; 0: back */
void radeon_cp_forget(void);
/* A vertex area in conventional memory beside the ring, through the same GART (the transform engine's vertices: the
 * CPU writes cached memory, the chip fetches it): radeon_cp_varea_want bytes (a multiple of 4 KB) asked for before
 * radeon_cp_init; radeon_cp_varea NULL when there is none (not asked, or DOS hadn't the room). Fences say when the
 * chip is past what was queued: radeon_cp_fence after it, radeon_cp_fence_wait (0, or -1 at the time-out). */
/* (docs/radeon.md's AGP part, t42pro's RV350 on the 855PM) AGP for the ring and the vertex area, asked before
 * radeon_cp_init (DOS-GL: DGL_RADEON_AGP, _RATE, _SBA; never by default until measured): RADEON_AGP_GART, through the
 * host bridge's own GART and its aperture (mga/agp.h); RADEON_AGP_DIRECT, AGP cycles to the block's own addresses (no
 * GART: the 855PM's datasheet allows them outside its aperture; a GLOS machine lends the AGP command, not the GART).
 * Either needs the block write-combining (GLOS's DRAW CACHE: AGP reads don't snoop the CPU's caches). Any refusal, or
 * a first fetch that doesn't arrive: a DGL-WARN line naming why, everything put back, and the AIC's GART over PCI as
 * before. The AGP R300-family chips only (the RV350s). radeon_cp_agp: the running ring's way (0: not AGP), at
 * radeon_cp_agp_rate_on x. */
enum { RADEON_AGP_OFF, RADEON_AGP_GART, RADEON_AGP_DIRECT };
extern int radeon_cp_agp_want;          /* RADEON_AGP_* */
extern int radeon_cp_agp_rate;          /* at most this rate (1, 2 or 4; 0: X.org's quirk for the pair, else the
                                           fastest both have) */
extern int radeon_cp_agp_sba;           /* sideband addressing, where both have it */
extern int radeon_cp_agp, radeon_cp_agp_rate_on;
extern uint32_t radeon_cp_varea_want;
extern uint8_t *radeon_cp_varea;
extern uint32_t radeon_cp_varea_gart, radeon_cp_varea_bytes;
uint32_t radeon_cp_fence(void);
int  radeon_cp_fence_wait(uint32_t f, uint32_t timeout_us);
void radeon_cp_peek(uint32_t *rp, uint32_t *wp, const volatile uint32_t **base, uint32_t *dwords);
void radeon_cp_flush_some(uint32_t n); /* (the ring's dwords to the chip once n or more are waiting) */
uint32_t radeon_cp_wptr(void);          /* (diagnostics: the CPU's write index, no register read) */
void radeon_out(uint32_t reg, uint32_t v);      /* a drawing-engine register, either way */
/* (engine2d.c) Bytes into video memory through the command stream, ordered with the drawing around them: texture
 * levels without an engine sync. off and bytes multiples of 32. 0, or -1 without the command processor. */
int  radeon_upload(uint32_t off, const uint32_t *data, uint32_t bytes);
extern void (*radeon_cp_trace)(const char *stage, uint32_t a, uint32_t b);     /* (a test's log of radeon_cp_init's steps) */
/* What the chip reads, or could write, in system memory, said once after radeon_cp_init ("DGL-RADEON dma" lines,
 * radeon_log): the block's parts by linear and physical address, the GART's range, the write-back and AGP registers */
void radeon_cp_say_dma(void);

/* cursor.c: the hardware cursor (64 x 64), as the Rage 128 layer's: the AND and XOR masks, rows of 8 bytes, the
 * leftmost pixel in bit 7; stored at off (a multiple of 16); colours 0xRRGGBB; radeon_cursor_move takes the image's
 * top left corner, as far as 63 pixels off the top or the left. */
#define RADEON_CURSOR_BYTES 1024u
int  radeon_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512]);
void radeon_cursor_colours(uint32_t c0, uint32_t c1);
void radeon_cursor_show(int on);
void radeon_cursor_move(int x, int y);

/* r300tri.c: the R300 family's 3D engine by plain register writes (RX2): its defaults, then the state and the
 * draw for Gouraud triangles (eight floats a vertex: x, y, z, w in window coordinates, then r, g, b, a) into a
 * 32-bit surface at off, pitch_bytes a row, w x h. */
void r300_3d_init(void);
void r300_tri0_state(uint32_t off, int pitch_bytes, int w, int h);
void r300_tri0_draw(const float *v, int n);
/* RX2's second part: a linear depth buffer (16 bits, or 24 with an 8-bit stencil) at off, pitch_px a row; func the
 * test (R300_ZS_*), write its writes; func < 0: none. */
void r300_depth(uint32_t off, int pitch_px, int bits, int func, int write);
/* (D3, gl/docs/dx9.md) Multisampling: r300_ms set, the colour and depth buffers given are the multisample ones
 * (always tiled); r300_msaa the count's GB_AA_CONFIG and sample positions; r300_a2c alpha to coverage (with r300_ms,
 * through r300_alpha_test); the resolve's registers around a quad over the whole buffer, the samples averaged into
 * dst (linear). */
extern int r300_ms, r300_a2c;
void r300_msaa(int samples);
void r300_resolve_begin(uint32_t ms_off, int pitch_px, uint32_t dst_off, int dst_pitch_px);
void r300_resolve_end(void);
/* RX3's first: texture unit 0 (ARGB8888, linear, w x h texels, pitch_px a row, at off; wrapped; linear or nearest)
 * and the fragment program that samples it at the second stream's (s, t) and writes the texel. */
void r300_tex0(uint32_t off, int w, int h, int pitch_px, int linear);
/* RX3's general path. A vertex: x, y, z, w, then r, g, b, a, then n texture coordinate sets of s, t, r, q (n 0-2). */
void r300_layout(int n);
void r300_layout_fog(int n, int fog);
void r300_layout_vec(int nvec);             /* (D8) nvec four-float vectors after the position into temps 0.. (1-8) */
/* Texture unit u mipmapped: ARGB8888 levels from w x h (powers of two) down to levels of them, each at
 * r300_mip_offset's place from off; min 0 nearest 1 linear; mip 0 none 1 nearest 2 linear; mag 0 nearest 1 linear. */
void r300_unit_mip(int u, uint32_t off, int w, int h, int levels, int min, int mip, int mag);
uint32_t r300_mip_offset(int w, int h, int level);         /* (bytes from level 0's start; 32-bit texels) */
uint32_t r300_mip_offset_cpp(int w, int h, int level, int cpp);   /* (... texels of cpp bytes; rows 32-byte aligned) */       /* (fog: one more set after them, its s the fog factor, 1 no fog) */
void r300_fog_color(const float *rgb);
void r300_fog(int mode, float start, float end, float density);    /* 1 LINEAR, 2 EXP, 3 EXP2 per pixel from the
                                                                        distance in the fog set; 0: the set's factor */
/* Texture unit u: ARGB8888, linear, at off; w x h texels, pitch_px a row; linear or nearest; wrapped. */
void r300_unit(int u, uint32_t off, int w, int h, int pitch_px, int linear);
/* The fragment program for n units (0-2) whose environments are env[] (GL's, in turn on the colour), unit u sampled
 * at set u's coordinates. */
#define R300_ENV_REPLACE  0
#define R300_ENV_MODULATE 1
#define R300_ENV_DECAL    2
#define R300_ENV_ADD      3
#define R300_ENV_BLEND    4             /* (unit u's environment colour: r300_env_color) */
void r300_fprog_env(int n, const int *env);
void r300_env_color(int u, const float *rgba);  /* GL_TEXTURE_ENV_COLOR of unit u (fragment constant u) */
void r300_draw(const float *v, int n);      /* n vertices (a multiple of 3) of r300_layout's floats */
extern int r300_immd;                       /* (the ring running: 1 vertices in 3D_DRAW_IMMD_2 packets, 0 register writes) */
/* GL blending (factors R300_BLEND_GL_*, the same for alpha, the equation add) or off; the alpha test (func 0-7 in GL's
 * order, never to always; ref 0-255) or off. */
void r300_blend(int on, int src, int dst);
void r300_alpha_test(int on, int func, int ref);
/* The stencil (a Z24S8 buffer from r300_depth(.., 24, ..)): func R300_ZS_* (as the depth's), ops R300_SOP_*, both
 * faces alike; off. The colour writes on or off. */
#define R300_SOP_KEEP    0
#define R300_SOP_ZERO    1
#define R300_SOP_REPLACE 2
#define R300_SOP_INCR    3              /* (saturating, as GL's INCR; 6 and 7 the wrapping ones) */
#define R300_SOP_DECR    4
#define R300_SOP_INVERT  5
void r300_stencil(int on, int func, int ref, int mask, int wmask, int fail, int zfail, int zpass);
/* (D9, R300 and R400 families) the back faces' stencil function and operations (ATI_separate_stencil: the reference
 * and masks shared), after r300_stencil; the faces called front (cw: clockwise in the target's rows); occlusion
 * counts: begin clears the counter, end has each pipe write its count to off + 4 pipe (radeon_r300_pipes words) */
#define R300_SOP_INCR_WRAP 6
#define R300_SOP_DECR_WRAP 7
void r300_stencil_back(int on, int func, int fail, int zfail, int zpass);
void r300_front_face(int cw);
void r300_query_begin(void);
void r300_query_end(uint32_t off);
int  r300_query_words(void);                 /* (D10b) the words an end writes: pipes, or the RV530's Z pipes */
void r300_hdp_invalidate(void);             /* (the host path's read buffer emptied: the CPU reads the chip's writes) */
void r300_color_mask(int on);
/* RX5, for DOS-GL's back end: the colour buffer (ARGB8888 at 32 bits, RGB565 at 16) and the scissor [x0, x1) x
 * [y0, y1); the channels written (bit 0 red, 1 green, 2 blue, 3 alpha); the vertices' w as 1/w (perspective-correct
 * varyings) or 1; a texture unit with its wraps (R300_TX_CLAMP_*) and filters. */
void r300_target(uint32_t off, int pitch_bytes, int bpp, int x0, int y0, int x1, int y1);
void r300_color_mask4(unsigned rgba);
void r300_perspective(int on);
/* D6: the card's own transform (a generated vertex program, r500vs.c's words) */
void r300_tcl_load(int base, const uint32_t *w, int n);
void r300_tcl_const(int index, const float (*v)[4], int n);
void r300_tcl_on(int base, int n, int nconst, int ni, int nout, const float scale[3], const float offset[3],
                 uint32_t cull);
void r300_tcl_off(void);
void r300_poly_offset(int on, float scale, float units);  /* (the engine's triangles' polygon offset) */
/* (D6) The engine's inputs from memory in their own types: stream formats (after r300_tcl_on), the streams' pointers,
 * a draw of the vertices in order, and a draw by indices in the packet (-1: too many for one) */
void r300_tcl_streams(int n, const uint32_t *type, const uint32_t *swz);
extern int r300_tcl_settle;             /* (1: caches flushed and the engine idle after each draw from memory) */
void r300_vbpntr(int n, const uint32_t esize[6], const uint32_t stride[6], const uint32_t addr[6], int indexed);
void r300_draw_vbuf(uint32_t prim, uint32_t count);
int r300_draw_indices(uint32_t prim, const int32_t *idx, int n, uint32_t vmax);
/* A texture format (RX5): its TX_FORMAT1 word (the layout and the channels' swizzle: luminance read as L, L, L, 1,
 * intensity as I, I, I, I, alpha as 0, 0, 0, A, luminance-alpha as L, L, L, A) and its bytes a texel. */
enum { R300_TEXF_ARGB8888, R300_TEXF_RGB565, R300_TEXF_ARGB1555, R300_TEXF_ARGB4444, R300_TEXF_L8, R300_TEXF_I8,
       R300_TEXF_A8, R300_TEXF_LA88, R300_TEXF_DXT1, R300_TEXF_DXT1A, R300_TEXF_DXT3, R300_TEXF_DXT5,
       R300_TEXF_Z16, R300_TEXF_Z24 };  /* (D10: depth textures as the Z buffer keeps them: Z16, Z24S8 with the depth in
                                         * bits 8-31) */
/* (D10) A depth texture's unit, one level (Mesa 20.3.5's r300_texture.c): Z16 read as X16; Z24 as Y8X24 with
 * TX_FORMAT2's MSB on the R500 (all 24 bits), as Y16X16's Y on the R300/R420 (the top 16). With cmp the depth in
 * every channel, for the fragment program's compare (r300_stage.cmp); without, by the mode (dmode 0 luminance, 1
 * intensity, 2 alpha). Wraps as r300_unit_tex's (R300_TX_CLAMP_CLAMP_BORDER too), border: the border's depth 0..1. */
void r300_unit_z(int u, uint32_t off, int w, int h, int min, int mag, int wrap_s, int wrap_t, int fmt, int cmp,
                 int dmode, float border);
void r300_unit_border(int u, uint32_t border);   /* (D10) a unit's border colour (ARGB8888), after r300_unit_tex_q */
/* A level's layout in format f (Mesa 20.3.5's r300_texture_desc.c): rows (of texels, or of 4x4 blocks for DXT) each
 * 32-byte aligned, levels one after another from the base. */
uint32_t r300_level_pitch(int f, int w);                    /* bytes a row */
int r300_level_rows(int f, int h);
uint32_t r300_mip_offset_fmt(int f, int w, int h, int level);   /* bytes from level 0's start */
uint32_t r300_tex_format(int f);
int r300_tex_cpp(int f);
void r300_unit_tex(int u, uint32_t off, int w, int h, int levels, int min, int mip, int mag, int wrap_s, int wrap_t,
                   int fmt);
/* (D1, gl/docs/dx9.md) the same with an anisotropy (1: none; 2-16) and a level-of-detail bias (in 256ths of a level):
 * above 1 the linear filters become anisotropic and TX_FILTER0's MAX_ANISO the ratio (Mesa's r300_anisotropy); with
 * r300_aniso_hq on an R500 also TX_FILTER1's own ratio and HIGH_QUALITY (Mesa's r500_anisotropy, which it keeps for a
 * debug flag: "a performance killer"); the bias in TX_FILTER1's LOD_BIAS, a 32nd of a level (Mesa's r300_state.c) */
void r300_unit_tex_x(int u, uint32_t off, int w, int h, int levels, int min, int mip, int mag, int wrap_s, int wrap_t,
                     int fmt, int aniso, int bias256, int pitch_px, int cube);   /* (D10b) rectangles, cube maps */
void r300_unit_tex_q(int u, uint32_t off, int w, int h, int levels, int min, int mip, int mag, int wrap_s, int wrap_t,
                     int fmt, int aniso, int bias256);
extern int r300_aniso_hq;
/* The fragment program for n stages (texture units 0 to n - 1 in turn) by GL's texture environments and the textures'
 * base formats (GL 1.3's table; a texel stored as RGBA with an RGB or luminance texture's alpha 1, an intensity's
 * every channel I), then fog when r300_layout_fog asked for it. */
#define R300_FAM_RGBA  0
#define R300_FAM_RGB   1
#define R300_FAM_ALPHA 2
#define R300_FAM_LUM   3
#define R300_FAM_LA    4
#define R300_FAM_INT   5
/* A stage's GL_COMBINE_ARB (env R300_ENV_COMBINE): per half the function (R300_CMB_*), three arguments (a source,
 * R300_CSRC_*: TEX(u) a unit's texel; an operand, R300_COP_*: the colour, 1 - it, the alpha, 1 - it) and the scale
 * (1, 2 or 4). */
#define R300_ENV_COMBINE  5
enum { R300_CMB_REPLACE, R300_CMB_MODULATE, R300_CMB_ADD, R300_CMB_ADD_SIGNED, R300_CMB_INTERPOLATE, R300_CMB_SUBTRACT,
       R300_CMB_DOT3_RGB, R300_CMB_DOT3_RGBA };
enum { R300_CSRC_PREVIOUS = -1, R300_CSRC_PRIMARY = -2, R300_CSRC_CONSTANT = -3 };   /* (0 .. 7: TEX(u) = u) */
enum { R300_COP_COLOR, R300_COP_ONE_MINUS_COLOR, R300_COP_ALPHA, R300_COP_ONE_MINUS_ALPHA };
typedef struct { int src, op; } r300_arg;
typedef struct {
    int env, family;
    int fn[2], scale[2];                    /* [0] colour, [1] alpha */
    r300_arg arg[2][3];
    /* (D10) proj: the coordinates projective, the lookup divides by q (TEX_INST PROJ); cmp: 1 + GL's compare function
     * (0 never .. 7 always, GL's order) for a depth texture's unit, the compare done by the program after the lookup
     * (Mesa's radeon_program_tex.c, but EQUAL and NOTEQUAL exact): r over q, held to 0..1, against the texel's depth,
     * 1 or 0 by the mode (dmode 0 luminance (v, v, v, 1), 1 intensity, 2 alpha (1, 1, 1, v)) as the unit's texel */
    int proj, cmp, dmode;
} r300_stage;
void r300_fprog(int n, const r300_stage *st);
/* (D8, R300 and R400 families) an ARB fragment program compiled by r300fp.c: its words, nodes, temps and depth
 * output; its constant slots' values (24-bit floats) */
struct r300_fp_s;
void r300_fprog_load(const struct r300_fp_s *f);
void r300_fprog_consts(const float (*k)[4], int n);
void r300_tx_enable(uint32_t mask);         /* (D8) the units a program reads on, the rest off */
void r300_trace_dump(void (*say)(const char *line));   /* the layer's last 32 calls, a DGL-R300TRACE line each */
/* Glide's colour and alpha combines (RX6) as the fragment program, exactly (differences unclamped until the end): per
 * half the function (R300_GF_*, Glide's GR_COMBINE_FUNCTION_ numbering), local, other, the local alpha and the factor
 * (each a source, R300_GS_*, its colour or alpha), the factor complemented, the result inverted. Sources: the
 * rasteriser's colour, the constant colour (fragment constant 0: r300_env_color(0, ..)), unit 0's texel when textured.
 * alpha_times_texel: the alpha times the texel's alpha after it (chroma-keyed texels' alpha 0 for the alpha test).
 * Then fog when r300_layout_fog asked for it (r300_fog's mode 0: the factor given in the fog set). */
enum { R300_GS_ZERO, R300_GS_ONE, R300_GS_ITER, R300_GS_CONST, R300_GS_TEX };
enum { R300_GF_ZERO = 0, R300_GF_LOCAL = 1, R300_GF_LOCAL_ALPHA = 2, R300_GF_SCALE_OTHER = 3,
       R300_GF_SCALE_OTHER_ADD_LOCAL = 4, R300_GF_SCALE_OTHER_ADD_LOCAL_ALPHA = 5, R300_GF_SCALE_OTHER_MINUS_LOCAL = 6,
       R300_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL = 7, R300_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA = 8,
       R300_GF_SCALE_MINUS_LOCAL_ADD_LOCAL = 9, R300_GF_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA = 0x10 };
typedef struct { int src, alpha; } r300_gsrc;
typedef struct {
    int func;
    r300_gsrc local, other, alocal, factor;
    int factor_inv, invert;
} r300_ghalf;
void r300_fprog_glide(int textured, const r300_ghalf *c, const r300_ghalf *a, int alpha_times_texel);

#endif
