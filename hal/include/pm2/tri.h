/* tri.h - the Permedia 2 layer's 3D (docs/permedia2.md, PM2; the SiS 6326 and Permedia 2 plan's PM2 row): triangles
 * through the Delta unit's float vertex stores (it sorts the vertices, culls by the sign of the area and computes
 * every unit's start and gradients itself: TI's Programmer's Reference 5.2), the localbuffer (Z16, or Z15 and a
 * one-bit stencil in bit 15), the texture units (no mipmaps: one map a triangle; NEAREST or LINEAR for both
 * directions; clamp, repeat or mirror; the 256-entry texel LUT for CI8 and CI4, and for L/A/I through CI8), the
 * RGB texture application (MODULATE, DECAL, COPY), per-vertex fog, AlphaBlendMode's Operation field (GLINT's
 * source and destination factors: TI documents three codes, the rest are tried on the card), the chroma test in the
 * YUV unit, and the Color Format unit. No open 3D driver exists for this chip: every register here is from TI's
 * references (private, facts only; the register's section named beside it) and GLINT's encodings in Mesa's gamma
 * driver (MIT), and every convention the references leave open is a variable here, measured by PM2TRI0 and PM2TRI.
 *
 * Safety: every FIFO write waited for (pm2_fifo_wait: InFIFOSpace, bounded); pm2_3d_sync is the Sync tag; a wait
 * that runs out marks the engine dead and nothing more is sent. The output FIFO (region 0's 0x2000-0x2FFF) is read
 * only by pm2_sync. 2D and 3D share the units: pm2_3d_begin sends the whole 3D state, pm2_3d_end puts 2D's back. */
#ifndef PM2_TRI_H
#define PM2_TRI_H
#include <stdint.h>

typedef struct {
    float x, y;                     /* the target's pixels, y down from its top left */
    float z;                        /* 0..1 */
    float q;                        /* 1/w: 1 for affine texturing */
    uint32_t argb;                  /* the colour and alpha, 8 bits each */
    float f;                        /* fog: 1 none .. 0 all fog colour (the chip's index: C = f Ci + (1 - f) Cfog) */
    float u, v;                     /* texture coordinates, normalised: 1 = the map's width, height */
} pm2_vertex;

/* DepthMode's and StencilMode's comparisons (TI 5.6, table 5.13) */
enum { PM2_Z_NEVER, PM2_Z_LESS, PM2_Z_EQUAL, PM2_Z_LEQUAL, PM2_Z_GREATER, PM2_Z_NOTEQUAL, PM2_Z_GEQUAL, PM2_Z_ALWAYS };
/* StencilMode's updates (TI table 5.11) */
enum { PM2_S_KEEP, PM2_S_ZERO, PM2_S_REPLACE, PM2_S_INCR, PM2_S_DECR, PM2_S_INVERT };

/* AlphaBlendMode's Operation (bits 1-7) as GLINT encodes it (Mesa's gamma_regs.h AB_Src_* and AB_Dst_*): the source
   factor in its low 4 bits, the destination's in its high 3. TI's table documents only 84 "Blend" (SRC_ALPHA,
   ONE_MINUS_SRC_ALPHA), 81 "PreMult" (ONE, ONE_MINUS_SRC_ALPHA) and 16 "Format" (ZERO, ONE: the destination kept);
   the others are the card's to say (PM2TRI's blend-codes). */
enum { PM2_BS_ZERO, PM2_BS_ONE, PM2_BS_DST_COLOR, PM2_BS_INV_DST_COLOR, PM2_BS_SRC_ALPHA, PM2_BS_INV_SRC_ALPHA,
       PM2_BS_DST_ALPHA, PM2_BS_INV_DST_ALPHA, PM2_BS_SRC_ALPHA_SAT };
enum { PM2_BD_ZERO, PM2_BD_ONE, PM2_BD_SRC_COLOR, PM2_BD_INV_SRC_COLOR, PM2_BD_SRC_ALPHA, PM2_BD_INV_SRC_ALPHA,
       PM2_BD_DST_ALPHA, PM2_BD_INV_DST_ALPHA };
