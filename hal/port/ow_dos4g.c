/* ow_dos4g.c - HAL port for Open Watcom code running inside a DOS/4GW
 * process (the MGA-Glide runtime and its DOS test programs).
 *
 * DOS/4GW runs a flat, zero-based model: a linear address returned by
 * DPMI 0800h is directly usable as a near pointer. */
#include "mga/sys.h"
#include "mga/pitclock.h"
#include "mga/tscclock.h"
#include "mga/vds.h"
#include <conio.h>
#include <i86.h>
#include <string.h>

uint8_t  sys_inb(uint16_t p) { return (uint8_t)inp(p); }
uint16_t sys_inw(uint16_t p) { return (uint16_t)inpw(p); }
uint32_t sys_inl(uint16_t p) { return (uint32_t)inpd(p); }
void sys_outb(uint16_t p, uint8_t v) { outp(p, v); }
void sys_outw(uint16_t p, uint16_t v) { outpw(p, v); }
void sys_outl(uint16_t p, uint32_t v) { outpd(p, v); }

volatile void *sys_map_phys(uint32_t phys, uint32_t size)
{
    union REGS r;
    memset(&r, 0, sizeof r);
    r.w.ax = 0x0800;
    r.w.bx = (uint16_t)(phys >> 16);
    r.w.cx = (uint16_t)(phys & 0xFFFF);
    r.w.si = (uint16_t)(size >> 16);
    r.w.di = (uint16_t)(size & 0xFFFF);
    int386(0x31, &r, &r);
    if (r.x.cflag)
        return NULL;
    return (volatile void *)(((uint32_t)r.w.bx << 16) | r.w.cx);
}

void sys_unmap_phys(volatile void *p, uint32_t size)
{
    union REGS r;
    MGA_UNUSED(size);
    memset(&r, 0, sizeof r);
    r.w.ax = 0x0801;
    r.w.bx = (uint16_t)((uint32_t)p >> 16);
    r.w.cx = (uint16_t)((uint32_t)p & 0xFFFF);
    int386(0x31, &r, &r);
}

int sys_rm_int(uint8_t intno, sys_rmregs *rm)
{
    union REGS r;
    struct SREGS s;
    memset(&r, 0, sizeof r);
    segread(&s);
    r.w.ax = 0x0300;
    r.h.bl = intno;
    r.h.bh = 0;
    r.w.cx = 0;
    s.es = s.ds;
    r.x.edi = (uint32_t)rm;
    int386x(0x31, &r, &r, &s);
    return r.x.cflag ? -1 : 0;
}

/* Conventional memory: DPMI 0100h returns a real-mode segment and a
 * selector; in the flat model the linear address is segment * 16. */
#define DOS_BLOCKS 8
static struct { void *p; uint16_t sel; } dos_blocks[DOS_BLOCKS];

void *sys_dos_alloc(uint32_t bytes, uint16_t *rm_segment)
{
    union REGS r;
    int i;
    for (i = 0; i < DOS_BLOCKS && dos_blocks[i].p; i++)
        ;
    if (i == DOS_BLOCKS)
        return NULL;
    memset(&r, 0, sizeof r);
    r.w.ax = 0x0100;
    r.w.bx = (uint16_t)((bytes + 15) >> 4);
    int386(0x31, &r, &r);
    if (r.x.cflag)
        return NULL;
    *rm_segment = r.w.ax;
    dos_blocks[i].p = (void *)((uint32_t)r.w.ax << 4);
    dos_blocks[i].sel = r.w.dx;
    return dos_blocks[i].p;
}

void sys_dos_free(void *p)
{
    union REGS r;
    int i;
    for (i = 0; i < DOS_BLOCKS; i++) {
        if (dos_blocks[i].p == p) {
            memset(&r, 0, sizeof r);
            r.w.ax = 0x0101;
            r.w.dx = dos_blocks[i].sel;
            int386(0x31, &r, &r);
            dos_blocks[i].p = NULL;
            return;
        }
    }
}

/* ---- Extended memory for a card's DMA: one XMS block (sys.h's sys_xms_alloc) ------------------------------------
 * The XMS driver's entry (INT 2Fh AX=4310h) called by DPMI 0301h with the host's stack; the block locked for its
 * physical address and mapped by DPMI 0800h (flat: the linear address is the pointer). Given back by Glide at the
 * window's close (warp_release), and here at exit and on a fault (exit_dispatch, fault_dispatch: sys_xms_exit), after
 * the owner's stop. Under DOS/4GW with no memory manager the block's address is its physical one (paging off). */
uint32_t sys_xms_err;
static struct {
    uint16_t seg, off;                  /* the driver's entry */
    int found;                          /* 1 a driver, -1 none, 0 not asked */
    uint16_t handle;
    volatile void *p;                   /* the block mapped (NULL: none held) */
    uint32_t bytes;
    void (*stop)(void);
} xms;

/* DPMI 0301h: the far procedure at rm->cs:rm->ip, with a far return, on the host's stack; 0, or -1 */
static int rm_far(sys_rmregs *rm)
{
    union REGS r;
    struct SREGS s;
    memset(&r, 0, sizeof r);
    segread(&s);
    r.w.ax = 0x0301;
    r.h.bh = 0;
    r.w.cx = 0;
    s.es = s.ds;
    r.x.edi = (uint32_t)rm;
    int386x(0x31, &r, &r, &s);
    return r.x.cflag ? -1 : 0;
}

