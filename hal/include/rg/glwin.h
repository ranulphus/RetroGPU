/* glwin.h - a GLOS window the program presents itself, on any device (the windowed-GL plan, "the app presents its own
 * frames", 2026-12-12, W0-W1; GLOS's docs/v1/glwin-api.md, API 2.28): hal/src/rg/glwin.c.
 *
 * GLOS lends the program blocks of the card's memory (front, back, depth, the texture heap) and its engine
 * (DRAW_GPU, the GPU lock); the device draws into the blocks as it does full screen, and each swap copies the finished
 * frame into the desktop's screen with the device's 2D engine, through the window's visible rectangles
 * (DRAW_PRESENT_BEGIN), then tells GLOS which block holds it (DRAW_PRESENT_END). GLOS never drives the card's engine.
 *
 * - Pre-flight (the device's window_ok, before a size is known): VERSION lists DRAW 12 and 13 and sets
 *   GLOS_MACHINE_GPUWIN (never the minor version: GLOS 2.28's definitions came before its calls); CORE_INIT;
 *   DRAW_GPU asking for the present path (gpuwin 1 in the request) answers gpuwin 1; the screen is 565 or x888; the
 *   device takes the chip DRAW_GPU describes (a device's refusal of the chip, the Matrox's of a Radeon, is that
 *   device's alone: another device asking starts the pre-flight again, W2). DRAW_GPU's `engine` (W1b, GLOS's next
 *   minor; asked at its size, an older GLOS leaves it 0): GLOS_GPU_ENGINE_OWNED when GLOS leaves the engine the
 *   program's between its safe points (its desktop drawn by the CPU meanwhile), so the device may run its rings and
 *   set-up engines in the window as full screen, drained before each BEGIN (the Matrox: the WARP and its DMA ring; the
 *   Radeon: its CP ring, W2); else the W1 window, set up by the CPU.
 *   The answer is kept for the open, so a "no" is known before DOS-GL picks the window's device (rg_window_device):
 *   the software window then (the memory device's), or the Matrox's compositor window. A "no" after DRAW_GPU said yes
 *   (or at the open) gives the card back (DRAW_GPU_UNLOCK with GLOS_GPU_RELEASE).
 * - Open: WIN_CREATE at the context's size; the blocks in the screen's own format (565 at 16 bits, x888 at 32); the GPU
 *   lock for any device (rg_gpu_attach, the device's resync); the device's attached setup (rg_glwin_dev); a check that
 *   its present_copy takes this screen (an empty rectangle: its format and alignment rules alone); the first present
 *   (the cleared frame, so GLOS has a front block for exposes).
 * - Present (the device's swap, before it exchanges its buffers): RG_GPU_ENTER (`lost` moved: the device's resync,
 *   then GL's on_lost) and the device's drain, so nothing is in flight at BEGIN; BEGIN with the generation whose
 *   rectangles the program holds; the copies and the device's fence; END with the block just presented. No GLOS call,
 *   wait hook or log line between BEGIN and END: what went wrong is said after END. END comes whatever BEGIN said:
 *   after OBSCURED, GLOS_E_REFUSED (BEGIN never waits: GLOS on the screen, another present open; tried again next
 *   frame, counted only), GLOS_E_ROOM (256 rectangles at most, the buffer's room from the start; grown once and BEGIN
 *   asked again, a safety net) or another refused BEGIN (GLOS_E_NO_GPU after a desktop depth change: rendering goes
 *   on) it is outside a present, naming the front block, and GLOS fills the window from it: every card's fallback.
 *   The device's swap ends with RG_GPU_QUIET (as mga.c's), so the engine may go to GLOS's desktop between frames.
 *   PRESENT_AGAIN needs nothing: every present copies the whole frame. (BEGIN and END never move the lock's `held` or
 *   `lost`, GLOS's rule; if they did, that frame's copies are skipped.)
 * - Close: the engine idle, the blocks freed, the window closed, the lock given back.
 *
 * Cold (RG_COLD, its strings RG_COLD_STR, its state allocated or in sections of its own): adding it moved no code or
 * data of the drawing paths. */
#ifndef RG_GLWIN_H
#define RG_GLWIN_H
#include "rg/glos.h"

/* A string literal in the cold data (DJGPP puts literals in .text, among the drawing paths' code). */
#if defined(__GNUC__) && defined(MGA_DJGPP)
#  define RG_COLD_STR(s) (__extension__({ static const char rg_cold_str_[] MGA_COLD_DATA = s; rg_cold_str_; }))
#else
#  define RG_COLD_STR(s) (s)
#endif

