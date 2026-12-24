# Windowed DOS-GL, W5: the SiS 6326 and the Permedia 2

This is step W5 of the approved plan "Windowed DOS-GL on every card: the app presents its own frames" (2026-12-12): a
DOS-GL program draws in a GLOS desktop window with the card's own engine, and copies each finished frame into the
desktop through GLOS's visible rectangles (DRAW_PRESENT_BEGIN and END), as W2 did for the Radeons
([glwin-w2.md](glwin-w2.md)). GLOS's side is GLOS's code. The two cards have a section each, written on branches w5sis
and w5pm2 and joined on branch w5; the layout of both together is the last section.

## The SiS 6326 (the P3's)

### 1. What the card allows

- **16 bits only.** The 3D engine draws RGB565 and RGB555 (8-bit 3D isn't RGB332, SI2), never 32 bits, and the BIOS has
  no 32-bit mode. A window is 565; a 32-bit (or 24-bit, or 15-bit) desktop gets the software window, said in a
  DGL-WARN line before any claim.
- **The low 4 MB.** The display, the 2D engine, the cursor, the Turbo Queue and the 3D engine's colour and Z writes
  all wrap at 4 MB (SISTRI0's `z-wraps` and `dest-wraps`); only the 3D engine's texture reads reach the upper 4 MB
  (SISTRI0: a texture at 6 MB drawn right), and the CPU through BAR 0 while SR21 D7 (the 8 MB window) is on. The layer
  keeps 3E0000h-400000h (staging, the Turbo Queue's place, the cursor): `rg_vram_reserved`'s one RG_VRES_LAYER range.
  So the front, back and depth buffers lie below 3E0000h, the texture heap anywhere.
- **No ring.** Commands are register writes: each 2D command after the engine reads idle (no Turbo Queue: the P3's
  engine lost work with it), the 3D engine's writes counted against its own FIFO's room (TSTATUS). Nothing is in
  flight once the engine reads idle; there's no ring to stop or renew.
- **The sequencer is behind ports.** SR0B D[6:5] and SR27 D6 make the register window (BAR 1) decode, SR27 D7 is the
  Turbo Queue, SR39 D2 the 3D engine. An app reaches no port (GLOS's `kernel/app/dev.c`: reads FFh, writes dropped),
  so GLOS sets them for the claim (section 4).

### 2. DOS-GL's side (branch w5sis)

#### The window device (`hal/src/rg/sis_glwin.c`)

`rg/sis.c`'s full-screen table can't be a window's (its probe maps the card, its open sets a VBE mode, its swap moves
the display start), so the window has a table of its own, `rg_sis_win_device`, handed out by `rg_window_device` through
the full-screen table's new `win` (`rg_sis_win`, its `window_dev`), as W2's Radeon. It draws with the same layer on the
same context (`rg_sis6326`: the back end reads its offsets and pitch there).

- **Pre-flight (`window_ok`):**
  1. a 6326 (class 0300h) in GLOS's own list of PCI functions (`rg_glwin_pci_find`, glwin.c's shared helper: no port),
     so that no other card's desktop is claimed by this device's DRAW_GPU;
  2. the desktop's depth by `GLOS_DRAW_SCREEN` (any program may ask): not 16 bits, no claim, and one line
     `DGL-WARN GLWIN the SiS 6326 draws 3D at 16 bits only, the desktop is 32 (DGL_GLWIN unset): the software window`
     (`DGL_GLWIN` other than `present` gives the same line with `set`);
  3. glwin.c's pre-flight (VERSION's GPUWIN and DRAW 12/13, CORE_INIT, DRAW_GPU asking for the present path);
  4. `chip`: DRAW_GPU's card the 6326 found, 16 bits, the engine OWNED (GLOS's sis module down for the claim: its
     attach refuses the 3D engine on), BAR 1's 64 KB mapped, 4 MB at least, the screen's pitch a multiple of 8 bytes up
     to 4088 and all of it below 3E0000h. The layer's chip is set from it with no register touched (its PCI location
     bus FFh: no PCI cycle in a window), `sis.fb` GLOS's view, `sis.fb_bytes` GLOS's measure. Any refusal gives the
     card back (`GLOS_GPU_RELEASE`) and says why once (`DGL-WARN GLWIN no present path (DRAW_GPU's 1002:5964, ...)`).
- **The blocks** (glwin.c): rows of 16 pixels (32 bytes: the 2D engine's 8-byte rule; the full screen's proven pitches
  are multiples of 32 bytes); front, back and a Z16 buffer (15 bits used, `SIS_3D_Z_FAR` far, as full screen) at that
  pitch, each asked for with **`GLOS_VRAM_OP_SCREEN`** (op 2, API 2.44: below 4 MB on this card) through
  `rg_glwin_layout`'s new `screen_end` (3E0000h); the texture heap (512 KB at least, 4 MB at most, `DGL_TEXHEAP_KB`)
  with op 0, anywhere. A GLOS before 2.44 answers op 2 with `GLOS_E_ARGUMENT`: glwin.c asks again with op 0, and a
  colour or depth block that lands past 3E0000h is given back and the window refused (the software window next, the
  reason said). The depth buffer is op 2 too: the 3D engine's Z writes wrap at 4 MB, and the window clears it with the
  2D engine.
