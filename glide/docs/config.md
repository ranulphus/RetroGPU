# Configuration

MGA-Glide reads options from `MGAGLIDE.CFG` in the game's directory and then
from the `MGAGLIDE` environment variable (which wins), as `key=value` pairs
separated by spaces or new lines:

```
SET MGAGLIDE=res=1024x768 bpp=32 trilinear=1
```

Everything defaults to fidelity: with no options set, MGA-Glide aims to
draw what a Voodoo Graphics board would.

## Enhancements (off by default)

| Option | Values | Effect |
|---|---|---|
| `res` | `WxH`, e.g. `1024x768` | Render at W x H while the game keeps its own resolution. Textures use finer mip levels; LFB access is scaled |
| `bpp` | `16` (default), `32` | Render in 32-bit colour (no dithering); falls back to 16 when no 32-bit mode fits |
| `hwmip` | `0`, `1` | G200 and later: let the chip pick the mip level per pixel (it rounds where the Voodoo floors, so textures are a little softer; no 8-row bands) |
| `trilinear` | `0`, `1` | G200 and later: blend between mip levels (implies `hwmip`) |
| `warp` | `1` (default), `0` | G200, G400 and G450: the chip's WARP engine sets triangles up from vertices sent by DMA; `0` keeps the CPU's setup, with the Voodoo's exact edge rule (docs/g400-warp.md, docs/g200-warp.md) |
| `fast` | `1` (default), `0` | With `warp`: a triangle drawn whole at one level goes by the fast path, its state's work done once a state change and its vertices written straight into the DMA stream; `0` sends every triangle the general way (the same pixels) |
| `agp` | `1` (default), `0` | With `warp`, under GLOS: the DMA rings write-combining and fetched by AGP cycles, about three times PCI's bandwidth; `0` keeps PCI. Rings in an XMS block where GLOS can't make them write-combining (no PAT) are made write-through instead by GLOS 2.45 and fetched by AGP too (`ring=15`). The G200 always keeps PCI (docs/g200-warp.md). (Not yet for Glide games under DOS/4GW, whose DPMI 0A00h doesn't reach GLOS) |
| `savage_dma`, `savage_kick` | `0`, entries (`0`: the layer's, 256) | The Savage4: `1` sends commands by DMA from DOS memory instead of through the BCI window (twice the rate for small triangles, but GTA's replay ran 2% slower, `docs/savage.md` S4-7); `savage_kick` is how many entries wait before the chip is told to fetch them |
| `pm2_mclk` | `-1`: DOS-GL's default, 75 MHz on the proven Creative CT6610 | The Permedia 2's memory clock in MHz: `83` at most; `0` or `50` keeps the power-on 50.11 MHz; put back at the close (`docs/3dlabs.md`) |
| `pm2_pitch` | `-1`: `1024` without a depth buffer, else the mode's own | The Permedia 2: `1024` opens at the Voodoo's stride, so LFB locks go straight into video memory (1024 is one of TI's widths, as are 640 and 800); at 640x480 that leaves 2.2 MB of textures without a depth buffer, 1.1 MB with one. `0`: the mode's own pitch (2.8 MB or 2.2 MB of textures), every lock through the converting shadow, where a read lock reads the whole buffer out of video memory (~1,000 cycles a read on bench E: Screamer Rally's read lock each frame took it to 2.8 fps, 17.4 at `1024`) |
| `pm2_bias` | `-3,-2` | The Permedia 2: vertices moved by X,Y 64ths of a pixel (the texture taken back by as much), so coverage near an edge falls the Voodoo's way (t04, t08: bench E's sweep, `docs/3dlabs.md`) |
| `wc` | `1` | The card's frame buffer made write-combining by an MTRR where the game runs at ring 0 (DOS/4GW without a memory manager; under EMM386, GLOS or Windows only the host can): `0` never, `1` the cards checked with it (GLOS's list), `2` any card. The range goes back at exit; one already there (`WCSET.COM`'s) is kept. `MGL-WC` says what happened (`docs/write-combining.md`) |
| `lfb_read` | `0`: `64` where the overlay has the x87 quadword copy (Open Watcom), else `32` | A read lock through the shadow (the ViRGE, the Savage4, the Permedia 2 at the mode's pitch): video memory read `16`, `32` or `64` bits at a time, whole rows. Each read crosses the bus alone, so wider is cheaper: the Permedia 2's 16-, 32- and 64-bit reads cost 965, 977 and 1,597 cycles on bench E (Screamer Rally 2.8 fps at `16`, 6.0 at `64`); `16` is the old pixel-by-pixel copy |
| `dma_ring`, `dma_list`, `dma_kick` | KB (`128`), N (`2`), KB (`6`) | With `warp`, tuning: the DMA rings' size, the list's share of it (1/N; Glide writes many registers a triangle), and the vertices between kicks (docs/g400-warp.md) |
| `dma_mem` | `auto` (default), `dos`, `xms` | With `warp`: where the DMA rings live. `auto`: conventional memory, and an XMS block (HIMEMX's, GLOS's) where DOS has no room for them, as in a game that needs nearly all of its own (the alternative is no rings: the CPU feeds the WARP register by register); `dos`: conventional memory alone (the rings before 2026-12-25); `xms`: an XMS block alone, for tests. An XMS block's rings go back at the window's close. Where it helps: under GLOS, in the system VM (cached rings by PCI, `ring=5`, until GLOS's DRAW CACHE takes a program's XMS pages; not yet in a machine, whose DPMI 0800h maps only the card until GLOS's fix); on plain DOS the game's extender takes nearly all XMS memory at its start by default (DOS/4GW; DOS/32A, which asks its DPMI host such as HDPMI32 for all of it; CWSDPMI), so there is seldom a block left unless the extender is capped: DOS/32A's `/EXTMEM:KB` or its EXE's ID32 block (DOS-Ports' Car & Driver host caps it at 8 MB: `ring=5/128K mem=xms`, the WARP's share of Glide's time down 58% in Loop A). `MGL-WINCLOSE` says where they were: `ring=` 1-3 in conventional memory, 5-7 (4 more) in XMS, 14-15 write-through in XMS (GLOS 2.45 on a CPU without the PAT, bench A's Pentium II: 15 by AGP, `wc=2/0`), `mem=dos`, `xms` or `none`, and `xms=` the XMS path's last refusal (0 none; `48021`: the mapping refused, as in a GLOS machine until its fix) (docs/g400-warp.md, "The rings in extended memory") |
| `bilinear` | `0`, `1` | Filter every texture bilinearly |
| `z32` | `-1` auto (default), `0`, `1` | 32-bit depth buffer. Auto uses it when VRAM allows (it makes W-buffering more precise than the Voodoo's) |
| `zoom` | `0` (default), `1` | Show 320x240, 400x300, 512x384 and 640x512 (the latter through `res=640x512`) in the BIOS mode twice the size with the chip's line and pixel doubling: the same monitor signal, no scaling cost. Off until the bench confirms it on each card |
| `scale_filter` | `nearest` (default), `bilinear` | How sizes the BIOS lacks are scaled into a BIOS mode (see Resolutions) |

## Resolutions

The Matrox BIOSes offer 16-bit 640x480, 800x600, 1024x768 and 1280x1024 (the
G100's also 1600x1200). A Glide resolution the BIOS has is shown as it is.
Any other is drawn at its own size into render buffers and scaled by the
drawing engine into a BIOS mode at every swap (`scale=1`, the default):

| Glide resolution | Shown in | How |
|---|---|---|
| 320x240, 400x300, 512x384 | 640x480, 800x600, 1024x768 | exactly 2x (with `zoom=1`: the chip's doubling instead) |
| 320x200, 640x200, 640x350, 640x400, 400x256, 512x256 | 640x480 | stretched to fill 4:3, as a CRT showed them |
| 960x720, 856x480 | 1024x768 | scaled evenly and centred (856x480 with black bars) |
| 640x480, 800x600, 1024x768, 1280x1024 | the same | native |
| 1600x1200 | 1600x1200 where the BIOS offers it (G100) | native; otherwise the window does not open |

`res=640x512` (with the game at 640x480, or any size) renders at 640x512,
shown 2x in 1280x1024. Scaled modes keep 32-bit colour off (the engine
scales 16-bit pictures), use two display buffers besides the render buffers
(1280x1024 needs about 7 MB of VRAM with 640x512 rendering), and include the
scaling in every frame's time. `scale=0` restores the old behaviour (the
smallest larger mode, drawn 1:1 in its top-left corner); `scale=force` takes
the scaled path even for native sizes (a test switch). `MGL-WINOPEN` reports
the display mode and how the picture is shown (`display=`, `fit=`).

## What the game is told

| Option | Default | Effect |
|---|---|---|
| `version` | `2.43` | Version string from `grGlideGetVersion` |
| `fb_mb`, `tmu_mb`, `tmus` | `2`, `2`, `1` | Reported frame-buffer and texture memory, TMU count |
| `voodoo2` | `0` | Report a Voodoo 2 (also enables iterated-Z fog) |

## Behaviour on the S3 ViRGE/DX

The ViRGE/DX's 3D engine draws 16 bits only as RGB555 and has fewer modes than the Voodoo; the back end
(`glide/docs/backend.md`) approximates the rest, each kind said once in the log (`virge: ...`):

| Glide | On the ViRGE/DX |
|---|---|
| The screen | 15-bit (565 writes lose green's sixth bit); every LFB lock through the converting shadow |
| Blends other than SRC_ALPHA, ONE_MINUS_SRC_ALPHA and ONE, ZERO | a 50% blend; `g100_additive=1` skips them |
| The alpha test | the texel's: a keyed texture variant; the vertex's: the triangle kept or dropped whole |
| Colour combines with an add and a factor, a subtraction, a lerp by the texel's alpha, the specular forms | the nearest of DECAL, MODULATE and REFLECTION (conformance t13's listed cells) |
| The texel's alpha times the vertex's | one of the two |
| Fog together with the vertex's alpha blend | the blend without fog |
| Mipmapping | the Voodoo's level for each piece of a triangle, one filter a piece |
| Gamma | not applied (the DAC in 15-bit) |

## Behaviour on the G100

| Option | Default | Effect |
|---|---|---|
| `g100_additive` | `0` | Additive blending, which the G100 cannot do: `0` draws it as 50% stipple, `1` skips it |
| `gamma` | `1` | `0` keeps a linear display ramp whatever the game asks |
| `strict` | `0` | `1` skips every approximated draw state (to find them; see `docs/combine-coverage.md`) |
| `hooks` | `1` | Fault and exit hooks that put the display back in text mode |

## A game drawing through the VGA beside Glide (Matrox)

| Option | Default | Effect |
|---|---|---|
| `vga_keep` | `0` | `1`: the first 256 KB of video memory, the VGA's, kept out of Glide's way. Matrox cards only: another back end ignores it and says so once in the log |

For a port whose game still writes through the VGA window at A0000 while Glide has the card: DOS-Ports' Car &
Driver, a real-mode game drawing Mode X pages and keeping data such as its font off the screen in VGA memory, whose
host shows each page with `grLfbWriteRegion`. With `vga_keep=0` Glide's layout starts at 0, where the VGA's memory
is: the game's writes show as noise in the top rows of a buffer, and Glide's clears and swaps wipe what the game
keeps there.

- Everything starts 256 KB further on: the display buffers (and the display start with them: 128 lines into the
  usual 16-bit 1024-pixel pitch, 64 at 32 bits), the render buffers of the scaled sizes, the depth buffer and the
  texture heap, which is 256 KB smaller. Offsets keep their 4 KB steps, so every alignment the chips need holds
  (the CRTC's start address counts 8 bytes on every family from the G100). Where a 32-bit depth buffer would leave
  less than 2 MB of textures after the 256 KB, the depth buffer is 16-bit, as it would be on a smaller card (8 MB
  cards: 1024x768 and 512x384 with two buffers, 800x600 and 640x400 with three).
- `grSstWinOpen` asks the BIOS not to clear video memory (VBE 4F02h bit 15) and puts back the two words its
  memory-size probe writes there. Whether what the game drew before the window opened stays is the BIOS's: in
  86Box the G100's BIOS keeps it, the G200's, G400's and G450's clear the first 256 KB at every mode set whatever
  bit 15 says (and a Matrox BIOS ignores bit 15 while the BIOS data area's 0040:0088 bit 7 is set). So the window
  is best opened before the game draws.
- Where the game's writes land is the card's. In 86Box all four Matrox models keep decoding A0000 in Glide's
  mode, but as one linear 64 KB window at CRTCEXT4's page (0: video memory 0-64 KB), not as planes: the map mask
  only lets through the byte whose plane is the address's low two bits, and reads ignore the read map, so Mode X's
  four planes don't arrive as four planes (VGAKEEP's `HX-STAT a0000`). Real cards are not measured yet.
- `grSstWinOpen` sets that page (CRTCEXT4) to 0 after the mode set, whatever the BIOS or another program left, so
  the window lands in the 256 KB kept; `MGL-VGAKEEP` reads it back (`page=0`). Nothing Glide does after writes it:
  in 86Box a page set with the window open stays through clears, LFB writes and swaps (4F07h), scaled sizes too, and
  the four BIOSes' 4F02h already leave it 0. Something outside Glide can still move it (the BIOS's own text output
  through the window, a 4F05h); the next `grSstWinOpen` sets it again.
- With either `vga_keep`, `grSstWinOpen` puts the VGA's index registers (the sequencer's 3C4h, the graphics
  controller's 3CEh, the CRTC's 3D4h) back as the game left them once its mode set is done, as a Voodoo never
  touches the VGA: a game that set an index once and writes only the data port after (Mode X's map mask: 3C4h = 2,
  then 3C5h at each plane's write) writes the register it means. The G400's 4F02h leaves the sequencer's index at 1,
  the clocking mode, and Car & Driver's next 3C5h write (0Fh, all four planes) set its dot clock divide (bit 3):
  every line twice as long, the refresh 59.7 Hz -> 29.8, grBufferSwap(1) at half the refresh, on bench A's G400 and
  86Box's alike. The swaps' 4F07h moves only the CRTC's index. `REFRESH.EXE` (glide/tests/vsync; `make refresh` runs
  its `--quick` steps on the four emulated cards) plays that order and checks the index, the retraces and the swaps.
- A size that no longer fits is refused: `grSstWinOpen` fails, the log saying how far the buffers reach and that
  the size fits with `vga_keep=0`. With two buffers and a depth buffer that is only 640x350 on a 4 MB card; with three, also 320x240,
  400x256, 512x256 and 640x480 there. On 8 MB everything that fits at `vga_keep=0` fits.
- `MGL-VGAKEEP` says where the display, the buffers and the heap are. `VGAKEEP.EXE` (glide/tests/vgakeep; `make
  vgakeep` runs it in Loop A on the four emulated cards) checks the first 256 KB survive the window, clears, draws,
  LFB writes and swaps, and that the monitor shows the buffers.

## Diagnostics

| Option | Effect |
|---|---|
| `log` | Log level 0 (errors) to 4 (trace); lines go to COM1 |
| `stats=N` | `MGL-STAT` line every N frames (`fast`, `fastbands`: triangles by the fast path, and of them those drawn in bands of levels; `vfallback`, `splits`: totals of Voodoo edges too flat for the chip's AR fields, drawn with the centre rule, and of triangles over 8191 pixels, drawn as four; `docs/loop-c-results.md`); with the profiling runtime (`make runtime-prof`, `build/ow-prof/GLIDE2X.OVL`) also `MGL-PROF`, the cycles of each stage (`docs/setup-perf.md`) |
| `census=1` | Log each distinct draw state once (`MGL-CENSUS`) |
| `exit_after=N` | End the run after N frames (the harness uses it) |
| `snap=a,b,...` | Mark frames for the harness to capture (`MGL-SNAP`) |
| `trace=1`, `trace_path`, `trace_from`, `trace_to` | Record a call trace (`docs/trace.md`) |
| `retail=PATH` | GLTRACE.OVL only: the retail runtime to forward to |
| `clock=auto` | The clock the runtime's waits and their limits read (`hal/port/ow_dos4g.c`): `auto` (default) the CPU's time-stamp counter where it has one, its rate measured at `grGlideInit` (110-170 ms; 0.9 s in a GLOS machine), else the PC's timer read with the BIOS tick (0.84 us steps, never reprogrammed); `pit` the timer alone; `tsc` the counter without its watch; `ticks` the counter measured by the BIOS tick alone; `bios` the BIOS tick alone (54.9 ms steps: the clock before 2026-12-16). `MGL-CLOCK` says which, and again if it changes mid-run |
