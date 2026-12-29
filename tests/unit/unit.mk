# Host unit tests. Each tests/unit/test_*.c is a standalone program built
# with the files listed in its UNIT_<name> variable.
UNIT_TESTS := $(patsubst tests/unit/%.c,%,$(wildcard tests/unit/test_*.c))
UNIT_COMMON := tests/unit/unit.c
UNIT_test_fmt := glide/src/rt/fmt.c
UNIT_test_leload := tests/shim/leload.c build/gen/glapi_names.c
UNIT_test_trap := hal/src/setup/trap.c tests/unit/refrast.c
UNIT_test_texfmt := glide/src/tex/texfmt.c
# (test_pm2glide: the Permedia 2 Glide back end's blend recipes and its alpha test through the chroma test's bounds)
UNIT_test_pm2glide := glide/src/backend/3dlabs/rules.c
UNIT_test_regtrace := hal/src/debug/regtrace.c
UNIT_test_plan := hal/src/vbe.c tests/unit/refrast.c
UNIT_test_present := hal/src/present.c hal/src/engine.c hal/src/texhw.c hal/src/setup/trap.c tests/unit/refrast.c
UNIT_test_setupgold := hal/src/setup/trap.c hal/src/engine.c hal/src/texhw.c hal/src/present.c hal/src/chip.c \
                       tests/unit/refrast.c
UNIT_test_edges := $(UNIT_test_setupgold)
# Also built 32-bit with x87 maths (HOST_CFLAGS32), the arithmetic the DOS
# builds use: needs gcc-multilib (the dev container: tools/dev make tests-host).
UNIT_test_fp :=
UNIT_test_vram := hal/src/vram.c
UNIT_test_mtrr := hal/src/mtrr.c
UNIT_test_edid := hal/src/mode/edid.c
UNIT_test_timing := hal/src/mode/timing.c
UNIT_test_crtc := hal/src/crtc.c hal/src/mode/timing.c
UNIT_test_virge_mode := hal/src/s3/mode.c hal/src/mode/timing.c
# (test_tnt2_mode includes hal/src/nvidia/mode.c itself, its card I/O the test's)
UNIT_test_tnt2_mode := hal/src/mode/timing.c
build/host/tests/test_tnt2_mode: hal/src/nvidia/mode.c hal/include/nvidia/mode.h
# (test_radeon_mode likewise includes hal/src/radeon/mode.c)
UNIT_test_radeon_mode := hal/src/mode/timing.c
build/host/tests/test_radeon_mode: hal/src/radeon/mode.c hal/include/radeon/mode.h
# (test_r128_mode likewise includes hal/src/rage/mode.c)
UNIT_test_r128_mode := hal/src/mode/timing.c
build/host/tests/test_r128_mode: hal/src/rage/mode.c hal/include/rage/mode.h
# (nouveau's NV40 context generator, unmodified, against the tables made from it: its own headers' stand-ins in
# tools/nv40ctx; its loops compare signed with unsigned)
UNIT_test_nv40ctx := tools/nv40ctx/ctxnv40.c hal/src/nvidia/ctxnv40.c
UNIT_CFLAGS_test_nv40ctx := -Itools/nv40ctx -Wno-sign-compare
# (test_pm2_mode includes hal/src/3dlabs/mode.c and width.c itself, its card of registers the test's)
UNIT_test_pm2_mode := hal/src/mode/timing.c hal/src/3dlabs/wait.c
build/host/tests/test_pm2_mode: hal/src/3dlabs/mode.c hal/src/3dlabs/width.c hal/include/3dlabs/pm2.h hal/include/3dlabs/regs_pm2.h hal/include/3dlabs/tri.h
# (test_pm2_2d likewise includes mode.c and engine2d.c, on its model of the rectangle primitive, against sw2d.c)
UNIT_test_pm2_2d := hal/src/mode/timing.c tests/hal/sw2d.c hal/src/3dlabs/wait.c hal/src/3dlabs/width.c
UNIT_CFLAGS_test_pm2_2d := -Itests/hal
build/host/tests/test_pm2_2d: hal/src/3dlabs/mode.c hal/src/3dlabs/engine2d.c hal/include/3dlabs/pm2.h hal/include/3dlabs/regs_pm2.h \
                              tests/unit/pm2model.h
