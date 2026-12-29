# RetroGPU top-level build: the HAL, the test platform and the Glide runtime
# (glide/glide.mk); DOS-GL builds in gl/. `make help` lists the targets.
include config.mk
-include config.local.mk
include tools/setup/versions.mk
include mk/ow.mk
include mk/host.mk
include mk/djgpp.mk
include mk/dos.mk

export WATCOM DJGPP_PREFIX NASM_PREFIX MGA_CACHE OW_URL OW_SHA256 DJGPP_URL DJGPP_SHA256 CWSDPMI_URL CWSDPMI_SHA256 \
       NASM_URL NASM_SHA256

.DEFAULT_GOAL := runtime
.PHONY: help runtime header check-header check-exports check-clib tests-host \
        setup-ow setup-djgpp setup-nasm hal-ow hal-djgpp hal-host clean


# ---- HAL -----------------------------------------------------------------
HAL_COMMON := hal/src/debug/serial.c hal/src/debug/regtrace.c hal/src/pci.c hal/src/chip.c hal/src/clocks.c hal/src/vbe.c hal/src/fifo.c hal/src/engine.c hal/src/dac.c hal/src/texhw.c hal/src/present.c hal/src/setup/trap.c hal/src/vram.c hal/src/blit.c hal/src/cursor.c hal/src/warp.c hal/src/vds.c hal/src/agp.c
# Other vendors' cards in Glide's Open Watcom build (the device log; the Riva TNT2's and the ViRGE/DX's devices and
# layers: Glide's back ends in glide/src/backend/riva and s3; the Permedia 2's and its mode timings: backend/3dlabs;
# the SiS 6326's: backend/sis); rg/device.c's list and the Matrox and memory devices stay DJGPP's.
HAL_OW_RG  := hal/src/rg/log.c hal/src/rg/nvidia.c hal/src/rg/tribuf.c hal/src/nvidia/tnt2.c hal/src/nvidia/rankine.c hal/src/nvidia/rkfprog.c hal/src/nvidia/ctxnv40.c \
              hal/src/rg/s3.c hal/src/s3/chip.c hal/src/s3/engine2d.c hal/src/s3/cursor.c hal/src/s3/tri.c \
              hal/src/rg/rage.c hal/src/rage/chip.c hal/src/rage/engine2d.c hal/src/rage/cursor.c hal/src/rage/cce.c \
              hal/src/rage/tri.c hal/src/rage/cce_ucode.c \
              hal/src/rg/radeon.c hal/src/radeon/chip.c hal/src/radeon/engine2d.c hal/src/radeon/cursor.c \
              hal/src/radeon/tri.c hal/src/radeon/cp.c hal/src/radeon/cp_ucode.c hal/src/radeon/tcl.c \
              hal/src/radeon/r300tri.c hal/src/radeon/r500fp.c hal/src/radeon/r200tri.c hal/src/radeon/r200tcl.c \
              hal/src/rg/savage.c hal/src/savage/chip.c hal/src/savage/bci.c hal/src/savage/cursor.c \
              hal/src/savage/engine2d.c hal/src/savage/tri.c hal/src/savage/tex.c \
              hal/src/rg/3dlabs.c hal/src/3dlabs/chip.c hal/src/3dlabs/wait.c hal/src/3dlabs/fifo.c hal/src/3dlabs/mode.c \
              hal/src/3dlabs/mclk.c hal/src/3dlabs/dma.c hal/src/3dlabs/engine2d.c hal/src/3dlabs/cursor.c hal/src/3dlabs/tri.c \
              hal/src/3dlabs/tex.c hal/src/3dlabs/width.c hal/src/mode/timing.c \
              hal/src/rg/sis.c hal/src/sis/chip.c hal/src/sis/queue.c hal/src/sis/engine2d.c \
              hal/src/sis/cursor.c hal/src/sis/tri.c hal/src/sis/tex.c hal/src/sis/recover.c
HAL_OW     := $(HAL_COMMON) $(HAL_OW_RG) hal/port/ow_dos4g.c hal/src/mtrr.c hal/src/mtrr_fb.c
HAL_DJGPP  := $(HAL_COMMON) hal/port/djgpp.c hal/src/mtrr.c hal/src/mtrr_fb.c
HAL_HOST   := $(HAL_COMMON) hal/port/host.c

build/ow/mgahal.lib: $(HAL_OW:%.c=build/ow/%.obj)
	$(ow_lib)
build/ow/mgahal_exe.lib: $(HAL_OW:%.c=build/ow/exe/%.obj)
	$(ow_lib)
hal-ow: build/ow/mgahal.lib build/ow/mgahal_exe.lib

build/djgpp/libmgahal.a: $(HAL_DJGPP:%.c=build/djgpp/%.o)
	@rm -f $@
	$(DJAR) rcs $@ $^
hal-djgpp: build/djgpp/libmgahal.a

build/host/libmgahal.a: $(HAL_HOST:%.c=build/host/%.o)
	@rm -f $@
	ar rcs $@ $^
hal-host: build/host/libmgahal.a

# The HAL's files GLOS's kernel builds for the windowed-GL plan (its own list of the HAL's files: GLOS's Makefile,
# HAL_SRCS), compiled with the kernel's flags (its KCFLAGS: freestanding, no C library's headers, no FPU registers,
# warnings as errors), so that a change here that would break GLOS's build fails in RetroGPU's host tier first.
KERNEL_HAL_SRCS := hal/src/rg/vramres.c hal/src/rg/settle.c
KERNEL_CFLAGS = -m32 -march=i486 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables \
                -fno-delete-null-pointer-checks -mgeneral-regs-only -O2 -Wall -Wextra -Werror -nostdinc \
                -isystem $(shell $(HOST_CC) -m32 -print-file-name=include) -Ihal/include -DMGA_GLOS=1
build/kernel/%.o: %.c
	@mkdir -p $(dir $@)
	$(Q)echo "  KCC     $<"
	$(Q)$(HOST_CC) $(KERNEL_CFLAGS) -MMD -MP -c -o $@ $<
# GLOS's Matrox HAL is a loadable module (its loadable-drivers plan), so the kernel's two name nothing of it: their
# Matrox halves are apart (rg/settle.h's rg_settle_mga_hook, rg/vramres.h's rg_vram_mga_hook), in the module, built
# here as GLOS builds a module (its kernel's flags and -fno-common, as KMOD_CFLAGS: GLOS's headers aren't needed). The
# check fails when settle.o or vramres.o has a symbol the split moved out (KERNEL_HAL_MGA_SYMS, defined or wanted),
# or wants one that a file of the Matrox HAL defines (HAL_COMMON's, built for the host: the same names).
KERNEL_HAL_MOD_SRCS := hal/src/rg/settle_mga.c hal/src/rg/vramres_mga.c
KERNEL_HAL_MGA_SYMS := engine_reset mga_mmio mga_fb mga_probe_vram mga
build/kernel-mod/%.o: %.c
	@mkdir -p $(dir $@)
	$(Q)echo "  KMODCC  $<"
	$(Q)$(HOST_CC) $(KERNEL_CFLAGS) -fno-common -MMD -MP -c -o $@ $<
hal-kernel-check: $(KERNEL_HAL_SRCS:%.c=build/kernel/%.o) $(KERNEL_HAL_MOD_SRCS:%.c=build/kernel-mod/%.o) \
                  $(HAL_COMMON:%.c=build/host/%.o)
	@nm --defined-only $(HAL_COMMON:%.c=build/host/%.o) | awk 'NF == 3 && $$2 ~ /^[A-Z]$$/ {print $$3}' | \
	  sort -u > build/kernel/mgahal.names
	@fail=0; for o in $(KERNEL_HAL_SRCS:%.c=build/kernel/%.o); do \
	  bad=$$( { nm $$o | awk '{print $$NF}' | grep -x -F $(addprefix -e ,$(KERNEL_HAL_MGA_SYMS)); \
	            nm -u $$o | awk '{print $$2}' | grep -x -F -f build/kernel/mgahal.names; } | sort -u | tr '\n' ' '); \
	  if [ -n "$$bad" ]; then fail=1; \
	    echo "hal-kernel-check: $$o names the Matrox HAL, which GLOS's kernel doesn't hold: $$bad"; fi; \
	done; exit $$fail
	@echo "hal-kernel-check: $(notdir $(KERNEL_HAL_SRCS)) name nothing of the Matrox HAL; $(notdir $(KERNEL_HAL_MOD_SRCS)) built"
-include $(KERNEL_HAL_SRCS:%.c=build/kernel/%.d) $(KERNEL_HAL_MOD_SRCS:%.c=build/kernel-mod/%.d)
.PHONY: hal-kernel-check

# GLOS's loadable graphics modules, RetroGPU's half (docs/families.md; docs/s3.md, docs/3dlabs.md, docs/radeon.md and
# docs/sis.md, "The attach"):
# a family's attach and its layer's 2D files (no 3D: FPU code; no mode code: GLOS sets its modes itself), built as GLOS
# builds a module (its Makefile's KCFLAGS, -DMGA_GLOS=1 as its HAL rule has, -fno-common; ld -r -S) against its kernel's
# headers (GLOS: its checkout), into build/kmod/<family>.o. `make kmod-<family>` also says its size and what it needs of
# the kernel (nm -u), and fails on a name the kernel doesn't export to modules: its list (GLOS's kernel/kexports.list,
# KMOD_EXPORTS_LIST) where the checkout has one, else the port's names (hal/port/glos.c, built here with the same
# flags) and the exports GLOS gives the HAL beside them (KMOD_KERNEL_EXPORTS: the C library's, the mode helpers, VDS's
# refusals - GLOS's kernel/gfx/vdsrefuse.c).
#   s3: the attach (hal/src/rg/s3_attach.c) and the ViRGE layer's chip.c, cursor.c and engine2d.c.
#   3dlabs: the attach (hal/src/rg/3dlabs_attach.c) and the Permedia 2 layer's chip.c, wait.c, fifo.c, dma.c (its
#   DMA refused in the kernel: VDS refuses, the FIFO's writes instead), width.c, engine2d.c and cursor.c.
#   3dlabs-modes: the same with the layer's mode code (mode.c, mclk.c): GLOS's own modes on the Permedia 2, whose BIOS
#   has no linear mode (pm2_own_set; docs/3dlabs.md, "The attach"), should GLOS take them from the module.
#   radeon: the attach (hal/src/rg/radeon_attach.c) and the Radeon layer's chip.c and engine2d.c, with nocp.c in place
#   of cp.c and tri.c (the command processor never running, no 3D: DOS memory, VDS, the GART and FPU code stay out;
#   docs/radeon.md, "The attach"). Not cursor.c: the attach's cursor writes its image through its own small mapping.
#   sis: the attach (hal/src/rg/sis_attach.c) and the SiS layer's chip.c, queue.c, engine2d.c, cursor.c and recover.c,
#   with no3d.c in place of tri.c and tex.c (the 3D, FPU code; chip.c's BIOS and mode code, which names two of tri.c's,
#   is never called: docs/sis.md, "The attach").
KMOD_EXPORTS_LIST ?= $(GLOS)/kernel/kexports.list
KMOD_S3_SRCS := hal/src/rg/s3_attach.c hal/src/s3/chip.c hal/src/s3/cursor.c hal/src/s3/engine2d.c
KMOD_3DLABS_SRCS := hal/src/rg/3dlabs_attach.c hal/src/3dlabs/chip.c hal/src/3dlabs/wait.c hal/src/3dlabs/fifo.c \
                    hal/src/3dlabs/dma.c hal/src/3dlabs/width.c hal/src/3dlabs/engine2d.c hal/src/3dlabs/cursor.c
