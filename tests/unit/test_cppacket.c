/* test_cppacket.c - the Radeon's ring gives the chip whole packets only (hal/src/radeon/cp.c's rule, 2026-12-19;
 * docs/radeon.md, "Whole packets"), with the real cp.c (included, for its ring's state) and engine2d.c (linked) on a
 * model of a command processor that parses the ring as it is given it: at each write of CP_RB_WPTR every packet from
 * the last one parsed, by its head (type 0 and type 3: the count + 2 dwords; type 2: one), a write index that stops
 * inside a packet counted as a torn one. That is what left athlon64's X1650 Pro stuck through every reset at GLOS's
 * session switch: the command processor waiting inside a packet for dwords never given. The model fetches a set
 * number of dwords at each read of CP_RB_RPTR (all of them, or 8, so room's wait goes round), and carries out the
 * host-data blits it is given into a model of video memory. A freeze is a longjmp out of the program at its Nth
 * register access, the access not made: GLOS's late take stops the program there (it unmaps the registers), and a
 * kill leaves the same ring. Checked:
 *   - radeon_upload (engine2d.c: GLQuake's lightmaps on the R300 back end) after rings filled to every place against
 *     the 256-dword commit and to a ring nearly full: each packet reaches the chip whole, the bytes land, the ring's
 *     end padded with no-ops where a packet won't fit before it;
 *   - frozen at every register access of those uploads, room's waits among them (the ring nearly full, the chip
 *     fetching 8 dwords a read): the chip's write index at a packet's end every time;
 *   - the same sweeps with the upload as it was (each packet's head, then its data, by two radeon_cp_out calls): torn
 *     packets found, at the commit after the head and in the data's wait for room (the model sees the hazard);
 *   - radeon_cp_out_parts with the ring stuck or stopped: nothing written. */
#include "unit.h"
#include <setjmp.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include "../../hal/src/radeon/cp.c"

/* ---- the model ---------------------------------------------------------------------------------------------- */
static uint32_t regs[0x10000 / 4];
static uint32_t now_us;
static uint32_t fetch_step;             /* dwords fetched at each read of the read index (0: everything given) */
static uint32_t walk;                   /* the next packet's head, as the chip parses what it is given */
static int torn_now;                    /* the write index last given stops inside a packet */
static int torn_events;                 /* ... how many times a write index did */
static int bad_packets;                 /* a type-1 packet, or a host-data blit the model can't place */
static int nops;                        /* type-2 packets parsed (the ring's end padded) */
static uint8_t vram[256 * 1024];
static long accesses, freeze_at;        /* the register accesses counted; the one a freeze stops at (0: none) */
static int counting;
static jmp_buf frozen;

radeon_chip radeon;
int radeon_dead, radeon_stalled;
radeon_log_fn *radeon_log;
const uint32_t radeon_cp_microcode[256 * 2], radeon_cp_microcode_r200[256 * 2], radeon_cp_microcode_r300[256 * 2],
               radeon_cp_microcode_r420[256 * 2], radeon_cp_microcode_r520[256 * 2];
int sys_cache_wc_err;

static uint32_t packet_dwords(uint32_t h)
{
    switch (h >> 30) {
    case 0: case 3: return ((h >> 16) & 0x3FFFu) + 2u;
    case 2: return 1u;
    default: return 0u;                 /* (type 1: never sent by the layer) */
    }
}

/* A CNTL_HOSTDATA_BLT of n dwords at the ring's position at, carried out: 8-bit pixels, the surface's offset in
 * kilobytes (pitch 64 bytes), its rows w bytes wide from (x, y) */
