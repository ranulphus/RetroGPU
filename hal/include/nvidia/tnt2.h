/* tnt2.h - the Riva TNT2's register layer (docs/nvidia.md, T1): the NV4 family (the TNT and TNT2) found on PCI and
 * mapped, its graphics engine fed by a command ring in video memory, and its 2D operations. Calls mirror the
 * ViRGE/DX layer's (s3/virge.h) and the Matrox HAL's engine_* where they can. */
#ifndef TNT2_TNT2_H
#define TNT2_TNT2_H

#include <stdint.h>

typedef struct {
    int      bus, dev;
    uint16_t device;            /* the PCI device ID: 0020 TNT, 0028 TNT2, 0029 Ultra, 002C Vanta, 002D M64, 00A0 */
    uint8_t  revision;
    uint32_t bar0, bar1;        /* the register window (16 MB) and the frame buffer */
    uint32_t boot0;             /* PMC_BOOT_0 */
    uint32_t fb_size;           /* bytes of video memory (from PFB_BOOT_0) */
    uint32_t fb_usable;         /* below the 128 KB the layer keeps at the top: the command ring (32 KB), then the
                                   images' scratch (64 KB), the dummy texel, and the NV34's cursor (the last
                                   16 KB); on the NV1x, below the instance memory too (PRAMIN lies
                                   reversed over the top 512 KB there, NPRAMIN on bench E: docs/nv10.md) */
    int      arch;              /* 4: the NV4 family (TNT, TNT2); 10: the NV1x (the NV11: GeForce2 MX, Quadro2 MXR);
                                   30: the NV34 (GeForce FX 5200: docs/nv30.md, the FX plan) */
    const char *name;
} tnt2_chip;

extern tnt2_chip tnt2;
extern volatile uint32_t *tnt2_regs;    /* BAR0, once mapped */
extern volatile uint8_t *tnt2_fb;       /* BAR1, once mapped */

/* The chips the layer drives (vendor 10DE): X(device ID, name) each, for tnt2.c's chip_name and for code without the
 * layer (GLOS's kernel: rg/vramres.h); TNT2_ARCH_OF a listed one's family (tnt2_chip's arch). */
#define TNT2_CHIP_LIST(X) \
    X(0x0020, "Riva TNT") \
    X(0x0028, "Riva TNT2") \
    X(0x0029, "Riva TNT2 Ultra") \
    X(0x002C, "Vanta") \
    X(0x002D, "Riva TNT2 M64") \
    X(0x00A0, "Aladdin TNT2") \
    X(0x0110, "GeForce2 MX")            /* (the NV11, docs/nv10.md: proven on bench E's Quadro2 MXR) */ \
    X(0x0111, "GeForce2 MX 100/200") \
    X(0x0112, "GeForce2 Go") \
    X(0x0113, "Quadro2 MXR") \
    X(0x0320, "GeForce FX 5200")        /* (the NV34, docs/nv30.md: bench G's is a 0322) */ \
    X(0x0321, "GeForce FX 5200 Ultra") \
    X(0x0322, "GeForce FX 5200") \
    X(0x0323, "GeForce FX 5200 LE") \
    X(0x0326, "GeForce FX 5500") \
    X(0x0327, "GeForce FX 5100") \
    X(0x032A, "Quadro NVS 280 PCI") \
    X(0x032B, "Quadro FX 500/600") \
    X(0x0140, "GeForce 6600 GT")        /* (the NV43, docs/nv40.md: p4cuda's is a 014F; envytools' pciid.rst) */ \
    X(0x0141, "GeForce 6600") \
    X(0x0142, "GeForce 6600 LE") \
    X(0x0143, "GeForce 6600 VE") \
    X(0x0145, "GeForce 6610 XL") \
    X(0x0147, "GeForce 6700 XL") \
    X(0x014A, "Quadro NVS 440") \
    X(0x014D, "Quadro FX 550") \
    X(0x014E, "Quadro FX 540") \
    X(0x014F, "GeForce 6200") \
    X(0x0390, "GeForce 7650 GS")        /* (the G73, chipset 0x4B: p4cuda's is a 0391; envytools' pciid.rst) */ \
    X(0x0391, "GeForce 7600 GT") \
    X(0x0392, "GeForce 7600 GS") \
    X(0x0393, "GeForce 7300 GT") \
    X(0x0394, "GeForce 7600 LE") \
    X(0x0395, "GeForce 7300 GT")
#define TNT2_ARCH_OF(id) (((id) & 0x0FF0) == 0x0110 ? 10 : ((id) & 0x0FF0) == 0x0320 ? 30 \
                          : ((id) & 0x0FF0) == 0x0140 || ((id) & 0x0FF0) == 0x0390 ? 40 : 4)
