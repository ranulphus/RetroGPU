# The S3 Savage4

The Tualatin bench (bench E) has had an S3 Savage4 since 2026-12-04, in place of the Quadro2 MXR. The plan is S4-0 to
S4-8 (the owner's approval, 2026-12-05): a register layer of its own (`hal/src/savage`), a device on `rg_device`,
and DOS-GL and Glide back ends modelled on the TNT2's. The research notes, MIT sources only (xf86-video-savage
2.3.9, Mesa 7.11.2's savage DRI driver, Linux 6.2's savage DRM), are in `~/bench-archive/savage4-src/`
(`notes/savage4.md`, a source line for each fact).

## S4-0: SPROBE (bench E, 2026-12-05)

`SPROBE` reads only. Its one exception is the S3 unlock keys (CR38 = 0x48, CR39 = 0xA0, SR08 = 0x06), written and
put back. It leaves the register window as the BIOS set it.

- **The card:** 5333:8A22 rev 04 (Savage4) at 1:0, on the AGP bridge, IRQ 10. The subsystem is 5333:8A22, S3's own
  board. Command 0007: I/O, memory and bus mastering on.
  - **BARs:** BAR0 ed000000 (the registers, not prefetchable), BAR1 e0000008 (the frame buffer, prefetchable). No
    ROM BAR.
  - **AGP:** 2.0 offered (status 1f000207) and off (command 0).
- **Memory:** 32 MB SDRAM. CR36 = BF reads index 5 of the Savage4's table; CR68 = 7F (bit 7 clear: SDRAM); VBE also
  says 32768 KB.
- **The unlock:** CR38 and CR39 read 5B and BD as found, and SR08 00. CR38 is a write-only key: it doesn't read back.
  The unlock shows in CR2D/CR2E, which read the PCI ID (8A 22), and in CR2F, the revision (04).
- **At rest, in text mode:**
  - CR40 = 00: the register window off, as X's PreInit finds it (X turns on bit 0).
  - CR53 = 00, CR58 = 00 (no linear window), CR66 = 88, CR67 = 00, CR69 = 00, CR31 = 05, CR50 = 00.
  - Pitch CR13 = 28, CR51 = 00.
  - SR08 = 06 while unlocked, SR15 = 03, SR18 = 40, SR1B = 02. MISC = 67 (colour, 3Dx ports).
- **BIOS and VBE:** a 40 KB BIOS. VBE 2.0: OEM "S3 Incorporated. Savage4", 32 MB, 44 modes.
  - The modes: 320x200 to 1920x1440 at 8, 16 and 32 bits, all with the linear frame buffer at e0000000 (pitch =
    width x bytes).
  - That includes 320x240, 400x300, 512x384, 640x400, 640x480, 720x480/576, 800x600, 1024x768, 1152x864, 1280x1024
    and 1600x1200, plus text modes 132x25 and 132x43 and the 4-bit 800x600.
