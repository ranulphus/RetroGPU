/* sys.h - platform port interface for the Matrox HAL.
 *
 * One implementation per environment (hal/port/):
 *   ow_dos4g.c  Open Watcom inside a DOS/4GW process (MGA-Glide runtime)
 *   djgpp.c     DJGPP + CWSDPMI (DOS-GL)
 *   host.c      Linux host: fake PCI + VRAM for unit tests and replay
 *   linux.c     Linux userspace on real hardware via sysfs (cuda6 rig)
 *   glos.c      GLOS's kernel (built only there, with the FPU-free files:
 *               no real-mode calls, conventional memory or hooks)
 */
#ifndef MGA_SYS_H
#define MGA_SYS_H
#include "mga/types.h"

/* Port I/O. */
uint8_t  sys_inb(uint16_t port);
uint16_t sys_inw(uint16_t port);
uint32_t sys_inl(uint16_t port);
void     sys_outb(uint16_t port, uint8_t v);
void     sys_outw(uint16_t port, uint16_t v);
void     sys_outl(uint16_t port, uint32_t v);

/* Map a physical range (PCI aperture) and return a CPU pointer to it.
 * Returns NULL on failure. */
volatile void *sys_map_phys(uint32_t phys, uint32_t size);
void sys_unmap_phys(volatile void *p, uint32_t size);

/* Real-mode interrupt call (VBE, PCI BIOS). Segment registers and the
 * general registers use the DPMI "real mode call structure" layout. */
typedef struct {
    uint32_t edi, esi, ebp, reserved, ebx, edx, ecx, eax;
    uint16_t flags, es, ds, fs, gs, ip, cs, sp, ss;
} sys_rmregs;
int sys_rm_int(uint8_t intno, sys_rmregs *r);

/* Conventional-memory buffer for real-mode calls: returns a linear pointer
 * and the real-mode segment. */
void *sys_dos_alloc(uint32_t bytes, uint16_t *rm_segment);
void  sys_dos_free(void *p);

/* Extended memory for a card's DMA where conventional memory can't hold it (the G400's WARP rings: docs/g400-warp.md,
 * "Memory"): an XMS block, physically contiguous (HIMEMX's blocks are; GLOS's are runs of frames), through the XMS
 * driver's entry (INT 2Fh AX=4310h, called by DPMI 0301h): allocated (09h, whole KB), locked (0Ch: DX:BX its physical
 * address, *phys) and mapped (DPMI 0800h). Returns a pointer to it, or NULL with nothing held and sys_xms_err saying
 * why. One block at a time. sys_xms_free gives it back (DPMI 0801h, XMS 0Dh, 0Ah). stop is called before the port
 * gives the block back itself, at the program's exit or a fault (the DJGPP port's atexit and signal handlers; the Open
 * Watcom port's exit and fault hooks, through sys_xms_exit): the caller's DMA from it halted there, without waiting.
 * The ports with no real mode (the host, Linux; GLOS's kernel builds no caller) have none: NULL. */
void *sys_xms_alloc(uint32_t bytes, uint32_t *phys, void (*stop)(void));
void  sys_xms_free(void);
void  sys_xms_exit(void);       /* (stop, then sys_xms_free; nothing when no block is held) */
extern uint32_t sys_xms_err;    /* the last refusal, SYS_XMS_ERR(step, code); 0 none */
#define SYS_XMS_ERR(step, code) ((uint32_t)(step) << 16 | ((uint32_t)(code) & 0xFFFFu))
enum { SYS_XMS_NONE = 1,        /* no XMS driver (INT 2Fh AX=4300h: AL not 80h), or a port without */
       SYS_XMS_ALLOC,           /* 09h refused: code its BL (A0h: no memory left) */
       SYS_XMS_LOCK,            /* 0Ch refused: its BL */
       SYS_XMS_MAP,             /* DPMI 0800h refused: code its AX where the port has it (8021h: a GLOS machine's) */
       SYS_XMS_HELD };          /* a block held already */
/* DOS-GL's DGL_DMA_MEM (the DJGPP port, read once): 0 auto, 1 dos, 2 xms (mga/warp.h's WARP_MEM_*); -1 not set, or
 * another port (Glide sets warp_dma_mem from its dma_mem setting). */
int sys_dma_mem_env(void);

