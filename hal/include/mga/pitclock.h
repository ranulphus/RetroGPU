/* pitclock.h - the PC's timer (the 8254's channel 0) and the BIOS tick (0x46C) together as a clock of 0.84 us steps,
 * read only: the Open Watcom port's sys_time_us without a TSC (hal/port/ow_dos4g.c, Glide's OVL), and the reads its
 * TSC clock (mga/tscclock.h) measures against. Pure arithmetic on what the port read: tests/unit/test_pitclock.c fakes
 * the reads.
 *
 * A reading is the BIOS tick << 16 plus the counts since the timer's period began (IRQ 0's edge), uclock()'s units (a
 * tick 65536 counts, TSC_PIT_HZ a second). The timer is never written: DJGPP's uclock() sets channel 0 to mode 2 (rate
 * generator) on its first call, but Glide's OVL runs inside retail games, and a game's sound or music library often
 * sets the timer's rate and mode itself (and the BIOS's tick from its own handler, every Nth interrupt): a write would
 * end that. So the count is read as the BIOS, GLOS or the game left it:
 *   mode 2 (GLOS's own timer, and a GLOS machine's virtual one): down by 1 from the reload (0: 65536) once a period;
 *   mode 3 (the BIOS's square wave, 36h at boot): down by 2, twice a period, OUT high in the first half (IRQ 0 comes
 *   at its rising edge) and low in the second. Which half only the read-back command's status says (C2h: channel 0's
 *   status and count latched together; its OUT bit 7, its mode bits 3-1), so where the read-back works (every 8254
 *   since the AT, every chipset's and 86Box's) every reading takes it: four port accesses where uclock() takes three.
 *   GLOS's PITs ignore the read-back (kernel/vm/vpit.c, kernel/app/dev.c: "not the machine's"), and there the
 *   counter latch (00h) alone, as mode 2; a count even PIT_EVEN_RUN distinct readings running says mode 3 (counting by
 *   twos) after all, and is then taken as the first half's (a mode 3 count without its OUT: never ahead).
 * A reload other than 65536 (a game's faster timer) makes the count's period shorter than the tick's: readings then
 * stay between the tick's start and its next one, the BIOS tick's own resolution and no worse.
 *
 * Never back: IRQ 0 is late after the count wraps (a few microseconds; while interrupts are off, until they are on
 * again), and a reading in between is a tick behind (uclock()'s flaw, hal/port/djgpp.c: 3 or 4 times a minute of
 * reading in 86Box). Such a reading gives the last again (held; sys_time_backs counts the holds, sys_time_held says
 * one is on) until the clock passes it. A step back of more than PIT_JUMP (0x46C back to 0 at midnight, or DOS's time
 * set back) is no late IRQ 0: the clock goes on from where it was (pit_step). */
#ifndef MGA_PITCLOCK_H
#define MGA_PITCLOCK_H
#include "mga/types.h"

#define PIT_CMD_LATCH    0x00u      /* port 43h: channel 0's counter latch (the count, low byte then high, at 40h) */
#define PIT_CMD_READBACK 0xC2u      /* port 43h: read-back, channel 0's count and status latched (status, low, high) */
#define PIT_ST_OUT       0x80u      /* the status's bits: OUT, */
#define PIT_ST_NULL      0x40u      /* a count written and not yet loaded, */
#define PIT_ST_RW        0x30u      /* the access (3: low byte then high), */
#define PIT_ST_BCD       0x01u      /* counting in BCD (bits 3-1: the mode, 6 and 7 being 2 and 3) */
#define PIT_NO_STATUS    (-1)       /* a sample by the counter latch: no status */

#define PIT_EVEN_RUN     24u        /* distinct even counts running that say mode 3 where there is no status */
#define PIT_JUMP         (2ull << 16)   /* a step back further than this (two ticks) is 0x46C set back, not held */

