/* regs_pm2.h - the 3Dlabs Permedia 2's registers as RetroGPU's layer uses them (docs/3dlabs.md). Region 0's
 * offsets and bits from TI's TVP4020 Hardware Reference (a fact source only), cross-checked with NetBSD's pm2reg.h
 * (BSD) and X.Org's xf86-video-glint 1.2.9 (MIT/X11); the graphics registers at 0x8000 + tag x 8, their tags from
 * TI's Programmer's Reference (Appendix E), cross-checked with Mesa's GLINT offsets (gamma_client.h, MIT). Notes:
 * ~/bench-archive/ct6610-src/notes/ct6610.md. */
#ifndef PM2_REGS_PM2_H
#define PM2_REGS_PM2_H
#include <stdint.h>

#define PM2_PCI_VENDOR_TI      0x104Cu
#define PM2_PCI_TVP4020         0x3D07u         /* TI's Permedia 2 (bench E's CT6610) */
#define PM2_PCI_VENDOR_3DLABS   0x3D3Du
#define PM2_PCI_PERMEDIA2       0x0007u         /* 3Dlabs' own; the same chip and RAMDAC */

#define PM2_R0_MAP_BYTES        0x10000u        /* region 0's first 64 KB (the second is the same, byte-swapped) */

/* ---- Region 0: control and status (0x0000) */
#define PM2_R0_RESET_STATUS     0x0000u         /* bit 31: a reset in progress */
#define PM2_R0_INT_ENABLE       0x0008u
#define PM2_R0_INT_FLAGS        0x0010u
#define PM2_R0_IN_FIFO_SPACE    0x0018u         /* free words in the input FIFO */
#define PM2_R0_OUT_FIFO_WORDS   0x0020u         /* words waiting in the output FIFO */
#define PM2_R0_DMA_ADDRESS      0x0028u
#define PM2_R0_DMA_COUNT        0x0030u         /* words of input DMA left */
#define PM2_R0_ERROR_FLAGS      0x0038u         /* bit 0 a write to a full input FIFO, bit 1 a read of an empty
                                                   output FIFO; cleared by writing 1s */
#define PM2_R0_VCLK_CTL         0x0040u         /* bits 1-0: the pixel clock set (A 0, B 1, C 2); 2-9 RAMDAC recovery */
#define PM2_R0_APERTURE_ONE     0x0050u         /* BAR1's view: byte/halfword swap, packed 16, SVGA, ROM */
#define PM2_R0_APERTURE_TWO     0x0058u         /* BAR2's: the layer's frame buffer (X.Org's) */
#define PM2_R0_FIFO_DISCON      0x0068u         /* bit 0 input FIFO disconnect (left off), bit 31 the GP active */
#define PM2_R0_CHIP_CONFIG      0x0070u
#define   PM2_CC_VGA_ENABLE       0x00000002u   /* the SVGA subsystem on */
#define   PM2_CC_VGA_FIXED        0x00000004u
#define   PM2_CC_RETRY_DISABLE    0x00000020u
/* ---- Memory control (0x1000) */
#define PM2_R0_MEM_CONTROL      0x1040u         /* bit 4: SDRAM */
#define PM2_R0_BOOT_ADDRESS     0x1080u
#define PM2_R0_MEM_CONFIG       0x10C0u         /* bits 29-30: banks of 2 MB less one. Never written (a write
                                                   reboots the memory) */
#define PM2_R0_BYPASS_MASK      0x1100u         /* bits the CPU may change through the apertures (undefined at
                                                   reset: bench E's reads 69adf30e) */