static void blit(uint32_t at, uint32_t n)
{
    uint32_t p[10], base, x, y, rows, w, r, b, i = 10, word;
    int k;
    for (k = 0; k < 10; k++)
        p[k] = ring[(at + (uint32_t)k) & ring_mask];
    base = ((p[2] & 0x3FFFFFu) << 10) - radeon.fb_location;
    x = p[7] & 0xFFFFu, y = p[7] >> 16, rows = p[8] >> 16, w = p[8] & 0xFFFFu;
    if ((p[2] >> 22) != 1u || p[9] != rows * (w / 4u) || n != 10u + p[9] || base + (y + rows) * 64u > sizeof vram) {
        bad_packets++;
        return;
    }
    for (r = 0; r < rows; r++)
        for (b = 0; b < w; b += 4, i++) {
            word = ring[(at + i) & ring_mask];
            memcpy(vram + base + (y + r) * 64u + x + b, &word, 4);
        }
}

/* CP_RB_WPTR written: what it gives parsed, packet by packet */
static void given(uint32_t wp)
{
    if (!ring)
        return;
    wp &= ring_mask;
    for (;;) {
        const uint32_t left = (wp - walk) & ring_mask;
        uint32_t h, n;
        if (!left) {
            torn_now = 0;
            return;
        }
        h = ring[walk];
        n = packet_dwords(h);
        if (!n) {
            bad_packets++;
            walk = wp, torn_now = 0;
            return;
        }
        if (n > left) {                 /* (the chip would fetch this far and wait inside the packet) */
            torn_now = 1;
            torn_events++;
            return;
        }
        if ((h & 0xC000FF00u) == RADEON_CP_PACKET3(RADEON_CNTL_HOSTDATA_BLT, 0))
            blit(walk, n);
        if (n == 1u)
            nops++;
        walk = (walk + n) & ring_mask;
    }
}

static void access_point(void)
{
    if (counting && ++accesses == freeze_at)
        longjmp(frozen, 1);             /* (the access not made: GLOS's take faults it) */
}

static int fetching(void)
{
    return (regs[RADEON_CP_CSQ_CNTL / 4] & RADEON_CSQ_MODE_MASK) == RADEON_CSQ_PRIBM_INDBM;
}

uint32_t radeon_rd(uint32_t off)
{
    access_point();
    if (off == RADEON_CP_RB_RPTR && fetching() && ring) {
        const uint32_t wp = regs[RADEON_CP_RB_WPTR / 4] & ring_mask, rp = regs[off / 4] & ring_mask;
        uint32_t ahead = (wp - rp) & ring_mask;
        if (fetch_step && ahead > fetch_step)
            ahead = fetch_step;
        regs[off / 4] = (rp + ahead) & ring_mask;
    }
    if (off == RADEON_GUI_SCRATCH_REG1 && fetching())
        regs[off / 4] = fence_seq;
    if (off == RADEON_RBBM_STATUS)
        return 0x00000140u;             /* (idle: the FIFO's 64 slots free) */
    return regs[off / 4];
}

void radeon_wr(uint32_t off, uint32_t v)
{
    access_point();
    regs[off / 4] = v;
    if (off == RADEON_CP_RB_WPTR)
        given(v);
}

/* ---- what cp.c and engine2d.c call of the rest of the layer ------------------------------------------------- */
uint32_t radeon_pll_rd(int index) { (void)index; return 0x7FFAu; }
void radeon_pll_wr(int index, uint32_t v) { (void)index, (void)v; }
uint32_t radeon_mc_rd(uint32_t reg) { (void)reg; return 0; }
int radeon_vsync_wait(uint32_t timeout_us) { (void)timeout_us; return 0; }
uint32_t radeon_pci_bus_master(void) { return 7; }
uint32_t radeon_pci_bus_master_set(int on) { (void)on; return 7; }
void radeon_vram_written(uint32_t last) { (void)last; }
void radeon_2d_begin(void) { }
void radeon_3d_tex_written(void) { }
uint32_t sys_time_us(void) { return now_us += 1000u; }
void sys_delay_us(uint32_t us) { now_us += us; }

