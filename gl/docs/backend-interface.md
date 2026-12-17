# DOS-GL's back-end interface (step B0)

**Status (2026-11-09): B0 v2.** Reviewed with the owner with GLOS's phase A, and their answers written in: the seam
in clip space, stencil in B2, and the interface in two levels, a device beside the HAL and GL's drawing back end
(2026-11-09, after the merge into RetroGPU).

Step B0 of the software renderer's plan (`docs/backends.md`):
- every call DOS-GL's GL layer makes into Matrox code today, listed;
- the back-end call each one becomes.

B1 then moves the Matrox code behind this interface, pixel for pixel the same. B2 writes the software renderer
against it.

The census is of DOS-GL main 7a277d1: `src/gl` and `src/dgl`, against MGA-Glide main's HAL headers
(`hal/include/mga/`). These are now RetroGPU's `gl/src/gl`, `gl/src/dgl` and `hal/include/mga/`, unchanged by the
merge.

## What the census found

1. **The drawing seam is already there.**
   - `vertex.c` assembles primitives and hands clip-space vertices (`dgl_cvtx`) to a table of functions,
     `dgl_sink` (`gl_draw.h`): begin, triangle, line, point, end, and an optional whole-draw `fast`.
   - `emit.c` installs them (`dgl_emit_install`). Everything Matrox in drawing happens behind that table:
     - validating GL state into registers;
     - clipping with the Matrox guard band, projecting to the setup's fixed point, culling;
     - polygon offset, fog's subdivision;
     - the WARP or the CPU setup.

   So the interface keeps today's seam, in clip space (settled at the review).
2. **Platform services aren't the back end's.** Some of the HAL's headers are DOS and DJGPP services that every
   back end and the GL layer use alike. They stay shared:
   - `sys.h`: time in µs, fault and exit hooks;
   - `fp.h`: the x87 control word, rounding;
   - `prof.h`: profiling stages;
   - `serial.h`: the log on COM1.

   In RetroGPU they are the HAL's platform part, not Matrox code.
3. **Sixteen-bit colour is assumed outside the back end in three places:**
   - `glClear` packs RGB565 (`emit.c`);
   - `glReadPixels` decodes it from the framebuffer (`readpix.c`; `glCopyTex*Image2D` and snapshots read through
     it);
   - `dglInit` refuses other depths (`context.c`).

   The interface moves all three into the back end: the GL layer gives colours as floats and reads back RGBA8.
4. **Texture objects mix GL's state and the card's copy.**
   - `dgl_texture` (`gl_tex.h`) holds GL's part: levels as RGBA8 shadow copies reduced to the internal format's
     class, filters, wraps, the palette.
   - It also holds the card's: residency, the TEXCTL format, VRAM offsets per level, the stored size, the last
     drawn epoch, the palette expanded with.

   The card's fields move into a back-end part the texture points to.
