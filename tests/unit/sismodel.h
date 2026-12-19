/* sismodel.h - a model of the SiS 6326's 2D engine as the sources describe it (docs/sis.md, SI1), for the host tests
 * of the layer (test_sis6326.c) and of GLOS's module's attach (test_sis_attach.c), each a program of its own that
 * includes this once: byte rectangles from a first byte, widths and heights written less one, X decreasing from the
 * row's last byte, Y decreasing from the last row, fills from the background colour, copies from video memory,
 * enhanced colour expansion from one-bit rows in video memory (set bits the foreground colour, clear bits the
 * background colour or the destination kept). The model also checks the layer's discipline: no engine register
 * written while the engine reads busy, no dword write to the queue status or the command word, nothing drawn into the
 * layer's own area (but recover.c's scratch, counted apart), no command left half-written. The layer's registers go to
 * it (SIS6326_MODEL); the program sets bb (bytes a pixel, the mode's) and vram. */
#ifndef SISMODEL_H
#define SISMODEL_H
#include "unit.h"
#include "sis/sis6326.h"
#include "sis/regs_sis6326.h"
#include "mga/sys.h"
#include <stdint.h>
#include <string.h>

#define VRAM_BYTES (8u << 20)

sis_chip sis;
static uint8_t *vram;
static uint8_t regs[0x10000];
static uint8_t sr[64];
static int bb;                          /* the model's bytes a pixel (the engine takes it from the mode) */
static int busy_reads;                  /* reads of 82AA that still say busy after a command */
static int written_since_cmd;           /* engine registers written since the last command word */
static uint32_t now_us;
static int bad_writes;                  /* engine writes into the layer's area */
static int scratch_writes;              /* ... into its recovery scratch (3EFF00h-3F0000h: recover.c's expansion) */
/* The register window's rule (test_sis_attach): with model_window_rule, the registers read all ones and take no
   write unless SR0B D[6:5] = 11 and SR27 D6 (the card's: a graphics mode assumed); model_window_dead: all ones
   always (a window that never decodes) */
static int model_window_rule, model_window_dead;
static int window_on(void)
{
    return !model_window_dead && (!model_window_rule || ((sr[0x0B] & 0x60) == 0x60 && (sr[0x27] & 0x40)));
}

uint32_t sys_time_us(void) { return now_us += 7; }
uint8_t sis_sr_read(uint8_t i) { return sr[i & 63]; }
/* (SR05: the lock, A1h read back once 86h is written, else 21h) */
void sis_sr_write(uint8_t i, uint8_t v) { sr[i & 63] = (i & 63) == 0x05 ? (v == 0x86 ? 0xA1 : 0x21) : v; }

static uint32_t r32(uint32_t off) { uint32_t v; memcpy(&v, regs + off, 4); return v; }
static uint16_t r16(uint32_t off) { uint16_t v; memcpy(&v, regs + off, 2); return v; }

static void put(uint32_t a, uint8_t v)
{
    if (a >= SIS_STAGING_OFF) {         /* (the layer's own area, or past the low 4 MB) */
        if (a >= SIS_STAGING_OFF + 0xFF00u && a < SIS_STAGING_OFF + SIS_STAGING_BYTES)
            scratch_writes++;
        else
            bad_writes++;
        return;
    }
    vram[a] = v;
}

