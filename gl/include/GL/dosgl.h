/* dosgl.h - DOS-GL's context and display API (PRD §5.5, D7).
 *
 * Draft until M1, where it is frozen. Everything here is callable from C
 * (DJGPP) and warning-clean under -Wall -Wextra -Werror, as ClassiCube's
 * build requires. */
#ifndef DOSGL_H
#define DOSGL_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int width, height;      /* any enumerated mode; 0 = 640x480 */
    int color_bits;         /* 16 (0 = 16); 32 where the card draws it (dglEnumModes lists each size at each depth:
                               the Matrox G200 to G550 at the BIOS's own sizes, TNT to Quadro2, Rage 128, Radeon,
                               the software renderer; never the G100 or the ViRGE); 8 (the software renderer) */
    int depth_bits;         /* 0, 16, or 24 (32-bit colour on the cards above: DGLMode.max_depth_bits) */
    int refresh_hz;         /* 0 = BIOS default; VBE 3.0 only */
    int double_buffer;      /* nonzero for double buffering */
    int vsync;              /* nonzero to sync swaps to retrace */
    int scale_filter;       /* scaled modes: 0 = default (nearest), 1 nearest, 2 bilinear (v1.2) */
    int stencil_bits;       /* 0 or 8: where the device has a stencil buffer (the software renderer's); else 0 */
    /* v1.9: what a card can't draw is given as the closest it can (32-bit colour as 16, a 24-bit depth buffer as 16,
       a stencil as none), said in a DGL-WARN line; glGetIntegerv's GL_RED_BITS, GL_DEPTH_BITS and GL_STENCIL_BITS
       give what it got. exact nonzero: dglInit fails instead (dglGetErrorString says what the card has). */
    int exact;
    /* v1.10 (GL_ARB_multisample, gl/docs/dx9.md D3): samples a pixel, 0 or 1 none; 2, 4 or 6 asked. The closest the
       card gives (fewer, or none: the X1650 Pro multisamples 32-bit colour only), said in a DGL-WARN line, or with
       exact nonzero an error; GL_SAMPLES says what the context got. */
    int samples;
} DGLConfig;

typedef struct {
    int width, height;
    int color_bits;
    int max_depth_bits;     /* 16, or 0 if VRAM cannot fit a Z buffer */
    int can_double_buffer;
    int vbe_mode;           /* the BIOS mode number */
    int pitch_px;           /* the pitch DOS-GL will program */
    /* v1.2: sizes the BIOS lacks are drawn at their own size and shown in a
       larger BIOS mode, scaled by the drawing engine at every swap (scaled)
       or through the chip's line and pixel doubling (zoomed, DGL_ZOOM=1). */
    int scaled, zoomed;
    int display_width, display_height;   /* the BIOS mode on the monitor */
} DGLMode;

typedef struct {
    const char   *chip_name;        /* e.g. "MGA-G450" */
    unsigned int  device_id, revision;
    unsigned long vram_bytes;
    unsigned long fb_phys, mmio_phys, iload_phys;
    unsigned int  fifo_depth;
    int           width, height;    /* current mode after dglInit */
    int           emulated;         /* nonzero under 86Box */
    /* v1.2, after dglInit: the BIOS mode shown and where the picture lands
       in it; fit is "native", "zoom", "integer", "fill" or "aspect". */
    int           display_width, display_height;
    int           picture_x, picture_y, picture_width, picture_height;
    const char   *fit;
} DGLDeviceInfo;

typedef struct {
    unsigned long frames, triangles, swaps, texture_bytes, fifo_stalls;
    unsigned long stub_calls;       /* calls to GL functions DOS-GL only stubs (v1.1) */
    unsigned long present_us;       /* scaled modes: time spent scaling frames (v1.2) */
    unsigned long wait_hooks;       /* times the wait hook ran (v1.3) */
} DGLStats;

/* The API's version: 0x0103 is 1.3 (DOS-GL 0.3), which added dglSetWaitHook;
   0x0104 the window on a GLOS desktop and dglGetGlosWindow; 0x0105
   dglSetPresentLag; 0x0106 dglGlosHints; 0x0107 a GLOS window on any desktop; 0x0108 DGL_GLOS_FULL
   (the software renderer's where the Matrox engine can't draw one: B3); 0x0109 DGLConfig.exact and the best
   fit (what a card can't draw given as its closest), 24-bit depth reported by GL_DEPTH_BITS; 0x010A
   DGLConfig.samples; 0x010B dglTimeNS and dglClockSource. */
#define DGL_API_VERSION 0x010B

/* The library's version string, e.g. "DOS-GL 0.3 (<build>)". */
const char *dglVersion(void);

/* Enumeration: callable before dglInit, after device discovery. Returns the
   number of usable modes and fills up to max_modes entries, smallest first:
   the BIOS's modes at each colour depth the card draws (16; 32 on the cards
   DGLConfig.color_bits names) and (v1.2) 320x200, 320x240, 400x300, 512x384
   and 640x512 shown scaled or zoomed in a larger one. A menu lists them; a
   program given a size and depth on its command line asks dglInit for them
   and gets the closest (DGLConfig.exact). */
int  dglEnumModes(DGLMode *modes, int max_modes);

