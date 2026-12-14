/* savage.h - RetroGPU's S3 Savage4 register layer (docs/savage.md, the Savage4 plan S4-0..S4-8): finding and mapping
 * the chip, modes through its BIOS and X's settings after them, the display start, the engine reset, and the Burst
 * Command Interface (BCI) every command goes through: its window, the command overflow buffer (COB) in VRAM, the
 * status the chip writes into VRAM (shadow status: X's man page warns that reading the status register can lock the
 * bus), and event tags as fences. Port-neutral: only mga/sys.h's platform calls. */
#ifndef SAVAGE_SAVAGE_H
#define SAVAGE_SAVAGE_H
#include <stdint.h>

typedef struct {
    int      bus, dev;
    uint16_t device_id;
    uint8_t  revision;
    uint32_t mmio_phys, fb_phys;    /* BAR0 (the registers, 512 KB), BAR1 (the frame buffer) */
    uint32_t vram_bytes;            /* from CR36/CR68 (32 MB on bench E's card) */
    volatile uint8_t *mmio;
    volatile uint8_t *fb;           /* vram_bytes of BAR1 (not the tiled windows after them) */
} savage_chip;

extern savage_chip savage;
/* 1 once the engine stayed busy through savage_engine_reset or a wait ran out on a stuck queue: from then on the layer
 * neither writes the BCI nor waits on it (a write into a full queue holds the PCI bus) */
extern int savage_dead;

/* Where the layer's own things go at the top of VRAM (X savage_driver.c:1905-1947, 3200-3205): the COB, 128 KB
 * aligned to 128 KB, at the very end ("must END at a 4MB boundary"); the cursor's 4 KB under it; the shadow status (the
 * chip's bus-master writes) in that 4 KB's last 32 bytes. Everything from SAVAGE_CURSOR_OFF up is the layer's: the
 * device's heap ends there (rg/savage.c), and GLOS lends none of it (rg_vram_reserved, rg/vramres.h). */
#define SAVAGE_COB_BYTES        0x20000u
#define SAVAGE_COB_OFF(vram)    (((vram) - 0x20000u) & ~0x1FFFFu)
#define SAVAGE_CURSOR_OFF(vram) (SAVAGE_COB_OFF(vram) - 4096u)
#define SAVAGE_SHADOW_BELOW     32u     /* (the shadow status: the cursor's 4 KB's last 32 bytes) */
/* Video memory by CR36 bits 7:5, index {2, 4, 8, 12, 16, 32, 64, 32} MB, but index 1 is 8 MB when CR68 bits 7:6 are
 * 01 ("the BIOS says 4MB when it really means 8MB") (X savage_driver.c:1819-1852): chip.c's, and GLOS's kernel's
 * (rg_vram_measure); both registers read with the S3 keys open */
#define SAVAGE_VRAM_MB           { 2, 4, 8, 12, 16, 32, 64, 32 }
#define SAVAGE_VRAM_8MB_QUIRK(k, cr68) ((k) == 1 && ((cr68) & 0xC0) == 0x40)

/* chip.c */
int  savage_find(void);             /* 0: a Savage4 on PCI (buses 0-7); savage's PCI fields filled */
int  savage_map(void);              /* 0: the registers and the frame buffer mapped, the extended registers unlocked */
void savage_unmap(void);            /* the BCI stopped, the window and keys as found */
uint16_t savage_pci_command(void);       /* (the PCI command register: bus mastering) */
void     savage_pci_set_command(uint16_t v);
uint8_t savage_cr_read(uint8_t index);
void    savage_cr_write(uint8_t index, uint8_t value);
uint8_t savage_sr_read(uint8_t index);
void    savage_sr_write(uint8_t index, uint8_t value);
static inline uint32_t savage_rd(uint32_t off) { return *(volatile uint32_t *)(savage.mmio + off); }
static inline void savage_wr(uint32_t off, uint32_t v) { *(volatile uint32_t *)(savage.mmio + off) = v; }

typedef struct {
    uint16_t mode, width, height, bpp, pitch_bytes;
} savage_mode;
int  savage_list_modes(savage_mode *out, int max);
int  savage_find_mode(int w, int h, int bpp, savage_mode *out);    /* bpp 8, 16 or 32 */
/* The BIOS's mode set, then X's settings after it (savage_driver.c's SavageModeInit with VBE): the linear window,
 * the register window, the engine on, the FIFO fetch delay, block write as the memory allows; 0 or -1 */
int  savage_set_mode(const savage_mode *m);
void savage_text_mode(void);        /* the BCI stopped, then mode 3 by the BIOS */
int  savage_vsync_wait(uint32_t timeout_us);           /* the next vertical retrace's start (3DA bit 3) */
/* The display start by the CRTC: CR0D, CR0C and CR69's low bits, in 4-byte units (the ViRGE's; CR69 bit 7 clear) */
int  savage_set_start(uint32_t byte_off);
/* ... or by the primary stream: CR69 bit 7 set, MM81C0/81C4 and the stride (X's way, linear); S4-1 measures which the
 * CRTC follows */
int  savage_set_start_ps(uint32_t byte_off, int pitch_bytes);
/* X's SavageGEReset: CR66 bit 1 pulsed (10 ms each way), up to nine times, until the queue is empty and the engine
 * idle; the timeout registers kept; 0, or -1 (savage_dead) */
int  savage_engine_reset(void);

/* engine2d.c: 2D drawing through the BCI, with the ViRGE layer's meaning (virge/virge.h): a target in VRAM (off and
 * pitch_bytes multiples of 8, bpp 8/16/32), a clip (inclusive-exclusive) trimming everything; colours are pixel
 * values of the target's format; mono rows stride bytes apart, the leftmost pixel in bit 7 of a row's first byte */