/* GLOS (API 2.0, DRAW CACHE; 1.4 had it as GLOS_FN_CACHE): conventional memory the program has from
 * DOS made write-combining, `lin` its linear address (the segment times
 * 16), whole 64 KB units below 80000h. 0, or -1 without GLOS or when it
 * can't. */
int sys_cache_wc(uint32_t lin, uint32_t bytes);
extern int sys_cache_wc_err;    /* why the last call failed: -1 no GLOS, else GLOS's error code */
/* The same with the type GLOS's DRAW CACHE takes: 1 write-combining (sys_cache_wc's), 0 uncached again (GLOS API
 * 2.11, for a display card's BAR pages as well as DOS memory), 6 write-back; 4 write-through (2.45: a locked XMS
 * block's pages on a CPU without the PAT, warp.c's rings; an older GLOS refuses it, GLOS_E_ARGUMENT). */
int sys_cache_type(uint32_t lin, uint32_t bytes, unsigned type);
/* GLOS's API minor (CORE VERSION; 45 for 2.45), -1 without GLOS or for a major other than 2: whether a newer DRAW CACHE
 * type may be asked for. The DJGPP and Open Watcom ports (cold, run once); -1 in the others. sys_cache_wc_err stays. */
int sys_glos_minor(void);
/* GLOS 2.19's question (DRAW CACHE, GLOS_CACHE_QUERY): how the CPU writes whole pages of a card's memory the
 * program mapped: 1 write-combining, 0 uncached, 0x101 some of each; -1 no answer (no GLOS, or one before 2.19). */
int sys_cache_query(uint32_t lin, uint32_t bytes);
/* A pointer's linear address in the DPMI host's space (what physical mappings return and the cache calls take). */
uint32_t sys_linear(const volatile void *p);

/* A card's frame buffer phys..phys+bytes made write-combining by a variable MTRR (hal/include/mga/mtrr.h), by the
 * program itself (hal/src/mtrr_fb.c). Only where it runs at ring 0: DJGPP under CWSDPR0, the owner's choice of
 * 2026-12-07, and Glide's runtime under DOS/4GW without a memory manager (under CWSDPMI, EMM386, GLOS or Windows
 * only the host can: GLOS does for the cards on its list). The card by its PCI IDs (vendor 0: not known, the VBE
 * path's): every card's by default (D6-G, 2026-12-07) but one known not to take it (mtrr_card_known_bad, mga/mtrr.h);
 * sys_wc_mode says what else: 0 never, 1 every card not known bad (the default), 2 any card; DOS-GL's DGL_WC (0 never, 1 any) overrides it, Glide sets it from its wc setting. The range
 * goes back as it was at exit. A range found write-combining already (WCSET.COM's, a BIOS's) is said, whatever the
 * card. The result, kept in sys_wc_state too: MTRR_PLAN_SET or MTRR_PLAN_ALREADY (it is write-combining), an
 * MTRR_E_ code, or one of these: */
#define SYS_WC_SET       0              /* set by this call (MTRR_PLAN_SET) */
#define SYS_WC_ALREADY   1              /* write-combining already (MTRR_PLAN_ALREADY) */
#define SYS_WC_RING3     (-10)          /* not at ring 0 */
#define SYS_WC_OFF       (-11)          /* DGL_WC=0 */
#define SYS_WC_KNOWN_BAD (-12)          /* a card known not to take it, without DGL_WC=1 */
#define SYS_WC_NOPORT    (-13)          /* this port doesn't (GLOS's kernel, the host, Linux, Open Watcom) */
int sys_wc_fb(uint32_t phys, uint32_t bytes, unsigned vendor, unsigned device);
extern int sys_wc_state;                /* the last call's result: SYS_WC_NOPORT before any */
extern int sys_wc_mode;
extern uint32_t sys_wc_base, sys_wc_bytes;      /* ... while >= 0, the range write-combining */
const char *sys_wc_text(int r);         /* a result as words, for the log */
void sys_wc_release(void);              /* the range this program set given back (at exit; the port calls it) */
void sys_wc_again(void);                /* ... and set again after a release (Glide: a game's init after its shutdown) */
/* The privileged primitives mtrr_fb.c uses, from the ports that have them (DJGPP, Open Watcom). */
int sys_cpu_ring0(void);
int sys_cpu_mtrr(unsigned *phys_bits);  /* CPUID says MTRRs; the physical address width (0x80000008), 0 unknown */
uint64_t sys_rdmsr(uint32_t msr);
void sys_mtrr_var_write(unsigned reg, uint64_t base, uint64_t mask);    /* by the SDM's procedure */
int sys_wc_env(void);                   /* DOS-GL's DGL_WC: 0, 1, or -1 not set (none in Glide's runtime) */
void sys_wc_at_exit(void (*fn)(void));

