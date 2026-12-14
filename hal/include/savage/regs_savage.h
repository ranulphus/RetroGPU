/* regs_savage.h - the S3 Savage4's registers as RetroGPU's layer uses them (docs/savage.md). Facts from
 * xf86-video-savage 2.3.9 (savage_regs.h, savage_bci.h, savage_driver.c, savage_accel.c), Mesa 7.11.2's savage
 * driver (savage_bci.h, savage_3d_reg.h) and Linux 6.2's savage DRM (savage_drv.h), all MIT; each with its
 * source in ~/bench-archive/savage4-src/notes/savage4.md. */
#ifndef SAVAGE_REGS_SAVAGE_H
#define SAVAGE_REGS_SAVAGE_H

#define SAVAGE_PCI_VENDOR       0x5333u
#define SAVAGE_PCI_SAVAGE4      0x8A22u

#define SAVAGE_MMIO_BYTES       (512u << 10)    /* BAR0 */
#define SAVAGE_BCI_PORT         0x10000u        /* the BCI's write window in BAR0, 128 KB */
#define SAVAGE_BCI_WRAP         (120u << 10)    /* X wraps its writes back to the start after 120 KB */

/* The S3 extended VGA registers (CRTC index/data at 3D4/3D5, sequencer at 3C4/3C5; also at MMIO 0x83xx) */
#define SAVAGE_CR_LOCK1         0x38    /* = 0x48: CR20-3F writable */
#define SAVAGE_CR_LOCK2         0x39    /* = 0xA0: CR40-FF writable */
#define SAVAGE_SR_LOCK          0x08    /* = 0x06: SR09-FF writable */
#define SAVAGE_KEY_CR38         0x48    /* (the keys: X savage_regs.h:218-242; CR38 is write-only) */
#define SAVAGE_KEY_CR39         0xA0
#define SAVAGE_KEY_SR08         0x06
#define SAVAGE_CR_ID_HI         0x2D    /* the PCI device ID, high byte */
#define SAVAGE_CR_ID_LO         0x2E
#define SAVAGE_CR_REV           0x2F
#define SAVAGE_CR_MEMCFG        0x31    /* bit 0: the 8 MB view through A0000 (X clears it) */
#define SAVAGE_CR_CONFIG        0x36    /* bits 7:5: the memory size index */
#define SAVAGE_CR_SYS_CONFIG    0x40    /* bit 0: the register window (MMIO) on */
#define SAVAGE_CR_CURSOR_MODE   0x45    /* bit 0: the hardware cursor on */
#define SAVAGE_CR_GE_CONFIG     0x50    /* the graphics engine's pixel size and screen width */
#define SAVAGE_CR_EXT_OFFSET    0x51    /* bits 5:4: the pitch's bits 9:8 */
#define SAVAGE_CR_EXT_MEM       0x53    /* bit 4: the old MMIO (X clears it) */
#define SAVAGE_CR_LAW_CNTL      0x58    /* the linear window: X writes 0x13 */
#define SAVAGE_CR_RESET         0x66    /* bit 1: the graphics engine reset (pulsed) */
#define SAVAGE_CR_EXT_MISC      0x67    /* the colour mode */
#define SAVAGE_CR_MEMCFG2       0x68    /* bit 7: SGRAM */
#define SAVAGE_CR_START_HI      0x69    /* the display start's high bits; bit 7: the primary stream drives it */
#define SAVAGE_CR_FIFO_DELAY    0x85
#define SAVAGE_CR_BLOCK_WRITE   0x88    /* bit 4: block write off */

