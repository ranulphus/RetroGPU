/* rankine.c - the NV34's 3D class, Rankine (0x0697: docs/nv30.md, the FX plan's FX3), through the TNT2 layer's ring.
 *
 * Facts, all MIT: nouveau's nvkm (gr/nv34.c's context image defaults; gr/nv20.c and nv30.c's context table at
 * PGRAPH 0x400780, loaded by PGRAPH at a channel's first method while CTX_CONTROL's valid bit is clear and DEBUG_3's
 * automatic context switch on), Mesa 20.3.5's gallium nv30 driver (the object's DMA handles, its NV3x set-up words,
 * the render target, the vertex program upload, the fragment program's place in video memory, VERTEX_DATA, the
 * clear sent twice), envytools' rnndb (the method numbers). Every DMA handle is the layer's video memory object
 * (0x3D over the whole of it), so offsets are video memory's.
 *
 * The context image (0x46DC bytes) at instance 0x20000 and the table of the 32 channels' images at 0x1F000: clear of
 * the VBIOS's image under 0x10000, the layer's tables from 0x10000 (RAMHT, RAMFC, RAMRO, the objects from 0x12010, the
 * NV4 cursor at 0x17800), and the top of the 512 KB. */
#include "nvidia/tnt2.h"
#include "nvidia/ctxnv40.h"
#include "mga/sys.h"
#include <string.h>

#define INST(o)     (tnt2_regs + (0x700000u + (uint32_t)(o)) / 4u)    /* (the instance memory through BAR0) */
#define PGR(o)      (tnt2_regs[(0x400000u + (uint32_t)(o)) / 4u])
#define CTX_IMAGE   0x20000u
#define CTX_TABLE   0x1F000u
#define CTX_BYTES   0x46DCu
#define RK          7                                   /* (subchannel 7, the 3D object's on the other families too) */
#define H_DMAVRAM   0x8000001Bu                         /* (RAMHT slot 11: the video memory's DMA object, instance 0x1200) */
#define H_RANKINE   0x8000001Cu                         /* (RAMHT slot 12, instance 0x120D: the NV1x's Celsius slot) */

static uint32_t f2u(float f) { union { float f; uint32_t u; } c; c.f = f; return c.u; }

static void m1(uint32_t mthd, uint32_t v) { tnt2_methods(RK, mthd, &v, 1); }

/* nouveau's NV34 context defaults (nv34.c's nv34_gr_chan_new, channel 0), the rest of the image zero */
static void ctx_image(void)
{
    volatile uint32_t *c = INST(CTX_IMAGE);
    uint32_t i;
    for (i = 0; i < CTX_BYTES / 4u + 1u; i++)
        c[i] = 0;
#define W(o, v) (c[(o) / 4u] = (v))
    W(0x0028, 0x00000001);
    W(0x040c, 0x01000101);
    W(0x0420, 0x00000111);
    W(0x0424, 0x00000060);
    W(0x0440, 0x00000080);
    W(0x0444, 0xffff0000);
    W(0x0448, 0x00000001);
    W(0x045c, 0x44400000);
    W(0x0480, 0xffff0000);
    for (i = 0x04d4; i < 0x04dc; i += 4)
        W(i, 0x0fff0000);
    W(0x04e0, 0x00011100);
    for (i = 0x04fc; i < 0x053c; i += 4)
        W(i, 0x07ff0000);
    W(0x0544, 0x4b7fffff);
    W(0x057c, 0x00000080);
    W(0x0580, 0x30201000);
    W(0x0584, 0x70605040);
    W(0x0588, 0xb8a89888);
    W(0x058c, 0xf8e8d8c8);
    W(0x05a0, 0xb0000000);
    for (i = 0x05f0; i < 0x0630; i += 4)
        W(i, 0x00010588);
    for (i = 0x0630; i < 0x0670; i += 4)
        W(i, 0x00030303);
    for (i = 0x06b0; i < 0x06f0; i += 4)
        W(i, 0x0008aae4);
    for (i = 0x06f0; i < 0x0730; i += 4)
        W(i, 0x01012000);
    for (i = 0x0730; i < 0x0770; i += 4)
        W(i, 0x00080008);
    W(0x0850, 0x00040000);
    W(0x0854, 0x00010000);
    for (i = 0x0858; i < 0x0868; i += 4)
        W(i, 0x00040004);
    for (i = 0x15ac; i <= 0x271c; i += 16) {
        W(i + 0, 0x10700ff9);
        W(i + 4, 0x0436086c);
        W(i + 8, 0x000c001b);
    }
    for (i = 0x274c; i < 0x275c; i += 4)
        W(i, 0x0000ffff);
    W(0x2ae0, 0x3f800000);
    W(0x2e9c, 0x3f800000);
    W(0x2eb0, 0x3f800000);
    W(0x2edc, 0x40000000);
    W(0x2ee0, 0x3f800000);
    W(0x2ee4, 0x3f000000);
    W(0x2eec, 0x40000000);
    W(0x2ef0, 0x3f800000);
    W(0x2ef8, 0xbf800000);
    W(0x2f00, 0xbf800000);
#undef W
    (void)c[0];
}

/* The NV40 family's context (docs/nv40.md, C3), nouveau's way (gr/nv40.c, fifo/nv40.c, gr/ctxnv40.c; MIT): the
 * context program uploaded to PGRAPH (0x400324 = 0, each word to 0x400328), the image at instance 0x40000 (zeros, the
 * defaults' runs, word 0 its own instance >> 4; clear of the VBIOS's 64 KB, of the BIOS's data at 0x20000 and of the
 * top 512 KB's end at 0x80000), PGRAPH's current context cleared (0x40032C = 0) with nouveau's DEBUG_3 (automatic
 * context switch on), and PFIFO's channel told its context (0x32E0, the caches off around it): the next methods (the
 * 2D objects bound again: the image holds the subchannels' bindings) have the program load it. Then 0x40032C must
 * read loaded at the image. */
#define CTX40_IMAGE 0x40000u

int tnt2_curie_ctx(const char **why)
{
    const tnt2_ctxnv40 *t = NULL;
    volatile uint32_t *c = INST(CTX40_IMAGE);
    int chipset = (int)((tnt2.boot0 >> 20) & 0xFF), k;
    uint32_t i, j;
    *why = "";
    if (tnt2.arch != 40) {
        *why = "not an NV40";
        return -1;
    }
    for (k = 0; k < tnt2_ctxnv40_count; k++)
        if (tnt2_ctxnv40_tab[k].chipset == chipset)
            t = &tnt2_ctxnv40_tab[k];
    if (!t) {
        *why = "no context program for this chipset (tools/nv40ctx)";
        return -1;
    }
    if (CTX40_IMAGE + t->size > 0x80000u) {
        *why = "the context image wouldn't fit below 0x80000";
        return -1;
    }
    if (tnt2_sync(1000000) != 0) {
        *why = "the engine wasn't idle before the context";
        return -1;
    }
    PGR(0x324) = 0;
    for (i = 0; i < t->prog_len; i++)
        PGR(0x328) = t->prog[i];
    for (i = 0; i < t->size / 4u; i++)
        c[i] = 0;
    for (k = 0; k < t->nruns; k++)
        for (j = 0; j < t->runs[k].count; j++)
            c[t->runs[k].word + j * t->runs[k].step] = t->runs[k].val;
    c[0] = CTX40_IMAGE >> 4;
    c[0x100 / 4] = 0x00001200;          /* (0x400220, in the image's 0x400144 block: X.org's 2D sets it to the video
                                           memory's DMA object, nouveau's image leaves it 0) */
    (void)c[0];
    PGR(0x08C) = 0xE0DE8055u;
    PGR(0x32C) = 0;
    tnt2_regs[0x002500 / 4] = 0;
    tnt2_regs[0x0032E0 / 4] = CTX40_IMAGE >> 4;
    tnt2_regs[0x002500 / 4] = 1;
    tnt2_2d_rebind();
    if (tnt2_sync(1000000) != 0) {
        *why = "the engine never went idle after the context's first methods";
        return -1;
    }
    if (PGR(0x32C) != (0x01000000u | (CTX40_IMAGE >> 4))) {
        *why = "PGRAPH's current context isn't the image";
        return -1;
    }
    return 0;
}