#define PM2_R0_FB_WRITE_MASK    0x1140u         /* the memory controller's mask for the GP's writes: read only
                                                   here (TI's HRM 3.3.6: "can only be modified through the
                                                   framebuffer write unit"), set by FBHardwareWriteMask */
#define PM2_R0_COUNT            0x1180u
/* ---- The GP's FIFO interface (0x2000): a read takes a word out of the output FIFO, so the layer reads it only
   in pm2_sync, and only when OutFIFOWords says a word is there */
#define PM2_R0_OUT_FIFO         0x2000u
/* ---- The video timing generator (0x3000): horizontal values in 32-bit units (64-bit with Data64) */
#define PM2_R0_SCREEN_BASE      0x3000u         /* 64-bit units; taken at the end of vertical blank */
#define PM2_R0_SCREEN_STRIDE    0x3008u         /* 64-bit units */
#define PM2_R0_HTOTAL           0x3010u         /* the total in units - 1 */
#define PM2_R0_HG_END           0x3018u         /* the gate's end (X: the blank's value) */
#define PM2_R0_HB_END           0x3020u         /* the blank (X and TI's examples: the blank's length) */
#define PM2_R0_HS_START         0x3028u         /* the front porch */
#define PM2_R0_HS_END           0x3030u         /* the front porch + the sync */
#define PM2_R0_VTOTAL           0x3038u         /* lines - 1 */
#define PM2_R0_VB_END           0x3040u         /* the blank's lines */
#define PM2_R0_VS_START         0x3048u         /* the front porch - 1 */
#define PM2_R0_VS_END           0x3050u         /* the front porch + the sync - 1 */
#define PM2_R0_VIDEO_CONTROL    0x3058u
#define   PM2_VC_ENABLE           0x00000001u
#define   PM2_VC_HSYNC_HIGH       0x00000008u   /* HSyncCtl 1: active high */
#define   PM2_VC_VSYNC_HIGH       0x00000020u   /* VSyncCtl 1: active high */
#define   PM2_VC_BYPASS_PENDING   0x00000080u   /* a ScreenBase written by the CPU not taken yet */
#define   PM2_VC_GP_PENDING       0x00000100u   /* ... by SuspendUntilFrameBlank */
#define   PM2_VC_DATA64           0x00010000u   /* 64 bits to the RAMDAC a unit (X: above 8 bits) */
#define PM2_R0_INTERRUPT_LINE   0x3060u
#define PM2_R0_DISPLAY_DATA     0x3068u
#define PM2_R0_LINE_COUNT       0x3070u         /* 0 at the start of vertical blank; < VbEnd: in blank */
#define PM2_R0_FIFO_CONTROL     0x3078u
/* ---- The RAMDAC (0x4000), the TVP4020's own */
#define PM2_R0_DAC_WRITE_ADDR   0x4000u         /* the palette's write index, also the indexed registers' index */
#define PM2_R0_DAC_DATA         0x4008u         /* the palette's data (R, G, B; the index moves on after B) */
#define PM2_R0_DAC_PIXEL_MASK   0x4010u
#define PM2_R0_DAC_READ_ADDR    0x4018u
#define PM2_R0_DAC_CURCOL_ADDR  0x4020u         /* the cursor colours' index (1 colour 0, 2 colour 1, 3 colour 2) */
#define PM2_R0_DAC_CURCOL_DATA  0x4028u         /* R, G, B, then the next colour */
#define PM2_R0_DAC_INDEX_DATA   0x4050u         /* the indexed register the write address names */
#define PM2_R0_DAC_CURSOR_RAM   0x4058u         /* the cursor image, the address moving on each byte */
#define PM2_R0_DAC_CURSOR_XL    0x4060u         /* the cursor's bottom right corner: the screen position + 64 */
#define PM2_R0_DAC_CURSOR_XH    0x4068u
#define PM2_R0_DAC_CURSOR_YL    0x4070u
#define PM2_R0_DAC_CURSOR_YH    0x4078u

/* The RAMDAC's indexed registers */
#define PM2_DAC_CURSOR_CONTROL  0x06u           /* bits 1-0 mode (0 off, 2 XGA), 3-2 the RAM's top address bits
                                                   (carried into by the shared write address: each 256 palette
                                                   entries written add one), 6 64x64 */
#define   PM2_CURSOR_XGA          0x02u
#define   PM2_CURSOR_64           0x40u
#define PM2_DAC_COLOR_MODE      0x18u
#define   PM2_CM_CI8              0x00u
#define   PM2_CM_RGBA5551         0x04u         /* (X.Org's at depth 15) */
#define   PM2_CM_RGB565           0x06u
#define   PM2_CM_RGBA8888         0x08u
#define   PM2_CM_RGB888           0x09u         /* packed 24 bits (TI HRM 3.6.14; X.Org's at 24 bits a pixel) */
#define   PM2_CM_GUI              0x10u         /* the GP's pixels (0: the SVGA's) */
#define   PM2_CM_RGB              0x20u         /* red in the high bits (0: BGR) */
#define   PM2_CM_TRUECOLOR        0x80u         /* the components through the palette (X sets it above 8 bits) */
#define PM2_DAC_MODE_CONTROL    0x19u           /* double buffering; 0: the front, none */
#define PM2_DAC_PALETTE_PAGE    0x1Cu
#define PM2_DAC_MISC_CONTROL    0x1Eu
#define   PM2_MC_PALETTE_8BIT     0x02u
#define   PM2_MC_HSYNC_INVERT     0x04u
#define   PM2_MC_VSYNC_INVERT     0x08u
#define PM2_DAC_PIXCLK_A_M      0x20u           /* A, B, C: M, N, P (P's bits 1-0, bit 3 the enable), three each */
#define PM2_DAC_PIXCLK_A_N      0x21u
#define PM2_DAC_PIXCLK_A_P      0x22u
#define   PM2_PLL_ENABLE          0x08u
#define PM2_DAC_PIXCLK_STATUS   0x29u           /* bit 4: locked */
#define PM2_DAC_MEMCLK_M        0x30u           /* the memory clock (MClk): M, N, P (bits 1-0), write only */
#define PM2_DAC_MEMCLK_N        0x31u
#define PM2_DAC_MEMCLK_P        0x32u
#define PM2_DAC_MEMCLK_STATUS   0x33u
#define   PM2_PLL_LOCKED          0x10u
#define PM2_DAC_KEY_CONTROL     0x40u

/* VGA's sequencer: SR05 (EnableVGADisplay bit 3: 0 hands the screen to the GP's timing generator; EnableVTG bit 6),
   and the graphics controller's GR09 (Mode640) */
#define PM2_SR_VGA_CONTROL      0x05u
#define   PM2_SR05_VGA_DISPLAY    0x08u
#define   PM2_SR05_VTG            0x40u
#define PM2_GR_MODE640          0x09u

/* ---- The graphics registers: 0x8000 + tag x 8, written through the input FIFO; read back only after a Sync */
#define PM2_TAG(t)              (0x8000u + (uint32_t)(t) * 8u)
#define PM2_START_X_DOM         PM2_TAG(0x000)
#define PM2_DX_DOM              PM2_TAG(0x001)
#define PM2_START_X_SUB         PM2_TAG(0x002)
#define PM2_DX_SUB              PM2_TAG(0x003)
#define PM2_START_Y             PM2_TAG(0x004)
#define PM2_DY                  PM2_TAG(0x005)
#define PM2_COUNT               PM2_TAG(0x006)
#define PM2_RENDER              PM2_TAG(0x007)
#define   PM2_RENDER_FAST_FILL    0x00000008u   /* block writes (32 pixels at a time; SGRAM) */
#define   PM2_RENDER_RECTANGLE    0x000000C0u   /* PrimitiveType 3 */
#define   PM2_RENDER_SYNC_ON_MASK 0x00000800u   /* fragments wait for BitMaskPattern */
#define   PM2_RENDER_SYNC_ON_HOST 0x00001000u   /* a fragment for each host data word (Color, FBData, ...) */
#define   PM2_RENDER_INC_X        0x00200000u
#define   PM2_RENDER_INC_Y        0x00400000u
#define PM2_BITMASK_PATTERN     PM2_TAG(0x00D)
#define PM2_RASTERIZER_MODE     PM2_TAG(0x014)
#define   PM2_RM_INVERT_MASK      0x00000002u
#define   PM2_RM_MASK_EACH_LINE   0x00000200u   /* a new bitmask word each scanline (X's BitMaskPackingEachScanline) */
#define PM2_WAIT_FOR_COMPLETION PM2_TAG(0x017)  /* (the PRM's page says 0x8088; its tag, table E and Mesa: 0x80B8) */
#define PM2_RECTANGLE_ORIGIN    PM2_TAG(0x01A)
#define PM2_RECTANGLE_SIZE      PM2_TAG(0x01B)
#define PM2_PACKED_DATA_LIMITS  PM2_TAG(0x02A)  /* bits 29-31 relative offset, 16-27 XStart, 0-11 XEnd (pixels) */
#define PM2_SCISSOR_MODE        PM2_TAG(0x030)
#define PM2_SCREEN_SIZE         PM2_TAG(0x033)
#define PM2_AREA_STIPPLE_MODE   PM2_TAG(0x034)
#define PM2_WINDOW_ORIGIN       PM2_TAG(0x039)
#define PM2_TEXTURE_ADDR_MODE   PM2_TAG(0x070)
#define PM2_TEXTURE_MAP_FORMAT  PM2_TAG(0x0B1)
#define PM2_TEXTURE_READ_MODE   PM2_TAG(0x0CE)
#define PM2_TEXEL_LUT_MODE      PM2_TAG(0x0CF)
#define PM2_TEXTURE_COLOR_MODE  PM2_TAG(0x0D0)
#define PM2_FOG_MODE            PM2_TAG(0x0D2)
#define PM2_COLOR_DDA_MODE      PM2_TAG(0x0FC)  /* bit 0 on, bit 1 Gouraud (0 flat: ConstantColor) */
#define PM2_CONSTANT_COLOR      PM2_TAG(0x0FD)
#define PM2_COLOR               PM2_TAG(0x0FE)  /* image data: raw while DitherMode (the Color Format unit) is off */
#define PM2_ALPHA_BLEND_MODE    PM2_TAG(0x102)
#define PM2_DITHER_MODE         PM2_TAG(0x103)
#define PM2_FB_SOFT_WRITE_MASK  PM2_TAG(0x104)
#define PM2_LOGICAL_OP_MODE     PM2_TAG(0x105)
#define PM2_LB_READ_MODE        PM2_TAG(0x110)
#define PM2_LB_SOURCE_OFFSET    PM2_TAG(0x112)
#define PM2_LB_WINDOW_BASE      PM2_TAG(0x117)
#define PM2_LB_WRITE_MODE       PM2_TAG(0x118)
#define PM2_WINDOW              PM2_TAG(0x130)
#define   PM2_WINDOW_NO_LB_UPDATE 0x00040000u
#define PM2_STENCIL_MODE        PM2_TAG(0x131)
#define PM2_DEPTH_MODE          PM2_TAG(0x134)
#define PM2_DEPTH               PM2_TAG(0x135)
#define PM2_FB_READ_MODE        PM2_TAG(0x150)  /* bits 0-8 PP0-PP2, 9 read source, 10 read destination,
                                                   19 packed, 20-22 relative offset */
#define   PM2_FBRM_READ_SOURCE    0x00000200u
#define   PM2_FBRM_PACKED         0x00080000u
#define PM2_FB_SOURCE_OFFSET    PM2_TAG(0x151)  /* source - destination, pixels, 24-bit two's complement */
#define PM2_FB_PIXEL_OFFSET     PM2_TAG(0x152)
#define PM2_FB_SOURCE_DATA      PM2_TAG(0x155)
#define PM2_FB_WINDOW_BASE      PM2_TAG(0x156)  /* pixels */
#define PM2_FB_WRITE_MODE       PM2_TAG(0x157)
#define PM2_FB_HARD_WRITE_MASK  PM2_TAG(0x158)
#define PM2_FB_BLOCK_COLOR      PM2_TAG(0x159)  /* raw, an 8-bit value in each byte, a 16-bit in both halves */
#define PM2_FB_READ_PIXEL       PM2_TAG(0x15A)  /* 0 8 bits, 1 16, 2 32, 4 24 (TI's TVP4020 addition) */
#define PM2_FILTER_MODE         PM2_TAG(0x180)
#define   PM2_FILTER_PASS_SYNC    0x00000400u
#define PM2_STATISTIC_MODE      PM2_TAG(0x181)
#define PM2_SYNC                PM2_TAG(0x188)
#define   PM2_SYNC_TAG            0x188u        /* what the output FIFO gives back */
#define PM2_SUSPEND_UNTIL_FRAME_BLANK PM2_TAG(0x18F)    /* data: the next frame's start (ScreenBase's units) */
#define PM2_FB_SOURCE_BASE      PM2_TAG(0x1B0)
#define PM2_YUV_MODE            PM2_TAG(0x1E0)  /* bit 0 YUV to RGB, 1-2 the chroma test (1 pass inside, 2 fail
                                                   inside), 3 test after the conversion, 4 RejectTexel */