/* The register window (BAR0) */
#define SAVAGE_GBD_LO           0x8168u /* the global bitmap descriptor: VRAM offset */
#define SAVAGE_GBD_HI           0x816Cu /* ... stride, bpp, tiling, BCI enable */
#define SAVAGE_PBD_LO           0x8170u
#define SAVAGE_PBD_HI           0x8174u
#define SAVAGE_SBD_LO           0x8178u
#define SAVAGE_SBD_HI           0x817Cu
#define SAVAGE_PS_ADDR0         0x81C0u /* the primary stream's frame buffer address 0 */
#define SAVAGE_PS_ADDR1         0x81C4u
#define SAVAGE_PS_STRIDE        0x81C8u
#define SAVAGE_FIFO_CONTROL     0x8200u
#define SAVAGE_MIU_CONTROL      0x8204u
#define SAVAGE_STREAMS_TIMEOUT  0x8208u
#define SAVAGE_MISC_TIMEOUT     0x820Cu
#define SAVAGE_VGA_MIRROR       0x8000u /* + the port: 0x83D4 is 3D4 */
#define SAVAGE_SUBSYS_STATUS    0x8504u
#define SAVAGE_ADV_FUNC         0x850Cu
#define SAVAGE_SRC_BASE         0xA4D4u /* the ViRGE-style 2D registers X resets after an engine reset */
#define SAVAGE_DEST_BASE        0xA4D8u
#define SAVAGE_CLIP_L_R         0xA4DCu
#define SAVAGE_CLIP_T_B         0xA4E0u
#define SAVAGE_DEST_SRC_STR     0xA4E4u
#define SAVAGE_MONO_PAT_0       0xA4E8u
#define SAVAGE_MONO_PAT_1       0xA4ECu
#define SAVAGE_STATUS_WORD0     0x48C00u
#define SAVAGE_STATUS_WORD1     0x48C04u        /* bits 15:0: the last event tag */
#define SAVAGE_SHADOW_ADDR      0x48C0Cu        /* the shadow status's physical address | 1 */
#define SAVAGE_SHADOW_THRESH    0x48C10u
#define SAVAGE_COB_CNTL         0x48C14u        /* the COB's offset >> 11 | its size index << 29 */
#define SAVAGE_BCI_CNTL         0x48C18u        /* bits 3 BCI, 2 COB, 1 shadow status updates */
#define     SAVAGE_BCI_ENABLE       0x08u
#define     SAVAGE_COB_ENABLE       0x04u
#define     SAVAGE_SHADOW_UPDATE    0x02u
#define SAVAGE_ALT_STATUS_WORD0 0x48C60u        /* the Savage4's: bits 20:0 the queue's dwords, 23:21 idle */
#define     SAVAGE_QUEUE_MASK       0x001FFFFFu
#define SAVAGE_MAXFIFO          0x7F00u

/* The BCI's command words (X savage_bci.h, the DRM's savage_drv.h) */
#define SAVAGE_BCI_NOP              0x40000000u
#define SAVAGE_BCI_RECT             0x48000000u
#define SAVAGE_BCI_WAIT             0xC0000000u
#define     SAVAGE_BCI_WAIT_3D          0x00010000u
#define     SAVAGE_BCI_WAIT_2D          0x00020000u
#define SAVAGE_BCI_EVENT_TAG        0x98000000u     /* | the tag: STATUS_WORD1[15:0] and the shadow's word 1 */
#define SAVAGE_BCI_SET_REG(index, count) (0x96000000u | (uint32_t)(count) << 16 | (uint32_t)(index))

/* The bitmap descriptor's second dword (X savage_driver.h:266-286, savage_bci.h:9-32) */
#define SAVAGE_BD_STRIDE(px)        ((uint32_t)(px) & 0xFFFFu)
#define SAVAGE_BD_BPP(b)            ((uint32_t)(b) << 16)
#define SAVAGE_BD_TILE_NONE         (0u << 24)
#define SAVAGE_BD_TILE_16           (2u << 24)      /* the Savage4's 16-bit tiles */
#define SAVAGE_BD_TILE_32           (3u << 24)
#define SAVAGE_BD_BW_DISABLE        (1u << 28)      /* block write off */
#define SAVAGE_GBD_BCI_ENABLE       8u              /* (ORed into the GBD's high dword on the Savage4) */


/* The 3D engine's state registers (BCI indices for SET_REGISTER; Mesa savage_3d_reg.h:602-623). 0x1E-0x27 are local
 * (DrawLocalCtrl and the texture registers), 0x28 up global: a WAIT_3D before a global one changes (the DRM) */
