/* rules.c - the Permedia 2 Glide back end's rules that need no card (rules.h) */
#include "backend/3dlabs/rules.h"
#include "mga/fp.h"

int pm2g_recipe(GrAlphaBlendFnc_t s, GrAlphaBlendFnc_t d)
{
    if (s == GR_BLEND_DST_ALPHA) s = GR_BLEND_ONE;
    else if (s == GR_BLEND_ONE_MINUS_DST_ALPHA || s == GR_BLEND_ALPHA_SATURATE) s = GR_BLEND_ZERO;
    if (d == GR_BLEND_DST_ALPHA) d = GR_BLEND_ONE;
    else if (d == GR_BLEND_ONE_MINUS_DST_ALPHA) d = GR_BLEND_ZERO;
    switch (s) {
    case GR_BLEND_ONE:
        if (d == GR_BLEND_ZERO) return PM2G_R_OFF;
        if (d == GR_BLEND_ONE_MINUS_SRC_ALPHA) return PM2G_R_81;
        if (d == GR_BLEND_ONE) return PM2G_R_ADD;
        break;
    case GR_BLEND_ZERO:
        if (d == GR_BLEND_ZERO) return PM2G_R_BLACK;
        if (d == GR_BLEND_ONE) return PM2G_R_16;
        if (d == GR_BLEND_ONE_MINUS_SRC_ALPHA) return PM2G_R_DARKEN;
        if (d == GR_BLEND_SRC_ALPHA) return PM2G_R_DARKEN_INV;
        break;
    case GR_BLEND_SRC_ALPHA:
        if (d == GR_BLEND_ONE_MINUS_SRC_ALPHA) return PM2G_R_84;
        if (d == GR_BLEND_ONE) return PM2G_R_ADD_PM;
        break;
    case GR_BLEND_ONE_MINUS_SRC_ALPHA:
        if (d == GR_BLEND_SRC_ALPHA) return PM2G_R_84_INV;
        break;
    default:
        break;
    }
    return PM2G_R_HALF;
}

int pm2g_cmp_pass(GrCmpFnc_t f, float a, float ref)
{
    switch (f) {
    case GR_CMP_NEVER: return 0;
    case GR_CMP_LESS: return a < ref;
    case GR_CMP_EQUAL: return a == ref;
    case GR_CMP_LEQUAL: return a <= ref;
    case GR_CMP_GREATER: return a > ref;
    case GR_CMP_NOTEQUAL: return a != ref;
    case GR_CMP_GEQUAL: return a >= ref;
    default: return 1;
    }
}

int pm2g_bounds(int atest, GrCmpFnc_t func, float ref, float af, int keyed, int *mode, int *lo, int *hi, int *approx)
{
    double r = ref;
    *mode = 0, *lo = 0, *hi = 255, *approx = 0;
    if (atest) {
        if (af <= 0.0f) {               /* (the fragment's alpha 0 whatever the texel) */
            if (!pm2g_cmp_pass(func, 0.0f, ref))
                return -1;
            atest = 0;
        } else
            r = (double)ref * 255.0 / (double)af;
    }
    if (atest) {
        /* (the texel's alpha t passes when t x af / 255 compares so with ref: t against r = ref x 255 / af; a
           reference between two integers is rounded the way the compare needs) */
        *mode = 1;
        switch (func) {
        case GR_CMP_NEVER: return -1;
        case GR_CMP_LESS: *hi = (int)-mga_floor(-r) - 1; break;
        case GR_CMP_LEQUAL: *hi = (int)mga_floor(r); break;
        case GR_CMP_GREATER: *lo = (int)mga_floor(r) + 1; break;
        case GR_CMP_GEQUAL: *lo = (int)-mga_floor(-r); break;
        case GR_CMP_EQUAL: *lo = *hi = (int)mga_floor(r + 0.5); break;
        case GR_CMP_NOTEQUAL: *lo = *hi = (int)mga_floor(r + 0.5), *mode = 2; break;
        default: *mode = 0; break;
        }
        if (*lo < 0) *lo = 0;
        if (*hi > 255) *hi = 255;
    }
    if (keyed) {
        if (*mode == 2) {
            *approx = 1;                /* (NOTEQUAL and the key: the key alone) */
            *mode = 1, *lo = 1, *hi = 255;
        } else {
            if (*mode == 0)
                *lo = 0, *hi = 255;
            *mode = 1;
            if (*lo < 1)
                *lo = 1;
        }
    }
    if (*mode == 1 && *lo > *hi)
        return -1;                      /* (nothing passes) */
    if (*mode == 1 && *lo == 0 && *hi == 255)
        *mode = 0;                      /* (everything passes) */
    if (*mode == 2 && (*lo > 255 || *hi < 0))
        *mode = 0;
    return 0;
}
