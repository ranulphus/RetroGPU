/* sis6326.h - RetroGPU's SiS 6326 register layer (docs/sis.md, the SiS 6326 and Permedia 2 plan's SI1): finding
 * and mapping the chip (BAR0 the frame buffer, BAR1 the registers), the extension registers opened for the session,
 * the MMIO window and the linear window (8 MB by SR21 D7, as X.Org writes it), modes through the BIOS's VBE, the
 * display start and pitch, the Turbo Queue at 4 MB - 64 KB, bounded idle waits with a stop on a stuck engine, 2D
 * through the engine and the hardware cursor. Everything it changes is put back at sis_unmap. Port-neutral: only
 * mga/sys.h's platform calls.
 *
 * Video memory as the layer keeps it (the low 4 MB is all the display, the 2D engine, the cursor and the queue
 * reach; an 8 MB card's upper 4 MB is the 3D engine's, written by the CPU through the 8 MB window):
 *   0 .. SIS_STAGING_OFF          the caller's (front and back buffers, off-screen surfaces)
 *   SIS_STAGING_OFF, 64 KB        the layer's staging: images and mono bitmaps the CPU writes for the engine
 *   SIS_TQ_OFF, 32 KB             the Turbo Queue (SR2C = 126)
 *   SIS_CURSOR_OFF, 1 KB          the cursor's image (SR38[7:4] = F, pattern F: X.Org's place)
 * and above 4 MB (through SR21 D7, which the BIOS's VBE mode sets itself) only what the 3D engine reads as
 * textures: the 3D engine's Z and colour writes wrap at 4 MB as the 2D engine does, its texture reads don't (the
 * P3's SISTRI0, 2026-12-11). So colour buffers and Z go low, textures high. */
#ifndef SIS6326_SIS6326_H
#define SIS6326_SIS6326_H
#include <stdint.h>

#define SIS_STAGING_OFF         0x3E0000u
#define SIS_STAGING_BYTES       0x10000u
#define SIS_TQ_OFF              0x3F0000u
#define SIS_CURSOR_OFF          0x3FFC00u
#define SIS_TOP_BYTES           0x20000u    /* the layer's area, [SIS_STAGING_OFF, 4 MB): what GLOS's attach maps */

typedef struct {
    int      bus, dev;
    uint16_t device_id;
    uint8_t  revision;
    uint32_t fb_phys, mmio_phys;    /* BAR0 (the frame buffer), BAR1 (the registers, 64 KB) */
    uint32_t vram_bytes;            /* SR0C by X.Org's table (8 MB on the P3's card) */
    uint32_t fb_bytes;              /* BAR0 mapped: 8 MB when the card has it and nothing else on PCI claims
                                       BAR0 + 4..8 MB, else the low 4 MB (or less) */
    int      upper;                 /* 1 while SR21 D7 is set (the CPU's window over 8 MB: sis_window_8mb) */
    int      tq;                    /* 1 while the Turbo Queue is on */
    int      mode_bpp, mode_pitch;  /* the mode the layer set (0: none) */
    int      d3;                    /* 1 while the layer has the 3D engine on (SR39 D2): its idle counts too */
    volatile uint8_t *fb;
    volatile uint8_t *mmio;
    volatile uint8_t *top;          /* the layer's area alone mapped, [SIS_STAGING_OFF, 4 MB), where fb is NULL (GLOS's
                                       attach, rg/sis_dev.h: it maps no more of the card's memory); else NULL */
} sis_chip;

extern sis_chip sis;
/* The card's memory at off as the CPU writes it: fb's, or (fb NULL) top's for the layer's area; NULL if not mapped */
static inline volatile uint8_t *sis_card(uint32_t off)
{
    if (sis.fb)
        return sis.fb + off;
    return sis.top && off >= SIS_STAGING_OFF && off - SIS_STAGING_OFF < SIS_TOP_BYTES ? sis.top + (off - SIS_STAGING_OFF)
                                                                                       : (volatile uint8_t *)0;
}
/* 1 once a wait on the engine ran out: from then on the layer neither writes the engine's registers nor waits on
 * them (a full queue holds the PCI bus), and sis_dead_why names the wait */
