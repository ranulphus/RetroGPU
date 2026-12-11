# The 3Dlabs Permedia 2 (Creative CT6610)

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
| **PM1** | the layer (`hal/src/pm2`, `libpm2.a`) and 2D: the FIFO and Sync, modes set by the layer itself (PM0: no linear VBE modes), ScreenBase, the RAMDAC's cursor; fills, packed copies, colour expansion, images; `PM2MODE` watched first, `PM2TWOD` at 8/16/32 bits; `PM2FLIP` and `PM2CURS` watched | the owner sees the mode and the text mode back; byte-exact against `tests/hal/sw2d.c`; flips and cursor right |
| **PM2** | 3D by register writes: `PTRI0`, `PTRI`, the localbuffer (Z16, Z15 + 1-bit stencil), the Delta unit, textures and the LUT, filters, wraps, MODULATE/DECAL/COPY, fog, every GLINT blend code, the chroma test | within DOS-GL's tolerances; the notes' open 3D questions settled here |
| **PM3** | the device (`hal/src/rg/pm2.c`) | RGDEV passes; GLOS's desktop and sessions on it |
| **PM4** | DOS-GL's back end (`gl/src/backend/pm2`) | conformance against OSMesa, approximations listed; GLQuake; GLBENCH's Canyon and Toy Town |
| **PM5** | Glide's back end (`glide/src/backend/pm2`) | Glide conformance; the GTA and Screamer Rally replays; a live game |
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

`PM2PROBE` (`tests/pm2/pm2probe.c`) reads only. It writes two kinds of index register, each put back as found:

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

## PM1: the layer, its modes and 2D (written 2026-12-11, not yet run)

PM0 settled the first question: the BIOS's VBE has no linear modes, so the layer sets its modes itself, as X.Org's
`pm2_dac.c` does. Everything here is built and host-tested; the card has not run any of it yet.

### The layer (`hal/src/pm2`, `hal/include/pm2`, `libpm2.a`)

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
   69ADF30Eh: the CPU's writes through the apertures would otherwise lose bits), FBWriteMask = FFFFFFFFh;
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

**The restore** (`pm2_restore_writes`, printed too): a Sync (unless the engine is dead); the cursor off; video memory
written back (while the masks and apertures are still the mode's); ChipConfig, SR05, GR09 as found; VideoControl, HgEnd,
then ScreenBase and the other timing registers, VClkCtl as found; clock A (as read back if it reads as a running PLL:
the enable set, 10-150 MHz; else TI's power-on 1Ch 02h 0Bh, 25.06 MHz), its lock reported; RAMDAC 1Eh, 19h, 18h, 06h,
the cursor position, the pixel mask; the palette found (6-bit); the apertures and both masks; the RAMDAC's write
address (the VGA DAC's index); everything read back and compared with what was found; then INT 10h with the BIOS's
mode | 80h (memory kept), unless `nobios`. The exit, Ctrl-Break and fault hooks of every probe run the same restore.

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
| `PM2TWOD` | `[8] [16] [32] [ops=N] [seed=N]` | STWOD's twin at 640x480: fills (block, flat), copies (packed, plain), copies from three off-screen surfaces (widths 320, 512, 320), mono, images (Color, FBSourceData), mixed; byte for byte against `sw2d.c`, ErrorFlags after each |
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