KMOD_RADEON_SRCS := hal/src/rg/radeon_attach.c hal/src/radeon/chip.c hal/src/radeon/engine2d.c hal/src/radeon/nocp.c
KMOD_SIS_SRCS := hal/src/rg/sis_attach.c hal/src/sis/chip.c hal/src/sis/queue.c hal/src/sis/engine2d.c \
                 hal/src/sis/cursor.c hal/src/sis/recover.c hal/src/sis/no3d.c
KMOD_KERNEL_EXPORTS := memcpy memset memcmp memmove strlen strcmp strncmp strncpy snprintf hal_div64 hal_timing_dmt \
                       vds_present vds_lock vds_unlock vds_lock_pages vds_unlock_pages vds_lock_life vds_exit
KMOD_CFLAGS = -m32 -march=i486 -ffreestanding -fno-pic -fno-pie -fno-stack-protector -fno-asynchronous-unwind-tables \
              -fno-delete-null-pointer-checks -mgeneral-regs-only -O2 -g -Wall -Wextra -Werror -nostdinc \
              -I$(GLOS)/include -I$(GLOS)/kernel/include -isystem $(shell $(HOST_CC) -m32 -print-file-name=include) \
              -I$(GLOS)/kernel/include/libc -Ihal/include -DMGA_GLOS=1 -fno-common
build/kmod/obj/%.o: %.c
	@mkdir -p $(dir $@)
	$(Q)echo "  KMODCC  $<"
	$(Q)$(HOST_CC) $(KMOD_CFLAGS) -MMD -MP -c -o $@ $<
build/kmod/s3.o: $(KMOD_S3_SRCS:%.c=build/kmod/obj/%.o)
	$(Q)echo "  KMODLD  $@"
	$(Q)ld -m elf_i386 -r -S -o $@ $^
build/kmod/3dlabs.o: $(KMOD_3DLABS_SRCS:%.c=build/kmod/obj/%.o)
	$(Q)echo "  KMODLD  $@"
	$(Q)ld -m elf_i386 -r -S -o $@ $^
KMOD_3DLABS_MODES_SRCS := $(KMOD_3DLABS_SRCS) hal/src/3dlabs/mode.c hal/src/3dlabs/mclk.c
build/kmod/3dlabs-modes.o: $(KMOD_3DLABS_MODES_SRCS:%.c=build/kmod/obj/%.o)
	$(Q)echo "  KMODLD  $@"
	$(Q)ld -m elf_i386 -r -S -o $@ $^
build/kmod/radeon.o: $(KMOD_RADEON_SRCS:%.c=build/kmod/obj/%.o)
	$(Q)echo "  KMODLD  $@"
	$(Q)ld -m elf_i386 -r -S -o $@ $^
build/kmod/sis.o: $(KMOD_SIS_SRCS:%.c=build/kmod/obj/%.o)
	$(Q)echo "  KMODLD  $@"
	$(Q)ld -m elf_i386 -r -S -o $@ $^
-include $(KMOD_S3_SRCS:%.c=build/kmod/obj/%.d) $(KMOD_3DLABS_MODES_SRCS:%.c=build/kmod/obj/%.d) \
         $(KMOD_RADEON_SRCS:%.c=build/kmod/obj/%.d) $(KMOD_SIS_SRCS:%.c=build/kmod/obj/%.d) build/kmod/obj/hal/port/glos.d
# (kmod_check,FAMILY: build/kmod/FAMILY.o's size, its undefined names, each checked against the kernel's exports)
define kmod_check
	@size build/kmod/$(1).o
	@nm -u build/kmod/$(1).o | awk '{print $$2}' > build/kmod/$(1).undef
	@if [ -f "$(KMOD_EXPORTS_LIST)" ]; then sed -e 's/#.*//' -e '/^[[:space:]]*$$/d' "$(KMOD_EXPORTS_LIST)" | \
	  awk '{print $$1}' > build/kmod/port.def; what="$(KMOD_EXPORTS_LIST)"; else \
	  { nm -g --defined-only build/kmod/obj/hal/port/glos.o | awk '{print $$3}'; \
	    for s in $(KMOD_KERNEL_EXPORTS); do echo $$s; done; } > build/kmod/port.def; \
	  what="the port's names (hal/port/glos.c) and KMOD_KERNEL_EXPORTS"; fi; \
	  echo "kmod-$(1): undefined: $$(tr '\n' ' ' < build/kmod/$(1).undef)"; \
	  bad=; for s in $$(cat build/kmod/$(1).undef); do grep -qx "$$s" build/kmod/port.def || bad="$$bad $$s"; done; \
	  if [ -n "$$bad" ]; then echo "kmod-$(1): not exported by the kernel ($$what):$$bad"; exit 1; fi; \
	  echo "kmod-$(1): every one exported ($$what)"
endef
kmod-s3: build/kmod/s3.o build/kmod/obj/hal/port/glos.o
	$(call kmod_check,s3)
kmod-3dlabs: build/kmod/3dlabs.o build/kmod/obj/hal/port/glos.o
	$(call kmod_check,3dlabs)
kmod-3dlabs-modes: build/kmod/3dlabs-modes.o build/kmod/obj/hal/port/glos.o
	$(call kmod_check,3dlabs-modes)
kmod-radeon: build/kmod/radeon.o build/kmod/obj/hal/port/glos.o
	$(call kmod_check,radeon)
kmod-sis: build/kmod/sis.o build/kmod/obj/hal/port/glos.o
	$(call kmod_check,sis)
.PHONY: kmod-s3 kmod-3dlabs kmod-3dlabs-modes kmod-radeon kmod-sis

# ---- The Glide runtime (glide/glide.mk) ---------------------------------
include glide/glide.mk

# ---- Toolchains ----------------------------------------------------------
setup-ow:
	tools/setup/setup-ow.sh
setup-djgpp:
	tools/setup/setup-djgpp.sh
setup-nasm:
	tools/setup/setup-nasm.sh

# The HAL's smoke test with DJGPP (as DOS-GL builds it) and with Open Watcom.
build/djgpp/SMOKE.EXE: tests/hal/smoke.c build/djgpp/libmgahal.a
	@mkdir -p $(dir $@)
	$(Q)echo "  DJLD    $@"
	$(Q)$(DJCC) $(DJ_CFLAGS) -o $@ $< build/djgpp/libmgahal.a
smoke-djgpp: build/djgpp/SMOKE.EXE

# The guest shim's programs built with DJGPP (as DOS-GL's are): Loop A and
# bench jobs run them with CWSDPMI.
DJ_SHIM := -Itests/shim -DHX_BUILD_ID='"$(BUILD_ID)"'
build/djgpp/%.EXE: build/djgpp/libmgahal.a tests/shim/hx.c tests/shim/hx.h
	@mkdir -p $(dir $@)
	$(Q)echo "  DJLD    $@"
	$(Q)$(DJCC) $(DJ_CFLAGS) $(DJ_SHIM) -o $@ $(DJ_SRC_$*) tests/shim/hx.c build/djgpp/libmgahal.a -lc -lm
DJ_SRC_HELLO := tests/shim/hello.c
DJ_SRC_SOFTBNCH := tests/soft/softbench.c hal/src/soft/raster.c hal/src/soft/texture.c hal/src/x87math.c
build/djgpp/SOFTBNCH.EXE: tests/soft/softbench.c hal/src/soft/raster.c hal/src/soft/texture.c hal/src/soft/internal.h \
                          hal/src/x87math.c
build/djgpp/SOFTBNCH.EXE: DJ_CFLAGS += -DSOFTBENCH_HX -mtune=pentium2 -Itests/shim
DJ_SRC_PROBE := tests/hal/probe.c
DJ_SRC_HOOKS := tests/hal/hooks.c
DJ_SRC_SCALE := tests/hal/scale.c
DJ_SRC_STACKPG := tests/shim/stackpg.c
DJ_SRC_MOUSETST := tests/shim/mousetst.c
DJ_SRC_JOYTEST := tests/shim/joytest.c
DJ_SRC_SBBEEP := tests/shim/sbbeep.c
DJ_SRC_ESDAC := tests/shim/esdac.c
DJ_SRC_FPCHECK := tests/hal/fpcheck.c
DJ_SRC_TWODTEST := tests/hal/twodtest.c tests/hal/sw2d.c
DJ_SRC_WARPTRI := tests/hal/warptri.c
DJ_SRC_G4COST := tests/hal/g4cost.c
DJ_SRC_CLKINFO := tests/hal/clkinfo.c
DJ_SRC_CLKSET := tests/hal/clkset.c
DJ_SRC_MODETEST := tests/hal/modetest.c
DJ_SRC_RSTTEST := tests/hal/rsttest.c
DJ_SRC_RSTMEM := tests/hal/rstmem.c
DJ_SRC_G450MEM := tests/hal/g450mem.c
DJ_SRC_ROMDUMP := tests/hal/romdump.c
DJ_SRC_VRAMBUS := tests/hal/vrambus.c
DJ_SRC_FOGPROBE := tests/hal/fogprobe.c
DJ_SRC_CLOCKMON := tests/hal/clockmon.c
DJ_SRC_MSPLIT := tests/hal/msplit.c
# MATHBNCH (tests/hal/mathbnch.c): DOS-GL's maths, the x87's (hal/src/x87math.c), against DJGPP's libm, which links
# first here (fdlibm's doubles too, as "-lGL -lm" gave them), where every other program takes libc's doubles.
build/djgpp/MATHBNCH.EXE: tests/hal/mathbnch.c hal/src/x87math.c hal/include/mga/x87math.h tests/shim/hx.c tests/shim/hx.h \
                          build/djgpp/libmgahal.a
	@mkdir -p $(dir $@)
	$(Q)echo "  DJLD    $@"
	$(Q)$(DJCC) $(DJ_CFLAGS) $(DJ_SHIM) -o $@ tests/hal/mathbnch.c hal/src/x87math.c tests/shim/hx.c build/djgpp/libmgahal.a -lm
