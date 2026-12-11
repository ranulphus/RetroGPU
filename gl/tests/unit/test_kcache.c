/* test_kcache.c - the kept copies' room (kcache.c): copies placed in address order, a copy the card may still read
 * never reused, the clock's second chance keeping what is drawn, the slots' limit, waits for the card only when
 * nothing can go without one, and churn far beyond the block reaching a steady state with no drops. The card is
 * simulated: frames close segments, and it finishes them LAG swaps later (vram.c's dgl_vram_reap). */
#include "unit.h"
#include "../../src/backend/mga/kcache.h"
#include <stdlib.h>
#include <string.h>

#define MAXS 4096

static kcache kc;
static uint32_t card_done;              /* the last segment the simulated card has finished */
static uint32_t queued[64];             /* segments closed, not yet finished */
static int nqueued, lag = 2;
static int gone_n, gone_unfinished, waits, wait_fails;
static int owner[MAXS];                 /* the test's chunk a slot holds, -1 none */

static void on_gone(int slot)
{
    gone_n++;
    if ((int32_t)(kc.s[slot].seg - card_done) > 0)
        gone_unfinished++;              /* (freed while a frame the card hasn't finished may read it) */
    owner[slot] = -1;
}

static int on_wait(void)
{
    waits++;
    if (wait_fails)
        return -1;
    card_done = dgl_vram_seg;           /* (everything queued: the open segment's draws too) */
    nqueued = 0;
    return 0;
}

/* A swap: the open segment closed; the card finishes the frame LAG swaps before */
static void frame(void)
{
    queued[nqueued++] = dgl_vram_close_seg();
    while (nqueued > lag) {
        if ((int32_t)(queued[0] - card_done) > 0)
            card_done = queued[0];
        dgl_vram_reap(queued[0]);
        memmove(queued, queued + 1, (size_t)--nqueued * sizeof *queued);
    }
}

/* The card idle (a sync): everything finished */
static void sync_all(void)
{
    dgl_vram_sync_done();
    card_done = dgl_vram_seg_done;
    nqueued = 0;
}

static void start(uint32_t base, uint32_t bytes, int nslots)
{
    int i;
    sync_all();
    CHECK(kc_init(&kc, base, bytes, nslots) == 0);
    kc.gone = on_gone, kc.wait = on_wait;
    kc.evicted = kc.freed = kc.drops = 0;
    gone_n = gone_unfinished = waits = wait_fails = 0;
    for (i = 0; i < MAXS; i++)
        owner[i] = -1;
}

/* Every invariant: the address order sorted and in the block, no overlaps, the counts and bytes, the free slots, the
 * hand's copy (the first at or past it, none before it reaching past it) */
static int consistent(void)
{
    int i, n = 0, prev = -1, nfree = 0, at = -1;
    uint32_t used = 0;
    for (i = kc.first; i >= 0; i = kc.s[i].next) {
        const kc_slot *x = &kc.s[i];
        if (x->state == KC_FREE || x->prev != prev || x->off < kc.base || x->bytes == 0 || x->off + x->bytes > kc.end ||
            (x->off & 63u) || (x->bytes & 63u) || ++n > kc.nslots)
            return 0;
        if (prev >= 0 && kc.s[prev].off + kc.s[prev].bytes > x->off)
            return 0;
        if (x->off < kc.hand && x->off + x->bytes > kc.hand)
            return 0;
        if (at < 0 && x->off >= kc.hand)
            at = i;
        used += x->bytes;
        prev = i;
    }
    if (kc.last != prev || n != kc.count || used != kc.used || at != kc.at || kc.hand < kc.base || kc.hand > kc.end)
        return 0;
    for (i = kc.free1; i >= 0 && nfree <= kc.nslots; i = kc.s[i].next, nfree++)
        if (kc.s[i].state != KC_FREE)
            return 0;
    return nfree == kc.nslots - kc.count;
}

static int alloc(uint32_t bytes, int who, uint32_t *off)
{
    uint32_t o = 0;
    const int s = kc_alloc(&kc, bytes, &o);
    if (s >= 0) {
        CHECK(owner[s] == -1);
        owner[s] = who;
    }
    if (off)
        *off = o;
    return s;
}

/* Placement: in address order from the block's start, rounded to 64; too big refused */
static void test_place(void)
{
    uint32_t a, b, c;
    int sa, sb;
    start(0x10000, 0x10000, 16);
    sa = alloc(100, 1, &a);
    sb = alloc(64, 2, &b);
    CHECK(sa >= 0 && sb >= 0 && sa != sb && a == 0x10000 && b == a + 128);
    CHECK(kc.used == 192 && kc.count == 2 && consistent());
    CHECK(kc_alloc(&kc, 0x10001, &c) == -1 && kc_alloc(&kc, 0, &c) == -1);
    CHECK(alloc(0x10000 - 192, 3, &c) >= 0 && c == b + 64 && kc.used == 0x10000 && consistent());
    CHECK(waits == 0 && gone_n == 0);
}

