/* device.h - RetroGPU's device level (gl/docs/backend-interface.md, B0 v2;
 * gl/docs/b1.md): one table of functions a graphics device gives, for GL
 * today and for Glide and GLOS's desktop later. A device is the card (or the
 * CPU, for the software one) as GL's layer sees it: found, its modes, its
 * buffers opened and shown, its memory, its engine's order, read back, torn
 * down. What is drawn, and how, is the drawing back end's (GL's: gl/src/
 * backend), which knows its own device's private side.
 *
 * Devices: "mga" (the Matrox HAL behind the table: hal/src/rg/mga.c),
 * "s3" (the S3 ViRGE/DX and Trio3D: hal/src/rg/s3.c, docs/s3.md V3), "3dlabs" (the 3Dlabs Permedia 2:
 * hal/src/rg/3dlabs.c, docs/3dlabs.md PM3), "savage" (the S3 Savage4: hal/src/rg/savage.c),
 * "sis" (the SiS 6326: hal/src/rg/sis.c, docs/sis.md SI3), "nvidia"
 * (the TNT to the NV4x: hal/src/rg/nvidia.c, docs/nvidia.md T3), "rage" (the ATI
 * Rage 128: hal/src/rg/rage.c, docs/rage.md R3), "vbe" (any VBE card's
 * linear window, drawn by the CPU: hal/src/rg/vbe_soft.c) and "mem" (buffers
 * in system memory, shown nowhere: the software renderer's tests,
 * hal/src/rg/mem.c). rg_choose picks one by DGL_DEVICE (the old names too:
 * virge, sis6326, pm2, tnt2, r128; docs/families.md), or the first whose probe
 * succeeds, in that order, of those not chosen only by name. */
#ifndef RG_DEVICE_H
#define RG_DEVICE_H
#include <stdarg.h>
#include <stddef.h>
#include "mga/types.h"

/* A full-screen mode as a device offers it (DOS-GL's DGLMode, field for field). */
typedef struct {
    int width, height;              /* what is drawn */
    int color_bits;
    int max_depth_bits;             /* 16, or 0 when no depth buffer fits */
    int can_double_buffer;
    int bios_mode;                  /* the mode the monitor shows */
    int pitch_px;
    int scaled, zoomed;             /* drawn smaller and scaled at each swap; doubled by the chip */
    int display_width, display_height;
} rg_mode;

/* What a program asks for. */
typedef struct {
    int width, height;
    int color_bits, depth_bits, stencil_bits;
    int double_buffer, vsync;
    int scale_filter;               /* scaled modes: 0 nearest, 1 bilinear */
    int present_lag;                /* scaled modes without vsync: don't wait for the upscale at the swap; flip once
                                       the card has done it (flip_poll), the screen that much behind (DGL_PRESENT_LAG) */
    uint32_t heap_kb;               /* the memory left after the buffers capped (DGL_TEXHEAP_KB), 0 none */
    unsigned glos_flags;            /* a GLOS window's start: RG_GLOS_HIDDEN, RG_GLOS_BARE, RG_GLOS_FULL (dglGlosHints) */
    int pitch_px;                   /* the rows' length wanted, in pixels (0: the mode's own); Glide's 1024, the
                                       Voodoo's 2048-byte stride its games assume (the TNT2 device's only, so far) */
    int triple;                     /* a third buffer for swaps without the retrace where the card has room
                                       (rg/tribuf.h; the TNT2 device): DOS-GL's, DGL_TRIPLE=0 none */
    /* The user's hooks (each may be NULL): */
    void (*wait)(void);             /* before a retrace wait (the program's wait hook) */
    void (*yield)(void);            /* in long CPU work, such as reading a frame back (at most every few ms) */
    void (*on_sync)(void);          /* each completed sync: queued drawing has read everything it was given */
} rg_open;
#define RG_GLOS_HIDDEN 0x1u         /* the window not shown at open: the program shows it, or it is embedded */
#define RG_GLOS_BARE   0x2u         /* no title bar or border (GLOS_WF_BARE) */
#define RG_GLOS_FULL   0x4u         /* full screen as a GLOS app (GLOS_WS_FULL): also any context too big for a frame */