# The S3 ViRGE/DX (docs/s3.md): its register layer as a library of its own (hal/src/s3, not part of the
# Matrox HAL's), VPROBE (PCI, IDs, the BIOS's modes, the linear window) and VTWOD (its 2D against sw2d.c).
S3_SRCS := hal/src/s3/chip.c hal/src/s3/engine2d.c hal/src/s3/cursor.c hal/src/s3/tri.c hal/src/x87math.c
build/djgpp/libs3.a: $(S3_SRCS:%.c=build/djgpp/%.o)
	@rm -f $@
	$(DJAR) rcs $@ $^
# The ATI Rage 128 (docs/rage.md): its register layer, a library of its own as the ViRGE's and the TNT2's are.
RAGE_SRCS := hal/src/rage/chip.c hal/src/rage/engine2d.c hal/src/rage/cursor.c hal/src/rage/cce.c hal/src/rage/tri.c \
             hal/src/rage/cce_ucode.c
build/djgpp/librage.a: $(RAGE_SRCS:%.c=build/djgpp/%.o)
	@rm -f $@
	$(DJAR) rcs $@ $^
# The ATI Radeon (docs/radeon.md): its register layer, a library of its own as the Rage 128's.
RADEON_SRCS := hal/src/radeon/chip.c hal/src/radeon/engine2d.c hal/src/radeon/cursor.c hal/src/radeon/tri.c \
               hal/src/radeon/cp.c hal/src/radeon/cp_ucode.c hal/src/radeon/tcl.c hal/src/radeon/r300tri.c \
               hal/src/radeon/r500fp.c hal/src/radeon/r200tri.c hal/src/radeon/r200tcl.c
build/djgpp/libradeon.a: $(RADEON_SRCS:%.c=build/djgpp/%.o)
	@rm -f $@
	$(DJAR) rcs $@ $^
# The Riva TNT2 (docs/nvidia.md): its register layer, a library of its own as the ViRGE's is.
NVIDIA_SRCS := hal/src/nvidia/tnt2.c hal/src/nvidia/rankine.c hal/src/nvidia/rkfprog.c hal/src/nvidia/ctxnv40.c
# The NV40 context tables, nouveau's generator's output (tools/nv40ctx: `make nv40ctx` after changing it; the host
# test test_nv40ctx compares them with the generator). Chipsets: 0x43, the GeForce 6200 (docs/nv40.md).
NV40CTX_CHIPSETS := 0x43 0x4b
nv40ctx:
	$(Q)$(HOST_CC) -std=gnu99 -O1 -Wall -Wno-sign-compare -Itools/nv40ctx -o build/host/nv40ctx-gen \
	    tools/nv40ctx/gen.c tools/nv40ctx/ctxnv40.c
	$(Q)build/host/nv40ctx-gen hal/src/nvidia/ctxnv40.c $(NV40CTX_CHIPSETS)
	@echo "nv40ctx: hal/src/nvidia/ctxnv40.c for $(NV40CTX_CHIPSETS)"
.PHONY: nv40ctx
build/djgpp/libnvidia.a: $(NVIDIA_SRCS:%.c=build/djgpp/%.o)
	@rm -f $@
	$(DJAR) rcs $@ $^
# RetroGPU's device level (hal/include/rg, gl/docs/b1.md; docs/s3.md V3): the devices behind one table, the
# Matrox one on the HAL, the ViRGE/DX's on its layer and the memory one (gl/docs/b2.md); RGDEV drives them through
# the table alone.
RG_SRCS := hal/src/rg/device.c hal/src/rg/log.c hal/src/rg/glos.c hal/src/rg/mga.c hal/src/rg/mga_glos.c hal/src/rg/s3.c hal/src/rg/mem.c \
            hal/src/rg/vbe_soft.c hal/src/rg/nvidia.c hal/src/rg/rage.c hal/src/rg/radeon.c hal/src/rg/tribuf.c \
            hal/src/rg/savage.c hal/src/rg/sis.c hal/src/rg/rgpresent.c hal/src/rg/win_mga.c \
            hal/src/rg/win_radeon.c hal/src/rg/win_mem.c \
            hal/src/rg/glwin.c hal/src/rg/mga_glwin.c hal/src/rg/radeon_glwin.c hal/src/rg/3dlabs.c hal/src/rg/softwhy.c \
            hal/src/rg/pm2_glwin.c hal/src/rg/sis_glwin.c hal/src/rg/nv_glwin.c
$(RG_SRCS:%.c=build/djgpp/%.o): DJ_CFLAGS += -I$(GLOS)/include
build/djgpp/librg.a: $(RG_SRCS:%.c=build/djgpp/%.o)
	@rm -f $@
	$(DJAR) rcs $@ $^
DJ_SRC_RGDEV := tests/rg/rgdev.c tests/hal/sw2d.c build/djgpp/librg.a build/djgpp/libs3.a build/djgpp/libnvidia.a \
                build/djgpp/librage.a build/djgpp/libradeon.a build/djgpp/libsavage.a build/djgpp/lib3dlabs.a build/djgpp/libsis.a
DJ_SRC_VPROBE := tests/s3/vprobe.c hal/src/s3/clk.c
# The S3 Savage4 (docs/savage.md, the Savage4 plan): SPROBE, its PCI, extended registers, memory and VBE modes.
DJ_SRC_SPROBE := tests/savage/sprobe.c hal/src/savage/clk.c
SAVAGE_SRCS := hal/src/savage/chip.c hal/src/savage/bci.c hal/src/savage/cursor.c hal/src/savage/engine2d.c \
               hal/src/savage/tri.c hal/src/savage/tex.c
build/djgpp/libsavage.a: $(SAVAGE_SRCS:%.c=build/djgpp/%.o)
	@rm -f $@
	$(DJAR) rcs $@ $^
DJ_SRC_SBCI := tests/savage/sbci.c build/djgpp/libsavage.a
DJ_SRC_SFLIP := tests/savage/sflip.c build/djgpp/libsavage.a
DJ_SRC_STWOD := tests/savage/stwod.c tests/hal/sw2d.c build/djgpp/libsavage.a
DJ_SRC_STILE := tests/savage/stile.c build/djgpp/libsavage.a
DJ_SRC_STRI0 := tests/savage/stri0.c build/djgpp/libsavage.a
DJ_SRC_STEX := tests/savage/stex.c build/djgpp/libsavage.a
DJ_SRC_SMIP := tests/savage/smip.c build/djgpp/libsavage.a
DJ_SRC_SFMT := tests/savage/sfmt.c build/djgpp/libsavage.a
DJ_SRC_SDEPTH := tests/savage/sdepth.c build/djgpp/libsavage.a
DJ_SRC_SCOMB := tests/savage/scomb.c build/djgpp/libsavage.a
DJ_SRC_SBLEND := tests/savage/sblend.c build/djgpp/libsavage.a
DJ_SRC_SPERF := tests/savage/sperf.c build/djgpp/libsavage.a
DJ_SRC_SCURSOR := tests/savage/scursor.c build/djgpp/libsavage.a
# The 3Dlabs Permedia 2 (docs/3dlabs.md, the SiS 6326 and Permedia 2 plan's PM0): PM2PROBE, its PCI, region 0's
# control, memory and video registers, the RAMDAC, SR05/GR09, the VBE modes and the video BIOS (reads only).
DJ_SRC_PM2PROBE := tests/3dlabs/pm2probe.c
# PM2REGS: the engine's state as the next program finds it (InFIFOSpace, OutFIFOWords, the DMA, the graphics
# registers' modes while idle), reads alone: no BIOS call, no write (a killed program's Sync tag, docs/3dlabs.md).
DJ_SRC_PM2REGS := tests/3dlabs/pm2regs.c
# PM1: its register layer as a library of its own (the Savage4's shape): the FIFO and the Sync, the modes it sets
# itself (the timing generator, the pixel PLL, the RAMDAC; DMT's timings from hal/src/mode/timing.c), the display
# start, 2D through the rectangle primitive, the RAMDAC's cursor. PM2MODE (one mode, colour bars, the PLL and
# timings printed first; dry prints only), PM2TWOD (its 2D against sw2d.c at 8/16/32 bits), PM2FLIP and PM2CURS
# (watched).
3DLABS_SRCS := hal/src/3dlabs/chip.c hal/src/3dlabs/wait.c hal/src/3dlabs/fifo.c hal/src/3dlabs/mode.c hal/src/3dlabs/mclk.c hal/src/3dlabs/dma.c hal/src/3dlabs/engine2d.c hal/src/3dlabs/cursor.c \
               hal/src/3dlabs/tri.c hal/src/3dlabs/tex.c hal/src/3dlabs/width.c hal/src/mode/timing.c
build/djgpp/lib3dlabs.a: $(3DLABS_SRCS:%.c=build/djgpp/%.o)
	@rm -f $@
	$(DJAR) rcs $@ $^