/* The memory's size (tnt2_map's): from the NV1x on, PFB 0x10020C in MB (nv_setup.c); the NV4's PFB_BOOT_0 as
 * nv_setup.c reads it: bit 8 set, a strap in bits 12-15, else a table by bits 0-1 (confirmed on the P3's M64: 32 MB,
 * docs/nvidia.md) */
#define TNT2_NV10_VRAM(pfb_20c)  ((pfb_20c) & 0xFFF00000u)
#define TNT2_NV4_VRAM_STRAP(boot) (((((boot) >> 12) & 0x0F) * 2 + 2) << 20)
#define TNT2_NV4_VRAM_MB         { 32, 4, 8, 16 }
/* The video memory the layer keeps at the top (fb_usable is fb_size less this): its own 128 KB (the command ring, the
 * images' scratch, the dummy texel, the NV34's cursor: nv_driver.c's FbUsableSize before NV40) and, from the NV1x on,
 * the instance memory reversed over the top 512 KB (NPRAMIN; the NV43's in 512 KB units, docs/nv40.md C1). GLOS
 * keeps it out of what it lends (rg_vram_reserved, rg/vramres.h). */
#define TNT2_LAYER_TOP_BYTES    (128u << 10)
#define TNT2_PRAMIN_TOP_BYTES   (512u << 10)
#define TNT2_TOP_RESERVED(arch) ((arch) >= 10 ? TNT2_LAYER_TOP_BYTES + TNT2_PRAMIN_TOP_BYTES : TNT2_LAYER_TOP_BYTES)
/* Registers by their byte offsets in BAR0 (the layer's PMC/PFIFO/PFB/PGRAPH/FIFO indexes, named), for code that has
 * the registers but not the layer's mapping: GLOS's kernel (rg_vram_measure, rg_engine_settle). */
#define TNT2_PMC_ENABLE         0x000200u   /* the units on: TNT2_PMC_ENABLE_RESET then _ALL resets PFIFO and PGRAPH */
#define TNT2_PMC_ENABLE_RESET   0xFFFF00FFu /* (bits 8-15 off, then on: tnt2_accel_init's first writes; the display's */
#define TNT2_PMC_ENABLE_ALL     0xFFFFFFFFu /* units stay on) */
#define TNT2_PFIFO_CACHES       0x002500u   /* 0: no channel's commands reach PGRAPH (tnt2_accel_init's PFIFO[0x140]) */
#define TNT2_PFIFO_CACHE1_PUSH0 0x003200u   /* 0: the channel takes no more from its ring (PFIFO[0x480]) */
#define TNT2_PFIFO_CACHE1_PULL0 0x003250u   /* 0: nothing more pulled into PGRAPH (PFIFO[0x494]) */
#define TNT2_PFB_BOOT0          0x100000u
#define TNT2_PFB_SIZE           0x10020Cu
#define TNT2_PGRAPH_STATUS      0x400700u
#define TNT2_FIFO_PUT           0x800040u   /* channel 0's user area: PUT and GET, byte offsets in its ring */
#define TNT2_FIFO_GET           0x800044u
/* (W3) PFIFO's own copies for the channel in its cache (nouveau's regsnv04.h, MIT; the layer runs one channel, always
 * the cache's): the ring's PUT and GET as the pusher has them (the user area's two), the pusher's state (no group
 * open), and the cache's own put and get (equal: every method fetched has gone to PGRAPH). rg/settle.c and the GLOS
 * window (rg/nv_glwin.c) read these, so GLOS's kernel needs BAR0's first 4 MB + 4 KB only, not the user area at 8 MB. */
#define TNT2_PFIFO_CACHE1_PUT     0x003210u
#define TNT2_PFIFO_CACHE1_DMA_STATE 0x003228u   /* (envytools' rnndb, MIT: the pusher's open group, METHOD_COUNT at */
#define TNT2_DMA_STATE_MCOUNT     0x1FFC0000u /* bits 18-28: data words still to come; 0 between groups) */
#define TNT2_PFIFO_CACHE1_DMA_PUT 0x003240u
#define TNT2_PFIFO_CACHE1_DMA_GET 0x003244u
#define TNT2_PFIFO_CACHE1_GET     0x003270u
/* PGRAPH_STATUS's busy bits: the NV40 keeps bit 14 (SYNC_STALL) set while idle (nouveau's nv04_gr_idle masks it on
 * the NV40 family; docs/nv40.md) */
#define TNT2_PGRAPH_BUSY(status, arch) ((arch) == 40 ? (status) & ~0x4000u : (status))

int  tnt2_find(void);           /* 0: an NV4-family chip on PCI (buses 0-3); fills tnt2's PCI fields */
const char *tnt2_chip_name(uint16_t id);    /* (W3) a listed chip's name (TNT2_CHIP_LIST), else NULL; cold */
int  tnt2_map(void);            /* 0: the registers and the frame buffer mapped, the memory size read */
void tnt2_unmap(void);

