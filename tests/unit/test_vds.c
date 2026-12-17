/* test_vds.c - hal/src/vds.c's vds_lock_map (the Radeon's ring and vertex area, cp.c) against models of VDS hosts:
 * none (the BDA's bit clear: linear = physical), EMM386's conventional memory (contiguous, any number of locks,
 * scatter/gather), a GLOS machine (kernel/vm/vds.c: 32 locks in all, 8105h in one, its memory one run or, here, in
 * pieces), a host without 8105h that says how much of a region is contiguous, and one that says nothing. Checked:
 * each page's physical address, the way and the locks taken, the slots all given back, and a refusal holding
 * none. */
#include "unit.h"
#include <stdlib.h>
#include <string.h>
#include "mga/sys.h"
#include "mga/vds.h"
#include "../../hal/src/vds.c"                  /* (its statics: vds_present's answer asked again for each host) */

/* ---- the machine: 64 KB of "DOS memory" blocks at segments from 1000h, the BDA's byte -------------------------- */
static uint8_t bda7b;
static uint8_t blocks[4][65536];
static int block_used[4];
void *sys_real_ptr(uint16_t seg, uint16_t off) { return seg == 0x40 && off == 0x7B ? &bda7b : NULL; }
void *sys_dos_alloc(uint32_t bytes, uint16_t *seg)
{
    int i;
    for (i = 0; i < 4; i++)
        if (!block_used[i] && bytes <= sizeof blocks[i]) {
            block_used[i] = 1, *seg = (uint16_t)(0x1000 + 0x1000 * i);
            memset(blocks[i], 0xCC, sizeof blocks[i]);
            return blocks[i];
        }
    return NULL;
}
void sys_dos_free(void *p)
{
    int i;
    for (i = 0; i < 4; i++)
        if (p == blocks[i])
            block_used[i] = 0;
}
void sys_wc_at_exit(void (*fn)(void)) { (void)fn; }
static uint8_t *real(uint16_t seg, uint32_t off)
{
    int i = (seg - 0x1000) / 0x1000;
    CHECK(i >= 0 && i < 4 && block_used[i] && (seg & 0xFFF) == 0);
    return &blocks[i][off];
}

/* ---- the host's model --------------------------------------------------------------------------------------- */
enum { H_EMM386, H_GLOS, H_NOSG_HINT, H_NOSG_NOHINT, H_OFFSET };
static int host, max_locks, live, sg_calls, lock_calls;
static uint32_t scatter;                /* (GLOS in pieces: this many pages a run, the runs out of order) */

static uint32_t phys_of(uint32_t lin)
{
    if (host == H_OFFSET)
        return lin + 0x00800000u;
    if (!scatter)
        return lin;
    {   /* (runs of `scatter` pages, each run's frames 1 MB apart from the next's, backwards) */
        const uint32_t pg = lin >> 12, run = pg / scatter, in = pg % scatter;
        return 0x02000000u - run * 0x00100000u + in * 4096u + (lin & 4095u);
    }
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }

/* the contiguous bytes from lin, at most size */
static uint32_t run_of(uint32_t lin, uint32_t size)
{
    uint32_t n = 4096u - (lin & 4095u);
    while (n < size && phys_of(lin + n) == phys_of(lin) + n)
        n += 4096u;
    return n < size ? n : size;
}

