/* kcache.c - the kept copies' room in their block: a ring with holes swept by a clock (kcache.h). Called at a copy
 * made, not at a hit: out of the hot text (gl/Makefile: -ffunction-sections). */
#include "kcache.h"
#include <stdlib.h>

#define GRAIN 64u                       /* (the copies' alignment: the streams' 64-byte steps, both back ends) */

/* Copies up to segment s finished by the card */
static int done(const kcache *c, uint32_t s) { return (int32_t)(s - c->fin) <= 0; }

/* Slot i's copy freed: out of the back end's lookup, out of the address order, its slot free */
static void drop(kcache *c, int i)
{
    kc_slot *x = &c->s[i];
    if (c->gone)
        c->gone(i);
    if (x->prev >= 0)
        c->s[x->prev].next = x->next;
    else
        c->first = x->next;
    if (x->next >= 0)
        c->s[x->next].prev = x->prev;
    else
        c->last = x->prev;
    if (c->at == i)
        c->at = x->next;
    c->used -= x->bytes;
    c->count--;
    x->state = KC_FREE;
    x->next = c->free1, c->free1 = i;
}

void kc_clear(kcache *c)
{
    int i;
    for (i = 0; i < c->nslots; i++)
        c->s[i].state = KC_FREE, c->s[i].next = i + 1 < c->nslots ? i + 1 : -1;
    c->free1 = c->nslots ? 0 : -1;
    c->count = 0, c->first = c->last = c->at = -1;
    c->hand = c->base, c->used = 0;
    c->fin = dgl_vram_seg_done;
}

int kc_init(kcache *c, uint32_t base, uint32_t bytes, int nslots)
{
    free(c->s);
    c->s = nslots > 0 ? (kc_slot *)malloc((size_t)nslots * sizeof *c->s) : NULL;
    c->nslots = c->s ? nslots : 0;
    c->base = base, c->end = c->s ? base + (bytes & ~(GRAIN - 1u)) : base;
    kc_clear(c);
    return c->s ? 0 : -1;
}

uint32_t kc_want(uint32_t heap)
{
    const char *e = getenv("DGL_TNL_VBO_MB");
    const int n = e ? atoi(e) : 0;
    const uint32_t cap = n > 0 && n < 64 ? (uint32_t)n << 20 : 64u << 20;
    uint32_t want = 64u << 20;
    while (want > (4u << 20) && (want > heap / 3u || want > cap))
        want >>= 1;
    return want;
}

int kc_alloc(kcache *c, uint32_t bytes, uint32_t *off)
{
    const uint32_t size = c->end - c->base;
    uint32_t moved = 0, step;
    int phase = 0, r, i;                /* (phase 0: the clock's second chances; 1: any copy finished; 2: waited) */
    bytes = (bytes + GRAIN - 1u) & ~(GRAIN - 1u);
    if (!c->nslots || !bytes || bytes > size)
        return -1;
    if ((int32_t)(dgl_vram_seg_done - c->fin) > 0)
        c->fin = dgl_vram_seg_done;
    for (;;) {
        r = c->at;
        if (c->end - c->hand >= bytes && (r < 0 || c->s[r].off - c->hand >= bytes) && c->free1 >= 0)
            break;                      /* (room at the hand, and a slot) */
        if (r < 0) {                    /* (nothing ahead: round to the start) */
            step = c->end - c->hand;
            c->hand = c->base, c->at = c->first;
        } else {                        /* (a copy in the way, or a slot wanted: the next copy) */
            kc_slot *x = &c->s[r];
            if (done(c, x->seg) && (x->state == KC_DEAD || phase || (int32_t)(x->seg - x->pass) <= 0)) {
                if (x->state == KC_DEAD)
                    c->freed++;
                else
                    c->evicted++;
                drop(c, r);             /* (the hand stays: c->at is the next copy) */
                continue;
            }
            if (x->state == KC_LIVE)
                x->pass = dgl_vram_seg; /* (drawn since the hand last came by: kept, its second chance taken) */
            step = x->off + x->bytes - c->hand;
            c->hand = x->off + x->bytes, c->at = x->next;
        }
        if ((moved += step) >= size) {  /* (a lap) */
            moved = 0;
            if (phase == 0)
                phase = 1;
            else if (phase == 1) {      /* (every copy drawn in a frame the card hasn't finished: wait for it) */
                if (!c->wait || c->wait() != 0)
                    return -1;
                c->fin = dgl_vram_close_seg();
                c->drops++;
                phase = 2;
            } else
                return -1;              /* (can't happen: after the wait every copy can go) */
        }
    }
    i = c->free1;
    c->free1 = c->s[i].next;
    c->s[i].off = c->hand, c->s[i].bytes = bytes;
    c->s[i].seg = c->s[i].pass = dgl_vram_seg;
    c->s[i].state = KC_LIVE;
    c->s[i].next = r;                   /* (before the copy at the hand, if any) */
    c->s[i].prev = r >= 0 ? c->s[r].prev : c->last;
    if (c->s[i].prev >= 0)
        c->s[c->s[i].prev].next = i;
    else
        c->first = i;
    if (r >= 0)
        c->s[r].prev = i;
    else
        c->last = i;
    c->hand += bytes;                   /* (c->at stays: the copy after the new one) */
    c->used += bytes;
    c->count++;
    *off = c->s[i].off;
    return i;
}
