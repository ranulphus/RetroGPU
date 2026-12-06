/* WCSET - the video card's frame buffer made write-combining by a variable MTRR, from plain DOS in real mode, for
 * programs that can't do it themselves: DJGPP programs under CWSDPMI run at ring 3 (DOS-GL does it itself under
 * CWSDPR0: hal/port/djgpp.c). The owner's choice of 2026-12-07. Run from AUTOEXEC.BAT before a memory manager
 * (EMM386, QEMM) or Windows puts the CPU in virtual-8086 mode, where WCSET refuses. It lasts until a reset.
 *
 *     WCSET          make it write-combining (a card already checked with it: GLOS's list, kernel/core/config.c)
 *     WCSET /FORCE   ... any card
 *     WCSET /OFF     the range WCSET made taken away again
 *     WCSET /LIST    the CPU's ranges, nothing changed
 *
 * The card: the display controller (PCI class 03) one of whose BARs holds the linear frame buffer the video BIOS
 * gives (VBE 2.0's PhysBasePtr), the range over its memory (VBE's TotalMemory), a power of two aligned to it
 * (hal/src/mtrr.c's rules, GLOS's: a range the BIOS set is never changed, any other type over the frame buffer
 * stops it). Exit status: 0 write-combining (made so, or already), 1 refused, 2 no card or VBE 2.0.
 *
 * A 386 is needed to say more than "no": the 32-bit parts run only after the CPU is known (8086-safe checks). */
#include <dos.h>
#include <i86.h>
#include <stdio.h>
#include <string.h>
#include "../../hal/src/mtrr.c"

/* The flags register set to v and read back, then put back: bits 12-15 tell an 8086 (always set) from a 286 in
 * real mode (always clear) from a 386. */
extern unsigned flags_try(unsigned v);
#pragma aux flags_try = "pushf" "push ax" "popf" "pushf" "pop ax" "popf" __parm [__ax] __value [__ax];
extern unsigned msw(void);
#pragma aux msw = ".286p" "smsw ax" __value [__ax];
extern unsigned has_cpuid(void);
#pragma aux has_cpuid = \
    ".586" "pushfd" "pop eax" "mov ecx, eax" "xor eax, 200000h" "push eax" "popfd" "pushfd" "pop eax" \
    "push ecx" "popfd" "xor eax, ecx" "shr eax, 21" "and ax, 1" __value [__ax] __modify [__cx __dx];
/* CPUID: io[0] the leaf in; io[0..3] EAX, EBX, ECX, EDX out. */
extern void cpu_id(uint32_t *io);
#pragma aux cpu_id = \
    ".586" "mov eax, [si]" "xor ecx, ecx" "cpuid" "mov [si], eax" "mov [si+4], ebx" "mov [si+8], ecx" \
    "mov [si+12], edx" __parm [__si] __modify [__ax __bx __cx __dx];
/* RDMSR: msr in, v[0] EAX, v[1] EDX out. */
extern void rd_msr(unsigned msr, uint32_t *v);
#pragma aux rd_msr = \
    ".586p" "movzx ecx, ax" "rdmsr" "mov [bx], eax" "mov [bx+4], edx" __parm [__ax] [__bx] __modify [__cx __dx __ax];
/* A variable range written by the SDM's procedure (11.11.7.2) in real mode (no paging, so no TLB): interrupts
 * off, caching off and the caches written back, the MTRRs off around the write. v: base lo, hi, mask lo, hi. */
extern void var_write(unsigned reg, const uint32_t *v);
#pragma aux var_write = \
    ".586p" "pushf" "cli" "mov eax, cr0" "push eax" "or eax, 40000000h" "and eax, 0DFFFFFFFh" "mov cr0, eax" \
    "wbinvd" "mov ecx, 2FFh" "rdmsr" "push eax" "push edx" "and eax, 0FFFFF7FFh" "wrmsr" \
    "movzx ecx, si" "shl ecx, 1" "add ecx, 200h" "mov eax, [bx]" "mov edx, [bx+4]" "wrmsr" \
    "inc ecx" "mov eax, [bx+8]" "mov edx, [bx+12]" "wrmsr" "wbinvd" \
    "pop edx" "pop eax" "mov ecx, 2FFh" "wrmsr" "pop eax" "mov cr0, eax" "popf" \
    __parm [__si] [__bx] __modify [__ax __cx __dx];

static uint64_t msr64(unsigned msr)
{
    uint32_t v[2];
    rd_msr(msr, v);
    return (uint64_t)v[1] << 32 | v[0];
}