/* The graphics engine, its FIFO and instance memory set up, the command ring started; the BIOS's display mode is
 * left as it is. 0, or -1 when the engine doesn't answer. */
int  tnt2_accel_init(void);
int  tnt2_sync(uint32_t timeout_us);    /* every command done: 0, or -1 on time-out */
int  tnt2_idle(void);                   /* 1: every command written so far is done (no wait) */
void tnt2_kick(void);                   /* the ring's written commands to the chip now */
void tnt2_kick_soon(void);              /* ... once 4 KB of them wait (every wait kicks first) */
void tnt2_ring_dump(int before, int after, void (*out)(const char *line));  /* (diagnostic: round the chip's GET) */
void tnt2_set_diag(void (*out)(const char *line));   /* where a trap's first report goes (NULL: nowhere) */
unsigned tnt2_traps(void);                  /* traps acknowledged since the layer started */
/* A place in the command stream, and whether the chip has done everything before it (a fence without notifiers). */
uint32_t tnt2_mark(void);
int  tnt2_mark_done(uint32_t mark);
int  tnt2_mark_wait(uint32_t mark, uint32_t timeout_us);    /* 0, or -1 on time-out */

/* 2D. The target: a surface at byte offset off in video memory, pitch_bytes apart, 8, 16 or 32 bits a pixel
 * (offsets and pitches multiples of 64 bytes). The clip is inclusive-exclusive. */
void tnt2_set_target(uint32_t off, int pitch_bytes, int bpp);
void tnt2_set_clip(int x0, int y0, int x1, int y1);
void tnt2_fill(int x, int y, int w, int h, uint32_t value);
void tnt2_copy(int sx, int sy, int dx, int dy, int w, int h);   /* within the target, overlapping allowed */
/* From another surface of the target's depth (offset and pitch as the target's). */
void tnt2_copy_from(uint32_t src_off, int src_pitch_bytes, int sx, int sy, int dx, int dy, int w, int h);
/* One-bit pixels from the CPU: rows stride bytes apart, the leftmost pixel in bit 7 of a row's first byte; a set
 * bit draws fg, a clear one bg, or leaves the pixel with TNT2_MONO_TRANSPARENT. */
#define TNT2_MONO_TRANSPARENT 1u
void tnt2_mono(int x, int y, int w, int h, const uint8_t *bits, int stride, uint32_t fg, uint32_t bg, unsigned flags);
/* Pixels from the CPU in the target's format, rows stride bytes apart. */
void tnt2_image(int x, int y, int w, int h, const void *px, int stride);

/* The hardware cursor: the NV4's is 32 x 32, so of the 64 x 64 AND and XOR masks (rows of 8 bytes, the leftmost
 * pixel in bit 7; AND 0: colour 0 for XOR 0, colour 1 for XOR 1; AND 1: the screen, and colour 1 where the Matrox
 * and ViRGE cursors would invert it) the top left quarter shows. Colours are 0xRRGGBB. tnt2_cursor_move takes the
 * image's top left corner, off the screen's top or left too. tnt2_set_start: the first byte shown (a multiple of
 * 4) from the next frame on, 0 or -1; tnt2_vsync_wait: to the next vertical retrace's start, 0 or -1. */
int  tnt2_cursor_load(const uint8_t and_mask[512], const uint8_t xor_mask[512]);
void tnt2_cursor_colours(uint32_t c0, uint32_t c1);
void tnt2_cursor_show(int on);
void tnt2_cursor_move(int x, int y);
int  tnt2_set_start(uint32_t byte_off);
int  tnt2_vsync_wait(uint32_t timeout_us);
uint32_t tnt2_raster_line(void);                /* the raster line (PCRTC 0x600808 bits 10:0) */
/* Celsius, the NV1x's own 3D class (docs/nv10.md, Q3): set up after tnt2_3d_init (subchannel 7 then holds it) */
int  tnt2_celsius_init(void);
void tnt2_celsius_target(uint32_t colour, uint32_t zeta, int pitch_bytes, int w, int h, int bpp);
void tnt2_celsius_tris(uint32_t vb, int n, int w, int h);   /* (DCEL0) {r,g,b,x,y} floats at vb, GL_TRIANGLES */
void tnt2_methods(int sub, uint32_t mthd, const uint32_t *v, int n);
void tnt2_methods_ni(int sub, uint32_t mthd, const uint32_t *v, int n);   /* (not incrementing) */
void tnt2_2d_rebind(void);                      /* (subchannels 0-6 bound again, the 2D state to be sent again) */
/* Rankine, the NV34's 3D class (rankine.c, docs/nv30.md: FX3). tnt2_rankine_init after tnt2_accel_init: nouveau's NV34
 * context image (its defaults) loaded into PGRAPH at the channel's next method, the 2D bound again, then the 0x0697
 * object on subchannel 7 with every DMA handle on video memory and Mesa's NV3x set-up; 0, or -1 (*why set). */