DJ_SRC_PM2MODE := tests/3dlabs/pm2mode.c build/djgpp/lib3dlabs.a
DJ_SRC_PM2TWOD := tests/3dlabs/pm2twod.c tests/hal/sw2d.c build/djgpp/lib3dlabs.a
# PATTACH (docs/3dlabs.md, "The attach"): PM2TWOD's cases through the device GLOS's 3dlabs module attaches (pm2twod.c
# again, with PM2TWOD_ATTACH), at 8, 15, 16, 24 and 32 bits.
DJ_SRC_PATTACH := tests/3dlabs/pm2twod.c tests/hal/sw2d.c hal/src/rg/3dlabs_attach.c build/djgpp/lib3dlabs.a
DJ_SRC_PM2FLIP := tests/3dlabs/pm2flip.c build/djgpp/lib3dlabs.a
DJ_SRC_PM2CURS := tests/3dlabs/pm2curs.c build/djgpp/lib3dlabs.a
# PM2: 3D by register writes through the Delta unit (3dlabs/tri.h). PM2TRI0 (one Gouraud triangle, Z, one textured; the
# raster rule, the Delta's loads, Z's scale, Z15 + S1, culling, what s and t are in) and PM2TRI (VTRI's scenes, every
# blend code, the LUT's formats, the chroma test), both against tests/3dlabs/pm2ref.c.
DJ_SRC_PM2TRI0 := tests/3dlabs/pm2tri0.c tests/3dlabs/pm2ref.c build/djgpp/lib3dlabs.a
DJ_SRC_PM2TRI := tests/3dlabs/pm2tri.c tests/3dlabs/pm2ref.c build/djgpp/lib3dlabs.a
DJ_SRC_PM2FILL := tests/3dlabs/pm2fill.c build/djgpp/lib3dlabs.a
# PM2STALL: the engine stalled on purpose for GLOS's settle (hal/src/rg/settle.c) to take its RESET path at a kill:
# an input DMA transfer held at SuspendUntilFrameBlank with the timing generator off (text mode, or 640x480 with
# VideoControl's enable cleared), DMACount left not 0; GLOS's system VM, then glos kill.
DJ_SRC_PM2STALL := tests/3dlabs/pm2stall.c build/djgpp/lib3dlabs.a
# The SiS 6326 (docs/sis.md, the SiS 6326 and Permedia 2 plan): SISPROBE (SI0: PCI, the SR/CR registers, BAR2's
# relocated VGA ports, the VBE modes, the MMIO window as found; reads only but for the SR05/CR80 unlocks, put back).
DJ_SRC_SISPROBE := tests/sis/sisprobe.c
# SI1: its register layer, a library of its own as the Savage4's (chip, the Turbo Queue and waits, 2D, the cursor),
# and the probes: SISTWOD (its 2D against sw2d.c at 8, 15 and 16 bits; 24 by name), SISFLIP and SISCURS (watched), SIS8MB (the
# upper 4 MB through the 8 MB window, the engine and the display at and past 4 MB).
SIS_SRCS := hal/src/sis/chip.c hal/src/sis/queue.c hal/src/sis/engine2d.c hal/src/sis/cursor.c \
            hal/src/sis/tri.c hal/src/sis/tex.c hal/src/sis/recover.c
build/djgpp/libsis.a: $(SIS_SRCS:%.c=build/djgpp/%.o)
	@rm -f $@
	$(DJAR) rcs $@ $^
DJ_SRC_SISTWOD := tests/sis/sistwod.c tests/sis/sisrun.c tests/hal/sw2d.c build/djgpp/libsis.a
# SATTACH (docs/sis.md, "The attach"): SISTWOD's cases through the device GLOS's sis module attaches (sistwod.c again,
# with SISTWOD_ATTACH), at 8, 15, 16 and 24 bits; and GLOS's settle and drain (settle.c) on the card.
DJ_SRC_SATTACH := tests/sis/sistwod.c tests/sis/sisrun.c tests/hal/sw2d.c hal/src/rg/sis_attach.c hal/src/rg/settle.c \
                  build/djgpp/libsis.a
DJ_SRC_SISFLIP := tests/sis/sisflip.c tests/sis/sisrun.c build/djgpp/libsis.a
DJ_SRC_SISCURS := tests/sis/siscurs.c tests/sis/sisrun.c build/djgpp/libsis.a
DJ_SRC_SIS8MB := tests/sis/sis8mb.c tests/sis/sisrun.c build/djgpp/libsis.a
# (SISMMIO: where the 2D registers answer, through each MMIO window SR0B selects, SR27 D6 off and on; reads only)
DJ_SRC_SISMMIO := tests/sis/sismmio.c tests/sis/sisrun.c build/djgpp/libsis.a
# SI2: 3D by register writes. SISTRI0 (the first triangles: Gouraud, Z, a texture, the upper 4 MB, 15 and 8 bits)
# and SISTRI (VTRI's scenes against tests/sis/sisref.c's OpenGL reference); their names aren't the plan's STRI0
# and STRI, which are the Savage4's.
DJ_SRC_SISTRI0 := tests/sis/sistri0.c tests/sis/sisref.c tests/sis/sisrun.c build/djgpp/libsis.a
DJ_SRC_SISTRI := tests/sis/sistri.c tests/sis/sisref.c tests/sis/sisrun.c build/djgpp/libsis.a
# SISRESET: an engine found stuck (docs/sis.md, "The stuck engine"): its state read, recover.c's steps tried in
# turn until it reads idle, each logged; everything else put back as found.
DJ_SRC_SISRESET := tests/sis/sisreset.c tests/sis/sisrun.c build/djgpp/libsis.a
# SISWC (SI6): the CPU's writes to the card's memory timed and checked, for GLOS's write-combining setting (VWC's twin)
DJ_SRC_SISWC := tests/sis/siswc.c tests/sis/sisrun.c build/djgpp/libsis.a
# (SISWCM: the same without GLOS's window mark, so GLOS runs it in a machine rather than the system VM)
DJ_SRC_SISWCM := $(DJ_SRC_SISWC)
# ELCRPROB: whether the video BIOS's mode sets rewrite the chipset's ELCR (4D0h/4D1h, IRQ lines' edge or level): the
# P3's network death at GLOS's desktop start (docs/sis.md); reads, the BIOS's 4F02h and mode 3, and the ELCR put back.
DJ_SRC_ELCRPROB := tests/sis/elcrprobe.c
# GLOS's window mark (GLOS-GLW in .data): GLOS (API 2.22 on) runs an unmarked DOS program in an NDOS machine whose VGA
# ports are virtual until it goes full screen; the probes that drive a card's registers carry the mark and run in
# GLOS's system VM with the card's own ports (tests/3dlabs/pm2util.h, tests/sis/sisrun.c, sisprobe.c,
# tests/rg/rgdev.c). `make glw-check` builds them and checks each carries it (the string, its NUL and version 1: the
# mark itself, not a message naming it).
GLW_EXES := $(addprefix build/djgpp/,PM2PROBE.EXE PM2REGS.EXE PM2MODE.EXE PM2TWOD.EXE PATTACH.EXE PM2FLIP.EXE PM2CURS.EXE PM2TRI0.EXE \
            PM2TRI.EXE PM2FILL.EXE PM2STALL.EXE SISPROBE.EXE SISTWOD.EXE SISFLIP.EXE SISCURS.EXE SIS8MB.EXE \
            SISMMIO.EXE SISRESET.EXE SISTRI0.EXE SISTRI.EXE SISWC.EXE ELCRPROB.EXE RGDEV.EXE RATTACH.EXE R5STUCK.EXE \
            R3STUCK.EXE SATTACH.EXE)
.PHONY: glw-check
glw-check: $(GLW_EXES)
	@for f in $(GLW_EXES); do n=$$(grep -caP 'GLOS-GLW\x00\x01' $$f); echo "$$f GLOS-GLW x$$n"; \
	  [ $$n -gt 0 ] || exit 1; done
# The fleet session (GLOSBench's fleet/, every PCI/AGP card in the Tualatin in turn): every DOS program a card's visit
# sends from this tree, built in one go: the identity and clock readers (ROMDUMP, each family's probe: VPROBE-CLK,
# SPROBE-CLK, RPROBE-CLK, DPROBE-CLK, NPROBE-CLK, SISPROBE-CLK, PM2PROBE-MCLK, CLKINFO), the health probes (2D and
# first triangles, RGDEV), the write-combining checks, the watched flip and cursor tests, Glide's conformance and the
# replays' player with the OVL. DOS-GL's conformance programs and CPURATE are gl/'s (make -C gl conform-dos cpurate).
FLEET_EXES := $(addprefix build/djgpp/,ROMDUMP.EXE CLKINFO.EXE TWODTEST.EXE WARPTRI.EXE VPROBE.EXE VTWOD.EXE VTRI.EXE \
              VWC.EXE VFLIP.EXE SPROBE.EXE STWOD.EXE STRI0.EXE SPERF.EXE SFLIP.EXE SCURSOR.EXE NPROBE.EXE NTWOD.EXE \
              NTRI0.EXE DCEL0.EXE NSHOW.EXE RPROBE.EXE RTWOD.EXE RTRI0.EXE RFLIP.EXE DPROBE.EXE DTWOD.EXE DTRI0.EXE \
              DWC.EXE DFLIP.EXE DCURSOR.EXE SISPROBE.EXE SISTWOD.EXE SISTRI0.EXE SISWC.EXE SISFLIP.EXE SISCURS.EXE \
              PM2PROBE.EXE PM2TWOD.EXE PM2TRI0.EXE PM2FILL.EXE PM2FLIP.EXE PM2CURS.EXE RGDEV.EXE) \
              build/ow/dos/CONFORM.EXE build/ow/dos/GLPLAY.EXE build/ow/dos/SERSAY.COM build/ow/GLIDE2X.OVL
fleet-exes: $(FLEET_EXES)
	@echo "fleet-exes: $(words $(FLEET_EXES)) programs"
