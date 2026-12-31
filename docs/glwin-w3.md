# Windowed DOS-GL, W3: the NV30 and NV40 families (host first, 2026-12-22)

This is step W3 of the approved plan "Windowed DOS-GL on every card: the app presents its own frames" (2026-12-12): a
DOS-GL program draws in a GLOS desktop window on the card's own engine and presents each finished frame through GLOS's
visible rectangles with the card's 2D engine (DRAW_PRESENT_BEGIN and END), as W2 did for the Radeons
([glwin-w2.md](glwin-w2.md)) and W5 for the SiS 6326 and the Permedia 2 ([glwin-w5.md](glwin-w5.md)). GLOS's side is
GLOS's code; what it needs is section 5.

The cards: the TNT2 layer's arch 30 and 40 ([nv30.md](nv30.md), [nv40.md](nv40.md)): p4cuda's GeForce 7600 GT (G73,
10DE:0391, 256 MB), the GeForce 6200 (NV43, 10DE:014F, 128 MB) and bench G's FX 5200 (NV34, 10DE:0322, 128 MB). The
TNT2 and the NV1x (arch 4 and 10) wait for W6. Branch `w3nv`, on `w5` (d3c300c). Host only: no bench was touched.

## 1. What existed (w5, d3c300c)

- **The full-screen device** (`hal/src/rg/nvidia.c`): VBE modes, the layer's bring-up after the mode set
  (`tnt2_accel_init`), buffers from offset 0, flips by the display start. `window_ok` 0, `open_glos` 1, no `.win`
  (W0's hooks, `win_nvidia.c`, were left out at W5 for libGL's cold room).
- **The layer** (`hal/src/nvidia/tnt2.c`): one DMA channel, a 32 KB command ring in video memory at `fb_usable`, read
  through a DMA object; RAMHT, the objects and (from the NV1x on) the context images in PRAMIN, reached through BAR0's
  1 MB window at 700000h and lying reversed over the card's top 512 KB; the images' scratch (64 KB), the white texel and
  the NV34's cursor after the ring. All of it is the top `TNT2_TOP_RESERVED` (640 KB from the NV1x on), which
  `rg_vram_reserved` already gives GLOS as one `RG_VRES_LAYER` range.
- **The back end** (`gl/src/backend/nv30`): every video-memory user of its own comes from the heap the device gives it
  (`tex_reset(mem_start, mem_end)`): the fragment programs' 32 slots and their 256 KB ring, the queries' reports, the
  transform's 2 MB streaming area, the 1 MB index cache, the buffer objects' cache (4 MB and up), the multisample
  buffers, the renderbuffers and every texture. Its 3D class is started by its `install` (`tnt2_rankine_init`: NV34's
  context image and table, or the NV40's context program and image, then the object and its defaults).
- **The settle** (`hal/src/rg/settle.c`): NV's was there (the user area's GET and PUT, PGRAPH's status; else PFIFO and
  PGRAPH reset through PMC), but no GLOS path called it.

## 2. The design

### Who owns the engine

GLOS has no NVIDIA 2D module: its desktop and pointer are drawn by the CPU into the VBE frame buffer, and nothing of
GLOS's drives PFIFO or PGRAPH. So the claim is W2's "owned" rule with nothing to detach: DRAW_GPU answers
`GLOS_GPU_ENGINE_OWNED`, the engine is the program's for the claim's life, and GLOS takes it back only for a session, a
mode set, a machine, the program's end, kill or release, each with a settle (section 2, "Settle").

**The bring-up at the open is the layer's own, whole** (`tnt2_accel_init`, as full screen runs it after its mode set):
PFIFO and PGRAPH reset through PMC_ENABLE's bits 8-15 (the display's units are not among them), PTIMER's rate, PMC's
interrupt enable 0, PFB's tile regions off, PGRAPH's set-up, RAMHT and the objects, the channel in DMA mode, the ring
from its start. Every full-screen open has done this with the BIOS's mode on the screen since T1, and the display was
never disturbed (NSHOW, NSPLIT and RGDEV, watched on all three cards). It is safe under GLOS's desktop for the same
reason, and GLOS uses none of the units it resets. One write of it is a display unit's: on the G73, X.org's G7x set-up
ORs bit 20 into PRAMDAC 680608h (TEST_CONTROL; the bit isn't named in nouveau's headers). Full screen sets it at every
open and it stays set; the window does the same rather than change the layer's hot file. The bench's first step reads
the register under GLOS's desktop before and after a claim (section 7). Nothing else of the open writes a CRTC, DAC,
cursor or VBE register (the host test compares PCRTC to PRAMDAC, 600000h-6FFFFFh, before and after).

### The open (the window device, `hal/src/rg/nv_glwin.c`)

`rg/nvidia.c`'s table can't be a window's, so the window has a table of its own, `rg_nv_win_device`, handed out through
the full-screen table's new `.win` (`rg_tnt2_win`, its `window_dev`), as W2's Radeon and W5's two. Its drawing is the
same layer's on the same context (`rg_tnt2`), by the same back end (`context.c`'s `backend_later` maps the window table
to `dgl_nv30_backend`).

1. **Pre-flight** (`window_ok`): an arch-30 or arch-40 chip of `TNT2_CHIP_LIST` (a VGA controller) in GLOS's list of
   PCI functions (`rg_glwin_pci_find`: an app reaches no port), else silence: an NV11's, a TNT2's or a Radeon's desktop
   never sees this device's DRAW_GPU. Then glwin.c's (VERSION, CORE_INIT, DRAW_GPU with `gpuwin` 1). `DGL_GLWIN` other
   than `present`: one `DGL-WARN GLWIN no present path (DGL_GLWIN): the software window`.
