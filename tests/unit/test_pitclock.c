/* The PC timer's clock (mga/pitclock.h; the Open Watcom port's sys_time_us without a TSC) on a model of the chip: the
 * 8254's channel 0 in mode 2 or 3 at any reload, its counter latch and read-back (status, then the count's two bytes
 * through the one byte-order flip-flop; a chip that ignores the read-back, as GLOS's do), IRQ 0 taken late after each
 * period's start and not at all while interrupts are off (the 8259 holding one), the BIOS tick counted by it (every
 * Nth for a game's faster timer) and back to 0 at midnight. The port's own read sequence (PIT_READS) runs on it.
 *   The arithmetic: the elapsed counts by status (modes 2 and 3, OUT's halves, the statuses that give none), the
 *   parity guess, the scale to microseconds (never above mga/tscclock.h's, which divides; a day's counts).
 *   Readings in mode 3 by the read-back and mode 2 by either way: the time to the count, except while IRQ 0 is late,
 *   when the last reading is held (counted once a hold), never back; a tick changing mid-read (read again).
 *   Mode 3 without a status (GLOS's way where a program set mode 3): never ahead once guessed, within half a tick.
 *   The read-back's check on a chip that ignores it: refused, and the count's byte order as it was after it.
 *   Interrupts off for 200 ms: never back, never ahead; midnight: on from where it was; a game's 1 kHz timer: never
 *   back and within a tick of the BIOS tick's time; the BIOS tick alone (clock=bios).
 * Built 64-bit and 32-bit (DOS's arithmetic: 64-bit sums in 32-bit registers). */
#include "unit.h"
#include "mga/pitclock.h"
#include "mga/tscclock.h"
#include <stdlib.h>

/* ---- The model ---- */
static struct {
    uint64_t t;                 /* clocks (1193180 Hz) since the start */
    uint32_t reload;            /* 1..65536 */
    int mode;                   /* 2 or 3 */
    int readback;               /* the chip takes the read-back command */
    uint64_t late;              /* IRQ 0's lateness after the period's start, clocks */
    int ints;                   /* interrupts on */
    uint32_t chain;             /* the BIOS tick every chain-th IRQ 0 (1: the BIOS's own timer) */
    uint64_t next;              /* the next period whose IRQ 0 is not yet taken (its index) */
    int pending;                /* a period ended while interrupts were off: one IRQ 0 owed */
    uint32_t irqs, tick, tick0; /* IRQ 0s taken; 0x46C, and at the start (the truth's base: time 0 a period's start) */
    int st_latched, cnt_latched, hi_next;
    uint8_t st;
    uint16_t latch;
    uint64_t latch_t;           /* the time the count was latched (the reading's truth) */
    unsigned io;                /* clocks a port access takes */
} pc;

static void pc_reset(int mode, uint32_t reload, int readback, uint64_t late, uint32_t chain, uint32_t tick)
{
    memset(&pc, 0, sizeof pc);
    pc.mode = mode, pc.reload = reload, pc.readback = readback, pc.late = late, pc.chain = chain;
    pc.ints = 1, pc.next = 1, pc.tick = pc.tick0 = tick, pc.io = 1;
}

static void irq0(void)
{
    if (++pc.irqs % pc.chain == 0 && ++pc.tick >= TSC_DAY_TICKS)
        pc.tick = 0;            /* (the BIOS at midnight) */
}

static void settle(void)
{
    while (pc.next * pc.reload <= pc.t) {
        if (!pc.ints) {
            pc.pending = 1;     /* (the 8259's request: one, however many periods end) */
            pc.next++;
        } else if (pc.t >= pc.next * pc.reload + pc.late) {
            irq0();
            pc.next++;
            pc.pending = 0;
        } else {
            break;
        }
    }
    if (pc.ints && pc.pending) {
        irq0();
        pc.pending = 0;
    }
}

static void advance(uint64_t clocks)
{
    pc.t += clocks;
    settle();
}

static void ints(int on)
{
    pc.ints = on;
    settle();
}

static uint32_t pos(void) { return (uint32_t)(pc.t % pc.reload); }

static uint16_t count_now(void)
{
    uint32_t p = pos(), half = pc.reload / 2u;
    if (pc.mode == 2)
        return (uint16_t)(pc.reload - p);
    return (uint16_t)(pc.reload - 2u * (p < half ? p : p - half));
}

