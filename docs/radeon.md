# The ATI Radeon 7000 / VE (RV100)

The owner's order (2026-11-12): the ViRGE/DX, the TNT2, the Rage 128 Pro, then the Radeon. The card went into the
P3 (bench B) on 2026-11-23, and the owner asked for a start that night. The branch is `radeon`, on the Rage 128's
(`r128`, itself on the ViRGE's `virge5`): the Rage 128's layer is the pattern, and much of it the ancestor.

## The references and their licences

Read for register offsets, sequences and packet layouts; all three carry MIT notices:

- **X.org's `xf86-video-ati` 6.14.6** (Copyright ATI and VA Linux): `radeon_reg.h` (every register), `radeon_accel.c`
  and `radeon_accelfuncs.c` (the 2D engine), `radeon_dri.c` (the command processor's set-up, the PCI GART),
  `radeon_exa_render.c` (a 3D state and vertices, by the command processor and by plain register writes).
- **Linux 2.6.29's DRM `radeon`** (Copyright Precision Insight, VA Linux, AMD): `radeon_cp.c` (microcode load, start,
  idle, stop, reset, the ring, the PCI GART), `radeon_state.c` (packets, the flip, texture uploads),
  `radeon_drv.h`.
- **Mesa 7.0.3's `radeon` DRI driver** (Copyright ATI and VA Linux): state, textures, the vertex layout without TCL
  (`radeon_swtcl.c`).

**The command processor's microcode** is `R100_cp_microcode` in Linux 2.6.29's `radeon_microcode.h`: 256 pairs,
under an MIT notice (Copyright 2007 Advanced Micro Devices), loaded on the R100, RV100, RV200, RS100 and RS200
alike. (linux-firmware's later `R100_cp.bin` is the same words under a binary-only licence: not that one.)
GPL code is not used. 86Box has no Radeon: the card is the only judge.

## What the references say (to be checked on the card)

- **The 2D engine is the Rage 128's** grown up (DP_GUI_MASTER_CNTL, DST_Y_X, the host-data blits): the Rage 128
  layer's `engine2d.c` is the starting point.
- **3D without the command processor:** X.org's EXA code draws through plain register writes too: the state's
  registers, then SE_VF_CNTL (the primitive and vertex count) and each vertex's words to SE_PORT_DATA0. So a first
  triangle needs no microcode (the Rage 128 could not). Each word is then a bus write, as the Rage 128's PIO.
- **The command processor (CP):** microcode by CP_ME_RAM_ADDR and DATAH/DATAL; CP_CSQ_CNTL picks the mode (off,
  PIO, a bus-master ring, with or without indirect buffers); the ring at CP_RB_BASE in the card's address space,
  its size in CP_RB_CNTL, the write index in CP_RB_WPTR, the read index also written by the chip into memory
  (CP_RB_RPTR_ADDR, a bus address) with the scratch registers behind it (SCRATCH_ADDR). **A PCI GART of the chip's
  own** (AIC_CNTL's translate bit, AIC_PT_BASE a table of page addresses, AIC_LO_ADDR and AIC_HI_ADDR the range it
  answers for): the route the Rage 128's ring took from conventional memory.
- **Idle** (radeon_do_wait_for_idle): RBBM_STATUS's FIFO count at 64 and its active bit clear, then the destination
  cache flushed (RB3D_DSTCACHE_CTLSTAT, waited for). In the stream: the caches purged and WAIT_UNTIL's idle bits.
  **Reset** (radeon_do_engine_reset): RBBM_SOFT_RESET's CP, HI, SE, RE, PP, E2 and RB bits, the memory clocks
  forced on around it.
- **The chip:** three texture units; textures I8, AI88, RGB332, ARGB1555, RGB565, ARGB4444, ARGB8888 (and DXT);
  colour buffers 1555, 565, 4444, 8888; depth 16 and 24 bits (integer, and 24-bit floating) with stencil; a
  combiner a unit with add, subtract, signed add, blend and dot3 over the texel, the vertex colours, a constant and
  the unit before; vertex fog or a fog table, from depth or from either colour's alpha; flips in the stream
  (WAIT_UNTIL's CRTC_PFLIP), host-data blits for texels. The RV100 has no transform and lighting engine: none is
  wanted (DOS-GL and Glide send screen vertices).
- **An erratum to respect:** on the RV100, RS100 and RS200, 5 ms must pass after every PLL register access "or the
  chip could hang on a subsequent access" (X.org's RADEONPllErrataAfterData, CHIP_ERRATA_PLL_DELAY).

## What RD0 found (the P3, 2026-11-23, `DPROBE`)

`tests/radeon/dprobe.c`, reads only (the clock index put back, 5 ms after each PLL access).

- **PCI 1002:5159** (RV100 QY), revision 00, subsystem 1787:0F02, on the AGP bus (01:00.0): frame buffer window
  d0000000 (64 MB, prefetchable), I/O cc00, registers dfef0000 (64 KB), ROM dfec0000; AGP 2.0 (status 2f000203:
  1x and 2x, side-band addressing), not enabled.
- **64 MB of DDR** (CONFIG_MEMSIZE 04000000; MEM_CNTL 00002e00, MEM_SDRAM_MODE_REG 50320032); MC_FB_LOCATION
  ffff0000, MC_AGP_LOCATION 003fffc0, DISPLAY_BASE_ADDR 0; AIC_CNTL 00000002; BUS_CNTL 5133a3b0 (bus mastering
  not disabled).
- **The engine idle, the CP off:** RBBM_STATUS 00000140 (64 FIFO entries free, not active), CP_CSQ_CNTL 0,
  CP_CSQ_STAT 00008080, RB3D_DSTCACHE_CTLSTAT 0.
- **The BIOS:** "CONNECT 3D RV100 DDR BIOS", 64 KB, ATI's signature; VBE 2.0, OEM "ATI RADEON III", product
  "R100", 64 MB, 56 modes: 320x200 to at least 640x480 at 8, 15, 16, 24 and 32 bits with the linear frame buffer at
  d0000000 (the list's higher modes in the job's log).
- **PLLs** (15 read, the chip answering after each): PPLL_REF_DIV 3c, PPLL_DIV_0-3 0007029f, 000702f3, 000301c0,
  000301f7, M_SPLL_REF_FB_DIV 014a4a0c, MCLK_CNTL 0a350012.

## RD1: the register layer and the 2D engine (2026-11-24)

The plan (RD1 to RD7) was approved on 2026-11-23. `hal/include/radeon/`, `hal/src/radeon/{chip,engine2d,cursor}.c`,
made from the Rage 128's layer.

- **The 2D engine's registers are the Rage 128's at the same offsets** (66 of the 66 names the two headers share
  have equal values). What differs: the status (RBBM_STATUS: 64 FIFO entries, bit 31 active), the reset
  (RBBM_SOFT_RESET's engine bits and HOST_PATH_CNTL's, X.org's RADEONEngineReset without its PLL accesses), the
  caches (RB3D_DSTCACHE_CTLSTAT and the 2D engine's RB2D_DSTCACHE_CTLSTAT; DSTCACHE_CTLSTAT and WAIT_UNTIL's
  2D-idle-and-clean in the queue before each operation changes the 2D state, as X.org's set-ups do), and the
  pitch-and-offset word: the pitch in 64-byte units at bit 22, the offset in 1 KB units from the frame buffer's
  place in the chip's own address space (MC_FB_LOCATION's start: 0 here). So surfaces' pitches are multiples of 64
  bytes; what is below 1 KB of an offset goes into x.
- **`DTWOD`** (RTWOD's twin, against `tests/hal/sw2d.c`): at 16 bits with 20 mixed operations every case byte-exact
  first time (fills, copies, copies between surfaces, colour expansion, images). The full run fails a few cases by
  a few pixels, and every one of those traces to the card's memory, below.

### This card's memory is faulty (the P3's RV100, 2026-11-24)

`DMEM` (`tests/radeon/dmem.c`): the BIOS's 640x480x16 mode and nothing else (no engine set-up, no reset; after a
fresh `glos reboot` too), a pattern written through the frame buffer window and read back.

- **Megabytes 2 to 15 and 34 to 47 of the 64 read back wrong:** 8% of the dwords in megabyte 2, rising to 24%, then
  18% to megabyte 15; the same again from 34 to 47. Megabytes 0-1, 16-33 and 48-63: none wrong in two whole
  passes, and none over 32 seconds. Stable from read to read: not decay.
- **Only 8 data bits are ever wrong:** bits 18, 19, 21, 22 and 24 to 27 of every second dword (mask 0f6c0000 of the
  even dwords; the odd ones never). One value everywhere (FFFFFFFF, 0, AAAA5555) reads back right.
- **Those bits come from 128 KB further on:** of 60 wrong dwords sampled, all 60 hold, in those 8 bits, what was
  written 32,768 dwords later. Two addresses 128 KB apart share the cells for those bits: an address line to the
  memory chip behind them that doesn't reach it (or a fault inside the chip). No register setting does that to 8
  bits of 64.
- **The chip's own engine sees it too:** a bad megabyte copied to a clean one by the 2D engine carries the same wrong
  dwords; clean data copied into a bad megabyte comes back wrong in the same places.
- **And a little of it below 1 MB under repeated writes:** DTWOD's remaining failures are the same 2 to 9 pixels
  each run (8 bits: the screen at 505-507, 274-280; 16 bits: at 410-411, 241-257), bits lost, in memory (read
  again four ways: the same), 128 KB apart from each other.
- **So:** a hardware fault on this card, there from power-on, nothing of the layer's. In Windows it would show
  as wrong pixels in textures and in high-resolution or deep-colour desktops (640x480 at 16 bits lives below 1 MB).

## Next

RD1's rest (DFLIP watched, the cursor with the device), then RD2: the owner's word first on this card's memory.

## RD2, first part: triangles by plain register writes (2026-11-24)

`hal/src/radeon/tri.c` writes the 3D state's registers when they change and sends each triangle as `SE_VF_CNTL`
followed by its vertices' words to `SE_PORT_DATA0`. There is no command processor and no microcode in this path.

- **The state's first values** are Mesa's (`radeon_state_init.c`), with vertices in window coordinates as X.org's
  EXA code sends them (`SE_COORD_FMT` = x, y and z premultiplied, the fourth coordinate 1/w).
- **Vertex rounding:** Mesa's eighths of a pixel, truncated, moved DTRI0's edges (94 pixels of coverage, 56 of depth
  order). Sixteenths, rounded (`ROUND_MODE_ROUND | ROUND_PREC_16TH_PIX`), brought that to about 25 and 5.
- **Pixel centres** are at halves (`VTX_PIX_CENTER_OGL`): 18 to 37 pixels differ from the reference with centres at
  halves, about 610 with centres at wholes.
- **The 2D and 3D engines take turns:** a `WAIT_UNTIL` for the other engine idle and clean when the kind of drawing
  changes (X.org's `RADEON_SWITCH_TO_2D` and `_3D`).

**DTRI0 on the P3** (three Gouraud triangles, Z16, LESS; three runs): 999 pixels in 1,000 within 8 of 255 of the
reference, the mean error 2.2. Three to seven pixels a frame are far off: each lacks one of its two bytes, at
places that repeat from run to run (near 340,322 and 358,297). That is the card's memory fault, not the layer; the
test lists them (`DTRI0-PIX`) and judges the colours by the 999th pixel in 1,000.

### The scenes: DTRI (2026-11-24)

`DTRI` is RTRI's scenes and reference (OpenGL's rules worked out in the test) through this path. On the P3 all 13
pass on two seeds: random, mesh and zbuf with no pixel of coverage off; blend; and nine textured cases (nearest,
linear, perspective, mipmapped, modulated, 8888, blended by the texel's alpha, fogged), each with 0 to 83 pixels
off of 35,000 to 81,000. What it settled:

- **Perspective needs `TXFORMAT`'s `PERSPECTIVE_ENABLE`** (bit 31). Without it a unit maps its texture affinely
  whatever the vertices' 1/w say (37,966 of 41,566 pixels off). `radeon_3d_init` sets it on every unit.
- **The vertex format that works:** x and y in window coordinates, z in [0, 1], the fourth coordinate 1/w
  (`SE_COORD_FMT` = `XY_PRE_MULT_1_OVER_W0 | Z_PRE_MULT_1_OVER_W0`), s and t as OpenGL's: the chip multiplies them by
  1/w and divides at each pixel. Mesa never uses this combination with textures (it sends unprojected coordinates
  and lets the chip divide), so this was not known from the sources.
- **Mipmap levels in memory:** one after another from `PP_TXOFFSET`, each starting on a 32-byte boundary, a level
  narrower than 32 bytes with its rows padded to 32 (Mesa's `radeonSetTexImages`). Each level alone matched.
- **Which level the chip takes** (`DMIP`: one-colour levels, footprints swept by scale and angle): the largest single
  derivative of the four (not OpenGL's length of the longer axis), with the level changing at 1.5 times a power of
  two. With that rule in the reference, tex-mip is 15 to 36 pixels off of about 47,000; with OpenGL's, 2,246 to
  10,939. The Rage 128 used the same derivative and switched at 1.41.
- **The combiner** computes A x B + C: the texel alone is C = texel; modulate is A = texel, B = the vertex's colour.
- **Fog** is the specular colour's alpha (255: none) with `PP_FOG_COLOR`'s `FOG_VERTEX | FOG_USE_SPEC_ALPHA`.
- **Textures were written by the CPU** with the engine idle, then `radeon_vram_written`; no texture cache needed a
  flush between textures at the same address.

### 32 bits, the stencil, the alpha test and three units: DTRI32 (2026-11-24)

`DTRI32` draws to ARGB8888 with a Z24S8 buffer. All its lines pass on the P3, twice:

- **Coverage is exact** against the top-left rule (58,057 pixels, none outside, none missing), ties included: a
  pixel centre exactly on a right edge is not drawn. (RTRI32's reference had the tie rule the other way round; its
  scene has 24 such pixels, which is how this showed.)
- **Z24S8:** the depth in bits 23-0, the stencil in bits 31-24, as on the Rage 128.
- **The stencil** (`RB3D_CNTL`'s `STENCIL_ENABLE`, the test and operations in `RB3D_ZSTENCILCNTL`, the reference
  and masks in `RB3D_STENCILREFMASK`): a triangle wrote 5, a quad with EQUAL drew only there.
- **The alpha test** (`PP_CNTL`'s `ALPHA_TEST_ENABLE`, the function and reference in `PP_MISC`): GEQUAL 128 along
  an alpha ramp cut at alpha 129.
- **Three texture units** multiplied together gave the product to the last bit; the units' coordinates follow one
  another in the vertex (`SE_VTX_FMT`'s ST0, ST1, ST2), each unit's `TXFORMAT` routed to its own.

RD2 is complete: `DTRI0`, `DTRI`, `DTRI32` and `DMIP` pass on the P3.

## RD3: the command processor and its ring (2026-11-24)

`hal/src/radeon/cp.c` starts the chip's command processor (CP) fetching a ring in system memory, and
`hal/src/radeon/cp_ucode.c` holds its microcode (`R100_cp_microcode` of Linux 2.6.29's `radeon_microcode.h`, under
that file's MIT notice). It started at the first attempt on the P3, and `DTRI ring` draws all 13 scenes through it
with the same pixel counts as by register writes.

- **The memory map first.** The BIOS leaves `MC_FB_LOCATION` at ffff0000: the frame buffer claims every address of
  the chip's own address space, so nothing could be fetched from outside it. Its top is lowered to 03ff0000 (the
  frame buffer's 64 MB), X.org's way: only when it must change, with the engine idle, the display's memory requests
  stopped (`CRTC_DISPLAY_DIS`, `CRTC_DISP_REQ_EN_B`) and `MC_STATUS` idle, then the engine reset and the display's
  registers put back. It is left lowered at the end, as every driver leaves it.
- **The PCI GART.** A page of 1,024 entries (`AIC_PT_BASE`), each a page's physical address, covers 4 MB of the
  chip's address space from 04000000 (`AIC_LO_ADDR`, `AIC_HI_ADDR`), right after the frame buffer; translation is
  `AIC_CNTL` bit 0. The ring is the range's first pages; entries past it point at the ring's first page.
- **The ring** (64 KB by default) and the table are in conventional memory, where linear addresses are physical.
  `CP_RB_BASE`, `CP_RB_CNTL` (its size, with `RB_NO_UPDATE`), `CP_RB_WPTR`; the chip started with `CP_CSQ_CNTL` =
  `CSQ_PRIBM_INDBM`.
- **The chip writes nothing to system memory:** the read index is read from `CP_RB_RPTR` and the scratch
  registers' copy-out is masked off (`SCRATCH_UMSK` 0).
- **A first fetch is checked** (sixteen no-ops within 50 ms). On failure the CP is stopped, the engine reset, the
  GART and bus-master bits put back, and drawing stays on plain register writes.
- **While it runs,** every drawing-engine register write is a type-0 packet (`radeon_out`), a triangle is a
  `3D_DRAW_IMMD` packet (the vertex format, the control word, the vertices), and `radeon_sync` purges the caches in
  the stream and waits for the ring fetched, the FIFO empty and the engine not active.

What the first start read on the P3: `AIC_CNTL` 2 before, `CP_RB_RPTR` 0, `MC_STATUS` 7 with the display's requests
off, `RBBM_STATUS` 140 (64 FIFO entries free, not active) before and after the first fetch.

**2D through the ring** (`DTWOD 16 ring`): the same results as by register writes (the same four stray pixels of
the card's in `mixed-16`), the host-data operations as type-0 packets to the `HOST_DATA` registers.

**Texels through the stream** (`radeon_upload`, a `CNTL_HOSTDATA_BLT` packet as X.org's `RADEONHostDataBlit`): the
destination is taken as an 8-bit surface 64 bytes wide, so a level's bytes land as they are whatever its format,
with no engine sync and in order with the drawing around them. `DTRI ring` uploads every texture this way: all 13
scenes pass. A mode set stops the command processor first (`radeon_set_mode`, `radeon_text_mode`).

**Flips in the stream** (`radeon_flip_queue`: the new start, `WAIT_UNTIL` = `WAIT_CRTC_PFLIP`, a sequence number
into `GUI_SCRATCH_REG0`). `DFLIP ring` on the P3: with the wait a frame lasts 16,495 us (one 60 Hz refresh; 182
flips in 3 s, every one seen); without it 553 us.

- **When the display takes a new start was measured** (`CRTC_OFFSET`'s pending bit 30, writes 0, 3, 8 and 13 ms
  into a frame): with `CRTC_OFFSET_CNTL`'s `FLIP_CNTL` clear, as the BIOS leaves it, once a frame at the end of
  the vertical blank (pending 1.4, 15.1, 10.1 and 5.1 ms); with it set, at the next scan line (6 to 31 us). The
  DRM sets the bit for page flipping; on this chip that is the tearing kind. The layer leaves it clear, and
  `radeon_flip_at_line(1)` sets it for a swap without the vertical sync.
- **The scratch register keeps its value** across programs and mode sets: a user of the sequence number writes 0
  first, in the stream.

Still to do in RD3: the override file and the cycles a word (`DPIO`), with the device (RD4).

## RD4: the device (2026-11-24)

`hal/src/rg/radeon.c` puts the layer behind the device table (`rg_radeon_device`, after the Rage 128's in the
list), made from the Rage 128's device.

- **Open:** the BIOS's mode (16 or 32 bits), a requested pitch (Glide's 1,024 pixels: multiples of 8 pixels and 64
  bytes), the command processor from a 64 KB ring (plain register writes if it doesn't start, or with
  `DGL_RADEON_RING=0`), colour buffers, a depth buffer (Z16, or Z24S8 with 32-bit colour) and the heap.
- **Swap:** a flip in the stream with the ring (the display waited for when vsync is asked; one flip in flight);
  without vsync the start is taken at the next scan line (`radeon_flip_at_line`).
- **The microcode's override:** `R100_CP.BIN` beside the program (linux-firmware's `radeon/R100_cp.bin` as it is:
  512 big-endian dwords, each entry's high word first). The embedded table is used without it.
- **`DGL_RADEON_VRAM=A-B`** (megabytes; `rg_radeon_vram_mb` for programs): the device keeps everything inside that
  part of the card's memory and reports its size as the card's. For the P3's faulty card: `16-33`.

`RGDEV dev=radeon` on the P3 with `DGL_RADEON_VRAM=16-33`: every line passes at 16 bits, at the mode's pitch and
at 1,024 pixels, through the ring. (RGDEV's reference is 16-bit: its `bpp=32` is not a test of a 32-bit device;
`DTWOD 32` covers the 2D engine there, and passes but for the card's one or two lost bytes a case.)

## RD5: DOS-GL's back end (2026-11-24)

`gl/src/backend/radeon/backend.c`, made from the Rage 128's, on the Radeon device and layer.

- **The texture environments** are on the chip's combiner after Mesa's `radeonUpdateTextureEnv`: every
  `GL_COMBINE_ARB` function (replace, modulate, add, add signed, subtract, interpolate) with any of its sources and
  operands and a scale of 1, 2 or 4 has its own form, and the classic environments are their combine equivalents
  by the texture's family. Nothing is approximated there (the Rage 128's combiner had one function a unit).
- **Two texture units** of GL's on the chip's first two (the chip has a third). GL's second alone is drawn by the
  chip's first with the second's coordinates.
- **Textures** go through the command stream (`radeon_upload`) into the heap, each level after the last with rows
  padded to 32 bytes; `glTexSubImage2D` on a single-level texture sends the rectangle's rows again in place. To
  2,048 texels a side.
- **Trilinear filtering** is the chip's own (`LINEAR_MIP_LINEAR`).

Two things the first runs on the P3 found:

- **The Rage 128's probe took any ATI display card**, and its device is before the Radeon's in the list: DOS-GL
  drove the Radeon as a Rage 128 and the first test hung. `r128_find` now takes the Rage 128's IDs only.
- **The chip keeps texels it has read until a unit's texture registers are written again**, as the G400 does: a
  16 x 16 lightmap's rectangles updated in place never showed (t18, t32), because the layer writes a register only
  when its value changes. `radeon_3d_tex_written` (called by `radeon_upload` and after the CPU's writes) has the
  units' registers written again at the next primitive. `radeon_upload` also flushes the pixel cache after its
  blit, as the DRM does.

**Conformance on the P3** (`DGL_RADEON_VRAM=16-33`, through the ring): 33 of 35 at the first whole run, the two
texture-update tests failing; with the fix above those pass.

**GLQuake on the P3** (Pentium III, `timedemo demo1`, no vertical sync, the ring, megabytes 16-33), frames a second,
beside the other cards that have been in the same PC:

| | 640x480 | 640x480 `-mtex` | 320x200 | 320x200 `-mtex` |
|---|---|---|---|---|
| Radeon 7000 (RV100), first run | 80.6 | 87.8 | 103.8 | 97.9 |
| Rage 128 Pro | 62.8 | 74.4 | 105.7 | 102.2 |

At 320x200 the processor sets the pace on both; at 640x480 the Radeon is the faster chip. Nothing here has been
tuned yet (the Rage 128's figures are after its tuning).

## RD6: Glide's back end (2026-11-24)

`glide/src/backend/radeon/radeon.c`, made from the Rage 128's. What differs is the combine: the Rage 128 has one
function a unit over the vertex colour and the texel, so its back end works most of a combine out at the vertices.
The Radeon's units take the texel, the vertex's colour and alpha, a factor colour and the unit before, each or its
complement, and compute A x B + C, A x B - C or a blend. So with a texture the Voodoo's combines run on the chip:

- Glide's iterated colour and alpha are the vertex's; its constant colour is the units' factor colour
  (`PP_TFACTOR`); its texel is the first unit's.
- One unit: zero, local, local alpha, `f x other`, `f x other + local`, `f x other + local alpha`,
  `f x other + (1 - f) x local` (the blend), `(1 - f) x local`.
- Two units: `f x (other - local)` (the difference first, never below 0 either way), `local alpha - f x local`,
  and `f x (other - local) + local alpha` (approximated where other is less than local: said once).
- A unit more for an inverted result, and one for chroma key's alpha (the keyed texels' alpha 0 multiplied in when
  the alpha combine doesn't take the texel's).
- Every unit a combine uses has the texture enabled, all reading the vertex's one pair of coordinates.
- Without a texture the combine is worked out at the vertices, as on the other cards.

The core gained two small things for it: a back end's shortest texture row (`tex_min_w`: 16 texels here, the
chip's 32 bytes; 8 for the others as before), and the setting `MGAGLIDE radeon_vram=A-B` (megabytes, as
`DGL_RADEON_VRAM`).

**Conformance on the P3** (`MGAGLIDE radeon_vram=16-33`, through the ring): 24 of 27 at the back end's first run on
the card, then 26 with what follows; the one left is t22, the gamma test, which fails on every real card (the
frame read back has no DAC ramp in it).

- **t13, the combines: every cell exact,** the first card of which that is so (the others approximate cells 12 and
  13). Cell 13 showed that the runtime's own `GR_COLORCOMBINE_CCRGB_BLEND_ITRGB_ON_TEXALPHA` had its local and
  other colours the wrong way round against the Voodoo's frame (the constant colour belongs where the texel's
  alpha is 0): corrected in `glide/src/tex/texstate.c`, for every card.
- **t04, the edges: 0.08% of pixels differ** from the Voodoo's. The chip rounds vertices to sixteenths of a pixel,
  Glide's own grid, and applies an exact top-left rule to a centre on an edge; the 64th of a pixel that brings the
  Rage 128 and the TNT2 into line never reaches it. Classed in the manifest (`edge`), as the ViRGE's and the
  WARP's own edge rules are.

**DOS-GL's whole suite again** after the texture-register fix: 35 of 35.

**The games' replays on the P3** (GLPLAY with the recorded call traces, the frames against the emulated Voodoo's at
40 levels and 5% of pixels, as for the Rage 128): GTA's frames 60, 150, 240 and 295 with no pixel past the
tolerance (the worst 36 levels); Screamer Rally's 60, 150, 200 and 240 with at most 0.054% past it. Every swap a
flip in the command stream (295 and 240 queued), no engine time-out, no approximation said.

**The other cards after the core's changes** (the preset's correction, `tex_min_w`, the back ends' tables): Glide's
conformance on the emulated G100, G200, G400 and G450 in Loop A, 27 of 27 on each, and on the emulated ViRGE/DX's
two boards, 27 of 27 on each; the host tier's 14 steps pass. (The TNT2 and the Rage 128 have no emulated card:
theirs wait for a bench.)

Still owed, with someone watching the P3: the games live, DFLIP's phases, the hardware cursor.

## Write-combining on the frame buffer (2026-11-24)

GLOS leaves this card's frame buffer uncached (its `write_combining = auto` list didn't have it). `DWC`
(`tests/radeon/dwc.c`) times the CPU's writes there; on the P3, as GLOS has it and after `MTRR LFB ON`:

| | Uncached | Write-combining |
|---|---|---|
| Dwords, 2 MB | 13 MB/s | 74 MB/s |
| 16-bit stores, 2 MB (a texture's, the LFB's) | 6 MB/s | 75 MB/s |
| A 640x480 16-bit frame copied in | 47.8 ms | 12.2 ms |
| Read back, 2 MB | 13 MB/s | 5 MB/s |

With it on everything still holds: DOS-GL's conformance 35 of 35, Glide's 26 of 27 (t22 as without it), DTWOD 9 of 9,
DTRI's 13 scenes with textures written by the CPU, and a block written by the CPU then copied by the engine at once
(`radeon_vram_written`'s locked instruction and read-back put the combining buffers out first). GLQuake is
unchanged (80.7 and 87.5): its texels go through the ring, which is system memory. The chip's registers are in a
BAR of their own (dfef0000), outside the frame buffer's, so the range can be combining whole. GLOS has the figures
for its list; the range `MTRR LFB ON` set was 32 MB of the card's 64.

The P3 was on GLOS main 2faa9e3 for this (updated that morning): the layer's scenes, both suites and GLQuake as
on the build before.

GLOS then put the card in its `write_combining = auto` list with a 64 MB range (GLOS main a39561b): on the P3 the
range comes on by itself (`GLOS-MTRR wc on var=2 base=d0000000 bytes=4000000`), DWC shows the combining figures with
nothing set by hand, and the layer's scenes, DOS-GL's t01, t14, t18 and t32, Glide's t13, t17 and t21 and GLQuake
(80.7, 87.7, 103.8, 97.6) are as before.

## The Radeon 7500 LE (RV200) in the P3 (2026-11-24)

The owner swapped the P3's 7000 for a Radeon 7500 LE the same day.

- **DPROBE:** `1002:5157` (RV200 QW), revision 00, AGP; the frame buffer at d0000000 (64 MB), the registers in their
  own BAR at dfef0000; 64 MB of DDR; VBE 2.0, 56 modes, "ATI RADEON 7500". Its BIOS leaves `MC_FB_LOCATION` at
  1fff0000 (512 MB, where the 7000's had ffff0000) and an AGP range at 20000000; the command processor's set-up
  lowers the first as before. The probe now reads the PLL with the RV200's two dummy reads as well as the 5 ms.
- **Its memory is sound:** DMEM over all 64 MB (a pattern, all ones, all zeros; 32 MB held for 16 s): nothing
  wrong. No `DGL_RADEON_VRAM` window; DTWOD's stray pixels are gone (22 of 22, 25 of 25 through the ring), which
  confirms they were the 7000's memory.
- **The layer as on the 7000:** DTRI0, DTRI's 13 scenes by register writes and through the ring, DTRI32, the same
  mipmap rule (DMIP), RGDEV at both pitches. Its transform engine is bypassed per primitive (`SE_CNTL_STATUS` 0 and
  no TCL bit in `SE_VF_CNTL`), as X.org does on this chip.
- **The depth buffer is tiled, always.** Chips with a transform engine (this one and the first Radeon) keep it in
  tiles (32 by 16 at 16 bits, 16 by 16 at 32: Mesa's `radeon_mba_z16` and `_z32`); the 7000 keeps it linear (Mesa's
  `depthHasSurface`, X.org's `RADEONChangeSurfaces`). Glide's t06 and t18, which read and write the depth buffer
  through the LFB, failed. Now, where `RADEON_TILED_Z` is set:
  - the device pads the depth buffer to whole tiles (its pitch to 32 pixels, its rows to 16) and sets a surface
    over it (`SURFACE0_INFO` = the pitch in 16-byte units and the depth tiling, the bounds 1 KB aligned), so the
    CPU's reads and writes there are translated and it sees the buffer linear; the surface goes at close, and at a
    mode set or text mode. A program GLOS ends by force runs no close: GLOS's DPROBE check on the P3 (2026-11-24,
    GLOS 596d9c6) read surface 0 left as `info=00030050 lower=0012c000 upper=001c1fff` after TEXCUBE was killed,
    and cleared (`info=00000000`) after GLOS's own mode set, which resets SURFACE0 first. DPROBE prints the eight
    surfaces (`DPROBE-SURF`), reading only;
  - depth clears go by the 3D engine (`radeon_3d_depth_clear`: a quad, the colour writes off, the depth test always
    passing, the stencil replaced or kept), since the 2D engine would write the tiles as if linear.
- **On the P3:** DOS-GL's conformance 35 of 35; Glide's 26 of 27 (t22, gamma); GLQuake 89.3 and 91.5 fps at 640x480,
  103.3 and 98.3 at 320x200 (the 7000's: 80.7, 87.7, 103.8, 97.6).
- **Write-combining** (`MTRR LFB ON` by hand: GLOS's list didn't have the card yet): DWC as on the 7000, 16-bit
  stores 74 MB/s, a frame copied in 12.3 ms, the checks clean; given to GLOS for its list.

## The rest of the family: the RV200 (Radeon 7500) and the first Radeon (R100)

A Radeon 7500 LE (RV200) is to follow this card. What the references say differs, gathered here so it isn't
researched twice. Only the RV100 has been on a bench; the rest of this section is from the sources.

| | RV100 (7000 / VE) | RV200 (7500) | R100 (Radeon / 7200) |
|---|---|---|---|
| PCI IDs (desktop) | 5159, 515A | 5157, 5158 | 5144-5147 |
| Transform and lighting engine | no | yes | yes |
| Hierarchical Z, Z compression, fast Z clear | no | yes | yes |
| PLL erratum | 5 ms after each data access | two dummy reads after each index write | none listed |
| Stencil | no fault listed | no fault listed | a fault in some operations (Mesa falls back) |
| CP microcode | `R100_cp_microcode` | the same | the same |
| Texture units | 3 | 3 | 3 |

- **The layer already knows them:** `radeon_find` takes the eight desktop IDs, and `radeon.flags` carries
  `RADEON_HAS_TCL`, `RADEON_HAS_HIERZ`, `RADEON_PLL_DELAY`, `RADEON_PLL_DUMMYREADS` and `RADEON_BROKEN_STENCIL`.
  `radeon_pll_rd` applies the right erratum.
- **`SE_CNTL_STATUS`:** a chip with the engine gets 0, one without gets `TCL_BYPASS` (Mesa and X.org agree).
  Vertices the CPU transformed go the same way on both: `SE_VF_CNTL` without its TCL bit.
- **Hardware transform and lighting** (Mesa's `radeon_tcl.c`, `radeon_maos_verts.c`, `radeon_state.c`):
  - a primitive asks for it with `RADEON_CP_VC_CNTL_TCL_ENABLE` in its `SE_VF_CNTL` word;
  - the matrices, lights, materials, texture-coordinate generation and clip planes are vectors and scalars loaded
    through `SE_TCL_VECTOR_INDX_REG` (0x2200) and `SE_TCL_SCALAR_INDX_REG` (0x2208) and their data registers;
  - `SE_TCL_OUTPUT_VTX_FMT` (0x2254) says what the engine passes on to the rasteriser;
  - vertices come from buffers the chip reads itself (`3D_LOAD_VBPNTR`, then `3D_RNDR_GEN_INDX_PRIM` with indices),
    so they need memory the chip can fetch: the GART range RD3 sets up for the ring.
- **Hierarchical Z** is `RB3D_ZSTENCILCNTL`'s `Z_HIERARCHY_ENABLE` (bit 8) and `Z_COMPRESSION_ENABLE` (bit 28), with
  the DRM's clear path (`radeon_state.c`'s `radeon_cp_dispatch_clear`) initialising the hierarchy.
- **X.org's power code** forces the RV200's `SCLK_MORE_CNTL` clocks on. That is a PLL write, and this layer makes
  none: the BIOS's setting is kept unless the card shows a need.
- **What all three share beyond what DOS-GL uses today** (register fields in the DRM's `radeon_drv.h` and Mesa's
  `radeon_texstate.c`): anisotropic filtering to 16:1 and a level bias (`PP_TXFILTER`), DXT1, DXT3 and DXT5
  textures (`TXFORMAT` 12, 14, 15), cube maps (`PP_CUBIC_FACES_0-2` at 0x1D24), textures to 2048 a side, and a
  combiner per unit with add, subtract, signed add, blend, dot3 and a scale of 2 or 4.

## The R200 family: the P3's Radeon 9200 (RV280)

The P3 (bench B) has had a Radeon 9200 since 2026-12-04: 1002:5961 rev 01, an RV280 of the R200 family, with its
second function 5941. The R200 keeps the R100's 2D engine, CRTC, cursor, memory controller, CP ring, PCI GART and
engine reset, and adds its own CP microcode, depth tile codes and a new 3D engine: six texture units, 16 combiner
stages, and vertices described by SE_VTX_FMT_0/1. The plan is R2-0 to R2-6. The research notes, MIT sources only,
are in `~/bench-archive/radeon-src/notes/r200.md`.

### R2-0: DPROBE (the P3, 2026-12-04)

- **The card:** subsystem 2002:1002, BIOS "RADEON 9200 133-ASA0621-204", 128 MB, apertures at d0000000 and c8000000,
  registers at dfef0000. MC_FB_LOCATION is 1fff0000; AGP 2.0 is offered but left off (PCI bus mastering through the
  GART, as the 7500's). RBBM_STATUS reads 00000140 (idle) and the CP is off. DMEM over all 128 MB: clean.
- **Clocks** (PLL): SCLK_CNTL 0x00007FFA has no FORCE bit set. The BIOS leaves every block dynamically clocked, the CP
  included, with DYN_STOP_LAT at its maximum. CLK_PWRMGT_CNTL reads 0x00011100, SCLK_MORE_CNTL 0x000A0607 and
  MCLK_CNTL 0xFF3F1212. This matters for R2-2.

### R2-1: the layer and 2D by registers

- `RADEON_R200` with the RV280's IDs (5960-5965, 4C6E, 5C61, 5C63): tiled Z, no HiZ, no PLL errata. There is no
  `RADEON_HAS_TCL`: the R200's transform engine isn't the R100's (`tcl.c`).
- The depth surface uses the R200's tile codes (DEPTH_32BPP 4, DEPTH_16BPP 5, against the R100's 2 and 3).
- **DTWOD** passes byte-exact at 8, 16 and 32 bits.

### R2-2: the command processor

- **Microcode:** the R200's own table, `R200_cp_microcode` from Linux 2.6.29's radeon_microcode.h (MIT, AMD's notice).
  246 of its 256 words differ from the R100's. There is no override file (linux-firmware's isn't MIT). The first
  fetch works.
- **Colour expansion:** type-0 HOST_DATA register writes, the R100 path's, stopped the R200's CP. On the R200 ring it
  goes as CNTL_HOSTDATA_BLT packets (at most 4096 data dwords each, clipped to the rows' real width). Texture uploads
  already used that packet.
- **The intermittent stall:** at 32 bits through the ring, about 2 runs in 8-12 left the CP sitting at the 2D
  set-up's WAIT_UNTIL (2D idle and clean). RBBM_STATUS read 80010140 (only the command stream busy), with the read
  pointer just past the WAIT_UNTIL, always at the same place.
  - Neither a different wait nor the 3D cache's purge helped.
  - Removing the wait gave six clean runs, then run 7 wedged the P3's session past GLOS's kill hotkey, and the owner
    power-cycled it.
  - **The cause was dynamic clocking.** Linux's `r100_clock_startup` forces SCLK_CNTL's CP and VIP clocks on, plus
    both display clocks on the RV250/RV280 ("We need to force on some of the block"). X.org once did the same: "Some
    ASICs have bugs with dynamic-on feature". The layer now forces those four on while the R200's CP runs (0x0085FFFA)
    and puts SCLK_CNTL back at the stop.
  - With X.org's own set-up sequence restored (the 0x1714 flush and the WAIT_UNTIL), 27 runs in a row were clean:
    12 at 32 bits and 15 at all three depths.
- **A stuck ring** at the stop now gets the hard recovery (bus mastering off, the engines and the CP held), not the
  brief reset. `radeon_text_mode` makes no BIOS mode set while the engine stays dead (the BIOS's register writes into
  a full FIFO hold the bus: the 7500, 2026-11-25). DTWOD stops at the first stall with the engine's state, the ring
  around the read pointer and SCLK_CNTL, then recovers.
- **RGDEV** at 16 bits: 8 of 8. At 32 bits its draw and swap fail, as they do on every card: RGDEV's own model is
  16-bit only (the TNT1 fails with the same numbers).
- **DFLIP:** 479 frames in each phase at 60 Hz, no missed retraces. **DCURSOR** ran too. The owner watched both:
  right.

### R2-3: 3D through the R100's words (`r200tri.c`)

- **The approach:** the plan had separate R200 back ends. Instead, on an R200 `tri.c` hands `radeon_3d`'s R100 words to
  `r200tri.c`, which turns them into the R200's registers at each emit. The R100 probes, and DOS-GL's and Glide's
  R100 back ends, then run on the RV280 as they are. R200-only abilities (six units, more stages, exact Glide
  combines) can be added as extensions later.
- **Why the translation is exact:** Mesa 7.11's r200 driver builds its stages from GL's texture environments argument
  for argument as its radeon driver builds the R100's units (r200_texstate.c against radeon_texstate.c). The source
  codes are the same (texture n is register Rn), and the ops map as follows:

| R100 op | R200 stage |
|---|---|
| ADD | MADD |
| SUBTRACT | MADD, C negated |
| ADDSIGNED | MADD, C biased |
| BLEND | LERP (same slots) |
| DOT3 | DOT3 with A and B biased and scaled; the R100's ×4 is the R200's ×1 |

- **The stages:** each stage writes R3 or R4 in turn, and the last writes R0 (the result). "Current" is the stage
  before's register, or the vertex's colour at the first stage. TFACTOR_SEL is the unit.
- **The units:** filters, anisotropy, wraps and levels sit at the R100's bits. The R100's LOD bias (a 128th of a level)
  goes into TXFORMAT_X as Mesa's r200 writes it (0x08000000 a level, plus its 0x00600000 correction). A cube map's
  faces move from the R100's arrangement (faces 0-4 in CUBIC_OFFSET, face 5 in TXOFFSET) to the R200's (face 0 in
  TXOFFSET, faces 1-5 in CUBIC_OFFSET_F1-F5).
- **Vertices:** homogeneous, (x·w, y·w, z·w, w), with the vertex engine dividing (VTE W0_FMT). This is the X550's
  lesson (window coordinates with 1/w drew perspective wrong there) and Mesa's r200 software path with textures.
  Without 1/w they are window coordinates with W forced to one. RE_CNTL's PERSPECTIVE bit is always on, as in Mesa.
  Through the ring they go in 3D_DRAW_IMMD_2 packets (no format dword); by registers, as SE_VF_CNTL with
  WALK_DATA (no R100 mode bit), then SE_PORT_DATA0. SE_TCL_STATE_FLUSH is written before every SE_VAP_CNTL.
- **What carried over unchanged:** PP_MISC (less the R100's shadow bits), fog, blending, depth and stencil, colour
  target, scissor and SE_CNTL (less bits 24-25). RB3D_CNTL loses ZBLOCK16 (the DRM sets it for the R100's microcode
  only). The packed vertex colour reads right as the R100's ARGB dword, with no colour-order bit.
- `hal/include/radeon/r200_reg.h` is Mesa 7.11.2's, vendored unchanged with its notice.
- **On the card:**
  - **DTRI0:** coverage exact, colours a mean of 2.24 off, depth right.
  - **DTRI:** all 14 cases (random, mesh, Z, blend, every texture case), by registers and through the ring.
  - **DTRI32:** Z24S8 with Z in bits 23-0 and stencil in 31-24, blend, stencil, alpha test, three units multiplied,
    and the blend form A·(1−C) + B·C.
  - **DMIP:** the level follows the largest single derivative, stepping at a footprint of 1.54 (rot45: 2.18).

### R2-4: DOS-GL's back end (the R100's, on the R200)

- **The R100 back end on the R200:** `backend_for` gives the R200 the R100 back end, and the layer translates its
  words. The R200 entries carry no `RADEON_HAS_TCL`, so the R100's transform engine (`tcl.c`) is never used there.
  GL_RENDERER says "Radeon 9200 (RV280)". The P3's bench card is "radeon" (the R100 class's tolerances).
- **Two translations fixed by conformance:**
  - **t42, cube maps:** the R200 reads a coordinate set's third component as q unless RE_CNTL's VTX_STQn_D3D bit is
    set for the unit (Mesa's set_re_cntl_d3d for cube and 3D textures). Without it the chip divided by r and drew
    one face.
  - **t38, DOT3_RGBA:** the R100's DOT_ALPHA_DONT_REPLICATE (bit 9) sits inside its alpha word's C argument (in
    X.org's header too), so the word can't say it. On the R200 the back end leaves that bit out and names its
    DOT3_RGBA units in `radeon_3d.dot_rgba`, which never reaches an R100. The layer sets R200_TXA_DOT_ALPHA there,
    with the alpha scaled as the colour, as Mesa does. The RV280 draws DOT3_RGBA's alpha right; the 7500 couldn't.
- **Conformance on the P3:**
  - **16 bits:** 49 of 49 (t34 runs on the software renderer only, as on every card).
  - **32 bits** (`SET CT_BPP=32`): 49 of 49. After the P3's cold start on 12-04 every GL program there stalled in its
    first frame file's last write: GLOS's IDE driver timing out, not the card. On GLOS's workaround kernel (main
    25ace7a5: BIOS disk calls after three timeouts) the whole suite passed.
- **A test killed with its ring running leaves the RV280's CP fetching from freed DOS memory:** GLOS's session-end
  guard doesn't know the RV280 yet. The next program's CP start resets it; GLOS adds the R200's IDs to its guard.

### R2-5: Glide's back end (the R100's, on the R200)

- Glide's R100 back end runs on the RV280 through the same translation; its probe refuses only the R300 family.
- **Conformance t13 (the combine matrix) had three wrong cells**, 8, 15 and 22. Each drew with the cell before's
  combine (cell 22 like cell 21, cell 8's DIFFUSE_ALPHA argument as nothing). `r200tri.c` sent only the registers
  that changed, so between those cells one word of a stage went alone. Mesa's r200 sends a stage's four words
  (TXCBLEND, TXCBLEND2, TXABLEND, TXABLEND2) and a unit's words as one atom. Sending them together whenever any of
  them changed fixed all three cells: t13 passes.
- **The whole suite** after GLOS's IDE fix (2026-12-05, P3 kernel main 25ace7a5 + kill-stack): 26 of 27, t22 needing
  a capture device as everywhere. DOS-GL's suite again with the change: 49 of 49 at 16 and at 32 bits (t33 and t45,
  the stencil, run).
- **The replays** (GLPLAY on the P3, against the G450's frames at tolerance 40, 5%):
  - GTA (frames 60, 150, 240, 295): every pixel within 40 (worst 36).
  - Screamer Rally (frames 60, 150, 250, 300): within, at most 0.22% of pixels beyond 40 (frame 250).
- **Timings on the P3** (2026-12-06, RetroGPU aacfb9c, GLOS's test kernel API 2.18; 640x480, vsync off):
  - GLQuake, demo1's timedemo (started from `ID1\AUTOEXEC.CFG`): 83.35 and 83.37 fps at 16 bits, 64.35 and 64.45
    at 32. That's below the Radeon 7500's 89-91 fps in the same PC, so the R200 path's state traffic is worth a look
    some day. (DOS's COPY of the pak on the P3 had one bit flipped, offset 0x1CCB01, which GLOS is looking at; one
    lump byte, no effect on timing.)
  - Fifth Wheel (FW main 93014f9, 3,000 autopilot frames): FW1 53.95 fps (its auto preset HIGH, 5,294 triangles a
    frame, p99 29.1 ms), FW1H 52.22 fps (5,487, p99 29.8 ms).

### The R200's transform engine (the R200 T&L plan, RT0 onwards, 2026-12-06)

- **Why:** the owner asked about the RV280 trailing the 7500 in the same P3, and the profile answered it (PROF=2,
  DGL_STATS=2, FW1).
  - About two thirds of the CPU's time goes to DOS-GL's own vertex transform and projection (about 321k vertices a
    second, about 500 cycles each). The R200's triangle set-up is about 10%; drains and swaps are small.
  - The 7500's FW1 74.9 was with its engine on. With `DGL_TNL=0` it's 65.1 (gl/docs/dx7.md), against the RV280's
    54.0.
  - The source facts for the R200's engine (Mesa 7.11's r200, the Linux DRM, MIT) are in
    `~/bench-archive/radeon-src/notes/r200-tcl.md`.
- **RT0, the window-space path:**
  - `r200_prim` packs a primitive's vertices straight into the ring (no copy: FW1 54.0 → 54.2).
  - Mesa's software-T&L vertex form was tried and dropped: x, y, z with 1/w as W, `XY_FMT | Z_FMT` and W0_FMT clear,
    no divide. It gave FW1 55.2 and conformance 49/49 at 32 bits, but at 16 bits t08 (the alpha test on an
    interpolated alpha) failed with 4.1% of pixels off, and passed with the homogeneous form on the same build.
- **RT1, the engine behind `tcl.c`'s API (`hal/src/radeon/r200tcl.c`):**
  - The R100's engine words that DOS-GL builds are translated to the R200's registers, and R100 vector addresses to
    the R200's. `tcl.c`'s entry points branch to it on `RADEON_R200`.
  - Window-space and engine draws share the input-layout registers (SE_VTX_FMT_0/1, SE_VTE_CNTL, SE_VAP_CNTL)
    through `r200_vtx_regs`.
  - **DTCL2** (DTCL0's scene through the API, 2026-12-06): 0 pixels from the reference's coverage, worst colour 9.
    The same from the arrays (3D_LOAD_VBPNTR, one array per attribute of DOS-GL's interleaved vertex, then
    3D_DRAW_VBUF_2) and from indices in video memory (3D_DRAW_INDX_2 + INDX_BUFFER), turned by the matrix or not.
  - That settles three of the sheet's questions: a packed ARGB colour works as an engine input; MATRIX_SEL takes
    the matrix's index (the MVP at vector 0x88); 32-byte-aligned arrays at a 5-dword stride fetch right.
  - The R100's inline-index packets (DRAW_INDX, RNDR_GEN_INDX_PRIM) aren't tried: Mesa's form works.
- **RT2, DOS-GL's draws through it:**
  - The indexed draws read their indices from a 64 KB ring in video memory, which the back end takes from the heap
    at the first engine draw. It is used in two halves behind fences, as the vertex area is.
  - DTCL2 `alt=N` (engine, window-space, engine in one frame, 100 switches a frame) is exact.
  - **Conformance t50**, new: one chunk of Fifth Wheel's world as the game draws it (`fw_chunk.h`, 412 triangles of
    GL_SHORT positions and byte colours, one glDrawElements). It matches OSMesa exactly by the engine and by the
    CPU, and it now checks every card.
- **RT3, the engine's features against OSMesa (the conformance's t40-t44):** two translations needed fixing.
  - **Fog:** the R200 takes the factor from the eye distance, which is positive, where the 7500 measured the eye's z.
    The vector's third term is negated for linear and exp fog: Mesa's r200 form. It is kept and sent at emit, for
    the fog mode then. t44 is exact.
  - **Texture-coordinate generation:** TEX_PROC_CTL_2's bits pick the input components taken from the vertex's own
    coordinates instead of the generated vector (Mesa's r200_texstate.c: "the input will come from texcoord"). A
    generating unit clears all four, since its planes may use z and w: t41_1's t plane is the eye's z. Also the
    texture matrix's rows go from the R100's s, t, q, r to the R200's s, t, r, q. t41 is exact.
- **RT4, the default:**
  - DOS-GL's conformance through the engine: 50/50 at 16 and at 32 bits, with the small-draw rule and forced
    (`DGL_TNL_IMM=3`, `DGL_TNL_MINV=0`).
  - `RADEON_HAS_TCL` is now set for the RV280's IDs, so `GL_DGL_hw_tnl` is offered; `DGL_TNL=0` keeps the CPU.
- **RT5, speed (the P3, Fifth Wheel FW main c4bee22 on this branch, 640x480, no vsync):**
  - **Write-combining decides it.** The engine path writes each draw's vertices and indices into video memory.
    Uncached, that cost about 50 µs of CPU a small draw (DTCL2 `perf`: 300 indices; the CPU's loop the whole
    time), and the engine lost to the CPU. With `glos mtrr lfb on` (d0000000, 32 MB), the same draw is 12 µs (16
    with a matrix each). The engine's own rate is 41 million vertices a second either way.

| FW1 (Fifth Wheel's preset HIGH) | Uncached | Write-combining |
|---|---|---|
| CPU transform (`DGL_TNL=0`) | 55.7 fps | 55.5 fps |
| DOS-GL's engine under FW's CPU path (`FW_ENGINE=0`) | 29.4 fps | 80.7 fps |
| FW's engine path (`FW_ENGINE=1`: 400 m, 8,203 triangles a frame) | 35.7 fps | 96.2 fps |

  - The 7500 had GLOS's automatic write-combining all along. GLOS puts 1002:5961 on its list too, after these
    checks with it on: DMEM's read-back exact, DOS-GL's conformance 50/50 at 16 bits, Glide's 26/27, both
    replays within tolerance.
  - **Without write-combining** (plain DOS, or a GLOS without the card on its list) the CPU is the faster choice on
    this card, and on the 7500. Since 2026-12-07 the engine is on by default only where write-combining is known
    (DOS-GL set it at ring 0 or found it, or GLOS runs the program); `DGL_TNL=1` forces it
    (`docs/write-combining.md`).
  - GLQuake is unchanged (84.4 fps either way): its immediate mode stays on the CPU.
  - The engine's waits (`DGL_TNL_SYNC` 6, 4 or 0) made no difference to FW1.
- **A race found on the way (t45 at 32 bits):** about one run in seven of t45_1 drew as if the alpha test came after
  the stencil. The frame's alpha-rejected fragments still replaced the stencil in both of its ramps (5 of 36 runs
  with the engine path on).
  - With `DGL_TNL=0` it was 0 of 20 (0 of 12 on the build before), though t45 makes no engine draw. The setting only
    moves the timing.
  - With `DGL_R200_TRACE=1` (a test switch, kept: r200tri.c's every register write to the log) it was 0 of 20: the
    slow logging spaced the commands out.
  - The RV280 clears depth and stencil by a 3D quad (`radeon_3d_depth_clear`; tiled Z), and the next draw's state
    was written while that quad was still being drawn. A wait for the 3D engine (idle and clean) after the quad
    cured it: 0 of 24, then 0 of 12 on the final build. The Linux DRM's clear makes the client send its whole
    state again after one.

## The R300 family: bench F's Radeon X550 (RV370, PCIe)

The owner's plan of 2026-11-25 (RX0-RX7: the probe, the 2D engine, a first triangle by register writes, the scenes
with fragment programs, the command processor through the PCIe GART, DOS-GL's and Glide's back ends, docs and
merge). The R300's 2D engine is the R100's; its 3D engine is new (no fixed function: a vertex stage, which DOS-GL
bypasses, R300_PVS_BYPASS, and a fragment program for every pixel). The references stay MIT: xf86-video-ati 6.14.6
(its R300 Render and textured video by plain register writes in the MMIO path), Linux 2.6.29 (radeon_microcode.h's
R300_cp_microcode under AMD's 2007 notice; the PCIe GART in radeon_cp.c), Mesa 7.0.3's r300 driver.

### What RX0 found (bench F, 2026-11-25, `DPROBE`)

- GeCube HM550L: RV370 1002:5B63 rev 00, subsystem 18bc:1070, bus 1 device 0 behind the ICH6's root port, PCI
  Express x16 at 2.5 GT/s (as able), interrupt 10. BAR0 E0000000 (the frame buffer, two 64 MB apertures:
  CONFIG_APER_0/1_BASE E0000000 and E4000000), BAR1 I/O A000h, BAR2 E9000000 (the registers; REG_1_BASE E9008000).
- 128 MB (CONFIG_MEMSIZE 08000000); the VBE BIOS (2.0, "ATI RV370", product "V380", 52 KB) says 16 MB.
- MC_FB_LOCATION 1FFF0000, MC_AGP_LOCATION 27FF2000 (a GART range at 20000000 already set by the BIOS);
  AGP_CNTL and AIC_CNTL read FFFFFFFF (none on a PCIe chip); the engine idle (RBBM_STATUS 00000140: 64 FIFO
  slots), the command processor off; SURFACE_CNTL 100h.
- 56 VBE modes, 320x200 to 1280x1024 in 8, 15, 16, 24 and 32 bits, every one with the frame buffer at E0000000.
- The PLLs not read: DPROBE reads them on an R300 only when asked (`DPROBE pll`), so the probe wrote nothing.
- Under GLOS, the register BAR's mapping (DPMI 0800h at E9000000) needed GLOS phase-h 7089bc8: main's kernel
  memory guard (since 4f903c7) refused every map at C0000000h and above.
- Still owed to RX0 (with the owner's and the CUDA project's OK): one textured triangle by Mesa's r300 driver on
  bench F's Ubuntu, its registers and command stream kept as a known-good reference for RX2 and RX3.

### RX1: the register layer's R300 family and the 2D engine (bench F, 2026-11-25)

- `RADEON_R300` in the chip table (RV370 5B60-5B65, RV380 3E50/3E54); the PCI scan to bus 7. The layer uses what
  the CPU can reach: CONFIG_APER_SIZE (64 MB here, of 128 MB; the second aperture shows the same memory again).
- The 2D engine's drawing registers are the R100's, unchanged. What is the R300's (xf86-video-ati's
  RADEONEngineInit, -Flush and -Reset): at set-up GB_TILE_CONFIG (tiling, 16, one pipe on an RV3xx), WAIT_UNTIL
  2D and 3D idle-clean, RB2D_DSTCACHE_MODE's autoflush and DISABLE_IGNORE_PE; the caches flushed through
  DSTCACHE_CTLSTAT (0x1714: 2D flush and free, busy in bit 31), never the R100's RB3D_DSTCACHE_CTLSTAT (0x325C); the
  reset's second part CP, HI and E2 only, then RB3D_DSTCACHE_MODE bit 17, no host path reset. No PLL is touched.
- The command processor refuses to start on an R300 (R100_cp_microcode and the AIC's GART are the R100's: RX4).
- Tests (session jobs under GLOS, through C:\BENCH\RX.BAT, which sets HX_LOGFILE: in a graphics mode a session's
  lines reach neither COM1, which GLOS keeps, nor the SSH output): DMEM 8 MB held 8 s and the whole 64 MB window
  map clean (none of the P3 card's fault); DTWOD byte-exact at 8, 16 and 32 bits (fill, copy, copy-from, mono,
  image, mixed); DCOPY 0 of 200 copies wrong; DFLIP 300 frames a phase, no retrace timed out, 13.35 ms frames
  (75 Hz); DWC with the window uncached: dword fill 65 MB/s, 16-bit stores 32 MB/s, reads 7 MB/s, a 640x480x16
  frame in 9.4 ms, nothing lost after the flush, the engine sees the CPU's last writes; DCURSOR's image loaded and
  moved.
- DWC with `glos mtrr lfb on` (GLOS chose E0000000, 32 MB; turned off after): dword fill 1286 MB/s, 16-bit stores
  1290 MB/s (20 and 40 times uncached), reads 7 MB/s, the frame in 0.4 ms; readback and engine-sees still 0 wrong.
  BAR0 is 128 MB (the two 64 MB apertures inside it, BAR2 after it): the CPU reaches the first 64 MB of memory.
- Owed: a watcher's word on DCURSOR (the arrow drawn) and DFLIP (no black flashes).

### RX2, first part: a Gouraud triangle by plain register writes (bench F, 2026-11-25)

- hal/src/radeon/r300tri.c: the engine's defaults (X.org's RADEONInit3DEngine, R300 part, without its preloaded
  programs), then a draw's state and the draw: a two-instruction vertex program (out 0 = in 0, out 1 = in 1:
  the RV370 has the vertex engine, so it is used, not the bypass X.org keeps for chips without), two streams of
  four floats, the colour carried as texture coordinate 0 through the rasteriser's texture interpolators into the
  fragment program's temp 0, a one-instruction fragment program (temp 0 * 1 + 0), ARGB8888 into a linear surface,
  no blending, no depth; the vertices through SE_VF_CNTL and SE_PORT_DATA0. regs_r300.h: X.org's radeon_reg.h
  definitions by a script, plus seven of Mesa's r300_reg.h that X.org's lacks.
- DTRI3: one triangle, red, green and blue at its corners, 640x480x32: coverage exact (72,322 pixels inside lit,
  none of 231,098 outside), the centroid 85,85,85 and the corners 204,26,26 / 25,204,26 / 25,26,204 exactly;
  three runs, z 0.25-0.9.
- What it took (the known-good reference: r300g, Mesa 11.2, drawing the same triangle on bench F's own card
  under its Ubuntu, its command stream captured by an ioctl shim: out/rx2/):
  - **A vertex-program instruction reads one input register.** Its unused sources (every component forced to
    0) must name the same input as the real one; naming input 0 there made an instruction meant to read input 1
    read input 0: every colour came out as the position. r300g's words name the same register in all three.
  - The program's words go through VAP_PVS_UPLOAD_DATA (0x2208), as Mesa's drivers write them; the colour as a
    texture coordinate, as r300g carries every varying; VAP_INPUT_CNTL_0 0x5555 and _1 POS | TC0; the streams
    without SIGNED, written before the program; the index range (VF_MAX/MIN_VTX_INDX) and VAP_VTX_SIZE last
    before the draw. (Not each proved necessary: what r300g does, kept.)
- **A hang on the way (12:51):** a probe sent a vertex of 12 dwords against VAP_VTX_SIZE 8; the 3D engine waited
  for the rest, the soft reset didn't free it, and the next run's first writes froze the PC (the owner switched
  it off and on). DTRI3 now refuses to write to an engine that isn't idle. Never send vertex data that
  disagrees with VAP_VTX_SIZE.

### RX2, second part: a 16-bit depth buffer (bench F, 2026-11-29)

- `r300_depth` (r300tri.c): ZB_FORMAT 0 (16-bit integer), DEPTHOFFSET and DEPTHPITCH (in pixels; nothing above
  bit 16, so linear: no macro or micro tiles), ZTOP 0 (the test after the shader), no Hi-Z or compression
  (BW_CNTL 0), the test in ZSTENCILCNTL bits 0-2, ZB_CNTL's enable (bit 1) and write (bit 2) bits; the Z cache
  flushed and freed either side, so the CPU clears and reads the buffer itself. The functions are numbered
  never, less, lequal, equal, gequal, greater, notequal, always (not GL's order). Registers beyond X.org's from
  Mesa 7.0.3's r300_reg.h, whose bits it guesses, read with AMD's public R5xx reference; r300g's stream on this
  card agrees on the format and the pitch (it binds a tiled Z16 buffer, test off).
- The depth: the vertices' window z (0 near, 1 far) by SU_DEPTH_SCALE's 2^24 - 1, the 16-bit format keeping the
  top 16 bits: z 0.3, 0.6, 0.1 stored as 19660, 39321, 6553 (65535 z).
- DTRI3 depth=1: the CPU clears the buffer to 65535; red at z 0.3, green at 0.6, blue at 0.1 in one triangle list,
  LESS with writes. All 297,123 pixels further than 1.5 from an edge the nearest triangle's colour, every depth
  within 2 of 65535 z (in fact exact), first try. The plain triangle unchanged after the rebase onto main 5e64115.

### RX3, first: a texture (bench F, 2026-11-29)

- `r300_tex0` (r300tri.c): texture unit 0 (TX_FILTER0/1, TX_FORMAT0 with TXPITCH_EN, TX_FORMAT1 ARGB8888 as
  X.org's a8r8g8b8 (W8Z8Y8X8, the channels in place), TX_FORMAT2 the pitch in texels - 1, TX_OFFSET, the cache
  invalidated by TX_INVALTAGS) and a fragment program that samples it: US_CONFIG's FIRST_TEX, one texture
  instruction (LD unit 0, coordinates and result in temp 0), then the same ALU instruction writing temp 0 out
  (X.org's R300PrepareComposite without a mask). The coordinates are the second stream's (s, t, 0, 1), on the
  route the colour took in RX2.
- DTRI3 tex=1: a 64x64 texture, every texel different, on a 256x256 quad with nearest filtering: all 65,536 pixels
  their texel exactly, nothing outside the quad, first try.

### RX3: the general path and fragment programs from texture environments (bench F, 2026-11-29)

- `r300_layout(n)`: a vertex of position, colour and n coordinate sets (four floats each), streams 0 to n + 1
  (PROG_STREAM_CNTL_0/1 and EXT_0/1, a stream every 16 bits, the last marked), a vertex program copying input k to
  output k, the colour and the sets leaving as texture coordinates 0 to n (INPUT_CNTL_1 POS | TC0 << k,
  OUT_VTX_FMT_1 four components each), and the rasteriser putting coordinate k in the fragment program's temp k
  (RS_IP_k at component 4k, RS_INST_k). `r300_unit(u, ...)`: unit u as `r300_tex0`'s unit 0 (each register + 4u).
  `r300_draw`: VAP_VTX_SIZE from the layout, so the floats sent always match it.
- `r300_fprog_env(n, env)`: a texture instruction per unit (unit u at temp u + 1's coordinates into temp u + 1),
  then one MAD per unit on the colour in temp 0, the last to the output: REPLACE (texel), MODULATE (colour times
  texel), DECAL (the colour plus the texel's alpha times texel minus colour: the presubtract source, src1 - src0, as
  B, the colour's alpha kept), ADD (colours added, alphas multiplied); RGB and alpha halves with their own
  addresses; WMASK into temp 0, OMASK for the last; US_PIXSIZE the highest temp.
- DTRI3 env=1: four 256x176 quads, one an environment, a colour affine in x and y and a texture whose alpha rises
  across, magnified 4x, nearest: all 180,224 pixels' four channels within 2 of GL's formula, first try.
- BLEND and two units (DTRI3 env=2): the environment colour is fragment constant u (PFS_PARAM, 0x4C00 + 16u, in
  the unit's 24-bit float: sign, a 7-bit exponent biased 63, 16 bits of fraction; an ALU address with bit 5 set
  names a constant). BLEND alone, and MODULATE then ADD, REPLACE then MODULATE, all within 2 of GL's, clamped
  after each unit, the second unit's texture on its own coordinates.
  - **The presubtract only in the first ALU instruction.** MODULATE then DECAL (DECAL by the presubtract,
    texel - colour) came out as if the colour were the rasteriser's, from before the MODULATE wrote temp 0 (43,340
    of 45,056 pixels off; the two logged pixels exactly so); R300_ALU_RGB_INSERT_NOP before it changed nothing.
    From the second ALU instruction on, DECAL and BLEND are two plain instructions: the difference into a spare
    temp, then the mix.
  - **A difference must not be clamped.** Every instruction clamped (0-1), so a texel darker than the colour gave
    a difference of 0; the difference instruction now leaves CLAMP off.
- Blending and the alpha test (`r300_blend`, `r300_alpha_test`, after Mesa 7.0.3's r300SetBlendState): BLENDCNTL
  with its bits 0-2 (enable, separate alpha, read), the equation add clamped (bits 12-14) and the factors at bits 16
  and 24 numbered 32 (ZERO) on in GL's order; ABLENDCNTL the same factors; FG_ALPHA_FUNC the reference (8 bits),
  the function in GL's order (bits 8-10) and the enable (bit 11). DTRI3 blend=1, over a background the CPU paints:
  SRC_ALPHA / ONE_MINUS_SRC_ALPHA, ONE / ONE, DST_COLOR / ZERO, and the alpha test (GREATER 128): every pixel's
  four channels within 3 of GL's, first try.
- Z24 with an 8-bit stencil (`r300_depth(.., 24, ..)`, `r300_stencil`, `r300_color_mask`): ZB_FORMAT 2, the depth
  in each word's top 24 bits (0.2 as 0x333333), the stencil in the low 8; ZB_CNTL bit 0; ZSTENCILCNTL's stencil
  function (bits 3-5, the depth's numbering), its operations on a failed stencil test, a pass and a failed depth
  test (6-8, 9-11, 12-14; INCR and DECR saturate), the back faces' the same 12 bits up; STENCILREFMASK. The depth's
  and the stencil's parts are kept apart, so either sets its own. DTRI3 stencil=1: three triangles counted (INCR),
  an occluder and a quad behind it whose depth failures INVERT, a REPLACE through the write mask 0xF0, then colour
  where EQUAL 2, 0xFF and 0xA0 under 0xF0: all 297,123 pixels' stencil bytes, depths and colours exact, first try.
- Fog per pixel (`r300_layout_fog`, `r300_fog_color`): the fog factor a vertex set of its own (after the texture
  sets), interpolated like any varying; after the texture stages, temp = colour - fog colour (constant 7,
  unclamped), then out = f * temp + fog colour, the alpha kept: GL's fog with the factor interpolated per pixel,
  not the triangle splitting the R100, TNT2 and Rage 128 back ends need. DTRI3 fog=1: MODULATE, the colour alone,
  DECAL and REPLACE, each fogged: every pixel's four channels within 3 of GL's, first try.
- Mipmaps and filters (`r300_unit_mip`, `r300_mip_offset`, after Mesa 7.0.3's r300SetTexImages): linear levels one
  after another from the base, each row padded to 32 bytes and each level at a 32-byte boundary; TX_FORMAT0 the
  size and the levels - 1 at bit 26, without TXPITCH_EN (which is for textures of one level at a pitch of their
  own); TX_FILTER0's min filter bits 11-12 and mip filter 13-14 (1 nearest, 2 linear). DTRI3 mip=1: a 128x128
  texture of 8 one-colour levels on quads of 128, 64, 32 and 16 pixels (NEAREST_MIPMAP_NEAREST): every pixel its
  level's colour; a 2x2 texture magnified 64x with LINEAR: within 4 of GL's bilinear everywhere (never more: the
  chip's filter weights, about a 64th of a texel, on black to white).

### RX4: the command processor through the PCIe GART (bench F, 2026-11-30)

- cp.c serves the R300 family beside the R100's: the R300 microcode (Linux 2.6.29's R300_cp_microcode, MIT, in
  cp_ucode.c); no AIC but the PCIe GART, its registers by index (PCIE_INDEX 0x30, PCIE_DATA 0x34), its table in video
  memory near the aperture's top (Linux 2.6.29 refuses PCIe otherwise), each entry the page's physical address >> 8
  with 0xC (readable, writable); the GART's range right after the frame buffer's in the chip's address space
  (MC_FB_LOCATION 1FFF0000 left as it is: 0x20000000, 4 MB), the AGP aperture (27FF2000: the same addresses) moved to
  FFFFFFC0 as the DRM's radeon_set_pciegart does, and put back at the stop; enabled as Linux's later
  rv370_pcie_gart_enable (unmapped accesses discarded, the TLB invalidated twice); bus mastering by the PCI command
  register (already on: 0x00100007); the caches purged in the stream by the R300's registers (0x4E4C, 0x4F18).
  r300tri.c's writes go through radeon_out: packets while the ring runs.
- DTRI3 ring=64: the first fetch within the check, first try (table at chip address 0x03FF0000, ring at physical
  0x2E000); the plain triangle and every RX2/RX3 scene drawn through the ring with the same results as by register
  writes; runs with and without the ring alternated cleanly (the GART and the AGP aperture restored at the stop).
- Vertices in the stream: while the ring runs `r300_draw` sends 3D_DRAW_IMMD_2 packets (Mesa 7.0.3's r300_emit.h:
  0xC0003500 with the count the payload's dwords - 1; the payload the draw's VF_CNTL word, the vertices embedded,
  then their floats), whole triangles, about 4000 dwords a packet, the index range and VAP_VTX_SIZE written before
  each. Every scene passes through the ring that way too.
- DTRI3 speed=1, 20,000 triangles of 8 pixels (colour only), timed to idle on bench F's P4 3.06:

  | Way | Triangles/s |
  |---|---|
  | register writes (each after a read of the FIFO's room, over PCIe) | 9,023 |
  | the ring, a register packet a dword | 1,490,757 |
  | the ring, 3D_DRAW_IMMD_2 | 5,558,644 |
- Flips in the stream (`radeon_flip_queue`, DFLIP ring): starts written through the ring are taken exactly as by
  register (FLIP_CNTL clear: at the end of the vertical blank, pending 1.4, 15.1, 10.1 and 5.1 ms for writes 0, 3, 8
  and 13 ms into a frame; set: at the next line, 15-24 us), as on the RV100. **But WAIT_CRTC_PFLIP right after the
  start sometimes passes at once** (the start not yet pending where the wait looks): the waited stream ran two flips
  a refresh (8,351 us a frame), and DFLIP's probe, a start, the wait and a scratch write queued at four points of a
  frame, saw the scratch 4-6 us later with the start still pending in 6 of 8. With 4 register writes between the
  start and the wait, 8 of 8 held until the start was taken; with 32, 8 of 8. `radeon_flip_queue` puts 8 scratch
  writes between on the R300 family: one flip a refresh (16,562 us, 182 in 3 s, every one seen; the RV100's was
  16,495). DFLIP's bound tightened to within a tenth of a refresh (a quarter let the half rate through). The flips
  watched for flashes: owed to the owner.
- Texels in the stream (`radeon_upload`: host-data blits, as the RV100's): on the R300 family the 2D cache flushed
  by DSTCACHE_CTLSTAT (0x1714, RX1's), the engine waited for, then TX_INVALTAGS so the next draw samples the new
  texels. DTRI3 ring=64 tex=1, env=1 and env=2 upload their textures that way (logged): all pass.

### RX5: DOS-GL's back end on the R300 family (bench F, 2026-11-30)

`gl/src/backend/r300/backend.c` (chosen on the Radeon device when the chip is an R300: `dgl_r300_wanted`), made from
the Rage 128's: clip-space vertices clipped (a guard band), projected, culled and offset by the CPU, then batched as
3D_DRAW_IMMD_2 packets through the ring; GL's state as the chip's (`r300_target`, `r300_fprog`, `r300_blend`,
`r300_alpha_test`, `r300_depth`, `r300_stencil`, `r300_color_mask4`); textures as ARGB8888 in the device's heap at
`r300_mip_offset`'s places; clears by the 2D engine (`radeon_fill_masked`: the depth's and the stencil's bits apart,
a colour mask). **DOS-GL's conformance on bench F: 45 of 45 at 16 bits and at 32** (t33 and t45, the stencil, at 32;
t38, dot3, skips itself: not advertised).

- **Perspective**: the vertices homogeneous, (x w, y w, z w, w), VAP_VTE_CNTL `VTX_W0_FMT` alone (the VTE divides;
  W0_FMT: it takes 1/W of the W given, as Mesa's hardware-T&L path). Window coordinates with 1/w as W and W0_FMT
  interpolated by the inverse (t07's floor in stripes); homogeneous without W0_FMT divided nothing (every triangle
  with w != 1 off the screen).
- **The ALU's read ports**: an RGB operand (SRCn_RGB, _RRR...) comes through RGB port n (the RGB address n); an RGB
  operand's alpha (SRCn_AAA) through alpha port n; an alpha operand (SRCn_A) through alpha port n; an alpha operand's
  r, g or b (SRCn_R...) through RGB port n. (Found by fog's factor reading the colour's red.)
- **Fog per pixel**: the eye distance a vertex set of its own, the factor computed in the program (`r300_fog`):
  LINEAR one MAD clamped, EXP and EXP2 by the alpha half's EX2 (log2 e folded into the constant); t10 exact, where
  the other cards split triangles.
- **Texture environments** from GL 1.3's table of environments and base formats (`r300_fprog`'s `stage_ops`), every
  mix as two plain instructions (a difference into a spare temp, unclamped); **GL_COMBINE_ARB** general (every
  source, TEXTUREn among them; the four operands, one-minus ones into temps first; REPLACE, MODULATE, ADD,
  ADD_SIGNED, INTERPOLATE, SUBTRACT; x2 and x4 by the output modifier), colour and alpha each its own instruction
  (so their ports never collide); DOT3 not yet (not advertised). `alu()`'s clamp per half (it clamped alpha always,
  a negative alpha difference with it).
- **GL_CLAMP as clamp to the edge** (CLAMP_LAST), as DOS-GL's other back ends: the chip's GL clamp drew the border
  colour beyond the edge even with nearest sampling (t06).
- **Texture formats** (`r300_tex_format`, `r300_mip_offset_cpp`) by GL's internal format: RGB 565 on a 16-bit screen
  unless eight bits were asked for (ARGB8888 at 32), RGBA4 and RGBA2 4444, RGB5_A1 1555, luminance, intensity and alpha
  a byte (X8, its swizzle L L L 1, I I I I, 0 0 0 A), luminance-alpha two (Y8X8: L L L A), the rest ARGB8888; rows
  32-byte aligned at every size; converted with rounding. **DOT3** (GL_ARB_texture_env_dot3, advertised): each
  argument's 2a - 1 (a - 0.5 with the output doubled), then the RGB half's DP3, DOT3_RGBA's alpha by the alpha half's
  DP. Conformance still 45/45 at 16 and 32 bits, t38 (dot3) running and passing.
- Not yet: textures not a power of two.
- **GLQuake** (QDOSDGL linked with this back end, the retail data in C:\BENCH\QUAKE; DOSBench's Q1D1 arguments, 640x480
  16-bit) on bench F's P4 3.06: demo1 drawn right (the last frame checked by eye: lightmaps, textures, particles, the
  status bar), the same final-frame CRC with vsync on and off:

  | Run | fps | median / p99 ms |
  |---|---|---|
  | vsync on | 59.49 | (the 60 Hz refresh) |
  | vsync off | 200.34 | 4.74 / 14.00 |
  | vsync off, `-mtex` (both units in one pass) | 219.71 | 4.17 / 13.50 |
- The bench: `tools/bench/run.py` gains a PC's `base` (bench F: C:\BENCH\TEST and C:\BENCH\OUT, the agreed area;
  its D: isn't visible over SFTP), with `sersay = "test"` and `card = "r300"` there.

### RX6: Glide's back end on the R300 family (bench F, 2026-11-30)

- `glide/src/backend/r300/r300.c`, made from the R100's (`backend/radeon`): the same window (the BIOS's 16-bit mode at
  a 1024-pixel pitch, double buffered, Z16), clears by the 2D engine, flips in the command stream and texture uploads
  in it (`radeon_upload`). Chosen after the R100's back end, which now refuses the R300 family (`sst.c`).
- **The combines exactly, on the fragment program** (`r300_fprog_glide`): each of Glide's colour and alpha functions
  as the Voodoo computes it, over the iterated colour, the constant colour (fragment constant 0) and the texel, up to
  four MADs a half: 1 - f into a temp when the factor is complemented, other - local unclamped for the forms that
  subtract, the form, its complement when inverted; each instruction writes its half only, its operands on ports 0
  to 2 (an RGB operand's alpha through the alpha port of its number). Untextured combines too (the R100 worked them
  out at the vertices and split triangles); the CPU's only when a combine wants the texel and none is bound.
- **Fog** by the same tail as DOS-GL's (`fog_tail`, factored out of `r300_fprog`): the factor per vertex
  (1 - Glide's), the colour mixed towards the fog colour; MULT2 as a black colour, ADD2 as a black fog colour.
- **Vertices** homogeneous with the texture's w when textured (the chip interpolates the coordinates with
  perspective), w 1 untextured (the iterated colours linear in the screen, as the Voodoo's); before grTexCombine the
  coordinates don't step (texel 0, 0: the Voodoo's, t25). Triangles in batches, sent when the state changes (each
  setter only on a change) and before a clear, a swap, a texture upload or a sync.
- Not drawn: dithering (said once; the chip's 565 writes round).
- `tools/bench/run.py`: on a PC whose drive or base isn't C:'s root, the program is told where the OVL is
  (`--glide=C:\TEST\GLIDE2X.OVL`, moved to `C:\BENCH\TEST` there): the hx shim's programs load C:\TEST's
  otherwise.
- **Glide's conformance on bench F:** 26 of 27, most exact. t04 and t07 under an `r300` class as the R100's (the
  chip's own edge rule, 0.08%; W-buffering in Z16). t22 (gamma) needs a capture device, which bench F hasn't: its
  frames are missing, the ramp unchecked.
- **The replays** (GLPLAY, the frames against the emulated Voodoo's at 40 levels and 5%): GTA's 60, 150, 240, 295
  and Screamer Rally's 250, 300, 340, 380 all within, every swap a flip in the stream, no time-out. But 0.73-1.0% of
  pixels are past 40 levels (the R100 had almost none): in GTA mostly on a building's side at the screen's left
  edge, magnified and point-sampled, where every other column matches the reference one pixel over (a texel chosen
  differently), and on the trees' outlines. **The X550 is the exact one there.** GTA's state (from its trace):
  DECAL_TEXTURE, the alpha the texel's, the alpha test GREATER 128, every texture ARGB1555 with bilinear filtering;
  the strip is a 64x64 one at about a texel a pixel (w 256 to 320 across it), whose corner at x = -14 the core clips
  at x = 0 (attributes interpolated linearly in the screen: exact for s/w, t/w and 1/w). Row 260 rendered in Python
  from the trace's vertices and texels, with exact perspective and 86Box's own bilinear (half a texel off, weights in
  sixteenths): it matches the X550's row to a few levels, not the reference. The reference matches a model whose
  clipped vertex takes its attributes one pixel further in (x = 1): 86Box's Voodoo steps a span's parameters from a
  start adjusted by whole pixels, and the reference (the retail OVL on 86Box's Voodoo) is a pixel off where spans meet
  the left clip. Experiments on the card agree that nothing of the back end's is off: nearest filtering, the alpha
  test off, w 1, half a texel either way, all worse (2-6% of pixels past 40 instead of 0.8%). Left as it is: the
  replays are within their tolerance, and the difference is the reference's.
- DOS-GL's conformance again after the fog tail moved: 45/45 at 16 and 32 bits.

## The R400 family: athlon64's X700 Pro (RV410)

The X550 (bench F) died on 2026-12-01. The R300 family's back ends continue on bench H's Radeon X700 Pro, an RV410 of
the R400 family: the R300's 3D engine, programs, registers, PCIe GART and engine reset (the DRM treats every chip up to
the RV410 alike), with its own CP microcode and more pipes. The plan (XR0-XR4): the layer's `RADEON_R420` beside
`RADEON_R300`, then the existing back ends unchanged unless the card shows otherwise.

### XR0: DPROBE on bench H (2026-12-01)

- **The PC** (athlon64, once bench H): an AMD Athlon 64 X2 Dual Core 5200+ (family 15, model 107) on a VIA K8 chipset (1106:0336; the
  processor's own northbridge functions 1022:1100-1103), PCIe; GLOS from its SSD (GLOS's branch benchh: the RTL8110SC
  LAN, 192.168.1.48); ours E:\BENCH on GLOS's own partition (D: without ROSS's USB stick in), C: the owner's.
- **The card:** 1002:5E4B rev 00 (X700 Pro; subsystem 174B:0530), and its second function 5E6B; PCIe x16 gen 1;
  256 MB (CONFIG_MEMSIZE 10000000), two 128 MB apertures at c0000000 and c8000000 (the X550 had two of 64 MB); the
  registers at fbdf0000 (reg1 fbdf8000), the ROM at fbdc0000; VBE 3.0 ("RV410", OEM V7100), 76 modes.
- **The pipes:** R400_GB_PIPE_SELECT 00031344: bits 12-13 = 1, two quad pipes, so GB_TILE_CONFIG's field is 3<<1
  (the DRM's value for two pipes, and Mesa's for the RV410: the two sources agree on this card). GB_TILE_CONFIG read
  df87ada8 before anything set it; DST_PIPE_CONFIG already 80000000 (the automatic configuration, set by the BIOS).
- **The engine:** RBBM_STATUS 00000140 (idle), the CP off (CSQ_CNTL 0).
- **The job's lines:** on bench H, GLOS's `glos follow` (which run.py reads over ssh) gave nothing while COM1 carried
  GLOS's SLIP fallback; the program's lines reached only the job's stdout (run.py judged it CRASH although it ended
  HX-DONE 0). Asked GLOS.
- The job's lines came back through `glos log --follow` once GLOS's cable link was off on athlon64 (`glos config set
  net cable off`, a reboot: GLOS mirrors a program's COM1 lines into its log only when COM1 isn't a cable link's).

### XR1: the layer on the RV410 (athlon64, 2026-12-01)

- `RADEON_R420` with `RADEON_R300` for the RV410 IDs; the CP's microcode Linux 2.6.29's `R420_cp_microcode` (MIT, the
  same file as the R300's: taken by the method that reproduces the committed R300 table word for word);
  `GB_TILE_CONFIG` through `radeon_r300_tile_config` (two pipes here: 3<<1), `DST_PIPE_CONFIG`'s automatic
  configuration kept.
- **DTWOD** (the 2D engine against the software model): every case byte-exact at 16 and 32 bits by register writes,
  and again through the CP (`ring`: the R420 microcode running from a 64 KB ring through the PCIe GART). **RGDEV**: all
  eight (modes, open at 640x480 with a double buffer, clears, 200 operations the same as the model, the swap, the
  cursor, close). The layer maps 32 MB of the 256.
- GLOS-WARN: `vif-stuck at=00af:3023` around each VBE mode set (three a DTWOD run; GLOS's stub, GLOS looking at it),
  `agent-start cfg=unsettled` once after a reboot. Extracts sent to GLOS.

### XR2: the back ends on the RV410 (athlon64, 2026-12-01)

- **The first run** through the R300 back ends unchanged: DOS-GL 7/45, Glide 4/27, the replays far off. Every
  triangle's coverage exact, but its 16x16 tiles (GB_TILE_CONFIG's tile size: the two pipes' share of the screen)
  in two wrong colours, one pipe's 0xFFFF and the other's depending on the triangle.
- **Narrowed on the card:** DTRI3 (new options `bpp=16`, `immd=1`, `off=KB`) drew right at 16 and 32 bits, by register
  writes, through the ring's register packets or in 3D_DRAW_IMMD_2 packets, at offsets 0 and 600 KB. DOS-GL drew
  right at 32 bits; without the ring (`DGL_RADEON_RING=0`); with the ring's register packets (new `DGL_R300_IMMD=0`);
  or with its buffers 1, 2, 4 or 8 MB up (`DGL_RADEON_VRAM`). Wrong only with IMMD_2 packets, 16-bit colour and the
  buffers from the card's offset 0 (the back buffer at 600 KB). **The cause isn't known:** the device keeps the R400
  family's buffers above the first megabyte (one of 256).
- Also set, after Mesa 20.3.5's Gallium r300 (MIT): `R400_US_CODE_EXT` 0 with every program and `R400_US_CODE_BANK` 0
  ("appears to affect shaders even if r390_mode is disabled"), `SU_REG_DEST` every pipe. Neither changed the picture;
  kept as Mesa's.
- **Then:** DOS-GL's conformance 45/45 at 16 bits and 45/45 at 32 (the stencil tests t33 and t45 included); **t39's
  S3TC textures drawn from their blocks in the chip's DXT formats** (written for the X550, untried there: the R300
  family's DXT confirmed); Glide's 26/27 (t22 needs a capture device); the replays: GTA's four frames with no pixel
  past the tolerance (worst 36 levels), Screamer Rally's at most 0.22% past; every swap a flip in the stream, no
  time-out.
- GLOS-WARN: `vif-stuck` about every VBE mode set (004b:0031 most, 00af:*): GLOS's stub waiting on the X700's BIOS,
  not a fault (GLOS, 2026-12-01: to be quietened for BIOS video calls). The logs in ~/bench-archive/athlon64.

### XR3: games on the RV410 (athlon64, 2026-12-01)

- **GLQuake** (QDOSDGL from this branch, the retail paks in E:\BENCH\QUAKE; DOSBench's Q1D1 arguments, 640x480 16-bit),
  the last frame drawn right (lightmaps, textures, particles, the status bar), the same final-frame CRC every way:

  | Run | fps | median / p99 ms |
  |---|---|---|
  | vsync off | 429.9 | 2.15 / 4.77 |
  | vsync on | 59.84 | 16.72 / 16.73 |
  | vsync off, `-mtex` | 337.5 | 2.73 / 6.56 |
- **No pending start on the R400:** DFLIP showed CRTC_OFFSET's pending bit 30 never set after a new start (by
  register or through the ring), so the queued flip's WAIT_CRTC_PFLIP held nothing: the first vsync run went 429 fps.
  `radeon_flip_queue` refuses a waiting flip on the R400 family; the device's and Glide's fallback waits for the
  retrace and writes the start inside the blank. Flips without the vertical sync stay in the stream.
- **Fifth Wheel** (FWHEEL.EXE built against this branch in a private clone; WORLD.PAK, WORLDHI.PAK, BUDGET.CFG beside
  it; `DGK_SERIAL=1` so its records come over COM1, since dgk writes them to C:\OUT, the owner's drive there):

  | Test | fps | median / p99 ms |
  |---|---|---|
  | FW1 | 413.0 | 2.27 / 4.02 |
  | FW1H (HIGH, the camera far) | 399.5 | 2.28 / 4.21 |
- **The idle test with the ring:** before the fix FW1 ran 4.9 fps, each frame waiting out the 200 ms DOS-GL's wait
  hook polls the device's idle() for (Fifth Wheel is an SDL program: the hook). With the ring running, RBBM_STATUS
  stays active while the 3D caches hold drawing, until a purge and a wait come through the stream; the polling
  idle() never queued them. `radeon_cp_idle_poll` queues the purge once after the last thing sent and reports the
  ring fetched and the engine idle without waiting (the device's idle() and the R300 Glide back end's busy() use it).
- **The X550's FW1 "wedge"** (bench F, 2026-11-30, RBBM_STATUS 84000140) was most likely this and a killed run, not a
  hang: here a run that run.py's time-out killed in the slow FW1H left the CP enabled, and the next open refused the
  engine with exactly 84000140; a reboot (GLOS stops the bus masters first) cleared it.
- **Watched on athlon64's screen** (the owner, 2026-12-01): DFLIP's two phases (the retrace then the start, the start
  then the retrace) both steady, so the X700 takes a new start at the vertical blank although it never shows it
  pending; DCURSOR's arrow right.

## The Radeon X1650 Pro (RV530, R500 family): R5-0, the probe (athlon64, 2026-12-02)

- `1002:71C6` rev 00 (second function 71E6), PCIe x16 gen1, ATOMBIOS "RV530", VBE 3.0 with 76 modes. BAR0 c000000c
  (64-bit prefetchable, high half 0), BAR2 fbdf0004 (the registers, 64-bit, high half 0), I/O at d800.
- **Memory:** 256 MB (CONFIG_MEMSIZE 10000000), the CPU's aperture 128 MB (CONFIG_APER_SIZE 08000000: aper0
  c0000000, aper1 c8000000; HOST_PATH_CNTL 00800000). Through MC_IND (index 0x70/data 0x74, the R520 indices):
  MC_STATUS 00000003 (idle), **MC_FB_LOCATION cfffc000 (the frame buffer at GPU address C0000000-CFFFFFFF)**,
  MC_AGP_LOCATION 00000000, MC_CNTL0 8a004012; HDP_FB_LOCATION 0000c000; the legacy 0x148/0x14C read 0.
- GB_PIPE_SELECT 000001e4, GB_TILE_CONFIG 00000021, DST_PIPE_CONFIG 0; RBBM_STATUS 10000140, the CP off; PLL 0x0D
  000731f1, 0x0F 0f3ff01a.
- **The display: the BIOS drives D1** (AVIVO). In text mode D1VGA_CONTROL 1 (VGA on), D1CRTC_CONTROL 00010101; after VBE
  4F02 (mode 111, 640x480x16): D1VGA_CONTROL 0, D1GRPH_CONTROL 00000101 (16 bpp, RGB565), **D1GRPH_PRIMARY c0000000
  (the GPU address of the frame buffer's start), D1GRPH_PITCH 00000280 (640 pixels)**, D1GRPH_UPDATE 0, FLIP_CONTROL 0;
  D2 not enabled (D2CRTC_CONTROL 00000100). **D1CRTC_STATUS's vertical blank (0x609C bit 0) and port 3DA's retrace bit
  agree** (14 changes each in 100 ms): the CPU's retrace wait still works under AVIVO.
- **The exit's mode 3 timed (2026-12-11):** the ATOM BIOS's INT 10h AX=0003h runs with interrupts off for over 50 ms
  (GLOS saw it). `radeon_text_mode` says `DGL-RADEON mode 3 took N ms (K kcycles by the TSC)` after it on the R500:
  N by the HAL's clock (DJGPP's uclock, which loses 54.9 ms for each PIT wrap beyond the first while IRQ 0 is held
  off), K by the TSC (cycles over the CPU's clock: the time whatever the interrupts did).
- **R5-1, the layer (2026-12-02):** `RADEON_R500` (with RADEON_R300, not R420) for the RV530s; `RADEON_PCIE` from the PCI
  capability list; `radeon_mc_rd/wr` (MC_IND); the frame buffer's GPU address from MC_FB_LOCATION (index 4) on the
  R500; memory up to 512 MB accepted, then the CPU's aperture (128 MB here); the display start and pitch through D1
  (D1GRPH_PRIMARY/SECONDARY_SURFACE_ADDRESS as GPU addresses, D1GRPH_PITCH in pixels); no flips in the ring and no
  gamma on the R500 yet. Two fixes for every PCIe Radeon: `radeon_engine_recover` no longer touches BUS_CNTL there
  (its address is PCIE_INDEX on PCIe); the device loads no microcode file for the R400s and R500s (their tables are
  the embedded MIT ones; linux-firmware's files aren't MIT). **DTWOD on athlon64: byte-exact at 8, 16 and 32 bits**
  by register writes. **The AVIVO cursor** (cursor.c): D1's 64x64 ARGB image in the window's last 16 KB, kept off the
  device's memory (radeon.cursor_reserved), built from the masks as the NV34's, programmed under D1CUR_UPDATE's lock
  (SURFACE_ADDRESS, SIZE, CONTROL mode 2, POSITION and HOT_SPOT). The CP refuses the R500 until R5-2 (its R520
  microcode, the memory controller by index): the device draws by register writes meanwhile. **RGDEV passes** at the
  mode's pitch and at 1024 pixels. Owed: DFLIP and DCURSOR watched by the owner.
- **R5-2, the CP (2026-12-02):** `radeon_cp_microcode_r520`, Linux 2.6.29's R520_cp_microcode from the same MIT header
  as the R300 and R420 tables (32 of its 256 entries differ from the R420's: the research's 18 was a miscount; the
  embedded R420 table re-checked equal to the header); the GART's range after the frame buffer from MC_FB_LOCATION
  through MC_IND (D0000000 on athlon64); MC_AGP_LOCATION left as the BIOS set it (0: 0-64 KB, clear of both; Linux and
  X.org change it only with the display stopped). **On athlon64: the first fetch, DTWOD through the ring byte-exact at
  16 and 32 bits, RGDEV through the ring at both pitches.**
- **R5-3, the first 3D (2026-12-02):** r300tri.c's set-up on the R500 (X.org's RADEONInit3DEngine R500 part, Linux's
  r420_pipes_init, Mesa's invariant state): SU_REG_DEST the pipe mask (one quad pipe here: GB_PIPE_SELECT's field 0;
  DST_PIPE_CONFIG's automatic configuration as on the R400), VAP_CNTL with five FPUs (the RV530's), VAP_INDEX_OFFSET,
  GA_COLOR_CONTROL_PS3, SU_TEX_WRAP_PS3 and VAP_TEX_TO_COLOR_CNTL 0, US_CONFIG's own meaning
  (ZERO_TIMES_ANYTHING_EQUALS_ZERO), US_FC_CTRL 0, **no 1440 offset in the clip and the scissors**; the rasteriser's
  tables at their R500 addresses (RS_IP 0x4074, RS_INST 0x4320, a pointer per component); the alpha test's 8-bit
  reference flag. The fragment unit's programs from `r500fp.c` (`regs_r500.h`: Mesa's fields), uploaded through
  GA_US_VECTOR_INDEX/DATA, then US_CODE_ADDR/RANGE (the last instruction's index), CODE_OFFSET and PIXSIZE.
  **DTRI3 on athlon64:** the Gouraud triangle exact (coverage, the centroid and corners to the unit), depth (16 bits),
  blending and the alpha test, Z24S8 stencil: all pass. The texture scene showed the interpolated coordinates at a
  third of the pixels: the output read the temp before the load had written it. X.org's single-texture program gives
  the block's last load TEX_SEM_WAIT and SEM_ACQUIRE (its two-texture program's first load neither, which R5-3 had
  copied); now so, and the first ALU instruction and the last wait (Mesa's rule).
- **The R300's fragment registers on an R500 wedge the engine.** DTRI3's mip scene ran r300_fprog_env's R300 program
  on the X1650 Pro: 0x4620 is the R500's US_FC_BOOL_CONST (the R300's first TEX instruction), 0x4C00 its integer
  constants (the R300's PFS_PARAM), US_CONFIG's bits others. The engine stayed busy after the soft reset (RBBM_STATUS
  94000140) and wanted a power cycle. **Before a scene runs on a new chip, every layer call it makes must be that
  chip's.**
- **R5-4, the R500's fragment programs (2026-12-02):** the R300 generators stay as they are (with their bench-found
  rules: the presubtract only in the first ALU instruction, an RGB operand's alpha on the alpha port of its number,
  unclamped differences); on an R500 each instruction they make is translated as it is made (`r500_from_r300`: the
  operations, modifiers, presubtracts, output modifiers and clamps keep their numbers; the addresses widen, a
  constant's flag from bit 5 to bit 8; each argument selector becomes a source slot and a swizzle, ZERO, ONE and HALF
  the inline swizzles; the read ports keep their meaning on the R500, as Mesa's shared pair compiler has them), the
  texture loads first, and the program is uploaded at its end with the semaphore and LAST bits. The constants go as
  IEEE floats through the vector port (TYPE_CONST). **Host test** (`gl/tests/unit/test_r500fp.c`): r300tri.c itself,
  its register writes captured, makes every program DOS-GL's and Glide's back ends ask for (GL 1.1's environments on
  every base format, one unit and two; GL_COMBINE_ARB's functions, operands and scales; DOT3; fog's three modes; Glide's
  combines, textured, keyed and fogged: 771 programs), each run through an interpreter of the R500's encoding against
  GL's and the Voodoo's formulas; no R300 fragment register written; three planted errors in the translator caught.
  The R300 and R400 paths' register writes are unchanged (main's r300tri.c and this one, 45,513 writes compared).
- **On the card (2026-12-03, after the owner's power cycle):** DTRI3 every scene passes on the X1650 Pro: the texture
  exact (the semaphore fix), GL's environments (REPLACE, MODULATE, DECAL, ADD within 2), BLEND with a constant and two
  units in turn, fog's three modes per pixel (within 3), mipmap levels and bilinear (within 4), depth, blending and the
  alpha test, Z24S8 stencil exact; through the ring (64 KB, the PCIe GART): the triangle, the texture, the
  environments, 3D_DRAW_IMMD_2; RGB565 too. The R300 generators' programs, translated, run as the host test says.
- **R5-5 on athlon64 (2026-12-03):**
  - **DOS-GL conformance:** 46/46 at 16 and 32 bits (40 and 42 drawn; t33/t45 need 32-bit stencil, t34 is the soft
    renderer's, t36/t37/t42 skip without LOD bias, anisotropy and cube maps, as on the X700).
  - **Glide:** 26/27 (t22 wants a capture device, as everywhere); the GTA replay within 36 every frame (0 pixels past
    40), Screamer Rally's 0.08-0.22% past 40 (the limit 5%).
  - **GLQuake** (`DGL_VSYNC=0`; vsync on: 75.02 fps every way, the 75 Hz display):

    | Run | fps |
    |---|---|
    | 640x480 | 393.2 |
    | 640x480 `-mtex` | 337.6 |
    | 320x200 | 606.9 |
    | 320x200 `-mtex` | 411.6 |
  - **Fifth Wheel** (built against this branch, dgk 8474d1a, RESULTS.TXT to HX_OUT): FW1 427.2 fps (median 2.20 ms,
    max 13.9), FW1H 422.4 (median 2.20, max 3.9).
  - **Echoes' ECHB** (Echoes c5a0099 linked against this branch, its OK and the owner's; C:\ checked unchanged before,
    after the first cell and after the last): space 838.1 / 786.2 / 499.3 fps (low, medium, high), fly 300.4 / 243.0
    / 193.9, walk 271.0 / 198.5 / 149.8 (the X700: 847/802/512, 288/240/194, 274/201/152); with EV_ENGINE=1 (its
    engine path, terrain from buffer objects, the same content for the DX9 plan's T&L A/B) within 2%; tnl/s 0
    throughout (the CPU transforms). Logs: ~/bench-archive/athlon64/echb-x1650-20261203.
  - **The idle poll queues its purge again** every 2 ms the engine still reads busy: FW1 first ran 336 fps, a few frames
    in its first seconds waiting out DOS-GL's 200 ms poll (max 202-214 ms, up to 1 s of drain a second) while the
    blocking wait's own purge found the engine idle at once; with the purge again, 427 fps, max 13.9 ms. (The X550's and
    X700's poll takes it too: the same code.)
- **Watched by the owner (2026-12-03):** DCURSOR right (the arrow and its tail's square solid, the bars up to its
  outline: the ARGB image from the masks). DFLIP: phase 2 (the start written, then the retrace) steady green; phase 1
  (the retrace, then the start) steady but blue only in the bottom 40%: the AVIVO display takes a start at the start of
  the vertical blank, so one written inside it is shown a frame late, the cleared buffer still on screen until 8 ms
  into the frame refilled it (8 / 13.3 ms: the top 60% black). The device's swap writes the start first on the R500
  (the retrace first is the R400's way only), as phase 2. Without the vertical sync the start is now taken at the next
  scan line through D1GRPH_FLIP_CONTROL's SURFACE_UPDATE_H_RETRACE_EN (0x6148 bit 0), not the legacy CRTC_OFFSET_CNTL.
- **A fix for every R300-family chip:** two texture units with fog are five vertex streams; `r300_layout_fog` kept two
  stream pairs, so the fifth stream's words (its last-stream flag with them) went past the arrays and never to the chip.
  Three pairs now (PROG_STREAM_CNTL_2/EXT_2, Mesa's). Found by the host test under the address sanitiser; the
  conformance tests never fog with two units.

## D1: anisotropy and the bias on the X1650 Pro (2026-12-03, gl/docs/dx9.md)

- **Anisotropy:** above 1:1 the linear filters become anisotropic (TX_FILTER0's MAG and MIN field 3) with MAX_ANISO
  (bits 21-23) the ratio, 2:1 to 16:1 (Mesa's r300_anisotropy). `DGL_ANISO_HQ=1` adds the R500's own ratio in
  TX_FILTER1 (bits 23-28, 0-63 for 1-16) and HIGH_QUALITY (bit 30), which Mesa keeps behind a debug flag ("a
  performance killer"). Offered to 16 on the R500 only: the X550 and X700 have the same fields but no bench now.
- **Trilinear** was already exact: t37's isotropic frame is Mesa's to the pixel.
- **The level-of-detail bias:** TX_FILTER1's LOD_BIAS (bits 3-12), signed, in 32nds of a level, rounded; offered to
  +-15 on the R500. Mesa adds a 32nd to every bias (0 included); t36 shows no need for it.
- **On athlon64:** conformance 46/46 at 16 and 32 bits with t37 drawn (skipped before; far rows' stripe contrast 0.0
  isotropic, 84.7 at 16:1, 88.9 with `DGL_ANISO_HQ=1`). Then the bias (no bias sends the same words): t36 drawn at 16
  and 32 bits, its levels and mixes Mesa's to the pixel. (The 32-bit runs: with `--pre "SET CT_BPP=32"`, 2026-12-03
  evening, t33 and t45 drawn; the first ones, `--bpp 32`, had been 16-bit: `--bpp` sets only the software
  renderer's depth.)
- **Fifth Wheel** (its ground at 4:1 where offered; dgk 8474d1a), before and after alternately, twice each: FW1 434.4
  fps without, 404.9 with (+0.12 ms median), FW1H 422.3 and 377.1 (+0.25 ms); repeats within 0.1%. The 7600 GT's
  4:1 costs nothing.

## D6: the R300 family's own transform; the R100/R200's gate (2026-12-07, gl/docs/dx9.md)

- **The engine on the R300, R400 and R500** (`gl/src/backend/r300`, `hal/src/radeon/r300tri.c`): the
  fixed-function program in the family's PVS words (`r500vs.c`: the R300/R400's 256 instructions, saturate by
  MAX/MIN, ABS as MAX(a, -a), no SIN/COS; constants from 512, the R500's from 1024), loaded from slot 16, the
  CPU path's pass-through at 0; the VTE's viewport and the VAP's clipping (CLIP_AS_TRIFAN).
- **Vertices from memory:** PROG_STREAM_CNTL's types (FLOAT_n, SHORT_2/4 signed, BYTE normalized; the swizzles
  filling missing components with 0 or 1), 3D_LOAD_VBPNTR, the card's own primitives, indices in the
  3D_DRAW_INDX_2 packet (the ring is system memory), buffer objects kept in video memory, the rest streamed into
  video memory or the command processor's system-memory area (through the PCIe GART on the X1650). A value for
  every vertex is a one-element stream (stride 0).
- **Kept as they are:** the flush of the destination and depth caches and the idle wait after each engine draw
  (without them the X1650's engine hung at t22, cleared by a warm restart).
- **Fixed on the way:** culling was turned the wrong way (t05); leaving engine mode at the multisample resolve's
  quad validated over its destination (t47/t48); and, on main first (341640a), US_OUT_FMT_0 was never written: a
  cold boot leaves 0 (every channel selecting alpha) and every frame drew white until a probe that sets it had run.
- **The X1650 Pro (athlon64):** on by default (`DGL_TNL=0` off): FW1 424.5 fps against the CPU's 375.8 with no
  write-combining there (451.7 with a range), FW1H 384.7 against 351.1; conformance 50/50 at 16 and 32 bits.
- **The X700 Pro (RV410, athlon64, the owner's swap, the same evening):** on by default too: FW1 529.8 fps uncached,
  543.9 from the system-memory area, 576.8 with write-combining, against the CPU's 392.0; FW1H 517.1 (560.0) against
  381.0; DWC 243 -> 1,296 MB/s written with a range, its read-back and engine checks clean; conformance 50/50 at 16
  bits with write-combining and the engine, at 32 uncached with the engine, and at 16 on the CPU's path. The R300
  family (the nc6000's RV350) stays at `DGL_TNL=1` until measured (measured on t42pro's RV350, 2026-12-16: off by
  default, below).
- **The R100/R200's gate:** without write-combining the engine's vertices go to the command processor's
  system-memory area (256 KB asked for by default when the frame buffer isn't known to be write-combining; not on an
  R300-family chip whose engine is off, since 2026-12-17: "The command processor in GLOS's machines" below), and
  the engine is on wherever it has one or the other. Not the RV280 by default: DOS-GL forced to it on the P3 hung
  the engine in Fifth Wheel's first frames (a power cycle), though DTCL2 drew exactly with its vertices and its
  index ring in that area (`va=64`, `ixs`): the cause is open, so it keeps the write-combining gate.
- **The nc6000's Mobility 9600 (RV350, 1002:4E50, AGP):** 32 MB (CONFIG_MEMSIZE; VBE 2.0 32,704 KB), AGP 2.0 on,
  MC_FB_LOCATION 1fff0000, MC_AGP_LOCATION 27ff2000 (DPROBE, 2026-12-07); in chip.c since D6-0 with FORCE_VAP and
  the AIC GART (cp.c's AGP R300 branch), not yet run.

## D10: framebuffer objects, depth textures and the compare on the R300 family (2026-12-08, gl/docs/dx9.md)

Offered on the R420 and the R500 (the X700, the X1650 Pro); the R300s share the code but no bench has proved it.
- **Targets**: an attachment is drawn where its texture's level 0 lives: linear, rows 32-byte aligned
  (`r300_level_pitch`), so COLORPITCH and DEPTHPITCH take it as it is. Renderbuffers get linear surfaces of their own
  (any size). Rows go up in a framebuffer object: no flip in the viewport, the scissor in GL's terms, and the CPU
  path's culling sign turned (the engine's facing already turns with the viewport's sign). Without colour, the colour
  target names the zeta's memory, with every colour write and blending off. Multisampling is off while one is bound
  (`r300_msaa(0)`) and back after. Clears go through the 2D engine onto the surfaces.
- **Depth textures** (`r300_unit_z`, Mesa's r300_texture.c): Z16 is read as X16. Z24S8 (the depth in bits 8-31, as
  the Z buffer keeps it) is read as Y8X24 with TX_FORMAT2's MSB on the R500 (all 24 bits), and as Y16X16's Y on the
  R300/R420 (the top 16 bits only). Without the compare the mode is in TX_FORMAT1's swizzle. The border is the
  texture's own depth.
- **No compare in the texture unit**: the fragment program compares (`cmp_unit` in `r300_fprog`, after Mesa's
  radeon_program_tex.c). The texel goes into a temp of its own; RCP of q (when projective) and r held to 0..1; the
  difference; CMP (C >= 0 ? A : B) gives 1 or 0 by the mode. EQUAL and NOTEQUAL take a second compare, so they are
  exact where Mesa approximates them. 3-6 ALU instructions a unit. LINEAR compares the filtered depth, not the four
  texels, so t52_1 differs from llvmpipe's percentage-closer filter on 3.9% of pixels (the manifest's r300 class).
  test_r500fp runs all eight functions, the three modes, plain and projective, through its R500 interpreter (now
  with CMP, RCP and PROJ).
- **Projective coordinates**: the lookups use TEX_INST PROJ (TXP) for those units. The CPU path sends (s, t, r, q),
  and the engine path no longer refuses texgen on Q or a projective texture matrix.
- **Border clamp**: TX_FILTER0's clamp code 6 is CLAMP_TO_BORDER (Mesa's numbering; 4 is GL_CLAMP). With 4, t52's
  border quads showed the edge texels past s or t = 1. TX_BORDER_COLOR is ARGB8888.
- **Read-back** of drawn levels and renderbuffers (linear rows) before GL reads them, as on the 7600 GT.

## D7-D9: programs, separate stencil and occlusion queries on the R300 family (2026-12-08, gl/docs/dx9.md)

- **Fragment programs**: `hal/src/radeon/r300fp.c` (pir to US words, after Mesa's r300 compiler) loaded by
  `r300_fprog_load` (code, nodes, US_PIXSIZE, constants at PFS_PARAM as 24-bit floats); the rasteriser routes each
  input the program reads into a temp of its own (`r300_layout_vec`, up to eight: colours and sets alike). The R300's
  limits on the R420 too (no r390 mode yet). On the R500 the same words translated (`r500_from_r300`, KIL and
  LODBIAS by `r500_tex_op_words`, the depth by ALPHA_W_OMASK), each node's loads then its ALU instructions with the
  texture semaphore, the constants through the vector port. Found on the X1650 Pro (2026-12-08): a program's loads
  must not set IGNORE_UNCOVERED (X.org's single-texture word has it: the helper pixels' loads then feed no
  derivatives, and a dependent read broke along each quad's diagonal), and TEXKILL needs the write mask xyzw (temp 0,
  as Mesa's): with the mask 0 the chip skipped it, killing nothing. The X1650 Pro: conformance 62/62 at 16 and 32
  bits with its programs (on by default; `DGL_R500_PROGS=0` off).
- **Found on the X700:** REPL_ALPHA copies only a transcendental's result (EX2, LG2, RCP, RSQ); a program's depth needs
  FG_DEPTH_SRC 1 with US_W_FMT W24; the occlusion counts need the DRM's fence tail (ZC flush, WAIT_UNTIL 3D idle
  clean, HOST_PATH_CNTL bit 27 HDP_READ_BUFFER_INVALIDATE) or a re-read gets the host path's stale line.
- **Vertex programs** by the card's transform (`r500vs.c`'s R300 family: no SIN/COS, 256 instructions), immediate mode
  too, the attributes inline from `dgl_prog_fetch` or from the fixed function's kept buffers; the outputs on the routes
  the fragment program reads; culling and the face as D6's.
- **ATI_separate_stencil** (`r300_stencil_back`: ZB_CNTL's STENCIL_FRONT_BACK, the back fields 12 bits up; the
  reference and masks shared) with the face sense of D6's culling (`r300_front_face`); EXT_stencil_wrap (6, 7).
- **Occlusion queries**: ZB_ZPASS_DATA cleared at the start, each pipe's count to its word at the end (SU_REG_DEST one
  pipe at a time, `radeon_r300_pipes`), summed once none is ~0. The RV530's (FG_ZBREG_DEST by Z pipe) not yet.
- The X700: conformance 62/62 at 16 and 32 bits by default, at 32 with `DGL_TNL=0`, and with `DGL_R300_FFF=1` but
  the two compare tests (r300fp.c had no shadow targets then: below).

## GL_ARB_fragment_program_shadow on the R300 family (2026-12-11, gl/docs/dx9.md)

- **SHADOW1D, SHADOW2D, SHADOWRECT** in r300fp.c (`shadow()`): the texture units have no compare, so the program
  compares after the lookup, as D10's fixed function does (Mesa's `radeon_program_tex.c`): the texel (the depth in
  every channel, `r300_unit_z` with the compare on) into a temp, r (z, over w for TXP: RCP then MUL) held to 0..1 by
  the alpha half's clamp, the difference, then CMP into the destination by the depth mode: luminance (v, v, v, 1),
  intensity (v, v, v, v), alpha (0, 0, 0, v) (Mesa's; the soft renderer's program path now gives that too). EQUAL and
  NOTEQUAL exact: min(r - d, d - r) is -|r - d| but +0 where they are equal (no -0 for CMP to read). NEVER and ALWAYS
  are the constant, no lookup. ALU instructions added over a 2D lookup: TEX and TXB 3, TXP 4; EQUAL and NOTEQUAL one
  more; NEVER and ALWAYS 1. The compare off: the texel as the unit's swizzle gives it (the depth by the mode).
- **The compare is compiled in** (`r300_fp_compile_cmp`, R300FP_CMP per unit): the back end keys its compiled
  programs by the compares of the units their SHADOW lookups read (`shadow_key`) and compiles again when one changes.
  GL_PROGRAM_NATIVE_* counts take the longest (NOTEQUAL). The fixed function's compare through progfff.c (SHADOW2D
  under a vertex program, or `DGL_R300_FFF=1`) takes the same path.
- **Renamed and placed early when it doesn't fit:** a program past four indirections in program order (Echoes'
  four-tap programs: ADD into one temp, TEX a.x, ADD, TEX a.y, ...: five nodes) is compiled again with each whole write
  of a temp in a temp of its own, each TEX, TXP or TXB writing part of a temp (or a result) into a fresh one then
  moved, scratch temps not reused instruction to instruction, and each instruction in the earliest node its
  dependences allow (pairing after that, within a node). Echoes' programs: 2 nodes, 30 ALU and 4 texture
  instructions, 14 temps. Programs that fit at once compile word for word as before (165,539 random programs
  compared with the old compiler); those with SHADOW lookups in more than one node take whichever way has fewer
  nodes.
- Host: test_r300fp and test_r500fp run every function, mode, form and target, Echoes' programs and the random
  programs with SHADOW lookups against `pir_run`; conformance t81 (against OSMesa). `no_fp_shadow` is off for the
  whole family (one compiler for all three).

## The Radeon Mobility 7500 (M7) in the owner's ThinkPad T42 (2026-12-03)

- **The chip:** 1002:4C57 rev 00 on the AGP bus (1:0), IBM's subsystem 05301014, 32 MB, AGP 2.0, VBE 2.0 with 60
  modes ("ATI MOBILITY RADEON 7500"), a 1024x768 panel through the RMX scaler (GLOS's dump: the BIOS's modes
  stretched). xf86-video-ati gives 4C57 (and 4C58, the FireGL Mobility) as family RV200 with the mobility flag:
  the 7500's flags. Its display is GLOS's to drive; DOS-GL uses the BIOS's VBE modes as they are.
- **On the T42** (native GLOS, the test area C:\GLOS\BENCH): DPROBE; DTWOD byte-exact at 8, 16 and 32 bits; DTRI
  by registers (16 scenes) and through the ring (17); RGDEV; DOS-GL's conformance 46/46 at 16 and 32 bits, the
  stencil tests t33 and t45 drawn at 32 (now listed for the radeon class: Z24S8 checked on a card); Glide 26/27
  (t22: no capture device); the GTA replay to the pixel within tolerance, Screamer Rally at most 0.22%.
- **Flips held to the retrace:** the owner saw tearing in the replays and frame rates above the panel's refresh.
  DFLIP ring: the stream waited for the display ran two flips a refresh (8,283 us), WAIT_CRTC_PFLIP passing at once
  in 3 of 8 with nothing between it and the start (the X550's race); the 8 scratch writes between now go in for
  every chip: 16,531 us, DFLIP PASS, the replays held to the refresh, no tearing seen. (A black triangle on the right
  of GTA's screen is the game's own: the Voodoo's reference frames have it too.)
- **Fifth Wheel** (its stencil-shadow branch, built on this branch: the chip found, the transform engine, real
  shadows, 32 bits with Z24S8): FW1H at HIGH with the retrace, 41.8 fps (median 16.9 ms). Built on main before this
  branch it ran at 1 fps: the chip unknown, DOS-GL drew with the software renderer.

## The Mobility Radeon 9600 (RV350) on t42pro (2026-12-16)

The owner's second ThinkPad T42 (t42pro: native GLOS at 192.168.1.59, the test area C:\GLOS\DGL): "add support for the
Mobility 9600 in all aspects". The plan's RV0-RV7 (branch rv350). The nc6000's chip (above, D6) with twice the memory;
the first RV350 on a bench, and the first AGP card of the R300 family (the X550 was PCIe).

- **RV0, DPROBE:** a Pentium M 1.8 GHz (family 6, model 13), 855PM and ICH4-M. 1002:4E50 rev 00 at bus 1 device 0,
  interrupt 11, IBM's subsystem 1014:0550; BAR0 E0000000 (the frame buffer), BAR1 I/O 3000h, BAR2 C0100000 (the
  registers, a 32 KB aperture); AGP 2.0 (status 4F000217), its command register 00000200 (AGP not enabled: the card
  runs as a PCI device); 64 MB (CONFIG_MEMSIZE); MC_FB_LOCATION 1FFF0000, MC_AGP_LOCATION 27FF2000 (as the nc6000's);
  AIC_CNTL 0; the legacy CRTC (not AVIVO); the BIOS "ATI MOBILITY RADEON 9600", product GL10. VBE 2.0 with 65 modes,
  13 sizes at 24 bits packed beside 13 at 32; the panel 1400x1050 (the modes above 1024x768 marked not on the current
  display). ~/bench-archive/t42pro.
- **RV1, the 2D engine:** DTWOD byte-exact at 8, 16 and 32 bits (22 of 22). At 24 bits (GMC datatype 5, RGB888, the
  BIOS's packed modes) fills come out partly unwritten and copies hang the 2D engine (RBBM_STATUS 8802C101); DTWOD's
  recovery brings it back (00000140) and 16 bits pass after. X.org's driver offers no 24-bit 2D on the Radeons either.
  24 bits stay out of the device's modes (16 and 32 only, `rg/radeon.c`); GLOS was told not to offer 24 on a Radeon.
- **RV2, the command processor through the AIC's GART** (cp.c's AGP R300 branch from D6-0, run for the first time):
  the R300 microcode from a 64 KB ring in conventional memory, the GART's range above the frame buffer's (0x28000000,
  MC_AGP_LOCATION moved off it and put back at the stop), FORCE_VAP's clocks forced on (SCLK_CNTL 7FFA -> A17FFA), the
  first fetch within the check. DTWOD `16 ring` byte-exact.
- **RV3, 3D by the R300 family's layer:** DTRI3's every scene passes first time, by register writes and through the
  ring: the triangle (72,322 of 72,322 inside lit, none of 231,098 outside; the centroid and corners exact), depth,
  the texture (65,536 texels exact), the environments (one and two units), blending and the alpha test, Z24S8 stencil
  (297,123 bytes exact), fog, mipmaps and bilinear, 16-bit colour with 3D_DRAW_IMMD_2 packets. RGDEV 8/8 at 16 and 32
  bits in a machine (the device's ring and its system-memory vertex area through the AIC's GART).
- **DTRI3 speed=1** (20,000 triangles of 8 pixels, timed to idle):

  | Way | Triangles/s | (the X550, a P4 3.06, PCIe) |
  |---|---|---|
  | register writes | 326,328 | 9,023 |
  | the ring, a register packet a dword | 326,701 | 1,490,757 |
  | the ring, 3D_DRAW_IMMD_2 | 492,684 | 5,558,644 |

  The ring's packets come through the AIC's GART over PCI (AGP isn't enabled): about 2 MB of vertices in 40.6 ms,
  48 MB/s, which looks like the PCI fetch's limit (not measured apart), where the X550 fetched over PCIe. Register
  writes are 36 times the X550's (each after a read of the FIFO's room: a PCI read here, a PCIe round trip there).
- **DOS-GL's conformance, main's code first** (16 bits, the CPU path): 63 drawn tests pass, 20 skip for what the R300
  family wasn't offered, and two fail: t53 and t85, projective coordinates divided at the vertices (`proj_tex`, D10's,
  was the R400's and R500's only).
- **The RV350's own flag** (`RADEON_RV350` on the AGP RV350s' IDs): what t42pro proved is offered there and not on the
  PCIe RV370/RV380, which share the core but no bench has run D1-D10 on (the X550 died first); the R400 and R500 paths
  are unchanged. Offered on the RV350: D1's anisotropy to 16:1 and the LOD bias, D10/D10b's framebuffer objects, depth
  textures, the border clamp, projective coordinates, packed depth and stencil, levels as targets, blits, and cube
  maps and rectangles drawn by programs (`dgl_prog_route_tgt`). Multisampling (D3) stays the R500's.
- **Then, everything on t42pro, in machines:**

  | Run | Drawn and passing | Skipped (why) |
  |---|---|---|
  | 16 bits, the CPU path (`DGL_TNL=0`) | 63 + the 16 newly offered | t33, t45, t59 (no stencil), t34, t65, t74 |
  | 32 bits, the CPU path, write-combining off | 82 of 82 | t34, t65, t74 |
  | 16 bits, the engine (`DGL_TNL=1`), write-combining on | 79 of 79 | t33, t45, t59, t34, t65, t74 |
  | 32 bits, the engine, write-combining off | 82 of 82 | t34, t65, t74 |

  The 16 newly offered: t36, t37, t42, t51-t54, t66-t72, t81, t85. The skips: t34 the soft renderer's, t65 NPOT,
  t74 multisampled FBOs (not offered). The manifest needed nothing new: t52_1's r300 entry (LINEAR on a compare
  texture: the filtered depth compared) holds at 3.909% every run, as on the X700. The engine drew where asked
  (`DGL-R300 the card's own transform draws`). (`DGL_TNL_MINV`, asked for, is the R100/R200 and NV1x back ends'; the
  R300's reads none.)
- **RV4, write-combining** (DWC, GLOS's `glos mtrr lfb on`: E0000000, 32 MB, then off again):

  | | Uncached (GLOS's today: `unchecked-card`) | Write-combining |
  |---|---|---|
  | Dwords, 2 MB | 52 MB/s | 176 MB/s |
  | 16-bit stores, 2 MB | 26 MB/s | 176 MB/s |
  | A 640x480 16-bit frame copied in | 11.6 ms | 3.4 ms |
  | Read back, 2 MB | 8 MB/s | 6 MB/s |

  Read-back after the flush and the engine's copies of what the CPU had just written: 0 wrong either way. The HAL's
  checked list (`mtrr.c`, `radeon/chip.c`) has it now; for GLOS's `write_combining = auto` list: 1002:4E50 (and the
  RV350 IDs with it).
- **RV5, Glide on the r300 back end** (unchanged; the device's double-buffered 16-bit window, flips in the stream):
  conformance 26 of 27, most exact (worst 0.3% in t17), t22's frames missing for want of a capture device as on every
  bench. The replays against the emulated Voodoo's frames (40 levels, 5%): GTA's 60, 150, 240 and 295 with no pixel
  past 40 (worst 36), 44.2 fps with every swap held to the retrace (295 waits, 295 flips queued, no time-out);
  Screamer Rally's 60, 150, 250, 300, 340 and 380 at most 0.22% past 40 (frame 250), 41.1 fps, 380 flips queued.
  The X700's and the M7's figures, the same.
- **RV6, games and the engine's default** (640x480 16-bit unless said, `DGL_VSYNC=0`, `DGL_STATS=1`, GLOSBench's
  commands; the data the owner's, in C:\GLOS\DGL\GAMES; binaries linked against this branch, a9ab2fb's library):

  | Run | Write-combining | CPU path (`DGL_TNL=0`) | The engine (`DGL_TNL=1`) |
  |---|---|---|---|
  | GLQuake demo1 | on | 182.6 fps (186 on two repeats) | 130.7 |
  | GLQuake demo1 | off | 177.0 | 126.3 |
  | GLQuake demo1 `-mtex` | on | 187.6 | |
  | GLQuake demo1 1024x768 | on | 80.6 | |
  | Quake 2 demo1 | on | 101.0 | 59.5 |
  | Quake 2 demo1 | off | 93.9 | |
  | FW1 (800x600x16, HIGH, `FW_ENGINE=0`: 4,791 triangles a frame) | on | 172.3 | 189.9 |
  | FW1, the same | off | 172.3 | 92.1 |
  | FW1, Fifth Wheel's own engine paths (far 400 m, 6,232 triangles) | on | | 171.9 |
  | FW1H (800x600x32, real shadows, zoom 2, `FW_ENGINE=0`) | on | 106.1 | 105.8 |
  | FW1H, Fifth Wheel's engine paths (far 400 m) | on | | 99.4 |
  | Duke3D demo 1 (Polymost, the Atomic Edition's demos, a tic a frame) | on | 268.3 | 259.3 |
  | Duke3D demos 2 and 3 | on | 282.6, 281.9 | |

  **The engine stays off by default on the RV350** (as on the whole R300 family; `DGL_TNL=1` turns it on): it loses
  28% in GLQuake and 41% in Quake 2, wins 10% only in FW1 with write-combining, and loses 47% there uncached (GLOS's
  state for the card until its list has it). Most likely the bus: with AGP off the ring and the engine's vertex area
  are fetched over PCI through the AIC's GART (DTRI3's 48 MB/s), and the engine's vertices (four floats a stream,
  object space) are larger than the CPU path's window vertices. AGP (the 855PM's GART) would change that: not tried.
- GLQuake's frame-200 shot (its `crc=`) differs from run to run with the same settings: two repeats differ in 1,560
  pixels, all but four within 16 levels, in the particles; against a run an hour earlier the view itself is a little
  off (the timedemo's view follows the real time between messages). Not a pattern of stale texels. The picture checked
  by eye: lightmaps, textures, particles, the status bar.
- Quake 2 says `DGL-WARN non-finite vertex` once (a primitive dropped, nanguard's), on both paths.
- Duke's demos played to their ends, the player's place at all 80 of v1.5's checkpoints the original's (the
  `atomic-ref.json` check of DOS-Ports' bench.sh, on each run's DUKE-HASH lines; the jobs were bench.sh's, run by hand
  while the host was kept quiet, so its Linux-playback hash comparison is still owed).
- **Still owed on t42pro:** the owner's watch (DCURSOR and DFLIP on the panel, a live Glide game, a DOS-GL game);
  the panel's own modes (the RMX scaler, as the T42 M7's: GLOS's custom modes); Echoes' ECHB (its OK); AGP mode (the
  855PM's GART, so the ring and the vertex area are fetched by AGP: the engine's default could change with it);
  multisampling on the R300 family (D3 is the R500's); GLOS's `write_combining = auto` list (1002:4E50, above).

## The command processor in GLOS's machines (t42pro's RV350, 2026-12-17)

Fifth Wheel's gloss profile on t42pro (2026-12-16) found every Radeon DOS-GL program that asks for the vertex area
drawing by plain register writes whenever it ran in a GLOS machine: `DGL-RADEON no command processor`. In a machine
VDS is present and the card's memory isn't write-combining, so `rg/radeon.c` asked for the 64 KB ring and a 256 KB
vertex area, and `cp.c` locked the block a page at a time (`vds_lock_pages`): 82 locks for the GART's entries, where
GLOS gives a machine 32 in all (`kernel/vm/vds.h`, `VDS_LOCKS`; the 33rd lock answers 03h). VDS refused the ring's
pages (`DGL_RADEON_CPTRACE`), and the program drew without it: FW3H's couple 42.9 fps by register writes, 247.5 with
the ring (`DGL_RADEON_VAREA=0`: 18 locks). Glide asks for no area and was unaffected.

- **`vds_lock_map`** (`hal/src/vds.c`): a region's pages in as few of VDS's locks as it allows, each page's physical
  address for a GART: the whole region at once (8103h, one lock where it is contiguous physically: plain DOS's
  conventional memory under EMM386 or QEMM, a GLOS machine's one run of frames), else VDS's scatter/gather (8105h,
  one lock, its runs listed in the EDDS; 8106h gives it back), else its runs one by one (8103h each, the run VDS's
  answer to the rest: 01h and the bytes that are contiguous), else a lock a page (`vds_lock_pages`, as before).
  Without VDS (plain DOS without a memory manager, GLOS's system VM) nothing is locked and each page's address is its
  linear one, as before. `test_vds` runs it on models of the hosts: none, EMM386's conventional memory, a GLOS
  machine in one run and in pieces (32 locks), a host without 8105h that says how much is contiguous, and one that
  says nothing.
- **`radeon_cp_init`** locks its block that way; VDS refusing the whole, the vertex area is halved, then dropped,
  before the ring is given up. `DGL-RADEON dma 2/3 vds one/1 ...` says the way and the locks, and the area asked for
  (`asked 256 KB`). `DGL_RADEON_CPTRACE=1` logs `radeon_cp_init`'s steps (DGL-CPTRACE).
- **No vertex area by default on an R300-family chip whose engine is off** (the R300 and the RV3xx: `DGL_TNL=1`
  turns the engine on there, D6 and t42pro's RV6): nothing else reads it. `DGL_TNL=1` or `DGL_RADEON_VAREA=n` asks
  for it as before. The R400 and R500 families, whose engine is on, and the R100s with the engine keep it.
- **On t42pro, in a machine** (FWHEEL.EXE started by its bare name after a CD): the block in one lock (`vds one/1`),
  the ring up, the first fetch done, with no area (the default), with `DGL_RADEON_VAREA=256` (82 pages, one lock) and
  with `DGL_TNL=1` (the engine's vertices from the area: `DGL-R300 the engine's vertices from memory (system
  memory)`, FW's autopilot 300 frames, no hang).
- **Two smaller costs from the same profile:**
  - `r300tri.c` keeps what the chip has of the layout (`r300_layout_vec`'s vector count) and of the fixed function's
    fragment program (`r300_fprog`'s stages, the layout's fog, the fog's mode), and sends neither again while
    unchanged: the back end's full validate sent both every time, 47 of its about 81 register writes with one unit
    (the layout's 34, the program's 13). Their waits for the engine are still sent. Every other function there that
    writes the layout's registers (`r300_3d_init`, `r300_tri0_state`, `r300_tex0`, the engine's `r300_tcl_on`,
    `_streams` and `_load`) or the unit's program and `TX_ENABLE` (`r300_fprog_env`, `_load`, `_glide`,
    `r300_tx_enable`) forgets it. The R400 and R500 paths share it.
  - `vertex.c`'s generated texture coordinates are made for unit 1 only when it draws (2D, cube map or rectangle on)
    or a fragment program reads them: Fifth Wheel's gloss (unit 0's sphere map alone) ran unit 1's matrix and a
    divide a vertex. Unit 1's coordinates are left as given otherwise (`test_progff` checks it). GLQuake's path (no
    generation) and `dgl_transform`'s own code are unchanged; the branch's .text grows 1,440 bytes before the hot
    block (`.text.hot`), which moves as one (QDOSDGL's 1,091 functions from there all at +1,440: 16 bytes past a
    64-byte line).
- **Fifth Wheel's FW3H on t42pro, in a machine** (`-nosound -novsync -fixed -job 6:0:0 -autojob -highlights -detail
  high -dbtest FW3H`, 640x480 16-bit, `DGL_VSYNC=0`; frames a second for the coupling, the town and the dock; each
  build twice where two are given, the same to 0.05; draws a frame FW-STAT's average): FW before its gloss
  (6c9d55a), with it (74c5b3e), and its branch glossfast (6a00c44: the reflection's coordinates made by the game, a
  draw a mesh):

  | FW | main, no CP (12-16) | main, CP (`DGL_RADEON_VAREA=0`) | this branch (CP) | this branch, `DGL_RADEON_RING=0` | draws |
  |---|---|---|---|---|---|
  | 6c9d55a | 43.41 / 26.98 / 49.14 | 249.19 / 179.07 / 235.77 | 254.35 / 182.80 / 242.90 | | 40 |
  | 74c5b3e | 38.09 / 24.54 / 46.94 | 229.78 / 167.46 / 232.17 | 235.07 / 169.78 / 234.65 | 39.10 / 25.08 / 48.94 | 45 |
  | 6a00c44 | | | 223.51 / 165.06 / 232.41 | 36.30 / 23.99 / 47.37 | 40 |

  The ring, now on by default in a machine: 4.9 to 6.9 times the frames. The two smaller fixes: +1.1 to +3.0% with
  the ring (main's library with the ring against this branch's, FW's same builds). The gloss with the ring: +0.32 ms
  a frame coupling, +0.42 town, +0.15 dock; glossfast +0.54, +0.59 and +0.19 (slower than the gloss as merged, with
  the ring and without it).
- **GLQuake demo1** (DOS-Ports' QDOSDGL linked against each library, GLOS Bench's Q1D1 arguments: 640x480 16-bit,
  `DGL_VSYNC=0`; in a machine, no write-combining there): main 29.74 fps (twice; the timedemo's own 29.10 and
  29.12), drawing by register writes; this branch 181.96 and 181.92 (158.25 and 160.87), through the ring.
- **DOS-GL's conformance, 16 bits:** in machines (`run.py --bench t42pro --in-machine`, new: each test started by
  `COMMAND /C`), every test with the ring and its block in one lock (`vds one/1`): 63 pass, 20 skip (t33, t45, t59: no
  stencil at 16 bits; t34 the soft renderer's; t65 NPOT; t74; the 14 D1/D10 tests the RV350 isn't offered on main),
  t53 and t85 fail, every frame's count of wrong pixels the system VM's. In GLOS's system VM (no VDS; how the
  conformance had run on t42pro before, though started by bare names: GLOS keeps a RUN.BAT that starts a DOS-GL
  program beside it in the system VM, `shsess.c`'s `batch_runs_glos`): 63 pass, 20 skip, t53 and t85 fail. The two
  fail on main the same, to the pixel (83,679; 54,798 and 20,688 off): projective coordinates divided at the vertices,
  `proj_tex` being the R400's and R500's (the rv350 branch offers it to the RV350).
- **Plain DOS** (no Radeon in 86Box: by construction and `test_vds`): without a memory manager nothing changes (no
  VDS: linear addresses, no locks); under EMM386 or QEMM conventional memory is normally mapped as it is (contiguous),
  so the block takes one 8103h lock where it took one a page, and the other ways remain where it isn't.

## The attach (GLOS's desktop through its loadable radeon module, 2026-12-17)

GLOS's desktop draws through a family's 2D engine, the family's code a loadable kernel module (GLOS's
`docs/v1/desktop-2d-plan.md` and `loadable-drivers-plan.md`, K5): GLOS sets the mode, the module's start says by PCI
ids whether the card is its family's, and its attach puts the engine on GLOS's screen. The ViRGE's was the first
(docs/s3.md, "The attach"), the Permedia 2's the second (docs/3dlabs.md); the Radeon's is the third, for every chip the
layer drives (R100: RV100, RV200, M7; R200: RV280; R300: RV350, RV370, RV380; R400: RV410; R500: RV530), proven on
t42pro's Mobility 9600 (RV350), the rest by review.

- **The API** (`hal/include/rg/radeon_dev.h`, `hal/src/rg/radeon_attach.c`): `const rg_device *rg_radeon_attach(const
  rg_attach *a)`, `void rg_radeon_detach(void)`, `int rg_radeon_pci_match(unsigned vendor, unsigned device)` (1002 and
  every ID of `radeon.h`'s `RADEON_CHIP_LIST`, by ids alone: not the cards' second functions, 4E70 and the like) and
  `const char *rg_radeon_attach_why(void)`, as the s3's. Beside them the surface rule, `int rg_radeon_pitch_ok(uint32_t
  pitch_bytes, uint32_t bpp)` and `uint32_t rg_radeon_pitch_bytes(uint32_t width, uint32_t bpp)` (the smallest pitch of
  the rule holding `width` pixels), and `void rg_radeon_attach_skips(uint32_t *calls, uint32_t *targets)` (below).
- **What it does:** no BIOS, no mode set, no PCI configuration written, no VGA register, no PLL (the RV100's 5 ms after
  each PLL access never arises), no reset (GLOS's settle, `rg/settle.h`, owns those: a write into a full FIFO holds the
  PCI bus). The card is the Radeon whose BAR 0 holds `phys`, the nearest at or below it of the layer's chips (class
  0300, function 0, buses 0-7), found by configuration reads; its registers (BAR 2's first 32 KB: the RV350's whole
  register window, and every register the attach and the 2D touch lies below it) mapped through the port's
  `sys_map_phys`; the frame buffer isn't (below). Reads only, then: the registers answering, the memory (the caller's
  figure, else CONFIG_MEMSIZE), the screen inside the CPU's window (CONFIG_APER_SIZE) and the memory, the command
  processor off (CP_CSQ_CNTL's mode 0: a program's ring would race the register writes), the engine idle within 100 ms
  (RBBM_STATUS: its FIFO's 64 entries free, not active; bounded by a count of reads too). Only then is the layer the
  attach's: MC_FB_LOCATION's start read (the R500's through MC_IND), and the 2D engine's state for the screen written
  as `radeon_set_mode`'s second half leaves it (`chip.c`'s `engine_init`: X.org's RADEONEngineInit and -Restore)
  without its soft reset: the R300 family's tiling, pipes and 2D cache mode, the default pitch-and-offset, host data
  little-endian, the widest scissors, the colours, every plane written (16 writes at most into a FIFO found empty),
  then a sync. `rg_radeon_detach` syncs, hides the cursor if its hooks showed it and unmaps (the cursor's page first:
  GLOS's kernel takes back only its last device mapping); safe twice, and an attach detaches the one before. The
  attach's and the detach's waits for the engine are bounded by a count of register reads as well as the clock, as
  `settle.c`'s are (GLOS's clock is the timer's ticks, which stand still with interrupts off, as in a mode set from a
  trap); a detach finding the engine stuck doesn't wait on it (the settle's). The drawing hooks' waits are
  `engine2d.c`'s, bounded by the clock alone, as the s3 module's are: GLOS calls them with interrupts on.
- **The chip's address space:** the 2D engine addresses memory as MC_FB_LOCATION's start plus a card offset (t42pro's
  BIOS leaves 1FFF0000: the engine's memory at 0; athlon64's X1650 has it at C0000000). The attach takes the screen's
  card offset as `phys` less BAR 0 and adds it to every surface's offset; `engine2d.c`'s pitch-and-offset word puts the
  chip's address of the offset's kilobyte in it and the part below 1 KB in x, as whole pixels.
- **The rule for every surface** (the pitch-and-offset word; the widest scissors, DEFAULT_SC_*_MAX 8191): its pitch a
  multiple of 64 bytes, at most 255 x 64 = 16320 (`rg_radeon_pitch_ok`); its first pixel a whole pixel from the card's
  memory's start, inside it; x (with the pixels the offset's part below 1 KB adds) plus the width, and y plus the
  height, at most 8191; 8, 16 or 32 bits. The attach refuses a screen that breaks it. The hooks can't refuse, so a
  target that breaks it turns the drawing hooks off until the next good one, each call skipped and counted
  (`rg_radeon_attach_skips`; nothing drawn, never anywhere else); so is a copy whose source breaks it. A caller that
  keeps to the rule (GLOS's rgdesk with the limits below) has none. **1400x1050's VBE pitches (2800 bytes at 16 bits,
  5600 at 32) and 800x600x8's (800) aren't multiples of 64**: on those modes the CPU draws, unless GLOS sets a pitch of
  the rule (VBE 4F06, or its own modes: 1408 pixels, `rg_radeon_pitch_bytes`).
- **Depths:** 8, 16 and 32 bits, each proven on t42pro's RV350 by DTWOD and RATTACH (below). **24 is refused**, with
  its reason: the engine's packed RGB888 draws fills partly unwritten and hangs on copies (RV1, above); X.org offers
  none. **15 is refused** too: the engine's ARGB1555 is the layer's (`radeon_set_target`), but no run has checked it.
- **Refused:** 24, 15 or another depth; a screen past 8191 x 8191 or x; a pitch short of the width, not a multiple of
  64 or past 16320; no Radeon of the layer's on PCI, or none whose BAR 0 holds the screen; the first pixel not a whole
  pixel from the memory's start; memory decoding off or no register BAR; the registers' mapping refused or reading all
  ones; the screen past the CPU's window or the memory; the command processor on; the engine busy for 100 ms, or not
  idle after its state. Each with its reason (`rg_radeon_attach_why`), each leaving nothing mapped.
- **The device it gives:** `target`, `clip`, `fill`, `copy`, `copy_from`, `image`, `mono`, `cursor_load`,
  `cursor_colours`, `cursor_show`, `cursor_move`, `idle`, `sync`, `caps`, `info`, `surface` (the screen as
  `RG_SURF_FRONT`); the rest NULL. Offsets count from `phys`, as the s3's. **Flags: `RG_DEV_IMAGE_SCREEN_ONLY`** (4u,
  new in `rg/device.h`): images are the CPU's, as the layer's `radeon_image` (the engine idle, the rows written, the
  write-combining buffers out, the last dword read back, the destination cache flushed), through the caller's mapping
  of the screen (`rg_attach.fb`, its pitch x height bytes: GLOS maps no more, and its kernel has 40 MB of device
  mappings for everything); an image into any other surface draws nothing, counted. GLOS's rgdesk gives the device only
  surfaces inside the screen, so it never meets the gap. The engine is waited for before an image only when it was
  given work since the last wait, and the flush after the CPU's writes waits for the next engine work or sync (GLOS's
  `gfx_image` sends a row of 256 pixels at a time). Transparent mono is the engine's MONO_FG_LA, byte-exact in DTWOD
  on every family since RD1: no `RG_DEV_NO_MONO_TRANSPARENT`. A picture wider than the layer's 2048 goes in strips.
- **Copies between two surfaces that overlap** (two of one screen, as GLOS's windows are: the layer's `copy_from`
  copies left to right and top down, right only for two surfaces apart): the attach puts the two rectangles in one
  frame of their pitch, its rows starting at the one's first column or the other's (whichever holds both rectangles'
  rows whole and doesn't start before the memory), and copies within it, the layer then choosing the direction. Two
  rectangles whose rows no frame holds (interleaved: not two of one screen) are skipped and counted. t42pro found the
  frame's first form wrong: the screen onto itself with the destination in the memory's first row and the source to
  its right needs the destination's columns (RATTACH seed=7, `copy-from screen 556,66 -> 470,-7`).
- **The cursor** (64x64, 2 bits a pixel; colours 0xRRGGBB; moved by its top left corner, up to 63 pixels off the top
  or the left): the CRTC's on R100 to R400 (`cursor.c`'s sequences: the AND and XOR masks 8 bytes each a row, CUR_OFFSET
  the image's card offset and 16 bytes a row more for each row cut off the top, CUR_CLR0/1, CRTC_GEN_CNTL's CUR_EN),
  its 1 KB image at the caller's offset (1 KB aligned, inside the CPU's window, outside the screen); AVIVO's D1 cursor
  on the R500 (by review only: a 64x64 ARGB image at the top of the CPU's window, 16 KB, which GLOS's vramres already
  keeps off its lending; the caller's offset unused; its registers written directly, so the detach hides it even with
  the engine dead). The attach maps the image's page (4 KB, or 16 KB) through the port, keeps it until a load
  elsewhere or the detach, and writes the image through it. `cursor.c` itself isn't in the module (its image goes
  through `radeon.fb`, which the attach doesn't map).
- **The module** (`make kmod-radeon`, `build/kmod/radeon.o`): `hal/src/rg/radeon_attach.c` and the layer's `chip.c`
  and `engine2d.c`, with `hal/src/radeon/nocp.c` in place of `cp.c` and `tri.c` (the command processor never running,
  no 3D drawn: DOS memory, VDS, the GART, the microcode and FPU code stay out), each with GLOS's kernel flags, combined
  with `ld -m elf_i386 -r -S`. 21,729 bytes of code, 5,505 of read-only data, 12 of data, 1,632 of bss (28.2 KB);
  R_386_32 and R_386_PC32 relocations alone. Its undefined names: `memcmp memcpy memset sys_delay_us sys_dos_alloc
  sys_inb sys_inl sys_map_phys sys_outl sys_real_ptr sys_rm_int sys_time_us sys_unmap_phys sys_wc_fb`, every one in
  GLOS's K5 `kernel/kexports.list` (the BIOS's and the frame buffer's are `chip.c`'s find, map and mode code, which the
  attach never calls). Two of the layer's paths are left out of GLOS's builds (`MGA_GLOS`): `chip.c`'s TSC timing of
  the R500's mode 3 (a 64-bit division, libgcc's `__udivdi3`, which modules can't have) and `engine2d.c`'s R200 ring
  path for mono (the command processor's, and its 16 KB packet buffer). DOS-GL's and Glide's objects are unchanged:
  `chip.o` and `engine2d.o` compile byte for byte as before. The host tier builds the module.
- **Host:** `test_radeon_attach` (the PCI ids, the pitch rule, every refusal and that each leaves nothing mapped and
  writes no PCI configuration; a model of the 2D engine's fills, copies in DP_CNTL's direction and MONO_FG_LA host
  data, the pitch-and-offset words read back through MC_FB_LOCATION, and of the card's memory, which is also the
  caller's mapping; the drawing through the hooks alone at 8, 16 and 32 bits with the screen at the memory's start and
  192 KB + 256 bytes in, MC_FB_LOCATION at 0 and at 20000000, the RV100's and the R500's (MC_IND's C0000000) against
  `sw2d.c`, a window inside the screen for overlapping copies, the screen onto itself from its corners and t42pro's
  first-row case, a picture wider than 2048, targets the engine can't address and images off the screen skipped and
  counted, the program's state the attach must set (a write mask, small scissors, big-endian host data), the legacy and
  AVIVO cursors, the detach). `RA_SEED=N` runs another sequence, `RA_EACH=1` names the first operation that differs.
- **RATTACH** (`tests/radeon/dtwod.c` built with `DTWOD_ATTACH`, as VATTACH is VTWOD; GLOS's window mark, so it runs in
  the system VM): the mode set as GLOS sets one (the BIOS's VBE mode and nothing of the layer's), the engine's 2D state
  then left as a program might leave it (DP_WRITE_MASK 00FF00FF, the default scissor at 100,100, the scissors at
  5,5-50,50, host data big-endian, the pitch-and-offsets elsewhere, the R300 2D cache not flushing itself), the test's
  register mapping let go, the screen attached by its address, pitch and depth alone, DTWOD's cases through the hooks
  alone against `sw2d.c` with a window inside the screen at its pitch (overlapping copies both ways) and a picture
  2100 wide; images into the surfaces off the screen counted as the device's to skip (a skip it wasn't owed is named
  at once, `RATTACH-OP`); then a target of a 600-pixel pitch and an image off the screen (skipped, counted, nothing
  drawn), at 16 bits the cursor's hooks (CUR_OFFSET, the position and offset registers, CRTC_GEN_CNTL, the colours and
  the image's 1 KB read back, then moved off the top left), and the detach (idle, unmapped, the cursor hidden). At 32
  bits the screen is 192 KB and 256 bytes in (`phys` E0030100: the offset's part below 1 KB in x). First, ten screens it
  must refuse. `RATTACH [8] [16] [32] [ops=N] [seed=N] [each] [base=MB] [size=WxH]`.
- **Found on the card:** DP_WRITE_MASK reads back 0 on the RV350 whatever was written, and DP_DATATYPE's host
  byte-order bit doesn't read back (its low bits follow the GMC's datatype): RATTACH's first run took them for unset.
  They are checked by the drawing instead (a write mask or big-endian host data left would spoil fills and mono).
  And GLOS's DPMI maps a physical range at one linear address however often it's asked: the attach's map of the
  cursor's page was the test's frame buffer mapping again, and its unmap took the whole of it (the next depth's first
  write faulted at E0030100). RATTACH maps its frame buffer again after the cursor's case; GLOS's kernel
  (`mm_dev_map`) gives each mapping its own addresses, so the module doesn't meet it.

**On t42pro (the Mobility 9600, 1002:4E50, GLOS API 2.35, `--direct`, 2026-12-17):**

| Job | Result |
|---|---|
| `DTWOD 8 16 32` (the layer, before the attach) | 22 of 22: every case byte-exact at 8, 16 and 32 bits |
| `RATTACH` (first run) | the attach at every depth, then its own check failed: DP_WRITE_MASK and DP_DATATYPE's byte order read back as unset (they don't read back: below) |
| `RATTACH` (second) | 8 and 16 bits all PASS, the cursor too; then a page fault writing the 32-bit screen (GLOS's DPMI and the cursor's mapping: below) |
| `RATTACH seed=7 ops=1500` | 36 of 37: mixed-8 FAIL, one copy skipped that wasn't owed (`RATTACH-OP 8 bits, on screen: copy-from screen 556,66 -> 470,-7 82x104 SKIPPED`: the overlap's frame, fixed) |
| `RATTACH` (the final build) | 37 of 37: refuse; 8, 16 and 32 bits each mode, attach, fill, copy, copy-from, mono, image, mixed, bad-target, image-off, detach; cursor-16; engine-idle |
| `RATTACH size=1024x768` | 37 of 37 (pitches 1024, 2048 and 4096; the cursor's image at 280000) |
| `RATTACH 16 32 size=800x600` | 26 of 26 (pitches 1600 and 3200; 800x600x8's 800 isn't the rule's) |
| `RATTACH seed=7 ops=1500` | 37 of 37 |
| `RATTACH seed=3 ops=1500 size=1024x768` | 37 of 37 |
| `RATTACH`, `RATTACH seed=5 ops=1000 size=1024x768` (the attach's and detach's waits bounded by reads too: 28c5ee0 and that) | 37 of 37 each |

Each run: the 2D state as a program might leave it before every attach (DP_WRITE_MASK 00FF00FF, the default scissor at
100,100, big-endian host data) and the attach's own set fixing it (the cases byte-exact); CP_CSQ_CNTL 0 and
RBBM_STATUS 00000140 (idle) at every attach and after every detach; MC_FB_LOCATION's start 0; the images into the
surfaces off the screen each skipped and counted as owed (8 to 73 a mixed case); the cursor's registers and image
read back exactly (CUR_OFFSET the image's card offset, 21 rows on, 16 bytes each, after a move to -10,-20; CUR_EN
clear after every detach). Logs: `out/bench/t42pro/{dtwod,rattach*}-*/`, kept in
`~/bench-archive/t42pro/rattach-2026-12-17/`.

- **What GLOS's glue needs** (its `kernel/gfx/radeon_kmod.c`, the s3's twin; `GFX_KMODS += radeon:N` and
  `KMOD_RADEON_SRCS` as this Makefile's, built with `-DMGA_GLOS=1`): start by `rg_radeon_pci_match` over class 03
  cards; attach copying `gfx_attach` across field for field (bpp 8, 16 or 32 attach; 15 and 24 are refused with a
  reason; vram_bytes 0 is fine); detach. Its `gfx_mod` limits: **align 1024** (rgdesk then moves each surface's start
  back to its kilobyte, so the engine's x is rgdesk's x and coord_max holds), **pitch_mult 64, pitch_max 16320,
  coord_max 8191**. The screen's own pitch must be a multiple of 64 bytes (`rg_radeon_pitch_bytes` for GLOS's own
  modes; 1400x1050 by VBE isn't). The cursor: 1 KB of the card's memory outside the screen, 1 KB aligned and inside
  the CPU's window (R100 to R400), the offset counted from the screen's first pixel; the R500's needs nothing (vramres
  keeps its place). A `sync` of -1 means the engine stopped (`radeon_dead`: every later hook draws nothing): rgdesk
  should detach and let the CPU draw until the next mode set (the settle resets the engine). Per family: nothing for
  the R100s (no PLL is touched); the R300 and R400 the same; the R500's display is AVIVO (the cursor is D1's) and its
  memory map MC_IND's (index 4, the RV530's: the only R500s the layer knows).
- **What a watched desktop session needs:** the owner watching GLOS's desktop drawn through the module on t42pro
  (RATTACH reads the card's memory back, never the panel: the cursor's picture and the display start are unwatched);
  GLOS's glue and pack entry; and, with a DOS-GL program in a window, the command processor stopped whenever the
  desktop takes the engine back (the hooks write registers directly and the attach refuses only at its start: settle's
  `radeon_quiet`; DOS-GL's resync, `win_radeon.c`, starts its ring again when it gets the engine back), and a detach
  and attach again after any settle that reset the engine (the 2D state is written at the attach alone).
- **Owed:** the R100, R200, R400 and R500 families by review only (DTWOD proves their 2D engines; the attach's state
  and address space on them are the layer's own, but no RATTACH has run there); the R500's AVIVO cursor through the
  hooks; 15 bits (DTWOD has no 15-bit case); the owner's watch above.

## AGP for the RV350 on t42pro's 855PM (branch `rv350agp`, 2026-12-17; run on t42pro 12-17 and 12-18, below)

Today the RV350's ring and vertex area come through the AIC's GART by PCI cycles: about 48 MB/s (DTRI3's ring ways,
326,701 and 492,684 triangles a second against the X550's 5.56 million over PCIe), and the transform engine stays off
by default (GLQuake -28%, Quake 2 -41% with `DGL_TNL=1`, RV6 above). DPROBE found AGP 2.0 on the card (status
4F000217: 1x/2x/4x, sideband, fast writes) with its command 00000200: AGP is not enabled. The aim: real AGP, and a
measure of whether it pays.

### What the sources say

- **Intel's 855PM MCH datasheet** (252613-001, March 2003; read for facts), device 0: DID 3340h (device 1, the virtual
  AGP bridge, 3341h). APBASE 10h, a prefetchable BAR whose bits 27:22 APSIZE hard-wires to 0. CAPPTR 34h = E4h, a
  vendor capability, then the AGP one at A0h (ACAPID 00200002h, AGPSTAT A4h = 1F000217h: 32 requests, sideband, fast
  writes, 1x/2x/4x; AGPCMD A8h: one rate bit, AGPEN bit 8, SBAEN bit 9, FWEN bit 4, the rest reserved). AGPM 51h bit 1
  APEN: the aperture's global enable, 0 at reset, set "after the translation table in main DRAM has been initialized".
  AGPCTRL B0h bit 7: the GTLB on; clearing it flushes the GTLB. APSIZE B4h bits 5:0: 111111b 4 MB down to 000000b
  256 MB, "programmed by the MCH-specific BIOS before plug-and-play". ATTBASE B8h bits 31:12, "modified only when the
  GTLB is disabled". TOM C4h (bits 15:4 = address bits 31:20). ERRSTS C8h: OOGF bit 4 (an AGP access outside the
  aperture), IAAF bit 3 (outside it and into 640K-1M or above TOM), ITTEF bit 2 (an invalid table entry); ERRCMD CAh
  enables an SERR for each, PCICMD bit 8 for all of device 0. 1.6: "AGP semantic cycles to DRAM are not snooped on the
  host bus" (PCI semantic cycles are). 4.5.2: AGP PIPE#/SBA cycles "must reference main memory ... or Graphics
  Aperture range ... not snooped ... even if they fall outside of the AGP aperture range"; out of main memory a read
  returns address 0's data, a write is dropped. 4.3.2: a translated address must not be A0000h-FFFFFh. 4.1.8: the
  aperture lies above the top of memory, "non-cacheable in the processor caches".
- **FreeBSD's agp_intel.c and agp.c** (BSD-2-Clause, stable/14; facts only, no code taken): 0x33408086 is one of the
  845-class bridges whose aperture AGPM bit 1 enables; a table entry is the page's physical address `| 0x17`; the TLB
  flushed by writing AGPCTRL with bit 7 clear and then as it was; the GTLB enabled by `AGPCTRL | 0x80`; the aperture
  halved when its table can't be had; one command to the bridge and the card, its request depth the least of theirs;
  the table allocated write-combining.
- **X.org's xf86-video-ati 6.14.6 radeon_dri.c** (MIT): its AGP mode quirk list has t42pro's own pair, host bridge
  8086:3340 with the Mobility 9600 1002:4E50, subsystem 1014:0550: "Needs AGPMode 1" (Launchpad 195051), and the same
  chip on 855GM boards at 1x too; fast writes off unless asked ("will probably hard lock your machine"); AGP_BASE the
  aperture's bus address.
- **Linux 2.6.29's DRM radeon_cp.c** (MIT): for AGP, AGP_BASE (and AGP_BASE_2 = 0 from the R200 on), MC_AGP_LOCATION
  `((start + size - 1) & 0xffff0000) | (start >> 16)`, CP_RB_BASE the ring's address in that range, the PCI GART off,
  BUS_CNTL's bus-master disable cleared (the RV350 included); COMMIT_RING a memory barrier before the write index.
- **Not yet seen on t42pro:** the host bridge itself. No log here records 00:00.0 (GLOS's boot log lists the devices it
  claims or keeps quiet; `glos pci`'s output wasn't kept). The 855PM is what the machine should have (DPROBE: Pentium M
  6/13/6, ICH4-M); AGPPROBE reads it first.

### What GLOS gives a program for AGP (GLOS main, read 2026-12-17)

- **The bridge's AGP command, alone** (0:0.0's AGP capability +8): the system VM's writes are recorded and passed on
  (`ndm_agp_sysvm`), a full-screen machine with the card is lent it (`agp_bridge_out`), one owner at a time; GLOS puts
  it and the card's command back when the owner is switched away (written again on its return), at its end, or at a
  system-VM session's end. "No GART is touched (none on this path)". Every other write a machine makes to 0:0.0 is
  refused (`pci_cfg_out`: "not its card"); the system VM's other configuration writes go to the hardware as ever.
- **No chipset knowledge**: nothing in GLOS reads APBASE, APSIZE or ATTBASE.
- **Write-combining** (DRAW CACHE): in the system VM by the fixed MTRRs (64 KB units below 80000h, 16 KB to A0000h,
  one owner); in a machine by the PAT's entry 1 (t42pro's log: `GLOS-PAT entry1=wc`) on whole pages of one of its DOS
  blocks, one range a machine, given back at its end.
- **Before AGP goes off under a machine** GLOS quiets the card with `mga_engine_quiet`, which is the Matrox's alone:
  for a Radeon it returns at once.

### The design

`DGL_RADEON_AGP` (DOS-GL; never on by default until measured), or DTRI3's `agp=`:

| | `1` (or `gart`): through the 855PM's GART | `direct`: AGP cycles to the block's own addresses |
|---|---|---|
| The bridge | its GART: APSIZE made 4 MB (the table one page; FreeBSD's halving, the base checked unmoved), ATTBASE the block's table page, the GTLB on, APEN on; its AGP command | its AGP command only |
| Where it works | GLOS's system VM (a machine's writes to the GART are dropped; plain DOS has no DRAW CACHE) | GLOS's system VM, and a full-screen GLOS machine today (the AGP command is lent) |
| Needs | a known bridge (8086:3340) with its aperture placed | the 855PM's 4.5.2, ERRCMD/PCICMD not raising SERR on an access outside the aperture, the block's pages one run below TOM and outside A0000h-FFFFFh |
| The chip's range | 4 MB at the AIC's chip address (0x28000000 on t42pro), AGP_BASE the aperture's bus address | 8 MB there, AGP_BASE the ring's 4 MB boundary |

- **The rate**: `DGL_RADEON_AGP_RATE=1|2|4` at most; else X.org's quirk for the pair (t42pro's: 1x), else the fastest
  both status registers have. AGP 3.0 signalling is refused. Sideband only with `DGL_RADEON_AGP_SBA=1` and both having
  it; fast writes never. The card's command carries the request depth (the least of both: the 855PM's 32).
- **Coherency**: the 855PM doesn't snoop AGP reads, so the whole block (table, ring, spare page, vertex area) is made
  write-combining by GLOS's DRAW CACHE before VDS locks it, in whole 64 KB units from a 64 KB boundary (the block
  allocated 64 KB larger; 192 KB of conventional memory without a vertex area, where the AIC's way takes 76 KB). The
  write index is written after the CPU's write-combining buffers are drained (`radeon_wr`: a `lock or` before a write
  of CP_RB_WPTR while AGP fetches the ring; the DRM's barrier in COMMIT_RING); the start drains after the table and the
  no-ops. Without DRAW CACHE (no GLOS, or GLOS refuses): no AGP.
- **Fallbacks, each said** (`DGL-WARN DGL-RADEON agp (gart|direct) not used: <why>; the AIC's GART over PCI instead`):
  not an AGP R300-family chip; no room in the chip's address space; no host bridge, no AGP capability on either end;
  AGP 3.0, no rate in common; a bridge not known; the aperture unplaced; DOS hasn't the room in 64 KB units; DRAW CACHE
  refused; any GART register not reading back what was written (a machine: GLOS drops the write); the aperture's base
  moving as it shrank; the GTLB or APEN not staying on; the bridge's AGP command on already or not lent; the card's
  command not taking; the direct checks; and the first fetch not arriving in 50 ms (said with the bridge's ERRSTS).
  Every register written is put back first, then the AIC's way starts as before.
- **Put back** at the stop (the CP stopped and the engine reset first): AIC_CNTL, BUS_CNTL, MC_AGP_LOCATION, AGP_BASE
  and AGP_BASE_2 as found; the card's AGP command, then the bridge's; AGPM, the GTLB off, ATTBASE, APSIZE (APBASE
  checked), AGPCTRL as found; VDS's locks; the block write-back again; DOS's block freed. An engine that stays stuck
  through the recovery keeps everything as it is (a fetch in flight with AGP off may hang the bus); GLOS puts the AGP
  command back at the session's end.
- **Code**: `hal/src/agp.c` (`mga/agp.h`): the bridge read and decoded, the quirk list, the mode, the GART on, flushed
  and off, AGP on and off, the direct checks; port-neutral (configuration by `mga_pci_read32/write32`), so GLOS's kernel
  could build it. `cp.c`: `radeon_cp_init` tries the asked way, then its own (`cp_start`); the AGP steps cold. DOS-GL
  links agp.o apart (gl/Makefile's DGL_APART), the cold steps' code, strings and state in the cold sections. Measured on
  a DOS-GL example linked against main's and this branch's libraries: every hot function moves by the same +960 bytes
  (15 cache lines; none relative to another), the data +10,752 bytes; GCC's choices in cp.c's hot code unchanged (the
  drain sits in `radeon_wr`, not in `radeon_cp_flush`, whose inlining into `radeon_cp_advance` it would have changed).
  Glide's runtime links agp.c too (cp.c's references) but never asks for AGP.
- **Host test** `test_agp`: a model of t42pro's 855PM (the datasheet's register behaviours, APBASE's hard-wired bits)
  and its card, with GLOS's three ways of taking writes (the system VM's, a machine's, not lent): decoding, the quirk,
  the mode, the GART's order and its exact put-back, refusals leaving nothing changed, AGP's command order, the direct
  checks.
- **AGPPROBE** (`build/djgpp/AGPPROBE.EXE`, reads only): the bridge, its capability list, AGP status and command,
  APBASE/APSIZE/ATTBASE/AGPCTRL/AGPM, TOM, ERRSTS/ERRCMD and PCICMD's SERR enable, the AGP bridge's windows, the card's
  AGP status and command (configuration and the 0F5Ch/0F60h mirror) and AGP registers, GLOS's placement (SYS STAT's
  machine, VDS), and what each way would do.

### What GLOS would need (the GART in a machine; GLOS's call, not built here)

A program in a machine can't have the GART (GLOS drops its writes to 0:0.0 but the AGP command, rightly). Proposed,
for GLOS's review:

1. **DRAW AGP** (a new DRAW call, its number GLOS's), `struct glos_agp { size, op, address, bytes, aperture, offset,
   bridge, aperture_base, aperture_bytes, status_bridge, status_card }`:
   - `op` INFO (any program): the bridge's ID and whether GLOS knows its GART, the aperture as found, both AGP status
     words, and who holds AGP now.
   - `op` MAP: the caller's own DOS memory `address`..`bytes` (whole pages in one DOS block, already DRAW CACHE
     write-combining: refused otherwise, as AGP doesn't snoop) put into the aperture: GLOS owns the table (its own
     memory, sized to the aperture as found, so no APSIZE change), writes the range's frames' entries, keeps those
     frames locked while mapped, flushes the GTLB, sets ATTBASE/GTLB/APEN as needed; returns `offset`, the range's
     first page's bus address in the aperture (what the card's AGP_BASE and range then point at). One owner, the same
     rules as the AGP command's (the full-screen machine with the card, or the system VM's program); `GLOS_E_REFUSED`
     another holds it, `GLOS_E_FUNCTION` a bridge GLOS doesn't know or no aperture, `GLOS_E_ARGUMENT` not such a range.
   - `op` UNMAP: the entries back to a scratch page of GLOS's, the GTLB flushed, the frames unlocked.
   - GLOS's own duties: at the owner's end or kill, the card quiet first, then the AGP command back, then the entries
     dropped and the GTLB flushed before the frames go (GLOS's own note b of N6g.6c), the bridge's registers as GLOS
     found them; at a switch-away the entries may stay (the frames are still the machine's), AGP off as today.
   - `hal/src/agp.c` is written so that GLOS's kernel can build it (configuration access alone), as it builds
     `rg/vramres.c` and `rg/settle.c`.
   - The simpler alternative: lend the GART's four registers (APSIZE, ATTBASE, AGPCTRL, AGPM) to the AGP command's
     owner the way the command is lent, kept and put back the same way; DOS-GL's GART way then works in a machine
     unchanged, but GLOS must turn APEN and the GTLB off and ATTBASE back before the machine's frames go.
2. **A Radeon in `agp_put_back`'s quiet** (needed by `direct` in a machine today, and by any AGP Radeon): its CP
   stopped and idle (as `radeon_settle_regs`/`radeon_quiet_regs` do at a mode set) before the bridge's AGP command is
   put back, where `mga_engine_quiet` returns at once for a card that isn't a Matrox.

### The bench steps proposed (none run yet; the owner's OK, and DOS-GL's hold on t42pro, first)

Each in C:\GLOS\DGL (run.py's area), the laptop on mains power, the owner told before the first writing step.

1. **Read-only**: `AGPPROBE` in the system VM (bare name), then in a machine (`COMMAND /C AGPPROBE`): the bridge's ID
   (the 855PM's 8086:3340 expected), the aperture as the BIOS left it, AGPSTAT/AGPCMD, ATTBASE/AGPCTRL/AGPM, TOM,
   ERRSTS/ERRCMD and PCICMD's SERR enable, the card's AGP registers; the placement each way.
2. **Read-only**: `glos pci` and `glos log` saved to ~/bench-archive/t42pro (the bridge, and GLOS's AGP lines).
3. **Writing (AGP command only)**: `DTRI3 speed=1 agp=direct` in the system VM, 1x (the quirk's): the first fetch, the
   three ways' triangles a second against today's (326,328 / 326,701 / 492,684), the cells checked; GLOS's log for
   `GLOS-AGP system-vm on ...` and `off`. Skip it if AGPPROBE shows SERR enabled for an access outside the aperture.
4. **Writing (the GART)**: `DTRI3 speed=1 agp=1` in the system VM, 1x: the same, through the aperture; AGPPROBE again
   after it to see every GART register back as found.
5. **Writing**: `DTRI3 ring=64 agp=1` (and `agp=direct`) with `tex=1`, `env=2`, `depth=1`: pictures by AGP, byte-exact
   against the AIC's.
6. **Writing**: the same `agp=direct` in a machine (`COMMAND /C DTRI3 ...`): GLOS's `GLOS-NDOS agp ... bridge=...`
   lending, and `agp=1` there refused with its DGL-WARN (the GART not lent), the AIC's way after it.
7. **Writing**: games with `DGL_RADEON_AGP=1` (system VM) and `=direct` (machine), CPU path and `DGL_TNL=1`: GLQuake
   demo1, Quake 2 demo1, FW1/FW1H, Duke3D, each against the AIC's same build, two runs each, vsync off. Whether the
   engine's default on the RV350 should change is the question these answer.
8. **Writing, last and only with the owner's word**: 2x, then 4x (`DGL_RADEON_AGP_RATE=2`, `4`), each first by DTRI3
   speed=1: X.org's quirk says this exact pair needs 1x (Launchpad 195051); a hang there is the likeliest.
9. `DGL_RADEON_AGP_SBA=1` only if 1-7 pay and the owner wants it measured.

### Risks

- **A hang with no remote power**: t42pro's power is the owner's hand. The likeliest: a rate above 1x (the quirk);
  then a first fetch by AGP that never completes holding the card's bus so that even its register reads hang (the
  50 ms check can't help then); then SERR (an NMI) for an access outside the aperture or an invalid entry where the BIOS
  enabled it (AGPPROBE shows ERRCMD and PCICMD first; the direct way refuses itself if so).
- **Stale data by AGP**: AGP reads don't snoop; the block must really be write-combining (DRAW CACHE's answer is
  trusted) and drained before each write index (radeon_wr). A wrong ring could wedge the engine: DTRI3's checked scenes
  come before any game.
- **GLOS putting AGP off under a fetching RV350** at a switch-away or a kill in a machine (`mga_engine_quiet` is the
  Matrox's): don't switch away from a machine running `direct` until GLOS quiets a Radeon there.
- **Left state after a crash**: a program that dies with AGP on leaves the GART's registers as it set them (the
  aperture 4 MB, its table in freed memory, APEN on); GLOS's session end puts the AGP command back, and with AGP off the
  bridge ignores AGP operations, but the registers stay until the next run puts back what it found (that run's "found").
- **APSIZE after plug-and-play**: the datasheet expects the BIOS to set it; shrinking it is FreeBSD's way, and the base
  is checked unmoved, but nothing else on t42pro reads the aperture's size meanwhile (GLOS doesn't).

### On t42pro (2026-12-17, 22:20-22:45; system VM and machines, GLOS main 4d0d9464 + K3/K4, API 2.35)

Results in ~/bench-archive/t42pro/agp-20261217 (each job's serial.log, `glos pci`, GLOS's log after).

- **The bridge** (`glos pci`, AGPPROBE, the same in the system VM and in a machine): 0:0.0 **8086:3340 rev 03** (the
  855PM), subsystem 1014:0529, PCICMD 0106 (SERR enabled globally), capabilities E4h (09) then A0h (AGP 2.0);
  AGPSTAT 1F000217, **AGPCMD 00000001** (1x chosen by the BIOS, AGP off); APBASE D0000008 with **APSIZE 00: a 256 MB
  aperture at D0000000-DFFFFFFF**, ATTBASE 0, AGPCTRL 0 (GTLB off), AGPM 00 (aperture off), AMTT 20, LPTT 10; TOM 8000
  (2 GB), MCHCFG 0605, ERRSTS 0000, **ERRCMD 0000** (no SERR for any AGP error: the direct way allowed). 0:1.0 8086:3341,
  memory window C0100000-C01FFFFF, prefetchable E0000000-E7FFFFFF. The card: status 4F000217, **command 00000200** (AGP
  off, sideband enable set), MMIO mirror the same; AGP_BASE 0, AGP_BASE_2 0, AGP_CNTL 0, MC_AGP_LOCATION 27FF2000.
- **PCI baseline** (DTRI3 speed=1, system VM): registers 11,028, the ring a packet a dword 325,728, the ring
  3D_DRAW_IMMD_2 493,291 triangles a second (in a machine: 18,661 / 323,693 / 490,990).
- **Every AGP attempt refused at the card's command**, the same in the system VM and in a machine, `direct` and `gart`:
  `written 00000101/1f000101, read back 00000101/1f000301`. **The RV350's sideband enable (bit 9) stays set whatever
  is written** (rate, enable and the request depth take). The 855PM takes PIPE# or sideband, not both (datasheet 1.6),
  so on this laptop AGP is sideband's or nothing; Linux's, FreeBSD's and X.org's AGP code would all have chosen
  sideband here (bridge, card and requested mode all have it). Sideband waits for the owner's word, so nothing was
  measured by AGP. Each refusal put everything back and ran the AIC's way (494,291 and 494,535 IMMD_2 after the
  refusal: the same as without), said by `DGL-WARN DGL-RADEON agp (...) not used` and a `DGL-RADEON agp commands` line;
  the message now names the stuck sideband bit.
- **What did run on silicon, put back exactly:** the GART's set-up (system VM, `agp=1`): the 256 MB aperture made 4 MB
  at D0000000 with its base unmoved, ATTBASE the table at 00020000, the GTLB and APEN on, then all four registers and
  APSIZE back; the block made write-combining by DRAW CACHE (system VM: `GLOS-MTRR set lin=20000 bytes=20000 type=1`,
  then type 6; a machine: `GLOS-NDM wc on/off ... by=pat`); GLOS's lending (`GLOS-AGP system-vm on bridge=00000101
  was=00000001 card-was=00000200` and `off`; in a machine `GLOS-NDOS agp ... bridge=00000101`, then `00000001`); a
  machine's GART write refused (`GLOS-NDOS pci-write refused ... reg=b0`) and the `gart` way's refusal naming
  `direct`. The final AGPPROBE matched the first on every bridge, AGP-bridge and card register (ERRSTS still 0000).
- **Next, with the owner's word:** `DGL_RADEON_AGP_SBA=1` (or DTRI3's `sba=1`) at 1x, the bridge and the card both
  sideband (host-tested on a model of this card), then the steps above from 3 on.

### AGP 1x with sideband on t42pro (2026-12-17, 22:55-00:05; the owner's word for sideband)

The card's sideband enable being fixed on, sideband on both ends (`DGL_RADEON_AGP_SBA=1`, DTRI3 `sba=1`) at the
quirk's 1x; the rate stays 1x (2x and 4x wait for the owner's word). Results in
~/bench-archive/t42pro/agp-20261217/sba (every job's serial.log and files, the scripts, the response files).

- **The direct way works.** The first fetch, every DTRI3 scene and every game ran by AGP with no fault, in the system
  VM and in machines (GLOS lending the bridge's command: `GLOS-NDOS agp ... bridge=00000301`, then `00000001`).
- **DTRI3 speed=1** (20,000 triangles of 8 pixels, the ring's two ways), triangles a second:

  | | PCI (the AIC's GART) | AGP 1x direct, sideband | |
  |---|---|---|---|
  | system VM, a register packet a dword | 325,728 | 1,321,964 | x4.06 |
  | system VM, 3D_DRAW_IMMD_2 | 493,291 | 1,968,310 | x3.99 |
  | machine, a register packet a dword | 323,693 | 1,327,404 | x4.10 |
  | machine, 3D_DRAW_IMMD_2 | 490,990 | 1,925,298 | x3.92 |

- **Pictures byte-exact** (DTRI3 `crc=1`, new: the screen's CRC-32 after the scene): the triangle, `tex=1` (its
  texture uploaded through the ring), `env=2` and `depth=1` through the ring read the same by AGP as by PCI, in the
  system VM and in a machine (5f84b227, 5f78574f, dc3b85b8, a521507d), every test passing. Quake 2's timedemo (fixed
  time) shot its last frame byte-identical by AGP and by PCI, on the CPU path and with the engine alike; Duke3D's
  demo 1 kept its game state (the hashes the Linux playback's, the player's place at v1.5's checkpoints) every run.
- **Games** (system VM, the same binaries each way, linked against this branch: DOS-Ports 5738024b0's QDOSDGL, Q2DGL
  and DUKEDGL, Fifth Wheel 0440e78; GLOS Bench's arguments: GLQuake demo1 640x480x16, Quake 2 demo1 640x480 fixed
  time, FW1 800x600x16 and FW1H 800x600x32 high, zoom 2, 3,000 autopilot frames, Duke demo 1 Polymost 640x480x16;
  `DGL_VSYNC=0`; two runs each, PCI and AGP alternated), frames a second (the `-dosbench` T line's; Duke's DUKE-TIMED):

  | Game | CPU path: PCI | CPU path: AGP | | `DGL_TNL=1`: PCI | `DGL_TNL=1`: AGP | |
  |---|---|---|---|---|---|---|
  | GLQuake | 187.71 / 191.27 | 243.79 / 243.77 | +28.6% | 133.62 / 133.61 | 225.12 / 225.13 | +68.5% |
  | Quake 2 | 103.63 / 105.87 | 153.09 / 153.07 | +46.1% | 60.32 / 60.32 | 138.78 / 138.78 | +130.1% |
  | FW1 | 164.03 / 164.01 | 186.23 / 186.24 | +13.5% | 155.32 / 155.30 | 187.25 / 187.26 | +20.6% |
  | FW1H | 103.25 / 103.25 | 112.51 / 112.51 | +9.0% | 91.50 / 91.50 | 110.09 / 110.09 | +20.3% |
  | Duke3D demo 1 | 289.94 / 290.06 | 332.88 / 333.87 | +15.0% | 266.23 / 266.02 | 324.19 / 323.57 | +21.7% |

  GLQuake's own timedemo figures: CPU 164.63 / 166.59 to 206.57 / 205.10, the engine 121.51 / 121.50 to 190.23 /
  186.58. GLQuake in a machine (`COMMAND /C`): 191.19 by PCI, 243.61 by AGP. The engine's vertices went to video memory
  (the frame buffer write-combining in the system VM: no vertex area), so AGP carried the ring alone; FW1 with the engine
  draws 6,232 triangles a frame (its own paths) against 4,791, FW1H 6,770 against 5,253.
- **The engine against the CPU path, both by AGP:** the CPU path still wins in GLQuake (243.8 / 225.1), Quake 2
  (153.1 / 138.8), FW1H (112.5 / 110.1) and Duke (333.4 / 323.9); FW1 ties (186.2 / 187.3, the engine drawing 30% more
  triangles). AGP closes most of the gap (GLQuake's engine was 29% behind, now 8%; Quake 2's 43%, now 9%).
- **OOGF:** the direct way's cycles set ERRSTS bit 4 (an AGP access outside the aperture: datasheet 4.5.2; ERRCMD 0,
  so no SERR). `agp_off` now clears the one it set (write 1; ERRCMD written back as read) when it was clear as AGP came
  on; one already set is left (today's, from the first runs, stays until a reset), and a machine's write is refused by
  GLOS (logged; the bit stays). Host-tested; on t42pro the bit was already set at every later run, so the clear wasn't
  exercised there. The final AGPPROBE matched the first on every register but that bit.
- **DOS-GL's conformance by AGP (2026-12-18, 00:39-01:38; this branch's 34c0467):** the whole suite on t42pro four
  ways, one job a test in the system VM, the same build each way: AGP (`SET DGL_RADEON_AGP=direct`,
  `SET DGL_RADEON_AGP_SBA=1` before each test) and the AIC's way over PCI, each at 16 bits and at 32
  (`SET CT_BPP=32`). 16 bits: 80 pass both ways, 6 skipped (t33, t45, t59: no stencil at 16 bits; t34 the software
  renderer's; t65, t74: no NPOT or multisample on the R300 family). 32 bits: 83 pass both ways, 3 skipped (t34, t65,
  t74; t33, t45 and t59 ran). No failure either way; every one of the 170 AGP jobs said `DGL-RADEON agp direct 1x
  sideband` (no `DGL-WARN ... agp ... not used`), the 170 PCI jobs none. Every frame AGP against PCI pixel-identical
  (111 at 16 bits, 115 at 32); the DGL-WARN lines the same both ways (the stencil and samples asked for, t75's
  non-finite vertex); no engine recovery or reset in any job. AGPPROBE after them (system VM) read the same as before
  them: AGP off at both ends, the card's AGP registers as found, ERRSTS 0010 (the OOGF set on 12-17, sticky). Not
  run this way: `DGL_TNL=1` (the engine; off by default) and in machines (`--in-machine`). Logs, frames, scripts:
  ~/bench-archive/t42pro/agp-conform-20261218.

### Open: the GART way's hang (t42pro, 2026-12-17)

`DTRI3 ring=64 agp=1 sba=1` in the system VM: the GART set up as designed (the aperture made 4 MB at D0000000, its
base unmoved; the table at 00020000; the card's AGP_BASE D0000000, MC_AGP_LOCATION 283F2800), the first fetch (16
no-ops at the ring's start, the table's entry 0) arrived, then the scene's packets never finished: `DTRI3-STATUS hung
rbbm=84100140 after 1000014 us`. DTRI3's reset brought the engine back (00000140); AGP went off and everything was put
back; no wedge, SSH alive. The bridge's ERRSTS showed no ITTEF (an invalid table entry) after it. Not investigated
further (the owner's rule: stop at trouble; the GART way stays off). What differs from the direct way, which ran the
same packets: the fetches go through the aperture and the GTLB, and past the ring's first page into the table's
entries 1-15. Next, with the owner's OK: the scene again with the ring's read index and the bridge's ERRSTS logged at
the hang (where in the ring the fetch stopped: a page boundary would point at the table's later entries or the GTLB),
then the speed scene's packets alone; whether the 855PM's GTLB wants the table uncached rather than write-combining
(FreeBSD maps it write-combining; Linux uncached).

### Defaults

- **AGP for the RV350 on the 855PM: the direct way, 1x, sideband, ON BY DEFAULT for that pair alone** (the owner's
  word, 2026-12-18), which gains 9-46% on the CPU path and 20-130% with the engine, pictures byte-exact (conformance
  every test and frame as by PCI at 16 and 32 bits, above). The pair: the host bridge 8086:3340 (0:0.0's first word)
  and a chip with RADEON_RV350; sideband because that card's enable reads back fixed on. rg/radeon.c's `agp_default`:
  in plain DOS always; under GLOS only from API 2.39, the first sure to settle a Radeon before it takes a machine's
  AGP back (GLOS's agpsettle and radeonhal, GLOS main f8346a28; 2.38 kernels can't be told apart, so an older GLOS
  logs "agp not by default" and keeps the AIC's GART). `DGL_RADEON_AGP=0` turns it off; `=direct`/`=1` and
  `DGL_RADEON_AGP_SBA` as before for any other pair. Any refusal falls back to the AIC's GART as before. The GART way
  stays off (the hang above); other bridges keep the AIC's way.
- **The RV350's engine stays off by default** (`DGL_TNL=1` to ask): with AGP it no longer loses much, but the CPU
  path still wins on this Pentium M 1.8 in four games of five and ties in the fifth.

## ClassiCube's frame a second, and sub-images through the stream on the R300 family (athlon64's X1650 Pro, 2026-12-18)

ClassiCube 1.3.8 (DOS-Ports' CCDOS, single-player, GLOS direct mode) drew one frame a second on athlon64's X1650 Pro,
its world ticking at full speed; Loop A's G450 had never shown it. The lead was `tex_sub`'s sync (40 sub-images a
second, ClassiCube's water and lava, each after the engine went idle). Measured first:

- **DOS-GL's share of the second was small.** `DGL_FRAMES`: frames of 1.0 s each, whole numbers of 75 Hz refreshes
  (72 to 78); in them the texture calls 0.6 ms (40 sub-images, 15 us each: the engine idle at a tick's time), the
  swap 5 to 400 ms, its drain 0.04 ms. A `PROF=1` build: 90% of the time outside the library (`app`), the swap 9%.
- **The rest was ClassiCube waiting for its clock.** GLOS's trap profile over 10 s of it (`glos pmc prof`): 1.0
  million INT 31h calls (7.5 s of the 10), 0.6 million invalid-opcode traps from V86 (2.2 s): DPMI 0300h's
  reflections, a loop of DOS and BIOS calls. ClassiCube's DOS `Stopwatch_Measure` is DJGPP's `gettimeofday()`, which is
  INT 21h 2Ch's time (its microseconds the hundredths times 10,000), and GLOS's own DOS answers 2Ch with whole seconds
  (`kernel/ndos/dos21.c`: `dos_get(now, 0, ...)`, the hundredths always 0). A test program in the same mode
  (DJGPP, 3 s): 2Ch moved 3 times, its DL 00 each time; INT 1Ah 00h and 0040:006C moved 54 times (18.2 a second). So
  the game's frame time is 0 but once a second; `Game_RenderFrame` draws only when it isn't, and otherwise polls the
  mouse, the keyboard and the clock again (INT 33h, 16h, 21h). Its ticks catch up (20 in the frame), so the world
  keeps time. MS-DOS's 2Ch (Loop A) gives the tick's hundredths.
- **With a clock that moves** (a diagnostic build only, not DOS-Ports': `Stopwatch_Measure` from `dglTimeNS`): 70
  to 73 frames a second at the 75 Hz refresh (ClassiCube's default vsync), the same with this library and main's;
  ClassiCube's `fpslimit=LimitNone` 211 to 365 (each run a new random world, so runs don't compare). **The fix is
  GLOS's**: INT 21h 2Ch's hundredths (from the tick or the kernel's clock), so that every DJGPP program's
  `gettimeofday()` (and `time()`-based waits) moves in hundredths, as under MS-DOS.

Two things DOS-GL fixed on the way:

- **Sub-images through the stream** (`tex_sub`'s `sub_rows`): a single-level texture's rows y to y + h - 1, whole,
  converted into a 64 KB buffer and sent as `radeon_upload`'s host-data blits after a `WAIT_UNTIL` for the 3D engine
  (r300_draw's own wait after every batch, kept whatever `DGL_R300_SETTLE` says); `radeon_upload`'s R300 branch
  flushes the 2D cache, waits for it and invalidates the texture cache's tags before the next draw, which sets the
  unit again. No sync: the CPU goes on. Exact: the draws queued before the change read the old texels, those after
  the new (t18, t29); the rest of each row is GL's copy, which is the card's (a texture the card drew into is read
  back by `tex_change` first, and one still marked drawn, a depth texture (its stencil bytes) or the ring stopped
  keeps the CPU's way). `DGL_R300_TEXRING=0` keeps the CPU's writes after a sync, as before.
  GLQuake demo1 (DOS-Ports' QDOSDGL, GLOS Bench's Q1D1 arguments, 640x480 16-bit, `DGL_VSYNC=0`, direct mode) spent
  293 us waiting in each lightmap sub-image (the engine's queued drawing mid-frame, 10.5% of the demo; 23 us through
  the stream): main's library 367.83, 367.74, 367.79 fps; this one with `DGL_R300_TEXRING=0` 370.32, 370.40, 370.44,
  370.35, 370.47, 370.40; through the stream 383.71, 383.69, 383.68, 383.71, and 371.01, 370.93 (the first run of
  each series). ClassiCube's 40 a second cost 15 us each either way (none mid-frame).
  DOS-GL's conformance on athlon64, the tests with sub-images (t18, t19, t27, t29, t32, t39, t70, t84): every frame
  exact at 16 bits and at 32 (`CT_BPP=32`).
- **DGL-STAT's tris/s** counted only the triangles the CPU set up (`dgl_be_stats.tris`): 0 on every back end whose
  chip sets them up itself (the Radeons', GeForces', the Rage 128's, ...). It now counts them all (`tris` +
  `tris_offloaded`, the profile's count already), and so does `DGLStats.triangles` (QDOS's timedemo record's tris).

## A ring turned off under DOS-GL (t42pro's RV350, 2026-12-18)

GLOS's first radeonhal kernel settled the card at a machine's switch away, and its settle quiets an idle engine's
command processor (`rg/settle.c`'s `radeon_quiet`: `CP_CSQ_CNTL` to `CSQ_PRIDIS_INDDIS`, `SCRATCH_UMSK` 0,
`RB_NO_UPDATE`). Back in the machine GLQuake's close (`radeon_text_mode`, `radeon_cp_stop`) waited a second for a read
index that a disabled CP never moves, took the engine for stuck, recovered it (`radeon_engine_recover`) into "dead" and
wrote the card-dead marker: GLOS then refuses mode sets and CP writes until a restart, on a card that was sound. GLOS
now drains at the switch instead (its 1121ef5f); DOS-GL now tells the two apart, so that no one else's CP-off can end
in a marker again.

- **Lost or stuck** (`cp.c`'s `cp_lost`, cold: only where a wait for the ring has run out, `room`'s half second,
  `radeon_cp_idle_wait`'s and `radeon_cp_fence_wait`'s time-outs, and `radeon_cp_abandon` before any recovery; nothing
  on a drawing path, no register read a packet). `CP_CSQ_CNTL` (below 1000h: it answers whatever the engine does) reads
  `cp.c`'s own mode while its ring runs (`CSQ_PRIBM_INDBM`: 40000000 at every archived close on t42pro with the ring); any other mode
  means nothing fetches the ring. Then the ring is lost: `DGL-WARN DGL-RADEON the command processor was turned off under
  DOS-GL (by GLOS's settle or another program): its ring lost` (once a run) and a `DGL-RADEON ring lost:` line (the
  mode, the read and write indexes, the dwords never fetched, `RBBM_STATUS`); the write index put back to the read
  index (nothing pending in a queue nobody fetches); the engine judged by `RBBM_STATUS` alone (`radeon_idle`, 100 ms
  for what its FIFO holds).
- **The engine idle: held, then stopped as at a close.** No recovery, nothing marked. Until the drawing layer answers
  the ring is held (`radeon_cp_stuck`: nothing more queued, and nothing by register writes either, which with the state
  the lost ring held would draw wrong or hang the 3D engine); `radeon_cp_lost`, `radeon_cp_stuck` and `radeon_stalled`
  tell it, through the checks it already makes (no new test on a drawing path). Its answer, `radeon_cp_lost_stop`:
  `stop_now` (the brief reset every stop has, the GART, bus mastering and AGP as found, the block freed) and the flags
  cleared. A close that finds it (`radeon_cp_stop`, `radeon_cp_abandon`) does the same itself. Waits on a held ring
  return at once (`radeon_cp_idle_wait` 0, the poll 1, a fence -1).
- **The engine busy: stuck after all**, the recovery as before (`DGL-RADEON ring lost and the engine busy`), and the
  marker where it fails: the marker stays for a real stuck engine. The mode cp.c's own with the ring not fetched is
  stuck as before, with no line.
- **The rest of the run: register writes**, not a new ring. Whoever turned the CP off wanted it off (a settle, AGP put
  back at a switch, `rg/settle.c`'s quiet before a mode set), and DOS-GL can't tell whether it is done with the card; a
  new ring means bus mastering, the GART and perhaps AGP behind its back, mid-run DOS memory and VDS, and the back
  ends' fences and vertex areas counted again from 0. The register path asks nothing of the bus and draws the same
  pictures (the conformance runs `DGL_RADEON_RING=0`). What the lost ring held never reached the chip, so the back end
  sends everything again: DOS-GL's R300 back end (`stuck_end`) and R100/R200 one (`tnl_hung`, reached from `clear`'s
  `radeon_stalled`) drop every texture's copy (made again at its next use: uploads went through the ring), set the 3D
  state up from `r300_3d_init`/`radeon_3d_init` on (`install`) and turn the engine's own transform off (it needs the
  ring): `DGL-WARN r300: the ring lost (...): register writes for the rest of the run, the state and N textures sent
  again`. Glide's R300 back end (`stuck_check`) and R100 one (at the swap) set their 3D state up again and say that
  textures downloaded since may be missing (Glide keeps no copy). A GLOS window's resync (`win_radeon.c`) abandons and
  starts a new ring as before, now without a recovery for a lost one. The next program starts its ring as usual.
- **`DGL_RADEON_TEST_CPOFF=n`** (tests only, `rg/radeon.c`, cold): at the n-th swap the ring drained (DOS-GL's own
  sync: what GLOS's settle waits for), then `radeon_quiet`'s three writes, as GLOS's first kernel did; that swap's flip
  and the drawing after it go into a ring nothing fetches. `test_cplost` (host) runs `cp.c` on a model of t42pro's
  RV350: the close, mid-run in `room`, at a fence, in `radeon_cp_abandon`, a mode other than 0 (programmed I/O), the
  engine busy (the recovery, and `radeon_dead` when it fails), and a stuck ring in cp.c's own mode (121 checks).
  `DPROBE marker` reads the marker's 16 bytes alone (DPROBE-MARKER: the words, whether they are a marker, its CRC).
- **On t42pro** (GLOS test kernel 1121ef5f, DOS-Ports' QDOSDGL linked against this library, GLOS Bench's Q1D1 demo1
  timedemo, 640x480 16-bit, `DGL_VSYNC=0`): with `DGL_RADEON_TEST_CPOFF=300`, in the system VM (`vds none/0`) and in a
  machine (`COMMAND /C`, `vds one/1`): the test line, the DGL-WARN line, `ring lost: CP_CSQ_CNTL 00000000 CP_RB_RPTR
  00000000 write index 00003ffe (16382 dwords never fetched) RBBM_STATUS 00000140` (room's wait, the ring full), `the
  engine idle ... no recovery, nothing marked`, the back end's line (77 textures), then register writes to the end
  (about 37k triangles a second: the timedemo 39.72 and 39.71 fps), the close's `sync rc=0 recover=0`, the BIOS's mode
  3, exit 0, no `the card marked dead` line; the next run in a machine 169.77 fps through the ring. At swap 966 of 969
  the same (153.15 fps). CUBE (60 small frames) with `=50` found it at `glFinish`'s wait (13,436 dwords never fetched)
  and its close took it (`command processor stopped, recover=0 dead=0`), the BIOS's mode 3, exit 0. Without the hook,
  the timedemo against main's library (1a90ab2) and this one, alternately: in a machine 169.81, 169.83 against
  169.80, 170.01; in the system VM 167.34, 169.15 against 169.09, 169.37. The card's last 16 bytes held a marker
  (reason 1) before these runs, the 12-18 incident's (GLOS's test kernel can't read it), the same after each.

## The R500's reset (athlon64's X1650 Pro, 2026-12-19; branch `r500reset`)

At 22:58 on 12-18 DOS-Ports ended Need for Speed II mid-race with `glos kill` (direct mode, DOS-GL's ring running).
GLOS main f8346a28's session end called `rg_engine_settle(0x1002, 0x71C6, ...)`: not idle, the 100 ms drain ran out,
`radeon_quiet`, the brief reset, 100 ms, the recovery, 200 ms: `RG_SETTLE_DEAD`. At 00:09 the next DOS-GL program found
`RBBM_STATUS` 94000140 and its own recovery (`radeon_engine_recover`) left it so: "the card's engine is stuck, left so
by an earlier program". `glos reboot` brought it back (a warm restart, the card on the bus). Earlier kills that evening
settled (0, idle): it depends on where the engine was.

- **94000140** (the R300 family's bits, Linux 6.6's `rv515d.h`): bits 0-6 = 64, the FIFO's slots all free (no write
  holds the bus); bit 26 `GA_BUSY`, the geometry assembler (after the VAP: primitives assembled for set-up and the
  rasteriser); bit 31 `GUI_ACTIVE`. Bits 8 (`HIRQ_ON_RBB`, a host's request on the register bus) and 28
  (`RBBM_HIBUSY`) are the status read itself: the idle X1650 reads 10000140. Every other unit idle: the command stream (16; the CP
  was off), the 2D engine (17, 18), the render backends (18, 19), the VAP and its vertex fetcher (20, 30), the
  rasteriser (21), the texture units (22, 23, 25), the pixel backend (24). The X700's 84000140 after a run killed by
  run.py's time-out (2026-12-01) was the same. A plausible way there: a kill between a draw
  packet's header and its end (`radeon_cp_out` commits the write index after any call once 256 dwords wait, and some
  packets are written by two calls: one was, found and made whole 12-19, "Whole packets" below), the CP left waiting inside the packet, the drain running out, the settle's quiet
  turning the CP off, the VAP finishing the vertices it had, the GA holding part of a primitive for good.
- **Why no reset took it**: every reset here was X.org's `RADEONEngineReset` (its R300/AVIVO branch for the R300
  family: bits 0-6 by the R100's names, CP HI SE RE PP E2 RB, then CP HI E2, then `RB3D_DSTCACHE_MODE` bit 17) or
  Linux's `r100_asic_reset` order with the same bits. On the R300 family bit 2 is the VAP's, and the GA's is bit 13,
  which nothing set. Linux's own resets for these chips (`r300_asic_reset` for the R300 and R400 families,
  `rs600_asic_reset` for the RS600, RV515 and R520 families - the RV530 among them) hold VAP | GA half a second, then
  the CP alone, and call it good when `GA_BUSY` and `VAP_BUSY` are clear (read for the facts only, no code taken).
  The old settle's brief reset also read `RB3D_DSTCACHE_MODE` (behind the FIFO) with the engine busy (a host read a
  stuck unit might never answer); and its
  recovery turned bus mastering back on whenever the FIFO had room, stuck or not.
- **Not missing**: the CP stopped before the engine (all of them do); the host data path's reset (`HOST_PATH_CNTL`
  is X.org's R100 branch only; `RBBM_SOFT_RESET`'s HDP bit "unexpected behaviour on some machines"); the memory
  controller's reset (Linux's `rs600_asic_reset` does it, only between `rv515_mc_stop` and `_resume`, the display
  stopped: not here, and the MC's own status can't be idle with the display reading); the RB3D/ZB cache purges (the
  DRM: "don't flush or purge cache here or lockup" on the R300 family; the next ring start flushes and frees them).
- **The R500's sequence** (`radeon/r500reset.h`, one body, static in `rg/settle.c` and `radeon/engine2d.c`: GLOS's
  file list unchanged): the CP off and its ring's indices 0 (`CP_RB_CNTL`'s `RB_RPTR_WR_ENA`, `CP_RB_RPTR_WR`,
  `CP_RB_WPTR`: Linux's first step); the CP's, the 2D engine's and IDCT's clocks forced on (PLL `CP_DYN_CNTL`,
  `E2_DYN_CNTL`, `IDCT_DYN_CNTL` bit 0, as Linux's `rv515_clock_startup`; the BIOS leaves them dynamic, and a gated unit
  takes no reset); `RBBM_SOFT_RESET` = HI VAP RE PP E2 RB GA held, then 0; the CP's alone held as long, then 0; the
  indices 0 again; a bounded wait (reads a millisecond apart, by count); the clocks and the PLL index as found. Every
  register it touches is below 1000h. Bus mastering, and the layer's brief reset (the caches' flush, registers behind
  the FIFO), stay with the callers, only once idle.
  - `rg_engine_settle` on an R500: drained as before; else the sequence's brief form (pulses) and 100 ms; else bus
    mastering off, the sequence held 500 ms each and 200 ms; idle after either: the brief reset, bus mastering as
    found, `RG_SETTLE_RESET`. Else `RG_SETTLE_DEAD` with bus mastering left off (the next ring start turns it on:
    `cp.c`). `rg_settle_r500_status[4]` keeps `RBBM_STATUS` before, after the units' reset, after the CP's and at the
    end, for GLOS's log line.
  - `radeon_engine_recover` on an R500 (cold, `r500_recover`): bus mastering off at the PCI command register
    (`radeon_pci_bus_master_set`: `BUS_CNTL` is `PCIE_INDEX` there), the held sequence with 2 s, then bus mastering
    as found and `radeon_engine_reset`; else `radeon_dead`, bus mastering left off. `DGL-RADEON r500 reset:` says the
    four statuses, `RBBM_SOFT_RESET` as found and the three clock controls. DOS-GL's start-up check (`rg/radeon.c`),
    its close and `radeon_cp_abandon` reach it as before.
  - The R100 to R400 families: unchanged, register for register (`test_r500reset`'s CRCs of each one's recovery
    trace are 324ae49's; `rg/settle.c`'s text for them untouched). The R300 and R400 families want the GA's bit too
    (Linux's `r300_asic_reset`, and the X700's 84000140): GLOS's settle gives it them since branch `r300reset` (the
    next section); DOS-GL's own recovery for them is still the R100's.
  - Layout: `radeon_engine_recover`'s old body stays where it was as `radeon_engine_recover_r100`, the new entry and
    everything else new cold: in DOS-GL's conformance T02 (DJGPP, the same build ID) no `.text` symbol before the cold
    section moved; `.data` and `.bss` start 1536 bytes later (the cold section grew).
- **Tests** (host): `test_r500reset` (on a model of the stuck GA: the order, the bits, the holds, nothing at 1000h or
  above, the bounds, DOS-GL's recovery, the other families' traces); `test_vramres` (the settle's R500 path: RESET with
  bus mastering off then on, DEAD with it left off; the X700 in the same state still DEAD, its sequence unchanged).
- **`R5STUCK`** (`tests/radeon/r5stuck.c`, GLOS's window mark): `status` reads only; else a tear with the ring running
  (`torn`: a 3D_DRAW_IMMD_2 of 300 vertices given 3.5; `vtx`: `VAP_VTX_SIZE` 12 for 8-float vertices; `cpoff`: the CP
  off mid-stream), `wait=S` for a real `glos kill`, then `settle=old|new|both` (main 324ae49's `settle.c` is built in
  beside as `rg_engine_settle_old`) and `recover=1` (DOS-GL's), a check triangle by a fresh ring if idle, `leave=1` to
  leave a stuck engine for the next program's start-up recovery. Stuck at the end: no BIOS mode set, no card-dead
  marker, nothing behind the FIFO.
- **On athlon64** (2026-12-19 08:18-08:23, GLOS f8346a28, `run.py --direct`, the binaries of 6ebf6fb; CUBEOLD is
  main 324ae49's CUBE):
  - `R5STUCK status` (idle): `RBBM_STATUS` 10000140; `CP_DYN_CNTL`, `E2_DYN_CNTL`, `IDCT_DYN_CNTL` 0f3ff01a as the BIOS
    leaves them (dynamic: `FORCEON` clear); R520 `MC_STATUS` 3. DTRI3 `ring=64` PASS.
  - `tear=torn settle=both`: d4110140 after the tear (CP command stream, VAP, VAP_VF, GA busy); the old settle DEAD
    in 1405 ms leaving **94000140, the 12-18 status**; the new one RESET in 103 ms (its brief form): before 94000140,
    after the units' reset 10000140, after the CP's 10000140, end 10000140; a fresh ring's triangle right; mode 3;
    GLOS's own end settle 0.
  - `tear=torn settle=new`: RESET in 103 ms: before d4110140, units 90010140 (the command stream still busy), CP
    10000140, end 10000140; the check triangle right.
  - DOS-GL's start-up recovery, one session: `R5STUCK tear=torn settle=old leave=1` (94000140 left), CUBEOLD refused
    ("the card's engine is stuck, left so by an earlier program (RBBM_STATUS 94000140)", 12-19 00:09's words), CUBE
    recovered (`DGL-RADEON r500 reset: RBBM_STATUS 94000140, 10000140 after the units' reset, 10000140 after the CP's,
    10000140 after 0 ms more (idle)`), drew its 60 frames, exit 0; GLOS's end settle 0.
  - GLOS's own kill: `tear=torn settle=none wait=120`, run.py's `glos kill` at 45 s: GLOS's log "the card settled
    next" and no `settle=` line, the session's end in mode 62 (its DEAD, silent, as 12-18). The next job (`tear=none
    settle=new force=1`) found 94000140 and the new settle RESET it in 103 ms (94000140, 10000140, 10000140,
    10000140); its check couldn't set a mode (GLOS: `radeon-dead-refused int10=4f02`: its own dead flag), so one
    `glos reboot` (08:21, back in 30 s) for GLOS's flag; then DTRI3 `ring=64` PASS and status 10000140.

## The R300 and R400 families' reset (t42pro's RV350, 2026-12-20; branch `r300reset`)

On 12-20 a windowed GLQuake on t42pro (GLOS main 0016dbb2; DOS-GL's R300 back end with the engine's own transform, its
ring through the AIC's GART over PCI, as a GLOS window's always is) was ended mid-frame by `glos kill`. GLOS's release
settle returned DEAD (`GLOS-RGPU release app=193 settle=-1`), then `radeon-dead by=settle rbbm=8400413f`: no mode set
until a restart. RV3STAT (reads only, now `R3STUCK status`) found:

- `RBBM_STATUS` 8400413f: `GUI_ACTIVE`, `GA_BUSY`, `CF_PIPE_BUSY` (14) and 63 of the FIFO's 64 slots free - the
  geometry assembler busy as the X1650's 94000140 and the X700's 84000140, and one write held in the FIFO behind it:
  the old settle's brief reset (X.org's R300 branch) wrote and polled `DSTCACHE_CTLSTAT` (1714h, behind the FIFO)
  because the FIFO had room, with the GA stuck. `RBBM_SOFT_RESET` 0, `CP_CSQ_CNTL` 0, `CP_CSQ_STAT` 10000000.
- The ring: `CP_RB_BASE` 28000000, `RB_CNTL` 0804090d, `RPTR` 0, `WPTR` 1f48.
- The AIC still translating: `AIC_CNTL` 1, `AIC_STAT` 7, `AIC_PT_BASE` 5000, range 28000000-283ff000; the table's
  entries read 3351577c, 3451577c, ... - x86 code: the dead program's DOS memory, freed and written since. Any later
  fetch through the GART (the next attach's, the next program's before it sets its own, a later settle's) would take
  those for addresses.
- PCI command 0303: bus mastering left off by the old recovery; `BUS_CNTL` 5133a2a0 (its `MASTER_DIS` clear).
- After `glos reboot`: 00000140, PCI command 0307.

**The sources** (MIT; `~/bench-archive/radeon-src`): Linux 6.6's `r300.c` (`r300_asic_reset`, `r300_clock_startup`,
`r300_errata`), `r420.c` (`r420_clock_resume`), `r300d.h`/`r420d.h` (the bits), `r100.c` (`r100_bm_disable`,
`r100_enable_bm`, `r100_mc_stop`), `radeon_clocks.c` (`radeon_legacy_set_clock_gating`), `radeon_reg.h`; the DRM's
`radeon_cp.c` (Linux 2.6.29: `radeon_do_engine_reset`); X.org 6.14.6's `RADEONEngineReset`. What they say:

- `RBBM_SOFT_RESET` on the R300 and R400 families has the R500's bits 0-14 exactly (`r300d.h` = `rv515d.h`): CP 0, HI 1,
  VAP 2 (the R100's SE), RE 3, PP 4, E2 5, RB 6, HDP 7, MC 8, AIC 9, VIP 10, DISP 11, CG 12, **GA 13**, IDCT 14.
- `r300_asic_reset` (for the R300 and R400 families): return if `GUI_ACTIVE` is clear; `r100_mc_stop` (the display
  off); the CP off (`CP_CSQ_CNTL` 0) and its ring's indices 0 (`RB_RPTR_WR_ENA`, `CP_RB_RPTR_WR` 0, `CP_RB_WPTR` 0,
  `RB_CNTL` back); PCI state saved; bus mastering off (`r100_bm_disable`: `BUS_CNTL` with `MASTER_DIS` and bits 2, then
  1, a millisecond apart - bits named nowhere -, then `pci_clear_master`); `RBBM_SOFT_RESET` = VAP | GA, read back,
  500 ms, 0, 1 ms, `RBBM_STATUS`; the CP's alone the same way ("resetting the CP seems to be problematic sometimes it
  end up hard locking the computer, but it's necessary for successful reset"); PCI state and bus mastering back
  (whatever the outcome); good when `GA_BUSY` and `VAP_BUSY` are clear.
- The clocks: these families have no R500 dynamic-clock registers (PLL 13h is `PLL_TEST_CNTL` there; 0Fh and 11h are
  named by no source). Their engine clock is `SCLK_CNTL` (PLL 0Dh): `r300_clock_startup` forces `FORCE_CP` (16) and
  `FORCE_VIP` (23), and `FORCE_VAP` (21) on the RV350 and RV380, for the driver's life (so through its reset);
  `r420_clock_resume` forces CP and VIP (and PX, TX on the R420 chip alone, not the RV410). `SCLK_CNTL2` (PLL 1Eh,
  RV350 on) has `FORCE_GA` (15), set only by the all-forced path of `radeon_legacy_set_clock_gating`, never at start-up
  or reset. No PLL errata on the RV350, RV370, RV380 or RV410 (`r300_errata`: the first R300's A11 alone).
- The DRM's `radeon_do_engine_reset` (up to the RV410): `MCLK_CNTL` forced on around one pulse of CP HI SE RE PP E2
  RB (no GA), then back. KMS dropped the memory clocks' forcing, X.org's is `#if 0`.

**The sequence** (`radeon/r500reset.h`, generalised by family: one body, `r5_ga_reset`, inlined into two entries, each
defined only where its includer asks - `RADEON_GA_RESET_BODY`: `radeon_ga_reset(r, flags, hold, wait, log)`, settle.c's;
`RADEON_R500_RESET_BODY`: `radeon_r500_reset`, engine2d.c's as before; the R500's the same accesses in the same order,
and `engine2d.o`'s sections byte for byte main 37e55dd's under DJGPP 12.2, its Open Watcom object identical): the CP off and the ring's indices 0; the clocks forced (the R500: its
three `*_DYN_CNTL`; the R300 and R400 families: `SCLK_CNTL` |= `FORCE_CP` | `FORCE_VIP`, | `FORCE_VAP` with
`RADEON_FORCE_VAP` - the RV350s and the RV370/RV380s, as cp.c's `clocks_on`); the units' reset HI VAP RE PP E2 RB GA
(Linux's VAP | GA among the R500's proven set) held, 0; the CP's held, 0; the indices 0 again; the bounded wait; the
clocks and the PLL index as found. Every access below 1000h. Not taken: `r100_mc_stop` (the memory controller isn't
reset), the DRM's `MCLK_CNTL` forcing, `SCLK_CNTL2`'s `FORCE_GA` (a busy unit's dynamic clock runs; `R3STUCK gaclk=1`
tries it), the unnamed `BUS_CNTL` bits.

- **`rg_engine_settle`** on the R300, R400 and R500 families (`radeon_settle_ga`, the R500's path before): drained as
  before; else the brief form (pulses) and 100 ms; else bus mastering off (the PCI command register by the callback,
  and on the AGP RV350s `BUS_CNTL`'s `MASTER_DIS` too, as `r100_bm_disable`; never `BUS_CNTL` on the PCI Express parts,
  where 30h is `PCIE_INDEX`), the sequence held 500 ms each and 200 ms; idle after either: the brief reset (the caches'
  flush, behind the FIFO, only now), `BUS_CNTL` as found, bus mastering on, `RG_SETTLE_RESET`; else `RG_SETTLE_DEAD`,
  bus mastering left off. `rg_settle_r500_status[4]` (the name kept: GLOS's log line prints it) now fills for these
  families too. The R100 and R200 families: unchanged.
- **The AIC's translation off after every settle** on the chips that use it (the R100 and R200 families, the AGP
  RV350s): `AIC_CNTL`'s `PCIGART_TRANSLATE_EN` cleared, its other bits, `AIC_PT_BASE` and the range kept, whatever the
  result (IDLE, DRAINED, RESET with the CP stopped; DEAD with bus mastering off: nothing fetches). GLOS settles before
  DOS frees the program's memory (`gpu_app_ending`). The PCI Express GART (its table in VRAM) is left alone;
  `rg_engine_drain` still writes nothing.
- **cp.c's stops**: `release()` (every ordinary stop: `radeon_cp_stop`, a GLOS window's close while it holds the lock,
  `radeon_cp_lost_stop`) put `AIC_CNTL` back as found, translation included; found on (a killed program's, before the
  settle above), that pointed the GART at this ring's freed table, since `AIC_PT_BASE` isn't put back. Now the
  translation off always, as the PCIe GART's was already. A stuck engine's abandon (`radeon_cp_abandon` whose recovery
  fails: the block kept for DOS to free, bus mastering off, the CP off) and a GLOS window that lost the lock
  (`radeon_cp_forget`) leave it to GLOS's settle, which runs before DOS frees the block (outside GLOS nothing fetches
  until the next ring's start writes its own table first). A helper for the abandon's case cost 48 bytes of cold code,
  which would move every DOS-GL program's `.data` and `.bss`: left out. Layout: `cp.o`'s sections the same sizes and
  every symbol where it was (DJGPP 12.2; the one `and` in `release()` within its padding).
- **DOS-GL's own recovery** for the R300 and R400 families (`radeon_engine_recover_r100`) is unchanged and still has no
  GA bit: `test_r500reset` pins its traces (its CRCs, 324ae49's). A program that starts on a card left at GA_BUSY there
  is refused as before (and on t42pro the GA reset doesn't clear it either: below).
- **Tests** (host): `test_r300reset` (new, 278 checks: on models of the RV350 4E50, the RV370 5B63 and the RV410 5E4B
  with the GA stuck, flags from the layer's table: Linux's order, the clocks - `SCLK_CNTL` only, FORCE_VAP by family,
  never 0Fh/11h/13h/1Eh -, the bits, the holds, nothing at 1000h or above, no `BUS_CNTL`/`AIC_CNTL` write, the brief
  form, the bounds, the R500's entry's trace equal to the shared one's); `test_vramres` (the settle on the three: RESET
  with bus mastering off then on, `BUS_CNTL`'s `MASTER_DIS` on the RV350 only, DEAD with it left off, the AIC's
  translation off after IDLE, DRAINED, RESET and DEAD on the RV350, the R100 and the R200, untouched on the PCIe parts;
  the X700's old DEAD now RESET); `test_cplost` and `test_radeon_glwin` (the AIC off at a close that found it on: both
  fail on main's `cp.c`); `test_r500reset` unchanged (135 checks).
- **`R3STUCK`** (`tests/radeon/r3stuck.c`, GLOS's window mark; R5STUCK's way for the RV350, RV370, RV380 and RV410):
  `status` is RV3STAT's reads (PCI, registers below 1000h, the ring through the AIC's table in conventional memory),
  plus `SCLK_CNTL`, `SCLK_CNTL2` and `MCLK_CNTL` through the PLL index put back (`pll=0`: not); else a tear with the
  ring running through the AIC's GART (or `agp=1`: AGP direct with sideband) - `torn`, `vtx`, `cpoff` as R5STUCK's, and
  `pvs` (a vertex program upload torn mid-packet) -, `wait=S` for a real `glos kill`, `settle=old|new|both` (main
  37e55dd's `settle.c` built beside as `rg_engine_settle_old`: GLOS 0016dbb2's), `gaclk=1` (`SCLK_CNTL2`'s `FORCE_GA`
  around the new settle), `recover=1` (DOS-GL's); after each settle the AIC, `BUS_CNTL`, the PCI command register and
  `SCLK_CNTL`. Stuck at the end: no BIOS mode set, no card-dead marker, nothing behind the FIFO.
- **On t42pro** (2026-12-20 11:08-11:16, the owner's OK for deliberate jams; GLOS main 0016dbb2, `run.py --direct`,
  R3STUCK of 0792df7; two `glos reboot`s; logs `~/bench-archive/t42pro/r300reset-20261220/`):
  - `status` (healthy, and again after each reboot): `RBBM_STATUS` 00000140, PCI command 0307, `AIC_CNTL` 0, `BUS_CNTL`
    5133a2a0, `SCLK_CNTL` 00007ffa (no FORCE bit: the BIOS's dynamic clocks), **`SCLK_CNTL2` 2da81ce3** (`FORCE_GA` 0,
    the TCL/GA/CBA stop latencies 10-12 set: the GA's clock dynamic), `MCLK_CNTL` 001f1212.
  - `tear=torn settle=both`: 84110140 after the tear (CP_CMDSTRM, VAP, GA). The old settle: DEAD in 1402 ms leaving
    **8400413f, the 12-20 state exactly** (its brief reset's cache flush held in the FIFO), `AIC_CNTL` 1, PCI 0307. The
    new: **DEAD** in 1408 ms - brief form, then the held form with bus mastering off (`BUS_CNTL` 5133a2e0, PCI 0303),
    500 ms holds: before, units, CP, end all 8400413f; after it `AIC_CNTL` 0, `SCLK_CNTL` 00a17ffa (the program's
    ring's forced clocks). Then `tear=none settle=new force=1 gaclk=1 recover=1`: DEAD (8400413f x4, `SCLK_CNTL2`
    2da89ce3 meanwhile), DOS-GL's recovery too. Reboot 1.
  - `tear=torn settle=new` (no old settle first, the FIFO empty): **DEAD** in 1428 ms, before/units/CP/end all
    **84000140** (the CP and the VAP idle by then, the GA busy: the X700's state), the held form with bus mastering off
    as above. GLOS's own end-of-session settle (its kernel's old RetroGPU code) then made it 8400413f, so the next job's
    `force=1 gaclk=1` met the FIFO-held state again: DEAD. Reboot 2.
  - So **on the RV350 the GA's soft reset (bit 13, with VAP, held 500 ms, bus mastering off, the CP's after) does not
    clear GA_BUSY**, the GA's clock forced or not; the R500's same sequence did on the X1650. A GLOS kernel with this
    `settle.c` would still end the 12-20 kill DEAD (without writing behind the FIFO, and with the AIC off).
  - `tear=none settle=both` (idle, R3STUCK's AIC ring running): both IDLE; after the old `AIC_CNTL` 1, after the new
    **0**; the check triangle drawn by a fresh ring, mode 3, GLOS's end settle 0.
  - `tear=pvs settle=new` (the CP stopped inside a PVS upload: 80010140, CP_CMDSTRM): **RESET in 103 ms** by the brief
    form (before 80010140, units 80010140, CP 00000140, end 00000140), `AIC_CNTL` 0, `BUS_CNTL` and PCI as found (no
    bus-master toggle needed), the check triangle drawn, mode 3, GLOS's end settle 0.
  - Not run (each would likely leave the GA busy, with no restart left): `tear=vtx`, `cpoff`, `agp=1 tear=torn`.
  - Open for the GA (each wants a build with the knob, then one jam and one restart a try): Linux's units exactly (VAP
    | GA alone, HI RE PP E2 RB left out); `r100_bm_disable`'s `BUS_CNTL` pulses (44h, 42h, 40h: bits 1 and 2 unnamed)
    and `r100_mc_stop` (the display off) around it; every engine clock forced (`SCLK_CNTL`'s FORCE bits 15-31,
    `SCLK_CNTL2`'s TCL/GA/CBA, `SCLK_MORE_CNTL`) and the DRM's `MCLK_CNTL` forcing; or giving the GA vertices to finish
    its primitive (a register-path draw into a clipped-away target) instead of a reset. The X700 and the X550 by review.
  - **R3STUCK's tries** for them (test code only, `tests/radeon/r3tries.h`; nothing in `settle.c`): `try=LIST` after the
    tear (and the settle asked, or with `settle=none` the CP turned off and 100 ms, so the state is a kill's), in the
    order given while the engine is busy, `RBBM_STATUS` after every sub-step (`R3STUCK-TRY` lines):
    - `gasoft`: `R300_GA_SOFT_RESET` (429Ch; Mesa 20.3.5's `r300_reg.h`, MIT: "Specifies number of cycles to assert
      reset, and also causes RB3D soft reset to assert") written once by MMIO, `gacycles=HEX` (default ff: the field's
      width is in no source), only with the FIFO's 64 slots free (84000140, not 8400413f), then 100 ms;
    - `linux`: `r300_asic_reset` as Linux 6.6 has it: `r100_mc_stop` (the display off, the panel black for about a
      second), the ring's indices 0, `BUS_CNTL` 44h/42h/40h a millisecond apart and the PCI command's bus master off,
      VAP | GA alone held 500 ms, the CP's held 500 ms, bus mastering back as found, `r100_mc_resume`; GENMO read at
      3CCh, the display bases put back as read, no `BUS_CNTL` on PCI Express;
    - `clocks`: every engine clock forced as Linux's all-on path for the RV350 on (`SCLK_CNTL` bits 15-31 but 24,
      `SCLK_CNTL2` TCL GA CBA, `SCLK_MORE_CNTL` FORCEON) and the DRM's `MCLK_CNTL` (MCLKA/B, YCLKA/B, MC, AIC), 15 ms,
      the GA reset held with bus mastering off, the clocks as found, bus mastering back only if idle;
    - `finish`: register-path triangles of 3 vertices (VF_MAX 2, MIN 0, VTX_SIZE 8, SE_VF_CNTL, 24 floats), every
      float -16384.0 (off the screen whatever the alignment), each only with 32 FIFO slots free (else 10 ms, then
      stopped), until idle or `cap=N` vertices (default 1200); `feed`: the floats alone, 8 at a time.
    One job does the tear, the settle and the tries: GLOS's end settle (the 0016dbb2 kernel's old code) runs only once
    the program ends and turns 84000140 into 8400413f, so a try on the clean state can't wait for another job.
    `test_r3tries` (2,551 checks on the model): each try's order and bits, the display, clocks, bus mastering and PLL
    index as found, the FIFO guards (gasoft skipped with a write held; finish never past the FIFO's room, stopped when it
    doesn't drain), the caps. Proposed round (one jam and at most one restart each): `tear=torn settle=none
    try=gasoft`, then `try=linux`, `try=clocks`, `try=finish`; or one jam with `try=gasoft,linux,clocks,finish`
    (the first that brings it back named, the later ones then not run).
  - **The tries on t42pro** (2026-12-20 12:09-12:19, the owner's OK; R3STUCK 391d24e, `run.py --direct`, GLOS
    0016dbb2; four `glos reboot`s, each from the second on after GLOS's "up two minutes" so that its loader never fell
    back to GLOSK.PRV - two starts short of two minutes in a row and it would have; logs
    `~/bench-archive/t42pro/r300reset-tries-20261220/`). Each job: a status (00000140, PCI 0307), the healthy triangle,
    `tear=torn` (84110140: CP_CMDSTRM, VAP, GA), `settle=none`'s CP off: **still 84110140 after 100 ms** (the CSQ write
    alone leaves the CP inside the packet; the settle's quiet and reset reach 84000140), then the try. **None brought it
    back**:
    - `gasoft` (GA_SOFT_RESET = ff, the FIFO empty): 84110140 before, after the write, after 100 ms; the write taken
      (64 slots free after).
    - `linux`: mc_stop 84110140, bm_disable 84110140, VAP | GA held **84010140** (the VAP's busy cleared), the CP's
      held **84000140** (the command stream cleared), mc_resume 84000140; the panel blanked and came back; bus
      mastering, `BUS_CNTL` and the display as found.
    - `clocks`: SCLK_CNTL 00a17ffa (the ring's CP/VIP/VAP forced already), SCLK_CNTL2 2da81ce3, SCLK_MORE_CNTL
      00010607, MCLK_CNTL 001f1212 as found, all forced: 84110140; the GA reset held: units 84010140, CP 84000140, end
      84000140; clocks back 84000140; bus mastering left off (PCI 0303, `BUS_CNTL` 5133a2e0).
    - `feed` then `finish` (one jam): feed's off-screen floats were taken for 302 vertices (about the torn draw's
      missing 296.5) while the FIFO drained, then it stopped draining (31 slots free: **8411611f**, CFRQ_IN_RTBUF,
      CF_PIPE, CP_CMDSTRM, VAP, GA); finish then found no room and gave nothing.
    - After the last reboot: 00000140, PCI 0307, `AIC_CNTL` 0, SCLK_CNTL 7ffa, SCLK_CNTL2 2da81ce3; an idle settle, a
      check triangle by a fresh ring, mode 3, GLOS's end settle 0.
    So on the RV350 neither a reset (the RBBM's GA bit with Linux's or this sequence, the GA's own soft-reset register,
    every clock forced) nor vertices by MMIO clear a draw torn inside the CP: prevention (whole packets, nothing
    stopping the CP mid-packet: GLOS's settle under a live claimant) stays the way. Untried: completing the torn packet
    through the ring itself (type-2 no-ops written after the write index - -0.0 floats inside the packet, no-ops after
    it - the CP turned back on and the write index moved half a ring on), before any CP reset, while the ring's memory
    is still the program's.

## Whole packets (athlon64's X1650 Pro at a GLOS session switch, 2026-12-19; branch `w2fix`)

GLOS w2 4dc4e4a5's session switch 7a (a late take: GLOS unmaps a claimant's registers and stops it at its next
register access) left the X1650 Pro stuck again: `take app=2 at=late`, ten drains run out, `RBBM_STATUS` 94000140, no
reset clearing it. The coordinator's reading: cp.c gives the chip the write index once 256 dwords wait
(`COMMIT_DW`, in `radeon_cp_out` and `radeon_cp_advance`) and at every turn of room's wait; a packet written in pieces
could be given half written, and a program stopped there (frozen by the take, or killed) leaves the command processor
waiting inside the packet for dwords never given, `RPTR == WPTR`, the engine stuck (`R5STUCK tear=torn` makes the same
state on purpose, 12-19 morning above).

**Every writer of the ring** (the HAL's Radeon files; the back ends in `gl/src/backend/r300` and `radeon` and the
`rg/` devices write only by `radeon_cp_reg`/`radeon_out`, one packet a call, and call `radeon_cp_flush` or
`_flush_some` between calls):

| Writer | Packets | How written |
| --- | --- | --- |
| cp.c: `radeon_cp_reg` (so `radeon_out`: every register write of tri.c, r200tri.c, r300tri.c, tcl.c, engine2d.c while the ring runs), `radeon_cp_fence`, the start's `ISYNC_CNTL` | type 0, 2 dwords | one `radeon_cp_out` |
| cp.c: `queue_purge` | three type-0, 6 dwords | one `radeon_cp_out` |
| cp.c: the start's 16 no-ops; `radeon_cp_reserve`'s padding at the ring's end | type 2, 1 dword each | whole by nature |
| tri.c `prim` (R100 3D_DRAW_IMMD), r200tri.c `r200_prim` (3D_DRAW_IMMD_2) | one, the vertices in it | one reservation |
| r300tri.c `r300_draw` (3D_DRAW_IMMD_2, about 4,000 dwords a packet), `r300_draw_indices` (DRAW_INDX_2, its indices in it), `r300_draw_vbuf`, `r300_vbpntr` | one | one reservation each |
| tcl.c `table` (type-0 runs, 256 registers a packet), the material, `radeon_tcl_draw` (LOAD_VBPNTR + DRAW_VBUF), the indexed draws' pieces | one or two | one reservation each |
| r200tcl.c `table`, `arrays` (LOAD_VBPNTR), DRAW_VBUF_2, DRAW_INDX_2 + INDX_BUFFER (the draw and the buffer feeding it), DRAW_INDX / RNDR_GEN_INDX with indices | one or two | one reservation each |
| engine2d.c: the R200's colour expansion (CNTL_HOSTDATA_BLT, up to 4,106 dwords) | one | one `radeon_cp_out` |
| **engine2d.c `upload_rows`** (`radeon_upload`'s CNTL_HOSTDATA_BLT, up to 266 dwords: GLQuake's lightmaps and ClassiCube's water through the stream since 12-18, `tex_sub` on the R300 back end; the R100 back end's sub-images) | one | **its 10-dword head by one `radeon_cp_out`, its data by a second** |

`upload_rows` was the one packet written across calls. Its head went to the chip alone whenever the first call's
commit fell after it (246 dwords or more waiting) or the second call waited for room (it gives everything written, the
head included); a take or a kill before the data's own commit then left the command processor inside the packet.
GLQuake's dynamic lightmaps send them mid-frame (demo1: about one sub-image a frame, each a packet or more).

Operations of several whole packets, where an engine (not the CP) waits for the rest if the program stops between
them: engine2d.c's `radeon_mono` on the R100, R300, R400 and R500 families with the ring running (DST_HEIGHT_WIDTH,
then each dword to HOST_DATA0-7 / HOST_DATA_LAST as its own packet: the 2D engine waits for its data; no DOS-GL caller,
the `rg/` devices' mono only, and GLOS's attach runs without a ring); r300tri.c's `r300_tri0_draw` (DTRI3's) and
`r300_draw` with `DGL_R300_IMMD=0` (a test switch: SE_VF_CNTL with WALK_DATA, then each float to SE_PORT_DATA0 as its
own packet: the VAP waits for vertices); tri.c's `radeon_test_stick` (`DGL_TEST_STICK=1`: 3 vertices more claimed than
sent, on purpose). None is in a game's path; left as they are (a change would want silicon first).

**The change**: `upload_rows` gives its packet to `radeon_cp_out_parts` (cp.c, cold): room for the head and the data
reserved first, both copied in, then `radeon_cp_advance`. **The packet-end mark is the write index itself**: cp.c moves
`wptr` past a packet only once all of it is in the ring (`radeon_cp_advance` after a reservation of whole packets;
`radeon_cp_out` after copying whole packets, with no wait or register access inside the copy), and the flush, room's
wait and the `COMMIT_DW` commit give the chip `wptr`. With no caller splitting a packet, a separate `wptr_safe` would
equal `wptr` wherever the chip is given an index: a store a packet and a load a flush, for nothing. Room's wait runs
before any of a packet is written, so it holds no part of one and commits only whole packets; the room it waits for
(a packet is at most half the ring) always comes once the chip fetches what it was given. The rule is written at cp.c's
`COMMIT_DW` and at the calls' declarations (radeon.h): a call of `radeon_cp_out`, or a reservation and its advance,
holds whole packets. (`radeon_cp_out` still cuts a call of more than half the ring to half, which would tear the
packet: no caller comes near it, the largest being the R200's colour expansion at 4,106 dwords against the 64 KB
ring's 8,192; left so to keep the drawing paths' code where it was.)

**Layout** (DJGPP, against 1fc63b9's objects, the w2fix kit's build): no object's `.text`, `.data`, `.bss` or
`.text.hot` changed size and no symbol in them moved; engine2d.o's code is the same size, its call now
`radeon_cp_out_parts`; cp.o's cold section 208 bytes longer. Linked (TEXCUBE, the same library otherwise): no code
symbol before the cold code moved; the cold code after cp.o's 208 bytes on; `.data` and `.bss` start where they did
wherever the code's end had 208 bytes before the next 512-byte boundary (QDOSDGL had 216, FWHEEL 496, ECHOES 336, T02
456), 512 bytes later otherwise (TEXCUBE: 120).

**Tests** (host): `test_cppacket`, the real cp.c and engine2d.c on a model of a command processor that parses what it is
given at each write of `CP_RB_WPTR` (type 0 and 3 by their counts, type 2 one dword; a write index inside a packet
counted as torn) and carries out the host-data blits into a model of video memory; a freeze is a longjmp out at the
program's Nth register access, the access not made. `radeon_upload`'s packets (a half row, a kilobyte, rows across
kilobytes with half rows at both ends) after rings filled to each of 141 places against the commit and to 8 rings
nearly full (the chip fetching 8 dwords a read: room's wait mid-upload, the ring's end padded mid-upload), frozen at
every one of their register accesses: 2,525 freezes, the chip's write index at a packet's end every time, every byte
landing in the unfrozen runs. The upload as it was, in the same sweeps: 1,590 of 2,460 freezes torn, each of the two
ways on its own (the commit after the head, the data's wait for room); 1fc63b9's engine2d.c fails the test.
`radeon_cp_out_parts` with the ring stuck, or asked for more than half the ring, writes nothing.


### Whole units at the upload ports (after the w2fix2 kit's extra switch 7a, 2026-12-19)

On GLOS w2 31ec3865 with the w2fix2 kit, switches 7a, 7b and 8 passed; an extra 7a stuck the X1650 again
(`DGL_STATS=1`, a late take, `ends=0`): `RBBM_STATUS` 10000140 (idle) as GLOS's wait began, then 94000140 after ten
drains, TEXCUBE frozen mid-frame. With every packet whole, the cause was an operation over several packets.
r300tri.c fed the chip's upload ports one type-0 packet a dword:

- the R500's GA: GA_US_VECTOR_INDEX, then GA_US_VECTOR_DATA: the fragment program (`us_program`: 6 dwords an
  instruction), the environment colours (`r300_env_color`) and the program's constants (`r300_fprog_consts`): 4 a
  constant;
- the VAP (the whole R300 family): VAP_PVS_VECTOR_INDX_REG, then PVS_UPLOAD_DATA: the layouts' pass-through programs
  (`r300_layout_vec`, `r300_tri0_state`), the transform's programs (`r300_tcl_load`) and constants (`r300_tcl_const`):
  4 dwords each.

A commit (256 dwords waiting) or a wait for room between two of a unit's packets, then a take or a kill, left the port
holding part of an instruction for good: `GA_BUSY`. TEXCUBE changes its fragment program and constants between objects
at about 1,300 frames a second; GLQuake idles between frames.

The R100's and R200's TCL ports (SE_TCL_VECTOR and SCALAR, index then data: tcl.c, r200tcl.c) already went whole: the
index by one packet, the data in ONE_REG_WR table packets of at most 64 floats, whole vectors (every caller sends
multiples of 4). No other index-and-data port goes through the ring. The operations of several packets in the list
above (`radeon_mono`'s host data with the ring running, `r300_tri0_draw` and `DGL_R300_IMMD=0`'s SE_PORT_DATA0,
`DGL_TEST_STICK`) are as they were: none in a game's path.

**The change**: r300tri.c's writes of the two ports and their index registers go to `radeon_out_unit` (cp.c, cold), by
two macros, `pout` and `poutf` (the same calls, another callee). It takes the unit from the index register's write (the
GA's 6 or 4 by the index's type bit, the VAP's 4), reserves room for the whole unit at its first dword, writes each dword
in place as its own type-0 packet (the stream the chip sees is the one before), and moves the write index past the unit
only at its last (`radeon_cp_advance`). With the ring stuck at a unit's start it forgets the port, and the unit's
dwords go the way of every write to a stuck ring (dropped). Any other register goes as `radeon_out`, and with the ring
stopped everything does. Its state is one word in cp.o's `.data`, in room the section already had. `radeon_cp_reserve`,
`radeon_cp_advance` and `radeon_out` are marked `MGA_NOINLINE`, so the cold code calls them rather than copying them
(their code unchanged, byte for byte), and the two cold functions this branch added to cp.c (`radeon_out_unit`,
`radeon_cp_out_parts`) are compiled for size (`cold`; nothing in cp.c calls them, so no caller's code changes).

**Layout** (DJGPP, against b6975a2's objects, the w2fix2 kit's build):
- cp.o: `.text`, `.text.hot` and `.data` byte for byte the same, but for the new word in `.data`'s room after
  `purge_at` (which stays at 0); `.bss` the same; the cold code 160 bytes longer.
- r300tri.o: `.text` the same size, every instruction from 0x280 on the same; `us_program`, `tri0_target` and `zb_emit`
  in another order within the first 0x280 bytes (the compiler's order once `us_program`'s callee changed). The X1650's
  GLQuake A/B covers it.
- radeon_glwin.o (all cold): its chip table's flags in 16 bits (44 bytes an entry, every RADEON_* chip flag below
  1 << 16, checked at compile time): its cold data 208 bytes shorter, its code and behaviour the same.
- Every other object the same. So the cold code and data together are 48 bytes shorter than b6975a2's, which keeps
  every program's `.data` and `.bss` where the w2fix2 kit had them (QDOSDGL's code ended 8 bytes below a 512-byte
  boundary; TEXCUBE's 88 above one).
- Linked (the w2fix3 kit from bb9a895 against w2fix2's programs from b6975a2): in QDOSDGL, FWHEEL, ECHOES, T02 and
  TEXCUBE the only code symbols before the cold code that moved are r300tri.o's three; `.data` and `.bss` start where
  they did in every program, PRBOOMP's by its sections, and no data symbol moved. QDOSDGL's code now ends 56 bytes
  below its 512-byte boundary. Against the w2fix kit (1fc63b9): QDOSDGL's, FWHEEL's, ECHOES's and T02's `.data` and
  `.bss` where they were; PRBOOMP's and TEXCUBE's 512 bytes later (since b6975a2's cold code).

**Tests** (host): `test_cppacket`'s model now also follows the ports, from every type-0 packet's registers (the
GA's unit by its index's type, the VAP's 4, the R100's and R200's TCL vectors 4), a write index that leaves one inside a
unit counted as a cut. With r300tri.c, r500fp.c, tcl.c and r200tcl.c linked, each at 149 placements (141 against the
commit, 8 rings nearly full: room's wait mid-work, the ring's end padded), frozen at every register access: TEXCUBE's
churn on the R500 (an object at a time: a lightmap, the layout's program, the fixed function's fragment program, the
environment colour, the fragment constants, a vertex program and its constants, a triangle) 7,004 freezes, on the
RV350 6,669, the TCL's constants on the R100 and the R200 1,141 each: no torn packet, no cut unit. The ports fed one
packet a dword (the same streams by `radeon_out`, as before): 1,577 of 4,064 freezes cut; b6975a2's r300tri.c fails the
test (the R500's churn 2,620 cut, the RV350's 1,822). gl's `test_r500fp` (its model of the R500's GA) takes the new
call as its register writes.


## The freeze probe (a test build; 2026-12-19, branch `w2fix`)

With w2fix3 on GLOS 474e33b5, TEXCUBE in a window (the engine's transform, ~1,100 frames a second) paused by GLOS at
an arbitrary trap mid-frame left the X1650 at 94000140 54 ms later, the CP idle with `RPTR == WPTR`, nothing
recovering it: every packet and upload unit whole, yet some given index still leaves the GA waiting. The probe looks
for that moment on silicon.

- **Build**: `make -C gl PROBE=1 lib examples` (gl/Makefile: `-DRADEON_FREEZE_PROBE=1`, folded into
  `build/prof_mode` like `PROF=1`, so going back without it rebuilds the normal library); a program linked against
  that library carries the probe. The normal build's objects are byte for byte the same with and without the probe's
  source (every part of it under the flag; `radeon_cp_flush`'s definition is written `(radeon_cp_flush)` so the probe's
  macro can't touch it).
- **What it does** (cp.c): every `radeon_cp_flush()` goes through `radeon_cp_flush_at(__FILE__, __LINE__)`, so each
  given index has its caller (room's wait, the 256-dword commit in `radeon_cp_out` or `radeon_cp_advance`, the purge
  before a sync, the back end's swap or sync, ...). After every Kth given index (`DGL_RADEON_FREEZE=K`, 1 when unset,
  0 off) nothing is written for 30 ms; then `RBBM_STATUS`, `CP_RB_RPTR` and `CP_CSQ_STAT` are read. Fetched to the
  index and the engine still busy is a hit, said once a call site and frame (the frame counted at the device's swap,
  full screen or windowed; at most 64 said): the status (`GA_BUSY` named), the caller, the 48 dwords before the index
  (`DGL-RADEON freeze tail`), the last ten packets that start in them (`freeze packets`: type, register or opcode,
  count; decoded from the last given index at least 48 back, every given index being a packet's end), the dwords
  written and not given and a port's open unit, the GART's entries for the ring's page and the vertex area,
  `PCIE_TX_GART_CNTL` and `PCIE_TX_GART_ERROR`, the GART's, the vertex area's and video memory's ranges, the frame
  buffer's write-combining (`sys_wc_state`), and the last `3D_LOAD_VBPNTR`'s streams (each stream's address and the
  last byte of its highest vertex, each said to fall in the ring, the vertex area, the GART's other entries, video
  memory, or nowhere mapped) with the last draw's count, `VF_MAX_VTX_INDX` and largest index (r300tri.c's hooks,
  under the flag). Then the program goes on; the next probe or flush to find the engine idle says how long after (or
  that it was still busy a second on). Not fetched to the index after 30 ms is counted as still fetching. Totals and
  each call site's hits at the ring's stop.
- **The GART, read for the coordinator's question**: the R300 family's PCIe GART entries are the page's physical
  address >> 8 | 0xC (readable, writable; bit 0, unsnooped, clear), so the chip's reads of the ring and the vertex
  area in DOS memory are snooped; `PCIE_TX_GART_CNTL` is `EN | UNMAPPED_ACCESS_DISCARD` with `DISCARD_RD_ADDR` the
  frame buffer's start, so a fetch outside the GART's range reads there instead (hence the streams' ranges in the
  log). A CLFLUSH comparison of the tail would show nothing on write-back memory (the flush writes the line back), so
  it isn't made.
- **Tests** (host): `test_cpprobe`, cp.c built with the probe on a model whose engine waits after a marked write until
  more is given (or for good): every Kth index probed (unset, 7, 0), nothing written in the 30 ms, a hit's lines (the
  caller's file and line, `GA_BUSY`, the tail, the last packets with the waiting write last, the GART line, a stream
  nowhere mapped, the draw), the engine idle after more is given and said, still busy a second on, once a site and
  frame, still fetching counted, the totals and each site's hits; every line within GLOS's 256 bytes.