5. **Stencil has no user that needs it.** DOS-GL reports 0 stencil bits and accepts the state (PRD §2.2: the test
   always passes). Two ports use stencil only when the GL reports some:
   - Quake 2: `gl_mesh.c`'s shadows, `have_stencil`;
   - PrBoom-plus: `gl_missingtexture.c` and `gl_detail.c`, `gl_use_stencil`.

   Both run without it, as they do today. The owner chose stencil in B2 from its start all the same
   ([Stencil in B2](#stencil-in-b2)), for those two programs' sake.

## The interface: two levels (the owner's answer, 2026-11-09)

RetroGPU's GL, Glide and GLOS's desktop all use the same HAL calls for the card itself:
- **GL** (this census): finding the card, modes, buffers, flips and scaled presents, video memory, fills, sync,
  teardown.
- **Glide** (`glide/src`): the same groups (`mga_find`, `vbe_plan_mode`, `vbe_set_display_start`, `engine_fill`,
  `engine_present`, `engine_sync`, `engine_reset`, `dac_set_ramp`), and the same triangle setup and WARP.
- **GLOS's desktop** (`kernel/gfx`): the card, the display, VRAM, the 2D engine (fills, copies, image uploads, mono
  expansion) and the cursor.

So the interface has two levels:
- **The device**, beside the HAL, for all three;
- **GL's drawing back end**, in `gl/`, on top of a device.

```
  GL (gl/src/gl, gl/src/dgl)        Glide (glide/)        GLOS's desktop (GLOS)
        |                                 |                       |
  GL's drawing back end (gl/):            |   (later)             |   (later)
  clip-space triangles, state, textures   |                       |
        |                                 |                       |
  ------+---------------------------------+-----------------------+------
  the device (hal/): the card, modes, surfaces, present, memory, 2D, cursor, sync, teardown
  ----------------------------------------------------------------------
     Matrox (today's HAL)      software (VBE, a GLOS window)      later: ViRGE/DX, TNT2, Rage
```

### The device (`hal/`)

One table of functions a device gives, chosen when a program opens one. The `rg_` prefix (RetroGPU's) and the
structures' fields are settled in B1. The software device and the Matrox one come
first. The exact folders are settled in B1, beside the merge plan's later move of the Matrox HAL to `hal/mga/`.

```c
typedef struct rg_device {
    const char *name;                         /* "mga", "soft": DGL_DEVICE's names */

    /* Finding and capabilities */
    int  (*probe)(void);                      /* 0: it can run on this PC */
    void (*caps)(rg_caps *c);                 /* memory, colour formats, flips, scaling, a hardware cursor, 2D */

    /* Modes and surfaces */
    int  (*modes)(rg_mode *out, int max);     /* full-screen modes, with the device's rules (pitches, memory, scaling) */
    int  (*open)(const rg_open *o);           /* full screen: the mode, colour buffers (and a render buffer for scaled
                                                 modes), a depth buffer, cleared; 0, or -1 with the reason */
    int  (*open_glos)(const rg_open *o);      /* in a GLOS window; 1: not possible here, try full screen */
    void (*close)(void);                      /* the program's end and the fault path's teardown: safe twice */
    int  (*alloc)(uint32_t bytes, rg_mem *m); /* the device's memory: VRAM on a card, system memory in software */
    void (*free)(rg_mem *m);

    /* Showing */
    void (*swap)(int vsync);                  /* show the back buffer: a flip, a scaled present, or a copy to a window */
    void (*present_front)(void);              /* single-buffered drawing in a scaled mode */
    void (*gamma)(const uint16_t ramp[3][256]);

    /* 2D, on any surface the device has */
    void (*target)(const rg_surface *s);
    void (*fill)(int x, int y, int w, int h, uint32_t colour);
    void (*copy)(int sx, int sy, int dx, int dy, int w, int h);
    void (*image)(int x, int y, int w, int h, const void *pixels, int pitch);   /* system memory to the surface */
    void (*mono)(int x, int y, int w, int h, const uint8_t *bits, uint32_t fg, uint32_t bg);
    void (*cursor)(const rg_cursor *c);       /* load, colours, show, move: NULL where the device has none */

    /* Order and ownership */
    int  (*sync)(void);                       /* everything drawn: 0, or -1 timed out */
    void (*resync)(void);                     /* someone else had the device (GLOS's lock): forget what is cached */
    void (*enter)(void);                      /* GLOS's GPU lock taken, before work with the device */
    void (*quiet)(void);                      /* ... and no device work for a while: the lock may go */

    /* Reading and diagnostics */
    int  (*read)(const rg_surface *s, int x, int y, int w, int h, uint8_t *rgba, int stride);  /* RGBA8 */
    void (*stats)(rg_stats *s);
    void (*crash)(void);                      /* the fault report's device lines */
    void (*info)(rg_info *i);                 /* dglGetDeviceInfo's fields, and Glide's and GLOS's */
} rg_device;
```

- **The software device** draws its 2D with the CPU:
  - full screen on a VBE linear or banked framebuffer;
  - in a GLOS window through API 2.0's DRAW SOFT.
- **The Matrox device** is today's HAL behind the table: no new code, only adapters, so nothing that draws changes.
- **Who uses it:**
  - **In B1:** GL only.
  - **Later:** Glide's and GLOS's desktop's moves onto it each have their own plans, when a second vendor's card makes
    them worth it. Until then both keep calling the Matrox HAL directly, as today.

### GL's drawing back end (`gl/`)

One table of functions for GL's drawing, chosen with the device at `dglInit`. In clip space, as today's sink
(settled at the review):
- `gl/src/backend/mga/` (B1);
- `gl/src/backend/soft/` (B2);
- later `gl/src/backend/riva/`.

```c
typedef struct dgl_backend {
    const char *name;
    const rg_device *dev;                     /* the device it draws on */
    void (*caps)(dgl_caps *c);                /* what glGet and the extensions report */

    /* Drawing: today's sink, in clip space */
    int  (*begin)(void);                      /* validate dgl_gl (its dirty groups); 0: draw nothing */
    void (*triangle)(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *provoking);
    void (*line)(const dgl_cvtx *a, const dgl_cvtx *b);
    void (*point)(const dgl_cvtx *a);
    void (*end)(void);
    int  (*fast)(GLenum mode, GLsizei count, const GLint *idx, GLint first);   /* optional (NULL) */
    void (*clear)(GLbitfield mask);           /* colour, depth, stencil: dgl_gl's values, scissor, masks */
    void (*draw_buffer)(int front);           /* glDrawBuffer: where drawing goes */

    /* Textures */
    int  (*tex_ready)(dgl_texture *t);        /* made drawable from its levels: 0 drawable */
    void (*tex_sub)(dgl_texture *t, int level, int x, int y, int w, int h);    /* a rectangle changed */
    void (*tex_free)(dgl_texture *t);         /* its back-end part gone */
    void (*tex_reset)(void);                  /* every texture's back-end part gone (context made again) */
} dgl_backend;
```

- **`dgl_caps`:**
  - the renderer's name (`GL_RENDERER`);
  - texture units (1, or 2), the largest texture, mipmap levels, paletted textures;
  - colour bits per channel, depth bits, stencil bits;
  - what is exact and what is approximated (fog per pixel or per vertex), for the conformance tolerances.
- **The GL layer reads `caps` (and the device's) and never the HAL's `mga` record.**
- **What GL asks of the device directly:**
  - modes (`dglEnumModes`), opening and closing;
  - swaps (`dglSwapBuffers`) and the scaled present (`glFlush`, `glFinish`);
  - `sync` (`glFinish`, before reads);
  - `read` (`glReadPixels`, snapshots), the crash lines, `dglGetDeviceInfo`.
- **GLOS's GPU lock** (`DGL_GPU_ENTER`, `DGL_GPU_QUIET`) becomes the device's `enter` and `quiet`, called inside the
  back end's and the device's own calls. The GL layer's two uses (`texture.c`'s conversions, `readpix.c`'s read)
  are inside `tex_ready`, `tex_sub` and `read`.

### Shared helpers (the GL layer's, for any back end)

- `dgl_clip_polygon` and `dgl_outcode` (`clip.c`, as today, with the back end's guard band as arguments).
- Fog's factor from the eye distance (`emit.c`'s `fog_factor`, which is GL's arithmetic, moved to the GL layer).
- Culling's winding test and polygon offset's depth slope, as functions on projected positions, for back ends that
  want them. The Matrox back end keeps its own, in its fixed point, so B1 changes no pixel.
- The array plans (`dgl_pl_v` and the others) that the optional `fast` reads, as today.

### Non-finite vertices (2026-12-10)

GL leaves what a NaN or an infinite coordinate draws undefined, and a card's setup engine can hang on one: the P3's
Radeon 9200 stopped its transform engine, then froze the PC, on a draw with x = NaN (2026-12-09). So DOS-GL never
sends one. A primitive with a vertex whose clip position (x, y, z or w) isn't finite is dropped whole: the
triangle, quad or polygon, line or point. Every other primitive draws as before. Where it happens:

- **Outcodes.** `dgl_outcode` and the Matrox fast path's own outcode test each plane as `DGL_NGE0(d)`, that is
  `!(d >= 0)` as a quiet compare. A number gives the same bit as before, and a NaN sets it.
  - The quiet form matters in Loop A. Plain `!(d >= 0)` compiles to FTST, and 86Box's interpreter answers "greater"
    for a NaN there, though its recompiler and silicon don't.
  - The other CPU back ends compute their outcodes from sign bits (`outcodes()`). They take the guard band's bits
    by `OUT_NF`, which also counts a NaN of clear sign outside.
  - So a non-finite vertex never takes a trivially accepted path.
- **The clipper.** `dgl_clip_polygon`, and `dgl_clip_user` for the user planes, drop a polygon:
  - given with a non-finite vertex, before any cut interpolates from it;
  - or when their cuts made one (finite vertices past about 1e37 overflow the distances).

  Lines are clipped as degenerate triangles, and points by their outcode. The clipper's copies are now bounded too: a
  non-convex `GL_POLYGON` could overrun its 16-vertex buffers.
- **Quads, quad strips, polygons.** These are cut into triangles before the sink, so the triangles without the
  vertex would still draw. Each place checks the primitive's other vertices, so the whole of it goes:
  - `vertex.c`'s assembly checks the positions, as the draw gives them, of the vertices only some of the triangles
    have (`nf_quad`, `nf_poly`). With a finite matrix a non-finite input makes a non-finite clip position, and a
    non-finite matrix makes every vertex's so (all the triangles go at the sink). Finite values whose transform
    overflows (past about 1e38) are the one case left to the sink, which drops only the triangles with them;
  - the back ends' polygon sinks check every vertex when one needs clipping;
  - the Matrox fast path checks its quads' two such vertices (`fast_quad_nf`).
- **Vertex programs on the CPU** (`progdraw.c`). A result position, or an enabled clip distance, that isn't finite
  drops the vertex's primitives. A non-finite point size is put in range.
- **Transform engines.** A draw that fails its check goes to the CPU path, which drops the primitives.
  - The Radeon's checks its packed positions and the MVP, as before, and now the user clip planes it clips by.
  - The R300 and NV30 families' check the MVP and the clip planes once a draw (`dgl_tnl_nf_state`), and the
    positions where they copy or pack them anyway: each position's words or'ed by `DGL_NF_BITS`, one test after the
    copy. A static buffer object's kept copy is tested once, when it is made. Only on a hit, or before an inline
    draw too long for one packet (one begun can't be taken back), do they look at the positions the draw uses
    (`dgl_tnl_nf_pos`; a buffer object's once a generation). A refused draw has sent nothing.
  - The NV10's checks the MVP; its packing already checked the positions.
- **State.** A NaN depth range or clear depth is 0. A NaN point size or line width is refused, and one past 64 (the
  largest the ranges give) is 64, infinite or finite: a huge finite one made the Matrox CPU setup split a point's quad
  some fourteen levels deep. A vertex program's point size, or one by distance, is put in the same range. A
  non-finite polygon offset is 0.
- **The note.** The first drop of a run prints two DGL-WARN lines (`nonfinite.c`). They give the position's words
  and, for a draw from memory, the element's address, the array's and its stride, so that a wrong write into a
  game's array shows where it landed.

The cost on the hot paths:
- The outcode compares take as many FPU instructions as before, plus an FXCH each in `dgl_outcode`; the Matrox
  fast path's vertex is 9 instructions shorter.
- The new code is out of line and placed after all other code (`DGL_COLD`).
- The general path pays one call per quad, quad-strip quad or polygon, and a test of each such vertex's position.
- The R300 and NV30 engines test positions in their own copies. A pass of its own over each draw's indices, as
  first written, took the 7600 GT's client-array mesh (GLBENCH GF2M16) from 7,882 to 2,450 Ktris/s and its buffer
  objects' meshes 6-19% (p4cuda, 2026-12-10). In the copy it is 8,756, faster than before the guard: the float
  positions go by words, without a `memcpy` call a vertex. The buffer objects' tests are back to where they were
  (within 1-2%).
  - What remains: a draw too big for the NV30's streaming area (over 512 KB of vertices) goes inline in several
    packets, its positions looked at first. GF2L16 and GF2I16 draw 43,740 vertices at once: 6% and 8% below their
    speed before the guard (30% below with the pass as first written). That look is a second read of megabytes.

Tested by t75 and the unit tests `test_clip` and `test_assembly`.

Known limits (left as they are, 2026-12-10):
- A user vertex program running on the card (the R300 and NV30 families) can make a NaN position from finite inputs,
  which the CPU never sees.
- A vertex with w = +Inf and finite x, y and z is inside every plane. It projects to the viewport's centre with
  1/w = 0: finite values, drawn. It arises only from an overflow in w alone or an infinite entry in the matrix's w
  row; a non-finite object coordinate gives NaN or infinities in x, y and z too.
- A finite vertex with w = 0 (the vertex 0, 0, 0, 0 is inside every plane) or a denormal w makes NaN or infinite
  window coordinates or 1/w when projected. It isn't a non-finite input, and guarding it costs a test a vertex.

### Alpha-0 fragments (2026-12-10)

Alpha-0 fragments are discarded under GL_SRC_ALPHA blending. By GL's rules a fragment of alpha 0 blended with
GL_SRC_ALPHA and GL_ONE_MINUS_SRC_ALPHA, or GL_SRC_ALPHA and GL_ONE, leaves the colour buffer as it was. A card that
dithers every blended pixel at 16 bits doesn't: it reads the destination, blends it back exactly, and dithers it again
into RGB565, which shifts it. A G400 (silicon) and 86Box's G200 showed a cloud quad's whole rectangle about 4 levels
lighter in red and green over the sky, wherever its texels were transparent. The same goes for every game's
particles, HUD panels and cut-outs.

So DOS-GL discards those fragments by an implicit alpha test, GL_GREATER 0, where that gives the same pixels by GL's
rules. Every condition is needed:
- blending on, with source factor GL_SRC_ALPHA and destination GL_ONE_MINUS_SRC_ALPHA or GL_ONE (DOS-GL has no
  glBlendEquation: the equation is always ADD);
- the application's alpha test off, or GL_ALWAYS. An application's test that is on stays as it is;
- no depth written: the depth test off, or glDepthMask false. A discarded fragment mustn't leave the depth GL would
  have written (t76_1 checks that alpha-0 fragments still write depth with the mask on);
- no stencil written: the stencil test off, or every operation of each face in use GL_KEEP (or its write mask 0);
- no occlusion query counting (`dgl_query_active`, query.c): GL counts fragments that pass the depth test, alpha 0 or
  not;
- not alpha-to-one while multisampling: that makes the alpha 1 before blending.

The colour mask doesn't matter, since a discarded fragment writes nothing either way. An ARB fragment program's
output is alpha-tested after the program, as GL 1.x does, so the same rule holds with one bound. The back ends set
the alpha test in the same validation with or without a program.

Where it is:
- **The front end decides.** `dgl_alpha_test_eff(&func, &ref)` (`raster.c`) returns the alpha test to draw: the
  application's, or GL_GREATER 0 when the conditions hold. Every input marks the raster group (`DGL_DIRTY_RASTER`),
  query.c's begin and end too while blending is on. So a back end asks once, in that group's validation, not each
  draw. The function is `DGL_COLD`, placed after all code, so it moves no hot function.
- **Back ends whose cards have an alpha test use it** in place of `dgl_gl.alpha_test`, `alpha_func` and
  `alpha_ref`: the Matrox G200 and later (ALPHACTRL), the software renderer (including the ViRGE and VBE devices it
  draws on), the TNT2, NV10 (Celsius), NV30 (Rankine), Rage 128, Radeon R100/R200, R300/R500 and Savage4.
- **The G100 has no alpha test, so it doesn't get one.** Its alpha key stands in only for the application's own
  cut-out test, on 1-bit alpha textures, and keeps reading the application's state. Nothing else emulates an alpha
  test.
- The back ends' own internal draws (the R300's resolve and multisampled clear quads) switch blending off in
  `dgl_gl` before validating, so the implicit test never applies to them.

Tested by t76 (frame 0 against the sky read back first, bit for bit; frame 1 with depth writes on; the occlusion
query's counts where offered) and the unit test `test_alpha0`.

### Fog coordinates (GL_EXT_fog_coord, 2026-12-13)

Fog from a coordinate each vertex carries, in place of its eye depth: NFSIISE (NFS II SE's Glide on OpenGL) draws
Glide's fog table so, a `glFogCoordfEXT` a vertex in immediate mode, linear fog from 0 to 1. Offered where the back
end says (`dgl_caps.fog_coord`): all nine today, since each fogs a vertex by `dgl_cvtx.eye_d` on its CPU path.

- **The front end** (`gl/src/gl/fogcoord.c`): the entry points (`dglGetProcAddress` by their EXT names; glext.h has
  GL 1.4's token names too, as NFSIISE uses them), the source in `glFog*` and `glGet*`, the current coordinate, its
  array (floats or doubles, a buffer object's too), `glPushAttrib`'s `GL_FOG_BIT`. Its names are `GL_INVALID_ENUM`
  where the context doesn't offer it. Its code is placed after all other code (`-ffunction-sections`,
  `-fno-jump-tables`: nothing of it in its object's `.text`).
- **`dgl_gl.fogc_live`:** the source the coordinate, fog on, no vertex program. Then `vertex.c`'s general path puts
  each vertex's coordinate in `eye_d` (`get()`, after the transform), and the draw goes to neither the back end's
  `tnl` hook (the engines fog by eye z) nor its `fast` hook (which transform for themselves): `DGL_VTX_EXTRA()`. The
  back ends' fog is otherwise unchanged: the Matrox's factor a vertex and its slices along equal distances, the
  other cards' factor a vertex and their splits, the soft renderer's distance per pixel.
- **The coordinate as given, its sign too**, as the extension says and Mesa draws it: a negative one is no fog in
  `GL_LINEAR` from 0. Depth fog takes the distance's magnitude in two places, which now keep the sign while
  `fogc_live`: the soft rasteriser's `fog_factor` (`soft_state.fog_signed`) and the NV30 and R300 CPU paths' fog
  coordinate.
- **Where the coordinates come from:** the arrays (`dgl_fogc_vertex`), immediate mode's vertices (kept by
  `dgl_fogc_keep`, from progdraw.c's `dgl_prog_imm` while `dgl_imm_keep`: the source the coordinate, a program on or
  a list compiling) and display lists' primitives (a snapshot each, `lists.c`, made once a coordinate was given).
  Lists keep the coordinates as compiled, as they keep colours: GL would take the current one where a list's
  vertices gave none.
- **Programs** read it as `vertex.fogcoord` (progdraw.c's inputs; the R300 and NV30 engines' program draws fetch
  such an input through `dgl_prog_fetch`). The fixed function's vertex program moves it to `result.fogcoord`
  (`progff.c`, key `fog` 2).

Not done (v1): the engines' fixed-function draws with the coordinate (refused, the CPU's path draws them; the R300's
and NV40's could pass the attribute through progff's program); `glPushClientAttrib` (a stub still, so the array's
state isn't pushed); the attribute stack's other groups (a push naming them says so once, DGL-STUB).

Tested by t83 and the unit test `test_fogcoord`.

### glTexCoord4's q divided at each pixel (texq, 2026-12-14)

NFSIISE draws pre-transformed vertices under a `glOrtho` (w 1) with `glTexCoord4f(s/w, t/w, 0, 1/w)`: q carries the
perspective. GL interpolates s, t, r and q and takes s/q, t/q, r/q at each pixel. DOS-GL divided q out at
`glTexCoord4` (every renderer, the soft one too), so the texture was affine there and warped along the triangles'
edges; and the fixed function ignored a size-4 coordinate array's q altogether.

- **The front end** (`gl/src/gl/texq.c`, cold: after all other code): from the first q other than 1 a context is
  given to set 0 or 1 (or a size-4 array for one), where the back end takes q (`dgl_gl.texq_ok`), each vertex's q is
  kept: immediate mode's (`dgl_texq_keep`, from `imm_extra`), display lists' (a snapshot a primitive; a list
  recorded from arrays has its vertices divided by their q, as `glArrayElement`'s are) and the arrays' own (read at
  each draw). `dgl_gl.proj_ok` gains bit 1 for it, so nothing runs per draw before that.
- **A draw** whose q varies on a unit that draws a texture (immediate mode, lists), or whose size-4 array has a q
  other than 1, has that unit in `dgl_gl.tex_vq` and in `tex_proj` (D10's projective units): `vertex.c`'s general
  path gives its coordinates (s, t, r, q) as given, through the texture matrix, undivided, q in `dgl_cvtx.q` / `q1`
  (`vtx_post`, beside the fog coordinate's), and the draw goes to neither the `tnl` hook nor the `fast` hook (they
  take the divided coordinates: `DGL_VTX_EXTRA()`). A q the same at every vertex of a primitive changes nothing (the
  divided coordinates are exact then), so such draws keep their old paths; so do units with texture generation.
- **Back ends with `proj_tex`** (soft, NV30/NV40, the X700 and X1650 Pro) divide at each pixel, as for D10's units.
- **Back ends with `q_rhw`** (the Matrox, TNT2, NV1x, Rage 128, Radeon R100/R200, Savage4, Permedia 2, SiS 6326):
  their units share the vertex's 1/w, which the chip interpolates the textures by (Direct3D's RHW, the Matrox setup's
  q and the WARP's rhw, the NV1x's clip w). `dgl_texq_fold` divides each unit's coordinates by its own q at the vertex
  and gives the weight the back end multiplies that 1/w by: |q| of the unit drawn, unit 0's when both are. Per pixel
  that is (sum s/w) / (sum q/w), GL's. Exact for one unit, and for two given the same q; with two whose q differ, unit
  1's coordinates are divided at the vertices and interpolated by unit 0's weights (said once, DGL-WARN; t85_1's
  panels 2 and 3, left out on those cards). A q of 0 or not finite divides nothing and weighs 1.
  - The Matrox (tested in Loop A): `project_q` makes the setup's s, t, q (and map 1's) again; such triangles reach the
    WARP through `draw_projected`'s `to_wvtx` (which divides by that q), not the per-vertex WARP forms. The chip
    iterates colour, fog and depth linearly on the screen from the vertex's own values: nothing else moves.
  - TNT2, Rage 128, Radeon, Savage4, Permedia 2 (`project_q`; the Delta's q), SiS 6326 (`project_q`; the chip's w) and
    NV1x (`vert_q`: the clip position over the weight, the same point with its 1/w times q): by review. These chips
    may interpolate the colour and the fog factor by the same 1/w; then those are weighted by q too (in NFSIISE's
    draws w is 1, so GL's are linear on the screen).
- **Without either** (the X550 and the FX 5200 with `DGL_NV30_D10B=0`, whose `proj_tex` waits for silicon): q is
  divided at the vertices, as before.
- Programs read the q given as before (D10b's `cur_tq` and snapshots); `progdraw.c`'s fixed-function draws (the R300
  family's route for cube maps and rectangles) take immediate mode's kept q.

Tested by t85 (frames t85_0, one unit by every path; t85_1, two units) and the unit test `test_texq`.

### Packed pixel types (GL 1.2, GL_EXT_packed_pixels, 2026-12-14)

NFSIISE (NFS II SE's Glide on OpenGL) uploads its textures as GL_RGB 5_6_5, GL_BGRA 1_5_5_5_REV and GL_BGRA
4_4_4_4_REV. All twelve types are taken (`gl/src/gl/pixpack.c`), the three-component ones with GL_RGB and the
four-component ones with GL_RGBA and GL_BGRA; any other format with one is `GL_INVALID_OPERATION`. Every card offers
GL_EXT_packed_pixels.

- **Calls:** `glTexImage2D` and `glTexSubImage2D` (texture.c's `unpack` hands such rows to `dgl_px_unpack_rows`),
  `glReadPixels` and `glGetTexImage` (read as GL_RGBA bytes by their own paths, then packed). Not `glDrawPixels`,
  `glTexImage1D` or `glBitmap` (stubs in DOS-GL), nor `glColorTableEXT`'s tables.
- **Exact:** a component c of n bits becomes round(255 c / (2^n - 1)) in GL's RGBA8 copy, which every back end's
  quantisation gives back as c wherever it keeps n bits: the Matrox's rounding (`dgl_pack_row`'s TW16, TW15, TW12;
  texstore.c's RGB565R), the NV layer's truncation. So a 565, 1555 or 4444 texture reaches a card that stores that
  format as given, without a path of its own. (The Matrox picks its format by the texels' alpha, as for any
  texture: a 4444 texture whose alpha is only 0 and 15 is stored as 1555, its colours to 5 bits.) Packing is
  round(c8 (2^n - 1) / 255); the 10-bit types keep 8 bits a component, as an RGBA8 texture does.
- **Cold:** its code and constant tables after all other code (`-ffunction-sections`, `-fno-jump-tables`, a
  `.rodata` section of its own), its tables made at the first use (one pointer of state).

Tested by t84 and the unit test `test_pixpack` (every value of the 8- and 16-bit types, the Matrox's 16-bit formats
and truncation exhaustively).

### Whether an environment is drawn exactly (GL_DGL_texture_env_exact, 2026-12-16)

`env_exact(unit)`, at the table's end (every other field keeps its place): 1 where the back end draws GL unit `unit`'s
environment as now set exactly, 0 where it draws an approximation, which it says once in a DGL-WARN line when it draws
it. It is the decision the back end's combine builder makes, not a copy of its rules: the Matrox's `dgl_stage_word`
(combine.c) where validation takes the combiner, the Rage 128's `env_words`, the TNT2's `stage_words`, the Savage4's
`stages`, the SiS 6326's `env_of`, called with nothing written to the card; the Radeon's and the NV10's state their
one dot3 rule each beside the code that warns. It reads `dgl_tex_env(unit)`, the texture bound to the unit (its base
format; RGBA with none) and the other unit's state (both units share one constant colour on the Rage 128, TNT2 and
Savage4; the Savage4 scales unit 0's result where unit 1 finishes; GL's unit 1 alone is the chip's unit 0 on several).
NULL: every environment GL defines is exact (the software renderer; the R300 and NV30 back ends, which make a fragment
program of each). The front end's `envexact.c` answers `glGetTexEnv[if]v(GL_TEXTURE_ENV, GL_DGL_TEXTURE_ENV_EXACT)`
for the active unit (gl/docs/porting.md has the cards' answers).

- **Cold, and the Matrox's code in place.** The hooks are `DGL_COLD` with no constants; `envexact.c` too, its one
  string with the cold data (`MGA_COLD_DATA`), so its object's `.text` is empty. texture.c's getters grew by a call
  each: `combine_rgb_funcs` (read by glTexEnv's validation only) went to the cold data, so the file's `.text` keeps
  its size and everything after it its address. get.c's `strcat` was paid for the same way (`GL_EXT_fog_coord`'s and
  `GL_DGL_hw_tnl`'s names to the cold data). The Matrox table's new field fits the padding its object's `.text` had,
  and `emit.c`'s hook is `DGL_COLD`: the Matrox objects' `.text` are byte for byte as before (checked with `nm` and
  `objdump` against main: gl/docs/dx7.md, "Texture environments drawn exactly").

### What stays the GL layer's

- State and its dirty groups (`dgl_gl`), matrices, lighting, vertex arrays and buffers.
- Display lists: `dgl_sink.record` and `record_imm` stay lists.c's and are not the back end's.
- Texture objects and their GL formats: levels as RGBA8, palettes (`palette.c`), environments and combiners' GL
  state (`dgl_texenv`).
- Errors, `glGet`, extensions from `caps`.

## The census, file by file

Every HAL name the GL layer uses today, and where it goes. "Platform" means it stays shared. The calls named
below are of the two levels:
- the device's: `probe`, `modes`, `open`, `open_glos`, `close`, `swap`, `present_front`, `sync`, `read`, `crash`,
  `info` and the device part of `stats`;
- GL's drawing back end's: the rest.

`finish` below is the device's `sync`, and `device_info` its `info`. The census's paths are `gl/`'s (`src/gl/emit.c`
is RetroGPU's `gl/src/gl/emit.c`).

### `src/gl/emit.c` (1,350 lines): the drawing back end today

- **Moves whole to `gl/src/backend/mga/`.** Its functions become the back end's begin, triangle, line, point, end,
  fast and clear.
- **Its HAL names:**
  - the WARP: `warp_now`, `warp_since_cpu`, `warp_on`, `warp_form`, `warp_vertices`, `warp_tex`, `warp_tex_sizes`,
    `warp_reserve`, `warp_reserve_seq`, `warp_commit`, `warp_commit_seq`, `warp_select`, `warp_available`,
    `warp_stop`, `warp_use_dma`, `warp_use_agp`, `warp_agp_rate`, `warp_ring_bytes`, `warp_kick_bytes`,
    `warp_tris`, `warp_failures`;
  - the setup: `setup_triangle`, `setup_dwgctl`, `setup_invalidate`, `mga_svtx`, `mga_wvtx`, `mga_tri_ctx`,
    `MGA_S_*`;
  - texture state: `tex_emit`, `tex_emit_dual`, `tex_emit_combiner`, `tex_adjust_coords`, `tex_adjust_coords1`,
    `mga_texstate`, `TEXCTL2_*`;
  - registers: `MGA_WR32`, `fifo_reserve`, `ALPHACTRL_*`, `engine_set_clip`, `engine_set_maccess_flags`,
    `engine_fill`, `engine_fill_depth`, `engine_resets`;
  - the chip's record: `mga.has_dual_tex`, `has_alpha_blend`, `has_alpha_test`, `has_decalblend`;
  - rounding: `mga_ifloor`, `mga_irint_nearest` (fp.h: platform, used by the back end).
- **`glClear`, `glFlush`, `glFinish`:** stay GL entry points in the GL layer, calling `clear`, `present_front` and
  `finish`.
- **`dgl_emit_no_warp`** (the CPU setup in a GLOS window) becomes the Matrox back end's own choice in `open_glos`.

### `src/gl/texture.c` (1,010 lines) and `gl_tex.h`

| Today | Becomes |
|---|---|
| `dgl_texture`'s `resident`, `hwfmt`, `hw_levels`, `vram_off`, `level_off[]`, `vram_size`, `hw_w_log2`, `hw_h_log2`, `drawn`, `pal_used`, `pal_gen` | The Matrox back end's part (`struct mga_tex`), through a `void *be` in `dgl_texture`. `dirty` stays GL's: the levels changed |
| `dgl_texture_ready`, `write_level`, `alloc_vram`, `release_vram` | `tex_ready`, `tex_free` |
| `sub_iload` (`engine_iload_begin`, `_row`, `_end`), `sub_move` (`engine_vram_copy`, `engine_vram_move`, `engine_vram_copy_end`), `sub_in_place` (writes through `mga_fb`) | `tex_sub` |
| `dgl_texture_lut` (`engine_tlut_load`, `mga.has_tlut`) | Inside the Matrox back end's `begin` (a TW8 texture's palette before drawing) |
| `dgl_sync`, `dgl_sync_epoch`, `dgl_texture_busy` (`engine_sync`) | `finish`; the epochs are the Matrox back end's |
| `dgl_textures_reset(heap_start, heap_end)`, `dgl_white_texture` | `tex_reset`; the white texture is the Matrox back end's (fog's) |
| `mga_cmd_open` | The Matrox back end's |
| `mga.max_tex_size`, `mga.max_mip_levels`, `mga.has_dual_tex`, `mga.has_dstorg` | `caps` |
| `sys_time_us` | Platform |

- **Stays GL's in `texture.c`:** names, binding, parameters, environments, `glTexImage2D`'s checks and unpacking
  into the RGBA8 levels, `glGetTex*`.
- **`texconv.c`'s parts:**
  - the hardware formats (`DGL_TW8` and the rest, `dgl_hwfmt_for_class`, `dgl_pack_texel`, `dgl_pack_row`,
    `dgl_pack_grey565`) move to the Matrox back end;
  - the classes (`dgl_alpha_class`, `dgl_ifmt_class`, `dgl_apply_ifmt`, `dgl_to_rgba`) stay GL's.
- **`vram.c`** (the VRAM heap) moves to the Matrox back end.
- **`combine.c`:** `dgl_stage_word` and `dgl_env_needs_combiner` build the G400 combiner's words from GL's
  environment, so they move to the Matrox back end. The environment's GL state stays.

### `src/dgl/context.c` (673 lines)

| Today | Becomes |
|---|---|
| `dglInit`'s card part: `mga_map`, `mga_probe_vram`, `mga.vram_bytes`, `mga.fb_size`, `vbe_set_mode`, `vbe_set_zoom`, the VRAM layout (`front_off`, `back_off`, `z_off`, `heap_off`), `engine_init`, `engine_set_target`, `engine_fill`, `engine_fill_depth`, `engine_sync`, `dac_set_ramp`, `mga_fit_name`, `mga_mode_plan` | `open` |
| `init_glos` | `open_glos` |
| `swap_buffers`' card part: `vbe_set_display_start` (`show_start`), `present` (`engine_present`, `mga_surface`: scaled modes), `engine_vsync_wait`; `drain_with_hook` (`engine_idle`, `mga_mmio`) | `swap`; `present_front`; `finish` |
| `set_target`, `dgl_retarget`, `dgl_color_off`, `mga_target` | `draw_buffer`, and the back end's own |
| `setup_stats`, `MGA_PROF`'s card stages; `prof_micro`'s timed FIFO read (`MGA_RD8`) | `stats`, and the Matrox back end's profiling |
| `dglShutdown` | `close` |
| `prof_micro`'s `mga_ifloor`, `sys_time_us`, the wait hook, `dgl_yield_maybe` | Platform and GL layer: stays |

`dgl_context` keeps what is GL's: size, double buffering, depth bits, vsync, the draw and read buffer. Its VRAM
offsets and the scaled and zoomed display's fields move to the Matrox back end.

### `src/dgl/device.c` (251 lines)

| Today | Becomes |
|---|---|
| `dgl_discover`: `mga_find`, `mga_detect_emulator`, `MGA_FAMILY_G100` | `probe` |
| The mode list: `vbe_enumerate`, `vbe_all`, `vbe_mode`, `vbe_total_memory`, `mga_vbe_mode`, `mga_plan_from_list`, `MGA_PLAN_*`, `MGA_FIT_*`, `mga_pow2_pitch`, `dgl_pitch_for`, `dgl_known_vram`, `dgl_note_vram`, `vram_bytes` | `modes` (the Matrox rules: pitches, VRAM fits, scaled and zoomed modes) |
| `dglGetDeviceInfo`: `mga.name`, `device_id`, `revision`, `fb_phys`, `mmio_phys`, `iload_phys`, `fifo_depth`, `vram_bytes`, `engine_present` | `device_info` |

### `src/dgl/glos.c` (305 lines)

- **Today's GLOS calls** (API 2.0 since 2026-11-12: `glos_win_create`, `glos_gpu`, `glos_gpu_share`, `mga_mmio`, `mga_fb`, `vram_bytes`,
  `mga_chip_caps`, `MGA_FAMILY_*`, `engine_resync`, GLOS's VRAM blocks) are the Matrox back end's GLOS path, in
  `open_glos`, `swap` and the lock.
- **What is GLOS's and not the card's stays in the GL layer:**
  - asking whether GLOS wants the program in a window (`dgl_glos_want`, `DGL_FULLSCREEN`);
  - the window's modes (`dgl_glos_modes`).
- **The software back end's GLOS path is new:** API 2.0's DRAW SOFT (GLOS `docs/v1/api-2.md`), a window's pixels.
- **When the moves happen:**
  - GLOS's phase B moves this file's calls to API 2.0 at the same time;
  - doing B1 first gives that move one place to change (the plan's order).

### `src/gl/readpix.c` and `src/dgl/snap.c`

- **`glReadPixels`:** reads RGB565 through `mga_fb` after `dgl_sync`. It becomes `read`, which gives RGBA8; the GL
  layer then packs the program's format and alignment.
- **`glDrawBuffer` and `glReadBuffer`:** stay GL's, calling `draw_buffer`.
- **`snap.c`'s `dglSnapshot`:** reads through `read` too. Its PPM writing stays.
- **`copytex.c`:** reads through `glReadPixels` already, so it needs no change.

### `src/dgl/crash.c` and `src/dgl/ftrace.c`

- **The card's lines move to `crash`:**
  - the WARP's state (`warp_tris`, `warp_failures`, `warp_seqs`, `warp_seqs_t2`, `warp_ring_mode`, `warp_ring_kb`,
    `warp_dma_kicks`, `warp_wc_status`);
  - the engine's (`engine_timeouts`, `engine_resets`, `engine_fence_stuck`);
  - the MMIO trace (`mga_trace_dump`, `MGA_TRACE_MMIO`).
- **The teardown** (`engine_reset`, `warp_stop`, `vbe_set_text_mode`) moves to `close`.
- **The fault and exit hooks** (`sys_hook_faults`, `sys_hook_exit`, `sys_time_backs`) are platform.
- **`ftrace.c`'s per-frame counters** (`engine_*`, `warp_tris`, `setup_stats`) come from `stats`.

### The rest

| File | HAL names | Becomes |
|---|---|---|
| `src/gl/get.c` | `mga.name`, `mga.max_tex_size`, `mga.has_dual_tex`; colour bits 5/6/5, depth bits from `z_off` | `caps` |
| `src/gl/ext.c` | `mga.has_dual_tex` (`dgl_texture_units`) | `caps` |
| `src/gl/gl_state.h` | `mga/prof.h`, `MGA_DJGPP`, `FPU_ENTER` | Platform |
| `src/dgl/dgl.h` | `mga/hal.h`, `mga_mode_plan` in `dgl_context` | The plan moves to the Matrox back end; `dgl.h` includes the platform headers only |
| `src/dgl/log.c` | `serial_init`, `serial_enabled`, `serial_puts` | Platform |
| `src/gl/combine.c` | (TEXCTL in a comment) | With `dgl_stage_word`, to the Matrox back end |

After B1, a grep of `src/gl` and `src/dgl` for `mga/` finds only platform headers, which is B1's check beside the
pixels.

## Choosing a back end

- **`DGL_DEVICE`:**
  - `mga`, `soft`, later `tnt2`;
  - unset: the first whose `probe` succeeds, in the order mga, (tnt2, rage128), soft.
- **Under GLOS:**
  - the Matrox back end when GLOS gives the program the GPU (API 2.0's GPU);
  - otherwise the software back end in its window.
- **`dglInit`:**
  - logs the choice (`DGL-DEVICE soft`);
  - refuses only when no back end opens (the software one always can, given memory and a VBE mode or a GLOS window).
- **The public API stays source- and binary-compatible:**
  - `DGLConfig.color_bits` takes 8, 16 or 32 where the back end has them (the Matrox back end stays 16);
  - `DGLDeviceInfo` keeps its fields (the software back end gives `chip_name` "Software" and zeros for the card's
    addresses), and gains `backend` at its end;
  - `DGL_API_VERSION` becomes 0x0105.

## B1's checks

- **Pixels:** pixel for pixel the same: DOS-GL's conformance on the G200, G400 and G450 in Loop A; the games' frames
  (ClassiCube, GLQuake, Quake 2, Half-Life); GLOS's windowed suites.
- **Speed:** DOSBench's DOS-GL timings within noise.
  - The hot path gains no indirection: `vertex.c` already calls the sink through pointers, and `emit.c`'s inner
    functions stay static in the back end.
  - `begin`, `clear` and `tex_ready` become calls through the table, a few per draw.
- **The bench:** bench-g400 by the usual checks; the P4 (the silicon tier) once it is set up.
- **The grep above:** no Matrox header outside the back end.

## Settled at the owner's review (2026-11-06)

1. **The seam for drawing is clip space,** as `dgl_sink` is today:
   - B1 changes no pixel by construction, because the Matrox clipping, projection and culling move as they are;
   - each back end projects to its own precision (the Matrox setup's fixed point; the software rasteriser's
     sub-pixel steps), and clips to its own guard band;
   - the Matrox fast path keeps its own transform.

   The shared clipper and helpers keep the duplication small. `docs/backends.md`'s table is amended to match.
2. **Stencil is in the software renderer from B2's start:** 8 bits, beside the depth buffer. What that brings to the
   interface and the GL layer is in [Stencil in B2](#stencil-in-b2).

## Stencil in B2

- **The program asks:** `DGLConfig` gains `stencil_bits` at its end (0: none, as today; 8). Programs link
  `libGL.a`, so this is a source-compatible change: a zeroed `DGLConfig` asks for none.
  - The SDL3 bridge passes `SDL_GL_STENCIL_SIZE` through.
  - Quake 2 and PrBoom-plus then find stencil bits and use them, as they do on other GLs.
- **The back end says:** `caps` reports the stencil bits it gave: 8 on the software back end, 0 on the Matrox one.
  The GL layer stops treating stencil as "always passes" only where `caps` has bits.
- **The GL layer:**
  - `glGet(GL_STENCIL_BITS)` comes from `caps`;
  - `glClear(GL_STENCIL_BUFFER_BIT)` reaches the back end's `clear` with `clear_stencil`;
  - the stencil state (`dgl_gl`'s `stencil_*`, already tracked) joins the raster dirty group the back end
    validates.
- **The software back end:**
  - a byte a pixel in its own buffer, beside 16- or 32-bit depth;
  - the test and the three operations in the per-pixel loop, taken out of the loop entirely (a separate inner
    loop) when the test is off, so programs without stencil pay nothing.
- **Tests:**
  - conformance tests for stencil, compared with OSMesa as the others are;
  - Quake 2's shadows and PrBoom-plus's missing-texture fix as games' frames on the software back end.
- **The Matrox back end:** stays at 0 bits; whether the G400's hardware can have stencil is a separate question
  (the HAL has none today).
