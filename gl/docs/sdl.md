# SDL3 on DOS-GL

SDL3 has had a DOS (DJGPP) port since April 2026: VESA/VGA video with
software rendering, an IRQ 1 keyboard, the INT 33h mouse, a gameport
joystick, Sound Blaster 16/Pro/2.0 audio and cooperative threads. It has no
OpenGL. DOS-GL carries a pinned SDL3 (`third_party/sdl`) and a patch series
(`tools/sdl/patches/`) that adds OpenGL windows through DOS-GL, so a game
can use SDL for input, sound, timing and files and DOS-GL for drawing, and
build the same source for Linux with desktop OpenGL.

## Building

```
make sdl                  # build/sdl/dos/{include/SDL3,lib/libSDL3.a}, patches applied
make sdl-host             # the same SDL for Linux: build/sdl/host (desktop GL builds)
make sdl-examples         # SDLINFO, SDLKEYS, SDLBEEP, SDLGL, SDLCRASH
make loopa-sdl CARD=g450  # the SDL checks in 86Box (tools/sdl/loopa.sh)
```

A program links SDL before DOS-GL:

```
i586-pc-msdosdjgpp-gcc ... -I<dosgl>/include -I<dosgl>/build/sdl/dos/include \
    -L<dosgl>/build/sdl/dos/lib -L<dosgl>/build/lib -lSDL3 -lGL -lm
```

It includes `<SDL3/SDL_main.h>` in the file with `main` (SDL's DOS startup
locks memory for its interrupt handlers and turns near pointers on, which
DOS-GL also uses), and `<GL/gl.h>` from DOS-GL, not SDL's `SDL_opengl.h`.
Ship `CWSDPMI.EXE` beside it. SDL's audio needs `BLASTER` (with `H` for an
SB16); without a Sound Blaster, `SDL_AUDIO_DRIVER=dummy` keeps
`SDL_Init(SDL_INIT_AUDIO)` working.

## OpenGL windows

```
SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16);
SDL_Window *w = SDL_CreateWindow("game", 640, 480, SDL_WINDOW_OPENGL);
SDL_GLContext c = SDL_GL_CreateContext(w);      /* dglInit: the mode is set here */
...
SDL_GL_SwapWindow(w);                           /* dglSwapBuffers */
...
SDL_GL_DestroyContext(c);                       /* dglShutdown: text mode */
SDL_DestroyWindow(w);
```

- The window's size picks the mode: any of DOS-GL's, including 320x200,
  320x240, 400x300, 512x384 and 640x512, which it draws scaled (or zoomed)
  into a larger BIOS mode. `SDL_GetFullscreenDisplayModes` lists each size
  at each colour depth DOS-GL draws it: RGB565, and XRGB8888 on the cards
  with 32-bit colour (the Matrox G200 to G550, TNT to Quadro2, Rage 128,
  Radeon); the ones only DOS-GL has are for OpenGL windows (a software
  window asking for one gets an error). A size DOS-GL lacks is rounded up
  to the smallest of its modes that holds it.
- The colour depth (patch 0013) is the program's GL sizes:
  `SDL_GL_BUFFER_SIZE` where it set one, else the colour sizes (not a
  fullscreen mode's format: SDL lists deeper modes first, so the closest
  mode to a size is its 32-bit one). SDL's defaults on DOS are DOS-GL's own 16-bit
  (`SDL_GL_RED_SIZE` 5, green 6, blue 5, alpha 0), so a program that sets
  none keeps 16-bit colour; eight bits a component (or any alpha) asks for
  32. `SDL_GL_DEPTH_SIZE` above 16 asks for a 24-bit depth buffer,
  `SDL_GL_STENCIL_SIZE` for a stencil. What the card can't draw comes as
  its closest (32-bit colour as 16, Z24 as Z16), a `DGL-WARN` line naming
  it, and `SDL_GL_GetAttribute` reads what was given; the hint
  `SDL_DOS_GL_EXACT=1` makes context creation fail instead.
- One OpenGL window and one context at a time. The size is fixed for the
  context's life: to change resolution, destroy the context and window
  and create them again (textures and display lists go with the context).
- `SDL_GL_SetSwapInterval(0)` turns vsync off (DOS-GL's default is on).
- `SDL_GL_GetProcAddress` returns every GL 1.1 function and DOS-GL's
  extensions. The limits are DOS-GL's (`docs/porting.md`): the colour
  depths above, power-of-two textures.
- SDL's OpenGL `SDL_Renderer` is not built (it needs GL functions DOS-GL
  lacks); `SDL_Renderer` on DOS stays software, in software windows.
- DOS-GL's environment switches (`DGL_STATS`, `DGL_SNAP`, `DGL_EXIT_AFTER`,
  ...) work as for any DOS-GL program.

