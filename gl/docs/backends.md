# DOS-GL with more than one back end: the software renderer first, a plan

**Status (2026-11-13): plan v1, approved by the owner. B0 written and reviewed (`docs/backend-interface.md`); the
merge into RetroGPU has landed (2026-11-08). B1 is done (2026-11-14, `docs/b1.md`): the Matrox code behind the
device level (`hal/src/rg`) and GL's drawing back end (`src/backend/mga`), pixel and register identical. Next, by
the owner's order, the ViRGE/DX's device (`docs/s3.md` V3), then B2. 2026-11-12: the S3 ViRGE/DX added to the order of the other cards, first (see the end). 2026-11-13: B1 to B5
built by the DOS-GL session (below).**

The owner's decision (2026-11-06), from GLOS's v1 route (GLOS `docs/v1-route.md`): **DOS-GL gains a software
renderer**, so that DOS-GL programs run on any graphics card. GLOS v1 needs it for two things:
- its screensavers (a starfield, pipes, a 3D maze, after Windows 98's OpenGL ones) on every PC;
- windowed DOS-GL apps under GLOS on any VBE card.

It also gives DOS-GL the shape the other vendors' cards need. The owner's order is the S3 ViRGE/DX first (added
2026-11-12, below), then the Riva TNT2, then ATI's Rage 128 Pro, then perhaps the Radeon 7000 VE. The owner chose to give it a plan of its own, now: designed for
those back ends too, and built alongside GLOS v1's phases B and C, so that it is ready for GLOS's phase D.

**This reverses two of DOS-GL's own decisions.** The PRD amendment is part of this plan (step B5):
- D4 ("no software fallback") and the non-goal "Software rasteriser fallback: No";
- the non-goal "Other vendors": the software renderer comes first, then the ViRGE/DX, the TNT2 and the rest, each
  with its own plan.

## Where DOS-GL stands

- **The GL layer reaches the Matrox hardware directly.** `src/gl` and `src/dgl` include the HAL's Matrox headers
  (`mga/setup.h`, `mga/tex.h`, `mga/regs_mga.h`, `mga/warp.h`). They:
  - validate GL state into Matrox registers (DWGCTL, ALPHACTRL, MACCESS, FOGCOL, PLNWT);
  - lay textures out in the card's formats;
  - hand triangles to the HAL's setup.

  Today's references: emit.c 44, context.c 30, texture.c 18, device.c 13, and fewer in crash.c, glos.c, ftrace.c,
  readpix.c and snap.c.
- **`dglInit` refuses to start without a Matrox card** (D4).
- **Conformance (D16)** compares each test's DOS render with the same test built on the host against Mesa's OSMesa,
  so the references don't depend on the card. A software renderer is judged the same way.
- **DOS-GL is RetroGPU's `gl/`** since 2026-11-08 (the owner's choice: one repository for the HAL, GL and Glide).
  B1 works here, and its device level sits beside the HAL at RetroGPU's root (B0, the owner's answer of
  2026-11-09).

## The design: a back-end interface

The GL layer keeps everything that is GL: state, matrices, lighting, vertex arrays, display lists, clipping,
texture objects and their GL formats. Below one interface, a back end does what is the card's:

| Group | What the back end does |
|---|---|
| **Capabilities** | Its name (`glGetString(GL_RENDERER)`); texture units, sizes and formats; depth and stencil; colour formats; what it does in hardware (dual texture, fog, blend modes) |
| **Surfaces** | Colour and depth buffers: full-screen (VBE or a native mode), or a GLOS window's pixels; resize; present (swap, or copy to a window) |
| **State** | Blend, depth test and write, alpha test, fog, scissor, colour mask, shading, texture environment and combiners, as a validated block, not registers |
| **Textures** | Allocate, upload (sub-images too), free; its own memory and formats (VRAM for a card, system memory for software) |
| **Drawing** | Triangles in clip space, as DOS-GL's sink has them today: each back end clips (with a shared clipper and its own guard band) and projects to its own precision (B0, settled at the review); clear; finish and flush |
| **Reading** | Read pixels; snapshots and crash dumps (`snap.c`, `crash.c`) |
| **Selection** | Found and chosen at `dglInit`: `DGL_DEVICE=mga` / `soft` / another card's (`s3`, `nvidia`, ...: docs/families.md), or the first that works |