void tnt2_curie_ctx_regs(uint32_t r[6])
{
    r[0] = PGR(0x32C), r[1] = PGR(0x330), r[2] = PGR(0x100), r[3] = PGR(0x300), r[4] = PGR(0x308);
    r[5] = tnt2_regs[0x0032E0 / 4];
}

uint32_t tnt2_rankine_ctx_status(uint32_t *ctx_user)
{
    if (ctx_user)
        *ctx_user = PGR(0x148);
    return PGR(0x144);
}

static void defaults(void);

/* The NV43's 3D class, Curie (0x4097: docs/nv40.md C4; Mesa's nv30_screen.c NV40 paths, notes/3d-side.md): the
 * context loaded (tnt2_curie_ctx: the program and image, the 2D bound again), the object at instance 0x1214 (after the
 * ring's DMA object; nvkm's way, the class only) on subchannel 7, its DMA handles as the NV34's plus COLOR2/3, then
 * Mesa's NV40 set-up words in place of the NV30-only ones, then the defaults the NV34 takes. */
static int curie_init(const char **why)
{
    volatile uint32_t *pramin = INST(0x10000);
    uint32_t h[4];
    if (tnt2_curie_ctx(why) != 0)
        return -1;
    tnt2_rkfprog_nv40(1);                               /* (fragment programs without LRP) */
    pramin[0x0850] = 0x00004097; pramin[0x0851] = 0; pramin[0x0852] = 0; pramin[0x0853] = 0; pramin[0x0854] = 0;
    pramin[24] = H_RANKINE, pramin[25] = 0x00101214;   /* (the NV40's RAMHT: engine 1 << 20 | the instance) */
    (void)pramin[25];
    m1(0, H_RANKINE);
    m1(0x180, H_DMAVRAM);                               /* NOTIFY */
    h[0] = h[1] = h[2] = H_DMAVRAM;
    tnt2_methods(RK, 0x184, h, 3);                      /* TEXTURE0, TEXTURE1, COLOR1 */
    h[3] = H_DMAVRAM;
    tnt2_methods(RK, 0x194, h, 4);                      /* COLOR0, ZETA, VTXBUF0, VTXBUF1 */
    h[0] = h[1] = H_DMAVRAM;
    tnt2_methods(RK, 0x1b4, h, 2);                      /* COLOR2, COLOR3 */
    m1(0x03b0, 0x00100000);                             /* MIPMAP_ROUNDING: down (the NV30's 0x3b0 word, the same value) */
    m1(0x1e98, 0x01000000);                             /* (the render condition: always) */
    m1(0x1450, 0x00000004);
    h[0] = 0x00000010, h[1] = 0x01000100, h[2] = 0xff800006;
    tnt2_methods(RK, 0x1ea4, h, 3);                     /* (ZCULL) */
    m1(0x1fc4, 0x06144321);                             /* (the vertex program's output routing) */
    h[0] = 0xedcba987, h[1] = 0x0000006f;
    tnt2_methods(RK, 0x1fc8, h, 2);
    m1(0x1fd0, 0x00171615);
    m1(0x1fd4, 0x001b1a19);
    m1(0x1ef8, 0x0020ffff);
    m1(0x1d64, 0x01d300d4);
    defaults();
    tnt2_kick();
    if (tnt2_sync(1000000) != 0) {
        *why = "the engine didn't go idle after Curie's set-up";
        return -1;
    }
    if (PGR(0x100) != 0) {
        *why = "PGRAPH trapped during Curie's set-up";
        return -1;
    }
    return 0;
}

int tnt2_rankine_init(const char **why)
{
    volatile uint32_t *pramin = INST(0x10000);
    volatile uint32_t *tab = INST(CTX_TABLE);
    uint32_t h[4];
    int i;
    *why = "";
    if (tnt2.arch == 40)
        return curie_init(why);
    if (tnt2.arch != 30) {
        *why = "not an NV34";
        return -1;
    }
    tnt2_rkfprog_nv40(0);
    if (tnt2_sync(1000000) != 0) {
        *why = "the engine wasn't idle before the context image";
        return -1;
    }
    /* The context image and the table, then PGRAPH told where the table is, its automatic context switch on (DEBUG_3
     * bit 2, nvkm's) and the current context marked not valid (CTX_CONTROL 0x10000100, nvkm's): the next method loads
     * channel 0's image. */
    ctx_image();
    for (i = 0; i < 32; i++)
        tab[i] = 0;
    tab[0] = CTX_IMAGE >> 4;
    (void)tab[0];
    PGR(0x780) = CTX_TABLE >> 4;
    PGR(0x08C) |= 0x00000004u;
    PGR(0x144) = 0x10000100u;
    /* The objects: the DMA object's RAMHT slot (instance 0x1200, made by tnt2_accel_init: 0x3D over all of video
     * memory) and Rankine at instance 0x120D, nvkm's way (the class in the first word, the rest zero). */
    pramin[0x0834] = 0x00000697; pramin[0x0835] = 0; pramin[0x0836] = 0; pramin[0x0837] = 0;
    pramin[22] = H_DMAVRAM, pramin[23] = 0x80011200;
    pramin[24] = H_RANKINE, pramin[25] = 0x8001120D;
    (void)pramin[25];
    tnt2_2d_rebind();                                   /* (the first methods: PGRAPH loads the image here) */
    m1(0, H_RANKINE);
    /* The DMA handles (Mesa's nv30_screen.c order; UNK190, FENCE, QUERY and the two after left unbound: binding the
     * null object to QUERY raises an interrupt there, and the fence needs 4 KB alignment) */
    m1(0x180, H_DMAVRAM);                               /* NOTIFY */
    h[0] = h[1] = h[2] = H_DMAVRAM;
    tnt2_methods(RK, 0x184, h, 3);                      /* TEXTURE0, TEXTURE1, COLOR1 */
    h[3] = H_DMAVRAM;
    tnt2_methods(RK, 0x194, h, 4);                      /* COLOR0, ZETA, VTXBUF0, VTXBUF1 */
    /* Mesa's NV3x set-up (nv30_screen.c), then its defaults (nv30_state_validate.c, nv30_draw.c's) */
    m1(0x03b0, 0x00100000);
    m1(0x1d80, 3);
    m1(0x1e98, 0);
    {
        uint32_t v[16];
        v[0] = f2u(0.0f), v[1] = f2u(0.0f), v[2] = f2u(1.0f);
        tnt2_methods(RK, 0x17e0, v, 3);
        for (i = 0; i < 16; i++)
            v[i] = 0;
        v[8] = 0x0000ffff;
        tnt2_methods(RK, 0x1f80, v, 16);
    }
    m1(0x08fc, 0);                                      /* RC_ENABLE: the register combiners off */
    defaults();
    tnt2_kick();
    if (tnt2_sync(1000000) != 0) {
        *why = "the engine didn't go idle after Rankine's set-up";
        return -1;
    }
    if (PGR(0x100) != 0) {
        *why = "PGRAPH trapped during Rankine's set-up";
        return -1;
    }
    return 0;
}

