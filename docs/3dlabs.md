# The 3Dlabs Permedia 2 (Creative CT6610)

*The `3dlabs` family since the owner's rename of 2026-12-15 (`pm2` before it; `docs/families.md`). The names below are those of their time; where a person types an old one (`DGL_DEVICE`, a card class) it still works.*

The Tualatin bench (bench E) has had a Creative CT6610 since 2026-12-10, in place of the Savage4. It is a 3Dlabs
Permedia 2 made by TI (the TVP4020), with 4 MB of SGRAM on PCI. GLOS's own scan, read only on 2026-12-10, shows
`104c:3d07` rev 01 at 02:04.0, IRQ 10, BARs e6000000 / e5800000 / e5000000. It is the PC's only display card; native
GLOS leaves it to DOS (`keeper=dos`) and draws its desktop through VBE.

The plan is PM0 to PM6 on branch `pm2` (the SiS 6326 and Permedia 2 plan, 2026-12-11: one plan for both cards, the
SiS in the P3 on its own lane). It follows the Savage4's shape (docs/savage.md): a register layer of its own, a
device on `rg_device`, then DOS-GL's and Glide's back ends.

| Step | What | Exit |
|---|---|---|
| **PM0** | `PM2PROBE`: the read-only list (below) | the card's facts on this page |
| **PM1** | the layer (`hal/src/3dlabs`, `lib3dlabs.a`) and 2D: the FIFO and Sync, modes set by the layer itself (PM0: no linear VBE modes), ScreenBase, the RAMDAC's cursor; fills, packed copies, colour expansion, images; `PM2MODE` watched first, `PM2TWOD` at 8/16/32 bits; `PM2FLIP` and `PM2CURS` watched | the owner sees the mode and the text mode back; byte-exact against `tests/hal/sw2d.c`; flips and cursor right |
| **PM2** | 3D by register writes: `PM2TRI0`, `PM2TRI`, the localbuffer (Z16, Z15 + 1-bit stencil), the Delta unit, textures and the LUT, filters, wraps, MODULATE/DECAL/COPY, fog, every GLINT blend code, the chroma test | within DOS-GL's tolerances; the notes' open 3D questions settled here |
| **PM3** | the device (`hal/src/rg/3dlabs.c`) | RGDEV passes; GLOS's desktop and sessions on it |
| **PM4** | DOS-GL's back end (`gl/src/backend/3dlabs`) | conformance against OSMesa, approximations listed; GLQuake; GLBENCH's Canyon and Toy Town |
| **PM5** | Glide's back end (`glide/src/backend/3dlabs`) | Glide conformance; the GTA and Screamer Rally replays; a live game |
| **PM6** | speed (write-combining; tag/data DMA against FIFO writes), docs, the merge tier | merged on the owner's word |

The chip is thin for GL 1.1: one texture unit with no mipmaps at all, no alpha test, alpha flat across a triangle,
two documented blends, and Z16 or Z15 with a 1-bit stencil. The plan answers each on the host: the level chosen
per triangle piece (Glide's Voodoo model), keyed texture variants for the alpha test, pieces split where vertex alpha
varies, and the other blend codes tried on the card before anything is approximated.

**Sources.** The research notes are in `~/bench-archive/ct6610-src/` (`notes/ct6610.md`, a source line for each
fact). Code facts come only from MIT/X11 and BSD code:

- X.Org's xf86-video-glint 1.2.9: 2D, modes through the timing generator, the PLL, the RAMDAC, the cursor, and Xv
  through the texture unit;
- NetBSD's pm2fb: a console with modes, block fills, packed copies and colour expansion.

TI's TVP4020 Hardware Reference, Programmer's Reference and Architecture Overview are private references: facts
from them, no text. **No open 3D driver exists** for the Permedia 2: Mesa's GLINT driver is the Gamma's and MX's, and
Utah-GLX has none. The 3D side comes from TI's reference and the card. There is no emulator either (the pinned 86Box
models no Permedia), so every behaviour is measured on the card.

## PM0: PM2PROBE (bench E; written 2026-12-11, not yet run)

`PM2PROBE` (`tests/3dlabs/pm2probe.c`) reads only. It writes two kinds of index register, each put back as found:

- the RAMDAC's index (region 0 + 0x4000, the palette write address), which selects the indexed registers;
- the VGA sequencer and graphics index ports (3C4h, 3CEh), to read SR05 and GR09.

Nothing else on the card is written: no BAR sizing, no indirect address (config F8h), no aperture or ROM enable, no
mode set, no display start. It never reads:

- region 0's 0x2000-0x2FFF: a read there takes a word out of the graphics processor's output FIFO;
- the graphics registers at 0x8000 and up: they read back right only after a Sync, which needs writes;
- config FCh, the indirect data port: a read fetches whatever region and offset F8h names, which could be the
  output FIFO;
- the RAMDAC's auto-incrementing data ports (palette data, cursor colour data, cursor RAM data).

The register reader refuses the first two ranges in code.

What it reads:

1. **PCI:** configuration space 00h-F8h, raw and decoded: the IDs (TI's `104C:3D07` or 3Dlabs' `3D3D:0007`),
   revision, subsystem (`1102:100F` expected), class, command and status, BAR0-2 (are the two 8 MB apertures 8 MB
   aligned?), the ROM BAR, the capability list (none expected on PCI), the interrupt line.
2. **Region 0 through BAR0**, only if the BIOS left memory decoding on:
   - the control registers: ResetStatus, IntEnable, IntFlags, InFIFOSpace, OutFIFOWords (the count only), DMACount,
     ErrorFlags, VClkCtl, ApertureOne and ApertureTwo, DMAControl, FIFODiscon (bit 31: the graphics processor
     active), ChipConfig (VGA, AGP capable, SClk, subsystem from the ROM);
   - memory control: MemControl (SGRAM or SDRAM), BootAddress (the SGRAM's mode register), MemConfig (banks, so the
     size; block writes, CAS and the timings), the bypass and frame-buffer write masks, and the free-running Count
     read 20 ms apart as an estimate of the memory clock (83 MHz on this board, or the chip's 50 MHz default?);
   - the video timing registers 0x3000-0x3080 and VideoControl decoded;
   - LineCount read back to back, then sampled for 60 ms beside port 3DAh's retrace bit: does it move in text mode,
     where does it wrap, how long is a frame.
3. **The RAMDAC:** the indexed registers that read back (cursor control, colour mode, mode control, palette page,
   misc control, the pixel and memory clock status, the colour key) and the direct pixel mask, read address and
   cursor position. The PLL registers are write-only and not touched.
4. **SR05 and GR09** as the BIOS leaves them (VGA display or the graphics processor's timing; Mode640's banks), with
   the misc output register and the BIOS's video mode.
5. **VBE:** 4F00 (version, OEM strings, total memory), 4F03, 4F01 for every listed mode (resolution, depth, memory
   model, bytes per line, the linear window and which BAR it is), 4F07's get display start (supported?), and 4F0A's
   protected-mode table. Queries only.
6. **The video BIOS** at C000:0: size byte, checksum, readable strings (the version), the PCI data structure, the
   image's last bytes, and C000:FFFC (the flash's subsystem bytes when the image is 64 KB). The flash itself is read
   through the ROM BAR only if the BIOS left that BAR decoding.

Its lines are `PM2PROBE-*` on COM1 and the screen (in a text mode), and all of them also go to `C:\OUT\PM2PROBE.TXT`
(`HX_OUT` or `--out` move it). Run it from a text-mode DOS prompt: SR05 and GR09 are read in whatever mode the
session is in, and the VGA line gives that mode.

Left for later, because each needs writes: SR05 in each VBE mode (mode sets, PM1); the flash's own last bytes when
the ROM BAR is off; everything the notes list for S1 and S2 (FIFO overflow, the Sync round trip, block fills, the
display start's latch). The board's markings (TI or 3Dlabs, the SGRAM parts) are for the owner's eyes.

**Results, the tualatin (2026-12-11, `PM2PROBE` 7ce160a, GLOS API 2.19, text mode):** every test passed, the RAMDAC
and VGA index registers found and left as they were.

| What | Read |
|---|---|
| Identity | `104c:3d07` rev 01 (TI TVP4020, the Permedia 2), subsystem `1102:100f` (Creative Graphics Blaster Exxtreme), class 030000 |
| BARs | BAR0 `e6000000` (region 0, the registers), BAR1 `e5800000` and BAR2 `e5000000` (both 8 MB-aligned), the ROM BAR off; no capability list; irq 10 |
| Memory | MemConfig `a6002021`: 2 banks, **4096 KB SGRAM**, CAS 2, no block writes; MemControl 0 |
| Chip | ChipConfig `00000026`: VGA on, PClk; apertures both standard; VideoControl 0 (the VGA displays: SR05 = 4Bh) |
| RAMDAC | CI8, 6-bit palette, the cursor off, both PLLs locked |
| VBE | 2.0, 4096 KB, **only two modes: 640x400x8 and 640x480x8, banked (64 KB at A000h), no linear frame buffer**; 4F07 supported |
| BIOS | Creative "Graphics Blaster Exxtreme VGA BIOS", 09/30/97, Phoenix and 3Dlabs, 29 KB |

So DOS-GL sets this card's modes itself (PM1): the video timing registers, the pixel PLL and the RAMDAC's colour
mode, as X.Org's `pm2_dac.c` and NetBSD's `pm2fb` do, with the standard VESA timings, the owner watching the first.
GLOS's desktop takes only VBE modes with a linear frame buffer, so on this card alone it has none (text console and
SSH); GLOS's own-modes path could take PM1's mode set later.

## PM1: the layer, its modes and 2D (written 2026-12-11; run the same day, below)

PM0 settled the first question: the BIOS's VBE has no linear modes, so the layer sets its modes itself, as X.Org's
`pm2_dac.c` does. Everything here is built and host-tested; the card has not run any of it yet.

### The layer (`hal/src/3dlabs`, `hal/include/3dlabs`, `lib3dlabs.a`)

