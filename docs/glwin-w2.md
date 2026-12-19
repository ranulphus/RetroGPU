# Windowed DOS-GL, W2: the Radeon R300 to R500 (a plan, 2026-12-18)

This is step W2 of the approved plan "Windowed DOS-GL on every card: the app presents its own frames" (2026-12-12).
On a Radeon R300 to R500 a DOS-GL program draws in a GLOS desktop window with its own engine and command processor
(CP) ring. At each swap it copies its finished frame into the desktop through GLOS's visible rectangles, with the
Radeon's 2D engine (DRAW_PRESENT_BEGIN and END, API 2.28). GLOS's side is GLOS's code; it is proposed here and agreed
with GLOS.

The cards: athlon64's X1650 Pro (RV530, PCI Express: the PCIe GART's table in VRAM) and t42pro's Mobility 9600 (RV350,
AGP, run as PCI: the AIC GART's table in DOS memory). Loop A has no Radeon, so the proof is on these two cards.

## 1. What exists (survey: RetroGPU 324ae49, GLOS main f8346a28)

### DOS-GL's side

- **The shared present path:**
  - `hal/src/rg/glwin.c` (W0/W1, used by the Matrox since 23973ef): the pre-flight, the open (blocks, window, lock,
    the device's attach, a check that the device's copy takes the screen), the present (drain, BEGIN, copies, fence,
    END), the close.
  - Every device plugs in through a `rg_glwin_dev` (`chip`, `layout`, `attach`, `resync_owned`) and its
    `rg_win_hooks`.
  - The Matrox's device is `mga_glwin.c`.
- **The Radeon's hooks** (`win_radeon.c`, W0, never run on a card):
  - `present_copy`: the 2D engine's `radeon_copy_from` to the screen, with the engine's rules (pitch a multiple of
    64 bytes, up to 16320; x and y below 8191).
  - `present_fence`: `radeon_sync`.
  - `resync`: `radeon_cp_abandon`, `radeon_engine_setup`, then `radeon_cp_init` again.
- **The Radeon device itself has no window.**
  - `radeon.c`'s `window_ok` returns 0, `window_modes` returns none, `open_glos` returns 1.
  - Its swap flips the CRTC, and its open sets a VBE mode.
  - Its `probe` scans PCI and maps the BARs itself.
- **The back ends** (`r300`, and `radeon` for R100/R200) never take GLOS's lock:
  - No `DGL_GPU_ENTER` (only the Matrox back end has it).
  - Their only answer to a ring that goes away is cplost (`radeon_cp_lost`, 324ae49): the 3D state and textures sent
    again, then register writes for the rest of the run.
