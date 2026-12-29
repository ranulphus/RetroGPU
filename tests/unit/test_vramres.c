/* test_vramres.c - what GLOS's kernel asks of the HAL for its VRAM manager on every card (rg/vramres.h, rg/settle.h;
 * the windowed DOS-GL plan, W0): each family's reserved ranges (the numbers worked out from each layer's layout as its
 * comments give it, not from its macros), the memory's size by each family's registers (the Matrox's probe on a
 * 16 MB card mirrored in a 32 MB aperture, every word it wrote put back), and the engine's settle (idle, drained,
 * reset, dead) on fake registers with a simulated clock; the Matrox's measure and settle through their hooks
 * (vramres_mga.c and settle_mga.c, GLOS's Matrox module's): none set, a fake one, the install. */
#define _GNU_SOURCE
#include "unit.h"
#include "rg/vramres.h"
#include "rg/settle.h"
#include "mga/hal.h"
#include "mga/sys.h"
#include "nvidia/tnt2.h"
#include "radeon/regs_radeon.h"
#include "rage/regs_r128.h"
#include "savage/regs_savage.h"
#include "s3/virge.h"
#include "s3/regs_virge.h"
#include "3dlabs/regs_pm2.h"
#include "sis/regs_sis6326.h"
#include "mga/regs_mga.h"
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#define MB (1u << 20)
#define KB (1u << 10)

/* ---- The HAL's state and the port, as this test gives them ------------------------------------------------- */

mga_chip mga;
volatile uint8_t *mga_fb;
volatile uint8_t *mga_mmio;
uint32_t sys_time_backs, sys_time_held;

static uint64_t clock_us;               /* the simulated clock */
static uint64_t idle_at = ~0ull;        /* when the fake engine goes idle by itself */
static void (*become_idle)(void);       /* ... how */
static void (*on_tick)(void);           /* (a test's own look at the registers as time passes) */
static unsigned resets;                 /* engine_reset's calls (the Matrox) */

static void tick(void)
{
    if (clock_us >= idle_at && become_idle) {
        idle_at = ~0ull;                /* (before: become_idle may set the next) */
        become_idle();
    }
    if (on_tick)
        on_tick();
}
/* (a read of the clock as long as the 64 register reads settle.c makes between two: about 1 us each) */
uint32_t sys_time_us(void) { clock_us += 64; tick(); return (uint32_t)clock_us; }
void sys_delay_us(uint32_t us) { clock_us += us; tick(); }

static uint8_t crx, srx, cr[256], sr[256];  /* the VGA's CRTC and sequencer, indexed */
uint8_t sys_inb(uint16_t port)
{
    switch (port) {
    case 0x3D4: return crx;
    case 0x3D5: return cr[crx];
    case 0x3C4: return srx;
    case 0x3C5: return sr[srx];
    default:    return 0xFF;
    }
}
void sys_outb(uint16_t port, uint8_t v)
{
    switch (port) {
    case 0x3D4: crx = v; break;
    case 0x3D5: cr[crx] = v; break;
    case 0x3C4: srx = v; break;
    case 0x3C5: sr[srx] = srx == 0x05 ? (v == 0x86 ? 0xA1 : 0x21) : v; break;  /* (SR05: the SiS's lock, A1h open) */
    default:    break;
    }
}

static int bm_log[8], bm_n;             /* the bus_master calls, in order */
static void bus_master(int on) { if (bm_n < 8) bm_log[bm_n] = on; bm_n++; }

#define REGS_BYTES (16u * MB)           /* (the NV's BAR0 reaches 0x800044) */
static volatile uint32_t *regs;
#define REG(o) regs[(o) / 4]

static void fresh(void)
{
    memset((void *)regs, 0, REGS_BYTES);
    idle_at = ~0ull;
    become_idle = NULL;
    on_tick = NULL;
    bm_n = 0;
    resets = 0;
}

/* ---- The reserved ranges ------------------------------------------------------------------------------------- */

static int sorted_apart(const rg_range *r, int n, uint32_t vram)
{
    int i;
    for (i = 0; i < n; i++) {
        if (r[i].bytes == 0 || r[i].off + r[i].bytes > vram || r[i].off + r[i].bytes < r[i].off || !r[i].what)
            return 0;
        if (i && r[i].off < r[i - 1].off + r[i - 1].bytes)
            return 0;
    }
    return 1;
}

static void test_reserved(void)
{
    rg_range r[8];
    int n;
    /* The Matrox cards: nothing; a Matrox ID the HAL doesn't know: unknown. */
    CHECK_EQ(rg_vram_reserved(0x102B, 0x0525, 32 * MB, r, 8), 0);
    CHECK_EQ(rg_vram_reserved(0x102B, 0x0520, 8 * MB, r, 8), 0);
    CHECK_EQ(rg_vram_reserved(0x102B, 0x1234, 8 * MB, r, 8), -1);
    /* NV4 (a TNT2 M64, 32 MB): the top 128 KB. */
    n = rg_vram_reserved(0x10DE, 0x002D, 32 * MB, r, 8);
    CHECK_EQ(n, 1);
    CHECK_EQ(r[0].off, 32 * MB - 128 * KB);
    CHECK_EQ(r[0].bytes, 128 * KB);
    CHECK_EQ(r[0].flags, RG_VRES_LAYER);
    /* NV1x, NV34, NV43, G73: the top 640 KB (the layer's 128 KB under the instance memory's 512 KB). */
    n = rg_vram_reserved(0x10DE, 0x0113, 32 * MB, r, 8);
    CHECK_EQ(n, 1);
    CHECK_EQ(r[0].off, 32 * MB - 640 * KB);
    n = rg_vram_reserved(0x10DE, 0x0322, 128 * MB, r, 8);
    CHECK(n == 1 && r[0].off == 128 * MB - 640 * KB && r[0].bytes == 640 * KB);
    n = rg_vram_reserved(0x10DE, 0x0391, 256 * MB, r, 8);
    CHECK(n == 1 && r[0].off == 256 * MB - 640 * KB);
    CHECK_EQ(rg_vram_reserved(0x10DE, 0x0040, 256 * MB, r, 8), -1);     /* (an NV40 the layer doesn't drive) */
    /* The Rage 128: nothing (its rings are in DOS memory). */
    CHECK_EQ(rg_vram_reserved(0x1002, 0x5046, 16 * MB, r, 8), 0);
    CHECK_EQ(rg_vram_reserved(0x1002, 0x5245, 32 * MB, r, 8), 0);
    /* The RV100 (R100 family): the card-dead marker's page only. */
    n = rg_vram_reserved(0x1002, 0x5159, 64 * MB, r, 8);
    CHECK_EQ(n, 1);
    CHECK(r[0].off == 64 * MB - 4 * KB && r[0].bytes == 4 * KB && r[0].flags == RG_VRES_LAYER);
    /* The RV280 (R200): the same. */
    n = rg_vram_reserved(0x1002, 0x5961, 128 * MB, r, 8);
    CHECK(n == 1 && r[0].off == 128 * MB - 4 * KB);
    /* ... with more than 256 MB, no marker (radeon_dead_marker_off's bound) */
    CHECK_EQ(rg_vram_reserved(0x1002, 0x5961, 512 * MB, r, 8), 0);
    /* The X550 (RV370, the R300 family, 64 MB window): the PCIe GART's table 64 KB below the top, the marker. */
    n = rg_vram_reserved(0x1002, 0x5B63, 64 * MB, r, 8);
    CHECK_EQ(n, 2);
    CHECK(r[0].off == 64 * MB - 64 * KB && r[0].bytes == 4 * KB);
    CHECK(r[1].off == 64 * MB - 4 * KB && r[1].bytes == 4 * KB);
    CHECK(sorted_apart(r, n, 64 * MB));
    /* The X700 (RV410, the R400 family): its first megabyte not for drawing, then as the R300's. */
    n = rg_vram_reserved(0x1002, 0x5E4B, 128 * MB, r, 8);
    CHECK_EQ(n, 3);
    CHECK(r[0].off == 0 && r[0].bytes == MB && r[0].flags == RG_VRES_NO_TARGET);
    CHECK(r[1].off == 128 * MB - 64 * KB && r[2].off == 128 * MB - 4 * KB);
    CHECK(sorted_apart(r, n, 128 * MB));
    /* The X1650 Pro (RV530, the R500 family, 256 MB): the cursor's 16 KB at the top (over the marker), the GART's
       table 64 KB below the cursor. */
    n = rg_vram_reserved(0x1002, 0x71C6, 256 * MB, r, 8);
    CHECK_EQ(n, 2);
    CHECK(r[0].off == 256 * MB - 16 * KB - 64 * KB && r[0].bytes == 4 * KB);
    CHECK(r[1].off == 256 * MB - 16 * KB && r[1].bytes == 16 * KB);
    CHECK(sorted_apart(r, n, 256 * MB));
    CHECK_EQ(rg_vram_reserved(0x1002, 0x1234, 64 * MB, r, 8), -1);
    /* The Savage4 (32 MB): the COB's 128 KB at the very end, the cursor's 4 KB (the shadow status in it) under it. */
    n = rg_vram_reserved(0x5333, 0x8A22, 32 * MB, r, 8);
    CHECK_EQ(n, 1);
    CHECK(r[0].off == 32 * MB - 128 * KB - 4 * KB && r[0].bytes == 132 * KB && r[0].flags == RG_VRES_LAYER);
    n = rg_vram_reserved(0x5333, 0x8A22, 8 * MB, r, 8);
    CHECK(n == 1 && r[0].off == 8 * MB - 132 * KB);
    /* The ViRGE/DX and the Trio3D: the s3 attach's cursor image, the last kilobyte (of the first 4 MB: CR4C/CR4D's
       reach) */
    n = rg_vram_reserved(0x5333, 0x8A01, 4 * MB, r, 8);
    CHECK_EQ(n, 1);
    CHECK(r[0].off == 4 * MB - KB && r[0].bytes == KB && r[0].flags == RG_VRES_LAYER);
    n = rg_vram_reserved(0x5333, 0x8904, 2 * MB, r, 8);
    CHECK(n == 1 && r[0].off == 2 * MB - KB && r[0].bytes == KB);
    n = rg_vram_reserved(0x5333, 0x8A01, 8 * MB, r, 8);
    CHECK(n == 1 && r[0].off == 4 * MB - KB);
    CHECK(sorted_apart(r, n, 8 * MB));
    CHECK_EQ(rg_vram_reserved(0x5333, 0x8A01, 512 * KB, r, 8), -1);
    CHECK_EQ(rg_vram_reserved(0x5333, 0x5631, 4 * MB, r, 8), -1);       /* (the first ViRGE: not the layer's) */
    /* The SiS 6326: the layer's area at the low 4 MB's top (staging 3E0000h, the Turbo Queue's place 3F0000h, the
       cursor 3FFC00h), on a 4 MB card and an 8 MB one alike; less than 4 MB, none (the attach refuses it) */
    n = rg_vram_reserved(0x1039, 0x6326, 4 * MB, r, 8);
    CHECK_EQ(n, 1);
    CHECK(r[0].off == 0x3E0000u && r[0].bytes == 128 * KB && r[0].flags == RG_VRES_LAYER);
    n = rg_vram_reserved(0x1039, 0x6326, 8 * MB, r, 8);
    CHECK(n == 1 && r[0].off == 4 * MB - 128 * KB && r[0].bytes == 128 * KB);
    CHECK(sorted_apart(r, n, 8 * MB));
    CHECK_EQ(rg_vram_reserved(0x1039, 0x6326, 2 * MB, r, 8), -1);
    CHECK_EQ(rg_vram_reserved(0x1039, 0x6306, 4 * MB, r, 8), -1);       /* (another SiS chip: not the layer's) */
    /* The Permedia 2 (TI's and 3Dlabs' IDs): nothing of its layer's in video memory (the RAMDAC's cursor, no ring), on
       bench E's 4 MB CT6610 and an 8 MB card alike; the Permedia 2v and other 3Dlabs chips aren't the layer's. */
    CHECK_EQ(rg_vram_reserved(0x104C, 0x3D07, 4 * MB, r, 8), 0);
    CHECK_EQ(rg_vram_reserved(0x104C, 0x3D07, 8 * MB, r, 8), 0);
    CHECK_EQ(rg_vram_reserved(0x3D3D, 0x0007, 8 * MB, r, 8), 0);
    CHECK_EQ(rg_vram_reserved(0x3D3D, 0x0009, 8 * MB, r, 8), -1);
    CHECK_EQ(rg_vram_reserved(0x104C, 0x0007, 8 * MB, r, 8), -1);
    CHECK_EQ(rg_vram_reserved(0x3D3D, 0x3D07, 8 * MB, r, 8), -1);
    CHECK_EQ(rg_vram_reserved(0x8086, 0x2592, 8 * MB, r, 8), -1);
    /* The count without room, and with too little */
    CHECK_EQ(rg_vram_reserved(0x1002, 0x5E4B, 128 * MB, NULL, 0), 3);
    memset(r, 0, sizeof r);
    CHECK_EQ(rg_vram_reserved(0x1002, 0x5E4B, 128 * MB, r, 1), 3);
    CHECK(r[0].bytes == MB && r[1].bytes == 0);
}