/* What the device gave. */
typedef struct {
    int width, height, pitch_px;
    int double_buffer, depth_bits, stencil_bits, vsync;
    uint32_t mem_start, mem_end;    /* the video memory left after the buffers (textures) */
    unsigned window;                /* a GLOS window's handle, 0 full screen */
    uint32_t vram_bytes;
    int display_width, display_height;
    const char *fit;                /* "native", "zoom", "integer", "fill", "aspect"; "window" */
    int color_bits;                 /* 8, 15 (RGB555), 16 (RGB565), 24 (packed) or 32 (0: 16) */
} rg_opened;

/* dglGetDeviceInfo's fields, and Glide's and GLOS's later. */
typedef struct {
    const char *chip_name;
    unsigned device_id, revision;
    uint32_t vram_bytes, fb_phys, mmio_phys, iload_phys;
    unsigned fifo_depth;
    int emulated;
    int display_width, display_height;
    int picture_x, picture_y, picture_width, picture_height;
    const char *fit;
} rg_info;

/* The engine's own counters (the drawing back end counts triangles). */
typedef struct {
    uint32_t resets, timeouts, fence_stuck;   /* engine_* */
    uint32_t present_us;                       /* scaled modes: time spent scaling frames */
    uint32_t retrace_us;                       /* time spent waiting for the retrace */
    uint32_t lag_us, lag_max_us, lag_n;        /* present_lag: swaps' time until their flips, the longest, how many */
} rg_stats;

/* GLOS's GPU lock (GLOS's API 2.0, its shared page), for any device that
 * draws in a GLOS window with its own engine: before each piece of work with
 * the engine, RG_GPU_ENTER takes the lock if the program hasn't got it, and
 * if someone else had the engine since, the device forgets what it believed
 * of the registers and the user is told (on_lost: GL writes its state again).
 * RG_GPU_QUIET where long work without the engine begins. (DOS-GL's
 * DGL_GPU_ENTER and DGL_GPU_QUIET until B1, inline as they were.) */
typedef struct {
    int on;                               /* drawing in a GLOS window */
    volatile unsigned *held, *lost;       /* GLOS's page: the engine is the program's; how often others had it */
    volatile unsigned *quiet;             /* ... and ours: no engine work now, the lock may go */
    unsigned seen, resyncs;
    volatile void *share;
    void (*slow)(void);                   /* the device's: take the lock, resync */
    void (*on_lost)(void);                /* the user's: its state written again */
    void (*resync)(void);                 /* (2026-12-12) rg_gpu_slow's: the device's resync hook (rg_win_hooks) */
} rg_gpu_lock;
extern rg_gpu_lock rg_lock;
#define RG_GPU_ENTER() do { if (rg_lock.on) { *rg_lock.quiet = 0; \
                                if (!*rg_lock.held || *rg_lock.lost != rg_lock.seen) rg_lock.slow(); } } while (0)
#define RG_GPU_QUIET() do { if (rg_lock.on) *rg_lock.quiet = 1; } while (0)
/* The lock for any device (glos.c; the windowed-GL plan's W0): rg_gpu_attach points rg_lock at GLOS's shared page
 * (struct glos_gpu_share's held, lost and quiet; share: the page itself), with rg_gpu_slow as the slow path and the
 * device's resync hook, the first RG_GPU_ENTER resynchronising (seen one behind lost); the caller sets rg_lock.on once
 * its window is open, as mga_glos.c does. rg_gpu_slow: GLOS_DRAW_GPU_LOCK when the page says the engine isn't the
 * program's; then, if `lost` moved (someone else had the engine since), seen catches up, resyncs counts it, the
 * device's resync runs (its ring, objects and 2D state set up again) and the user's on_lost (GL's state written
 * again). The Matrox window keeps its own slow path (mga_glos.c: the same steps with engine_resync), byte for byte as
 * before. */
void rg_gpu_attach(volatile unsigned *held, volatile unsigned *lost, volatile unsigned *quiet, volatile void *share,
                   void (*resync)(void));
void rg_gpu_slow(void);

typedef struct {
    uint32_t vram_bytes;            /* all of it */
    int max_color_bits;
    int windows;                    /* can draw in a GLOS window */
    int cursor;                     /* a hardware cursor (cursor_* not NULL) */
} rg_caps;

/* A surface in the device's memory, for 2D: its first pixel's offset, its
 * pitch, its pixels' bits (8; 15 or 16; 24 packed; 32) and size. */