int sys_rm_int(uint8_t intno, sys_rmregs *r)
{
    uint8_t *d;
    uint32_t size, lin, ax = r->eax & 0xFFFFu;
    CHECK(intno == 0x4B);
    r->flags = 0;
    if (ax == 0x8102u)
        return 0;
    d = real(r->es, r->edi);
    size = rd32(d), lin = ((uint32_t)(d[8] | d[9] << 8) << 4) + rd32(d + 4);
    if (ax == 0x8103u) {
        const uint32_t run = run_of(lin, size);
        lock_calls++;
        CHECK(r->edx & 4u);                     /* (no buffer of VDS's) */
        if (run < size) {
            if (host != H_NOSG_NOHINT)
                wr32(d, run);                   /* (the bytes that are contiguous) */
            r->eax = (r->eax & ~0xFFu) | 0x01u, r->flags = 1;
            return 0;
        }
        if (live == max_locks) {
            r->eax = (r->eax & ~0xFFu) | 0x03u, r->flags = 1;
            return 0;
        }
        live++;
        wr32(d + 12, phys_of(lin)), d[10] = d[11] = 0;
        return 0;
    }
    if (ax == 0x8104u || ax == 0x8106u) {
        CHECK(live > 0);
        live--;
        return 0;
    }
    if (ax == 0x8105u) {
        const unsigned avail = (unsigned)(d[12] | d[13] << 8);
        uint32_t at = lin, left = size, rp = 0, rl = 0;
        unsigned n = 0;
        sg_calls++;
        if (host == H_NOSG_HINT || host == H_NOSG_NOHINT || host == H_OFFSET) {
            r->eax = (r->eax & ~0xFFu) | 0x0Fu, r->flags = 1;
            return 0;
        }
        if (live == max_locks) {
            r->eax = (r->eax & ~0xFFu) | 0x03u, r->flags = 1;
            return 0;
        }
        while (left) {
            const uint32_t k = left < 4096u - (at & 4095u) ? left : 4096u - (at & 4095u), p = phys_of(at);
            if (n && p == rp + rl)
                rl += k;
            else {
                if (n && n <= avail)
                    wr32(d + 16 + 8 * (n - 1), rp), wr32(d + 20 + 8 * (n - 1), rl);
                n++, rp = p, rl = k;
            }
            at += k, left -= k;
        }
        if (n > avail) {
            d[14] = (uint8_t)n, d[15] = (uint8_t)(n >> 8);
            r->eax = (r->eax & ~0xFFu) | 0x09u, r->flags = 1;
            return 0;
        }
        wr32(d + 16 + 8 * (n - 1), rp), wr32(d + 20 + 8 * (n - 1), rl);
        d[14] = (uint8_t)n, d[15] = (uint8_t)(n >> 8);
        live++;
        return 0;
    }
    r->eax = (r->eax & ~0xFFu) | 0x0Fu, r->flags = 1;
    return 0;
}

/* ---- the checks --------------------------------------------------------------------------------------------- */
#define PAGES 82                                /* (the Radeon's table, 64 KB ring, spare page, 256 KB vertex area) */
static vds_lock_t locks[PAGES + 8];
static uint32_t phys[PAGES + 8];

static int map(uint32_t lin, int pages, int *how)
{
    int i, k;
    memset(phys, 0, sizeof phys);
    k = vds_lock_map(lin, (uint32_t)pages * 4096u, locks, phys, PAGES + 8, how);
    if (k >= 0)
        for (i = 0; i < pages; i++)
            CHECK_EQ(phys[i], phys_of(lin + (uint32_t)i * 4096u));
    return k;
}

static void give_back(int k)
{
    vds_unlock_pages(locks, k);
    CHECK_EQ(live, 0);
}

static void setup(int h, int maxl, uint32_t sc)
{
    host = h, max_locks = maxl, scatter = sc, live = 0, sg_calls = lock_calls = 0;
    present = -1;                               /* (vds.c's: asked again) */
}