/* DOS/4GW as its own host (plain DOS, no DPMI host under it) refuses 0301h and 0302h (Loop A, 2026-12-25: carry, AX as
 * it was): the driver is called then from a thunk in DOS memory (CALL FAR to the entry, IRET) that DPMI 0300h runs as a
 * real-mode interrupt's handler, through a vector nobody uses (0000:0000 in the IVT, from FFh down to F0h) pointed at
 * it for the call alone. 0, or -1 (no such vector, no DOS memory, or 0300h refused). */
static struct { uint8_t *code; uint16_t seg; uint8_t vec; } thunk;
static int thunk_call(sys_rmregs *rm)
{
    volatile uint32_t *iv;
    int r, v;
    if (!thunk.code) {
        for (v = 0xFF; v >= 0xF0 && *(volatile uint32_t *)sys_real_ptr(0, (uint16_t)(v * 4)); v--)
            ;
        if (v < 0xF0 || (thunk.code = (uint8_t *)sys_dos_alloc(16, &thunk.seg)) == NULL)
            return -1;
        thunk.vec = (uint8_t)v;
        thunk.code[0] = 0x2E, thunk.code[1] = 0xFF, thunk.code[2] = 0x1E;     /* call far [cs:0006] */
        thunk.code[3] = 0x06, thunk.code[4] = 0x00;
        thunk.code[5] = 0xCF;                                                   /* iret */
        thunk.code[6] = (uint8_t)xms.off, thunk.code[7] = (uint8_t)(xms.off >> 8);
        thunk.code[8] = (uint8_t)xms.seg, thunk.code[9] = (uint8_t)(xms.seg >> 8);
    }
    iv = (volatile uint32_t *)sys_real_ptr(0, (uint16_t)(thunk.vec * 4u));
    if (*iv)
        return -1;                      /* (taken since: not ours to borrow) */
    *iv = (uint32_t)thunk.seg << 16;
    r = sys_rm_int(thunk.vec, rm);
    *iv = 0;
    return r;
}

/* The driver's function rm->eax's AH: 0, or -1 (AX not 1: BL the driver's error; FFh when neither way could call it) */
static int xms_call(sys_rmregs *rm)
{
    static int way;                     /* 1 DPMI 0301h, 2 the thunk (0301h refused once), 0 not known */
    int r = -1;
    rm->cs = xms.seg, rm->ip = xms.off;
    rm->ss = rm->sp = 0, rm->flags = 0;
    if (way != 2 && (r = rm_far(rm)) == 0)
        way = 1;
    else if (way != 1 && (r = thunk_call(rm)) == 0)
        way = 2;
    if (r != 0) {
        rm->eax = 0, rm->ebx = 0xFFu;
        return -1;
    }
    return (rm->eax & 0xFFFFu) == 1u ? 0 : -1;
}

static int xms_find(void)
{
    sys_rmregs rm;
    if (!xms.found) {
        xms.found = -1;
        memset(&rm, 0, sizeof rm);
        rm.eax = 0x4300;
        if (sys_rm_int(0x2F, &rm) == 0 && (rm.eax & 0xFFu) == 0x80u) {
            memset(&rm, 0, sizeof rm);
            rm.eax = 0x4310;
            if (sys_rm_int(0x2F, &rm) == 0)
                xms.seg = rm.es, xms.off = (uint16_t)rm.ebx, xms.found = 1;
        }
    }
    return xms.found;
}

static void xms_fn(sys_rmregs *rm, unsigned fn, uint16_t dx)
{
    memset(rm, 0, sizeof *rm);
    rm->eax = (uint32_t)fn << 8;
    rm->edx = dx;
}

/* (handle's lock and block given back: 0Dh, 0Ah) */
static void xms_drop(uint16_t handle, int locked)
{
    sys_rmregs rm;
    if (locked) {
        xms_fn(&rm, 0x0D, handle);
        (void)xms_call(&rm);
    }
    xms_fn(&rm, 0x0A, handle);
    (void)xms_call(&rm);
}

void sys_xms_free(void)
{
    if (!xms.p)
        return;
    sys_unmap_phys(xms.p, xms.bytes);
    xms_drop(xms.handle, 1);
    xms.p = NULL;
    xms.stop = NULL;
}

void sys_xms_exit(void)
{
    void (*stop)(void) = xms.stop;
    if (!xms.p)
        return;
    xms.stop = NULL;                    /* (once: a fault in stop itself comes here again) */
    if (stop)
        stop();
    sys_xms_free();
}