extern int sis_dead;
extern const char *sis_dead_why;
extern uint16_t sis_dead_status;            /* 82AA as read when it ran out */
extern uint32_t sis_dead_dst, sis_dead_tstatus;     /* 8284 (D31: colour expansion busy) and TSTATUS then */
extern uint32_t sis_dead_polls, sis_dead_us;        /* the wait's polls and its time by the clock */
/* The bounded waits (queue.c): poll, then sis_wait_over(&w, timeout, min_polls) after each poll that found the
 * engine busy: 1 once the time is over by the clock (read every 64 polls after the first 256) and min_polls polls
 * have run. sis_wait_polls and sis_wait_clocks count them all (the probes' and the device's statistics). */
typedef struct { uint32_t polls, t0, elapsed; } sis_wait;
int sis_wait_over(sis_wait *w, uint32_t timeout_us, uint32_t min_polls);
extern uint32_t sis_wait_polls, sis_wait_clocks;

/* The registers (host tests build the layer with SIS6326_MODEL and supply these) */
#ifdef SIS6326_MODEL
uint32_t sis_rd32(uint32_t off);
uint16_t sis_rd16(uint32_t off);
void sis_wr32(uint32_t off, uint32_t v);
void sis_wr16(uint32_t off, uint16_t v);
void sis_wr8(uint32_t off, uint8_t v);
#else
static inline uint32_t sis_rd32(uint32_t off) { return *(volatile uint32_t *)(sis.mmio + off); }
static inline uint16_t sis_rd16(uint32_t off) { return *(volatile uint16_t *)(sis.mmio + off); }
static inline void sis_wr32(uint32_t off, uint32_t v) { *(volatile uint32_t *)(sis.mmio + off) = v; }
static inline void sis_wr16(uint32_t off, uint16_t v) { *(volatile uint16_t *)(sis.mmio + off) = v; }
static inline void sis_wr8(uint32_t off, uint8_t v) { *(volatile uint8_t *)(sis.mmio + off) = v; }
#endif

/* chip.c */
int  sis_find(void);                /* 0: a 6326 on PCI (buses 0-7); sis's PCI fields filled */
uint32_t sis_vram_size(void);       /* SR0C's memory size, read with SR05 opened and put back (before sis_map too) */
/* The card taken (BAR1 and BAR0's first 64 KB mapped) before any register is read: under GLOS a program in a
 * machine gets the card's own VGA ports so. sis_map takes it; sis_unmap lets go last. 0, or -1 (not mapped) */
int  sis_take(void);
void sis_release(void);
/* 1: 3C4/3C5 reach the card's own sequencer (SR05 reads A1h after the unlock, SR0C not 0); 0: a virtual VGA's
 * (GLOS's NDOS machine for an unmarked program), sis_virtual_why saying what was read. sis_map returns -2 then. */
int  sis_regs_real(void);
extern char sis_virtual_why[128];
/* 0: the extension registers open (SR05), the MMIO window on (SR0B D[6:5] = 3) with the engine's registers (SR27
 * D6), BAR1 and BAR0 mapped; the registers it changes are kept as found. -2: the VGA registers aren't the card's
 * (sis_regs_real, sis_virtual_why); -1 otherwise. */
int  sis_map(void);
/* The engine idled, the queue off, the BIOS's text mode if the layer set a graphics mode, then every register it
 * changed as found and the lock as found; sis_restore_ok says whether they read back so (sis_restore_why if not) */
void sis_unmap(void);
extern int sis_restore_ok;
extern int sis_restore_by_glos;         /* the last unmap found the VGA ports a GLOS machine's (its text mode): GLOS's
                                           guard puts the registers back, sis_restore_why says so */
extern char sis_restore_why[160];
uint8_t sis_sr_read(uint8_t index);
void    sis_sr_write(uint8_t index, uint8_t value);
uint8_t sis_cr_read(uint8_t index);
void    sis_cr_write(uint8_t index, uint8_t value);
uint32_t sis_pci_read32(int bus, int dev, int fn, int reg);
void     sis_pci_write32(int bus, int dev, int fn, int reg, uint32_t v);
/* Whether another PCI function's memory BAR or ROM, or a bridge's memory window, lies in [lo, hi): 1 (who names
 * it), else 0. BARs are not sized: a BAR claims from its base. */
