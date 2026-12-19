/* queue.c - the SiS 6326's command path (docs/sis.md, SI1): the Turbo Queue (its 32 KB at 4 MB - 64 KB), the
 * engine's idle test and the bounded waits with a stop on a stuck engine, and the issue of one 2D command.
 *
 * X.Org waits for the engine before every command ("TQ is never used on 6326/5597, because the accelerator always
 * Syncs") on command 1's D6, the engine busy or the hardware queue not empty, and after an enhanced colour
 * expansion on 8284's D31; it finds the queue's free count at 82A8 unusable. The layer does the same by default,
 * with the Turbo Queue on as X.Org sets it (SR27 D7, SR2C, SR3C all 2D, SR3D D7 clear on the revisions it names),
 * so a write never waits on a full queue. SIS_Q_QUEUED (the Turbo Queue on) leaves out the wait before each command
 * and lets the queue take them, for SISTWOD's "queued" run. Facts from xf86-video-sis 0.12.0 (sis_accel.h's
 * sisBLTSync and sisSETCMD, sis_vga.c's Turbo Queue set-up), MIT. */
#include "sis/sis6326.h"
#include "sis/regs_sis6326.h"
#include "mga/sys.h"
#include "mga/prof.h"

int sis_dead;
const char *sis_dead_why = "";
uint16_t sis_dead_status;
uint32_t sis_dead_dst, sis_dead_tstatus, sis_dead_polls, sis_dead_us;
unsigned sis_2d_quirks;
uint32_t sis_2d_commands;
int sis_tq_split;
uint32_t sis_queue_credits;             /* entries tri.c knows free in the shared queue (a 2D command spends some) */

/* The 2D engine busy (82AB D6: the engine or its queue), or an enhanced colour expansion of ours not finished
 * (8284 D31), or (with 3D on) the 3D engine busy or its queue not empty (TSTATUS D1).
 *
 * 8284 D31 counts only while one of our expansions is out (sis_ece_pending), as X.Org reads it only right after its
 * own. The P3 (380ea39's GLBENCH): 3D drawing sets it with no 2D command at all, 82AB idle and the queue empty, and
 * only an expansion clears it; read as busy, every wait ran out (518 "recoveries" in one run), and from one program to
 * the next. Seen set otherwise it is counted (sis_ece_stray) and left alone. */
int sis_ece_pending;
uint32_t sis_ece_stray;

int sis_busy_now(void)
{
    if (sis_rd16(SIS_2D_CMD) & SIS_CMD_BUSY)
        return 1;
    if (sis_rd32(SIS_2D_DST) & SIS_2D_ECE_BUSY) {
        if (sis_ece_pending)
            return 1;
        sis_ece_stray++;
    } else
        sis_ece_pending = 0;
    return sis.d3 && !(sis_rd32(SIS_3D_STATUS) & SIS_3D_STATUS_IDLEQE);
}
#define busy_now sis_busy_now

int sis_idle(void)
{
    if (!sis.mmio || !sis.mode_bpp)
        return 1;
    return !sis_dead && !busy_now();
}

/* The waits' clock. Under GLOS each uclock() (sys_time_us on DJGPP) traps several times (PIT 43h/40h, cli, sti):
 * tens of microseconds a read, and a read after every poll cost more than the engine's work (the P3's GLBENCH on
 * 55ce327: about 70 us a triangle, ~220 ms a frame; SISTRI's qdiag 100 us a small triangle). And its time can jump:
 * IRQ 0's ticks held back while the BIOS kept interrupts off come in a burst after (GLOS's vif-stuck), and the
 * P3's GLQuake timed out the first wait after its mode set ("before the Turbo Queue changed"). So a wait polls
 * SIS_FREE_POLLS times before it reads the clock, then reads it every SIS_POLLS_PER_CLOCK polls, and gives up only
 * when the clock says the time is over AND min_polls polls have run (each a PCI read or more: enough of them for
 * the time to have passed whatever the clock did). */
#define SIS_FREE_POLLS      256u
#define SIS_POLLS_PER_CLOCK 64u
uint32_t sis_wait_polls, sis_wait_clocks;

int sis_wait_over(sis_wait *w, uint32_t timeout_us, uint32_t min_polls)
{
    const uint32_t n = ++w->polls;
    sis_wait_polls++;
    if (n < SIS_FREE_POLLS)
        return 0;
    if (n == SIS_FREE_POLLS) {
        w->t0 = sys_time_us();
        sis_wait_clocks++;
        return 0;
    }
    if (n % SIS_POLLS_PER_CLOCK)
        return 0;
    sis_wait_clocks++;
    w->elapsed = sys_time_us() - w->t0;
    return w->elapsed >= timeout_us && n >= min_polls;
}

/* Idle twice in a row (a command between the queue and the engine reads idle for a moment on some chips). Before
 * the layer has set a mode the engine has had nothing to do (and in text mode the MMIO window may not decode: the
 * P3's first run read ffff there), so there is nothing to wait for. Each poll reads two or three registers: 2
 * polls a microsecond of the bound at least. */
/* In GLOS's kernel (MGA_GLOS: its loadable sis module, rg/sis_dev.h's attach) the clock is the timer's ticks, which
 * stand still with interrupts off: there a count of polls alone (16 a microsecond of the bound, several times the
 * time at a PCI read or more each) ends the wait too. */
#ifdef MGA_GLOS
#define POLLS_OVER(w, us) ((w).polls >= (us) * 16u)
#else
#define POLLS_OVER(w, us) 0
#endif

