# The S3 Savage4

The Tualatin bench (bench E) has had an S3 Savage4 since 2026-12-04, in place of the Quadro2 MXR. The plan is S4-0 to
S4-8 (the owner's approval, 2026-12-05): a register layer of its own (`hal/src/savage`), a device on `rg_device`,
and DOS-GL and Glide back ends modelled on the TNT2's. The research notes, MIT sources only (xf86-video-savage
2.3.9, Mesa 7.11.2's savage DRI driver, Linux 6.2's savage DRM), are in `~/bench-archive/savage4-src/`
(`notes/savage4.md`, a source line for each fact).

## S4-0: SPROBE (bench E, 2026-12-05)

`SPROBE` reads only. Its one exception is the S3 unlock keys (CR38 = 0x48, CR39 = 0xA0, SR08 = 0x06), written and
put back. It leaves the register window as the BIOS set it.

- **The card:** 5333:8A22 rev 04 (Savage4) at 1:0, on the AGP bridge, IRQ 10. The subsystem is 5333:8A22, S3's own
  board. Command 0007: I/O, memory and bus mastering on.
  - **BARs:** BAR0 ed000000 (the registers, not prefetchable), BAR1 e0000008 (the frame buffer, prefetchable). No
    ROM BAR.
  - **AGP:** 2.0 offered (status 1f000207) and off (command 0).
- **Memory:** 32 MB SDRAM. CR36 = BF reads index 5 of the Savage4's table; CR68 = 7F (bit 7 clear: SDRAM); VBE also
  says 32768 KB.
- **The unlock:** CR38 and CR39 read 5B and BD as found, and SR08 00. CR38 is a write-only key: it doesn't read back.
  The unlock shows in CR2D/CR2E, which read the PCI ID (8A 22), and in CR2F, the revision (04).
- **At rest, in text mode:**
  - CR40 = 00: the register window off, as X's PreInit finds it (X turns on bit 0).
  - CR53 = 00, CR58 = 00 (no linear window), CR66 = 88, CR67 = 00, CR69 = 00, CR31 = 05, CR50 = 00.
  - Pitch CR13 = 28, CR51 = 00.
  - SR08 = 06 while unlocked, SR15 = 03, SR18 = 40, SR1B = 02. MISC = 67 (colour, 3Dx ports).
- **BIOS and VBE:** a 40 KB BIOS. VBE 2.0: OEM "S3 Incorporated. Savage4", 32 MB, 44 modes.
  - The modes: 320x200 to 1920x1440 at 8, 16 and 32 bits, all with the linear frame buffer at e0000000 (pitch =
    width x bytes).
  - That includes 320x240, 400x300, 512x384, 640x400, 640x480, 720x480/576, 800x600, 1024x768, 1152x864, 1280x1024
    and 1600x1200, plus text modes 132x25 and 132x43 and the 4-bit 800x600.

## S4-1: the command interface (bench E, 2026-12-05)