2. **The chip** from DRAW_GPU, no register touched: the card found; the engine OWNED; `regs_bytes` at least 801000h
   (PRAMIN's window at 7 MB and the FIFO's user area, PUT at 800040h); 16 MB of memory at least, whole megabytes; a
   screen at a 64-byte offset with rows of a multiple of 64 bytes holding its width (the 2D surfaces' rule;
   1400x1050x16's 2800-byte rows fail it). The layer's `tnt2` from the answer: PCI location bus FFh (no PCI cycle),
   arch, name (`tnt2_chip_name`, a cold accessor of tnt2.c's table), `fb_size` GLOS's measure, `fb_usable` below the
   reserved top, `tnt2_regs` GLOS's BAR0, `tnt2_fb` GLOS's view. Any refusal gives the card back and says why once.
3. **The blocks** (glwin.c, op 0; op 2 is op 0 on this card): rows of 32 pixels (64 or 128 bytes: Rankine's and the 2D
   surfaces' multiple of 64), front, back and depth (Z16 at 16 bits, Z24S8 at 32: the chip pairs the depth's size with
   the colour's) at that pitch, then the texture heap: 4 MB at least (the back end's fixed areas: the streams 2 MB, the
   index cache 1 MB, the programs' ring and slots), as much as GLOS has at most (`DGL_TEXHEAP_KB` caps it).
4. **Attach**, under the lock: PFB 10020Ch's size equal to GLOS's measure (the ring and PRAMIN are placed from the
   top), the engine found idle within 100 ms by PFIFO's own registers (below: else another program's ring, or no
   settle), then `tnt2_accel_init`, the colour buffers black and depth at its farthest by 2D fills, idle within 500 ms.
   The back end's install then starts its 3D class as full screen.

**Where every video-memory user lies:**

| What | Where |
|---|---|
| Front, back, depth | three GLOS blocks |
| Textures, renderbuffers, multisample buffers | the heap block (the back end's allocator over `mem_start`..`mem_end`) |
| Fragment programs: 32 slots of 2 KB, the 256 KB program ring | the heap block (`tex_reset`'s first 64 KB, then the allocator) |
| The transform's streaming area (2 MB), the index cache (1 MB), the buffer objects' cache (4 MB and up) | the heap block |
| The occlusion queries' reports (2.3 KB) | the heap block; counted only below 16 MB (QUERY_GET's 24-bit offset): GLOS's heap lies in its 32 MB kernel window, top down, so a heap of several MB starts below 16 MB; past it the back end says so once and counts 0 |
| The ring (32 KB), the images' scratch (64 KB), the white texel, the NV34's cursor (unused in a window) | the reserved top, from `fb_usable` |
| RAMHT, the objects, the NV34's context table and image, the NV40's context image | PRAMIN, the reserved top's 512 KB, through BAR0's window |
| The screen | GLOS's, written only by the present's blits |

The CPU of the program touches only its blocks, the reserved top and the card memory's first byte: the layer's kick
reads video memory byte 0 before each PUT write (nv_local.h's WRITE_PUT, so the ring's writes are out first). Reading
the ring's own first byte instead would be the same flush, but GCC then keeps the ring's pointer in a register across
`ring_wait_for` and tnt2.o's hot code shrinks by 16 bytes; so the line stays, and GLOS maps that page (section 5).

### The present

glwin.c's order: the drain (the device's sync), BEGIN, one blit per visible rectangle, the fence, END. Each blit is the
layer's copy from another surface (`tnt2_set_target` on the screen, the clip, `tnt2_copy_from`: the surfaces' pitches
and the source's offset, the image blit, the target's pitch again, PUT), 565 to 565 or x888 to x888 (the 32-bit
surface format is Y32: every bit copied), clipped in software to the rectangle (the blit ignores the clip object). The
fence and the drain: the layer's `tnt2_sync`, then PFIFO's own test: the ring's DMA GET at its PUT, no group open in the
pusher (DMA_STATE's METHOD_COUNT 0), the cache empty (CACHE1's GET at its PUT), PGRAPH idle. No flip, retrace, display
start or cursor. The back end draws no 2D of its own (its clears are Rankine's CLEAR_BUFFERS), so the screen as the 2D
target after a present disturbs nothing; the swap answers `RG_SWAP_TARGET` as every device's.

### The ring

- **PUT at group ends.** The layer writes PUT in one function (`write_put`), from three places: `tnt2_kick` (called
  only between groups: after each 2D operation, at a draw's end, by the waits), `tnt2_accel_init` (after the binds) and
  `ring_wait_for`, which runs before a group's header is written: its ordinary wrap gives PUT = SKIPS after the jump,
  so the chip sees whole groups to the jump. Every group is written by one `ring_start` and its words; nothing else
  writes the ring (the back end goes through `tnt2_methods`, `tnt2_methods_ni` and the layer's draws).
- **The one exception: the wrap's corner** (nv_xaa.c's, kept as it is): when a whole lap was written with no kick and
  the chip waits at the ring's start, the layer gives PUT = SKIPS + 1 for a moment (the chip reads the lap's first
  header and waits inside that group), waits for GET to pass it, then gives PUT = SKIPS (the lap whole). The back end's
  long vertex runs can meet it. A take can't come between the two writes (GLOS takes a claimant only at its present);
  a kill there leaves the pusher inside a group with GET at PUT. So the idle test, the settle's and the window's, now
  includes DMA_STATE's METHOD_COUNT (envytools' rnndb): such a pusher is not idle, the drain's wait runs out and the
  settle resets PFIFO and PGRAPH, and the window never sets `quiet` there. Fixing the corner itself is a hot-code change
  (a GLQuake A/B), not made here.
- **Quiet** only with nothing written past PUT (`tnt2_idle` kicks what is written), the ring and the cache empty and
  PGRAPH idle: at the swap's end, after the fence.
- **The lock after END** (`after_end`): a take inside END is renewed before the next frame's first method, which the
  back end writes without a look of its own.

### The renew (`lost` moved)

GLOS's settle drained the ring or reset PFIFO and PGRAPH; a session's full-screen program may have run its own ring and
objects over the layer's (the same reserved top) or a mode set cleared the memory; GLOS copied none of the blocks. The
device's resync runs the layer's bring-up again (`tnt2_accel_init`: the ring, RAMHT, the objects), marks the next swap
to present nothing, and tells the back end at once through its sync hook (`rg_open.on_sync`, context.c's `dev_synced`,
which calls the back end's `synced`), before anything more goes into the ring. The nv30 back end's `synced` is now a
cold `synced_win` (the table's pointer is all that changed of the drawing paths; the old function kept out of line and
called from it): when `rg_nv_glwin_renewed()` says so, `tex_reset` over the window's heap (every texture's copy, the
programs' slots and ring, the queries' reports, the renderbuffers: GL's own copies stand, each made again at its next
use), `install` (the 3D class and its context again, the chip's state, the vertex programs, the streaming area and the
caches forgotten) and the multisample buffers again. Full screen pays one call more each sync. A level a framebuffer
object drew is lost with the blocks (W2's rule). A renew inside END (GLOS's safe point) presents the next frame; one
elsewhere drops the frame drawn across it. If the bring-up fails (the pusher stuck past the settle), nothing is
presented from then (BEGIN and END still: GLOS fills the window from the last front) and the syncs fail at once.

### Settle (`hal/src/rg/settle.c`, GLOS's kill and release)

`rg_engine_settle(0x10DE, device, BAR0, NULL)` and now `rg_engine_drain(0x10DE, ...)` too:

1. **Reads first:** idle is PFIFO's DMA GET at its PUT (CACHE1 240h/244h: the pusher's copies of the user area's, for
   the one channel the layer runs), no group open (DMA_STATE 228h's METHOD_COUNT), the cache empty (CACHE1 210h at
   270h) and PGRAPH idle (400700h, the NV40's bit 14 masked). IDLE at once, DRAINED within 100 ms (bounded by the clock
   and by 400,000 reads). The drain stops there: DEAD, nothing written.
