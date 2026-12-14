# DOS-GL: OpenGL 1.1 subset for Matrox G400/G450/G200 under DJGPP (PRD.md).
#
#   make                  libGL.a and the examples (DJGPP)
#   make tests-host       host unit tests (Linux gcc)
#   make loopa TEST=hello [CARD=g450] [ARGS=--fail]    run an example in 86Box
#   make quake / loopa-quake GAME=quake2   the Quake ports (tools/quake)
#   make halflife / loopa-halflife MODE=play   Half-Life on Xash3D FWGS (tools/halflife)
#   make doom / loopa-doom MODE=timedemo   PrBoom-plus on SDL3 and DOS-GL (tools/doom)
#   make duke3d / loopa-duke3d MODE=hash   JFDuke3D on SDL3, dgk and DOS-GL (tools/duke3d)
#   make sdl / sdl-examples / loopa-sdl   SDL3 on DOS with DOS-GL (tools/sdl, docs/sdl.md)
#   make conform-bench PC=bench-g400 [TESTS=...]   the conformance suite on a bench PC
#   make soft-conform [BPP=8|16|32] [TESTS=...]   the software renderer's, natively (docs/b2.md)
#   make soft-tilecheck   its tiles against drawing at once, every frame byte for byte (docs/b2.md B2.7)
#   make soft-meshbench [PROF=1]   its per-triangle cost through GL, a 65k-triangle mesh (docs/b2.md B2.9)
# The Matrox HAL, harness and 86Box patches are RetroGPU's: this directory's
# parent, the repository root (PRD D15), so a HAL change and its effect on GL
# are one commit. MGAHAL is always the parent, whatever the environment says.
include config.mk
-include config.local.mk
.SECONDEXPANSION:

MGAHAL   := $(abspath $(CURDIR)/..)
# GLOS's API header (src/dgl/glos.c) comes from its checkout beside RetroGPU (GLOS, default ~/GLOS), on main.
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

# The shared HAL (PRD D15) goes into libGL.a so consumers link only -lGL. Its
# objects are built here, under build/*/mgahal/ (the root's hal/ is only read).
HAL_SRCS := $(addprefix $(MGAHAL)/hal/,src/debug/serial.c src/pci.c src/chip.c src/clocks.c src/vbe.c src/fifo.c \
              src/engine.c src/dac.c src/texhw.c src/present.c src/debug/regtrace.c src/setup/trap.c src/warp.c \
              src/blit.c src/cursor.c src/mtrr.c src/mtrr_fb.c src/vds.c \
              src/rg/device.c src/rg/log.c src/rg/glos.c src/rg/mga.c src/rg/mga_glos.c src/rg/tribuf.c \
              src/virge/chip.c src/virge/engine2d.c src/virge/cursor.c src/virge/tri.c src/rg/virge.c \
              src/tnt2/tnt2.c src/tnt2/rankine.c src/tnt2/rkfprog.c src/tnt2/ctxnv40.c src/tnt2/nv40vp.c src/tnt2/nvfp.c src/rg/tnt2.c \
              src/r128/chip.c src/r128/engine2d.c src/r128/cursor.c src/r128/cce.c src/r128/tri.c \
              src/r128/cce_ucode.c src/rg/r128.c \
              src/radeon/chip.c src/radeon/engine2d.c src/radeon/cursor.c src/radeon/tri.c src/radeon/cp.c src/radeon/r300fp.c \
              src/radeon/cp_ucode.c src/radeon/tcl.c src/radeon/r300tri.c src/radeon/r500fp.c src/radeon/r500vs.c \
              src/radeon/r200tri.c src/radeon/r200tcl.c \
              src/rg/radeon.c src/pir/pir.c \
              src/savage/chip.c src/savage/bci.c src/savage/cursor.c src/savage/engine2d.c src/savage/tri.c \
              src/savage/tex.c src/rg/savage.c \
              src/pm2/chip.c src/pm2/wait.c src/pm2/fifo.c src/pm2/mode.c src/pm2/engine2d.c src/pm2/cursor.c \
              src/pm2/tri.c src/pm2/tex.c src/pm2/mclk.c src/pm2/dma.c src/mode/timing.c src/rg/pm2.c \
              src/rg/mem.c src/rg/vbe_soft.c src/soft/raster.c src/soft/texture.c port/djgpp.c)
