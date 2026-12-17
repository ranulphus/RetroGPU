# The Riva TNT2: a plan

*The `nvidia` family since the owner's rename of 2026-12-15 (`tnt2` before it; `docs/families.md`). The names below are those of their time; where a person types an old one (`DGL_DEVICE`, a card class) it still works.*

**The layer's families since** (`hal/src/nvidia`, `tnt2.arch`): 4 the NV4/NV5 (this page), 10 the NV1x (docs/nv10.md),
30 the NV34 (docs/nv30.md: Rankine), 40 the NV43 (docs/nv40.md: Curie, 2026-12-02: the context program, the 2D
objects linked by method, the GeForce 6200 in p4cuda).

**Status (2026-11-19): v1, the owner's answers in (below). The card is in the P3 (bench B): a TNT2 M64 (NV5,
64-bit memory). T0 done (below); before it, DOS-GL's software renderer through the card's VBE BIOS passed all 35
conformance tests there (B3's bench tier). T1's 2D is byte for byte the software model's on the card, and its
cursor and display start read back as written and look right on the screen (T1 done). T2 done: NTRI's 13 cases
pass on the card at 16 bits, NTRI32 at 32. T3's device passes RGDEV. T4: DOS-GL draws on the TNT2 and passes its whole
conformance suite on the P3.**

The owner's order of 2026-11-12 (`gl/docs/backends.md`): the S3 ViRGE/DX first (`docs/s3.md`), then the Riva
TNT2, then ATI's Rage 128 Pro, then perhaps the Radeon 7000 VE. Each card gets a plan of its own before its work
starts: the references and their licences, the emulator's part, the tests, the PRD amendments. This is the TNT2's.

## The card

The TNT2 family is NVIDIA's NV5 (1999), the TNT's (NV4) successor with the same engine:
- **Parts:** TNT2 (PCI 10de:0028), TNT2 Ultra (0029), Vanta (002c), TNT2 M64 (002d). The M64 and Vanta have a 64-bit
  memory bus instead of 128 bits: the same features, less fill rate. T0 reads the chip's ID, memory size and bus
  width from the chip itself rather than from these numbers.
- **Windows:** BAR0, 16 MB of registers (the chip's units: PMC, PBUS, PFIFO, PGRAPH, PFB, PCRTC, PRAMDAC, and the
  instance memory PRAMIN); BAR1, the frame buffer (the P3's GLOS made a 32 MB write-combining window for it, at
  da000000).
- **The engine is driven through objects:** the host writes methods into a channel of the command FIFO (PFIFO),
  which hands them to the graphics engine (PGRAPH) for the object bound to each subchannel. Objects live in
  instance memory, found through a hash table (RAMHT). So the bring-up is the FIFO, the instance memory and the
  objects first, then each object's methods. The FIFO reads the methods from a command ring in video memory (the
  owner's answer 3); AGP only if measurements call for it.
- **What it draws** (the DX5 and DX6 triangle classes): the chip sets triangles up itself from screen-space vertices
  (x, y, z, 1/w, colour, specular and fog, u, v: Direct3D's TLVERTEX), so the host's set-up is a vertex copy, not
  edge arithmetic as on the Matrox cards and the ViRGE. 16- and 32-bit colour, 16- or 24-bit Z with 8 bits of
  stencil, Direct3D's blend factors, alpha test, fog, two textures a pass (the DX6 class), mipmaps with bilinear and
  trilinear filtering. Textures are stored **swizzled** (texels in Morton order), so uploads reorder them.
- **For GL 1.1** that covers what the G100 and the ViRGE cannot do (blending, stencil, two textures); the gaps
  are expected to be small and are listed in T4.

## The references and their licences

RetroGPU is MIT, so code is written from documentation and from MIT-licensed drivers, never copied from GPL ones:
- **X.org's `xf86-video-nv`** (release 2.1.23, read 2026-11-19): every file used carries NVIDIA's own notice
  ("Copyright (c) 1993-1999 NVIDIA, Corporation", 1993-2003 for `nv_hw.c`), an MIT-style permission: usable, the
  notice kept in any file whose code follows it.
  - `nv_hw.c`'s `NVLoadStateExt`: the chip's set-up for every architecture, NV4 (the TNT and TNT2) included:
    PGRAPH, PFIFO, instance memory (RAMHT, RAMFC, RAMRO) and the objects; `nv4CalcArbitration` for the FIFO's
    arbitration from the memory and core clocks.
  - `riva_hw.c`, `riva_hw.h`, `riva_xaa.c`: the older driver's NV4 path by programmed I/O (the owner's choice for
    T1): the FIFO's subchannels as structures (`RivaRop`, `RivaPattern`, `RivaClip`, `RivaBitmap`, `RivaBlt`) and the
    2D operations on them. The newer `nv_xaa.c` drives the same objects through a DMA command buffer instead.
- **nouveau:** the DRM's NV04 code (MIT) and Mesa's old classic NV04 driver (MIT), for the 3D triangle classes'
  methods; envytools' register database (`rnndb`, MIT) for the register names.
- **Not used:** Linux's `rivafb` (GPL); NVIDIA's binary drivers; anything whose licence isn't stated.
- 86Box has no NVIDIA model (only a timer helper), so it can't stand in for the chip (below).

## What T0 found (the P3, 2026-11-19, `NPROBE`)

- **PCI:** bus 1 device 0 (behind the AGP bridge), `10de:002d` revision 15h, subsystem `2206163e`, IRQ 10. BAR0
  (registers) at `de000000`, BAR1 (frame buffer, prefetchable) at `da000000`.
- **The chip:** `PMC_BOOT_0` = `20154000` (an NV5). `PMC_ENABLE` = `01110100`: the graphics engine (PGRAPH) is off
  after the BIOS, so its status register reads back stale bus data (it returned the straps' value); T1 enables it.
- **Memory:** `PFB_BOOT_0` = `28`: bits 1-0 = 0, 32 MB; bit 2 = 0, a 64-bit bus. That decoding (riva_hw.c's) is
  confirmed: the M64 has a 64-bit bus, and the BIOS reports 32,768 KB. `PFB_CONFIG_0`/`_1` = `00001114`/`41016293`.
- **Clocks:** the straps (`8000d447`) give a 14.318 MHz crystal; the core PLL 125 MHz, the memory PLL 150 MHz, the
  pixel PLL 28.3 MHz (text mode's) as the BIOS left them.
- **VBE:** 3.0, "NVidia Corporation" / "Riva TNT", 32 MB, 33 modes (the full list in the run's log).
- **DOS-GL before any TNT2 code:** the software renderer full-screen through the VBE BIOS passes the whole conformance
  suite (35 of 35 within the software renderer's tolerances), and in a software GLOS window on GLOS's VBE desktop
  (800x600x16, mode 114h) TEXCUBE draws right; GLOS's `stars` saver runs there as an app.

## T1 so far (the P3, 2026-11-19)

- **The register layer** (`hal/include/nvidia/tnt2.h`, `hal/src/nvidia/tnt2.c`, built as `libnvidia.a`): the chip found and
  mapped (memory size from `PFB_BOOT_0`); `tnt2_accel_init` sets up the units, instance memory (the hash table and
  the eight objects), PGRAPH and PFIFO as `nv_hw.c` does for an NV4 with no display state (the BIOS's mode stays),
  and starts the command ring (32 KB at the top of video memory, less 128 KB, as the reference). Fill and
  screen-to-screen copy through the GDI rectangle and blit objects, the target surface's format, pitch and offset.
- **The clip object** doesn't clip solid rectangles or the blit (a fill drew outside it on the first run), so fills
  and copies are clipped in software against the stored clip; the clip object is still set for what takes it.
- **The timer:** `nv_hw.c` writes PTIMER through a dword pointer without dividing the offsets by 4 (so at 0x9800,
  0x9840, 0x9500, 0x9400); the layer writes the NV4's timer registers those values fit (0x9200, 0x9210, 0x9140,
  0x9100).
- **`NTWOD`** (`tests/nvidia/ntwod.c`, against `tests/hal/sw2d.c`): at 16 and 8 bits (BIOS modes 111h and 101h), clear,
  fills, fills in random clips, copies (overlapping too), copies on a surface off the screen of another pitch, and a
  mixed run: all byte for byte the same as the software model on the P3's M64.
- **Then the rest of the 2D** (as `nv_xaa.c`):
  - **Copies from another surface:** the surfaces object's source pitch and offset, then the blit.
  - **Colour expansion** through the GDI object's one- and two-colour expansion: the bits in the ring, rows padded
    to 32 pixels, the leftmost pixel in a dword's bit 0 (the layer turns the callers' bit-7-first rows round),
    the command's own clip trimming the padding; colours with ones above the depth, as the driver's. Only each
    row's visible part is sent, so a rectangle may start anywhere.
  - **Images from the CPU:** a band of rows at a time into a 64 KB scratch area after the ring, then a blit from
    there.
  - **Coordinates outside the surface:** every operation is trimmed to the clip in software first (as on the
    ViRGE), so the methods' 16-bit x and y only ever see the visible part; NTWOD's cases start up to 40 pixels
    off the top and left.
- **The cursor** (`nv_cursor.c`, `nv_hw.c`): the NV4's is 32 x 32 pixels of A1R5G5B5 in instance memory (dword
  0x1E00; CR30, CR31 and CR2F point there, CR31 bit 0 shows it), so of the HAL's 64 x 64 AND/XOR image the top
  left quarter shows, and the pixels the Matrox and ViRGE cursors invert take colour 1. Its position register
  keeps 12 bits of each coordinate, signed (-5 reads back as 0xFFB).
- **The display start:** PCRTC 0x600800, in bytes (a multiple of 4), and the vertical retrace from port 3DAh.
- **`NTWOD`** also covers copies from the surface off the screen, colour expansion (opaque and transparent, in
  random clips) and images, against the same model, all byte for byte on the P3 at 16 and 8 bits; with no screen
  capture there, the cursor's image in instance memory, CR31 and the position, and the display start are read back
  (all as written).
- **Seen on the P3's screen** (`NSHOW`, the owner, 2026-11-19): two pages shown in turn every 2 seconds by the display
  start in the vertical blank, and the hardware cursor (a right-angled triangle, white with a black border, then
  yellow with a green border after its colours were changed) circling over them: both as they should be. T1 done.

## T2 so far (the P3, 2026-11-19)

- **References:** Mesa's classic nouveau driver for the NV04 family (Mesa 20.3.5, `src/mesa/drivers/dri/nouveau/nv04_*`
  and `nv04_3d.xml.h`: MIT, Francisco Jerez and the Nouveau Project) for the 3D objects' methods, state words and the
  texture layout; the Linux kernel's nouveau NV04 graphics engine (`nvkm/engine/gr/nv04.c`, MIT, Stephane Marchesin)
  for the objects in instance memory and which methods the hardware handles itself.
- **What only a driver does on the NV04 family:** many object-binding methods and the 3D surfaces' clip methods
  (0x2F8, 0x2FC) trap to the driver (nouveau emulates them in its interrupt handler); with no interrupt handler here
  a trap would stall the engine. So the layer sends only methods the hardware takes: the objects' DMA instances are
  written into their instance words (VRAM, instance 0x1200), as the X driver's 2D objects are, and the 3D clip goes
  straight into PGRAPH (0x40053C-0x400548) with the engine idle, as nouveau's emulation does. The textured triangle's
  SURFACES method is the hardware's own.
- **The bring-up:** the 3D surfaces (0x53) on subchannel 4 and the textured triangle (0x54) on 7, through RAMHT
  slots 8 and 9; the surfaces' offsets, format (R5G6B5 or X8R8G8B8, pitch-linear) and pitch; the triangle's state
  block (the texture, BLEND, CONTROL, fog colour); vertices as Direct3D's TLVERTEX into slots 0-2 and DRAWPRIMITIVE
  0x102; untextured drawing through a 1x1 white texel modulated (Mesa's way).
- **`NTRI0`** (`tests/nvidia/ntri0.c`): one Gouraud triangle at 640x480x16: nothing trapped, its coverage exactly
  OpenGL's (58,057 pixels, none outside, none missing) and the corners' colours right, at the first attempt.
- **Textures:** `tnt2_tex_load` stores a texture's levels swizzled from the CPU (Mesa's layout: x and y bits
  interleaved up to the shorter side, the longer side's high bits above; levels one after another). `NTRI0`'s
  256x256 quad of a 64x64 R5G6B5 texture, NEAREST and DECAL, matches the texels under the pixel centres exactly
  (0 of 65,536 pixels differ), so the layout and the texture's words are right.
- **Z, blending, culling** (`NTRI0`, all on the first run): three overlapping flat triangles with LEQUAL and Z
  writes leave every pixel's nearest one (the Z buffer cleared by a 2D fill of 0xFFFF); the chip stores 16-bit depth
  as `sz` x 65535 truncated (0.3 reads back 19,660). Red at alpha 128 over blue with SRC_ALPHA, ONE_MINUS_SRC_ALPHA
  gives half of each. CULL_MODE CW (2) culls triangles clockwise on the screen (y down), CCW (3) the others, NONE
  (1) none: Direct3D's meaning, so OpenGL's default (counter-clockwise front faces, cull the back) is CW.
- **2D and 3D share PGRAPH's state:** after 2D operations the triangle object's state block has to be sent again
  (a triangle sent without it trapped: METHOD_CNT, INVALID_STATE at its first vertex), which is why Mesa sends it
  before every run of triangles. The layer keeps the 3D target and state and sends both again before the next
  triangle when 2D has run in between.
- **`NTRI`** (`tests/nvidia/ntri.c`): VTRI's scenes and OpenGL reference, at R5G6B5 with Direct3D's texture
  environments (DECAL: the texel's colour and alpha; MODULATEALPHA: the products). **The chip sets triangles up
  from x and y in 1/16 pixel:** with vertices rounded to 1/16 (or coarser) for both, coverage and colours are exact;
  at 1/32 the edges differ (the reference rounds them so, `snap=4`, the default).
- **The mipmap level** (`NTRI0`'s mipsweep: a texture whose every level is one colour, squares at known texels a
  pixel): the chip measures the footprint by sums of absolute derivatives (|du/dx| + |dv/dx| against the same in y:
  at 45 degrees a square's level changes at sqrt(2) less than at 0 degrees, at 30 degrees by cos + sin) and takes
  log2 rounded down, after adding FILTER's LOD bias (bits 23-16, eighths of a level). So a bias of +4 (half a
  level) gives OpenGL's nearest level; the sum measure is within what OpenGL allows. DOS-GL's back end adds +4 to
  the program's bias.
- **`NTRI` passes all 13 cases on the P3** (T2's exit), coverage exact in every one: random, mesh, Z, vertex alpha,
  LINEAR affine and perspective (colour-exact), NEAREST (under 1% of pixels pick a neighbouring texel at texel
  edges), mipmaps (0.2%), MODULATE, 32-bit and ARGB4444 textures, the texel's alpha, fog.
- **The 32-bit target** (`NTRI32`): X8R8G8B8 colour with a Z24S8 buffer (the chip pairs the depth buffer's width
  with the colour's): coverage exact, the corners' colours, Z (0.3 stored as 0x4CCCCD in bits 31-8, the stencil byte
  below), alpha 128 over blue half of each. For 32-bit 2D the layer's surface format is Y32 (Mesa's), not the X
  driver's X8R8G8B8: that one leaves the top byte 0 on a fill, which in a Z24S8 buffer is Z's, so a Z clear failed.
- **Next:** T3 (below).

## T3 so far (the P3, 2026-11-19)

- **The TNT2 device** (`hal/src/rg/nvidia.c`, on the layer, as the ViRGE/DX's `rg/s3.c`): the BIOS's VBE modes
  with a linear framebuffer in 16 (R5G6B5 only) and 32 bits; colour buffers A and B, the depth buffer at the
  colour's width (Z16 with 16-bit colour, Z24S8 with 32) and pitch, each 4 KB aligned, the rest below the layer's top
  128 KB for drawing; the engine set up after the mode set; swaps by the display start in the vertical blank; the
  layer's 2D and cursor (the NV4's cursor lives in instance memory, so the table's VRAM offset is not used); reads to
  RGBA8. In the table after the ViRGE/DX's, before the VBE device; DOS-GL draws on it only from T4, and until then
  falls back to the VBE device's software renderer as before (TEXCUBE on the P3 passes that way with the TNT2 device
  built in).
- **`RGDEV`** through it on the P3: chosen as DOS-GL chooses, 16 modes listed (320x200 to 1600x1200), 640x480x16
  double buffered with depth opened and cleared, 200 and 400 random 2D operations the same as the software model,
  the swap shown, the cursor loaded, text mode back: all pass.
- **Still T3's:** GLOS's desktop on the device (with GLOS's session).

## T4 so far (the P3, 2026-11-19)

- **DOS-GL's TNT2 drawing back end** (`gl/src/backend/riva/backend.c`): on the P3 DOS-GL now draws on the TNT2
  device instead of the VBE device's software renderer. GL's clip-space vertices are clipped (the shared clipper,
  a guard band of 2), projected, culled and offset as the software back end does, then handed to the chip as
  TLVERTEX (it sets triangles up itself); flat shading gives every vertex the provoking one's colour.
- **State to the triangle object's words:** OpenGL's blend factors, alpha and depth tests to Direct3D 5's codes;
  the texture environments MODULATE as MODULATEALPHA, REPLACE as DECAL (textures with alpha) or DECALALPHA
  (without: the fragment's alpha kept), DECAL as DECALALPHA, ADD as ADD; the mipmap level's half-level bias (T2);
  scissor cut to the viewport as the 3D clip, written only when it changes.
- **Textures:** GL's RGBA8 levels converted (A8R8G8B8, R5G6B5 for RGB, A1R5G5B5, A4R4G4B4 when GL asks for 4 bits),
  colour indices through their palette (made again when it changes), stored swizzled in the device's heap (the
  Matrox back end's allocator, each base on 128 bytes) with the least recently drawn given up when it is full.
  Repeating textures' coordinates are shifted by whole periods per triangle (the chip's interpolation is a float's).
- **Fog** is the chip's factor per vertex (Mesa's way too); a fogged triangle whose factor changes by more than a
  tenth across it is split in four in clip space, up to three times, to follow OpenGL's per-pixel fog.
- **Clears** by the 2D engine in the scissor; a Z24S8 clear carries the stencil byte. **Lines and points** as
  quads (the chip has neither).
- **The multitexture object** (class 0x55, `tnt2_3d_mt_state`, `tnt2_tri_mt`, `tnt2_poly_mt`): bound to subchannel
  7 in the textured triangle's place when GL needs it: a second texture unit, GL_BLEND's environment, a colour mask
  or the stencil test (32-bit contexts: Z24S8). Handle 0x8000001A in RAMHT slot 10, instance 0x120C (word 0
  0x01000055); its SURFACES bound to the 3D surfaces object at set-up. Its state in Mesa's two bursts (0x308-0x324,
  0x32C-0x348): OFFSET 0-1, FORMAT 0-1, FILTER 0-1, the two stages' COMBINE_ALPHA and COMBINE_COLOR, COMBINE_FACTOR
  (unit 0's environment colour: one constant for both), BLEND, CONTROL0-2 (colour write bits 26-29, stencil),
  FOGCOLOR. Each stage is `in0*in1 + in2*in3` over bytes of (source << 2 | alpha << 1 | inverse), sources 1 zero, 2
  the constant, 3 the vertex colour, 4 the stage before, 5 and 6 the textures: GL's MODULATE, REPLACE, DECAL, ADD
  and BLEND each one stage's words. Vertices TLMTVERTEX (ten dwords, eight slots from 0x400), DRAWPRIMITIVE from
  0x540 as the triangle object's. A switch between the two objects binds the other and sends its state again (the
  safe rule: whether each keeps its state across a rebind isn't known). Conformance's stencil and colour-mask cases
  go through it, and GLQuake's `-mtex` (the lightmap by GL_BLEND on unit 1).
- **texture_env_combine** (advertised with two units): each function is one stage's words: REPLACE a0*1, MODULATE
  a0*a1, ADD a0*1 + a1*1, ADD_SIGNED the same with the BIAS map (BIAS_SCALE2 with a scale), INTERPOLATE
  a0*a2 + a1*(1-a2); SRC_ALPHA operands set the colour combiner's ALPHA bit, ONE_MINUS ones INVERSE. Scales of 2
  and 4 by the output map: **SCALE4 (map 3) works on the P3** (t25's x4 case exact), though Mesa's driver never
  used it. SUBTRACT has no form (drawn as MODULATE, said once). The stages share one constant colour: the unit
  that reads it.
- **The texture cache** keeps texels it has read after the CPU writes new ones in place (t18 on the P3: half a
  quad drawn with the old texels, along a triangle's edge; a 16x16 lightmap's updates never shown). Sending the
  triangle object's state again, unchanged, empties it (t18 and t32 then exact): the layer does after every
  rectangle written in place (`tnt2_3d_tex_written`).
- **A fence without notifiers** (`tnt2_mark`, `tnt2_mark_done`, `tnt2_mark_wait`): a place in the command stream
  as laps round the ring and the offset in it; the chip has done everything before it once its read pointer is
  1,024 dwords past (taken to be more than PFIFO's cache and PGRAPH's pipeline hold: an assumption, not a
  documented figure; GLQuake's frames with ~2,000 rectangles a second written so show no stale texels) or everything
  is done. Each draw marks its textures;
  a rectangle written into a texture in place (`tnt2_tex_sub_rgba8`) waits for its mark first.
- **Conformance on the P3** (`CARD=riva make conform-bench PC=bench-p3`, OSMesa's references, the default
  tolerances): the first run passed 31 of 35; then four fixes: a clipped polygon's area over all its vertices (t35:
  a quad clipped to the guard band had its first three vertices on one line and was dropped), the whole-period
  shift (t14: 30,000 periods along), palettes (t19), the fog split (t10). **Then the whole suite passes: all 33 tests
  that apply**, most with no pixel out (the worst: t20, 0.11%). t33 (stencil) and t34 (lines and points) are the
  software renderer's only.
- **GLQuake on the P3** (QDOSDGL, timedemo demo1, `-fixedtime`, vsync off; the P3 is a 451 MHz Pentium III). The
  owner's Windows 98 numbers on the same card: 152.7 fps at 320x200x16, 100.7 at 640x480x16. The first back end:
  21.8 fps at 640x480, frame 400 matching bench-g400's G400 frame but for 143 of 307,200 pixels (0.05%) more than 24
  levels apart. Resolution hardly mattered (the CPU's work, not the chip's fill), and the stage timers (`PROF=1`,
  `DGL_STATS=2`) showed where it went:

  | Change | 640x480 | 320x200 |
  |---|---|---|
  | first back end | 21.8 | |
  | the chip told of commands once 4 KB wait (a kick reads video memory); the 3D target and state not sent again unchanged; a polygon's vertices sent once (the chip's slots and index words) | 37.3 | 40.3 |
  | a texture made again (GLQuake's lightmaps, ~74 a second) into a new block, the old one retired until a sync, not after a drain; the swizzle by tables; a guard band of 4 | 44.6 | 47.0 |
  | colours to bytes and the period shift without `floorf` or casts (each switches the x87's control word twice: a third of the projection's time); textures converted and swizzled in one pass, then written in one sequential run (write-combining's bursts); triangles wholly outside the view volume dropped before clipping (a third of what GLQuake sends); validation skipped while GL's dirty bits are clear; projection in single precision from the viewport's scale and offset | **64.6** | **82.4** |

  Then the multitexture object (0x55, below) for GLQuake's `-mtex`, and the CPU's work cut again:

  | Change | `-mtex` 640 | `-mtex` 320 | two passes 640 | two passes 320 |
  |---|---|---|---|---|
  | the 0x55 object: right at once (frame 400: 271 pixels of 307,200 more than 24 levels from the G400's two passes), but each lightmap rectangle GLQuake sends before a surface (~900 a second) made the texture again whole | 30.5 | 30.0 | 67.2 | |
  | a rectangle written in place once the chip has passed the last draw with it (a fence: `tnt2_mark`), in whole 4x4 blocks (a 32-byte line each, so write-combining bursts) | 59.1 | 70.0 | | |
  | GL's sub-image narrowed to the texels that changed (GLQuake sends 128-texel rows for one ~18-texel patch: the back end's `sub_narrow`); outcodes from the distances' sign bits (no x87 compares); colours cached and rounded by adding 1.5 * 2^23; GL_POLYGON whole to the polygon path (it went as a fan of triangles, each vertex projected two or three times), its immediate vertices read directly; `dgl_texture_units` cached (glMultiTexCoord asked the back end each call) | **77.4** | **96.9** | **73.7** | **104.5** |

  Against Windows 98's 100.7 and 152.7 that is 77% and 68% (the faster of the two ways at each size). At 320x200,
  by the timers (`PROF=1`, k cycles a frame at ~75 fps): the game outside GL (`app`) 2,300 (alone about Windows 98's
  whole frame at 152.7: 2,950 on the 451 MHz P3), GL's transform 975 (~300 cycles a vertex), the back end's
  projection ~1,000 (~300 a vertex), validation 570 (~1,000 a begin: GLQuake sets the texture environment twice a
  surface), texture work ~800, setup 290, the swap 200. With the texture cache emptied after each rectangle (below):
  75.8 and 94.2 with `-mtex`. **`STEAL`** (`tests/nvidia/steal.c`: a tight loop on the time-stamp counter, gaps over
  400 cycles summed) under GLOS on the P3: 1.1% of the CPU lost (GLOS's 1 kHz tick, ~4,800 cycles each), so the
  game's time is the game's own.
- **SDL programs on the P3** (DOSBench's tests, full screen): Fifth Wheel's FW1 at **167.7 fps** (2,969 frames, median
  5.6 ms; frame 1500 right by eye), PrBoom-plus's PBD1 (Doom II demo1, GL) at **56.6 fps** (1,204 frames; frame 200
  right by eye). First FW1 ran at 2-3 fps: DOS-GL's swap polls the device's idle test for up to 200 ms when the
  program has a wait hook (SDL's), and the layer's idle test counted commands not yet told to the chip (kick_soon
  waits for 4 KB) without telling it, so every frame waited the whole 200 ms; `tnt2_idle` now kicks first. GLQuake
  (no wait hook) never showed it.
- **Still T4's:** GLOS's screensavers on the TNT2 device need GLOS's desktop there (T3's item, GLOS's); under GLOS's
  VBE desktop they draw through DOS-GL's software window (checked 2026-11-19).

## T5 so far (the P3, 2026-11-19)

- **The seam first** (`glide/docs/backend.md`): the Glide runtime's Matrox code moved behind a back-end table
  (`glide/src/backend`), checked by register CRCs and frames identical on four Matrox cards and both replays.
- **The TNT2's Glide back end** (`glide/src/backend/riva/tnt2.c`), in the same `GLIDE2X.OVL` (the TNT2 device and
  layer now build with Open Watcom too: `HAL_OW_RG`):
  - The window through the TNT2 device at a **1024-pixel pitch**, the Voodoo's 2048-byte stride that Glide games
    assume (`rg_open.pitch_px`: VBE 4F06, else the CRTC's offset CR13/CR19); double buffered, Z16.
  - **Triangles through the multitexture object's two-stage combiner**, untextured ones with the white texel.
    Stage 0 is TMU0's texture combine, stage 1 Glide's colour and alpha combines: iterated values in the vertex
    colour, the constant in COMBINE_FACTOR, the texture through stage 0. The lerp and the one-minus forms exact,
    inverted forms rewritten over inverted inputs; the subtracting forms approximated (said once).
  - **Edges:** x a 64th of a pixel left: the Voodoo's fill rule exactly (t04: 237 pixels out, then none).
  - **Depth:** as the Matrox cards keep it (Z: ooz; W: a linear 1/w, compares reversed) in Z16. The chip's float Z
    format (CONTROL bits 31-30, with or without Z_PERSPECTIVE) was worse for W-buffering (21-56% of t07 out,
    against 6.9%).
  - **Textures:** the runtime's records and conversion; the back end swizzles each level into place and sends the
    state again (the texture cache), blocks 128-byte aligned; a 565 texture's alpha read as one. **The level** as
    the Voodoo chooses it (the larger gradient along x and y, quarter levels, the bias), triangles split in screen
    space up to five times where their vertices want different levels or table fog's factors differ (the Matrox's
    bands' job); chroma key by keyed variants and the alpha test; s and t held at zero until a texture combine is
    set; the TMU's 1/w for perspective under the STW hint.
- **Conformance on the P3** (`glide/tools/conform/run.py check --bench bench-p3`, against the emulated Voodoo's
  references): **24 of 27 pass**, most with no pixel out. Left: t07 (W-buffering across w 1-56,701: linear 1/w in
  16 bits is coarse far away, 6.9%), t13 (2 of 24 cells: TEXTURE_SUB_ITRGB, a subtraction;
  CCRGB_BLEND_ITRGB_ON_TEXALPHA, where the retail Voodoo's isn't the documented blend: approximate on the Matrox
  too), t22 (gamma: the display captured, not possible on a bench; the RAMDAC's ramp not applied yet).
- **The replays on the P3** (GLPLAY with the traces through `tools/bench/run.py --replay`, against the emulated
  Voodoo's frames at the replays' tolerances, 40 levels and 5%): GTA's frames 60, 150, 240 and 295 with no pixel
  out; Screamer Rally's 60, 150, 200 and 240 at most 0.05% out. **T5's exit is met.**

## T5's last part: gamma and the retail games (the P3, 2026-11-20)

- **Gamma:** the DAC applies its palette to direct colour when PRAMDAC's general control (0x680600) has bits 4-5
  set; bit 20 says an 8-bit DAC (else 6 bits). `tnt2_set_ramp` loads Glide's ramp there and `tnt2_ramp_off` puts
  the register back. t22 held on screen (`CT_HOLD`) looked as described (the owner).
- **The games, watched by the owner.** What the live runs found, none of which a replay could show:
  - **GTA's sprites kept changing, on every card:** our gu allocator held 512 mipmaps, GTA allocates 552 (its
    sprite cache, 2 MB), and the last 40 got GR_NULL_MIPMAP_HANDLE. The recording held 22,333
    `guTexSource(-1)`, so the Voodoo replayed the same fault. Now 1024, as 3dfx's Glide (`MAX_MIPMAPS_PER_SST`).
  - **Tearing and a blank before each frame (TNT2 only):** the chip takes the display start at the retrace's
    start, so a start written after the retrace wait (the Matrox order) showed a frame late while the next frame
    was drawn into the buffer on screen. Glide's back end and the device now write the start, then wait.
  - **Screamer Rally at 0.2 fps:** it loads a palette before each texture it draws (about 80 a frame), and each
    load converted every palettised texture again. A texture is converted again only when the palette differs
    from the one its levels were made with.
  - **Screamer Rally hung at its menus:** a trap at a triangle's first vertex (NSOURCE METHOD_CNT, NSTATUS
    INVALID_STATE) stops the engine for good with no interrupt handler, and the ring wait then wrote over
    commands the chip hadn't read. The layer now reports the first trap (registers, the state words it last
    sent, the ring round the read pointer) and acknowledges it as nouveau's handler does (INTR written back,
    PGRAPH_FIFO on, the method dropped, the state sent again). The name screen still traps (39 times in a run,
    in a font texture's quads): **cause open**, the game carries on.
- **After the fixes:** GTA right on the G400 and the TNT2, and smoother on the TNT2; Screamer Rally "pretty
  perfect" into the race on the TNT2 (the owner).
- **Profiles on the P3** (the `ow-prof` runtime's MGL-PROF): GTA about 14 fps, most of each frame outside our
  drawing (the game, its two pipeline LFB locks a frame, its texture calls); Screamer Rally's race about 38 fps.

## The original Riva TNT (NV4) on the P3 (2026-11-27)

- **The card:** `10de:0020` revision 04, 8 MB (`PMC_BOOT_0` `20044001`); the BIOS sets the core PLL to 90 MHz and the
  memory PLL to 80 MHz (14.318 MHz crystal). The layer already knew the chip (`chip_name`, and the first TNT's own
  object words in `tnt2_accel_init`); nothing was changed for it.
- **The layer's tests:** NPROBE, NTWOD at 16 and 8 bits, RGDEV at the BIOS's pitch and at 1024 pixels, NTRI0, NTRI and
  NTRI32 all pass. At 32 bits the two known test quirks the NV11 shows too: NTWOD's mono-32 (the colour expansion's
  0xFF in the unused top byte) and RGDEV bpp=32's draw case (it builds 16-bit pixels).
- **Glide:** conformance 26/27 (t22, gamma, as every real card); the GTA replay's 4 frames and Screamer Rally's 6
  within 40 levels and 5% of the Voodoo's (GTA none beyond, Screamer Rally at most 0.24%), no traps.
- **DOS-GL:** conformance 42/44. **t11 (scissor) and t35 (viewport) fail: the 3D clip's minimum edge is ignored.** In
  t11 the triangle after a scissored 2D clear keeps the scissor's right and bottom edges but spills past its left and
  top; the next triangle, with no 2D between, clips on all four. A probe (NCLIP, kept outside the tree) found the
  user clip registers (`0x40053C`-`0x400548`) store in write order, not by address, and its triangles through 0x54
  and 0x55 drew unclipped at both pitches although the registers read right; yet Glide's t09, a clip window with a
  non-zero minimum, passes. **Cause open:** something the real paths do and the probe doesn't. It matters only when a
  program's scissor or viewport doesn't start at the screen's corner.
- **GLQuake** (QDOSDGL, demo1, `-fixedtime`, vsync off): 27.7 fps at 640x480 and 50.5 at 320x200 in two passes, 35.0
  and 51.4 with `-mtex`; the TNT2 M64 on the same P3 had 73.7, 104.5, 77.4 and 96.9. Slower at 320x200 too, so not
  the fill rate alone; not profiled (the 8 MB of video memory, textures evicted and loaded again, is a guess).

## DOS-GL's texture environments by the texture's family (2026-12-16; unproven on the card)

GL 1.3's table differs by the texture's base format, and the back end's words didn't: an alpha texture's copy is
white (texconv.c), so GL_ADD drew Cf + 1 where GL draws Cf, GL_BLEND drew the environment colour where GL draws Cf,
and GL_REPLACE (D3D's DECAL on the 0x54 object) drew white where GL draws Cf; an intensity texture's GL_ADD and
GL_BLEND took the product for the alpha where GL adds or blends. All silent. Now the multitexture object's stages make
each mode by family (`stage_words`, as the Radeon's back end and Mesa's table have them; host test `test_tnt2env`
evaluates every word against GL's table), and the 0x54 object keeps only the modes its Direct3D blends draw exactly
(MODULATE, DECAL, REPLACE but of an alpha texture: `env_needs_mt`); GL_ADD goes to the combiners whatever the family.
ADD_SIGNED at 4 (no output map biases and quadruples: drawn at 2) and SUBTRACT are said once, and
GL_DGL_texture_env_exact answers 0 for them and for two different constant colours; the environments' DGL-WARN keys
no longer share the clears' (6, 7). The families' words are to be seen on the P3's TNT2 in the fleet session.

## How it fits RetroGPU

As for the ViRGE: a **register layer** in `hal/` (the FIFO, the objects, 2D and 3D), a **device** on B1's interface
(modes, surfaces, present, memory, 2D, the cursor) for GL, Glide and GLOS's desktop, and **drawing back ends** above.
The ViRGE's device (V3) and the software renderer's (B2) show the interface fits other cards; the TNT2 checks it
again (B0's rule).

## Steps

| Step | What | Exit |
|---|---|---|
| **T0** | `NPROBE.EXE`: PCI IDs and BARs, the chip's ID (PMC), memory size and bus width (PFB), the BIOS's VBE modes and its linear window. Read-only | The P3's card described in this doc |
| **T1** | The register layer: chip enable, PFIFO and PGRAPH set-up, instance memory and RAMHT, one channel by programmed I/O, the engine's idle wait, mode set by the BIOS, display start (page flips), the 2D objects (fill, blit, image from the CPU, mono expansion), the cursor. `NTWOD` against `tests/hal/sw2d.c` | `NTWOD` pixel-exact on the P3 |
| **T2** | 3D: the 3D surfaces, the DX5 textured triangle (then DX6's two textures), texture upload (swizzled) in the chip's formats, Z clear. `NTRI` draws the conformance scenes' triangles straight through it against OpenGL's rules (as `VTRI` does) | `NTRI` within DOS-GL's conformance tolerances (D16) on the P3 |
| **T3** | The TNT2 device on B1's interface | `DGL_DEVICE=nvidia` opens, clears and presents; GLOS's desktop on it (with GLOS's session) |
| **T4** | GL's TNT2 back end: state, textures, triangles, the gaps listed (the software renderer, B2, for what the chip can't do) | DOS-GL's conformance on the P3 against OSMesa; GLOS's screensavers; Fifth Wheel and the ports on the P3 |
| **T5** | Glide's TNT2 back end (the owner wants it, as V5 for the ViRGE) | The Glide conformance suite with any approximations listed; GTA and Screamer Rally replays with stated tolerances |
| **T6** | Docs and the PRDs | The owner's review |

**Before T0, a tick that needs no new code:** the VBE device's bench tier (B3, `gl/docs/backends.md`), DOS-GL's
software renderer full-screen through the TNT2's VBE BIOS and in a software GLOS window, on the P3.

**Tests in tiers:** the host for what can be checked there (the swizzle, the vertex and method encodings, the
2D reference); the P3 as the silicon tier for everything the chip does, through GLOS's SSH as on the other benches
(`tools/bench/run.py --pc bench-p3`). With no emulator, the Loop A tiers have no TNT2 cases, and a change to the TNT2
code is checked on the P3 before a merge; the merge tier's other cases still run as usual.

## The owner's answers (2026-11-19)

1. **Glide on the TNT2:** yes (T5), as for the ViRGE.
2. **An 86Box model of the NV5:** not now. Silicon only: every TNT2 change is checked on the P3; a model may be
   reconsidered once the driver works.
3. **The FIFO's feeding:** first programmed I/O; then (the same day, once the reference was read: X.org's nv driver
   feeds the NV4 family only through a command buffer, and its older programmed-I/O path was the Riva 128's) the
   reference's way: a command ring in the card's own video memory, the CPU writing commands there and moving the
   FIFO's put pointer. No AGP or system-memory DMA; AGP only if the P3 shows it matters.
