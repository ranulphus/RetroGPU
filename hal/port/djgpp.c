/* djgpp.c - HAL port for DJGPP programs under CWSDPMI (DOS-GL).
 *
 * Apertures are mapped with DPMI 0800h and reached through near pointers
 * (__djgpp_nearptr_enable), so a mapped linear address is offset by
 * __djgpp_base_address. Callers that toggle nearptr off must re-enable it
 * before calling into the HAL. */
#include "mga/sys.h"
#include "mga/mtrr.h"
#include "mga/tscclock.h"
#include <dpmi.h>
#include <go32.h>
#include <pc.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/exceptn.h>
#include <sys/farptr.h>
#include <string.h>
#include <sys/nearptr.h>
#include <time.h>

uint8_t  sys_inb(uint16_t p) { return inportb(p); }
uint16_t sys_inw(uint16_t p) { return inportw(p); }
uint32_t sys_inl(uint16_t p) { return inportl(p); }
void sys_outb(uint16_t p, uint8_t v) { outportb(p, v); }
void sys_outw(uint16_t p, uint16_t v) { outportw(p, v); }
void sys_outl(uint16_t p, uint32_t v) { outportl(p, v); }

volatile void *sys_map_phys(uint32_t phys, uint32_t size)
{
    __dpmi_meminfo mi;
    if (!__djgpp_nearptr_enable())
        return NULL;
    mi.address = phys;
    mi.size = size;
    if (__dpmi_physical_address_mapping(&mi) != 0)
        return NULL;
    return (volatile void *)(mi.address - (uint32_t)__djgpp_base_address);
}

void sys_unmap_phys(volatile void *p, uint32_t size)
{
    __dpmi_meminfo mi;
    mi.address = (uint32_t)(uintptr_t)p + (uint32_t)__djgpp_base_address;
    mi.size = size;
    __dpmi_free_physical_address_mapping(&mi);
}

int sys_rm_int(uint8_t intno, sys_rmregs *r)
{
    __dpmi_regs d;
    memset(&d, 0, sizeof d);
    d.d.edi = r->edi; d.d.esi = r->esi; d.d.ebp = r->ebp;
    d.d.ebx = r->ebx; d.d.edx = r->edx; d.d.ecx = r->ecx; d.d.eax = r->eax;
    d.x.es = r->es; d.x.ds = r->ds; d.x.fs = r->fs; d.x.gs = r->gs;
    if (__dpmi_int(intno, &d) != 0)
        return -1;
    r->edi = d.d.edi; r->esi = d.d.esi; r->ebp = d.d.ebp;
    r->ebx = d.d.ebx; r->edx = d.d.edx; r->ecx = d.d.ecx; r->eax = d.d.eax;
    r->flags = d.x.flags; r->es = d.x.es; r->ds = d.x.ds;
    return 0;
}

#define DOS_BLOCKS 8
static struct { void *p; int sel; } dos_blocks[DOS_BLOCKS];

void *sys_dos_alloc(uint32_t bytes, uint16_t *rm_segment)
{
    int i, sel, seg;
    for (i = 0; i < DOS_BLOCKS && dos_blocks[i].p; i++)
        ;
    if (i == DOS_BLOCKS || !__djgpp_nearptr_enable())
        return NULL;
    seg = __dpmi_allocate_dos_memory((int)((bytes + 15) >> 4), &sel);
    if (seg < 0)
        return NULL;
    *rm_segment = (uint16_t)seg;
    dos_blocks[i].p = (void *)((uint32_t)seg * 16u - (uint32_t)__djgpp_base_address);
    dos_blocks[i].sel = sel;
    return dos_blocks[i].p;
}

void sys_dos_free(void *p)
{
    int i;
    for (i = 0; i < DOS_BLOCKS; i++) {
        if (dos_blocks[i].p == p) {
            __dpmi_free_dos_memory(dos_blocks[i].sel);
            dos_blocks[i].p = NULL;
        }
    }
}

/* ---- The clock: the CPU's time-stamp counter, or DJGPP's uclock() (mga/tscclock.h) ----------------------------
 *
 * uclock() reads a tick (54.9 ms) behind when the PIT has wrapped but IRQ 0
 * hasn't yet counted it at 0x46C: in 86Box 3 or 4 times a minute of reading,
 * on plain DOS as under GLOS. A wait's (uint32_t)(now - start) then reads as
 * 71 minutes, a false timeout. So the clock stands still until uclock()
 * passes its last reading; sys_time_backs counts the steps back. */
