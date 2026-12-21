/* test_radeon_chipid.c - chip.c's radeon_chip_by_id (hal/src/radeon/chip.c; radeon.h) against radeon.h's list, the
 * table the Radeon's GLOS window (radeon_glwin.c) reads since W5 dropped its own copy of the list's names: every ID the
 * list has gives its name and flags exactly (the names character for character, the flags as the copy kept them: each
 * below 1 << 16, the copy's rule), and an ID it hasn't gives NULL with *flags left alone. chip.c linked whole, its
 * platform and the rest of its layer stubbed (none of them called). */
#include "unit.h"
#include <stdint.h>
#include <string.h>
#include "radeon/radeon.h"
#include "mga/sys.h"

/* ---- What chip.c links to (never called here) */
unsigned radeon_recovers;
int radeon_cp_running(void) { return 0; }
void radeon_cp_reg(uint32_t reg, uint32_t v) { (void)reg, (void)v; }
void radeon_cp_flush(void) {}
int radeon_cp_idle_wait(uint32_t timeout_us) { (void)timeout_us; return 0; }
void radeon_cp_stop(void) {}
int radeon_sync(uint32_t timeout_us) { (void)timeout_us; return 0; }
int radeon_engine_reset(void) { return 0; }
int radeon_engine_recover(void) { return 0; }
uint8_t sys_inb(uint16_t port) { (void)port; return 0xFF; }
uint32_t sys_inl(uint16_t port) { (void)port; return 0xFFFFFFFFu; }
void sys_outl(uint16_t port, uint32_t v) { (void)port, (void)v; }
volatile void *sys_map_phys(uint32_t phys, uint32_t size) { (void)phys, (void)size; return NULL; }
void sys_unmap_phys(volatile void *p, uint32_t size) { (void)p, (void)size; }
int sys_rm_int(uint8_t intno, sys_rmregs *r) { (void)intno, (void)r; return -1; }
void *sys_dos_alloc(uint32_t bytes, uint16_t *rm_segment) { (void)bytes, (void)rm_segment; return NULL; }
int sys_wc_fb(uint32_t phys, uint32_t bytes, unsigned vendor, unsigned device)
{
    (void)phys, (void)bytes, (void)vendor, (void)device;
    return -1;
}
void *sys_real_ptr(uint16_t seg, uint16_t off) { (void)seg, (void)off; return NULL; }
void sys_delay_us(uint32_t us) { (void)us; }
uint32_t sys_time_us(void) { static uint32_t t; return t += 10; }

static const struct { unsigned id, flags; const char *name; } list[] = {
#define CHIP_ENTRY(i, f, n) { i, f, n },
    RADEON_CHIP_LIST(CHIP_ENTRY)
#undef CHIP_ENTRY
};

int unit_main(void)
{
    unsigned k, j, flags;
    const char *n;
    for (k = 0; k < sizeof list / sizeof list[0]; k++) {
        for (j = 0; j < k && list[j].id != list[k].id; j++)
            ;
        if (j < k)
            continue;                           /* (an ID listed twice: its first, as before) */
        flags = 0xDEADu;
        n = radeon_chip_by_id(list[k].id, &flags);
        CHECK(n != NULL);
        if (!n)
            continue;
        CHECK_STR(n, list[k].name);
        CHECK_EQ(flags, list[k].flags);
        CHECK(flags <= 0xFFFFu);
        CHECK(strlen(n) < 40);                  /* (the copy's char[40]: none cut) */
    }
    CHECK(k > 40);
    for (k = 0; k < 0x10000u; k += 0x101u) {    /* (IDs the list hasn't: NULL, *flags left) */
        for (j = 0; j < sizeof list / sizeof list[0] && list[j].id != k; j++)
            ;
        if (j < sizeof list / sizeof list[0])
            continue;
        flags = 0xDEADu;
        CHECK(radeon_chip_by_id(k, &flags) == NULL);
        CHECK_EQ(flags, 0xDEADu);
    }
    return 0;
}