/* GLOS or the device said no to the present path (VERSION without GPUWIN or DRAW 12/13; DRAW_GPU's GLOS_E_NO_GPU or
 * another error, or gpuwin 0; a desktop format or a chip the device doesn't draw; no VRAM for the blocks; the device's
 * present_copy refusing this screen): nothing of it left open but the app, and the reason in rg_glwin_why. */
#define RG_GLWIN_SOFT 2

/* What DRAW_GPU described, in the HAL's terms (the addresses as near pointers). */
typedef struct {
    unsigned vendor, device, revision;
    uint32_t vram, fb_phys, regs_phys, regs2_phys, option, subsys;
    volatile uint8_t *regs;             /* the registers (mapped while the program holds the lock) */
    volatile uint8_t *regs2;            /* a second range (the family's other BAR), or NULL */
    uint32_t regs_bytes, regs2_bytes;
    volatile uint8_t *base;             /* the program's blocks, each at its offset in the card's memory from here */
    int owned;                          /* (W1b) DRAW_GPU's engine OWNED: the engine the program's between its safe
                                           points (its rings and set-up engines may run in the window) */
    rg_screen scr;                      /* (W2) the screen as DRAW_GPU describes it (base NULL), for a device whose 2D
                                           copy has rules for it (the Radeon's pitch): refused at the pre-flight, the
                                           software window is DOS-GL's choice, not a failed open */
} rg_glwin_gpu;

/* The buffers a device wants at a size and depth. */
typedef struct {
    int pitch_px;                       /* the colour and depth buffers' rows, in pixels (the engine's rule) */
    int depth_bytes;                    /* bytes a depth pixel (0: no depth buffer) */
    uint32_t heap_least, heap_most;     /* the texture heap's block: at least, at most */
    /* (W5) 0, or the colour and depth blocks wholly below this offset (the SiS 6326: its display, its 2D engine and its
     * 3D engine's colour and Z writes wrap at 4 MB, its layer's area from 3E0000h): asked for with
     * GLOS_VRAM_OP_SCREEN (API 2.44: where the card's 2D engine and display reach), with op 0 where GLOS refuses op 2
     * as an argument (before 2.44); a block past it given back and the window refused (RG_GLWIN_SOFT, the reason
     * said). The texture heap anywhere (op 0). */
    uint32_t screen_end;
} rg_glwin_layout;

/* What rg_glwin_open placed, for the device's attached setup. */
typedef struct {
    int width, height, bpp, pitch_px;
    uint32_t front_off, back_off, z_off;        /* back_off = front_off single-buffered; z_off 0: no depth buffer */
    uint32_t heap_off, heap_end;
    uint32_t vram;
    int owned;                          /* (W1b) the engine the program's (rg_glwin_gpu's owned) */
} rg_glwin_blocks;

/* A device's side of the present path (the Matrox's: mga_glwin.c). */
typedef struct rg_glwin_dev {
    const rg_device *dev;               /* its table: name; win (resync, present_copy, present_fence); surface
                                           (RG_SURF_FRONT, after the attach); sync (the drain before BEGIN); close
                                           (undoes the attached setup, and calls rg_glwin_close) */
    /* DRAW_GPU's answer taken as the device's chip (its state, its register and memory pointers), the screen being
     * bpp bits a pixel: 0, or -1 with rg_set_error (not this device's chip, or that depth not drawn on it). It may
     * touch no register (the lock isn't the program's yet). */
    int  (*chip)(const rg_glwin_gpu *g, int bpp);
    /* The buffers it wants for o at bpp bits: 0, or -1 with rg_set_error. */
    int  (*layout)(const rg_open *o, int bpp, rg_glwin_layout *l);
    /* The blocks placed and the lock attached (rg_lock.on set): its engine up on them, everything cleared and the
     * engine idle, drawing into the hidden buffer; out filled as its full-screen open fills it (the window's fields
     * are glwin's). 0, or -1 with rg_set_error. */
    int  (*attach)(const rg_glwin_blocks *b, const rg_open *o, rg_opened *out);
    /* (W1b) The lock's resync with the engine the program's (owned), when the device's rings and set-up engines run:
     * GLOS may have reset the engine to settle it (rg/settle.h), so they are forgotten as a reset forgets them. NULL:
     * win's resync. */
    void (*resync_owned)(void);
} rg_glwin_dev;