static uint8_t dos_mem[600 * 1024] __attribute__((aligned(4096)));
void *sys_dos_alloc(uint32_t bytes, uint16_t *rm_segment)
{
    if (bytes > sizeof dos_mem)
        return NULL;
    *rm_segment = 0x1000;
    return dos_mem;
}
void sys_dos_free(void *p) { (void)p; }
int sys_cache_wc(uint32_t lin, uint32_t bytes) { (void)lin, (void)bytes; return -1; }
int sys_cache_type(uint32_t lin, uint32_t bytes, unsigned type) { (void)lin, (void)bytes, (void)type; return 0; }

int vds_lock_map(uint32_t lin, uint32_t bytes, vds_lock_t *locks, uint32_t *phys, int max, int *how)
{
    uint32_t i;
    (void)locks;
    for (i = 0; i < (bytes + 4095u) / 4096u && (int)i < max; i++)
        phys[i] = lin + i * 4096u;
    if (how)
        *how = VDS_MAP_NONE;
    return 0;
}
void vds_unlock_pages(vds_lock_t *locks, int n) { (void)locks, (void)n; }
const char *vds_map_name(int how) { (void)how; return "none"; }

uint32_t mga_pci_read32(int bus, int dev, int fn, int reg) { (void)bus, (void)dev, (void)fn, (void)reg; return 0; }
int agp_begin(agp_state *s, int cbus, int cdev, int cfn, const char **why)
{
    (void)s, (void)cbus, (void)cdev, (void)cfn;
    *why = "not in this model";
    return -1;
}
void agp_choose(const agp_bridge *b, uint32_t card_status, uint32_t card_id, uint32_t card_subsys, int want_rate,
                int want_sba, agp_mode *m)
{
    (void)b, (void)card_status, (void)card_id, (void)card_subsys, (void)want_rate, (void)want_sba, (void)m;
}
int agp_gart_on(agp_state *s, uint32_t gatt_phys, const char **why) { (void)s, (void)gatt_phys, (void)why; return -1; }
void agp_gart_flush(agp_state *s) { (void)s; }
void agp_gart_off(agp_state *s) { (void)s; }
int agp_on(agp_state *s, const agp_mode *m, const char **why) { (void)s, (void)m, (void)why; return -1; }
void agp_off(agp_state *s) { (void)s; }
uint32_t agp_gatt_entry(uint32_t phys) { return phys; }
int agp_direct_ok(const agp_bridge *b, const uint32_t *phys, int pages, const char **why)
{
    (void)b, (void)phys, (void)pages, (void)why;
    return -1;
}

/* ---- the upload as it was until 2026-12-19 (engine2d.c's radeon_upload, its packets' heads and data by two calls) */
static void old_rows(uint32_t off, int x, int w, int rows, const uint32_t *data)
{
    uint32_t p[10], rem = off & 1023u, dwords = (uint32_t)(w / 4) * (uint32_t)rows;
    int y = (int)(rem / 64u);
    p[0] = RADEON_CP_PACKET3(RADEON_CNTL_HOSTDATA_BLT, dwords + 8u);
    p[1] = 0;                           /* (the GMC word: not the model's concern) */
    p[2] = 1u << 22 | (radeon.fb_location + (off - rem)) >> 10;
    p[3] = (uint32_t)y << 16 | (uint32_t)x;
    p[4] = (uint32_t)(y + rows) << 16 | (uint32_t)(x + w);
    p[5] = 0xFFFFFFFFu, p[6] = 0xFFFFFFFFu;
    p[7] = (uint32_t)y << 16 | (uint32_t)x;
    p[8] = (uint32_t)rows << 16 | (uint32_t)w;
    p[9] = dwords;
    radeon_cp_out(p, 10);
    radeon_cp_out(data, (int)dwords);
}