.PHONY: fleet-exes
# The Riva TNT2 (docs/nvidia.md): NPROBE (T0: PCI, the chip's ID, memory and clock registers, the BIOS's modes; reads only).
DJ_SRC_NPROBE := tests/nvidia/nprobe.c
# NPRAMIN (the NV1x's Q1, docs/nv10.md: where the instance memory lands in video memory; three words marked and put back).
DJ_SRC_NPRAMIN := tests/nvidia/npramin.c
# DCEL0 (the NV1x's Q3: Celsius, 0x96, set up as Mesa's NV11 driver was captured doing on bench E; one triangle).
DJ_SRC_DCEL0 := tests/nvidia/dcel0.c build/djgpp/libnvidia.a
# DRK0 (the NV34's FX3: Rankine, 0x0697, with nouveau's context image; one triangle).
DJ_SRC_DRK0 := tests/nvidia/drk0.c build/djgpp/libnvidia.a
DJ_SRC_DRK1 := tests/nvidia/drk1.c build/djgpp/libnvidia.a
DJ_SRC_DRK2 := tests/nvidia/drk2.c build/djgpp/libnvidia.a
DJ_SRC_DCEL1 := tests/nvidia/dcel1.c build/djgpp/libnvidia.a
# DCFOG (the NV1x's Q4: what Celsius does with a vertex's fog value, by mode and coefficients; interpolation).
DJ_SRC_DCFOG := tests/nvidia/dcfog.c build/djgpp/libnvidia.a
# DCGUARD (the NV1x's Q4: how far off the screen Celsius draws a vertex right: its guard band).
DJ_SRC_DCGUARD := tests/nvidia/dcguard.c build/djgpp/libnvidia.a
# DCPERF (the NV1x's Q4: what Celsius's draws, state changes and fill cost).
DJ_SRC_DCPERF := tests/nvidia/dcperf.c build/djgpp/libnvidia.a
# DCFILL (the NV1x's Q4: what Celsius's pixels cost, state by state).
DJ_SRC_DCFILL := tests/nvidia/dcfill.c build/djgpp/libnvidia.a
# DCTEXC (the NV1x's Q4: Celsius's texture cache against texels the CPU rewrites).
DJ_SRC_DCTEXC := tests/nvidia/dctexc.c build/djgpp/libnvidia.a
# NREGS (the NV1x's Q4 speed: its set-up registers after the layer's set-up, to compare with nouveau's).
DJ_SRC_NREGS := tests/nvidia/nregs.c build/djgpp/libnvidia.a
# DCTNL (the NV1x's Q5: Celsius's own transform against the CPU's path: perspective, the near plane, fog).
DJ_SRC_DCTNL := tests/nvidia/dctnl.c build/djgpp/libnvidia.a
# NTWOD (T1: the first 2D, fills and copies, against sw2d.c).
DJ_SRC_NTWOD := tests/nvidia/ntwod.c tests/hal/sw2d.c build/djgpp/libnvidia.a
# NTRI0 (T2's bring-up: the 3D objects and one Gouraud triangle).
DJ_SRC_NTRI0 := tests/nvidia/ntri0.c build/djgpp/libnvidia.a
# NRASTER: the raster line (PCRTC 0x600808) for triple buffering (rg/tribuf.h); reads only.
DJ_SRC_NRASTER := tests/nvidia/nraster.c build/djgpp/libnvidia.a
DJ_SRC_NSPLIT := tests/nvidia/nsplit.c build/djgpp/libnvidia.a
# NTRI (T2: VTRI's scenes against OpenGL's rules on the TNT2).
DJ_SRC_NTRI := tests/nvidia/ntri.c build/djgpp/libnvidia.a
DJ_SRC_NTRI32 := tests/nvidia/ntri32.c build/djgpp/libnvidia.a
DJ_SRC_NSHOW := tests/nvidia/nshow.c build/djgpp/libnvidia.a
DJ_SRC_STEAL := tests/nvidia/steal.c
# The ATI Rage 128 Pro (docs/rage.md): RPROBE (R0: PCI and AGP, the configuration, memory, CRTC and engine
# registers, the PLLs, the video BIOS's PLL table, the BIOS's modes; reads only, but for the clock index, put back).
DJ_SRC_RPROBE := tests/rage/rprobe.c hal/src/rage/clk.c
# The ATI Radeon 7000 / VE (docs/radeon.md): DPROBE (RD0: PCI and AGP, the configuration, memory, CRTC, engine and
# command processor registers, the PLLs with the RV100's 5 ms, the BIOS's modes; reads only).
DJ_SRC_DPROBE := tests/radeon/dprobe.c hal/src/radeon/clk.c
# AGPPROBE (docs/radeon.md's AGP part: the host bridge's AGP, aperture and GART, the AGP bridge, the card's AGP
# registers, where the program runs and what DGL_RADEON_AGP would do; reads only).
DJ_SRC_AGPPROBE := tests/radeon/agpprobe.c
# DTWOD (RD1: the 2D engine against sw2d.c at 8, 16 and 32 bits) and DFLIP (when the start is taken, watched).
DJ_SRC_DTWOD := tests/radeon/dtwod.c tests/hal/sw2d.c build/djgpp/libradeon.a
# RATTACH (docs/radeon.md, "The attach"): DTWOD's cases through the device GLOS's radeon module attaches (dtwod.c again,
# with DTWOD_ATTACH), at 8, 16 and 32 bits.
DJ_SRC_RATTACH := tests/radeon/dtwod.c tests/hal/sw2d.c hal/src/rg/radeon_attach.c build/djgpp/libradeon.a
DJ_SRC_DFLIP := tests/radeon/dflip.c build/djgpp/libradeon.a
DJ_SRC_DMEM := tests/radeon/dmem.c build/djgpp/libradeon.a
DJ_SRC_DCOPY := tests/radeon/dcopy.c build/djgpp/libradeon.a
# DTRI0 (RD2: three Gouraud triangles by plain register writes: coverage, colours, depth).
DJ_SRC_DTRI0 := tests/radeon/dtri0.c build/djgpp/libradeon.a
# DTRI3 (RX2: the R300 family's first Gouraud triangle by plain register writes: coverage, colours).
DJ_SRC_DTRI3 := tests/radeon/dtri3.c build/djgpp/libradeon.a
# DTRI (RD2: RTRI's scenes against OpenGL's rules: Gouraud, Z, blending, textures, fog).
DJ_SRC_DTRI := tests/radeon/dtri.c build/djgpp/libradeon.a
# R5STUCK (docs/radeon.md, "The R500's reset"): the R500's engine stopped mid-frame on purpose, then GLOS's settle on it,
# this tree's and main 324ae49's (GLOS main f8346a28's: its settle.c taken from git and built beside, its entries
# renamed rg_engine_settle_old and rg_engine_drain_old), and DOS-GL's recovery.
R5STUCK_OLD := 324ae49
build/djgpp/r5stuck/settle_old.c:
	@mkdir -p $(dir $@)
	$(Q)git show $(R5STUCK_OLD):hal/src/rg/settle.c > $@
build/djgpp/r5stuck/settle_old.o: build/djgpp/r5stuck/settle_old.c
	$(Q)echo "  DJCC    $< ($(R5STUCK_OLD)'s settle.c)"
	$(Q)$(DJCC) $(DJ_CFLAGS) -Drg_engine_settle=rg_engine_settle_old -Drg_engine_drain=rg_engine_drain_old -c -o $@ $<
DJ_SRC_R5STUCK := tests/radeon/r5stuck.c hal/src/rg/settle.c build/djgpp/r5stuck/settle_old.o build/djgpp/libradeon.a
# R3STUCK (docs/radeon.md, "The R300 and R400 families' reset"): the same for the RV350, RV370, RV380 and RV410 (its
# status RV3STAT's reads, folded in), with main 37e55dd's settle.c (GLOS main 0016dbb2's: no GA bit for these
# families) built beside as rg_engine_settle_old (and its rg_settle_r500_status renamed).
R3STUCK_OLD := 37e55dd
build/djgpp/r3stuck/settle_old.c:
	@mkdir -p $(dir $@)
	$(Q)git show $(R3STUCK_OLD):hal/src/rg/settle.c > $@
build/djgpp/r3stuck/settle_old.o: build/djgpp/r3stuck/settle_old.c hal/include/radeon/r500reset.h
	$(Q)echo "  DJCC    $< ($(R3STUCK_OLD)'s settle.c)"
	$(Q)$(DJCC) $(DJ_CFLAGS) -Drg_engine_settle=rg_engine_settle_old -Drg_engine_drain=rg_engine_drain_old \
	            -Drg_settle_r500_status=rg_settle_r500_status_old -c -o $@ $<