typedef struct {
    uint32_t off;
    int pitch_bytes, bpp;
    int width, height;
} rg_surface;
enum { RG_SURF_FRONT, RG_SURF_BACK };   /* the open context's colour buffers: shown, hidden */
#define RG_MONO_TRANSPARENT 1           /* mono: a clear bit leaves the pixel as it is */

/* A screen someone else has set, for a family's attach (GLOS's desktop through its loadable graphics module: GLOS's
 * docs/v1/desktop-2d-plan.md; its gfxmod.h's struct gfx_attach has these fields in this order, and its module's glue
 * copies them across). The mode is the caller's and stays so: an attach calls no BIOS, sets no mode and writes no PCI
 * configuration; it finds its card by PCI reads, maps its registers through the port (sys_map_phys) and sets its 2D
 * engine up on this screen. The device it gives has the 2D hooks, idle, sync, caps and info (the rest NULL), and its
 * surfaces' offsets (rg_surface.off) count from phys, the screen's first pixel, not from the card's memory's start:
 * the screen is offset 0, a surface beside it in the card's memory its distance from phys. */
typedef struct rg_attach {
    uint32_t size;                  /* sizeof (rg_attach): grows at its end */
    uint32_t phys;                  /* the screen's first pixel, physical */
    void *fb;                       /* ... mapped (the caller's mapping: the s3 attach neither needs nor unmaps it) */
    uint32_t pitch_bytes, width, height;
    uint32_t bpp;                   /* 8, 15 (RGB555), 16 (RGB565), 24 (packed) or 32 */
    uint32_t vram_bytes;            /* the card's memory as the caller measured it; 0: the family's own measure */
} rg_attach;

/* The desktop's screen as a GLOS window's present sees it (the windowed-GL plan: the program presents its own frames,
 * GLOS's DRAW_PRESENT_BEGIN giving the screen and the window's visible rectangles): where its first pixel is in the
 * card's memory, its pitch, its size, and its format as GLOS's struct glos_format gives it (bits a pixel, each
 * colour's lowest bit and width). base: the screen's first pixel as the CPU sees it (the VRAM view GLOS maps), for
 * the memory device's CPU copy; NULL where there is none. */
typedef struct {
    uint32_t off;
    int pitch_bytes;
    int width, height;
    unsigned bpp;
    uint8_t rpos, rsize, gpos, gsize, bpos, bsize;
    volatile uint8_t *base;
} rg_screen;
/* present_copy's answers: 0, or one of these, after which the caller shows the window by the software path */
#define RG_PRESENT_EFORMAT (-1)         /* the screen's format isn't the source's (565 at 16 bits, x888 at 32 only) */
#define RG_PRESENT_EALIGN  (-2)         /* an offset or a pitch the family's 2D engine can't take (its rule) */
#define RG_PRESENT_ERANGE  (-3)         /* a coordinate past the engine's reach */
#define RG_PRESENT_ESTATE  (-4)         /* the device isn't open, or its engine is dead */
#define RG_PRESENT_FENCE_US 50000u      /* present_fence's bound: well inside GLOS's limit on a present (~100 ms) */
/* rgpresent.c, for every device's present_copy: 0 when src and dst have the same format, 565 at 16 bits or x888 at
 * 32 (dst's channels as glos_format's: R 11/5 G 5/6 B 0/5; R 16/8 G 8/8 B 0/8), else RG_PRESENT_EFORMAT (a 555 or
 * 8-bit desktop, a BGR one, a 24-bit one). rg_present_trim: the copy of src's (*x, *y, *w, *h) to dst's (*dx, *dy)
 * trimmed to both, the source and the destination moving together; 0 when nothing is left. */
int rg_present_format(const rg_surface *src, const rg_screen *dst);
int rg_present_trim(const rg_surface *src, const rg_screen *dst, int *x, int *y, int *w, int *h, int *dx, int *dy);
/* Code the hot paths don't run (each device's present and resync): mga/types.h's MGA_COLD, after all other code. */
#define RG_COLD MGA_COLD
#define RG_COLD_ONCE MGA_COLD_ONCE         /* (... run once, on demand or never, no hot function's callee: mga/types.h) */

/* What a swap disturbed, for its user to write again: the drawing target
 * (the engine's buffer and its access register), or the engine's drawing
 * state too (texture, blend and mask registers: a scaled present draws). */
/* A probe's return that stops the search: the card is in a state where no other device's probe may run (the
   Permedia 2 left with its VGA off: the VBE device's INT 10h would hang the PC). rg_choose then fails at once, by
   name or not, with the probe's reason, for the rest of the run. */