/* The state both classes start from (Mesa's defaults: nv30_state_validate.c, nv30_draw.c's) */
static void defaults(void)
{
    uint32_t h[3];
    m1(0x0374, 0);                                      /* logic op */
    m1(0x0300, 0);                                      /* dither */
    m1(0x0310, 0);                                      /* blend */
    m1(0x0324, 0x01010101);                             /* colour mask */
    h[0] = 0x201, h[1] = 0, h[2] = 0;
    tnt2_methods(RK, 0x0a6c, h, 3);                     /* depth: LESS, no writes, no test */
    h[0] = 0, h[1] = 0xff;
    tnt2_methods(RK, 0x0328, h, 2);                     /* stencil off, its write mask */
    m1(0x0348, 0);
    h[0] = 0, h[1] = 0x207, h[2] = 0;
    tnt2_methods(RK, 0x0304, h, 3);                     /* the alpha test off, ALWAYS, 0 */
    m1(0x0368, 0x1d01);                                 /* smooth shading */
    {
        uint32_t v[6] = { 0x1b02, 0x1b02, 0x405, 0x901, 0, 0 };     /* fill both, cull back, CCW front, no smooth, no cull */
        tnt2_methods(RK, 0x1828, v, 6);
    }
    h[0] = h[1] = h[2] = 0;
    tnt2_methods(RK, 0x0a60, h, 3);                     /* polygon offset off */
    h[0] = 8, h[1] = 0;
    tnt2_methods(RK, 0x03b8, h, 2);                     /* line width 1 */
    h[0] = h[1] = 0;
    tnt2_methods(RK, 0x1db4, h, 2);
    m1(0x142c, 0);
    m1(0x147c, 0);
    m1(0x1ee0, f2u(1.0f));                              /* point size */
    m1(0x1454, 0);                                      /* flat shading's provoking vertex */
    m1(0x1d78, 1);                                      /* depth clip */
    m1(0x1ee8, 0);
    m1(0x1d7c, 0xffff0000);                             /* the multisample mask */
    m1(0x031c, 0);
    m1(0x0334, 0);
    m1(0x0354, 0);
    m1(0x1478, 0);
    m1(0x1a0c, 0);                                      /* texture units 0 and 1 off */
    m1(0x1a2c, 0);
}

/* (D3) The render target's samples, 0 none, 2 or 4: RT_FORMAT's 0x3000 or 0x4000 (Mesa's nv30_miptree.c ms_mode),
 * the colour and depth buffers then the image at twice the width (2x) or twice both (4x), linear, the pitch the
 * caller's (the doubled image's); RT_HORIZ/VERT and the viewport stay the window's own. */
int tnt2_rk_ms;
/* (D10) a render target changed since the texture cache was last flushed: a texture drawn into may be read next */
static int tex_cache_stale;


void tnt2_rankine_target(uint32_t colour, uint32_t zeta, int pitch_bytes, int w, int h, int bpp)
{
    uint32_t v[8];
    tex_cache_stale = 1;                        /* (D10: a framebuffer object's texture may be read next) */
    m1(0x1da4, 0);
    v[0] = (uint32_t)w << 16, v[1] = (uint32_t)h << 16;
    v[2] = 0x100u | (bpp == 32 ? 0x40u | 5u : 0x20u | 3u) |   /* linear; Z24S8 with X8R8G8B8, Z16 with R5G6B5 */
           (tnt2_rk_ms == 4 ? 0x4000u : tnt2_rk_ms == 2 ? 0x3000u : 0u);
    tnt2_methods(RK, 0x0200, v, 3);
    v[0] = 0, v[1] = 0, v[2] = (uint32_t)(w - 1) << 16, v[3] = (uint32_t)(h - 1) << 16;
    tnt2_methods(RK, 0x02b8, v, 4);                     /* VIEWPORT_TX_ORIGIN, CLIP_MODE, the clip's sizes */
    if (tnt2.arch == 40) {
        m1(0x022c, (uint32_t)pitch_bytes);              /* (ZETA_PITCH: the NV40's own method) */
        v[0] = (uint32_t)pitch_bytes, v[1] = colour, v[2] = zeta;
    } else
        v[0] = (uint32_t)pitch_bytes << 16 | (uint32_t)pitch_bytes, v[1] = colour, v[2] = zeta;
    tnt2_methods(RK, 0x020c, v, 3);                     /* the pitches (zeta's high on the NV34), the offsets */
    v[0] = 0x10000000, v[1] = 0x10000000;
    tnt2_methods(RK, 0x08c0, v, 2);                     /* the scissor off */
    v[0] = v[1] = v[2] = v[3] = 0;
    v[4] = v[5] = v[6] = v[7] = f2u(1.0f);
    tnt2_methods(RK, 0x0a20, v, 8);                     /* the viewport's translation 0, scale 1 (window coordinates) */
    v[0] = f2u(0.0f), v[1] = f2u(1.0f);
    tnt2_methods(RK, 0x0394, v, 2);                     /* the depth range */
    v[0] = (uint32_t)w << 16, v[1] = (uint32_t)h << 16;
    tnt2_methods(RK, 0x0a00, v, 2);                     /* the viewport */
    m1(0x0220, 1);                                      /* RT_ENABLE: colour 0 */
    m1(0x1d88, (uint32_t)h);                            /* COORD_CONVENTIONS: the height */
}

void tnt2_rankine_target_fbo(uint32_t colour, int cfmt, uint32_t zeta, int zfmt, int w, int h, int sw, int pitch_bytes)
{
    uint32_t v[8];
    int lw = 0, lh = 0;
    const int colour_on = cfmt != 0;
    tex_cache_stale = 1;
    if (!zfmt)
        zfmt = cfmt == 3 ? 0x20 : 0x40, zeta = colour;
    if (!cfmt)
        cfmt = zfmt == 0x20 ? 3 : 8, colour = zeta;
    while ((1 << lw) < w) lw++;
    while ((1 << lh) < h) lh++;
    if (sw)
        pitch_bytes = 64;                               /* (a swizzled surface's pitch unused: Mesa's blit gives 64) */
    m1(0x1da4, 0);
    v[0] = (uint32_t)w << 16, v[1] = (uint32_t)h << 16;
    v[2] = (sw ? 0x200u | (uint32_t)lw << 16 | (uint32_t)lh << 24 : 0x100u) | (uint32_t)zfmt | (uint32_t)cfmt |
           (tnt2_rk_ms == 4 ? 0x4000u : tnt2_rk_ms == 2 ? 0x3000u : 0u);   /* (D10b: multisampled, linear) */
    tnt2_methods(RK, 0x0200, v, 3);
    v[0] = 0, v[1] = 0, v[2] = (uint32_t)(w - 1) << 16, v[3] = (uint32_t)(h - 1) << 16;
    tnt2_methods(RK, 0x02b8, v, 4);
    if (tnt2.arch == 40) {
        m1(0x022c, (uint32_t)pitch_bytes);              /* (ZETA_PITCH) */
        v[0] = (uint32_t)pitch_bytes, v[1] = colour, v[2] = zeta;
    } else                                              /* (D10b, the NV30: zeta's pitch high, Mesa's nv30_validate_fb) */
        v[0] = (uint32_t)pitch_bytes << 16 | (uint32_t)pitch_bytes, v[1] = colour, v[2] = zeta;
    tnt2_methods(RK, 0x020c, v, 3);
    v[0] = 0x10000000, v[1] = 0x10000000;
    tnt2_methods(RK, 0x08c0, v, 2);
    v[0] = v[1] = v[2] = v[3] = 0;
    v[4] = v[5] = v[6] = v[7] = f2u(1.0f);
    tnt2_methods(RK, 0x0a20, v, 8);
    v[0] = f2u(0.0f), v[1] = f2u(1.0f);
    tnt2_methods(RK, 0x0394, v, 2);
    v[0] = (uint32_t)w << 16, v[1] = (uint32_t)h << 16;
    tnt2_methods(RK, 0x0a00, v, 2);
    m1(0x0220, colour_on ? 1u : 0u);                    /* RT_ENABLE: colour 0, or none (depth only) */
    m1(0x1d88, (uint32_t)h);
}

void tnt2_rankine_vprog(const uint32_t *w, int n, uint32_t engine)
{
    int i;
    m1(0x1e9c, 0);                                      /* VP_UPLOAD_FROM_ID */
    for (i = 0; i < n; i++)
        tnt2_methods(RK, 0x0b80, w + 4 * i, 4);         /* VP_UPLOAD_INST: the slot moves on after each */
    m1(0x1ea0, 0);                                      /* VP_START_FROM_ID */
    m1(0x1e94, engine);
}

/* (D4) A vertex program's words at slot (VP_UPLOAD_FROM_ID; in the command stream, so after the draws before it) */
void tnt2_curie_vp_load(int slot, const uint32_t *w, int n)
{
    int i;
    m1(0x1e9c, (uint32_t)slot);
    for (i = 0; i < n; i++)
        tnt2_methods(RK, 0x0b80, w + 4 * i, 4);
}