## Threads, events and audio

SDL on DOS switches threads only when the running one yields: at
`SDL_PumpEvents`/`SDL_PollEvent` (with video initialised), `SDL_Delay`
(`SDL_Delay(0)` too), a contended mutex or semaphore, and the audio thread's
own wait. The Sound Blaster driver's ring holds four of the device's chunks
(4096 bytes each at 44.1 kHz stereo: about 90 ms), and only the audio thread
refills it. With patch 0006 it fills the whole ring in each of its turns
(stock SDL mixed one chunk, 23 ms, per turn), so a game must not go about
90 ms without a yield:

- pump events at the start of each frame, and again inside long stretches
  of work (every 10 ms or so: `SDL_PumpEvents` only queues events);
- `SDL_GL_SwapWindow` yields before the swap, and with DOS-GL 0.3 or later
  the bridge also yields while the swap waits for the drawing engine
  (`dglSetWaitHook`: about once a millisecond, and once before the retrace
  wait; `DGL-STAT hooks=`).

A frame of 37 ms of work with one yield in it keeps the ring full (the
`busy` test); stock SDL underran a third of its chunks there. The driver
counts underruns: with the audio log category at debug priority
(`SDL_SetLogPriority(SDL_LOG_CATEGORY_AUDIO, SDL_LOG_PRIORITY_DEBUG)`), closing
the device logs `SoundBlaster: U of N chunks underran`.

## Time