DJ_SRC_R3STUCK := tests/radeon/r3stuck.c hal/src/rg/settle.c build/djgpp/r3stuck/settle_old.o build/djgpp/libradeon.a
# DMIP (which mipmap level the chip takes, by footprint).
DJ_SRC_DMIP := tests/radeon/dmip.c build/djgpp/libradeon.a
# DTRI32 (8888 with Z24S8: coverage, Z, blending, the stencil, the alpha test, three texture units).
DJ_SRC_DTRI32 := tests/radeon/dtri32.c build/djgpp/libradeon.a
# DWC (the CPU's writes to the frame buffer timed: for GLOS's write-combining setting).
DJ_SRC_DWC := tests/radeon/dwc.c build/djgpp/libradeon.a
# DCURSOR (the hardware cursor moved in a circle, for someone watching).
DJ_SRC_DCURSOR := tests/radeon/dcursor.c build/djgpp/libradeon.a
# DTCL0 (X3, gl/docs/dx7.md: the 7500's transform engine's first triangles, from an array in video memory).
DJ_SRC_DTCL0 := tests/radeon/dtcl0.c build/djgpp/libradeon.a
# DTCL2 (the R200 T&L plan's RT1: the RV280's transform engine through r200tcl.c, DTCL0's scene).
DJ_SRC_DTCL2 := tests/radeon/dtcl2.c build/djgpp/libradeon.a
# RTWOD (R1: the 2D engine against sw2d.c at 8, 16 and 32 bits) and RFLIP (when the start is taken, watched).
DJ_SRC_RTWOD := tests/rage/rtwod.c tests/hal/sw2d.c build/djgpp/librage.a
DJ_SRC_RFLIP := tests/rage/rflip.c build/djgpp/librage.a
# RTRI0 (R2's bring-up: the CCE, the 3D context, Gouraud triangles with Z, against a reference).
DJ_SRC_RTRI0 := tests/rage/rtri0.c build/djgpp/librage.a
# RTRI (R2's exit: NTRI's scenes against OpenGL's rules through the CCE).
DJ_SRC_RTRI := tests/rage/rtri.c build/djgpp/librage.a
DJ_SRC_RMIP := tests/rage/rmip.c build/djgpp/librage.a
DJ_SRC_RTRI32 := tests/rage/rtri32.c build/djgpp/librage.a
DJ_SRC_RRINGP := tests/rage/rringp.c build/djgpp/librage.a
DJ_SRC_RPIO := tests/rage/rpio.c build/djgpp/librage.a
DJ_SRC_VTWOD := tests/s3/vtwod.c tests/hal/sw2d.c build/djgpp/libs3.a
DJ_SRC_VTRI := tests/s3/vtri.c build/djgpp/libs3.a
# VATTACH (docs/s3.md, "The attach"): VTWOD's cases through the device GLOS's s3 module attaches (vtwod.c again, with
# VTWOD_ATTACH).
DJ_SRC_VATTACH := tests/s3/vtwod.c tests/hal/sw2d.c hal/src/rg/s3_attach.c build/djgpp/libs3.a
# VFLIP (V5's W1: when the chip takes a display start, for someone watching: steady colour or black flashes).
DJ_SRC_VFLIP := tests/s3/vflip.c build/djgpp/libs3.a
# VWC: what the CPU's writes to the ViRGE's frame buffer cost, for GLOS's write-combining setting (as DWC's).
DJ_SRC_VWC := tests/s3/vwc.c build/djgpp/libs3.a
# VMODE24: GLOS's own 24-bit packed mode (hal/src/s3/mode.c's virge_mode_set24, through the streams processor) set
# over a BIOS mode, the 2D engine's picture at 24 bits read back and, in Loop A, off the emulated monitor.
DJ_SRC_VMODE24 := tests/s3/vmode24.c tests/hal/sw2d.c hal/src/s3/mode.c hal/src/mode/timing.c build/djgpp/libs3.a
# VSCAN: the emulated monitor's picture against the card's memory at the BIOS's modes, GLOS's own timing and the attach,
# with the registers that drive the scan-out (GLOS's black 800x600x16 desktop in 86Box's captures, 2026-12-20).
DJ_SRC_VSCAN := tests/s3/vscan.c hal/src/rg/s3_attach.c hal/src/s3/mode.c hal/src/mode/timing.c build/djgpp/libs3.a
build/djgpp/HOOKS.EXE: tests/hal/hooks.c
build/djgpp/SCALE.EXE: tests/hal/scale.c
build/djgpp/HELLO.EXE: tests/shim/hello.c
build/djgpp/PROBE.EXE: tests/hal/probe.c
build/djgpp/TWODTEST.EXE: tests/hal/twodtest.c tests/hal/sw2d.c tests/hal/sw2d.h
build/djgpp/WARPTRI.EXE: tests/hal/warptri.c
build/djgpp/G4COST.EXE: tests/hal/g4cost.c
build/djgpp/CLKINFO.EXE: tests/hal/clkinfo.c
build/djgpp/CLKSET.EXE: tests/hal/clkset.c
build/djgpp/MODETEST.EXE: tests/hal/modetest.c
build/djgpp/RSTTEST.EXE: tests/hal/rsttest.c
build/djgpp/RSTMEM.EXE: tests/hal/rstmem.c
build/djgpp/G450MEM.EXE: tests/hal/g450mem.c
build/djgpp/ROMDUMP.EXE: tests/hal/romdump.c
build/djgpp/VRAMBUS.EXE: tests/hal/vrambus.c
build/djgpp/FOGPROBE.EXE: tests/hal/fogprobe.c
build/djgpp/CLOCKMON.EXE: tests/hal/clockmon.c
build/djgpp/MSPLIT.EXE: tests/hal/msplit.c
build/djgpp/VPROBE.EXE: tests/s3/vprobe.c hal/src/s3/clk.c hal/include/s3/clk.h
build/djgpp/SPROBE.EXE: tests/savage/sprobe.c hal/src/savage/clk.c hal/include/savage/clk.h
build/djgpp/SBCI.EXE: tests/savage/sbci.c build/djgpp/libsavage.a
build/djgpp/SFLIP.EXE: tests/savage/sflip.c build/djgpp/libsavage.a
build/djgpp/STILE.EXE: tests/savage/stile.c build/djgpp/libsavage.a
build/djgpp/STRI0.EXE: tests/savage/stri0.c build/djgpp/libsavage.a
build/djgpp/STEX.EXE: tests/savage/stex.c build/djgpp/libsavage.a
build/djgpp/SMIP.EXE: tests/savage/smip.c build/djgpp/libsavage.a
build/djgpp/SFMT.EXE: tests/savage/sfmt.c build/djgpp/libsavage.a
build/djgpp/SDEPTH.EXE: tests/savage/sdepth.c build/djgpp/libsavage.a
build/djgpp/SCOMB.EXE: tests/savage/scomb.c build/djgpp/libsavage.a
build/djgpp/SBLEND.EXE: tests/savage/sblend.c build/djgpp/libsavage.a
build/djgpp/SPERF.EXE: tests/savage/sperf.c build/djgpp/libsavage.a
build/djgpp/STWOD.EXE: tests/savage/stwod.c tests/hal/sw2d.c tests/hal/sw2d.h build/djgpp/libsavage.a
build/djgpp/STWOD.EXE: DJ_CFLAGS += -Itests/hal
build/djgpp/SCURSOR.EXE: tests/savage/scursor.c build/djgpp/libsavage.a
build/djgpp/PM2PROBE.EXE: tests/3dlabs/pm2probe.c
build/djgpp/PM2REGS.EXE: tests/3dlabs/pm2regs.c hal/include/3dlabs/regs_pm2.h
build/djgpp/PM2MODE.EXE: tests/3dlabs/pm2mode.c tests/3dlabs/pm2util.h build/djgpp/lib3dlabs.a
build/djgpp/PM2TWOD.EXE: tests/3dlabs/pm2twod.c tests/3dlabs/pm2util.h tests/hal/sw2d.c tests/hal/sw2d.h build/djgpp/lib3dlabs.a
build/djgpp/PM2TWOD.EXE: DJ_CFLAGS += -Itests/hal
build/djgpp/PATTACH.EXE: tests/3dlabs/pm2twod.c tests/3dlabs/pm2util.h tests/hal/sw2d.c tests/hal/sw2d.h \
                         hal/src/rg/3dlabs_attach.c hal/include/rg/3dlabs_dev.h build/djgpp/lib3dlabs.a
build/djgpp/PATTACH.EXE: DJ_CFLAGS += -Itests/hal -DPM2TWOD_ATTACH
build/djgpp/PM2FLIP.EXE: tests/3dlabs/pm2flip.c tests/3dlabs/pm2util.h build/djgpp/lib3dlabs.a
build/djgpp/PM2CURS.EXE: tests/3dlabs/pm2curs.c tests/3dlabs/pm2util.h build/djgpp/lib3dlabs.a
build/djgpp/PM2TRI0.EXE: tests/3dlabs/pm2tri0.c tests/3dlabs/pm2ref.c tests/3dlabs/pm2ref.h tests/3dlabs/pm23d.h tests/3dlabs/pm2util.h \
                         build/djgpp/lib3dlabs.a
build/djgpp/PM2FILL.EXE: tests/3dlabs/pm2fill.c tests/3dlabs/pm2util.h build/djgpp/lib3dlabs.a
build/djgpp/PM2STALL.EXE: tests/3dlabs/pm2stall.c tests/3dlabs/pm2util.h build/djgpp/lib3dlabs.a
build/djgpp/PM2TRI.EXE: tests/3dlabs/pm2tri.c tests/3dlabs/pm2ref.c tests/3dlabs/pm2ref.h tests/3dlabs/pm23d.h tests/3dlabs/pm2util.h \
                        build/djgpp/lib3dlabs.a
build/djgpp/SISPROBE.EXE: tests/sis/sisprobe.c
build/djgpp/ELCRPROB.EXE: tests/sis/elcrprobe.c
SIS_RUN := tests/sis/sisrun.c tests/sis/sisrun.h build/djgpp/libsis.a
build/djgpp/SISTWOD.EXE: tests/sis/sistwod.c tests/hal/sw2d.c tests/hal/sw2d.h $(SIS_RUN)
build/djgpp/SISTWOD.EXE: DJ_CFLAGS += -Itests/hal
build/djgpp/SATTACH.EXE: tests/sis/sistwod.c tests/hal/sw2d.c tests/hal/sw2d.h hal/src/rg/sis_attach.c hal/src/rg/settle.c \
                         hal/include/rg/sis_dev.h hal/include/rg/device.h hal/include/rg/settle.h $(SIS_RUN)
build/djgpp/SATTACH.EXE: DJ_CFLAGS += -Itests/hal -DSISTWOD_ATTACH
build/djgpp/SISFLIP.EXE: tests/sis/sisflip.c $(SIS_RUN)
build/djgpp/SISCURS.EXE: tests/sis/siscurs.c $(SIS_RUN)
build/djgpp/SIS8MB.EXE: tests/sis/sis8mb.c $(SIS_RUN)
build/djgpp/SISMMIO.EXE: tests/sis/sismmio.c $(SIS_RUN)
build/djgpp/SISTRI0.EXE: tests/sis/sistri0.c tests/sis/sisref.c tests/sis/sisref.h $(SIS_RUN)
build/djgpp/SISTRI.EXE: tests/sis/sistri.c tests/sis/sisref.c tests/sis/sisref.h $(SIS_RUN)
build/djgpp/SISRESET.EXE: tests/sis/sisreset.c $(SIS_RUN)
build/djgpp/SISWC.EXE: tests/sis/siswc.c $(SIS_RUN)
build/djgpp/SISWCM.EXE: tests/sis/siswc.c $(SIS_RUN)
build/djgpp/SISWCM.EXE: DJ_CFLAGS += -DSISRUN_NO_GLW
build/djgpp/NPROBE.EXE: tests/nvidia/nprobe.c
build/djgpp/NPRAMIN.EXE: tests/nvidia/npramin.c
build/djgpp/DCEL0.EXE: tests/nvidia/dcel0.c build/djgpp/libnvidia.a
build/djgpp/DRK0.EXE: tests/nvidia/drk0.c build/djgpp/libnvidia.a
build/djgpp/DRK1.EXE: tests/nvidia/drk1.c build/djgpp/libnvidia.a
build/djgpp/DRK2.EXE: tests/nvidia/drk2.c build/djgpp/libnvidia.a
build/djgpp/DCEL1.EXE: tests/nvidia/dcel1.c build/djgpp/libnvidia.a
build/djgpp/DCFOG.EXE: tests/nvidia/dcfog.c build/djgpp/libnvidia.a
build/djgpp/DCGUARD.EXE: tests/nvidia/dcguard.c build/djgpp/libnvidia.a
build/djgpp/DCPERF.EXE: tests/nvidia/dcperf.c build/djgpp/libnvidia.a
build/djgpp/DCFILL.EXE: tests/nvidia/dcfill.c build/djgpp/libnvidia.a
build/djgpp/DCTEXC.EXE: tests/nvidia/dctexc.c build/djgpp/libnvidia.a
build/djgpp/NREGS.EXE: tests/nvidia/nregs.c build/djgpp/libnvidia.a
build/djgpp/DCTNL.EXE: tests/nvidia/dctnl.c build/djgpp/libnvidia.a
build/djgpp/NTWOD.EXE: tests/nvidia/ntwod.c tests/hal/sw2d.c tests/hal/sw2d.h build/djgpp/libnvidia.a
build/djgpp/NTWOD.EXE: DJ_CFLAGS += -Itests/hal
build/djgpp/NTRI0.EXE: tests/nvidia/ntri0.c build/djgpp/libnvidia.a
build/djgpp/NRASTER.EXE: tests/nvidia/nraster.c build/djgpp/libnvidia.a
build/djgpp/NSPLIT.EXE: tests/nvidia/nsplit.c build/djgpp/libnvidia.a
build/djgpp/NTRI.EXE: tests/nvidia/ntri.c build/djgpp/libnvidia.a
build/djgpp/NTRI32.EXE: tests/nvidia/ntri32.c build/djgpp/libnvidia.a
build/djgpp/NSHOW.EXE: tests/nvidia/nshow.c build/djgpp/libnvidia.a
build/djgpp/STEAL.EXE: tests/nvidia/steal.c
build/djgpp/RPROBE.EXE: tests/rage/rprobe.c hal/src/rage/clk.c hal/include/rage/clk.h
build/djgpp/DPROBE.EXE: tests/radeon/dprobe.c hal/src/radeon/clk.c hal/include/radeon/clk.h
build/djgpp/AGPPROBE.EXE: tests/radeon/agpprobe.c hal/src/agp.c hal/include/mga/agp.h
build/djgpp/DTWOD.EXE: tests/radeon/dtwod.c tests/hal/sw2d.c tests/hal/sw2d.h build/djgpp/libradeon.a
build/djgpp/DTWOD.EXE: DJ_CFLAGS += -Itests/hal
build/djgpp/RATTACH.EXE: tests/radeon/dtwod.c tests/hal/sw2d.c tests/hal/sw2d.h hal/src/rg/radeon_attach.c \
                         hal/include/rg/radeon_dev.h hal/include/rg/device.h build/djgpp/libradeon.a
