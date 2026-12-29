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

/* ---- Extended memory for a card's DMA: one XMS block (sys.h's sys_xms_alloc) ------------------------------------
 *
 * The XMS driver's entry (INT 2Fh AX=4310h) called by DPMI 0301h with the host's stack; the block locked for its
 * physical address and mapped by DPMI 0800h (sys_map_phys: a near pointer). Given back at exit (atexit) and on the
 * signals a fault or Ctrl-Break raises, by handlers put before those there (DOS-GL's crash.c, then DJGPP's own, which
 * ends the program by _exit: no atexit), each after the owner's stop. Cold, run once (MGA_COLD_ONCE, MGA_COLD_BSS,
 * MGA_COLD_STR: gl/docs/layout.md): nothing of it in this file's .text, .data or .bss. */
uint32_t sys_xms_err MGA_COLD_BSS;
#define XMS_SIGS 5
static struct {
    unsigned short seg, off;            /* the driver's entry */
    int found;                          /* 1 a driver, -1 none, 0 not asked */
    unsigned short handle;
    volatile void *p;                   /* the block mapped (NULL: none held) */
    uint32_t bytes;
    void (*stop)(void);
    int at_exit, hooked;
    void (*prev[XMS_SIGS])(int);
} xms MGA_COLD_BSS;
static const int xms_sigs[XMS_SIGS] MGA_COLD_DATA = { SIGSEGV, SIGILL, SIGFPE, SIGINT, SIGABRT };

/* The driver's function r->h.ah: 0, or -1 (AX not 1: BL the driver's error; FFh when DPMI refused the call). DPMI
 * 0301h itself, not libc's __dpmi_simulate_real_mode_procedure_retf: its member, linked into every program, would move
 * the C library's code. */
static MGA_COLD_ONCE int xms_call(__dpmi_regs *r)
{
    unsigned a = 0x0301u, b = 0, c = 0;
    void *di = r;
    r->x.cs = xms.seg, r->x.ip = xms.off;
    r->x.ss = r->x.sp = 0, r->x.flags = 0;
    __asm__ __volatile__("pushl %%es\n\tpushl %%ds\n\tpopl %%es\n\tint $0x31\n\tpopl %%es\n\tsbbl %0, %0"
                         : "+a"(a), "+b"(b), "+c"(c), "+D"(di) :: "memory", "cc");
    if (a) {
        r->x.ax = 0, r->x.bx = 0xFF;            /* (DPMI refused the call) */
        return -1;
    }
    return r->x.ax == 1 ? 0 : -1;
}

static MGA_COLD_ONCE int xms_find(void)
{
    __dpmi_regs r;
    if (!xms.found) {
        xms.found = -1;
        memset(&r, 0, sizeof r);
        r.x.ax = 0x4300;
        if (__dpmi_int(0x2F, &r) == 0 && r.h.al == 0x80) {
            memset(&r, 0, sizeof r);
            r.x.ax = 0x4310;
            if (__dpmi_int(0x2F, &r) == 0)
                xms.seg = r.x.es, xms.off = r.x.bx, xms.found = 1;
        }
    }
    return xms.found;
}

/* (handle's lock and block given back: 0Dh, 0Ah) */
static MGA_COLD_ONCE void xms_drop(unsigned short handle, int locked)
{
    __dpmi_regs r;
    if (locked) {
        memset(&r, 0, sizeof r);
        r.h.ah = 0x0D, r.x.dx = handle;
        (void)xms_call(&r);
    }
    memset(&r, 0, sizeof r);
    r.h.ah = 0x0A, r.x.dx = handle;
    (void)xms_call(&r);
}

MGA_COLD_ONCE void sys_xms_free(void)
{
    if (!xms.p)
        return;
    sys_unmap_phys(xms.p, xms.bytes);
    xms_drop(xms.handle, 1);
    xms.p = NULL;
    xms.stop = NULL;
}

MGA_COLD_ONCE void sys_xms_exit(void)
{
    void (*stop)(void) = xms.stop;
    if (!xms.p)
        return;
    xms.stop = NULL;                    /* (once: a fault in stop itself comes here again) */
    if (stop)
        stop();
    sys_xms_free();
}