int  sis_range_claimed(uint32_t lo, uint32_t hi, char *who, int who_bytes);
extern uint8_t sis_found_sr[64];    /* SR00-3F as sis_map found them (SR39 D2, the 3D engine, kept off) */
extern int sis_found_3d_on;         /* SR39 D2 was on as found (an earlier program left 3D on): put back off */
/* In text mode, what a killed program left (SR05 open, SR27, SR2C, SR3C, SR39 D2, SR2F D4, SR0B D[6:5]/D0, SR06
 * D[7:6] other than the BIOS's text mode has them) set to the BIOS's text-mode values at sis_map, before any BIOS
 * call, and put back so at sis_unmap; "" when nothing was */
extern char sis_found_fixed[128];

typedef struct {
    uint16_t mode, width, height, bpp, pitch_bytes;     /* bpp 8, 15 or 16 (24, packed, with sis_modes_24) */
} sis_mode;
int  sis_list_modes(sis_mode *out, int max);
/* 1: sis_list_modes takes the BIOS's 24-bit packed modes too (the 2D engine's fills, copies and blits at 24: SISTWOD
 * and SATTACH ask for them by name; DOS-GL's device and Glide's never set it). 0 by default. */
extern int sis_modes_24;
/* Why the last sis_list_modes found what it did (the probes log it) */
typedef struct {
    int      bios_state;            /* 1: the calls ran with SR05, SR0B's window and SR27 D[7:4] as found */
    uint16_t ax_4f00;               /* 4F00's AX (004F: done) */
    char     sig[5];                /* the info block's first four bytes ("VESA") */
    uint16_t version;
    uint16_t list_seg, list_off;    /* the mode list's real-mode pointer */
    int      listed;                /* modes in the list */
    int      info_failed;           /* 4F01 calls that didn't return 004F; the first one's mode and AX */
    uint16_t first_fail_mode, first_fail_ax;
    int      not_lfb;               /* attributes without supported + graphics + linear frame buffer */
    int      other_depth;           /* memory models and depths the layer doesn't take */
    int      usable;
    const char *why;                /* NULL, or what went wrong */
} sis_vbe_diag_t;
extern sis_vbe_diag_t sis_vbe_diag;
int  sis_find_mode(int w, int h, int bpp, sis_mode *out);
/* The BIOS's set (4F02 with the linear frame buffer), then the layer's registers again: SR05, the MMIO window, the
 * engine's registers and the logical width (SR27), the linear window checked against BAR0 (SR06 D7, SR20/21), the
 * 8 MB window if it was open, the Turbo Queue if sis_tq_wanted. 0 or -1. Every BIOS call the layer makes (4F00,
 * 4F01, 4F02, mode 3) runs with SR05's lock, SR0B's window and SR27 D[7:4] as found, the layer's put back after it.
 * An MMIO window that reads ffff after the set stops the engine (sis_dead, sis_dead_why says so). */
int  sis_set_mode(const sis_mode *m);
extern int sis_tq_wanted;           /* (1 by default: the queue on after each mode set) */
extern uint8_t sis_mode_sr21;       /* SR21 as the BIOS's last mode set left it */
void sis_text_mode(void);
/* A gamma ramp (entry i: the output for an 8-bit value i, all three guns) into the DAC's palette for direct colour,
 * laid out for a 15- or 16-bit mode (bpp); SR07 D2 cleared to turn the palette on, put back at sis_unmap */
void sis_gamma_ramp(int bpp, const uint8_t ramp[256]);
int  sis_vsync_wait(uint32_t timeout_us);           /* the next vertical retrace's start (3DA bit 3) */
/* The display start: CR0D, CR0C and SR27[3:0], in dwords (20 bits: the low 4 MB), from the next frame */
int  sis_set_start(uint32_t byte_off);
/* ... or by the fast page flip (SR2F D4 on, SR30/31/32 latched at the SR32 write; its units taken as dwords, a
 * guess SISFLIP shows); sis_fast_flip_off puts SR2F D4 back as found */
int  sis_set_start_fast(uint32_t byte_off);
void sis_fast_flip_off(void);
int  sis_set_pitch(int pitch_bytes);                /* CR13 and SR0A[7:4] in 8 bytes, SR27's logical width */
/* SR21 D7 (on: 8 MB, X.Org's value; off: SR21 as the mode set left it). 0, or -1 when 8 MB isn't mapped */
int  sis_window_8mb(int on);
/* With the 8 MB window on, one dword under the staging area and its twin 4 MB up: 1 distinct memory, 0 the upper
 * twin aliases the lower, -1 neither (the upper reads back something else). The two dwords are the layer's. */
