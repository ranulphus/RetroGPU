/* settle.h - a card's engine brought to rest by GLOS's kernel after a program on it is killed, or ran past its time in
 * a present (the windowed DOS-GL plan, W0, 2026-12-12), before GLOS draws or frees anything the engine might still
 * write: drained if it finishes within a bounded wait, else the family's own reset; its command processor or queue
 * stopped either way, so nothing queued writes memory afterwards.
 *
 * hal/src/rg/settle.c, built into GLOS's kernel as rg/vramres.h's file is (no C library; the kernel's flags). Its
 * waits are bounded both by mga/sys.h's clock and by a count of register reads, so a clock that doesn't move (the
 * kernel's ticks with interrupts off) can't hold it: sys_delay_us's delays are the port's (GLOS's: ISA cycles). */
#ifndef RG_SETTLE_H
#define RG_SETTLE_H
#include <stdint.h>

#define RG_SETTLE_IDLE      0       /* idle already (its command processor stopped) */
#define RG_SETTLE_DRAINED   1       /* it finished its work within the wait */
#define RG_SETTLE_RESET     2       /* stuck or never idle: the family's reset, and idle after it */
#define RG_SETTLE_DEAD     (-1)     /* busy after every reset: no more writes to its engine (a write into a full FIFO
                                       holds the PCI bus), no mode set by the BIOS (it writes the engine too) */
#define RG_SETTLE_UNKNOWN  (-2)     /* not a card this HAL settles: GLOS's own way, if any */

/* The card (its PCI vendor and device) through its registers, mmio as GLOS mapped them (the Matrox: the HAL's own,
 * mga_mmio, which GLOS's desktop uses; else UNKNOWN; on the G200 and the G400 family the program's DMA ring waited to
 * its end and its WARPs suspended, before or instead of the reset. The Permedia 2 - 104C:3D07, 3D3D:0007 and 0009 - the
 * caller's own mapping of region 0, 16 KB at least). bus_master(on): the card's PCI command register's bus-master bit
 * off (0) during a reset that wants it, then back as it was found (1); NULL: left as it is (the Permedia 2: DEAD leaves
 * it off, a DMA transfer still counted). The Permedia 2's soft reset keeps the display's registers as the program left
 * them (as pm2_soft_reset does) but leaves MemConfig and BootAddress at the chip's reset values (259fffff, 31h on the
 * CT6610): after a RESET the caller writes the BIOS's back, with the memory clock they go with. The ViRGE/DX and /GX
 * and the Trio3D (5333:8A01, 8904): mmio is the new MMIO (the window + 16 MB, 64 KB, as rg_s3_attach maps it); a
 * RESET is CR66's engine reset, the display untouched (streams, CR33 and CR90/91 stay GLOS's mode's). */
int rg_engine_settle(uint16_t vendor, uint16_t device, volatile void *mmio, void (*bus_master)(int on));

/* The R500 family's last reset in rg_engine_settle (radeon/r500reset.h; RESET or DEAD), for the caller's log line:
 * RBBM_STATUS before it, after the units' soft reset, after the command processor's, and at its wait's end (all 0 until
 * one ran). Its DEAD leaves bus mastering off (as the Permedia 2's): no more fetches by an engine stuck mid-stream. */
extern uint32_t rg_settle_r500_status[4];

/* A Radeon (R100 to R500, 1002:any id the layer knows) or a Rage 128 left to finish what it has queued, bounded as the settle's
 * drain, with nothing written: IDLE or DRAINED (its command processor still on, for a machine switched away that comes
 * back), DEAD if it's still busy after the wait (then rg_engine_settle). Any other card: UNKNOWN. mmio: the register
 * BAR (BAR 2) as GLOS mapped it, the whole BAR: 64 KB on the R100-R200 and the R500, 32 KB on the R300/R400 (RV350:
 * RB3D_DSTCACHE_CTLSTAT at 4E4Ch is past 16 KB, and the settle's R300 reset writes it); the Rage 128: its 16 KB. */
int rg_engine_drain(uint16_t vendor, uint16_t device, volatile void *mmio);

#endif