static int out_now(void) { return pc.mode == 2 ? pos() != pc.reload - 1u : pos() < pc.reload / 2u; }

static void out43(unsigned v)
{
    advance(pc.io);
    if (v == PIT_CMD_READBACK && !pc.readback)
        return;                 /* (GLOS's: "not the machine's") */
    if (v == PIT_CMD_READBACK && !pc.st_latched) {
        pc.st = (uint8_t)((out_now() ? 0x80u : 0u) | 0x30u | (unsigned)pc.mode << 1);
        pc.st_latched = 1;
    }
    if ((v == PIT_CMD_LATCH || v == PIT_CMD_READBACK) && !pc.cnt_latched) {
        pc.latch = count_now();
        pc.latch_t = pc.t;
        pc.cnt_latched = 1;
    }
}

static unsigned in40(void)
{
    unsigned v;
    advance(pc.io);
    if (pc.st_latched) {
        pc.st_latched = 0;
        return pc.st;
    }
    v = pc.cnt_latched ? pc.latch : count_now();
    v = pc.hi_next ? v >> 8 : v & 0xFFu;
    if (pc.hi_next)
        pc.cnt_latched = 0;
    pc.hi_next ^= 1;
    return v;
}

static uint32_t tick46c(void) { return pc.tick; }

#define T_IN40()   in40()
#define T_OUT43(v) out43(v)
#define T_TICK()   tick46c()
PIT_READS(t_pit, T_IN40, T_OUT43, T_TICK)

/* The clock's reading as the port takes it (pit_read: sample, raw, step). */
static uint64_t reading(pit_clock *c)
{
    pit_sample s;
    t_pit_sample(c, &s);
    return pit_step(c, pit_raw(c, &s));
}

/* ---- The arithmetic ---- */
static void test_elapsed(void)
{
    /* mode 2 (34h, its alias 3Ch): down by ones, 0 the period's start */
    CHECK_EQ(pit_elapsed(0, 0x34, 0), 0);
    CHECK_EQ(pit_elapsed(0xFFFF, 0x34, 0), 1);
    CHECK_EQ(pit_elapsed(1, 0xB4, 0), 0xFFFF);
    CHECK_EQ(pit_elapsed(0x8000, 0x3C, 0), 0x8000);
    /* mode 3 (36h, 3Eh): by twos, OUT high the first half, low the second */
    CHECK_EQ(pit_elapsed(0, 0xB6, 0), 0);
    CHECK_EQ(pit_elapsed(0xFFFE, 0xB6, 0), 1);
    CHECK_EQ(pit_elapsed(2, 0xB6, 0), 0x7FFF);
    CHECK_EQ(pit_elapsed(0, 0x36, 0), 0x8000);
    CHECK_EQ(pit_elapsed(2, 0x3E, 0), 0xFFFF);
    /* statuses that give no count: null count, BCD, one byte only, modes 0, 1, 4, 5 */
    CHECK_EQ(pit_elapsed(100, 0x76, 0), -1);
    CHECK_EQ(pit_elapsed(100, 0x37, 0), -1);
    CHECK_EQ(pit_elapsed(100, 0x16, 0), -1);
    CHECK_EQ(pit_elapsed(100, 0x26, 0), -1);
    CHECK_EQ(pit_elapsed(100, 0x30, 0), -1);
    CHECK_EQ(pit_elapsed(100, 0x32, 0), -1);
    CHECK_EQ(pit_elapsed(100, 0x38, 0), -1);
    CHECK_EQ(pit_elapsed(100, 0x3A, 0), -1);
    /* without a status: mode 2, or the guess's mode 3 (the first half's) */
    CHECK_EQ(pit_elapsed(0xFFFF, PIT_NO_STATUS, 0), 1);
    CHECK_EQ(pit_elapsed(2, PIT_NO_STATUS, 1), 0x7FFF);
}

