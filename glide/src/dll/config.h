/* config.h - MGAGLIDE.CFG and environment options (PRD §8, §9). */
#ifndef MG_CONFIG_H
#define MG_CONFIG_H

typedef struct {
    char report_version[16];   /* grGlideGetVersion string */
    int  report_fb_mb;         /* reported Voodoo framebuffer MB */
    int  report_tmu_mb;        /* reported texture memory per TMU, MB */
    int  report_tmus;          /* reported TMU count */
    int  report_voodoo2;       /* report a Voodoo 2 board */
    int  force_z32;            /* -1 auto, 0 16-bit, 1 32-bit depth buffer */
    int  log_level;            /* 0 error .. 4 trace */
    int  exit_after;           /* end the run after N swaps (tests) */
    int  snap[8];              /* screenshot at these swap counts (86Box) */
    int  nsnap;
    int  trace;                /* write a Glide call trace */
    char trace_path[64];
    char retail_path[64];      /* GLTRACE.OVL: the retail runtime to forward to */
    int  trace_from, trace_to; /* frame window */
    int  stats_every;          /* MGL-STAT line every N swaps (0 = off) */
    int  g100_additive;        /* 0 lumstipple, 1 skip, 2 stipple50 */
    int  combine_strict;
    int  forced_bilinear;
    int  gamma_enable;
    int  census;               /* log distinct draw states (MGL-CENSUS) */
    int  hooks;                /* fault / exit hooks that restore the video (default 1) */
    int  bpp;                  /* enhancement: 32 = render in 8888 (default 16, as the Voodoo) */
    int  trilinear;            /* enhancement: G200+ blends mip levels (default 0) */
    int  hwmip;                /* enhancement: G200+ picks mip levels per pixel (default 0) */
    int  res_w, res_h;         /* enhancement: render at this size instead of the game's (res=WxH) */
    int  scale;                /* sizes the BIOS lacks: 1 scale into a BIOS mode (default), 0 top-left, 2 force */
    int  scale_filter;         /* 0 nearest (default), 1 bilinear */
    int  zoom;                 /* 1: half-size modes by the chip's line and pixel doubling */
    int  warp;                 /* 1 (default): the G400 family's WARP sets triangles up (docs/g400-warp.md); 0 the CPU */
    int  fast;                 /* with warp: 1 (default) whole-triangle draws by the fast path (draw.c); 0 the general path */
    int  agp;                  /* 1 (default): under GLOS, write-combining DMA rings fetched by AGP cycles; 0 PCI */
    int  dma_ring_kb;          /* with warp: the DMA rings' size in KB at most (128; 0: the HAL's, 256) */
    int  dma_list_div;         /* with warp: the list's share of the rings, 1/N (2; 0: the HAL's, 8) */
    int  dma_kick_kb;          /* with warp: KB of vertices between kicks (0: the HAL's, 6) */
    int  dma_mem;              /* with warp: where the DMA rings may live (mga/warp.h's WARP_MEM_: dma_mem=auto|dos|xms):
                                  auto (default) conventional memory, an XMS block where DOS has no room; dos alone;
                                  xms alone (tests) */
    int  radeon_vram[2];       /* a Radeon: megabytes A to B of its memory in use (radeon_vram=A-B; 0-0: all) */
    int  radeon_bias[2];       /* a Radeon: vertices moved by this many 256ths of a pixel in x and y (radeon_bias=X,Y:
                                * a test aid; set: radeon_bias_set) */
    int  radeon_bias_set;
    int  savage_dma;           /* the Savage4: 0 (default) commands through the BCI window, 1 by DMA from DOS memory */
    int  savage_kick;          /* the Savage4 with DMA: entries collected before a kick (0: the layer's) */
    int  pm2_mclk;             /* the Permedia 2: its memory clock in MHz (-1, the default: 75 on the proven CT6610,
                                  DOS-GL's; 83 at most; 0 or 50 the power-on 50.11 MHz) */
    int  pm2_pitch;            /* the Permedia 2: 1024 opens at the Voodoo's stride, LFB locks straight into video
                                  memory (2.2 MB of textures at 640x480 without a depth buffer, 1.1 MB with); 0 the
                                  mode's own, every lock through the shadow; -1 (default) 1024 without a depth buffer,
                                  else the mode's own */
    int  pm2_bias[2];          /* the Permedia 2: vertices moved by this many 64ths of a pixel (pm2_bias=X,Y; -3,-2 by
                                  default: set pm2_bias_set) */
    int  pm2_bias_set;
    int  lfb_read;             /* a read lock through the shadow: video memory read 16, 32 or 64 bits at a time (0, the
                                  default: 64 where the CPU's x87 loads a quadword, else 32; 16 the old pixel-by-pixel
                                  copy) */
    int  wc;                   /* the frame buffer write-combining by an MTRR where the game is at ring 0 (DOS/4GW
                                  without a memory manager): 0 never, 1 cards checked with it (default), 2 any */
    int  sis_bias[2];          /* the SiS 6326: vertices moved by this many 64ths of a pixel in x and y beyond the
                                * layer's half pixel (sis_bias=X,Y; set: sis_bias_set; else -3,-3), the texture
                                * moved back */
    int  sis_bias_set;
    int  clock;                /* the HAL's clock (mga/sys.h's SYS_CLOCK_, clock=auto|pit|tsc|ticks|bios): auto (the
                                  default) the TSC where the CPU has one, else the PC's timer; bios the BIOS tick alone,
                                  the clock before 2026-12-16 (hal/port/ow_dos4g.c) */
    int  vga_keep;             /* the Matrox cards: 1 starts the buffers and the texture heap at 256 KB, past the VGA's
                                  memory, which a real-mode game behind the port's host still draws in through A0000
                                  (docs/config.md); 0 (default) at 0. Other back ends ignore it */
} mg_config_t;

extern mg_config_t mg_config;
void mg_config_load(void);
const char *mg_getenv(const char *name);
int mg_read_file(const char *path, char *buf, int size);
int mg_write_file(const char *path, const void *data, int size, int append);

#endif