#define RG_PROBE_STOP 2
void rg_choose_reset(void);             /* the stop forgotten (the unit tests', dgl_glos_screen's) */
void rg_choose_stop(void);              /* the choice stopped for good, by rg_error()'s reason (dgl_glos_screen's) */
int  rg_choose_final(void);             /* nonzero once rg_choose_stop has (until rg_choose_reset) */
/* Under GLOS, a full-screen open's second chance after the Permedia 2's stop (W5 step 8, docs/glwin-w5.md): GLOS's
   desktop in its own modes leaves the card's VGA off, so a program started full screen from it finds it off. 1 when
   GLOS took INT 10h 0003h (the session full screen, its text mode turning the VGA on): the device's stop forgotten,
   the caller's to forget the choice's (rg_choose_reset) and choose again; -1 when the VGA is still off: rg_error()
   says GLOS didn't switch (the caller's rg_choose_stop); 0, nothing asked, without GLOS (plain DOS: no BIOS call,
   ever) or without that stop. DOS-GL's full-screen opens alone call it, once (dgl_glos_screen: rg_choose_final). */
int rg_pm2_glos_screen(void);

#define RG_SWAP_TARGET 1
#define RG_SWAP_ENGINE 2

#define RG_DEV_BY_NAME 1u           /* chosen only when named (DGL_DEVICE): the memory device */
/* Known gaps in a device's 2D, one flag each (callers draw those cases on the CPU): */
#define RG_DEV_NO_MONO_TRANSPARENT 2u   /* the engine's transparent mono expansion isn't to be trusted (X.org's MONO_TRANS_BUG on the ViRGEs): callers draw clear-bit mono on the CPU */
/* image() writes by the CPU through the caller's mapping of the attached screen (rg_attach.fb: its pitch x height
 * bytes from phys) and draws nothing into any other surface, each such call counted (the Radeon's attach, which maps
 * none of the card's memory itself): callers put pixels elsewhere in the card's memory their own way */
#define RG_DEV_IMAGE_SCREEN_ONLY 4u

/* A GLOS window the program presents itself (the windowed-GL plan, "the app presents its own frames", 2026-12-12; W0:
 * the hooks, not yet called on a card): at each swap the program asks GLOS for the window's visible rectangles and the
 * screen (DRAW_PRESENT_BEGIN), copies its back buffer into the screen with its card's 2D engine, waits for the copies,
 * and lets GLOS go on (DRAW_PRESENT_END). A device's hooks for it, reached by rg_device.win (a table of their own: the
 * device tables are read-only data, which DJGPP's COFF puts in .text, and three more pointers in each would have moved
 * the code after them; this one is in the cold section, MGA_COLD_DATA). */
typedef struct rg_win_hooks {
    /* The engine was someone else's since the program last used it (GLOS's lock: rg_lock's `lost` moved; rg_gpu_slow
     * calls it, before the user's on_lost): nothing the device believed of the registers holds, and a session may have
     * reset the engine (GLOS's settle, rg/settle.h). Its command ring or queue, its objects and its 2D state are set up
     * again as its open set them, without a mode set; the drawing back end's own state is the user's to write again
     * (on_lost). NULL: nothing to set up. */
    void (*resync)(void);
    /* src's (x, y, w, h) copied to the screen dst at (dx, dy) by the device's 2D engine, queued, not waited for: one
     * of the window's visible rectangles, nothing written outside it on the screen; trimmed to src and to the screen.
     * Same format only (rg_present_format: 565 to 565, x888 to x888), and offsets and pitches the family's engine can
     * address (its rule at its present_copy). 0, or an RG_PRESENT_E code, after which the caller shows the window the
     * software way. It changes the 2D target and clip, as target() does, and what RG_SWAP_TARGET names on the devices
     * whose 2D and 3D share one target: the caller's swap answers RG_SWAP_TARGET. src is one of the device's own
     * surfaces (surface()); the memory device copies its shown buffer by the CPU into dst->base. */
    int  (*present_copy)(const rg_surface *src, const rg_screen *dst, int x, int y, int w, int h, int dx, int dy);
    /* Every copy present_copy queued done and in memory (the engine idle, its caches flushed), within
     * RG_PRESENT_FENCE_US: 0, or -1. Exact and cheap after a finished frame: the caller waits for the frame's drawing
     * before GLOS's DRAW_PRESENT_BEGIN, and queues only the copies inside it. */
    int  (*present_fence)(void);
    /* (W2) The device table a GLOS window's drawing uses, for a device whose full-screen table can't be a window's
     * (the Radeon's: its swap flips the CRTC, its probe and open set modes): rg_window_device asks its window_ok and
     * hands it out in the device's place; DOS-GL's back end for it is the full-screen table's. NULL: the device's own
     * table (the Matrox's, whose entries look at the window themselves). */
    const struct rg_device *window_dev;
} rg_win_hooks;

