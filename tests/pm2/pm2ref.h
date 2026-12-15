/* pm2ref.h - the Permedia 2 3D probes' reference (PM2TRI0, PM2TRI; docs/permedia2.md, PM2): VTRI's OpenGL rules
 * (tests/virge/vtri.c) and the SiS 6326 lane's reference (tests/sis6326/sisref.c) carried to the Permedia 2's
 * pipeline as TI's Programmer's Reference describes it: a pixel drawn when its sample point is inside the triangle
 * (on an edge: the top-left rule); each attribute the plane through the vertices there (texture coordinates
 * perspective-correct); one map, no mipmaps, NEAREST or LINEAR, clamp, repeat or mirror; the chroma test on the
 * texel; then the RGB application (MODULATE, DECAL, COPY), fog by the vertices' index (C = f Ci + (1 - f) Cfog),
 * the stencil (one bit) and depth tests, blending by GLINT's factor codes, the colour truncated to 565. Alpha by a
 * rule: OpenGL's plane, or flat (TI 5.11: "Alpha is not interpolated", which vertex's is the card's to say). Every
 * convention the references leave open is a field, so the probes can fit the card's. Pixels a hair from a decision
 * (Z within 2, the chroma bounds within 1) are left out of the comparison. */
#ifndef PM2REF_H
#define PM2REF_H
#include <stdint.h>

typedef struct { double x, y, z, q, r, g, b, a, f, u, v; } pr_vertex;  /* colours 0..255, f 0..1, u v in maps */

typedef struct {
    double centre;                  /* where a pixel is sampled: 0.5 (OpenGL's) or 0 */
    int ztest, zfunc, zwrite;       /* PM2_Z_* */
    double zscale;                  /* the stored Z = floor(z x zscale), at most zmax: 65536 (Z16) or 32768 (Z15),
                                       the tualatin's zrange */
    uint32_t zmax;                  /* 65535 (Z16) or 32767 (Z15) */
    int stencil;                    /* Z15 + S1: the stencil bit 15 of the localbuffer word */
    int stest, sfunc, sref, sfail, dpfail, dppass;
    int blend, bsrc, bdst;          /* GLINT's codes (PM2_BS_*, PM2_BD_*) */
    int fog;
    uint32_t fogc;                  /* 0xRRGGBB */
    int flat;                       /* vertex c's colour */
    int alpha_rule;                 /* 0 OpenGL's plane; flat: 1 vertex c's, 2 vertex a's, 3 the top's (least y: the
                                       card's, PM2TRI's alpha-rule), 4 the bottom's, 5 the middle's (by y) */
    int round;                      /* the colour to 565: 0 truncated, 1 rounded */
    int tex, env, lw, lh, linear, wrap_s, wrap_t, persp;
    double near_off[2], lin_off[2]; /* texels added to s (0) and t (1) before NEAREST's floor (0) and LINEAR's
                                       (-0.5: OpenGL's) */
    double tex_c[2];                /* where the texture is sampled in the pixel, x and y (-1: at the centre's) */
    const uint32_t *texel;          /* the map as ARGB8888, rows of its width */
    int chroma, chroma_reject;      /* PM2's chroma test on the texel (1 pass inside, 2 fail inside) */
    uint32_t clo, chi;              /* ARGB, inclusive */
} pr_state;

typedef struct { long drawn, cover, colour, hist[4], expected; char first[128]; } pr_result;

extern pr_state pr;
extern uint16_t *pr_col;            /* RGB565 */
extern uint16_t *pr_lb;             /* the localbuffer words (Z16, or Z15 and the stencil in bit 15) */
extern uint8_t *pr_mask;            /* 0 not drawn, 1 drawn, 2 either (a hair from a decision) */
extern int pr_w, pr_h;

int  pr_init(int w, int h);
void pr_reset(void);                /* every state off; the centre, the Z scale and the alpha rule kept */
void pr_clear(uint16_t colour, uint16_t lb);
void pr_tri(const pr_vertex *a, const pr_vertex *b, const pr_vertex *c);
uint16_t pr_pack(double r, double g, double b);
void pr_unpack(uint16_t p, double c[3]);
/* The card's pixels (fb, pitch bytes) against the reference: coverage, and colours more than tol steps out (5-bit
   steps; green's 6 bits counted in halves) */
void pr_compare(const volatile uint8_t *fb, int pitch, int tol, pr_result *out);
/* OpenGL's blend factor's value for a channel (k 0-2 colour, 3 alpha) with GLINT's codes; the destination alpha 1 */
double pr_factor(int code, int is_src, const double s[4], const double d[4], int k);

#endif
