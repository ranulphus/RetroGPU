/* A monitor's EDID, parsed (VESA E-EDID 1.3 and 1.4's base block, CEA-861's extension blocks): the modes the
 * monitor lists and its limits, for the mode list (GLOS's docs/v1/display-modes.md, M1). Plain C over the bytes,
 * no hardware: the caller reads the blocks (VBE 4F15h, or an override file) and gives them here. Not DisplayID. */
#ifndef HAL_MODE_EDID_H
#define HAL_MODE_EDID_H

#include <stdint.h>

#include "mode/timing.h"

#define EDID_BLOCK 128
#define EDID_MODES_MAX 96

enum {                                  /* where a mode was listed */
    EDID_SRC_DTD = 1,                   /* a detailed timing descriptor of the base block */
    EDID_SRC_EST,                       /* established timings I and II (bytes 35-37) */
    EDID_SRC_EST3,                      /* established timings III (descriptor F7h) */
    EDID_SRC_STD,                       /* standard timings (bytes 38-53, descriptor FAh) */
    EDID_SRC_CVT3,                      /* CVT 3-byte codes (descriptor F8h) */
    EDID_SRC_CEA_VIC,                   /* a CEA-861 video data block's short video descriptor */
    EDID_SRC_CEA_DTD                    /* a CEA-861 block's detailed timing descriptor */
};

#define EDID_M_PREFERRED 0x01           /* the base block's first detailed timing: the native mode */
#define EDID_M_TIMED     0x02           /* .t is its exact timing (a descriptor's, or a VIC's from CEA-861's table) */
#define EDID_M_NATIVE    0x04           /* a CEA-861 VIC marked native */
#define EDID_M_INTERLACE 0x08
#define EDID_M_RB        0x10           /* (a CVT code's, established III's) reduced blanking */

struct edid_mode {
    uint16_t w, h;                      /* the frame's (an interlaced one's whole height) */
    uint32_t mhz;                       /* refresh, thousandths of a hertz (a field rate when interlaced) */
    uint8_t source;                     /* EDID_SRC_ */
    uint8_t flags;                      /* EDID_M_ */
    uint16_t vic;                       /* EDID_SRC_CEA_VIC's */
    struct hal_timing t;                /* EDID_M_TIMED's */
};

struct edid_info {
    uint8_t version, revision;          /* 1, 3 or 4 */
    char maker[4];                      /* the PNP id ("SAM") */
    uint16_t product;
    uint32_t serial;                    /* the number in the base block (0: none) */
    char name[14];                      /* descriptor FCh's, blanks and the line end gone */
    char serial_text[14];               /* descriptor FFh's */
    uint8_t digital;                    /* a digital input (byte 20 bit 7) */
    uint8_t width_cm, height_cm;        /* the screen's size (0: not given) */
    uint8_t has_limits;                 /* descriptor FDh: */
    uint16_t vmin, vmax;                /* ... vertical, hertz */
    uint16_t hmin, hmax;                /* ... horizontal, kilohertz */
    uint32_t max_pclk_khz;              /* ... the pixel clock's most (0: not given) */
    uint8_t blocks;                     /* the extension blocks the base block says follow */
    uint8_t cea_blocks;                 /* CEA-861 blocks read */
    int16_t preferred;                  /* modes[]'s native mode (-1: none) */
    uint16_t nmodes;
    uint16_t dropped;                   /* modes past EDID_MODES_MAX */
    struct edid_mode modes[EDID_MODES_MAX];
};

/* 1 if a block's 128 bytes sum to 0 (mod 256). */
int edid_block_ok(const uint8_t *block);
/* A block's checksum byte (127) set so that it is (the override writer's). */
void edid_block_fix(uint8_t *block);
/* data: the base block and the extension blocks read after it (len a multiple of 128). 0, -1 if the base block's
   header or checksum is wrong (an extension block with a wrong checksum is skipped, counted in neither). The same
   mode listed twice (by size, refresh and interlace) is kept once, its most exact listing. */
int edid_parse(const uint8_t *data, unsigned len, struct edid_info *out);
/* A detailed timing descriptor's 18 bytes for t (the editor's, M5; an interlaced t's v_* a field's): 0, or -1 if t
   doesn't fit one (pixel clock over 655.35 MHz, a field over 4095, porches or syncs over their bits). */
int edid_dtd_write(uint8_t *p, const struct hal_timing *t);
/* CEA-861's table: a VIC's mode (with EDID_M_TIMED where the table has its timing). 0, -1 if not known. */
int edid_vic(unsigned vic, struct edid_mode *out);

#endif
