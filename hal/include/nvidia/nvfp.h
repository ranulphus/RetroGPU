/* nvfp.h - pir fragment programs as NV30/NV40 fragment-program words (D8; nvfp.c, after Mesa's nvfx_fragprog.c, MIT) */
#ifndef TNT2_NVFP_H
#define TNT2_NVFP_H
#include "pir/pir.h"
#include <stdint.h>

#define TNT2_NVFP_WORDS 8192            /* words: instructions of four, each constant's four after its instruction */
#define TNT2_NVFP_KMAX 1024             /* constant blocks */
#define TNT2_NVFP_K_HEIGHT 0xFFFFu      /* a block holding (1, -1, the window's height, 0): fragment.position's y flip */

typedef struct {
    uint32_t w[TNT2_NVFP_WORDS];
    int n;                              /* words used, the closing instruction included */
    int insns;                          /* instructions (the native count) */
    int regs;                           /* registers declared (FP_CONTROL's count: the highest used + 1) */
    unsigned tex_units;                 /* units read, a bit each */
    uint32_t control;                   /* FP_CONTROL's own bits: KIL used (bit 7), depth written (0xe) */
    int wpos;                           /* fragment.position read: COORD_CONVENTIONS' origin inverted for GL's (window
                                         * rows down), as Mesa sets it */
    int nk;                             /* constant blocks to fill: words k_off[i] .. + 3 get constant k_idx[i] */
    uint16_t k_off[TNT2_NVFP_KMAX], k_idx[TNT2_NVFP_KMAX];
} tnt2_nvfp;

/* p (after pir_alloc_temps) into o for the NV30 (nv40 0) or the NV40 (1): 0, or -1 when it exceeds the chip's
 * registers or instructions (o->insns, o->regs say by how much) */
int tnt2_nvfp_compile(const pir_prog *p, int nv40, tnt2_nvfp *o);
/* The constant blocks' values: k the program's constants (its table), height the window's (fragment.position) */
void tnt2_nvfp_fill(tnt2_nvfp *o, const float (*k)[4], float height);

#endif