/* (D4) The program at slot in use, its inputs and outputs, then ENGINE (Mesa's nv30_vertprog.c order; 0x11 its own
 * transform: clip-space positions, the card's clipping and viewport; 0x103 window coordinates). The NV30 (D6) has
 * no VP_ATTRIB_EN/RESULT_EN (0x1ff0/0x1ff4: the NV40's alone): its program starts and ENGINE follows (Mesa's 0x13) */
/* The polygon offset of filled polygons on the engine's own triangles (Mesa's nv30_state.c: POLYGON_OFFSET_FILL_ENABLE,
 * then the factor and GL's units x 2 as floats); on 0: off, as the set-up leaves it (the CPU path offsets its window
 * vertices itself). */
void tnt2_rankine_poly_offset(int on, float factor, float units)
{
    if (on) {
        uint32_t v[2];                                  /* (set apart: Open Watcom's C89 takes no computed initialiser) */
        v[0] = f2u(factor), v[1] = f2u(units * 2.0f);
        tnt2_methods(RK, 0x0a78, v, 2);
    }
    m1(0x0a68, on ? 1u : 0u);
}

void tnt2_curie_vp_start(int slot, uint32_t attrib_en, uint32_t result_en, uint32_t engine)
{
    uint32_t v[2];
    m1(0x1ea0, (uint32_t)slot);
    if (tnt2.arch != 30) {
        v[0] = attrib_en, v[1] = result_en;
        tnt2_methods(RK, 0x1ff0, v, 2);
    }
    m1(0x1e94, engine);
}

/* (D4) n constants from index (VP_UPLOAD_CONST_ID, then the four floats: one run each, as Mesa's) */
void tnt2_curie_vp_const(int index, const float (*v)[4], int n)
{
    uint32_t w[5];
    int i, c;
    for (i = 0; i < n; i++) {
        w[0] = (uint32_t)(index + i);
        for (c = 0; c < 4; c++)
            w[1 + c] = f2u(v[i][c]);
        tnt2_methods(RK, 0x1efc, w, 5);
    }
}

/* (D4) The viewport for the card's transform (Mesa's nv30_validate_viewport): the translation and scale (w 0), the
 * depth range they span, the rectangle (window coordinates, y down), clamped to 4096 */
void tnt2_curie_viewport(const float translate[3], const float scale[3], int x, int y, int w, int h)
{
    uint32_t v[8];
    int c;
    for (c = 0; c < 3; c++)
        v[c] = f2u(translate[c]), v[4 + c] = f2u(scale[c]);
    v[3] = v[7] = f2u(0.0f);
    tnt2_methods(RK, 0x0a20, v, 8);
    {
        const float sz = scale[2] < 0 ? -scale[2] : scale[2];
        v[0] = f2u(translate[2] - sz), v[1] = f2u(translate[2] + sz);
    }
    tnt2_methods(RK, 0x0394, v, 2);
    x = x < 0 ? 0 : x > 4095 ? 4095 : x, y = y < 0 ? 0 : y > 4095 ? 4095 : y;
    w = w < 0 ? 0 : w > 4096 ? 4096 : w, h = h < 0 ? 0 : h > 4096 ? 4096 : h;
    v[0] = (uint32_t)w << 16 | (uint32_t)x, v[1] = (uint32_t)h << 16 | (uint32_t)y;
    tnt2_methods(RK, 0x0a00, v, 2);
}

/* (D4) Culling (GL's enums; front_face GL_CW 0x900 / GL_CCW 0x901 as the card sees the window), flat or smooth
 * shading (flat 2: the first vertex gives the colour, FLATSHADE_FIRST 1, GL's for a polygon; 1 the last),
 * VERTEX_TWO_SIDE_ENABLE, VP_CLIP_PLANES_ENABLE (2 << 4i a plane) */
void tnt2_curie_raster(int cull, uint32_t cull_face, uint32_t front_face, int flat, int two_side, uint32_t clip_en)
{
    uint32_t v[2];
    v[0] = cull_face, v[1] = front_face;
    tnt2_methods(RK, 0x1830, v, 2);
    m1(0x183c, cull ? 1u : 0u);
    m1(0x0368, flat ? 0x1d00u : 0x1d01u);
    m1(0x1454, flat == 2 ? 1u : 0u);
    m1(0x142c, two_side ? 1u : 0u);
    m1(0x1478, clip_en);
}

void tnt2_rankine_fprog(uint32_t off, const uint32_t *w, int n, int regs, unsigned tex_units)
{
    volatile uint32_t *d = (volatile uint32_t *)(tnt2_fb + off);
    int i;
    tnt2_sync(1000000);                                 /* (the program in use may be this memory) */
    for (i = 0; i < 4 * n; i++)
        d[i] = w[i];
    (void)d[0];
    m1(0x08e4, off | 1u);                               /* FP_ACTIVE_PROGRAM: in DMA0 (TEXTURE0's: video memory) */
    if (tnt2.arch == 40) {                              /* (the NV40: TEMP_COUNT in bits 24-31; 0x0b40, Mesa's) */
        m1(0x1d60, (uint32_t)(regs < 2 ? 2 : regs) << 24);
        m1(0x0b40, 0);
        (void)tex_units;
        return;
    }
    m1(0x1d60, (uint32_t)((regs < 2 ? 2 : regs) - 1) / 2u);
    m1(0x1450, 0x00010004);                             /* FP_REG_CONTROL */
    m1(0x023c, tex_units);
}

/* The NV40's vertex program inputs and outputs (VP_ATTRIB_EN, VP_RESULT_EN: Mesa's nvfx_vertprog.c), after
 * tnt2_rankine_vprog: a bit per attribute read; COL0 bit 0, COL1 1, FOGC 4, the texture sets from bit 14. */
void tnt2_curie_vp_io(uint32_t attrib_en, uint32_t result_en)
{
    uint32_t v[2];
    v[0] = attrib_en, v[1] = result_en;
    tnt2_methods(RK, 0x1ff0, v, 2);
}

static int lay_floats = 8;

void tnt2_rankine_layout(int n, const int *comps)
{
    uint32_t v[16];
    int i, total = 0;
    for (i = 0; i < n; i++)
        total += comps[i];
    for (i = 0; i < 16; i++)
        v[i] = i < n ? 2u | (uint32_t)comps[i] << 4 | (uint32_t)(total * 4) << 8 : 2u;     /* float, count, stride */
    tnt2_methods(RK, 0x1740, v, 16);
    m1(0x1710, 0);                                      /* (the vertex cache) */
    lay_floats = total;
}

/* (D4) The attributes' sizes by slot (0: off), packed in slot order as VERTEX_DATA takes them: floats, or with
 * bytes[i] four unsigned bytes in one word (U8_UNORM, type 4: r, g, b, a from the low byte; Mesa's nv30_format.c) */
void tnt2_rankine_attrs(const int comps[16], const int bytes[16])
{
    uint32_t v[16];
    int i, total = 0;
    for (i = 0; i < 16; i++)
        total += bytes && bytes[i] ? (comps[i] ? 1 : 0) : comps[i];
    for (i = 0; i < 16; i++)
        v[i] = !comps[i] ? 2u : (bytes && bytes[i] ? 4u : 2u) | (uint32_t)comps[i] << 4 | (uint32_t)(total * 4) << 8;
    tnt2_methods(RK, 0x1740, v, 16);
    m1(0x1710, 0);
    lay_floats = total;
}

static void tex_cache_ctl(void)
{
    tex_cache_stale = 0;
    if (tnt2.arch == 40) {                              /* (the NV40's texture cache, before each draw: Mesa's
                                                           nv30_state_validate.c, TEX_CACHE_CTL 2 then 1, 0x1718) */
        m1(0x1fd8, 2);
        m1(0x1fd8, 1);
        m1(0x1718, 0);                                  /* (the same method three times, not a three-word run) */
        m1(0x1718, 0);
        m1(0x1718, 0);
    }
}

/* (D4) A primitive of GL's (its number + 1 is the card's) begun, its inline vertices in packets of whole vertices
 * (under 2047 words each), ended */
void tnt2_rankine_prim_begin(int gl_mode)
{
    tex_cache_ctl();
    m1(0x1808, (uint32_t)gl_mode + 1u);
}

