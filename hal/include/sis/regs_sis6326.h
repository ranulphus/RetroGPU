/* regs_sis6326.h - the SiS 6326's registers as RetroGPU's layer uses them (docs/sis.md, SI1). Facts from
 * xf86-video-sis 0.12.0 (sis_accel.h/.c's "old series" engine, sis_vga.c, sis_cursor.c, sis_setup.c, sis_driver.c),
 * XFree86 3.3.6's SVGA driver (sis_Blitter.h, sis_colexp.c, sis_curs.c) and Utah-GLX's sis6326 driver, all MIT/X11;
 * register meanings checked against SiS's data sheet (a private reference). Each fact's source is in
 * ~/bench-archive/sis6326-src/notes/sis6326.md. */
#ifndef SIS6326_REGS_SIS6326_H
#define SIS6326_REGS_SIS6326_H

#define SIS6326_PCI_VENDOR      0x1039u
#define SIS6326_PCI_DEVICE      0x6326u

#define SIS6326_MMIO_BYTES      0x10000u        /* BAR1: 64 KB, every engine offset below is BAR1-relative */
#define SIS6326_LOW_BYTES       (4u << 20)      /* what the display, the 2D engine, the cursor and the queue reach */

/* The sequencer's extended registers (3C4/3C5; SR05 = 86h opens them, reading back A1h) */
#define SIS_SR_LOCK             0x05
#define SIS_SR_GFX_MODE         0x06    /* D7 linear window on, D6 hardware cursor on, D[4:2] 24/16/15-bit */
#define SIS_SR_CRT_OVERFLOW     0x0A    /* D[7:4]: the pitch's bits 11:8 (8-byte units) */
#define SIS_SR_MISC1            0x0B    /* D[6:5] the MMIO window (11: BAR1), D2 I/O gating, D0 CPU-driven BitBlt */
#define SIS_SR_MISC2            0x0C    /* D4 | D[2:1]: the memory size code (X.Org's table) */
/* SR0C's memory size in MB: the code D4:D2:D1 (0-7) by X.Org's table, 1, 2, 4, -, -, 2, 4, 8, its two unlisted codes
 * taken as 4 MB (chip.c's vram_bytes, which keeps the table itself; rg/vramres.c's measure uses this) */
#define SIS6326_SR0C_MB(sr0c)   ((0x84244421u >> (4u * ((((sr0c) & 0x10u) >> 2) | (((sr0c) & 0x06u) >> 1)))) & 15u)
#define SIS_SR_CURSOR_C0        0x14    /* SR14-16: colour 0, 6 bits a gun */
#define SIS_SR_CURSOR_C1        0x17    /* SR17-19: colour 1 */
#define SIS_SR_CURSOR_X         0x1A    /* x bits 7:0; SR1B D[2:0] bits 10:8 */
#define SIS_SR_CURSOR_XHI       0x1B
#define SIS_SR_CURSOR_XPRESET   0x1C    /* D[5:0]: the image's first column (a cursor off the left edge) */
#define SIS_SR_CURSOR_Y         0x1D
#define SIS_SR_CURSOR_YHI       0x1E    /* D[7:4] the pattern select, D3 the side pattern, D[2:0] y bits 10:8 */
#define SIS_SR_CURSOR_YPRESET   0x1F
#define SIS_SR_LFB_BASE         0x20    /* the linear window's base bits 26:19 */
#define SIS_SR_LFB_CTRL         0x21    /* D[4:0] base bits 31:27, D[6:5] size 512K/1M/2M/4M; D7 8 MB (X.Org) */
#define SIS_SR_ENGINE           0x27    /* D7 Turbo Queue, D6 engine registers, D[5:4] logical width, D[3:0] start 19:16 */
#define SIS_SR_TQ_BASE          0x2C    /* D[6:0]: the Turbo Queue's base in 32 KB units */
#define SIS_SR_FB_SIZE          0x2F    /* D4: the fast page flip on (SR30-32 then hold the start) */
#define SIS_SR_FLIP_LO          0x30    /* SR30-32: the fast page flip's start, bits 7:0, 15:8, 19:16 (latched on SR32) */
#define SIS_SR_FLIP_MID         0x31
#define SIS_SR_FLIP_HI          0x32
#define SIS_SR_MISC7            0x38    /* D[7:4]: the cursor's address bits 21:18 */
#define SIS_SR_TQ_SPLIT         0x3C    /* D[1:0]: the queue's 2D/3D split (00: all 2D) */
#define SIS_SR_TQ_THRESH        0x34    /* D0: the hardware command queue's threshold low (the P3's BIOS: set) */
#define SIS_SR_TQ_SIZE          0x3D    /* D7: X.Org clears it on later revisions ("Queue is 30K") */