/* A copy drawn in a frame the card hasn't finished is never reused: with nothing else, the CPU waits (a drop) and
 * frees only what the new copy needs; a failed wait frees nothing */
static void test_unfinished(void)
{
    uint32_t o[4], n;
    int s[4], i, sn;
    start(0, 4u << 12, 64);
    for (i = 0; i < 4; i++)
        s[i] = alloc(1u << 12, 10 + i, &o[i]);
    frame();                            /* (made in frame 1: unfinished, lag 2) */
    for (i = 0; i < 4; i++)
        kc_drawn(&kc, s[i]);
    wait_fails = 1;
    CHECK(kc_alloc(&kc, 1u << 12, &n) == -1 && waits == 1 && gone_n == 0 && kc.count == 4 && consistent());
    wait_fails = 0;
    sn = alloc(1u << 12, 20, &n);
    CHECK(sn >= 0 && waits == 2 && kc.drops == 1 && gone_n == 1 && gone_unfinished == 0 && kc.count == 4);
    CHECK(n == o[0] && owner[s[1]] == 11 && owner[s[2]] == 12 && owner[s[3]] == 13 && consistent());
    /* Finished frames free without a wait: the copy that wasn't drawn again goes first */
    frame();
    for (i = 2; i < 4; i++)
        kc_drawn(&kc, s[i]);
    kc_drawn(&kc, sn);
    frame(), frame(), frame();          /* (all of that finished) */
    CHECK(alloc(1u << 12, 21, &n) >= 0 && n == o[1] && waits == 2 && owner[s[1]] == 21 && consistent());
    CHECK(gone_unfinished == 0);
}

/* The clock's second chance: a copy drawn since the hand last passed is kept, the others freed; a dead copy (made
 * again bigger) goes at the hand's first pass once finished */
static void test_second_chance(void)
{
    uint32_t o[8], n;
    int s[8], i;
    start(0, 8u << 12, 64);
    for (i = 0; i < 8; i++)
        s[i] = alloc(1u << 12, 30 + i, &o[i]);
    frame();
    kc_drawn(&kc, s[0]), kc_drawn(&kc, s[2]);      /* (drawn again: 0 and 2) */
    kc_kill(&kc, s[1]);                             /* (1 dead) */
    frame(), frame(), frame();
    CHECK(alloc(2u << 12, 40, &n) >= 0);            /* (0 kept, its chance taken; 1 dead; 2 kept; 3, 4 not drawn) */
    CHECK(owner[s[0]] == 30 && owner[s[1]] != 31 && owner[s[2]] == 32 && owner[s[3]] != 33 && owner[s[4]] != 34);
    CHECK(n == o[3] && kc.freed == 1 && kc.evicted == 2 && waits == 0 && consistent());
    CHECK(alloc(1u << 12, 41, &n) >= 0 && n == o[5] && owner[s[5]] == 41 && owner[s[6]] == 36);
    CHECK(alloc(1u << 12, 42, &n) >= 0 && n == o[6] && alloc(1u << 12, 43, &n) >= 0 && n == o[7]);
    /* (round again: 0 not drawn since its chance, freed; then 1's hole, before 2) */
    CHECK(alloc(1u << 12, 44, &n) >= 0 && n == o[0] && owner[s[0]] == 44 && owner[s[2]] == 32);
    CHECK(alloc(1u << 12, 45, &n) >= 0 && n == o[1] && owner[s[2]] == 32 && consistent());
    CHECK(gone_unfinished == 0);
}

/* The slots' limit: a copy freed for its slot though the block has room; none waited for while one can go */
static void test_slots(void)
{
    uint32_t n;
    int i, s[8];
    start(0, 1u << 20, 8);
    for (i = 0; i < 8; i++)
        CHECK((s[i] = alloc(64, 50 + i, NULL)) >= 0);
    frame(), frame(), frame();
    CHECK(alloc(64, 60, &n) >= 0 && kc.count == 8 && owner[s[0]] == 60 && waits == 0 && consistent());
    for (i = 1; i < 8; i++)
        kc_drawn(&kc, s[i]);
    kc_drawn(&kc, s[0]);
    CHECK(alloc(64, 61, &n) >= 0 && kc.count == 8 && waits == 1 && kc.drops == 1 && consistent());
    CHECK(gone_unfinished == 0);
}

/* A flight: a steady set of chunks drawn every frame, one rebuilt every frame (its old copy never drawn again), now
 * and then one made again bigger; the block goes round many times. No drops, no chunk of the set ever freed while
 * it is drawn every frame, the invariants every frame. */
