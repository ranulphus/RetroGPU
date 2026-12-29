# The G400's WARP setup engine

The G400 can set up triangles itself. Its two WARP processors run Matrox's microcode on floating-point
screen-space vertices and write the trapezoid engine's registers, which MGA-Glide and DOS-GL otherwise compute on
the CPU (about 5,200 cycles a triangle of DOS-GL's 9,000 on a Pentium II 400; `docs/setup-perf.md`). The speed plan
(W0-W6) uses it.

## The microcode

linux-firmware's `matrox/g400_warp.fw` holds it: 16 pipes, MIT-licensed, Copyright 1999 Matrox Graphics Inc. The
file is Linux's binary ihex: records of a big-endian address and length, then the data, each padded to 4 bytes. There
is one record per pipe, numbered by Linux's `mga_drm.h`: bit 0 fog, bit 1 alpha, bit 2 specular, bit 3 two textures
(TGZ = 0 ... T2GZSAF = 15). Each pipe is 824-1,256 bytes. The instruction set is not public: the G400 specification
refers to a chapter 6 its public edition does not have.

## Driving it by PIO (no bus mastering)

From the G400 specification, chapter 3 and 4.1.9, and Linux's mga DRM driver (MIT) for the values:

1. **Load the pipe.** Write WIADDR2 to suspend, then take a soft reset (RST; see "The third load" below). Write
   WMISC = 0, so microcode caching is off and the WARPs run from their own 2 KB instruction memories. Then write WIMEMADDR = 0 and the pipe through WIMEMDATA (WARP0) and
   WIMEMDATA1 (WARP1), two dwords a 64-bit word, low dword first.
   - WARP0's words read back at 2000h/2004h.
   - WARP1's read through WIMEMADDR1; WIMEMDATA1 reads 0.
2. **Set up the pipe:**
   - WGETMSB 0E00h, WVRTXSZ 1807h (8 dwords a vertex);
   - WACCEPTSEQ 0, 0, 0, 18000000h; WFLAG = WFLAG1 = 0;
   - WR56 = 12800.0f, WR49 = WR57 = WR53 = WR61 = 0;
   - WR54, WR62, WR52 and WR60 = 40h, OR'd with TEXWIDTH or TEXHEIGHT for a texture.
   - Then WIADDR2 = 0 | start.
   - STATUS shows wbusy and wbusy1 (bits 18, 19) from then on, waiting included.
3. **Context:** DWGCTL (TRAP or TEXTURE_TRAP, with atype and zmode), PLNWT, ALPHACTRL, FOGCOL, FCOL, TDUALSTAGE0/1,
   plus the texture registers as for a CPU-set-up draw.
4. **Vertices:** OPMODE.dmamod = 11 (vertex write); then each vertex's dwords into the DMA window (MGABASE1 +
   0-1BFFh), three vertices a triangle. Writing OPMODE's byte 0 ends a vertex sequence.
   - The vertex is Mesa's mga driver's: x and y in pixels with Mesa's subpixel offset (-0.5, -0.375); z from 0 to 1
     (Mesa's `depth_scale`); 1/w; the colour as BGRA bytes; the specular colour as BGR with the fog factor in the
     top byte; then u, v (and u1, v1 for T2 pipes) not divided by w.

A WARP that is not running doesn't take vertices: the bus FIFO fills and the next write stalls the PCI bus, which
hangs the PC. `WARPTRI` checks wbusy after starting and waits for FIFO room with a time limit.

## The DMA command stream

`warp.c` uses bus-master DMA by default (`warp_use_dma`), as Linux's mga DRM does.

- **The list.** A primary display list in general-purpose mode carries the register writes a list can reach: 1C00h-1DFFh
  and 2C00h-2DFFh, which covers drawing, texture and WARP. Each packet is a header of four register indexes (the
  register's offset from 1C00h or 2C00h over 4, the second range with bit 7) followed by the four values, padded
  with DMAPAD.
- **The vertices.** They go beside the list. Each run of them is handed to the secondary channel in vertex mode by a
  packet `DMAPAD, DMAPAD, SECADDRESS = start | 3, SECEND = end`, where the run ends: at the next register write or
  at a kick.
- **Routing.** While the stream is open (`mga_cmd_open`), `MGA_WR32` queues those writes (`mga_cmd_route`). Any other
  write first sends the list and waits until it has been fetched, then goes direct: OPMODE, the microcode memories,
  RST, ILOAD data through the DMA window, the CRTC. `MGA_WR32_DIRECT` always writes at once (the kick registers, the
  failure path). FIFO pacing is off while the list holds anything.
- **Memory.** The list and the vertices are two rings in one physically contiguous block (the chip fetches them by
  PRIMADDRESS and PRIMEND, with no scatter/gather): 256 KB, an eighth of it for the list (`warp_ring_bytes`,
  `warp_list_div`). Glide asks for 128 KB, half of it list, as it writes many registers a triangle (its `dma_ring` and
  `dma_list` options). The block is conventional memory where DOS has room for it, and an XMS block where it hasn't
  (below, "The rings in extended memory").
- **Kicks.** A kick hands the chip what is new by writing PRIMEND further on; the specification allows that while the
  channel is still fetching, provided the last packet before each end is DMAPADs (G400 specification 4-16), which it
  is. PRIMADDRESS is written only with the chip idle: at the first kick, and after a wait for everything. A kick
  comes every 6 KB of vertices (`warp_kick_bytes`), and before a wait.
- **Waiting.** As Linux's DRM ages its buffers, a kick's vertices are free once PRIMADDRESS is past the kick's end in
  the list (the primary channel goes on only when a run's secondary transfer is done), and every kick's once the
  channels have ended there (STATUS.endprdmasts with PRIMADDRESS at PRIMEND; endprdmasts alone can still read set
  just after a kick that moved PRIMEND on). The CPU reads them only when a ring is full, and waits with a time limit.
  The list starts again from its beginning only when the chip has fetched all of it; `engine_sync` and `engine_idle`
  send everything and wait for it, which also starts both rings again. A soft reset (`engine_reset`) closes the
  stream (`mga_reset_hook`).
- **Failure.** On a timeout the stream is closed, the WARP suspended (WIADDRNB2, bypassing the FIFO) and the engine
  reset. `warp_abort` does the same without waiting, for fault handlers.
- **Mixed setup.** A WARP triangle marks the CPU setup's shadow registers stale (`setup_stale`). When the CPU setup
  writes TEXWIDTH and TEXHEIGHT its own way (`setup_wrote_texsize`), the WARP's are written again before its next
  vertices. `setup_dwgctl` writes DWGCTL under the setup's shadow for WARP draws.
- **Waits are timed, not counted.** In 86Box the CPU can read STATUS far faster than the engine works through a heavy
  batch; a limit of 2 million reads (about a second on the bench) failed there once. The limit is 1 s; a stalled
  stream ends a wait sooner ("The stream stops after pipe switches", below: the faster recovery).

On bench-g400 the stream cut DOSBench's DMA transfers from 257,655 to 80,121 for 20 million triangles, and its
OpenGL score from 1,176 to 1,446. The rings, against two batches of 24 KB of vertices that took turns, made DOS-GL's
scenes 18% to 36% faster (Arena 19.7 to 23.5 fps, Race 32.5 to 44.3): the CPU had waited whenever a batch was
full and the other not yet fetched, though the bus was busy only about 60% of the time on average.

## Strips and fans (the ACCEPT sequencer)

The WARPs take strips and fans by their ACCEPT sequencer (WACCEPTSEQ, G400 specification 3-260): after the first
triangle's three vertices, each vertex goes to the WR bank `seqdst[seqptr]` names, `seqptr` cycling through
`seqlen + 1` of them, and the three banks make the next triangle. Mesa's mga driver defined the values for pipes
without a second map, `MGA_WA_TRIFAN_T0` (01000408h: banks 8 and 16 in turn, the first vertex staying) and
`MGA_WA_TRISTRIP_T0` (02010200h: banks 0, 8 and 16 in turn, the oldest going), but never used them. On bench-g400
(WARPTRI `seq`, 2026-10-27) both draw pixel for pixel the same triangles as a list, and lists work again after
WACCEPTSEQ is written back to 18000000h. The WARPs cull nothing here (WFLAG 0), so the alternating winding of
the sequencer's triangles doesn't matter.

The T2 pipes' vertices are 10 dwords, in banks 16 registers apart: fan 01000810h (banks 16 and 32), strip
02020400h (0, 16, 32), lists 1E000000h. Both draw the same triangles as a list on bench-g400 (WARPTRI `seq` at
`pipe=8` and `pipe=9`). Mesa's `MGA_WA_TRISTRIP_T0T1`, 02010400h, puts the second bank at 8 and is wrong.

`warp_reserve_seq` and `warp_commit_seq` send one strip or fan as a run of vertices between the two WACCEPTSEQ
writes: each vertex once, not three times a triangle, for every pipe. 86Box patch 0123 models the sequencer
(banks of 16 for vertices of more than 8 dwords).

## Waiting for the WARPs

STATUS can read idle while the WARPs still have triangles to set up: on bench-g400 a batch of 256 WARP triangles read
idle 12.6 us after its kick. While WARP triangles are pending (`mga_warp_pending`), `engine_sync` and `engine_idle`
write a tag to DWGSYNC, which takes it only once the drawing engine has finished what was sent before it, and wait
for that too.

On bench-g400 such a DWGSYNC write is now and then never taken: DWGSYNC keeps the tag before for good, with
everything fetched (PRIMADDRESS at PRIMEND), the bus FIFO empty, the drawing engine idle and both WARPs at their
idle address (20h). Written after every kick (an earlier version of the rings used them to free room), it happened
about once in 3,000 kicks, each an `engine_sync` timeout and a reset: 13 in 617 frames of Glide, one in DOS-GL's
four scenes, which cost Space 4 fps. The kicks don't write DWGSYNC now, and a fence still not taken when everything
else has been idle for 20 ms and 4,096 looks is let go (`engine_fence_stuck`) rather than timing out into a reset.
The DRM writes DWGSYNC only around clears and swaps, never between vertex buffers. `engine_timeout_diag` keeps the
first timeout's registers (Glide's MGL-TIMEOUT line).

GLOS takes the engine back from a windowed program in any DOS or GLOS call, or while the program is quiet. A
kick hands the chip only what is in the list up to PRIMEND, so work still in the list runs later, after GLOS's
own drawing, with GLOS's target (DOS-GL's t27 in a window copied an empty frame). A program on GLOS's GPU lock
therefore keeps nothing in the list at a safe point: DOS-GL sets triangles up by the CPU in windows, without the
WARP (the WARP fed by the CPU was slower and, on bench-g400, stalled a real program: below), and GLOS's
hand-over still waits for any WARPs (`engine_take`, below).

## Glide (W5)

MGA-Glide sets every triangle up through the WARP (`glide/src/glide/draw.c`, `warp_tri`), a band of levels as the whole
triangle under the clip narrowed to its rows. A surface's passes must never mix the WARP's setup and the CPU's: their
depths and edges differ slightly, so on bench-g400 the Arena's lightmap pass flickered and triangle edges showed
through where they mixed. Bands with their own fog fit stay on the CPU (their vertices' factors leave 0..255, which a
WARP vertex's fog byte can't carry), as do two maps, lines and points. `warp=0` (MGAGLIDE) keeps everything on the
CPU, with the Voodoo's exact edge rule; the WARP's edges differ slightly, which conformance t04 sees (its `warp` block
masks edges on the G400 family). The texture registers and ALPHACTRL are written only when they change (each write
also ends a vertex run in the DMA stream).

### The fast path

Most of what `mg_draw_tri` works out for a triangle depends only on the state: the combine and alpha plans,
alpha_setup's ALPHACTRL, validation, DWGCTL, the level bound and its texture registers. The fast path (`fp_prepare`,
`fp_tri`) works these out once a state generation (`mg_state_gen`, which every Glide call but the drawing ones moves)
and then sends a triangle the WARP sets up whole at one level for the cost of its vertices:
- **Vertices** come from a cache by address. A slot keeps the GrVertex it was made from (compared word by word, so a
  vertex changed in place misses) and its setup vertex: `vtx()` and alpha_setup's rules, then `wvtx_base`. Soft
  combines whose per-vertex value is the clamped iterated colour or alpha (a modulate by the iterated colour, as
  DOSBench's) use the iterated rule: the same values without the combine evaluator.
- **Levels** are bound once a generation each (`fp.lv[]`). Between two levels of one texture only TEXORG and TEXCTL
  are written (`tex_emit_change`).
- **The map coordinates** are scaled and moved by whole periods as `draw_band` does, then converted by `wvtx_uv`'s
  rule (which `warp_tri` uses too) and written with the cached part straight into the DMA stream. The whole periods
  are `tex_adjust_coords`' floor of the smallest s / q, which is the smallest of the vertices' floors (rounding and
  floor keep the order): each cached vertex keeps its coordinates scaled to its last level, their floors and its 1/q
  (`wvtx_rq`, rounded to a float in both paths), so a triangle takes three minimums. Infinities, NaNs, q <= 0 and the
  half-texel shift of chips that filter from corners go through `tex_adjust_coords` itself.

- **Bands of levels:** a triangle whose bands take different levels is drawn as `draw_band` draws it, the whole
  triangle at each run of one level under the clip narrowed to its rows (`MGL-STAT fastbands=`). The bias and scale
  terms of the level (`lod_offset`) are worked out once a generation.

Bands of fog fits, subdivided combines, specular, keyed textures, the hardware mip window and chips without the WARP
go the general way. The frames are the same with and without it (`fast=0`): GTA, Screamer Rally and DOSBench's Glide
scenes in 86Box. On bench-g400 (DOSBench Glide, fps, general path / fast path): Arena 5.6 / 9.7, Race 11.4 / 20.3,
Space 7.4 / 13.9, City 6.4 / 9.9.

Watcom does 64-bit arithmetic by calls: the W code for table fog (`mg_wcode_from_oow`), the level's
`log2x2_floor` and the cull's area work in 32 bits where the values allow, with the same results (checked against the
64-bit forms on the host).