# (test_pm2_attach includes GLOS's 3dlabs module's attach, engine2d.c and cursor.c, on test_pm2_2d's model of the
# rectangle primitive (pm2model.h), a model of the card's PCI configuration and region 0, against sw2d.c)
UNIT_test_pm2_attach := tests/hal/sw2d.c hal/src/3dlabs/wait.c hal/src/3dlabs/width.c
UNIT_CFLAGS_test_pm2_attach := -Itests/hal
build/host/tests/test_pm2_attach: hal/src/rg/3dlabs_attach.c hal/src/3dlabs/engine2d.c hal/src/3dlabs/cursor.c \
                                  tests/unit/pm2model.h hal/include/rg/3dlabs_dev.h hal/include/rg/device.h \
                                  hal/include/3dlabs/pm2.h hal/include/3dlabs/regs_pm2.h
# (test_radeon_attach includes GLOS's radeon module's attach, engine2d.c and nocp.c, on a model of the 2D engine's
# fills, copies and mono host data, a model of the card's PCI configuration and registers, against sw2d.c)
UNIT_test_radeon_attach := tests/hal/sw2d.c
UNIT_CFLAGS_test_radeon_attach := -Itests/hal
build/host/tests/test_radeon_attach: hal/src/rg/radeon_attach.c hal/src/radeon/engine2d.c hal/src/radeon/nocp.c \
                                     hal/include/rg/radeon_dev.h hal/include/rg/device.h hal/include/radeon/radeon.h \
                                     hal/include/radeon/regs_radeon.h
# (test_pm2_tri likewise includes fifo.c, mode.c, engine2d.c, tri.c and tex.c, on its model of the Delta's stores)
UNIT_test_pm2_tri := hal/src/mode/timing.c hal/src/3dlabs/wait.c hal/src/3dlabs/width.c
# (test_pm2_mclk includes mclk.c itself, on its model of Count, the memory clock's PLL, MemConfig and BootAddress)
UNIT_test_pm2_mclk := hal/src/mode/timing.c
build/host/tests/test_pm2_mclk: hal/src/3dlabs/mclk.c hal/include/3dlabs/pm2.h hal/include/3dlabs/regs_pm2.h
build/host/tests/test_pm2_tri: hal/src/3dlabs/fifo.c hal/src/3dlabs/mode.c hal/src/3dlabs/engine2d.c hal/src/3dlabs/tri.c \
                               hal/src/3dlabs/tex.c hal/include/3dlabs/pm2.h hal/include/3dlabs/regs_pm2.h hal/include/3dlabs/tri.h
UNIT_test_rgdev := hal/src/rg/device.c hal/src/rg/log.c
# (the fleet session's clock readers' arithmetic, each family's against its source's formula)
UNIT_test_clk := hal/src/s3/clk.c hal/src/savage/clk.c hal/src/rage/clk.c hal/src/radeon/clk.c
UNIT_test_tribuf := hal/src/rg/tribuf.c
# (the SiS 6326 layer's 2D and cursor image against a model of its engine: the layer's registers go to the test)
UNIT_test_sis6326 := hal/src/sis/engine2d.c hal/src/sis/queue.c hal/src/sis/cursor.c tests/hal/sw2d.c
UNIT_CFLAGS_test_sis6326 := -DSIS6326_MODEL -Itests/hal
build/host/tests/test_sis6326: tests/unit/sismodel.h
# (test_s3_attach: GLOS's s3 module's attach with the layer's engine2d.c against a stuck engine, on a model of the
# card's PCI configuration, CRTC registers and new MMIO)
UNIT_test_s3_attach := hal/src/rg/s3_attach.c hal/src/s3/engine2d.c
build/host/tests/test_s3_attach: hal/include/rg/s3_dev.h hal/include/rg/device.h hal/include/s3/virge.h \
                                 hal/include/s3/regs_virge.h