2. **Else the layer's own reset:** PFIFO's caches, the channel's push and pull off, PMC_ENABLE's bits 8-15 off then on
   (20 us each), then PGRAPH idle within the wait: RESET, else DEAD. These are PFIFO's and PMC's own registers: an NV
   card's MMIO reaches its units directly (nothing is queued behind the command FIFO; the user area's PUT is never
   written here), as nouveau's PFIFO pause and engine reset write them under a stuck PGRAPH. The display's units are
   not in bits 8-15. Nothing to put back after it: the next claim's or full-screen open sets everything up.
3. **The mapping:** nothing at or past 401000h is read or written (the user area at 8 MB isn't the test any more), so
   GLOS's kernel needs only BAR0's first 4 MB + 4 KB beside its heap window (own.c already maps 6.5 MB of BAR0 on the
   NV34 for its own modes). `bus_master` is unused: the ring and every object are in video memory.

## 3. DOS-GL's part (branch `w3nv`)

| File | What |
|---|---|
| `hal/src/rg/nv_glwin.c` (new, cold, -Oz) | the window device (`rg_nv_win_device`), its hooks (`rg_tnt2_win`: renew, present copy, fence, `window_dev`), `rg_nv_glwin_renewed`; state one pointer at .data's end, the rest allocated |
| `hal/src/rg/nvidia.c` | the table's `.win` (a pointer value; its code unchanged) |
| `hal/src/nvidia/tnt2.c` | `tnt2_chip_name`, cold (`MGA_COLD_ONCE`): `chip_name`'s and every function's code unchanged |
| `hal/include/nvidia/tnt2.h` | PFIFO's CACHE1 registers (PUT, DMA_STATE, DMA_PUT, DMA_GET, GET) and METHOD_COUNT's mask |
| `hal/src/rg/settle.c`, `hal/include/rg/settle.h` | NV's idle test by PFIFO's own registers with the open group; `rg_engine_drain` for NV |
| `gl/src/backend/nv30/backend.c` | `synced_win` (cold), `synced` out of line, the table's `.synced` |
| `gl/src/dgl/context.c` | `backend_later`'s line for the window table |
| `hal/include/rg/device.h`, `rg/nvidia_dev.h` | the declarations |
| `hal/src/rg/glwin.c` | `RG_COLD_RESERVE` 7,748 (section 6) |
| `gl/Makefile`, `gl/src/backend/s3/backend.c`, `hal/src/s3/tri.c` | the ViRGE's apart code built for size (`VIRGE_OPT`), its `.text.unlikely` kept, fp.h's floor at -Os (section 6.2) |
| build lists | `gl/Makefile` (and the object's flags), `Makefile`'s `RG_SRCS`, `glide/glide.mk`'s hreplay, `tests/unit/unit.mk` |

Not in a window: the cursor, the gamma ramp, the display start, triple buffering, the vertical sync (`vsync` 0), the
2D hooks (nothing calls them on a window).

## 4. Tests (host)

`tests/unit/test_nv_glwin.c` (396 checks): the real glwin.c, nvidia.c, the layer's tnt2.c, rankine.c (with rkfprog.c
and ctxnv40.c), settle.c and vramres.c against a fake GLOS and a model of the card:

- **The model:** BAR0 as a register file whose channel 0 is read as the chip's DMA pusher reads it (envytools'
  dma-pusher.rst: headers, data words, jumps, the non-incrementing flag), eight dwords at each clock read, so the chip
  takes its time and a fence that doesn't wait is caught; its methods to the 2D surfaces, the image blit and the GDI
  rectangles drawing into the card's memory at 16 and 32 bits; the NV40's context loaded at the first method; the
  pusher's state kept across PUTs (a PUT inside a group is seen as the chip sees it, and counted); every write of the
  chip's checked against the lent blocks, the reserved top and, inside a present only, the screen.
