/* esdac - a Loop A check of 86Box's ES1371 (local patch 0142): a DAC's first
 * interrupt after a start comes a whole period after the start.
 *
 * The chip loads a channel's sample counter from its sample count register
 * (24h DAC1, 28h DAC2) when the channel's enable bit (00h: 6 DAC1, 5 DAC2)
 * goes from 0 to 1; Linux's es1371 relies on it (start_dac2 writes the count
 * for the first period, sets the enable bit, then writes the count for the
 * rest). 86Box's model loaded the counter only when it ran out, so the first
 * interrupt after a stop and a start came wherever the count stood at the
 * stop, and the first after power-on one sample after the start (GLOS saw it).
 *
 * For each DAC, playing silence (a zeroed buffer) at 22050 Hz with a count of
 * 4410 samples (a 200 ms period):
 *   start    started; its first interrupt timed from the start
 *   restart  stopped half a period after an interrupt, left stopped for two
 *            periods (no interrupt may come meanwhile), started again; its
 *            first interrupt timed from that start
 *   period   the next interrupt after that, timed from the one before (the
 *            check that the clock and the rate are right)
 * Each must be the period within a tenth.
 *
 *   HX-STAT esdac dacN start_us=S restart_us=R period_us=P want_us=W stop_count=C stopped_irq=0|1
 *   HX-TEST dacN-start|dacN-restart|dacN-period PASS|FAIL ...
 *
 * The interrupt is the status register's bit (04h: 2 DAC1, 1 DAC2), polled,
 * with the card's line masked at the PIC meanwhile. The sample rate converter
 * is set as GLOS's es1371.c sets it; the AC'97 codec is left alone (silence
 * needs no mixer). make loopa-selftest-ext CHECKS=es1371 runs it with --sound
 * es1371. Built with DJGPP. */
#include "hx.h"
#include "mga/sys.h"
#include <pc.h>
#include <stdlib.h>
#include <string.h>

#define CONTROL   0x00
#define STATUS    0x04
#define MEMPAGE   0x0C
#define SRC       0x10
#define LEGACY    0x18
#define SERIAL    0x20

#define SRC_BUSY   (1ul << 23)
#define SRC_WE     (1ul << 24)
#define SRC_DIS    (1ul << 22)
#define SRC_DIS_P1 (1ul << 21)
#define SRC_DIS_P2 (1ul << 20)
#define SRC_DIS_R1 (1ul << 19)

#define RATE      22050ul
#define COUNT     4410ul                        /* samples a period: 200 ms */
#define FRAMES    4096ul                        /* the buffer, 16-bit stereo: 16 KB */

struct dac {
    const char *name;
    uint32_t enable;                            /* its bit in CONTROL */
    int scount;                                 /* its sample count register */
    uint32_t status;                            /* its bit in STATUS */
    uint32_t inten;                             /* its interrupt enable in SERIAL */
    uint32_t serial;                            /* its format in SERIAL (16-bit stereo), DAC2's end increment */
    int frame;                                  /* memory page 0Ch: its address register (its size the next) */
    int src;                                    /* its registers in the converter's RAM */
    uint32_t srcdis;                            /* its disable bit in the converter's register */
};

static const struct dac dacs[2] = {
    { "dac1", 0x40, 0x24, 0x04, 0x100, 0x03, 0x30, 0x70, SRC_DIS_P1 },
    { "dac2", 0x20, 0x28, 0x02, 0x200, 0x0C | (2ul << 19), 0x38, 0x74, SRC_DIS_P2 },
};

static uint16_t io;
static uint32_t srcdis;                         /* the converter's disables as last written */
static int irq = -1;
static uint8_t pic_was;

static uint32_t rd32(int r) { return inportl(io + r); }
static void wr32(int r, uint32_t v) { outportl(io + r, v); }

static uint32_t pci_rd(int bus, int dev, int reg)
{
    outportl(0xCF8, 0x80000000ul | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (reg & 0xFC));
    return inportl(0xCFC);
}

static void pci_wr(int bus, int dev, int reg, uint32_t v)
{
    outportl(0xCF8, 0x80000000ul | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | (reg & 0xFC));
    outportl(0xCFC, v);
}

