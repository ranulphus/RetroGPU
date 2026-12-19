/* test_r500reset.c - the R500 family's engine reset (radeon/r500reset.h; docs/radeon.md, "The R500's reset") on a model
 * of athlon64's X1650 Pro as GLOS's kill of 2026-12-18 left it: RBBM_STATUS 94000140, the geometry assembler busy until
 * a soft reset with its own bit (13) is held long enough. The model logs every register access and delay; its PLL
 * answers through the clock index; a command processor's reset counts only with its clock forced on (the dynamic
 * clocks' worry). Checked, for the sequence itself:
 *   - its order: the CP off and its ring's indices 0, the three clocks forced, the units' reset, the CP's, the indices
 *     0 again, the wait, the clocks and the index as found;
 *   - the units' bits: HI, VAP, RE, PP, E2, RB and GA, never the host path's, the memory controller's, AIC's, VIP's,
 *     the display's, the clock generator's or IDCT's; the CP's alone after them; each held as asked, a pulse in the
 *     brief form;
 *   - no access at 1000h or above (behind the FIFO);
 *   - its bounds: an engine that never comes back read wait_ms + 1 times in the wait, the clocks put back anyway.
 * And DOS-GL's use of it (engine2d.c's radeon_engine_recover on an R500, with nocp.c): bus mastering off at the PCI
 * command register first, back as found only once idle, then the layer's brief reset; still busy: radeon_dead, bus
 * mastering left off, the DGL-RADEON r500 reset line saying so. The other families' recovery unchanged: each one's
 * trace of register writes and delays has the CRC it had at main 324ae49 (before this sequence). */
#include "unit.h"
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- The model --------------------------------------------------------------------------------------------- */
#define PCI_ACC 0xFFFF0000u             /* (a trace entry's offset for the PCI command register's write) */
typedef struct { char op; uint32_t off, v; } acc_t;
static acc_t tr[8192];
static int ntr;
static uint32_t mregs[0x10000 / 4];
static uint32_t pll[64], pll_idx, pll_wr_en;
static uint64_t now;
static int ga_stuck;                    /* the geometry assembler waiting (94000140) */
static int never_idle;                  /* ... and nothing brings it back */
static uint32_t ga_hold_needed;         /* how long the GA's reset must be held to clear it */
static uint64_t ga_set_at;
static int ga_on;
static int cp_resets, cp_resets_unforced, bad_bits, above_fifo, watch_fifo;
static uint32_t pci_cmd = 0x00100007u;  /* (I/O, memory, bus mastering on; a capability list) */
static int gen_busy;                    /* (the other families' model: busy until a reset held 400 ms) */
static uint64_t gen_set_at;
static int gen_on;

static void log_acc(char op, uint32_t off, uint32_t v)
{
    if (ntr < (int)(sizeof tr / sizeof tr[0]))
        tr[ntr].op = op, tr[ntr].off = off, tr[ntr].v = v, ntr++;
    if (watch_fifo && off >= 0x1000u && off != PCI_ACC)
        above_fifo++;
}

static uint32_t m_status(void)
{
    if (ga_stuck || never_idle)
        return 0x94000140u;
    if (gen_busy)
        return 0x80100100u;             /* (active, VAP/SE busy, the FIFO full) */
    return 0x00000140u;
}

static uint32_t m_rd(uint32_t off)
{
    uint32_t v;
    if (off == 0x0E40u)
        v = m_status();
    else if (off == 0x000Cu)
        v = pll[pll_idx];
    else
        v = mregs[off / 4];
    log_acc('r', off, v);
    return v;
}

static void soft_reset_written(uint32_t v)
{
    const uint32_t never = 0x1F80u | (1u << 14);    /* (HDP 7, MC 8, AIC 9, VIP 10, DISP 11, CG 12; IDCT 14) */
    if (v & never)
        bad_bits++;
    if (v & 1u) {
        cp_resets++;
        if (!(pll[0x0F] & 1u))
            cp_resets_unforced++;
    }
    if (v & (1u << 13)) {
        if (!ga_on)
            ga_set_at = now, ga_on = 1;
    } else if (ga_on) {
        if (now - ga_set_at >= ga_hold_needed)
            ga_stuck = 0;
        ga_on = 0;
    }
    if (v & 0x7Eu) {                    /* (the other families' model: any engine bit) */
        if (!gen_on)
            gen_set_at = now, gen_on = 1;
    } else if (gen_on) {
        if (now - gen_set_at >= 400000u)
            gen_busy = 0;
        gen_on = 0;
    }
}

