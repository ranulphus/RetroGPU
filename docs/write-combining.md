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
   - `WCSET` makes the frame buffer write-combining until a reset; `/FORCE` for a card not yet checked; `/OFF`
     takes its range away; `/LIST` prints the CPU's ranges.
   - It finds the frame buffer by VBE 2.0 (the first mode with a linear frame buffer, and the card's memory size),
     then the PCI display controller that has it in a BAR.
3. **Both Radeons' transform engine is on only where write-combining is known**
   (`gl/src/backend/radeon/backend.c`, `dgl_radeon_tnl_active`).
   - Known means: DOS-GL set it or found it set (`sys_wc_state`), or GLOS runs the program. GLOS's automatic list
     has the 7500 since 2026-11-24 and the 9200 since GLOS main 64700d3a.
   - Otherwise the CPU transforms, and `DGL-INFO the transform engine off` says why. `DGL_TNL=1` turns the engine on
     anyway (WCSET's range can't be seen from ring 3); `DGL_TNL=0` keeps it off.
   - GLOS is adding a query (`GLOS_CACHE_QUERY`, API 2.19) so that a program can know for sure. Until then GLOS
     running the program counts as known.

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
- Only cards already checked with write-combining get it by default: GLOS's list (the Matrox G-series, TNT, TNT2,
  NV11, NV34, NV43, G73, Rage 128 Pro, Radeon 7000/7500/X550/9200, Trio3D, Savage4).
  - The X700, X1650 Pro, ViRGE/DX and any card under the VBE software renderer need `DGL_WC=1` (Glide: `wc=2`,
    WCSET: `/FORCE`). `DGL_WC=0` (Glide: `wc=0`) never sets one.
  - A range found there already is used whatever the card.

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

**Owed:** real hardware under plain DOS, with the owner's OK for each bench (they boot GLOS by default): the write
rate with and without, DOS-GL's and Glide's conformance with it on, and the 9200's engine gate on the P3.