int  sis_upper_check(void);
int  sis_open_upper(void);          /* the window on and checked: 1, or 0 (put back) */

/* recover.c: an engine found stuck (the P3, df75fa1: 8284 D31, "Enhanced Color Expansion Busy", set and staying
 * set across programs, its other busy bits clear). sis_engine_read reads 82AA, 8280, 8284 and TSTATUS as they are;
 * sis_engine_settled(polls) says whether it reads idle twice running within that many polls. sis_recover tries
 * SIS_RECOVER_STEPS steps, safest first (sis_recover_steps names them), each until the engine reads idle: the
 * step that brought it back (sis_dead cleared), 0 idle already, -1 none did; log (may be NULL) hears each.
 * sis_set_mode checks the engine straight after the BIOS's set: found stuck, it tries them (sis_auto_recover, 1 by
 * default) and sets sis_found_stuck (1 stuck still: sis_dead says so plainly; 2 stuck and brought back by
 * sis_recovered_by), with sis_stuck_state as read. */
typedef struct { uint16_t cmd; uint32_t src, dst, tstatus; int idle; } sis_engine_state;
#define SIS_RECOVER_STEPS 8
void sis_engine_read(sis_engine_state *s);
int  sis_engine_settled(uint32_t polls);
int  sis_recover(void (*log)(int n, const sis_engine_state *before, const sis_engine_state *after, int idle));
extern const char *const sis_recover_steps[SIS_RECOVER_STEPS + 1];
extern int sis_auto_recover, sis_found_stuck;
extern const char *sis_recovered_by;
extern sis_engine_state sis_stuck_state;

/* queue.c: the Turbo Queue, the idle waits and the command issue */
int  sis_tq(int on);                /* on: SR2C = SIS_TQ_OFF / 32 KB, SR3C's split, SR27 D7; after an idle wait */
extern int sis_tq_split;            /* SR3C D[1:0] the queue's 2D/3D split: 0 all 2D (X.Org's), 3 2D 4 KB and 3D
                                       28 KB (Utah-GLX's; sis_3d_begin sets it) */
/* SI6's Turbo Queue trials (SISTRI tqdiag; DGL_SIS6326_TQCFG): its base (SIS_TQ_OFF by default; a multiple of 32 KB
 * under 4 MB), SR3D D7 (-1 X.Org's rule: clear on the revisions it lists; 0 clear; 1 set) and SR34 D0, the data
 * sheet's "hardware command queue threshold low" (-1 as found: the P3's BIOS sets it; 0 clear; 1 set) */
extern uint32_t sis_tq_base;
extern int sis_tq_size_bit, sis_tq_threshold;
int  sis_idle(void);                /* 1: the engine is idle now (82AA D14 clear, 8284 D31 clear while an expansion
                                       of ours is out; with 3D on, TSTATUS D1 set) */
int  sis_busy_now(void);            /* (its opposite, read once: queue.c's rule) */
/* 8284 D31 ("Enhanced Color Expansion Busy") counts only while an expansion of ours is out: 3D drawing sets it with no
 * 2D command at all (the P3, 380ea39's GLBENCH), and only an expansion clears it. sis_ece_stray counts the reads that
 * found it set otherwise (ignored). */
extern int sis_ece_pending;
extern uint32_t sis_ece_stray;
/* (recover.c) 8284 D31 left set cleared by an 8-pixel expansion in the staging area, waited for: 1 done, 0 not set,
 * -1 the engine stopped; sis_ece_flushes counts them. Before 2D work that follows 3D drawing. */
int  sis_ece_flush(void);
extern uint32_t sis_ece_flushes;
int  sis_sync(uint32_t timeout_us); /* 0 when idle (at once before the layer has set a mode); -1 on time-out
                                       (sis_dead set) */
/* The 2D engine's general registers for one command, written in X.Org's order, the command word last (a 16-bit
 * write), then a dummy read. Widths in bytes and heights in rows, as counts: the issue writes them less one (unless
 * SIS_Q_WIDTH_FULL). Addresses as given: the primitives keep them under 4 MB (SIS8MB passes others). */