/* The 2D engine (BAR1 + offset; the general register format) */
#define SIS_2D_SRC              0x8280u /* the source's first byte [21:0] */
#define SIS_2D_DST              0x8284u /* the destination's first byte [21:0]; D31 read: enhanced expansion busy */
#define SIS_2D_PITCH            0x8288u /* source pitch [11:0] in bytes; 828A the destination's */
#define SIS_2D_WH               0x828Cu /* width [11:0] in bytes; 828E height [11:0] (both written less one, X.Org) */
#define SIS_2D_FG               0x8290u /* the foreground colour [23:0], its ROP in the top byte */
#define SIS_2D_BG               0x8294u /* the background colour [23:0], its ROP in the top byte */
#define SIS_2D_MASK             0x8298u /* 8 x 8 mono mask (8298-829F) */
#define SIS_2D_CLIP_LT          0x82A0u /* left [11:0]; 82A2 top */
#define SIS_2D_CLIP_RB          0x82A4u /* right; 82A6 bottom */
#define SIS_2D_QSTATUS          0x82A8u /* read: the queue's free count, or the Turbo Queue's tail index. A dword
                                           write here also writes the queue's head index: never one */
#define SIS_2D_CMD              0x82AAu /* command 0 (82AA) and command 1 (82AB): one 16-bit write starts it */
#define SIS_2D_PATTERN          0x82ACu /* pattern registers 82AC-832B */
#define SIS_2D_ECE_BUSY         0x80000000u     /* (SIS_2D_DST read) */

/* The command word (command 1 << 8 | command 0) */
#define SIS_CMD_SRC_BG          0x0000u /* source: the background colour */
#define SIS_CMD_SRC_FG          0x0001u
#define SIS_CMD_SRC_VIDEO       0x0002u /* ... video memory */
#define SIS_CMD_SRC_CPU         0x0003u /* ... CPU-driven data (unused: its data port is undocumented) */
#define SIS_CMD_PAT_BG          0x0000u
#define SIS_CMD_PAT_FG          0x0004u
#define SIS_CMD_PAT_REG         0x0008u
#define SIS_CMD_XINC            0x0010u /* X increasing (else from the row's last byte down) */
#define SIS_CMD_YINC            0x0020u /* Y increasing (else from the last row up) */
#define SIS_CMD_CLIP_ON         0x0040u
#define SIS_CMD_CLIP_D7         0x0080u /* inside or outside: the data sheet and X.Org disagree (unused) */
#define SIS_CMD_BLT             0x0000u
#define SIS_CMD_BLT_MASK        0x0100u
#define SIS_CMD_COLEXP          0x0200u /* colour expansion: set bits the FG ROP, clear bits the BG ROP */
#define SIS_CMD_LINE            0x0300u
#define SIS_CMD_XMAJOR          0x0400u
#define SIS_CMD_LASTPIX_OFF     0x0800u
#define SIS_CMD_FONTEXP         0x1000u /* enhanced font expansion (8 x n bytes) */
#define SIS_CMD_ECE             0x2000u /* enhanced colour expansion: the mono rows from video memory */
#define SIS_CMD_BUSY            0x4000u /* (read) the engine busy or the hardware queue not empty */
#define SIS_CMD_QEMPTY          0x8000u /* (read) the hardware queue empty */

/* The 3D engine (BAR1 + offset; every register a dword but TEND; the research notes §5.2) */
#define SIS_SR_3D               0x39    /* D2: the 3D engine on */
#define SIS_3D_VERTEX(n)        (0x8800u + 0x20u * (unsigned)(n))  /* vertex slots a, b, c (0, 1, 2) */
#define SIS_3D_V_FS             0x00u   /* fog factor 31:24, specular RGB 23:0 */
#define SIS_3D_V_Z              0x04u   /* floats from here, ARGB as bytes */
#define SIS_3D_V_X              0x08u
#define SIS_3D_V_Y              0x0Cu
#define SIS_3D_V_ARGB           0x10u
#define SIS_3D_V_U              0x14u
#define SIS_3D_V_V              0x18u
#define SIS_3D_V_W              0x1Cu
#define SIS_3D_PRIMSET          0x89F8u /* TPRIMSET */
#define SIS_3D_STATUS           0x89FCu /* read: TSTATUS; write: TFIRE */
#define SIS_3D_ENABLE           0x8A00u
#define SIS_3D_ZSET             0x8A04u
#define SIS_3D_ZBASE            0x8A08u
#define SIS_3D_ASET             0x8A0Cu
#define SIS_3D_ABASE            0x8A10u
#define SIS_3D_DSET             0x8A14u
#define SIS_3D_DBASE            0x8A18u
#define SIS_3D_LINE             0x8A1Cu
#define SIS_3D_FOG              0x8A20u
#define SIS_3D_MISC1            0x8A24u
#define SIS_3D_MISC2            0x8A28u /* blend: destination 31:28, source 27:24 */
#define SIS_3D_MISC3            0x8A2Cu
#define SIS_3D_CLIP_TB          0x8A30u /* top 25:13, bottom 12:0 */
#define SIS_3D_CLIP_LR          0x8A34u /* left 25:13, right 12:0 */
#define SIS_3D_TEX1             0x8A38u
#define SIS_3D_TEX2             0x8A3Cu
#define SIS_3D_TEX3             0x8A40u
#define SIS_3D_TEXBASE(n)       (0x8A44u + 4u * (unsigned)(n))     /* levels 0-9 */
#define SIS_3D_TEXPITCH(n)      (0x8A6Cu + 4u * ((unsigned)(n) / 2u))  /* even level 26:16, odd 10:0 */
#define SIS_3D_TEX4             0x8A80u /* log2 width 31:28, log2 height 27:24 */
#define SIS_3D_TEXC0            0x8A84u
#define SIS_3D_TEXC1            0x8A88u
#define SIS_3D_TEXCR            0x8A8Cu
#define SIS_3D_TEXBORDER        0x8A90u
#define SIS_3D_TEND             0x8AFFu /* a byte: the end of a primitive list */