/* How the port reads the timer. */
#define PIT_HOW_UNSET    0          /* (not yet: the first reading decides) */
#define PIT_HOW_READBACK 1          /* the read-back command: mode and OUT with every count */
#define PIT_HOW_LATCH    2          /* the counter latch: GLOS, or a read-back that gave no status we know */
#define PIT_HOW_BIOS     3          /* none: the BIOS tick alone (Glide's clock=bios: the clock as it was) */

/* What the port read: 0x46C (the same before and after the count: the port reads again until it is), the count, and
 * the status (PIT_NO_STATUS by the counter latch). */
typedef struct {
    uint32_t tick;
    uint16_t count;
    int status;
} pit_sample;

typedef struct {
    int how;                        /* PIT_HOW_ */
    uint64_t last;                  /* the last reading given (with `off`) */
    uint64_t off;                   /* added to every reading: the steps back of more than PIT_JUMP made good, in whole
                                       ticks */
    uint32_t backs;                 /* readings held (each hold once): sys_time_backs */
    int held;                       /* the last reading was held: sys_time_held */
    uint32_t even;                  /* distinct even counts running (PIT_HOW_LATCH) */
    uint16_t count;                 /* the last count (PIT_HOW_LATCH: distinct ones only count) */
    int mode;                       /* the last good status's mode (2 or 3; 0: none yet) */
    uint32_t bad;                   /* statuses that gave no count (null count, a mode other than 2 or 3) */
    uint32_t jumps;                 /* steps back of more than PIT_JUMP */
} pit_clock;

/* A read-back status the clock can use: counting low byte then high, in binary, mode 2 or 3, its count loaded. */
MGA_INLINE int pit_status_ok(unsigned st)
{
    return (st & (PIT_ST_NULL | PIT_ST_RW | PIT_ST_BCD)) == PIT_ST_RW && ((st >> 1) & 3u) >= 2u;
}

/* The counts since the period began from a latched count: by the status's mode and OUT, or without a status by
 * `mode3` (the port's guess: then the first half's, never ahead). -1: the status says the count is no use. */
MGA_INLINE int32_t pit_elapsed(uint16_t count, int status, int mode3)
{
    uint32_t e = (0x10000u - count) & 0xFFFFu;          /* (count 0 is 65536: the period's start) */
    if (status >= 0) {
        if (!pit_status_ok((unsigned)status))
            return -1;
        if ((((unsigned)status >> 1) & 3u) == 2u)
            return (int32_t)e;
        return (int32_t)((e >> 1) + ((unsigned)status & PIT_ST_OUT ? 0u : 0x8000u));
    }
    return (int32_t)(mode3 ? e >> 1 : e);
}

/* The guess without a status: a count even PIT_EVEN_RUN distinct readings running is mode 3's; an odd one mode 2's. */
MGA_INLINE int pit_guess_mode3(pit_clock *c, uint16_t count)
{
    if (count != c->count) {
        c->count = count;
        if (count & 1u)
            c->even = 0;
        else if (c->even < PIT_EVEN_RUN)
            c->even++;
    }
    return c->even >= PIT_EVEN_RUN;
}

/* A sample as a reading (BIOS tick << 16 plus the counts since the period began), not yet held: the tick's start where
 * the count is no use or isn't read (PIT_HOW_BIOS). */
MGA_INLINE uint64_t pit_raw(pit_clock *c, const pit_sample *s)
{
    int32_t e = 0;
    if (c->how != PIT_HOW_BIOS) {
        e = pit_elapsed(s->count, s->status, s->status < 0 && pit_guess_mode3(c, s->count));
        if (e < 0) {
            c->bad++;
            e = 0;
        } else if (s->status >= 0) {
            c->mode = (int)(((unsigned)s->status >> 1) & 3u);
        }
    }
    return ((uint64_t)s->tick << 16) + (uint32_t)e + c->off;
}

