# Device families

The owner's decision of 2026-12-15: RetroGPU's device families take vendor-level names. One name runs through a
family's device (`DGL_DEVICE`), its HAL layer (`hal/src/<family>`, `hal/include/<family>`, `lib<family>.a`), its
tests (`tests/<family>`) and its page here (`docs/<family>.md`). DOS-GL's and Glide's back ends, and the
conformance classes, are a back end's: one per family, but NVIDIA's three.

| Old name | Family now | Chips | `DGL_DEVICE` | Back ends (DOS-GL, Glide) | Conformance class | Page |
|---|---|---|---|---|---|---|
| `virge` | `s3` | S3 ViRGE/DX, Trio3D | `s3` | `s3`, `s3` | `s3` | `docs/s3.md` |
| `savage` | `savage` (as it was) | S3 Savage4 | `savage` | `savage`, `savage` | `savage` | `docs/savage.md` |
| `sis6326` | `sis` | SiS 6326 (more SiS chips may come) | `sis` | `sis`, `sis` | `sis` | `docs/sis.md` |
| `pm2` | `3dlabs` | Permedia 2 (TI- or 3Dlabs-made) | `3dlabs` | `3dlabs`, `3dlabs` | `3dlabs` | `docs/3dlabs.md` |
| `tnt2` | `nvidia` | TNT, TNT2, NV1x, NV3x, NV4x | `nvidia` | `riva` (the TNT era), `nv10`, `nv30`; Glide `riva`, `nv30` | `riva`, `nv11`, `nv30` | `docs/nvidia.md` (`nv10.md`, `nv30.md`, `nv40.md`) |
| `r128` | `rage` | Rage 128, Rage 128 Pro | `rage` | `rage`, `rage` | `rage` | `docs/rage.md` |
| `radeon` | `radeon` (as it was) | R100 to R500 | `radeon` | `radeon` and `r300` in both | `radeon`, `r300` | `docs/radeon.md` |
| `mga` | `mga` (as it was) | Matrox G100 to G550 | `mga` | `mga`, `mga` | the card's (`g100`, `g200`, `g400`...) | `docs/matrox-*.md` |

NVIDIA stays one device and one HAL layer (the FIFO, the objects, 2D and the display, for every generation); only
the TNT-era back ends were `tnt2` and are `riva`. A conformance class is a back end's (`nv11` and `nv30` beside it),
so the TNT2's class is `riva`, not `nvidia`.

**A family is a group of generations that share a programming model** (the owner, 2026-12-16). With loadable
drivers a PC loads only its own family's code, so families split where the hardware's model changes, not by vendor
alone. `nvidia` is TNT to GeForce 7 (NV4 to NV4x: one FIFO and object model); NVIDIA's G80 (GeForce 8000) to Kepler
will be a family of its own, `cuda` (unified shaders, channels and PGRAPH contexts), when it comes. Intel's GMAs will
split the same way: gen 3 (GMA 900/950), gen 4 (GMA X3100, 4500MHD), and gen 5-7.5 later.

**Chip-level names stay.** Functions, symbols, files and log prefixes that name a chip keep their names:
`hal/src/nvidia/tnt2.c`, `tnt2_*` and the NV arch fields, `hal/src/3dlabs/*.c` with `pm2_*` and DGL-PM2,
`sis6326_*`, `virge_*`, `r128_*`, `rg_virge_device` and the other devices' and back ends' symbols, the tests'
programs (VTRI, PM2TRI, NTRI...), Glide's configuration keys (`pm2_mclk`, `pm2_pitch`, `pm2_bias`, `sis_bias`),
and every GL_RENDERER string ("DOS-GL on Riva TNT2 M64", "DOS-GL on S3 ViRGE/DX"...: games choose presets by them).
Loop A's emulated card stays `--card virge` (it names the card 86Box emulates, as `vbe` is its Trio64): its class is
`s3`, and `make conform CARD=s3` runs on it.

## Paths, old and new