/* ---- The 3D units (PM2): tags from TI's Programmer's Reference appendix E (table E1), bits from appendix A */
#define   PM2_RENDER_TRAPEZOID    0x00000040u   /* PrimitiveType 1 */
#define   PM2_RENDER_TEXTURE      0x00002000u
#define   PM2_RENDER_FOG          0x00004000u
#define   PM2_RENDER_SUBPIXEL     0x00010000u
#define   PM2_RENDER_REJECT_NEGATIVE 0x00100000u /* (the Delta's draw commands: TI 5.2.1 table 5.2) */
#define PM2_SCISSOR_MIN_XY      PM2_TAG(0x031)  /* 12-bit x, y << 16 */
#define PM2_SCISSOR_MAX_XY      PM2_TAG(0x032)  /* exclusive */
#define PM2_SSTART              PM2_TAG(0x071)  /* 12.18 */
#define PM2_DSDX                PM2_TAG(0x072)
#define PM2_DSDY_DOM            PM2_TAG(0x073)
#define PM2_TSTART              PM2_TAG(0x074)
#define PM2_QSTART              PM2_TAG(0x077)  /* 2.27 */
#define PM2_TEXEL_LUT_INDEX     PM2_TAG(0x098)  /* the load index (auto-incremented); CI4: bits 7-4 the LUT */
#define PM2_TEXEL_LUT_DATA      PM2_TAG(0x099)  /* ABGR */
#define PM2_TEXEL_LUT_ADDRESS   PM2_TAG(0x09A)
#define PM2_TEXEL_LUT_TRANSFER  PM2_TAG(0x09B)
#define PM2_TEXTURE_BASE_ADDRESS PM2_TAG(0x0B0) /* in texels; bit 30 the map in system memory */
#define PM2_TEXTURE_DATA_FORMAT PM2_TAG(0x0B2)  /* bits 0-3 + 6 the format, 4 NoAlphaBuffer, 5 RGB order,
                                                   7-8 AlphaMap, 9 SpanFormat */