static void execute(uint16_t cmd)
{
    const uint32_t src = r32(SIS_2D_SRC) & 0x3FFFFFu, dst = r32(SIS_2D_DST) & 0x3FFFFFu;
    const int spitch = r16(SIS_2D_PITCH) & 0xFFF, dpitch = r16(SIS_2D_PITCH + 2) & 0xFFF;
    const int wb = (r16(SIS_2D_WH) & 0xFFF) + 1, h = (r16(SIS_2D_WH + 2) & 0xFFF) + 1;
    const uint32_t fg = r32(SIS_2D_FG) & 0xFFFFFFu, bg = r32(SIS_2D_BG) & 0xFFFFFFu;
    const uint8_t fgrop = regs[SIS_2D_FG + 3], bgrop = regs[SIS_2D_BG + 3];
    const int type = (cmd >> 8) & 3, xinc = !!(cmd & SIS_CMD_XINC), yinc = !!(cmd & SIS_CMD_YINC);
    const int srcsel = cmd & 3, patsel = (cmd >> 2) & 3;
    int i, j, p, k;
    CHECK(!(cmd & (SIS_CMD_CLIP_ON | SIS_CMD_CLIP_D7)));
    CHECK_EQ(written_since_cmd, 6);     /* (every general register written for each command) */
    written_since_cmd = 0;
    if (type == 0 && srcsel == SIS_CMD_SRC_VIDEO) {
        CHECK(fgrop == SIS_ROP_S && bgrop == SIS_ROP_S);
        for (j = 0; j < h; j++)
            for (i = 0; i < wb; i++) {
                const long s = (long)src + (yinc ? j : -j) * spitch + (xinc ? i : -i);
                const long d = (long)dst + (yinc ? j : -j) * dpitch + (xinc ? i : -i);
                CHECK(s >= 0 && d >= 0);
                if (s >= 0 && d >= 0)
                    put((uint32_t)d, vram[s]);
            }
    } else if (type == 0 && (srcsel == SIS_CMD_SRC_BG || srcsel == SIS_CMD_SRC_FG)) {
        const uint32_t c = srcsel == SIS_CMD_SRC_BG ? bg : fg;
        CHECK(fgrop == SIS_ROP_S && bgrop == SIS_ROP_S && xinc && yinc && wb % bb == 0);
        for (j = 0; j < h; j++)
            for (i = 0; i < wb; i++)
                put(dst + (uint32_t)(j * dpitch + i), (uint8_t)(c >> (8 * (i % bb))));
    } else if (type == 2 && (cmd & SIS_CMD_ECE)) {
        CHECK(srcsel == SIS_CMD_SRC_FG && patsel == 0 && xinc && yinc && fgrop == SIS_ROP_S);
        CHECK(bgrop == SIS_ROP_P || bgrop == SIS_ROP_D || bgrop == SIS_ROP_S);   /* (S: recover.c's, clear bits fg) */
        CHECK(wb % bb == 0 && src >= SIS_STAGING_OFF && spitch % 4 == 0);
        CHECK(src % 8 == 0 && spitch % 8 == 0);     /* (each row on a qword: the P3's card misdraws others) */
        if (bb == 3)                    /* (the card at 24 bits, the P3's SISTWOD 24 monocases: a bit a byte, each
                                           byte its colour's byte k mod 3: the layer sends each pixel's bit thrice) */
            for (j = 0; j < h; j++)
                for (k = 0; k < wb; k++) {
                    const int on = (vram[src + (uint32_t)(j * spitch + k / 8)] & (0x80 >> (k & 7))) != 0;
                    if (on || bgrop != SIS_ROP_D)
                        put(dst + (uint32_t)(j * dpitch + k), (uint8_t)((on || bgrop == SIS_ROP_S ? fg : bg) >> (8 * (k % 3))));
                }
        else
            for (j = 0; j < h; j++)
                for (p = 0; p < wb / bb; p++) {
                    const int on = (vram[src + (uint32_t)(j * spitch + p / 8)] & (0x80 >> (p & 7))) != 0;
                    const uint32_t d = dst + (uint32_t)(j * dpitch + p * bb);
                    if (on || bgrop != SIS_ROP_D)
                        for (k = 0; k < bb; k++)
                            put(d + (uint32_t)k, (uint8_t)((on || bgrop == SIS_ROP_S ? fg : bg) >> (8 * k)));
                }
    } else
        CHECK(0);
    busy_reads = 3;
}

uint32_t sis_rd32(uint32_t off)
{
    if (!window_on())
        return 0xFFFFFFFFu;
    if (off == SIS_2D_QSTATUS)
        return (uint32_t)r16(off) | (uint32_t)(busy_reads ? SIS_CMD_BUSY : 0) << 16;
    return r32(off);
}

uint16_t sis_rd16(uint32_t off)
{
    if (!window_on())
        return 0xFFFF;
    if (off == SIS_2D_CMD) {
        if (busy_reads > 0) {
            busy_reads--;
            return SIS_CMD_BUSY;
        }
        return SIS_CMD_QEMPTY;
    }
    return r16(off);
}

void sis_wr32(uint32_t off, uint32_t v)
{
    CHECK(window_on());
    CHECK(off != SIS_2D_QSTATUS && off != SIS_2D_CMD);
    CHECK(!busy_reads);                 /* (serial: never written while the engine says busy) */
    if (off >= SIS_2D_SRC && off < SIS_2D_QSTATUS)
        written_since_cmd++;
    memcpy(regs + off, &v, 4);
}

void sis_wr16(uint32_t off, uint16_t v)
{
    CHECK(window_on());
    CHECK(!busy_reads);
    memcpy(regs + off, &v, 2);
    if (off == SIS_2D_CMD)
        execute(v);
}

#endif