int  dglInit(const DGLConfig *cfg);     /* 0 on success */
void dglShutdown(void);
void dglSwapBuffers(void);
void dglSetVSync(int enabled);
/* v1.3: fn(arg) runs while dglSwapBuffers waits for the drawing engine to
 * finish the frame (about once a millisecond), and once before it waits for
 * the retrace. A program with cooperative threads (SDL's on DOS) yields
 * there, so its audio thread keeps up while the chip works. The hook must
 * not call GL. NULL removes it. */
void dglSetWaitHook(void (*fn)(void *arg), void *arg);
/* v1.5, before dglInit: in the scaled modes (320x200, 320x240, 400x300,
 * 512x384) with vsync off, dglSwapBuffers doesn't wait for the card to
 * finish the frame and its upscale; the flip comes when it has, at the
 * program's next draw or clear (or the next swap at the latest). For
 * programs that draw continuously: one that swaps and then stops drawing
 * shows the frame before until it next calls GL. DGL_PRESENT_LAG=1 does the
 * same without the call. Off by default. */
void dglSetPresentLag(int on);
const char *dglGetErrorString(void);
const DGLDeviceInfo *dglGetDeviceInfo(void);
const DGLStats *dglGetStats(void);

/* v1.11: DOS-GL's clock, the one its own timing reads (DGL_STATS, the swap, its waits): nanoseconds from no
 * particular start, never going back; callable before dglInit. The CPU's time-stamp counter where it has one (a
 * Pentium or later), its rate measured at the first reading, against the PIT (110 to 170 ms: the first call waits
 * that long) or, where the PIT jitters (a GLOS machine), by the BIOS tick (about a second), else DJGPP's
 * uclock(); DGL_CLOCK=uclock, tsc or ticks in the environment chooses. uclock() reads
 * the PIT's ports, which trap under a virtual machine monitor such as GLOS's machines; the counter doesn't. SDL's DOS
 * timer reads this (SDL_GetTicks, SDL_Delay). dglClockSource says what it reads: "tsc", "tsc (ticks)", "tsc (ticks,
 * machine N)" in GLOS's machine N, or "uclock" and why (no TSC, ...), its rate in kHz in *khz (may be NULL). */
unsigned long long dglTimeNS(void);
const char *dglClockSource(unsigned long *khz);

/* GL_DGL_texture_env_exact (in GL_EXTENSIONS on every card; its token in <GL/glext.h>): whether a texture environment
   is drawn exactly here. glGetTexEnviv(GL_TEXTURE_ENV, GL_DGL_TEXTURE_ENV_EXACT, &v) (or glGetTexEnvfv) gives 1 where
   this back end and card draw the active unit's environment, as now set, exactly as GL defines it, and 0 where they
   draw an approximation of it (the one a DGL-WARN line names, once a run). The answer covers that unit's mode, combine
   functions, sources, operands, scales and colour, with the texture bound to it (its base format; RGBA with none),
   and the other unit as it is (enabled or not, and its environment: some cards' two units share one constant colour
   or pass scales on); so set both units, then ask. Blending, fog and the alpha test are not part of it (a card may
   approximate those on their own). A program asks before it draws and, where the answer is 0, picks a form the card
   draws exactly, or a simpler look. Each card's answers: gl/docs/porting.md, "Is an environment drawn exactly?". */

/* The address of a GL function by name: every GL 1.1 function and the
   extension functions DOS-GL implements; NULL for anything else. Whether an
   extension may be used is still decided by glGetString(GL_EXTENSIONS). (v1.1) */
void *dglGetProcAddress(const char *name);

/* v1.4: under GLOS, on a desktop that can show GL in a window (a Matrox card
   at 16 bits a pixel; DGL_FULLSCREEN=1 asks for the screen instead), dglInit
   opens a window of the context's size rather than setting a mode, and the
   program becomes a GLOS app. v1.7: on any GLOS desktop: where the Matrox
   engine can't draw the window, the software renderer draws it. The window's GLOS id (for GLOS's own calls: its
   title, its events), or 0 when the context is full-screen or there is none. */
unsigned int dglGetGlosWindow(void);

/* v1.6, before dglInit: how the GLOS window of v1.4 starts. DGL_GLOS_HIDDEN:
   not shown: the program shows it itself (GLOS_WIN_SHOW on
   dglGetGlosWindow(), full-screen for a screensaver) or leaves it to be
   embedded (a preview), so it never appears framed on the desktop first.
   DGL_GLOS_BARE: no title bar or border (GLOS_WF_BARE). v1.8, DGL_GLOS_FULL:
   full screen as a GLOS app (GLOS_WS_FULL: no frame, the task bar gone while
   it has the focus, the desktop alive behind it and Alt+Tab working), for a
   context of the desktop's size (GLOS can show it straight from its
   buffers); a smaller one stays a framed window until GLOS can show a mode
   of its own, and one too big for a frame is shown full screen anyway. Other bits are
   ignored; full-screen contexts (sessions) ignore them all. DGL_GLOS_HINTS=n
   in the environment sets them too (n the bits, for tests); DGL_GLOS_FULL=1
   sets DGL_GLOS_FULL (ports that don't call this). */
#define DGL_GLOS_HIDDEN 0x1u
#define DGL_GLOS_BARE   0x2u
#define DGL_GLOS_FULL   0x4u
void dglGlosHints(unsigned int flags);

/* Write the buffer being drawn (the next frame, when double-buffered) to
   path as a binary PPM; 0 on success. For tests and bug reports. (v1.1) */
int dglSnapshot(const char *path);

#ifdef __cplusplus
}
#endif

#endif /* DOSGL_H */
