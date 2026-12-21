# The SiS 6326

*The `sis` family since the owner's rename of 2026-12-15 (`sis6326` before it; `docs/families.md`). The names below are those of their time; where a person types an old one (`DGL_DEVICE`, a card class) it still works.*

The P3 bench has had a SiS 6326 since 2026-12-10, in place of the Radeon 9200, and it is now that PC's only display
card. It is an 8 MB PCI board (the owner's word). GLOS's `PCI` reads it as 1039:6326 rev 0b at 00:0e.0, with no IRQ
and BARs df000000 / dfff0000 / io dc00. GLOS leaves the card to DOS (`keeper=dos`) and runs its desktop through VBE.

The plan (the SiS 6326 and Permedia 2 plan, 2026-12-11) runs from SI0 to SI6:

- **SI0:** a read-only probe (this page's first section).
- **SI1:** a register layer of its own (`hal/src/sis`, `libsis.a`) and 2D, with the 8 MB window's aliasing
  tests.
- **SI2:** 3D by register writes.
- **SI3:** the device on `rg_device`.
- **SI4:** DOS-GL's back end.
- **SI5:** Glide's back end.
- **SI6:** speed, these docs, the merge tier and the owner's word.

No emulator models the chip (the pinned 86Box has no 6326), so every behaviour is measured on the card.

The research notes, from MIT sources only, are in `~/bench-archive/sis6326-src/` (`notes/sis6326.md`, with a source
line for each fact). The sources:

- Utah-GLX's sis6326 driver: the one complete 3D driver, textures included.
- xf86-video-sis 0.12.0: the "old series" 2D, the unlock, the memory size and the revisions.
- XFree86 3.3.6's SVGA server, which Utah-GLX ran under.
- Mesa 7.11.2's 6326 path, which is switched off and wrong (notes §6.2).

SiS's data sheet (revisions Ax/Bx) is there as a private reference, for facts only.

## SI0: SISPROBE

`SISPROBE` (`tests/sis/sisprobe.c`) does §9's read-only list and §11's 8 MB reads. Its name is not the plan's
`SPROBE`, which is already the Savage4's.

- **Writes:** only these.
  - The VGA index ports: 3C4, the CRTC's (3D4, or 3B4 by MISC bit 0) and, when BAR2 is probed, BAR2 + 44h/54h.
  - The extension unlocks SR05 = 86h and CR80 = 86h, each only if it reads locked. They are put back as X.Org's
    `sisRestoreExtRegisterLock` does (00h unless it read A1h), CR80 first, each read back, with both index ports as
    found.
  - Nothing is written to the MMIO window, the frame buffer, PCI configuration or any other register. The MMIO window
    is not switched on.
- **What it reads, in order:**
  - **PCI:** configuration 00h-3Fh as read (no BAR sizing), the revision named by X.Org's table, the subsystem, the
    BARs (BAR0's alignment as an upper bound on its size), the interrupt pin and any capability list.
  - **The video BIOS:** its name, and the mode in force (the BIOS data area and VBE 4F03).
  - **The registers:** SR05 and CR80 raw (CR80 also as read before SR05's unlock). Then, unlocked: SR00-SR3F,
    CR00-CR26, CR80-CRBF, MISC (3CC) and the input status registers (3C2, 3DA).
  - **The scanline counter:** 16 samples about 1.3 ms apart (CR20 latches it; CR1B/CR1C/CR1D read it), with 3DA's
    retrace bit. The test `scanline` passes when the counter moves.
  - **BAR2:** whether it is the relocated VGA I/O. This step needs X.Org's offsets at +40h-5Fh, and the data sheet
    gives BAR2 as 16 bytes for the VMI port, so it runs only if nothing else claims those ports:
    - the BAR is I/O and I/O decoding is on;
    - SR33 D5 (relocated decoding off) is clear;
    - no other PCI function's I/O BAR, and no bridge's I/O window on the chip's bus, lies in BAR2 + 00h-7Fh.
    - The check itself: SR05 through +44h/45h against 3C4/3C5. If that matches, it compares all of SR00-3F and
      CR00-26 (through +54h/55h, the counters excepted) and reads CR80, MISC (+4Ch) and the input status (+5Ah)
      there.
  - **Decoded from those readings:**
    - the memory size (SR0C, X.Org's table, 8 MB when SR0C & 16h = 16h);
    - the DRAM type and speed straps (SR0E, SR23, SR33);
    - MCLK and the selected VCLK bank (SR28/29, SR2A/2B, SR13, SR38[1:0], MISC[3:2]);
    - the windows (SR06; SR0B's MMIO select; SR20/21's base, size and D7 against BAR0);
    - the queue (SR27, SR2C, SR3C, SR34, SR3D-SR3F);
    - SR39's 3D enable;
    - the straps (SR0D's AGP bits, SR0E's INTA# against the PCI pin);
    - the cursor (SR38, SR1A-SR1E);
    - the pitch (CR13 | SR0A) and display start (CR0C/0D | SR27). When a VBE mode is in force, the pitch is compared
      with that mode's bytes per line.
  - **VBE:** 4F00 (version, TotalMemory, capabilities, the OEM strings) and 4F01 for every listed mode. For each:
    resolution, bits, memory model, attributes, bytes per line, PhysBasePtr, the colour masks and the pages. There is
    no mode set.
  - **The 8 MB line:** §11's questions together (SR0C, SR21, SR2C, SR38, SR3D-3F, VBE TotalMemory, BAR0, each distinct
    PhysBasePtr).
  - **Last, the MMIO window:** read only if the BIOS left it at BAR1 (SR0B D[6:5] = 11).
    - The 2D engine's registers 8280h-832Bh as dwords, and the two words X.Org reads (the queue status at 82A8h; the
      command word at 82AAh, whose bit 14 is busy and bit 15 the queue empty).
    - Then the 3D registers: TSTATUS (89FCh) first, then the documented 8800h-885Fh, 89F8h, 8A00h-8AD3h and
      8B00h-8B7Fh. Each step is announced before it runs, so a hang names its step.
    - The reserved stretches 8860h-89F7h and 8AD4h-8AFFh are not read (TEND at 8AFFh is a dummy byte register),
      although Utah-GLX's start-up dump read them.
    - `SISPROBE no3d` reads none of the 3D registers.
- **Output:** HX lines on COM1 and on the screen in a text mode, also appended to `C:\OUT\SISPROBE.TXT` (or
  `HX_OUT`'s directory; a caller's `HX_LOGFILE` wins). The lines are `SISPROBE-*`; the tests are `pci`, `unlock`,
  `restore`, `scanline` and `vbe`.

**Results, the P3 (2026-12-11, `SISPROBE` 98a6a52, GLOS API 2.19, text mode):** every test passed, SR05 and CR80
found locked (21h) and put back so.

| What | Read |
|---|---|
| Identity | `1039:6326` rev 0Bh (the table's H0, the AGP revision, on a PCI board), subsystem 1039:6326, class 030000 |
| BARs | BAR0 `df000000` (prefetchable, aligned to 16 MB), BAR1 `dfff0000` (MMIO), BAR2 I/O `dc00`, ROM `dffe0000`; no interrupt pin |
| Memory | SR0C = 56h: X.Org's code 7, **8 MB on 64 bits** (D4 set, D[2:1] = 11); SR0E = 33h SDRAM/SGRAM, SR33 = 83h SGRAM, CAS 3 |
| VBE | 2.0, **4096 KB** (the 8 MB board reported as 4 MB, as §11 expected), 44 modes, the linear frame buffer at `df000000` |
| Clocks | MCLK 75.2 MHz (SR28/29); VCLK bank 0 selected, 28.3 MHz in text mode |
| Windows | SR0B = 04h: **MMIO off** (D[6:5] = 0); SR06 = 00h (no linear window in text mode); SR21 = 00h (D7 clear: no 8 MB window) |
| Queues | SR27 = 00h (the Turbo Queue off), SR2C = 00h, SR3C = 00h; SR3D-3F = 22h 00h 08h |
| Scanline | the vertical counter moving and wrapping |

MMIO was off as the BIOS left it, so no 2D, TSTATUS or 3D register was read: SI1 turns it on (SR0B D[6:5] = 3,
BAR1) and reads them then. The owner reads the RAM chips on the board, for §11's size question.

## SI1: the layer and 2D (built 2026-12-11; results follow after the bench runs)

### The layer (`hal/src/sis`, `hal/include/sis`, `libsis.a`)

- **chip.c:**
  - finds the 6326 on PCI (buses 0-7) and maps BAR1 (64 KB) and BAR0. BAR0 is mapped as 8 MB when SR0C says 8 MB
    and no other PCI function's BAR or ROM, and no bridge's window, lies in BAR0 + 4-8 MB; otherwise the low 4 MB.
    The scan doesn't size BARs, so a BAR claims from its base.
  - opens SR05 (86h) for the session and reads SR00-3F as found;
  - turns on the MMIO window at BAR1 (SR0B D[6:5] = 3, X.Org's value) and the engine's registers (SR27 D6).
- **Modes through VBE:** 4F02 with the linear frame buffer bit, the pitch from 4F01, 8, 15 and 16 bits. 15 bits means
  16 with five green bits. There are no 24- or 32-bit modes: the engine has no 32-bit 2D. After each set the layer
  puts its registers back:
  - SR05, the MMIO window, SR27 D6, and the logical width SR27[5:4] (X.Org's rule: 1024, 2048 or 4096 bytes, else
    "invalid", since only clipping and lines need it);
  - the linear window checked against BAR0 (SR06 D7, SR20, SR21), written X.Org's way only where the BIOS left it
    otherwise;
  - the 8 MB window, if it was open;
  - the Turbo Queue.
- **The display:**
  - **The start:** CR0D, CR0C and SR27[3:0] in dwords, as X.Org's AdjustFrame writes them (CR11's protect bit cleared
    around them). That is 20 bits, so the shown buffer lies in the low 4 MB.
  - **The fast page flip:** the data sheet's SR2F D4 with SR30-32, latched at SR32. No driver uses it, and its units
    are taken as dwords.
  - **The pitch:** CR13 and SR0A[7:4], in 8 bytes.
- **The 8 MB window:** `sis_window_8mb` writes SR21 = base bits | 80h, X.Org's value for 8192 KB. The data sheet calls
  D7 reserved. `sis_open_upper` sets it and checks one dword and its twin 4 MB up, and puts it back unless they are
  distinct memory.
- **queue.c:**
  - **The Turbo Queue:** SR2C = 126 (4 MB − 64 KB in 32 KB units; X.Org's `(KB − 64)/32` doesn't fit SR2C's seven
    bits for 8 MB), SR3C[1:0] = 0 (all 2D), SR3D D7 cleared on X.Org's list of revisions (0Bh is on it; SR3D read
    22h, so the write changes nothing), then SR27 D7.
  - **Idleness:** 82AA's D14 (command 1 D6: the engine busy or the hardware queue not empty) and 8284's D31 (enhanced
    expansion busy), each read twice in a row.
  - **Waits:** each is bounded at 0.5 s. If one runs out, the layer stops (`sis_dead`): no more engine register writes
    or waits, and the wait's name and 82AA are kept for the log.
  - **Commands:** issued in X.Org's order: 8280, 8284, 8288, 828C, 8290, 8294 as dwords, then the command word as one
    16-bit write at 82AA, then a read of 82A8. Nothing writes 82A8 as a dword, which would write the queue's head
    index.
  - **Waiting before commands:** by default the layer waits for idle before every command (X.Org's way), so a write
    never meets a full queue. SISTWOD `queued` leaves that wait out while the Turbo Queue is on.
- **engine2d.c:** the ViRGE layer's calls' meaning (`virge.h`): target, clip, fill, copy, copy_from, mono and image.
  - **Clip:** applied exactly in software before anything is sent. The engine's own clip needs SR27's logical width,
    and X.Org and XFree86 3.3.6 read its inside/outside bit (82AA D7) opposite ways.
  - **Byte rectangles:** every command is one. Widths go in bytes less one and heights in rows less one (X.Org's
    reading, against Utah-GLX's width without the −1).
  - **Fills:** the background colour as the source, both ROPs CCh.
  - **Copies:** from video memory, with the direction chosen for overlaps. Going left starts at the row's last byte
    (X.Org's SiSCopy); going up starts at the last row.
  - **Mono:** each band of rows is realigned and padded to dwords in the staging area (3E0000h, 64 KB), then drawn by
    one enhanced colour expansion. That uses X.Org's CTSCE flags: source FG under ROP CCh for set bits, and pattern BG
    under ROP F0h (opaque) or AAh (transparent) for clear bits, leftmost pixel in bit 7.
  - **Images:** bands of rows in the staging area, each blitted from there.
  - **Draining:** the CPU waits for idle before rewriting the staging area, and reads back its last dword so the
    chip's write buffer drains before the engine reads.
  - **Unused:** the CPU-driven source (command 0 source 11), whose data port isn't documented.
- **cursor.c:**
  - **The image:** 64 × 64, 16 bytes a row, four pixels a byte with the leftmost in bits 7:6. Each pixel's high bit
    is AND (see-through) and its low bit XOR (colour 1). XFree86 3.3.6 writes these bytes explicitly, and X.Org's
    flags (nibble-swapped interleave-1, inverted mask) give the same.
  - **Its place:** SR38[7:4] are address bits 21:18 and SR1E[7:4] the pattern. XFree86 3.3.6 put the image at the last
    16 KB with pattern 0, and X.Org at the last KB with pattern 15. Both fit "the pattern's KB in the last 16 KB of the
    256 KB SR38 names", so the layer's image is at 3FFC00h (SR38[7:4] = F, pattern F).
  - **Colours:** SR14-19, six bits a gun at any depth.
  - **Position:** SR1A-1F with the presets SR1C/SR1F for a cursor off the top or left; on and off by SR06 D6.
- **Video memory, low 4 MB:**

  | Range | Use |
  |---|---|
  | 0-3DFFFFh | the caller's |
  | 3E0000h, 64 KB | staging |
  | 3F0000h, 32 KB | the Turbo Queue |
  | 3FFC00h, 1 KB | the cursor |
- **Put back by `sis_unmap`:**
  - the engine idled, the queue off, the BIOS's text mode if the layer set a graphics mode;
  - SR27, SR2C, SR3C, SR3D, SR0B, SR20, SR21, SR06, SR0A, SR14-1F, SR38, SR2F and SR30-32 as found, read back;
  - then SR05 as found (X.Org's rule).

  Each probe's test `restore` reports the read-back.
- **The §9 unknowns as switches** (`sis_2d_quirks`), so a probe can try the other reading without a rebuild:
  - `SIS_Q_WIDTH_FULL`: the width as the count;
  - `SIS_Q_XNEG_PIXEL`: going left from the last pixel's first byte;
  - `SIS_Q_MONO_ROWS`: one expansion a row, X.Org's CTSCE form;
  - `SIS_Q_QUEUED`.
- **Host test** (`tests/unit/test_sis6326.c`): runs the layer against a model of the engine as the sources describe
  it. It does SISTWOD's random cases at one and two bytes a pixel against `sw2d.c`, and checks the discipline:
  - no register written while the engine reads busy;
  - no dword write to 82A8 or 82AA;
  - every general register written for each command;
  - nothing drawn into the layer's area.

  It also checks the cursor's bytes and registers and the queue's set-up. This checks the layer against the sources'
  reading, not the chip.

### The probes

Each probe:

- writes HX lines on COM1 and in `<HX_OUT or C:\OUT>\<NAME>.TXT`;
- logs `<NAME>-STEP n` before each step, so a hang names its step;
- logs the registers as found (`<NAME>-FOUND`) and the engine's idle reading with MMIO on (`<NAME>-ENGINE`);
- ends with the tests `engine` (never stuck) and `restore`.

- **SISTWOD** (`SISTWOD [8] [15] [16] [ops=N] [notq] [queued] [wfull] [xnegpix] [mono1]`), STWOD's twin, at
  640x480 in 8, 15 and 16 bits:
  - **`extent`:** a 10 × 5 and a 1 × 1 fill on a cleared screen. It logs the rows and bytes written, which settles §9's
    "width −1 or not".
  - **`copy-{xinc,xdec}-{yinc,ydec}`:** one overlapping copy in each direction, each checked alone.
  - **The random cases:** `fill`, `copy` (with the whole screen a line and a column each way), `copy-from`, `mono`,
    `image` and `mixed`. They run on the screen and on two surfaces of other pitches (328 and 520 pixels): §4's
    question whether the pitch registers alone serve at a pitch other than the logical width. Each is compared byte for
    byte with `sw2d.c`.
  - **With `queued`:** `mixed-queued`, the same without the wait before each command (§9: registers written while
    busy, the queue covered by D6).
  - **At 15 bits:** `SISTWOD-BIT15` says whether a fill keeps bit 15.
  - **What it writes:** the engine draws in the first 1 MB; the CPU writes that and the staging area.
- **SISFLIP** (`SISFLIP [secs=N] [nofast]`), SFLIP's twin, watched. It shows two 640x480x16 buffers at 0 and 1 MB,
  flipped every frame, with the hidden one blacked for 8 ms then refilled. The phases:
  - blue: the CRTC's start, retrace then start;
  - green: the CRTC's start, start then retrace;
  - red and white: the fast page flip, both orders.

  A steady colour means the start is taken from the next frame; black flashes mean late; a wrong picture in red/white
  means other units.
- **SISCURS** (`SISCURS [secs=N]`), SCURSOR's twin, watched. Over grey bars an arrow with an inverted square circles
  for secs seconds; half way it turns to a red outline with a green fill; then it is held 3 s at −10,−20 (the presets).
  It shows the image's code order, what code 11 does, the place (SR38/SR1E) and the colours.
- **SIS8MB** (`SIS8MB [barsize] [nodisplay] [secs=N]`), §11's S1 list, with the Turbo Queue off throughout:
  1. **`bar0-size`** (only with `barsize`): BAR0 sized in text mode and again with D7 set (DPMI's interrupt flag off,
     memory decoding off around it), then put back and read back.
  2. **`before`:** in 640x480x16, what 4 MB above a written block reads before D7.
  3. **`window-low`:** with D7 set, 4 KB at 0, 1, 2, 3 MB and 4 MB − 64 KB written and read back.
  4. **`alias`:** 2 MB, then 6 MB.
  5. **`line`:** 4 MB ± 32 KB, with 0-32 KB checked unchanged.
  6. **`upper-4mb`:** the whole upper 4 MB with an address pattern.
  7. **Only if the upper 4 MB is distinct memory:**
     - `engine-dst-high`: a fill at 7 MB (lands at 3 MB = 22 bits; at 7 MB = bit 22 taken);
     - `engine-src-high`: a copy from 7 MB;
     - `engine-line`: a fill whose rows cross 4 MB;
     - **`display`** (watched): the start 240 rows under 4 MB, so the top half is blue, and the bottom half is green if
       the CRTC reads on past 4 MB, red if it wraps to 0.
  8. **Put back:** D7 off, then the layer's close.

### What the code assumes until the card says otherwise

- **2D:**
  - the width register is less one (X.Org);
  - going left starts at the row's last byte;
  - enhanced colour expansion takes many rows a command with its source pitch (X.Org used one row a command, and
    turned the code off for "drawing errors sometimes");
  - the pitch registers serve at any pitch;
  - busy is 82AA D14 or 8284 D31;
  - a read of the staging area drains the write buffer;
  - the engine takes 8/15/16 bits from the mode.
- **The cursor:** its address formula from the two drivers' places, and code 11 as inversion.
- **The fast page flip:** its units (dwords).
- **The windows:**
  - D7 as an 8 MB window with D[6:5] = 0;
  - the VBE mode set programs SR20/21 for BAR0 (checked, and written if not);
  - BAR0 + 4-8 MB is free on the P3's bus (checked at map).

### The first SISTWOD on the P3 (2026-12-11, 5ce0ac1)

The run finished cleanly (`engine` and `restore` passed) but drew nothing:

- **The MMIO window read all ones:** with MMIO on (SR0B = 64h, SR27 = 70h) in text mode, 82AA, 82A8 and 8284's D31
  all read ones.
- **No mode came back:** the mode search found no 640x480 mode at 8, 15 or 16 bits. SISPROBE, with the same BIOS
  and code, listed 44 (101h, 110h and 111h among them); it made its VBE calls with SR05 locked and MMIO off, as the
  BIOS leaves the chip.

**What changed after it:**

- **The layer's BIOS calls** (4F00, 4F01, 4F02 and mode 3) run with the BIOS's own state: the engine idled; SR05's
  lock, SR0B's MMIO bits and SR27 D[7:4] (queue, engine registers, logical width) as found for the call; the layer's put back after it.
- **`sis_vbe_diag`:** says why a search found what it did: 4F00's AX, the signature and version, the list's pointer
  and length, the 4F01 failures (the first one's mode and AX), and the modes dropped by attributes or by depth.
- **Before a mode is set** the layer neither waits on the engine nor drives it.
- **After a mode set,** a window that still reads ffff at 82AA and 82A8 stops the engine (`sis_dead`, "not
  decoding") rather than timing out.
- **The probes' new lines:**
  - `<NAME>-VBE` lists the modes before the layer opens the chip, and again after each mode search;
  - `<NAME>-ENGINE` gives 82AA, 82A8, 8280 and 8284 in text mode and after each mode set.
- **SISMMIO** (`SISMMIO [nolegacy] [gfx]`) is new and reads only. It reads the 2D registers 8280h-82ACh through each
  window SR0B D[6:5] can select, with SR27 D6 off and on:
  - as found; BAR1 (11); A000:8280 (01); B000:8280 (10);
  - each setting put back and read back before the next; nothing printed while a setting is in force (B000:8280
    lies in the text buffer);
  - BAR0's first dword with each.

  `gfx` then sets VBE mode 101h by the BIOS, logs the SR06/SR0B/SR20/SR21/SR27 it left, repeats the BAR1 settings,
  and goes back to mode 3. That shows whether the window decodes only in a graphics mode with the linear window on.
  It writes only SR05, SR0B D[6:5], SR27 D6 and, with `gfx`, the BIOS's mode sets.

### The second SISTWOD on the P3 (2026-12-11, 9c6fb88)

With the BIOS's own state for its calls, the run worked:

- **Modes:** the search listed 44 modes, 31 usable (6 without a linear frame buffer, 7 of other depths).
- **What the BIOS left after the mode sets:**
  - SR06 = 82h/86h/8Ah;
  - SR0B = 0Ch, the layer then setting 6Ch;
  - SR20 = E0h;
  - **SR21 = 9Bh:** the BIOS's VBE mode set itself sets D7 (X.Org's 8 MB value). SIS8MB's "before" step therefore
    sets the 4 MB value (base | 60h) itself first.
- **The MMIO window decodes after the mode set:** 82AA = 8009h; 82A8 = 0EC0h with the Turbo Queue on, X.Org's
  figure.
- **Passed at 8, 15 and 16 bits:** extent (width and height written less one, both confirmed), the four copy
  directions, fill, copy, copy-from, image and mixed. 674 commands; `engine` and `restore` passed. A 15-bit fill
  keeps bit 15.
- **Failed:** `mono-8` and `mono-16`, identically with `mono1`.
  - **The op:** replaying the run's random sequence on the host puts both failing pixels in the same operation, the
    case's 600 × 300 expansion. At 8 bits it is 600 wide, rows of 76 bytes (dword-padded); at 16 bits it is trimmed
    to 521, rows of 68. Each fails in its second row, at byte 28 of the row, a set bit drawn as a clear one.
  - **The pattern:** the second row's source starts 4 bytes past a qword boundary. At 15 bits the same operation is
    374 × 190 with rows of 48 bytes (qword multiples) and passes. Every other mono operation is at most 200 pixels
    wide (25 bytes) and passes too, in `mixed` as well.
  - **The rule:** an enhanced colour expansion's row that starts 4 bytes off a qword goes wrong from its 28th byte on.
    X.Org padded its CTSCE rows to dwords, which fits its "drawing errors sometimes".
- **The fix:** mono rows in the staging area are padded to qwords (`sis_mono_row_bytes`, `sis_mono_pad` = 8). The
  host model now requires each expansion's source row on a qword.
- **The check:** `SISTWOD monocases [pads=8,4]` draws 21 widths (1 to 636) × heights 1, 2 and 5, opaque and
  transparent, each alone, logging each case and its first wrong pixel. It runs at the layer's padding and again at
  X.Org's dwords, to see the rule hold or fail. `pad=N` sets the padding for the ordinary cases.
- **SISMMIO** read all ones in every setting, graphics mode included. Its graphics settings had SR27 = 00h/40h, where
  SISTWOD's window decodes with SR27 = F0h and SR06 = 82h. SISMMIO `gfx` now also tries SR27's upper nibble at 7, C
  and F, with SR2C = 7Eh for the two with the queue on.

### The third run: SI1's results (2026-12-11, 1a605fd)

- **SISTWOD** passes everything at 8, 15 and 16 bits, `mono` included.
  - **The run:** extent, the four copy directions, fill, copy, copy-from, mono, image and mixed; 674 commands;
    `engine` and `restore` passed.
  - **`monocases`:** padding 8 is 126 of 126 at each depth; padding 4 is 114 of 126.
  - **Where padding 4 fails:** exactly the twelve cases with rows of 28 bytes or more and more than one row (widths
    257, 521 and 600 × heights 2 and 5, opaque and transparent). Each first goes wrong in row 1 at byte 28 (bits 0-2),
    its source 4 bytes past a qword (3E0024h, 3E0044h, 3E004Ch). The qword rule holds; the layer pads to 8.
- **SIS8MB** (`nodisplay`): every test passed.
  - With the 4 MB window (SR21 = 7Bh) nothing answers above 4 MB: the CPU reads FFFFFFFFh.
  - With D7 (9Bh, what the BIOS's VBE mode set leaves) the low 4 MB is unchanged. The upper 4 MB is its own memory:
    no alias, the line crossed cleanly, all 4 MB written and read back.
  - **The 2D engine wraps at 22 bits:** a fill at 700000h lands at 300000h, a copy from 702000h reads 302000h, and a
    fill whose rows cross 4 MB continues at 0. So the 2D engine, the display and the cursor stay in the low 4 MB; the
    upper 4 MB is the CPU's (through D7) and, if SI2 shows it, the 3D engine's.
  - SR21 now reads 9Bh even in text mode, after a VBE mode set; SI0 found 00h straight after the boot.
- **SISMMIO `gfx`:** BAR0 and BAR1 decode only in a graphics mode (in text mode both read FFFFFFFFh: the window off,
  SR06 D7 clear).
  - **What opens BAR1:** in mode 101h it decodes once SR0B D[6:5] = 11 and SR27 D6 = 1. SR27 = 40h, 70h, C0h and F0h
    all read real values; SR27 D6 clear, or SR0B as the BIOS leaves it (0Ch), reads all ones.
  - **The idle values:** 82A8 = 0020h without the Turbo Queue and 0EC0h with it (X.Org's numbers); 82AA = 8032h
    (queue empty, idle).

## SI2: 3D by register writes (built 2026-12-11; results follow after the bench runs)

### The layer's 3D (`hal/src/sis/tri.c`, `tex.c`)

- **3D on:** `sis_3d_begin` sets SR39 D2 (put back at `sis_unmap`, read back). It splits the Turbo Queue for 3D as
  Utah-GLX did: SR3C = 3, 2D 4 KB / 3D 28 KB, with the queue off and on again around the change. While 3D is on,
  `sis_sync` also waits for TSTATUS D1 (the 3D engine idle and its queue empty).
- **A triangle** (Utah-GLX's `sis6326Triangle`):
  - **TPRIMSET (89F8h):** the triangle code; the top, middle and bottom slots by y (smallest y the top; ties keep
    the slots' order); the direction bit D7, set (right to left) when the middle vertex lies on or left of the
    top-bottom edge; Gouraud, or flat from wherever vertex c sorted; the fire on vertex c's ARGB (5 << 8).
  - **The vertex slots:** for each slot a, b, c, the FS (with fog or specular), Z, X, Y, U, V, W (with a texture)
    and ARGB, all floats but FS and ARGB. Vertex c's ARGB is the last write, and it fires the engine.
  - **TEND:** 8AFFh = FFh, a byte write.
  - **What the layer skips:** a triangle without area. Nothing is culled by winding; the chip has no culling.
- **Coordinates:** x and y are window pixels from the top left, as given plus `sis_3d_xy_bias` (0: Utah-GLX's;
  −0.5 Mesa's 6326 code's). Z is 0..1. W is 1/w, which Utah-GLX kept at most 1. U and V are normalised (plus
  `sis_3d_uv_bias` texels).
- **State, sent before the next triangle when it changed:**
  - **Enables (8A00):** Z test/write, alpha test, blend, fog, specular, dither; with a texture, TXMP, TXCACHE and
    LCH, and TXPP for perspective.
  - **Z (8A04/8A08):** Z16 with the test's code, pitch and base.
  - **Destination (8A14/8A18):** ROP COPY_PEN; 565, 555 or 8-bit format 00; pitch and base. The clip (8A30/8A34)
    covers 0..w−1 and 0..h−1, inclusive as Utah-GLX's.
  - **Blend (8A28):** destination 31:28, source 27:24 by the chip's codes: every GL 1.1 factor, plus SRC_ALPHA_SAT
    and the two "BOTH" ones.
  - **Alpha test (8A0C):** A8 format, the test's code and its reference; no alpha buffer.
  - **Fog (8A20):** mode 1, by the vertices' factors, with the fog colour.
  - **The texture:**
    - 8A38: the format, the wraps (wrap, mirror or clamp a side, without the border colour), TTXLV as max(log2 w,
      log2 h) as Utah-GLX wrote it, the filters, and TTXCHCL once after texels change;
    - 8A3C: REPLACE 0; MODULATE 2 << 26 | 2 << 24; DECAL 4 << 26 | 1 << 24;
    - the ten level bases (missing levels repeat the last), the pitch codes, the sizes (8A80), the border, and
      TTXCR = white (luminance texels take their colour from it).
- **The 3D queue:** every register write is counted against the room TSTATUS gives (D[27:16], in 8 bytes; one entry
  a write is assumed, the safe reading). Waits are bounded at 0.5 s, and one that runs out stops the engine
  (`sis_dead`). A 2D command zeroes the count, since the two engines share the queue.
- **Textures** (Utah-GLX's layout):
  - each level linear, levels one after another at 32-byte alignment, rows padded to a dword;
  - **the pitch control:** log2 of the row's dwords in bits 10:7. All of Utah-GLX's "trial and error" codes fit
    this: 16-bit 128 × (log2 w − 1), 8-bit 128 × (log2 w − 2);
  - texels are written by the CPU, through the 8 MB window above 4 MB.
  - **Formats:** RGB555/565, ARGB1555/4444/8888, L8, AL44 and AL88 (AL88 taken as A in the high byte).
- **Host tests:**
  - `test_sis6326tri` runs the layer against a model of the register interface, for 9,094 triangles: every order
    and winding, ties, flat tops and bottoms, thin ones, random ones. It checks:
    - the slots' values;
    - top, middle and bottom in y order;
    - the direction bit against the middle vertex's side of the long edge;
    - flat shading's position;
    - vertex c's ARGB as the last vertex write, TEND after it;
    - no write beyond the room TSTATUS last gave (random, often none);
    - the state registers, and the texture layout against Utah-GLX's pitch formulas.

    A flipped direction rule fails it, and so does one write too many.
  - `test_sisref` checks the probes' reference itself: a jittered mesh drawn additively touches every pixel once;
    texels come back one for one; wrap, mirror, clamp, the Z test, blending and fog compute what they should.

### The probes

The plan's STRI0 and STRI are the Savage4's names, so these are SISTRI0 and SISTRI. Both draw at 640x480 into the
screen. The Z buffer is at 5 MB and the textures at 6 MB (the upper 4 MB, through the 8 MB window), each with a
twin 4 MB down holding a sentinel. That is what tells whether the 3D engine reaches above 4 MB, where the 2D engine
wraps.

- **SISTRI0** (`SISTRI0 [xyb=F] [uvb=F] [prset] [notq] [nohigh] [no15] [no8]`):
  - **`3d-on`:** SR39, SR3C, SR27 and TSTATUS (room, idle) logged.
  - **`gouraud`:** one Gouraud triangle (red, green and blue corners at sixteenths of a pixel), no Z. It reports
    coverage against pixel centres at halves and at wholes (`SISTRI0-CENTRE`: which the chip samples, for SISTRI's
    `xyb`), and the colours within a 565 step of the plane through the vertices.
  - **`depth`:** three overlapping triangles at z 0.5, 0.25 and 0.75, LESS and written, Z at 5 MB. It reports which
    won where, and `SISTRI0-Z`: the Z16 the chip wrote for each z, against z × 65535 and z × 65536 (§9's Z scale).
  - **`z-high`:** the three Z values found at 5 MB, and the sentinel at 1 MB unchanged ("the 3D engine reads and
    writes Z above 4 MB"), or changed ("Z wrapped to the low 4 MB").
  - **`texture` and `tex-high`:** one triangle textured from a 64 × 64 RGB565 texture at 6 MB (REPLACE, NEAREST,
    0.6 texels a pixel), against OpenGL's sampling. Magenta pixels would mean the texels came from the twin at 2 MB.
  - **`dest-high`:** the Gouraud triangle drawn into a buffer at 7 MB, read back by the CPU; `SISTRI0-DEST` says
    whether the twin at 3 MB changed.
  - **`gouraud-15`:** in mode 110h with the 555 destination.
  - **`dest-8`:** in mode 101h with destination format 00 ("index or RGB 8bpp"). The data sheet gives no sub-codes
    for it, so this is informational: the pixels logged and counted against RGB332.
  - **The options:** `prset` turns on TenPRSET (8A00 D11, which neither driver sets) for a run where nothing draws;
    `nohigh` keeps Z and the texture in the low 4 MB.
- **SISTRI** (`SISTRI [n=N] [only=CASE] [xyb=F] [uvb=F] [zs=65535|65536] [k=MIN,MAX] [low] [15] [notq]`): VTRI's
  scenes against `tests/sis/sisref.c`, VTRI's OpenGL reference carried to the 6326's pipeline (environment,
  fog, alpha test, Z test, blend, then truncation to 565/555). Pixels within 2 of a Z or alpha decision are left
  out. The cases:
  - **Without textures:**
    - `random`, `mesh` (shared edges: every pixel once), `flat`, `zbuf`;
    - `zfunc-never` … `zfunc-always`;
    - `blend`, and fifteen `blend-S-D` factor pairs: every source and destination code at least once, DST_ALPHA
      taken as 1 for 565;
    - `atest-never` … `atest-always` (against 128);
    - `fog`: both directions of the factor tried, and the one that fits said (Direct3D's: 255 = no fog).
  - **Textured:** `tex-nearest`, `-linear`, `-persp`, `-persp-linear`, `-mip`, `-mip-linear`, `-trilinear`,
    `-modulate`, `-decal`, `-8888`, `-1555`, `-555`, `-l8`, `-al88`, `-mirror`, `-clamp`, `-nonsquare` (64 × 16),
    `-alpha` (blended by the texel's alpha) and `-fog`.
  - **Tolerances:** VTRI's. Coverage and colour each within a fraction of the drawn pixels (0.2 % to 8 %) at 1 to 3
    steps of 5 bits; the mip cases are looser, since the chip's level choice isn't known.
- **What a first run should show:**
  - `3d-on` with TSTATUS's room nonzero and D1 set;
  - SISTRI0's `gouraud` drawing, with one of the two centre counts near 0;
  - SISTRI0's `SISTRI0-Z` lines;
  - `z-high`, `tex-high` and `dest-high`, which answer the upper 4 MB question for each kind of access.

  SISTRI then runs with SISTRI0's `xyb` (and `zs`) if they differ from the defaults.
- **8 and 15 bits:**
  - **15 bits:** the 3D engine documents RGB555 as a destination, so SISTRI0's `gouraud-15` and `SISTRI 15` test it.
  - **8 bits:** the data sheet names format 00 without its encodings, so SISTRI0's `dest-8` only shows what the
    chip writes. DOS-GL's 8-bit isn't planned for this card unless that turns out to be RGB332.

### SI2's first runs on the P3 (2026-12-11, ab0cf0a)

**SISTRI0, and SISTRI `low xyb=-0.5`:**

- **Pixel centres are at whole numbers.** With `xyb=-0.5`, coverage is exact (0 pixels against OpenGL's half-pixel
  centres, 512 against wholes) and `gouraud`, `depth`, `gouraud-15` and `texture` pass. The layer's
  `sis_3d_xy_bias` is now −0.5 by default.
- **Z16 is z × 32768:** 0.5 wrote 4000h, 0.25 wrote 2000h, 0.75 wrote 5FFFh. SISTRI0's new `zrange` step says
  whether 1..2 reaches the upper half (16 bits by `sis_3d_zmul` 2) and whether 0.5 + 1/65536 is told apart from
  0.5.
- **The upper 4 MB:**
  - Z at 5 MB was written at 1 MB, and a destination at 7 MB was drawn at 3 MB: the 3D engine's Z and colour
    writes wrap at 4 MB, as the 2D engine's do.
  - Its texture reads don't wrap: the texture at 6 MB was used, with no magenta from the twin at 2 MB.
  - **So the layout is:** colour buffers and Z in the low 4 MB, textures above. The layer's notes say so, and
    SISTRI0's steps are now `z-wraps` and `dest-wraps`, which pass while the wraps happen.
- **Fog:** Direct3D's sense, where 255 means no fog.
- **8 bits:** destination format 00 isn't RGB332 (4,345 of 58,146 pixels within a step of it), so there is no
  8-bit 3D on this card.

**SISTRI `low xyb=-0.5`: 30 passed, 31 failed.** The causes, worked out from the logs and a host replay of SISTRI's
random sequence (each failing pixel's triangle and texture):

- **Blending:**
  - **Destination alpha reads as 0:** for a 565 destination with no alpha buffer, the chip's destination alpha is
    0. DST_ALPHA, ZERO came out black; ONE, DST_ALPHA gave the source alone; ONE, ONE_MINUS_DST_ALPHA and
    ONE_MINUS_DST_ALPHA, ONE added the destination whole; SRC_ALPHA_SATURATE gave As. OpenGL takes 1 for a buffer
    without alpha, so the layer now sends DST_ALPHA as ONE, ONE_MINUS_DST_ALPHA as ZERO and SRC_ALPHA_SATURATE as
    ZERO. `sis_3d_blend_raw` keeps the codes as given, and the reference then takes destination alpha as 0.
  - **The BOTH codes:** BOTH_SRC_ALPHA and BOTH_INV_SRC_ALPHA as the source factor set the destination's too
    (Direct3D's meaning). The reference now does the same.
- **The alpha test:** `atest-never` drew nothing, which is right; the probe wanted pixels, and a case expecting
  none now passes on no coverage. `atest-equal`'s 19 pixels were alpha the chip found equal to 128 that the
  reference put a few units away; the comparison now leaves out alpha within 4 of a decision (was 2).
- **Gouraud precision:**
  - `random` had 359 pixels off, 169 of them by 3 or more steps; `mesh` and `flat` were exact.
  - `zfunc-equal` and `zfunc-gequal` were 2-step colours on a few percent of their pixels; the Z decisions were
    right.
  - The Z cases now allow 2 steps. `SISTRI tridiag` draws `random`'s triangles one at a time and logs each one's
    misses beside its shape, to tell whether they are slivers.
- **Textures** (all 19 cases failed, 20-77 % of the pixels on another texel):
  - **Not the layout or the format:** SISTRI0's 64 × 64 texture passed because its texels change by less than a
    step from one to the next, so a texel or so out shows only where its blue flips every 8 texels.
  - **What fits:** its histogram (1-step 3,673, 3+ 1,832) fits a shift of about 0.23 texel in u alone (0.39 pixel
    at its 0.6 texels a pixel), and fits no shift of whole or half texels.
  - **In SISTRI:** the first failing pixels the replay could resolve were one texel out, in u or in v. The failure
    rates grow with the texels a triangle spans (`clamp` 7 %, `l8` 19 %, `nearest` 43 %, `mirror` 77 %), not with
    the share of negative coordinates.
  - So the chip samples a texture a fraction of a pixel away from where it samples the colour, or drifts along a
    span.
- **`SISTRI texdiag`** settles which:
  - **The texture:** each texel holds its own index, so every pixel says which texel it came from.
  - **The cases:** thirteen, each changing one thing (negative or far coordinates, rotation, 256 × 256, non-square,
    2 texels a pixel, mirror, clamp, perspective).
  - **The sweep:** each case is drawn seven times: as sent, ±0.5 texel (`sis_3d_uv_bias`), and the texture alone
    moved ±0.5 pixel in x and in y (`sis_3d_tex_dx`/`_dy`, through each triangle's u and v gradients).
  - **The output:** `SISTRI-TD` lines give the counts of (di, dj), and the wrong pixels by quarter of the quad in x
    and in y. Quarters alike mean a constant offset; quarters that grow mean a drift.
- **`SISTRI texfmt`:** each format (565, 555, 1555, 4444, 8888, L8, AL88, 4444 with MODULATE and DECAL) in 8 × 8
  blocks, mapped as `td-axis`, so that only the format is in question.

**The next run:**

1. `SISTRI0`: all should pass (the layer's −0.5 default, Z low). Look for `SISTRI0-ZRANGE`.
2. `SISTRI texdiag`.
3. `SISTRI texfmt`.
4. `SISTRI tridiag`.
5. `SISTRI only=blendfactors` and `SISTRI rawblend only=blendfactors`: both should pass, the first with the remap,
   the second with the chip's own alpha 0.
6. `SISTRI`, the whole set, once the texture correction is in.

### The span start (2026-12-11, d24cf03's runs: texdiag, tridiag, zrange)

- **Z is 15 bits:** `zrange` shows Z16 = floor(z × 32768). 0.5 + 1/65536 stores the same as 0.5, and 0.5 + 1/32768
  stores 4001h. z = 1 and above wrap (1.0, 1.5 and 2.0 wrote 0000h; 2.5 wrote 4000h). The layer now:
  - holds z in [0, 32767/32768];
  - names the far value `SIS_3D_Z_FAR` (7FFFh) and gives `sis_3d_z_value(z)` for clears;
  - states `SIS_3D_DEPTH_BITS` 15.

  The probes clear Z to 7FFFh and SISTRI's reference takes z × 32768.
- **The texel errors, and tridiag's colour misses, are the chip's span start.**
  - **Colour, alpha, fog and V:** for each row, the chip takes the attribute's value at the long edge and gives it
    to the first pixel in the scan direction (`ceil` of the edge's x scanning right, `floor` scanning left),
    stepping dA/dx from there. The sub-pixel step from the edge to that pixel is missing, so a row's error is
    dA/dx × (edge x − first pixel). That is a sawtooth along the edge, in (−dA/dx, 0] scanning right and [0, dA/dx)
    scanning left.
  - **U:** the same, but as if every span ran right: (−dU/dx, 0] in both directions. (That holds only while u
    grows along x; see "U's side" below.)
- **The evidence:** a host model of exactly that, over the texdiag geometry and tridiag's triangles, reproduces the
  card's counts:

  | Run | The card | The model |
  |---|---|---|
  | td-axis | 37,061 pixels at (−1, 0) | 37,072 |
  | td-axis-k2 | 67,877 at (−1, 0), 35,424 at (−2, 0) | the same |
  | td-256 | 48,756 | 48,767 |
  | td-mirror, td-clamp | to the pixel | to the pixel |
  | td-rot90 | 21,478 at (0, −1) | the same; and its +1s within 2 % |
  | td-rot30 | 27,347 / 7,626 / 7,194 / 3,663 | 27,351 / 7,469 / 7,198 / 3,665 |
  | tridiag | 22, 108, 25, 51, 10, 64, 126, 94, 43, 62, 13 pixels in its eleven triangles | every one exactly |
  | td-axis, td-axis-k2, td-256, td-mirror and td-clamp with tdx = +0.5 | 13.29 %, 48.82 %, 15.29 %, 13.17 %, 3.13 % | the same to two decimals |
- **What the layer does about it:**
  - One triangle can't cancel a sawtooth, so the layer centres it (`sis_3d_span_fix`, on by default): each
    attribute moves half its x gradient against the error. For colour, alpha, fog and V that is +0.5 scanning
    right and −0.5 scanning left; for U it is +0.5 either way (since 80f3fa8's run: + half of |dU/dx|). With
    perspective the moves are on u·w, v·w and w.
    That halves the worst error.
  - **What it leaves (predicted):** td-axis 13 %, td-rot90 13 %, td-rot30 19 %, td-persp 15 %, td-axis-k2 49 % of
    the pixels on the neighbouring texel at NEAREST; tridiag 202 pixels off instead of 618.
  - At LINEAR, and at a texel or less a pixel, it is a sub-texel shift.
  - The 3D engine's own TenPRSET ("primitive set-up enable") may do the step; the next run tries it.
- **SISTRI now compares against the chip's span model:** its plain and textured cases use `sisref.h`'s
  `chip_span` with the layer's centring, so they test filters, mipmaps, environments, blends and the rest apart from
  the span start; `glref` compares against OpenGL instead. texdiag and tridiag draw five ways:
  - `model`: as sent, against the model;
  - `centred`: the layer's centring, against OpenGL;
  - `centred-model`: the centring, against the model (the layer's arithmetic);
  - `prset`: TenPRSET on, against OpenGL;
  - `prset-model`: TenPRSET on, against the model.

  A case passes when both model ways are under 1 %. The host replay of the whole SISTRI against a simulated chip
  passes all 79 tests.

**The next run:**

| Command | What to expect |
|---|---|
| `SISTRI texdiag` | every td- case passes (model and centred-model under 1 %); the `prset` line says whether TenPRSET removes the error |
| `SISTRI tridiag` | passes the same way |
| `SISTRI` | the whole set against the model |
| `SISTRI glref` | OpenGL's view |
| `SISTRI0` | all pass; its Z steps now at 15 bits |

If `prset` comes out under 1 % against OpenGL, TenPRSET becomes the layer's default and the centring goes.

### U's side, and the frames (2026-12-11, 80f3fa8's runs)

**What the run showed:**
- SISTRI0 passed 16 of 16. texdiag passed 12 of 13 against the model (0.00 % to 0.34 %); td-persp was 2.64 % off.
- TenPRSET changes nothing: prset-model equals model in every case. The centring stays the default.
- tridiag passed: model 1 pixel off, centred-model 55, centred 206.
- Every textured case in SISTRI failed against the model by thousands of pixels, though texdiag's textures passed
  at the same sizes.
- random's 157 pixels and atest-equal's 3 were in the `glref` run, against OpenGL. Against the model, random
  passed with 40 pixels two steps off.

**Why the textured cases failed: U falling along x.**
- SISTRI rotates its textures at random, so du/dx is often negative. texdiag only ever had du/dx ≥ 0.
- When u falls along x, the chip takes U from the other side of the edge (`floor` of the edge's x). So U is low
  by up to |dU/dx| whichever way the span runs, as if it were taken from the side where it grows. With
  perspective the sign that matters is that of d(u·w)/dx.
- The layer's centring added +0.5 × dU/dx. When the gradient is negative, that doubled the error instead of
  halving it.
- The host replay puts the old layer's vertices through a chip with this rule. It reproduces every SISTRI count
  that has no mipmaps:

  | Case | The card | The replay |
  |---|---|---|
  | tex-nearest | 7,593 | 7,577 |
  | tex-linear | 16,745 | 16,798 |
  | tex-1555 | 6,675 | 6,652 |
  | tex-555 | 12,195 | 12,176 |
  | tex-clamp | 2,041 | 2,041 |
  | tex-nonsquare | 13,258 | 13,256 |
  | tex-mirror | 17,895 | 17,839 |
  | tex-decal | 10,984 | 10,985 |
  | tex-8888 | 10,051 | 10,025 |
  | tex-al88 | 4,151, coverage 220 | 4,170, coverage 223 |

  The first wrong pixel of each case is the same pixel with the same value. Other rules do worse:
  - U by the scan direction, as V: tex-nearest 1,479;
  - by the sign of du/dx rather than d(u·w)/dx: tex-persp 16,529 instead of 13,690;
  - V by its own sign: 18,139.
- **The fix:** the layer now raises U by half of |dU/dx| (half of |d(u·w)/dx| with perspective), whichever the
  sign. That centres both cases. The host test checks both signs in both directions.

**Perspective.**
- 3,269 of td-persp's 3,506 wrong pixels are this U rule: (−1, 0) 3,260 of 3,264, and (−2, 0) 9 of 9.
- The other 0.18 % is scattered, ±1 texel in u and in v and both ways. That is the chip's perspective precision,
  not a span-start offset, so the model leaves it alone.
- tex-persp and tex-persp-linear show the same: the replay gives 13,690 and 19,035; the card gave 14,228 and
  18,955.

**The colour bytes.**
- The layer sends the centred colour and fog as bytes, rounded and clamped. The reference now does the same
  (`centre_fix` 1; 2 keeps the unrounded centring, for fitting).
- With that, the replay gives random's 40 pixels two steps off exactly, and tridiag's centred-model 54
  (the card: 55), centred 205 (206) and prset 618 (619).

**Mipmaps: not settled.**
- tex-mip, tex-mip-linear and tex-trilinear are further off than the U rule explains: about 7,500, 22,000 and
  5,800 pixels more.
- No footprint measure or level bias fits all three counts. Measures tried: OpenGL's; |du| + |dv|; the largest
  single step; ± a half or whole level.
- Code 4 (LINEAR_MIP_NEAREST in the datasheet) filtering as OpenGL's NEAREST_MIPMAP_LINEAR would bring
  tex-mip-linear to 41,661 against the card's 42,918. That is a hint, not a finding.
- The new `mipdiag` reads the level, and the fraction between two levels, straight off the screen. It uses flat
  levels at 16 scales and 12 shapes, for each of the four filter codes. The reference keeps OpenGL's rule until
  that run.

**New in SISTRI:**
- `mipdiag`: the level-of-detail checks (`mip-2` to `mip-5`). They also run last in a full run.
- `save=CASE[,CASE...]` (or `save=all`): the named cases' frames as `SISFnn.PPM` beside the log, with a
  `SISTRI-SAVE` line naming each. A td- case saves its `model` way.
- Six more texdiag cases:
  - td-rot180, td-rot150, td-rot240 and td-rot300: each sign of du/dx and dv/dx;
  - td-rot200-k2;
  - td-persp-rot180.

  The host replay passes all of them against the new model.
- A host replay can compare a saved frame with the model pixel by pixel.

**The next run:**

| Command | What to expect |
|---|---|
| `SISTRI texdiag` | every td- case passes, the six new ones too; td-persp about 0.2 % (precision) |
| `SISTRI` | every case but tex-mip, tex-mip-linear and tex-trilinear passes against the model; tex-persp about 1 %; random with no pixels off; mip-2 to mip-5 at the end |
| `SISTRI mipdiag save=mip-2,mip-3,mip-4,mip-5` | the chip's level of detail (SISTRI-MIP lines), four frames |
| `SISTRI save=tex-mip,tex-mip-linear,tex-trilinear,tex-persp,tex-modulate` | five frames, for the replay |
| `SISTRI0` | all pass |

### Mipmaps, and a full queue (2026-12-11, ced7a0c's runs)

**What the run showed:**
- SISTRI0 passed 16 of 16. Every td- case passed, the six new ones too.
- Every case of the full SISTRI passed except the mipmap ones, so U's rule holds.
- The mip-N screens were not repeatable. The same screen read different levels in different runs.
- tex-mip, tex-mip-linear and tex-trilinear were repeatable: 11,380, 40,191 and 8,877 pixels off in both runs that
  drew them.

**Why mipdiag drew differently: it was the first case to fill the 3D queue.**
- SISTRI-COUNT reported 0 queue waits in every earlier run. The three runs with mipdiag waited 363, 58 and 739
  times; the 384 small triangles of a mip screen outrun the engine.
- The first mip screen of the full run is clean: it fits one rule at all 384 samples. The screens after it
  degrade, with levels shifted and some samples black.
- The repeatable tex-mip cases draw 30 triangles and never waited.
- The suspicion is that the queue loses or overwrites writes when it is filled to the last unit TSTATUS gives.
  - Its room at idle reads 3776 units, more than the 3D share of 28 KB (3584).
  - XFree86's driver found the 2D queue's count unreliable too.

  That isn't proven yet. The layer now keeps at most 1024 units in flight (`sis_3d_queue_limit`), and `qdiag`
  compares the alternatives.

**The level of detail.** It was fitted on the clean screen and on the saved tex-mip frame, which had no queue
waits.
- **ρ:** the larger of |du/dx| and |dv/dx| in level 0's texels; only the x step counts.
  - Halving x's scale drops a level, and halving y's changes nothing.
  - A 45° rotation drops half a level (|du/dx| = |dv/dx| = 0.71 k).
- **λ:** log2 ρ taken as the float's exponent plus its mantissa less one. That is a straight line between powers
  of two: between levels 0 and 1, the blend's weight at k 1.19, 1.41 and 1.68 was 0.16, 0.35 and 0.68.
- **The nearest level** rounds λ as OpenGL does.
- **The fit:** the clean screen matches at 384 of 384 samples. The tex-mip frame replayed under the rule differs at
  9 pixels of 56,204; under OpenGL's rule it differs at 11,395.

**Filter codes 3 and 4 are swapped against GL's names.**
- The chip's code 4 blends two levels, as mip-4's fractions show. Its code 3 never does, though the datasheet calls
  code 3 NEAREST_MIP_LINEAR.
- So code 4 is GL's NEAREST_MIPMAP_LINEAR and code 3 is GL's LINEAR_MIPMAP_NEAREST.
- The replay with that swap and the rule above:
  - tex-mip-linear: 86 pixels two steps off and 5 three steps, of 47,999 (against the old model: 40,191);
  - tex-trilinear: 69 pixels two steps off.
- `SIS_MIN_*` keep GL's meaning; the layer now sends the chip's code. tex-mip-linear is therefore sent as code 3
  in the next run, which no run has drawn yet.
- The reference's `lod_rule` 0 now means the chip's rule under `chip_span` and OpenGL's otherwise.

**New in SISTRI:**
- **`qdiag`:** mip-nn's screen drawn again and again under each queue discipline:
  - `sync`: idle after every triangle; the truth;
  - `trust`: ced7a0c's;
  - `trust-flush`: the texture cache cleared and the engine idle first;
  - `share` (3584 units in flight), `limit-2048`, `limit-1024` (the default) and `limit-256`;
  - `tilt-sync`, `tilt-trust` and `tilt-1024`: cells with no level or upright edge.

  Each frame gets a SISTRI-Q line: its CRC, the pixels unlike the truth frame, the samples off the rule, the
  queue waits and the least room read. The test passes when the default draws the same frame every time.
- **`qlimit=N`:** the layer's limit, for any run.
- **mipdiag:** the screens are named by GL's filter (mip-nn, mip-nl, mip-ln, mip-ll) and judged against the chip's
  rule, with OpenGL's count beside it.
- **Saved frames:** the numbering skips files already in the output folder, so a run no longer overwrites an
  earlier run's frames. `savepfx=NAME` sets the prefix (SISF by default).
- **SISTRI-COUNT:** also gives the least room read.

**The next run:**

| Command | What to expect |
|---|---|
| `SISTRI qdiag` | SISTRI-Q lines; `trust` frames unlike `sync` if the full queue is the cause; `limit-1024` the same every time (HX-TEST qdiag passes) |
| `SISTRI mipdiag savepfx=SM save=mip-nn,mip-nl,mip-ln,mip-ll` | mip-nn, mip-ln 384/384; mip-nl, mip-ll 384/384 within 0.07; 4 frames SM01-04 |
| `SISTRI mipdiag qlimit=0 savepfx=SN save=mip-nn,mip-nl,mip-ln,mip-ll` | the old discipline for comparison: failures if the queue is the cause |
| `SISTRI savepfx=SF save=tex-mip,tex-mip-linear,tex-trilinear` | every case passes against the model, mip ones included |
| `SISTRI0` | 16/16 |

### The queue (2026-12-11, ca9e9c7's runs)

**What the run showed:**
- SISTRI0 passed 16 of 16. SISTRI passed 105 cases and failed 12.
- tex-mip, tex-mip-linear and tex-trilinear passed. tex-mip-linear is now sent as code 3, so the level-of-detail
  rule and the swap of codes 3 and 4 hold.
- In qdiag, the frame drawn one triangle at a time came out the same twice. Every other discipline drew frames unlike
  it:

  | Discipline | Pixels unlike the sync frame |
  |---|---|
  | trust (fill to TSTATUS's last unit) | 97,548 / 62,678 / 62,678 |
  | trust-flush | 65,330 / 57,394 |
  | share (3584 units in flight) | 56,113 / 62,678 / 62,678 |
  | limit-2048 | 59,688 / 63,565 / 62,678 |
  | limit-1024 | 4,029 / 4,029 / 2,954 |
  | limit-256 | 2,982 / 10,243 |

  The same wrong frame (crc 354c20a6) came back under trust, share and limit-2048.

**What the frames show.** mipdiag's frames were compared with the model, triangle by triangle:
- The wrong triangles are mostly black all over: not drawn, or drawn from texels of zeros.
- **With no limit:** long runs from the start of a screen are black. Those are triangles 1 to 89, 1 to 80 and
  1 to 75 of three screens, all inside the first burst written from idle.
- **With 1024 units:** triangles 1 and 3 of a screen are black, then a run near the end of the first screen.
- **The blend screens (mip-nl, mip-ll):** some triangles are a step off in a fixed pattern, the same in every run.
  That is the blend weight's precision, not damage. The weight comes in sixteenths, so a sample can read up to 0.07
  low; mipdiag now allows 0.1.
- **The state isn't changed under drawing triangles.** A mip screen sends its state once, after an idle, before its
  first triangle; nothing changes between its 384 triangles.
- **Earlier bursts were fine.** random's 60 large untextured triangles go out from idle in one burst of 1,380
  writes, and the tex- cases' 30 in one of about 700; neither ever went wrong.
- **X.Org's experience matches.** Of the 6326's queue it says: "Not syncing and waiting for a suitable queue length
  instead does not work", and "the queue does not seem to last that far anyway". It syncs before every 2D command.

**The change:**
- The layer's default is now `SIS_QM_SYNC`: the engine idle after every triangle. That is the only discipline the P3
  has drawn right every time.
- The others stay as `sis_3d_queue_mode` values:
  - `SIS_QM_DRAIN`: from idle, write up to the limit, then wait for idle; TSTATUS is never read while the engine
    works;
  - `SIS_QM_POLL`: ca9e9c7's.
- Also new in the layer:
  - `sis_3d_idle_before_state`: idle before the state registers are sent;
  - `sis_3d_tex_cache`: the texture cache 2 large (the default), 1 small or 0 off;
  - the state goes out as two requests for room, 21 and 11 writes, so it fits the 32 units the queue has without
    the Turbo Queue.

**The new qdiag:** three kinds of screen under each discipline.
- **The screens:**
  - **mip:** mip-nn's screen;
  - **states:** the texture state sent before every triangle, the filter alternating between two that give the
    same picture;
  - **gouraud:** no texture, each cell its own colour.
- **The disciplines:**
  - sync, poll and poll-1024;
  - drain, drain-1024, drain-256 and drain-64;
  - the Turbo Queue off (poll-notq, sync-notq);
  - the textures at 3 MB, in the low 4 MB (poll-low, sync-low);
  - the texture cache small or off (poll-smallcache, poll-nocache);
  - for states: sync, poll, poll with an idle before each state, and drain-256;
  - for gouraud: sync, poll and drain.
- **Telling wrong pixels apart:** the screen starts grey, and the 64 KB at 2 MB is magenta; that is where the
  textures at 6 MB alias in the low 4 MB. A wrong pixel is then one of:
  - grey: not drawn;
  - black: a texel of zeros;
  - magenta: a texel read from the low 4 MB instead of the high;
  - any other wrong colour.
- **What each line gives:** its time, so sync's cost shows. `save=q-NAME` saves a discipline's first frame.
- **What the answers mean:**
  - If gouraud-poll is wrong, the queue loses triangles whatever they draw.
  - If gouraud-poll is right but poll is wrong, it takes textures. Then poll-low, poll-nocache and poll-notq say
    whether the cause is the high 4 MB, the cache or the Turbo Queue.
  - If drain is right, bursts from idle are safe, and drain becomes the faster default.
  - If states-poll-idle is right but states-poll is wrong, state sent under drawing triangles is a second hazard.
    sis_3d_idle_before_state is then the fix.

**The next run:**

| Command | What to expect |
|---|---|
| `SISTRI qdiag savepfx=SQ save=q-poll,q-drain,q-poll-low,q-poll-notq,q-gouraud-poll,q-states-poll` | qdiag passes (sync right every time); SISTRI-Q lines say which other disciplines are right, and their times |
| `SISTRI mipdiag savepfx=SM save=mip-nn,mip-nl,mip-ln,mip-ll` | all four 384/384 |
| `SISTRI` | every case passes against the model |
| `SISTRI0` | 16/16 |

### SI2 closed (2026-12-11, d8c5618's runs)

Everything passed:
- SISTRI0: 16 of 16.
- SISTRI: 108 of 108, the mip cases included.
- mipdiag: all four screens 384 of 384, in both runs.
- qdiag passed.

**qdiag on the P3.** Times are for one mip screen (384 small textured triangles):

| Discipline | Right every time | Time | Wrong pixels, and what they were |
|---|---|---|---|
| sync (idle after every triangle) | yes | 49-50 ms | |
| **poll, the Turbo Queue off (the FIFO's 32 units)** | **yes** | **40.2 ms** | |
| sync, the Turbo Queue off | yes | 47 ms | |
| drain-64, the Turbo Queue on | yes | 42 ms | |
| sync, textures at 3 MB | yes | 47 ms | |
| states: sync / poll with an idle before each state | yes / yes | 55 / 53 ms | |
| gouraud: sync | yes | 33 ms | |
| poll, the Turbo Queue on: to the last unit / 1024 | no | 38-43 ms | 132,048 / 3,386, nearly all grey (not drawn) |
| drain, the Turbo Queue on: whole room / 1024 / 256 | no | 42-69 ms | 49,045 / 41,267 / 107,583 |
| poll with textures low, small cache, no cache | no | 42-92 ms | 56,000-66,000, grey |
| states: poll / drain-256, the Turbo Queue on | no | | 126,293 / 116,678 |
| gouraud: poll / drain, the Turbo Queue on | no | 27-30 ms | 275,879 / 94,636, grey |

- **The Turbo Queue loses whole triangles,** textured or not, once more than about 64 units are in it. drain-64
  keeps within the hardware FIFO and is right.
- **No wrong pixel was ever black or magenta,** so neither the upper 4 MB nor the texture cache is involved.
- **X.Org found the same of the 2D queue.**
- **With the Turbo Queue off,** polling the engine's 32-unit FIFO is right and the fastest right way: 18 % under
  sync.

**The layer's default now:**
- `sis_3d_begin` turns the Turbo Queue off while 3D is on (`sis_3d_tq` 0). `sis_3d_end` puts it back as it found
  it, for 2D.
- The 3D path polls the FIFO (`SIS_QM_POLL`, limit 0).
- `SIS_QM_SYNC` and `SIS_QM_DRAIN` (right at 64 with the Turbo Queue on) stay as options. So does `sis_3d_tq` 1, as
  SISTRI's `tq3d`.
- Idle before the state isn't needed with the Turbo Queue off: states-poll is in the new qdiag to show it.
- **2D while 3D is on** runs with the Turbo Queue off too. It waits for idle before every command either way, as
  X.Org's driver does, so it doesn't use the queue. `SISTWOD notq` confirms 2D without it.
- The host test checks the Turbo Queue off and back on around 3D, and kept with `sis_3d_tq`.

**qdiag now** compares the default with sync, drain, and the Turbo Queue on (sync-tq, drain-64-tq, poll-1024-tq,
states-poll-tq, gouraud-poll-tq). It also keeps a low-texture case and a no-cache case. It passes when the default
draws the sync frame every time.

**What the 3D layer knows** (sis6326.h has the details):
- Pixel centres are at whole coordinates.
- Z16 is z × 32768 (15 bits), held under 1.
- Colour and Z are in the low 4 MB; textures can be anywhere in the 8 MB.
- Each span starts at the long edge with no sub-pixel step:
  - colour, alpha, fog, V and w by the scan direction;
  - U from the side where u·w grows.

  The layer centres it.
- The level of detail is the larger of |du/dx| and |dv/dx|, with log2 taken as exponent plus mantissa. The blend
  weight comes in sixteenths.
- GL's codes 3 and 4 are swapped against the chip's.
- Destination alpha reads 0 without an alpha buffer; the layer remaps it.
- Fog follows Direct3D.
- The Turbo Queue is off for 3D.

## SI3: the device (built 2026-12-11; results follow after the bench run)

`hal/src/rg/sis.c` (`rg_sis6326_device`, "sis") puts the SiS layer behind RetroGPU's device table. It follows
the ViRGE/DX device's model (`hal/src/rg/s3.c`): a PCI card, modes by the BIOS, flips by the display start.

- **Probe:** the card on PCI; the memory size from SR0C (`sis_vram_size`: SR05 opened for the read and put back).
- **Modes:** the BIOS's VBE modes with a linear window, at 8, 15 and 16 bits.
  - A mode is listed when one buffer fits the low 4 MB and its pitch is under the 2D engine's 4096 bytes.
  - Double buffering and a 16-bit depth buffer are offered where they fit the low 4 MB too. They are judged
    against the 3,968 KB under the layer's staging area, which is all a 640x480 to 800x600 mode needs.
  - 8-bit modes offer no depth buffer: the 3D engine doesn't draw 8 bits.
- **Open:** the mode by the BIOS, then the layer's windows.
  - A requested pitch (`rg_open.pitch_px`, Glide's 1024 pixels) goes into CR13 and SR0A after the set. It must be
    a multiple of 8 bytes, at least the width, and under 4096 bytes.
  - Both colour buffers are cleared to black, and the depth buffer to `SIS_3D_Z_FAR`.
- **Memory:** everything the display, the 2D engine and the 3D engine's writes need goes in the low 4 MB; textures
  go in the upper 4 MB.

  | What | Where (640x480x16, double, depth) |
  |---|---|
  | Colour buffer A | 0 |
  | Colour buffer B | 96000h (each buffer 4 KB aligned) |
  | Depth (Z16, the colour buffers' pitch) | 12C000h |
  | The layer's staging, Turbo Queue, cursor | 3E0000h-3FFFFFh |
  | The texture heap (`mem_start`..`mem_end`) | 400000h-7FFFFFh, through the 8 MB window (`sis_open_upper`); without it, the rest of the low 4 MB |

  `rg/sis_dev.h`'s `rg_sis6326_layout` gives a drawing back end the buffers' offsets, pitch and depth.
- **Swap:** the display start (CR0C/0D, SR27[3:0]), then the vertical retrace, with or without vsync. There is no
  third buffer yet, so without the wait the next frame would be drawn into the one on screen (the ViRGE/DX's rule).
- **2D:** the layer's fill, copy, copy from another surface, image and mono.
- **Cursor:** the layer's 64x64 cursor. Its image goes at the layer's own place, `SIS_CURSOR_OFF`, because the chip
  takes it nowhere else; the caller's offset is unused.
- **Other functions:**
  - `read` reads through the CPU; 8 bits a pixel read as grey.
  - `window_ok` is 0, until the windowed-GL plan after G7.
  - `close` turns 3D off, hides the cursor and leaves by `sis_unmap`, which restores the BIOS's text mode and every
    register as found. It logs a register that didn't read back.
- **The device list:** after the Savage4's, before the TNT2's (`hal/src/rg/device.c`; the host test
  `test_rgdev` checks the order).
- **DOS-GL until SI4.** DOS-GL has no back end for this device yet. On the P3 it picks the device and then falls
  back to the VBE device with the software renderer, as before. `DGL_DEVICE=sis` says there is no back end.
- **Built into:**
  - DOS-GL's `libGL.a` (`gl/Makefile`'s `HAL_SRCS`);
  - `librg.a`, and RGDEV with `libsis.a`;
  - Glide's Open Watcom `mgahal.lib` (`HAL_OW_RG`), ready for SI5. Under Open Watcom the layer formats its few
    messages without the C library, and tri.c takes |x| by hand. The OVL links; `check-clib` and `check-exports`
    pass.
- **The layer:** `sis_set_mode` keeps the Turbo Queue off while 3D is on.

**The next run (on the P3; the cursor and the flips are the owner's to watch later):**

| Command | What to expect |
|---|---|
| `RGDEV dev=sis6326` | choose, modes (HX-STAT lines: 8/15/16-bit modes, double and depth where they fit), open (640x480 pitch=640 double=1 depth=16, memory 4194304..8388608 of 8388608), clear, draw (200 operations, the same as the model), swap, cursor (loaded; its colour unchecked without a capture), close |
| `RGDEV dev=sis6326 bpp=15` | the same at 15 bits |
| `RGDEV dev=sis6326 pitch=1024` | open says pitch=1024; clear, draw and swap pass |
| `RGDEV` | choose picks sis6326 by itself |
| `SISTWOD notq` | 2D byte-exact with the Turbo Queue off, as it now runs while 3D is on |
| `SISTRI qdiag`, `SISTRI`, `SISTRI0`, `SISTRI mipdiag` | everything passes with the new default (the Turbo Queue off, the FIFO polled); qdiag's `-tq` disciplines wrong as before |

### SI3 on the P3 (2026-12-11, 3aea7d6)

**What passed:**
- RGDEV passed in all four runs: `dev=sis6326`, `bpp=15`, `pitch=1024`, and plain `RGDEV`, which chose sis6326
  by itself. Each passed choose (31 modes), open, clear, draw (200 operations, the same as the model), swap, cursor
  and close. The cursor loaded at 4194304, white at 100,100; `pitch=1024` opened as 1024.
- `SISTWOD notq`: 39 of 39.
- SISTRI: 108 of 108, qdiag included.
- SISTRI0: 16 of 16. mipdiag passed.

**Changes after it:**
- **RGDEV's open line** now names the colour format and the mode it came from (`640x480x15 (555, mode 110)`). The
  test fails if the device opened another depth than asked. The `bpp=15` run's line had read like the 16-bit one,
  though its draw test, which compares 555 pixels, passed.
- **The device reports 15 depth bits.** The chip writes Z16 = z × 32768: 15 bits in a 16-bit word. So the device
  now gives 15 (`depth_bits`, and modes' `max_depth_bits`), and DOS-GL's GL_DEPTH_BITS says so; RGDEV's open line
  reads `depth=15`.
- **`rg/sis_dev.h`** exports the open context (`rg_sis6326`: buffers, pitch, depth, heap) and
  `rg_sis6326_color_off`, as the TNT2's does.

## SI4: DOS-GL's back end (built 2026-12-11; results follow after the bench runs)

`gl/src/backend/sis/backend.c` (`dgl_sis6326_backend`) is chosen by `context.c`'s `backend_for` for the
sis6326 device, so on the P3 DOS-GL now draws with the chip rather than falling back to the VBE device. It follows
the Savage4 back end's shape: clip-space vertices are clipped (the shared clipper with a guard band), projected,
culled and offset on the CPU, then sent as window-space floats through `sis_tri` (fans for polygons, quads for
lines and points).

**Done by the chip, as SI2 measured it:**
- **Coordinates:** GL's window coordinates go as they are; the layer moves them half a pixel.
- **The span start:** the layer centres colour, fog and texture coordinates.
- **Z:** z × 32768 in a 16-bit word, so GL_DEPTH_BITS is 15. glPolygonOffset's unit is 1/32767.
- **Texture coordinates** are perspective-correct always. Each polygon's 1/w is scaled so the largest is 1: the
  chip's W stays at most 1, as Utah-GLX keeps it, and the divide is unchanged.
- **One texture unit,** up to 512 x 512, so no GL_ARB_multitexture.
  - Every GL 1.1 filter; the layer sends the chip's codes, 3 and 4 swapped.
  - The chip's own level of detail.
  - Wraps: REPEAT, coordinates shifted by whole periods so the smallest is in [0, 1); CLAMP and CLAMP_TO_EDGE
    as the chip's clamp to the edge.
- **Texture formats:**
  - RGB565, or ARGB8888 for a sized GL_RGB8 and up;
  - ARGB1555 and ARGB4444 by size;
  - an unsized GL_RGBA on the 16-bit screen by its texels' alpha (RGB565, ARGB1555 or ARGB4444), as the Matrox
    and Savage back ends store it;
  - L8 for luminance, AL88 for luminance-alpha;
  - ARGB8888 for the rest (alpha, intensity, palettes expanded).
- **Environments:**
  - REPLACE, MODULATE and DECAL natively, the chip's alpha modes following GL's rule by format;
  - GL_ALPHA's REPLACE by the chip's "Cpix, Atex" mode;
  - GL_BLEND of luminance and luminance-alpha textures by the chip's (1 − L) Cpix + L Cr, with the environment
    colour as Cr (TTXCR).
- **Fragments:**
  - Every GL 1.1 blend; destination alpha reads as GL's 1 through the layer's remap.
  - The alpha test, and depth's eight functions.
  - Fog by a factor per vertex, triangles split where it changes by more than a tenth (the TNT2's `fog_split`).
  - Dither at 15 and 16 bits.
  - The scissor by the 3D clip (new in the layer: `sis_3d_clip`).
  - glDrawBuffer(GL_FRONT) draws into the shown buffer.
- **Colour mask all off:** the raster operation NOP keeps the colour while depth is still written (new in the
  layer: `sis_3d_rop`).
- **Clears:** the 2D engine on the drawn colour buffer and the depth buffer, inside the scissor.
- **Textures** live in the device's heap (the upper 4 MB), evicted oldest first.
- **New in the layer, for this back end:**
  - `sis_3d_clip`;
  - `sis_3d_rop` (TROP; COPY_PEN by default);
  - `sis_3d_tex_colour` (TTXCR, white by default);
  - `SIS_ENV_RAW(cmd, amd)` for the data sheet's other texture modes.

  The host test checks all four.

**Approximations (each said once with a DGL-WARN line, and to be listed in the manifest's `sis` class where
the P3 measures a difference):**
- GL_BLEND of a colour texture, GL_ADD and GL_COMBINE are drawn as GL_MODULATE: the chip has no add, and blends
  only luminance.
- A partial colour mask writes every channel: the chip writes all or none.
- A mipmap chain cut short of 1 x 1 by GL_TEXTURE_MAX_LEVEL is drawn from its base level alone: the chip takes every
  level to 1 x 1.
- The level of detail is the chip's, not GL's: the larger of |du/dx| and |dv/dx|, with a piecewise-linear log2. It
  differs from GL's by up to half a level when x and y are scaled apart or rotated.
- There is no stencil buffer (0 bits). The stencil test passes, as GL has it without one; t33 and t45 skip.

**Caps:** "SiS 6326", 1 texture unit, 512 texels; no extensions beyond DOS-GL's common ones.

**The next run (on the P3):**

| Command | What to expect |
|---|---|
| `RGDEV dev=sis6326 bpp=15` | open `640x480x15 (555, mode 110) ... depth=15` |
| DOS-GL conformance at 16 bits (card `sis`) | most tests pass. Differences expected in the GL_BLEND/GL_ADD environment tests, partial colour masks, and the mipmap level tests (the chip's LOD); those become the manifest's `sis` class |
| GLQuake (`timedemo demo1`) | draws by the chip, one texture unit: its lightmaps by a second pass blended (GLQuake's own path without multitexture) |
| GLBENCH Canyon, and Toy Town's one-unit pass | draw; first SiS scores |

### SI4 on the P3: the clock in the waits (2026-12-11, 7e2f029 and 55ce327)

**What the runs showed:**
- RGDEV passed; its open lines now read `640x480x15 (555, mode 110) ... depth=15`.
- Conformance at 16 bits: 75 passed and t33 and t45 skipped. The one failure, t27, was the card's 512-texel limit
  (fixed in the test: 55ce327), and t27 now passes.
- **GLBENCH ran to the end, slowly:**

  | Scene | fps | Median frame | Submit | Triangles a frame |
  |---|---|---|---|---|
  | Canyon | 4.46 | 218 ms | 16 ms | 3,032 |
  | Toy Town | 3.51 | 235 ms | 76 ms | 6,693 |

- **GLQuake stopped before drawing.** The error was `the SiS 6326's engine: before the Turbo Queue changed`: the
  wait in `sis_set_mode`, straight after the BIOS's 4F02, timed out. GLOS said "vif-stuck" twice just before.

**Why both: the waits read the clock after every poll.**
- `sys_time_us` on DJGPP is `uclock()`. Each call reads the PIT's ports between cli and sti, and GLOS traps them:
  tens of microseconds a read.
- With the Turbo Queue off, the FIFO holds one triangle, so `room()` waits before nearly every triangle, reading the
  clock each time round: about 70 µs a triangle. Canyon's 3,032 triangles make its 218 ms.
- SISTRI's qdiag had shown the same: 40 ms for 384 small triangles, about 100 µs each.
- The clock can also jump. The timer ticks that GLOS held back while the BIOS's mode set kept interrupts off (the
  vif-stuck lines) arrive in a burst afterwards, and `uclock()` leaps forward. A wait started just then times out
  falsely, which is what stopped GLQuake.
- The vif-stuck addresses (segment 00AFh, offsets A1F3h and 8753h) are real-mode code in the DOS area, not the
  layer. The layer turns interrupts off nowhere.

**The fix (`sis_wait_over` in `queue.c`), used by every wait in the layer: idle, queue room and the retrace.**
- A wait polls 256 times before it reads the clock at all, then reads it once every 64 polls.
- It gives up only when the clock says the time is over and enough polls have run that the time must really have
  passed: two a microsecond of the bound for the idle wait (each poll reads 2-3 registers), four for the queue's
  room, one for the retrace.
- A clock that jumps forward can no longer end a wait early, and a truly stuck engine still stops, at worst a little
  later.
- The host test checks the three rules: no clock read in the first 256 polls; a 600 ms jump doesn't end a wait;
  a real time-out does.
- **Its reports:** a stopped engine's error now gives 82AA, 8284, TSTATUS, the polls and the clock's time. Beside
  each DGL-STAT line (DGL_STATS=1), the device prints `DGL-SIS6326 tris= queue_waits= polls= clock_reads=
  retrace_ms=`, counted since the line before.
- **Still left:** the swap waits for the retrace even with vsync off (the ViRGE/DX's rule: no third buffer yet).
  So frame rates are capped at the refresh rate until SI6 adds a third buffer in the room the low 4 MB has (it did:
  4772034).

### The stuck engine (2026-12-11, df75fa1's runs)

**What the runs showed:** every program, RGDEV and SISTRI0 included, stopped at its first wait, inside the mode set
and before any command of its own. The registers read:

| 82AA | 8280 | 8284 | TSTATUS | The wait |
|---|---|---|---|---|
| 8030 | 80000000 | 8012C000 | 00000000 | 1,000,000 polls, 0.95 s by the clock |

- **82AB = 80h:** the hardware queue is empty and the engine idle; the last command was a plain blit with enhanced
  colour expansion off.
- **8284 D31 set:** the data sheet's "Enhanced Color Expansion Busy", read only. 8280 D31 is set too, though the
  data sheet marks it reserved.
- **The last command:** both address fields hold a depth-buffer fill at 12C000h.
- **Earlier runs read clean:** after their mode sets, 8280 and 8284 read 00000000 or a plain address.
- **It lasts** across programs, the BIOS's mode sets and GLOS's sessions. The SR registers found at the start match
  the good runs.

**Since when:** in 55ce327's batch, GLBENCH ran to its end and GLQuake, the next program, stopped at the same wait
before any command of its own. So the engine was already stuck when GLQuake started: GLQuake did nothing different.
The first-wait "time-out" I put down to a clock jump for that run was this stuck engine. The change to the waits
(df75fa1) still holds for speed. What left the engine stuck isn't known yet.

**What it can't be:**
- A command waiting for host data. The layer never uses CPU-driven source data, and SR0B D0 stays clear. Images and
  mono bitmaps go through the staging area in video memory.
- An expansion of DOS-GL's own. DOS-GL issues no colour expansions: only fills, the device's open and the back end's
  clears.

The data sheet and X.Org's and Utah-GLX's drivers have no engine reset.

**What the layer does now:**
- **`recover.c` (`sis_recover`)** tries eight steps, safest first, each until the engine reads idle (82AB D6 clear
  and 8284 D31 clear, twice running), and names the step that worked:
  1. a wait of 0.3 s;
  2. 8284 written back with its own address;
  3. a one-row fill in the staging area, off screen;
  4. an 8-pixel enhanced colour expansion there;
  5. the 3D engine on and off (SR39 D2);
  6. the engine's registers off and on (SR27 D6);
  7. the Turbo Queue on and off (SR27 D7);
  8. the sequencer's synchronous reset (SR00).

  Each step puts its own registers back as it found them.
- **At each mode set,** `sis_set_mode` checks the engine straight after the BIOS's set. If it is busy, it tries the
  steps (`sis_auto_recover`). If none works, it stops with a plain reason rather than a time-out: the engine was
  already stuck when this program set its mode, an earlier program left it so, and SISRESET or a power cycle is
  needed. The device's open says the same, and says it when a step did bring the engine back. The probes log
  `<NAME>-STUCK`.
- **At close,** the device checks the engine, after a stop or when it reads busy. It tries the steps and logs each
  (`DGL-SIS6326 ...`), so a program that would leave the engine stuck says so in its own log.
- **SR39 D2 found on** (3D left on by a program that never turned it off) is put back off at the end, not restored,
  so one such program can't pass its state on. The probes' FOUND line now shows SR00 and SR39.
- The host test checks the steps against a model whose busy bit clears on an expansion, on any command, or never.

**SISRESET** (`SISRESET [bpp=16|15|8] [read]`, `build/djgpp/SISRESET.EXE`) runs the steps one at a time:
- It reads the state, sets 640x480 with the Turbo Queue left off (its switch waits on the engine), and reads the
  state again.
- It then runs the steps in turn. Each SISRESET-STEP line gives the registers before and after, and the tool stops
  at the first step after which the engine reads idle.
- It puts everything back and returns to text mode.
- HX-TEST `recovered` passes when the engine was idle already or a step brought it back, and names the step. It
  fails when none did; a power cycle is the owner's.
- `read` only reads.

### The stuck engine's cause: 2D fills between frames of 3D drawing (2026-12-11, b35c811's runs)

**What the runs showed:**
- SISRESET brought the engine back by step 4, the enhanced colour expansion.
- RGDEV, SISTRI0 (16/16) and SISTRI (93/93) passed, and left the engine idle.
- **GLBENCH stuck the engine again within its first frames.**
  - The DGL-SIS6326 lines showed 1,399 triangles in the first second, 2,807 in the next, then none.
  - DGL-STAT showed `drain_ms=1000` every second.
  - At close: `the engine is stuck at close (an idle wait; 82AA 8030, 8280 80000000, 8284 8012c000, TSTATUS
    002000ff)`, recovered by step 4.
  - The owner saw the screen swap between two frames for the rest of the run.

**What that means:**
- **The command:** the stuck command is always the back end's 2D fill of the depth buffer (12C000h) between frames
  of 3D drawing, made while 3D is on and the Turbo Queue off.
- **The frame times:**
  - DOS-GL's drain polls the device's `idle()` for up to 200 ms before a swap. With the engine stuck it waited the
    full 200 ms every frame, and the triangles failed.
  - So every GLBENCH figure so far, 55ce327's 4.46 and 3.51 fps included, measured a stuck engine drawing nothing.
    The "220 ms floor" was this wait, not the clock: the change to the waits (df75fa1) helps the waits but wasn't
    its cause.
- **SISTRI never stuck it**, though its `clear()` also fills colour and depth with the 2D engine while 3D is on.
  Its clears come once a case, after the frame has been read back for comparison, not between frames. Which
  difference matters is what `clearmix` is for.

**What changed:**
- **Clears go through the 3D engine** (`sis_3d_clear`, new in the layer): two flat, untextured, unblended triangles
  over the scissor's rectangle.
  - Colour is written by ROP COPY, or kept by NOP when only depth is cleared.
  - Depth is written at the clear depth with the test ALWAYS.
  - The caller's state is put back after.
  - Its coverage under the chip model is exactly the rectangle; checked for four rectangles, from 1x1 to the
    whole screen.
  - With 3D on, the back end now never uses the 2D engine. `DGL_SIS6326_CLEAR=2d` brings the 2D fills back, for
    comparison. 8-bit modes keep them, since there is no 3D there.
- **A stopped engine is brought back mid-run.** At each draw and clear, a stopped engine (`sis_dead`) gets the
  recovery steps, a DGL-WARN line naming the step and the count, and every register sent again.
  - If no step works, DGL-ERR gives the reason and registers and the program ends (exit 3), as the R300 back end
    ends on a stuck engine: no more benchmarks run on nothing.
- **The device's `idle()` reports idle once the engine has stopped,** since nothing will finish: no 200 ms drain a
  frame.
- **The host test** checks the 3D clear's registers, and the caller's state after it.

**SISTRI `clearmix`** (`SISTRI clearmix [cmframes=N]`, 2000 frames by default) uses the device's layout. Each
frame: a clear, 30 textured, Z-tested triangles into the hidden buffer, the engine waited for, then a swap by the
display start and the retrace. The variants:

| Variant | Colour clear | Depth clear | Note |
|---|---|---|---|
| `cm-2d` | 2D | 2D | the back end's old way |
| `cm-2d-noswap` | 2D | 2D | no swap |
| `cm-2d-z1mb` | 2D | 2D | the depth buffer at 1 MB, SISTRI's place |
| `cm-2d-sync` | 2D | 2D | both engines waited for, then 1 ms, before the fills |
| `cm-2d-colour` | 2D | 3D | |
| `cm-2d-z` | 3D | 2D | |
| `cm-3d` | 3D | 3D | the back end's now |

A variant passes when its frames go by with the engine never stuck. When it sticks, a SISTRI-CM line gives the
frame and the registers, the recovery steps run, and the next variant starts.

### 8284 D31 is set by 3D drawing, not by a hang (2026-12-11, 380ea39's runs)

**What the runs showed:**
- **clearmix:** all seven variants passed 2,000 frames, never stuck, the 2D clears included. `cm-2d` took 48.6 s
  and `cm-3d` 67.2 s, so the 3D clear costs about 9 ms more per 640x480 frame.
- **GLBENCH** drew all through (triangles every second) but "stopped" and "recovered" 518 times, at 1.62 fps.
  - The first stop read 82AA 8030, 8284 8012C000.
  - Every later stop read 82AA A231, 8284 803EFF00: the state step 4's own expansion leaves.
  - The job was killed at run.py's 1,200 s limit, in the middle of 3D drawing.
- **After the kill:**
  - SR05 was open, SR27 70h, SR2C 7Eh, and SR39 D2 on. SR20/21 read E0h/9Bh, which is normal after any VBE set.
  - The BIOS's 4F01 then called all 44 modes "not graphics + LFB", so GLQuake and SISRESET found no
    640x480x16 mode.

**What it means:**
- **No 2D command touches the texture heap.** The back end writes textures with the CPU through the 8 MB window
  (`sis_tex_load`), and the device has no 2D path above 4 MB.
- **8284 holds the last 2D destination.** In GLBENCH that is the device's open-time depth fill (12C000h) before the
  first stop, and the recovery's own expansion (3EFF00h) after.
- **D31 is set between 2D commands.** It came back set after each recovery had cleared it, with 3D drawing the only
  work in between. So 3D drawing sets it, and only an expansion clears it.
- **It isn't a hang.** 82AB said idle with an empty queue throughout; the layer read D31 as busy, waited a second,
  "recovered", and went round again.
- **The earlier stops had the same cause.** That includes the stuck engine that passed from program to program.
- **X.Org reads D31 only right after its own expansions.**

**What changed:**
- **The busy test** (`queue.c`): D31 counts only while an expansion of ours is out (`sis_ece_pending`, set when one
  is issued and cleared once D31 reads clear). Seen set otherwise, it is counted (`sis_ece_stray`) and left alone.
  The recovery's idle test is the same rule. The host test covers both cases.
- **Clears:** the back end's default is the 2D engine's fills again. clearmix proved them, and they are ~9 ms a
  frame quicker. Before them, and before the device's open-time clears, a D31 left by 3D drawing is cleared by
  step 4's expansion (`sis_ece_flush`), so the fills start from the state clearmix tested. `DGL_SIS6326_CLEAR=3d`
  gives the 3D engine's rectangle.
- **The device's DGL-SIS6326 line** now also gives `stray_d31=` and `d31_flushes=`.
- **A killed program's leftovers:** at `sis_map`, in text mode (the BIOS data area's mode 0-7), registers not as
  the BIOS's own text mode has them are written so, before any BIOS call, and put back so at `sis_unmap`.
  - The registers: SR05 open, SR27, SR2C, SR3C D[1:0], SR39 D2, SR2F D4, SR0B D[6:5] and D0, SR06 D[7:6].
  - Logged as DGL-SIS6326, or `<NAME>-LEFTOVERS` in the probes. SR20/21 stay as found.
- **SISTRI `heapcheck`** (also last in a full run): a 128x128 texture is written by `sis_tex_load` to 480000h,
  52C000h, 600000h and 7C0000h. Each one's low-4 MB twin (4 MB down) holds a pattern first. It passes when every
  twin is unchanged and every texture reads back right.

**For GLOS's session-end guard,** the BIOS's own text-mode state on the P3's SiS 6326 (index 3C4h, data 3C5h).
This is no longer needed: GLOS's guard reads the values itself at start-up (SR20/21/27/2C/39 = 00h, SR0B = 04h,
SR05 = 21h on the P3).

| Step | Write |
|---|---|
| Unlock | SR05 = 86h |
| Queue, engine registers, logical width, start | SR27 = 00h |
| Turbo Queue base | SR2C = 00h |
| Queue split | SR3C &= FCh |
| 3D engine | SR39 &= FBh |
| Fast page flip | SR2F &= EFh |
| MMIO window, CPU-driven BitBlt (text mode 04h) | SR0B &= 9Eh |
| Linear window, hardware cursor (text mode 00h) | SR06 &= 3Fh |
| Lock | SR05 = 00h (reads back 21h) |

SR20/21 can stay: E0h/9Bh after any VBE set, 00h/00h after a boot, and the BIOS works with either. SR00 stays 03h.

### GLOS's machines: the window mark (2026-12-11)

The P3's GLOS (main, API 2.22) runs a DOS program without GLOS's window mark in an NDOS machine. That machine's VGA
ports (3C4h/3C5h and the rest) are virtual until it goes full-screen. SISTRI ran in one: it read SR0C as 0, sized
the card at 1 MB, and its restore "passed" against the fakes.

**The mark.** Every raw-register program now carries it: SISPROBE, SISTWOD, SISFLIP, SISCURS, SIS8MB, SISMMIO,
SISRESET, SISTRI0, SISTRI and RGDEV. GLOS then runs each one in the system VM with the card's own ports.
- The mark is DOS-GL's own (`gl/src/dgl/glos.c`): "GLOS-GLW", a NUL, then version 1, in `.data`, kept by `used`.
- It lives in `tests/sis/sisrun.c` (every probe but SISPROBE), `tests/sis/sisprobe.c` and `tests/rg/rgdev.c`.
- `make glw-check` builds the ten programs and fails if any lacks the string. No message contains it, so the count
  comes from the mark alone.

**A virtual VGA's registers stop a program.** The check is `sis_regs_real` in the layer: after the unlock (SR05 =
86h), SR05 must read A1h and SR0C must not be 0. On the P3's card SR0C reads 56h.
- `sis_map` returns -2 when the check fails, before it writes anything, and `sis_virtual_why` says what was read.
- The device's probe and open fail with "SiS 6326 registers not reachable: ...".
- The probes fail their `map` test with the same text. SISPROBE fails a `regs` test, puts its locks back and skips
  the scanline counter, the decoding and the VBE list.

### The first real scores, and a machine's probe (2026-12-11, 39eb33a's runs)

**What the runs showed:**
- **The probes all passed.** SISRESET read SR0C 56h through the card's own ports with the engine idle each time;
  heapcheck and clearmix passed 21/21, SISTRI0 16/16 and SISTRI 97/97.
- **GLBENCH:** Canyon 9.89 fps, Toy Town 4.77, with no stops, `stray_d31` 0 and `d31_flushes` 0.
  - Canyon spent 89.7 of its 101 ms a frame in submit, Toy Town 195 of 210, about 30,000 triangles a second.
  - Canyon: ~12,500 triangles, ~1,300 queue waits, ~750,000 polls and ~10,000 clock reads a second. That is about
    60 polls a triangle and 580 a wait: the CPU mostly waits for room while the chip draws.
  - Toy Town: ~9,650 triangles, ~2,000 waits, ~250,000 polls and ~1,900 clock reads a second, about 26 polls a
    triangle, yet the same share of the frame in submit. So more of its time is the CPU's own.
  - Toy Town's resident textures moved between 3,522 and 4,050 KB from second to second while the program uploaded
    nothing (`tex_kb_frame=0.0`). Its textures don't fit the 4 MB heap, so the oldest-first eviction wrote them
    again every frame, each upload level waiting for the engine to go idle first.
- **GLQuake** ran in an NDOS machine. The device's probe read the sequencer before anything of the card was mapped,
  saw the virtual VGA and refused, and DOS-GL drew in software (0.94 fps).

**What changed:**
- **The card taken first** (`sis_take`): BAR1 and BAR0's first 64 KB are mapped before any register or VBE mode is
  read. GLOS gives a program in a machine the card's own ports with its first mapping of the card.
  - The device's probe takes the card and keeps it for the mode list and the open. `sis_map` takes it too, and
    `sis_unmap` lets it go last, after the registers are put back.
  - The probes take it before they list the VBE modes; SISPROBE before it reads the mode in force.
  - Only then are SR05/SR0C judged (`sis_regs_real`); still virtual, the program stops as before.
- **The texture heap's second region:** beside the upper 4 MB, the low 4 MB's rest. At 640x480x16 with two buffers
  and Z that is 1C2000h-3E0000h, 2 MB more, for 6 MB in all.
  - The device gives it as `low_heap_off`/`low_heap_end` (none when a heap size is asked for).
  - The back end hands both regions to the allocator (`dgl_vram_init2`), whose gap between them is a used block
    that is never freed, so no block spans it. The host test covers the gap and churn in both regions.
- **Stage timers** for a PROF build (`make -C gl lib PROF=1`; DGL-PROF lines with `DGL_STATS=2`). The Matrox
  set-up's stage names are reused:

| DGL-PROF field | What it times on the SiS 6326 |
|---|---|
| `splane` | `sis_tri`'s arithmetic: sort, direction, gradients, the span start's centring |
| `sinc` | `sis_tri`'s register writes |
| `strap` | the state registers (`emit`) |
| `fifo` | the waits for the queue's room (`room`, DGL-PWAIT `fifo=`) and for idle (`sis_sync`, DGL-PWAIT `flush=`) |
| `proj`, `clip`, `setup` | the back end's projection and culling, the clipper, the loop around `sis_tri` |
| `tex` | texture uploads (the idle waits in them go to `fifo`) |
| `flip`, `vsync` | the display start, the wait for the retrace |
| `wr`, `fiford` | register writes, TSTATUS reads |

- **DGL-MICRO** (PROF build, `DGL_STATS=3`, at start): what one register write, one TSTATUS read and one clock read
  cost in cycles, so the DGL-SIS6326 line's poll and clock-read counts can be read as time.

### SI6 notes: where Canyon's time goes (2026-12-11, a4997dc's runs)

**The runs on a4997dc:**
- GLQuake ran in a GLOS machine on the SiS: demo1's 969 frames in 121.4 s, **7.98 fps**. The only warning was depth
  16 asked for and 15 given.
- GLBENCH: Canyon **9.71 fps** (submit 89.6 ms), Toy Town **6.13** (from 4.77; submit 147 ms). DGL-TEX read 0
  evictions and 0 uploads a second: the low 4 MB's region ended Toy Town's re-uploads.

**GLBPROF on Canyon** (`DGL_STATS=3`; a second's stages in units of 1,024 cycles; the P3 at 451 MHz):

| Stage | K cycles | Share | What it is |
|---|---|---|---|
| fifo | 186,919 | 41.4% | waits for the queue's room (153,733 in 1,395 waits) and for idle (10,120 in 40) |
| sinc | 104,503 | 23.2% | `sis_tri`'s register writes: 284,452 a second, 23 a triangle |
| app | 39,626 | 8.8% | GLBENCH's own |
| vsync | 26,857 | 6.0% | the swaps' waits for the retrace |
| splane | 26,651 | 5.9% | `sis_tri`'s arithmetic |
| swap | 25,109 | 5.6% | the rest of SwapBuffers, mostly the statistics lines themselves at `DGL_STATS=3` |
| xform + proj | 38,672 | 8.5% | DOS-GL's transform; the back end's projection, culling and fog |
| setup, valid, strap, clip | 2,930 | 0.6% | |

DGL-MICRO, from idle: a register write 153 cycles, a TSTATUS read 1,400, a clock read 1,057.

**What the counts say:**
- **A wait** is about 113,000 cycles (250 µs). Polls ran 744,014 a second, nearly all inside the waits, so each poll
  (one TSTATUS read and the loop around it) took about 216 cycles (0.48 µs), not DGL-MICRO's 1,400. DGL-MICRO ran
  at start, before 3D was on; a TSTATUS read is evidently slow with the 3D engine off. That is to be measured again
  after `sis_3d_begin`.
- **A write while drawing** costs about 367 cycles (0.8 µs): sinc's 107 M cycles less one TSTATUS read a triangle,
  over 284,452 writes. That is 2.4 times DGL-MICRO's idle figure: the chip takes writes slowly while it draws.
- **11% of triangles wait** (1,395 of 12,374 a second), each for about 250 µs. At this chip's fill rate that is
  some thousands of pixels: Canyon's large ground and sky triangles. A textured, fogged triangle is 26 queue
  entries, and with the Turbo Queue off the 3D queue holds 32. So the CPU can't be more than about one triangle
  ahead: behind a large triangle it waits for nearly all of its drawing.

**My reading:** the fifo time is the chip drawing large triangles. The CPU can't run ahead of it, because the queue
holds one triangle. The polls probably don't slow the chip: TSTATUS is a register of the chip's host interface, and
the engine draws from its own memory. That is not proven. One experiment settles it:
- **The poll throttle:** after each poll that finds no room, N µs of CPU-only work before the next read, at N = 0,
  1, 2, 4 and 8.
  - If the chip is the limit and reads don't slow it, the frame time stays the same. Only the overshoot grows, at
    most N/2 a wait: 3 ms a second at N = 4.
  - If the reads slow the chip, the frame time falls as N grows, until the overshoot takes over.

**The next speed steps, by measured share:**
1. **Run ahead of the chip** (fifo 41%). Let more than one triangle queue:
   - the Turbo Queue with its limit just under where triangles were lost (about 64 units: two triangles), so the
     next triangles' transform and writes overlap a large triangle's drawing;
   - qdiag finds the loss-free limit first.
2. **Fewer writes a triangle** (sinc 23%; 0.8 µs a write while drawing).
   - Strips and fans share two vertices with the triangle before. With the slots rotated through TPRIMSET's FROM
     fields, only the new vertex's 8 registers, TPRIMSET and TEND are written: 10 writes, not 26.
   - That needs the fire on a slot other than C's ARGB (TPRIMSET's fire field: only FIRE_ARGBC is used now), to
     be tried on the P3.
   - It would also let the 32-entry queue hold three triangles.
3. **The poll cadence**, if the throttle shows the reads cost the chip time: a first wait sized from the triangle's
   area.
4. **The swap** (vsync 6%): the retrace waited for before the next frame's first drawing rather than inside the
   swap, or a third buffer.
5. **DOS-GL's own** (xform + proj 8.5%, splane 6%): small next to the above; after them.

## SI5: Glide's back end (built 2026-12-11; results follow after the bench runs)

`glide/src/backend/sis/sis6326.c` (`mg_sis6326_backend`), on the ViRGE's and the Savage4's shape, is probed in
`glide/src/glide/sst.c` after the Savage4. The layer was already in the OVL (`HAL_OW_RG`); `check-clib` passes.

- **The window:** the BIOS's 565 mode at the Voodoo's 2048-byte pitch where it fits (640x480 and 800x600 with two
  buffers and Z), so LFB locks go straight into video memory. Otherwise the mode's own pitch, with every lock
  through the core's shadow (`MGL-WINOPEN ... lfb=direct|shadow`). Double buffered; textures in the device's heap
  (the upper 4 MB).
- **Depth:** the aux buffer is Z16, of which the chip keeps 15 bits.
  - The Voodoo's 16-bit depth (`ooz`, or the W code) is stored halved; compares are on the halves (W's reversed).
  - For the LFB the depth buffer is doubled in place before the core reads or writes it (`lfb_access`). It is
    halved back at `lfb_done` after a write, or before the next drawing, clear or swap (reads have no
    `lfb_done`). The low bit of a depth written through the LFB is lost.
- **Clears** by the 2D engine (a D31 left by 3D drawing cleared first, as DOS-GL's), the depth's value halved.
  **Flips** by the display start, then `swap_interval` retraces.
- **Triangles:** Glide's clip window is the chip's scissor. Only vertices beyond DOS-GL's guard band (1.5 screens
  either side, proven by its conformance) are clipped on the CPU first.
  - The Voodoo's level per triangle (`share.c`: one level bound, pieces where the level or table fog changes); one
    filter a piece by the Voodoo's choice at its centre; the clamp the chip's own.
  - The positions as snapped (the layer's half pixel makes the chip's whole-pixel samples the Voodoo's centres),
    then 3/64 of a pixel up and left for the fill rule's ties (the sweep below), the texture moved back along its
    gradients as the Savage4's is. The option `sis_bias=X,Y` (64ths of a pixel, in `MGAGLIDE`) tries others.
- **The combines on the texture environment** (`SIS_ENV_RAW`). Its colour is the texel, the vertex's colour,
  their product, or DECAL's blend by the texel's alpha; its alpha the texel's, the vertex's or their product. The
  vertices carry what the core's combine units work out there, and the specular add is Glide's "+ local":
  - no texel in the combine: the core's whole combine at the vertices (exact);
  - f x texel: the texel (f = 1) or the product with f at the vertices; "+ local" and "+ local alpha" by the
    specular add;
  - f x texel + (1 - f) x local: DECAL with the local as the vertex's colour when f is the texel's alpha (exact);
    the product plus (1 - f) x local by the specular add when f is the vertex's;
  - alpha: the texel's, or the texel's times f at the vertices;
  - approximated and said once: subtractions of the local, a texel factor on anything but the texel, inversions
    of a combine with the texel, other alpha combines of the texel's and the vertex's.
- **Gamma:** Glide's ramp goes into the DAC's 24-bit palette for direct colour (`sis_gamma_ramp`; see SI5 on the
  P3 below).
- **Blending:** every factor (DST_ALPHA as one and ONE_MINUS_DST_ALPHA as zero: a 565 buffer has no alpha, as the
  Voodoo without an alpha buffer); `GR_BLEND_PREFOG_COLOR` drawn as the source's colour, said once. The alpha test
  is the chip's. Fog by a factor per vertex (table fog split as above); MULT2 and ADD2 as the Savage4's.
- **Chroma key:** keyed texture variants (the key's texels alpha 0), with the texel's alpha brought into the
  environment's alpha and the alpha test greater than 0. The SiS's transparency range (its colour key) isn't used:
  no probe has tried it yet.
- **State:** sent only when it changes (each of the layer's setters sends every state register again before the
  next triangle). Pieces of one triangle at different levels do change it.
- **A stopped engine:** the layer's recovery steps (said, up to 8 times). If none works, nothing more is drawn,
  said once; the game keeps running.

### SI5 on the P3 (2026-12-11, 85dd05b)

**Glide in a GLOS machine:** `MGL-CARD SiS 6326 ... family=sis6326`,
`MGL-WINOPEN 640x480 ... pitch=1024 ... z15 ... heap=4194304 lfb=direct`,
`MGL-WINCLOSE ... sync_timeouts=0 recoveries=0`. The take-first fix worked under DOS/4GW too.

**The replays both passed** at the usual tolerance: GTA's 295 frames and Screamer Rally's 300. The only warning
was the missing gamma ramp.

**Conformance: 22 of 27 passed.**
- **t04** (0.18%) and **t08** (0.05%): the fill rule's ties.
  - t04's triangle with its vertices on pixel centres lost its top row and left column and gained a pixel right of
    its diagonal. t08's 160 pixels are all extra, on right and bottom edges.
  - So where a sample lies exactly on an edge, the chip draws it on the right and bottom edges, the opposite of the
    Voodoo's top-left rule.
  - A shift up and left smaller than any other sample's distance from an edge turns every such tie the Voodoo's
    way; how small the chip's own precision lets it be is for the `sis_bias` sweep.
- **t07** (12%): W-buffering in the chip's 15 bits. Pairs of far triangles tie, and some far tips weren't drawn at
  all: the linear 1/w there is 1, which halved fell to the cleared 0.
  - W is now halved upward, so those tips stay above the clear.
  - The ties are the precision every card with a 16-bit aux buffer shows (TNT2, Rage 128, Radeon, Savage4: all
    ungated). In the `sis` class: not gated.
- **t13** (cells 12 and 13 only): TEXTURE_SUB_ITRGB, a subtraction the environment hasn't; and
  CCRGB_BLEND_ITRGB_ON_TEXALPHA, the constant and iterated colours blended by the texel's alpha, which no
  environment takes, and which isn't the documented blend on the retail Voodoo either. Both are approximate in the
  class, as on the G200, TNT2 and Rage 128. Its other 22 cells are within tolerance.
- **t22**: the display captured. The P3 has no capture device, so its frames are missing and it fails, as on every
  card in bench runs. The class says why.
- Judged again on the frames returned, with the class: t07 and t13 pass.

**Gamma:** the data sheet's SR07 D2, when clear, turns on a 24-bit palette for direct-colour modes, whose data is
then 8 bits through 3C8h/3C9h. The P3's BIOS leaves it clear (SR07 60h in text mode).
- `sis_gamma_ramp` clears it and loads Glide's ramp for all three guns, laid out as X.Org's loader lays it out for
  15- and 16-bit modes (a 5-bit component's eight entries, a 6-bit one's four). The layout holds whichever way the
  DAC widens a component.
- SR07 is now among the registers `sis_unmap` puts back.
- The back end loads the identity again at `win_close`.
- Glide's default gamma is 1.7, so Glide games now look as bright as on a Voodoo. Only the screen changes; the
  frames compared don't.

### The fill rule's shift and the replays' numbers (2026-12-11, 6316c8c's runs)

**The `sis_bias` sweep** (pixels out of tolerance; t04 passes under 154):

| Shift (64ths, x,y) | t04 | t08 |
|---|---|---|
| 0,0 | 556 | 160 |
| -1,-1 | 209 | 0 |
| -2,-2 | 158 | 0 |
| **-3,-3** | **133** | **0** |
| -4,-4 | 139 | 0 |
| -6,-6 | 282 | 0 |

- **-3,-3 is now the default.**
- What remains of t04 is in its fan (66) and its strip (57). As the shift grows the strip improves (94, 57, 25 at
  -2, -3, -4) and the fan gets worse (52, 66, 89).
- Within each, the pixels lie on steep, shallow and diagonal edges alike, so the two regions pull against each
  other rather than the two axes. A shift of -2,-3 or -3,-2 would land between the -2,-2 and -3,-3 totals.
- The rest is the Voodoo's edge evaluation in sixteenths of a pixel against the chip's own, which no single shift
  matches (the ViRGE's and the Radeon's notes in the manifest).

**With -3,-3:** t07 passes (its far tips drawn; not gated in the class anyway) and t13 passes (cells 12 and 13
approximate in the class).

**The replays with -3,-3** against the emulated Voodoo's frames (`tools/games/replay.py`'s comparison: tolerance 40,
5%, edges masked; the references from RetroGPU's regress-gta and regress-sr runs, the same traces):

| Replay | Frame | Pixels beyond 40 | Share |
|---|---|---|---|
| GTA (gta-voodoo-300) | 60, 150, 240, 295 | 3 each | 0.00% |
| Screamer Rally (sr-389) | 60 | 0 | 0.00% |
| | 150 | 216 | 0.11% |
| | 250 | 632 | 0.27% |
| | 300 | 243 | 0.11% |

- All pass. Screamer Rally's differences are scattered texels in the trees' foliage (texture sampling).
- The Savage4's were GTA every pixel within 40, and Screamer Rally at most 0.23%.
- No `sync_timeouts` or recoveries, and no gamma warning.

## SI6: speed (2026-12-14)

The lane was first brought up to date with main (c18dd46: main's windowed GL W0/W1, the clock's API, x87 maths; the
back end's fog now calls `mga_expf`). Main's x87 change had also broken every PROF build of `libGL.a` (the Matrox
back end's DGL-MICRO called `lrint`); 2f775d3 fixes that. GLOS Bench is at scorever 3 (37246f1). Canyon's content
has changed since a4997dc's runs, so its figures start again here.

Every figure below comes from the P3 (Pentium III 451 MHz, native GLOS, the Dec 11 kernel): GLQuake runs in a GLOS
machine, GLBENCH in the system VM, the Glide replays (GLPLAY) in a machine. Each idea was measured against the build
before it.

### The baseline and where the time goes (2f775d3)

| Program | fps |
|---|---|
| GLQuake demo1 640x480x16 (`-fixedtime`, `DGL_VSYNC=0`) | 8.01 |
| GLBENCH Canyon (GCANY) | 10.02 |
| GLBENCH Toy Town (GTOWN) | 6.30 |
| GTA replay (gta-voodoo-300, 294 frames) | 13.1 |
| Screamer Rally replay (sr-389, 299 frames) | 10.3 |

**GLBPROF on Canyon** (`DGL_STATS=3`):

| Stage | Share | What it is |
|---|---|---|
| fifo | 41.8% | waits for the FIFO's room: the chip drawing |
| sinc | 20.9% | register writes, 23 a triangle: 350 cycles each while the chip draws, 150 when it is idle |
| app | 8.7% | GLBENCH's own |
| vsync | 7.5% | the swaps' waits for the retrace |
| splane | 5.7% | `sis_tri`'s arithmetic |
| xform, proj | 9.6% | DOS-GL's transform; the back end's projection |
| swap | 4.9% | mostly the statistics lines |

**How much of the frame is the chip's own.** One run put an idle wait after every triangle
(`DGL_SIS6326_QM=sync`).
- Those waits came to 59% of a 130 ms frame, against the poll discipline's 113 ms (both PROF builds).
- So the chip's own drawing is at most ~77 ms of the frame. Polling, it sits idle at least ~30% of the time, while
  the CPU transforms and runs the program: the FIFO holds one triangle, so the CPU can't run ahead.
- A deeper queue (the Turbo Queue) could be worth up to ~1.4x if the overlap were complete. That made the Turbo Queue
  the first thing to try again.

### What was tried

| Idea | Commit | Measured | Kept |
|---|---|---|---|
| A third colour buffer | 4772034 | GLQuake 8.01 → 8.59 (+7.2%), Canyon 10.02 → 10.87 (+8.5%), Toy Town 6.30 → 6.69 (+6.2%); frame CRCs the same | yes |
| A poll throttle | 080fe81 (taken out: 19f97d3) | 3,600 cycles between failed polls: Canyon 10.87 → 10.86 | no |
| The Turbo Queue | f565278, 59b52f7 (probes) | wrong frames under every discipline and setting | no |
| The span fix skips constant bytes | 7656cbc | Canyon 10.87 → 11.07 (+1.8%), Toy Town 6.69 → 6.83 (+2.1%); CRCs the same; Screamer Rally 10.3 → 10.4 | yes |
| Write-combining (GLOS's `MTRR LFB ON`) | 3ee4e68 (the list) | stores 9 → 45 MB/s; Screamer Rally 10.4 → 11.6 (+11.5%), GTA 13.0 → 13.4, GLQuake 8.54 → 8.72; frames the same | the card on the checked list |
| Sub-images in place | 7469b42 | GLQuake 8.53 → 8.56; whole lightmap uploads 12.6 → 0 a second, 241 → 39 KB a second | yes |

**The third buffer** (`hal/src/rg/sis.c`, `rg/tribuf.h` as the TNT2 device uses it).
- Until now every swap waited for the retrace, vsync or not, so the next frame wasn't drawn into the buffer still on
  screen.
- The chip's CRTC vertical counter, CR1C and CR1D[2:0] latched by a read of CR20, works: tribuf measured 525 lines
  and 16.76 ms a frame. In GLQuake's 969 swaps no start was overtaken and none written late.
- The buffer goes after the depth buffer, so A, B and Z keep their places. The low 4 MB's texture region starts
  after it: 1.5 MB at 640x480x16 instead of 2 MB, with the upper 4 MB beside it as before.
- DOS-GL asks for it unless `DGL_TRIPLE=0`, and it applies only to swaps without vsync. Glide asks for none (its
  games' swap intervals stay theirs).
- If the counter doesn't move as a frame's should, the device says `DGL-TRIPLE off` and keeps two buffers.

**The poll throttle.** It answered the a4997dc notes' question: TSTATUS reads don't slow the chip. Canyon's frame
time was the same with 0 or 3,600 cycles (8 µs) of CPU-only work between polls that found no room. Taken out again.

**The Turbo Queue.** Three SISTRI runs. `tqdiag` tries each setting: two screen-sized trilinear triangles with up
to 1024 marked TEXBORDER writes queued behind them, video memory then searched for the marks, then spilling bursts.
`tqfill` polls with ever more units in flight. `tqdrain` drains bursts of ever more units.
- **Where the overflow goes:** to SR2C's base, as set (3F0000h; 380000h when moved there). Each entry is 8 bytes:
  the data dword, after a dword holding the register in its low 13 bits and the data's high bits above them.
  1,024 writes put ~1,000 entries in memory; TSTATUS's room went 3776 → 2760.
- **Drawing with it on was wrong** under nearly every discipline:
  - poll at every limit from 64 units in flight up: 1,400 to 23,000 pixels wrong at small limits, ~120,000
    (triangles not drawn) at the queue's last unit;
  - drain (bursts from idle, then an idle wait) at 128 units and up, even at 64 for Gouraud cells.
  - Runs disagreed with each other: `tqdiag`'s first setting drew drain-256 right, while `tqdrain`'s fresh run drew
    it wrong.
- **No setting mended it:** the split (SR3C 0-3), the base, SR3D D7 ("62K") and SR34 D0 (the "hardware command queue
  threshold low" the P3's BIOS sets).
- The engine never stuck, and every register read back as found.
- So 3D keeps the Turbo Queue off (SI2's choice), and the CPU stays at most a triangle ahead. X.Org found the 6326's
  queue unusable for 2D too. `DGL_SIS6326_TQ`, `_TQCFG`, `_QM` and `_QLIMIT` stay as switches for trials.

**The span fix's constant bytes** (`hal/src/sis/tri.c`). The layer's centring of colour and fog worked out a
gradient, with a division, for each of eight bytes a triangle. A byte that is the same at all three vertices has no
gradient and is left as it is; the fog/specular word is skipped when it isn't sent. The bytes sent are the same, so
the CRCs are too.

**Write-combining.** SISWC (`tests/sis/siswc.c`, VWC's twin; SISWCM is the same without GLOS's window mark, so it
runs in a machine). It ran with GLOS's `MTRR LFB ON` and without it (df000000, 8 MB):

| | WC off | WC on |
|---|---|---|
| dword stores | 9 MB/s | 45 MB/s |
| 16-bit stores | 4 MB/s | 45 MB/s |
| reads | 8 MB/s | 6 MB/s |
| a 640x480x16 frame's rows | 66.6 ms | 17.0 ms |

- The same in the low 4 MB and through the 8 MB window, in the system VM and in a machine (even on the Dec 11 kernel).
- Exact both ways: the pattern read back after an I/O drain (1 MB at 2 MB and at 6 MB), the 2D engine's copies of
  blocks the CPU had just written, and the 3D engine's draws of a texture the CPU had just written (20 colours).
- GTA 13.0 → 13.4 fps and Screamer Rally 10.4 → 11.6, both with the same frame CRCs; GLQuake 8.54 → 8.72.
- The layer now asks for it where a program may set the MTRRs (`sys_wc_fb`, ring 0: plain DOS). `hal/src/mtrr.c`
  lists the card as checked. Under GLOS it is GLOS's setting: its automatic list skipped 1039:6326, and it has this
  evidence.

**Sub-images in place** (`tex_sub`). GLQuake's demo1 made a lightmap again whole about 13 times a second (240 KB a
second through 9 MB/s stores, each after an idle wait). Now only the rectangle goes in, where the copy is level 0
alone in a format its texels' alpha didn't choose. GLQuake's lightmaps are GL_LUMINANCE, so they qualify. On the
new kernel (7656cbc against 7469b42, `DGL_STATS=2` both): 8.53 → 8.56 fps, DGL-TEX's sub_full 12.6 a second → 0
(sub_fast 12.7), the KB uploaded 241 → 39 a second. Less than the stores' time promised; kept, as it is faster and
does less.

**The registers in a GLOS machine.** Programs in a machine (GLQuake, SISWCM) reported "SR07 00, found 60" at their
close. GLOS's answer: once a machine's program has set its text mode, the machine is a windowed text machine again
and 3C4h/3C5h aren't the card's (they read 0, and writes go nowhere).
- 92b2342 put SR07 back and read it before the text mode's set. The next register then showed instead ("SR3D 00,
  found 22", GLQuake on the new kernel).
- e1dec55: when SR05 reads 00 after the unlock, the layer leaves the card's registers to GLOS's guard, which puts them
  back at the session's end, and says so (`sis_restore_by_glos`). SISWCM in a machine then passed every test, its
  restore included. In the system VM and under plain DOS the read-back is as before.

**Depth read back** (`read_depth`, fbee3c5). Main's t80 (glReadPixels of GL_DEPTH_COMPONENT, RTCW's flares) came
with the merge; the SiS back end had no hook, so every read was GL_INVALID_OPERATION. It now reads the Z16 words:
7FFF (the far value) as 1, the rest as v / 32768.

### The final runs (GLOS main 935c5ecc, API 2.29: the P3 updated 2026-12-14)

WC was off by default on that kernel (GLOS's automatic list takes 1039:6326 from GLOS main 692ec0c3, a later
kernel). Each pair on the same kernel; where each ran from the serial logs (`GLOS-NDOS memory`: a machine;
`GLOS-SESSION memory ... nested=1`: the system VM).

| Program (where) | 2f775d3 | Final | |
|---|---|---|---|
| GLQuake demo1 (a machine) | 8.01 | 8.74 (92b2342) | +9.1% |
| GLBENCH Canyon (the system VM) | 10.03 | 11.08 (92b2342) | +10.5%, CRC 91d296ff both |
| GLBENCH Toy Town (the system VM) | 6.31 | 6.84 (92b2342) | +8.4%, CRC 7709e4b6 both |
| GTA replay (a machine) | 22,684 ms | 22,574 ms (e1dec55) | +0.5%, frames the same |
| Screamer Rally replay (a machine) | 29,165 ms | 28,891 ms (e1dec55) | +0.9%, frames the same |
| GTA replay, WC on | | 21,805 ms | +3.5% on WC off |
| Screamer Rally replay, WC on | | 25,980 ms | +11.2% on WC off |

**The checks, with GLOS's `MTRR LFB ON`** (live, off again after):
- **DOS-GL's conformance at 16 bits** (e1dec55, the system VM): 83 of 84; the 72 tests of 12-11 as they were then
  (33 skipped for features the chip lacks, as before); of main's new ones t77, t79, t82 and t84 pass, t33, t34, t45,
  t53, t78, t81 and t83 skip. t80 failed (no `read_depth`); with fbee3c5's hook it passes (alone, the system VM,
  WC off): every part within 0.4 of its tolerance, no GL error.
- **Glide's conformance:** 26 of 27, as on 12-11; t22 is the capture-only test (no capture device on the P3).
- **The replays against the emulated Voodoo** (tolerance 40, 5%, edges masked): GTA 3, 3, 3, 3 pixels beyond 40 at
  frames 60, 150, 240, 295; Screamer Rally 0, 216, 632, 243 at 60, 150, 250, 300. Both pass, as at SI5.

### What is left

- **The queue.** The CPU still can't run more than a triangle ahead. The one deeper queue the chip has loses
  triangles.
- **Register writes** (21% of Canyon) cost 350 cycles each while the chip draws. Burst writes through write-combining
  on the register BAR would need ordering by SFENCE and GLOS's say-so; not tried.
- **Slot rotation** for strips and fans (10 writes for a triangle instead of 26) doesn't fit the span fix: each
  triangle moves its vertices' colour and texture by its own gradients, so a shared vertex can't keep one value.

## GLOS's desktop and IRQ 9 (2026-12-17)

GLOS's desktop at 640x480x16 left the P3 without a network twice: on 2026-12-15, then step by step on 2026-12-17
(GLOS 935c5ecc, API 2.29, COM1 logged with `glos log sync on`). The SiS 6326 isn't the cause:

- **The VBE side works.** The BIOS's first 4F15h (DDC) read the monitor's EDID in under a second, its 4F01h listed
  24 modes, and the desktop's 4F02h set mode 111h (640x480x16, pitch 1280, linear frame buffer df000000).
- **The network died with the sound card, not with the mode set.** The log showed `GLOS-DISPLAY on mode=111`, then the
  mixer's `GLOS-CMI start`. Within 130 ms the CMI8738 stopped interrupting (149 to 160 interrupts, then
  `GLOS-AUDIO kick ... irr=0000 isr=0104 imr=08b8`), and the Rhine stopped answering: pings were lost from the same
  second, while TX still sent the log stream. The kernel lived: the desktop's clock ran and the keyboard answered.
- **Both cards share IRQ 9 (level-triggered):** the CMI8738 (00:0c.0) and the Rhine (00:12.0). Earlier P3 network
  deaths, on 2026-12-14 after a plain reboot and during APITEST's audio cases, also followed the CMI8738's playing.
  DOS-GL's runs, which write the frame buffer hard but leave the CMI8738 idle, never lost the network.
- **The ELCR stays level.** ELCRPROB (`tests/sis/elcrprobe.c`, GLOS's system VM, `--direct`) read 4D0h/4D1h as found
  (0600h: IRQ 9 and 10 level), after 4F01h, after 4F02h with BX = 4111h, and after mode 3: 0600h each time.
- **What GLOS owes:** the line's state when the CMI8738 starts on a line shared with the network card. This is GLOS's
  interrupt sharing and audio code, not this layer's.
- **The two can't be separated on this board.** The onboard CMI8738 is wired to the same PCI interrupt as slot 3, the
  only slot the Rhine works in. Changing the slot's IRQ in the BIOS moved both cards together to IRQ 11.
- **With the CMI8738 off** (the owner, in the BIOS setup), the Rhine is alone at 00:12.0 on IRQ 9, the ALi OHCI on
  IRQ 10, and the ELCR still 0600h. GLOS's desktop then ran clean on the SiS 6326 (2026-12-17, 935c5ecc, COM1 and
  pings logged):
  - mode 111h;
  - the demonstration's windows;
  - `glos desk bench 20`: 185.8 ms a frame with effects off, 265.9 ms on;
  - `glos display off`;
  - no ping lost in 698.

  Those frames are CPU writes to an uncached frame buffer: this kernel leaves the card's write-combining off
  (`GLOS-MTRR wc skip card=1039:6326`, an "unchecked card" until GLOS main's 692ec0c3). SISWC measured a full frame
  at 66.6 ms without write-combining and 17.0 ms with it. The 2D attach's engine would draw the rest.

For GLOS's 2D attach on this card (the `sis` family), from SI0-SI6 above:

- **The low 4 MB only:** the display, the 2D engine and the cursor wrap at 22 bits. VBE says 4096 KB, against SR0C's
  8 MB.
- **The BIOS's own state for its calls:** SR05's lock, SR0B's MMIO bits and SR27 D[7:4].
- **After a VBE mode set:**
  - SR21 = 9Bh (the 8 MB window);
  - MMIO decodes only in a graphics mode, with SR0B D[6:5] = 11 and SR27 D6.
- **The engine:**
  - no Turbo Queue;
  - idle before each command;
  - mono rows padded to 8 bytes;
  - bounded waits;
  - SISRESET's steps for a stuck engine (8284 D31): now `hal/src/rg/settle.c`'s SiS entry (below, "The attach").

## The attach (GLOS's desktop through its loadable sis module, 2026-12-18)

GLOS's desktop draws through a family's 2D engine, the family's code a loadable kernel module (GLOS's
`docs/v1/desktop-2d-plan.md` and `loadable-drivers-plan.md`, K5): GLOS sets the mode, the module's start says by PCI
ids whether the card is its family's, and its attach puts the engine on GLOS's screen. The s3, 3dlabs and radeon
families' come first (`docs/s3.md`, `docs/3dlabs.md`, `docs/radeon.md`, "The attach"); the SiS 6326's is the fourth.

- **The API** (`hal/include/rg/sis_dev.h`, `hal/src/rg/sis_attach.c`):
  `const rg_device *rg_sis_attach(const rg_attach *a)`, `void rg_sis_detach(void)`,
  `int rg_sis_pci_match(unsigned vendor, unsigned device)` (1039:6326, the only SiS chip the layer knows) and
  `const char *rg_sis_attach_why(void)`, as the others'. Beside them the engine's surface rule,
  `int rg_sis_pitch_ok(uint32_t pitch_bytes, uint32_t bpp)` and `uint32_t rg_sis_pitch_bytes(uint32_t width, uint32_t
  bpp)` (a plain rule: a multiple of 8 bytes, at most 4088, so `gfx_mod`'s `pitch_mult` and `pitch_max` say it too;
  the call is there for GLOS's `pitch_ok` hook), `void rg_sis_attach_skips(uint32_t *calls, uint32_t *targets)` and
  `RG_SIS_SURFACE_END` (3E0000h). The input is `rg_attach`, GLOS's `struct gfx_attach` field for field.
- **What it does:** no BIOS, no mode set, no PCI configuration written, no standard VGA register written. The card is
  the 6326 whose BAR 0 holds `phys` in its low 4 MB, found by configuration reads (buses 0-7, function 0, class 03).
  Its registers (BAR 1, 64 KB) and the layer's own area of its memory (the low 4 MB's last 128 KB from 3E0000h: the
  staging for images and pictures, the Turbo Queue's place, the cursor's image) are mapped through the port's
  `sys_map_phys`; nothing more of its memory (`sis.top`, read through `sis_card()`, where DOS-GL's and Glide's builds
  have `sis.fb`). Reads first: a graphics mode (GR06 bit 0), the 3D engine off (SR39 D2), then the register window:
  it decodes only with SR0B D[6:5] = 11 and SR27 D6, which GLOS's own 4F02 doesn't set (the P3: SR0B 0Ch, SR27 00h
  after the BIOS's mode set), so the attach turns them on where they aren't, SR05's lock opened around the writes and
  put back as found (the drawing needs no open lock: SATTACH draws with it locked), as the s3 attach turns CR53 on.
  The window answering (82AA not ffff), the engine idle (82AB D6) within 100 ms, the Turbo Queue off if found on
  (SR27 D7: the engine loses work with it), 8284 D31 left by 3D drawing cleared by one expansion in the staging area
  (`sis_ece_flush`, as DOS-GL's device does at its open). `rg_sis_detach` waits for the engine, hides the cursor if
  its hooks showed it, puts SR27 D[7:6] and SR0B D[6:5] back as found (SR27's display start is the mode's) and
  unmaps; safe twice, and an attach detaches the one before.
- **The rule for every surface:** its pitch a multiple of 8 bytes up to 4088; its depth's bytes the mode's (the engine
  takes its depth from the mode: 15 and 16 alike); all of it below 3E0000h; at most 4096 x 4096; at 24 bits its first
  byte and its pitch multiples of 3 bytes from the card's memory's start (what SATTACH proved; the expansion below
  picks its colour bytes by place). Its first byte may otherwise be anywhere: the engine's addresses are bytes. The
  hooks can't refuse, so a target that breaks the rule turns the drawing hooks off until the next good one, each call
  skipped and counted (`rg_sis_attach_skips`), as the Permedia 2's and the Radeon's attaches do. A copy from another
  surface of the target's pitch whose pixels overlap the target's (two surfaces of one screen: GLOS's windows) goes
  through one frame holding both, so the layer's copy within a surface orders it (the Radeon attach's way).
- **Refused:** 32 bits (no 32-bit pixels in the 2D engine, no 32-bit mode in the BIOS), any depth but 8, 15, 16 and
  24, a screen past 4096 x 4096, a pitch short of the width or off the rule, an address in no 6326's BAR 0 low 4 MB, a
  screen reaching past 3E0000h, a 24-bit screen not a multiple of 3 bytes in, memory decoding off, a text mode, less
  than 4 MB on the card (the layer's area isn't there), the registers' mapping refused, the 3D engine on, the window
  reading ffff, the engine busy for 100 ms, the layer's area not mapped. Each with its reason, each leaving nothing
  mapped and the sequencer as found.
- **The device it gives:** `target`, `clip`, `fill`, `copy`, `copy_from`, `image`, `mono`, `cursor_load`,
  `cursor_colours`, `cursor_show`, `cursor_move`, `idle`, `sync`, `caps` (4 MB, 24-bit colour, a cursor), `info`,
  `surface`. Offsets count from `phys`. Images and pictures go through the staging area (the CPU's rows, then a blit
  or an enhanced colour expansion). The cursor is the layer's (`cursor.c`: 64 x 64, 2 bits a pixel), its image at
  `SIS_CURSOR_OFF` (3FFC00h) in the layer's area whatever offset the caller gives (the chip takes only an image whose
  address bits 17:14 are all set), its registers the sequencer's (SR05's lock opened around each hook). **Flags:
  none**: transparent mono is the expansion with the background's ROP leaving the destination, byte-exact at every
  depth (SATTACH counts the transparent pictures: about half).
- **24 bits (packed):** the BIOS lists seven 24-bit modes with a linear window (VBELIST below; 640x480 pitch 1920,
  800x600 2400, 1024x768 3072, 1280x1024 3840), no 32-bit ones. The data sheet's "16M-color" engine has
  source/destination and pattern/destination blits and colour expansion; X.Org's old-series code fills and copies at
  24 and turns its colour expansion off there; XFree86 3.3.6 says "the enhanced color expansion is not supported by
  the engine in 16M-color graphic mode". On the card: fills, copies in all four directions, copies between surfaces
  and images byte-exact at 24 at once; the enhanced expansion misdrew (SISTWOD 24 `monocases`: each byte of a pixel
  took its own bit and its own byte of the foreground or background colour, a set pixel coming out c3 92 56 for
  foreground c38a21 over background 569234). So the engine expands a bit a byte at 24 bits, and the layer now sends
  each pixel's bit three times there (`engine2d.c`): 126 of 126 `monocases` right, opaque and transparent, widths 1 to
  636, then SISTWOD 24 and SATTACH 24 byte-exact, seeded and long runs too. 24-bit desktops can be offered on the
  SiS 6326 (both conditions hold); the monitor's picture at 24 bits isn't checked by any readback.
- **The layer's changes for it** (DOS-GL's and Glide's SiS devices draw through them too; SISTWOD 8, 15, 16 re-proves
  them): `engine2d.c` takes 24-bit targets (three bytes a pixel, the colour's low three bytes, mono's bits tripled),
  and writes the staging area a row at a time from the caller's pixels or bits, the same dwords in the same order as
  before, without its 64 KB band buffer (a module has no room for one; libGL.a's and the OVL's bss lose it too);
  `sis_card()` finds the layer's area through `sis.fb` or the attach's `sis.top` (`engine2d.c`, `recover.c`,
  `cursor.c`); `sis_modes_24` (0 by default) lets `sis_list_modes` take the 24-bit modes for the probes; in GLOS's
  kernel (`MGA_GLOS`) the layer's waits are bounded by a count of polls too (its clock stands still with interrupts
  off); `no3d.c` stands in for the two names of `tri.c`'s that `chip.c`'s mode code reaches.
- **The settle and the drain** (`rg/settle.h`, `hal/src/rg/settle.c`; GLOS's kernel builds the file): `rg_engine_settle`
  and `rg_engine_drain` take 1039:6326 with BAR 1 (64 KB) as GLOS maps it. Idle: 82AB D6 clear, 8284 D31 clear, and
  with the 3D engine on (SR39 D2) TSTATUS's idle-and-empty bit; twice running. The settle drains (100 ms), then tries
  `recover.c`'s steps in its order, safest first, each until idle (50 ms each): 8284 written back; a one-row fill
  and an enhanced expansion in the staging area at 3EFE00h-3F0000h (commands only while the hardware queue reads
  empty, 82AB D7: never into a full queue); the 3D engine, the engine's registers and the Turbo Queue each off and on;
  the sequencer's synchronous reset. RESET when a step brought it back, DEAD when none did, UNKNOWN when the window
  reads ffff (text mode, or a program that ended put SR0B/SR27 back: nothing to read). The drain writes nothing to the
  engine: IDLE, DRAINED, DEAD; 8284 D31 set alone after the wait is 3D drawing's leftover, DRAINED. SR05's lock is
  opened for SR39 and the steps' writes and put back. `test_vramres` checks each path on a model (the P3's stuck
  engine of 2026-12-11 brought back by the expansion; a busy engine with its queue not empty sent no command; the 3D
  engine's status counted only with SR39 D2; the sequencer as found after every one); SATTACH runs both on the card.
- **The module** (`make kmod-sis`, `build/kmod/sis.o`): `hal/src/rg/sis_attach.c` and the layer's `chip.c`, `queue.c`,
  `engine2d.c`, `cursor.c`, `recover.c` and `no3d.c` (not `tri.c`, `tex.c`: the 3D, FPU code; `chip.c`'s BIOS and
  mode code is never called), each with GLOS's kernel flags, combined with `ld -m elf_i386 -r -S`. 26,747 bytes of
  code, 2,865 of read-only data, 48 of data and 1,408 of bss (31 KB: the layer's mono row, 512 bytes, in place of its
  64 KB band); R_386_32 and R_386_PC32 relocations alone.
  Its undefined names: `memcmp memcpy memset sys_delay_us sys_dos_alloc sys_inb sys_inl sys_map_phys sys_outb sys_outl
  sys_real_ptr sys_rm_int sys_time_us sys_unmap_phys sys_wc_fb`, every one in GLOS's `kernel/kexports.list` (the
  BIOS and VBE ones are `chip.c`'s, which the attach never calls). The host tier builds it.
- **Host:** `test_sis_attach` (the PCI ids and the rule, every refusal with nothing left mapped, the sequencer as found
  and no PCI write; the window's bits turned on and put back, the Turbo Queue found on turned off and back; the 8284
  D31 flush; the drawing through the hooks alone at 8, 15, 16 and 24 bits at the memory's start and 192 KB in, with a
  window inside the screen, against `sw2d.c` on `test_sis6326`'s model of the engine, now `tests/unit/sismodel.h`,
  which also models the register window's rule and the card's 24-bit expansion; bad targets skipped and counted; the
  cursor's image and registers, hidden by the detach); `test_sis6326` at 24 bits too.
- **SATTACH** (`tests/sis/sistwod.c` built with `SISTWOD_ATTACH`, as VATTACH is VTWOD): the BIOS's mode (the layer's
  4F02, no Turbo Queue), then SR0B D[6:5], SR27 D[7:4] and SR05's lock put back as the BIOS's text mode had them (as
  GLOS's 4F02 leaves the card), the test's mapping of the registers let go, the screen attached by its address, pitch
  and depth alone, SISTWOD's cases through the hooks alone (extent, the four copy directions, fills, copies, copies
  between surfaces, mono, images, mixed) plus copies between the screen and a window inside it at its pitch,
  overlapping both ways; at 15 and 24 bits the screen 192 KB in. Then targets the engine can't address, at 16 bits the
  cursor's hooks (the image and SR06/SR38/SR1E/SR1A-1D/SR14-19 read back), the detach (idle, unmapped, the window's
  bits and the lock as GLOS left them, the cursor hidden), and the settle and drain on the test's own mapping. First,
  ten screens it must refuse, and the settle and drain in text mode. `SATTACH [8] [15] [16] [24] [ops=N] [seed=N]
  [keep] [tq]`: `keep` leaves the window on and SR05 open (the attach writes no sequencer bit), `tq` the Turbo Queue
  on too.

**On the P3 (bench B, P3-450, SiS 6326 rev 0b 8 MB PCI, GLOS 935c5ecc API 2.29, onboard sound off, 2026-12-18):**

| Job | Result |
|---|---|
| GLOS's `VBELIST` | VBE 2.0, 4096 KB, 44 modes: bpp24=7 (320x200, 640x480, 800x600, 1024x768, 1280x1024, 640x400, 320x400, all with a linear window), bpp32=0, bpp16=11, bpp15=9, bpp8=11 |
| `SISTWOD 8 15 16 24` (row staging, before the tripled bits) | 49 of 51: 8, 15 and 16 bits all PASS; at 24 extent, the four copy directions, fill, copy, copy-from and image PASS, mono-24 and mixed-24 FAIL (the expansion) |
| `SISTWOD 24 monocases pads=8` (a bit a pixel, as at the other depths) | 1 of 126 cases right (each byte of a pixel took its own bit) |
| `SISTWOD 24 monocases pads=8` (tripled bits) | 126 of 126 cases right |
| `SISTWOD 24`, `SISTWOD 24 seed=7 ops=1500` | PASS each (291 pictures in the long mixed case, 169 transparent) |
| `SATTACH` | 69 of 69: map, refuse; 8, 15, 16 and 24 bits each mode, attach, extent, four copy directions, fill, copy, copy-from, copy-win, mono, image, mixed, bad-target, detach; cursor-16; engine, restore |
| `SATTACH seed=7 ops=1500` | 69 of 69 |
| `SATTACH keep 16 24` | 37 of 37: the window found on, nothing written to the sequencer, nothing put back |
| `SATTACH tq 8 16` | 37 of 37: the Turbo Queue found on (SR27 F0h), off while attached (70h), back at the detach (F0h) |
| `SISTRI0` then `SATTACH 16` in one job | PASS (the BIOS's mode set leaves 8284 D31 clear after 3D: the flush had nothing to do; it is the layer's, DOS-GL's device's at its open) |
| `SATTACH` (with the settle and drain) | 74 of 74: settle-text UNKNOWN and UNKNOWN; at each depth settle IDLE, drain IDLE, then after a whole-screen fill drain DRAINED (8284 untouched) and settle DRAINED; the sequencer as it was |
| `SISTWOD 8 15 16 24` (the final layer) | 51 of 51 |

Every run: the attach found SR0B 0Ch (8Ch at 24 bits), SR27 00h and SR05 21h, drew with SR0B 6Ch, SR27 40h and the
lock locked, and left 0Ch, 00h and 21h; the restore exact. Logs:
`out/bench/p3/{vbelist,sistwod-*,sistwod24-*,sattach-*}-*/`, kept in `~/bench-archive/p3/sisattach-2026-12-18/`. Two
changes came after these runs, host-tested only: the
24-bit guard (first byte and pitch multiples of 3: no surface of theirs broke it) and the attach's own waits ending
at once on a window reading ffff (GLOS's guard turning it off under an attached device).

- **What GLOS's glue needs** (its `kernel/gfx/sis_kmod.c`, the s3's twin, or 3dlabs_kmod.c's on GLOS's pm2desk
  branch; `GFX_KMODS += sis:N` and `KMOD_SIS_SRCS` as this Makefile's, built with `-DMGA_GLOS=1`): start by
  `rg_sis_pci_match` over class 03 cards; attach copying `gfx_attach` across field for field (bpp 8, 15, 16 or 24;
  vram_bytes 0 is fine: the attach reads SR0C, which must say 4 MB or more, and uses only the low 4 MB whatever it
  says); detach. Its `gfx_mod` limits: **align 0** (or 8: the engine's addresses are bytes, and rgdesk's moves are
  whole pixels), **pitch_mult 8, pitch_max 4088, coord_max 4096**; `pitch_ok` `rg_sis_pitch_ok` if the ops carry it.
  The screen must lie wholly below 3E0000h: 1600x1200x16 (3.66 MB) and 1280x1024x24 (3.75 MB) do; nothing of the
  layer's area above it (3E0000h-400000h: staging, the queue's place, the cursor) may be GLOS's: rg_vram_reserved
  gives 1039:6326 that area as one RG_VRES_LAYER range (2026-12-20; -1 before). rg_vram_measure gives the card's
  whole memory by SR0C (W5, 2026-12-21: `docs/glwin-w5.md`; VBE's figure, the low 4 MB, before): through the VGA's
  ports, SR05's lock opened (86h) where it doesn't read A1h, SR0C read, the lock written back 00h if it was locked
  and the sequencer's index put back, nothing else written; code D4:D2:D1 by X.Org's table (`SIS6326_SR0C_MB`: 1, 2,
  4, -, -, 2, 4, 8 MB, the unlisted codes 4 MB as `chip.c` has them), 8 MB on the P3's card. Its upper 4 MB only the
  3D engine's texture reads reach (and the CPU through BAR 0 while SR21 D7, the 8 MB window, is on): GLOS lends a
  block anything else uses (the 2D engine, the display, the 3D engine's colour and Z writes, rgdesk's own surfaces)
  with GLOS_VRAM_OP_SCREEN (API 2.44, op 2: below 4 MB on this card), textures with the plain op 0. The cursor needs
  nothing of GLOS's memory
  (its image is the layer's at 3FFC00h; `cursor_load`'s offset unused). A `sync` of -1 means the engine stopped
  (`sis_dead`: every later hook draws nothing): rgdesk should detach and let the CPU draw until the next mode set
  (the settle can bring it back: GLOS maps BAR 1 for `rg_engine_settle`, which display.c doesn't yet). GLOS's own SiS
  guard (`sis_settle`, display.c) writes SR05 back as read (A1h when found open, which locks it): the attach's hooks
  open the lock themselves, so that doesn't stop them.
- **What a watched desktop session needs:** the owner watching GLOS's desktop drawn through the module on the P3 at 16
  and 24 bits (SATTACH reads the card's memory back, never the monitor: the cursor's picture and a 24-bit desktop's
  colours are unwatched); GLOS's glue and pack entry; GLOS's display.c mapping BAR 1 for the settle and drain at a
  session's end (its own `sis_settle` puts back SR27 and SR0B as its text-mode snapshot, after which the next desktop
  mode set attaches again); and the onboard sound kept off in the P3's BIOS until GLOS's shared-IRQ fix (above).
- **Owed:** the watch above; a 24-bit screen not a multiple of 3 bytes in, or a
  2 MB 6326 (refused for now).

## The GLOS window (W5, 2026-12-21)

DOS-GL in a GLOS desktop window on the card's own engines, presented by the program (the windowed-GL plan's W5):
`hal/src/rg/sis_glwin.c` (the window's device table, `rg_sis6326_device.win`'s `window_dev`) and DOS-GL's
`gl/src/backend/sis/window.c`. 16-bit desktops only; front, back and depth below 3E0000h (GLOS's `GLOS_VRAM_OP_SCREEN`),
textures anywhere in the 8 MB; the present is the 2D engine's copies into the screen; GLOS sets the sequencer (SR0B,
SR27, SR39) for the claim, since an app reaches no port. Design, GLOS's side, tests, layout and the P3's bench plan:
`docs/glwin-w5.md`.