static void old_upload(uint32_t off, const uint32_t *data, uint32_t bytes)
{
    if (off & 63u) {
        old_rows(off - 32u, 32, 32, 1, data);
        off += 32u, data += 8, bytes -= 32u;
    }
    while (bytes >= 64u) {
        uint32_t rows = bytes / 64u, left = (1024u - (off & 1023u)) / 64u;
        if (rows > left)
            rows = left;
        old_rows(off, 0, 64, (int)rows, data);
        off += rows * 64u, data += rows * 16u, bytes -= rows * 64u;
    }
    if (bytes)
        old_rows(off, 0, 32, 1, data);
}

/* ---- the cases ---------------------------------------------------------------------------------------------- */
static const struct { uint32_t off, bytes; } ups[] = {
    { 0x01020u, 32u },                  /* a half row: the second half of a 64-byte row (18 dwords) */
    { 0x02000u, 1024u },                /* a kilobyte: 16 rows, one packet of 266 dwords */
    { 0x03020u, 3008u },                /* a half row, rows to the next kilobyte and on, a half row last */
    { 0x051C0u, 64u * 30u + 32u },
};
#define UPLOADS ((int)(sizeof ups / sizeof ups[0]))
static uint32_t src[UPLOADS][1024];
static int init_fails;

/* The ring started on t42pro's RV350 as test_cplost models it, then fill register packets (2 dwords each) queued */
static void start(int fill, uint32_t step)
{
    int i;
    radeon_cp_forget();
    memset(regs, 0, sizeof regs);
    regs[RADEON_MC_FB_LOCATION / 4] = 0x1FFF0000u;
    regs[RADEON_MC_AGP_LOCATION / 4] = 0x27FF2000u;
    memset(vram, 0, sizeof vram);
    walk = 0, torn_now = torn_events = bad_packets = 0;
    radeon_dead = radeon_stalled = 0;
    counting = 0, accesses = 0, freeze_at = 0;
    fetch_step = 0;
    if (radeon_cp_init(NULL, 65536u) != 0)
        init_fails++;
    fetch_step = step;
    for (i = 0; i < fill; i++)
        radeon_cp_reg(RADEON_GUI_SCRATCH_REG0, (uint32_t)i);
    nops = 0;
}

/* The uploads, frozen at register access freeze (0: none): 1 when frozen */
static int uploads(int old_way, long freeze)
{
    int u;
    accesses = 0, freeze_at = freeze, counting = 1;
    if (setjmp(frozen)) {
        counting = 0;
        return 1;
    }
    for (u = 0; u < UPLOADS; u++) {
        if (old_way)
            old_upload(ups[u].off, src[u], ups[u].bytes);
        else
            (void)radeon_upload(ups[u].off, src[u], ups[u].bytes);
    }
    radeon_cp_flush();
    counting = 0;
    return 0;
}

static int landed(void)
{
    int u;
    for (u = 0; u < UPLOADS; u++)
        if (memcmp(vram + ups[u].off, src[u], ups[u].bytes) != 0)
            return 0;
    return 1;
}

/* One placement: whole runs and a freeze at every access; the torn write indexes counted */
typedef struct { int runs, torn_runs, torn_frozen, frozen, bad, unlanded, padded, waited; } tally;

static void placement(int fill, uint32_t step, int old_way, tally *t)
{
    long n, k;
    uint32_t w0;
    start(fill, step);
    w0 = radeon_cp_waits;
    (void)uploads(old_way, 0);
    t->waited += radeon_cp_waits != w0;
    n = accesses;
    t->runs++;
    t->torn_runs += torn_events != 0;
    t->bad += bad_packets;
    t->unlanded += !landed() || walk != (regs[RADEON_CP_RB_WPTR / 4] & ring_mask) || walk != wptr;
    t->padded += nops > 0;
    for (k = 1; k <= n; k++) {
        start(fill, step);
        if (uploads(old_way, k)) {
            t->frozen++;
            t->torn_frozen += torn_now;
        }
        t->bad += bad_packets;
    }
}