#define SIS_3D_STATUS_IDLEQE    0x00000002u     /* (TSTATUS) the engine idle and its queue empty */
#define SIS_3D_STATUS_IDLE      0x00000001u
#define SIS_3D_STATUS_FREE(s)   (((s) >> 16) & 0xFFFu)  /* the 3D queue's room, in 8 bytes */

/* TPRIMSET */
#define SIS_PRIM_POINT          0x00000000u
#define SIS_PRIM_LINE           0x00000001u
#define SIS_PRIM_TRI            0x00000002u
#define SIS_PRIM_DIR_RL         0x00000080u     /* scan right to left (the long edge on the right) */
#define SIS_PRIM_FIRE_ARGBC     0x00000500u     /* fired by the write of vertex c's ARGB */
#define SIS_PRIM_BOT(slot)      ((uint32_t)(slot) << 12)
#define SIS_PRIM_MID(slot)      ((uint32_t)(slot) << 14)
#define SIS_PRIM_TOP(slot)      ((uint32_t)(slot) << 16)
#define SIS_PRIM_FLAT_TOP       0x00040000u
#define SIS_PRIM_FLAT_MID       0x00080000u
#define SIS_PRIM_FLAT_BOT       0x000C0000u
#define SIS_PRIM_GOURAUD        0x00100000u

/* The enables (8A00) */
#define SIS_EN_ZWRITE           0x00200000u
#define SIS_EN_ZTEST            0x00100000u
#define SIS_EN_AWRITE           0x00040000u
#define SIS_EN_ATEST            0x00020000u
#define SIS_EN_ABUF             0x00010000u
#define SIS_EN_PRSET            0x00000800u     /* "primitive set-up enable": neither driver sets it */
#define SIS_EN_TEXMAP           0x00000400u
#define SIS_EN_TEXPERSP         0x00000200u
#define SIS_EN_TEXTRANSP        0x00000100u
#define SIS_EN_TEXCACHE         0x00000080u
#define SIS_EN_LARGECACHE       0x00000020u
#define SIS_EN_SPECULAR         0x00000010u
#define SIS_EN_FOG              0x00000008u
#define SIS_EN_BLEND            0x00000004u
#define SIS_EN_TRANSP           0x00000002u
#define SIS_EN_DITHER           0x00000001u

/* The destination (8A14): ROP2 27:24 (COPY_PEN Ch), format 22:16, pitch 13:0 */
#define SIS_DSET_COPY_PEN       0x0C000000u
#define SIS_DSET_8              0x00000000u     /* "index or RGB 8bpp": no sub-codes in the data sheet */
#define SIS_DSET_555            0x00100000u
#define SIS_DSET_565            0x00110000u
#define SIS_DSET_1555           0x00120000u
#define SIS_DSET_4444           0x00130000u
#define SIS_DSET_8888           0x00330000u
#define SIS_ZSET_Z16            0x00100000u
#define SIS_ASET_A8             0x30000000u

/* Texture setting 1 (8A38) */
#define SIS_TEX1_WRAP_U         0x00010000u
#define SIS_TEX1_WRAP_V         0x00020000u
#define SIS_TEX1_MIRROR_U       0x00040000u
#define SIS_TEX1_MIRROR_V       0x00080000u
#define SIS_TEX1_CLAMP_U        0x00100000u
#define SIS_TEX1_CLAMP_V        0x00200000u
#define SIS_TEX1_CTB_SMOOTH     0x00400000u
#define SIS_TEX1_CTB_OUTSIDE    0x00800000u
#define SIS_TEX1_CLEAR_CACHE    0x00000010u
#define SIS_TEX1_MAG_LINEAR     0x00000008u

#define SIS_ROP_S               0xCCu   /* source copy */
#define SIS_ROP_P               0xF0u   /* pattern copy */
#define SIS_ROP_D               0xAAu   /* the destination kept */

#endif