- **The card's memory twice** (one memfd): the chip's whole, and GLOS's view for the program, which holds only what the
  fake GLOS maps (each block it lends, the reserved top, the first page read-only). A CPU access anywhere else ends the
  test with the offset named (taking out the first page's mapping does: the kick's read).
- **Cases:** the pre-flight (no NV chip in the list, an NV11, `DGL_GLWIN`, no GPUWIN: no DRAW_GPU; the 7600 GT taken
  with nothing written, the chip's fields and name, the window's modes, `rg_vram_reserved`'s range at `fb_usable`; each
  refusal: GLOS's card a Radeon, not owned, 4 MB of registers, 8 MB of memory, 2800-byte rows, an offset of 20h, a
  24-bit desktop, each giving the card back); the open on the 7600 GT at 16 and 32 bits, the 6200 at 16 and the FX 5200
  at 16 and 32 (rows of 608 pixels for 600, every buffer in a block in GLOS's window, the ring's DMA object at
  `fb_usable`, RAMHT written, the clears at every row's ends, the first present, quiet, no GLOS call inside the present,
  the display's registers as found but the G73's bit 20, no PCI, map or VBE call; then the 3D class started as the back
  end's install starts it, the NV40's context loaded); the engine busy past 100 ms and PFB's size not GLOS's: refused,
  everything given back; a swap at 16 and 32 bits on an 800x600 desktop (every screen pixel checked: the back buffer's
  inside the two rectangles, the desktop's outside; END naming the presented block, the buffers exchanged, no copy left
  queued at END); BEGIN refused and OBSCURED (no blit, END still); a take inside END (the settle IDLE, the pusher at a
  group's end and GET at PUT; renewed as END returns with no lock call, the back end told once, the context loaded
  again, RAMHT the layer's again; the next frame presented); a take between frames (that swap presents nothing, the
  next does); `sync`, `idle` and `read` taking the lock; a take leaving the pusher stuck (no blits, no hang, the syncs
  failing, the close line's `dead 1`); groups across four laps of the ring with every PUT at a group's end, a kill
  with groups past PUT (the settle drains whole groups), the wrap's corner met and the open group not idle; the settle
  and the drain with BAR0 past 401000h unmapped (idle, drained, the reset, dead).
- **Mutations** that each fail it: a blit one pixel off, no look after END, a renew telling no one, the idle test
  without the open group, the owned check dropped, no skip after a renew, a fence that doesn't wait.

`test_vramres`'s NV settle cases are rewritten for PFIFO's registers (and: the user area is never read; the cache not
empty is not idle; an open group is not idle; the drain for NV; nothing past 401000h touched). `test_glwin`,
`test_radeon_glwin`, `test_sis_glwin`, `test_pm2_glwin`, `test_winhooks`, `test_rgdev`, `test_softwhy` unchanged and
passing. Host tier: section 8.

## 5. GLOS's side (proposed; GLOS's code)

1. **GPUWIN and DRAW_GPU** on 10DE's arch-30 and arch-40 IDs of `TNT2_CHIP_LIST` (0320-0323, 0326, 0327, 032A, 032B;
   0140-0143, 0145, 0147, 014A, 014D-014F; 0390-0395; `TNT2_ARCH_OF` >= 30), on a 16-bit 565 or 32-bit x888 desktop
   whose offset and pitch are multiples of 64 bytes (else the software window: GLOS may ask 4F06 for the next multiple
   of 64 as agreed for the Radeon at 1400x1050). `engine` = OWNED; GLOS's desktop and pointer stay CPU-drawn, as now;
   nothing to detach or lend back.
