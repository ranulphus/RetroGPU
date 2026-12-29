# DOS-GL: OpenGL 1.1 subset for Matrox G400/G450/G200 under DJGPP (PRD.md).
#
#   make                  libGL.a and the examples (DJGPP)
#   make tests-host       host unit tests (Linux gcc)
#   make loopa TEST=hello [CARD=g450] [ARGS=--fail]    run an example in 86Box
#   (the game ports: Quake, Quake II, Half-Life, PrBoom-plus, Duke3D, ClassiCube: the DOS-Ports repository,
#    ~/DOS-Ports, which builds against this tree: make -C ~/DOS-Ports all)
#   make sdl / sdl-examples / loopa-sdl   SDL3 on DOS with DOS-GL (tools/sdl, docs/sdl.md)
#   make conform CARD=virge [MACHINE=486dx4] [MEM=32] [TESTS=...]   the conformance suite in Loop A (a board, its MB)
#   make conform-bench PC=bench-g400 [TESTS=...]   the conformance suite on a bench PC
#   make soft-conform [BPP=8|16|32] [TESTS=...]   the software renderer's, natively (docs/b2.md)
#   make soft-tilecheck   its tiles against drawing at once, every frame byte for byte (docs/b2.md B2.7)
#   make soft-meshbench [PROF=1]   its per-triangle cost through GL, a 65k-triangle mesh (docs/b2.md B2.9)
#   make check-layout     libGL's cold region at its caps: programs linked against a grown library move nothing (docs/layout.md)
# The Matrox HAL, harness and 86Box patches are RetroGPU's: this directory's
# parent, the repository root (PRD D15), so a HAL change and its effect on GL
# are one commit. MGAHAL is always the parent, whatever the environment says.
include config.mk
-include config.local.mk
.SECONDEXPANSION:

MGAHAL   := $(abspath $(CURDIR)/..)
# GLOS's API header (src/dgl/glos.c) comes from its checkout beside RetroGPU (GLOS, default ~/GLOS), on main; another
# tree (GLOS=...) is mounted in the dev container (MGA_EXTRA_DIR) and passed to the makes there.
BUILD_ID := $(shell git describe --always --dirty 2>/dev/null || echo unknown)
Q ?= @

DJENV := env LD_LIBRARY_PATH=$(DJGPP_PREFIX)/hostlib
DJCC  := $(DJENV) $(DJGPP_PREFIX)/bin/i586-pc-msdosdjgpp-gcc
DJAR  := $(DJENV) $(DJGPP_PREFIX)/bin/i586-pc-msdosdjgpp-ar
DJ_CFLAGS := -std=gnu99 -O2 -march=i586 -mtune=pentium2 -Wall -Wextra -Werror -Iinclude -I$(MGAHAL)/hal/include -I$(GLOS)/include \
             -DMGA_DJGPP=1 -DDGL_BUILD_ID='"$(BUILD_ID)"'
DJ_TESTFLAGS := -I$(MGAHAL)/tests/shim -DHX_BUILD_ID='"$(BUILD_ID)"'
# PROF=1: the whole tree with stage timers (MGA_PROF, hal/include/mga/prof.h):
# DGL_STATS=2 adds a DGL-PROF line a second, 3 also DGL-MICRO at start
# (tools/perf/profsum.py in the HAL sums them). Needs a Pentium. Building
# without PROF=1 again returns to the normal library (build/prof_mode).
# PROF=2: also the stages inside the vertex path and validation (docs/fe.md
# F0), with a switch or more a vertex: their cost is printed and taken out.
ifeq ($(PROF),1)
DJ_CFLAGS += -DMGA_PROF=1
endif
ifeq ($(PROF),2)
DJ_CFLAGS += -DMGA_PROF=1 -DDGL_PROF_FINE=1
endif
# REGCRC=1: the HAL's register trace with a running CRC of every register
# write and WARP vertex, printed at each swap and at exit (DGL-REGCRC lines):
# B1's check that moving code changed no write (docs/b1.md; tools/conform/regcrc.py).
ifeq ($(REGCRC),1)
DJ_CFLAGS += -DMGA_TRACE_MMIO=1 -DMGA_REGCRC=1
endif
# PROBE=1: the Radeon's freeze probe (hal/src/radeon/cp.c, docs/radeon.md "The freeze probe"): after every Kth write of
# the ring's write index (DGL_RADEON_FREEZE=K), nothing written for 30 ms, then the engine looked at. A test build
# only; building without PROBE=1 again returns to the normal library (build/prof_mode).
ifeq ($(PROBE),1)
DJ_CFLAGS += -DRADEON_FREEZE_PROBE=1
endif
# WARPDIAG=1: the G400's first WARP failure's state, at exit as a DGL-WARPDIAG line after DGL-WARP (hal/src/warp.c's
# diag_fail, mga/warp.h's warp_fail_diag; RetroGPU's docs/g400-warp.md, "The stream stops after pipe switches"). A
# diagnosis build only, never a layout's; building without WARPDIAG=1 again returns to the normal library.
ifeq ($(WARPDIAG),1)
DJ_CFLAGS += -DMGA_WARP_DIAG=1
endif

