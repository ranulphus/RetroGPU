/* sisref.h - the SiS 6326 3D probes' reference (SISTRI0, SISTRI; docs/sis6326.md SI2): VTRI's OpenGL rules
 * (tests/virge/vtri.c) carried to the 6326's pipeline. A pixel is drawn when its centre is inside the triangle (on
 * an edge: the top-left rule); each attribute is the plane through the vertices at that centre (texture coordinates
 * perspective-correct when asked); textures sampled as OpenGL samples them (NEAREST, LINEAR, the level from the
 * footprint, wrap, mirror or clamp to the edge); then the environment, fog by the vertices' factors, the alpha
 * test, the Z test, blending by the chip's factor codes, and the colour truncated to 565 or 555. Pixels a hair from
 * a decision (Z within 2, alpha within 4: the chip's interpolation is a few units off on thin triangles) are left
 * out of the comparison. */
#ifndef SISREF_H
#define SISREF_H
#include <stdint.h>

typedef struct { double x, y, z, w, r, g, b, a, f, u, v; } sr_vertex;   /* colours and f 0..255 */

typedef struct {
    int bpp;                        /* 16 (565) or 15 (555) */
    double centre;                  /* where a pixel is sampled, in vertex coordinates: 0.5 (OpenGL's) or 0 */
    int ztest, zfunc, zwrite;       /* the chip's codes (SIS_Z_*) */
    int zscale;                     /* Z16 = floor(z x zscale), 65535 or 65536 (clamped) */
    int blend, src, dst;            /* SIS_BF_*; BOTH_(INV_)SRC_ALPHA as the source set the destination's too
                                       (Direct3D's: the P3 showed it) */
    int dst_alpha;                  /* the destination's alpha for DST_ALPHA and friends: 255 (OpenGL's for 565, the
                                       layer's remap) or 0 (the chip's own reading, sis_3d_blend_raw) */
    int atest, afunc, aref;
    int fog, fog_inverted;          /* inverted: 255 = all fog */
    uint32_t fogc;
    int flat;                       /* vertex c's colour */
    /* chip_span: the chip's span start as the P3 showed it (sis6326.h, tri.c): each row's attributes from the long
     * edge's values at the first pixel in the scan direction, no sub-pixel step (colour, alpha, fog, V, and the
     * perspective's w: by the scan direction; U (u w): from the side where it grows, whichever way the span runs, so
     * always low by up to |dU/dx|). chip_bias: the layer's sis_3d_xy_bias (the chip's coordinates are the vertices'
     * plus it). centre_fix: with chip_span, the layer's sis_3d_span_fix centring: 1 as the layer sends it (colour and
     * fog bytes rounded and clamped), 2 unrounded (for fitting); OpenGL's reference never has it. */
    int chip_span, centre_fix;
    double chip_bias;
    /* lod_rule, the level of detail's footprint: 0 the chip's with chip_span (7), else OpenGL's (8); for fitting:
     * 1 the longer sum |du| + |dv|, 2 the largest single step, 3 the area's root, 4 x's step, 5 y's, 6 the
     * shorter, 7 the chip's (sis6326.h: max(|du/dx|, |dv/dx|), log2 as exponent plus mantissa less one), 8
     * OpenGL's (the longer of the x and y steps). lod_sel a bias on lambda: 0 none, 1 -0.5, 2 +0.5, 3 -1, 4 +1 */
    int lod_rule, lod_sel;
    int tex, env, lw, lh, levels, mag_linear, min_filter, wrap_u, wrap_v, persp, has_alpha;
    uint32_t *texel[10];            /* each level as ARGB8888, rows of its width */
} sr_state;

typedef struct { long drawn, cover, colour, hist[4], expected; char first[128]; } sr_result;
/* (expected: the reference's drawn pixels; a case drawing nothing passes when the card drew nothing either) */

extern sr_state sr;
extern uint16_t *sr_col, *sr_z;
extern uint8_t *sr_mask;            /* 0 not drawn, 1 drawn, 2 either (a hair from a decision) */
extern int sr_w, sr_h;

int  sr_init(int w, int h);
void sr_reset(int bpp);             /* every state off, bpp 16 or 15; the pixel centre and Z scale kept */
void sr_clear(uint16_t colour, uint16_t z);
void sr_tri(const sr_vertex *a, const sr_vertex *b, const sr_vertex *c);
uint16_t sr_pack(double r, double g, double b);
/* The card's pixels (fb, pitch bytes) against the reference: coverage, and colours more than tol steps out */
void sr_compare(const volatile uint8_t *fb, int pitch, int tol, sr_result *out);

#endif