2. **What DRAW_GPU maps** (into the claimant's space while it holds the lock, as the Radeon's):
   - `regs`: BAR0, the register BAR (16 MB on these chips), `regs_bytes` at least 801000h (the whole 16 MB is simplest:
     PRAMIN's window at 700000h, the FIFO's user area at 800000h); `regs2` none.
   - `base`: the frame buffer BAR's view (BAR1; 64-bit prefetchable on the NV40s, its low half used), holding the
     claimant's blocks, **the reserved top** (`rg_vram_reserved`'s `RG_VRES_LAYER` range, [`vram` - 640 KB, `vram`):
     the ring, the scratch; read-write, never lent, never copied: `g_extra` already maps such ranges) and **the card
     memory's first 4 KB, readable** (the kick's read of byte 0; read-only is enough).
   - `vram`: `rg_vram_measure` (PFB 10020Ch), the whole memory: the window compares it with PFB and refuses otherwise.
     BAR1 is as large on all three cards (128, 128, 256 MB).
   - **Write-combining** on the view's pages (UC- under GLOS's WC MTRR, or PAT WC), as full screen has them by the MTRR:
     the ring and the vertex streams are written by the CPU into video memory, and uncached they cost GLQuake 2.8 times
     (nv40.md C5: 68 against 191 fps on the 6200).
   - The screen's offset, pitch and format; the bus-master bit needs nothing (no DMA from system memory).
3. **The heap** as the Radeon's (`radeon_gpu.c`): [the screen's end + 64 KB, min(`vram`, the kernel window)), less every
   reserved range, top down; the reserved top lies past a 32 MB window on these cards anyway. DRAW_VRAM op 0 (op 2 the
   same). A W x H window asks three blocks of roundup(W, 32) x bpp/8 x H bytes (640x480x32: 1.2 MB each) and a heap of
   4 MB at least, as much as there is at most.
4. **Takes** only inside PRESENT_END (after the fence, preferred) or BEGIN, and at the claimant's end, kill or release,
   as the SiS 6326's (`radeon_gpu_end_only` extended to 10DE). Never at a DOS or GLOS call mid-frame or by the 1 s
   fallback: the back end's hot code has no lock look, so a take mid-frame with a session's program between would leave
   the claimant's next PUT on a channel the session set up again (garbage drawn, or a stuck pusher) until its next swap.
5. **The settle** at each take and at the release, kill or claim's end: `rg_engine_drain(0x10DE, device, regs)` (up to
   10, as `take_from_claimant`), then `rg_engine_settle(0x10DE, device, regs, NULL)`; its mapping of BAR0's first
   401000h bytes (own.c's 6.5 MB mapping on the NV34 serves; on the NV40s a new 4 MB + 4 KB one, beside the heap's
   window in the kernel's 40 MB of device space: the window shrinks in its 4 MB steps if they don't all fit). IDLE is
   expected at END. RESET needs nothing put back. DEAD: log it; the next claimant's attach refuses a busy engine (the
   software window). No copy of the blocks at a
   take; their contents are undefined after it (the window drops one frame and reloads its textures).
6. **The release:** the settle, the blocks freed; nothing else (no NV module to attach again).
7. **Machines** stay out (system-VM apps only), as on the Radeon.

## 6. Layout

libGL's cold region had w5's `RG_COLD_RESERVE` (2,644 bytes) as this step's budget. The window needed more (6.1); the
owner chose to pay for it by building the ViRGE's apart code for size (6.2), which put every program's `.data` and
`.bss` back where w5's are and left a reserve of 7,820 bytes for W4 and W6; the ViRGE's truthful answer for
MODULATE took 72 of them (6.4): **7,748 bytes** are left.