# The shared HAL (PRD D15) goes into libGL.a so consumers link only -lGL. Its
# objects are built here, under build/*/mgahal/ (the root's hal/ is only read).
HAL_SRCS := $(addprefix $(MGAHAL)/hal/,src/debug/serial.c src/pci.c src/chip.c src/clocks.c src/vbe.c src/fifo.c \
              src/engine.c src/dac.c src/texhw.c src/present.c src/debug/regtrace.c src/setup/trap.c src/warp.c \
              src/blit.c src/cursor.c src/mtrr.c src/mtrr_fb.c src/vds.c src/agp.c \
              src/rg/device.c src/rg/log.c src/rg/glos.c src/rg/mga.c src/rg/mga_glos.c src/rg/tribuf.c \
              src/s3/chip.c src/s3/engine2d.c src/s3/cursor.c src/s3/tri.c src/rg/s3.c \
              src/nvidia/tnt2.c src/nvidia/rankine.c src/nvidia/rkfprog.c src/nvidia/ctxnv40.c src/nvidia/nv40vp.c src/nvidia/nvfp.c src/rg/nvidia.c \
              src/rage/chip.c src/rage/engine2d.c src/rage/cursor.c src/rage/cce.c src/rage/tri.c \
              src/rage/cce_ucode.c src/rg/rage.c \
              src/radeon/chip.c src/radeon/engine2d.c src/radeon/cursor.c src/radeon/tri.c src/radeon/cp.c src/radeon/r300fp.c \
              src/radeon/cp_ucode.c src/radeon/tcl.c src/radeon/r300tri.c src/radeon/r500fp.c src/radeon/r500vs.c \
              src/radeon/r200tri.c src/radeon/r200tcl.c \
              src/rg/radeon.c src/pir/pir.c \
              src/savage/chip.c src/savage/bci.c src/savage/cursor.c src/savage/engine2d.c src/savage/tri.c \
              src/savage/tex.c src/rg/savage.c \
              src/3dlabs/chip.c src/3dlabs/wait.c src/3dlabs/fifo.c src/3dlabs/mode.c src/3dlabs/engine2d.c src/3dlabs/cursor.c \
              src/3dlabs/tri.c src/3dlabs/tex.c src/3dlabs/mclk.c src/3dlabs/dma.c src/3dlabs/width.c src/mode/timing.c \
              src/rg/3dlabs.c \
              src/sis/chip.c src/sis/queue.c src/sis/engine2d.c src/sis/cursor.c src/sis/tri.c \
              src/sis/tex.c src/sis/recover.c src/rg/sis.c \
              src/rg/mem.c src/rg/vbe_soft.c src/rg/rgpresent.c src/rg/win_mga.c \
              src/rg/win_radeon.c src/rg/win_mem.c \
              src/soft/raster.c src/soft/texture.c port/djgpp.c src/rg/glwin.c src/rg/mga_glwin.c src/rg/radeon_glwin.c \
              src/rg/pm2_glwin.c \
              src/rg/softwhy.c src/rg/sis_glwin.c src/rg/nv_glwin.c src/x87math.c)