int  tnt2_rankine_init(const char **why);
uint32_t tnt2_rankine_ctx_status(uint32_t *ctx_user);  /* (PGRAPH's CTX_CONTROL after the load; CTX_USER) */
/* The NV40 family's PGRAPH context (rankine.c, docs/nv40.md C3): the program and image of nvidia/ctxnv40.h, loaded by
 * the next methods; after tnt2_accel_init. 0, or -1 with the reason. The registers after it: 0x40032C (current),
 * 0x400330 (next), 0x400100 (interrupts), 0x400300 (the program's state), 0x400308, PFIFO 0x32E0. */
int  tnt2_curie_ctx(const char **why);
void tnt2_curie_vp_io(uint32_t attrib_en, uint32_t result_en);     /* (the NV40's VP_ATTRIB_EN, VP_RESULT_EN) */
void tnt2_curie_ctx_regs(uint32_t r[6]);
void tnt2_rankine_target(uint32_t colour, uint32_t zeta, int pitch_bytes, int w, int h, int bpp);
/* (D10, the NV40) A framebuffer object's target (Mesa's nv30_state_validate.c): colour at colour in cfmt (RT_FORMAT's
 * 3 R5G6B5, 5 X8R8G8B8, 8 A8R8G8B8; 0: none, RT_ENABLE 0 and COLOR0 at the zeta), the zeta at zeta in zfmt (0x20 Z16,
 * 0x40 Z24S8; 0: none, the colour's class and offset in its place); swizzled (sw: both, power-of-two w and h) or
 * linear at pitch_bytes. */
void tnt2_rankine_target_fbo(uint32_t colour, int cfmt, uint32_t zeta, int zfmt, int w, int h, int sw, int pitch_bytes);
/* A vertex program: n instructions of 4 words from slot 0, started; engine: ENGINE's word (0x103: window coordinates,
 * Mesa's software-transform path; 0x13 clip space through the viewport transform) */
void tnt2_rankine_vprog(const uint32_t *w, int n, uint32_t engine);
/* A fragment program: n instructions of 4 words (constants inline) written at off in video memory (64-byte aligned),
 * made the active one; regs its temporaries (2 at least), tex_units the texture units it reads (a mask). */
void tnt2_rankine_fprog(uint32_t off, const uint32_t *w, int n, int regs, unsigned tex_units);
/* (D7-D9, the NV40) programs' vertices on the CPU path: attribute i to output out[i]; result_en VP_RESULT_EN's */
void tnt2_curie_layout_prog(int na, const int *out, uint32_t result_en);
/* (D9) occlusion queries: DMA_QUERY bound; counting on; the count to the 16 bytes at off (below 16 MB) */
void tnt2_curie_query_dma(void);
void tnt2_curie_query_begin(void);
void tnt2_curie_query_end(uint32_t off);
/* (D9) the back faces' stencil (0: the front's for both) */
void tnt2_rankine_stencil_back(int on, uint32_t func, int ref, int mask, int wmask, uint32_t fail, uint32_t zfail,
                               uint32_t zpass);
/* (D8) an nvfp.c program at off in use: its registers, FP_CONTROL's own bits, the units it reads (the NV30's) */
void tnt2_curie_fprog_use(uint32_t off, int regs, uint32_t control, unsigned tex_units);
void tnt2_rankine_coord_conv(uint32_t v);        /* (D8) COORD_CONVENTIONS (0x1d88) as it is */
/* Vertex attributes: n of them, attribute i comps[i] floats, the vertex's floats packed in that order */
void tnt2_rankine_layout(int n, const int *comps);
void tnt2_rankine_tris(const float *v, int nverts, int floats_per_vertex);  /* GL_TRIANGLES, the vertices inline */
void tnt2_rankine_clear(uint32_t colour, uint32_t depth, unsigned mask);     /* (CLEAR_BUFFERS' bits: Z 1, S 2, RGBA 0xF0) */
/* A texture unit (Mesa's nv30_texture.c and nv30_fragtex.c words): its levels at off in video memory (swizzled, as
 * tnt2_tex_load_rgba8 lays them out; DXT linear, the levels one after another), fmt TNT2_RK_*, log2 of its size,
 * levels; min and mag 0 nearest, 1 linear; mip 0 none, 1 nearest, 2 linear; wraps 1 repeat, 3 clamp to the edge. */
