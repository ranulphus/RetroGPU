/* test_vram.c - the texture heap: alignment, first fit, coalescing, retired
 * blocks, and a randomised alloc/free sequence that must never overlap or leak. */
#include "unit.h"
#include "../../src/gl/gl_tex.h"
#include "../../src/backend/mga/vram.h"
#include <stdlib.h>
#include <string.h>

void unit_run(void)
{
    uint32_t a, b, c, offs[400], sizes[400];
    int live[400] = { 0 }, i, j, k;
    dgl_vram_init(1000, 1000 + 4096);
    CHECK(dgl_vram_alloc(100, &a) == 0 && a == 1024);          /* start aligned up to 32 */
    CHECK(dgl_vram_alloc(1, &b) == 0 && b == a + 128);         /* 100 -> 128 */
    CHECK(dgl_vram_alloc(4096, &c) == -1);                     /* too big */
    dgl_vram_free(a);
    CHECK(dgl_vram_alloc(64, &c) == 0 && c == a);              /* first fit reuses the hole */
    dgl_vram_free(c);
    dgl_vram_free(b);
    CHECK(dgl_vram_blocks() == 1 && dgl_vram_used() == 0);      /* fully coalesced */
    /* A retired block stays allocated until the engine has synced. */
    CHECK(dgl_vram_alloc(4000, &a) == 0);
    CHECK(dgl_vram_retire(a) == 0 && dgl_vram_retired() == 1);
    CHECK(dgl_vram_alloc(4000, &b) == -1);                     /* still held */
    dgl_vram_sync_done();
    CHECK(dgl_vram_retired() == 0 && dgl_vram_alloc(4000, &b) == 0 && b == a);
    dgl_vram_free(b);
    /* Segments (swaps that don't wait for the card): a block retired in a segment comes back once the card has
     * finished that segment, not before; later segments' blocks stay. */
    {
        uint32_t s1, s2, x, y;
        dgl_vram_init(0, 3 * 4096);
        CHECK(dgl_vram_alloc(4096, &x) == 0 && dgl_vram_alloc(4096, &y) == 0);
        CHECK(dgl_vram_retire(x) == 0);
        s1 = dgl_vram_close_seg();              /* frame 1's swap */
        CHECK(dgl_vram_retire(y) == 0);
        s2 = dgl_vram_close_seg();              /* frame 2's swap */
        CHECK(s2 == s1 + 1 && dgl_vram_retired() == 2);
        dgl_vram_reap(s1 - 1);                  /* nothing finished yet */
        CHECK(dgl_vram_retired() == 2);
        dgl_vram_reap(s1);                      /* frame 1 done: x back, y still held */
        CHECK(dgl_vram_retired() == 1 && dgl_vram_alloc(4096, &a) == 0 && a == x);
        dgl_vram_reap(s1);                      /* (no change: the same again) */
        CHECK(dgl_vram_retired() == 1);
        dgl_vram_reap(s2);
        CHECK(dgl_vram_retired() == 0);
        CHECK(dgl_vram_retire(a) == 0);         /* the open segment's, reaped by a sync */
        dgl_vram_reap(s2);
        CHECK(dgl_vram_retired() == 1);
        dgl_vram_sync_done();
        CHECK(dgl_vram_retired() == 0 && (int32_t)(dgl_vram_seg - dgl_vram_seg_done) == 1);
    }
    /* Random churn. */
    srand(7);
    dgl_vram_init(0, 1u << 20);
    for (k = 0; k < 20000; k++) {
        i = rand() % 400;
        if (live[i]) {
            dgl_vram_free(offs[i]);
            live[i] = 0;
        } else {
            sizes[i] = 32 + (uint32_t)(rand() % 8192);
            if (dgl_vram_alloc(sizes[i], &offs[i]) == 0) {
                live[i] = 1;
                CHECK(offs[i] % 32 == 0 && offs[i] + sizes[i] <= (1u << 20));
                for (j = 0; j < 400; j++)
                    if (j != i && live[j])
                        CHECK(offs[i] + sizes[i] <= offs[j] || offs[j] + sizes[j] <= offs[i]);
            }
        }
    }
    for (i = 0; i < 400; i++)
        if (live[i])
            dgl_vram_free(offs[i]);
    CHECK(dgl_vram_blocks() == 1 && dgl_vram_used() == 0);
    /* Two regions (the SiS 6326's low 4 MB's rest below its upper 4 MB): nothing in the gap, ever; the regions'
     * free space never merged across it; churn in both never overlaps, never leaks. */
    {
        const uint32_t lo = 0x1C2000u, lo_end = 0x3E0000u, hi = 0x400000u, hi_end = 0x800000u;
        uint32_t x, y;
        dgl_vram_init2(lo, lo_end, hi, hi_end);
        CHECK(dgl_vram_blocks() == 3 && dgl_vram_used() == 0);
        CHECK(dgl_vram_largest_free() == hi_end - hi);
        CHECK(dgl_vram_alloc(lo_end - lo, &x) == 0 && x == lo);             /* the low region whole */
        CHECK(dgl_vram_alloc(hi_end - hi, &y) == 0 && y == hi);             /* the upper whole */
        CHECK(dgl_vram_alloc(32, &a) == -1);                                 /* the gap is no one's */
        dgl_vram_free(x);
        dgl_vram_free(y);
        CHECK(dgl_vram_blocks() == 3 && dgl_vram_used() == 0);              /* not merged across the gap */
        CHECK(dgl_vram_alloc((lo_end - lo) + 32u, &x) == 0 && x == hi);     /* too big for the low one */
        dgl_vram_free(x);
        dgl_vram_init2(lo, hi, hi, hi_end);                                  /* (touching: one block) */
        CHECK(dgl_vram_blocks() == 2 && dgl_vram_alloc(hi_end - lo, &x) == -1);
        dgl_vram_init2(lo, lo, hi, hi_end);                                  /* (an empty first region) */
        CHECK(dgl_vram_blocks() == 1 && dgl_vram_alloc(hi_end - hi, &x) == 0 && x == hi);
        srand(11);
        memset(live, 0, sizeof live);
        dgl_vram_init2(lo, lo_end, hi, hi_end);
        for (k = 0; k < 20000; k++) {
            i = rand() % 400;
            if (live[i]) {
                dgl_vram_free(offs[i]);
                live[i] = 0;
            } else {
                sizes[i] = 32 + (uint32_t)(rand() % 65536);
                if (dgl_vram_alloc(sizes[i], &offs[i]) == 0) {
                    live[i] = 1;
                    CHECK((offs[i] >= lo && offs[i] + sizes[i] <= lo_end) || (offs[i] >= hi && offs[i] + sizes[i] <= hi_end));
                    for (j = 0; j < 400; j++)
                        if (j != i && live[j])
                            CHECK(offs[i] + sizes[i] <= offs[j] || offs[j] + sizes[j] <= offs[i]);
                }
            }
        }
        for (i = 0; i < 400; i++)
            if (live[i])
                dgl_vram_free(offs[i]);
        CHECK(dgl_vram_blocks() == 3 && dgl_vram_used() == 0);
    }
}