- **Attach**, under the lock: the register window decoding (82AA/82A8 not ffff) and the engine idle within 100 ms, else
  no window ("the engine not ready"); 8284 D31 cleared (`sis_ece_flush`, as sis.c's open); the context in the blocks;
  both colour buffers black and Z at its farthest by 2D fills; no mode set, display start, cursor, DAC, PCI or
  sequencer write. The back end's install then calls `sis_3d_begin` as full screen (its state reset; its SR39 write is
  an app's port write, dropped: GLOS has the 3D engine on).
- **Swap:** the lock looked at; the engine drained and 8284 D31 cleared (3D drawing leaves it set; the back end's clears
  do the same before their 2D fills); glwin.c's present (BEGIN, one `sis_copy_from` per visible rectangle into the
  screen at the window's origin, clipped to it, the fence, END naming the presented block); the buffers exchanged; the
  lock looked at again as END returns (`after_end`: GLOS's take inside END resynchronised before the next frame);
  quiet only with both engines idle. No flip, no retrace.
- **The fence** (`present_fence`) reads both engines idle within 50 ms without marking the layer stopped (the layer's
  `sis_sync` would set `sis_dead` on a timeout): a slow copy is a warning (`DGL-WARN GLWIN the copies not done within
  50 ms`), not a dead engine.
- **The lock moving** (`lost`: GLOS took the engine at the present for a session, a mode set, a machine, and settled it):
  nothing of the engine's to set up again (no ring; every 2D command writes all six of its registers; the 3D state is
  sent again when DOS-GL's `on_lost` marks GL's state dirty: `sis_3d_target` sets the layer's `dirty`); a stop the
  settle cleared is forgotten (`sis_dead` cleared when the engine reads idle); 8284 D31 cleared; then the blocks:
  GLOS copies none at a take (W2's rule, docs/glwin-w2.md 7.3), so the frame drawn across the take isn't presented
  (the next swap presents nothing, the one after does), and DOS-GL's hook reloads the textures (below).
- **Close:** both engines idle, glwin.c's close (the blocks, the window, the lock), the layer's chip emptied.
- **The rest:** `surface` is sis.c's own (the same context), `read` glwin.c's `rg_glwin_read` after a sync, `idle` and
  `sync` take the lock, no 2D hooks (nothing calls them on a window: DOS-GL draws through its back end and presents
  through `win`), no cursor, no full-screen modes or open.
- **State:** one pointer at `.data`'s very end (`.gnu.linkonce.d.rg_sis_glwin`, as softwhy.c's word), the rest
  allocated at the first `window_ok`: no program's `.bss` or `.bss.*` grows.

#### DOS-GL's back end for the window (`gl/src/backend/sis/window.c`)

The full-screen back end (`backend.c`, unchanged) through its own table: `dgl_sis_win_backend` forwards every hook, and
its `install` also registers `rg_sis_glwin_on_renew`'s hook, which gives up every texture's copy after a take (the back
end's `tex_reset` over the window's heap; GL's own copies stand, each made again at its next use). `context.c`'s cold
`backend_later` maps the window table to it (one comparison; `backend_for`'s code unchanged).

#### Shared files

- `glwin.h`/`glwin.c`: `rg_glwin_layout.screen_end` and the op-2 request with its fallback (the Matrox and the Radeon
  leave it 0: their requests as before).
- `rg/sis_dev.h`: `rg_sis_win`, `rg_sis_win_device`, `rg_sis_glwin_on_renew`.
- `rg/sis.c`: the table's `win` (a pointer value; its code unchanged).
- `device.c` and `device.h`: unchanged (W2's `window_offer` already follows `window_dev`).
- Build lists: `gl/Makefile`, `Makefile`'s `RG_SRCS`, `glide/glide.mk`'s hreplay, `tests/unit/unit.mk`.

### 3. Tests (host)

`tests/unit/test_sis_glwin.c`: a fake GLOS (its PCI list, DRAW_SCREEN, DRAW_GPU, DRAW_VRAM with op 2 placing below
4 MB and op 0 top down from 8 MB, a GLOS before 2.44 refusing op 2, the lock, BEGIN and END with takes inside END),
`sismodel.h`'s 2D engine on the card's 8 MB, and the real `glwin.c`, `sis.c` and the layer's `engine2d.c`, `queue.c`,
`recover.c`:

- **Pre-flight:** no 6326 in the list, no DRAW_GPU; a 32-bit desktop, no claim, the line once; `DGL_GLWIN=soft`; no
  GPUWIN; the 6326 taken (the layer's chip from DRAW_GPU, no register written); each refusal (another card, the engine
  not owned, 16 KB of registers, 2 MB of memory, a pitch off the rule, a screen past 3E0000h, DRAW_GPU at 32 bits)
  gives the card back; the window's modes.
- **Open:** front, back and Z by op 2 below 3E0000h, the heap by op 0 above 4 MB; rows of 608 pixels for 600; both
  colour buffers black and Z 7FFFh at every row's ends; the first present; quiet; no GLOS call inside the present.
- **4 MB rule:** a GLOS before 2.44 (op 2 refused) asked again with op 0; its blocks past 3E0000h refused, every block
  given back; with a 4 MB measure (op 0 low) the window opens. A register window reading ffff refuses the open.
- **Present with clips:** a pattern in the back buffer, two visible rectangles: inside them the screen holds the back
  buffer's pixels at the origin's offset, outside them the desktop's are untouched (every pixel of 640x480 checked);
  END names the presented block; the buffers exchanged. BEGIN refused and OBSCURED: no copy, END still called.
- **Takes:** inside END: resynchronised as END returns, the textures' hook once, the next frame presented; between
  frames: that swap presents nothing, the next does, a stop the settle cleared forgotten; `sync`, `idle` and `read`
  take the lock first.
- **No sequencer write** in any case (the model's SR00-3F compared), no chip.c call (no BIOS, no port, no PCI), nothing
  drawn into the layer's area.

`test_glwin`, `test_radeon_glwin` and the rest unchanged. Host tier: section 6.

### 4. GLOS's side (proposed; GLOS's code)

1. **GPUWIN and DRAW_GPU on 1039:6326, 16-bit 565 desktops only**, the engine OWNED: the sis module detached for the
   claim's life (as rgdesk on a Radeon), `regs` BAR 1's 64 KB (`regs_bytes` 65536) mapped while the lock is held, `vram`
   `rg_vram_measure`'s (SR0C: 8 MB on the P3, this branch's vramres commit).
2. **The sequencer at every hand-over to the claimant** (the claim, and each give-back after a take, `lost` moved): SR0B
   D[6:5] = 11, SR27 D6 = 1, SR27 D7 = 0 (no Turbo Queue), **SR39 D2 = 1 (the 3D engine on)**; SR05's lock as GLOS
   likes (MMIO needs it not). The window writes no sequencer register. At the claim's end: the settle, **SR39 D2 off**
   (the sis module's attach refuses the 3D engine on), then the module's attach.
3. **The claimant's view:** its blocks at their offsets from `base`, and the layer's range 3E0000h-400000h (RG_VRES_LAYER)
   mapped read-write too, never lent or copied: the window writes the staging area (8284 D31's flush: an 8-pixel
   expansion from 3EFE00h to 3EFF00h; the back end's recovery steps).
4. **DRAW_VRAM:** op 2 (`GLOS_VRAM_OP_SCREEN`) for front, back and depth, op 0 for the heap. A W x H window asks three
   blocks of `roundup(W, 16) x 2 x H` bytes (640x480: 600 KB each, 1.8 MB), 4 KB aligned, plus a heap of 512 KB to 4 MB.
   **Depth is op 2, not op 0:** the 3D engine's Z writes wrap at 4 MB. With a 640x480x16 desktop (600 KB) and the
   layer's 128 KB, the low 4 MB holds a 640x480 window's three buffers with 1.5 MB to spare; on a 1024x768 desktop
   (1.5 MB) the same window still fits (0.6 MB spare).
5. **Blocks above 4 MB** (op 0) only where the CPU reaches them distinctly: SR21 D7 on (the BIOS's 4F02 leaves SR21 9Bh)
   and BAR 0 + 4..8 MB claimed by no other PCI function or bridge window (chip.c's `sis_range_claimed`'s test); else
   lend the heap below 4 MB (or measure 4 MB). The window can't check the alias itself: the twin 4 MB down isn't its
   block, and its view faults there.
6. **Takes only inside the present** (BEGIN or END), or at the app's end, kill or release, as GLOS's Radeon rule
   (`ready_for_take`'s Radeon branch extended to the SiS card). The back end draws by register writes with no lock look
   of its own (its hot code unchanged), so a take at a DOS call mid-frame (TOOK_VM, TOOK_SAFE, or the second's late
   fallback) leaves the rest of that frame drawn with whatever 3D state the session left (its target and Z bases),
   possibly over GLOS's screen, until the next swap resynchronises. `quiet` is set only with both engines idle at the
   swap's end, but it stays set while the next frame draws: not a take point on this card either.
7. **The settle** at a take: `rg_engine_settle(0x1039, 0x6326, BAR 1)` (drains 100 ms, then the recovery steps); then the
   sequencer as in 2 before the lock goes back. No copy of the blocks (W2's rule): the window drops one frame and
   reloads its textures.

### 5. Layout

libGL's cold region was full (the cold-region-full note): any growth moves every program's `.data` and `.bss`. The
byte budget was split with the Permedia 2's window (coordinator, 2026-12-21): this branch's pool is `mga_glwin.o`,
`win_mga.o` and `win_radeon.o` at -Os (wholly cold) and `softwhy.o` at -Os (its apart rule, as agp.o's), its own device
at -Oz with its data unpadded (`-malign-data=abi`); the Permedia 2's branch takes `radeon_glwin.o`, drops the unused W0
hooks and supplies the shared helpers (2529ca8, on 1e0895b's chip-table dedupe).

Measured (DJGPP, BUILD_ID fixed, objdump; against main b90586b; the hot `.text` of every object unchanged, sis.o's and
context.o's too):

| Object | Change (bytes) |
|---|---|
| sis_glwin.o (new, -Oz) | +3,100 code, +600 data (cold), +16 `.gnu.linkonce.d` |
| window.o (new, -Oz) | +128 code, +136 data (cold) |
| context.o | +32 (cold: backend_later's comparison) |
| glwin.o (screen_end, op 2) | +128 code, +80 data (cold, at -O2) |
| mga_glwin.o, win_mga.o, win_radeon.o at -Os | -432, -136, -320 |
| softwhy.o at -Os | -304 |
| **This branch's net** | **+3,012** |

With the Permedia 2's helper and dedupe commits under it (their net -2,080) the cold code ends 932 bytes later than
main's in every program linked against libGL (every example but HELLO, which links none, and the 88 conformance
programs: `etext` +932 in each, `.data` and `.bss` one 512-byte step later in each; TEXCUBE's slack 8 bytes to 100,
T01's 264 to 356). No `.bss` added; `.data` grows by the 16-byte pointer at its end. This doesn't fit the budget: the
shortfall is the coordinator's to settle (section 7).

#### Run-once cold code built for size (the second commit)

To win back the rest, cold code that runs once, on demand or never is built for size (GCC's per-function
`optimize("Oz")`): the new `MGA_COLD_ONCE` (`RG_COLD_ONCE`, `DGL_COLD_ONCE`), on functions that no hot function of their
own file reaches by direct calls, even through other cold code. GCC's `-fipa-ra` shapes a caller's registers by its
callee's, so a callee built otherwise would change its callers: each object's hot code (`.text`, `.text.*`) was compared
byte for byte with the relocated fields masked, against the commit before, and is the same in all 168 objects. Tried
and left out because they changed hot code: the riva and savage back ends' `env_exact` (a hot helper they share), the
r300 back end's `cp_lost_resync`, context.c's three cold functions, s3/chip.c's `primary_check`. Left out by the rule
(nothing a swap, present or draw calls, however rarely): the r300 and nv30 back ends' `fk_start`/`bc_start` (a draw's
first copy), cp.c's `cp_lost`/`radeon_cp_lost_stop` (a ring found lost mid-draw), radeon.c's `test_cpoff_tick` (a test
hook in the swap), glos.c's `rg_gpu_slow`.

| File | Functions | Bytes | When they run |
|---|---|---|---|
| hal/src/vds.c | sg_lock, lock_runs, vds_lock_map, vds_map_name | -596 | VDS locks of the Radeon ring's block: its start and stop |
| hal/src/radeon/cp.c | agp_name, agp_fail, wc_on, wc_back, agp_start, agp_stop, agp_say, agp_first_fetch_failed, agp_left | -512 | the ring's AGP/GART and write-combining set-up and teardown: its start and stop |
| gl/src/backend/rage/backend.c | env_exact, tables | -224 | a GL query; the first context |
| gl/src/backend/s3/backend.c | env_exact, read_depth | -208 | a GL query; glReadPixels of depth |
| gl/src/backend/mga/backend.c | read_depth | -144 | glReadPixels of depth |
| hal/src/rg/radeon.c | agp_default, agp_env, test_cpoff_env, cp_trace_log | -128 | the open (environment), a debug trace |
| hal/src/rage/chip.c | r128_engine_setup | -120 | the open, a window's resync |
| gl/src/backend/mga/emit.c | dgl_mga_env_exact | -96 | a GL query |
| hal/src/radeon/engine2d.c | r500_recover, radeon_engine_recover (and the R500 reset clone) | -80 | a stuck engine's recovery |
| gl/src/backend/{nv10,radeon,nv30,r300,sis}/backend.c | env_exact, tables | -64, -48, -32, -32, -16 | a GL query; the first context |
| hal/src/rg/device.c | rg_device_alias, rg_device_env, window_offer | -48 | the device's choice |
| hal/src/rg/mem.c, vbe_soft.c | open_said, open_glos_said | -44, -16 | the open |
| hal/src/rg/glos.c | rg_gpu_attach | -16 | a window's open |
| agp.o, softwhy.o (apart: -Os to -Oz) | the whole file | -32, -16 | the open |
| mga_glwin.o, win_mga.o, win_radeon.o (-Os to -Oz) | the whole file | -20, -16, -8 | (this branch's pool, as agreed) |
| **Total** | | **-2,516** | |

Timing: cp.c's `agp_start` waits for the ring's first fetch and engine2d.c's R500 recovery for its reset steps, each by
the clock or a count of reads, unchanged; no PLL code (clk.c, the RV100's 5 ms rule) is touched. Linked: every libGL
program's cold code ends 2,516 bytes earlier than with the W5 commit alone (98 programs, uniformly), 1,584 bytes earlier
than main b90586b's with w5pm2's two commits under it; no code symbol before the cold code moved.

### 6. Host tier

`tools/regress.sh host` (`MGA_NICE=10`, GLOS's checkout as `MGA_EXTRA_DIR`): PASS, every step (the builds of Glide,
librg and DOS-GL, tests-host with test_sis_glwin and test_vramres, hal-kernel-check, the four kmods, DOS-GL's host
tests and conformance, the software conformance at 8, 16 and 32 bits, the tile check), 23 minutes.

### 7. Open

- **Layout:** 3,012 bytes over this branch's pool (before the Permedia 2's device); more trimming, or a move with A/Bs.
- **Silicon** (the P3), after GLOS's side and the owner's word:
  1. GLOS's log first, read only: `GLOS-GPU gpuwin` with `engine=owned`, the `DGL-GLWIN` open line (colour and depth
     below 3E0000h, the heap at or above 400000h), GLOS's own read-back of the heap's first dword against its twin.
  2. Conformance in a window on the 640x480x16 desktop (`bench_glwin.py`, `run.py --sysvm`, C:\TEST in, C:\OUT out):
     frames equal to full screen's.
  3. TEXCUBE windowed: a drag, a cover, a minimise.
  4. GLQuake demo1 windowed against full screen (320x240 and 640x480, vsync off), two runs each, alternating.
  5. A session switch mid-run (one frame dropped, the `DGL-SIS6326 window: N renews` line at close), a kill mid-frame
     (GLOS's settle, the desktop drawn by the sis module after).
  6. A 24-bit desktop: the software window with its line.
  P3 rules: C:\TEST and C:\OUT only; no APITEST; never ScanDisk or CHKDSK; the onboard sound off (IRQ 9).

### 8. The P3's first W5 session (2026-12-21, 18:04-18:56)

The P3 ran GLOS's W5 test kernel (main e15bb482 + w5b, API 2.44, booted 17:58) with this branch's kit
(`/srv/bulk/glwin-games/w5/p3`, 2866cea, hashes checked; in `C:\TEST\W5`, read back byte for byte). The desktop was
800x600x16 (mode 114h, pitch 1600). Logs, shots and scripts are in `/srv/bulk/w5-bench/p3`. The session stopped at
step 8 on a hang.

- **GLOS's lines:** `GLOS-DISPLAY w5 1039:6326 mem=bar0 df000000+800000h regs=dfff0000+10000h vram=8192KB reserved=1`;
  `GLOS-RGPU up 6326 heap=f0000-800000 free=7104KB largest=4096KB` (the layer's 3E0000h-400000h kept out). For each
  window: `GLOS-GPU gpuwin app=N` (the line itself has no `engine=` word), `GLOS-DISPLAY 2d desktop=cpu app=N (lent to
  its windowed GL; the cursor kept)`, and at the end `GLOS-RGPU release app=N settle=0 at-exit claim-end ...`. GLOS
  logs no read-back of the heap against its twin. The heap's textures above 4 MB drew right, which shows the upper
  4 MB isn't an alias.
- **The open,** the same in every window: `DGL-GLWIN 640x480x16 engine=owned pitch=640 front=34a000 back=2b4000
  z=21e000 heap=400000..800000 screen=0/1600`. Colour and depth lie below 3E0000h (the front ends at it), and the heap
  covers 4-8 MB. A 320x240 window: front 3ba000, back 394000, z 36e000.
- **Each program start from GLOS's shell** opens a stub session first (`GLOS-SESSION begin ... mode=03`, a text-mode
  set and back to the desktop, `... why=stub ... remode=1 t=2283`, about 2.3 s). On a SiS video BIOS mode set GLOS
  sometimes logs `GLOS-WARN vif-stuck at=008c:052c` or `at=008c:0737 state=1` (twice in the session; each time the
  mode set and the program went on).

| Step | Result |
|---|---|
| 3. TEXCUBE windowed (`--bench`, 1500 frames) | 46.6 fps; full screen (`DGL_FULLSCREEN=1`) 62.9 (74%). `presents=1463 refused=38 (desk) errors=0`; `us a present: ... fence 4781 ...`: the 2D copy's 4.8 ms a frame is the difference. `DGL-SIS6326 window: 0 renews, 0 frames dropped, 0 timeouts` |
| 4. Conformance, `bench_glwin.py` (w5b's, with a P3 entry), 800x600x16 | 88 of 88 windowed: 88 claims, 88 owned opens, 88 releases with settle=0, no software window, 0 renews. **75 frames, every one byte for byte as full screen's** (full screen: COMMAND.COM's session with the desktop off). Its only failed check is no-panic, from the vif-stuck line at `glos display on` |
| 5. GLQuake demo1, `-fixedtime`, vsync off (`QW5.EXE`: GLOS.CFG's `[program QDOSDGL.EXE]` makes it a machine) | 640x480: window 8.41, 8.41 fps; full screen 9.16, 9.15 (92%), present 4.85 ms a frame. 320x240: window 21.91, 21.90; full 23.01, 23.03 (95%), present 1.2 ms |
| 6. Drag, cover, minimise (`glos mouse`, `glos desk`, `glos shot`; TEXCUBE 8000 frames) | Pass: dragged partly off the screen's left edge, covered by Notepad and uncovered, minimised and restored by its task bar button, every shot right. `presents=7624 obscured=172 refused=205 ... errors=0/0/0/0/0`, longest present 45.7 ms, ended by its frame count, settle=0 |
| 7. 800x600x24 (the card's BIOS has no 32-bit mode) | GLOS's 2D on the engine at 24 (`2d engine=sis`, heap 160000-800000). `GLOS-GPU gpuwin-off why=format app=0 held=0 bpp=24`, then `DGL-WARN GLWIN the SiS 6326 draws 3D at 16 bits only, the desktop is 24 (DGL_GLWIN unset): the software window` once, then a second line, `DGL-WARN in a GLOS window: GLOS gives no GL window on the card here (display card 1039:6326); software renderer`. TEXCUBE drew in the software window at 3.5 fps. Back to 800x600x16 cleanly |
| 8. A full-screen session (W02, `DGL_FULLSCREEN=1`) over a windowed TEXCUBE | **HANG.** The take came at BEGIN (`GLOS-RGPU take app=98 at=begin waited=4ms begins=1 ends=0`). W02 ran and drew right (crc fe01bce7, the same as T02 full screen); GLOS put the desktop back (`2d lent app=98: the CPU draws until the claim ends`). After that GLOS logged no give-back and no `GLOS-GPU waiting for app=98`. TEXCUBE's thread stayed `blocked` with its ticks frozen at 6013, and the window was black |
| 9. A kill mid-frame | Not run |

- **At the session's start**, W02's full-screen open found the claimant's sequencer and said so: `DGL-SIS6326 registers
  an earlier program left (killed mid-run?) set as the BIOS's text mode has them: SR39 D2 off`. GLOS's take leaves
  SR39 D2 on for the session, and GLOS's own `sis settled ... sr39=00 sr0b=04 ... put back` at the session's end leaves
  the sequencer as the sis module's, not the claimant's.
- **Open (GLOS's):** the claimant parked in PRESENT_BEGIN by a take at=begin is never given the engine back after the
  session ends, nor woken. Steps 8 and 9 are owed after GLOS's fix.
- **The kill that ended it** (the coordinator's `glos kill 103`, at GLOS's request) logged `GLOS-APP kill id=98
  reason=agent` and never completed: the thread stayed blocked in GLOS's `gpu_app_lock`, with no `GLOS-APP end` and no
  release. GLOS's restart (`glos reboot --force`, 2026-12-22 09:06) cleared it.

#### The rerun (2026-12-22, 09:08-09:14, GLOS's pm2own W5 kernel 343608c1)

The kernel (API 2.44, built Dec 22) has GLOS's fixes for the above: the card brought up again under a lent module
after a session, SR39 D2 off at the kernel's takes, the SiS guard's desktop note (85ce4847), a kill waking a GPU-lock
waiter, and GLOS's own video BIOS calls no longer counted as vif-stuck. The kit and the desktop were as before
(800x600x16, the same w5 and `GLOS-RGPU up` lines). No GLOS-WARN, PANIC or CRASH lines all session.

| Step | Result |
|---|---|
| 3. TEXCUBE windowed (`--bench`, 1500 frames) | 46.9 fps windowed, 62.9 full screen (75%); `0 renews`, `errors=0/0/0/0/0`, settle=0 |
| 8. W02 full screen over a windowed TEXCUBE (4000 frames) | **PASS.** `GLOS-RGPU take app=2 at=begin waited=15ms begins=1 ends=0`; W02 drew right (crc fe01bce7) and logged no `registers an earlier program left` line; after it `GLOS-RGPU up 6326 heap=f0000-800000 free=1208KB` (the card up again, the claim's blocks still held) and `2d lent app=2`. TEXCUBE drew again (shot) and ended by its frame count: `DGL-SIS6326 window: 1 renews, 0 frames dropped, 0 timeouts`, `presents=3883 refused=118 errors=0/0/0/0/0`, `longest 5132752` (the BEGIN parked across the session's 5.3 s), release settle=0. GLOS logs no give-back line of its own |
| 9. `glos kill` of a windowed TEXCUBE mid-frame | **PASS.** Done 66 ms after the kill: `GLOS-APP kill id=3 reason=agent`, `GLOS-DPMI exit code=255 killed`, `GLOS-APP end id=3 ... code=255`, `GLOS-RGPU release app=3 settle=0 at-exit claim-end drains=0`, `2d desktop=engine app=3 (its claim ended)`. The desktop drew right after it. The next windowed TEXCUBE claimed and opened as before and drew at 46.0 fps (`0 renews`, `errors=0`, settle=0) |

- **Still open (GLOS's):** each windowed program's start re-modes the desktop as before, the 85ce4847 note
  notwithstanding. The log shows `GLOS-VM ints-off in the video BIOS ... at=008c:00000737`, `GLOS-SESSION begin ...
  mode=03`, then `GLOS-DISPLAY sis settled: sr20=e0 sr21=9b sr27=00 sr2c=00 sr39=00 sr0b=04 sr07=60 put back` and
  `GLOS-SESSION end ... why=stub ... remode=1 t=2287`. The values put back are the desktop mode's own.
- **On pm2own d685bf1c** (2026-12-22 09:30, pack stamp d2032281; the note compared without the module's window bits
  and SR39 D2) the start is unchanged: still `sis settled: sr20=e0 sr21=9b sr27=00 sr2c=00 sr39=00 sr0b=04 sr07=60 put
  back` and `GLOS-SESSION end ... why=stub ... remode=1 t=2303`. One windowed TEXCUBE drew at 46.9 fps, `0 renews, 0
  frames dropped, 0 timeouts`, `presents=1464 refused=37 errors=0/0/0/0/0`, settle=0, and no GLOS-WARN was logged.
- **On GLOS's glw kernel, pm2own 638c6dd0** (2026-12-22 14:43, pack stamp b7b540df) the re-mode is gone: `GLOS-SESSION
  begin ... mode=47 glw=1`, no `sis settled ... put back` and no mode set, `GLOS-SESSION end ... why=stub mode=47
  ticks=0 t=1193` (no remode). glos shot showed the desktop, then the window drawing. TEXCUBE drew at 46.7 fps,
  `presents=1500 refused=1 errors=0/0/0/0/0` (37 desk refusals before, from the re-mode's redraw), `0 renews`,
  settle=0, no GLOS-WARN.
- Steps 4-7 were not repeated (their results above stand).
- Left on the P3: the desktop at 800x600x16; `C:\TEST\W5` and the W02 frame in `C:\OUT` deleted. The ssh master was
  closed.

## The Permedia 2 (the Tualatin's CT6610)

Bench E's Creative CT6610: TI's TVP4020 (104C:3D07; 3Dlabs' own 3D3D:0007 is driven alike), 4 MB of SGRAM, PCI. No
Loop A: 86Box doesn't model the Permedia 2, so the proof is the host test and the bench.

### P1. What existed (b90586b)

- **The full-screen device** (`hal/src/rg/3dlabs.c`): the layer's own modes, the memory clock (75 MHz on the CT6610),
  the input DMA and the async swap, flips queued in the stream. Its `window_ok` returned 0.
- **The layer** (`hal/src/3dlabs`): every buffer is base + y x W + x pixels, W one of TI's 32 widths (`width.c`); 2D
  through the one pipeline's rectangle primitive (`engine2d.c`), whose copy between two widths goes a rectangle a row
  (TI's rule) and is packed at 8 and 16 bits; PATTACH and PM2TWOD proved that copy-from on bench E, byte for byte.
- **GLOS's pieces:** the 3dlabs attach module (`3dlabs_attach.c`, GLOS's desktop), `settle.c`'s Permedia 2 settle
  (drained, else the soft reset with the display's registers kept), GLOS's own modes (`pm2_own_set`, always at one of
  TI's widths).

### P2. The design (branch `w5pm2`)

**One table of its own**, as W2's: `rg_pm2_win_device` (`hal/src/rg/pm2_glwin.c`), which `rg_window_device` hands
out in the full-screen table's place (`rg_pm2_win.window_dev`; `rg_pm2_device`'s `.win` is the only change to
`3dlabs.c`), drawn by the full-screen table's back end (`context.c`'s `backend_later`) on the same context (`rg_pm2`).
No ring: register writes, with the lock looked at by every entry that touches the engine (the back end's hot code has
none, as W2's).

1. **Pre-flight** (`window_ok`):
   - the card in GLOS's list of PCI functions (`rg_glwin_pci_find`, below), so no other card's desktop is ever
     claimed by this device's DRAW_GPU;
   - glwin.c's pre-flight (VERSION, CORE_INIT, DRAW_GPU with `gpuwin` 1);
   - the chip from DRAW_GPU's answer, no register touched: GLOS's card the one found; the engine **OWNED** (else GLOS's
     2D desktop module would share the units with the program's 3D state between frames); region 0's 64 KB mapped;
     2-8 MB; a 16-bit 565 or 32-bit x888 screen whose pitch is one of TI's widths in pixels, 8-byte aligned, within the
     rectangle's 12-bit fields. The layer's `pm2` is set from the answer (its PCI location one where no device
     answers; no PCI cycle, no memory clock, no input DMA, no RAMDAC, no display register).
2. **Buffers** (one GLOS block each, `DRAW_VRAM` op 0, 4 KB-aligned byte ranges):
   - front, back and the localbuffer at **the smallest of TI's widths that holds the window's width** (640 for 640,
     416 for 400): the copy goes a rectangle a row when the desktop's pitch differs, which saves 0.45 MB at 640x480x16
     against the desktop's 800 (GLOS confirmed nothing on its side needs the desktop's pitch). `DGL_PM2_WINPITCH=screen`
     takes the desktop's pitch instead (each visible rectangle one copy: the bench's A/B);
   - the localbuffer's 16 bits at either depth: Z16, or Z15 and the one-bit stencil when stencil is asked for;
   - the texture heap: 256 KB at least, as much as GLOS has at most (`DGL_TEXHEAP_KB` caps it); the back end evicts
     textures oldest first as full screen, and its "heap short" paths (smaller levels, CI8 copies) apply;
   - where GLOS's memory holds the window's colour buffer once but not twice (blocks asked for and given back at
     once, `double_fits`), the window is **drawn and presented from one colour block**: the context stays
     double-buffered, GL_FRONT and GL_BACK the same pixels, which only the copy shows (a DGL-WARN line says so); where
     not even once, no window (the open says why and gives the card back; the next dglInit takes the software window).
3. **Attach** (under the lock): region 0 answering and no reset under way; both apertures the standard view (the CPU's
   texels are the engine's); the engine idle within 100 ms by the settle's look (no input DMA, the FIFO empty, the
   graphics processor not active); the FIFO's room as found; the window's 2D state (`pm2_engine_state`); every buffer
   cleared by block fills (colour black, the localbuffer at its farthest); a Sync.
4. **Present** (glwin.c's order: the drain, BEGIN, the copies, the fence, END):
   - once a present, the **screen's 2D state** (`pm2_engine_state` at the desktop's width and depth: dither, alpha
     blend, depth, stencil, scissor, texture, fog, logic op and the write masks off; the 3D state on would touch the
     copy) and the screen as the target (GLOS's surface at BEGIN: offset, pitch, format);
   - each visible rectangle `pm2_copy_from` from the finished buffer at its pitch, clipped to the rectangle;
   - the **3D state put back** (`pm2_3d_begin`: tri.c's state whole; the swap's RG_SWAP_TARGET retargets the back
     end), then the Sync (TI's tag back through the output FIFO, read only while OutFIFOWords says a word is there)
     within `RG_PRESENT_FENCE_US` (50 ms; GLOS's present limit is 100 ms);
   - no flip, no SuspendUntilFrameBlank, no ScreenBase, no retrace, no cursor, no clock;
   - quiet only with nothing written since a Sync (`pm2_quiet`), or the engine read idle.
5. **A take** (`lost`: GLOS had the engine for a session, a mode set, a machine; its settle drained it or soft-reset
   it; the blocks not copied, their contents undefined): the FIFO's room forgotten; the engine read idle (else
   `pm2_dead`: the back end's `engine_check` ends the program, as at any stop); the window's 2D state and the 3D state
   sent again; and the back end told once (`rg_pm2_glwin_blocks_lost`, read by its device-sync hook, now `synced_win`:
   every texture's copy dropped and its state sent again, as after its engine reset: the texel LUT went with the
   take). The swap syncs at once after a take, so the next frame draws whole. The frame drawn across a take isn't
   presented; a take inside END (GLOS's safe point) is renewed as END returns and that frame is shown.
6. **Close:** the engine idle (glwin.c's fence), the blocks, the window and the lock given back. No text mode, no
   display register.
7. **Not in a window:** the input DMA (the PCI bus is GLOS's), the async swap (it needs the DMA's fences; the front end
   drains before each swap), the memory clock (GLOS's), the cursor, 8-bit desktops (glwin.c's: 565 or x888).

**The shared helpers** (2529ca8, `hal/include/rg/glwin.h`; the SiS window uses them too):
- `rg_glwin_pci_find(match, &out, &err)`: GLOS's SYS STAT `GLOS_STAT_PCI` list, its records stepped by their own size
  (API 2.33's rule), GLOS_E_ROOM's whole records read; the first class-03h record `match` takes, copied: 0; 1 none;
  -1 no list (no GLOS: nothing asked; or GLOS refused it: `err`).
- `rg_glwin_read(base, surface, x, y, w, h, rgba, stride, yield)`: `rg_device.read`'s body for a 565 or x888 window
  buffer through GLOS's view of the card's memory.

### P3. The card's 4 MB

GLOS's memory after the screen (4 KB rounded; the cursor is the RAMDAC's, so GLOS keeps nothing else), a window with
16-bit depth at TI's widths, its texture heap 256 KB at least: "2 bufs" double-buffered, "1 buf" drawn and presented
from one colour block, with the texture heap's KB. "-": larger than the screen.

| Desktop | Free after the screen | 320x240 | 400x300 | 512x384 | 640x480 | 800x600 |
|---|---|---|---|---|---|---|
| 640x480x16 | 3496 KB | 2 bufs, 3040 KB | 2 bufs, 2764 KB | 2 bufs, 2344 KB | 2 bufs, 1696 KB | - |
| 640x480x32 | 2896 KB | 2 bufs, 2144 KB | 2 bufs, 1676 KB | 2 bufs, 976 KB | **1 buf**, 1096 KB | - |
| 800x600x16 | 3156 KB | 2 bufs, 2700 KB | 2 bufs, 2424 KB | 2 bufs, 2004 KB | 2 bufs, 1356 KB | 2 bufs, 336 KB |
| 800x600x32 | 2220 KB | 2 bufs, 1468 KB | 2 bufs, 1000 KB | 2 bufs, 300 KB | **1 buf**, 420 KB | **none** |
| 1024x768x16 | 2560 KB | 2 bufs, 2104 KB | 2 bufs, 1828 KB | 2 bufs, 1408 KB | 2 bufs, 760 KB | **1 buf**, 680 KB |
| 1024x768x32 | 1024 KB | 2 bufs, 272 KB | **1 buf**, 292 KB | **none** | **none** | **none** |

So the games' 640x480 runs double-buffered on 16-bit desktops, with 0.75-1.7 MB of textures (GLQuake's full screen
at 640x480x16 has about 2 MB); at 32 bits it needs one colour block on 640x480 and 800x600 desktops, and has no window
on 1024x768x32 (the software window, after dglInit says why). The conformance programs (640x480) take one block on the
32-bit desktops.

### P4. What GLOS's side needs for the Permedia 2

- **GPUWIN** on a 16- or 32-bit desktop on 104C:3D07 (and 3D3D:0007), in GLOS's own modes (`pm2_own_set`: a pitch of
  TI's widths; a VBE pitch that isn't one sends the program to the software window).
- **DRAW_GPU:** vendor and device; `regs` = region 0 (BAR0), 64 KB at least, mapped while the lock is the program's;
  `base` = a view of the card's memory through an aperture in the standard view (BAR2, ApertureTwo bits 0-9 clear;
  the attach refuses otherwise); `vram` = the measured size (MemConfig's banks: the SiS agent's `rg_vram_measure`,
  3e37b0d); the screen's offset, pitch and format; **`engine` = GLOS_GPU_ENGINE_OWNED**: GLOS's 3dlabs desktop module
  down for the claim's life (as `rgdesk` on the Radeon, W2's G6), the desktop drawn by the CPU meanwhile.
- **DRAW_VRAM:** op 0 (op 2 is op 0 on this card), 4 KB-aligned byte ranges with no notion of pitch; `rg_vram_reserved`
  answers 0 ranges for the Permedia 2 (3e37b0d), so GLOS lends everything but the screen.
- **Takes:** at the program's safe points, preferably inside PRESENT_END (W2's proposal); `rg_engine_settle(0x104C,
  0x3D07, region 0, bus_master)` before GLOS draws or frees anything, then GLOS's own `pm2_settle` guard puts back
  MemConfig, BootAddress and the memory PLL after a RESET (settle.c can't know them); the blocks not copied (their
  contents undefined: the program drops its textures and draws its next frame whole).
- **The present:** END's front at the window's pitch (a TI width x 2 or 4 bytes: always 64-byte aligned); the limit
  100 ms (the program's fence is 50 ms).

### P5. Host tests

`test_pm2_glwin` (354 checks; the real glwin.c, and the layer's fifo.c, engine2d.c, tri.c and tex.c on
`pm2model.h`'s rectangle primitive drawing into a 4 MB VRAM): the pre-flight and every refusal; the open (blocks at
TI's widths, clears by the engine, nothing of the display's written, the first present); swaps at 16 and 32 bits on
640x480, 800x600 and 1024x768 desktops, two pitches (a row a rectangle) and one (`DGL_PM2_WINPITCH=screen`): the
pixels exact inside the two visible rectangles and the screen untouched outside them, the 2D state in every copy,
the 3D state after, the order (sync, BEGIN, copies, Sync, END), END by GLOS's rules (offset and pitch 64-byte aligned,
the pitch the window's width at least, the window inside one of the program's blocks); BEGIN refused and OBSCURED;
takes inside END, between frames and found by the drain, and one leaving the engine stuck (nothing more written, not
quiet); VRAM at 4 MB (double, one block, none and the card given back); the attach's refusals (busy, an aperture not
the standard view); the lock before every entry; the read-back. Mutations of the copy, the 2D state, the 3D put-back,
the take's word and the skipped frame each fail it. With it: `test_glwin` (the helpers), `test_radeon_glwin`
(unchanged, the Radeon on the helpers), `test_radeon_chipid` (chip.c's table against radeon.h's list), `test_winhooks`.

### P6. Layout

libGL's cold region was full (TEXCUBE and T52 8 bytes before their .data's 512-byte boundary; PRBOOMP 80, Q2DGL 72,
QDOSDGL 200, ECHOES 192, FWHEEL 208), so the window pays for itself, each step its own commit:

| Object (TEXCUBE's link; the same in every program) | b90586b | w5pm2 | Bytes |
|---|---|---|---|
| `pm2_glwin.o` (new, -Oz): 4,228 of code, 1,232 of tables and strings | - | 5,460 | +5,460 |
| `radeon_glwin.o`: its copy of RADEON_CHIP_LIST's names dropped for chip.c's table (1e0895b, -2,448), its PCI-list scan and read-back now glwin.c's (2529ca8), -Os (b72216e) | 13,072 | 7,992 | -5,080 |
| `glwin.o`: the helpers (2529ca8), -Os (b72216e: its code 8,240 to 6,144), `RG_COLD_RESERVE` (81671d0, +3,096) | 9,248 | 11,136 | +1,888 |
| `win_nvidia.o`, `win_rage.o`, `win_savage.o`: W0's hooks no window device uses, left out (202d658) | 2,480 | - | -2,480 |
| `chip.o` (Radeon): `radeon_chip_by_id` | 1,312 | 1,392 | +80 |
| the Permedia 2 back end's `synced_win` | 12,488 | 12,568 | +80 |
| `context.o`: `backend_later`'s line | 560 | 592 | +32 |
| **The cold and apart region** | **105,240** | **105,220** | **-20** |

Without the reserve the region would end 3,116 bytes earlier, every program's .data and .bss three 512-byte steps
lower: a move like any other. With the SiS 6326's window too the region ended 452 bytes later than b90586b's with this
reserve, so branch w5 sets it to 2,644: "Layout of both", below.

Against b90586b, relinked with clean build IDs: every program's etext 20-32 bytes lower (TEXCUBE and the conformance
programs -20, the games -20, PRBOOMP -32), and **the .data and .bss of all 94 programs (TEXCUBE, T01-T88, QDOSDGL,
Q2DGL, FWHEEL, ECHOES, PRBOOMP) start where they did**. No code symbol below the cold region moved (the lowest moved,
`fit_colour_555`, is context.c's cold code); `backend.c`'s `.text` is byte for byte as before (`synced` kept out of
line so the table's change didn't drop it from `.text`), and `3dlabs.o`'s, `nvidia.o`'s, `rage.o`'s and `savage.o`'s
differ only in their tables' `.win` word. The cold BSS grows by 64 bytes (the window's state), inside every program's
.data slack (the smallest, QDOSDGL's, 160 to 96); the data symbols after it in .data's tail move by 64: the ViRGE back
end's and its triangle's statics ("apart" code's data, as its code moves with any cold change), glwin.c's four
statics, the EH frame's markers. The next cold code (the SiS window) takes its bytes from the reserve, shrinking it by
as much; a change that needs more pays for itself.

The present's own CPU work at -Os: a host micro-test of glwin.c's present against a lean fake GLOS (x86-64, 2 million
presents, two rectangles) took 75 ns a present at -Os against 50 at -O2; the Radeon's present is ~110 µs on athlon64,
so the difference is below 0.1%.

The W0 hooks left out are in git history: `git show b90586b:hal/src/rg/win_nvidia.c` (and `win_rage.c`,
`win_savage.c`), with `tests/unit/test_winhooks.c`'s cases at the same commit; W3 and W6 restore them with their window
devices (each device's `.win` comment says so).

### P7. The bench plan (the Tualatin, bench E)

Rules: E: is never written; the bench's area is `tools/bench/bench.local.toml`'s `[pc.tualatin]` (`C:\TEST`, its
games under `C:\TEST\GAMES`; `C:\OUT` for results); GLOS is told before each session; `glos reboot` only, no other
restart; games end by their own exit (`DGL_EXIT_AFTER`, timedemos), never a kill, but for step 7.

0. **Needs:** a GLOS kernel with P4 (GLOS's W5 branch), installed by GLOS's session; DOS-GL `w5pm2`'s kit (libGL,
   TEXCUBE, T01-T88, GLQuake, PrBoom, FW1, Echoes relinked), uploaded to `C:\TEST\W5PM2`.
1. **Read-only first:** GLOS's log has `GLOS-GPU gpuwin app=` with `engine=owned` for 104C:3D07; DOS-GL's
   `DGL-GLWIN 640x480x16 engine=owned pitch=640 front=... screen=0/1600` line; GLOS's read-back of the lent blocks
   (the plan's W2-W6 risk check).
2. **Picture:** `bench_glwin.py` conformance in a window at 800x600x16 (double-buffered) and 800x600x32 (one colour
   block: the DGL-WARN line), frames against full screen; TEXCUBE windowed.
3. **The copy's A/B:** GLQuake demo1 windowed at 640x480x16, `DGL_PM2_WINPITCH=screen` against the default, alternating,
   two each, `DGL_STATS=1` (present_ms, the DGL-GLWIN close lines: the present's microseconds).
4. **Games:** GLQuake demo1, PrBoom, FW1, Echoes windowed against full screen (`DGL_FULLSCREEN=1`), two runs each: at
   least 80% of full screen, or the reason written down (full screen's async swap and queued flips have no window
   counterpart; the window drains each frame).
5. **Desktop:** a drag, a cover and a minimise over the GL window (the overlap script).
6. **A session switch** mid-run and back: one frame dropped at most, `DGL-PM2 window: renews 1` at the close, the
   textures right after it.
7. **A kill mid-frame**, last in the session: GLOS's settle (drained, or the soft reset with MemConfig put back by
   its guard), the desktop drawn again, the next program's window right. If the card stays stuck, ask the owner for a
   power cycle (no BIOS call on a dead VGA).
8. **Full-screen A/B** (cold-only change: optional): GLQuake full screen with b90586b's and `w5pm2`'s libGL,
   alternating, two each.

### P8. The first bench session (2026-12-21): no desktop on the card yet, the full-screen references

The Tualatin on GLOS's W5 test kernel (GLOS main e15bb482 + w5b, API 2.44, built Dec 21, up 17:59): the 3dlabs
module linked, the snapshot healthy (`chipconfig=00000026 ... memconfig=a6002021`), no GLOS-WARN. The kit:
/srv/bulk/glwin-games/w5/tualatin (branch w5 2866cea), on the bench in `C:\TEST\W5PM2`, read back identical.

**No desktop, so no window step ran.** `glos display on 800x600x16` set no mode: `GLOS-DISPLAY edid none`,
`modes=0`, `error=no-mode want=800x600x16`, then the same for its fallbacks 640x480x16 and 640x480x8; the display
stayed off in text mode, the card untouched. So there was no `GLOS-DISPLAY w5` line and no GPUWIN, and steps 1-7
above wait. Why, from w5b's display.c and own.c:
- the CT6610's VBE has no linear mode (8-bit banked ones only), and GLOS lists only linear ones;
- GLOS's own modes can't stand in yet: own.c's families are the Matrox, s3, nvidia, radeon and rage, with no 3dlabs
  (P1's `pm2_own_set` isn't called), so `own_max_khz()` is 0; `own_list` also wants an EDID (this card and monitor
  give none) and lists own modes only at depths the BIOS's list has (none here).
- Owed by GLOS before the window session (docs/3dlabs.md, "Owed"): own.c's Permedia 2 family on `pm2_own_set`
  (pitch `pm2_width_pp`), its depths (16 and 32) not taken from the BIOS's list, and sizes without an EDID (or an
  override).

**PrBoom's IWAD** is `C:\TEST\GAMES\DOOM2\DOOM2.WAD` on the bench: the kit's PBD1.RSP names `C:\TEST\GAMES\DOOM`,
which doesn't exist. The session's own RSP, with the right path, is in `C:\TEST\W5PM2`.

**The full-screen references** (step 4's other half, with the desktop off: step 4's `DGL_FULLSCREEN=1` over a
desktop waits for one): each program started by GLOS's shell (a GLOS session in the system VM), 640x480x16, MClk
74.45 MHz (put back to 50.11 at each close), `DGL_PM2_WINPITCH` unset, each ended by its own exit:

| Program | fps | The fleet's visit 1 (12-18, main e46c7711, other builds) |
|---|---|---|
| GLQuake demo1 (`-fixedtime`, `DGL_VSYNC=0`) | 14.92, 14.92 (969 frames, 64.96 s) | 15.2 |
| PrBoom PBD1 (DOOM2 demo1) | 16.07 (1,204 frames) | 18.3 |
| Fifth Wheel FW1 (600 ticks) | 27.60 (569 frames timed) | 41.3 |
| Echoes ECHB fly high | 8.00 (2,399 frames, p99 213.9 ms) | 8.02 |

After every program: `GLOS-DISPLAY 3dlabs settle=idle dmacount=00000000 infifo=258 fifodiscon=00000000 cmd=07` and
`DGL-PM2 mclk put back: ... MemConfig a6002021 BootAddress 00000020`; no GLOS-WARN, GLOS-PANIC, GLOS-CRASH or
DGL-ERROR line. Two `GLOS-VM ints-off in the video BIOS began=v86 c000:00002fbc` lines a program, at the return to
text: the video BIOS's own mode set, as since 12-18. The DGL-WARN lines: GLQuake's "the texture heap is short" (its full
screen in 4 MB), PrBoom's depth 24 + stencil 8 given as 15 + 1 and a blend pair drawn as SRC_ALPHA,
ONE_MINUS_SRC_ALPHA. FW1 at 27.6 against the fleet's 41.3 is from another build of the game and the library, not
looked into: an A/B against main's library would tell whether W5's has a part in it (P9). Logs:
/srv/bulk/w5-bench/tualatin/.

### P9. FW1 and PrBoom, main's library against W5's (2026-12-21, the Tualatin, full screen)

**The pairs** differ only in libGL.a: main's 9451b74 (/srv/bulk/wt-rgpu-batch-1219b) or the kit's (w5 2866cea).
- FW 1ec6fdb (dgk f0ead97) was built once and linked twice; its W5 link is byte for byte the kit's FWHEEL.EXE.
- PrBoom was relinked from the kit build's own objects (DOS-Ports d00272b9); its W5 link is the kit's PRBOOMP.EXE
  and .SYM byte for byte.
- Both used the kit's WORLD.PAK, WORLDHI.PAK and PRBOOM.WAD.

**The link maps** (ab/maps, ab/mapdiff.py):
- Outside libGL.a, every input section is the same size: 6,028,406 bytes in FW, 3,505,708 in PrBoom.
- Inside it, only W5's members differ, in their cold sections.
- The hot code is at the same addresses.
- W5's cold code is about 2,000 bytes shorter than main's (etext -1,996 in FW, -2,000 in PrBoom), so .data and .bss
  start 2,048 bytes lower: FW 3ab000h -> 3aa800h, PrBoom 3e1e00h -> 3e1600h. "Layout of both" (below) expects them
  where main's are, which doesn't hold for these two links.

**Runs:** desktop off, main and W5 alternating, ended by the games' own exits, P8's settings (FW1 with DGK_SERIAL=1
for its FW- lines):

| | main | W5 | W5 against main | Run to run |
|---|---|---|---|---|
| FW1 (600 frames) | 27.35, 27.55 | 27.53, 27.49 | +0.2% | 0.20 / 0.04 fps |
| PrBoom PBD1 | 16.19, 16.18 | 16.15, 16.17 | -0.15% | 0.01 / 0.02 fps |
| FW1 with the fleet's settings (3000 frames, DGL_STATS=1, DGL_VSYNC=0), once each | 27.45 | 27.32 | -0.5% | - |
| PrBoom with the fleet's settings (DGL_COLOR_BITS=16, DGL_STATS=1, DGL_VSYNC=0), once each | 18.49 | 18.40 | -0.5% | - |

So W5's library has no part in FW1's gap: its difference is inside the run-to-run spread. PrBoom ran slightly slower
with it in all three pairings (-0.06% to -0.5%), which is no larger than a fraction of a percent. Every run settled
idle, with no GLOS-WARN.

**The gaps against the fleet's 12-18 run** (kernel e46c7711 with API 2.38 then; MClk 74.45 MHz in both; FW at detail
low, far 110 m, fog haze, soft shadows in both):
- **FW1: the game, not the library or the kernel.**
  - FW 389cd25 was the newest commit before the fleet's 12:35 run (same world hash 73ad2706), and its per-frame
    figures match the fleet log's (912 chip triangles, 534 K pixels). Linked with main's library on today's kernel,
    it runs FW1 (3000 frames) at **41.11** fps, against the fleet's 41.32.
  - 1ec6fdb gets 27.4 at 3000 frames as at 600, so the test's length isn't the cause.
  - At the same FW-STAT (985 triangles a frame), 1ec6fdb's frame costs DOS-GL far more than 389cd25's: 1,503 chip
    triangles against 913, 11,565 FIFO words against 8,304, and 677 K pixels against 535 K (untextured 644 K against
    501 K). The alpha triangles are 541 K against 356 K over the run, cut into 3.72 M chip pieces against 1.95 M.
  - Between the two is d321dc6 ("the atmosphere: the sky by direction, low clouds, the haze in the sky's colour").
    By its description it's the change that applies at low detail; not bisected.
- **PrBoom: the colour depth.** The kit's PBD1 ran without DGL_COLOR_BITS=16, so PrBoom asked for 8-8-8
  (SDL_GL_BUFFER_SIZE 24): a 32-bit screen, with more of its textures as CI8 copies in 4 MB. GLOSBench sets 16, and
  with it PrBoom gets 18.49 and 18.40 against the fleet's 18.33.
- **e756c36** (Fifth Wheel's branch atmlow: LOW and MEDIUM draw the sky as before d321dc6), linked with main's
  library, 2026-12-22: FW1 at 3000 frames, alternating:

  | Build | fps |
  |---|---|
  | e756c36 | 41.01, 41.05 |
  | 389cd25 | 41.13, 41.28 |
  | 1ec6fdb | 27.16 |

  Per frame, e756c36 matches 389cd25: 913 chip triangles, 8,303 FIFO words, 535 K pixels.

### P10. The window session on GLOS's own modes (2026-12-24, GLOS pm2fb 316f05b0, API 2.44 built Dec 23)

**What worked:**
- **Boot:** `GLOS-DISPLAY own-modes=3 max-pclk=230000 family=3dlabs`, `modes=6`; the w5 line
  `104c:3d07 mem=bar2 e5000000+800000h regs=e6000000+20000h vram=4096KB reserved=0`.
- **Desktop:** `glos display on 800x600x16` gave `GLOS-DISPLAY on mode=7fff 800x600x16 pitch=1600 lfb=e5000000
  rgb=5.6.5 dac=0`, then `GLOS-RGPU up 3d07 heap=f0000-400000 free=3136KB`, the 3dlabs module's 2D and its cursor.
- **TEXCUBE windowed** (600 frames, `--bench`):
  - the start: `GLOS-SESSION begin ... glw=1`, no re-mode;
  - the claim: `GLOS-GPU gpuwin app=1`, `2d desktop=cpu app=1 (lent ...; the cursor kept)`;
  - the open: `DGL-GLWIN 640x480x16 engine=owned pitch=640 front=36a000 back=2d4000 z=23e000 heap=f0000..23e000
    screen=0/1600`;
  - **69.5 fps**: presents 595, refused 6 (why=desk), renews 0, blocks 2;
  - a present's 4.0 ms of copies (a rectangle a row, 640 to the screen's 800) and its 0.76 ms fence;
  - the close: `GLOS-RGPU release app=1 settle=0`, the 3dlabs module's 2D back.

**Then a fault, which stopped the session at step 4:**
- The settle line at TEXCUBE's stub session's end read `settle=drained ... fifodiscon=80000000 cmd=02`. The PCI
  command had memory decode only, where the full-screen runs (P8, P9) read 07.
- After `glos display off`, the conformance reference's FULL.BAT ran T01 and T02 in a machine. DOS-GL found
  `Permedia 2 registers not reachable: the VGA's ports are virtual (port 3C8h's write didn't reach the RAMDAC: bb
  read 1e)` and fell to the software renderer, which has no 640x480x16 mode on this BIOS (HX-DONE 2). The settle
  again read cmd=02.
- The next `glos display on 800x600x16` was refused: `GLOS-OWN 3dlabs refused 800x600 ... why=the VGA's ports
  aren't the card's (a GLOS machine's virtual VGA)`, the same for 640x480, `error=own-mode ... fb=00000000`, then
  `GLOS-DISPLAY error=mode-set mode=100 ax=014f`. The display stays off.
- The likely reading is that the card's I/O decode is off (cmd=02) since the windowed claim and nothing put it back.
  GLOS's owner session's display on and off before it left the card able to set modes. It's GLOS's to find; no
  PCI write was made from here. Logs: /srv/bulk/w5-bench/tualatin/win/.

**The rerun on pm2fb 0233ea93** (2026-12-24 00:35; pm2_bus_master(1) sets bus mastering, and pm2_settle puts the PCI
command's I/O, memory and bus-master bits back at each session's end):
- **Steps 1-2:** as before. Desktop `on ... 800x600x16 pitch=1600 lfb=e5000000`, heap f0000-400000 (3,136 KB).
- **Step 3:** TEXCUBE windowed, 69.7 fps, presents 593, refused 8, renews 0, 2 blocks, release settle=0.
  - At the stub session's end (the window's open) GLOS logs `3dlabs pci command 0006 put back to 0007's bits (as
    found at the start)`, then the settle with `cmd=06` (the value read before it).
- **Still not 07 after a window.** With the desktop off, the next full-screen program (T01, a direct start: a
  session of its own, not a machine) found `Permedia 2 registers not reachable ... port 3C8h's write didn't reach the
  RAMDAC` and failed on the software renderer.
  - At that session's end GLOS put 0006 back to 07, and the next one (T02) drew on the card at cmd=07. Its frame
    equals the windowed T02's (crc 33f9a9cc).
  - In the windowed T01 and T02, each window's stub session again found 0006 and put it back.
  - So the I/O bit goes off again during each claim, after the stub session's put-back, and nothing puts it back
    at the program's end (`GLOS-RGPU release ... settle=0`): the first session after a window starts at 0006.
  - Stopped there, by the rule (07 after every window); the desktop was left on at 800x600x16.

### P11. Steps 3-8 on pm2fb 509d6632 (2026-12-24 00:45-02:20)

GLOS puts the PCI command's bits 0-2 back at four points (release, take, text, session). The full-screen runs were
direct starts with the desktop off, since on this kernel a batch file's programs run in a machine with a virtual VGA.
After every run the PCI command was checked, and so were dead ports and software fallbacks. The desktop's on lines
all read `lfb=e5000000`, the game starts' re-modes included. Logs: /srv/bulk/w5-bench/tualatin/win/.

**Put-backs** (all `0006 put back to 0007's bits`):

| At | Count | When |
|---|---|---|
| session | 180 | the windowed start's stub session ends after the window opened (TEXCUBE, the conformance programs, W02) |
| release | 193 | every windowed program's end, after `GLOS-RGPU release ... settle=0` |
| text | 19 | every display off and every desktop depth change; also a GLQuake start's text mode while the desktop was on |
| take | 0 | no take happened (step 8, below) |

- Every full-screen session's settle read cmd=07, including T01 right after TEXCUBE's window.
- The command was 0006 again whenever the desktop had been up since the last put-back, which supports GLOS's
  reading: the chip drops its I/O decode while its VGA is off in the own mode.

**Step 3, TEXCUBE windowed:**
- 69.5 fps at 800x600x16: glw=1, no re-mode, presents 594, refused 7, 2 blocks.
- 43.1 fps at 800x600x32, with `DGL-WARN GLWIN 640x480x32: memory short, one colour block`, heap 1e0000..23e000.

**Step 4, conformance** (88 programs each way):

| Desktop | Result | Notes |
|---|---|---|
| 800x600x16 | **PASS** | 88 claims, owned, lent; 88 releases, all settle=0; 73 frames each way, all identical |
| 800x600x32 | 86 of 88 frames | 88 claims, all one colour block |

- At 32 bits, T27 (copytex) differs in 222,123 pixels and T79 (vramsize) in 184,310, both up to 255 a channel. In the
  window both log `DGL-WARN pm2: out of texture memory: a texture drawn untextured`: the one-block window's heap is
  376 KB (P3's table: about 420).
- Each conformance window's single present was refused at the first BEGIN (why=desk), so GLOS filled it from the
  front buffer; the frames are glReadPixels' and not affected.

**Step 5, games at 800x600x16, two runs each, alternating, re-timed full screen on this kernel:**

| Game | Window | Full screen | Ratio |
|---|---|---|---|
| GLQuake demo1 | 14.20, 14.20 | 14.84, 14.87 | 95.6% |
| PrBoom PBD1 (DGL_COLOR_BITS=16) | 16.23, 16.23 | 18.49, 18.66 | 87.4% |
| FW1 (1ec6fdb, 3000 frames) | 29.93, 29.93 | 27.69, 27.66 | 108% |
| Echoes ECHB fly high | 8.06, 8.06 | 8.01, 8.00 | 100.7% |

- Every window was owned and double-buffered (pitch 640, heap f0000..23e000). A present cost about 4.8 ms: 4.0 ms
  of copies, a rectangle a row, and a 0.76 ms fence.
- The games' windowed starts carry no glw=1 and re-mode the desktop once at the stub session's put-back (GLQuake
  through its GLOS.CFG profile; PrBoom, FW1 and Echoes too). TEXCUBE and the conformance programs don't.
- **The copy A/B** (GLQuake windowed, DGL_STATS=1):

  | Rows | Pitch | Heap | fps | A present |
  |---|---|---|---|---|
  | default | 640 | 1,336 KB | 14.19, 14.19 | 4.1 ms of copies + 0.76 ms fence |
  | `DGL_PM2_WINPITCH=screen` | 800 | 880 KB | 13.77, 13.78 | 13 us of copies + 4.7 ms fence |

  The chip's copy costs the same either way, and the screen pitch costs texture memory, so the default stays.

**Step 6, the 32-bit desktop:**
- One GLQuake windowed: **8.11** fps, one colour block, the texture heap short. A present cost 11 ms: 9.3 ms of
  copies and a 1.7 ms fence.
- Then back to 800x600x16 (`lfb=e5000000`).

**Step 7, drag, cover and minimise** over a running TEXCUBE:
- The drag moved the window (158,79 -> 258,129) and Notepad covered it, with TEXCUBE drawing throughout.
- The minimise click left the window shown, and Notepad's close click missed: Notepad was closed by hand after the
  session. The script's box positions don't match this desktop, so these are not judged.

**Step 8, a session switch: fails.**
- W02 (T02 under another name) with DGL_FULLSCREEN=1 over the running window got a session with `glw=1` (its EXE
  carries the window mark).
- So GLOS made no take and no text mode. DOS-GL's full-screen device found `the Permedia 2's ChipConfig is 00000004:
  its VGA (bit 1) is off` and refused (HX-DONE 2).
- That session's end then settled the engine while the windowed TEXCUBE owned it (`settle=drained ... infifo=125`).
- It's GLOS's to fix: a glw=1 start must still get a full screen when it asks for one, and no settle should touch an
  engine a live claim owns.

**Step 9** was not reached as planned. On step 8's failure the script ended TEXCUBE with `glos kill`: `GLOS-RGPU
release ... settle=0`, the put-back at release, and the desktop's 2D engine back, all clean. The session then stopped
by its rule, so the next window's draw wasn't run. The desktop was turned off at the end (put back at text).

### P12. Step 8's full screen: DOS-GL asks GLOS for the screen (branch `pm2fs`, 2026-12-24)

Step 8's refusal was DOS-GL's probe doing what it must: on a Permedia 2 with its VGA off it makes no BIOS call
(INT 10h on one hung bench E, 2026-12-11), and in a glw=1 session nothing had turned the VGA on. On the VBE-desktop
cards the full-screen open's own 4F02 reaches GLOS's INT 10h handler (display_quiet), which makes the session full
screen; the Permedia 2's open never gets that far. GLOS's answer (its session's design, agreed): no new call; under
GLOS, DOS-GL asks for text mode before it looks at the card again.

- **The fix:** `dgl_glos_screen` (gl/src/dgl/glos.c, cold) is the full-screen choice: `dgl_pick_device`'s, and when that
  stopped on the Permedia 2's VGA (RG_PROBE_STOP) with GLOS there (`rg_glos_present`: GLOS's DPMI entry),
  `rg_pm2_glos_screen` (hal/src/rg/3dlabs.c, cold) issues INT 10h AX=0003h once. display_quiet takes it: the session
  full screen (the take), GLOS's text mode with the card's own text return (the VGA on), the PCI command put back, then
  the BIOS's mode 3. The VGA is read again; on (1), the probe's `found` and then the chooser's stop are forgotten and
  the choice runs again, finding the card as on plain DOS. Still off (-1), the open is refused with `the Permedia 2's
  VGA is still off after INT 10h 0003h (ChipConfig ...): GLOS didn't switch the session to full screen (its text mode).
  Nothing is opened` (157 characters: rg_error's 160), and the choice stops for good with that reason (`rg_choose_stop`:
  the chooser's `stopped` at 2, which `rg_choose_final` reads, so there is never a second INT 10h). The chooser's calls
  are `dgl_glos_screen`'s, not 3dlabs.c's: Glide's host replay (hreplay) builds 3dlabs.c without device.c. The log says
  `DGL-PM2 VGA off under GLOS: asked GLOS for full screen (INT 10h 0003h)` (RG_WARN: RG_INFO lines compile out of the
  default build).
- **Only the opens that want the screen ask:** dglInit's choice after the window path (its `dgl_pick_device` call is now
  `dgl_glos_screen`'s), and dglEnumModes' when `dgl_glos_want` says no window (DGL_FULLSCREEN set, or no window device:
  dglInit takes the screen then too, and a refused `open_glos`, 1, falls through to the same full screen).
  dglGetDeviceInfo keeps the plain choice: QDOSDGL, Q2DGL, Xash, GLOS Bench, dgk and ClassiCube ask it once their
  context is up, but a windowed program asking first would otherwise be taken full screen. A windowed program never
  reaches the chooser: its dglEnumModes lists the window's sizes and its dglInit opens through `open_glos`. SDL's bridge
  calls dglEnumModes from its vesa driver only (video init), which under GLOS it uses when DGL_FULLSCREEN is set or GLOS
  offers no windows; its glos driver lists none.
- **Unchanged:** on plain DOS `rg_glos_present` is 0, so the refusal and its reason are as before and no BIOS call is
  made. A program in an NDOS machine is `pm2_ports_real`'s as before; its INT 10h is its machine's (display_quiet
  answers none for TU_NDOS), whose take of the screen runs GLOS's text mode first (ndscreen.c's R_TAKE).
- **Layout:** +576 bytes of cold code and cold data (3dlabs.o 176 + 264, device.o 56 + 16, glos.o 64), and
  `RG_COLD_RESERVE` 7,748 -> 7,172 (glwin.c). There's no cold BSS: the flag is the chooser's. The cold sections grow by
  4 or 16 bytes at a time and the reserve's by 16, so the total has to be a multiple of 16 for etext to stay put:
  `rg_choose_final` tests `stopped & 2` (4 bytes shorter than `== 2`), which made it 576 where it was 580. Every
  object's hot code is e6fbe6c's byte for byte (349 sections, relocated fields masked: the two retargeted calls are the
  same bytes in the same places). Relinked clean with one build ID (/srv/bulk/pm2fs-layout: TEXCUBE and T01-T88 by gl's
  make, QDOSDGL and Q2DGL by DOS-Ports 7daff27's quake makefiles with tools/quake/build.sh's flags), every program's
  etext, .data and .bss are where e6fbe6c's are. No data symbol moved, and no code below the cold region (the lowest
  that moved, the clipper's `dgl_nf_cvtx`, +64). FWHEEL, ECHOES and PRBOOMP weren't relinked (they need SDL's DOS
  build); 576 is a multiple of 64, so no section's padding changes with it.
- **Host:** `test_glosscreen` (gl/tests/unit) runs dglEnumModes and `dgl_glos_screen` on the real chooser and the
  device's real probe and `rg_pm2_glos_screen` (3dlabs.c included), with a model of ChipConfig and a fake GLOS. It
  checks plain DOS (refused as before, no INT 10h, no later device probed); GLOS with the screen wanted (DGL_FULLSCREEN,
  no window device, DGL_DEVICE=3dlabs: one INT 10h before the second look, then the card and its modes); the VGA on
  already (no INT 10h); GLOS not switching (its reason, every later choice's too, no second INT 10h); and windowed (no
  probe, no INT 10h; dglGetDeviceInfo first refused without one). 57 checks. A mutation of each guard fails it: no INT
  10h at all 25 checks, no GLOS test 8, no once-guard 2, dglGetDeviceInfo through `dgl_glos_screen` 5. `MGA_NICE=10
  tools/regress.sh host` on the commit (2026-12-24 03:01): **PASS**, 24 minutes, every step (Glide's host replay, which
  builds 3dlabs.c without the chooser, among them; `test_glosscreen` 57/57 in gl-tests-host). Logs:
  `out/regress/host-20261224-030142`. No Loop A (86Box has no Permedia 2).
- **Silicon** (on the Tualatin, once GLOS's side lands: display_quiet taking a glw=1 session's INT 10h 0003h as above,
  and no settle of an engine a live claim owns): W02 with DGL_FULLSCREEN=1 over a windowed TEXCUBE should log the
  DGL-PM2 line, then GLOS's take and text mode, then the card's full screen; the window's renew on the way back is step
  8 as planned. 86Box has no Permedia 2.

## Layout of both (branch w5)

Branch w5 is main 9451b74 (libGL as b90586b's) with w5pm2's commits, then w5sis's SiS 6326 window and its run-once
cold code built for size (`MGA_COLD_ONCE`, agp.o and softwhy.o at -Oz, the W5 pool's files). Together they left the
cold region 452 bytes longer than main's with `RG_COLD_RESERVE` at w5pm2's 3,096 (.data and .bss one 512-byte step
higher in 84 of 94 programs); at **2,644** every program's cold code ends within main's 512-byte block. Relinked with
clean build IDs against b90586b (TEXCUBE, T01-T88, and QDOSDGL, Q2DGL, FWHEEL, ECHOES and PRBOOMP from their own
objects):

| Program | etext | Text slack | Cold BSS | Data slack | .data and .bss starts |
|---|---|---|---|---|---|
| TEXCUBE | +4 | 8 -> 4 | +80 | 400 -> 320 | as main's |
| QDOSDGL | +4 | 200 -> 196 | +80 | 160 -> 80 | as main's |
| Q2DGL | +4 | 72 -> 68 | +80 | 384 -> 304 | as main's |
| FWHEEL | +4 | 208 -> 204 | +80 | 368 -> 288 | as main's |
| ECHOES | +4 | 192 -> 188 | +80 | 208 -> 128 | as main's |
| PRBOOMP | 0 | 80 -> 80 | +80 | 448 -> 368 | as main's |
| T01-T88 (88) | +4 | 8-488 -> 4-484 (T52, T84 and T85 at 4) | +80 | 208-304 -> 128-224 | as main's |

- **Code:** no symbol below the cold region moved in any of the 94 (the lowest that moved, `fit_colour_555`, is
  context.c's cold code); each changed object's hot `.text` byte for byte as before (both branches' checks).
- **Data:** the cold BSS is 80 bytes larger (the Permedia 2 window's 64, the SiS window's 16), inside every program's
  .data slack (QDOSDGL's 160 the smallest, now 80); the statics after it in .data's tail (the ViRGE back end's and its
  triangle's, glwin.c's, the EH frame's markers) move by 64.
- **Room left:** 2,644 bytes of reserve in the text region, 80 bytes of data slack in QDOSDGL; text slack as small as
  4 bytes (TEXCUBE, T52, T84, T85), so the next cold change takes its bytes from the reserve, and the check above says so.

**The real programs** (2026-12-21, after P9): the kits' EXEs (/srv/bulk/glwin-games/w5, from 2866cea) against the same
programs built by their own scripts in a fresh worktree of main 9451b74 (DOS-Ports d00272b9's tools/quake and
tools/doom build.sh for QDOSDGL, Q2DGL and PRBOOMP (its .SYM: the same sections), Fifth Wheel 1ec6fdb's and Echoes
161aeb4's `make` against dgk f0ead97, gl's make for TEXCUBE and T01-T88): the same table, every one of the 94 and Q2DGL
with its .data and .bss where main's are, etext +4 (PRBOOMP 0), the cold BSS +80.

**After W3** (branch w3nv, docs/glwin-w3.md "Layout"): the NVIDIA window took this reserve and 1,172 bytes more; the
owner chose to pay with the ViRGE's apart code built for size (its back end and its layer's triangle at -Os: -9,004),
and `RG_COLD_RESERVE` was then 7,820: the same 94 programs, relinked clean against w5's library and w3nv's, have
their .data and .bss where w5's are (etext 8 bytes lower, PRBOOMP 16; the cold BSS's pointer +16), no code symbol below
the cold region moved, and every object's hot code is w5's byte for byte but the ViRGE back end's kept 12-byte
`.text.unlikely` (its size and place w5's). The ViRGE's truthful answer for MODULATE (`env_exact`, glwin-w3.md 6.4)
then took 72 of the reserve: **7,748**, every program's etext, .data and .bss where w5's are. The Permedia 2's full
screen under GLOS (P12) took 576: **7,172**, the same.

**Since 2026-12-24** (`gl/docs/layout.md`) `RG_COLD_RESERVE` is gone: libGL's cold region is a fixed size, padded by
its build (`gl/tools/coldpad.py`) to caps in `gl/Makefile`, and `make check-layout` in the host tier says that growing
it moves nothing else; the layout tools are in `gl/tools/layout`.

**Why P9 saw 2,048 bytes:** its main library came from /srv/bulk/wt-rgpu-batch-1219b, whose `agp.o` dates from
2026-12-19 21:27, before softwhy's commit (fabc54d, 2026-12-20) built agp.c at -Os. No object lists its own compile flags
as a prerequisite, so that worktree's make kept the -O2 object (6,528 bytes against a clean build's 4,528) and linked a
libGL whose cold code was 2,000 bytes longer than main's source gives: member for member that library and a clean build
of 9451b74 differ in `agp.o` alone. Against it W5's looked 1,996-2,000 bytes shorter. The P9 runs therefore compared W5
with a main whose .data and .bss lay 2,048 bytes higher; W5 against a clean main has the same addresses for everything
but the cold region. **The fix** (gl/Makefile): `build/prof_mode`, which every object already depends on, is touched
when the checksum of the file's `DJ_CFLAGS` lines changes (`build/djflags`), so a flag change rebuilds every object. A
worktree built before W5's flag changes (glwin.o, radeon_glwin.o, the W5 pool's files, agp.o and softwhy.o at -Os or
-Oz) rebuilds whole at its next make after the merge instead of linking old objects; prof_mode's content, which
DOS-Ports' build reads, stays the three switches.