#define PM2_BLEND_OP(src, dst)  ((uint32_t)(src) | (uint32_t)(dst) << 4)
#define PM2_BLEND_TI_BLEND      84u
#define PM2_BLEND_TI_PREMULT    81u
#define PM2_BLEND_TI_FORMAT     16u

/* TextureColorMode's RGB ("OpenGL") applications (TI 5.12.1, the register's bits 1-3) */
enum { PM2_ENV_MODULATE = 0, PM2_ENV_DECAL = 1, PM2_ENV_COPY = 3 };
/* TextureReadMode's wraps */
enum { PM2_WRAP_CLAMP = 0, PM2_WRAP_REPEAT = 1, PM2_WRAP_MIRROR = 2 };
/* TextureDataFormat's formats (its 4 bits plus the extension bit as bit 4: TI's table 4.1), in RGB order (red in
   the high bits: ARGB8888, ARGB1555, ARGB4444, RGB565, RGB332); CI8 and CI4 index the texel LUT */
enum { PM2_TF_8888 = 0, PM2_TF_5551 = 1, PM2_TF_4444 = 2, PM2_TF_332 = 5, PM2_TF_2321 = 9, PM2_TF_CI8 = 14,
       PM2_TF_CI4 = 15, PM2_TF_565 = 16, PM2_TF_YUV444 = 18, PM2_TF_YUV422 = 19 };

typedef struct {
    uint32_t base;                  /* the map's first texel's byte in video memory (texel aligned) */
    int fmt;                        /* PM2_TF_* */
    int lw, lh;                     /* log2 of the width and height, 0-11 (non-square is fine) */
    int linear;                     /* bilinear for magnification and minification alike (one bit: TI 5.8.3) */
    int wrap_s, wrap_t;             /* PM2_WRAP_* */
    int env;                        /* PM2_ENV_* */
    int lut;                        /* the texel LUT: CI8 and CI4 index it; other formats go through it a
                                       component at a time (TI 5.8.4) */
    int lut_page;                   /* CI4: which 16 entries (TexelLUTIndex's upper 4 bits) */
    int no_alpha;                   /* TextureDataFormat's NoAlphaBuffer: alpha read as the maximum */
    int alpha_map;                  /* 0 off, 1 include, 2 exclude: the colour-key test before filtering, keyed
                                       texels' alpha 0 (TI 5.8.8; am_lo/am_hi ARGB, inclusive) */
    uint32_t am_lo, am_hi;
} pm2_texture;

/* ---- tri.c */
int  pm2_3d_begin(void);            /* the 3D state sent (all of it: 2D shares the units); after a mode set. 0, -1 */
void pm2_3d_end(void);              /* a Sync, then 2D's state back (pm2_engine_init) */
/* The colour buffer: off a multiple of the pixel's bytes, pitch_px one of TI's widths, bpp 16 (RGB565) or 32
   (ARGB8888); the user scissor 0..w x 0..h (its maximum exclusive: TI 5.4) */
int  pm2_3d_target(uint32_t off, int pitch_px, int bpp, int w, int h);
/* The localbuffer: off even, pitch_px one of TI's widths; stencil 0: Z16, 1: Z15 + S1 (bit 15) */
int  pm2_3d_zbuf(uint32_t off, int pitch_px, int stencil);
void pm2_3d_depth(int test, int func, int write);
void pm2_3d_stencil(int test, int func, int ref, int sfail, int dpfail, int dppass);
void pm2_3d_blend(int on, uint32_t op);     /* op: PM2_BLEND_OP(source, destination) */
void pm2_3d_fog(int on, uint32_t rgb);      /* the fog colour 0xRRGGBB */
void pm2_3d_dither(int on);
void pm2_3d_smooth(int on);         /* 0: flat (pm2_3d_flat_mode says how), 1: Gouraud (the default) */
/* Back faces by the Delta (DeltaMode BackFaceCull + the draw command's RejectNegativeFace): 0 none, 1 those of
   negative area, 2 positive. Which winding on screen is "negative" is the card's to say (PM2TRI0's cull). */