/* Pointer to real-mode memory seg:off (first megabyte). */
void *sys_real_ptr(uint16_t seg, uint16_t off);

/* Monotonic microsecond-ish clock for timeouts (resolution varies). */
uint32_t sys_time_us(void);
void     sys_delay_us(uint32_t us);
/* The same clock in nanoseconds, 64 bits (DOS-GL's dglTimeNS: SDL's timer), and what it reads, with its rate in kHz
 * (the DJGPP port: "tsc", the CPU's time-stamp counter measured against the PIT at sys_clock_start, "tsc (ticks)"
 * measured by the BIOS tick where the PIT jitters, or "uclock ..." with the reason: mga/tscclock.h;
 * DGL_CLOCK=uclock|tsc|ticks). The ports DOS-GL runs on: DJGPP, Linux, the host; Open Watcom's sys_clock_name too ("tsc",
 * or "pit ..." its timer's: hal/port/ow_dos4g.c), not sys_time_ns. */
uint64_t sys_time_ns(void);
const char *sys_clock_name(uint32_t *khz);
/* The clock's counter measured now, once (the DJGPP port: its rate, 110 ms to 2.4 s; the others' clocks need no
 * measure): by a layer at its start, before any lock (DOS-GL's dglEnumModes and dglInit, Glide's grGlideInit). Until
 * then, and in a program that never asks, the clock is uclock()'s: a reading never measures, as a program's first
 * may be inside a lock nothing may hold up (GLOS's GPU lock: its watchdog ends the app after 500 ms). */
void sys_clock_start(void);
/* The Open Watcom port's clock (Glide's MGAGLIDE clock=, set before sys_clock_start; DOS-GL's DJGPP port reads
 * DGL_CLOCK): SYS_CLOCK_AUTO the TSC where there is one, else the PC's timer (mga/pitclock.h); SYS_CLOCK_PIT the timer;
 * SYS_CLOCK_TSC the TSC, not watched; SYS_CLOCK_TICKS the TSC measured by the BIOS tick alone; SYS_CLOCK_BIOS the BIOS
 * tick alone (54.9 ms steps: the port's clock before 2026-12-16). The other ports have none. */
enum { SYS_CLOCK_AUTO, SYS_CLOCK_PIT, SYS_CLOCK_TSC, SYS_CLOCK_TICKS, SYS_CLOCK_BIOS };
extern int sys_clock_how;
/* Set by a layer holding such a lock (DOS-GL: GLOS's GPU lock in use, rg_lock): while it returns nonzero neither
 * sys_clock_start nor the port's watch measures. */
extern int (*sys_clock_busy)(void);
/* Set by a layer that logs (DOS-GL: its DGL-CLOCK line again): called once a change of the clock mid-run, at a reading
 * outside such a lock (the DJGPP port's watch: the TSC measured again, kept, or taken back from a uclock() that
 * stopped; sys_clock_name says which). */
extern void (*sys_clock_changed)(void);
extern uint32_t sys_time_backs; /* times the port's clock read behind its last reading and was held (DJGPP's uclock,
                                   Open Watcom's timer: IRQ 0 late after the count wrapped) */
extern uint32_t sys_time_held;  /* nonzero while it is held (the last reading): times read then are behind */

/* Fault and exit hooks. The fault hook runs for divide error, invalid
 * opcode, #GP and #PF, on a private stack, with the exception number,
 * error code and faulting EIP; the exit hook runs when the program asks
 * DOS to terminate (INT 21h, AH=4Ch). Both always chain to the previous
 * handler afterwards. Ports without them return -1. */
typedef void (*sys_fault_fn)(int exc, uint32_t err, uint32_t eip);
typedef void (*sys_exit_fn)(void);
int  sys_hook_faults(sys_fault_fn fn);
void sys_unhook_faults(void);
int  sys_hook_exit(sys_exit_fn fn);
void sys_unhook_exit(void);

/* End the whole program now with this exit code (DOS: INT 21h, AH=4Ch, so
 * an installed exit hook runs first). Does not return. */
void sys_terminate(int code);

/* Plain memory for HAL-owned tables (not VRAM). */
void *sys_alloc(uint32_t bytes);
void  sys_free(void *p);

#endif