#define SAVAGE_R_DRAWLOCALCTRL      0x1E
#define SAVAGE_R_TEXPALADDR         0x1F
#define SAVAGE_R_TEXCTRL0           0x20
#define SAVAGE_R_TEXCTRL1           0x21
#define SAVAGE_R_TEXADDR0           0x22    /* the address | 2 (local; bit 0 AGP), the bit 2 clear */
#define SAVAGE_R_TEXADDR1           0x23
#define SAVAGE_R_TEXBLEND0          0x24
#define SAVAGE_R_TEXBLEND1          0x25
#define SAVAGE_R_TEXXPRCLR          0x26
#define SAVAGE_R_TEXDESCR           0x27
#define SAVAGE_R_FOGTABLE           0x28    /* 0x28-0x2F */
#define SAVAGE_R_FOGCTRL            0x30
#define SAVAGE_R_STENCILCTRL        0x31
#define SAVAGE_R_ZBUFCTRL           0x32
#define SAVAGE_R_ZBUFOFF            0x33
#define SAVAGE_R_DESTCTRL           0x34
#define SAVAGE_R_DRAWCTRL0          0x35
#define SAVAGE_R_DRAWCTRL1          0x36
#define SAVAGE_R_ZWATERMARK         0x37
#define SAVAGE_R_DESTTEXWATERMARK   0x38
#define SAVAGE_R_TEXBLENDCOLOR      0x39
/* DrawLocalCtrl */
#define     SAVAGE_DLC_SRC_ONE          (1u << 4)       /* srcAlphaMode One (bits 6:4); dstAlphaMode bits 2:0 */
#define     SAVAGE_DLC_DRAW_UPDATE      (1u << 26)
#define     SAVAGE_DLC_Z_UPDATE         (1u << 27)
#define     SAVAGE_DLC_FLAT             (1u << 28)
#define     SAVAGE_DLC_SPECULAR         (1u << 29)
#define     SAVAGE_DLC_FLUSH_DEST       (1u << 30)
#define     SAVAGE_DLC_FLUSH_Z          (1u << 31)
/* TexCtrl: filterMode 1:0 (point 0, bilinear 1, trilinear 3), mipmapEnable 2, dBias 11:3 (1/32 level), dMax 15:12,
 * uMode 17:16, vMode 19:18 (wrap 0, clamp 1, mirror 2), texXprEn 21, the combiner's alpha selects and inverts above */
#define     SAVAGE_TEXCTRL_OFF          0x0020F040u     /* (Mesa's disabled unit) */
/* TexBlendCtrl (Mesa's constants; their fields' meanings are S4-4's to measure) */
#define     SAVAGE_TBC_NOTEXMAP         0x00850405u
#define     SAVAGE_TBC_NOTEXMAP1        0x00870407u
#define     SAVAGE_TBC_DECAL            0x00850410u
#define     SAVAGE_TBC_MODUL            0x00850011u
#define     SAVAGE_TBC_COPY             0x00840410u
#define     SAVAGE_TBC_MODULALPHA       0x00110011u
/* TexDescr: unit 0's log2 width 3:0, height 7:4, format 11:8, unit 1's at 15:12, 19:16, 23:20; texBLoopEn 24,
 * tex0En 25, tex1En 26, palSize 30:29 */
#define     SAVAGE_TFT_RGB565           6u
#define     SAVAGE_TFT_ARGB8888         3u
#define     SAVAGE_TFT_ARGB1555         4u
#define     SAVAGE_TFT_ARGB4444         5u
#define     SAVAGE_TFT_DXT1             0u
#define     SAVAGE_TFT_DXT3             8u
#define     SAVAGE_TFT_DXT5             9u
#define     SAVAGE_TFT_L8               12u
#define     SAVAGE_TFT_I8               14u
#define     SAVAGE_TFT_A8               15u
/* Compare functions (Z, alpha test, stencil) */
#define     SAVAGE_CF_NEVER             0u
#define     SAVAGE_CF_LESS              1u
#define     SAVAGE_CF_EQUAL             2u
#define     SAVAGE_CF_LEQUAL            3u
#define     SAVAGE_CF_GREATER           4u
#define     SAVAGE_CF_NOTEQUAL          5u
#define     SAVAGE_CF_GEQUAL            6u
#define     SAVAGE_CF_ALWAYS            7u
/* ZBufCtrl: zCmpFunc 2:0, zBufEn 5, zExpOffset 14:7, stencilRefVal 23:16, floatZEn 30, wToZEn 31 */
#define     SAVAGE_ZB_ENABLE            (1u << 5)
#define     SAVAGE_ZB_W_TO_Z            (1u << 31)
/* DrawCtrl1: scissor x end 10:0, y end 23:12, ditherEn 24, cullMode 27:26 (none 1, CW 2, CCW 3), alpha test 30:28/31 */
#define     SAVAGE_CULL_NONE            (1u << 26)
#define     SAVAGE_DITHER               (1u << 24)

/* DRAW_PRIM (the DRM's savage_drv.h): | type << 25 | count << 16 | skip; the skip flags (savage_drm.h) */
#define SAVAGE_BCI_DRAW_PRIM        0x80000000u
#define SAVAGE_PRIM_LIST            0
#define SAVAGE_PRIM_STRIP           1
#define SAVAGE_PRIM_FAN             2
#define SAVAGE_SKIP_Z               0x01u
#define SAVAGE_SKIP_W               0x02u
#define SAVAGE_SKIP_C0              0x04u
#define SAVAGE_SKIP_C1              0x08u
#define SAVAGE_SKIP_ST0             0x30u
#define SAVAGE_SKIP_ST1             0xC0u


#endif