/* The cards checked with their frame buffer write-combining (GLOS main's list, kernel/core/config.c's wc_config). */
static int checked(unsigned ven, unsigned dev)
{
    if (ven == 0x102B)
        return dev == 0x0520 || dev == 0x0521 || dev == 0x0525 || dev == 0x1000 || dev == 0x1001 || dev == 0x2527;
    if (ven == 0x10DE)
        return dev == 0x0020 || (dev >= 0x0028 && dev <= 0x002F) || (dev >= 0x0110 && dev <= 0x0113) || dev == 0x0322
               || dev == 0x014F || dev == 0x0391;
    if (ven == 0x1002)
        return dev == 0x5046 || dev == 0x5159 || dev == 0x5157 || dev == 0x5B63 || dev == 0x5961;
    if (ven == 0x5333)
        return dev == 0x8904 || dev == 0x8A22;
    return 0;
}

/* PCI configuration space by the PCI BIOS (INT 1Ah B109h, a word: 16-bit registers only). */
static unsigned cfg_word(unsigned bus, unsigned devfn, unsigned reg)
{
    union REGS r;
    r.x.ax = 0xB109;
    r.h.bh = (unsigned char)bus, r.h.bl = (unsigned char)devfn;
    r.x.di = reg;
    int86(0x1A, &r, &r);
    return r.x.cflag ? 0xFFFFu : r.x.cx;
}

static uint32_t cfg_dword(unsigned bus, unsigned devfn, unsigned reg)
{
    return (uint32_t)cfg_word(bus, devfn, reg) | (uint32_t)cfg_word(bus, devfn, reg + 2) << 16;
}

/* The display controller one of whose memory BARs is lfb: its IDs, 0 if none. */
static int find_card(uint32_t lfb, unsigned *ven, unsigned *dev)
{
    union REGS r;
    unsigned bus, last, d, f, b;
    r.x.ax = 0xB101;
    int86(0x1A, &r, &r);
    if (r.x.cflag || r.h.ah)
        return 0;
    last = r.h.cl;
    for (bus = 0; bus <= last; bus++)
        for (d = 0; d < 32; d++)
            for (f = 0; f < 8; f++) {
                unsigned devfn = d << 3 | f, v = cfg_word(bus, devfn, 0);
                if (v == 0xFFFFu) {
                    if (!f)
                        break;
                    continue;
                }
                if ((cfg_word(bus, devfn, 0x0A) >> 8) == 0x03)
                    for (b = 0; b < 6; b++) {
                        uint32_t bar = cfg_dword(bus, devfn, 0x10 + 4 * b);
                        if (!(bar & 1) && (bar & ~0xFul) == lfb) {
                            *ven = v, *dev = cfg_word(bus, devfn, 2);
                            return 1;
                        }
                    }
                if (!f && !(cfg_word(bus, devfn, 0x0E) & 0x80))
                    break;                      /* (one function only) */
            }
    return 0;
}

/* The video BIOS's frame buffer: its physical address (the first mode with one) and the card's memory. */
static int vbe_fb(uint32_t *lfb, uint32_t *bytes)
{
    static unsigned char info[512], mode[256];
    static unsigned modes[128];
    union REGS r;
    struct SREGS s;
    unsigned __far *list;
    int i, n = 0;
    segread(&s);
    memset(info, 0, sizeof info);
    memcpy(info, "VBE2", 4);
    r.x.ax = 0x4F00, r.x.di = (unsigned)info;
    s.es = s.ds;
    int86x(0x10, &r, &r, &s);
    if (r.x.ax != 0x004F || memcmp(info, "VESA", 4) || info[5] < 2)
        return 0;
    *bytes = (uint32_t)*(unsigned *)(info + 18) << 16;
    list = MK_FP(*(unsigned *)(info + 16), *(unsigned *)(info + 14));
    while (n < 128 && list[n] != 0xFFFFu) {     /* (copied first: the list may be in info itself) */
        modes[n] = list[n];
        n++;
    }
    for (i = 0; i < n; i++) {
        memset(mode, 0, sizeof mode);
        r.x.ax = 0x4F01, r.x.cx = modes[i], r.x.di = (unsigned)mode;
        segread(&s);
        s.es = s.ds;
        int86x(0x10, &r, &r, &s);
        if (r.x.ax == 0x004F && (*(unsigned *)mode & 0x80) && *(uint32_t *)(mode + 40)) {
            *lfb = *(uint32_t *)(mode + 40);
            return 1;
        }
    }
    return 0;
}

static void list_ranges(const mtrr_state *st)
{
    unsigned i;
    printf("MTRRs: cap %08lx, default type %lu, %s\n", (unsigned long)st->cap, (unsigned long)(st->def_type & 0xFF),
           (st->def_type & MTRR_DEF_E) ? "on" : "off");
    for (i = 0; i < st->count; i++)
        if (st->mask[i] & MTRR_MASK_VALID)
            printf("  %u: base %02lx%08lx mask %02lx%08lx type %lu\n", i, (unsigned long)(st->base[i] >> 32),
                   (unsigned long)st->base[i] & 0xFFFFF000ul, (unsigned long)(st->mask[i] >> 32),
                   (unsigned long)st->mask[i] & 0xFFFFF000ul, (unsigned long)(st->base[i] & 0xFF));
        else
            printf("  %u: spare\n", i);
}

