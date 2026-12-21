/* vds.c - VDS (Virtual DMA Services 1.0, INT 4Bh) for the HAL's DMA paths: hal/include/mga/vds.h. Through the port's
 * real-mode interrupt call (sys_rm_int) with the DMA descriptor (DDS) in a small block of DOS memory, so every port
 * has it alike; the ports without real mode (GLOS's kernel, the host, Linux) find no VDS and keep the identity rule.
 *
 * The DDS (the VDS 1.0 specification): +0 region size (dword), +4 offset (dword), +8 segment (word), +0Ah buffer ID
 * (word), +0Ch physical address (dword). 8103h locks (DX bit 2: no buffer of VDS's: a card reads the region again and
 * again, and writes some), 8104h unlocks; CF set on failure, AL the reason (01h: not contiguous, the DDS's size then
 * the bytes from the region's start that are). The EDDS of 8105h's scatter/gather lock (8106h unlocks): the DDS's
 * first ten bytes, +0Ch the entries there is room for (word), +0Eh the entries used (word), from +10h the entries, a
 * region each (DX bit 6 clear): its physical address and its size (dwords). */
#include "mga/types.h"
#include "mga/sys.h"
#include "mga/vds.h"
#include <string.h>

static int present = -1;
static uint8_t *dds;
static uint16_t dds_seg;

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v, p[1] = (uint8_t)(v >> 8), p[2] = (uint8_t)(v >> 16), p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

int vds_present(void)
{
    if (present < 0) {
        const volatile uint8_t *bda = (const volatile uint8_t *)sys_real_ptr(0x40, 0x7B);
        present = 0;
        if (bda && (*bda & 0x20)) {
            sys_rmregs r;
            memset(&r, 0, sizeof r);
            r.eax = 0x8102u;                    /* (Get Version: a bit left by something gone answers nothing) */
            if (sys_rm_int(0x4B, &r) == 0 && !(r.flags & 1u))
                present = 1;
        }
    }
    return present;
}

static uint32_t fail_al, fail_size;     /* (the last call refused: AL, and the DDS's size as VDS left it) */

static int call(uint32_t ax, uint32_t dx, vds_lock_t *l)
{
    sys_rmregs r;
    fail_al = 0xFFu, fail_size = 0;
    if (!dds && !(dds = (uint8_t *)sys_dos_alloc(16, &dds_seg)))
        return -1;
    memset(dds, 0, 16);
    put32(dds, l->bytes);
    put32(dds + 4, l->lin & 15u);
    dds[8] = (uint8_t)(l->lin >> 4), dds[9] = (uint8_t)(l->lin >> 12);
    dds[10] = (uint8_t)l->id, dds[11] = (uint8_t)(l->id >> 8);
    put32(dds + 12, l->phys);
    memset(&r, 0, sizeof r);
    r.eax = ax, r.edx = dx, r.es = dds_seg, r.edi = 0;
    if (sys_rm_int(0x4B, &r) != 0)
        return -1;
    if (r.flags & 1u) {
        fail_al = r.eax & 0xFFu, fail_size = get32(dds);
        return -1;
    }
    l->phys = get32(dds + 12);
    l->id = (uint16_t)(dds[10] | dds[11] << 8);
    return 0;
}

int vds_lock(uint32_t lin, uint32_t bytes, vds_lock_t *l)
{
    l->lin = lin, l->bytes = bytes, l->phys = lin, l->id = 0, l->locked = 0;
    if (!vds_present())
        return 0;
    if (call(0x8103u, 0x0004u, l) != 0) {
        l->phys = lin;
        return -1;
    }
    l->locked = 1;
    return 0;
}

void vds_unlock(vds_lock_t *l)
{
    if (!l->locked)
        return;
    if (l->locked == 2) {                       /* (8106h: the EDDS's region; no entries room nor used) */
        vds_lock_t e = *l;
        e.id = 0, e.phys = 0;
        (void)call(0x8106u, 0, &e);
    } else
        (void)call(0x8104u, 0, l);
    l->locked = 0;
}

int vds_lock_pages(uint32_t lin, uint32_t bytes, vds_lock_t *locks, uint32_t *phys, int max)
{
    const int n = (int)((bytes + 4095u) / 4096u);
    int i;
    if (n > max)
        return -1;
    for (i = 0; i < n; i++) {
        if (vds_lock(lin + (uint32_t)i * 4096u, 4096u, &locks[i]) != 0) {
            vds_unlock_pages(locks, i);
            return -1;
        }
        phys[i] = locks[i].phys;
    }
    return 0;
}

void vds_unlock_pages(vds_lock_t *locks, int n)
{
    int i;
    for (i = 0; i < n; i++)
        vds_unlock(&locks[i]);
}

/* 8105h for n pages from lin (page-aligned): one lock, each page's address from the runs VDS lists. 0, or -1 with
 * nothing held: refused, or an answer that doesn't describe the region in whole pages (given back). */
