# Duke Nukem 3D on the benches

JFDuke3D's DOS port (`tools/duke3d`, the fork's `dos` branch; how it is built and checked: [testing.md](testing.md))
against the game it replaces, Duke Nukem 3D v1.5 for DOS, on four bench PCs. The owner's question (2026-12-08):
should the classic renderer be comparable to the original game running in DOS, and why did the GPU buy so little?

## Method

- **The demos:** the Atomic Edition's own demos 1-3 (E3L11, E4L11, E4L2), played as timedemos (one tic a frame, the
  frames not waiting for the clock), vsync off (`GLVsync 0`), no sound device. Our port: `tools/duke3d/bench.sh`,
  whose every run also checks the `DUKE-HASH` lines against Linux's and the player's place against v1.5's.
- **The original:** gamesrc-ver-recreation's DN3D15 (v1.5's source, rebuilt with Open Watcom 2.0, `-zp1`, DOS/4GW),
  timing itself with the C library's `clock()` from the demo's start to its end; the same GRP and demos.
- **Our port:** one DUKEDGL.EXE (fork `dcbc4183`, RetroGPU main 95efe8d, a clean build), the classic renderer in
  an 8-bit VESA mode with Ken Silverman's assembly loops, and Polymost on DOS-GL at 16 bits.
- **Where:** GLOS main on each PC, the jobs over its SSH (`tools/bench/run.py`); 2026-12-09.
- **The original's clock:** at IOPL 0 the Apogee library's `pushfd; cli ... popfd` leaves GLOS's virtual interrupt
  flag clear (POPFD at CPL 3 cannot set IF) until the next STI, so the timer's interrupts merge and DOS time runs
  slow: the first runs (2026-12-08) read 174.64 fps for demo 1 at 640x480 on bench-g400, three times its real rate.
  These runs use `run.py --direct` (GLOS's direct mode, IOPL 3); GLOS main 2c84f827 now learns direct mode for such a
  program by itself. The check: the job's time beyond the game's own is the same for all three demos (bench-g400 640:
  33.2 / 33.9 / 33.2 s; before, 54.0 / 33.7 / 28.1). Our port times itself by its own clock and was never affected.

## Frames a second

Demos 1 / 2 / 3.

| PC | CPU, card | Original v1.5 640x480 | Classic 640x480 | Polymost 640x480 | Original v1.5 320x200 | Classic 320x200 |
|---|---|---|---|---|---|---|
| bench-g400 | Pentium II 400, Matrox G400 | 55.3 / 58.1 / 61.2 | 59.3 / 58.7 / 68.1 | 81.5 / 88.3 / 91.3 | 116.4 / 119.0 / 119.3 | 136.7 / 130.6 / 140.6 |
| p3 | Pentium III 450, Radeon 9200 | 24.1 / 21.4 / 28.6 | owed | owed | 88.1 / owed / owed | owed |
| bench-e | Pentium III 1.13 GHz, S3 Savage4 | 68.3 / 61.8 / 70.6 | 118.3 / 114.6 / 130.2 | 115.0 / 123.0 / 131.5 | 248.7 / 248.8 / 255.0 | 278.0 / 254.4 / 282.9 |
| p4cuda | Pentium 4 3.06 GHz, GeForce 7600 GT | 58.1 / 45.9 / 71.6 | 174.6 / 168.1 / 186.4 | 471.8 / 478.5 / 502.6 | 166.9 / 173.5 / 179.1 | 199.5 / 191.0 / 204.6 |

The P3's other runs are owed: its SSH stopped taking connections after the fourth job (GLOS: its SSH thread's stack
runs short in the post-quantum key exchange; the fix is not yet in the P3's kernel).

- **The classic renderer** is the original's equal or better on the three PCs measured: the same engine and assembly
  loops, drawing into system memory, each frame copied to the card's linear frame buffer. The original's speed follows
  the card more than the CPU: at 640x480 the Pentium 4 is no faster than the Pentium II 400, and the P3 (a Pentium III
  450 with a Radeon 9200) reaches less than half the Pentium II's speed.
- **Polymost** on DOS-GL is the fastest on every PC with a fast enough card: up to 2.7 times the classic renderer on
  the 7600 GT. On the Savage4 it only matches the classic renderer: there the card's own drawing is the limit.

## Polymost's work in the fork

The GL 1.1 back end (`USE_OPENGL=11`) began CPU-bound: about 200 polygons a frame on demo 1, each its own draw with
its own state calls, each paying DOS-GL's checks. Three changes, in JFBuild's `polymost.c` and `polymosttex.c`:

1. **A state cache:** matrices, alpha test, fog, texture, blending and the depth mask set only when they change.
2. **World-pass batching:** the walls, floors and sprites of `drawrooms` queued and drawn by state (texture, blend,
   alpha, fog) as triangles with a colour array (`DUKE_NOBATCH=1` turns it off).
3. **The status bar's atlas:** its ~65 small tiles a frame copied (by `glGetTexImage`, at first use) into shared
   512x512 pages with one edge texel around each, and its draws merged in order (`DUKE_NOATLAS=1` turns it off).
   A frame's GL draws on demo 1 (86Box): 107 → 44.

Polymost 640x480 before them and now (demos 1 / 2 / 3; the Savage4's gain includes DOS-GL's own work on that card):

| PC | Before (2026-12-07) | Now |
|---|---|---|
| bench-g400 | 57.7 / 63.0 / 65.0 | 81.5 / 88.3 / 91.3 |
| bench-e | 93.0 / 95.9 / 101.8 | 115.0 / 123.0 / 131.5 |
| p4cuda | 300.8 / 284.2 / 321.9 | 471.8 / 478.5 / 502.6 |

`-dkprof` prints where a frame's time goes (`DUKE-PROF` lines: game, view, swap; the draws, texture changes and the
status bar's share).