void *sys_xms_alloc(uint32_t bytes, uint32_t *phys, void (*stop)(void))
{
    union REGS r;
    sys_rmregs rm;
    const uint32_t kb = (bytes + 1023u) >> 10;
    uint16_t handle;
    uint32_t ph;
    if (xms.p) {
        sys_xms_err = SYS_XMS_ERR(SYS_XMS_HELD, 0);
        return NULL;
    }
    if (xms_find() < 0 || !kb || kb > 0xFFFFu) {
        sys_xms_err = SYS_XMS_ERR(SYS_XMS_NONE, 0);
        return NULL;
    }
    xms_fn(&rm, 0x09, (uint16_t)kb);
    if (xms_call(&rm) != 0) {
        sys_xms_err = SYS_XMS_ERR(SYS_XMS_ALLOC, rm.ebx & 0xFFu);
        return NULL;
    }
    handle = (uint16_t)rm.edx;
    xms_fn(&rm, 0x0C, handle);
    if (xms_call(&rm) != 0) {
        sys_xms_err = SYS_XMS_ERR(SYS_XMS_LOCK, rm.ebx & 0xFFu);
        xms_drop(handle, 0);
        return NULL;
    }
    ph = (rm.edx & 0xFFFFu) << 16 | (rm.ebx & 0xFFFFu);
    memset(&r, 0, sizeof r);
    r.w.ax = 0x0800;                    /* (sys_map_phys's call, here for its error code) */
    r.w.bx = (uint16_t)(ph >> 16);
    r.w.cx = (uint16_t)(ph & 0xFFFF);
    r.w.si = (uint16_t)((kb << 10) >> 16);
    r.w.di = (uint16_t)((kb << 10) & 0xFFFF);
    int386(0x31, &r, &r);
    if (r.x.cflag) {
        sys_xms_err = SYS_XMS_ERR(SYS_XMS_MAP, r.w.ax);
        xms_drop(handle, 1);
        return NULL;
    }
    xms.handle = handle;
    xms.p = (volatile void *)(((uint32_t)r.w.bx << 16) | r.w.cx);
    xms.bytes = kb << 10;
    xms.stop = stop;
    sys_xms_err = 0;
    *phys = ph;
    return (void *)xms.p;
}

int sys_dma_mem_env(void) { return -1; }        /* (Glide's dma_mem setting: warp_dma_mem) */

/* (The clock, sys_time_us and sys_delay_us: at the end, after the CPU's and GLOS's calls it uses.) */

/* DPMI 0501h block allocator: simple bump arena with a free list is
 * provided by glide/src/rt for the runtime; the HAL only needs a few tables. */
void *sys_alloc(uint32_t bytes)
{
    union REGS r;
    uint32_t *blk;
    uint32_t total = bytes + 8;
    memset(&r, 0, sizeof r);
    r.w.ax = 0x0501;
    r.w.bx = (uint16_t)(total >> 16);
    r.w.cx = (uint16_t)(total & 0xFFFF);
    int386(0x31, &r, &r);
    if (r.x.cflag)
        return NULL;
    blk = (uint32_t *)(((uint32_t)r.w.bx << 16) | r.w.cx);
    blk[0] = ((uint32_t)r.w.si << 16) | r.w.di;   /* DPMI handle */
    return blk + 2;
}

void sys_free(void *p)
{
    union REGS r;
    uint32_t h;
    if (!p)
        return;
    h = ((uint32_t *)p)[-2];
    memset(&r, 0, sizeof r);
    r.w.ax = 0x0502;
    r.w.si = (uint16_t)(h >> 16);
    r.w.di = (uint16_t)(h & 0xFFFF);
    int386(0x31, &r, &r);
}

void *sys_real_ptr(uint16_t seg, uint16_t off) { return (void *)(((uint32_t)seg << 4) + off); }

/* ---- Fault and exit hooks ----------------------------------------------
 * DPMI 0202h/0203h (processor exceptions) and 0204h/0205h (protected-mode
 * interrupts). The stubs are entered with the host's selectors and stack:
 * they load our DS from a CS-relative copy, move to a private stack (the
 * C code assumes SS = DS in the flat model), call the C side, restore
 * everything and jump to the previous handler, so the host (or the game's
 * own handler) still sees the event exactly as before. */

#pragma pack(push, 1)
typedef struct { uint32_t off; uint16_t sel; } far48;
#pragma pack(pop)

#define HOOK_STACK 16384
static uint8_t  hook_stack[HOOK_STACK];
static uint16_t our_ds;
static uint32_t hk_save_esp;
static uint16_t hk_save_ss;
static int      hk_exc, hk_busy;
static uint32_t hk_err, hk_eip;
static sys_fault_fn fault_fn;
static sys_exit_fn  exit_fn;
static far48 old_de, old_ud, old_gp, old_pf, old_21;
static int faults_on, exit_on;

static void fault_dispatch(void)
{
    if (hk_busy || !fault_fn)
        return;
    hk_busy = 1;
    fault_fn(hk_exc, hk_err, hk_eip);
    sys_xms_exit();                     /* (an XMS block the WARP's rings held: given back after the stop, sys.h) */
    hk_busy = 0;
}

static void exit_dispatch(void)
{
    if (hk_busy)
        return;
    hk_busy = 1;
    if (exit_fn)
        exit_fn();
    sys_wc_release();                   /* (the MTRR range the runtime set, as it was before the game) */
    vds_exit();                         /* (the WARP's VDS locks, its DMA halted first: mga/vds.h) */
    sys_xms_exit();                     /* (an XMS block for its rings likewise: sys.h) */
    hk_busy = 0;
}

/* Common body: the stub pushed the exception number and called us. The
 * DPMI exception frame follows: return EIP/CS, error code, EIP, CS... */
static void __declspec(naked) fault_body(void)
{
    _asm {
        pushad
        push    ds
        push    es
        mov     bx, word ptr cs:our_ds
        mov     eax, [esp + 44]
        mov     ecx, [esp + 56]
        mov     edx, [esp + 60]
        mov     ds, bx
        mov     es, bx
        mov     hk_exc, eax
        mov     hk_err, ecx
        mov     hk_eip, edx
        mov     hk_save_ss, ss
        mov     hk_save_esp, esp
        mov     ss, bx
        mov     esp, offset hook_stack
        add     esp, HOOK_STACK - 16
        call    fault_dispatch
        mov     ss, hk_save_ss
        mov     esp, hk_save_esp
        pop     es
        pop     ds
        popad
        ret
    }
}