SDL's clock (`SDL_GetTicks`, `SDL_GetPerformanceCounter` at 10^9 a second,
`SDL_Delay`) is DOS-GL's (patch 0017, `dglTimeNS`, DOS-GL 1.11): the CPU's
time-stamp counter on a Pentium or later, its rate measured once when first
read (against the PIT, 110 to 170 ms; in a GLOS machine, whose virtual PIT
jitters, by the BIOS tick, about a second), uclock() on a 486;
`DGL_CLOCK=uclock`, `tsc` or `ticks` chooses, and `DGL_STATS` logs which
(`DGL-CLOCK`). Stock SDL read
uclock(), which latches and reads the PIT: under a virtual machine monitor
each of its three port accesses traps (in a GLOS machine they were most of
what a machine added to a game's run), and SDL and DOS-GL now time things by
the same clock.

`SDL_Delay` yields until its time is up. With more than a millisecond to go
it sleeps a millisecond (GLOS's `SLEEP` for a GLOS app, the BIOS's wait
otherwise, which GLOS's machines answer with a sleep too) only when every
other thread is waiting as well: in a delay, or an audio driver waiting for
room in its ring (`DOS_YieldIdle`). Stock SDL slept whenever more than a
millisecond remained, so a thread in `SDL_Delay` (the `dummy` audio driver's,
between buffers) held the game up a millisecond or two at each of its
yields: its event pump, DOS-GL's waits for the drawing engine.

## Under GLOS

Under GLOS (a graphical DOS whose DPMI host answers 0A00h "GLOS"), on a
desktop that can show OpenGL in a window (a Matrox card at 16 bits a
pixel: GLOS's `GLOS_MACHINE_GLWIN`), SDL picks its `glos` drivers (patches
0008 and 0009) before `vesa` and `soundblaster`, and the program becomes a
GLOS app. The drivers speak GLOS's API 2.0 (since 2026-11-12; DOS-GL's
windowed path does too: a program is all of one API), with their own copy
of the numbers and structures they use (`SDL_glos.h`):

- **Windows.** A window is a GLOS window of its size; "fullscreen" is a
  window of the mode's size (the desktop stays), and the mode list is the
  usual sizes that fit on the desktop. A software window's pixels are
  GLOS's, RGB565, presented by rectangle. An OpenGL window is DOS-GL's own
  (DOS-GL opens it at `SDL_GL_CreateContext`; `dglGetGlosWindow`), its
  size fixed for the context's life as on DOS.
- **Input** comes as GLOS events: keys (set 1 codes, through the same
  tables as the IRQ 1 driver), the mouse in the window's client area
  (relative mode from the moves between positions), focus, size, and close
  requests. The joystick is the gameport, as on DOS.
- **Audio** goes into GLOS's mixer, which has the Sound Blaster: a stream
  in pages shared with GLOS that the audio thread keeps full, yielding as
  the `soundblaster` driver does. The stream starts with a full ring
  (patch 0022): GLOS holds it from its opening until the program plays (a
  logical device not paused; nothing is written before) and the ring is
  full. Closing the device logs when it started and with how much queued,
  then `GLOS: U of N chunks underran` (the mixer's periods), in patch
  0005's form.
- **A fullscreen window** (`SDL_WINDOW_FULLSCREEN`) asks DOS-GL for a full-screen GLOS app (patch 0011,
  `DGL_GLOS_FULL`): no frame, the task bar gone while it has the focus, the desktop alive behind it and Alt+Tab
  working. At the desktop's size it fills the screen (and GLOS can show it straight from DOS-GL's buffers); a smaller
  one stays a framed window until GLOS can show a mode of its own for it. `DGL_GLOS_FULL=0` in the environment (a
  launcher's "play in a window") keeps it a framed window whatever the program asked (patch 0023); one too big for a
  frame is still shown full screen.

Elsewhere (plain DOS, an 8- or 32-bit desktop, GLOS without a Matrox card)
the same program takes the screen as before; under GLOS it then runs as a
session. `SDL_VIDEO_DRIVER=vesa` forces that, and so does DOS-GL's
`DGL_FULLSCREEN=1` (patch 0018): the `glos` driver stands aside for it, as
DOS-GL's own window path does. (Before 0018 the `glos` driver made such a
program an app first, and DOS-GL, asked for the screen, then found the
desktop's: under GLOS 2.29 on a Matrox desktop, `DGL-ERROR the linear
framebuffer at d0000000 could not be mapped` and an exit.) From GLOS's API 2.5 on
(patch 0010), its sound still goes into GLOS's mixer: the program is not
made a GLOS app, and the mixer keeps the card for it while it has a stream
open, so it plays on every card GLOS drives (its Crystal chips' WSS side, and
the virtual Sound Blaster's cards to come). Before 2.5, and on plain DOS, the
`soundblaster` driver has the card itself.

## Leaving the machine usable

`SDL_Quit` restores the keyboard, stops the Sound Blaster and puts the
video mode back. For programs that end any other way, patch 0003 makes SDL
stop the Sound Blaster (it would otherwise loop its DMA buffer until the
machine is reset) and unhook IRQ 1 on `exit()` and on a fatal signal. DOS-GL
restores text mode on the same paths; its fault handler runs first and
chains to SDL's.

## The patches

| Patch | What | Upstream |
|---|---|---|
| `0001-dos-opengl-through-dos-gl` | `SDL_DOS_DOSGL=ON` with `DOSGL_DIR`: OpenGL windows through DOS-GL (`src/video/dos/SDL_dosopengl.c`); DOS-GL's modes join the display's; SDL leaves the hardware alone while DOS-GL owns the screen | opt-in backend; offer on approval |
| `0002-dos-tls-init-once` | `SDL_SetTLS` cleared every thread's storage each call on DOS (so `SDL_GL_GetCurrentWindow` lost the window and every GL swap failed); thread 16 had none | bug fix |
| `0003-dos-cleanup-on-exit-and-crash` | stop the Sound Blaster and unhook IRQ 1 on `exit()` and fatal signals | bug fix |
| `0004-dos-joystick-four-axes` | read the gameport's third and fourth axes when present (4-axis sticks, wheels with pedals); calibrate around the rest position (the first move to an end was lost and set the centre there) | bug fix + feature |
| `0005-dos-audio-count-underruns` | the Sound Blaster IRQ handler counts the chunks it had to play as silence; logged (audio category, debug) when the device closes | diagnostics |
| `0006-dos-audio-fill-the-ring-before-yielding` | the audio thread yielded on every wait, so it mixed one chunk per turn and a game yielding once per 37 ms frame underran; it now fills the ring and yields when full, or after 10 ms without a yield (slow mixing must not starve the main thread) | bug fix |
| `0008-dos-glos-windows` | the `glos` video driver: windows, events and OpenGL through DOS-GL's GLOS window on a GLOS desktop (above); `vesa` stays for plain DOS | new backend |
| `0009-dos-glos-mixer` | the `glos` audio driver: a stream into GLOS's mixer; `soundblaster` stays for plain DOS | new backend |
| `0010-dos-glos-audio-in-sessions` | the `glos` audio driver also for a program that has the screen under GLOS (API 2.5): not made an app; the rate probe's stream closed only after the real one opens | backend change |
| `0011-dos-glos-fullscreen-apps` | a fullscreen OpenGL window under the `glos` video driver asks DOS-GL for a full-screen GLOS app (`DGL_GLOS_FULL`, DOS-GL API 1.8): no frame, the desktop alive behind it, Alt+Tab | backend change |
| `0017-dos-timer-dos-gl-clock-and-idle-sleeps` | the timer reads DOS-GL's clock (`dglTimeNS`: the TSC, no PIT reads) when built with DOS-GL 1.11 or later, uclock() otherwise; `SDL_Delay` sleeps only when every other thread waits too (the scheduler's `DOS_YieldIdle`, which the audio drivers' waits for room use), through GLOS's `SLEEP` for a GLOS app (above) | performance + DOS-GL backend |
| `0018-dos-glos-dgl-fullscreen-is-a-session` | `DGL_FULLSCREEN=1` keeps the `glos` drivers off (`GLOS_WindowsFromGlos`): the program takes the screen as a session through `vesa`, its sound in GLOS's mixer as a session's (0010), as DOS-GL's own `dgl_glos_want` and GLOS's docs have it; made an app first, it had DOS-GL refuse the desktop's screen and end | bug fix |
| `0020-dos-mouse-range-after-dos-gl-mode-set` | an OpenGL window's mouse range (INT 33h 07h, 08h) set after DOS-GL's mode set (`dglInit`), not at window creation: drivers that see the mode set (CuteMouse's INT 10h hook, 00h and 4F02h; GLOS's INT 33h) gave it 640x200, and warps below y=199 came back clamped (NFS II SE's menus); one helper, `DOSVESA_SetMouseRange`, for SDL's own mode sets too | bug fix |
| `0021-cpuinfo-no-cpuid-on-a-486` | `CPU_haveCPUID`'s ID-bit test wrote its answer through an `"=m"` output, so GCC dropped the `has_CPUID = 0` before it: on a CPU without CPUID (a 486) it returned stack garbage and SDL ran CPUID, a SIGILL at video init (`SDL_GetSIMDAlignment` from `SDL_CreateCursor`; bench C's ST 486DX4); now `"+m"`, and on DOS the first CPUID is tried with SIGILL and SIGSEGV caught. No CPUID: no extensions | bug fix |
| `0022-dos-glos-audio-start-with-a-full-ring` | the `glos` audio driver's stream starts once the program plays and its ring is full, held (`GLOS_PROP_STREAM_PAUSED`) from its opening: SDL3 wrote silence while PrBoom-plus kept its device paused through `I_InitGraphics`, the stream began with that silence, and PrBoom's start-up ran it dry (GLOS's `doom-underruns`, 1-2 underruns in about one run in two, 2026-12-16); the start and what was queued then are logged at close | bug fix |
| `0007-dos-audio-give-up-a-silent-card` | with BLASTER naming the wrong IRQ the card never asks for audio, the ring stays full and the program hung closing the device; once a full ring has not drained for a second, the driver logs why (an error: is the card on IRQ n?) and gives the device up, and the program carries on silent | bug fix |
| `0023-dos-glos-window-when-asked` | `DGL_GLOS_FULL=0` in the environment keeps a fullscreen SDL window a framed GLOS window (0011 not asked): a launcher's "play in a window" over a game that asks full screen itself (PrBoom-plus's `use_fullscreen`); a context too big for a frame is still shown full screen | backend change |

`tools/sdl/build.sh` applies them to a copy of the pinned source; the
submodule itself stays untouched. To move the pin: update the submodule,
rebuild, run `make loopa-sdl` on g200, g400 and g450.

## Tests

`tools/sdl/loopa.sh CARD [CHECK...]` (all by default; `SDL_MACHINE=486dx2`
runs them on run.py's i486DX2-66, which has no CPUID, with `CARD` vbe or g450pci):

| Check | What passes |
|---|---|
| `info` | SDL starts with video, audio and joystick; modes listed; the CPU features SDL found logged (none on a 486) |
| `keys` | keys typed in 86Box arrive through SDL; afterwards KEYWAIT reads one through the BIOS and VECCHK finds the interrupt vectors unchanged |
| `beep` | a tone through SDL's SB16 driver is in the recording (`--wav`); no chunk underran |
| `busy` | the same with the main thread yielding once every 37 ms (`SDLBEEP --busy 37`): no chunk underran (a WAV gap cannot show it: 86Box does not keep pace with the recorder) |
| `badirq` | `SDLBEEP` with BLASTER naming IRQ 7 for the SB16 on 5: the driver gives the device up and the program ends |
| `gl` | SDLGL's last frame equals TEXCUBE's (the same scene, DOS-GL directly), with SDL audio playing; the wait hook ran |
| `modes` | an OpenGL window, context, frames and snapshot in every mode SDL lists, destroyed and recreated in one run |
| `mouse` | under CuteMouse (`--mouse ps2`), SDLGL's warps in its 640x480 OpenGL window read back through SDL and INT 33h: to y=400, to the corner, and past it (kept at the corner) |
| `crash` | after a #UD with SDL's keyboard hooked and its SB playing: text mode, SBCHK finds the DMA stopped, VECCHK and KEYWAIT pass |
| `exit` | the same after DOS-GL's `DGL_EXIT_AFTER` calls `exit()` inside a swap |
| `joy` | the virtual joystick (86Box local patch 0105): four axes reach both ends, buttons go down and up |