enum { TNT2_RK_565, TNT2_RK_1555, TNT2_RK_4444, TNT2_RK_8888, TNT2_RK_X888, TNT2_RK_L8, TNT2_RK_I8, TNT2_RK_A8,
       TNT2_RK_L8A8, TNT2_RK_DXT1, TNT2_RK_DXT1A, TNT2_RK_DXT3, TNT2_RK_DXT5,
       TNT2_RK_Z16, TNT2_RK_Z24 };    /* (D10, the NV40: depth textures, Z16 and Z24S8 (depth in bits 8-31)) */
/* (D10, the NV40) A depth texture's unit, one level, swizzled: Z16 or Z24 sampled with the compare (rcomp TEX_WRAP's
 * RCOMP: 0 never, 1 greater, 2 equal, 3 gequal, 4 less, 5 notequal, 6 lequal, 7 always; Mesa's nv30_texture.c), or
 * with rcomp < 0 without it, read as A8L8 / A16L16 (the depth's high byte or 16 bits: Mesa's nv30_fragtex.c); swz the
 * depth mode's TEX_SWIZZLE (the depth in source 0: luminance 0xa900, intensity 0xaa00, alpha 0x0200); wraps as
 * tnt2_rankine_unit's, 4 clamp to the border (border: TEX_BORDER_COLOR, A8R8G8B8). */
void tnt2_rankine_unit_z(int u, uint32_t off, int fmt, int lw, int lh, int min, int mag, int wrap_s, int wrap_t,
                         int rcomp, uint32_t swz, uint32_t border);
/* (D10) a unit's border colour (A8R8G8B8), for GL_CLAMP_TO_BORDER (wrap 4), after tnt2_rankine_unit_q */
void tnt2_rankine_unit_border(int u, uint32_t border);
void tnt2_rankine_unit(int u, uint32_t off, int fmt, int lw, int lh, int levels, int min, int mip, int mag, int wrap_s,
                       int wrap_t);
/* (D1, gl/docs/dx9.md) the same with an anisotropy (1: none) and a level-of-detail bias (in 256ths of a level): on the
 * NV40 TEX_ENABLE's ratio, 2x to 16x, and TEX_FILTER's signed 13-bit bias (Mesa's nv30_texture.c); the NV30 as
 * before, neither */
/* (D10b) a unit's texture in any layout: swizzled (pitch 0, power-of-two sizes), pitch-linear (the NV40: any size,
 * mipmapped; the NV30 only as a rectangle), a rectangle (texel coordinates), a cube map (its six faces at off, one
 * after another); w, h the real size, lw, lh their log2 (the NV30's swizzled field) */
typedef struct { uint32_t off; int fmt, w, h, lw, lh, levels, pitch, rect, cube; } tnt2_rk_layout;
void tnt2_rankine_unit_z2(int u, uint32_t off, int fmt, int w, int h, int pitch, int rect, int min, int mag,
                          int wrap_s, int wrap_t, int rcomp, uint32_t swz, uint32_t border);   /* (D10b, the NV40) */
void tnt2_rankine_unit_any(int u, const tnt2_rk_layout *l, int min, int mip, int mag, int wrap_s, int wrap_t,
                           int aniso, int bias256);
int tnt2_rankine_rect_ok(int fmt);      /* (D10b) a format the chip draws as a rectangle (the NV30: not DXT) */
void tnt2_rankine_unit_q(int u, uint32_t off, int fmt, int lw, int lh, int levels, int min, int mip, int mag,
                         int wrap_s, int wrap_t, int aniso, int bias256);
/* The NV40's TEX_FILTER_OPTIMIZATION word for every unit: the trilinear band at bits 0-4, the anisotropic samples at
 * 6-8, 10-14 unknown (Mesa's nv30-40_3d.xml.h); 0x2dc0 (Mesa's 0x2dc4, "the binary driver's defaults", with exact
 * trilinear) unless DGL_NV_FILTOPT sets it */
extern uint32_t tnt2_rk_filtopt40;
void tnt2_rankine_unit_off(int u);
/* (D3, gl/docs/dx9.md) The NV40's multisampling: tnt2_rk_ms the target's samples (0, 2 or 4: the colour and depth
 * buffers given to tnt2_rankine_target then twice the width, or both ways); tnt2_rankine_ms_control the
 * MULTISAMPLE_CONTROL word; a linear one-level texture (the resolve's source: the doubled image, bilinear). */
extern int tnt2_rk_ms;
/* (D4, gl/docs/dx9.md) The NV40's own transform: GL's texels by TXP (tnt2_rk_fp_txp, for programs built while it's
 * set); vertex programs loaded at a slot and started with their inputs and outputs (ENGINE 0x11: clip space, the
 * card's viewport); their constants; the viewport and depth range; the culling, shading, two-sided colour and clip
 * planes the program's outputs need; the attributes' sizes by slot (0: off) for inline vertices; a primitive of GL's
 * (GL_POINTS 0 .. GL_POLYGON 9) begun, its inline vertices, ended. tnt2_ring_stuck: the ring's wait gave up (a stuck chip). */