void pm2_3d_cull(int which);
void pm2_3d_texture(const pm2_texture *t);  /* NULL: texturing off */
/* The chroma test (YUVMode TestMode, TI 5.9.1) on Texel0, RGB data: 0 off, 1 pass inside [lo, hi], 2 fail inside;
   reject_texel 1: a failing fragment is drawn untextured instead of dropped. lo and hi ARGB. */
void pm2_3d_chroma(int mode, uint32_t lo, uint32_t hi, int reject_texel);
/* One triangle, any order and winding: 0 sent, 1 skipped (no area, or culled on the host side), -1 dead */
int  pm2_tri(const pm2_vertex *a, const pm2_vertex *b, const pm2_vertex *c);
/* pm2_3d_reuse (1, the default; DOS-GL's DGL_PM2_REUSE=0 turns it off): the Delta's vertex stores keep their values
   (TI 5.2), so a triangle sends only the slots its stores don't already hold - each vertex put in the store holding
   most of it (any order unless the Delta culls: then rotations only), the slots the state doesn't read left out (z
   without the localbuffer). 0: every slot of every vertex, in their old order, as before (word for word: the host
   test's hash). pm2_3d_reused counts the slots not sent. pm2_3d_forget: what the stores hold taken as unknown (after
   a reset, a mode set, at pm2_3d_begin and pm2_3d_end, and at each frame's start: a frame's stream stands alone). */
extern int pm2_3d_reuse;
extern uint32_t pm2_3d_reused;
void pm2_3d_forget(void);
int  pm2_3d_is_on(void);            /* between pm2_3d_begin and pm2_3d_end, the engine not dead */
/* A frame's fence: value written at video memory's off (8-byte aligned) by a one-pixel block fill through the
   pipeline, after all before it (after a queued flip's blank, too), the 3D state put back. 16 bits: value's low half.
   0 sent, -1 not (3D off, dead) */
int  pm2_3d_fence(uint32_t off, uint32_t value);
int  pm2_3d_sync(void);             /* everything drawn: 0, or -1 (dead) */
/* Block fills of the target (colour, its raw pixel) and the localbuffer (z, its raw 16 bits: stencil in bit 15
   with Z15) under the 3D state (TI 5.3.6: block fills use the rasteriser and the frame buffer writer only), a
   WaitForCompletion after (TI 5.5: localbuffer reads aren't ordered with frame buffer writes) */
void pm2_3d_clear(int colour, uint32_t pixel, int depth, uint32_t z);

/* The texel LUT: n entries ARGB from index first (TexelLUTIndex, then TexelLUTData, its index moving on: TI 5.8.6) */
void pm2_3d_lut(int first, const uint32_t *argb, int n);

/* (PM4) The frame buffer's bits written, raw (FBHardwareWriteMask: SGRAM's per-bit masks, TI 5.10.7; a 16-bit mask in
   both halves): GL's colour mask. All ones by default and at pm2_3d_begin. */
void pm2_3d_write_mask(uint32_t raw);
/* The stencil's compare and write masks (StencilData bits 8 and 16; one bit each): GL's stencil mask and writemask */
void pm2_3d_stencil_masks(int compare, int write);
/* The user scissor within the target (inclusive-exclusive; pm2_3d_target sets the whole target) */
void pm2_3d_clip(int x0, int y0, int x1, int y1);
/* The chroma test's bounds alone (ARGB), the mode as pm2_3d_chroma set it: a per-triangle alpha test's */
void pm2_3d_chroma_bounds(uint32_t lo, uint32_t hi);
/* A rectangle (x0, y0 to x1, y1 exclusive) of the target and the localbuffer filled under the 3D state, through
   raw write masks (colour_mask: the pixel's bits written; z_mask: the localbuffer's, 7FFFh the depth, 8000h the
   stencil with Z15 + S1), then a WaitForCompletion; the write mask put back. The user scissor is the rectangle
   meanwhile (it clips block fills: TI 5.4.1) and texturing off (with it on, a block fill's mask is read as a
   texture: TI 5.8.7); both put back. */
void pm2_3d_clear_rect(int x0, int y0, int x1, int y1, int colour, uint32_t pixel, uint32_t colour_mask, int depth,
                       uint32_t z, uint32_t z_mask);

