# DOS-GL on DirectX 9-class cards (D0-D10)

The owner's direction (2026-12-01): "All of it, one plan", ordered to serve Echoes first. The plan (approved
2026-12-02) covers the X1650 Pro (RV530, R500 family; athlon64) and the 7600 GT (G73, NV40 family; p4cuda):

1. multisampling with alpha-to-coverage, anisotropic and trilinear filtering;
2. hardware transform and lighting through vertex programs, then GL_ARB_vertex_program on the card (with a truthful
   native signal);
3. GL_ARB_fragment_program and more texture units;
4. point sprites;
5. render-to-texture;
6. occlusion queries, NPOT and two-sided stencil.

Every feature keeps its standard extension name, honest `glGet` limits and `GL_RENDERER` naming the chip;
`GL_VERSION` stays 1.1. Everything up to D5 is gated on `RADEON_R500` and on arch 40; D6 (revised by the owner,
2026-12-07) takes the card's own transform to every card with T&L.

| Step | What | State |
|---|---|---|
| D0 | The X1650 Pro's bring-up merged; Mesa's r300 sources archived; baselines on both cards | done |
| D1 | Anisotropic (+ the R500's HQ bits) and trilinear filtering | done, merged d9899b4 |
| D2 | The program IR, the fixed-function vertex program, the NV40 and R500 vertex program compilers (host only) | done, merged aaf492d |
| D3 | Multisampling and alpha-to-coverage | the X1650 Pro's merged d9ef7c4; the 7600 GT's merged d7abef9 |
| D4-D5 | The 7600 GT's hardware T&L: inline vertices through the generated program, then VBOs and index buffers in VRAM | D4 48d37aa, D5 1be03d4/980bf00; on by default (the owner, 12-04; `DGL_TNL=0` off) |
| D6 | Revised 2026-12-07: the card's own transform on by default on every T&L card, with and without write-combining, by one way of feeding vertices | FX 5200, 7600 GT, X1650 Pro and X700 merged 2026-12-07, and write-combining by default (a known-bad list); the RV280 without write-combining, the RV350 and the T42's M7 to come |
| D7 | GL_ARB_vertex_program | one body of work with D8 and D9 (the owner, 2026-12-08), branch d789: below |
| D8 | GL_ARB_fragment_program, 8 coordinate sets and 16 image units | with D7 |
| D9 | Point sprites, two-sided stencil, occlusion queries | with D7 |
| D10 | Framebuffer objects, depth textures, shadow comparison, NPOT / rectangle textures | Brought ahead of D7-D9 (the owner, 2026-12-07: both games' Ultra presets wait on it alone); the shadow-map part first: the soft renderer (D10-1) and the 7600 GT (D10-2) done, the X700/X1650 next |
| D10b | The known gaps (the owner, 2026-12-09): immediate-mode q, NV units 8-15, ARL on the NV cards, the RV530's queries, cube maps on the cards; NPOT and rectangles, packed depth-stencil, levels and faces as targets, blits, multisampled renderbuffers, the FX 5200's framebuffer objects | branch d10b, one merge at the end: below |

## D0: the baselines (athlon64 and p4cuda, 2026-12-03)

- **Echoes' ECHB** (c5a0099, dgk 8474d1a, RetroGPU e90cdf8; fps low / medium / high; the CPU transforms, tnl/s 0):

  | | X1650 Pro (Athlon 64 X2) | 7600 GT (Pentium 4) |
  |---|---|---|
  | space | 838 / 786 / 499 | 528 / 473 / 286 |
  | fly | 300 / 243 / 194 | 218 / 168 / 124 |
  | walk | 271 / 199 / 150 | 183 / 132 / 100 |
  | walk, `EV_ENGINE=1` | within 2% | 187 / 138 / 104 |

  The EV-ENGINE lines, triangles and draws are the same cell for cell on both cards and the 7500 (walk high 3,477
  triangles in 134 draws; 3,951 in 167 with the engine path, by design). Logs:
  `~/bench-archive/{athlon64/echb-x1650,p4cuda/echb-7600}-20261203`.
- **Where the time goes:** the `PROF=1` library (d9899b4) with `DGL_STATS=2`, summed by `tools/perf/profsum.py`;
  shares of the whole frame, the game's own work in "app" (logs: `~/bench-archive/*/prof-d0-20261203`):

  | Run | Card | fps | app | xform | proj | setup | valid | swap | library | triangles / draws a frame |
  |---|---|---|---|---|---|---|---|---|---|---|
  | ECHB walk high | X1650 | 136 | 69.7% | 9.4% | 8.6% | 2.6% | 4.5% | 3.9% | 29.0% | 2,144 / 121 |
  | | 7600 GT | 90 | 56.6% | 12.2% | 11.2% | 11.2% | 2.6% | 4.8% | 42.1% | 2,141 / 119 |
  | ECHB fly high | X1650 | 178 | 68.9% | 9.5% | 10.5% | 4.7% | 1.4% | 4.1% | 30.0% | 2,298 / 34 |
  | | 7600 GT | 113 | 51.8% | 9.2% | 13.8% | 18.2% | 0.6% | 5.2% | 47.1% | 2,294 / 35 |
  | ECHB space high | X1650 | 455 | 47.9% | 25.6% | 11.5% | 4.0% | 3.2% | 5.4% | 49.8% | 761 / 29 |
  | | 7600 GT | 261 | 36.0% | 20.0% | 13.5% | 18.3% | 1.4% | 8.8% | 62.1% | 804 / 28 |
  | FW1H | X1650 | 340 | 18.7% | 34.7% | 22.8% | 13.1% | 1.9% | 4.9% | 77.4% | 1,428 / 30 |
  | | 7600 GT | 201 | 12.5% | 31.4% | 23.4% | 21.2% | 0.7% | 6.9% | 83.7% | 1,415 / 30 |
  | FW1H, `FW_ENGINE=1` | X1650 | 214 | 9.2% | 38.8% | 25.9% | 19.1% | 1.0% | 4.3% | 89.0% | 2,822 / 43 |
  | | 7600 GT | 110 | 4.8% | 30.4% | 23.1% | 32.2% | 0.4% | 6.2% | 92.3% | 2,738 / 42 |

  - **What the engines can take away:** the transform and projection (with clipping: the guard band leaves the clip
    stage at 0) and the CPU's part of the set-up. That is a fifth to two fifths of Echoes' frame (walk high 21% on
    the X1650, 35% on the 7600 GT) and two thirds to nine tenths of Fifth Wheel's HIGH. Echoes' own work ("app") is
    the larger part of its frame on both cards.
  - **Vertices transformed a triangle drawn:** 2.1 in Echoes' walk, but 4.5-6 in Fifth Wheel and in space (culled
    triangles' vertices are transformed too).
  - **Per draw:** validation stays at 0.4-5.5% with 120-170 draws a frame; at D4 the generated program's constants
    must stay within that.
  - FW1 alone isn't the same content on both cards: Fifth Wheel's default detail follows `GL_RENDERER` (HIGH on a
    Radeon, LOW on the 7600 GT: 1,404 against 335 triangles a frame); FW1H is the same on both.

## D1: anisotropic and trilinear filtering, the LOD bias (athlon64 and p4cuda, 2026-12-03)

- **Offered:** `GL_EXT_texture_filter_anisotropic` to 16 and `GL_EXT_texture_lod_bias` to +-15, on the R500 and arch
  40 only. The HAL's unit calls gain `_q` forms (`r300_unit_tex_q`, `tnt2_rankine_unit_q`) taking both.
- **The X1650 Pro:** above 1:1 the linear filters become anisotropic, TX_FILTER0's MAX_ANISO the ratio;
  `DGL_ANISO_HQ=1` adds the R500's own ratio and HIGH_QUALITY in TX_FILTER1 (Mesa keeps it for a debug flag). The
  bias in TX_FILTER1, 32nds of a level, rounded. Trilinear was already exact.
- **The 7600 GT:** TEX_ENABLE's ratio; the bias in TEX_FILTER's 256ths. **Trilinear made exact:**
  TEX_FILTER_OPTIMIZATION 0x2dc0, Mesa's 0x2dc4 ("the binary driver's defaults") with its trilinear optimisation
  off. With it on, t37's isotropic floor greyed a band early (1% of the frame, up to 49 levels from Mesa's).
  `DGL_NV_FILTOPT` sets the word for experiments.
- **Checks:** conformance 46/46 at 16 and 32 bits on both cards with t36 and t37 drawn (skipped before), both Mesa's
  to the pixel at both depths; the far rows' stripe contrast at 16:1 84.7 (X1650; 88.9 with `DGL_ANISO_HQ=1`) and
  84.5 (7600 GT) against 0.0 isotropic. (The first "32-bit" runs, `run.py --bpp 32`, were 16-bit on these cards:
  `--bpp` sets the depth for the software renderer's classes only, and t33 and t45 skipped. The 32-bit figures are
  the runs again with `--pre "SET CT_BPP=32"`, 2026-12-03 evening, t33 and t45 drawn.)
- **Fifth Wheel's 4:1 ground** (it asks for 4:1 where offered), alternating A/B: free on the 7600 GT (FW1 753 → 758,
  FW1H 231 → 236 fps); 7-11% on the X1650 (FW1 434 → 405, FW1H 422 → 377).