#define FAULT_STUB(name, num, old) \
    static void __declspec(naked) name(void) \
    { \
        _asm { push num } \
        _asm { call fault_body } \
        _asm { add esp, 4 } \
        _asm { jmp fword ptr cs:old } \
    }

FAULT_STUB(stub_de, 0x00, old_de)
FAULT_STUB(stub_ud, 0x06, old_ud)
FAULT_STUB(stub_gp, 0x0D, old_gp)
FAULT_STUB(stub_pf, 0x0E, old_pf)

static void __declspec(naked) stub_21(void)
{
    _asm {
        cmp     ah, 0x4C
        jne     chain
        pushad
        push    ds
        push    es
        mov     bx, word ptr cs:our_ds
        mov     ds, bx
        mov     es, bx
        mov     hk_save_ss, ss
        mov     hk_save_esp, esp
        mov     ss, bx
        mov     esp, offset hook_stack
        add     esp, HOOK_STACK - 16
        call    exit_dispatch
        mov     ss, hk_save_ss
        mov     esp, hk_save_esp
        pop     es
        pop     ds
        popad
    chain:
        jmp     fword ptr cs:old_21
    }
}

static uint16_t get_cs(void);
#pragma aux get_cs = "mov ax, cs" value [ax];
static uint16_t get_ds(void);
#pragma aux get_ds = "mov ax, ds" value [ax];

static int dpmi_get(uint16_t fn, int n, far48 *v)
{
    union REGS r;
    memset(&r, 0, sizeof r);
    r.w.ax = fn;
    r.h.bl = (uint8_t)n;
    int386(0x31, &r, &r);
    if (r.x.cflag)
        return -1;
    v->sel = r.w.cx;
    v->off = r.x.edx;
    return 0;
}

static int dpmi_set(uint16_t fn, int n, uint16_t sel, uint32_t off)
{
    union REGS r;
    memset(&r, 0, sizeof r);
    r.w.ax = fn;
    r.h.bl = (uint8_t)n;
    r.w.cx = sel;
    r.x.edx = off;
    int386(0x31, &r, &r);
    return r.x.cflag ? -1 : 0;
}

int sys_hook_faults(sys_fault_fn fn)
{
    uint16_t cs = get_cs();
    fault_fn = fn;
    if (faults_on)
        return 0;
    our_ds = get_ds();
    if (dpmi_get(0x0202, 0x00, &old_de) || dpmi_get(0x0202, 0x06, &old_ud) ||
        dpmi_get(0x0202, 0x0D, &old_gp) || dpmi_get(0x0202, 0x0E, &old_pf))
        return -1;
    dpmi_set(0x0203, 0x00, cs, (uint32_t)stub_de);
    dpmi_set(0x0203, 0x06, cs, (uint32_t)stub_ud);
    dpmi_set(0x0203, 0x0D, cs, (uint32_t)stub_gp);
    dpmi_set(0x0203, 0x0E, cs, (uint32_t)stub_pf);
    faults_on = 1;
    return 0;
}

void sys_unhook_faults(void)
{
    if (!faults_on)
        return;
    dpmi_set(0x0203, 0x00, old_de.sel, old_de.off);
    dpmi_set(0x0203, 0x06, old_ud.sel, old_ud.off);
    dpmi_set(0x0203, 0x0D, old_gp.sel, old_gp.off);
    dpmi_set(0x0203, 0x0E, old_pf.sel, old_pf.off);
    faults_on = 0;
}

void sys_terminate(int code)
{
    union REGS r;
    memset(&r, 0, sizeof r);
    r.w.ax = (uint16_t)(0x4C00 | (code & 0xFF));
    int386(0x21, &r, &r);
    for (;;)
        ;
}

int sys_hook_exit(sys_exit_fn fn)
{
    exit_fn = fn;
    if (exit_on)
        return 0;
    our_ds = get_ds();
    if (dpmi_get(0x0204, 0x21, &old_21))
        return -1;
    if (dpmi_set(0x0205, 0x21, get_cs(), (uint32_t)stub_21))
        return -1;
    exit_on = 1;
    return 0;
}

void sys_unhook_exit(void)
{
    if (!exit_on)
        return;
    dpmi_set(0x0205, 0x21, old_21.sel, old_21.off);
    exit_on = 0;
}

/* GLOS's DRAW CACHE (sys.h; API 2.0, for any program): through the entry DPMI
 * 0A00h "GLOS" gives (DOS/4GW is then GLOS's DPMI client). EAX the call (2.0's
 * GLOS_FN(DRAW, 10)), EBX its structure: its size, the address, the bytes, the
 * type (1: write-combining). */
static struct { uint32_t off; uint16_t sel; } glos_entry;
static int glos_found;                  /* 1 GLOS, -1 none */
int sys_cache_wc_err;
int glos_far(void *entry, uint32_t fn, uint32_t b, uint32_t c, uint32_t d);    /* 0, or GLOS's error code */
#pragma aux glos_far = \
    "call fword ptr [esi]" \
    "sbb edx, edx" \
    "and eax, edx" \
    parm [esi] [eax] [ebx] [ecx] [edx] value [eax] modify [ebx ecx edx esi edi];

uint32_t sys_linear(const volatile void *p) { return (uint32_t)p; }   /* (DOS/4GW: flat, linear) */

/* ---- the privileged primitives for write-combining by the MTRRs (hal/src/mtrr_fb.c's sys_wc_fb). DOS/4GW runs a
 * game at ring 0 without a memory manager, and then without paging (Loop A's bf6, 2026-12-07: CS's RPL 0, CR3 0,
 * DPMI 0800h's address the physical one), so an MTRR's type is the memory's type. Under EMM386 (VCPI) or a DPMI
 * host (GLOS, Windows) the game is at ring 3 and none of this runs. */