/* The conventions the references leave open, as variables (the probes set them from what they measure):
     pm2_3d_xy_bias    added to x and y (0)
     pm2_3d_st_texels  0: s = u x pm2_3d_st_mul (s in maps: 1 = the map's width); 1 (the default): s = u x 2^lw x
                       st_mul (s in texels times a constant). t likewise with v and lh.
     pm2_3d_st_mul     (1/2048: the tualatin's uvscale, 2026-12-11: 2048 texels to 1.0 on 256 and 64 maps alike)
     pm2_3d_st_bias    texels added to u x 2^lw and v x 2^lh before the scale (0)
     pm2_3d_persp      TextureAddressMode's perspective correction: 1 always (q = 1 when affine; the default), 0 only
                       when the triangle's q differ
     pm2_3d_tex_param  DeltaMode's TextureParameterMode: 0 as given, 1 clamped to -1..1, 2 normalised (the default:
                       s, t, q divided by their largest magnitude a triangle, which keeps s/q; TI 5.2)
     pm2_3d_packed     1: the colour as one packed 8888 word (vertex slot 14, DeltaMode ColorOrder ARGB; TI appendix
                       F2.3), 0: four floats (the default)
     pm2_3d_flat_const 1: flat shading by ColorDDAMode's flat mode and ConstantColor (the provoking vertex c's),
                       0: by vertex c's colour in all three (the default)
     pm2_3d_subpixel   the Delta's and the units' sub-pixel correction (1)
     pm2_3d_colour_scale  the float colour sent for a byte: c / scale (255)
     pm2_3d_blend_type AlphaBlendMode's BlendType: -1 (the default) Ramp for TI's PreMult (81) only, as TI says it
                       needs; 0 RGB; 1 Ramp. On the card (RGB) only 84 and 16 blend: every other code writes the source.
     pm2_3d_lb_update_off  1: Window's DisableLBUpdate whenever nothing is written, tests or not (the first runs'
                       rule, which made every depth test pass: kept for PM2TRI's zfunc-lbu); 0 (the default) */
extern float pm2_3d_xy_bias, pm2_3d_st_mul, pm2_3d_st_bias, pm2_3d_colour_scale;
extern int pm2_3d_st_texels, pm2_3d_persp, pm2_3d_tex_param, pm2_3d_packed, pm2_3d_flat_const, pm2_3d_subpixel;
extern int pm2_3d_blend_type, pm2_3d_lb_update_off;
/* pm2_3d_lb_patch     1: the localbuffer patched (LBReadMode bit 19; its block fills through the frame buffer unit in
                       patch mode 0 likewise). TI: "typically results in more efficient memory bandwidth utilization".
                       Only the chip touches the localbuffer (the device's open fills it with one value, any layout).
   pm2_3d_tex_subpatch 1: TextureMapFormat's subpatch mode (bit 17). The texels must be laid out so, which the host
                       doesn't yet do: PM2FILL's timing alone. */
extern int pm2_3d_lb_patch, pm2_3d_tex_subpatch;

/* What the layer sent last (for the probes' logs and the host test) */
extern uint32_t pm2_3d_delta_mode, pm2_3d_draw_cmd;
extern uint32_t pm2_3d_triangles, pm2_3d_words;

/* ---- tex.c: maps in video memory, linear (no patching: TextureMapFormat SubPatch off), each row at the stride of
   TI's table's width at least the map's (32 at least), texels as the format packs them (CI4: the even texel in the
   low nibble, unless pm2_tex_ci4_high) */
int      pm2_tex_bits(int fmt);                 /* 4, 8, 16 or 32; 0 not loadable */
int      pm2_tex_stride(const pm2_texture *t);  /* texels a row */
uint32_t pm2_tex_bytes(const pm2_texture *t);
/* rows of 2^lw texels packed as the format (CI4: two a byte), by the CPU through the aperture after a Sync. 0, -1 */
int      pm2_tex_load(const pm2_texture *t, const void *texels);
/* The same without its Sync (sync 0): for a caller whose blocks no queued drawing can still read - DOS-GL's heap,
   whose blocks given back are retired until a Sync before they're handed out again */
int      pm2_tex_load_ex(const pm2_texture *t, const void *texels, int sync);
extern int pm2_tex_ci4_high;

#endif