hal_objs = $(patsubst $(MGAHAL)/%.c,build/$(1)/mgahal/%.o,$(2))
# Per-test build flags of the conformance tests: those that ask for stencil bits (t33, t45, t59; ct.h's CT_STENCIL) and
# depth bits other than 16 (t45: CT_DEPTH).
ct_flags = $(if $(filter t33 t45 t59,$(1)),-DCT_STENCIL=8)$(if $(filter t45,$(1)), -DCT_DEPTH=24)$(if $(filter t47 t48,$(1)), -DCT_SAMPLES=4)
DGL_SRCS := $(wildcard src/dgl/*.c) $(wildcard src/gl/*.c) $(wildcard src/backend/mga/*.c) $(wildcard src/backend/soft/*.c) \
            $(wildcard src/backend/tnt2/*.c) $(wildcard src/backend/r128/*.c) $(wildcard src/backend/radeon/*.c) \
            $(wildcard src/backend/nv10/*.c) $(wildcard src/backend/r300/*.c) $(wildcard src/backend/nv30/*.c) \
            $(wildcard src/backend/savage/*.c) $(wildcard src/backend/pm2/*.c)
LIB := build/lib/libGL.a

.PHONY: all lib examples sdl sdl-host sdl-examples loopa-sdl tests-host loopa conform conform-dos conform-host soft-conform soft-tilecheck soft-meshbench classicube loopa-classicube quake loopa-quake halflife loopa-halflife doom loopa-doom duke3d loopa-duke3d setup-djgpp setup-ow setup-nasm dostools 86box clean help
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
build/djgpp/src/gl/query.o build/djgpp/mgahal/hal/src/tnt2/nvfp.o build/djgpp/mgahal/hal/src/radeon/r300fp.o \
build/djgpp/src/dgl/cpurate.o: DJ_CFLAGS += -ffunction-sections
build/djgpp/src/dgl/version.o: build/build_id
.PHONY: FORCE
build/prof_mode: FORCE
	@mkdir -p $(dir $@)
	@echo '$(PROF) $(REGCRC)' | cmp -s - $@ || echo '$(PROF) $(REGCRC)' > $@

# Generated: stubs for the GL 1.1 functions not implemented, and the
# dglGetProcAddress table (tools/gen_stubs.py; files rewritten only on change).
GEN_SRCS := build/gen/stubs.c build/gen/procs.c
$(GEN_SRCS) &: tools/gen_stubs.py src/gl/gl11.api $(DGL_SRCS)
	$(Q)python3 tools/gen_stubs.py src/gl src/dgl build/gen

$(LIB): $(DGL_SRCS:%.c=build/djgpp/%.o) $(GEN_SRCS:%.c=build/djgpp/%.o) $(call hal_objs,djgpp,$(HAL_SRCS))
	@mkdir -p $(dir $@)
	$(Q)echo "  AR      $@"
	$(Q)rm -f $@ && $(DJAR) rcs $@ $^
lib: $(LIB)

# Examples: one directory each, linked with the guest test shim (HX- lines).
EXAMPLES := hello probe clear tri cube texcube g4exp texexp resgl shadow plants
build/exe/%.EXE: $(LIB) $(MGAHAL)/tests/shim/hx.c
	@mkdir -p $(dir $@)
	$(Q)echo "  DJLD    $@"
	$(Q)$(DJCC) $(DJ_CFLAGS) $(DJ_TESTFLAGS) -o $@ $(wildcard examples/$(shell echo $* | tr A-Z a-z)/*.c) \
	  $(MGAHAL)/tests/shim/hx.c $(LIB) -lm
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
build/exe/CPURATE.EXE: tools/perf/cpurate_main.c src/dgl/cpurate.c src/dgl/cpurate.h
	@mkdir -p $(dir $@)
	$(Q)echo "  DJLD    $@"
	$(Q)$(DJCC) $(DJ_CFLAGS) -o $@ tools/perf/cpurate_main.c src/dgl/cpurate.c -lm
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
	  $(MGAHAL)/tests/shim/hx.c $(SDL_LIB) $(LIB) -lm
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
	  tests/conform/ct_dos.c $(MGAHAL)/tests/shim/hx.c $(LIB) -lm
	@if [ -e "$(@:.EXE=.exe)" ] && ! [ "$(@:.EXE=.exe)" -ef "$@" ]; then rm -f "$(@:.EXE=.exe)"; fi
build/host/conform/%: $$(wildcard tests/conform/$$*_*.c) tests/conform/ct_host.c tests/conform/ct.h tests/conform/ct_tex.h
	@mkdir -p $(dir $@)
	$(Q)$(HOST_CC) -std=gnu99 -O1 -Wall -Wextra -Werror $(call ct_flags,$*) -o $@ $(wildcard tests/conform/$*_*.c) tests/conform/ct_host.c \
	  -lOSMesa -lm
conform-dos: $(foreach t,$(CONFORM),build/exe/conform/$(shell echo $(t) | tr a-z A-Z).EXE)
conform-host: $(foreach t,$(CONFORM),build/host/conform/$(t))
# The software renderer's conformance (docs/b2.md): each test's Linux build
# drawing in memory, compared with OSMesa natively, in the dev container; at
# BPP bits a pixel (16 by default; 8 dithered, 32).
soft-tilecheck:
	MGA_EXTRA_DIR=$(GLOS) $(MGAHAL)/tools/dev $(MAKE) -s rig-build
	sh tools/conform/tilecheck.sh
soft-conform:
	MGA_EXTRA_DIR=$(GLOS) $(MGAHAL)/tools/dev sh -c '$(MAKE) -s rig-build conform-host && \
	  python3 tools/conform/run.py --soft --bpp $(or $(BPP),16) $(TESTS)'
conform: conform-dos dostools
	$(MGAHAL)/tools/dev sh -c '$(MAKE) conform-host && python3 tools/conform/run.py --card $(CARD) \
	  $(if $(BPP),--bpp $(BPP)) $(if $(PRE),--pre "$(PRE)") $(TESTS)'
# The same on a bench PC (RetroGPU's tools/bench/run.py, on the host: the PC must reach it).
conform-bench: conform-dos
	$(MGAHAL)/tools/dev sh -c '$(MAKE) conform-host && python3 tools/conform/run.py --refs $(TESTS)'
	python3 tools/conform/run.py --bench $(PC) $(if $(PRE),--pre "$(PRE)") $(TESTS)

# ClassiCube (M5): build against libGL.a, and run it in 86Box with the
# procedural test texture pack (tools/classicube/mkpack.py): singleplayer,
# DGL_EXIT_AFTER frames, DGL_STATS lines, console screenshots.
CC_FRAMES ?= 300
classicube: lib
	tools/classicube/build.sh
build/cc/default.zip: tools/classicube/mkpack.py
	@mkdir -p $(dir $@)
	python3 tools/classicube/mkpack.py $@
loopa-classicube: classicube build/cc/default.zip dostools
	$(MGAHAL)/tools/dev python3 $(MGAHAL)/tools/loopa/run.py --name classicube --exe build/cc/CCDOS.EXE \
	  --card $(CARD) --out $(CURDIR)/out/classicube-$(CARD) --args="--singleplayer" \
	  --file "build/cc/default.zip=/TEST/TEXPACKS/DEFAULT.ZIP" \
	  --pre "SET DGL_EXIT_AFTER=$(CC_FRAMES)" --pre "SET DGL_STATS=1" \
	  --timeout 1500 --idle 300 --shots 60,120,180

# The Quake ports (tools/quake): the pinned forks built against libGL.a, run
# in 86Box on the owner's game data (tools/quake/fixtures.py; never committed).
#   make loopa-quake GAME=quake|lq|quake2 [CARD=g450]
quake: lib
	tools/quake/build.sh
loopa-quake: quake dostools
	tools/quake/run.sh $(GAME) $(CARD)

# Half-Life (tools/halflife): the pinned Xash3D FWGS and hlsdk-portable forks
# built into one executable against libGL.a, run in 86Box on the owner's WON
# data (tools/halflife/fixtures.py; never committed).
#   make loopa-halflife MODE=boot|server|maps|map|keys|play [CARD=g450]
halflife: lib
	tools/halflife/build.sh
loopa-halflife: halflife dostools
	tools/halflife/run.sh $(MODE) $(CARD)

# PrBoom-plus (tools/doom): the pinned fork (a local repository, ~/prboom-plus-dos)
# built on SDL3 (build/sdl/dos) and libGL.a, run in 86Box on the owner's IWADs
# (tools/doom/fixtures.py; never committed).
#   make loopa-doom MODE=nodraw|timedemo|play|keys|cmd [CARD=g450]
doom: lib sdl
	tools/doom/build.sh
loopa-doom: doom dostools
	tools/doom/run.sh $(MODE) $(CARD)

# JFDuke3D (tools/duke3d): the fork's dos branch (a local repository, ~/jfduke3d-dos) on SDL3 (build/sdl/dos and,
# for the Linux reference, build/sdl/host), libGL.a, dgk (~/dgk) and GLOS's FM driver (~/GLOS), run in 86Box on the
# shareware data (tools/duke3d/fixtures.py fetches it; never committed).
#   make loopa-duke3d MODE=hash|sound|play|demo|cmd [CARD=g450] [VIDMODE=gl] [DEMO=1|2|3]
#   (demo: the Atomic Edition's own demos, a private fixture: tools/duke3d/fixtures.py --atomic)
duke3d: lib sdl sdl-host
	tools/duke3d/build.sh --host
loopa-duke3d: duke3d dostools
	tools/duke3d/run.sh $(MODE) $(CARD)

# Host unit tests.
HOST_CFLAGS := -std=gnu11 -O1 -g -Wall -Wextra -Werror -Iinclude -I$(MGAHAL)/hal/include
build/host/test_gl_h_abi: tests/unit/test_gl_h_abi.c include/GL/gl.h include/GL/glext.h
	@mkdir -p $(dir $@)
	$(Q)$(HOST_CC) $(HOST_CFLAGS) -Ithird_party/classicube -o $@ $<
# Unit tests: tests/unit/test_<name>.c + UNIT_<name> sources, host gcc.
GL_SRCS := $(wildcard src/gl/*.c)
UNIT_TESTS := matrix clip assembly texconv texstore vram lists buffer rkfprog r500fp progff nv40vp r500vs progparse progfff nvfp r300fp \
              cpurate alpha0 pm2be
UNIT_pm2be := src/backend/mga/vram.c
build/host/test_pm2be: src/backend/pm2/backend.c $(MGAHAL)/hal/include/pm2/tri.h   # (the test includes the back end)
# pm2town: GLBENCH's Toy Town (GTOWN.PAK) replayed through the Permedia 2 back end, its chip's triangles counted by
# cause (a tool, not a test: build/host/pm2town ~/GLOSBench/build/data/GTOWN.PAK)
build/host/pm2town: tests/unit/pm2town.c src/backend/pm2/backend.c src/backend/mga/vram.c $(MGAHAL)/hal/include/pm2/tri.h
	@mkdir -p $(dir $@)
	$(Q)$(HOST_CC) $(HOST_CFLAGS) -O2 -o $@ tests/unit/pm2town.c src/backend/mga/vram.c -lm
UNIT_cpurate := src/dgl/cpurate.c
UNIT_rkfprog := $(MGAHAL)/hal/src/tnt2/rkfprog.c
UNIT_r500fp := $(MGAHAL)/hal/src/radeon/r500fp.c $(MGAHAL)/hal/src/radeon/r300tri.c $(MGAHAL)/hal/src/radeon/r300fp.c $(MGAHAL)/hal/src/pir/pir.c
UNIT_progff := src/gl/vertex.c src/gl/buffer.c src/gl/matrix.c src/gl/state.c src/gl/raster.c src/gl/light.c src/gl/texgen.c \
               src/gl/clip.c src/gl/progff.c $(MGAHAL)/hal/src/pir/pir.c
UNIT_nv40vp := $(UNIT_progff) src/gl/progparse.c $(MGAHAL)/hal/src/tnt2/nv40vp.c
UNIT_progfff := $(UNIT_progff) src/gl/progfff.c $(MGAHAL)/hal/src/tnt2/nvfp.c $(MGAHAL)/hal/src/radeon/r300fp.c
UNIT_nvfp := $(MGAHAL)/hal/src/pir/pir.c $(MGAHAL)/hal/src/tnt2/nvfp.c
UNIT_r300fp := $(UNIT_progff) src/gl/progparse.c $(MGAHAL)/hal/src/radeon/r300fp.c
UNIT_r500vs := $(UNIT_progff) src/gl/progparse.c $(MGAHAL)/hal/src/radeon/r500vs.c
UNIT_progparse := $(UNIT_progff) src/gl/progparse.c
UNIT_texstore := src/gl/texstore.c src/gl/texconv.c src/backend/mga/texconv.c
UNIT_lists := src/gl/lists.c src/gl/vertex.c src/gl/buffer.c src/gl/matrix.c src/gl/state.c src/gl/raster.c src/gl/light.c src/gl/texgen.c \
              src/gl/clip.c
UNIT_buffer := src/gl/buffer.c src/gl/vertex.c src/gl/matrix.c src/gl/state.c src/gl/raster.c src/backend/mga/combine.c src/gl/light.c src/gl/texgen.c \
               src/gl/clip.c
UNIT_texconv := src/gl/texconv.c src/backend/mga/texconv.c
UNIT_vram := src/backend/mga/vram.c
UNIT_matrix := src/gl/matrix.c src/gl/state.c src/gl/light.c src/gl/texgen.c src/gl/clip.c
UNIT_clip := src/gl/clip.c
UNIT_assembly := src/gl/vertex.c src/gl/buffer.c src/gl/matrix.c src/gl/state.c src/gl/raster.c src/gl/light.c src/gl/texgen.c \
                 src/gl/clip.c
UNIT_alpha0 := $(UNIT_assembly)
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
build/rig/libGL.a: $(DGL_SRCS:%.c=build/rig/%.o) $(GEN_SRCS:%.c=build/rig/%.o) $(call hal_objs,rig,$(RIG_HAL))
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
	MGA_EXTRA_DIR=$(GLOS) $(MGAHAL)/tools/dev sh -c '$(MAKE) -s rig-build build/rig/softmesh && \
	  cd build/rig && CT_OUT=/tmp DGL_DEVICE=mem FRAMES=$(or $(FRAMES),40) $(if $(PROF),PROF=1) ./softmesh | grep softmesh: && \
	  $(if $(PROF),python3 ../../tools/soft/attr.py ./softmesh samples.txt | head -24,true)'
build/rig/rigbench: build/rig/libGL.a tests/rig/rigbench.c
	$(Q)$(HOST_CC) $(RIG_CFLAGS) -static -o $@ tests/rig/rigbench.c build/rig/libGL.a -lm
rig-build: $(foreach t,$(CONFORM),build/rig/conform/$(t)) build/rig/rigbench
rig:
	MGA_EXTRA_DIR=$(GLOS) $(MGAHAL)/tools/dev $(MAKE) -s rig-build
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
# NASM for the Build engine's assembly (tools/duke3d's DOS build)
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
	@sed -n '3,12p' Makefile