build/djgpp/RATTACH.EXE: DJ_CFLAGS += -Itests/hal -DDTWOD_ATTACH
build/djgpp/DFLIP.EXE: tests/radeon/dflip.c build/djgpp/libradeon.a
build/djgpp/DMEM.EXE: tests/radeon/dmem.c build/djgpp/libradeon.a
build/djgpp/DCOPY.EXE: tests/radeon/dcopy.c build/djgpp/libradeon.a
build/djgpp/DTRI0.EXE: tests/radeon/dtri0.c build/djgpp/libradeon.a
build/djgpp/DTRI3.EXE: tests/radeon/dtri3.c build/djgpp/libradeon.a
build/djgpp/DTRI.EXE: tests/radeon/dtri.c build/djgpp/libradeon.a
build/djgpp/R5STUCK.EXE: tests/radeon/r5stuck.c hal/src/rg/settle.c hal/include/rg/settle.h hal/include/radeon/r500reset.h \
                          build/djgpp/r5stuck/settle_old.o build/djgpp/libradeon.a
build/djgpp/R3STUCK.EXE: tests/radeon/r3stuck.c tests/radeon/r3tries.h hal/src/rg/settle.c hal/include/rg/settle.h hal/include/radeon/r500reset.h \
                          build/djgpp/r3stuck/settle_old.o build/djgpp/libradeon.a
build/djgpp/DMIP.EXE: tests/radeon/dmip.c build/djgpp/libradeon.a
build/djgpp/DTRI32.EXE: tests/radeon/dtri32.c build/djgpp/libradeon.a
build/djgpp/DWC.EXE: tests/radeon/dwc.c build/djgpp/libradeon.a
build/djgpp/DCURSOR.EXE: tests/radeon/dcursor.c build/djgpp/libradeon.a
build/djgpp/DTCL0.EXE: tests/radeon/dtcl0.c build/djgpp/libradeon.a
build/djgpp/DTCL2.EXE: tests/radeon/dtcl2.c build/djgpp/libradeon.a
build/djgpp/RTWOD.EXE: tests/rage/rtwod.c tests/hal/sw2d.c tests/hal/sw2d.h build/djgpp/librage.a
build/djgpp/RTWOD.EXE: DJ_CFLAGS += -Itests/hal
build/djgpp/RFLIP.EXE: tests/rage/rflip.c build/djgpp/librage.a
build/djgpp/RTRI0.EXE: tests/rage/rtri0.c build/djgpp/librage.a
build/djgpp/RTRI.EXE: tests/rage/rtri.c build/djgpp/librage.a
build/djgpp/RMIP.EXE: tests/rage/rmip.c build/djgpp/librage.a
build/djgpp/RTRI32.EXE: tests/rage/rtri32.c build/djgpp/librage.a
build/djgpp/RRINGP.EXE: tests/rage/rringp.c build/djgpp/librage.a
build/djgpp/RPIO.EXE: tests/rage/rpio.c build/djgpp/librage.a
build/djgpp/VTWOD.EXE: tests/s3/vtwod.c tests/hal/sw2d.c tests/hal/sw2d.h build/djgpp/libs3.a
build/djgpp/VTWOD.EXE: DJ_CFLAGS += -Itests/hal
build/djgpp/VATTACH.EXE: tests/s3/vtwod.c tests/hal/sw2d.c tests/hal/sw2d.h hal/src/rg/s3_attach.c build/djgpp/libs3.a
build/djgpp/VATTACH.EXE: DJ_CFLAGS += -Itests/hal -DVTWOD_ATTACH
build/djgpp/VTRI.EXE: tests/s3/vtri.c build/djgpp/libs3.a
build/djgpp/VFLIP.EXE: tests/s3/vflip.c build/djgpp/libs3.a
build/djgpp/VWC.EXE: tests/s3/vwc.c build/djgpp/libs3.a
build/djgpp/VMODE24.EXE: tests/s3/vmode24.c tests/hal/sw2d.c tests/hal/sw2d.h hal/src/s3/mode.c hal/include/s3/mode.h \
                         hal/include/s3/regs_virge.h hal/src/mode/timing.c build/djgpp/libs3.a
build/djgpp/VMODE24.EXE: DJ_CFLAGS += -Itests/hal
build/djgpp/VSCAN.EXE: tests/s3/vscan.c hal/src/rg/s3_attach.c hal/src/s3/mode.c hal/include/s3/mode.h \
                       hal/include/s3/regs_virge.h hal/src/mode/timing.c build/djgpp/libs3.a
build/djgpp/RGDEV.EXE: tests/rg/rgdev.c tests/hal/sw2d.c tests/hal/sw2d.h build/djgpp/librg.a build/djgpp/libs3.a build/djgpp/libnvidia.a \
                       build/djgpp/librage.a build/djgpp/libradeon.a build/djgpp/libsavage.a build/djgpp/lib3dlabs.a build/djgpp/libsis.a
build/djgpp/RGDEV.EXE: DJ_CFLAGS += -Itests/hal
build/djgpp/STACKPG.EXE: tests/shim/stackpg.c
build/djgpp/MOUSETST.EXE: tests/shim/mousetst.c
build/djgpp/JOYTEST.EXE: tests/shim/joytest.c
build/djgpp/SBBEEP.EXE: tests/shim/sbbeep.c
build/djgpp/ESDAC.EXE: tests/shim/esdac.c
build/djgpp/FPCHECK.EXE: tests/hal/fpcheck.c tests/unit/fpcheck.inc hal/include/mga/fp.h hal/include/mga/setupconv.h
dostests-djgpp: build/djgpp/HELLO.EXE build/djgpp/PROBE.EXE build/djgpp/HOOKS.EXE build/djgpp/SCALE.EXE \
                build/djgpp/STACKPG.EXE build/djgpp/MOUSETST.EXE build/djgpp/JOYTEST.EXE build/djgpp/SBBEEP.EXE \
                build/djgpp/FPCHECK.EXE build/djgpp/TWODTEST.EXE
.PHONY: dostests-djgpp

# The FISTP float-to-integer helpers on both DOS compilers, in 86Box
# (tests/hal/fpcheck.c; the host builds run the same checks in tests-host).
loopa-fpcheck: dostests build/djgpp/FPCHECK.EXE
	@set -e; for b in ow djgpp; do \
	  exe=build/$$b/dos/FPCHECK.EXE; [ $$b = djgpp ] && exe=build/djgpp/FPCHECK.EXE; \
	  $(DEV) $(PYTHON) tools/loopa/run.py --name fpcheck-$$b --exe $$exe --idle 60 --timeout 300 >/dev/null || true; \
	  got=$$(cat out/fpcheck-$$b/status); grep -ah 'HX-TEST fpcheck' out/fpcheck-$$b/serial.log || true; \
	  if [ "$$got" != PASS ]; then echo "loopa-fpcheck: $$b: $$got"; exit 1; fi; done; \
	echo "loopa-fpcheck: Watcom and DJGPP pass"
.PHONY: loopa-fpcheck


# ---- Host tests ----------------------------------------------------------
include tests/unit/unit.mk

clean:
	rm -rf build out

help:
	@echo "runtime        build build/ow/GLIDE2X.OVL (default)"
	@echo "runtime-prof   build build/ow-prof/GLIDE2X.OVL with stage timers (MGL-PROF)"
	@echo "check-exports  verify module name and exported names against the games"
	@echo "check-clib     verify the DLL links only self-contained C-library code"
	@echo "tests-host     build and run host unit tests"
	@echo "bench-check    Loop B's run.py on the host (no bench PC)"
	@echo "hal-ow|hal-djgpp|hal-host   build the shared HAL for each toolchain"
	@echo "header         regenerate glide/include/glide/glide2.h from glide/abi/"
	@echo "setup-ow|setup-djgpp        install pinned toolchains"
	@echo "setup-nasm                  build the pinned NASM (Build engine assembly for gl/tools/duke3d)"
	@echo "loopa TEST=..  run a DOS test in 86Box (see tools/loopa)"
	@echo "conform-ci     the Glide conformance suite on every card (glide/tools/conform)"
	@echo "vgakeep        MGAGLIDE vga_keep=1 keeps the VGA's 256 KB: VGAKEEP.EXE on the Matrox cards in Loop A"
	@echo "refresh        Glide's refresh after a game's own VGA writes: REFRESH.EXE --quick on the Matrox cards"
	@echo "fleet-exes     every DOS program a fleet visit sends (GLOSBench's fleet/: probes, clock readers, Glide)"
	@echo "86box          the pinned, locally patched 86Box every part's Loop A runs"
	@echo "gl-TARGET      a DOS-GL target in gl/ (make gl-lib, make gl-conform CARD=g400; make gl-help lists them)"
	@echo "tools/regress.sh host|smoke|merge   the regression of every part"