void tnt2_rankine_prim_data(const float *v, int nverts, int floats_per_vertex)
{
    const int per = 2000 / floats_per_vertex;
    int i;
    for (i = 0; i < nverts; i += per) {
        const int k = nverts - i < per ? nverts - i : per;
        tnt2_methods_ni(RK, 0x1818, (const uint32_t *)(const void *)(v + i * floats_per_vertex), k * floats_per_vertex);
    }
}

/* (D5) Vertices from video memory: each attribute slot's offset (VTXBUF 0x1680 + 4i, DMA0: the 3D object's VTXBUF0 is
 * video memory; Mesa's nv30_vbo.c), the vertex cache invalidated (0x1710: the data were just written); indices inline
 * as pairs (VB_ELEMENT_U16 0x180c, a b << 16 | a word) and an odd last (VB_ELEMENT_U32 0x1810); or runs of up to 256
 * vertices from a start (VB_VERTEX_BATCH 0x1814: (count - 1) << 24 | start) */
void tnt2_rankine_vtxbuf(const uint32_t off[16])
{
    tnt2_methods(RK, 0x1680, off, 16);
    m1(0x1710, 0);
}

/* (D6) The sixteen attribute formats as given (type | size << 4 | stride << 8 each, Mesa's nv30_vbo.c; float with
 * size 0: no array, the attribute's value from tnt2_rankine_attr4f), the vertex cache invalidated */
void tnt2_rankine_vtxfmt(const uint32_t v[16])
{
    tnt2_methods(RK, 0x1740, v, 16);
    m1(0x1710, 0);
}

/* (D6) An attribute's value for every vertex while its format has size 0 (VTX_ATTR_4F, Mesa's nv30_emit_vtxattr; never
 * the position's slot 0: writing it emits a vertex) */
void tnt2_rankine_attr4f(int slot, const float v[4])
{
    uint32_t w[4];
    int i;
    for (i = 0; i < 4; i++)
        w[i] = f2u(v[i]);
    tnt2_methods(RK, 0x1c00 + 16 * slot, w, 4);
}

/* (D6; the NV40 class only, as Mesa's nv30_draw_elements) A primitive's indices from video memory: off, 16-bit (u16)
 * or 32-bit, count of them from the start-th, in runs of 256 (VB_INDEX_BATCH) */
void tnt2_curie_idxbuf_draw(int gl_mode, uint32_t off, int u16, uint32_t start, uint32_t count)
{
    uint32_t w[256], h[2];
    int n = 0;
    h[0] = off, h[1] = u16 ? 0x10u : 0u;        /* (IDXBUF_OFFSET, IDXBUF_FORMAT: DMA_VTXBUF0, video memory) */
    if (tex_cache_stale)                        /* (D10: a texture just drawn into, read now; not every draw: 3% of
                                                 * TEXCUBE's engine frames on p4cuda) */
        tex_cache_ctl();
    tnt2_methods(RK, 0x181c, h, 2);
    m1(0x1808, (uint32_t)gl_mode + 1u);
    while (count) {
        const uint32_t k = count < 256u ? count : 256u;
        w[n++] = (k - 1u) << 24 | start;
        start += k, count -= k;
        if (n == 256) {
            tnt2_methods_ni(RK, 0x1824, w, n);
            n = 0;
        }
    }
    if (n)
        tnt2_methods_ni(RK, 0x1824, w, n);
    m1(0x1808, 0);
    tnt2_kick_soon();
}

/* (D6; NV40 class) The value added to every index (VB_ELEMENT_BASE, Mesa's index_bias) */
void tnt2_curie_elem_base(int32_t base) { m1(0x173c, (uint32_t)base); }

void tnt2_rankine_elements16(const uint32_t *pairs, int npairs)
{
    int i;
    for (i = 0; i < npairs; i += 2000)
        tnt2_methods_ni(RK, 0x180c, pairs + i, npairs - i < 2000 ? npairs - i : 2000);
}

void tnt2_rankine_element32(uint32_t index) { m1(0x1810, index); }

void tnt2_rankine_batch(uint32_t start, uint32_t count)
{
    uint32_t w[256];
    int n = 0;
    while (count) {
        const uint32_t k = count < 256u ? count : 256u;
        w[n++] = (k - 1u) << 24 | start;
        start += k, count -= k;
        if (n == 256) {
            tnt2_methods_ni(RK, 0x1814, w, n);
            n = 0;
        }
    }
    if (n)
        tnt2_methods_ni(RK, 0x1814, w, n);
}

void tnt2_rankine_prim_end(void)
{
    m1(0x1808, 0);
    tnt2_kick_soon();
}

void tnt2_rankine_tris(const float *v, int nverts, int floats_per_vertex)
{
    const int per = (2000 / (3 * floats_per_vertex)) * 3;  /* (whole triangles a packet, under 2047 words) */
    int i;
    (void)lay_floats;
    if (tnt2.arch == 40) {                              /* (the NV40's texture cache, before each draw: Mesa's
                                                           nv30_state_validate.c, TEX_CACHE_CTL 2 then 1, 0x1718) */
        m1(0x1fd8, 2);
        m1(0x1fd8, 1);
        m1(0x1718, 0);                                  /* (the same method three times, not a three-word run) */
        m1(0x1718, 0);
        m1(0x1718, 0);
    }
    m1(0x1808, 5);                                      /* BEGIN: triangles */
    for (i = 0; i < nverts; i += per) {
        const int k = nverts - i < per ? nverts - i : per;
        tnt2_methods_ni(RK, 0x1818, (const uint32_t *)(const void *)(v + i * floats_per_vertex), k * floats_per_vertex);
    }
    m1(0x1808, 0);                                      /* END */
    tnt2_kick();
}

/* The formats' codes and component swizzles (Mesa's nv30_format.c table; the swizzles as its swizzle() composes
 * them for the identity view: 0xa9e4 the colour with alpha 1, 0xaae4 with the texel's alpha) */
static const struct { uint8_t code; uint16_t swz; } rk_fmt[] = {
    { 0x05, 0xa9e4 }, { 0x02, 0xaae4 }, { 0x04, 0xaae4 }, { 0x06, 0xaae4 }, { 0x06, 0xa9e4 },
    { 0x00, 0xa9fc }, { 0x00, 0xaaff }, { 0x00, 0x0203 }, { 0x1a, 0xaafc },
    { 0x0c, 0xa9e4 }, { 0x0c, 0xaae4 }, { 0x0e, 0xaae4 }, { 0x0f, 0xaae4 } };
/* the NV40's codes for the same formats (renumbered: Mesa's nv30-40_3d.xml.h, nv30_format.c; the swizzles the same) */
static const uint8_t rk_fmt40[] = { 0x04, 0x02, 0x03, 0x05, 0x05, 0x01, 0x01, 0x01, 0x0b, 0x06, 0x06, 0x07, 0x08 };

void tnt2_rankine_unit(int u, uint32_t off, int fmt, int lw, int lh, int levels, int min, int mip, int mag, int wrap_s,
                       int wrap_t)
{
    tnt2_rankine_unit_q(u, off, fmt, lw, lh, levels, min, mip, mag, wrap_s, wrap_t, 1, 0);
}

/* (Mesa's 0x2dc4 with the trilinear optimisation off: with it on, t37's isotropic floor went grey a band early on the
   7600 GT, 1% of its pixels up to 49 levels from Mesa's; off, the same as Mesa's) */
uint32_t tnt2_rk_filtopt40 = 0x2dc0u;

/* (D10b) the NV30's codes for a rectangle (pitch-linear, texel coordinates: Mesa's nv30-40_3d.xml.h *_RECT; the same
 * swizzles; 0: none, DXT) */
static const uint8_t rk_rect30[] = { 0x11, 0x10, 0x1d, 0x12, 0x12, 0x13, 0x13, 0x13, 0x20, 0, 0, 0, 0 };

int tnt2_rankine_rect_ok(int fmt) { return tnt2.arch == 40 || rk_rect30[fmt] != 0; }