# (test_sis_attach: GLOS's sis module's attach with the layer's engine2d.c, queue.c, cursor.c and recover.c on the same
# model (sismodel.h), a model of the card's PCI configuration, sequencer and graphics controller, against sw2d.c)
UNIT_test_sis_attach := hal/src/rg/sis_attach.c hal/src/sis/engine2d.c hal/src/sis/queue.c hal/src/sis/cursor.c \
                        hal/src/sis/recover.c tests/hal/sw2d.c
UNIT_CFLAGS_test_sis_attach := -DSIS6326_MODEL -Itests/hal
build/host/tests/test_sis_attach: tests/unit/sismodel.h hal/include/rg/sis_dev.h hal/include/rg/device.h
# (its 3D set-up: the vertex slots, the sort and the direction bit, the queue's room, the state and texture layout)
UNIT_test_sis6326tri := hal/src/sis/tri.c hal/src/sis/tex.c hal/src/sis/queue.c hal/src/sis/recover.c
UNIT_CFLAGS_test_sis6326tri := -DSIS6326_MODEL
# (the 3D probes' OpenGL reference itself: coverage once, texels, wraps, Z, blending, fog)
UNIT_test_sisref := tests/sis/sisref.c
# (GLOS's kernel's part of the windowed-GL plan: the reserved ranges, the measure (the Matrox's probe: chip.c), the
# settle; their Matrox halves, GLOS's Matrox module's, through the hooks; the HAL's state and the port the test's own)
UNIT_test_vramres := hal/src/rg/vramres.c hal/src/rg/settle.c hal/src/rg/vramres_mga.c hal/src/rg/settle_mga.c \
                     hal/src/chip.c
# (the present every device shares, the memory device's CPU copy, the device-neutral GPU lock)
UNIT_test_rgpresent := hal/src/rg/rgpresent.c hal/src/rg/glos.c hal/src/rg/mem.c hal/src/rg/win_mem.c hal/src/rg/log.c
# (each family's window hooks against fake layers that log their calls)
UNIT_test_winhooks := hal/src/rg/win_mga.c hal/src/rg/win_radeon.c hal/src/rg/rgpresent.c
# (the present path every device shares, against a fake GLOS and a fake device: GLOS's header from its checkout,
# GLOS in config.mk; without it, or before its API 2.28, the test says SKIP)
UNIT_test_glwin := hal/src/rg/glwin.c hal/src/rg/glos.c hal/src/rg/log.c hal/src/rg/rgpresent.c
UNIT_CFLAGS_test_glwin := -DRG_GLOS_FAKE -I$(GLOS)/include
# (the Radeon's GLOS window, W2: radeon_glwin.c and cp.c included by the test, on its model of the card, with the
# shared present path, the Radeon's window hooks and vramres.c's ranges; GLOS's header as test_glwin's)
UNIT_test_radeon_glwin := hal/src/rg/glwin.c hal/src/rg/glos.c hal/src/rg/log.c hal/src/rg/rgpresent.c \
                          hal/src/rg/win_radeon.c hal/src/rg/vramres.c
UNIT_CFLAGS_test_radeon_glwin := -DRG_GLOS_FAKE -I$(GLOS)/include
build/host/tests/test_radeon_glwin: hal/src/rg/radeon_glwin.c hal/src/radeon/cp.c hal/include/rg/radeon_dev.h \
                                    hal/include/rg/glwin.h hal/include/rg/device.h hal/include/radeon/radeon.h
# (the Permedia 2's GLOS window, W5: pm2_glwin.c and the layer's fifo.c, engine2d.c, tri.c and tex.c included by the
# test, on test_pm2_2d's model of the rectangle primitive, with the shared present path; GLOS's header as test_glwin's)
UNIT_test_pm2_glwin := hal/src/rg/glwin.c hal/src/rg/glos.c hal/src/rg/log.c hal/src/rg/rgpresent.c hal/src/mode/timing.c \
                       hal/src/3dlabs/wait.c hal/src/3dlabs/width.c