/* A fault's or Ctrl-Break's signal: the block given back, then the handler before this one (the port's own chain()) */
static MGA_COLD_ONCE void xms_signal(int sig)
{
    void (*prev)(int) = SIG_DFL;
    int i;
    for (i = 0; i < XMS_SIGS; i++)
        if (xms_sigs[i] == sig)
            prev = xms.prev[i];
    sys_xms_exit();
    signal(sig, prev);
    if (prev != SIG_DFL && prev != SIG_IGN && prev != SIG_ERR)
        prev(sig);
    else
        raise(sig);
}

MGA_COLD_ONCE void *sys_xms_alloc(uint32_t bytes, uint32_t *phys, void (*stop)(void))
{
    __dpmi_regs r;
    const uint32_t kb = (bytes + 1023u) >> 10;
    unsigned short handle;
    uint32_t ph;
    volatile void *p;
    int i;
    if (xms.p) {
        sys_xms_err = SYS_XMS_ERR(SYS_XMS_HELD, 0);
        return NULL;
    }
    if (xms_find() < 0 || !kb || kb > 0xFFFFu) {
        sys_xms_err = SYS_XMS_ERR(SYS_XMS_NONE, 0);
        return NULL;
    }
    memset(&r, 0, sizeof r);
    r.h.ah = 0x09, r.x.dx = (unsigned short)kb;
    if (xms_call(&r) != 0) {
        sys_xms_err = SYS_XMS_ERR(SYS_XMS_ALLOC, r.h.bl);
        return NULL;
    }
    handle = r.x.dx;
    memset(&r, 0, sizeof r);
    r.h.ah = 0x0C, r.x.dx = handle;
    if (xms_call(&r) != 0) {
        sys_xms_err = SYS_XMS_ERR(SYS_XMS_LOCK, r.h.bl);
        xms_drop(handle, 0);
        return NULL;
    }
    ph = (uint32_t)r.x.dx << 16 | r.x.bx;
    __dpmi_error = 0;
    if ((p = sys_map_phys(ph, kb << 10)) == NULL) {
        sys_xms_err = SYS_XMS_ERR(SYS_XMS_MAP, __dpmi_error);
        xms_drop(handle, 1);
        return NULL;
    }
    xms.handle = handle, xms.p = p, xms.bytes = kb << 10, xms.stop = stop;
    sys_xms_err = 0;
    *phys = ph;
    if (!xms.at_exit++)
        atexit(sys_xms_exit);
    if (!xms.hooked) {                  /* (a signal the program ignores stays ignored) */
        xms.hooked = 1;
        for (i = 0; i < XMS_SIGS; i++)
            if ((xms.prev[i] = signal(xms_sigs[i], xms_signal)) == SIG_IGN)
                signal(xms_sigs[i], SIG_IGN);
    }
    return (void *)p;
}

/* DGL_DMA_MEM: auto, dos or xms (its first letter) */
MGA_COLD_ONCE int sys_dma_mem_env(void)
{
    const char *e = getenv(MGA_COLD_STR("DGL_DMA_MEM"));
    if (!e)
        return -1;
    return (*e | 0x20) == 'a' ? 0 : (*e | 0x20) == 'd' ? 1 : (*e | 0x20) == 'x' ? 2 : -1;
}

/* GLOS's API minor (sys.h; warp.c's write-through rings, GLOS 2.45): CORE VERSION, GLOS_FN(CORE, 0), through the entry
 * DPMI 0A00h "GLOS" gives (as sys_cache_type's, looked up again here so that function, in .text among the hot code,
 * stays byte for byte), with its structure's first three words (size, major, minor: GLOS writes back no more than the
 * size). -1 without GLOS, or for a major other than 2. Cold, run once (gl/docs/layout.md). */