void tnt2_rankine_unit_any(int u, const tnt2_rk_layout *l, int min, int mip, int mag, int wrap_s, int wrap_t,
                           int aniso, int bias256)
{
    uint32_t v[8];
    const uint32_t minc = mip == 0 ? (min ? 2u : 1u) : mip == 1 ? (min ? 4u : 3u) : (min ? 6u : 5u);
    const uint32_t max_lod = mip ? (uint32_t)(l->levels - 1) * 256u : 0u;
    const int fmt = l->fmt;
    v[0] = l->off;
    if (tnt2.arch == 40) {                      /* (as unit_q's, with Mesa's CUBIC 0x4, LINEAR 0x2000, RECT 0x4000) */
        v[1] = 0x1u | 0x8u | 0x20u | (l->cube ? 0x4u : 0u) | (l->pitch ? 0x2000u : 0u) | (l->rect ? 0x4000u : 0u) |
               (uint32_t)rk_fmt40[fmt] << 8 | 0x8000u | (uint32_t)l->levels << 16;
        v[2] = (uint32_t)wrap_s | (uint32_t)wrap_t << 8 | 1u << 16;
        v[3] = 0x80000000u | max_lod << 7 |
               (aniso >= 16 ? 0x70u : aniso >= 12 ? 0x60u : aniso >= 10 ? 0x50u : aniso >= 8 ? 0x40u
                : aniso >= 6 ? 0x30u : aniso >= 4 ? 0x20u : aniso >= 2 ? 0x10u : 0u);
        v[4] = rk_fmt[fmt].swz;
        v[5] = minc << 16 | (mag ? 2u : 1u) << 24 | 0x2000u |
               ((uint32_t)(bias256 > 4095 ? 4095 : bias256 < -4096 ? -4096 : bias256) & 0x1fffu);
        v[6] = (uint32_t)l->w << 16 | (uint32_t)l->h;
        v[7] = 0;
        tnt2_methods(RK, 0x1a00 + 0x20u * (uint32_t)u, v, 8);
        m1(0x1840 + 4u * (uint32_t)u, 0x00100000u | (uint32_t)(l->pitch & 0xffff));   /* TEX_SIZE1: depth 1, pitch */
        m1(0x0b00 + 4u * (uint32_t)u, tnt2_rk_filtopt40);
        return;
    }
    v[1] = 0x1u | 0x8u | 0x20u | (l->cube ? 0x4u : 0u) | (uint32_t)(l->rect ? rk_rect30[fmt] : rk_fmt[fmt].code) << 8 |
           (l->levels > 1 ? 0x80000u : 0u) | 0x10000u | (uint32_t)l->lw << 20 | (uint32_t)l->lh << 24;
    v[2] = (uint32_t)wrap_s | (uint32_t)wrap_t << 8 | 1u << 16;
    v[3] = 0x40000000u | max_lod << 6;
    v[4] = rk_fmt[fmt].swz | (l->rect ? (uint32_t)l->pitch << 16 : 0u);    /* (a rectangle's pitch: TEX_SWIZZLE 16-31) */
    v[5] = minc << 16 | (mag ? 2u : 1u) << 24 | 0x2000u;
    v[6] = (uint32_t)l->w << 16 | (uint32_t)l->h;
    v[7] = 0;
    tnt2_methods(RK, 0x1a00 + 0x20u * (uint32_t)u, v, 8);
    m1(0x0b00 + 4u * (uint32_t)u, 4);
}

void tnt2_rankine_unit_q(int u, uint32_t off, int fmt, int lw, int lh, int levels, int min, int mip, int mag,
                         int wrap_s, int wrap_t, int aniso, int bias256)
{
    uint32_t v[8];
    const uint32_t minc = mip == 0 ? (min ? 2u : 1u) : mip == 1 ? (min ? 4u : 3u) : (min ? 6u : 5u);
    const uint32_t max_lod = mip ? (uint32_t)(levels - 1) * 256u : 0u;
    v[0] = off;
    if (tnt2.arch == 40) {
        /* (the NV40: DMA0, NO_BORDER, 2D, the format's NV40 code, bit 15 always, the levels' count at bit 16; no log2
           size, swizzled; ENABLE at bit 31 with the LODs one bit up; TEX_SIZE1 per unit; Mesa's nv30_texture.c) */
        v[1] = 0x1u | 0x8u | 0x20u | (uint32_t)rk_fmt40[fmt] << 8 | 0x8000u | (uint32_t)levels << 16;
        v[2] = (uint32_t)wrap_s | (uint32_t)wrap_t << 8 | 1u << 16;
        /* (ANISO, Mesa's nv30_texture.c) */
        v[3] = 0x80000000u | max_lod << 7 |
               (aniso >= 16 ? 0x70u : aniso >= 12 ? 0x60u : aniso >= 10 ? 0x50u : aniso >= 8 ? 0x40u
                : aniso >= 6 ? 0x30u : aniso >= 4 ? 0x20u : aniso >= 2 ? 0x10u : 0u);
        v[4] = rk_fmt[fmt].swz;
        v[5] = minc << 16 | (mag ? 2u : 1u) << 24 | 0x2000u |
               ((uint32_t)(bias256 > 4095 ? 4095 : bias256 < -4096 ? -4096 : bias256) & 0x1fffu);
        v[6] = (1u << lw) << 16 | (1u << lh);
        v[7] = 0;
        tnt2_methods(RK, 0x1a00 + 0x20u * (uint32_t)u, v, 8);
        m1(0x1840 + 4u * (uint32_t)u, 0x00100000u);     /* TEX_SIZE1: depth 1, no pitch (swizzled) */
        m1(0x0b00 + 4u * (uint32_t)u, tnt2_rk_filtopt40);   /* TEX_FILTER_OPTIMIZATION */
        return;
    }
    v[1] = 0x1u | 0x8u | 0x20u | (uint32_t)rk_fmt[fmt].code << 8 | (levels > 1 ? 0x80000u : 0u) | 0x10000u |
           (uint32_t)lw << 20 | (uint32_t)lh << 24;     /* DMA0, NO_BORDER, 2D, the format, MIPMAP, its size */
    v[2] = (uint32_t)wrap_s | (uint32_t)wrap_t << 8 | 1u << 16;   /* (R: repeat) */
    v[3] = 0x40000000u | max_lod << 6;                  /* ENABLE, the LODs 0 to the last */
    v[4] = rk_fmt[fmt].swz;
    v[5] = minc << 16 | (mag ? 2u : 1u) << 24 | 0x2000u;
    v[6] = (1u << lw) << 16 | (1u << lh);               /* NPOT_SIZE: the size */
    v[7] = 0;                                           /* the border colour */
    tnt2_methods(RK, 0x1a00 + 0x20u * (uint32_t)u, v, 8);
    m1(0x0b00 + 4u * (uint32_t)u, 4);                   /* TEX_FILTER_OPTIMIZATION, Mesa's */
}

void tnt2_rankine_unit_off(int u) { m1(0x1a0c + 0x20u * (uint32_t)u, 0); }

void tnt2_rankine_unit_border(int u, uint32_t border) { m1(0x1a1c + 0x20u * (uint32_t)u, border); }

void tnt2_rankine_unit_z(int u, uint32_t off, int fmt, int lw, int lh, int min, int mag, int wrap_s, int wrap_t,
                         int rcomp, uint32_t swz, uint32_t border)
{
    tnt2_rankine_unit_z2(u, off, fmt, 1 << lw, 1 << lh, 0, 0, min, mag, wrap_s, wrap_t, rcomp, swz, border);
}