Matrox-only features stay reachable through capabilities, not as the GL layer's knowledge of registers. These
include the WARP, AGP, dual texture, the HAL's 2D engine and GLOS's GPU lock. Three settle the interface's details:
- **B1:** moving the Matrox code behind it.
- **B2:** the software renderer.
- **The ViRGE/DX's plan, later:** the first card after the Matrox ones (the owner's order, 2026-11-12), so it checks
  the interface fits a second card before that card's work starts; the TNT2's plan checks it again.

## The steps

- **B0, the interface in detail (a document):** every call the GL layer makes into Matrox code today, listed, and
  the interface's calls each maps to. Reviewed with the owner before B1.
- **B1, the Matrox code behind the interface, with nothing changed:**
  - `gl/src/backend/mga/` and the Matrox device beside the HAL (B0's two levels): the register validation, the texture layouts, the
    triangle hand-off, the surfaces and present.
  - **The test: pixel for pixel the same.** DOS-GL's conformance on the G200, G400 and G450 in Loop A; the games
    (ClassiCube, GLQuake, Quake 2, Half-Life); GLOS's windowed suites; DOSBench's DOS-GL timings within noise.
  - The bench (bench-g400) by the usual checks.
- **B2, the software renderer** (`src/backend/soft/`, its core shared with Glide: the owner's answer of
  2026-11-09, below; its own plan is `docs/b2.md`):
  - **Rasterising:** a half-space or scanline rasteriser in fixed point, with sub-pixel precision, top-left fill
    rule and perspective-correct attributes.
  - **Textures:** nearest and bilinear, mipmaps, the GL 1.1 environments (replace, modulate, decal, blend), and the
    multitexture DOS-GL already offers (two units).
  - **Per-pixel work:** depth (16 bits, 32 where asked), alpha test, blend, fog (per vertex and per pixel as GL
    allows), scissor, colour mask; 8-bit stencil (the owner's answer at B0's review).
  - **Colour formats:** 16 bits (RGB565, GLOS's windowed format), 32 bits, and 8 bits with a fixed palette, for
    VBE cards whose useful modes are 8-bit (the owner's answer).
  - **Speed:**
    - MMX inner loops from the first version, on the CPUs that have it (Pentium MMX, Pentium II and III; the
      owner's answer);
    - plain loops beside them for the rest, kept correct on a 486.
  - **The CPU floor, per program:**
    - GLOS's screensavers at modest sizes on a 486DX2 or better;
    - games at 320x200 on a Pentium II: a goal, tested and tuned (the owner's answer);
    - stated in GLOS's app plans (GLOS's per-app minimum).
- **B3, where it draws:**
  - **Full screen:** VBE 2.0 linear framebuffers, or banked ones.
  - **A GLOS window:** the window's pixels (GLOS API 2.0's call for them), so windowed DOS-GL needs no Matrox card.
  - `dglInit` no longer refuses a PC without a Matrox card: it takes the software renderer.
  - **Done first, the GLOS window (2026-11-18, the owner: "B3 first", for GLOS's screensavers):** the memory device
    (`hal/src/rg/mem.c`) is the window device of any GLOS desktop the Matrox device can't draw in (another card,
    or 8 or 32 bits a pixel). The program becomes a GLOS app with a window of the context's size. The software
    renderer draws into system memory, and each swap copies the front buffer into the window with
    `GLOS_DRAW_BLIT`, which converts it to the screen's format. 8-bit contexts give their RGB 3-3-2 palette. The
    Matrox window keeps its place on a Matrox card's 16-bit desktop. `DGL_DEVICE=mem` asks for the software
    window there too, for tests. A program GLOS doesn't take as an app (a session's) still goes full-screen on the
    hardware. `dglGlosHints` (API 1.6) applies to both windows. **Only with a desktop on the screen**
    (`GLOS_MACHINE_DESKTOP`, 2026-11-19): GLOS answers with no desktop up too (its mixer, its network), and B3 at
    first took any answer for a desktop, so under GLOS 6619e13 with no `glos display on` every full-screen
    program became an app with a window nobody saw (Echoes: "DOS-GL on Software" instead of the G200). A GLOS
    that doesn't set the bit gives no software windows.
  - **The present path (2026-12-12, the windowed-GL plan "the app presents its own frames", W1; GLOS's
    `docs/v1/glwin-api.md`, API 2.28):** the program draws with its card's engine into blocks of VRAM GLOS lends it
    (front, back, depth, the texture heap, in the desktop's format: 565 at 16 bits, x888 at 32), and each swap copies
    the finished frame into the desktop's screen with the card's 2D engine, through the window's visible rectangles.
    `hal/src/rg/glwin.c` does it for any device:
    - **before the window's device is picked** (its `window_ok`): VERSION lists DRAW 12 and 13 and sets
      `GLOS_MACHINE_GPUWIN`, `DRAW_GPU` asked for the present path (`gpuwin` 1 in the request; the Matrox compositor's
      passes 0 and never claims the card) answers `gpuwin` 1, and the desktop's format and the chip are ones the device
      draws. A "no" is known there, so DOS-GL takes the software window (or the Matrox's compositor window), with one
      `DGL-WARN GLWIN` line saying why;
    - **at each swap:** the frame drained, `DRAW_PRESENT_BEGIN`, the device's copies (`rg_win_hooks.present_copy`,
      `hal/src/rg/win_*.c`) and its fence, `DRAW_PRESENT_END` naming the block just presented (GLOS's source for
      exposes), then the device's flip, which ends quiet (the engine free for GLOS's desktop between frames).
      Nothing else between BEGIN and END. A covered window copies nothing. BEGIN never waits: with GLOS on the
      screen or another present open it says `GLOS_E_REFUSED`, and the next frame asks again. The rectangles' buffer
      holds GLOS's most, 256, from the start (`GLOS_E_ROOM` still gets one bigger retry). After a covered window, a
      refusal, too many rectangles or any other refused BEGIN (`GLOS_E_NO_GPU` once the desktop's depth changed:
      rendering goes on), END outside a present names the front block and GLOS fills the window from it, on every
      card. The GPU lock's `lost`
      resynchronises the device before BEGIN. A refusal after `DRAW_GPU` said yes gives the card back
      (`DRAW_GPU_UNLOCK` with `GLOS_GPU_RELEASE`).
    - **On the Matrox, opt-in:** `DGL_GLWIN=present` (`hal/src/rg/mga_glwin.c`), on 16- and 32-bit desktops. The
      compositor's window (`DRAW_WINVRAM`, `hal/src/rg/mga_glos.c`) stays the default and the fallback. The other
      cards follow at W2-W6 (their attached opens); until then their windows stay software ones.
    - **W1b, the engine the program's (GLOS 2.29):** where DRAW_GPU answers `engine` = `GLOS_GPU_ENGINE_OWNED` (GLOS
      draws its desktop with the CPU while the program holds the card, and takes the engine only for sessions, mode
      sets, kills and `glos shot`, settling it first: `hal/src/rg/settle.c`, its Matrox branch `settle_mga.c`, waits for
      the program's DMA ring and suspends its WARPs), the Matrox window sets triangles up with the WARP and its DMA ring as full screen
      (`rg_mga_cpu_setup` 0), drained before each `DRAW_PRESENT_BEGIN`, its pipes forgotten when `lost` moves. An
      older GLOS answers 0: W1's window, set up by the CPU, as the compositor's always is. `DGL_WARP=0` gives the CPU's
      set-up in either. Not on a G450 or G550: the WARP's loads soft-reset the engine, and their memory then needs a
      set-up by PCI config cycles (GLOS's bus in a window), so their windows keep the CPU's set-up until GLOS resets
      the engine for the program.
    - Tested on the host against a fake GLOS (`tests/unit/test_glwin.c`); Loop A waits for GLOS's side of the calls.
  - **Then full screen, the VBE device (2026-11-18, `hal/src/rg/vbe_soft.c`):** the software renderer on any card
    with a VBE 1.2 or later BIOS. Its buffers are system memory (`rg_sb_open`, shared with the memory device).
    Each swap copies the front buffer to the screen, through the linear framebuffer when the mode has one (VBE
    2.0), else through window A in its granularity's steps (`vbe_set_bank`). 8-bit contexts set the DAC to their
    3-3-2 colours. `dglInit` takes it by name (`DGL_DEVICE=vbe`), or when no card DOS-GL draws on is found, or the
    one found has no back end of its own (the ViRGE/DX's came with V4). `DGL_VBE_BANKED=1` uses the window even
    where there is a linear framebuffer (a test of the banked path). `DGL_COLOR_BITS` overrides the context's depth.
  - **Tested in 86Box:** DOS-GL's conformance, all 35 tests run and passed (t33 and t34's stencil included):
    - on the S3 Trio64 (`CARD=vbe`, VBE 2.0) at 16 bits through its linear framebuffer, at 16 bits through the
      window, and at 32 and 8 bits (`BPP=`);
    - on the ViRGE/DX (`CARD=virge`, whose BIOS is VBE 1.2: the window only).

    `tools/conform/run.py` judges these cards as the software renderer (`SOFT_DOS`), and `--bpp` sets the DOS
    programs' depth (`CT_BPP`). Screenshots of the screen itself (TEXCUBE) show the same pictures at every depth
    and through both paths. The bench tier (bench C's Cirrus, the P3's TNT2) is still owed.
  - <a id="why-software"></a>**Why software (2026-12-20, `hal/src/rg/softwhy.c`):** the software renderer is the
    designed fallback and stays so, but its choice said nothing: a program in a windowed GLOS machine (which GLOS
    gives no card: the card's PCI functions hidden, a virtual VBE BIOS, until the machine is full screen) drew in its
    software window at a crawl, its `DGL-` lines on the machine's own COM1, and on a slow PC it looked like a hang.
    Now, once a run, as the VBE device opens (before its mode set), the memory device opens full screen, or its GLOS
    window has opened, one `DGL-WARN` line says why, in the log (COM1, `DGL_LOG`) and the same line on stderr, the
    DOS console. The first that holds:

    | Facts | The line |
    |---|---|
    | `DGL_DEVICE=vbe` or `mem` | `DGL-WARN software renderer: DGL_DEVICE=vbe asked for it` (`mem` full screen: `... (in memory: nothing shown)`) |
    | GLOS runs the program in a machine | `DGL-WARN in a GLOS machine, no 3D card: GLOS gives the card only full screen (screen = full in the program's profile, or Alt+Enter first); software renderer` |
    | A GLOS window otherwise | `DGL-WARN in a GLOS window: GLOS gives no GL window on the card here (display card 1002:7187); software renderer` (`DGL-WARN GLWIN` lines before it say why, where a card's window was refused) |
    | Otherwise | `DGL-WARN no supported 3D card found (display card 5333:8901); software renderer` |

    The display card is the first display controller (class 03h) seen: in GLOS's own PCI list under GLOS (SYS STAT's
    `GLOS_STAT_PCI`: an app's port reads trap there), by the configuration ports otherwise; the part in brackets
    left out when there is none.
    - **In a machine:** GLOS's `VERSION` has no bit for it (and a machine's `GLOS_MACHINE_GPUWIN` is always off);
      SYS STAT's `GLOS_STAT_SYSTEM` names the machine the asking program runs in (`machine`, API 2.22; 0 the system
      VM; a GLOS before 2.22 ends the structure before the field: no machine said). Any program may ask, a
      machine's too. GLOS is asked only where its DPMI entry was found (`rg_glos_present`): a call through an entry
      that isn't there crashes plain DOS.
    - **stderr:** DOS-GL wrote nothing there before; the line goes before anything is drawn (the VBE device's mode
      set clears the text screen; a GLOS window leaves the console as it is). `DGL_QUIET=1` keeps it off the
      console (a program's own text screen, a batch file's output), the log's line staying.
    - **A window GLOS shows nothing of:** the memory device's window whose first frame GLOS refused
      (`GLOS_DRAW_BLIT`, which GLOS refuses only for its arguments or its handle, so every later frame would be) is
      no window: the open fails ("GLOS showed nothing of the WxH window (it refused its first frame's DRAW_BLIT)")
      rather than drawing frames nobody sees.
    - **Layout:** cold, and no program's `.data` or `.bss` moved. `softwhy.c` is built apart (`DGL_APART`: its code
      after all other code, its buffers on the stack); its one word of state is the last thing in `.data` (DJGPP's
      linker script puts `*(.gnu.linkonce.d*)` after the EH frame, before `edata`), where among the `.bss.*`
      sections it moved every one after it, the ViRGE back end's state among them, by 4 bytes. The VBE and memory
      devices' tables point at cold wrappers that call the opens as they were by their addresses (`vbe_soft.o`'s
      and `mem.o`'s `.text` byte for byte as before, but the tables' pointers). The 2,000 bytes they add to the cold
      code are agp.c's, built for size since (`-Os`: it runs once, at an open; 6,528 bytes to 4,528), so the cold
      code ends where it did. Against main f0ee513, linked: every conformance and example program, QDOSDGL, Q2DGL,
      FWHEEL, ECHOES and PRBOOMP with `etext`, `.data` and `.bss` where they were, no code symbol before the cold
      code moved, and in the games no data symbol either (only `edata`, 24 or 28 bytes on, inside the 512-byte
      round-up). In the test programs, which don't use `stderr` themselves, libc's `stderr.o` is now taken a pass
      earlier: 32 of libc's own data symbols (its stdio, ctype and locale tables) 32 bytes on.
    - **Tested:** `tests/unit/test_softwhy.c` (each reason from its facts; gathered against a fake GLOS present or
      absent: no call without GLOS, its machine, a GLOS before 2.22, its PCI list with bigger, too small or too many
      records, SYS STAT refused; once a run; `DGL_QUIET`), and in 86Box on the S3 Trio64 (`CARD=vbe`): t01, t16
      and t32 passed as before, each log with the line once (no supported card: the Trio64 isn't one DOS-GL draws
      on); T01 with `DGL_DEVICE=mem` (no mode set) left its line on the DOS console's screen. The software
      conformance (host, 8, 16 and 32 bits) unchanged: the rig's devices say nothing.
- **B4, tests, in three tiers** (the owner's choice, 2026-11-06: 86Box's speed must not make suites hours long):
  - **Tier 1, the host, on every change:**
    - DOS-GL's GL layer and the software renderer built for Linux (32-bit, its MMX loops included), drawing into
      memory;
    - each conformance test compared with its OSMesa reference (D16), with the same tolerances, at 8, 16 and 32 bits,
      with and without MMX;
    - natively, in seconds. Most of the renderer's testing happens here.
  - **Tier 2, 86Box, a short smoke:**
    - a few conformance tests at one depth on the S3 card (VBE full screen), the GLOS window path, one game's first
      frames;
    - enough to show the DOS side and GLOS's windows reach the screen;
    - unattended, minutes.
  - **Tier 3, the Pentium 4 bench (G450), the silicon tier:**
    - the full conformance matrix on the software renderer (`DGL_DEVICE=soft`) and on the G450 (`mga`);
    - the games' timings, which set the CPU floors;
    - before merges and in batches, through the Loop B tools over SSH;
    - power-cycled by a network-switched plug, so it runs unattended.
  - **The Matrox back end (B1):** still pixel-identical in tier 2 on the G200, G400 and G450, as today, and on
    bench-g400.
- **B5, the docs:** the PRD amended (D4 and the two non-goals, with a new decision for back ends), the porting and
  testing guides, the release notes.

## Order and coordination

- **In RetroGPU:** the merge has landed (2026-11-08), so B1 moves files across the GL layer there.
- **Who and when:** the DOS-GL session (RetroGPU's, which also builds the ViRGE/DX's layer), B1 to B5, from
  2026-11-13 (the owner's answers below). GLOS's phase B moved `src/dgl/glos.c` to API 2.0 first (step 14); B1
  moves it behind the back end. GLOS's screensavers on cards other than Matrox (its phase D) wait for B2 and B3,
  so the software renderer is wanted by GLOS's phase D.
- **With GLOS's session:** its gate suites check B1 (`docs/b1.md`); it runs full gates on devserver several times
  a day from one checkout there, so a B1 gate run is agreed with it first, and it is told when B1 lands on main
  (its gates build against RetroGPU's main).
- **Merges and pushes** in RetroGPU with the owner's approval, each after the full regression (B1:
  pixel-identical on every card).

## The owner's answers (2026-11-13)

1. **Who:** the DOS-GL session takes B1 over from GLOS v1's session (the owner, to this session: "suggest that you
   take over B1 to the other session unless they have any reasonable rejections"; GLOS's session had none), and
   B2 to B5 with it (the owner, to GLOS's session: "The DOS-GL session carries on").

## The owner's answers (2026-11-09)

1. **Who and when:** GLOS v1's session, after GLOS's phase B (since moved to the DOS-GL session: 2026-11-13, above).
2. **One rasteriser core for GL and Glide.** Its state covers GL's environments and Glide's combiners, fog table,
   chroma key and W-buffer. GL's back end comes first and Glide's next, both on B0's two levels. A full software
   Glide and GL lets 3D games run on the CPU alone, on a PC with no card RetroGPU drives. A Haswell-class CPU's
   single core with SSE2 should play the 1997-2000 games at 640x480.
3. **Rendering in screen tiles,** so other cores can be used later. Multi-core isn't in GLOS v1.

## The owner's answers (2026-11-06)

1. **Games run on the software renderer: a goal.** ClassiCube and Quake at 320x200 on a Pentium II, tested in Loop A
   on the S3 card.
2. **8 bits too:** a fixed palette for VBE cards with only 8-bit modes, beside 16 and 32 bits.
3. **MMX from the start,** with plain loops for other CPUs.
4. **The plan approved as it stands.** Merges and pushes stay with the owner's approval.

B0's review (2026-11-06): the back-end interface in clip space; stencil (8 bits) in the software renderer from B2's
start. B0 is `docs/backend-interface.md`.

## The S3 ViRGE/DX, first of the other cards (the owner's addition, 2026-11-12)

The ViRGE/DX (S3 86C375) goes into the 486DX4 bench (bench C: PCI, 8 MB of RAM, GLOS from its setup floppy), with
4 MB of video memory. The owner's answers:
- **Order:** first of the other cards, after the software renderer (B1-B5) and before the Riva TNT2. 86Box emulates
  its 3D engine, so it can be built and tested in Loop A as well as on the bench, and it is the cheapest check that
  the back-end interface fits a second card.
- **Scope:** DOS-GL's drawing back end on its 3D engine; GLOS's desktop on its 2D engine through RetroGPU's device
  level; and Glide on it too, accepting that the effects the chip cannot blend are missing from the games.

**What the chip has,** read from 86Box's model (`src/video/vid_s3_virge.c`, `virge375_pci`); S3's 86C375 data book
and the bench check it before the work starts:
- **3D:** drawn into 15-bit (RGB555) or 24-bit colour, not RGB565; 16-bit Z with all eight compare functions;
  Gouraud shading; textures in ARGB8888, ARGB4444 and ARGB1555, perspective-correct, bilinear, with mipmaps; texture
  modes decal, modulate and reflection. The CPU computes each triangle's slopes and gradients, as with the Matrox
  cards' setup today.
- **Blending:** one mode, source alpha (from the texture or the vertex). Fog blends towards one colour by the
  vertex's alpha, so not together with blending. No stencil.
- **2D:** blits, fills, lines, colour expansion and a hardware cursor.

**What follows:**
- **GL:** draws whose state the chip can do go to it; the rest to the software renderer into the same buffers, which
  reads video memory back over PCI and so is slow on a 486. Programs that draw only what the chip can stay fast:
  Gouraud and textured scenes, alpha-blended HUDs, GLOS's screensavers. Quake's lightmaps (a multiplying blend) are
  beyond the chip. Its 16-bit colour is RGB555, so the back end converts where DOS-GL or GLOS windows use RGB565.
- **GLOS:** the desktop's blits, fills and cursor on the 2D engine through the device; modes and the framebuffer
  through VBE as on any card.
- **Glide:** through the device and a Glide drawing back end; the combine and blend states the chip cannot do are
  approximated or dropped, listed per game, as the G100's approximations were.
- **Memory:** 640x480 with double buffering and a 16-bit Z buffer takes about 1.8 MB of the 4 MB, leaving about
  2.2 MB for textures.

**Tests:** Loop A gets a ViRGE/DX card (86Box's `virge375_pci`; its BIOS folder, `video/s3virge`, joins the
sparse ROM set), and bench C is its silicon tier. The ViRGE/DX gets its own plan before its work starts, as the
TNT2 will: the references and their licences (the data book, the open drivers of the time), 86Box's model against
the bench, and the PRD amendments (DOS-GL's other-vendor non-goal, and the Glide runtime's Matrox-only scope).

**As built (V4, 2026-12-15; `docs/s3.md`):** the owner's answers of 2026-12-14 changed "What follows" for GL: no
draw goes to the software renderer (on a 486 it reads video memory back at 6-8 MB/s); what the chip can't do is
approximated and listed, each said once as `DGL-WARN virge: ...` and in `gl/src/backend/s3/backend.c`'s head.
- **The back end** (`gl/src/backend/s3/`, selected after the Matrox cards when the ViRGE/DX or the Trio3D is the
  primary VGA card): its own copy of the CPU front half; every primitive cut exactly to the target in window space
  (the engine's coordinates are unsigned, its clip the whole target); colour fitted to RGB555 by the table's
  `draws_555`; textures ARGB1555 or ARGB4444 in square slots up to 512; clears by the 2D engine.
- **Approximated:** other blends than source alpha at 50% (`DGL_VIRGE_BLEND=skip`), (SRC_ALPHA, ONE) by the alpha
  blend; Quake's lightmap pairs by a black copy with alpha 1 - L (exact for grey lightmaps, the luminance for
  coloured ones); the alpha test by keyed copies; GL_BLEND and GL_ADD environments by copies and REFLECTION; RGBA
  DECAL in two passes; clamping by cuts; the chip's own dither on every 3D pixel; no trilinear filter, no stencil.
- **Conformance:** the manifest's `s3` class, each approximated frame's measured fraction with its `_why`. On
  bench C's ViRGE/DX in GLOS machines 53 of 53 run tests pass (t76's alpha0 excused: the chip's dither), 32 skip by
  capability, every frame within 0.002 of 86Box's.
- **Not in V4:** windowed GL on a ViRGE desktop (full screen only); the Trio3D's run on bench A (VR4, later).