| Old | New |
|---|---|
| `hal/src/virge/`, `hal/include/virge/`, `tests/virge/` | `hal/src/s3/`, `hal/include/s3/`, `tests/s3/` |
| `hal/src/sis6326/`, `hal/include/sis6326/`, `tests/sis6326/` | `hal/src/sis/`, `hal/include/sis/`, `tests/sis/` |
| `hal/src/pm2/`, `hal/include/pm2/`, `tests/pm2/` | `hal/src/3dlabs/`, `hal/include/3dlabs/`, `tests/3dlabs/` |
| `hal/src/tnt2/`, `hal/include/tnt2/`, `tests/tnt2/` | `hal/src/nvidia/`, `hal/include/nvidia/`, `tests/nvidia/` |
| `hal/src/r128/`, `hal/include/r128/`, `tests/r128/` | `hal/src/rage/`, `hal/include/rage/`, `tests/rage/` |
| `hal/src/rg/{virge,sis6326,pm2,tnt2,r128}.c` | `hal/src/rg/{s3,sis,3dlabs,nvidia,rage}.c` |
| `hal/src/rg/win_{tnt2,r128}.c` | `hal/src/rg/win_{nvidia,rage}.c` |
| `hal/include/rg/{virge,sis6326,pm2,tnt2,r128}_dev.h` | `hal/include/rg/{s3,sis,3dlabs,nvidia,rage}_dev.h` |
| `gl/src/backend/{virge,sis6326,pm2,tnt2,r128}/` | `gl/src/backend/{s3,sis,3dlabs,riva,rage}/` |
| `glide/src/backend/{virge,sis6326,pm2,tnt2,r128}/` | `glide/src/backend/{s3,sis,3dlabs,riva,rage}/` |
| `build/djgpp/lib{virge,sis6326,pm2,tnt2,r128}.a` | `build/djgpp/lib{s3,sis,3dlabs,nvidia,rage}.a` |
| `VIRGE_SRCS`, `SIS6326_SRCS`, `PM2_SRCS`, `TNT2_SRCS`, `R128_SRCS` | `S3_SRCS`, `SIS_SRCS`, `3DLABS_SRCS`, `NVIDIA_SRCS`, `RAGE_SRCS` |
| `docs/{virge,sis6326,permedia2,tnt2,rage128}.md` | `docs/{s3,sis,3dlabs,nvidia,rage}.md` |
| `make conform-virge`; regress lanes `virge-*`, `rgdev-virge*`, `glide-conform-virge` | `make conform-s3`; `s3-*`, `rgdev-s3*`, `glide-conform-s3` |

The files inside the moved directories kept their names. Glide's back ends link in the order they had
(`glide/glide.mk`'s `RT_BACKENDS`), so the OVL's layout is as it was.

## The old names still work

- `DGL_DEVICE` takes `virge`, `sis6326`, `pm2`, `tnt2` and `r128` (`rg_device_alias`, `hal/src/rg/device.c`).
- The conformance runners (DOS-GL's `gl/tools/conform/run.py`, Glide's `glide/tools/conform/run.py`) take an old
  class name from `tools/bench/bench.local.toml`'s `card` or `--card`, with one note line (`tools/families.py`).
  Change the local file's values when convenient: `virge` to `s3`, `sis6326` to `sis`, `pm2` to `3dlabs`, `tnt2`
  to `riva`, `r128` to `rage`.
- `make conform-virge` is `make conform-s3`; `tools/regress.sh`'s `ONLY` patterns match the ViRGE steps' old names.

## Shims (remove after GLOS switches)

GLOS builds some of the HAL's files by path (its Makefile's `HAL_SRCS` and their headers, `kernel/gfx/own.c`'s
includes), and so does GLOSBench's opt-in `gfors-progcheck`. Until each switches to the new paths, a one-line file at
each old path includes the new one:

| Old path (shim) | Includes | For |
|---|---|---|
| `hal/src/virge/mode.c` | `hal/src/s3/mode.c` | GLOS (`HAL_SRCS`) |
| `hal/src/tnt2/mode.c` | `hal/src/nvidia/mode.c` | GLOS (`HAL_SRCS`) |
| `hal/src/r128/mode.c` | `hal/src/rage/mode.c` | GLOS (`HAL_SRCS`) |
| `hal/include/virge/mode.h` | `hal/include/s3/mode.h` | GLOS (`kernel/gfx/own.c`, the Makefile's header list) |
| `hal/include/tnt2/mode.h` | `hal/include/nvidia/mode.h` | GLOS (likewise) |
| `hal/include/r128/mode.h` | `hal/include/rage/mode.h` | GLOS (likewise) |
| `hal/src/tnt2/nvfp.c`, `hal/src/tnt2/nv40vp.c` | `hal/src/nvidia/nvfp.c`, `nv40vp.c` | GLOSBench (`GFCHECK_SRCS`) |
| `hal/include/tnt2/nvfp.h`, `hal/include/tnt2/nv40vp.h` | `hal/include/nvidia/nvfp.h`, `nv40vp.h` | GLOSBench (`tools/gen/gfprogcheck.c`) |

GLOS's Makefile lines to change, to switch: `virge/mode.c tnt2/mode.c ... r128/mode.c` in `HAL_SRCS` to
`s3/mode.c nvidia/mode.c ... rage/mode.c`, and the header globs `include/{virge,tnt2,r128}/` to
`include/{s3,nvidia,rage}/`; `kernel/gfx/own.c`'s `"r128/mode.h"`, `"tnt2/mode.h"`, `"virge/mode.h"` to
`"rage/mode.h"`, `"nvidia/mode.h"`, `"s3/mode.h"`. GLOSBench's: `tnt2/nvfp.c tnt2/nv40vp.c` in `GFCHECK_SRCS` and the
two includes of `tools/gen/gfprogcheck.c`. Then the shims go, with this section.