/* The reading given for `raw` (pit_raw's): never behind the last. Behind by PIT_JUMP or less, the last again (held);
 * by more, on from the last by whole ticks (`off`): the count keeps its place in the tick (the TSC's measure reads it
 * there), and over midnight the step is exactly the day's ticks; after DOS's time set back, under a tick ahead. */
MGA_INLINE uint64_t pit_step(pit_clock *c, uint64_t raw)
{
    if (raw < c->last) {
        uint64_t d;
        if (c->last - raw <= PIT_JUMP) {
            if (!c->held)
                c->backs++;
            c->held = 1;
            return c->last;
        }
        d = (c->last - raw + 0xFFFFu) & ~(uint64_t)0xFFFFu;
        c->off += d;
        c->jumps++;
        raw += d;
    }
    c->held = 0;
    c->last = raw;
    return raw;
}

/* The port's reads, the seam: PIT_READS(name, IN40, OUT43, TICK) defines name_sample(c, s), a sample read as `c->how`
 * says, and name_readback_ok(), whether the read-back gives statuses the clock knows, on the port's reads of port 40h
 * (IN40()), its writes to 43h (OUT43(v)) and its reads of 0x46C (TICK()): the Open Watcom port's inp, outp and memory,
 * tests/unit/test_pitclock.c's model of the chip.
 *   A sample: 0x46C, the latch (with the read-back, the status first) and the count's two bytes, 0x46C again; a tick
 *   between them (IRQ 0 counted mid-read: which side of it the count is can't be told), and all of it again.
 *   Interrupts are left as they are, as uclock() leaves them (under GLOS each CLI and STI would be a trap besides).
 *   The read-back's check: four of them, each status one the clock knows and all with the same control bits (5-0: how
 *   the timer was set, which doesn't change between them). Where the command is ignored the "statuses" are the count's
 *   bytes, low and high in turn, which never agree so (the low byte changes between them); and its three reads each
 *   toggle the count's byte order: twelve leave it as it was. */
#define PIT_READS(name, IN40, OUT43, TICK) \
static void name##_sample(const pit_clock *c, pit_sample *s) \
{ \
    unsigned lo, hi; \
    uint32_t t; \
    s->status = PIT_NO_STATUS; \
    s->count = 0; \
    if (c->how == PIT_HOW_BIOS) { \
        s->tick = TICK(); \
        return; \
    } \
    do { \
        t = TICK(); \
        if (c->how == PIT_HOW_READBACK) { \
            OUT43(PIT_CMD_READBACK); \
            s->status = (int)IN40(); \
        } else { \
            OUT43(PIT_CMD_LATCH); \
        } \
        lo = IN40(); \
        hi = IN40(); \
    } while (TICK() != t); \
    s->tick = t; \
    s->count = (uint16_t)(lo | hi << 8); \
} \
static int name##_readback_ok(void) \
{ \
    unsigned st, first = 0; \
    int i, ok = 1; \
    for (i = 0; i < 4; i++) { \
        OUT43(PIT_CMD_READBACK); \
        st = IN40(); \
        (void)IN40(); \
        (void)IN40(); \
        if (!i) \
            first = st & 0x3Fu; \
        ok &= pit_status_ok(st & ~PIT_ST_NULL) && (st & 0x3Fu) == first; \
    } \
    return ok; \
}

/* Readings to microseconds: u * 10^6 / TSC_PIT_HZ (1193180) by a multiplier at shift 32, rounded down (never above
 * mga/tscclock.h's tsc_uc_us, which divides: the TSC's clock starts from that, so its start is never behind this
 * clock's last reading), with no 64-bit division (Open Watcom's is a library loop: a 486 reads its clock often). */
#define PIT_US_MULT 3599597123u
MGA_INLINE uint32_t pit_to_us(uint64_t u)
{
    return (uint32_t)((u >> 32) * PIT_US_MULT + (((uint64_t)(uint32_t)u * PIT_US_MULT) >> 32));
}

#endif
