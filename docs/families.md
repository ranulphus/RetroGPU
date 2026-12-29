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

**GLOS's loadable graphics modules are by family too** (GLOS's desktop-2d and loadable-drivers plans): each
family's 2D attach to GLOS's screen (`rg_attach` in `hal/include/rg/device.h`: no BIOS, no mode set, no PCI writes)
and the objects it needs, built with GLOS's kernel flags into one relocatable object (`make kmod-<family>`). The s3
family's is the first (`rg_s3_attach`, `make kmod-s3`: docs/s3.md, "The attach"); the 3dlabs family's the second
(`rg_3dlabs_attach`, `make kmod-3dlabs`, at 8, 15, 16, 24 and 32 bits: docs/3dlabs.md, "The attach"), with
`make kmod-3dlabs-modes` for GLOS's own modes on the Permedia 2 (`pm2_own_set`: its BIOS has no linear mode); the
radeon family's the third (`rg_radeon_attach`, `make kmod-radeon`, R100 to R500 by register writes, at 8, 16 and 32
bits: docs/radeon.md, "The attach"); the sis family's the fourth (`rg_sis_attach`, `make kmod-sis`, the SiS 6326 at 8,
15, 16 and 24 bits in the low 4 MB below its layer's area, with the settle's and drain's SiS entry: docs/sis.md, "The
attach"). A device's known 2D gaps are flags in its `rg_device.flags`, one each
(`RG_DEV_NO_MONO_TRANSPARENT`; `RG_DEV_IMAGE_SCREEN_ONLY`, the Radeon's images only into the screen the caller
mapped), for the caller to draw those cases another way; a family's surface rules that GLOS's `gfx_mod` limits can't
say are the family's own calls (the Permedia 2's pitches from TI's table: `rg_3dlabs_pitch_ok`; the Radeon's
`rg_radeon_pitch_ok` and the SiS's `rg_sis_pitch_ok`, which `gfx_mod`'s limits can say). Every attach has the
hardware cursor's hooks (`cursor_*`, 64x64 AND and XOR masks, moved by the image's top left corner), but only the
Radeon's R100 to R400 put the image at the offset `cursor_load` is given (counted from the screen); the others keep it
in a place of their own: the s3's in the card's memory's last kilobyte (`RG_S3_CURSOR_OFF`, which `rg_vram_reserved`
gives GLOS: docs/s3.md, "The attach"), the sis's in its layer's area above `RG_SIS_SURFACE_END`, the R500's at the top
of its window (in `rg_vram_reserved` too), the 3dlabs's in its RAMDAC.