typedef struct rg_device {
    const char *name;               /* DGL_DEVICE's: "mga", "s3", "mem" */
    unsigned flags;                 /* RG_DEV_* */

    /* Finding and capabilities */
    int  (*probe)(void);                            /* 0: it can run on this PC (once; later calls repeat the answer) */
    void (*caps)(rg_caps *c);
    int  (*modes)(rg_mode *out, int max);           /* its full-screen modes, with its rules */

    /* Opening, showing, closing */
    int  (*open)(const rg_open *o, rg_opened *out); /* full screen, cleared: 0, or -1 with rg_error set */
    int  (*window_ok)(void);                        /* GLOS can give this device's drawing a window */
    int  (*window_modes)(rg_mode *out, int max);    /* the sizes such a window can have on the desktop */
    int  (*open_glos)(const rg_open *o, rg_opened *out);  /* in a GLOS window: 0; 1 not possible here; -1 */
    void (*close)(void);                            /* every way out, the fault path's too: safe twice */
    int  (*swap)(int vsync);                        /* show the finished back buffer (a flip, a scaled
                                                       present, a GLOS window's), drawing to the other:
                                                       RG_SWAP_ flags for what it disturbed */
    int  (*present_front)(void);                    /* scaled modes: show what was drawn into the front now */
    void (*flip_poll)(void);                        /* present_lag: a swap's flip, done if the card has finished
                                                       its upscale (a register read when one is pending); may be NULL */
    /* Swaps that don't wait for the card (2026-12-08; each may be NULL: the caller drains the card before every
     * swap, as always). async_swap: 1 when swap(vsync) will hold the finished frame back until the card has done it
     * (a fence) and let drawing go on elsewhere at once, at most one frame behind; the caller then skips its drain.
     * frames_done: how many of those swaps the card has finished, counted from the open (a sync finishes them all):
     * what they drew may be reused from then on. */
    int      (*async_swap)(int vsync);
    uint32_t (*frames_done)(void);
    /* (may be NULL) until frames_done() reaches n, at most timeout_us, at the card's pace (no Sync): texture memory
       short, the oldest unfinished frame's retired blocks. frames_done() then. */
    uint32_t (*frames_wait)(uint32_t n, uint32_t timeout_us);
    void (*draw_buffer)(int front);                 /* where drawing goes: the shown buffer (1) or the hidden */

    /* 2D, on any surface of the device's memory (pixel values in the
     * surface's format). It shares the engine with drawing: a user that
     * mixes the two points drawing back (draw_buffer) afterwards. */
    int  (*surface)(int which, rg_surface *s);      /* RG_SURF_*: 0, or -1 when not open */
    void (*target)(const rg_surface *s);            /* where 2D goes; the clip becomes the whole surface */
    void (*clip)(int x0, int y0, int x1, int y1);   /* inclusive-exclusive, within the target */
    void (*fill)(int x, int y, int w, int h, uint32_t pixel);
    void (*copy)(int sx, int sy, int dx, int dy, int w, int h);                /* within the target, overlaps fine */
    void (*copy_from)(const rg_surface *src, int sx, int sy, int dx, int dy, int w, int h);
    void (*image)(int x, int y, int w, int h, const void *px, int stride);     /* from the CPU, rows stride bytes */
    void (*mono)(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg,
                 int flags);                       /* 1-bit rows, bit 7 leftmost; RG_MONO_TRANSPARENT */

    /* The hardware cursor (each NULL where there is none): 64x64, its AND and
     * XOR masks (512 bytes each, rows of 8 bytes, bit 7 leftmost) stored at
     * off in the device's memory (1 KB, the caller's: 1 KB aligned; a family
     * with a place of its own for the image ignores off: docs/families.md);
     * colours 0xRRGGBB (the Matrox HAL's); moved by its top left corner. */
    int  (*cursor_load)(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512]);
    void (*cursor_colours)(uint32_t c0, uint32_t c1);
    void (*cursor_show)(int on);
    void (*cursor_move)(int x, int y);

    /* The engine's order, and its owner */
    int  (*idle)(void);                             /* 1: nothing queued or drawing */
    int  (*sync)(void);                             /* everything drawn: 0 (and rg_open's on_sync run), or -1
                                                       timed out */
    /* (GLOS's lock: rg_lock and RG_GPU_ENTER, above) */

    /* Reading and diagnostics */
    int  (*read)(int front, int x, int y, int w, int h, uint8_t *rgba, int stride);   /* RGBA8, rows top down */
    void (*info)(rg_info *i);
    void (*stats)(rg_stats *s);
    void (*crash)(void);                            /* the fault report's device lines (DGL_ERR's) */

    /* A GLOS window the program presents itself (rg_win_hooks, above): NULL where the device has none (the ViRGE's,
     * the VBE one's), whose windows stay software ones. */
    const struct rg_win_hooks *win;
} rg_device;

