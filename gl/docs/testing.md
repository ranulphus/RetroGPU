# Testing DOS-GL

| Loop | Command | What it checks |
|---|---|---|
| Layout (host) | `make check-layout` | libGL's cold region at its caps: TEXCUBE and T01-T88 linked against libGL and against a grown one have every address outside the cold runs the same (`docs/layout.md`) |
| Host unit tests | `make tests-host` | `gl.h` against ClassiCube's declarations, matrices, clipping, primitive assembly, texel conversion, VRAM heap, display lists, the alpha test a back end draws (`test_alpha0`) |
| Loop A (86Box) | `make loopa TEST=probe CARD=g450` | a program on an emulated Matrox card (`g450`, `g400`, `g200`, `g100`) booting Matrox's own BIOS; results in `out/<test>/` |
| Conformance | `make conform CARD=g450 [TESTS="t01 t04"]` | tests/conform: each test's DOS build in 86Box against its host build on Mesa OSMesa (the reference), after RGB565 quantisation with edge masks and the tolerances in `manifest.json` |
| Loop B (bench) | `python3 ../tools/bench/run.py --pc bench-g450 --exe build/exe/PROBE.EXE` | the same programs on a real PC (see RetroGPU's `docs/bench.md`); the 86Box virtual bench PC (`vpc.py`) dry-runs it. `make conform-bench PC=NAME [TESTS=...] [PRE=...]` runs the conformance suite on one, a job per test, against Mesa's frames (results in `out/conform/NAME/`); `tools/silicon/g4exp.py bench --pc NAME` runs the silicon experiments (docs/silicon-experiments.md) |

The game ports that run on DOS-GL (Quake, Quake II, Half-Life, PrBoom-plus, Duke3D, ClassiCube) and their checks
are in the DOS-Ports repository (`~/DOS-Ports`, its `docs/testing.md`); RetroGPU's merge tier builds them from there
(`tools/regress.sh`: `DOSPORTS`).

The harness, 86Box patches and bench tooling are RetroGPU's, at the
repository root (this tree's parent); `tools/regress.sh` there runs every
part's tests, DOS-GL's among them. Emulated cards are models: green in 86Box means plausible,
and only Loop B declares a milestone done (PRD §11).

The emulator needs every patch in the series, including CPU patch 0103.
Without it, a DJGPP program dies with a #GP inside `__dpmi_int` whenever an
interrupt frame straddles into a stack page the program has not yet
touched. Whether that happens depends only on where the stack sits:
conformance t13 and t15 hit it after the R2 changes, with no fault of
their own. `STACKPG.EXE` (`make -C ..
build/djgpp/STACKPG.EXE`) must PASS in Loop A; see
RetroGPU's `docs/loops.md`.
