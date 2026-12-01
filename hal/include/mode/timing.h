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

#endif