/* (D10b) as unit_z, any size: pitch-linear (pitch bytes a row, the NV40's LINEAR), a rectangle (RECT) */
void tnt2_rankine_unit_z2(int u, uint32_t off, int fmt, int w, int h, int pitch, int rect, int min, int mag,
                          int wrap_s, int wrap_t, int rcomp, uint32_t swz, uint32_t border)
{
    uint32_t v[8];
    /* (Mesa's NV40 codes: Z24 0x10, Z16 0x12; without the compare A16L16 0x15 / A8L8 (L8A8's) 0x0b) */
    const uint32_t code = rcomp >= 0 ? (fmt == TNT2_RK_Z16 ? 0x12u : 0x10u) : (fmt == TNT2_RK_Z16 ? 0x0bu : 0x15u);
    if (tnt2.arch != 40) {                      /* (D10b, the NV30 behind DGL_NV30_D10B: nv30-40_3d.xml.h's Z24 0x2a, Z16
                                                 * 0x2c; without the compare HILO16 0x33 / A8L8 0x1a, as the NV40's
                                                 * A16L16 / A8L8; swizzled, a power of two: unit_q's NV30 words) */
        const uint32_t c30 = rcomp >= 0 ? (fmt == TNT2_RK_Z16 ? 0x2cu : 0x2au) : (fmt == TNT2_RK_Z16 ? 0x1au : 0x33u);
        int lw = 0, lh = 0;
        while ((1 << lw) < w) lw++;
        while ((1 << lh) < h) lh++;
        (void)pitch, (void)rect;
        v[0] = off;
        v[1] = 0x1u | 0x8u | 0x20u | c30 << 8 | 0x10000u | (uint32_t)lw << 20 | (uint32_t)lh << 24;
        v[2] = (uint32_t)wrap_s | (uint32_t)wrap_t << 8 | 1u << 16 | (rcomp >= 0 ? (uint32_t)rcomp << 28 : 0u);
        v[3] = 0x40000000u;
        v[4] = swz;
        v[5] = (min ? 2u : 1u) << 16 | (mag ? 2u : 1u) << 24 | 0x2000u;
        v[6] = (uint32_t)w << 16 | (uint32_t)h;
        v[7] = border;
        tnt2_methods(RK, 0x1a00 + 0x20u * (uint32_t)u, v, 8);
        m1(0x0b00 + 4u * (uint32_t)u, 4);
        return;
    }
    v[0] = off;
    v[1] = 0x1u | 0x8u | 0x20u | code << 8 | 0x8000u | 1u << 16 | (pitch ? 0x2000u : 0u) | (rect ? 0x4000u : 0u);
    v[2] = (uint32_t)wrap_s | (uint32_t)wrap_t << 8 | 1u << 16 | (rcomp >= 0 ? (uint32_t)rcomp << 28 : 0u);
    v[3] = 0x80000000u;
    v[4] = swz;
    v[5] = (min ? 2u : 1u) << 16 | (mag ? 2u : 1u) << 24 | 0x2000u;
    v[6] = (uint32_t)w << 16 | (uint32_t)h;
    v[7] = border;
    tnt2_methods(RK, 0x1a00 + 0x20u * (uint32_t)u, v, 8);
    m1(0x1840 + 4u * (uint32_t)u, 0x00100000u | (uint32_t)(pitch & 0xffff));
    m1(0x0b00 + 4u * (uint32_t)u, tnt2_rk_filtopt40);
}

/* (D3, the NV40) A linear texture of one level at off, w x h texels at pitch_bytes, bilinear, clamped to its edge:
 * TEX_FORMAT's LINEAR (0x2000), TEX_SIZE1's pitch, NPOT_SIZE the size (Mesa's nv30_texture.c); coordinates
 * normalized. The multisample resolve's source. */
void tnt2_rankine_unit_linear(int u, uint32_t off, int fmt, int w, int h, int pitch_bytes)
{
    uint32_t v[8];
    v[0] = off;
    v[1] = 0x1u | 0x8u | 0x20u | (uint32_t)rk_fmt40[fmt] << 8 | 0x8000u | 0x2000u | 1u << 16;
    v[2] = 3u | 3u << 8 | 1u << 16;                    /* (CLAMP_TO_EDGE in s and t) */
    v[3] = 0x80000000u;
    v[4] = rk_fmt[fmt].swz;
    v[5] = 2u << 16 | 2u << 24 | 0x2000u;               /* (LINEAR both ways) */
    v[6] = (uint32_t)w << 16 | (uint32_t)h;
    v[7] = 0;
    tnt2_methods(RK, 0x1a00 + 0x20u * (uint32_t)u, v, 8);
    m1(0x1840 + 4u * (uint32_t)u, 0x00100000u | ((uint32_t)pitch_bytes & 0xffffu));
    m1(0x0b00 + 4u * (uint32_t)u, tnt2_rk_filtopt40);
}

/* (D3) MULTISAMPLE_CONTROL (0x1d7c): bit 0 multisampling, 4 alpha to coverage, 8 alpha to one, the sample mask in
 * bits 16-31, which gates every write, multisampling on or off: 0 draws nothing (Mesa's nv30_state_validate.c) */
void tnt2_rankine_ms_control(uint32_t ctrl) { m1(0x1d7c, ctrl); }

void tnt2_rankine_depth(int test, uint32_t func, int write)
{
    uint32_t v[3];
    v[0] = func, v[1] = write ? 1u : 0u, v[2] = test ? 1u : 0u;  /* DEPTH_FUNC, DEPTH_WRITE_ENABLE, DEPTH_TEST_ENABLE */
    tnt2_methods(RK, 0x0a6c, v, 3);
}

void tnt2_rankine_stencil(int on, uint32_t func, int ref, int mask, int wmask, uint32_t fail, uint32_t zfail,
                          uint32_t zpass)
{
    uint32_t v[8];
    v[0] = on ? 1u : 0u, v[1] = (uint32_t)wmask & 0xFFu, v[2] = func, v[3] = (uint32_t)ref & 0xFFu;
    v[4] = (uint32_t)mask & 0xFFu, v[5] = fail, v[6] = zfail, v[7] = zpass;
    tnt2_methods(RK, 0x0328, v, 8);                     /* the front stencil, 0x328-0x344 in order */
}

/* (D9) The back faces' stencil (STENCIL(1), 0x348-0x364: Mesa's two-sided stencil): on, its own state; off, the
 * front's for both faces. The operations as GL's enums, GL_INCR_WRAP and GL_DECR_WRAP included (Mesa's nvgl_stencil_op) */
void tnt2_rankine_stencil_back(int on, uint32_t func, int ref, int mask, int wmask, uint32_t fail, uint32_t zfail,
                               uint32_t zpass)
{
    uint32_t v[8];
    if (!on) {
        m1(0x0348, 0);
        return;
    }
    v[0] = 1u, v[1] = (uint32_t)wmask & 0xFFu, v[2] = func, v[3] = (uint32_t)ref & 0xFFu;
    v[4] = (uint32_t)mask & 0xFFu, v[5] = fail, v[6] = zfail, v[7] = zpass;
    tnt2_methods(RK, 0x0348, v, 8);
}

/* (D9) Occlusion queries (Mesa's nv30_query.c): DMA_QUERY on the video memory's object (the null object there raises an
 * interrupt: bound only when a query is first used); begin QUERY_RESET 1 and QUERY_ENABLE 1; end QUERY_GET (report 1,
 * the samples passed, to the 16 bytes at off: word 2 the count, word 3's top byte 0 once written) and QUERY_ENABLE 0 */
void tnt2_curie_query_dma(void) { m1(0x01a8, H_DMAVRAM); }
void tnt2_curie_query_begin(void)
{
    m1(0x17c8, 1);
    m1(0x17cc, 1);
}
void tnt2_curie_query_end(uint32_t off)
{
    m1(0x1800, 1u << 24 | (off & 0x00FFFFFFu));
    m1(0x17cc, 0);
    tnt2_kick();
}

void tnt2_rankine_blend(int on, uint32_t src, uint32_t dst)
{
    m1(0x0310, on ? 1u : 0u);
    m1(0x0314, src << 16 | src);                        /* (alpha's factor high, colour's low) */
    m1(0x0318, dst << 16 | dst);
    m1(0x0320, tnt2.arch == 40 ? 0x80068006u : 0x8006u);    /* FUNC_ADD (the NV40: alpha's in the high half too) */
}

void tnt2_rankine_alpha_test(int on, uint32_t func, int ref)
{
    uint32_t v[3];
    v[0] = on ? 1u : 0u, v[1] = func, v[2] = (uint32_t)ref & 0xFFu;
    tnt2_methods(RK, 0x0304, v, 3);
}

void tnt2_rankine_color_mask(unsigned rgba)
{
    m1(0x0324, ((rgba >> 3) & 1u) << 24 | (rgba & 1u) << 16 | ((rgba >> 1) & 1u) << 8 | ((rgba >> 2) & 1u));
}