static void m_wr(uint32_t off, uint32_t v)
{
    log_acc('w', off, v);
    if (off == 0x0008u) {               /* (CLOCK_CNTL_INDEX, as a dword) */
        pll_idx = v & 0x3Fu, pll_wr_en = v & 0x80u;
    } else if (off == 0x000Cu) {
        if (pll_wr_en)
            pll[pll_idx] = v;
        return;
    } else if (off == 0x00F0u)
        soft_reset_written(v);
    else if (off == 0x071Cu && (mregs[0x0704 / 4] & 0x80000000u))
        mregs[0x0710 / 4] = v;          /* (CP_RB_RPTR_WR with RB_RPTR_WR_ENA: the read index) */
    mregs[off / 4] = v;
}

static void m_wr8(uint32_t off, uint32_t v)
{
    log_acc('b', off, v & 0xFFu);
    if (off == 0x0008u)
        pll_idx = v & 0x3Fu, pll_wr_en = v & 0x80u;
    else
        ((uint8_t *)mregs)[off] = (uint8_t)v;
}

uint32_t sys_time_us(void) { return (uint32_t)(now += 1); }
void sys_delay_us(uint32_t us) { log_acc('d', 0, us); now += us; }

#define R5_RD(r, o)     ((void)(r), m_rd(o))
#define R5_WR(r, o, v)  ((void)(r), m_wr((o), (v)))
#define R5_WR8(r, o, v) ((void)(r), m_wr8((o), (v)))

/* ---- What engine2d.c calls of chip.c (nocp.c gives cp.c's and tri.c's) ------------------------------------------ */
#include "radeon/radeon.h"
radeon_chip radeon;
int radeon_dead, radeon_stalled;
radeon_log_fn *radeon_log;
static char saidbuf[1024];
static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(saidbuf, sizeof saidbuf, fmt, ap);
    va_end(ap);
}
uint32_t radeon_rd(uint32_t off) { return m_rd(off); }
void radeon_wr(uint32_t off, uint32_t v) { m_wr(off, v); }
void radeon_vram_written(uint32_t last) { (void)last; }
uint32_t radeon_pci_bus_master_set(int on)
{
    const uint32_t was = pci_cmd;
    pci_cmd = (pci_cmd & ~4u) | (on ? 4u : 0u);
    log_acc('p', PCI_ACC, (uint32_t)on);
    return was;
}

#include "../../hal/src/radeon/engine2d.c"
#include "../../hal/src/radeon/nocp.c"

/* ---- Helpers --------------------------------------------------------------------------------------------------- */

static void fresh(void)
{
    memset(mregs, 0, sizeof mregs);
    memset(pll, 0, sizeof pll);
    ntr = 0, now = 1000, ga_stuck = never_idle = ga_on = gen_busy = gen_on = 0;
    ga_hold_needed = 0;
    cp_resets = cp_resets_unforced = bad_bits = above_fifo = watch_fifo = 0;
    pci_cmd = 0x00100007u;
    pll[0x0F] = 0x00001F02u, pll[0x11] = 0x00001F02u, pll[0x13] = 0x00001F06u;   /* (dynamic, the BIOS's) */
    mregs[0x0008 / 4] = 0x0000000Du;    /* (the clock index as found) */
    mregs[0x0704 / 4] = 0x0800020Bu;    /* (CP_RB_CNTL: RB_NO_UPDATE, the ring's size) */
    mregs[0x0714 / 4] = 0x1234u, mregs[0x0710 / 4] = 0x1200u;
    mregs[0x0740 / 4] = 0x40000000u;    /* (the CP left on, its ring's mode) */
    saidbuf[0] = 0;
}

