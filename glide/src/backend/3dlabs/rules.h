/* rules.h - the Permedia 2 Glide back end's rules that need no card (glide/src/backend/3dlabs/rules.c; host-tested:
 * tests/unit/test_pm2glide.c): Glide's blend pair as one of the chip's blends or a recipe on them, and an alpha test
 * or the chroma key as the chroma test's bounds on the texel's alpha. */
#ifndef BACKEND_PM2_RULES_H
#define BACKEND_PM2_RULES_H
#include "glide/glide2.h"

/* The recipes (DOS-GL's recipe_of on the chip's 84, 81 and 16): off; black (ZERO, ZERO); 84 SRC_ALPHA,
 * ONE_MINUS_SRC_ALPHA; 81 ONE, ONE_MINUS_SRC_ALPHA; 16 ZERO, ONE; ADD (ONE, ONE: 81, the source's alpha 0); ADD_PM
 * (SRC_ALPHA, ONE: 81, the colour times its alpha, alpha 0); DARKEN (ZERO, ONE_MINUS_SRC_ALPHA: 84, black); DARKEN_INV
 * (ZERO, SRC_ALPHA: 84, black, alpha inverted); 84_INV (ONE_MINUS_SRC_ALPHA, SRC_ALPHA: 84, alpha inverted); HALF
 * (anything else, the colour modulates among them: a 50% blend). DST_ALPHA reads 1 (a 565 buffer has none). */
enum { PM2G_R_OFF, PM2G_R_BLACK, PM2G_R_84, PM2G_R_81, PM2G_R_16, PM2G_R_ADD, PM2G_R_ADD_PM, PM2G_R_DARKEN,
       PM2G_R_DARKEN_INV, PM2G_R_84_INV, PM2G_R_HALF };
int pm2g_recipe(GrAlphaBlendFnc_t src, GrAlphaBlendFnc_t dst);

int pm2g_cmp_pass(GrCmpFnc_t f, float a, float ref);

/* The chroma test's bounds on the texel's alpha (8 bits) for an alpha test (atest: func against ref, 0-255, of the
 * fragment's alpha, the texel's times af / 255) and the chroma key (keyed: the key's texels have alpha 0, dropped).
 * -1 the piece fails whole; else 0 with *mode 0 (off), 1 (pass inside [lo, hi]) or 2 (fail inside), and *approx 1
 * where the key and the test couldn't both be kept (NOTEQUAL with the key: the key alone). */
int pm2g_bounds(int atest, GrCmpFnc_t func, float ref, float af, int keyed, int *mode, int *lo, int *hi, int *approx);

#endif
