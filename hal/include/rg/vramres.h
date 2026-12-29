/* vramres.h - what GLOS's kernel asks RetroGPU's HAL of a card whose video memory it lends to programs (the windowed
 * DOS-GL plan, "the app presents its own frames", W0, 2026-12-12): the ranges each family's layer keeps for itself,
 * and the memory's size by the family's own registers or probe rather than the BIOS's figure (Loop A's G400 and G450
 * have 16 MB under BIOSes that say 32).
 *
 * hal/src/rg/vramres.c, built into GLOS's kernel (its list of the HAL's files) as well as the host's tests: no C
 * library, only <stdint.h> and the layers' headers (their device lists, register names and layout constants), the
 * kernel's flags (-ffreestanding -nostdinc -mgeneral-regs-only -Werror: `make hal-kernel-check`). */
#ifndef RG_VRAMRES_H
#define RG_VRAMRES_H
#include <stdint.h>

typedef struct {
    uint32_t off, bytes;            /* [off, off + bytes) of the card's memory */
    unsigned flags;                 /* RG_VRES_* */
    const char *what;               /* what is there, for GLOS's log */
} rg_range;
/* The layer's own: written by it, or by the chip for it (a command ring, instance memory, a status the chip writes,
 * a cursor image, a table the chip reads): never lent, never the screen. */
#define RG_VRES_LAYER       1u
/* No program's drawing there (the chip draws wrong in it); the screen and textures may lie there. */
#define RG_VRES_NO_TARGET   2u

/* The ranges for a card (its PCI vendor and device, its memory's size: rg_vram_measure's) into out, up to max, by
 * offset, none overlapping: how many there are (0: a family the HAL knows that keeps nothing in video memory), or -1
 * for a card the HAL has no layer for in this tree (GLOS then lends nothing for a program's drawing on it). */
int rg_vram_reserved(uint16_t vendor, uint16_t device, uint32_t vram_bytes, rg_range *out, int max);

/* The card's video memory in bytes by its family's own means, 0 when the HAL doesn't know the card: */
/*   the Matrox cards: the HAL's probe (mga_probe_vram: a word a megabyte written and read back) on the HAL's own */
/*     mapping (GLOS's mga_map: mga_fb, mga.fb_size the aperture), every word it touches put back, so the screen may */
/*     be in use; fb is that mapping or NULL, fb_bytes unused; 0 without it, and 0 until rg_vram_mga_install (below); */
/*   NV (the TNT2 layer's chips): PFB 0x10020C from the NV1x on, PFB_BOOT_0 on the NV4 (mmio: BAR0, 0x100210 bytes */
/*     at least); */
/*   the Radeons: CONFIG_MEMSIZE, at most CONFIG_APER_SIZE (what the CPU's window reaches; mmio: the registers); */
/*   the Rage 128: CONFIG_MEMSIZE; */
/*   the Savage4: CR36 and CR68 through the VGA's ports, the S3 keys opened and put back (the card the VGA's); */
/*   the ViRGE/DX, /GX and Trio3D: CR36 likewise (X.Org's table: rg/s3_dev.h's RG_S3_CR36_BYTES), 0 for a value it */
/*     hasn't; */
/*   the SiS 6326: SR0C's size code through the VGA's ports (SR05's lock opened and put back as found, the index too; */
/*     X.Org's table, SIS6326_SR0C_MB): all of it, 8 MB on the P3's card, its upper 4 MB the 3D engine's texture */
/*     reads' alone (GLOS_VRAM_OP_SCREEN keeps a block below 4 MB); */
/*   the Permedia 2 (104C:3D07, 3D3D:0007): region 0's MemConfig (10C0h; mmio: region 0), bits 30:29 the 2 MB banks */
/*     less one, read only; 0 when it reads all ones. */
uint32_t rg_vram_measure(uint16_t vendor, uint16_t device, volatile void *mmio, volatile void *fb, uint32_t fb_bytes);

/* The Matrox cards' measure is hal/src/rg/vramres_mga.c's, apart from vramres.c because it names the Matrox HAL
 * (mga_fb, mga.fb_size, mga_probe_vram), which GLOS loads as a module rather than building into its kernel:
 * rg_vram_measure asks it through rg_vram_mga_hook, plain data, NULL until rg_vram_mga_install() points it at
 * rg_vram_mga_measure. NULL: every Matrox card 0 (not measured), nothing read or written. GLOS's kernel exports the
 * hook by name and its Matrox module calls the install at its load (modules are never unloaded: no way back to NULL
 * is needed); any other program that measures a Matrox card calls the install first (the host test does; DOS-GL and
 * Glide build neither file). fb as rg_vram_measure's (vramres.c answers 0 itself for a device not in MGA_CHIP_LIST).
 * rg_vram_reserved's Matrox answer needs no hook: the device list alone. */
extern uint32_t (*rg_vram_mga_hook)(volatile void *fb);
uint32_t rg_vram_mga_measure(volatile void *fb);
void rg_vram_mga_install(void);

#endif