UNIT_CFLAGS_test_pm2_glwin := -DRG_GLOS_FAKE -I$(GLOS)/include
build/host/tests/test_pm2_glwin: hal/src/rg/pm2_glwin.c hal/src/3dlabs/fifo.c hal/src/3dlabs/engine2d.c \
                                 hal/src/3dlabs/tri.c hal/src/3dlabs/tex.c tests/unit/pm2model.h \
                                 hal/include/rg/3dlabs_dev.h hal/include/rg/glwin.h hal/include/3dlabs/pm2.h
# (W5: chip.c's radeon_chip_by_id against radeon.h's list, the table radeon_glwin.c's pre-flight reads)
UNIT_test_radeon_chipid := hal/src/radeon/chip.c
# (the SiS 6326's GLOS window, W5: sis_glwin.c (included by the test) with the shared present path, the real sis.c and the layer's 2D on the
# model of its engine (sismodel.h: the presents' pixels in the card's memory); GLOS's header as test_glwin's)
UNIT_test_sis_glwin := hal/src/rg/glwin.c hal/src/rg/glos.c hal/src/rg/log.c \
                       hal/src/rg/rgpresent.c hal/src/rg/sis.c hal/src/rg/tribuf.c hal/src/sis/engine2d.c \
                       hal/src/sis/queue.c hal/src/sis/recover.c hal/src/sis/cursor.c hal/src/sis/tri.c hal/src/sis/tex.c
UNIT_CFLAGS_test_sis_glwin := -DSIS6326_MODEL -DRG_GLOS_FAKE -I$(GLOS)/include
build/host/tests/test_sis_glwin: hal/src/rg/sis_glwin.c tests/unit/sismodel.h hal/include/rg/sis_dev.h hal/include/rg/glwin.h \
                                 hal/include/rg/device.h
# (the NV30 and NV40 GLOS window, W3: nv_glwin.c (included by the test) with the shared present path, nvidia.c and the
# TNT2 layer's ring, set-up, 2D and 3D set-up on the test's model of the card's pusher and 2D (its memory a memfd mapped
# twice: the chip's, and GLOS's view, which holds only what GLOS lends); settle.c and vramres.c; GLOS's header as
# test_glwin's)
UNIT_test_nv_glwin := hal/src/rg/glwin.c hal/src/rg/glos.c hal/src/rg/log.c hal/src/rg/rgpresent.c hal/src/rg/nvidia.c \
                      hal/src/rg/tribuf.c hal/src/nvidia/tnt2.c hal/src/nvidia/rankine.c hal/src/nvidia/rkfprog.c \
                      hal/src/nvidia/ctxnv40.c hal/src/rg/settle.c hal/src/rg/vramres.c
UNIT_CFLAGS_test_nv_glwin := -DRG_GLOS_FAKE -I$(GLOS)/include
build/host/tests/test_nv_glwin: hal/src/rg/nv_glwin.c hal/include/rg/nvidia_dev.h hal/include/rg/glwin.h \
                                hal/include/nvidia/tnt2.h hal/include/rg/device.h
