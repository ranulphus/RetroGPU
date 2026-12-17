/* vds.h - VDS (Virtual DMA Services 1.0, INT 4Bh): the physical address of DOS memory a card fetches by DMA.
 *
 * Without VDS a program's conventional memory is where it says (segment << 4 is the physical address): plain DOS
 * without a memory manager, GLOS's system VM (identity-mapped below 10FFFFh). Where VDS is present (BDA 0040:007B
 * bit 5, and its version call answers) it is not necessarily so: EMM386's pages, a GLOS native machine's frames
 * (GLOS, 2026-12-07). Every DMA path of the HAL (the Radeons' ring and GART, the Rage 128's ring, the Savage4's
 * command DMA, the G400's WARP rings and microcode) takes its addresses from here, and unlocks after the card has
 * stopped reading: a lock left when a GLOS machine ends keeps its frames out of the free pool (GLOS-NDOS vds-held). */
#ifndef MGA_VDS_H
#define MGA_VDS_H

#include <stdint.h>

typedef struct {
    uint32_t lin, bytes, phys;  /* the region, and its physical address (lin itself without VDS) */
    uint16_t id;                /* VDS's buffer ID (0: none) */
    uint8_t locked;             /* 1: VDS holds it (vds_unlock gives it back); 2: by scatter/gather (8105h), phys its
                                   first page's */
} vds_lock_t;

int vds_present(void);          /* 1 where VDS is present and answers */
/* lin .. lin + bytes (DOS memory) locked where it is contiguous physically: 0 and l->phys, else -1 (VDS's "not
 * contiguous" or a refusal; nothing held). No VDS: 0, l->phys = lin. */
int vds_lock(uint32_t lin, uint32_t bytes, vds_lock_t *l);
void vds_unlock(vds_lock_t *l);
/* Each 4 KB page of lin .. lin + bytes (lin page-aligned) locked on its own, for a GART's entries: phys[i] each
 * page's address; 0, or -1 with none left held. n pages at most max. */
int vds_lock_pages(uint32_t lin, uint32_t bytes, vds_lock_t *locks, uint32_t *phys, int max);
void vds_unlock_pages(vds_lock_t *locks, int n);
/* The same in as few of VDS's locks as it allows (a GLOS machine has 32 in all, kernel/vm/vds.h; a lock a page took
 * 82 for the Radeon's ring and vertex area, 2026-12-16): the whole region at once (8103h, where it is contiguous
 * physically: plain DOS's conventional memory under EMM386 or QEMM, a GLOS machine's one run of frames), else VDS's
 * scatter/gather (8105h: one lock, its runs listed), else its runs one by one (8103h each, as long as VDS answers each
 * is), else a lock a page (vds_lock_pages). The locks held in locks[], their number returned (0 without VDS:
 * phys[i] = lin + 4096 i), or -1 (VDS refused every way; none held); *how (may be NULL) the way, VDS_MAP_*; given
 * back by vds_unlock_pages(locks, n). */
enum { VDS_MAP_NONE, VDS_MAP_ONE, VDS_MAP_SG, VDS_MAP_RUNS, VDS_MAP_PAGES };
int vds_lock_map(uint32_t lin, uint32_t bytes, vds_lock_t *locks, uint32_t *phys, int max, int *how);
const char *vds_map_name(int how);     /* "none", "one", "sg", "runs", "pages" */
/* A lock held for the program's life (the G400's WARP rings and microcode): *phys its address; given back at exit by
 * vds_exit (DJGPP's atexit; the Open Watcom port's exit_dispatch calls it), after stop (the owner's DMA halted
 * without waiting: a hung card must not keep the exit waiting). 0, or -1 not contiguous (nothing held). */
int vds_lock_life(uint32_t lin, uint32_t bytes, uint32_t *phys, void (*stop)(void));
void vds_exit(void);

#endif