extern unsigned ow_has_cpuid(void);
#pragma aux ow_has_cpuid = \
    "pushfd" "pop eax" "mov ecx, eax" "xor eax, 200000h" "push eax" "popfd" "pushfd" "pop eax" "push ecx" "popfd" \
    "xor eax, ecx" "shr eax, 21" "and eax, 1" __value [__eax] __modify [__ecx];
extern void ow_cpuid(uint32_t *io);     /* io[0] the leaf in; EAX, EBX, ECX, EDX out */
#pragma aux ow_cpuid = \
    ".586" "push ebx" "mov eax, [esi]" "xor ecx, ecx" "cpuid" "mov [esi], eax" "mov [esi+4], ebx" "mov [esi+8], ecx" \
    "mov [esi+12], edx" "pop ebx" __parm [__esi] __modify [__eax __ecx __edx];
extern void ow_rdmsr(uint32_t msr, uint32_t *v);
#pragma aux ow_rdmsr = ".586p" "rdmsr" "mov [ebx], eax" "mov [ebx+4], edx" __parm [__ecx] [__ebx] __modify [__eax __edx];
/* By the SDM's procedure (11.11.7.2): interrupts off, caching off and the caches written back, the TLB flushed
 * (CR4.PGE off and CR3 again; nothing when paging is off), the MTRRs off around the write; CR0 then CR4 back.
 * v: base lo, hi, mask lo, hi. */
extern void ow_var_write(uint32_t reg, const uint32_t *v);
#pragma aux ow_var_write = \
    ".586p" "pushfd" "cli" "mov eax, cr4" "push eax" "mov eax, cr0" "push eax" "or eax, 40000000h" \
    "and eax, 0DFFFFFFFh" "mov cr0, eax" "wbinvd" "mov eax, [esp+4]" "and eax, 0FFFFFF7Fh" "mov cr4, eax" \
    "mov eax, cr3" "mov cr3, eax" "mov ecx, 2FFh" "rdmsr" "push eax" "push edx" "and eax, 0FFFFF7FFh" "wrmsr" \
    "lea ecx, [esi*2+200h]" "mov eax, [ebx]" "mov edx, [ebx+4]" "wrmsr" "inc ecx" "mov eax, [ebx+8]" \
    "mov edx, [ebx+12]" "wrmsr" "wbinvd" "mov eax, cr3" "mov cr3, eax" "pop edx" "pop eax" "mov ecx, 2FFh" \
    "wrmsr" "pop eax" "mov cr0, eax" "pop eax" "mov cr4, eax" "popfd" \
    __parm [__esi] [__ebx] __modify [__eax __ecx __edx];

int sys_cpu_ring0(void) { return (get_cs() & 3) == 0; }

int sys_cpu_mtrr(unsigned *phys_bits)
{
    uint32_t r[4];
    *phys_bits = 0;
    if (!ow_has_cpuid())
        return 0;
    r[0] = 1;
    ow_cpuid(r);
    if (!(r[3] & (1ul << 12)))
        return 0;
    r[0] = 0x80000000ul;
    ow_cpuid(r);
    if (r[0] >= 0x80000008ul) {
        r[0] = 0x80000008ul;
        ow_cpuid(r);
        *phys_bits = (unsigned)(r[0] & 0xFF);
    }
    return 1;
}

uint64_t sys_rdmsr(uint32_t msr)
{
    uint32_t v[2];
    ow_rdmsr(msr, v);
    return (uint64_t)v[1] << 32 | v[0];
}

void sys_mtrr_var_write(unsigned reg, uint64_t base, uint64_t mask)
{
    uint32_t v[4];
    v[0] = (uint32_t)base, v[1] = (uint32_t)(base >> 32), v[2] = (uint32_t)mask, v[3] = (uint32_t)(mask >> 32);
    ow_var_write(reg, v);
}

int sys_wc_env(void) { return -1; }     /* (Glide's runtime: its wc setting, sys_wc_mode) */
int sys_cache_query(uint32_t lin, uint32_t bytes) { (void)lin; (void)bytes; return -1; }    /* (DOS-GL's only) */
void sys_wc_at_exit(void (*fn)(void)) { (void)fn; }     /* (exit_dispatch calls sys_wc_release) */
int sys_cache_wc(uint32_t lin, uint32_t bytes) { return sys_cache_type(lin, bytes, 1); }
/* GLOS's entry (DPMI 0A00h "GLOS", or INT 2Fh 168Ah): 1 found, -1 none (plain DOS, another host). */
static int glos_find(void)
{
    static const char name[] = "GLOS";
    union REGS r;
    struct SREGS sr;
    if (!glos_found) {
        glos_found = -1;
        memset(&r, 0, sizeof r);
        segread(&sr);
        r.w.ax = 0x0A00;
        r.x.esi = (uint32_t)name;
        int386x(0x31, &r, &r, &sr);
        if (!r.x.cflag) {
            glos_entry.off = r.x.edi;
            glos_entry.sel = sr.es;
            glos_found = 1;
        } else {
            /* DOS/4GW answers 0A00h itself (its own name) and passes no other on: GLOS's entry then from DPMI's
             * other vendor call, INT 2Fh AX=168Ah in protected mode (AL 0: ES:EDI the same entry). */
            memset(&r, 0, sizeof r);
            segread(&sr);
            r.w.ax = 0x168A;
            r.x.esi = (uint32_t)name;
            int386x(0x2F, &r, &r, &sr);
            if (r.h.al == 0) {
                glos_entry.off = r.x.edi;
                glos_entry.sel = sr.es;
                glos_found = 1;
            }
        }
    }
    return glos_found;
}