# (why the software renderer draws: the reason, and its facts against a fake GLOS present or absent; GLOS's header as
# test_glwin's, the GLOS part SKIP without it)
UNIT_test_softwhy := hal/src/rg/softwhy.c hal/src/rg/log.c
UNIT_CFLAGS_test_softwhy := -DRG_GLOS_FAKE -I$(GLOS)/include
UNIT_test_softcov := hal/src/soft/raster.c hal/src/soft/texture.c
UNIT_test_softfmt := hal/src/soft/raster.c hal/src/soft/texture.c
UNIT_test_softtile := hal/src/soft/raster.c hal/src/soft/texture.c
# (test_x87math includes hal/src/x87math.c itself: its x87 forms in the 32-bit build, mga/x87math.h)
build/host/tests/test_x87math build/host32/tests/test_x87math: hal/src/x87math.c hal/include/mga/x87math.h
# (test_tscclock: the DJGPP port's clock arithmetic, mga/tscclock.h alone; 32-bit too, as DOS does 64-bit sums)
UNIT_test_tscclock :=
build/host/tests/test_tscclock build/host32/tests/test_tscclock: hal/include/mga/tscclock.h
# (test_pitclock: the Open Watcom port's timer clock, mga/pitclock.h, on a model of the 8254; 32-bit too)
UNIT_test_pitclock :=
build/host/tests/test_pitclock build/host32/tests/test_pitclock: hal/include/mga/pitclock.h hal/include/mga/tscclock.h
UNIT32_TESTS := test_trap test_setupgold test_fp test_edges test_softcov test_softfmt test_softtile test_x87math \
                test_tscclock test_pitclock

# The software core's speed by class of state (gl/docs/b2.md B2.8): 32-bit, x87, the DOS library's flags.
SOFTBENCH_CFLAGS := -std=gnu99 -O2 -march=i586 -mtune=pentium2 -m32 -mfpmath=387 -Wall -Wextra -Werror -Ihal/include
build/host32/softbench: tests/soft/softbench.c hal/src/soft/raster.c hal/src/soft/texture.c hal/src/soft/internal.h \
                        hal/include/soft/soft.h
	@mkdir -p $(dir $@)
	$(Q)echo "  CC32    $@"
	$(Q)$(HOST_CC) $(SOFTBENCH_CFLAGS) -o $@ tests/soft/softbench.c hal/src/soft/raster.c hal/src/soft/texture.c -lm
softbench: build/host32/softbench
	build/host32/softbench $(SECS)
.PHONY: softbench

tests-host: $(UNIT_TESTS:%=build/host/tests/%) $(UNIT32_TESTS:%=build/host32/tests/%) build/ow/GLIDE2X.OVL
	@set -e; for t in $(UNIT_TESTS:%=build/host/tests/%) $(UNIT32_TESTS:%=build/host32/tests/%); do \
	  echo "== $$t"; FIXTURES_DIR=$(FIXTURES_DIR) $$t; done; \
	  $(PYTHON) tools/ci/ow_loops.py; echo "tests-host: all passed"

build/gen/glapi_names.c build/gen/glapi.h: build/gen/stamp

.SECONDEXPANSION:
build/host/tests/%: tests/unit/%.c $(UNIT_COMMON) $$(UNIT_$$*) build/gen/stamp
	@mkdir -p $(dir $@)
	$(Q)echo "  CC      $@"
	$(Q)$(HOST_CC) $(HOST_CFLAGS) -Itests/shim $(UNIT_CFLAGS_$*) -o $@ $< $(UNIT_COMMON) $(UNIT_$*) -lm

build/host32/tests/%: tests/unit/%.c $(UNIT_COMMON) $$(UNIT_$$*) build/gen/stamp
	@mkdir -p $(dir $@)
	$(Q)echo "  CC32    $@"
	$(Q)$(HOST_CC) $(HOST_CFLAGS32) -Itests/shim -o $@ $< $(UNIT_COMMON) $(UNIT_$*) -lm