MGA_COLD_ONCE int sys_glos_minor(void)
{
    struct { unsigned long off; unsigned short sel; } __attribute__((packed)) entry;
    struct { unsigned size, major, minor; } v;
    unsigned a = 0x00020000u, b = (unsigned)&v, c = 0, d = 0;      /* GLOS_CORE_VERSION */
    unsigned char failed;
    __dpmi_paddr p;
    if (__dpmi_get_vendor_specific_api_entry_point((char *)MGA_COLD_STR("GLOS"), &p) != 0)
        return -1;
    entry.off = p.offset32;
    entry.sel = p.selector;
    v.size = sizeof v, v.major = v.minor = 0;
    __asm__ __volatile__("lcall *%[e]\n\tsetc %[f]"
                         : "+a"(a), "+b"(b), "+c"(c), "+d"(d), [f] "=m"(failed)
                         : [e] "m"(entry)
                         : "esi", "edi", "cc", "memory");
    return failed || v.major != 2u ? -1 : (int)v.minor;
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
 * The clock itself, its watch (every 2 s of counts, a look at the BIOS tick: 0x46C, memory, no trap) and what the
 * watch does are mga/tscclock.h's tsc_clock, on the reads below; here only the readings' inline part (the counter
 * under `span` past its base), the start, and the name. */
#define CLK_TEXT __attribute__((noinline, section(".text.clock")))
#define CLK_COLD __attribute__((cold, noinline))
#define CLK_RO __attribute__((section(".text.clockro")))     /* (DJGPP's strings go in .text: these after it) */

static const char clk_names[][40] CLK_RO = {
    "tsc", "uclock (DGL_CLOCK=uclock)", "uclock (no TSC)", "uclock (RDTSC faults)",
    "uclock (the TSC's rate not measured)", "uclock (the TSC went back)", "uclock (the TSC ran slow)",
    "uclock (the TSC not asked for)"
};
static const char clk_more[][32] CLK_RO = { " (ticks)", " (measured again)", " (DGL_CLOCK=tsc: not watched)",
                                            " (ticks, machine %u)", " (kept: a measure refused)",
                                            " (kept: uclock stopped)" };
static const char clk_env[][10] CLK_RO = { "DGL_CLOCK", "tsc", "uclock", "ticks", "GLOS" };

static struct {
    tsc_clock c;                /* (mga/tscclock.h) */
    jmp_buf *jb;                /* tsc_reads_ok's */
    char text[96];              /* sys_clock_name's */
} clk __attribute__((section(".bss.clock")));   /* (after all .data, before .bss: .bss keeps its layout) */
int (*sys_clock_busy)(void) __attribute__((section(".bss.clock")));
void (*sys_clock_changed)(void) __attribute__((section(".bss.clock")));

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

/* The clock's reads (tsc_reads). */
static CLK_COLD uint64_t rd_tsc_cold(void) { return rd_tsc(); }
static CLK_COLD uint64_t rd_pit(void) { return (uint64_t)uclock(); }
static CLK_COLD uint32_t bios_tick(void) { return _farpeekl(_dos_ds, 0x46C); }
static CLK_COLD uint64_t rd_uc(void) { (void)uclock_us(); return (uint64_t)uc_last; }
/* The program's interrupts off: the real IF (plain DOS, CWSDPMI, ring 0), or the virtual IF a DPMI host keeps for a
 * program it runs at IOPL 0, where CLI only clears that and PUSHF shows the real one (GLOS: there 0x46C stands still
 * until it is set again, 2026-12-15). DPMI 0902h. */
static CLK_COLD int clk_ints_off(void)
{
    uint32_t fl;
    __asm__ __volatile__("pushfl\n\tpopl %0" : "=r"(fl));
    return !(fl & 0x200u) || __dpmi_get_virtual_interrupt_state() == 0;
}
static CLK_COLD int rd_busy(void) { return clk_busy() || clk_ints_off(); }
static CLK_COLD void clk_said(void)
{
    if (sys_clock_changed)
        sys_clock_changed();
}
static const tsc_reads clk_reads CLK_RO = { rd_tsc_cold, rd_pit, bios_tick, 0, 0, rd_uc, rd_busy, clk_said };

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

static CLK_COLD void clk_start(void)
{
    const char *e = getenv(clk_env[0]);
    tsc_clock *c = &clk.c;
    c->watch = !(e && !strcmp(e, clk_env[1]));
    c->force = e && !strcmp(e, clk_env[3]) ? TSC_ROUTE_TICKS : TSC_ROUTE_PIT;
    if (!(e && !strcmp(e, clk_env[2])) && (c->machine = glos_machine()) != 0)
        c->force = TSC_ROUTE_TICKS;     /* (a GLOS machine: its virtual PIT jitters, the quick route would only fail) */
    if (e && !strcmp(e, clk_env[2]))
        tsc_clk_to_uclock(c, &clk_reads, TSC_NM_UC_ENV);
    else if (!cpu_tsc())
        tsc_clk_to_uclock(c, &clk_reads, TSC_NM_UC_NONE);
    else if (!tsc_reads_ok())
        tsc_clk_to_uclock(c, &clk_reads, TSC_NM_UC_FAULTS);
    else if (tsc_clk_to_tsc(c, &clk_reads) != 0)
        tsc_clk_to_uclock(c, &clk_reads, TSC_NM_UC_REFUSED);
}

/* The program's moment to measure (sys.h): once, and not while busy or with its interrupts off. */
CLK_COLD void sys_clock_start(void)
{
    if (clk.c.mode == TSC_CLK_START && !rd_busy())
        clk_start();
}

/* What the readings below leave to the clock (tsc_clk_slow_us: the watch's look; before sys_clock_start, and after
 * uclock() took over, a reading is uclock's). */
static CLK_COLD uint32_t clk_slow_us(void)
{
    return tsc_clk_slow_us(&clk.c, &clk_reads);
}

static CLK_COLD uint64_t clk_slow_ns(void)
{
    return tsc_clk_slow_ns(&clk.c, &clk_reads);
}

CLK_TEXT uint32_t sys_time_us(void)
{
    uint64_t d;
    if (__builtin_expect(clk.c.mode == TSC_CLK_TSC, 1) &&
        __builtin_expect((d = rd_tsc() - clk.c.base_tsc) < clk.c.span, 1))
        return clk.c.base_us + (uint32_t)tsc_to_us(d, clk.c.mult_us);
    return clk_slow_us();
}

CLK_TEXT uint64_t sys_time_ns(void)
{
    uint64_t d;
    if (__builtin_expect(clk.c.mode == TSC_CLK_TSC, 1) &&
        __builtin_expect((d = rd_tsc() - clk.c.base_tsc) < clk.c.span, 1))
        return clk.c.base_ns + tsc_to_ns(d, clk.c.mult_ns);
    return clk_slow_ns();
}

static CLK_COLD void clk_add(const char *s)     /* (no format string: DJGPP's strings would go in .text) */
{
    size_t n = strlen(clk.text), m = strlen(s);
    if (m > sizeof clk.text - 1u - n)
        m = sizeof clk.text - 1u - n;
    memcpy(clk.text + n, s, m);
    clk.text[n + m] = 0;
}

/* "tsc", with " (ticks)" after the tick route (" (ticks, machine 3)" when GLOS's machine 3 chose it), " (measured
 * again)" after the watch's, DGL_CLOCK=tsc's, and the watch's keeps (" (kept: a measure refused)", " (kept: uclock
 * stopped)"); or uclock and why. */
CLK_COLD const char *sys_clock_name(uint32_t *khz)
{
    const tsc_clock *c = &clk.c;
    if (khz)
        *khz = c->mode == TSC_CLK_TSC ? (uint32_t)((c->hz + 500u) / 1000u) : UCLOCKS_PER_SEC / 1000u;
    strcpy(clk.text, clk_names[c->mode == TSC_CLK_START ? TSC_NM_UC_NOTYET : c->name]);
    if (c->mode == TSC_CLK_TSC) {
        if (c->route == TSC_ROUTE_TICKS && c->machine)
            snprintf(clk.text + strlen(clk.text), sizeof clk.text - strlen(clk.text), clk_more[3],
                     (unsigned)c->machine);
        else if (c->route == TSC_ROUTE_TICKS)
            clk_add(clk_more[0]);
        if (c->again)
            clk_add(clk_more[1]);
        if (!c->watch)
            clk_add(clk_more[2]);
        if (c->kept & TSC_KEPT_REFUSED)
            clk_add(clk_more[4]);
        if (c->kept & TSC_KEPT_STOPPED)
            clk_add(clk_more[5]);
    }
    return clk.text;
}
