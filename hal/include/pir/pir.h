/* pir.h - the program IR (docs: gl/docs/dx9.md, D2): vertex and fragment programs as an instruction list in the
 * shape of GL_ARB_vertex_program and GL_ARB_fragment_program, made by DOS-GL's fixed-function generators and (D7, D8)
 * its ARB parsers, run by the interpreter here (the soft renderer's path and the tests' reference) and compiled for a
 * card by its layer (hal/src/radeon/r500vs.c, hal/src/nvidia/nv40vp.c, ...). Pure C: no GL state, no registers.
 *
 * An instruction: an opcode, a destination (a file, an index, a write mask, saturate) and up to three sources (a
 * file, an index, a swizzle of x, y, z, w, 0 or 1, a negation per component; constants addressed relative to the
 * address register's x where rel is set). Constants are a table of four floats per entry, filled by the program's
 * maker (pir knows only their values). */
#ifndef PIR_H
#define PIR_H

#include <stdint.h>

enum { PIR_VERTEX, PIR_FRAGMENT };

enum pir_file { PIR_NONE, PIR_TEMP, PIR_INPUT, PIR_OUTPUT, PIR_CONST, PIR_ADDR };

/* The opcodes: GL_ARB_vertex_program's, then GL_ARB_fragment_program's own (SWZ is a MOV whose source swizzle holds
 * 0 or 1; SUB, XPD and the rest are kept as the programs give them: a card's compiler lowers what it lacks). */
enum pir_op {
    PIR_NOP, PIR_ABS, PIR_ADD, PIR_ARL, PIR_DP3, PIR_DP4, PIR_DPH, PIR_DST, PIR_EX2, PIR_EXP, PIR_FLR, PIR_FRC,
    PIR_LG2, PIR_LIT, PIR_LOG, PIR_MAD, PIR_MAX, PIR_MIN, PIR_MOV, PIR_MUL, PIR_POW, PIR_RCP, PIR_RSQ, PIR_SGE,
    PIR_SLT, PIR_SUB, PIR_XPD,
    PIR_CMP, PIR_COS, PIR_KIL, PIR_LRP, PIR_SCS, PIR_SIN, PIR_TEX, PIR_TXB, PIR_TXP,
    PIR_OP_COUNT
};

/* Swizzle selectors */
enum { PIR_X, PIR_Y, PIR_Z, PIR_W, PIR_ZERO, PIR_ONE };
#define PIR_SWZ_XYZW 0x3210u            /* (four 4-bit selectors, x's in the low nibble) */

/* Vertex program inputs (Mesa's numbering: conventional attributes, then the generic ones, which alias only
 * attribute 0, the position) and outputs */
enum {
    PIR_VI_POS = 0, PIR_VI_WEIGHT = 1, PIR_VI_NORMAL = 2, PIR_VI_COL0 = 3, PIR_VI_COL1 = 4, PIR_VI_FOG = 5,
    PIR_VI_TEX0 = 8, PIR_VI_GENERIC0 = 16, PIR_VI_COUNT = 32
};
enum {
    PIR_VO_HPOS = 0, PIR_VO_COL0 = 1, PIR_VO_COL1 = 2, PIR_VO_BCOL0 = 3, PIR_VO_BCOL1 = 4, PIR_VO_FOGC = 5,
    PIR_VO_PSIZ = 6, PIR_VO_TEX0 = 7, PIR_VO_CLIP0 = 15, PIR_VO_COUNT = 21
};
/* Fragment program inputs and outputs */
enum { PIR_FI_WPOS = 0, PIR_FI_COL0 = 1, PIR_FI_COL1 = 2, PIR_FI_FOGC = 3, PIR_FI_TEX0 = 4, PIR_FI_COUNT = 12 };
enum { PIR_FO_COLOR = 0, PIR_FO_DEPTH = 1, PIR_FO_COUNT = 2 };
/* Texture targets of TEX, TXB, TXP (the SHADOW ones: GL_ARB_fragment_program_shadow's, the texture's compare) */
enum { PIR_TEX_1D, PIR_TEX_2D, PIR_TEX_3D, PIR_TEX_CUBE, PIR_TEX_RECT, PIR_TEX_SHADOW1D, PIR_TEX_SHADOW2D,
       PIR_TEX_SHADOWRECT };

typedef struct {
    uint8_t file, rel;                  /* rel: constant index + the address register's x */
    int16_t index;
    uint16_t swz;                       /* PIR_SWZ_XYZW form */
    uint8_t neg;                        /* bit c: component c (after the swizzle) negated */
} pir_src;