/* ---- The memory's size --------------------------------------------------------------------------------------- */

static void test_measure_regs(void)
{
    fresh();
    /* NV1x on: PFB 0x10020C in MB (its low bits not the size) */
    REG(TNT2_PFB_SIZE) = 64 * MB | 0x123;
    CHECK_EQ(rg_vram_measure(0x10DE, 0x0322, regs, NULL, 0), 64 * MB);
    CHECK_EQ(rg_vram_measure(0x10DE, 0x0391, regs, NULL, 0), 64 * MB);
    /* NV4: PFB_BOOT_0's strap (bit 8) or its table */
    REG(TNT2_PFB_BOOT0) = 0x100 | (7u << 12);
    CHECK_EQ(rg_vram_measure(0x10DE, 0x0028, regs, NULL, 0), 16 * MB);
    REG(TNT2_PFB_BOOT0) = 0;
    CHECK_EQ(rg_vram_measure(0x10DE, 0x0028, regs, NULL, 0), 32 * MB);
    REG(TNT2_PFB_BOOT0) = 2;
    CHECK_EQ(rg_vram_measure(0x10DE, 0x002D, regs, NULL, 0), 8 * MB);
    CHECK_EQ(rg_vram_measure(0x10DE, 0x0040, regs, NULL, 0), 0);
    CHECK_EQ(rg_vram_measure(0x10DE, 0x0028, NULL, NULL, 0), 0);
    /* Radeon: CONFIG_MEMSIZE, at most the window */
    REG(RADEON_CONFIG_MEMSIZE) = 128 * MB;
    REG(RADEON_CONFIG_APER_SIZE) = 64 * MB;
    CHECK_EQ(rg_vram_measure(0x1002, 0x5B63, regs, NULL, 0), 64 * MB);
    REG(RADEON_CONFIG_APER_SIZE) = 256 * MB;
    CHECK_EQ(rg_vram_measure(0x1002, 0x5B63, regs, NULL, 0), 128 * MB);
    REG(RADEON_CONFIG_MEMSIZE) = 0;                                     /* (insane: 32 MB guessed) */
    CHECK_EQ(rg_vram_measure(0x1002, 0x5159, regs, NULL, 0), 32 * MB);
    /* Rage 128 */
    REG(R128_CONFIG_MEMSIZE) = 32 * MB;
    CHECK_EQ(rg_vram_measure(0x1002, 0x5046, regs, NULL, 0), 32 * MB);
    REG(R128_CONFIG_MEMSIZE) = 128 * MB;                                /* (insane: 16 MB guessed) */
    CHECK_EQ(rg_vram_measure(0x1002, 0x5046, regs, NULL, 0), 16 * MB);
    CHECK_EQ(rg_vram_measure(0x1002, 0x1234, regs, NULL, 0), 0);
    /* The Savage4: CR36's index (5: 32 MB; 1: 4 MB, or 8 with CR68's 01), the keys and indexes put back */
    memset(cr, 0, sizeof cr), memset(sr, 0, sizeof sr);
    cr[0x36] = 5u << 5, cr[0x39] = 0x5A, sr[0x08] = 0x11, crx = 0x0C, srx = 0x02;
    CHECK_EQ(rg_vram_measure(0x5333, 0x8A22, NULL, NULL, 0), 32 * MB);
    CHECK(cr[0x38] == 0 && cr[0x39] == 0x5A && sr[0x08] == 0x11 && crx == 0x0C && srx == 0x02);
    cr[0x36] = 1u << 5, cr[0x68] = 0x40;
    CHECK_EQ(rg_vram_measure(0x5333, 0x8A22, NULL, NULL, 0), 8 * MB);
    cr[0x68] = 0x80;
    CHECK_EQ(rg_vram_measure(0x5333, 0x8A22, NULL, NULL, 0), 4 * MB);
    CHECK_EQ(rg_vram_measure(0x5333, 0x8A01, NULL, NULL, 0), 0);       /* (CR36 1: not in the ViRGE's table) */
    /* The ViRGE/DX and the Trio3D: CR36's bits 7-5 by X.Org's table (the DX 0 4 MB, 4 2 MB, 6 1 MB; the Trio3D 0 and
       2 4 MB, 4 2 MB), CR38's key and the index put back */
    cr[0x36] = 0x1F, cr[0x38] = 0x00, crx = 0x0C;
    CHECK_EQ(rg_vram_measure(0x5333, 0x8A01, NULL, NULL, 0), 4 * MB);
    CHECK(cr[0x38] == 0x00 && crx == 0x0C);
    cr[0x36] = 0x9F;
    CHECK_EQ(rg_vram_measure(0x5333, 0x8A01, NULL, NULL, 0), 2 * MB);
    cr[0x36] = 0xDF;
    CHECK_EQ(rg_vram_measure(0x5333, 0x8A01, NULL, NULL, 0), 1 * MB);
    CHECK_EQ(rg_vram_measure(0x5333, 0x8904, NULL, NULL, 0), 0);
    cr[0x36] = 0x5F, cr[0x38] = 0x48;                                   /* (bench A's Trio3D: CR36 5Fh, 4 MB) */
    CHECK_EQ(rg_vram_measure(0x5333, 0x8904, NULL, NULL, 0), 4 * MB);
    CHECK_EQ(rg_vram_measure(0x5333, 0x8A01, NULL, NULL, 0), 0);
    CHECK(cr[0x38] == 0x48 && crx == 0x0C);
    cr[0x36] = 0x80;
    CHECK_EQ(rg_vram_measure(0x5333, 0x8904, NULL, NULL, 0), 2 * MB);
    /* The SiS 6326: SR0C's code D4:D2:D1 by X.Org's table (1, 2, 4, -, -, 2, 4, 8 MB; the unlisted two 4 MB, as
       chip.c's vram_bytes), its other bits ignored; read with SR05's lock opened where it wasn't, then the lock as
       found (21h locked: 00h written back, reading 21h; A1h open: left open) and the index put back; no other
       sequencer register written. The P3's card: 8 MB. */
    {
        static const uint32_t want[8] = { 1, 2, 4, 4, 4, 2, 4, 8 };
        unsigned code, i;
        uint8_t before[256];
        for (code = 0; code < 8; code++) {
            memset(sr, 0, sizeof sr);
            sr[0x05] = 0x21, sr[0x0C] = (uint8_t)((code & 4u) << 2 | (code & 3u) << 1 | 0x29), srx = 0x27;
            memcpy(before, sr, sizeof before);
            CHECK_EQ(rg_vram_measure(0x1039, 0x6326, NULL, NULL, 0), want[code] * MB);
            for (i = 0; i < 256; i++)
                if (sr[i] != before[i])
                    break;
            CHECK_EQ(i, 256u);                                          /* (every register as found, SR05 too) */
            CHECK_EQ(srx, 0x27);
        }
        memset(sr, 0, sizeof sr);
        sr[0x05] = 0xA1, sr[0x0C] = 0x16, srx = 0x05;                   /* (8 MB; the lock found open, the index 05) */
        CHECK_EQ(rg_vram_measure(0x1039, 0x6326, regs, NULL, 0), 8 * MB);
        CHECK(sr[0x05] == 0xA1 && srx == 0x05);
        CHECK_EQ(rg_vram_measure(0x1039, 0x6306, regs, NULL, 0), 0);   /* (another SiS chip: not the layer's) */
    }
    /* The Permedia 2: region 0's MemConfig, bits 30:29 the 2 MB banks less one (bench E's CT6610: a6002021h, 4 MB),
       nothing written; all ones (the region not decoding) or no mapping: 0 */
    fresh();
    REG(PM2_R0_MEM_CONFIG) = 0xA6002021u;
    CHECK_EQ(rg_vram_measure(0x104C, 0x3D07, regs, NULL, 0), 4 * MB);
    CHECK_EQ(REG(PM2_R0_MEM_CONFIG), 0xA6002021u);
    CHECK_EQ(rg_vram_measure(0x3D3D, 0x0007, regs, NULL, 0), 4 * MB);
    REG(PM2_R0_MEM_CONFIG) = 0x60000000u;
    CHECK_EQ(rg_vram_measure(0x3D3D, 0x0007, regs, NULL, 0), 8 * MB);
    REG(PM2_R0_MEM_CONFIG) = 0x1FFFFFFFu;
    CHECK_EQ(rg_vram_measure(0x104C, 0x3D07, regs, NULL, 0), 2 * MB);
    REG(PM2_R0_MEM_CONFIG) = 0xFFFFFFFFu;
    CHECK_EQ(rg_vram_measure(0x104C, 0x3D07, regs, NULL, 0), 0);
    CHECK_EQ(rg_vram_measure(0x104C, 0x3D07, NULL, NULL, 0), 0);
    CHECK_EQ(rg_vram_measure(0x3D3D, 0x0009, regs, NULL, 0), 0);        /* (the Permedia 2v: not the layer's) */
    CHECK_EQ(rg_vram_measure(0x9999, 0x0001, regs, NULL, 0), 0);
}

/* (a Matrox measure in the hook's place: what vramres.c asks it) */
static volatile void *fake_vram_fb;
static int fake_vram_calls;
static uint32_t fake_vram_hook(volatile void *fb) { fake_vram_fb = fb, fake_vram_calls++; return 7 * MB; }

