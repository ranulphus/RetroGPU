/* randprog.h - random pir vertex programs for the cards' compilers' tests (test_nv40vp.c, test_r500vs.c): every
 * vertex opcode, sources of temps already written, inputs (conventional attributes 0-5 and texture sets 0-3) and
 * constants (16; constant 15 a positive scalar, POW's base) with x .. w, 0 and 1 selectors and mixed negations, the
 * last three instructions to outputs (the clip distances and FOGC as x alone; DST and XPD made MADs there). The
 * random state is ffstate.h's. */
#ifndef RANDPROG_H
#define RANDPROG_H
#include "pir/pir.h"

static void rand_vprog(pir_prog *pp, float k[16][4])
{
#define p (*pp)
    static const int ops[] = { PIR_ABS, PIR_ADD, PIR_SUB, PIR_MUL, PIR_MAD, PIR_DP3, PIR_DP4, PIR_DPH, PIR_DST,
                               PIR_MIN, PIR_MAX, PIR_SLT, PIR_SGE, PIR_FRC, PIR_FLR, PIR_RCP, PIR_RSQ, PIR_EX2, PIR_LG2,
                               PIR_POW, PIR_EXP, PIR_LOG, PIR_LIT, PIR_XPD, PIR_SIN, PIR_COS, PIR_MOV };
    int i, c;
    {
        const int nins = 3 + ri(30);
        int defined[16] = { 0 }, ndef = 0;
        pir_init(&p, PIR_VERTEX);
        for (i = 0; i < 16; i++)
            for (c = 0; c < 4; c++)
                k[i][c] = rr(-2, 2);
        for (i = 0; i < nins; i++) {
            const int op = ops[ri((int)(sizeof ops / sizeof ops[0]))];
            pir_src s[3];
            int j, out = i >= nins - 3, dt = ri(12);
            unsigned m;
            for (j = 0; j < 3; j++) {
                int f = ri(3), q;
                if (f == 0 && !ndef)
                    f = 1;
                if (f == 0) {
                    int pick = ri(ndef);
                    for (q = 0; q < 12; q++)
                        if (defined[q] && !pick--)
                            break;
                    s[j] = pir_s(PIR_TEMP, q);
                } else
                    s[j] = pir_s(f == 1 ? PIR_INPUT : PIR_CONST, f == 1 ? (ri(2) ? ri(6) : 8 + ri(4)) : ri(16));
                s[j] = pir_sw(s[j], ri(6), ri(6), ri(6), ri(6));    /* (x .. w, 0 and 1) */
                if (ri(3) == 0)
                    s[j].neg = (uint8_t)ri(16);
                if (op == PIR_POW && j == 0)    /* (POW of a positive base: ARB leaves the rest undefined) */
                    s[j] = pir_sw(pir_s(PIR_CONST, 15), PIR_X, PIR_X, PIR_X, PIR_X);
            }
            m = 1u + (unsigned)ri(15);
            if (op == PIR_XPD)
                m &= 7u, m = m ? m : 1u;
            if (out) {
                static const int outs[] = { PIR_VO_HPOS, PIR_VO_COL0, PIR_VO_BCOL0, PIR_VO_TEX0, PIR_VO_TEX0 + 3,
                                            PIR_VO_FOGC, PIR_VO_CLIP0 + 1, PIR_VO_CLIP0 + 4 };
                const int o = outs[ri(8)];
                if (o == PIR_VO_FOGC || o >= PIR_VO_CLIP0)
                    m = 1u;
                pir_emit(&p, op == PIR_DST || op == PIR_XPD ? PIR_MAD : op, pir_d(PIR_OUTPUT, o, m), s[0], s[1], s[2]);
            } else {
                if (!defined[dt])
                    m = op == PIR_XPD ? 7u : 15u;
                pir_emit(&p, op, pir_d(PIR_TEMP, dt, m), s[0], s[1], s[2]);
                if (!defined[dt] && op != PIR_XPD)
                    defined[dt] = 1, ndef++;
            }
        }
        k[15][0] = k[15][1] = k[15][2] = k[15][3] = rr(0.3f, 2);
        p.nconsts = 16;
    }
    pir_alloc_temps(&p);
#undef p
}
#endif