static void test_guess(void)
{
    pit_clock c;
    uint16_t v;
    int i, said = 0;
    memset(&c, 0, sizeof c);
    for (v = 1000, i = 0; i < 100; i++, v = (uint16_t)(v - 2))
        said |= pit_guess_mode3(&c, v) && i < (int)PIT_EVEN_RUN - 1;
    CHECK(!said);
    CHECK(pit_guess_mode3(&c, v));
    CHECK(pit_guess_mode3(&c, v));              /* (the same count again: no change) */
    CHECK(!pit_guess_mode3(&c, (uint16_t)(v - 3)));  /* (an odd one: mode 2) */
    /* the same even count over and over (a virtual timer between its ticks) is one */
    memset(&c, 0, sizeof c);
    for (i = 0; i < 1000; i++)
        CHECK(!pit_guess_mode3(&c, 4000));
}

static void test_us(void)
{
    static const uint64_t us[] = { 0, 1, 65535, 65536, 1193180, 0xFFFFFFFFull, 0x100000000ull, 123456789012ull,
                                   (uint64_t)TSC_DAY_TICKS << 16, ((uint64_t)TSC_DAY_TICKS << 16) + 65535u };
    size_t i;
    uint64_t u, last = 0;
    for (i = 0; i < MGA_ARRAY_LEN(us); i++) {
        uint64_t exact = us[i] * 1000000ull / TSC_PIT_HZ;
        CHECK(pit_to_us(us[i]) <= tsc_uc_us(us[i]));
        CHECK((uint32_t)(tsc_uc_us(us[i]) - pit_to_us(us[i])) <= 20u);
        CHECK(pit_to_us(us[i]) == (uint32_t)exact || (uint32_t)(exact - pit_to_us(us[i])) <= 20u);
    }
    for (u = 0xFFFFF000ull; u < 0x100001000ull; u += 3) {   /* (never back across the 32-bit halves) */
        uint32_t v = pit_to_us(u);
        CHECK(v >= last);
        last = v;
    }
}

/* ---- Readings on the model ---- */

/* `n` readings about `gap` clocks apart, and 3 apart from 30 before every wrap to 40 after it (IRQ 0's lateness), each
 * against the truth (the time the count was latched, as counts plus the start's tick): never back, never ahead, the
 * time to the count except in IRQ 0's lateness after a wrap, where the last reading is held. */
static void run_exact(const char *what, pit_clock *c, int n, uint64_t gap, uint32_t *backs)
{
    uint64_t base = (uint64_t)pc.tick0 << 16, u, last = 0, truth, step;
    int i, back = 0, ahead = 0, off = 0;
    for (i = 0; i < n; i++) {
        uint32_t p = pos(), left = pc.reload - p;
        step = gap + (uint64_t)(i % 5);         /* (irregular: a count's parity isn't fixed) */
        if (left <= 30u || p < 40u)
            step = 3;
        else if (step > left - 30u)
            step = left - 30u;
        advance(step);
        u = reading(c);
        truth = pc.latch_t + base;
        back += u < last;
        ahead += u > truth;
        if (!c->held ? u != truth : u != last || pc.latch_t % pc.reload >= pc.late + 8u)
            off++;
        last = u;
    }
    if (back || ahead || off)
        fprintf(stderr, "%s: %d back, %d ahead, %d off of %d\n", what, back, ahead, off, n);
    CHECK(!back && !ahead && !off);
    *backs = c->backs;
}

static void test_modes(void)
{
    pit_clock c;
    uint32_t backs;
    /* plain DOS: the BIOS's mode 3, read back; IRQ 0 20 clocks late */
    pc_reset(3, 65536, 1, 20, 1, 1000);
    memset(&c, 0, sizeof c);
    CHECK(t_pit_readback_ok());
    c.how = PIT_HOW_READBACK;
    run_exact("mode 3", &c, 200000, 997, &backs);
    CHECK(backs > 10);                          /* (readings in IRQ 0's lateness: held, each once) */
    CHECK_EQ(c.mode, 3);
    CHECK_EQ(c.bad, 0);
    /* mode 2 read back, and by the latch alone (GLOS's) */
    pc_reset(2, 65536, 1, 20, 1, 50);
    memset(&c, 0, sizeof c);
    c.how = PIT_HOW_READBACK;
    run_exact("mode 2", &c, 100000, 1231, &backs);
    CHECK(backs > 5);
    CHECK_EQ(c.mode, 2);
    pc_reset(2, 65536, 0, 8, 1, 50);
    memset(&c, 0, sizeof c);
    CHECK(!t_pit_readback_ok());
    c.how = PIT_HOW_LATCH;
    run_exact("mode 2 latch", &c, 100000, 1231, &backs);
    CHECK_EQ(c.mode, 0);
    /* GLOS's own timer, 65535 counts: within a count a tick of the 65536 the clock takes */
    pc_reset(2, 65535, 0, 0, 1, 7);
    memset(&c, 0, sizeof c);
    c.how = PIT_HOW_LATCH;
    {
        uint64_t u, last = 0;
        int i, back = 0;
        for (i = 0; i < 100000; i++) {
            advance(997u + (uint64_t)(i % 3));
            u = reading(&c);
            back += u < last;
            last = u;
        }
        CHECK(!back);
        CHECK_EQ(c.backs, 0);
    }
}