/* The pre-flight (above): 0, the present path there (*bpp: the screen's bits a pixel); RG_GLWIN_SOFT; 1, GLOS won't
 * have the program as an app. Asked again, the same answer, until a window that presents closes. */
int  rg_glwin_preflight(const rg_glwin_dev *d, int *bpp);
/* 0 in a window that presents; 1 when GLOS won't have the program as an app (the screen, as on DOS); RG_GLWIN_SOFT;
 * -1 with rg_set_error (no window of that size). */
int  rg_glwin_open(const rg_glwin_dev *d, const rg_open *o, rg_opened *out);
int  rg_glwin_on(void);                 /* a window that presents is open */
/* One swap's present (above): 1 when the frame is the window's front now (presented; or a BEGIN error that leaves
 * GLOS's fill as the window's picture: GLOS_E_ROOM, GLOS_E_NO_GPU), so the device exchanges its buffers; 0 when it
 * wasn't presented for the turn (GLOS_E_REFUSED, OBSCURED, the lock lost, a copy refused): the device keeps drawing
 * into the same back block, and END named the last frame presented, which GLOS composes the window from meanwhile. */
int  rg_glwin_present(const rg_surface *finished);
/* The engine idle (while the program holds it), the blocks freed, the window closed; unlock: the GPU lock given back
 * and rg_lock.on cleared too (for a device whose own close doesn't). Safe when nothing is open. */
void rg_glwin_close(int unlock);
const char *rg_glwin_why(void);         /* why the last pre-flight or open said RG_GLWIN_SOFT */
void rg_glwin_refused(const char *instead);     /* "DGL-WARN GLWIN no present path (why): instead" */

/* Counts since the open (the host test's, and the DGL-GLWIN lines at close). The times (sys_time_us, microseconds,
 * summed over `timed` swaps' presents whatever BEGIN said): the drain before BEGIN, BEGIN, the copies' queueing, the
 * fence after them, END; the longest present; all of them (a device's rg_stats present_us: DGL_STATS's present_ms). */
typedef struct {
    unsigned long presents, obscured, refused, again, same, room_grown, room_end, no_gpu, lock_moved, copy_errors,
                  fence_errors, begin_errors, end_errors, drain_errors, rects;
    unsigned long timed, us_drain, us_begin, us_copy, us_fence, us_end, us_max, us_total;
} rg_glwin_stats;
void rg_glwin_get_stats(rg_glwin_stats *s);

/* (W5) Helpers for the devices' window tables (radeon_glwin.c, pm2_glwin.c, the SiS one's), cold as the rest.
 *
 * rg_glwin_pci_find: the card a window device may claim, looked for in GLOS's own list of PCI functions (SYS STAT's
 * GLOS_STAT_PCI: any program may ask it, an app or not, and no port is touched; an app reaches no configuration port:
 * GLOS's kernel/app/dev.c answers FFh), so that no other card's desktop is ever claimed by that device's DRAW_GPU.
 * The records are read one after another, each its own size first, as far as the fields this knows (API 2.33's
 * rule), GLOS_E_ROOM's whole records too (room for 64 functions). The first display controller (class 03h) whose
 * record match() takes (1) is copied into *out: 0. 1: the list has none. -1: no list - no GLOS here (rg_glos_caps() 0:
 * nothing asked, *err left as it was) or GLOS refused it (*err its error); the device may then look by the ports
 * (radeon_find), which reach the card only from a program GLOS hasn't made an app yet.
 *
 * rg_glwin_read: rg_device.read's body for a window's colour buffer s (565 at 16 bits, x888 at 32), s->off counted
 * from base (the CPU's view of the card's memory, GLOS's): w x h pixels from (x, y) as RGBA8 (bits replicated, alpha
 * 255), rows top down stride bytes apart, black outside s; yield (may be NULL) every 16 rows. The caller syncs (and
 * takes the lock) first. */
typedef struct {
    unsigned bus, dev, fn, vendor, device, class_code, subclass;
} rg_glwin_pci;
int  rg_glwin_pci_find(int (*match)(const rg_glwin_pci *p), rg_glwin_pci *out, int *err);
void rg_glwin_read(const volatile uint8_t *base, const rg_surface *s, int x, int y, int w, int h, uint8_t *rgba,
                   int stride, void (*yield)(void));

#endif
