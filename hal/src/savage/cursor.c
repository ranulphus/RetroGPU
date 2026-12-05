/* cursor.c - the S3 Savage4's hardware cursor (the Savage4 plan's S4-1): the ViRGE's registers and image ("Taken with
 * very few changes from the s3virge cursor file", X savage_cursor.c), 64 x 64, AND and XOR words interleaved, most
 * significant bit leftmost, on a 1 KB boundary (CR4C/CR4D in KB). The Savage4's own rules (X savage_cursor.c):
 * five horizontal syncs before moving or hiding it ("certain HW cursor operations seem to require a delay to prevent
 * lockups"), a register read after loading it (a Savage4 rev B bug), the position in the order X calls recommended
 * with CR48 last and CR46 written again, the colours straight 24-bit (a palette index at 8 bits on the Savage4). */
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"

static void hsyncs(int n)
{
    while (n-- > 0) {
        uint32_t t0 = sys_time_us();
        while ((sys_inb(0x3DA) & 0x01) && sys_time_us() - t0 < 1000u)
            ;
        while (!(sys_inb(0x3DA) & 0x01) && sys_time_us() - t0 < 1000u)
            ;
    }
}

int savage_cursor_load(uint32_t off, const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    volatile uint8_t *d;
    const uint32_t kb = off >> 10;
    int k;
    if ((off & 1023u) || off + 1024u > savage.vram_bytes || !savage.fb)
        return -1;
    d = savage.fb + off;
    for (k = 0; k < 256; k++) {     /* AND word k, then XOR word k: 16 pixels of a row each */
        d[k * 4 + 0] = and_mask[k * 2];
        d[k * 4 + 1] = and_mask[k * 2 + 1];
        d[k * 4 + 2] = xor_mask[k * 2];
        d[k * 4 + 3] = xor_mask[k * 2 + 1];
    }
    savage_cr_write(0x4C, (uint8_t)((kb >> 8) & 0xFF));
    savage_cr_write(0x4D, (uint8_t)kb);
    if (savage.mmio)
        (void)savage_rd(SAVAGE_SUBSYS_STATUS);  /* ("Bug in Savage4 Rev B requires us to do an MMIO read") */
    return 0;
}

static void stack(uint8_t index, uint32_t v)
{
    (void)savage_cr_read(SAVAGE_CR_CURSOR_MODE);        /* (reading CR45 resets both colour stacks) */
    savage_cr_write(index, (uint8_t)v);
    savage_cr_write(index, (uint8_t)(v >> 8));
    savage_cr_write(index, (uint8_t)(v >> 16));
}

/* c0 the background (AND 0, XOR 0), c1 the foreground (AND 0, XOR 1): 0xRRGGBB, or a palette index at 8 bits */
void savage_cursor_colours(uint32_t c0, uint32_t c1)
{
    stack(0x4A, c1);
    stack(0x4B, c0);
}

void savage_cursor_show(int on)
{
    hsyncs(5);
    savage_cr_write(SAVAGE_CR_CURSOR_MODE, (uint8_t)((savage_cr_read(SAVAGE_CR_CURSOR_MODE) & ~0x01) | (on ? 1 : 0)));
}

void savage_cursor_move(int x, int y)
{
    int ox = 0, oy = 0;
    if (x < 0) ox = (-x > 62 ? 62 : -x) & 0xFE, x = 0;     /* (the offsets even, as X's) */
    if (y < 0) oy = (-y > 62 ? 62 : -y) & 0xFE, y = 0;
    if (x > 2047) x = 2047;
    if (y > 2047) y = 2047;
    hsyncs(5);
    savage_cr_write(0x46, (uint8_t)(x >> 8));
    savage_cr_write(0x47, (uint8_t)x);
    savage_cr_write(0x49, (uint8_t)y);
    savage_cr_write(0x4E, (uint8_t)ox);
    savage_cr_write(0x4F, (uint8_t)oy);
    savage_cr_write(0x48, (uint8_t)(y >> 8));
    savage_cr_write(0x46, savage_cr_read(0x46));
}