static int find(char op, uint32_t off, uint32_t v, int from)
{
    int i;
    for (i = from; i < ntr; i++)
        if (tr[i].op == op && tr[i].off == off && tr[i].v == v)
            return i;
    return -1;
}

/* The microseconds of delay between trace entries a and b */
static uint64_t delay_between(int a, int b)
{
    uint64_t us = 0;
    int i;
    for (i = a + 1; i < b; i++)
        if (tr[i].op == 'd')
            us += tr[i].v;
    return us;
}

static int count(char op, uint32_t off)
{
    int i, n = 0;
    for (i = 0; i < ntr; i++)
        n += tr[i].op == op && tr[i].off == off;
    return n;
}

#if !defined(R500RESET_ONLY_OTHERS)
/* ---- The sequence itself --------------------------------------------------------------------------------------- */

static void test_sequence(void)
{
    radeon_r500_reset_log lg;
    int i, csq, rew1, units, units0, cp, cp0, rew2, back, k;
    const uint32_t units_bits = 0x2000u | 0x7Eu;            /* (GA; HI, VAP, RE, PP, E2, RB) */
    volatile uint32_t *r = mregs;
    fresh();
    ga_stuck = 1, ga_hold_needed = 400000u;                 /* (the GA cleared only by a held reset of its own) */
    watch_fifo = 1;
    CHECK_EQ(radeon_r500_reset(r, 500000u, 200u, &lg), 1);
    watch_fifo = 0;
    CHECK_EQ(lg.status[0], 0x94000140u);
    CHECK_EQ(lg.status[3], 0x00000140u);
    CHECK_EQ(lg.dyn[0], 0x00001F02u);
    CHECK_EQ(lg.dyn[2], 0x00001F06u);
    CHECK_EQ(above_fifo, 0);
    CHECK_EQ(bad_bits, 0);
    /* 1: the CP off, then its ring's indices 0 */
    csq = find('w', 0x0740u, 0, 0);
    rew1 = find('w', 0x0704u, 0x0800020Bu | 0x80000000u, 0);
    CHECK(csq >= 0 && rew1 > csq);
    CHECK(find('w', 0x071Cu, 0, rew1) == rew1 + 1 && find('w', 0x0714u, 0, rew1) == rew1 + 2);
    CHECK(find('w', 0x0704u, 0x0800020Bu, rew1) == rew1 + 3);
    /* 2: each clock forced on before the units' reset (the index with PLL_WR_EN, then the data) */
    units = find('w', 0x00F0u, units_bits, 0);
    CHECK(units > rew1);
    for (k = 0; k < 3; k++) {
        static const uint32_t reg[3] = { 0x0F, 0x11, 0x13 }, was[3] = { 0x1F02u, 0x1F02u, 0x1F06u };
        const int ix = find('b', 0x0008u, reg[k] | 0x80u, rew1);
        CHECK(ix > rew1 && ix < units);
        CHECK(ix >= 0 && ix + 1 < ntr && tr[ix + 1].op == 'w' && tr[ix + 1].off == 0x000Cu &&
              tr[ix + 1].v == (was[k] | 1u));
        CHECK_EQ(pll[reg[k]], was[k]);                      /* (7: as found at the end) */
    }
    /* 3, 4: the units' bits held 500 ms, then 0; the CP's alone after, held as long */
    units0 = find('w', 0x00F0u, 0, units);
    cp = find('w', 0x00F0u, 1u, units0);
    cp0 = find('w', 0x00F0u, 0, cp);
    CHECK(units0 > units && cp > units0 && cp0 > cp);
    CHECK(delay_between(units, units0) >= 500000u);
    CHECK(delay_between(cp, cp0) >= 500000u);
    CHECK_EQ(count('w', 0x00F0u), 4);
    CHECK_EQ(cp_resets, 1);
    CHECK_EQ(cp_resets_unforced, 0);                        /* (its clock forced on through it) */
    /* 5: the indices 0 again after the CP's reset */
    rew2 = find('w', 0x0704u, 0x0800020Bu | 0x80000000u, cp0);
    CHECK(rew2 > cp0);
    CHECK_EQ(mregs[0x0714 / 4], 0);
    CHECK_EQ(mregs[0x0710 / 4], 0);
    CHECK_EQ(mregs[0x0704 / 4], 0x0800020Bu);               /* (RB_NO_UPDATE kept, the write enable off) */
    /* 7: the clocks back after it, then the clock index as found */
    back = find('w', 0x0008u, 0x0000000Du, rew2);
    CHECK(back > rew2 && back == ntr - 1);
    CHECK_EQ(mregs[0x0740 / 4], 0);
    for (i = 0; i < ntr; i++)
        CHECK(!(tr[i].op == 'w' && tr[i].off == 0x0130u)); /* (never the host path's reset by HOST_PATH_CNTL) */
}

