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
/* A detailed timing descriptor's 18 bytes read back into a timing (an interlaced one's v_* a field's): 0, or -1 if
   it is no timing (a display descriptor) or makes no sense. */
int edid_dtd_read(const uint8_t *p, struct hal_timing *t);

/* ---- Editing (display modes M5, GLOS's Custom Resolutions, as CRU's): the parts of an EDID a person changes,
   made back into blocks (in hal/src/mode/edid.c). What the editor doesn't know stays as it was: the base block's
   header, maker and features, the descriptors it doesn't edit, a CEA-861 block's other data blocks, extension
   blocks of other kinds. */
#define EDID_ED_DETAILED 4              /* the base block's four descriptors (the name and limits take two) */
#define EDID_ED_STANDARD 8              /* bytes 38-53 */
#define EDID_ED_EXT 3                   /* extension blocks (GLOS reads four blocks in all) */
#define EDID_ED_EXT_DETAILED 6          /* a CEA-861 block's (6 x 18 bytes fit its 123) */
#define EDID_ED_VICS 31                 /* a video data block's */
#define EDID_ED_OTHER 4

struct edid_std {                       /* a standard resolution */
    uint16_t w, h;
    uint8_t hz;
};

struct edid_ext {
    uint8_t tag;                        /* byte 0: 02h CEA-861, edited; another's kept whole in raw */
    uint8_t raw[EDID_BLOCK];            /* as read (a new block's: zeros) */
    /* CEA-861's: */
    uint8_t revision;                   /* byte 1 (3 for a new block) */
    uint8_t flags;                      /* byte 3's top four bits: underscan, basic audio, YCbCr 4:4:4, 4:2:2 */
    uint8_t native;                     /* byte 3's low four: how many of its detailed timings are native */
    uint8_t ndetailed;
    struct hal_timing detailed[EDID_ED_EXT_DETAILED];
    uint8_t nvics;
    uint8_t vics[EDID_ED_VICS];         /* the short video descriptors as bytes (bit 7 native for VICs 1-64) */
    uint8_t other_len;
    uint8_t other[123];                 /* the data blocks other than the video data block, as read, in order */
};

struct edid_edit {
    uint8_t base[EDID_BLOCK];           /* the base block as read */
    uint8_t ndetailed;                  /* detailed resolutions: the first is the preferred (native) one */
    struct hal_timing detailed[EDID_ED_DETAILED];
    uint8_t nstandard;
    struct edid_std standard[EDID_ED_STANDARD];
    uint8_t established[3];             /* bytes 35-37: established timings I and II */
    uint8_t has_limits;                 /* the range limits (descriptor FDh): */
    uint16_t vmin, vmax;                /* ... Hz */
    uint16_t hmin, hmax;                /* ... kHz */
    uint16_t max_pclk_mhz;              /* ... written in steps of 10 MHz, rounded up */
    uint8_t limits_tail[8];             /* ... its bytes 10-17 as read (the timing formula's) */
    char name[14];                      /* descriptor FCh ("": none) */
    char serial_text[14];               /* descriptor FFh */
    uint8_t nother;
    uint8_t other[EDID_ED_OTHER][18];   /* descriptors it doesn't edit (F7h, F8h, FAh, FEh ...), kept */
    uint8_t order[EDID_ED_DETAILED];    /* the display descriptors' order as read (1 limits, 2 name, 3 serial, 4 + k
                                           other k: written in it again after the detailed ones; 0 ends it) */
    uint8_t next;
    struct edid_ext ext[EDID_ED_EXT];
};

enum {                                  /* edid_edit_save's refusals */
    EDID_ED_OK = 0,
    EDID_ED_E_BASE_ROOM,                /* more descriptors than the base block's four */
    EDID_ED_E_EXT_ROOM,                 /* a CEA-861 block's data blocks and detailed timings past its 123 bytes */
    EDID_ED_E_TIMING,                   /* a timing a descriptor can't hold */
    EDID_ED_E_STANDARD,                 /* a standard resolution the two bytes can't hold */
    EDID_ED_E_LIMITS,                   /* limits past 255 in an EDID before 1.4 (or past 510) */
    EDID_ED_E_SPACE                     /* the caller's buffer */
};

/* data's base block (and extension blocks) into the edit: 0, or -1 if the base block is no EDID. */
int edid_edit_load(struct edid_edit *ed, const uint8_t *data, unsigned len);
/* A new EDID 1.4 (for a monitor that says nothing): maker ("GLS"), product, digital; no modes, no limits. */
void edid_edit_new(struct edid_edit *ed, const char *maker, uint16_t product, int digital);
/* The edit made into blocks (checksums set, byte 126 the extension count): the bytes, or -1 with *why
   EDID_ED_E_. */
int edid_edit_save(const struct edid_edit *ed, uint8_t *out, unsigned room, int *why);
/* What an EDID_ED_E_ means, in English. */
const char *edid_edit_why(int why);
/* A standard resolution's two bytes (version 1.3's aspect codes: 16:10, 4:3, 5:4, 16:9): 0, or -1 if it can't be
   one (a width not a multiple of 8 in 256-2288, another shape, a rate outside 60-123 Hz). */
int edid_std_code(const struct edid_std *s, uint8_t out[2]);
/* A detailed resolution added where there is room: the base block, else a CEA-861 block with room, else a new
   CEA-861 block. 0, or -1 (no room anywhere, or a timing no descriptor holds). */
int edid_edit_add(struct edid_edit *ed, const struct hal_timing *t);
/* Each detailed and standard resolution of w x h (at hz thousandths of a hertz, 0: any rate) taken out, and an
   established timing or a VIC of that size cleared: how many. */
int edid_edit_remove(struct edid_edit *ed, unsigned w, unsigned h, uint32_t mhz);

#endif
