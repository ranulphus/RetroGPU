# The S3 ViRGE/DX: a plan

**Status (2026-11-14): v1, the owner's answers in (below). V0, V1 and V2 done in Loop A and on main (V2:
Gouraud, Z, blending, fog and textures in three formats, NEAREST/LINEAR, perspective, mipmaps, modulate, within
VTRI's tolerances on both boards). B1 has landed; V3 (the ViRGE/DX as a RetroGPU device) built in Loop A (below), GLOS's
desktop on it to come with GLOS's session; then B2 (the owner's order). On bench C (2026-11-18 and 19) the 2D
layer and the device pass byte for byte, and VTRI's 15 cases all pass once two of 86Box's constants were
corrected (below, "On bench C"; 86Box local patch 0135).**

The owner's decisions (2026-11-12, `gl/docs/backends.md`): the ViRGE/DX is the first card after the Matrox ones,
before the Riva TNT2; DOS-GL, GLOS's desktop and Glide all run on it; the card is bench C's (the 486DX4, PCI,
4 MB). The owner then asked for the implementation to begin.

## What V0 found (Loop A, `--machine 486dx4 --card virge`, `VPROBE.EXE`)

- **The chip:** PCI `5333:8A01` revision 00 (the ViRGE/DX and /GX share the ID; CR2F tells them apart), its
  64 MB window at BAR0 (`E0000000` here); CR2D/CR2E repeat the ID; CR30 = `E1`; CR36 = `12`, 4 MB.