**Since 2026-12-24** the reserve is gone: libGL's cold region is a fixed size, padded by its own build to caps in
`gl/Makefile` (`gl/docs/layout.md`), with 64,876 bytes of headroom for cold code (the reserve's among them) and 8,192
for cold data. W4's and W6's window devices pay nothing in bytes; the size builds of this section may stay or go.

### 6.1 The window alone (df8af0e)

Measured (DJGPP, both libraries built clean with one fixed build ID, objdump; base w5 d3c300c):

| Object | Change (bytes) |
|---|---|
| `nv_glwin.o` (new, -Oz, data unpadded) | +3,264 code, +420 data (cold), +16 `.gnu.linkonce.d` |
| nv30 `backend.o`: `synced_win` | +96 (cold) |
| `context.o`: `backend_later`'s line | +32 (cold) |
| `tnt2.o`: `tnt2_chip_name` | +16 (cold) |
| **Needed** | **+3,828 cold, +16 data** |
| `glwin.o`: the reserve (and its 12 bytes of alignment) | -2,656 |
| **Over the budget** | **+1,172** |

Every object's hot code (`.text`, `.text.*`) is byte for byte as w5's with the relocated fields masked (364 sections,
all of libGL's objects: `tnt2.o`, `nvidia.o`, the nv30 back end and `context.o` among them). The device is as small as
the SiS 6326's (3.1 KB of code, 0.6 KB of data at -Oz): a window device of this shape costs about 3.3 KB, and the
reserve held 2.6 KB. With the reserve spent the cold region ended 1,172 bytes later than w5's, and every program's
`.data` and `.bss` moved 1,024 or 1,536 bytes (TEXCUBE, QDOSDGL, FWHEEL, ECHOES and 69 conformance programs 1,024;
Q2DGL, PRBOOMP and 19 conformance programs 1,536). The ways to pay, as offered: the ViRGE's apart code at -Os (-9,192);
one window core for the register-driven devices (the SiS 6326's, the Permedia 2's and this one share about 1.1 KB of
each device's table functions: about -1.5 to -2 KB, a rework of two bench-proven devices); `glwin.o` and
`radeon_glwin.o` at -Oz (-132).

### 6.2 Paid for: the ViRGE built for size (the owner's choice, 2026-12-22)

- **`gl/Makefile`:** the ViRGE's back end (`src/backend/s3/backend.c`) and its layer's triangle (`hal/src/s3/tri.c`),
  both DGL_APART (their `.text` renamed `.rodata.dgl_apart_*` after the compile, so they lie after every other code),
  built with `VIRGE_OPT`, `-Os` by default; `VIRGE_OPT=-O2` builds them as before (the A/B's other half). `VIRGE_OPT`
  is in `build/djflags`' checksum, so changing it rebuilds every object (W5's stale-object rule).
- **Two things -Os changed that had to be kept as they were:**
  - At -O2 GCC split `at_pass`'s rare branch into `.text.unlikely` (12 bytes, `at_pass.cold`), which the apart rule
    doesn't rename: it lay in the hot code's `.text.*` region. Built for size GCC splits nothing, and the region's 12
    bytes going moved every `.text.*` function after them by -12 (the fog coordinate's, `glPushAttrib`, ...). The size
    build keeps 12 bytes there (`keep_unlikely_`, never run, aligned as the split was): that region and every function
    in it are where they were. Its bytes are the one hot section whose content differs (zeros in place of the split's
    two instructions); its size and place are the same.
  - At -Os GCC calls libm's `floor` and `ceil` in tri.c, which libGL never links (`tools/nolibm.sh`), where -O2 had
    them inline (FLDCW, FRNDINT). The size build takes fp.h's exact `mga_floor` in their place, as Glide's Open Watcom
    build of the same file always has: the same value for every |v| below 2^31, which is all the triangle asks of
    them. The -O2 build's code is unchanged.
- **Measured** (against the window alone, df8af0e; all objects built clean, one fixed build ID):

| Object | -O2 | -Os | Bytes |
|---|---|---|---|
| ViRGE back end, apart code | 27,504 | 20,480 | -7,024 |
| ... its cold code | 544 | 532 | -12 |
| ... its `.text.unlikely` | 12 | 12 (kept) | 0 |
| tri.o, apart code | 7,328 | 5,360 | -1,968 |
| **Saved** | | | **-9,004** |
| `RG_COLD_RESERVE` | 0 | 7,820 | +7,824 (its alignment) |

- **Hot code:** every other object's `.text` and `.text.*` byte for byte as df8af0e's (and so as w5's), relocated
  fields masked: 364 sections the same, the 365th the kept `.text.unlikely` above.
- **The reserve: 7,820 bytes.** The cold data's 16-byte steps allow etext at -8 or +8 from w5's; +8 crosses a block in
  8 of the 94 programs (their text slack in w5 below 8), so the reserve is the -8 one. It is W4's and W6's budget: the
  next cold code takes its bytes from it (8 bytes more come free before the first program crosses).

### 6.3 The real programs

Relinked against both libraries (`/srv/bulk/w3nv-layout`: its `relink.sh`, w5's programs in `base/`, these in `os/`,
`cmp-os.txt`), each built clean with one fixed build ID: TEXCUBE and T01-T88 by gl's make, QDOSDGL and Q2DGL by
DOS-Ports' quake makefiles, FWHEEL and ECHOES by their own makes (copies of w5pm2-layout's trees), PRBOOMP by its CMake
link line in DOS-Ports' build tree:

| Program | etext | Text slack | Data | .data and .bss starts |
|---|---|---|---|---|
| TEXCUBE | -8 | 500 -> 508 | +16 | as w5's |
| QDOSDGL | -8 | 196 -> 204 | +16 | as w5's |
| Q2DGL | -8 | 68 -> 76 | +16 | as w5's |
| FWHEEL | -8 | 204 -> 212 | +16 | as w5's |
| ECHOES | -8 | 188 -> 196 | +16 | as w5's |
| PRBOOMP | -16 | 80 -> 96 | +16 | as w5's |
| T01-T88 (88) | -8 | +8 each (the smallest 4 -> 12) | +16 | as w5's |

- **Code:** no symbol below the cold region moved in any of the 94 (the lowest that moved, `fit_colour_555`, is
  context.c's cold code: +32, `backend_later`'s line), and every section's size is w5's.
- **Data:** the window's pointer at `.data`'s end, +16, inside every program's data slack (the smallest, QDOSDGL's,
  80 to 64).

### 6.4 The ViRGE's answer for MODULATE (t86, after section 10's run)

Section 10's run found t86's MODULATE frame drawn wrong where the ViRGE called it exact: GL's MODULATE alpha is the
texel's times the vertex's, and the engine takes one of the two, the texel's where the texture has alpha
(validate's `asrc`). The back end's `env_exact` now says what validate draws, as far as it can be told before drawing:
a texture is opaque by its format (RGB or luminance), or where prepare's copy is the one validate draws and no texel's
alpha in it is below 1 (a paletted texture's never); MODULATE and GL_BLEND with black are exact for an opaque texture
alone (GL_BLEND's alpha is MODULATE's), DECAL for an opaque one whatever else is on. REPLACE as before. Fifth Wheel's
and GLOS Bench's queries are for unit 1, behind GL_ARB_multitexture (the ViRGE has one unit); no other program in
dgk, FifthWheel, DOS-Ports or GLOSBench asks.

- **Cost:** `env_exact` (cold, built -Oz) 223 -> 295 bytes, +72; `RG_COLD_RESERVE` 7,820 -> 7,748 (its section moves in
  16-byte steps: -64, the other 8 bytes the ones that were free).
- **Measured** (`/srv/bulk/w3nv-layout`: `env1/`, `cmp-env1.txt`, against w5's `base/`): the 94 programs' etext are
  w5's now (b5d08dc's 8 bytes below, PRBOOMP's 16, are used), their `.data` and `.bss` w5's, the smallest text slack
  4 (w5's own: T08, T20, T35, T58, T59); every object's hot code b5d08dc's (364 sections; version.o's build ID string
  apart, its length the same). The next cold code takes all its bytes from the reserve.

## 7. The bench plan (on the owner's word, after GLOS's side)

**p4cuda (the 7600 GT; C:\BENCH only, no restart of any kind; now at 192.168.1.61 on a GLOS NIC test kernel):**

0. Needs: a GLOS kernel with section 5 (GLOS's session installs it; p4cuda isn't restarted by DOS-GL), DOS-GL `w3nv`'s
   kit (libGL, TEXCUBE, T01-T88, GLQuake, FW1, Echoes, PrBoom relinked) in `C:\BENCH\W3`, read back.
1. **Read-only first:** GLOS's present-card and heap lines (the reserved range at 0FF60000h kept out), `GLOS-GPU gpuwin`
   with `engine=owned`, DOS-GL's `DGL-GLWIN 640x480x16 engine=owned pitch=640 front=... screen=0/1600` line; PRAMDAC
   680608h read before the first claim and after it (bit 20); a read-back of a lent block.
2. **Picture:** `bench_glwin.py` conformance in a window at 800x600x16 and 800x600x32 against full screen's frames.
3. **TEXCUBE windowed:** a drag, a cover, a minimise (the overlap script).
4. **Speed:** GLQuake demo1 windowed against full screen (`DGL_FULLSCREEN=1`), 640x480, two runs each, alternating,
   `DGL_STATS=1` (present_ms, the DGL-GLWIN close lines); FW1, Echoes and PrBoom the same. At least 80% of full screen,
   or the reason (full screen's flips have no window counterpart; the window drains each frame; write-combining in the
   view).
5. **A session switch** mid-run and back: one frame dropped at most, `DGL-NV window: renews 1 dropped 0 timeouts 0
   dead 0` at the close (a take inside END drops none), the textures right after.
6. **A kill mid-frame,** last: GLOS's settle (drained, or the reset), the desktop drawn again, the next program's window
   right. A card left stuck is the owner's to power-cycle; DOS-GL restarts nothing.

**Bench G (the FX 5200; ROSS's PC: asked before every step; D:\TEST and D:\OUT, C: never written):** steps 1, 2 and 4
(GLQuake only), then 5, each on ROSS's OK; GLOS's write-combining for 10DE:0322 is in its auto list (nv30.md FX6).

## 8. Host tier

`MGA_NICE=10 tools/regress.sh host` (GLOS's checkout as `MGA_EXTRA_DIR`), 2026-12-22 03:08: **PASS**, 25 minutes, every
step (the builds of Glide, librg and DOS-GL, tests-host with `test_nv_glwin` 396/396 and `test_vramres` 418/418 in the
dev container, hal-kernel-check with settle.c, the four kmods, DOS-GL's host tests and conformance, the software
conformance at 8, 16 and 32 bits, the tile check). Logs: `out/regress/host-20261222-030821`. No Loop A was run.

## 9. Open

- **Layout:** paid for by the ViRGE at -Os (section 6.2); its speed A/B on bench C is prepared (section 10).
- **Silicon:** section 7, after GLOS's side (section 5). First on the bench: PRAMDAC 680608h around a claim; the
  view's write-combining; the queries' 16 MB rule with GLOS's real heap.
- **The layer's wrap corner** (section 2, "The ring"): benign with the open-group test, fixable in hot code with an A/B.
- **W6:** the TNT2 and the NV1x through this device (their 3D objects, `tnt2_3d_init`, at the renew; the NV1x's 640 KB
  top too, the TNT2's 128 KB).

## 10. The ViRGE's A/B (the conformance run on devserver; bench C's speed parts dropped)

The size build's cost on the ViRGE/DX and its correctness: `/srv/bulk/w3nv-virge-ab` (`PLAN.md`, `plan.sh`,
`build.sh`, `compare.py`). Two kits of b5d08dc, otherwise identical: `o2/` (`make VIRGE_OPT=-O2`: the ViRGE's two
objects byte for byte df8af0e's) and `os/` (the default); every other member of libGL.a the same in both. Each kit
TEXCUBE, T01-T88, GLQuake's 486 build (VR3's: MAX_LIGHTMAPS 64, MAX_MOD_KNOWN 512, against the kit's libGL), libGL.a,
BUILD.txt and SHA256SUMS; the Mesa references made in the dev container. On bench C (C:\TEST and C:\OUT only, no
APITEST, no restart):

1. TEXCUBE `--bench --frames 300`, o2, os, o2, os;
2. the conformance, os then o2, against the same references; `compare.py`: the verdicts (VR3's 53 of 53 run tests)
   and every frame of os the same as o2's;
3. GLQuake demo1 timedemo, o2, os, o2, os, with VR3's arguments (gl_picmip 2; the game's default mode), last: in VR3
   this 486 build faulted at start-up under GLOS at 32 MB.

The owner's direction for the ViRGE is correctness, not speed: the size build stays if it draws the same; its speed is
recorded.

Run (12-22): bench C off on the owner's word, so the speed parts (1 and 3, `speed.sh`) were dropped and the
conformance (2) ran in Loop A on devserver instead: `tools/conform/run.py --card virge --machine bf6`, each kit's own
tree (b5d08dc at -Os, and at `VIRGE_OPT=-O2`), two emulators, nice 10; os 13:30-13:45 (15 min 12 s), o2 13:47-14:02
(15 min 25 s). The same in both: all 88 verdicts line for line; 55 tests ran, 54 PASS and t86 FAIL; 33 skipped (the
card's skips). `compare.py`: 84 tests with a result directory the same (verdict and every frame, 75 frames, t86's
failing frame too), 0 differ, 0 in one build only. The size build draws what the -O2 build draws: it stays.

t86 (GL_DGL_texture_env_exact, 12-16, newer than VR3's 53) fails in both builds, so not because of -Os: frame
`t86_mod` 27.4% of its pixels off, worst 124. The back end's `env_exact` calls MODULATE exact, but where the vertices'
alpha is under 1 it draws MODULATE's alpha as the texel's alone (its DGL-WARN in the run). That is the ViRGE's own
answer to fix (an inexact MODULATE where it can be told, or the frame's skip), not W3's. Results:
`/srv/bulk/w3nv-virge-ab/devserver` (both result trees, the logs, `compare.txt`); devserver's copy removed.

Fixed (6.4): the ViRGE's `env_exact` calls MODULATE (and GL_BLEND) of a texture with alpha inexact. Rerun in Loop A
on devserver (bf6, `--card virge`, 12-22 14:17, 46 s): t86 PASS, `t86_mod` left out (its answer 0, CT-SKIP-FRAME), its
other answers and frames as before (`b0`, `ra`, `rrgb` the same pixel for pixel); t07, t09 and t13 PASS, their frames
the same as the morning's. test_virgebe checks the answers against validate's own decisions (`mod_alpha`, `decal2`)
for RGB, luminance, RGBA and luminance-alpha textures, opaque or not, before and after their copy is made: 2,122
checks; the old answer fails 10 of them. The host tier, on devserver in a tree of its own (the fix before that test
case, built clean, 21 min): every step PASS but no-3dfx, which needs a git checkout (PASS here). Results:
`/srv/bulk/w3nv-virge-ab/t86fix`.

## 11. The bench (p4cuda, 2026-12-31): steps 1-5 PASS

p4cuda's 7600 GT on GLOS main b2955bb6 (its section 5: c150bf17 + f33e67fe), at 192.168.1.42; the run's files in
`/srv/bulk/w3-bench` (RESULTS.md, GLOS's lines verbatim in glos-lines.txt).

| Step | Result |
|---|---|
| 1 | GLOS's claim and heap: `GLOS-GPU gpuwin app=1`, `GLOS-RGPU up 0391 heap=f0000-2000000`, the reserved top (0FF60000h) outside it; `DGL-GLWIN 640x480x16 engine=owned pitch=640 front=1f6a000 back=1ed4000 z=1e3e000`; every release `settle=0`. Not done: PRAMDAC 680608h and a lent block's read-back (no read-only tool in the kit) |
| 2 | Conformance in a window against full screen: 800x600x16 127/127 frames, 800x600x32 132/132, none differs; 88 claims, all owned, all released settle=0, each way |
| 3 | The overlap script: errors 0, renews 0; the corruption the owner saw (below) found and fixed |
| 4 | Window / full screen at 640x480: GLQuake demo1 100.2% (429.3 / 428.4), PrBoom PBD1 96.9%, FW1 100.8%; a present about 0.1 ms (the fence about 75 µs) |
| 5 | A session switch (T02 full screen on the card): `GLOS-RGPU take app=194 at=begin waited=0ms`, `DGL-NV window: renews 1 dropped 0 timeouts 0 dead 0`, the window back with its textures right |
| 6 | The kill: not run (no one at p4cuda's console to power-cycle it if the card stuck) |

**The corruption (step 3).** The owner, watching: while a window moved over or beside TEXCUBE's, TEXCUBE's picture froze
and the windows repainted slowly with corrupt copies of TEXCUBE's frames in them. Glos shots caught it in screen
memory. Two causes:
- **DOS-GL's (fixed, c44427d):** GLOS fills a window from the front block DRAW_PRESENT_END names (every expose and
  move, with the CPU, while its desk holds the window manager and refuses BEGIN), but every window device exchanged
  front and back after every swap, presented or not, so at 3,350 fps TEXCUBE drew into the block GLOS was reading.
  Now a frame not presented for the turn (GLOS_E_REFUSED, OBSCURED, the lock moved, a copy refused) keeps the front
  as it was: END names the last frame presented and the device draws into the same back block. Errors that leave
  GLOS's fill as the window's picture (GLOS_E_ROOM, GLOS_E_NO_GPU) name and exchange as before. The rerun with the
  fixed TEXCUBE: GLOS's repaint shows whole frames only, the same frame across passes 5 s apart.
- **GLOS's own (GLOS's to fix):** the desk repaints bottom-up straight onto the screen (the desktop's colour first, then
  the GL window's content from its front, then the windows above), about 2.5 s a pass, slowed further by a presenter at
  thousands of frames a second on one CPU (GLOS: the window manager's fill at show time, the Desktop session's branch
  wm-showfill; the starvation, GLOS's scheduler; DOS-GL neither caps nor yields, GLOS's word).

Noted for GLOS: presents of 32 ms (and 190 ms during the shot bursts), Radeon field names in the NV release and take
lines, no `engine=` in the gpuwin line, every window's first BEGIN refused why=desk, the heap 0x5A00 past the
screen's end (section 5.3 said 64 KB; no overlap either way).
