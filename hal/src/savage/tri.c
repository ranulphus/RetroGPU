/* tri.c - the S3 Savage4's 3D engine through the BCI (the Savage4 plan's S4-3): its 28 state registers (BCI indices
 * 0x1E-0x39) kept here as words and sent where they changed, and primitives of TLVERTEX-style vertices (window x and
 * y, z, 1/w, the colour, the specular with the fog factor, two pairs of texture coordinates) in DRAW_PRIM commands.
 * The chip does the set-up; it samples at whole-pixel centres (STRI0). Its colour and depth buffers are tiled.
 * Facts from Mesa 7.11.2's savage driver (savage_3d_reg.h, savagestate.c's savageDDInitState_s4) and Linux 6.2's
 * savage DRM (savage_state.c: local and global registers, WAIT_3D before a global one changes; the skip flags), MIT. */
#include "savage/savage.h"
#include "savage/regs_savage.h"
#include "mga/sys.h"
#include <string.h>

savage_ctx3d savage_3d;
static savage_ctx3d sent;
static int known;                       /* (0: every register sent at the next emit) */
static int tex_dirty;                   /* TexAddr0/1 sent again at the next emit (the texture cache flushed) */
static uint32_t skip_flags = SAVAGE_SKIP_C1 | SAVAGE_SKIP_ST0 | SAVAGE_SKIP_ST1;

void savage_3d_forget(void) { known = 0; }

/* Texels were written by the CPU: TexAddr0 and 1 go again at the next emit, which flushes the chip's texture cache
 * (a texture made where a freed one was would otherwise be drawn with the old one's cached texels) */
void savage_3d_tex_written(void) { tex_dirty = 1; }

/* Both engines finished before what follows (2D between 3D: the clears, the swap's blit) */
void savage_3d_wait_engines(void)
{
    const uint32_t w = SAVAGE_BCI_WAIT | SAVAGE_BCI_WAIT_2D | SAVAGE_BCI_WAIT_3D;
    (void)savage_bci_out(&w, 1);
}

/* The state for a tiled colour buffer at color_off (16 or 32 bits) and a tiled depth buffer at z_off (16 bits, or 24
 * with 8 of stencil at 32 bits; zbits 0: none), width x height: Mesa's Savage4 start state, the units off, Gouraud */
void savage_3d_init(uint32_t color_off, int width, int height, int bpp, uint32_t z_off, int zbits)
{
    const unsigned ctiles = (unsigned)(width + (bpp == 32 ? 31 : 63)) / (bpp == 32 ? 32u : 64u);
    const unsigned ztiles = (unsigned)(width + (zbits == 16 ? 63 : 31)) / (zbits == 16 ? 64u : 32u);
    memset(&savage_3d, 0, sizeof savage_3d);
    SAVAGE_3D(SAVAGE_R_DRAWLOCALCTRL) = SAVAGE_DLC_SRC_ONE | SAVAGE_DLC_DRAW_UPDATE |
                                        (zbits ? SAVAGE_DLC_Z_UPDATE : 0u) | SAVAGE_DLC_FLUSH_DEST | SAVAGE_DLC_FLUSH_Z;
    SAVAGE_3D(SAVAGE_R_TEXCTRL0) = SAVAGE_TEXCTRL_OFF;
    SAVAGE_3D(SAVAGE_R_TEXCTRL1) = SAVAGE_TEXCTRL_OFF;
    SAVAGE_3D(SAVAGE_R_TEXADDR0) = 2u;          /* (a valid local address, Mesa: "in case texture state is emitted
                                                 * in wrong order"; the caller's unit set-up replaces it) */
    SAVAGE_3D(SAVAGE_R_TEXADDR1) = 2u;
    SAVAGE_3D(SAVAGE_R_TEXBLEND0) = SAVAGE_TBC_NOTEXMAP;
    SAVAGE_3D(SAVAGE_R_TEXBLEND1) = SAVAGE_TBC_NOTEXMAP1;
    SAVAGE_3D(SAVAGE_R_TEXDESCR) = 3u << 29;    /* (a palette of 256; both units off) */
    SAVAGE_3D(SAVAGE_R_STENCILCTRL) = 7u | 0xFFu << 4 | 0xFFu << 12;   /* (Always, masks 0xFF, off) */
    SAVAGE_3D(SAVAGE_R_ZBUFCTRL) = SAVAGE_CF_LESS | (zbits ? SAVAGE_ZB_ENABLE : 0u) | SAVAGE_ZB_W_TO_Z;
    SAVAGE_3D(SAVAGE_R_ZBUFOFF) = (z_off >> 11) | ztiles << 25 | (zbits == 24 ? 1u << 31 : 0u);
    SAVAGE_3D(SAVAGE_R_DESTCTRL) = ctiles | 1u << 7 | (color_off >> 11) << 8 | (bpp == 32 ? 1u << 31 : 0u);
    SAVAGE_3D(SAVAGE_R_DRAWCTRL0) = 1u << 11;   /* (the scissor from 0,0; dPerfAccelEn) */
    SAVAGE_3D(SAVAGE_R_DRAWCTRL1) = (uint32_t)(width - 1) | (uint32_t)(height - 1) << 12 | SAVAGE_CULL_NONE;
    SAVAGE_3D(SAVAGE_R_ZWATERMARK) = 24u | 24u << 8;
    SAVAGE_3D(SAVAGE_R_DESTTEXWATERMARK) = 15u << 24 | 1u << 30;
    known = 0;
}