int unit_main(void)
{
    const uint32_t lin = 0x00011000u;
    int how, k;

    /* No VDS: linear = physical, nothing held */
    bda7b = 0;
    setup(H_EMM386, 1000, 0);
    k = map(lin, PAGES, &how);
    CHECK_EQ(k, 0); CHECK_EQ(how, VDS_MAP_NONE); CHECK_EQ(lock_calls, 0);
    CHECK_STR(vds_map_name(how), "none");
    give_back(k);

    bda7b = 0x20;
    /* EMM386's conventional memory: contiguous, one lock */
    setup(H_EMM386, 1000, 0);
    k = map(lin, PAGES, &how);
    CHECK_EQ(k, 1); CHECK_EQ(how, VDS_MAP_ONE); CHECK_EQ(sg_calls, 0); CHECK_EQ(live, 1);
    CHECK_STR(vds_map_name(how), "one");
    give_back(k);

    /* Contiguous elsewhere (a machine's one run of frames): one lock, the run's addresses */
    setup(H_OFFSET, 32, 0);
    k = map(lin, PAGES, &how);
    CHECK_EQ(k, 1); CHECK_EQ(how, VDS_MAP_ONE); CHECK_EQ(phys[0], 0x00811000u);
    give_back(k);

    /* A GLOS machine in pieces (runs of 3 pages, out of order: 28 runs, 82 pages), 32 locks: scatter/gather, one */
    setup(H_GLOS, 32, 3);
    k = map(lin, PAGES, &how);
    CHECK_EQ(k, 1); CHECK_EQ(how, VDS_MAP_SG); CHECK_EQ(sg_calls, 1); CHECK_EQ(live, 1);
    CHECK_STR(vds_map_name(how), "sg");
    give_back(k);
    /* ... with 31 locks already held elsewhere: still the one left */
    setup(H_GLOS, 1, 3);
    k = map(lin, PAGES, &how);
    CHECK_EQ(k, 1); CHECK_EQ(how, VDS_MAP_SG);
    give_back(k);
    /* ... with none left: refused, none held */
    setup(H_GLOS, 0, 3);
    k = map(lin, PAGES, &how);
    CHECK_EQ(k, -1); CHECK_EQ(live, 0);

    /* No 8105h, but the contiguous length said: by runs (runs of 8 pages: 11 locks for 82 pages) */
    setup(H_NOSG_HINT, 32, 8);
    k = map(lin, PAGES, &how);
    CHECK_EQ(how, VDS_MAP_RUNS); CHECK_EQ(k, 11); CHECK_EQ(live, 11);
    CHECK_STR(vds_map_name(how), "runs");
    give_back(k);
    /* ... more runs than locks: refused, none held */
    setup(H_NOSG_HINT, 32, 2);
    k = map(lin, PAGES, &how);
    CHECK_EQ(k, -1); CHECK_EQ(live, 0);
    /* ... 18 pages (the ring without the vertex area) in runs of 2, from page 17: 10 locks */
    setup(H_NOSG_HINT, 32, 2);
    k = map(lin, 18, &how);
    CHECK_EQ(how, VDS_MAP_RUNS); CHECK_EQ(k, 10);
    give_back(k);

    /* No 8105h, nothing said: a lock a page (vds_lock_pages), where there are enough */
    setup(H_NOSG_NOHINT, 1000, 4);
    k = map(lin, PAGES, &how);
    CHECK_EQ(how, VDS_MAP_PAGES); CHECK_EQ(k, PAGES); CHECK_EQ(live, PAGES);
    CHECK_STR(vds_map_name(how), "pages");
    give_back(k);
    setup(H_NOSG_NOHINT, 32, 4);
    k = map(lin, PAGES, &how);
    CHECK_EQ(k, -1); CHECK_EQ(live, 0);
    setup(H_NOSG_NOHINT, 32, 4);
    k = map(lin, 18, &how);
    CHECK_EQ(how, VDS_MAP_PAGES); CHECK_EQ(k, 18);
    give_back(k);

    /* One page: one lock whatever the host */
    setup(H_NOSG_NOHINT, 32, 1);
    k = map(lin, 1, &how);
    CHECK_EQ(k, 1); CHECK_EQ(how, VDS_MAP_ONE);
    give_back(k);

    /* DOS memory left as found: the DDS's block and nothing else (the EDDS given back) */
    CHECK_EQ(block_used[0] + block_used[1] + block_used[2] + block_used[3], 1);
    return unit_failures;
}