## AGP

The BIOS leaves bench-g400's 440BX with AGP off (its AGPCMD, A8h, reads 0) and the G400's AGP_CMD (F8h) at 1x with
sideband addressing. With both set to 2x and sideband addressing, PRIMEND's and SECEND's bit 1 make the channels
fetch by AGP cycles (WARPTRI `agp=N`, 2026-10-27):
- **Bandwidth:** lists of DMAPAD packets go at 150 MB/s, against 46 by PCI (145 at 1x). By PCI the WARP takes at
  most about 430,000 triangles a second (96 bytes each).
- **Coherency:** AGP reads don't snoop the CPU's caches. With the caches flushed before each kick (2 MB read) the
  WARP draws exactly as by PCI (`agpdraw`); without, nothing (`noflush`).

WARPTRI turned AGP on itself then. Now the HAL does (below): `agp=N` asks it for N x at most, and the `agp` check
fails if the fetches stay on PCI (as without GLOS). `cached` still forces AGP from the cached rings as above, the
unsafe form that 86Box's silicon checks report as `agp-cached` (`make loopa-selftest-ext CHECKS=hazards`).

So the rings must be write-combining, which takes ring 0 (the MTRRs). Under GLOS the HAL asks for it:
- `dma_setup` allocates the rings 64 KB larger and aligns them to 64 KB, and asks GLOS to make them write-combining
  (`sys_cache_wc`: API 2.0's DRAW CACHE, for any program (1.4 had it as `GLOS_FN_CACHE`), which sets the fixed MTRRs below A0000h; GLOS gives them back when the program
  ends). Without GLOS, or when GLOS can't, the block is freed and the plain rings are allocated, fetched by PCI.
- With write-combining rings, AGP is turned on: the host bridge's AGP capability first, then the card's AGP_CMD,
  at the fastest rate both have, with sideband addressing if both have it. `warp_stop` puts both commands back as
  they were; the next start turns AGP on again.
- A locked instruction drains the CPU's write-combining buffers before each kick. The list's packet headers are
  written once, whole (a read of write-combining memory is uncached).
- `warp_use_agp` (DOS-GL: `DGL_AGP=0`; Glide: `agp=0`) keeps the plain rings.
- Glide games under DOS/4GW don't get them yet: DOS/4GW answers DPMI 0A00h itself, so the OVL never finds GLOS's
  entry (`warp_wc_status` -2, `sys_cache_wc_err` -1). Glide is limited by the CPU, not the bus.

On bench-g400 under GLOS, DOS-GL's scenes (frames per second):

| Rings | Arena | Race | Space | City |
|---|---|---|---|---|
| cached, PCI | 25.73 | 45.43 | 39.26 | 20.98 |
| write-combining, PCI | 26.37 | 46.11 | 40.56 | 21.25 |
| write-combining, AGP | 26.78 | 47.16 | 40.76 | 21.54 |

With the rings the bus is no longer what limits these scenes, so AGP adds about 4%. Write-combining memory wants
each line written once, in order: DOS-GL's fast path wrote a vertex and then went back for its texture coordinates'
wrap and flat shading's colour, and was 5% to 11% slower by AGP than by PCI until it wrote each word once.

## The rings in extended memory

A game that needs nearly all of its conventional memory leaves none for the rings: DOS-Ports' Car & Driver uses about
551 KB of the 563 KB GLOS leaves, and Glide opens inside its run, so it had no rings (`MGL-WINCLOSE ... kicks=0
ring=0/0K`) and fed the WARP through the DMA window, about 24 register writes a triangle: 7.9 ms of the 17.6 ms its
Glide took a frame. Since 2026-12-25 (branch xmsring) the rings may live in an XMS block (`sys_xms_alloc`,
hal/include/mga/sys.h, a hook of each port):