- **GLOS's kernel builds:**
  - `rg/settle.c` (Radeon settle and drain, the CP stopped either way: `radeon_quiet`);
  - the Radeon attach (`radeon_attach.c`, kmod-radeon, GLOS's desktop through its loadable module), which refuses
    while a CP runs;
  - but not yet `rg/vramres.c`, which already holds the Radeon's reserved ranges:
    - the R400 family's first MB, no target;
    - the PCIe GART table 64 KB below the top on PCIe R300s and above;
    - the R500's AVIVO cursor, 16 KB at the top;
    - the card-dead marker's page.

### GLOS's side (every gate is the Matrox's)

- **GPUWIN:** `present.c` knows one card, `cards[] = { &mga_present_card }`, so a Radeon logs
  `gpuwin-off why=no-card`.
- **DRAW_GPU:** `gpu_app_open`, `gpu_app_lock`, `gpu_fault` and `gpu_guards` all start from `mga_card()`:
  - registers fixed at 16 KB;
  - vendor 0x102B.
- **VRAM lending:** the Matrox's heap only (`m.heap`, `mga_app_vram`); no heap on any other card.
  - Nothing calls `rg_vram_measure` or `rg_vram_reserved`.
  - Nothing copies a Radeon app's blocks out or back.
- **The handover:** `gpu.c` hands the engine over through `mga_handover` alone, so on a Radeon a session, mode set,
  kill or present overrun settles nothing.
  - `display.c` settles the Radeon only on its own paths: `radeon_settle` in the text mode, the desktop's mode set
    and sessions; `display_card_drain` for a machine switched away.
- **rgdesk** (the Radeon module, branch pm2desk, not on main) draws the desktop with the Radeon's 2D engine by
  register writes:
  - it never takes the GPU lock;
  - it has no lend;
  - it checks the CP only at its attach.
- **The present path's CPU work** (the fill from the front block, `ext_own`) is Matrox-only too:
  - `mga_vram_ptr`;
  - `mga_engine_lent`.
- The kernel's device mappings are 40 MB in all (`DEV_MAX`), and 20 MB at most for the framebuffer. A 128 MB aperture
  can't be mapped whole.

## 2. Who owns the engine: the design

The Radeon has one engine and one CP. Three parties could write it:

- the desktop's attach (rgdesk);
- a windowed DOS-GL program's ring;
- a full-screen program in a session.

The Radeon's 2D register writes and a running CP can't be mixed:

- the attach refuses while a CP runs;
- DOS-GL's ring assumes nobody writes the engine between its packets.

So W2 uses W1b's rule ("owned"), which is proven on the Matrox. The engine is the app's for the whole claim, and
GLOS's desktop is drawn by the CPU meanwhile.

1. **At the claim** (DRAW_GPU with `gpuwin` 1 granted on a Radeon):
   1. GLOS detaches rgdesk (`rgdesk_down`: its sync, then the module's detach).
   2. The desktop is then drawn by the CPU, with `ext_own` on, as `mga_engine_lend` does.
   3. DRAW_GPU answers `engine = GLOS_GPU_ENGINE_OWNED`.
2. **During the claim:**
   - GLOS never draws with the engine.
   - The present is a state, not a lock (glwin-api §4): between BEGIN and END GLOS writes no screen pixels, by CPU
     or engine. Since rgdesk is down, the app's 2D copies have the engine to themselves.
   - A mode set or a session's end that would call `rgdesk_up` leaves it down while the claim is held.
3. **GLOS takes the engine back only** for a session, a mode set, a machine, another app's turn, the app's end or
   kill, `GLOS_GPU_RELEASE`, or a present over its limit.
   - It takes it at the app's safe point, or in a GLOS or DOS call (`want`, the watchdog).
   - It then calls `rg_engine_settle(0x1002, device, regs, bus_master)`: the ring drained within its bound, else the
     family's reset, and the CP stopped either way.
   - `lost` moves.
   - `rg_engine_drain` (which leaves the CP running) is never used for a claimant: its ring must stop.
4. **At the claim's end:** the settle, then the app's blocks freed, then `rgdesk_up` (the attach finds the CP off and
   the engine idle, and writes its 2D state again).

When GLOS takes the engine back, the registers are unmapped from the app until it has the lock again, as on the Matrox
(`gpu_fault`). So a program that touches the card without looking at the lock waits in the fault and can't race a
session.

**DOS-GL's answer to `lost`** (the lock's resync, `rg_glwin_dev.resync_owned`):

1. The old ring is stopped:
   - no recovery when the settle quieted it (cplost's test, CP_CSQ_CNTL not DOS-GL's mode);
   - an ordinary stop when the CP is still DOS-GL's and the engine idle.
2. MC_FB_LOCATION is read again, the 2D engine set up again (`radeon_engine_setup`), and a new ring started, with
   the window's rules (below).
3. The drawing layer is told through cplost's flags plus a new one, `radeon_cp_renewed` ("the ring is new, keep it").
   The r300 back end's existing check (`radeon_cp_stuck || radeon_stalled` in `rb_begin` and `flush`) reaches its
   cold `cp_lost_resync`, which sends the 3D state (`install`) and every texture again and keeps the ring.
4. The first swap after a resync presents the front again (the last good frame), not the half-drawn back buffer.

The lock is looked at in these places:

- the window device's own entries (sync, swap, the 2D hooks, read-back);
- the GL layer's `drain_with_hook` and `dgl_yield_maybe`, which already do it.

The back ends' hot code is not changed. A ring that cp.c finds stopped by itself (the program touched the card through
the fault before its next look) is made new in the window too, not left to register writes.

**Rejected:**