**The Matrox family's settle and measure are its module's** (2026-12-29, agreed with GLOS's session). GLOS's kernel
builds `hal/src/rg/settle.c` and `hal/src/rg/vramres.c` (the root Makefile's `KERNEL_HAL_SRCS`), and its Matrox HAL
(the pci, chip, fifo, engine, blit, cursor, clocks and crtc objects) becomes a loadable module, so the two files'
Matrox parts, which name that HAL, are apart: `hal/src/rg/settle_mga.c` (`rg_settle_mga`, `rg_engine_settle`'s
Matrox branch: `engine_reset`, `mga_mmio`) and `hal/src/rg/vramres_mga.c` (`rg_vram_mga_measure`, `rg_vram_measure`'s
Matrox probe: `mga_fb`, `mga.fb_size`, `mga_probe_vram`). The kernel's files ask them through two hooks, plain global
data, NULL by default: `int (*rg_settle_mga_hook)(volatile void *mmio, int family)` (`rg/settle.h`; NULL: every
Matrox card `RG_SETTLE_UNKNOWN`, nothing written; settle.c answers UNKNOWN itself for a device not in
`MGA_CHIP_LIST` and for the G200e, and passes the card's `MGA_FAMILY_*`) and `uint32_t (*rg_vram_mga_hook)(volatile
void *fb)` (`rg/vramres.h`; NULL: 0, not measured). GLOS's kernel exports the hooks by name; its Matrox module builds
the two `*_mga.c` files and calls `rg_settle_mga_install()` and `rg_vram_mga_install()` at its load (modules are never
unloaded: no way back to NULL). DOS-GL and Glide build neither settle.c nor vramres.c, so nothing of theirs installs
them; the host test `test_vramres` does, after its cases with no hook and with a fake one. `make hal-kernel-check`
(the host tier) builds the two `*_mga.c` files as GLOS builds a module and fails when settle.c's or vramres.c's object
names anything of the Matrox HAL.

**No attach writes to a stuck engine** (2026-12-20: athlon64's X1650 Pro hung when GLOS, ending a windowed DOS-GL
program it had killed mid-frame, synced and detached its radeon desktop on an engine left busy, RBBM_STATUS 84000140;
a register write behind a stuck FIFO can hold the PCI bus). Every attach's drawing hooks, its `sync` and its detach
write nothing to the engine (the registers behind its FIFO) until the family's status, read alone and bounded both by
the clock and by a count of reads (GLOS's clock stands still with interrupts off), says the engine takes writes: idle
within 100 ms (`GUARD_US`) when the device gave it nothing since its last sync (someone else's work, or stuck), within
500 ms at a sync or a detach after its own work; with its own work still going, room for a drawing call's first writes,
one read (the Radeon's RBBM_STATUS, its FIFO count and GUI_ACTIVE, settle.c's test; the Permedia 2's InFIFOSpace, with
no input DMA and FIFODiscon's GP active clear for idle; the ViRGE's SUBSYS_STAT, idle and its 16 slots; the SiS's layer
already waits for idle before each command, so its hooks look only when they gave the engine nothing). Not so: the
call writes nothing and the device writes the engine no more until the next attach (the layer's `radeon_dead`,
`pm2_dead` and `sis_dead`; the s3 attach's own flag, its layer having none): drawing calls draw nothing, `sync` returns
-1 and `idle` 0, each such call counted (`rg_radeon_attach_stuck`, `rg_3dlabs_attach_stuck`, `rg_sis_attach_stuck`,
`rg_s3_attach_stuck`: 0 on a healthy engine, kept after the detach until the next attach), said once where the layer
has a logger (the Radeon's `radeon_log`, the Permedia 2's `pm2_trace`; the SiS's `sis_dead_why` names the hook). The
cursor's hooks write display registers only (the CRTC's, the R500's D1, the RAMDAC, the sequencer) and work on. A
healthy engine sees the same writes as before, one status read more a drawing call (none on the SiS with its own work
going); the sync and the detach write what they always did once the engine reads idle. Only the `*_attach.c` files
changed: the layers' 2D files are DOS-GL's too (libGL's objects byte-identical). What it can't stop: the device's own
2D work leaving the engine stuck with room still in its FIFO (the next call's writes go in; the ViRGE layer's own FIFO
wait writes on after 200 ms, inside a call). Host tests: `test_radeon_attach`, `test_pm2_attach`, `test_sis_attach` and
`test_s3_attach`, each with a stuck engine (no write by any hook, the sync or the detach; the waits' bounds, the clock
standing still too). The attaches' own looks for an idle engine are bounded the same way (the 3dlabs's no longer by
the clock and its polls together, the s3's no longer by `virge_sync`'s clock alone), so none can spin with interrupts
off; they write nothing before it reads idle.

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

## Shims

The one-line files left at the old paths for GLOS (`hal/src/{virge,tnt2,r128}/mode.c` and their headers) and for
GLOSBench's opt-in `gfors-progcheck` (`hal/src/tnt2/{nvfp,nv40vp}.c` and their headers) were removed on 2026-12-16,
after GLOS (main 4d7cc6c9) and GLOSBench (2dcdbbe) switched to the new paths.
