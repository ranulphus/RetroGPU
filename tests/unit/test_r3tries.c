/* test_r3tries.c - R3STUCK's recovery tries (tests/radeon/r3tries.h) on a model of t42pro's RV350 with its geometry
 * assembler busy after a torn draw (RBBM_STATUS 84000140, or 8400413f with a write held in the FIFO). The model logs
 * every register access, PLL access and delay; its FIFO loses a slot at each write behind it (1000h up) and gets them
 * back at a read or a delay unless the case holds it stuck; its GA is cleared by the way the case says (none, the
 * GA_SOFT_RESET write, a held VAP|GA reset, a held reset with the GA's clock forced, or enough vertices given). Checked:
 *   - gasoft: one write of 429Ch with the count, only in the clean state (64 slots free), nothing else behind the FIFO;
 *   - linux: Linux 6.6's r300_asic_reset order (r100_mc_stop, the ring's indices 0, BUS_CNTL's 44h/42h/40h a millisecond
 *     apart, the PCI command's bus master off, RBBM_SOFT_RESET VAP | GA alone held 500 ms, then the CP's, bus mastering
 *     back, r100_mc_resume), the display's registers as found at the end, BUS_CNTL never written on PCI Express;
 *   - clocks: SCLK_CNTL, SCLK_CNTL2, SCLK_MORE_CNTL and MCLK_CNTL forced with Linux's and the DRM's bits, the GA reset
 *     held with bus mastering off, the clocks and the PLL index as found, bus mastering back only when idle;
 *   - finish and feed: off-screen floats (-16384.0) only with room in the FIFO, stopped at idle, at the cap, and when
 *     the FIFO doesn't drain (never past its room). */
#include "unit.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char op; uint32_t off, v; } acc_t;
static acc_t tr[200000];
static int ntr;
static uint32_t mregs[0x10000 / 4];
static uint32_t pll[64], pll_idx, pll_wr_en;
static uint64_t now;
static uint32_t pci_cmd;
enum { CLEAR_NONE, CLEAR_GASOFT, CLEAR_VAPGA, CLEAR_GACLK, CLEAR_VERTS };
static int ga_busy, clear_by, fifo_stuck, fifo_free, fifo_min, drawing;
static uint32_t verts_needed, floats_in, held_bits;
static uint64_t held_at;
static int behind_writes;
static char lines[64][256];
static int nlines;

static void log_acc(char op, uint32_t off, uint32_t v)
{
    if (ntr < (int)(sizeof tr / sizeof tr[0]))
        tr[ntr].op = op, tr[ntr].off = off, tr[ntr].v = v, ntr++;
}

static void fifo_back(void) { if (!fifo_stuck) fifo_free = 64; }

static uint32_t m_status(void)
{
    fifo_back();
    if (!ga_busy)
        return (uint32_t)fifo_free | 0x100u | (fifo_free < 64 ? 0x80000000u : 0u);
    return 0x84000100u | (uint32_t)fifo_free | (fifo_free < 64 ? 0x4000u : 0u);
}

static uint32_t m_rd(uint32_t off)
{
    uint32_t v = off == 0x0E40u ? m_status() : off == 0x000Cu ? pll[pll_idx] : mregs[off / 4];
    log_acc('r', off, v);
    return v;
}

static void soft_reset_written(uint32_t v)
{
    if (v && !held_bits)
        held_bits = v, held_at = now;
    else if (!v && held_bits) {
        if ((held_bits & (1u << 13)) && now - held_at >= 400000u &&
            (clear_by == CLEAR_VAPGA || (clear_by == CLEAR_GACLK && (pll[0x1E] & (1u << 15)))))
            ga_busy = 0;
        held_bits = 0;
    }
}