- **Sharing the engine between frames** (W1's way: the desktop draws with rgdesk while the app is quiet). Each turn
  would cost a drain, a CP stop and a new ring. The attach would have to run beside a stopped ring each time.
- **A `DGL_GPU_ENTER` in the r300 back end's `rb_begin` and `clear`**, as the Matrox back end has. It would be
  correct, but the shift would move every later function: GLQuake moves 1-3% with layout alone. The fault and the
  device-level looks cover the same cases, at one bad frame after a session.

## 3. DOS-GL's part (branch `glwin2`)

| Step | What | Test |
|---|---|---|
| D1 | `hal/src/rg/radeon_glwin.c` (cold): the Radeon's `rg_glwin_dev` and a window device table `rg_radeon_win_device` (see the list below) | `test_radeon_glwin` (fake GLOS, register model, real `cp.c`) |
| D2 | `win_radeon.c`: the resync becomes D1's renew; `present_copy` and `present_fence` skip the frame a renew left half drawn | the same test |
| D3 | `rg_win_hooks.window_dev`, the window table for a device whose full-screen table can't be a window's (cold data). `rg_window_device` returns it. `context.c`'s cold `backend_later` maps it to the Radeon's back end. `radeon.c` is not touched | `test_rgdev`, the same test |
| D4 | The r300 back end's cold `cp_lost_resync`: the renewed case (state and textures again, ring kept); in a window, a lost ring made new | `test_radeon_glwin` |
| D5 | Host tier; Matrox: `test_glwin` unchanged (`glwin.c` untouched), REGCRC not owed unless shared files change | `tools/regress.sh host` |

D1's `rg_radeon_win_device`:

- **`chip`:**
  - **What it accepts:** DRAW_GPU's answer with vendor 1002, an ID in `RADEON_CHIP_LIST` of the R300 family (R100 and
    R200 wait for W4), and `regs_bytes` of at least 32 KB.
  - **Engine:** OWNED, or no window: the attach would race the ring.
  - **PCI:** no PCI cycles. The PCIe GART comes from the ID (R300 family, not RV350), and the bus master bit is GLOS's.
  - **The R500's cursor:** `cursor_reserved` set as `chip.c` sets it, so the GART table falls where vramres keeps it.
- **`layout`:** a pitch of 32-pixel units (64 bytes at either depth, as the 2D and 3D engines want); Z16 at 16 bits,
  Z24S8 at 32; a texture heap of 1 MB at least, 16 MB at most (`DGL_TEXHEAP_KB` overrides).