- **XMS:** the driver's entry from INT 2Fh AX=4310h, called by DPMI 0301h; the block allocated (09h, whole KB), locked
  (0Ch: DX:BX its physical address) and mapped (DPMI 0800h) for the CPU's writes. DOS/4GW as its own host (plain DOS,
  no DPMI host under it) refuses 0301h and 0302h (carry, AX as it was: Loop A, 2026-12-25), so the Open Watcom port
  then calls the driver from a 10-byte thunk in DOS memory (`CALL FAR` to the entry, `IRET`) that DPMI 0300h runs as a
  real-mode interrupt's handler, through a vector nobody uses (0000:0000 in the IVT, FFh down to F0h) pointed at it for
  the call alone. Given back (DPMI 0801h, XMS 0Dh, 0Ah)
  by `warp_release` at Glide's window close (after `warp_stop`) and on its fault and exit hooks, and by the ports
  themselves at the program's exit and on a fault (DJGPP: `atexit` and handlers for SIGSEGV, SIGILL, SIGFPE, SIGINT and
  SIGABRT put before DOS-GL's crash hooks, since DJGPP's own fault exit is `_exit`; Open Watcom: the exit and fault
  hooks), each time after the stop (`warp_abort`, then a soft reset if the primary channel may still be fetching, the
  pages write-back again if GLOS made them write-combining). DOS-GL keeps its block for the program's life, as its
  conventional memory's rings.
