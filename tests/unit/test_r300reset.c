/* test_r300reset.c - the R300 and R400 families' engine reset with the geometry assembler's bit (radeon/r500reset.h's
 * radeon_ga_reset; docs/radeon.md, "The R300 and R400 families' reset") on a model of t42pro's Mobility 9600 as GLOS's
 * kill of a windowed GLQuake left it on 2026-12-20 (RBBM_STATUS 8400413f: GUI_ACTIVE, GA_BUSY, a write held in the
 * FIFO) and of the X700 after a killed run (84000140): the GA busy until a soft reset with its own bit (13) is let go,
 * held as long as the case wants. For each family's chips by the layer's table (radeon.h's RADEON_CHIP_LIST: the
 * RV350 4E50, the X550's RV370 5B63, the X700's RV410 5E4B) the model logs every register access and delay; its PLL
 * answers through the clock index; the CP's reset counts only with SCLK_CNTL's FORCE_CP set (a gated clock takes no
 * reset). Checked:
 *   - the order of Linux 6.6's r300_asic_reset (r300.c, MIT): the CP off (CP_CSQ_CNTL 0); the ring's indices 0
 *     (CP_RB_CNTL with RB_RPTR_WR_ENA, CP_RB_RPTR_WR 0, CP_RB_WPTR 0, CP_RB_CNTL as found); RBBM_SOFT_RESET with VAP and
 *     GA, read back, held, 0, a millisecond, RBBM_STATUS; then the CP's alone, read back, held, 0, a millisecond,
 *     RBBM_STATUS; this sequence's own steps between (the clocks before the units' reset) and after (the indices 0
 *     again, the wait, the clocks and the index as found);
 *   - the clocks: SCLK_CNTL (PLL 0Dh) with FORCE_CP and FORCE_VIP, and FORCE_VAP on the RV350 and RV370 alone (Linux's
 *     r300_clock_startup and r420_clock_resume), as found at the end; never the R500's PLL 0Fh, 11h, 13h (13h is
 *     PLL_TEST_CNTL there) nor SCLK_CNTL2 (1Eh);
 *   - the units' bits: HI, VAP, RE, PP, E2, RB and GA, never the host path's, the memory controller's, AIC's, VIP's,
 *     the display's, the clock generator's or IDCT's; BUS_CNTL, AIC_CNTL and HOST_PATH_CNTL never written (the
 *     caller's); no access at 1000h or above (behind the FIFO);
 *   - the brief form (pulses) bringing back a GA a pulse clears, and not one that wants a hold; the bounds (wait_ms + 1
 *     reads of an engine that never comes back, the clock put back anyway);
 *   - the R500's entry unchanged: radeon_ga_reset with the X1650's flags makes radeon_r500_reset's trace. */
#include "unit.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- The model --------------------------------------------------------------------------------------------- */
typedef struct { char op; uint32_t off, v; } acc_t;
static acc_t tr[8192];
static int ntr;
static uint32_t mregs[0x10000 / 4];
static uint32_t pll[64], pll_idx, pll_wr_en;
static uint64_t now;
static int ga_stuck, never_idle, ga_on;
static uint32_t ga_hold_needed, stuck_status, pll_touched;
static uint64_t ga_set_at;
static int cp_resets, cp_resets_unforced, bad_bits, above_fifo;

static void log_acc(char op, uint32_t off, uint32_t v)
{
    if (ntr < (int)(sizeof tr / sizeof tr[0]))
        tr[ntr].op = op, tr[ntr].off = off, tr[ntr].v = v, ntr++;
    if (op != 'd' && off >= 0x1000u)
        above_fifo++;
}

static uint32_t m_status(void)
{
    return ga_stuck || never_idle ? stuck_status : 0x00000140u;    /* (t42pro's idle RV350: 00000140) */
}

static uint32_t m_rd(uint32_t off)
{
    uint32_t v;
    if (off == 0x0E40u)
        v = m_status();
    else if (off == 0x000Cu)
        v = pll[pll_idx], pll_touched |= 1u << pll_idx;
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
        if (!(pll[0x0D] & (1u << 16)))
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
}