#define PM2_TEXEL0              PM2_TAG(0x0C0)
#define PM2_FOG_COLOR           PM2_TAG(0x0D3)  /* ABGR */
#define PM2_FSTART              PM2_TAG(0x0D4)
#define PM2_RSTART              PM2_TAG(0x0F0)  /* 9.11 */
#define PM2_DRDX                PM2_TAG(0x0F1)
#define PM2_DRDY_DOM            PM2_TAG(0x0F2)
#define PM2_GSTART              PM2_TAG(0x0F3)
#define PM2_BSTART              PM2_TAG(0x0F6)
#define PM2_ASTART              PM2_TAG(0x0F9)  /* (alpha's only register: not interpolated, TI 5.11) */
#define PM2_LB_READ_FORMAT      PM2_TAG(0x111)  /* bits 0-1 depth (0 16, 3 15), 2-3 stencil (0 none, 3 one) */
#define   PM2_LBF_DEPTH15         0x00000003u
#define   PM2_LBF_STENCIL1        0x0000000Cu
#define   PM2_LBRM_READ_DEST      0x00000400u   /* LBReadMode: read the destination (depth or stencil tests) */
#define   PM2_LBRM_PATCH          0x00080000u   /* LBReadMode bit 19: patched addressing of the localbuffer */
#define PM2_LB_WRITE_FORMAT     PM2_TAG(0x119)
#define PM2_STENCIL_DATA        PM2_TAG(0x132)  /* bit 0 reference, 8 compare mask, 16 write mask */
#define PM2_STENCIL             PM2_TAG(0x133)
#define PM2_ZSTART_U            PM2_TAG(0x136)  /* 16.11: the integer here, */
#define PM2_ZSTART_L            PM2_TAG(0x137)  /* the fraction in bits 31-21 */
#define PM2_DZDX_U              PM2_TAG(0x138)
#define PM2_DZDX_L              PM2_TAG(0x139)
#define PM2_DZDY_DOM_U          PM2_TAG(0x13A)
#define PM2_DZDY_DOM_L          PM2_TAG(0x13B)
#define   PM2_FBRM_READ_DEST      0x00000400u   /* FBReadMode: read the destination (blending) */
#define   PM2_FBRM_PATCH          0x00040000u   /* FBReadMode bit 18: patched addressing (mode, bits 25-26: 0 patch) */
#define   PM2_DITHER_RGB          0x00000400u   /* DitherMode's ColorOrder RGB (bit 10) */
#define   PM2_ABM_NO_ALPHA_BUFFER 0x00001000u   /* AlphaBlendMode: the destination's alpha reads 1 */
#define   PM2_ABM_RGB             0x00002000u   /* AlphaBlendMode's ColorOrder RGB (bit 13) */
#define   PM2_ABM_RAMP            0x00004000u   /* AlphaBlendMode's BlendType Ramp (bit 14): TI's PreMult needs it */
#define PM2_TEXEL_LUT(n)        PM2_TAG(0x1D0 + (n))
#define PM2_CHROMA_UPPER        PM2_TAG(0x1E1)  /* ABGR, inclusive */
#define PM2_CHROMA_LOWER        PM2_TAG(0x1E2)
#define PM2_ALPHA_MAP_UPPER     PM2_TAG(0x1E3)
#define PM2_ALPHA_MAP_LOWER     PM2_TAG(0x1E4)
/* The Delta (TI 5.2): three vertex stores of 16 slots, floats at tags 0x230, 0x240, 0x250 + the slot */
#define PM2_V0_FLOAT(slot)      PM2_TAG(0x230 + (slot))
#define PM2_V1_FLOAT(slot)      PM2_TAG(0x240 + (slot))
#define PM2_V2_FLOAT(slot)      PM2_TAG(0x250 + (slot))
enum { PM2_VS_S = 0, PM2_VS_T, PM2_VS_Q, PM2_VS_KS, PM2_VS_KD, PM2_VS_R, PM2_VS_G, PM2_VS_B, PM2_VS_A, PM2_VS_F,
       PM2_VS_X, PM2_VS_Y, PM2_VS_Z, PM2_VS_PACKED = 14 };
#define PM2_DELTA_MODE          PM2_TAG(0x260)
#define   PM2_DM_DEPTH_16         0x00000004u   /* DepthFormat 1 (0: 15 bits) */
#define   PM2_DM_FOG              0x00000010u
#define   PM2_DM_TEXTURE          0x00000020u
#define   PM2_DM_SMOOTH           0x00000040u
#define   PM2_DM_DEPTH            0x00000080u
#define   PM2_DM_SUBPIXEL         0x00000400u
#define   PM2_DM_CLAMP            0x00002000u
#define   PM2_DM_TEX_PARAM_SHIFT  14            /* 0 as given, 1 clamped, 2 normalised */
#define   PM2_DM_BACKFACE_CULL    0x00020000u
#define   PM2_DM_COLOR_ORDER_RGB  0x00040000u   /* the packed colour ARGB (0: ABGR) */
#define PM2_DRAW_TRIANGLE       PM2_TAG(0x261)  /* data: Render's bits */
#define PM2_REPEAT_TRIANGLE     PM2_TAG(0x262)

#endif