hal_objs = $(patsubst $(MGAHAL)/%.c,build/$(1)/mgahal/%.o,$(2))
# Per-test build flags of the conformance tests: those that ask for stencil bits (t33, t45, t59; ct.h's CT_STENCIL) and
# depth bits other than 16 (t45: CT_DEPTH).
ct_flags = $(if $(filter t33 t45 t59,$(1)),-DCT_STENCIL=8)$(if $(filter t45,$(1)), -DCT_DEPTH=24)$(if $(filter t47 t48,$(1)), -DCT_SAMPLES=4)
# (src/dgl/clock.c, the clock's API: the archive's last member, after the HAL's port with the clock itself, so that
# what the two add goes after all the drawing code, which keeps its addresses: clock.c, gl/docs/dx7.md)
DGL_LAST := src/dgl/clock.c
DGL_SRCS := $(filter-out $(DGL_LAST),$(wildcard src/dgl/*.c)) $(wildcard src/gl/*.c) $(wildcard src/backend/mga/*.c) $(wildcard src/backend/soft/*.c) \
            $(wildcard src/backend/riva/*.c) $(wildcard src/backend/rage/*.c) $(wildcard src/backend/radeon/*.c) \
            $(wildcard src/backend/nv10/*.c) $(wildcard src/backend/r300/*.c) $(wildcard src/backend/nv30/*.c) \
            $(wildcard src/backend/savage/*.c) $(wildcard src/backend/3dlabs/*.c) \
            $(wildcard src/backend/sis/*.c)
# (the ViRGE's back end, V4: the archive's last member, after the clock's; see DGL_APART)
DGL_LATE := src/backend/s3/backend.c
LIB := build/lib/libGL.a
# libGL's cold region at a fixed size (docs/layout.md): the caps of its four runs in every program that links dglInit -
# the cold code and its data (.ro*), the cold .data.*, .bss.* and .gnu.linkonce.d*, in bytes. tools/coldpad.py pads
# each run to its cap (build/gen/coldpad.s, the archive's last member) and fails when one is over: a raise is a layout
# move, and owes an A/B round. Set 2026-12-24: the totals of e6fbe6c (105,292; 16; 1,772; 48; RG_COLD_RESERVE's 7,748
# and its 12 bytes of alignment among the first) and headroom of 57,344 bytes for the cold code, 4,096 each for .data.*
# and .bss.*, none for linkonce.d: .data starts 0xE000 later, .bss and end 0x10000, and every address in between moves
# by a multiple of 4 KB too (the pads in .data's order: .data.*'s, .bss.*'s, then linkonce.d's), so each keeps its
# offset in its page. The A/B round's A is e6fbe6c's totals alone.
DGL_COLD_RO   ?= 162636
DGL_COLD_DATA ?= 4112
DGL_COLD_BSS  ?= 5868
DGL_COLD_LNKD ?= 48
DGL_COLD_CAPS := $(DGL_COLD_RO),$(DGL_COLD_DATA),$(DGL_COLD_BSS),$(DGL_COLD_LNKD)
COLDPAD := build/djgpp/build/gen/coldpad.o

.PHONY: all lib examples sdl sdl-host sdl-examples loopa-sdl tests-host loopa conform conform-dos conform-host soft-conform soft-tilecheck soft-meshbench setup-djgpp setup-ow setup-nasm dostools 86box clean help
all: lib examples

build/djgpp/%.o: %.c build/prof_mode
	@mkdir -p $(dir $@)
	$(Q)echo "  DJCC    $<"
	$(Q)$(DJCC) $(DJ_CFLAGS) -MMD -MP -c -o $@ $<
build/djgpp/mgahal/%.o: $(MGAHAL)/%.c build/prof_mode
	@mkdir -p $(dir $@)
	$(Q)echo "  DJCC    $<"
	$(Q)$(DJCC) $(DJ_CFLAGS) -MMD -MP -c -o $@ $<
-include $(shell find build/djgpp build/rig -name '*.d' 2>/dev/null)

# The version string carries the build ID: rebuild it whenever the ID changes
# (a new commit, or the tree turning dirty or clean), not only when the source does.
build/build_id: FORCE
	@mkdir -p $(dir $@)
	@echo '$(BUILD_ID)' | cmp -s - $@ || echo '$(BUILD_ID)' > $@
# (D7-D9's own code in sections of their own: the linker puts every .text.* after the whole .text, so the fixed
# function's hot code keeps the places it had before them; the 7600 GT's GLQuake moved 2% with the layout)
build/djgpp/src/gl/progarb.o build/djgpp/src/gl/progdraw.o build/djgpp/src/gl/progparse.o build/djgpp/src/gl/progfff.o \
build/djgpp/src/gl/query.o build/djgpp/mgahal/hal/src/nvidia/nvfp.o build/djgpp/mgahal/hal/src/radeon/r300fp.o \
build/djgpp/src/dgl/cpurate.o build/djgpp/src/backend/mga/kcache.o \
build/djgpp/src/gl/fogcoord.o build/djgpp/src/gl/pixpack.o build/djgpp/src/gl/texq.o: DJ_CFLAGS += -ffunction-sections
# (GL_EXT_fog_coord's, the packed pixel types' and texq.c's, wholly so: no switch's table left in their .text either)
build/djgpp/src/gl/fogcoord.o build/djgpp/src/gl/pixpack.o build/djgpp/src/gl/texq.o: DJ_CFLAGS += -fno-jump-tables
# (the windowed-GL plan's present path, all cold: its few statics in sections of their own, which the linker puts after
# every object's data, so the drawing paths' data keep their places too)
build/djgpp/mgahal/hal/src/rg/glwin.o build/djgpp/mgahal/hal/src/rg/mga_glwin.o \
build/djgpp/mgahal/hal/src/rg/radeon_glwin.o build/djgpp/mgahal/hal/src/rg/sis_glwin.o \
build/djgpp/mgahal/hal/src/rg/nv_glwin.o build/djgpp/src/backend/sis/window.o: DJ_CFLAGS += -fdata-sections
# (W5: wholly cold files of the present path, run at an open and once a frame, built for size: with softwhy.c's they
# pay for the SiS 6326's window, itself at -Oz with its data unpadded, so the cold code ends where it did: RetroGPU's
# docs/glwin-w5.md, "Layout". The Permedia 2's window pays for itself the same way.)
build/djgpp/mgahal/hal/src/rg/mga_glwin.o build/djgpp/mgahal/hal/src/rg/win_mga.o \
build/djgpp/mgahal/hal/src/rg/win_radeon.o: DJ_CFLAGS += -Oz
build/djgpp/mgahal/hal/src/rg/sis_glwin.o build/djgpp/src/backend/sis/window.o: DJ_CFLAGS += -Oz -malign-data=abi
# (the NV30 and NV40 window, W3: the same; docs/glwin-w3.md "Layout")
build/djgpp/mgahal/hal/src/rg/nv_glwin.o: DJ_CFLAGS += -Oz -malign-data=abi
# (the Permedia 2's window, W5: the same, and for size (-Oz): correctness over speed on this card, its present's own
# work a few calls; docs/glwin-w5.md "Layout")
build/djgpp/mgahal/hal/src/rg/pm2_glwin.o: DJ_CFLAGS += -fdata-sections -Oz
# (glwin.c and the Radeon's window for size too (W5: the Permedia 2's window paid for so; docs/glwin-w5.md "Layout"):
# integer code, a present's own work a few calls between GLOS's BEGIN and END and the engine's fence)
build/djgpp/mgahal/hal/src/rg/glwin.o build/djgpp/mgahal/hal/src/rg/radeon_glwin.o: DJ_CFLAGS += -Os
# (texq.c's statics so too: glTexCoord4's q, gl/docs/backend-interface.md)
build/djgpp/src/gl/texq.o: DJ_CFLAGS += -fdata-sections
# (the x87's maths in place of DJGPP's libm, mga/x87math.h: the archive's last object, its functions in sections of
# their own after the hot code)
build/djgpp/mgahal/hal/src/x87math.o: DJ_CFLAGS += -ffunction-sections
# (DGL_APART: code DOS-GL links since V4, the ViRGE's back end and its layer's 3D triangle (which only Glide linked
# before), its whole .text renamed .rodata.dgl_apart_* once compiled (and .data and .bss to sections of their own).
# The linker's script puts every .ro* after every .text and .text.* (DGL_COLD's way), and .data.* and .bss.* after
# .data, wherever the object comes in its order (the archive's index takes members as their symbols are wanted, not
# as listed), so every other object's code keeps the place it had: with its string and floating-point constants too,
# which GCC keeps in .text for DJGPP and -ffunction-sections leaves there.)
DJOBJCOPY := $(DJENV) $(DJGPP_PREFIX)/bin/i586-pc-msdosdjgpp-objcopy
DGL_APART := build/djgpp/src/backend/s3/backend.o build/djgpp/mgahal/hal/src/s3/tri.o build/djgpp/mgahal/hal/src/agp.o \
             build/djgpp/mgahal/hal/src/rg/softwhy.o
$(DGL_APART): APART_AS = $(subst /,_,$(basename $(subst build/djgpp/,,$(subst mgahal/hal/src/,,$@))))
# (W3, the owner's choice 2026-12-22: the ViRGE's back end and its layer's triangle built for size, the ViRGE a slow
# card whose drivers are about correctness, not speed (2026-12-15): 9 KB of the apart code paid for the NVIDIA window
# and left the cold reserve to W4 and W6; RetroGPU's docs/glwin-w3.md, "Layout". VIRGE_OPT=-O2 builds them as before,
# for the ViRGE's A/B.)
VIRGE_OPT ?= -Os
build/djgpp/src/backend/s3/backend.o: src/backend/s3/backend.c build/prof_mode
	@mkdir -p $(dir $@)
	$(Q)echo "  DJCC    $< (apart)"
	$(Q)$(DJCC) $(DJ_CFLAGS) $(VIRGE_OPT) -MMD -MP -c -o $@ $<
	$(Q)$(DJOBJCOPY) --rename-section .text=.rodata.dgl_apart_$(APART_AS) --rename-section .data=.data.$(APART_AS) \
	  --rename-section .bss=.bss.$(APART_AS) $@
build/djgpp/mgahal/hal/src/s3/tri.o: $(MGAHAL)/hal/src/s3/tri.c build/prof_mode
	@mkdir -p $(dir $@)
	$(Q)echo "  DJCC    $< (apart)"
	$(Q)$(DJCC) $(DJ_CFLAGS) $(VIRGE_OPT) -MMD -MP -c -o $@ $<
	$(Q)$(DJOBJCOPY) --rename-section .text=.rodata.dgl_apart_$(APART_AS) --rename-section .data=.data.$(APART_AS) \
	  --rename-section .bss=.bss.$(APART_AS) $@
# (the host bridge's AGP, docs/radeon.md's AGP part: cold, apart the same way, and for size: it runs once, at an open.
# The 2,000 bytes -Os saves are softwhy.c's and its wrappers': the cold code ends where it did, so no program's .data
# or .bss moved: gl/docs/backends.md, "Why software")
build/djgpp/mgahal/hal/src/agp.o: $(MGAHAL)/hal/src/agp.c build/prof_mode
	@mkdir -p $(dir $@)
	$(Q)echo "  DJCC    $< (apart)"
	$(Q)$(DJCC) $(DJ_CFLAGS) -Oz -MMD -MP -c -o $@ $<
	$(Q)$(DJOBJCOPY) --rename-section .text=.rodata.dgl_apart_$(APART_AS) --rename-section .data=.data.$(APART_AS) \
	  --rename-section .bss=.bss.$(APART_AS) $@
# (why the software renderer draws, said once a run: hal/src/rg/softwhy.c, cold, apart the same way; for size since W5,
# as agp.c)
build/djgpp/mgahal/hal/src/rg/softwhy.o: $(MGAHAL)/hal/src/rg/softwhy.c build/prof_mode
	@mkdir -p $(dir $@)
	$(Q)echo "  DJCC    $< (apart)"
	$(Q)$(DJCC) $(DJ_CFLAGS) -Oz -MMD -MP -c -o $@ $<
	$(Q)$(DJOBJCOPY) --rename-section .text=.rodata.dgl_apart_$(APART_AS) --rename-section .data=.data.$(APART_AS) \
	  --rename-section .bss=.bss.$(APART_AS) $@
build/djgpp/src/dgl/version.o: build/build_id
.PHONY: FORCE
# (and every object built again when a compile flag of this file's changes - an object's own DJ_CFLAGS, -Os or -Oz on an
# apart rule - which no object lists as a prerequisite: an object built before the change kept the old code, and a
# libGL linked from it laid every program out otherwise than a clean build's. A worktree's agp.o from before softwhy's
# -Os, 2,000 bytes longer, moved .data 2,048 bytes in W5's A/B, 2026-12-21. build/djflags holds the flags lines'
# checksum; prof_mode's content stays the three switches, which DOS-Ports' build reads.)
DJ_FLAGS_TEXT = { grep -h 'DJ_CFLAGS' Makefile; echo '$(VIRGE_OPT) $(DGL_COLD_CAPS)$(if $(WARPDIAG), WARPDIAG=$(WARPDIAG))'; } | cksum   # (VIRGE_OPT: W3's; the caps; WARPDIAG only when set)
build/prof_mode: FORCE
	@mkdir -p $(dir $@)
	@echo '$(PROF) $(REGCRC) $(PROBE)' | cmp -s - $@ || echo '$(PROF) $(REGCRC) $(PROBE)' > $@
	@$(DJ_FLAGS_TEXT) | cmp -s - build/djflags || { $(DJ_FLAGS_TEXT) > build/djflags; touch $@; }

# Generated: stubs for the GL 1.1 functions not implemented, and the
# dglGetProcAddress table (tools/gen_stubs.py; files rewritten only on change).
GEN_SRCS := build/gen/stubs.c build/gen/procs.c
$(GEN_SRCS) &: tools/gen_stubs.py src/gl/gl11.api $(DGL_SRCS) $(DGL_LAST)
	$(Q)python3 tools/gen_stubs.py src/gl src/dgl build/gen

# It takes no function from DJGPP's libm (fdlibm, software): its maths are the x87's (mga/x87math.h), whatever
# order a program links in. tools/nolibm.sh refuses a library that would.
LIB_OBJS := $(DGL_SRCS:%.c=build/djgpp/%.o) $(GEN_SRCS:%.c=build/djgpp/%.o) $(call hal_objs,djgpp,$(HAL_SRCS)) \
            $(DGL_LAST:%.c=build/djgpp/%.o) $(DGL_LATE:%.c=build/djgpp/%.o)
$(LIB): $(LIB_OBJS) $(COLDPAD)
	@mkdir -p $(dir $@)
	$(Q)echo "  AR      $@"
	$(Q)rm -f $@ && $(DJAR) rcs $@ $^
	$(Q)sh tools/nolibm.sh $@ $(DJGPP_PREFIX) || { rm -f $@; exit 1; }
lib: $(LIB)
# The cold region's pad (docs/layout.md): every other object's cold runs summed, each padded to its cap, and the
# anchor table; the report in build/gen/coldpad.txt. A PROF, REGCRC or PROBE build (never a layout's) only warns.
build/gen/coldpad.s: tools/coldpad.py $(LIB_OBJS) build/prof_mode
	@mkdir -p $(dir $@)
	$(Q)python3 tools/coldpad.py --prefix $(DJGPP_PREFIX) --caps $(DGL_COLD_CAPS) --out $@ --report build/gen/coldpad.txt \
	  $(if $(PROF)$(REGCRC)$(PROBE),--warn-only) $(LIB_OBJS)
$(COLDPAD): build/gen/coldpad.s
	@mkdir -p $(dir $@)
	$(Q)echo "  DJAS    $<"
	$(Q)$(DJCC) -c -o $@ $<

# Examples: one directory each, linked with the guest test shim (HX- lines).
EXAMPLES := hello probe clear tri cube texcube g4exp texexp resgl shadow plants
build/exe/%.EXE: $(LIB) $(MGAHAL)/tests/shim/hx.c
	@mkdir -p $(dir $@)
	$(Q)echo "  DJLD    $@"
	$(Q)$(DJCC) $(DJ_CFLAGS) $(DJ_TESTFLAGS) -o $@ $(wildcard examples/$(shell echo $* | tr A-Z a-z)/*.c) \
	  $(MGAHAL)/tests/shim/hx.c $(LIB) -lc -lm
	@if [ -e "$(@:.EXE=.exe)" ] && ! [ "$(@:.EXE=.exe)" -ef "$@" ]; then rm -f "$(@:.EXE=.exe)"; fi
build/exe/HELLO.EXE: $(wildcard examples/hello/*.c)
build/exe/PROBE.EXE: $(wildcard examples/probe/*.c) src/dgl/dgl.h
build/exe/CLEAR.EXE: $(wildcard examples/clear/*.c) src/dgl/dgl.h
build/exe/TRI.EXE: $(wildcard examples/tri/*.c) src/dgl/dgl.h
build/exe/CUBE.EXE: $(wildcard examples/cube/*.c)
build/exe/TEXCUBE.EXE: $(wildcard examples/texcube/*.c) examples/common/texscene.h
build/exe/G4EXP.EXE: $(wildcard examples/g4exp/*.c) src/dgl/dgl.h src/gl/gl_tex.h
build/exe/TEXEXP.EXE: $(wildcard examples/texexp/*.c)
build/exe/RESGL.EXE: $(wildcard examples/resgl/*.c)
build/exe/SHADOW.EXE: $(wildcard examples/shadow/*.c)
examples: $(foreach e,$(EXAMPLES),build/exe/$(shell echo $(e) | tr a-z A-Z).EXE)
# CPURATE.EXE (the rating plan): the CPU measure alone, no card, no library; one line on stdout. GLOS ships it and runs it at
# its first start.
cpurate: build/exe/CPURATE.EXE
build/exe/CPURATE.EXE: tools/perf/cpurate_main.c src/dgl/cpurate.c src/dgl/cpurate.h $(MGAHAL)/hal/src/x87math.c
	@mkdir -p $(dir $@)
	$(Q)echo "  DJLD    $@"
	$(Q)$(DJCC) $(DJ_CFLAGS) -o $@ tools/perf/cpurate_main.c src/dgl/cpurate.c $(MGAHAL)/hal/src/x87math.c -lc -lm
	@if [ -e "$(@:.EXE=.exe)" ] && ! [ "$(@:.EXE=.exe)" -ef "$@" ]; then rm -f "$(@:.EXE=.exe)"; fi

# SDL3 (third_party/sdl, pinned upstream, with tools/sdl/patches) as a static
# library for DOS, and for Linux from the same source (docs/sdl.md). SDL
# examples link it before libGL.a.
SDL_LIB := build/sdl/dos/lib/libSDL3.a
SDL_EXAMPLES := sdlinfo sdlkeys sdlbeep sdlgl sdlcrash sdlpal8
$(SDL_LIB): third_party/sdl/CMakeLists.txt tools/sdl/build.sh $(wildcard tools/sdl/patches/*.patch) $(LIB)
	$(Q)tools/sdl/build.sh
sdl: $(SDL_LIB)
# In the dev container: its libsdl2-dev brings every SDL build dependency
# (X11, Wayland, PulseAudio, ALSA...); the static library loads them at run time.
sdl-host:
	$(Q)$(MGAHAL)/tools/dev tools/sdl/build.sh --host
define sdl_example
build/exe/$(1).EXE: $$(wildcard examples/$(2)/*.c) $(SDL_LIB) $(LIB) $(MGAHAL)/tests/shim/hx.c
	@mkdir -p $$(dir $$@)
	$$(Q)echo "  DJLD    $$@"
	$$(Q)$$(DJCC) $$(DJ_CFLAGS) $$(DJ_TESTFLAGS) -Ibuild/sdl/dos/include -o $$@ $$(wildcard examples/$(2)/*.c) \
	  $(MGAHAL)/tests/shim/hx.c $(SDL_LIB) $(LIB) -lc -lm
endef
$(foreach e,$(SDL_EXAMPLES),$(eval $(call sdl_example,$(shell echo $(e) | tr a-z A-Z),$(e))))
sdl-examples: $(foreach e,$(SDL_EXAMPLES),build/exe/$(shell echo $(e) | tr a-z A-Z).EXE)
# The SDL examples in 86Box: keys typed, SB16 audio recorded (tools/sdl/loopa.sh).
loopa-sdl: sdl-examples dostools
	$(Q)tools/sdl/loopa.sh $(CARD)

# Conformance tests (tests/conform, D16): DOS builds against libGL.a and
# host builds against Mesa OSMesa (the references; built in the dev container).
CONFORM := $(sort $(foreach f,$(wildcard tests/conform/t[0-9]*_*.c),$(firstword $(subst _, ,$(notdir $(f))))))
build/exe/conform/%.EXE: $(LIB) tests/conform/ct_dos.c tests/conform/ct.h tests/conform/ct_tex.h \
                         $(MGAHAL)/tests/shim/hx.c $$(wildcard tests/conform/$$(shell echo $$* | tr A-Z a-z)_*.c)
	@mkdir -p $(dir $@)
	$(Q)echo "  DJLD    $@"
	$(Q)$(DJCC) $(DJ_CFLAGS) $(DJ_TESTFLAGS) -DCT_NAME='"$*"' $(call ct_flags,$(shell echo $* | tr A-Z a-z)) -o $@ $(wildcard tests/conform/$(shell echo $* | tr A-Z a-z)_*.c) \
	  tests/conform/ct_dos.c $(MGAHAL)/tests/shim/hx.c $(LIB) -lc -lm
	@if [ -e "$(@:.EXE=.exe)" ] && ! [ "$(@:.EXE=.exe)" -ef "$@" ]; then rm -f "$(@:.EXE=.exe)"; fi
build/host/conform/%: $$(wildcard tests/conform/$$*_*.c) tests/conform/ct_host.c tests/conform/ct.h tests/conform/ct_tex.h
	@mkdir -p $(dir $@)
	$(Q)$(HOST_CC) -std=gnu99 -O1 -Wall -Wextra -Werror $(call ct_flags,$*) -o $@ $(wildcard tests/conform/$*_*.c) tests/conform/ct_host.c \
	  -lOSMesa -lm
conform-dos: $(foreach t,$(CONFORM),build/exe/conform/$(shell echo $(t) | tr a-z A-Z).EXE)
conform-host: $(foreach t,$(CONFORM),build/host/conform/$(t))
# The cold region's own check (docs/layout.md; the host tier's gl-layout): a second libGL with an object of N bytes of
# cold code, M of cold BSS and K of cold data, TEXCUBE and T01-T88 linked against both from their own objects (compiled
# once, below), every address but those in libGL's cold runs the same; N one word over the headroom makes coldpad.py
# fail (tools/layout/check.py). Out in build/layout.
LAYOUT_PROGS := TEXCUBE $(foreach t,$(CONFORM),$(shell echo $(t) | tr a-z A-Z))
LAYOUT_OBJS := $(LAYOUT_PROGS:%=build/layout/obj/%.objs)
build/layout/obj/TEXCUBE.objs: $(wildcard examples/texcube/*.c) examples/common/texscene.h $(MGAHAL)/tests/shim/hx.c \
                               build/prof_mode
	@mkdir -p build/layout/obj/TEXCUBE
	$(Q)for s in $(wildcard examples/texcube/*.c) $(MGAHAL)/tests/shim/hx.c; do \
	  $(DJCC) $(DJ_CFLAGS) $(DJ_TESTFLAGS) -c -o build/layout/obj/TEXCUBE/$$(basename $$s .c).o $$s || exit 1; done
	$(Q)echo $(patsubst %.c,build/layout/obj/TEXCUBE/%.o,$(notdir $(wildcard examples/texcube/*.c) hx.c)) > $@
build/layout/obj/T%.objs: $$(wildcard tests/conform/t$$*_*.c) tests/conform/ct_dos.c tests/conform/ct.h tests/conform/ct_tex.h \
                          $(MGAHAL)/tests/shim/hx.c build/prof_mode
	@mkdir -p build/layout/obj/T$*
	$(Q)for s in $(filter %.c,$^); do \
	  $(DJCC) $(DJ_CFLAGS) $(DJ_TESTFLAGS) -DCT_NAME='"T$*"' $(call ct_flags,t$*) -c -o build/layout/obj/T$*/$$(basename $$s .c).o $$s \
	  || exit 1; done
	$(Q)echo $(patsubst %.c,build/layout/obj/T$*/%.o,$(notdir $(filter %.c,$^))) > $@
check-layout: $(LIB) $(LAYOUT_OBJS)
	$(Q)python3 tools/layout/check.py --prefix $(DJGPP_PREFIX) --caps $(DGL_COLD_CAPS) --lib $(LIB) --out build/layout/run \
	  --progs build/layout/obj $(LIB_OBJS)
# The same for DOS-Ports' QDOSDGL, Q2DGL, PRBOOMP and DUKEDGL, relinked from their objects by their own link lines
# (tools/layout/ports.py): the merge tier's gl-layout-ports, after its builds of the ports against this library
# (DOSPORTS_BUILD: their build tree).
check-layout-ports: $(LIB)
	$(Q)python3 tools/layout/ports.py $(DOSPORTS_BUILD) build/layout/ports
	$(Q)python3 tools/layout/check.py --prefix $(DJGPP_PREFIX) --caps $(DGL_COLD_CAPS) --lib $(LIB) \
	  --out build/layout/ports-run --progs build/layout/ports $(LIB_OBJS)
.PHONY: check-layout check-layout-ports
# The software renderer's conformance (docs/b2.md): each test's Linux build
# drawing in memory, compared with OSMesa natively, in the dev container; at
# BPP bits a pixel (16 by default; 8 dithered, 32).
soft-tilecheck:
	MGA_EXTRA_DIR=$(GLOS) $(MGAHAL)/tools/dev $(MAKE) -s GLOS=$(GLOS) rig-build
	sh tools/conform/tilecheck.sh
soft-conform:
	MGA_EXTRA_DIR=$(GLOS) $(MGAHAL)/tools/dev sh -c '$(MAKE) -s GLOS=$(GLOS) rig-build conform-host && \
	  python3 tools/conform/run.py --soft --bpp $(or $(BPP),16) $(TESTS)'
conform: conform-dos dostools
	$(MGAHAL)/tools/dev sh -c '$(MAKE) conform-host && python3 tools/conform/run.py --card $(CARD) \
	  $(if $(MACHINE),--machine $(MACHINE)) $(if $(MEM),--mem $(MEM)) \
	  $(if $(BPP),--bpp $(BPP)) $(if $(PRE),--pre "$(PRE)") $(TESTS)'
# The same on a bench PC (RetroGPU's tools/bench/run.py, on the host: the PC must reach it).
conform-bench: conform-dos
	$(MGAHAL)/tools/dev sh -c '$(MAKE) conform-host && python3 tools/conform/run.py --refs $(TESTS)'
	python3 tools/conform/run.py --bench $(PC) $(if $(PRE),--pre "$(PRE)") $(TESTS)

# Host unit tests.
HOST_CFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror -Iinclude -I$(MGAHAL)/hal/include
build/host/test_gl_h_abi: tests/unit/test_gl_h_abi.c include/GL/gl.h include/GL/glext.h
	@mkdir -p $(dir $@)
	$(Q)$(HOST_CC) $(HOST_CFLAGS) -Ithird_party/classicube -o $@ $<
# Unit tests: tests/unit/test_<name>.c + UNIT_<name> sources, host gcc.
GL_SRCS := $(wildcard src/gl/*.c)
UNIT_TESTS := matrix clip assembly texconv texstore vram lists buffer rkfprog r500fp progff nv40vp r500vs progparse progfff nvfp r300fp \
              cpurate alpha0 kcache clockstart fogcoord pixpack texq pm2be virgebe r128env tnt2env savageenv ffvcache \
              glosscreen
# (glosscreen: a full-screen open on a Permedia 2 whose VGA is off under GLOS, W5 step 8: dglEnumModes and glos.c's
# dgl_glos_screen on RetroGPU's chooser and the Permedia 2 device's probe, which the test includes, linked with
# --gc-sections so that only the probe's path needs the layer's calls)
UNIT_glosscreen := src/dgl/device.c src/dgl/glos.c $(MGAHAL)/hal/src/rg/device.c $(MGAHAL)/hal/src/rg/log.c
build/host/test_glosscreen: $(MGAHAL)/hal/src/rg/3dlabs.c $(MGAHAL)/hal/include/rg/device.h
build/host/test_glosscreen: HOST_CFLAGS += -ffunction-sections -fdata-sections -Wl,--gc-sections
# (virgebe: the ViRGE back end, which the test includes, on the real clipper and heap)
UNIT_virgebe := src/gl/clip.c src/backend/mga/vram.c
build/host/test_virgebe: src/backend/s3/backend.c $(MGAHAL)/hal/include/s3/virge.h
UNIT_pm2be := src/backend/mga/vram.c
build/host/test_pm2be: src/backend/3dlabs/backend.c $(MGAHAL)/hal/include/3dlabs/tri.h   # (the test includes the back end)
# pm2town: GLBENCH's Toy Town (GTOWN.PAK) replayed through the Permedia 2 back end, its chip's triangles counted by
# cause (a tool, not a test: build/host/pm2town ~/GLOSBench/build/data/GTOWN.PAK)
build/host/pm2town: tests/unit/pm2town.c src/backend/3dlabs/backend.c src/backend/mga/vram.c $(MGAHAL)/hal/include/3dlabs/tri.h
	@mkdir -p $(dir $@)
	$(Q)$(HOST_CC) $(HOST_CFLAGS) -O2 -o $@ tests/unit/pm2town.c src/backend/mga/vram.c -lm
# (r128env, tnt2env, savageenv: the Rage 128's, TNT2's and Savage4's texture environments and GL_DGL_texture_env_exact's
# answers; each test includes its back end, linked with --gc-sections, so only what the environments' code reaches
# needs a stub)
build/host/test_r128env: src/backend/rage/backend.c
build/host/test_tnt2env: src/backend/riva/backend.c
build/host/test_savageenv: src/backend/savage/backend.c
build/host/test_r128env build/host/test_tnt2env build/host/test_savageenv: \
    HOST_CFLAGS += -ffunction-sections -fdata-sections -Wl,--gc-sections
UNIT_cpurate := src/dgl/cpurate.c
# (clockstart: DOS-GL's clock measured at init, outside GLOS's GPU lock; clock.c reads GLOS's header for its checks)
UNIT_clockstart := src/dgl/clock.c src/dgl/glos.c
build/host/test_clockstart: HOST_CFLAGS += -I$(GLOS)/include
UNIT_kcache := src/backend/mga/kcache.c src/backend/mga/vram.c
UNIT_rkfprog := $(MGAHAL)/hal/src/nvidia/rkfprog.c
UNIT_r500fp := $(MGAHAL)/hal/src/radeon/r500fp.c $(MGAHAL)/hal/src/radeon/r300tri.c $(MGAHAL)/hal/src/radeon/r300fp.c $(MGAHAL)/hal/src/pir/pir.c
UNIT_progff := src/gl/vertex.c src/gl/fogcoord.c src/gl/texq.c src/gl/buffer.c src/gl/matrix.c src/gl/state.c src/gl/raster.c src/gl/light.c src/gl/texgen.c \
               src/gl/clip.c src/gl/progff.c $(MGAHAL)/hal/src/pir/pir.c
UNIT_nv40vp := $(UNIT_progff) src/gl/progparse.c $(MGAHAL)/hal/src/nvidia/nv40vp.c
UNIT_progfff := $(UNIT_progff) src/gl/progfff.c $(MGAHAL)/hal/src/nvidia/nvfp.c $(MGAHAL)/hal/src/radeon/r300fp.c
UNIT_nvfp := $(MGAHAL)/hal/src/pir/pir.c $(MGAHAL)/hal/src/nvidia/nvfp.c
UNIT_r300fp := $(UNIT_progff) src/gl/progparse.c $(MGAHAL)/hal/src/radeon/r300fp.c
UNIT_r500vs := $(UNIT_progff) src/gl/progparse.c $(MGAHAL)/hal/src/radeon/r500vs.c
UNIT_progparse := $(UNIT_progff) src/gl/progparse.c
UNIT_texstore := src/gl/texstore.c src/gl/texconv.c src/backend/mga/texconv.c
UNIT_lists := src/gl/lists.c src/gl/vertex.c src/gl/fogcoord.c src/gl/texq.c src/gl/buffer.c src/gl/matrix.c src/gl/state.c src/gl/raster.c src/gl/light.c src/gl/texgen.c \
              src/gl/clip.c
UNIT_buffer := src/gl/buffer.c src/gl/vertex.c src/gl/fogcoord.c src/gl/texq.c src/gl/matrix.c src/gl/state.c src/gl/raster.c src/backend/mga/combine.c src/gl/light.c src/gl/texgen.c \
               src/gl/clip.c
UNIT_texconv := src/gl/texconv.c src/backend/mga/texconv.c
UNIT_vram := src/backend/mga/vram.c
UNIT_matrix := src/gl/matrix.c src/gl/state.c src/gl/light.c src/gl/texgen.c src/gl/clip.c
UNIT_clip := src/gl/clip.c
UNIT_assembly := src/gl/vertex.c src/gl/fogcoord.c src/gl/texq.c src/gl/buffer.c src/gl/matrix.c src/gl/state.c src/gl/raster.c src/gl/light.c src/gl/texgen.c \
                 src/gl/clip.c
UNIT_alpha0 := $(UNIT_assembly)
UNIT_fogcoord := $(UNIT_progff) src/gl/lists.c
UNIT_texq := $(UNIT_progff) src/gl/lists.c src/gl/attrib.c src/gl/ext.c
# (ffvcache: the generator's cache under Fifth Wheel's frames, and the NV30 and R300 back ends' tables of compiled
# programs modelled with the cards' own compilers)
UNIT_ffvcache := $(UNIT_texq) $(MGAHAL)/hal/src/nvidia/nv40vp.c $(MGAHAL)/hal/src/radeon/r500vs.c
UNIT_pixpack := src/gl/pixpack.c src/gl/texconv.c src/backend/mga/texconv.c $(UNIT_matrix)
build/host/test_%: tests/unit/test_%.c tests/unit/unit.c tests/unit/unit.h $$(UNIT_$$*) $(wildcard src/gl/*.h)
	@mkdir -p $(dir $@)
	$(Q)$(HOST_CC) $(HOST_CFLAGS) -o $@ $< tests/unit/unit.c $(UNIT_$*) -lm
tests-host: build/host/test_gl_h_abi $(UNIT_TESTS:%=build/host/test_%)
	@set -e; for t in $^; do echo "== $$t"; $$t; done

# Loop C: DOS-GL built for 32-bit Linux (x87 maths, as DJGPP's code) on a
# real card through the HAL's Linux port: the conformance tests, static, for
# a machine with a Matrox chip (tools/rig/run.py; docs/rig.md). Built in the
# dev container (gcc-multilib).
RIG_CFLAGS := -std=gnu99 -O2 -m32 -march=i586 -mfpmath=387 -Wall -Wextra -Werror -Iinclude -I$(MGAHAL)/hal/include -I$(GLOS)/include \
              -DDGL_RIG=1 -DDGL_BUILD_ID='"$(BUILD_ID)-rig"'
RIG_HAL := $(filter-out %/port/djgpp.c %/src/mtrr_fb.c,$(HAL_SRCS)) $(MGAHAL)/hal/port/linux.c
build/rig/%.o: %.c
	@mkdir -p $(dir $@)
	$(Q)$(HOST_CC) $(RIG_CFLAGS) -MMD -MP -c -o $@ $<
build/rig/mgahal/%.o: $(MGAHAL)/%.c
	@mkdir -p $(dir $@)
	$(Q)$(HOST_CC) $(RIG_CFLAGS) -MMD -MP -c -o $@ $<
build/rig/libGL.a: $(DGL_SRCS:%.c=build/rig/%.o) $(GEN_SRCS:%.c=build/rig/%.o) $(call hal_objs,rig,$(RIG_HAL)) \
                   $(DGL_LAST:%.c=build/rig/%.o) $(DGL_LATE:%.c=build/rig/%.o)
	$(Q)rm -f $@ && ar rcs $@ $^
build/rig/conform/%: build/rig/libGL.a tests/conform/ct_rig.c tests/conform/ct.h $$(wildcard tests/conform/$$*_*.c)
	@mkdir -p $(dir $@)
	$(Q)$(HOST_CC) $(RIG_CFLAGS) -static -DCT_NAME='"$*"' $(call ct_flags,$*) -o $@ $(wildcard tests/conform/$*_*.c) \
	  tests/conform/ct_rig.c build/rig/libGL.a -lm
build/rig/softmesh: build/rig/libGL.a tests/rig/softmesh.c tests/conform/ct_rig.c tests/conform/ct.h
	$(Q)$(HOST_CC) $(RIG_CFLAGS) -static -DCT_NAME='"softmesh"' -Itests/conform -o $@ tests/rig/softmesh.c \
	  tests/conform/ct_rig.c build/rig/libGL.a -lm
build/rig/glqlike: build/rig/libGL.a tests/rig/glqlike.c tests/conform/ct_rig.c tests/conform/ct.h
	$(Q)$(HOST_CC) $(RIG_CFLAGS) -static -DCT_NAME='"glqlike"' -Itests/conform -o $@ tests/rig/glqlike.c \
	  tests/conform/ct_rig.c build/rig/libGL.a -lm
# The software renderer's per-triangle cost (docs/b2.md B2.9): FRAMES=, PROF=1 (then tools/soft/attr.py).
soft-meshbench:
	MGA_EXTRA_DIR=$(GLOS) $(MGAHAL)/tools/dev sh -c '$(MAKE) -s GLOS=$(GLOS) rig-build build/rig/softmesh && \
	  cd build/rig && CT_OUT=/tmp DGL_DEVICE=mem FRAMES=$(or $(FRAMES),40) $(if $(PROF),PROF=1) ./softmesh | grep softmesh: && \
	  $(if $(PROF),python3 ../../tools/soft/attr.py ./softmesh samples.txt | head -24,true)'
build/rig/rigbench: build/rig/libGL.a tests/rig/rigbench.c
	$(Q)$(HOST_CC) $(RIG_CFLAGS) -static -o $@ tests/rig/rigbench.c build/rig/libGL.a -lm
rig-build: $(foreach t,$(CONFORM),build/rig/conform/$(t)) build/rig/rigbench
rig:
	MGA_EXTRA_DIR=$(GLOS) $(MGAHAL)/tools/dev $(MAKE) -s GLOS=$(GLOS) rig-build
.PHONY: rig rig-build

# Loop A: the shared harness (86Box with the local patches), run in the
# dev container. Outputs in out/<TEST>/.
TEST ?= hello
CARD ?= g450
loopa: examples dostools
	$(MGAHAL)/tools/dev python3 $(MGAHAL)/tools/loopa/run.py --name $(TEST) \
	  --exe build/exe/$(shell echo $(TEST) | tr a-z A-Z).EXE --card $(CARD) --out $(CURDIR)/out/$(TEST) \
	  $(if $(ARGS),--args="$(ARGS)")

# Toolchain and emulator come from RetroGPU's harness (its tools/setup/versions.mk;
# cached in ~/.cache/mga-glide). dostools and 86box build at the repository root.
setup-djgpp:
	$(MAKE) -C $(MGAHAL) setup-djgpp DJGPP_PREFIX=$(DJGPP_PREFIX)
setup-ow:
	$(MAKE) -C $(MGAHAL) setup-ow
# NASM for the Build engine's assembly (DOS-Ports' Duke3D build: tools/duke3d there)
setup-nasm:
	$(MAKE) -C $(MGAHAL) setup-nasm
# The 16-bit DOS helpers Loop A and the bench put in C:\HX (built with Open Watcom).
dostools:
	$(MAKE) -C $(MGAHAL) dostools
86box:
	$(MAKE) -C $(MGAHAL) 86box

clean:
	rm -rf build out

help:
	@sed -n '3,14p' Makefile