uint32_t sys_time_backs;
uint32_t sys_time_held;
static uclock_t uc_last;        /* (uclock_us's latest reading, held) */
static int uc_behind;

/* (sys_time_us as it was, kept in .text where it was: the clock without a TSC; the new code goes after all other
   code, .text.clock and .text.unlikely, so that the layout before it stays: gl/docs/dx7.md, a game moved 1-3% with
   its code's addresses alone) */
static __attribute__((noinline)) uint32_t uclock_us(void)
{
    uclock_t t = uclock();
    if (t < uc_last) {
        if (!uc_behind)
            sys_time_backs++;
        uc_behind = 1;
        t = uc_last;
    } else {
        uc_behind = 0;
    }
    uc_last = t;
    sys_time_held = (uint32_t)uc_behind;
    return (uint32_t)((unsigned long long)t * 1000000ull / UCLOCKS_PER_SEC);
}

void sys_delay_us(uint32_t us)
{
    uint32_t start = sys_time_us();
    while ((uint32_t)(sys_time_us() - start) < us)
        ;
}

void *sys_alloc(uint32_t bytes) { return malloc(bytes); }
void sys_free(void *p) { free(p); }

void *sys_real_ptr(uint16_t seg, uint16_t off)
{
    __djgpp_nearptr_enable();
    return (void *)((((uint32_t)seg << 4) + off) - (uint32_t)__djgpp_base_address);
}

/* ---- Fault and exit hooks ----------------------------------------------
 * DJGPP turns CPU exceptions into signals: #GP and #PF into SIGSEGV, #UD
 * into SIGILL, divide error into SIGFPE; the exception number and faulting
 * EIP are in __djgpp_exception_state. The hook runs first, then the
 * previous handler (DJGPP's default prints the traceback and exits). The
 * exit hook runs from atexit and on Ctrl-Break (SIGINT). */
static const int fault_sigs[] = { SIGSEGV, SIGILL, SIGFPE };
static void (*prev_fault[3])(int);
static sys_fault_fn fault_fn;
static sys_exit_fn exit_fn;
static void (*prev_int)(int);
static int exit_registered, in_hook;

static void chain(int sig, void (*prev)(int))
{
    signal(sig, prev == SIG_IGN ? SIG_DFL : prev);
    if (prev != SIG_DFL && prev != SIG_IGN && prev != SIG_ERR)
        prev(sig);
    else
        raise(sig);
}

static void on_fault(int sig)
{
    int i;
    for (i = 0; i < 3 && fault_sigs[i] != sig; i++)
        ;
    if (fault_fn && !in_hook) {
        in_hook = 1;
        fault_fn(__djgpp_exception_state_ptr ? (int)__djgpp_exception_state->__signum : -1, 0,
                 __djgpp_exception_state_ptr ? (uint32_t)__djgpp_exception_state->__eip : 0);
        in_hook = 0;
    }
    chain(sig, i < 3 ? prev_fault[i] : SIG_DFL);
}

int sys_hook_faults(sys_fault_fn fn)
{
    int i;
    if (!fault_fn)
        for (i = 0; i < 3; i++)
            prev_fault[i] = signal(fault_sigs[i], on_fault);
    fault_fn = fn;
    return 0;
}

void sys_unhook_faults(void)
{
    int i;
    if (!fault_fn)
        return;
    for (i = 0; i < 3; i++)
        signal(fault_sigs[i], prev_fault[i]);
    fault_fn = NULL;
}

static void run_exit_hook(void)
{
    sys_exit_fn fn = exit_fn;
    exit_fn = NULL;             /* once only */
    if (fn)
        fn();
}

static void on_break(int sig)
{
    run_exit_hook();
    chain(sig, prev_int);
}

int sys_hook_exit(sys_exit_fn fn)
{
    if (!exit_registered) {
        atexit(run_exit_hook);
        prev_int = signal(SIGINT, on_break);
        exit_registered = 1;
    }
    exit_fn = fn;
    return 0;
}

void sys_unhook_exit(void)
{
    exit_fn = NULL;
}