/* The hook (vramres_mga.c's measure apart, for GLOS's Matrox module): none, a fake one, the install. Then the
   Matrox's probe on a 16 MB card in a 32 MB aperture: the upper 16 MB mirrors the lower (one memory file mapped
   twice), every word the probe touched put back, a picture in use left as it was. */
static void test_measure_mga(void)
{
    const size_t half = 16 * MB;
    uint8_t *base, *copy;
    uint32_t i;
    int fd = memfd_create("vram", 0);
    CHECK(fd >= 0);
    if (fd < 0 || ftruncate(fd, (off_t)half) != 0)
        return;
    base = mmap(NULL, 2 * half, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(base != MAP_FAILED);
    if (base == MAP_FAILED)
        return;
    CHECK(mmap(base, half, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0) == base);
    CHECK(mmap(base + half, half, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_FIXED, fd, 0) == base + half);
    for (i = 0; i < half / 4; i++)                  /* (a picture) */
        ((uint32_t *)base)[i] = i * 2654435761u;
    copy = malloc(half);
    memcpy(copy, base, half);
    /* no Matrox driver (rg_vram_mga_hook NULL, as in GLOS's kernel before its Matrox module's load): not measured,
       nothing read or written, the HAL's mapping there or not */
    CHECK(rg_vram_mga_hook == NULL);
    mga_fb = base;
    mga.fb_size = 32 * MB;
    CHECK_EQ(rg_vram_measure(0x102B, 0x0525, NULL, NULL, 0), 0);
    CHECK_EQ(rg_vram_measure(0x102B, 0x0525, NULL, base, 32 * MB), 0);
    CHECK(memcmp(copy, base, half) == 0);
    /* a hook: asked with fb as the caller gave it, for the devices in MGA_CHIP_LIST alone */
    rg_vram_mga_hook = fake_vram_hook;
    CHECK_EQ(rg_vram_measure(0x102B, 0x0525, NULL, base, 32 * MB), 7 * MB);
    CHECK(fake_vram_fb == base && fake_vram_calls == 1);
    CHECK_EQ(rg_vram_measure(0x102B, 0x2527, NULL, NULL, 0), 7 * MB);
    CHECK(fake_vram_fb == NULL && fake_vram_calls == 2);
    CHECK_EQ(rg_vram_measure(0x102B, 0x1234, NULL, base, 32 * MB), 0);
    CHECK_EQ(fake_vram_calls, 2);
    CHECK(memcmp(copy, base, half) == 0);
    /* the Matrox module's install: vramres_mga.c's measure, as before the split */
    rg_vram_mga_install();
    CHECK(rg_vram_mga_hook == rg_vram_mga_measure);
    mga_fb = NULL;
    CHECK_EQ(rg_vram_measure(0x102B, 0x0525, NULL, NULL, 0), 0);    /* (no HAL mapping yet) */
    mga_fb = base;
    CHECK_EQ(rg_vram_measure(0x102B, 0x0525, NULL, NULL, 0), 16 * MB);
    CHECK(memcmp(copy, base, half) == 0);
    CHECK_EQ(rg_vram_measure(0x102B, 0x0525, NULL, base, 32 * MB), 16 * MB);
    CHECK(memcmp(copy, base, half) == 0);
    CHECK_EQ(rg_vram_measure(0x102B, 0x0525, NULL, base + 4096, 32 * MB), 0);    /* (not the HAL's mapping) */
    /* the whole aperture real: 32 MB, left as it was */
    munmap(base, 2 * half);
    base = mmap(NULL, 2 * half, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    memset(base, 0xA5, 2 * half);
    mga_fb = base;
    CHECK_EQ(rg_vram_measure(0x102B, 0x0520, NULL, NULL, 0), 32 * MB);
    for (i = 0; i < 32; i++)
        CHECK(*(uint32_t *)(base + i * MB) == 0xA5A5A5A5u);
    CHECK(*(uint32_t *)(base + 4) == 0xA5A5A5A5u);
    munmap(base, 2 * half);
    mga_fb = NULL;
    free(copy);
    close(fd);
}

/* ---- The engine's settle ------------------------------------------------------------------------------------- */

static void nv_go_idle(void)
{
    REG(TNT2_PGRAPH_STATUS) = 0;
    REG(TNT2_PFIFO_CACHE1_DMA_GET) = REG(TNT2_PFIFO_CACHE1_DMA_PUT);
    REG(TNT2_PFIFO_CACHE1_GET) = REG(TNT2_PFIFO_CACHE1_PUT);
}
static void nv_reset_clears(void) { if (REG(TNT2_PMC_ENABLE) == TNT2_PMC_ENABLE_RESET) REG(TNT2_PGRAPH_STATUS) = 0; }
static void nv_cache_empties(void) { REG(TNT2_PFIFO_CACHE1_GET) = REG(TNT2_PFIFO_CACHE1_PUT); }

/* (W3) The settle's test is PFIFO's own (the ring's PUT and GET as the pusher has them, the cache empty) and PGRAPH's
   status: nothing at or past 4 MB + 4 KB read or written (GLOS's kernel maps BAR0's first 0x401000 bytes for it) */
static uint32_t nv_far_sum(void)
{
    uint32_t i, s = 0;
    for (i = 0x401000u / 4u; i < REGS_BYTES / 4u; i += 1024u)
        s += regs[i];
    return s + REG(TNT2_FIFO_PUT) + REG(TNT2_FIFO_GET);
}

static void test_settle_nv(void)
{
    fresh();
    REG(TNT2_FIFO_PUT) = 0x100;                 /* (the user area's PUT and GET aren't the test: never read) */
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0028, regs, bus_master), RG_SETTLE_IDLE);
    /* the NV40's idle PGRAPH keeps bit 14 */
    REG(TNT2_PGRAPH_STATUS) = 0x4000;
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0391, regs, bus_master), RG_SETTLE_IDLE);
    /* busy, done 5 ms later */
    REG(TNT2_PGRAPH_STATUS) = 1, REG(TNT2_PFIFO_CACHE1_DMA_PUT) = 0x100;
    idle_at = clock_us + 5000, become_idle = nv_go_idle;
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0028, regs, bus_master), RG_SETTLE_DRAINED);
    /* the ring fetched and PGRAPH idle between methods, but the cache not empty: not idle until it is */
    fresh();
    REG(TNT2_PFIFO_CACHE1_PUT) = 0x40;
    idle_at = clock_us + 2000, become_idle = nv_cache_empties;
    CHECK_EQ(rg_engine_settle(0x10DE, 0x014F, regs, bus_master), RG_SETTLE_DRAINED);
    CHECK_EQ(REG(TNT2_PMC_ENABLE), 0);          /* (nothing written) */
    /* the ring fetched to PUT but a group open in the pusher (a PUT given inside a group: the layer's wrap corner,
       docs/glwin-w3.md): not idle; the drain's wait runs out, the settle's reset follows */
    fresh();
    REG(TNT2_PFIFO_CACHE1_DMA_STATE) = 12u << 18;
    CHECK_EQ(rg_engine_drain(0x10DE, 0x0391, regs), RG_SETTLE_DEAD);
    on_tick = nv_reset_clears;
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0391, regs, bus_master), RG_SETTLE_RESET);
    /* stuck: the channel stopped, PFIFO and PGRAPH reset (idle after) */
    fresh();
    REG(TNT2_PGRAPH_STATUS) = 1, REG(TNT2_PFIFO_CACHE1_DMA_PUT) = 0x100;
    REG(TNT2_PFIFO_CACHES) = REG(TNT2_PFIFO_CACHE1_PUSH0) = REG(TNT2_PFIFO_CACHE1_PULL0) = 1;
    on_tick = nv_reset_clears;
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0113, regs, bus_master), RG_SETTLE_RESET);
    CHECK(REG(TNT2_PFIFO_CACHES) == 0 && REG(TNT2_PFIFO_CACHE1_PUSH0) == 0 && REG(TNT2_PFIFO_CACHE1_PULL0) == 0);
    CHECK_EQ(REG(TNT2_PMC_ENABLE), TNT2_PMC_ENABLE_ALL);
    CHECK_EQ(bm_n, 0);
    CHECK_EQ(nv_far_sum(), 0u);
    /* still busy after it: dead */
    fresh();
    REG(TNT2_PGRAPH_STATUS) = 1;
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0322, regs, bus_master), RG_SETTLE_DEAD);
    CHECK_EQ(nv_far_sum(), 0u);
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0040, regs, bus_master), RG_SETTLE_UNKNOWN);
    /* the drain: the same test, nothing written */
    fresh();
    CHECK_EQ(rg_engine_drain(0x10DE, 0x0391, regs), RG_SETTLE_IDLE);
    REG(TNT2_PGRAPH_STATUS) = 1, REG(TNT2_PFIFO_CACHE1_DMA_PUT) = 0x100;
    idle_at = clock_us + 5000, become_idle = nv_go_idle;
    CHECK_EQ(rg_engine_drain(0x10DE, 0x0322, regs), RG_SETTLE_DRAINED);
    REG(TNT2_PGRAPH_STATUS) = 1;
    REG(TNT2_PFIFO_CACHES) = REG(TNT2_PFIFO_CACHE1_PUSH0) = REG(TNT2_PFIFO_CACHE1_PULL0) = 1;
    CHECK_EQ(rg_engine_drain(0x10DE, 0x014F, regs), RG_SETTLE_DEAD);
    CHECK(REG(TNT2_PFIFO_CACHES) == 1 && REG(TNT2_PFIFO_CACHE1_PUSH0) == 1 && REG(TNT2_PMC_ENABLE) == 0);
    CHECK_EQ(rg_engine_drain(0x10DE, 0x0040, regs), RG_SETTLE_UNKNOWN);
}

static void radeon_go_idle(void) { REG(RADEON_RBBM_STATUS) = 64; }
static void radeon_ring_fetched(void) { REG(RADEON_CP_RB_RPTR) = REG(RADEON_CP_RB_WPTR); }
static void radeon_room_back(void) { REG(RADEON_RBBM_STATUS) = 64 | RADEON_RBBM_ACTIVE; idle_at = clock_us + 1000; become_idle = radeon_go_idle; }

/* athlon64's X1650 Pro after the kill of 2026-12-18 (RBBM_STATUS 94000140: the geometry assembler busy, the FIFO
   empty), brought back only by a soft reset with the GA's bit (13) held over a delay (seen by the clock's tick: a
   pulse with no delay between its write and its clear isn't), idle once that reset is let go; ga_never: not even so */
static int ga_held, ga_never, ga_bm_n;
static uint32_t ga_bus_cntl;            /* (BUS_CNTL when the GA's bit was first seen held, and the bus_master calls) */
static void ga_model(void)
{
    if (REG(RADEON_RBBM_SOFT_RESET) & (1u << 13)) {
        if (!ga_held)
            ga_bus_cntl = REG(RADEON_BUS_CNTL), ga_bm_n = bm_n;
        ga_held = 1;
    } else if (ga_held && !ga_never)
        REG(RADEON_RBBM_STATUS) = 0x00000140u;
}

