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
| **PM1** | the layer (`hal/src/pm2`, `libpm2.a`) and 2D: the FIFO and Sync, modes by VBE, ScreenBase, the RAMDAC's cursor; fills, packed copies, colour expansion, images; `PTWOD` at 8/16/32 bits; `PFLIP` and `PCURSOR` watched | byte-exact against `tests/hal/sw2d.c`; flips and cursor right |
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
