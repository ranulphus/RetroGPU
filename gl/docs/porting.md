# Using DOS-GL

DOS-GL is a static library for 32-bit DOS programs built with DJGPP (gcc
12.2 cross compiler) and run under CWSDPMI. It implements the OpenGL 1.1
subset in PRD §6 on Matrox G400, G450 and G200 cards.

## Building and linking

```
#include <GL/gl.h>       /* OpenGL 1.1 (includes GL/glext.h)       */
#include <GL/glext.h>    /* extension and GL 1.2 tokens            */
#include <GL/dosgl.h>    /* dglInit, dglSwapBuffers, ...           */

i586-pc-msdosdjgpp-gcc ... -I<dosgl>/include -L<dosgl>/build/lib -lGL -lc -lm
```

Ship `CWSDPMI.EXE` next to the program (or on the `PATH`).

libGL's rarely-run code and data are a region of fixed size (`docs/layout.md`, since 2026-12-24), about 159 KB of the
program's code and 10 KB of its data, so a new DOS-GL moves nothing in your program but its own cold code: relink and
your hot code, .data and .bss stay where they were, until a cap is raised (an announced layout move).

**Link libc before libm (`-lc -lm`), and know where your maths come
from** (2026-12-11). DJGPP's `libm.a` is fdlibm, all software: its `sqrt`
is a bit loop of about 220 instructions with no `FSQRT`, and `sin`, `cos`,
`exp`, `log`, `pow`, `fmod` and `atan2` are software too. `libc.a` has x87
versions of the double functions (`sqrt` is `FSQRT`; `sin`, `cos`, `tan`,
`atan`, `atan2`, `exp`, `log`, `log10`, `pow`, `fmod`, `ldexp`, `floor` and
`ceil` likewise), but the linker takes each function from the first
library that has it, and libc comes last of its own accord: `... -lm` alone
gives you libm's for all of them. So:

- name `-lc` before `-lm`: the double functions then come from libc's x87
  code, and libm supplies only what libc lacks;
- the float functions (`sqrtf`, `sinf`, `cosf`, `expf`, `logf`, `powf`,
  `atan2f`, `fmodf`...) exist only in libm. GCC inlines `sqrtf` and `sqrt`
  as `FSQRT` itself under `-std=gnu99` (its default excess precision,
  "fast"), behind a test that calls libm's only for a negative argument;
  with `-fexcess-precision=standard` (or `-std=c99`) every call goes to
  libm. A program that leans on the float functions in its loops does
  better with x87 versions of its own (Echoes' `dosmath.c`) or with libc's
  doubles. GCC turns `(float)sqrt((double)x)` back into `sqrtf(x)`: a
  wrapper written that way calls itself;
- libc's x87 functions are accurate at DJGPP's default 64-bit precision; a
  program that sets the FPU to 24 bits loses digits in `exp` and `pow`
  (DOS-GL runs its drawing at 53 bits and puts the program's control word
  back).

libGL.a takes no maths from libm whatever your link order: its own are the
x87's (`hal/include/mga/x87math.h`: `FSQRT`, `F2XM1`, `FYL2X`,
`FSINCOS`...), under names of their own (`mga_expf` and the like), so a
program defining `sqrtf` or `expf` for itself links as before. Its build
refuses a library that would call libm (`tools/nolibm.sh`). `MATHBNCH.EXE`
(RetroGPU's `tests/hal/mathbnch.c`) times the two kinds against each other
on a PC.

## Context

```
DGLConfig cfg = { 0 };            /* all zero: 640x480x16, double-buffered, 16-bit Z, vsync */
if (dglInit(&cfg) != 0) { puts(dglGetErrorString()); return 1; }
... draw with GL ...
dglSwapBuffers();
dglShutdown();
```

- `dglEnumModes` lists, smallest first, the modes the card's BIOS offers
  at each colour depth the card draws (`color_bits` 16; 32 on the Matrox
  G200 to G550, the TNT to Quadro2, Rage 128 and Radeon; `max_depth_bits` 24
  at 32 bits) and (v1.2) 320x200, 320x240, 400x300, 512x384 and 640x512,
  which the BIOSes lack, at 16 bits. See "Resolutions" below.
- **Matrox 32-bit colour** (X5a, 2026-11-28; G200 to G550): X8R8G8B8 at the
  BIOS's own sizes (the scaled and zoomed sizes stay 16-bit: the engine
  scales 16-bit pictures), a 32-bit depth buffer (told as 24 bits: the
  WARP takes z as a float), and textures at eight bits a component (TW32)
  unless the program asked for few (`GL_RGB5`, `GL_RGBA4` and the like). A
  16-bit screen draws exactly as before.
- **Matrox stencil** (X5a.3, 2026-11-29; G400 to G550 at 32 bits): Z24
  with an 8-bit stencil (`GL_STENCIL_BITS` 8): every function and
  operation, the masks, and clears of the depth and the stencil apart.
  The G200 keeps its 32-bit depth buffer and has no stencil; a 16-bit
  screen has none on any Matrox card.