static void src_ready(void)
{
    long i;
    for (i = 0; i < 100000L && (rd32(SRC) & SRC_BUSY); i++)
        ;
}

static void src_wr(int addr, uint32_t data)
{
    src_ready();
    wr32(SRC, srcdis | ((uint32_t)(addr & 0x7F) << 25) | SRC_WE | (data & 0xFFFF));
}

static uint32_t src_rd(int addr)
{
    src_ready();
    wr32(SRC, srcdis | ((uint32_t)(addr & 0x7F) << 25));
    src_ready();
    return rd32(SRC) & 0xFFFF;
}

static void src_disables(uint32_t d)
{
    srcdis = d;
    src_ready();
    wr32(SRC, srcdis);
}

/* A DAC's rate: its frequency in 1/32768ths of 3000 Hz, set with its conversion paused. */
static void dac_rate(const struct dac *d, uint32_t rate)
{
    uint32_t freq = ((rate << 15) + 1500) / 3000, was = srcdis;
    src_disables(was | d->srcdis);
    src_wr(d->src + 1, (src_rd(d->src + 1) & 0x00FF) | ((freq >> 5) & 0xFC00));
    src_wr(d->src + 3, freq & 0x7FFF);
    src_disables(was & ~d->srcdis);
}

static void src_init(void)
{
    int i;
    src_disables(SRC_DIS);                      /* (off while its RAM is cleared and set) */
    for (i = 0; i < 0x80; i++)
        src_wr(i, 0);
    src_wr(0x70, 16 << 4), src_wr(0x71, 16 << 10);
    src_wr(0x74, 16 << 4), src_wr(0x75, 16 << 10);
    for (i = 0x6C; i < 0x80; i += 2)            /* the volumes (the ADC's, DAC1's, DAC2's): unity */
        if (i == 0x6C || i == 0x7C || i == 0x7E)
            src_wr(i, 1 << 12), src_wr(i + 1, 1 << 12);
    dac_rate(&dacs[0], RATE);
    dac_rate(&dacs[1], RATE);
    src_disables(SRC_DIS_R1);                   /* on: both DACs (not the ADC) */
}

/* Its interrupt seen (its status bit) within limit microseconds of t0: 1 and the time, or 0. */
static int wait_irq(const struct dac *d, uint32_t t0, uint32_t limit, uint32_t *us)
{
    uint32_t t;
    do {
        t = sys_time_us();
        if (rd32(STATUS) & d->status) {
            *us = t - t0;
            return 1;
        }
    } while (t - t0 < limit);
    *us = t - t0;
    return 0;
}

static void ack(const struct dac *d, uint32_t serial)      /* its status cleared: its interrupt off and on */
{
    wr32(SERIAL, serial & ~d->inten);
    wr32(SERIAL, serial);
}

static void wait_us(uint32_t n)
{
    uint32_t t0 = sys_time_us();
    while (sys_time_us() - t0 < n)
        ;
}

static int near(uint32_t got, uint32_t want) { return got + want / 10 >= want && got <= want + want / 10; }