extern int tnt2_rk_fp_txp;
extern int tnt2_ring_stuck;
extern uint32_t tnt2_ring_wait_us, tnt2_ring_waits, tnt2_ring_words;   /* (the ring's waits for room and words) */
extern int tnt2_ring_measure;           /* (1: the waits timed, tnt2_ring_wait_us) */
void tnt2_curie_vp_load(int slot, const uint32_t *w, int n);
void tnt2_curie_vp_start(int slot, uint32_t attrib_en, uint32_t result_en, uint32_t engine);
void tnt2_rankine_poly_offset(int on, float factor, float units);   /* (the engine's fill offset; 0: off) */
void tnt2_curie_vp_const(int index, const float (*v)[4], int n);
void tnt2_curie_viewport(const float translate[3], const float scale[3], int x, int y, int w, int h);
void tnt2_curie_raster(int cull, uint32_t cull_face, uint32_t front_face, int flat, int two_side, uint32_t clip_en);
void tnt2_rankine_attrs(const int comps[16], const int bytes[16]);
void tnt2_rankine_prim_begin(int gl_mode);
void tnt2_rankine_prim_data(const float *v, int nverts, int floats_per_vertex);
void tnt2_rankine_prim_end(void);
/* (D5) Vertices from video memory: the slots' offsets (VTXBUF, after tnt2_rankine_attrs), indices inside a primitive as
 * pairs (b << 16 | a) and an odd last, or runs from a start */
void tnt2_rankine_vtxbuf(const uint32_t off[16]);
/* (D6) Arrays in their own types: the sixteen formats as given (type | size << 4 | stride << 8), and an attribute's
 * value for every vertex where its format's size is 0 (not slot 0) */
void tnt2_rankine_vtxfmt(const uint32_t v[16]);
void tnt2_rankine_attr4f(int slot, const float v[4]);
/* (D6, the NV40 class only) Indices from video memory (16- or 32-bit), and the value added to every index */
void tnt2_curie_idxbuf_draw(int gl_mode, uint32_t off, int u16, uint32_t start, uint32_t count);
void tnt2_curie_elem_base(int32_t base);
void tnt2_rankine_elements16(const uint32_t *pairs, int npairs);
void tnt2_rankine_element32(uint32_t index);
void tnt2_rankine_batch(uint32_t start, uint32_t count);
void tnt2_rankine_ms_control(uint32_t ctrl);
void tnt2_rankine_unit_linear(int u, uint32_t off, int fmt, int w, int h, int pitch_bytes);
/* The per-fragment state after the program (Mesa's nv30_state.c; the functions, factors and operations GL's enums):
 * depth (func GL_NEVER..GL_ALWAYS), the front stencil, blending (one equation, add), the alpha test, the colour mask
 * (bit 0 R, 1 G, 2 B, 3 A) */
void tnt2_rankine_depth(int test, uint32_t func, int write);
void tnt2_rankine_stencil(int on, uint32_t func, int ref, int mask, int wmask, uint32_t fail, uint32_t zfail,
                          uint32_t zpass);
void tnt2_rankine_blend(int on, uint32_t src, uint32_t dst);
void tnt2_rankine_alpha_test(int on, uint32_t func, int ref);
void tnt2_rankine_color_mask(unsigned rgba);
/* GL's texture environments as a fragment program (FX4): the R300's description (hal/include/radeon/radeon.h's
 * r300_stage), the same numbers: n stages (units 0 to n - 1), each GL 1.1's environment by its texture's family, or
 * GL_COMBINE_ARB's functions and arguments; env the stages' GL_TEXTURE_ENV_COLOR; fog 0 none, 1 LINEAR, 2 EXP, 3 EXP2
 * from the eye distance in the set after the units' (fa, fb: LINEAR's d a + b, EXP's and EXP2's coefficient of d or
 * d^2 in log2 terms), 4 the factor given there (1 no fog); fogc the fog colour. Written at off in video memory (the
 * words: tnt2_rankine_fprog_size's at most) and made the active program. */
#define TNT2_ENV_REPLACE  0
#define TNT2_ENV_MODULATE 1
#define TNT2_ENV_DECAL    2
#define TNT2_ENV_ADD      3
#define TNT2_ENV_BLEND    4
#define TNT2_ENV_COMBINE  5
#define TNT2_FAM_RGBA  0
#define TNT2_FAM_RGB   1
#define TNT2_FAM_ALPHA 2
#define TNT2_FAM_LUM   3
#define TNT2_FAM_LA    4
#define TNT2_FAM_INT   5
enum { TNT2_CMB_REPLACE, TNT2_CMB_MODULATE, TNT2_CMB_ADD, TNT2_CMB_ADD_SIGNED, TNT2_CMB_INTERPOLATE, TNT2_CMB_SUBTRACT,
       TNT2_CMB_DOT3_RGB, TNT2_CMB_DOT3_RGBA };
