/* djgpp.c - HAL port for DJGPP programs under CWSDPMI (DOS-GL).
 *
 * Apertures are mapped with DPMI 0800h and reached through near pointers
 * (__djgpp_nearptr_enable), so a mapped linear address is offset by
 * __djgpp_base_address. Callers that toggle nearptr off must re-enable it
 * before calling into the HAL. */
#include "mga/sys.h"
#include "mga/mtrr.h"
#include <dpmi.h>
#include <go32.h>
#include <pc.h>
#include <setjmp.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/exceptn.h>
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

/* uclock() reads a tick (54.9 ms) behind when the PIT has wrapped but IRQ 0
 * hasn't yet counted it at 0x46C: in 86Box 3 or 4 times a minute of reading,
 * on plain DOS as under GLOS. A wait's (uint32_t)(now - start) then reads as
 * 71 minutes, a false timeout. So the clock stands still until uclock()
 * passes its last reading; sys_time_backs counts the steps back. */
uint32_t sys_time_backs;
uint32_t sys_time_held;

uint32_t sys_time_us(void)
{
    static uclock_t last;
    static int behind;
    uclock_t t = uclock();
    if (t < last) {
        if (!behind)
            sys_time_backs++;
        behind = 1;
        t = last;
    } else {
        behind = 0;
    }
    last = t;
    sys_time_held = (uint32_t)behind;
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