- **Plain DOS:** DOS/4GW (without a DPMI host under it) and CWSDPMI each take the largest free XMS block when they
  start, which is nearly all of it, so a game there finds none left (`xms=200a0`: 09h's A0h) and keeps the rings as
  before. DOS/4GW takes less with `DOS16M=:8M` (8 MB: too little for GLPLAY's 20 MB trace), and either leaves a block
  it doesn't want: Loop A's tests make one with `DOSHOG.COM 640 X=1024` (a free 1 MB block below a small one held).
  Under GLOS the host is GLOS, whose XMS a program shares.
- **Contiguous:** HIMEMX's blocks are; GLOS's XMS blocks are runs of frames, 0Ch gives the true physical address, and a
  machine's blocks go back at the machine's end. Not DPMI 0501h with VDS 8103h: 0501h's memory is scattered page by
  page, and VDS gives a copy buffer of at most 64 KB or refuses.
- **The order** (`dma_setup`, at the first `warp_select`, or the first after `warp_release`), so that a program whose
  conventional memory holds the rings keeps the rings, the blocks and the times it had:
  1. write-combining rings in conventional memory (GLOS's DRAW CACHE; AGP: above);
  2. write-combining rings in an XMS block, 64 KB more to align them to 64 KB, `sys_cache_wc` on the mapped range,
     AGP as in 1: only when DOS had no room for 1 (when GLOS refused 1 it would refuse 2 too); or write-through rings
     there, where GLOS 2.45 gives that instead (below, "Write-through");
  3. cached rings in conventional memory, halved down to 32 KB until DOS has them, VDS-locked;
  4. cached rings in an XMS block, halved likewise (only while XMS says it has no room: no driver, or the lock or the
     mapping refused, ends it);
  5. none: the WARP fed through the DMA window by the CPU.
- **The switch:** `warp_dma_mem` (`WARP_MEM_AUTO`, the default, the order above; `WARP_MEM_DOS` leaves out 2 and 4, the
  rings as before; `WARP_MEM_XMS` leaves out 1 and 3, for tests). Glide: `dma_mem=auto|dos|xms` (glide/docs/config.md);
  DOS-GL: `DGL_DMA_MEM=auto|dos|xms`, read by the DJGPP port (`sys_dma_mem_env`) while `warp_dma_mem` is auto.
- **What the log says:** `warp_ring_mem` (0 none, 1 conventional memory, 2 XMS) and `warp_ring_mode` 4 more in an XMS
  block: 5 cached, 6 write-combining by PCI, 7 by AGP; 8 more again for write-through in place of write-combining (XMS
  alone: 14 by PCI, 15 by AGP), with `warp_wc_status` 2 (DOS-GL's `wc=2`, Glide's `wc=2/0`). Glide's `MGL-WINCLOSE`
  has `ring=7/128K mem=xms xms=0`
  (`xms=` the last refusal, `sys_xms_err`: the step (1 no driver, 2 allocate, 3 lock, 4 map, 5 one held already) in
  the high word, XMS's BL or DPMI's AX in the low: `48021` is a GLOS machine's 0800h before GLOS's fix); DOS-GL's
  `DGL-WARP` its `ring=5/256K`, its line unchanged (rg/mga.c's close is hot code: gl/docs/layout.md).
- **Under GLOS:** in the system VM (sessions, DOS/4GW and CWSDPMI programs started over SSH) 0800h maps an XMS block.
  In a machine 0800h refuses everything but the card's BARs (8021h) until GLOS's next round: the XMS steps fail there
  and the rings are as before (`xms=48021` in the log). GLOS's DRAW CACHE makes only DOS memory and a card's own pages
  write-combining (kernel/app/api.c's cache_card refuses other memory above 10FFFFh: `GLOS_E_ARGUMENT`, Glide's
  `wc=-2/3`), so an XMS block's rings are cached ones fetched by PCI (`ring=5`) until GLOS takes a program's XMS
  pages too; then they are write-combining and fetched by AGP (`ring=7`) with no change here. (GLOS 2.44, 12-25, took
  them, by the PAT alone: a CPU without it, bench A's Pentium II, is refused with `GLOS_E_FUNCTION`, `wc=-2/1`.)
- **Write-through** (2026-12-29, branch xmswt; GLOS 2.45's `GLOS_CACHE_WT`, 4, the owner's choice): where the XMS
  block's write-combining is refused with `GLOS_E_FUNCTION` (no PAT) and GLOS's minor (`sys_glos_minor`: CORE VERSION,
  both ports) is 45 or more, `dma_setup` asks for write-through on the same aligned range (PWT alone in the program's
  page entries). Each write then reaches memory, so the G400's unsnooped AGP fetch reads the ring as written; the
  rings count as write-combining ones (`ring_wc`: AGP on, the kick's locked drain, AGP again after a `warp_stop`),
  `warp_wc_status` 2 adds the 8, and the close puts the pages back to write-back (type 6) as it does write-combining
  ones.
  Any other answer (an older GLOS's `GLOS_E_ARGUMENT` to type 4, GLOS 2.44, any refusal of write-through) gives the
  block back and the cached rings follow by PCI as before (`ring=5`, Glide's `wc=-2/` and GLOS's error). Not asked for
  conventional memory: GLOS's DRAW CACHE there is the fixed MTRRs', write-combining on any CPU with MTRRs (bench A's
  `ring=3`), and it refuses type 4 there. Writes to write-through memory go out one by one, not gathered as
  write-combining's are: what it costs or gains against the cached rings by PCI (bench A's G400, Car & Driver, Duke)
  is for the A/B on bench A once a 2.45 kernel is there. Host test: `test_xmsring`'s `test_xms_wt`.
- **Layout:** the setup is cold code (`MGA_COLD`, its state `MGA_COLD_BSS`; the ports' XMS code `MGA_COLD_ONCE`, its
  real-mode call DPMI 0301h by inline assembly, as libc's `__dpmi_simulate_real_mode_procedure_retf` would have moved
  the C library's code). `warp_select` had the setup inline; it calls the cold `dma_setup` now and keeps its size with
  `WARP_SETUP_PAD` (875 bytes jumped over once a program, DJGPP's build alone), so every other function and every
  program's hot code, .data and .bss stay where main's are: against 2fc2d97 (the same build ID), 168 of libGL's 169
  objects' .text, .data and .bss byte for byte and warp.o's .text the same size, 98 of the 99 programs with etext,
  edata and end where they were and only libGL's cold runs moved (cold code +1,712 and +2,732, cold BSS +20 and +84:
  `tools/layout/moved.py`; HELLO, which links libGL without `dglInit`, has no pad and moved), `make -C gl
  check-layout` PASS, the cold region's headroom 61,564 (`.ro*`, 2,736 less) and 4,012 (`.bss.*`, 84 less).
  `warp_select`'s own code differs: GCC allocated its registers anew without the inline setup (a smaller frame).
- **Tests:** `tests/unit/test_xmsring.c` (the order, the switches, the give-back and the stop on models of DOS memory,
  GLOS's DRAW CACHE, VDS and an XMS driver); `DOSHOG.COM KB [X=HOLE] [PROGRAM ARGS]` (tools/dos/doshog.c) runs a
  program with KB of conventional memory left, and with X= leaves a free XMS block of HOLE KB that a host taking the
  largest block leaves alone; `CONFORM.EXE TEST --dosleft=KB` holds all of its conventional memory but KB before Glide
  opens, as a game does (DOSHOG can't: DOS/4GW didn't start with 71 KB left, and with 74 KB Glide still had 32 KB
  rings); `WARPTRI
  mem=auto|dos|xms` with its `HX-STAT warptri rings` line.

Loop A, 2026-12-25 (the g400, bf6; plain DOS with `--boot-cfg himemx` and `DOSHOG.COM 640 X=1024` before each test,
or GLOS natively):

| Run | Rings | Result |
|---|---|---|
| Glide conformance, 27 tests, DOS memory | `ring=1/128K mem=dos` | 27 PASS |
| ... `dma_mem=xms` | `ring=5/128K mem=xms xms=0` | 27 PASS; all 50 frames byte for byte the DOS run's; every test's kicks the same but t23's (a timed benchmark: 9,976 and 9,960) |
| DOS-GL conformance t01-t20, DOS memory / `DGL_DMA_MEM=xms` (CWSDPMI) | `ring=1/256K wc=-2` / `ring=5/256K wc=-2`, 31 kicks each | 20 PASS / 20 PASS; all 21 frames byte for byte the same; every test's kicks the same |
| GTA replay (295 frames), DOS memory / `dma_mem=xms` | `ring=1/128K`, `ring=5/128K mem=xms`, 993 kicks each | both PASS, the four frames byte for byte the same |
| Glide t04 `--dosleft=16`, no switch | `ring=5/128K mem=xms xms=0`, kicks 1 | PASS: the fallback by itself |
| Glide t10 `--dosleft=16`, no switch, the OVLs for DOS-Ports (7fa2800, plain and prof) | `ring=5/128K mem=xms xms=0`, kicks 29 | PASS, both |
| Glide t04 under `DOSHOG.COM KB`: 160, 120 / 90, 80, 77, 75 / 71, 63, 51 KB left | `ring=1/64K` / `ring=1/32K` / - | PASS / PASS / DOS/4GW didn't start |
| Glide t04 `dma_mem=xms`, DOS/4GW with all of XMS (no hole) | `ring=0/0K mem=none xms=200a0` | PASS: refused cleanly (A0h) |
| ... before the thunk, a build that logged DPMI's AX: 0301h, then 0302h | `xms=20301`, `xms=20302` | PASS, no rings: DOS/4GW refused both calls (now `ff` when neither way can call the driver) |
| WARPTRI (DJGPP, CWSDPMI) `mem=xms` | `rings mode=5 kb=256 mem=xms`, 9 kicks | all five tests PASS |
| GLOS (~/GLOS's build of 2026-12-19, natively, the agent over SSH; system VM): DOS-GL T04 / `DGL_DMA_MEM=xms` | `ring=3/256K wc=1 agp=1x` / `ring=5/256K wc=-2` | PASS / PASS |
| ... Glide t04 pinned to the system VM / `dma_mem=xms` | `ring=3/128K mem=dos wc=1/0` / `ring=5/128K mem=xms xms=0 wc=-2/3` | PASS / PASS |
| ... Glide t04 `dma_mem=xms` in a machine | `ring=0/0K mem=none xms=48021` | PASS: 0800h refused (8021h), no rings, as before |

With the switch off nothing changes: REGCRC=1 builds of 2fc2d97 and 7fa2800, the Glide conformance on the g200, g400
and g450 (default boot, no XMS driver), every MGL-REGCRC line (each register write and WARP vertex) and every frame
the same (`glide/tools/conform/regcrc.py compare`: 26 tests a card, t23 not compared). Host tier PASS (7fa2800).

## On silicon (bench-g400, `WARPTRI`, 2026-10-26 and 27)

- **Microcode:** WARP0's instruction memory reads back exactly.
- **Gouraud:** a triangle through the TGZ pipe matches the HAL's CPU setup but for 60 of 20,045 pixels, all on
  edges, with no colour differences.
- **Two triangles in a row** (the G400's two WARPs take alternate triangles): both drawn, 4,800 pixels each.
- **Depth:** two triangles crossing in depth (ZI, less-than, z from 0 to 1) match the CPU setup but for 101 of
  34,281 pixels on edges and 20 colour differences, along the crossing line.
- **The two vertex paths** draw the same frame (CRC d820ec36): through the DMA window by the CPU, and by bus-master
  DMA (the primary channel in vertex mode, two 16 KB buffers in conventional memory, under GLOS).
- **Cost:** 4,000 small Gouraud triangles, timed with the wait for the engine (the Pentium II runs at 400 MHz):

  | Path                           | Cycles a triangle |
  |--------------------------------|------------------:|
  | CPU setup (`setup_triangle`)   | 3,434-3,475       |
  | WARP, vertices by the CPU      | 1,736             |
  | WARP, vertices by DMA          | 776               |

  The first WARP run (2026-10-26) took 1,323 by the CPU, writing the window directly; the HAL's `warp.c` adds a
  bounded FIFO wait for each vertex.
- **The hang (2026-10-26)** came from vertices sent to a WARP whose start had read no busy bits. `warp_select` now
  checks wbusy after the start and gives up with the WARP suspended; the FIFO waits are bounded.
- **The third load (2026-10-27).** After a soft reset (RST), the instruction memories can be loaded and the WARPs
  started twice. After the third load, the start reads no busy bits (STATUS 00020000, WIADDRNB and WIADDRNB1 both 0),
  and so does every later one until the next soft reset.
  - **Scope:** it happens at every pipe, with or without the DRM's three DMAPAD writes before the start, by DMA and
    by PIO, and whether the loads come in one program or in programs run one after another.
  - **Not affected:** restarting without a load (the same pipe) always works.
  - **Fix:** `warp_select` takes a soft reset before each load (`engine_reset`; `engine_resets` moves, so callers
    write their drawing state again).
    - **In the logs (2026-12-29):** this reset is no recovery, and every program that draws a WARP triangle takes
      one: its first start is a load. It goes by `engine_reset_planned`, which counts it in `engine_resets_planned`
      as well. Glide's `MGL-WINCLOSE` prints `engine_resets=` less them (the recoveries alone: 0 in a run that went
      right) and the planned ones as `load_resets=` (one for each window that drew triangles, one more after each
      recovery, since the WARPs then start again the loaded way). Before, every Glide run with triangles showed
      `engine_resets=1`.
    - **DOS-GL's `DGL-WARP` line** still counts them in `resets=` (its close is hot code: `gl/docs/layout.md`).
      There `resets=1` is the program's first load, with the pipes from memory after it (`wmisc=03`). Each failure
      or timed-out wait adds two resets: its own, and the next start's load. So a healthy run has
      `resets = 1 + 2 x (failures + timeouts)`, and anything more is a reset nobody counted.
  - **Evidence:** WARPTRI `starts=30 reload` (pipes 0 and 7 alternately) then started 30 of 30 by DMA and 20 of 20
    by PIO, and every start drew its triangle. Without the reset, every third start failed (`noreset`).
  - **Why it matters:** the two pipes DOS-GL uses (TGZSAF and T2GZSAF, 1,000 and 1,256 bytes) don't fit in the 2 KB
    instruction memories together, so switching between one and two textures is always a load.
  - **The DRM** never meets this: it runs the pipes from memory with microcode caching (WMISC.wucodecache = 1).
    So does the HAL with `warp_ucode_cache` (2026-11-17, below): no loads, so no third load and no reset.
  - **Cost (2026-10-28, WARPTRI `switch=200`):** a switch between the T0 and T2 pipes (drain, reset, load, start)
    takes about 43,200 cycles (108 us), against 471 for a triangle on the same pipe. GLQuake `-mtex` switches about
    four times a frame (3,687 resets in demo1's 969 frames), some 0.4 ms of a 33 ms frame: running the pipes from
    memory, as the DRM does, would save about 1%.
  - **From memory (2026-11-17):** `warp_ucode_cache` does it. A switch then costs about 12,500 cycles, with no
    reset, and goes into the DMA stream: GLQuake `-mtex` gained 5-10%, not 1%, because each reset had also
    emptied the card's queue and made every register go again (`gl/docs/g4path.md`, W).
- **The clip (2026-10-27).** When DOS-GL's E9 changed the scissor between quads, the second triangle of each quad
  (the second WARP's) was cut by the next clip: host writes to CXBNDRY, YTOP and YBOT don't wait for the
  triangles the WARPs are still setting up. Linux's mga DRM writes DWGCTL and LEN|EXEC = 80000000h (a
  zero-length draw) twice before every clip on a G400 (`mga_emit_clip_rect`). The HAL's `emit_clip` does the same
  while WARP triangles are pending (`mga_warp_pending`, set by `warp_vertices`, cleared by `engine_sync`). Every
  flat case then matches 86Box; texture, blend and depth registers needed no barrier (the Arena's batches drew
  right without one).
- **ILOAD and OPMODE (2026-10-28).** An ILOAD sets OPMODE to blit mode for its data through the DMA window. Left
  there while the WARPs' DMA stream went on, it spoiled GLQuake's lightmap updates (`glTexSubImage2D` by ILOAD).
  In demo1 the lightmaps went wrong in rows, more as the demo went on, and then triangles flew across the screen.
  - **Isolated:** the frames were clean with `DGL_ILOAD=0` or `DGL_WARP=0`, and the same with `DGL_AGP=0`.
  - **Ruled out:** waiting for the engine before or after each load changed nothing; the frames matched to the
    pixel.
  - **Fix:** OPMODE put back to general purpose after each load while the stream is open (`engine.c`, `iload_done`).
    Frames 200, 600 and 960 then matched `DGL_ILOAD=0`'s.
  - **The rule, as far as it is known:** OPMODE may not leave general purpose while the WARPs still work. Entering
    blit mode after the list had only been fetched, not after the fence, spoiled the frames exactly as before.
    Going back needs no wait: with none, or with only the bus FIFO empty, the frames were exact.
  - **Mechanism:** not characterised. t29 (one changed page between draws) passed on the card without the fix.
  - **Cost:** the wait before each load drains the WARPs. CPU writes became faster on this card: demo1 39.3 fps
    against 35.9 by ILOAD, 33.0 against 31.6 with `-mtex`. DOS-GL now writes sub-images by the CPU while the stream
    is open; `DGL_ILOAD=1` forces ILOAD, and its conformance test t31 runs that way.
- **Copies among WARP triangles (2026-10-28).** DOS-GL moves a lightmap that queued draws still read to a new
  block, and the engine copies the unchanged rows there (`engine_vram_copy`) between GLQuake's `-mtex` surfaces. The
  copies change DSTORG, PITCH, MACCESS and DWGCTL while WARP triangles may still be in flight.
  - **With `warp_barrier` first** (the clip's two zero-length draws): frame 600 of demo1 differed from
    `DGL_TEXMOVE=0`'s in 1,056 pixels of one pillar, the same in every run; frames 200 and 960 matched.
  - **Isolated:** an `engine_sync` before the copies gave exact frames (and 7% fewer fps); one after them did not.
    Two DWGSYNC writes before them gave exact frames with the zero-length draws left out, and the same 1,056 pixels
    with the draws after the DWGSYNC writes. So the draws themselves did the harm: their DWGCTL (an untextured
    trapezoid without depth test) reached triangles the WARPs were still setting up.
  - **Fix:** the copies start with two DWGSYNC writes, as Linux's DRM starts its blits and loads
    (`mga_dma_dispatch_blit`), with tags from the fence's sequence.
  - **The clip's draws (2026-10-30):** the DRM's zero-length draws before a clip write its context's own DWGCTL;
    `emit_clip`'s wrote an untextured one, enough for E9's flat quads. 86Box's checks (local patch 0124) found
    them among GLQuake's textured triangles over 1,000 times in 400 frames, and in Glide conformance t09, t12 and
    t20. They now draw with the DWGCTL last given to `setup_dwgctl` (`mga_warp_dwgctl`), which DOS-GL and Glide
    give the WARP's. On bench-g400 (2026-10-31) GLQuake's `-mtex` frames 200, 600 and 960 and Glide
    conformance's 46 frames were the bytes main drew.
  - **But not after the copies (2026-10-31, bench-g400).** `engine_vram_copy_end` wrote the clip back through
    `emit_clip`, so the textured zero-length draws came right after copies into a texture's new block. DOS-GL t32
    full-screen then showed level 1's texels in the first three rows of level 0 in every quad after a change,
    every run (likely the texture cache, not proven). The frame was correct with the untextured draws, with
    none there, or with `DGL_TEXMOVE=0`, and with the CPU's vertices; 86Box drew it right throughout. Nothing
    reaches the WARPs between the copies and that clip write, and the copies already began with the DWGSYNC
    writes, so `engine_vram_copy_end` writes the clip alone (`clip_regs`).
- **Other draws among WARP triangles (2026-10-30).** Fills, blits, colour expansion and TLUT loads start with
  the copies' two DWGSYNC writes while WARP triangles are pending (`engine_warp_order`), as the DRM's clears and
  blits do (`mga_dma_dispatch_clear`, `_blit`). 0124 found a fill unfenced in Glide conformance t27. ILOADs need
  no more: `dma_blit_mode` waits for the engine before OPMODE leaves general purpose. A caller that starts a draw
  itself calls `engine_warp_order` first. On bench-g400 (2026-10-31, with the rest of 572020a) Glide conformance
  drew main's 46 frames to the byte, DOS-GL's 32 conformance programs passed, and WARPTRI passed.
- **Another HAL's triangles (2026-10-30).** When GLOS's GPU lock changes hands, the new owner's HAL never saw
  the old owner's WARP triangles. In a GLOS window on bench-g400, conformance t27's triangles landed on GLOS's
  target; this was read as STATUS showing idle before the WARPs had drawn them, and DOS-GL set triangles up by
  the CPU in windows (DOS-GL eed800e). `engine_take`, GLOS's sync at a hand-over, waits for the old owner's DMA
  to end (STATUS<17>, as the DRM's idle test), then fences with a DWGSYNC tag far from any the old owner used.
  Loop A found the likelier cause (2026-10-31): DOS-GL's windows had used the DMA stream all along (its
  `DGL_WARPDMA` reading undid the window's rule), and the triangles were still in the program's list when GLOS
  took the engine (above; DOS-GL 6caeb3e). So whether STATUS reads idle too early is unproven; the fence stays.
  On bench-g400 (2026-10-31: GLOS warp-handover with `engine_take`, DOS-GL with the WARP's vertices by the CPU
  in windows) GLOS's `bench_glwin.py --hang` passed: DOS-GL's 32 conformance programs drew the same 33 frames in
  800x600 windows as full-screen (`DGL_SEQ=0` there too), and the forced hang ended cleanly.
- **The WARP fed by the CPU (bench-g400, 2026-10-31):** WARPTRI's 4,000 small triangles cost about 6,000 cycles
  each with the vertices written through the DMA window, against 3,446 for the CPU's own setup and 498 by DMA.
  DOSBench's GL scenes run directly in a GLOS window that way were ended by GLOS's GPU watchdog four seconds in,
  every run, with or without `engine_take` (the program held the engine 500 ms without a safe point; not
  diagnosed). With the CPU's setup they ran within 1% of their full-screen speed by the same path (6.95, 13.50,
  8.83 and 10.56 fps). So DOS-GL sets triangles up by the CPU in windows, without the WARP, as DOS-GL eed800e
  had it; full-screen keeps the WARP by DMA (28, 48, 35 and 26 fps).
- **STATUS<22:20>** (warpbfpath, wfipath, wfopath) point at WARP1 after an odd number of triangles, and keep that
  across suspend and start.
- **Open:**
  - textures, culling (WFLAG), fog, specular, alpha;
  - the T2 pipes.

## The stretched-triangle state (bench-g400, 2026-11-15 to 17)

Now and then GLQuake on bench-g400 starts drawing many triangles wrong: long stretched triangles across the
screen, the console text and status bar garbled, and the run slower (about 42.6 fps against 54). Once it starts,
it lasts for the rest of the program.
- **Rate:** on 11-15, about 13% of runs on the GLOS of the time, then 1 in 105. On 11-17, one onset in about 18
  runs in each of two soaks (GLQuake 640 `-fixedtime`, back to back). It is never seen in 86Box.
- **It is the WARPs' state.** WARP pipes from memory (`warp_ucode_cache`, main 35d2f0f) start without a soft reset,
  so the state lasted from one program to the next. Soak 7 shows it: runs 18 to 30 all corrupt, each a new
  program. Each probe below ran in that corrupt state:

  | Probe | Result |
  |---|---|
  | AGP off (`DGL_AGP=0`: PCI fetches, plain rings) | still corrupt |
  | Vertices by the CPU (`DGL_WARPDMA=0`: no DMA at all) | still corrupt |
  | Loaded pipes (`DGL_WARPCACHE=0`: a soft reset and a load) | clean, and the next program too |

  So the transport is not at fault: AGP, write-combining, the rings and the DMA engine all behave. Something in
  the WARPs holds a bad state that a soft reset (or a load) clears. In soak 5 a WARP start failure's reset ended
  it mid-run.
- **Not in what reads back.** WARPDUMP (`tests/hal/warpdump.c`) read STATUS, the instruction addresses, WMISC,
  WFLAG, WR0-WR63 and WARP0's instruction memory after each run. All were identical in clean and corrupt runs,
  apart from cache lines moving between slots. WARP1's instruction memory reads back as zeros through
  WIMEMDATA1, so it cannot be compared. Since the G400 alternates triangles between its WARPs, a bad state in one
  of them would draw half the triangles wrong, which fits.
- **A diagnosis build can't catch it.** A ring check (`DGL_RINGCHK=1`: every run and list copy compared with
  memory at each flush) found nothing in 25 runs, but it slows GLQuake to 34 fps, and no onset happened. Ring
  memory was never seen to change.
- **After a soft reset, a start from memory doesn't work on a real G400.** The WARPs start (busy bits set) but take
  no vertices. With the reset straight after the program before (the WARPs possibly still fetching code), WARPTRI
  drew 0 pixels and bench-g400 stopped answering, so a power cycle was needed. With the WARPs suspended first
  through WIADDRNB2, as `fail()` does, nothing hung, but WARPTRI still drew 0 pixels. 86Box draws in both cases.
  Linux's DRM never soft-resets, so it doesn't meet this. (Soak 5's run 18 recovered after its failure's reset
  only because DOS-GL then set the rest of its triangles up on the CPU.)
- **Start failures** (no busy bits after a start, so `fail()` resets) happen now and then in both modes. On 11-16
  and 11-17 that was about 1 in 20 runs with loaded pipes, and 8 of 60 with pipes from memory. Each costs its
  GLQuake run about 5% (54.7 against 51.8 fps with `-mtex`). They explain the two levels of timings seen all day.
- **What changed (branch warp-harden):** each program's first start is the loaded way, with its soft reset before
  the load (as before 35d2f0f), so the state can't outlast its program. The first switch to another pipe then
  starts the WARPs from memory without a reset (as 35d2f0f's first start did), and later switches go into the
  stream. After any reset, the next start is loaded again. On bench-g400 the frames were identical (two-pass and
  `-mtex`, 4 snapshots each) and `-mtex` kept its gain (1 reset and 3,685 switches in the stream a run). That
  step from loaded to memory sometimes fails (WARPTRI `switch=200`: 2 failures, both recovered). The onset of the
  corrupt state is still unexplained.
- **The onset is the 440BX's AGP at 2x (2026-11-19):** the corrupt state follows the PC, not the card. The G400
  corrupted about 1 GLQuake run in 18 in bench-g400's IBM 300PL (Intel 440BX) and none in 83 in the P3 (an ALi
  Aladdin Pro II); an AGP G450 in the 300PL corrupted too (1 in 60). In the 300PL, 60 runs of the G400 with AGP
  off (`DGL_AGP=0`, PCI fetches) were all clean and bit-exact (52.6-53.1 fps), and 60 at 1x (`DGL_AGP=1`) too
  (54.0-54.1 fps: 2% faster than PCI). So on an Intel 440BX host bridge (8086:7190) AGP runs at 1x unless
  `warp_agp_rate` (DOS-GL's `DGL_AGP=2`) asks for 2x; `DGL-WARP`'s `agp=` says the rate used (`0x`: none).
- **The stream stops after pipe switches (bench A, 2026-12-24; read 12-29).** This came from the layout A/B round
  (GLOS API 2.34, `ring=3/256K` by AGP 1x, `wmisc=03`). 4 of 27 Duke3D (Polymost) demos had `failures=1`, one of
  them `failures=2`.
  - **The cost:** each failure took its demo 0.97 to 1.1 s. Demo 1 went from 33,330 to 34,298 ms and demo 2 from
    44,641 to 45,747; the demo with two took 2,009 ms more.
  - **No start:** that is the 1 s limit of `dma_wait` or `vert_room`, not a start (`started()` gives up within
    0.4 s). `tris=` was what clean runs count, so the WARPs went on, where a failed start sends the rest to the
    CPU. So the stream stopped: PRIMADDRESS stayed short of the last kick's end for a second, `fail()` reset, and
    the next start was the loaded way, another reset (`resets=3`, `uc_switches` one short).
  - **Only with switches:** every failure was in a program that switches pipes in the stream, Duke's 15,700 to
    19,600 `uc_switches` a demo. GLQuake, PrBoom and Echoes have none: one pipe each, `uc_switches=0`, and millions
    of triangles. FW's one demo with 6,000 switches had none either (0.3 expected). That is about one failure in
    90,000 switches, as November's start failures were commoner with pipes from memory.
  - **86Box** models no such failure: Loop A has none.
  - **Open:**
    - What the chip holds when it stops. DOS-GL's `WARPDIAG=1` build (`make -C gl WARPDIAG=1 lib`; the default
      build has none of it) prints a `DGL-WARPDIAG` line after `DGL-WARP` with the first failure's state: where
      it failed (`site=` 1 a kick's wait for room, 2 a flush's wait, 3 vertex room, 4 a start, 5 the DMA window's
      FIFO), STATUS, PRIMADDRESS, the last kick's end and PRIMEND (`pa=`, `kick_end=`, `primend=`: bytes into the
      list), SECADDRESS and SECEND (`sa=`, `secend=`: bytes into the vertex ring), WIADDRNB/WIADDRNB1, and the
      last in-stream switch's end in the list (`uc_end=`) with the kicks since it (`uc_kicks=`). A stream that
      stopped at the switch (WARPs that never took the start) would show `pa=` a few packets past `uc_end=` (the
      sizes, then the first vertex run's packet), `sa=` short of `secend=` and few `uc_kicks=`.
    - Whether the DRM's packets would help. Its `mga_g400_emit_pipe` gives each step a packet of its own, the three
      DMAPADs and the start together. The HAL's `uc_switch` starts in whatever slot the list's open packet has, and
      has four DMAPADs fewer.
    - A quicker way to see a stopped stream than the 1 s limit.
    - Any change there is DOS-GL's hot code (a layout move, `gl/docs/layout.md`), so it owes an A/B on bench A,
      where Duke's own runs would count the failures.
  - **Caught (bench A, 2026-12-29).** The `WARPDIAG=1` DUKEDGL (sha256 30e1e0f7…) ran 9 jobs of 3 timedemos (GLOS
    as found, `ring=3/256K` AGP 1x, `wmisc=03`; clean demos' counters the same as 12-24's). 5 of the 27 demos
    failed once each: jobs 3 (demo 1), 5 (demo 2) and 6 (all three). Each cost 1,001-1,061 ms against the clean
    demos' median.

    | Job/demo | `site` | STATUS | `pa` / `kick_end` | `sa` / `secend` | WIADDRNB / 1 | `uc_end` (`uc_kicks`) |
    |---|---|---|---|---|---|---|
    | 3/1 | 2 | 000d0004 | a0 / 170c | 350 / 1800 | 63678 / 63850 | 13ac (3) |
    | 5/2 | 2 | 000d0004 | 584 / 6f4 | 870 / 870 | 63520 / 63520 | 4d0 (3) |
    | 6/1 | 2 | 007d0004 | 8c0 / 924 | 13bb0 / 13fe0 | 63850 / 63728 | none since the list began again (2474) |
    | 6/2 | 2 | 000d0004 | 1798 / 31d8 | ab50 / abf0 | 63520 / 63520 | 3064 (3) |
    | 6/3 | 2 | 007d0004 | f0 / dd4 | 2f0 / e40 | 63650 / 63850 | a48 (4) |

    - **Every one** was a flush's wait (`site=2`). The drawing engine was busy (STATUS<16>) and the primary
      channel not ended (<17> clear), with both WARPs running (<18>, <19>; <22:20> only the paths' sides).
    - **The WARPs ran pipe 7 (TGZSAF) in all five.** In two failures both WARPs sat at 63520h. That is pipe 7's
      code +20h, the idle address the DWGSYNC study saw (above), if the pipes' copy starts at 61900h: GLOS's rings
      take 20000h-5FFFFh (`GLOS-MTRR set lin=20000 bytes=40000`), and the copy is allocated after them. Every
      address then falls in pipe 7 (63500h-638E7h), and none in pipe 15 (65C00h on).
    - **Two pictures:**
      - Stopped mid-batch (3/1, 6/1, 6/3): one WARP at pipe 7 +350h each time, the other mid-code (+150h, +178h,
        +228h), and the secondary channel part of the way into its run. The WARPs are waiting on the engine.
      - Idle (5/2, 6/2): both WARPs waiting for vertices, the run fetched (or 160 bytes short), the engine still
        busy and the list stopped a few packets further on.
    - **Not the switch.** In three the list stopped before the last in-stream switch, which was never fetched;
      in one no switch had come since the list began again; only in 5/2 did it stop after one (9 packets on,
      with that switch taken: the WARPs idle in its pipe, its run fetched). A missed start would stop the list
      at the first run after a switch, with the WARPs not running (November's failures: STATUS 00020000,
      WIADDRNB 0) or in the old pipe's code. So the DRM's packing of the switch would not be expected to help.
    - **What it is:** the drawing engine stops, or takes over a second on one primitive, and the WARPs, the
      secondary channel and the list back up behind it until `fail()`'s soft reset.
    - **Why only Duke** is still open. Echoes and FW send far more triangles and kicks, and GLQuake and PrBoom
      a like number, with no failure. Duke alone switches pipes some 17,000 times a demo, but the stops don't come
      at switches.
    - **Next:**
      - The same jobs with `DGL_AGP=0` (the rings fetched by PCI: the 440BX's AGP corrupted the WARPs' input at 2x).
      - The same jobs with `DGL_WARPCACHE=0` (loaded pipes, no switches in the stream).
      - `WARPDIAG` growing the engine's own state: the trapezoid registers that can be read back, DWGCTL, the fence
        tag, and the vertices sent just before SECADDRESS.
      - A test for a stopped engine quicker than 1 s, which would cut each failure's cost to tens of ms whatever
        the cause.
  - **The two arms (bench A, 2026-12-29, the owner's OK).** The same DUKEDGL, 9 jobs of 3 demos in each arm,
    the arms taking turns job by job.
    - **The results:**

      | Arm | Rings, pipes | Failures | Clean demos against the default (today's 22 clean) |
      |---|---|---|---|
      | Default (12-24, and today above) | `ring=3` AGP 1x, pipes from memory | 5 of 27, 5 of 27 | 81.36 / 88.51 / 91.35 fps |
      | `DGL_AGP=0` | `ring=1` cached by PCI, `agp=0x` | 2 of 27 | +1.30% time (80.22 / 87.46 / 90.16 fps) |
      | `DGL_WARPCACHE=0` | `ring=3`, loaded pipes (`resets=` one a switch, `uc_switches=0`) | 0 of 27 | +10.8% time (75.04 / 80.15 / 80.42 fps) |

    - **Switches in the stream are what it needs.** At the default's rate (10 in 54 demos) 5 were expected in
      each arm. With no switch in the stream (each switch drains the stream, idles the engine and loads the
      pipe after a soft reset) none came; that by chance alone is about 1 in 150. With the rings by PCI two
      came, so the 440BX's AGP is not the cause (fewer, but within chance: about 1 in 8).
    - **Both of the AGP-off failures had the idle picture:**
      ```
      P2/2 site=2 status=000d0004 pa=1a90 kick_end=22c4 sa=8bf0 secend=8c70 wiaddrnb=00053620/00053620 uc_end=19e8 uc_kicks=5
      P4/1 site=2 status=000d0004 pa=1e34 kick_end=1f68 sa=5670 secend=5670 wiaddrnb=00053620/00053620 uc_end=1d80 uc_kicks=3
      ```
      Both WARPs sit at pipe 7 +20h (the copy at 51A00h with these rings) with the engine busy. The list stopped
      A8h and B4h past the last switch's end, as in today's default 5/2 (B4h): the sizes and the second pass's
      state after a switch, then the first vertex run. Its triangles were set up, and the engine hung on them.
    - **So:** about once in 45,000 switches into pipe 7 in the stream (90,000 switches of either kind), the
      engine hangs on the first triangles after the switch. Those switches are from pipe 15, so each carries the DRM's "flush the WARP pipe"
      sequence: the one-pixel texture trap, DWGSYNC, TEXCTL2 single, dual, single. The mid-batch picture (one
      WARP at +350h) came with AGP only, three times; it may be the same hang seen later.
    - **What it is not:**
      - Neither switch is a remedy. The default's failures cost about 0.5% of Duke's time on average (10 x ~1 s in
        54 demos of ~38 s), the AGP-off arm 1.3% on every demo and the cache-off arm 10.8%.
    - **Candidates (hot code, an A/B each):**
      - Wait for the engine before a switch from pipe 15 to pipe 7 only, keeping the pipes in memory: no reset,
        no load, half the switches.
      - Compare the flush sequence with the DRM's own source. Its DWGCTL for the trap is recalled as having
        `clipdis`, which `uc_switch`'s lacks: unverified here.
      - The quicker test for a stopped engine.
  - **Since (2026-12-29):**
    - **The DRM's source** (Linux 4.19) has the same switch, and its flush's DWGCTL has no `clipdis`, as ours.
    - **Its order and packets** (branch duke-stall, unmerged) did not stop the stalls on bench A: main 0 of 27
      demos, that branch 3 of 27.
    - **Fixed places:** one of those three had the same kick, switch and fence tag as a default failure, so the
      stalls have fixed places in the demo and come at some runs only.
  - **86Box's checker saw it all along.** Duke's Atomic demos in Loop A on the g400, with `LOOPA_HAZARDS=fail`,
    show 1,000 to 9,999 `MGA-HAZARD warp-inflight` a demo (main, demos 1-3). Two kinds of draw the host starts
    while WARP triangles are in flight:
    - **The flush itself:** "a draw started with DWGCTL 00fc3076 (theirs 000c0536) and 2 WARP triangles in
      flight". 00FC3076h is the flush's one-pixel texture trap, at every switch from pipe 15 to 7, with pipe 15's
      last triangles still in the WARPs. The DRM writes no order there.
    - **The clip barrier with the next draw's state:** "a draw started with DWGCTL 000c0536 (theirs 000c0036)
      [MACCESS 44000001 (theirs 40000001)] and 8-99 WARP triangles in flight".
      - `setup_dwgctl` keeps the next draw's DWGCTL in `mga_warp_dwgctl` (and `engine_set_maccess_flags` writes
        its MACCESS) while the last triangles are still in flight.
      - A clip change before the next triangles then draws `warp_barrier`'s zero-length pair with that state.
        This happens in DOS-GL's second pass after a switch (`DGL_DIRTY_REGS` takes the target, so the clip
        again) and at a clear's clip.
      - On a real G400 a barrier with another DWGCTL reached the triangles (GLQuake's pillar, t32: above).
    - **This fits every result so far:**
      - Both kinds need switches in the stream. GLQuake, FW, PrBoom and Echoes run one pipe and never stalled.
      - The pipes loaded at every switch (a drain, a reset and a load, so nothing in flight) never stalled.
      - The rings by PCI and the DRM's order leave both kinds, and stalled as before.
  - **The fix (branch warp-order):** the HAL's own rule for draws the host starts among WARP triangles, the two
    DWGSYNC writes of `engine_warp_order`, at both:
    - `uc_switch` writes them before the flush's draw, from pipe 15 to 7.
    - `setup_dwgctl` (DWGCTL) and `engine_set_maccess_flags` (MACCESS) set `mga_warp_moved` when they change
      state while WARP triangles are pending. `warp_barrier` then writes the order before its zero-length draws,
      and `engine_warp_order` clears the flag. A sync leaves it set, which costs the next barrier one ordering
      more.
    - DOS-GL's own code is unchanged.
  - **Its Loop A (g400):**
    - Duke's Atomic demos 1, 2 and 3 and the shareware E1L1 hash run PASS with `LOOPA_HAZARDS=fail`: no hazard
      at all, against 1,000 to 9,999 a demo on main. Their hash lines and the hash run's frame are main's.
    - DOS-GL's t01-t20 and the multitexture tests a G400 runs 30/30, every frame (90) byte for byte main's.
    - Glide's conformance 27/27 with `LOOPA_HAZARDS=fail`.
  - **Hot code:** engine.o `.text` +80 bytes, trap.o +16, warp.o -32 (normal builds against main). In DUKEDGL,
    QDOSDGL and FWHEEL `.data`, `.bss` and `end` stay where they were (etext +80; QDOSDGL keeps 20 bytes before
    its next 512-byte step). It owes the bench A/B: Duke's stalls counted, and GLQuake, FW1 and Duke's speed.
  - **Left out:** an order in `engine_set_target` before a real retarget with triangles pending (DOS-GL's
    glDrawBuffer and FBO return, the HAL form of Glide's target_for). Duke never meets it, and it cost 112 bytes
    more, moving QDOSDGL's `.data` 512 bytes. It is for a change of its own.
  - **On bench A it did not stop the stalls (2026-12-29, the owner's OK).** The same jobs as the arms', main (A)
    and the fix as 1cff92e was (E), both `WARPDIAG=1`, taking turns job by job: 2 of 27 demos each (A jobs 2 and 4,
    E jobs 5 and 9), all four a flush's wait in pipe 7 with the engine busy (STATUS `000d0004`, `004d0004`,
    `007d0004`), as before. So the hazards 86Box's checker sees are not what stops the engine. Speed, E against A:
    Duke's clean demos -0.22 / -0.06 / -0.10%, GLQuake demo1 -0.04%, FW1 -1.97%. FW1 never orders (no barrier with
    triangles pending, no switch in its first 300 frames in Loop A): its loss was the 64-byte move of its WARP batch
    code, which 4e61359 takes back (`WARP_SETUP_PAD` 875 -> 811 bytes: from `warp_tex` on every program's code where
    main's is). The fix stays, as the HAL's rule for draws the host starts among WARP triangles.
  - **Faster recovery (2026-12-29, on by default).** Each stall cost its demo the waits' 1 s. Now `dma_wait` and
    `vert_room` (fail()'s sites 1-3: a kick's wait for room, a flush's, vertex room) give up as soon as the stream has
    made no progress for 100 ms with the drawing engine busy: PRIMADDRESS and SECADDRESS where they were and
    STATUS's DWGENGSTS set at every look (each 1,024 polls in `dma_wait`, about 1 ms on bench A; each 64 in
    `vert_room`). The 1 s limit stays for any other wait (a stream stopped with the engine idle). The recovery is the
    limit's: `fail()`'s soft reset, then the next start the loaded way; `failures=` counts it as before.
    - `warp_stall_ms` (mga/warp.h; DOS-GL's `DGL_WARPSTALL_MS=n`) is the 100; 1000 or more leaves the 1 s limit
      alone, as before. `warp_stalls` counts the waits so ended. A `WARPDIAG=1` build's `DGL-WARPDIAG` line ends
      `wait_ms=` (how long the failed wait had lasted) and `stalls=`.
    - Glide's OVL has it too (the same warp.c), at 100 ms, with no setting.
    - **Hot code: none.** `stall_start` and `stall_now`, cold, take `sys_time_us`'s place in the two waits, with
      `MGA_NOIPA` (no -fipa-ra), so the waits' code is byte for byte as before but the calls' targets; the registers
      are read only in the waits' slow path. DOS-GL reads `DGL_WARPSTALL_MS` in `dgl_mga_warp_env` (backend.c,
      cold), which `dgl_emit_install` calls in getenv's place for `DGL_WARPCACHE`: its code byte for byte but that
      call's target.
    - **Host test** (`tests/unit/test_warpstall.c`, a model of the channels and a clock): a stall at each of the
      three sites ends 100-103 ms after the wait began (250 at 250; at 1000 or more the 1 s limit, no stall
      counted); a stream stopped with the engine idle at 1 s; one that crawls (PRIMADDRESS or SECADDRESS on every 60
      ms, the wait 0.5-0.6 s) not at all; one that steps every 150 ms at 100 ms; after each, the next vertices start
      the pipe the loaded way (a planned reset, WIADDR2 at 0).
  - **The drain at switches (`DGL_WARPDRAIN=1`, an experiment, off by default).** `DGL_WARPCACHE=0` never stalled
    (0 of 27 demos): each switch there drains the stream, idles the engine, soft-resets and loads the pipe. With
    `warp_switch_drain` each switch in the stream, either way, waits for the engine first (`engine_sync`: the list
    sent and fetched, the FIFO empty, the engine idle, a fence passed), with no reset and no load: is an idle engine
    at the switch enough? A wait that times out has reset the engine, and then no switch is made (the next vertices
    start the pipe, loaded). Hot code: one test of the flag in `uc_switch` and its call out of line, inside
    `warp_select`, whose `WARP_SETUP_PAD` (811 -> 715 bytes) keeps its size. The host test checks the order (the
    wait, then the switch's suspend and start, either way), the queued vertices sent first, and no switch after a
    wait that reset.
  - **Loop A (g400), both:**
    - Duke's Atomic demos 1, 2 and 3 and the shareware E1L1 hash run PASS with `LOOPA_HAZARDS=fail`, no hazard:
      their hash lines, the hash run's frame and every `DGL-WARP` counter main's (kicks within 4), `failures=0`
      (no stall seen where there is none). With `DGL_WARPDRAIN=1` the same hash lines and frame, no hazard, and
      59-74% more kicks (each drain sends the list: demo 1 37,282 against 23,394); 86Box took 11-20% longer, which
      says nothing of the bench's time.
    - DOS-GL's t01-t20 and the multitexture tests a G400 runs 30/30, all 45 frames byte for byte main's, no
      hazard, `failures=0`; with `DGL_WARPDRAIN=1` the same (t86's switch and t88's ten drained: a kick more each).
    - Glide's conformance 27/27 with `LOOPA_HAZARDS=fail`, every frame byte for byte warp-order's, `engine_resets=0`.
  - **Layout (normal builds, against warp-order's 4e61359: libGL with build ID 5ca65e4, DUKEDGL, QDOSDGL and FWHEEL
    relinked from the same objects):** sections, etext, edata and end where they were and no symbol outside libGL's
    cold runs moved (`tools/layout/layout.py`); the code up to the cold run byte for byte but fields into the moved
    cold code (+0x1c, +0xa4, +0x1a4), the five calls retargeted (the waits' four, `dgl_emit_install`'s one) and
    `warp_select`'s inside (`codesame.py`); in libGL only warp.o's, emit.o's and backend.o's sections changed (emit.o
    and the two waits by their calls alone, backend.o in its cold code), `make -C gl check-layout` PASS (`.ro*`
    headroom 60,436, `.bss.*` 3,976).
  - **Bench A (2026-12-29, the owner's OK; GLOS 97899bfb, DOS-GL's rings `ring=3/256K` by AGP 1x):**
    - **S1, the drain.** The WARPDIAG build of this branch (kit RD), 9 jobs of 3 Atomic timedemos without and 9 with
      `DGL_WARPDRAIN=1`, taking turns.
      - Without: 3 of 27 demos stalled (job 3 demo 3, jobs 4 and 8 demo 2). Each was a flush's wait (site 2) with the
        engine busy (`004d0004`, `000d0004`), each was ended by the new test at `wait_ms=100`, and each cost its demo
        133-136 ms against the arm's clean median.
      - Jobs 4 and 8 stopped at the same place (kick 20,768, switch 13,469, fence tag 1DE84h): the list short of the
        last switch (to pipe 7), both WARPs at pipe 15 +20h (65C20h). So the engine hangs on pipe 15's triangles too,
        not only on pipe 7's first after a switch.
      - With the drain: 0 of 27, but its clean demos 4.9 / 7.4 / 9.5% slower (77.10 / 81.87 / 82.57 fps against
        81.05 / 88.37 / 91.23), with 59-74% more kicks.
      - By chance alone, at the pooled rate without it (22 stalls in 216 demos across this page's rounds with
        switches in the stream), 0 in 27 comes about 1 time in 18: suggestive beside `DGL_WARPCACHE=0`'s 0 of 27, not
        proof. At 5-10% of Duke's time, against about 0.04% for the stalls now, it is no remedy: off by default, kept
        as the experiment.
    - **S2, the speed.** Normal builds: M (main 0c5cf88), P (4e61359), R (this branch), taking turns, 3 rounds of
      each benchmark (fps means; Duke's clean demos alone):

      | Benchmark | M | P | R |
      |---|---|---|---|
      | GLQuake demo1 | 57.55 | 57.59 (+0.08%) | 57.58 (+0.06%) |
      | FW1 | 67.12 | 67.17 (+0.07%) | 67.18 (+0.08%) |
      | Duke demo 1 | 81.49 | 81.52 (+0.04%) | 81.44 (-0.06%) |
      | Duke demo 2 | 88.27 | 88.40 (+0.15%) | 88.55 (+0.32%) |
      | Duke demo 3 | 91.27 | 91.53 (+0.28%) | 91.32 (+0.05%) |

      No benchmark more than 1% below M: a pass. M's nine Duke demos had one stall, which cost it 1,050 ms (the 1 s
      limit); P's and R's none.
    - **S3, a stall's cost.** About 0.135 s under the 100 ms test (S1's three), against 1.05 s on main (S2's) and
      0.97-1.1 s in the earlier rounds: at about 3 stalls in 27 demos, some 0.04% of Duke's time instead of 0.3-0.5%.

## In 86Box (local patch 0122)

The model recognises the pipe by its microcode's length and CRC-32, then sets the triangle up with the HAL's own
setup, copied into the patch as `src/video/mgahal/`. That is what the silicon's triangles matched.
- **Vertices:** they come through the DMA window, the primary channel or the secondary channel, in vertex mode.
- **Exec aliases:** 86Box took writes at 1DC0h-1DFFh as the start-the-engine alias of 1CC0h-1CFFh; on the G400
  they are the WARP's registers, and the patch excludes them.
- **The third load:** modelled. A start after three loads since a soft reset leaves the WARPs dead (no busy bits,
  no vertices taken), and the log says so. The soft reset stops the WARPs.
- **Culling:** not modelled yet.
- **OPMODE:** read for the DMA window only. On the G400, blit mode left in OPMODE spoils ILOADs among the WARPs' DMA
  (above); not modelled, since what the chip does with it is not known. Patch 0124 reports it (`warp-opmode`).
- **Work in flight:** the model's WARP finishes each triangle at once, so host writes can't overtake it as they do
  on the card (the clip, the copies, GLOS's hand-over above). Patch 0124 reports a change of the clip, or a draw
  the host starts with DWGCTL, DSTORG, PITCH or MACCESS other than the triangles', while triangles are in flight
  (`warp-inflight`; `docs/emulated-g400.md`, "Checks").

`WARPTRI` in Loop A on the G400 passes: Gouraud and depth identical to the CPU setup, and two triangles in one batch
drawn.