enum { TNT2_CSRC_PREVIOUS = -1, TNT2_CSRC_PRIMARY = -2, TNT2_CSRC_CONSTANT = -3 };   /* (0 .. 1: TEX(u) = u) */
enum { TNT2_COP_COLOR, TNT2_COP_ONE_MINUS_COLOR, TNT2_COP_ALPHA, TNT2_COP_ONE_MINUS_ALPHA };
typedef struct { int src, op; } tnt2_arg;
typedef struct {
    int env, family;
    int fn[2], scale[2];
    tnt2_arg arg[2][3];
} tnt2_stage;
#define TNT2_FPROG_WORDS 512
unsigned tnt2_rankine_fprog_gl(uint32_t off, int n, const tnt2_stage *st, const float env[2][4], int fog, float fa,
                               float fb, const float *fogc);    /* (no sync: the caller's; returns its use word) */
/* A program written before made the active one: its use word, the texture coordinate sets it reads (bits 0-15) and
 * the registers it uses << 16 (FP_CONTROL's count: the NV3x slows with every register a program declares) */
void tnt2_rankine_fprog_use(uint32_t off, unsigned use);
/* The words alone (rkfprog.c: no chip): into out (TNT2_FPROG_WORDS), the texture coordinate sets read into *tex_units,
 * the registers used (R0, H0's, counted) into *regs; returns the words */
void tnt2_rkfprog_nv40(int on);                  /* (the programs for the NV40: LRP as two MADs; rkfprog.c) */
int tnt2_rankine_fprog_build(uint32_t *out, unsigned *tex_units, int *regs, int n, const tnt2_stage *st,
                             const float env[2][4], int fog, float fa, float fb, const float *fogc);
void tnt2_rankine_scissor(int x0, int y0, int x1, int y1);      /* (exclusive; nothing when empty) */
/* The vertex program and layout for it: position, colour, n units' sets, then the fog set when fog (4 floats each) */
void tnt2_rankine_layout_gl(int n, int fog);
/* Glide's colour and alpha combines (FX5) as a fragment program, exactly, as the R300's r300_fprog_glide (differences
 * unclamped until the end): per half the function (TNT2_GF_*, Glide's GR_COMBINE_FUNCTION_ numbering), local, other,
 * the local alpha and the factor (each a source, TNT2_GS_*, its colour or alpha), the factor complemented, the result
 * inverted. Sources: the rasteriser's colour, the constant colour, unit 0's texel when textured. The constant colour
 * comes in a set of its own (the same at every vertex: the program doesn't change with it): the set after the
 * texture's (set 0 untextured, 1 textured); then the fog set when fog, its first component the factor (1 no fog),
 * mixed towards fogc. alpha_times_texel: the alpha times the texel's alpha after it (chroma-keyed texels' alpha 0, for
 * the alpha test). The layout: tnt2_rankine_layout_gl(textured + 1, fog). */
enum { TNT2_GS_ZERO, TNT2_GS_ONE, TNT2_GS_ITER, TNT2_GS_CONST, TNT2_GS_TEX };
enum { TNT2_GF_ZERO = 0, TNT2_GF_LOCAL = 1, TNT2_GF_LOCAL_ALPHA = 2, TNT2_GF_SCALE_OTHER = 3,
       TNT2_GF_SCALE_OTHER_ADD_LOCAL = 4, TNT2_GF_SCALE_OTHER_ADD_LOCAL_ALPHA = 5, TNT2_GF_SCALE_OTHER_MINUS_LOCAL = 6,
       TNT2_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL = 7, TNT2_GF_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA = 8,
       TNT2_GF_SCALE_MINUS_LOCAL_ADD_LOCAL = 9, TNT2_GF_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA = 0x10 };
typedef struct { int src, alpha; } tnt2_gsrc;
typedef struct {
    int func;
    tnt2_gsrc local, other, alocal, factor;
    int factor_inv, invert;
} tnt2_ghalf;
int tnt2_rankine_fprog_glide_build(uint32_t *out, unsigned *tex_units, int *regs, int textured, const tnt2_ghalf *c,
                                   const tnt2_ghalf *a, int alpha_times_texel, int fog, const float *fogc);
unsigned tnt2_rankine_fprog_glide(uint32_t off, int textured, const tnt2_ghalf *c, const tnt2_ghalf *a,
                                  int alpha_times_texel, int fog, const float *fogc);   /* written at off, made active;
                                                                                           returns its use word */
