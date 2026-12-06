/* The variable-MTRR planner (hal/src/mtrr.c): ranges as BIOSes leave them (the P3's and bench E's read by GLOS's
 * MTRR command; a K8's 40-bit masks), the span of a frame buffer, spare ranges, overlaps, WC already. */
#include "unit.h"
#include "mga/mtrr.h"

static void bios_p3(mtrr_state *s)              /* RAM 0-512 MB write-back, 36 bits: 8 ranges, WC */
{
    memset(s, 0, sizeof *s);
    s->cap = 0x508u;                            /* (FIX, WC, 8 ranges) */
    s->def_type = 0xC00u;                       /* (E, FE, default UC) */
    s->count = 8;
    s->base[0] = 0x00000006u;                   /* 0, WB */
    s->mask[0] = 0xFE0000800ull;                /* 512 MB, valid */
}

static void test_span(void)
{
    CHECK_EQ(mtrr_fb_span(0xD0000000u, 32u << 20), 32u << 20);
    CHECK_EQ(mtrr_fb_span(0xD0000000u, 24u << 20), 32u << 20);     /* (rounded up) */
    CHECK_EQ(mtrr_fb_span(0xD8000000u, 256u << 20), 128u << 20);   /* (down to the base's alignment) */
    CHECK_EQ(mtrr_fb_span(0xE0000000u, 4u << 20), 4u << 20);
    CHECK_EQ(mtrr_fb_span(0xE0010000u, 4u << 20), 64u << 10);
    CHECK_EQ(mtrr_fb_span(0xE0000000u, 0x8000u), 0u);              /* (under 64 KB) */
    CHECK_EQ(mtrr_fb_span(0xE0008000u, 1u << 20), 0u);             /* (not 64 KB aligned) */
}

static void test_set(void)
{
    mtrr_state s;
    mtrr_plan p;
    bios_p3(&s);
    CHECK_EQ(mtrr_width(&s), 36);
    CHECK_EQ(mtrr_plan_wc(&s, 0xD0000000u, 32u << 20, &p), MTRR_PLAN_SET);
    CHECK_EQ(p.reg, 1);
    CHECK_EQ(p.base, 0xD0000001ull);
    CHECK_EQ(p.mask, 0xFFE000800ull);
    CHECK_EQ(p.wc_base, 0xD0000000u);
    CHECK_EQ(p.wc_bytes, 32u << 20);
}

static void test_k8(void)                       /* 40-bit masks; RAM 0-2 GB in two ranges, one over 4 GB */
{
    mtrr_state s;
    mtrr_plan p;
    memset(&s, 0, sizeof s);
    s.cap = 0x508u, s.def_type = 0xC00u, s.count = 8;
    s.base[0] = 0x00000006u, s.mask[0] = 0xFF80000800ull;           /* 0-2 GB WB */
    s.base[2] = 0x100000006ull, s.mask[2] = 0xFFC0000800ull;        /* 4-5 GB WB */
    CHECK_EQ(mtrr_width(&s), 40);
    CHECK_EQ(mtrr_plan_wc(&s, 0xC0000000u, 256u << 20, &p), MTRR_PLAN_SET);
    CHECK_EQ(p.reg, 1);
    CHECK_EQ(p.mask, 0xFFF0000800ull);
    s.phys_bits = 40, s.mask[0] = 0, s.mask[2] = 0;                 /* (no range to read the width from: the CPU's) */
    CHECK_EQ(mtrr_width(&s), 40);
    s.phys_bits = 0;
    CHECK_EQ(mtrr_width(&s), 36);
}

static void test_refusals(void)
{
    mtrr_state s;
    mtrr_plan p;
    unsigned i;
    bios_p3(&s);
    s.cap &= ~(uint64_t)MTRR_CAP_WC;
    CHECK_EQ(mtrr_plan_wc(&s, 0xD0000000u, 32u << 20, &p), MTRR_E_NOWC);
    bios_p3(&s);
    s.def_type = 0;                             /* (MTRRs off) */
    CHECK_EQ(mtrr_plan_wc(&s, 0xD0000000u, 32u << 20, &p), MTRR_E_NOWC);
    bios_p3(&s);
    CHECK_EQ(mtrr_plan_wc(&s, 0xD0000100u, 32u << 20, &p), MTRR_E_RANGE);
    bios_p3(&s);                                /* a BIOS's uncached range over the PCI hole */
    s.base[3] = 0xC0000000u | MTRR_TYPE_UC, s.mask[3] = 0xFC0000800ull;
    CHECK_EQ(mtrr_plan_wc(&s, 0xD0000000u, 32u << 20, &p), MTRR_E_OVERLAP);
    CHECK_EQ(mtrr_plan_wc(&s, 0x80000000u, 32u << 20, &p), MTRR_PLAN_SET);  /* (beside it: fine) */
    CHECK_EQ(p.reg, 1);
    bios_p3(&s);                                /* a mask with a hole: nothing risked */
    s.base[5] = 0x40000000u, s.mask[5] = 0xFBF000800ull;
    CHECK_EQ(mtrr_plan_wc(&s, 0xD0000000u, 32u << 20, &p), MTRR_E_OVERLAP);
    bios_p3(&s);
    for (i = 1; i < 8; i++)
        s.base[i] = (uint64_t)i << 28 | 6u, s.mask[i] = 0xFF0000800ull;
    /* (all in use, none over e0000000: 256 MB each, 0x10000000 apart) */
    CHECK_EQ(mtrr_plan_wc(&s, 0xE0000000u, 32u << 20, &p), MTRR_E_NOSPARE);
}

static void test_already(void)                  /* WCSET's range, then DOS-GL finding it */
{
    mtrr_state s;
    mtrr_plan p, q;
    bios_p3(&s);
    CHECK_EQ(mtrr_plan_wc(&s, 0xD0000000u, 64u << 20, &p), MTRR_PLAN_SET);
    s.base[p.reg] = p.base, s.mask[p.reg] = p.mask;
    CHECK_EQ(mtrr_plan_wc(&s, 0xD0000000u, 32u << 20, &q), MTRR_PLAN_ALREADY);
    CHECK_EQ(q.reg, p.reg);
    CHECK_EQ(mtrr_plan_wc(&s, 0xD0000000u, 64u << 20, &q), MTRR_PLAN_ALREADY);
    s.mask[p.reg] = 0xFFF000800ull;             /* (a smaller WC range: partly over it, so another type there) */
    CHECK_EQ(mtrr_plan_wc(&s, 0xD0000000u, 64u << 20, &q), MTRR_E_OVERLAP);
}

int unit_main(void)
{
    test_span();
    test_set();
    test_k8();
    test_refusals();
    test_already();
    return 0;
}