typedef struct {
    uint32_t src, dst;
    uint16_t spitch, dpitch, wbytes, h;
    uint32_t fg, bg;
    uint8_t  fgrop, bgrop;
    uint16_t cmd;
} sis_2d_regs;
int  sis_2d_issue(const sis_2d_regs *r);
extern uint32_t sis_2d_commands;            /* (commands issued) */
/* The §9 unknowns as switches, so a probe can try the other reading without a rebuild */
extern unsigned sis_2d_quirks;
#define SIS_Q_WIDTH_FULL  1u        /* the width register as the count (Utah-GLX's and Mesa's), not less one */
#define SIS_Q_XNEG_PIXEL  2u        /* X-decreasing copies from the last pixel's first byte, not its last byte */
#define SIS_Q_MONO_ROWS   4u        /* colour expansion one row a command (X.Org's CTSCE), not a band of rows */
#define SIS_Q_QUEUED      8u        /* no idle wait before each command (with the Turbo Queue on only) */
#define SIS_WAIT_US       500000u   /* each wait's bound */

/* engine2d.c: 2D drawing with the ViRGE layer's calls' meaning (s3/virge.h): a target in the low 4 MB (off and
 * pitch_bytes multiples of 8, the pitch under 4096; bpp 8, 15, 16 or 24 (packed): the engine takes the depth from
 * the mode, so the target's bytes a pixel are the mode's), a clip (inclusive-exclusive) trimming everything; colours
 * are pixel values of the target's format; mono rows stride bytes apart, the leftmost pixel in bit 7 of a row's first
 * byte. Images and mono bitmaps go through the staging area (written by the CPU a row at a time, sis_card's, then a
 * blit or an enhanced colour expansion). */
void sis_set_target(uint32_t off, int pitch_bytes, int bpp);
void sis_set_clip(int x0, int y0, int x1, int y1);
void sis_fill(int x, int y, int w, int h, uint32_t value);
void sis_copy(int sx, int sy, int dx, int dy, int w, int h);
void sis_copy_from(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h);
#define SIS_MONO_TRANSPARENT 1u
/* Mono rows in the staging area start on multiples of sis_mono_pad bytes (8 by default; a power of two from 4):
 * rows 4 bytes off a qword misdraw from their 28th byte on (the P3, 2026-12-11) */
extern int sis_mono_pad;
int  sis_mono_row_bytes(int w);
void sis_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, unsigned flags);
void sis_image(int x, int y, int w, int h, const void *px, int stride);

/* tri.c: the 3D engine by register writes (SI2; the research notes' §5, Utah-GLX's sis6326tri.c and
 * sis6326state.c). Vertices go into the chip's three slots as floats; the host sorts them by y (top, middle,
 * bottom: TPRIMSET's FROM fields) and says which way to scan (TDRAWDIR: right to left when the middle vertex lies on
 * or left of the top-bottom edge); the chip does the rest of the set-up. Each write is counted against the 3D
 * queue's room (TSTATUS D[27:16], 8 bytes an entry, one entry a write assumed) and every wait is bounded: one that
 * runs out stops the engine (sis_dead). State is kept here and sent before the next triangle when it changed. */
typedef struct {
    float x, y, z;                  /* window: pixels from the top left (y down), z 0..1 (Z16 by the chip) */
    float w;                        /* 1/w (Direct3D's RHW, at most 1: Utah-GLX clamps it), for perspective */
    uint32_t argb;                  /* the colour, A 31:24 */
    uint32_t fs;                    /* the fog factor 31:24 (255 none, by Direct3D's rule) and specular RGB 23:0 */
    float u, v;                     /* the texture coordinates, normalised (1 = the level 0's width, height) */
} sis_vertex;

enum { SIS_Z_NEVER, SIS_Z_LESS, SIS_Z_EQUAL, SIS_Z_LEQUAL, SIS_Z_GREATER, SIS_Z_NOTEQUAL, SIS_Z_GEQUAL, SIS_Z_ALWAYS };
/* (the alpha test takes the same eight codes) */
enum { SIS_BF_ZERO = 0, SIS_BF_ONE = 1, SIS_BF_SRC_COLOR = 2, SIS_BF_INV_SRC_COLOR = 3, SIS_BF_SRC_ALPHA = 4,
       SIS_BF_INV_SRC_ALPHA = 5, SIS_BF_DST_ALPHA = 6, SIS_BF_INV_DST_ALPHA = 7, SIS_BF_DST_COLOR = 8,
       SIS_BF_INV_DST_COLOR = 9, SIS_BF_SRC_ALPHA_SAT = 10, SIS_BF_BOTH_SRC_ALPHA = 11,
       SIS_BF_BOTH_INV_SRC_ALPHA = 12 };    /* the chip's codes: destination 0-7, source 0, 1, 4-12 */

