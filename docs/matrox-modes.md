# Matrox modes GLOS sets itself (display modes M3): the facts and the design

GLOS's docs/v1/display-modes.md (approved by the owner 2026-12-01) wants modes the video BIOS doesn't have: the
monitor's own (1920x1080 on a G400, whose BIOS stops at 1600x1200 or 1280x1024), the standard ones of every shape,
and quarter modes. This is the HAL's mode setter for the G100-G550's first CRTC (the VGA output), hal/src/crtc.c.
Sources as matrox-2d.md marks them: **[spec]** the G400 specification (SPEC, its page), **[inf]** inferred.

## Sources

- **SPEC**: *Matrox G400 Specification*, Jun 1999 (bitsavers; a mirror:
  https://www.mirrorservice.org/sites/www.bitsavers.org/pdf/matrox/G400SPEC_Jun1999.PDF). §4.6 "CRTC Programming"
  (pp. 4-70 to 4-77), §4.7.8.5 "Clock Source Selection / PLL Reprogramming" (4-93), the DAC registers (3-395 to
  3-401), Table A-9 (A-17).
- **G200SPEC**, **G100SPEC**: as matrox-2d.md lists them (the G200's and G100's CRTC are the G400's first CRTC
  **[inf]**; their PLL limits are checked there before M3 sets them).
- X.Org's MIT-licensed mga driver (mga_dacG.c) as a behaviour reference for what the specs leave out.

## The facts

- **Power Graphic mode** (CRTCEXT3 mgamode = 1) **[spec 4-70]**: the horizontal registers count 8 pixels (the
  scale field brings the clock down: 000 at 8 bpp, 001 at 16, 010 at 24, 011 at 32); htotal = characters - 5,
  hdispend = characters - 1, the blank's end (hblkstr + width) & 7Fh, the sync's end & 1Fh; the high bits in
  CRTCEXT1 (htotal<8>, hblkstr<8>, hsyncstr<8>, hblkend<6>). Vertical: vtotal = lines - 2, vdispend = lines - 1,
  vblkstr one less than the line its blank starts on, vsyncend (start + width) & 0Fh; the high bits in CRTCEXT2
  (vtotal<11:10>, vdispend<10>, vblkstr<11:10>, vsyncstr<11:10>, linecomp<10>).
- **No overscan** in Power Graphic mode **[spec 4-75]**: htotal + 5 = hblkend + 1, hdispend + 1 = hblkstr + 1 (the
  blank is the whole non-display time); the blank's end must be past hsyncstr + 1. Fixed fields: hsyncdel,
  hdispskew, hsyncsel, bytepan, conv2t4, dotclkrt, dword 0; wbmode, selrowscan, cms 1.
- **Limits** **[spec 4-76]**: htotal - hdispend > 0, hsyncstr > hdispend + 2; with hzoom 00 htotal mod 8 is not
  7, with 01 (x2) htotal mod 16 is not 15, with 1x (x4) mod 32 is not 31.
- **Offset** (the pitch) **[spec 4-74]**: pitch (pixels) x bpp / 128 (CRTC13 and CRTCEXT0<5:4>); the pitch a
  multiple of 16 pixels at 8 bpp, 8 at 16, 16 at 24, 4 at 32. **Start address** in units of 8, 4, 8, 2 pixels
  (8, 16, 24, 32 bpp); CRTCEXT0's part written last, taken at the next horizontal retrace (crtc_set_start).
- **Zoom** **[spec 4-76]**: horizontally XZOOMCTRL's hzoom (the DAC repeats pixels, the address counter slows);
  vertically CRTC9's maxscan = n - 1. Quarter modes are x2 both ways at the native timing.
- **Memory priority** **[spec 4-77]**: HIPRILVL and MAXHIPRI (CRTCEXT6) from MCLK and the pixel clock: HIPRILVL =
  (64 Tmclk + (1 - 46 C1DEP) Tpix) / (-8 C1DEP Tpix - 9 Tmclk) in 0-7 (C1DEP: pixels in 128 bits), MAXHIPRI 2
  for 4-7, 1 for 1-3, 0 for 0; out of range: the mode is too much for the memory clock. **[inf]** whether the G200
  has them (G200SPEC first).
- **The pixel PLL** **[spec 3-398, 4-93, 20353]**: set C (XPIXPLLCM 4Ch, CN 4Dh, CP 4Eh; MISC clksel '1x');
  Fvco = Fref x (N + 1) / (M + 1), Fo = Fvco / (P + 1); M 1-31, N 1-127, P 0, 1, 3 or 7; S (CP<4:3>) by Fvco: 0
  for 50-110 MHz, 1 to 170, 2 to 240, 3 to 310; Fo 6.25-310 MHz (Table A-9). The G450 and G550's PLL is another
  (emulated-g400.md: Fvco = 2 x 27 MHz x (N + 2) / (M + 1), Fo = Fvco / 2^((P & 3) + 1) **[inf]**).
- **The DAC's registers** **[spec 3-395, 3-396, 3-401]**: XMULCTRL (19h) depth 000 8 bpp, 001 15, 010 16, 011 24
  packed, 100 32 (24 direct with an 8-bit overlay), 111 32 (24 direct, 8 unused); with CRTCEXT3 mgamode they also
  set the VCLK's division. XPIXCLKCTRL (1Ah): pixclksl<1:0> 01 the pixel PLL, pixclkdis<2>, pixpllpdN<3> 1 powered.
  XZOOMCTRL (38h): hzoom 00 x1, 01 x2, 11 x4 (the cursor never zoomed). CRTCEXT0: startadd<19:16> in <3:0>,
  startadd<20> in <6>, offset<9:8> in <5:4>, interlace <7>. CRTCEXT1: htotal<8> <0>, hblkstr<8> <1>, hsyncstr<8>
  <2>, hsyncoff <4>, vsyncoff <5>, hblkend<6> <6>. CRTCEXT2: vtotal<11:10> <1:0>, vdispend<10> <2>, vblkstr<11:10>
  <4:3>, vsyncstr<11:10> <6:5>, linecomp<10> <7>. CRTCEXT3: scale <2:0> (a divider: /1 /2 /3 /4, 101 /6, 111 /8),
  csyncen <6>, mgamode <7>. CRTCEXT6: hiprilvl <2:0>, maxhipri <6:4>.
- **Reprogramming the PLL** **[spec 4-93]**: the screen off; XPIXCLKCTRL pixclkdis 1; the registers written;
  XPIXPLLSTAT pixlock (bit 6) waited for; pixclkdis 0; the screen on.
- **Fref per card**: the G400 specification says 27 MHz and bench A's G400 has it (its BIOS's 640x480 is M=06 N=33
  P=1F); 86Box's G400 model has 14.318 MHz, which its BIOS's tables need (emulated-g400.md). The setter takes the
  reference from the card's BIOS (PInS) where it says, else measures it: the BIOS's own mode (its M/N/P, the
  CRTC's totals) and the retraces counted give the clock, and so the reference.

## The design (hal/src/crtc.c)

- `mga_mode_set(const struct hal_timing *t, unsigned bpp, unsigned pitch_px, unsigned zoom)`: the screen off
  (SEQ1 bit 5), the PLL as above, MISC (clksel 11b, the syncs' polarities, 3C2h), the CRTC unprotected (CRTC11
  bit 7), CRTC 0-18h and CRTCEXT0-5 from the timing (Power Graphic mode), XMULCTRL for the depth, XZOOMCTRL and
  CRTC9 maxscan for zoom, the offset for the pitch, the start at 0, the priority fields; the screen on. 0, or a
  refusal (the clock out of the PLL's or the DAC's range, a limit above, the memory clock too slow for it).
- After it, the HAL's flips go to crtc_set_start (not VBE 4F07h, which knows only its own modes).
- Leaving: VBE 4F02h of a mode of the BIOS's own, or text mode 3, as now.
- Tests: tests/unit (the register values for known timings, against the BIOS's own register dumps where the
  timing is the same: PROBE's CRTC lines); Loop A (86Box draws the CRTC's size: the screenshot's); silicon
  (bench A's monitor; the capture device names the timing).