int unit_main(void)
{
    static const int full[] = { 7900, 8000, 8100, 8150, 8170, 8175, 8176, 8180 };
    tally nw, od;
    uint32_t seed = 12345u, w0, head[10] = { 0 };
    int u, i, f;
    radeon.mmio = (volatile uint8_t *)regs;
    radeon.flags = RADEON_R300 | RADEON_FORCE_VAP | RADEON_RV350;
    radeon.vram_bytes = 64u << 20;
    radeon.fb_location = 0;
    for (u = 0; u < UPLOADS; u++)
        for (i = 0; i < 1024; i++)
            src[u][i] = seed = seed * 1103515245u + 12345u;

    /* Every place against the commit (the uploads' first packet at each pending count from 0 to 280 dwords), the
     * chip fetching everything at each read; then rings nearly full, the chip fetching 8 dwords a read (room's
     * wait going round for each packet) and the ring's end met mid-upload */
    memset(&nw, 0, sizeof nw), memset(&od, 0, sizeof od);
    for (f = 0; f <= 140; f++) {
        placement(f, 0, 0, &nw);
        placement(f, 0, 1, &od);
    }
    for (i = 0; i < (int)(sizeof full / sizeof full[0]); i++) {
        placement(full[i], 8, 0, &nw);
        placement(full[i], 8, 1, &od);
    }
    CHECK_EQ(init_fails, 0);
    printf("test_cppacket: whole: %d placements (%d with room's wait, %d padded), %d freezes, %d torn (runs %d); as it "
           "was: %d freezes, %d torn (runs %d)\n", nw.runs, nw.waited, nw.padded, nw.frozen, nw.torn_frozen,
           nw.torn_runs, od.frozen, od.torn_frozen, od.torn_runs);
    CHECK(nw.frozen > 1000);
    CHECK_EQ(nw.torn_frozen, 0);        /* frozen anywhere: the chip given whole packets only */
    CHECK_EQ(nw.torn_runs, 0);
    CHECK_EQ(nw.bad, 0);
    CHECK_EQ(nw.unlanded, 0);           /* every byte where it was sent, the chip given everything */
    CHECK(nw.padded > 0);               /* (the ring's end met: no-ops before a packet, the packet whole after) */
    CHECK_EQ(nw.waited, (int)(sizeof full / sizeof full[0]));  /* (room's wait, mid-upload, in each ring nearly full) */
    CHECK(od.torn_frozen > 0);          /* the old way: the model sees the head given alone */
    CHECK(od.torn_runs > 0);
    CHECK_EQ(od.unlanded, 0);           /* (it got there in the end when nothing stopped it) */

    /* The old way's two ways to give the head alone, each on its own: the commit once 256 dwords wait (246 waiting,
     * the first head's 10 make 256), and the data's wait for room (16,300 dwords queued, the chip fetching 8 a read:
     * the second upload's head fits, its 256 data dwords wait, and the wait commits the head) */
    start(123, 0);
    (void)uploads(1, 0);
    CHECK(torn_events > 0);
    start(8150, 8);
    (void)uploads(1, 0);
    CHECK(torn_events > 0);
    start(8150, 8);
    (void)uploads(0, 0);
    CHECK_EQ(torn_events, 0);
    CHECK(landed());

    /* radeon_cp_out_parts: the ring stuck, nothing written; stopped, nothing either */
    start(0, 0);
    w0 = wptr;
    radeon_cp_stuck = 1;
    radeon_cp_out_parts(head, 10, src[0], 8);
    CHECK_EQ(wptr, w0);
    radeon_cp_stuck = 0;
    radeon_cp_out_parts(head, 10, src[0], 300000);  /* (more than half the ring: refused whole) */
    CHECK_EQ(wptr, w0);
    radeon_cp_forget();
    radeon_cp_out_parts(head, 10, src[0], 8);
    CHECK(!radeon_cp_running());
    return 0;
}
