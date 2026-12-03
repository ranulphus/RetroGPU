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
`GL_VERSION` stays 1.1. The FX 5200, X550 and X700 keep their present paths: everything here is gated on
`RADEON_R500` and on arch 40.

| Step | What | State |
|---|---|---|
| D0 | The X1650 Pro's bring-up merged; Mesa's r300 sources archived; baselines on both cards | merged e90cdf8, sources archived; baselines: the X1650's ECHB done |
| D1 | Anisotropic (+ the R500's HQ bits) and trilinear filtering | done, merged d9899b4 |
| D2 | The program IR, the fixed-function vertex program, the NV40 and R500 vertex program compilers (host only) | done, branch `d2` |
| D3 | Multisampling and alpha-to-coverage | |
| D4-D5 | The 7600 GT's hardware T&L: inline vertices through the generated program, then VBOs and index buffers in VRAM | |
| D6 | The X1650 Pro's, the same two parts | |
| D7 | GL_ARB_vertex_program | |
| D8 | GL_ARB_fragment_program, 8 coordinate sets and 16 image units | |
| D9 | Point sprites, two-sided stencil, occlusion queries | |
| D10 | Framebuffer objects, depth textures, shadow comparison, NPOT / rectangle textures | |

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
  to the pixel; the far rows' stripe contrast at 16:1 84.7 (X1650; 88.9 with `DGL_ANISO_HQ=1`) and 84.5 (7600 GT)
  against 0.0 isotropic.
- **Fifth Wheel's 4:1 ground** (it asks for 4:1 where offered), alternating A/B: free on the 7600 GT (FW1 753 → 758,
  FW1H 231 → 236 fps); 7-11% on the X1650 (FW1 434 → 405, FW1H 422 → 377).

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
- **NV40** (`hal/src/tnt2/nv40vp.c`), after Mesa 20.3.5's `nv40_vertprog.h` and `nvfx_vertprog.c` (MIT):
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