- **The layer** (`hal/src/savage/chip.c`, `bci.c`, `cursor.c`; `libsavage.a`):
  - the S3 keys and CR40 are kept and put back;
  - the register window is switched on (CR40 bit 0);
  - after the BIOS's mode set come X's settings (`SavageModeInit`'s VBE path);
  - the display start works by the CRTC (CR0D/0C/69) or the primary stream (CR69 bit 7, 81C0/81C4, the stride);
  - X's engine reset.
- **The BCI** (X's `SavageInitialize2DEngine` for the Savage4):
  - the COB is 128 KB at the top of VRAM (01FE0000 on 32 MB; COB_CNTL 40003FC0).
  - **Shadow status in VRAM:** the chip writes its queue count and event tag into the last 32 bytes of the 4 KB
    under the COB (01FDFFE0), X's place without DRI. The layer never polls the status register, since X's man page
    warns that can lock the bus. The chip writes nothing into the PC's memory.
  - Room is checked against X's high threshold (a command is at most 2560 entries), and idleness by an event tag
    after a wait for both engines. Every wait is bounded; a queue that never drains is left alone (`savage_dead`).
  - Without the COB, it writes 16 entries at a time after an idle queue, so nothing relies on PCI retries.
- **SBCI** (640x480x16):
  - the mode and colour bars;
  - the BCI on: BCI_CNTL 0000000E, the first event back (shadow word 0 5C000000 = queue empty, word 1 the tag);
  - 1,000 event round trips in 7.5 ms (7.5 µs each);
  - 100 floods of 2,000 NOPs, each with an event, in 13.8 ms.
- **The soak** (SBCI secs=600): 6,220,802 rounds of NOP floods (1-2500 entries) and event tags in 600 s. No stall and
  no bus lock: S4-1's exit for the BCI.
- **Without the COB** (X's DisableCOB; STWOD `nocob`), the first event never came back within 50 ms: the shadow
  status may not be written without the COB on this card, or 16-entry writes after an idle queue meet something
  else. The COB is X's default and is needed for 3D anyway, so the layer runs with it. The no-COB path is unproven.

## S4-2: 2D through the BCI (bench E, 2026-12-05)

- **engine2d.c**, with the ViRGE layer's calls' meaning:
  - fills: SRC_SOLID with the colour sent, ROP 0xCC (the DRM's clears' form);
  - copies: both descriptors loaded by SET_REGISTER, the direction chosen for overlaps (EXA's SavageCopy);
  - colour expansion (XAA's form: one row a rectangle, the left-right clip, MSB leftmost as given) and images (EXA's
    upload): in bands of rows under the BCI's largest command, each band its own command;
  - the clip applied exactly before anything is sent.
- **STWOD** (VTWOD's twin against `tests/hal/sw2d.c`): every case byte-exact at 8, 16 and 32 bits (fill, copy,
  copy-from, mono, image, mixed) on the first run. 32-bit fills keep all four bytes, despite EXA's "HW seems to
  ignore alpha".
- **The device** (`hal/src/rg/savage.c`, `rg_savage_device`, after the ViRGE's in the device table):
  - modes are the BIOS's, 16 and 32 bits; the BCI starts after each mode set;
  - the heap ends below the layer's cursor, shadow-status and COB area;
  - front, back and depth are linear for now, the swap by the CRTC's start (S4-3 makes back and depth tiled, the swap
    a BCI blit);
  - the probe leaves the chip as found (DOS-GL falls back to VBE software rendering while the Savage4 has no GL back
    end).
- **RGDEV** (`dev=savage bpp=16`): 8 of 8. Chosen, 27 modes, open with a double buffer and Z16 (heap 1843200 to
  33419264), clears, 200 operations the same as the model, the swap, the cursor, close.

## S4-3: tiled surfaces (bench E, 2026-12-05)

- **STILE:** a linear pattern blitted by the BCI into a tiled surface (destination descriptor tile code 2 at 16 bits,
  3 at 32), the tiled memory read raw, then blitted back.
- **The layout, measured:** 2 KB tiles of 64 x 16 pixels at 16 bits and 32 x 16 at 32, row-major across the
  surface's width in tiles, as X's `savage_driver.h` gives.
- **But inside each tile, subtiles of 4 x 8 pixels,** row-major (16 x 2 subtiles at 16 bits, 8 x 2 at 32), each
  subtile row-major. This is the layout Mesa's `savagetex.c` uses for textures. Pixel (0, 1) is 4 pixels into the
  tile, not a row of 128 bytes.
  - byte = tile x 2048 + ((y % 16) / 8 x (tile width / 4) + (x % tile width) / 4) x 32 x bytes a pixel
    + (y % 8) x 4 x bytes a pixel + (x % 4) x bytes a pixel.
- **The round trip:** tiled and back to linear, byte-exact at both depths. So a frame can be shown by a BCI blit from
  a tiled back buffer to the VBE screen, and read back the same way.

## S4-3: the first triangles (bench E, 2026-12-05)

- **STRI0** (DTRI0's scenes and reference): three overlapping Gouraud triangles at depths 0.5, 0.25 and 0.75 (LESS,
  written), into a tiled 565 back buffer (DestCtrl: 10 tiles wide, Mesa's bit 7) with a tiled 16-bit depth buffer
  (ZBufOffset).
  - The state is Mesa 7.11.2's Savage4 start state (`savageDDInitState_s4`) as raw words for registers 0x1E-0x39,
    after a WAIT_3D: the units off (TexCtrl 0x0020F040, NoTexMap / NoTexMap1), Z Less with Mesa's wToZEn, the
    watermarks (0x1818, 0x4F000000), dPerfAccelEn, the scissor to 639,479, culling off.
  - DRAW_PRIM with the DRM's skip flags (the specular and both units' coordinates skipped, 0xF8): x, y, z, 1/w and
    the colour a vertex. The DRM's flags are the Savage4's: bit 0 Z, 1 W, 2 colour, 3 specular, 4-7 the two U/V
    pairs. Mesa's own `Reg_DrawPrimitive` struct (no Z bit) is the Savage3D's.
  - Then the BCI blit to the linear screen and read back.
- **Results, first run:**
  - the engine went idle;
  - coverage: 20 pixels differing with centres at **whole pixels**, 570 at halves. The Savage4 samples at integer
    pixel centres (Direct3D's rule), as Mesa's −0.5 x offset implies;
  - colours: 999 in 1,000 within 8 levels, mean 2.40;
  - depth: 10 pixels with another triangle's colour, all at shared edges.

## S4-3: the first texture (bench E, 2026-12-05)

- **STEX** (DTRI3's tex scene): a 64 x 64 texture with every texel different, written in the chip's tiled layout by
  `hal/src/savage/tex.c` (Mesa's savagetex.c, the Savage4's tile table), on a 256 x 256 quad (u, v 0 to 1) at
  (100, 100), nearest, Decal, through the 3D layer (`tri.c`: Mesa's start state, the unit in TexDescr/TexCtrl/TexAddr,
  DRAW_PRIM with x, y, z, 1/w, the colour and unit 0's u, v).
- **16 bits (RGB565 texture):** all 65,536 pixels exactly their texel, nothing outside the quad, on the first run. So
  the tiled upload, the unit's words and the whole-pixel centres are confirmed together.
- **32 bits (ARGB8888 texture):** every pixel the right texel, but within 3 levels a channel, never more
  (histogram of the largest channel error 0/1/2/3: 2080, 23392, 24704, 15360). The same over a texel's four pixels,
  so not dithering. The 32-bit texture path seems to keep 6 bits a channel inside. Within DOS-GL's tolerances;
  STEX's 32-bit check is that bound.

## S4-3: mipmap levels (bench E, 2026-12-05)

- **SMIP** (DMIP's twin): a 128 x 128 texture whose eight levels are each one colour, uploaded level by level in the
  tiled layout (the last three, 4 x 4, 2 x 2 and 1 x 1, in their shared area), point-sampled with mipmaps (TexCtrl
  filterMode 0, mipmapEnable, dMax 7) on 22-pixel quads of constant footprint. Sweeps of the scale k: isotropic (to
  256, every level), turned 45 and 30 degrees, and k along one axis only.
- **The packed small levels are right:** all eight levels taken in order, each exactly its colour, at 16 bits (565)
  and 32 bits (8888). So `tex.c`'s tiny-level offsets (Mesa's) hold for both formats.
- **The footprint is the area,** not the longer axis: the turned sweeps step where the isotropic one does, and k
  along one axis takes the level the isotropic sweep takes at √k. λ = ½ log2 |det J| (texels a pixel).
- **dBias is 1/32 of a level of λ,** positive blurrier: +32 halves every threshold's k, −32 doubles it. useDFraction
  (TexCtrl bit 20, which Mesa never sets) changes nothing.
- **The level is floor(1.25 (λ + dBias/32)):** level n is taken from λ = 0.8 n, not where GL rounds λ (n − 0.5). All
  four runs (dBias 0, 10, ±32) fit this to within the sweep's eighth-octave steps: thresholds at k = 2^0.8n
  (1.74, 3.03, 5.28, 9.19, 16.0, 27.9, 48.5).
  - Mesa's +10 (its SAVAGE4_LOD_OFFSET, "~0.3 to get somewhere close to software") puts the first step at GL's
    λ = 0.5. Past that the Savage4 goes to the smaller levels sooner than GL: level 7 from λ 5.3, GL's from 6.5.
- **Per pixel:** down a quad in perspective (1/w from 1/8 to 1) the level steps 4, 3, 2, 1, 0 in one triangle; it
  matches the area rule computed from that triangle's own mapping at each sampled row.
- **No trilinear on one unit:** filterMode 3 (TFM_Trilin, as Mesa sets for LINEAR_MIPMAP_LINEAR), with or without
  useDFraction, draws as nearest-level. A texture whose levels encode their number (green 32 n, red in odd levels)
  shows pure levels over each quad's whole interior, at the same thresholds as point sampling: no blend, no dither.
  Bilinear modes (1, 2) likewise. Whether the second unit (TexDescr's texBLoopEn) gives a blend is S4-4's question.

## S4-3: texture formats, wraps and the bilinear filter (bench E, 2026-12-05)

- **SFMT:** a 32 x 32 texture with every texel random, in each format Mesa uses on the Savage4, drawn twice size
  with TBC_Copy, against the texels decoded (channels widened by repeating their bits); a 4 x 4 texture over four
  periods in each wrap mode; the same texture magnified 16 times through the bilinear filter.
- **Formats:** RGB565, ARGB1555, ARGB4444, ARGB8888, L8, I8, A8 and A4L4 all right, within 8 levels at 16 bits (the
  565 screen's steps) and 3 at 32 (565 exact at 16 bits). Under Copy, A8's colour is white. At 32 bits the texel's
  alpha is written to the colour buffer.
- **DXT decodes S3's way, not D3D's:** a block with c0 ≤ c1 is three-colour in DXT3 and DXT5 as well as DXT1, and its
  code 3 is the half colour, the same as code 2 (in DXT1 with alpha 0, where GL and D3D give transparent black).
  - With that rule as SFMT's reference every texel is right in all three (within 4 levels at 32 bits for the
    interpolated colours; DXT5's alpha within about 5 of the spec's eighths).
  - **For DXT3/5, an exact fix at upload:** a block with c0 < c1 gets c0 and c1 swapped and its colour indices XORed
    with 1, which makes it four-colour with the same four colours (c0 = c1 blocks are one colour either way).
  - **DXT1:** RGBA textures differ only in a transparent texel's colour, which only blending with source factor ONE
    shows. RGB DXT1 (opaque black for code 3) can't be put right in the block; S4-5 decodes those blocks that use
    code 3 in three-colour mode.
- **Wraps:** wrap, clamp (to the edge texel) and mirror (TAM 0, 1, 2), on each axis independently: every pixel
  exact.
- **Bilinear (filterMode 1):** GL's model with texel centres at +0.5 fits (mean 1.5 levels, worst 3 at 32 bits); the
  model with centres at 0 is far off (mean 42). With the whole-pixel sample points (S4-3's triangles) this is
  Direct3D's convention exactly: the back ends shift vertices by half a pixel. Mesa shifts x by −0.5 and y by −0.375
  (savagecontext.h's SUBPIXEL_X/Y); which y suits GL's edge rule is for S4-5's conformance to settle.

## S4-3: depth, W buffer, stencil, culling and the edge rule (bench E, 2026-12-05)

- **SDEPTH** (DTRI32's twin): a tiled colour buffer with a tiled Z16 (16 bits) or Z24 + 8-bit stencil (32 bits; the
  stencil in bits 31-24), the depth buffer read raw by the CPU, the colour through the blit.
- **The depth buffer's tiles are the colour buffer's** (STILE's layout, 64 x 16 at 16 bits, 32 x 16 at 32).
- **Z:** stored as z (2^n − 1) exactly (z = k/8 reads back as k·0x2000 or k·0x200000), whatever 1/w is, while
  ZBufCtrl's wToZEn (bit 31) is set, as Mesa always has it.
- **A W buffer with wToZEn off:** the chip then stores w = 1/(1/w), linear, clamped to 1: 1/w = 1, 2, 4 ... 256
  stores FFFF, 8000, 4000 ... 0100 (and the same in 24 bits), z ignored. Glide's W buffering can use it directly,
  with 1/w scaled by a constant so that w stays at or below 1 (a constant scale changes neither the perspective nor
  the order).
- **The eight compare functions** (Mesa's CF_ order: never, less, equal, lequal, greater, notequal, gequal, always)
  are GL's, the incoming value against the stored one, for depth and for stencil. Mesa reverses its depth range
  (near 1, far 0) and the functions with it for float Z's sake; the integer formats need neither.
- **Float Z** (floatZEn, zExpOffset 16 for Z16 or 32 for Z24): Z16 exactly Mesa's encoding (4-bit exponent, 12-bit
  mantissa); Z24 Mesa's (5 and 19 bits) with the mantissa's low 3 bits left 0.
- **Stencil:** the eight ops in Mesa's STENCIL_ order (keep, zero, replace, incr clamped, decr clamped, invert, incr
  wrapping, decr wrapping) and the eight functions with the reference in ZBufCtrl bits 23-16, all as GL's.
- **Culling:** DrawCtrl1's cullMode 1 draws both, 2 culls triangles clockwise on the screen (y down), 3
  anticlockwise ones.
- **The edge rule:** 48 triangles with integer vertices (a fan and a grid, edges through pixel centres), stencil
  incremented by each: no pixel drawn twice, none missed, and the outline exactly Direct3D's top-left rule at
  whole-pixel centres (the other three tie rules miss 246 to 540 pixels).

## S4-4: the texture combiner (SCOMB, bench E, 2026-12-05)

- **SCOMB** draws a small quad for each of 488 combiner words, unit 0 alone and unit 1 after unit 0, with distinct
  inputs: the diffuse colour D (A0 28 48 88), the specular S (FF 10 20 30, its top byte the fog factor), the texels
  T0 (60 C8 18 50) and T1 (D0 30 68 98), the constant K in TexBlendColor (38 58 B8 28). 32 bits, no blending; the
  results logged and read by hand against the inputs.
- **TexCtrl's texXprEn (bit 21) must be set for the texel's alpha:** without it the texel's alpha reads as FF (Mesa
  sets it always: "needed to get alphatest and alpha blending working"). Its colour key then applies too (S4-4's
  next probe).
- **One stage (TexBlendCtrl, with TexCtrl's argument bits), measured:**

| Field | Values |
|---|---|
| arg1Sel (bits 1:0; alpha 17:16) | 0 this unit's texel, 1 diffuse, 2 K, 3 the stage before (0 on unit 0) |
| arg2Sel (4:2; alpha 20:18) | 0 the stage before (0 on unit 0), 1 diffuse, 2 K, 3 specular (alpha: the fog byte), 4 this unit's texel; 5-7 undetermined (not needed) |
| TexCtrl clrArg1/2CopyAlpha (24, 25) | the argument's colour replaced by its alpha |
| TexCtrl clrArg1Invert (26), alphaArg1/2Invert (30, 31); TBC invArg2 (6) | 1 − the argument (TexCtrl's clrArg2Invert, bit 27, showed no effect) |
| TexCtrl clrBlendAlphaSel (23:22), alphaBlendAlphaSel (29:28) | the alpha α: 0 the texel's, 1 diffuse's, 2 K's, 3 the stage before's; TBC invAlpha (5): 1 − α, in the product and in the lerp (sweep 6) |
| mod2Sel (10:9; alpha 23:22) | the product M = arg1 × 0: arg2, 1: α, 2: 1 (3: not used: a stale factor on unit 0) |
| doBlend (13; alpha 25) | M = arg1 × α, and the added arg2 is weighted 1 − α: a lerp arg1·α + arg2·(1 − α) |
| mod1Sel (8; alpha 21) | 1: M = 0 (with addSel 1, arg2 alone) |
| addSel (12:11; alpha add0Sel 24) | 0 nothing, 1 + arg2, 2 and 3 + the texel's alpha as a colour (alpha: + arg2's alpha) |
| do2sCompl (14; alpha 26) | M − the added term (Direct3D's SUBTRACT: arg1 − arg2), each channel clamped at 0 |
| addBiasEn (15) | − 0.5 (colour only): ADDSIGNED |
| LeftShiftVal (31:30) | × 1, 2, 4 (3: × 1) |
| colorDoDiffMul (29) | the colour result × the diffuse colour again |
| premodSel (7), the stage clamps (27, 28) | no effect seen |

- So Direct3D's SELECTARG1/2, MODULATE (2X, 4X), ADD, ADDSIGNED, SUBTRACT and BLEND{DIFFUSE,TEXTURE,FACTOR,CURRENT}ALPHA
  are each one stage, on colour and alpha separately. GL's DECAL is Mesa's DecalAlpha (texel lerped over the
  diffuse by the texel's alpha). GL's BLEND, a lerp by a colour, needs two stages (Mesa's Blend0/Blend1).
- Results are within about 4 levels of the exact arithmetic (the 32-bit path's precision, as in STEX).
- **No trilinear found:** TFM_Trilin draws the nearer level only, on one unit (SMIP) and with the same texture in
  both units under texBLoopEn, unit 1 passing unit 0's result on or taking its own texel (SMIP tri=2, 3: Mesa's
  two-unit set-up). Every quad's interior is one level. GL's *_MIPMAP_LINEAR draw the nearer level.

## S4-4: blending, alpha test, specular, fog and the colour key (SBLEND, bench E, 2026-12-05)

- **SBLEND:** a tiled 32-bit back buffer filled with Cd (A0 30 90 E0), quads of Cs (60 C8 50 30) over it, each against
  GL's arithmetic.
- **Blending:** all 64 pairs of DrawLocalCtrl's source (6:4) and destination (2:0) factors in Mesa's orders (source:
  Zero, One, DstColour, 1−DstColour, SrcAlpha, 1−SrcAlpha, DstAlpha, 1−DstAlpha; destination: the same with SrcColour)
  are GL's, colour and alpha, within 2 levels. The two high bits (9 and 8) change nothing: modes 8-15 are modes 0-7,
  so there is no SRC_ALPHA_SATURATE. dstMinusSrc (bit 3) gives Cd − Cs whatever the factors (four pairs tried):
  GL's REVERSE_SUBTRACT with ONE, ONE only.
- **Alpha test** (DrawCtrl1 bit 31, its function in 30:28, the reference in DrawCtrl0 31:24): the eight functions are
  GL's (7F, 80, 81 against 80).
- **Specular** (DrawLocalCtrl's specShadeEn, bit 29): the specular colour added to the colour, alpha untouched.
- **Fog** (FogCtrl: fogEn 28, the colour in 23:0):
  - fogMode 1 (Mesa's): the specular's top byte f per vertex, the result C·f + fog·(1 − f), GL's convention (f = FF
    no fog).
  - fogMode 0, the table (registers 0x28-0x2F, 32 bytes, entry 0 nearest): per pixel, indexed by 32 z, or by 32 w
    when wToZEn is off (the W buffer's w), byte FF no fog. So GL's fog per pixel by eye distance is possible with
    the W buffer. FogCtrl's expShift (26:24) and fogEndShift (31:30) move the index (z 0.5 reads entry 0 with any
    shift set); not measured further.
- **No colour key:** texXprEn with TexXprClr equal to a texel (RGB565, both halves, byte-swapped, unit 0's half only,
  with binaryFinalAlpha) draws the texel unchanged and opaque. Glide's chroma key takes the TNT2's way: keyed texture
  variants with alpha 0 and the alpha test.

## S4-5: DOS-GL's back end (bench E, 2026-12-05)

- **The device** (`hal/src/rg/savage.c`, `rg/savage_dev.h`): two linear screens (the BIOS's mode), a tiled back
  buffer and a tiled depth buffer (Z16 with 16-bit colour, Z24 with an 8-bit stencil with 32, Mesa's pairs), then the
  heap. A swap blits the back into the hidden screen through the BCI and shows it by the display start. The back is
  RG_SURF_BACK for 2D (the descriptors' tile code set for it); reads untile it on the CPU. RGDEV 8 of 8 at 16 bits;
  STWOD unchanged.
- **The back end** (`gl/src/backend/savage/backend.c`) has the TNT2 back end's shape: the shared clipper with a guard
  band, window-space vertices (half a pixel up and left: whole-pixel centres), culling and polygon offset on the CPU,
  polygons whole as fans. On top of S4-3 and S4-4's measurements:
  - **Textures:** tiled by `tex.c` in RGB565, ARGB1555, ARGB4444 or ARGB8888. An unsized RGBA texture (`GL_RGBA`,
    4) on a 16-bit screen is stored in 16 bits by its texels' alpha, as the Matrox back end stores them: RGB565 opaque,
    ARGB1555 cut-out, ARGB4444 otherwise (2026-12-08; a sized `GL_RGBA8` keeps ARGB8888). The Savage4 is held back by
    its memory's bandwidth: Duke3D's Polymost demo 1 went from 87.0 to 96.6 fps with it. TexAddr is sent again after
    every upload, so a texture made where a freed one was doesn't draw the old texels from the cache. dBias is +10 (the
    first level step at GL's lambda 0.5) plus GL's LOD bias. One filter for both directions: GL's magnification
    filter's.
  - **Combiner:** GL's environments and GL_ARB_texture_env_combine (REPLACE, MODULATE, ADD, ADD_SIGNED, SUBTRACT,
    INTERPOLATE by an alpha) on the stage table. GL_BLEND on one unit uses Mesa's two stages, the second multiplying by
    unit 0's texel (mod2Sel 3, Mesa's Blend1; conformance t21 confirms it there, with unit 0's texture in unit 1 as
    well; on unit 0 alone mod2Sel 3's multiplier varied, SCOMB sweep 7, so nothing else uses it). On unit 1, or with two textures, it's one stage, Cp (1 − Ct), exact for a black
    environment colour (GLQuake's lightmaps).
  - **The scales are on the final result** (SCOMB sweep 5): TexBlendCtrl0's LeftShiftVal scales the final colour and
    TexBlendCtrl1's the final alpha, whichever stage they belong to. Unit 1's ×2 on unit 0's ×1 (Xash3D's overbright
    lightmaps) is therefore exact.
  - **Fog** per vertex in the specular's top byte, triangles split where the factor changes by more than a tenth
    (the TNT2's).
  - **Clears** by 2D fills on the tiled buffers, depth and stencil by plane (the 2D write mask, register 0xD7).
  - **Stencil with the alpha test:** DrawLocalCtrl bit 25 (Mesa's wrZafterAlphaTst) makes fragments the alpha test
    rejects write no depth, but with it the stencil isn't written at all, even by passing fragments. Without it,
    rejected fragments run the stencil's operations and write depth. (SDEPTH's sfail cases: fail, depth-fail and
    depth-pass operations with the bit on and off, passing and rejected fragments.) The back end sets it with the
    alpha test unless the stencil is written, and says so once when it isn't set.
- **Conformance on bench E:**
  - **16 bits:** 49 of 49. The first run failed t21 (unit 1's GL_BLEND), t25 (unit 1's scales) and t36; the first two
    were fixed as above. t36 is the hardware: the level rule (λ 2 biased +1 draws level 4, GL's 3) and no trilinear.
    Its two regions are ignored for the Savage4 in the manifest.
  - **32 bits** (`SET CT_BPP=32`): 49 of 49, then t33 and t45 (stencil) added to the Savage4's tests. t33 passes. t45
    passes with two regions ignored, each recorded in the manifest: per-channel colour masks (the chip writes all
    channels or none: Mesa falls back to software), and the alpha test before the stencil's operations (above).

## DOS-GL's texture environments by the texture's family (2026-12-16; unproven on the card)

As on the TNT2: GL_ADD of an alpha texture drew Cf + 1 (its copy's white; GL: Cf) and of an intensity texture the
product for the alpha (GL: Af + It); GL_BLEND of an alpha texture drew the constant (GL: Cf, by one stage now, any
colour) and of an intensity texture the product for the alpha (GL: Af (1 - It) + Ac It: now the alpha's lerp by the
texel's alpha, SCOMB's doBlend, with the constant's alpha). `stages` (validate's and GL_DGL_texture_env_exact's)
builds both stages; a scale on unit 0 under unit 1 is said whatever unit 1's mode (it was only with a combine there),
and the environments' DGL-WARN keys sit apart from the back end's others (the alpha's ADD_SIGNED shared key 5 with
the 16-bit stencil's). Host test `test_savageenv`; the new words are to be seen on bench E's card in the fleet session.

## S4-6: Glide's back end (bench E, 2026-12-05)

- **`glide/src/backend/savage/savage.c`**, from the Radeon back end's shape: Glide's validated state into the 3D
  registers, the Voodoo's level per triangle (one level bound; triangles split where it or table fog changes:
  `share.c`), depth as the TNT2's (Z: ooz; W: a linear 1/w, compares reversed) in Z16, fog per vertex.
- **Buffers:** each of Glide's two colour buffers is a tiled buffer (the device's back, and one more from the heap)
  beside a linear screen (`mg.buf_off`); a swap blits the tiled back into its screen and shows it. The depth buffer
  is tiled, with a linear copy for the LFB (`mg.aux_off`). Every LFB lock goes through the core's shadow
  (`mg.lfb_shadow`: the screens' pitch isn't 2048 bytes). Two new back-end hooks, `lfb_access` and `lfb_done`
  (NULL elsewhere), blit a buffer's tiled copy to its linear one before the core reads or writes it and back after
  a write. The depth buffer goes with a colour lock whose mode writes depth (the `*_DEPTH` modes, conformance
  t18's third frame). Drawing into the front buffer is blitted to the screen at each sync.
- **Sampling:** the Voodoo samples at pixel centres, the Savage4 at whole pixels (S4-3), so the vertices move half a
  pixel up and left. A further 3/64 left made t04's fill rule exact: −32/64 left 198 of its edge pixels different,
  −33 132, −34 64, −35 none, −36 58; y −31 to −33 were worse than −32. The texture's mapping moves back by the extra
  shift along its gradients. `MGL_SAVAGE_BIAS=x,y` (64ths) tries others.
- **Combines on the two stages:** a stage is arg1 × (arg2, an alpha, or 1) plus or minus arg2, or a lerp by an
  alpha, with the same texture level in both units so either stage reads the texel. Two things the conformance
  showed:
  - **Each stage must clamp** (TexBlendCtrl bits 27 and 28, Mesa's ADD words): without them an add wraps around
    (0x88 + 0xA0 gives 0x28, SCOMB sweep 7), and t13's texture − iterated cell drew garbage through the second
    stage.
  - **mod2Sel 3 isn't used:** its multiplier was unit 0's texel in SCOMB's sweep 0 but the diffuse colour in
    sweep 7 (the same words after other draws). A product whose factor and added term both want arg2 (Glide's
    TEXTURE_TIMES_ITRGB_ADD_ALPHA) takes two stages instead: x × f, then the stage before + y.
  - What can't be expressed is drawn as the nearest form and said once.
- **Chroma key:** keyed texture variants (alpha 0) and the alpha test greater than 0, the TNT2's way (the chip's
  colour key does nothing, SBLEND).
- **Conformance on bench E:** 26 of 27, t22 needing a capture device as everywhere. The first run gave 21: t04 and
  t08 (the sample point), t18 (depth from a colour lock), t13 (the stage clamps, the two-stage products) were
  fixed as above. Two entries in the manifest for the Savage4:
  - t07, W-buffering, doesn't gate (as on the TNT2, Rage 128 and R100). The chip's float Z encodes the stored value
    with a mantissa linear in it; the Voodoo's W code's is linear in 1/w within each octave, so no scale makes
    them agree.
  - t13's cell 4 (the texel alone) is approximate: 55 pixels of one column at a texel boundary take the
    neighbouring texel on alternate rows.
- **The replays** (GLPLAY, against the G450's frames at tolerance 40, 5%): GTA (frames 60, 150, 240, 295) every
  pixel within 40; Screamer Rally (60, 150, 250, 300) at most 0.23% of pixels beyond 40.

## The swap without waiting for its copy (bench E, 2026-12-08)

Without vsync the swap queues the copy of the tiled back into the hidden screen behind an event (which also sends
what the command DMA holds, so the copy starts at once) and shows that screen straight away. It doesn't wait for
the copy or the event. The copy overtakes the beam in about 2 ms: at worst a band of the frame before last for a
moment, as a swap without the retrace tears anyway. The next frame's 3D waits for it in the stream.
- Duke3D Polymost demos 1-3: 96.5/102.2/108.4 → 113.5/122.6/131.1 fps.
- Conformance 54/54 at 16 and 32 bits; the owner watched the demos and saw nothing amiss.
- With vsync, as before (the copy waited for, then the start at the retrace).
- A deferred flip (the screen shown once the event has passed) measured about the same, but hid the last frame
  before a pause; the owner chose this instead.

## S4-7: speed (bench E, 2026-12-06)

- **Command DMA** (`hal/src/savage/bci.c`, the DRM's `savage_dma_flush`): commands collect in a 64 KB DOS-memory
  buffer in two halves (linear = physical there), and the chip fetches them by PCI bus mastering:
  - a kick goes through the BCI window: SET_REGISTER 0x51 = the address | 1 (PCI), then 0xA8000000 | (n/2 − 1),
    n padded to even with a wait for nothing;
  - the next block starts on an 8-entry boundary;
  - an event tag without a wait follows each kick; the chip writes it once the kick's commands are parsed, and a
    half is written again only after its last kick's tag is back;
  - kicks happen once 256 entries wait (`savage_bci_dma_kick`), when a half fills, and before every event and idle
    wait;
  - bus mastering (PCI command bit 2) is switched on with it and put back at the end.
  `savage_bci_dma(1)` turns it on; without the COB or DOS memory the window stays.
- **SPERF** (640x480, 8 × 8 Gouraud triangles in lists of 85, a 64 × 64 texture a texel a pixel; the same frames
  through every path, by a sum of the tiled back):

| | BCI window | DMA |
|---|---|---|
| NOP flood | 63.5 MB/s | 66.3 MB/s |
| Triangles | 864k/s | 1,441k/s (+67%) |
| Textured triangles | 675k/s | 1,438k/s (+113%, 121 MB/s of commands) |
| 256 × 256 quads | 106.4 Mpixels/s | 106.3 Mpixels/s |

  - The same at 32 bits (863k and 678k through the window; 1,441k and 1,438k by DMA): small triangles are bound by
    the window's writes, and by DMA by the chip's set-up (about 1.43 million a second, textured or not).
  - The kick size makes no difference here (128, 256, 1,024 and 4,096 entries all within 2%).
  - CPU access to VRAM, uncached: writes 65.7 MB/s, reads 6.7 MB/s.
- **GLQuake** (demo1's timedemo, 640x480, Quake's shareware data; each figure twice, within 0.05 fps; the timedemo
  started from `ID1\AUTOEXEC.CFG`, since `+timedemo demo1` on the command line never took effect under bench E's
  GLOS, cause not found):

| | BCI window | DMA | |
|---|---|---|---|
| 16 bits, vsync | 41.87 fps | 43.29 fps (kick 1,024) | +3.4% |
| 16 bits, no vsync | 57.87 fps | 61.55 fps | +6.4% (kick 1,024: 61.29; 128: 61.22) |
| 32 bits, no vsync | 35.79 fps | 36.66 fps (kick 1,024) | +2.4% (fill-bound) |

- **Fifth Wheel** (FW main 93014f9; 3,000 autopilot frames at 640x480, vsync off; one run each):

| | BCI window | DMA | |
|---|---|---|---|
| FW1 (its auto preset: LOW, 1,055 triangles a frame) | 95.11 fps | 94.12 fps | −1% |
| FW1H (HIGH, the camera far back: 5,487 triangles a frame) | 57.32 fps | 62.24 fps | +8.6% |

- **Glide's replays** (GLPLAY `--novsync`, the swaps without retrace waits; its new `glplay-time`, the BIOS tick from
  the first swap to the last):
  - GTA (300 frames): 42.5-43.5 fps through the window, 41.9-42.5 by DMA at every kick size from 64 to 1,024
    entries, so about 2% slower.
  - Screamer Rally (150 frames): 4.3 fps both ways; its time goes to the LFB.
  - The profiling runtime shows why GTA loses. With DMA the CPU sends triangles in 21% less time, but the waits for
    the engine before each LFB access (lfbsync) take 16% longer. The chip spends longer on the same commands fed
    from PC memory than from its COB.
  - Sending the flushes before waits through the window instead (an experiment, removed) changed nothing.
  - The frames by DMA are those of S4-6: GTA's every pixel within 40, Screamer Rally's at most 0.23% beyond.
- **So:**
  - DOS-GL's device turns DMA on (`DGL-SAVAGE command DMA from DOS memory`; `DGL_SAVAGE_DMA=0` keeps the window,
    `DGL_SAVAGE_KICK=N` sets the kick).
  - Glide keeps the window (`MGL-SAVAGE`); `savage_dma=1` and `savage_kick=N` in its settings
    (`glide/docs/config.md`).
- **Glide's LFB, direct where it can be:** Screamer Rally's replay ran at 4.3 fps, with 31.4 of its 34.8 s in the
  core's LFB shadow. Its one read lock a frame read the whole back buffer out of VRAM a pixel at a time, at 0.68 µs
  each (210 ms a frame), because S4-6 sent every lock through the shadow: the screens had the BIOS's 1280-byte pitch.
  - The device now takes a requested pitch (CR13/CR51 and the GBD at the mode set, `DGL-SAVAGE pitch`).
  - Glide asks for the Voodoo's 1024 pixels and keeps `mg.lfb_shadow` off. A lock in 565 or ZA16, upper-left,
    without the pixel pipeline then gets a pointer straight into the linear copy, which the back end brings up to
    date by an engine blit (`lfb_access`, `lfb_done`). Other locks still use the shadow.
  - Screamer Rally's replay: 4.3 → 55.4 fps (the replay reads none of the pixels; the game pays only for those it
    reads). Conformance 26/27 and both replays' frames are unchanged.
  - GTA's 597 locks are 555 writes through the pixel pipeline, so they keep the shadow on every card. Its time is the
    CPU's pipeline (6.06 million pixels in 300 frames, 1.5 s), the shadow fills (1.4 s) and the waits for the
    chip's drawing (2.7 s): 42 fps either way.
- **Write-combining on BAR1** (bench E on native GLOS main b233b719, 2026-12-06; `glos mtrr lfb on`: e0000000, 32 MB):

| | Uncached | Write-combining |
|---|---|---|
| CPU writes to VRAM | 65.5 MB/s | 190.5 MB/s |
| CPU reads from VRAM | 6.7 MB/s | 6.7 MB/s |
| GLQuake demo1, 16 bits, no vsync | 61.36 / 61.44 fps | 67.87 / 67.86 fps (+10.5%) |
| Fifth Wheel FW1 (MEDIUM, 3,536 triangles a frame) | 88.58 fps | 88.57 fps |

  - With it on: DOS-GL's conformance 49/49 at 16 and at 32 bits; Glide's 26/27; GTA's and Screamer Rally's frames
    as before; SPERF's 4 MB read back right. GLOS puts 5333:8A22 on its automatic list.
  - GLOS's `DRAW` CACHE (API 2.11) is for a page of a card's registers (4-64 KB): SPERF's 4 MB request through it
    gets error 3 (`GLOS_E_ARGUMENT`). The frame buffer's range is `glos mtrr lfb on` or `glos mtrr wc BASE MB`.
- **Bus mastering:** the shadow status is a bus-master write (SHADOW_ADDR is the frame buffer's bus address), and
  command DMA reads PC memory.
  - `savage_bci_init` sets PCI command bit 2 itself and `savage_bci_stop` puts the register back.
  - Before, the layer relied on the BIOS leaving it on. GLOS's session-end guard for the Savage4 (`savage_settle`:
    the BCI off, CR66's reset with X's registers saved, bus mastering off against a killed program's DMA) left it
    off until its fix of 2026-12-06 (GLOS main b233b719), and every later BCI start-up waited for a first event that
    never came.
  - With the fix, Fifth Wheel killed during command DMA, then RGDEV: 8/8.