# (test_agp includes hal/src/agp.c itself, on its model of t42pro's 855PM and Mobility 9600: docs/radeon.md's AGP part)
UNIT_test_agp :=
build/host/tests/test_agp: hal/src/agp.c hal/include/mga/agp.h
# (test_vds includes hal/src/vds.c itself, on its models of VDS hosts: vds_lock_map's ways)
UNIT_test_vds :=
build/host/tests/test_vds: hal/src/vds.c hal/include/mga/vds.h
# (test_xmsring includes hal/src/warp.c itself, on its models of DOS memory, GLOS's DRAW CACHE, VDS and an XMS
# driver: the DMA rings' memory, docs/g400-warp.md)
UNIT_test_xmsring :=
build/host/tests/test_xmsring: hal/src/warp.c hal/include/mga/warp.h hal/include/mga/sys.h
# (test_warpstall likewise, on its model of the G400's channels: the DMA's waits on a stopped stream, the switch's
# drain, docs/g400-warp.md)
UNIT_test_warpstall :=
UNIT_CFLAGS_test_warpstall := -Wno-maybe-uninitialized   # (dma_setup's ph through this model's XMS-less stubs: GCC 13's guess)
build/host/tests/test_warpstall: hal/src/warp.c hal/include/mga/warp.h hal/include/mga/sys.h
# (test_cplost includes hal/src/radeon/cp.c itself, on its model of t42pro's RV350: a ring turned off under the program
# told from a stuck engine, docs/radeon.md "A ring turned off under DOS-GL")
UNIT_test_cplost :=
build/host/tests/test_cplost: hal/src/radeon/cp.c hal/include/radeon/radeon.h hal/include/radeon/regs_radeon.h
# (test_r500reset includes hal/src/radeon/engine2d.c and nocp.c itself, on its model of athlon64's X1650 Pro with its
# geometry assembler stuck (RBBM_STATUS 94000140): the R500's reset, radeon/r500reset.h, and DOS-GL's recovery with it)
UNIT_test_r500reset :=
build/host/tests/test_r500reset: hal/src/radeon/engine2d.c hal/src/radeon/nocp.c hal/include/radeon/r500reset.h \
                                 hal/include/radeon/radeon.h hal/include/radeon/regs_radeon.h
# (test_r300reset includes radeon/r500reset.h's body itself, on its model of t42pro's RV350, the X550's RV370 and the
# X700's RV410 with the geometry assembler stuck: the R300 and R400 families' reset in Linux's r300_asic_reset order)
UNIT_test_r300reset :=
build/host/tests/test_r300reset: hal/include/radeon/r500reset.h hal/include/radeon/radeon.h hal/include/radeon/regs_radeon.h
# (test_r3tries includes tests/radeon/r3tries.h, R3STUCK's recovery tries, on its model of t42pro's RV350 with the GA
# stuck: gasoft, linux (r300_asic_reset's order), clocks, finish and feed)
UNIT_test_r3tries :=
build/host/tests/test_r3tries: tests/radeon/r3tries.h hal/include/radeon/r500reset.h hal/include/radeon/regs_r300.h
# (test_cppacket includes hal/src/radeon/cp.c itself and links engine2d.c, r300tri.c, r500fp.c, tcl.c and r200tcl.c, on
# its model of a command processor that parses what it is given: whole packets and whole units at the upload ports
# only, a program frozen at any register access, docs/radeon.md "Whole packets")
UNIT_test_cppacket := hal/src/radeon/engine2d.c hal/src/radeon/r300tri.c hal/src/radeon/r500fp.c hal/src/radeon/tcl.c \
                      hal/src/radeon/r200tcl.c
build/host/tests/test_cppacket: hal/src/radeon/cp.c hal/include/radeon/radeon.h hal/include/radeon/regs_radeon.h \
                                hal/include/radeon/r500reset.h hal/include/radeon/regs_r300.h hal/include/radeon/regs_r500.h
# (test_cpprobe includes hal/src/radeon/cp.c itself, built with the freeze probe (gl/Makefile's PROBE=1), on its model
# of an engine left waiting: docs/radeon.md "The freeze probe")
UNIT_test_cpprobe :=
UNIT_CFLAGS_test_cpprobe := -DRADEON_FREEZE_PROBE=1
build/host/tests/test_cpprobe: hal/src/radeon/cp.c hal/include/radeon/radeon.h hal/include/radeon/regs_radeon.h
# (test_pm2_dma includes fifo.c and dma.c itself, on its model of the chip's DMA controller)
UNIT_test_pm2_dma := hal/src/mode/timing.c
build/host/tests/test_pm2_dma: hal/src/3dlabs/fifo.c hal/src/3dlabs/dma.c hal/include/3dlabs/pm2.h hal/include/3dlabs/regs_pm2.h
