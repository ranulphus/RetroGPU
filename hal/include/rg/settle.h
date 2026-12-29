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
 * its end and its WARPs suspended, before or instead of the reset; UNKNOWN with nothing written until
 * rg_settle_mga_install, below. The Permedia 2 - 104C:3D07, 3D3D:0007 and 0009 - the
 * caller's own mapping of region 0, 16 KB at least). bus_master(on): the card's PCI command register's bus-master bit
 * off (0) during a reset that wants it, then back as it was found (1); NULL: left as it is (the Permedia 2: DEAD leaves
 * it off, a DMA transfer still counted). The Permedia 2's soft reset keeps the display's registers as the program left
 * them (as pm2_soft_reset does) but leaves MemConfig and BootAddress at the chip's reset values (259fffff, 31h on the
 * CT6610): after a RESET the caller writes the BIOS's back, with the memory clock they go with. The ViRGE/DX and /GX
 * and the Trio3D (5333:8A01, 8904): mmio is the new MMIO (the window + 16 MB, 64 KB, as rg_s3_attach maps it); a
 * RESET is CR66's engine reset, the display untouched (streams, CR33 and CR90/91 stay GLOS's mode's). The SiS 6326
 * (1039:6326): mmio is BAR 1 (64 KB); the chip has no engine reset, so a RESET is the first of the layer's recovery
 * steps (sis/recover.c's, safest first: 8284 written back, a fill and an enhanced colour expansion in the layer's
 * staging area at 3EFE00h-3F0000h - commands only into an empty queue -, the 3D engine, the engine's registers and the
 * Turbo Queue each off and on, the sequencer's synchronous reset) after which it reads idle; its register window
 * reading ffff (text mode, or SR0B D[6:5] and SR27 D6 put back by a program that ended): UNKNOWN, nothing written.
 * bus_master unused (it has no bus mastering of its own). SR05's lock is opened for its sequencer registers and put
 * back as found. NV (10DE: the TNT2 layer's chips, TNT2_CHIP_LIST; W3): mmio is BAR0, its first 0x401000 bytes at
 * least (PMC, PFIFO, PGRAPH's status at 400700h: nothing at or past 4 MB + 4 KB is read or written); idle is PFIFO's
 * ring PUT and GET equal with no group open, its cache empty and PGRAPH idle; a RESET is PFIFO's and PGRAPH's (PMC_ENABLE's bits 8-15 off
 * and on, as tnt2_accel_init's first writes: the display's units, the CRTCs and DACs, untouched); bus_master unused
 * (the layer's ring and objects are in video memory: no bus mastering). */
int rg_engine_settle(uint16_t vendor, uint16_t device, volatile void *mmio, void (*bus_master)(int on));

/* The Matrox cards' settle is hal/src/rg/settle_mga.c's, apart from settle.c because it names the Matrox HAL
 * (engine_reset, mga_mmio), which GLOS loads as a module rather than building into its kernel: settle.c asks it
 * through rg_settle_mga_hook, plain data, NULL until rg_settle_mga_install() points it at rg_settle_mga. NULL: every
 * Matrox card UNKNOWN, nothing read or written (no driver: left as it is). GLOS's kernel exports the hook by name and
 * its Matrox module calls the install at its load (modules are never unloaded: no way back to NULL is needed); any
 * other program that settles a Matrox card calls the install first (the host test does; DOS-GL and Glide build
 * neither file). family: the card's MGA_FAMILY_* (mga/hal.h; settle.c answers UNKNOWN itself for MGA_FAMILY_NONE and
 * the G200e, hook or not); mmio as rg_engine_settle's, the HAL's own mapping (mga_mmio), else UNKNOWN. */
extern int (*rg_settle_mga_hook)(volatile void *mmio, int family);
int rg_settle_mga(volatile void *mmio, int family);
void rg_settle_mga_install(void);

/* The last reset with the geometry assembler's bit in rg_engine_settle (radeon/r500reset.h; RESET or DEAD): the R500
 * family's, and since branch r300reset the R300 and R400 families' too (the name kept), for the caller's log line:
 * RBBM_STATUS before it, after the units' soft reset, after the command processor's, and at its wait's end (all 0 until
 * one ran). Its DEAD leaves bus mastering off (as the Permedia 2's): no more fetches by an engine stuck mid-stream.
 * Any Radeon whose ring the AIC's GART fetched (the R100 and R200 families, the AGP RV350s) has its translation off
 * after rg_engine_settle, whatever the result: the page table lies in the program's DOS memory, freed after. */
extern uint32_t rg_settle_r500_status[4];

/* The words the last Permedia 2 settle read out of the output FIFO once the engine was idle (IDLE, DRAINED or RESET;
 * 0 when there were none, or DEAD), for the caller's log line: a program killed between its Sync and the tag's read
 * leaves the tag there, and every later Sync - the desktop module's, the next program's - would come back one Sync
 * early (bench E, 2026-12-24/29: RetroGPU's docs/3dlabs.md, "A killed program's Sync tag"). */
extern uint32_t rg_settle_pm2_out;

/* A Radeon (R100 to R500, 1002:any id the layer knows) or a Rage 128 left to finish what it has queued, bounded as the settle's
 * drain, with nothing written: IDLE or DRAINED (its command processor still on, for a machine switched away that comes
 * back), DEAD if it's still busy after the wait (then rg_engine_settle). Any other card: UNKNOWN. mmio: the register
 * BAR (BAR 2) as GLOS mapped it, the whole BAR: 64 KB on the R100-R200 and the R500, 32 KB on the R300/R400 (RV350:
 * RB3D_DSTCACHE_CTLSTAT at 4E4Ch is past 16 KB, and the settle's R300 reset writes it); the Rage 128: its 16 KB. The
 * SiS 6326 too (mmio its BAR 1, as the settle's): its 2D engine (and the 3D engine while SR39 D2 is on) waited for,
 * nothing written to either (SR05's lock opened to read SR39, and put back); 8284 D31 set alone after the wait is 3D
 * drawing's leftover, DRAINED; a window reading ffff, UNKNOWN. NV (W3) too: the settle's test and mapping, nothing
 * written. */
int rg_engine_drain(uint16_t vendor, uint16_t device, volatile void *mmio);

#endif