static void test_churn(int nslots, uint32_t block, int set, uint32_t maxchunk, int frames, int lag_frames)
{
    static int slot_of[256];
    static uint32_t size_of[256];
    int f, c, made = 0, hot_gone = 0, bad = 0;
    start(0x100000, block, nslots);
    lag = lag_frames;
    srand(11);
    for (c = 0; c < set; c++)
        slot_of[c] = -1, size_of[c] = 1024u + (uint32_t)rand() % maxchunk;
    for (f = 0; f < frames; f++) {
        const int re = rand() % set;
        if (slot_of[re] >= 0) {         /* (rebuilt: a new copy, the old one simply never drawn again) */
            owner[slot_of[re]] = 1000 + re;
            slot_of[re] = -1;
            size_of[re] = 1024u + (uint32_t)rand() % maxchunk;
        }
        if (f % 7 == 0 && slot_of[(re + 1) % set] >= 0) {  /* (more vertices: made again bigger) */
            const int b = (re + 1) % set;
            kc_kill(&kc, slot_of[b]);
            owner[slot_of[b]] = 1000 + b;
            slot_of[b] = -1;
            size_of[b] += 256;
            if (size_of[b] > maxchunk)
                size_of[b] = 1024;
        }
        for (c = 0; c < set; c++) {
            if (slot_of[c] >= 0 && owner[slot_of[c]] != c)
                hot_gone++, slot_of[c] = -1;      /* (a copy drawn every frame freed: remade) */
            if (slot_of[c] < 0) {
                if ((slot_of[c] = alloc(size_of[c], c, NULL)) < 0)
                    bad++;
                made++;
            } else
                kc_drawn(&kc, slot_of[c]);
        }
        frame();
        if (!consistent())
            bad++;
    }
    CHECK(bad == 0 && kc.drops == 0 && waits == 0 && hot_gone == 0 && gone_unfinished == 0);
    CHECK(made > frames && kc.freed + kc.evicted > 0);
    lag = 2;
}

/* Random use: sizes up to a quarter of the block, hits, kills, frames finished at random lags, syncs; a wait failing
 * now and then. Never an unfinished copy freed, the invariants always. */
static void test_random(void)
{
    static int live[MAXS];
    int k, s, bad = 0;
    start(0x40000, 1u << 20, 96);
    srand(5);
    memset(live, 0, sizeof live);
    for (k = 0; k < 200000; k++) {
        const int r = rand() % 100;
        if (r < 40) {
            wait_fails = rand() % 8 == 0;
            s = alloc(1u + (uint32_t)rand() % ((1u << 20) / 4u), 1, NULL);
            wait_fails = 0;
            if (s >= 0)
                live[s] = 1;
        } else if (r < 80) {
            s = rand() % kc.nslots;
            if (kc.s[s].state != KC_FREE)
                kc_drawn(&kc, s);
        } else if (r < 85) {
            s = rand() % kc.nslots;
            if (kc.s[s].state == KC_LIVE)
                kc_kill(&kc, s);
        } else if (r < 99) {
            lag = rand() % 4;
            frame();
        } else
            sync_all();
        if ((k & 63) == 0 && !consistent())
            bad++;
    }
    CHECK(bad == 0 && consistent() && gone_unfinished == 0);
    lag = 2;
}

/* The block's size: within a third of the heap, 64 MB down to 4; DGL_TNL_VBO_MB at most */
static void test_want(void)
{
    unsetenv("DGL_TNL_VBO_MB");
    CHECK(kc_want(255u << 20) == 64u << 20 && kc_want(190u << 20) == 32u << 20 && kc_want(60u << 20) == 16u << 20);
    CHECK(kc_want(20u << 20) == 4u << 20 && kc_want(0) == 4u << 20);
    setenv("DGL_TNL_VBO_MB", "16", 1);
    CHECK(kc_want(255u << 20) == 16u << 20 && kc_want(30u << 20) == 8u << 20);
    setenv("DGL_TNL_VBO_MB", "5", 1);
    CHECK(kc_want(255u << 20) == 4u << 20);
    setenv("DGL_TNL_VBO_MB", "0", 1);
    CHECK(kc_want(255u << 20) == 64u << 20);
    unsetenv("DGL_TNL_VBO_MB");
}

void unit_run(void)
{
    dgl_vram_init(0, 0);
    test_want();
    test_place();
    test_unfinished();
    test_second_chance();
    test_slots();
    /* (PilotIslands' shape scaled down: 64 slots in a 1 MB block, a set of about a fifth of it, a chunk of the set
     * rebuilt every frame; then many small chunks against the slots; then two frames late and the block nearly full) */
    test_churn(64, 1u << 20, 12, 32u << 10, 20000, 2);
    test_churn(64, 1u << 20, 40, 2u << 10, 20000, 2);
    test_churn(256, 1u << 20, 24, 24u << 10, 20000, 3);
    test_random();
}