/* A tick changing in the middle of a reading: the reads again, and the count and the tick agree. */
static void test_mid_read(void)
{
    pit_clock c;
    int i, wrong = 0, again = 0;
    pc_reset(3, 65536, 1, 0, 1, 10);
    pc.io = 5;
    memset(&c, 0, sizeof c);
    c.how = PIT_HOW_READBACK;
    for (i = 0; i < 2000; i++) {
        pit_sample s;
        uint64_t k = (pc.t / 65536u + 1u) * 65536u, truth;
        uint32_t tick0;
        pc.t = k - (uint64_t)(i % 12);          /* (just before the wrap: the tick moves during the reads) */
        settle();
        tick0 = pc.tick;
        t_pit_sample(&c, &s);
        truth = pc.latch_t + (((uint64_t)10 << 16));
        again += s.tick != tick0;
        wrong += ((uint64_t)s.tick << 16) + (uint64_t)pit_elapsed(s.count, s.status, 0) != truth;
    }
    CHECK(again > 0);
    CHECK_EQ(wrong, 0);
}

/* Mode 3 without a status (a program set mode 3 under GLOS): once guessed, never ahead, within half a tick. */
static void test_mode3_latch(void)
{
    pit_clock c;
    uint64_t base, u, last = 0, truth;
    int i, back = 0, ahead = 0, far = 0;
    pc_reset(3, 65536, 0, 0, 1, 300);
    memset(&c, 0, sizeof c);
    c.how = PIT_HOW_LATCH;
    base = (uint64_t)pc.tick0 << 16;
    for (i = 0; i < (int)PIT_EVEN_RUN; i++) {
        advance(3);
        (void)reading(&c);
    }
    for (i = 0; i < 100000; i++) {
        advance(1009);
        u = reading(&c);
        truth = pc.latch_t + base;
        back += u < last;
        ahead += u > truth;
        far += truth - u > 0x8000u;
        last = u;
    }
    CHECK(c.even >= PIT_EVEN_RUN);
    CHECK(!back && !ahead && !far);
}

/* The read-back check on a chip that ignores the command: refused, and a latched count read after it is the count. */
static void test_readback_ignored(void)
{
    pit_clock c;
    pit_sample s;
    int i, wrong = 0;
    for (i = 0; i < 50; i++) {
        pc_reset(2, 65536, 0, 0, 1, 0);
        advance((uint64_t)i * 7919u + 13u);
        CHECK(!t_pit_readback_ok());
        memset(&c, 0, sizeof c);
        c.how = PIT_HOW_LATCH;
        t_pit_sample(&c, &s);
        wrong += s.count != (uint16_t)(65536u - (uint32_t)(pc.latch_t % 65536u));
    }
    CHECK_EQ(wrong, 0);
}

/* Interrupts off for 200 ms (3.6 ticks: IRQ 0 owed once, the rest lost): never back, never ahead; after, on. */
static void test_ints_off(void)
{
    pit_clock c;
    uint64_t base, u, last = 0, truth;
    int i, back = 0, ahead = 0;
    uint32_t moved = 0;
    pc_reset(3, 65536, 1, 20, 1, 77);
    memset(&c, 0, sizeof c);
    c.how = PIT_HOW_READBACK;
    base = (uint64_t)pc.tick0 << 16;
    advance(30000);
    ints(0);
    for (i = 0; i < 2000; i++) {
        advance(119);
        u = reading(&c);
        truth = pc.latch_t + base;
        back += u < last;
        ahead += u > truth;
        moved += u != last;
        last = u;
    }
    CHECK(c.held);                              /* (standing still: sys_delay_us's way out) */
    ints(1);
    for (i = 0; i < 20000; i++) {
        advance(1013);
        u = reading(&c);
        truth = pc.latch_t + base;
        back += u < last;
        ahead += u > truth;
        last = u;
    }
    CHECK(!back && !ahead);
    CHECK(moved > 100);                         /* (it ran until the count wrapped) */
}

