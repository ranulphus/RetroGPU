/* cursor.c - the ViRGE/DX's hardware cursor and display start (docs/s3.md,
 * V1; data book 15.5 and section 18), with the Matrox HAL's calls' meaning
 * (cursor_* and crtc_set_start in mga/hal.h). The cursor is 64 x 64, its AND
 * and XOR masks word-interleaved in VRAM on a 1 KB boundary, in the Windows
 * sense (CR55 bit 4 clear); its two colours are pixel values of the mode, so
 * they are converted from 0xRRGGBB here. The display start counts 4-byte
 * units, 20 bits of them (CR0D, CR0C, CR69). */
#include "s3/virge.h"
#include "s3/regs_virge.h"
#include "mga/sys.h"

int virge_mode_bpp;                 /* 8, 15, 16, 24 or 32: set by virge_set_mode */

static uint32_t pixel_of(uint32_t rgb)
{
    uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    switch (virge_mode_bpp) {
    case 15: return ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
    case 16: return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    case 24:
    case 32: return rgb & 0xFFFFFF;
    default: return rgb & 0xFF;     /* 8 bits: a palette index */
    }
}

int virge_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    volatile uint8_t *d;
    uint32_t seg = off >> 10;
    int k;
    if ((off & 1023) || off + VIRGE_CURSOR_BYTES > virge.vram_bytes || !virge.fb)
        return -1;
    virge_sync(200000);
    d = virge.fb + off;
    for (k = 0; k < 256; k++) {     /* AND word k, then XOR word k: 16 pixels of a row each */
        d[k * 4 + 0] = and_mask[k * 2];
        d[k * 4 + 1] = and_mask[k * 2 + 1];
        d[k * 4 + 2] = xor_mask[k * 2];
        d[k * 4 + 3] = xor_mask[k * 2 + 1];
    }
    virge_cr_write(0x39, 0xA5);
    virge_cr_write(0x55, (uint8_t)(virge_cr_read(0x55) & ~0x10));      /* Windows-style masks */
    virge_cr_write(0x4C, (uint8_t)((seg >> 8) & 0x0F));
    virge_cr_write(0x4D, (uint8_t)seg);
    return 0;
}

static void stack(uint8_t index, uint32_t v)
{
    (void)virge_cr_read(0x45);      /* reading CR45 resets both colour stacks */
    virge_cr_write(index, (uint8_t)v);
    virge_cr_write(index, (uint8_t)(v >> 8));
    virge_cr_write(index, (uint8_t)(v >> 16));
}

void virge_cursor_colours(uint32_t c0, uint32_t c1)
{
    virge_cr_write(0x39, 0xA5);
    stack(0x4B, pixel_of(c0));      /* background: AND 0, XOR 0 */
    stack(0x4A, pixel_of(c1));      /* foreground: AND 0, XOR 1 */
}

void virge_cursor_show(int on)
{
    virge_cr_write(0x39, 0xA5);
    virge_cr_write(0x45, (uint8_t)((virge_cr_read(0x45) & ~0x01) | (on ? 1 : 0)));
}

void virge_cursor_move(int x, int y)
{
    int ox = 0, oy = 0;
    if (x < 0) ox = -x > 63 ? 63 : -x, x = 0;
    if (y < 0) oy = -y > 63 ? 63 : -y, y = 0;
    if (x > 2047) x = 2047;
    if (y > 2047) y = 2047;
    virge_cr_write(0x39, 0xA5);
    virge_cr_write(0x4E, (uint8_t)ox);
    virge_cr_write(0x4F, (uint8_t)oy);
    virge_cr_write(0x46, (uint8_t)(x >> 8));
    virge_cr_write(0x47, (uint8_t)x);
    virge_cr_write(0x48, (uint8_t)(y >> 8));
    virge_cr_write(0x49, (uint8_t)y);       /* (written last: the position takes effect) */
}

/* The VGA's registers through new MMIO (+8000h: 83B0h-83DFh are ports 3B0h-3DFh, X.Org's s3virge's way), which a
 * GLOS machine doesn't trap: there every IN and OUT of the VGA's ports is a trapped access, tens of microseconds on
 * bench C's 486. The ports while new MMIO isn't mapped (the layer opens it after every mode set, open_window). */
#if defined(__GNUC__)
#  define VGA_INLINE static inline __attribute__((always_inline))
#else
#  define VGA_INLINE static
#endif

VGA_INLINE uint8_t vga_in(uint16_t port)
{
    return virge.mmio ? virge.mmio[0x8000u + port] : sys_inb(port);
}

VGA_INLINE void cr_out(uint8_t index, uint8_t value)
{
    if (virge.mmio) {
        virge.mmio[0x83D4] = index;
        virge.mmio[0x83D5] = value;
    } else
        virge_cr_write(index, value);
}