static int wait_idle_polls(uint32_t timeout_us, const char *why)
{
    sis_wait w = { 0, 0, 0 };
    for (;;) {
        if (!busy_now() && !busy_now())
            return 0;
        if (sis_wait_over(&w, timeout_us, 2u * timeout_us) || POLLS_OVER(w, timeout_us)) {
            sis_dead = 1;
            sis_dead_why = why;
            sis_dead_status = sis_rd16(SIS_2D_CMD);
            sis_dead_dst = sis_rd32(SIS_2D_DST);
            sis_dead_tstatus = sis.d3 ? sis_rd32(SIS_3D_STATUS) : 0u;
            sis_dead_polls = w.polls, sis_dead_us = w.elapsed;
            return -1;
        }
    }
}

/* (DOS-GL's PROF builds: the time as the fifo stage's, cause flush; queue.c's tri.c note) */
static int wait_idle(uint32_t timeout_us, const char *why)
{
    if (!sis.mmio || !sis.mode_bpp)
        return 0;
    if (sis_dead)
        return -1;
#ifdef MGA_PROF
    {
        const int o = prof_switch(PROF_FIFO);
        const uint64_t t0 = prof_rdtsc();
        const int r = wait_idle_polls(timeout_us, why);
        prof_wcyc[PROF_W_FLUSH] += prof_rdtsc() - t0;
        prof_wn[PROF_W_FLUSH]++;
        prof_back(o);
        return r;
    }
#else
    return wait_idle_polls(timeout_us, why);
#endif
}

int sis_sync(uint32_t timeout_us) { return wait_idle(timeout_us, "an idle wait"); }

/* X.Org's list of the 6326 revisions whose queue it sets to 30 KB (SR3D D7 clear) */
static int queue_30k(uint8_t rev)
{
    static const uint8_t revs[] = { 0xD0, 0xD1, 0xD2, 0x92, 0x0A, 0x1A, 0x2A, 0x0B, 0x1B, 0x2B };
    unsigned i;
    for (i = 0; i < sizeof revs; i++)
        if (revs[i] == rev)
            return 1;
    return 0;
}

uint32_t sis_tq_base = SIS_TQ_OFF;
int sis_tq_size_bit = -1, sis_tq_threshold = -1;

int sis_tq(int on)
{
    if (sis.mmio && !sis_dead && wait_idle(SIS_WAIT_US, "before the Turbo Queue changed") < 0 && on)
        return -1;
    if (on) {
        const int size = sis_tq_size_bit >= 0 ? sis_tq_size_bit : queue_30k(sis.revision) ? 0 : -1;
        sis_sr_write(SIS_SR_TQ_BASE, (uint8_t)((sis_tq_base >> 15) & 0x7F));
        sis_sr_write(SIS_SR_TQ_SPLIT, (uint8_t)((sis_sr_read(SIS_SR_TQ_SPLIT) & 0xFC) | (sis_tq_split & 3)));
        if (size >= 0)
            sis_sr_write(SIS_SR_TQ_SIZE, (uint8_t)((sis_sr_read(SIS_SR_TQ_SIZE) & 0x7F) | (size ? 0x80 : 0)));
        if (sis_tq_threshold >= 0)
            sis_sr_write(SIS_SR_TQ_THRESH, (uint8_t)((sis_sr_read(SIS_SR_TQ_THRESH) & ~0x01) | (sis_tq_threshold ? 1 : 0)));
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)(sis_sr_read(SIS_SR_ENGINE) | 0xC0));
        sis.tq = 1;
    } else {
        sis_sr_write(SIS_SR_ENGINE, (uint8_t)(sis_sr_read(SIS_SR_ENGINE) & 0x7F));
        sis.tq = 0;
    }
    sis_queue_credits = 0;                      /* (the queue's room read again) */
    return 0;
}

int sis_2d_issue(const sis_2d_regs *r)
{
    uint32_t w;
    if (sis_dead || !sis.mmio || !sis.mode_bpp || !r->wbytes || !r->h)
        return -1;
    if (!((sis_2d_quirks & SIS_Q_QUEUED) && sis.tq) && wait_idle(SIS_WAIT_US, "before a command") < 0)
        return -1;
    w = (uint32_t)r->wbytes - ((sis_2d_quirks & SIS_Q_WIDTH_FULL) ? 0u : 1u);
    sis_wr32(SIS_2D_SRC, r->src);
    sis_wr32(SIS_2D_DST, r->dst);
    sis_wr32(SIS_2D_PITCH, (uint32_t)r->dpitch << 16 | r->spitch);
    sis_wr32(SIS_2D_WH, (uint32_t)(r->h - 1u) << 16 | (w & 0xFFFFu));
    sis_wr32(SIS_2D_FG, (uint32_t)r->fgrop << 24 | (r->fg & 0xFFFFFFu));
    sis_wr32(SIS_2D_BG, (uint32_t)r->bgrop << 24 | (r->bg & 0xFFFFFFu));
    sis_wr16(SIS_2D_CMD, r->cmd);
    (void)sis_rd32(SIS_2D_QSTATUS);             /* (X.Org's sisSETCMD: a read after the command word) */
    if (r->cmd & (SIS_CMD_ECE | SIS_CMD_FONTEXP))
        sis_ece_pending = 1;                    /* (8284 D31 counts until it reads clear) */
    sis_2d_commands++;
    sis_queue_credits = 0;
    return 0;
}
