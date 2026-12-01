/* A display mode's timing: what a CRTC is set to (GLOS's docs/v1/display-modes.md). Plain C, no hardware: shared
 * by the EDID parser (edid.h), the timing formulas (DMT, CVT, GTF: M2) and each family's mode setter. */
#ifndef HAL_MODE_TIMING_H
#define HAL_MODE_TIMING_H

#include <stdint.h>

#define HAL_T_HPOS      0x01            /* horizontal sync positive (else negative) */
#define HAL_T_VPOS      0x02            /* vertical sync positive */
#define HAL_T_INTERLACE 0x04            /* interlaced: v_* are a field's, the frame twice v_active */
#define HAL_T_DBLSCAN   0x08            /* each line scanned twice: v_* are the scanned lines' halves */

struct hal_timing {
    uint32_t pclk_khz;                  /* the pixel clock */
    uint16_t h_active, h_front, h_sync, h_back;     /* pixels */
    uint16_t v_active, v_front, v_sync, v_back;     /* lines (a field's, interlaced) */
    uint8_t flags;                      /* HAL_T_ */
};

static inline uint32_t hal_timing_htotal(const struct hal_timing *t)
{
    return (uint32_t)t->h_active + t->h_front + t->h_sync + t->h_back;
}

static inline uint32_t hal_timing_vtotal(const struct hal_timing *t)
{
    return (uint32_t)t->v_active + t->v_front + t->v_sync + t->v_back;
}

/* The refresh in thousandths of a hertz: the frame's, or an interlaced mode's field rate (its v_* are a field's:
   "1080i 60 Hz" is 60 fields a second); 0 if the timing is empty. In 32 bits (GLOS's kernel has no 64-bit
   division): the line rate's quotient and remainder, then the lines. */
static inline uint32_t hal_timing_mhz(const struct hal_timing *t)
{
    uint32_t h = hal_timing_htotal(t), v = hal_timing_vtotal(t), hz = t->pclk_khz * 1000u, x;
    if (!h || !v)
        return 0;
    if (t->flags & HAL_T_DBLSCAN)
        v *= 2;
    x = hz / h * 1000u + (hz % h) * 1000u / h;  /* (the line rate in thousandths of a hertz) */
    return (x + v / 2) / v;
}

/* The line rate in hertz. */
static inline uint32_t hal_timing_hz_line(const struct hal_timing *t)
{
    uint32_t h = hal_timing_htotal(t);
    return h ? (t->pclk_khz * 1000u + h / 2) / h : 0;
}

/* ---- the formulas (hal/src/mode/timing.c; display modes M2): integers only (GLOS's kernel has no FPU state of its
   own and links no libgcc). Each: 0, or -1 (a size or rate out of its reach). */

enum { HAL_CVT = 0, HAL_CVT_RB = 1, HAL_CVT_RB2 = 2 };

/* VESA CVT 1.2 at an integer rate: HAL_CVT (a CRT's blanking: hsync -, vsync +), HAL_CVT_RB (reduced blanking v1:
   160 pixels, 460 us; hsync +, vsync -), HAL_CVT_RB2 (v2: 80 pixels, a 1 kHz clock step). The width in cells of 8
   (1366 is 1360, as CVT has it); no margins, not interlaced. */
int hal_timing_cvt(unsigned w, unsigned h, unsigned hz, int kind, struct hal_timing *t);
/* VESA GTF 1.1 (its default M, C, K, J), the line period made exact for the rate: the pixel clock pixels x lines x
   rate (GLOS's [display] refresh's, 2026-11-25, moved here). */
int hal_timing_gtf(unsigned w, unsigned h, unsigned hz, struct hal_timing *t);
/* VESA DMT's own timing for a standard mode (rb: its reduced-blanking one, where DMT has one). */
int hal_timing_dmt(unsigned w, unsigned h, unsigned hz, int rb, struct hal_timing *t);
/* The native mode's blanking at another size (the editor's "native" way, M5): native's porches and syncs, its
   polarities, w x h active, the pixel clock for hz (0: native's own rate). -1 if a total passes 4095 or the clock
   655.35 MHz (a detailed timing's most). */
int hal_timing_native(unsigned w, unsigned h, unsigned hz, const struct hal_timing *native, struct hal_timing *t);
/* n / d for a 64-bit n, a 32-bit quotient (shift and subtract: no libgcc). */
uint32_t hal_div64(uint64_t n, uint32_t d);

#endif
