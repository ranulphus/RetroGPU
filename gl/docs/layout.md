# libGL's cold region: a fixed size, so rarely-run code grows without moving a program

The owner's plan of 2026-12-24: a program's speed moves with its layout alone (GLQuake by 1-3% when .data moved a
512-byte step), and every new piece of DOS-GL's run-once code moved every program's .data and .bss. Since W5 a hand-set
pad, `RG_COLD_RESERVE` in `hal/src/rg/glwin.c`, took the growth, each change paying for itself in bytes (7,748 were
left after W3, about one window device). This replaces it: libGL's cold region is a fixed size, set in `gl/Makefile`,
and its build pads it there. A change in cold code or data moves no hot code, no .data, no .bss, no stack or heap, in
any program that links `dglInit`, up to the caps; going over one fails the build.

## How DJGPP lays a program out

binutils 2.30's built-in script, `i386go32.x` (no program passes `-T`):

- **.text:** every object's `.text`, then every `.text.*`, `.gnu.linkonce.t*`, `.const*`, **`.ro*`**,
  `.gnu.linkonce.r*`; `etext`; then the next 512-byte boundary. libGL's cold code is in `.ro*` (MGA_COLD and DGL_COLD
  functions in `.rodata.dgl_cold`, their data in `.rodata.dgl_cold_data`, DGL_APART's renamed code in
  `.rodata.dgl_apart_*`), so it lies after all the hot code.
