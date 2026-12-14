/* kcache.h - the room of the NV30 and R300 back ends' kept copies (buffer objects' vertices kept in video memory: their
 * bc_ and fk_ caches) inside the one block of video memory each takes, copy by copy, apart from the back ends so the
 * host's unit test (test_kcache) needs no HAL headers. vram.c's heap is only asked for the block: textures and copies
 * don't fragment each other.
 *
 * A ring with holes, swept by a clock (2026-12-11; before, the block filled from its start and, once full, the CPU
 * waited for the card and every copy went: PilotIslands' flight, 3-4 MB of new copies a second over about 12 MB drawn,
 * dropped them all every 48 s or so, a hitch each). The hand goes round the block in address order and a new copy goes
 * at the hand. A copy in the way is freed if the card has finished the segment it was last drawn in (vram.h's: a
 * swap's, or a sync's) and it is dead (made again bigger: kc_kill) or hasn't been drawn since the hand last came by
 * (the clock's second chance: the least recently drawn go first); otherwise the hand passes it, and the room before
 * it stays free for a smaller copy on a later lap (a hole). A copy of a buffer that changed is simply never drawn
 * again: the hand frees it on its next lap. A lap without room: the hand frees any copy the card has finished with; a
 * second: it waits for the card (kcache.wait: counted, drops) and frees what it needs, not everything. The slots'
 * limit likewise: the next copy the hand can free gives its slot. A hit costs a store (kc_drawn). */
#ifndef DGL_KCACHE_H
#define DGL_KCACHE_H
#include <stdint.h>
#include "vram.h"

enum { KC_FREE, KC_LIVE, KC_DEAD };

typedef struct {
    uint32_t off, bytes;        /* its room in the block */
    uint32_t seg;               /* the segment it was last drawn in (kc_drawn) */
    uint32_t pass;              /* the segment the hand last passed it in, or it was made in */
    int prev, next;             /* the copies in address order (-1: none); a free slot's next: the next free one */
    int state;                  /* KC_FREE, KC_LIVE, KC_DEAD */
    int spare;                  /* (32 bytes a slot: an index a shift) */
} kc_slot;

typedef struct {
    kc_slot *s;                 /* nslots of them (the back end's entries are indexed alike) */
    int nslots, count, free1;   /* copies held (dead ones too); the first free slot, -1 none */
    int first, last;            /* the copies in address order, -1 none */
    int at;                     /* the first copy at or past the hand, -1 none */
    uint32_t base, end;         /* the block: [base, end) */
    uint32_t hand;              /* where the next copy goes */
    uint32_t fin;               /* the segments up to this one finished by the card (dgl_vram_seg_done, or a wait) */
    uint32_t used;              /* bytes held by copies, dead ones too */
    unsigned long evicted;      /* live copies freed by the hand (not drawn lately, or a lap without room) */
    unsigned long freed;        /* dead ones freed */
    unsigned long drops;        /* waits for the card: nothing could be freed without one */
    void (*gone)(int slot);     /* a copy freed: out of the back end's lookup (before its slot is reused) */
    int (*wait)(void);          /* the card past everything queued: 0, or -1 (then no room) */
} kcache;

/* The block's size for a textures' heap of heap bytes: the largest of 64, 32, 16, 8 or 4 MB within a third of it (a
 * 256 MB card's heap is just under 256: 64 MB); DGL_TNL_VBO_MB=n at most n MB (4 to 64: the clock's work in a short
 * run, conform t82) */
uint32_t kc_want(uint32_t heap);
/* The block [base, base + bytes) with nslots slots (malloc: -1 none, the cache then empty and unusable); again for
 * a new block. kc_clear: every copy forgotten (no gone calls: the back end clears its lookup with it). */
int  kc_init(kcache *c, uint32_t base, uint32_t bytes, int nslots);
void kc_clear(kcache *c);
/* Room for a copy of bytes (rounded up to 64): its slot, its offset in *off, stamped drawn in the open segment; -1
 * none (bigger than the block, or the wait failed). Frees copies as above, each through c->gone. */
int  kc_alloc(kcache *c, uint32_t bytes, uint32_t *off);
/* A live copy dead (made again, bigger): freed when the hand comes by once the card has finished with it */
#define kc_kill(c, slot) ((c)->s[slot].state = KC_DEAD)
/* Drawn now (a hit): not reused until the card has finished the open segment */
#define kc_drawn(c, slot) ((c)->s[slot].seg = dgl_vram_seg)

#endif
