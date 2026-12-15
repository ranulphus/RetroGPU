/* cursor.c - the Permedia 2's hardware cursor, the TVP4020 RAMDAC's own (docs/permedia2.md, PM1): 64 x 64, two
 * planes of 512 bytes in the RAMDAC (not in video memory), written through the cursor RAM data port with the
 * address moving on by itself (TI: plane 0 bytes 000h-1FFh, plane 1 200h-3FFh; the address's top two bits in the
 * cursor control register's bits 3-2, carried into by the count). X.Org's pm2_dac.c drives it in its X11 mode, the
 * bytes most significant bit leftmost, the position the image's bottom right corner (the screen position + 64).
 * Here it runs in the XGA mode, which is the ViRGE and Savage layers' AND/XOR image: plane 1 the AND mask, plane 0
 * the XOR (00 colour 0, 01 colour 1, 10 the screen, 11 the screen inverted). The colours through the cursor colour
 * port in TI's order, red, green, blue (X.Org writes the low byte first: PM2CURS's colours tell which is right). */
#include "3dlabs/pm2.h"
#include "3dlabs/regs_pm2.h"

void pm2_cursor_load(const uint8_t and_mask[512], const uint8_t xor_mask[512])
{
    int i;
    if (!pm2.r0)
        return;
    pm2_dac_write(PM2_DAC_CURSOR_CONTROL, (uint8_t)(pm2_dac_read(PM2_DAC_CURSOR_CONTROL) & ~0x0Cu));
    pm2_wr(PM2_R0_DAC_WRITE_ADDR, 0);
    for (i = 0; i < 512; i++)
        pm2_wr(PM2_R0_DAC_CURSOR_RAM, xor_mask[i]);
    for (i = 0; i < 512; i++)
        pm2_wr(PM2_R0_DAC_CURSOR_RAM, and_mask[i]);
}

void pm2_cursor_colours(uint32_t c0, uint32_t c1)
{
    if (!pm2.r0)
        return;
    pm2_wr(PM2_R0_DAC_CURCOL_ADDR, 1);          /* (colour 0, then the port moves on to colour 1) */
    pm2_wr(PM2_R0_DAC_CURCOL_DATA, (c0 >> 16) & 0xFFu);
    pm2_wr(PM2_R0_DAC_CURCOL_DATA, (c0 >> 8) & 0xFFu);
    pm2_wr(PM2_R0_DAC_CURCOL_DATA, c0 & 0xFFu);
    pm2_wr(PM2_R0_DAC_CURCOL_DATA, (c1 >> 16) & 0xFFu);
    pm2_wr(PM2_R0_DAC_CURCOL_DATA, (c1 >> 8) & 0xFFu);
    pm2_wr(PM2_R0_DAC_CURCOL_DATA, c1 & 0xFFu);
}

void pm2_cursor_show(int on)
{
    if (!pm2.r0)
        return;
    pm2_dac_write(PM2_DAC_CURSOR_CONTROL, on ? (uint8_t)(PM2_CURSOR_XGA | PM2_CURSOR_64)
                                             : (uint8_t)(pm2_dac_read(PM2_DAC_CURSOR_CONTROL) & ~0x03u));
}

void pm2_cursor_move(int x, int y)
{
    int px = x + 64, py = y + 64;               /* (the bottom right corner; 0 hides it off the top or left) */
    if (!pm2.r0)
        return;
    px = px < 0 ? 0 : px > 2047 ? 2047 : px;
    py = py < 0 ? 0 : py > 2047 ? 2047 : py;
    pm2_wr(PM2_R0_DAC_CURSOR_XL, (uint32_t)px & 0xFFu);
    pm2_wr(PM2_R0_DAC_CURSOR_XH, ((uint32_t)px >> 8) & 7u);
    pm2_wr(PM2_R0_DAC_CURSOR_YL, (uint32_t)py & 0xFFu);
    pm2_wr(PM2_R0_DAC_CURSOR_YH, ((uint32_t)py >> 8) & 7u);
}