static void check(const struct dac *d, uint32_t phys)
{
    const uint32_t want = (uint32_t)(COUNT * 100000ul / (RATE / 10));    /* (200000: COUNT * 1000000 is past 32 bits) */
    uint32_t serial = d->serial, start_us, restart_us, period_us, t0, stop_count, ignored;
    int s1, s2, s3, stopped_irq;

    wr32(CONTROL, 0);
    wr32(MEMPAGE, 0x0C);
    wr32(d->frame, phys);
    wr32(d->frame + 4, FRAMES - 1);             /* (longwords less one) */
    wr32(d->scount, COUNT - 1);                 /* (samples less one) */
    wr32(SERIAL, serial);                       /* (its interrupt off: anything left from before cleared) */
    serial |= d->inten;
    wr32(SERIAL, serial);

    t0 = sys_time_us();
    wr32(CONTROL, d->enable);
    s1 = wait_irq(d, t0, 3 * want, &start_us);
    ack(d, serial);
    wait_us(want / 2);                          /* half a period after an interrupt, ... */
    wr32(CONTROL, 0);                           /* ... stopped */
    stop_count = rd32(d->scount) >> 16;
    stopped_irq = wait_irq(d, sys_time_us(), 2 * want, &ignored);
    ack(d, serial);

    t0 = sys_time_us();
    wr32(CONTROL, d->enable);
    s2 = wait_irq(d, t0, 3 * want, &restart_us);
    ack(d, serial);
    t0 = sys_time_us();
    s3 = wait_irq(d, t0, 3 * want, &period_us);
    wr32(CONTROL, 0);
    wr32(SERIAL, 0);

    hx_stat("esdac %s start_us=%lu restart_us=%lu period_us=%lu want_us=%lu stop_count=%lu stopped_irq=%d", d->name,
            (unsigned long)start_us, (unsigned long)restart_us, (unsigned long)period_us, (unsigned long)want,
            (unsigned long)stop_count, stopped_irq);
    hx_test(d->name[3] == '1' ? "dac1-period" : "dac2-period", s3 && near(period_us, want),
            "%s %lu us after the one before (want %lu)", s3 ? "the next interrupt" : "no next interrupt in",
            (unsigned long)period_us, (unsigned long)want);
    hx_test(d->name[3] == '1' ? "dac1-start" : "dac2-start", s1 && near(start_us, want),
            "%s %lu us after the first start (want %lu)", s1 ? "the first interrupt" : "no interrupt in",
            (unsigned long)start_us, (unsigned long)want);
    hx_test(d->name[3] == '1' ? "dac1-restart" : "dac2-restart", s2 && near(restart_us, want) && !stopped_irq,
            "%s %lu us after the restart (want %lu; the count at the stop %lu; %s while stopped)",
            s2 ? "the first interrupt" : "no interrupt in", (unsigned long)restart_us, (unsigned long)want, (unsigned long)stop_count,
            stopped_irq ? "an interrupt" : "none");
}

static void restore(void)
{
    if (io) {
        wr32(CONTROL, 0);
        wr32(SERIAL, 0);
    }
    if (irq >= 0)
        outportb(irq < 8 ? 0x21 : 0xA1, pic_was);
}

int main(int argc, char **argv)
{
    int bus, dev = 0, found = 0;
    uint32_t id = 0, cmd, phys;
    uint16_t seg;
    void *buf;

    hx_init(argc, argv, "esdac");
    for (bus = 0; bus < 8 && !found; bus++)
        for (dev = 0; dev < 32 && !found; dev++) {
            id = pci_rd(bus, dev, 0);
            found = id == 0x13711274ul || id == 0x58801274ul;
        }
    bus--, dev--;
    hx_test("found", found, "ES1371 at %d:%d id=%08lx", bus, dev, (unsigned long)id);
    if (!found)
        hx_done(HX_FAIL);
    io = (uint16_t)(pci_rd(bus, dev, 0x10) & 0xFFFC);
    irq = (int)(pci_rd(bus, dev, 0x3C) & 0xFF);
    cmd = pci_rd(bus, dev, 0x04);
    pci_wr(bus, dev, 0x04, (cmd & 0xFFFF) | 0x05);  /* (I/O and bus master) */
    hx_log("ESDAC io=%04x irq=%d", io, irq);
    if (irq > 0 && irq < 16) {                  /* (its line masked: the status bit is polled) */
        int port = irq < 8 ? 0x21 : 0xA1;
        pic_was = inportb(port);
        outportb(port, pic_was | (1 << (irq & 7)));
    } else
        irq = -1;
    buf = sys_dos_alloc(FRAMES * 4, &seg);
    hx_test("buffer", buf != NULL, "%lu bytes of DOS memory", FRAMES * 4);
    if (!buf) {
        restore();
        hx_done(HX_FAIL);
    }
    memset(buf, 0, FRAMES * 4);
    phys = (uint32_t)seg << 4;

    wr32(CONTROL, 0);
    wr32(SERIAL, 0);
    wr32(LEGACY, 0);                            /* (no SB trapping) */
    src_init();
    check(&dacs[1], phys);                      /* DAC2, then DAC1 */
    check(&dacs[0], phys);
    restore();
    sys_dos_free(buf);
    hx_done(hx_failures() ? HX_FAIL : HX_PASS);
    return 0;
}