/* The registers that changed since the last emit, in runs (SET_REGISTER takes a run of consecutive ones), a WAIT_3D
 * first when a global one (0x28 up) is among them; every register when nothing is known */
void savage_3d_emit(void)
{
    uint32_t p[2 + 2 + 28];
    int k = 0, n = 0, global = 0;
#define CHANGED(i) (!known || savage_3d.r[i] != sent.r[i] || (tex_dirty && ((i) == 4 || (i) == 5)))
    while (k < 28) {
        int j;
        if (!CHANGED(k)) {
            k++;
            continue;
        }
        for (j = k; j < 28 && CHANGED(j); j++)
            ;
        if (k + 0x1E >= SAVAGE_R_FOGTABLE || j + 0x1E > SAVAGE_R_FOGTABLE)
            global = 1;
        p[n++] = SAVAGE_BCI_SET_REG(0x1E + k, j - k);
        memcpy(p + n, savage_3d.r + k, (size_t)(j - k) * 4u);
        n += j - k;
        k = j;
    }
    if (n) {
        if (global) {
            const uint32_t w = SAVAGE_BCI_WAIT | SAVAGE_BCI_WAIT_3D;
            (void)savage_bci_out(&w, 1);
        }
        (void)savage_bci_out(p, n);
    }
    sent = savage_3d;
    known = 1;
    tex_dirty = 0;
#undef CHANGED
}

void savage_3d_skip(uint32_t skip) { skip_flags = skip; }

static uint32_t fbits(float f)
{
    union { float f; uint32_t u; } v;
    v.f = f;
    return v.u;
}

static int pack(uint32_t *d, const savage_vertex *v)
{
    int n = 0;
    d[n++] = fbits(v->x), d[n++] = fbits(v->y);
    if (!(skip_flags & SAVAGE_SKIP_Z)) d[n++] = fbits(v->z);
    if (!(skip_flags & SAVAGE_SKIP_W)) d[n++] = fbits(v->rhw);
    if (!(skip_flags & SAVAGE_SKIP_C0)) d[n++] = v->argb;
    if (!(skip_flags & SAVAGE_SKIP_C1)) d[n++] = v->spec;
    if (!(skip_flags & 0x10u)) d[n++] = fbits(v->u0);
    if (!(skip_flags & 0x20u)) d[n++] = fbits(v->v0);
    if (!(skip_flags & 0x40u)) d[n++] = fbits(v->u1);
    if (!(skip_flags & 0x80u)) d[n++] = fbits(v->v1);
    return n;
}

/* n vertices as a list (SAVAGE_PRIM_LIST: triangles), a strip or a fan, the state sent first; a list longer than one
 * command holds goes as several (whole triangles each), a strip or fan of at most 255 vertices */
void savage_prim(int type, const savage_vertex *v, int n)
{
    static uint32_t p[2 + 255 * 10];
    int i = 0;
    savage_3d_emit();
    if (type != SAVAGE_PRIM_LIST && n > 255)
        return;
    while (i < n) {
        const int k = n - i > 255 ? 255 : n - i, cnt = type == SAVAGE_PRIM_LIST ? k - k % 3 : k;
        int m = 0, j;
        if (cnt <= 0)
            break;
        p[m++] = SAVAGE_BCI_DRAW_PRIM | (uint32_t)type << 25 | (uint32_t)cnt << 16 | skip_flags;
        for (j = 0; j < cnt; j++)
            m += pack(p + m, &v[i + j]);
        if (savage_bci_out(p, m) != 0)
            return;
        i += cnt;
    }
}

void savage_tri(const savage_vertex *a, const savage_vertex *b, const savage_vertex *c)
{
    savage_vertex v[3];
    v[0] = *a, v[1] = *b, v[2] = *c;
    savage_prim(SAVAGE_PRIM_LIST, v, 3);
}