/* The brief form: each reset a pulse (written, read back, cleared, then a millisecond); an engine it brings back */
static void test_brief(void)
{
    radeon_r500_reset_log lg;
    int units, units0;
    fresh();
    ga_stuck = 1;                                           /* (a GA that a pulse clears) */
    CHECK_EQ(radeon_r500_reset(mregs, 0, 100u, &lg), 1);
    units = find('w', 0x00F0u, 0x207Eu, 0);
    units0 = find('w', 0x00F0u, 0, units);
    CHECK(units >= 0 && units0 == units + 2);               /* (the read back between) */
    CHECK_EQ(delay_between(units, units0), 0);
    CHECK_EQ(lg.status[1], 0x00000140u);                    /* (idle after the units' reset) */
    CHECK_EQ(lg.waited_ms, 0);
    CHECK(now - 1000 < 10000u);                             /* (a few milliseconds in all) */
    /* ... and one a pulse doesn't clear: not idle after 100 ms, the clocks back as found */
    fresh();
    ga_stuck = 1, ga_hold_needed = 400000u;
    CHECK_EQ(radeon_r500_reset(mregs, 0, 100u, &lg), 0);
    CHECK_EQ(lg.status[3], 0x94000140u);
    CHECK_EQ(lg.waited_ms, 100);
    CHECK(pll[0x0F] == 0x1F02u && pll[0x11] == 0x1F02u && pll[0x13] == 0x1F06u);
}

/* Bounds: an engine nothing brings back is read wait_ms + 1 times in the wait, a millisecond apart */
static void test_bounds(void)
{
    radeon_r500_reset_log lg;
    int last_cp0, n = 0, i;
    fresh();
    never_idle = 1;
    CHECK_EQ(radeon_r500_reset(mregs, 500000u, 200u, &lg), 0);
    CHECK_EQ(lg.status[1], 0x94000140u);
    CHECK_EQ(lg.status[3], 0x94000140u);
    CHECK_EQ(lg.waited_ms, 200);
    last_cp0 = find('w', 0x0704u, 0x0800020Bu | 0x80000000u, find('w', 0x00F0u, 1u, 0));
    for (i = last_cp0; i < ntr; i++)
        n += tr[i].op == 'r' && tr[i].off == 0x0E40u;
    CHECK_EQ(n, 201);
    CHECK(pll[0x0F] == 0x1F02u && pll[0x11] == 0x1F02u && pll[0x13] == 0x1F06u);
    CHECK_EQ(mregs[0x0008 / 4], 0x0000000Du);
    /* (the whole: the clocks' 1 ms, two holds of 500 ms each with its 1 ms after, the 200 ms wait) */
    CHECK_EQ(now - 1000, 1203000u);
}

/* ---- DOS-GL's recovery on an R500 (engine2d.c) ----------------------------------------------------------------- */