typedef struct {
    uint8_t file, mask;                 /* mask bit c: component c written */
    int16_t index;
} pir_dst;

typedef struct {
    uint8_t op, sat;                    /* sat: the result clamped to 0..1 */
    uint8_t unit, target;               /* TEX, TXB, TXP */
    pir_dst d;
    pir_src s[3];
} pir_inst;

#define PIR_MAX_INST 1024
#define PIR_MAX_TEMPS 128               /* (after pir_alloc_temps: the most a card has) */
#define PIR_MAX_VTEMPS 1024             /* (before: a maker may take a fresh temp for every value) */
#define PIR_MAX_CONSTS 256

typedef struct {
    int kind;                           /* PIR_VERTEX or PIR_FRAGMENT */
    int n;                              /* instructions */
    int ntemps;                         /* temps used: 0 .. ntemps - 1 */
    int nconsts;                        /* constants the program reads: 0 .. nconsts - 1 */
    uint32_t inputs, outputs;           /* bit i: input i read, output i written */
    int uses_addr;
    pir_inst ins[PIR_MAX_INST];
} pir_prog;

/* ---- Making programs ------------------------------------------------------------------------------------------ */

void pir_init(pir_prog *p, int kind);
pir_src pir_s(int file, int index);                         /* .xyzw */
pir_src pir_sw(pir_src s, int x, int y, int z, int w);      /* swizzled again (selectors of s's own) */
pir_src pir_neg(pir_src s);                                 /* every component negated */
pir_src pir_scalar(pir_src s, int c);                       /* .cccc */
pir_dst pir_d(int file, int index, unsigned mask);
/* An instruction appended (sources unused: pass pir_s(PIR_NONE, 0)); its index, or -1 when the program is full */
int pir_emit(pir_prog *p, int op, pir_dst d, pir_src a, pir_src b, pir_src c);
int pir_emit_sat(pir_prog *p, int op, pir_dst d, pir_src a, pir_src b, pir_src c);
int pir_temp(pir_prog *p);                                  /* a fresh temp */
/* The sources an opcode reads (0-3) and whether it is scalar (reads its first source's first component) */
int pir_op_srcs(int op);
int pir_op_scalar(int op);
const char *pir_op_name(int op);

/* Temps renumbered by their live ranges (fewer registers: the NV40's fragment rate, the cards' limits); the
 * program's meaning unchanged. Returns ntemps. */
int pir_alloc_temps(pir_prog *p);
/* Instructions whose results nothing reads (not outputs, not KIL) removed; returns how many */
int pir_dead_code(pir_prog *p);

/* ---- Running programs ----------------------------------------------------------------------------------------- */

typedef struct pir_env {
    const float (*in)[4];               /* the inputs by number */
    float (*out)[4];                    /* the outputs by number (only those written are touched) */
    const float (*k)[4];                /* the constants */
    /* TEX, TXB, TXP: the sample of a unit at coordinates (TXP: already divided by q; TXB: bias in coords[3]) */
    void (*sample)(struct pir_env *e, int unit, int target, int op, const float coords[4], float out[4]);
    void *user;
    int killed;                         /* KIL met a negative component */
} pir_env;

/* Runs p over e; 0, or -1 for an instruction it cannot run */
int pir_run(const pir_prog *p, pir_env *e);

/* A fragment program over a 2x2 quad's four fragments at once (D8: 0 top left, 1 top right, 2 bottom left, 3 bottom
 * right), each instruction for all four, so TEX, TXB and TXP's sample has the four coordinates: their differences
 * are its derivatives (a dependent read's included). Pixels outside the primitive run too (helpers), unwritten by
 * their caller. KIL marks a pixel and it runs on for its neighbours' derivatives. */
typedef struct pir_quad {
    const float (*in[4])[4];
    float (*out[4])[4];
    const float (*k)[4];
    /* the four pixels' coordinates (TXP's already divided by q; TXB's bias in each's [3]) into their samples */
    void (*sample)(struct pir_quad *q, int unit, int target, int op, const float coords[4][4], float out[4][4]);
    void *user;
    unsigned killed;                    /* bit p: pixel p's KIL met a negative component */
} pir_quad;
int pir_run_quad(const pir_prog *p, pir_quad *q);
/* One instruction's arithmetic on already-read sources (the interpreter's core, for the cards' interpreters in the
 * tests): r = op(a, b, c) on four components */
void pir_eval(int op, const float a[4], const float b[4], const float c[4], float r[4]);

#endif