/* device.c: the devices built in, and the choice. */
const rg_device *rg_choose(const char *want);       /* want: DGL_DEVICE (NULL or "": the first that probes) */
const char *rg_device_alias(const char *name);      /* a device's name now for its old one (virge: s3), else name */
const char *rg_device_env(const char *var);         /* getenv(var) through rg_device_alias (var: DGL_DEVICE) */
const rg_device *rg_choose_from(const rg_device *const *list, int n, const char *want);   /* (tests) */
const rg_device *rg_window_device(void);            /* the device GLOS can give a window to, or NULL */
/* softwhy.c: why the software renderer draws, said once a run as the VBE device opens (before its mode set), the
 * memory device opens full screen, or its GLOS window has opened: a DGL-WARN line in the log and the same line on
 * stderr, the DOS console (not with DGL_QUIET=1). The reason from the facts (rg_soft_reason, its line in buf):
 * DGL_DEVICE asked for it; a GLOS machine, which has the card only full screen; GLOS's desktop with no GL window on
 * the card; else no card DOS-GL draws on (the last two naming the first display controller seen: GLOS's PCI list,
 * else the bus). GLOS is asked (SYS STAT) only where its entry was found (rg_glos_present). Cold: gl/docs/backends.md,
 * "Why software". */
#define RG_SOFT_FULL   0                /* where: the VBE device, full screen */
#define RG_SOFT_MEMORY 1                /* the memory device full screen: nothing shown */
#define RG_SOFT_WINDOW 2                /* the memory device's GLOS window */
#define RG_SOFT_ASKED    1              /* rg_soft_reason's answers */
#define RG_SOFT_MACHINE  2
#define RG_SOFT_NOWINDOW 3
#define RG_SOFT_NOCARD   4
typedef struct {
    int where;                          /* RG_SOFT_FULL, _MEMORY, _WINDOW */
    const char *asked;                  /* the device DGL_DEVICE named ("vbe", "mem"), else NULL */
    int glos;                           /* GLOS runs the program (its DPMI entry found) */
    unsigned machine;                   /* the GLOS machine it runs in (SYS STAT's, API 2.22): 0 the system VM, or unknown */
    unsigned display;                   /* the first display controller seen (vendor << 16 | device), 0 none */
} rg_soft_facts;
int  rg_soft_reason(const rg_soft_facts *f, char *buf, size_t n);
void rg_soft_say(int where);            /* the facts gathered, the line logged and printed: the first time only */
void rg_soft_reset(void);               /* (the unit tests': said again) */
const char *rg_error(void);                         /* why the last open, or the choice, failed */
#if defined(__GNUC__)
#  define RG_PRINTF(f, a) __attribute__((format(printf, f, a)))
#else
#  define RG_PRINTF(f, a)
#endif
void rg_set_error(const char *fmt, ...) RG_PRINTF(1, 2);
/* The log: lines a device prints (its DGL- lines today) go to the program's
 * logger, set by the GL layer at its start; none until then. */
void rg_set_log(void (*fn)(const char *line));
/* Run after each of the video BIOS's calls the HAL makes (vbe.c; NULL: none): DOS-GL's yield, so a program's other
 * work (SDL's audio thread, which feeds GLOS's stream) goes on through a start-up's BIOS calls. */