static void test_dosgl_r500(void)
{
    int off, on, first_reset;
    fresh();
    radeon.mmio = (volatile uint8_t *)mregs;
    radeon.flags = RADEON_R300 | RADEON_R500 | RADEON_RV530 | RADEON_PCIE;
    radeon_log = say;
    radeon_dead = 1;                                        /* (as a FIFO wait that ran out leaves it) */
    ga_stuck = 1, ga_hold_needed = 400000u;
    CHECK_EQ(radeon_engine_recover(), 0);
    CHECK_EQ(radeon_dead, 0);
    CHECK_EQ(radeon_recover_status, 0x00000140u);
    off = find('p', PCI_ACC, 0, 0);
    on = find('p', PCI_ACC, 1, 0);
    first_reset = find('w', 0x00F0u, 0x207Eu, 0);
    CHECK(off >= 0 && first_reset > off && on > first_reset);   /* (off through the held resets, back on after) */
    CHECK_EQ(count('p', PCI_ACC), 2);
    CHECK(pci_cmd & 4u);
    CHECK(find('w', 0x00F0u, 0x7Fu, on) > on);              /* (then the layer's brief reset: its R300 branch) */
    CHECK_EQ(count('w', 0x0030u), 0);                       /* (never BUS_CNTL: PCIE_INDEX on PCI Express) */
    CHECK(strstr(saidbuf, "DGL-RADEON r500 reset: RBBM_STATUS 94000140") != NULL);
    CHECK(strstr(saidbuf, "(idle)") != NULL);
    /* stuck for good: radeon_dead, bus mastering left off */
    fresh();
    never_idle = 1;
    CHECK_EQ(radeon_engine_recover(), -1);
    CHECK_EQ(radeon_dead, 1);
    CHECK_EQ(radeon_recover_status, 0x94000140u);
    CHECK_EQ(count('p', PCI_ACC), 1);
    CHECK_EQ(pci_cmd & 4u, 0);
    CHECK(strstr(saidbuf, "STILL BUSY") != NULL);
    radeon_log = NULL;
}
#endif

/* ---- The other families' recovery, as at main 324ae49 ----------------------------------------------------------
 * (the CRCs: this file built with -DR500RESET_ONLY_OTHERS, its include of engine2d.c pointed at main 324ae49's, run
 * with R500RESET_PRINT=1) */

static uint32_t trace_crc(void)
{
    uint32_t c = 0xFFFFFFFFu;
    int i, k;
    for (i = 0; i < ntr; i++) {
        const uint32_t w[3] = { (uint32_t)tr[i].op, tr[i].off, tr[i].v };
        const uint8_t *b = (const uint8_t *)w;
        for (k = 0; k < 12; k++) {
            int j;
            c ^= b[k];
            for (j = 0; j < 8; j++)
                c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
        }
    }
    return c ^ 0xFFFFFFFFu;
}

static void test_others_unchanged(void)
{
    /* (each family's flags as radeon.h's table gives them: the RV100, the RV280, t42pro's RV350, the X700's RV410) */
    static const struct { unsigned flags; uint32_t crc_back, crc_dead; } fam[4] = {
        { RADEON_PLL_DELAY, 0xBA7C45E8u, 0x26D58AB9u },
        { RADEON_R200, 0xBA7C45E8u, 0x26D58AB9u },
        { RADEON_R300 | RADEON_RV350 | RADEON_FORCE_VAP, 0x7993CB69u, 0x26D58AB9u },
        { RADEON_R300 | RADEON_R420 | RADEON_PCIE, 0xACD71B51u, 0x618363E0u },
    };
    int f;
    radeon.mmio = (volatile uint8_t *)mregs;
    for (f = 0; f < 4; f++) {
        uint32_t back, dead;
        fresh();
        radeon.flags = fam[f].flags;
        gen_busy = 1;                                       /* (brought back by the held reset) */
        CHECK_EQ(radeon_engine_recover(), 0);
        back = trace_crc();
        CHECK_EQ(count('p', PCI_ACC), 0);
        fresh();
        radeon.flags = fam[f].flags;
        ga_stuck = 1, ga_hold_needed = 400000u;             /* (94000140: their bits never include the GA's) */
        CHECK_EQ(radeon_engine_recover(), -1);
        dead = trace_crc();
        if (getenv("R500RESET_PRINT"))
            printf("family %d: back %08lx dead %08lx\n", f, (unsigned long)back, (unsigned long)dead);
        CHECK_EQ(back, fam[f].crc_back);
        CHECK_EQ(dead, fam[f].crc_dead);
    }
}

int unit_main(void)
{
#if !defined(R500RESET_ONLY_OTHERS)
    test_sequence();
    test_brief();
    test_bounds();
    test_dosgl_r500();
#endif
    test_others_unchanged();
    return 0;
}