int sys_cache_type(uint32_t lin, uint32_t bytes, unsigned type)
{
    if (glos_find() < 0) {
        sys_cache_wc_err = -1;
        return -1;
    }
    {
        static struct { uint32_t size, address, bytes, type; } q;
        q.size = sizeof q, q.address = lin, q.bytes = bytes, q.type = type;    /* GLOS_CACHE_ */
        sys_cache_wc_err = glos_far(&glos_entry, 0x0002020Aul, (uint32_t)&q, 0, 0);    /* GLOS_DRAW_CACHE */
    }
    return sys_cache_wc_err ? -1 : 0;
}

/* GLOS's API minor (sys.h; warp.c's write-through rings, GLOS 2.45): CORE VERSION with its structure's first three
 * words (size, major, minor: GLOS writes back no more than the size); -1 without GLOS, or for a major other than 2. */
int sys_glos_minor(void)
{
    static struct { uint32_t size, major, minor; } v;
    if (glos_find() < 0)
        return -1;
    v.size = sizeof v, v.major = v.minor = 0;
    if (glos_far(&glos_entry, 0x00020000ul, (uint32_t)&v, 0, 0) != 0 || v.major != 2u)  /* GLOS_CORE_VERSION */
        return -1;
    return (int)v.minor;
}

/* ---- The clock (sys_time_us, sys_delay_us): the CPU's time-stamp counter where it has one, else the PC's timer --------
 *
 * Until 2026-12-16 the BIOS tick alone (0x46C, 54.9 ms steps): a wait's limit under two ticks could end at once or a
 * tick late, and the ViRGE's flips returned before the retrace on bench C (hal/src/s3/cursor.c, b59293a). Now:
 *   the timer (mga/pitclock.h): the BIOS tick and channel 0's count read together, 0.84 us steps, read only (never
 *   reprogrammed: a game's own rate and mode stay), mode 3 by the read-back's OUT, never back (held over IRQ 0's
 *   lateness, sys_time_backs);
 *   the TSC (mga/tscclock.h, DOS-GL's clock): its rate measured once at sys_clock_start (Glide's grGlideInit) against
 *   the timer (110-170 ms) or, in a GLOS machine, by the BIOS tick alone (0.9 s), then read alone with a look at the
 *   BIOS tick every 2 s. Each timer reading is four port accesses (an ISA bus's microsecond each; in a GLOS machine
 *   each a trap): the TSC's is none. Where the CPU has one and RDTSC doesn't fault: at ring 0 (DOS/4GW without a memory
 *   manager) it can't; at ring 3 (under EMM386, GLOS, another DPMI host, any of which might set CR4.TSD) it is tried
 *   once with #GP and #UD caught (insn_traps), as DOS-GL's port tries it.
 * MGAGLIDE clock=pit|tsc|ticks|bios (Glide's config, sys_clock_how) as DOS-GL's DGL_CLOCK: bios is the clock as it was. */
int sys_clock_how;
int (*sys_clock_busy)(void);
void (*sys_clock_changed)(void);
uint32_t sys_time_backs;
uint32_t sys_time_held;

static struct {
    tsc_clock c;                /* (mga/tscclock.h) */
    pit_clock p;                /* (mga/pitclock.h) */
    char text[96];              /* sys_clock_name's */
} clk;

extern uint64_t ow_rdtsc(void);
#pragma aux ow_rdtsc = ".586" "rdtsc" __value [__edx __eax];
extern unsigned ow_flags(void);
#pragma aux ow_flags = "pushfd" "pop eax" __value [__eax];

/* Channel 0's count and 0x46C (mga/pitclock.h's ow_pit_sample and ow_pit_readback_ok). How to read the timer is
 * decided at the first reading: the BIOS tick alone with clock=bios; under GLOS the counter latch (its timers ignore
 * the read-back); else the read-back where it gives statuses the clock knows, else the counter latch. */
#define OW_IN40()   ((unsigned)inp(0x40))
#define OW_OUT43(v) outp(0x43, (v))
#define OW_TICK()   (*(volatile uint32_t *)0x46C)
PIT_READS(ow_pit, OW_IN40, OW_OUT43, OW_TICK)

static void pit_init(void)
{
    if (sys_clock_how == SYS_CLOCK_BIOS)
        clk.p.how = PIT_HOW_BIOS;
    else if (glos_find() > 0)
        clk.p.how = PIT_HOW_LATCH;
    else
        clk.p.how = ow_pit_readback_ok() ? PIT_HOW_READBACK : PIT_HOW_LATCH;
}

/* A reading of the timer, not yet held (the TSC's measure: tsc_reads' pit), and the same held (the clock's). */
static uint64_t pit_read_raw(void)
{
    pit_sample s;
    if (clk.p.how == PIT_HOW_UNSET)
        pit_init();
    ow_pit_sample(&clk.p, &s);
    return pit_raw(&clk.p, &s);
}

static uint64_t pit_read(void)
{
    uint64_t u = pit_step(&clk.p, pit_read_raw());
    sys_time_backs = clk.p.backs;
    sys_time_held = (uint32_t)clk.p.held;
    return u;
}

