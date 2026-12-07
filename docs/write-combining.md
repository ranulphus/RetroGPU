# Write-combining under plain DOS

The CPU writes to a video card's memory one bus cycle per store unless that memory is write-combining: then stores
gather in the CPU's write-combining buffers and go out as bursts. Under GLOS the kernel sets this up for the cards on
its list (`[display] write_combining = auto`, GLOS's `kernel/core/config.c`). Under plain DOS nothing did until
2026-12-07, when the owner chose all three parts of the proposal below. Write-combining is set by an MTRR, a CPU
register that only ring-0 code can write.

| Card | Uncached | Write-combining | Source |
|---|---|---|---|
| Radeon 9200, DOS-GL's engine path, a 300-index draw | 50 µs of CPU | 12 µs | `docs/radeon.md` (DTCL2) |
| Radeon 9200, Fifth Wheel FW1 on the engine | 29.4 fps | 80.7 fps | the same |
| Savage4, the CPU's writes | 65.5 MB/s | 190.5 MB/s | `docs/savage.md` |
| GeForce 6200, GLQuake demo1 640x480 | 68.5 fps | 191.1 fps | GLOS's list's notes |

## The three parts

1. **The HAL sets it itself where the program runs at ring 0** (`hal/src/mtrr_fb.c`, `sys_wc_fb` in `mga/sys.h`).
   - Each card's frame-buffer mapping calls it (`pci.c`, `r128/chip.c`, `savage/chip.c`, `virge/chip.c`,
     `radeon/chip.c`, `tnt2/tnt2.c`, `rg/vbe_soft.c`).
   - **DOS-GL:** under CWSDPR0, CWSDPMI's ring-0 variant (rename `CWSDPR0.EXE` to `CWSDPMI.EXE` beside the
     program). CWSDPR0 maps physical memory with PCD alone (its `paging.c`): UC- by the PAT, so the MTRR's type
     applies (SDM 11.5.2.2).
   - **Glide's runtime:** under DOS/4GW without a memory manager. DOS/4GW then runs the game at ring 0 without
     paging (Loop A's bf6: CS's RPL 0, CR3 0, DPMI 0800h's address the physical one), so the MTRR alone decides.
   - Under CWSDPMI, EMM386 (VCPI), GLOS or Windows the program is at ring 3 and nothing is tried.
   - The range is given back at exit: `atexit` in DOS-GL, `grGlideShutdown` and the exit hook in Glide; a window
     opened again sets it again.
2. **WCSET.COM** (`tools/dos/wcset.c`), for setups that stay on CWSDPMI: run from AUTOEXEC.BAT before any memory
   manager. It refuses in virtual-8086 mode.
   - `WCSET` makes the frame buffer write-combining until a reset; `/FORCE` for a card known not to take it; `/OFF`
     takes its range away; `/LIST` prints the CPU's ranges.
   - It finds the frame buffer by VBE 2.0 (the first mode with a linear frame buffer, and the card's memory size),
     then the PCI display controller that has it in a BAR.
3. **Both Radeons' transform engine is on only where write-combining is known**
   (`gl/src/backend/radeon/backend.c`, `dgl_radeon_tnl_active`).
   - Known means: DOS-GL set it or found it set (`sys_wc_state`), or GLOS runs the program. GLOS's automatic list
     has the 7500 since 2026-11-24 and the 9200 since GLOS main 64700d3a.
   - Otherwise the CPU transforms, and `DGL-INFO the transform engine off` says why. `DGL_TNL=1` turns the engine on
     anyway (WCSET's range can't be seen from ring 3); `DGL_TNL=0` keeps it off.
   - Under GLOS 2.19 or later DOS-GL asks (DRAW CACHE's `GLOS_CACHE_QUERY`, GLOS main 6688f24b) about the engine's
     own vertex area, put at the bottom of the heap when a context starts. It doesn't ask about the whole card:
     GLOS's automatic range can be the first 32 MB of a larger one. Write-combining: the engine on. Uncached or partly:
     off, with a `DGL-INFO` line. A GLOS before 2.19 refuses the question, and then its list is taken as covering
     the card (true of both Radeons with the engine).

## The rules (`hal/src/mtrr.c`, after GLOS's `kernel/arch/mtrr.c`)

- A range the BIOS set is never changed: a spare one is taken. None spare: nothing is done.
- If another range covers any of the frame buffer, nothing is done, unless that range is write-combining and covers
  all of it (then "already"). Overlapping types are UC over WC, and WC over WB is undefined (SDM 11.11.4.1).
- A range whose mask has holes stops it too: nothing is risked.
- The range is a power of two of at least 64 KB, aligned to its size: the card's memory rounded up, then down to
  what its address is aligned to.
- Masks are written to the address width a BIOS range shows, else CPUID 0x80000008's, else 36 bits.
- The change follows the SDM's procedure (11.11.7.2): interrupts off, caching off, caches written back, TLB
  flushed, MTRRs off around the write; then read back, and undone if the CPU didn't keep it.
- **Every card's frame buffer gets it by default** (D6-G, the owner's revised D6, 2026-12-07: "is there ever any
  reason for us not to have write-combining on?"), but a card known not to take it (`mtrr_card_known_bad`: none
  yet). The range is the frame buffer alone: each caller passes its size, never a register BAR (the S3 cards'
  registers at BAR 0 + 16 MB stay outside). Until then only a checked list had it (GLOS's: the Matrox G-series, TNT,
  TNT2, NV11, NV34, NV43, G73, Rage 128 Pro, Radeon 7000/7500/X550/9200, Trio3D, Savage4).
  - The reasons left for none: a CPU without MTRRs (the 486, the Pentium MMX); a range the BIOS's overlaps or no
    spare one; `DGL_WC=0` (Glide: `wc=0`). A known-bad card takes it only with `DGL_WC=1` (Glide `wc=2`, WCSET
    `/FORCE`).
  - Old DOS games are not touched by it: they draw through the VGA window at A0000h, which stays uncached; a game
    that builds commands in a card's memory and starts its engine without flushing (a few native-3D titles) would
    want a per-program switch, not a default off.
  - A range found there already is used whatever the card.
  - GLOS's own `write_combining = auto` is GLOS's; it was told of the change.

## What says what

- `DGL-WC on d0000000 32768 KB (set at ring 0, given back at exit)`, or `(already: WCSET.COM's or the BIOS's)`.
  `DGL-WC none: <why>` where it was tried and couldn't be. At ring 3 the line is in the debug build's log only.
- `MGL-WC ...` the same from Glide's runtime.

## Checked so far (Loop A, emulated; no bench yet)

86Box's Pentium II keeps the MTRRs as written but doesn't model their effect, so these show the logic, not the
speed.

| Machine | Check | Result |
|---|---|---|
| bf6 (Pentium II), G400 | WCSET, WCSET again, `/LIST`, `/OFF`, `/LIST` | range 1 set at d0000000 32 MB; "already"; spare again |
| bf6, G400 | DOS-GL conformance t07 under CWSDPR0, then `WCSET /LIST` | `DGL-WC on ... set`; t07 passed; range gone after exit |
| bf6, G400 | WCSET, then t07 under CWSDPR0 | `DGL-WC on ... already`; WCSET's range kept |
| bf6, G400 | t07 under CWSDPR0 with `DGL_WC=0` | `DGL-WC none: turned off` |
| bf6, G400 | Glide conformance t01/t05 under DOS/4GW, then `WCSET /LIST` | `MGL-WC on d0000000 16 MB`; both passed; range gone after exit |
| 486dx4 | WCSET; t07 under CWSDPR0 | "no MTRRs"; `DGL-WC none: no write-combining MTRRs` |

## Real hardware under plain DOS (the owner's OK for each bench, 2026-12-07)

Each bench booted DOS once (`dos` in `C:\GLOS\BOOTNEXT`, one line in AUTOEXEC.BAT's `:glos` section calling a batch
in `C:\TEST\WC` that deletes its flag first), ran everything from there with the results on disk, and rebooted into
GLOS; AUTOEXEC.BAT was put back byte for byte afterwards. DOS-GL's programs ran under CWSDPR0 (as `CWSDPMI.EXE` beside
them), Glide's under DOS/4GW. The conformance frames were judged afterwards by the runners' own comparison.

**The P3 (Pentium III, Win98's DOS, HIMEM only), the Radeon 9200 (128 MB at d0000000), 2026-12-07:**

- The BIOS's ranges: 0-128 MB and 128-192 MB write-back, six spare. DOS-GL took one for d0000000 128 MB and the
  ranges were as the BIOS left them after the run.
- DWC (the CPU's writes to the card's memory):

| | `DGL_WC=0` (uncached) | Write-combining (DOS-GL's own range) |
|---|---|---|
| Dwords | 13 MB/s | 76 MB/s |
| 16-bit stores | 6 MB/s | 76 MB/s |
| A 640x480x16 frame copied in | 46.8 ms | 11.0 ms |
| Read-back, the engine seeing the CPU's last writes | pass | pass |

- DOS-GL's conformance with it on (and the engine on, by the gate): 50/50 at 16 bits and 50/50 at 32.
- Fifth Wheel's FW1 (3,000 frames, 640x480):

| Run | Write-combining | The engine | fps |
|---|---|---|---|
| Default, FW's CPU path (`FW_ENGINE=0`) | set by DOS-GL | on (the gate) | 86.1 |
| Default, FW's engine path (400 m) | set by DOS-GL | on (the gate) | 100.1 |
| `DGL_WC=0` | off | off (the gate: `DGL-INFO the transform engine off`) | 56.9 |
| `DGL_WC=0 DGL_TNL=1` | off | forced on | 31.2 |
| `DGL_TNL=0` | set by DOS-GL | off | 57.2 |

- Glide didn't run there: the conformance program looks for the runtime in `C:\TEST` unless given
  `--glide=PATH` (the batch has it now).

**Bench E (Tualatin Pentium III, Win98's DOS, HIMEM only), the Savage4 (32 MB at e0000000), 2026-12-07:**

- The BIOS's ranges: 0-512 MB write-back, seven spare. DOS-GL took one for e0000000 32 MB; none left after.
- SPERF's memory test: 4 MB written at 66.5 MB/s with `DGL_WC=0`, 194.3 MB/s with DOS-GL's range (GLOS's own
  range, 2026-12-06: 65.5 and 190.5); read back exact both times.
- DOS-GL's conformance with it on: 50/50 at 16 bits and 50/50 at 32.
- Glide's conformance under DOS/4GW: 26/27 (t22, a capture device, as everywhere).
- Glide's runtime under DOS/4GW, CONFORM's probe (`CT_WCPROBE=1`, `glide/tests/conform/ct.c`) with its window
  open: ring 0, paging off, the runtime's range over e0000000 32 MB there, gone after the run. The CPU's writes through
  a write-only lock of the back buffer: 172.9 MB/s, against SPERF's 66.5 uncached and 194.3 with write-combining on
  the same card. (The runs meant to be without it set `MGAGLIDE=wc=0` last of several variables and drew exactly as
  the others: Win98's COMMAND.COM probably ran out of environment space; the comparison above is SPERF's.)
- Glide's replays under plain DOS told nothing: GTA's paced itself at 35.6 fps both ways (half the refresh, swaps
  waiting for the retrace on the Savage4 even with `--novsync`), and Screamer Rally's 66 MB trace didn't fit the
  memory DOS/4GW got (truncated).

**p4cuda (Pentium 4 HT, FreeDOS from GLOS's partition, no memory manager), the GeForce 7600 GT (256 MB at d0000000),
2026-12-07:**

- The way there: `glos reboot` to Ubuntu (its default), `sudo glos-boot` to GLOS's FreeDOS (FDCONFIG's entry 1),
  a one-shot line before AUTOEXEC.BAT's `:glosrun`; files in `C:\BENCH`. (MS-DOS 7.1 on its first partition loads
  EMM386, so not that one.) Its disk read clean by `fsck.fat -n` from Ubuntu first.
- The BIOS's ranges: 0-2 GB write-back, seven spare. DOS-GL and Glide each took one for d0000000 256 MB; none left after.
- Glide's runtime under DOS/4GW (ring 0, paging off), CONFORM's probe, twice each way: with `MGAGLIDE=wc=0` no range
  and the CPU's writes through the LFB at 21.2 MB/s; by default the runtime's range and 184.4 MB/s.
- DOS-GL's conformance with it on: 50/50 at 16 bits and 50/50 at 32. Glide's: 26/27 (t22), as under GLOS.
- Fifth Wheel's FW1, two boots (the second's figures within 0.2% of the first's where they repeat):

| FW1 (fps) | DOS-GL's CPU transform (`DGL_TNL=0`) | The 7600 GT's engine | FW's engine path (400 m) |
|---|---|---|---|
| Uncached (`DGL_WC=0`) | 83.1 | 97.5 | 135.4 |
| Write-combining (DOS-GL's range) | 225.6 | 365.0 | 548.7 |

  The engine is the faster either way here, so the 7600 GT's (D4/D5) stays outside the gate, which is the Radeons'
  alone: on the 9200 the engine uncached was half the CPU's speed (31.2 against 56.9).