/* The R500 family's settle (radeon/r500reset.h; its sequence itself: test_r500reset): the brief form first, then the
   held one with bus mastering off */
static void test_settle_r500(void)
{
    fresh();
    ga_held = ga_never = 0;
    REG(RADEON_RBBM_STATUS) = 0x94000140u, REG(RADEON_CP_CSQ_CNTL) = 0x40000000u, REG(RADEON_CP_RB_CNTL) = 0x20Bu;
    REG(RADEON_CP_RB_WPTR) = 0x1234u;
    on_tick = ga_model;
    CHECK_EQ(rg_engine_settle(0x1002, 0x71C6, regs, bus_master), RG_SETTLE_RESET);
    CHECK(bm_n == 2 && bm_log[0] == 0 && bm_log[1] == 1);           /* (off for the held resets, then as found) */
    CHECK_EQ(rg_settle_r500_status[0], 0x94000140u);
    CHECK_EQ(rg_settle_r500_status[1], 0x00000140u);                /* (idle after the units' held reset) */
    CHECK_EQ(rg_settle_r500_status[3], 0x00000140u);
    CHECK_EQ(REG(RADEON_CP_CSQ_CNTL), RADEON_CSQ_PRIDIS_INDDIS);
    CHECK_EQ(REG(RADEON_CP_RB_WPTR), 0);                            /* (the ring's indices 0) */
    CHECK_EQ(REG(RADEON_CP_RB_CNTL), 0x20Bu | RADEON_RB_NO_UPDATE);
    CHECK_EQ(REG(RADEON_BUS_CNTL), 0);                              /* (PCIE_INDEX there: never written) */
    CHECK_EQ(REG(RADEON_RBBM_SOFT_RESET), 0);
    /* stuck through both: dead, bus mastering left off */
    fresh();
    ga_held = 0, ga_never = 1;
    REG(RADEON_RBBM_STATUS) = 0x94000140u;
    on_tick = ga_model;
    CHECK_EQ(rg_engine_settle(0x1002, 0x71C6, regs, bus_master), RG_SETTLE_DEAD);
    CHECK(bm_n == 1 && bm_log[0] == 0);
    CHECK_EQ(rg_settle_r500_status[3], 0x94000140u);
    CHECK_EQ(REG(RADEON_BUS_CNTL), 0);
    CHECK_EQ(REG(RADEON_AIC_CNTL), 0);                              /* (no AIC's GART on PCI Express: untouched) */
    on_tick = NULL;
}

/* The R300 and R400 families' settle (since branch r300reset the R500's sequence, radeon/r500reset.h, with their own
   clocks: test_r300reset): t42pro's RV350 as GLOS's kill of a windowed GLQuake left it on 2026-12-20 (RV3STAT's read:
   RBBM_STATUS 8400413f, the CP off, RB_CNTL 0804090d, RPTR 0, WPTR 1f48, the AIC's translation on with its table at
   5000h, BUS_CNTL 5133a2a0), the X550's RV370 and the X700's RV410 (84000140 after a killed run, 2026-12-01; the old
   settle left both DEAD): RESET, the GA's bit held with bus mastering off (the PCI command register; on the AGP RV350
   BUS_CNTL's MASTER_DIS too, as found after; never BUS_CNTL on the PCI Express parts, PCIE_INDEX there); DEAD with bus
   mastering left off. The AIC's translation off after any settle on the RV350 (the R100s' and R200s' too), its other
   bits and its table's base as they were; the PCI Express parts' AIC_CNTL untouched. */
static void test_settle_r300(void)
{
    static const uint16_t ids[3] = { 0x4E50, 0x5B63, 0x5E4B };
    int c;
    for (c = 0; c < 3; c++) {
        const int agp = ids[c] == 0x4E50;
        const uint32_t bus0 = agp ? 0x5133A2A0u : 0x000000A2u;  /* (BUS_CNTL; PCIE_INDEX's last index on PCIe) */
        fresh();
        ga_held = ga_never = 0, ga_bus_cntl = 0, ga_bm_n = -1;
        REG(RADEON_RBBM_STATUS) = agp ? 0x8400413Fu : 0x84000140u;
        REG(RADEON_CP_RB_CNTL) = 0x0804090Du, REG(RADEON_CP_RB_WPTR) = 0x1F48u;
        REG(RADEON_BUS_CNTL) = bus0;
        REG(RADEON_AIC_CNTL) = 0x80000001u, REG(RADEON_AIC_PT_BASE) = 0x5000u;
        on_tick = ga_model;
        CHECK_EQ(rg_engine_settle(0x1002, ids[c], regs, bus_master), RG_SETTLE_RESET);
        CHECK_EQ(ga_held, 1);
        CHECK(bm_n == 2 && bm_log[0] == 0 && bm_log[1] == 1);       /* (off for the held reset, then on) */
        CHECK_EQ(ga_bm_n, 1);                                       /* (the GA's held bit after bus mastering off) */
        CHECK_EQ(ga_bus_cntl, agp ? bus0 | RADEON_BUS_MASTER_DIS : bus0);
        CHECK_EQ(REG(RADEON_BUS_CNTL), bus0);                       /* (as found) */
        CHECK_EQ(rg_settle_r500_status[0], agp ? 0x8400413Fu : 0x84000140u);
        CHECK_EQ(rg_settle_r500_status[3], 0x00000140u);
        CHECK_EQ(REG(RADEON_CP_CSQ_CNTL), RADEON_CSQ_PRIDIS_INDDIS);
        CHECK_EQ(REG(RADEON_CP_RB_WPTR), 0);
        CHECK_EQ(REG(RADEON_RBBM_SOFT_RESET), 0);
        CHECK_EQ(REG(RADEON_AIC_CNTL), agp ? 0x80000000u : 0x80000001u);
        CHECK_EQ(REG(RADEON_AIC_PT_BASE), 0x5000u);
        /* stuck through both: dead, bus mastering left off (and BUS_CNTL's MASTER_DIS on the RV350), the AIC's
           translation off all the same */
        fresh();
        ga_held = 0, ga_never = 1;
        REG(RADEON_RBBM_STATUS) = 0x84000140u;
        REG(RADEON_BUS_CNTL) = bus0;
        REG(RADEON_AIC_CNTL) = 1u;
        on_tick = ga_model;
        CHECK_EQ(rg_engine_settle(0x1002, ids[c], regs, bus_master), RG_SETTLE_DEAD);
        CHECK(bm_n == 1 && bm_log[0] == 0);
        CHECK_EQ(rg_settle_r500_status[3], 0x84000140u);
        CHECK_EQ(REG(RADEON_BUS_CNTL), agp ? bus0 | RADEON_BUS_MASTER_DIS : bus0);
        CHECK_EQ(REG(RADEON_AIC_CNTL), agp ? 0u : 1u);
        /* idle, and drained: the AIC's translation off on the RV350 too, nothing else but the CP's quiet */
        fresh();
        REG(RADEON_RBBM_STATUS) = 64;
        REG(RADEON_AIC_CNTL) = 1u, REG(RADEON_AIC_PT_BASE) = 0x5000u;
        CHECK_EQ(rg_engine_settle(0x1002, ids[c], regs, bus_master), RG_SETTLE_IDLE);
        CHECK_EQ(REG(RADEON_AIC_CNTL), agp ? 0u : 1u);
        CHECK_EQ(REG(RADEON_AIC_PT_BASE), 0x5000u);
        CHECK_EQ(bm_n, 0);
        fresh();
        REG(RADEON_RBBM_STATUS) = 10 | RADEON_RBBM_ACTIVE;
        REG(RADEON_AIC_CNTL) = 1u;
        idle_at = clock_us + 20000, become_idle = radeon_go_idle;
        CHECK_EQ(rg_engine_settle(0x1002, ids[c], regs, bus_master), RG_SETTLE_DRAINED);
        CHECK_EQ(REG(RADEON_AIC_CNTL), agp ? 0u : 1u);
    }
    on_tick = NULL;
    /* the R100 and R200 families' AIC (their GART on PCI and AGP alike): off after the settle, whatever it found */
    fresh();
    REG(RADEON_RBBM_STATUS) = 64;
    REG(RADEON_AIC_CNTL) = 1u;
    CHECK_EQ(rg_engine_settle(0x1002, 0x5159, regs, bus_master), RG_SETTLE_IDLE);
    CHECK_EQ(REG(RADEON_AIC_CNTL), 0);
    fresh();
    REG(RADEON_RBBM_STATUS) = RADEON_RBBM_ACTIVE;
    REG(RADEON_AIC_CNTL) = 1u;
    CHECK_EQ(rg_engine_settle(0x1002, 0x5961, regs, bus_master), RG_SETTLE_DEAD);
    CHECK_EQ(REG(RADEON_AIC_CNTL), 0);
    /* ... and the X1650's (PCI Express) untouched in any outcome */
    fresh();
    REG(RADEON_RBBM_STATUS) = 64;
    REG(RADEON_AIC_CNTL) = 1u;
    CHECK_EQ(rg_engine_settle(0x1002, 0x71C6, regs, bus_master), RG_SETTLE_IDLE);
    CHECK_EQ(REG(RADEON_AIC_CNTL), 1u);
    /* rg_engine_drain writes nothing, the AIC's included */
    fresh();
    REG(RADEON_RBBM_STATUS) = 64;
    REG(RADEON_AIC_CNTL) = 1u;
    CHECK_EQ(rg_engine_drain(0x1002, 0x4E50, regs), RG_SETTLE_IDLE);
    CHECK_EQ(REG(RADEON_AIC_CNTL), 1u);
}

