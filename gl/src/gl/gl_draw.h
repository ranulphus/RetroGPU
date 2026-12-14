/* gl_draw.h - the vertex stream between assembly (vertex.c) and its sinks. */
#ifndef DGL_GL_DRAW_H
#define DGL_GL_DRAW_H
#include "gl_state.h"

/* D7-D9: a program's vertex (progdraw.c): clip position, primary and secondary colours of each face (clamped to
 * 0..1), the fog coordinate, the point size, eight coordinate sets, the user clip planes' distances */
typedef struct {
    float x, y, z, w;
    float col[2][4], bcol[2][4];
    float fog, psize;
    float tex[8][4];
    float clipd[6];
} dgl_pvtx;

/* (progdraw.c's, set when a context opens: NULL in the unit tests' builds) a draw with an ARB program or the
 * fragment program enabled, after the card's tnl hook declined it; and immediate mode's generic attributes kept
 * with the vertex just captured (its index) */
extern void (*dgl_prog_draw)(GLenum mode, GLsizei count, const GLint *idx, GLint first, const void *imm);
extern void (*dgl_prog_imm)(int index);
extern int (*dgl_prog_gate)(void);
/* (D10b, gap 4) immediate mode's vertices keep a program's attributes (dgl_prog_imm) while a program is on or a list
 * is being compiled (dgl_imm_keep_now after either changes); a list's primitives keep them (progdraw.c's snapshots,
 * NULL when no program attribute was ever given: dgl_prog_attr_used) and install them while they play. Their fog
 * coordinates (GL_EXT_fog_coord) too, and while the fog's source is the coordinate: dgl_prog_imm (progdraw.c's) hands
 * each vertex's to fogcoord.c (dgl_fogc_keep) first. */
extern int dgl_imm_keep, dgl_prog_attr_used, dgl_list_compiling;
void dgl_imm_keep_now(void);
void *dgl_prog_snapshot_imm(int count);
void *dgl_prog_snapshot_arrays(GLint lo, GLint hi);
void dgl_prog_imm_use(const void *snap, int n);
void dgl_prog_imm_done(void);

/* An input vertex: object position (x, y, z, w), colour 0..1, texcoord. */
typedef struct { float pos[4], col[4], tex[2], tex1[2], nrm[3], texr[2]; } dgl_vin;   /* tex1: unit 1; texr: r */
void dgl_light_vertex(const dgl_vin *in, dgl_cvtx *o);      /* light.c: o's colour (and back colour) lit */
void dgl_texgen_vertex(int unit, const dgl_vin *in, const float pe[4], const float ne[3], float tc[4]);   /* texgen.c */

/* vertex.c's cache of transformed vertices: a triangle sink gets pointers
 * into dgl_vslot when it can (no two of the triangle's vertices share a
 * slot), so it may cache per-slot results, in dgl_vslot_sink, until a slot
 * is refilled: that sets the slot's byte to 0. Within one dgl_assemble a
 * slot holds one vertex until it is refilled. */
#define DGL_VSLOTS 64
extern dgl_cvtx dgl_vslot[DGL_VSLOTS];
extern unsigned char dgl_vslot_sink[DGL_VSLOTS];

typedef struct {
    int  (*begin)(void);        /* validate state; 0 = draw nothing */
    void (*triangle)(const dgl_cvtx *a, const dgl_cvtx *b, const dgl_cvtx *c, const dgl_cvtx *provoking);
    /* A convex polygon of n (3..DGL_POLY_MAX) vertices that needs clipping,
     * whole: clipped once, then its fan (NULL: triangle by triangle). */
    void (*polygon)(const dgl_cvtx *v, int n, const dgl_cvtx *provoking);
    void (*line)(const dgl_cvtx *a, const dgl_cvtx *b);
    void (*point)(const dgl_cvtx *a);
    void (*end)(void);
    /* A whole draw from the arrays the sink can do its own fast way
     * (emit.c's fast path): 1 when it did. */
    int  (*fast)(GLenum mode, GLsizei count, const GLint *idx, GLint first);
    /* A whole draw through the card's own transform engine (the Radeon's, X3): 1 when it did; tried before fast
     * and before the general path, whatever the state (the back end says no to what its engine can't do). The
     * draw's vertices: dgl_vertex_of. */
    int  (*tnl)(GLenum mode, GLsizei count, const GLint *idx, GLint first);
    /* (D4) The tnl hook takes immediate mode's draws too, whatever their size (one transform for every draw: the
     * 7600 GT's); 0: only with DGL_TNL_IMM=n, of n vertices or more (the Radeon's opt-in). */
    int  tnl_imm;
    /* D7-D9: a program's primitives (progdraw.c), clipped; two_side: pick bcol on back faces. NULL: programs aren't
     * drawn by this sink (its caps don't offer them) */
    void (*ptriangle)(const dgl_pvtx *a, const dgl_pvtx *b, const dgl_pvtx *c, const dgl_pvtx *provoking, int two_side);
    void (*pline)(const dgl_pvtx *a, const dgl_pvtx *b);
    void (*ppoint)(const dgl_pvtx *a);
    /* Display lists (lists.c): return 1 when the call was captured. */
    int  (*record)(GLenum mode, GLsizei count, const GLint *idx, GLint first);
    int  (*record_imm)(GLenum mode, GLsizei count, const dgl_vin *v);
} dgl_sinks;