void sys_terminate(int code) { exit(code); }

/* GLOS's DRAW CACHE (sys.h; API 2.0, for any program): through the entry DPMI 0A00h "GLOS" gives. EAX the
   call (2.0's GLOS_FN(DRAW, 10)), EBX its structure: its size, the address, the bytes, the type (1: write-
   combining); the carry flag says it failed, with GLOS's error in EAX. */
int sys_cache_wc_err;
uint32_t sys_linear(const volatile void *p) { return (uint32_t)(uintptr_t)p + (uint32_t)__djgpp_base_address; }

/* ---- the privileged primitives for write-combining by the MTRRs (hal/src/mtrr_fb.c's sys_wc_fb)
 *
 * CWSDPR0 runs the program at ring 0 and maps physical memory (DPMI 0800h) with PCD alone, no PWT (CWSDPMI r7's
 * paging.c, physical_map): UC- by the PAT's entry 2, and on a Pentium II the MTRR's type, so a write-combining
 * range takes effect in the program's own mapping (SDM 11.5.2.2). */
int sys_cpu_ring0(void)
{
    unsigned short cs;
    __asm__ __volatile__("movw %%cs, %0" : "=r"(cs));
    return (cs & 3) == 0;
}

static void cpu_id(uint32_t leaf, uint32_t r[4])
{
    __asm__ __volatile__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
}

int sys_cpu_mtrr(unsigned *phys_bits)
{
    uint32_t a, b, r[4];
    __asm__ __volatile__("pushfl\n\tpopl %0\n\tmovl %0, %1\n\txorl $0x200000, %0\n\tpushl %0\n\tpopfl\n\t"
                         "pushfl\n\tpopl %0\n\tpushl %1\n\tpopfl" : "=&r"(a), "=&r"(b) :: "cc");
    *phys_bits = 0;
    if (!((a ^ b) & 0x200000u))         /* (EFLAGS.ID doesn't toggle: no CPUID) */
        return 0;
    cpu_id(1, r);
    if (!(r[3] & (1u << 12)))           /* (CPUID.1:EDX.MTRR) */
        return 0;
    cpu_id(0x80000000u, r);
    if (r[0] >= 0x80000008u) {
        cpu_id(0x80000008u, r);
        *phys_bits = r[0] & 0xFFu;
    }
    return 1;
}