static void test_settle_radeon(void)
{
    uint64_t t0;
    fresh();
    REG(RADEON_RBBM_STATUS) = 64;
    REG(RADEON_CP_CSQ_CNTL) = 0x10000000u, REG(RADEON_SCRATCH_UMSK) = 0x3F, REG(RADEON_CP_RB_CNTL) = 0x10;
    CHECK_EQ(rg_engine_settle(0x1002, 0x5159, regs, bus_master), RG_SETTLE_IDLE);
    CHECK(REG(RADEON_CP_CSQ_CNTL) == RADEON_CSQ_PRIDIS_INDDIS && REG(RADEON_SCRATCH_UMSK) == 0);
    CHECK_EQ(REG(RADEON_CP_RB_CNTL), 0x10 | RADEON_RB_NO_UPDATE);
    /* the engine idle between packets with dwords given still in the ring (the CP on, its read index behind the write
       index: athlon64's ring, RB_CNTL 0804090d, 16384 dwords): not idle until the CP has fetched them, then stopped (a
       live ring never stopped, 2026-12-19) */
    fresh();
    REG(RADEON_RBBM_STATUS) = 64;
    REG(RADEON_CP_CSQ_CNTL) = 0x80000000u, REG(RADEON_CP_RB_CNTL) = 0x0804090Du;
    REG(RADEON_CP_RB_WPTR) = 0x1200u, REG(RADEON_CP_RB_RPTR) = 0x1100u;
    idle_at = clock_us + 10000, become_idle = radeon_ring_fetched;
    CHECK_EQ(rg_engine_settle(0x1002, 0x71C6, regs, bus_master), RG_SETTLE_DRAINED);
    CHECK_EQ(REG(RADEON_CP_RB_RPTR), 0x1200u);
    CHECK_EQ(REG(RADEON_CP_CSQ_CNTL), RADEON_CSQ_PRIDIS_INDDIS);
    CHECK_EQ(bm_n, 0);
    /* ... the indices compared within the ring's size (the read index's bits above it the chip's own): fetched */
    fresh();
    REG(RADEON_RBBM_STATUS) = 64;
    REG(RADEON_CP_CSQ_CNTL) = 0x80000000u, REG(RADEON_CP_RB_CNTL) = 0x0804090Du;
    REG(RADEON_CP_RB_WPTR) = 0x1200u, REG(RADEON_CP_RB_RPTR) = 0x5200u;
    CHECK_EQ(rg_engine_settle(0x1002, 0x71C6, regs, bus_master), RG_SETTLE_IDLE);
    /* ... and rg_engine_drain waits for the ring too, its CP kept on */
    fresh();
    REG(RADEON_RBBM_STATUS) = 64;
    REG(RADEON_CP_CSQ_CNTL) = 0x80000000u, REG(RADEON_CP_RB_CNTL) = 0x0804090Du;
    REG(RADEON_CP_RB_WPTR) = 0x40u, REG(RADEON_CP_RB_RPTR) = 0x3FC0u;
    idle_at = clock_us + 5000, become_idle = radeon_ring_fetched;
    CHECK_EQ(rg_engine_drain(0x1002, 0x71C6, regs), RG_SETTLE_DRAINED);
    CHECK_EQ(REG(RADEON_CP_CSQ_CNTL), 0x80000000u);
    /* busy (the CP left running), done in 20 ms: drained, then its CP stopped */
    fresh();
    REG(RADEON_RBBM_STATUS) = 10 | RADEON_RBBM_ACTIVE, REG(RADEON_CP_CSQ_CNTL) = 0x10000000u;
    idle_at = clock_us + 20000, become_idle = radeon_go_idle;
    CHECK_EQ(rg_engine_settle(0x1002, 0x5961, regs, bus_master), RG_SETTLE_DRAINED);
    CHECK_EQ(REG(RADEON_CP_CSQ_CNTL), RADEON_CSQ_PRIDIS_INDDIS);
    /* never idle in the wait: the brief reset, then idle */
    fresh();
    REG(RADEON_RBBM_STATUS) = 10 | RADEON_RBBM_ACTIVE, REG(RADEON_HOST_PATH_CNTL) = 0x1234;
    idle_at = clock_us + 150000, become_idle = radeon_go_idle;
    CHECK_EQ(rg_engine_settle(0x1002, 0x5157, regs, bus_master), RG_SETTLE_RESET);
    CHECK_EQ(REG(RADEON_HOST_PATH_CNTL), 0x1234);                     /* (its HDP reset pulsed, put back) */
    CHECK_EQ(bm_n, 0);
    /* stuck through the brief reset; the hard one brings the FIFO's room back: bus mastering off, then on */
    fresh();
    REG(RADEON_RBBM_STATUS) = RADEON_RBBM_ACTIVE;
    t0 = clock_us;
    idle_at = t0 + 300000, become_idle = radeon_room_back;
    CHECK_EQ(rg_engine_settle(0x1002, 0x5159, regs, bus_master), RG_SETTLE_RESET);
    CHECK(bm_n == 2 && bm_log[0] == 0 && bm_log[1] == 1);
    CHECK_EQ(REG(RADEON_BUS_CNTL) & RADEON_BUS_MASTER_DIS, 0);
    /* stuck for good: dead, bus mastering left off (BUS_CNTL on the R100s; the PCI command register on any) */
    fresh();
    REG(RADEON_RBBM_STATUS) = RADEON_RBBM_ACTIVE;
    CHECK_EQ(rg_engine_settle(0x1002, 0x5159, regs, bus_master), RG_SETTLE_DEAD);
    CHECK(bm_n == 1 && bm_log[0] == 0);
    CHECK(REG(RADEON_BUS_CNTL) & RADEON_BUS_MASTER_DIS);
    fresh();
    REG(RADEON_RBBM_STATUS) = RADEON_RBBM_ACTIVE;
    CHECK_EQ(rg_engine_settle(0x1002, 0x71C6, regs, NULL), RG_SETTLE_DEAD);
    CHECK_EQ(REG(RADEON_BUS_CNTL), 0);                                 /* (not on the R300 family: PCI Express) */
    test_settle_r500();
    test_settle_r300();
}

static void r128_go_idle(void) { REG(R128_GUI_STAT) = 64; }

/* rg_engine_drain: a Radeon's queue waited for, nothing written (its CP kept); others UNKNOWN */
static void radeon_go_idle(void);
static void test_drain_radeon(void)
{
    fresh();
    REG(RADEON_RBBM_STATUS) = 64u;                                  /* (room, not active) */
    REG(RADEON_CP_CSQ_CNTL) = 0x80000000u;                          /* (a CP that must stay on) */
    CHECK_EQ(rg_engine_drain(0x1002, 0x4E50, regs), RG_SETTLE_IDLE);
    CHECK(REG(RADEON_CP_CSQ_CNTL) == 0x80000000u);
    REG(RADEON_RBBM_STATUS) = 64u | RADEON_RBBM_ACTIVE;
    idle_at = clock_us + 5000, become_idle = radeon_go_idle;
    CHECK_EQ(rg_engine_drain(0x1002, 0x71C6, regs), RG_SETTLE_DRAINED);
    CHECK(REG(RADEON_CP_CSQ_CNTL) == 0x80000000u && REG(RADEON_SCRATCH_UMSK) == 0);
    fresh();
    REG(RADEON_RBBM_STATUS) = 64u | RADEON_RBBM_ACTIVE;
    REG(RADEON_CP_CSQ_CNTL) = 0x80000000u;
    CHECK_EQ(rg_engine_drain(0x1002, 0x5961, regs), RG_SETTLE_DEAD);
    CHECK(REG(RADEON_CP_CSQ_CNTL) == 0x80000000u);                  /* (still nothing written) */
    fresh();                                                        /* the Rage 128: GUI_STAT and the CCE's PM4_STAT */
    REG(R128_GUI_STAT) = 64, REG(R128_PM4_MICRO_CNTL) = 1;
    CHECK_EQ(rg_engine_drain(0x1002, 0x5046, regs), RG_SETTLE_IDLE);
    CHECK(REG(R128_PM4_MICRO_CNTL) == 1);                           /* (the CCE kept) */
    REG(R128_PM4_STAT) = R128_PM4_BUSY;
    CHECK_EQ(rg_engine_drain(0x1002, 0x5046, regs), RG_SETTLE_DEAD);
    CHECK(REG(R128_PM4_MICRO_CNTL) == 1 && REG(R128_PM4_STAT) == R128_PM4_BUSY);
    CHECK_EQ(rg_engine_drain(0x10DE, 0x0391, NULL), RG_SETTLE_UNKNOWN);   /* (NV: test_settle_nv) */
    CHECK_EQ(rg_engine_drain(0x1002, 0x4E50, NULL), RG_SETTLE_UNKNOWN);
}

static void test_settle_r128(void)
{
    fresh();
    REG(R128_GUI_STAT) = 64, REG(R128_PM4_MICRO_CNTL) = 1, REG(R128_PM4_BUFFER_CNTL) = 0x80000000u;
    CHECK_EQ(rg_engine_settle(0x1002, 0x5046, regs, bus_master), RG_SETTLE_IDLE);
    CHECK(REG(R128_PM4_MICRO_CNTL) == 0 && REG(R128_PM4_BUFFER_CNTL) == (R128_PM4_NONPM4 | R128_PM4_BUFFER_CNTL_NOUPDATE));
    fresh();
    REG(R128_GUI_STAT) = R128_GUI_ACTIVE | 64, REG(R128_GEN_RESET_CNTL) = 0x40;
    idle_at = clock_us + 150000, become_idle = r128_go_idle;
    CHECK_EQ(rg_engine_settle(0x1002, 0x5245, regs, bus_master), RG_SETTLE_RESET);
    CHECK(bm_n == 2 && bm_log[0] == 0 && bm_log[1] == 1);
    CHECK_EQ(REG(R128_GEN_RESET_CNTL), 0x40);
    fresh();
    REG(R128_GUI_STAT) = R128_GUI_ACTIVE;
    CHECK_EQ(rg_engine_settle(0x1002, 0x5046, regs, NULL), RG_SETTLE_DEAD);
}

static void test_settle_savage(void)
{
    fresh();
    memset(cr, 0, sizeof cr);
    cr[0x66] = 0x01;
    REG(SAVAGE_BCI_CNTL) = 0xFFFF, REG(SAVAGE_SHADOW_ADDR) = 0x12345679, REG(SAVAGE_FIFO_CONTROL) = 0x77;
    REG(SAVAGE_ALT_STATUS_WORD0) = 0x00800000u;                        /* (the queue empty, the engine idle) */
    CHECK_EQ(rg_engine_settle(0x5333, 0x8A22, regs, bus_master), RG_SETTLE_RESET);
    CHECK(REG(SAVAGE_BCI_CNTL) == 0x3FF0 && REG(SAVAGE_SHADOW_ADDR) == 0 && REG(SAVAGE_FIFO_CONTROL) == 0x77);
    CHECK(cr[0x66] == 0x01 && cr[0x38] == SAVAGE_KEY_CR38 && cr[0x39] == SAVAGE_KEY_CR39 && sr[0x08] == SAVAGE_KEY_SR08);
    CHECK(bm_n == 2 && bm_log[0] == 0 && bm_log[1] == 1);
    CHECK(REG(SAVAGE_MONO_PAT_0) == 0xFFFFFFFFu);
    fresh();
    REG(SAVAGE_ALT_STATUS_WORD0) = 0x00000020u;
    CHECK_EQ(rg_engine_settle(0x5333, 0x8A22, regs, NULL), RG_SETTLE_DEAD);
    CHECK_EQ(rg_engine_settle(0x5333, 0x5631, regs, NULL), RG_SETTLE_UNKNOWN);    /* (the first ViRGE: not the layer's) */
}