int  tnt2_set_pitch(int pitch_bytes);   /* the display's row length (CR13/CR19), when the BIOS's 4F06 won't; -1 on
                                           * the NV1x, whose CRTC isn't written (CR1F/CR44 lock NV11s up) */
void tnt2_set_ramp(const uint8_t ramp[256]);
uint32_t tnt2_cursor_off(void);                 /* (the NV34's cursor image in video memory: 64 x 64 ARGB8888) */    /* the palette as a gamma ramp in direct colour (PRAMDAC 0x600) */
void tnt2_ramp_off(void);                       /* ... and the RAMDAC as it was before (before text mode) */

/* 3D (T2, bring-up): the 3D surfaces and the textured triangle (classes 0x53 and 0x54) on subchannels 4 and 7.
 * Vertices are Direct3D's TLVERTEX: window x and y in pixels, z in [0, 1], 1/w, colour and specular as A8R8G8B8
 * (specular's top byte the fog factor), u and v. tnt2_3d_state takes the triangle object's words as the chip has
 * them (docs/nvidia.md): the texture's offset, FORMAT, FILTER, BLEND, CONTROL and the fog colour. tnt2_3d_trap:
 * PGRAPH's interrupt status (nonzero: a method trapped, and the engine waits), with the trapped method and data. */
typedef struct {
    float sx, sy, sz, rhw;
    uint32_t color, specular;
    float tu, tv;
    float tu1, tv1;             /* the second texture's (the multitexture object's only) */
} tnt2_vertex;
int      tnt2_3d_init(void);
void     tnt2_3d_target(uint32_t color_off, uint32_t zeta_off, int pitch_bytes, int bpp, int w, int h);
void     tnt2_3d_clip(int x0, int y0, int x1, int y1);  /* inclusive-exclusive; a change waits for the engine */
void     tnt2_3d_state(uint32_t tex_off, uint32_t format, uint32_t filter, uint32_t blend, uint32_t control,
                       uint32_t fogcolor);
void     tnt2_tri(const tnt2_vertex *a, const tnt2_vertex *b, const tnt2_vertex *c);
void     tnt2_poly(const tnt2_vertex *v, int n);     /* a fan of n (3-16) vertices, each sent once */
/* The multitexture triangle object (class 0x55: two textures, combiners, colour masks, stencil) in subchannel 7's
 * place: tnt2_3d_mt_state takes its 16 words (OFFSET 0-1, FORMAT 0-1, FILTER 0-1, COMBINE_ALPHA(0), COMBINE_COLOR(0),
 * COMBINE_ALPHA(1), COMBINE_COLOR(1), COMBINE_FACTOR, BLEND, CONTROL0-2, FOGCOLOR) and makes 0x55 the object drawn
 * with; tnt2_3d_state makes 0x54 it again. tnt2_tri_mt and tnt2_poly_mt (3-8 vertices) draw with it. */
void     tnt2_3d_mt_state(const uint32_t w[16]);
void     tnt2_3d_tex_written(void);     /* texels written in place: the state sent again (the texture cache) */
void     tnt2_tri_mt(const tnt2_vertex *a, const tnt2_vertex *b, const tnt2_vertex *c);
void     tnt2_poly_mt(const tnt2_vertex *v, int n);
uint32_t tnt2_tex_dummy_off(void);      /* a 1x1 white A8R8G8B8 texel in VRAM, for untextured triangles */
uint32_t tnt2_3d_trap(uint32_t *addr, uint32_t *data);
void     tnt2_3d_raw(int sub3d, uint32_t method, uint32_t value);  /* (bring-up: a method on the 3D surfaces' (1)
                                                                    or the triangle's (0) subchannel) */
uint32_t tnt2_3d_handle(int sub3d);
/* A texture's levels, each w x h texels of cpp bytes in rows from the CPU, stored swizzled from off (a multiple of
 * 128) one after another, as the chip reads them (the engine idle: tnt2_sync first). Returns the end. */
uint32_t tnt2_tex_load(uint32_t off, int cpp, int log2w, int log2h, int levels, const void *const *level_texels);
/* The same from RGBA8 levels (r, g, b, a bytes, rows of w), converted to the chip's format in the same pass. */
enum { TNT2_TEX_A8R8G8B8, TNT2_TEX_R5G6B5, TNT2_TEX_A1R5G5B5, TNT2_TEX_A4R4G4B4 };
uint32_t tnt2_tex_load_rgba8(uint32_t off, int fmt, int log2w, int log2h, int levels, const uint8_t *const *rgba);
/* A rectangle of the base level written in place (the engine done with the texture first: tnt2_mark_wait). */
void     tnt2_tex_sub_rgba8(uint32_t off, int fmt, int log2w, int log2h, int x, int y, int w, int h,
                            const uint8_t *rgba, int stride);

#endif
