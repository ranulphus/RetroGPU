/* A card's frame buffer made write-combining by a variable MTRR, by the program itself at ring 0: sys.h's
 * sys_wc_fb (the owner's choice of 2026-12-07). The plan is hal/src/mtrr.c's; the privileged instructions are the
 * port's (sys_cpu_ring0, sys_cpu_mtrr, sys_rdmsr, sys_mtrr_var_write: hal/port/djgpp.c for DOS-GL under CWSDPR0,
 * hal/port/ow_dos4g.c for Glide's runtime under DOS/4GW, which runs games at ring 0 without paging when no memory
 * manager is loaded). The ports without them (GLOS's kernel, the host, Linux) have their own stubs. */
#include "mga/sys.h"
#include "mga/mtrr.h"
#include <string.h>

int sys_wc_state = SYS_WC_NOPORT;
int sys_wc_mode = 1;
uint32_t sys_wc_base, sys_wc_bytes;
static int wc_mine = -1;                /* the variable range this program set, or -1 */
static uint64_t wc_old_base, wc_old_mask;       /* ... as it was before */
static uint32_t set_phys, set_bytes;    /* the last range set (0 bytes: none), for sys_wc_again */
static unsigned set_vendor, set_device;

void sys_wc_release(void)
{
    if (wc_mine < 0 || !sys_cpu_ring0())
        return;
    sys_mtrr_var_write((unsigned)wc_mine, wc_old_base, wc_old_mask);
    wc_mine = -1;
}

int sys_wc_fb(uint32_t phys, uint32_t bytes, unsigned vendor, unsigned device)
{
    const int checked = mtrr_card_checked(vendor, device);
    static int exit_hooked;
    int env = sys_wc_env(), mode = env < 0 ? sys_wc_mode : env ? 2 : 0, res;
    mtrr_state s;
    mtrr_plan p;
    unsigned i, bits;
    if (!sys_cpu_ring0())
        return sys_wc_state = SYS_WC_RING3;
    if (!sys_cpu_mtrr(&bits))
        return sys_wc_state = MTRR_E_NOWC;
    if (wc_mine >= 0 && phys == sys_wc_base && mtrr_fb_span(phys, bytes) == sys_wc_bytes)
        return sys_wc_state = MTRR_PLAN_SET;    /* (the program's range already: a context opened again) */
    sys_wc_release();                   /* (one at a time: the range before goes) */
    memset(&s, 0, sizeof s);
    s.phys_bits = bits;
    s.cap = sys_rdmsr(MTRR_MSR_CAP);
    s.def_type = sys_rdmsr(MTRR_MSR_DEFTYPE);
    s.count = (unsigned)(s.cap & 0xFFu) < MTRR_MAX_VAR ? (unsigned)(s.cap & 0xFFu) : MTRR_MAX_VAR;
    for (i = 0; i < s.count; i++) {
        s.base[i] = sys_rdmsr(MTRR_MSR_PHYSBASE0 + 2u * i);
        s.mask[i] = sys_rdmsr(MTRR_MSR_PHYSBASE0 + 2u * i + 1u);
    }
    res = mtrr_plan_wc(&s, phys, bytes, &p);
    if (res == MTRR_PLAN_SET) {
        if (mode == 0)
            res = SYS_WC_OFF;
        else if (!checked && mode < 2)
            res = SYS_WC_UNCHECKED;
    }
    if (res == MTRR_PLAN_SET) {
        wc_old_base = s.base[p.reg], wc_old_mask = s.mask[p.reg];
        sys_mtrr_var_write(p.reg, p.base, p.mask);
        if (sys_rdmsr(MTRR_MSR_PHYSBASE0 + 2u * p.reg) != p.base
            || sys_rdmsr(MTRR_MSR_PHYSBASE0 + 2u * p.reg + 1u) != p.mask) {
            sys_mtrr_var_write(p.reg, wc_old_base, wc_old_mask);
            return sys_wc_state = MTRR_E_OVERLAP;       /* (the CPU didn't keep it: as if refused) */
        }
        wc_mine = (int)p.reg;
        set_phys = phys, set_bytes = bytes, set_vendor = vendor, set_device = device;
        if (!exit_hooked) {
            sys_wc_at_exit(sys_wc_release);
            exit_hooked = 1;
        }
    }
    if (res >= 0)
        sys_wc_base = p.wc_base, sys_wc_bytes = p.wc_bytes;
    return sys_wc_state = res;
}

void sys_wc_again(void)
{
    if (wc_mine < 0 && set_bytes)
        sys_wc_fb(set_phys, set_bytes, set_vendor, set_device);
}

const char *sys_wc_text(int r)
{
    switch (r) {
    case SYS_WC_RING3:     return "not at ring 0 (under CWSDPMI, EMM386, GLOS or Windows only the host can)";
    case SYS_WC_OFF:       return "turned off (DGL_WC=0, Glide's wc=0)";
    case SYS_WC_UNCHECKED: return "a card not yet checked with it (DGL_WC=1, Glide's wc=2, tries it)";
    case SYS_WC_NOPORT:    return "not from this port";
    }
    return mtrr_plan_text(r);
}