VGA_INLINE uint8_t cr_in(uint8_t index)
{
    if (!virge.mmio)
        return virge_cr_read(index);
    virge.mmio[0x83D4] = index;
    return virge.mmio[0x83D5];
}

/* (The start, the flip and the retrace wait MGA_COLD: once a frame, after all other code under DJGPP, so their
   MMIO paths move no other function; this file's .text keeps its size by the padding below.) */
MGA_COLD int virge_set_start(uint32_t byte_off)
{
    uint32_t u = byte_off >> 2;
    if ((byte_off & 3) || byte_off >= virge.vram_bytes)
        return -1;
    cr_out(0x38, 0x48);
    cr_out(0x39, 0xA5);
    cr_out(0x0D, (uint8_t)u);
    cr_out(0x0C, (uint8_t)(u >> 8));
    cr_out(0x31, (uint8_t)((cr_in(0x31) & ~0x30) | (((u >> 16) & 3) << 4)));
    cr_out(0x51, (uint8_t)((cr_in(0x51) & ~0x03) | ((u >> 18) & 3)));
    cr_out(0x69, (uint8_t)((cr_in(0x69) & ~0x0F) | ((u >> 16) & 0x0F)));
    return 0;
}

/* A flip: the start written, then retraces waits (at least one, whatever the caller's interval), always in that order.
 * The wait is the start's latch: until the next retrace begins the chip still shows the old front, and drawing into it
 * then shows (a swap that returned at once, as Glide's interval 0 did, drew the next frame on screen: VFLIP's red
 * phase). The chip takes the start at the
 * vertical blank: one written after the retrace wait is shown a frame late while the next frame is drawn into the
 * buffer on screen (bench A's Trio3D 2026-12-03: black flicker every frame; bench C's ViRGE/DX 2026-12-15, VFLIP
 * watched by the owner: the retrace wait first flashed, the start first was steady). Until 2026-12-15 a call in the
 * blank's lines before the retrace waited for the retrace first (a guard against a start there being taken a frame
 * later); that wrote the start right at the retrace's start, and Glide's GTA replay on bench C flashed black and
 * garbled every few frames with it, so it is gone: the TNT2's order (docs/nvidia.md), nothing before the write. */
MGA_COLD int virge_flip(uint32_t byte_off, int retraces)
{
    if (virge_set_start(byte_off) != 0)
        return -1;
    do
        if (virge_vsync_wait(50000) != 0)
            return -1;
    while (--retraces > 0);
    return 0;
}
#if defined(__DJGPP__) && defined(__GNUC__)
/* (Padding, never run: the 560 bytes the start, the flip and the retrace wait had here before they went cold, so
   DOS-GL's code after this file keeps its addresses and the other cards' hot paths don't move with the ViRGE's.) */
__asm__(".text\n\t.skip 560, 0xCC\n\t.text");
#endif

/* The next vertical retrace's start, by input status 1 (3DAh bit 3) read through new MMIO (83DAh). The retrace lasts
 * two lines (64 us at 640x480), so it is read back to back and the clock only every 1024th read. On bench C's 486 in
 * a GLOS machine the port and the clock (the PIT) are trapped: with both read each poll 66-70 of VFLIP's ~180 waits a
 * phase ran out their 50 ms, with the clock every 64th port read 13, at 83DAh 1 in 420.
 *
 * The limit is only for a retrace that never comes (a status that doesn't change), so it takes both the clock and
 * 2^18 reads (tens of milliseconds at any bus's read time) before it gives up. With the clock alone it ended waits
 * early where the clock was coarse: the Open Watcom build's (Glide's OVL) was the BIOS tick, 54.9 ms steps, so a 50 ms
 * limit came at the next tick, 0-55 ms after the start was written and often before the retrace; the flip returned
 * before the start's latch and the next frame was drawn into the buffer on screen. That was Glide's GTA replay on
 * bench C: flip_timeouts 89, 50, 39 of 295 swaps, its random black and half-drawn flashes (2026-12-15). That clock is
 * fine now (2026-12-16: the TSC, or on the 486 the PC's timer read with the BIOS tick, 0.84 us steps:
 * hal/port/ow_dos4g.c); the 2^18 reads stay, harmless, against a clock that stands still or jumps (interrupts off,
 * clock=bios). */
MGA_COLD int virge_vsync_wait(uint32_t timeout_us)
{
    uint32_t t0 = sys_time_us();
    uint32_t n = 0;
    while (vga_in(0x3DA) & 0x08)                /* out of any retrace in progress */
        if (!(++n & 1023) && n >= (1u << 18) && sys_time_us() - t0 >= timeout_us)
            return -1;
    while (!(vga_in(0x3DA) & 0x08))             /* to the next one's start */
        if (!(++n & 1023) && n >= (1u << 18) && sys_time_us() - t0 >= timeout_us)
            return -1;
    return 0;
}