/* Midnight: 0x46C back to 0. The clock goes on, its steps the time's across it too (a day's ticks added). DOS's time set
 * back an hour: on, under a tick ahead of its last reading. */
static void test_midnight(void)
{
    pit_clock c;
    uint64_t u, last = 0, t_last = 0;
    int i, back = 0, wrong = 0;
    pc_reset(3, 65536, 1, 0, 1, TSC_DAY_TICKS - 5u);
    memset(&c, 0, sizeof c);
    c.how = PIT_HOW_READBACK;
    for (i = 0; i < 20000; i++) {
        advance(1777);
        u = reading(&c);
        back += u < last;
        wrong += i && u - last != pc.latch_t - t_last;
        last = u, t_last = pc.latch_t;
    }
    CHECK_EQ(c.jumps, 1);
    CHECK_EQ(back, 0);
    CHECK_EQ(wrong, 0);
    pc_reset(3, 65536, 1, 0, 1, 100000u);
    memset(&c, 0, sizeof c);
    c.how = PIT_HOW_READBACK;
    for (i = 0; i < 100; i++) {
        advance(1777);
        last = reading(&c);
    }
    t_last = pc.latch_t;
    pc.tick -= 65520u;                          /* (an hour back) */
    advance(1777);
    u = reading(&c);
    CHECK_EQ(c.jumps, 1);
    CHECK(u >= last && u - last < 65536u + 1777u + 16u);
    CHECK_EQ((u - last) & 0xFFFFu, (pc.latch_t - t_last) & 0xFFFFu);
}

/* A game's 1 kHz timer (1193 counts, mode 3 or 2), its handler calling the BIOS's every 55th: never back, and within a
 * tick (and the timer's period) of the BIOS tick's own time (65536 counts a tick) wherever two readings are taken. */
static void test_fast_timer(void)
{
    static const int modes[] = { 3, 2 };
    size_t m;
    for (m = 0; m < MGA_ARRAY_LEN(modes); m++) {
        pit_clock c;
        uint64_t u[4000], tk[4000];
        int i, j, back = 0, far = 0;
        pc_reset(modes[m], 1193, 1, 15, 55, 400);
        memset(&c, 0, sizeof c);
        c.how = PIT_HOW_READBACK;
        for (i = 0; i < 4000; i++) {
            advance(331 + (uint64_t)(i * 7919) % 1500u);
            u[i] = reading(&c);
            tk[i] = (uint64_t)pc.tick << 16;
            back += i && u[i] < u[i - 1];
        }
        for (i = 0; i < 4000; i += 37)
            for (j = i; j < 4000; j += 101) {
                uint64_t du = u[j] - u[i], dt = tk[j] - tk[i];
                far += du > dt + 65536u + 1200u || du + 65536u + 1200u < dt;
            }
        CHECK_EQ(back, 0);
        CHECK_EQ(far, 0);
    }
}

/* The BIOS tick alone (clock=bios): no port touched, the tick's start. */
static void test_bios(void)
{
    pit_clock c;
    uint64_t t0;
    int i, wrong = 0;
    pc_reset(3, 65536, 1, 0, 1, 1234);
    memset(&c, 0, sizeof c);
    c.how = PIT_HOW_BIOS;
    for (i = 0; i < 1000; i++) {
        advance(997);
        t0 = pc.t;
        wrong += reading(&c) != (uint64_t)pc.tick << 16;
        wrong += pc.t != t0;                    /* (no port access: the model's time didn't move) */
    }
    CHECK_EQ(wrong, 0);
}

int unit_main(void)
{
    test_elapsed();
    test_guess();
    test_us();
    test_modes();
    test_mid_read();
    test_mode3_latch();
    test_readback_ignored();
    test_ints_off();
    test_midnight();
    test_fast_timer();
    test_bios();
    return 0;
}