typedef struct {
    uint32_t base;                  /* level 0's first texel, anywhere in the 8 MB (64-byte aligned) */
    int fmt;                        /* SIS_TEX_*: the chip's texel format byte (TTXFM) */
    int lw, lh;                     /* log2 of level 0's width and height, 0-9 (non-square allowed) */
    int levels;                     /* 1 without mipmaps; up to max(lw, lh) + 1 */
    int mag_linear;                 /* magnification: 0 NEAREST, 1 LINEAR */
    int min_filter;                 /* SIS_MIN_*: GL's six by GL's meaning (the layer sends the chip's code) */
    int wrap_u, wrap_v;             /* SIS_WRAP_* */
    int env;                        /* SIS_ENV_* */
    int persp;                      /* perspective correction (TenTXPP) */
    uint32_t border;                /* ARGB (TTXCTB): unused by the wraps the layer sets */
} sis_texture;
enum { SIS_TEX_RGB555 = 0x50, SIS_TEX_RGB565 = 0x51, SIS_TEX_ARGB1555 = 0x52, SIS_TEX_ARGB4444 = 0x53,
       SIS_TEX_ARGB8888 = 0x73, SIS_TEX_L8 = 0x33, SIS_TEX_AL44 = 0x38, SIS_TEX_AL88 = 0x3C };
/* GL's names: <the filter in a level>_MIP_<between levels>. The chip's codes 3 and 4 are the other way round
 * from GL's NEAREST_MIPMAP_LINEAR and LINEAR_MIPMAP_NEAREST (the P3, ced7a0c: code 4 blends two levels, code 3
 * never does), so the layer swaps them. Its level of detail: rho the larger of |du/dx| and |dv/dx| in level 0's
 * texels (x's step only), lambda log2 rho taken as the float's exponent plus its mantissa less one (piecewise
 * linear between powers of two); the nearest level rounds lambda, the blend's weight is lambda's fraction
 * (SISTRI's tex-mip frame replayed to 9 pixels of 56,204). */
enum { SIS_MIN_NEAREST, SIS_MIN_LINEAR, SIS_MIN_NEAREST_MIP_NEAREST, SIS_MIN_NEAREST_MIP_LINEAR,
       SIS_MIN_LINEAR_MIP_NEAREST, SIS_MIN_LINEAR_MIP_LINEAR };
enum { SIS_WRAP_REPEAT, SIS_WRAP_MIRROR, SIS_WRAP_CLAMP };
/* The environments (TTXBLCMD << 26 | TTXBLAMD << 24, Utah-GLX's): REPLACE Ct, At; MODULATE Ct·Cf, At·Af; DECAL
 * (1 - At)·Cf + At·Ct, Af */
enum { SIS_ENV_REPLACE, SIS_ENV_MODULATE, SIS_ENV_DECAL };
/* Any other of the data sheet's modes: TTXBLCMD (6 bits) and TTXBLAMD (2 bits), e.g. SIS_ENV_RAW(1, 0) the pixel's
 * colour and the texel's alpha (GL's REPLACE of a GL_ALPHA texture), SIS_ENV_RAW(4, 0) (1 - L) Cpix + L Cr for L8
 * and AL88 texels (GL's BLEND of luminance; Cr is sis_3d_tex_colour's) */
#define SIS_ENV_RAW(cmd, amd) (0x100 | (cmd) << 2 | (amd))

/* 3D on: SR39 D2, the queue's split for 3D (the Turbo Queue off and on again around it). 0, or -1 (no mode). */
int  sis_3d_begin(void);
void sis_3d_end(void);              /* both engines idled, SR39 D2 as found, the split back to 2D's */
/* The colour buffer: off and pitch_bytes (14 bits) anywhere in the 8 MB; bpp 16 (565), 15 (555) or 8 (the data
 * sheet's "index or RGB 8bpp", format 00: no sub-codes given); the clip (inclusive, Utah-GLX's) to w x h */
void sis_3d_target(uint32_t off, int pitch_bytes, int bpp, int w, int h);
void sis_3d_zbuf(uint32_t off, int pitch_bytes);           /* Z16 there */
void sis_3d_clip(int x0, int y0, int x1, int y1);         /* inclusive-exclusive, after sis_3d_target (which sets the
                                                              whole target); an empty one draws a pixel: skip instead */