void rg_set_wait_hook(void (*fn)(void));
void rg_logf(const char *fmt, ...) RG_PRINTF(1, 2);
/* A line formatted as rg_logf's are (the program's formatter: Glide's own in its Open Watcom runtime, which has no
   C library's printf) into buf, without logging it */
void rg_snprintf(char *buf, size_t size, const char *fmt, ...) RG_PRINTF(3, 4);
void rg_log_line(const char *line);                 /* one line, as it is */
/* The formatter the log and the errors use (log.c): the C library's vsnprintf, but in Glide's Open Watcom runtime
 * (no C library: glide/tools/abi/check_clib.py) none until the runtime gives its own (mg_vsnprintf); without one,
 * the format string as it is. */
void rg_set_format(int (*fn)(char *buf, size_t size, const char *fmt, va_list ap));
/* Levels as DOS-GL's (dgl.h): 0 errors, 1 warnings (the default), 2 info,
 * 3 debug (DGL_DEBUG); lines above the level compile out. */
#ifndef RG_LOG_LEVEL
#  ifdef DGL_DEBUG
#    define RG_LOG_LEVEL 3
#  else
#    define RG_LOG_LEVEL 1
#  endif
#endif
#define RG_ERR(...)  rg_logf(__VA_ARGS__)
#if defined(__WATCOMC__)
/* (Open Watcom calls a constant if's body unreachable, an error with -we: the levels by the preprocessor) */
#  if RG_LOG_LEVEL >= 1
#    define RG_WARN(...) rg_logf(__VA_ARGS__)
#  else
#    define RG_WARN(...) ((void)0)
#  endif
#  if RG_LOG_LEVEL >= 2
#    define RG_INFO(...) rg_logf(__VA_ARGS__)
#  else
#    define RG_INFO(...) ((void)0)
#  endif
#  if RG_LOG_LEVEL >= 3
#    define RG_DBG(...) rg_logf(__VA_ARGS__)
#  else
#    define RG_DBG(...) ((void)0)
#  endif
#else
#define RG_WARN(...) do { if (RG_LOG_LEVEL >= 1) rg_logf(__VA_ARGS__); } while (0)
#define RG_INFO(...) do { if (RG_LOG_LEVEL >= 2) rg_logf(__VA_ARGS__); } while (0)
#define RG_DBG(...)  do { if (RG_LOG_LEVEL >= 3) rg_logf(__VA_ARGS__); } while (0)
#endif
extern const rg_device rg_savage_device;    /* (the S3 Savage4: hal/src/rg/savage.c, docs/savage.md) */
extern const rg_device rg_pm2_device;       /* (the 3Dlabs Permedia 2: hal/src/rg/3dlabs.c, docs/3dlabs.md PM3) */
extern const rg_device rg_sis6326_device;   /* (the SiS 6326: hal/src/rg/sis.c, docs/sis.md SI3) */
extern const rg_device rg_mga_device, rg_virge_device, rg_tnt2_device, rg_r128_device, rg_radeon_device, rg_vbe_device,
                       rg_mem_device;
/* The devices' window hooks (hal/src/rg/win_*.c, each a file of its own: added to a device's own file they changed the
 * order GCC put its functions in). The Rage 128's and the Savage4's (win_rage.c, win_savage.c: W0's, no window device
 * used them) left out at W5 for libGL's cold room, until W6 (docs/glwin-w5.md, "Layout"; git show
 * b90586b:hal/src/rg/win_rage.c and the other); the TNT2 device's are its window's own (W3: nv_glwin.c's rg_tnt2_win) */
extern const rg_win_hooks rg_mga_win, rg_radeon_win, rg_mem_win;
/* The Radeon's GLOS window (hal/src/rg/radeon_glwin.c; the windowed-GL plan's W2, docs/glwin-w2.md): rg_radeon_win's
 * window_dev */
extern const rg_device rg_radeon_win_device;
/* The Permedia 2's GLOS window (hal/src/rg/pm2_glwin.c; W5, docs/glwin-w5.md): rg_pm2_win's window_dev */
extern const rg_device rg_pm2_win_device;
/* The NV30 and NV40 GLOS window (hal/src/rg/nv_glwin.c; W3, docs/glwin-w3.md): rg_tnt2_win's window_dev */
extern const rg_device rg_nv_win_device;

#endif
