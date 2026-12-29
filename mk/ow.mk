# V=1 shows full command lines.
Q := $(if $(filter 1,$(V)),,@)
# Open Watcom v2 toolchain (runtime DLL, DOS/4GW test programs, HAL).
OWBIN   := $(WATCOM)/binl64
OWENV   := env WATCOM=$(WATCOM) INCLUDE=$(WATCOM)/h PATH=$(OWBIN):$(PATH)
WCC     := $(OWENV) $(OWBIN)/wcc386
WLINK   := $(OWENV) $(OWBIN)/wlink
WLIB    := $(OWENV) $(OWBIN)/wlib
WDUMP   := $(OWENV) $(OWBIN)/wdump

MGA_VERSION := $(shell git describe --always --dirty 2>/dev/null || echo unknown)
OW_CFLAGS := -bt=dos -mf -3s -fp5 -fpi87 -zri -ei -j -zastd=c99 -zq -we -wx \
             -i=glide/include -i=hal/include -i=glide/src -i=build/gen -dMGA_OW=1 -dMGA_GLIDE_VERSION="\"$(MGA_VERSION)\""
ifeq ($(DEBUG),1)
OW_CFLAGS += -od -d1 -dMG_DEBUG=1
else
OW_CFLAGS += -oxt
endif
# REGCRC=1: the HAL's register trace with a running CRC of every register write and WARP vertex, printed at each
# buffer swap and at close (MGL-REGCRC lines): the check that moving Glide's Matrox code behind its back-end table
# changed no write (glide/tools/conform/regcrc.py). build/ow/regcrc_mode rebuilds everything when it changes.
ifeq ($(REGCRC),1)
OW_CFLAGS += -dMGA_TRACE_MMIO=1 -dMGA_REGCRC=1
endif
build/ow/regcrc_mode: FORCE
	@mkdir -p $(dir $@)
	@echo '$(REGCRC)' | cmp -s - $@ || echo '$(REGCRC)' > $@
.PHONY: FORCE
FORCE:
# DLL and HAL code: no stack probes, no default-library references.
OW_DLLFLAGS := -bd -s -zl

# (ow_lib: the target library from its objects, $^. WLIB writes a new library beside the one it names, as
# _wlibNNN.$$$ with NNN the clock's seconds (mod 1000), having only tested that the name was free (no exclusive create),
# then renames it: two libraries made in one directory in the same second shared one file. Under make -j4 a fresh
# tree's mgahal.lib and mgahal_exe.lib came out mixed, and HELLO.EXE's link wanted __DLLstart_; two such WLIBs started
# together end "Unable to replace contents of file" when the other's rename took the file first. So each library is
# made in a directory of its own, $@.wlib, and moved into place.)
define ow_lib
	@rm -rf $@ $@.wlib && mkdir -p $@.wlib
	$(Q)echo "  WLIB    $@"
	$(Q)$(WLIB) -q -b -n $@.wlib/$(@F) $(addprefix +,$^)
	@mv $@.wlib/$(@F) $@ && rmdir $@.wlib
endef

# A header a dependency file still names but that has moved or gone (glide/src/combine/combine.h, moved to
# glide/src/backend/mga with the back-end seam): nothing to make, so the objects that named it are rebuilt and their
# dependency files written afresh, rather than make stopping on an old tree (gcc's -MP gives such targets; Watcom's
# dependency files don't). A header that exists is untouched by these.
glide/src/%.h: ;
hal/include/%.h: ;

build/ow/%.obj: %.c build/ow/regcrc_mode | build/gen/stamp
	@mkdir -p $(dir $@)
	$(Q)echo "  WCC     $<"
	$(Q)$(WCC) $(OW_CFLAGS) $(if $(filter glide/src/% hal/%,$<),$(OW_DLLFLAGS)) -ad=$(@:.obj=.d) -adt=$@ -add=$< -adfs -fo=$@ $<

build/ow/gen/%.obj: build/gen/%.c build/ow/regcrc_mode | build/gen/stamp
	@mkdir -p $(dir $@)
	$(Q)echo "  WCC     $<"
	$(Q)$(WCC) $(OW_CFLAGS) $(OW_DLLFLAGS) -ad=$(@:.obj=.d) -adt=$@ -add=$< -adfs -fo=$@ $<