int main(int argc, char **argv)
{
    int force = 0, off = 0, list = 0, i, r;
    uint32_t id[4], lfb = 0, bytes = 0, v[4];
    unsigned ven = 0, dev = 0, n;
    mtrr_state st;
    mtrr_plan p;
    for (i = 1; i < argc; i++) {
        if (!stricmp(argv[i], "/FORCE"))
            force = 1;
        else if (!stricmp(argv[i], "/OFF"))
            off = 1;
        else if (!stricmp(argv[i], "/LIST"))
            list = 1;
        else {
            printf("WCSET [/FORCE | /OFF | /LIST]: the video card's frame buffer write-combining by an MTRR\n");
            return 2;
        }
    }
    if ((flags_try(0x0002) & 0xF000u) == 0xF000u || !(flags_try(0xF002) & 0xF000u)) {
        printf("WCSET: no MTRRs before a Pentium Pro\n");
        return 1;
    }
    if (msw() & 1) {
        printf("WCSET: the CPU is in virtual-8086 mode (EMM386, QEMM, Windows): run WCSET before it, in AUTOEXEC.BAT\n");
        return 1;
    }
    id[0] = 1;
    if (!has_cpuid() || (cpu_id(id), !(id[3] & (1ul << 12)))) {
        printf("WCSET: this CPU has no MTRRs\n");
        return 1;
    }
    memset(&st, 0, sizeof st);
    id[0] = 0x80000000ul;
    cpu_id(id);
    if (id[0] >= 0x80000008ul) {
        id[0] = 0x80000008ul;
        cpu_id(id);
        st.phys_bits = (unsigned)(id[0] & 0xFF);
    }
    st.cap = msr64(MTRR_MSR_CAP);
    st.def_type = msr64(MTRR_MSR_DEFTYPE);
    st.count = (unsigned)(st.cap & 0xFF) < MTRR_MAX_VAR ? (unsigned)(st.cap & 0xFF) : MTRR_MAX_VAR;
    for (n = 0; n < st.count; n++) {
        st.base[n] = msr64(MTRR_MSR_PHYSBASE0 + 2 * n);
        st.mask[n] = msr64(MTRR_MSR_PHYSBASE0 + 2 * n + 1);
    }
    if (list) {
        list_ranges(&st);
        return 0;
    }
    if (!vbe_fb(&lfb, &bytes)) {
        printf("WCSET: no VBE 2.0 linear frame buffer\n");
        return 2;
    }
    if (!find_card(lfb, &ven, &dev)) {
        printf("WCSET: no PCI display card has the frame buffer at %08lx\n", (unsigned long)lfb);
        return 2;
    }
    r = mtrr_plan_wc(&st, lfb, bytes, &p);
    if (off) {
        if (r != MTRR_PLAN_ALREADY || (p.base & ~0xFFFul) != lfb
            || (p.mask & ~(uint64_t)0xFFF & 0xFFFFFFFFul) != (~(uint64_t)(mtrr_fb_span(lfb, bytes) - 1) & 0xFFFFF000ul)) {
            printf("WCSET: no range of WCSET's over %08lx to take away\n", (unsigned long)lfb);
            return 1;
        }
        v[0] = v[1] = v[2] = v[3] = 0;
        var_write(p.reg, v);
        printf("WCSET: %08lx no longer write-combining (range %u spare again)\n", (unsigned long)lfb, p.reg);
        return 0;
    }
    if (r == MTRR_PLAN_SET && !checked(ven, dev) && !force) {
        printf("WCSET: card %04x:%04x not yet checked with write-combining (WCSET /FORCE tries it)\n", ven, dev);
        return 1;
    }
    if (r == MTRR_PLAN_SET) {
        v[0] = (uint32_t)p.base, v[1] = (uint32_t)(p.base >> 32), v[2] = (uint32_t)p.mask, v[3] = (uint32_t)(p.mask >> 32);
        var_write(p.reg, v);
        if (msr64(MTRR_MSR_PHYSBASE0 + 2 * p.reg) != p.base || msr64(MTRR_MSR_PHYSBASE0 + 2 * p.reg + 1) != p.mask) {
            printf("WCSET: the CPU didn't keep range %u\n", p.reg);
            return 1;
        }
    }
    if (r >= 0) {
        printf("WCSET: card %04x:%04x, %08lx %lu KB write-combining (%s, range %u)\n", ven, dev,
               (unsigned long)p.wc_base, (unsigned long)(p.wc_bytes >> 10), r ? "already" : "made so", p.reg);
        return 0;
    }
    printf("WCSET: card %04x:%04x at %08lx: %s\n", ven, dev, (unsigned long)lfb, mtrr_plan_text(r));
    if (r == MTRR_E_OVERLAP)
        list_ranges(&st);
    return 1;
}
