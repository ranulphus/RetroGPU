/* r300fp.h - pir fragment programs as R300/R420 fragment-program words (D8; r300fp.c, after Mesa's r300 compiler, MIT) */
#ifndef RADEON_R300FP_H
#define RADEON_R300FP_H
#include "pir/pir.h"
#include <stdint.h>

#define R300FP_ALU 64                   /* the R300's limits (the R420 runs them as they are: no r390 mode yet) */
#define R300FP_TEX 32
#define R300FP_TEMPS 32
#define R300FP_CONSTS 32
#define R300FP_KRECT(u) (-2 - (u))              /* (D10b) a slot's kidx: rectangle unit u's (1/w, 1/h, 1, 1), the back end's */
#define R300FP_NODES 4
/* A SHADOW lookup's compare on a unit (GL_ARB_fragment_program_shadow; the R300 family's texture units have none, so
 * r300fp.c compares in the program after the lookup): R300FP_CMP_ON with the function (GL_NEVER .. GL_ALWAYS less
 * GL_NEVER) and the depth texture's mode (0 luminance, 1 intensity, 2 alpha); 0: no compare (the texel as the unit
 * gives it). The unit's texel then the depth in every channel (r300_unit_z's swizzle with its compare on). */
#define R300FP_CMP_ON 8u
#define R300FP_CMP(func, mode) (R300FP_CMP_ON | ((unsigned)(func) & 7u) | ((unsigned)(mode) & 3u) << 4)

typedef struct r300_fp_s {
    uint32_t alu[R300FP_ALU][4];        /* RGB address, RGB instruction, alpha address, alpha instruction */
    int nalu;
    uint32_t tex[R300FP_TEX];
    int ntex;
    int nodes;                          /* 1-4 */
    uint32_t code_addr[4];              /* US_CODE_ADDR_0..3, the nodes in the last ones as the chip runs them */
    uint32_t config;                    /* US_CONFIG: the nodes less one, the first node's textures */
    uint32_t code_offset;               /* US_CODE_OFFSET */
    int pixsize;                        /* US_PIXSIZE: the highest temp used */
    int nconst;                         /* constant slots: slot k the program's constant kidx[k], or klit[k] (kidx -1) */
    int16_t kidx[R300FP_CONSTS];
    float klit[R300FP_CONSTS][4];
    int8_t in_temp[PIR_FI_COUNT];       /* input i delivered by the rasteriser into this temp (-1: not read) */
    int nin;                            /* inputs delivered: temps 0 .. nin - 1, in in_temp's order */
    unsigned tex_units;
    int writes_depth;                   /* US_W_FMT: the depth from the program */
    unsigned shadow_units;              /* the units SHADOW lookups read (their compare compiled in) */
    const char *error;                  /* why it doesn't fit (NULL: it does) */
} r300_fp;

/* p (after pir_alloc_temps) into o: 0, or -1 (o->error says why: past the chip's limits, fragment.position). cmp:
 * each unit's compare for SHADOW lookups (R300FP_CMP, 16 units); NULL: the longest (NOTEQUAL), for a cost. A program
 * past four indirections is compiled again with its temps renamed and its instructions placed in the earliest node
 * each can take (programs that fit at once compile as they always have; those with SHADOW lookups in more than one
 * node take the way with fewer nodes). */
int r300_fp_compile_cmp(const pir_prog *p, const uint8_t *cmp, r300_fp *o);
int r300_fp_compile(const pir_prog *p, r300_fp *o);                 /* (cmp NULL) */
/* The constant slots' values: k the program's constants (its table) into out[slot] */
void r300_fp_consts(const r300_fp *o, const float (*k)[4], float out[R300FP_CONSTS][4]);

#endif