- **A program chooses its own display settings** (the owner, 2026-11-27): a
  menu lists `dglEnumModes`; a size and depth from a command line go to
  `dglInit` as asked. What the card can't draw comes as its closest (v1.9:
  32-bit colour as 16 and Z24 as Z16 on a G100 or the ViRGE, or at a size a
  card draws only at 16, a depth buffer or stencil it lacks as what it has), in one
  `DGL-WARN asked ...: given ...` line; `glGetIntegerv` with `GL_RED_BITS`,
  `GL_DEPTH_BITS` and `GL_STENCIL_BITS` gives what the context got.
  `DGLConfig.exact` makes `dglInit` fail instead, its error naming what the
  card draws. Our ports pass their own settings: GLQuake's and Quake 2's
  `-bpp` (Quake 2's `vid_glbpp`), Half-Life's `-bpp 32` (its renderer's
  sizes), and SDL programs' GL sizes (`docs/sdl.md`). An unsized texture
  format (`GL_RGB`, `GL_LUMINANCE`) is drawn at the screen's depth: RGB565
  on a 16-bit screen, eight bits a component on a 32-bit one (the Matrox,
  TNT to Quadro2).
- **Texture copies.** DOS-GL keeps each texture level in system memory (the
  back ends load from it, and again after an eviction). On the Matrox, TNT
  to Quadro2 cards a copy is held as the card draws it: plain RGB as RGB565
  rounded as the card rounds (each upload gives the same texels), one byte
  for luminance, alpha, intensity and grey RGB, two for luminance-alpha,
  three for RGB drawn at eight bits; elsewhere RGBA8 (`src/gl/texstore.c`).
  GLQuake's demo1 peaked at 18.7 MB of copies, 9.3 MB so; `DGL_STATS` prints
  a `DGL-TEXMEM` line at exit (the copies now and at their peak, by class).
- A crash (#GP, #PF, #UD, divide error), `exit()` or Ctrl-Break resets the
  engine and restores text mode.
- DOS-GL maps the card with near pointers (`__djgpp_nearptr_enable`). A
  program that turns them off must not call GL until `dglSwapBuffers`
  (which turns them back on) or turn them back on itself.
- Games may leave the x87 FPU at 24-bit precision or change its rounding
  (Quake 2 does): drawing calls switch to their own control word and
  restore the caller's.
- Under GLOS (`DGL_API_VERSION` 0x0104), on a desktop that can show GL
  in a window, `dglInit` opens a window of the context's size instead of
  setting a mode (any size the engine can draw; `dglEnumModes` lists the
  usual ones that fit), and the program becomes a GLOS app: its buffers and
  texture heap are VRAM GLOS gives it (`DGL_TEXHEAP_KB`, default up to
  4 MB), and DOS-GL takes GLOS's GPU lock before each piece of work with the
  engine. `DGL_FULLSCREEN=1` takes the screen instead (a GLOS session);
  `dglGetGlosWindow()` gives the window's GLOS id; `DGL_TITLE` its title.
  `dglGlosHints(flags)` (`DGL_API_VERSION` 0x0106), before `dglInit`, sets how
  that window starts: `DGL_GLOS_HIDDEN` leaves it unshown (the program shows
  it itself, full-screen for a screensaver, or it is embedded, as in the
  Control Panel's preview); `DGL_GLOS_BARE` gives it no title bar or border.
  `DGL_GLOS_HINTS=n` sets the same bits from the environment.
  On a desktop the Matrox engine can't draw a window in (another card, or 8
  or 32 bits a pixel), the window is the software renderer's: each swap
  copies the frame into it (backends.md, B3). `DGL_DEVICE=mem` asks for that
  window on a Matrox desktop too.
- **On a card DOS-GL has no back end for** (or `DGL_DEVICE=vbe`), `dglInit`
  takes the software renderer full-screen through the VBE BIOS (1.2 or
  later): any card, 8, 16 or 32 bits a pixel, with each swap copied to the
  screen. It is much slower than a Matrox card's engine. `DGL_COLOR_BITS=n`
  overrides the context's depth (on any card: a test's or a user's override of the program's choice), and `DGL_VBE_BANKED=1` copies through the
  banked window even where there is a linear framebuffer.
- **Whenever the software renderer draws** (full screen, in a GLOS window, or
  `DGL_DEVICE=mem`), `dglInit` says why once a run, in the log (`DGL-WARN ...`)
  and the same line on stderr before anything is drawn: `DGL_DEVICE` asked for
  it; the program runs in a GLOS machine, which GLOS gives the card only full
  screen (`screen = full` in its GLOS profile, or Alt+Enter on the machine's
  window before starting it); GLOS's desktop has no GL window on the card; or no
  card DOS-GL draws on was found (these two name the display card seen).
  `DGL_QUIET=1` keeps the line off the console (the log keeps it). The lines:
  backends.md, "Why software".
- `dglSetWaitHook(fn, arg)` (0.3, `DGL_API_VERSION` 0x0103) runs `fn(arg)`
  about once a millisecond while `dglSwapBuffers` waits for the drawing
  engine to finish the frame, and once before it waits for the retrace
  (never during it: a late return would cost a frame). Programs with
  cooperative threads yield there; SDL's DOS-GL bridge does
  (`docs/sdl.md`). The hook must not call GL. `DGL-STAT` counts it
  (`hooks=`).
  It also runs during long work outside the swap, at most every 4 ms: a texture's texels written into VRAM or
  converted, a frame read back with `glReadPixels` (a program's sound thread kept up through first frames and
  level loads: GLOS M8).
- `dglGetProcAddress(name)` returns any GL 1.1 function and the extension
  functions DOS-GL implements (for programs that bind GL at run time).
- **The clock** (v1.11: `dglTimeNS`, `dglClockSource`; SDL's timer reads it): DOS-GL's timing (its waits for the
  engine and their time-outs, the swap, `DGL_STATS`, `DGL_FRAMES`) reads the CPU's time-stamp counter on a Pentium or
  later, and DJGPP's uclock() on a 486. uclock() latches and reads the PIT, and under a virtual machine monitor each of
  its three port accesses traps: in a GLOS machine they were most of what the machine added to a game (Fifth Wheel's
  FW1, 2026-12-13). The counter's rate is measured once, when DOS-GL starts the clock at `dglEnumModes` and
  `dglInit`, before any window or device takes GLOS's GPU lock; never at a reading (one inside that lock held the
  engine past GLOS's 500 ms watchdog), never inside the lock, nor a second time if both ways fail. Readings before
  (SDL's timer from `SDL_Init`) are uclock()'s, and the counter's clock goes on from them; a program of the HAL's alone,
  which never starts it, keeps uclock() (RetroGPU's `hal/include/mga/tscclock.h`):
  against the PIT (110 to 170 ms), or, where that never holds together (a GLOS machine's virtual PIT jitters by its
  thread's lateness), by the BIOS tick alone (about 0.9 s: two windows of 8 ticks; `tsc (ticks)`). In a GLOS machine
  (GLOS 2.22's SYS STAT names it, for any program) the tick route is taken at once: `tsc (ticks, machine 3)`. Every 2 s the
  counter is compared with the BIOS tick: a drift of 3% in two windows running (a late tick shows in one window, the
  other way in the next; an interval between two looks far out where the rest agree, a program held up or 0x46C
  jumping, is left out) has its rate measured again if the counter ran slow (an AMD K8's counter runs at its P-state's
  clock), and one that measures as before (a K8's slowing in its halts) goes back to uclock(). That measure waits a
  quarter second at most for a tick, 3 s in all; refused, the counter goes on at its rate (`(kept: a measure refused)`).
  No look or measure while the program's interrupts are off (PUSHF, or DPMI 0902h for the virtual IF a host keeps at
  IOPL 0): under GLOS 0x46C stands still then (the system VM takes no IRQ 0 while it is clear). uclock()
  after the counter's never stands still for good: where the BIOS tick stops (uclock() then wraps inside one tick) the
  counter takes over again within a quarter second, for the rest of the run (`(kept: uclock stopped)`; Echoes' clock
  froze there under GLOS, 2026-12-14). A new rate is taken only where it agrees with the one the drift says. A
  counter that ran fast saw ticks lost and carries on, never measured again: under GLOS a measure spinning on 0x46C
  saw the same lost ticks and took the counter for four times faster (EV11 b's hang, 2026-12-15). A change mid-run logs the `DGL-CLOCK` line again, with or without
  `DGL_STATS`. `DGL_CLOCK=uclock` keeps uclock(); `DGL_CLOCK=tsc` takes the counter without that watch;
  `DGL_CLOCK=ticks` measures by the BIOS tick alone. `dglClockSource` says which (`tsc`, `tsc (ticks)`,
  `tsc (ticks, machine N)`, or `uclock` and why).
- Test hooks, over COM1:
  - `DGL_EXIT_AFTER=n` ends the program after n swaps (0: no limit). With
    it set, `dglInit` logs `DGL-START` and every way out logs
    `DGL-EXIT frames=n`, which is how Loop A knows a program has finished.
  - `DGL_STATS=1` logs the clock everything is timed by at the start
    (`DGL-CLOCK tsc 400.913 MHz`: below), then frame and triangle rates once
    a second (`DGL-STAT`),
    with the milliseconds the swaps spent waiting for the engine to finish
    the frame (`drain_ms`) and for the retrace (`retrace_ms`);
    `DGL_STATS=2` adds where primitives went (`DGL-PRIMS`: skipped, clipped
    away, zero area, culled) and texture traffic (`DGL-TEX`: uploads,
    sub-image writes in place by the CPU, in place after waiting for the
    engine, by the CPU into a new block (`sub_move`, counted in `sub_fast`
    too), through the engine (ILOAD), or as
    whole re-uploads, renames, evictions, syncs forced by texture memory,
    palettes loaded into the lookup table).
  - `DGL_FRAMES=C:\OUT\FRAMES.TXT` writes a line per frame when the program
    leaves (not after a fault): the frame's time, the part spent in the
    swap and its wait for the engine, the time in texture uploads and
    sub-images, and the frame's uploads, sub-images (moved, after a wait,
    whole), evictions, waits forced by texture memory, triangles, engine
    resets (the WARP's pipe switches among them), engine timeouts and stuck
    fences, for finding long frames that averages hide. Times are in
    microseconds; the first frame counts from the context's start.
    `DGL_FRAMES_MAX` caps the frames kept (65536).
  - Profiling: a library built with `make PROF=1` (stage timers; needs a
    Pentium) adds, with `DGL_STATS=2`, a `DGL-PROF` line a second: the
    cycles each stage took, in units of 1024 (the program itself `app`,
    `xform`, `valid`, `clip`, `proj`, `setup`, the HAL's setup stages
    `splane`/`sinc`/`strap`, `fifo` waits, `tex` uploads, `clear`, and the
    swap's `drain`, `vsync` and the rest), then triangles set up, register
    writes, FIFOSTATUS reads, stage switches and what one switch costs.
    `DGL_STATS=3` also logs `DGL-MICRO` at start (single operations'
    cycles). The HAL's `tools/perf/profsum.py` sums a run's lines into each
    stage's share and cycles per triangle. In 86Box the cycles are the
    emulated CPU's: compare builds with each other, never with hardware,
    and read FIFOSTATUS counts there as waits (its queue is 64K entries
    deep, so the CPU polls only once the engine is far behind). Building
    again without `PROF=1` returns to the library without timers.
  - `DGL_VSYNC=0` or `1` overrides the program's choice of swap on retrace. Without the retrace, what a swap does
    depends on when the card takes a new display start (watched on the cards with a red/blue split test, MSPLIT and
    NSPLIT, 2026-11-27):
    - **Matrox G100-G550: at once** (MSPLIT on bench A's G400). The frame may tear; nothing is drawn into the frame on
      screen.
    - **Rage 128 and Radeon:** the start is set to be taken at the next line, so the same as the Matrox, as on Windows.
    - **NVIDIA, TNT to Quadro2: only in the next blank** (NSPLIT on bench E's Quadro2), so two buffers drew the next
      frame into the one still shown. **Triple buffering** takes the next frame into a third buffer instead, and
      nothing waits for the retrace. Which buffer is on screen comes from the raster line (PCRTC 0x600808), read only.
      A start is written only in the visible area: a swap in the last 16 lines before the blank waits for the next
      frame's top, at most about 2 ms (up to 8% at 300-600 fps, about 1% at game rates). The third buffer costs one
      colour buffer of video memory and is made only where the card has more than 4 MB and at least half the texture
      memory stays; elsewhere the swap waits for the retrace. `DGL_TRIPLE=0` keeps two buffers. At exit a
      `DGL-TRIPLE on frame_us= lines= top_waits= overtaken= late=` line gives the frame measured at open, the swaps
      that waited for the top, the frames never shown (drawn faster than the screen) and the starts written late
      (the program held up mid-swap: that swap waited up to two frames to be certain). The bookkeeping is checked
      against a simulated chip in `tests/unit/test_tribuf.c`.
    - **ViRGE/DX (4 MB): waits for the retrace**, whether or not vsync is asked for, until a split test on bench C
      says when it takes a start.
  - `DGL_WARP=0` sets every triangle up on the CPU on a G200, G400 or G450, which otherwise use the chip's WARP
    setup engine with vertices by bus-master DMA (RetroGPU's `docs/g400-warp.md`, `docs/g200-warp.md`). At exit a
    `DGL-WARP tris= failures= kicks= ring= resets= timeouts= seqs=` line counts its triangles, failures and DMA
    transfers. A failure is a start that read no busy bits, which sends the rest to the CPU, or a DMA stream that
    stopped: for a second, or for 100 ms with the drawing engine busy (a stall: `DGL_WARPSTALL_MS=n` sets the 100;
    1000 or more leaves the second alone, as before 2026-12-29). Then the engine is reset, the next start loads the
    pipe and the WARPs go on. It says what the rings were (1 cached, PCI;
    2 write-combining, PCI; 3 write-combining fetched by AGP; 4 more in an XMS block; 14 and 15 write-through in an
    XMS block, by PCI and by AGP, GLOS 2.45's on a CPU without the PAT, with `wc=2`; and their size), and counts the
    engine's resets and timed-out waits, and the strips and fans sent whole (all / with two textures). `resets=1` is
    the soft reset before the WARPs' first load, taken on purpose (RetroGPU's `docs/g400-warp.md`, "On silicon": the
    third load). Each failure or timeout adds two resets, its own and the next start's load, so a healthy run has
    `resets = 1 + 2 x (failures + timeouts)`. `DGL_WARPDMA=0` sends the WARP's vertices by the CPU through
    the DMA window instead of the DMA command stream. In a GLOS window the CPU sets every triangle up, as with
    `DGL_WARP=0`: work left in the stream's list when GLOS takes the engine back would run after GLOS's own
    drawing, and the WARP fed by the CPU was slower than the CPU's setup on bench-g400 (and stalled DOSBench's
    scenes until GLOS's GPU watchdog ended them).
  - `DGL_AGP=0` keeps the DMA rings cached and fetched by PCI under GLOS too, which otherwise makes them
    write-combining (GLOS's DRAW CACHE call) and turns AGP on, at the fastest rate the card and the bridge both have,
    but 1x on an Intel 440BX (its 2x corrupted the WARPs on bench-g400's IBM 300PL: RetroGPU's `docs/g400-warp.md`);
    `DGL_AGP=1` or `2` caps the rate at 1x or 2x (`2` gives a 440BX 2x again). `DGL-WARP`'s `agp=` is the rate used. The G200 keeps cached rings and PCI unless `DGL_AGP=1` or `2`
    asks (its AGP drew nothing on the real card: RetroGPU's `docs/g200-warp.md`). `DGL_RING=bytes` (256 KB) and `DGL_KICK=bytes` (6 KB of
    vertices between kicks) tune the rings.
  - **The G400's clocks.** The BIOS starts a G400 at its PInS block's first clock record (system PLL 164.7 MHz on
    bench-g400). Matrox's own driver runs it on the second (252 MHz), about half as fast again in the engine and
    the memory, with identical pixels: GLQuake demo1 at 640x480 went from 45.6 to 56.7 fps.
    - Without GLOS, the Matrox device raises them at the screen's open and puts the BIOS's back at its close
      (RetroGPU's `hal/src/clocks.c`), printing `DGL-CLOCKS raised: ...`.
    - Under GLOS, GLOS owns them: it raises them for its whole run.
    - Only a card whose PInS and running clocks are the ones seen on bench-g400 is touched.
    - `DGL_CLOCKS=0` leaves the BIOS's clocks alone. `DGL_CLOCKS=2` raises them under GLOS too: a test of the
      device's path.
    - Profiling builds' `DGL-PWAIT` lines time the waits for the card by cause, and `DGL-PRUN` lines count the DMA
      list's vertex runs and registers. See `docs/g4path.md`.
  - `DGL_LOG=path` also appends DOS-GL's log lines (`DGL-STAT` and the rest) to that file, for a PC whose COM1
    nobody reads. Each line is flushed as it is written.
  - `DGL_POLYCLIP=0` clips a GL_POLYGON that crosses the near plane or the guard band triangle by triangle, as
    before. By default it is clipped once, whole, as Mesa does; fans and strips always go triangle by triangle.
  - `DGL_WARPCACHE=0` loads the G400's and G450's WARP pipes into their instruction memories, as before, with a soft
    reset at each switch between one and two textures. By default they run from memory, as Linux's DRM runs them: a
    switch is register writes in the DMA stream, with no load, no reset and no wait. See `docs/g4path.md` (W).
    `DGL_WARPDRAIN=1` (an experiment for bench A's Duke stalls: RetroGPU's `docs/g400-warp.md`) waits for the engine
    to go idle before each such switch, either way, still with no load and no reset.
  - `DGL_ABLATE=n` is a diagnosis switch only: the frames are wrong on purpose. Each value switches off one layer,
    and the frame time saved is that layer's cost:
    - `1`: nothing is sent to the card;
    - `2`: the fast path returns at once;
    - `4`: `glEnd` returns at once;
    - `8`: `glVertex` and `glEnd` do nothing.
  - `DGL_FAST=0` turns off the fast path: triangles from vertex arrays, immediate mode and display lists straight
    to the WARP (no texture matrix, polygon offset or remapped unit; two textures on the G400 and G450 when unit 1
    has its own), each vertex transformed and projected once.
    On it, a fan, polygon or strip of 5 to 64 vertices goes as one sequence of the WARPs' (each vertex once in the
    DMA stream) when all of its triangles would be drawn; `DGL_SEQ=0` sends triangles instead (1 fans and polygons,
    2 strips, 4 flat polygons; 7 by default). `DGL-PRIMS ... seqs=` counts them.
  - `DGL_TEXHEAP_KB=n` caps the texture heap (to test eviction, or to
    behave like a card with less memory).
  - Picture quality for programs that don't ask for it (`docs/dx7.md`, X1): `DGL_TRILINEAR=1` draws every
    mipmapped texture `GL_LINEAR_MIPMAP_LINEAR`; `DGL_ANISO=n` filters every texture at least n:1 anisotropically
    where the card can (16: the software renderer, the R100 Radeons, the X1650 Pro and the 7600 GT; `DGL_ANISO_HQ=1`
    adds the X1650 Pro's high-quality mode, sharper and slower); `DGL_LODBIAS=x` adds x to every texture unit's
    level-of-detail bias (negative: sharper; within the card's range: the R100 Radeons' -1 to +1, the X1650 Pro's and
    the 7600 GT's -15 to +15). `glGet` still reports what the program set.
  - `DGL_SNAP=100,250` writes the frames shown by those swaps to
    `DGL_SNAPDIR` (default `C:\OUT`) as `F00100.PPM`...; a timedemo draws
    every frame, so these are the same pictures on every card and run.
    `dglSnapshot(path)` does the same on demand.
  - For the silicon experiments (`docs/silicon-experiments.md`), on the
    G400/G450 only: `DGL_COMBINER=1` draws single textures through the
    texture-stage combiner (as Mesa does) instead of the legacy modulate,
    and `DGL_TC2_EXTRA=8000` (hex) ORs those bits into every TEXCTL2.
  - `DGL_ZOOM=1` shows the half-size modes zoomed instead of scaled;
    `DGL_PRESENT=force` takes the scaled path even for the BIOS's own sizes
    (a test switch); `DGL_SCALE_FILTER=bilinear` smooths scaled modes.
  - `DGL_GUARD_PX=n` (at most 2000, the default) clips triangles whose
    screen coordinates reach more than n pixels from the viewport's centre.
    A smaller band clips more, but keeps the edges and texture gradients the
    setup computes shorter. At 800 no conformance frame changed in 86Box, so
    this is kept for silicon, where precision may differ.
  - The first 16 GL errors are logged as `DGL-GLERR <code> at <address>`
    (the address is inside the GL function that raised it; look it up in
    the program's link map).

## Is an environment drawn exactly? (GL_DGL_texture_env_exact)

Every card's combiner draws some of GL's texture environments as GL defines them and others only nearly, and a
DGL-WARN line says which once a run. A program can ask before it draws instead (2026-12-16; `GL_DGL_texture_env_exact`
in `GL_EXTENSIONS` on every card, the token in `<GL/glext.h>`):

```
GLint exact = 1;
if (strstr((const char *)glGetString(GL_EXTENSIONS), "GL_DGL_texture_env_exact "))
    glGetTexEnviv(GL_TEXTURE_ENV, GL_DGL_TEXTURE_ENV_EXACT, &exact);   /* (or glGetTexEnvfv) */
if (!exact)
    ... another form of the look, or a simpler one ...
```

1 means this back end on this card draws the active unit's environment, as now set, exactly; 0 that it draws an
approximation (the one its DGL-WARN line names). The answer covers the unit's mode, combine functions, sources,
operands, scales and colour, on the texture bound to it (its base format matters: GL 1.3's table differs for alpha,
luminance and intensity textures; RGBA with none bound), and the other unit as it is: on some cards the two units
share one constant colour, or a scale on one lands on the other's result, so set both units, then ask (a unit that is
off is answered as if it were on). Blending, fog and the alpha test are not part of it: a card may approximate those on
their own. The token is DOS-GL's own (0x1DD00, in no registry: DOS-GL keeps 0x1DD00 to 0x1DD0F); a name of that block
that isn't one is `GL_INVALID_ENUM`. Each back end answers through its combine builder's own decision
(`gl/src/backend/backend.h`'s `env_exact`); conformance t86 draws eleven environments and compares every one a card
calls exact with Mesa's.

| Card (back end) | Exact | Approximated (answer 0) |
|---|---|---|
| Software renderer, R300/R400/R500 Radeons (r300), GeForce FX/6/7 (nv30) | every environment GL defines | nothing (no hook: a fragment program each) |
| Radeon 7000-9250 (radeon) | every environment and combine function | dot3 at a scale of 2 or 4; DOT3_RGBA on the R100 (its alpha) |
| GeForce 2 and Quadro2 (nv10) | every environment and combine function | DOT3_RGBA with both units textured |
| G400, G450, G550 (mga) | a stage of the unit's own texture and one other source: REPLACE, MODULATE x1/x2/x4, ADD, ADD_SIGNED and SUBTRACT x1/x2, by colour or alpha, inverted or not (by `PRIMARY_COLOR`'s alpha too); GL 1.1's modes with two textures, and alone MODULATE, ADD, DECAL of a texture with alpha, REPLACE of a texture with colour and alpha; GL_BLEND with black | INTERPOLATE (GLOS Bench's boats' mix by the vertex's alpha), CONSTANT, two sources other than the texture, x4 on an add, GL_BLEND with a colour; with one texture REPLACE of an RGB, luminance or alpha texture and DECAL of an RGB one (TEXCTL's replace: the texel's alpha, an alpha texture's white, where GL takes the fragment's) |
| G200, G100 (mga) | MODULATE, REPLACE of a texture with colour and alpha | REPLACE of an RGB, luminance or alpha texture and DECAL (the texel's alpha; the G100's DECAL the texel), GL_BLEND (as MODULATE) |
| Rage 128 (rage) | GL 1.1/1.3's modes by family (GL_BLEND on a Pro or Pro Ultra); combines of the texel, its alpha or the constant colour (either inverted) with the vertex's, the previous unit's or the constant colour or alpha: REPLACE, MODULATE x1/x2/x4, ADD, ADD_SIGNED x1/x2; INTERPOLATE by the texel's alpha, the texel's colour (Pro) or the vertex's alpha | SUBTRACT, the alpha's INTERPOLATE, other INTERPOLATE weights, scales the function lacks, two textures or two vertex colours, an inverted vertex colour, `PRIMARY_COLOR` on unit 1, GL_BLEND of an intensity texture, two different constant colours |
| TNT/TNT2 (riva) | every mode by family, every combine function | SUBTRACT, ADD_SIGNED x4, two different constant colours |
| Savage4 (savage) | every mode by family (GL_BLEND with a colour on unit 0 alone), REPLACE, MODULATE, ADD, ADD_SIGNED and SUBTRACT, INTERPOLATE by an alpha, scales on the last unit | INTERPOLATE by a colour, the alpha's ADD_SIGNED and INTERPOLATE by one less, a scale on unit 0 under unit 1, GL_BLEND with a colour on unit 1 or with two textures, two different constant colours |
| Permedia 2 (3dlabs) | MODULATE, DECAL, REPLACE of a texture with colour and alpha | GL_BLEND; REPLACE of an RGB or luminance texture (its alpha 1, not the fragment's) or an alpha texture (its white) |
| SiS 6326 (sis) | MODULATE, REPLACE, DECAL, GL_BLEND of luminance textures (and of alpha ones) | GL_BLEND of a colour texture |
| ViRGE (s3) | REPLACE; MODULATE, DECAL and GL_BLEND with black of an opaque texture (RGB or luminance, or every texel's alpha 1 in the copy it draws; GL_BLEND's with colour); DECAL of a texture with alpha where nothing blends, fogs or alpha-tests (two passes) | MODULATE and GL_BLEND of a texture with alpha (the fragment's alpha the texel's alone, not times the vertex's); DECAL of a texture with alpha while blending, fog or the alpha test is on (the texel alone); GL_BLEND with a colour, or of an alpha or intensity texture |

The Rage 128's, TNT2's and Savage4's answers rest on their back ends' combiner words (host tests `test_r128env`,
`test_tnt2env`, `test_savageenv`); some of the words they now use are not yet proven on the cards (`gl/docs/dx7.md`,
"Texture environments drawn exactly").

## Resolutions

The Matrox BIOSes offer 16-bit 640x480, 800x600, 1024x768 and 1280x1024
(1600x1200 only where the BIOS lists it). DOS-GL shows the other sizes in a
larger BIOS mode, as the HAL's mode planner decides:

| Size | Shown in | How (`DGLDeviceInfo.fit`) |
|---|---|---|
| 320x240, 400x300, 512x384, 640x512 | 640x480, 800x600, 1024x768, 1280x1024 | `integer`: exactly 2x; with `DGL_ZOOM=1`, `zoom`: the chip doubles lines and pixels |
| 320x200 | 640x480 | `fill`: stretched to 4:3, as a CRT showed it |
| the BIOS's own sizes | the same | `native` |

A scaled mode draws into a render buffer; each `dglSwapBuffers` scales it
into the hidden display buffer with the drawing engine (nearest filtering,
or `DGLConfig.scale_filter = 2` / `DGL_SCALE_FILTER=bilinear`) and flips.
The scaling is part of every frame's time (`DGLStats.present_us`, DGL-STAT
`present_ms`). `glReadPixels` and snapshots read the render buffer.
Single-buffered programs, and drawing to `GL_FRONT`, are shown at
`glFlush`/`glFinish`. A zoomed mode draws into the display buffers and costs
nothing extra; it stays opt-in until the bench confirms it on each card.
`DGLMode` says which modes are `scaled` or `zoomed` and their
`display_width`/`display_height`; after `dglInit`, `DGLDeviceInfo` gives
the display mode and where the picture lands in it.

`dglInit` sets the mode, probes VRAM and only then checks the buffers fit,
so a BIOS that under-reports memory (Matrox's G200 BIOS says 2 MB of 8) no
longer blocks the larger modes; `DGL_VRAM_KB` states the size for
`dglEnumModes`' advice before the first `dglInit`.

## What differs from full OpenGL 1.1

| Area | Behaviour |
|---|---|
| Colour | RGB565 only, dithered; `GL_ALPHA_BITS` is 0 (destination alpha reads as 1) |
| API | Every OpenGL 1.1 function links. Those DOS-GL does not implement (evaluators, feedback, selection, pixel maps, lighting state...) are stubs that log `DGL-STUB glName` once, count the call in `DGLStats.stub_calls` and return zero; the list is generated at build time (`build/gen/stubs.c`, from `src/gl/gl11.api`) |
| Textures | Power-of-two sizes; stored as RGB565, ARGB1555 or ARGB4444 chosen from the texels' alpha after the internal format has been applied (`GL_RGB` drops alpha, luminance and intensity come from red, `GL_ALPHA` keeps only alpha, `GL_RGB5_A1` never gets ARGB4444; sized formats are otherwise hints). Luminance textures keep exact greys in RGB565. Textures smaller than 8 texels are widened to 8 |
| Texture memory | Whole uploads never wait for the engine: a texture drawn since the last swap is rewritten into a new block (the old one is freed at the next swap). `glTexSubImage2D` writes just the rectangle when it can. It goes through the drawing engine (ILOAD), in order with the draws, when the texture level is at least 32 texels wide (64 for 8-bit textures), except on a G400 or G450 drawing through the WARPs. There an ILOAD must first wait for the WARPs to finish, and CPU writes were faster on bench-g400: GLQuake's demo1 ran at 39.3 fps against 35.9 (33.0 against 31.6 with `-mtex`). Otherwise the CPU writes it. If queued draws may still read the texture, the CPU writes into a new block and the engine copies the rest of the texture there from the old block, queued behind those draws; the old block is freed at the next swap. That needs the rectangle's rows whole, or its level's rows a multiple of 64 bytes (32 texels, 64 for 8-bit textures). Failing that, the CPU waits for the engine first when the rectangle is at most a quarter of the texture, and re-uploads the whole texture into a new block when it is larger. `DGL_ILOAD=0` makes the CPU write every rectangle; `DGL_ILOAD=1` uses ILOAD on a G400 or G450 too; `DGL_TEXMOVE=0` waits for the engine instead of moving. When VRAM runs out, the least recently drawn textures are evicted and re-uploaded from DOS-GL's copies when next used; `GL_OUT_OF_MEMORY` only when one texture cannot fit at all |
| Texture environment | `GL_MODULATE` and `GL_REPLACE` everywhere. `GL_DECAL`: on RGB textures as `GL_REPLACE`; on textures with alpha a blend by texel alpha (the G400/G450's combiner, the G200's decal blend). `GL_BLEND` with a black environment colour on the G400/G450 (the combiner); with any other colour, or on the G200, it is drawn as `GL_MODULATE` (logged once). On the G400/G450 also `GL_ADD` (GL 1.3) and `GL_COMBINE_ARB` |
| Combine | `GL_ARB_texture_env_combine` (and the EXT name) on the G400/G450, as far as the combiner goes: each stage takes its own texture and one other source (`GL_PRIMARY_COLOR_ARB`, `GL_PREVIOUS_ARB`), as colour or alpha, inverted or not, into `GL_REPLACE`, `GL_MODULATE` (`GL_RGB_SCALE_ARB`/`GL_ALPHA_SCALE` 2 and 4), `GL_ADD`, `GL_ADD_SIGNED_ARB` and `GL_SUBTRACT_ARB` (scale 1 or 2). `GL_INTERPOLATE_ARB`, `GL_CONSTANT_ARB`, two sources other than the texture, and scale 4 on the adder are drawn as `GL_MODULATE` (logged once). The combiner's multiplies lose a little precision: unit 1's x2 and x4 come out a few levels darker than Mesa (conformance t25). Not on the G200 (one unit, no combiner): `GL_COMBINE_ARB` is `GL_INVALID_ENUM` there |
| Buffer objects | `GL_ARB_vertex_buffer_object` everywhere: buffers live in system memory (DOS-GL transforms on the CPU), so with a buffer bound the `gl*Pointer` pointers and `glDrawElements` indices are offsets into it; `glMapBufferARB` returns the memory itself. The GL 1.5 names (`glBindBuffer`...) reach the same functions through `dglGetProcAddress`, as `glDrawRangeElements` reaches `GL_EXT_draw_range_elements`'s. Their use is the renderers' faster paths: Xash3D's `gl_vbo 1` draws world lightmaps in the G400/G450's second texture unit (one pass instead of two) |
| Multitexture | `GL_ARB_multitexture` (and `GL_SGIS_multitexture`'s names) with two units on the G400 and G450, drawn in one pass with the chip's two texture maps and its combiner; each unit has its own binding, environment, texture matrix, current coordinates and client array. The G200 has one unit (`GL_MAX_TEXTURE_UNITS_ARB` is 1) and does not advertise the extensions: programs draw two passes, as GLQuake and Quake 2 do |
| `GL_CLAMP` | Clamps to the edge texel (as the hardware does), the same as `GL_CLAMP_TO_EDGE`; GL 1.1 would blend edge texels with the border colour under linear filtering. Border colours are stored, never drawn |
| Mipmaps | Up to 5 levels in a window starting at level 0 (levels at least 8x8); the chip picks the level per pixel and rounds it |
| Fog | Per-vertex factor, interpolated linearly across the screen; on the Matrox cards a triangle whose fog varies by more than 12 levels is cut along lines of equal eye distance into slabs of at most 12 levels each (exact along each cut) |
| Lighting, accumulation | Not implemented (normals accepted and ignored) |
| Stencil | 8 bits at 32-bit colour on the G400 to G550 (Z24 with stencil, X5a.3), the Rage 128 and the Radeon, and the software renderer; elsewhere none (`GL_STENCIL_BITS` 0; the NV cards' back ends draw one at 32 bits, but their device doesn't report it yet): the stencil state is kept and the test always passes, as GL specifies for a zero-bit buffer |
| Colour buffers | `glDrawBuffer` and `glReadBuffer` choose the front or back buffer; `GL_FRONT_AND_BACK` draws into the back buffer only |
| Depth reads | `glReadPixels` of `GL_DEPTH_COMPONENT` (as `GL_FLOAT`, `GL_UNSIGNED_INT`, `GL_UNSIGNED_SHORT` or `GL_UNSIGNED_BYTE`) reads the window's depth buffer as it holds it, once the engine has drawn everything queued: Z16, Z24's top 24 bits (the G400 to G550 at 32 bits) or the G200's Z32 (conformance t80). The CPU reads each value from VRAM: a few pixels a frame (a light flare's test, as Return to Castle Wolfenstein's) cost little, a whole frame much. Also on the software renderer and the nv30 and r300 back ends (`gl/docs/dx9.md`); elsewhere `GL_INVALID_OPERATION` |
| Polygon offset | `GL_POLYGON_OFFSET_FILL` only (point and line offset are accepted and ignored) |
| Display lists | `GL_COMPILE` and `GL_COMPILE_AND_EXECUTE` capture draw calls and immediate-mode blocks only; other calls made while compiling take effect immediately; no nesting |
| Polygon mode | Fill only |
| Lines and points | Screen-space quads of the line width and point size |
| Paletted textures | `GL_EXT_paletted_texture` and `GL_EXT_shared_texture_palette`: `GL_COLOR_INDEX*_EXT` textures keep their 8-bit indices. On the G200, textures using the shared palette while it is opaque are stored as 8-bit indices and read through the chip's lookup table (half the VRAM; a palette change reloads the table). Otherwise they are expanded through the palette (shared or their own) into the 16-bit formats when they go to VRAM, and a palette change re-uploads the textures that use it when next drawn. `DGL_TLUT=1` uses the lookup table on the G400/G450 too (the G400 specification says to expand 8-bit textures; untested on silicon), `DGL_TLUT=0` never. Indices go only into colour-index textures (no pixel maps) |
| Extensions | `GL_EXT_bgra`, `GL_EXT_texture_edge_clamp`, `GL_SGIS_texture_edge_clamp`, `GL_EXT_paletted_texture`, `GL_EXT_shared_texture_palette`, `GL_ARB_vertex_buffer_object`, `GL_EXT_draw_range_elements`, `GL_DGL_texture_env_exact` (above); on the G400/G450 also `GL_ARB_multitexture`, `GL_SGIS_multitexture`, `GL_ARB_texture_env_combine` and `GL_EXT_texture_env_combine`. `dglGetProcAddress` also answers to the core names of the multitexture, buffer and draw-range functions. Prototypes in `GL/glext.h` with `GL_GLEXT_PROTOTYPES` |