int  savage_sync(uint32_t timeout_us);
int  savage_idle(void);
void savage_set_target(uint32_t off, int pitch_bytes, int bpp);
void savage_set_target_tiled(uint32_t off, int pitch_bytes, int bpp, int tiled);   /* (the 3D engine's buffers:
                                            the chip's tiles, pitch_bytes a row of whole tiles' pixels) */
void savage_set_clip(int x0, int y0, int x1, int y1);
void savage_set_planemask(uint32_t mask);   /* (the bits 2D writes; savage_set_target: all) */
void savage_fill(int x, int y, int w, int h, uint32_t value);
void savage_copy(int sx, int sy, int dx, int dy, int w, int h);
void savage_copy_from(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h);
void savage_copy_from_tiled(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h);
#define SAVAGE_MONO_TRANSPARENT 1u
void savage_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg,
                 unsigned flags);
void savage_image(int x, int y, int w, int h, const void *px, int stride);

/* tri.c: the 3D engine. savage_3d holds the 28 state registers 0x1E-0x39 as words (regs_savage.h's SAVAGE_R_*); a
 * caller changes them and the next primitive (or savage_3d_emit) sends those that changed. */
typedef struct { uint32_t r[28]; } savage_ctx3d;
extern savage_ctx3d savage_3d;
#define SAVAGE_3D(reg) (savage_3d.r[(reg) - 0x1E])
void savage_3d_init(uint32_t color_off, int width, int height, int bpp, uint32_t z_off, int zbits);
void savage_3d_emit(void);
void savage_3d_forget(void);                /* (every register sent at the next emit) */
void savage_3d_tex_written(void);           /* (texels written: TexAddr sent again, the texture cache flushed) */
void savage_3d_wait_engines(void);          /* (2D and 3D finished before what follows) */
typedef struct {
    float x, y, z, rhw;                     /* window coordinates (whole-pixel centres), z 0..1, 1/w */
    uint32_t argb, spec;                    /* the colour; the specular, its top byte the fog factor */
    float u0, v0, u1, v1;                   /* the two units' coordinates, normalised */
} savage_vertex;
void savage_3d_skip(uint32_t skip);         /* what a vertex leaves out: SAVAGE_SKIP_* */
void savage_prim(int type, const savage_vertex *v, int n);     /* SAVAGE_PRIM_LIST, _STRIP, _FAN */
void savage_tri(const savage_vertex *a, const savage_vertex *b, const savage_vertex *c);

/* tex.c: textures in VRAM in the chip's tiled layout (Mesa's savagetex.c), written by the CPU */
enum { SAVAGE_TEX_8, SAVAGE_TEX_16, SAVAGE_TEX_32, SAVAGE_TEX_DXT1, SAVAGE_TEX_DXTN };
uint32_t savage_tex_bytes(int kind, unsigned w, unsigned h, int levels);
uint32_t savage_tex_level_offset(int kind, unsigned w, unsigned h, int level);
void savage_tex_upload(volatile uint8_t *base, int kind, unsigned w0, unsigned h0, int level, const void *texels);

/* cursor.c: the hardware cursor, 64 x 64, its 1 KB image at off (a multiple of 1 KB); colours 0xRRGGBB at 16/32 bits */
int  savage_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512]);
void savage_cursor_colours(uint32_t c0, uint32_t c1);
void savage_cursor_show(int on);
void savage_cursor_move(int x, int y);
uint32_t savage_cursor_off(void);           /* the layer's place for it: the 4 KB under the COB */

/* bci.c */
/* The BCI on: the COB at the top of VRAM (128 KB; cob = 0: none, X's DisableCOB), the shadow status 32 bytes below
 * the cursor's 4 KB under it, written by the chip; the GBD for a target (see savage_bci_gbd). 0, or -1. */
int  savage_bci_init(int cob);
void savage_bci_stop(void);
int  savage_bci_running(void);
/* n dwords (at most 2560, X's largest command) into the BCI window, room waited for (bounded): 0, or -1 */
int  savage_bci_out(const uint32_t *d, int n);
/* An event tag after the 2D and 3D engines are idle: its number (never 0: the BIOS clears the tag at mode sets) */
uint16_t savage_bci_event(void);
int  savage_bci_event_wait(uint16_t tag, uint32_t timeout_us);         /* 0 when the chip has passed it */
/* Command DMA (S4-7): commands collected in DOS memory and fetched by the chip (bus mastering), kicked when half the
 * buffer fills and before every event and idle wait. on 1 / 0; 0, or -1 (no COB, or no DOS memory: the window stays) */
int  savage_bci_dma(int on);
int  savage_bci_dma_on(void);
void savage_bci_dma_kick(uint32_t entries);                              /* (0: the default, 256) */
int  savage_bci_idle_wait(uint32_t timeout_us);                         /* an event, waited for */
uint32_t savage_shadow_word(int k);         /* the shadow status's word k (0 the queue count, 1 the event tag) */
uint32_t savage_bci_vram_top(void);         /* the first byte of VRAM the layer keeps (cursor, shadow, COB) */
/* The global bitmap descriptor (the default target): a surface at off, stride_px pixels a row, bpp 8/16/32,
 * tile SAVAGE_BD_TILE_*; set through the BCI (X's SavageSetGBD order: after the mode set) */
int  savage_bci_gbd(uint32_t off, int stride_px, int bpp, uint32_t tile);
extern void (*savage_trace)(const char *stage, uint32_t a, uint32_t b);       /* (a test's log of the set-up's steps) */

#endif