extern dgl_sinks dgl_sink;
extern int (*dgl_draw_gate)(void);   /* (vertex.c; D10: fbo.c's check while a framebuffer object is bound) */

void dgl_transform(const dgl_vin *in, dgl_cvtx *out);
void dgl_vertex_of(GLint i, dgl_vin *v);   /* the draw being assembled's vertex i (immediate or from the arrays) */
int dgl_draw_from_arrays(void);             /* (X3b) the draw being assembled comes from the arrays, not glBegin's */
const dgl_vin *dgl_draw_imm(void);          /* (D7) ... and when not, its vertices (glBegin's) */
/* (D6) The glDrawElements being drawn, its indices as the program gave them (p NULL otherwise: glDrawArrays, lists,
 * immediate mode), for a back end that keeps them on the card: p their address in memory, buf the element buffer
 * they're in (NULL: the program's memory, which may change between draws) */
typedef struct { const void *p; GLenum type; GLsizei count; const dgl_buffer *buf; } dgl_elems;
extern dgl_elems dgl_cur_elems;
/* Non-finite vertices' note (nonfinite.c): the array draw or list primitive being drawn (glDrawArrays, glDrawElements,
 * glCallList; immediate mode's are glBegin's), and the draw's details for a vertex dropped (vertex.c): whether it is
 * immediate mode's, its mode and count, and the cache's index of the vertex at clip position c (-1: none). */
typedef struct { GLenum mode; GLsizei count; int kind; } dgl_nf_draw_t;   /* kind: 0 arrays, 1 elements, 2 list */
extern dgl_nf_draw_t dgl_nf_draw;
int dgl_nf_draw_info(const float *c, GLint *idx, GLenum *mode, GLsizei *count);
void dgl_nf_note(const float *clip, GLint idx, int where);
unsigned dgl_clip_user_planes(float eq[6][4]);  /* (X3b) the enabled clip planes in clip coordinates: their bits */
/* The arrays resolved for the current draw (vertex.c, once a draw): each
 * one's first element, stride, type and size, and whether it is on. */
typedef struct { const unsigned char *p; size_t stride; GLenum type; int size, on, uniform; } dgl_aplan;
/* (uniform: immediate mode's colour plan when every vertex of the draw has
 * the colour of the first: the fast path converts it once, E2a.) */
extern dgl_aplan dgl_pl_v, dgl_pl_c, dgl_pl_t, dgl_pl_t1;
/* One triangle of the current array draw the general way (vertex.c's cache,
 * then the triangle sink): for the fast path's triangles that need clipping. */
void dgl_tri_general(GLint a, GLint b, GLint c, GLint provoking);
/* A polygon of the current array draw the general way, whole: its vertices
 * transformed once, then the polygon sink (g4path.md, E1). 0 when there is
 * no polygon sink or n is out of its range: the caller sends triangles. */
#define DGL_POLY_MAX 9
/* DGL_ABLATE (diagnosis, g4path.md; frames wrong on purpose): 1 nothing
 * sent to the card, 2 the fast path returns at once, 4 glEnd returns at
 * once, 8 glVertex and glEnd do nothing. */
extern int dgl_ablate;
int dgl_poly_general(const GLint *ids, int n, GLint provoking);
/* Assemble a primitive from the current arrays (imm = NULL; idx or first)
 * or from an immediate-mode buffer (imm). */
void dgl_assemble(GLenum mode, GLsizei count, const GLint *idx, GLint first, const dgl_vin *imm);

/* glTexCoord4's q divided at each pixel (texq.c; out of line and, under DJGPP, after all other code; dgl_texq_given:
 * gl_state.h) */
void  dgl_texq_keep(int index);         /* immediate mode's vertex index: sets 0 and 1's current q kept with it */
void  dgl_texq_draw(GLsizei count, const GLint *idx, GLint first, const void *imm);   /* the draw's tex_vq */
float dgl_texq_vertex(GLint i, const void *imm, int u);   /* the draw's vertex i's q of set u */
void *dgl_texq_snapshot_imm(int count);                   /* (lists.c) a compiled primitive's q, or NULL: all 1 */
void *dgl_texq_snapshot_arrays(GLint lo, GLint hi, dgl_vin *v);   /* (lists.c; v's coordinates divided by q) */
void  dgl_texq_list_use(const void *snap);                /* (lists.c) a list's primitive plays: its q */
void  dgl_texq_list_done(void);
/* A back end with dgl_caps.q_rhw: vertex c's q units (dgl_gl.tex_proj) divided by their q in place, and the weight
 * its 1/w is multiplied by for the textures (|q| of the unit drawn; unit 0's when both are) */
float dgl_texq_fold(dgl_cvtx *c);

#endif