static void m_wr(uint32_t off, uint32_t v)
{
    log_acc('w', off, v);
    if (off >= 0x1000u) {
        behind_writes++;
        fifo_free--;
        if (fifo_free < fifo_min)
            fifo_min = fifo_free;
    }
    if (off == 0x0008u)
        pll_idx = v & 0x3Fu, pll_wr_en = v & 0x80u;
    else if (off == 0x000Cu) {
        if (pll_wr_en)
            pll[pll_idx] = v;
        return;
    } else if (off == 0x00F0u)
        soft_reset_written(v);
    else if (off == 0x429Cu && clear_by == CLEAR_GASOFT && fifo_free >= 63)
        ga_busy = 0;
    else if (off == 0x2084u)
        drawing = 1;
    else if (off == 0x2000u && clear_by == CLEAR_VERTS && ga_busy) {
        if (++floats_in >= verts_needed * 8u)
            ga_busy = 0;
    }
    mregs[off / 4] = v;
}

static uint8_t m_rd8(uint32_t off)
{
    const uint8_t v = ((uint8_t *)mregs)[off];
    log_acc('R', off, v);
    return v;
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
void sys_delay_us(uint32_t us) { log_acc('d', 0, us); now += us; fifo_back(); }

#define R5_RD(r, o)     ((void)(r), m_rd(o))
#define R5_WR(r, o, v)  ((void)(r), m_wr((o), (v)))
#define R5_WR8(r, o, v) ((void)(r), m_wr8((o), (v)))
#define R3_RD(r, o)     ((void)(r), m_rd(o))
#define R3_WR(r, o, v)  ((void)(r), m_wr((o), (v)))
#define R3_RD8(r, o)    ((void)(r), m_rd8(o))
#define R3_WR8(r, o, v) ((void)(r), m_wr8((o), (v)))
#define RADEON_GA_RESET_BODY
#include "radeon/r500reset.h"
#include "../radeon/r3tries.h"

static uint32_t m_pci_cmd(void) { log_acc('P', 0, pci_cmd); return pci_cmd; }
static uint32_t m_pci_bm(int on)
{
    const uint32_t was = pci_cmd;
    pci_cmd = (pci_cmd & ~4u) | (on ? 4u : 0u);
    log_acc('p', 0, (uint32_t)on);
    return was;
}
static void m_say(const char *line)
{
    if (nlines < 64)
        snprintf(lines[nlines++], sizeof lines[0], "%s", line);
}

static const unsigned RV350 = RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350;

static void fresh(int clear, int fifo)
{
    memset(mregs, 0, sizeof mregs);
    memset(pll, 0, sizeof pll);
    ntr = nlines = behind_writes = 0;
    now = 1000;
    ga_busy = 1, clear_by = clear, fifo_stuck = fifo < 64, fifo_free = fifo_min = fifo, drawing = 0;
    verts_needed = 0, floats_in = 0, held_bits = 0;
    pci_cmd = 0x0307u;
    pll[0x0D] = 0x00007FFAu, pll[0x1E] = 0x2DA81CE3u, pll[0x35] = 0x00000011u, pll[0x12] = 0x001F1212u;
    mregs[0x0008 / 4] = 0x00000307u;
    mregs[0x0030 / 4] = 0x5133A2A0u;            /* (BUS_CNTL as t42pro's) */
    mregs[0x0704 / 4] = 0x0804090Du, mregs[0x0714 / 4] = 0x14Cu;
    mregs[0x0050 / 4] = 0x03200000u, mregs[0x0054 / 4] = 0x00008000u;     /* (CRTC_GEN_CNTL, CRTC_EXT_CNTL) */
    mregs[0x03F8 / 4] = 0x00010000u, mregs[0x0260 / 4] = 0x00123000u, mregs[0x0360 / 4] = 0x00456000u;
    mregs[0x023C / 4] = 0, mregs[0x033C / 4] = 0, mregs[0x0420 / 4] = 0x40000001u;
    ((uint8_t *)mregs)[0x3CC] = 0xEF;           /* (VGA's MISC as read) */
}

static r3_try_ctx ctx(unsigned flags)
{
    r3_try_ctx c = { mregs, flags, m_pci_cmd, m_pci_bm, m_say };
    return c;
}

static int find(char op, uint32_t off, uint32_t v, int from)
{
    int i;
    for (i = from < 0 ? 0 : from; i < ntr; i++)
        if (tr[i].op == op && tr[i].off == off && tr[i].v == v)
            return i;
    return -1;
}

static int find_op(char op, uint32_t off, int from)
{
    int i;
    for (i = from < 0 ? 0 : from; i < ntr; i++)
        if (tr[i].op == op && tr[i].off == off)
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

static int count_w(uint32_t off)
{
    int i, n = 0;
    for (i = 0; i < ntr; i++)
        n += tr[i].op == 'w' && tr[i].off == off;
    return n;
}

static int said(const char *s)
{
    int i;
    for (i = 0; i < nlines; i++)
        if (strstr(lines[i], s))
            return 1;
    return 0;
}

static void test_gasoft(void)
{
    r3_try_ctx c;
    fresh(CLEAR_GASOFT, 64);
    c = ctx(RV350);
    CHECK_EQ(r3_try_gasoft(&c, 0xFFu), 1);
    CHECK_EQ(count_w(0x429Cu), 1);
    CHECK(find('w', 0x429Cu, 0xFFu, 0) >= 0);
    CHECK_EQ(behind_writes, 1);
    CHECK(said("R3STUCK-TRY gasoft written") && said("IDLE"));
    /* a write held in the FIFO (8400413f): skipped, nothing written */
    fresh(CLEAR_GASOFT, 63);
    c = ctx(RV350);
    CHECK_EQ(r3_try_gasoft(&c, 0xFFu), 0);
    CHECK_EQ(count_w(0x429Cu), 0);
    CHECK(said("skipped"));
    /* clean, but it doesn't help: one write, 100 ms, busy */
    fresh(CLEAR_NONE, 64);
    c = ctx(RV350);
    CHECK_EQ(r3_try_gasoft(&c, 0x1234u), 0);
    CHECK_EQ(count_w(0x429Cu), 1);
    CHECK(now - 1000 >= 100000u && now - 1000 < 110000u);
}

static void test_linux(void)
{
    r3_try_ctx c;
    int stop, genrd, csq, mo, curl, ext, gen, ov, rew, pcird, b1, b2, b3, bmoff, vg, vg0, cp, cp0, bmon, en;
    fresh(CLEAR_VAPGA, 64);
    pci_cmd = 0x0303u;                          /* (bus mastering found off: put back off) */
    c = ctx(RV350);
    CHECK_EQ(r3_try_linux(&c), 1);
    /* r100_mc_stop */
    stop = find('w', 0x0740u, 0, 0);
    genrd = find_op('R', 0x3CCu, stop);
    mo = find('b', 0x3C2u, 0xEFu & ~2u, genrd);
    curl = find('w', 0x0260u, 0x00123000u | 0x80000000u, mo);
    ext = find('w', 0x0054u, 0x00008000u | (1u << 10), curl);
    gen = find('w', 0x0050u, (0x03200000u & ~(1u << 16)) | (1u << 26), ext);
    ov = find('w', 0x0420u, 0x00000001u, gen);
    CHECK(stop == 1 && genrd > stop && mo > genrd && curl > mo && ext > curl && gen > ext && ov > gen);
    CHECK(find('w', 0x0260u, 0x00123000u, ov) > ov);
    CHECK(find('w', 0x03F8u, (0x00010000u & ~(1u << 16)) | (1u << 23) | (1u << 26), ov) > ov);
    /* the ring's indices 0, the PCI command saved, BUS_CNTL's three writes a millisecond apart, the PCI bus master off */
    rew = find('w', 0x0704u, 0x0804090Du | 0x80000000u, ov);
    pcird = find_op('P', 0, rew);
    b1 = find('w', 0x0030u, 0x5133A2A0u | 0x44u, pcird);
    b2 = find('w', 0x0030u, 0x5133A2A0u | 0x42u, b1);
    b3 = find('w', 0x0030u, 0x5133A2A0u | 0x40u, b2);
    bmoff = find('p', 0, 0, b3);
    CHECK(rew > ov && pcird > rew && b1 > pcird && b2 > b1 && b3 > b2 && bmoff > b3);
    CHECK(find('w', 0x071Cu, 0, rew) == rew + 1 && find('w', 0x0714u, 0, rew) == rew + 2);
    CHECK(delay_between(b1, b2) >= 1000u && delay_between(b2, b3) >= 1000u);
    /* VAP | GA alone, held 500 ms; then the CP's alone, held 500 ms */
    vg = find('w', 0x00F0u, (1u << 2) | (1u << 13), bmoff);
    vg0 = find('w', 0x00F0u, 0, vg);
    cp = find('w', 0x00F0u, 1u, vg0);
    cp0 = find('w', 0x00F0u, 0, cp);
    CHECK(vg > bmoff && delay_between(bmoff, vg) >= 1000u);
    CHECK(vg0 > vg && delay_between(vg, vg0) >= 500000u);
    CHECK(cp > vg0 && cp0 > cp && delay_between(cp, cp0) >= 500000u);
    CHECK_EQ(count_w(0x00F0u), 4);
    /* bus mastering as saved (off), BUS_CNTL's MASTER_DIS cleared, r100_mc_resume: the display as found */
    bmon = find('p', 0, 0, cp0);
    en = find('w', 0x0030u, 0x5133A2A0u | 0x40u, cp0);
    CHECK(bmon > cp0);
    CHECK(en < 0);                              /* (... cleared: BUS_CNTL written once more, without MASTER_DIS) */
    CHECK_EQ(mregs[0x0030 / 4], 0x5133A2A0u);
    CHECK_EQ(pci_cmd, 0x0303u);
    CHECK_EQ(mregs[0x0054 / 4], 0x00008000u);
    CHECK_EQ(mregs[0x0050 / 4], 0x03200000u);
    CHECK_EQ(mregs[0x03F8 / 4], 0x00010000u);
    CHECK_EQ(((uint8_t *)mregs)[0x3C2], 0xEF);
    CHECK(find('w', 0x023Cu, 0, cp0) > cp0 && find('w', 0x033Cu, 0, cp0) > cp0);
    CHECK_EQ(behind_writes, 0);
    csq = said("R3STUCK-TRY linux vap|ga");
    CHECK(csq);
    /* still busy: the same order, bus mastering back as found all the same (as Linux) */
    fresh(CLEAR_NONE, 64);
    c = ctx(RV350);
    CHECK_EQ(r3_try_linux(&c), 0);
    CHECK_EQ(pci_cmd, 0x0307u);
    CHECK_EQ(mregs[0x0030 / 4], 0x5133A2A0u);
    /* PCI Express: BUS_CNTL (PCIE_INDEX there) never written */
    fresh(CLEAR_VAPGA, 64);
    c = ctx(RADEON_R300 | RADEON_PCIE);
    CHECK_EQ(r3_try_linux(&c), 1);
    CHECK_EQ(count_w(0x0030u), 0);
}

static void test_clocks(void)
{
    r3_try_ctx c;
    int units, i, d;
    static const struct { uint32_t reg, was, forced; } k[4] = {
        { 0x0D, 0x00007FFAu, 0x00007FFAu | 0xFEFF8000u }, { 0x1E, 0x2DA81CE3u, 0x2DA81CE3u | 0xE000u },
        { 0x35, 0x00000011u, 0x00000711u }, { 0x12, 0x001F1212u, 0x003F1212u },
    };
    fresh(CLEAR_GACLK, 64);
    c = ctx(RV350);
    CHECK_EQ(r3_try_clocks(&c), 1);
    units = find('w', 0x00F0u, 0x207Eu, 0);
    CHECK(units > 0);
    for (i = 0; i < 4; i++) {
        const int ix = find('b', 0x0008u, k[i].reg | 0x80u, 0);
        CHECK(ix > 0 && ix < units && ix + 1 < ntr && tr[ix + 1].op == 'w' && tr[ix + 1].v == k[i].forced);
        CHECK_EQ(pll[k[i].reg], k[i].was);
    }
    d = find('d', 0, 15000u, 0);
    CHECK(d > 0 && d < units);
    CHECK(find('p', 0, 0, 0) < units && find('p', 0, 1, units) > units);   /* (off for the reset, back once idle) */
    CHECK(find('w', 0x0030u, 0x5133A2A0u | 0x40u, 0) < units);
    CHECK_EQ(mregs[0x0030 / 4], 0x5133A2A0u);
    CHECK_EQ(pci_cmd, 0x0307u);
    CHECK_EQ(mregs[0x0008 / 4], 0x00000307u);
    CHECK_EQ(behind_writes, 0);
    /* the GA's clock not the answer: busy, the clocks back all the same, bus mastering left off */
    fresh(CLEAR_NONE, 64);
    c = ctx(RV350);
    CHECK_EQ(r3_try_clocks(&c), 0);
    for (i = 0; i < 4; i++)
        CHECK_EQ(pll[k[i].reg], k[i].was);
    CHECK_EQ(pci_cmd & 4u, 0);
    CHECK(mregs[0x0030 / 4] & 0x40u);
}

static void test_finish(void)
{
    r3_try_ctx c;
    int i, floats = 0, vfc = 0;
    /* the GA idle after 297 vertices: 99 triangles, each MAX 2, MIN 0, VTX_SIZE 8, VF_CNTL, 24 floats of -16384.0 */
    fresh(CLEAR_VERTS, 64);
    verts_needed = 297;
    c = ctx(RV350);
    CHECK_EQ(r3_try_finish(&c, 1200, 1), 1);
    for (i = 0; i < ntr; i++) {
        if (tr[i].op == 'w' && tr[i].off == 0x2000u) {
            floats++;
            CHECK_EQ(tr[i].v, 0xC6800000u);
        }
        if (tr[i].op == 'w' && tr[i].off == 0x2084u) {
            vfc++;
            CHECK_EQ(tr[i].v, RADEON_VF_PRIM_TYPE_TRIANGLE_LIST | RADEON_VF_PRIM_WALK_DATA |
                              (3u << RADEON_VF_NUM_VERTICES_SHIFT));
        }
    }
    CHECK_EQ(vfc, 99);
    CHECK_EQ(floats, 99 * 24);
    CHECK(fifo_min >= 4);
    CHECK(said("finish gave 297 vertices"));
    /* the cap */
    fresh(CLEAR_NONE, 64);
    c = ctx(RV350);
    CHECK_EQ(r3_try_finish(&c, 30, 1), 0);
    CHECK_EQ(count_w(0x2084u), 10);
    /* a FIFO that doesn't drain: two triangles fit (64 - 28 - 28 = 8 slots), then stopped, never past its room */
    fresh(CLEAR_NONE, 64);
    fifo_stuck = 1;
    c = ctx(RV350);
    CHECK_EQ(r3_try_finish(&c, 1200, 1), 0);
    CHECK_EQ(count_w(0x2084u), 2);
    CHECK(fifo_min >= 0);
    CHECK(said("not draining"));
    /* feed: 8 floats a step, no draw started */
    fresh(CLEAR_VERTS, 64);
    verts_needed = 10;
    c = ctx(RV350);
    CHECK_EQ(r3_try_finish(&c, 1200, 0), 1);
    CHECK_EQ(count_w(0x2084u), 0);
    CHECK_EQ(count_w(0x2000u), 80);
}

int unit_main(void)
{
    test_gasoft();
    test_linux();
    test_clocks();
    test_finish();
    return 0;
}