static void m_wr(uint32_t off, uint32_t v)
{
    log_acc('w', off, v);
    if (off == 0x0008u) {               /* (CLOCK_CNTL_INDEX, as a dword: the index put back) */
        pll_idx = v & 0x3Fu, pll_wr_en = v & 0x80u;
    } else if (off == 0x000Cu) {
        if (pll_wr_en)
            pll[pll_idx] = v, pll_touched |= 1u << pll_idx;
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
#define RADEON_R500_RESET_BODY
#define RADEON_GA_RESET_BODY
#include "radeon/r500reset.h"
#include "radeon/radeon.h"

/* ---- Helpers --------------------------------------------------------------------------------------------------- */

#define SCLK_FOUND   0x00008228u        /* (SCLK_CNTL as a BIOS leaves it: dynamic, DISP2 forced, latencies) */
#define SCLK_FORCED  ((1u << 16) | (1u << 23))      /* (FORCE_CP, FORCE_VIP) */
#define SCLK_VAP     (1u << 21)                     /* (FORCE_VAP) */
#define UNITS        0x207Eu                        /* (HI, VAP, RE, PP, E2, RB; GA) */

static void fresh(uint32_t status)
{
    memset(mregs, 0, sizeof mregs);
    memset(pll, 0, sizeof pll);
    ntr = 0, now = 1000, ga_stuck = never_idle = ga_on = 0;
    ga_hold_needed = 0, pll_touched = 0, stuck_status = status;
    cp_resets = cp_resets_unforced = bad_bits = above_fifo = 0;
    pll[0x0D] = SCLK_FOUND;
    pll[0x0F] = 0x0000ABCDu, pll[0x11] = 0x00001234u, pll[0x13] = 0x00005678u, pll[0x1E] = 0x00000700u;
    mregs[0x0008 / 4] = 0x0000000Du;    /* (the clock index as found) */
    mregs[0x0030 / 4] = 0x5133A2A0u;    /* (BUS_CNTL as t42pro's reads it) */
    mregs[0x01D0 / 4] = 0x00000001u;    /* (AIC_CNTL: the dead program's translation on) */
    mregs[0x0704 / 4] = 0x0804090Du;    /* (CP_RB_CNTL as DOS-GL leaves it: RB_NO_UPDATE, 16384 dwords) */
    mregs[0x0714 / 4] = 0x1F48u, mregs[0x0710 / 4] = 0;             /* (t42pro's after the kill) */
    mregs[0x0740 / 4] = 0x40000000u;    /* (the CP left on, DOS-GL's mode) */
}

static int find(char op, uint32_t off, uint32_t v, int from)
{
    int i;
    for (i = from < 0 ? 0 : from; i < ntr; i++)
        if (tr[i].op == op && tr[i].off == off && tr[i].v == v)
            return i;
    return -1;
}

static int find_rd(uint32_t off, int from)
{
    int i;
    for (i = from < 0 ? 0 : from; i < ntr; i++)
        if (tr[i].op == 'r' && tr[i].off == off)
            return i;
    return -1;
}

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

/* The chips' flags as the layer's table gives them */
static unsigned flags_of(uint16_t id)
{
#define CHIP_FLAGS(i, f, name) if (id == (i)) return (f);
    RADEON_CHIP_LIST(CHIP_FLAGS)
#undef CHIP_FLAGS
    return 0;
}

static const struct { uint16_t id; const char *name; int vap; } chip[3] = {
    { 0x4E50, "t42pro's Mobility 9600 (RV350, AGP)", 1 },
    { 0x5B63, "bench F's X550 (RV370, PCIe)", 1 },
    { 0x5E4B, "athlon64's X700 Pro (RV410, PCIe)", 0 },
};

/* ---- The sequence, held (Linux's 500 ms), on each chip --------------------------------------------------------- */

static void test_sequence(void)
{
    int c;
    for (c = 0; c < 3; c++) {
        const unsigned flags = flags_of(chip[c].id);
        const uint32_t forced = SCLK_FOUND | SCLK_FORCED | (chip[c].vap ? SCLK_VAP : 0u);
        radeon_r500_reset_log lg;
        int csq, rew1, ix, pw, units, units_rb, units0, st1, cp, cp_rb, cp0, st2, rew2, back, i;
        CHECK(flags & RADEON_R300);
        CHECK(!(flags & RADEON_R500));
        CHECK_EQ((flags & RADEON_FORCE_VAP) != 0, chip[c].vap);
        fresh(c == 0 ? 0x8400413Fu : 0x84000140u);  /* (t42pro's after the old settle; the X700's of 12-01) */
        ga_stuck = 1, ga_hold_needed = 400000u;     /* (the GA cleared only by a held reset of its own bit) */
        CHECK_EQ(radeon_ga_reset(mregs, flags, 500000u, 200u, &lg), 1);
        CHECK_EQ(lg.status[0], c == 0 ? 0x8400413Fu : 0x84000140u);
        CHECK_EQ(lg.status[1], 0x00000140u);
        CHECK_EQ(lg.status[3], 0x00000140u);
        CHECK_EQ(lg.dyn[0], SCLK_FOUND);
        CHECK(lg.dyn[1] == 0 && lg.dyn[2] == 0);
        CHECK_EQ(above_fifo, 0);
        CHECK_EQ(bad_bits, 0);
        /* Linux's first step: the CP off, then the ring's indices 0 */
        csq = find('w', 0x0740u, 0, 0);
        rew1 = find('w', 0x0704u, 0x0804090Du | 0x80000000u, 0);
        CHECK(csq >= 0 && rew1 == csq + 2);                 /* (CP_RB_CNTL read between) */
        CHECK(find('w', 0x071Cu, 0, rew1) == rew1 + 1 && find('w', 0x0714u, 0, rew1) == rew1 + 2);
        CHECK(find('w', 0x0704u, 0x0804090Du, rew1) == rew1 + 3);
        /* the clocks: SCLK_CNTL read through the index, then written forced (the index with PLL_WR_EN, then the data) */
        ix = find('b', 0x0008u, 0x0D, rew1);
        pw = find('b', 0x0008u, 0x8D, rew1);
        units = find('w', 0x00F0u, UNITS, 0);
        CHECK(ix > rew1 && pw > ix && units > pw);
        CHECK(pw + 1 < ntr && tr[pw + 1].op == 'w' && tr[pw + 1].off == 0x000Cu && tr[pw + 1].v == forced);
        CHECK(delay_between(pw, units) >= 1000u);
        CHECK_EQ(pll_touched & ~(1u << 0x0D), 0);           /* (never 0Fh, 11h, 13h or 1Eh) */
        CHECK(pll[0x0F] == 0xABCDu && pll[0x11] == 0x1234u && pll[0x13] == 0x5678u && pll[0x1E] == 0x700u);
        /* the units' reset with VAP and GA (Linux's two among the R500's set), read back, held, 0, a millisecond, then
           RBBM_STATUS */
        CHECK(UNITS & (1u << 2));
        CHECK(UNITS & (1u << 13));
        units_rb = find_rd(0x00F0u, units);
        units0 = find('w', 0x00F0u, 0, units);
        st1 = find_rd(0x0E40u, units0);
        CHECK(units_rb == units + 1 && units0 > units_rb);
        CHECK(delay_between(units, units0) >= 500000u);
        CHECK(st1 > units0 && delay_between(units0, st1) >= 1000u);
        /* the CP's alone after, held as long, its clock forced through it */
        cp = find('w', 0x00F0u, 1u, units0);
        cp_rb = find_rd(0x00F0u, cp);
        cp0 = find('w', 0x00F0u, 0, cp);
        st2 = find_rd(0x0E40u, cp0);
        CHECK(cp > st1 && cp_rb == cp + 1 && cp0 > cp_rb && st2 > cp0);
        CHECK(delay_between(cp, cp0) >= 500000u);
        CHECK(delay_between(cp0, st2) >= 1000u);
        CHECK_EQ(count('w', 0x00F0u), 4);
        CHECK_EQ(cp_resets, 1);
        CHECK_EQ(cp_resets_unforced, 0);
        /* then the indices 0 again, the wait, SCLK_CNTL and the index as found (the index last) */
        rew2 = find('w', 0x0704u, 0x0804090Du | 0x80000000u, cp0);
        CHECK(rew2 > st2);
        back = find('b', 0x0008u, 0x8D, rew2);
        CHECK(back > rew2 && back + 1 < ntr && tr[back + 1].op == 'w' && tr[back + 1].v == SCLK_FOUND);
        CHECK_EQ(pll[0x0D], SCLK_FOUND);
        CHECK(find('w', 0x0008u, 0x0000000Du, back) == ntr - 1);
        CHECK_EQ(mregs[0x0714 / 4], 0);
        CHECK_EQ(mregs[0x0710 / 4], 0);
        CHECK_EQ(mregs[0x0704 / 4], 0x0804090Du);            /* (RB_NO_UPDATE kept, the write enable off) */
        CHECK_EQ(mregs[0x0740 / 4], 0);
        /* nothing else: BUS_CNTL, AIC_CNTL, HOST_PATH_CNTL untouched (bus mastering and the GART are the caller's) */
        for (i = 0; i < ntr; i++)
            CHECK(!(tr[i].op != 'r' && tr[i].op != 'd' && tr[i].off != 0x0740u && tr[i].off != 0x0704u &&
                    tr[i].off != 0x071Cu && tr[i].off != 0x0714u && tr[i].off != 0x0008u && tr[i].off != 0x000Cu &&
                    tr[i].off != 0x00F0u));
        CHECK_EQ(mregs[0x0030 / 4], 0x5133A2A0u);
        CHECK_EQ(mregs[0x01D0 / 4], 1u);
        if (unit_failures)
            fprintf(stderr, "  (on %s)\n", chip[c].name);
    }
}

/* The brief form (each reset a pulse: written, read back, cleared, a millisecond): a GA a pulse clears comes back in a
 * few milliseconds; one that wants a hold doesn't, the clock put back anyway */
static void test_brief(void)
{
    int c;
    for (c = 0; c < 3; c++) {
        const unsigned flags = flags_of(chip[c].id);
        radeon_r500_reset_log lg;
        int units, units0;
        fresh(0x8400413Fu);
        ga_stuck = 1;
        CHECK_EQ(radeon_ga_reset(mregs, flags, 0, 100u, &lg), 1);
        units = find('w', 0x00F0u, UNITS, 0);
        units0 = find('w', 0x00F0u, 0, units);
        CHECK(units >= 0 && units0 == units + 2);
        CHECK_EQ(delay_between(units, units0), 0);
        CHECK_EQ(lg.status[1], 0x00000140u);
        CHECK_EQ(lg.waited_ms, 0);
        CHECK(now - 1000 < 10000u);
        fresh(0x8400413Fu);
        ga_stuck = 1, ga_hold_needed = 400000u;
        CHECK_EQ(radeon_ga_reset(mregs, flags, 0, 100u, &lg), 0);
        CHECK_EQ(lg.status[3], 0x8400413Fu);
        CHECK_EQ(lg.waited_ms, 100);
        CHECK_EQ(pll[0x0D], SCLK_FOUND);
        CHECK_EQ(mregs[0x0008 / 4], 0x0000000Du);
    }
}

/* Bounds: an engine nothing brings back is read wait_ms + 1 times in the wait, a millisecond apart; the whole: the
 * clock's 1 ms, two holds of 500 ms each with its 1 ms after, the 200 ms wait */
static void test_bounds(void)
{
    radeon_r500_reset_log lg;
    int i, n = 0, from;
    fresh(0x84000140u);
    never_idle = 1;
    CHECK_EQ(radeon_ga_reset(mregs, flags_of(0x5E4B), 500000u, 200u, &lg), 0);
    CHECK_EQ(lg.status[3], 0x84000140u);
    CHECK_EQ(lg.waited_ms, 200);
    from = find('w', 0x0704u, 0x0804090Du | 0x80000000u, find('w', 0x00F0u, 1u, 0));
    for (i = from; i < ntr; i++)
        n += tr[i].op == 'r' && tr[i].off == 0x0E40u;
    CHECK_EQ(n, 201);
    CHECK_EQ(pll[0x0D], SCLK_FOUND);
    CHECK_EQ(now - 1000, 1203000u);
}

/* The R500's entry: radeon_ga_reset with the X1650's flags makes the same trace as radeon_r500_reset (the one
 * test_r500reset checks), and touches the R500's three clock controls, never SCLK_CNTL */
static void test_r500_same(void)
{
    const unsigned x1650 = flags_of(0x71C6);
    radeon_r500_reset_log a, b;
    uint32_t crc_a, crc_b;
    int ntr_a;
    CHECK(x1650 & RADEON_R500);
    fresh(0x94000140u);
    pll[0x0F] = pll[0x11] = 0x1F02u, pll[0x13] = 0x1F06u;
    ga_stuck = 1, ga_hold_needed = 400000u;
    CHECK_EQ(radeon_r500_reset(mregs, 500000u, 200u, &a), 1);
    crc_a = trace_crc(), ntr_a = ntr;
    CHECK_EQ(pll_touched, (1u << 0x0F) | (1u << 0x11) | (1u << 0x13));
    fresh(0x94000140u);
    pll[0x0F] = pll[0x11] = 0x1F02u, pll[0x13] = 0x1F06u;
    ga_stuck = 1, ga_hold_needed = 400000u;
    CHECK_EQ(radeon_ga_reset(mregs, x1650, 500000u, 200u, &b), 1);
    crc_b = trace_crc();
    CHECK_EQ(ntr, ntr_a);
    CHECK_EQ(crc_b, crc_a);
    CHECK(memcmp(&a, &b, sizeof a) == 0);
    CHECK_EQ(pll[0x0D], SCLK_FOUND);
}

int unit_main(void)
{
    test_sequence();
    test_brief();
    test_bounds();
    test_r500_same();
    return 0;
}