void tnt2_rankine_clear(uint32_t colour, uint32_t depth, unsigned mask)
{
    uint32_t v[3];
    int i;
    v[0] = depth, v[1] = colour, v[2] = mask;
    for (i = 0; i < (tnt2.arch == 40 ? 1 : 2); i++)     /* (twice on the NV3x: "fixes clears sometimes not clearing") */
        tnt2_methods(RK, 0x1d8c, v, 3);
    tnt2_kick();
}

/* ---- FX4: GL's texture environments as a fragment program (the words: rkfprog.c) ------------------------------- */
unsigned tnt2_rankine_fprog_gl(uint32_t off, int n, const tnt2_stage *st, const float env[2][4], int fog, float fa,
                               float fb, const float *fogc)
{
    static uint32_t w[TNT2_FPROG_WORDS];
    unsigned tex;
    int regs;
    const int nw = tnt2_rankine_fprog_build(w, &tex, &regs, n, st, env, fog, fa, fb, fogc);
    /* written (the caller keeps the engine off memory it may be reading: the back end's slots), then used */
    volatile uint32_t *d = (volatile uint32_t *)(tnt2_fb + off);
    int i;
    for (i = 0; i < nw; i++)
        d[i] = w[i];
    (void)d[0];
    tnt2_rankine_fprog_use(off, tex | (unsigned)regs << 16);
    return tex | (unsigned)regs << 16;
}

unsigned tnt2_rankine_fprog_glide(uint32_t off, int textured, const tnt2_ghalf *c, const tnt2_ghalf *a,
                                  int alpha_times_texel, int fog, const float *fogc)
{
    static uint32_t w[TNT2_FPROG_WORDS];
    unsigned tex;
    int regs;
    const int nw = tnt2_rankine_fprog_glide_build(w, &tex, &regs, textured, c, a, alpha_times_texel, fog, fogc);
    volatile uint32_t *d = (volatile uint32_t *)(tnt2_fb + off);
    int i;
    for (i = 0; i < nw; i++)
        d[i] = w[i];
    (void)d[0];
    tnt2_rankine_fprog_use(off, tex | (unsigned)regs << 16);
    return tex | (unsigned)regs << 16;
}

void tnt2_rankine_fprog_use(uint32_t off, unsigned use)
{
    const unsigned regs = use >> 16 < 2 ? 2u : use >> 16;
    m1(0x08e4, off | 1u);
    if (tnt2.arch == 40) {
        m1(0x1d60, regs << 24);
        m1(0x0b40, 0);
        return;
    }
    m1(0x1d60, (regs - 1u) / 2u);                       /* (the registers used less one, halved: Mesa's count) */
    m1(0x1450, 0x00010004);
    m1(0x023c, use & 0xFFFFu);
}

void tnt2_rankine_scissor(int x0, int y0, int x1, int y1)
{
    uint32_t v[2];
    if (x1 <= x0 || y1 <= y0)
        x0 = y0 = 4000, x1 = y1 = 4001;                 /* (nothing: off the screen) */
    v[0] = (uint32_t)(x1 - x0) << 16 | (uint32_t)x0, v[1] = (uint32_t)(y1 - y0) << 16 | (uint32_t)y0;
    tnt2_methods(RK, 0x08c0, v, 2);
}

/* (D7-D9) Programs' vertices on the CPU path (the NV40): attribute i moved to output out[i] by the NV40's MOV words
 * (layout_gl's), four floats each; result_en the outputs the fragment program reads (Mesa's VP_RESULT_EN bits:
 * COL0 0, COL1 1, FOGC 4, the sets from 14) */
void tnt2_curie_layout_prog(int na, const int *out, uint32_t result_en)
{
    uint32_t vp[4 * 16];
    int comps[16], i, k = 0;
    if (tnt2.arch == 30) {
        /* (P4, the NV30: layout_gl's MOV words, its outputs' numbers (HPOS 0, COL0 3, COL1 4, FOGC 5, the sets 8 up);
         * no VP_ATTRIB_EN/RESULT_EN: the fragment program's sets by TEX_UNITS_ENABLE, curie_fprog_use's) */
        for (i = 0; i < na && i < 16; i++) {
            const int o = out[i];
            const uint32_t o30 = o == 0 ? 0u : o == 1 ? 3u : o == 2 ? 4u : o == 5 ? 5u : (uint32_t)o + 1u;
            vp[k++] = 0x001f38d8, vp[k++] = 0x0080001bu | (uint32_t)i << 9, vp[k++] = 0x0836106c;
            vp[k++] = 0x2000f800u | o30 << 2 | (i == na - 1 ? 1u : 0u);
            comps[i] = 4;
        }
        (void)result_en;
        tnt2_rankine_vprog(vp, na, 0x103);
        tnt2_rankine_layout(na, comps);
        return;
    }
    for (i = 0; i < na && i < 16; i++) {
        vp[k++] = 0x401f9c6c, vp[k++] = 0x0040000du | (uint32_t)i << 8, vp[k++] = 0x8106c083;
        vp[k++] = 0x6041ff80u | (uint32_t)out[i] << 2 | (i == na - 1 ? 1u : 0u);
        comps[i] = 4;
    }
    tnt2_rankine_vprog(vp, na, 0x103);
    tnt2_curie_vp_io((1u << na) - 1u, result_en);
    tnt2_rankine_layout(na, comps);
}

/* (D8) A program of nvfp.c's at off (written there by the caller) in use: its registers and FP_CONTROL's own bits
 * (KIL, the depth), Mesa's nv30_fragprog_validate */
void tnt2_curie_fprog_use(uint32_t off, int regs, uint32_t control, unsigned tex_units)
{
    if (regs < 2)
        regs = 2;
    m1(0x08e4, off | 1u);
    if (tnt2.arch == 40) {
        m1(0x1d60, (uint32_t)regs << 24 | control);
        m1(0x0b40, 0);
        return;
    }
    m1(0x1d60, (uint32_t)(regs - 1) / 2u | control);
    m1(0x1450, 0x00010004);
    m1(0x023c, tex_units);
}

/* (D8) COORD_CONVENTIONS: the height, the origin (0x1000 inverted: GL's y up on a window's rows down), the centre */
void tnt2_rankine_coord_conv(uint32_t v) { m1(0x1d88, v); }

void tnt2_rankine_layout_gl(int n, int fog)
{
    uint32_t vp[4 * 6];
    int comps[6], i, k = 0;
    const int na = 2 + n + (fog != 0);
    if (tnt2.arch == 40) {
        /* (the NV40's MOV o[out], a[i]: Mesa's Curie words; HPOS 0, COL0 1, the sets 7, 8, 9; then the enables) */
        uint32_t result = 1u;
        for (i = 0; i < na; i++) {
            const uint32_t out = i == 0 ? 0u : i == 1 ? 1u : 7u + (uint32_t)(i - 2);
            vp[k++] = 0x401f9c6c, vp[k++] = 0x0040000du | (uint32_t)i << 8, vp[k++] = 0x8106c083;
            vp[k++] = 0x6041ff80u | out << 2 | (i == na - 1 ? 1u : 0u);
            comps[i] = 4;
            if (i >= 2)
                result |= 0x4000u << (i - 2);
        }
        tnt2_rankine_vprog(vp, na, 0x103);
        tnt2_curie_vp_io((1u << na) - 1u, result);
        tnt2_rankine_layout(na, comps);
        return;
    }
    for (i = 0; i < na; i++) {
        const uint32_t out = i == 0 ? 0u : i == 1 ? 3u : 8u + (uint32_t)(i - 2);   /* HPOS, COL0, TEX0.. */
        vp[k++] = 0x001f38d8, vp[k++] = 0x0080001bu | (uint32_t)i << 9, vp[k++] = 0x0836106c;
        vp[k++] = 0x2000f800u | out << 2 | (i == na - 1 ? 1u : 0u);
        comps[i] = 4;
    }
    tnt2_rankine_vprog(vp, na, 0x103);
    tnt2_rankine_layout(na, comps);
}
