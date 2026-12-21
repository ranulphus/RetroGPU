# Windowed DOS-GL, W5: the SiS 6326 and the Permedia 2

This is step W5 of the approved plan "Windowed DOS-GL on every card: the app presents its own frames" (2026-12-12): a
DOS-GL program draws in a GLOS desktop window with the card's own engine, and copies each finished frame into the
desktop through GLOS's visible rectangles (DRAW_PRESENT_BEGIN and END), as W2 did for the Radeons
([glwin-w2.md](glwin-w2.md)). GLOS's side is GLOS's code. Each card has a section of its own here.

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
lower: a move like any other. With the SiS 6326's window (these commits on w5sis 3015cf8, measured in a scratch tree)
the region ends 452 bytes later than b90586b's with this reserve (448 in one program), the cold BSS 80 bytes larger:
`RG_COLD_RESERVE` 2,644 puts both windows at 0, the final tuning once both are in.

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