/* The ViRGE/DX and the Trio3D: idle, drained, CR66's reset (the engine idle once its bit 1 has been pulsed), dead */
#define VIRGE_ST_IDLE (VIRGE_STAT_IDLE | (uint32_t)VIRGE_FIFO_SLOTS << VIRGE_STAT_FIFO_SHIFT)
static void virge_go_idle(void) { REG(VIRGE_SUBSYS_STAT) = VIRGE_ST_IDLE; }
static int virge_pulsed;
static void virge_watch(void)
{
    if (cr[0x66] & 0x02)
        virge_pulsed = 1;
    else if (virge_pulsed == 1)
        virge_pulsed = 2, virge_go_idle();          /* (idle once the bit is back down) */
}
static void test_settle_virge(void)
{
    fresh();
    memset(cr, 0, sizeof cr);
    REG(VIRGE_SUBSYS_STAT) = VIRGE_ST_IDLE;
    CHECK_EQ(rg_engine_settle(0x5333, 0x8A01, regs, bus_master), RG_SETTLE_IDLE);
    REG(VIRGE_SUBSYS_STAT) = VIRGE_STAT_IDLE | 3u << VIRGE_STAT_FIFO_SHIFT;   /* (idle, its FIFO not yet empty) */
    idle_at = clock_us + 5000, become_idle = virge_go_idle;
    CHECK_EQ(rg_engine_settle(0x5333, 0x8904, regs, bus_master), RG_SETTLE_DRAINED);
    CHECK(cr[0x66] == 0 && bm_n == 0);
    fresh();
    cr[0x66] = 0x01;
    virge_pulsed = 0, on_tick = virge_watch;
    REG(VIRGE_SUBSYS_STAT) = 0x1000u;               /* (busy, FIFO full) */
    REG(VIRGE_BLT_SRC_BASE) = 0x1234, REG(VIRGE_BLT_DEST_BASE) = 0x5678, REG(VIRGE_BLT_MONO_PAT0) = 0;
    CHECK_EQ(rg_engine_settle(0x5333, 0x8A01, regs, bus_master), RG_SETTLE_RESET);
    CHECK(virge_pulsed == 2 && cr[0x66] == 0x01 && cr[0x38] == 0x48 && cr[0x39] == 0xA5 && bm_n == 0);
    CHECK(REG(VIRGE_BLT_SRC_BASE) == 0 && REG(VIRGE_BLT_DEST_BASE) == 0);
    CHECK(REG(VIRGE_BLT_MONO_PAT0) == 0xFFFFFFFFu && REG(VIRGE_BLT_MONO_PAT1) == 0xFFFFFFFFu);
    fresh();
    cr[0x66] = 0x01;
    REG(VIRGE_SUBSYS_STAT) = 0x1000u;
    REG(VIRGE_BLT_SRC_BASE) = 0x1234;
    CHECK_EQ(rg_engine_settle(0x5333, 0x8A01, regs, NULL), RG_SETTLE_DEAD);
    CHECK(cr[0x66] == 0x01 && REG(VIRGE_BLT_SRC_BASE) == 0x1234);   /* (nothing more written to a dead engine) */
}

/* The Permedia 2 (3dlabs/regs_pm2.h's region 0). The model's soft reset: a written ResetStatus (a marker, bit 0, kept
   there so the write of 0 shows; bit 31 too while a reset that never ends runs), the display's registers to the
   chip's own values (bench E: VClkCtl 0, ChipConfig 26h, the timing generator and apertures 0, BypassWriteMask
   undefined), then what the scenario says the engine does. */
#define P2_RESET  PM2_R0_RESET_STATUS
#define P2_SPACE  PM2_R0_IN_FIFO_SPACE
#define P2_DMA    PM2_R0_DMA_COUNT
#define P2_DISCON PM2_R0_FIFO_DISCON
#define P2_VTG(i) (PM2_R0_SCREEN_BASE + 8u * (i))   /* (11: VideoControl) */
static int p2_resets, p2_reset_helps;   /* resets seen; from which one (1, 2) the engine comes back, 0 never */
static int p2_reset_hangs;              /* the first resets whose ResetStatus bit 31 never clears */
static uint32_t p2_dma_after;           /* DMACount after a reset that helps */

/* (FIFODiscon's bit 31 the processor's state, bit 0 a control bit the engine leaves alone) */
static void p2_idle(void) { REG(P2_DMA) = 0, REG(P2_SPACE) = 258, REG(P2_DISCON) &= ~0x80000000u; }
static void p2_busy(uint32_t dma) { REG(P2_DMA) = dma, REG(P2_SPACE) = 0, REG(P2_DISCON) |= 0x80000000u; }

/* (a program's mode: what the settle's reset is to keep) */
static void p2_program_display(void)
{
    unsigned i;
    REG(PM2_R0_VCLK_CTL) = 0x42u, REG(PM2_R0_CHIP_CONFIG) = 0x04u, REG(PM2_R0_APERTURE_ONE) = 0x10u;
    REG(PM2_R0_APERTURE_TWO) = 0x0u, REG(P2_DISCON) |= 1u;
    for (i = 0; i < 12u; i++)
        REG(P2_VTG(i)) = 0x100u + i;
}
static int p2_program_display_kept(void)
{
    unsigned i;
    if (REG(PM2_R0_VCLK_CTL) != 0x42u || REG(PM2_R0_CHIP_CONFIG) != 0x04u || REG(PM2_R0_APERTURE_ONE) != 0x10u
        || REG(PM2_R0_APERTURE_TWO) != 0x0u || (REG(P2_DISCON) & 0x80000001u) != 1u
        || REG(PM2_R0_BYPASS_MASK) != 0xFFFFFFFFu)
        return 0;
    for (i = 0; i < 12u; i++)
        if (REG(P2_VTG(i)) != 0x100u + i)
            return 0;
    return 1;
}

static void p2_watch(void)
{
    unsigned i;
    if (REG(P2_RESET) & 1u)
        return;
    p2_resets++;
    REG(P2_RESET) = p2_resets <= p2_reset_hangs ? 0x80000001u : 1u;
    REG(PM2_R0_VCLK_CTL) = 0, REG(PM2_R0_CHIP_CONFIG) = 0x26u, REG(P2_DISCON) &= ~1u;
    REG(PM2_R0_APERTURE_ONE) = REG(PM2_R0_APERTURE_TWO) = 0, REG(PM2_R0_BYPASS_MASK) = 0x69adf30eu;
    for (i = 0; i < 12u; i++)
        REG(P2_VTG(i)) = 0;
    if (p2_reset_helps && p2_resets >= p2_reset_helps) {
        p2_idle();
        REG(P2_DMA) = p2_dma_after;
        if (p2_dma_after)                       /* (the held transfer finishes into the processor afresh) */
            idle_at = clock_us + 1000, become_idle = p2_idle;
    }
}

static void p2_fresh(int helps, uint32_t dma_after)
{
    fresh();
    REG(P2_RESET) = 1u;
    p2_resets = 0, p2_reset_helps = helps, p2_reset_hangs = 0, p2_dma_after = dma_after;
    on_tick = p2_watch;
}

/* The output FIFO (region 0 + 0x2000) as the chip gives it: its page kept unreadable while a case watches, each read
   of it let through (the page readable for that one instruction: the trap flag) and counted, OutFIFOWords one less
   after it. regs is page-aligned (unit_main's mmap). */
static int p2_out_reads;
static volatile uint8_t *p2_out_page(void) { return (volatile uint8_t *)regs + PM2_R0_OUT_FIFO; }
static void p2_out_segv(int sig, siginfo_t *si, void *ctx)
{
    ucontext_t *uc = ctx;
    const volatile uint8_t *a = si->si_addr;
    (void)sig;
    if (a < p2_out_page() || a >= p2_out_page() + 4096) {
        signal(SIGSEGV, SIG_DFL);               /* (not the watched page: the fault as it would be) */
        return;
    }
    mprotect((void *)p2_out_page(), 4096, PROT_READ | PROT_WRITE);
    uc->uc_mcontext.gregs[REG_EFL] |= 0x100;
}
static void p2_out_trap(int sig, siginfo_t *si, void *ctx)
{
    ucontext_t *uc = ctx;
    (void)sig, (void)si;
    uc->uc_mcontext.gregs[REG_EFL] &= ~0x100;
    mprotect((void *)p2_out_page(), 4096, PROT_NONE);
    p2_out_reads++;
    if (REG(PM2_R0_OUT_FIFO_WORDS))
        REG(PM2_R0_OUT_FIFO_WORDS)--;
}
static void p2_out_watch(uint32_t words)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_flags = SA_SIGINFO;
    sa.sa_sigaction = p2_out_segv;
    sigaction(SIGSEGV, &sa, NULL);
    sa.sa_sigaction = p2_out_trap;
    sigaction(SIGTRAP, &sa, NULL);
    REG(PM2_R0_OUT_FIFO_WORDS) = words;
    p2_out_reads = 0;
    rg_settle_pm2_out = 12345u;
    mprotect((void *)p2_out_page(), 4096, PROT_NONE);
}
static void p2_out_unwatch(void)
{
    mprotect((void *)p2_out_page(), 4096, PROT_READ | PROT_WRITE);
    signal(SIGSEGV, SIG_DFL);
    signal(SIGTRAP, SIG_DFL);
}

static void test_settle_pm2_out(void)
{
    /* idle, a killed program's Sync tag in the output FIFO (bench E, 2026-12-29: OutFIFOWords 1 after the kill): read
       out, the count said */
    p2_fresh(0, 0);
    p2_idle();
    p2_out_watch(1);
    CHECK_EQ(rg_engine_settle(0x104C, 0x3D07, regs, bus_master), RG_SETTLE_IDLE);
    p2_out_unwatch();
    CHECK_EQ(p2_out_reads, 1);
    CHECK_EQ(REG(PM2_R0_OUT_FIFO_WORDS), 0u);
    CHECK_EQ(rg_settle_pm2_out, 1u);
    /* idle, nothing there: the count read alone */
    p2_fresh(0, 0);
    p2_idle();
    p2_out_watch(0);
    CHECK_EQ(rg_engine_settle(0x104C, 0x3D07, regs, bus_master), RG_SETTLE_IDLE);
    p2_out_unwatch();
    CHECK_EQ(p2_out_reads, 0);
    CHECK_EQ(rg_settle_pm2_out, 0u);
    /* drained: read out once the transfer finished */
    p2_fresh(0, 0);
    p2_busy(4000);
    idle_at = clock_us + 2000, become_idle = p2_idle;
    p2_out_watch(2);
    CHECK_EQ(rg_engine_settle(0x3D3D, 0x0007, regs, bus_master), RG_SETTLE_DRAINED);
    p2_out_unwatch();
    CHECK_EQ(p2_out_reads, 2);
    CHECK_EQ(rg_settle_pm2_out, 2u);
    /* reset: read out after it */
    p2_fresh(1, 0);
    p2_busy(500);
    p2_out_watch(1);
    CHECK_EQ(rg_engine_settle(0x104C, 0x3D07, regs, bus_master), RG_SETTLE_RESET);
    p2_out_unwatch();
    CHECK_EQ(p2_out_reads, 1);
    CHECK_EQ(rg_settle_pm2_out, 1u);
    /* dead: nothing read (an engine that never went idle may still give words) */
    p2_fresh(0, 0);
    p2_busy(800);
    p2_out_watch(1);
    CHECK_EQ(rg_engine_settle(0x104C, 0x3D07, regs, bus_master), RG_SETTLE_DEAD);
    p2_out_unwatch();
    CHECK_EQ(p2_out_reads, 0);
    CHECK_EQ(REG(PM2_R0_OUT_FIFO_WORDS), 1u);
    CHECK_EQ(rg_settle_pm2_out, 0u);
    on_tick = NULL;
}

