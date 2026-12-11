/* regs_sis6326.h - the SiS 6326's registers as RetroGPU's layer uses them (docs/sis6326.md, SI1). Facts from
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

#define SIS_ROP_S               0xCCu   /* source copy */
#define SIS_ROP_P               0xF0u   /* pattern copy */
#define SIS_ROP_D               0xAAu   /* the destination kept */

#endif