/* The program's interrupts off: the real IF (ring 0), or the virtual IF a DPMI host keeps for a program it runs at
 * IOPL 0 (GLOS), DPMI 0902h. 0x46C stands still then: no look at it, no measure. */
static int clk_ints_off(void)
{
    union REGS r;
    if (!(ow_flags() & 0x200u))
        return 1;
    memset(&r, 0, sizeof r);
    r.w.ax = 0x0902;
    int386(0x31, &r, &r);
    return !r.x.cflag && r.h.al == 0;
}

static uint64_t rd_tsc(void) { return ow_rdtsc(); }
static int rd_busy(void) { return (sys_clock_busy && sys_clock_busy()) || clk_ints_off(); }
static void rd_said(void)
{
    if (sys_clock_changed)
        sys_clock_changed();
}
static uint32_t rd_tick(void) { return OW_TICK(); }
static const tsc_reads clk_reads = { rd_tsc, pit_read_raw, rd_tick, 0, 0, pit_read, rd_busy, rd_said };

/* An instruction tried once with #GP and #UD caught (DPMI 0202h/0203h, the handlers as they were after): RDTSC, which a
 * host that sets CR4.TSD makes a #GP outside ring 0 (DOS-GL's port tries it with SIGSEGV and SIGILL caught), or UD2 (a
 * test of the catch: ow_clock_trap_check). 1 it faulted (and the program went on after its two bytes), 0 not, -1 the
 * hooks can't be had (not tried). The handler runs on the host's stack with the host's DS: it loads ours, notes the
 * fault, moves the fault's EIP (the DPMI frame: the host's return EIP and CS, the error code, then the fault's EIP) past
 * the instruction and returns to the host. */
static volatile int trap_hit;
static void __declspec(naked) trap_skip2(void)
{
    _asm {
        push    ds
        push    eax
        mov     ax, word ptr cs:our_ds
        mov     ds, ax
        mov     dword ptr trap_hit, 1
        pop     eax
        pop     ds
        add     dword ptr [esp + 12], 2
        retf
    }
}
extern void ow_rdtsc_try(uint32_t *v);
#pragma aux ow_rdtsc_try = ".586" "rdtsc" "mov [ebx], eax" __parm [__ebx] __modify [__eax __edx];
extern void ow_ud2_try(uint32_t *v);
#pragma aux ow_ud2_try = "db 0Fh, 0Bh" "mov [ebx], eax" __parm [__ebx] __modify [__eax];

static int insn_traps(int ud2)
{
    far48 gp, ud;
    volatile uint32_t v = 0;
    our_ds = get_ds();
    if (dpmi_get(0x0202, 0x0D, &gp) || dpmi_get(0x0202, 0x06, &ud))
        return -1;
    trap_hit = 0;
    if (dpmi_set(0x0203, 0x0D, get_cs(), (uint32_t)trap_skip2) == 0 &&
        dpmi_set(0x0203, 0x06, get_cs(), (uint32_t)trap_skip2) == 0) {
        if (ud2)
            ow_ud2_try((uint32_t *)&v);
        else
            ow_rdtsc_try((uint32_t *)&v);
    } else {
        trap_hit = -1;
    }
    dpmi_set(0x0203, 0x0D, gp.sel, gp.off);
    dpmi_set(0x0203, 0x06, ud.sel, ud.off);
    return trap_hit;
}

/* (OWCLOCK's test of the catch: UD2 caught and stepped over, 1.) */
int ow_clock_trap_check(void) { return insn_traps(1); }

/* CPUID says a TSC (leaf 1, EDX bit 4); a CPU without CPUID (most 486s) has none. */
static int cpu_tsc(void)
{
    uint32_t r[4];
    if (!ow_has_cpuid())
        return 0;
    r[0] = 1;
    ow_cpuid(r);
    return (int)((r[3] >> 4) & 1u);
}

/* GLOS's native machine this program runs in (SYS STAT, STAT SYSTEM: mga/tscclock.h's tsc_glos_machine), 0 for the
 * system VM, plain DOS or another host. */
static uint32_t glos_machine(void)
{
    static struct { uint32_t size, kind, buffer, room, length, count; } q;
    static unsigned char buf[1024];     /* (room for the structure as GLOS grows it: fields only ever join its end) */
    if (glos_find() < 0)
        return 0;
    memset(buf, 0, sizeof buf);
    q.size = sizeof q, q.kind = TSC_GLOS_STAT_SYSTEM, q.buffer = (uint32_t)buf, q.room = sizeof buf;
    q.length = q.count = 0;
    if (glos_far(&glos_entry, TSC_GLOS_SYS_STAT, (uint32_t)&q, 0, 0) != 0)
        return 0;
    return tsc_glos_machine(buf, q.length);
}

static void clk_start(void)
{
    tsc_clock *c = &clk.c;
    c->watch = sys_clock_how != SYS_CLOCK_TSC;
    c->force = sys_clock_how == SYS_CLOCK_TICKS ? TSC_ROUTE_TICKS : TSC_ROUTE_PIT;
    if (sys_clock_how == SYS_CLOCK_PIT || sys_clock_how == SYS_CLOCK_BIOS)
        tsc_clk_to_uclock(c, &clk_reads, TSC_NM_UC_ENV);
    else if (!cpu_tsc())
        tsc_clk_to_uclock(c, &clk_reads, TSC_NM_UC_NONE);
    else if (!sys_cpu_ring0() && insn_traps(0) != 0)
        tsc_clk_to_uclock(c, &clk_reads, TSC_NM_UC_FAULTS);     /* (at ring 0 RDTSC never faults) */
    else {
        if ((c->machine = glos_machine()) != 0)
            c->force = TSC_ROUTE_TICKS;     /* (a GLOS machine: its virtual PIT jitters, the quick route would only fail) */
        if (tsc_clk_to_tsc(c, &clk_reads) != 0)
            tsc_clk_to_uclock(c, &clk_reads, TSC_NM_UC_REFUSED);
    }
}