# DOS-GL (gl/) has its own Makefile: gl-TARGET runs TARGET there.
gl-%:
	$(MAKE) -C gl $*

-include $(shell find build -name '*.d' -type f 2>/dev/null)

# ---- Loop A (86Box) ------------------------------------------------------
.PHONY: 86box loopa loopa-selftest loopa-cfgcheck loopa-selftest-ext bench-check box86-key box86-path
86box:
	$(DEV) tools/86box/build.sh
# (the key and the path of the 86Box build this tree's Loop A runs, printed alone: no build, nothing written, so in
# a read-only snapshot too; for dgk's tools/remote.sh and GLOS's gates instead of copying build.sh's keying)
box86-key:
	@tools/86box/build.sh --key
box86-path:
	@tools/86box/build.sh --path

# Generated 86Box configs, RUN.BAT and golden keys unchanged (tools/loopa/ref/);
# no emulator needed. After a deliberate change: tools/loopa/cfgcheck.py --update.
loopa-cfgcheck:
	$(PYTHON) tools/loopa/cfgcheck.py

# Loop B's run.py on the host (tools/bench/test_run.py): RUN.BAT, the verdict, --direct's log files, whole jobs
# against a fake GLOS. No bench PC.
bench-check:
	$(PYTHON) tools/bench/test_run.py

# The harness's machine options: 486 profiles, the VBE card, and more
# (tools/loopa/selftest_ext.py; CHECKS="486 vbe" runs some).
loopa-selftest-ext: dostests build/djgpp/STACKPG.EXE build/djgpp/PROBE.EXE build/djgpp/WARPTRI.EXE build/djgpp/MODETEST.EXE \
                    build/djgpp/VRAMBUS.EXE build/djgpp/FOGPROBE.EXE \
                    build/djgpp/CLOCKMON.EXE build/djgpp/ESDAC.EXE v86test
	$(DEV) $(PYTHON) tools/loopa/selftest_ext.py $(CHECKS)

# The HAL's 2D primitives, cursor and display start on every Matrox card
# (tests/hal/twodtest.c, docs/matrox-2d.md; CARDS="g200 g450pci" picks some).
loopa-twodtest: dostests build/djgpp/TWODTEST.EXE
	$(DEV) $(PYTHON) tools/loopa/twodtest.py $(CARDS)

# make loopa TEST=hello [ARGS="--frames 10"] [OVL=build/ow/GLIDE2X.OVL]
loopa: dostests
	$(DEV) $(PYTHON) tools/loopa/run.py --name $(TEST) --exe build/ow/dos/$(shell echo $(TEST) | tr a-z A-Z).EXE \
	  $(if $(ARGS),--args="$(ARGS)") $(if $(OVL),--ovl $(OVL))

loopa-selftest: dostests runtime build/djgpp/STACKPG.EXE build/djgpp/MOUSETST.EXE build/djgpp/JOYTEST.EXE \
                build/djgpp/SBBEEP.EXE
	@set -e; \
	check() { $(DEV) $(PYTHON) tools/loopa/run.py --name selftest-$$1 --exe build/ow/dos/HELLO.EXE \
	            --idle 25 --boot-grace 20 $${3:+--args=$$3} >/dev/null || true; \
	          got=$$(cat out/selftest-$$1/status); \
	          if [ "$$got" = "$$2" ]; then echo "  selftest $$1: $$got (ok)"; \
	          else echo "  selftest $$1: got $$got, want $$2"; exit 1; fi; }; \
	check pass PASS; check fail FAIL --fail; check hang HANG --hang; check crash GUEST-EXC --crash; \
	hook() { $(DEV) $(PYTHON) tools/loopa/run.py --name selftest-hook-$$1 --exe build/ow/dos/CONFORM.EXE \
	           --args=$$1 --ovl build/ow/GLIDE2X.OVL --idle 30 --timeout 90 >/dev/null || true; \
	         if grep -q "$$2" out/selftest-hook-$$1/serial.log && \
	            grep -q "HX-VMODE bios=03" out/selftest-hook-$$1/serial.log; then \
	           echo "  selftest hook-$$1: $$2, text mode restored (ok)"; \
	         else echo "  selftest hook-$$1: expected $$2 and text mode"; exit 1; fi; }; \
	hook x01 MGL-EXC; hook x02 MGL-EXIT-HOOK; \
	$(DEV) $(PYTHON) tools/loopa/run.py --name selftest-stackpg --exe build/djgpp/STACKPG.EXE \
	  --idle 30 --timeout 90 >/dev/null || true; \
	got=$$(cat out/selftest-stackpg/status); \
	if [ "$$got" = PASS ]; then echo "  selftest stackpg: PASS (ok)"; \
	else echo "  selftest stackpg: got $$got, want PASS (an 86Box without local patch 0103?)"; exit 1; fi; \
	$(DEV) $(PYTHON) tools/loopa/run.py --name selftest-mouse --exe build/djgpp/MOUSETST.EXE --mouse ps2 \
	  --keys '@HX-TEST driver,1:mouse:40:-20:1,2:mouse:40:-20:0' --idle 40 --timeout 120 >/dev/null || true; \
	got=$$(cat out/selftest-mouse/status); \
	if [ "$$got" = PASS ]; then echo "  selftest mouse: PASS (ok)"; \
	else echo "  selftest mouse: got $$got, want PASS (an 86Box without local patch 0104?)"; exit 1; fi; \
	$(DEV) $(PYTHON) tools/loopa/run.py --name selftest-joy --exe build/djgpp/JOYTEST.EXE \
	  --keys '@HX-TEST centre,1:joy:axis:0:-32767,2:joy:axis:0:32767,3:joy:axis:0:0,3:joy:axis:1:-32767,4:joy:axis:1:32767,5:joy:axis:1:0,5:joy:axis:2:-32767,6:joy:axis:2:32767,7:joy:axis:2:0,7:joy:axis:3:-32767,8:joy:axis:3:32767,9:joy:axis:3:0,10:joy:button:0:1,11:joy:button:1:1,12:joy:button:2:1,13:joy:button:3:1' --idle 40 --timeout 150 >/dev/null || true; \
	got=$$(cat out/selftest-joy/status); \
	if [ "$$got" = PASS ]; then echo "  selftest joy: PASS (ok)"; \
	else echo "  selftest joy: got $$got, want PASS (an 86Box without local patch 0105?)"; exit 1; fi; \
	$(DEV) $(PYTHON) tools/loopa/run.py --name selftest-wav --exe build/djgpp/SBBEEP.EXE --sound sb16 --wav \
	  --pre "SET BLASTER=A220 I5 D1 H5 T6" --idle 40 --timeout 120 >/dev/null || true; \
	got=$$(cat out/selftest-wav/status); \
	wav=$$(sed -n 's/.*"wav": "\([a-z]*\)".*/\1/p' out/selftest-wav/result.json); \
	if [ "$$got" = PASS ] && [ "$$wav" = emulated ] && $(PYTHON) tools/loopa/wavcheck.py out/selftest-wav/audio.wav --tone 440 >/dev/null; \
	then echo "  selftest wav: PASS, 440 Hz recorded in emulated time (ok)"; \
	else echo "  selftest wav: got $$got, recording $${wav:-none} (want emulated: an 86Box without local patch 0143?); see tools/loopa/wavcheck.py out/selftest-wav/audio.wav --tone 440"; exit 1; fi; \
	$(DEV) $(PYTHON) tools/loopa/run.py --name selftest-keywait --cmd "SERSAY HX-START keywait" \
	  --cmd "VECCHK save" --cmd "VECCHK check" --cmd "KEYWAIT 20" --cmd "SERSAY HX-DONE 0" \
	  --keys '@HX-KEYWAIT ready,1:0x1c' --idle 40 --timeout 120 >/dev/null || true; \
	if grep -q "HX-VECCHK ok" out/selftest-keywait/serial.log && \
	   grep -q "HX-KEY scan=1c" out/selftest-keywait/serial.log; then \
	  echo "  selftest keywait: VECCHK ok, KEYWAIT read the key (ok)"; \
	else echo "  selftest keywait: expected HX-VECCHK ok and HX-KEY scan=1c"; exit 1; fi


# Loop C rig program (static x86-64 Linux, for cuda6; docs/loop-c-results.md).
build/mgarig: tests/rig/mgarig.c tests/rig/edgecal.h $(HAL_COMMON) hal/port/linux.c $(wildcard hal/include/mga/*.h)
	$(Q)echo "  CC      $@"
	$(Q)$(HOST_CC) -static -O2 -std=gnu99 -Wall -Wextra -Werror -Ihal/include -o $@ tests/rig/mgarig.c \
	  hal/src/engine.c hal/src/fifo.c hal/src/chip.c hal/src/pci.c hal/src/setup/trap.c hal/port/linux.c -lm
# mgarig edgecal's frames from a chip against refrast (docs/loop-c-results.md):
#   build/edgecmp g200e DIR
build/edgecmp: tests/rig/edgecmp.c tests/rig/edgecal.h tests/unit/refrast.c hal/src/setup/trap.c hal/src/engine.c \
               hal/src/texhw.c hal/src/present.c hal/src/chip.c $(wildcard hal/include/mga/*.h)
	@mkdir -p $(dir $@)
	$(Q)echo "  CC      $@"
	$(Q)$(HOST_CC) $(HOST_CFLAGS) -O2 -Itests/shim -Itests/unit -Itests/rig -o $@ tests/rig/edgecmp.c tests/unit/refrast.c \
	  hal/src/setup/trap.c hal/src/engine.c hal/src/texhw.c hal/src/present.c hal/src/chip.c -lm
rig: build/mgarig build/edgecmp