static MGA_COLD_ONCE int sg_lock(uint32_t lin, int n, vds_lock_t *l, uint32_t *phys)
{
    const uint32_t ebytes = 16u + 8u * (uint32_t)n;
    uint16_t seg;
    uint8_t *e = (uint8_t *)sys_dos_alloc(ebytes, &seg);
    sys_rmregs r;
    uint32_t i, used, k = 0;
    int ok;
    if (!e)
        return -1;
    memset(e, 0, ebytes);
    put32(e, (uint32_t)n * 4096u);
    put32(e + 4, lin & 15u);
    e[8] = (uint8_t)(lin >> 4), e[9] = (uint8_t)(lin >> 12);
    e[12] = (uint8_t)n, e[13] = (uint8_t)(n >> 8);
    memset(&r, 0, sizeof r);
    r.eax = 0x8105u, r.edx = 0, r.es = seg, r.edi = 0;
    if (sys_rm_int(0x4B, &r) != 0 || (r.flags & 1u)) {
        sys_dos_free(e);
        return -1;
    }
    used = (uint32_t)e[14] | (uint32_t)e[15] << 8;
    ok = used >= 1u && used <= (uint32_t)n;
    for (i = 0; ok && i < used; i++) {
        uint32_t p = get32(e + 16u + 8u * i), b = get32(e + 20u + 8u * i);
        if ((p & 4095u) || (b & 4095u) || !b || k + b / 4096u > (uint32_t)n) {
            ok = 0;
            break;
        }
        for (; b; b -= 4096u, p += 4096u)
            phys[k++] = p;
    }
    sys_dos_free(e);
    l->lin = lin, l->bytes = (uint32_t)n * 4096u, l->phys = phys[0], l->id = 0, l->locked = 2;
    if (!ok || k != (uint32_t)n) {
        vds_unlock(l);
        return -1;
    }
    return 0;
}

/* Runs by 8103h: the rest of the region asked for at each step, VDS's answer (01h, and the bytes that are
 * contiguous) taken as the run. The locks used, or -1 with none held: an answer that names no run, more runs than
 * max, a refusal. */
static MGA_COLD_ONCE int lock_runs(uint32_t lin, int n, vds_lock_t *locks, uint32_t *phys, int max)
{
    int k = 0, i = 0, j, pages;
    while (i < n) {
        uint32_t want = (uint32_t)(n - i) * 4096u;
        const uint32_t at = lin + (uint32_t)i * 4096u;
        if (k == max)
            break;
        if (vds_lock(at, want, &locks[k]) != 0) {
            const uint32_t most = fail_size & ~4095u;
            if (fail_al != 0x01u || !most || most >= want || vds_lock(at, most, &locks[k]) != 0)
                break;
            want = most;
        }
        pages = (int)(want / 4096u);
        for (j = 0; j < pages; j++)
            phys[i + j] = locks[k].phys + (uint32_t)j * 4096u;
        i += pages, k++;
    }
    if (i == n)
        return k;
    vds_unlock_pages(locks, k);
    return -1;
}

MGA_COLD_ONCE int vds_lock_map(uint32_t lin, uint32_t bytes, vds_lock_t *locks, uint32_t *phys, int max, int *how)
{
    const int n = (int)((bytes + 4095u) / 4096u);
    int i, k = -1, way = VDS_MAP_NONE;
    if (!vds_present()) {
        for (i = 0; i < n; i++)
            phys[i] = lin + (uint32_t)i * 4096u;
        k = 0;
    } else if (n < 1 || max < 1)
        k = -1;
    else if (vds_lock(lin, (uint32_t)n * 4096u, &locks[0]) == 0) {
        for (i = 0; i < n; i++)
            phys[i] = locks[0].phys + (uint32_t)i * 4096u;
        k = 1, way = VDS_MAP_ONE;
    } else if (n > 1 && sg_lock(lin, n, &locks[0], phys) == 0)
        k = 1, way = VDS_MAP_SG;
    else if (n > 1 && (k = lock_runs(lin, n, locks, phys, max)) >= 0)
        way = VDS_MAP_RUNS;
    else if (vds_lock_pages(lin, (uint32_t)n * 4096u, locks, phys, max) == 0)
        k = n, way = VDS_MAP_PAGES;
    else
        k = -1;
    if (how)
        *how = way;
    return k;
}

MGA_COLD_ONCE const char *vds_map_name(int how)
{
    return how == VDS_MAP_ONE ? "one" : how == VDS_MAP_SG ? "sg" : how == VDS_MAP_RUNS ? "runs"
         : how == VDS_MAP_PAGES ? "pages" : "none";
}

#define LIFE_MAX 4
static struct { vds_lock_t l; void (*stop)(void); } life[LIFE_MAX];
static int life_n, life_hooked;

int vds_lock_life(uint32_t lin, uint32_t bytes, uint32_t *phys, void (*stop)(void))
{
    vds_lock_t l;
    if (vds_lock(lin, bytes, &l) != 0)
        return -1;
    *phys = l.phys;
    if (!l.locked)
        return 0;                               /* (no VDS: nothing to give back) */
    if (life_n == LIFE_MAX) {
        vds_unlock(&l);
        return -1;
    }
    life[life_n].l = l, life[life_n].stop = stop;
    life_n++;
    if (!life_hooked++)
        sys_wc_at_exit(vds_exit);               /* (DJGPP's atexit; Open Watcom's exit_dispatch calls vds_exit) */
    return 0;
}

void vds_exit(void)
{
    int i;
    for (i = 0; i < life_n; i++)
        if (life[i].stop)
            life[i].stop();
    for (i = 0; i < life_n; i++)
        vds_unlock(&life[i].l);
    life_n = 0;
}