/* The program's moment to measure (sys.h): once, and not while busy or with its interrupts off. */
void sys_clock_start(void)
{
    if (sys_clock_how == SYS_CLOCK_BIOS)
        clk.p.how = PIT_HOW_BIOS;       /* (also after a reading chose another way) */
    if (clk.c.mode == TSC_CLK_START && !rd_busy()) {
        clk_start();
        if (clk.c.mode == TSC_CLK_TSC)
            sys_time_held = 0;          /* (the timer's last word, if it was held) */
    }
}

uint32_t sys_time_us(void)
{
    uint64_t d;
    if (clk.c.mode == TSC_CLK_TSC && (d = ow_rdtsc() - clk.c.base_tsc) < clk.c.span)
        return clk.c.base_us + (uint32_t)tsc_to_us(d, clk.c.mult_us);
    if (!clk.c.hz)
        return pit_to_us(pit_read());   /* (no TSC measured: the timer's clock) */
    return tsc_clk_slow_us(&clk.c, &clk_reads);
}

/* Under a millisecond, reads of port 80h (an ISA bus's microsecond each); longer, the clock. A clock standing still
 * `us` readings running has interrupts off (0x46C stopped, the timer's reading held: each reading four port accesses):
 * the wait ends there, as the 80h reads' would. The BIOS tick alone (clock=bios): as it was, 80h reads under 55 ms. */
void sys_delay_us(uint32_t us)
{
    uint32_t start, now, prev, still = 0;
    if (us < 1000u) {
        while (us--)
            (void)inp(0x80);
        return;
    }
    prev = start = sys_time_us();       /* (the first reading decides how the timer is read) */
    if (clk.p.how == PIT_HOW_BIOS && clk.c.mode != TSC_CLK_TSC) {
        if (us < 55000u) {
            while (us--)
                (void)inp(0x80);
            return;
        }
        while ((uint32_t)(sys_time_us() - start) < us)
            ;
        return;
    }
    while ((uint32_t)((now = sys_time_us()) - start) < us) {
        if (now != prev) {
            prev = now;
            still = 0;
        } else if (++still >= us) {
            break;
        }
    }
}

static void clk_add(const char *s)
{
    size_t n = strlen(clk.text), m = strlen(s);
    if (m > sizeof clk.text - 1u - n)
        m = sizeof clk.text - 1u - n;
    memcpy(clk.text + n, s, m);
    clk.text[n + m] = 0;
}

static void clk_add_u(uint32_t v)
{
    char d[12];
    int i = (int)sizeof d - 1;
    d[i] = 0;
    do
        d[--i] = (char)('0' + v % 10u);
    while ((v /= 10u) != 0 && i > 0);
    clk_add(d + i);
}

/* "tsc", with " (ticks)" after the tick route (" (ticks, machine 3)" in GLOS's machine 3), " (measured again)", " (not
 * watched)" with clock=tsc, the watch's keeps; or the timer's ("pit", why not the TSC, and how it is read: "read-back,
 * mode 3", "latch"), or "bios tick" with clock=bios. */
const char *sys_clock_name(uint32_t *khz)
{
    static const char *const names[] = {
        "tsc", "pit (clock=pit)", "pit (no TSC)", "pit (RDTSC faults)",
        "pit (the TSC's rate not measured)", "pit (the TSC went back)", "pit (the TSC ran slow)",
        "pit (the TSC not asked for)"
    };
    const tsc_clock *c = &clk.c;
    int tsc = c->mode == TSC_CLK_TSC;
    if (clk.p.how == PIT_HOW_UNSET)
        (void)pit_read();               /* (how it is read: decided) */
    if (khz)
        *khz = tsc ? (uint32_t)((c->hz + 500u) / 1000u) : TSC_PIT_HZ / 1000u;
    clk.text[0] = 0;
    if (!tsc && clk.p.how == PIT_HOW_BIOS) {
        clk_add("bios tick (clock=bios)");
        return clk.text;
    }
    clk_add(names[c->mode == TSC_CLK_START ? TSC_NM_UC_NOTYET : c->name]);
    if (tsc) {
        if (c->route == TSC_ROUTE_TICKS)
            clk_add(c->machine ? " (ticks, machine " : " (ticks)");
        if (c->route == TSC_ROUTE_TICKS && c->machine) {
            clk_add_u(c->machine);
            clk_add(")");
        }
        if (c->again)
            clk_add(" (measured again)");
        if (!c->watch)
            clk_add(" (not watched)");
        if (c->kept & TSC_KEPT_REFUSED)
            clk_add(" (kept: a measure refused)");
        if (c->kept & TSC_KEPT_STOPPED)
            clk_add(" (kept: the timer stood still)");
        return clk.text;
    }
    clk_add(clk.p.how == PIT_HOW_READBACK ? ", read-back" : ", latch");
    if (clk.p.how == PIT_HOW_READBACK && clk.p.mode) {
        clk_add(", mode ");
        clk_add_u((uint32_t)clk.p.mode);
    }
    return clk.text;
}