| File | What |
|---|---|
| `regs_pm2.h` | region 0's offsets and bits; the graphics registers as `0x8000 + tag x 8` (tags from TI's table E, cross-checked with Mesa's GLINT offsets: TI's page for WaitForCompletion says 0x8088, its tag and Mesa say 0x80B8) |
| `chip.c` | finds `104C:3D07` or `3D3D:0007` on PCI buses 0-7; maps region 0's first 64 KB and **BAR2** as the frame buffer (X.Org's choice; BAR1 is the same memory through the other aperture). Mapping only reads: memory decoding as the BIOS left it, no reset under way, MemConfig's banks for the size. The RAMDAC's indexed registers (with X's delay before a read), its palette, SR and GR (index ports put back) |
| `fifo.c` | `pm2_fifo_wait` (room for n words, up to 1 s); `pm2_sync` (DMACount 0, FilterMode passing Sync, Sync, then the output FIFO read until the Sync tag, every read only while OutFIFOWords is non-zero: the one place region 0's 0x2000 is read); `pm2_gp_read` (a graphics register after a Sync). A wait that runs out sets `pm2_dead`: no more FIFO writes, while the direct registers are still put back |
| `mode.c` | the widths, the PLL, the mode's registers, the state found, the set and restore lists, the display start, LineCount |
| `engine2d.c` | 2D through the rectangle primitive, the ViRGE layer's calls' meaning |
| `cursor.c` | the RAMDAC's cursor |

The input FIFO's PCI disconnect stays off (as the BIOS leaves it; X turns it on): every write is waited for, so none
needs it, and a stuck engine then loses writes (ErrorFlags bit 0) instead of holding the bus.

### The mode set

The modes: 640x480, 800x600 and 1024x768 at 8, 16 and 32 bits, VESA DMT's timings (`hal/src/mode/timing.c`), 60 Hz
first (`@HZ` takes DMT's other rates). The registers are X.Org's `Permedia2Init`'s:

- **Units:** horizontal values in 32-bit units at 8 bits (4 pixels); above 8 bits X halves them and sets
  VideoControl's Data64, so 4 pixels a unit at 16 bits and 2 at 32. HTotal = total / unit - 1; HbEnd = HgEnd = blank
  / unit; HsStart = front porch / unit; HsEnd = (front porch + sync) / unit; VTotal = lines - 1; VbEnd = blank lines;
  VsStart = front porch - 1; VsEnd = front porch + sync - 1; ScreenStride = the line's bytes / 8. TI's worked
  640x480x16 and 800x600x32 75 Hz values agree (its vertical values and strides exactly; its horizontal ones are in
  32-bit units, X's halved): `tests/unit/test_pm2_mode.c` checks both. A timing not in whole units is refused.
- **Width:** every buffer's width is one of TI's 32 widths (three partial products of 16 << PP); 640, 800 and 1024
  are in the table, so the screen's line is its width.
- **Syncs:** VideoControl drives both active high (X: "the hw cursor needs /VSYNC") and the RAMDAC's misc control
  inverts the negative ones (640x480 and 1024x768: both negative; 800x600: both positive).
- **RAMDAC:** misc control 8-bit palette; colour mode RGB | GUI with CI8 (30h), 565 | TrueColor (B6h) or 8888 |
  TrueColor (B8h); mode control 0 (front buffer); the palette RGB 3:3:2 at 8 bits, the 5- and 6-bit components spread
  to 8 at 16 bits, a ramp at 32 (correct whether TrueColor means "through the palette", TI's word, or not).
- **The pixel PLL:** DClk = 14.31818 MHz x M / N / 2^P (TI's formula), searched as X.Org's
  `PM2DAC_CalculateMNPCForClock` does: N 2-14, M 2-255, the VCO (14318 kHz x M / N, X's integer kHz) within 110-250 MHz
  (X's MINCLK/MAXCLK), P from 0 up, the nearest clock kept (the first of equals). P stops at 3, TI's two-bit field (X
  tries 4, which is never the nearest at 13.75 MHz and up). The registers take M, N and P | 8 (the enable), clock A,
  VClkCtl selecting A. Refused before any write: a clock outside 13.75-230 MHz (the VCO's least / 8; the RAMDAC's
  4.3 ns), or nothing within 0.5%.

| Mode (60 Hz) | Clock | M | N | P (reg) | VCO | DClk | Error |
|---|---|---|---|---|---|---|---|
| 640x480 | 25.175 MHz | 197 (C5h) | 14 (0Eh) | 3 (0Bh) | 201.47 MHz | 25.1847 MHz | +383 ppm |
| 800x600 | 40.000 MHz | 123 (7Bh) | 11 (0Bh) | 2 (0Ah) | 160.10 MHz | 40.0258 MHz | +645 ppm |
| 1024x768 | 65.000 MHz | 118 (76h) | 13 (0Dh) | 1 (09h) | 129.96 MHz | 64.9825 MHz | -269 ppm |

The PLL is the same at every depth (the clock is the pixel rate; Data64 changes only the timing generator's units).

| Mode | bpp | HTotal | HgEnd, HbEnd | HsStart | HsEnd | VTotal | VbEnd | VsStart | VsEnd | Stride | VideoControl |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 640x480 | 8 / 16 / 32 | 199 / 199 / 399 | 40 / 40 / 80 | 4 / 4 / 8 | 28 / 28 / 56 | 524 | 45 | 9 | 11 | 80 / 160 / 320 | 29h / 10029h / 10029h |
| 800x600 | 8 / 16 / 32 | 263 / 263 / 527 | 64 / 64 / 128 | 10 / 10 / 20 | 42 / 42 / 84 | 627 | 28 | 0 | 4 | 100 / 200 / 400 | as above |
| 1024x768 | 8 / 16 / 32 | 335 / 335 / 671 | 80 / 80 / 160 | 6 / 6 / 12 | 40 / 40 / 80 | 805 | 38 | 2 | 8 | 128 / 256 / 512 | as above |

**The order of the writes** (`pm2_mode_writes`; PM2MODE prints this list before writing and the layer runs the same
list): first the state is read (every register below, the RAMDAC's indexed ones, clocks A-C as read back, the palette,
SR05, GR09, the BIOS's mode) and all 4 MB of video memory copied (the SVGA keeps its text and fonts there), then:

1. *memory:* ApertureOne = 0, ApertureTwo = 0 (standard views), BypassWriteMask = FFFFFFFFh (bench E's reads
   69ADF30Eh: the CPU's writes through the apertures would otherwise lose bits); FBWriteMask is the GP's
   (FBHardwareWriteMask, all ones, at the engine's set-up: a write at 1140h is lost, below);
2. *timing:* VideoControl = 0, HgEnd, ScreenBase = 0 (after HgEnd: TI), ScreenStride, HTotal, HbEnd, HsStart, HsEnd,
   VTotal, VbEnd, VsStart, VsEnd;
3. *clock:* VClkCtl = found & ~3 (clock A, the RAMDAC's recovery time kept), RAMDAC 20h = M, 21h = N, 22h = P | 8;
   the lock (RAMDAC 29h bit 4) waited for up to 100 ms: no lock, and everything is put back;
4. *ramdac:* 06h = 0 (cursor off), 1Eh misc control, 19h = 0, 18h colour mode, pixel mask = FFh;
5. *palette:* 768 bytes from index 0;
6. *switch:* VideoControl = on | syncs | Data64; SR05 = found & ~08h | 40h (the GP's display, its timing generator
   on: TI's SVGA control register); ChipConfig = found & ~22h (the SVGA off and PCI retry on: X.Org's and NetBSD's).
   SR05 goes first because the VGA's ports answer only while the SVGA is on; X.Org does only the ChipConfig part.

Then the 2D engine's state through the FIFO (X.Org's `Permedia2InitializeEngine`, only the registers TI lists for the
Permedia 2) and a Sync. MemConfig, MemControl, the memory clock and clocks B and C are never written.

**The restore** (`pm2_restore_writes`, printed too) was first written as a Sync, the cursor off, video memory, the
VGA's registers, the timing, the clock, the RAMDAC, the palette, the masks, the check, then INT 10h with the BIOS's
mode | 80h (memory kept), unless `nobios`. Its order changed after the first runs ("PM1 on the card", below: blank
throughout, the clock and the RAMDAC before the timing, the VGA last). The exit, Ctrl-Break and fault hooks of every
probe run the same restore.

### The display and the cursor

- **Start:** `pm2_set_start` writes ScreenBase (8-byte units; TI: taken at the end of vertical blank, BypassPending
  meanwhile); `pm2_queue_start` loads SuspendUntilFrameBlank through the FIFO (the frame buffer work before it done,
  then held until blank; GPPending meanwhile), its data taken as ScreenBase's units. The retrace comes from LineCount
  (0 at the blank's start, below VbEnd in it): port 3DAh is gone with the SVGA.
- **Cursor:** the RAMDAC's own, 64 x 64, in its XGA mode, which is the ViRGE and Savage layers' AND/XOR image (plane 1
  the AND mask, plane 0 the XOR; X.Org uses the X11 mode); 1 KB through the cursor RAM port, the address running on
  by itself; the position its bottom right corner (+64, X.Org's); the colours through the cursor colour port, red
  first (TI; X.Org writes the low byte first).

### 2D

The Permedia 2 has no 2D engine: each call is a rectangle through the one pipeline, with DitherMode, AlphaBlendMode
and the logic ops off so every value goes raw (an 8-bit value repeated in each byte, a 16-bit in both halves). A
target is a base in pixels (FBWindowBase) and one of TI's widths (FBReadMode's PP fields); the clip trims everything
on the host, so the chip gets no negative coordinates and no scissor.

| Call | How (default first) |
|---|---|
| fill | block writes (FBBlockColor, Render's FastFill; a WaitForCompletion before FBBlockColor when the colour changes, TI's caution), or a flat colour (ConstantColor) |
| copy | packed at 8 and 16 bits (X.Org's: the rectangle in 32-bit words from the destination's, (w + 7) >> shift of them, PackedDataLimits clipping to the pixels with the two starts' misalignment as its relative offset), or a pixel at a time; FBSourceOffset the source's distance (source - destination, pixels); the scan's direction from IncreaseX/IncreaseY; a WaitForCompletion after reads are enabled (TI) |
| copy from | the same with the other surface's base in the offset when the widths match; else a rectangle a row (TI: other widths copy as scanlines, or through the texture unit) |
| mono | X.Org's bitmap: the foreground through the mask, then (opaque) the background through it inverted, a flat colour each; a new mask word each scanline, bit 0 the leftmost pixel |
| image | a fragment a word (SyncOnHostData) into the Color register with the Color DDA and the Color Format unit off (TI's raw download), or into FBSourceData (X.Org's) |

`tests/unit/test_pm2_2d.c` runs PM2TWOD's cases on a model of the primitive as read here (every way, every depth)
against `sw2d.c`: it checks the layer's own arithmetic, not the chip.

### The probes (`build/djgpp/`; lines on COM1 and in `<out>\<NAME>.TXT`)

| Probe | Arguments | What |
|---|---|---|
| `PM2MODE` | `WxHxBPP[@HZ] [dry] [secs=N] [nobios]`, e.g. `PM2MODE 640x480x8 dry`, then `PM2MODE 640x480x8` | prints the state found (with clocks A-C as read back and which clock A the restore will write), the DMT timing, the PLL and its checks, the timing generator's and the RAMDAC's values, every write of the set and of the restore; `dry` stops there. Otherwise sets the mode, checks the lock and LineCount against the mode's frame (100 ms), draws eight bars (white, yellow, cyan, green, magenta, red, blue, black), a grey ramp along the bottom quarter and a 1-pixel white border by the CPU, reads some pixels back, holds them `secs` (5) seconds, restores and compares |
| `PM2TWOD` | `[8] [15] [16] [24] [32] [ops=N] [seed=N]` | STWOD's twin at 640x480: fills (block, flat), copies (packed, plain), copies from three off-screen surfaces (widths 320, 512, 320), mono, images (Color, FBSourceData), mixed; byte for byte against `sw2d.c`, ErrorFlags after each (15 and 24 since 2026-12-17: "The attach") |
| `PM2FLIP` | `[secs=N]` | SFLIP's four phases at 640x480x16: ScreenBase then BypassPending waited out (blue), ScreenBase in the blank (green), SuspendUntilFrameBlank then GPPending (red), ScreenBase with no wait (white: the control, black flashes expected); how long pending stays set |
| `PM2CURS` | `[secs=N] [bpp=8\|16\|32]` | SCURSOR's arrow over grey bars, round a circle, black and white then red and green, then two seconds at -10,-20 |

During a mode the probes' lines go to COM1 and the file only: the BIOS's mode byte (40:49h) reads 13h for the shim's
call alone, so nothing goes through INT 10h while the SVGA is off.

### To check on the card before the owner watches

- `PM2MODE 640x480x8 dry`: whether clocks A-C read back as a PLL would (TI calls them write-only; X.Org reads and
  restores them); the VGA's text mode has the misc register's clock select 3 while VClkCtl selects A, so which set
  the SVGA uses is not known. If clock A reads back unlike a PLL, the restore writes TI's power-on clock, and the
  BIOS's mode set after it is what brings the text mode's own clock back.
- The VCO range: X.Org's 110-250 MHz is used; NetBSD's pm2fb uses 150-300. 640x480 (201 MHz) and 800x600 (160 MHz)
  are inside both; 1024x768 (130 MHz) only inside X.Org's: watch 640x480 first.
- The memory clock: PM0 counted 50.1 MHz (the power-on clock; the board is sold at 83 MHz). The layer leaves it; at
  1024x768x32 the screen alone takes 260 of its 400 MB/s.
- SuspendUntilFrameBlank's units (PM2FLIP's red phase), the cursor's colour order (PM2CURS), the packed copies'
  edges (NetBSD's pm2fb carries an unexplained "LE workaround" for them: PM2TWOD's copy against copy-plain), the
  Color register against FBSourceData for images, block fills with MemConfig's single-cycle block writes off.

Results follow after the bench runs.

## PM1 on the card (the tualatin, 2026-12-11, 7308273, the owner watching)

| Probe | Result |
|---|---|
| `PM2MODE 640x480x16@60` | the layer's own mode: the PLL (C5 0E 0B, 25.18 MHz) locked in 1 ms; LineCount gives a 16,678 µs frame (the mode's 16,683); the bars right (the missing right border was the monitor's trim) |
| `PM2FLIP` | all three paths steady: ScreenBase then BypassPending, pending ~6.7 ms on average; ScreenBase in the blank, 31 µs; SuspendUntilFrameBlank through the FIFO, likewise (its data in ScreenBase's 8-byte units) |
| `PM2CURS` | right: the colours in TI's order (red first), the clip at the edges working |
| `PM2TWOD 8 16 32` | 30 PASS: every 2D way byte-exact against `sw2d.c`, ErrorFlags 0 throughout |

The horizontal timing is in 4-pixel units as computed (640x480x16: HTotal C7h, HbEnd 28h, HsStart 4, HsEnd 1Ch).
Logs: `out/bench/tualatin/{pm2mode-1,pm2mode-2,pm2flip-1,pm2curs-1,pm2twod-1}-*/files/*.TXT`.

### The restore's check, and what it found

Every probe's `restore` test failed, on the same registers. None was a register left wrong by accident; each is
now either put back exactly or checked another way.

- **RAMDAC 06h (cursor control): found 08, read 0C (first run); found 00, read 04 (every later run).** Bits 3-2 are
  the cursor RAM's address bits 9-8 (TI's HRM 3.6.13, 5.7). The RAM's write address register is the palette's
  write address, and the HRM says its increment "is also carried through" into those bits. Writing the palette's
  256 entries wraps the address once, so it adds one there: 4 in the register. The restore wrote 06h before the
  palette. **Fix:** 06h is written after the palette, and once more after the check's own palette reads (TI says
  reads use "the same procedure"). It is compared exactly. The cursor's load already sets those bits itself.
- **Pixel clock A (RAMDAC 20h-22h): written 1C 02 0B, read 00 00 00.** TI marks the nine clock registers "Write"
  (HRM 3.6.18-3.6.26), and on bench E they read 00 whatever was written (PM2MODE's state line: A, B and C all 00).
  The comparison was a false failure. **Fix:** they are not compared. The restore's PLL lock (RAMDAC 29h bit 4,
  waited for up to 100 ms) is checked instead and fails the test as `ClockA-unlocked`. Since the read-back is
  never a running PLL, the restore always writes TI's power-on clock A (25.06 MHz); the BIOS's mode set after it
  brings the text mode's own clock.
- **FBWriteMask (1140h): found 7FFF33FD, read FFFFFFFF (the first run after power-on only).** TI's HRM 3.3.6:
  FramebufferWriteMask "can be read from the bypass, but can only be modified through framebuffer write unit in the
  graphics core". Its reset value is undefined (7FFF33FD was the power-on garbage). `pm2_engine_init` writes the
  GP's FBHardwareWriteMask = FFFFFFFF through the FIFO, which is what set it. The restore's direct write at 1140h
  was ignored, and so was the mode set's (removed). Every later run found FFFFFFFF, so only that first run
  showed it. **Fix:** the restore writes FBHardwareWriteMask = the value found, through the FIFO, then a Sync, as
  its first step. If the engine is dead it can't, and the check says `FBWriteMask(the engine dead: not put back)`.

### The garbage at each restore, and the blank

The owner saw garbled graphics or static for a moment as each probe went back to text mode. The old order explains
it:
- video memory was written back while the GP still displayed 640x480x16, so the text mode's planes and fonts
  showed as 16-bit pixels for the length of the 4 MB copy;
- then the VGA was switched on while the RAMDAC was still in 565 GUI colour mode and clock A still the mode's.

**What the restore does now** (`pm2_restore_writes`; PM2MODE prints it), blank from its start until the BIOS's mode
set has returned:

1. **sync:** a Sync; FBHardwareWriteMask as found through the FIFO; a Sync.
2. **blank:** RAMDAC 1Eh bit 0, DACPowerDown (HRM 3.6.17), set by a read-modify-write; the cursor off. Both
   display paths (the SVGA's and the GP's timing generator) go out through the RAMDAC, so this one bit blanks across
   the hand-over. The syncs keep running, so the monitor stays locked to 640x480 until the VGA's timing takes over.
3. **vram:** video memory written back, invisible now. It goes while the mode's BypassWriteMask (all ones) is still
   on: the found mask (69ADF30Eh) would drop bits. Through the standard aperture it is raw memory, so it doesn't
   matter which path displays. The BIOS's mode 3 | 80h keeps memory and reloads only the font, so the DOS screen's
   text comes back from this copy.
4. **clock:** VClkCtl, clock A, its lock.
5. **ramdac:** 1Eh as found with bit 0 still set, 19h, 18h (the VGA's colour mode), the cursor position, the pixel
   mask; then the palette; then 06h.
6. **timing:** VideoControl as found (0: the GP's video off), then the timing registers.
7. **vga:** ChipConfig, SR05, GR09.
8. **memory:** the apertures, BypassWriteMask, the RAMDAC's write address; then the check (`compare`).
9. **bios:** INT 10h with the BIOS's mode | 80h. Then 1Eh is read and logged (`bios-returned: RAMDAC 1Eh`, and in
   the `restore` line) to show whether the BIOS writes it.
10. **unblank:** 1Eh bit 0 as found, the BIOS's other bits kept; checked (`DAC1E-unblank`).

The mode set is blanked the same way: 1Eh bit 0 set first, kept through its RAMDAC writes, and cleared after the
engine has cleared the screen black (block fills). So the text mode's memory is never shown as pixels on the way
in either. Each step is a `<NAME>-STEP` line (`blank`, `dac-mask` with 1Eh before and after, `unblank`).

**To watch on the next tualatin session:** each probe's switch back to text mode should go dark, then straight to
the DOS screen, with no garbage; the way in should be dark until the probe's first picture. If garbage still shows,
DACPowerDown doesn't blank on this board: the logs' `dac-mask` lines say whether the bit stuck. TI's HRM says nothing
more about the bit. If it stopped the pixel PLL as well, the mode set's lock would fail while blank: the lock is then
tried again with the output on, and the step line says `pll-locked-only-unblanked` (the order would then change).

### The waits (the SiS 6326 lane's lesson)

The P3's SiS runs showed that a wait reading the clock after every poll is slow under GLOS. Each DJGPP `uclock()`
traps on its PIT reads, `cli` and `sti`, costing tens of µs. Its time can also leap when the ticks GLOS held back
during a BIOS call arrive at once, which ends a wait early. Every wait in the layer now goes through `pm2_wait_over`
(`wait.c`):
- 256 polls before the clock is read at all, then one read every 64 polls;
- over only when the clock says the time is over **and** enough polls have run that it really is: 4 a µs of the
  bound for one register (InFIFOSpace, OutFIFOWords, DMACount, LineCount, ResetStatus), 1 a µs for a RAMDAC indexed
  read (the PLL's lock).

This covers the FIFO's room, the Sync (the DMA count and the output FIFO), the PLL's lock, the retrace, the RAMDAC's
room and the reset check at `pm2_map`. `pm2_line_sample` still reads the clock at every sample, because measuring
time is its purpose. The host test (`test_pm2_mode`'s `test_wait_clock`) checks the three rules: no clock read in
the first 256 polls; a 600 ms jump doesn't end a wait; a real time-out does. The probes print `<NAME>-WAITS` (polls
and clock reads) at the end.

### The engine at close

The restore now checks the engine before anything else (`pm2_close`): a Sync, then DMACount 0, InFIFOSpace back to
its idle room (258 on bench E) and FIFODiscon's GP-active bit clear. A `<NAME>-STEP engine-idle` or
`engine-not-idle` line gives InFIFOSpace and FIFODiscon. Every probe's `engine-idle` test passes only when the
engine was idle, and its line gives the registers and whether the engine was already dead. A dead engine is still
restored by its direct registers. Only FBWriteMask, which needs the FIFO, can't be.

## PM2: 3D by register writes (written 2026-12-11, not yet run)

No open driver drives this chip's 3D. Everything below is from TI's Programmer's Reference (PRM; private: facts
only, its section given), GLINT's encodings in Mesa 6.4.2's gamma driver (G; MIT) and X.Org's Xv code (X; MIT/X11),
and the card. Each convention the references leave open is a variable in the layer, and the probes measure it and
set it. Facts are marked with their source; guesses are marked **to measure**, with the probe line that settles each.

### The layer's 3D (`hal/src/3dlabs/tri.c`, `tex.c`; `hal/include/3dlabs/tri.h`)

| What | How (source) |
|---|---|
| Triangles | three vertex stores of IEEE floats, V0Float-V2Float at tags 0x230/0x240/0x250 + the slot: s 0, t 1, q 2, red-alpha 5-8 (0..1), fog 9, x 10, y 11, z 12 (0..1), the packed 8888 colour 14 (PRM 5.2 table 5.1, appendix F2.3); then DrawTriangle (tag 0x261), whose data is Render's: trapezoid (bits 6-7 = 1), texture 13, fog 14, sub-pixel correction 16, reject negative area 20 (PRM 5.2.1 table 5.2). The Delta sorts the vertices, culls, and loads every enabled unit's start and gradients, then sends Render and ContinueNewSub itself |
| DeltaMode (0x260) | depth format bits 2-3 (0: 15 bits, 1: 16), fog 4, texture 5, smooth 6, depth 7, sub-pixel 10, clamp 13, TextureParameterMode 14-15 (as given, clamped, normalised), back-face cull 17, packed colour order 18 (PRM 5.2.4 table 5.3). RasterizerMode's BiasCoordinates 0 with the Delta (PRM 5.2.5) |
| Colour buffer | FBWindowBase in pixels, FBReadMode's PP (+ ReadDestination for blending), FBReadPixel; the user scissor 0..w x 0..h, maximum exclusive (PRM 5.4); DitherMode = the frame buffer's format, the unit always on, as TI 6.3.1 says (5:6:5: 10401h, X's Xv value) |
| Localbuffer | LBWindowBase in 16-bit pixels, LBReadMode's PP (+ ReadDestination for depth or stencil tests), LBReadFormat = LBWriteFormat = 0 (Z16) or Fh (Z15 + one stencil bit, bit 15), LBWriteMode, Window's DisableLBUpdate when nothing writes (PRM 4.2, 5.5, 5.6) |
| Depth, stencil | DepthMode: enable, write mask, source (the fragment), function bits 4-6 (PRM 5.6.3); StencilMode: dppass 1-3, dpfail 4-6, sfail 7-9, function 10-12; StencilData: reference, compare and write masks |
| Colour | ColorDDAMode Gouraud; flat either as vertex c's colour in all three (the default) or ColorDDAMode flat with ConstantColor (`pm2_3d_flat_const`; TI's note that ConstantColor is "5.3 fixed point for 3D" is **to measure**: PM2TRI's flat-const) |
| Textures | TextureAddressMode (enable, perspective), TextureReadMode (enable, wraps 1-2 and 3-4: clamp, repeat, mirror; log2 width 9-12, height 13-16; bilinear 17), TextureMapFormat (the stride's PP; texel size 19-20: 8, 16, 32, 4 bits), TextureDataFormat (format 0-3 + extension 6, NoAlphaBuffer 4, RGB order 5, AlphaMap 7-8), TextureBaseAddress in texels (PRM 5.7, 5.8, appendix A). The maps are written by the CPU through the aperture, linear (SubPatch off), rows at the stride of TI's table's width (32 at least) |
| Formats | 8888, 5551, 4444, 565, 332 (RGB order: ARGB8888, ARGB1555, ARGB4444, RGB565, RGB332), CI8 and CI4 through the texel LUT (256 entries, ABGR, loaded by TexelLUTIndex then TexelLUTData; CI4's 16-entry page from TexelLUTIndex's upper 4 bits: PRM 5.8.4, 5.8.6). L8, A8, I8 go through CI8 with a LUT of grey, or white with the index as alpha. LA88 has no 8-bit index, so it is converted on the host |
| Application | TextureColorMode RGB: MODULATE 0, DECAL 1, COPY 3 (PRM 5.12.1, appendix A); no GL_BLEND or ADD |
| Fog | FogMode, FogColor (ABGR); the vertices' index: C = f Ci + (1 - f) Cfog, f clamped 0..1, alpha untouched (PRM 5.12.4) |
| Blending | AlphaBlendMode: enable, Operation bits 1-7, the frame buffer's format bits 8-11 + 16, NoAlphaBuffer 12 (565: the destination alpha 1), RGB order 13 (PRM 5.12.5; X's Xv value for 5:6:5 plus NoAlphaBuffer). The Operation is GLINT's source factor in its low 4 bits and destination factor in its top 3 (G gamma_regs.h AB_Src_*, AB_Dst_*): TI's 84 = SRC_ALPHA, ONE_MINUS_SRC_ALPHA; 81 = ONE, ONE_MINUS_SRC_ALPHA; 16 = ZERO, ONE ("Format") |
| Chroma test | YUVMode TestMode bits 1-2 (pass inside, fail inside), RejectTexel 4; ChromaUpper/LowerBound ABGR, inclusive, all four components (PRM 5.9.1). YUVMode bit 0 (the YUV conversion) stays 0 for RGB maps: whether the test runs with it off is **to measure** (PM2TRI's chroma cases) |
| Clears | `pm2_3d_clear`: block fills under the 3D state (only the rasteriser and the frame buffer writer take part: PRM 5.3.6), the localbuffer filled as a 16-bit frame buffer, then a WaitForCompletion (PRM 5.5: localbuffer reads aren't ordered with frame buffer writes) |
| Safety | every word waited for (`pm2_fifo_wait`, InFIFOSpace, bounded by wait.c's rule); `pm2_3d_sync` is the Sync tag; a wait that runs out stops everything (`pm2_dead`); the output FIFO read only by `pm2_sync`; 2D and 3D share the units, so `pm2_3d_begin` sends the whole state and `pm2_3d_end` puts 2D's back |

### What the references leave open, and the probe line that settles it

| Question (the plan's §8) | The layer's variable (guess) | Settled by |
|---|---|---|
| The raster rule and pixel centres: does the chip sample at x + 0.5 (OpenGL's) or at x? TI says the right edge's pixels are omitted (PRM 5.3.1) and sub-pixel correction samples "at the fragment's center" (5.3.7). The SiS needed a -0.5 bias and had a span-start quirk | `pm2_3d_xy_bias` (0) | PM2TRI0 `gouraud`: PM2TRI0-CENTRE (wrong pixels with centres at x + 0.5 and at x) and PM2TRI0-EDGES (extra and missing pixels by edge); PM2TRI `calibrate` |
| Does the Delta's set-up match a host's? | - | PM2TRI0 `delta`: StartXDom, dXDom, StartY, Count, RStart, dRdx, dRdyDom, AStart, ZStart... read back after a Sync, beside the host's (PM2TRI0-DELTA lines); every case's pixels against the reference |
| Z precision: how z 0..1 maps to 16 and 15 bits | the reference's `zscale` (65535) | PM2TRI0 `depth` (PM2TRI0-Z: each z's word against z x 65535, 65536, 32767), `zrange` and `z15` (PM2TRI0-ZRANGE: 0.5 + 1/65536 told apart?, what 1.0 writes, whether Z15 reaches the stencil bit) |
| The UV scale: what s and t are in. TI gives the Delta's range as -1..1 and SStart as 12.18 (PRM table 5.1, appendix A); X's Xv writes texels << 10 in one path and << 20 in another | `pm2_3d_st_texels` (0: maps), `pm2_3d_st_mul` (1) | `uvscale` (PM2TRI0, PM2TRI): texels per unit of s on a 256 and a 64 map (the same: s counts texels; four times fewer: s counts maps) and in t; PM2*-UV lines; the layer set from it |
| Texel centres for NEAREST and LINEAR | the reference's `near_off` (0), `lin_off` (-0.5) | uvscale's fit (centre x or x + 0.5, texel offset); PM2TRI0 `texture`, `texture-linear`; PM2TRI `tex-nearest`, `tex-linear` |
| Perspective and TextureParameterMode (q to be normalised to 1..1/127, PRM 5.7.1) | `pm2_3d_persp` (1: always), `pm2_3d_tex_param` (2: normalised) | PM2TRI `tex-persp`, `tex-persp-linear`; `persp=` and `param=` to try the others |
| Which blend codes work: TI documents three; GLINT's encoding gives 72 pairs; V3D says lightmaps "just do not work" | - | PM2TRI `blend-codes`: all 128 Operations, each against every GLINT pair (PM2TRI-BLEND lines: as GLINT means it, or the pair it does do) |
| Flat or smooth alpha (PRM 5.11: "Alpha is not interpolated"; which vertex's?) | the reference's `alpha_rule` | PM2TRI `alpha-rule` (PM2TRI-ALPHA: errors under OpenGL's plane and under each vertex's alpha) |
| The fog index's direction | TI's (f = 1 no fog) | PM2TRI `fog`: both directions' errors |
| A texel without alpha: FFh (PRM 5.8.4) or F8h (the format table's note) | the reference's 255 | PM2TRI `tex-decal` with 565 if needed (`noalpha=248` to try) |
| CI4's nibble order | the even texel in the low nibble | PM2TRI `tex-ci4` (`ci4high` to try the other) |
| The chroma test with the YUV conversion off | YUVMode bit 0 = 0 | PM2TRI `chroma-pass`, `chroma-fail`, `chroma-texel` |
| Culling's sign ("negative area" on the screen) | - | PM2TRI0 `cull` |
| 32-bit 3D: "true colour accuracy" (PRM F5.8) or "5551 quality" (5.13.2) | - | PM2TRI0 `gouraud-32` (with `32`) |
| ConstantColor's "5.3 fixed point for 3D" | flat by equal vertex colours | PM2TRI `flat-const` against `flat` |
| The packed colour slot against four floats | four floats | `packed` (either probe) |

### The probes (`build/djgpp/`; lines on COM1 and in `<out>\<NAME>.TXT`)

| Probe | Arguments | What |
|---|---|---|
| `PM2TRI0` | `[xyb=F] [packed] [flatconst] [nosub] [persp=0\|1] [param=0\|1\|2] [st=maps\|texels,MUL] [32] [only=STEP]` | the first triangles: `gouraud`, `delta`, `depth`, `zrange`, `z15`, `stencil`, `cull`, `clear3d`, `uvscale`, `texture`, `texture-linear`, (`gouraud-32`) |
| `PM2TRI` | `[n=N] [only=CASE] [seed=N] [xyb=F] [centre=0\|0.5] [alpha=R] [round] [noalpha=A] [ci4high] [packed] [nosub] [persp=] [param=] [st=] [k=MIN,MAX]` | VTRI's scenes and the chip's own: `uvscale`, `calibrate`, `random`, `mesh`, `flat`, `flat-const`, `zbuf`, `zfunc-*`, `alpha-rule`, `blend`, `blend-codes`, `fog`, `tex-*` (nearest, linear, persp, persp-linear, modulate, decal, 8888, 5551, 4444, 565, 332, ci8, ci4, l8, a8, i8, mirror, clamp, nonsquare, alpha, fog), `chroma-pass`, `chroma-fail`, `chroma-texel` |

Both compare the card's screen pixel by pixel against `tests/3dlabs/pm2ref.c` (VTRI's and the SiS lane's reference,
carried to this chip's pipeline): coverage, and the colour within one or two 5-bit steps. Memory at 640x480x16: the
screen at 0, the localbuffer at 1 MB, maps at 2 MB and 2.5 MB, uvscale's 32-bit strip at 3 MB. The host test
`tests/unit/test_pm2_tri.c` checks the layer's own words against the references' reading (the vertex stores, the
draw command, every state word, the FIFO's room, the clears, the maps' layout), not the chip.

## PM2 on the card: the first run (the tualatin, 2026-12-11, 85fecf7)

Logs: `out/bench/tualatin/{pm2mode-3,pm2twod-2,pm2tri0-1,pm2tri-1}-*/files/*.TXT`.

**The restore** (PM1's fix): PM2MODE and PM2TWOD (32 of 32) pass every test, `restore` and `engine-idle`
included. The blank toggles: `dac-mask` 0 → 1 at the mode set, 0Eh → 0Fh at the restore. The BIOS's mode 3 leaves 1Eh
00 (`bios-returned`), so it doesn't write the bit itself, and the PLL locks while blanked. Whether the static is gone
is the owner's to see at the next session.

**Settled by PM2TRI0 and PM2TRI** (each the line that shows it):

| Question | The card |
|---|---|
| Raster rule, pixel centres | **OpenGL's**: sample points at x + 0.5, no bias (`gouraud`: 0 pixels otherwise, 512 against centres at x; PM2TRI `calibrate`) |
| The Delta's set-up | matches the host's to its fixed point: dXDom 0.66705 (host 0.66708), dRdx -0.618 (-0.615), dRdyDom -0.853 (-0.849) (`delta`); every Gouraud scene within a step (`random`, `mesh`, `flat`, `zbuf`) |
| Z16 | **floor(z x 65536)**, 1.0 clamped to FFFF: 0.5 writes 8000, 0.5 + 1/65536 writes 8001 (`zrange`) |
| Z15 + S1 | floor(z x 32768), 1.0 to 7FFF; the depth never touches bit 15 (`z15`); the one-bit stencil works (`stencil`) |
| Culling | "negative area" is **counter-clockwise** on the screen, y down (`cull`) |
| Alpha | **flat: the top vertex's** (the least y: AStart at the dominant edge's start). 1 pixel off of 47,779 under that rule, 16,389 under OpenGL's plane (`alpha-rule`) |
| Fog | TI's direction: C = f Ci + (1 - f) Cfog (`fog`: 2 off; the other direction 48,431) |
| Flat shading | by ConstantColor too (`flat-const` passes: its 8-bit fields are plain colours in 3D) |
| 32-bit 3D | **true 8-bit colour**: every pixel within 2 of the plane (`gouraud-32`); TI's "5551 quality" sentence is the TVP4010's |
| Clears | block fills under the 3D state, the screen and the localbuffer exact (`clear3d`) |
| s and t | **2048 texels to 1.0**, whatever the map (256 and 64 alike), in s and t: s counts texels at 2^11, the largest map. The layer's default is now 1/2048 (`pm2_3d_st_texels` 1) |

**What failed, and why:**

- **Every repeating texture case (all but `tex-clamp`), `texture`, `texture-linear`.**
  - uvscale counted texel steps at half a texel a pixel: 119 in 239 pixels, where the truth is 119.5. It read 2039.43
    texels per s instead of 2048, 0.4% short.
  - Sent through the layer, that misplaced texels by most of a texel within a few repeats. Clamped maps sit on their
    edge texels, which hid it.
  - The fit "sampled at x, offset +0.5" came from that wrong rate: the three texels it printed fit OpenGL's
    convention as well.
  - **Now:** uvscale measures the scale at about 24 texels a pixel (0.02% a pixel's rounding) and takes a power of two
    within 0.4%. It fits NEAREST's sample point and offset from strips at two rates (0.3711 and 0.8932 texels a
    pixel), in x and in y. It fits LINEAR's offset from ramps of two slopes, which separates the output's rounding.
    The reference takes all of it (`tex_c`, `near_off`, `lin_off` per axis).
  - A texture case that still fails scores itself again under every sample point (x or x + 0.5, y or y + 0.5) and
    offset (-0.5, 0, +0.5; LINEAR -0.5, 0). `PM2TRI-TEXALT` names the three closest.
- **zfunc-never, -less, -lequal, -greater, -gequal**: everything drew. Equal, notequal and always looked right only
  because "everything" is their answer here.
  - With a test and no Z writes, the layer set Window's DisableLBUpdate. TI's Window: "the results of the stencil and
    depth tests are overridden". `zbuf` and `depth`, which write, passed.
  - **Now:** the bit is set only when there is no depth or stencil test at all. `zfunc-lbu` reruns zfunc-less with the
    old rule, to show the bit was the cause.
- **blend-codes**: under BlendType RGB only **84 (Blend)** and **16 (Format)** blend. Every other code, TI's
  **81 (PreMult)** among them, writes the source unblended (GLINT's ONE, ZERO).
  - Codes 6 and 118 "matched" only because, with no destination alpha, DST_ALPHA reads as ONE.
  - TI says PreMult needs BlendType Ramp (AlphaBlendMode bit 14). The layer now sets it for 81
    (`pm2_3d_blend_type` -1).
  - `blend-codes-ramp` tries all 128 codes under Ramp.
  - The PM2TRI-BLEND lines now list only the codes that don't simply write the source.
  - So far the chip's blending is SRC_ALPHA / ONE_MINUS_SRC_ALPHA, the destination kept, and (if Ramp confirms)
    ONE / ONE_MINUS_SRC_ALPHA. GL's additive and modulating blends (lightmaps) need another way: PM4's to plan.

### Under GLOS: the window mark and the ports check (2026-12-11)

GLOS from API 2.22 runs an unmarked DOS program in an NDOS machine whose VGA ports are virtual until it goes full
screen. A raw-register probe there reads fakes: the SiS probes on the P3 did, the same day. Bench E still runs
Dec 7's GLOS, but GLOS will update it.

- **The mark:** every Permedia 2 probe (PM2PROBE, PM2MODE, PM2TWOD, PM2FLIP, PM2CURS, PM2TRI0, PM2TRI) carries
  GLOS's window mark, "GLOS-GLW", NUL, version 1, in .data, as DOS-GL's programs do (`gl/src/dgl/glos.c`). So GLOS
  runs them in its system VM with the card's own ports.
- **`make glw-check`** builds them and checks that each carries the mark itself (the string with its NUL and version
  byte, not a message naming it).
- **The check at open:** `pm2_ports_real` writes port 3C8h (the VGA DAC's write index) with the value found XOR A5h,
  reads region 0's copy of the same register (0x4000), then puts both back.
  - It is one register on the card: PM1's state read found 40h there, where the BIOS's 64-entry text palette leaves
    the VGA's index.
  - A virtual VGA doesn't pass the write through, so the probes' `ports` test fails with a plain message and they stop
    before any write.
  - PM2PROBE still reads region 0, but not SR05 or GR09.
  - `pm2_set_mode` refuses virtual ports too (`ports-virtual` step line), so a device built on the layer can't set
    SR05 into a fake.

## PM2 on the card: the second run (the tualatin, 2026-12-11, 9c47868)

PM2TRI0 passed 16 of 16 and PM2TRI 48 of 50 (logs `out/bench/tualatin/{pm2tri0-2,pm2tri-2}-*`).

- **`ports`** passes: port 3C8h is the card's.
- **uvscale:** 2048 texels per s (2048.32, 2048.68 and 2047.96 at the fine rate, taken as the power of two).
  - NEAREST samples at **x + 0.475, y + 0.494**, offsets +0.008 and +0.001.
  - LINEAR's offset is -0.527 and -0.532: **-0.5**, OpenGL's, the rest being the fit's bias from the output's
    truncation (the bias measured 0.47).
- **zfunc-*** all pass. `zfunc-lbu` confirms that DisableLBUpdate overrode the test.
- **blend-codes:** 84 and 16 do as TI documents, and 123 codes write the source. **blend-codes-ramp:** PreMult (81)
  does as TI documents under BlendType Ramp.
- **The two failures:** tex-nearest (1,646 pixels off of 52,713) and tex-mirror (1,824 of 40,960).
  - Every NEAREST case was about 2.5% off at texel edges, and these two crossed the 3% line. Their PM2TRI-TEXALT lines
    put OpenGL's x + 0.5 first among the quarter steps: the reference had snapped the fitted 0.475 to 0.5.
  - **Now:** the reference takes NEAREST's sample point and offset as fitted (to 1/256), and LINEAR's offset to the
    quarter.
  - uvscale also refits the faster strip with its rate free by ±0.3% ("the rate free" line). A best rate other than
    the one sent would say the span's S stepping drifts, rather than the sample point sitting 0.025 pixel early.

## Blending for PM4 (planned from the runs, not to be discovered)

The chip blends three ways only: **84** (SRC_ALPHA, ONE_MINUS_SRC_ALPHA), **16** (ZERO, ONE: the destination
kept), and **81** (ONE, ONE_MINUS_SRC_ALPHA) with BlendType Ramp, which the layer sets for 81. Every other
Operation writes the source.

Two facts shape what can be built from them:
- alpha is flat (the top vertex's) but a texture's alpha is per texel (MODULATE: A = At Af);
- with no alpha buffer (565) the destination's alpha reads 1.

So the GL pairs fall into three groups.

**Native, exactly:**

| GL pair | How |
|---|---|
| ONE, ZERO | blending off |
| SRC_ALPHA, ONE_MINUS_SRC_ALPHA | 84 |
| ONE, ONE_MINUS_SRC_ALPHA (premultiplied) | 81 + Ramp |
| ZERO, ONE | 16 (or the write masks) |
| ZERO, ZERO | blending off, the source black |
| ONE, ONE (additive) | 81 + Ramp with the source's alpha 0: Cs + Cd (1 - 0). Untextured, the vertices' alpha 0; textured, MODULATE with white vertices of alpha 0 (C = Ct, A = 0) |
| SRC_ALPHA, ONE | 81 + Ramp with the source premultiplied by its alpha and its alpha 0. Untextured exact: alpha is flat, so the host multiplies the vertices' colours. Textured with texel alpha, a premultiplied texture variant |
| ZERO, ONE_MINUS_SRC_ALPHA | 84 with the source black (vertices black under MODULATE: C = 0, A = At Af) |
| ZERO, SRC_COLOR and DST_COLOR, ZERO (modulate) with a **grey** source | 84 with the source black and alpha 1 - L: Cd (1 - (1 - L)) = Cd L. Per texel through the LUT (CI8 index → black, alpha 255 - L; A8/L8 likewise). GLQuake's lightmaps are luminance, so they are exact this way |
| DST_ALPHA, x and ONE_MINUS_DST_ALPHA, x at 16 bits | the destination's alpha is 1: as ONE, x and ZERO, x |

**Approximated (listed in the conformance class):**
- Modulate with a **coloured** source (Quake 2's lightmaps; DST_COLOR, SRC_COLOR's 2x): the luminance's modulate.
  Monochrome lighting, which V3D saw 3Dlabs' own driver do.
- ONE_MINUS_DST_COLOR and ONE_MINUS_SRC_COLOR pairs: the luminance's version of each, as above.
- SRC_ALPHA_SATURATE at 32 bits (destination alpha untried). At 16 bits it is exact as ZERO: min(As, 1 - Ad) is 0
  when Ad reads 1.
- A two-pass lightmap whose base pass isn't the destination's only content: as the grey modulate.

**Measured next:** PM2TRI's `blend-recipes` draws the native recipes above (ONE, ONE and SRC_ALPHA, ONE through 81
with alpha 0; the black-source and grey-modulate ones through 84) against GL's own pair. Its PM2TRI-RECIPE lines say
which hold. A bright source over a bright background checks that ONE, ONE clamps rather than wraps. Destination alpha
at 32 bits is untried (every blend run has been at 16).

## PM3: the device (written 2026-12-11, not yet run)

`hal/src/rg/3dlabs.c` (`rg_pm2_device`, name "3dlabs"; its context `rg/3dlabs_dev.h`) is on the SiS 6326 device's shape. In
`device.c` it is listed after the Savage4's; the SiS 6326's, on its own branch, goes between them at the merge.

- **Probe:** finds the chip, maps it, and checks the VGA's ports are real (`pm2_ports_real`); a GLOS machine's
  virtual VGA is refused with a plain reason.
- **Modes:** the layer's own, VESA DMT at 60 Hz:
  - 640x480 and 800x600 at 8, 16 and 32 bits where they fit 4 MB with 256 KB for textures;
  - double buffering and depth judged per mode (640x480x32 has both; 800x600x32 double without depth, or single
    with it);
  - no depth at 8 bits;
  - 1024x768 is left out until a run has shown it.
  - A pitch can be asked for when it is one of TI's widths (Glide's 1024).
- **Memory:**
  - colour A at 0, B after it, then the localbuffer at the same pitch in pixels: Z16, or Z15 + S1 when stencil is
    asked for (depth 15, stencil 1). Each is 4 KB aligned.
  - The texture heap is the rest of the 4 MB (DGL_TEXHEAP_KB caps it).
  - Opened, both colour buffers are black (the mode set clears A) and the localbuffer is at its farthest (FFFF, or
    7FFF with the stencil 0).
- **Swap:** the blank's start (`pm2_vsync_wait`), ScreenBase written there (PM2FLIP: taken within 31 µs), then waits
  until it is taken (bounded). Whether vsync was asked or not: no third buffer yet. (Since 2026-12-13 the flip is
  queued in the command stream instead, and since 2026-12-14 the swap is async with the input DMA: "The 75 MHz
  default, the async swap and a frame of lead", at the end.)
- **2D, cursor, reads:** 2D is the layer's. The cursor is the RAMDAC's, its image in the RAMDAC whatever offset the
  caller gives. Reads return RGBA8 (8 bits through the mode's RGB 3:3:2 palette).
- **No window:** `window_ok` 0.
- **Close:** the 3D state's Sync, the cursor off, then the layer's restore (the engine checked, the blanked restore,
  the BIOS's mode 3), and `DGL-PM2` warnings if the engine wasn't idle or a register came back otherwise.
- **Counters:** a `DGL-PM2` line once a second beside DGL-STAT (triangles, FIFO words, polls, clock reads, retrace
  ms).
- **Builds:** librg.a; RGDEV (with libpm2, GLOS-GLW marked, in glw-check); DOS-GL's libGL.a (the layer and
  `mode/timing.c` in HAL_SRCS; without a back end DOS-GL falls back to VBE as before).
- Glide's Open Watcom OVL is PM5's: the layer isn't in HAL_OW_RG yet, and check-clib will want its C library calls
  (strlen, strcmp, strncpy in mode.c) replaced.
- **test_rgdev:** the choice order (the Permedia 2's after the Savage4's, before the TNT2's).

## PM3 on the card (the tualatin, 2026-12-11, 354f766)

PM2TRI 51/51 (blend-recipes 10/10, 0 of 1760 off each). RGDEV `dev=pm2` at 16 bits passed every mode (640x480
pitch 640, double, depth 16; heap 1843200..4194304). At 32 bits its draw/swap line failed against a 16-bit model:
RGDEV's model is 8888 at 32 bits since 459ca43, so that line now means something.

## PM4: DOS-GL's back end (written 2026-12-11, not yet run)

`gl/src/backend/3dlabs/backend.c` (`dgl_pm2_backend`, chosen for the pm2 device by `backend_for`), on the SiS 6326 back
end's shape: GL's vertices clipped in clip space (a guard band of 4), projected, culled and offset on the host, then
sent as window-space floats to the Delta (`pm2_tri`).

- **Texturing:** one unit, no mipmaps on the chip. Each level is its own map; the host picks the level and the
  filter bit per piece of triangle. GL's lambda (rho from the coordinates' screen gradients, in level 0's texels;
  c = 0.5 for LINEAR over NEAREST_MIPMAP_*) at each corner. Where the corners disagree the triangle splits in four,
  up to four deep (`DGL_PM2_SPLIT=0..4`; 0: one level a triangle, its centroid's). The deepest pieces take their
  centroid's. *_MIPMAP_LINEAR is the nearer level (no trilinear). This is Glide's Voodoo model
  (`glide/src/backend/share.c`'s mg_split) on GL's vertices.
- **Formats** (all measured in PM2TRI): RGB565, ARGB1555, ARGB4444, ARGB8888.
  - Unsized RGBA at 16 bits goes by its texels' alpha (565 opaque, 1555 cut-out, 4444 otherwise).
  - Luminance, alpha and intensity are CI8 through the texel LUT; the LUT also carries the modulate recipes'
    alphas.
- **Alpha** is flat on the chip (the top vertex's). Each piece is sent with its corners' mean alpha. Where alpha
  matters (blending by it, the alpha test) and the corners differ by more than a sixteenth, the triangle splits
  in four, up to three deep.
- **The alpha test, by the chroma test.** TI 5.9.1 and ChromaBounds: Texel0's four components are tested, all
  8 bits each. The YUV unit sits before the Localbuffer Write, so a rejected fragment writes no depth or stencil.
  The bounds go on alpha alone, RGB anything, and the fragment is rejected. Under MODULATE the reference is
  divided by the piece's flat vertex alpha.
  - Untextured and DECAL pieces are tested on the host (their alpha is the vertices').
  - This replaces the plan's keyed texture variants. Those would write depth under their invisible texels (as the
    ViRGE's Glide does), and they need blending on.
  - PM2TRI's new `chroma-alpha`, `chroma-alpha-lin` and `chroma-alpha-mod` cases measure the alpha bounds:
    NEAREST, LINEAR (is the filtered texel tested?), and under MODULATE (is it the texel's alpha, before the
    vertex's?). If they fail, the keyed variants come back.
- **Blending:** the recipes of "Blending for PM4" (above), with these listed approximations:
  - modulates of a coloured source by its luminance;
  - ONE, ONE_MINUS_SRC_COLOR by the source's luminance;
  - SRC_ALPHA, ONE of a texture with alpha without the texel's alpha (premultiplying a variant is left out);
  - ZERO, SRC_ALPHA and ONE_MINUS_SRC_ALPHA, SRC_ALPHA of a texture with alpha by the vertices' alpha;
  - DST_COLOR, SRC_COLOR (2x) as a modulate;
  - other pairs with destination ONE as ONE, ONE, the rest as SRC_ALPHA, ONE_MINUS_SRC_ALPHA;
  - destination alpha read as 1 (at 32 bits too: no blend of the chip's reads it).
  - Each is said once by a `DGL-WARN pm2:` line when it's drawn.
- **Depth and stencil:** Z16, or Z15 + S1 when the program asks for stencil (GL_STENCIL_BITS 1). GL's eight
  functions, the stencil's six operations on its one bit, its compare and write masks (StencilData bits 8 and 16).
  The depth test is off when GL's is, so nothing is written then (as GL has it).
- **Fog:** per vertex, TI's direction (f = 1 none). Triangles split where it changes by more than a tenth (three
  deep), as the TNT2's and SiS's. Fog under a darkening or modulating blend is left off (GL fogs the source, which
  those recipes make black).
- **Colour mask:** FBHardwareWriteMask, the SGRAM's per-bit masks (TI 5.10.7; they work with block writes too, 5.3.6). At
  16 bits a channel's bits are masked; at 32 bits alpha's too.
- **Clears:** block fills of the drawn buffer and the localbuffer, in GL's scissor, through the write masks (the
  depth's 15 or 16 bits and the stencil's bit 15 apart), then a WaitForCompletion. The layer's
  `pm2_3d_clear_rect` makes the user scissor the rectangle meanwhile (it clips block fills, TI 5.4.1), and turns
  texturing off meanwhile (TI 5.8.7: with texturing on, a block fill reads its mask as a texture).
- **Lines and points** are quads. 8-bit modes draw nothing in 3D (a `DGL-WARN`); their clears are the device's 2D
  fill.
- **Textures** live in the device's heap, written by the CPU after a Sync, and evicted oldest first. A sub-image
  makes the texture again at its next use.
- **Caps:** one unit, 1024 x 1024 at most, nothing else advertised.
- **Conformance:** no `3dlabs` class yet. Its entries come from the first run, each one measured.

The layer gained `pm2_3d_write_mask`, `pm2_3d_stencil_masks`, `pm2_3d_clip` (the user scissor), `pm2_3d_chroma_bounds`
and `pm2_3d_clear_rect`. `pm2_3d_clear` is now the whole target through `pm2_3d_clear_rect`.

## PM4 on the card: the first conformance run (the tualatin, 2026-12-11, 8005b78)

PM2TRI `only=chroma-alpha` passed all three cases: the chroma test's alpha bounds work as TI says, so the alpha
test stays on it. t76's alpha0 check passed too (no pixel under alpha-0 texels changed). RGDEV `bpp=32` passed in
full.

Conformance was 67/76 at 16 bits and 66/76 at 32. Every failure was a picture (each run itself passed). The causes:

| Test | What failed | Cause | Now |
|---|---|---|---|
| t20, t22, t24, t28, t30, t21 (C), t25 (x1) | single-unit lightmap passes | DST_COLOR, ZERO, ZERO, SRC_COLOR and ZERO, ONE_MINUS_SRC_COLOR with **coloured** textures were drawn by the luminance | fixed: a channel at a time |
| t09 (top-right, bottom-right) | coloured modulates, untextured | the same | fixed: a channel at a time |
| t09 (top-left, bottom-middle) | blending by a varying alpha | flat alpha in pieces (mean of corners, 4-way splits three deep): steps up to 0.1 | fixed: slices of 1/32 |
| t76 (frame 0) | rims round the additive clouds | SRC_ALPHA, ONE of a texture with alpha drew without the texel's alpha | fixed: the premultiplied copy |
| t27 (32 bits) | the 1024 x 512 frame copy drawn untextured | unsized RGB stored as 8888 at 32 bits (2 MB, the heap ~1.1 MB), though the front end holds it as RGB565 | fixed: 565 (1 MB), and any 8888 copy that can't fit falls back to 16 bits |
| t09 (bottom-left) | ONE_MINUS_DST_COLOR, ZERO | no blend of the chip's has a source factor that reads the destination | classed (`3dlabs`) |
| t25 (x2, x4, unit 0's x2) | DST_COLOR, SRC_COLOR and DST_COLOR, ONE | the same: no source factor reads the destination | classed (`3dlabs`); DST_COLOR, ONE now keeps the destination (was additive, which washed out to white) |

**A channel at a time.** ZERO, SRC_COLOR (and DST_COLOR, ZERO), ZERO, ONE_MINUS_SRC_COLOR and ONE,
ONE_MINUS_SRC_COLOR are drawn as up to three passes. Each pass writes one channel through the SGRAM's write mask
(FBHardwareWriteMask, TI 5.10.7):
- dst × S as 84 with a black source of alpha 1 − Sk;
- dst × (1 − S) as 84 with alpha Sk;
- S + dst × (1 − S) as 81 with alpha Sk.

Where Sk comes from:
- **Textured:** Sk is the texel's channel, read through a CI8 copy whose index is that channel, the LUT turning
  the index into the pass's alpha. That's three bytes a texel beside the texture, made on first use.
- **Under coloured vertices (MODULATE):** the vertices' Ck multiplies in through the vertex alpha. For dst × S,
  where a product can't be an alpha 1 − TkCk, there's a second pass a channel (dst × Tk, then × Ck).
- **Untextured:** Sk is the vertices' channel, sliced flat (above).

A grey source (a luminance or intensity texture, a grey RGB one, or no texture, under grey vertices or REPLACE)
stays one pass. GLQuake's luminance lightmaps are one pass with no masks, as before.

With several passes, only the last one writes depth and stencil. Every pass sees the depth and stencil the first
one did, so they cover the same pixels. `DGL_PM2_MODULATE=lum` puts back the one-pass luminance version (faster,
monochrome) for a game that wants speed.

**SRC_ALPHA, ONE:**
- Untextured, or textured without alpha: the vertices' colour times each slice's alpha, sent with alpha 0
  through 81. Per vertex, the products had been Gouraud-interpolated: up to 44 levels off on the host test's
  triangle.
- A texture with alpha: a premultiplied copy (its colour times its alpha). A CI8 texture is premultiplied through
  its LUT instead.

**The host test** (`gl/tests/unit/test_pm2be.c`, in the gl host tier) runs the back end's own validation and
drawing against a model of the chip at the layer's interface:
- flat alpha (the top vertex's), Gouraud colour;
- NEAREST texels through the LUT;
- MODULATE, DECAL and COPY;
- the three blends and the write masks.

It draws one triangle over a known background and compares it with GL's result. It covers 84 by a varying alpha,
SRC_ALPHA, ONE, the colour recipes untextured and textured, a luminance lightmap, a texture with alpha, the alpha
test, and depth written by the last pass only. It also checks that no pass covers a pixel twice. It found the
products' error above before any card did.

**The `3dlabs` class:** t09_0 ignores the bottom-left quad; t25's frame ignores the x2, x4 and unit 0's x2 quads, at
tolerance 24 (the G400's 36 isn't the Permedia 2's). Nothing else is classed: the rest should pass as GL's, and the
next run says.

## The VGA-off guard (2026-12-11, after bench E's hang)

GLBENCH was killed at its 1,200 s limit in the middle of Toy Town, which left the card in the layer's mode. ChipConfig
read 04 instead of 26: the VGA bit (bit 1) was off, as a mode set turns it off (X's hand-over). The VGA ports were
dead and VBE had no modes. PM2PROBE then ran read-only, reached its VBE INT 10h call, and the PC hung entirely; the
BIOS probably spins on 3DAh's retrace with interrupts off. It needed the owner's reset.

The guard: if ChipConfig's VGA bit is clear at open, the card was left mid-session, and nothing may call the BIOS.
- **The layer:**
  - `pm2_chip_config()` and `pm2_vga_on()` are new.
  - `pm2_set_mode` refuses its first mode set with the bit clear: "found" would be the killed program's mode.
  - The restore's INT 10h step is skipped if ChipConfig still reads with the bit clear after the restore's own
    ChipConfig write. That write comes in the "vga" step, before the "bios" step, as it always has; the test
    checks the order.
- **The device:**
  - The probe refuses with a `DGL-ERR pm2:` line naming ChipConfig.
  - It returns `RG_PROBE_STOP`, which stops `rg_choose`: no later device is probed. Every later choice fails
    with the same reason, by name too, so DOS-GL's fallback to the VBE device (whose probe is an INT 10h call)
    can't run.
- **The probes** (`pm2u_start`) refuse with an HX-TEST `vga-on` FAIL. Their lines no longer echo through the
  BIOS's screen.
- **PM2PROBE** skips every INT 10h call when the ports aren't the card's or ChipConfig's VGA bit is clear, and
  says why. It reads the ROM image only.
- **Not covered:** DOS itself still prints through INT 10h's teletype. In the hung run, those lines came out
  before the VBE call, so the teletype returned.
- **Watch:** a GLOS desktop whose own VBE mode turns ChipConfig's VGA bit off would be refused the same way in
  the system VM. Bench E's GLOS should show whether its VBE modes keep the bit.

## Toy Town at 0.5 fps: the texture heap (df5e1b7's GLBENCH run, 2026-12-11)

The run: Canyon 7.57 fps (3,032 triangles a frame, ~97 K pieces a second). Toy Town about 0.5-0.8 fps: ~24 K pieces
and ~0.96 M FIFO words a second, against Canyon's 97 K and 3.4 M, with as many polls (~450 K a second) as Canyon's.
The chip was waiting, not busy: the host was uploading.

**Toy Town's textures don't fit a 4 MB card's heap.** GTOWN.PAK holds 35 images:
- the base textures: 2.9 MB at 16 bits with their mipmaps (HOUSE and CIVIC are 512 x 512, 682 KB each);
- 21 lightmap pages: 1.66 MB at RGB565.

A single street-level view uses grass, road, pave, house, civic, roof and the props atlas: 2.1 MB before any page,
in a heap of ~2.2 MB at 640x480x16. On one texture unit each page is drawn by DST_COLOR, ZERO. df5e1b7 gave each
page its plain copy (2 bytes a texel) **and** three CI8 channel copies (3 bytes): 5 bytes a texel, 320 KB a
256 x 256 page. Eviction was oldest first. With a frame's textures over the heap, oldest-first evicts each texture
just before it is drawn again, so **every bind uploaded**: the CPU's conversion, a Sync and the PCI writes, several
MB a frame.

The changes (`backend.c`):
1. **Frame-aware eviction.** Cold textures go first, oldest first: those not drawn in this frame or the last. A
   frame is a swap (front_is_a), or a depth clear when single-buffered. When every resident texture is in use, the
   most recently used goes instead. A frame's cyclic use then reloads about what doesn't fit, not everything.
   - The host test: six 32 KB textures in a 160 KB heap, drawn in turn, reload at most 3 a frame (oldest-first
     reloads 6).
   - Once a frame's textures fit, nothing reloads.
2. **No plain copy for a colour blend's source.** A texture drawn only by ZERO, SRC_COLOR and the like (a
   lightmap pass) gets its channel copies alone. The plain copy is made the first time it's drawn otherwise.
3. **Luminance where the heap is short.** The channel copies are made only if they fit with cold textures evicted
   alone; else the luminance copy (one byte a texel) is made and kept so, with a `DGL-WARN pm2` line once. The test
   counts `lum_falls`.
   - The coordinator's question: is luminance acceptable as the default for lightmaps when the heap is short? Yes,
     as the fallback under pressure: a thrashing heap costs ~10x the frame rate, monochrome light costs colour.
     Not as the default when there is room.
   - It's listed among the approximations. Toy Town's dusk lightmaps lose their warmth that way.
4. **Smaller levels where the heap is short.** A mipmapped texture that wouldn't fit with cold textures evicted
   alone leaves out its top levels, as GL_TEXTURE_BASE_LEVEL would, down to 128 on its longer side at the least.
   HOUSE and CIVIC go from 682 KB to 170 KB each. The level choice per piece follows, because lambda is measured in
   the stored base's texels. `DGL-WARN pm2` says it once.
5. **A draw's colour passes batched.** The pieces of one draw (up to 128) are kept and drawn a pass at a time:
   each pass's write mask and texture go once per draw, not once per triangle.
   - The passes' products commute, so the result is GL's.
   - Where depth or stencil is written, each piece is drawn whole first: only its last pass writes, and a later
     piece sees the earlier one's depth.
6. **A `DGL-PM2TEX` line once a second** beside DGL-STAT: frames, uploads, upload_kb, evictions, colour_passes,
   lum_falls, pieces. The next run says what's left.

**The fog warning** (`fog with a darkening or modulating blend not drawn`). Toy Town's lightmap pass in a fogged
cell is DST_COLOR, ZERO under **white** fog ("its fog white", t_town.c): GL fogs the source towards white, so the
haze shows through. That pass is now drawn: GL's dst × (f S + 1 − f) is dst × (1 − f (1 − S)), so the fog factor
multiplies the pass's alpha (84, black source) and the chip's fog stays off. ZERO, ONE_MINUS_SRC_COLOR under black
fog is folded the same way. Other fog colours under a colour blend still aren't built (said once).
- ZERO, ZERO, ZERO, ONE_MINUS_SRC_ALPHA and ZERO, SRC_ALPHA no longer warn: their source colour is multiplied by
  zero, so fog changes nothing.
- The host test checks all three fogged cases against GL's result.

**Found by the host test meanwhile.** Slices cut a shared edge from its end with the lesser x (then y), so a
neighbouring triangle (whose vertices come in another order) cuts it at the same bits. Before, it was the
lower-numbered vertex.

## In a GLOS machine (2026-12-11: GLQuake from a batch on bench E, GLOS API 2.22)

GLQuake started from a batch ran in an NDOS machine. DOS-GL fell back to VBE (`the VBE BIOS has no 640x480 mode at
16 bits`), and the machine never took the screen: the log has no `GLOS-NDOS full` line.

**Our order was already machine-safe** (the rule of RetroGPU main's 906943b):
- **Device probe:** `pm2_find` reads PCI configuration only, then `pm2_map` maps region 0 and the frame buffer
  (reads only, no configuration write). Only after that come ChipConfig through MMIO (the VGA-off check, f666a8e)
  and the ports' check (`pm2_ports_real`, port 3C8h).
- **SR05 and GR09** are read only by the first mode set's `pm2_state_read`, after the maps.
- **Probes:** `pm2u_start` follows the same order.
- **PM2PROBE:** maps region 0 before its port test; its SR05/GR09 and VBE come after it.

**What stopped it is GLOS's side: it doesn't know the Permedia 2 as the PC's display.**
- In a machine, DPMI 0800h maps only the display card's memory BARs (`ndm_lfb_ok`, kernel/vm/ndm.c), and that
  card comes from `pci_lfb_range` (kernel/drv/pci.c).
- `pci_lfb_range` takes a display-class device's first *prefetchable* memory BAR of 1 MB or more. Its only
  exceptions are Matrox's and S3's BAR 0 and the Savage4's BAR 1.
- All three of the Permedia 2's BARs are plain memory BARs, none prefetchable (PM2PROBE: bar0 e6000000 the 128 KB
  of registers, bar1 e5800000 and bar2 e5000000 the two 8 MB apertures).
- So `ndm_card()` is NULL, every map of the card's BARs is refused in a machine (0x8021), and `pm2_map` fails
  before any port is touched.
- **The fix belongs in GLOS:** a Permedia 2 case in `pci_lfb_range` (104C:3D07 and 3D3D:0007; 3D3D:0009 is the
  2v). BAR 2 is the frame buffer (X's region 2; BAR 1 is the other aperture onto the same memory), capped at the memory's size
  (4 MB here; MemConfig's banks x 2 MB) or 8 MB. Region 0 (BAR 0) is then reachable too, as the "other memory BARs
  of that card" (N6g.2).

**Here:**
- `pm2_map` now records why it failed (`pm2_map_fail`, `pm2_map_why()`: decoding off, region 0's map refused, a
  reset under way, all ones, the frame buffer's map refused).
- The device says every refusal in a `DGL-PM2` line: the map's reason, or the ports still virtual.
- The probes' `map` test names the reason.
- Next time, a machine's refusal reads plainly instead of as VBE's missing mode.

## Toy Town's pieces: where 25 K a frame came from, and the cuts (ed483b7's run, 2026-12-11)

ed483b7 on the tualatin: GCANY 7.49 fps, GTOWN 3.41 (up from 0.5), conformance 76/76 at 16 bits. In GTOWN,
DGL-PM2TEX showed ~25 K chip triangles a frame, ~6.7 K of GLBENCH's triangles a frame, and ~130 colour passes.

**The replay.** `gl/tests/unit/pm2town.c` (`make -C gl build/host/pm2town`, then `build/host/pm2town GTOWN.PAK
[frames=N] [lum] [split=0..4]`) replays Toy Town's world through the back end on the host, counting rather than
drawing:
- the pack's sky (dome, then clouds by alpha) and its cells (the base pass, then the lightmap page by DST_COLOR,
  ZERO under white fog, beyond the fog's start hazed);
- the camera at N times on the story's keyed flight; the props atlas alpha-tested;
- not replayed: vehicles, people, trees and props' instances, the sun, glows and shadows.

The back end counts each step by the kind of draw: plain, a colour blend's passes, blended by alpha. It also prints
the counts on the card, as a `DGL-PM2CUT` line once a second.

**ed483b7, a frame on average (24 frames, the world alone):**

| kind | GL triangles | after fog's splits | drawn (culled out) | after the level splits | passes | slices | chip |
|---|---|---|---|---|---|---|---|
| plain | 4,437 | 6,881 (x1.55) | 1,718 | 13,074 (**x7.61**) | x1.00 | x1.00 | 13,074 |
| colour | 1,794 | 2,145 (x1.20) | 873 | 3,975 (**x4.55**) | 10,605 (x2.67) | 11,726 (x1.11) | 12,846 |
| alpha | 66 | 66 | 16 | 278 (x16.8) | | | 278 |

Of ~26 K chip triangles:
- **~21 K came from the level splits**: four-way, four deep wherever a triangle's corners wanted different
  levels or filters;
- ~2 K came from the colour passes themselves (three channels);
- ~2 K came from fog's splits and the fogged lightmap pass's slices.

**The cuts:**
1. **A slice a level, not four-way splits.** A triangle is cut where GL's lambda crosses a class boundary (the
   switch from magnification, each level's k + 0.5).
   - The crossing is found along each edge by bisection on rho squared (`lod_cross`): lambda along an edge is far
     from linear under perspective. A receding floor's runs from 3 to 12 over a third of its height.
   - The crossings are joined straight across, and each slice is drawn with its middle's class.
   - Edges are cut from their end with the lesser x, so neighbours agree.
   - The host test's receding floor: 4.6% of its pixels one level off GL's per-pixel lambda, none more than one.
   - `DGL_PM2_SPLIT=0` still gives one class per triangle (its centroid's).
2. **Fog split only where it matters.** The chip takes the fog factor linear in screen space, GL in the eye's
   space. Along an edge from w to r·w with the factor changing by d, screen-linear is off by at most
   d·(√r − 1)/(√r + 1).
   - A triangle is split where that exceeds 1/32. Far cells, whose w hardly changes, no longer split.
   - The old rule (a change of a tenth) is kept where fog multiplies a varying vertex colour inside a colour
     blend's alpha: a product of two planes, which the slices take as one.
   - The host test's hazed floor (1.1 to 30 deep): worst 10.7 of 255.
3. **A colour blend's fog-only slices at 1/16** (the haze off by 1/32 at most, about 8 of 255), not 1/32.

**After, the same replay:**

| kind | drawn | after levels | passes | slices | chip |
|---|---|---|---|---|---|
| plain | 1,473 | 2,002 (x1.36) | x1.00 | x1.00 | 2,002 |
| colour | 730 | 840 (x1.15) | 1,638 (x1.95) | 1,953 (x1.19) | 2,268 |
| alpha | 16 | 28 | | | 28 |

That is about **4.3 K chip triangles a frame instead of 26 K** (−84%), and texture sends drop from 7,221 to 1,319
a frame. The colour passes (x1.95) are now the largest multiplier left; `DGL_PM2_MODULATE=lum` takes them to one
pass.

**Not done: one CI8 copy with a LUT per pass.** It would save memory (1 byte a texel for a lightmap, not 3), but
GTOWN's heap is now steady: no uploads a frame, one luminance fall-back in the run. It would cost three LUT loads
(768 words) per lightmap draw, ~28 K words a frame. It's worth doing only if a game's heap is short with the
three copies.

## Speed, lines and mode switches (bdd749a on the tualatin, 2026-12-13; the owner watching)

**What the run showed:**
- GLQuake in an NDOS machine (GLOS's `pci_lfb_range` now knows the card): 5.95 fps.
- GLBENCH: GCANY 10.99 fps, GTOWN 5.90. Conformance 16: 76/76.
- The CPU alone (DOS-GL's software renderer into memory, same PC): GLQuake 3.37 fps, GCANY 7.12. The card is only
  1.5-1.8x faster.
- The owner saw three things:
  - the speed;
  - horizontal lines on walls and buildings, some flickering at different rows, others fixed on a texture and
    moving with it;
  - stale pictures at mode switches (a still frame of Canyon at the end of Toy Town, before text).

### Where the time goes (A)
- **The chip is the limit, not the host.** Every scene's DGL-PM2 line shows ~1.2-1.4 million polls of InFIFOSpace a
  second, whatever its triangle count:
  - GLQuake: ~2,500-7,700 chip triangles and ~100-280 K FIFO words a second;
  - Canyon: ~12-14 K and ~480 K.
  - At ~0.5 us a PCI read, the host spends most of each second waiting for room in the FIFO.
- GLQuake's frame (~1 M pixels written at 640x480: the walls, their lightmap pass, the models) at 5.95 fps is
  ~6 Mpixels a second. A Permedia 2 should texture several times faster.
- **So the per-pixel work costs too much.** TI names two layouts for this:
  - textures in subpatch mode ("improves the performance of typical texture mapping", TextureMapFormat bit 17);
  - a patched localbuffer ("typically results in more efficient memory bandwidth utilization", LBReadMode
    bit 19).
  - Neither was used. SGRAM pages are 2 KB, and linear textures and depth break pages on every step down a span.
- **PM2FILL (new)** measures the chip's rates case by case at 640x480x16, so the next run says which costs:
  - big triangles flat, Gouraud, with depth (plain, patched);
  - textured NEAREST and LINEAR, 1:1, minified 4:1, in perspective;
  - RGB565, ARGB8888, CI8 through the LUT;
  - minified with subpatch mode (picture wrong, time right);
  - blended, fogged, all at once (GLQuake's lightmap pass), all with the localbuffer patched;
  - the same with the host's FIFO waits changed (a pause between polls; waiting for 128 words of room);
  - tiny triangles (set-up and host rates);
  - the host's words a second and the cost of an InFIFOSpace read.
- **DMA** (TI's DMAAddress/DMACount from DOS memory) wouldn't be the win:
  - it would free the host while the chip works, but the host already waits most of the time;
  - the gain is bounded by the host's share of a frame (maybe a fifth to a third), against the 3-4x the 20 fps
    aim needs;
  - in a GLOS machine its physical addresses need VDS.
  - It stays for after PM2FILL, if the chip's rates turn out good and the host's work is what's left.
- **Done meanwhile:**
  - **The FIFO's room remembered** (`pm2_fifo_wait`): a reservation within the room last read, less what's been
    reserved since, needs no read. That was one PCI read per triangle. The DGL-PM2 line counts `fifo_reads`;
    the layer test's overrun check holds.
  - `pm2_fifo_backoff_us` and `pm2_fifo_burst` (0 by default) are the FIFO variants PM2FILL tries.
  - **`DGL_PM2_ZPATCH=1`** patches the localbuffer (`pm2_3d_lb_patch`; its block fills through the frame buffer
    unit in patch mode 0). Only the chip touches the localbuffer, and the device's open fills it with one value,
    so it's safe in any layout. It stays off until PM2FILL's z-patch cases say it pays.

### The lines (B)
Two causes found in TI's manual, both fixed:
1. **Stale destination reads after reads were turned on** (TI 5.10.1): "Incorrect data can be read if reads are
   enabled but the same data had just been written with reads disabled. To avoid this problem, a
   WaitForCompletion command should be sent after enabling reads, but prior to the next primitive."
   - Every blended pass after an opaque one did exactly that: GLQuake's lightmaps over its walls, Toy Town's over
     its houses.
   - The first spans of each such pass blended onto stale pixels. They sit fixed where the same draw order
     repeats, and flicker where the timing doesn't.
   - The layer now sends a WaitForCompletion after each FBReadMode (and LBReadMode) write that turns reads on.
   - `pm2_3d_clear_rect` now turns the target's reads back on before its wait, not after.
   - The layer test checks both, and that no wait is sent while reads stay on.
2. **Unfinished frames shown** (TI 4.4.2): the swap wrote ScreenBase from the host at the blank, while the frame's
   last triangles could still be queued: "it is possible for the host to update it, and for the buffer swap to
   happen, before PERMEDIA has completed rendering the last frame".
   - The swap is now **SuspendUntilFrameBlank through the FIFO** (PM2FLIP's red phase proved it on the card, its
     data in ScreenBase's 8-byte units). The chip finishes the frame's writes, waits for the blank, shows the
     buffer and holds later frame-buffer writes until then, while the host goes on.
   - `DGL_PM2_SWAP=host` is the host's flip, now after a Sync.

### Mode switches (C)
- **At the open:** the mode set leaves the RAMDAC's output off (`pm2_keep_blank`, DACPowerDown).
  - Both colour buffers and the localbuffer are cleared, as before.
  - The output comes on only with the first frame: after the first swap's flip has been taken (a Sync, then
    GPPending waited out, bounded).
  - Single-buffered contexts come on at the open, cleared.
- **At the close:** the output goes off at once (`pm2_blank(1)`), before the engine check and the restore. The
  restore turns it on after the BIOS's mode 3, as before.
- `test_pm2_mode` checks the kept blank, its release, and the restore's unblank.

## c189cd9 on the tualatin (2026-12-13): the lines are the slices; a blank that works; the speed ceiling

**The lines are the mip-level slicing.**
- GLQuake with `DGL_PM2_SPLIT=0` showed none (the owner confirmed), at 6.17 fps against 6.08 with the slices.
- One level per triangle (its centroid's) is now the default. `DGL_PM2_SPLIT=1..4` keeps the slices as an opt-in
  until they're crack-free.
- Their vertices on an edge a neighbour shares are the slicer's own, so they're T-junctions against the
  neighbour's. Each slice also re-sends the texture with its own repeat shift.
- The read wait (TI 5.10.1) and the queued swap stay: both are TI's rules.

**DACPowerDown doesn't blank this board.** Junk frames still showed at every switch and at exit, so nothing relies
on it now. Instead, whatever the GP will show is cleared black by the CPU before it can be shown:
- **The mode set:** a "clear" step just before the "switch" (VideoControl on, SR05 the GP's display, ChipConfig the
  SVGA off).
  - It zeroes the mode's screen memory (buffer A) through the aperture; the bypass's mask is already all ones.
  - The VGA's text goes black meanwhile, its memory being the same.
  - The device then clears B and the localbuffer with the engine, as before. The first swap shows the first frame.
- **The restore:** a "clear" step right after the RAMDAC's (ineffective) blank and the cursor's off.
  - It zeroes what ScreenBase shows, and the first two buffers (the device's A and B, where ScreenBase goes back
    to its found 0 in the timing step).
  - The GP shows black through the clock, RAMDAC, palette and timing steps.
  - The video memory write-back moves to after the "vga" step (ChipConfig's SVGA on, SR05 the VGA's display), so
    the VGA shows its text coming back (black until then), not the GP showing it as pixels.
  - Then the memory step (apertures, BypassWriteMask), the BIOS's mode 3 and the (ineffective) unblank.
  - The write-back still comes before BypassWriteMask goes back to the found 69ADF30Eh (all bits through).
- VideoControl's enable off was the other choice. It loses the sync, and the monitor takes a moment to find it
  again; the clears don't.
- `test_pm2_mode`: the screen's memory black after the mode set, its clear before the switch, the restore's clear
  before the clock, the write-back after SR05; the restore leaves video memory exactly as found, as before.

**The speed: PM2FILL's rates (Mpixels a second at 640x480x16).**

| case | Mpix/s | case | Mpix/s |
|---|---|---|---|
| flat | 49.4 | tex LINEAR minified 4:1 | 12.2 (subpatch 8.4) |
| Gouraud | 49.4 | tex in perspective | 15.8 |
| depth (patched) | 44.9 (44.3) | tex ARGB8888 | 9.4 |
| tex NEAREST (565) | 24.9 | tex CI8 (LUT) | 24.0 |
| tex LINEAR (565) | 18.9 | tex + depth | 15.1 |
| blend | 14.1 | fog | 18.9 |
| all (perspective, depth, fog, blend) | 10.6 | the same with patched Z, backoff, burst | 10.6 |

Other rates: tiny triangles 367 K a second (260 K textured with depth); the host 8.1 M words a second; an
InFIFOSpace read 0.55 us.

What this shows:
- **It's fill-bound.** Not set-up (367 K triangles a second), not the host's writes (8 M words a second).
- The memory layouts don't help: patched depth is the same, and subpatch is worse.
- The FIFO waits' variants change nothing.

**The levers left, and the ceiling:**
- **CI8 textures through one shared LUT.**
  - Bilinear CI8 runs at 24.0 against RGB565's 18.9: +27% on the textured passes.
  - GLQuake's textures (and its models' skins) all come from Quake's 256-colour palette.
  - DOS-GL could keep any texture whose colours fit one shared palette as CI8, the LUT reloaded only between the
    textured passes and the lightmap pass's.
  - About +15% on GLQuake's frame.
- **Overlapping the host and the chip.**
  - The FIFO holds ~6 triangles, so the host's transform and set-up and the chip's fill mostly take turns.
  - At ~1.3 M polls a second x 0.55 us, the host is busy ~28% of each second, serial with the chip.
  - A command buffer the chip fetches itself (DMA from DOS memory, VDS in a GLOS machine) would overlap them.
  - At most ~+25-35%. This is the one place DMA pays: not for the host's write speed, which is plenty, but for
    the overlap.
- **Avoiding ARGB8888.** It runs at 9.4 Mpix/s.
  - RGB stays 565 and RGBA goes 4444/1555 at 16 bits already.
  - 32-bit contexts still use 8888 for RGBA; that's the 32-bit tier's cost.
- **Fewer passes.**
  - GLQuake's luminance lightmaps are already one pass.
  - Coloured lightmaps (Quake 2) take three; `DGL_PM2_MODULATE=lum` takes them to one.
  - The single-unit lightmap pass itself can't go.
- **Resolution.** Fill scales with pixels: 512x384 is 64% of 640x480 (×1.5), 400x300 39% (×2.2).
- **The ceiling at 640x480 for GLQuake, with all of the above:**
  - ~1-1.5 Mpixels a frame: the textured pass with depth at ~19 Mpix/s (CI8), the blended lightmap pass at ~12,
    the rest at ~15.
  - Roughly **10-13 fps**, against 6.2 now.
  - 20 fps at 640x480 isn't in this chip's fill rate with bilinear filtering, depth and a blended lightmap pass.
  - It is at 512x384 or below, or with point sampling (NEAREST at 24.9: GLQuake's own `gl_texturemode`).

## The clock (2026-12-13): the chip ran at its power-on 50 MHz

**Now (2026-12-14, the owner): DOS-GL's device raises it to 75 MHz by default on the CT6610 it's proven on, and to 83
only when asked** (`DGL_PM2_MCLK`). The details are in "The 75 MHz default, the async swap and a frame of lead", at the
end. The history follows.

PM2PROBE read Count, which runs on MClk (TI HRM 3.3.7), at **50.137 MHz**. That is TI's power-on default, 50.11
MHz from the 14.318 MHz crystal with the memory clock PLL at 1Ch/02h/02h (HRM 3.6.28-30, 5.9.2).

**Where the rating comes from:**
- TI: MClk's cycle is 12 ns at least, so 83 MHz (HRM 8.3.1).
- Creative's page: "Permedia2 graphics processor with 83MHZ clock", "4MB 100MHz SGRAM"; AnandTech: "100MHz SGRAM
  (83MHz Clock)".
- The owner: this card ran at 83 MHz.
- X.Org: sets the clock only on Alpha's secondary Gloria Synergy cards: 80 MHz (M 7Bh, N 0Bh, P 09h), BootAddress
  20h and MemConfig e6002021h. Those are the same timings as this card's a6002021h with 8 MB: CAS 2, tRCD 2 clocks
  (pm2_dac.c).
- Creative's BIOS leaves the power-on clock. Its Windows driver presumably raised it; it isn't archived.
- The BIOS image hasn't been read on the host. PM2PROBE now keeps it (below); **if it holds another clock, that
  goes to the owner before anything uses it.**

MClk is the graphics core's clock as well as the SGRAM's (HRM 4.1). PM2FILL's 49.4 Mpixels a second flat is one
pixel a clock at 50 MHz.

**`pm2_mclk_*` (hal/src/3dlabs/mclk.c):**
- **measure:** Count's rate against the host's clock.
- **set:** to at most 83 MHz, at or just below the asked frequency. 83 gave M 139, N 12, P 1: **82.93 MHz** (since
  the SGRAM's sheet, below: M 23, N 2, P 1, 82.33 MHz, and the timings in its table, not this one)
  (VCO 165.9).
  - It refuses unless the clock found is the power-on 50.11 MHz, the only value it can put back exactly (the
    PLL's registers are write-only).
  - The engine is synced, then the SGRAM's timings for the new clock are written while the clock is still low:
    BootAddress (the mode register's CAS latency), then MemConfig, which reboots the memory. This is TI's order:
    "load the boot address, then change this register to match" (3.3.4).
  - Then M, N and P, one at a time, in the order whose in-between clocks stay lowest: raising, N, M, P (nothing
    above 83); lowering, M, P, N (nothing above 50). P goes with bit 3 set, as X writes it.
  - Then the lock is waited for (33h bit 4, 1 ms then up to 100 ms). No lock: everything is put back.
- **The timings at 83 MHz** (MemConfig a6002021h becomes **a9c340c2h**, BootAddress 20h becomes 30h): each a time
  rounded up to clocks, with the fields as HRM 4.1 defines them:

  | Timing | Time | Clocks at 83 MHz | Field | Source |
  |---|---|---|---|---|
  | tRCD | 30 ns | 3 | 1 | a -10 part's |
  | tRP | 30 ns | 3 | 2 | a -10 part's |
  | tRAS | 60 ns | 5 | 2 | a -10 part's |
  | tRC | 120 ns | 10 | 8 | TI's 50 and 66 MHz tables |
  | CAS latency | | 3 | | TI's -12 table at 66 MHz (the -10 one keeps 2) |
  | Read-to-write dead cycle | | | on | TI's 66 MHz tables |
  | Refresh period | the BIOS's | 24 becomes 39 | | |

  - The refresh period is kept the BIOS's in time and never longer: the count is scaled by the clock and rounded
    down. The HRM gives the count's unit as both 32 clocks (3.3.4) and 16 clocks (4.1.8); scaling works either way.
  - The banks, burst-of-one, bank delay, row charge and block write are kept as the BIOS set them.
  - This is slower than X's 80 MHz settings (CAS 2, tRCD 2): stability first. X's are the faster step to try once
    83 MHz has proven itself.
- **restore:** the power-on clock (1Ch/02h/0Ah, lock waited for), then the BIOS's BootAddress and MemConfig, so the
  timings always suit the clock running.
  - `pm2_text_mode` does this first in its restore. That covers the device's close, the probes' exit, Ctrl-Break
    and fault hooks, and the restore after a failed mode set.
- **`DGL_PM2_MCLK=83`** (the device, after its mode set): off unless asked. A DGL-PM2 line gives the clock set, the
  timings and Count's rate measured, or why it refused (above 83, or a clock found that isn't the power-on one).
- **PM2FILL `mclk=83`:** a PM2FILL-CLOCK line measures the clock before (Count over 100 ms), then it's set and
  measured again, the cases run, and the clock is put back and measured once more.
- **PM2PROBE** keeps the BIOS image (`<out>\PM2ROM.BIN`), lists any `mov al,30h` / `31h` / `32h` group (where the
  BIOS might program MClk) and finds MemConfig's value in it with the bytes around it.
- **`test_pm2_mclk`** (host, on a model of Count, the PLL and the memory registers) checks:
  - the timings at 83 MHz;
  - refusal above 83 MHz, and when the clock found isn't the power-on one;
  - the timings written before the PLL, and the PLL put back before the timings;
  - no write in between asking for more than 83 MHz (or 50 when lowering);
  - Count's rate following each change;
  - set and restore twice in one run;
  - a PLL that doesn't lock, put back.
- **A killed program** leaves the clock raised, with timings that suit it. The next open refuses to raise it again,
  because it can't know the power-on value. **GLOS's guard should put it back the same way:**
  1. RAMDAC 30h = 1Ch, 32h = 0Ah, 31h = 02h (the lowering order); wait for 33h bit 4.
  2. BootAddress 20h.
  3. MemConfig as found (a6002021h on this card).

**The texture path's other settings:**
- TextureReadMode has no speed options beyond the filter.
- TextureMapFormat's subpatch was slower in PM2FILL (8.4 against 12.2 minified).
- FBReadMode's patching is for buffers that aren't shown, and the patched localbuffer gained nothing.
- MemConfig's single-cycle block write (bit 21) is off as the BIOS left it. It only speeds the block fills (the
  clears) and depends on the SGRAM, so it stays off.

**Texture uploads (2026-12-13):**
- Each level's write synced first (`pm2_tex_load`), so a mip chain drained the engine once a level, with nothing
  drawn between the levels.
- The FIFO module now keeps `pm2_quiet`: set when a Sync comes back, cleared by any FIFO write. A texture write
  syncs only when something was queued since, so a chain costs one Sync.
- c189cd9's GLQuake demo1 made 1,725 uploads in 970 frames (about 1.8 a frame, five or six levels each), so about
  nine Syncs a frame become two. Each Sync stalls the CPU until the chip drains, and the chip idles while the CPU
  writes.
- The writes themselves are the CPU's, through the aperture: 38 KB a frame on average (320 KB in the busiest
  second).
- What would remove the remaining stall:
  - the texels through the FIFO, ordered behind the drawing, so no Sync at all, at one FIFO word per one or two
    texels;
  - or knowing the evicted blocks' last use is finished (the queued swap's suspension passed), so the write can
    go ahead.
  - Neither is worth it until uploads are a visible share of the frame: the DGL-PM2TEX lines give the counts.

## 28b843e on the tualatin (2026-12-13): 83 MHz fast, GLQuake stopped after 9 s; the SGRAM's sheet

**The runs (the owner watching):**
- **ROM:** no MClk writes (no `mov al,30h/31h/32h` group). MemConfig's a6002021h sits at offset 02C8h in a register
  table (10C0h = a6002021h, 1080h = 20h, ...), so the BIOS sets the timings for the power-on clock and never raises
  it.
- **PM2FILL:**
  - at 50 MHz: as before, Count 50,108 kHz;
  - with mclk=83: M 139, N 12, P 1, Count 82,917 kHz, MemConfig a9c340c2h, put back to 50,108 kHz and a6002021h
    after; every check passed.

  | Mpixels/s | 50 MHz | 83 MHz | Gain |
  |---|---|---|---|
  | flat | 49.4 | 81.6 | ×1.65 |
  | tex-lin | 18.9 | 25.9 | ×1.37 |
  | tex-near | 24.9 | 41.3 | ×1.66 |
  | tex-8888 | 9.4 | 11.1 | ×1.18 |
  | tex-ci8 | 24.0 | 37.3 | ×1.55 |
  | blend | 14.1 | 20.0 | ×1.42 |
  | all | 10.6 | 15.4 | ×1.45 |

- **GLQuake demo1:**
  - at 50 MHz: 6.17 fps, 1,725 uploads (36.7 MB), 288 evictions;
  - at 83 MHz: 9.7, 13.4, 7.5, 12.7, 6.9 ... fps a second (the same seconds at 50: 6.3, 8.9, 8.0, 5.2); then, after
    about 85 frames, "the engine stopped": InFIFOSpace 31, FIFODiscon 80000000h. FIFODiscon's bit 31 is "Graphics
    Processor Active" (HRM 3.2.14), so the GP was busy with work queued and took nothing from the FIFO for the
    second the wait allows: a stall inside the chip, not the host.
  - The close put the clock back (`pm2_text_mode`'s first step) but said nothing; the prompt came back. The device
    now says it at every close (`DGL-PM2 mclk put back: ..., measured <kHz>`).

**NEC's sheet for the SGRAM** (the owner read NEC 10 ns parts on the board):
- The part is the uPD481850: 8 Mbit, 128K x 32 x 2 banks, 100-pin QFP (NEC M12052EJ4V0DS00, preliminary, 4th
  edition, September 1997; retrocdn.net's copy).
- Grades: -A10 (10 ns, 100 MHz) and -A12 (12 ns, 83 MHz).

  | | -A10 | -A12 | 28b843e at 82.93 MHz | Now at 82.33 MHz |
  |---|---|---|---|---|
  | tCK at CAS 3 | 10 ns | 12 ns | 12.06 ns, CAS 3 | 12.15 ns, CAS 3 |
  | tCK at CAS 2 | 15 ns (66.7 MHz) | 18 ns (55 MHz) | | |
  | tRCD | 30 ns | 36 ns | 3 clocks, 36.2 ns | 3 clocks, 36.4 ns |
  | tRP | 30 ns | 36 ns | 3 clocks, 36.2 ns | 3 clocks, 36.4 ns |
  | **tRAS** | **70 ns** | **84 ns** | **5 clocks, 60.3 ns: under both** | 7 clocks, 85.0 ns |
  | tRC | 100 ns | 120 ns | 10 clocks, 120.6 ns | 10 clocks, 121.5 ns |
  | tRRD | 20 ns | 24 ns | the controller's (not in MemConfig) | |
  | Refresh | 1,024 in 16 ms (15.6 us) | | 39: 15.1 us (or 7.5) | 39: 15.2 us (or 7.6) |

- **28b843e's tRAS (60 ns, my "a -10 part's" guess) was under the sheet's 70 ns.** A row closed before its
  minimum active time can lose what the sense amplifiers were restoring.
  - It bites on short row openings: single accesses in a fresh row, then elsewhere. That is GLQuake's small
    triangles over many textures, lightmaps and Z. PM2FILL's large quads stay in a row (page hits).
  - It's the one setting outside the sheet. It explains corruption better than a stall, so the soak (below)
    checks memory as well as the engine.
- **The timings now** are the -A12's (tRCD and tRP 36 ns, tRAS 84, tRC 120), so either grade is within its sheet:
  MemConfig **a9c380c2h** at 82.33 MHz (28b843e's a9c340c2h with tRAS 7 clocks), BootAddress 30h.
  At 83 MHz that is one clock of tRAS more than the -A10 needs. CAS 3 above 66.7 MHz (the -A10's tCK 15 ns at
  CAS 2).
- **X's 80 MHz settings (CAS 2, tRCD 2 clocks) are outside this part's sheet** (CAS 2 needs 15 ns; tRCD 2 clocks
  is 25 ns against 30). There's no variant for them. The in-sheet way to CAS 2 is `mclk=66`: 65.86 MHz, CAS 2,
  BootAddress 20h.
- **Refresh, the coordinator's first suspect, is inside the sheet either way.**
  - TI's HRM gives the count's unit as 32 clocks (3.3.4) and as 16 (4.1.8).
  - TI's own tables (48 at 50 MHz, 65 at 66) make 15.4 us only in 16s, so 16 is the likelier. The BIOS's 24 then
    refreshes every 7.7 us, twice what the part needs.
  - The scaled count (the BIOS's period kept) is 15.1 us in 32s and 7.5 us in 16s, both under the part's 15.6
    us. The soak's static block (written once, read back once a second) would show a refresh that's short.
- **The PLL:** 28b843e's N 12 put the reference at 1.19 MHz into the phase detector. The set now takes the smallest
  N within 1% below the target: N 2 (7.16 MHz), as TI's power-on 1Ch/02h/02h, at **82.33 MHz** (M 23, P 1, VCO
  164.7 MHz).

**What the next stop will say** (`pm2_stop_why`, in the back end's `DGL-ERR pm2: at the stop:` line, the
device's, and PM2FILL's): which wait ran out; VideoControl (bit 8: a queued flip pending, the GP held for a
frame blank); LineCount twice 2 ms apart (the video's timing running); Count twice (MClk running, its rate); the
memory clock PLL's lock (RAMDAC 33h bit 4); MemConfig.

**PM2FILL's soak** (`soak=SECONDS`, instead of the cases): GLQuake's mix, frame after frame.
- Colour and Z are cleared.
- 200 world triangles: 70% of 6-24 pixels, 30% of 40-160; Z LEQUAL; fog on half; LINEAR from eight 256 x 256 maps.
- Two 64 x 64 lightmaps are rewritten by the CPU between the passes and read back. A 256 x 256 map is rewritten
  every 50 frames.
- The lightmap pass: the same triangles, Z EQUAL, DST_COLOR x ZERO.
- The queued flip.
- Each second: a Sync, a 256 KB block written at the start and never touched read back (the refresh), and a
  256 KB scratch block written and read.
- `soakparts=` picks the parts: d draws, u uploads, l lightmaps, s flips, v checks (the default dulsv), c the CPU
  writing and reading while 16 large quads draw (the device never does this).
- `tras=NS` and `pll_n=N` give the raised clock's row-active time and PLL N, for A/B against 28b843e
  (`tras=60 pll_n=12` is its setting exactly).
- Lines: PM2FILL-SOAK each second (fps, frames, uploads, flips, mismatches, Count every 10 s), PM2FILL-SOAK-BAD
  (the first 12 mismatches: address, read, written), PM2FILL-SOAK-STOP (the phase and the stop's state),
  PM2FILL-SOAK-END.

## Toy Town's light lost its colour: the heap's luminance fall (2026-12-13, GLBENCH review frames)

**Seen:**
- Against OSMesa, Toy Town's warm sunset light on the houses, pavement and cobbles came out neutral grey on the
  card (frames 240 and 330; up to 21% of pixels off). Shapes, textures and the light's brightness were right.
- The lamp and sun glows were weaker too.
- Canyon matched.

**The cause:**
- The shots run's log says it: `DGL-WARN pm2: the texture heap is short: a colour blend's texture (a lightmap) by
  its luminance`, with lum_falls 5–6 a second.
- A colour blend (DST_COLOR x ZERO, Toy Town's lightmap pass on one texture unit) needs three CI8 copies of its
  texture, one a channel: 3 bytes a texel.
- Toy Town's 21 lightmap pages are 786 K texels, 2.3 MB as three copies. Its base textures are 2.9 MB at 16 bits
  with mipmaps. The heap beside two 640x480x16 buffers and Z is 2.2 MB.
- So each page whose three copies didn't fit (with only cold textures evicted) fell to one luminance copy, kept
  so to stop it reloading: grey light.

**The fix: one copy through the page's own palette.**
- Where three copies don't fit, the copy is one CI8 map (1 byte a texel, as the luminance was) whose index is a
  256-colour palette made for that texture: median cut on its levels' RGB555 histogram, each colour its box's mean
  of the real texels.
- Each channel's pass loads the LUT with that channel of the palette under the recipe's transform (MOD: alpha
  255 - c, colour black). That is 257 FIFO words a pass, about 46 K words (6 ms) a frame for Toy Town's ~60
  lightmap draws at PM2FILL's 8.1 M words/s.
- The luminance copy remains only for a palette that can't be made (host memory).
- `DGL_PM2_PAL=1` makes every colour blend's colour texture paletted (A/B, and the tests).
- The DGL-PM2TEX line counts `pal_copies`.
- **The palette's error on Toy Town's pages** (pm2town): mean 0.4–1.3 of 255 a channel; worst 5–27 on a few
  texels where a box is wide.
- **What it costs:** colour is three passes of the lightmap layer where the grey fall drew one. pm2town's colour
  passes go from 1,318 to 2,256 a frame (chip triangles 1,726 to 2,950), so expect Toy Town's fps to drop at 50
  MHz. That's the fill cost of coloured light on a chip without DST_COLOR.
- **Not proven on the card:** that the chip looks a CI8 texel up in the LUT before it filters. TI says CI
  textures are "indexed through" the LUT, and GLINT-family paletted textures filter, but the existing channel
  copies can't tell, because their LUT is linear in the index.
  - If the order were the other way, a LINEAR-filtered paletted page would show colour noise at texel edges.
  - Toy Town's shots will show it at once.
- `test_pm2be`:
  - the textured colour recipes paletted (DGL_PM2_PAL), within the three copies' tolerances (worst 0–3.3 of 255
    on its 16 x 16);
  - the heap case makes paletted copies, not luminance falls, and reloads nothing.

**The glows' weakness** is probably separate and not changed here. Toy Town's glows are ONE, ONE (exact, R_ADD) or
SRC_ALPHA, ONE of a texture with alpha, which needs a premultiplied copy. With no room for that copy it's drawn
without the texel's alpha (warning 11, not in this run's log). A weaker glow over grey light also reads weaker.

**PM2FILL soak's seconds:** c548119 counted each second from after that second's checks (about 0.17 s), so 60 s
of soak read as 51. The seconds now run from each one's start, and the END line gives the wall time.

**PM2MODE's fault:** the page fault "in the clear step" was PM2MODE's list of the mode's writes. Its table of kind
names stopped before 28b843e's new PM2_W_CLEAR, so it printed through a pointer read past the table's end. The
table now names every kind (a build-time check against PM2_W_KINDS), and a kind past it prints by number. The
clear itself writes only within `pm2.fb`, which `pm2_map` maps whole (vram_bytes) for every probe and the device.

## 7155cfc on the tualatin (2026-12-13): the colour back; where Toy Town's time goes; the glows

**The runs (50 MHz):**
- PM2MODE: passes, with no fault.
- Conformance 16: 76/76.
- GTOWN against OSMesa:
  - The warm light is back: mean |diff| 5.7–7.7, at most 9.8% of pixels off (from 21%).
  - There's no colour noise at the lightmaps' texel edges, so **the chip looks a CI8 texel up in the LUT before it
    filters.**
  - fps 4.26 (from 6.31): pal_copies 80, uploads 201, evictions 167.
  - With DGL_PM2_PAL=1: frames identical, 4.24 fps, pal_copies 49, uploads 75, evictions 40.
  - Still different: the lamp's pool is weaker and pinker, the headlights' glows are fainter, and the pavement is
    sharper than the reference.

**Now the defaults:**
- **Colour blends' colour textures paletted always.** The frames are identical, a third of the heap, and fewer
  uploads. `DGL_PM2_PAL=0` gives the three channel copies where they fit.
- **Opaque grey RGB textures as CI8 through the luminance LUT.** That's 8 bits in every channel where RGB565 kept 5
  in red and blue, at 1 byte a texel, at tex-ci8's rate (24.0 against tex-lin's 18.9 Mpixels/s). Toy Town's glow
  texture is one; its faint edges were the 5-bit channels' first loss. `DGL_PM2_GREYCI8=0` gives the old way.
- test_pm2be: grey RGB as CI8, plain and as ONE, ONE, within 2 of 255.

**pm2town now rasterises the chip's triangles** (coverage and Z16, the back end's depth state, the depth cleared
each frame).
- It counts the pixels a frame by the chip's state and gives a fill-bound frame time at PM2FILL's rates.
- It also replays the street lamps' glows as t_town.c draws them: the halo, and within 90 its pool 0.06 above the
  ground.

| Toy Town (static world, 8 frames of the keyed flight) | Pixels a frame | ms at 50 MHz | ms at 83 MHz |
|---|---|---|---|
| untextured (the sky), no depth | 271 K | 5.5 | 3.3 |
| textured opaque, depth (the base pass) | 322 K | 21.3 | 15.6 |
| textured blended (clouds, props) | 68 K | 5.5 | 3.9 |
| CI8 blended, depth (the three lightmap passes and the glows) | 905 K | 85.4 | 58.9 |
| **in all** | 1.54 M (5.0 screens) | **115** (8.7 fps) | **80** (12.5 fps) |

- The three lightmap passes are three quarters of the fill. The card's 235 ms a frame (4.26 fps) is about twice the
  static world's fill floor. The rest is what moves (vehicles, people, trees), shadows, setup and the host. The
  back end now prints a `DGL-PM2FILL` line once a second (pixels a frame by state, fill-bound ms at 50 and 83 MHz,
  and the ms a frame took), so the card's runs give the real split.
- **The pools pass the depth test** in the replay: 17.5 K of 19.2 K pixels a frame (the halos 9.2 K of 9.7 K). So
  Z16 doesn't hide them.
  - What made them faint: the glow texture at RGB565 (fixed above), and a 16-bit frame buffer adding dim light
    (5 bits of red and blue; OSMesa's reference has 8).
  - The pool's "pinker" is its orange over a lit pavement that's itself pinker than the reference's.
  - The headlights are on the vehicles, which aren't replayed.

**Coloured light can't be fewer than three passes on this chip.** No blend multiplies by the destination's colour.
Each channel's product is dst x (1 - a) through write masks, with a the LUT's (1 - channel).
- One pass is exact only where the texels under a triangle are grey, and Toy Town's sunset pages are coloured
  throughout (chroma ~48).
- Splitting luminance from chroma doesn't remove a pass, since factors above 1 can't be applied.
- The lightmap pass needs its depth test, because it follows the cells' base passes.
- So for Toy Town the levers are:
  - the clock: ×1.45 on the blended passes;
  - `DGL_PM2_MODULATE=lum`: one grey pass, 6.3 fps at 50 MHz, the colour lost;
  - fewer pixels: a smaller mode.

**The pavement's sharpness** is the per-triangle level. A large floor triangle takes its centroid's level for its
far end too. The reference's per-pixel mipmapping blurs there.
- The slices that fixed it drew the lines (SPLIT=0 is the default).
- A coarser per-triangle choice (the far vertex's level) would trade the near end's detail. It's not changed here.

## The global table: CI8 base textures through one shared LUT (2026-12-13, for GLQuake)

**What DOS-GL and GLQuake offered:**
- DOS-GL's front end has GL_EXT_paletted_texture and GL_EXT_shared_texture_palette. Until now this back end
  expanded paletted textures to ARGB8888.
- The DOS-Ports GLQuake has the 8-bit path (`GL_Upload8_EXT`, COLOR_INDEX8 with the shared palette), but only
  with `-8bit` on its command line. Its author left it off ("looks rather silly from far distances": its mipmaps
  are made in 8 bits, each texel the palette's nearest).
- So that route needs a game flag and changes GLQuake's picture. The general rule below needs neither.

**The rule (a driver rule, nothing per game):**
- One table of up to 256 opaque colours is shared by every texture and loaded as the LUT whole.
- A texture's **base image** joins when its new colours fit, all or none.
- A **mipmap level** goes through the table only when every colour it has is there already, because a filtered
  level's averages would fill the table with colours no base image uses.
- Levels that don't qualify keep the texture's format (RGB565 and so on), level by level (`xtex.glev`, `fmt0`).
- Only opaque textures; alpha and grey ones keep their own LUT kinds.
- The table never shrinks while the heap lives (`tex_reset` clears it with every copy). The LUT is keyed on the
  table's size, since entries are only added.
- **The colours are exact:** the LUT holds the texels as the front end holds them. Unsized GL_RGB is RGB565 there,
  so a texture that fits draws exactly as it did at 565, at 1 byte a texel and tex-ci8's rate.
- `DGL_PM2_SHARED=0` turns it off. DGL-PM2TEX gives `shared=N/256` and the levels through it (and not).

**For GLQuake:** its textures come from Quake's one 256-colour palette (about 240 colours once held at 565), so
every base image should fit and draw CI8. The levels made by filtering stay at 565: Quake's texels at 8 bits
read, half the memory for the largest level, fewer evictions (288 a demo1). In Toy Town (pm2town) 25 levels go
through it and 320 don't: its base images have thousands of colours.

**Tests (test_pm2be):**
- An RGB texture of 256 colours goes CI8 through the table (LUT = table), drawn within 2 of 255.
- The rules on synthetic levels:
  - 200 join;
  - 100 more with 56 places don't, and the table is unchanged;
  - a level within the table goes, while a level with 10 new colours doesn't;
  - 56 new with exactly that room join.

**A/B knobs for GLQuake's remaining gap** (its 162 ms a frame against a fill floor I'd put near half that; the
DGL-PM2FILL lines will say):
- `DGL_PM2_LODBIAS=x` adds x to every lambda (GL's LOD bias): coarser levels, fewer texture-cache misses on
  minified pieces.
- `DGL_PM2_LOD=far` gives an unsplit triangle its coarsest corner's level rather than its centroid's, so the far end
  of a floor is never finer than GL's (blurrier near ends; Toy Town's reference pavement is that blurry).
- If either buys much, the texture cache is the gap. If not, it's setup (tiny-tex-z's 260 K triangles a second) or
  the host.

## GLQuake's gap: 180 ms a frame against a 72 ms fill floor (0b9c711, 2026-12-13) - the tools to split it

| demo1 at 50 MHz | fps | fill-bound / took (ms a frame) | shared | uploads / evictions |
|---|---|---|---|---|
| default | 6.11 | 72.0 / 179.6 | 190/256, 142 levels (not 682) | 1542 / 102 |
| SHARED=0 | 5.99 | 77.4 / 183.0 | 0 | 1725 / 288 |
| LOD=far | 6.17 | 73.6 / 178.3 | same | 1542 / 102 |
| LODBIAS=1 | 6.22 | 73.9 / 177.3 | same | 1542 / 102 |

The table works: evictions fell 65%, for +2% fps. Coarser levels give 1–2%, so **the texture cache isn't the gap**.
About 105 ms of each frame is neither the modelled fill nor texture level.
- The host's InFIFOSpace reads (1.0–1.3 million a second at 0.55 us each) say it spends most of each second
  waiting for FIFO room. That means the chip is busy, so its real cost per pixel or per triangle in GLQuake would
  be far above PM2FILL's big quads.
- Or the 256-word FIFO lets host and chip overlap only within a few triangles, so their times add rather than
  overlap.
- Two new tools tell these apart.

**PM2FILL replay of a captured frame:**
- `SET DGL_PM2_CAPTURE=N` (the device; `DGL_PM2_CAPFILE`, default PM2CAP.BIN) keeps every graphics register write
  from swap N to swap N + 1: one frame, its own queued flip last. That's 1 M words at most (4 MB).
  - The file: "PM2CAP01", the pairs, the frame's host time, the size, and the buffers' offsets.
  - A `DGL-PM2 captured frame` line gives its size and host time.
- `PM2FILL replay=FILE` writes the frame again into the FIFO as fast as the chip takes it, the layer's Syncs where
  it had them, and times it to the end (best of 3).
- The **chip's time for that frame alone**, against the host's time while capturing.
- Modes take parts out:
  - `noflip`: the queued flip's wait for the blank;
  - `notex`: the texture units' enables;
  - `noz`: the depth test, and the localbuffer's reads and writes;
  - `noblend`: the blend and the frame buffer's reads;
  - `nodraw`: Render and DrawTriangle, leaving the writes alone.
- The textures are whatever PM2FILL left in their places: the time is right, the picture isn't.

**The host's split, PROF=1** (a separate GLQuake built with the library's stage timers; `DGL_STATS=2`;
`tools/perf/profsum.py --pm2`). The Permedia 2's layer now times:
- **fifo:** the host waiting for FIFO room;
- **sync** (the HAL's splane stage, unused by this chip): the host inside a Sync (texture uploads, swaps);
- **upload** (strap): the CPU's texel writes through the aperture;
- **emit** (sinc): the layer writing a triangle's words into the FIFO, its waits for room under fifo.
- Beside them, DOS-GL's own stages: app (GLQuake's code), xform, valid, clip, proj, setup (the back end's piece
  work), tex (texture preparation: conversion, palettes, the table), clear, drain, swap.

## Found: the guard band made the chip walk 5x the screen (cb3edd1's captures, 2026-12-13)

**What the replay measured (50 MHz):**
- Frame 300 took the chip 132 ms in the replay (frame 600: 133).
- Without texturing it took 109 ms, without depth 127, without blending 120, without the flip 125.5. With nothing
  drawn it took 1.5 ms.
- PROF GLQuake: the host waited for FIFO room 86% of the time. The library without its waits was 12%.
- So the chip is the limit. But untextured, its ~1 M pixels would take ~22 ms at PM2FILL's rates.

**The captures say why.**
- Frame 300 has **292 triangles** and frame 600 has 733. WaitForCompletion appears 2 and 3 times, Sync 2, the LUT
  4 and 2 loads, the texture state 95 and 241 changes. There's no per-primitive cost there.
- Their vertices (the Delta's stores, rebuilt from the capture) cover **4.9 M pixels of triangles for 0.79 M on
  the screen** (frame 600: 5.0 M for 1.0 M).
  - The largest: (294,345) (218,1080) (−960,1080), 432 K pixels of which 14.5 K are on the screen.
- The back end clipped at a 4.0 guard band (NDC units either side), so a near floor's triangle reached −960..1600
  and down to 1080. The chip's rasteriser walks every pixel of it, the scissor's rejects too, at about one a clock.
  4.9 M pixels at ~50 M a second is ~100 ms, which is the replay's 132 ms with the screen's own work.
- (`caparea.py` in the session scratchpad rebuilt the triangles.) PM2FILL now has:
  - an `offscreen` case: one 2.3 M-pixel triangle with ~0.3 M on the screen, textured with depth, timed against
    both areas;
  - a `clip` replay mode: each captured triangle clipped to the screen (its vertices' slots interpolated in x and
    y) and fanned. That's the same frame with only the walk taken out.

**The fix: clip at the viewport's edges.** The guard is now 1.01 (`DGL_PM2_GUARD=x` for A/B; 4 the old one).
- Toy Town (pm2town): the triangles' whole area goes from 5.0 M a frame (3.25x what's drawn) to 1.57 M
  (1.02x).
- The pixels drawn are unchanged (1,538,216 against 1,538,217): the picture's the same.
- DGL-PM2FILL now adds `walked` (the triangles' whole areas a frame).
- **Expected:** GLQuake's chip time falls toward its screen's work (the fill floor said 72 ms a frame at 50
  MHz), so about 2x. Toy Town's 3.25x walked area goes too.
- The other back ends with a 4.0 guard band (Savage4, TNT2) may pay the same if their scissor rejects pixel by
  pixel.

## d5aec5a on the card (2026-12-13): the guard fix measured; the overlap next; 83 MHz stops again

**Measured at 50 MHz:**
- **Replay:** frame 300 went from 132.1 to 43.7 ms with each triangle clipped to the screen; frame 600 from 133.4
  to 45.3.
- **Offscreen:** 57.9 ms for one 2.3 M-pixel triangle, 39.8 Mpixels/s walked. The chip pays for every scissored
  pixel.
- **GLQuake demo1:** 13.16 fps (from 6.11): fill-bound 65.8 ms, took 89.6.
- **GTOWN:** 7.66 fps (from 4.11). Its fill-bound now matches what it took (135 against 131 ms), so its fill model
  is right.
- **Conformance:** 76/76.
- `walked` was printed as "walked 1859 K"; it's `walked=1859K` now, for the parsers.

**The overlap: a plan for DMA.**
- GLQuake's host does ~18 ms of work a frame (PROF: the library 20% of 83 ms, the program 1.8%), and the chip
  ~44–66 ms. Yet a frame takes 89.6 ms: host and chip nearly add. The FIFO holds 256 words, a few triangles, so the
  chip idles whenever the host spends longer than that on anything else (transform, clipping, a texture's
  preparation and upload).
- TI's DMA controller (PRM 3.2.4) reads command buffers from host memory into the FIFO by itself: a buffer of
  under 64 K words, its PCI address in DMAAddress (0x28), its length in DMACount (0x30). It's one transfer at a
  time; the next address may be loaded while one runs. Formats: hold, increment and indexed tags.
  1. **The layer's emitter:** `pm2_fifo_wait` and `pm2_wr` go to a host buffer instead of the FIFO, in increment
     format where the tags run (the vertex stores are consecutive), else tag/data pairs. A ring of 4 x 64 KB.
     When a buffer fills, or at a point that must be ordered (a Sync, the swap's queued flip, a read), wait for
     DMACount 0 and kick the next. The host runs ahead of the chip by up to the ring's size (about a frame).
  2. **Memory:** the ring locked and physically contiguous: `sys_dos_alloc` (below 1 MB, physical =
     segment x 16 in plain DOS), or VDS (`vds_lock_life`, hal/src/vds.c) for GLOS's machines, where segment x 16
     isn't physical (the memory notes' native-machine DMA lesson). Bus mastering is enabled in the PCI command
     register (bit 2), and put back at close.
  3. **Syncs and reads:** pm2_sync flushes the ring and waits for the DMA before its Sync tag. Texture uploads need
     no Sync now (below), which is the one that would have drained the ring mid-frame.
  4. **Safety:**
     - bounded waits on DMACount, with pm2_dead on a stuck transfer;
     - at close, and in the probes' hooks, the DMA stopped (DMACount 0, wait, bus mastering off) before the ring
       is freed;
     - **GLOS's pm2guard must do the same before it frees a killed program's memory: tell me if it must** (a
       killed program's chip may still be reading its ring).
  5. **Tests:** the emitter on a model (formats, wrap, kicks, flushes at Syncs). PM2FILL's replay through DMA
     against through the FIFO, with times and pictures. A DMA soak.
- **Estimate.** GLQuake's frame would approach the larger of host and chip: ~66 ms (15 fps, +15%) at 50 MHz. At 83
  MHz the chip's ~45 ms against the host's ~18 gives ~22 fps, where without DMA it's ~45 + ~24 = ~69 ms (14.5 fps).
  So DMA is worth most at the raised clock. Two to three days, with the card.
- **Done now:** a texture's upload no longer syncs (`pm2_tex_load_ex(..., 0)`). DOS-GL's heap hands out no block
  that queued drawing can still read: blocks given back are retired until a Sync (tex_drop, block_drop, room).
  PROF had upload 3.9% and sync 0.6%. The gain without DMA is small (the FIFO's few triangles of overlap), but
  with DMA it's what keeps the ring full.

**The guard band for the TNT2 and the Savage4: kept at 4.0, with a switch.** `DGL_TNT2_GUARD` and
`DGL_SAVAGE_GUARD` (≥ 1; 1.01 = the viewport's edges) are for A/B on the card. By the docs' own numbers neither
walks the scissor's rejects:
- **Savage4:** its GLQuake ran 61–68 fps at 640x480 with the 4.0 band. That's ≤ 16 ms a frame, which couldn't
  include walking ~5 M pixels at the Savage4's fill rate.
- **TNT2:** going to a band of 4 helped its CPU-bound P3 run (docs/nvidia.md), and its fill "hardly mattered".
- Its t11/t35 failures (the 3D clip's minimum edge ignored) might also go with the viewport's edges, with the
  switch at 1.0, which is worth one conformance run when a TNT2 is in a bench.
- The other back ends use 2.0 (R128, the Radeons, NV30, R300: chips with a hardware guard band) or the software
  renderer's 8.0.

**83 MHz with the datasheet's timings: the core stops at ~9 s, and the memory is clean.**
- t11's soak: 82.32 MHz, 9 s and 183 frames, 0 mismatches of any kind, then the GP stopped in the world phase.
  FIFODiscon showed the GP active; MClk was running at 82.2 MHz; the PLL locked; no flip was pending; the video
  was running.
- GLQuake's stop (28b843e) was also at ~9 s, after ~85 frames.
- **What TI's manuals say:**
  - The core and the SGRAM share MClk, with its cycle ≥ 12 ns (83.3 MHz; 8.3.1). 82.3 MHz is inside that, by 1%.
  - The Delta's setup clock (SClk) is ChipConfig's bits 10–11; this card's 0x26 says PClk (33 MHz), so the
    Delta isn't at MClk.
  - The memory outputs are valid up to 12.5 ns after MEMCKOUT (8.3.6), longer than a 12.15 ns cycle. That
    margin is gone at 82 MHz, though the memory checks didn't catch it.
  - Nothing on core timing between 66 and 83 MHz, and no core-specific setting for a high MClk.
- **Readings:**
  - Two stops near 9 s isn't yet a period. A core path failing now and then at 99% of its rated clock gives
    stops whose mean depends on the work done.
  - Heat from a cold or warm start under a steady load gives consistent times too.
  - A counter can't explain it: Count wraps after 52 s, the refresh is per row.
- **What separates them:**
  - lower clocks (a timing margin cures a marginal path; it cures heat less sharply);
  - a lower duty at 83 MHz (`soakidle=MS`, new: the chip idle that long after each frame): heat stops later in
    time, a per-operation fault after the same work, a timer after the same time;
  - a soak without uploads or without draws, for the parts.
- The stop's line now carries its time (`PM2FILL-SOAK-STOP t=...`).

## Heat runs (2026-12-13): the chip has no heatsink

The owner says this board's Permedia 2 has no heatsink, so heat now leads for the ~9 s stops at 82 MHz.

**`PM2FILL heat=83,75,66`** separates heat from the rest in one run, where the card allows:
- The clock is raised to each in turn and soaked until the engine stops or `heatlimit=` seconds pass (120).
- The clock and timings are then put back, and between raised clocks the same work runs `heatcool=` seconds (60)
  at 50 MHz, so the chip cools under load.
- `heatwarm=S` first runs S seconds at 50 MHz, a known warm start. `start=cold|warm` labels the card's state before
  the run, as the operator knows it.
- **A stop:** the clock and timings are put back, then the graphics processor's **software reset** (TI HRM 3.2.1:
  ResetStatus written, "the same as a hardware reset" but for the PCI interface), its mode and 3D state set again,
  and the run goes on at 50 MHz.
  - If the reset doesn't bring the engine back, the run ends there with a line saying so (one stop a run, and a
    power cycle).
  - If it does, the reset is worth knowing for its own sake: the device's and GLOS's guard's dead-engine paths could
    use it instead of a power cycle.
- **One line a raised clock, for a table:**
  `PM2FILL-HEAT clock_khz=82328 mclk=83 start=cold result=stop seconds=9.7` (seconds since the clock went up, less
  the 1 s wait that found the stop), or `result=clean seconds=120.0`.
  - Then `PM2FILL-HEAT reset ok` (with the clock measured) or `reset failed`.
  - A stop at 50 MHz, in the warm-up or the cooling, says so: then it isn't the clock alone.
- `pm2_soft_reset` (fifo.c) and `pm2_mclk_forget` (mclk.c) are new. test_pm2_tri checks the reset's write and the
  engine's state.

**What tells heat apart:**
- A cold start outlasts a warm one.
- The time to a stop grows as the clock falls, or the stop goes.
- `soakidle=MS` (a lower duty) postpones it in time.
- A fan or heatsink postpones or removes it.
- A per-operation fault stops after about the same work at any start temperature. A timer stops after the same time
  regardless.

## a02ba39 on the card (2026-12-14): it's heat; the soft reset works; a put-back bug; recovery; the input DMA

**Heat (the chip has no heatsink):**
- `heat=83,75,66 start=cold`: 83 MHz stopped at 17.4 s, then `reset ok`. 75 MHz and 66 MHz were clean for 120 s
  each.
- `heat=83 heatwarm=300 start=warm`: stopped at 7.5 s, reset ok.
- Cold outlasts warm, and 75 holds. The owner will fit a heatsink. (With it, 83 held 120 s: t15 below. **75 became
  the default** on 2026-12-14 for this reason: the margin without a heatsink. The end of this page has the details.)
- GLQuake demo1: 13.04 fps at 50 MHz, **15.68 at 75** (`DGL_PM2_MCLK=75`: M 52 N 5 P 1, MemConfig a8c380ba,
  74,448 kHz measured, put back at close). That's ×1.20 for ×1.49 of clock, so it's partly host-bound: the
  overlap below.
- GLOS's pm2mclk guard put the BIOS's MemConfig back on a normal end after a reset and on a kill.

**Fixed: the put-back after a soft reset.**
- A soft reset leaves the chip's own reset values: MemConfig 259fffff, BootAddress 31h. The next raise read those
  as "found", and its put-back wrote them back ("mclk-restored 1 259fffff").
- The BIOS's MemConfig and BootAddress are now taken once a program, at its first `pm2_map` (`pm2_bios_mem_config`,
  `pm2_bios_boot`), and never read again. `pm2_mclk_set` and `pm2_mclk_restore` use them.
- `pm2_soft_reset` writes them back after the reset (BootAddress, then MemConfig), so the memory runs at the BIOS's
  timings, not the reset's slowest.
- Tests: test_pm2_mclk (a raise after a "reset" puts back a6002021h and 20h) and test_pm2_tri (the reset writes
  the BIOS's MemConfig).

**The device recovers from a stopped engine.**
- `rg_pm2_recover()`, in this order:
  1. the clock and timings put back if raised;
  2. the soft reset;
  3. the clock forgotten;
  4. the mode set again (blank until the next flip, buffer A shown).
- The back end's `engine_check` calls it before giving up. On success it:
  - drops the pieces it kept;
  - drops every texture (`tex_reset`: the front end holds the texels, so each is written again when next drawn with);
  - sends its 3D state again (`install`);
  - says so in a `DGL-ERR pm2: going on after the reset` line;
  - and the program goes on at the power-on clock. That frame's drawing so far is lost.
- Three recoveries a program by default. `DGL_PM2_RECOVER=N` sets the number; 0 ends the program as before.
- At close a stopped engine gets the soft reset before the restore, so the restore's engine steps run and the card
  is usable after the exit without a power cycle.
- test_pm2be checks a recovery: the device stub's reset, the textures dropped, drawing on.

**The input DMA (`dma.c`), off unless asked: `DGL_PM2_DMA=1`.**
- The graphics registers' writes go into a buffer in DOS memory (16–128 KB, `DGL_PM2_DMA_KB`, default 64) as
  tag/data pairs. The chip fetches them: DMAAddress, then DMACount, one transfer at a time.
- `pm2_wr` routes a register's write into the buffer while `pm2_dma_on`. `pm2_fifo_wait(n)` reserves 2n words
  there.
- The buffer is in two halves:
  - while one fills, what waits is sent whenever the chip's DMA is idle (looked at once each 256 words written);
  - a full half's last part goes once the transfer before is done, then the other half is written on, all its
    transfers done before that one started;
  - the swap sends a frame's tail if the DMA is idle (`pm2_dma_poke`).
- `pm2_sync` sends the buffer's words up to its Sync tag and waits for them. `pm2_idle` counts what's pending.
- The soft reset drops what waits and lets the transfer under way finish.
- `pm2_text_mode` and `pm2_unmap` stop it first: the transfers are done, the buffer is given back, and bus mastering
  (PCI command bit 2) is put back as found. A stopped engine's buffer is kept locked.
- **Refused where VDS is present** (EMM386, a GLOS native machine: frames that can be taken back) unless
  `DGL_PM2_DMA=force`. That's the "DMA in the system VM only" until GLOS's guard can stop a killed program's
  transfers. A transfer only reads the PC's memory.
- The DGL-PM2 line adds `dma`, `dma_kicks` and `dma_waits`. PM2FILL's `dma=1` (2: forced) runs the cases, the
  soak, the heat runs or a replay through it.
- `test_pm2_dma` checks it on a model of the chip's DMA controller (a "chip" slower than the host, its words
  decoded as tag/data pairs):
  - 6,000 writes across both halves many times arrive in order and unchanged, the Sync's tag comes back, and no
    transfer is started while one runs;
  - a slower chip makes the host wait, and nothing is lost;
  - it's refused under VDS, and the stop is clean.
- Next with the card: PM2FILL's replay through it against through the FIFO (times and pictures), then GLQuake with
  `DGL_PM2_DMA=1` at 50 and 75 MHz.

## t15 (2026-12-14, heatsink fitted): 83 MHz clean for 120 s, then the memory controller's registers answered with text

**The runs:**
- **83 MHz from cold, with the heatsink:** clean for 120.2 s. Count read 82.3 MHz every second up to the end.
- **The put-back:** `mclk-restored 1 a6002021`.
- **The restore:** the engine was idle (the Sync came back), but the read-back failed: BypassWriteMask (found 0) read
  007e074f, and FBWriteMask (found 0) read 00000743.
- **GLOS's guard** then read MemConfig 00000768.
- **The next program** found MemConfig 00420741 (2048 KB, "SDRAM"), and Count ran backwards (00000764, then
  00000720).
- **The VGA still displayed text**, and ChipConfig, the FIFO and DMA registers read sanely. It took a power cycle.

**What the values are.** 0720h, 0741h, 0743h, 0748h, 074Fh, 0764h, 0768h are VGA text cells: attribute 07, then
' ', 'A', 'C', 'H', 'O', 'd', 'h'.
- The memory controller's register block (0x1000–0x11FF: MemControl, BootAddress, MemConfig, BypassWriteMask,
  FBWriteMask, Count) answered reads with the last of the memory's data bus, which was the text the display was
  fetching.
- The control block (0x0000), the GP and the SGRAM itself kept working.

**No step wrote a wrong value:**
- **The put-back wrote:**
  - the PLL at 1Ch, 02h, 0Ah, lowering P first (41 MHz, then 50.1), locked;
  - then BootAddress 20h, then MemConfig a6002021h: TI's order, with the clock already at 50.
- **Where those came from:** `pm2_bios_*`, read at the program's map, when the card read sanely (4096 KB).
- **The restore** writes neither of them.
- **The BIOS's mode 3** writes neither: t12's session end read back the 259fffff we'd left.
- **The memory's reboot** (started by the MemConfig write) loads BootAddress into the SGRAM's mode register:
  CAS 2 again.

**The best explanation.** The memory controller's register path wedged during the clock's put-back. The PLL
changed and the memory rebooted while the display's refresh was still reading the SGRAM (nothing stopped it), on a
chip that had just run 120 s at 82 MHz. Earlier put-backs did the same and survived: t3, GLQuake at 75's close, and
t12 (where a soft reset followed). The restore read nothing back between the put-back and the BIOS call, so the
moment isn't pinned down.

**The fix (on pm2):**
1. **The display's fetches stop around every clock change and memory reboot:** VideoControl's enable is turned
   off, with the GP synced. That costs a few milliseconds without a picture.
2. **Every change is read back:**
   - MemConfig and BootAddress as written;
   - Count's rate within 3% (10 ms).
   - A raise that doesn't read back is put back at once (`pm2_mclk_set` returns -3).
3. **A put-back that doesn't read back** gets the graphics processor's soft reset ("the same as a hardware
   reset" but for PCI, so the memory controller too). Then the BIOS's timings are written after it
   (`pm2_soft_reset`), the PLL again, and a read-back again.
   - `pm2_mclk_restore` returns 2 if that recovered it, or -1 (a power cycle).
   - `pm2_mclk_trouble` says what failed; the trace says `mclk-put-back-failed: soft reset`.
4. **The restore's read-back** now includes MemConfig and BootAddress against the BIOS's.

test_pm2_mclk models t15's state (the block's reads 07xxh, its writes lost):
- a put-back recovered by the reset returns 2;
- one the reset doesn't cure returns -1;
- a raise whose MemConfig write doesn't take returns -3;
- a wedged controller found at a raise (Count unreadable) is refused.

**For GLOS's guard, the same:**
1. VideoControl's enable off.
2. The PLL: 30h=1Ch, 32h=0Ah, 31h=02h; wait for 33h bit 4.
3. BootAddress 20h, MemConfig a6002021h.
4. 1 ms.
5. Read MemConfig back. If it isn't a6002021h (07xxh shapes): the soft reset (write 0x0000, wait for bit 31
   clear), the memory and the PLL again, then read back again. Check Count advancing ~100,000 in 2 ms.
6. Still wrong: a power cycle.

Whether the soft reset clears this wedge isn't known yet. The next such event's lines will say.

## The two write masks (2026-12-14)

**BypassWriteMask (region 0 0x1100).** TI HRM 3.3.5: read/write, reset value undefined; a 1 bit means that bit of
memory is writable by bypass (CPU) writes. All ones protects nothing.

**FBWriteMask (region 0 0x1140).** TI HRM 3.3.6: read only in region 0 ("can be read from the bypass, but can only be
modified through the framebuffer write unit"). It's set through the GP's FBHardwareWriteMask (tag 0x158, region 0
0x8AC0) by way of the FIFO. All ones protects nothing.

**On the CT6610 both read the memory's data path, not the masks.** We've seen:
- text cells: 0762h, 0768h, 007e074fh, 0743h;
- 0, and once 69adf30eh;
- with the card healthy as well as broken.

TI's "read from the bypass" fits: they come back through the memory's read path.

**The restore no longer puts back what it read.** It writes all ones to both: BypassWriteMask directly, and
FBWriteMask through FBHardwareWriteMask. The read-back check leaves them out. Before this, a junk value read at the
start could have gone back and masked the next program's writes (a VBE program's linear frame buffer, or another
GP).

**GLOS's guard should write all ones too:** 0x1100 = FFFFFFFFh, and FBHardwareWriteMask FFFFFFFFh if its engine is
alive. It should never write its start snapshot of either.

## DMA in the system VM: +4%, and the PCI command (2026-12-14)

**t25 (83 MHz, the system VM, 64 KB):** 17.95 fps, against 17.20 through the FIFO in a machine. Per frame:
- 84 transfers of ~1,100 words;
- 11.7 waits at a half's switch;
- ~48,000 reads of DMACount, about 26 ms at 0.55 us each.

The chip alone takes 28–33 ms a frame (the replays at 83). The suspects:
1. **Our DMACount polls compete with the chip's DMA reads for the PCI bus.**
2. **The tag/data pairs double the words fetched:** ~94 K a frame.
3. **8 K-word halves** keep the host at most ~3 ms of the chip's work ahead, so the flip's wait for the blank isn't hidden.

**`DGL_PM2_DMA_POLL_US=N`** (PM2FILL `dmapoll=N`) pauses N us between DMACount's reads in a wait. It's an A/B switch, 0 by default.

**The PCI command.** After a DMA run, bench E's 02:04.0 read 0006 (I/O decode off).
- dma.c was the only PCI config write in the Permedia 2 code: its stop wrote back the whole word it had read at the
  start.
- Now bus mastering (bit 2) is set only if it's off, on a fresh read; this card's 0007 has it on, so nothing is
  written at all.
- At the stop, only bit 2 is cleared, and only if the start set it, on a fresh read. A saved whole word is never
  written back.
- Log lines: `DGL-PM2 dma on: … PCI command read …, written …` and `DGL-PM2 dma off: PCI command read …,
  written …`.
- test_pm2_dma checks both cases.

## The 75 MHz default, the async swap and a frame of lead (2026-12-14)

### The swap's cost (t27, frozen dd50e9d, the system VM, 83 MHz)

GLQuake demo1 averaged over the run's DGL-STAT lines:

| Run | fps | drain_ms a second | drain a frame | retrace_ms | present_ms | lag_us |
|---|---|---|---|---|---|---|
| FIFO | 17.08 | 1 | 0.06 ms | 0 | 0 | 0/0 |
| DMA 64 KB | 17.95 | 56 | 3.1 ms | 0 | 0 | 0/0 |
| DMA 128 KB | 18.18 | 124 | 6.9 ms | 0 | 0 | 0/0 |

- **The device had no `async_swap`**, so the front end drained the card before every swap (`drain_with_hook`, then
  `dgl_sync`).
- **The device's swap never waited on the host:** it queues SuspendUntilFrameBlank, so `retrace_ms` was 0.
- **The blank's wait is the chip's.** The chip sits idle from the frame's end to the blank, about 8.3 ms on average
  at 60 Hz. The host feels it only as waits for room in the next frame.
- **Host and chip didn't overlap.** A frame was close to the host's work plus the chip's plus the blank:
  - FIFO: ~17 + 33.4 + 8.3 ≈ 58.7 ms, against 58.5 measured.
  - DMA 128 KB: about 1 ms of overlap.
  - GLQuake's own code is 3.3% of a frame (the t21 profile), so there's nothing to hide the swap under. Overlap has
    to come from the buffer's lead.
- **The buffer's lead was paid back at the drain.** Going from 64 KB to 128 KB cut waits from 267 to 167, but the
  drain grew from 3.1 to 6.9 ms, for +1.3%.
- **What it takes:** no drain at the swap, plus a buffer that holds about a frame.

### The memory clock: 75 MHz by default

- **Defaults:** unset `DGL_PM2_MCLK` gives **75 MHz** (74.45: M 52 N 5 P 1, MemConfig a8c380ba, BootAddress 30h).
  - This applies only on the board it's proven on: PCI subsystem 1102:100F (Creative's CT6610), with the BIOS's
    MemConfig a6002021h and BootAddress 20h as taken at the first map. `pm2_mclk_proven`.
  - Another board keeps the power-on clock unless asked: its SGRAM's grade, its geometry and its cooling are
    unknown.
- **The other values:**
  - `DGL_PM2_MCLK=83` asks for 83 (82.33).
  - `=50` or `=0` keeps the power-on 50.11 MHz.
  - 40–83 gives that clock. Anything else is refused and said.
  - `pm2_mclk_choose` turns the variable into a clock.
- **The log line:** `DGL-PM2 mclk 74448 kHz (default: DGL_PM2_MCLK=50 keeps the power-on clock, =83 asks for 83)
  (was 50108): …`.
- **Why 75:**
  - Without a heatsink, 75 was clean for 120 s cold. 83 stopped at 17.4 s cold and 7.5 s warm.
  - With the heatsink, 83 held 120 s, but 75 keeps the margin for the CT6610s that have none.
  - A heat stop is recoverable within the program: `rg_pm2_recover` puts the clock back and resets the engine; the
    program goes on at 50 MHz, three times by default.
  - GLOS's guard (d89e9164) puts the clock back when MemConfig differs at a session's end. It was proven at 74.4
    MHz (a kill at 18 s).
- **The warm-boot fix:**
  - **The case:** a program hangs at a raised clock and never puts it back. A warm boot may keep the RAMDAC's PLL
    while the video BIOS writes its own MemConfig, leaving the memory at 75 MHz with the 50 MHz timings. Before
    this, the next open refused to raise (-2) and left the clock that way.
  - **Now:** on the proven board, a clock found other than the power-on one, which this program didn't raise, is
    put back first (`pm2_mclk_power_on`). GLOS's guard's sequence: the PLL's power-on values, its lock, then the
    BIOS's BootAddress and MemConfig, read back (MemConfig, BootAddress, Count at 50.11 within 3%).
  - **The write order:** when the clock found is one of this layer's raises (75 → 52/5/1, 83 → 23/2/1, matched
    within 0.3%), the three writes go in the order that keeps the clocks in between lowest. Otherwise they go in
    GLOS's order, M, P, N.
  - **The log line:** `DGL-PM2 mclk found at … kHz, not the power-on 50.11 MHz …: … put back`.
  - `DGL_PM2_MCLK_FIX=0` refuses instead, as before.
  - Whether a warm boot really keeps the TVP4020's PLL hasn't been measured.
- **Tests:** test_pm2_mclk checks:
  - the choice and the proven-board test;
  - 75's PLL and MemConfig;
  - the put-back from 74.45 MHz, from 82.33 MHz (no write in between above where it was) and from a clock not ours;
  - refusals when the PLL won't lock, when this program raised the clock itself, and when the BIOS's settings are
    unknown.

### The async swap (`DGL_PM2_ASYNC=0`: off)

- **When it's on:** whenever the input DMA is on, the frame is double-buffered at 16 or 32 bits, the host flip isn't
  asked for, and the first frame's fence read back. The swap then answers the front end's `async_swap` with 1, so
  the front end skips its drain (gl/docs/fe.md).
- **The fence:**
  - The open takes a 4 KB page after the localbuffer, before the heap (at 640x480x16, 1C2000h). The heap shrinks by 4 KB.
  - Each swap queues SuspendUntilFrameBlank, then `pm2_3d_fence`: a one-pixel block fill of the swap's serial into
    that page.
    - It's `pm2_3d_clear_rect`'s colour fill with FBWindowBase moved there and the scissor at that pixel, texturing
      off meanwhile.
    - Everything it changes is put back from the layer's state, so the swap still returns RG_SWAP_TARGET alone, not
      ENGINE: the front end doesn't re-send textures and LUTs every frame.
  - The suspension holds later frame-buffer writes until the blank, so the serial is written only after the flip,
    and after all of that frame's writes.
  - **The host reads the page through the frame buffer**, 16 or 32 bits as the mode. It never reads the output FIFO
    and never sends a Sync.
    - `pm2_fence_extend` widens 16 bits against the issued serials. A value ahead of the issued, or behind the seen,
      is ignored.
    - An engine found idle has done everything (`pm2_idle`), which covers a last fill still held in the chip.
- **`frames_done`:** how many async swaps the chip has shown. The front end's texture blocks retired in those frames
  go back to the heap, its existing segments (vram.h). The pm2 back end already retires through `dgl_vram_retire`,
  and steady GLQuake has no other per-frame Sync.
- **Lag 1:** swap N returns once frame N-1 is shown. While it waits it polls the fence, keeps the DMA's waiting words
  going (`pm2_dma_poke`) and runs the program's wait hook about once a millisecond.
  - Half a second without the fence: a Sync settles it, counted as `fence_timeouts`.
  - The front end counts this wait in `drain_ms`.
- **The first frame's check:** the first swap waits for its flip (the output comes on then) and reads the fence back
  after a Sync. Found: `DGL-PM2 async swap on: the fence at … read back`. Not found: `… async swap off …`, and the
  front end drains as before.
- **Sync, reset, recovery:** a Sync marks every fence done. `rg_pm2_recover` writes the page as the last serial and
  marks all done.
- **Stats:**
  - `rg_stats`' lag fields (DGL-STAT's `lag_us`): a swap's time until the host saw its fence.
  - The DGL-PM2 line adds `reused`, `pack`, `async`, `lag_waits` and `fence_timeouts`.
- **Two colour buffers are enough.** The in-stream flip holds the next frame's writes, so nothing is drawn into the
  buffer on screen.
  - A third buffer would hide the blank's stall itself, since SuspendUntilFrameBlank stops the whole graphics
    processor. It needs the flip out of the stream (the host writes ScreenBase, latched at the blank, when the
    frame's fence passes) and 600 KB.
  - At 640x480x16 that leaves a heap of 1,696 KB against demo1's 1,617 KB in use. So it's later, and only where the
    heap has room.

### A frame of lead

- **The buffer:** `DGL_PM2_DMA_KB` 16–256, 256 by default (halved until DOS memory has it; each half is 32 K words,
  under DMACount's 64 K).
- **Packed DMA** (`DGL_PM2_PACK=0` gives tag/data pairs, as before):
  - **Increment:** a write whose tag follows the open header's last one joins it (TI PRM 3.2.4's increment format:
    count in bits 16–31, mode 1 in bits 14–15). A vertex store's slots, or a run of state.
  - **Hold:** a write to the same tag again joins it in the hold format (the LUT's data, an image's).
  - A lone write is still a plain pair, byte for byte.
  - A header closes when its words are handed to the chip (a kick, a half's switch), so no count grows after the
    chip may have read it.
  - **Not used:** the indexed format. Its major group is bits 4–8 in the PRM, and the Delta's tags (230h up) don't
    fit that.
- **The Delta's stores reused** (`DGL_PM2_REUSE=0` sends every slot of every vertex, as before; PM2FILL's
  `reuse=0`): the stores keep their values (TI 5.2), and `pm2_tri` now:
  - works out each vertex's slots;
  - leaves out the slots the state doesn't read (z without the localbuffer);
  - puts each vertex in the store that already holds most of it. Any order while the Delta culls nothing, since it
    sorts the vertices itself; only the three rotations while it culls, since an odd order would turn the face.
    DOS-GL culls on the host.
  - sends only the slots that differ, each store's in rising tag order, so they pack into runs.
  - A GLQuake fan sends one new vertex a triangle. A colour, q or fog that stays the same isn't sent again.
  - Each swap, `pm2_3d_begin` and `pm2_3d_end` forget what the stores hold, so a frame's stream stands alone for a
    capture and PM2FILL's replay.
- **Checks that the conformance stays the same:**
  - **Reuse off:** test_pm2_tri runs a fixed stream: fans under every mix of texture, fog, flat, depth and culling,
    768 fans, 3,072 triangles. Its writes hash to **6737f310**, the value dd50e9d's layer sent, word for word.
  - **Reuse on:**
    - every write but the stores' hashes the same;
    - every triangle's three vertices are the same in the slots the state reads (any order, rotations while
      culling);
    - the words fall from 86,895 to 48,989 on that mix of random and one-colour fans.
    - The layer's other tests check each vertex in whichever store holds it.
  - **Packing:** test_pm2_dma's chip model decodes the hold and increment formats from the words as they were at
    each kick.
    - A GLQuake-like stream of 20,000 writes, with runs, repeats, scattered state and kicks mid-run, arrives
      unchanged in 7,506 headers, against 20,000 as pairs.
    - No word changes after its kick.
    - The replay goes through the same `pm2_wr`, so PM2FILL's `dma=1 replay=…` replays a capture through the
      packer: `pack=0` for the pairs, `dmakb=` for the buffer.
  - The new fence fill is host-tested too:
    - the pixel, its value in both halves at 16 bits, the scissor and texturing off at the fill;
    - every register as before afterwards, but the fill's own.
- **On the card:** the chip has to agree with the reading of the PRM (increment runs on the Delta's tags; the stores
  in any order give the same pixels). Conformance with each switch settles it.

### The switches

| Variable | Default | Off / other |
|---|---|---|
| `DGL_PM2_MCLK` | 75 on the proven CT6610, else the power-on clock | `=83`; `=50` or `=0` the power-on clock |
| `DGL_PM2_MCLK_FIX` | the warm-boot put-back on | `=0` refused as before |
| `DGL_PM2_DMA` | off (unchanged) | `=1` (the system VM), `=force` |
| `DGL_PM2_DMA_KB` | 256 | 16–256 |
| `DGL_PM2_PACK` | packed (with DMA) | `=0` tag/data pairs |
| `DGL_PM2_REUSE` | the stores reused (FIFO and DMA) | `=0` every slot every time |
| `DGL_PM2_ASYNC` | on with DMA | `=0` the front end drains each swap |
| `DGL_PM2_SWAP` | the flip in the stream | `=host` the host's flip after a Sync (no async) |

### Estimates for GLQuake demo1

The analysis, before any run of this. At 75 MHz the frame is +3.0 ms against 83, from t21's 50 and 83 MHz pair:
about 28 ms of the frame scales with the clock.

| Setup | 83 MHz | 75 MHz |
|---|---|---|
| FIFO (t27) | 17.08 measured | ~16.4 |
| DMA 128 KB, the drain each swap (t27) | 18.18 measured | ~17.2 |
| + async swap, the same buffer | ~19 | ~18 |
| + a frame of lead (256 KB, packed, stores reused), two buffers, the flip in the stream | ~25–30 | ~21–26 |
| + a third buffer, the host's flip at the fence (later) | ~29–31 | ~27–29 |
| The chip alone (replay with DMA: 30.7 ms; ~33.7 at 75) | 32.6 | 29.7 |

- **The 60 Hz rounding:** with two buffers and the chip the limit, a frame rounds up to 33.3 or 50 ms. At 75 MHz the
  chip's ~33.7 ms straddles 33.3, so the third buffer is worth more at the default clock.
- **The next limits are the chip's fill.** From the replay's modes at 83:
  - texture fetch, about 17 ms (all 33.4 against notex 16.7);
  - blending, about 9 ms (the lightmap pass: noblend 24.1);
  - the walk outside the screen, 5 ms (clip 28.3: exact host clipping is a trade once the host has time to spare);
  - the 60 Hz rounding.

## t28 and t29 (4f1f034 on the card): a frame of three periods; the fence read at the card's pace, a drawn fence, vsync off

### What the runs showed

All at 75 MHz, the system VM:

| Run | GLQuake demo1 fps (75 / 83 MHz) |
|---|---|
| everything on | 17.46 / 18.90 |
| `DGL_PM2_ASYNC=0` | 17.00 / 18.44 |
| `DGL_PM2_PACK=0` | 17.44 |
| `DGL_PM2_REUSE=0` | 17.29 / 18.79 |
| `DGL_PM2_DMA_KB=128` | 17.28 |
| t27's path | 16.44 / 17.81 |
| FIFO (`REUSE=0`) | 15.48 (15.52) |

- The 75 MHz default, the async swap's check, the fence (1C2000h) and the put-backs all worked.
- `fence_timeouts` was 0 throughout.

**Frame times (t29, `DGL_FRAMES`).** Of 968 frames, counted in 60 Hz periods:

| Periods | 1 | 2 | 3 | 4 | 5 | 6 | 7+ |
|---|---|---|---|---|---|---|---|
| Frames | 42 | 157 | 418 | 212 | 67 | 23 | 46 |

- The mean is 56.8 ms.
- There were no texture syncs, and uploads averaged 0.13 ms a frame.

**The profile (t29).** The host waited for the DMA's room 39.3% of the time and in the swap 32.8%. `splane=0`, so
nothing synced mid-frame. **The chip is the limit.**

**Frame 300.**
- In the live run it took 49.7 ms, three periods.
- The same stream replays in under two: the old capture's noflip is 30.6 ms at 75, and the new capture's modes are
  locked to the blank.
- So a frame the chip draws in ~31 ms missed the second blank, and the 60 Hz rounding turned a few milliseconds
  into 16.7.

**The suspect.** 4f1f034's swap waited for the frame before by reading the fence page in a tight loop. That is
hundreds of thousands of SGRAM reads a second through the bypass, while the chip draws.

### The changes

- **The fence read at the card's pace** (`DGL_PM2_FENCE_POLL=tight`: 4f1f034's loop). A waited-for fence is now
  read only when it can have changed:
  - **The shown slot** changes only at a blank. It is read once 64 polls after LineCount (a register) finds the
    blank begun, and once as the blank ends: two reads a frame.
  - **The drawn slot** is read every 128 polls of a register.
  - `frames_done` looks at each slot once a swap.
  - The DGL-PM2 line counts `fence_reads`.
  - `pm2_fence_pace_look` in fifo.c is host-tested (two reads a frame, one in each blank, never a frame without one;
    the drawn slot every 128 polls; tight every poll).
- **A drawn fence** (`DGL_PM2_DRAWN=0`: no drawn fence with vsync on, and texture memory's Syncs as before):
  - It is a second one-pixel fill, after the frame's last write and before its flip, at the page's +8.
  - `frames_done` counts frames drawn, so retired texture blocks come back before the blank.
  - Texture memory short with blocks retired: the back end's `room()` first calls the front end's `dgl_reap_wait`.
    That waits for the oldest unfinished frame through the device's new optional `frames_wait` (rg/device.h), at the
    card's pace, then reaps it. A full Sync remains the fallback when no such frame is left.
  - The back end's Syncs are counted in `dgl_texc.syncs` (DGL-TEX, DGL_FRAMES) and in DGL-PM2TEX's `syncs=`, with
    `reap_waits=`. test_pm2be checks the wait, the fallback and the switch.
- **Vsync off** (`DGL_VSYNC=0`, or the program's `dglSetVSync(0)`), with the DMA only:
  - There is no flip in the stream, so the chip never waits for a blank. The drawn fence is written each frame.
  - The next swap waits for that fence (one frame of lag), then the host writes ScreenBase, which the chip takes at
    the blank.
  - With the front end draining (`DGL_PM2_ASYNC=0`), the frame is done at its swap and is flipped there.
  - With two buffers, the next frame's first writes can show in the old one until the blank: vsync off's artefact.
  - The first frame flips in the stream. Without the DMA, vsync is ignored as before.
  - The DGL-PM2 line counts `host_flips`.
- DGL-STAT's `lag_us` is the shown fences', or with vsync off the drawn ones'.

### Switches added

| Variable | Default | Other |
|---|---|---|
| `DGL_PM2_FENCE_POLL` | the card's pace (LineCount) | `=tight` (4f1f034) |
| `DGL_PM2_DRAWN` | the drawn fence, texture reuse by frames drawn, a frame's wait before a Sync | `=0` as 4f1f034 |
| `DGL_VSYNC` (DOS-GL's) | 1 | `=0`: no flip in the stream, the host's ScreenBase write at the drawn fence |

### t30 (aac8cd6 on the card)

The suspect is out: reading the fence in a tight loop costs about 1% (17.28 against 17.47).

| GLQuake demo1 fps | 75 MHz | 83 MHz |
|---|---|---|
| vsync on (everything default) | 17.47 | 18.75 |
| `DGL_PM2_FENCE_POLL=tight` | 17.28 | |
| `DGL_PM2_DRAWN=0` | 17.72 | |
| vsync off (`DGL_VSYNC=0`) | 19.69 | 21.62 |

- Even with vsync off a frame averages 46–51 ms, so on average the chip's fill is the limit; frame 300 was a light
  frame.
- There were no texture syncs and no fence timeouts.
- The owner chose to merge now: the third buffer and one-pass lightmaps go to a later branch.

## PM5: Glide's back end (2026-12-14, not yet run on the card)

`glide/src/backend/3dlabs/pm2.c` (`mg_pm2_backend`) is probed after the Savage4's in `sst.c`. It follows the ViRGE's and
SiS 6326's pattern, with DOS-GL's findings on this chip.

- **The window:**
  - The device's 640x480 (or 800x600) at 16 bits (565), double buffered.
  - Z16 holds the Voodoo's 16-bit depth as it is, so LFB depth needs no conversion.
  - **Pitch:** TI's width table allows 1024 (so do 640 and 800), the Voodoo's stride, where LFB locks go straight
    into video memory. Without a depth buffer that is the default (since t35, below): at 640x480 the two buffers leave
    2.2 MB of textures.
  - With a depth buffer, the mode's own pitch, with every LFB lock through the core's converting shadow: the three
    buffers take 1.8 MB at 640x480, leaving 2.2 MB of textures, as the Voodoo's 2 MB (at 1024, 1.1 MB).
    `pm2_pitch=0` or `1024` chooses.
- **The clock:** DOS-GL's default and rules. `pm2_mclk=MHz` (`glide/docs/config.md`) sets the device's
  `rg_pm2_mclk_mhz`, since the overlay has no C library's `getenv`.
- **Clears:** the layer's block fills under the 3D state (`pm2_3d_clear_rect`).
- **Flips:** queued in the stream (`pm2_queue_start`), one per interval. Swap interval 0 waits for the frame, then the
  host writes ScreenBase, which the chip takes at the blank.
- **Gamma:** the RAMDAC's palette, which the 16-bit mode reads one component at a time.
- **Triangles:**
  - They are clipped to Glide's clip window on the CPU where they reach past it, because the chip walks scissored
    pixels at its fill rate. The scissor is the clip window as well.
  - The Voodoo's level per piece (share.c's `mg_split`; the chip has no mipmaps), one filter per piece.
  - The chip's own clamp. The texture manager's padding to 32-texel rows repeats or replicates the edge as the clamp
    asks.
- **Combines:**
  - MODULATE throughout: the texel by a white vertex for DECAL, by the combine's factor otherwise.
  - The core's combine units work out the vertices' colour where no texel is involved.
  - The local's term is dropped where the texel is added to or subtracted from it. Each approximation is said once.
- **Alpha:** flat across a triangle on this chip, so the vertices' average is used where a blend or test reads it
  (said once).
- **Blends** (`rules.c`, DOS-GL's recipes):
  - the chip's own: 84 (SRC_ALPHA, ONE_MINUS_SRC_ALPHA), 81 (ONE, ONE_MINUS_SRC_ALPHA) and 16 (ZERO, ONE);
  - ONE, ONE through 81 with the source alpha 0;
  - SRC_ALPHA, ONE through 81 with the colour premultiplied at each vertex (by the texel's alpha: as ONE, ONE);
  - ZERO, ONE_MINUS_SRC_ALPHA through 84 with a black source;
  - ZERO, SRC_ALPHA and ONE_MINUS_SRC_ALPHA, SRC_ALPHA through 84 with the vertex alpha inverted (by the texel's
    alpha: 50%);
  - ZERO, ZERO as black.
  - **Every other pair is drawn as a 50% blend**, said once; `g100_additive=1` skips them instead. This includes the
    colour modulates (DST_COLOR, ZERO; ZERO, SRC_COLOR), ONE_MINUS_DST_COLOR, PREFOG_COLOR and the saturate.
- **The alpha test and the chroma key** (`pm2g_bounds`):
  - On textured triangles the alpha test is the chroma test's bounds on the texel's alpha, the reference divided by
    the vertices' alpha.
  - The chroma key is keyed texture variants (the key's texels get alpha 0) plus bounds from alpha 1 up.
  - A NOTEQUAL test together with the key keeps the key alone (said).
  - Untextured triangles are kept or dropped whole by their alpha, and by their colour for the key.
- **Fog:** per vertex, the Delta's F.
- **A stopped engine:** the device's recovery, three times, then nothing more is drawn (said).
- **The overlay** (Open Watcom, no C startup): the layer and the device are in `HAL_OW_RG`, with `mode/timing.c`.
  - Under `__WATCOMC__` the device reads no environment and has no capture or DMA.
  - The layer's `pm2_stop_why` formats through `rg_snprintf` (rg/log.c, the runtime's formatter).
  - `pm2_mclk_choose` parses without `atoi`.
  - Two auto arrays initialised from variables became assignments.
  - check-clib, check-exports and check-header pass.
- **Host checks:** `test_pm2glide` checks the blend recipes, and the bounds against the alpha test itself for every
  function, reference, vertex alpha and texel (exact at a vertex alpha of 255, within a level otherwise), key or not.
  The host replay (`hreplay`) builds with the back end.
- **Not yet:** a `3dlabs` class in `glide/tests/conform/manifest.json`. One goes in only where Glide's conformance on
  the card measures a difference.

## The state at the merge (2026-12-14)

**Defaults:**
- The memory clock is **75 MHz** on the proven CT6610 (PCI subsystem 1102:100F, the BIOS's a6002021h/20h), 83 when
  asked, and put back at every close. A clock left raised is put back first.
- **The input DMA is opt-in** (`DGL_PM2_DMA=1`) and runs **in GLOS's system VM only**: it is refused where VDS is
  present, until GLOS's guard calls `rg_engine_settle` for the Permedia 2 (branch `pm2-settle`, to rebase when the
  coordinator says).
- With DMA: 256 KB, packed, the async swap with its fences, one frame of lag.
- The Delta's stores are reused on both paths.
- **Vsync off is available** (`DGL_VSYNC=0`, with DMA).
- Glide's back end uses the same clock rules (`pm2_mclk`) and the FIFO.

**The numbers (GLQuake demo1, the tualatin):**

| Configuration | fps |
|---|---|
| 50 MHz, FIFO (t21) | 13.11 |
| 75 MHz, FIFO (t28) | 15.48 |
| 75 MHz, DMA as t27 (t28) | 16.44 |
| 75 MHz, DMA with every default (t30) | 17.47 |
| 75 MHz, vsync off | 19.69 |
| 83 MHz, DMA with every default | 18.75 |
| 83 MHz, vsync off | 21.62 |

- The chip alone draws frame 300 in about 31 ms at 75 MHz (the replay's noflip).
- Most frames take three 60 Hz periods, because the chip's fill is the limit (t29).

**What's left:**
- A third buffer with the host's flip at the drawn fence, where the heap has room: it hides the rounding to 60 Hz
  periods.
- One-pass lightmaps.
- The pm2-settle rebase, so DMA can run in a GLOS machine.
- Whether a warm boot keeps the TVP4020's PLL (the put-back is there either way).
- Glide on the card: its conformance, the GTA and Screamer Rally replays, and a conformance class where measured.
- 1024x768 (the layer can set it; no run has shown it).

## t31 (c2d8ca4 on the card) and the fixes after it (2026-12-14)

**DOS-GL:**
- GLQuake at 75 MHz: 17.76 fps with DMA, 15.45 through the FIFO.
- Conformance at 16 bits: 83 of 84, in machines without DMA and in the system VM with it.
- **t80 (depths read back) failed.** The back end had no `read_depth`, so `glReadPixels` of GL_DEPTH_COMPONENT was
  refused. It now reads the localbuffer back:
  - linear, at the device's `z_off`, rows top down at the colour buffers' pitch;
  - Z16 over 65535, or Z15 over 32767 under the one-bit stencil;
  - after a sync;
  - a patched localbuffer (`DGL_PM2_ZPATCH`) is said to read wrongly.
  - test_pm2be checks the rows, the scales, the stencil bit and the edges.

**Glide's clock default was refused.** The runtime's clock is the BIOS tick (54.9 ms) and read 49.887 MHz, so the
100 ms measurement fell outside the power-on window. `pm2_mclk_measure_khz` now starts and ends on the host clock's
edges, which makes a coarse clock's steps whole in the time measured. test_pm2_mclk measures the power-on clock to
60 kHz with a 54.9 ms clock from anywhere in a tick.

**Glide conformance: 21 of 27.**

| Test | Off by | Cause | Now |
|---|---|---|---|
| t04 | 0.08% | coverage on edges | **fixed (to check)**: vertices a 64th up and left |
| t08 | 0.05% | coverage on edges | as t04 |
| t07 | 10.5% | W in Z16 | a `3dlabs` class, not gated, as every 16-bit card |
| t13 | 22.9% | frame 0: cells 8 and 10-15 need an add, the subtraction or a texel-alpha lerp | those cells approximate in the class; frame 1's vertex-alpha cells by the slices (to check) |
| t14 | 9.4% | an iterated alpha ramp drawn as two flat triangles | **fixed (to check)**: alpha slices |
| t22 | | capture only, as everywhere | |

- **t04 and t08:** each differing pixel was the Voodoo's left or upper neighbour, so the edges sat right and down
  where a sample lies on an edge.
  - The vertices now move a 64th of a pixel up and left by default (`pm2_bias=X,Y` in 64ths; ViRGE's is a 64th
    left).
  - The texture is taken back along its gradients by as much: the SiS 6326's way.
- **t14 and t13's alpha cells:** the chip's alpha is flat across a triangle. Where the blend or the alpha test reads
  the vertices' alpha and it varies by more than 8 levels, the triangle is now cut into slices at most 8 levels apart
  along it, each drawn with its middle's: DOS-GL's way. Every value of a GrVertex is linear on the screen, so the cuts
  interpolate exactly.

**Replays.** GTA and Screamer Rally ran to their ends (150 and 140 frames, no sync timeouts or recoveries).
- GTA against the emulated Voodoo's frames (RetroGPU's regress-gta, the same trace; `tools/imgcmp.py`: tolerance 40,
  5%, edges masked):
  - frame 60: no pixel beyond 40;
  - frame 150: one pixel.
- **Screamer Rally ran the 150-frame trace (sr-voodoo-150), which has no reference frames.** Comparing it needs the
  389-frame trace (sr-389: references at 60, 150, 250 and 300), as the SiS 6326's lane used.

### t32 (1276233 on the card)

- **DOS-GL:** t80 passes, in a machine and in the system VM with DMA. Conformance at 16 bits is 84/84 both ways.
- **Glide's clock:** 74,453 kHz by default (it read 49,860 before).
- **Glide conformance: 24 of 27.** t07, t08 and t14 are fixed. t04, t13 and the capture-only t22 still fail.
- **t13:** the `3dlabs` class applies; frame 0 passes with its cells approximate. The runner's summary prints the worst
  gated frame's share even when that frame passed (frame 0's 22.9%).
  - The failing frame is frame 1: cells 0, 1, 6 and 7 at 25–54%. Each takes its alpha from the constant or the
    iterated alpha, but MODULATE multiplied in the 4444 texture's own alpha.
  - **Fixed (to check):** where the alpha combine doesn't take the texel, the texel's alpha now reads as 1
    (TextureDataFormat's NoAlphaBuffer), so the fragment's alpha is the vertices' alone. This doesn't apply with the
    chroma key, whose texels need their alpha 0 for the chroma test.
- **t04:** 208 pixels (0.068%) at a 64th up and left. Most lie on the quad's shared diagonal and the fan's edges,
  each the Voodoo's left neighbour's. A bias sweep (`pm2_bias`) decides.
  - If no shift passes, the class marks t04's edges as the ViRGE's, the Radeons' and Rankine's are (0.06–0.08%: the
    Voodoo evaluates edges in sixteenths of a pixel).
- **Replays** against RetroGPU's regress references (tolerance 40, 5%, edges masked):

  | Replay | Frame | Pixels beyond 40 | Share |
  |---|---|---|---|
  | GTA (gta-voodoo-300) | 60, 150, 240, 295 | 0 each | 0.00% |
  | Screamer Rally (sr-389) | 60 | 0 | 0.00% |
  | | 150 | 128 | 0.07% |
  | | 250 | 556 | 0.24% |
  | | 300 | 310 | 0.14% |

  - Both pass, as the SiS 6326's did (0.11–0.27%).
  - Screamer Rally's frame 150 is indistinguishable from the Voodoo's, so the white wash seen in sr-voodoo-150's
    frame 140 (t31) looks like the game's own fade. That trace has no reference to prove it.

### t33 (2e4c721 on the card): the bias settled

- **t13 passes.** Glide's conformance would be 26 of 27 (t22 is capture-only) with a passing bias.
- **The sweep of `pm2_bias`.** Shares of t04's pixels off; 0.05% passes.

  | X,Y (64ths) | t04 | t08 |
  |---|---|---|
  | 0,0 | 0.08% FAIL | 0.05% FAIL |
  | −1,−1 (t32) | 0.07% FAIL | pass |
  | −2,−2 | 0.05% FAIL | pass |
  | −1,−2 | 0.07% FAIL | pass |
  | −2,−3 | 0.06% FAIL | pass |
  | −2,−1 | 0.04% | pass |
  | −3,−3 | 0.04% | pass |
  | −4,−4 | 0.04% | pass |
  | **−3,−2** | **0.03%** | pass |

  **The default is now −3,−2** (3/64 left, 2/64 up). It has the least t04, and its neighbours −3,−3, −4,−4 and −2,−1
  pass too.
- **Replays** with 2e4c721, which reads the texel's alpha as 1 where the alpha combine doesn't take it: the same as
  t32. GTA has no pixel beyond 40 at 60, 150, 240 or 295. Screamer Rally has 0, 128, 556 and 310 at 60, 150, 250
  and 300.

### The live Screamer Rally's blank screen (62490b7, a GLOS machine, the owner watching)

**What happened:**
- Glide's runtime measured the power-on 50.1 MHz as 54.3. Its clock is the BIOS's tick, which GLOS's machine keeps,
  and it ran 8% fast there.
- So the warm-boot check took the clock for a raised one, and its put-back's read-back failed on the same clock.
- The 75 MHz raise's read-back failed too ("Count's rate wrong"). The put-back after it failed its read-back, so it
  took the soft reset.
- **The soft reset puts the display's registers to the chip's own values:** GLOS's guard found VClkCtl 0 (the pixel
  clock off; healthy is 40h) and ChipConfig 26h (the SVGA on). The game ran with no picture.
- The replays and the conformance read the frame buffer back, so they never showed it.

**The fixes:**
- **The clock is measured against the chip's own video timing.** Wherever a mode of the layer's is set and the
  display is on, Count is counted over whole frames: htotal x vtotal pixels of the pixel PLL the layer set, from
  14.31818 MHz exactly, a frame starting where LineCount drops by more than half a frame. The host's clock is out of
  it, in a GLOS machine and under DJGPP alike.
  - Without a mode (the probes in text mode), the host's clock as before, read at its edges.
  - test_pm2_mclk: 50.114 MHz to 60 kHz with the host's clock 8% fast; the display off falls back to the host's
    clock.
- **The display is on again before every read-back** (the set, the put-back, the power-on), so a read-back failing
  never leaves it off.
- **`pm2_soft_reset` keeps the display's registers:** VClkCtl, ChipConfig, FIFODiscon, the apertures, and the timing
  generator (VideoControl last). It writes BypassWriteMask all ones, as the mode set does. It counts its resets
  (`pm2_soft_resets`).
- **A clock change at the open that took a soft reset sets the mode again,** as the recovery does, and says so
  (`DGL-PM2 a clock put-back reset the engine: the mode set again`).

## t35 (c09f697 on the card): Screamer Rally's read lock each frame

The owner found the live Screamer Rally slow, and the replay agreed: sr-389 at 2.8 fps (t32 to t34), against GTA's
28 fps on the same card and build and the SiS 6326's 10.3 in a P3-450.

**The cause: a read lock of the back buffer each frame, through the shadow.**
- Screamer Rally read-locks the back buffer just before every swap (389 read locks in 389 frames; GTA none).
- At the mode's pitch (640) every lock goes through the core's shadow at the Voodoo's 2048-byte stride. A read lock
  fills it from video memory: 307,200 pixels, 16 bits at a time.
- **Each read crosses the bus alone** (the frame buffer is uncached), at ~1,000 cycles. Bench E, the profiling
  overlay's `MGL-LFBREAD`: 965 cycles a 16-bit read, 977 a 32-bit one, 1,597 a 64-bit one.
- The profile put ~320M cycles a frame in the LFB stage, ~80% of the frame. Drawing (FIFO waits) took ~25 ms a frame,
  texture downloads 0.5 to 4 ms: the texture heap, the alpha slices and the syncs were not it.
- The SiS 6326 opens at the Voodoo's pitch, its locks straight into video memory: it never paid this.

**The fixes:**
- **No depth buffer: the Voodoo's pitch by default** (`pm2_pitch=-1`). Locks then go straight into video memory, at
  the cost of 2.2 MB of textures at 640x480 instead of 2.8. A window that can't open at 1024 opens at the mode's own.
- **Read locks through the shadow read whole rows, 64 bits at a time** (the core's `lfb.c`, every back end with a
  shadow: the ViRGE and the Savage4 too). The x87's FILD/FISTP move eight bytes exactly (an integer load), one bus
  read each; 32 bits where the overlay can't. `lfb_read=16` keeps the old copy; `MGL-LFB` counts the read locks
  (`reads=`).

| Run (bench E, sr-389 or gta-voodoo-300) | Pitch | fps | Images |
|---|---|---|---|
| t34: SR, c09f697 | 640 | 2.8 | the reference |
| t35: SR, profiling, `lfb_read=16` | 640 | 2.9 | as t34 |
| t35: SR, 64-bit reads | 640 | 6.0 | as t34 |
| t35: SR, `pm2_pitch=1024` | 1024 | 17.4 | as t34 |
| t35: GTA, 64-bit reads | 640 | 28.0 | as t34 (28.0) |
| t35: SR, the new default (no depth buffer: 1024) | 1024 | 17.4 | as t34 |
| t35: GTA, the new default | 1024 | 27.9 | as t34 |

- The images were the same at every frame captured (the four CRCs).
- Glide's conformance with the new overlay (`check --bench tualatin`): 26/27 as t34, every test's worst fraction the
  same (t22 capture-only).
- `MGL-PROF`'s line is cut at ~250 characters, so the profile's later stages (`lfbsync`, `lfbwb`) were lost after
  frame 50; frame 50's `lfb` alone settled it.


## The attach (GLOS's desktop through its loadable 3dlabs module, 2026-12-17)

GLOS's desktop draws through a family's 2D engine, the family's code a loadable kernel module (GLOS's
`docs/v1/desktop-2d-plan.md` and `loadable-drivers-plan.md`, K5): GLOS sets the mode, the module's start says by PCI
ids whether the card is its family's, and its attach puts the engine on GLOS's screen. The ViRGE's was the first
(docs/s3.md, "The attach"); the Permedia 2's follows it. Its BIOS has no linear mode at all (PM0, and VBELIST below),
so every desktop on the Tualatin is one of GLOS's own modes, set with this layer's mode code.

- **The API** (`hal/include/rg/3dlabs_dev.h`, `hal/src/rg/3dlabs_attach.c`):
  `const rg_device *rg_3dlabs_attach(const rg_attach *a)`, `void rg_3dlabs_detach(void)`,
  `int rg_3dlabs_pci_match(unsigned vendor, unsigned device)` (104C:3D07, TI's TVP4020; 3D3D:0007, 3Dlabs' own; not the
  Permedia 2v, 3D3D:0009) and `const char *rg_3dlabs_attach_why(void)`, as the s3's. Beside them the engine's surface
  rule: `int rg_3dlabs_pitch_ok(uint32_t pitch_bytes, uint32_t bpp)` and `uint32_t rg_3dlabs_pitch_bytes(uint32_t
  width, uint32_t bpp)` (the smallest pitch of the rule holding `width` pixels: for GLOS's own modes and for surfaces in
  the card's memory), and `void rg_3dlabs_attach_skips(uint32_t *calls, uint32_t *targets)` (below). The input is
  `rg_attach` (`hal/include/rg/device.h`), GLOS's `struct gfx_attach` field for field.
- **What it does:** no BIOS, no mode set, no PCI configuration written, no VGA register touched; the RAMDAC only
  through the cursor's hooks. The card is the Permedia 2 whose BAR2 aperture (the frame buffer X.Org and the layer use)
  or BAR1 aperture (8 MB each, the same memory) holds `phys`, found by configuration reads (buses 0-7, function 0);
  its memory the caller's figure, else MemConfig's banks (X.Org's: 2 MB each). Region 0 (BAR0, its first 64 KB) is
  mapped through the port's `sys_map_phys`; the frame buffer isn't (the attach never touches its pixels). Reads only,
  then: no reset under way, region 0 answering, the aperture holding the screen the standard view (ApertureOne or Two
  bits 0-9 clear: no byte swap, packed 16-bit, SVGA or ROM access, so that the CPU's pixels are the engine's), and the
  engine idle within 100 ms by the settle's look (`settle.c`: DMACount 0, InFIFOSpace at least 256, FIFODiscon's
  graphics-processor-active bit clear). Only then is the layer the attach's: a Sync (100 ms), and the 2D state for the
  screen (`pm2_engine_init_at`: X.Org's Permedia2InitializeEngine at the screen's width and depth), the screen the
  target. `rg_3dlabs_detach` syncs, hides the cursor if its hooks showed it and unmaps; safe twice, and an attach
  detaches the one before.
- **The rule for every surface** (the engine addresses buffers as base + y x W + x pixels, W from TI's table of
  partial products, `width.c`): its pitch W pixels of its depth for a W of the table (32 widths from 32 to 2048, among
  them 640, 800, 1024, 1152, 1280, 1600, 2048; not 1200, 1360, 1366, 1400, 1440, 1680 or 1920), its first pixel 8-byte
  aligned and a whole pixel from the card's memory's start (at 24 bits a multiple of 3 too: 24 bytes), inside the
  memory, at most 2048 x 2048. The attach refuses a screen that breaks it. The hooks can't refuse, so a target that
  breaks it turns the drawing hooks off until the next good target, each call skipped and counted
  (`rg_3dlabs_attach_skips`; nothing drawn, never anywhere else). A source for `copy_from` may have any pitch of whole
  pixels (another width than the target's goes a row at a time); its depth must be the target's.
- **Refused:** a depth other than 8, 15, 16, 24 or 32; a screen past 2048 x 2048; a pitch not of whole pixels, short of
  the width or not of the table; a first pixel not 8-byte aligned or (24 bits) not a whole pixel in; an address in no
  Permedia 2's aperture; memory decoding off; region 0's map refused or reading all ones; a soft reset under way; the
  screen past the card's memory; an aperture not the standard view; the engine busy for 100 ms or not answering a
  Sync. Each with its reason (`rg_3dlabs_attach_why`), each leaving nothing mapped.
- **The device it gives:** `target`, `clip`, `fill`, `copy`, `copy_from`, `image`, `mono`, `cursor_load`,
  `cursor_colours`, `cursor_show`, `cursor_move`, `idle`, `sync`, `caps`, `info`, `surface` (the screen as
  `RG_SURF_FRONT`); the rest NULL. Offsets count from `phys`, as the s3's. The cursor is the RAMDAC's own (PM2CURS's:
  its image in the RAMDAC, `cursor_load`'s offset unused), so it costs the attach nothing in the card's memory.
  **Flags: none** (`rg_device.flags` 0): no known partial gap. Transparent mono is the layer's one pass of the
  foreground through the mask, byte-exact since PM1 and here; 24 bits draws every operation (below).
- **15 bits:** the engine's 16-bit pixels; values as GLOS packs them (555). The layer's mode code now sets 15-bit modes
  too (RGBA5551, X.Org's depth 15).
- **24 bits (packed):** TI's TVP4020 added a 24-bit pixel to the Permedia's (FBReadPixel 4): "all pixel operations are
  available at this size except block fills", which the memory allows only for a colour of three equal bytes (TI PRM
  F5.8 and 5.10.2). X.Org's glint driver runs the Permedia 2 at 24 bits with fills, copies and bitmaps. The layer at 24
  bits: fills by block writes for greys (black, white, the Classic theme's C0C0C0: the common desktop fills) and by a
  flat colour otherwise; copies a pixel at a time, never packed; images and mono as at the other depths, the value's
  low three bytes. Its modes: RGB888 (RAMDAC colour mode 9) with the horizontal timing in 64-bit units of 8/3 pixels
  (X.Org's Shiftbpp: x 3 / 8), so every horizontal value a multiple of 8 pixels (DMT's 640, 800, 1024 and 1280 are);
  640x480, 800x600, 1024x768 and 1280x1024 fit the 4 MB (the last 3.75 MB: true colour that 32 bits has no room for).
- **One layer fix found here:** `engine2d.c`'s `stream()` (mono's mask words, images' pixels) read InFIFOSpace itself
  and wrote the FIFO full, while `fifo.c` remembers the room it last read (c189cd9, 2026-12-13, after PM2TWOD's last
  card run): the next `pm2_fifo_wait` trusted the stale figure and its writes went into a full FIFO and were lost. On
  bench E, PATTACH's first run: mono-15 and mono-16 FAIL, the opaque 600x300 picture's background pass missing,
  ErrorFlags bit 0. Now each run of 16 words is reserved through `pm2_fifo_wait` (with the input DMA, the buffer's
  room), and `test_pm2_tri` streams pictures and images on its FIFO model (2354 overruns before the fix, 0 after).
  DOS-GL's and Glide's devices draw mono and images through the same code.
- **The module** (`make kmod-3dlabs`, `build/kmod/3dlabs.o`): `hal/src/rg/3dlabs_attach.c` and the layer's `chip.c`,
  `wait.c`, `fifo.c`, `dma.c`, `width.c`, `engine2d.c` and `cursor.c` (not `mode.c` or `mclk.c`: GLOS sets its modes;
  not `tri.c`, `tex.c`: the 3D, FPU code), each with GLOS's kernel flags, combined with `ld -m elf_i386 -r -S`.
  18,737 bytes of code, 2,637 of read-only data, 36 of data, 336 of bss (21.7 KB); R_386_32 and R_386_PC32 relocations
  alone. Its undefined names: `hal_div64 memset snprintf sys_alloc sys_delay_us sys_dos_alloc sys_dos_free sys_free
  sys_inb sys_inl sys_map_phys sys_outb sys_outl sys_time_us sys_unmap_phys vds_lock vds_present vds_unlock`, every
  one in GLOS's K5 `kernel/kexports.list` (the input DMA's start is never called: VDS refuses in GLOS's kernel, and the
  FIFO's writes are the only way). The table of widths moved out of `mode.c` into `width.c` for it, and
  `pm2_engine_init` (the mode's 2D state) into `mode.c`, beside `engine2d.c`'s `pm2_engine_state` and
  `pm2_engine_init_at`. `make kmod-3dlabs-modes` builds the same with `mode.c` and `mclk.c` (GLOS's own modes from the
  module, below): 37,342 bytes of code, 7,103 of read-only data, 47 of data, 3,664 of bss (48 KB); beyond the 2D
  module's names it needs `hal_timing_dmt memcmp memcpy strcmp strlen strncpy sys_real_ptr sys_rm_int`, all exported
  (`mclk.c`'s one 64-bit division, libgcc's `__udivdi3`, made 32-bit: its operands are bounded). The host tier builds
  all three.
- **Host:** `test_pm2_attach` (the PCI ids, the rule, every refusal and that each leaves nothing mapped, the drawing
  through the hooks alone at 8, 15, 16, 24 and 32 bits at the memory's start and 192 KB in, through both apertures,
  against `sw2d.c`, bad targets skipped and counted, the cursor hidden by the detach, no PCI write); `test_pm2_2d` at
  24 bits (its model refuses a block fill of a non-grey and a packed copy there); `test_pm2_mode`'s 15- and 24-bit
  modes.
- **PATTACH** (`tests/3dlabs/pm2twod.c` built with `PM2TWOD_ATTACH`, as VATTACH is VTWOD): the mode set as GLOS will
  set its own (the layer's mode code; no BIOS), the test's own mapping of region 0 let go, the screen attached by its
  address, pitch and depth alone (the memory left to MemConfig), PM2TWOD's cases through the hooks alone with the
  defaults (block fills, packed copies, the Color register); at 15, 24 and 32 bits the screen 192 KB in, at 32 through
  BAR1. Then a target the engine can't address, the cursor's hooks (at 16: the RAMDAC read back) and the detach.
  First, nine screens it must refuse.

**On bench E (the Tualatin, GLOS API 2.31, `--direct`, 2026-12-17):**

| Job | Result |
|---|---|
| `PATTACH` (the first) | 54 of 56: mono-15 and mono-16 FAIL, ErrorFlags 1 (the stream fix above) |
| `PATTACH` | 56 of 56: refuse; 8, 15, 16, 24 and 32 bits each mode, attach, fill, copy, copy-from, mono, image, mixed, bad-target, detach; cursor-16; engine-idle, restore |
| `PATTACH seed=7 ops=1500` | 56 of 56 |
| `PATTACH own` (every mode by `pm2_own_set`, below) | 56 of 56; no video memory kept, the BIOS's text mode at the end without 80h, the restore exact |
| `PATTACH own size=1024x768 8 15 16 24` | 47 of 47 (pitches 1024, 2048, 2048 and 3072 bytes; 64.98 MHz) |
| `PM2TWOD 8 15 16 24 32` | 54 of 54: every way at every depth, FBSourceData images and flat fills at 24 too |
| `PM2MODE 640x480x24`, `640x480x15`, `1024x768x24` (secs=3) | PASS: the PLL locked in ~1 ms, LineCount's frame 16,677 us for the mode's 16,683 (1024x768: 16,671 for 16,665), 11 CPU pixels read back, the restore exact. Not watched: the picture itself is the owner's to see |
| GLOS's `VBELIST` | "Creative Graphics Blaster Exxtreme", VBE 2.0, 4096 KB, 2 modes: 640x400x8 and 640x480x8, no linear window. bpp24=0 bpp32=0 bpp16=0 bpp15=0 bpp8=2 |

Logs: `out/bench/tualatin/{pattach-1,pattach-2,pattach-3,pm2twod-24,pm2mode-*,vbelist}-*/files/`.

- **The 24-bit answer:** the engine draws 24 packed (TI's reference, X.Org's driver, and PATTACH and PM2TWOD byte-exact
  at 24 on the card), and the modes exist as GLOS's own (the layer sets them: no VBE mode at any depth but 8). So
  24-bit desktops can be offered on the Tualatin once GLOS's own modes set them, the owner having seen one (the
  monitor's picture at 24 bits isn't checked by any readback).
- **What GLOS's glue needs** (its `kernel/gfx/3dlabs_kmod.c`, the s3's twin): start by `rg_3dlabs_pci_match` over
  class 03 cards; attach copying `gfx_attach` across field for field (bpp 8, 15, 16, 24, 32 as GLOS has them;
  vram_bytes 0 is fine); detach. Its `gfx_mod` limits: align 8, coord_max 2048, and a pitch rule `pitch_mult`/
  `pitch_max` can't say: set both to the screen's pitch at the attach (its `ops` then not const), so rgdesk gives the
  engine only surfaces of the screen's pitch, or grow `gfx_mod` at its end with a `pitch_ok` hook pointing at
  `rg_3dlabs_pitch_ok` once windows' pixels live in the card's memory (and lay those out at `rg_3dlabs_pitch_bytes`
  pitches). Its own modes: pitches from the same table (`pm2_mode_compute` gives them). A `sync` of -1 means the engine
  stopped (`pm2_dead`): every later hook draws nothing, so rgdesk should detach and let the CPU draw until the next
  mode set (the settle, `rg_engine_settle`, can reset the engine). Region 0 is then mapped twice in the kernel (GLOS's
  `display.c` keeps its own 32 KB for its guard): the port's `sys_unmap_phys` must free only the attach's mapping.
- **GLOS's own modes** (`pm2_own_set`, `hal/src/3dlabs/mode.c`; GLOS's own.c calls each family's compute-then-set,
  as `virge_crtc_compute` and `virge_mode_set`): `int pm2_own_set(const struct hal_timing *t, unsigned bpp, unsigned
  pitch_px, uint32_t *pclk_khz, const char **why)`. Any timing `pm2_mode_compute` takes: 8, 15, 16, 24 and 32 bits, no
  interlace or double scan (so no zoom), the horizontal values whole units (4 pixels; 2 at 32 bits; 8 at 24), each
  within 11 bits, the pixel clock 13.75-230 MHz within 0.5% of the PLL's, the frame within the card's memory; the
  pitch must be TI's width for the mode's width (`pm2_width_pp(t->h_active)`: GLOS's `own_pitch_px` for the family).
  The writes are `pm2_set_mode_ex`'s, the same list every probe and DOS-GL's device set modes with on bench E since
  PM1 (the timing generator, pixel PLL A and its lock, the RAMDAC's colour mode, misc control and palette, VideoControl,
  SR05 and ChipConfig handing the screen from the SVGA to the timing generator; the 2D engine's state; the screen
  cleared black), without what a DOS program's return to text needs: no copy of video memory (`pm2_set_mode_ex`
  allocates 4 MB for it), no BIOS call (a PLL that doesn't lock: everything put back but the BIOS's mode, GLOS's to
  set). A set that finds the VGA showing again (GLOS's guard and BIOS brought a text mode back) reads the state found
  afresh. It needs from GLOS: the card found and mapped by `pm2_find` and `pm2_map` (PCI configuration reads only:
  memory decoding as the BIOS leaves it; region 0's first 64 KB and BAR2's `vram_bytes`), the VGA's real ports (3C4h/
  3C5h for SR05, 3CEh/3CFh, 3C8h for the check that they reach the card), no PCI configuration write, no BIOS call, no
  saved VGA state but its own guard (display.c's snapshot and `pm2_settle`, which already puts back the layer's modes
  after DOS-GL's programs) and its BIOS mode set to return to text; or the layer's `pm2_text_mode_ex(0)` and then the
  BIOS's mode (memory cleared: the fonts load again). After the set: the frame buffer is BAR2 (`pm2.fb_phys`; GLOS's
  PCI scan has it), the screen at its offset 0, `pm2_current()->pitch_bytes` apart (`pitch_px` x its bytes a pixel),
  the display start `pm2_set_start` (8-byte units, taken at the blank), the card's memory `pm2.vram_bytes`: GLOS's
  `gfx_attach` from those. Where the code lives is GLOS's choice: its image (own.c's HAL files, as `s3/mode.c` is,
  with `chip.c`, `wait.c`, `fifo.c`, `dma.c`, `width.c`, `engine2d.c`, `mclk.c` beside `mode.c`: the layer's own
  copy of `pm2`, apart from the module's) or the module (`kmod-3dlabs-modes`, reached through `gfx_mod`).
- **Owed:** GLOS's own.c family for the Permedia 2 on `pm2_own_set`, the glue and the module in GLOS's pack, then a
  watched desktop session on the Tualatin.

## A killed program's Sync tag (bench E, 2026-12-24 and 12-29)

**What was seen** (12-24, GLOS 35e974a2, the W5 session's step 9): after `glos kill` of a windowed TEXCUBE, every
later windowed DOS-GL program spent ~4.66 ms a present in the window's drain (the device's sync before
DRAW_PRESENT_BEGIN) instead of ~4 us, its fence fell from ~756 to ~100 us, DGL-STAT's drain_ms (the front end's drain
before the swap) fell from ~330 a second to 0, and the frame rate stayed 69.7: the wait for the chip had moved from one
Sync to the next.

**The cause.** Every Sync (fifo.c's `pm2_sync`; GLOS's 3dlabs module calls the same code) writes FilterMode and Sync,
then reads the output FIFO until the Sync tag comes back: each takes its own tag. A program killed between its Sync and
the tag's read (a windowed TEXCUBE spends ~38% of its time there: the drain and the fence) leaves the tag in the output
FIFO, and from then on every Sync takes the tag before its own and returns one Sync early, its own tag left for the
next. So the front end's drain returned at once, the present's drain waited out the frame, and the fence returned
before the copies were drawn (END given to GLOS with the copies still running, and `pm2_quiet` saying idle while the
engine drew: GLOS could take an engine still busy, and the CPU could write a texture the chip still read). GLOS's kill
path is a normal end (settle 0, IDLE): nothing reads the output FIFO, and GLOS's module's own Sync at its attach keeps
the one word there.

**PM2REGS** (`tests/3dlabs/pm2regs.c`, GLOS's window mark; reads alone: PCI configuration, region 0's control
registers, OutFIFOWords five times 10 ms apart, the graphics registers' modes only while the engine reads idle; never
the output FIFO itself, no write, no BIOS call), on the Tualatin under GLOS fcabb508, 12-29:

| When | InFIFOSpace | OutFIFOWords | DMAAddress / DMACount | FIFODiscon | ErrorFlags | FilterMode | ChipConfig |
|---|---|---|---|---|---|---|---|
| desktop off, as found | 258 | 0 | 0 / 0 | 0 | 0 | 400h | 26h |
| desktop on, before any TEXCUBE | 258 | 0 | 0 / 0 | 0 | 0 | 400h | 04h |
| after a windowed TEXCUBE's own end | 258 | 0 | 0 / 0 | 0 | 0 | 400h | 04h |
| **after `glos kill` of a windowed TEXCUBE** | 258 | **1** | 0 / 0 | 0 | 0 | 400h | 04h |
| after the old TEXCUBE again (drain 4,661 us, fence 121 us) | 258 | **1** | 0 / 0 | 0 | 0 | 400h | 04h |
| after the fixed TEXCUBE ("1 words ... read out at the attach"; drain 4 us, fence 752 us) | 258 | 0 | 0 / 0 | 0 | 0 | 400h | 04h |

Every other register read the same in every row (IntFlags 30h, IntEnable 0, ResetStatus 0, MemConfig a6002021,
VideoControl 00010029 with the desktop on; StatisticMode, RasterizerMode, ScissorMode, the texture, fog, colour, blend,
dither, logic-op, depth and stencil modes 0; LBReadMode and FBReadMode 65h, FBWriteMode 1, Window 40000h). The old
TEXCUBE after the fixed one: drain 4 us, fence 747 us. A full-screen run of the fixed TEXCUBE with the desktop off
(54.6 fps, the clock at 75 MHz and put back) read nothing out and said nothing.

**The fix: whoever starts on the engine reads the stale words out.** `pm2_out_fifo_drop(us)` (fifo.c, cold): with the
engine idle (within `us`; 0: now) the output FIFO read out a word at a time while OutFIFOWords says one is there, at
most 4096 (the words read, or -1 with the engine busy and nothing read). The word itself is read from region 0 directly,
as `pm2_sync` does: `pm2_rd` refuses 0x2000-0x2FFF (the first silicon run's build read nothing and counted 4096). Called
by the window's attach (the engine idle, before the clears' Sync) and by its renew after a take (`DGL-PM2 window: N words
left in the output FIFO read out at the attach|the GPU lock's return (a killed program's Sync tag)`), and by the
full-screen device's open (`open_dev`, the table's open: `open_screen`, then the drop with the engine idle within
100 ms: `DGL-PM2 N words left in the output FIFO read out after the open`). And GLOS's take (radeon_gpu.c's
`take_from_claimant`, at every handover and release: `rg_engine_settle`): settle.c's Permedia 2 branch reads them out
once the engine is idle (IDLE, DRAINED or RESET; not DEAD), the count in `rg_settle_pm2_out` for GLOS's line, so the
desktop module's Syncs and the next program's are right after a kill with no GLOS change.

**The one race left.** A live claimant has no Sync outstanding at a take: GLOS ends a Permedia 2 claimant's turn at its
PRESENT_BEGIN (its drain's Sync done) or END (its fence's done) or at a GLOS or DOS call. Only the second's fallback
(gpu.c's TOOK_LATE: a claimant that hasn't reached END for a second, a long load) could find it inside a Sync's wait;
the settle's read (or a full-screen program's open meanwhile) would then take its tag, and its `pm2_sync` would wait
out its 500 ms bound and stop the device. Rare against a kill's ~38%; if it shows, the read moves to GLOS's release of
a gone claimant alone.

**Layout:** the drop and the wrappers are cold (fifo.o's and pm2_glwin.o's .text byte for byte as main's; 3dlabs.o's
the same but the device table's open pointer); settle.c isn't in libGL.
