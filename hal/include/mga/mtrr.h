/* Choosing a variable MTRR for a video card's frame buffer (Intel SDM vol. 3A, 11.11): the planning only, no
 * privileged instruction. The callers read the CPU's ranges and write the one chosen: the DJGPP port at ring 0
 * (hal/port/djgpp.c: CWSDPR0, the owner's choice of 2026-12-07) and WCSET.COM in real mode (tools/dos/wcset.c),
 * both on what GLOS's kernel does for its MTRR command (~/GLOS kernel/arch/mtrr.c, MIT).
 *
 * The rules, GLOS's:
 * - a range the BIOS set is never changed: a spare one (valid bit clear) is taken;
 * - any enabled range overlapping the frame buffer that isn't write-combining already, and covering it, stops
 *   the plan (overlapping types: UC wins over WC, and WC over WB is undefined; SDM 11.11.4.1);
 * - a range this can't read (a mask with holes) stops it too: nothing is risked;
 * - the range is a power of two at least 64 KB, aligned to its size (the hardware's rule). */
#ifndef MGA_MTRR_H
#define MGA_MTRR_H

#include <stdint.h>

#define MTRR_MSR_CAP        0x0FEu
#define MTRR_MSR_PHYSBASE0  0x200u      /* PHYSBASEn = 0x200 + 2n, PHYSMASKn = 0x201 + 2n */
#define MTRR_MSR_DEFTYPE    0x2FFu
#define MTRR_CAP_WC         (1u << 10)
#define MTRR_DEF_E          (1u << 11)
#define MTRR_MASK_VALID     (1u << 11)
#define MTRR_TYPE_UC        0u
#define MTRR_TYPE_WC        1u
#define MTRR_MAX_VAR        16u

typedef struct {
    uint64_t cap, def_type;             /* IA32_MTRRCAP, IA32_MTRR_DEF_TYPE */
    uint64_t base[MTRR_MAX_VAR], mask[MTRR_MAX_VAR];    /* PHYSBASEn, PHYSMASKn, as read */
    unsigned count;                     /* the variable ranges read: MTRRCAP's VCNT, at most 16 */
    unsigned phys_bits;                 /* CPUID 0x80000008's physical address width; 0 not known */
} mtrr_state;

typedef struct {
    unsigned reg;                       /* the variable range to write */
    uint64_t base, mask;                /* ... its PHYSBASE and PHYSMASK */
    uint32_t wc_base, wc_bytes;         /* the frame buffer's part made write-combining */
} mtrr_plan;

/* What mtrr_plan_wc found: 0 a spare range to write (plan filled), 1 write-combining already (by a range that
 * covers it: WCSET's, or a BIOS's; plan's wc_base/wc_bytes say which part), else why not. */
#define MTRR_PLAN_SET       0
#define MTRR_PLAN_ALREADY   1
#define MTRR_E_NOWC         (-1)        /* no MTRRs, MTRRs off, or WC not a type this CPU has */
#define MTRR_E_RANGE        (-2)        /* the frame buffer too small or not aligned to 64 KB */
#define MTRR_E_OVERLAP      (-3)        /* another type over it, or a range that can't be read */
#define MTRR_E_NOSPARE      (-4)        /* every variable range in use */

/* The part of phys..phys+bytes one range can cover: the largest power of two not above bytes rounded up to a
 * power of two, to which phys is aligned. 0 if under 64 KB. */
uint32_t mtrr_fb_span(uint32_t phys, uint32_t bytes);

/* The physical address width the masks are written with: the widest a valid range's mask shows, else the CPU's
 * (phys_bits), else 36 (SDM 11.11.2.3: P6 family). */
unsigned mtrr_width(const mtrr_state *s);

int mtrr_plan_wc(const mtrr_state *s, uint32_t phys, uint32_t bytes, mtrr_plan *p);

/* Text for a status, for the log. */
const char *mtrr_plan_text(int r);

/* A card already checked with its frame buffer write-combining (GLOS's automatic list, kernel/core/config.c's
 * wc_config, and DOS-GL's own checks since: docs/write-combining.md): the HAL's sys_wc_fb and WCSET.COM ask it. */
int mtrr_card_checked(unsigned vendor, unsigned device);

#endif