/* The raster operation on the colour written (TROP, GL's logic ops: the ROP2 codes, P the fragment, D the buffer):
 * SIS_ROP_COPY by default, SIS_ROP_NOP keeps the colour (GL's colour mask all off: depth still written) */
#define SIS_ROP_COPY 0xC
#define SIS_ROP_NOP  0xA
void sis_3d_rop(int rop);
void sis_3d_tex_colour(uint32_t rgb);                      /* TTXCR, luminance texels' colour (white by default) */
/* A rectangle [x0, x1) x [y0, y1) of the target cleared by the 3D engine: colour (argb) if colour, depth z if depth;
 * the caller's state as it was after. 0, or -1 the engine stopped. (The 2D engine's fills of the depth buffer
 * between frames of 3D drawing stuck 8284 D31 on the P3: clears while 3D is on go this way.) */
int  sis_3d_clear(int x0, int y0, int x1, int y1, int colour, uint32_t argb, int depth, float z);
void sis_3d_depth(int test, int func, int write);          /* SIS_Z_* */
void sis_3d_blend(int on, int src, int dst);               /* SIS_BF_* */
void sis_3d_alpha_test(int on, int func, int ref);         /* the fragment's alpha against ref, SIS_Z_*'s codes */
void sis_3d_fog(int on, uint32_t rgb);                     /* by the vertices' fog factors (TFOGMD 1) */
void sis_3d_specular(int on);                              /* the vertices' FS RGB added */
void sis_3d_dither(int on);
void sis_3d_flat(int on);                                  /* flat: vertex c's colour (the third given) */
void sis_3d_texture(const sis_texture *t);                 /* NULL: off */
void sis_3d_tex_written(void);                             /* texels changed: the cache cleared at the next send */
void sis_3d_extra_enables(uint32_t bits);                  /* (probes: enables ORed in, e.g. SIS_EN_PRSET) */
/* One triangle, any order and winding: 0 sent, 1 skipped (no area), -1 the engine stopped */
int  sis_tri(const sis_vertex *a, const sis_vertex *b, const sis_vertex *c);
int  sis_3d_sync(uint32_t timeout_us);     /* both engines idle and their queues empty: 0, or -1 (sis_dead) */
uint32_t sis_3d_status(void);              /* TSTATUS as read now */
/* The conventions as numbers. sis_3d_xy_bias is added to x and y: -0.5 by default, since the chip samples pixels at
 * whole coordinates (the P3's SISTRI0: OpenGL's centres at halves then match exactly). sis_3d_uv_bias is texels
 * added to u and v (0). sis_3d_zmul multiplies z before it is sent (1).
 * Depth: the chip writes Z16 = z x 32768: 15 bits, 0..7FFFh; z = 1 and above wrap (1.0 wrote 0000, 2.5 4000:
 * SISTRI0's zrange), so the layer holds z in [0, SIS_3D_Z_MAX], and a cleared Z buffer's far value is
 * SIS_3D_Z_FAR (sis_3d_z_value(1.0)). */
#define SIS_3D_DEPTH_BITS 15
#define SIS_3D_Z_MAX      (32767.0f / 32768.0f)
#define SIS_3D_Z_FAR      0x7FFFu
static inline uint16_t sis_3d_z_value(double z) { return (uint16_t)(z <= 0 ? 0 : z >= 1 ? 0x7FFF : (int)(z * 32768.0)); }
extern float sis_3d_xy_bias, sis_3d_uv_bias, sis_3d_zmul;
/* 1 (the default): the chip's missing sub-pixel step at each span's start (tri.c) centred: each attribute moved
 * half its x gradient, which halves the worst error (a texel at 0.6 texels a pixel: 28% of the pixels on the next
 * texel left as sent, 13% centred); 0: sent as given */
extern int sis_3d_span_fix;
/* A texture-only offset in pixels (0, 0): u and v moved by their gradients times it, as if the chip sampled the
 * texture that far from where it samples the colour (SISTRI's texdiag measures it) */
extern float sis_3d_tex_dx, sis_3d_tex_dy;
/* 1: the blend codes as given; 0 (the default): a destination without alpha (565, 555, 8 bits), which the chip
 * reads as alpha 0, gets OpenGL's alpha 1 (DST_ALPHA sent as ONE, ONE_MINUS_DST_ALPHA and SRC_ALPHA_SATURATE as
 * ZERO) */