static void test_settle_pm2(void)
{
    /* idle: no words left, the FIFO empty (258), the processor not active */
    p2_fresh(0, 0);
    p2_idle();
    CHECK_EQ(rg_engine_settle(0x104C, 0x3D07, regs, bus_master), RG_SETTLE_IDLE);
    CHECK(p2_resets == 0 && bm_n == 0);
    /* drained: a killed program's transfer finishes within the wait */
    p2_fresh(0, 0);
    p2_busy(4000);
    idle_at = clock_us + 2000, become_idle = p2_idle;
    CHECK_EQ(rg_engine_settle(0x3D3D, 0x0007, regs, bus_master), RG_SETTLE_DRAINED);
    CHECK(p2_resets == 0 && bm_n == 0);
    /* stuck: the soft reset with bus mastering on, the held transfer finishing into the reset processor; the
       program's display kept across it */
    p2_fresh(1, 500);
    p2_busy(500);
    p2_program_display();
    CHECK_EQ(rg_engine_settle(0x104C, 0x3D07, regs, bus_master), RG_SETTLE_RESET);
    CHECK(p2_resets == 1 && bm_n == 0);
    CHECK(REG(P2_DMA) == 0);
    CHECK(p2_program_display_kept());
    /* stuck after the first reset: bus mastering off, the second reset, then back on as found */
    p2_fresh(2, 0);
    p2_busy(800);
    p2_program_display();
    CHECK_EQ(rg_engine_settle(0x3D3D, 0x0009, regs, bus_master), RG_SETTLE_RESET);
    CHECK(p2_resets == 2 && bm_n == 2 && bm_log[0] == 0 && bm_log[1] == 1);
    CHECK(p2_program_display_kept());
    /* dead: no reset helps, a transfer still counted: bus mastering left off */
    p2_fresh(0, 0);
    p2_busy(800);
    CHECK_EQ(rg_engine_settle(0x104C, 0x3D07, regs, bus_master), RG_SETTLE_DEAD);
    CHECK(p2_resets == 2 && bm_n == 1 && bm_log[0] == 0);
    CHECK(REG(P2_DMA) == 800);              /* (never written while not zero: TI's "undefined action") */
    /* the first reset never ends (nothing written back after it), bus mastering off, the second brings it back: the
       display as read before the first */
    p2_fresh(2, 0);
    p2_reset_hangs = 1;
    p2_busy(800);
    p2_program_display();
    CHECK_EQ(rg_engine_settle(0x104C, 0x3D07, regs, bus_master), RG_SETTLE_RESET);
    CHECK(p2_resets == 2 && bm_n == 2 && bm_log[0] == 0 && bm_log[1] == 1);
    CHECK(p2_program_display_kept());
    /* no reset ever ends: nothing written back (the chip's own values stay), DEAD */
    p2_fresh(0, 0);
    p2_reset_hangs = 2;
    p2_busy(800);
    p2_program_display();
    CHECK_EQ(rg_engine_settle(0x104C, 0x3D07, regs, bus_master), RG_SETTLE_DEAD);
    CHECK(p2_resets == 2 && bm_n == 1 && bm_log[0] == 0);
    CHECK(REG(PM2_R0_VCLK_CTL) == 0 && REG(PM2_R0_CHIP_CONFIG) == 0x26u && REG(PM2_R0_BYPASS_MASK) == 0x69adf30eu);
    /* not these */
    CHECK_EQ(rg_engine_settle(0x104C, 0x3D04, regs, NULL), RG_SETTLE_UNKNOWN);
    CHECK_EQ(rg_engine_settle(0x3D3D, 0x0008, regs, NULL), RG_SETTLE_UNKNOWN);
    on_tick = NULL;
}

/* The fake Matrox: STATUS's endprdmasts (bit 17) set while no DMA runs, as on the chip; the reset stops the DMA and the
   engine (or not: reset_status), and is seen with the WARPs' state as it found them. */
#define ENDPRDMA (1u << 17)
static uint32_t reset_status = ENDPRDMA, reset_saw_wiaddr2, reset_saw_wiaddr;
void engine_reset(void)
{
    resets++;
    reset_saw_wiaddr2 = REG(MGAREG_WIADDRNB2), reset_saw_wiaddr = REG(MGAREG_WIADDRNB);
    REG(MGAREG_STATUS) = reset_status;
}

static void mga_go_idle(void) { REG(MGAREG_STATUS) = ENDPRDMA; }
static void mga_ring_ends(void) { REG(MGAREG_STATUS) = ENDPRDMA, REG(MGAREG_PRIMADDRESS) = REG(MGAREG_PRIMEND); }
static void mga_ring_meets(void) { REG(MGAREG_PRIMADDRESS) = REG(MGAREG_PRIMEND); }

/* (the WARPs running, their code fetched from memory: what a program on the WARP path leaves) */
static void mga_warps_running(void)
{
    REG(MGAREG_WIADDRNB2) = 0x00004003u, REG(MGAREG_WIADDRNB) = 0x00004003u, REG(MGAREG_WMISC) = 0x0Bu;
}

/* (a Matrox settle in the hook's place: what settle.c asks it) */
static volatile void *fake_settle_mmio;
static int fake_settle_family, fake_settle_calls;
static int fake_settle_hook(volatile void *mmio, int family)
{
    fake_settle_mmio = mmio, fake_settle_family = family, fake_settle_calls++;
    return RG_SETTLE_DRAINED;
}

/* The hook (settle_mga.c's settle apart, for GLOS's Matrox module): none, a fake one, the install; then the settle */
static void test_settle_mga(void)
{
    fresh();
    mga_mmio = (volatile uint8_t *)regs;
    /* no Matrox driver (rg_settle_mga_hook NULL, as in GLOS's kernel before its Matrox module's load): UNKNOWN with
       nothing written, whatever the engine's state (here a ring that never ends, which the driver would reset) */
    CHECK(rg_settle_mga_hook == NULL);
    mga_warps_running();
    REG(MGAREG_STATUS) = 0, REG(MGAREG_PRIMADDRESS) = 0x00101000u, REG(MGAREG_PRIMEND) = 0x00102000u;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs, NULL), RG_SETTLE_UNKNOWN);
    CHECK_EQ(rg_engine_settle(0x102B, 0x0521, regs, NULL), RG_SETTLE_UNKNOWN);
    CHECK_EQ(rg_engine_settle(0x102B, 0x1001, regs, NULL), RG_SETTLE_UNKNOWN);
    CHECK_EQ(resets, 0);
    CHECK_EQ(REG(MGAREG_WIADDRNB2), 0x00004003u);
    CHECK_EQ(REG(MGAREG_WIADDRNB), 0x00004003u);
    CHECK_EQ(REG(MGAREG_WMISC), 0x0Bu);
    CHECK_EQ(REG(MGAREG_STATUS), 0);
    CHECK_EQ(REG(MGAREG_PRIMADDRESS), 0x00101000u);
    /* a hook: asked with the registers as the caller gave them and the card's family, for the families the HAL
       settles alone */
    rg_settle_mga_hook = fake_settle_hook;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs, NULL), RG_SETTLE_DRAINED);
    CHECK(fake_settle_mmio == regs && fake_settle_family == MGA_FAMILY_G400 && fake_settle_calls == 1);
    CHECK_EQ(rg_engine_settle(0x102B, 0x0521, regs + 1, NULL), RG_SETTLE_DRAINED);
    CHECK(fake_settle_mmio == regs + 1 && fake_settle_family == MGA_FAMILY_G200 && fake_settle_calls == 2);
    CHECK_EQ(rg_engine_settle(0x102B, 0x1000, regs, NULL), RG_SETTLE_DRAINED);
    CHECK(fake_settle_family == MGA_FAMILY_G100 && fake_settle_calls == 3);
    CHECK_EQ(rg_engine_settle(0x102B, 0x2527, regs, NULL), RG_SETTLE_DRAINED);
    CHECK(fake_settle_family == MGA_FAMILY_G400 && fake_settle_calls == 4);
    CHECK_EQ(rg_engine_settle(0x102B, 0x0534, regs, NULL), RG_SETTLE_UNKNOWN);   /* (the G200e: never asked) */
    CHECK_EQ(rg_engine_settle(0x102B, 0x1234, regs, NULL), RG_SETTLE_UNKNOWN);   /* (no chip of the HAL's) */
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, NULL, NULL), RG_SETTLE_UNKNOWN);   /* (no registers) */
    CHECK_EQ(fake_settle_calls, 4);
    CHECK_EQ(resets, 0);
    /* the Matrox module's install: settle_mga.c's settle, as before the split */
    rg_settle_mga_install();
    CHECK(rg_settle_mga_hook == rg_settle_mga);
    fresh();
    mga_mmio = (volatile uint8_t *)regs;
    REG(MGAREG_FIFOSTATUS) = 1u << 9;
    REG(MGAREG_STATUS) = ENDPRDMA;
    /* idle: the WARPs suspended (bypassing the FIFO), nothing reset */
    mga_warps_running();
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs, NULL), RG_SETTLE_IDLE);
    CHECK_EQ(REG(MGAREG_WIADDRNB2), WMODE_SUSPEND);
    CHECK_EQ(REG(MGAREG_WMISC), 0x0Bu);         /* (no reset: their set-up kept) */
    CHECK_EQ(resets, 0);
    /* the drawing engine busy, then done */
    REG(MGAREG_STATUS) = ENDPRDMA | STATUS_DWGENGSTS;
    idle_at = clock_us + 1000, become_idle = mga_go_idle;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs, NULL), RG_SETTLE_DRAINED);
    /* the ring still running (endprdmasts clear, PRIMADDRESS short of PRIMEND) with the engine idle: waited for */
    mga_warps_running();
    REG(MGAREG_STATUS) = 0, REG(MGAREG_PRIMADDRESS) = 0x00101000u, REG(MGAREG_PRIMEND) = 0x00102000u;
    idle_at = clock_us + 5000, become_idle = mga_ring_ends;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs, NULL), RG_SETTLE_DRAINED);
    CHECK(idle_at == ~0ull);                    /* (it waited until the ring ended) */
    CHECK_EQ(REG(MGAREG_WIADDRNB2), WMODE_SUSPEND);
    CHECK_EQ(resets, 0);
    /* endprdmasts set just after a kick moved PRIMEND on: not ended until PRIMADDRESS gets there (warp.c's dma_wait) */
    REG(MGAREG_STATUS) = ENDPRDMA, REG(MGAREG_PRIMADDRESS) = 0x00102000u, REG(MGAREG_PRIMEND) = 0x00102040u | 1u;
    idle_at = clock_us + 3000, become_idle = mga_ring_meets;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs, NULL), RG_SETTLE_DRAINED);
    CHECK_EQ(resets, 0);
    /* PRIMEND's flag bits aside, the ends meeting is idle */
    REG(MGAREG_PRIMADDRESS) = 0x00102040u, REG(MGAREG_PRIMEND) = 0x00102040u | 2u;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs, NULL), RG_SETTLE_IDLE);
    /* a ring that never ends: the WARPs suspended BEFORE the reset, the code fetch from memory off after it */
    mga_warps_running();
    REG(MGAREG_STATUS) = 0, REG(MGAREG_PRIMADDRESS) = 0x00101000u, REG(MGAREG_PRIMEND) = 0x00102000u;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs, NULL), RG_SETTLE_RESET);
    CHECK_EQ(resets, 1);
    CHECK_EQ(reset_saw_wiaddr2, WMODE_SUSPEND);
    CHECK_EQ(REG(MGAREG_WMISC), 0);
    /* (the reset stops the DMA without the ring's ends meeting: endprdmasts and the engine's test after it) */
    /* the G200: its WARP's own register */
    mga_warps_running();
    REG(MGAREG_STATUS) = ENDPRDMA | STATUS_DWGENGSTS;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0521, regs, NULL), RG_SETTLE_RESET);
    CHECK_EQ(resets, 2);
    CHECK_EQ(reset_saw_wiaddr, WMODE_SUSPEND);
    CHECK_EQ(reset_saw_wiaddr2, 0x00004003u);   /* (the G400's register left alone) */
    /* still busy after the reset: dead */
    reset_status = ENDPRDMA | STATUS_DWGENGSTS;
    REG(MGAREG_STATUS) = ENDPRDMA | STATUS_DWGENGSTS;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs, NULL), RG_SETTLE_DEAD);
    CHECK_EQ(resets, 3);
    reset_status = ENDPRDMA;
    /* the G100: no DMA or WARP looked at (endprdmasts clear, the ring's ends apart: idle by engine_sync's test) */
    mga_warps_running();
    REG(MGAREG_STATUS) = 0, REG(MGAREG_PRIMADDRESS) = 0x1000u, REG(MGAREG_PRIMEND) = 0x2000u;
    CHECK_EQ(rg_engine_settle(0x102B, 0x1001, regs, NULL), RG_SETTLE_IDLE);
    CHECK_EQ(REG(MGAREG_WIADDRNB), 0x00004003u);
    CHECK_EQ(REG(MGAREG_WIADDRNB2), 0x00004003u);
    REG(MGAREG_STATUS) = STATUS_DWGENGSTS;
    reset_status = 0;
    CHECK_EQ(rg_engine_settle(0x102B, 0x1001, regs, NULL), RG_SETTLE_RESET);
    CHECK_EQ(REG(MGAREG_WMISC), 0x0Bu);         /* (no WARP: WMISC left alone) */
    CHECK_EQ(resets, 4);
    reset_status = ENDPRDMA;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0534, regs, NULL), RG_SETTLE_UNKNOWN);   /* (the G200e: not settled here) */
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs + 1, NULL), RG_SETTLE_UNKNOWN);   /* (not the HAL's registers) */
    mga_mmio = NULL;
    CHECK_EQ(rg_engine_settle(0x102B, 0x0525, regs, NULL), RG_SETTLE_UNKNOWN);   /* (no HAL mapping) */
    CHECK_EQ(rg_settle_mga(regs, MGA_FAMILY_G400), RG_SETTLE_UNKNOWN);
    CHECK_EQ(rg_engine_settle(0x9999, 0x0001, regs, NULL), RG_SETTLE_UNKNOWN);
    CHECK_EQ(rg_engine_settle(0x10DE, 0x0028, NULL, NULL), RG_SETTLE_UNKNOWN);
}

