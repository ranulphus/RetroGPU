/* vds.c - VDS (Virtual DMA Services 1.0, INT 4Bh) for the HAL's DMA paths: hal/include/mga/vds.h. Through the port's
 * real-mode interrupt call (sys_rm_int) with the DMA descriptor (DDS) in a small block of DOS memory, so every port
 * has it alike; the ports without real mode (GLOS's kernel, the host, Linux) find no VDS and keep the identity rule.
 *
 * The DDS (the VDS 1.0 specification): +0 region size (dword), +4 offset (dword), +8 segment (word), +0Ah buffer ID
 * (word), +0Ch physical address (dword). 8103h locks (DX bit 2: no buffer of VDS's: a card reads the region again and
 * again, and writes some), 8104h unlocks; CF set on failure, AL the reason (01h: not contiguous). */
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

static int call(uint32_t ax, uint32_t dx, vds_lock_t *l)
{
    sys_rmregs r;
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
    if (sys_rm_int(0x4B, &r) != 0 || (r.flags & 1u))
        return -1;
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