extern int sis_3d_blend_raw;
/* What the last sis_tri sent (for the host tests and the probes' logs) */
extern uint32_t sis_3d_last_primset;
extern uint32_t sis_3d_triangles, sis_3d_queue_waits;
/* The 3D queue. The P3 (d8c5618's qdiag, docs/sis.md "The queue"): with the Turbo Queue on, every discipline
 * that let more than about 64 units into it lost whole triangles, textured or not (X.Org found the same of the
 * 6326's 2D queue). So sis_3d_begin turns the Turbo Queue off while 3D is on (sis_3d_tq 0, the default; 1 keeps
 * it) and the layer polls the engine's own FIFO (32 units): right every time, and the fastest right way (40 ms a
 * mipdiag screen against sync's 49). sis_3d_end puts the Turbo Queue back as it found it, for 2D.
 * sis_3d_queue_mode:
 *   SIS_QM_POLL (the default): what TSTATUS says, less a reserve keeping no more than sis_3d_queue_limit units in
 *     flight (0, the default: the FIFO's whole room).
 *   SIS_QM_DRAIN: from idle, writes until sis_3d_queue_limit units (or TSTATUS's room) are spent, then waits for
 *     idle; with the Turbo Queue on, right at a limit of 64.
 *   SIS_QM_SYNC: the engine idle after every triangle; right either way.
 * TSTATUS D[27:16] is the room in 8-byte units (32 without the Turbo Queue, 3776 with it and the split at 3); the
 * layer counts one unit a register write. sis_3d_queue_low: the least room read (for the probes);
 * sis_3d_queue_idle: the room read at sis_3d_begin (set it again after the queue changes).
 * sis_3d_idle_before_state: 1 waits for idle before the state registers are sent (0). sis_3d_tex_cache: the
 * texture cache, 2 large (TenCACHE and TenLCH, Utah-GLX's; the default), 1 small, 0 off. */
enum { SIS_QM_POLL, SIS_QM_DRAIN, SIS_QM_SYNC };
extern int sis_3d_queue_mode, sis_3d_idle_before_state, sis_3d_tex_cache, sis_3d_tq;
extern int sis_3d_tq_split;             /* the split sis_3d_begin sets (3: Utah-GLX's) */
extern uint32_t sis_3d_queue_limit, sis_3d_queue_low, sis_3d_queue_idle;

/* tex.c: textures in video memory as Utah-GLX laid them out: each level linear, rows at their pitch (the row's
 * bytes, at least 4), levels one after another at 32-byte alignment; the pitch control (TTXnPCTL) as log2 of the
 * row's dwords in bits 10:7 (Utah-GLX's "trial and error" formulas, which all fit that) */
int      sis_tex_texel_bytes(int fmt);
int      sis_tex_level_w(const sis_texture *t, int level);
int      sis_tex_level_h(const sis_texture *t, int level);
int      sis_tex_pitch(const sis_texture *t, int level);   /* bytes */
uint32_t sis_tex_pitch_code(int pitch_bytes);
uint32_t sis_tex_level_offset(const sis_texture *t, int level);   /* from base */
uint32_t sis_tex_bytes(const sis_texture *t);
/* A level's texels (rows of its width, packed, little-endian texels) into video memory by the CPU (through the
 * 8 MB window above 4 MB); then sis_3d_tex_written. 0, or -1 (not mapped there). */
int      sis_tex_load(const sis_texture *t, int level, const void *texels);

/* cursor.c: the hardware cursor, 64 x 64, the ViRGE layer's meaning: AND and XOR masks, rows of 8 bytes, the
 * leftmost pixel in bit 7 (AND 0: colour 0 for XOR 0, colour 1 for XOR 1; AND 1: the screen, inverted for XOR 1).
 * The image at off, 1 KB, in the low 4 MB: the chip takes SR38[7:4] as address bits 21:18 and SR1E[7:4] as a
 * pattern, the pattern's KB in the last 16 KB of that 256 KB (X.Org's and XFree86 3.3.6's places agree on it): off
 * must have bits 17:14 set (SIS_CURSOR_OFF does). Colours 0xRRGGBB at any depth (6 bits a gun). */
int  sis_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512]);
void sis_cursor_colours(uint32_t c0, uint32_t c1);
void sis_cursor_show(int on);
void sis_cursor_move(int x, int y);         /* the image's top left; up to 63 pixels off the top or the left */

#endif