/* ---- The SiS 6326 (BAR 1's registers). The model: 82AA reads the engine's state (sis_state: 8030h idle with its
   queue empty, 4000h busy with it not empty, C000h busy with it empty); a command word written there is seen at the
   next clock read or wait (the settle waits a moment after each step) and the state put back; 8284 D31 is read only,
   set while sis_d31 says; the scenario says what brings the engine back (sis_fix_by: 4 an enhanced colour expansion,
   the P3's 2026-12-11; 8 the sequencer's synchronous reset; 0 nothing). */
#define S_CMD (*(volatile uint16_t *)((volatile uint8_t *)regs + SIS_2D_CMD))
#define S_IDLE 0x8030u
static uint16_t sis_state;
static int sis_d31, sis_fix_by, sis_cmds, sis_ece_cmds, sis_sr00_low;
static void sis_watch(void)
{
    const uint16_t v = S_CMD;
    if (v != sis_state) {                       /* (a command word written) */
        sis_cmds++;
        if (v & SIS_CMD_ECE) {
            sis_ece_cmds++;
            if (sis_fix_by == 4)
                sis_d31 = 0, sis_state = S_IDLE;
        }
        S_CMD = sis_state;
    }
    if (!(sr[0x00] & 0x02)) {
        sis_sr00_low = 1;
        if (sis_fix_by == 8)
            sis_state = S_IDLE, sis_d31 = 0;
        S_CMD = sis_state;
    }
    REG(SIS_2D_DST) = (REG(SIS_2D_DST) & 0x7FFFFFFFu) | (sis_d31 ? 0x80000000u : 0u);
}
static void sis_go_idle(void) { sis_state = S_IDLE; S_CMD = S_IDLE; }
static void sis_3d_go_idle(void) { REG(SIS_3D_STATUS) = 0x002000FFu; }
static void sis_fresh(uint16_t state, int d31, int fix_by)
{
    fresh();
    memset(sr, 0, sizeof sr);
    sr[0x05] = 0x21, sr[0x00] = 0x03, sr[0x27] = 0x45, sr[0x2C] = 0x11, sr[0x0B] = 0x64;
    sis_state = state, sis_d31 = d31, sis_fix_by = fix_by;
    sis_cmds = sis_ece_cmds = sis_sr00_low = 0;
    S_CMD = state;
    REG(SIS_2D_DST) = 0x0012C000u | (d31 ? 0x80000000u : 0u);
    on_tick = sis_watch;
}
/* the sequencer as the scenarios found it, the lock locked again */
static int sis_regs_back(void)
{
    return sr[0x05] == 0x21 && sr[0x00] == 0x03 && sr[0x27] == 0x45 && sr[0x2C] == 0x11 && sr[0x0B] == 0x64
           && (sr[0x39] & ~0x04) == 0;
}

static void test_settle_sis(void)
{
    /* idle (TSTATUS 0 with the 3D engine off: not looked at): nothing written, the lock as found */
    sis_fresh(S_IDLE, 0, 0);
    CHECK_EQ(rg_engine_settle(0x1039, 0x6326, regs, bus_master), RG_SETTLE_IDLE);
    CHECK(sis_cmds == 0 && sis_regs_back() && bm_n == 0);
    /* busy, done in 5 ms */
    sis_fresh(0x4000u, 0, 0);
    idle_at = clock_us + 5000, become_idle = sis_go_idle;
    CHECK_EQ(rg_engine_settle(0x1039, 0x6326, regs, bus_master), RG_SETTLE_DRAINED);
    CHECK(sis_cmds == 0 && sis_regs_back());
    /* the P3's stuck engine (82AA 8030, 8284 D31 set): 8284 written back, the fill, then the expansion clears it */
    sis_fresh(S_IDLE, 1, 4);
    CHECK_EQ(rg_engine_settle(0x1039, 0x6326, regs, bus_master), RG_SETTLE_RESET);
    CHECK_EQ(sis_cmds, 2);
    CHECK_EQ(sis_ece_cmds, 1);
    CHECK(!sis_sr00_low && sis_regs_back());
    CHECK((REG(SIS_2D_DST) & 0x3FFFFFu) == 0x3EFF00u);     /* (its expansion in the staging area) */
    /* busy with its queue not empty: no command into it; the register steps, the sequencer's reset brings it back */
    sis_fresh(0x4000u, 0, 8);
    CHECK_EQ(rg_engine_settle(0x1039, 0x6326, regs, bus_master), RG_SETTLE_RESET);
    CHECK(sis_cmds == 0 && sis_sr00_low && sis_regs_back());
    /* busy with its queue empty, nothing helps: both commands sent, every step, dead; the sequencer as found */
    sis_fresh(0xC000u, 0, 0);
    CHECK_EQ(rg_engine_settle(0x1039, 0x6326, regs, NULL), RG_SETTLE_DEAD);
    CHECK(sis_cmds == 2 && sis_ece_cmds == 1 && sis_sr00_low && sis_regs_back());
    /* the 3D engine on (SR39 D2): its status counts */
    sis_fresh(S_IDLE, 0, 0);
    sr[0x39] = 0x04;
    REG(SIS_3D_STATUS) = 0;
    idle_at = clock_us + 3000, become_idle = sis_3d_go_idle;
    CHECK_EQ(rg_engine_settle(0x1039, 0x6326, regs, NULL), RG_SETTLE_DRAINED);
    CHECK(sis_cmds == 0 && sr[0x39] == 0x04 && sr[0x05] == 0x21);
    /* the window not decoding (text mode): nothing read, nothing written */
    sis_fresh(0xFFFFu, 0, 0);
    REG(SIS_2D_QSTATUS) = 0xFFFFFFFFu;
    CHECK_EQ(rg_engine_settle(0x1039, 0x6326, regs, NULL), RG_SETTLE_UNKNOWN);
    CHECK_EQ(rg_engine_drain(0x1039, 0x6326, regs), RG_SETTLE_UNKNOWN);
    CHECK(sis_cmds == 0 && sis_regs_back());
    on_tick = NULL;
    CHECK_EQ(rg_engine_settle(0x1039, 0x5597, regs, NULL), RG_SETTLE_UNKNOWN);   /* (not the layer's chip) */
    CHECK_EQ(rg_engine_settle(0x1039, 0x6326, NULL, NULL), RG_SETTLE_UNKNOWN);
}

/* rg_engine_drain on the SiS: waited for, nothing written to the engine; D31 alone after the wait is 3D's leftover */
static void test_drain_sis(void)
{
    sis_fresh(S_IDLE, 0, 4);
    CHECK_EQ(rg_engine_drain(0x1039, 0x6326, regs), RG_SETTLE_IDLE);
    sis_fresh(0x4000u, 0, 4);
    idle_at = clock_us + 5000, become_idle = sis_go_idle;
    CHECK_EQ(rg_engine_drain(0x1039, 0x6326, regs), RG_SETTLE_DRAINED);
    sis_fresh(S_IDLE, 1, 4);
    CHECK_EQ(rg_engine_drain(0x1039, 0x6326, regs), RG_SETTLE_DRAINED);
    CHECK(sis_d31 == 1);                        /* (left set: nothing sent to clear it) */
    sis_fresh(0xC000u, 0, 4);
    CHECK_EQ(rg_engine_drain(0x1039, 0x6326, regs), RG_SETTLE_DEAD);
    sis_fresh(S_IDLE, 0, 0);
    sr[0x39] = 0x04;
    REG(SIS_3D_STATUS) = 0;
    CHECK_EQ(rg_engine_drain(0x1039, 0x6326, regs), RG_SETTLE_DEAD);   /* (3D on and never idle) */
    CHECK(sis_cmds == 0 && sr[0x05] == 0x21 && sr[0x39] == 0x04 && sr[0x27] == 0x45 && !sis_sr00_low);
    on_tick = NULL;
    CHECK_EQ(rg_engine_drain(0x1039, 0x0200, regs), RG_SETTLE_UNKNOWN);
}

int unit_main(void)
{
    regs = mmap(NULL, REGS_BYTES, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);   /* (page-aligned:
                                                   test_settle_pm2_out's watched page) */
    if (regs == MAP_FAILED)
        return 1;
    test_reserved();
    test_measure_regs();
    test_measure_mga();
    test_settle_nv();
    test_settle_radeon();
    test_settle_r128();
    test_settle_savage();
    test_settle_virge();
    test_drain_radeon();
    test_settle_pm2();
    test_settle_pm2_out();
    test_settle_sis();
    test_drain_sis();
    test_settle_mga();
    munmap((void *)regs, REGS_BYTES);
    return 0;
}