uint64_t sys_rdmsr(uint32_t msr)
{
    uint32_t lo, hi;
    __asm__ __volatile__("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return (uint64_t)hi << 32 | lo;
}

static void wr_msr(uint32_t msr, uint64_t v)
{
    __asm__ __volatile__("wrmsr" :: "c"(msr), "a"((uint32_t)v), "d"((uint32_t)(v >> 32)) : "memory");
}

/* By the SDM's procedure (11.11.7.2), as GLOS's kernel/arch/mtrr.c makes it: interrupts off, caching off and the
 * caches written back, the TLB flushed (CR4.PGE cleared and set again, for global pages), the MTRRs off around
 * the write. */
void sys_mtrr_var_write(unsigned i, uint64_t base, uint64_t mask)
{
    uint32_t fl, cr0, cr3, cr4;
    uint64_t def;
    __asm__ __volatile__("pushfl\n\tpopl %0\n\tcli" : "=r"(fl) :: "memory");
    __asm__ __volatile__("movl %%cr0, %0" : "=r"(cr0));
    __asm__ __volatile__("movl %0, %%cr0\n\twbinvd" :: "r"((cr0 | 0x40000000u) & ~0x20000000u) : "memory");
    __asm__ __volatile__("movl %%cr4, %0" : "=r"(cr4));         /* (every CPU with MTRRs has CR4) */
    __asm__ __volatile__("movl %0, %%cr4" :: "r"(cr4 & ~0x80u) : "memory");     /* (PGE off: the whole TLB) */
    __asm__ __volatile__("movl %%cr3, %0\n\tmovl %0, %%cr3" : "=r"(cr3) :: "memory");
    def = sys_rdmsr(MTRR_MSR_DEFTYPE);
    wr_msr(MTRR_MSR_DEFTYPE, def & ~(uint64_t)MTRR_DEF_E);
    wr_msr(MTRR_MSR_PHYSBASE0 + 2u * i, base);
    wr_msr(MTRR_MSR_PHYSBASE0 + 2u * i + 1u, mask);
    __asm__ __volatile__("wbinvd\n\tmovl %%cr3, %0\n\tmovl %0, %%cr3" : "=r"(cr3) :: "memory");
    wr_msr(MTRR_MSR_DEFTYPE, def);
    __asm__ __volatile__("movl %0, %%cr0" :: "r"(cr0) : "memory");
    __asm__ __volatile__("movl %0, %%cr4" :: "r"(cr4) : "memory");
    __asm__ __volatile__("pushl %0\n\tpopfl" :: "r"(fl) : "memory", "cc");
}

int sys_wc_env(void)                    /* DGL_WC: 0 never, 1 any card; -1 not set */
{
    const char *e = getenv("DGL_WC");
    return e && (*e == '0' || *e == '1') ? *e - '0' : -1;
}

void sys_wc_at_exit(void (*fn)(void)) { atexit(fn); }
int sys_cache_wc(uint32_t lin, uint32_t bytes) { return sys_cache_type(lin, bytes, 1); }
int sys_cache_type(uint32_t lin, uint32_t bytes, unsigned type)
{
    static struct { unsigned long off; unsigned short sel; } __attribute__((packed)) entry;
    static int found;                   /* 1 GLOS, -1 none */
    __dpmi_paddr p;
    static struct { unsigned size, address, bytes, type; } q;
    unsigned a = 0x0002020Au, b = (unsigned)&q, c = 0, d = 0;      /* GLOS_DRAW_CACHE */
    unsigned char failed;
    if (!found) {
        found = -1;
        if (__dpmi_get_vendor_specific_api_entry_point("GLOS", &p) == 0) {
            entry.off = p.offset32;
            entry.sel = p.selector;
            found = 1;
        }
    }
    if (found < 0) {
        sys_cache_wc_err = -1;
        return -1;
    }
    q.size = sizeof q, q.address = lin, q.bytes = bytes, q.type = type;    /* GLOS_CACHE_ */
    __asm__ __volatile__("lcall *%[e]\n\tsetc %[f]"
                         : "+a"(a), "+b"(b), "+c"(c), "+d"(d), [f] "=m"(failed)
                         : [e] "m"(entry)
                         : "esi", "edi", "cc", "memory");
    sys_cache_wc_err = failed ? (int)a : 0;
    return failed ? -1 : (type == 0x100u ? (int)q.type : 0);
}

int sys_cache_query(uint32_t lin, uint32_t bytes)
{
    uint32_t b = lin & ~0xFFFu;
    return sys_cache_type(b, ((lin + bytes + 0xFFFu) & ~0xFFFu) - b, 0x100u);  /* (whole pages; q.type the answer) */
}

/* ---- The clock (sys_time_us, sys_time_ns): the CPU's time-stamp counter where it has one -----------------------
 *
 * uclock() latches and reads the PIT; in GLOS's machines each of its three port accesses traps, and DOS-GL reads its
 * clock in every engine wait, the swap and the statistics, SDL's timer through dglTimeNS. So the TSC
 * (mga/tscclock.h): its rate measured once, when the program asks (sys_clock_start: DOS-GL's dglEnumModes and dglInit,
 * Glide's grGlideInit), then read alone; until then, and in a program that never asks (the HAL's own, GLOS's GPUTEST),
 * uclock()'s clock, as before. Never at a reading: a program's first may be inside a lock nothing may hold up (a GLOS
 * app's engine wait inside its GPU lock: GLOS's watchdog ends it after 500 ms). The quick route against uclock() (110 to
 * 170 ms: three samples a BIOS tick apart); where that never holds together (a GLOS machine's virtual PIT), the tick
 * route on the BIOS tick alone (about 0.9 s: 8 ticks and 8 more), and in a GLOS machine at once (GLOS's SYS STAT
 * names the machine: glos_machine; plain DOS and the system VM ask the quick route first). Without a TSC (the 486s),
 * with RDTSC faulting (CR4.TSD), with neither route holding, or with DGL_CLOCK=uclock: uclock(), as before. Nor
 * while sys_clock_busy says such a lock is held (DOS-GL's: GLOS's GPU lock in use), the watch's measures neither.
 * DGL_CLOCK=tsc: the TSC without the watch; DGL_CLOCK=ticks: the tick route alone (tests, and machines).
 *
 * The watch: every 2 s of counts, a look at the BIOS tick (0x46C, memory: no trap) against the counter since the
 * window began (begun again every 4096 ticks, 3.75 min). A drift of 3% (tsc_drifted) counts only when the window
 * before drifted the same way (tsc_watch_step: a late tick shows one way, then the other). Slow twice: the rate
 * measured again by the route that measured it, taken if it changed that way (a K8's counter runs at its P-state's
 * clock: nothing changes that under DOS or GLOS, but nothing promises it), else the counter slows in the CPU's halts
 * (a K8's in C1E, GLOS idle): uclock()'s clock from then on. Fast twice: BIOS ticks lost (interrupts held off, a machine
 * GLOS didn't run), or a rate that rose: measured again by the quick route at most three times a run, never by the
 * tick route (whose ticks are the ones lost); the counter goes on. Every change goes on from where the clock was. */
#define CLK_TEXT __attribute__((noinline, section(".text.clock")))
#define CLK_COLD __attribute__((cold, noinline))
#define CLK_RO __attribute__((section(".text.clockro")))     /* (DJGPP's strings go in .text: these after it) */

enum { CLK_START, CLK_TSC, CLK_UCLOCK };
enum { NM_TSC, NM_UC_ENV, NM_UC_NONE, NM_UC_FAULTS, NM_UC_REFUSED, NM_UC_BACK, NM_UC_DRIFT, NM_UC_NOTYET };
static const char clk_names[][40] CLK_RO = {
    "tsc", "uclock (DGL_CLOCK=uclock)", "uclock (no TSC)", "uclock (RDTSC faults)",
    "uclock (the TSC's rate not measured)", "uclock (the TSC went back)", "uclock (the TSC ran slow)",
    "uclock (the TSC not asked for)"
};
static const char clk_more[][32] CLK_RO = { " (ticks)", " (measured again)", " (DGL_CLOCK=tsc: not watched)",
                                            " (ticks, machine %u)" };
static const char clk_env[][10] CLK_RO = { "DGL_CLOCK", "tsc", "uclock", "ticks", "GLOS" };

static struct {
    int mode;
    uint32_t base_us, mult_us, mult_ns;
    uint64_t base_tsc;          /* the counter where the clock read base_us and base_ns */
    uint64_t span;              /* counts past base_tsc before a look: the watch's, or a counter gone back */
    uint64_t base_ns;
    uint64_t hz;                /* the counter's measured rate */
    uint64_t watch_tsc;         /* the counter and the BIOS tick read together: the window's start */
    uint32_t watch_tick;
    int watch;                  /* 0 with DGL_CLOCK=tsc */
    int seen;                   /* the last window's drift (tsc_watch_step) */
    int fast_left;              /* quick measures left for fast drifts */
    int force;                  /* TSC_ROUTE_TICKS with DGL_CLOCK=ticks */
    int route;                  /* the route that measured the rate: TSC_ROUTE_ */
    int again;                  /* the rate measured again by the watch */
    uint32_t machine;           /* GLOS's native machine the program runs in (glos_machine), 0 none */
    uint32_t uc_us;             /* uclock's clock: its readings plus these (going on from the TSC's) */
    uint64_t uc_ns;
    int name;                   /* NM_ */
    jmp_buf *jb;                /* tsc_reads' */
    char text[80];              /* sys_clock_name's */
} clk __attribute__((section(".bss.clock")));   /* (after all .data, before .bss: .bss keeps its layout) */
int (*sys_clock_busy)(void) __attribute__((section(".bss.clock")));

/* A lock nothing may hold up is held (sys.h: GLOS's GPU lock, DOS-GL's hook): no measure now. */
static inline int clk_busy(void)
{
    return sys_clock_busy && sys_clock_busy();
}

static inline uint64_t rd_tsc(void)
{
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return (uint64_t)hi << 32 | lo;
}

/* The measure's reads (tsc_reads). */
static CLK_COLD uint64_t rd_tsc_cold(void) { return rd_tsc(); }
static CLK_COLD uint64_t rd_pit(void) { return (uint64_t)uclock(); }
static CLK_COLD uint32_t bios_tick(void) { return _farpeekl(_dos_ds, 0x46C); }

/* CPUID says a TSC (leaf 1, EDX bit 4); a CPU without CPUID (EFLAGS.ID fixed: a 386, most 486s) has none. */
static CLK_COLD int cpu_tsc(void)
{
    uint32_t a, b, r[4];
    __asm__ __volatile__("pushfl\n\tpopl %0\n\tmovl %0, %1\n\txorl $0x200000, %0\n\tpushl %0\n\tpopfl\n\t"
                         "pushfl\n\tpopl %0\n\tpushl %1\n\tpopfl" : "=&r"(a), "=&r"(b) :: "cc");
    if (!((a ^ b) & 0x200000u))
        return 0;
    __asm__ __volatile__("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(1u), "c"(0u));
    return (r[3] >> 4) & 1u;
}

/* RDTSC tried once with SIGSEGV and SIGILL caught (CR4.TSD set by the host: #GP outside ring 0), the handlers as
 * they were after. */
static CLK_COLD void clk_trap(int sig)
{
    (void)sig;
    longjmp(*clk.jb, 1);
}

static CLK_COLD int tsc_reads_ok(void)
{
    jmp_buf jb;
    void (*segv)(int) = signal(SIGSEGV, clk_trap), (*ill)(int) = signal(SIGILL, clk_trap);
    volatile int ok = 0;
    clk.jb = &jb;
    if (!setjmp(jb)) {
        (void)rd_tsc();
        ok = 1;
    }
    signal(SIGSEGV, segv);
    signal(SIGILL, ill);
    return ok;
}

/* GLOS's native machine this program runs in (SYS STAT, STAT SYSTEM: tsc_glos_machine), 0 for the system VM or
 * plain DOS. Through the entry DPMI 0A00h "GLOS" gives (as sys_cache_type's), with GLOS's numbers from
 * mga/tscclock.h: no GLOS header here, and on plain DOS only the DPMI call that finds no GLOS. */
static CLK_COLD uint32_t glos_machine(void)
{
    struct { unsigned long off; unsigned short sel; } __attribute__((packed)) entry;
    struct { unsigned size, kind, buffer, room, length, count; } q;
    unsigned char buf[1024], failed;    /* (room for the structure as GLOS grows it: fields only ever join its end) */
    unsigned a = TSC_GLOS_SYS_STAT, b = (unsigned)&q, c = 0, d = 0;
    char name[sizeof clk_env[4]];
    __dpmi_paddr p;
    memcpy(name, clk_env[4], sizeof name);
    if (__dpmi_get_vendor_specific_api_entry_point(name, &p) != 0)
        return 0;
    entry.off = p.offset32;
    entry.sel = p.selector;
    memset(buf, 0, sizeof buf);
    q.size = sizeof q, q.kind = TSC_GLOS_STAT_SYSTEM, q.buffer = (unsigned)buf, q.room = sizeof buf;
    q.length = q.count = 0;
    __asm__ __volatile__("lcall *%[e]\n\tsetc %[f]"
                         : "+a"(a), "+b"(b), "+c"(c), "+d"(d), [f] "=m"(failed)
                         : [e] "m"(entry)
                         : "esi", "edi", "cc", "memory");
    return failed ? 0 : tsc_glos_machine(buf, q.length);
}

/* The rate by the routes (tsc_measure; `force` TSC_ROUTE_TICKS for the tick route alone), the route in *route: 0
 * refused. *tsc_at and *pit_at: the quick route's last sample (*pit_at ~0 after the tick route). */
static CLK_COLD uint64_t clk_measure(int force, uint64_t *tsc_at, uint64_t *pit_at, int *route)
{
    static const tsc_reads reads CLK_RO = { rd_tsc_cold, rd_pit, bios_tick };
    (void)uclock();                     /* (its first call sets the PIT counting linearly, mode 2, and waits a tick) */
    *pit_at = ~0ull;
    return tsc_measure(&reads, force, tsc_at, pit_at, route);
}

/* The counter at hz from counter t on, the clock there us and ns; the watch begun. */
static CLK_COLD void clk_tsc(uint64_t hz, uint64_t t, uint32_t us, uint64_t ns)
{
    clk.hz = hz;
    clk.mult_us = tsc_mult(hz, 1000000u, TSC_US_SHIFT);
    clk.mult_ns = tsc_mult(hz, 1000000000u, TSC_NS_SHIFT);
    clk.base_tsc = t;
    clk.base_us = us;
    clk.base_ns = ns;
    clk.span = clk.watch ? 2u * hz : 1ull << 62;
    clk.watch_tsc = t;
    clk.watch_tick = bios_tick();
    clk.seen = 0;
    clk.mode = CLK_TSC;
}

/* The TSC's clock from now on, going on from uclock's (or starting where uclock() reads): 0, or -1 when both routes
 * were refused. After the quick route the clock goes on from its last sample; after the tick route, from uclock's
 * clock read now (held: never behind a reading already given). */
static CLK_COLD int clk_to_tsc(void)
{
    uint64_t t, pit, hz = clk_measure(clk.force, &t, &pit, &clk.route);
    uint32_t us;
    if (!hz)
        return -1;
    if (clk.route == TSC_ROUTE_PIT) {
        clk_tsc(hz, t, (uint32_t)(pit * 1000000ull / UCLOCKS_PER_SEC) + clk.uc_us, tsc_pit_to_ns(pit) + clk.uc_ns);
    } else {
        us = uclock_us() + clk.uc_us;
        t = rd_tsc();
        clk_tsc(hz, t, us, tsc_pit_to_ns((uint64_t)uc_last) + clk.uc_ns);
    }
    clk.name = NM_TSC;
    return 0;
}

/* uclock's clock from now on, going on from where the clock is (at the start, uclock's own readings: as before). No
 * second try at the TSC: a measure takes up to 2.4 s, and it must not come in the middle of a program's run (in a
 * GLOS app, inside its GPU lock: GLOS's watchdog ends it after 500 ms). */
static CLK_COLD void clk_to_uclock(int name)
{
    if (clk.mode == CLK_TSC) {
        uint64_t d = rd_tsc() - clk.base_tsc;
        if (d >= clk.span)
            d = clk.span;               /* (a counter gone back: on from the latest it could have read) */
        clk.uc_us = clk.base_us + (uint32_t)tsc_to_us(d, clk.mult_us) - uclock_us();
        clk.uc_ns = clk.base_ns + tsc_to_ns(d, clk.mult_ns) - tsc_pit_to_ns((uint64_t)uc_last);
    }
    clk.mode = CLK_UCLOCK;
    clk.name = name;
}

static CLK_COLD void clk_start(void)
{
    const char *e = getenv(clk_env[0]);
    clk.watch = !(e && !strcmp(e, clk_env[1]));
    clk.force = e && !strcmp(e, clk_env[3]) ? TSC_ROUTE_TICKS : TSC_ROUTE_PIT;
    clk.fast_left = 3;
    if (!(e && !strcmp(e, clk_env[2])) && (clk.machine = glos_machine()) != 0)
        clk.force = TSC_ROUTE_TICKS;    /* (a GLOS machine: its virtual PIT jitters, the quick route would only fail) */
    if (e && !strcmp(e, clk_env[2]))
        clk_to_uclock(NM_UC_ENV);
    else if (!cpu_tsc())
        clk_to_uclock(NM_UC_NONE);
    else if (!tsc_reads_ok())
        clk_to_uclock(NM_UC_FAULTS);
    else if (clk_to_tsc() != 0)
        clk_to_uclock(NM_UC_REFUSED);
}

/* The rate measured again after a drift (by `force`'s route), taken if it changed that way: 1, else 0. */
static CLK_COLD int clk_again(int drift, int force)
{
    uint64_t t, pit, d, hz;
    int route;
    hz = clk_measure(force, &t, &pit, &route);
    if (!tsc_rate_changed(clk.hz, hz, drift))
        return 0;
    t = rd_tsc();
    d = t - clk.base_tsc;
    clk_tsc(hz, t, clk.base_us + (uint32_t)tsc_to_us(d, clk.mult_us), clk.base_ns + tsc_to_ns(d, clk.mult_ns));
    clk.route = route;
    clk.again = 1;
    return 1;
}

/* The watch's look, every 2 s of counts (and a counter gone back). */
static CLK_COLD void clk_look(void)
{
    uint64_t t = rd_tsc(), d = t - clk.base_tsc, us;
    uint32_t tick, ticks;
    int step;
    if (d >= 1ull << 63) {
        clk_to_uclock(NM_UC_BACK);
        return;
    }
    clk.span = d + 2u * clk.hz;
    if (!clk.watch || clk_busy())
        return;                         /* (busy: the window goes on, judged at a look outside the lock) */
    tick = bios_tick();
    ticks = tsc_ticks_between(clk.watch_tick, tick);
    us = tsc_to_us(t - clk.watch_tsc, clk.mult_us);
    step = tsc_watch_look(us, ticks, &clk.seen);
    if (step == TSC_WATCH_KEEP && ticks < 4096u)
        return;
    if (step == TSC_WATCH_SLOW && !clk_again(1, clk.route)) {
        clk_to_uclock(NM_UC_DRIFT);  /* (slow in the halts) */
        return;
    }
    if (step == TSC_WATCH_FAST && clk.route == TSC_ROUTE_PIT && clk.fast_left > 0) {
        clk.fast_left--;
        if (clk_again(-1, TSC_ROUTE_PIT))
            return;
    }
    clk.watch_tsc = rd_tsc();           /* (a new window: a first sighting, ticks lost, or the window's length) */
    clk.watch_tick = bios_tick();
}

/* The program's moment to measure (sys.h): once, and not while busy. */
CLK_COLD void sys_clock_start(void)
{
    if (clk.mode == CLK_START && !clk_busy())
        clk_start();
}

/* What the readings below leave to here: the watch's look (before sys_clock_start, and after uclock() took over, a
 * reading is uclock's). */
static CLK_COLD uint32_t clk_slow_us(void)
{
    if (clk.mode == CLK_TSC)
        clk_look();
    if (clk.mode != CLK_TSC)
        return uclock_us() + clk.uc_us;
    return clk.base_us + (uint32_t)tsc_to_us(rd_tsc() - clk.base_tsc, clk.mult_us);
}

static CLK_COLD uint64_t clk_slow_ns(void)
{
    if (clk.mode == CLK_TSC)
        clk_look();
    if (clk.mode != CLK_TSC) {
        (void)uclock_us();
        return tsc_pit_to_ns((uint64_t)uc_last) + clk.uc_ns;
    }
    return clk.base_ns + tsc_to_ns(rd_tsc() - clk.base_tsc, clk.mult_ns);
}

CLK_TEXT uint32_t sys_time_us(void)
{
    uint64_t d;
    if (__builtin_expect(clk.mode == CLK_TSC, 1) && __builtin_expect((d = rd_tsc() - clk.base_tsc) < clk.span, 1))
        return clk.base_us + (uint32_t)tsc_to_us(d, clk.mult_us);
    return clk_slow_us();
}

CLK_TEXT uint64_t sys_time_ns(void)
{
    uint64_t d;
    if (__builtin_expect(clk.mode == CLK_TSC, 1) && __builtin_expect((d = rd_tsc() - clk.base_tsc) < clk.span, 1))
        return clk.base_ns + tsc_to_ns(d, clk.mult_ns);
    return clk_slow_ns();
}

/* "tsc", with " (ticks)" after the tick route (" (ticks, machine 3)" when GLOS's machine 3 chose it), " (measured
 * again)" after the watch's, and DGL_CLOCK=tsc's; or uclock and why. */
CLK_COLD const char *sys_clock_name(uint32_t *khz)
{
    if (khz)
        *khz = clk.mode == CLK_TSC ? (uint32_t)((clk.hz + 500u) / 1000u) : UCLOCKS_PER_SEC / 1000u;
    strcpy(clk.text, clk_names[clk.mode == CLK_START ? NM_UC_NOTYET : clk.name]);
    if (clk.mode == CLK_TSC) {
        if (clk.route == TSC_ROUTE_TICKS && clk.machine)
            snprintf(clk.text + strlen(clk.text), sizeof clk.text - strlen(clk.text), clk_more[3],
                     (unsigned)clk.machine);
        else if (clk.route == TSC_ROUTE_TICKS)
            strcat(clk.text, clk_more[0]);
        if (clk.again)
            strcat(clk.text, clk_more[1]);
        if (!clk.watch)
            strcat(clk.text, clk_more[2]);
    }
    return clk.text;
}