- **The BIOS (86Box's generic `86c375_1.bin`):** "S3 Incorporated. 86C375/86C385", **VBE 1.2: no linear
  framebuffer** in any mode. 25 modes: 8-bit up to 1600x1200; 15, 16 and 32 bits up to 1280x1024 (32 bits to
  1024x768); 640x480 at 16 bits is mode `111`, at 15 bits `110`.
- **A linear framebuffer anyway:** set the mode through the BIOS, then open the chip's linear address window
  ourselves (CR58 bit 4, size bits 2:0, at BAR0 through CR59/CR5A). Colour bars drawn through it read back exactly
  on the emulated screen. GLOS's desktop and DOS-GL can therefore use the ViRGE/DX through its own device code
  even where the BIOS has no VBE 2.0 (real ViRGE/DX BIOSes vary: bench C's is checked in V1).
- **What 86Box's model draws** (`vid_s3_virge.c`; to be checked on bench C):
  - 3D at 16 bits is **RGB555**, not RGB565, so a 3D screen is a 15-bit mode (`110`, `113`, `116`); its 24-bit 3D
    format packs 3 bytes a pixel, and the BIOS's true-colour modes are 4 bytes a pixel, so 3D runs in 15 bits;
  - 16-bit Z with eight compare functions; Gouraud; ARGB8888/4444/1555 textures, perspective-correct, bilinear,
    mipmaps; decal, modulate and reflection; one blend (source alpha); fog by the vertex alpha; no stencil;
  - the CPU sets each triangle up (edge slopes and gradients), as for the Matrox cards today;
  - 2D: blits, fills, lines, colour expansion, a hardware cursor; the chip's registers at BAR0 + 16 MB (CR53 bit 3).

## How it fits RetroGPU

B0's two levels (`gl/docs/backend-interface.md`): a **device** beside the HAL (cards, modes, surfaces, present,
memory, 2D, the cursor) for GL, Glide and GLOS's desktop, and **drawing back ends** on top. The interface itself
is B1, built by GLOS v1's session after GLOS's phase B (the owner's answer, 2026-11-09). So the ViRGE work splits
into what needs nothing of B1 (the chip's register layer, its 2D and 3D bring-up, tested on their own) and what
plugs into B1 once it lands.

```
  GL's ViRGE back end (gl/src/backend/virge/)   Glide's (glide/)        GLOS's desktop
        |                                           |                         |
  the ViRGE device (hal/, B1's rg_device): modes (BIOS + the linear window), surfaces, present, memory, 2D, cursor
        |
  the ViRGE register layer (hal/, this plan's V1-V2): MMIO, engine sync, 2D engine, 3D triangle set-up
```

## Steps

| Step | What | Needs | Exit |
|---|---|---|---|
| **V0** | Loop A's `virge` card (86Box `virge_dx_pci`, generic BIOS, 4 MB; its ROM folder in the sparse set); `VPROBE.EXE` | - | Done: PCI, IDs, the BIOS's modes, a linear window through a VBE 1.2 BIOS (Loop A, 486DX4 profile) |
| **V1** | The register layer: the MMIO window, the engine's FIFO and idle wait, mode set by the BIOS plus the linear window, display start (for page flips), the 2D engine (fill, screen-to-screen blit, image upload, colour expansion, lines, the cursor). A 2D test (`VTWOD`) against the software 2D reference the Matrox `twodtest` uses (`tests/hal/sw2d.c`); bench C's own BIOS listed | V0 | `VTWOD` pixel-exact in Loop A on the 486DX4 and Pentium II profiles; bench C: `VPROBE` and `VTWOD` pass |
| **V2** | The 3D triangle: host set-up into the chip's triangle registers (edges, colour, Z, perspective texture coordinates), texture upload in its formats, Z clear. A test (`VTRI`) drawing the conformance scenes' triangles straight through it, compared with OSMesa at the tolerances of DOS-GL's conformance (D16) | V1 | `VTRI` within tolerance in Loop A; bench C agrees with 86Box, or each difference is written down (as `docs/emulated-g200.md` does for the Matrox model) |
| **V3** | The ViRGE device on B1's interface: probe, modes, surfaces (front, back, Z in the 4 MB), present (flip or copy), memory, 2D, cursor | B1 | `DGL_DEVICE=virge` opens, clears and presents; GLOS's desktop on it through the device (with GLOS's session) |
| **V4** | GL's ViRGE back end: state validation, textures (GL's formats converted to the chip's), triangles; what the chip cannot do (blends other than source alpha, fog with blending, stencil) approximated and listed (the owner, 2026-12-14: no software fallback; "V4" below) | V3 | Done 2026-12-15: DOS-GL's conformance on bench C's ViRGE/DX, 53 of 53 run tests within the listed approximations; its flips steady (VFLIP, GTA's replay). Fifth Wheel dropped by the owner; GLOS's screensavers and the Trio3D (VR4) later |
| **V5** | Glide's ViRGE back end: Glide's state on the chip, its combines and blends approximated where the chip cannot, listed per game (as the G100's were) | V3; Glide's drawing seam (B0's second level for Glide) | The Glide conformance suite with the approximations listed; GTA and Screamer Rally replays with stated tolerances |
| **V6** | Docs and the PRDs: DOS-GL's other-vendor non-goal, the Glide runtime's Matrox-only scope, a decision for the ViRGE's place | V4, V5 | The owner's review |

**Tests in tiers** (the owner's rule): the host for set-up arithmetic (V2's set-up computed natively and checked
against OSMesa's triangles' coverage), a short Loop A smoke on the `virge` card per change, the full matrix before
merges, and bench C as the silicon tier (`ssh bench-486`; GLOS installed from the setup floppy).

**Not copied from 86Box:** its model is GPL and RetroGPU is MIT, so 86Box is used only as an emulator to run
against. The register facts come from S3's 86C375 data book and the bench; the plan's references and their
licences are listed in V1 before any code is written from them.

## V1 so far

- **The register layer** (`hal/include/virge/`, `hal/src/virge/`, its own library `libvirge.a`, apart from the
  Matrox HAL's): the chip found on PCI, its window and new MMIO opened after every BIOS mode set, modes from the
  BIOS's list (15 and 16 bits told apart by their green field), the engine's FIFO and idle wait.
- **2D** (`engine2d.c`), with the Matrox HAL's calls' meaning (`engine_*` in `mga/hal.h`): fills, copies (any
  overlap) and copies between surfaces, colour expansion and images from the CPU. Its 11-bit unsigned coordinates
  mean every operation is trimmed to the clip in software; trimmed CPU data is repacked.
- **The cursor and the display start** (`cursor.c`), as the Matrox HAL's `cursor_*` and `crtc_set_start`: the
  64 x 64 AND/XOR image word-interleaved on a 1 KB boundary (Windows-style), its colours converted to the mode's
  pixels (on this chip they are pixel values, not DAC colours), positions with the edge offsets; the display start
  in 4-byte units, 20 bits (CR0D, CR0C, CR69, and CR31/CR51 kept in step).
- **`VTWOD`** draws each primitive on the screen and two surfaces of other pitches and compares VRAM byte for byte
  with `tests/hal/sw2d.c`'s model at 8 and 16 bits, then reads the cursor (inside and clipped at the top left) and
  two display starts (past 1 MB, and 3 MB) from the emulated monitor: all 19 checks pass on the 486DX4 and
  Pentium II profiles. The 1-bit data's order (the leftmost pixel in bit 7, as GLOS's glyphs) is the chip's own.
- **`tools/regress.sh`:** `VTWOD` on the 486DX4 in the smoke tier; `VPROBE` and `VTWOD` on both boards in the
  merge tier.
- **Not yet:** 24-bit 2D (no 24-bit mode in the BIOS's list; bench C's BIOS may differ), colour patterns, lines and
  polygons (nothing asks for them yet).
- **For GLOS** (its session, 2026-11-12): its desktop takes only VBE modes with a linear framebuffer, in 8, 16
  (RGB565) or 32 bits; on this card the linear window has to come from this layer (later its device level), and
  a 15-bit desktop is a new screen format for GLOS (its windows already carry their format).
- **Bench C:** VPROBE and VTWOD pass on the real card (below, "On bench C").

## V2 so far

- **The set-up** (`hal/src/virge/tri.c`): vertices sorted bottom to top; the lines whose centres are inside
  (01's part from the bottom line `TYS`, then 12's); side 02's X at the first line and every line's step up
  (`TdXdY02`), the other side's likewise (`TXEND01`/`TdXdY01`, then `TXEND12`/`TdXdY12` from the first line of
  12's part); edges set half a pixel left, so the engine's ceil() picks the pixels whose centres are inside:
  OpenGL's rule, top-left included. Attributes: each start value is the attribute's plane at side 02 on the first
  line; its Y delta follows side 02 up a line (`dA/dx * TdXdY02 - dA/dy`); its X delta is per pixel **in the
  drawing direction** (negated when side 02 is on the right).
- **`VTRI`**, against OpenGL's rules worked out in the program: random triangles, a seamless jittered mesh (a gap
  or a pixel drawn twice shows) and Z-tested overlaps. In Loop A on both boards: coverage exact everywhere, colours
  within a step of 5 bits everywhere, Z's choice agreeing but for 0.24% of pixels where two depths nearly tie.
- **Textures** (`virge_3d_texture`, `virge_tex_load`; ARGB8888, ARGB4444 and ARGB1555, square, 1 to 512 texels a
  side, mipmaps largest first and packed after it). The planes: U and V are the texel position in the largest level,
  moved half a texel back for LINEAR (the engine weights the texel at the integer part and the next, with no
  half-texel offset of its own) and by whole textures so none is negative (start values must be; the engine wraps).
  With perspective, U and V are that times W, and W is 1/w scaled so the triangle's largest is 2^30 (fewer bits if U
  would not fit). D, the mipmap level (its integer part; 0 the largest), is OpenGL's level of detail plus a half
  (the nearest level), worked out at each vertex and held to the levels there are. Environments: DECAL (as the
  unlit triangle, unless fog or the vertex's alpha needs the lit one), MODULATE, REFLECTION (the sum). Blending:
  SRC_ALPHA, ONE_MINUS_SRC_ALPHA with the texel's alpha or the vertex's; fog by the vertex's alpha. Always wrapped
  (OpenGL's REPEAT); CLAMP waits for the border colour work in V3.
- **What the engine cannot do as OpenGL does** (approximated; logged by DOS-GL's back end in V3): LINEAR
  magnification beside NEAREST minification (one filter a triangle); MODULATE's alpha (the texel's or the vertex's,
  not their product); the level of detail with perspective (a plane through the vertices' values, not per pixel);
  LINEAR's half-texel move at smaller levels (it is the largest level's half texel); between-level filtering
  (86Box's model has none: `M2TPP`/`M8TPP` sample one level); non-square textures (padded or repeated by the back
  end); more than 15 repeats of a texture across one triangle without perspective (U's 31 bits; the back end splits).
- **`VTRI`'s texture cases** (and `blend`, the vertex's alpha on Gouraud triangles), against OpenGL's sampling
  worked out in the program (perspective-correct coordinates, the level of detail from the derivatives at each
  pixel): `tex-nearest`, `tex-linear`, `tex-persp`, `tex-persp-linear` (ARGB1555, 256 texels), `tex-mip` (128, 8
  levels, minified up to 6 texels a pixel), `tex-modulate` (ARGB4444, 64), `tex-8888` (32, perspective),
  `tex-alpha` (the texel's alpha over a Gouraud layer), `tex-fog`. All pass on both boards, the same pixels
  (P2 board 28 s for the whole program, 486 82 s): NEAREST's texels picked differently at their edges for under 2%
  of pixels, LINEAR within two steps, the rest within one but for under 0.3%. `VTRI only=CASE k=MIN,MAX` runs one
  case at other scales.
- **Settled on bench C** (2026-11-19; below, "On bench C"): Z along a line (`TdZdX`) has the data book's 15
  fractional bits, not the 16 of 86Box's model, and with perspective U is the texel position times W over 2^7
  (`PERSP_UW_SHIFT`), the first ViRGE's scale in 86Box's model, not the 16 times larger one it gives the DX. Both
  were wrong in the model for the DX and are corrected by 86Box local patch 0135. `virge_tri_tune` (VTRI's
  `pshift=N`, `zfrac=N`) still changes them for a sweep. The other open points read as the model has them
  (below); the source stride of flat textures of 2 texels or fewer is still untested.
- **References:** the data book and measurement only. Mesa's old ViRGE driver (`s3v`, Mesa 6-7) carries no licence
  in its files (an author's name only) and is not in Mesa's licence list, so nothing is taken from it; 86Box's
  model is GPL and only run against (its behaviour read for facts, its code not used).

## V3 so far

- **The device table grew 2D and the cursor** (`hal/include/rg/device.h`), as B0 drew them and B1 left out (GL
  did not need them): `surface` (the open context's colour buffers), `target`, `clip`, `fill`, `copy`,
  `copy_from`, `image`, `mono` (`RG_MONO_TRANSPARENT`), and `cursor_load`, `cursor_colours` (0xRRGGBB, the
  Matrox HAL's meaning), `cursor_show`, `cursor_move`. The Matrox device maps them onto the HAL's `engine_*` and
  `cursor_*`; nothing GL draws changes.
- **The ViRGE/DX device** (`hal/src/rg/virge.c`, on the ViRGE layer): the BIOS's 15-, 16- and 24-bit modes (8 is
  palettized, and neither engine draws 32); colour buffers A and B, a 16-bit depth buffer (the 3D engine's Z, its
  pitch rounded to the 2D engine's 8 bytes), the rest for textures, each 4 KB aligned; a swap by the display start
  in the vertical blank; reads to RGBA8 at 15, 16 and 24 bits; no GLOS window (B3's software path will show a
  window's pixels for cards other than Matrox ones). The layer gained `virge_list_modes` and `virge_idle`.
- **The choice:** DGL_DEVICE `mga` or `virge`; unset, the Matrox card first, then the ViRGE/DX. With neither,
  the reasons of both. Until V4 DOS-GL drew on the Matrox device only (then on a ViRGE-only PC its software renderer
  through VBE, B3), while `dglEnumModes` and `dglGetDeviceInfo` described the card; V4 gives it a back end of its
  own (`gl/src/backend/virge/backend.c`).
- **`RGDEV`** (`tests/rg/rgdev.c`): a device driven through the table alone: chosen as DOS-GL chooses, its
  modes listed, a 640x480 context opened (double buffered, with depth) and found black, 200 random 2D operations
  into the hidden buffer compared pixel for pixel through the device's own read with `tests/hal/sw2d.c`'s model,
  shown by a swap and read again from the front, the cursor shown and its colour checked white on the screen (the
  unit tester's capture), closed. In Loop A it passes on the ViRGE/DX (486 and P2 boards, 16 and 15 bits) and on
  the Matrox device (G400 and G200), the same program and the same script: the table fits a second card. In the
  smoke tier on the P2 board, and the merge tier on all four.
- **Still V3's:** GLOS's desktop on the device (its session's plan, with the API above). RGDEV passes on bench C.

## On bench C (the real ViRGE/DX, 2026-11-18 and 19)

Bench C is the 486DX4-100 (PCI) with a ViRGE/DX of 4 MB, under GLOS; the programs run as jobs through GLOS's
SSH (`tools/bench/run.py --pc bench-486`), their lines read from GLOS's log.
- **The chip:** `5333:8A01`, an 86C375 (the ViRGE/DX) revision 1, 4 MB. Its BIOS is VBE 2.0, with a linear window
  at `F0000000` (86Box's ViRGE BIOS is VBE 1.2, banked only), so DOS-GL's VBE path copies to it linearly.
- **2D and the device:** VTWOD's fills, copies, copies between surfaces, colour expansion and images, and RGDEV's
  200 random operations through the device table, are byte for byte the same as `tests/hal/sw2d.c`'s model, as in
  Loop A. (VPROBE's colour bars and VTWOD's cursor and display-start reads use Loop A's screen capture, which
  the bench doesn't have.)
- **VTRI:** with 86Box's two constants, `zbuf`, `tex-persp`, `tex-persp-linear` and `tex-8888` failed on nearly
  every pixel they drew; every other case passed. A sweep of five rounds (`pshift` 7, 9, 11, 13, 15; `zfrac` 15
  beside the model's 16) gave the same counts in every round: only `pshift=7` passes the perspective cases, and
  `zfrac=15` passes `zbuf` (11 pixels off by more than a step, of 67,206). With those as the defaults all 15
  cases pass (`zbuf` 12 off; `tex-persp` 702, `tex-persp-linear` 27, `tex-8888` 283, NEAREST's texel edges as
  in Loop A).
- **What the passing cases settle:**
  - **U and V without perspective:** the model's 2^(27 - s) to a texel is the chip's (`tex-modulate` at 64 texels
    and `tex-mip` at 128 pass); the data book's S12.8.11 reading is not.
  - **LINEAR's sample points:** about the texel's corner, as the model; the half-texel move for OpenGL stays.
  - **The first pixel's offset:** NEAREST picks a neighbouring texel for 1.7-1.9% of pixels (`tex-nearest`,
    `tex-mip`), as in Loop A, so the chip steps from the edge as the model does. The set-up doesn't take half of
    it back; V4's conformance decides whether that is worth doing.
  - **The formats:** ARGB1555, ARGB4444 and ARGB8888 textures, 15-bit output, the 16-bit Z buffer.
  - Dithering and the unlit triangle's alpha are not told apart by VTRI: `blend` and `tex-fog` pass within its
    tolerances.
- **86Box local patch 0135** (`tools/86box/patches/local/`): the emulated ViRGE/DX takes U/W and V/W with the
  86C325's samplers and steps Z along a line by twice `TdZdX`; the other ViRGE models are unchanged. VTRI's
  defaults pass in Loop A with it on both boards, as on the card; with the old constants (`pshift=11 zfrac=16`)
  the patched model fails the same four cases as the card did, by nearly the same counts (`tex-persp` 41,478
  pixels off in both, from the same first pixel; `tex-8888` 42,547 against 42,546).
- **The chip's dither (found by V4's t76; the card's as well as 86Box's):** every 3D pixel is dithered, with no
  control: the engine's 3D command has no dither bit (its 32 bits are all its other fields, as `regs_virge.h` and the
  model decode them), so neither GL_DITHER nor anything else turns it off. 86Box does the same by a device setting
  (its ViRGE's "dithering", on by default; Loop A's harness keeps it). A blended pixel under an alpha-0 texel is
  therefore re-quantised where GL leaves it: t76's own check, 51,321 of 257,224 pixels changed, worst by 17, in Loop
  A and on bench C's ViRGE/DX alike (VR3, 2026-12-15). A listed approximation of the back end's: the GL manifest
  excuses t76's alpha0 for the `virge` class everywhere (`excuse`; `excuse_loopa` is for an emulator's own gaps).

## V5 so far (Glide on the ViRGE/DX: the plan of 2026-11-20)

- **The owner's choices (2026-11-20):**
  - a 15-bit screen at the BIOS's pitch, with every LFB lock through the core's converting shadow;
  - blends the chip can't do drawn as a 50% blend;
  - the live games on bench C as well as the replays.
- **W1, the layer in the Open Watcom build:**
  - `tri.c` builds with Open Watcom. Under `__WATCOMC__` only, `floor` and `ceil` go through `fp.h`'s exact
    `mga_floor`, `ldexp` is an exact power-of-two multiply, and the log is a series. DJGPP keeps libm, so
    DOS-GL's triangles are unchanged (VTRI passes as before).
  - `HAL_OW_RG` gains `rg/virge.c` and the layer.
  - `rg_virge_layout` (`rg/virge_dev.h`) gives the buffers' places.
  - **`VFLIP`** (`tests/virge/vflip.c`), for someone watching bench C: two buffers flipped each frame, the hidden
    one cleared to black for 8 ms. Steady colour means the start is taken from the next frame; black flashes
    mean a frame late. Phase 1 is blue, in the device's order (retrace, then start); phase 2 green, start first.
    It runs in Loop A; bench C, watched, decides the device's order.
- **W2, the core:**
  - `mg.screen555`: the LFB's pixel helpers convert 565 to and from 555, and every lock is shadowed.
  - The back-end table gains `tex_square` (square slots padded as the texture repeats) and `tex_no565`
    (opaque levels as 1555).
  - `backend/share.{c,h}`: the TNT2's level model and split, copied (the TNT2 keeps its own until it is back
    on a bench).
- **W3, the back end** (`glide/src/backend/virge/virge.c`):
  - **The window:** the 15-bit mode, double buffered, Z16; clears by the 2D engine with an engine sync around
    them; swaps by the display start, written first.
  - **Clipping and edges:** triangles clipped to the clip window in software (the engine's coordinates are
    unsigned); x a 64th of a pixel left.
  - **Levels and filters:** the Voodoo's level per piece. One filter a triangle, the Voodoo's minification
    choice at the piece's centre.
  - **Combines and blends:**
    - the combines on DECAL, MODULATE and REFLECTION, with the vertices' colours from the core's combine
      units;
    - untextured non-affine combines cut finer;
    - SRC_ALPHA blending by the texel's or the vertex's alpha, the other blends 50%;
    - keyed variants for the chroma key and the texel's alpha test;
    - MULT2 fog as a black triangle under the engine's fog.
  - **Clamping:** the engine always wraps. A clamped triangle is cut in texture space along the edges (half a
    texel inside with bilinear) and the outer pieces are drawn at the centre of the bound level's edge texel;
    the level stays the Voodoo's.
- **W4, the tests:**
  - **Glide conformance in Loop A:** 27 of 27 on the Pentium II board and on the 486, with the manifest's
    `virge` class:
    - t04 edges within a sixteenth of a pixel;
    - t07 W-buffering in Z16, not gating;
    - t13's approximate cells: adds with alpha, subtraction, texel-alpha lerps, the specular forms, products of
      the texel's and the vertex's alpha;
    - t22 gamma, not gating.
  - **The replays in Loop A:** GTA (frames 60-295) at most 0.012% out, Screamer Rally (60-240) at most 0.23%.
  - **Bench C** (in V4's VR3, 2026-12-15, V4 below): Glide's conformance 26 of 26 gating, the replays within
    their tolerances, the flips watched (GTA's flashes were the Open Watcom clock's, fixed in b59293a).
  - **Owed:** the live games on bench C; the Matrox REGCRC check of W2 (running).

## V4 (DOS-GL on the ViRGE/DX and the Trio3D: the plan of 2026-12-14, branch `virge4`, done 2026-12-15)

- **The owner's answers (2026-12-14):** draws the chip can't do are approximated and listed, with no per-draw
  software fallback (November's "to the software renderer once B2 exists" withdrawn: on a 486 it reads video memory
  back at 6-8 MB/s); windowed GL on a ViRGE desktop is out of V4 (full screen only; it goes with the windowed-GL
  plan's W6); the Trio3D's run (VR4) waits for bench A's onboard chip.
- **Colour (VR0):** the 3D draws 16-bit pixels only as RGB555, so the context fits the colour, not the device (whose
  565 modes RGDEV and GLOS's desktop use): a back end's `draws_555` makes `fit_colour` open a 15-bit mode where a
  program asks for 16 bits (a DGL-INFO line), or 24 (packed, not drawn in V4); `exact` refuses them.
- **The back end (VR1, `gl/src/backend/virge/backend.c`):** its own copy of the CPU front half. The engine takes
  unsigned window coordinates and clips only to the whole target, so every primitive is clipped in clip space to the
  near and far planes and a guard band, then cut exactly in window space to the rectangle the viewport, the scissor
  and the window share (texture coordinates perspective-correct; lines and points widened to quads first).
  `test_virgebe` (gl's host tests) runs it on the real clipper and checks every vertex given `virge_tri` lies in the
  target, and every pixel against the primitive's own. Coverage is tri.c's own top-left rule (no 64th-pixel shift:
  that was the Voodoo's in Glide's back end). Textures in square slots of at least 8 x 8, ARGB1555 or ARGB4444, the
  device's memory after the buffers; clears by the 2D engine; `read_depth` from Z16.
- **The approximations (VR2, VR2b),** each said once (`DGL-WARN virge: ...`):
  - the alpha test by a keyed copy of the texture (failing texels' alpha 0, drawn with the texel's alpha blend; the
    engine still writes their depth); on the vertices' alpha, each piece cut exactly where it crosses the reference;
  - the lightmap pairs ((ZERO, SRC_COLOR), (DST_COLOR, ZERO), (ZERO, ONE_MINUS_SRC_COLOR)) by a black copy whose
    alpha is 1 - L (or L), with the texel's alpha blend: exact for grey textures (GLQuake's), the luminance for
    coloured ones (the chip has no write masks for a pass a channel);
  - (SRC_ALPHA, ONE) by the alpha blend (alpha 0 exact); other pairs a 50% blend (`DGL_VIRGE_BLEND=skip`: not drawn);
  - fog on untextured triangles through a white texel; none under the vertex's alpha blend or a lightmap pair;
  - environments: GL_ADD as the engine's REFLECTION; GL_BLEND by an inverted copy (exact with a black environment
    colour); GL_DECAL of an RGBA texture in two passes (the vertices' colour, then the texel by its alpha at the same
    depths) where nothing else needs the alpha, else the texel; MODULATE's alpha the texel's alone;
  - clamped textures cut where the coordinate leaves the texture, the pieces outside held at the edge texel (Glide's
    clamp cuts; GL_CLAMP as GL_CLAMP_TO_EDGE);
  - levels: the chip's own at each pixel by default; `DGL_VIRGE_LOD=host` chooses GL's level and filter a piece at a
    time (the Permedia 2's); no trilinear filter;
  - `GL_MAX_TEXTURE_SIZE` 512 (the chip's; conformance t27 copies the frame in tiles below 1024, as main's SiS 6326
    work made it).
- **The layer (VR2):** `virge_find` takes the chip only as the primary VGA card (its PCI I/O decode on; behind a
  bridge, the bridge's VGA Enable): the layer drives its CRTC through the VGA's ports, and a second ViRGE would
  otherwise outrank the other cards in DOS-GL's choice.
- **Loop A (86Box's ViRGE/DX):** the conformance runner's `--machine` and `--mem` (VR0) run the 486dx4 with bench
  C's 32 MB as well as bf6, results apart. bf6 at 46bc38f (VR2): 40 of the 53 tests run passed (32 skip by
  capability); the 13 failures led to t06's clamp cuts, t76's (SRC_ALPHA, ONE) by the alpha blend, t83's signed fog
  coordinates, t21's two-pass DECAL and t27's frame in tiles (main's), the rest being the approximations above as
  designed (t09, t20, t21's panel C, t22, t24, t25, t28, t30, t85_1). The manifest's `virge` class gives each
  approximated frame its measured fraction and a little more, with its `_why`; with it 53 of 53 run tests pass on
  both boards, the 486dx4 measuring every frame as bf6 to four decimals. VR0's Matrox REGCRC: 84 of 85 identical
  (t27's own change). VTRI on both boards and Glide's ViRGE conformance (54 of 54) after the layer's changes.
- **Bench C (VR3, 2026-12-15; the 486DX4-100, 32 MB, the ViRGE/DX; native GLOS main fb5814ae):**
  - **DOS-GL's conformance, in machines (virge4 061eaaa):** 53 of 53 run tests pass (t76 by its excuse), 32 skip by
    capability or the manifest, all as in Loop A; every approximated frame within 0.002 of Loop A's fraction (t09
    0.5360 against 0.5356, t20 0.1963, t22 0.4713, t24 0.4519, t25 0.4350, t30 0.1078, t85 0.0763, t76's frame 5.67%
    against 5.57%). t76's alpha0 check failed pixel for pixel as in Loop A (51,321 of 257,224, worst by 17): the chip
    dithers (above). t70 froze the whole PC once (black screen, no network) at the 67th GLOS session since the boot,
    before its first line after HX-START; after a restart it ran (SKIPPED: no depth textures) with the rest, and it
    hasn't come back: not explained (a soak of short sessions would show whether it recurs near the 67th).
  - **Glide's conformance (V5's owed):** 26 of 26 gating pass; t22 (gamma, not gating) has no frames to judge there
    (no capture on bench C).
  - **The replays against the emulated Voodoo's frames:** GTA (60-295) at most 0.02% of pixels out, Screamer Rally
    (60-240) at most 0.23%.
  - **Flips** (the owner watching VFLIP and GTA's replay, five rounds). The chip takes the display start at the
    vertical blank: a start written after the retrace wait is shown a frame late (VFLIP's blue phase flashed black,
    its green, the start first, steady). The changes, each watched on bench C:
    - 54f94b5: `virge_flip` (cursor.c, Glide's swap and DOS-GL's device alike, on both chips) writes the start with
      nothing before it; its guard for the blank's lines before the retrace, which waited for the retrace first, is
      gone. GTA's random black and half-drawn flashes stayed ("all basically the same").
    - 50b50d6: every flip waits for at least one retrace whatever the interval (Glide's interval 0 did no wait, and
      DOS-GL's device without vsync on a card over 4 MB: the next frame drawn into the buffer on screen; VFLIP's red
      phase shows that case). GTA's trace swaps at interval 1 all the same, so not GTA's flashes. The retrace polled
      with the clock read every 64th poll: VFLIP's waits had timed out (50 ms) 66-70 times of about 180 a phase,
      the retrace's two lines (64 us) missed between polls that each read a trapped port and the trapped PIT.
    - 0e86d15: the start's CRTC writes and the retrace polls through new MMIO (the ViRGE answers the VGA's ports
      3B0h-3DFh at 83B0h-83DFh, as X.Org's s3virge reaches them; 86Box models it), which a GLOS machine doesn't trap
      (it passes a full-screen machine's 3B0h-3DFh one trapped access at a time): VFLIP's time-outs 13, then 1 in 420.
    - 3567cc8, reverted: the subsystem status's sticky vertical sync bit (VSY, 8504h bit 0) never sets on the card
      with the interrupts' enables at 0, and enabling the chip's interrupt under GLOS is a risk.
    - b59293a, the cause of GTA's flashes: Glide's OVL is built with Open Watcom, whose `sys_time_us` is the BIOS
      tick (54.9 ms steps, `hal/port/ow_dos4g.c`), so the flip's 50 ms limit came at the next tick, 0-55 ms after the
      start was written and often before the retrace (GTA's `flip_timeouts` 89, 50, 39 of 295): the flip returned
      before the latch and the next frame was drawn into the buffer on screen. (A wait that truly ran its 50 ms had
      seen three vertical syncs: its start had latched.) The limit now needs both the clock and 2^18 reads of the
      status. On bench C: VFLIP's four phases with no time-out (blue 446 frames, green 442, red 598, cyan 40 at
      200 ms: VFLIP's phase 4, a 2D clear and 400 3D triangles at once after each flip and the swap's engine sync),
      GTA's replay `flip_timeouts=0` of 295 twice; the owner watching GTA: "No flashes this time, looks fixed".
      Then VFLIP watched (w-vflip7, b59293a, no retrace time-out in any phase): cyan steady, so the engine has
      finished before each flip (the engine-sync theory ruled out).
    - The flip path is MGA_COLD (after all code under DJGPP) with cursor.c's and the device's .text kept by padding,
      so DOS-GL's other code keeps its addresses; Glide's `MGL-WINCLOSE` says `flip_timeouts`.
  - **Not run: the games' timings** (dropped from VR3 by the owner, 2026-12-15: "not sure there is any point
    running Fifth Wheel on the ViRGE DX ... We just need to make sure our drivers are correct and then move on"; V4 on
    the 486 is about correctness). Both had met the 486's memory under GLOS (32 MB): GLQuake's 486 build
    (MAX_LIGHTMAPS 64, MAX_MOD_KNOWN 512) faulted at start-up; Fifth Wheel's FW1 at LOW, once SDL patch 0021
    (cherry-picked onto virge4 from sdl-cpuid: bench C's 486 has no CPUID, every SDL3 program's SIGILL at video init)
    got it past SDL, ran out of memory (`GLOS-WARN dpmi-no-memory ... free_kb=256 held_kb=26020`, then a page
    fault; in Loop A's plain DOS at 32 MB it ran with 5.5 MB free). DOS-GL's clock there: `DGL-CLOCK uclock (no
    TSC)`.
- **Open after V4:**
  - **A fine clock for the Open Watcom port (its own branch, after V4; the coordinator, 2026-12-15).**
    `hal/port/ow_dos4g.c`'s `sys_time_us` is the BIOS tick (54.9 ms steps), so every deadline wait in Glide's OVL is
    off by up to a tick on every card: the FIFO waits (200 ms), the engine syncs (500 ms), the Permedia 2's clock
    measurement (already made to work on tick edges), the Matrox's waits. GTA's flashes on the ViRGE were one
    (above); V4 fixed only the retrace wait's limit, by a floor of reads. The port wants the TSC where there is one
    (RDTSC, calibrated against the tick once, as DJGPP's port does), the PIT where there isn't (the 486s), or the tick
    with a floor of reads as here.
  - **The Trio3D (VR4):** the fleet session's, on bench A, later: its flips take the same path (MMIO 83DAh, the
    limit's floor), so its rare flicker low on the screen is to be watched again there.
  - **t70's one freeze on bench C** (above): not explained.
  - **A third buffer** on cards over 4 MB, so a swap without vsync needn't wait for the start's latch.
  - **`DGL_VIRGE_LOD`:** the chip's own levels stay the default (t14 passes on them; t36 skips: no lod bias);
    `host` is there for programs that need GL's level choice exactly.
  - **GLOS's screensavers on the ViRGE** (the plan's exit): not checked in V4.

## The owner's answers (2026-11-12)

1. **Colour depth is the user's choice, not the card's:** GLOS gets a Display control panel and a `GLOS.CFG`
   setting for the desktop's resolution and depth (15, 16, 24 and 32 bits, perhaps 8 and 4), which is GLOS's to
   build. On the ViRGE/DX this means:
   - **15 bits:** 3D draws straight into the desktop and its windows (the chip's own 16-bit 3D format);
   - **16 or 32 bits:** DOS-GL draws into a 15-bit buffer in the card's memory and presenting converts it (a CPU
     copy per frame, which the 486 feels), or the program runs full-screen in a 15-bit mode of its own;
   - **24 bits:** the chip's 3D packs 3 bytes a pixel; whether its display has packed 24-bit modes beyond the
     BIOS's 32-bit list is checked on bench C in V1;
   - **8 or 4 bits:** no 3D on the chip; DOS-GL uses the software renderer (B2 draws 8 bits with a fixed palette).
2. **Until B2:** draws the chip cannot do are approximated (the nearest state it has) and logged once each,
   listed; once B2 exists they go to the software renderer.
3. **Order:** V1 and V2 now (nothing B1 moves is touched); V3 onwards after B1.

## The S3 Trio3D (ibm300pl's onboard chip, 2026-12-03)

- **The chip:** 5333:8904 rev 01 on the AGP bus (01:01.0), IBM's subsystem 00db1014, 4 MB (CR36 = 5F, X.Org's
  table: 4 MB; VBE the same), VBE 2.0 "S3 Incorporated Trio3D." with 48 modes. X.Org's s3virge driver (MIT) runs it
  on the ViRGE's code: the same linear window, new MMIO at +16 MB (CR53 bit 3), the same 2D engine and cursor.
- **The one Trio3D-only step:** X.Org's S3VEnableMmio also sets **CR40 bit 0** on the Trio3D, and S3VDisableMmio
  puts it back. Without it VTWOD froze the PC at its first engine access (no ping: the owner power cycled it); the
  layer now sets it with new MMIO open and restores it at unmap. X.Org's other Trio3D branches concern its own mode
  set-up (CR31 0x0c, SR0A/SR0F, 16-bit pixel clocks above 115 MHz), which the layer leaves to the BIOS's VBE modes.
- **On the card:** VPROBE; VTWOD byte-exact at 8 and 16 bits; VTRI's 13 scenes within their tolerances (the same
  engine as the ViRGE/DX's); RGDEV.
- **Glide:** the ViRGE back end as it is, except one case. The Trio3D's DECAL mixes the vertex's colour in while
  blending by the vertex's alpha: t13's alpha-source cells 0, 1, 6, 7 washed toward white (31-46% of each off; a
  black vertex made it worse). DECAL with the vertex's alpha now draws as MODULATE by a white vertex, the texel on
  either chip: those cells exact. **Glide conformance 26 of 27** (t22 needs a capture device, as everywhere); the
  GTA replay at most 0.02% of pixels out, Screamer Rally at most 1.1% (tolerance 5%). Loop A's emulated ViRGE with
  the change: 54 of 54 (bf6 and 486dx4).
- **Speed** (the owner: "the replays seemed slow"): GTA's 295 frames in a 23.1-23.5 s session, about 13 fps with
  start-up. A profile (the profiling runtime, its FIFO wait now timed as `fifo`): 48.9% waiting for room in the 3D
  engine's FIFO (the chip's own pace: ~140 large textured triangles a frame), 22.4% the frame buffer's write-back
  (GTA's LFB writes through the 15-bit shadow onto an uncached frame buffer), 10.7% clipping and vertices, 10.1%
  the back end's set-up and the player, 5.8% the retrace. Write-combining would cut the write-back, but GLOS's `MTRR
  LFB ON` finds no frame buffer for this card yet (GLOS told; its auto list leaves S3 out, and any range must stop
  before the MMIO at +16 MB).
- **DOS-GL:** V4's back end takes the Trio3D as it takes the ViRGE/DX (the same engine; on the card in V4's VR4).
  Before V4 DOS-GL drew with its software renderer through VBE here, as on the ViRGE/DX.
- **Flips** (the owner watching GTA's replay, 2026-12-03 evening): the Trio3D takes the display start at the
  vertical blank. The retrace waited for first and the start written after it showed every frame a refresh late
  (black flicker every frame); the start first, then the retrace (Glide's order), is right. `virge_flip` (cursor.c)
  now does both for Glide's swap and the device's (the device waited first: it would have flickered so). It also
  kept the write out of the blank's lines before the retrace, by waiting for the retrace first there (a start written
  in those lines was thought taken a frame later); that guard is gone since bench C (2026-12-15, below): it wrote the
  start right at the retrace's start. **Open:** a flicker low on the screen 4-5 times in a 25-second GTA replay, seen
  before and after that guard; the swap waits for the engine idle with its FIFO empty first (X.Org's way). Not
  explained yet; the Trio3D's run (VR4) watches GTA again without the guard.
- **Write-combining** (GLOS main a9596acf: `glos mtrr lfb on`, 16 MB at f4000000, registers outside): GTA's replay
  23.09-23.11 s off (23.56 the first, warming up), 23.07-23.10 on: no gain, though the profile above gives the
  write-back 22%. Either the runtime's mapping of the frame buffer doesn't get it (GLOS's DPMI mapping attributes)
  or the write-back isn't bound by the writes; GLOS told. **VWC** (`tests/virge/vwc.c`, DWC's for the ViRGE: megabytes
  2-3) settles it: off 48 MB/s for dwords, 24 for 16-bit stores, a 640x480x16 frame in 13.0 ms, reads 6 MB/s; on 174,
  171, 3.4 ms, reads 8; the read-back after a port read and the 2D engine's copy of CPU-written blocks exact both ways.
  So the stores combine safely, and GTA's write-back is bound by something else (reads stay at 6-8 MB/s).