- **.data** starts at that boundary: the constructors, every `.data`, then **`.data.*`** and **`.bss.*`** (the apart
  objects' renamed data, MGA_COLD_BSS, `-fdata-sections`' statics), the EH frame, **`.gnu.linkonce.d*`** (softwhy.c's
  word, the window devices' pointers); `edata`; the next 512-byte boundary.
- **.bss** follows, then `end`; crt0 puts the stack and the heap after `end`. The stub loads those three sections into
  one DPMI block.

Within each pattern the sections come in link order, object by object, and an archive's members in the order the
linker takes them: in passes over the archive's index, each pass taking, in member order, the members whose symbols
are wanted by then. libGL's members are taken together, so libGL's sections in each of the four patterns above are one
contiguous run.

## The runs and the pad

| Run | libGL's sections | Alignment | e6fbe6c's total | Cap (`gl/Makefile`) |
|---|---|---|---|---|
| `.ro*` | the cold code and its data, the apart code (`DGL_COLD_RO`) | 4 | 105,292 (`RG_COLD_RESERVE`'s 7,760 among them) | 162,636 |
| `.data.*` | the apart objects' data (`DGL_COLD_DATA`) | 4 | 16 | 4,112 |
| `.bss.*` | MGA_COLD_BSS, `-fdata-sections`' statics (`DGL_COLD_BSS`) | 4 | 1,772 | 5,868 |
| `.gnu.linkonce.d*` | three words at .data's end (`DGL_COLD_LNKD`) | 16 | 48 | 48 |

Every one of libGL's sections in a run has the run's alignment (BFD's COFF gives `.gnu.linkonce.d*` 16 by its name,
every other name 4) and a size that is a multiple of it, so libGL's part of a run is exactly the sum of its sections,
whatever their order. **`tools/coldpad.py`** sums each run over every object of the library and writes
`build/gen/coldpad.s`: one pad section for each run, of the cap less the sum, assembled into `coldpad.o`, the
archive's last member. Its report, `build/gen/coldpad.txt`, gives each run's cap, sum, pad and headroom and every
object's bytes in each.

- **The anchor table:** the `.ro*` pad begins with one word for each object that has a section in any run (56 of them:
  a global each defines), so a program that links the pad links every such object, and libGL's part of each run is
  its cap. Without it a program that never links an object (TEXCUBE and `get.o`) would see the pad shrink when that
  object grows.
- **The pad's reference:** a word in `src/dgl/glos.c`'s cold data, which every program that calls `dglInit` links
  (`dgl_glos_want`). It is in gl/src, not the HAL: GLOS's kernel builds HAL files and has no pad.
- **Where the pad lies:** the reference makes the linker take `coldpad.o` at the end of its first pass over libGL, so
  the pad follows that pass's members (the GL front end, the back ends, the HAL's cards and windows, the ViRGE's back
  end); the members taken in later passes (`envexact.o`, `fogcoord.o`, `get.o`, `pixpack.o`, `agp.o`, the 2D and cursor
  code, the ViRGE's triangle, `rgpresent.o`, `glwin.o`) follow it. Cold growth before the pad moves the cold sections
  between the change and the pad; nothing else moves.
- **It fails** on a section in libGL whose name the script places elsewhere (`.ctors`, `.eh_frame`,
  `.gnu.linkonce.t`, `.const`...: they would move hot code or data), on a section aligned otherwise than its run or
  of a size no multiple of it, on a linkonce name twice (the linker keeps one), on an object with such sections and no
  global of its own, and on a run over its cap: "cold region full: raise DGL_COLD_... in gl/Makefile, a layout move
  that owes an A/B round". It warns under 8 KB of headroom in `.ro*` and 512 bytes in `.data.*` and `.bss.*`.
  linkonce.d has no headroom by design and never warns: one word more there fails, its message saying to raise
  `DGL_COLD_LNKD` or to keep the state in MGA_COLD_BSS, whose run has room. A PROF, REGCRC or PROBE build, never a
  layout's, only warns.
- The caps are in `build/djflags`' checksum (W5's rule), so a cap given on make's command line rebuilds every object.

What it does not do: a change to hot code or hot data (`.text`, `.text.*`, `.data`, `.bss`; GCC's own `.text.unlikely`
splits are hot code's region) is still a layout move, checked per branch as before (`tools/layout/moved.py`, each
object's hot sections byte for byte). Open Watcom's builds and Glide have no libGL; CPURATE links its sources directly.
A program that links libGL without `dglInit` (HELLO) has no pad.

## The 2026-12-24 caps: the one move

The caps are e6fbe6c's totals and **57,344 bytes of headroom for the cold code** (0xE000; 64,876 usable:
`RG_COLD_RESERVE`'s 7,760 come back, the anchor table takes 224 and glos.c's word 4), **4,096 each for `.data.*` and
`.bss.*`, and none for linkonce.d** (the coordinator's split, 2026-12-24: every move a multiple of 4 KB, the plan's
256/3,584/256 having moved libGL's own `.bss.*` statics by 0xF100 and 0xFF00). In .data the runs come `.data.*`,
`.bss.*`, the EH frame, linkonce.d, each pad after the members the linker took in its first pass, so every address
moves by the sum of the pads before it. Against e6fbe6c every program that links `dglInit` has:

| | Move |
|---|---|
| hot code (every symbol below libGL's cold run) | none |
| etext | +0xE000 (57,344; each program's text slack as before) |
| .data, its hot data (and a program's own `.data.*`, which precede libGL's) | +0xE000 |
| libGL's `.data.*` after its pad (the ViRGE's triangle's), its `.bss.*` before the BSS pad (texq.c's immediate-mode words, the DJGPP port's clock, the window devices' and the cards' cold state, the ViRGE's back end's), a later library's `.data.*` (C++'s runtime) | +0xF000 |
| libGL's `.bss.*` after the BSS pad (agp.c's, the ViRGE's triangle's, glwin.c's), the EH frame, linkonce.d's words, edata, .bss, end, the stack and the heap | +0x10000 |
| libGL's cold code after the pad, and what lies after libGL's `.ro*` run (C++'s runtime type data, a program's own vtables) | +0xE000 |

Every address that moves keeps its offset in its 4 KB page (4K aliasing, the L1's sets), and .bss its 64 KB offset.
Each program is about 64 KB bigger on disk and needs 64 KB more DPMI memory (GLOS's five savers 320 KB more on the
stick and CD; no DOS-GL program is on the 1.2 MB floppy). Consumers change nothing but relink once: DOS-Ports, Fifth
Wheel, Echoes, Pilot Islands, GLOS's savers and GLOS Bench start their speed baselines again at this commit. Programs
that never linked `get.o` link it now through the anchor, and their layout moved once (the examples TEXCUBE, CLEAR,
CUBE, PROBE, RESGL, TEXEXP and TRI; TEXCUBE's code 17,856 bytes longer); every conformance program and game already
did. If the A/B round shows a cost, the fallback is `.ro*` +65,536 and the data runs 0, every move exactly 64 KB.

W4 and W6 (four more window devices) and the window code for the Rage 128, Savage4 and TNT2 have no byte budget to
meet any more; the `-Os` and `-Oz` builds of the run-once code (W5's, W3's) may stay or go back to `-O2` at no layout
cost while the headroom lasts.

## Checks

- **`make check-layout`** (the host tier's `gl-layout`, after `gl-build`; `tools/layout/check.py`): TEXCUBE and
  T01-T88, compiled once (`build/layout/obj`), linked against libGL and against a second libGL with an object of N
  bytes of cold code, M of cold BSS, K of `.data.*` and L of linkonce.d (and its pad, from coldpad.py). It fails unless
  every program has the same sections (count, addresses, sizes), the same etext, edata and end and the same address
  for every symbol outside libGL's cold runs, the grown object in it, and libGL's part of each run equal to its cap.
  Cases: N of 4, 1,000, 8,196, the headroom less 4 and the headroom (every run full); one alignment step over the
  headroom in any run must make coldpad.py fail. About 20 seconds.
- **`make check-layout-ports DOSPORTS_BUILD=...`** (the merge tier's `gl-layout-ports`, after `gl-build-ports` and
  `gl-build-duke`, Duke3D's DOS build alone): the same for DOS-Ports' QDOSDGL, Q2DGL, PRBOOMP and DUKEDGL, relinked from
  their objects by their own link lines (`tools/layout/ports.py` reads them from the builds' logs and CMake's
  link.txt).
- **`tools/layout/layout.py BASE NEW`** (programs with their link maps, `-Wl,-Map=`): sections, etext, edata, end, and
  every moved symbol by where it lies (code or data, inside libGL's cold runs or outside) and how far.
  **`tools/layout/codesame.py DELTAS BASE NEW`**: the code up to libGL's cold run byte for byte, every difference a
  relocated field moved by one of DELTAS. **`tools/layout/moved.py BASE NEW`**: the moved code and data symbols per
  program (the per-branch check, from `~/bench-archive/layout-tools`).

## Measured (2026-12-24, against main e6fbe6c's snapshot)

Every library built with build ID `e6fbe6c` (version.o's string the same length), TEXCUBE and T01-T88 from the same
objects, QDOSDGL, Q2DGL, PRBOOMP and DUKEDGL from DOS-Ports' (its 2026-12-24 build tree, copied), FWHEEL and ECHOES
from Fifth Wheel's and Echoes' HEAD built against the snapshot, each linked against main's libGL, A's and B's:

- **A (caps = e6fbe6c's totals: 105,292, 16, 1,772, 48)**, against main: 94 of 95 programs with the same sections,
  etext, edata and end and no symbol outside libGL's cold runs moved; inside them the cold code after glos.o's word by
  +4 (about 525 symbols) and the cold code after the pad by +0x1E50 (about 97: `RG_COLD_RESERVE`'s 7,760 bytes now
  before them). Their code up to the cold run byte for byte but fields +4 and +0x1E50 (calls into that cold code).
  TEXCUBE moved: `get.o` (above).
- **B (the Makefile's caps)**, against A, all 95: every distance any symbol, section or mark moved is a multiple of
  0x1000 (the table, all programs together; `tools/layout/layout.py`), and the code up to libGL's cold run is byte for
  byte but relocated fields moved by +0xE000, +0xF000 or +0x10000 (`tools/layout/codesame.py`):

| Where | Moved |
|---|---|
| .text's start, hot code | 0 |
| etext; libGL's cold code (8,692 symbols in the 89, 580 in the six games); after libGL's `.ro*` run (PRBOOMP 25, DUKEDGL 5) | +0xE000 |
| .data's start; data outside libGL's runs (the hot .data) | +0xE000 |
| libGL's `.data.*` (all after the pad), its `.bss.*` before the BSS pad (89 a program), C++'s runtime `.data.*` (PRBOOMP 2) | +0xF000 |
| libGL's `.bss.*` after the BSS pad (17 a program), linkonce.d, the EH frame, edata, .bss's start, everything in .bss, end | +0x10000 |

- **check-layout:** PASS, and the same cases on the four DOS-Ports games: PASS.

## The A/B round (prepared 2026-12-24, not run)

`/srv/bulk/coldpad-ab` (its `README.txt`): 7dc236f built twice from nothing with build ID `7dc236f`, **A** at
e6fbe6c's totals (main's layout) and **B** at the Makefile's caps; the two archives differ in `coldpad.o` alone. QDOSDGL,
DUKEDGL and PRBOOMP (DOS-Ports' build tree of 2026-12-24, its objects copied), FWHEEL and ECHOES (Fifth Wheel ebb9520's
and Echoes d04516a's sources, each compiled once to its own objects against the snapshot) and TEXCUBE, each relinked
from the same objects against both (`relink.sh`), with their maps and section tables.

- **A against main** (the same objects against the snapshot's libGL): the five games with the same sections, etext,
  edata and end, no symbol outside libGL's cold runs moved.
- **B against A**, all six: the hot code where it was, etext and .data +0xE000, edata, .bss and end +0x10000, every
  moved distance a multiple of 0x1000, the code up to libGL's cold run byte for byte but relocated fields.
- **Loop A (g400, TEXCUBE):** B's PASS, its 64 KB larger image loaded and run, the frame (crc e5559bcb) the one
  13e1031's A and B drew.
- **To run:** A B A B per game per card on p4cuda's 7600 GT, athlon64's X1650 Pro, bench A's G400 and t42pro's
  RV350 (the owner's word for the laptop), full screen, desktop off, the same kernel, the games' own exits (GLQuake
  demo1, FW1 and FW1H, Polymost, PBD1 at 16 bits, ECHB and Echoes' OK); a third pair where the pairs disagree in sign
  or exceed the spread. The slow cards (the P3's SiS 6326, the Tualatin's Permedia 2) load the bigger image only.
- **The verdict to merge:** on every fast card no benchmark's B mean more than 1% below A's (or below by more than its
  spread, if larger) and each card's six-benchmark mean no worse than -0.5%. On a failure: PROF=1, DGL_STATS=2's
  per-stage sums; that card again with `.ro*` +65,536 and the data runs 0 (every move exactly 64 KB); then the
  owner.