- **`attach`:**
  1. under the lock: the CP found off and the engine idle within 100 ms, else no window;
  2. MC_FB_LOCATION read (the R500's through MC_IND);
  3. the `rg_radeon` context in the blocks;
  4. `radeon_engine_setup`;
  5. the ring, with AGP off (the bridge is GLOS's) and the vertex area as full screen; on an AIC chip, only when the
     chip's address space has room above the frame buffer (never `mc_make_room`, which stops the display), else
     register writes;
  6. the buffers cleared.
- **Swap:** the present of the finished buffer, then the buffers exchanged, then quiet. No CRTC, no flip, no retrace.
- **Close:** the ring stopped (its GART registers back, its DOS memory freed), then glwin's close. No text mode.
- **The rest:**
  - the 2D hooks, sync, idle and read-back take the lock first;
  - no cursor;
  - no full-screen modes or open;
  - info and caps from DRAW_GPU's answer.

**Built (host only, 2026-12-18):**

- **D1 and D2:** `hal/src/rg/radeon_glwin.c`; the resync is its `renew`, `win_radeon.c`'s hooks are as W0 wrote
  them, and its table carries `window_dev`. The pre-flight first asks `radeon_find`, PCI configuration reads only, so
  a desktop without a Radeon never gets this device's DRAW_GPU. `rg_glwin_gpu` carries the screen, so the 2D engine's
  pitch rule is checked before the window is chosen.
- **D3:** `rg_win_hooks.window_dev`; `device.c`'s `window_offer`; `context.c`'s `backend_later` returns the r300 back
  end for the window table.
- **D4:** the r300 back end's `cp_lost_resync`, and `radeon_cp_renewed` (`cp.c`, cold BSS).
- **`glwin.c`:** a device's refusal of the chip is that device's alone (`PRE_CHIP`). The Matrox's opt-in pre-flight
  (`DGL_GLWIN=present`) on a Radeon's desktop no longer costs the Radeon its window.
- **Tests:** `tests/unit/test_radeon_glwin.c`, with a fake GLOS, a model of the card, and the real `glwin.c`,
  `win_radeon.c`, `cp.c` and `vramres.c`. `test_glwin`, `test_winhooks` and `test_cplost` are unchanged in what they
  check.
- **Layout:** every touched object's `.text` keeps its size and its functions' offsets, against 324ae49 built with the
  same DJGPP flags: `device.c`, `context.c`, the r300 back end, `cp.c`, `glwin.c`, `win_radeon.c`, `radeon.c`,
  `chip.c`, `engine2d.c`, `r300tri.c`. `radeon_glwin.o` has no `.text`, `.data` or `.bss`; all of it is in the cold
  sections. Two first tries moved code and were reworked:
  - a test in `backend_later` that called `dgl_r300_wanted` changed `backend_for`'s code (32 bytes);
  - a conditional write of `tnl_on` reordered the r300 back end's functions.

## 4. GLOS's part, in order (GLOS's code)

| Step | What | GLOS's tests |
|---|---|---|
| G1 | `rg/vramres.c` into the HAL list; `rg_vram_measure` and `rg_vram_reserved` called for the desktop's card | host build, `hal-kernel-check` |
| G2 | One VRAM heap on every card (glwin-api §2), sized by `rg_vram_measure`, without the screen and every reserved range (LAYER and NO_TARGET both: neither is lent). The heap lies in one window the kernel maps (up to ~16-32 MB beside the screen, inside `DEV_MAX`), for the CPU's fills from a front block and the copy-out and back around sessions and mode sets. The LAYER ranges are mapped read-write into the claimant's view at their offsets from `base` (the PCIe GART table: DOS-GL's `cp.c` writes it there), and never copied | host test of the heap with the Radeon's ranges (X1650: 128 MB aperture; RV350: 64 MB) |
| G3 | `gpu.c` off `mga_card()`: a per-card description (vendor, device, revision, BAR 0, BAR 2 and its size from PCI: 32 KB R300/R400, 64 KB R500, `rg_vram_measure`); `gpu_app_open`, `gpu_app_lock`, `gpu_fault`, `gpu_guards` and the views from it. Registers mapped only while the lock is held, as now | Loop A Matrox: `loopa-glwin` both paths, APITEST present (the Matrox path must not move) |
| G4 | The handover on a Radeon: `rg_engine_settle(0x1002, ...)` for every take from a claimant (session, mode set, machine, kill, release, present limit), never the drain | host test of the handover's choice |
| G5 | A Radeon `present_card` (up/desk: a 16- or 32-bit linear desktop on a Radeon the HAL knows; surface `d.phys - BAR0`; taken: a count of mode sets and sessions; block/ptr from G2; vendor 0x1002; regs_bytes BAR 2's); GPUWIN from it; `engine` OWNED for 0x1002; the bus master bit on at the claim | `pstate` host tests; APITEST present's checks for a vendor other than the Matrox's (host) |
| G6 | rgdesk's lend (a count, `rgdesk_lend(1/0)`): rgdesk down at the claim and up only after the claim's settle; mode sets and session ends leave it down while a claim is held; `ext_own` during the claim. Apart from W2: `app_turn` (a window's own mode) calls `rgdesk_down` and `rgdesk_up` | Loop A s3/ViRGE desktop (rgdesk unchanged without a claim) |
| G7 | Docs: glwin-api §1-§3 and §10 (rgdesk now exists; the owned rule extends to it), API minor bumped for the record (DOS-GL tests GPUWIN and DRAW_GPU's answer by value, not the minor) | |

No new structure or call is needed: DRAW_GPU's 2.28/2.30 fields carry the Radeon (`regs2` stays 0). Machines stay out
(system-VM apps only, until N6g.6c).

## 5. The bench run (athlon64's X1650 Pro first, then t42pro's RV350), on the owner's word

**What it needs:**

- a GLOS kernel from G1-G6 (kernel-only swap, then restore by `glos reboot`);
- DOS-GL `glwin2`'s libGL, with the conformance programs and games relinked (FW1, GLQuake, Echoes);
- `bench_glwin.py`.

**Exits:**

1. **Picture:** windowed conformance equals full-screen frames at 16 and 32 bits (`bench_glwin.py`).
2. **Games:** FW1, GLQuake and Echoes windowed.
3. **Speed:** at least 80% of full screen, or the reason written down.
4. **Desktop interaction:** a window drag, cover and minimise over the GL window.
5. **Session switch:** mid-run and back, with one bad frame at most and the ring renewed (`DGL-GLWIN` and
   `DGL-RADEON` lines).
6. **Kill:** mid-frame, followed by the settle, then the desktop drawn by rgdesk again.
7. **Layout:** a full-screen A/B against main (`device.c`'s and the cold files' layout), alternating runs, 2 each.

**First, read-only:**

- a VRAM read-back check of the lent blocks and the GART page (the plan's W2-W6 risk);
- `GLOS-GPU gpuwin app=` with `engine=owned` in the log.

## 6. Agreed with GLOS (2026-12-18, relayed by the coordinator)

- **The engine owner, rules 1-4 of §2:** as written. Every take from a claimant settles and never drains; `lost`
  moves; the registers stay unmapped until the lock is the app's again; at the claim's end the settle, then the
  blocks freed, then rgdesk up.
- **G1-G7:** in this order. GLOS fixes `app_turn`'s gap with G6. Machines stay out. The API minor for the record will
  be 2.41 or later (2.39 is NEAR_PORT, 2.40 "May we end?").
- **The heap's window:** up to 32 MB of the kernel's device space (`DEV_BASE`, 40 MB; free on a Radeon PC but for
  the registers' 64 KB and a few NIC and HDA pages), mapped at the claim; G2 logs its size. The heap is the smaller of
  that window and the measured VRAM after the screen and every reserved range. 640x480x32's 3.7 MB plus a 16 MB
  texture heap fits. The LAYER ranges go into the claimant's view only, never into the kernel's window.
- **The lend:** a lend count in rgdesk (`rgdesk_lend(1/0)`, G6), so that the mode-set and session-end paths, which
  call `rgdesk_up` themselves, stay down while a claim holds the card.
- **The present limit:** `PSTATE_LIMIT` 100 ms (past it `GLOS-GPU present-limit` ends the app); DOS-GL's drain before
  BEGIN and the copies and a fence of at most 50 ms inside it fit.
- **The screen's pitch:** G5. After the VBE mode set, when the attached module's `pitch_ok` refuses the BIOS's
  pitch, GLOS asks 4F06 BL=02h for the next multiple of 64 bytes (2816 at 1400x1050x16), reads BX back and asks
  `pitch_ok` again. If the BIOS refuses, the desktop stays CPU-drawn and DOS-GL's window is the software one. This
  also gives t42pro's desktop the Radeon module at 1400x1050.
- **Timing:** GLOS's side comes after its gate of 2026-12-18 (pm2desk, with rgdesk's radeon module, the base for G5
  and G6) and its end-session kernel half. The bench waits for the owner's word: athlon64 is with DOS-Ports, and
  t42pro needs the owner's OK.

## 7. The first bench run (athlon64's X1650 Pro, 2026-12-19) and its fixes (branch `w2fix`)

Exit 1 passed: conformance in a window 88/88 at 16 and 32 bits, frames identical to full screen; 198 claims, all
settled at exit. Two faults (logs: /srv/bulk/w2-bench/).

### 7.1 The SDL programs got the software window, silently

PrBoom 8.8 fps windowed against 175 full screen, FW1 27 against 165, Echoes 8.5 against 213, each "DOS-GL on
Software", with no `GLOS-GPU gpuwin` and no DGL-WARN line. GLQuake had the Radeon's present path.

- **Cause:** the pre-flight's first step (`w_window_ok`) found the card with `radeon_find`: PCI configuration reads
  through CF8h and CFCh. An app reaches no port: GLOS traps every IN and OUT of an app and answers a port it doesn't
  model with FFh (GLOS's `kernel/app/dev.c`). SDL's GLOS driver makes the program an app at its video start, before
  `dglInit` (`GLOS_BecomeApp`); GLQuake becomes one only at `glwin.c`'s own CORE_INIT, after the scan. So in an SDL
  program the scan found nothing and `w_window_ok` returned 0 before its pre-flight began: no DRAW_GPU, so no claim,
  and no refusal to report. `rg_window_device` went on to the memory device. (The `GLOS-APP refuse why=already` line
  in those logs is the software window's own CORE_INIT, `mem.c`'s, not the pre-flight's.)
- **Fix (`radeon_glwin.c`, cold):** the Radeon is looked for in GLOS's own list of PCI functions (SYS STAT,
  `GLOS_STAT_PCI`: any program may ask it, app or not, and no port is touched). The PCIe GART comes from the ID, as §3
  planned: every R300-family chip the layer knows is PCI Express except the AGP RV350s. `radeon_find` is used only when
  GLOS gives no list. Two silent fall-backs now print a DGL-WARN line, once: neither way finds a card while GLOS offers
  GPUWIN; DGL_GLWIN asks for the software window on a Radeon's desktop. The DGL-WARN line for a refusal after the
  pre-flight is unchanged.
- **Host test:** `test_radeon_glwin`'s SDL order: the program made an app first (the fake GLOS's ports now read
  nothing for an app, and its CORE_INIT answers "already"), then `window_ok` twice as `dgl_glos_want` and `dglInit`
  ask, the open and a swap. It fails against the old pre-flight (22 checks) and passes with the fix.

### 7.2 32-bit speed in a window: 52% of full screen

GLQuake demo1 at 640x480: 137 fps windowed against 266 full screen on the 800x600x32 desktop; 370 against 387 (96%)
at 16 bits.

- **What the order is:** on the R500, full screen drains every frame too: `async_swap` is off on the R500, so
  `swap_buffers` waits for the frame in both cases. The window adds the present after the drain: a second sync (the
  engine is already idle), BEGIN, the copies, the fence, and END. The fence before END can't be moved: after END GLOS
  may draw over the window (a moved window, the pointer), so a copy still in flight would break "GLOS writes no screen
  pixels during a present". With one in-order ring there's no ordering that keeps the copies' wait off the CPU, so the
  ordering isn't where 3.5 ms a frame goes.
- **Measured from DGL_STATS (diag32-win/full):** the drain is ~0.35 ms a frame in both. With the same CPU work, the
  window's 7.06 ms a frame comes to ~1.5 ms more of the CPU waiting for room in the ring inside the frame, plus ~1.5 ms
  for the present. At 16 bits the whole difference is 0.12 ms. Full screen itself costs 1.18 ms more a frame at
  32 bits than at 16, nearly all of it ring waits. The 32-bit work in each frame is done by the 2D engine (the Z24S8
  depth clear, a masked fill) and so is the window's copy. The likely cost is the 2D engine's 32-bit path, which the
  16-bit window doesn't use.
- **Fix (`win_radeon.c`, cold):** a 32-bit present is copied as pairs of 16-bit pixels: the same bytes (a SRCCOPY
  between surfaces of one data type moves bits unchanged), with x and the width doubled and the pitches unchanged.
  The frames stay exact. A rectangle whose doubled x would pass the scissors' 8191 uses the 32-bit copy.
  `DGL_RADEON_COPY32=1` gives the old copy for the A/B.
- **Instrumentation (cold) to prove it:**
  - The DGL-GLWIN open line (block offsets) and close lines are always printed, each line shorter than the 160
    characters at which GLOS splits an app's lines.
  - A new close line gives microseconds a present: drain, BEGIN, copies, fence, END, the longest, the total.
  - The window's `rg_stats.present_us`, so DGL_STATS's present_ms shows the presents' time each second.
  - A `DGL-RADEON window:` line at close gives the CPU's ring waits.
- **Owed (athlon64):** the SDL games windowed with a relinked kit (the claim, `DGL-GLWIN ... engine=owned`, the
  Radeon as GL_RENDERER); GLQuake at 32 bits windowed, pairs against `DGL_RADEON_COPY32=1`, alternating, 2 each,
  `DGL_STATS=1` (the present's times and the ring waits); conformance in a window at 16 and 32 bits again (the pairs'
  frames exact). If the pairs don't move the copies' time, the next suspect is where GLOS lends the blocks (top-down
  from 32 MB): full screen with `DGL_RADEON_VRAM=28-128` puts its buffers there.

### 7.3 GLOS's take, made cooperative and without the copy (agreed with GLOS, 2026-12-19)

A take that stopped a live ring left the RV530's GA stuck past any reset, twice on athlon64. GLOS now waits up to 1 s
for `quiet` before it takes, and copies none of the claimant's blocks: after `lost`, the blocks keep their offsets but
their contents are undefined.

- **`quiet`, audited.** The Radeon window sets it only with the ring fetched to the last dword given and the engine
  idle: at the swap's end, after the present's fence, checked (`quiet_if_idle`). The read-back (`w_read`) no longer sets
  it: a take there would leave the blocks undefined. Three places can still leave `quiet` at 1 with ring work in
  flight, and none of them can be fixed in cold code:
  - after the swap, the r300 back end's drawing of the next frame goes into the ring without looking at the lock (the
    plan's "Rejected" choice: no `DGL_GPU_ENTER` in its hot code), so `quiet` stays 1 until the next look (the next
    swap's drain, or a device entry);
  - `glTexImage2D` and `glTexSubImage2D` set `quiet` at their start (`texture.c`) in the middle of a frame;
  - `context.c`'s `opened` sets it right after `install` has queued the 3D state.

  So `quiet` is a hint, not a promise. The safety net is the settle's own test: `rg/settle.c`'s Radeon idle test now
  also requires, with the CP on, the ring fetched to its write index (RPTR = WPTR within the ring's size from
  RB_BUFSZ). Before, an engine idle between packets with dwords still in the ring counted as idle, and the CP was
  stopped with work given: a live ring stopped. GLOS unmaps the registers before the settle, so the program can't extend
  the ring while the settle waits for it (100 ms, then the family's reset). `rg_engine_drain` uses the same test.
- **No copy:** a renew no longer presents the old front. The swap after it presents nothing; the frame drawn across the
  take is dropped and the next one presented. `rg_radeon_glwin_blocks_lost` says once that a renew happened, and the r300
  back end's `cp_lost_resync` then gives up the levels a framebuffer object drew and its renderbuffers' drawing, without
  reading them back: GL's own copies stand. It says so in a DGL-WARN line once a run ("render-to-texture results lost at
  a GLOS session switch"). The depth and back buffers need nothing: the take comes at a quiet point, between frames.
- **Host tests:**
  - `test_radeon_glwin`: a take with the blocks scribbled, no present after the renew, the next frame presented,
    `quiet` left 0 with the engine busy, no `quiet` during a read-back, and the blocks-lost answer once.
  - `test_vramres`: the settle with dwords left in the ring waits for the fetch, then stops the CP; the old settle.c
    fails that case.
  - The back end's drop itself is reviewed, not host-tested: no host test links the r300 back end.
- **The take at GLOS's safe point (proposed to GLOS, 2026-12-19):** GLOS takes a Radeon claimant's engine only inside
  its PRESENT_END, which comes after the fence every frame whatever BEGIN said, and gives it back before END returns,
  with `lost` moved. The swap looks at the lock as soon as END returns (`after_end`), and so does the open after its
  first present. A take there is therefore resynchronised before the next frame's first ring write: the ring is made
  new and blocks_lost is set. No swap is skipped for it, since nothing was drawn across the take, and the old front is
  never presented. `test_radeon_glwin`'s fake GLOS takes inside END: in a presented frame, after a refused BEGIN, and at
  the open. Without the look, those cases fail 21 checks. The quiet rules and the settle's ring test stay for GLOS's
  fallback path.

### 7.4 athlon64 with the fixes (2026-12-19 evening, GLOS w2 fe9bf561, kit /srv/bulk/glwin-games/w2fix from 1fc63b9)

At 16 bits, on the 800x600x16 desktop (fps, two runs each, windowed against full screen):

| Program | Window | Full screen | Ratio | Before (window) |
|---|---|---|---|---|
| GLQuake demo1 | 370.4, 370.4 | 388.0, 387.8 | 95.5% | 370 |
| PrBoom | 211.2, 215.2 | 174.6, 176.0 | 121% | 8.8 |
| FW1 | 161.7, 161.7 | 164.7, 164.7 | 98% | 27 |
| Echoes | 213.9, 214.2 | 214.5, 214.6 | 99.8% | 8.5 |

Every window was the Radeon's own, owned, with its ring (`GLOS-GPU gpuwin`, "DOS-GL on ATI Radeon X1650 Pro (RV530)").
A present costs about 0.11 ms (drain 2 µs, BEGIN 7-15, copies 2-4, fence 100, END 2-4).

At 32 bits, GLQuake gets 136.8 and 136.3 fps with the pairs against 136.1 and 136.2 with `DGL_RADEON_COPY32=1`, and
259.6 and 259.5 full screen. The cause isn't DOS-GL's copy: **GLOS refuses every BEGIN on the 32-bit desktop**
(presents=0, refused=971 a run; in the conformance windows, 1 present against 3971 refusals over 92 windows at 32 bits,
against 10574 presents and 20 refusals over 96 windows at 16 bits). So no copy runs, and GLOS fills the window from the
front block itself each frame. The program's ring waits grow meanwhile, from 1.6 ms a frame full screen to 3.0 ms
windowed. 7.2's reading (the 2D engine's 32-bit path) was wrong: the 1.5 ms "present" was GLOS's fill around it.
Which of present_begin's refusals holds at 32 bits is GLOS's to find (none is logged): `!gpu_app_holds`,
`users || wanted || gpu_kernel_waiting()`, a failed `desk_trylock`, or the later `!gpu_app_engine || pstate_begin`.
The pairs copy is kept: frames stay exact, it ran only once on silicon, and it is still to be measured once BEGIN
succeeds at 32 bits.

Conformance in a window (bench_glwin.py, desktops 800x600x16 and 800x600x32): PASS, 88 claims each, all owned and
on the ring, none in the software window; 123 and 127 frames identical to full screen. No settle, watchdog, hang or
stuck-card line all session. GLOS's take-in-END wasn't exercised: no takes were made (the coordinator's rule while
GLOS fixes its race).

### 7.5 Whole packets to the ring (after GLOS w2 4dc4e4a5's session switch 7a, 2026-12-19)

Switch 7a (a late take) stuck the X1650 again: `take app=2 at=late`, ten drains run out, `RBBM_STATUS` 94000140, no
reset clearing it. The ring's only writer that split a packet across calls was engine2d.c's host-data upload
(`radeon_upload`: GLQuake's lightmaps through the stream since 12-18), whose head could reach the chip alone; a take or
a kill there left the command processor inside the packet for good. Each packet now goes in one cold call
(`radeon_cp_out_parts`), the hot layout unchanged; every other writer already wrote whole packets. The audit, the
rule, the layout and the host test (`test_cppacket`): docs/radeon.md, "Whole packets". On silicon: the kit
/srv/bulk/glwin-games/w2fix2 (with a full-screen GLQuake A/B, `ab/`), waiting for GLOS's next diagnostics build.

### 7.6 Whole units at the upload ports (after the w2fix2 kit's extra switch 7a, 2026-12-19)

On GLOS w2 31ec3865 with w2fix2, switches 7a, 7b and 8 passed; an extra 7a stuck the X1650 again (a late take,
TEXCUBE frozen mid-frame: `RBBM_STATUS` 10000140 as GLOS's wait began, 94000140 after ten drains). With packets whole,
the cause was r300tri.c feeding the GA's and the VAP's upload ports (the R500's fragment program and constants, the
vertex programs and their constants) one packet a dword, so part of an instruction could reach the chip. Each unit now
reaches the ring whole (`radeon_out_unit`); the R100's and R200's TCL ports already went whole. The hot layout and
every program's `.data` stay as in w2fix2. docs/radeon.md, "Whole units at the upload ports". On silicon: the kit
/srv/bulk/glwin-games/w2fix3 (with the full-screen GLQuake A/B, `ab/`).