## The fixed function's program caches (2026-12-19, branch `ffvcache`)

**What was seen** (12-19, FW3H at HIGH, `high.shadows = 2`, `DGL_STATS=1`): with Fifth Wheel's shadow maps the
generator's programs (DGL-TNLSTAT's `ffv_built`) rose from 557 a run to 20,966 on the 7600 GT and 22,076 on the X1650
Pro, the cards' compiles (`vs_made`) from 696 and 710 to 25,555 and 26,257: over 4,774 frames, about 4.5 programs made
and 5.4 compiled a frame (~/bench-archive/fw-shadows-20261219).

**The cause: both caches.** `ffv_built` counts progff.c's programs made (each a new serial), `vs_made` the back ends'
compiles (nv30's and r300's `tnl_draw` and `tnl_prog_draw`, keyed by that serial and the draw's sets: nunits,
unit_src, fogging):

- **progff.c's 4 entries:** Fifth Wheel's frame with maps goes through 7 keys in turn, in runs: the world (unit 0's
  texture matrix, unit 1's S and T object-linear), the depth pass's casters plain and glossy (sphere map), the
  receivers (eye-linear S, T, R, Q through the texture matrix, fog off), the vehicles lit plain and glossy, then the
  plain rest textured and not (one key, two sets). With 4 least-recently-used entries the one evicted is always the
  one wanted next: every change of key made a program. ULTRA adds the mirror's view (fogged): 9 keys.
- **The back ends' 8 entries:** the same frame draws 9 (key, sets) pairs at HIGH, 10 at ULTRA; with 8 taken in turn
  they thrashed as well, even with the generator fixed (524 compiles in FW3H's 138 fogged frames; 6,098 at ULTRA).

**How it was found:** Fifth Wheel's headless build (OSMesa) drew FW3H with a shim (LD_PRELOAD) logging, at each
triangle draw, the state `dgl_ffv_key_make` reads and the back ends' sets, with `GL_DGL_hw_tnl` added to the
extensions so the game took its transform-engine paths (frames 4,776, 6,308 triangles and 58 draws a frame: the
7600 GT's own figures). Replayed through caches of 4 and 8 the log gives 22,418 programs and 26,243 compiles (the
cards 20,966-22,412 and 25,555-27,311); without the maps 557 and 696, the 7600 GT's exactly. Through 16 and 16: 11
programs and 13 compiles a run, each state's first time; at ULTRA 9 and 10.

**The fix:**

- progff.c: 16 entries, least recently used made again; each entry (37 KB) allocated at its first use. The run's own
  program is compared first (one key, as each draw compared at least one before), word by word, unrolled: DJGPP's
  memcmp went a byte at a time, 41 bytes a draw. A new run's program is found (`ffv_find`) or made (`ffv_make`) out
  of line. A key whose program doesn't fit is kept, not live, and not made again each draw (it was).
- The NV30 and R300 back ends: `TNL_VPC` = `DGL_TNL_PROGRAMS` (gl_prog.h) = 16. The program on is looked at first
  in the programs' path (`tnl_prog_draw`) and the R300's `tnl_draw`. Serial 0 marks an empty entry (both counters
  start at 1), so the entries lost `ok`; the NV30's `nconst` went (only its trace read it).

**The host check** (`test_ffvcache`): the frames above set through GL's entry points and drawn through
`dgl_ffv_current`, then through a model of the back ends' tables (16 entries in turn, slots from 16 to the family's
room, all freed when one doesn't fit) with each family's real compiler for the program lengths. Programs made and
compiled a frame once each state has been seen:

| Frame | made, before | made, after | NV40 compiles, before / after | R500 | NV30 | R300/R400 |
|---|---|---|---|---|---|---|
| HIGH | 6.0 | 0 | 7.30 / 0 | 7.14 / 0 | 8.02 / 0 | 7.02 / 0 |
| HIGH, fogged | 7.0 | 0 | 9.42 / 0 | 9.14 / 0 | 9.02 / 0 | 10.02 / 0 |
| ULTRA (with the mirror) | 9.0 | 0 | 10.64 / 0 | 10.28 / 0 | 13.04 / 13.00 | 11.32 / 10.60 |
| FW3H's mix of the three | 6.9 | 0 | 8.34 / 0 | 8.23 / 0 | 9.42 / 3.40 | 8.53 / 3.10 |

("before": main's progff.c with the test's model at 8 entries.)

**The cards' memory for programs:** a frame's programs together: the NV40 166 instructions at HIGH, 185 fogged, 275
at ULTRA, 321 for all three kinds' 13, of its 496 slots (512 less the pass-through's 16); the R500 146, 163, 239 and
281 of 1,008. The NV30 (FX 5200) and the R300 family (the X700, the Mobility 9600) have 240: HIGH (190 and 154) and
fogged HIGH (209, 171) fit and compile nothing; ULTRA's 10 (319, 255) don't, and the slots are wiped and refilled each
frame as before (13.0 and 10.6 compiles a frame, about main's). Fifth Wheel's default budget puts maps at ULTRA only.
Not fixed here: keeping each compiled program's words on the host, so that a refill after a wipe is an upload rather
than a compile, and freeing only the slots a new program needs (a ring) rather than all.

**Layout** (DJGPP, against main 4902808's objects, both built with the same build ID): progff.o's `.text` (0x6f30),
`.bss` (0x50) and cold code (`.rodata.dgl_cold`, 0x110) the same sizes. The cache's own code is paid for in the
generator: `LIT` out of line (a call per literal) took 0x120 bytes off `dgl_ffv_build` and 0x60 off `light_face`; so
every function before `light_face` and from `dgl_ptable_append` to `dgl_ffv_build` keeps its offset, `light_face`
moved 0x60 within the object and `dgl_ffv_current` 0xb0 (`ffv_make` and `ffv_find` before it); the statics became 16
entry pointers, the current one, the clock (`ffv_live`, `ffv_used` and `ffv_serial` gone: the serial is
`dgl_ffv_built`). nv30/backend.o and r300/backend.o: every section the same size and every symbol at its offset;
16 entries in the bytes 8 took (the NV30's 20 bytes an entry, 16-bit fields where the values allow; the R300's 64,
`imap` in bytes, inside a union the old table's 1,312 bytes), the code within `rb_tnl` (NV30) and `tnl_draw` (R300)
otherwise reordered by the compiler. Linked, the 99 programs gl/ builds (the examples and every conformance test):
every section the same size at the same address, `etext` unmoved, and the only symbols that moved are progff.o's
`light_face`, `dgl_ffv_current`, its table `attrs.0` and its two statics, and the R300's `rb_tnl.cold` within its
cold section (+10). Any program linking this library gets the same placement.

**On silicon (owed):** FW3H with maps against stencil shadows against main, on p4cuda and athlon64; GLQuake and FW1
no slower.

## D10b: the known gaps closed, and the rest of D10 (2026-12-09)

The owner, 2026-12-09: "All known gaps", cube maps on the DX9 cards added, one merge at the end.

**The front end** (`gl/src/gl`):
- **q of sets 0 and 1** (gap 4): `glTexCoord4f` and `glMultiTexCoord4f` keep the raw (s, t, r, q) beside the divided
  values the fixed function uses (`dgl_gl.cur_tq`, `tq_live`); immediate mode captures them while a program is on or a
  list compiles (`dgl_imm_keep`), lists keep per-vertex snapshots once programs are in use, and `inputs()` gives
  programs the q given. GL_CURRENT_TEXTURE_COORDS reads the raw values. The fixed function still divides per vertex
  (until texq, 2026-12-14: docs/backend-interface.md, at each pixel on every card but the X550's family).
- **Non-power-of-two and rectangle textures**: sizes past the power-of-two rule where the back end has `caps.npot`;
  a rectangle binding a unit (GL_TEXTURE_RECTANGLE_ARB: one level, the clamp wraps), the order cube, rectangle, 2D;
  programs' RECT lookups (one target a unit, the parser's rule).
- **Packed depth-stencil**: DEPTH24_STENCIL8 renderbuffers and textures (DEPTH_STENCIL / UNSIGNED_INT_24_8 uploads
  and reads), GL's copy 32-bit depths with an 8-bit plane beside them; a stencil attachment only as the depth's own
  image (else UNSUPPORTED); glReadPixels of STENCIL_INDEX and DEPTH_STENCIL.
- **Levels and cube faces as attachments**, read back per level and face (`tex_readback(t, face, level)`).
- **glGenerateMipmapEXT** by centre-bilinear filtering (OSMesa's exactly; odd sizes, GL_TEXTURE_MAX_LEVEL, cube
  faces): the CPU's on every card, after the card's level 0 is read back.
- **Blits and multisampled renderbuffers**: the read and draw bindings apart; glBlitFramebufferEXT resampled by the
  front end (the scissor, mirroring, GL_LINEAR colour only) and written by the back end's hook (into the window's or a
  framebuffer's memory); glRenderbufferStorageMultisampleEXT (at least the count asked), INCOMPLETE_MULTISAMPLE,
  GL_SAMPLES / GL_SAMPLE_BUFFERS from the bound framebuffer; a multisampled read framebuffer read only by a blit, at
  its own size.
- **The route** (`dgl_prog_route`): a back end that can't draw a fixed-function cube map or rectangle itself (the R300
  family) sends those triangles through progdraw.c and progfff.c.

| Card | NPOT | Rectangles | Cube maps | Packed DS, levels/faces as targets, blits | Multisampled renderbuffers | Other |
|---|---|---|---|---|---|---|
| Soft | yes | yes | yes | yes | no | the reference |
| 7600 GT, 6200 (NV40) | yes (pitch-linear) | RECT | yes | yes (swizzled targets, or linear at any size) | 2x, 4x (the window's layout) | 16 units (t57); ARL on the CPU |
| FX 5200 (NV30) | no | the _RECT codes | yes | yes, with D10's framebuffer objects and depth textures | no | 16 units; all proven on bench G, `DGL_NV30_D10B=0` turns D10/D10b off there |
| X1650 Pro (R500) | no | coordinates scaled in the program | yes (programs, the route) | yes | no (not yet) | occlusion queries by the RV530's Z pipes |
| X700, X550 (R420, R300) | no | as the R500 | as the R500 | as the R500 | no | by review |

**The NV cards** (`gl/src/backend/nv30`, `hal/src/nvidia`): textures in three layouts (`prepare()`): swizzled (powers of
two), pitch-linear (the NV40's NPOT, its LINEAR bit and TEX_SIZE1's pitch) and cube maps (Mesa's: the levels of a face,
then the next face a layer on); `tnt2_rankine_unit_any`, `tnt2_rankine_unit_z2` for depth at any size. Framebuffer
targets at any level and face whose offset is 64-byte aligned (`lvl_off`; drawn bits a level and face), linear
targets at any size (colour and depth one layout, Mesa's rule), Z24S8's low byte the packed stencil. The program path
packed sets 0 and 1 the fixed function's way (2 or 3 floats) and so lost q: now only while no q other than 1 was given.

**The R300 family** (`gl/src/backend/r300`, `hal/src/radeon`): rectangles with TXPITCH_EN and TX_FORMAT2's pitch;
cube maps with TX_FORMAT1's CUBIC_MAP, each level's six faces after one another (Mesa's
calculate_miptree_layout_r300); `r300fp.c` multiplies a RECT lookup's s, t by (1/w, 1/h) from a constant slot the back
end fills each draw (R300FP_KRECT). Framebuffer clears of surfaces whose pitch isn't a whole number of 64-byte units
(the 2D engine's: a small level's 32-byte rows) by the CPU. The RV530's occlusion queries (Mesa's
rv530_emit_query_end_single_z/_double_z): FG_ZBREG_DEST selects each Z pipe, its count written 4 bytes on, the Z pipes
counted from RV530_GB_PIPE_SELECT2; `DGL_R500_QUERY=0` turns them off.

**The gaps that stay** (2026-12-09):
- ARL on the NV cards: `DGL_NV_ARL=<mask>` tried every lead (no-temp 0x1F, SCA_RESULT, a NOP after the ARL, constants
  from slot 6, XFMODE) on the 7600 GT: every relative read came out 0. Programs with ARL run on the CPU (native counts
  0), as before.
- Mipmap generation and depth copies run on the CPU (correct; a card's quad copy would be faster).
- Multisampled renderbuffers on the R500 (its buffers are tiled: a resolve by AARESOLVE first).

**Found on the way:** the NV cards' unit count was set in `install()`, but the front end caches the caps it reads at
a context's first query, which can come earlier: GL_MAX_TEXTURE_IMAGE_UNITS_ARB said 8 whatever DGL_NV_UNITS said
(now set at the first need; 16 by default, `DGL_NV_UNITS=8` the old count). t70-t72 used surfaces not a power of two where that wasn't their subject (the R300 family
refused them); t68 and t69's panels sat within 0.01 of NEAREST_MIPMAP's rounding point (the R500 picked the other
level); the NV blit took format code 0 for "none", which is 565's.

**Also found on the X1650 Pro:** a program's draw from arrays (`fd_draw`) read sets 0 and 1 as the fixed function's 2
or 3 components, so a size-4 array's q was lost (t64); and the PVS's constant index is unsigned, so `pal[A0.x - 3]`
with the table at 0 read garbage (t73): a program's constants now start above its most negative relative offset
(`tnl_vpc.kbase`; Mesa moves the offset into the ARL instead).

**Results** (2026-12-09): the 7600 GT t01-t74 at 16 and 32 bits all PASS; the X1650 Pro t01-t74 at 16 and 32 bits all
PASS (t74 skips there; t42 and t67 cube maps, t60's queries 5,000 and 10,000 samples exact). Speed against the base on
the 7600 GT (clean builds, alternating, vsync off; the FX 5200 74/74 at 16 and 32 bits on bench G, then t55-t58,
t61-t63, t42 and t51 again with 16 units really given): GLQuake 361.5/369.4 → 371.3/371.5 fps, Duke Polymost demo 1
472.7/473.0 → 471.2/470.2, Fifth Wheel FW1 361.5/361.5 → 360.0/360.1 (-0.4%), FW1H 672.4/672.4 → 674.8/674.7.

## D7-D9: ARB programs, more units, sprites, two-sided stencil, occlusion queries (2026-12-08)

The owner, 2026-12-08: D7, D8 and D9 as one body of work, one merge at the end; GL_ARB_vertex_program only where the
card runs it. Every feature is offered by its extension name where the back end draws it; GL_VERSION stays 1.1.

**The front end** (`gl/src/gl`): `progparse.c` turns ARB_vertex_program 1.0 and ARB_fragment_program 1.0 text into
pir (`hal/src/pir`), with the options lowered (position-invariant, the three fog options, precision hints ignored);
`progarb.c` keeps program objects, env and local parameters, the GL_PROGRAM_* queries (native counts from the back
end's `prog_native`), generic attributes (attribute 0 aliasing the position, Mesa's rule) and GL_MATRIXi_ARB; a
program's serial is unique across objects (the cards key their compiled copies by it). `progdraw.c` draws a program's
primitives as wide vertices (`dgl_pvtx`: two colours each face, fog, point size, eight sets) when the card's transform
doesn't take them: the vertex program run by `pir_run` (the fixed function's under a fragment program alone),
clipped, then the back end's `ptriangle`/`pline`/`ppoint`. `progfff.c` makes the fixed function's fragments as a
program (GL 1.3's table, combine, dot3, fog), for programs' draws and for `DGL_NV_FFF=1`/`DGL_R300_FFF=1`/`DGL_FFF=1`.
Unit state is arrays (16 image units, 8 coordinate sets); the fixed function's hot path keeps its two units
(`dgl_cvtx`), its state at the end of `dgl_gl`, the new code cold and in sections of its own (the 7600 GT's GLQuake
moved 2% with the layout before that). D9's state: point parameters and sprites, EXT_stencil_two_side's and
ATI_separate_stencil's back faces, the wrap operations, query objects (`query.c`, the back end's begin/end/poll).

**The software renderer** is the reference: programs per pixel in 2x2 quads (derivatives for dependent reads), KIL,
depth output, 16 units, both stencil faces, a passed-sample counter. Conformance t55-t62 against OSMesa.

| Card | Vertex programs | Fragment programs | Sets / units | Stencil | Queries |
|---|---|---|---|---|---|
| Soft | `pir_run` | `pir_run_quad` | 8 / 16 | both faces own (EXT and ATI) | yes |
| 7600 GT, 6200 (NV40) | the card's (`nv40vp.c`), inline or kept buffers | `nvfp.c`, in a 256 KB ring | 8 / 16 (D10b: proven on the 7600 GT) | EXT_stencil_two_side, wrap | QUERY_GET reports |
| FX 5200 (NV30) | the card's (`nv30_vp_compile`) | `nvfp.c`'s NV30 words | 8 / 8 | as the NV40 | as the NV40 |
| X700, X550 (R420, R300) | the card's (`r500vs.c`'s R300 family), inline or kept buffers | `r300fp.c` | 8 (the rasteriser's eight, colours included) / 16 | ATI_separate_stencil (shared reference and masks), wrap | ZB_ZPASS a pipe each |
| X1650 Pro (R500) | the card's | `r300fp.c`'s words translated | 8 / 16 | as the R420 | the RV530's Z pipes (D10b) |

The NV cards' vertex programs with ARL (relative constants) run on the CPU for now (every read through A0 came out 0
on both chips with Mesa's encoding; D10b tried the other leads: the same). The gap in immediate mode's q for sets 0
and 1 is closed by D10b.

A program past a card's limits still loads: GL_PROGRAM_UNDER_NATIVE_LIMITS_ARB says 0; a vertex program then runs on
the CPU (progdraw.c), a fragment program's draws are skipped with a DGL-WARN line, once.

**The R300 family's fragment programs** (`hal/src/radeon/r300fp.c`, after Mesa's r300 compiler, MIT): the inputs the
program reads in temps of their own (the rasteriser routes each), the IR's temps after them, scratch temps per
instruction; RGB and alpha halves on three shared address ports; RGB swizzles the chip lacks made by masked moves;
EX2, LG2, RCP, RSQ in the alpha half; SIN and COS by Mesa's parabola (within 0.0011); TEX, TXB, TXP and KIL in up to
four nodes; a pairing pass putting an RGB-only and an alpha-only instruction together where nothing between conflicts
(the programs past the R300's 64 ALU instructions halved). Its host test runs an interpreter of the encoding that
refuses what the chip refuses, against `pir_run` (4,000 random programs, t56's through DOS-GL's own parser). Found on
the X700, 2026-12-08:
- REPL_ALPHA copies only a transcendental's alpha result (EX2, LG2, RCP, RSQ: Mesa's only use); after a MAD it read 0
  (t56's SCS);
- a program's depth needs FG_DEPTH_SRC 1 as well as US_W_FMT W24 (Mesa's r300_fs.c);
- occlusion counts written by the pipes (ZB_ZPASS_ADDR) need the DRM's fence tail after them: the Z cache flushed, the
  3D engine idle and clean, and HOST_PATH_CNTL's HDP_READ_BUFFER_INVALIDATE: a poll that read the words before the
  pipes wrote them kept getting the host path's stale line.

**Speed** (clean builds, alternating, vsync off), main 262b47d against d789: the 7600 GT GLQuake 371.0 → 366.9
(-1.1%, the remaining cost unproven: layout or a few checks), FW1 ±0, FW1H -0.35%, Duke -0.4..-0.9%; the X700 GLQuake
418.0/419.7 → 420.7/420.7, FW1 559.9 and FW1H 540.7 the same; the X1650 Pro GLQuake 370.3/371.7 → 371.9/371.8,
FW1 152.6 → 152.9, FW1H 360.5 → 360.4. Echoes' plants (300 instanced meshes, a vertex program
with four local parameters a draw): the 7600 GT 477 fps by its transform against 37.3 by the CPU's batch; the X700
104.3 against 69.5 (its engine settles after every draw, D6's rule: about 30 µs a draw).

**Switches:** `DGL_TNL=0` (programs' vertices by the CPU too), `DGL_NV_FFF=1` and `DGL_R300_FFF=1` (the fixed
function's triangles through progfff.c and the card's fragment compiler, as a check), `DGL_R500_PROGS=0` (no programs
on the R500),
`DGL_R300_PTRACE=1` (the first program draws' inputs and constants).

## D10: framebuffer objects, depth textures and shadow comparison: the shadow-map part (2026-12-07)

The owner, 2026-12-07: D10 before D7-D9, its shadow-map part first: Fifth Wheel's ULTRA (shadow maps for the rigs, the
mirror through a framebuffer object) and Echoes' Ultra (real shadow maps) wait on nothing else.

**What a program gets** (only where the back end draws it, each by its extension name in GL_EXTENSIONS):

| Extension | What | Where (so far) |
|---|---|---|
| GL_EXT_framebuffer_object | One colour attachment (a 2D texture's level 0, or an RGB/RGBA renderbuffer) and a depth attachment (a depth texture's level 0, or a DEPTH_COMPONENT renderbuffer); glDrawBuffer/glReadBuffer GL_NONE or GL_COLOR_ATTACHMENT0_EXT; glGenerateMipmapEXT. A stencil attachment, another level or a cube face: GL_FRAMEBUFFER_UNSUPPORTED_EXT (truthful; later). GL_MAX_COLOR_ATTACHMENTS_EXT 1 | soft, 7600 GT (power-of-two sizes, colour and depth of one class), X700 |
| GL_ARB_depth_texture (and GL_SGIX_depth_texture's names) | DEPTH_COMPONENT, 16, 24, 32 textures (2D), uploaded as any of GL's integer types or floats; GL_DEPTH_TEXTURE_MODE_ARB; glCopyTexImage2D/glCopyTexSubImage2D from the depth buffer; glGetTexImage and glReadPixels of GL_DEPTH_COMPONENT | soft, 7600 GT, X700 (Z24 compared on its top 16 bits) |
| GL_ARB_shadow, GL_EXT_shadow_funcs | GL_TEXTURE_COMPARE_MODE_ARB, all eight functions | soft, 7600 GT (TEX_WRAP's RCOMP), X700 (the fragment program's compare) |
| GL_ARB_fragment_program_shadow | SHADOW1D, SHADOW2D, SHADOWRECT lookups in fragment programs, the texture's compare | soft, the NV cards (their texture units compare), the R300 family (2026-12-11: r300fp.c compares in the program, docs/radeon.md; t81) |
| GL_ARB_texture_border_clamp | GL_CLAMP_TO_BORDER_ARB with the border colour (a depth texture's: its red as the depth) | soft, 7600 GT, X700 |
| (GL 1.1) | Projective coordinates divided at each pixel: texgen on Q, or a texture matrix whose last row isn't (0, 0, 0, 1). Before, every renderer divided at the vertices (wrong inside a triangle); those without `dgl_caps.proj_tex` still do | soft, 7600 GT, X700 (TXP) |

**The front end** (`gl/src/gl/fbo.c`, `gl_fbo.h`):
- An attachment's image is GL's copy of its texels: a texture level's `rgba`, or a renderbuffer's own memory; RGBA8, or
  32-bit depths (`DGL_IF_DEPTH`, 0..2^32-1 for 0..1, as precise as the internal format: a DEPTH_COMPONENT24 upload is
  rounded to 24 bits, as OSMesa keeps it). Rows in GL's order.
- Objects are looked up by name at each use, so a texture made again or deleted under an attachment is seen at once.
- While a framebuffer is bound `dgl_ctx.width/height` are its size (`win_w/win_h` keep the window's), so the back ends'
  window arithmetic works on it unchanged. A swap with one bound shows the window (`dgl_fbo_leave/return`).
- Draws, clears and reads into an incomplete one: GL_INVALID_FRAMEBUFFER_OPERATION_EXT, nothing drawn (`dgl_draw_gate`).
- q: `dgl_gl.tex_proj` (set at each draw where the back end has `proj_tex`) marks the units whose q can differ from 1;
  their s, t and r go undivided with q in `dgl_cvtx.q`/`q1`. Other draws and other back ends are as before (the
  Matrox register streams unchanged). glTexCoord4's q and size-4 arrays are still divided as given (texq, 2026-12-14:
  divided at each pixel since, docs/backend-interface.md).
- Back-end hooks (`backend.h`): `fbo` (the target changed), `fbo_check` (draws this one?), `fbo_readback` and
  `tex_readback` (a card's surface into GL's copy before a read), `fbo_free`, `read_depth` (the window's depths).

**The soft renderer**: draws into the attachments themselves: an RGBA8888 colour format (bytes R, G, B, A, alpha kept)
and its 32-bit depth, with negative pitches so its rows (down) land in GL's order (up). No colour attachment (or
GL_NONE): one scratch row and the colour mask off. Depth texels are compared per texel before LINEAR weights them (a
2x2 percentage-closer filter, as llvmpipe), r over q clamped to 0..1; DEPTH_TEXTURE_MODE luminance (d, d, d, 1),
intensity (d, d, d, d), alpha (1, 1, 1, d) (an alpha texture's white). These stages, projective ones and border clamp
take the reference spans. Polygon offset's unit in a framebuffer is its depth format's (2^-24 for DEPTH_COMPONENT24).

**Tests** (OSMesa the reference):
- t51: a texture and a DEPTH_COMPONENT24 renderbuffer drawn into (depth test, culling, the scissor and a viewport in an
  asymmetric scene), shown nearest, magnified and mipmapped (glGenerateMipmapEXT); read back both ways; completeness
  and errors.
- t52: depth uploads, the three modes, the eight compare functions, GL_BLEND with the compare, border clamp (depth and
  colour), LINEAR on the compare (t52_1), a depth ramp copied from the window (t52_2); depths read back.
- t53: projective coordinates per pixel (object-linear texgen on S, T, R, Q through a projector's matrices; a keystone
  through a projective texture matrix). `only` the renderers with `proj_tex`.
- t54: a shadow map as Fifth Wheel draws one: a depth-only framebuffer, polygon offset, eye-linear S/T/R/Q, LEQUAL as
  luminance through GL_BLEND, a GL_EQUAL second pass multiplied onto the frame; then the map itself (t54_1).

The soft renderer matched OSMesa on all four at once but for one mistake (a depth texture's alpha mode read black
where an alpha texture's colour is white), fixed.

**The 7600 GT (D10-2, docs/nv40.md's D10)**:
- Attachments are drawn in their textures' swizzled layout (renderbuffers get surfaces of their own), rows in GL's
  order: no flip in the viewport or the scissor, and the culling sign and the engine's front face turned.
- Depth textures are Z16 and Z24S8, sampled with TEX_WRAP's RCOMP (LINEAR filters the comparisons, as llvmpipe), or
  as A8L8 / A16L16 without the compare.
- The CPU path sends (s, t, r, q) with TXP. Levels the card drew into are read back (un-swizzled) before GL reads them.
- t51-t54 within 9 levels of Mesa, with the engine and with DGL_TNL=0.

**The X700 (D10-4, docs/radeon.md's D10)**:
- Linear targets where the texture's level lives; depth textures as X16 / Y16X16 (Y8X24 on the R500).
- No compare in the texture unit: the fragment program compares after the lookup (EQUAL and NOTEQUAL exact), so
  LINEAR compares the filtered depth (t52_1's r300 allowance).
- TXP for projective units, on the engine path too; border clamp is code 6.
- The X1650 Pro shares the code (Y8X24's 24 bits); its silicon check waits for the owner's swap.

## D6: the card's own transform on by default on every T&L card (2026-12-07, first part merged)

- **The owner's revision (2026-12-07):** asked why the FX 5200's engine lost to bench G's P4 1.8 ("Why would they
  bother making a graphics card with capabilities that can be outclassed by a mediocre CPU from 2 years prior?"),
  then: "There's no reason for opt-in other than that we aren't getting enough out of the GPUs and the issue is
  ours", and approved D6's new aim: the engine on by default on every card with T&L (the R100s, the RV280, the
  R300/R400/R500 family, the FX 5200, the 6200 and 7600 GT), beating or matching the CPU's path on each bench with
  and without write-combining.
- **Why the engines lost:** not their transform units (FW1's few hundred thousand triangles a second are nothing to
  any of them) but how DOS-GL fed them: vertices inline in the command stream (the FX 5200, the R300 family), the CPU
  converting every attribute to floats first, indices resent with every draw, or vertices written into video memory
  that is only fast with write-combining (the R100/R200's gate). The cards were built for static data kept on the
  card, indexed draws, and changing data fetched by their own DMA.
- **One way of feeding them** (each back end its own code, the same shape):
  - arrays copied in their own types (floats, shorts, bytes), the card converting as it fetches, not packed into
    floats a vertex by the CPU; an attribute without an array: its value for every vertex;
  - buffer objects' vertices kept in video memory, copied once while their generation holds;
  - the rest streamed: into video memory where the CPU writes it write-combining, else into system memory the card
    fetches itself (the Radeons' command-processor area, through their GART);
  - indices kept on the card where it helps (the 7600 GT: its ring is in video memory across a PCIe x1 link) or in
    the draw's packet (the Radeons: their ring is system memory).
- **The FX 5200 (bench G, P4 1.8):** the engine and the streaming area on by default (`DGL_TNL=0` and
  `DGL_TNL_STREAM=0` off): NV30 vertex programs (`nv30_vp_compile`, D6-0), ENGINE 0x13, no 0x1ff0 (Mesa's). Inline it
  lost (FW1 107.6 fps against the CPU's 122.8); streamed it wins with and without write-combining. Index buffers are
  the NV40 class's only (Mesa uses none on the NV30's), so its indices stay in the ring.
- **Both NVIDIA cards:** `nat_plan`/`nat_copy` (VTXFMT types V32_FLOAT, V16_SNORM, U8_UNORM, V16_SSCALED; values for
  every vertex by VTX_ATTR_4F; `DGL_TNL_NATIVE=0` packs floats as before); the buffer cache keeps native copies and
  finds them by a hash of the arrays' addresses and generations (a byte FNV over its 276-byte key cost about 4,000 of
  the P4's cycles a draw).
- **The 7600 GT (p4cuda, PCIe x1 since 12-02: about 184 MB/s written):** glDrawElements' indices kept in video
  memory (IDXBUF + VB_INDEX_BATCH; VB_ELEMENT_BASE = -vmin for streamed vertices), a program's own index memory
  checked against a copy before each use, an element buffer's by its generation (`DGL_TNL_IDXBUF=0` off; the front
  end records the call's own index pointer, `dgl_cur_elems`). Its ring went from 9.9M words a second to 3.2M in FW1
  with Fifth Wheel's buffers.
- **The R300/R400/R500 family** (`gl/src/backend/r300`, `hal/src/radeon/r300tri.c`): the generated program in the
  family's PVS words (`r500vs.c`'s R300 and R500 families, D6-0), from slot 16 (the CPU path's pass-through at 0);
  its vertices from memory the same way (PROG_STREAM_CNTL's FLOAT_n, SHORT_2/4 and BYTE types, the swizzles filling
  what an array lacks; 3D_LOAD_VBPNTR; the card's own primitives; indices in the 3D_DRAW_INDX_2 packet, the ring being
  system memory; buffer objects kept in video memory; the rest streamed into video memory, or into the command
  processor's system-memory area through the PCIe GART). Inline four-float streams remain for what that doesn't take
  (`DGL_TNL_FEED=0`: always inline). Found on the way: culling was turned the wrong way (t05), and the multisample
  resolve's destination was validated over when engine mode was left at its quad (t47/t48). The flush and idle wait
  after each draw stay: without them the X1650's engine hung at t22 (cleared by a warm restart). On by default on
  the R500 (`DGL_TNL=0` off); the R300 and R400 families with `DGL_TNL=1` until the X700 and the nc6000's RV350
  are measured.
- **The X1650 Pro's white frames** (fixed on main 341640a first): DOS-GL never wrote US_OUT_FMT_0, and a cold boot
  leaves 0 there (every channel selecting alpha): everything drew white until a probe that sets it had run.
- **The R100/R200 gate:** without write-combining their vertices go to the command processor's area in system
  memory (`rg/radeon.c` asks for 256 KB when the frame buffer isn't known to be write-combining; the 7500 drew from
  it on 2026-11-26), and the engine is on wherever it has write-combining or that area. Not the RV280 by default:
  forced on the P3 (vertices and its index ring in system memory, both new to the R200) its first Fifth Wheel
  frames hung the engine past a full reset, a power cycle to clear. It keeps the gate until a probe proves the area.
  Uncached video memory there is what the gate avoids: FW1 9.4 fps by the engine against 55.2 by the CPU.
- **Results** (Fifth Wheel's FW1/FW1H, the same content unless said; conformance 50/50 at 16 and 32 bits on each):

| Card, bench | Scene | CPU transform | Engine before D6 | Engine, D6 |
|---|---|---|---|---|
| FX 5200, bench G | FW1 | 122.8 fps | 107.6 (opt-in, inline) | 131.6 (no WC: 131.5 against 119.3) |
| FX 5200, bench G | FW1H | 77.2 | 64.9 | 87.6 (no WC: 85.1 against 73.5) |
| 7600 GT, p4cuda | FW1 | 220.8 | 358.7 | 390.1 |
| 7600 GT, p4cuda | FW1H | 213.0 | 348.0 | 374.0 |
| 7600 GT, p4cuda | FW1, Fifth Wheel's engine content (8,203 triangles) | | 540.1 | 681.3 |
| X1650 Pro, athlon64 (no write-combining range) | FW1 | 375.8 | 354.4 (opt-in, inline) | 424.5 (433.1 from the system-memory area; 451.7 with a write-combining range) |
| X1650 Pro, athlon64 | FW1H | 351.1 | 344.9 | 384.7 (402.5 with write-combining) |
| X700 Pro, athlon64 (the owner's swap) | FW1 | 392.0 | | 529.8 (543.9 system-memory area; 576.8 write-combining) |
| X700 Pro, athlon64 | FW1H | 381.0 | | 517.1 (560.0 write-combining) |

## D5: the 7600 GT's vertices in video memory (2026-12-04)

- **On by default on the 7600 GT** (the owner, 2026-12-04, after the ports below): `DGL_TNL=0` keeps the CPU's
  transform; no other card changes. Programs see `GL_DGL_hw_tnl` there (Echoes' and Fifth Wheel's engine paths).
- **The streaming area** (`gl/src/backend/nv30`, 2 MB of the heap at the first draw that uses it, fenced a quarter at
  a time as the NV10 back end's vertex area): a draw of more than 8 vertices has its vertices vmin..vmax written there
  once, packed as D4's inline ones, and the slots pointed at them (VTXBUF, the vertex cache invalidated); the indices
  go through the ring as pairs (VB_ELEMENT_U16, rebased to vmin) or as runs (VB_VERTEX_BATCH). A sparse range (more
  than 4 vertices an index), a huge one or a small draw stays inline. `DGL_TNL_STREAM=0`: every draw inline.
- **The buffer objects' cache:** a draw whose every array it reads is in a `GL_STATIC_DRAW` buffer has its vertices
  0..its highest index packed once into a cache area (16 MB, or 8 or 4) and drawn from there, indices only, while its
  key holds: the arrays (buffer, serial, generation, layout), the current values standing for arrays that are off,
  the packed layout. The card transforms, so nothing in the copy depends on the matrices (the NV10's cache does).
  Full: everything kept goes once the chip has drawn. `DGL_TNL_VBO=0`: every draw streamed. `DGL_NV_RING=1` adds the
  card's draws, the streamed ones and the cache's hits and copies to its line.
- **On p4cuda:** conformance 48/48 at 16 and 32 bits with `DGL_TNL=1`, after each part (t24, t33, t45 drawn).
- **Same-content A/B** (as D4's: `EV_ENGINE=1`, `FW_ENGINE=1`; two rounds each, equal to 0.1%):

| Scene | CPU transform | D4 inline | Streamed | Streamed and cached |
|---|---|---|---|---|
| ECHB walk high | 105.4 fps | 114.4 | 119.9 | 133.9 (+27%) |
| ECHB fly high | 123.9 | 156.3 | 161.0 | 175.6 (+42%) |
| ECHB space high | 289.2 | 364.6 | 408.8 | 402.6 (+39%) |
| FW1 | 681.6 | 838.6 | 1099.1 | 1326.8 (+95%) |
| FW1H | 128.6 | 148.9 | 317.9 | 685.1 (5.3 times) |

  FW1H's ring went from 27M words a second (D4 first) to about 4M streamed; Echoes' walk keeps 98% of its draws in
  the cache (6,472 hits to 146 copies in its first seconds). Space high loses 1.5% to the cache's key on its few draws.
- **Flat shading:** GL's provoking vertex is a polygon's first, the others' last (each quad's fourth, a quad strip's
  2i + 4, each triangle's third): the card does quads that way itself, and FLATSHADE_FIRST (0x1454) gives polygons
  theirs, so flat polygons and quads no longer go to the CPU's path (Quake 2's world is flat polygons). t49 draws each
  primitive flat with a colour a vertex, against Mesa: exact on both paths.
- **The ports on p4cuda, `DGL_TNL=1` against 0** (frames compared at fixed steps):
  - GLQuake's timedemo demo1 at 640x480: 230.3 -> 259.4 fps (+12.6%), with -mtex 213.5 -> 238.4; frames within 0.022%
    of pixels, 9 levels at most;
  - Quake 2's demo1 timedemo: 113.3 -> 218.7 fps (+93%); within 0.033%, 25 levels;
  - PrBoom-plus's OpenGL renderer, Doom's demos 1-3: +11.3, +14.7, +12.8%; within 0.002%;
  - ClassiCube: the game's own 18.2 fps both ways, textured and right;
  - Half-Life's hlbench1: about the same speed; frame 200 identical, frame 400 one surface near the camera sampled
    slightly otherwise (1.7% of pixels, 33 levels at most). Its model textures' GL_INVALID_ENUM uploads happen on both
    paths (an older matter, open).
  - `DGL_NV_RING=1` also counts the draws the card's path refused, by reason.
- **The soak:** Fifth Wheel's autopilot at high detail with `DGL_TNL=1`, 400,000 ticks: 628 s, up to 96,816 triangles a
  frame on the route's busy end; 14.1M draws by the card, 4.3M of them streamed, 7.4M from the cache (773 copies made);
  no warning, no stuck ring, exit 0. (A first, 231 s: the same.) Host and smoke tiers PASS.

## D4: the 7600 GT's own transform, inline (2026-12-03)

- **What draws there** (`gl/src/backend/nv30`, `DGL_TNL=1` at D4; on by default since D5): every triangle draw of GL's
  (triangles, strips, fans, quads, quad strips, polygons), immediate mode's too (`dgl_sinks.tnl_imm`: one transform
  for every draw, so multipass stays exact). D2's fixed-function program (`progff.c`) runs on the card
  (`nv40vp.c`'s words). Object-space vertices go inline, and the card clips and transforms to the viewport.
  `GL_DGL_hw_tnl` is offered while it is on.
- **Kept on the CPU's path:**
  - lines and points (their widths);
  - polygon modes and polygon offset;
  - two-sided lighting;
  - cube maps;
  - flat-shaded quads and polygons (GL's provoking vertex).
- **The program:** the generator's outputs moved to the sets the fragment program reads, as the CPU path sends them.
  Unit u's coordinates go to its stage's set and the fog distance (FOGC.x, -z_eye) to the set after them; the rest is
  dropped, then pir's dead code. It is compiled at constants from 0.
  - Up to 8 programs (16 since 2026-12-19: above, "The fixed function's program caches") stay resident at slots from
    16 (the CPU path's pass-through at 0), keyed by the generator's serial
    and the sets' mapping.
  - Constants: all of them when the program changes, else the groups that moved (the generator's lo..hi).
- **The fragment programs** fetch by TXP (q divided per pixel: the card keeps q), a variant of each in the slot cache
  (`tnt2_rk_fp_txp`; `test_rkfprog` checks every case's TXP build: the same words but the fetches' opcode).
- **Switching:** the hook switches to the card's state (ENGINE 0x11, the program, the viewport, culling and
  shading). The CPU path's own entry points switch back lazily (`cpu_mode`); clears and the resolve leave first.
- **A stuck ring** (`tnt2_ring_stuck`: the ring's wait gave up) stops the card's transform with a DGL-WARN.
  `DGL_TNL_TRACE=1` names each program sent: its slot, instructions, temps, constants, inputs and outputs.
- **On p4cuda:**
  - conformance 48/48 at 16 bits (43 tests drawn by the card) and at 32 (45, t33 and t45 included);
  - 48/48 with `DGL_TNL` unset (no test drawn by it: the path as before);
  - `test_rkfprog` 7,949 checks, host tier PASS.
  - Found on the way: the card's facing allows for the viewport's flip, so GL's front face goes to FRONT_FACE as it
    is (t05, t13).
- **The ring's words are the cost** (a PROF=1 profile of FW1H, then `DGL_NV_RING=1`: the HAL's count of the ring's
  words and of its waits for room, once a second):
  - the CPU path sends about 10M words a second, waiting for room 3-6% of the time;
  - the card's transform first sent 27M, waiting 17%, because every triangle goes to the card (the CPU path had culled
    7,354 a frame to 2,748 before sending) as whole float vertices, and the ring's writes cost 70-90 cycles a word on
    both paths (write-combined: p4cuda's MTRR covers the 256 MB).
  - So the vertices went smaller: the colour as four bytes in one word (VTXFMT's U8_UNORM), and the position without w
    when the draw's arrays have none (Fifth Wheel's: 10 words a vertex to 6).
- **Same-content A/B** (Echoes c5a0099 with `EV_ENGINE=1`, Fifth Wheel 1373345 with `FW_ENGINE=1`; triangles and
  draws a frame equal both ways; two rounds each, equal to 0.1%):

| Scene | CPU transform | The card's, float vertices | The card's, packed |
|---|---|---|---|
| ECHB walk high (3,951 triangles, 140 draws) | 106.5 fps | 108.4 (+1.7%) | 114.4 (+7.4%) |
| ECHB fly high (2,916, 43) | 124.6 | 146.2 (+17%) | 156.3 (+25.5%) |
| ECHB space high (1,615, 27) | 290.9 | 350.8 (+21%) | 364.6 (+25.3%) |
| FW1 (1,019 triangles) | 686.3 | 753.5 (+10%) | 838.6 (+22.2%) |
| FW1H (7,271) | 128.9 | 128.5 (0%) | 148.9 (+15.5%) |

  Conformance 48/48 again at 16 and 32 bits with the packed vertices. The inline path still sends each index's
  vertex whole, fetched again for every use: D5's buffers and index buffers in video memory are the next cut.

## D3: multisampling and alpha to coverage (the X1650 Pro and the 7600 GT, 2026-12-03)

- **Asked for** by `DGLConfig.samples` (API 1.10), SDL's `SDL_GL_MULTISAMPLEBUFFERS`/`SAMPLES` (patch 0014), or
  `DGL_SAMPLES=n` for a program that doesn't ask; given as the closest the card has (a DGL-WARN line, or an error
  with `exact`). `GL_ARB_multisample` where a back end can (its caps' `max_samples`): `GL_SAMPLE_BUFFERS` and
  `GL_SAMPLES` say what the context got, `GL_MULTISAMPLE`, `GL_SAMPLE_ALPHA_TO_COVERAGE`, `_ALPHA_TO_ONE`,
  `_COVERAGE` and `glSampleCoverageARB` as state.
- **The front end:** the back end's `msaa` hook after install gives its own multisample buffers (the device's stay
  single-sample); `resolve` averages them into the buffer GL draws to at the top of each swap (before its drain)
  and before `glReadPixels`, `glCopyTexImage` and snapshots.
- **The X1650 Pro** (`gl/src/backend/r300`, `hal/src/radeon/r300tri.c`; Mesa 20.3.5's r300 driver: notes in
  `~/bench-archive/radeon-src/notes/r500-msaa.md`):
  - 2, 4 or 6 samples at 32 bits only (the R500 multisamples RGBA8, RGBA1010102, FP16 and depth formats: none at
    16 bits, said truthfully);
  - colour and depth buffers of the window's size x samples, always macro and micro tiled, from the heap;
  - GB_AA_CONFIG and GB_MSPOS0/1 from Mesa's sample tables;
  - the resolve: RB3D_AARESOLVE_OFFSET/PITCH/CTL around a quad over the window in a plain state, the colour pitch
    with the destination's (linear) tiling meanwhile; the chip reads the samples and writes their average;
  - alpha to coverage: FG_ALPHA_FUNC's mask enable with 3 of 6 (Mesa's for every count);
  - clears of the whole window fill the multisample buffers' memory whole; a scissored clear is a quad over the
    scissor in the clear's own state (the colour under GL's mask, the depth by a test always passing, the stencil
    replaced under its write mask), so every sample of its pixels takes the values. `GL_MULTISAMPLE` off turns alpha
    to coverage off; edges stay multisampled.
- **The 7600 GT** (`gl/src/backend/nv30`, `hal/src/nvidia/rankine.c`; Mesa's nv30 driver, which leaves samples off:
  notes in `~/bench-archive/nv40-src/notes/nv40-msaa.md`; docs/nv40.md's D3):
  - 2 or 4 samples at 16 bits as well as 32 (the NV40 multisamples 565 with Z16); `DGL_MSAA_MAX` caps the count;
  - colour and depth buffers at twice the width (2x) or both ways (4x), linear, from the heap; RT_FORMAT's 0x3000
    or 0x4000; MULTISAMPLE_CONTROL's enable, alpha to coverage and the sample mask (which gates every write: never
    0);
  - the resolve: the doubled image read as a linear texture, bilinear, by a quad over the window whose pixel centres
    fall midway between each pixel's samples;
  - clears by the chip's own CLEAR_BUFFERS into the multisample buffers, the scissor honoured.
- **Tests:** t47 (an edge's pixels between black and white; inside and outside pure) and t48 (alpha to coverage as
  a ramp of rising bands; white without it), each after a first frame compared with Mesa (OSMesa draws no samples).
  On athlon64 at 32 bits with 4 samples: t47 342 of 560 columns mixed (a pixel is mixed only while the edge passes
  between its lowest and highest sample: 8/12 of a row for the 4x pattern), 3 levels, inside and outside pure; t48
  bands 5 to 233 in 7 steps, never down. Conformance 48/48 at 16 and 32 bits on both cards (`--pre "SET
  CT_BPP=32"`: t33 and t45 drawn); the 7600 GT offered no samples then, so t47 and t48 measured nothing there.
  On p4cuda (branch `d3g`): t47 306 of 560 columns mixed at 2x and at 4x, 1 level between at 2x and 3 at 4x; t48 13
  rising steps at 32 bits, 12 at 16; conformance 48/48 at 16 and 32 bits. Then t47 also clears depth and stencil in
  a scissor's box and draws through them (both cards exact to the pixel), and t01 and t11 (scissored colour clears)
  pass with `DGL_SAMPLES=4` forced on both cards. The whole suite with 4 samples forced at 32 bits: 48/48 on both
  (every test given 4 but t16, whose 600 KB heap leaves no room: given 0, said).
- **Echoes' ECHB at 4x** (c5a0099 on this branch, `DGL_COLOR_BITS=32` and `DGL_SAMPLES=4`, no stats; two runs each,
  alternating): space high 511-514 fps at 16 bits, 510 at 32, 270.5 at 32 with 4 samples (+1.6 ms a frame); walk
  high 152.9, 151.4, 111.1 (+2.5 ms). With `DGL_STATS=1` the 32-bit runs fell to 186 and 83 fps (2% at 16 bits):
  the stats path costs a lot at 32 bits, to be looked at. **On the 7600 GT** (d3g; two runs each, alternating, equal
  to 0.3%): space high 291.5 fps at 16 bits, 285.7 with 4 samples (+0.07 ms), 291.4 at 32, 266.6 with 4 (+0.32 ms);
  walk high 102.7, 98.8 (+0.38 ms), 102.6, 86.5 (+1.8 ms): the P4 sets the pace, the samples cost little.

## D2: the program IR and the vertex programs (host, 2026-12-02/03)

- **pir** (`hal/include/pir/pir.h`, `hal/src/pir/pir.c`):
  - an instruction list in the shape of GL_ARB_vertex_program's and GL_ARB_fragment_program's: opcodes, destinations
    with masks and saturate, sources with x/y/z/w/0/1 selectors and a negation each component, constants relative to
    the address register;
  - its interpreter (the ARB specs' semantics: LG2 and RSQ of |x|, LIT's clamped exponent, KIL stopping the program);
  - dead-code removal, and temps renumbered by their live ranges: a maker takes a fresh temp for every value (up to
    1024), a card gets its registers after.
  - It is pure C, in the HAL: the cards' compilers live there.
- **Programs' constants** (`gl/src/gl/gl_prog.h`, `progff.c`):
  - each one a source named after ARB's state bindings: matrices with inverse and transpose rows, light.c's normal
    matrix, lights, light products, the light model's scene colour, materials, texgen planes, fog, clip planes;
  - a program's table reads a group again only when the group's generation moved;
  - the state's setters advance them (`matrix.c`'s changed, `light.c`'s light, light_model and material, `texgen.c`'s
    texgen and glClipPlane, `raster.c`'s fog).
- **The fixed-function vertex program**, from a key of GL's state:
  - the clip position;
  - light.c's lighting: directional, positional and spot lights, attenuation, local viewer, two-sided, colour
    material in every mode;
  - texgen.c's coordinate generation: object, eye, sphere, normal, reflection;
  - the texture matrices, with q kept for the card to divide by per pixel;
  - the fog distance (-z_eye) and the clip planes' distances;
  - a small cache of programs by key.
- **NV40** (`hal/src/nvidia/nv40vp.c`), after Mesa 20.3.5's `nv40_vertprog.h` and `nvfx_vertprog.c` (MIT):
  - one slot an instruction; ADD's operands in sources 0 and 2, the scalar unit's operand in 2;
  - one input attribute and one constant an instruction;
  - x/y/z/w and one negation a source: 0, 1 and mixed negations made in a temp by masked moves, exactly (a product by 0
    turns an infinity into NaN);
  - abs before negation; POW as LG2/MUL/EX2; XPD as MUL/MAD;
  - the clip distances into FOGC.yzw and PSZ.yzw, as Mesa does.
- **R500** (`hal/src/radeon/r500vs.c`), after Mesa's `r300_reg.h` and `compiler/r3xx_vertprog.c` (MIT):
  - pir's selectors and negations are PVS's own;
  - no two different inputs and no two different constants in one instruction;
  - a MAD of three different temps as the two-clock macro;
  - DP3 as DP4 with both sources' w forced to 0: a w nothing wrote may hold anything;
  - SIN and COS reduced to [-pi, pi] first;
  - the DX math ops (RSQ, LG2, LOG) take |x| themselves;
  - inputs and outputs through the back end's maps; the R500 clips by the VAP's user planes, so the program's clip
    distances aren't written.
- **Tests:**
  - `test_progff`: 400 random GL states made through GL's entry points; 9,542 vertices through the CPU's
    `dgl_transform` and through the program agree, 58 within a hair of a lighting discontinuity left out. The
    constant table after random setter calls equals a fresh reading. Renumbered and pruned random programs give the
    same outputs.
  - `test_nv40vp` and `test_r500vs`: each card's words run by an interpreter of its encoding that refuses what the
    hardware can't do, against pir's interpreter. Each runs 300 fixed-function programs (the longest 272 instructions,
    12 temps) and 400 random programs of every vertex opcode, 5,600 vertices a card, all agreeing.
  - Planted errors were caught in each compiler and in the generator.
- **Found on the way:**
  - the NV40's XPD had its sign reversed;
  - LIT on the R500 read its selectors before a mixed negation was moved;
  - DP3 on the R500 multiplied in an unwritten w;
  - XPD on the R500 needed the MAD macro.

  All of these were found by the tests before any card ran a program.
